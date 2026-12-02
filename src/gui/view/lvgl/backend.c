/* LVGL view backend: glue between the view core and LVGL. */
#include <string.h>

#include "lvgl_view.h"
#include "widget.h"

#include "core/log.h"
#include "core/util.h"

#define TAG "lvgl"
#define FOCUS_WIDTH 3
#define FOCUS_PAD 3

static lv_display_t *disp;
static lv_style_t focus_style;

static uint32_t tick(void)
{
	return (uint32_t)now_ms();
}

static void log_cb(lv_log_level_t level, const char *buf)
{
	LOGI(TAG, "%s%s", level >= LV_LOG_LEVEL_WARN ? "! " : "", buf);
}

const char *ui_volume_symbol(int percent)
{
	return percent == 0 ? LV_SYMBOL_MUTE : percent < 50 ? LV_SYMBOL_VOLUME_MID : LV_SYMBOL_VOLUME_MAX;
}

/* The code point of a symbol (one UTF-8 character, U+F000..: three bytes) */
static uint32_t symbol_code(const char *s)
{
	const unsigned char *u = (const unsigned char *)s;

	if ((u[0] & 0xf0) == 0xe0)
		return (uint32_t)(u[0] & 0x0f) << 12 | (uint32_t)(u[1] & 0x3f) << 6 | (u[2] & 0x3f);
	return u[0];
}

int32_t ui_icon_w(const lv_font_t *font, const char *symbol)
{
	return (int32_t)lv_font_get_glyph_width(font, symbol_code(symbol), 0);
}

lv_obj_t *ui_icon_create(lv_obj_t *parent, const lv_font_t *font, const char *symbol)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, font, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
	lv_obj_set_size(l, ui_icon_w(font, symbol), lv_font_get_line_height(font));
	lv_label_set_text(l, symbol);
	return l;
}

/* Font Awesome's widest symbols (the batteries, Wi-Fi, USB) are 1.25 em */
int32_t ui_icon_slot_w(const lv_font_t *font)
{
	return ui_icon_w(font, LV_SYMBOL_BATTERY_FULL);
}

int32_t ui_icon_gap(void)
{
	return ui_px(8);
}

lv_obj_t *ui_icon_slot_create(lv_obj_t *parent, const lv_font_t *font, const char *symbol)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
	lv_obj_set_size(l, ui_icon_slot_w(font), lv_font_get_line_height(font));
	lv_label_set_text(l, symbol ? symbol : "");
	return l;
}

lv_obj_t *ui_icon_line_create(lv_obj_t *parent, const lv_font_t *font, const char *symbol,
			      const char *str, lv_obj_t **text)
{
	lv_obj_t *row = lv_obj_create(parent), *l;

	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(row, ui_icon_gap(), 0);
	lv_obj_set_scrollable(row, false);
	lv_obj_set_clickable(row, false);
	ui_icon_slot_create(row, font, symbol);
	l = lv_label_create(row);
	lv_obj_set_style_text_font(l, font, 0);
	lv_label_set_text(l, str ? str : "");
	if (text)
		*text = l;
	return row;
}

/*
 * The volume icon, drawn as the desktop's (GNOME's Yaru): a loudspeaker and
 * two arcs on a grid of 16 units, the icon 14 units high, as high as the
 * Wi-Fi symbol and centred on it. The arcs are lit by the level (high: both,
 * medium: the inner one, low: none) and dim otherwise; muted, all of it is
 * dim and crossed by a thin slash with a gap of the background around it.
 */
#define VOL_UNITS_W 15	/* the icon's width in units */

struct vol_geom {
	float u;		/* a unit, pixels */
	float x0, y0;		/* the grid's (0, 0) */
};

static struct vol_geom vol_geom(const lv_obj_t *box, const lv_font_t *font)
{
	lv_font_glyph_dsc_t g;
	struct vol_geom v;
	lv_area_t a;
	int32_t lh = lv_font_get_line_height(font);
	float cy;

	lv_obj_get_coords(box, &a);
	if (!lv_font_get_glyph_dsc(font, &g, 0xF1EB /* LV_SYMBOL_WIFI */, 0) || g.box_h <= 0) {
		g.box_h = (uint16_t)(lh * 6 / 10);
		g.ofs_y = 0;
	}
	v.u = g.box_h / 14.0f;
	/* the Wi-Fi symbol's middle: its top is lh - base_line - ofs_y - box_h below the line's */
	cy = (float)(lh - font->base_line - g.ofs_y) - g.box_h / 2.0f;
	v.x0 = (float)a.x1;
	v.y0 = (float)a.y1 + cy - 8 * v.u;
	return v;
}

static lv_point_precise_t vol_pt(const struct vol_geom *v, float x, float y)
{
	lv_point_precise_t p = { (lv_value_precise_t)(v->x0 + x * v->u), (lv_value_precise_t)(v->y0 + y * v->u) };

	return p;
}

static void vol_triangle(lv_layer_t *layer, const struct vol_geom *v, const float (*pt)[2], lv_color_t c)
{
	lv_draw_triangle_dsc_t d;

	lv_draw_triangle_dsc_init(&d);
	for (int i = 0; i < 3; i++)
		d.p[i] = vol_pt(v, pt[i][0], pt[i][1]);
	d.color = c;
	d.opa = LV_OPA_COVER;
	lv_draw_triangle(layer, &d);
}

static void vol_arc(lv_layer_t *layer, const struct vol_geom *v, float r, lv_color_t c)
{
	lv_draw_arc_dsc_t d;
	float w = LV_MAX(v->u * 1.05f, 1.2f);

	lv_draw_arc_dsc_init(&d);
	d.center.x = (int32_t)(v->x0 + 8 * v->u + 0.5f);
	d.center.y = (int32_t)(v->y0 + 8 * v->u + 0.5f);
	d.radius = (uint16_t)(r * v->u + w / 2 + 0.5f);
	d.width = (int32_t)(w + 0.5f);
	d.start_angle = 315;
	d.end_angle = 45;
	d.rounded = 1;
	d.color = c;
	lv_draw_arc(layer, &d);
}

static void vol_line(lv_layer_t *layer, const struct vol_geom *v, float w, lv_color_t c)
{
	lv_draw_line_dsc_t d;

	lv_draw_line_dsc_init(&d);
	d.p1 = vol_pt(v, 1.2f, 14.6f);
	d.p2 = vol_pt(v, 14.6f, 1.2f);
	d.width = (int32_t)(LV_MAX(w * v->u, 1.0f) + 0.5f);
	d.round_start = d.round_end = 1;
	d.color = c;
	lv_draw_line(layer, &d);
}

/* What is under the icon: the first parent with a background of its own */
static lv_color_t vol_background(const lv_obj_t *obj)
{
	for (; obj; obj = lv_obj_get_parent(obj))
		if (lv_obj_get_style_bg_opa(obj, 0) >= LV_OPA_50)
			return lv_obj_get_style_bg_color(obj, 0);
	return UI_COLOR_BG;
}

static void on_volume_draw(lv_event_t *e)
{
	/* the cone's top and bottom: into the box by a unit, so that no
	 * smoothed edge of theirs is inside the speaker (a seam) */
	static const float cone[2][3][2] = {
		{ { 4.5f, 5 }, { 8, 1 }, { 8, 6 } }, { { 4.5f, 11 }, { 8, 10 }, { 8, 15 } },
	};
	lv_obj_t *box = lv_event_get_current_target_obj(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	const lv_font_t *font = lv_obj_get_style_text_font(box, 0);
	int percent = (int)(intptr_t)lv_obj_get_user_data(box);
	struct vol_geom v = vol_geom(box, font);
	lv_color_t on = lv_color_white(), dim = UI_COLOR_DIM;
	lv_color_t speaker = percent == 0 ? dim : on;

	{
		/* the speaker's box and the middle of its cone, one rectangle */
		lv_draw_rect_dsc_t d;
		lv_point_precise_t p1 = vol_pt(&v, 1.2f, 5), p2 = vol_pt(&v, 8, 11);
		lv_area_t r = { (int32_t)(p1.x + 0.5f), (int32_t)(p1.y + 0.5f), (int32_t)(p2.x + 0.5f) - 1,
				(int32_t)(p2.y + 0.5f) - 1 };

		lv_draw_rect_dsc_init(&d);
		d.bg_color = speaker;
		d.radius = (int32_t)(0.8f * v.u);
		lv_draw_rect(layer, &d, &r);
	}
	for (int i = 0; i < 2; i++)
		vol_triangle(layer, &v, cone[i], speaker);
	vol_arc(layer, &v, 3.0f, percent >= 34 ? on : dim);
	vol_arc(layer, &v, 6.0f, percent >= 67 ? on : dim);
	if (percent == 0) {
		/* the gap, then the slash */
		vol_line(layer, &v, 2.6f, vol_background(box));
		vol_line(layer, &v, 1.0f, dim);
	}
}

lv_obj_t *ui_volume_icon_create(lv_obj_t *parent, const lv_font_t *font)
{
	lv_obj_t *box = lv_obj_create(parent);
	lv_font_glyph_dsc_t g;
	int32_t h = lv_font_get_line_height(font) * 6 / 10;

	if (lv_font_get_glyph_dsc(font, &g, 0xF1EB, 0) && g.box_h > 0)
		h = g.box_h;
	lv_obj_remove_style_all(box);
	lv_obj_set_style_text_font(box, font, 0);
	lv_obj_set_size(box, (int32_t)(h * VOL_UNITS_W / 14.0f + 0.5f), lv_font_get_line_height(font));
	lv_obj_set_scrollable(box, false);
	lv_obj_add_event_cb(box, on_volume_draw, LV_EVENT_DRAW_MAIN, NULL);
	return box;
}

void ui_volume_icon_set(lv_obj_t *icon, int percent)
{
	if ((int)(intptr_t)lv_obj_get_user_data(icon) == percent && lv_obj_get_user_data(icon))
		return;
	lv_obj_set_user_data(icon, (void *)(intptr_t)percent);
	lv_obj_invalidate(icon);
}

/*
 * A Wi-Fi network's signal (B4): the Wi-Fi symbol's shape in four steps, a
 * dot and three arcs over it, drawn as wide as the icon slot and as high
 * as the Wi-Fi glyph; the steps lit by the signal, the rest dim (as the
 * volume icon's arcs). The icon's user data: steps lit + 1.
 */
int ui_wifi_bars(int signal)
{
	return signal >= 70 ? 4 : signal >= 45 ? 3 : signal >= 20 ? 2 : 1;
}

static void on_wifi_draw(lv_event_t *e)
{
	lv_obj_t *box = lv_event_get_current_target_obj(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	const lv_font_t *font = lv_obj_get_style_text_font(box, 0);
	int lit = (int)(intptr_t)lv_obj_get_user_data(box) - 1;
	struct vol_geom v = vol_geom(box, font);
	lv_color_t on = lv_obj_get_style_text_color(box, 0), dim = lv_color_hex(0x4a505c);
	lv_area_t a;
	float cx, cy, w = LV_MAX(v.u * 1.6f, 1.5f);
	static const float radius[3] = { 4.6f, 8.4f, 12.2f };

	lv_obj_get_coords(box, &a);
	cx = (a.x1 + a.x2 + 1) / 2.0f;
	cy = v.y0 + 14.0f * v.u;	/* the dot's middle: near the glyph's bottom */
	{
		lv_draw_rect_dsc_t d;
		float r = 1.5f * v.u;
		lv_area_t dot = { (int32_t)(cx - r + 0.5f), (int32_t)(cy - r + 0.5f), (int32_t)(cx + r + 0.5f) - 1,
				  (int32_t)(cy + r + 0.5f) - 1 };

		lv_draw_rect_dsc_init(&d);
		d.bg_color = lit >= 1 ? on : dim;
		d.radius = LV_RADIUS_CIRCLE;
		lv_draw_rect(layer, &d, &dot);
	}
	for (int i = 0; i < 3; i++) {
		lv_draw_arc_dsc_t d;

		lv_draw_arc_dsc_init(&d);
		d.center.x = (int32_t)(cx + 0.5f);
		d.center.y = (int32_t)(cy + 0.5f);
		d.radius = (uint16_t)(radius[i] * v.u + w / 2 + 0.5f);
		d.width = (int32_t)(w + 0.5f);
		d.start_angle = 225;
		d.end_angle = 315;
		d.rounded = 1;
		d.color = lit >= i + 2 ? on : dim;
		lv_draw_arc(layer, &d);
	}
}

lv_obj_t *ui_wifi_icon_create(lv_obj_t *parent, const lv_font_t *font)
{
	lv_obj_t *box = lv_obj_create(parent);

	lv_obj_remove_style_all(box);
	lv_obj_set_style_text_font(box, font, 0);
	lv_obj_set_size(box, ui_icon_slot_w(font), lv_font_get_line_height(font));
	lv_obj_set_scrollable(box, false);
	lv_obj_set_clickable(box, false);
	lv_obj_add_event_cb(box, on_wifi_draw, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_set_user_data(box, (void *)(intptr_t)5);
	return box;
}

void ui_wifi_icon_set(lv_obj_t *icon, int bars)
{
	if ((int)(intptr_t)lv_obj_get_user_data(icon) == bars + 1)
		return;
	lv_obj_set_user_data(icon, (void *)(intptr_t)(bars + 1));
	lv_obj_invalidate(icon);
}

/* The quit combo or the power key is held: the bar fills up until it acts;
 * ms 0: let go, or done */
static void hold(enum str_id text, int ms)
{
	ui_note_hold(LV_SYMBOL_POWER, tr(text), ms);
}

/*
 * A slider's knob is centred on the end of the track and sticks out by its
 * radius sideways, but only by its padding up and down. An outline has one
 * distance for all sides, so sliders draw their frame themselves: wide
 * enough for the knob, as low as a button's.
 */
static struct ui_frame slider_frame(lv_obj_t *obj)
{
	int32_t knob = lv_obj_get_style_pad_top(obj, LV_PART_KNOB);

	return (struct ui_frame){
		.hor = lv_obj_get_style_height(obj, LV_PART_MAIN) / 2 + knob + FOCUS_PAD + FOCUS_WIDTH,
		.ver = knob + FOCUS_PAD + FOCUS_WIDTH,
	};
}

static void on_slider_draw(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target(e);
	struct ui_frame f = slider_frame(obj);
	lv_draw_rect_dsc_t dsc;
	lv_area_t a;

	if (lv_event_get_code(e) == LV_EVENT_REFR_EXT_DRAW_SIZE) {
		lv_event_set_ext_draw_size(e, LV_MAX(f.hor, f.ver));
		return;
	}
	if (!lv_obj_has_state(obj, LV_STATE_FOCUS_KEY))
		return;
	lv_obj_get_coords(obj, &a);
	a.x1 -= f.hor;
	a.x2 += f.hor;
	a.y1 -= f.ver;
	a.y2 += f.ver;
	lv_draw_rect_dsc_init(&dsc);
	dsc.bg_opa = LV_OPA_TRANSP;
	dsc.border_color = UI_COLOR_ACCENT;
	dsc.border_width = FOCUS_WIDTH;
	dsc.radius = LV_RADIUS_CIRCLE;
	lv_draw_rect(lv_event_get_layer(e), &dsc, &a);
}

struct ui_frame ui_focus_style(lv_obj_t *obj)
{
	if (lv_obj_has_class(obj, &lv_slider_class)) {
		lv_obj_set_style_outline_width(obj, 0, LV_STATE_FOCUS_KEY);	/* the theme's */
		lv_obj_add_event_cb(obj, on_slider_draw, LV_EVENT_DRAW_POST, NULL);
		lv_obj_add_event_cb(obj, on_slider_draw, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
		lv_obj_refresh_ext_draw_size(obj);
		return slider_frame(obj);
	}
	lv_obj_add_style(obj, &focus_style, LV_STATE_FOCUS_KEY);
	return (struct ui_frame){ FOCUS_PAD + FOCUS_WIDTH, FOCUS_PAD + FOCUS_WIDTH };
}

/* be->after_frame(): the next frame drawn (one is made: the top layer
 * invalidated), then done() (round 2's R3: the lock screen on the display
 * before the backlight goes off) */
static void (*frame_done)(void);

static void on_frame_ready(lv_event_t *e)
{
	void (*done)(void) = frame_done;

	(void)e;
	if (!done)
		return;
	frame_done = NULL;
	LOGI(TAG, "a frame drawn for what waited for it");
	done();
}

static void backend_after_frame(void (*done)(void))
{
	if (!disp) {
		done();
		return;
	}
	frame_done = done;
	lv_obj_invalidate(lv_display_get_layer_top(disp));
}

static int backend_init(struct hal_display *display, struct mainloop *ml)
{
	(void)ml;
	if (!display) {
		LOGE(TAG, "needs a display");
		return -1;
	}
	lv_init();
	lv_tick_set_cb(tick);
	lv_log_register_print_cb(log_cb);
	disp = port_display_init(display);
	if (!disp)
		return -1;
	lv_display_set_theme(disp, lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_BLUE),
							 lv_palette_main(LV_PALETTE_ORANGE),
							 true, UI_FONT_SMALL));
	/* The theme makes the bottom layer opaque. With alpha it has to let the
	 * video through wherever a screen is transparent. */
	if (lv_color_format_has_alpha(lv_display_get_color_format(disp)))
		lv_obj_set_style_bg_opa(lv_display_get_layer_bottom(disp), LV_OPA_TRANSP, 0);
	ui_list_init(disp);
	lv_display_add_event_cb(disp, on_frame_ready, LV_EVENT_REFR_READY, NULL);
	lv_style_init(&focus_style);
	lv_style_set_outline_color(&focus_style, UI_COLOR_ACCENT);	/* one look of the focus */
	lv_style_set_outline_width(&focus_style, FOCUS_WIDTH);
	lv_style_set_outline_pad(&focus_style, FOCUS_PAD);
	if (port_input_init() || screens_init())
		return -1;
#ifdef CONFIG_SYSMON
	/* after the screens: their language is set when it updates */
	if (!widget_create(&sysmon_widget, lv_layer_top()))
		return -1;
#endif
	return 0;
}

static bool backend_key(enum ui_key key, bool pressed, bool repeat)
{
	return port_input_key(key, pressed, repeat);
}

static void backend_notify(const struct gui_notify *n)
{
	char text[512];	/* Cyrillic is two bytes a letter */

	switch (n->kind) {
	case NOTIFY_BATTERY_LOW:
#ifdef CONFIG_GAMES
		if (game_screen_battery())
			return;	/* the game's screen warns in its own way */
#endif
		lv_snprintf(text, sizeof(text), tr(S_BATTERY_LOW_FMT), n->value);
		ui_note(LV_SYMBOL_BATTERY_EMPTY, UI_NOTE_WARN, text);
		return;
	case NOTIFY_CHARGER:
		ui_note(n->value ? LV_SYMBOL_CHARGE : LV_SYMBOL_BATTERY_FULL, UI_NOTE_INFO,
			tr(n->value ? S_CHARGER_CONNECTED : S_CHARGER_DISCONNECTED));
		return;
	case NOTIFY_VOLUME:
		ui_note_volume(NOTIFY_VOLUME_PERCENT(n->value), NOTIFY_VOLUME_SINK(n->value));
		return;
	case NOTIFY_QUIT_HOLD:
		hold(S_QUIT_HOLD, n->value);
		return;
	case NOTIFY_GAMES_CHANGED:
#ifdef CONFIG_GAMES
		home_games_changed();
#endif
		return;
	case NOTIFY_GAME_HEAL:
#ifdef CONFIG_GAMES
		game_screen_healed(n->value, n->str);
#endif
		return;
	case NOTIFY_POWER_HOLD:
		hold(S_POWER_HOLD, n->value);
		return;
	case NOTIFY_GAME_ENDED:
		ui_close_game_ended();	/* a question about it goes */
#ifdef CONFIG_GAMES
		home_game_ended();
#endif
		return;
	case NOTIFY_WIFI_CONNECTED:
		ui_note(LV_SYMBOL_WIFI, UI_NOTE_OK, tr(S_WIFI_JOINED));
		return;
	case NOTIFY_WIFI_WRONG_KEY:
#ifdef CONFIG_SCREEN_WIFI
		wifi_screen_wrong_key();
#endif
		ui_note(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(S_WIFI_WRONG_KEY));
		return;
	case NOTIFY_WIFI_FAILED:
		ui_note(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(S_WIFI_FAILED));
		return;
	case NOTIFY_BT_PAIRED:
	case NOTIFY_BT_CONNECTED:
		/* what happened, the device under it (a name: never cut short) */
		ui_note_ex(LV_SYMBOL_BLUETOOTH, n->value || n->kind == NOTIFY_BT_PAIRED ? UI_NOTE_OK : UI_NOTE_INFO,
			   tr(n->kind == NOTIFY_BT_PAIRED ? S_STATE_PAIRED : n->value ? S_STATE_CONNECTED
										  : S_NOTE_DISCONNECTED),
			   n->str, 0);
		return;
	case NOTIFY_BT_IDLE:
		ui_note_ex(LV_SYMBOL_BLUETOOTH, UI_NOTE_INFO, tr(S_NOTE_IDLE_OFF), n->str, 0);
		return;
	case NOTIFY_BT_FAILED: {
		int err = NOTIFY_BT_FAIL_ERROR(n->value);
		bool pairing = NOTIFY_BT_FAIL_PAIRING(n->value);

		ui_note_ex(LV_SYMBOL_WARNING, UI_NOTE_WARN,
			   tr(err == BT_ERR_NO_ANSWER ? S_NOTE_NO_ANSWER : err == BT_ERR_REFUSED ? S_NOTE_REFUSED :
			      pairing ? S_NOTE_PAIR_FAILED : S_NOTE_CONNECT_FAILED), n->str, 0);
		return;
	}
	case NOTIFY_UPDATE_FAILED:
		lv_snprintf(text, sizeof(text), "%s\n%s", tr(S_UPD_LAST_FAILED), tr(S_UPD_LAST_FAILED_WHY));
		ui_note_ex(LV_SYMBOL_WARNING, UI_NOTE_WARN, text, NULL, 6000);
		return;
	case NOTIFY_WHERE:
		port_input_where();
		return;
	case NOTIFY_NOTE: {
		char *name;
		enum ui_note_tone tone = (enum ui_note_tone)n->value;

		lv_snprintf(text, sizeof(text), "%s", n->str);
		name = strchr(text, '\t');
		if (name)
			*name++ = '\0';
		ui_note_ex(tone == UI_NOTE_WARN ? LV_SYMBOL_WARNING : tone == UI_NOTE_OK ? LV_SYMBOL_OK : LV_SYMBOL_BELL,
			   tone, text, name, 200);	/* the tests show one after another quickly */
		return;
	}
	case NOTIFY_REPORT:
		if (n->value)	/* where: a path to read, under it */
			ui_note_ex(LV_SYMBOL_OK, UI_NOTE_OK, tr(n->value == 1 ? S_REPORT_SAVED : S_REPORT_SAVED_DATA),
				   n->str, 6000);
		else
			ui_note(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(S_REPORT_FAILED));
		return;
	default:
		return;
	}
}

static int backend_process(void)
{
	uint32_t next = lv_timer_handler();

	return next == LV_NO_TIMER_READY ? -1 : (int)next;
}

static void backend_deinit(void)
{
	ui_note_deinit();
	screens_deinit();
	ui_list_deinit();
	port_input_deinit();
	lv_deinit();
	lv_style_reset(&focus_style);
	disp = NULL;
	frame_done = NULL;
}

const struct view_backend_ops view_backend_lvgl = {
	.name = "lvgl",
	.init = backend_init,
	.on_key = backend_key,
	.on_notify = backend_notify,
	.process = backend_process,
	.deinit = backend_deinit,
	.quick_show = quick_show,
	.quick_shown = quick_shown,
	.power_show = power_show,
	.power_shown = power_shown,
	.lock_show = lock_show,
	.after_frame = backend_after_frame,
};
