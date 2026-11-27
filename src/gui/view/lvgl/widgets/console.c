/*
 * What every screen shares, laid out like a console's menus.
 *
 * The grid: the screen is UI_ROWS square cells high; as many whole cells
 * as fit go across, and what is left over is split between the two sides,
 * so the margins (one cell and that) are the same left and right. The
 * header is the top two rows, the footer the bottom two; between them is
 * the body. Sizes that are not whole cells scale with the cell: ui_px()
 * gives a size of the 480x320 layout (a cell of 20) on this screen.
 *
 * The fonts follow the cell: the small and the middle size are 14 and 20
 * pixels on a 320 lines high screen, 20 and 28 from 26 pixel cells (the
 * GO Ultra's 480 lines) up.
 *
 * Then the screen itself: its background, the header (the status bar on
 * the background, its ends near the screen's edges: ui_edge()), a thin
 * line under it, the body, and at the bottom a thin line with the hints of
 * the buttons at its right, each a round badge with the button's letter (a
 * wider one for arrows) and what it does. The header, the footer and their
 * lines reach out to ui_edge(), past the body's margins.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"

#define BASE_CELL 20		/* the cell of the 480x320 layout */
#define BIG_CELL 26		/* from it on the bigger fonts */
#define EDGE_PX 8		/* the header's and the footer's ends off the screen's edges */

static lv_display_t *disp(void)
{
	return lv_display_get_default();
}

static int32_t screen_w(void)
{
	return lv_display_get_horizontal_resolution(disp());
}

static int32_t screen_h(void)
{
	return lv_display_get_vertical_resolution(disp());
}

int32_t ui_cell(void)
{
	int32_t c = screen_h() / UI_ROWS;

	return c > 0 ? c : 1;
}

int32_t ui_px(int32_t px)
{
	return (px * ui_cell() + BASE_CELL / 2) / BASE_CELL;
}

int32_t ui_margin(void)
{
	int32_t c = ui_cell();

	return c + (screen_w() - screen_w() / c * c) / 2;
}

int32_t ui_edge(void)
{
	return ui_px(EDGE_PX);
}

int32_t ui_header_h(void)
{
	return 2 * ui_cell();
}

int32_t footer_height(void)
{
	return 2 * ui_cell();
}

void ui_body_area(lv_area_t *a)
{
	a->x1 = ui_margin();
	a->x2 = screen_w() - ui_margin() - 1;
	a->y1 = ui_header_h() + ui_cell() / 2;
	a->y2 = screen_h() - footer_height() - ui_cell() / 2 - 1;
}

bool ui_big(void)
{
	return ui_cell() >= BIG_CELL;
}

const lv_font_t *ui_font(enum ui_text size)
{
	bool big = ui_big();

#ifdef CONFIG_UI_FONT_CYRILLIC
	if (size == UI_TEXT_COMPACT)
		return &ui_font_14;
	if (size == UI_TEXT_SMALL)
		return big ? &ui_font_20 : &ui_font_14;
	return big ? &ui_font_28 : &ui_font_20;
#else
	if (size == UI_TEXT_COMPACT)
		return &lv_font_montserrat_14;
	if (size == UI_TEXT_SMALL)
		return big ? &lv_font_montserrat_20 : &lv_font_montserrat_14;
	return big ? &lv_font_montserrat_28 : &lv_font_montserrat_20;
#endif
}

void console_focus_box(lv_obj_t *o)
{
	lv_obj_set_style_radius(o, ui_px(8), 0);
	lv_obj_set_style_bg_color(o, lv_color_hex(0x232833), LV_STATE_FOCUSED);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_FOCUSED);
	lv_obj_set_style_outline_width(o, ui_px(3), LV_STATE_FOCUSED);
	lv_obj_set_style_outline_pad(o, -ui_px(3), LV_STATE_FOCUSED);
	lv_obj_set_style_outline_color(o, UI_COLOR_ACCENT, LV_STATE_FOCUSED);
	lv_obj_set_style_outline_opa(o, LV_OPA_COVER, LV_STATE_FOCUSED);
}

lv_obj_t *console_row(lv_obj_t *parent)
{
	lv_obj_t *o = lv_obj_create(parent);

	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_style_min_height(o, 2 * ui_cell(), 0);
	lv_obj_set_style_pad_hor(o, ui_cell() / 2, 0);
	lv_obj_set_style_pad_ver(o, ui_px(8), 0);
	lv_obj_set_style_pad_column(o, ui_px(8), 0);
	lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_set_style_border_width(o, 1, 0);
	lv_obj_set_style_border_color(o, UI_COLOR_LINE, 0);
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scrollable(o, false);
	console_focus_box(o);
	return o;
}

/*
 * What a row is shows the same on every screen (invariants 4, 5, 7 of
 * ARCHITECTURE.md "Сетка экранов"): a value in blue can be changed or
 * opened (one that opens a screen has "›" after it), a grey one is only
 * information; a row of information is not an item: no line under it, no
 * frame, its name and value grey, as a caption; a row that cannot do its
 * thing now is grey all over (its name, value, icon, slider), the focus
 * still comes to it as before.
 */
lv_color_t ui_value_color(enum ui_row_kind kind)
{
	return kind == UI_ROW_CHOICE || kind == UI_ROW_LINK ? UI_COLOR_ACCENT : UI_COLOR_DIM;
}

void ui_value_one_line(lv_obj_t *value)
{
	/* the rest of the name's line, however short its own text: never
	 * under the name, cut with dots if it is longer */
	lv_obj_set_flex_grow(value, 1);
	lv_obj_set_width(value, 1);
	lv_obj_set_style_max_width(value, LV_PCT(100), 0);
	lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
	lv_label_set_long_mode(value, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_height(value, lv_font_get_line_height(lv_obj_get_style_text_font(value, 0)));
}

int ui_audio_volume(const struct gui_ctx *c)
{
	return c->audio.available && c->audio.volume >= 0 ? c->audio.volume : -1;
}

bool ui_audio_output_shown(const struct gui_ctx *c)
{
	return ui_audio_volume(c) >= 0 && c->audio.can_route;
}

void ui_audio_output_text(const struct gui_ctx *c, char *buf, size_t size)
{
	static const enum str_id names[AUDIO_OUT_COUNT] = {
		S_OUT_AUTO, S_OUT_SPEAKER, S_OUT_HEADPHONES,
	};

	/* Bluetooth headphones over all; "Auto" says where the sound goes now */
	if (c->bt.audio)
		snprintf(buf, size, "%s: %s", tr(S_BT), c->bt.audio_name);
	else if (c->audio.output == AUDIO_OUT_AUTO)
		snprintf(buf, size, tr(S_OUT_AUTO_NOW_FMT), tr(c->audio.headphones ? S_NOW_HEADPHONES : S_NOW_SPEAKER));
	else if (c->audio.output >= 0 && c->audio.output < AUDIO_OUT_COUNT)
		snprintf(buf, size, "%s", tr(names[c->audio.output]));
	else
		buf[0] = '\0';
}

void console_row_info(lv_obj_t *row)
{
	lv_obj_set_style_border_width(row, 0, 0);
	lv_obj_set_style_recolor(row, UI_COLOR_DIM, 0);
	lv_obj_set_style_recolor_opa(row, LV_OPA_COVER, 0);
}

void console_row_disabled(lv_obj_t *row, bool off)
{
	uint32_t n = lv_obj_get_child_count(row);

	/* the children, not the row: its focus frame stays the frame */
	for (uint32_t i = 0; i < n; i++) {
		lv_obj_t *c = lv_obj_get_child(row, (int32_t)i);

		lv_obj_set_style_recolor(c, UI_COLOR_DIM, 0);
		lv_obj_set_style_recolor_opa(c, off ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
	}
}

const char *ui_button_name(enum gp_button b)
{
	switch (b) {
	case GP_UP:       return LV_SYMBOL_UP;
	case GP_DOWN:     return LV_SYMBOL_DOWN;
	case GP_LEFT:     return LV_SYMBOL_LEFT;
	case GP_RIGHT:    return LV_SYMBOL_RIGHT;
	case GP_A:        return "A";
	case GP_B:        return "B";
	case GP_X:        return "X";
	case GP_Y:        return "Y";
	case GP_L1:       return "L1";
	case GP_L2:       return "L2";
	case GP_R1:       return "R1";
	case GP_R2:       return "R2";
	case GP_SELECT:   return "Select";
	case GP_START:    return "Start";
	case GP_MENU:     return "Menu";
	case GP_VOL_UP:   return "Vol+";
	case GP_VOL_DOWN: return "Vol-";
	case GP_F1:       return "F1";
	case GP_F2:       return "F2";
	case GP_F3:       return "F3";
	case GP_F4:       return "F4";
	case GP_F5:       return "F5";
	case GP_F6:       return "F6";
	case GP_NONE:     return "\xe2\x80\x94";	/* — */
	default:          return gp_button_name(b);
	}
}

void ui_set_text(lv_obj_t *label, const char *text)
{
	if (strcmp(lv_label_get_text(label), text))
		lv_label_set_text(label, text);
}

/* Invariant 10: a value not the default (the game's or the system's) has
 * a dot before it; its colour stays the row kind's (invariant 5) */
void ui_set_value(lv_obj_t *label, const char *text, bool changed)
{
	char buf[160];

	snprintf(buf, sizeof(buf), "%s%s", changed ? UI_CHANGED : "", text);
	if (!strcmp(lv_label_get_text(label), buf))
		return;
	lv_label_set_text(label, buf);
	LOGD("value", "%s", buf);	/* tests: the mark comes and goes */
}

void screen_console_style(lv_obj_t *screen)
{
	lv_obj_set_style_bg_color(screen, UI_COLOR_BG, 0);
	lv_obj_set_style_bg_grad_color(screen, UI_COLOR_BG2, 0);
	lv_obj_set_style_bg_grad_dir(screen, LV_GRAD_DIR_VER, 0);
	lv_obj_set_style_text_color(screen, lv_color_white(), 0);
	lv_obj_set_style_text_font(screen, UI_FONT_SMALL, 0);
	lv_obj_set_scrollable(screen, false);
}

lv_obj_t *console_header(lv_obj_t *screen, const char *symbol, const char *title)
{
	return statusbar_create(screen, symbol, title);
}

static lv_obj_t *hline(lv_obj_t *screen, int32_t y)
{
	lv_obj_t *line = lv_obj_create(screen);

	lv_obj_remove_style_all(line);
	lv_obj_set_size(line, screen_w() - 2 * ui_edge(), 1);
	lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(line, UI_COLOR_LINE, 0);
	lv_obj_set_pos(line, ui_edge(), y);
	return line;
}

lv_obj_t *console_screen(const char *symbol, const char *title)
{
	lv_obj_t *scr = lv_obj_create(NULL);

	screen_console_style(scr);
	console_header(scr, symbol, title);
	hline(scr, ui_header_h());
	return scr;
}

lv_obj_t *screen_body(lv_obj_t *screen)
{
	lv_obj_t *body = lv_obj_create(screen);
	lv_area_t a;

	ui_body_area(&a);
	lv_obj_remove_style_all(body);
	lv_obj_set_pos(body, a.x1, a.y1);
	lv_obj_set_size(body, lv_area_get_width(&a), lv_area_get_height(&a));
	lv_obj_set_style_pad_row(body, ui_cell() / 2, 0);
	lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_OFF);
	return body;
}

/*
 * The hint line (invariant 11): what the row in focus is for, one line at
 * the bottom of the body, over the footer; the body above it shorter by
 * it. A text longer than the line ends in dots, and BARE_APP_UI_CHECK=1
 * says so ("ui-check: a hint cut"): the texts are kept short enough for
 * every screen.
 */
lv_obj_t *ui_hint_create(lv_obj_t *screen, lv_obj_t *body)
{
	lv_obj_t *h = lv_label_create(screen);
	int32_t line = lv_font_get_line_height(UI_FONT_SMALL);
	lv_area_t a;

	ui_body_area(&a);
	lv_obj_set_style_text_font(h, UI_FONT_SMALL, 0);
	lv_obj_set_style_text_color(h, UI_COLOR_DIM, 0);
	lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_size(h, lv_area_get_width(&a), line);
	lv_obj_set_pos(h, a.x1, a.y2 + 1 - line);
	lv_label_set_text(h, "");
	if (body)
		lv_obj_set_height(body, lv_area_get_height(&a) - line - ui_cell() / 4);
	return h;
}

void ui_hint_set(lv_obj_t *hint, const char *text)
{
	static int check = -1;
	lv_point_t size;

	if (!hint)
		return;
	if (!text)
		text = "";
	ui_set_text(hint, text);
	if (check < 0)
		check = getenv("BARE_APP_UI_CHECK") && *getenv("BARE_APP_UI_CHECK") == '1';
	if (!check || !*text)
		return;
	lv_text_get_size(&size, text, UI_FONT_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	if (size.x > lv_obj_get_style_width(hint, 0))
		LOGW("ui-check", "screen %d: a hint cut (%d px of %d): \"%s\"", screens_shown(), (int)size.x,
		     (int)lv_obj_get_style_width(hint, 0), text);
}

/* The hint of a row: said on the hint line when it takes the focus */
struct row_hint {
	lv_obj_t *hint;
	const char *text;
};

static void on_hint_focused(lv_event_t *e)
{
	struct row_hint *h = lv_event_get_user_data(e);

	ui_hint_set(h->hint, h->text);
}

static void on_hint_delete(lv_event_t *e)
{
	free(lv_event_get_user_data(e));
}

void ui_hint_for(lv_obj_t *row, lv_obj_t *hint, const char *text)
{
	struct row_hint *h = malloc(sizeof(*h));

	if (!h)
		return;
	h->hint = hint;
	h->text = text;
	lv_obj_add_event_cb(row, on_hint_focused, LV_EVENT_FOCUSED, h);
	lv_obj_add_event_cb(row, on_hint_delete, LV_EVENT_DELETE, h);
	if (lv_obj_get_group(row) && lv_group_get_focused(lv_obj_get_group(row)) == row)
		ui_hint_set(hint, text);	/* focused already */
}

lv_obj_t *footer_create(lv_obj_t *screen)
{
	int32_t fh = footer_height();
	lv_obj_t *box;

	hline(screen, screen_h() - fh);
	box = lv_obj_create(screen);
	lv_obj_remove_style_all(box);
	lv_obj_set_size(box, LV_SIZE_CONTENT, fh);
	lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(box, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(box, ui_px(8), 0);
	lv_obj_align(box, LV_ALIGN_BOTTOM_RIGHT, -ui_edge(), 0);
	return box;
}

/* The hints never wider than the screen (some screens have many, a
 * language long words): the gaps between them narrow first, then the
 * longest texts are cut to one width and end in dots. Children: badge,
 * text, badge, text... */
static void footer_fit(lv_obj_t *footer)
{
	int32_t avail = screen_w() - 2 * ui_edge(), excess, lo = 0, hi = 0, total = 0;
	uint32_t n = lv_obj_get_child_count(footer);

	lv_obj_update_layout(footer);
	if (lv_obj_get_width(footer) <= avail)
		return;
	lv_obj_set_style_pad_column(footer, ui_px(4), 0);
	for (uint32_t i = 2; i < n; i += 2)
		lv_obj_set_style_margin_left(lv_obj_get_child(footer, (int32_t)i), ui_px(6), 0);
	lv_obj_update_layout(footer);
	excess = lv_obj_get_width(footer) - avail;
	if (excess <= 0)
		return;
	/* the widest width w all texts may keep: sum of min(width, w) fits */
	for (uint32_t i = 1; i < n; i += 2) {
		int32_t w = lv_obj_get_width(lv_obj_get_child(footer, (int32_t)i));

		total += w;
		hi = LV_MAX(hi, w);
	}
	while (lo < hi) {
		int32_t mid = (lo + hi + 1) / 2, sum = 0;

		for (uint32_t i = 1; i < n; i += 2)
			sum += LV_MIN(lv_obj_get_width(lv_obj_get_child(footer, (int32_t)i)), mid);
		if (sum <= total - excess)
			lo = mid;
		else
			hi = mid - 1;
	}
	for (uint32_t i = 1; i < n; i += 2) {
		lv_obj_t *label = lv_obj_get_child(footer, (int32_t)i);

		if (lv_obj_get_width(label) <= lo)
			continue;
		lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
		lv_obj_set_size(label, lo, lv_font_get_line_height(UI_FONT_SMALL));
	}
}

/*
 * The order of the hints, one rule for every screen (B12): from left to
 * right Y, X, the other buttons (L1, R1, Select...), the arrows ("change",
 * "field", "scroll": just before B), B, A (and "A×2"). Whatever order a
 * screen gives them in.
 */
static int hint_rank(const char *button)
{
	static const char *const arrows[] = { LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, LV_SYMBOL_UP, LV_SYMBOL_DOWN };

	if (!strcmp(button, "Y"))
		return 0;
	if (!strcmp(button, "X"))
		return 1;
	if (button[0] == 'B' && (!button[1] || (unsigned char)button[1] >= 0x80))
		return 4;	/* "B", "B×2" */
	if (button[0] == 'A' && (!button[1] || (unsigned char)button[1] >= 0x80))
		return 5;	/* "A", "A×2" */
	for (size_t i = 0; i < sizeof(arrows) / sizeof(arrows[0]); i++)
		if (strstr(button, arrows[i]))
			return 3;
	return 2;
}

#define HINTS_MAX 8

void footer_set(lv_obj_t *footer, ...)
{
	int32_t badge_h = ui_px(22);
	const char *buttons[HINTS_MAX], *texts[HINTS_MAX], *button;
	int n = 0, order[HINTS_MAX];
	va_list ap;
	bool first = true;

	lv_obj_clean(footer);
	lv_obj_set_style_pad_column(footer, ui_px(8), 0);	/* footer_fit() may have narrowed it */
	va_start(ap, footer);
	while ((button = va_arg(ap, const char *))) {
		const char *text = va_arg(ap, const char *);

		if (n < HINTS_MAX) {
			buttons[n] = button;
			texts[n++] = text;
		}
	}
	va_end(ap);
	/* stable: two of one rank keep the screen's order */
	for (int i = 0; i < n; i++) {
		int j = i;

		while (j > 0 && hint_rank(buttons[order[j - 1]]) > hint_rank(buttons[i])) {
			order[j] = order[j - 1];
			j--;
		}
		order[j] = i;
	}
	if (log_get_level() >= LOG_DEBUG) {
		/* the hints in their order (tests: B12, the close of a game) */
		char line[256];
		size_t k = 0;

		line[0] = '\0';
		for (int i = 0; i < n && k < sizeof(line); i++)
			k += (size_t)snprintf(line + k, sizeof(line) - k, "%s%s %s", i ? " | " : "",
					      buttons[order[i]], texts[order[i]]);
		LOGD("footer", "%s", line);
	}
	for (int i = 0; i < n; i++) {
		const char *text = texts[order[i]];
		lv_obj_t *badge = lv_label_create(footer), *label;

		button = buttons[order[i]];

		lv_obj_set_height(badge, badge_h);
		lv_obj_set_style_min_width(badge, badge_h, 0);
		/* arrows, "A×2": a pill */
		lv_obj_set_style_pad_hor(badge, button[1] ? ui_px(6) : 0, 0);
		lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(badge, lv_color_white(), 0);
		lv_obj_set_style_text_color(badge, UI_COLOR_BG, 0);
		lv_obj_set_style_text_font(badge, UI_FONT_SMALL, 0);
		lv_obj_set_style_text_align(badge, LV_TEXT_ALIGN_CENTER, 0);
		/* the line in the middle of the badge */
		lv_obj_set_style_pad_top(badge, (badge_h - lv_font_get_line_height(UI_FONT_SMALL)) / 2, 0);
		if (!first)
			lv_obj_set_style_margin_left(badge, ui_px(12), 0);
		lv_label_set_text(badge, button);

		label = lv_label_create(footer);
		lv_obj_set_style_text_font(label, UI_FONT_SMALL, 0);
		lv_label_set_text(label, text);
		first = false;
	}
	footer_fit(footer);
}
