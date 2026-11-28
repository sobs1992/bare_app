/*
 * The one on-screen keyboard (invariant 9 of ARCHITECTURE.md "Сетка
 * экранов"): every text typed with the gamepad (a Wi-Fi key, a file's
 * name, a new folder or file, the editor's text) on one screen with its
 * keys, nothing to switch between.
 *
 * A text of its own (ui_kb_open()): a panel over the whole screen, the
 * header saying what is typed, the field with its cursor under it, a line
 * for what was refused, five rows of keys at the bottom over the footer. The editor's text
 * (ui_kb_open_for()): the keys and the footer only, at the bottom; the
 * text above is the editor's.
 *
 * The keys: five rows 1.4 cells high (under UI_KB_ROW_CELLS; the five fit
 * the body of 480x320 and 854x480 with the field and its error line), as
 * wide as the body; the top row the digits 1..0 and erase, the same on
 * every page (round 2's R4: digits without changing the page, and they do
 * not move between pages), the bottom row the same on all too: the page,
 * the cursor left, space, the cursor right, done; between them the pages
 * a..z, A..Z and the signs (with the digits all of ASCII). The focus is the blue frame of every focused
 * thing (invariant 12); the D-pad and both sticks walk the keys alike
 * (they come as the D-pad, invariant 3), round at the edges, up and down to
 * the key nearest in the next row.
 *
 *   A  the key in focus     X  erase          Y  the next page
 *   L1/R1  the cursor       B  cancel (the editor's: the keys away)
 *   F1 or Start  done
 *
 * A USB keyboard types into the same text (US layout; Enter done, Esc
 * cancel, Backspace, Delete, the arrows, Home, End).
 *
 * The owner gets its input (view_input_grab()) and gives it here
 * (ui_kb_input()); done() says whether the text is taken (the panel then
 * goes, the owner closes it). A text refused (a short key, a name that is
 * there already) is said under the field (ui_kb_error(): not a
 * notification, B-2's review 9), the keyboard stays with what was typed;
 * the next key typed takes the words away. While a keyboard is open the
 * notifications wait (ui_note_keyboard(): one would cover the field).
 */
#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"

#define ROWS 5
#define PAGE_ROWS 3		/* rows 1-3: the page's; 0 the digits, 4 the bottom */
#define KEYS_MAX 11		/* in a row */
#define HALVES 23		/* a row's width in half keys */
#define KEY_BG lv_color_hex(0x262b35)
#define KEY_BG_FOCUS lv_color_hex(0x343a48)

enum special { K_CHAR, K_BACKSPACE, K_SHIFT, K_PAGE, K_LEFT, K_RIGHT, K_SPACE, K_OK, K_ENTER };
enum page { P_LOWER, P_UPPER, P_SYM, PAGES };

struct key {
	const char *text;	/* what it types (K_CHAR) */
	uint8_t halves;		/* its width */
	enum special sp;
};

#define C(t) { t, 2, K_CHAR }
#define BS { NULL, 3, K_BACKSPACE }
#define SH { NULL, 3, K_SHIFT }

/* The top row, the same on every page */
static const struct key digits[KEYS_MAX] = {
	C("1"), C("2"), C("3"), C("4"), C("5"), C("6"), C("7"), C("8"), C("9"), C("0"), BS,
};

#define W3(t) { t, 3, K_CHAR }

/* Rows 1-3 of each page (0 and 4 are the same on all), of one shape on all:
 * the keys stay where they are when the page changes, only their labels */
static const struct key rows[PAGES][PAGE_ROWS][KEYS_MAX] = {
	[P_LOWER] = {
		{ C("q"), C("w"), C("e"), C("r"), C("t"), C("y"), C("u"), C("i"), C("o"), C("p"), C("-") },
		{ C("a"), C("s"), C("d"), C("f"), C("g"), C("h"), C("j"), C("k"), C("l"), C("_"), C("@") },
		{ SH, C("z"), C("x"), C("c"), C("v"), C("b"), C("n"), C("m"), C("."), C(",") },
	},
	[P_UPPER] = {
		{ C("Q"), C("W"), C("E"), C("R"), C("T"), C("Y"), C("U"), C("I"), C("O"), C("P"), C("-") },
		{ C("A"), C("S"), C("D"), C("F"), C("G"), C("H"), C("J"), C("K"), C("L"), C("_"), C("@") },
		{ SH, C("Z"), C("X"), C("C"), C("V"), C("B"), C("N"), C("M"), C("."), C(",") },
	},
	/* every sign of ASCII (the shift's place a sign too: one page of them) */
	[P_SYM] = {
		{ C("-"), C("/"), C(":"), C(";"), C("("), C(")"), C("$"), C("&"), C("@"), C("\""), C("'") },
		{ C("."), C(","), C("?"), C("!"), C("#"), C("%"), C("*"), C("+"), C("="), C("_"), C("~") },
		{ W3("\\"), C("["), C("]"), C("{"), C("}"), C("<"), C(">"), C("^"), C("`"), C("|") },
	},
};

/* The keys of each row, the same on every page */
static const int row_keys[ROWS] = { KEYS_MAX, KEYS_MAX, KEYS_MAX, KEYS_MAX - 1, 5 };

static const struct key bottom[] = {
	{ NULL, 4, K_PAGE }, { NULL, 2, K_LEFT }, { NULL, 10, K_SPACE }, { NULL, 2, K_RIGHT }, { NULL, 5, K_OK },
};
#define BOTTOM_KEYS ((int)(sizeof(bottom) / sizeof(bottom[0])))
_Static_assert(BOTTOM_KEYS == 5, "row_keys[]: the bottom row");

struct ui_kb {
	struct ui_kb_cfg cfg;
	lv_obj_t *panel, *ta, *keys, *footer, *error;
	lv_obj_t *key[ROWS][KEYS_MAX], *label[ROWS][KEYS_MAX];
	int count[ROWS];
	enum page page;
	int row, col;		/* the key in focus */
	bool own_ta;		/* the field is ours */
	bool shift, ctrl;	/* a USB keyboard's */
};

int32_t ui_kb_row_h(void)
{
	/* 1.4 cells (under UI_KB_ROW_CELLS): five rows, the field and its error
	 * line in the body (480x320: 28 px, the middle font's line) */
	return ui_cell() * 7 / 5;
}

static int32_t gap(void)
{
	return LV_MAX(ui_px(3), 2);
}

int32_t ui_kb_keys_h(void)
{
	return ROWS * ui_kb_row_h() + (ROWS - 1) * gap();
}

static const struct key *key_of(const struct ui_kb *kb, int r, int c)
{
	return r == 0 ? &digits[c] : r <= PAGE_ROWS ? &rows[kb->page][r - 1][c] : &bottom[c];
}


static const char *label_of(const struct ui_kb *kb, const struct key *k)
{
	if (k->sp == K_OK && kb->cfg.multiline)
		return LV_SYMBOL_NEW_LINE;
	switch (k->sp) {
	case K_BACKSPACE: return LV_SYMBOL_BACKSPACE;
	case K_SHIFT:     return LV_SYMBOL_UP;
	case K_PAGE:      return kb->page >= P_SYM ? "abc" : "#+=";	/* the digits are their own row */
	case K_LEFT:      return LV_SYMBOL_LEFT;
	case K_RIGHT:     return LV_SYMBOL_RIGHT;
	case K_SPACE:     return "";
	case K_OK:        return LV_SYMBOL_OK;
	case K_ENTER:     return LV_SYMBOL_NEW_LINE;
	default:          return k->text;
	}
}

static void focus_draw(struct ui_kb *kb)
{
	for (int r = 0; r < ROWS; r++)
		for (int c = 0; c < kb->count[r]; c++)
			lv_obj_set_state(kb->key[r][c], LV_STATE_FOCUS_KEY, r == kb->row && c == kb->col);
}

/* The page's labels on the keys (the keys stay where they are) */
static void page_draw(struct ui_kb *kb)
{
	for (int r = 0; r < ROWS; r++)
		for (int c = 0; c < kb->count[r]; c++) {
			const struct key *k = key_of(kb, r, c);

			ui_set_text(kb->label[r][c], label_of(kb, k));
			/* the page's shift lit while on */
			lv_obj_set_style_text_color(kb->label[r][c],
						    (k->sp == K_SHIFT && kb->page == P_UPPER) ||
						    (k->sp == K_OK && !kb->cfg.multiline) ? UI_COLOR_ACCENT
											   : lv_color_white(), 0);
		}
}

static void log_state(const struct ui_kb *kb, const char *what)
{
	const char *t = lv_textarea_get_text(kb->ta);

	if (kb->cfg.secret)
		LOGD("kb", "%s: %d chars, page %d", what, (int)strlen(t), kb->page);
	else
		LOGD("kb", "%s: \"%s\", page %d", what, t, kb->page);
}

static void make_keys(struct ui_kb *kb, lv_obj_t *parent, int32_t width)
{
	int32_t h = ui_kb_row_h(), g = gap();

	kb->keys = lv_obj_create(parent);
	lv_obj_remove_style_all(kb->keys);
	lv_obj_set_size(kb->keys, width, ui_kb_keys_h());
	lv_obj_set_scrollable(kb->keys, false);
	for (int r = 0; r < ROWS; r++) {
		int n = row_keys[r], halves = 0;
		float half;
		int32_t x;

		for (int c = 0; c < n; c++)
			halves += key_of(kb, r, c)->halves;
		/* the full rows as wide as the body, a shorter one in the middle */
		half = (float)(width - (KEYS_MAX - 1) * g) / HALVES;
		x = (int32_t)((width - (halves * half + (n - 1) * g)) / 2);
		kb->count[r] = n;
		for (int c = 0; c < n; c++) {
			const struct key *k = key_of(kb, r, c);
			int32_t w = (int32_t)(k->halves * half + 0.5f);
			lv_obj_t *o = lv_obj_create(kb->keys), *l;

			lv_obj_remove_style_all(o);
			lv_obj_set_pos(o, x, r * (h + g));
			lv_obj_set_size(o, w, h);
			lv_obj_set_scrollable(o, false);
			lv_obj_set_clickable(o, false);
			lv_obj_set_style_radius(o, ui_px(6), 0);
			lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
			lv_obj_set_style_bg_color(o, KEY_BG, 0);
			/* invariant 12: the frame of every focus, inside the key */
			lv_obj_set_style_bg_color(o, KEY_BG_FOCUS, LV_STATE_FOCUS_KEY);
			lv_obj_set_style_outline_width(o, ui_px(3), LV_STATE_FOCUS_KEY);
			lv_obj_set_style_outline_pad(o, -ui_px(3), LV_STATE_FOCUS_KEY);
			lv_obj_set_style_outline_color(o, UI_COLOR_ACCENT, LV_STATE_FOCUS_KEY);
			lv_obj_set_style_outline_opa(o, LV_OPA_COVER, LV_STATE_FOCUS_KEY);
			l = lv_label_create(o);
			lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
			lv_label_set_text(l, "");
			lv_obj_center(l);
			kb->key[r][c] = o;
			kb->label[r][c] = l;
			x += w + g;
		}
	}
	page_draw(kb);
	focus_draw(kb);
}

static void hints(struct ui_kb *kb)
{
	footer_set(kb->footer, "Y", tr(S_KB_PAGE), "X", tr(S_EDITOR_ERASE), ui_button_name(GP_F1),
		   kb->cfg.done_text ? kb->cfg.done_text : tr(S_OK), "B",
		   kb->cfg.cancel_text ? kb->cfg.cancel_text : tr(S_CANCEL), "A", tr(S_EDITOR_TYPE), NULL);
}

/* The cursor steady (the theme blinks it in the focused state, which the
 * field always has: nothing focuses it by a group) */
static void cursor_steady(lv_obj_t *ta)
{
	lv_obj_set_style_anim_duration(ta, 0, LV_PART_CURSOR);
	lv_obj_set_style_anim_duration(ta, 0, LV_PART_CURSOR | LV_STATE_FOCUSED);
	lv_obj_add_state(ta, LV_STATE_FOCUSED);
	lv_textarea_set_cursor_pos(ta, lv_textarea_get_cursor_pos(ta));
}

static struct ui_kb *kb_new(const struct ui_kb_cfg *cfg)
{
	struct ui_kb *kb = calloc(1, sizeof(*kb));

	if (!kb)
		return NULL;
	kb->cfg = *cfg;
	kb->row = 1;	/* on "q", as before the digits' row (round 2's review of run 1) */
	kb->col = 0;
	return kb;
}

static lv_obj_t *panel_new(lv_obj_t *scr)
{
	lv_obj_t *p = lv_obj_create(scr);

	lv_obj_remove_style_all(p);
	lv_obj_set_style_bg_color(p, UI_COLOR_BG, 0);
	lv_obj_set_style_bg_grad_color(p, UI_COLOR_BG2, 0);
	lv_obj_set_style_bg_grad_dir(p, LV_GRAD_DIR_VER, 0);
	lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
	lv_obj_set_style_text_color(p, lv_color_white(), 0);
	lv_obj_set_style_text_font(p, UI_FONT_SMALL, 0);
	lv_obj_set_scrollable(p, false);
	lv_obj_set_clickable(p, true);	/* nothing under it gets a touch */
	return p;
}

struct ui_kb *ui_kb_open(lv_obj_t *scr, const struct ui_kb_cfg *cfg)
{
	struct ui_kb *kb = kb_new(cfg);
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default()), hgt = lv_display_get_vertical_resolution(lv_display_get_default());
	lv_area_t body;
	lv_obj_t *line;

	if (!kb)
		return NULL;
	ui_body_area(&body);
	kb->panel = panel_new(scr);
	lv_obj_set_size(kb->panel, w, hgt);
	lv_obj_set_pos(kb->panel, 0, 0);
	statusbar_create(kb->panel, cfg->symbol, cfg->title);
	line = lv_obj_create(kb->panel);
	lv_obj_remove_style_all(line);
	lv_obj_set_size(line, w - 2 * ui_edge(), 1);
	lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(line, UI_COLOR_LINE, 0);
	lv_obj_set_pos(line, ui_edge(), ui_header_h());

	kb->ta = lv_textarea_create(kb->panel);
	kb->own_ta = true;
	lv_group_remove_obj(kb->ta);	/* the screen gives it the keys */
	lv_textarea_set_one_line(kb->ta, true);
	lv_textarea_set_max_length(kb->ta, (uint32_t)cfg->max_len);
	lv_textarea_set_placeholder_text(kb->ta, cfg->placeholder ? cfg->placeholder : "");
	lv_obj_set_style_text_font(kb->ta, UI_FONT_MID, 0);
	lv_obj_set_style_bg_color(kb->ta, UI_COLOR_BG2, 0);
	lv_obj_set_style_bg_opa(kb->ta, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(kb->ta, UI_COLOR_ACCENT, 0);
	lv_obj_set_style_border_width(kb->ta, 1, 0);
	lv_obj_set_style_border_color(kb->ta, UI_COLOR_ACCENT, LV_STATE_FOCUSED);
	lv_obj_set_style_text_color(kb->ta, lv_color_white(), 0);
	lv_obj_set_style_text_color(kb->ta, UI_COLOR_DIM, LV_PART_TEXTAREA_PLACEHOLDER);
	lv_obj_set_style_pad_ver(kb->ta, ui_px(5), 0);
	lv_obj_set_style_pad_hor(kb->ta, ui_px(10), 0);
	lv_obj_set_style_radius(kb->ta, ui_px(8), 0);
	lv_obj_set_width(kb->ta, lv_area_get_width(&body));
	lv_obj_set_pos(kb->ta, body.x1, body.y1);
	/* one line scrolled sideways as the cursor goes: no bar under it */
	lv_obj_set_scrollbar_mode(kb->ta, LV_SCROLLBAR_MODE_OFF);
	lv_textarea_set_text(kb->ta, cfg->text ? cfg->text : "");
	cursor_steady(kb->ta);
	/* what was refused, under the field: one line, the warning's colour */
	kb->error = lv_label_create(kb->panel);
	lv_obj_set_style_text_font(kb->error, UI_FONT_SMALL, 0);
	lv_obj_set_style_text_color(kb->error, UI_COLOR_WARN, 0);
	/* one line: the keys right under it (dots, if ever longer) */
	lv_label_set_long_mode(kb->error, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_size(kb->error, lv_area_get_width(&body), lv_font_get_line_height(UI_FONT_SMALL));
	lv_obj_set_hidden(kb->error, true);
	lv_obj_update_layout(kb->ta);
	lv_obj_set_pos(kb->error, body.x1, body.y1 + lv_obj_get_height(kb->ta) + ui_px(4));

	make_keys(kb, kb->panel, lv_area_get_width(&body));
	lv_obj_set_pos(kb->keys, body.x1, body.y2 + 1 - ui_kb_keys_h());
	kb->footer = footer_create(kb->panel);
	hints(kb);
	log_state(kb, "open");
	ui_note_keyboard(true);
	return kb;
}

struct ui_kb *ui_kb_open_for(lv_obj_t *scr, lv_obj_t *ta, const struct ui_kb_cfg *cfg)
{
	struct ui_kb *kb = kb_new(cfg);
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default()), hgt = lv_display_get_vertical_resolution(lv_display_get_default());
	int32_t h = ui_kb_height();
	lv_area_t body;

	if (!kb)
		return NULL;
	ui_body_area(&body);
	kb->ta = ta;
	kb->panel = panel_new(scr);
	lv_obj_set_style_bg_grad_dir(kb->panel, LV_GRAD_DIR_NONE, 0);
	lv_obj_set_style_bg_color(kb->panel, UI_COLOR_BG2, 0);
	lv_obj_set_size(kb->panel, w, h);
	lv_obj_set_pos(kb->panel, 0, hgt - h);
	make_keys(kb, kb->panel, lv_area_get_width(&body));
	lv_obj_set_pos(kb->keys, body.x1, ui_cell() / 4);
	kb->footer = footer_create(kb->panel);
	hints(kb);
	cursor_steady(ta);
	ui_note_keyboard(true);
	return kb;
}

int32_t ui_kb_height(void)
{
	/* the keys under a quarter cell, the footer under them */
	return ui_cell() / 4 + ui_kb_keys_h() + ui_cell() / 4 + footer_height();
}

lv_obj_t *ui_kb_textarea(struct ui_kb *kb)
{
	return kb->ta;
}

void ui_kb_close(struct ui_kb *kb)
{
	if (!kb)
		return;
	if (kb->panel)
		lv_obj_delete(kb->panel);	/* our field, the keys, the footer */
	ui_note_keyboard(false);
	free(kb);
}

void ui_kb_forget(struct ui_kb *kb)
{
	if (kb)
		ui_note_keyboard(false);
	free(kb);
}

/* ---- typing ---------------------------------------------------------------- */

static void error_clear(struct ui_kb *kb)
{
	if (kb->error && !lv_obj_is_hidden(kb->error))
		lv_obj_set_hidden(kb->error, true);
}

void ui_kb_error(struct ui_kb *kb, const char *text)
{
	char t[256];

	if (!kb || !kb->error)
		return;
	lv_snprintf(t, sizeof(t), LV_SYMBOL_WARNING "  %s", text);
	ui_set_text(kb->error, t);
	lv_obj_set_hidden(kb->error, false);
	LOGD("kb", "refused: %s", text);
}

static void erase(struct ui_kb *kb)
{
	error_clear(kb);
	lv_textarea_delete_char(kb->ta);
	log_state(kb, "erase");
}

static void type(struct ui_kb *kb, const char *s)
{
	error_clear(kb);
	lv_textarea_add_text(kb->ta, s);
	log_state(kb, "type");
}

static void page_set(struct ui_kb *kb, enum page p)
{
	kb->page = p;
	page_draw(kb);
	log_state(kb, "page");
}

static void done(struct ui_kb *kb)
{
	log_state(kb, "done");
	if (kb->cfg.done)
		kb->cfg.done(kb->cfg.ud, lv_textarea_get_text(kb->ta));
}

static void cancel(struct ui_kb *kb)
{
	LOGD("kb", "cancel");
	if (kb->cfg.cancel)
		kb->cfg.cancel(kb->cfg.ud);
}

static void press(struct ui_kb *kb)
{
	const struct key *k = key_of(kb, kb->row, kb->col);

	switch (k->sp) {
	case K_CHAR:      type(kb, k->text); break;
	case K_BACKSPACE: erase(kb); break;
	case K_SHIFT:
		page_set(kb, kb->page == P_LOWER ? P_UPPER : P_LOWER);	/* only on a..z, A..Z */
		break;
	case K_PAGE:      page_set(kb, kb->page >= P_SYM ? P_LOWER : P_SYM); break;
	case K_LEFT:      lv_textarea_cursor_left(kb->ta); break;
	case K_RIGHT:     lv_textarea_cursor_right(kb->ta); break;
	case K_SPACE:     type(kb, " "); break;
	case K_ENTER:     type(kb, "\n"); break;
	case K_OK:
		if (kb->cfg.multiline)
			type(kb, "\n");	/* the editor's: a new line (F1 saves) */
		else
			done(kb);
		break;
	}
}

/* The key in the next row (dir +1 down, -1 up, round) nearest in x */
static void vertical(struct ui_kb *kb, int dir)
{
	lv_area_t a;
	int32_t mid, best = LV_COORD_MAX;
	int r = (kb->row + dir + ROWS) % ROWS, c = 0;

	lv_obj_get_coords(kb->key[kb->row][kb->col], &a);
	mid = (a.x1 + a.x2) / 2;
	for (int i = 0; i < kb->count[r]; i++) {
		lv_area_t b;
		int32_t d;

		lv_obj_get_coords(kb->key[r][i], &b);
		d = LV_ABS((b.x1 + b.x2) / 2 - mid);
		if (d < best) {
			best = d;
			c = i;
		}
	}
	kb->row = r;
	kb->col = c;
}

static void move(struct ui_kb *kb, enum gp_button b)
{
	switch (b) {
	case GP_LEFT:  kb->col = (kb->col + kb->count[kb->row] - 1) % kb->count[kb->row]; break;
	case GP_RIGHT: kb->col = (kb->col + 1) % kb->count[kb->row]; break;
	case GP_UP:    vertical(kb, -1); break;
	case GP_DOWN:  vertical(kb, 1); break;
	default:       return;
	}
	focus_draw(kb);
	LOGD("kb", "key %d/%d %s", kb->row, kb->col, lv_label_get_text(kb->label[kb->row][kb->col]));
}

/* US layout: the character of a key of a USB keyboard, shifted or not; 0 none */
static char key_char(int code, bool shift)
{
	static const char *const plain =
		"\0\0" "1234567890-=" "\0\0" "qwertyuiop[]" "\0\0" "asdfghjkl;'`" "\0\\" "zxcvbnm,./";
	static const char *const shifted =
		"\0\0" "!@#$%^&*()_+" "\0\0" "QWERTYUIOP{}" "\0\0" "ASDFGHJKL:\"~" "\0|" "ZXCVBNM<>?";

	if (code == KEY_SPACE)
		return ' ';
	if (code < 0 || code > KEY_SLASH)
		return 0;
	return (shift ? shifted : plain)[code];
}

static void usb_key(struct ui_kb *kb, const struct gp_event *ev)
{
	char s[2] = "";

	if (ev->code == KEY_LEFTSHIFT || ev->code == KEY_RIGHTSHIFT) {
		kb->shift = ev->pressed;
		return;
	}
	if (ev->code == KEY_LEFTCTRL || ev->code == KEY_RIGHTCTRL) {
		kb->ctrl = ev->pressed;
		return;
	}
	if (!ev->pressed || kb->ctrl)
		return;
	switch (ev->code) {
	case KEY_ESC:       cancel(kb); return;
	case KEY_ENTER:
	case KEY_KPENTER:
		if (kb->cfg.multiline)
			type(kb, "\n");
		else
			done(kb);
		return;
	case KEY_BACKSPACE: erase(kb); return;
	case KEY_DELETE:    lv_textarea_delete_char_forward(kb->ta); return;
	case KEY_LEFT:      lv_textarea_cursor_left(kb->ta); return;
	case KEY_RIGHT:     lv_textarea_cursor_right(kb->ta); return;
	case KEY_HOME:      lv_textarea_set_cursor_pos(kb->ta, 0); return;
	case KEY_END:       lv_textarea_set_cursor_pos(kb->ta, LV_TEXTAREA_CURSOR_LAST); return;
	default:            break;
	}
	s[0] = key_char(ev->code, kb->shift);
	if (s[0])
		type(kb, s);
}

bool ui_kb_input(struct ui_kb *kb, const struct gp_event *ev)
{
	enum gp_button b = (enum gp_button)ev->code;

	if (ev->type == GP_EV_KEY) {
		usb_key(kb, ev);
		return true;
	}
	if (ev->type != GP_EV_BUTTON || !ev->pressed)
		return false;
	switch (b) {
	case GP_UP:
	case GP_DOWN:
	case GP_LEFT:
	case GP_RIGHT:
		move(kb, b);
		return true;
	case GP_A:
		if (!ev->repeat || key_of(kb, kb->row, kb->col)->sp == K_BACKSPACE)
			press(kb);
		return true;
	case GP_X:
		erase(kb);	/* held: erases on */
		return true;
	case GP_Y:
		if (!ev->repeat)
			page_set(kb, kb->page == P_LOWER ? P_UPPER : kb->page == P_UPPER ? P_SYM : P_LOWER);
		return true;
	case GP_L1:
	case GP_R1:
		(b == GP_L1 ? lv_textarea_cursor_left : lv_textarea_cursor_right)(kb->ta);
		return true;
	case GP_F1:
	case GP_START:
		if (!ev->repeat)
			done(kb);
		return true;
	case GP_B:
		if (!ev->repeat)
			cancel(kb);
		return true;
	default:
		return false;
	}
}
