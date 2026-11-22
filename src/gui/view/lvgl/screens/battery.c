/*
 * The battery (CTX_BATTERY): its history kept by ctl_battery
 * (services/battlog.h), as Android shows it. At the top the level, what
 * it does (discharging and the time left at the recent rate, charging),
 * the current, the voltage and the power now; under it one of three tabs:
 *
 *   Charge   the level since the last full charge as a graph: blue off
 *            the charger, green on it, the time asleep or off shaded and
 *            its line dashed, the time left as a dashed line to empty;
 *            under it strips of when the screen was on, a game ran, the
 *            charger was in; the totals under them.
 *   Current  what the battery gives over the last LIVE_SPAN_MS, a reading
 *            a second while the screen is open (every 5 s before), with
 *            the means over a minute and five, the least and the most.
 *   Usage    what drew it off the charger: the games and the states
 *            (menu, screen off, asleep, off) from the current measured,
 *            then the processes, an estimate (the share of the CPU time
 *            of what was drawn above the floor; the floor is "idle").
 *
 * Left and right, L1 and R1 switch the tabs; up and down scroll the
 * usage; B goes back.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../widget.h"
#include "games/game.h"
#include "gui/action.h"

#define FONT ui_font(UI_TEXT_COMPACT)
#define GRAPH_MAX_W 1024
#define LIVE_SPAN_MS 300000
#define LIVE_MEAN_MS 60000
#define LIVE_MEAN2_MS 300000
#define COLOR_LINE  UI_COLOR_ACCENT
#define COLOR_CHARGE lv_color_hex(0x4cd964)
#define COLOR_GAME  lv_color_hex(0xb07cff)
#define COLOR_FAINT lv_color_hex(0x3a3f48)
#define LOW 20			/* percent: the level in the warning colour */
#define ROWS (BATTLOG_USES + BATTLOG_PROCS + 4)	/* two titles, "nothing", idle */

enum tab { TAB_LEVEL, TAB_CURRENT, TAB_USE, TAB_COUNT };

static const enum str_id tab_names[TAB_COUNT] = { S_BATT_TAB_LEVEL, S_BATT_TAB_CURRENT,
						  S_BATT_TAB_USE };

struct row {
	lv_obj_t *obj, *bar, *name, *time, *mah, *pct;
};

struct battery_view {
	enum tab tab;
	lv_obj_t *footer, *body;
	lv_obj_t *icon, *level, *status, *tabs[TAB_COUNT], *numbers;
	lv_obj_t *pages[TAB_COUNT];
	lv_obj_t *graph, *summary;	/* TAB_LEVEL */
	lv_obj_t *live, *live_text;	/* TAB_CURRENT */
	lv_obj_t *list;			/* TAB_USE */
	struct row rows[ROWS];
	int32_t row_h;
	bool have;
	struct battlog_info info;	/* the last shown: the graphs draw it */
};

/* ---- text ------------------------------------------------------------------- */

static lv_obj_t *text_new(lv_obj_t *parent, const lv_font_t *font, int32_t w, bool right)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_label_set_text(l, "");
	lv_obj_set_style_text_font(l, font, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_height(l, lv_font_get_line_height(font));
	if (w)
		lv_obj_set_width(l, w);
	else
		lv_obj_set_flex_grow(l, 1);
	if (right)
		lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
	return l;
}

static lv_obj_t *line_new(lv_obj_t *parent, int32_t gap)
{
	lv_obj_t *o = lv_obj_create(parent);

	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(o, gap, 0);
	lv_obj_set_scrollable(o, false);
	return o;
}

static void set_color(lv_obj_t *l, lv_color_t c)
{
	if (!lv_color_eq(lv_obj_get_style_text_color(l, LV_PART_MAIN), c))
		lv_obj_set_style_text_color(l, c, 0);
}

static int32_t text_w(const char *text)
{
	lv_point_t size;

	lv_text_get_size(&size, text, FONT, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	return size.x;
}

/* "3 h 12 min", "12 min", "40 s" */
static void fmt_dur(char *buf, size_t size, uint32_t s)
{
	if (s >= 3600)
		snprintf(buf, size, "%u %s %u %s", s / 3600, tr(S_UNIT_H), s % 3600 / 60, tr(S_UNIT_MIN));
	else if (s >= 60)
		snprintf(buf, size, "%u %s", s / 60, tr(S_UNIT_MIN));
	else
		snprintf(buf, size, "%u %s", s, tr(S_UNIT_S));
}

static void fmt_mah(char *buf, size_t size, uint32_t uah)
{
	snprintf(buf, size, "%u %s", (uah + 500) / 1000, tr(S_UNIT_MAH));
}

/* uah as a share of the battery: "12 %", "<1 %", "" unknown */
static void fmt_share(char *buf, size_t size, uint32_t uah, int full_mah)
{
	unsigned p;

	if (full_mah <= 0) {
		buf[0] = '\0';
		return;
	}
	p = (unsigned)(((uint64_t)uah / 10 + (unsigned)full_mah / 2) / (unsigned)full_mah);
	if (!p && uah)
		snprintf(buf, size, "<1 %%");
	else
		snprintf(buf, size, "%u %%", p);
}

/* "4.05" from 4051 */
static void fmt_milli(char *buf, size_t size, int milli, int digits)
{
	int div = digits == 1 ? 100 : 10, v = (abs(milli) + div / 2) / div;

	snprintf(buf, size, "%s%d.%0*d", milli < 0 ? "-" : "", v / (digits == 1 ? 10 : 100), digits,
		 v % (digits == 1 ? 10 : 100));
}

static void fmt_clock(char *buf, size_t size, uint32_t t)
{
	time_t tt = (time_t)t;
	struct tm tm;

	localtime_r(&tt, &tm);
	snprintf(buf, size, "%02d:%02d", tm.tm_hour, tm.tm_min);
}

/* ---- the top ------------------------------------------------------------------- */

static bool live_stats(const struct battlog_info *in, uint64_t span, int *mean, int *lo, int *hi);

/* Minutes until full on the charger at the current of the last minute (the
 * charge slows down at the end: a little more in fact), -1 unknown */
static int to_full_min(const struct battlog_info *in)
{
	int mean, lo, hi;

	if (!in->online || in->full || in->full_mah <= 0 || in->capacity < 0 || in->capacity >= 100 ||
	    !live_stats(in, LIVE_MEAN_MS, &mean, &lo, &hi) || -mean < 50)
		return -1;
	return (int)((long long)in->full_mah * (100 - in->capacity) * 60 / 100 / -mean);
}

static void show_top(struct battery_view *v, const struct battlog_info *in)
{
	char buf[160], a[32], b[32], d[32];
	int full_min = to_full_min(in);

	snprintf(buf, sizeof(buf), "%d %%", in->capacity);
	ui_set_text(v->level, in->capacity >= 0 ? buf : "");
	set_color(v->level, !in->online && in->capacity >= 0 && in->capacity <= LOW ? UI_COLOR_WARN
										       : lv_color_white());
	battery_icon_set(v->icon, in->capacity, in->online && !in->full && in->ma > 0);
	if (!in->online) {
		snprintf(buf, sizeof(buf), "%s", tr(S_BATT_DISCHARGING));
		if (in->remain_min >= 0) {
			fmt_dur(a, sizeof(a), (uint32_t)in->remain_min * 60);
			snprintf(b, sizeof(b), tr(S_BATT_REMAIN_FMT), a);
			snprintf(buf, sizeof(buf), "%s \xe2\x80\x93 %s", tr(S_BATT_DISCHARGING), b);
		}
	} else if (full_min >= 0) {
		fmt_dur(a, sizeof(a), (uint32_t)full_min * 60);
		snprintf(b, sizeof(b), tr(S_BATT_TO_FULL_FMT), a);
		snprintf(buf, sizeof(buf), "%s \xe2\x80\x93 %s", tr(S_BATT_CHARGING), b);
	} else {
		snprintf(buf, sizeof(buf), "%s", tr(in->full ? S_BATT_FULL : in->ma > 0 ? S_BATT_CHARGING
										: S_BATT_ON_CHARGER));
	}
	ui_set_text(v->status, buf);
	/* which way it flows in words, not a sign: "out of the battery 201 mA" */
	fmt_milli(a, sizeof(a), in->mv, 2);
	fmt_milli(b, sizeof(b), abs(in->mw), 1);
	snprintf(d, sizeof(d), "%d", abs(in->ma));
	snprintf(buf, sizeof(buf), "%s %s %s   %s %s   %s %s", tr(in->ma > 0 ? S_BATT_INTO : S_BATT_FROM),
		 d, tr(S_UNIT_MA), a, tr(S_UNIT_V), b, tr(S_UNIT_W));
	if (in->full_mah > 0)
		snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), "   %s %d %s", tr(S_BATT_CAPACITY),
			 in->full_mah, tr(S_UNIT_MAH));
	ui_set_text(v->numbers, buf);
}

static void show_tabs(struct battery_view *v)
{
	int i;

	for (i = 0; i < TAB_COUNT; i++) {
		set_color(v->tabs[i], i == (int)v->tab ? UI_COLOR_ACCENT : UI_COLOR_DIM);
		lv_obj_set_style_border_width(v->tabs[i], i == (int)v->tab ? 2 : 0, 0);
		lv_obj_set_hidden(v->pages[i], i != (int)v->tab);
	}
}

/* ---- drawing ---------------------------------------------------------------------- */

static void draw_line(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
		      lv_color_t color, lv_opa_t opa, int32_t width, bool dashed)
{
	lv_draw_line_dsc_t dsc;

	lv_draw_line_dsc_init(&dsc);
	dsc.p1.x = x1;
	dsc.p1.y = y1;
	dsc.p2.x = x2;
	dsc.p2.y = y2;
	dsc.color = color;
	dsc.opa = opa;
	dsc.width = width;
	if (dashed)
		dsc.dash_width = dsc.dash_gap = 4;
	lv_draw_line(layer, &dsc);
}

static void draw_poly(lv_layer_t *layer, lv_point_precise_t *p, int n, lv_color_t color,
		      bool dashed)
{
	lv_draw_line_dsc_t dsc;

	if (n < 2)
		return;
	lv_draw_line_dsc_init(&dsc);
	dsc.points = p;
	dsc.point_cnt = n;
	dsc.width = 2;
	dsc.color = color;
	dsc.opa = LV_OPA_COVER;
	if (dashed)
		dsc.dash_width = dsc.dash_gap = 4;
	lv_draw_line(layer, &dsc);
}

static void draw_fill(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
		      lv_color_t color, lv_opa_t opa)
{
	lv_draw_fill_dsc_t dsc;
	lv_area_t a = { x1, y1, x2, y2 };

	if (x2 < x1 || y2 < y1)
		return;
	lv_draw_fill_dsc_init(&dsc);
	dsc.color = color;
	dsc.opa = opa;
	lv_draw_fill(layer, &dsc, &a);
}

static void draw_text(lv_layer_t *layer, const char *text, int32_t x1, int32_t y1, int32_t x2,
		      lv_text_align_t align, lv_opa_t opa)
{
	lv_draw_label_dsc_t ld;
	lv_area_t a = { x1, y1, x2, y1 + lv_font_get_line_height(FONT) };

	lv_draw_label_dsc_init(&ld);
	ld.text = text;
	ld.text_local = 1;
	ld.font = FONT;
	ld.color = lv_color_white();
	ld.opa = opa;
	ld.align = align;
	lv_draw_label(layer, &ld, &a);
}

/* Columns of the level graph: what each pixel's time was */
#define COL_SCREEN 1
#define COL_GAME 2
#define COL_CHARGE 4
#define COL_GAP 8

/* Time labels: a step at least min_w pixels apart */
static uint32_t time_step(uint32_t span, int32_t w, int32_t min_w)
{
	static const uint32_t steps[] = { 600, 900, 1800, 3600, 7200, 10800, 21600, 43200, 86400 };
	unsigned i;

	for (i = 0; i + 1 < sizeof(steps) / sizeof(steps[0]); i++)
		if ((int64_t)steps[i] * w / span >= min_w)
			break;
	return steps[i];
}

static void level_draw(lv_event_t *e)
{
	static uint8_t col[GRAPH_MAX_W];
	static int16_t fill_y[GRAPH_MAX_W];	/* the line's y in each column, -1 none */
	static bool fill_charge[GRAPH_MAX_W];
	static lv_point_precise_t pts[GRAPH_MAX_W * 2 + 2];
	static const enum str_id strip_names[] = { S_BATT_SCREEN, S_BATT_GAME, S_BATT_CHARGE };
	static const uint8_t strip_bits[] = { COL_SCREEN, COL_GAME, COL_CHARGE };
	const lv_color_t strip_colors[] = { COLOR_LINE, COLOR_GAME, COLOR_CHARGE };
	struct battery_view *v = lv_event_get_user_data(e);
	const struct battlog_info *in = &v->info;
	lv_layer_t *layer = lv_event_get_layer(e);
	int32_t lh = lv_font_get_line_height(FONT), gutter, w, ph, strip_h, x, y0, y1, px0, i, k;
	uint32_t t0, t1, pred = 0, step, t;
	lv_area_t c;
	char buf[16];
	long off;
	int n;

	lv_obj_get_content_coords(lv_event_get_current_target(e), &c);
	if (!v->have || !in->npoints)
		return;
	gutter = text_w("100%");
	for (i = 0; i < 3; i++)
		gutter = LV_MAX(gutter, text_w(tr(strip_names[i])));
	gutter += 6;
	px0 = c.x1 + gutter;
	w = LV_MIN(lv_area_get_width(&c) - gutter, GRAPH_MAX_W);
	strip_h = lh - 2;
	y0 = c.y1 + lh / 2;
	y1 = c.y2 - lh - 3 * strip_h - 4;	/* time labels and strips under it */
	if (y1 - y0 < 40)
		y1 = c.y2 - lh - 2, strip_h = 0;	/* too low for strips */
	ph = y1 - y0;
	if (w < 20 || ph < 20)
		return;

	/* the time: the window, and the time left after it as long again at most */
	t0 = in->from_t;
	if (in->remain_min > 0)
		pred = LV_MIN((uint32_t)in->remain_min * 60, LV_MAX(in->now_t - t0, 3600u));
	t1 = LV_MAX(in->now_t + pred, t0 + 3600);
#define X(tt) (px0 + (int32_t)((int64_t)((tt) < t0 ? 0 : (tt) - t0) * (w - 1) / (int64_t)(t1 - t0)))
#define Y(cap) (y1 - (int32_t)(cap) * ph / 100)

	/* the scale: 0, 50, 100 % */
	for (i = 0; i <= 2; i++) {
		int32_t y = Y(i * 50);

		draw_line(layer, px0, y, px0 + w - 1, y, lv_color_white(), i == 1 ? LV_OPA_20 : LV_OPA_30,
			  1, i == 1);
		snprintf(buf, sizeof(buf), "%d%%", i * 50);
		draw_text(layer, buf, c.x1, y - lh / 2, px0 - 6, LV_TEXT_ALIGN_RIGHT, LV_OPA_60);
	}

	/* each column's time */
	memset(col, 0, (size_t)w);
	memset(fill_y, 0xff, (size_t)w * sizeof(fill_y[0]));
	for (i = 0; i < in->npoints; i++) {
		const struct battlog_point *p = &in->points[i];
		uint8_t bits = (p->state == BATTLOG_MENU || p->state == BATTLOG_GAME ? COL_SCREEN : 0) |
			       (p->state == BATTLOG_GAME ? COL_GAME : 0) |
			       (p->flags & BATTLOG_F_ONLINE ? COL_CHARGE : 0) |
			       (p->state == BATTLOG_SLEEP || p->state == BATTLOG_OFF ? COL_GAP : 0);
		int32_t a = X(p->t - LV_MIN(p->dur_s, p->t)) - px0, b = X(p->t) - px0;

		for (x = LV_MAX(a, 0); x <= b && x < w; x++)
			col[x] |= bits;
	}
	for (x = 0; x < w;) {	/* asleep or off: shaded */
		int32_t x0 = x;

		if (!(col[x] & COL_GAP)) {
			x++;
			continue;
		}
		while (x < w && (col[x] & COL_GAP))
			x++;
		draw_fill(layer, px0 + x0, y0, px0 + x - 1, y1, lv_color_white(), LV_OPA_10);
	}

	/* the level: a line per stretch of one kind (off, on the charger, a gap) */
	for (i = 0; i < in->npoints;) {
		const struct battlog_point *p = &in->points[i];
		bool charge = p->flags & BATTLOG_F_ONLINE,
		     gap = p->state == BATTLOG_SLEEP || p->state == BATTLOG_OFF;

		if (p->cap > 100) {
			i++;
			continue;
		}
		n = 0;
		if (i > 0 && in->points[i - 1].cap <= 100) {	/* from the point before */
			pts[n].x = X(in->points[i - 1].t);
			pts[n++].y = Y(in->points[i - 1].cap);
		} else {
			pts[n].x = X(p->t - LV_MIN(p->dur_s, p->t));
			pts[n++].y = Y(p->cap);
		}
		for (; i < in->npoints && n < (int)(sizeof(pts) / sizeof(pts[0])); i++) {
			const struct battlog_point *q = &in->points[i];
			int32_t qx = X(q->t), qy = Y(q->cap);

			if (q->cap > 100 || (bool)(q->flags & BATTLOG_F_ONLINE) != charge ||
			    (q->state == BATTLOG_SLEEP || q->state == BATTLOG_OFF) != gap)
				break;
			if (pts[n - 1].x == qx && n >= 2 && pts[n - 2].x == qx) {
				pts[n - 1].y = qy;	/* one column: the last level of it */
				continue;
			}
			pts[n].x = qx;
			pts[n++].y = qy;
		}
		if (n == 1) {
			pts[1] = pts[0];
			pts[1].x++;
			n = 2;
		}
		for (k = 1; k < n && !gap; k++) {	/* the level of each column under it */
			int32_t xa = (int32_t)pts[k - 1].x, xb = (int32_t)pts[k].x;

			for (x = LV_MAX(xa, px0); x <= xb && x < px0 + w; x++) {
				fill_y[x - px0] = (int16_t)(xb == xa ? (int32_t)pts[k].y
					: (int32_t)(pts[k - 1].y + (pts[k].y - pts[k - 1].y) * (x - xa) / (xb - xa)));
				fill_charge[x - px0] = charge;
			}
		}
		draw_poly(layer, pts, n, gap ? UI_COLOR_DIM : charge ? COLOR_CHARGE : COLOR_LINE, gap);
	}
	/* faint under the line, once a column (columns of one level together) */
	for (x = 0; x < w;) {
		int32_t x0 = x, y = fill_y[x];
		bool ch = fill_charge[x];

		if (y < 0) {
			x++;
			continue;
		}
		while (x < w && fill_y[x] == y && fill_charge[x] == ch)
			x++;
		draw_fill(layer, px0 + x0, y + 2, px0 + x - 1, y1 - 1, ch ? COLOR_CHARGE : COLOR_LINE,
			  LV_OPA_20);
	}

	/* the time left: to empty along a dashed line */
	if (pred && in->capacity > 0) {
		int32_t cap_end = (int32_t)(in->capacity - (int64_t)in->capacity * (t1 - in->now_t) /
						      ((int64_t)in->remain_min * 60));

		draw_line(layer, X(in->now_t), Y(in->capacity), X(t1), Y(LV_MAX(cap_end, 0)),
			  lv_color_white(), LV_OPA_50, 2, true);
	}

	/* the time of day under it */
	off = 0;
	{
		time_t tt = (time_t)t0;
		struct tm tm;

		localtime_r(&tt, &tm);
		off = tm.tm_gmtoff;
	}
	step = time_step(t1 - t0, w, text_w("00:00") + 16);
	for (t = (uint32_t)(((int64_t)t0 + off + step - 1) / step * step - off); t <= t1; t += step) {
		int32_t tx = X(t);

		int32_t half = text_w("00:00") / 2 + 1, lx = LV_MIN(LV_MAX(tx, px0 + half), c.x2 - half);

		draw_line(layer, tx, y0, tx, y1, lv_color_white(), LV_OPA_10, 1, false);
		fmt_clock(buf, sizeof(buf), t);
		draw_text(layer, buf, lx - half - 4, c.y2 - lh, lx + half + 4, LV_TEXT_ALIGN_CENTER, LV_OPA_60);
	}

	/* the strips */
	for (k = 0; strip_h && k < 3; k++) {
		int32_t sy = y1 + 3 + k * strip_h;

		draw_text(layer, tr(strip_names[k]), c.x1, sy + (strip_h - lh) / 2, px0 - 6,
			  LV_TEXT_ALIGN_RIGHT, LV_OPA_60);
		draw_fill(layer, px0, sy + strip_h / 2, px0 + w - 1, sy + strip_h / 2, COLOR_FAINT,
			  LV_OPA_COVER);
		for (x = 0; x < w;) {
			int32_t x0 = x;

			if (!(col[x] & strip_bits[k])) {
				x++;
				continue;
			}
			while (x < w && (col[x] & strip_bits[k]))
				x++;
			draw_fill(layer, px0 + x0, sy + 3, px0 + x - 1, sy + strip_h - 3, strip_colors[k],
				  LV_OPA_COVER);
		}
	}
#undef X
#undef Y
}

/* The readings of the current within [now - span, now]: their mean, least, most */
static bool live_stats(const struct battlog_info *in, uint64_t span, int *mean, int *lo, int *hi)
{
	uint64_t now = in->nlive ? in->live[in->nlive - 1].ms : 0;
	long long sum = 0;
	int i, n = 0;

	for (i = in->nlive - 1; i >= 0 && in->live[i].ms + span >= now; i--) {
		int ma = -in->live[i].ma;	/* drawn from the battery */

		sum += ma;
		*lo = n ? LV_MIN(*lo, ma) : ma;
		*hi = n ? LV_MAX(*hi, ma) : ma;
		n++;
	}
	if (!n)
		return false;
	*mean = (int)(sum / n);
	return true;
}

/* A round top for a scale of the current: 100, 200, 250, 500, 1000... */
static int scale_top(int ma)
{
	static const int tops[] = { 100, 200, 250, 500, 750, 1000, 1500, 2000, 2500, 3000, 4000, 5000 };
	unsigned i;

	for (i = 0; i + 1 < sizeof(tops) / sizeof(tops[0]); i++)
		if (ma <= tops[i])
			break;
	return tops[i];
}

static void live_draw(lv_event_t *e)
{
	static lv_point_precise_t pts[BATTLOG_LIVE];
	struct battery_view *v = lv_event_get_user_data(e);
	const struct battlog_info *in = &v->info;
	lv_layer_t *layer = lv_event_get_layer(e);
	int32_t lh = lv_font_get_line_height(FONT), gutter, w, ph, y0, y1, px0, zero, i;
	int mean, lo, hi, top, bottom, n = 0;
	uint64_t now;
	char buf[32];
	lv_area_t c;

	lv_obj_get_content_coords(lv_event_get_current_target(e), &c);
	if (!v->have || !live_stats(in, LIVE_SPAN_MS, &mean, &lo, &hi))
		return;
	now = in->live[in->nlive - 1].ms;
	top = scale_top(LV_MAX(hi, 0));
	bottom = lo < 0 ? scale_top(-lo) : 0;
	snprintf(buf, sizeof(buf), "%d", -bottom);
	gutter = LV_MAX(text_w(buf), text_w("5000")) + 6;
	px0 = c.x1 + gutter;
	w = lv_area_get_width(&c) - gutter;
	y0 = c.y1 + lh + 2;	/* the title above it */
	y1 = c.y2 - lh - 2;	/* the minutes under it */
	ph = y1 - y0;
	if (w < 20 || ph < 20)
		return;
	draw_text(layer, tr(S_BATT_DRAWN_AXIS), px0, c.y1, c.x2, LV_TEXT_ALIGN_LEFT, LV_OPA_60);
#define Y(ma) (y1 - (int32_t)((int64_t)((ma) + bottom) * ph / (top + bottom)))
	zero = Y(0);
	draw_line(layer, px0, zero, px0 + w - 1, zero, lv_color_white(), LV_OPA_30, 1, false);
	draw_line(layer, px0, Y(top), px0 + w - 1, Y(top), lv_color_white(), LV_OPA_20, 1, true);
	draw_line(layer, px0, Y(top / 2), px0 + w - 1, Y(top / 2), lv_color_white(), LV_OPA_20, 1, true);
	snprintf(buf, sizeof(buf), "%d", top);
	draw_text(layer, buf, c.x1, Y(top) - lh / 2, px0 - 6, LV_TEXT_ALIGN_RIGHT, LV_OPA_60);
	snprintf(buf, sizeof(buf), "%d", top / 2);
	draw_text(layer, buf, c.x1, Y(top / 2) - lh / 2, px0 - 6, LV_TEXT_ALIGN_RIGHT, LV_OPA_60);
	draw_text(layer, "0", c.x1, zero - lh / 2, px0 - 6, LV_TEXT_ALIGN_RIGHT, LV_OPA_60);
	if (bottom) {
		snprintf(buf, sizeof(buf), "%d", -bottom);
		draw_text(layer, buf, c.x1, Y(-bottom) - lh / 2, px0 - 6, LV_TEXT_ALIGN_RIGHT, LV_OPA_60);
	}
	/* a minute a mark */
	for (i = 0; i <= LIVE_SPAN_MS / 60000; i++) {
		int32_t x = px0 + (w - 1) - (int32_t)((int64_t)i * 60000 * (w - 1) / LIVE_SPAN_MS);

		draw_line(layer, x, y0, x, y1, lv_color_white(), LV_OPA_10, 1, false);
		if (i)
			snprintf(buf, sizeof(buf), "-%d %s", (int)i, tr(S_UNIT_MIN));
		else
			snprintf(buf, sizeof(buf), "%s", tr(S_BATT_NOW));
		draw_text(layer, buf, x - 50, y1 + 2, x + (i ? 50 : 0), i ? LV_TEXT_ALIGN_CENTER
								    : LV_TEXT_ALIGN_RIGHT, LV_OPA_60);
	}
	/* the mean of the last minute, dashed */
	draw_line(layer, px0, Y(mean), px0 + w - 1, Y(mean), COLOR_LINE, LV_OPA_50, 1, true);
	for (i = 0; i < in->nlive; i++) {
		const struct battlog_sample *s = &in->live[i];
		int32_t x;

		if (s->ms + LIVE_SPAN_MS < now)
			continue;
		x = px0 + (w - 1) - (int32_t)((int64_t)(now - s->ms) * (w - 1) / LIVE_SPAN_MS);
		pts[n].x = x;
		pts[n++].y = Y(LV_MAX(LV_MIN(-s->ma, top), -bottom));
	}
	if (n == 1) {
		pts[1] = pts[0];
		pts[1].x++;
		n = 2;
	}
	draw_poly(layer, pts, n, COLOR_LINE, false);
#undef Y
}

static void show_live_text(struct battery_view *v, const struct battlog_info *in)
{
	char buf[160];
	int mean, lo, hi, mean5, lo5, hi5;
	size_t n;

	if (!live_stats(in, 0, &mean, &lo, &hi)) {
		ui_set_text(v->live_text, "");
		return;
	}
	n = (size_t)snprintf(buf, sizeof(buf), "%s %d   ", tr(S_BATT_NOW), mean);
	if (live_stats(in, LIVE_MEAN_MS, &mean, &lo, &hi)) {
		n += (size_t)snprintf(buf + n, sizeof(buf) - n, tr(S_BATT_AVG_FMT), 1);
		n += (size_t)snprintf(buf + n, sizeof(buf) - n, " %d   ", mean);
	}
	if (live_stats(in, LIVE_MEAN2_MS, &mean5, &lo5, &hi5) && n < sizeof(buf)) {
		n += (size_t)snprintf(buf + n, sizeof(buf) - n, tr(S_BATT_AVG_FMT), 5);
		n += (size_t)snprintf(buf + n, sizeof(buf) - n, " %d   %s %d   %s %d %s", mean5,
				      tr(S_BATT_MIN), lo5, tr(S_BATT_MAX), hi5, tr(S_UNIT_MA));
	}
	ui_set_text(v->live_text, buf);
}

/* ---- the totals and the usage ---------------------------------------------------- */

static void show_summary(struct battery_view *v, const struct battlog_info *in)
{
	char buf[240], a[32], b[32], d[32], s[16], since[48], off[32];

	fmt_clock(a, sizeof(a), in->from_t);
	if (in->since_full)
		snprintf(since, sizeof(since), "%s", tr(S_BATT_SINCE_FULL));
	else
		snprintf(since, sizeof(since), tr(S_BATT_SINCE_FMT), a);
	fmt_dur(a, sizeof(a), in->now_t - in->from_t);
	fmt_mah(b, sizeof(b), in->drained_uah);
	fmt_share(s, sizeof(s), in->drained_uah, in->full_mah);
	fmt_dur(d, sizeof(d), in->screen_s);
	/* what follows counts off the charger only: said so, with how long that was */
	fmt_dur(off, sizeof(off), in->awake_s + in->sleep_s);
	snprintf(buf, sizeof(buf), "%s: %s   %s %s: %s %s%s%s%s, %s %s", since, a,
		 tr(S_BATT_OFF_CHARGER), off, tr(S_BATT_USED), b, s[0] ? " (" : "", s, s[0] ? ")" : "",
		 tr(S_BATT_SCREEN_ON), d);
	if (in->sleep_s) {
		fmt_dur(d, sizeof(d), in->sleep_s);
		snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), ", %s %s", tr(S_BATT_ASLEEP), d);
	}
	ui_set_text(v->summary, buf);
}

static void row_set(struct row *r, const char *name, const char *time, const char *mah,
		    const char *pct, int bar_pct, bool title)
{
	lv_obj_set_hidden(r->obj, false);
	ui_set_text(r->name, name);
	ui_set_text(r->time, time);
	ui_set_text(r->mah, mah);
	ui_set_text(r->pct, pct);
	set_color(r->name, title ? UI_COLOR_DIM : lv_color_white());
	set_color(r->time, title ? UI_COLOR_DIM : lv_color_white());
	set_color(r->mah, title ? UI_COLOR_DIM : lv_color_white());
	set_color(r->pct, title ? UI_COLOR_DIM : lv_color_white());
	lv_obj_set_hidden(r->bar, bar_pct <= 0);
	if (bar_pct > 0)
		lv_obj_set_width(r->bar, LV_PCT(LV_MIN(bar_pct, 100)));
}

static const char *use_name(const struct battlog_use *u, char *buf, size_t size)
{
	static const enum str_id names[BATTLOG_STATES] = {
		[BATTLOG_MENU] = S_BATT_MENU, [BATTLOG_GAME] = S_BATT_GAME,
		[BATTLOG_SCREEN_OFF] = S_BATT_SCREEN_OFF, [BATTLOG_SLEEP] = S_BATT_SLEEP,
		[BATTLOG_OFF] = S_BATT_OFF,
	};
	struct game_ref g;

	if (u->state == BATTLOG_GAME && u->game[0]) {
		if (game_find(u->game, &g))
			snprintf(buf, size, "%s", game_title(g));
		else
			snprintf(buf, size, "%s %s", tr(S_BATT_GAME), u->game);
		return buf;
	}
	return u->state < BATTLOG_STATES ? tr(names[u->state]) : "?";
}

static void show_uses(struct battery_view *v, const struct battlog_info *in)
{
	char name[96], t[32], m[32], p[16];
	uint32_t top = 1;
	int i, r = 0;

	row_set(&v->rows[r++], tr(S_BATT_USES), tr(S_BATT_COL_TIME), tr(S_UNIT_MAH), "%", 0, true);
	for (i = 0; i < in->nuses; i++)
		top = LV_MAX(top, in->uses[i].uah);
	if (!in->nuses)
		row_set(&v->rows[r++], tr(S_BATT_NOTHING), "", "", "", 0, false);
	for (i = 0; i < in->nuses; i++) {
		const struct battlog_use *u = &in->uses[i];

		fmt_dur(t, sizeof(t), u->dur_s);
		fmt_mah(m, sizeof(m), u->uah);
		fmt_share(p, sizeof(p), u->uah, in->full_mah);
		row_set(&v->rows[r++], use_name(u, name, sizeof(name)), t, m, p,
			(int)((uint64_t)u->uah * 100 / top), false);
	}

	row_set(&v->rows[r++], tr(S_BATT_PROCS), tr(S_BATT_COL_CPU), tr(S_UNIT_MAH), "%", 0, true);
	top = LV_MAX(1u, in->idle_uah);
	for (i = 0; i < in->nprocs; i++)
		top = LV_MAX(top, in->procs[i].uah);
	if (in->nprocs) {
		fmt_mah(m, sizeof(m), in->idle_uah);
		fmt_share(p, sizeof(p), in->idle_uah, in->full_mah);
		row_set(&v->rows[r++], tr(S_BATT_IDLE), "", m, p, (int)((uint64_t)in->idle_uah * 100 / top),
			false);
	}
	for (i = 0; i < in->nprocs; i++) {
		const struct battlog_proc *q = &in->procs[i];
		const char *pn = !strcmp(q->name, BATTLOG_KERNEL) ? tr(S_BATT_KERNEL)
			       : !strcmp(q->name, BATTLOG_OTHER) ? tr(S_BATT_OTHER) : q->name;

		fmt_dur(t, sizeof(t), q->cpu_s);
		fmt_mah(m, sizeof(m), q->uah);
		fmt_share(p, sizeof(p), q->uah, in->full_mah);
		row_set(&v->rows[r++], pn, t, m, p, (int)((uint64_t)q->uah * 100 / top), false);
	}
	for (; r < ROWS; r++)
		if (!lv_obj_is_hidden(v->rows[r].obj))
			lv_obj_set_hidden(v->rows[r].obj, true);
}

static void set_footer(struct battery_view *v)
{
	if (v->tab == TAB_USE)
		footer_set(v->footer, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_BATT_TABS),
			   LV_SYMBOL_UP LV_SYMBOL_DOWN, tr(S_TASKS_SCROLL), "B", tr(S_BACK), NULL);
	else
		footer_set(v->footer, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_BATT_TABS), "B", tr(S_BACK),
			   NULL);
}

static void show(struct battery_view *v, const struct gui_ctx *c)
{
	const struct battlog_info *in = &c->battery.info;

	if (!c->battery.available || (c->battery.seq && !in->battery)) {
		ui_set_text(v->status, tr(S_BATT_NONE));
		return;
	}
	if (!c->battery.seq) {
		if (!v->have)
			ui_set_text(v->status, tr(S_BATT_READING));
		return;
	}
	v->info = *in;
	v->have = true;
	show_top(v, in);
	show_summary(v, in);
	show_live_text(v, in);
	show_uses(v, in);
	lv_obj_invalidate(v->graph);
	lv_obj_invalidate(v->live);
}

/* ---- buttons ---------------------------------------------------------------------- */

static void switch_tab(struct battery_view *v, int dir)
{
	v->tab = (enum tab)(((int)v->tab + dir + TAB_COUNT) % TAB_COUNT);
	show_tabs(v);
	set_footer(v);
}

static void on_input(const struct gp_event *ev, void *ud)
{
	struct battery_view *v = ud;

	if (ev->type != GP_EV_BUTTON || !ev->pressed)
		return;
	switch (ev->code) {
	case GP_LEFT:
	case GP_L1:
		if (!ev->repeat)
			switch_tab(v, -1);
		break;
	case GP_RIGHT:
	case GP_R1:
		if (!ev->repeat)
			switch_tab(v, 1);
		break;
	case GP_UP:
	case GP_DOWN:
		if (v->tab == TAB_USE)
			lv_obj_scroll_by_bounded(v->list, 0, ev->code == GP_UP ? v->row_h : -v->row_h,
						 LV_ANIM_OFF);
		break;
	case GP_B:
		if (!ev->repeat)
			gui_action_post(ACT_BACK, 0);
		break;
	default:
		break;
	}
}

/* ---- the widget ----------------------------------------------------------------------- */

static lv_obj_t *page_new(lv_obj_t *parent)
{
	lv_obj_t *p = lv_obj_create(parent);

	lv_obj_remove_style_all(p);
	lv_obj_set_width(p, LV_PCT(100));
	lv_obj_set_flex_grow(p, 1);
	lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(p, 2, 0);
	lv_obj_set_scrollable(p, false);
	return p;
}

static lv_obj_t *drawing_new(lv_obj_t *parent, lv_event_cb_t draw, struct battery_view *v)
{
	lv_obj_t *g = lv_obj_create(parent);

	lv_obj_remove_style_all(g);
	lv_obj_set_width(g, LV_PCT(100));
	lv_obj_set_flex_grow(g, 1);
	lv_obj_set_clickable(g, false);
	lv_obj_set_scrollable(g, false);
	lv_obj_add_event_cb(g, draw, LV_EVENT_DRAW_MAIN_END, v);
	return g;
}

static void build_rows(struct battery_view *v)
{
	int32_t tw = ui_px(84), mw = ui_px(76), pw = ui_px(44);
	int r;

	for (r = 0; r < ROWS; r++) {
		struct row *row = &v->rows[r];

		row->obj = line_new(v->list, ui_px(6));
		lv_obj_set_height(row->obj, v->row_h);
		row->bar = lv_obj_create(row->obj);
		lv_obj_remove_style_all(row->bar);
		lv_obj_set_floating(row->bar, true);
		lv_obj_set_height(row->bar, LV_PCT(100));
		lv_obj_set_style_bg_color(row->bar, COLOR_LINE, 0);
		lv_obj_set_style_bg_opa(row->bar, LV_OPA_20, 0);
		lv_obj_set_style_radius(row->bar, 2, 0);
		row->name = text_new(row->obj, FONT, 0, false);
		row->time = text_new(row->obj, FONT, tw, true);
		row->mah = text_new(row->obj, FONT, mw, true);
		row->pct = text_new(row->obj, FONT, pw, true);
		lv_obj_set_hidden(row->obj, true);
	}
}

static void *battery_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct battery_view *v = calloc(1, sizeof(*v));
	lv_obj_t *scr, *top;
	int i;

	(void)parent;
	if (!v)
		return NULL;
	v->row_h = lv_font_get_line_height(FONT) + 4;
	scr = console_screen(LV_SYMBOL_CHARGE, tr(S_BATT));
	v->body = screen_body(scr);
	lv_obj_set_style_pad_row(v->body, 3, 0);

	top = line_new(v->body, ui_px(8));
	v->icon = battery_icon_create(top);
	v->level = text_new(top, UI_FONT_MID, 0, false);
	lv_obj_set_flex_grow(v->level, 0);
	lv_obj_set_width(v->level, LV_SIZE_CONTENT);
	v->status = text_new(top, UI_FONT_SMALL, 0, false);
	/* the numbers, the tabs at their right: the status has the whole line */
	top = line_new(v->body, ui_px(10));
	v->numbers = text_new(top, FONT, 0, false);
	set_color(v->numbers, UI_COLOR_DIM);
	for (i = 0; i < TAB_COUNT; i++) {
		v->tabs[i] = text_new(top, UI_FONT_SMALL, 0, false);
		lv_obj_set_flex_grow(v->tabs[i], 0);
		lv_obj_set_width(v->tabs[i], LV_SIZE_CONTENT);
		lv_label_set_text(v->tabs[i], tr(tab_names[i]));
		lv_obj_set_style_border_side(v->tabs[i], LV_BORDER_SIDE_BOTTOM, 0);
		lv_obj_set_style_border_color(v->tabs[i], UI_COLOR_ACCENT, 0);
		lv_obj_set_height(v->tabs[i], lv_font_get_line_height(UI_FONT_SMALL) + 3);
	}

	for (i = 0; i < TAB_COUNT; i++)
		v->pages[i] = page_new(v->body);
	v->graph = drawing_new(v->pages[TAB_LEVEL], level_draw, v);
	v->summary = text_new(v->pages[TAB_LEVEL], FONT, 0, false);
	lv_obj_set_flex_grow(v->summary, 0);
	lv_obj_set_width(v->summary, LV_PCT(100));
	lv_label_set_long_mode(v->summary, LV_LABEL_LONG_MODE_WRAP);	/* two lines on a narrow screen */
	lv_obj_set_height(v->summary, LV_SIZE_CONTENT);
	set_color(v->summary, UI_COLOR_DIM);
	v->live = drawing_new(v->pages[TAB_CURRENT], live_draw, v);
	v->live_text = text_new(v->pages[TAB_CURRENT], FONT, 0, false);
	lv_obj_set_flex_grow(v->live_text, 0);
	lv_obj_set_width(v->live_text, LV_PCT(100));
	lv_label_set_long_mode(v->live_text, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_height(v->live_text, LV_SIZE_CONTENT);
	set_color(v->live_text, UI_COLOR_DIM);
	v->list = lv_obj_create(v->pages[TAB_USE]);
	lv_obj_remove_style_all(v->list);
	lv_obj_set_width(v->list, LV_PCT(100));
	lv_obj_set_flex_grow(v->list, 1);
	lv_obj_set_flex_flow(v->list, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scrollbar_mode(v->list, LV_SCROLLBAR_MODE_AUTO);
	lv_obj_set_scroll_dir(v->list, LV_DIR_VER);
	build_rows(v);

	v->footer = footer_create(scr);
	show_tabs(v);
	set_footer(v);
	view_input_grab(on_input, v);
	*root = scr;
	return v;
}

static void battery_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	(void)changed;
	show(self, c);
}

static void battery_deinit(void *self)
{
	view_input_release(self);
	free(self);
}

const struct widget_ops battery_screen = {
	.name = "battery",
	.deps = CTX_BATTERY,
	.init = battery_init,
	.update = battery_update,
	.deinit = battery_deinit,
};
