/*
 * A game in its own process as a video source: Doom (games/doom.c), Heroes
 * III (games/homm3.c). The game is a separate program, started per session,
 * and only pixels and gamepad events cross over (game_ipc.h), so no game
 * code is linked into bare_app; a crash of the game does not take the app
 * down. It draws whole frames, already scaled to the video layer, into
 * shared memory and gets the gamepad buttons and axes.
 *
 * View thread only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "core/input.h"
#include "game_log.h"
#include "hal/hal.h"

struct game_proc;

struct game_spawn {
	const char *path;		/* program */
	char *const *argv;		/* argv[0] included, NULL-terminated */
	const char *const *env;		/* "NAME=value" added to ours, NULL-terminated; may be NULL */
	const char *dir;		/* working directory */
	int width, height;		/* frame size: the video layer */
	bool keyboard;			/* takes a keyboard's keys as they are (GAME_MSG_KEY) */
	bool mouse;			/* takes a mouse (GAME_MSG_MOUSE_*) */
	int stop_wait_ms;		/* how long game_proc_stop() waits after SIGTERM, 0: 1 s */
	/* Its stdout and stderr into a log of the launch (game_log.h); NULL
	 * or no directory: ours */
	const struct game_log_req *log;
};

/* NULL with errno set */
struct game_proc *game_proc_start(const struct game_spawn *s);
/* Readable when a frame is published or the game has ended */
int game_proc_fd(struct game_proc *g);
/* Its process */
int game_proc_pid(const struct game_proc *g);
/* After game_proc_fd() was readable: the newest frame or NULL; *ended is
 * set once the game process is gone, *same when the game made frames that
 * did not change (GAME_FRAME_SAME) */
const struct hal_fb *game_proc_frame(struct game_proc *g, bool *ended, bool *same);
/* The game has said a frame did not change: a gap in its frames is a stall */
bool game_proc_paced(const struct game_proc *g);
/* At most fps frames a second from the next one on (game_ipc.h frame_us),
 * 0 none; a game built before the frame limit ignores it */
void game_proc_frame_limit(struct game_proc *g, int fps);
/*
 * The game's own picture, before it was taken down to the frame (game_ipc.h,
 * for the stream): asked for while want, and the newest one, NULL when the
 * game gave none in the last second (it has none, or was not asked).
 */
void game_proc_want_full(struct game_proc *g, bool want);
const struct hal_fb *game_proc_full(struct game_proc *g);
/* Buttons (auto-repeats are not sent) and axes; keys and the mouse to a
 * game that takes them */
void game_proc_input(struct game_proc *g, const struct gp_event *ev);
/* The game takes a keyboard's keys as they are (false) or a mouse (true) */
bool game_proc_hid(const struct game_proc *g, bool mouse);
/* The game stops in the background (SIGSTOP) after letting go of the
 * buttons and axes it was sent as held; resume continues it */
void game_proc_pause(struct game_proc *g);
void game_proc_resume(struct game_proc *g);
/* bare_app's quick menu came over the game (GAME_MSG_MENU) */
void game_proc_menu(struct game_proc *g);
/* The game's own part of the frames' memory (GAME_SHM_USER, game_ipc.h),
 * written by the game: what its game_def knows how to read */
const void *game_proc_user(const struct game_proc *g);
/* Ends the game if it still runs (SIGTERM, then SIGKILL); returns its
 * waitpid() status */
int game_proc_stop(struct game_proc *g);

/* A program next to our own binary (build dir, /usr/bin); -1 if the path
 * does not fit */
int game_proc_sibling(const char *name, char *buf, size_t size);
/* /dev/snd/pcmC<card>D<dev>p -> plughw:<card>,<dev>, the name alsa-lib
 * opens; -1 if node is not a PCM device node */
int game_proc_alsa_name(const char *node, char *buf, size_t size);
/* ...or, with prefix, "<prefix>:CARD=<card>,DEV=<dev>" (a PCM of the
 * board's alsa-lib configuration that takes those: "speaker") */
int game_proc_alsa_out(const char *node, const char *prefix, char *buf, size_t size);
/* dir with "~/" expanded to $HOME, created with its parents if missing */
int game_proc_mkdir(const char *dir, char *buf, size_t size);

/* $name if set and not empty, else def: a setting the environment overrides
 * (BARE_APP_HOMM3_GAME...) */
const char *game_setting(const char *name, const char *def);

/* The variables a game gets on top of bare_app's environment; zeroed is
 * empty. v is game_spawn.env. */
#define GAME_VARS_MAX 32
struct game_vars {
	const char *v[GAME_VARS_MAX + 1];	/* NULL-terminated */
	int n;
	size_t used;
	char buf[8192];
};
/* "NAME=value" as fmt says; past the room it is dropped (logged) */
void game_vars_add(struct game_vars *gv, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* SDL's sound on the ALSA PCM device node pcm (AUDIODEV), none if NULL;
 * the device name alsa-lib opens into alsa (may be NULL) */
void game_vars_sdl_audio(struct game_vars *gv, const char *pcm, const char *prefix, char *alsa, size_t size);
/* alsa-lib's "default" on the card of the ALSA PCM device node pcm
 * ("/dev/snd/pcmC1D0p": ALSA_CARD=1, ALSA_PCM_DEVICE=0; alsa.conf takes the
 * default card, and hw's and plughw's device, from them), for a program
 * that names no device of its own (Wine's winealsa); nothing if pcm is NULL
 * or no such node */
void game_vars_alsa_default(struct game_vars *gv, const char *pcm);
