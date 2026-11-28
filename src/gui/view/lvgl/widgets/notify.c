/*
 * The one notification (invariant 8 of ARCHITECTURE.md "Сетка экранов"):
 * everything that pops up says it on one plate, in one place, the same
 * over a game: under the status bar in the middle of the top, two cells
 * high, as wide as what it says but never wider than 20 cells (inside the
 * body's margins), opaque in the dialogs' colour with a 1 px frame, an icon
 * in the icon slot of the grid, the text in the main colour (white on
 * UI_COLOR_BG: 17.8:1).
 *
 * Three kinds:
 *   a message   an icon and the text. The application's own words are
 *               never cut (B-2's review 3): one line in the middle font,
 *               else up to two lines in the small one ("\n" in the text
 *               breaks it there); a text that does not fit even so is a
 *               fault of the text ("ui-check: a notification cut"). A name
 *               of somebody else's (a network, a device, a file, a path)
 *               goes where the text says "%s", else on a line under it,
 *               and it is the only thing ever shortened: in its middle,
 *               "abc…xyz", until the whole fits in two lines
 *   a level     the volume: the output's icon (the loudspeaker as the
 *               status bar draws it, headphones, Bluetooth), a bar, the number
 *   a hold      a key held (the power menu): an icon, a line, a bar that
 *               fills until it acts
 * One at a time. A level or a hold comes at once: the same kind again
 * changes the plate in place (the volume key held), a message shown is put
 * back at the head of the queue and comes again after it. Messages wait
 * in turn (QUEUE_MAX, the oldest dropped); one the same as the one shown
 * or waiting is not said twice. While the on-screen keyboard is open
 * (ui_note_keyboard()) messages wait (a plate would cover the field): one
 * shown goes back to the queue, they come once it closes; a level and a
 * hold come as ever (the player pressed for them). ui_note_drop(): a
 * message taken back (shown or waiting), as "X again: forget ..." when
 * what it asks about is gone.
 *
 * The game's hint (the controls when a game starts) is not a notification:
 * a card of several lines at the bottom, with the same look.
 *
 * BARE_APP_UI_CHECK=1: a plate outside the body's margins, or a text cut,
 * is said ("ui-check: a notification ..."); every plate shown is logged at
 * the debug level ("note: ...") for the tests.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"

#define MSG_MS 2500
#define LEVEL_MS 1500
#define QUEUE_MAX 4
#define WIDTH_CELLS 20
#define CARD_MS 2500
#define NAME_MIN 4		/* a name shortened keeps at least so many characters */
#define NOTE_BORDER lv_color_hex(0x3d4451)

enum note_kind { NOTE_NONE, NOTE_MSG, NOTE_LEVEL, NOTE_HOLD };

struct note {
	enum note_kind kind;
	enum ui_note_tone tone;
	char symbol[8];
	char text[320];		/* the application's words, "%s" where the name goes */
	char name[256];		/* somebody else's, "" none */
	int ms;
	int percent;		/* level */
	int sink;		/* level: enum audio_sink */
};

static struct {
	struct note cur;
	lv_obj_t *box, *icon, *bar, *value;
	lv_timer_t *timer;
	struct note queue[QUEUE_MAX];
	int queued;
	int keyboards;		/* open: messages wait */
	lv_obj_t *card;
	lv_timer_t *card_timer;
	int check;	/* BARE_APP_UI_CHECK: -1 not read yet */
} n = { .check = -1 };

static bool checking(void)
{
	if (n.check < 0)
		n.check = getenv("BARE_APP_UI_CHECK") && *getenv("BARE_APP_UI_CHECK") == '1';
	return n.check;
}

static int32_t max_width(void)
{
	lv_area_t a;
	int32_t body;

	ui_body_area(&a);
	body = lv_area_get_width(&a);
	return LV_MIN(WIDTH_CELLS * ui_cell(), body);
}

static lv_color_t tone_color(enum ui_note_tone t)
{
	return t == UI_NOTE_WARN ? UI_COLOR_WARN : t == UI_NOTE_OK ? UI_COLOR_ACCENT : lv_color_white();
}

static int32_t text_w(const char *text, const lv_font_t *font)
{
	lv_point_t size;

	lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	return size.x;
}

/* Lines text takes in w pixels of font (wrapped at words, "\n" too) */
static int lines_in(const char *text, const lv_font_t *font, int32_t w)
{
	lv_point_t size;
	int32_t lh = lv_font_get_line_height(font);

	lv_text_get_size(&size, text, font, 0, 0, w, LV_TEXT_FLAG_NONE);
	return (int)((size.y + lh / 2) / lh);
}

/* UTF-8 characters of s */
static int chars(const char *s)
{
	int c = 0;

	for (; *s; s++)
		c += ((unsigned char)*s & 0xc0) != 0x80;
	return c;
}

/* Byte offset of character k of s */
static size_t at_char(const char *s, int k)
{
	size_t i = 0;

	for (; s[i] && k > 0; k--)
		do
			i++;
		while (s[i] && ((unsigned char)s[i] & 0xc0) == 0x80);
	return i;
}

/* The name as shown: keep < 0 whole, else that many of its characters,
 * half from its start and half from its end around "…" */
static void shorten(char *out, size_t size, const char *name, int keep)
{
	int all = chars(name);
	size_t head, tail;

	if (keep < 0 || keep >= all) {
		snprintf(out, size, "%s", name);
		return;
	}
	head = at_char(name, (keep + 1) / 2);
	tail = at_char(name, all - keep / 2);
	snprintf(out, size, "%.*s\xe2\x80\xa6%s", (int)head, name, name + tail);
}

/* The text with the name (shortened to keep characters, < 0 whole) in it:
 * where it says "%s", else on a line of its own under it */
static void compose(char *out, size_t size, const struct note *m, int keep)
{
	char nm[sizeof(m->name) + 4];
	const char *slot = strstr(m->text, "%s");

	if (!m->name[0]) {
		snprintf(out, size, "%s", m->text);
		return;
	}
	shorten(nm, sizeof(nm), m->name, keep);
	if (slot)
		snprintf(out, size, "%.*s%s%s", (int)(slot - m->text), m->text, nm, slot + 2);
	else
		snprintf(out, size, "%s\n%s", m->text, nm);
}

/* The message's text as it is shown in room: its font, its lines (1, 2;
 * 3 = it did not fit even with the name at its shortest), the text */
struct laid {
	const lv_font_t *font;
	int lines;
	int32_t w;
	char text[sizeof(((struct note *)0)->text) + sizeof(((struct note *)0)->name) + 8];
};

static void lay_out(const struct note *m, int32_t room, struct laid *l)
{
	int lo, hi;

	compose(l->text, sizeof(l->text), m, -1);
	if (!strchr(l->text, '\n') && text_w(l->text, UI_FONT_MID) <= room) {
		l->font = UI_FONT_MID;
		l->lines = 1;
		l->w = text_w(l->text, UI_FONT_MID);
		return;
	}
	l->font = UI_FONT_SMALL;
	if (lines_in(l->text, l->font, room) > 2 && m->name[0]) {
		/* the name shorter, in its middle: the most of it that fits */
		lo = NAME_MIN;
		hi = chars(m->name) - 1;
		compose(l->text, sizeof(l->text), m, lo);
		if (lines_in(l->text, l->font, room) <= 2) {
			while (lo < hi) {
				int mid = (lo + hi + 1) / 2;

				compose(l->text, sizeof(l->text), m, mid);
				if (lines_in(l->text, l->font, room) <= 2)
					lo = mid;
				else
					hi = mid - 1;
			}
			compose(l->text, sizeof(l->text), m, lo);
		}
	}
	l->lines = lines_in(l->text, l->font, room);
	if (l->lines == 1) {
		l->w = text_w(l->text, l->font);
		return;
	}
	/* two lines as even as they go: the narrowest width that keeps them two */
	lo = room / 2;
	hi = room;
	if (l->lines == 2)
		while (lo < hi) {
			int32_t mid = (lo + hi) / 2;

			if (lines_in(l->text, l->font, mid) <= 2)
				hi = mid;
			else
				lo = mid + 1;
		}
	l->w = l->lines == 2 ? hi : room;
	if (l->lines > 2)
		l->lines = 3;
}

/* The message's label in the room left */
static lv_obj_t *message(lv_obj_t *parent, const struct note *m, int32_t room)
{
	lv_obj_t *label = lv_label_create(parent);
	struct laid l;
	int32_t lh;

	lay_out(m, room, &l);
	lh = lv_font_get_line_height(l.font);
	lv_obj_set_style_text_font(label, l.font, 0);
	lv_obj_set_style_text_color(label, lv_color_white(), 0);
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
	lv_label_set_long_mode(label, l.lines > 2 ? LV_LABEL_LONG_MODE_DOTS : LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_size(label, l.w, LV_MIN(l.lines, 2) * lh);
	lv_label_set_text(label, l.text);
	if (l.lines > 2 && checking())
		LOGW("ui-check", "screen %d: a notification cut (more than two lines of %d px): \"%s\"",
		     screens_shown(), (int)room, l.text);
	for (char *c = l.text; *c; c++)
		if (*c == '\n')
			*c = '/';
	LOGI("note", "message: %s%s", l.text, l.font == UI_FONT_MID ? "" : l.lines == 1 ? " [small]" : " [small, 2]");
	return label;
}

/* A line of a hold (the application's: never cut) */
static lv_obj_t *line(lv_obj_t *parent, const char *text, int32_t room)
{
	lv_obj_t *l = lv_label_create(parent);
	const lv_font_t *font = UI_FONT_MID;
	int32_t w = text_w(text, font);

	if (w > room) {
		font = UI_FONT_SMALL;
		w = text_w(text, font);
	}
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, lv_color_white(), 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_size(l, LV_MIN(w, room), lv_font_get_line_height(font));
	lv_label_set_text(l, text);
	if (w > room && checking())
		LOGW("ui-check", "screen %d: a notification cut (%d px of %d): \"%s\"", screens_shown(), (int)w,
		     (int)room, text);
	return l;
}

static void box_delete(void)
{
	if (n.timer)
		lv_timer_delete(n.timer);
	n.timer = NULL;
	if (n.box)
		lv_obj_delete(n.box);
	n.box = n.icon = n.bar = n.value = NULL;
	n.cur.kind = NOTE_NONE;
}

static void show_next(void);

static void on_timer(lv_timer_t *t)
{
	(void)t;
	box_delete();
	show_next();
}

/* The plate's frame, empty, in its place */
static lv_obj_t *frame(void)
{
	lv_obj_t *b = lv_obj_create(lv_layer_top());

	lv_obj_remove_style_all(b);
	lv_obj_set_style_bg_color(b, UI_COLOR_BG, 0);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(b, 1, 0);
	lv_obj_set_style_border_color(b, NOTE_BORDER, 0);
	lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(b, ui_px(8), 0);
	lv_obj_set_style_pad_hor(b, ui_cell() / 2, 0);
	lv_obj_set_style_pad_ver(b, 0, 0);
	lv_obj_set_style_pad_column(b, ui_icon_gap(), 0);
	lv_obj_set_style_text_color(b, lv_color_white(), 0);
	lv_obj_set_size(b, LV_SIZE_CONTENT, 2 * ui_cell());
	lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scrollable(b, false);
	lv_obj_set_clickable(b, false);
	return b;
}

/* Room for what follows the icon */
static int32_t room_after_icon(void)
{
	return max_width() - 2 * (ui_cell() / 2) - 2 - ui_icon_slot_w(UI_FONT_MID) - ui_icon_gap();
}

static void place(void)
{
	lv_area_t a, body;

	lv_obj_align(n.box, LV_ALIGN_TOP_MID, 0, ui_header_h() + ui_px(4));
	lv_obj_update_layout(n.box);
	if (!checking())
		return;
	lv_obj_get_coords(n.box, &a);
	ui_body_area(&body);
	if (a.x1 < body.x1 || a.x2 > body.x2 || lv_area_get_height(&a) != 2 * ui_cell() ||
	    a.y1 < ui_header_h())
		LOGW("ui-check", "screen %d: a notification out of the grid (%d,%d %dx%d)", screens_shown(),
		     (int)a.x1, (int)a.y1, (int)lv_area_get_width(&a), (int)lv_area_get_height(&a));
}

static const char *sink_symbol(int sink)
{
	return sink == AUDIO_SINK_HEADPHONES ? UI_SYMBOL_HEADPHONES : sink == AUDIO_SINK_BT ? LV_SYMBOL_BLUETOOTH
											 : NULL;
}

/* The level's icon, bar and number for cur (made or changed in place) */
static void level_set(void)
{
	char num[8];

	if (n.icon && lv_obj_get_user_data(n.box) != (void *)(intptr_t)(n.cur.sink + 1)) {
		lv_obj_delete(n.icon);
		n.icon = NULL;
	}
	if (!n.icon) {
		/* the loudspeaker drawn as the status bar's; the others' glyphs */
		if (sink_symbol(n.cur.sink))
			n.icon = ui_icon_slot_create(n.box, UI_FONT_MID, sink_symbol(n.cur.sink));
		else
			n.icon = ui_volume_icon_create(n.box, UI_FONT_MID);
		lv_obj_move_to_index(n.icon, 0);
		lv_obj_set_user_data(n.box, (void *)(intptr_t)(n.cur.sink + 1));
	}
	if (sink_symbol(n.cur.sink))
		lv_obj_set_style_text_color(n.icon, n.cur.percent ? lv_color_white() : UI_COLOR_DIM, 0);
	else
		ui_volume_icon_set(n.icon, n.cur.percent);
	lv_bar_set_value(n.bar, n.cur.percent, LV_ANIM_OFF);
	lv_snprintf(num, sizeof(num), "%d", n.cur.percent);
	ui_set_text(n.value, num);
	LOGI("note", "level %d sink %d", n.cur.percent, n.cur.sink);
}

static void bar_style(lv_obj_t *bar)
{
	lv_obj_set_style_bg_color(bar, UI_COLOR_LINE, LV_PART_MAIN);
	lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_bg_color(bar, UI_COLOR_ACCENT, LV_PART_INDICATOR);
	lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
	lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
}

static void show(const struct note *what)
{
	int32_t room = room_after_icon();

	box_delete();
	n.cur = *what;
	n.box = frame();
	switch (n.cur.kind) {
	case NOTE_LEVEL:
		n.bar = lv_bar_create(n.box);
		bar_style(n.bar);
		lv_bar_set_range(n.bar, 0, 100);
		lv_obj_set_size(n.bar, 7 * ui_cell(), ui_px(8));
		n.value = lv_label_create(n.box);
		lv_obj_set_style_text_font(n.value, UI_FONT_MID, 0);
		lv_obj_set_style_text_align(n.value, LV_TEXT_ALIGN_RIGHT, 0);
		lv_obj_set_width(n.value, text_w("100", UI_FONT_MID));	/* nothing moves */
		lv_label_set_text(n.value, "");
		level_set();
		break;
	case NOTE_HOLD: {
		int32_t bar_w = 5 * ui_cell();

		n.icon = ui_icon_slot_create(n.box, UI_FONT_MID, n.cur.symbol);
		line(n.box, n.cur.text, room - bar_w - ui_icon_gap());
		n.bar = lv_bar_create(n.box);
		bar_style(n.bar);
		lv_obj_set_size(n.bar, bar_w, ui_px(8));
		lv_obj_set_style_anim_duration(n.bar, n.cur.ms, 0);
		lv_bar_set_value(n.bar, 100, LV_ANIM_ON);
		LOGD("note", "hold: %s", n.cur.text);
		break;
	}
	default:
		n.icon = ui_icon_slot_create(n.box, UI_FONT_MID, n.cur.symbol);
		lv_obj_set_style_text_color(n.icon, tone_color(n.cur.tone), 0);
		message(n.box, &n.cur, room);
		break;
	}
	place();
	if (n.cur.kind != NOTE_HOLD) {
		n.timer = lv_timer_create(on_timer, (uint32_t)n.cur.ms, NULL);
		lv_timer_set_repeat_count(n.timer, 1);
		lv_timer_set_auto_delete(n.timer, false);
	}
}

static void show_next(void)
{
	struct note next;

	if (!n.queued || n.keyboards)
		return;
	next = n.queue[0];
	memmove(n.queue, n.queue + 1, (size_t)(n.queued - 1) * sizeof(n.queue[0]));
	n.queued--;
	show(&next);
}

/* A message shown goes back to the head of the queue (a level or a hold
 * comes in front of it, the keyboard opens) */
static void put_back(void)
{
	if (n.cur.kind != NOTE_MSG)
		return;
	if (n.queued == QUEUE_MAX)
		n.queued--;
	memmove(n.queue + 1, n.queue, (size_t)n.queued * sizeof(n.queue[0]));
	n.queue[0] = n.cur;
	n.queued++;
}

static bool same(const struct note *a, const struct note *b)
{
	return a->kind == b->kind && !strcmp(a->text, b->text) && !strcmp(a->name, b->name);
}

void ui_note_ex(const char *symbol, enum ui_note_tone tone, const char *text, const char *name, int ms)
{
	struct note m = { .kind = NOTE_MSG, .tone = tone, .ms = ms > 0 ? ms : MSG_MS };

	lv_snprintf(m.symbol, sizeof(m.symbol), "%s", symbol ? symbol : LV_SYMBOL_BELL);
	lv_snprintf(m.text, sizeof(m.text), "%s", text ? text : "");
	lv_snprintf(m.name, sizeof(m.name), "%s", name ? name : "");
	if (n.cur.kind == NOTE_MSG && same(&n.cur, &m)) {
		lv_timer_reset(n.timer);	/* said again: for its time again */
		return;
	}
	for (int i = 0; i < n.queued; i++)
		if (same(&n.queue[i], &m))
			return;
	if (n.cur.kind == NOTE_NONE && !n.keyboards) {
		show(&m);
		return;
	}
	if (n.keyboards)
		LOGD("note", "waits for the keyboard: %s", m.text);
	if (n.queued == QUEUE_MAX) {
		memmove(n.queue, n.queue + 1, (QUEUE_MAX - 1) * sizeof(n.queue[0]));
		n.queued--;
	}
	n.queue[n.queued++] = m;
}

void ui_note(const char *symbol, enum ui_note_tone tone, const char *text)
{
	ui_note_ex(symbol, tone, text, NULL, 0);
}

void ui_note_drop(const char *text, const char *name)
{
	struct note m = { .kind = NOTE_MSG };

	lv_snprintf(m.text, sizeof(m.text), "%s", text ? text : "");
	lv_snprintf(m.name, sizeof(m.name), "%s", name ? name : "");
	for (int i = 0; i < n.queued; i++)
		if (same(&n.queue[i], &m)) {
			memmove(n.queue + i, n.queue + i + 1, (size_t)(n.queued - i - 1) * sizeof(n.queue[0]));
			n.queued--;
			i--;
		}
	if (n.cur.kind == NOTE_MSG && same(&n.cur, &m)) {
		LOGD("note", "taken back: %s", m.text);
		box_delete();
		show_next();
	}
}

void ui_note_keyboard(bool open)
{
	if (open) {
		if (!n.keyboards++ && n.cur.kind == NOTE_MSG) {
			put_back();
			box_delete();
		}
		return;
	}
	if (n.keyboards && !--n.keyboards && n.cur.kind == NOTE_NONE)
		show_next();
}

void ui_note_volume(int percent, enum audio_sink sink)
{
	struct note m = { .kind = NOTE_LEVEL, .ms = LEVEL_MS, .percent = LV_CLAMP(0, percent, 100),
			  .sink = sink < AUDIO_SINK_COUNT ? (int)sink : AUDIO_SINK_SPEAKER };

	if (n.cur.kind == NOTE_LEVEL) {
		n.cur.percent = m.percent;
		n.cur.sink = m.sink;
		level_set();
		lv_obj_update_layout(n.box);
		lv_timer_reset(n.timer);
		return;
	}
	put_back();
	show(&m);
}

void ui_note_hold(const char *symbol, const char *text, int ms)
{
	struct note m = { .kind = NOTE_HOLD, .ms = ms };

	if (ms <= 0) {
		if (n.cur.kind == NOTE_HOLD) {
			box_delete();
			show_next();
		}
		return;
	}
	lv_snprintf(m.symbol, sizeof(m.symbol), "%s", symbol);
	lv_snprintf(m.text, sizeof(m.text), "%s", text);
	put_back();
	show(&m);
}

/* ---- the game's hint: a card at the bottom ------------------------------- */

static void card_delete(void)
{
	if (n.card_timer)
		lv_timer_delete(n.card_timer);
	n.card_timer = NULL;
	if (n.card)
		lv_obj_delete(n.card);
	n.card = NULL;
}

static void on_card_timer(lv_timer_t *t)
{
	(void)t;
	card_delete();
}

void ui_note_card(const char *text)
{
	int32_t max = lv_obj_get_width(lv_layer_top()) - 2 * ui_margin(), pad = ui_cell() / 2;

	card_delete();
	n.card = lv_label_create(lv_layer_top());
	lv_obj_set_style_bg_color(n.card, UI_COLOR_BG, 0);
	lv_obj_set_style_bg_opa(n.card, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(n.card, 1, 0);
	lv_obj_set_style_border_color(n.card, NOTE_BORDER, 0);
	lv_obj_set_style_radius(n.card, ui_px(8), 0);
	lv_obj_set_style_pad_hor(n.card, pad, 0);
	lv_obj_set_style_pad_ver(n.card, ui_px(8), 0);
	lv_obj_set_style_text_color(n.card, lv_color_white(), 0);
	lv_obj_set_style_text_font(n.card, UI_FONT_MID, 0);
	lv_obj_set_style_text_align(n.card, LV_TEXT_ALIGN_CENTER, 0);
	/* a long one in lines within the margins: the width set, so that the
	 * height is the lines' */
	if (text_w(text, UI_FONT_MID) + 2 * pad + 2 > max)
		lv_obj_set_width(n.card, max);
	lv_label_set_text(n.card, text);
	lv_obj_align(n.card, LV_ALIGN_BOTTOM_MID, 0, -footer_height());
	n.card_timer = lv_timer_create(on_card_timer, CARD_MS, NULL);
	lv_timer_set_repeat_count(n.card_timer, 1);
	lv_timer_set_auto_delete(n.card_timer, false);
	LOGD("note", "card: %s", text);
}

void ui_note_deinit(void)
{
	/* the objects go with LVGL: the timers too, after this */
	box_delete();
	card_delete();
	n.queued = 0;
	n.keyboards = 0;
}
