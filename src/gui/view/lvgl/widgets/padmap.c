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
 * input_pad_as(), its Start says what F1 does on the GO Ultra), else the
 * platform's look (hal/platform.h); "pad" if it has none. A new device: a
 * description and its platform's look (docs/ARCHITECTURE.md, "Схема
 * приставки в «Управлении»"); tests/devices.py checks each one against the
 * platform's driver and itself (inside the body, nothing overlaps).
 *
 * One renderer for all of them: the millimetres scaled into the object, the
 * shoulders behind the body's top edge, the body, the screen black in its
 * frame, the controls lighter than the body, only those the device has
 * (input_buttons_present(), the sticks; a pad has all of its own).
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
 * cross; a leader that would run across another control drawn (F3's past
 * F2) bends over it, or under it (leader_route()); the decorations (the
 * D-pad's hub, a grille) are no obstacle.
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
 * is logged as "ui-check: ...", and so is a description that does not
 * read. Tests: the look and each control drawn, each label and the focus
 * logged at the debug level ("padmap: ...").
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"
#include "hal/platform.h"

#define CTLS (GP_COUNT + 2)	/* the buttons, then the left and the right stick */
#define LABEL_MAX 96
#define SPOTS_MAX 48
#define PARTS_MAX 4
/* The device's part of the object's width with labels: the largest of these
 * that cuts no label (else the one that cuts fewest) */
static const float device_parts[] = { 0.86f, 0.80f, 0.74f, 0.68f, 0.62f, 0.56f, 0.50f, 0.44f };
#define PARTS ((int)(sizeof(device_parts) / sizeof(device_parts[0])))
#define COLOR_LEADER lv_color_hex(0x666d79)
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
	int8_t ctl;		/* the device's control it is (labels, the focus): a pad's through
				 * input_pad_as(); -1 none */
	enum shape shape;
	float x, y, w, h;	/* millimetres: its middle, its size */
	char text[8];		/* on the control */
	int8_t edge;		/* the side of the body its label goes to (enum edge), -1 the nearest */
};

/* The sides of the device a label goes to: a column at the left and at the
 * right, a band over and under it */
enum edge { E_LEFT, E_RIGHT, E_TOP, E_BOTTOM, EDGES };
static const char *const edge_names[EDGES] = { "left", "right", "top", "bottom" };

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

/* A label as laid out: its control, where it goes, what of it is shown */
struct callout {
	int ctl;
	int32_t ax, ay;		/* the control's edge towards the column: the order */
	int32_t key;		/* its place in a column's order: ay, or under the controls
				 * between it and the column (its leader goes under them) */
	lv_area_t area;		/* the control drawn */
	bool round;
	int32_t tx, ty;		/* the leader's end on the control (leader_end()) */
	int32_t y;		/* the label's top */
	int32_t x, w;		/* a band's: the label's left, its width */
	int lines;		/* 1 to 3 */
	int bends;		/* the leader goes by k[0..bends) round a control */
	lv_point_t k[2];
	const lv_font_t *font;
	char text[LABEL_MAX + 8];	/* shown: whole, or cut with dots */
};

struct side {
	int n;
	struct callout c[CTLS];
	int32_t x1, x2;		/* the column; a band: where its labels may be */
	int32_t y1, y2;		/* a band: its height */
	bool right;
	enum edge where;
};

struct frame {
	float s;		/* pixels a millimetre */
	float x0, y0;		/* the drawing's (0, 0) */
	lv_area_t area;		/* the object's */
};

struct padmap {
	struct look lay;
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
	struct side laid_sides[EDGES];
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
	sp->edge = -1;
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
	int id = -1, sh = -1, edge;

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
	text = NULL;
	edge = -1;
	for (char *t = strtok_r(NULL, " \t", &save); t; t = strtok_r(NULL, " \t", &save)) {
		if (!strncmp(t, "label=", 6)) {
			for (int k = 0; k < EDGES; k++)
				if (!strcmp(t + 6, edge_names[k]))
					edge = k;
			if (edge < 0)
				return "label= left, right, top or bottom";
		} else if (text) {
			return "one text on a control";
		} else {
			text = t;
		}
	}
	if (v[2] <= 0 || v[3] <= 0)
		return "a size not positive";
	if (as[sh] == SH_ARM) {
		if (strcmp(idn, "dpad") || v[3] >= v[2])
			return "a dpad: id dpad, its arms narrower than it";
		dpad_add(lk, v[0], v[1], v[2], v[3]);
		for (int i = lk->n - 5; i >= 0 && i < lk->n; i++)
			lk->spots[i].edge = (int8_t)edge;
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
	lk->spots[lk->n - 1].edge = (int8_t)edge;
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

/* The device in obj: part of its width with labels (the columns the
 * rest), between the bands over and under it (top, bottom pixels high) */
static struct frame frame_of(lv_obj_t *obj, const struct padmap *pm, float part, int32_t top, int32_t bottom)
{
	const struct look *lk = &pm->lay;
	float bw = lk->x2 - lk->x1, bh = lk->y2 - lk->y1;
	struct frame f;
	int32_t w, h;
	float dw;

	lv_obj_get_coords(obj, &f.area);
	w = lv_area_get_width(&f.area);
	h = lv_area_get_height(&f.area) - top - bottom;
	/* with labels the device takes the middle, the columns the sides */
	dw = pm->labels ? w * part : (float)w;
	f.s = LV_MIN(dw / bw, (float)h / bh);
	f.x0 = f.area.x1 + (w - bw * f.s) / 2 - lk->x1 * f.s;
	f.y0 = f.area.y1 + top + (h - bh * f.s) / 2 - lk->y1 * f.s;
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
	return LV_MAX(lv_font_get_line_height(font) / 6, ui_px(4));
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
	if (s->where == E_TOP || s->where == E_BOTTOM) {
		/* a band's: under (over) the middle of its label */
		*x0 = c->x + c->w / 2;
		*y0 = s->where == E_TOP ? y + label_h(c) + ui_px(2) : y - ui_px(2);
		return;
	}
	*x0 = s->right ? s->x1 - ui_px(3) : s->x2 + ui_px(3);
	*y0 = y + label_h(c) / 2;
}

/* The segment (x0, y0)-(x1, y1) misses the spot drawn as a: by more than
 * pad pixels (a round one by its circle) */
static bool misses(const struct spot *sp, lv_area_t a, int32_t pad, float x0, float y0, float x1, float y1)
{
	float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;

	if (is_round(sp)) {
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
	for (int i = 0; i < pm->lay.n; i++) {
		const struct spot *sp = &pm->lay.spots[i];

		/* the decorations are no obstacle (the D-pad's hub, a grille) */
		if ((ctl >= 0 && sp->ctl == ctl) || is_decor(sp) || !drawn(pm, sp) ||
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
	if (s->where == E_TOP || s->where == E_BOTTOM) {
		/* from over (under) it: the middle of its edge that way */
		end[n++] = s->where == E_TOP ? top : bottom;
		return n;
	}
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
	lv_area_t a = spot_area(f, &pm->lay.spots[at]);
	int32_t near = ui_px(3) + 1;
	bool grew = true;

	while (grew) {
		grew = false;
		for (int i = 0; i < pm->lay.n; i++) {
			const struct spot *sp = &pm->lay.spots[i];
			lv_area_t b = spot_area(f, sp);

			if ((ctl >= 0 && sp->ctl == ctl) || is_decor(sp) || !drawn(pm, sp) || (b.x1 >= a.x1 && b.x2 <= a.x2 && b.y1 >= a.y1 &&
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
static bool leaders_cross(const struct side *s, const struct callout *a, const struct side *t,
			  const struct callout *b);

/* c's leader crosses none of those laid before it on its side */
static bool apart(const struct side *s, const struct callout *c)
{
	for (const struct callout *o = s->c; o < c; o++)
		if (leaders_cross(s, c, s, o))
			return false;
	return true;
}

static void leader_route(const struct padmap *pm, const struct frame *f, const struct side *s, struct callout *c)
{
	int32_t x0, y0, pad = LEADER_PAD + 2;
	lv_point_t end[4];
	int at, n = leader_ends(s, c, end);
	bool under;

	c->bends = 0;
	leader_start(s, c, c->y, &x0, &y0);
	for (int i = 0; i < n; i++) {
		c->tx = end[i].x;
		c->ty = end[i].y;
		if (segment_clear(pm, f, c->ctl, x0, y0, c->tx, c->ty, NULL) && apart(s, c))
			return;
	}
	/* a control behind its group (lay_out()'s key): to the way over or
	 * under the group (the middle of the room there), along it past the
	 * group, to the control's far side */
	if (c->key != c->ay) {
		int32_t ends_x[2] = { s->right ? c->area.x1 : c->area.x2, (c->area.x1 + c->area.x2) / 2 };
		int32_t ends_y[2] = { (c->area.y1 + c->area.y2) / 2, c->key < c->ay ? c->area.y1 : c->area.y2 };

		if (!segment_clear(pm, f, c->ctl, x0, y0, end[0].x, end[0].y, &at)) {
			lv_area_t a = cluster_area(pm, f, at, c->ctl);
			int32_t near = s->right ? a.x2 + pad : a.x1 - pad, far = s->right ? a.x1 - pad : a.x2 + pad;

			for (int i = 0; i < 2; i++) {
				c->bends = 2;
				c->k[0] = (lv_point_t){ near, c->key };
				c->k[1] = (lv_point_t){ far, c->key };
				c->tx = ends_x[i];
				c->ty = ends_y[i];
				if (leader_clear(pm, f, s, c, NULL) && apart(s, c))
					return;
			}
		}
	}
	/* round a control the way its label is (a label lower than its
	 * control: under it), so that it passes the leaders before it */
	under = y0 > (c->area.y1 + c->area.y2) / 2;
	for (int i = 0; i < n; i++) {
		lv_area_t a;

		c->bends = 0;
		c->tx = end[i].x;
		c->ty = end[i].y;
		if (segment_clear(pm, f, c->ctl, x0, y0, c->tx, c->ty, &at)) {
			if (apart(s, c))
				return;
			continue;	/* clear of the controls, across a leader: another end */
		}
		a = cluster_area(pm, f, at, c->ctl);
		for (int w = 0; w < 4; w++) {
			int way = under ? w ^ 1 : w;	/* 0 over, 1 under; 2, 3 the same by the corners */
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
			if (leader_clear(pm, f, s, c, NULL) && apart(s, c))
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
		/* a control behind its group: its label at the way under the group */
		s->c[i].y = LV_MAX(s->c[i].key - label_h(&s->c[i]) / 2, top);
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

static lv_area_t label_area(const struct side *s, const struct callout *c);

/* The side a control's label goes to: its description's, else the side of
 * the body nearest to it */
static enum edge edge_of(const struct look *lk, const struct spot *sp)
{
	float d[EDGES] = { sp->x, lk->w - sp->x, sp->y, lk->h - sp->y };
	int best = 0;

	if (sp->edge >= 0)
		return (enum edge)sp->edge;
	for (int k = 1; k < EDGES; k++)
		if (d[k] < d[best])
			best = k;
	return (enum edge)best;
}

#define BAND_LINES 2
/* The hint line's font for the labels unless the compact one lets the
 * device be this many times larger */
#define SMALL_FONT_GAIN 0.97f

/* The width of a label's text broken as fit() broke it: its longest line */
static int32_t text_width(const char *t, const lv_font_t *font)
{
	char line[LABEL_MAX + 8];
	int32_t widest = 0;

	while (*t) {
		size_t n = strcspn(t, "\n");

		snprintf(line, sizeof(line), "%.*s", (int)n, t);
		widest = LV_MAX(widest, width_of(line, font));
		t += n;
		if (*t == '\n')
			t++;
	}
	return widest;
}

/* The narrowest width that holds t in lines lines broken at spaces (its
 * longest word at least), 0 if none does */
static int32_t narrowest(const char *t, const lv_font_t *font, int lines)
{
	int32_t lo = 1, hi = width_of(t, font);

	if (!fits(t, font, hi, lines))
		return 0;
	while (lo < hi) {
		int32_t mid = (lo + hi) / 2;

		if (fits(t, font, mid, lines))
			hi = mid;
		else
			lo = mid + 1;
	}
	return hi;
}

/* A band's labels in font, across w pixels: each in one line; while they
 * do not fit side by side, the widest of one line in two (as narrow as two
 * lines let it be); then, the widest cut with dots to its share. How many
 * lines the band needs */
static int band_fit(struct side *s, const struct padmap *pm, const lv_font_t *font, int32_t w)
{
	int32_t gap = ui_px(8), used;
	int lines = s->n ? 1 : 0;

	for (int i = 0; i < s->n; i++) {
		s->c[i].font = font;
		s->c[i].lines = 1;
		s->c[i].w = width_of(pm->label[s->c[i].ctl], font);
	}
	for (;;) {
		int widest = -1;

		used = s->n ? (s->n - 1) * gap : 0;
		for (int i = 0; i < s->n; i++) {
			used += s->c[i].w;
			if (s->c[i].lines < BAND_LINES && (widest < 0 || s->c[i].w > s->c[widest].w) &&
			    narrowest(pm->label[s->c[i].ctl], font, BAND_LINES))
				widest = i;
		}
		if (used <= w || widest < 0)
			break;
		s->c[widest].lines = BAND_LINES;
		s->c[widest].w = narrowest(pm->label[s->c[widest].ctl], font, BAND_LINES);
	}
	if (used > w) {
		/* still too wide: the widest cut, to an equal share at most */
		int32_t share = s->n ? (w - (s->n - 1) * gap) / s->n : w;

		for (int i = 0; i < s->n; i++)
			s->c[i].w = LV_MIN(s->c[i].w, LV_MAX(share, 1));
	}
	for (int i = 0; i < s->n; i++) {
		struct callout *c = &s->c[i];

		fit(c->text, sizeof(c->text), pm->label[c->ctl], font, c->w, c->lines);
		c->w = text_width(c->text, font);
		lines = LV_MAX(lines, c->lines);
	}
	return lines;
}

/* A band's labels from the left: each over (under) its control unless the
 * one before is there (and the gap), pushed back from the right end if they
 * ran out of room; y: the band's lines, the labels at the device's side */
static void band_place(const struct padmap *pm, const struct frame *f, struct side *s)
{
	int32_t gap = ui_px(8);

	for (int i = 0; i < s->n; i++) {
		struct callout *c = &s->c[i];
		int32_t cx = (c->area.x1 + c->area.x2) / 2;

		c->x = LV_MAX(cx - c->w / 2, s->x1);
		if (i)
			c->x = LV_MAX(c->x, s->c[i - 1].x + s->c[i - 1].w + gap);
		c->y = s->where == E_TOP ? s->y2 - label_h(c) : s->y1;
	}
	for (int i = s->n - 1; i >= 0; i--) {
		struct callout *c = &s->c[i];
		int32_t max = i == s->n - 1 ? s->x2 + 1 - c->w : s->c[i + 1].x - gap - c->w;

		if (c->x > max)
			c->x = max;
	}
	for (int i = 0; i < s->n; i++)
		leader_route(pm, f, s, &s->c[i]);
}

/* The labels of the device drawn as f, in font: the bands over and under
 * it (top, bottom: their lines), the columns at its sides; how many labels
 * are cut or not said */
static int lay_out(const struct padmap *pm, const struct frame *f, const lv_font_t *font, struct side sides[EDGES],
		   int top_lines, int bottom_lines, int ways)
{
	int32_t gap = ui_px(6), lh = lv_font_get_line_height(font);
	int32_t dev_x1 = (int32_t)(f->x0 + pm->lay.x1 * f->s), dev_x2 = (int32_t)(f->x0 + pm->lay.x2 * f->s);
	int32_t top = f->area.y1, bottom = f->area.y2 + 1;
	int cuts = 0;

	memset(sides, 0, EDGES * sizeof(*sides));
	sides[E_LEFT].x1 = f->area.x1;
	sides[E_LEFT].x2 = dev_x1 - gap - 1;
	sides[E_RIGHT].x1 = dev_x2 + gap;
	sides[E_RIGHT].x2 = f->area.x2;
	sides[E_RIGHT].right = true;
	/* the bands right over and under the device (the room left over the
	 * device as wide as it may be: round 2's c290), as wide as it; the
	 * columns the whole height (no label on another: counted below) */
	{
		int32_t dev_y1 = (int32_t)(f->y0 + pm->lay.y1 * f->s), dev_y2 = (int32_t)(f->y0 + pm->lay.y2 * f->s);

		/* over the device's width: the columns beside it are never reached */
		sides[E_TOP].x1 = sides[E_BOTTOM].x1 = dev_x1;
		sides[E_TOP].x2 = sides[E_BOTTOM].x2 = dev_x2;
		sides[E_TOP].y2 = LV_MAX(dev_y1 - ui_px(6), top + top_lines * lh);
		sides[E_TOP].y1 = sides[E_TOP].y2 - top_lines * lh;
		sides[E_BOTTOM].y1 = LV_MIN(dev_y2 + ui_px(6), bottom - bottom_lines * lh);
		sides[E_BOTTOM].y2 = sides[E_BOTTOM].y1 + bottom_lines * lh;
		/* the columns between the bands (with labels): a label of theirs
		 * higher would lead down across a band's leader */
		if (top_lines)
			top = LV_MAX(top, sides[E_TOP].y2);
		if (bottom_lines)
			bottom = LV_MIN(bottom, sides[E_BOTTOM].y1);
	}
	for (int k = 0; k < EDGES; k++)
		sides[k].where = (enum edge)k;
	for (int i = 0; i < pm->lay.n; i++) {
		const struct spot *sp = &pm->lay.spots[i];
		struct callout *c;
		lv_area_t a;
		enum edge e;

		if (sp->ctl < 0 || !drawn(pm, sp) || !pm->label[sp->ctl][0])
			continue;
		a = spot_area(f, sp);
		e = edge_of(&pm->lay, sp);
		c = &sides[e].c[sides[e].n++];
		c->ctl = sp->ctl;
		/* the order along its side: the edge towards its column, the
		 * middle for a band */
		c->ax = e == E_RIGHT ? a.x2 : e == E_LEFT ? a.x1 : (a.x1 + a.x2) / 2;
		c->ay = (a.y1 + a.y2) / 2;
		c->area = a;
		c->round = is_round(sp);
		c->key = c->ay;
		if (e == E_LEFT || e == E_RIGHT) {
			/* another control between it and its column, at its height: its
			 * label after that group's, its leader under the group */
			int32_t to = e == E_LEFT ? f->area.x1 : f->area.x2;
			int at;

			if (!segment_clear(pm, f, c->ctl, c->ax, c->ay, to, c->ay, &at)) {
				lv_area_t g = cluster_area(pm, f, at, c->ctl);
				int32_t above = g.y1 - (int32_t)f->y0, below = (int32_t)(f->y0 + pm->lay.h * f->s) - g.y2;

				/* the way over or under that group: where there is more room
				 * up to the next control (the body's edge if none) */
				for (int k = 0; k < pm->lay.n; k++) {
					const struct spot *o = &pm->lay.spots[k];
					lv_area_t b = spot_area(f, o);

					/* the way runs from the column past the group: what is
					 * over or under any of that */
					int32_t x1 = e == E_LEFT ? f->area.x1 : LV_MIN(g.x1, a.x1) - ui_px(3);
					int32_t x2 = e == E_LEFT ? LV_MAX(g.x2, a.x2) + ui_px(3) : f->area.x2;

					if (is_decor(o) || !drawn(pm, o) || o->shape == SH_SHOULDER || b.x2 < x1 ||
					    b.x1 > x2 || (b.y1 >= g.y1 && b.y2 <= g.y2))
						continue;
					if (b.y2 < g.y1)
						above = LV_MIN(above, g.y1 - b.y2);
					else if (b.y1 > g.y2)
						below = LV_MIN(below, b.y1 - g.y2);
				}
				/* ways: 0 where there is more room, 1 over, 2 under (arrange()
				 * tries each) */
				bool over = ways == 1 || (ways == 0 && above > below);

				c->key = over ? g.y1 - (above + 1) / 2 : g.y2 + (below + 1) / 2;
			}
		}
	}
	for (int e = E_TOP; e <= E_BOTTOM; e++) {
		struct side *sd = &sides[e];

		/* from the left (insertion sort: a few) */
		for (int i = 1; i < sd->n; i++)
			for (int j = i; j > 0 && sd->c[j].ax < sd->c[j - 1].ax; j--) {
				struct callout t = sd->c[j - 1];

				sd->c[j - 1] = sd->c[j];
				sd->c[j] = t;
			}
		if (band_fit(sd, pm, font, sd->x2 - sd->x1 + 1) > (e == E_TOP ? top_lines : bottom_lines)) {
			cuts += sd->n;	/* the band is not as high: another arrangement */
			continue;
		}
		for (int i = 0; i < sd->n; i++)
			cuts += is_cut(sd->c[i].text, pm->label[sd->c[i].ctl]);
		band_place(pm, f, sd);
	}
	for (int s = E_LEFT; s <= E_RIGHT; s++) {
		struct side *sd = &sides[s];

		/* from the top down; at one height from the outside in (the
		 * leader of the farther one stays under the nearer one's) */
		for (int i = 1; i < sd->n; i++)
			for (int j = i; j > 0; j--) {
				struct callout *a = &sd->c[j - 1], *b = &sd->c[j];
				bool after = b->key < a->key || (b->key == a->key && (s ? b->ax > a->ax : b->ax < a->ax));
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
	/* a leader across a control or another leader: as a cut (another
	 * arrangement, if one has none) */
	for (int s = 0; s < EDGES; s++)
		for (int i = 0; i < sides[s].n; i++) {
			const struct callout *c = &sides[s].c[i];

			cuts += !leader_clear(pm, f, &sides[s], c, NULL);
			for (int t = s; t < EDGES; t++)
				for (int j = t == s ? i + 1 : 0; j < sides[t].n; j++)
					cuts += leaders_cross(&sides[s], c, &sides[t], &sides[t].c[j]);
		}
	/* (the columns between the bands: see above) a column's label on a
	 * band's: as a cut (another arrangement) */
	for (int s = E_LEFT; s <= E_RIGHT; s++)
		for (int e = E_TOP; e <= E_BOTTOM; e++)
			for (int i = 0; i < sides[s].n; i++)
				for (int j = 0; j < sides[e].n; j++) {
					lv_area_t a = label_area(&sides[s], &sides[s].c[i]), b = label_area(&sides[e], &sides[e].c[j]);

					if (a.x1 <= b.x2 && b.x1 <= a.x2 && a.y1 <= b.y2 && b.y1 <= a.y2)
						cuts++;
				}
	return cuts;
}

/* The lines a band needs over (under) the device drawn as f, in font */
static int band_lines(const struct padmap *pm, const struct frame *f, const lv_font_t *font, enum edge e)
{
	struct side band;
	int32_t dev_w = (int32_t)((pm->lay.x2 - pm->lay.x1) * f->s);

	memset(&band, 0, sizeof(band));
	band.where = e;
	for (int i = 0; i < pm->lay.n; i++) {
		const struct spot *sp = &pm->lay.spots[i];

		if (sp->ctl >= 0 && drawn(pm, sp) && pm->label[sp->ctl][0] && edge_of(&pm->lay, sp) == e)
			band.c[band.n++].ctl = sp->ctl;
	}
	return band_fit(&band, pm, font, dev_w);
}

/* The device as large as its labels let it be, in the hint line's font,
 * else in the compact one (B-2's review 4): the first of the hint line's
 * font, then the compact one, and of the largest device to the smallest,
 * that cuts no label; else the one that cuts fewest. The bands over and
 * under it as high as their labels need at that size (round 2's c290:
 * the room over and under the device used). f, sides */
static void arrange(lv_obj_t *obj, const struct padmap *pm, struct frame *f, struct side sides[EDGES])
{
	const lv_font_t *fonts[2] = { UI_FONT_SMALL, ui_font(UI_TEXT_COMPACT) };
	int best_k = 0, best_p = PARTS - 1, fewest = 1 << 30, best_t = 0, best_b = 0, best_w = 0, ways = 0;
	float best_s = 0;

	if (!pm->labels) {
		*f = frame_of(obj, pm, 1, 0, 0);
		memset(sides, 0, EDGES * sizeof(*sides));
		return;
	}
	/* the compact font first: how large it lets the device be */
	for (int k = 1; k >= 0; k--)
		for (int p = 0; p < PARTS; p++) {
			int32_t lh = lv_font_get_line_height(fonts[k]);
			int t, b, cuts;

			/* the bands as the device at this part's width needs them, then
			 * the device between them (no wider: as many lines hold) */
			*f = frame_of(obj, pm, device_parts[p], 0, 0);
			t = band_lines(pm, f, fonts[k], E_TOP);
			b = band_lines(pm, f, fonts[k], E_BOTTOM);
			*f = frame_of(obj, pm, device_parts[p], t * lh + (t ? ui_px(6) : 0), b * lh + (b ? ui_px(6) : 0));
			cuts = INT32_MAX;
			for (int w = 0; w < 3 && cuts; w++) {
				int n = lay_out(pm, f, fonts[k], sides, t, b, w);

				if (n < cuts) {
					cuts = n;
					ways = w;
				}
			}
			if (cuts && ways != 2)
				lay_out(pm, f, fonts[k], sides, t, b, ways);	/* the best of them laid again */
			if (!cuts && k == 0 && f->s >= best_s * SMALL_FONT_GAIN)
				return;	/* the hint line's font, the device large enough */
			if (!cuts && (fewest || f->s > best_s)) {
				/* the largest device that cuts none: the compact font's
				 * if it is much larger than the hint line's */
				fewest = 0;
				best_s = f->s;
				best_k = k;
				best_p = p;
				best_t = t;
				best_b = b;
				best_w = ways;
				break;	/* the largest of this font */
			}
			if (cuts && fewest && cuts < fewest) {
				fewest = cuts;
				best_k = k;
				best_p = p;
				best_t = t;
				best_b = b;
				best_w = ways;
			}
		}
	*f = frame_of(obj, pm, device_parts[best_p],
		      best_t * lv_font_get_line_height(fonts[best_k]) + (best_t ? ui_px(6) : 0),
		      best_b * lv_font_get_line_height(fonts[best_k]) + (best_b ? ui_px(6) : 0));
	lay_out(pm, f, fonts[best_k], sides, best_t, best_b, best_w);
}

static const char *ctl_name(int ctl);
static lv_area_t label_area(const struct side *s, const struct callout *c);
static bool text_place(const struct frame *f, const struct spot *sp, const lv_font_t *font, lv_area_t *room,
		       int32_t *mx2, int32_t *my2);
static int leader_points(const struct side *s, const struct callout *c, lv_point_t pt[4]);

/* The layout of pm for obj's area now: arranged again only when that or a
 * label changed */
static void layout(lv_obj_t *obj, struct padmap *pm, struct frame *f, struct side **sides)
{
	lv_area_t a;

	lv_obj_get_coords(obj, &a);
	if (!pm->laid || memcmp(&a, &pm->laid_f.area, sizeof(a))) {
		arrange(obj, pm, &pm->laid_f, pm->laid_sides);
		pm->laid = true;
		/* the texts on the controls: a shape's all, or none of them; in
		 * the compact font, else in Montserrat's 12 px (Latin: A B X Y, I V) */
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
		/* tests: where each label is, its lines and their pitch (once an
		 * arrangement: not a line each draw) */
		LOGD("padmap", "the device %d..%d x %d..%d", (int)(pm->laid_f.x0 + pm->lay.x1 * pm->laid_f.s),
		     (int)(pm->laid_f.x0 + pm->lay.x2 * pm->laid_f.s), (int)(pm->laid_f.y0 + pm->lay.y1 * pm->laid_f.s),
		     (int)(pm->laid_f.y0 + pm->lay.y2 * pm->laid_f.s));
		for (int s = 0; s < EDGES; s++)
			for (int i = 0; i < pm->laid_sides[s].n; i++) {
				const struct callout *c = &pm->laid_sides[s].c[i];
				lv_area_t r = label_area(&pm->laid_sides[s], c);

				LOGD("padmap", "label %s: %s %d..%d, %d lines %d px apart%s", ctl_name(c->ctl),
				     edge_names[s], (int)r.y1, (int)r.y2, c->lines,
				     (int)(lv_font_get_line_height(c->font) - label_tight(c->font)),
				     is_cut(c->text, pm->label[c->ctl]) ? ", cut" : "");
				{
					lv_point_t pt[4];
					int n = leader_points(&pm->laid_sides[s], c, pt);

					char line[96];
					size_t len = 0;

					for (int k = 0; k < n && len < sizeof(line); k++)
						len += (size_t)snprintf(line + len, sizeof(line) - len, "%s%d,%d", k ? " " : "",
									(int)pt[k].x, (int)pt[k].y);
					LOGD("padmap", "leader %s: %s", ctl_name(c->ctl), line);
				}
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

static void draw_spot(lv_layer_t *layer, const struct frame *f, const struct padmap *pm, const struct spot *sp)
{
	const struct look *lk = &pm->lay;
	lv_area_t a = spot_area(f, sp);
	bool lit = sp->ctl >= 0 && pm->focus == sp->ctl;
	lv_color_t bg = lit ? UI_COLOR_ACCENT : lk->key;
	int32_t r = sp->shape == SH_CIRCLE || sp->shape == SH_PILL ? LV_RADIUS_CIRCLE :
		    LV_MAX((int32_t)(f->s * LV_MIN(sp->w, sp->h) / 4), 1);

	switch (sp->shape) {
	case SH_GRILLE:
		draw_grille(layer, f, lk, sp);
		return;
	case SH_STICK: {
		lv_area_t knob = box(f, sp->x - sp->w * 0.32f, sp->y - sp->h * 0.32f, sp->w * 0.64f, sp->h * 0.64f);

		/* its well darker than the body, the cap a control's colour; in
		 * focus: the whole stick filled, its cap dark in it */
		rect(layer, &a, lit ? UI_COLOR_ACCENT : lv_color_darken(lk->body, LV_OPA_40), LV_RADIUS_CIRCLE,
		     lit ? UI_COLOR_ACCENT : lv_color_lighten(lk->body, LV_OPA_10), LV_MAX((int32_t)f->s, 1));
		rect(layer, &knob, lit ? COLOR_INK : lk->key, LV_RADIUS_CIRCLE, bg, 0);
		return;
	}
	case SH_HUB:
		rect(layer, &a, lk->key, 0, lk->key, 0);	/* the arms' middle */
		return;
	case SH_ARM:
		r = LV_MAX((int32_t)(f->s * 0.8f), 1);
		break;
	default:
		break;
	}
	rect(layer, &a, bg, r, bg, 0);
	if (sp->text[0] && (pm->letters_of & (1u << sp->shape))) {
		lv_area_t t;

		if (text_place(f, sp, pm->letters_font[sp->shape], &t, NULL, NULL))
			text_in(layer, &t, sp->text, pm->letters_font[sp->shape], COLOR_INK, LV_TEXT_ALIGN_LEFT, 0);
	}
}

static lv_area_t label_area(const struct side *s, const struct callout *c)
{
	lv_area_t a = { s->x1, c->y, s->x2, c->y + label_h(c) - 1 };

	if (s->where == E_TOP || s->where == E_BOTTOM) {
		a.x1 = c->x;
		a.x2 = c->x + c->w - 1;
	}

	return a;
}

static void draw_labels(lv_layer_t *layer, const struct padmap *pm, const struct side sides[EDGES])
{
	for (int s = 0; s < EDGES; s++)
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
				s == E_LEFT ? LV_TEXT_ALIGN_RIGHT : s == E_RIGHT ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER,
				-label_tight(c->font));
		}
}

static void on_draw(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target_obj(e);
	struct padmap *pm = lv_obj_get_user_data(obj);
	lv_layer_t *layer = lv_event_get_layer(e);
	const struct look *lk = &pm->lay;
	lv_color_t edge = lv_color_lighten(lk->body, LV_OPA_20);
	struct side *sides;
	struct frame f;
	lv_area_t a;

	layout(obj, pm, &f, &sides);
	if (pm->labels)
		draw_labels(layer, pm, sides);	/* the leaders under the device */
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
}

/* c's leader as drawn: its points (the start, the bends, the end); how many */
static int leader_points(const struct side *s, const struct callout *c, lv_point_t pt[4])
{
	int n;

	leader_start(s, c, c->y, &pt[0].x, &pt[0].y);
	for (n = 1; n <= c->bends; n++)
		pt[n] = c->k[n - 1];
	pt[n] = (lv_point_t){ c->tx, c->ty };
	return n + 1;
}

/* The leader ends at its control: on its outline (a round one's circle)
 * within LEADER_REACH pixels, and where it is seen (a shoulder behind the
 * body: above the body's top edge) */
#define LEADER_REACH 1.5f
static bool leader_reaches(const struct padmap *pm, const struct frame *f, const struct callout *c)
{
	const lv_area_t *a = &c->area;
	float x = (float)c->tx, y = (float)c->ty;

	for (int i = 0; i < pm->lay.n; i++) {
		const struct spot *sp = &pm->lay.spots[i];

		if (sp->ctl == c->ctl && sp->shape == SH_SHOULDER && y > f->y0 + LEADER_REACH)
			return false;	/* under the body's edge: not seen */
	}
	if (c->round) {
		float cx = (a->x1 + a->x2) / 2.0f, cy = (a->y1 + a->y2) / 2.0f, r = (a->x2 - a->x1 + 1) / 2.0f;
		float d = sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy));

		return fabsf(d - r) <= LEADER_REACH + 0.5f;
	}
	/* a rectangle: on its edge, not outside it */
	return x >= a->x1 - LEADER_REACH && x <= a->x2 + LEADER_REACH && y >= a->y1 - LEADER_REACH &&
	       y <= a->y2 + LEADER_REACH &&
	       (x <= a->x1 + LEADER_REACH || x >= a->x2 - LEADER_REACH || y <= a->y1 + LEADER_REACH ||
		y >= a->y2 - LEADER_REACH);
}

/* The segments p1p2 and p3p4 cross (touching at an end is not crossing) */
static bool segments_cross(lv_point_t p1, lv_point_t p2, lv_point_t p3, lv_point_t p4)
{
	long d1 = (long)(p4.x - p3.x) * (p1.y - p3.y) - (long)(p4.y - p3.y) * (p1.x - p3.x);
	long d2 = (long)(p4.x - p3.x) * (p2.y - p3.y) - (long)(p4.y - p3.y) * (p2.x - p3.x);
	long d3 = (long)(p2.x - p1.x) * (p3.y - p1.y) - (long)(p2.y - p1.y) * (p3.x - p1.x);
	long d4 = (long)(p2.x - p1.x) * (p4.y - p1.y) - (long)(p2.y - p1.y) * (p4.x - p1.x);

	return ((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0));
}

static bool leaders_cross(const struct side *s, const struct callout *a, const struct side *t,
			  const struct callout *b)
{
	lv_point_t p[4], q[4];
	int n = leader_points(s, a, p), m = leader_points(t, b, q);

	for (int i = 0; i + 1 < n; i++)
		for (int j = 0; j + 1 < m; j++)
			if (segments_cross(p[i], p[i + 1], q[j], q[j + 1]))
				return true;
	return false;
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
	for (int s = 0; s < EDGES; s++)
		for (int i = 0; i < sides[s].n; i++) {
			const struct callout *c = &sides[s].c[i];
			lv_area_t a = label_area(&sides[s], c);
			int across;

			each(obj, &a, c->text, c->font, c->lines > 1);
			if (!leader_clear(pm, &f, &sides[s], c, &across))
				LOGW("ui-check", "screen %d: a leader across a control drawn (%s's across %s): \"%s\"",
				     screens_shown(), ctl_name(c->ctl), ctl_name(pm->lay.spots[across].id), c->text);
			if (!leader_reaches(pm, &f, c))
				LOGW("ui-check", "screen %d: a leader short of its control (%s's ends at %d,%d): \"%s\"",
				     screens_shown(), ctl_name(c->ctl), (int)c->tx, (int)c->ty, c->text);
			for (int t = s; t < EDGES; t++)
				for (int j = t == s ? i + 1 : 0; j < sides[t].n; j++)
					if (leaders_cross(&sides[s], c, &sides[t], &sides[t].c[j]))
						LOGW("ui-check", "screen %d: two leaders across each other (%s's and %s's)",
						     screens_shown(), ctl_name(c->ctl), ctl_name(sides[t].c[j].ctl));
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
	pm->labels = labels;
	pm->present = buttons;
	pm->sticks[0] = left_stick;
	pm->sticks[1] = right_stick;
	pm->focus = -1;
	/* a pad's buttons: those of the device they press (Start: F1 on the GO Ultra) */
	if (pm->lay.pad)
		for (int i = 0; i < pm->lay.n; i++) {
			struct spot *sp = &pm->lay.spots[i];

			if (sp->id >= 0 && sp->id < GP_COUNT)
				sp->ctl = (int8_t)input_pad_as(sp->id);
		}
	lv_obj_set_user_data(obj, pm);
	lv_obj_add_event_cb(obj, on_draw, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_add_event_cb(obj, on_delete, LV_EVENT_DELETE, NULL);
	ui_list_texts(obj, texts);
	LOGD("padmap", "%s (%s), %s", pm->lay.name, pm->lay.title, labels ? "labels" : "no labels");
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

	if (!pm || ctl < 0 || ctl >= CTLS)
		return false;
	layout(obj, pm, &f, &sides);
	for (int i = 0; i < pm->lay.n; i++)
		if (pm->lay.spots[i].ctl == ctl && drawn(pm, &pm->lay.spots[i])) {
			*out = spot_area(&f, &pm->lay.spots[i]);
			return true;
		}
	return false;
}
