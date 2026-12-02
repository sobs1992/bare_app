/*
 * Settings, laid out like a console's system settings: the categories in a
 * column on the left, the settings of the chosen one on the right, what the
 * buttons do at the bottom. Up and Down go along a column (the screen's
 * group gets them as keys, port_input_set_2d()); Right or A goes into the
 * settings, Left or B back to the categories, B there closes the screen.
 * In the settings Left and Right move a slider, A changes a choice or
 * opens the screen of a link. A on the date and time edits it in its row:
 * Left and Right choose a field, Up and Down change it, A sets the clock,
 * B leaves it as it was.
 *
 * The categories from the often changed to the rare, as a phone's and a
 * console's (B2): what connects first, then the screen and the sound, the
 * devices, the games, the battery, the system (what the device is last):
 *
 *   Wi-Fi     the network: opens the Wi-Fi screen; the stream on or off,
 *             its address and viewers (CONFIG_STREAM); the address (CTX_WIFI)
 *   Bluetooth on, off, what is connected: opens the Bluetooth screen; after
 *             how long a pad left unused is disconnected, headphones
 *             never (never, 5, 10, 15, 30 minutes: A the next one up,
 *             also from other minutes the file has; set with no
 *             adapter too); the adapter itself (its USB maker and
 *             product) (CTX_BT)
 *   Screen    brightness (CTX_DISPLAY), auto sleep (off, 3, 5, 10, 30
 *             minutes: A the next one up, also from other minutes the
 *             file has)
 *   Sound     one volume: the output heard now's (B1, ctl_audio keeps one
 *             for each and switches them itself; the quick menu and the
 *             volume keys set the same), the output (CTX_AUDIO)
 *   Devices   the pads' triggers normal or swapped (L1/L2, R1/R2;
 *             CTX_SETTINGS, CONFIG_INPUT_PAD: shown with no pad too, set
 *             beforehand); the motion sensor, plugged in or not (CTX_INPUT):
 *             opens its screen (CONFIG_INPUT_IMU); the input test (opens its
 *             screen)
 *   Games     the space on the games card and in the device's memory, every
 *             game with what it takes on the card, the largest first; A
 *             its data (screens/settings_games.c: CTX_FILES counts them,
 *             CTX_USB_DISK: none while the card is with the computer)
 *   Battery   the charge limit (CTX_SYSTEM, if there is a choice), its level
 *             (CTX_POWER)
 *   System    what is changed first: language (CTX_SETTINGS), date and
 *             time (set if the platform can: CTX_SYSTEM), hibernation
 *             (CTX_SETTINGS, if the platform has it), the lock screen; the
 *             GPU's top clock (CTX_SYSTEM, if there is a choice) and right
 *             under it "Memory calibration" if it can calibrate its memory
 *             (CTX_MEMCAL: opens its screen); "The device in a browser" if
 *             it has a PIN file or its server (CTX_WEB: opens its screen,
 *             where the site's mode is); "Automatic copies of saves" if it
 *             makes them (CTX_SAVES, ACT_SET_AUTOBACKUP); "Save a report" if
 *             the platform writes them (ACT_REPORT without a game); the
 *             stress test (a game: starts it; a game minimised is closed
 *             first if the player says so); at the end what the device is:
 *             "System update" if the platform has A/B slots (CTX_UPDATE:
 *             opens its screen), the device (CTX_SYSTEM: its model)
 *
 * The rows say what they are (widget.h, ui_row_kind): a value that A, Left
 * or Right change, or a screen A opens ("›" after it), in blue; information
 * grey and without a line, as a caption; a row that cannot do its thing now
 * (no backlight, no mixer, the sensor unplugged, no Wi-Fi or Bluetooth
 * adapter) grey all over, the focus still comes to it. A link's value (a
 * network's, a device's name) is cut with dots, the "›" after it: on its
 * name's line, or under it where not even a short one fits there (a narrow
 * screen: link_fit()); the other values are the application's own words
 * and information, read whole: under the name if longer than its line. The
 * categories' column is as wide as the longest name needs (SIDE_CELLS at
 * least). With -v each category logs its rows
 * ("settings: rows of N: ...": tests/ui_settings.py, invariant 14).
 *
 * Only the chosen category's rows exist; it is kept while the application
 * runs, so the screen rebuilt in another language shows the same one. The
 * categories scroll if there are more than the column holds.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../widget.h"
#include "core/log.h"
#include "games/game.h"
#include "gui/action.h"
#if defined(CONFIG_GAMES) && defined(CONFIG_SCREEN_FILES)
#define HAVE_GAMES_LIST
#include "settings_games.h"
#endif

#define STEP 5		/* percent per slider step */
#define SIDE_CELLS 7	/* the categories' column */
#define ROW_CELLS 2	/* a category, a setting at least */

enum row_id {
	R_BRIGHTNESS, R_AUTO_SLEEP, R_VOLUME, R_OUTPUT, R_WIFI, R_IP, R_STREAM, R_STREAM_URL, R_BT, R_BT_IDLE,
	R_BT_ADAPTER,
	R_PAD_TRIGGERS, R_MOTION, R_LANG, R_CLOCK,
	R_HIBERNATE, R_LOCK, R_GPU, R_DEVICE, R_UPDATE, R_MEMCAL, R_REPORT, R_AUTOBACKUP, R_WEB, R_BATTERY, R_CHARGE, R_INPUT_TEST, R_BENCH,
	R_COUNT
};

enum row_kind {
	ROW_SLIDER,	/* Left, Right */
	ROW_CHOICE,	/* A: the next value */
	ROW_LINK,	/* A: another screen */
	ROW_CLOCK,	/* A: edited in place */
	ROW_ACTION,	/* A: done here (a report) */
	ROW_INFO,	/* not focusable */
};

/* The date and time as edited, in the order shown */
enum { CLOCK_DAY, CLOCK_MONTH, CLOCK_YEAR, CLOCK_HOUR, CLOCK_MINUTE, CLOCK_FIELDS };

struct settings;

struct row {
	struct settings *s;
	enum row_id id;
	enum row_kind kind;
	lv_obj_t *obj, *value, *slider;		/* obj NULL: not in the panel */
	lv_obj_t *name, *arrow;			/* a link's "›", apart from its value */
};

struct category {
	const char *symbol;
	enum str_id name;
	void (*build)(struct settings *s);
};

struct settings {
	lv_obj_t *panel, *footer;
	lv_obj_t *side;			/* the categories */
	lv_obj_t *cats[8];
	lv_group_t *group;
	int cat;			/* in the panel */
	int32_t row_h;
	struct row rows[R_COUNT];
	int shown_brightness;	/* -2: nothing yet */
	int shown_volume;	/* the output heard now's: the same */
	enum audio_output output;
	bool pad_swapped;	/* the pads' triggers, shown */
	bool stream;
	bool hibernate;
	bool lock_screen;
	bool autobackup;
	int auto_sleep;		/* minutes, shown */
	int bt_idle;		/* minutes, shown */
	int gpu_next;		/* the GPU top clock A chooses, MHz */
	int charge_next;	/* the charge limit A chooses, % */
	lv_timer_t *viewers;	/* the stream's row: its viewers change */
	lv_timer_t *clock;	/* the date and time row: the time goes on */
	bool editing;		/* the date and time, in its row */
	int field;		/* CLOCK_DAY... */
	int edit[CLOCK_FIELDS];
#ifdef HAVE_GAMES_LIST
	struct sgames *games;	/* the Games category's list, NULL not shown */
#endif
};

/* Auto sleep: never (off), then these minutes, rising; A the next one up,
 * also from a value the settings file has that is none of them (7: 10);
 * from the last or above it, off */
static const int auto_sleep_choices[] = { 0, 3, 5, 10, 30 };

static int auto_sleep_next(int now)
{
	size_t i, n = sizeof(auto_sleep_choices) / sizeof(auto_sleep_choices[0]);

	for (i = 0; i < n; i++)
		if (auto_sleep_choices[i] > now)
			return auto_sleep_choices[i];
	return auto_sleep_choices[0];
}

/* Bluetooth's devices left unused: never, then these minutes, rising; A
 * the next one up, also from a value the settings file has that is none of
 * them (7: 10); from the last or above it, never */
static const int bt_idle_choices[] = { 0, 5, 10, 15, 30 };

static int bt_idle_next(int now)
{
	size_t i, n = sizeof(bt_idle_choices) / sizeof(bt_idle_choices[0]);

	for (i = 0; i < n; i++)
		if (bt_idle_choices[i] > now)
			return bt_idle_choices[i];
	return bt_idle_choices[0];
}

static int kept_cat;	/* the category last shown */
static int kept_row = -1;	/* the link row whose screen was opened: focused again */

/* ---- rows --------------------------------------------------------------- */

static bool row_shown(const struct row *r)
{
	return r->obj && !lv_obj_is_hidden(r->obj);
}

static void focus_cat(struct settings *s)
{
	lv_group_focus_obj(s->cats[s->cat]);
}

/* The next focusable row from obj (NULL: from the top) in dir (+1, -1) */
static lv_obj_t *row_next(struct settings *s, lv_obj_t *obj, int dir)
{
	int32_t n = (int32_t)lv_obj_get_child_count(s->panel);
	int32_t i = obj ? lv_obj_get_index(obj) + dir : dir > 0 ? 0 : n - 1;

	for (; i >= 0 && i < n; i += dir) {
		lv_obj_t *o = lv_obj_get_child(s->panel, i);

		if (lv_obj_get_group(o) && !lv_obj_is_hidden(o))
			return o;
	}
	return NULL;
}

static void show_slider(struct row *r, int percent)
{
	char text[16];

	lv_slider_set_value(r->slider, (percent + STEP / 2) / STEP, LV_ANIM_OFF);
	snprintf(text, sizeof(text), "%d%%", percent);
	ui_set_text(r->value, text);
}


/* ---- the date and time ---------------------------------------------------- */

static int days_in(int month, int year)
{
	static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;

	return month == 2 && leap ? 29 : days[month - 1];
}

/* The row's text: the time now, or the one edited with its field marked */
static void show_clock(struct settings *s)
{
	struct row *r = &s->rows[R_CLOCK];
	const int *v = s->edit;
	int now[CLOCK_FIELDS];
	char part[CLOCK_FIELDS][24], text[160];
	time_t t = time(NULL);
	struct tm tm;
	int i;

	if (!r->obj)
		return;
	if (!s->editing) {
		localtime_r(&t, &tm);
		now[CLOCK_DAY] = tm.tm_mday;
		now[CLOCK_MONTH] = tm.tm_mon + 1;
		now[CLOCK_YEAR] = tm.tm_year + 1900;
		now[CLOCK_HOUR] = tm.tm_hour;
		now[CLOCK_MINUTE] = tm.tm_min;
		v = now;
	}
	for (i = 0; i < CLOCK_FIELDS; i++) {
		const char *fmt = i == CLOCK_YEAR ? "%04d" : "%02d";
		char num[8];

		snprintf(num, sizeof(num), fmt, v[i]);
		if (s->editing && i == s->field)
			snprintf(part[i], sizeof(part[i]), "#%06x %s#",
				 (unsigned)(lv_color_to_u32(UI_COLOR_ACCENT) & 0xffffff), num);
		else
			snprintf(part[i], sizeof(part[i]), "%s", num);
	}
	snprintf(text, sizeof(text), "%s.%s.%s  %s:%s", part[CLOCK_DAY], part[CLOCK_MONTH],
		 part[CLOCK_YEAR], part[CLOCK_HOUR], part[CLOCK_MINUTE]);
	ui_set_text(r->value, text);
}

static void row_hints(struct row *r);

/* A link's value with its "›" on the name's line if they fit there whole,
 * or LINK_MIN_PX of it at least; else on a line of their own, cut there */
#define LINK_MIN_PX 64
static void link_fit(struct row *r)
{
	int32_t w = lv_obj_get_style_width(r->s->panel, 0) - 2 * (ui_cell() / 2) - 2 * ui_px(8);
	lv_point_t name, value, arrow;
	bool own_line;

	if (!r->obj || !r->value)
		return;
	lv_text_get_size(&name, lv_label_get_text(r->name), UI_FONT_MID, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	lv_text_get_size(&value, lv_label_get_text(r->value), UI_FONT_MID, 0, 0, LV_COORD_MAX,
			 r->kind == ROW_CLOCK ? LV_TEXT_FLAG_RECOLOR : LV_TEXT_FLAG_NONE);
	arrow.x = 0;
	if (r->arrow)
		lv_text_get_size(&arrow, LV_SYMBOL_RIGHT, UI_FONT_MID, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	own_line = name.x + arrow.x + LV_MIN(value.x, LINK_MIN_PX) > w;
	if (value.x <= LINK_MIN_PX) {
		/* a short value (a switch's "On", a link's bare "›"): on the name's
		 * line, the name with dots if it must (round 4: "The device in a
		 * browser" and "Automatic copies of saves" on 480x320 were 1.5 rows
		 * high, a step past them left that much empty) */
		int32_t cw = lv_obj_get_content_width(r->obj);	/* laid out: the row's own */
		int32_t room = (cw > 0 ? LV_MIN(cw, w) : w) - value.x - arrow.x - 3 * lv_obj_get_style_pad_column(r->obj, 0);

		if (room >= w / 2) {
			own_line = false;
			lv_label_set_long_mode(r->name, LV_LABEL_LONG_MODE_DOTS);
			lv_obj_set_width(r->name, name.x > room ? room : LV_SIZE_CONTENT);
			lv_obj_set_height(r->name, lv_font_get_line_height(UI_FONT_MID));
		}
	}
	if (own_line != lv_obj_is_flex_in_new_track(r->value))
		lv_obj_set_flex_in_new_track(r->value, own_line);
}

/*
 * The other values (B-1's review: no text cut by height): information and
 * an action's own words are read, so they are whole: on the name's line if
 * they fit there; longer, in the rest of that line over as many lines as
 * they need (the label as wide as that rest: its height is its lines', the
 * row as high), or on lines of their own under the name when that takes
 * fewer lines (or the name leaves less than a third of the row). A choice is one line, as a link
 * (link_fit(): dots if longer).
 */
static void value_fit(struct row *r)
{
	int32_t w = lv_obj_get_content_width(r->obj), rest;
	lv_point_t name, value;

	if (!r->obj || r->kind == ROW_SLIDER)
		return;		/* a slider's value: on its line, as wide as "100%" (ui_row_slider()) */
	if (r->kind == ROW_LINK || r->kind == ROW_CHOICE || r->kind == ROW_CLOCK) {
		link_fit(r);
		return;
	}
	if (w <= 0)
		return;		/* not laid out yet: the next update */
	lv_text_get_size(&name, lv_label_get_text(r->name), lv_obj_get_style_text_font(r->name, 0), 0, 0,
			 LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	lv_text_get_size(&value, lv_label_get_text(r->value), lv_obj_get_style_text_font(r->value, 0), 0, 0,
			 LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	rest = w - name.x - lv_obj_get_style_pad_column(r->obj, 0);
	if (value.x <= rest) {
		lv_obj_set_width(r->value, LV_SIZE_CONTENT);
		lv_obj_set_flex_in_new_track(r->value, false);
	} else if (rest >= w / 3 && (value.x + rest - 1) / rest < 1 + (value.x + w - 1) / w) {
		/* fewer lines beside the name than under it */
		lv_obj_set_width(r->value, rest);
		lv_obj_set_flex_in_new_track(r->value, false);
	} else {
		lv_obj_set_width(r->value, w);
		lv_obj_set_flex_in_new_track(r->value, true);
	}
	lv_obj_set_style_text_align(r->value, LV_TEXT_ALIGN_RIGHT, 0);
}

static void values_fit(struct settings *s)
{
	int32_t unit = ui_caption_h();

	lv_obj_update_layout(s->panel);	/* the rows' widths (a category just built) */
	for (int i = 0; i < R_COUNT; i++)
		if (s->rows[i].obj && s->rows[i].value)
			value_fit(&s->rows[i]);
	/* information in whole half rows (round 3's review: the panel on the
	 * grid of ui_row_h(), a step leaves nothing of a row empty); so is a
	 * row whose value went under its name (round 4: "The device in a
	 * browser" and its "›" on 480x320 broke the grid of System) */
	for (int i = 0; i < R_COUNT; i++) {
		lv_obj_t *o = s->rows[i].obj;
		int32_t h;

		if (!o || s->rows[i].kind == ROW_SLIDER)
			continue;
		lv_obj_set_height(o, LV_SIZE_CONTENT);
		lv_obj_update_layout(o);
		h = lv_obj_get_height(o);
		if (h % unit)
			lv_obj_set_height(o, (h + unit - 1) / unit * unit);
	}
}

static void set_link(struct row *r, const char *text)
{
	ui_set_text(r->value, text);
	link_fit(r);
}

static void clock_edit(struct settings *s, bool on)
{
	time_t t = time(NULL);
	struct tm tm;

	s->editing = on;
	if (on) {
		localtime_r(&t, &tm);
		s->edit[CLOCK_DAY] = tm.tm_mday;
		s->edit[CLOCK_MONTH] = tm.tm_mon + 1;
		/* a clock never set says 1970 or so */
		s->edit[CLOCK_YEAR] = tm.tm_year + 1900 < 2026 ? 2026 : tm.tm_year + 1900;
		s->edit[CLOCK_HOUR] = tm.tm_hour;
		s->edit[CLOCK_MINUTE] = tm.tm_min;
		s->field = CLOCK_DAY;
	}
	/* edited: the field in blue in white; else blue, as any value A changes */
	lv_obj_set_style_text_color(s->rows[R_CLOCK].value, on ? lv_color_white() : UI_COLOR_ACCENT, 0);
	show_clock(s);
	row_hints(&s->rows[R_CLOCK]);
}

/* Up, Down: the field by one, round */
static void clock_step(struct settings *s, int dir)
{
	static const int lo[CLOCK_FIELDS] = { 1, 1, 2000, 0, 0 };
	int hi[CLOCK_FIELDS] = { 0, 12, 2099, 23, 59 }, *v = s->edit, f = s->field;

	hi[CLOCK_DAY] = days_in(v[CLOCK_MONTH], v[CLOCK_YEAR]);
	v[f] += dir;
	if (v[f] > hi[f])
		v[f] = lo[f];
	else if (v[f] < lo[f])
		v[f] = hi[f];
	/* 31.01 -> February: the 28th or 29th */
	if (v[CLOCK_DAY] > days_in(v[CLOCK_MONTH], v[CLOCK_YEAR]))
		v[CLOCK_DAY] = days_in(v[CLOCK_MONTH], v[CLOCK_YEAR]);
	show_clock(s);
}

static void clock_set(struct settings *s)
{
	char when[24];

	snprintf(when, sizeof(when), "%04d-%02d-%02d %02d:%02d", s->edit[CLOCK_YEAR],
		 s->edit[CLOCK_MONTH], s->edit[CLOCK_DAY], s->edit[CLOCK_HOUR], s->edit[CLOCK_MINUTE]);
	gui_action_post_str(ACT_SET_CLOCK, when);
}

static void on_clock(lv_timer_t *t)
{
	struct settings *s = lv_timer_get_user_data(t);

	if (!s->editing)
		show_clock(s);
}

/* ---- the stress test ---------------------------------------------------- */

#ifdef CONFIG_GAME_BENCH
static void bench_open(void *unused)
{
	(void)unused;
	view_game_select((struct game_ref){ &game_bench, 0 });
	gui_action_post(ACT_OPEN_SCREEN, SCREEN_GAME);
}

/* A game in the video layer: another one is closed first if the player
 * says so (as home asks); the test itself comes back */
static void bench_start(struct settings *s)
{
	struct game_ref bench = { &game_bench, 0 }, running = view_game();

	if (view_video_minimized() == VIDEO_NONE || !running.def || game_ref_eq(running, bench)) {
		if (view_video_minimized() != VIDEO_NONE && !running.def)
			view_video_set(VIDEO_NONE);	/* not a game: nothing to keep */
		bench_open(NULL);
		return;
	}
	ui_close_and_start(lv_obj_get_screen(s->panel), tr(S_BENCH), bench_open, NULL);
}
#endif

/* ---- rows --------------------------------------------------------------- */

/* A or Left, Right (dir 0: A) on a row */
static void row_change(struct row *r, int dir)
{
	struct settings *s = r->s;
	int v;

	if (r->kind == ROW_SLIDER) {
		if (!dir || lv_obj_is_hidden(r->slider))
			return;
		v = (int)lv_slider_get_value(r->slider) + dir;
		if (v < lv_slider_get_min_value(r->slider) || v > lv_slider_get_max_value(r->slider))
			return;
		/* at once, the context follows (the same value: shown already) */
		show_slider(r, v * STEP);
		if (r->id == R_BRIGHTNESS) {
			s->shown_brightness = v * STEP;
			gui_action_post(ACT_SET_BRIGHTNESS, v * STEP);
		} else {	/* the output heard now's, as the quick menu and the keys */
			s->shown_volume = v * STEP;
			gui_action_post(ACT_SET_VOLUME, v * STEP);
		}
		return;
	}
	if (dir)
		return;
	switch (r->id) {
	case R_OUTPUT:
		gui_action_post(ACT_SET_AUDIO_OUT, (s->output + 1) % AUDIO_OUT_COUNT);
		break;
	case R_LANG:
		gui_action_post_str(ACT_SET_LANG, i18n_next(i18n_lang()));
		break;
	case R_PAD_TRIGGERS:
		gui_action_post(ACT_SET_PAD_TRIGGERS, !s->pad_swapped);
		break;
	case R_STREAM:
		gui_action_post(ACT_SET_STREAM, !s->stream);
		break;
	case R_HIBERNATE:
		gui_action_post(ACT_SET_HIBERNATE, !s->hibernate);
		break;
	case R_LOCK:
		gui_action_post(ACT_SET_LOCK_SCREEN, !s->lock_screen);
		break;
	case R_AUTOBACKUP:
		gui_action_post(ACT_SET_AUTOBACKUP, !s->autobackup);
		break;
	case R_WEB:
		kept_row = R_WEB;
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_WEB);
		break;
	case R_AUTO_SLEEP:
		gui_action_post(ACT_SET_AUTO_SLEEP, auto_sleep_next(s->auto_sleep));
		break;
	case R_BT_IDLE:
		gui_action_post(ACT_SET_BT_IDLE, bt_idle_next(s->bt_idle));
		break;
	case R_GPU:
		gui_action_post(ACT_SET_GPU_FREQ, s->gpu_next);
		break;
	case R_CHARGE:
		gui_action_post(ACT_SET_CHARGE_LIMIT, s->charge_next);
		break;
	case R_CLOCK:
		/* A: edit; A while editing: set (the time shown from then on) */
		if (s->editing)
			clock_set(s);
		clock_edit(s, !s->editing);
		break;
	case R_WIFI:
		kept_row = R_WIFI;
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_WIFI);
		break;
	case R_MOTION:
		kept_row = R_MOTION;
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_MOTION);
		break;
	case R_BT:
		kept_row = R_BT;
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_BLUETOOTH);
		break;
	case R_INPUT_TEST:
		kept_row = R_INPUT_TEST;
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_INPUT_TEST);
		break;
	case R_UPDATE:
		kept_row = R_UPDATE;
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_UPDATE);
		break;
	case R_MEMCAL:
		kept_row = R_MEMCAL;
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_MEMCAL);
		break;
	case R_REPORT:
		gui_action_post_str(ACT_REPORT, "");
		ui_note(LV_SYMBOL_SAVE, UI_NOTE_INFO, tr(S_REPORT_SAVING));
		break;
#ifdef CONFIG_GAME_BENCH
	case R_BENCH:
		bench_start(s);
		break;
#endif
	default:
		break;
	}
}

static void row_hints(struct row *r)
{
	const char *back = tr(S_BACK);

	if (r->kind == ROW_SLIDER && !lv_obj_is_hidden(r->slider))
		footer_set(r->s->footer, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_CHANGE), "B", back, NULL);
	else if (r->kind == ROW_CLOCK && r->s->editing)
		footer_set(r->s->footer, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_FIELD),
			   LV_SYMBOL_UP LV_SYMBOL_DOWN, tr(S_CHANGE), "B", tr(S_CANCEL), "A", tr(S_SAVE), NULL);
	else if (r->kind == ROW_CHOICE || r->kind == ROW_CLOCK)
		footer_set(r->s->footer, "B", back, "A", tr(S_CHANGE), NULL);
	else if (r->kind == ROW_LINK || r->kind == ROW_ACTION)
		footer_set(r->s->footer, "B", back, "A", tr(S_OK), NULL);
	else
		footer_set(r->s->footer, "B", back, NULL);
}

/* The panel is a list (ui_list()): it brings the row in whole itself, a
 * step by as little as it takes; Down on the last row to focus scrolls the
 * information under it (the device) in a row a press, Up on the first the
 * same above it (round 4) */
static void on_row_focused(lv_event_t *e)
{
	row_hints(lv_event_get_user_data(e));
}

static void on_row_key(lv_event_t *e)
{
	struct row *r = lv_event_get_user_data(e);
	lv_obj_t *to;

	if (r->kind == ROW_CLOCK && r->s->editing) {
		struct settings *s = r->s;

		switch (lv_event_get_key(e)) {
		case LV_KEY_UP:
		case LV_KEY_DOWN:
			clock_step(s, lv_event_get_key(e) == LV_KEY_UP ? 1 : -1);
			break;
		case LV_KEY_LEFT:
		case LV_KEY_RIGHT:
			s->field += lv_event_get_key(e) == LV_KEY_RIGHT ? 1 : -1;
			s->field = s->field < 0 ? 0 : s->field >= CLOCK_FIELDS ? CLOCK_FIELDS - 1 : s->field;
			show_clock(s);
			break;
		default:
			break;
		}
		return;
	}
	switch (lv_event_get_key(e)) {
	case LV_KEY_UP:
	case LV_KEY_DOWN:
		to = row_next(r->s, r->obj, lv_event_get_key(e) == LV_KEY_UP ? -1 : 1);
		if (to)
			lv_group_focus_obj(to);
		break;
	case LV_KEY_LEFT:
		if (r->kind == ROW_SLIDER && !lv_obj_is_hidden(r->slider))
			row_change(r, -1);
		else
			focus_cat(r->s);
		break;
	case LV_KEY_RIGHT:
		row_change(r, 1);
		break;
	default:
		break;
	}
}

static void on_row_click(lv_event_t *e)
{
	row_change(lv_event_get_user_data(e), 0);
}

/* B in the settings: back to the categories, not out of the screen; while
 * the date and time is edited: the edit is dropped */
static void on_row_cancel(lv_event_t *e)
{
	struct row *r = lv_event_get_user_data(e);

	port_input_take_back();
	if (r->kind == ROW_CLOCK && r->s->editing)
		clock_edit(r->s, false);
	else
		focus_cat(r->s);
}

/* The focus went elsewhere (a row hidden by a change): the edit with it */
static void on_row_defocused(lv_event_t *e)
{
	struct row *r = lv_event_get_user_data(e);

	if (r->kind == ROW_CLOCK && r->s->editing)
		clock_edit(r->s, false);
}

static lv_obj_t *label_new(lv_obj_t *parent, lv_color_t color)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(l, color, 0);
	lv_label_set_text(l, "");
	return l;
}

/* name on the left, the value on the right, a slider between them */
static struct row *row_new(struct settings *s, enum row_id id, enum row_kind kind,
			   enum str_id name)
{
	struct row *r = &s->rows[id];
	lv_obj_t *o = lv_obj_create(s->panel), *label;

	*r = (struct row){ .s = s, .id = id, .kind = kind, .obj = o };
	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_style_min_height(o, s->row_h, 0);
	lv_obj_set_style_pad_hor(o, ui_cell() / 2, 0);
	lv_obj_set_style_pad_ver(o, ui_px(8), 0);
	lv_obj_set_style_pad_row(o, ui_px(10), 0);
	lv_obj_set_style_pad_column(o, ui_px(8), 0);
	lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_set_style_border_width(o, 1, 0);
	lv_obj_set_style_border_color(o, UI_COLOR_LINE, 0);
	/* the name never wraps: a value too long for its line goes under it */
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(o, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scrollable(o, false);

	label = r->name = label_new(o, lv_color_white());
	lv_label_set_text(label, tr(name));
	r->value = label_new(o, ui_value_color(kind == ROW_INFO ? UI_ROW_INFO : kind == ROW_ACTION ? UI_ROW_ACTION :
					       kind == ROW_LINK ? UI_ROW_LINK : UI_ROW_CHOICE));
	if (kind == ROW_CLOCK)
		lv_label_set_recolor(r->value, true);	/* the field edited */
	if (kind == ROW_LINK || kind == ROW_CHOICE || kind == ROW_SLIDER || kind == ROW_CLOCK) {
		/* a name (a network's, a device's), a choice: one line, cut with
		 * dots (a link's "›" after it); on a line of its own if the name
		 * leaves too little (link_fit()) */
		ui_value_one_line(r->value);
	} else {
		/* our own words, information: read whole, under the name if
		 * longer than its line (value_fit()) */
		lv_label_set_long_mode(r->value, LV_LABEL_LONG_MODE_WRAP);
	}
	if (kind == ROW_LINK) {
		r->arrow = label_new(o, ui_value_color(UI_ROW_LINK));
		lv_label_set_text(r->arrow, LV_SYMBOL_RIGHT);
	}

	if (kind == ROW_SLIDER) {
		/* on the name's line, as the quick menu's: one height (round 3) */
		r->slider = ui_row_slider(o, r->value);
		lv_slider_set_range(r->slider, 0, 100 / STEP);
	}
	if (kind == ROW_INFO) {
		/* a caption, not an item: in the small font too (a long one, a
		 * model's, takes fewer lines: the rows after the last item fit
		 * with it in the window) */
		lv_obj_set_style_text_font(r->name, UI_FONT_SMALL, 0);
		lv_obj_set_style_text_font(r->value, UI_FONT_SMALL, 0);
		lv_obj_set_style_min_height(o, 0, 0);
		console_row_info(o);
	}
	else {
		console_focus_box(o);
		lv_group_add_obj(s->group, o);
		lv_obj_add_event_cb(o, on_row_focused, LV_EVENT_FOCUSED, r);
		lv_obj_add_event_cb(o, on_row_key, LV_EVENT_KEY, r);
		lv_obj_add_event_cb(o, on_row_click, LV_EVENT_CLICKED, r);
		lv_obj_add_event_cb(o, on_row_cancel, LV_EVENT_CANCEL, r);
		lv_obj_add_event_cb(o, on_row_defocused, LV_EVENT_DEFOCUSED, r);
	}
	return r;
}

/* ---- the categories ----------------------------------------------------- */

static void build_screen(struct settings *s)
{
	const struct gui_ctx *c = view_ctx();

	row_new(s, R_BRIGHTNESS, ROW_SLIDER, S_BRIGHTNESS);
	lv_slider_set_range(s->rows[R_BRIGHTNESS].slider, 1, 100 / STEP);
	if (c && c->system.can_sleep)
		row_new(s, R_AUTO_SLEEP, ROW_CHOICE, S_AUTO_SLEEP);
}

static void update_auto_sleep(struct settings *s, const struct gui_ctx *c)
{
	char text[32];

	s->auto_sleep = c->settings.auto_sleep;
	if (s->auto_sleep > 0)	/* any minutes as they are (7 from the file: "7 min") */
		snprintf(text, sizeof(text), tr(S_AUTO_SLEEP_FMT), s->auto_sleep);
	else
		snprintf(text, sizeof(text), "%s", tr(S_OFF));
	if (strcmp(lv_label_get_text(s->rows[R_AUTO_SLEEP].value), text))
		LOGD("settings", "auto sleep: %s", text);	/* tests: what the row shows */
	ui_set_text(s->rows[R_AUTO_SLEEP].value, text);
}

#ifdef CONFIG_AUDIO
static void build_sound(struct settings *s)
{
	/* one volume: the output heard now's (each output keeps its own:
	 * ctl_audio switches them), as the quick menu's */
	row_new(s, R_VOLUME, ROW_SLIDER, S_VOLUME);
	row_new(s, R_OUTPUT, ROW_CHOICE, S_OUTPUT);
}
#endif

#if defined(CONFIG_WIFI) && defined(CONFIG_SCREEN_WIFI)
static void build_internet(struct settings *s)
{
	row_new(s, R_WIFI, ROW_LINK, S_WIFI);
#ifdef CONFIG_STREAM
	/* a switch (round 2's R6: the address is not chosen), its address
	 * under it as information while it is on */
	row_new(s, R_STREAM, ROW_CHOICE, S_STREAM);
	row_new(s, R_STREAM_URL, ROW_INFO, S_STREAM_URL);
#endif
	row_new(s, R_IP, ROW_INFO, S_IP_ADDRESS);
}
#endif

#ifdef CONFIG_SCREEN_BLUETOOTH
static void build_bluetooth(struct settings *s)
{
	/* as Wi-Fi's: one line, its screen; the adapter (the name others see
	 * is no use to read here: round 2's R7) */
	row_new(s, R_BT, ROW_LINK, S_BT);
	row_new(s, R_BT_IDLE, ROW_CHOICE, S_BT_IDLE);
	row_new(s, R_BT_ADAPTER, ROW_INFO, S_BT_ADAPTER);
}
#endif

#if defined(CONFIG_INPUT_PAD) || defined(CONFIG_INPUT_IMU) || defined(CONFIG_SCREEN_INPUT_TEST)
#define HAVE_DEVICES
/* The devices of input: external pads, the motion sensor, the input test
 * of the device's own buttons and sticks (their tune and calibration) */
static void build_devices(struct settings *s)
{
#ifdef CONFIG_INPUT_PAD
	row_new(s, R_PAD_TRIGGERS, ROW_CHOICE, S_PAD_TRIGGERS);
#endif
#ifdef CONFIG_INPUT_IMU
	row_new(s, R_MOTION, ROW_LINK, S_MOTION);	/* plugged in or not: update_motion() */
#endif
#ifdef CONFIG_SCREEN_INPUT_TEST
	row_new(s, R_INPUT_TEST, ROW_LINK, S_INPUT_TEST);
#endif
}
#endif


/*
 * What is changed first (the language, the date and time, the switches),
 * then the GPU's clock with the memory calibration under it, the device in
 * a browser, the saves and the reports, and at the end what the device is:
 * the system's update, the device (round 4: no platform row, the user's
 * word).
 */
static void build_system(struct settings *s)
{
	const struct gui_ctx *c = view_ctx();

	if (i18n_count() > 1)
		row_new(s, R_LANG, ROW_CHOICE, S_LANGUAGE);
	row_new(s, R_CLOCK, c && c->system.can_set_clock ? ROW_CLOCK : ROW_INFO, S_DATE_TIME);
	show_clock(s);
	if (c && c->system.can_hibernate)
		row_new(s, R_HIBERNATE, ROW_CHOICE, S_HIBERNATE);
	if (c && c->system.can_sleep)
		row_new(s, R_LOCK, ROW_CHOICE, S_LOCK_SCREEN);
	if (c && c->system.gpu.n > 1)
		row_new(s, R_GPU, ROW_CHOICE, S_GPU_TOP);
	if (c && c->memcal.available)
		row_new(s, R_MEMCAL, ROW_LINK, S_MEMCAL);
#ifdef CONFIG_GAMES
	/* the site's mode is on its screen: there with the server too, a PIN
	 * file or not */
	if (c && (c->web.available || c->web.service))
		row_new(s, R_WEB, ROW_LINK, S_WEB);
	if (c && c->saves.available)
		row_new(s, R_AUTOBACKUP, ROW_CHOICE, S_AUTOBACKUP);
	if (view_platform() && game_setting("BARE_APP_REPORT", view_platform()->report))
		row_new(s, R_REPORT, ROW_ACTION, S_REPORT_SAVE);
#endif
#ifdef CONFIG_GAME_BENCH
	row_new(s, R_BENCH, ROW_LINK, S_BENCH);	/* the diagnostics, before what the device is */
#endif
	if (c && c->update.available)
		row_new(s, R_UPDATE, ROW_LINK, S_UPDATE);
	row_new(s, R_DEVICE, ROW_INFO, S_DEVICE);
}

#ifdef HAVE_GAMES_LIST
static void games_back(void *ud)
{
	focus_cat(ud);
}

static void build_games(struct settings *s)
{
	s->games = sgames_build(s->panel, s->group, games_back, s);
}
#endif

#ifdef CONFIG_POWER
static void build_battery(struct settings *s)
{
	const struct gui_ctx *c = view_ctx();

	if (c && c->system.charge.n > 1)
		row_new(s, R_CHARGE, ROW_CHOICE, S_CHARGE_LIMIT);
	row_new(s, R_BATTERY, ROW_INFO, S_BATT_LEVEL);
}
#endif

static const struct category categories[] = {
#if defined(CONFIG_WIFI) && defined(CONFIG_SCREEN_WIFI)
	{ LV_SYMBOL_WIFI, S_SET_INTERNET, build_internet },
#endif
#ifdef CONFIG_SCREEN_BLUETOOTH
	{ LV_SYMBOL_BLUETOOTH, S_BT, build_bluetooth },
#endif
	{ LV_SYMBOL_EYE_OPEN, S_SET_SCREEN, build_screen },
#ifdef CONFIG_AUDIO
	{ LV_SYMBOL_VOLUME_MAX, S_SET_SOUND, build_sound },
#endif
#ifdef HAVE_DEVICES
	{ UI_SYMBOL_GAMEPAD, S_SET_DEVICES, build_devices },
#endif
#ifdef HAVE_GAMES_LIST
	/* every game and its size (round 2's run 2) */
	{ LV_SYMBOL_PLAY, S_SET_GAMES, build_games },
#endif
#ifdef CONFIG_POWER
	{ LV_SYMBOL_CHARGE, S_BATTERY, build_battery },
#endif
	{ LV_SYMBOL_LIST, S_SET_SYSTEM, build_system },
};

#define N_CATS ((int)(sizeof(categories) / sizeof(categories[0])))
_Static_assert(N_CATS <= (int)(sizeof(((struct settings *)0)->cats) / sizeof(lv_obj_t *)),
	       "struct settings: more cats[]");

static void settings_update(void *self, const struct gui_ctx *c, uint32_t changed);

/* The category's rows as shown (hidden ones left out) for the tests: every
 * setting reachable (invariant 14) */
static void log_rows(struct settings *s)
{
	char line[512];
	size_t n = 0;
	uint32_t count = lv_obj_get_child_count(s->panel);

	line[0] = '\0';
	for (uint32_t i = 0; i < count && n < sizeof(line) - 1; i++) {
		lv_obj_t *o = lv_obj_get_child(s->panel, (int32_t)i);

		for (int r = 0; r < R_COUNT; r++)
			if (s->rows[r].obj == o && !lv_obj_is_hidden(o))
				n += (size_t)snprintf(line + n, sizeof(line) - n, "%s%s", n ? " | " : "",
						      lv_label_get_text(s->rows[r].name));
	}
	LOGD("settings", "rows of %s: %s", tr(categories[s->cat].name), line);
}
#ifdef CONFIG_STREAM
static void on_viewers(lv_timer_t *t);
#endif

static void show_cat(struct settings *s, int i)
{
	lv_obj_remove_state(s->cats[s->cat], LV_STATE_CHECKED);
	s->cat = kept_cat = i;
	lv_obj_add_state(s->cats[i], LV_STATE_CHECKED);
	s->editing = false;
	lv_obj_clean(s->panel);		/* its rows leave the group too */
#ifdef HAVE_GAMES_LIST
	/* after its rows (their events call it): the game counted stops, the
	 * panel's height back */
	sgames_free(s->games);
	s->games = NULL;
#endif
	memset(s->rows, 0, sizeof(s->rows));
	s->shown_brightness = s->shown_volume = -2;
	categories[i].build(s);
	lv_obj_scroll_to_y(s->panel, 0, LV_ANIM_OFF);
	settings_update(s, view_ctx(), CTX_ALL);
	log_rows(s);
}

static void cat_focused(struct settings *s, int i)
{
	if (i != s->cat)
		show_cat(s, i);
	if (row_next(s, NULL, 1))
		footer_set(s->footer, "B", tr(S_BACK), "A", tr(S_OK), NULL);
	else
		footer_set(s->footer, "B", tr(S_BACK), NULL);
}

static int cat_index(lv_event_t *e)
{
	return (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e));
}

static void on_cat_focused(lv_event_t *e)
{
	cat_focused(lv_event_get_user_data(e), cat_index(e));
}

static void enter_panel(struct settings *s)
{
	lv_obj_t *first = row_next(s, NULL, 1);

	if (first)
		lv_group_focus_obj(first);
}

static void on_cat_key(lv_event_t *e)
{
	struct settings *s = lv_event_get_user_data(e);
	int i = cat_index(e);

	switch (lv_event_get_key(e)) {
	case LV_KEY_UP:
		if (i > 0)
			lv_group_focus_obj(s->cats[i - 1]);
		break;
	case LV_KEY_DOWN:
		if (i + 1 < N_CATS)
			lv_group_focus_obj(s->cats[i + 1]);
		break;
	case LV_KEY_RIGHT:
		enter_panel(s);
		break;
	default:
		break;
	}
}

static void on_cat_click(lv_event_t *e)
{
	enter_panel(lv_event_get_user_data(e));
}

static lv_obj_t *cat_new(struct settings *s, lv_obj_t *parent, int i)
{
	lv_obj_t *o = lv_obj_create(parent), *label;

	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, LV_PCT(100), s->row_h);	/* level with the rows */
	lv_obj_set_user_data(o, (void *)(intptr_t)i);
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_left(o, ui_cell() / 2, 0);
	lv_obj_set_style_pad_column(o, ui_icon_gap(), 0);
	lv_obj_set_scrollable(o, false);
	lv_obj_set_style_text_font(o, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(o, lv_color_white(), 0);
	/* the one shown: a bar at its left and the accent colour */
	lv_obj_set_style_text_color(o, UI_COLOR_ACCENT, LV_STATE_CHECKED);
	lv_obj_set_style_border_side(o, LV_BORDER_SIDE_LEFT, LV_STATE_CHECKED);
	lv_obj_set_style_border_width(o, ui_px(4), LV_STATE_CHECKED);
	lv_obj_set_style_border_color(o, UI_COLOR_ACCENT, LV_STATE_CHECKED);
	console_focus_box(o);

	/* the icon in a slot of the grid: the names start at one x */
	ui_icon_slot_create(o, UI_FONT_MID, categories[i].symbol);
	label = lv_label_create(o);
	lv_obj_set_flex_grow(label, 1);
	lv_obj_set_height(label, lv_font_get_line_height(UI_FONT_MID));	/* one line, else "..." */
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
	lv_label_set_text(label, tr(categories[i].name));

	lv_group_add_obj(s->group, o);	/* the first one is focused here, without events */
	lv_obj_add_event_cb(o, on_cat_focused, LV_EVENT_FOCUSED, s);
	lv_obj_add_event_cb(o, on_cat_key, LV_EVENT_KEY, s);
	lv_obj_add_event_cb(o, on_cat_click, LV_EVENT_CLICKED, s);
	return o;
}

/* ---- the screen ---------------------------------------------------------- */

static lv_obj_t *column(lv_obj_t *scr, int32_t x, int32_t y, int32_t w, int32_t h)
{
	lv_obj_t *o = lv_obj_create(scr);

	lv_obj_remove_style_all(o);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_size(o, w, h);
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
	return o;
}

static lv_obj_t *line(lv_obj_t *scr, int32_t x, int32_t y, int32_t w, int32_t h)
{
	lv_obj_t *o = lv_obj_create(scr);

	lv_obj_remove_style_all(o);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_size(o, w, h);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(o, UI_COLOR_LINE, 0);
	return o;
}

/*
 * On the grid (widgets/console.c): the body between the header's and the
 * footer's lines, the categories SIDE_CELLS wide at the left margin, the
 * line between the columns in the middle of the next cell, the settings
 * from the cell after it to the right margin. A category and a setting
 * are ROW_CELLS high, so they are level.
 */
static void *settings_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct settings *s = calloc(1, sizeof(*s));
	int32_t u = ui_cell(), side_w = SIDE_CELLS * u;
	lv_obj_t *scr, *side;
	lv_area_t body;
	int i;

	(void)parent;
	if (!s)
		return NULL;
	s->group = lv_group_get_default();
	s->row_h = LV_MAX(ROW_CELLS * u, ui_row_h());	/* the rows on the grid of half rows (round 3's review) */
	s->output = -1;
	scr = console_screen(LV_SYMBOL_SETTINGS, tr(S_SETTINGS));
	s->footer = footer_create(scr);

	ui_body_area(&body);
	/* the longest category's name whole, in whole cells */
	for (i = 0; i < N_CATS; i++) {
		lv_point_t size;
		int32_t need;

		lv_text_get_size(&size, tr(categories[i].name), UI_FONT_MID, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		need = u / 2 + ui_icon_slot_w(UI_FONT_MID) + ui_icon_gap() + size.x + ui_px(4);
		if (need > side_w)
			side_w = (need + u - 1) / u * u;
	}
	/* both lists: whole rows, a bar at their right while some are out
	 * (the categories' in the cell of the line between them) */
	side = column(scr, body.x1, body.y1, side_w, lv_area_get_height(&body));
	ui_list(side);	/* more categories than it holds */
	ui_list_bar_at(side, u / 2 + 1);	/* its bar on the line between the columns (B12) */
	s->side = side;
	line(scr, body.x1 + side_w + u / 2, body.y1, 1, lv_area_get_height(&body));
	s->panel = column(scr, body.x1 + side_w + u, body.y1, lv_area_get_width(&body) - side_w - u,
			  lv_area_get_height(&body));
	ui_list(s->panel);

	for (i = 0; i < N_CATS; i++)
		s->cats[i] = cat_new(s, side, i);
	s->cat = kept_cat < N_CATS ? kept_cat : 0;
	show_cat(s, s->cat);
	lv_group_focus_obj(s->cats[s->cat]);
	cat_focused(s, s->cat);	/* no event if it was focused already */
	if (kept_row >= 0 && row_shown(&s->rows[kept_row]))
		lv_group_focus_obj(s->rows[kept_row].obj);
	kept_row = -1;
#ifdef HAVE_GAMES_LIST
	sgames_focus_kept(s->games);	/* back from a game's data: on it, or the next one */
#endif
	port_input_set_2d(s->group);
#ifdef CONFIG_STREAM
	s->viewers = lv_timer_create(on_viewers, 1000, s);
#endif
	s->clock = lv_timer_create(on_clock, 1000, s);
	*root = scr;
	return s;
}

/* ---- what the context says ----------------------------------------------- */

static void update_slider(struct row *r, bool has, int percent, int *shown)
{
	lv_obj_set_hidden(r->slider, !has);
	console_row_disabled(r->obj, !has);
	if (!has) {
		ui_set_text(r->value, tr(S_NOT_AVAILABLE));
		*shown = -2;
	} else if (percent != *shown) {
		*shown = percent;
		show_slider(r, percent);	/* no VALUE_CHANGED, so no loop back */
	}
}

static void update_audio(struct settings *s, const struct gui_ctx *c)
{
	char text[64];

	/* the one the volume keys and the quick menu set (ui_audio_volume()) */
	update_slider(&s->rows[R_VOLUME], ui_audio_volume(c) >= 0, ui_audio_volume(c), &s->shown_volume);
	LOGD("settings", "volume %d%% of sink %d", ui_audio_volume(c), (int)c->audio.sink);
	lv_obj_set_hidden(s->rows[R_OUTPUT].obj, !ui_audio_output_shown(c));
	s->output = c->audio.output;
	ui_audio_output_text(c, text, sizeof(text));
	ui_set_text(s->rows[R_OUTPUT].value, text);
}

static void update_wifi(struct settings *s, const struct gui_ctx *c)
{
	char buf[WIFI_SSID_MAX + 32];
	bool ip = c->wifi.available && c->wifi.enabled && c->wifi.link == WIFI_CONNECTED && c->wifi.ip[0];

	ui_wifi_state(c, buf, sizeof(buf));	/* the words of the Wi-Fi screen (B4) */
	set_link(&s->rows[R_WIFI], buf);
	console_row_disabled(s->rows[R_WIFI].obj, !c->wifi.available);	/* no adapter: its screen says so */
	lv_obj_set_hidden(s->rows[R_IP].obj, !ip);
	if (ip)
		ui_set_text(s->rows[R_IP].value, c->wifi.ip);
}

#ifdef CONFIG_SCREEN_BLUETOOTH
/* As Wi-Fi's row: off, on, the device connected (how many); no adapter:
 * the row grey (its screen says so) and no adapter's rows */
static void update_bluetooth(struct settings *s, const struct gui_ctx *c)
{
	bool there = c->bt.available && c->bt.adapter;
	char buf[96];

	ui_bt_state(c, buf, sizeof(buf));	/* the words and icons of the Bluetooth screen (B4) */
	set_link(&s->rows[R_BT], buf);
	console_row_disabled(s->rows[R_BT].obj, !there);
	lv_obj_set_hidden(s->rows[R_BT_ADAPTER].obj, !there || !c->bt.model[0]);
	ui_set_text(s->rows[R_BT_ADAPTER].value, c->bt.model);
	s->bt_idle = c->bt.idle_min;
	if (s->bt_idle > 0)	/* any minutes as they are (7 from the file: "7 min") */
		snprintf(buf, sizeof(buf), tr(S_BT_IDLE_FMT), s->bt_idle);
	else
		snprintf(buf, sizeof(buf), "%s", tr(S_NEVER));
	if (strcmp(lv_label_get_text(s->rows[R_BT_IDLE].value), buf))
		LOGD("settings", "auto disconnect: %s", buf);	/* tests: what the row shows */
	ui_set_text(s->rows[R_BT_IDLE].value, buf);
}
#endif

/* The choice A makes next: the one after the value now, round; the first
 * if the value now is none of them */
static int choice_next(const struct sys_choice *ch)
{
	int i;

	for (i = 0; i < ch->n; i++)
		if (ch->choices[i] == ch->now)
			return ch->choices[(i + 1) % ch->n];
	return ch->n ? ch->choices[0] : 0;
}

/* The GPU's top clock now */
static void update_gpu(struct settings *s, const struct gui_ctx *c)
{
	char text[32];

	s->gpu_next = choice_next(&c->system.gpu);
	if (c->system.gpu.now > 0)
		snprintf(text, sizeof(text), tr(S_MHZ_FMT), c->system.gpu.now);
	else
		snprintf(text, sizeof(text), "?");
	ui_set_text(s->rows[R_GPU].value, text);
}

/* The charge limit now: "Off" at 100% (as the battery's own) */
static void update_charge(struct settings *s, const struct gui_ctx *c)
{
	char text[32];
	int now = c->system.charge.now;

	s->charge_next = choice_next(&c->system.charge);
	if (now >= 100)
		snprintf(text, sizeof(text), "%s", tr(S_OFF));
	else if (now > 0)
		snprintf(text, sizeof(text), "%d%%", now);
	else
		snprintf(text, sizeof(text), "?");
	ui_set_text(s->rows[R_CHARGE].value, text);
}

static void update_system(struct settings *s, const struct gui_ctx *c)
{
	if (s->rows[R_LANG].obj)
		ui_set_text(s->rows[R_LANG].value, tr(S_LANG_NAME));
	if (s->rows[R_HIBERNATE].obj) {
		s->hibernate = c->settings.hibernate;
		ui_set_text(s->rows[R_HIBERNATE].value, tr(s->hibernate ? S_ON : S_OFF));
	}
	if (s->rows[R_LOCK].obj) {
		s->lock_screen = c->settings.lock_screen;
		ui_set_text(s->rows[R_LOCK].value, tr(s->lock_screen ? S_ON : S_OFF));
	}
	if (s->rows[R_AUTOBACKUP].obj) {
		s->autobackup = c->settings.autobackup;
		ui_set_text(s->rows[R_AUTOBACKUP].value, tr(s->autobackup ? S_ON : S_OFF));
	}
	if (s->rows[R_GPU].obj)
		update_gpu(s, c);
	lv_obj_set_hidden(s->rows[R_DEVICE].obj, !c->system.model[0]);
	ui_set_text(s->rows[R_DEVICE].value, c->system.model);
}

/* The level (none without a battery), the charge limit */
static void update_battery(struct settings *s, const struct gui_ctx *c)
{
	char text[64];
	bool battery = c->power.available && c->power.present && c->power.capacity >= 0;

	if (s->rows[R_CHARGE].obj)
		update_charge(s, c);
	lv_obj_set_hidden(s->rows[R_BATTERY].obj, !battery);
	if (!battery)
		return;
	if (c->power.charging)
		snprintf(text, sizeof(text), "%d%%, %s", c->power.capacity, tr(S_CHARGING));
	else
		snprintf(text, sizeof(text), "%d%%", c->power.capacity);
	ui_set_text(s->rows[R_BATTERY].value, text);
}

#ifdef CONFIG_STREAM
/* On or off; on, where to open it and who watches, a row under it */
static void update_stream(struct settings *s, const struct gui_ctx *c)
{
	char text[96];
	int n, port;
	bool running = view_stream_status(&n, &port);

	s->stream = c->settings.stream;
	ui_set_text(s->rows[R_STREAM].value, tr(s->stream ? S_ON : S_OFF));
	lv_obj_set_hidden(s->rows[R_STREAM_URL].obj, !s->stream);
	if (!s->stream)
		return;
	if (!running)
		snprintf(text, sizeof(text), "%s", tr(S_STREAM_FAILED));
	else
		snprintf(text, sizeof(text), "rtsp://%s:%d/live%s%s",
			 c->wifi.ip[0] ? c->wifi.ip : "<IP>", port, n ? "  " LV_SYMBOL_EYE_OPEN " " : "",
			 n ? (n == 1 ? "1" : n == 2 ? "2" : n == 3 ? "3" : "4") : "");
	ui_set_text(s->rows[R_STREAM_URL].value, text);
}

static void on_viewers(lv_timer_t *t)
{
	struct settings *s = lv_timer_get_user_data(t);

	if (s->rows[R_STREAM].obj)
		update_stream(s, view_ctx());
}
#endif

static void update_games(struct settings *s, const struct gui_ctx *c)
{
	if (s->rows[R_PAD_TRIGGERS].obj) {
		s->pad_swapped = c->settings.pad_triggers_swapped;
		ui_set_text(s->rows[R_PAD_TRIGGERS].value,
			    tr(s->pad_swapped ? S_PAD_TRIGGERS_SWAPPED : S_PAD_TRIGGERS_NORMAL));
	}
}

#ifdef CONFIG_INPUT_IMU
/* The motion sensor plugged in or not (CTX_INPUT), as it comes and goes */
static void update_motion(struct settings *s, const struct gui_ctx *c)
{
	bool plugged = c->input.devices & INPUT_DEV_MOTION;
	char text[48];

	/* unplugged: the row grey all over; A still opens its screen */
	snprintf(text, sizeof(text), "%s", tr(plugged ? S_PLUGGED : S_UNPLUGGED));
	set_link(&s->rows[R_MOTION], text);
	console_row_disabled(s->rows[R_MOTION].obj, !plugged);
}
#endif

static void settings_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct settings *s = self;
	lv_obj_t *f;

	if (!c)
		return;
	if ((changed & CTX_DISPLAY) && s->rows[R_BRIGHTNESS].obj)
		update_slider(&s->rows[R_BRIGHTNESS], c->display.has_backlight && c->display.brightness >= 0,
			      c->display.brightness, &s->shown_brightness);
	if ((changed & (CTX_AUDIO | CTX_BT)) && s->rows[R_VOLUME].obj)
		update_audio(s, c);
	if ((changed & CTX_WIFI) && s->rows[R_WIFI].obj)
		update_wifi(s, c);
#ifdef CONFIG_SCREEN_BLUETOOTH
	if ((changed & CTX_BT) && s->rows[R_BT].obj)
		update_bluetooth(s, c);
#endif
	if ((changed & (CTX_SYSTEM | CTX_SETTINGS)) && s->rows[R_DEVICE].obj)
		update_system(s, c);
	if ((changed & (CTX_SYSTEM | CTX_POWER)) && s->rows[R_BATTERY].obj)
		update_battery(s, c);
	if ((changed & CTX_SETTINGS) && s->rows[R_PAD_TRIGGERS].obj)
		update_games(s, c);
	if ((changed & CTX_SETTINGS) && s->rows[R_AUTO_SLEEP].obj)
		update_auto_sleep(s, c);
#ifdef CONFIG_INPUT_IMU
	if ((changed & CTX_INPUT) && s->rows[R_MOTION].obj)
		update_motion(s, c);
#endif
#ifdef CONFIG_STREAM
	if ((changed & (CTX_SETTINGS | CTX_WIFI)) && s->rows[R_STREAM].obj)
		update_stream(s, c);
#endif
#ifdef HAVE_GAMES_LIST
	sgames_update(s->games, c, changed);
#endif
	values_fit(s);	/* whole, or one line with dots */
	/* a row that went away: back to the categories */
	f = lv_group_get_focused(s->group);
	if (f && lv_obj_is_hidden(f))
		focus_cat(s);
	else if (f && lv_obj_get_parent(f) == s->panel && (changed & (CTX_DISPLAY | CTX_AUDIO)))
		for (int i = 0; i < R_COUNT; i++)
			if (s->rows[i].obj == f)
				row_hints(&s->rows[i]);	/* a slider may have come or gone */
}

static void settings_deinit(void *self)
{
	struct settings *s = self;

	if (s->viewers)
		lv_timer_delete(s->viewers);
	if (s->clock)
		lv_timer_delete(s->clock);
	if (port_input_2d() == s->group)
		port_input_set_2d(NULL);
	/* LVGL deletes the children after this: none of them may take the
	 * focus (and call us) as the one focused goes */
	lv_group_remove_all_objs(s->group);
#ifdef HAVE_GAMES_LIST
	sgames_free(s->games);	/* after the group: its rows' events call it */
#endif
	free(s);
}

const struct widget_ops settings_screen = {
	.name = "settings",
	.deps = CTX_DISPLAY | CTX_AUDIO | CTX_WIFI | CTX_SYSTEM | CTX_POWER | CTX_SETTINGS | CTX_INPUT |
		CTX_BT | CTX_FILES | CTX_USB_DISK,
	.init = settings_init,
	.update = settings_update,
	.deinit = settings_deinit,
};
