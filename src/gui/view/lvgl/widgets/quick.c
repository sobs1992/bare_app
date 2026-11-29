/*
 * The quick menu: a tap of the quit combo (F6) shows it over everything,
 * also over a game (view_input.c gives it the buttons while it is shown,
 * the game gets none). A panel at the right with a dimmed rest:
 *
 *   brightness  a slider (CTX_DISPLAY)
 *   volume      a slider (CTX_AUDIO)
 *   output      auto, speaker, headphones: A or Left, Right (CTX_AUDIO)
 *   Wi-Fi       on or off, the network: A (CTX_WIFI)
 *   Bluetooth   off, on, what is connected; A opens its screen (a game in
 *               front is minimised first); only with an adapter (CTX_BT)
 *   monitor     the system monitor: off, everything, over a game only its
 *               frames (CTX_SYSMON; as F5 held)
 *   battery     its level; A opens its screen (a game in front is
 *               minimised first)
 *   close game  over a game in front only: A minimises it and home asks
 *               whether to close it (invariant 13: the same question as X
 *               on its tile; Cancel goes back to the game)
 *   power       A: the power menu (sleep, restart, turn off)
 *
 * A row the device cannot do now is hidden: no backlight, no mixer, an
 * output that cannot be chosen, Wi-Fi without its adapter (the GO Ultra's
 * is on USB) or daemon, no battery. The icons stand on one grid
 * (ui_icon_slot_create): the names start at one x. More settings are more rows
 * (enum row_id, rows[]). Up and Down go along the rows (its own focus
 * group, round; a list: whole rows, a bar while some are out of it, no
 * title over them), Left and Right change, A changes a choice; B or F6
 * again close it. It goes by itself when the screen changes (screens.c): what
 * had the keys before gets them back; the same screen built again (home
 * when the games change) keeps it (quick_keep()). A value never goes under
 * its name: cut with dots (B12).
 */
#include <stdio.h>
#include <stdlib.h>

#include "../widget.h"
#include "core/log.h"
#include "gui/action.h"

#define PANEL_CELLS 16	/* the panel's width, and the icons' column */
#define STEP 5		/* percent per slider step */
#define BRIGHT_MIN 5	/* the backlight never quite off */

enum row_id { Q_BRIGHTNESS, Q_VOLUME, Q_OUTPUT, Q_WIFI, Q_BT, Q_SYSMON, Q_BATTERY, Q_CLOSE, Q_POWER, Q_COUNT };

struct qrow {
	lv_obj_t *obj, *name, *value, *slider, *arrow;
};

struct quick {
	lv_obj_t *root, *footer;
	lv_group_t *group, *prev_group;
	struct qrow rows[Q_COUNT];
	int shown_brightness, shown_volume;	/* -2: nothing yet */
	enum audio_output output;
	bool wifi_on;
	enum sysmon_mode sysmon;	/* shown now */
};

static lv_obj_t *quick_root;	/* shown */
static struct quick *quick_now;	/* its state */

static const struct {
	const char *symbol;
	enum str_id name;
	bool slider;
	bool link;	/* A opens something: "›" after the value */
} rows[Q_COUNT] = {
	[Q_BRIGHTNESS] = { LV_SYMBOL_EYE_OPEN, S_BRIGHTNESS, true, false },
	[Q_VOLUME]     = { LV_SYMBOL_VOLUME_MAX, S_VOLUME, true, false },
	[Q_OUTPUT]     = { LV_SYMBOL_AUDIO, S_OUTPUT, false, false },
	[Q_WIFI]       = { LV_SYMBOL_WIFI, S_WIFI, false, false },
	[Q_BT]         = { LV_SYMBOL_BLUETOOTH, S_BT, false, true },
	[Q_SYSMON]     = { LV_SYMBOL_BARS, S_SYSMON, false, false },
	[Q_BATTERY]    = { LV_SYMBOL_CHARGE, S_BATT, false, true },
	[Q_CLOSE]      = { LV_SYMBOL_CLOSE, S_CLOSE_GAME, false, false },
	[Q_POWER]      = { LV_SYMBOL_POWER, S_POWER, false, true },
};

static int row_of(struct quick *q, lv_obj_t *obj)
{
	for (int i = 0; i < Q_COUNT; i++)
		if (q->rows[i].obj == obj)
			return i;
	return -1;
}

static void show_percent(struct qrow *r, int percent)
{
	char text[16];

	lv_slider_set_value(r->slider, (percent + STEP / 2) / STEP, LV_ANIM_OFF);
	snprintf(text, sizeof(text), "%d%%", percent);
	ui_set_text(r->value, text);
}

static void hints(struct quick *q, int id)
{
	if (id >= 0 && rows[id].slider)
		footer_set(q->footer, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_CHANGE), "B", tr(S_CLOSE),
			   NULL);
	else if (id == Q_BATTERY || id == Q_POWER || id == Q_BT)
		footer_set(q->footer, "B", tr(S_CLOSE), "A", tr(S_HOME_OPEN), NULL);
	else if (id == Q_CLOSE)
		footer_set(q->footer, "B", tr(S_CLOSE), "A", tr(S_OK), NULL);
	else
		footer_set(q->footer, "B", tr(S_CLOSE), "A", tr(S_CHANGE), NULL);
}

/* A (dir 0), Left (-1), Right (+1) on a row */
static void change(struct quick *q, int id, int dir)
{
	struct qrow *r = &q->rows[id];
	int v;

	switch (id) {
	case Q_BRIGHTNESS:
	case Q_VOLUME:
		if (!dir || lv_obj_is_hidden(r->slider))
			return;
		v = (int)lv_slider_get_value(r->slider) + dir;
		if (v < lv_slider_get_min_value(r->slider) || v > lv_slider_get_max_value(r->slider))
			return;
		show_percent(r, v * STEP);	/* at once; the context follows */
		if (id == Q_BRIGHTNESS) {
			q->shown_brightness = v * STEP;
			gui_action_post(ACT_SET_BRIGHTNESS, v * STEP);
		} else {
			q->shown_volume = v * STEP;
			gui_action_post(ACT_SET_VOLUME, v * STEP);
		}
		break;
	case Q_OUTPUT:
		gui_action_post(ACT_SET_AUDIO_OUT,
				(q->output + (dir < 0 ? AUDIO_OUT_COUNT - 1 : 1)) % AUDIO_OUT_COUNT);
		break;
	case Q_WIFI:
		if (view_ctx() && view_ctx()->wifi.available)
			gui_action_post(ACT_WIFI_ENABLE, !q->wifi_on);
		break;
	case Q_SYSMON: {
		/* the F5 order: off, everything, the frames (over a game) */
		bool game = view_video_shown() != VIDEO_NONE;
		enum sysmon_mode next;

		if (dir < 0)
			next = q->sysmon == SYSMON_HIDDEN ? (game ? SYSMON_FRAMES : SYSMON_FULL)
			     : q->sysmon == SYSMON_FRAMES ? SYSMON_FULL : SYSMON_HIDDEN;
		else
			next = q->sysmon == SYSMON_HIDDEN ? SYSMON_FULL
			     : q->sysmon == SYSMON_FULL && game ? SYSMON_FRAMES : SYSMON_HIDDEN;
		gui_action_post(ACT_SYSMON, next);
		break;
	}
	case Q_BATTERY:
	case Q_BT: {
		enum screen_id to = id == Q_BT ? SCREEN_BLUETOOTH : SCREEN_BATTERY;

		if (dir)
			return;
		quick_show(false);
		if (view_video_shown() == VIDEO_GAME) {
			/* as the minimise button does, then the screen over home */
			view_video_minimize();
			gui_action_post(ACT_BACK, 0);
		}
		if (view_ctx() && ctx_screen(view_ctx()) != to)
			gui_action_post(ACT_OPEN_SCREEN, to);
		break;
	}
	case Q_CLOSE:
		if (dir || !view_game_in_front())
			return;
		/* asked over the screen under the game (home for a game of its
		 * tiles, the settings for the stress test): one question for
		 * every way, about this run of it */
		quick_show(false);
		ui_close_game_later();
		view_video_minimize();
		gui_action_post(ACT_BACK, 0);
		break;
	case Q_POWER:
		if (!dir)
			view_power_menu();	/* it takes this menu's place */
		break;
	default:
		break;
	}
}

static void on_key(lv_event_t *e)
{
	struct quick *q = lv_event_get_user_data(e);
	uint32_t key = lv_event_get_key(e);
	int id = row_of(q, lv_event_get_target_obj(e));

	if (id >= 0 && (key == LV_KEY_LEFT || key == LV_KEY_RIGHT))
		change(q, id, key == LV_KEY_RIGHT ? 1 : -1);
}

static void on_click(lv_event_t *e)
{
	struct quick *q = lv_event_get_user_data(e);
	int id = row_of(q, lv_event_get_target_obj(e));

	if (id >= 0)
		change(q, id, 0);
}

static void on_focused(lv_event_t *e)
{
	struct quick *q = lv_event_get_user_data(e);
	lv_obj_t *obj = lv_event_get_target_obj(e);
	int id = row_of(q, obj);

	if (id >= 0)
		hints(q, id);	/* the list brings the row in whole */
}

static lv_obj_t *label_new(lv_obj_t *parent, lv_color_t color)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(l, color, 0);
	lv_label_set_text(l, "");
	return l;
}

/* The symbol and the name on the left, the value on the right, a slider
 * between them: every row one line, one height */
static void row_new(struct quick *q, lv_obj_t *parent, int id)
{
	struct qrow *r = &q->rows[id];
	lv_obj_t *o = lv_obj_create(parent);

	r->obj = o;
	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_style_min_height(o, 2 * ui_cell(), 0);
	lv_obj_set_style_pad_hor(o, ui_cell() / 2, 0);
	lv_obj_set_style_pad_ver(o, ui_px(8), 0);
	lv_obj_set_style_pad_row(o, ui_px(10), 0);
	lv_obj_set_style_pad_column(o, ui_icon_gap(), 0);
	lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_set_style_border_width(o, 1, 0);
	lv_obj_set_style_border_color(o, UI_COLOR_LINE, 0);
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(o, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scrollable(o, false);
	console_focus_box(o);

	/* the icon in its slot and the name: one item, a long value goes under it */
	r->name = ui_icon_line_create(o, UI_FONT_MID, rows[id].symbol, tr(rows[id].name), NULL);
	r->value = label_new(o, UI_COLOR_ACCENT);	/* every row's value can be changed */
	ui_value_one_line(r->value);	/* never under the name: cut with dots */
	if (rows[id].link) {
		r->arrow = label_new(o, UI_COLOR_ACCENT);	/* stays when the value is cut */
		lv_label_set_text(r->arrow, LV_SYMBOL_RIGHT);
	}

	if (rows[id].slider) {
		/* on the name's line: every row one height (round 3) */
		r->slider = ui_row_slider(o, r->value);
		lv_slider_set_range(r->slider, id == Q_BRIGHTNESS ? BRIGHT_MIN / STEP : 0, 100 / STEP);
	}
	lv_group_add_obj(q->group, o);
	lv_obj_add_event_cb(o, on_key, LV_EVENT_KEY, q);
	lv_obj_add_event_cb(o, on_click, LV_EVENT_CLICKED, q);
	lv_obj_add_event_cb(o, on_focused, LV_EVENT_FOCUSED, q);
}

/*
 * Every row one height (round 3, the user's recording: the taller slider
 * rows made a step jump the window or leave a gap): the window as many
 * whole rows high as fit, the sliders starting at one x (the longer of the
 * two names: they do not stand at two places).
 */
static void fit_rows(struct quick *q, lv_obj_t *list)
{
	int32_t avail = lv_obj_get_style_height(list, 0), row, name = 0;

	lv_obj_update_layout(list);
	for (int i = 0; i < Q_COUNT; i++)
		if (rows[i].slider)
			name = LV_MAX(name, lv_obj_get_width(q->rows[i].name));
	for (int i = 0; i < Q_COUNT; i++)
		if (rows[i].slider)
			lv_obj_set_style_min_width(q->rows[i].name, name, 0);
	row = lv_obj_get_height(q->rows[Q_POWER].obj);	/* always there, a row as any */
	if (row > 0 && avail >= row)
		lv_obj_set_height(list, avail / row * row);
	for (int i = 0; i < Q_COUNT; i++)	/* the tests: one height */
		if (lv_obj_get_height(q->rows[i].obj) != row)
			LOGW("quick", "the row %d is %d px, the others %d", i, (int)lv_obj_get_height(q->rows[i].obj),
			     (int)row);
	LOGD("quick", "rows of %d px, the window %d px", (int)row, (int)lv_obj_get_style_height(list, 0));
}

/*
 * On lv_layer_top: the screen dimmed, the panel PANEL_CELLS and the icons'
 * column wide at the right edge, the screen's height: the rows from the
 * top (no title: the panel says what it is), the hints at the bottom in
 * the footer's rows.
 */
static void *quick_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct quick *q = calloc(1, sizeof(*q));
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int32_t pw = LV_MIN(PANEL_CELLS * ui_cell() + ui_icon_slot_w(UI_FONT_MID) + ui_icon_gap(),
			    w - 2 * ui_margin());
	lv_obj_t *back, *panel, *list;

	if (!q)
		return NULL;
	quick_now = q;
	q->shown_brightness = q->shown_volume = -2;
	q->output = -1;
	q->prev_group = port_input_group();
	q->group = lv_group_create();
	lv_group_set_wrap(q->group, true);

	back = lv_obj_create(parent);
	lv_obj_remove_style_all(back);
	lv_obj_set_size(back, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(back, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(back, LV_OPA_50, 0);
	lv_obj_set_scrollable(back, false);

	panel = lv_obj_create(back);
	lv_obj_remove_style_all(panel);
	lv_obj_set_size(panel, pw, LV_PCT(100));
	lv_obj_align(panel, LV_ALIGN_RIGHT_MID, 0, 0);
	lv_obj_set_style_bg_color(panel, UI_COLOR_BG, 0);
	lv_obj_set_style_bg_grad_color(panel, UI_COLOR_BG2, 0);
	lv_obj_set_style_bg_grad_dir(panel, LV_GRAD_DIR_VER, 0);
	lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
	lv_obj_set_style_border_side(panel, LV_BORDER_SIDE_LEFT, 0);
	lv_obj_set_style_border_width(panel, 1, 0);
	lv_obj_set_style_border_color(panel, UI_COLOR_LINE, 0);
	lv_obj_set_style_text_color(panel, lv_color_white(), 0);
	lv_obj_set_scrollable(panel, false);

	/* half a cell under the top, as the screens' bodies under their
	 * header; the bar in the panel's right margin */
	list = lv_obj_create(panel);
	lv_obj_remove_style_all(list);
	lv_obj_set_pos(list, ui_px(8), ui_cell() / 2);
	lv_obj_set_size(list, pw - 2 * ui_px(8) - ui_px(4),
			lv_display_get_vertical_resolution(lv_display_get_default()) - ui_cell() / 2 -
			footer_height());
	lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
	ui_list(list);
	for (int i = 0; i < Q_COUNT; i++)
		row_new(q, list, i);
	fit_rows(q, list);
	/* over a game in front only (it is closed from home otherwise) */
	lv_obj_set_hidden(q->rows[Q_CLOSE].obj, !view_game_in_front());

	q->footer = lv_obj_create(panel);
	lv_obj_remove_style_all(q->footer);
	lv_obj_set_size(q->footer, LV_SIZE_CONTENT, footer_height());
	lv_obj_set_flex_flow(q->footer, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(q->footer, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(q->footer, ui_px(8), 0);
	lv_obj_align(q->footer, LV_ALIGN_BOTTOM_RIGHT, -ui_edge(), 0);

	port_input_set_group(q->group);
	*root = back;
	return q;
}

/* The settings' code (B1): the output heard now's volume, the output */
static void update_audio(struct quick *q, const struct gui_ctx *c)
{
	struct qrow *vol = &q->rows[Q_VOLUME], *out = &q->rows[Q_OUTPUT];
	int v = ui_audio_volume(c);
	char text[64];

	lv_obj_set_hidden(vol->obj, v < 0);
	if (v >= 0 && v != q->shown_volume) {
		q->shown_volume = v;
		show_percent(vol, v);
	}
	lv_obj_set_hidden(out->obj, !ui_audio_output_shown(c));
	q->output = c->audio.output;
	ui_audio_output_text(c, text, sizeof(text));
	ui_set_text(out->value, text);
}

/* On or off; on: the network it is in, or that it is not in one. Not
 * there (the GO Ultra's USB adapter taken out, no daemon): no row. Off
 * keeps the daemon: the row stays to turn it on again */
static void update_wifi(struct quick *q, const struct gui_ctx *c)
{
	struct qrow *r = &q->rows[Q_WIFI];
	bool there = c->wifi.available;
	char buf[WIFI_SSID_MAX + 32];

#ifndef CONFIG_WIFI
	there = false;
#endif
	lv_obj_set_hidden(r->obj, !there);
	q->wifi_on = c->wifi.enabled && c->wifi.link != WIFI_OFF;
	if (!there)
		return;
	ui_wifi_state(c, buf, sizeof(buf));	/* the words of the Wi-Fi screen (B4) */
	ui_set_text(r->value, buf);
}

/* Off, on, the device connected (how many, more than one); with an adapter
 * only (the GO Ultra's is on USB): A opens the Bluetooth screen */
static void update_bt(struct quick *q, const struct gui_ctx *c)
{
	struct qrow *r = &q->rows[Q_BT];
	bool there = c->bt.available && c->bt.adapter;
	char text[96];

#ifndef CONFIG_SCREEN_BLUETOOTH
	there = false;
#endif
	lv_obj_set_hidden(r->obj, !there);
	if (!there)
		return;
	ui_bt_state(c, text, sizeof(text));	/* the words and icons of the Bluetooth screen (B4) */
	ui_set_text(r->value, text);
}

/* Off, everything, the frames: as F5 held leaves it */
static void update_sysmon(struct quick *q, const struct gui_ctx *c)
{
	struct qrow *r = &q->rows[Q_SYSMON];

	lv_obj_set_hidden(r->obj, !c->sysmon.available);
	q->sysmon = !c->sysmon.shown ? SYSMON_HIDDEN : c->sysmon.frames_only ? SYSMON_FRAMES : SYSMON_FULL;
	ui_set_text(r->value, tr(q->sysmon == SYSMON_HIDDEN ? S_OFF
				 : q->sysmon == SYSMON_FRAMES ? S_SYSMON_FRAMES : S_SYSMON_FULL));
}

/* The level, a bolt on the charger; A opens the battery's screen: there
 * with a battery the screen reads (a PC without one: no row) */
static void update_battery(struct quick *q, const struct gui_ctx *c)
{
	struct qrow *r = &q->rows[Q_BATTERY];
	char text[32];

#ifndef CONFIG_SCREEN_BATTERY
	lv_obj_set_hidden(r->obj, true);
	return;
#endif
	lv_obj_set_hidden(r->obj, !c->power.available || !c->battery.available);
	if (c->power.capacity >= 0)
		snprintf(text, sizeof(text), "%s%d%%", c->power.charging ? LV_SYMBOL_CHARGE " " : "",
			 c->power.capacity);
	else
		text[0] = '\0';
	ui_set_text(r->value, text);
}

static void quick_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct quick *q = self;
	struct qrow *bright = &q->rows[Q_BRIGHTNESS];
	lv_obj_t *f;

	if (!c)
		return;
	if (changed & CTX_DISPLAY) {
		bool has = c->display.has_backlight && c->display.brightness >= 0;

		lv_obj_set_hidden(bright->obj, !has);
		if (has && c->display.brightness != q->shown_brightness) {
			q->shown_brightness = c->display.brightness;
			show_percent(bright, c->display.brightness);
		}
	}
	if (changed & (CTX_AUDIO | CTX_BT))
		update_audio(q, c);
	if (changed & CTX_WIFI)
		update_wifi(q, c);
	if (changed & CTX_BT)
		update_bt(q, c);
	if (changed & CTX_SYSMON)
		update_sysmon(q, c);
	if (changed & (CTX_POWER | CTX_BATTERY))
		update_battery(q, c);
	/* the focused row went away (or none yet): the first one there is */
	f = lv_group_get_focused(q->group);
	if (!f || lv_obj_is_hidden(f)) {
		lv_group_focus_next(q->group);
		f = lv_group_get_focused(q->group);
		if (f && lv_obj_is_hidden(f))
			f = NULL;
	}
	if (f)
		lv_obj_add_state(f, LV_STATE_FOCUS_KEY);
	hints(q, f ? row_of(q, f) : -1);
}

static void quick_deinit(void *self)
{
	struct quick *q = self;

	/* LVGL deletes the rows after this: none may take the focus then */
	lv_group_remove_all_objs(q->group);
	lv_group_delete(q->group);
	port_input_set_group(q->prev_group);
	quick_root = NULL;	/* one at a time */
	quick_now = NULL;
	free(q);
}

static const struct widget_ops quick_widget = {
	.name = "quick",
	.deps = CTX_DISPLAY | CTX_AUDIO | CTX_WIFI | CTX_BT | CTX_SYSMON | CTX_POWER | CTX_BATTERY,
	.init = quick_init,
	.update = quick_update,
	.deinit = quick_deinit,
};

void quick_show(bool show)
{
	if (show && !quick_root)
		quick_root = widget_create(&quick_widget, lv_layer_top());
	else if (!show && quick_root)
		lv_obj_delete(quick_root);	/* quick_deinit() clears it */
}

bool quick_shown(void)
{
	return quick_root != NULL;
}

void quick_keep(lv_group_t *under)
{
	if (!quick_now)
		return;
	quick_now->prev_group = under;
	port_input_set_group(quick_now->group);
}
