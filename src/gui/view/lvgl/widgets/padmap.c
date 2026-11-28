/*
 * The device drawn for the controls screen (B7, its layout B-2's review 4):
 * its body, the screen, the D-pad, the sticks, X Y A B, the shoulder
 * buttons, F1..F6 under the screen, Select and Start of an external pad,
 * all of primitives (no pictures), only the buttons the device has. Two
 * shapes: the GO Ultra's (on its side, a stick under the D-pad and one
 * under X Y A B), and the Go Advance's (upright, one stick) when the
 * device has no right stick; an external pad is drawn as the device.
 *
 * With labels (ui_padmap_create(..., true): a big screen) the device takes
 * the middle of the object, as large as its labels let it be (the largest
 * of device_parts[] of its width that cuts none, as tall as the object
 * lets), and each control says what it does in the game in a
 * column beside it, in the hint line's (small) font: the controls of the
 * left half in the column from the object's left edge to the device, the
 * others in the column from the device to the object's right edge. In a
 * column the labels go in the order of their controls from the top down
 * (one row of the D-pad from the outside in), each as near its control's
 * height as the ones above it let, never on each other and never out of
 * the object; between two labels a gap (label_gap()) larger than between
 * the lines of one, so a label of two lines reads as one (B-2's recheck).
 * A thin straight leader from the label to the control: as the order of
 * the labels is the order of the controls along the column, no two leaders
 * cross; a leader that would run across another control drawn (Select's
 * from beside the left stick) bends over it, or under it (leader_route()).
 * A label longer than its column
 * takes two lines while the column has room to spare, the longest first,
 * then three for one that two do not hold; only then is it cut with dots
 * (the whole of it is on the screen's hint line when its row has the
 * focus). More labels than lines, or labels cut that its room would let
 * be whole: what bare_app keeps (grey: the minimise button, the quick
 * menu, the volume) goes first; then the column's labels take the compact
 * font; never out of the object.
 *
 * Without labels (a small screen) the drawing alone; the screen's hint line
 * says the action.
 *
 * The control of the row in focus is filled in the accent colour all over
 * (a stick: its whole circle), its label in the accent colour with a
 * thicker leader.
 *
 * BARE_APP_UI_CHECK=1: the labels drawn are measured as the labels of
 * LVGL are (widgets/list.c, ui_list_texts()): each within its column and
 * the object, its text within its lines; a leader across a control drawn
 * is logged as "ui-check: ...". Tests: each label and the focus logged at
 * the debug level ("padmap: ...").
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"

#define CTLS (GP_COUNT + 2)	/* the buttons, then the left and the right stick */
#define LABEL_MAX 96
/* The device's part of the object's width with labels: the largest of these
 * that cuts no label (else the one that cuts fewest) */
static const float device_parts[] = { 0.72f, 0.66f, 0.60f, 0.54f, 0.48f, 0.42f };
#define PARTS ((int)(sizeof(device_parts) / sizeof(device_parts[0])))
#define COLOR_BODY lv_color_hex(0x1c2029)
#define COLOR_KEY lv_color_hex(0x2f3541)
#define COLOR_LEADER lv_color_hex(0x4a505c)
#define COLOR_INK lv_color_hex(0x101216)

enum shape { RECT, ROUND, STICK };

struct spot {
	int8_t ctl;
	enum shape shape;
	float x, y, w, h;	/* units of the drawing; ROUND, STICK: the middle, w the diameter */
	const char *text;	/* on the control */
};

struct layout {
	float w, h;		/* the drawing, units */
	float body[4], screen[4];
	const struct spot *spots;
	int n;
};

#define DPAD(cx, cy)                                                                                   \
	{ GP_UP, RECT, (cx) - 2.5f, (cy) - 8.0f, 5, 5.5f, NULL },                                     \
	{ GP_DOWN, RECT, (cx) - 2.5f, (cy) + 2.5f, 5, 5.5f, NULL },                                   \
	{ GP_LEFT, RECT, (cx) - 8.0f, (cy) - 2.5f, 5.5f, 5, NULL },                                   \
	{ GP_RIGHT, RECT, (cx) + 2.5f, (cy) - 2.5f, 5.5f, 5, NULL }
#define FACE(cx, cy)                                                                                   \
	{ GP_X, ROUND, (cx), (cy) - 6, 6, 6, "X" }, { GP_B, ROUND, (cx), (cy) + 6, 6, 6, "B" },       \
	{ GP_Y, ROUND, (cx) - 6, (cy), 6, 6, "Y" }, { GP_A, ROUND, (cx) + 6, (cy), 6, 6, "A" }

/* The GO Ultra, on its side */
static const struct spot ogu_spots[] = {
	{ GP_L2, RECT, 6, 0, 16, 2.8f, "L2" }, { GP_L1, RECT, 6, 3.1f, 16, 2.8f, "L1" },
	{ GP_R2, RECT, 78, 0, 16, 2.8f, "R2" }, { GP_R1, RECT, 78, 3.1f, 16, 2.8f, "R1" },
	DPAD(14, 22), FACE(86, 22),
	{ GP_COUNT, STICK, 14, 45, 12, 12, NULL }, { GP_COUNT + 1, STICK, 86, 45, 12, 12, NULL },
	{ GP_SELECT, RECT, 41, 43.2f, 6, 2.4f, NULL }, { GP_START, RECT, 53, 43.2f, 6, 2.4f, NULL },
	{ GP_F1, RECT, 33, 47, 5, 3.6f, "F1" }, { GP_F2, RECT, 38.8f, 47, 5, 3.6f, "F2" },
	{ GP_F3, RECT, 44.6f, 47, 5, 3.6f, "F3" }, { GP_F4, RECT, 50.4f, 47, 5, 3.6f, "F4" },
	{ GP_F5, RECT, 56.2f, 47, 5, 3.6f, "F5" }, { GP_F6, RECT, 62, 47, 5, 3.6f, "F6" },
};

static const struct layout ogu_layout = {
	100, 62, { 0, 6, 100, 56 }, { 29, 11, 42, 29 }, ogu_spots, (int)(sizeof(ogu_spots) / sizeof(ogu_spots[0])),
};

/* The Go Advance, upright, one stick */
static const struct spot oga_spots[] = {
	{ GP_L2, RECT, 3, 0, 13, 2.8f, "L2" }, { GP_L1, RECT, 3, 3.1f, 13, 2.8f, "L1" },
	{ GP_R2, RECT, 48, 0, 13, 2.8f, "R2" }, { GP_R1, RECT, 48, 3.1f, 13, 2.8f, "R1" },
	{ GP_F1, RECT, 6, 52, 6.5f, 3.6f, "F1" }, { GP_F2, RECT, 14.5f, 52, 6.5f, 3.6f, "F2" },
	{ GP_F3, RECT, 23, 52, 6.5f, 3.6f, "F3" }, { GP_F4, RECT, 34.5f, 52, 6.5f, 3.6f, "F4" },
	{ GP_F5, RECT, 43, 52, 6.5f, 3.6f, "F5" }, { GP_F6, RECT, 51.5f, 52, 6.5f, 3.6f, "F6" },
	DPAD(15, 68), FACE(49, 68),
	{ GP_SELECT, RECT, 24, 60, 6, 2.4f, NULL }, { GP_START, RECT, 34, 60, 6, 2.4f, NULL },
	{ GP_COUNT, STICK, 32, 86, 12, 12, NULL },
};

static const struct layout oga_layout = {
	64, 100, { 0, 6, 64, 94 }, { 6, 11, 52, 37 }, oga_spots, (int)(sizeof(oga_spots) / sizeof(oga_spots[0])),
};

/* A label as laid out: its control, where it goes, what of it is shown */
struct callout {
	int ctl;
	int32_t ax, ay;		/* the control's edge towards the column: the order */
	lv_area_t area;		/* the control drawn */
	bool round;
	int32_t tx, ty;		/* the leader's end on the control (leader_end()) */
	int32_t y;		/* the label's top */
	int lines;		/* 1 to 3 */
	int bends;		/* the leader goes by k[0..bends) round a control */
	lv_point_t k[2];
	const lv_font_t *font;
	char text[LABEL_MAX + 8];	/* shown: whole, or cut with dots */
};

struct side {
	int n;
	struct callout c[CTLS];
	int32_t x1, x2;		/* the column */
	bool right;
};

struct frame {
	float s;		/* pixels a unit */
	float x0, y0;		/* the drawing's (0, 0) */
	lv_area_t area;		/* the object's */
};

struct padmap {
	const struct layout *lay;
	bool labels;
	uint32_t present;	/* GP_BIT of the buttons drawn; the sticks: sticks */
	bool sticks[2];
	char label[CTLS][LABEL_MAX];
	bool kept[CTLS];	/* bare_app's, not the game's: grey */
	int focus;		/* a ctl, -1 none */
	/* the layout as last arranged (arrange()): it depends on the object's
	 * area and the labels, not on the focus (a key that moves it only
	 * repaints) */
	bool laid;
	struct frame laid_f;
	struct side laid_sides[2];
};

/* ---- geometry ------------------------------------------------------------------ */

static struct frame frame_of(lv_obj_t *obj, const struct padmap *pm, float part)
{
	struct frame f;
	int32_t w, h;
	float dw;

	lv_obj_get_coords(obj, &f.area);
	w = lv_area_get_width(&f.area);
	h = lv_area_get_height(&f.area);
	/* with labels the device takes the middle, the columns the sides */
	dw = pm->labels ? w * part : (float)w;
	f.s = LV_MIN(dw / pm->lay->w, (float)h / pm->lay->h);
	f.x0 = f.area.x1 + (w - pm->lay->w * f.s) / 2;
	f.y0 = f.area.y1 + (h - pm->lay->h * f.s) / 2;
	return f;
}

static lv_area_t box(const struct frame *f, float x, float y, float w, float h)
{
	lv_area_t a = {
		(int32_t)(f->x0 + x * f->s + 0.5f), (int32_t)(f->y0 + y * f->s + 0.5f),
		(int32_t)(f->x0 + (x + w) * f->s + 0.5f) - 1, (int32_t)(f->y0 + (y + h) * f->s + 0.5f) - 1,
	};

	return a;
}

static lv_area_t spot_area(const struct frame *f, const struct spot *sp)
{
	if (sp->shape == RECT)
		return box(f, sp->x, sp->y, sp->w, sp->h);
	return box(f, sp->x - sp->w / 2, sp->y - sp->h / 2, sp->w, sp->h);
}

static bool drawn(const struct padmap *pm, int ctl)
{
	if (ctl >= GP_COUNT)
		return pm->sticks[ctl - GP_COUNT];
	return pm->present & GP_BIT(ctl);
}

/* ---- the labels' layout --------------------------------------------------------- */

static int32_t width_of(const char *t, const lv_font_t *font)
{
	lv_point_t p;

	lv_text_get_size(&p, t, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	return p.x;
}

/* t broken into lines of w pixels between words only (at spaces, never
 * after a bracket or a comma: LVGL's own breaking would start a line with
 * ", назад"), the spaces broken at made '\n' in out if not NULL: how many
 * lines; 0 if a word is wider than w (it would be broken inside: a cut) */
static int wrap_words(const char *t, const lv_font_t *font, int32_t w, char *out, size_t size)
{
	char line[LABEL_MAX + 8];
	size_t len = 0;
	int lines = 1;

	if (out)
		snprintf(out, size, "%s", t);
	line[0] = '\0';
	for (const char *p = t; *p;) {
		size_t n = strcspn(p, " "), at = (size_t)(p - t);
		char word[LABEL_MAX + 8];

		if (n >= sizeof(word))
			return 0;
		memcpy(word, p, n);
		word[n] = '\0';
		if (width_of(word, font) > w)
			return 0;
		if (len && len + 1 + n < sizeof(line)) {
			char with[2 * (LABEL_MAX + 8) + 1];

			snprintf(with, sizeof(with), "%s %s", line, word);
			if (width_of(with, font) <= w) {
				memcpy(line, with, len + 1 + n + 1);	/* it fits: checked above */
				len = strlen(line);
			} else {
				lines++;
				if (out && at > 0 && at - 1 < size)
					out[at - 1] = '\n';	/* the space before the word */
				snprintf(line, sizeof(line), "%s", word);
				len = n;
			}
		} else {
			snprintf(line, sizeof(line), "%s", word);
			len = n;
		}
		p += n;
		if (*p == ' ')
			p++;	/* one space between words: the one broken at */
	}
	return lines;
}

/* shown (a label as fit() made it) is not all of label */
static bool is_cut(const char *shown, const char *label)
{
	for (; *shown && *label; shown++, label++)
		if (*shown != *label && !(*shown == '\n' && *label == ' '))
			return true;
	return *shown || *label;
}

/* t in lines lines of w pixels, broken between words only */
static bool fits(const char *t, const lv_font_t *font, int32_t w, int lines)
{
	int n;

	if (lines == 1)
		return width_of(t, font) <= w;
	n = wrap_words(t, font, w, NULL, 0);
	return n > 0 && n <= lines;
}

/* t in at most lines lines of w pixels: whole, else cut with dots; broken
 * into its lines at spaces ('\n') */
static void fit(char *out, size_t size, const char *t, const lv_font_t *font, int32_t w, int lines)
{
	char cut[LABEL_MAX + 8];
	size_t n;

	snprintf(cut, sizeof(cut), "%s", t);
	if (!fits(cut, font, w, lines))
		for (n = strlen(cut); n > 0;) {
			do
				n--;
			while (n > 0 && ((unsigned char)cut[n] & 0xc0) == 0x80);
			while (n > 0 && cut[n - 1] == ' ')
				n--;
			snprintf(cut + n, sizeof(cut) - n, "\xe2\x80\xa6");
			if (fits(cut, font, w, lines))
				break;
		}
	if (lines > 1)
		wrap_words(cut, font, w, out, size);
	else
		snprintf(out, size, "%s", cut);
}

/* Between two labels a gap; the lines of one label drawn closer than the
 * font's line height (by label_tight(): its room stays lines x the line
 * height, the text in its middle), so that a label of two lines reads as one */
static int32_t label_gap(const lv_font_t *font)
{
	return LV_MAX(lv_font_get_line_height(font) / 6, 2);
}

static int32_t label_tight(const lv_font_t *font)
{
	return lv_font_get_line_height(font) / 5;
}

#define LINES_MAX 3

/* The labels of one side in lines of font: true if they fit the height */
static bool side_fit(struct side *s, const struct padmap *pm, const lv_font_t *font, int32_t height)
{
	int32_t lh = lv_font_get_line_height(font), w = s->x2 - s->x1 + 1;
	int32_t used = s->n * lh + (s->n > 1 ? (s->n - 1) * label_gap(font) : 0);

	if (used > height)
		return false;
	/* one line each; two for the longest that need them while there is
	 * room, then three for those two do not hold */
	for (int i = 0; i < s->n; i++) {
		s->c[i].font = font;
		s->c[i].lines = 1;
	}
	for (int lines = 2; lines <= LINES_MAX; lines++)
		while (used + lh <= height) {
			int best = -1;
			int32_t most = 0;

			for (int i = 0; i < s->n; i++) {
				const char *t = pm->label[s->c[i].ctl];
				int32_t need = width_of(t, font);

				if (s->c[i].lines == lines - 1 && !fits(t, font, w, lines - 1) && need > most) {
					most = need;
					best = i;
				}
			}
			if (best < 0)
				break;
			s->c[best].lines = lines;
			used += lh;
		}
	for (int i = 0; i < s->n; i++)
		fit(s->c[i].text, sizeof(s->c[i].text), pm->label[s->c[i].ctl], font, w, s->c[i].lines);
	return true;
}

static int32_t label_h(const struct callout *c)
{
	return c->lines * lv_font_get_line_height(c->font);
}

/* Where a label's leader starts: at the column's edge towards the device,
 * at the middle of the label whose top is y */
static void leader_start(const struct side *s, const struct callout *c, int32_t y, int32_t *x0, int32_t *y0)
{
	*x0 = s->right ? s->x1 - ui_px(3) : s->x2 + ui_px(3);
	*y0 = y + label_h(c) / 2;
}

/* The segment (x0, y0)-(x1, y1) misses the spot drawn as a: by more than
 * pad pixels (a round one by its circle) */
static bool misses(const struct spot *sp, lv_area_t a, int32_t pad, float x0, float y0, float x1, float y1)
{
	float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;

	if (sp->shape != RECT) {
		float cx = (a.x1 + a.x2) / 2.0f, cy = (a.y1 + a.y2) / 2.0f, r = (a.x2 - a.x1 + 1) / 2.0f + pad;
		float t = len2 > 0 ? ((cx - x0) * dx + (cy - y0) * dy) / len2 : 0;
		float px, py;

		t = LV_CLAMP(0.0f, t, 1.0f);
		px = x0 + t * dx - cx;
		py = y0 + t * dy - cy;
		return px * px + py * py > r * r;
	}
	/* a rectangle grown by pad: the segment's samples outside it (a pixel
	 * apart: as fine as it is drawn) */
	a.x1 -= pad;
	a.y1 -= pad;
	a.x2 += pad;
	a.y2 += pad;
	for (int k = 0, n = (int)LV_MAX(LV_ABS(dx), LV_ABS(dy)) + 1; k <= n; k++) {
		float x = x0 + dx * k / n, y = y0 + dy * k / n;

		if (x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2)
			return false;
	}
	return true;
}

/* How near a leader may pass another control: not touching it */
#define LEADER_PAD 1

/* The segment runs across no control drawn but ctl; the first one it
 * crosses in *across (its index in the layout) if not */
static bool segment_clear(const struct padmap *pm, const struct frame *f, int ctl, int32_t x0, int32_t y0,
			  int32_t x1, int32_t y1, int *across)
{
	for (int i = 0; i < pm->lay->n; i++) {
		const struct spot *sp = &pm->lay->spots[i];

		if (sp->ctl == ctl || !drawn(pm, sp->ctl) ||
		    misses(sp, spot_area(f, sp), LEADER_PAD, (float)x0, (float)y0, (float)x1, (float)y1))
			continue;
		if (across)
			*across = i;
		return false;
	}
	return true;
}

/* c's leader as drawn (its points: the start, the bends, the control)
 * runs across no control but its own; the first one it crosses in *across
 * if not */
static bool leader_clear(const struct padmap *pm, const struct frame *f, const struct side *s,
			 const struct callout *c, int *across)
{
	lv_point_t pt[4];
	int n = 0;

	leader_start(s, c, c->y, &pt[0].x, &pt[0].y);
	for (n = 1; n <= c->bends; n++)
		pt[n] = c->k[n - 1];
	pt[n] = (lv_point_t){ c->tx, c->ty };
	for (int i = 0; i < n; i++)
		if (!segment_clear(pm, f, c->ctl, pt[i].x, pt[i].y, pt[i + 1].x, pt[i + 1].y, across))
			return false;
	return true;
}

/* Where c's leader may end on its control, the likeliest first: a round
 * one at the point of its circle towards the label, then its top, bottom,
 * the side towards the column; a key from above or below its label at the
 * middle of its top or bottom edge (not by a corner, past its neighbours:
 * F2's beside F1), then the middle of its edge towards the column, then
 * the other of top and bottom. How many in end[] */
static int leader_ends(const struct side *s, const struct callout *c, lv_point_t end[4])
{
	int32_t x0, y0, cx = (c->area.x1 + c->area.x2) / 2, cy = (c->area.y1 + c->area.y2) / 2;
	lv_point_t top = { cx, c->area.y1 }, bottom = { cx, c->area.y2 }, side = { c->ax, cy };
	int n = 0;

	leader_start(s, c, c->y, &x0, &y0);
	if (c->round) {
		float dx = (float)(x0 - cx), dy = (float)(y0 - cy), d = sqrtf(dx * dx + dy * dy);
		float r = (c->area.x2 - c->area.x1 + 1) / 2.0f;

		if (d > 0)
			end[n++] = (lv_point_t){ cx + (int32_t)(dx * r / d), cy + (int32_t)(dy * r / d) };
		end[n++] = top;
		end[n++] = bottom;
		end[n++] = side;
	} else if (y0 > c->area.y2) {
		end[n++] = bottom;
		end[n++] = side;
		end[n++] = top;
	} else if (y0 < c->area.y1) {
		end[n++] = top;
		end[n++] = side;
		end[n++] = bottom;
	} else {
		end[n++] = side;
		end[n++] = y0 < cy ? top : bottom;
		end[n++] = y0 < cy ? bottom : top;
	}
	return n;
}

/* The controls drawn together with spot at (touching it, or one that does:
 * the D-pad, the face buttons, F1..F6, a shoulder's two) but ctl, as one
 * rectangle: what a bent leader goes round */
static lv_area_t cluster_area(const struct padmap *pm, const struct frame *f, int at, int ctl)
{
	lv_area_t a = spot_area(f, &pm->lay->spots[at]);
	int32_t near = ui_px(3) + 1;
	bool grew = true;

	while (grew) {
		grew = false;
		for (int i = 0; i < pm->lay->n; i++) {
			const struct spot *sp = &pm->lay->spots[i];
			lv_area_t b = spot_area(f, sp);

			if (sp->ctl == ctl || !drawn(pm, sp->ctl) || (b.x1 >= a.x1 && b.x2 <= a.x2 && b.y1 >= a.y1 &&
								    b.y2 <= a.y2))
				continue;
			if (b.x1 > a.x2 + near || b.x2 < a.x1 - near || b.y1 > a.y2 + near || b.y2 < a.y1 - near)
				continue;
			a.x1 = LV_MIN(a.x1, b.x1);
			a.y1 = LV_MIN(a.y1, b.y1);
			a.x2 = LV_MAX(a.x2, b.x2);
			a.y2 = LV_MAX(a.y2, b.y2);
			grew = true;
		}
	}
	return a;
}

/* The leader straight to the first of its ends (leader_ends()) it reaches
 * crossing no other control; if none, round the control it would cross:
 * over it (by a point above its middle, else by its two upper corners from
 * the near one), else under it the same way; straight if no way is clear
 * (the check says so) */
static void leader_route(const struct padmap *pm, const struct frame *f, const struct side *s, struct callout *c)
{
	int32_t x0, y0, pad = LEADER_PAD + 2;
	lv_point_t end[4];
	int at, n = leader_ends(s, c, end);

	c->bends = 0;
	leader_start(s, c, c->y, &x0, &y0);
	for (int i = 0; i < n; i++) {
		c->tx = end[i].x;
		c->ty = end[i].y;
		if (segment_clear(pm, f, c->ctl, x0, y0, c->tx, c->ty, NULL))
			return;
	}
	for (int i = 0; i < n; i++) {
		lv_area_t a;

		c->bends = 0;
		c->tx = end[i].x;
		c->ty = end[i].y;
		if (segment_clear(pm, f, c->ctl, x0, y0, c->tx, c->ty, &at))
			return;
		a = cluster_area(pm, f, at, c->ctl);
		for (int way = 0; way < 4; way++) {
			int32_t y = way & 1 ? a.y2 + pad : a.y1 - pad;
			int32_t near = s->right ? a.x2 + pad : a.x1 - pad, far = s->right ? a.x1 - pad : a.x2 + pad;

			if (way < 2) {
				c->bends = 1;
				c->k[0] = (lv_point_t){ (a.x1 + a.x2) / 2, y };
			} else {
				c->bends = 2;
				c->k[0] = (lv_point_t){ near, y };
				c->k[1] = (lv_point_t){ far, y };
			}
			if (leader_clear(pm, f, s, c, NULL))
				return;
		}
	}
	c->bends = 0;
	c->tx = end[0].x;
	c->ty = end[0].y;
}

/* Tops from the top down: each at its control's height unless the one
 * above is there (and the gap); pushed up from the bottom if they ran out
 * of room; then the leaders' ways */
static void side_place(const struct padmap *pm, const struct frame *f, struct side *s, int32_t top,
		       int32_t bottom)
{
	for (int i = 0; i < s->n; i++) {
		s->c[i].y = LV_MAX(s->c[i].ay - label_h(&s->c[i]) / 2, top);
		if (i)
			s->c[i].y = LV_MAX(s->c[i].y,
					   s->c[i - 1].y + label_h(&s->c[i - 1]) + label_gap(s->c[i - 1].font));
	}
	for (int i = s->n - 1; i >= 0; i--) {
		int32_t h = label_h(&s->c[i]);
		int32_t max = i == s->n - 1 ? bottom - h : s->c[i + 1].y - h - label_gap(s->c[i].font);

		if (s->c[i].y > max)
			s->c[i].y = max;
	}
	for (int i = 0; i < s->n; i++)
		leader_route(pm, f, s, &s->c[i]);
}

static void side_drop(struct side *s, bool (*gone)(const struct padmap *pm, int ctl), const struct padmap *pm)
{
	int k = 0;

	for (int i = 0; i < s->n; i++)
		if (!gone(pm, s->c[i].ctl))
			s->c[k++] = s->c[i];
	s->n = k;
}

static bool is_kept(const struct padmap *pm, int ctl)
{
	return pm->kept[ctl];
}

/* The game's labels of a side shown cut */
static int side_cuts(const struct side *s, const struct padmap *pm)
{
	int n = 0;

	for (int i = 0; i < s->n; i++)
		n += is_cut(s->c[i].text, pm->label[s->c[i].ctl]);
	return n;
}

/* Both columns of the object for the device drawn as f, in font: what goes
 * where (a dozen labels: insertion sorts); how many labels are cut or not
 * said */
static int lay_out(const struct padmap *pm, const struct frame *f, const lv_font_t *font, struct side sides[2])
{
	int32_t gap = ui_px(6), mid = (int32_t)(f->x0 + pm->lay->w * f->s / 2);
	int32_t dev_x1 = (int32_t)f->x0, dev_x2 = (int32_t)(f->x0 + pm->lay->w * f->s);
	int32_t top = f->area.y1, bottom = f->area.y2 + 1;
	int cuts = 0;

	memset(sides, 0, 2 * sizeof(*sides));
	sides[0].x1 = f->area.x1;
	sides[0].x2 = dev_x1 - gap - 1;
	sides[1].x1 = dev_x2 + gap;
	sides[1].x2 = f->area.x2;
	sides[1].right = true;
	for (int i = 0; i < pm->lay->n; i++) {
		const struct spot *sp = &pm->lay->spots[i];
		struct callout *c;
		lv_area_t a;
		int s;

		if (!drawn(pm, sp->ctl) || !pm->label[sp->ctl][0])
			continue;
		a = spot_area(f, sp);
		s = (a.x1 + a.x2) / 2 >= mid;
		c = &sides[s].c[sides[s].n++];
		c->ctl = sp->ctl;
		c->ax = s ? a.x2 : a.x1;	/* the edge towards its column */
		c->ay = (a.y1 + a.y2) / 2;
		c->area = a;
		c->round = sp->shape != RECT;
	}
	for (int s = 0; s < 2; s++) {
		struct side *sd = &sides[s];

		/* from the top down; at one height from the outside in (the
		 * leader of the farther one stays under the nearer one's) */
		for (int i = 1; i < sd->n; i++)
			for (int j = i; j > 0; j--) {
				struct callout *a = &sd->c[j - 1], *b = &sd->c[j];
				bool after = b->ay < a->ay || (b->ay == a->ay && (s ? b->ax > a->ax : b->ax < a->ax));
				struct callout t;

				if (!after)
					break;
				t = *a;
				*a = *b;
				*b = t;
			}
		if (sd->x2 - sd->x1 < ui_cell()) {
			cuts += sd->n;	/* no room for a column */
			sd->n = 0;
			continue;
		}
		if (side_fit(sd, pm, font, bottom - top) && side_cuts(sd, pm)) {
			/* labels cut: without bare_app's own (grey) if that cuts fewer */
			struct side without = *sd;

			side_drop(&without, is_kept, pm);
			if (without.n < sd->n && side_fit(&without, pm, font, bottom - top) &&
			    side_cuts(&without, pm) < side_cuts(sd, pm))
				*sd = without;
		} else if (!side_fit(sd, pm, font, bottom - top)) {
			side_drop(sd, is_kept, pm);	/* bare_app's own first */
			if (!side_fit(sd, pm, font, bottom - top)) {
				/* never out of the object: the lowest not said */
				int32_t lh = lv_font_get_line_height(font);

				cuts += sd->n;
				sd->n = (int)((bottom - top + label_gap(font)) / (lh + label_gap(font)));
				cuts -= sd->n;
				side_fit(sd, pm, font, bottom - top);
			}
		}
		for (int i = 0; i < sd->n; i++)
			cuts += is_cut(sd->c[i].text, pm->label[sd->c[i].ctl]);
		side_place(pm, f, sd, top, bottom);
	}
	return cuts;
}

/* The device as large as its labels let it be, in the hint line's font,
 * else in the compact one (B-2's review 4): the first of the hint line's
 * font, then the compact one, and of the largest device to the smallest,
 * that cuts no label; else the one that cuts fewest. f, sides */
static void arrange(lv_obj_t *obj, const struct padmap *pm, struct frame *f, struct side sides[2])
{
	const lv_font_t *fonts[2] = { UI_FONT_SMALL, ui_font(UI_TEXT_COMPACT) };
	int best_k = 0, best_p = PARTS - 1, fewest = 1 << 30;

	if (!pm->labels) {
		*f = frame_of(obj, pm, 1);
		memset(sides, 0, 2 * sizeof(*sides));
		return;
	}
	for (int k = 0; k < 2; k++)
		for (int p = 0; p < PARTS; p++) {
			int cuts;

			*f = frame_of(obj, pm, device_parts[p]);
			cuts = lay_out(pm, f, fonts[k], sides);
			if (!cuts)
				return;
			if (cuts < fewest) {
				fewest = cuts;
				best_k = k;
				best_p = p;
			}
		}
	*f = frame_of(obj, pm, device_parts[best_p]);
	lay_out(pm, f, fonts[best_k], sides);
}

static const char *ctl_name(int ctl);
static lv_area_t label_area(const struct side *s, const struct callout *c);

/* The layout of pm for obj's area now: arranged again only when that or a
 * label changed */
static void layout(lv_obj_t *obj, struct padmap *pm, struct frame *f, struct side **sides)
{
	lv_area_t a;

	lv_obj_get_coords(obj, &a);
	if (!pm->laid || memcmp(&a, &pm->laid_f.area, sizeof(a))) {
		arrange(obj, pm, &pm->laid_f, pm->laid_sides);
		pm->laid = true;
		/* tests: where each label is, its lines and their pitch (once an
		 * arrangement: not a line each draw) */
		for (int s = 0; s < 2; s++)
			for (int i = 0; i < pm->laid_sides[s].n; i++) {
				const struct callout *c = &pm->laid_sides[s].c[i];
				lv_area_t r = label_area(&pm->laid_sides[s], c);

				LOGD("padmap", "label %s: %s %d..%d, %d lines %d px apart%s", ctl_name(c->ctl),
				     s ? "right" : "left", (int)r.y1, (int)r.y2, c->lines,
				     (int)(lv_font_get_line_height(c->font) - label_tight(c->font)),
				     is_cut(c->text, pm->label[c->ctl]) ? ", cut" : "");
			}
	}
	*f = pm->laid_f;
	*sides = pm->laid_sides;
}

/* ---- drawing ---------------------------------------------------------------------- */

static void rect(lv_layer_t *layer, const lv_area_t *a, lv_color_t bg, int32_t radius, lv_color_t border,
		 int32_t bw)
{
	lv_draw_rect_dsc_t d;

	lv_draw_rect_dsc_init(&d);
	d.bg_color = bg;
	d.radius = radius;
	d.border_color = border;
	d.border_width = bw;
	lv_draw_rect(layer, &d, a);
}

static void text_in(lv_layer_t *layer, const lv_area_t *a, const char *t, const lv_font_t *font, lv_color_t c,
		    lv_text_align_t align, int32_t line_space)
{
	lv_draw_label_dsc_t d;

	lv_draw_label_dsc_init(&d);
	d.text = t;
	d.text_local = 1;
	d.font = font;
	d.color = c;
	d.align = align;
	d.line_space = line_space;
	lv_draw_label(layer, &d, a);
}

static void line(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, lv_color_t c, int32_t w)
{
	lv_draw_line_dsc_t d;

	lv_draw_line_dsc_init(&d);
	d.p1.x = x1;
	d.p1.y = y1;
	d.p2.x = x2;
	d.p2.y = y2;
	d.width = w;
	d.color = c;
	lv_draw_line(layer, &d);
}

static void draw_spot(lv_layer_t *layer, const struct frame *f, const struct padmap *pm, const struct spot *sp)
{
	lv_area_t a = spot_area(f, sp);
	bool lit = pm->focus == sp->ctl;
	lv_color_t bg = lit ? UI_COLOR_ACCENT : COLOR_KEY, ink = lit ? COLOR_INK : lv_color_white();
	int32_t r = sp->shape == RECT ? (int32_t)(f->s * 1.2f) : LV_RADIUS_CIRCLE;

	if (sp->shape == STICK) {
		lv_area_t knob = box(f, sp->x - sp->w / 4, sp->y - sp->h / 4, sp->w / 2, sp->h / 2);

		/* in focus: the whole stick filled, its knob dark in it */
		rect(layer, &a, lit ? UI_COLOR_ACCENT : COLOR_BODY, LV_RADIUS_CIRCLE, lit ? UI_COLOR_ACCENT : COLOR_KEY,
		     LV_MAX((int32_t)(f->s * 1.2f), 2));
		rect(layer, &knob, lit ? COLOR_INK : COLOR_KEY, LV_RADIUS_CIRCLE, bg, 0);
		return;
	}
	rect(layer, &a, bg, r, bg, 0);
	if (sp->text && lv_area_get_height(&a) >= lv_font_get_line_height(ui_font(UI_TEXT_COMPACT)) * 3 / 5) {
		const lv_font_t *font = ui_font(UI_TEXT_COMPACT);
		int32_t lh = lv_font_get_line_height(font);
		lv_area_t t = a;

		t.y1 = (a.y1 + a.y2 + 1 - lh) / 2;
		t.y2 = t.y1 + lh - 1;
		text_in(layer, &t, sp->text, font, ink, LV_TEXT_ALIGN_CENTER, 0);
	}
}

static lv_area_t label_area(const struct side *s, const struct callout *c)
{
	lv_area_t a = { s->x1, c->y, s->x2, c->y + label_h(c) - 1 };

	return a;
}

static void draw_labels(lv_layer_t *layer, const struct padmap *pm, const struct side sides[2])
{
	for (int s = 0; s < 2; s++)
		for (int i = 0; i < sides[s].n; i++) {
			const struct callout *c = &sides[s].c[i];
			bool lit = pm->focus == c->ctl;
			lv_area_t a = label_area(&sides[s], c);
			/* the leader from the column's edge towards the device: the
			 * texts are aligned to it */
			int32_t ex, ey;

			leader_start(&sides[s], c, c->y, &ex, &ey);
			for (int k = 0; k < c->bends; k++) {
				line(layer, ex, ey, c->k[k].x, c->k[k].y, lit ? UI_COLOR_ACCENT : COLOR_LEADER,
				     lit ? LV_MAX(ui_px(2), 2) : 1);
				ex = c->k[k].x;
				ey = c->k[k].y;
			}
			line(layer, ex, ey, c->tx, c->ty, lit ? UI_COLOR_ACCENT : COLOR_LEADER, lit ? LV_MAX(ui_px(2), 2) : 1);
			/* the lines closer together, in the middle of the room */
			a.y1 += (c->lines - 1) * label_tight(c->font) / 2;
			text_in(layer, &a, c->text, c->font,
				lit ? UI_COLOR_ACCENT : pm->kept[c->ctl] ? UI_COLOR_DIM : lv_color_white(),
				s ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, -label_tight(c->font));
		}
}

static void on_draw(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target_obj(e);
	struct padmap *pm = lv_obj_get_user_data(obj);
	lv_layer_t *layer = lv_event_get_layer(e);
	const struct layout *l = pm->lay;
	struct side *sides;
	struct frame f;
	lv_area_t a;

	layout(obj, pm, &f, &sides);

	a = box(&f, l->body[0], l->body[1], l->body[2], l->body[3]);
	rect(layer, &a, COLOR_BODY, (int32_t)(f.s * 9), UI_COLOR_LINE, 1);
	a = box(&f, l->screen[0], l->screen[1], l->screen[2], l->screen[3]);
	rect(layer, &a, UI_COLOR_BG2, (int32_t)(f.s * 1.5f), UI_COLOR_LINE, 1);
	if (pm->labels)
		draw_labels(layer, pm, sides);	/* the leaders under the controls */
	for (int i = 0; i < l->n; i++)
		if (drawn(pm, l->spots[i].ctl))
			draw_spot(layer, &f, pm, &l->spots[i]);
}

/* For the check (widgets/list.c): each label drawn, its room and its text,
 * and its leader */
static void texts(lv_obj_t *obj, void (*each)(lv_obj_t *obj, const lv_area_t *room, const char *text,
					      const lv_font_t *font, bool wrap))
{
	struct padmap *pm = lv_obj_get_user_data(obj);
	struct side *sides;
	struct frame f;

	if (!pm || !pm->labels)
		return;
	layout(obj, pm, &f, &sides);
	for (int s = 0; s < 2; s++)
		for (int i = 0; i < sides[s].n; i++) {
			const struct callout *c = &sides[s].c[i];
			lv_area_t a = label_area(&sides[s], c);
			int across;

			each(obj, &a, c->text, c->font, c->lines > 1);
			if (!leader_clear(pm, &f, &sides[s], c, &across))
				LOGW("ui-check", "screen %d: a leader across a control drawn (%s's across %s): \"%s\"",
				     screens_shown(), ctl_name(c->ctl), ctl_name(pm->lay->spots[across].ctl), c->text);
		}
}

static void on_delete(lv_event_t *e)
{
	lv_free(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
}

lv_obj_t *ui_padmap_create(lv_obj_t *parent, uint32_t buttons, bool left_stick, bool right_stick, bool labels)
{
	lv_obj_t *obj = lv_obj_create(parent);
	struct padmap *pm = lv_malloc_zeroed(sizeof(*pm));

	lv_obj_remove_style_all(obj);
	lv_obj_set_scrollable(obj, false);
	lv_obj_set_clickable(obj, false);
	if (!pm)
		return obj;
	pm->lay = right_stick ? &ogu_layout : &oga_layout;
	pm->labels = labels;
	pm->present = buttons;
	pm->sticks[0] = left_stick;
	pm->sticks[1] = right_stick;
	pm->focus = -1;
	lv_obj_set_user_data(obj, pm);
	lv_obj_add_event_cb(obj, on_draw, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_add_event_cb(obj, on_delete, LV_EVENT_DELETE, NULL);
	ui_list_texts(obj, texts);
	LOGD("padmap", "%s, %s", pm->lay == &ogu_layout ? "two sticks" : "one stick", labels ? "labels" : "no labels");
	return obj;
}

static const char *ctl_name(int ctl)
{
	return ctl == GP_COUNT ? "lstick" : ctl == GP_COUNT + 1 ? "rstick" : ctl >= 0 ? gp_button_name(ctl) : "-";
}

void ui_padmap_label(lv_obj_t *obj, int ctl, const char *text, bool kept)
{
	struct padmap *pm = lv_obj_get_user_data(obj);

	if (!pm || ctl < 0 || ctl >= CTLS)
		return;
	if (!text)
		text = "";
	if (!strcmp(pm->label[ctl], text) && pm->kept[ctl] == kept)
		return;
	snprintf(pm->label[ctl], sizeof(pm->label[ctl]), "%s", text);
	pm->kept[ctl] = kept;
	pm->laid = false;	/* arranged again at the next draw */
	lv_obj_invalidate(obj);
	LOGD("padmap", "%s = %s%s", ctl_name(ctl), text, kept ? " (kept)" : "");
}

void ui_padmap_focus(lv_obj_t *obj, int ctl)
{
	struct padmap *pm = lv_obj_get_user_data(obj);

	if (!pm || pm->focus == ctl)
		return;
	pm->focus = ctl;
	lv_obj_invalidate(obj);
	LOGD("padmap", "focus %s", ctl_name(ctl));
}

/* Where a control is drawn, for the tests: its area (false: not drawn) */
bool ui_padmap_where(lv_obj_t *obj, int ctl, lv_area_t *out)
{
	struct padmap *pm = lv_obj_get_user_data(obj);
	struct side *sides;
	struct frame f;

	if (!pm || ctl < 0 || ctl >= CTLS || !drawn(pm, ctl))
		return false;
	layout(obj, pm, &f, &sides);
	for (int i = 0; i < pm->lay->n; i++)
		if (pm->lay->spots[i].ctl == ctl) {
			*out = spot_area(&f, &pm->lay->spots[i]);
			return true;
		}
	return false;
}
