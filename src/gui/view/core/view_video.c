/*
 * The view core's video layer (view_priv.h): its sources (the test
 * pattern, games in their own processes), the times frames were shown,
 * and the stream of the screen.
 */
#include "view_priv.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/mainloop.h"
#include "core/util.h"
#include "gui/action.h"
#include "i18n.h"
#include "media/mailbox.h"
#include "media/shot.h"
#include "media/testpattern.h"
#include "services/services.h"
#ifdef CONFIG_STREAM
#include "stream/session.h"
#include "stream/stream.h"
#endif
#ifdef CONFIG_AUDIO_ROUTE
#include "audio/route.h"
#endif

#define TAG "view"

/* every run of a game a number of its own (view_game_run_id()) */
static unsigned run_id;

static const char *game_pcm(void);

/* ---- video layer ------------------------------------------------------ */

static struct hal_layer *video_layer(void)
{
	return vcore.display ? hal_display_layer(vcore.display, LAYER_VIDEO) : NULL;
}

bool view_video_available(void)
{
	return video_layer() != NULL;
}

#ifdef CONFIG_GAMES
#define HAVE_GAMES
#endif
#if defined(CONFIG_VIDEO_TESTPATTERN) || defined(HAVE_GAMES)
#define HAVE_VIDEO_SOURCES
#endif

#ifdef HAVE_VIDEO_SOURCES
#define FRAME_STATS_PERIOD_US 10000000
#define FRAME_LATE_US 60000

/* Frame times start again: a new source, or one back from the background */
/* view_video_hold(true) stopped the game in front */
static bool held_for_sleep;

static void frames_restart(bool new_source)
{
	frametimes_reset(&vcore.frame_times);
	vcore.frame_stats.last_us = 0;
	if (!new_source)
		return;
	vcore.frame_stats.over50 = vcore.frame_stats.over100 = 0;
	vcore.frame_stats.worst_us = 0;
	vcore.frame_stats.counted = vcore.frame_stats.pauses = 0;
	vcore.frame_stats.pause_worst_us = 0;
	vcore.frame_stats.log_us = getenv("BARE_APP_FRAME_STATS") ? now_us() : 0;
	vcore.frame_stats.log_late = vcore.frame_stats.log_us && !strcmp(getenv("BARE_APP_FRAME_STATS"), "2");
}

/* BARE_APP_FRAME_STATS: the last stretch in the log */
static void frames_log(uint64_t now)
{
	static uint64_t t[FRAMETIMES_MAX];
	struct frametimes_summary s;
	unsigned n = frametimes_last(&vcore.frame_times, t, FRAMETIMES_MAX);

	frametimes_summarize(t, n, vcore.frame_stats.log_us, 0, &s);
	vcore.frame_stats.log_us = now;
	if (!s.frames)
		return;
	LOGI(TAG, "frames: %u in %llu ms, %d.%d fps, median %u.%u ms, 99%% %u.%u ms, worst %u.%u ms, "
	     "%u hitches", s.frames, (unsigned long long)(s.span_us / 1000), s.fps_x10 / 10,
	     s.fps_x10 % 10, s.median_us / 1000, s.median_us / 100 % 10, s.p99_us / 1000,
	     s.p99_us / 100 % 10, s.worst_us / 1000, s.worst_us / 100 % 10, s.hitches);
}

/*
 * A frame on the screen. The gap since the last one is a hitch, unless it
 * is a pause: a game that does not say when its picture stays the same
 * (view_video_paced()) sends nothing over a still picture, and a gap over
 * FRAMETIMES_IDLE_US is such a pause, as in frametimes_summarize(): counted
 * apart. That is every game without GAME_FRAME_SAME (Wine's, SDL's of
 * game.ini): their loading screens are pauses too, not the worst frame. The time minimised or
 * asleep is no gap at all (frames_restart()).
 */
static void frame_shown(void)
{
	uint64_t now = now_us();
	uint32_t d = vcore.frame_stats.last_us ? (uint32_t)MIN(now - vcore.frame_stats.last_us, UINT32_MAX) : 0;

	vcore.frame_stats.counted++;
	if (d > FRAMETIMES_IDLE_US && !view_video_paced()) {
		vcore.frame_stats.pauses++;
		vcore.frame_stats.pause_worst_us = MAX(vcore.frame_stats.pause_worst_us, d);
		d = 0;
	}

	frametimes_add(&vcore.frame_times, now);
	vcore.frame_stats.last_us = now;
	vcore.frame_stats.over50 += d > 50000;
	vcore.frame_stats.over100 += d > 100000;
	vcore.frame_stats.worst_us = MAX(vcore.frame_stats.worst_us, d);
	if (vcore.frame_stats.log_late && d > FRAME_LATE_US)
		LOGI(TAG, "frame late: %u ms, shown at %llu us", d / 1000, (unsigned long long)now);
	if (vcore.frame_stats.log_us && now - vcore.frame_stats.log_us >= FRAME_STATS_PERIOD_US)
		frames_log(now);
}

static void frames_end_log(const char *what, const char *title)
{
	LOGI(TAG, "%s (%s): %u frames shown (%u with the same picture), %u over 50 ms, %u over 100 ms, "
	     "worst %u ms; %u pauses without frames over %u ms, longest %u ms", what,
	     title ? title : "", vcore.video_frames, vcore.frame_stats.counted - MIN(vcore.frame_stats.counted, vcore.video_frames),
	     vcore.frame_stats.over50, vcore.frame_stats.over100, vcore.frame_stats.worst_us / 1000,
	     vcore.frame_stats.pauses, FRAMETIMES_IDLE_US / 1000, vcore.frame_stats.pause_worst_us / 1000);
}

/*
 * Not all black: a few hundred pixels over the frame, any of them above
 * the darkest greys. Games that draw black frames while they load (Serious
 * Sam: half a minute) still look as if they load.
 */
static bool frame_lit(const struct hal_fb *fb)
{
	int x, y;

	for (y = fb->height / 36; y < fb->height; y += fb->height / 18 ? fb->height / 18 : 1)
		for (x = fb->width / 64; x < fb->width; x += fb->width / 32 ? fb->width / 32 : 1)
			if (((const uint32_t *)((const uint8_t *)fb->pixels + (size_t)y * fb->stride))[x] & 0xe0e0e0)
				return true;
	return false;
}

/* Copy a whole frame of a source into the video layer and show it */
static void video_show(struct hal_layer *l, const struct hal_fb *src)
{
	struct hal_fb *dst = hal_layer_acquire(l);
	struct hal_rect all;
	int y;

	for (y = 0; y < dst->height && y < src->height; y++)
		memcpy((uint8_t *)dst->pixels + (size_t)y * dst->stride,
		       (uint8_t *)src->pixels + (size_t)y * src->stride,
		       (size_t)(dst->width < src->width ? dst->width : src->width) * 4);
	all = (struct hal_rect){ 0, 0, dst->width - 1, dst->height - 1 };
	hal_layer_damage(l, &all);
	hal_layer_submit(l);
	vcore.video_frames++;
	if (!vcore.video_lit)
		vcore.video_lit = frame_lit(src);
	frame_shown();
}

static void video_clear(struct hal_layer *l)
{
	struct hal_fb *fb = hal_layer_acquire(l);
	struct hal_rect all;

	memset(fb->pixels, 0, (size_t)fb->stride * fb->height);
	all = (struct hal_rect){ 0, 0, fb->width - 1, fb->height - 1 };
	hal_layer_damage(l, &all);
	hal_layer_submit(l);
}
#endif

#ifdef CONFIG_VIDEO_TESTPATTERN
/* A new frame from the producer thread: copy it into the video layer */
static void on_video_frame(int fd, short revents, void *ud)
{
	struct hal_layer *l = video_layer();
	struct hal_fb *src;

	(void)fd;
	(void)revents;
	(void)ud;
	mailbox_ack(vcore.video_mb);
	src = mailbox_take(vcore.video_mb);
	if (src && l)
		video_show(l, src);
}
#endif

#ifdef HAVE_GAMES
static bool minimized_runs;	/* view_video_minimized_run(true) */

/* ACT_GAME_ACTIVE when what runs changed: a game in front, or minimised
 * and let run (a minimised game is stopped otherwise) */
static void game_active(void)
{
	static char last[GAME_KEY_SIZE];
	char key[GAME_KEY_SIZE] = "";

	static int gpu_top = -1;
	int top;

	if (vcore.video_game && (!vcore.video_minimized || minimized_runs))
		game_key(vcore.game, key);
	/* the GPU at its top clock: a game that wants it, in front and going on */
	top = vcore.video_game && !vcore.video_minimized && !held_for_sleep && game_gpu_top(vcore.game);
	if (top != gpu_top) {
		gpu_top = top;
		gui_action_post(ACT_GPU_TOP, top);
	}
	/* the game has ended: interface sounds again */
	if (!vcore.video_game && vcore.sound_quiet) {
		vcore.sound_quiet = false;
		sound_quiet(false);
	}
#ifdef CONFIG_AUDIO_ROUTE
	/* a game that played into the loopback has ended: the route may go */
	if (!vcore.video_game && vcore.route_game) {
		vcore.route_game = false;
		route_use(ROUTE_GAME, false);
	}
#endif
	if (!strcmp(key, last))
		return;
	memcpy(last, key, sizeof(last));
	gui_action_post_str(ACT_GAME_ACTIVE, key);
}

/*
 * The game running now for the tools beside bare_app (ACT_GAME_STATE:
 * ctl_state writes <run>/state.json): once a second while one runs, its
 * frames a second over the last second as the system monitor's FPS row
 * counts them, and once when it has ended; the same while the stream runs
 * (its players, its bit rate), with no game or with one
 */
#define STATE_PERIOD_MS 1000
static struct ml_timer *state_timer;

static bool stream_on(void)
{
#ifdef CONFIG_STREAM
	return stream_running();
#else
	return false;
#endif
}

static void state_send(void *unused)
{
	static uint64_t t[FRAMETIMES_MAX];
	struct frametimes_summary s;
	struct game_state *st;
	uint64_t now = now_us();
	unsigned n;

	(void)unused;
	if ((!vcore.video_game && !stream_on()) || !(st = calloc(1, sizeof(*st))))
		return;
#ifdef CONFIG_STREAM
	st->stream = stream_running();
	st->stream_viewers = stream_viewers();
	st->stream_kbps = stream_kbps();
#endif
	st->volume = vcore.snap.audio.available ? vcore.snap.audio.volume : -1;
	st->sink = vcore.snap.audio.sink;
	if (!vcore.video_game) {
		gui_action_post_data(ACT_GAME_STATE, 0, st);
		return;
	}
	game_log_name(vcore.game, st->folder, sizeof(st->folder));
	st->pid = game_proc_pid(vcore.video_game);
#ifdef CONFIG_AUDIO_ROUTE
	st->sound = vcore.route_game;
#endif
	st->minimized = vcore.video_minimized;
	n = frametimes_last(&vcore.frame_times, t, FRAMETIMES_MAX);
	frametimes_summarize(t, n, now - 1000000, view_video_paced() ? 0 : FRAMETIMES_IDLE_US, &s);
	st->fps_x10 = s.fps_x10;
	/* no frame for a second (minimised, held, loading, a still picture):
	 * the rate is that, not the last stretch's */
	if (st->minimized || held_for_sleep || !n || now - t[n - 1] > 1000000)
		st->fps_x10 = 0;
	gui_action_post_data(ACT_GAME_STATE, 0, st);
}

static void state_follow(void)
{
	bool want = vcore.video_game || stream_on();

	if (want && !state_timer) {
		state_timer = mainloop_add_timer(vcore.ml, STATE_PERIOD_MS, STATE_PERIOD_MS, state_send, NULL);
	} else if (!want && state_timer) {
		mainloop_timer_cancel(vcore.ml, state_timer);
		state_timer = NULL;
		gui_action_post_data(ACT_GAME_STATE, 0, NULL);	/* they have ended */
	}
}

/* What bare_app says of the games (games.json) with the game running now */
void view_games_publish(void)
{
	games_publish(vcore.game, vcore.video_game ? game_proc_pid(vcore.video_game) : 0);
	state_follow();
}

/* The game in the layer ends (vcore.game still names it): its saved games
 * copied if they changed (ctl_backup), games.json without it once it is gone */
static void game_ending(void)
{
	char folder[128], *data;

	if (!vcore.game.def)
		return;
	data = strdup(game_log_name(vcore.game, folder, sizeof(folder)));
	if (data)
		gui_action_post_data(ACT_GAME_ENDED, 0, data);
}

/* A frame from the game, or the game has ended */
static void on_game(int fd, short revents, void *ud)
{
	struct hal_layer *l = video_layer();
	const struct hal_fb *fb;
	bool ended, same, minimized = vcore.video_minimized;
	int status;

	(void)revents;
	(void)ud;
	fb = game_proc_frame(vcore.video_game, &ended, &same);
	if (fb && l && !minimized)
		video_show(l, fb);
	else if (same && l && !minimized && vcore.video_frames)
		frame_shown();	/* the picture stays, the frame counts */
	if (!ended)
		return;
	mainloop_remove_fd(vcore.ml, fd);
	status = game_proc_stop(vcore.video_game);
	vcore.video_game = NULL;
	vcore.video_minimized = false;
	held_for_sleep = false;
	frames_end_log(vcore.game.def->id, game_title(vcore.game));
	game_ending();
	vcore.game = (struct game_ref){ 0 };
	game_active();
	view_games_publish();
	if (l)
		video_clear(l);
	vcore.video_src = VIDEO_NONE;
	view_notify_backend(NOTIFY_GAME_ENDED, 0);	/* its tile: a minimised one too */
	view_sticks_follow();	/* no game in front: the sticks are a menu's */
	/* a minimised game has no screen that would listen */
	if (vcore.video_end && !minimized)
		vcore.video_end(status, false, vcore.video_end_ud);
}
#endif

#ifndef HAVE_GAMES
void view_games_publish(void)
{
}
#endif

/* Where the games' launch logs go (game_log.h), NULL none: the
 * platform's, BARE_APP_GAME_LOGS instead if set */
const char *view_game_logs(void)
{
#ifdef HAVE_GAMES
	return game_setting("BARE_APP_GAME_LOGS", vcore.pf ? vcore.pf->game_logs : NULL);
#else
	return NULL;
#endif
}

bool view_memcal_running(void)
{
	return vcore.snap.memcal.state == MEMCAL_RUNNING || vcore.snap.memcal.unfinished_kind == MEMCAL_UNF_RUNNING;
}

int view_card_away(void)
{
	if (!vcore.snap.usb_disk.available)
		return 0;
	switch (vcore.snap.usb_disk.state) {
	case USB_DISK_STARTING:
	case USB_DISK_NO_HOST:
	case USB_DISK_SHARED:
		return 1;
	case USB_DISK_STOPPING:
		return 2;
	case USB_DISK_STUCK:
		return 3;
	default:
		return 0;
	}
}

const char *view_sleep_held(void)
{
	if (view_memcal_running())
		return "the memory calibration runs";
	if (view_card_away())
		return "the games card is with the computer";
	if (vcore.snap.files.available && vcore.snap.files.progress.state == FILES_RUNNING &&
	    (vcore.snap.files.progress.op == FILES_DELETE || vcore.snap.files.progress.op == FILES_MOVE ||
	     vcore.snap.files.progress.op == FILES_COPY))
		return "files are deleted or copied";
	if (vcore.snap.install.available && vcore.snap.install.state == INSTALL_RUNNING)
		return "a game is installed";
	if (vcore.snap.update.available && vcore.snap.update.state == UPDATE_RUNNING)
		return "the system is updated";
	return NULL;
}

/* A game that takes the gamepad now: the quit combo ends it */
bool view_game_in_front(void)
{
#ifdef HAVE_GAMES
	return vcore.video_game && !vcore.video_minimized;
#else
	return false;
#endif
}

/* core/input: keys or the mouse go to the game as they are */
bool view_hid_game_in_front(bool mouse)
{
	/* a screen typing into a text takes the keys as they are too */
	if (!mouse && vcore.grab && vcore.grab_keys && !view_game_in_front())
		return true;
#ifdef HAVE_GAMES
	return view_game_in_front() && game_proc_hid(vcore.video_game, mouse);
#else
	return false;
#endif
}

bool view_game_running(void)
{
#ifdef HAVE_GAMES
	return vcore.video_game != NULL;
#else
	return false;
#endif
}

/* As the quit combo held used to (view.h): the game stopped by
 * video_stop(), a game in front's screen told it was the player's */
void view_game_close(void)
{
	view_video_end_cb cb = vcore.video_end;
	void *ud = vcore.video_end_ud;
	bool front = view_game_in_front();

	if (!view_game_running())
		return;
	LOGI(TAG, "closing the game (%s)", front ? "in front" : "minimised");
	view_video_set(VIDEO_NONE);
	if (front && cb)
		cb(0, true, ud);	/* the player's: no failure to tell */
}

/* F5 outside a game: back to the minimised one */
void view_game_unminimize(void)
{
	if (view_video_minimized() != VIDEO_GAME)
		return;
	vcore.game_sel = vcore.game;
	gui_action_post(ACT_OPEN_SCREEN, SCREEN_GAME);
}

#ifdef HAVE_VIDEO_SOURCES
static void video_stop(struct hal_layer *l)
{
	if (vcore.video_src == VIDEO_NONE)
		return;
#ifdef CONFIG_VIDEO_TESTPATTERN
	if (vcore.video_mb) {
		testpattern_stop(vcore.video_tp);
		mainloop_remove_fd(vcore.ml, mailbox_fd(vcore.video_mb));
		LOGI(TAG, "video: %u frames shown, %u dropped", vcore.video_frames,
		     mailbox_dropped(vcore.video_mb));
		mailbox_free(vcore.video_mb);
		vcore.video_tp = NULL;
		vcore.video_mb = NULL;
	}
#endif
#ifdef HAVE_GAMES
	if (vcore.video_game) {
		mainloop_remove_fd(vcore.ml, game_proc_fd(vcore.video_game));
		game_proc_stop(vcore.video_game);
		vcore.video_game = NULL;
		vcore.video_minimized = false;
		held_for_sleep = false;
		frames_end_log(vcore.game.def->id, game_title(vcore.game));
		game_ending();
		vcore.game = (struct game_ref){ 0 };
		game_active();
		view_games_publish();
		view_notify_backend(NOTIFY_GAME_ENDED, 0);
		view_sticks_follow();
	}
#endif
	video_clear(l);	/* leave the layer black */
}
#endif

void view_video_input(const struct gp_event *ev)
{
#ifdef HAVE_GAMES
	if (vcore.video_game)
		game_proc_input(vcore.video_game, ev);
#else
	(void)ev;
#endif
}

static unsigned minimize_count;

unsigned view_game_run_id(void)
{
	return view_game_running() ? run_id : 0;
}

unsigned view_video_minimize_count(void)
{
	return minimize_count;
}

void view_video_minimize(void)
{
#ifdef HAVE_GAMES
	if (!view_game_in_front())
		return;
	minimize_count++;
	game_proc_pause(vcore.video_game);
	vcore.video_minimized = true;
	minimized_runs = false;
	game_active();
	LOGI(TAG, "%s minimised", vcore.game.def->id);
#endif
}

void view_video_menu(void)
{
#ifdef HAVE_GAMES
	if (view_game_in_front())
		game_proc_menu(vcore.video_game);
#endif
}

void view_video_hold(bool hold)
{
#ifdef HAVE_GAMES
	if (hold) {
		if (held_for_sleep || !view_game_in_front())
			return;
		game_proc_pause(vcore.video_game);
		held_for_sleep = true;
		game_active();
		LOGI(TAG, "%s held while the screen is off", vcore.game.def->id);
		return;
	}
	if (!held_for_sleep)
		return;
	held_for_sleep = false;
	if (vcore.video_game && !vcore.video_minimized) {
		game_proc_resume(vcore.video_game);
		frames_restart(false);	/* the time held is no hitch */
		LOGI(TAG, "%s goes on", vcore.game.def->id);
	}
	game_active();
#else
	(void)hold;
	(void)held_for_sleep;
#endif
}

void view_video_minimized_run(bool run)
{
#ifdef HAVE_GAMES
	if (!vcore.video_game || !vcore.video_minimized)
		return;
	if (run)
		game_proc_resume(vcore.video_game);
	else
		game_proc_pause(vcore.video_game);
	minimized_runs = run;
	game_active();
#else
	(void)run;
#endif
}

enum gp_button view_game_minimize_button(void)
{
#ifdef HAVE_GAMES
	return game_minimize_button(vcore.game, vcore.pf);
#else
	return GP_F5;
#endif
}

void view_game_select(struct game_ref g)
{
	vcore.game_sel = g;
}

struct game_ref view_game_selected(void)
{
	return vcore.game_sel;
}

struct game_ref view_game(void)
{
	return vcore.game;
}

const struct platform *view_platform(void)
{
	return vcore.pf;
}

enum video_source view_video_shown(void)
{
	return view_video_minimized() == VIDEO_NONE ? vcore.video_src : VIDEO_NONE;
}

enum video_source view_video_minimized(void)
{
#ifdef HAVE_GAMES
	return vcore.video_minimized ? vcore.video_src : VIDEO_NONE;
#else
	return VIDEO_NONE;
#endif
}

void view_video_frame_limit(int fps)
{
#ifdef HAVE_GAMES
	if (vcore.video_game)
		game_proc_frame_limit(vcore.video_game, fps);
#else
	(void)fps;
#endif
}

unsigned view_video_frames(void)
{
	return vcore.video_frames;
}

bool view_video_lit(void)
{
	return vcore.video_lit;
}

unsigned view_video_frame_times(uint64_t *out, unsigned max)
{
	return frametimes_last(&vcore.frame_times, out, max);
}

void view_video_woken(void)
{
#ifdef HAVE_VIDEO_SOURCES
	if (vcore.video_src != VIDEO_NONE)
		frames_restart(false);
#endif
}

bool view_video_paced(void)
{
#ifdef HAVE_GAMES
	if (vcore.video_src == VIDEO_GAME)
		return vcore.video_game && (vcore.game.def->every_frame || game_proc_paced(vcore.video_game));
#endif
	return vcore.video_src != VIDEO_NONE;	/* the test pattern makes every frame */
}

const void *view_video_user(void)
{
#ifdef HAVE_GAMES
	if (vcore.video_game && !vcore.video_minimized)
		return game_proc_user(vcore.video_game);
#endif
	return NULL;
}

void view_video_on_end(view_video_end_cb cb, void *ud)
{
	vcore.video_end = cb;
	vcore.video_end_ud = ud;
}

int view_video_set(enum video_source src)
{
	struct hal_layer *l = video_layer();
	struct hal_fb *fb;

	if (!l) {
		errno = ENODEV;
		return src == VIDEO_NONE ? 0 : -1;
	}
	if (src == vcore.video_src && (src != VIDEO_GAME || game_ref_eq(vcore.game, vcore.game_sel))) {
#ifdef HAVE_GAMES
		if (vcore.video_minimized) {
			/* its last frame is still in the layer, the count goes on */
			game_proc_resume(vcore.video_game);
			vcore.video_minimized = false;
			game_active();
			frames_restart(false);	/* the time away is no hitch */
			LOGI(TAG, "%s back", vcore.game.def->id);
		}
#endif
		return 0;
	}
#ifdef HAVE_VIDEO_SOURCES
	video_stop(l);
#endif
	vcore.video_src = VIDEO_NONE;
	vcore.video_frames = 0;
	vcore.video_lit = false;
#ifdef HAVE_VIDEO_SOURCES
	frames_restart(true);
#endif
	switch (src) {
	case VIDEO_NONE:
		break;
#ifdef CONFIG_VIDEO_TESTPATTERN
	case VIDEO_TEST_PATTERN:
		fb = hal_layer_acquire(l);
		vcore.video_mb = mailbox_new(fb->width, fb->height);
		if (!vcore.video_mb)
			return -1;
		mainloop_add_fd(vcore.ml, mailbox_fd(vcore.video_mb), POLLIN, on_video_frame, NULL);
		vcore.video_tp = testpattern_start(vcore.video_mb, 30);
		break;
#endif
#ifdef HAVE_GAMES
	case VIDEO_GAME: {
		struct game_env env = { .pf = vcore.pf, .pcm = game_pcm(), .lang = i18n_lang() };
		char name[64], key[GAME_KEY_SIZE];
		struct game_log_req log;

		if (!vcore.game_sel.def) {
			errno = EINVAL;
			return -1;
		}
		/* the memory calibration: /data frozen, the memory at its limits */
		if (view_memcal_running()) {
			LOGW(TAG, "%s not started: the memory calibration runs", vcore.game_sel.def->id);
			errno = EBUSY;
			return -1;
		}
		/* the games card with the computer: its files are not here (round 2's review) */
		if (view_card_away()) {
			LOGW(TAG, "%s not started: the games card is with the computer", vcore.game_sel.def->id);
			errno = EBUSY;
			return -1;
		}
		log = (struct game_log_req){ .dir = view_game_logs(),
					     .name = game_log_name(vcore.game_sel, name, sizeof(name)),
					     .title = game_title(vcore.game_sel),
					     .key = game_key(vcore.game_sel, key) };
		env.log = &log;
#ifdef CONFIG_AUDIO_ROUTE
		env.loop = env.pcm && env.pcm == vcore.route_play;
#endif
		fb = hal_layer_acquire(l);
		env.width = fb->width;
		env.height = fb->height;
		/* the sound device is the game's from now until it ends: an
		 * interface sound still holding it (a volume step's, kept a
		 * second) made a Windows game play into the loopback, unheard */
		sound_quiet(true);
		vcore.sound_quiet = true;
		vcore.video_game = vcore.game_sel.def->start(vcore.game_sel.entry, &env);
		if (!vcore.video_game) {
			sound_quiet(false);
			vcore.sound_quiet = false;
			return -1;
		}
#ifdef CONFIG_AUDIO_ROUTE
		/* it plays into the loopback: the route runs until it ends */
		if (env.pcm && env.pcm == vcore.route_play && !vcore.route_game)
			vcore.route_game = route_use(ROUTE_GAME, true);
#endif
		vcore.game = vcore.game_sel;
		run_id++;	/* this run of a game: a question about closing it is about it */
		game_active();
		view_games_publish();
		mainloop_add_fd(vcore.ml, game_proc_fd(vcore.video_game), POLLIN, on_game, NULL);
		LOGI(TAG, "game %s, entry %d", vcore.game.def->id, vcore.game.entry);
		break;
	}
#endif
	default:
		(void)fb;
		errno = ENOTSUP;	/* not in this build */
		return -1;
	}
	vcore.video_src = src;
	LOGI(TAG, "video source %d", src);
	return 0;
}

/* ---- the stream (stream/stream.h) ------------------------------------- */

#ifdef CONFIG_STREAM
#define STREAM_FPS 30
#define STREAM_IDLE_MS 250	/* how often it looks for a first player */
#define STREAM_KBPS 3000

/* The game's own picture (game_ipc.h) can be bigger than the screen: up
 * to what the hardware encoders take (meson-venc, rk-vepu-h264) */
#define STREAM_MAX_WIDTH 1920
#define STREAM_MAX_HEIGHT 1088

/* The picture of a game in front as it drew it, before it was taken down to
 * the screen, if it gives one (VCMI, Windows games, SDL games drawn bigger
 * than the screen); NULL otherwise */
static const struct hal_fb *game_full(bool watched)
{
#ifdef HAVE_GAMES
	if (!vcore.video_game)
		return NULL;
	game_proc_want_full(vcore.video_game, watched && view_game_in_front());
	return watched && view_game_in_front() ? game_proc_full(vcore.video_game) : NULL;
#else
	(void)watched;
	return NULL;
#endif
}

static void stream_tick_arm(bool watched);

/* The stream started by "stream on" (stream/session.h) */
static struct stream_session session;

/* The screen as it is into the stream's frame, while somebody watches; a
 * game in front as it drew it when it says (bare_app's own overlays, as
 * the frame rate, are not in it then) */
static void on_stream_tick(void *ud)
{
	bool watched = stream_viewers() > 0;
	const struct hal_fb *ui, *video, *full;
	struct hal_fb *fb;
	int y;

	(void)ud;
	if (session.on) {	/* its time may be up */
		view_stream_follow();
		if (!stream_running())
			return;
	}
	stream_tick_arm(watched);
	full = game_full(watched);
	if (full) {
		if (!(fb = stream_frame_begin(full->width, full->height)))
			return;
		for (y = 0; y < fb->height; y++)
			memcpy((uint8_t *)fb->pixels + (size_t)y * fb->stride,
			       (const uint8_t *)full->pixels + (size_t)y * full->stride, (size_t)fb->width * 4);
		stream_frame_end();
		return;
	}
	if (!vcore.display->ops->layers || !watched)
		return;
	vcore.display->ops->layers(vcore.display, &ui, &video);
	if (!(fb = stream_frame_begin(ui->width, ui->height)))
		return;
	shot_compose(fb, ui, video);
	stream_frame_end();
}

/* The frame timer: at the frame rate while somebody plays, else a slow one
 * that only looks for the first player (the view thread woke 30 times a
 * second for nobody before). The first frame of a new player is late by
 * STREAM_IDLE_MS at most; players buffer more than that. */
static void stream_tick_arm(bool watched)
{
	uint32_t ms = watched ? 1000 / STREAM_FPS : STREAM_IDLE_MS;

	if (vcore.stream_tick && vcore.stream_watched == watched)
		return;
	if (vcore.stream_tick)
		mainloop_timer_cancel(vcore.ml, vcore.stream_tick);
	vcore.stream_tick = mainloop_add_timer(vcore.ml, ms, ms, on_stream_tick, NULL);
	vcore.stream_watched = watched;
}

/* The setting (or a session) says it runs or not: start or stop it */
void view_stream_follow(void)
{
	struct hal_display_info di;
	struct stream_config c = {
		.max_width = STREAM_MAX_WIDTH, .max_height = STREAM_MAX_HEIGHT,
		.fps = STREAM_FPS, .kbps = STREAM_KBPS, .port = STREAM_PORT,
		/* games started from now on play into the loopback, the stream
		 * gets their sound from there (audio/route.h) */
		.sound = vcore.pf->game_pcm != NULL,
	};

	bool want = stream_session_want(&session, vcore.snap.settings.stream, stream_viewers(), now_ms());

	if (want == stream_running())
		return;
	if (!want) {
		mainloop_timer_cancel(vcore.ml, vcore.stream_tick);
		vcore.stream_tick = NULL;
		stream_stop();
		LOGI(TAG, "the stream stops%s", vcore.snap.settings.stream ? "" : " (its session has ended)");
		state_follow();
		return;
	}
	hal_display_info(vcore.display, &di);
	c.width = di.width;
	c.height = di.height;
	if (stream_start(&c) < 0) {
		session.on = false;	/* nothing to wait for */
		return;
	}
	stream_tick_arm(false);
	state_follow();
}
#endif

/* "stream on|off" (view_ctl.c): a session of the stream (stream/session.h) */
void view_stream_ask(bool on)
{
#ifdef CONFIG_STREAM
	stream_session_ask(&session, on, now_ms());
	LOGI(TAG, "stream %s: %s", on ? "on" : "off",
	     vcore.snap.settings.stream ? "the setting keeps it running" :
	     on ? "runs until nobody has watched for a minute" : "ends once nobody watches");
	view_stream_follow();
#else
	LOGW(TAG, "stream %s: no stream in this build", on ? "on" : "off");
#endif
}

void view_stream_end(void)
{
#ifdef CONFIG_STREAM
	if (vcore.stream_tick)
		mainloop_timer_cancel(vcore.ml, vcore.stream_tick);
	vcore.stream_tick = NULL;
	stream_stop();
#endif
#ifdef CONFIG_AUDIO_ROUTE
	if (vcore.route_bt)
		route_use(ROUTE_BT, false);
	if (vcore.route_game)
		route_use(ROUTE_GAME, false);
	vcore.route_bt = vcore.route_game = false;
#endif
}

/* Headphones paired, Bluetooth on: games go through the loopback, so that
 * their sound can follow headphones coming and going while they play */
void view_route_follow(void)
{
#ifdef CONFIG_AUDIO_ROUTE
	const struct gui_ctx *c = &vcore.snap;
	bool want = false;
	int i;

	for (i = 0; vcore.pf->game_pcm && c->bt.available && c->bt.adapter && c->bt.powered && i < c->bt.count;
	     i++)
		want |= c->bt.devs[i].paired && c->bt.devs[i].audio;
	if (want != vcore.route_bt)
		vcore.route_bt = route_use(ROUTE_BT, want) && want;
#endif
}

bool view_stream_status(int *viewers, int *port)
{
#ifdef CONFIG_STREAM
	*viewers = stream_viewers();
	*port = STREAM_PORT;
	return stream_running();
#else
	*viewers = 0;
	*port = 0;
	return false;
#endif
}

#ifndef CONFIG_STREAM
void view_stream_follow(void)
{
}
#endif

/* The ALSA device games play to: the loopback while the route runs */
static const char *game_pcm(void)
{
#ifdef CONFIG_AUDIO_ROUTE
	if (vcore.pf->game_pcm && route_play_node(vcore.route_play, sizeof(vcore.route_play)))
		return vcore.route_play;
#endif
	return vcore.pf->game_pcm;
}
