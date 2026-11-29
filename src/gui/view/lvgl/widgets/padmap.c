/*
 * The device drawn for the controls screen (B7; round 2's c290: as the
 * device looks, and easy to change for another one): drawn from a
 * description, not from code of one device. A description is data, a file
 * of its own in src/gui/devices/<look>.ini, in the program (CMake,
 * cmake/embed_devices.cmake): the body's size and corners in millimetres
 * (and parts of it: a pad's grips), the screen's frame and panel, and each
 * control: its id (the recipes' and the controls': up..right, a b x y,
 * l1 l2 r1 r2, select, start, menu, f1..f6, stick, rstick; vol+ vol- power
 * shown only), its shape (circle, pill, rect, dpad, stick, shoulder on the
 * top edge; a grille a decoration), its middle and size, a text on it (A,
 * I..VI). Which one: BARE_APP_DEVICE if set (the tests), "pad" while an
 * external pad is connected (its buttons as the platform makes them:
 * input_pad_as(), its Start lit with the row of F1 on the GO Ultra), else
 * the platform's look (hal/platform.h); "pad" if it has none. A new device:
 * a description and its platform's look (docs/ARCHITECTURE.md, "Схема
 * приставки в «Управлении»"); tests/devices.py checks each one against the
 * platform's driver and itself (inside the body, nothing overlaps).
 *
 * One renderer for all of them: the millimetres scaled into the object (as
 * large as its width and height let, in its middle), the shoulders behind
 * the body's top edge, the body, the screen black in its frame, the
 * controls lighter than the body, only those the device has
 * (input_buttons_present(), the sticks; a pad has all of its own).
 *
 * No labels and no leaders (round 3, the user's choice: "схема без подписей
 * и выносок, выбранная кнопка подсвечена"): what the control in focus does
 * is the controls screen's caption under the drawing. The texts printed on
 * the controls (A B X Y, I..VI) stay, a shape's all or none of them (they
 * must fit inside each of its controls). The control of the row in focus
 * is filled in the accent colour all over (a stick: its whole circle) with
 * a ring of it round the control, drawn over everything (a shoulder half
 * behind the body too).
 *
 * BARE_APP_UI_CHECK=1: a description that does not read is logged as
 * "ui-check: ...". Tests: the look, each control drawn, the device's place
 * and the focus logged at the debug level ("padmap: ...").
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"
#include "hal/platform.h"

#define SPOTS_MAX 48
#define PARTS_MAX 4
#define COLOR_INK lv_color_hex(0x101216)
#define COLOR_FRAME lv_color_hex(0x050608)
#define COLOR_PANEL lv_color_hex(0x13161b)

/* The descriptions in the program (cmake/embed_devices.cmake) */
struct ui_device_text {
	const char *name, *text;
};
extern const struct ui_device_text ui_device_texts[];

enum shape {
	SH_CIRCLE, SH_PILL, SH_RECT, SH_ARM, SH_HUB, SH_STICK, SH_SHOULDER, SH_GRILLE,
};

static const char *const shape_names[] = {
	[SH_CIRCLE] = "circle", [SH_PILL] = "pill", [SH_RECT] = "rect", [SH_ARM] = "arm", [SH_HUB] = "hub",
	[SH_STICK] = "stick", [SH_SHOULDER] = "shoulder", [SH_GRILLE] = "grille",
};

struct spot {
	int8_t id;		/* the description's: a gp_button, a stick (GP_COUNT, +1); -1 a decoration */
	int8_t ctl;		/* the device's control it is (the focus): a pad's through
				 * input_pad_as(); -1 none */
	enum shape shape;
	float x, y, w, h;	/* millimetres: its middle, its size */
	char text[8];		/* on the control */
};

/* A device as its description says (look_read()) */
struct look {
	char name[16];		/* the file's: "ogu" */
	char title[48];		/* its name = */
	bool pad;		/* an external pad: all of its controls are there */
	float w, h, r;		/* the body */
	float part[PARTS_MAX][5];	/* more body (a pad's grips): middle x y, w, h, radius */
	int n_parts;
	bool screen;
	float frame[5], panel[5];	/* middle x y, w, h, radius */
	lv_color_t body, key;
	struct spot spots[SPOTS_MAX];
	int n;
	float x1, y1, x2, y2;	/* all of it drawn (the shoulders out of the body) */
};

struct frame {
	float s;		/* pixels a millimetre */
	float x0, y0;		/* the drawing's (0, 0) */
	lv_area_t area;		/* the object's */
};

struct padmap {
	struct look lay;
	uint32_t present;	/* GP_BIT of the buttons drawn; the sticks: sticks */
	bool sticks[2];
	int focus;		/* a ctl, -1 none */
	/* the frame for the object's area as last drawn: the letters on the
	 * controls chosen again only when the area changes */
	bool laid;
	struct frame laid_f;
	uint32_t letters_of;	/* 1 << shape: the texts on the controls of that shape
				 * drawn (all of them fit, else none of them: round 2's c290) */
	const lv_font_t *letters_font[SH_GRILLE + 1];	/* ...in this font */
};

static const char *ctl_name(int ctl);

/* ---- the descriptions -------------------------------------------------------- */

/* A control's id ("a", "f1", "vol+", "stick"), -1 if none */
static int id_by_name(const char *name)
{
	if (!strcmp(name, "stick"))
		return GP_COUNT;
	if (!strcmp(name, "rstick"))
		return GP_COUNT + 1;
	return gp_button_from_name(name);
}

/* n numbers of a value into v: false if not so many */
static bool numbers(const char *s, float *v, int n)
{
	char *end;

	for (int i = 0; i < n; i++) {
		v[i] = strtof(s, &end);
		if (end == s)
			return false;
		s = end;
	}
	while (*s == ' ' || *s == '\t')
		s++;
	return !*s;
}

static void spot_add(struct look *lk, int id, enum shape shape, float x, float y, float w, float h,
		     const char *text)
{
	struct spot *sp;

	if (lk->n >= SPOTS_MAX)
		return;
	sp = &lk->spots[lk->n++];
	sp->id = (int8_t)id;
	sp->ctl = (int8_t)id;
	sp->shape = shape;
	sp->x = x;
	sp->y = y;
	sp->w = w;
	sp->h = h;
	snprintf(sp->text, sizeof(sp->text), "%s", text ? text : "");
}

/* A D-pad of size s and arms a wide at (x, y): its four arms, its hub */
static void dpad_add(struct look *lk, float x, float y, float s, float a)
{
	float l = (s - a) / 2;	/* an arm's length from the hub */

	spot_add(lk, GP_UP, SH_ARM, x, y - a / 2 - l / 2, a, l, NULL);
	spot_add(lk, GP_DOWN, SH_ARM, x, y + a / 2 + l / 2, a, l, NULL);
	spot_add(lk, GP_LEFT, SH_ARM, x - a / 2 - l / 2, y, l, a, NULL);
	spot_add(lk, GP_RIGHT, SH_ARM, x + a / 2 + l / 2, y, l, a, NULL);
	spot_add(lk, -1, SH_HUB, x, y, a, a, NULL);
}

static bool hex_colors(const char *v, lv_color_t *a, lv_color_t *b)
{
	unsigned x, y;

	if (sscanf(v, "%6x %6x", &x, &y) != 2)
		return false;
	*a = lv_color_hex(x);
	*b = lv_color_hex(y);
	return true;
}

/* One line of [controls]: "id shape x y w h [text]" */
static const char *control_line(struct look *lk, char *line)
{
	static const char *const shapes[] = { "circle", "pill", "rect", "dpad", "stick", "shoulder", "grille" };
	static const enum shape as[] = { SH_CIRCLE, SH_PILL, SH_RECT, SH_ARM, SH_STICK, SH_SHOULDER, SH_GRILLE };
	char *save = NULL, *idn = strtok_r(line, " \t", &save), *shn = strtok_r(NULL, " \t", &save);
	char *text;
	float v[4];
	int id = -1, sh = -1;

	if (!idn || !shn)
		return "id shape x y w h [text]";
	for (int i = 0; i < (int)(sizeof(shapes) / sizeof(shapes[0])); i++)
		if (!strcmp(shn, shapes[i]))
			sh = i;
	if (sh < 0)
		return "an unknown shape";
	for (int i = 0; i < 4; i++) {
		char *t = strtok_r(NULL, " \t", &save), *end;

		v[i] = t ? strtof(t, &end) : 0;
		if (!t || *end)
			return "id shape x y w h [text]";
	}
	text = strtok_r(NULL, " \t", &save);
	if (text && (strtok_r(NULL, " \t", &save) || strchr(text, '=')))
		return "one text on a control, no key=value (labels are gone)";
	if (v[2] <= 0 || v[3] <= 0)
		return "a size not positive";
	if (as[sh] == SH_ARM) {
		if (strcmp(idn, "dpad") || v[3] >= v[2] || text)
			return "a dpad: id dpad, its arms narrower than it, no text";
		dpad_add(lk, v[0], v[1], v[2], v[3]);
		return NULL;
	}
	if (as[sh] == SH_GRILLE) {
		if (strcmp(idn, "-"))
			return "a grille: id -";
	} else if ((id = id_by_name(idn)) < 0) {
		return "an unknown id";
	} else if ((as[sh] == SH_STICK) != (id >= GP_COUNT)) {
		return "a stick is stick or rstick, drawn as a stick";
	}
	spot_add(lk, id, as[sh], v[0], v[1], v[2], v[3], text);
	return NULL;
}

/* The description of name into lk: false (said once, as a check's problem)
 * if there is none or it does not read */
static bool look_read(const char *name, struct look *lk)
{
	const struct ui_device_text *t;
	const char *p, *why = NULL;
	char line[160];
	int no = 0, section = 0;	/* 1 [device], 2 [controls] */

	memset(lk, 0, sizeof(*lk));
	for (t = ui_device_texts; t->name && strcmp(t->name, name); t++)
		;
	if (!t->name) {
		LOGW("ui-check", "padmap: no description of the device \"%s\"", name);
		return false;
	}
	snprintf(lk->name, sizeof(lk->name), "%s", name);
	lk->pad = !strcmp(name, "pad");
	for (p = t->text; *p && !why;) {
		size_t n = strcspn(p, "\n");
		char *c, *v;

		no++;
		snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) ? n : sizeof(line) - 1), p);
		p += n + (p[n] == '\n');
		if ((c = strpbrk(line, "#;")))
			*c = '\0';
		for (c = line + strlen(line); c > line && (c[-1] == ' ' || c[-1] == '\t' || c[-1] == '\r'); c--)
			c[-1] = '\0';
		for (c = line; *c == ' ' || *c == '\t'; c++)
			;
		if (!*c)
			continue;
		if (*c == '[') {
			section = !strcmp(c, "[device]") ? 1 : !strcmp(c, "[controls]") ? 2 : 0;
			if (!section)
				why = "an unknown section";
			continue;
		}
		if (section == 2) {
			why = control_line(lk, c);
			continue;
		}
		if (section != 1 || !(v = strchr(c, '='))) {
			why = "not key = value in [device]";
			continue;
		}
		*v = '\0';
		for (char *e = v - 1; e >= c && (*e == ' ' || *e == '\t'); e--)
			*e = '\0';
		for (v++; *v == ' ' || *v == '\t'; v++)
			;
		if (!strcmp(c, "name"))
			snprintf(lk->title, sizeof(lk->title), "%s", v);
		else if (!strcmp(c, "body"))
			why = numbers(v, &lk->w, 3) && lk->w > 0 && lk->h > 0 ? NULL : "body: width height radius";
		else if (!strcmp(c, "part"))
			why = lk->n_parts < PARTS_MAX && numbers(v, lk->part[lk->n_parts++], 5) ? NULL :
			      "part: x y width height radius";
		else if (!strcmp(c, "frame"))
			why = numbers(v, lk->frame, 5) ? NULL : "frame: x y width height radius";
		else if (!strcmp(c, "screen"))
			why = (lk->screen = numbers(v, lk->panel, 5)) ? NULL : "screen: x y width height radius";
		else if (!strcmp(c, "color"))
			why = hex_colors(v, &lk->body, &lk->key) ? NULL : "color: two RRGGBB";
		else if (strcmp(c, "driver") && strcmp(c, "sticks") && strcmp(c, "absent") && strcmp(c, "hidden") &&
			 strcmp(c, "guess"))
			why = "an unknown key";	/* those for tests/devices.py only */
	}
	if (!why && (lk->w <= 0 || !lk->n))
		why = "no body or no controls";
	if (why) {
		LOGW("ui-check", "padmap: the description of \"%s\", line %d: %s", name, no, why);
		return false;
	}
	/* what is drawn: the body, its parts, every control */
	lk->x1 = lk->y1 = 0;
	lk->x2 = lk->w;
	lk->y2 = lk->h;
	for (int i = 0; i < lk->n_parts; i++) {
		const float *q = lk->part[i];

		lk->x1 = LV_MIN(lk->x1, q[0] - q[2] / 2);
		lk->y1 = LV_MIN(lk->y1, q[1] - q[3] / 2);
		lk->x2 = LV_MAX(lk->x2, q[0] + q[2] / 2);
		lk->y2 = LV_MAX(lk->y2, q[1] + q[3] / 2);
	}
	for (int i = 0; i < lk->n; i++) {
		const struct spot *sp = &lk->spots[i];

		lk->x1 = LV_MIN(lk->x1, sp->x - sp->w / 2);
		lk->y1 = LV_MIN(lk->y1, sp->y - sp->h / 2);
		lk->x2 = LV_MAX(lk->x2, sp->x + sp->w / 2);
		lk->y2 = LV_MAX(lk->y2, sp->y + sp->h / 2);
	}
	return true;
}

/* Which device to draw (see the top) */
static const char *look_name(void)
{
	const char *env = getenv("BARE_APP_DEVICE");
	const struct gui_ctx *c = view_ctx();
	const struct platform *pf = view_platform();

	if (env && *env)
		return env;
	if (c && (c->input.devices & INPUT_DEV_PAD))
		return "pad";
	return pf && pf->look ? pf->look : "pad";
}

/* ---- geometry ------------------------------------------------------------------ */

/* The device in obj: as large as the object's width and height let, in its
 * middle */
static struct frame frame_of(lv_obj_t *obj, const struct padmap *pm)
{
	const struct look *lk = &pm->lay;
	float bw = lk->x2 - lk->x1, bh = lk->y2 - lk->y1;
	struct frame f;
	int32_t w, h;

	lv_obj_get_coords(obj, &f.area);
	w = lv_area_get_width(&f.area);
	h = lv_area_get_height(&f.area);
	f.s = LV_MIN((float)w / bw, (float)h / bh);
	f.x0 = f.area.x1 + (w - bw * f.s) / 2 - lk->x1 * f.s;
	f.y0 = f.area.y1 + (h - bh * f.s) / 2 - lk->y1 * f.s;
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

/* Its middle and size: the area */
static lv_area_t mid_box(const struct frame *f, const float *v)
{
	return box(f, v[0] - v[2] / 2, v[1] - v[3] / 2, v[2], v[3]);
}

static lv_area_t spot_area(const struct frame *f, const struct spot *sp)
{
	return box(f, sp->x - sp->w / 2, sp->y - sp->h / 2, sp->w, sp->h);
}

static bool is_round(const struct spot *sp)
{
	return sp->shape == SH_CIRCLE || sp->shape == SH_STICK;
}

static bool is_decor(const struct spot *sp)
{
	return sp->id < 0;
}

static bool drawn(const struct padmap *pm, const struct spot *sp)
{
	if (is_decor(sp) || pm->lay.pad)
		return true;	/* a pad's own: all of them */
	if (sp->id >= GP_COUNT)
		return pm->sticks[sp->id - GP_COUNT];
	return pm->present & GP_BIT(sp->id);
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

static void text_in(lv_layer_t *layer, const lv_area_t *a, const char *t, const lv_font_t *font, lv_color_t c)
{
	lv_draw_label_dsc_t d;

	lv_draw_label_dsc_init(&d);
	d.text = t;
	d.text_local = 1;
	d.font = font;
	d.color = c;
	d.align = LV_TEXT_ALIGN_LEFT;
	lv_draw_label(layer, &d, a);
}

/* Where the text on sp goes, its ink (not its line) in the middle of the
 * control: *room for lv_draw_label (left aligned), *mx, *my the ink's
 * middle ×2 (tests); false if the ink does not fit inside it (a round
 * one: see below) */
static bool text_place(const struct frame *f, const struct spot *sp, const lv_font_t *font, lv_area_t *room,
		       int32_t *mx2, int32_t *my2)
{
	lv_area_t a = spot_area(f, sp);
	int32_t lh = lv_font_get_line_height(font), base = lh - font->base_line;	/* the baseline from the top */
	int32_t pen = 0, ix1 = INT32_MAX, ix2 = INT32_MIN, iy1 = INT32_MAX, iy2 = INT32_MIN;
	int32_t cx2 = a.x1 + a.x2 + 1, cy2 = a.y1 + a.y2 + 1, x, y;

	for (const char *p = sp->text; *p; p++) {
		lv_font_glyph_dsc_t g;

		if (!lv_font_get_glyph_dsc(font, &g, (uint32_t)(unsigned char)*p, (uint32_t)(unsigned char)p[1]))
			continue;
		if (g.box_w && g.box_h) {
			ix1 = LV_MIN(ix1, pen + g.ofs_x);
			ix2 = LV_MAX(ix2, pen + g.ofs_x + (int32_t)g.box_w);
			iy1 = LV_MIN(iy1, base - g.ofs_y - (int32_t)g.box_h);
			iy2 = LV_MAX(iy2, base - g.ofs_y);
		}
		pen += g.adv_w;
	}
	if (ix1 > ix2)
		return false;
	/* the ink's middle on the control's: x + (ix1 + ix2) / 2 = cx */
	x = (cx2 - ix1 - ix2) / 2;
	y = (cy2 - iy1 - iy2) / 2;
	*room = (lv_area_t){ x, y, x + pen + 1, y + lh - 1 };
	if (mx2)
		*mx2 = 2 * x + ix1 + ix2;
	if (my2)
		*my2 = 2 * y + iy1 + iy2;
	if (is_round(sp)) {
		/* its sides inside the circle; its box's corners (empty in a
		 * letter: A, Y) may reach the circle's edge */
		float r = (a.x2 - a.x1 + 1) / 2.0f, dx = (ix2 - ix1) / 2.0f, dy = (iy2 - iy1) / 2.0f;

		return LV_MAX(dx, dy) <= r - 1.5f && dx * dx + dy * dy <= (r + 1) * (r + 1);
	}
	return x + ix1 > a.x1 && x + ix2 < a.x2 + 1 && y + iy1 > a.y1 && y + iy2 < a.y2 + 1;
}

/* The frame of pm for obj's area now; the texts on the controls chosen
 * again (and the tests' lines logged) only when that changed */
static struct frame layout(lv_obj_t *obj, struct padmap *pm)
{
	lv_area_t a;

	lv_obj_get_coords(obj, &a);
	if (pm->laid && !memcmp(&a, &pm->laid_f.area, sizeof(a)))
		return pm->laid_f;
	pm->laid_f = frame_of(obj, pm);
	pm->laid = true;
	/* the texts on the controls: a shape's all, or none of them; in the
	 * compact font, else in Montserrat's 12 px (Latin: A B X Y, I V) */
	pm->letters_of = 0;
	for (int sh = 0; sh <= SH_GRILLE; sh++) {
		const lv_font_t *fonts[] = { ui_font(UI_TEXT_COMPACT), &lv_font_montserrat_12 };

		for (int k = 0; k < 2 && !(pm->letters_of & (1u << sh)); k++) {
			bool any = false, all = true;

			for (int i = 0; i < pm->lay.n; i++) {
				const struct spot *sp = &pm->lay.spots[i];
				lv_area_t t;

				if (sp->shape != (enum shape)sh || !sp->text[0] || !drawn(pm, sp))
					continue;
				any = true;
				all &= text_place(&pm->laid_f, sp, fonts[k], &t, NULL, NULL);
			}
			if (any && all) {
				pm->letters_of |= 1u << sh;
				pm->letters_font[sh] = fonts[k];
			}
		}
	}
	for (int i = 0; i < pm->lay.n; i++) {
		const struct spot *sp = &pm->lay.spots[i];
		lv_area_t t, sa = spot_area(&pm->laid_f, sp);
		int32_t mx2, my2;

		if (sp->text[0] && drawn(pm, sp) && (pm->letters_of & (1u << sp->shape))) {
			text_place(&pm->laid_f, sp, pm->letters_font[sp->shape], &t, &mx2, &my2);
			LOGD("padmap", "text %s on %s: its middle %d.%d,%d.%d, the control's %d.%d,%d.%d", sp->text,
			     ctl_name(sp->id), (int)mx2 / 2, (int)(mx2 & 1) * 5, (int)my2 / 2, (int)(my2 & 1) * 5,
			     (int)(sa.x1 + sa.x2 + 1) / 2, (int)((sa.x1 + sa.x2 + 1) & 1) * 5,
			     (int)(sa.y1 + sa.y2 + 1) / 2, (int)((sa.y1 + sa.y2 + 1) & 1) * 5);
		}
	}
	/* tests: where each control is drawn (the focus's light measured on a
	 * shot), the device in its object (as large as it lets) */
	for (int i = 0; i < pm->lay.n; i++) {
		const struct spot *sp = &pm->lay.spots[i];
		lv_area_t sa = spot_area(&pm->laid_f, sp);

		if (!is_decor(sp) && drawn(pm, sp))
			LOGD("padmap", "drawn %s at %d,%d..%d,%d", ctl_name(sp->ctl), (int)sa.x1, (int)sa.y1, (int)sa.x2,
			     (int)sa.y2);
	}

	LOGD("padmap", "the device %d..%d x %d..%d in %d..%d x %d..%d", (int)(pm->laid_f.x0 + pm->lay.x1 * pm->laid_f.s),
	     (int)(pm->laid_f.x0 + pm->lay.x2 * pm->laid_f.s), (int)(pm->laid_f.y0 + pm->lay.y1 * pm->laid_f.s),
	     (int)(pm->laid_f.y0 + pm->lay.y2 * pm->laid_f.s), (int)a.x1, (int)a.x2, (int)a.y1, (int)a.y2);
	return pm->laid_f;
}

static void draw_grille(lv_layer_t *layer, const struct frame *f, const struct look *lk, const struct spot *sp)
{
	/* holes about 2 mm apart, every other row shifted half way */
	int cols = LV_MAX((int)(sp->w / 2.2f), 1), rows = LV_MAX((int)(sp->h / 2.2f), 1);
	float d = LV_MAX(0.8f, 2.0f / f->s);	/* a hole: 0.8 mm, at least 2 px */
	lv_color_t hole = lv_color_darken(lk->body, LV_OPA_50);

	for (int r = 0; r < rows; r++)
		for (int c = 0; c < cols - (r & 1); c++) {
			float x = sp->x - sp->w / 2 + (c + 0.5f + (r & 1) * 0.5f) * sp->w / cols;
			float y = sp->y - sp->h / 2 + (r + 0.5f) * sp->h / rows;
			lv_area_t a = box(f, x - d / 2, y - d / 2, d, d);

			rect(layer, &a, hole, LV_RADIUS_CIRCLE, hole, 0);
		}
}

static bool lit_dpad(const struct spot *sp)
{
	return sp->ctl >= GP_UP && sp->ctl <= GP_RIGHT;
}

static bool lit(const struct padmap *pm, const struct spot *sp)
{
	if (pm->focus == UI_PADMAP_DPAD)	/* the whole D-pad */
		return lit_dpad(sp);
	return sp->ctl >= 0 && pm->focus == sp->ctl;
}

static int32_t spot_radius(const struct frame *f, const struct spot *sp)
{
	if (sp->shape == SH_CIRCLE || sp->shape == SH_PILL || sp->shape == SH_STICK)
		return LV_RADIUS_CIRCLE;
	if (sp->shape == SH_ARM)
		return LV_MAX((int32_t)(f->s * 0.8f), 1);
	return LV_MAX((int32_t)(f->s * LV_MIN(sp->w, sp->h) / 4), 1);
}

static void draw_spot(lv_layer_t *layer, const struct frame *f, const struct padmap *pm, const struct spot *sp)
{
	const struct look *lk = &pm->lay;
	lv_area_t a = spot_area(f, sp);
	bool on = lit(pm, sp);
	lv_color_t bg = on ? UI_COLOR_ACCENT : lk->key;

	switch (sp->shape) {
	case SH_GRILLE:
		draw_grille(layer, f, lk, sp);
		return;
	case SH_STICK: {
		lv_area_t knob = box(f, sp->x - sp->w * 0.32f, sp->y - sp->h * 0.32f, sp->w * 0.64f, sp->h * 0.64f);

		/* its well darker than the body, the cap a control's colour; in
		 * focus: the whole stick filled, its cap dark in it */
		rect(layer, &a, on ? UI_COLOR_ACCENT : lv_color_darken(lk->body, LV_OPA_40), LV_RADIUS_CIRCLE,
		     on ? UI_COLOR_ACCENT : lv_color_lighten(lk->body, LV_OPA_10), LV_MAX((int32_t)f->s, 1));
		rect(layer, &knob, on ? COLOR_INK : lk->key, LV_RADIUS_CIRCLE, bg, 0);
		return;
	}
	case SH_HUB:
		rect(layer, &a, lk->key, 0, lk->key, 0);	/* the arms' middle */
		return;
	default:
		break;
	}
	rect(layer, &a, bg, spot_radius(f, sp), bg, 0);
	if (sp->text[0] && (pm->letters_of & (1u << sp->shape))) {
		lv_area_t t;

		if (text_place(f, sp, pm->letters_font[sp->shape], &t, NULL, NULL))
			text_in(layer, &t, sp->text, pm->letters_font[sp->shape], COLOR_INK);
	}
}

/* The ring round the control in focus, over everything: seen on the
 * smallest control and on a shoulder half behind the body; drawn beyond
 * the object where the control is at its edge */
static int32_t ring_out(void)
{
	return 2 * LV_MAX(ui_px(2), 2);
}

static void draw_ring(lv_layer_t *layer, const struct frame *f, const struct spot *sp)
{
	lv_area_t a = spot_area(f, sp);
	int32_t w = LV_MAX(ui_px(2), 2), gap = ring_out() - w, r = spot_radius(f, sp);
	lv_draw_rect_dsc_t d;

	lv_area_increase(&a, gap + w, gap + w);
	lv_draw_rect_dsc_init(&d);
	d.bg_opa = LV_OPA_TRANSP;
	d.border_color = UI_COLOR_ACCENT;
	d.border_width = w;
	d.radius = r == LV_RADIUS_CIRCLE ? r : r + gap + w;
	lv_draw_rect(layer, &d, &a);
}

static void on_draw(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target_obj(e);
	struct padmap *pm = lv_obj_get_user_data(obj);
	lv_layer_t *layer = lv_event_get_layer(e);
	const struct look *lk = &pm->lay;
	lv_color_t edge = lv_color_lighten(lk->body, LV_OPA_20);
	struct frame f = layout(obj, pm);
	lv_area_t a;

	/* the shoulders behind the body's top edge, then the body */
	for (int i = 0; i < lk->n; i++)
		if (lk->spots[i].shape == SH_SHOULDER && drawn(pm, &lk->spots[i]))
			draw_spot(layer, &f, pm, &lk->spots[i]);
	for (int i = 0; i < lk->n_parts; i++) {
		a = mid_box(&f, lk->part[i]);
		rect(layer, &a, lk->body, (int32_t)(f.s * lk->part[i][4]), edge, 1);
	}
	a = box(&f, 0, 0, lk->w, lk->h);
	rect(layer, &a, lk->body, (int32_t)(f.s * lk->r), edge, 1);
	for (int i = 0; i < lk->n_parts; i++) {
		/* one outline: a part again over the body, a pixel inside its own
		 * (the body's edge across it goes) */
		lv_area_t g = mid_box(&f, lk->part[i]);

		g.x1 += 1;
		g.y1 += 1;
		g.x2 -= 1;
		g.y2 -= 1;
		rect(layer, &g, lk->body, (int32_t)(f.s * lk->part[i][4]) - 1, lk->body, 0);
	}
	if (lk->screen) {
		a = mid_box(&f, lk->frame);
		rect(layer, &a, COLOR_FRAME, (int32_t)(f.s * lk->frame[4]), COLOR_FRAME, 0);
		a = mid_box(&f, lk->panel);
		rect(layer, &a, COLOR_PANEL, (int32_t)(f.s * lk->panel[4]), UI_COLOR_LINE, 1);
	}
	for (int i = 0; i < lk->n; i++)
		if (lk->spots[i].shape != SH_SHOULDER && drawn(pm, &lk->spots[i]))
			draw_spot(layer, &f, pm, &lk->spots[i]);
	for (int i = 0; i < lk->n; i++)
		if (!is_decor(&lk->spots[i]) && drawn(pm, &lk->spots[i]) && lit(pm, &lk->spots[i]) &&
		    lk->spots[i].shape != SH_ARM)	/* a D-pad's arm: its fill (a ring would cross the others) */
			draw_ring(layer, &f, &lk->spots[i]);
}

/* What a pad's button presses here: the pad driver's table (input_pad_as(),
 * pad_keys_as()); BARE_APP_PAD_AS="start=f1,select=f2,menu=f6" in its stead
 * (tests on a PC, which has no pad driver: the GO Ultra's table) */
static int pad_as(int id)
{
	const char *env = getenv("BARE_APP_PAD_AS");
	char buf[160], *save = NULL;

	if (!env || !*env)
		return input_pad_as(id);
	snprintf(buf, sizeof(buf), "%s", env);
	for (char *t = strtok_r(buf, ", ", &save); t; t = strtok_r(NULL, ", ", &save)) {
		char *eq = strchr(t, '=');

		if (!eq)
			continue;
		*eq = '\0';
		if (gp_button_from_name(t) == id)
			return gp_button_from_name(eq + 1);
	}
	return id;
}

static void on_delete(lv_event_t *e)
{
	lv_free(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
}

lv_obj_t *ui_padmap_create(lv_obj_t *parent, uint32_t buttons, bool left_stick, bool right_stick)
{
	lv_obj_t *obj = lv_obj_create(parent);
	struct padmap *pm = lv_malloc_zeroed(sizeof(*pm));
	const char *name = look_name();

	lv_obj_remove_style_all(obj);
	lv_obj_set_scrollable(obj, false);
	lv_obj_set_clickable(obj, false);
	if (!pm)
		return obj;
	if (!look_read(name, &pm->lay) && strcmp(name, "pad") && !look_read("pad", &pm->lay)) {
		lv_free(pm);
		return obj;	/* nothing to draw (said) */
	}
	pm->present = buttons;
	pm->sticks[0] = left_stick;
	pm->sticks[1] = right_stick;
	pm->focus = -1;
	/* a pad's buttons: those of the device they press (Start: F1 on the GO Ultra) */
	if (pm->lay.pad)
		for (int i = 0; i < pm->lay.n; i++) {
			struct spot *sp = &pm->lay.spots[i];

			if (sp->id >= 0 && sp->id < GP_COUNT)
				sp->ctl = (int8_t)pad_as(sp->id);
		}
	lv_obj_set_user_data(obj, pm);
	lv_obj_add_event_cb(obj, on_draw, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_set_ext_draw_size(obj, ring_out() + 1);	/* the ring at the object's edge */
	lv_obj_refresh_ext_draw_size(obj);
	lv_obj_add_event_cb(obj, on_delete, LV_EVENT_DELETE, NULL);
	LOGD("padmap", "%s (%s)", pm->lay.name, pm->lay.title);
	/* tests: what is drawn, as the description says it (tests/devices.py) */
	for (int i = 0; i < pm->lay.n; i++) {
		const struct spot *sp = &pm->lay.spots[i];

		if (!is_decor(sp) && drawn(pm, sp))
			LOGD("padmap", "control %s %s %.1f %.1f %.1f %.1f as %s", ctl_name(sp->id), shape_names[sp->shape],
			     (double)sp->x, (double)sp->y, (double)sp->w, (double)sp->h, ctl_name(sp->ctl));
	}
	return obj;
}

static const char *ctl_name(int ctl)
{
	return ctl == GP_COUNT ? "lstick" : ctl == GP_COUNT + 1 ? "rstick" : ctl == UI_PADMAP_DPAD ? "dpad" :
	       ctl >= 0 ? gp_button_name(ctl) : "-";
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

/* Whether control ctl is drawn (a pad's: one of its buttons presses it) */
bool ui_padmap_shows(lv_obj_t *obj, int ctl)
{
	struct padmap *pm = lv_obj_get_user_data(obj);

	if (!pm)
		return true;	/* nothing drawn at all: not said of each control */
	for (int i = 0; i < pm->lay.n; i++)
		if (!is_decor(&pm->lay.spots[i]) && drawn(pm, &pm->lay.spots[i]) &&
		    (pm->lay.spots[i].ctl == ctl || (ctl == UI_PADMAP_DPAD && lit_dpad(&pm->lay.spots[i]))))
			return true;
	return false;
}

bool ui_padmap_is_pad(lv_obj_t *obj)
{
	struct padmap *pm = lv_obj_get_user_data(obj);

	return pm && pm->lay.pad;
}

/* The drawing's height for a width (all of it: the shoulders over the body
 * too), 0 if nothing is drawn */
int32_t ui_padmap_height_for(lv_obj_t *obj, int32_t width)
{
	struct padmap *pm = lv_obj_get_user_data(obj);
	float bw, bh;

	if (!pm)
		return 0;
	bw = pm->lay.x2 - pm->lay.x1;
	bh = pm->lay.y2 - pm->lay.y1;
	return (int32_t)ceilf(width * bh / bw);
}
