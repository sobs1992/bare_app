/*
 * The screen of every game (games/game.h), the one view_game_selected()
 * names when it opens: the game draws into the video layer under
 * a transparent screen and gets the gamepad. "Loading..." stays until its
 * first frame that is not all black (a minute of black frames at most), then a hint shows the controls if the setting says so
 * (ctx settings.game_hint, off by default). Games that do not need the
 * triggers leave them for the volume (L2 down, R2 up). F5 (Heroes III
 * with the GO Ultra's keys: F1) minimises the game: it stops in the
 * background, and the same button or its menu entry brings it back. Holding the quit combo (F6) or Quit in the game ends it and comes
 * back here. When the game cannot start or ends with an error the screen
 * says why: the explanation of its launch log's rule (games/game_errors.h)
 * or what its exit status or signal means, the status and where the log
 * is; A starts it again, X shows the end of its log (Up and Down scroll
 * it, B or X back to the explanation), Y saves a report for a bug report
 * (ACT_REPORT for the game: its launch logs go into it), B goes back. What the
 * device can fix by itself (games/game_errors.h game_heal_of(): a library
 * Wine did not find, a path of a Windows game's folder it could not write)
 * the text says, and A fixes it first (ACT_GAME_HEAL, ctl_heal: the
 * platform's game-install heal), then starts the game again; a fix that
 * failed is said, and A then only starts it. A game that ended
 * with 0 whose log matches a crash rule failed too (Wine games, Half-Life).
 *
 * While its saved games are being restored (ctx saves, the options
 * screen's command) the game does not start: the screen says so.
 *
 * A low battery is said over the game (CTX_POWER): a warning at the top
 * for a few seconds when the game starts or comes back with the battery at
 * 15 % or less, and again each time it goes down to 10, 5, 3 and 1 %; at
 * 5 % and less the battery icon (widgets/battery.c) stays where the status
 * bar has it as well (over the system monitor's frame graph, if that is
 * shown). A charger
 * puts them away and starts over. The application's own "battery low"
 * notice is left out while a game is in front.
 *
 * The game's own controls (ctx settings.controls, the controls screen)
 * turn each button into the one the game gets, after the buttons bare_app
 * keeps (the minimise button, the triggers for the volume). Directions of
 * the left stick are not buttons to map, but they follow its axes when the
 * controls invert them, as the axes the game gets do. Each stick's
 * position goes to the game as the controls turn it (gp_remap_stick():
 * inverted, times the stick's sensitivity for the game), both axes of it
 * at each move of one; the directions the left stick makes stay the
 * device's.
 *
 * The game's own options (ctx settings.options, its options screen, else
 * the game's defaults): its frame limit is set when the game starts or
 * comes back and on every change while its screen is open.
 *
 * The motion sensor (GP_EV_MOTION, core/motion.h) moves the game's mouse
 * while its controls (or the game's default, game_gyro()) say so: the
 * degrees the device turned times the game's counts per degree times the
 * sensitivity, the parts of a count kept for the next move.
 */
#include <limits.h>
#include <math.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../widget.h"
#include "core/log.h"
#include "games/game.h"
#include "games/game_errors.h"
#include "games/game_log.h"
#include "gui/action.h"
#include "hal/platform.h"

#define WAIT_MS 100
/* frames all black for this long: a dark game, not a loading one */
#define DARK_TICKS (60000 / WAIT_MS)
#define BATTERY_WARN_MS 6000
#define BATTERY_CRITICAL 5	/* percent: the corner's battery from here */

/* The warning comes again at each of these, going down */
static const int battery_levels[] = { 15, 10, 5, 3, 1 };
#define BATTERY_LEVELS ((int)(sizeof(battery_levels) / sizeof(battery_levels[0])))

struct game_screen {
	lv_obj_t *scr;
	struct game_ref game;
	char key[GAME_KEY_SIZE];
	lv_obj_t *loading;
	lv_timer_t *wait;	/* for the first frame */
	unsigned dark_ticks;	/* WAIT_MS ticks since frames came, all black */
	int battery_next;	/* battery_levels[] index not warned at yet */
	lv_obj_t *battery_warn, *battery_corner;	/* on the top layer */
	lv_timer_t *battery_timer;	/* takes the warning away */
	bool gyro_default;	/* game_gyro() */
	int fps_limit;		/* the frame limit given to the game */
	int fps_default;	/* game_fps_limit() */
	float gyro_counts;
	float gyro_rest[2];	/* parts of a count not sent yet */
	float axes[GP_AXIS_COUNT];	/* the sticks as the device gives them */
	float sent[GP_AXIS_COUNT];	/* the axes as the game got them */
	/* a launch that failed (show_error()) */
	lv_obj_t *err_body, *err_info, *err_log, *err_footer;
	bool log_shown;
	bool can_report;		/* the platform writes reports (ACT_REPORT) */
	char log[PATH_MAX];		/* its launch log, "" none */
	/* what the device can fix of it (game_heal_of()): A fixes it, then
	 * starts the game again */
	struct game_heal heal;
	bool heal_offer;		/* A fixes first */
	lv_obj_t *err_text;		/* the error's text, the offer at its end ... */
	size_t err_text_base;		/* ... after this many bytes */
	bool healing;			/* ACT_GAME_HEAL sent, NOTIFY_GAME_HEAL not back yet */
};

static void launch(struct game_screen *g);
static void error_hints(struct game_screen *g);

static bool game_shown;		/* a game screen is up: the battery is said here */
static struct game_screen *shown;	/* that screen */

bool game_screen_battery(void)
{
	return game_shown;
}

/* ---- the battery ---------------------------------------------------------- */

static void battery_warn_hide(struct game_screen *g)
{
	if (g->battery_timer)
		lv_timer_delete(g->battery_timer);
	g->battery_timer = NULL;
	if (g->battery_warn)
		lv_obj_delete(g->battery_warn);
	g->battery_warn = NULL;
}

static void on_battery_timer(lv_timer_t *t)
{
	struct game_screen *g = lv_timer_get_user_data(t);

	battery_warn_hide(g);
}

static lv_obj_t *battery_box(lv_color_t bg)
{
	lv_obj_t *box = lv_label_create(lv_layer_top());

	lv_obj_set_style_bg_opa(box, LV_OPA_90, 0);
	lv_obj_set_style_bg_color(box, bg, 0);
	lv_obj_set_style_radius(box, ui_px(8), 0);
	lv_obj_set_style_text_color(box, lv_color_white(), 0);
	lv_obj_set_style_text_font(box, UI_FONT_MID, 0);
	return box;
}

static void battery_warn_show(struct game_screen *g, int capacity)
{
	char text[160];
	int n;

	battery_warn_hide(g);
	n = lv_snprintf(text, sizeof(text), "%s  ", LV_SYMBOL_BATTERY_EMPTY);
	n += lv_snprintf(text + n, sizeof(text) - n, tr(S_BATTERY_LOW_FMT), capacity);
	lv_snprintf(text + n, sizeof(text) - n, "\n%s", tr(S_BATTERY_PLUG_IN));
	g->battery_warn = battery_box(lv_color_hex(0xb3261e));
	lv_obj_set_style_pad_hor(g->battery_warn, ui_px(16), 0);
	lv_obj_set_style_pad_ver(g->battery_warn, ui_px(10), 0);
	lv_obj_set_style_text_align(g->battery_warn, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_text(g->battery_warn, text);
	lv_obj_align(g->battery_warn, LV_ALIGN_TOP_MID, 0, ui_px(12));
	g->battery_timer = lv_timer_create(on_battery_timer, BATTERY_WARN_MS, g);
	lv_timer_set_repeat_count(g->battery_timer, 1);
	lv_timer_set_auto_delete(g->battery_timer, false);
}

static void battery_corner(struct game_screen *g, int capacity)
{
	if (capacity < 0) {
		if (g->battery_corner)
			lv_obj_delete(g->battery_corner);
		g->battery_corner = NULL;
		return;
	}
	if (!g->battery_corner) {
		/* the status bar's icon where the status bar has it (its right
		 * end at ui_edge(), in the middle of the header), on a dark
		 * backing around it, apart from the game */
		int32_t pad = ui_px(5);

		g->battery_corner = lv_obj_create(lv_layer_top());
		lv_obj_remove_style_all(g->battery_corner);
		lv_obj_set_scrollable(g->battery_corner, false);
		lv_obj_set_size(g->battery_corner, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
		lv_obj_set_style_bg_opa(g->battery_corner, LV_OPA_50, 0);
		lv_obj_set_style_bg_color(g->battery_corner, lv_color_black(), 0);
		lv_obj_set_style_radius(g->battery_corner, ui_px(8), 0);
		lv_obj_set_style_pad_all(g->battery_corner, pad, 0);
		battery_icon_create(g->battery_corner);
		lv_obj_update_layout(g->battery_corner);
		lv_obj_align(g->battery_corner, LV_ALIGN_TOP_RIGHT, pad - ui_edge(),
			     (ui_header_h() - lv_obj_get_height(g->battery_corner)) / 2);
	}
	battery_icon_set(lv_obj_get_child(g->battery_corner, 0), capacity, false);
}

/* The battery as the context says: a warning at each level passed */
static void battery_follow(struct game_screen *g, const struct gui_ctx *c)
{
	int cap = c ? c->power.capacity : -1;
	bool low = c && c->power.available && c->power.present && !c->power.online && cap >= 0;
	bool warn = false;

	if (!low) {
		/* a charger (or no battery): from the start again */
		g->battery_next = 0;
		battery_warn_hide(g);
		battery_corner(g, -1);
		return;
	}
	while (g->battery_next < BATTERY_LEVELS && cap <= battery_levels[g->battery_next]) {
		g->battery_next++;
		warn = true;
	}
	if (warn)
		battery_warn_show(g, cap);
	battery_corner(g, cap <= BATTERY_CRITICAL ? cap : -1);
}

static void stop_waiting(struct game_screen *g)
{
	if (g->wait)
		lv_timer_delete(g->wait);
	g->wait = NULL;
	if (g->loading)
		lv_obj_delete(g->loading);
	g->loading = NULL;
}

static void show_message(struct game_screen *g, const char *text)
{
	lv_obj_t *body, *label;

	stop_waiting(g);
	lv_obj_set_style_bg_opa(g->scr, LV_OPA_COVER, 0);
	screen_console_style(g->scr);
	console_header(g->scr, LV_SYMBOL_PLAY, game_title(g->game));
	body = screen_body(g->scr);
	label = lv_label_create(body);
	lv_obj_set_width(label, LV_PCT(100));
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
	lv_label_set_text_fmt(label, LV_SYMBOL_WARNING "  %s", text);
}

/* ---- a launch that failed --------------------------------------------------- */

#define LOG_TAIL 12288	/* bytes of the log the screen shows */

static void show_log(struct game_screen *g, bool show)
{
	char *tail;

	g->log_shown = show;
	error_hints(g);
	if (show && !lv_label_get_text(g->err_log)[0]) {
		tail = malloc(LOG_TAIL);
		if (tail && game_log_tail(g->log, tail, LOG_TAIL))
			lv_label_set_text(g->err_log, tail);
		else
			lv_label_set_text(g->err_log, tr(S_GAME_LOG_NONE));
		free(tail);
	}
	if (show) {
		lv_obj_set_hidden(g->err_info, true);
		lv_obj_set_hidden(g->err_log, false);
		lv_obj_update_layout(g->err_body);
		lv_obj_scroll_to_y(g->err_body, LV_COORD_MAX, LV_ANIM_OFF);	/* its end */
	} else {
		lv_obj_set_hidden(g->err_log, true);
		lv_obj_set_hidden(g->err_info, false);
		lv_obj_scroll_to_y(g->err_body, 0, LV_ANIM_OFF);
	}
}

/* What the buttons do: Y and X only if there is something to do */
static void error_hints(struct game_screen *g)
{
	const char *x = g->log[0] ? "X" : NULL, *y = g->can_report ? "Y" : NULL;
	const char *pairs[8], *text[8];
	int n = 0;

	/* footer_set() ends at the first NULL: the ones there are, in order */
	if (y) {
		pairs[n] = y;
		text[n++] = tr(S_REPORT);
	}
	if (x) {
		pairs[n] = x;
		text[n++] = tr(g->log_shown ? S_GAME_EXPLAIN : S_GAME_LOG);
	}
	pairs[n] = "B";
	text[n++] = tr(S_BACK);
	pairs[n] = "A";
	text[n++] = tr(g->heal_offer ? S_GAME_HEAL_RETRY : S_GAME_RETRY);
	if (n == 4)
		footer_set(g->err_footer, pairs[0], text[0], pairs[1], text[1], pairs[2], text[2],
			   pairs[3], text[3], NULL);
	else if (n == 3)
		footer_set(g->err_footer, pairs[0], text[0], pairs[1], text[1], pairs[2], text[2], NULL);
	else
		footer_set(g->err_footer, pairs[0], text[0], pairs[1], text[1], NULL);
}

/* The screen made again for the game, which starts again */
static void retry(struct game_screen *g)
{
	lv_group_t *group = lv_group_get_default();

	if (port_input_2d() == group)
		port_input_set_2d(NULL);
	lv_group_remove_all_objs(group);
	lv_obj_clean(g->scr);
	lv_obj_remove_local_style_prop(g->scr, LV_STYLE_BG_OPA, 0);
	g->err_body = g->err_info = g->err_log = g->err_footer = g->err_text = NULL;
	g->log_shown = false;
	g->heal_offer = g->healing = false;
	g->dark_ticks = 0;
	launch(g);
}

static void on_error_key(lv_event_t *e)
{
	struct game_screen *g = lv_event_get_user_data(e);
	uint32_t key = lv_event_get_key(e);
	int32_t step = ui_cell() * 3;

	if (key == UI_LV_KEY_ALT && g->log[0]) {
		show_log(g, !g->log_shown);
	} else if (key == UI_LV_KEY_ALT2 && g->can_report) {
		char name[64];

		gui_action_post_str(ACT_REPORT, game_log_name(g->game, name, sizeof(name)));
		ui_toast(tr(S_REPORT_SAVING));
	} else if (key == LV_KEY_UP || key == LV_KEY_DOWN) {
		lv_obj_scroll_by_bounded(g->err_body, 0, key == LV_KEY_UP ? step : -step, LV_ANIM_OFF);
	} else if (key == LV_KEY_ESC && g->log_shown) {
		show_log(g, false);
		port_input_take_back();
	}
}

static void on_error_click(lv_event_t *e)
{
	struct game_screen *g = lv_event_get_user_data(e);
	struct game_heal *job;

	if (g->healing)
		return;		/* its answer comes: then the game starts */
	if (!g->heal_offer) {
		retry(g);
		return;
	}
	job = malloc(sizeof(*job));
	if (!job)
		return;
	*job = g->heal;
	g->healing = true;
	gui_action_post_data(ACT_GAME_HEAL, 0, job);
	ui_toast(tr(S_GAME_HEALING));
}

/* NOTIFY_GAME_HEAL: fixed, the game starts again (a path made writable is in
 * its layer: its ini read again first); else why not, A then only starts it */
void game_screen_healed(int result, const char *what)
{
	struct game_screen *g = shown;
	char text[256];

	if (!g || !g->healing)
		return;
	g->healing = false;
	g->heal_offer = false;
	if (result == GAME_HEAL_DONE) {
		lv_snprintf(text, sizeof(text), LV_SYMBOL_OK "  %s", tr(S_GAME_HEALED));
		ui_toast(text);
		if (g->heal.kind == GAME_HEAL_WRITABLE)
			view_games_reload(g->heal.folder);
		retry(g);
		return;
	}
	lv_snprintf(text, sizeof(text), LV_SYMBOL_WARNING "  ");
	lv_snprintf(text + strlen(text), sizeof(text) - strlen(text),
		    tr(result == GAME_HEAL_NEED ? S_GAME_HEAL_NEED_FMT : result == GAME_HEAL_EXISTS ?
		       S_GAME_HEAL_EXISTS_FMT : result == GAME_HEAL_BUSY ? S_GAME_HEAL_BUSY_FMT :
		       S_GAME_HEAL_FAILED_FMT), g->heal.arg);
	ui_toast(text);
	/* the text no longer offers what A does not do now */
	if (g->err_text) {
		char *t = strdup(lv_label_get_text(g->err_text));

		if (t && strlen(t) > g->err_text_base) {
			t[g->err_text_base] = '\0';
			lv_label_set_text(g->err_text, t);
		}
		free(t);
		LOGI("game", "heal failed: the offer %s the text", strlen(lv_label_get_text(g->err_text)) >
		     g->err_text_base ? "still in" : "gone from");
	}
	error_hints(g);
}

/*
 * The launch failed: title, text (what happened, what to do) and the
 * detail line (the status, where the log is: g->log). The body takes the
 * keys: A, X, Up, Down (port_input_set_2d(): they come as keys), B.
 */
static void show_error(struct game_screen *g, const char *title, const char *text, const char *detail)
{
	lv_group_t *group = lv_group_get_default();
	lv_obj_t *label;

	stop_waiting(g);
	lv_obj_set_style_bg_opa(g->scr, LV_OPA_COVER, 0);
	screen_console_style(g->scr);
	console_header(g->scr, LV_SYMBOL_PLAY, game_title(g->game));
	g->err_footer = footer_create(g->scr);
	g->err_body = screen_body(g->scr);
	lv_obj_set_scroll_dir(g->err_body, LV_DIR_VER);
	ui_list_text(g->err_body);	/* a text: the bar while some of it is out */
	lv_obj_set_style_outline_width(g->err_body, 0, LV_STATE_FOCUS_KEY);
	lv_obj_set_style_outline_width(g->err_body, 0, LV_STATE_FOCUSED);

	g->err_info = lv_obj_create(g->err_body);
	lv_obj_remove_style_all(g->err_info);
	lv_obj_set_size(g->err_info, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(g->err_info, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(g->err_info, ui_cell() / 2, 0);
	lv_obj_set_scrollable(g->err_info, false);
	label = lv_label_create(g->err_info);
	lv_obj_set_width(label, LV_PCT(100));
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(label, UI_COLOR_WARN, 0);
	lv_label_set_text_fmt(label, LV_SYMBOL_WARNING "  %s", title);
	label = lv_label_create(g->err_info);
	lv_obj_set_width(label, LV_PCT(100));
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
	lv_label_set_text(label, text);
	g->err_text = label;
	if (detail && *detail) {
		label = lv_label_create(g->err_info);
		lv_obj_set_width(label, LV_PCT(100));
		lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
		lv_obj_set_style_text_font(label, UI_FONT_SMALL, 0);
		lv_obj_set_style_text_color(label, UI_COLOR_DIM, 0);
		lv_label_set_text(label, detail);
	}
	g->err_log = lv_label_create(g->err_body);
	lv_obj_set_width(g->err_log, LV_PCT(100));
	lv_label_set_long_mode(g->err_log, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_font(g->err_log, UI_FONT_SMALL, 0);
	lv_label_set_text(g->err_log, "");
	lv_obj_set_hidden(g->err_log, true);

	lv_group_add_obj(group, g->err_body);
	lv_obj_add_event_cb(g->err_body, on_error_key, LV_EVENT_KEY, g);
	lv_obj_add_event_cb(g->err_body, on_error_click, LV_EVENT_CLICKED, g);
	lv_group_focus_obj(g->err_body);
	port_input_set_2d(group);
	g->can_report = view_platform() && game_setting("BARE_APP_REPORT", view_platform()->report);
	error_hints(g);
}

/* The game ended by itself with this status and its log says it failed
 * (e) or it did not start (status -1): what the screen says */
static void show_failed(struct game_screen *g, int status, const struct game_error *e)
{
	char text[GAME_ERROR_TEXT + 512], detail[PATH_MAX + 64];
	bool known = e && e->text[0];	/* a rule says what happened */
	int n = 0;

	if (known)
		n = snprintf(text, sizeof(text), "%s", e->text);
	else if (status < 0)
		n = snprintf(text, sizeof(text), "%s", tr(S_GAME_ERR_PROGRAM));
	else if (WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL)
		n = snprintf(text, sizeof(text), "%s", tr(S_GAME_ERR_KILLED));
	else if (WIFSIGNALED(status))
		n = snprintf(text, sizeof(text), tr(S_GAME_ERR_CRASH_FMT), WTERMSIG(status));
	else if (WEXITSTATUS(status))
		n = snprintf(text, sizeof(text), tr(S_GAME_ERR_EXIT_FMT), WEXITSTATUS(status));
	else
		text[0] = '\0';
	if (n < 0 || (size_t)n >= sizeof(text))
		n = 0;
	snprintf(text + n, sizeof(text) - (size_t)n, "%s%s", n ? "\n\n" : "",
		 tr(known || status < 0 ? S_GAME_ERR_MORE : S_GAME_ERR_ADVICE));
	if (view_platform() && game_setting("BARE_APP_REPORT", view_platform()->report)) {
		n = (int)strlen(text);
		snprintf(text + n, sizeof(text) - (size_t)n, " %s", tr(S_GAME_ERR_REPORT));
	}

	/* what the device can fix: said, and A does it */
	if (e && view_platform() && game_setting("BARE_APP_GAME_INSTALL", view_platform()->game_install) &&
	    g->game.def) {
		char folder[128];

		g->heal_offer = game_heal_of(e, game_log_name(g->game, folder, sizeof(folder)),
					     !strcmp(g->game.def->id, "wine"), &g->heal);
	}
	g->err_text_base = strlen(text);
	if (g->heal_offer) {
		n = (int)strlen(text);
		snprintf(text + n, sizeof(text) - (size_t)n, "\n\n");
		n = (int)strlen(text);
		snprintf(text + n, sizeof(text) - (size_t)n,
			 tr(g->heal.kind == GAME_HEAL_DLL ? S_GAME_HEAL_DLL_FMT : S_GAME_HEAL_WRITABLE_FMT),
			 g->heal.arg);
	}

	n = 0;
	detail[0] = '\0';
	if (status >= 0 && WIFSIGNALED(status))
		n = snprintf(detail, sizeof(detail), tr(S_GAME_ERR_SIGNAL_FMT), WTERMSIG(status));
	else if (status >= 0)
		n = snprintf(detail, sizeof(detail), tr(S_GAME_ERR_STATUS_FMT), WEXITSTATUS(status));
	if (n < 0 || (size_t)n >= sizeof(detail))
		n = 0;
	if (g->log[0]) {
		snprintf(detail + n, sizeof(detail) - (size_t)n, "%s", n ? ".  " : "");
		n = (int)strlen(detail);
		snprintf(detail + n, sizeof(detail) - (size_t)n, tr(S_GAME_LOG_AT_FMT), g->log);
	}
	LOGI("game", "the launch failed: %s%s%s, log %s", status < 0 ? "did not start" :
	     WIFSIGNALED(status) ? "signal" : "exit status",
	     e && e->rule[0] ? ", rule " : "", e && e->rule[0] ? e->rule : "", g->log[0] ? g->log : "none");
	show_error(g, tr(status < 0 ? S_GAME_NOT_STARTED : S_GAME_ERROR), text, detail);
}

static void show_hint(struct game_screen *g)
{
	const struct gui_ctx *c = view_ctx();

	if (c && c->settings.game_hint)
		ui_toast(game_hint(g->game, view_platform()));
}

static void on_wait(lv_timer_t *t)
{
	struct game_screen *g = lv_timer_get_user_data(t);

	/* black frames: still loading (Serious Sam), unless they go on and on */
	if (!view_video_lit() && (!view_video_frames() || ++g->dark_ticks < DARK_TICKS))
		return;
	stop_waiting(g);
	show_hint(g);
}

/* The device turned: the game's mouse moves */
static void gyro_move(struct game_screen *g, const struct gp_event *ev, const struct gp_remap *m)
{
	struct gp_event mv = { .type = GP_EV_MOUSE_MOVE };
	float counts, x, y;

	if (!gp_remap_gyro(m, g->gyro_default)) {
		g->gyro_rest[0] = g->gyro_rest[1] = 0;
		return;
	}
	counts = g->gyro_counts * gp_remap_gyro_sens(m);
	x = ev->mx * counts + g->gyro_rest[0];
	y = ev->my * counts + g->gyro_rest[1];
	mv.dx = (int)lrintf(x);
	mv.dy = (int)lrintf(y);
	g->gyro_rest[0] = x - mv.dx;
	g->gyro_rest[1] = y - mv.dy;
	if (mv.dx || mv.dy)
		view_video_input(&mv);
}

static void on_input(const struct gp_event *ev, void *ud)
{
	struct game_screen *g = ud;
	const struct gp_remap *m;
	struct gp_event mapped;

	if (ev->type == GP_EV_MOTION) {
		gyro_move(g, ev, ctx_controls(view_ctx(), g->key));
		return;
	}

	if (ev->type == GP_EV_BUTTON && ev->code == view_game_minimize_button()) {
		if (ev->pressed && !ev->repeat) {
			view_video_minimize();
			gui_action_post(ACT_BACK, 0);	/* deinit leaves it running */
		}
		return;
	}
	if (ev->type == GP_EV_BUTTON && game_trigger_volume(g->game, view_platform()) &&
	    (ev->code == GP_L2 || ev->code == GP_R2)) {
		if (ev->pressed)
			gui_action_post(ACT_VOLUME_STEP, ev->code == GP_R2 ? VIEW_VOLUME_STEP
									   : -VIEW_VOLUME_STEP);
		return;
	}
	m = ctx_controls(view_ctx(), g->key);
	if (m && ev->type == GP_EV_BUTTON) {
		mapped = *ev;
		mapped.code = ev->stick ? gp_remap_stick_dir(m, ev->code) : gp_remap_apply(m, ev->code);
		if (mapped.code != GP_NONE)
			view_video_input(&mapped);
		return;
	}
	if (ev->type == GP_EV_AXIS && ev->code >= 0 && ev->code < GP_AXIS_COUNT) {
		int s = ev->code / 2, a;
		float v[2];

		g->axes[ev->code] = ev->value;
		gp_remap_stick(m, s, g->axes[2 * s], g->axes[2 * s + 1], &v[0], &v[1]);
		for (a = 2 * s; a < 2 * s + 2; a++) {
			/* the one that moved always: what the game had before
			 * may not be what it has now (paused, started again) */
			if (a != ev->code && v[a - 2 * s] == g->sent[a])
				continue;
			mapped = *ev;
			mapped.code = (enum gp_axis)a;
			mapped.value = v[a - 2 * s];
			g->sent[a] = mapped.value;
			view_video_input(&mapped);
		}
		return;
	}
	view_video_input(ev);
}

static void on_end(int status, bool quit, void *ud)
{
	struct game_screen *g = ud;
	struct game_error e;
	char name[64];

	view_input_release(g);
	view_video_on_end(NULL, NULL);
	if (quit) {
		gui_action_post(ACT_BACK, 0);	/* the player ended it: nothing failed */
		return;
	}
	/* its last launch, the one that has just ended */
	if (!game_log_path(view_game_logs(), game_log_name(g->game, name, sizeof(name)), 1, g->log,
			   sizeof(g->log)))
		g->log[0] = '\0';
	game_error_find(game_error_rules(), g->log[0] ? g->log : NULL, status, i18n_lang(), &e);
	if (!e.failed) {
		gui_action_post(ACT_BACK, 0);	/* Quit in the game's menu */
		return;
	}
	show_failed(g, status, &e);
}

static void *game_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct game_screen *g = calloc(1, sizeof(*g));

	(void)parent;
	if (!g)
		return NULL;
	g->game = view_game_selected();
	game_key(g->game, g->key);
	g->gyro_default = game_gyro(g->game, &g->gyro_counts);
	g->scr = lv_obj_create(NULL);
	*root = g->scr;
	game_shown = true;
	shown = g;
	launch(g);
	return g;
}

/* The game starts (or comes back from minimised); a message if it cannot */
/* Its saved games are being restored (ctl_backup: ctx saves) */
static bool restoring(const struct game_screen *g)
{
	const struct gui_ctx *c = view_ctx();
	char name[128];

	return c && c->saves.state == SAVES_RESTORING && game_log_name(g->game, name, sizeof(name)) &&
	       !strcmp(c->saves.folder, name);
}

static void launch(struct game_screen *g)
{
	char text[256];

	game_log_forget();
	if (!g->game.def) {
		show_error(g, tr(S_GAME_NOT_STARTED), tr(S_GAME_FAILED), NULL);
	} else if (restoring(g)) {
		/* not over its data being written: after the restore */
		show_message(g, tr(S_GAME_RESTORING));
	} else if (game_log_name(g->game, text, sizeof(text)) && game_deleting(text)) {
		/* not from a folder going away under it (the site's delete) */
		show_message(g, tr(S_GAME_DELETING));
	} else if (view_video_set(VIDEO_GAME) == 0) {	/* or back from minimised */
		/* the home screen puts it first (a game of the tiles: not the
		 * stress test, a round button) */
#ifdef CONFIG_GAME_BENCH
		if (g->game.def != &game_bench)
#endif
			gui_action_post_str(ACT_GAME_PLAYED, g->key);
		lv_obj_set_style_bg_opa(g->scr, LV_OPA_TRANSP, 0);
		view_input_grab(on_input, g);
		view_video_on_end(on_end, g);
		g->fps_default = game_fps_limit(g->game);
		g->fps_limit = ctx_fps_limit(view_ctx(), g->key, g->fps_default);
		view_video_frame_limit(g->fps_limit);
		if (view_video_lit()) {
			show_hint(g);
			return;
		}
		g->loading = lv_label_create(g->scr);	/* over the black video layer */
		lv_obj_set_style_text_color(g->loading, lv_color_white(), 0);
		lv_obj_set_style_text_font(g->loading, UI_FONT_MID, 0);
		lv_label_set_text(g->loading, tr(S_GAME_LOADING));
		lv_obj_center(g->loading);
		g->wait = lv_timer_create(on_wait, WAIT_MS, g);
	} else if (view_memcal_running()) {	/* view_video_set() refused it */
		show_message(g, tr(S_MC_GAME_BLOCKED));
	} else if (!view_video_available()) {
		show_message(g, tr(S_LAYERS_NO_VIDEO));
	} else if (game_missing_text(g->game, text, sizeof(text))) {
		show_error(g, tr(S_GAME_NOT_STARTED), text, NULL);
	} else if (game_log_last()[0]) {
		/* it got as far as its log: that says why */
		snprintf(g->log, sizeof(g->log), "%s", game_log_last());
		show_failed(g, -1, NULL);
	} else {
		show_error(g, tr(S_GAME_NOT_STARTED), tr(S_GAME_FAILED), NULL);
	}
}

static void game_deinit(void *self)
{
	struct game_screen *g = self;

	if (g->wait)
		lv_timer_delete(g->wait);
	battery_warn_hide(g);
	battery_corner(g, -1);
	game_shown = false;
	if (shown == g)
		shown = NULL;
	if (g->err_body && port_input_2d() == lv_group_get_default())
		port_input_set_2d(NULL);
	view_input_release(g);
	view_video_on_end(NULL, NULL);
	if (view_video_minimized() == VIDEO_NONE)
		view_video_set(VIDEO_NONE);
	free(g);
}

static void game_update(void *self, const struct gui_ctx *ctx, uint32_t changed)
{
	struct game_screen *g = self;

	/* only over a game that runs, not over a message */
	if ((changed & CTX_POWER) && (view_video_frames() || g->loading))
		battery_follow(g, ctx);
	if ((changed & CTX_SETTINGS) && (view_video_frames() || g->loading) &&
	    ctx_fps_limit(ctx, g->key, g->fps_default) != g->fps_limit) {
		g->fps_limit = ctx_fps_limit(ctx, g->key, g->fps_default);
		view_video_frame_limit(g->fps_limit);
	}
}

const struct widget_ops game_screen = {
	.name = "game",
	.deps = CTX_POWER | CTX_SETTINGS,
	.init = game_init,
	.update = game_update,
	.deinit = game_deinit,
};
