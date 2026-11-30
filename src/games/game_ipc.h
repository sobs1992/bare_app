/*
 * Between bare_app (view thread, games/game_proc.c) and a game process:
 * bare_app_doom (ports/doom), VCMI's client and Xash3D with their bare_app
 * links (SDK packages vcmi, xash3d-fwgs), bare_app_wine, SDL games through
 * SDL's bareapp drivers. game_ipc_client.h is the game's side of it. The
 * game inherits two descriptors:
 *
 *   GAME_IPC_SOCK  SOCK_SEQPACKET socket, one struct game_msg per packet:
 *                  game -> app: GAME_MSG_FRAME after publishing a frame,
 *                  or with GAME_FRAME_SAME for a frame the game made but
 *                  did not publish because it did not change (so a still
 *                  picture is not taken for a game that stopped);
 *                  app -> game: GAME_MSG_BUTTON, GAME_MSG_AXIS (the game
 *                  has its own controls); a game started with a keyboard
 *                  and a mouse also gets GAME_MSG_KEY and GAME_MSG_MOUSE_*
 *                  of a USB keyboard and mouse (the others never see them).
 *                  EOF means the other side is gone.
 *   GAME_IPC_SHM   memfd: struct game_shm, then three frames of
 *                  height * stride bytes each, XRGB8888, at game_shm_frame().
 *
 * Frames are triple buffered without locks, so a game that dies in the
 * middle of a frame cannot block the app: the producer owns one buffer, the
 * consumer another, the third is in 'middle'. Each side swaps its own
 * buffer with 'middle'; GAME_SHM_FRESH marks a published frame not taken yet.
 * The producer starts with buffer 0, 'middle' holds 1, the app holds 2.
 *
 * The game's own picture (optional), for the stream: a game that draws
 * bigger than the frame and takes it down to the screen (VCMI's 800x600
 * on the 480x320 frame of the GO Advance) can hand over what it drew as
 * well. The app makes room for three of them after the frames, up to
 * full_width x full_height (0: none), and sets full_want while it takes
 * them; the game then publishes one before each frame it publishes,
 * triple buffered as the frames ('full_middle', the same start), the
 * size of each in full_size[] (width | height << 16), full_width * 4
 * bytes a row, at game_shm_full().
 *
 * The frame limit (the game's options in bare_app): frame_us is the
 * shortest time between two frames of the game, 0 none, written by the
 * app at any time. Before it publishes a frame, or says it made one that
 * did not change (GAME_FRAME_SAME), the game waits until that much time
 * has gone by since the one before: game_shm_pace(). game_link_publish()
 * and game_link_same() of game_ipc_client.h do it themselves.
 *
 * It is compiled into games under their own licences (GPL, LGPL, zlib), so
 * unlike the rest of bare_app this header is under the MIT licence.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* Also read by C++ (VCMI): std::atomic has the same layout as _Atomic */
#ifdef __cplusplus
#include <atomic>
#define GAME_ATOMIC(t) std::atomic<t>
#else
#include <stdatomic.h>
#define GAME_ATOMIC(t) _Atomic t
#endif

#define GAME_IPC_SOCK 3
#define GAME_IPC_SHM 4

#define GAME_SHM_MAGIC 0x454d4147u	/* "GAME" */
#define GAME_SHM_FRESH 4u
#define GAME_SHM_HEADER 4096

struct game_shm {
	uint32_t magic;
	uint32_t width, height, stride;	/* written by the app before the start */
	GAME_ATOMIC(uint32_t) middle;	/* buffer index | GAME_SHM_FRESH */
	/* the game's own picture: room (app, before the start), wanted (app) */
	uint32_t full_width, full_height;
	GAME_ATOMIC(uint32_t) full_want;
	GAME_ATOMIC(uint32_t) full_middle;	/* as middle */
	GAME_ATOMIC(uint32_t) full_size[3];	/* game: width | height << 16 */
	GAME_ATOMIC(uint32_t) frame_us;	/* app: the frame limit, 0 none */
};

/* The game's side of the frame limit: zero at the start */
struct game_pace {
	uint64_t next_ns;	/* CLOCK_MONOTONIC: the next frame not before */
	uint32_t us;		/* the limit it was counted for */
};

/*
 * Waits until the next frame is due under the frame limit, once a frame
 * (see frame_us). The frames keep their pace from one to the next; a frame
 * late by a whole period or more starts it over.
 */
static inline void game_shm_pace(struct game_shm *s, struct game_pace *p)
{
#ifdef __cplusplus
	uint32_t us = s->frame_us.load(std::memory_order_relaxed);
#else
	uint32_t us = atomic_load_explicit(&s->frame_us, memory_order_relaxed);
#endif
	struct timespec ts;
	uint64_t now, period;

	if (!us) {
		p->us = 0;
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &ts);
	now = (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
	period = (uint64_t)us * 1000u;
	if (us != p->us || now >= p->next_ns + period) {
		p->us = us;
		p->next_ns = now + period;
		return;
	}
	if (now < p->next_ns) {
		ts.tv_sec = (time_t)(p->next_ns / 1000000000u);
		ts.tv_nsec = (long)(p->next_ns % 1000000000u);
		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
			;
	}
	p->next_ns += period;
}

/*
 * The rest of the header from GAME_SHM_USER on is the game's own, for a
 * game whose game_def knows what it says (bare_app_media's state,
 * games/media_status.h); zero for the others.
 */
#define GAME_SHM_USER 2048

static inline void *game_shm_user(struct game_shm *s)
{
	return (uint8_t *)s + GAME_SHM_USER;
}

static inline size_t game_shm_size(const struct game_shm *s)
{
	return GAME_SHM_HEADER + 3 * (size_t)s->height * s->stride +
	       3 * (size_t)s->full_width * s->full_height * 4;
}

static inline void *game_shm_frame(struct game_shm *s, unsigned i)
{
	return (uint8_t *)s + GAME_SHM_HEADER + i * (size_t)s->height * s->stride;
}

static inline void *game_shm_full(struct game_shm *s, unsigned i)
{
	return (uint8_t *)game_shm_frame(s, 3) + i * (size_t)s->full_width * s->full_height * 4;
}

enum game_msg_type {
	GAME_MSG_FRAME,
	GAME_MSG_BUTTON,	/* code: enum gp_button, pressed, flags */
	GAME_MSG_AXIS,		/* code: enum gp_axis, value */
	GAME_MSG_KEY,		/* value: Linux key code (KEY_*), pressed */
	GAME_MSG_MOUSE_BUTTON,	/* code: GAME_MOUSE_LEFT..., pressed */
	GAME_MSG_MOUSE_MOVE,	/* code: GAME_MOUSE_X/Y/WHEEL, value: counts (wheel: clicks, up +) */
	GAME_MSG_MENU,		/* bare_app's quick menu came over the game, which goes on
				 * under it: what the game shows of its own over its
				 * picture (bare_app_wine's magnifier) may go; a game
				 * with nothing of that kind takes no notice */
};

#define GAME_MOUSE_LEFT 0
#define GAME_MOUSE_RIGHT 1
#define GAME_MOUSE_MIDDLE 2
#define GAME_MOUSE_X 0
#define GAME_MOUSE_Y 1
#define GAME_MOUSE_WHEEL 2

/* GAME_MSG_FRAME flags */
#define GAME_FRAME_SAME 1u	/* nothing published: the frame is the one before */

/* GAME_MSG_BUTTON flags */
#define GAME_BTN_STICK 1u	/* a direction made by the left stick, not the D-pad */

#define GAME_AXIS_MAX 32767	/* value of a full deflection */

struct game_msg {
	uint8_t type;		/* enum game_msg_type */
	uint8_t pressed;
	uint8_t code;
	uint8_t flags;
	int16_t value;		/* axes: -GAME_AXIS_MAX..GAME_AXIS_MAX */
};
