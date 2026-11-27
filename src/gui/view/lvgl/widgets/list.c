/*
 * Lists: rows one under the other in a window (ARCHITECTURE.md, "Сетка
 * экранов", invariants 1 and 2).
 *
 * A list (ui_list()) scrolls by whole rows only: its scroll offset is the
 * top of a row, and a row that would not be seen whole (the one at the
 * window's bottom edge) is not drawn at all (opa 0: the layout stays). The
 * focus brings its row in whole, moving as little as it can; the first
 * row to focus brings the rows before it too (a note at the top), the last
 * one those after it (the information at the end), when they fit. A list
 * that some rows are out of has a thin bar at its right: where the window
 * is in the rows and how much of them it shows. The bar goes into the
 * list's right padding when there is room (a menu's box), else just right
 * of it (into the screen's margin).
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
 * the screen is measured (ui_list_check()): a row drawn that is not inside
 * its window whole, a bar missing or shown for nothing, a scrolling
 * container that is not a list (ui_list_exempt(): the library's tiles) is
 * logged as "ui-check: ...".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"

#define TAG "ui-check"
#define LISTS_MAX 32
#define ROWS_MAX 256
#define BAR_W_PX 3		/* the bar's width, ui_px() */
#define BAR_GAP_PX 4		/* from the list's edge */
#define BAR_MIN_PX 12		/* the shortest thumb */
#define MARKS_MAX 16

enum mode { M_ROWS, M_TEXT, M_VIRTUAL };

struct list {
	lv_obj_t *obj;
	enum mode mode;
	/* the bar as fit() left it: shown, the track and the thumb (screen
	 * coordinates, made when drawn from the offsets) */
	bool bar;
	int32_t first, shown, total;	/* the thumb as parts of the whole */
	int32_t pad;			/* added under the rows: the last start reachable */
	lv_area_t track;		/* M_VIRTUAL: relative to obj's coords */
};

static struct list lists[LISTS_MAX];
static bool check_on;

/* The sections of lists and what is not a list */
enum mark { MARK_NONE, MARK_SECTION, MARK_EXEMPT };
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
	bool focusable;
};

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
		rows[n].focusable = focusable(c, 0);
		n++;
	}
	return n;
}

/* The rows of a list in the order shown, in its content (scrolled to 0);
 * the window: the content's height (without what fit_rows() put under the
 * rows) */
static int rows_of(const struct list *l, struct row *rows, int32_t *window)
{
	lv_obj_t *obj = l->obj;
	lv_area_t a;
	int32_t top = lv_obj_get_style_pad_top(obj, 0), bottom = lv_obj_get_style_pad_bottom(obj, 0) - l->pad;

	lv_obj_get_coords(obj, &a);
	*window = lv_area_get_height(&a) - top - bottom;
	return collect(obj, a.y1 + top - lv_obj_get_scroll_y(obj), rows, 0);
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

/*
 * Where the window starts: the top of row k. As it was (a row's top at or
 * above it), then the focused row in whole moving as little as it can,
 * never past the last start that fills the window.
 */
static void pad_under(struct list *l, int32_t pad)
{
	if (pad == l->pad)
		return;
	lv_obj_set_style_pad_bottom(l->obj, lv_obj_get_style_pad_bottom(l->obj, 0) - l->pad + pad, 0);
	l->pad = pad;
}

static void fit_rows(struct list *l, lv_obj_t *show)
{
	static struct row rows[ROWS_MAX];
	int32_t h, s, at;
	int n = rows_of(l, rows, &h), k = 0, kmax, f, a, z, first = -1, last = -1, i;
	bool bar = false;

	if (!n) {
		l->bar = false;
		return;
	}
	at = lv_obj_get_scroll_y(l->obj);
	/* the last start from which the rest fits; LVGL scrolls no further
	 * than the content's end at the window's: room under the rows so
	 * that this start can be the window's top */
	for (kmax = 0; kmax < n - 1 && rows[n - 1].b - rows[kmax].t > h; kmax++)
		;
	/* (only when they do not all fit: a list as high as its content
	 * would grow by it) */
	pad_under(l, kmax ? LV_MAX(rows[kmax].t + h - rows[n - 1].b, 0) : 0);
	/* as it was: the last row starting at or above it */
	for (i = 0; i < n; i++)
		if (rows[i].t <= at + 1)
			k = i;
	f = show ? row_with(rows, n, show) : -1;
	if (f >= 0) {
		for (i = 0; i < n; i++)
			if (rows[i].focusable) {
				if (first < 0)
					first = i;
				last = i;
			}
		a = f == first ? 0 : f;
		z = f == last ? n - 1 : f;
		if (rows[z].b - rows[a].t > h)
			a = z = f;
		if (a < k)
			k = a;
		while (k < a && rows[z].b - rows[k].t > h)
			k++;
	}
	if (k > kmax)
		k = kmax;
	s = k ? rows[k].t : 0;
	if (s != at)
		lv_obj_scroll_to_y(l->obj, s, LV_ANIM_OFF);
	for (i = 0; i < n; i++) {
		bool whole = rows[i].t >= s && rows[i].b <= s + h;

		/* a row taller than the window: its top at least */
		set_drawn(rows[i].obj, whole || (i == k && rows[i].b - rows[i].t > h));
		bar |= !whole;
	}
	if (bar != l->bar || l->first != s || l->shown != h || l->total != rows[n - 1].b)
		lv_obj_invalidate(l->obj);
	l->bar = bar;
	l->first = s;
	l->shown = h;
	l->total = LV_MAX(rows[n - 1].b, s + h);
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

	if (pad >= w + 2)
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
		lv_event_set_ext_draw_size(e, ui_px(BAR_GAP_PX) + w + 1);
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
		track.y1 = a.y1 + lv_obj_get_style_pad_top(obj, 0);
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

void ui_list_section(lv_obj_t *obj)
{
	mark(obj, MARK_SECTION);
}

void ui_list_text(lv_obj_t *obj)
{
	add(obj, M_TEXT);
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
	fit_rows(l, obj);
}

bool ui_list_step(lv_obj_t *list, int dir)
{
	static struct row rows[ROWS_MAX];
	struct list *l = find(list);
	int32_t h, at;
	int n, k = 0, kmax, i;

	if (!l || l->mode != M_ROWS)
		return false;
	lv_obj_update_layout(list);
	n = rows_of(l, rows, &h);
	if (!n)
		return false;
	at = lv_obj_get_scroll_y(list);
	for (kmax = 0; kmax < n - 1 && rows[n - 1].b - rows[kmax].t > h; kmax++)
		;
	for (i = 0; i < n; i++)
		if (rows[i].t <= at + 1)
			k = i;
	i = LV_CLAMP(0, k + dir, kmax);
	if (i == k)
		return false;
	pad_under(l, kmax ? LV_MAX(rows[kmax].t + h - rows[n - 1].b, 0) : 0);
	lv_obj_scroll_to_y(list, i ? rows[i].t : 0, LV_ANIM_OFF);
	fit_rows(l, NULL);
	return true;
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

void ui_list_init(lv_display_t *disp)
{
	memset(lists, 0, sizeof(lists));
	memset(marks, 0, sizeof(marks));
	check_asked = false;
	check_on = getenv("BARE_APP_UI_CHECK") && *getenv("BARE_APP_UI_CHECK") == '1';
	lv_display_add_event_cb(disp, on_layout, LV_EVENT_UPDATE_LAYOUT_COMPLETED, NULL);
}

/* ---- the check (tests) ----------------------------------------------------------- */

static int checked_lists, checked_rows, problems, bars;

static const char *name_of(lv_obj_t *obj)
{
	static char buf[64];
	const char *t = NULL;
	uint32_t n = lv_obj_get_child_count(obj);

	if (lv_obj_check_type(obj, &lv_label_class))
		t = lv_label_get_text(obj);
	for (uint32_t i = 0; !t && i < n && i < 4; i++) {
		lv_obj_t *c = lv_obj_get_child(obj, (int32_t)i);

		if (lv_obj_check_type(c, &lv_label_class) && *lv_label_get_text(c))
			t = lv_label_get_text(c);
	}
	snprintf(buf, sizeof(buf), "%.40s", t ? t : "?");
	for (char *p = buf; *p; p++)
		if (*p == '\n')
			*p = ' ';
	return buf;
}

static void check_list(struct list *l)
{
	static struct row rows[ROWS_MAX];
	lv_area_t a;
	int32_t h;
	int n = rows_of(l, rows, &h), out = 0, f;

	lv_obj_get_coords(l->obj, &a);
	checked_lists++;
	bars += l->bar;
	f = row_with(rows, n, focus_now());
	for (int i = 0; i < n; i++) {
		lv_area_t r;
		bool drawn = lv_obj_get_style_opa(rows[i].obj, 0) > LV_OPA_TRANSP;

		lv_obj_get_coords(rows[i].obj, &r);
		checked_rows++;
		if (r.y1 >= a.y1 && r.y2 <= a.y2)
			continue;
		out++;
		if (i == f) {
			LOGW(TAG, "screen %d: the focus on a row not seen whole: \"%s\"", screens_shown(),
			     name_of(rows[i].obj));
			problems++;
		}
		/* out of the window, but drawn and in sight */
		if (drawn && r.y2 >= a.y1 && r.y1 <= a.y2) {
			LOGW(TAG, "screen %d: a row cut: \"%s\" %d..%d, the window %d..%d", screens_shown(),
			     name_of(rows[i].obj), (int)r.y1, (int)r.y2, (int)a.y1, (int)a.y2);
			problems++;
		}
	}
	if ((out > 0) != l->bar) {
		LOGW(TAG, "screen %d: list \"%s\": %d rows out of it, the bar %s", screens_shown(),
		     n ? name_of(rows[0].obj) : "?", out, l->bar ? "shown" : "missing");
		problems++;
	}
}

static void check_tree(lv_obj_t *obj)
{
	struct list *l;
	uint32_t n;

	if (lv_obj_is_hidden(obj) || lv_obj_get_style_opa(obj, 0) == LV_OPA_TRANSP)
		return;
	l = find(obj);
	if (l && l->mode == M_ROWS) {
		check_list(l);
	} else if (l && l->mode == M_VIRTUAL) {
		/* rows of the screen's own: the bar as they say */
		checked_lists++;
		bars += l->bar;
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
}
