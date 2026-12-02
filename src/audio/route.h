/*
 * The games' sound through the ALSA loopback (snd-aloop): while the route
 * runs, games play into the loopback's playback side (route_play_node())
 * and a thread of its own reads its capture side in 10 ms chunks. A
 * listener gets each chunk (the stream: RTP, MPEG-TS), then it goes where
 * it is heard: Bluetooth headphones while there are some (bluealsa's PCM,
 * at their rate and our volume), the device otherwise.
 *
 * The output is open only while sound comes (and IDLE_MS after it):
 * between games nothing holds the device, its codec and amplifier sleep,
 * an interface sound or a game playing to the device itself gets it, and
 * the headphones' link idles.
 *
 * It runs while anybody uses it (route_use()): the stream, Bluetooth with
 * headphones paired, a game started into the loopback (it plays there
 * until it ends). All calls but the listener's are for any thread.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ROUTE_RATE 48000	/* what the loopback runs at */

enum route_user {
	ROUTE_STREAM = 1u << 0,
	ROUTE_BT = 1u << 1,	/* headphones paired: games go through it */
	ROUTE_GAME = 1u << 2,	/* a game plays into it */
};

/* The device the sound goes to without headphones ("/dev/snd/pcmC0D0p"),
 * and the gain of what goes there (its codec's headroom; 0: none). The
 * loopback's sound itself, which the listener (the stream) and Bluetooth
 * headphones get, is not scaled */
void route_set_device(const char *node, float gain);
/* on: starts the route if it was not running; off: stops it when nobody
 * else uses it (returns once its thread has, within a second). false: it
 * does not run (no loopback) */
bool route_use(enum route_user user, bool on);
bool route_running(void);
/* The loopback's playback node while the route runs (games, interface
 * sounds play there), NULL otherwise; copied into buf */
const char *route_play_node(char *buf, size_t size);

/* Gets every chunk (count frames of 16-bit stereo at ROUTE_RATE, silence
 * while nothing plays) in the route's thread; NULL: none. Returns once the
 * old one is no longer being called */
typedef void (*route_listener)(const int16_t *frames, int count, void *ud);
void route_set_listener(route_listener cb, void *ud);

/* Opens a bluealsa PCM (its D-Bus path): its FIFO and control socket,
 * 0 or -1; called in the route's thread */
typedef int (*route_opener)(const char *path, int *pcm_fd, int *ctrl_fd);
/* Bluetooth headphones: bluealsa's PCM path, its rate and channels; path
 * NULL: none. The sound goes there from its next chunk */
void route_set_headphones(route_opener open, const char *path, int rate, int channels);
/* When sound last went to the headphones set (now_ms(): what the route
 * passed on to them, which comes while games or the interface play), 0
 * none since they were set; any thread */
uint64_t route_headphones_heard(void);
/* The volume (percent) of the sound to the headphones: the device has a
 * mixer, the headphones get it scaled (ctl_audio: the Bluetooth level) */
void route_set_volume(int percent);
int route_volume(void);	/* the last one set */

/*
 * The ALSA loopback (snd-aloop, loaded if it is not): the node games play
 * into ("/dev/snd/pcmC1D0p") and the capture one. -1 if there is none.
 */
int route_loopback(char *play, char *capture, size_t size);

/* Exposed for the unit tests: the headphones' samples from a chunk at
 * ROUTE_RATE (stereo in, channels out, rate), the gain of a volume */
struct route_resampler {
	double pos;		/* of the next output frame, in input frames */
	int16_t prev[2];	/* the last input frame of the chunk before */
};
int route_resample(struct route_resampler *r, const int16_t *in, int n, int16_t *out, int max, int rate,
		   int channels, float gain);
float route_gain(int percent);
/* ...and when sound last went to the headphones, as route_headphones_heard() says */
void route_test_heard(uint64_t ms);
