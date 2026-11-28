/*
 * The device drawn for the controls screen (B7): its body, the screen,
 * the D-pad, the sticks, X Y A B, the shoulder buttons, F1..F6 under the
 * screen, all of primitives (no pictures), only the buttons the device
 * has. Two shapes: the GO Ultra's (on its side, a stick under the D-pad
 * and one under X Y A B), and the Go Advance's (upright, one stick) when
 * the device has no right stick; an external pad is drawn as the device.
 *
 * With labels (ui_padmap_create(..., true): a big screen) each control
 * says what it does in the game beside the drawing, a thin line to it:
 * the controls on the left half at the left, the others at the right, in
 * the order they are from the top, never on each other; a label longer
 * than its column ends in dots. Without them (a small screen) the
 * drawing alone; the screen's hint line says the action.
 *
 * The control of the row in focus is lit in the accent colour, its label
 * too. A label set to what bare_app keeps (the minimise button, the quick
 * menu, the volume) is grey.
 *
 * Tests: each label and the focus logged at the debug level ("padmap: ...").
 */
#include <stdio.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"

#define CTLS (GP_COUNT + 2)	/* the buttons, then the left and the right stick */
#define LABEL_MAX 64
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

struct padmap {
	const struct layout *lay;
	bool labels;
	uint32_t present;	/* GP_BIT of the buttons drawn; the sticks: sticks */
	bool sticks[2];
	char label[CTLS][LABEL_MAX];
	bool kept[CTLS];	/* bare_app's, not the game's: grey */
	int focus;		/* a ctl, -1 none */
};

/* ---- geometry ------------------------------------------------------------------ */

struct frame {
	float s;		/* pixels a unit */
	float x0, y0;		/* the drawing's (0, 0) */
	int32_t col_w;		/* a label column's width */
	lv_area_t area;		/* the object's */
};

static struct frame frame_of(lv_obj_t *obj, const struct padmap *pm)
{
	struct frame f;
	int32_t w, h;
	float dw;

	lv_obj_get_coords(obj, &f.area);
	w = lv_area_get_width(&f.area);
	h = lv_area_get_height(&f.area);
	/* with labels the drawing takes the middle, the columns the sides */
	dw = pm->labels ? w * (pm->lay == &oga_layout ? 0.32f : 0.46f) : (float)w;
	f.s = LV_MIN(dw / pm->lay->w, (float)h / pm->lay->h);
	f.x0 = f.area.x1 + (w - pm->lay->w * f.s) / 2;
	f.y0 = f.area.y1 + (h - pm->lay->h * f.s) / 2;
	f.col_w = (int32_t)(f.x0 - f.area.x1) - ui_px(6);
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

static void text_at(lv_layer_t *layer, const lv_area_t *a, const char *t, const lv_font_t *font, lv_color_t c,
		    lv_text_align_t align)
{
	lv_draw_label_dsc_t d;
	lv_area_t r = *a;
	int32_t lh = lv_font_get_line_height(font);

	lv_draw_label_dsc_init(&d);
	d.text = t;
	d.text_local = 1;
	d.font = font;
	d.color = c;
	d.align = align;
	/* one line in the middle of a */
	r.y1 = (a->y1 + a->y2 + 1 - lh) / 2;
	r.y2 = r.y1 + lh - 1;
	lv_draw_label(layer, &d, &r);
}

/* t cut with dots to w pixels in font */
static void fit(char *out, size_t size, const char *t, const lv_font_t *font, int32_t w)
{
	lv_point_t p;
	size_t n;

	snprintf(out, size, "%s", t);
	lv_text_get_size(&p, out, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	if (p.x <= w)
		return;
	for (n = strlen(out); n > 0;) {
		do
			n--;
		while (n > 0 && ((unsigned char)out[n] & 0xc0) == 0x80);
		snprintf(out + n, size - n, "\xe2\x80\xa6");
		lv_text_get_size(&p, out, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		if (p.x <= w)
			return;
	}
}

static void line(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, lv_color_t c)
{
	lv_draw_line_dsc_t d;

	lv_draw_line_dsc_init(&d);
	d.p1.x = x1;
	d.p1.y = y1;
	d.p2.x = x2;
	d.p2.y = y2;
	d.width = 1;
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

		rect(layer, &a, COLOR_BODY, LV_RADIUS_CIRCLE, lit ? UI_COLOR_ACCENT : COLOR_KEY,
		     LV_MAX((int32_t)(f->s * 1.2f), 2));
		rect(layer, &knob, bg, LV_RADIUS_CIRCLE, bg, 0);
		return;
	}
	rect(layer, &a, bg, r, bg, 0);
	if (sp->text && lv_area_get_height(&a) >= lv_font_get_line_height(ui_font(UI_TEXT_COMPACT)) * 3 / 4)
		text_at(layer, &a, sp->text, ui_font(UI_TEXT_COMPACT), ink, LV_TEXT_ALIGN_CENTER);
}

/* The labels of one side, from the top down, each at its control's height
 * unless the one above is there; pushed up from the bottom if they ran out */
struct callout {
	int ctl;
	int32_t ax, ay;	/* the control's edge */
	int32_t y;	/* the label's middle */
};

static void place(struct callout *c, int n, int32_t top, int32_t bottom, int32_t pitch)
{
	for (int i = 0; i < n; i++) {
		c[i].y = LV_MAX(c[i].ay, top + pitch / 2);
		if (i && c[i].y < c[i - 1].y + pitch)
			c[i].y = c[i - 1].y + pitch;
	}
	for (int i = n - 1; i >= 0; i--) {
		int32_t max = i == n - 1 ? bottom - pitch / 2 : c[i + 1].y - pitch;

		if (c[i].y > max)
			c[i].y = max;
	}
}

static void draw_labels(lv_layer_t *layer, const struct frame *f, const struct padmap *pm)
{
	struct callout side[2][CTLS];
	int n[2] = { 0, 0 };
	const lv_font_t *font = UI_FONT_SMALL;
	int32_t lh = lv_font_get_line_height(font), mid = (int32_t)(f->x0 + pm->lay->w * f->s / 2);

	for (int i = 0; i < pm->lay->n; i++) {
		const struct spot *sp = &pm->lay->spots[i];
		lv_area_t a;
		int s;

		if (!drawn(pm, sp->ctl) || !pm->label[sp->ctl][0])
			continue;
		a = spot_area(f, sp);
		s = (a.x1 + a.x2) / 2 >= mid;
		side[s][n[s]] = (struct callout){ sp->ctl, s ? a.x2 : a.x1, (a.y1 + a.y2) / 2, 0 };
		n[s]++;
	}
	for (int s = 0; s < 2; s++) {
		/* from the top down (insertion: a dozen at most) */
		for (int i = 1; i < n[s]; i++)
			for (int j = i; j > 0 && side[s][j].ay < side[s][j - 1].ay; j--) {
				struct callout t = side[s][j];

				side[s][j] = side[s][j - 1];
				side[s][j - 1] = t;
			}
		place(side[s], n[s], f->area.y1, f->area.y2 + 1, lh);
		for (int i = 0; i < n[s]; i++) {
			const struct callout *c = &side[s][i];
			bool lit = pm->focus == c->ctl;
			char t[LABEL_MAX + 4];
			lv_area_t a;
			int32_t tx = s ? f->area.x2 + 1 - f->col_w : f->area.x1;
			int32_t ex = s ? tx - ui_px(3) : tx + f->col_w + ui_px(3);

			fit(t, sizeof(t), pm->label[c->ctl], font, f->col_w);
			a = (lv_area_t){ tx, c->y - lh / 2, tx + f->col_w - 1, c->y - lh / 2 + lh - 1 };
			line(layer, ex, c->y, c->ax, c->ay, lit ? UI_COLOR_ACCENT : COLOR_LEADER);
			text_at(layer, &a, t, font,
				lit ? UI_COLOR_ACCENT : pm->kept[c->ctl] ? UI_COLOR_DIM : lv_color_white(),
				s ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT);
		}
	}
}

static void on_draw(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target_obj(e);
	struct padmap *pm = lv_obj_get_user_data(obj);
	lv_layer_t *layer = lv_event_get_layer(e);
	struct frame f = frame_of(obj, pm);
	const struct layout *l = pm->lay;
	lv_area_t a;

	a = box(&f, l->body[0], l->body[1], l->body[2], l->body[3]);
	rect(layer, &a, COLOR_BODY, (int32_t)(f.s * 9), UI_COLOR_LINE, 1);
	a = box(&f, l->screen[0], l->screen[1], l->screen[2], l->screen[3]);
	rect(layer, &a, UI_COLOR_BG2, (int32_t)(f.s * 1.5f), UI_COLOR_LINE, 1);
	if (pm->labels)
		draw_labels(layer, &f, pm);	/* the lines under the controls */
	for (int i = 0; i < l->n; i++)
		if (drawn(pm, l->spots[i].ctl))
			draw_spot(layer, &f, pm, &l->spots[i]);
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
	struct frame f;

	if (!pm || ctl < 0 || ctl >= CTLS || !drawn(pm, ctl))
		return false;
	f = frame_of(obj, pm);
	for (int i = 0; i < pm->lay->n; i++)
		if (pm->lay->spots[i].ctl == ctl) {
			*out = spot_area(&f, &pm->lay->spots[i]);
			return true;
		}
	return false;
}
