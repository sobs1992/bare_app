/*
 * bare_app_media: the player of bare_app's media viewer (screens/media.c
 * starts it with a file): pictures, video and sound through FFmpeg
 * (libavformat, libavcodec, libswscale, libswresample, LGPL), sound
 * through ALSA. Frames go to bare_app over games/game_ipc.h, what it shows
 * in games/media_status.h.
 *
 *   bare_app_media [-pcm DEVICE] FILE
 *
 * The buttons (bare_app keeps B, the triggers and the quit combo):
 *   video, sound  A pause / play (at the end: from the start), Left/Right
 *                 10 s back/on, Down/Up a minute, L1/R1 the previous/next
 *                 file of the directory; a sound file goes on to the next
 *                 one at its end
 *   picture       A bigger, X smaller, Y turned a quarter, the D-pad
 *                 moves a bigger picture (else Left/Right as L1/R1)
 *
 * Threads: main (buttons, pictures, the state for bare_app), demux
 * (packets into the queues, seeks), audio (decoded, resampled, played:
 * its clock is the one the video follows) and video (decoded, waits for
 * its time, scaled into the frame, published). Without a sound device
 * the time is the wall clock's.
 */
#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include "core/input.h"
#include "games/game_ipc_client.h"
#include "games/media_status.h"

#define QUEUE_MAX 512			/* packets of a queue */
#define QUEUE_BYTES (24 << 20)		/* of both: read no more */
#define QUEUE_ENOUGH 32			/* packets of each: read no more */
#define OUT_RATE 48000
#define OUT_LATENCY_US 120000
#define LATE_DROP 0.10			/* s a frame may be late before it is dropped */
#define SHOW_AT_LEAST 0.5		/* s: a frame then, however late */
#define REPEAT_FIRST_MS 450
#define REPEAT_MS 220
#define PAN_MS 40
#define STICK_MS 30		/* a stick held: the picture moves this often */
#define STICK_DEAD 0.08		/* a stick less pushed: still */
#define ZOOM_DOUBLE_S 0.6	/* pushed all the way: twice the size in this time */
#define PAN_SCREENS_S 1.2	/* pushed all the way: screens a second */
#define WORK_SIDE 4096			/* the longest side of a picture kept */
#define WORK_PIXELS (16 << 20)

static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf_(const char *fmt, ...)
{
	va_list ap;

	fputs("media: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static double now_s(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* ---- the state for bare_app -------------------------------------------------- */

static struct game_link link_;
static struct media_status *st;

static void status_begin(void)
{
	atomic_fetch_add(&st->seq, 1);	/* odd: being written */
}

static void status_end(void)
{
	atomic_fetch_add(&st->seq, 1);
}

/* ---- the frame ------------------------------------------------------------- */

static int scr_w, scr_h, scr_stride;

static uint8_t *frame_begin(void)
{
	uint8_t *f = game_link_frame(&link_);

	memset(f, 0, (size_t)scr_stride * scr_h);
	return f;
}

static void frame_end(void)
{
	if (game_link_publish(&link_) < 0)
		exit(0);	/* bare_app is gone */
}

/* The largest w x h of aspect aw:ah inside bw x bh, centred: into *r */
struct rect { int x, y, w, h; };

static struct rect fit(double aw, double ah, int bw, int bh)
{
	struct rect r;

	if (aw <= 0 || ah <= 0)
		aw = ah = 1;
	if (aw * bh >= ah * bw) {
		r.w = bw;
		r.h = (int)lrint(bw * ah / aw);
	} else {
		r.h = bh;
		r.w = (int)lrint(bh * aw / ah);
	}
	r.w = r.w < 1 ? 1 : r.w;
	r.h = r.h < 1 ? 1 : r.h;
	r.x = (bw - r.w) / 2;
	r.y = (bh - r.h) / 2;
	return r;
}

/* XRGB w x h (stride ss) turned clockwise by deg (90, 180, 270) into dst */
static void turn_copy(const uint8_t *src, int w, int h, int ss, uint8_t *dst, int ds, int deg)
{
	for (int y = 0; y < h; y++) {
		const uint32_t *s = (const uint32_t *)(src + (size_t)y * ss);

		for (int x = 0; x < w; x++) {
			int dx, dy;

			if (deg == 90) {
				dx = h - 1 - y;
				dy = x;
			} else if (deg == 180) {
				dx = w - 1 - x;
				dy = h - 1 - y;
			} else {
				dx = y;
				dy = w - 1 - x;
			}
			((uint32_t *)(dst + (size_t)dy * ds))[dx] = s[x];
		}
	}
}

/* Clockwise degrees (0, 90, 180, 270) a picture is turned by to be upright:
 * the display matrix of the frame or the stream, or EXIF's Orientation */
static int upright(const AVFrame *f, const AVStream *s)
{
	const AVFrameSideData *sd = f ? av_frame_get_side_data(f, AV_FRAME_DATA_DISPLAYMATRIX) : NULL;
	const int32_t *m = sd ? (const int32_t *)sd->data : NULL;
	const AVDictionaryEntry *e;
	double theta;
	int deg;

	if (!m && s) {
		const AVPacketSideData *p = av_packet_side_data_get(s->codecpar->coded_side_data,
								     s->codecpar->nb_coded_side_data,
								     AV_PKT_DATA_DISPLAYMATRIX);

		if (p && p->size >= 9 * 4)
			m = (const int32_t *)p->data;
	}
	if (m) {
		theta = -av_display_rotation_get(m);
		if (isnan(theta))
			return 0;
		deg = (int)lrint(theta / 90.0) * 90 % 360;
		return deg < 0 ? deg + 360 : deg;
	}
	if (f && (e = av_dict_get(f->metadata, "Orientation", NULL, 0))) {
		switch (atoi(e->value)) {
		case 3: return 180;
		case 6: return 90;
		case 8: return 270;
		}
	}
	return 0;
}

/* ---- the files of the directory ---------------------------------------------- */

static char **files;
static int nfiles, cur_file;

static bool same_family(enum media_kind a, enum media_kind b)
{
	return a == b || (a != MEDIA_IMAGE && b != MEDIA_IMAGE && a != MEDIA_NONE && b != MEDIA_NONE);
}

static int by_name(const void *a, const void *b)
{
	const char *x = *(char *const *)a, *y = *(char *const *)b;
	int c = strcasecmp(x, y);

	return c ? c : strcmp(x, y);
}

/* The directory's files of path's kind (pictures, or what plays), sorted
 * as the file manager sorts them; cur_file is path among them */
static void list_files(const char *path)
{
	char dir[PATH_MAX];
	const char *slash = strrchr(path, '/'), *base = slash ? slash + 1 : path;
	enum media_kind kind = media_kind_of(base);
	DIR *d;
	struct dirent *de;
	int cap = 0;

	snprintf(dir, sizeof(dir), "%.*s", slash ? (int)(slash - path) : 1, slash ? path : ".");
	if (slash == path)
		snprintf(dir, sizeof(dir), "/");
	d = opendir(dir);
	while (d && (de = readdir(d))) {
		char full[PATH_MAX];

		if (de->d_name[0] == '.' || !same_family(kind, media_kind_of(de->d_name)))
			continue;
		if (snprintf(full, sizeof(full), "%s%s%s", dir, strcmp(dir, "/") ? "/" : "", de->d_name) >=
		    (int)sizeof(full))
			continue;
		if (nfiles == cap) {
			char **more = realloc(files, (size_t)(cap ? cap * 2 : 64) * sizeof(*files));

			if (!more)
				break;
			files = more;
			cap = cap ? cap * 2 : 64;
		}
		files[nfiles++] = strdup(full);
	}
	if (d)
		closedir(d);
	if (nfiles > 1)
		qsort(files, (size_t)nfiles, sizeof(*files), by_name);
	cur_file = -1;
	for (int i = 0; i < nfiles; i++)
		if (!strcmp(strrchr(files[i], '/') ? strrchr(files[i], '/') + 1 : files[i], base))
			cur_file = i;
	if (cur_file < 0) {	/* not one of its kind by the name: alone */
		for (int i = 0; i < nfiles; i++)
			free(files[i]);
		nfiles = 0;
		files = realloc(files, sizeof(*files));
		files[nfiles++] = strdup(path);
		cur_file = 0;
	}
}

/* ---- the player ----------------------------------------------------------- */

struct qitem {
	AVPacket *pkt;		/* NULL: the end of the stream */
	int serial;
};

struct queue {
	struct qitem it[QUEUE_MAX];
	int head, n;
	size_t bytes;
};

static pthread_mutex_t Pm;	/* P and the queues */
static pthread_cond_t Pc;	/* broadcast at every change */

static struct {
	AVFormatContext *fmt;
	int vi, ai;		/* streams played, -1 none */
	AVCodecContext *vdec, *adec;
	snd_pcm_t *pcm;
	bool can_pause;
	struct queue vq, aq;
	pthread_t demux_t, audio_t, video_t;
	bool threads;
	bool stop;		/* the threads end */
	bool paused;
	bool seek_pending;
	double seek_to;		/* s */
	double seek_target;	/* frames before it are not shown */
	int serial;		/* a seek starts a new one */
	bool demux_eof, audio_done, video_done;
	/* the clock: the time played; NAN while not known */
	double clock_pts, clock_at;
	int vturn;		/* the video turned by (clockwise) */
	bool vshown;		/* a frame of this serial was shown */
	double vlast_shown;
	unsigned shown, dropped;	/* frames of the file, for the log */
} P;

static void clock_set(double pts)
{
	P.clock_pts = pts;
	P.clock_at = now_s();
}

static double clock_now(void)
{
	if (isnan(P.clock_pts) || P.paused)
		return P.clock_pts;
	return P.clock_pts + (now_s() - P.clock_at);
}

static void wait_s(double s)
{
	struct timespec ts;
	double t;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	t = (double)ts.tv_sec + (double)ts.tv_nsec / 1e9 + s;
	ts.tv_sec = (time_t)t;
	ts.tv_nsec = (long)((t - (double)ts.tv_sec) * 1e9);
	pthread_cond_timedwait(&Pc, &Pm, &ts);
}

static void q_flush(struct queue *q)
{
	while (q->n) {
		struct qitem *it = &q->it[q->head];

		if (it->pkt)
			av_packet_free(&it->pkt);
		q->head = (q->head + 1) % QUEUE_MAX;
		q->n--;
	}
	q->bytes = 0;
}

/* under Pm */
static void q_put(struct queue *q, AVPacket *pkt)
{
	struct qitem *it = &q->it[(q->head + q->n) % QUEUE_MAX];

	it->pkt = pkt;
	it->serial = P.serial;
	q->n++;
	q->bytes += pkt ? (size_t)pkt->size : 0;
	pthread_cond_broadcast(&Pc);
}

static struct qitem q_get(struct queue *q)
{
	struct qitem it = q->it[q->head];

	q->head = (q->head + 1) % QUEUE_MAX;
	q->n--;
	q->bytes -= it.pkt ? (size_t)it.pkt->size : 0;
	pthread_cond_broadcast(&Pc);
	return it;
}

static double ts_of(int stream, int64_t ts)
{
	return ts == AV_NOPTS_VALUE ? NAN : (double)ts * av_q2d(P.fmt->streams[stream]->time_base);
}

/* ---- demux ---- */

static bool queues_full(void)
{
	if (P.vq.n >= QUEUE_MAX - 1 || P.aq.n >= QUEUE_MAX - 1 || P.vq.bytes + P.aq.bytes > QUEUE_BYTES)
		return true;
	return (P.vi < 0 || P.vq.n >= QUEUE_ENOUGH) && (P.ai < 0 || P.aq.n >= QUEUE_ENOUGH);
}

static void *demux_main(void *arg)
{
	AVPacket *pkt = av_packet_alloc();

	(void)arg;
	pthread_mutex_lock(&Pm);
	while (!P.stop && pkt) {
		int r;

		if (P.seek_pending) {
			int64_t ts = (int64_t)(P.seek_to * AV_TIME_BASE);
			double to = P.seek_to;

			P.seek_pending = false;
			pthread_mutex_unlock(&Pm);
			r = avformat_seek_file(P.fmt, -1, INT64_MIN, ts, ts, 0);
			if (r < 0)
				r = av_seek_frame(P.fmt, -1, ts, AVSEEK_FLAG_BACKWARD);
			pthread_mutex_lock(&Pm);
			if (r < 0)
				logf_("seek to %.1f s: %s", to, av_err2str(r));
			q_flush(&P.vq);
			q_flush(&P.aq);
			P.serial++;
			P.seek_target = to;
			P.demux_eof = P.audio_done = P.video_done = false;
			P.vshown = false;
			P.clock_pts = NAN;
			pthread_cond_broadcast(&Pc);
			continue;
		}
		if (P.demux_eof || queues_full()) {
			pthread_cond_wait(&Pc, &Pm);
			continue;
		}
		pthread_mutex_unlock(&Pm);
		r = av_read_frame(P.fmt, pkt);
		pthread_mutex_lock(&Pm);
		if (P.seek_pending || P.stop) {
			av_packet_unref(pkt);
			continue;
		}
		if (r == AVERROR(EAGAIN))
			continue;
		if (r < 0) {	/* the end, or an error that ends it */
			if (r != AVERROR_EOF)
				logf_("read: %s", av_err2str(r));
			P.demux_eof = true;
			if (P.vi >= 0)
				q_put(&P.vq, NULL);
			if (P.ai >= 0)
				q_put(&P.aq, NULL);
			continue;
		}
		if (pkt->stream_index == P.vi || pkt->stream_index == P.ai) {
			AVPacket *p = av_packet_clone(pkt);

			if (p)
				q_put(pkt->stream_index == P.vi ? &P.vq : &P.aq, p);
		}
		av_packet_unref(pkt);
	}
	pthread_mutex_unlock(&Pm);
	av_packet_free(&pkt);
	return NULL;
}

/* ---- audio ---- */

/* Plays n frames of S16 stereo; false when it should stop (a seek, the end) */
static bool audio_out(const int16_t *s, int n, double pts_end, int serial)
{
	while (n > 0) {
		snd_pcm_sframes_t w, delay = 0;

		pthread_mutex_lock(&Pm);
		while (P.paused && !P.stop && P.serial == serial)
			pthread_cond_wait(&Pc, &Pm);
		if (P.stop || P.serial != serial) {
			pthread_mutex_unlock(&Pm);
			return false;
		}
		if (!P.pcm) {
			/* no device: in time with the wall clock */
			bool again;

			if (isnan(P.clock_pts))
				clock_set(pts_end - (double)n / OUT_RATE);
			while (!P.stop && P.serial == serial && !P.paused && clock_now() < pts_end - 0.05)
				wait_s(fmin(pts_end - 0.05 - clock_now(), 0.05));
			again = P.paused && !P.stop && P.serial == serial;
			pthread_mutex_unlock(&Pm);
			if (again)
				continue;
			return true;
		}
		pthread_mutex_unlock(&Pm);
		w = snd_pcm_writei(P.pcm, s, (snd_pcm_uframes_t)n);
		if (w == -EAGAIN)
			continue;
		if (w < 0) {
			if (snd_pcm_recover(P.pcm, (int)w, 1) < 0) {
				logf_("sound: %s", snd_strerror((int)w));
				return false;
			}
			continue;
		}
		s += w * 2;
		n -= (int)w;
		if (snd_pcm_delay(P.pcm, &delay) < 0)
			delay = 0;
		pthread_mutex_lock(&Pm);
		if (P.serial == serial && !P.paused)
			clock_set(pts_end - (double)(n + delay) / OUT_RATE);
		pthread_mutex_unlock(&Pm);
	}
	return true;
}

static void *audio_main(void *arg)
{
	AVFrame *f = av_frame_alloc();
	SwrContext *swr = NULL;
	AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
	int16_t *buf = NULL;
	int buf_n = 0, serial = -1;
	double next_pts = NAN;
	bool was_paused = false;

	(void)arg;
	for (;;) {
		struct qitem it;
		int r;

		pthread_mutex_lock(&Pm);
		for (;;) {
			if (P.stop)
				break;
			if (P.paused != was_paused && P.pcm) {
				/* the device holds what it has while paused */
				if (P.paused && (!P.can_pause || snd_pcm_pause(P.pcm, 1) < 0))
					snd_pcm_drop(P.pcm);
				if (!P.paused && (!P.can_pause || snd_pcm_pause(P.pcm, 0) < 0))
					snd_pcm_prepare(P.pcm);
				was_paused = P.paused;
			}
			if (P.aq.n && !P.paused)
				break;
			pthread_cond_wait(&Pc, &Pm);
		}
		if (P.stop) {
			pthread_mutex_unlock(&Pm);
			break;
		}
		it = q_get(&P.aq);
		pthread_mutex_unlock(&Pm);
		if (it.serial != serial) {	/* a seek: from there */
			avcodec_flush_buffers(P.adec);
			if (P.pcm) {
				snd_pcm_drop(P.pcm);
				snd_pcm_prepare(P.pcm);
			}
			serial = it.serial;
			next_pts = NAN;
		}
		r = avcodec_send_packet(P.adec, it.pkt);
		av_packet_free(&it.pkt);
		if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_EOF)
			continue;	/* a bad packet: the next one */
		while ((r = avcodec_receive_frame(P.adec, f)) >= 0) {
			double pts = ts_of(P.ai, f->best_effort_timestamp), end;
			int n;

			if (isnan(pts))
				pts = isnan(next_pts) ? 0 : next_pts;
			end = pts + (double)f->nb_samples / f->sample_rate;
			next_pts = end;
			pthread_mutex_lock(&Pm);
			r = serial == P.serial && end < P.seek_target;
			pthread_mutex_unlock(&Pm);
			if (r) {	/* before where it was sought to */
				av_frame_unref(f);
				continue;
			}
			if (!swr) {
				if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, OUT_RATE, &f->ch_layout,
							f->format, f->sample_rate, 0, NULL) < 0 ||
				    swr_init(swr) < 0) {
					logf_("sound: no resampler");
					swr_free(&swr);
					av_frame_unref(f);
					continue;
				}
			}
			n = swr_get_out_samples(swr, f->nb_samples);
			if (n > buf_n) {
				free(buf);
				buf = malloc((size_t)n * 4);
				buf_n = buf ? n : 0;
			}
			if (buf)
				n = swr_convert(swr, (uint8_t **)&buf, buf_n, (const uint8_t **)f->extended_data,
						f->nb_samples);
			av_frame_unref(f);
			if (buf && n > 0)
				audio_out(buf, n, end, serial);
		}
		if (r == AVERROR_EOF) {
			/* played out: the end of the sound */
			if (P.pcm)
				snd_pcm_drain(P.pcm), snd_pcm_prepare(P.pcm);
			pthread_mutex_lock(&Pm);
			if (serial == P.serial)
				P.audio_done = true;
			pthread_cond_broadcast(&Pc);
			pthread_mutex_unlock(&Pm);
			avcodec_flush_buffers(P.adec);
		}
	}
	swr_free(&swr);
	free(buf);
	av_frame_free(&f);
	return NULL;
}

/* ---- video ---- */

static struct SwsContext *vsws;
static uint8_t *vtmp;		/* a frame scaled before it is turned */
static size_t vtmp_size;

static void video_show(AVFrame *f)
{
	int turn = P.vturn, sw = f->width, sh = f->height;
	double sar = f->sample_aspect_ratio.num > 0 ? av_q2d(f->sample_aspect_ratio) : 1.0;
	double aw = sw * sar, ah = sh;
	struct rect r = turn % 180 ? fit(ah, aw, scr_w, scr_h) : fit(aw, ah, scr_w, scr_h);
	int ow = turn % 180 ? r.h : r.w, oh = turn % 180 ? r.w : r.h;
	uint8_t *frame = frame_begin(), *dst[4] = { 0 };
	int dst_stride[4] = { 0 };

	vsws = sws_getCachedContext(vsws, sw, sh, f->format, ow, oh, AV_PIX_FMT_BGR0, SWS_BILINEAR, NULL,
				    NULL, NULL);
	if (!vsws) {
		frame_end();
		return;
	}
	if (turn) {
		size_t need = (size_t)ow * oh * 4;

		if (need > vtmp_size) {
			free(vtmp);
			vtmp = malloc(need);
			vtmp_size = vtmp ? need : 0;
		}
		if (!vtmp) {
			frame_end();
			return;
		}
		dst[0] = vtmp;
		dst_stride[0] = ow * 4;
	} else {
		dst[0] = frame + (size_t)r.y * scr_stride + (size_t)r.x * 4;
		dst_stride[0] = scr_stride;
	}
	sws_scale(vsws, (const uint8_t *const *)f->data, f->linesize, 0, sh, dst, dst_stride);
	if (turn)
		turn_copy(vtmp, ow, oh, ow * 4, frame + (size_t)r.y * scr_stride + (size_t)r.x * 4, scr_stride,
			  turn);
	frame_end();
}

/* Waits for the frame's time: true to show it, false to drop it (late, a
 * seek, the end). Under Pm */
static bool video_wait(double pts, int serial)
{
	double since = now_s();

	for (;;) {
		double c, d;

		if (P.stop || P.serial != serial)
			return false;
		if (P.paused) {
			if (!P.vshown)
				return true;	/* sought while paused: the picture there */
			pthread_cond_wait(&Pc, &Pm);
			continue;
		}
		/* without sound (or after its end, or when none comes) the
		 * video sets the time */
		if (isnan(P.clock_pts) &&
		    (P.ai < 0 || P.audio_done || (!P.aq.n && now_s() - since > 0.5)))
			clock_set(pts);
		c = clock_now();
		if (isnan(c)) {		/* the sound is not playing yet */
			wait_s(0.01);
			continue;
		}
		d = pts - c;
		if (d > 0.003) {
			wait_s(fmin(d, 0.05));
			continue;
		}
		return -d < LATE_DROP || !P.vshown || now_s() - P.vlast_shown > SHOW_AT_LEAST;
	}
}

static void *video_main(void *arg)
{
	AVFrame *f = av_frame_alloc();
	int serial = -1;
	double next_pts = NAN, dur = 0;
	AVRational fr = av_guess_frame_rate(P.fmt, P.fmt->streams[P.vi], NULL);

	(void)arg;
	dur = fr.num > 0 ? av_q2d(av_inv_q(fr)) : 1.0 / 25;
	for (;;) {
		struct qitem it;
		int r;

		pthread_mutex_lock(&Pm);
		while (!P.stop && !P.vq.n)
			pthread_cond_wait(&Pc, &Pm);
		if (P.stop) {
			pthread_mutex_unlock(&Pm);
			break;
		}
		it = q_get(&P.vq);
		pthread_mutex_unlock(&Pm);
		if (it.serial != serial) {
			avcodec_flush_buffers(P.vdec);
			serial = it.serial;
			next_pts = NAN;
		}
		r = avcodec_send_packet(P.vdec, it.pkt);
		av_packet_free(&it.pkt);
		if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_EOF)
			continue;
		while ((r = avcodec_receive_frame(P.vdec, f)) >= 0) {
			double pts = ts_of(P.vi, f->best_effort_timestamp);
			bool show, early;

			if (isnan(pts))
				pts = isnan(next_pts) ? 0 : next_pts;
			next_pts = pts + (f->duration > 0 ? ts_of(P.vi, f->duration) : dur);
			pthread_mutex_lock(&Pm);
			early = serial == P.serial && pts < P.seek_target - dur / 2;	/* before the seek's place */
			show = !early && video_wait(pts, serial);
			if (show) {
				P.vshown = true;
				P.vlast_shown = now_s();
				P.shown++;
			} else if (!early && serial == P.serial && !P.stop) {
				P.dropped++;
			}
			pthread_mutex_unlock(&Pm);
			if (show)
				video_show(f);
			av_frame_unref(f);
		}
		if (r == AVERROR_EOF) {
			pthread_mutex_lock(&Pm);
			if (serial == P.serial)
				P.video_done = true;
			pthread_cond_broadcast(&Pc);
			pthread_mutex_unlock(&Pm);
			avcodec_flush_buffers(P.vdec);
		}
	}
	av_frame_free(&f);
	return NULL;
}

/* ---- pictures (and the cover of a sound file) ------------------------------ */

static struct {
	uint8_t *px;		/* XRGB, upright */
	int w, h;		/* kept: at most WORK_SIDE, WORK_PIXELS */
	int ow, oh;		/* the picture's own size, upright */
	double zoom;		/* times the fitting size: 1 fits the screen */
	double cx, cy;		/* the middle of what is shown, in px */
	int held;		/* GP_BIT()s of the D-pad held */
	double moved_at;
	float axes[GP_AXIS_COUNT];	/* the sticks: the left moves, the right zooms */
	double stick_at;	/* when they moved it last */
} pic;

/* A and X go from one of these to the next (the sticks go between them) */
static const double zooms[] = { 1, 1.5, 2, 3, 4, 6, 8, 12, 16 };
#define NZOOMS ((int)(sizeof(zooms) / sizeof(zooms[0])))

static void pic_free(void)
{
	float axes[GP_AXIS_COUNT];

	memcpy(axes, pic.axes, sizeof(axes));	/* the sticks stay where they are */
	free(pic.px);
	memset(&pic, 0, sizeof(pic));
	memcpy(pic.axes, axes, sizeof(axes));
}

/* The picture's pixels: XRGB, made smaller if it is very big, turned upright */
static int pic_take(const AVFrame *f, int turn)
{
	int w = f->width, h = f->height;
	double s = 1;
	struct SwsContext *sws;
	uint8_t *px, *dst[4] = { 0 };
	int ds[4] = { 0 };

	if (w <= 0 || h <= 0)
		return AVERROR_INVALIDDATA;
	if (w > WORK_SIDE || h > WORK_SIDE)
		s = fmin((double)WORK_SIDE / w, (double)WORK_SIDE / h);
	if ((double)w * h * s * s > WORK_PIXELS)
		s = sqrt((double)WORK_PIXELS / ((double)w * h));
	w = (int)fmax(1, lrint(w * s));
	h = (int)fmax(1, lrint(h * s));
	px = malloc((size_t)w * h * 4);
	sws = sws_getContext(f->width, f->height, f->format, w, h, AV_PIX_FMT_BGR0,
			     s < 1 ? SWS_AREA : SWS_POINT, NULL, NULL, NULL);
	if (!px || !sws) {
		free(px);
		sws_freeContext(sws);
		return AVERROR(ENOMEM);
	}
	dst[0] = px;
	ds[0] = w * 4;
	sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dst, ds);
	sws_freeContext(sws);
	pic_free();
	pic.px = px;
	pic.w = w;
	pic.h = h;
	pic.ow = f->width;
	pic.oh = f->height;
	if (turn) {
		uint8_t *t = malloc((size_t)w * h * 4);

		if (t) {
			turn_copy(px, w, h, w * 4, t, (turn % 180 ? h : w) * 4, turn);
			free(px);
			pic.px = t;
			if (turn % 180) {
				pic.w = h;
				pic.h = w;
				pic.ow = f->height;
				pic.oh = f->width;
			}
		}
	}
	pic.zoom = 1;
	pic.cx = pic.w / 2.0;
	pic.cy = pic.h / 2.0;
	return 0;
}

/* Screen pixels per kept pixel at the zoom */
static double pic_scale(void)
{
	struct rect r = fit(pic.w, pic.h, scr_w, scr_h);

	return (double)r.w / pic.w * pic.zoom;
}

static void pic_clamp(void)
{
	double s = pic_scale(), hw = scr_w / s / 2, hh = scr_h / s / 2;

	pic.cx = hw * 2 >= pic.w ? pic.w / 2.0 : fmin(fmax(pic.cx, hw), pic.w - hw);
	pic.cy = hh * 2 >= pic.h ? pic.h / 2.0 : fmin(fmax(pic.cy, hh), pic.h - hh);
}

static void pic_show(void)
{
	uint8_t *frame = frame_begin();
	double s;
	int x0, y0, cw, ch, dw, dh, dx, dy;
	struct SwsContext *sws;
	const uint8_t *src[4] = { 0 };
	int ss[4] = { 0 };
	uint8_t *dst[4] = { 0 };
	int ds[4] = { 0 };

	if (!pic.px) {
		frame_end();
		return;
	}
	pic_clamp();
	s = pic_scale();
	/* the part of the picture on the screen, and where it goes */
	cw = (int)fmin(pic.w, ceil(scr_w / s));
	ch = (int)fmin(pic.h, ceil(scr_h / s));
	x0 = (int)fmax(0, fmin(pic.w - cw, lrint(pic.cx - cw / 2.0)));
	y0 = (int)fmax(0, fmin(pic.h - ch, lrint(pic.cy - ch / 2.0)));
	dw = (int)fmin(scr_w, lrint(cw * s));
	dh = (int)fmin(scr_h, lrint(ch * s));
	dw = dw < 1 ? 1 : dw;
	dh = dh < 1 ? 1 : dh;
	dx = (scr_w - dw) / 2;
	dy = (scr_h - dh) / 2;
	/* smaller: the mean of the pixels (fast and smooth), bigger: sharp */
	sws = sws_getContext(cw, ch, AV_PIX_FMT_BGR0, dw, dh, AV_PIX_FMT_BGR0,
			     s >= 2 ? SWS_POINT : s < 1 ? SWS_AREA : SWS_BICUBIC, NULL, NULL, NULL);
	if (sws) {
		src[0] = pic.px + ((size_t)y0 * pic.w + x0) * 4;
		ss[0] = pic.w * 4;
		dst[0] = frame + (size_t)dy * scr_stride + (size_t)dx * 4;
		ds[0] = scr_stride;
		sws_scale(sws, src, ss, 0, ch, dst, ds);
		sws_freeContext(sws);
	}
	frame_end();
}

/* The first picture of stream s: decoded from pkt (a cover) or read from the file */
static int pic_decode(AVStream *s, const AVPacket *cover)
{
	const AVCodec *codec = avcodec_find_decoder(s->codecpar->codec_id);
	AVCodecContext *dec = codec ? avcodec_alloc_context3(codec) : NULL;
	AVPacket *pkt = av_packet_alloc();
	AVFrame *f = av_frame_alloc();
	int r = AVERROR_DECODER_NOT_FOUND, got = 0;

	if (!dec || !pkt || !f)
		goto out;
	if ((r = avcodec_parameters_to_context(dec, s->codecpar)) < 0 || (r = avcodec_open2(dec, codec, NULL)) < 0)
		goto out;
	if (cover) {
		r = avcodec_send_packet(dec, cover);
		if (r >= 0)
			avcodec_send_packet(dec, NULL);	/* what it holds */
		r = avcodec_receive_frame(dec, f);
		got = r >= 0;
	}
	for (bool eof = false; !cover && !got;) {
		r = avcodec_receive_frame(dec, f);
		if (r >= 0) {
			got = 1;
			break;
		}
		if (r != AVERROR(EAGAIN) || eof)
			break;
		r = av_read_frame(P.fmt, pkt);
		if (r < 0) {
			eof = true;
			avcodec_send_packet(dec, NULL);
			continue;
		}
		if (pkt->stream_index == s->index)
			avcodec_send_packet(dec, pkt);
		av_packet_unref(pkt);
	}
	if (got)
		r = pic_take(f, upright(f, s));
out:
	av_frame_free(&f);
	av_packet_free(&pkt);
	avcodec_free_context(&dec);
	return r;
}

/* ---- a file opened, closed ------------------------------------------------------ */

static enum media_kind kind;
static enum media_state state;
static double duration = -1;	/* s */

static void set_error(const char *what, int err)
{
	state = MEDIA_ERROR;
	status_begin();
	st->state = MEDIA_ERROR;
	snprintf(st->error, sizeof(st->error), "%s%s%s", what, err ? ": " : "", err ? av_err2str(err) : "");
	status_end();
	logf_("%s", st->error);
}

static AVCodecContext *open_decoder(int stream, int threads)
{
	AVStream *s = P.fmt->streams[stream];
	const AVCodec *codec = avcodec_find_decoder(s->codecpar->codec_id);
	AVCodecContext *c = codec ? avcodec_alloc_context3(codec) : NULL;

	if (!c)
		return NULL;
	c->thread_count = threads;
	if (threads != 1)
		c->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
	if (avcodec_parameters_to_context(c, s->codecpar) < 0) {
		avcodec_free_context(&c);
		return NULL;
	}
	c->pkt_timebase = s->time_base;
	if (avcodec_open2(c, codec, NULL) < 0)
		avcodec_free_context(&c);
	return c;
}

static const char *pcm_name;

static void open_sound(void)
{
	int r;
	snd_pcm_hw_params_t *hw;

	if (!pcm_name)
		return;
	r = snd_pcm_open(&P.pcm, pcm_name, SND_PCM_STREAM_PLAYBACK, 0);
	if (r < 0) {
		logf_("sound %s: %s", pcm_name, snd_strerror(r));
		P.pcm = NULL;
		return;
	}
	r = snd_pcm_set_params(P.pcm, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 2, OUT_RATE, 1,
			       OUT_LATENCY_US);
	if (r < 0) {
		logf_("sound %s: %s", pcm_name, snd_strerror(r));
		snd_pcm_close(P.pcm);
		P.pcm = NULL;
		return;
	}
	snd_pcm_hw_params_alloca(&hw);
	P.can_pause = snd_pcm_hw_params_current(P.pcm, hw) == 0 && snd_pcm_hw_params_can_pause(hw);
}

static bool is_picture_format(const AVFormatContext *fmt)
{
	const char *n = fmt->iformat->name;

	return !strcmp(n, "image2") || strstr(n, "_pipe") != NULL;
}

static void title_of(void)
{
	const AVDictionaryEntry *t = av_dict_get(P.fmt->metadata, "title", NULL, AV_DICT_IGNORE_SUFFIX);
	const AVDictionaryEntry *a = av_dict_get(P.fmt->metadata, "artist", NULL, AV_DICT_IGNORE_SUFFIX);

	if (!t && P.ai >= 0)
		t = av_dict_get(P.fmt->streams[P.ai]->metadata, "title", NULL, 0);
	snprintf(st->title, sizeof(st->title), "%s%s%s", a ? a->value : "", a && t ? " - " : "",
		 t ? t->value : "");
}

static void media_close(void)
{
	if (P.vi >= 0 && P.threads)
		logf_("%u frames shown, %u dropped (late)", P.shown, P.dropped);
	if (P.threads) {
		pthread_mutex_lock(&Pm);
		P.stop = true;
		pthread_cond_broadcast(&Pc);
		pthread_mutex_unlock(&Pm);
		pthread_join(P.demux_t, NULL);
		if (P.ai >= 0)
			pthread_join(P.audio_t, NULL);
		if (P.vi >= 0)
			pthread_join(P.video_t, NULL);
		P.threads = false;
	}
	q_flush(&P.vq);
	q_flush(&P.aq);
	if (P.pcm) {
		snd_pcm_drop(P.pcm);
		snd_pcm_close(P.pcm);
	}
	avcodec_free_context(&P.vdec);
	avcodec_free_context(&P.adec);
	avformat_close_input(&P.fmt);
	sws_freeContext(vsws);
	vsws = NULL;
	pic_free();
	memset(&P, 0, sizeof(P));
	P.vi = P.ai = -1;
	P.clock_pts = NAN;
}

static void media_open(const char *path)
{
	int r, vi, ai;

	media_close();
	kind = media_kind_of(path);
	state = MEDIA_OPENING;
	duration = -1;
	status_begin();
	st->magic = MEDIA_STATUS_MAGIC;
	st->kind = kind;
	st->state = MEDIA_OPENING;
	st->pos_ms = 0;
	st->dur_ms = -1;
	st->width = st->height = st->zoom_pct = 0;
	st->index = (uint32_t)cur_file + 1;
	st->count = (uint32_t)nfiles;
	snprintf(st->path, sizeof(st->path), "%s", path);
	st->title[0] = st->error[0] = '\0';
	status_end();
	frame_begin();	/* black while it opens */
	frame_end();

	if ((r = avformat_open_input(&P.fmt, path, NULL, NULL)) < 0) {
		set_error("open", r);
		return;
	}
	if ((r = avformat_find_stream_info(P.fmt, NULL)) < 0)
		logf_("stream info: %s", av_err2str(r));
	vi = av_find_best_stream(P.fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
	ai = av_find_best_stream(P.fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
	if (vi < 0 && ai < 0) {
		set_error("no picture, no sound", 0);
		return;
	}
	if (P.fmt->duration > 0)
		duration = (double)P.fmt->duration / AV_TIME_BASE;
	/* what it is by what is inside, not by the name */
	if (vi >= 0 && (is_picture_format(P.fmt) || (ai < 0 && P.fmt->streams[vi]->nb_frames == 1)))
		kind = MEDIA_IMAGE;
	else if (vi >= 0 && !(P.fmt->streams[vi]->disposition & AV_DISPOSITION_ATTACHED_PIC))
		kind = MEDIA_VIDEO;
	else
		kind = MEDIA_AUDIO;

	if (kind == MEDIA_IMAGE) {
		r = pic_decode(P.fmt->streams[vi], NULL);
		if (r < 0) {
			set_error("picture", r);
			return;
		}
		state = MEDIA_PLAYING;
		pic_show();
	} else {
		AVStream *vs = vi >= 0 ? P.fmt->streams[vi] : NULL;

		if (kind == MEDIA_AUDIO && vs && pic_decode(vs, &vs->attached_pic) == 0)
			pic_show();	/* the cover */
		P.ai = ai;
		P.vi = kind == MEDIA_VIDEO ? vi : -1;
		if (P.vi >= 0 && !(P.vdec = open_decoder(P.vi, 0))) {
			set_error("video decoder", AVERROR_DECODER_NOT_FOUND);
			return;
		}
		if (P.ai >= 0 && !(P.adec = open_decoder(P.ai, 1))) {
			logf_("no decoder for the sound");
			P.ai = -1;
		}
		if (P.vi < 0 && P.ai < 0) {
			set_error("audio decoder", AVERROR_DECODER_NOT_FOUND);
			return;
		}
		if (P.ai >= 0)
			open_sound();
		if (P.vi >= 0)
			P.vturn = upright(NULL, P.fmt->streams[P.vi]);
		P.clock_pts = NAN;
		pthread_create(&P.demux_t, NULL, demux_main, NULL);
		if (P.ai >= 0)
			pthread_create(&P.audio_t, NULL, audio_main, NULL);
		if (P.vi >= 0)
			pthread_create(&P.video_t, NULL, video_main, NULL);
		P.threads = true;
		state = MEDIA_PLAYING;
	}
	status_begin();
	st->kind = kind;
	st->state = state;
	st->dur_ms = duration > 0 ? (int64_t)(duration * 1000) : -1;
	if (pic.px) {	/* a picture, a cover */
		st->width = (uint32_t)pic.ow;
		st->height = (uint32_t)pic.oh;
	} else if (P.vi >= 0) {
		st->width = (uint32_t)P.vdec->width;
		st->height = (uint32_t)P.vdec->height;
	}
	title_of();
	status_end();
	logf_("%s: %s, %s%s%s", path, P.fmt->iformat->name,
	      kind == MEDIA_IMAGE ? "picture" : kind == MEDIA_VIDEO ? "video" : "sound",
	      P.ai >= 0 && !P.pcm ? " (silent)" : "", P.vturn ? " (turned)" : "");
}

/* ---- the buttons ----------------------------------------------------------- */

static void seek_by(double ds)
{
	double to;

	if (state == MEDIA_ERROR || kind == MEDIA_IMAGE || !P.threads)
		return;
	pthread_mutex_lock(&Pm);
	to = P.seek_pending ? P.seek_to : clock_now();
	if (isnan(to))
		to = P.seek_target;
	to += ds;
	if (duration > 0 && to > duration - 1)
		to = duration - 1;
	if (to < 0)
		to = 0;
	P.seek_pending = true;
	P.seek_to = to;
	P.clock_pts = NAN;
	pthread_cond_broadcast(&Pc);
	pthread_mutex_unlock(&Pm);
	if (state == MEDIA_ENDED)
		state = MEDIA_PLAYING;
}

static void set_paused(bool on)
{
	pthread_mutex_lock(&Pm);
	if (P.paused != on) {
		double c = clock_now();

		P.paused = on;
		if (!isnan(c))
			clock_set(c);
	}
	pthread_cond_broadcast(&Pc);
	pthread_mutex_unlock(&Pm);
	state = on ? MEDIA_PAUSED : MEDIA_PLAYING;
}

static void step_file(int d)
{
	if (nfiles < 2)
		return;
	cur_file = (cur_file + d + nfiles) % nfiles;
	media_open(files[cur_file]);
}

/* The most: 16 screen pixels to one of the picture's */
static double zoom_max(void)
{
	return pic.ow > 0 ? fmax(1, 16.0 * pic.ow / fit(pic.w, pic.h, scr_w, scr_h).w) : 1;
}

static bool zoomed(void)
{
	return pic.zoom > 1.0001;
}

static void zoom_to(double z)
{
	z = fmin(fmax(z, 1), zoom_max());
	if (fabs(z - pic.zoom) < 1e-6)
		return;
	pic.zoom = z;
	pic_show();
}

/* A: the next of zooms[] above, X: the one below (from wherever a stick left it) */
static void zoom_step(int dir)
{
	double z = dir > 0 ? zoom_max() : 1;

	for (int i = 0; i < NZOOMS; i++) {
		if (dir > 0 && zooms[i] > pic.zoom * 1.001) {
			z = fmin(zooms[i], z);
			break;
		}
		if (dir < 0 && zooms[i] < pic.zoom / 1.001)
			z = zooms[i];
	}
	zoom_to(z);
}

/* The sticks over a picture: the right one up bigger, down smaller, the
 * left one moves a bigger picture, both as far as they are pushed */
static bool sticks_held(void)
{
	return fabs(pic.axes[GP_AXIS_RY]) > STICK_DEAD || fabs(pic.axes[GP_AXIS_LX]) > STICK_DEAD ||
	       fabs(pic.axes[GP_AXIS_LY]) > STICK_DEAD;
}

static void pic_sticks(void)
{
	double t = now_s(), dt = fmin(t - pic.stick_at, 0.1), s, ocx = pic.cx, ocy = pic.cy, z = pic.zoom;
	float ry = pic.axes[GP_AXIS_RY], lx = pic.axes[GP_AXIS_LX], ly = pic.axes[GP_AXIS_LY];

	if (!pic.px || !sticks_held()) {
		pic.stick_at = t;
		return;
	}
	if (t - pic.stick_at < STICK_MS / 1000.0)
		return;
	pic.stick_at = t;
	if (fabs(ry) > STICK_DEAD)
		z = fmin(fmax(pic.zoom * exp2(-ry * dt / ZOOM_DOUBLE_S), 1), zoom_max());
	if (zoomed()) {
		s = pic_scale();
		if (fabs(lx) > STICK_DEAD)
			pic.cx += lx * dt * PAN_SCREENS_S * scr_w / s;
		if (fabs(ly) > STICK_DEAD)
			pic.cy += ly * dt * PAN_SCREENS_S * scr_w / s;
		pic_clamp();
	}
	if (fabs(z - pic.zoom) > 1e-6) {
		pic.zoom = z;
		pic_show();
	} else if (pic.cx != ocx || pic.cy != ocy) {
		pic_show();
	}
}

static void turn_picture(void)
{
	uint8_t *t = pic.px ? malloc((size_t)pic.w * pic.h * 4) : NULL;
	int ow = pic.ow;

	if (!t)
		return;
	turn_copy(pic.px, pic.w, pic.h, pic.w * 4, t, pic.h * 4, 90);
	free(pic.px);
	pic.px = t;
	pic.ow = pic.oh;
	pic.oh = ow;
	ow = pic.w;
	pic.w = pic.h;
	pic.h = ow;
	pic.zoom = 1;
	pic.cx = pic.w / 2.0;
	pic.cy = pic.h / 2.0;
	pic_show();
}

/* Moves a bigger picture while a D-pad button is held */
static void pic_pan(void)
{
	double s, step, t = now_s();
	double ocx = pic.cx, ocy = pic.cy;

	if (!pic.held || !zoomed())
		return;
	if (t - pic.moved_at < PAN_MS / 1000.0)
		return;
	pic.moved_at = t;
	s = pic_scale();
	step = fmin(scr_w, scr_h) / s / 12;
	if (pic.held & GP_BIT(GP_LEFT))
		pic.cx -= step;
	if (pic.held & GP_BIT(GP_RIGHT))
		pic.cx += step;
	if (pic.held & GP_BIT(GP_UP))
		pic.cy -= step;
	if (pic.held & GP_BIT(GP_DOWN))
		pic.cy += step;
	pic_clamp();
	if (pic.cx != ocx || pic.cy != ocy)
		pic_show();
}

/* A seek button held: again after a while */
static struct {
	int button;		/* GP_NONE: none */
	double next;
} rep = { GP_NONE, 0 };

static void seek_button(int b)
{
	switch (b) {
	case GP_LEFT:  seek_by(-10); break;
	case GP_RIGHT: seek_by(10); break;
	case GP_DOWN:  seek_by(-60); break;
	case GP_UP:    seek_by(60); break;
	}
}

static void on_button(int b, bool pressed)
{
	bool dpad = b == GP_UP || b == GP_DOWN || b == GP_LEFT || b == GP_RIGHT;

	if (kind == MEDIA_IMAGE && dpad) {
		if (pressed)
			pic.held |= GP_BIT(b);
		else
			pic.held &= ~GP_BIT(b);
	}
	if (!pressed) {
		if (rep.button == b)
			rep.button = GP_NONE;
		return;
	}
	if (b == GP_L1 || b == GP_R1) {
		step_file(b == GP_L1 ? -1 : 1);
		return;
	}
	if (state == MEDIA_ERROR || state == MEDIA_OPENING) {
		if (b == GP_LEFT || b == GP_RIGHT)
			step_file(b == GP_LEFT ? -1 : 1);
		return;
	}
	if (kind == MEDIA_IMAGE) {
		switch (b) {
		case GP_A: zoom_step(1); break;
		case GP_X: zoom_step(-1); break;
		case GP_Y: turn_picture(); break;
		case GP_LEFT:
		case GP_RIGHT:
			if (!zoomed())
				step_file(b == GP_LEFT ? -1 : 1);
			else
				pic_pan();
			break;
		case GP_UP:
		case GP_DOWN:
			pic_pan();
			break;
		}
		return;
	}
	if (b == GP_A) {
		if (state == MEDIA_ENDED) {
			pthread_mutex_lock(&Pm);
			P.seek_pending = true;
			P.seek_to = 0;
			pthread_cond_broadcast(&Pc);
			pthread_mutex_unlock(&Pm);
			set_paused(false);
		} else {
			set_paused(state != MEDIA_PAUSED);
		}
		return;
	}
	if (dpad) {
		seek_button(b);
		rep.button = b;
		rep.next = now_s() + REPEAT_FIRST_MS / 1000.0;
	}
}

/* ---- the state, now and then ------------------------------------------------- */

static void tick(void)
{
	double pos = 0;
	bool ended = false;

	if (kind == MEDIA_IMAGE) {
		pic_pan();
		pic_sticks();
		status_begin();
		st->zoom_pct = zoomed() ? (uint32_t)lrint(pic_scale() * pic.w / pic.ow * 100) : 0;
		st->width = (uint32_t)pic.ow;
		st->height = (uint32_t)pic.oh;
		status_end();
		return;
	}
	if (rep.button != GP_NONE && now_s() >= rep.next) {
		seek_button(rep.button);
		rep.next = now_s() + REPEAT_MS / 1000.0;
	}
	if (P.threads) {
		pthread_mutex_lock(&Pm);
		pos = P.seek_pending ? P.seek_to : clock_now();
		if (isnan(pos))
			pos = P.seek_target;
		ended = !P.seek_pending && P.demux_eof && (P.vi < 0 || P.video_done) &&
			(P.ai < 0 || P.audio_done);
		pthread_mutex_unlock(&Pm);
	}
	if (ended && state == MEDIA_PLAYING) {
		if (kind == MEDIA_AUDIO && cur_file + 1 < nfiles) {
			step_file(1);	/* the next song */
			return;
		}
		state = MEDIA_ENDED;
		if (duration > 0)
			pos = duration;
	}
	if (duration > 0 && pos > duration)
		pos = duration;
	status_begin();
	st->state = state;
	st->pos_ms = (int64_t)(pos * 1000);
	status_end();
}

int main(int argc, char **argv)
{
	const char *path = NULL;
	pthread_condattr_t ca;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-pcm") && i + 1 < argc)
			pcm_name = argv[++i];
		else
			path = argv[i];
	}
	if (!path) {
		fprintf(stderr, "usage: %s [-pcm DEVICE] FILE\n", argv[0]);
		return 2;
	}
	if (game_link_open(&link_, false) < 0) {
		fprintf(stderr, "%s: not started by bare_app\n", argv[0]);
		return 2;
	}
	signal(SIGPIPE, SIG_IGN);
	av_log_set_level(AV_LOG_ERROR);
	scr_w = (int)link_.shm->width;
	scr_h = (int)link_.shm->height;
	scr_stride = (int)link_.shm->stride;
	st = game_shm_user(link_.shm);
	pthread_mutex_init(&Pm, NULL);
	pthread_condattr_init(&ca);
	pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
	pthread_cond_init(&Pc, &ca);
	P.vi = P.ai = -1;
	P.clock_pts = NAN;

	list_files(path);
	media_open(files[cur_file]);
	for (;;) {
		struct pollfd pfd = { .fd = GAME_IPC_SOCK, .events = POLLIN };
		struct game_msg m;
		int r;

		poll(&pfd, 1, kind == MEDIA_IMAGE && sticks_held() ? STICK_MS :
			 kind == MEDIA_IMAGE && pic.held ? PAN_MS : 50);
		while ((r = game_link_recv(&m)) > 0) {
			if (m.type == GAME_MSG_BUTTON)
				on_button(m.code, m.pressed);
			else if (m.type == GAME_MSG_AXIS && m.code < GP_AXIS_COUNT)
				pic.axes[m.code] = (float)m.value / GAME_AXIS_MAX;
		}
		if (r < 0)
			break;	/* bare_app is gone */
		tick();
	}
	media_close();
	return 0;
}
