/*
 * The stream server (src/stream/stream.c) through its socket, as the web
 * service and the players use it, with a fake H.264 encoder and a fake
 * route (the games' sound fed by this test):
 *   - GET /live.ts from 127.0.0.1: "HTTP/1.1 200", video/mp2t, then the TS
 *     alone (188-byte packets, no RTP): PAT and PMT first, the picture from
 *     a key frame, the sound as Layer II (0x03, PES 0xC0, MPEG-1 Layer II
 *     headers) through the machine's libavcodec when the build has FFmpeg's
 *     headers, else no sound in the PMT;
 *   - GET from another address (127.0.0.2): 403 and closed, no player;
 *     RTSP from it still answered (players on the network are not the
 *     web service's);
 *   - another path: 404; GET on an RTSP player's connection: 400;
 *   - two browsers at once: both play, both from PAT and a key frame;
 *   - an RTSP player of the TS (SETUP of the aggregate URL, TCP) at the
 *     same time gets LPCM (0x80, "HDMV") as before;
 *   - a browser that closes: one player less within a second, libavcodec
 *     unloaded after the last one;
 *   - a browser that takes nothing: dropped after HTTP_STUCK_MS;
 *   - a second browser's start does not begin the first's counts anew;
 *   - an RTSP player over TCP slower than the stream: not dropped;
 *   - the stream stopped under a browser: its end, libavcodec unloaded;
 *   - no sound (the stream started without): the PMT without audio, the
 *     PCR on the video, libavcodec never loaded.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "audio/route.h"
#include "core/util.h"
#include "stream/h264.h"
#include "stream/stream.h"
#include "stream/ts.h"

static int failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		if (!(c)) {                                                              \
			fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
			failures++;                                                      \
		}                                                                        \
	} while (0)

/* ---- a fake encoder: an IDR first and when asked, P frames else ----------- */

#define FRAME_BYTES 60000	/* the access unit, about 1.8 MB/s at 30 frames a second */

struct h264 {
	bool idr;
	int idr_in;		/* asked for: a key frame after this many frames, as a hardware one may */
	uint8_t au[FRAME_BYTES];
	unsigned n;
};

static const uint8_t params[] = { 0, 0, 0, 1, 0x67, 0x42, 0xc0, 0x1f, 0, 0, 0, 1, 0x68, 0xce, 0x3c, 0x80 };

struct h264 *h264_new(int width, int height, int fps, int kbps)
{
	struct h264 *e = calloc(1, sizeof(*e));

	(void)width, (void)height, (void)fps, (void)kbps;
	if (e)
		e->idr = true;
	return e;
}

void h264_free(struct h264 *e)
{
	free(e);
}

int h264_params(struct h264 *e, const uint8_t **data, size_t *size)
{
	(void)e;
	*data = params;
	*size = sizeof(params);
	return 0;
}

void h264_force_idr(struct h264 *e)
{
	if (!e->idr && !e->idr_in)
		e->idr_in = 3;
}

void h264_set_bitrate(struct h264 *e, int kbps)
{
	(void)e, (void)kbps;
}

int h264_encode(struct h264 *e, const struct hal_fb *frame, uint64_t ms, const uint8_t **data, size_t *size,
		int *idr)
{
	(void)frame, (void)ms;
	if (e->idr_in && !--e->idr_in)
		e->idr = true;
	memset(e->au, 0x5a, sizeof(e->au));
	memcpy(e->au, "\0\0\0\1", 4);
	e->au[4] = e->idr ? 0x65 : 0x41;
	e->au[5] = (uint8_t)e->n++;
	*idr = e->idr;
	e->idr = false;
	*data = e->au;
	*size = sizeof(e->au);
	return 0;
}

/* ---- a fake route: the sound is this test's -------------------------------- */

static pthread_mutex_t route_lock = PTHREAD_MUTEX_INITIALIZER;
static route_listener listener;

bool route_use(enum route_user user, bool on)
{
	(void)user, (void)on;
	return true;
}

void route_set_listener(route_listener cb, void *ud)
{
	(void)ud;
	pthread_mutex_lock(&route_lock);
	listener = cb;
	pthread_mutex_unlock(&route_lock);
}

/* ---- the frames and the sound, as the view and the route give them ---------- */

static atomic_bool feeding;

static void *feeder(void *ud)
{
	static int16_t pcm[2 * 480];
	int tick = 0;

	(void)ud;
	for (int i = 0; i < 480; i++)
		pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(i & 32 ? 6000 : -6000);
	while (atomic_load(&feeding)) {
		struct timespec ts = { 0, 10 * 1000 * 1000 };
		struct hal_fb *fb;

		pthread_mutex_lock(&route_lock);
		if (listener)
			listener(pcm, 480, NULL);
		pthread_mutex_unlock(&route_lock);
		if (tick++ % 3 == 0 && (fb = stream_frame_begin(64, 48))) {
			memset(fb->pixels, tick, (size_t)fb->stride * (size_t)fb->height);
			stream_frame_end();
		}
		nanosleep(&ts, NULL);
	}
	return NULL;
}

/* ---- the client side ----------------------------------------------------------- */

static int port;

static int dial(const char *from, int rcvbuf)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
	struct sockaddr_in self = { .sin_family = AF_INET };
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);

	if (rcvbuf)
		setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
	inet_pton(AF_INET, from, &self.sin_addr);
	inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
	if (bind(fd, (struct sockaddr *)&self, sizeof(self)) < 0 ||
	    connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0) {
		perror("dial");
		close(fd);
		return -1;
	}
	return fd;
}

static void say(int fd, const char *text)
{
	CHECK(send(fd, text, strlen(text), MSG_NOSIGNAL) == (ssize_t)strlen(text));
}

/* Up to size bytes within ms; how many (the connection's end: eof set) */
static size_t take(int fd, uint8_t *buf, size_t size, int ms, bool *eof)
{
	uint64_t end = now_ms() + (uint64_t)ms;
	size_t got = 0;

	*eof = false;
	while (got < size && now_ms() < end) {
		struct pollfd p = { fd, POLLIN, 0 };
		ssize_t n;

		if (poll(&p, 1, (int)(end - now_ms())) <= 0)
			continue;
		n = recv(fd, buf + got, size - got, 0);
		if (n <= 0) {
			*eof = true;
			break;
		}
		got += (size_t)n;
	}
	return got;
}

/* The HTTP head of a reply, the bytes after it moved to the front; its length */
static size_t head_of(uint8_t *buf, size_t *len, char *head, size_t size)
{
	uint8_t *end = memmem(buf, *len, "\r\n\r\n", 4);
	size_t n;

	if (!end) {
		head[0] = '\0';
		return 0;
	}
	n = (size_t)(end + 4 - buf);
	snprintf(head, size, "%.*s", (int)n, (const char *)buf);
	memmove(buf, buf + n, *len - n);
	*len -= n;
	return n;
}

static bool wait_viewers(int want, int ms)
{
	uint64_t end = now_ms() + (uint64_t)ms;

	while (stream_viewers() != want && now_ms() < end)
		usleep(10000);
	return stream_viewers() == want;
}

static bool avcodec_mapped(void)
{
	char line[512];
	bool found = false;
	FILE *f = fopen("/proc/self/maps", "r");

	while (f && fgets(line, sizeof(line), f))
		found |= strstr(line, "libavcodec") != NULL;
	if (f)
		fclose(f);
	return found;
}

static bool wait_mapped(bool want, int ms)
{
	uint64_t end = now_ms() + (uint64_t)ms;

	while (avcodec_mapped() != want && now_ms() < end)
		usleep(20000);
	return avcodec_mapped() == want;
}

/* What a transport stream says */
struct ts_seen {
	bool aligned;		/* every packet starts with 0x47 */
	int first_pid;
	int pmt_audio_type;	/* 0: no audio in the PMT, -1: no PMT */
	int pcr_pid;
	bool hdmv;
	int first_nal;		/* of the first video PES after its AUD */
	bool sps_first;		/* that key frame came with its SPS */
	int video_pes, audio_pes;
	bool audio_layer2;	/* every sound PES is 0xC0 with an MPEG-1 Layer II header */
	bool audio_lpcm;	/* ...0xBD (LPCM) */
	int gaps;		/* frames left out (the fake encoder's numbers jump) */
	bool gaps_whole;	/* ...always before a key frame, and no packet of a frame left out */
	bool pes_before_psi;	/* a PES before the first PAT and PMT */
	int cc_breaks;		/* packets of any PID whose continuity count did not go on */
};

static void ts_look(const uint8_t *buf, size_t len, struct ts_seen *s)
{
	memset(s, 0, sizeof(*s));
	s->aligned = len >= TS_PACKET && len % TS_PACKET == 0;
	s->first_pid = -1;
	s->pmt_audio_type = -1;
	s->first_nal = -1;
	s->audio_layer2 = s->audio_lpcm = s->gaps_whole = true;
	int cc = -1, last = -1, ccs[0x2000];
	bool pmt = false;

	memset(ccs, 0xff, sizeof(ccs));

	for (size_t i = 0; i + TS_PACKET <= len; i += TS_PACKET) {
		const uint8_t *p = buf + i, *pay;
		int pid = (p[1] & 0x1f) << 8 | p[2];
		bool start = p[1] & 0x40;

		if (p[0] != 0x47) {
			s->aligned = false;
			return;
		}
		if (s->first_pid < 0)
			s->first_pid = pid;
		if (p[3] & 0x10) {	/* a payload: its count goes on by one */
			if (ccs[pid] >= 0 && (p[3] & 15) != ((ccs[pid] + 1) & 15))
				s->cc_breaks++;
			ccs[pid] = p[3] & 15;
		}
		pay = p + 4 + (p[3] & 0x20 ? 1 + p[4] : 0);
		if (pid == TS_PID_PMT)
			pmt = true;
		if ((pid == TS_PID_VIDEO || pid == TS_PID_AUDIO) && !pmt)
			s->pes_before_psi = true;
		if (pid == TS_PID_VIDEO) {
			/* the mux's count goes on for other players: a jump only where
			 * a key frame starts (the AUD, then its SPS) */
			if (cc >= 0 && (p[3] & 15) != ((cc + 1) & 15) &&
			    (!start || pay + 14 + 6 + 5 > p + TS_PACKET || (pay[14 + 6 + 4] & 0x1f) != 7))
				s->gaps_whole = false;
			cc = p[3] & 15;
		}
		if (pid == TS_PID_VIDEO && start && pay + 14 + 6 + sizeof(params) + 6 <= p + TS_PACKET) {
			bool key = (pay[14 + 6 + 4] & 0x1f) == 7;
			int no = pay[14 + 6 + (key ? sizeof(params) : 0) + 5];

			if (last >= 0 && no != ((last + 1) & 0xff)) {
				s->gaps++;
				if (!key)
					s->gaps_whole = false;
			}
			last = no;
		}
		if (!start)
			continue;
		if (pid == TS_PID_PMT && s->pmt_audio_type < 0) {
			const uint8_t *sec = pay + 1 + pay[0];
			size_t info = (size_t)((sec[10] & 0x0f) << 8 | sec[11]);
			size_t sl = (size_t)((sec[1] & 0x0f) << 8 | sec[2]) + 3;

			s->pcr_pid = (sec[8] & 0x1f) << 8 | sec[9];
			s->hdmv = info == 6 && !memcmp(sec + 12, "\x05\x04HDMV", 6);
			s->pmt_audio_type = 0;
			for (size_t e = 12 + info; e + 5 <= sl - 4; e += 5 + (size_t)((sec[e + 3] & 0x0f) << 8 | sec[e + 4]))
				if (((sec[e + 1] & 0x1f) << 8 | sec[e + 2]) == TS_PID_AUDIO)
					s->pmt_audio_type = sec[e];
		} else if (pid == TS_PID_VIDEO) {
			/* PES head 9 + 5, the AUD 6, then SPS or the slice */
			if (s->video_pes++ == 0 && pay + 14 + 6 + 5 <= p + TS_PACKET) {
				s->first_nal = pay[14 + 6 + 4] & 0x1f;
				s->sps_first = s->first_nal == 7;
				if (s->sps_first)
					s->first_nal = pay[14 + 6 + sizeof(params) + 4] & 0x1f;
			}
		} else if (pid == TS_PID_AUDIO) {
			s->audio_pes++;
			if (!(pay[3] == 0xc0 && pay[14] == 0xff && pay[15] == 0xfd))
				s->audio_layer2 = false;
			if (pay[3] != 0xbd)
				s->audio_lpcm = false;
		}
	}
}

/* ---- the cases -------------------------------------------------------------------- */

static uint8_t big[4 << 20], big2[4 << 20];

static void start(bool sound)
{
	struct stream_config c = { .width = 64, .height = 48, .fps = 30, .kbps = 4000, .port = port, .sound = sound };

	CHECK(stream_start(&c) == 0);
	CHECK(stream_running());
	atomic_store(&feeding, true);
}

static void stop(pthread_t t)
{
	atomic_store(&feeding, false);
	pthread_join(t, NULL);
	stream_stop();
}

/* A connection read in a thread of its own until stopped (or its end):
 * while the test waits for another one, this one takes what comes */
struct reader {
	int fd;
	uint8_t *buf;
	size_t size, len;
	atomic_bool stop;
	bool eof;
	pthread_t t;
};

static void *reader_thread(void *ud)
{
	struct reader *r = ud;

	while (!atomic_load(&r->stop) && !r->eof && r->len < r->size)
		r->len += take(r->fd, r->buf + r->len, r->size - r->len, 20, &r->eof);
	return NULL;
}

static void reader_start(struct reader *r, int fd, uint8_t *buf, size_t size, size_t len)
{
	r->fd = fd;
	r->buf = buf;
	r->size = size;
	r->len = len;
	r->eof = false;
	atomic_store(&r->stop, false);
	pthread_create(&r->t, NULL, reader_thread, r);
}

static size_t reader_stop(struct reader *r)
{
	atomic_store(&r->stop, true);
	pthread_join(r->t, NULL);
	return r->len;
}

/* One browser's GET, its head and about ms of its stream into buf */
static size_t browse(int fd, uint8_t *buf, size_t size, int ms, char *head, size_t head_size)
{
	bool eof;
	size_t len;

	say(fd, "GET /live.ts HTTP/1.1\r\nHost: 127.0.0.1:8554\r\nUser-Agent: test\r\n\r\n");
	len = take(fd, buf, size, ms, &eof);
	head_of(buf, &len, head, head_size);
	CHECK(!eof);
	return len - len % TS_PACKET;
}

static void test_refused(void)
{
	uint8_t buf[2048];
	char head[512];
	size_t len;
	bool eof;
	int fd;

	/* from an address other than 127.0.0.1 (Wi-Fi's, through no PIN) */
	fd = dial("127.0.0.2", 0);
	say(fd, "GET /live.ts HTTP/1.1\r\nHost: x\r\n\r\n");
	len = take(fd, buf, sizeof(buf), 2000, &eof);
	head_of(buf, &len, head, sizeof(head));
	CHECK(!strncmp(head, "HTTP/1.1 403", 12));
	CHECK(eof && len == 0);
	CHECK(stream_viewers() == 0);
	close(fd);
	/* RTSP from there as before */
	fd = dial("127.0.0.2", 0);
	say(fd, "OPTIONS rtsp://127.0.0.1/live RTSP/1.0\r\nCSeq: 1\r\n\r\n");
	len = take(fd, buf, sizeof(buf) - 1, 300, &eof);
	buf[len] = '\0';
	CHECK(!strncmp((char *)buf, "RTSP/1.0 200 OK", 15) && strstr((char *)buf, "CSeq: 1"));
	CHECK(!eof);
	/* GET on an RTSP player's connection after its SETUP: 400 */
	say(fd, "SETUP rtsp://127.0.0.1/live RTSP/1.0\r\nCSeq: 2\r\nTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n\r\n");
	len = take(fd, buf, sizeof(buf) - 1, 300, &eof);
	buf[len] = '\0';
	CHECK(!strncmp((char *)buf, "RTSP/1.0 200 OK", 15));
	close(fd);
	fd = dial("127.0.0.1", 0);
	say(fd, "OPTIONS rtsp://127.0.0.1/live RTSP/1.0\r\nCSeq: 1\r\n\r\n");
	take(fd, buf, sizeof(buf), 300, &eof);
	say(fd, "SETUP rtsp://127.0.0.1/live RTSP/1.0\r\nCSeq: 2\r\nTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n\r\n");
	take(fd, buf, sizeof(buf), 300, &eof);
	say(fd, "GET /live.ts HTTP/1.1\r\n\r\n");
	len = take(fd, buf, sizeof(buf), 2000, &eof);
	head_of(buf, &len, head, sizeof(head));
	CHECK(!strncmp(head, "HTTP/1.1 400", 12) && eof);
	close(fd);
	/* another path */
	fd = dial("127.0.0.1", 0);
	say(fd, "GET /live.mp4 HTTP/1.1\r\n\r\n");
	len = take(fd, buf, sizeof(buf), 2000, &eof);
	head_of(buf, &len, head, sizeof(head));
	CHECK(!strncmp(head, "HTTP/1.1 404", 12) && eof);
	close(fd);
	CHECK(wait_viewers(0, 1000));
}

static void test_browsers(bool sound, bool layer2)
{
	static uint8_t r[1 << 20];
	struct ts_seen s;
	struct reader ra, rr;
	char head[512];
	size_t len, len2, lenA, rl;
	int fd = dial("127.0.0.1", 0), fd2, rtsp;
	uint8_t buf[8192];
	bool eof;

	CHECK(!avcodec_mapped());
	/* what it may say after its GET is not a request: the stream goes on */
	say(fd, "GET /live.ts HTTP/1.1\r\nHost: 127.0.0.1:8554\r\nUser-Agent: test\r\n\r\n");
	len = take(fd, big, sizeof(big), 300, &eof);
	head_of(big, &len, head, sizeof(head));
	CHECK(!eof);
	say(fd, "GET /live.ts HTTP/1.1\r\n\r\nOPTIONS * RTSP/1.0\r\nCSeq: 1\r\n\r\n");
	lenA = len + take(fd, big + len, sizeof(big) - len, 1200, &eof);	/* a packet's tail kept */
	len = lenA - lenA % TS_PACKET;
	CHECK(!eof);
	CHECK(!strncmp(head, "HTTP/1.1 200 OK\r\n", 17));
	CHECK(strstr(head, "\r\nContent-Type: video/mp2t\r\n") && strstr(head, "\r\nConnection: close\r\n"));
	CHECK(!strstr(head, "Content-Length"));
	CHECK(stream_viewers() == 1);
	CHECK(avcodec_mapped() == layer2);
	ts_look(big, len, &s);
	CHECK(s.aligned && s.first_pid == 0 && !s.pes_before_psi);	/* PAT and PMT first */
	CHECK(s.gaps == 0);
	CHECK(s.pmt_audio_type == (layer2 ? 0x03 : 0) && !s.hdmv);
	CHECK(s.pcr_pid == (layer2 ? TS_PID_AUDIO : TS_PID_VIDEO));
	CHECK(s.first_nal == 5 && s.sps_first);	/* a key frame with its SPS first */
	CHECK(s.video_pes >= 30);		/* 1.5 s at 30 frames a second, some slack */
	if (layer2)
		CHECK(s.audio_pes >= 40 && s.audio_layer2);	/* 24 ms each */
	else
		CHECK(s.audio_pes == 0);

	/* a second browser while the first plays, and an RTSP player of the TS;
	 * the first and the player read all the while (one that does not read
	 * for a second has frames left out, as it should) */
	reader_start(&ra, fd, big, sizeof(big), lenA);
	fd2 = dial("127.0.0.1", 0);
	rtsp = dial("127.0.0.2", 0);
	say(rtsp, "SETUP rtsp://127.0.0.1/live RTSP/1.0\r\nCSeq: 1\r\n"
		  "Transport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n\r\n");
	take(rtsp, buf, sizeof(buf), 300, &eof);
	say(rtsp, "PLAY rtsp://127.0.0.1/live RTSP/1.0\r\nCSeq: 2\r\n\r\n");
	reader_start(&rr, rtsp, r, sizeof(r), 0);
	len2 = browse(fd2, big2, sizeof(big2), 1000, head, sizeof(head));
	CHECK(!strncmp(head, "HTTP/1.1 200 OK\r\n", 17));
	CHECK(wait_viewers(3, 1000));
	usleep(500000);
	rl = reader_stop(&rr);
	lenA = reader_stop(&ra);
	CHECK(!ra.eof && !rr.eof);
	ts_look(big2, len2, &s);
	CHECK(s.aligned && s.first_pid == 0 && !s.pes_before_psi && s.first_nal == 5 && s.sps_first);
	CHECK(s.pmt_audio_type == (layer2 ? 0x03 : 0));
	/* the first browser all along: the second's start did not begin its
	 * counts anew (PAT, PMT, picture, sound: each goes on), nothing left out */
	ts_look(big, lenA - lenA % TS_PACKET, &s);
	CHECK(s.aligned && s.cc_breaks == 0 && s.gaps == 0);
	CHECK(s.video_pes >= 60);
	/* the RTSP player: '$' frames of RTP (12 bytes) with the TS of LPCM */
	{
		static uint8_t tsb[1 << 20];
		size_t tl = 0, i = 0;
		char *end = memmem(r, rl, "\r\n\r\n", 4);

		CHECK(end && !strncmp((char *)r, "RTSP/1.0 200 OK", 15));
		i = end ? (size_t)((uint8_t *)end + 4 - r) : rl;
		while (i + 4 <= rl) {
			size_t n = (size_t)(r[i + 2] << 8 | r[i + 3]);

			if (r[i] != '$' || i + 4 + n > rl)
				break;
			if (r[i + 1] == 0 && n > 12 && tl + n - 12 <= sizeof(tsb)) {
				memcpy(tsb + tl, r + i + 4 + 12, n - 12);
				tl += n - 12;
			}
			i += 4 + n;
		}
		ts_look(tsb, tl, &s);
		CHECK(s.aligned);
		if (sound)
			CHECK(s.pmt_audio_type == 0x80 && s.hdmv && s.audio_pes > 0 && s.audio_lpcm);
		else
			CHECK(s.pmt_audio_type == 0 && !s.hdmv && s.audio_pes == 0);
	}
	close(rtsp);
	CHECK(wait_viewers(2, 1000));
	/* the browsers go: a player less within a second each, libavcodec out after the last */
	close(fd);
	CHECK(wait_viewers(1, 1000));
	CHECK(avcodec_mapped() == layer2);
	close(fd2);
	CHECK(wait_viewers(0, 1000));
	CHECK(wait_mapped(false, 1500));
	/* and in again for the next one */
	fd = dial("127.0.0.1", 0);
	len = browse(fd, big, sizeof(big), 600, head, sizeof(head));
	CHECK(!strncmp(head, "HTTP/1.1 200 OK\r\n", 17));
	CHECK(avcodec_mapped() == layer2);
	ts_look(big, len, &s);
	CHECK(s.aligned && s.first_pid == 0 && s.pmt_audio_type == (layer2 ? 0x03 : 0));
	close(fd);
	CHECK(wait_viewers(0, 1000));
	CHECK(wait_mapped(false, 1500));
}

/* A browser slower than the stream: frames left out whole, the picture
 * going on from a key frame (the video's continuity broken only there),
 * never dropped while it takes something */
static void test_slow(void)
{
	char head[512];
	struct ts_seen s;
	uint64_t end;
	size_t len = 0;
	bool eof = false;
	int fd = dial("127.0.0.1", 16384);

	say(fd, "GET /live.ts HTTP/1.1\r\n\r\n");
	len = take(fd, big, 4096, 300, &eof);
	head_of(big, &len, head, sizeof(head));
	CHECK(!strncmp(head, "HTTP/1.1 200 OK", 15));
	/* about 300 KB/s of 1800: its socket full after a second (bare_app
	 * queues 1 MB for it at most), frames left out from then on */
	for (end = now_ms() + 6000; now_ms() < end && !eof && len + 8192 < sizeof(big);) {
		len += take(fd, big + len, 4096, 10, &eof);
		usleep(10000);
	}
	CHECK(!eof);
	len -= len % TS_PACKET;
	ts_look(big, len, &s);
	CHECK(s.aligned && s.first_pid == 0);
	CHECK(s.gaps > 0);		/* it was slower */
	CHECK(s.gaps_whole);		/* ...and got whole frames from key frames on */
	CHECK(s.video_pes > 10);
	CHECK(stream_viewers() == 1);
	close(fd);
	CHECK(wait_viewers(0, 1000));
}

/* An RTSP player over TCP slower than the stream (VLC a second behind):
 * frames left out for it, never a short write that would cut the stream
 * mid-packet and drop it */
static void test_slow_rtsp(void)
{
	uint8_t buf[8192];
	uint64_t end;
	size_t got = 0;
	bool eof = false;
	int fd = dial("127.0.0.2", 16384);

	say(fd, "SETUP rtsp://127.0.0.1/live RTSP/1.0\r\nCSeq: 1\r\n"
		"Transport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n\r\n");
	take(fd, buf, sizeof(buf), 300, &eof);
	say(fd, "PLAY rtsp://127.0.0.1/live RTSP/1.0\r\nCSeq: 2\r\n\r\n");
	CHECK(wait_viewers(1, 1000));
	/* about 300 KB/s: its socket full within a second or two */
	for (end = now_ms() + 6000; now_ms() < end && !eof;) {
		got += take(fd, buf, 3072, 10, &eof);
		usleep(10000);
	}
	CHECK(!eof);
	CHECK(got > 100000);
	CHECK(stream_viewers() == 1);
	close(fd);
	CHECK(wait_viewers(0, 1000));
}

/* A browser that takes nothing: dropped once its socket has had no room for 5 s */
static void test_stuck(void)
{
	char head[512];
	uint8_t buf[1024];
	bool eof;
	size_t len;
	uint64_t t0;
	int fd = dial("127.0.0.1", 4096);

	say(fd, "GET /live.ts HTTP/1.1\r\n\r\n");
	len = take(fd, buf, sizeof(buf), 300, &eof);
	head_of(buf, &len, head, sizeof(head));
	CHECK(!strncmp(head, "HTTP/1.1 200 OK", 15));
	CHECK(wait_viewers(1, 1000));
	t0 = now_ms();
	CHECK(wait_viewers(0, 20000));
	/* the buffers fill in a few seconds, then 5 s */
	CHECK(now_ms() - t0 >= 5000);
	close(fd);
}

/* The stream stopped while a browser watches: its connection ends, the
 * encoder of its sound closed, libavcodec unloaded */
static void test_stop_watched(pthread_t t, bool layer2)
{
	char head[512];
	uint8_t buf[4096];
	bool eof = false;
	uint64_t end;
	int fd = dial("127.0.0.1", 0);

	browse(fd, big, sizeof(big), 500, head, sizeof(head));
	CHECK(!strncmp(head, "HTTP/1.1 200 OK\r\n", 17));
	CHECK(wait_viewers(1, 1000));
	CHECK(avcodec_mapped() == layer2);
	stop(t);
	CHECK(!stream_running());
	CHECK(wait_mapped(false, 1500));
	for (end = now_ms() + 2000; !eof && now_ms() < end;)
		take(fd, buf, sizeof(buf), 50, &eof);
	CHECK(eof);
	close(fd);
}

int main(void)
{
	pthread_t t;

	port = 20000 + getpid() % 20000;
	start(true);
	pthread_create(&t, NULL, feeder, NULL);
	test_refused();
#ifdef HAVE_MP2_TEST
	test_browsers(true, true);
#else
	test_browsers(true, false);
#endif
	test_slow();
	test_slow_rtsp();
	test_stuck();
#ifdef HAVE_MP2_TEST
	test_stop_watched(t, true);
#else
	test_stop_watched(t, false);
#endif
	CHECK(!avcodec_mapped());

	/* without sound: no Layer II to load */
	start(false);
	pthread_create(&t, NULL, feeder, NULL);
	test_browsers(false, false);
	stop(t);

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	printf("all stream tests passed\n");
	return 0;
}
