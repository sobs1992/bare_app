/*
 * View core (toolkit independent). Runs the view thread: opens display
 * and input drivers, takes context snapshots, calls subscriptions, turns
 * the gamepad into UI keys and drives one backend (LVGL, headless...).
 *
 * Everything here is called in the view thread only, except
 * view_start()/view_stop().
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"
#include "games/game.h"
#include "gui/ctx.h"
#include "gui/notify.h"
#include "hal/platform.h"

struct hal_display;
struct mainloop;
struct platform;

enum ui_key {
	UI_KEY_UP, UI_KEY_DOWN, UI_KEY_LEFT, UI_KEY_RIGHT,
	UI_KEY_ACCEPT,		/* A */
	UI_KEY_BACK,		/* B */
	UI_KEY_PREV, UI_KEY_NEXT,	/* L1 / R1 */
	UI_KEY_MENU,		/* Start */
	UI_KEY_ALT,		/* X: second action on the focused item */
	UI_KEY_ALT2,		/* Y: a third one */
	UI_KEY_COUNT
};

struct view_backend_ops {
	const char *name;
	/* display may be NULL for backends that do not draw */
	int (*init)(struct hal_display *display, struct mainloop *ml);
	/* returns true if the key was used; an unused BACK press closes the screen */
	bool (*on_key)(enum ui_key key, bool pressed, bool repeat);
	void (*on_notify)(const struct gui_notify *n);
	/* draw what changed; returns ms until the next call is due, -1 none */
	int (*process)(void);
	/* The quick menu (a tap of the quit combo): over everything, also over
	 * a game; while it is shown the buttons go to it as UI keys (on_key),
	 * B lets it go. It may go by itself (another screen). NULL: none. */
	void (*quick_show)(bool show);
	bool (*quick_shown)(void);
	/* The power menu (the power key held, home's power button): sleep,
	 * restart, turn off. Like the quick menu: over everything, the buttons
	 * go to it as UI keys while it is shown, B lets it go. NULL: none. */
	void (*power_show)(bool show);
	bool (*power_shown)(void);
	/* The lock screen after waking up, over everything: presses < 0 hides
	 * it, 0.. shows it with that many presses of one button counted (the
	 * view core counts them and unlocks). NULL: none, no locking. */
	void (*lock_show)(int presses);
	/* done() once a frame of what is on screen now has gone to the display
	 * (one asked at a time: a new one replaces it); NULL: at once */
	void (*after_frame)(void (*done)(void));
	void (*deinit)(void);
};

int view_start(const struct view_backend_ops *be, const struct platform *pf);
void view_stop(void);

typedef void (*view_cb)(void *self, const struct gui_ctx *snap, uint32_t changed);

/* cb is called right away with the current snapshot (changed = CTX_ALL) */
int view_subscribe(uint32_t sections, view_cb cb, void *self);
void view_unsubscribe(int id);
const struct gui_ctx *view_ctx(void);

/* Raw gamepad events to one owner (e.g. a game's screen). While grabbed
 * no UI keys are produced; the quit combo still works (over a running
 * game it ends the game instead of the application), and F5 held shows
 * the system monitor. view_input_grab_all() gives the owner those buttons
 * too, as any other (the input test: every button is under test). The
 * power key stays the view's, the volume keys still set the volume.
 * Release only drops the grab if 'ud' still owns it: a new screen may
 * already have grabbed before the old one is deleted. */
typedef void (*view_grab_cb)(const struct gp_event *ev, void *ud);
void view_input_grab(view_grab_cb cb, void *ud);
void view_input_grab_all(view_grab_cb cb, void *ud);
void view_input_release(void *ud);
/* A keyboard's keys to the owner of the grab as they are (GP_EV_KEY, Linux
 * KEY_* codes: typing into a text) instead of the gamepad buttons they make
 * otherwise (arrows, Enter A, Esc B), while on and the grab is ud's. Off
 * by itself when the grab is released. */
void view_input_keys(void *ud, bool on);

const char *ui_key_name(enum ui_key key);

/* The power menu's choices (view_input.c): sleep as a short press of the
 * power key does; the screen dark at once, then the device turns off or
 * restarts (the platform's poweroff, reboot; without them it quits) */
void view_power_sleep(void);
void view_power_off(bool restart);
/* The power menu opened (home's power button) */
void view_power_menu(void);
/* The lock screen is up: the next presses of one button unlock it */
bool view_locked(void);
/* The power menu's Lock (round 2's R2): the lock screen now, the screen on
 * (the game in front paused until it is unlocked); view_can_lock(): the
 * backend has one */
void view_lock(void);
bool view_can_lock(void);

/* Volume keys (and what a game uses instead) change the volume this much */
#define VIEW_VOLUME_STEP 5	/* percent */

/*
 * Video layer under the UI (hardware plane). Screens that show video make
 * their background transparent and pick a source; only one source runs.
 */
enum video_source {
	VIDEO_NONE,
	VIDEO_TEST_PATTERN,
	VIDEO_GAME,		/* view_game_selected(): in its own process, takes the gamepad */
};

bool view_video_available(void);
/* -1 if there is no video layer or the source did not start (errno) */
int view_video_set(enum video_source src);

/* Gamepad events for a source that takes them (a game) */
void view_video_input(const struct gp_event *ev);

/*
 * A game can be minimised: its process stops in the background and keeps
 * its last frame in the layer, under the UI. F5 (or the game's minimise
 * button) on any screen without a grab opens its screen again (with the
 * system monitor in the build: a short press, on release), and
 * view_video_set() of the same source continues it; any other source ends
 * it.
 */
void view_video_minimize(void);
/* How many times a game was minimised since the start (home focuses the
 * tile of one minimised since it looked last) */
unsigned view_video_minimize_count(void);
/* The minimised game goes on in the background (true: its frames are not
 * shown and it gets no buttons) or stops again (false); nothing without one.
 * The task manager runs it so that its threads' loads are seen */
void view_video_minimized_run(bool run);
/* The button that minimises the game in the layer (game_def.minimize_for) */
enum gp_button view_game_minimize_button(void);
/*
 * The game in the layer (in front or minimised) closed by the player: the
 * one way every "close" goes (the dialog of X on its tile, the quick menu's
 * "Close the game", the task manager, "quit-game" of the FIFO, another game
 * started over a minimised one). As the quit combo held used to: SIGTERM,
 * its stop_wait (1 s by default, at most 10 s), then SIGKILL; its saves
 * copied if they changed (ACT_GAME_ENDED); a game in front gives its screen
 * the end as the player's (no failure shown: back home). Nothing without one.
 */
void view_game_close(void);
/* A game in the layer, in front or minimised */
bool view_game_running(void);
/* The game running now, one number a run (started again: another), 0 none:
 * a question about closing a game is about the run it was asked for */
unsigned view_game_run_id(void);
/* A game in front: it takes the gamepad (not minimised) */
bool view_game_in_front(void);
/* The minimised game back in front (its screen opened); nothing without one */
void view_game_unminimize(void);
/* The minimised game, VIDEO_NONE if there is none */
enum video_source view_video_minimized(void);
/* The memory calibration runs (ctl_memcal: one of ours, or one an earlier
 * bare_app started): no sleep, no game (view_video_set: EBUSY) */
bool view_memcal_running(void);
/* The games card with the computer (the USB disk): 0 on the device, 1 given
 * or with the computer, 2 coming back, 3 it did not come back (STUCK) */
int view_card_away(void);
/* Why the device must not sleep now (it would cut what runs short: the
 * memory calibration, the games card with the computer, a deletion, an
 * install, a system update), NULL if it may; the screen still goes dark
 * and locks. One condition for the power key, auto sleep and the menu */
const char *view_sleep_held(void);
/* The source in the layer now, VIDEO_NONE also while it is minimised */
enum video_source view_video_shown(void);

/*
 * The game VIDEO_GAME starts (games/game.h): picked in the menu before its
 * screen opens. view_video_set(VIDEO_GAME) of another game than the one in
 * the layer ends that one.
 */
void view_game_select(struct game_ref g);
struct game_ref view_game_selected(void);
/* The game in the layer, in front or minimised; def NULL if none */
struct game_ref view_game(void);
/* What this platform starts games with: the platform, its PCM device */
const struct platform *view_platform(void);
/* games.json written anew (games/game.h games_publish()) with the game in
 * the layer now; nothing without games */
void view_games_publish(void);
/* The games' ini and layers read again (FIFO "reload [FOLDER]"; NULL all), home
 * told (NOTIFY_GAMES_CHANGED) */
void view_games_reload(const char *folder);
/* Where the games' launch logs go (games/game_log.h): the platform's, or
 * BARE_APP_GAME_LOGS if set; NULL none */
const char *view_game_logs(void);

/* The game in the layer makes at most fps frames a second (its options), 0
 * no limit; nothing without a game */
void view_video_frame_limit(int fps);

/* Frames shown since the source was set (a game that is still loading: 0) */
unsigned view_video_frames(void);
/* One of them was not all black (the game no longer just loads) */
bool view_video_lit(void);

/* The stream (CONFIG_STREAM): runs or not, who watches and its RTSP port;
 * false, 0 and 0 without it. Any thread. */
bool view_stream_status(int *viewers, int *port);
/* When the latest of them were shown (now_us()), oldest first, up to max
 * (core/frametimes.h); returns how many. Starts again when a minimised
 * game comes back. */
unsigned view_video_frame_times(uint64_t *out, unsigned max);
/* Whether a gap in those frames means the source stalled: the source says
 * when a frame did not change (GAME_FRAME_SAME). Otherwise a long gap may
 * just be a still picture. */
bool view_video_paced(void);

/* The game in front's own part of the frames' memory (game_proc_user()),
 * NULL with none: what a screen that knows the game reads there */
const void *view_video_user(void);

/* Called when the running source ends by itself (the game quit), with its
 * waitpid() status, or when the player ended it with the quit combo (quit
 * set: the status says nothing then); not when view_video_set() stops it.
 * One listener. */
typedef void (*view_video_end_cb)(int status, bool quit, void *ud);
void view_video_on_end(view_video_end_cb cb, void *ud);
