/*
 * Lists: rows one under the other in a window (ARCHITECTURE.md, "Сетка
 * экранов", invariants 1 and 2).
 *
 * A list (ui_list()) shows whole rows only. Its window of rows is inside
 * its border: it starts at a pixel of the content (struct win: a row's or a
 * caption's top, or where the row stepped down to is flush with the
 * window's bottom), and a row may reach into the list's padding above and
 * under the content when it would be lost whole otherwise (whole_at());
 * rows of any height count as they are. A row not seen whole is not drawn
 * (opa 0: the layout stays), a row seen whole always is: under the last row
 * there is never the room the next one needs. The focus brings its row in
 * whole, moving as little as it can towards the step (choose(): round 3 and
 * its review, a step down puts the row flush with the bottom, a step up its
 * caption at the top); a step onto the first or the last row to focus is a
 * step as any other (round 4, the user's recording of Settings > System).
 * The rows past the last one to focus (the information at the end: the
 * device) come with the next presses of Down, a row each, the focus staying
 * (ui_list_arrow(), from port_input_key(): one place for every list, the
 * sticks come as the same arrows); with them all seen, Down does what it
 * did (round to the first, or nothing). The same above the first one with
 * Up. Not a step (the screen opened, the focus round from the last row to
 * the first or back, a row put by the screen): the first row comes with
 * the list's start, the last with its end. A list whose rows are whole half rows
 * (ui_row_h(), a caption ui_caption_h()) has a window of whole half rows:
 * a step moves it by a row, by a caption and its row onto a group, and
 * leaves at most half a row empty at the top, nothing under the row. A list that some
 * rows are out of has a thin bar at its right: where the window is in the
 * rows and how much of them it shows. The bar goes into the list's right
 * padding when there is room (a menu's box), else just right of it (into
 * the screen's margin), or where ui_list_bar_at() puts it.
 *
 * The rows are the list's children; a child marked ui_list_section() (a
 * part of the screen built again by itself: memcal's, update's) gives its
 * own children as rows instead. Hidden children are not rows.
 *
 * Everything is done when LVGL has laid out (LV_EVENT_UPDATE_LAYOUT_COMPLETED
 * of the display, before it draws): a row that grew, came or went, a focus
 * moved by a key or by a screen, all end there.
 *
 * A text that scrolls (ui_list_text()) gets only the bar. A list the
 * screen draws itself, a row per line it keeps (the file manager's panels:
 * ui_list_bar()), the bar for what it says.
 *
 * BARE_APP_UI_CHECK=1 (tests/ui_lists.py): after every key each list on
 * the screen is measured in its window of rows (ui_list_check()): a row
 * drawn that is not inside it whole, a row inside it whole not drawn, room
 * under the last row drawn that the next one would fit in, a row the list
 * never shows whatever has the focus (reachable()), the window moved for a
 * row seen whole or further than a step needs (check_step(): the first and
 * the last row too), a press past the last row (the first) that went round
 * or moved the window by other than the next row past it (check_end()), a bar missing or shown
 * for nothing, a scrolling container that is not a list (ui_list_exempt():
 * the library's tiles) is logged as "ui-check: ...". So is every text, on
 * the screen and over it (rows, headers, the footer, the hint line, the
 * notifications, the dialogs), drawn in less room than it needs without
 * its dots: cut by height (a wrapped label one line high), by width (one
 * that clips), or sticking out of what holds it (B-1's review: a value cut
 * to its first line).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"
/* a label's recolor flag: LVGL's private API */
#include "src/misc/lv_text_private.h"
#include "src/widgets/label/lv_label_private.h"

#define TAG "ui-check"
#define LISTS_MAX 32
#define ROWS_MAX 256
#define BAR_W_PX 3		/* the bar's width, ui_px() */
#define BAR_GAP_PX 4		/* from the list's edge */
#define BAR_MIN_PX 12		/* the shortest thumb */
#define MARKS_MAX 128

enum mode { M_ROWS, M_TEXT, M_VIRTUAL };

struct list {
	lv_obj_t *obj;
	enum mode mode;
	/* the bar as fit() left it: shown, the track and the thumb (screen
	 * coordinates, made when drawn from the offsets) */
	bool bar;
	int32_t first, shown, total;	/* the thumb as parts of the whole */
	int32_t pad;			/* added under the rows: the last start reachable */
	int32_t bar_at;			/* >0: the bar's middle this far right of the list (ui_list_bar_at()) */
	lv_area_t track;		/* M_VIRTUAL: relative to obj's coords */
	/* a list whose screen shows its own row picked (ui_list_show() of a
	 * row out of the focus's group): that row, compared only */
	bool own;
	lv_obj_t *target;
	/* the check (BARE_APP_UI_CHECK): the window's start, the row in focus
	 * and the rows' count when it last measured, seen_n 0 never; a step of
	 * ui_list_step() (dir, from); M_VIRTUAL: the cursor */
	int32_t seen_s;
	int seen_n;
	uint32_t seen_sig;		/* the rows (their objects in order) then */
	lv_obj_t *seen_focus;
	int stepped;
	int32_t step_from;
	int cursor, seen_cursor, seen_first;
	/* the row in focus when it was last fitted (compared, never read) and
	 * the arrow whose step it took (key_seq): a step or not (choose()) */
	lv_obj_t *fit_focus;
	unsigned fit_seq;
};

static struct list lists[LISTS_MAX];
static bool check_on;
/* The arrow last pressed (ui_list_arrow(): +1 down, -1 up, 0 another key)
 * and its count; arrow_now: of the key being handled (the check's), 0
 * after it; arrow_skip: a focus that takes the arrows itself */
static int key_dir, arrow_now;
static unsigned key_seq;
static bool arrow_skip;

/* The sections of lists and what is not a list */
enum mark { MARK_NONE, MARK_SECTION, MARK_EXEMPT, MARK_CAPTION };
static struct {
	lv_obj_t *obj;
	enum mark mark;
} marks[MARKS_MAX];

static enum mark mark_of(const lv_obj_t *obj)
{
	for (int i = 0; i < MARKS_MAX; i++)
		if (marks[i].obj == obj)
			return marks[i].mark;
	return MARK_NONE;
}

static void on_mark_delete(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target_obj(e);

	for (int i = 0; i < MARKS_MAX; i++)
		if (marks[i].obj == obj)
			marks[i].obj = NULL;
}

static void mark(lv_obj_t *obj, enum mark m)
{
	for (int i = 0; i < MARKS_MAX; i++)
		if (!marks[i].obj) {
			marks[i].obj = obj;
			marks[i].mark = m;
			lv_obj_add_event_cb(obj, on_mark_delete, LV_EVENT_DELETE, NULL);
			return;
		}
	LOGW(TAG, "more than %d marks", MARKS_MAX);
}

/* Objects that draw texts themselves (the controls' drawing): their texts
 * for the check, as the labels of LVGL are (ui_list_texts()) */
#define DRAWERS_MAX 4
typedef void (*texts_fn)(lv_obj_t *obj, void (*each)(lv_obj_t *obj, const lv_area_t *room, const char *text,
						      const lv_font_t *font, bool wrap));
static struct {
	lv_obj_t *obj;
	texts_fn fn;
} drawers[DRAWERS_MAX];

static void on_drawer_delete(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target_obj(e);

	for (int i = 0; i < DRAWERS_MAX; i++)
		if (drawers[i].obj == obj)
			drawers[i].obj = NULL;
}

void ui_list_texts(lv_obj_t *obj, texts_fn fn)
{
	for (int i = 0; i < DRAWERS_MAX; i++)
		if (!drawers[i].obj) {
			drawers[i].obj = obj;
			drawers[i].fn = fn;
			lv_obj_add_event_cb(obj, on_drawer_delete, LV_EVENT_DELETE, NULL);
			return;
		}
	LOGW(TAG, "more than %d objects drawing texts", DRAWERS_MAX);
}

static struct list *find(const lv_obj_t *obj)
{
	for (int i = 0; i < LISTS_MAX; i++)
		if (lists[i].obj && lists[i].obj == obj)
			return &lists[i];
	return NULL;
}

/* ---- rows ------------------------------------------------------------------ */

struct row {
	lv_obj_t *obj;
	int32_t t, b;		/* top and bottom (exclusive) in the list's content */
	bool item;		/* a row to step to (the focus's, or the screen's own: ui_list_show()) */
	bool caption;		/* a group's caption, information (ui_list_caption()): goes with the row under it */
};

/*
 * The window of rows. The rows are laid out in the list's content (inside
 * its border and padding); the window starts at s, a pixel of the content
 * (round 3's review: a row's top or a caption's, or wherever puts the row
 * stepped down to flush with its bottom), and is h high: the content's
 * height, or on a list of the grid (every row a whole number of half rows:
 * ui_caption_h()) the whole half rows of it, so that a step down leaves at
 * most half a row at the top and nothing under the row. A row may reach
 * into the padding above and under it, inside the border (at the start: a
 * row that would be lost for a few pixels of padding is shown). pt, pb: the
 * paddings (pb without what pad_under() put under the rows).
 */
struct win {
	int32_t h, pt, pb, unit;
	int32_t full;		/* the content's height (h: of whole half rows on the grid) */
	int n;
	struct row *rows;
};

static uint32_t sig_of(const struct row *rows, int n);
static bool one_step(const struct win *w, int p, int f);
static const char *name_of(lv_obj_t *obj);

/* Row i seen whole from start s */
static bool whole_at(const struct win *w, int i, int32_t s)
{
	return w->rows[i].t >= s - w->pt && w->rows[i].b <= s + w->h + w->pb;
}

/* A row taller than the window: its top is shown */
static bool too_tall(const struct win *w, int i)
{
	return w->rows[i].b - w->rows[i].t > w->h + w->pt + w->pb;
}

/* The last start: the last row flush with the window's bottom */
static int32_t smax_of(const struct win *w)
{
	return w->n ? LV_MAX(w->rows[w->n - 1].b - w->h, 0) : 0;
}

static bool focusable(lv_obj_t *obj, int depth)
{
	uint32_t n;

	if (lv_obj_get_group(obj))
		return true;
	if (depth >= 2)
		return false;
	n = lv_obj_get_child_count(obj);
	for (uint32_t i = 0; i < n; i++)
		if (focusable(lv_obj_get_child(obj, (int32_t)i), depth + 1))
			return true;
	return false;
}

static int collect(lv_obj_t *parent, int32_t y0, struct row *rows, int n)
{
	uint32_t count = lv_obj_get_child_count(parent);

	for (uint32_t i = 0; i < count && n < ROWS_MAX; i++) {
		lv_obj_t *c = lv_obj_get_child(parent, (int32_t)i);
		lv_area_t a;

		if (lv_obj_is_hidden(c) || lv_obj_is_floating(c))
			continue;
		if (mark_of(c) == MARK_SECTION) {
			n = collect(c, y0, rows, n);
			continue;
		}
		lv_obj_get_coords(c, &a);
		rows[n].obj = c;
		rows[n].t = a.y1 - y0;
		rows[n].b = a.y2 + 1 - y0;
		rows[n].caption = mark_of(c) == MARK_CAPTION;
		rows[n].item = focusable(c, 0);
		n++;
	}
	return n;
}

/* The rows of a list in the order shown, in its content (scrolled to 0),
 * and its window. The items: the rows the focus goes to; on a list whose
 * screen shows its own row picked (ui_list_show() of a row out of the
 * focus's group: the input test's tune), every row but the captions */
static int rows_of(const struct list *l, struct row *rows, struct win *w)
{
	lv_obj_t *obj = l->obj;
	lv_area_t a;
	int32_t bw = lv_obj_get_style_border_width(obj, 0), unit = ui_caption_h();

	lv_obj_get_coords(obj, &a);
	w->pt = lv_obj_get_style_pad_top(obj, 0);
	w->pb = lv_obj_get_style_pad_bottom(obj, 0) - l->pad;
	w->h = w->full = lv_area_get_height(&a) - 2 * bw - w->pt - w->pb;
	w->rows = rows;
	w->n = collect(obj, a.y1 + bw + w->pt - lv_obj_get_scroll_y(obj), rows, 0);
	for (int i = 0; i < w->n; i++) {
		if (l->own)
			rows[i].item = !rows[i].caption;
		if (unit <= 0 || (rows[i].b - rows[i].t) % unit)
			unit = 0;	/* not of the grid */
	}
	/* not of the grid, but rows all of one height (a menu's): whole rows */
	for (int i = 1; unit <= 0 && i < w->n && w->rows[i].b - w->rows[i].t == w->rows[0].b - w->rows[0].t; i++)
		if (i == w->n - 1)
			unit = w->rows[0].b - w->rows[0].t;
	w->unit = unit;
	/* only a list that scrolls (all its rows seen at once: a menu as high
	 * as its content would grow by the room put under them) */
	if (unit > 0 && w->h >= unit && w->n && w->rows[w->n - 1].b > w->h + w->pb)
		w->h -= w->h % unit;
	return w->n;
}

/* The row the object is in (-1: none of this list's) */
static int row_with(const struct row *rows, int n, lv_obj_t *obj)
{
	for (; obj; obj = lv_obj_get_parent(obj))
		for (int i = 0; i < n; i++)
			if (rows[i].obj == obj)
				return i;
	return -1;
}

/* The row that is the object itself, never read (it may be gone): -1 none */
static int row_is(const struct row *rows, int n, const lv_obj_t *obj)
{
	for (int i = 0; obj && i < n; i++)
		if (rows[i].obj == obj)
			return i;
	return -1;
}

static lv_obj_t *focus_now(void)
{
	lv_group_t *g = port_input_group();

	return g ? lv_group_get_focused(g) : NULL;
}

static void set_drawn(lv_obj_t *row, bool drawn)
{
	bool now = lv_obj_get_style_opa(row, 0) > LV_OPA_TRANSP;

	if (now == drawn)
		return;
	if (drawn)
		lv_obj_remove_local_style_prop(row, LV_STYLE_OPA, 0);
	else
		lv_obj_set_style_opa(row, LV_OPA_TRANSP, 0);
}

/* Row f's captions right above it (a group's caption: Wi-Fi's "Available",
 * Bluetooth's "Devices nearby", a stick's name; information about the row
 * under it: ui_list_caption()): the first of them, f if none. Another item
 * is never one (round 3's review: the input test's rows, out of the focus's
 * group, all counted as captions). */
static int caption_of(const struct win *w, int f)
{
	int top = f;

	while (top > 0 && w->rows[top - 1].caption && !w->rows[top - 1].item)
		top--;
	return top;
}

/* The items' first and last (-1: none) */
static void ends_of(const struct win *w, int *first, int *last)
{
	*first = *last = -1;
	for (int i = 0; i < w->n; i++)
		if (w->rows[i].item) {
			if (*first < 0)
				*first = i;
			*last = i;
		}
}

/*
 * Where the window starts (a pixel of the content) with row f to show
 * (-1: none), the window at s before (round 3, the user's recording and its
 * review: a step moves the focus by a row, the window only when the row is
 * not seen whole, and by as little as shows it; round 4: the ends too):
 *
 *   - row f seen whole where the window is: the window stays;
 *   - under the window (a step down): the row flush with the window's
 *     bottom (nothing under it; on a list of the grid at most half a row
 *     left at the top);
 *   - above it (a step up): its caption's top (or its own, if the two do
 *     not fit) at the window's top: a caption goes with its first row;
 *   - not a step (jump: the screen opened, the focus went round from the
 *     last row to the first or back, a row put by the screen): the first
 *     row to focus with the list's start, the last one with its end (as
 *     much under it as fits); a step onto them is a step as any other, the
 *     rows past them come a row a press (tail_next(), ui_list_arrow());
 *   - never past the last start; a row taller than the window: its top.
 */
static int32_t choose(const struct win *w, int32_t s, int f, bool jump)
{
	int32_t smax = smax_of(w);
	int first, last, top;

	s = LV_CLAMP(0, s, smax);
	if (f < 0 || f >= w->n)
		return s;
	if (too_tall(w, f))
		return LV_CLAMP(0, w->rows[f].t, smax);
	ends_of(w, &first, &last);
	if (jump && f == last)
		return LV_MIN(smax, w->rows[f].t);	/* the latest start showing it */
	if (jump && f == first && whole_at(w, f, 0))
		return 0;
	if (whole_at(w, f, s))
		return s;
	if (w->rows[f].t < s - w->pt) {
		top = caption_of(w, f);
		if (w->rows[f].b - w->rows[top].t > w->h)
			top = f;
		return LV_CLAMP(0, w->rows[top].t, smax);
	}
	return LV_CLAMP(0, w->rows[f].b - w->h, smax);
}

/*
 * The window one row further past row f (the last row to focus, dir +1;
 * the first, -1) (round 4): the first row under it not seen whole flush
 * with the window's bottom (above it: the last one not seen whole at the
 * top); s when there is none or row f would go out of sight.
 */
static int32_t tail_next(const struct win *w, int32_t s, int f, int dir)
{
	int32_t smax = smax_of(w), to = s;

	s = LV_CLAMP(0, s, smax);
	for (int j = f + dir; j >= 0 && j < w->n; j += dir)
		if (!whole_at(w, j, s)) {
			to = dir > 0 ? w->rows[j].b - w->h : w->rows[j].t;
			break;
		}
	to = LV_CLAMP(0, to, smax);
	return to != s && whole_at(w, f, to) ? to : s;
}

static void pad_under(struct list *l, int32_t pad)
{
	if (pad == l->pad)
		return;
	lv_obj_set_style_pad_bottom(l->obj, lv_obj_get_style_pad_bottom(l->obj, 0) - l->pad + pad, 0);
	l->pad = pad;
}

/* LVGL scrolls no further than the content's end at the content's
 * bottom: a window of whole half rows is shorter than the content, so the
 * last start (the last row at the window's bottom) needs the difference
 * under the rows (only when they do not all fit) */
static void pad_for(struct list *l, const struct win *w)
{
	pad_under(l, smax_of(w) > 0 ? w->full - w->h : 0);
}

static void scroll_to(struct list *l, const struct win *w, int32_t s)
{
	bool bar = false;
	int i;

	pad_for(l, w);
	if (s != lv_obj_get_scroll_y(l->obj))
		lv_obj_scroll_to_y(l->obj, s, LV_ANIM_OFF);
	for (i = 0; i < w->n; i++) {
		bool whole = whole_at(w, i, s);

		/* a row taller than the window: its top at least */
		set_drawn(w->rows[i].obj, whole || (too_tall(w, i) && w->rows[i].t == s));
		bar |= !whole;
	}
	if (bar != l->bar || l->first != s || l->shown != w->h || l->total != w->rows[w->n - 1].b)
		lv_obj_invalidate(l->obj);
	l->bar = bar;
	l->first = s;
	l->shown = w->h;
	l->total = LV_MAX(w->rows[w->n - 1].b, s + w->h);
}

static void fit_rows(struct list *l, lv_obj_t *show)
{
	static struct row rows[ROWS_MAX];
	struct win w;
	int f;

	if (!rows_of(l, rows, &w)) {
		l->bar = false;
		return;
	}
	f = show ? row_with(rows, w.n, show) : -1;
	if (f >= 0) {
		int p = row_is(rows, w.n, l->fit_focus);	/* compared, never read */
		/* a step: the focus to the next row to focus or the one before,
		 * the way the arrow pressed goes (a screen picking its own row,
		 * the input test's tune, takes the gamepad itself: its next row
		 * or the one before); else a jump (choose()) */
		bool step = p == f || (p >= 0 && one_step(&w, p, f) &&
				       (l->own || (key_dir && l->fit_seq != key_seq && (f > p ? 1 : -1) == key_dir)));

		if (p != f) {
			l->fit_seq = key_seq;
			l->fit_focus = rows[f].obj;
		}
		scroll_to(l, &w, choose(&w, lv_obj_get_scroll_y(l->obj), f, !step));
	} else {
		/* the focus elsewhere (a menu over it, the other panel): the row
		 * it had is still the one it comes back to */
		scroll_to(l, &w, choose(&w, lv_obj_get_scroll_y(l->obj), -1, false));
	}
}

static void fit_text(struct list *l)
{
	int32_t h = lv_obj_get_content_height(l->obj), top = lv_obj_get_scroll_top(l->obj);
	int32_t total = top + h + LV_MAX(lv_obj_get_scroll_bottom(l->obj), 0);
	bool bar = total > h + 1;

	if (bar != l->bar || l->first != top || l->total != total)
		lv_obj_invalidate(l->obj);
	l->bar = bar;
	l->first = top;
	l->shown = h;
	l->total = total;
}

static void fit(struct list *l)
{
	lv_obj_t *f;

	if (!l->obj || l->mode == M_VIRTUAL || lv_obj_is_hidden(l->obj))
		return;
	if (l->mode == M_TEXT) {
		fit_text(l);
		return;
	}
	lv_anim_delete(l->obj, NULL);	/* a scroll of LVGL's own (a widget focused) */
	f = focus_now();
	fit_rows(l, f && lv_obj_get_screen(f) == lv_obj_get_screen(l->obj) ? f : NULL);
}

static bool fitting, check_asked;
static uint32_t checked_at;

static void check_later(void *unused)
{
	(void)unused;
	check_asked = false;
	checked_at = lv_tick_get();
	ui_list_check();
}

static void on_layout(lv_event_t *e)
{
	(void)e;
	if (fitting)
		return;
	fitting = true;
	for (int i = 0; i < LISTS_MAX; i++)
		fit(&lists[i]);
	/* the screens that take the gamepad (the file manager, the tasks)
	 * move their lists without the toolkit's keys: measured here too */
	if (check_on && !check_asked && lv_tick_elaps(checked_at) >= 100) {
		check_asked = true;
		lv_async_call(check_later, NULL);	/* with every layer laid out */
	}
	fitting = false;
}

/* ---- the bar ------------------------------------------------------------------ */

static void bar_x(lv_obj_t *obj, const lv_area_t *a, int32_t *x1)
{
	int32_t w = ui_px(BAR_W_PX), pad = lv_obj_get_style_pad_right(obj, 0);
	struct list *l = find(obj);

	if (l && l->bar_at > 0)
		*x1 = a->x2 + l->bar_at - (w - 1) / 2;
	else if (pad >= w + 2)
		*x1 = a->x2 - pad + (pad - w + 1) / 2;
	else
		*x1 = a->x2 + 1 + ui_px(BAR_GAP_PX);
}

static void on_draw(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target_obj(e);
	struct list *l = find(obj);
	int32_t w = ui_px(BAR_W_PX), x1, len, pos;
	lv_draw_rect_dsc_t d;
	lv_area_t a, track, thumb;

	if (lv_event_get_code(e) == LV_EVENT_REFR_EXT_DRAW_SIZE) {
		lv_event_set_ext_draw_size(e, LV_MAX(ui_px(BAR_GAP_PX), l ? l->bar_at : 0) + w + 1);
		return;
	}
	if (!l || !l->bar || l->total <= 0)
		return;
	lv_obj_get_coords(obj, &a);
	if (l->mode == M_VIRTUAL) {
		track = l->track;
		lv_area_move(&track, a.x1, a.y1);
		bar_x(obj, &a, &x1);
		x1 = LV_MIN(x1, a.x2 - w - 1);	/* inside its frame */
	} else {
		track.y1 = a.y1 + lv_obj_get_style_border_width(obj, 0) + lv_obj_get_style_pad_top(obj, 0);
		track.y2 = track.y1 + l->shown - 1;
		bar_x(obj, &a, &x1);
	}
	track.x1 = x1;
	track.x2 = x1 + w - 1;
	len = LV_MAX(lv_area_get_height(&track) * l->shown / l->total, ui_px(BAR_MIN_PX));
	len = LV_MIN(len, lv_area_get_height(&track));
	pos = l->total > l->shown ? (lv_area_get_height(&track) - len) * l->first / (l->total - l->shown) : 0;
	thumb = track;
	thumb.y1 = track.y1 + LV_CLAMP(0, pos, lv_area_get_height(&track) - len);
	thumb.y2 = thumb.y1 + len - 1;
	lv_draw_rect_dsc_init(&d);
	d.radius = LV_RADIUS_CIRCLE;
	d.bg_color = UI_COLOR_LINE;
	lv_draw_rect(lv_event_get_layer(e), &d, &track);
	d.bg_color = UI_COLOR_DIM;
	lv_draw_rect(lv_event_get_layer(e), &d, &thumb);
}

static void on_delete(lv_event_t *e)
{
	struct list *l = find(lv_event_get_current_target_obj(e));

	if (l)
		memset(l, 0, sizeof(*l));
}

static struct list *add(lv_obj_t *obj, enum mode mode)
{
	struct list *l = find(obj);

	if (!l) {
		for (int i = 0; i < LISTS_MAX && !l; i++)
			if (!lists[i].obj)
				l = &lists[i];
		if (!l) {
			LOGW(TAG, "more than %d lists", LISTS_MAX);
			return NULL;
		}
		memset(l, 0, sizeof(*l));
		l->obj = obj;
		/* the main part's end: drawn with the room around (the bar may be
		 * right of the list), the rows never over the padding */
		lv_obj_add_event_cb(obj, on_draw, LV_EVENT_DRAW_MAIN_END, NULL);
		lv_obj_add_event_cb(obj, on_draw, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
		lv_obj_add_event_cb(obj, on_delete, LV_EVENT_DELETE, NULL);
		lv_obj_refresh_ext_draw_size(obj);
	}
	l->mode = mode;
	lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_OFF);
	return l;
}

void ui_list(lv_obj_t *obj)
{
	if (add(obj, M_ROWS)) {
		lv_obj_set_scroll_dir(obj, LV_DIR_VER);
		lv_obj_set_scroll_snap_y(obj, LV_SCROLL_SNAP_NONE);
	}
}

void ui_list_bar_at(lv_obj_t *obj, int32_t x)
{
	struct list *l = find(obj);

	if (!l)
		return;
	l->bar_at = x;
	lv_obj_refresh_ext_draw_size(obj);
}

void ui_list_section(lv_obj_t *obj)
{
	mark(obj, MARK_SECTION);
}

/* A text area scrolled by whole lines (B-2's review 8): LVGL scrolls it to
 * show the cursor by as little as it takes; the start of its window goes
 * to the line next to where it was put, with the cursor's line in it */
static void on_text_scroll(lv_event_t *e)
{
	static bool snapping;
	lv_obj_t *ta = lv_event_get_current_target_obj(e), *label = lv_textarea_get_label(ta);
	int32_t pitch = lv_font_get_line_height(lv_obj_get_style_text_font(label, 0)) +
			lv_obj_get_style_text_line_space(label, 0);
	int32_t y = lv_obj_get_scroll_y(ta), h = lv_obj_get_content_height(ta), lines, k, lo, hi, want;
	lv_point_t c;

	if (snapping || pitch <= 0 || y % pitch == 0)
		return;
	lines = LV_MAX(h / pitch, 1);
	lv_label_get_letter_pos(label, lv_textarea_get_cursor_pos(ta), &c);
	k = c.y / pitch;		/* the cursor's line */
	lo = (k - lines + 1) * pitch;	/* the window's starts that show it */
	hi = k * pitch;
	want = (y + pitch / 2) / pitch * pitch;
	want = LV_CLAMP(LV_MAX(lo, 0), want, hi);
	snapping = true;
	lv_obj_scroll_to_y(ta, want, LV_ANIM_OFF);
	snapping = false;
}

void ui_list_text(lv_obj_t *obj)
{
	add(obj, M_TEXT);
	if (lv_obj_check_type(obj, &lv_textarea_class))
		lv_obj_add_event_cb(obj, on_text_scroll, LV_EVENT_SCROLL, NULL);
}

void ui_list_caption(lv_obj_t *row)
{
	if (mark_of(row) != MARK_CAPTION)
		mark(row, MARK_CAPTION);
}

void ui_list_exempt(lv_obj_t *obj)
{
	mark(obj, MARK_EXEMPT);
}

void ui_list_show(lv_obj_t *list, lv_obj_t *obj)
{
	struct list *l = find(list);

	if (!l || l->mode != M_ROWS)
		return;
	lv_obj_update_layout(list);
	/* a row out of the focus's group: the screen picks its rows itself
	 * (the input test's tune): the rows are its items, the check's focus */
	if (obj && lv_obj_get_parent(obj) == list && !focusable(obj, 0)) {
		l->own = true;
		l->target = obj;
	}
	fit_rows(l, obj);
}

/* The rows of a list without a focus (the tasks, the battery's usage) one
 * by one: the window to the next row's top, or the one before */
bool ui_list_step(lv_obj_t *list, int dir)
{
	static struct row rows[ROWS_MAX];
	struct list *l = find(list);
	struct win w;
	int32_t s, to;

	if (!l || l->mode != M_ROWS)
		return false;
	lv_obj_update_layout(list);
	if (!rows_of(l, rows, &w))
		return false;
	s = LV_CLAMP(0, lv_obj_get_scroll_y(list), smax_of(&w));
	to = dir > 0 ? smax_of(&w) : 0;
	for (int i = 0; i < w.n; i++)
		if (dir > 0 ? w.rows[i].t > s && w.rows[i].t < to : w.rows[i].t < s && w.rows[i].t > to)
			to = w.rows[i].t;
	to = LV_CLAMP(0, to, smax_of(&w));
	if (to == s)
		return false;
	l->stepped = dir;
	l->step_from = s;
	l->seen_sig = sig_of(rows, w.n);	/* the check: these rows */
	scroll_to(l, &w, to);
	return true;
}

bool ui_list_arrow(int dir)
{
	static struct row rows[ROWS_MAX];
	lv_obj_t *focus = focus_now();
	lv_group_t *g = port_input_group();

	key_dir = arrow_now = dir;
	arrow_skip = false;
	if (dir)
		key_seq++;
	if (!dir || !focus)
		return false;
	/* what takes Up and Down itself: the keyboard, a text, an edit */
	if ((g && lv_group_get_editing(g)) || lv_obj_has_class(focus, &lv_buttonmatrix_class) ||
	    lv_obj_has_class(focus, &lv_textarea_class) || lv_obj_has_class(focus, &lv_roller_class) ||
	    lv_obj_has_class(focus, &lv_dropdown_class)) {
		arrow_skip = true;
		return false;
	}
	for (int i = 0; i < LISTS_MAX; i++) {
		struct list *l = &lists[i];
		struct win w;
		int f, first, last;
		int32_t s, to;

		if (!l->obj || l->mode != M_ROWS || lv_obj_is_hidden(l->obj) ||
		    lv_obj_get_screen(l->obj) != lv_obj_get_screen(focus))
			continue;
		lv_obj_update_layout(l->obj);
		if (!rows_of(l, rows, &w) || (f = row_with(rows, w.n, focus)) < 0)
			continue;
		ends_of(&w, &first, &last);
		if (f != (dir > 0 ? last : first))
			return false;
		s = LV_CLAMP(0, lv_obj_get_scroll_y(l->obj), smax_of(&w));
		to = tail_next(&w, s, f, dir);
		if (to == s)
			return false;
		LOGD("list", "\"%s\": %s, the focus stays: the window %d -> %d", name_of(rows[f].obj),
		     dir > 0 ? "down past the last row" : "up past the first row", (int)s, (int)to);
		l->fit_focus = rows[f].obj;
		scroll_to(l, &w, to);
		return true;
	}
	return false;
}

void ui_list_cursor(lv_obj_t *host, int cursor)
{
	struct list *l = find(host);

	if (l)
		l->cursor = cursor;
}

void ui_list_bar(lv_obj_t *host, const lv_area_t *track, int first, int shown, int total)
{
	struct list *l = find(host);
	lv_area_t a;

	if (!l)
		l = add(host, M_VIRTUAL);
	if (!l)
		return;
	lv_obj_get_coords(host, &a);
	if (l->first == first && l->shown == shown && l->total == total && l->bar == (total > shown) &&
	    l->track.y1 == track->y1 - a.y1 && l->track.y2 == track->y2 - a.y1)
		return;
	l->first = first;
	l->shown = shown;
	l->total = total;
	l->bar = total > shown;
	l->track = *track;
	lv_area_move(&l->track, -a.x1, -a.y1);
	lv_obj_invalidate(host);
}

/* ---- A on a row: the entity it showed (B-2's review 1, its recheck) ------------- */

void ui_press_down(struct ui_press *p, lv_obj_t *row, const char *key)
{
	p->row = row;
	snprintf(p->key, sizeof(p->key), "%s", key ? key : "");
	p->down = key && *key;
}

bool ui_press_up(struct ui_press *p, lv_obj_t *row, const char *key, const char *tag)
{
	bool down = p->down, same = down && key && !strcmp(key, p->key);

	p->down = false;
	if (!down)
		LOGD(tag, "A let go on %s: not pressed on an entity, nothing done", key && *key ? key : "-");
	else if (!same)
		LOGD(tag, "A pressed on %s, let go on %s: nothing done", p->key, key && *key ? key : "-");
	else if (row != p->row)
		LOGD(tag, "A on %s: its row moved while held, done", p->key);
	return same;
}

void ui_list_init(lv_display_t *disp)
{
	memset(lists, 0, sizeof(lists));
	memset(marks, 0, sizeof(marks));
	check_asked = false;
	check_on = getenv("BARE_APP_UI_CHECK") && *getenv("BARE_APP_UI_CHECK") == '1';
	lv_display_add_event_cb(disp, on_layout, LV_EVENT_UPDATE_LAYOUT_COMPLETED, NULL);
}

void ui_list_deinit(void)
{
	/* a check asked for and not done yet: its call goes with it */
	lv_async_call_cancel(check_later, NULL);
	check_asked = false;
}

/* ---- the check (tests) ----------------------------------------------------------- */

static int checked_lists, checked_rows, problems, bars;

/* At most max bytes of t, not cutting a character of UTF-8 */
static void utf8_cut(char *buf, size_t size, const char *t, size_t max)
{
	size_t n = strlen(t);

	if (n > max) {
		n = max;
		while (n > 0 && ((unsigned char)t[n] & 0xc0) == 0x80)
			n--;	/* t[n] continues a character: cut before its start */
	}
	if (n >= size)
		n = size - 1;
	memcpy(buf, t, n);
	buf[n] = '\0';
}

static const char *name_of(lv_obj_t *obj)
{
	static char bufs[2][64];	/* two in one line */
	static int next;
	char *buf = bufs[next++ & 1];
	const char *t = NULL;
	uint32_t n = lv_obj_get_child_count(obj);

	if (lv_obj_check_type(obj, &lv_label_class))
		t = lv_label_get_text(obj);
	for (uint32_t i = 0; !t && i < n && i < 4; i++) {
		lv_obj_t *c = lv_obj_get_child(obj, (int32_t)i);

		if (lv_obj_check_type(c, &lv_label_class) && *lv_label_get_text(c))
			t = lv_label_get_text(c);
	}
	utf8_cut(buf, sizeof(bufs[0]), t ? t : "?", 40);
	for (char *p = buf; *p; p++)
		if (*p == '\n')
			*p = ' ';
	return buf;
}

/*
 * What can be seen of the list at all: the windows the focus brings,
 * going down the items from the top and up again from the end (as the
 * arrows do), or every row's top if there is none (the screen scrolls it:
 * ui_list_step()). seen[i]: row i whole in one of them.
 */
static void see(const struct win *w, int32_t s, bool *seen)
{
	for (int j = 0; j < w->n; j++)
		seen[j] |= whole_at(w, j, s) || (too_tall(w, j) && w->rows[j].t == s);
}

static void reachable(const struct win *w, bool *seen)
{
	int32_t s = 0;
	int i, dir;

	if (w->n <= 0)
		return;
	memset(seen, 0, sizeof(*seen) * (size_t)w->n);
	for (i = 0; i < w->n && !w->rows[i].item; i++)
		;
	if (i == w->n) {
		for (i = 0; i < w->n; i++)
			see(w, LV_MIN(w->rows[i].t, smax_of(w)), seen);
		see(w, 0, seen);
		return;
	}
	/* the screen opened on the first: steps down to the last, the rows
	 * under it a press each; steps up to the first, the rows above it; the
	 * focus round from the first to the last (round 4) */
	for (dir = 1; dir >= -1; dir -= 2) {
		int end = -1;

		for (i = dir > 0 ? 0 : w->n - 1; i >= 0 && i < w->n; i += dir) {
			if (!w->rows[i].item)
				continue;
			s = choose(w, s, i, end < 0 && dir > 0);
			see(w, s, seen);
			end = i;
		}
		for (int32_t t; (t = tail_next(w, s, end, dir)) != s;) {
			s = t;
			see(w, s, seen);
		}
		see(w, choose(w, s, end, true), seen);
	}
}

/* No item between rows p and f: a step of the arrows */
static bool one_step(const struct win *w, int p, int f)
{
	int dir = f > p ? 1 : -1;

	for (int i = p + dir; i != f; i += dir)
		if (w->rows[i].item)
			return false;
	return p != f;
}

/*
 * A step (dir +1 down, -1 up) from item p to item f moved the window from
 * s0 to s (round 3's review). It may move by what the step crosses: down,
 * from p's bottom to f's; up, from p's top to the top of f's caption (a
 * group's caption goes with its first row: the one move longer than a row).
 * After a step down nothing is left under f (2 px at most); after a step up
 * nothing over its caption (or over it, if the two do not fit together); a
 * step down leaves at the window's top at most half of f (the rows of the
 * grid: half a row). The problems found.
 */
static int check_step(const struct win *w, int32_t s0, int32_t s, int p, int f)
{
	int cap = caption_of(w, f), problems = 0, edge, last, j;
	int dir = f > p ? 1 : -1;
	int32_t moved = LV_ABS(s - s0), span, free_px, fh = w->rows[f].b - w->rows[f].t;
	bool both = w->rows[f].b - w->rows[cap].t <= w->h;
	const char *name = name_of(w->rows[0].obj);

	span = dir > 0 ? w->rows[f].b - w->rows[p].b : w->rows[p].t - w->rows[cap].t;
	if (moved > span + 2) {
		LOGW(TAG, "screen %d: list \"%s\": one step to \"%s\" moved the window %d px (the step crosses %d)",
		     screens_shown(), name, name_of(w->rows[f].obj), (int)moved, (int)span);
		problems++;
	}
	if (!moved)
		return problems;
	for (edge = 0; edge < w->n && !whole_at(w, edge, s); edge++)
		;
	for (last = w->n - 1; last > 0 && !whole_at(w, last, s); last--)
		;
	if (dir > 0) {
		for (j = f + 1; j <= last && !w->rows[j].item; j++)
			;
		if (j <= last) {
			LOGW(TAG, "screen %d: list \"%s\": after a step down \"%s\" is not at the window's bottom (\"%s\" "
			     "under it)", screens_shown(), name, name_of(w->rows[f].obj), name_of(w->rows[j].obj));
			problems++;
		}
		free_px = s + w->h - w->rows[last].b;
		if (free_px > 2) {
			LOGW(TAG, "screen %d: list \"%s\": after a step down %d px left empty under \"%s\"", screens_shown(),
			     name, (int)free_px, name_of(w->rows[f].obj));
			problems++;
		}
		if (w->rows[edge].t - s > fh / 2 + 2) {
			LOGW(TAG, "screen %d: list \"%s\": after a step down to \"%s\" %d px left empty at the top",
			     screens_shown(), name, name_of(w->rows[f].obj), (int)(w->rows[edge].t - s));
			problems++;
		}
	} else {
		if (edge < cap) {
			LOGW(TAG, "screen %d: list \"%s\": after a step up \"%s\" is not at the window's top (\"%s\" "
			     "above it)", screens_shown(), name, name_of(w->rows[f].obj), name_of(w->rows[edge].obj));
			problems++;
		}
		free_px = w->rows[edge].t - s;
		if (free_px > 2) {
			LOGW(TAG, "screen %d: list \"%s\": after a step up %d px left empty over \"%s\"", screens_shown(),
			     name, (int)free_px, name_of(w->rows[edge].obj));
			problems++;
		}
		if (cap < f && both && !whole_at(w, cap, s)) {
			LOGW(TAG, "screen %d: list \"%s\": after a step up \"%s\" came without its caption \"%s\"",
			     screens_shown(), name, name_of(w->rows[f].obj), name_of(w->rows[cap].obj));
			problems++;
		}
	}
	return problems;
}

/*
 * An arrow (dir) pressed on the last row to focus (dir +1; the first, -1)
 * with the window at s0, now at s, the focus from p to f (round 4): with
 * rows past it not seen whole the focus stays and the window moves by the
 * first of them (flush with the window's bottom; at the top), the row in
 * focus still whole; only with none left the focus goes round. The problems
 * found.
 */
static int check_end(const struct win *w, int32_t s0, int32_t s, int p, int f, int dir, int firstf, int lastf)
{
	int end = dir > 0 ? lastf : firstf, j;
	const char *name = name_of(w->rows[0].obj);

	if (p != end)
		return 0;
	for (j = end + dir; j >= 0 && j < w->n && whole_at(w, j, s0); j += dir)
		;
	if (j < 0 || j >= w->n)
		return 0;	/* all seen: as before (round, or nothing) */
	if (!whole_at(w, end, LV_CLAMP(0, dir > 0 ? w->rows[j].b - w->h : w->rows[j].t, smax_of(w))))
		return 0;	/* it would push the focus out: not asked */
	if (f != end) {
		LOGW(TAG, "screen %d: list \"%s\": %s on \"%s\" took the focus to \"%s\", \"%s\" %s not seen",
		     screens_shown(), name, dir > 0 ? "down" : "up", name_of(w->rows[end].obj), name_of(w->rows[f].obj),
		     name_of(w->rows[j].obj), dir > 0 ? "under it" : "above it");
		return 1;
	}
	if (!whole_at(w, j, s) || !whole_at(w, end, s) || LV_ABS(s - s0) > w->rows[j].b - w->rows[j].t + 2) {
		LOGW(TAG, "screen %d: list \"%s\": %s on \"%s\" moved the window %d -> %d, not by \"%s\" (%d px)",
		     screens_shown(), name, dir > 0 ? "down" : "up", name_of(w->rows[end].obj), (int)s0, (int)s,
		     name_of(w->rows[j].obj), (int)(w->rows[j].b - w->rows[j].t));
		return 1;
	}
	LOGD(TAG, "screen %d: list \"%s\": %s past \"%s\", the window moved %d px", screens_shown(), name,
	     dir > 0 ? "down" : "up", name_of(w->rows[end].obj), (int)(s - s0));
	return 0;
}

/* The rows as they are (their objects in their order): a list built again
 * or reordered (the games by size) is not a step's doing */
static uint32_t sig_of(const struct row *rows, int n)
{
	uint32_t h = 2166136261u;

	for (int i = 0; i < n; i++)
		h = (h ^ (uint32_t)(uintptr_t)rows[i].obj) * 16777619u;
	return h;
}

/* The row in focus: the focus's, or the screen's own picked */
static int focus_row(const struct list *l, const struct row *rows, int n)
{
	int f = row_with(rows, n, focus_now());

	return f < 0 && l->own ? row_is(rows, n, l->target) : f;
}

/* Before a key (port_input_key()): every list's state then, so that the
 * check after it compares the key's before and after only (round 3's
 * review: a reorder 32 ms before a key, not yet checked, counted as the
 * key's move) */
void ui_list_before_key(void)
{
	static struct row rows[ROWS_MAX];

	arrow_now = 0;
	if (!check_on)
		return;
	for (int i = 0; i < LISTS_MAX; i++) {
		struct list *l = &lists[i];
		struct win w;
		int n, f;

		if (!l->obj || lv_obj_is_hidden(l->obj))
			continue;
		if (l->mode == M_VIRTUAL) {
			l->seen_n = 1;
			l->seen_cursor = l->cursor;
			l->seen_first = l->first;
			continue;
		}
		if (l->mode != M_ROWS)
			continue;
		n = rows_of(l, rows, &w);
		f = focus_row(l, rows, n);
		l->seen_s = lv_obj_get_scroll_y(l->obj);
		l->seen_n = n;
		l->seen_sig = sig_of(rows, n);
		l->seen_focus = f >= 0 ? rows[f].obj : NULL;
		l->stepped = 0;
	}
}

/*
 * The list measured as it is drawn: its window is inside its border (the
 * rows may reach into its padding). A problem: a row drawn that is not
 * inside it whole; a row inside it whole that is not drawn; room under the
 * last row drawn for the next one, left empty; the focus on a row not seen
 * whole; the bar missing or there for nothing; a row the list never shows.
 */
static void check_list(struct list *l)
{
	static struct row rows[ROWS_MAX];
	static bool seen[ROWS_MAX];
	struct win w;
	lv_area_t a;
	int32_t bw = lv_obj_get_style_border_width(l->obj, 0), top, bottom, tall;
	int n = rows_of(l, rows, &w), out = 0, f, last = -1;

	lv_obj_get_coords(l->obj, &a);
	top = a.y1 + bw;
	bottom = top + w.pt + w.h + w.pb - 1;	/* inclusive: the window (whole half rows on the grid) */
	tall = bottom - top + 1;
	checked_lists++;
	bars += l->bar;
	f = focus_row(l, rows, n);
	for (int i = 0; i < n; i++) {
		lv_area_t r;
		bool drawn = lv_obj_get_style_opa(rows[i].obj, 0) > LV_OPA_TRANSP;
		bool whole;

		lv_obj_get_coords(rows[i].obj, &r);
		whole = r.y1 >= top && r.y2 <= bottom;
		checked_rows++;
		if (whole && drawn)
			last = i;
		if (whole && !drawn && lv_area_get_height(&r) <= tall) {
			LOGW(TAG, "screen %d: a row in the window, not drawn: \"%s\" %d..%d, the window %d..%d",
			     screens_shown(), name_of(rows[i].obj), (int)r.y1, (int)r.y2, (int)top, (int)bottom);
			problems++;
		}
		if (whole)
			continue;
		out++;
		if (i == f && lv_area_get_height(&r) <= tall) {
			LOGW(TAG, "screen %d: the focus on a row not seen whole: \"%s\"", screens_shown(),
			     name_of(rows[i].obj));
			problems++;
		}
		/* out of the window, but drawn and in sight (a row taller than
		 * the window: its top, cut) */
		if (drawn && r.y2 >= top && r.y1 <= bottom && lv_area_get_height(&r) <= tall) {
			LOGW(TAG, "screen %d: a row cut: \"%s\" %d..%d, the window %d..%d", screens_shown(),
			     name_of(rows[i].obj), (int)r.y1, (int)r.y2, (int)top, (int)bottom);
			problems++;
		}
	}
	/* the next row would fit under the last one drawn: an empty band */
	if (last >= 0 && last + 1 < n) {
		lv_area_t r, next;

		lv_obj_get_coords(rows[last].obj, &r);
		lv_obj_get_coords(rows[last + 1].obj, &next);
		if (bottom - r.y2 >= next.y2 - r.y2) {
			LOGW(TAG, "screen %d: room for \"%s\" under the last row, left empty (%d px, it needs %d)",
			     screens_shown(), name_of(rows[last + 1].obj), (int)(bottom - r.y2), (int)(next.y2 - r.y2));
			problems++;
		}
	}
	/* the window and the focus's step (round 3 and its review): a row
	 * already seen whole moves nothing; a step to the next item or the one
	 * before, not seen whole, as check_step() says (round 4: the first and
	 * the last item too, their ends come a press each: check_end()). Each
	 * step logged: the tests count them and the window's moves */
	if (f >= 0 && n) {
		int32_t sn = lv_obj_get_scroll_y(l->obj);
		int p = row_is(rows, n, l->seen_focus), firstf, lastf;	/* compared, never read: it may be gone */
		bool same = l->seen_n == n && l->seen_sig == sig_of(rows, n);
		/* a step: to the next row to focus or the one before, the way the
		 * arrow pressed goes (round 4: the first and the last too; round
		 * the ends is not a step) */
		bool step = same && p >= 0 && p != f && one_step(&w, p, f) &&
			    (l->own || arrow_now == (f > p ? 1 : -1));

		ends_of(&w, &firstf, &lastf);
		if (step) {
			LOGD(TAG, "screen %d: list \"%s\": a step %s to \"%s\", the window moved %d px", screens_shown(),
			     name_of(rows[0].obj), f > p ? "down" : "up", name_of(rows[f].obj), (int)(sn - l->seen_s));
		}
		if (same && arrow_now && !arrow_skip && p >= 0)
			problems += check_end(&w, l->seen_s, sn, p, f, arrow_now, firstf, lastf);
		if (step && sn != l->seen_s) {
			if (whole_at(&w, f, l->seen_s)) {
				LOGW(TAG, "screen %d: list \"%s\": the window moved (%d -> %d) though \"%s\" was seen whole",
				     screens_shown(), name_of(rows[0].obj), (int)l->seen_s, (int)sn, name_of(rows[f].obj));
				problems++;
			} else {
				problems += check_step(&w, l->seen_s, sn, p, f);
			}
		}
		l->seen_s = sn;
		l->seen_n = n;
		l->seen_sig = sig_of(rows, n);
		l->seen_focus = rows[f].obj;
	} else if (l->stepped && n && l->seen_sig == sig_of(rows, n)) {
		/* a list without a focus moved by ui_list_step(): to the next
		 * row's top (or the one before), or to an end */
		int32_t sn = lv_obj_get_scroll_y(l->obj), want = l->stepped > 0 ? smax_of(&w) : 0;

		for (int i = 0; i < n; i++)
			if (l->stepped > 0 ? rows[i].t > l->step_from && rows[i].t < want
					   : rows[i].t < l->step_from && rows[i].t > want)
				want = rows[i].t;
		LOGD(TAG, "screen %d: list \"%s\": a step %s, the window moved %d px", screens_shown(), name_of(rows[0].obj),
		     l->stepped > 0 ? "down" : "up", (int)(sn - l->step_from));
		if (sn != LV_CLAMP(0, want, smax_of(&w))) {
			LOGW(TAG, "screen %d: list \"%s\": a step %s moved the window to %d, not to the next row's top (%d)",
			     screens_shown(), name_of(rows[0].obj), l->stepped > 0 ? "down" : "up", (int)sn, (int)want);
			problems++;
		}
	}
	l->stepped = 0;
	/* a caption between two items (a group's: Wi-Fi, Bluetooth, the
	 * controls' sticks; the options' information): the list on the grid of
	 * half rows, or a step onto a group leaves part of a row empty (round
	 * 3's review) */
	if (n && w.unit <= 0) {
		int firsti, lasti;

		ends_of(&w, &firsti, &lasti);
		for (int i = firsti + 1; i < lasti; i++)
			if (rows[i].caption && !rows[i].item) {
				LOGW(TAG, "screen %d: list \"%s\": a caption \"%s\" %d px among rows not of the grid (a row "
				     "%d px, a caption %d)", screens_shown(), name_of(rows[0].obj), name_of(rows[i].obj),
				     (int)(rows[i].b - rows[i].t), (int)ui_row_h(), (int)ui_caption_h());
				problems++;
				break;
			}
	}
	if ((out > 0) != l->bar) {
		LOGW(TAG, "screen %d: list \"%s\": %d rows out of it, the bar %s", screens_shown(),
		     n ? name_of(rows[0].obj) : "?", out, l->bar ? "shown" : "missing");
		problems++;
	}
	if (n) {
		reachable(&w, seen);
		for (int i = 0; i < n; i++)
			if (!seen[i]) {
				LOGW(TAG, "screen %d: list \"%s\": a row it never shows: \"%s\"", screens_shown(),
				     name_of(rows[0].obj), name_of(rows[i].obj));
				problems++;
			}
	}
}

/* A text drawn whole, or ending in its dots (a name too long for its row) */
static void check_label(lv_obj_t *obj)
{
	const char *t = lv_label_get_text(obj);
	const lv_font_t *font = lv_obj_get_style_text_font(obj, LV_PART_MAIN);
	lv_label_long_mode_t mode = lv_label_get_long_mode(obj);
	int32_t w = lv_obj_get_content_width(obj), h = lv_obj_get_content_height(obj), lh;
	lv_obj_t *parent = lv_obj_get_parent(obj);
	lv_point_t need;
	bool cut;

	bool recolor = ((lv_label_t *)obj)->recolor;

	if (!t || !*t || !font || mode == LV_LABEL_LONG_MODE_SCROLL || mode == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR)
		return;
	lh = lv_font_get_line_height(font);
	lv_text_get_size(&need, t, font, lv_obj_get_style_text_letter_space(obj, 0),
			 lv_obj_get_style_text_line_space(obj, 0), mode == LV_LABEL_LONG_MODE_WRAP ? w : LV_COORD_MAX,
			 recolor ? LV_TEXT_FLAG_RECOLOR : LV_TEXT_FLAG_NONE);
	if (mode == LV_LABEL_LONG_MODE_DOTS)
		cut = h + 1 < LV_MIN(need.y, lh);	/* dots say it, a line not shown does not */
	else
		cut = need.x > w + 1 || need.y > h + 1;
	if (!cut && parent && !lv_obj_is_scrollable(parent) && lv_obj_get_style_clip_corner(parent, 0) == false) {
		lv_area_t a, p;

		/* what holds it draws only inside itself */
		lv_obj_get_coords(obj, &a);
		lv_obj_get_coords(parent, &p);
		cut = a.y1 < p.y1 - 1 || a.y2 > p.y2 + 1 || a.x1 < p.x1 - 1 || a.x2 > p.x2 + 1;
		if (cut) {
			LOGW(TAG, "screen %d: a text out of what holds it (%d,%d-%d,%d in %d,%d-%d,%d): \"%s\"",
			     screens_shown(), (int)a.x1, (int)a.y1, (int)a.x2, (int)a.y2, (int)p.x1, (int)p.y1,
			     (int)p.x2, (int)p.y2, name_of(obj));
			problems++;
			return;
		}
	}
	if (cut) {
		LOGW(TAG, "screen %d: a text cut (%dx%d needs %dx%d): \"%s\"", screens_shown(), (int)w, (int)h,
		     (int)need.x, (int)need.y, name_of(obj));
		problems++;
	}
}

/* A text an object draws itself: within the room it was given, the room
 * within the object, the object within its screen's body (not under the
 * header's line or over the footer) */
static void check_drawn(lv_obj_t *obj, const lv_area_t *room, const char *text, const lv_font_t *font, bool wrap)
{
	lv_area_t o, body;
	lv_point_t need;
	int32_t w = lv_area_get_width(room), h = lv_area_get_height(room);

	lv_obj_get_coords(obj, &o);
	ui_body_area(&body);
	lv_text_get_size(&need, text, font, 0, 0, wrap ? w : LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	if (room->x1 < o.x1 || room->x2 > o.x2 || room->y1 < o.y1 || room->y2 > o.y2 || room->y1 < body.y1 ||
	    room->y2 > body.y2) {
		LOGW(TAG, "screen %d: a drawn text out of its place (%d,%d-%d,%d in %d,%d-%d,%d, the body from %d to %d): \"%s\"",
		     screens_shown(), (int)room->x1, (int)room->y1, (int)room->x2, (int)room->y2, (int)o.x1, (int)o.y1,
		     (int)o.x2, (int)o.y2, (int)body.y1, (int)body.y2, text);
		problems++;
	} else if (need.x > w + 1 || need.y > h + 1) {
		LOGW(TAG, "screen %d: a drawn text cut (%dx%d needs %dx%d): \"%s\"", screens_shown(), (int)w, (int)h,
		     (int)need.x, (int)need.y, text);
		problems++;
	} else if (wrap) {
		/* lines broken between words: no word wider than the room, no
		 * line but the first starting with a sign that ends a word
		 * (LVGL breaks after a bracket: ", назад") */
		char word[128];
		lv_text_attributes_t at = { 0, 0, w, LV_TEXT_FLAG_NONE };
		uint32_t len = (uint32_t)strlen(text), i = 0;

		while (i < len) {
			uint32_t n = lv_text_get_next_line(text + i, len - i, font, NULL, &at);

			if (!n)
				break;
			i += n;
			if (i < len && strchr(",.;:)]}", text[i])) {
				LOGW(TAG, "screen %d: a drawn text's line starts with \"%c\": \"%s\"", screens_shown(),
				     text[i], text);
				problems++;
				break;
			}
		}

		for (const char *p = text; *p;) {
			size_t n = strcspn(p, " ");
			lv_point_t ws;

			snprintf(word, sizeof(word), "%.*s", (int)LV_MIN(n, sizeof(word) - 1), p);
			lv_text_get_size(&ws, word, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
			if (ws.x > w + 1) {
				LOGW(TAG, "screen %d: a drawn text broken inside a word (%d px of %d): \"%s\"",
				     screens_shown(), (int)ws.x, (int)w, text);
				problems++;
				break;
			}
			p += n;
			p += strspn(p, " ");
		}
	}
}

static void check_tree(lv_obj_t *obj)
{
	struct list *l;
	uint32_t n;

	if (lv_obj_is_hidden(obj) || lv_obj_get_style_opa(obj, 0) == LV_OPA_TRANSP)
		return;
	if (lv_obj_check_type(obj, &lv_label_class))
		check_label(obj);
	for (int i = 0; i < DRAWERS_MAX; i++)
		if (drawers[i].obj == obj)
			drawers[i].fn(obj, check_drawn);
	l = find(obj);
	if (l && l->mode == M_TEXT && lv_obj_check_type(obj, &lv_textarea_class)) {
		/* a text's window: whole lines, scrolled by whole lines (B-2's review 8) */
		lv_obj_t *label = lv_textarea_get_label(obj);
		const lv_font_t *font = lv_obj_get_style_text_font(label, 0);
		int32_t pitch = lv_font_get_line_height(font) + lv_obj_get_style_text_line_space(label, 0);
		int32_t h = lv_obj_get_content_height(obj), y = lv_obj_get_scroll_y(obj);

		checked_lists++;
		/* lines out of the window show in its paddings, cut */
		if ((lv_obj_get_style_pad_top(obj, 0) > 1 || lv_obj_get_style_pad_bottom(obj, 0) > 1) &&
		    (lv_obj_get_scroll_top(obj) > 0 || lv_obj_get_scroll_bottom(obj) > 0)) {
			LOGW(TAG, "screen %d: a text's lines out of its window show in its paddings", screens_shown());
			problems++;
		} else if (pitch > 0 && (h % pitch > 1 || (y % pitch > 1 && y % pitch < pitch - 1))) {
			LOGW(TAG, "screen %d: a text's window not of whole lines (%d px, scrolled %d, a line %d)",
			     screens_shown(), (int)h, (int)y, (int)pitch);
			problems++;
		}
	} else if (l && l->mode == M_ROWS) {
		check_list(l);
	} else if (l && l->mode == M_VIRTUAL) {
		/* rows of the screen's own: the bar as they say; a step of the
		 * cursor (round 3's review) moves the rows only when it leaves
		 * them, by one, and stays at the edge it went to */
		checked_lists++;
		bars += l->bar;
		if (l->seen_n && LV_ABS(l->cursor - l->seen_cursor) == 1) {
			int dir = l->cursor - l->seen_cursor;
			bool in = l->cursor >= l->seen_first && l->cursor < l->seen_first + l->shown;

			LOGD(TAG, "screen %d: rows of the screen's own: a step %s, moved %d rows", screens_shown(),
			     dir > 0 ? "down" : "up", l->first - l->seen_first);
			if (in ? l->first != l->seen_first
			       : l->first - l->seen_first != dir ||
				 l->cursor != (dir > 0 ? l->first + l->shown - 1 : l->first)) {
				LOGW(TAG, "screen %d: rows of the screen's own: a step %s from %d moved them %d -> %d (%d shown)",
				     screens_shown(), dir > 0 ? "down" : "up", l->seen_cursor, l->seen_first, l->first,
				     l->shown);
				problems++;
			}
		}
		l->seen_n = 1;
		l->seen_cursor = l->cursor;
		l->seen_first = l->first;
		if (l->bar != (l->total > l->shown)) {
			LOGW(TAG, "screen %d: %d of %d rows shown, the bar %s", screens_shown(), (int)l->shown,
			     (int)l->total, l->bar ? "shown" : "missing");
			problems++;
		}
	} else if (!l && mark_of(obj) != MARK_EXEMPT && lv_obj_get_child_count(obj) && lv_obj_is_scrollable(obj) &&
		 (lv_obj_get_scroll_dir(obj) & LV_DIR_VER) &&
		 (lv_obj_get_scroll_top(obj) > 0 || lv_obj_get_scroll_bottom(obj) > 0)) {
		LOGW(TAG, "screen %d: \"%s\" scrolls, not a list", screens_shown(), name_of(obj));
		problems++;
	}
	if (mark_of(obj) == MARK_EXEMPT)
		return;
	n = lv_obj_get_child_count(obj);
	for (uint32_t i = 0; i < n; i++)
		check_tree(lv_obj_get_child(obj, (int32_t)i));
}

void ui_list_check(void)
{
	if (!check_on)
		return;
	if (!fitting) {
		lv_obj_update_layout(lv_screen_active());
		lv_obj_update_layout(lv_layer_top());
	}
	checked_lists = checked_rows = problems = bars = 0;
	check_tree(lv_screen_active());
	check_tree(lv_layer_top());
	LOGI(TAG, "screen %d: %d lists, %d rows, %d bars, %d problems", screens_shown(), checked_lists,
	     checked_rows, bars, problems);
	arrow_now = 0;	/* measured: a later check is not the key's */
}
