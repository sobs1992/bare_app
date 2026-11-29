/*
 * Interface sounds: control asks with sound_play(), a thread of its own
 * plays (writes block). Requests that come while a sound plays collapse
 * into one. The device stays open for a burst of sounds (a dragged slider)
 * and is closed a second after the last one: games play to the same
 * device and need it free.
 *
 * While the route runs (audio/route.h: the stream, Bluetooth headphones),
 * games play into the loopback and the route passes it on: the sounds go
 * into the loopback too, so they reach the device, the headphones and the
 * stream that way. There the device is closed after each sound: a game
 * started right after one would get another substream of the loopback,
 * which nobody listens to.
 *
 * While a game starts and runs (sound_quiet()) none is played and the
 * device is not held: the game plays to it. A sound's device kept open
 * for a second made a Windows game starting then find it busy and play
 * into the loopback, which nobody listened to (silent until restarted;
 * Syberia, 2026-11-29).
 */
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <time.h>

#include "core/log.h"
#include "core/util.h"
#include "hal/platform.h"
#include "services.h"
#ifdef CONFIG_AUDIO_ROUTE
#include "audio/route.h"
#include "drivers/pcm_alsa.h"
#endif

#define TAG "sound"
#define RATE 48000
#define IDLE_CLOSE_MS 1000
#define LEAD_MS 20		/* silence after opening: the amplifier powers up */

static struct {
	const struct hal_pcm_ops *ops;
	const void *params;
	pthread_t thread;
	pthread_mutex_t lock;
	pthread_cond_t cond;
	pthread_cond_t idle;	/* the player put the device down (sound_quiet()) */
	int pending;		/* enum sound_id, -1 none */
	bool quit, running;
	bool quiet;		/* a game starts or runs: no sound, no device */
	bool busy;		/* the player has the device open or is playing */
} so = { .lock = PTHREAD_MUTEX_INITIALIZER, .idle = PTHREAD_COND_INITIALIZER, .pending = -1 };

/* Volume click: a short 880 Hz tone with soft edges */
static void play_click(void *h, int rate, bool fresh)
{
	int lead = fresh ? rate * LEAD_MS / 1000 : 0, len = rate * 50 / 1000;
	int fade = rate * 6 / 1000, n = lead + len, i;
	int16_t *buf = calloc((size_t)n * 2, sizeof(*buf));
	const struct hal_pcm_ops *ops = so.ops;

	if (!buf)
		return;
	for (i = 0; i < len; i++) {
		double env = i < fade ? (double)i / fade : i > len - fade ? (double)(len - i) / fade : 1;
		int16_t v = (int16_t)(9000 * env * sin(2 * M_PI * 880 * i / rate));

		buf[2 * (lead + i)] = buf[2 * (lead + i) + 1] = v;
	}
	if (ops->write(h, buf, n) == 0)
		ops->drain(h);
	free(buf);
}

/* The platform's device, or the loopback while the route runs (*once:
 * close it after the sound) */
static void *open_device(int *rate, bool *once)
{
#ifdef CONFIG_AUDIO_ROUTE
	char play[32];

	if (so.ops == &pcm_alsa && route_play_node(play, sizeof(play))) {
		struct pcm_alsa_params p = { .device = play };

		*once = true;
		return so.ops->open(&p, rate);
	}
#endif
	*once = false;
	return so.ops->open(so.params, rate);
}

static void *player(void *ud)
{
	struct timespec until;
	void *h = NULL;
	int rate = RATE, id;
	bool fresh, once = false;

	(void)ud;
	pthread_mutex_lock(&so.lock);
	while (!so.quit) {
		if (so.quiet) {
			so.pending = -1;
			if (h) {
				pthread_mutex_unlock(&so.lock);
				so.ops->close(h);
				h = NULL;
				pthread_mutex_lock(&so.lock);
			}
			so.busy = false;
			pthread_cond_broadcast(&so.idle);
			if (so.quiet && !so.quit)
				pthread_cond_wait(&so.cond, &so.lock);
			continue;
		}
		if (so.pending < 0) {
			if (!h) {
				pthread_cond_wait(&so.cond, &so.lock);
				continue;
			}
			clock_gettime(CLOCK_MONOTONIC, &until);
			until.tv_sec += IDLE_CLOSE_MS / 1000;
			if (pthread_cond_timedwait(&so.cond, &so.lock, &until) == ETIMEDOUT &&
			    so.pending < 0) {
				so.ops->close(h);
				h = NULL;
				so.busy = false;
			}
			continue;
		}
		id = so.pending;
		so.pending = -1;
		so.busy = true;
		pthread_mutex_unlock(&so.lock);
		fresh = !h;
		if (!h)
			h = open_device(&rate, &once);
		if (h && id == SOUND_VOLUME)
			play_click(h, rate, fresh);
		if (h && once) {
			so.ops->close(h);
			h = NULL;
		}
		pthread_mutex_lock(&so.lock);
		so.busy = h != NULL;
	}
	so.busy = false;
	pthread_cond_broadcast(&so.idle);
	pthread_mutex_unlock(&so.lock);
	if (h)
		so.ops->close(h);
	return NULL;
}

int sound_start(const struct platform *pf)
{
	pthread_condattr_t ca;

	so.ops = pf->pcm.ops;
	so.params = pf->pcm.params;
	so.pending = -1;
	so.quit = false;
	if (!so.ops)
		return 0;
	pthread_condattr_init(&ca);
	pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
	pthread_cond_init(&so.cond, &ca);
	pthread_condattr_destroy(&ca);
	if (pthread_create(&so.thread, NULL, player, NULL)) {
		LOGW(TAG, "no sound thread");
		so.ops = NULL;
		return 0;
	}
	so.running = true;
	return 0;
}

void sound_stop(void)
{
	if (!so.running)
		return;
	pthread_mutex_lock(&so.lock);
	so.quit = true;
	pthread_cond_signal(&so.cond);
	pthread_mutex_unlock(&so.lock);
	pthread_join(so.thread, NULL);
	pthread_cond_destroy(&so.cond);
	so.running = false;
	so.ops = NULL;
}

void sound_quiet(bool on)
{
	if (!so.running)
		return;
	pthread_mutex_lock(&so.lock);
	so.quiet = on;
	if (on)
		so.pending = -1;
	pthread_cond_signal(&so.cond);
	/* back once the device is down: the game may open it next */
	while (on && so.busy)
		pthread_cond_wait(&so.idle, &so.lock);
	pthread_mutex_unlock(&so.lock);
}

void sound_play(enum sound_id id)
{
	if (!so.running)
		return;
	pthread_mutex_lock(&so.lock);
	if (so.quiet) {
		pthread_mutex_unlock(&so.lock);
		return;		/* a game has the device */
	}
	so.pending = id;
	pthread_cond_signal(&so.cond);
	pthread_mutex_unlock(&so.lock);
}
