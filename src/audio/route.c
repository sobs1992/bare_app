/*
 * The loopback's sound to where it is heard (route.h). One thread reads
 * the capture side; the output is the thread's alone:
 *
 *   the device: it starts with PASS_LEAD frames of silence in hand
 *   (pcm_alsa's lead), and the frames it still holds when a chunk comes
 *   are kept between PASS_LOW and PASS_HIGH (its buffer is 2048) against
 *   the two clocks (the loopback's timer and the device's): the least of
 *   them over PASS_WINDOW chunks out of that range, a frame a chunk is
 *   added or left out over the next window;
 *
 *   the headphones: bluealsa reads its FIFO at the headphones' pace,
 *   which is our clock's (A2DP is paced by the source). The FIFO starts
 *   with HP_LEAD_MS of silence; a chunk that would leave more than
 *   HP_FIFO_MAX_MS in it is dropped (a late start, a hiccup of bluealsa:
 *   the delay never grows). The sound is taken to their rate (linear) and
 *   channels, at the volume.
 *
 * An output that fails (the device busy: a game plays to it itself; the
 * headphones gone) is tried again RETRY_MS later; meanwhile the sound goes
 * to the device if it can.
 *
 * Sound comes while the loopback's playback side runs (its substream 0,
 * the one the capture side hears: /proc/asound/cardN/pcm0p/sub0/status).
 * The capture side gives silence in time whether anybody plays or not,
 * so what it gives tells nothing.
 */
#include "route.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/log.h"
#include "core/util.h"
#include "drivers/pcm_alsa.h"

#define TAG "route"
#define CHUNK 480		/* frames: 10 ms */
#define IDLE_MS 1000		/* no sound that long: the output closes */
#define RETRY_MS 2000
#define PASS_LEAD 960		/* 20 ms */
#define PASS_LOW 480
#define PASS_HIGH 1440
#define PASS_WINDOW 25		/* chunks: 250 ms */
#define HP_LEAD_MS 40
#define HP_FIFO_MAX_MS 80
#define HP_RATE_MIN 8000
#define HP_RATE_MAX 96000

static struct {
	pthread_mutex_t lock;	/* what other threads set */
	pthread_mutex_t cb_lock;	/* the listener: held while it runs */
	pthread_t thread;
	bool thread_on;
	atomic_bool running;
	uint32_t users;
	char play[32], capture[32];
	char device[64];
	float device_gain;	/* the device's headroom (route_set_device()) */
	void *cap;
	int status_fd;		/* the playback side's status in procfs, -1 none */
	route_listener cb;
	void *cb_ud;
	route_opener opener;
	char hp_path[128];
	int hp_rate, hp_channels;
	unsigned hp_seq;	/* changes with every route_set_headphones() */
	atomic_uint_least64_t hp_heard;	/* now_ms() of the last sound to them, 0 none */
	atomic_int volume;
} rt = { .lock = PTHREAD_MUTEX_INITIALIZER, .cb_lock = PTHREAD_MUTEX_INITIALIZER, .status_fd = -1,
	 .volume = 100 };

/* The output, the route thread's */
struct out {
	struct pcm_alsa_params dev_params;
	void *dev;
	uint64_t dev_retry;
	int least, chunks, step;
	int hp_pcm, hp_ctrl;
	unsigned hp_seq;	/* of what is open */
	int hp_rate, hp_channels;
	uint64_t hp_retry;
	unsigned hp_failed_seq;	/* the headphones that failed to open */
	struct route_resampler rs;
	int16_t conv[2 * (CHUNK * HP_RATE_MAX / ROUTE_RATE + 4)];
};

/* ---- the loopback ----------------------------------------------------------- */

static int loopback_card(void)
{
	FILE *f = fopen("/proc/asound/cards", "re");
	char line[160];
	int card = -1, n;

	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f))
		if (sscanf(line, " %d [", &n) == 1 && strstr(line, "Loopback")) {
			card = n;
			break;
		}
	fclose(f);
	return card;
}

int route_loopback(char *play, char *capture, size_t size)
{
	int card = loopback_card();

	if (card < 0) {
		char *argv[] = { "modprobe", "snd-aloop", NULL };
		extern char **environ;
		pid_t pid;
		int status;

		if (posix_spawnp(&pid, "modprobe", NULL, NULL, argv, environ) == 0)
			waitpid(pid, &status, 0);
		card = loopback_card();
	}
	if (card < 0)
		return -1;
	snprintf(play, size, "/dev/snd/pcmC%dD0p", card);
	snprintf(capture, size, "/dev/snd/pcmC%dD1c", card);
	return 0;
}

/* ---- the headphones' samples ------------------------------------------------- */

float route_gain(int percent)
{
	float v = (float)CLAMP(percent, 0, 100) / 100;

	return v * v * v;	/* about as loud by ear as the mixer's steps */
}

static int16_t scale(float v)
{
	return (int16_t)lrintf(CLAMP(v, -32768.0f, 32767.0f));
}

int route_resample(struct route_resampler *r, const int16_t *in, int n, int16_t *out, int max, int rate,
		   int channels, float gain)
{
	double step = (double)ROUTE_RATE / rate;
	int k = 0;

	/* input frames: r->prev at -1, then in[0..n-1]; each output frame
	 * between the two around its position */
	while (k < max && r->pos <= n - 1) {
		int i = (int)floor(r->pos);
		float f = (float)(r->pos - i), l, rr;
		const int16_t *a = i < 0 ? r->prev : &in[2 * i], *b = &in[2 * (i + 1)];

		if (i + 1 > n - 1)
			b = a;		/* the very last frame: no next one in this chunk */
		l = (a[0] + (b[0] - a[0]) * f) * gain;
		rr = (a[1] + (b[1] - a[1]) * f) * gain;
		if (channels == 1) {
			out[k] = scale((l + rr) / 2);
		} else {
			out[2 * k] = scale(l);
			out[2 * k + 1] = scale(rr);
		}
		k++;
		r->pos += step;
	}
	r->pos -= n;
	if (n > 0) {
		r->prev[0] = in[2 * (n - 1)];
		r->prev[1] = in[2 * (n - 1) + 1];
	}
	return k;
}

/* ---- the output ------------------------------------------------------------- */

/* A frame more (step 1) or less (-1) in a chunk of n frames, where the two
 * neighbours differ least (the seam is not heard); returns the new count */
static int pass_adjust(int16_t *b, int n, int step)
{
	int best = 0, best_d = 1 << 30, i;

	for (i = 0; i + 1 < n; i++) {
		int d = abs(b[2 * i] - b[2 * i + 2]) + abs(b[2 * i + 1] - b[2 * i + 3]);

		if (d < best_d) {
			best_d = d;
			best = i;
		}
	}
	if (step > 0) {			/* frame best twice */
		memmove(b + 2 * (best + 1), b + 2 * best, (size_t)(n - best) * 2 * sizeof(*b));
		return n + 1;
	}
	memmove(b + 2 * best, b + 2 * (best + 1), (size_t)(n - best - 1) * 2 * sizeof(*b));
	return n - 1;
}

static void dev_close(struct out *o)
{
	if (!o->dev)
		return;
	pcm_alsa.close(o->dev);
	o->dev = NULL;
}

static void dev_write(struct out *o, const int16_t *buf, int n)
{
	int16_t out[2 * (CHUNK + 1)];
	int held, rate = ROUTE_RATE;

	if (!o->dev && o->dev_params.device && now_ms() >= o->dev_retry) {
		/* busy while a game plays to it itself */
		o->dev = pcm_alsa.open(&o->dev_params, &rate);
		if (o->dev && rate != ROUTE_RATE)
			dev_close(o);
		o->dev_retry = now_ms() + RETRY_MS;
		o->least = 1 << 30;
		o->chunks = o->step = 0;
	}
	if (!o->dev)
		return;
	held = pcm_alsa.delay(o->dev);
	/* -1: not running (opened, ran dry): the lead comes first */
	if (held >= 0 && held < o->least)
		o->least = held;
	if (++o->chunks >= PASS_WINDOW) {
		o->step = o->least == 1 << 30 ? 0 : o->least < PASS_LOW ? 1 : o->least > PASS_HIGH ? -1 : 0;
		o->chunks = 0;
		o->least = 1 << 30;
	}
	n = MIN(n, CHUNK);
	memcpy(out, buf, (size_t)n * 2 * sizeof(*buf));
	if (o->step)
		n = pass_adjust(out, n, o->step);
	if (pcm_alsa.write(o->dev, out, n) < 0)
		dev_close(o);
}

static void hp_close(struct out *o)
{
	if (o->hp_pcm < 0)
		return;
	close(o->hp_pcm);
	if (o->hp_ctrl >= 0)
		close(o->hp_ctrl);
	o->hp_pcm = o->hp_ctrl = -1;
	LOGI(TAG, "headphones closed");
}

/* What may go into the FIFO now, bytes */
static int hp_room(const struct out *o, int bytes)
{
	int queued = 0, max = o->hp_rate * HP_FIFO_MAX_MS / 1000 * o->hp_channels * 2;

	if (ioctl(o->hp_pcm, FIONREAD, &queued) < 0)
		queued = 0;
	return queued + bytes <= max;
}

/* 0, or -1: they are gone */
static int hp_write(struct out *o, const int16_t *buf, int n)
{
	int k = route_resample(&o->rs, buf, n, o->conv, (int)(sizeof(o->conv) / sizeof(o->conv[0]) / 2),
			       o->hp_rate, o->hp_channels, route_gain(atomic_load(&rt.volume)));
	size_t bytes = (size_t)k * (size_t)o->hp_channels * sizeof(int16_t);
	ssize_t w;

	if (!k || !hp_room(o, (int)bytes))
		return 0;	/* dropped: the delay stays put */
	w = write(o->hp_pcm, o->conv, bytes);
	if (w < 0 && errno != EAGAIN && errno != EINTR)
		return -1;	/* EPIPE: bluealsa closed it */
	return 0;
}

static void hp_open(struct out *o, route_opener open, const char *path, int rate, int channels, unsigned seq)
{
	int16_t silence[2 * 256] = { 0 };
	int lead;

	if (open(path, &o->hp_pcm, &o->hp_ctrl) < 0) {
		o->hp_pcm = o->hp_ctrl = -1;
		o->hp_retry = now_ms() + RETRY_MS;
		if (o->hp_failed_seq != seq)
			LOGW(TAG, "headphones %s: cannot open", path);
		o->hp_failed_seq = seq;
		return;
	}
	fcntl(o->hp_pcm, F_SETFL, fcntl(o->hp_pcm, F_GETFL) | O_NONBLOCK);
	o->hp_seq = seq;
	o->hp_rate = rate;
	o->hp_channels = channels;
	memset(&o->rs, 0, sizeof(o->rs));
	for (lead = rate * HP_LEAD_MS / 1000; lead > 0; lead -= 256)
		if (write(o->hp_pcm, silence, (size_t)MIN(lead, 256) * (size_t)channels * 2) < 0)
			break;
	dev_close(o);	/* the device's amplifier goes back to sleep */
	LOGI(TAG, "headphones %s: %d Hz, %d channel(s)", path, rate, channels);
}

static void out_close(struct out *o)
{
	dev_close(o);
	hp_close(o);
}

static void out_write(struct out *o, const int16_t *buf, int n)
{
	char path[sizeof(rt.hp_path)];
	route_opener open;
	int rate, channels;
	unsigned seq;

	pthread_mutex_lock(&rt.lock);
	memcpy(path, rt.hp_path, sizeof(path));
	open = rt.opener;
	rate = rt.hp_rate;
	channels = rt.hp_channels;
	seq = rt.hp_seq;
	pthread_mutex_unlock(&rt.lock);
	if (o->hp_pcm >= 0 && o->hp_seq != seq)
		hp_close(o);	/* others, or none */
	if (path[0] && open && o->hp_pcm < 0 && (o->hp_failed_seq != seq || now_ms() >= o->hp_retry))
		hp_open(o, open, path, rate, channels, seq);
	if (o->hp_pcm >= 0) {
		if (hp_write(o, buf, n) == 0) {
			/* the headphones are in use (services/bt.c: not idle) */
			if (o->hp_seq == seq)
				atomic_store(&rt.hp_heard, now_ms());
			return;
		}
		LOGI(TAG, "headphones gone");
		hp_close(o);
		o->hp_failed_seq = seq;
		o->hp_retry = now_ms() + RETRY_MS;
	}
	dev_write(o, buf, n);
}

/* Somebody plays into the loopback now (no status: as if so) */
static bool playing(void)
{
	char buf[32];
	ssize_t n;

	if (rt.status_fd < 0 || lseek(rt.status_fd, 0, SEEK_SET) < 0)
		return true;
	n = read(rt.status_fd, buf, sizeof(buf) - 1);
	if (n <= 0)
		return true;
	buf[n] = '\0';
	return !strncmp(buf, "state: RUNNING", 14) || !strncmp(buf, "state: DRAINING", 15);
}

/* ---- the thread ------------------------------------------------------------- */

static void *route_thread(void *ud)
{
	int16_t buf[2 * CHUNK];
	struct out o;
	uint64_t last_sound = 0;

	(void)ud;
	memset(&o, 0, sizeof(o));
	o.hp_pcm = o.hp_ctrl = -1;
	o.dev_params.device = rt.device[0] ? rt.device : NULL;
	o.dev_params.lead = PASS_LEAD;
	/* the device's codec gets it with headroom (pcm_alsa scales what is
	 * written; the queue and the lead stay); the listener and the
	 * headphones get the loopback's sound as it is */
	o.dev_params.gain = rt.device_gain;
	while (atomic_load(&rt.running)) {
		if (pcm_alsa.read(rt.cap, buf, CHUNK) == 0) {
			if (playing())
				last_sound = now_ms();
		} else {
			/* nothing plays into the loopback: silence goes on in time */
			memset(buf, 0, sizeof(buf));
			if (!atomic_load(&rt.running))
				break;
		}
		pthread_mutex_lock(&rt.cb_lock);
		if (rt.cb)
			rt.cb(buf, CHUNK, rt.cb_ud);
		pthread_mutex_unlock(&rt.cb_lock);
		if (last_sound && now_ms() - last_sound < IDLE_MS)
			out_write(&o, buf, CHUNK);
		else
			out_close(&o);
	}
	out_close(&o);
	return NULL;
}

static bool start(void)
{
	struct pcm_alsa_params cap = { 0 };
	char status[64];
	int rate = ROUTE_RATE, card;

	if (route_loopback(rt.play, rt.capture, sizeof(rt.play)) < 0) {
		LOGW(TAG, "no loopback (snd-aloop)");
		return false;
	}
	if (sscanf(rt.play, "/dev/snd/pcmC%dD0p", &card) == 1) {
		snprintf(status, sizeof(status), "/proc/asound/card%d/pcm0p/sub0/status", card);
		rt.status_fd = open(status, O_RDONLY | O_CLOEXEC);
	}
	cap.device = rt.capture;
	rt.cap = pcm_alsa.open(&cap, &rate);
	if (rt.cap && rate != ROUTE_RATE) {
		pcm_alsa.close(rt.cap);
		rt.cap = NULL;
	}
	if (!rt.cap) {
		LOGW(TAG, "%s does not open", rt.capture);
		if (rt.status_fd >= 0)
			close(rt.status_fd);
		rt.status_fd = -1;
		return false;
	}
	atomic_store(&rt.running, true);
	if (pthread_create(&rt.thread, NULL, route_thread, NULL) != 0) {
		atomic_store(&rt.running, false);
		pcm_alsa.close(rt.cap);
		rt.cap = NULL;
		if (rt.status_fd >= 0)
			close(rt.status_fd);
		rt.status_fd = -1;
		return false;
	}
	rt.thread_on = true;
	LOGI(TAG, "games play into %s", rt.play);
	return true;
}

static void stop(void)
{
	atomic_store(&rt.running, false);
	pthread_join(rt.thread, NULL);	/* its read gives up within a second */
	rt.thread_on = false;
	pcm_alsa.close(rt.cap);
	rt.cap = NULL;
	if (rt.status_fd >= 0)
		close(rt.status_fd);
	rt.status_fd = -1;
	LOGI(TAG, "stopped");
}

/* ---- the calls -------------------------------------------------------------- */

void route_set_device(const char *node, float gain)
{
	snprintf(rt.device, sizeof(rt.device), "%s", node ? node : "");
	rt.device_gain = gain;
}

bool route_use(enum route_user user, bool on)
{
	uint32_t users;

	pthread_mutex_lock(&rt.lock);
	rt.users = on ? rt.users | user : rt.users & ~(uint32_t)user;
	users = rt.users;
	pthread_mutex_unlock(&rt.lock);
	if (users && !rt.thread_on) {
		if (!start()) {
			pthread_mutex_lock(&rt.lock);
			rt.users &= ~(uint32_t)user;
			pthread_mutex_unlock(&rt.lock);
		}
	} else if (!users && rt.thread_on) {
		stop();
	}
	return atomic_load(&rt.running);
}

bool route_running(void)
{
	return atomic_load(&rt.running);
}

const char *route_play_node(char *buf, size_t size)
{
	if (!atomic_load(&rt.running))
		return NULL;
	snprintf(buf, size, "%s", rt.play);
	return buf;
}

void route_set_listener(route_listener cb, void *ud)
{
	pthread_mutex_lock(&rt.cb_lock);
	rt.cb = cb;
	rt.cb_ud = ud;
	pthread_mutex_unlock(&rt.cb_lock);
}

void route_set_headphones(route_opener open, const char *path, int rate, int channels)
{
	bool ok = path && path[0] && open && rate >= HP_RATE_MIN && rate <= HP_RATE_MAX &&
		  (channels == 1 || channels == 2);

	pthread_mutex_lock(&rt.lock);
	if (ok != (rt.hp_path[0] != 0) || (ok && (strcmp(rt.hp_path, path) || rate != rt.hp_rate ||
						  channels != rt.hp_channels))) {
		snprintf(rt.hp_path, sizeof(rt.hp_path), "%s", ok ? path : "");
		rt.opener = ok ? open : NULL;
		rt.hp_rate = ok ? rate : 0;
		rt.hp_channels = ok ? channels : 0;
		rt.hp_seq++;
		atomic_store(&rt.hp_heard, 0);	/* of others */
		LOGI(TAG, "headphones: %s", ok ? path : "none");
	}
	pthread_mutex_unlock(&rt.lock);
}

uint64_t route_headphones_heard(void)
{
	return atomic_load(&rt.hp_heard);
}

void route_test_heard(uint64_t ms)
{
	atomic_store(&rt.hp_heard, ms);
}

void route_set_volume(int percent)
{
	atomic_store(&rt.volume, CLAMP(percent, 0, 100));
}

int route_volume(void)
{
	return atomic_load(&rt.volume);
}
