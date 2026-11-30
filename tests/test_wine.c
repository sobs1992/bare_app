/*
 * bare_app_wine's pure parts on the host: "ini_set" (ports/wine/ini_set.h),
 * the magnifier's geometry at a "zoom" (ports/wine/wine_view.h), "edge_back"
 * against a model of Swashbucklers' sea camera (ports/wine/edge_back.h).
 * The tree they go into, through the program itself: tests/wine_tree.py.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "edge_back.h"
#include "ini_set.h"
#include "nudge.h"
#include "wine_view.h"

static int failed;

#define CHECK(cond, ...) do { \
	if (!(cond)) { \
		printf("FAIL %s:%d: ", __FILE__, __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
		failed++; \
	} \
} while (0)

/* SPEC over IN: the text it makes (static, NUL-ended), NULL for a bad spec */
static const char *apply(const char *spec, const char *in, int *count, struct ini_set_edit *e)
{
	static char text[4096];
	char file[256], *out;
	size_t n;

	*count = ini_set_parse(spec, file, sizeof(file), e, INI_SET_MAX);
	if (*count < 0)
		return NULL;
	if (ini_set_apply(in, strlen(in), e, *count, &out, &n) < 0)
		return NULL;
	snprintf(text, sizeof(text), "%.*s", (int)n, out);
	free(out);
	return text;
}

static void test_ini_set(void)
{
	/* the head of the edition's engine.ini of Pirates of the Caribbean */
	static const char engine[] =
		"modules path = modules\r\nfull_screen = 0\r\nscreen_x = 800\r\nscreen_y = 600\r\n"
		";screen_x = 1024\r\n;screen_y = 768\r\nscreen_bpp = D3DFMT_X8R8G8B8\r\n[script]\r\n"
		"debuginfo = 1\r\n";
	static const char want[] =
		"modules path = modules\r\nfull_screen = 0\r\nscreen_x = 854\r\nscreen_y = 480\r\n"
		";screen_x = 1024\r\n;screen_y = 768\r\nscreen_bpp = D3DFMT_X8R8G8B8\r\n[script]\r\n"
		"debuginfo = 1\r\n";
	struct ini_set_edit e[INI_SET_MAX];
	char file[256];
	const char *t;
	int n;

	t = apply("engine.ini screen_x=854 screen_y=480", engine, &n, e);
	CHECK(n == 2 && t && !strcmp(t, want), "engine.ini: %s", t ? t : "(null)");
	CHECK(e[0].done && e[1].done, "both keys found");
	/* the file and its path */
	CHECK(ini_set_parse("Data\\cfg\\game.cfg a=1", file, sizeof(file), e, INI_SET_MAX) == 1 &&
	      !strcmp(file, "Data/cfg/game.cfg"), "backslashes: %s", file);
	CHECK(ini_set_parse("  engine.ini , screen_x=854,screen_y=480", file, sizeof(file), e, INI_SET_MAX) == 2 &&
	      !strcmp(file, "engine.ini") && !strcmp(e[1].key, "screen_y") && !strcmp(e[1].value, "480"),
	      "commas and blanks");
	/* bad specs: no file, a pair for the file, a pair without "=" or key,
	 * a path out of the game's directory, too many */
	CHECK(ini_set_parse("", file, sizeof(file), e, INI_SET_MAX) < 0, "empty");
	CHECK(ini_set_parse("screen_x=854", file, sizeof(file), e, INI_SET_MAX) < 0, "no file");
	CHECK(ini_set_parse("engine.ini screen_x", file, sizeof(file), e, INI_SET_MAX) < 0, "no =");
	CHECK(ini_set_parse("engine.ini =854", file, sizeof(file), e, INI_SET_MAX) < 0, "no key");
	CHECK(ini_set_parse("../x.ini a=1", file, sizeof(file), e, INI_SET_MAX) < 0, "..");
	CHECK(ini_set_parse("/etc/x.ini a=1", file, sizeof(file), e, INI_SET_MAX) < 0, "absolute");
	CHECK(ini_set_parse("x.ini a=1 b=2 c=3", file, sizeof(file), e, 2) < 0, "too many");
	/* an empty value is a value */
	t = apply("x.ini a=", "a = 1\n", &n, e);
	CHECK(t && !strcmp(t, "a = \n"), "empty value: %s", t ? t : "(null)");
	/* the key in any case, blanks and tabs around, "\n" endings, the last
	 * line without one; a longer key, a comment, a value naming the key
	 * stay */
	t = apply("x.ini Screen_X=854",
		  "screen_x_max = 9\n;screen_x = 1\nname = screen_x = 2\n\tSCREEN_X\t=\t800", &n, e);
	CHECK(t && !strcmp(t, "screen_x_max = 9\n;screen_x = 1\nname = screen_x = 2\n\tSCREEN_X\t=\t854"),
	      "case, blanks, longer key, comment: %s", t ? t : "(null)");
	/* every line of a key (in any section); a key no line has */
	t = apply("x.ini k=2 gone=1", "[a]\nk=1\n[b]\nk = 1 ; old\n", &n, e);
	CHECK(t && !strcmp(t, "[a]\nk=2\n[b]\nk = 2\n"), "every line: %s", t ? t : "(null)");
	CHECK(e[0].done && !e[1].done, "a key no line has: not done");
	/* nothing to edit: the text as it is, the empty file too */
	t = apply("x.ini a=1", "b = 2\r\n\r\n", &n, e);
	CHECK(t && !strcmp(t, "b = 2\r\n\r\n"), "nothing: %s", t ? t : "(null)");
	t = apply("x.ini a=1", "", &n, e);
	CHECK(t && !*t, "empty file");
	/* a line "key =" without a value gets it */
	t = apply("x.ini a=7", "a =\r\n", &n, e);
	CHECK(t && !strcmp(t, "a =7\r\n"), "no value: %s", t ? t : "(null)");
}

static int near(float a, float b)
{
	return fabsf(a - b) < 1e-3f;
}

static void test_zoom(void)
{
	struct zoom_view z;
	float vx, vy, pvx;
	int i, x, y, fx, fy, a, b, f;

	/* Syberia: 800x600 shown at 640x480 in the middle of 854x480 */
	/* zoom 1 is the usual show: the whole screen where it usually is */
	zoom_size(1, 800, 600, 854, 480, 640, 480, &z);
	CHECK(near(z.w, 800) && near(z.h, 600) && z.out_x == 107 && z.out_y == 0 && z.out_w == 640 && z.out_h == 480,
	      "zoom 1: %g x %g at %d,%d %dx%d", z.w, z.h, z.out_x, z.out_y, z.out_w, z.out_h);
	vx = vy = 5;
	zoom_follow(&z, 400, 300, 800, 600, 0.25f, 1, &vx, &vy);
	CHECK(vx == 0 && vy == 0, "zoom 1: nothing to move: %g %g", vx, vy);
	/* scale = fill (Heroes III's 854x600 on 854x480): each axis its own */
	zoom_size(1, 854, 600, 854, 480, 854, 480, &z);
	CHECK(near(z.sx, 1) && near(z.sy, 0.8f) && z.out_w == 854 && z.out_h == 480, "fill: %g %g", z.sx, z.sy);
	/* 1.25: the screen's own pixels (as the 1:1 magnifier): 800x480 of it */
	zoom_size(1.25f, 800, 600, 854, 480, 640, 480, &z);
	CHECK(near(z.sx, 1) && near(z.w, 800) && near(z.h, 480) && z.out_x == 27 && z.out_w == 800 && z.out_h == 480,
	      "1.25: %g %g x %g at %d %dx%d", z.sx, z.w, z.h, z.out_x, z.out_w, z.out_h);
	/* 2: 1.6 frame pixels a screen pixel, 533.75 x 300 of it fills the frame */
	zoom_size(2, 800, 600, 854, 480, 640, 480, &z);
	CHECK(near(z.sx, 1.6f) && near(z.sy, 1.6f) && near(z.w, 533.75f) && near(z.h, 300) && z.out_x == 0 &&
	      z.out_w == 854 && z.out_h == 480, "2: %g %g x %g", z.sx, z.w, z.h);
	/* turned on: centred on the cursor, but never past the screen's edges */
	zoom_follow(&z, 399, 299, 800, 600, 0.25f, 1, &vx, &vy);
	CHECK(near(vx + z.w / 2, 399.5f) && near(vy + z.h / 2, 299.5f), "centred: %g %g", vx, vy);
	zoom_follow(&z, 3, 597, 800, 600, 0.25f, 1, &vx, &vy);
	CHECK(vx == 0 && near(vy, 300), "at the corner: %g %g", vx, vy);
	/* the cursor anywhere, moved anyhow: the view inside the screen, the
	 * cursor inside the view, out of its outer quarters unless at the
	 * screen's edge, the view moving no more than the cursor did */
	srand(1);
	x = 400;
	y = 300;
	zoom_follow(&z, (float)x, (float)y, 800, 600, 0.25f, 1, &vx, &vy);
	for (i = 0; i < 20000; i++) {
		int nx = x + rand() % 61 - 30, ny = y + rand() % 61 - 30;
		float ovx = vx, ovy = vy;

		if (i % 1000 == 999) {	/* a jump (a USB mouse, a tool) */
			nx = rand() % 800;
			ny = rand() % 600;
		}
		x = nx < 0 ? 0 : nx > 799 ? 799 : nx;
		y = ny < 0 ? 0 : ny > 599 ? 599 : ny;
		zoom_follow(&z, (float)x, (float)y, 800, 600, 0.25f, 0, &vx, &vy);
		if (vx < 0 || vy < 0 || vx > 800 - z.w + 1e-3f || vy > 600 - z.h + 1e-3f) {
			CHECK(0, "view out of the screen: %g %g", vx, vy);
			break;
		}
		if (x + 0.5f < vx || x + 0.5f > vx + z.w || y + 0.5f < vy || y + 0.5f > vy + z.h) {
			CHECK(0, "cursor %d,%d out of the view %g,%g", x, y, vx, vy);
			break;
		}
		if ((vx > 1e-3f && vx < 800 - z.w - 1e-3f &&
		     (x + 0.5f < vx + 0.25f * z.w - 1e-3f || x + 0.5f > vx + 0.75f * z.w + 1e-3f))) {
			CHECK(0, "cursor %d in the margin of %g", x, vx);
			break;
		}
		if (i % 1000 != 999 && (fabsf(vx - ovx) > 30.001f || fabsf(vy - ovy) > 30.001f)) {
			CHECK(0, "the view jumped: %g -> %g", ovx, vx);
			break;
		}
	}
	/* in the middle the view stays: the text under the cursor stays put */
	zoom_follow(&z, 400, 300, 800, 600, 0.25f, 1, &vx, &vy);
	pvx = vx;
	zoom_follow(&z, 450, 300, 800, 600, 0.25f, 0, &vx, &vy);
	CHECK(vx == pvx, "moved in the middle: %g -> %g", pvx, vx);
	/* past the inner edge it goes with the cursor, not a jump */
	zoom_follow(&z, 400 + 0.25f * z.w + 10, 300, 800, 600, 0.25f, 0, &vx, &vy);
	CHECK(near(vx, pvx + 10), "followed: %g -> %g", pvx, vx);
	/* a frame pixel and the screen pixel shown there, both ways */
	vx = 123.4f;
	vy = 77.7f;
	for (x = 124; x < 124 + 533; x += 7)
		for (y = 78; y < 78 + 299; y += 5) {
			int sx, sy;

			zoom_to_frame(&z, vx, vy, x, y, &fx, &fy);
			zoom_to_screen(&z, vx, vy, fx, fy, 800, 600, &sx, &sy);
			if (sx != x || sy != y || fx < 0 || fx >= 854 || fy < 0 || fy >= 480) {
				CHECK(0, "round trip %d,%d -> %d,%d -> %d,%d", x, y, fx, fy, sx, sy);
				x = 1000;
				break;
			}
		}
	/* the taps: inside the screen; at the screen's own pixels a copy */
	for (i = 0; i < 854; i++) {
		zoom_tap(266.25f, 1.6f, i, 800, &a, &b, &f);
		if (a < 0 || b >= 800 || b < a || b > a + 1 || f < 0 || f > 255) {
			CHECK(0, "tap %d: %d %d %d", i, a, b, f);
			break;
		}
	}
	zoom_tap(0, 1.6f, 853, 533, &a, &b, &f);
	CHECK(a == 532 && b == 532, "last tap at the edge: %d %d", a, b);
	for (i = 0; i < 800; i++) {
		zoom_tap(10, 1, i, 1000, &a, &b, &f);
		if (a != 10 + i || f) {
			CHECK(0, "1:1 tap %d: %d %d", i, a, f);
			break;
		}
	}
}

/*
 * Swashbucklers at sea, as its code does it (PiratesLib.dll, ICannonAim2D):
 * each frame (here every 22 ms, ~45 fps as at sea on OGU1) the game reads
 * the cursor; past an edge of the aim's frame (212..640 x 120..360 of
 * 854x480) the camera turns that way and the game sets the cursor 7 pixels
 * past that edge on that axis and where it read it on the other one. Every
 * LATE-th frame it read the cursor before the last move came, and its
 * SetCursorPos undoes that move (a move and the game's frame racing).
 * bare_app_wine moves the cursor every 4 ms by the stick (the right stick at
 * full: cursor_speed 1.0 * 854 * 0.3 px/s, in whole pixels, the fraction
 * kept, as move_cursor() does).
 */
#define SEA_FRAME_MS 22
#define SEA_LATE 3

struct sea {
	struct edge_back e;
	int x, y;		/* Wine's cursor */
	int px, py;		/* where it was before this tick's moves */
	float rx, ry;		/* move_cursor()'s fractions */
	int turn_x, turn_y;	/* the camera turning the last frame */
	int jumps[2];		/* edge_back's moves, per axis */
	uint64_t ms;
	int frames;
};

static void sea_start(struct sea *s, int x, int y)
{
	*s = (struct sea){ .x = x, .y = y, .px = x, .py = y };
	edge_back_init(&s->e, 16, 854, 480);
}

static void sea_frame(struct sea *s)
{
	int rx = s->x, ry = s->y, w[2];

	if (++s->frames % SEA_LATE == 0) {
		rx = s->px;	/* read before the last move */
		ry = s->py;
	}
	s->turn_x = rx < 212 ? -1 : rx > 640 ? 1 : 0;
	s->turn_y = ry < 120 ? -1 : ry > 360 ? 1 : 0;
	if (!s->turn_x && !s->turn_y)
		return;
	w[0] = s->turn_x < 0 ? 212 - 7 : s->turn_x > 0 ? 640 + 7 : rx;
	w[1] = s->turn_y < 0 ? 120 - 7 : s->turn_y > 0 ? 360 + 7 : ry;
	s->x = s->px = w[0];
	s->y = s->py = w[1];
	edge_back_put(&s->e, w, s->ms);
}

static int sea_clamp(int v, int size)
{
	return v < 0 ? 0 : v > size - 1 ? size - 1 : v;
}

/* MS milliseconds of the stick at SX, SY (-1..1, already curved; WOBBLE: a
 * live stick's X noise around 0, that much at most) */
static void sea_run_wobble(struct sea *s, float sx, float sy, int ms, float wobble)
{
	const float speed = 1.0f * 854 * 0.3f, dt = 0.004f;
	int t;

	for (t = 0; t < ms; t += 4) {
		float vx = sx, vy = sy, push[2];
		int dx, dy, move[2];

		s->px = s->x;	/* a late frame reads this: before this tick's moves */
		s->py = s->y;

		if (wobble != 0)	/* around 0, both signs, a few pixels either way */
			vx += wobble * sinf((float)s->ms * 6.2832f / 180) *
			      ((s->ms / 4) % 3 ? 1.0f : -0.5f);
		s->rx += vx * speed * dt;
		s->ry += vy * speed * dt;
		dx = (int)s->rx;
		dy = (int)s->ry;
		if (dx || dy) {
			s->rx -= (float)dx;
			s->ry -= (float)dy;
			s->x = sea_clamp(s->x + dx, 854);
			s->y = sea_clamp(s->y + dy, 480);
			edge_back_sent(&s->e, dx, dy);
		}
		push[0] = vx;
		push[1] = vy;
		if (edge_back_tick(&s->e, push, move)) {
			s->jumps[0] += move[0] != 0;
			s->jumps[1] += move[1] != 0;
			s->x = sea_clamp(s->x + move[0], 854);
			s->y = sea_clamp(s->y + move[1], 480);
		}
		s->ms += 4;
		if (s->ms % SEA_FRAME_MS < 4)
			sea_frame(s);
	}
}

static void sea_run(struct sea *s, float sx, float sy, int ms)
{
	sea_run_wobble(s, sx, sy, ms, 0);
}

/* Let go: ms until the camera stood (-1: not within 300 ms), then 3 s with
 * it turning counted in *AFTER */
static int sea_letgo(struct sea *s, int *after)
{
	int t, stood = -1;

	for (t = 0; t <= 300; t += 4) {
		sea_run(s, 0, 0, 4);
		if (!s->turn_x && !s->turn_y && s->x >= 212 && s->x <= 640 && s->y >= 120 && s->y <= 360) {
			stood = t;
			break;
		}
	}
	*after = 0;
	for (t = 0; t < 3000; t += SEA_FRAME_MS) {
		sea_run(s, 0, 0, SEA_FRAME_MS);
		*after += s->turn_x || s->turn_y;
	}
	return stood;
}

static void test_edge_back(void)
{
	/* each edge with the stick at its stop and the other axis wobbling, 5 s */
	static const struct { float sx, sy; int x, y; const char *what; } edge[] = {
		{ 0, -1, 430, 240, "up" }, { 0, 1, 430, 240, "down" },
		{ -1, 0, 430, 240, "left" }, { 1, 0, 430, 240, "right" },
	};
	struct sea s;
	size_t i;
	int after, stood, cross;

	/* without it: the stick let go, the camera turns for ever (the bug) */
	sea_start(&s, 430, 240);
	s.e.n = 0;
	sea_run(&s, 1, 0, 3000);
	CHECK(s.turn_x == 1, "no edge_back: turning right at the edge");
	stood = sea_letgo(&s, &after);
	CHECK(stood < 0 && after > 100, "no edge_back: the model turns for ever let go (%d, %d)", stood, after);

	for (i = 0; i < sizeof(edge) / sizeof(edge[0]); i++) {
		int along = edge[i].sx != 0 ? 0 : 1;

		sea_start(&s, edge[i].x, edge[i].y);
		sea_run_wobble(&s, edge[i].sx, edge[i].sy, 5000, 0.3f);
		CHECK((along == 0 ? s.turn_x : s.turn_y) == (edge[i].sx + edge[i].sy > 0 ? 1 : -1),
		      "%s: turning that way at its stop", edge[i].what);
		CHECK(!s.jumps[0] && !s.jumps[1], "%s: jumps while pushed: %d,%d", edge[i].what,
		      s.jumps[0], s.jumps[1]);
		stood = sea_letgo(&s, &after);
		CHECK(stood >= 0 && after == 0, "%s: let go, stood after %d ms, turned %d frames after",
		      edge[i].what, stood, after);
		CHECK(!s.jumps[1 - along], "%s: the wobbling axis jumped %d times", edge[i].what,
		      s.jumps[1 - along]);
	}

	/* into the top right corner: both axes held, both come back */
	sea_start(&s, 430, 240);
	sea_run(&s, 1, -1, 3000);
	CHECK(s.turn_x == 1 && s.turn_y == -1, "corner: turning both ways");
	stood = sea_letgo(&s, &after);
	CHECK(stood >= 0 && after == 0 && s.jumps[0] == 1 && s.jumps[1] == 1,
	      "corner: stood after %d ms, %d after, jumps %d,%d", stood, after, s.jumps[0], s.jumps[1]);

	/* slow: a pixel a frame up over the top edge, 2 s */
	sea_start(&s, 430, 130);
	sea_run(&s, 0, -1.0f / (0.022f * 1.0f * 854 * 0.3f), 2000);
	CHECK(s.turn_y == -1 && !s.jumps[0] && !s.jumps[1], "slow: turning up, jumps %d,%d", s.jumps[0],
	      s.jumps[1]);
	stood = sea_letgo(&s, &after);
	CHECK(stood >= 0 && after == 0 && !s.jumps[0], "slow: stood after %d ms, %d after, x jumps %d", stood,
	      after, s.jumps[0]);

	/* touched the edge and let go in the same frame: 1..10 pixels past it,
	 * straight up and with more across than up last */
	for (cross = 1; cross <= 10; cross++) {
		int k;

		for (k = 0; k < 2; k++) {
			sea_start(&s, 430, 121);
			edge_back_sent(&s.e, k ? 12 : 0, -(cross + 1));	/* one move, as a ctl step */
			s.x += k ? 12 : 0;
			s.y -= cross + 1;
			s.px = s.x;
			s.py = s.y;
			sea_frame(&s);
			CHECK(s.turn_y == -1, "touch %d/%d: turning", cross, k);
			stood = sea_letgo(&s, &after);
			CHECK(stood >= 0 && after == 0, "touch %d px%s: stood after %d ms, %d after", cross,
			      k ? " (more across)" : "", stood, after);
		}
	}

	/* pushed back without letting go: the turn stops at once */
	sea_start(&s, 430, 240);
	sea_run_wobble(&s, 0, -1, 2000, 0.3f);
	sea_run(&s, 0, 1, 60);
	CHECK(s.turn_y == 0 && !s.jumps[0] && s.jumps[1] == 1, "pushed back: turn %d, jumps %d,%d", s.turn_y,
	      s.jumps[0], s.jumps[1]);

	/* the rules one by one */
	{
		struct edge_back e;
		const int top[2] = { 437, 113 }, moved[2] = { 440, 113 };
		const float rest[2] = { 0, 0 }, up[2] = { 0, -0.5f }, back[2] = { 0, 0.2f };
		int move[2];

		/* eaten: 4 pixels in a row hold the axis, 3 do not */
		edge_back_init(&e, 16, 854, 480);
		edge_back_put(&e, top, 1000);
		edge_back_sent(&e, 0, -3);
		edge_back_put(&e, top, 1022);
		CHECK(!e.held[1], "3 px eaten: not held");
		edge_back_sent(&e, 0, -1);
		edge_back_put(&e, top, 1044);
		CHECK(e.held[1] == -1 && !e.held[0], "4 px eaten: held up only (%d,%d)", e.held[0], e.held[1]);
		CHECK(!edge_back_tick(&e, up, move) && e.held[1] == -1, "pushed on: nothing sent");
		CHECK(edge_back_tick(&e, back, move) && move[0] == 0 && move[1] == 16,
		      "pushed back: 0,16 (%d,%d)", move[0], move[1]);
		CHECK(!edge_back_tick(&e, rest, move), "once only");

		/* going on along an axis: not held there, its eaten forgotten */
		edge_back_init(&e, 16, 854, 480);
		edge_back_put(&e, top, 1000);
		edge_back_sent(&e, 3, 0);
		edge_back_put(&e, top, 1022);		/* 3 across eaten (a late move) */
		edge_back_sent(&e, 3, 0);
		edge_back_put(&e, moved, 1044);		/* went on */
		edge_back_sent(&e, 1, 0);
		edge_back_put(&e, moved, 1066);		/* 1 eaten: 1, not 4 */
		CHECK(!e.held[0], "across went on between: not held (eaten %d)", e.eaten[0]);

		/* the first put after a pause only syncs */
		edge_back_init(&e, 16, 854, 480);
		edge_back_put(&e, top, 1000);
		edge_back_sent(&e, 0, -40);
		edge_back_sent(&e, 0, 40);
		edge_back_sent(&e, 0, -6);
		edge_back_put(&e, top, 1000 + EDGE_BACK_PAUSE_MS + 1);
		CHECK(!e.held[0] && !e.held[1], "after a pause: only synced (%d,%d)", e.held[0], e.held[1]);

		/* nothing sent, the same put 3 times: the last moves' axis, then the other */
		edge_back_init(&e, 16, 854, 480);
		edge_back_sent(&e, 9, -2);
		edge_back_put(&e, top, 1000);
		edge_back_put(&e, top, 1022);
		edge_back_put(&e, top, 1044);
		CHECK(!e.held[0], "2 idle puts: nothing");
		edge_back_put(&e, top, 1066);
		CHECK(e.held[0] == 1 && !e.held[1], "3 idle puts: across held (%d,%d)", e.held[0], e.held[1]);
		CHECK(edge_back_tick(&e, rest, move) && move[0] == -16, "across back");
		{
			const int after_jump[2] = { 421, 113 };

			edge_back_put(&e, after_jump, 1088);
			edge_back_put(&e, after_jump, 1110);
			edge_back_put(&e, after_jump, 1132);
			edge_back_put(&e, after_jump, 1154);
			CHECK(e.held[1] == -1 && !e.held[0], "still put: now down held (%d,%d)", e.held[0], e.held[1]);
		}

		/* what is not a hold */
		{
			const int mid[2] = { 427, 240 };

			edge_back_init(&e, 16, 854, 480);
			edge_back_put(&e, mid, 1000);
			edge_back_sent(&e, 0, 30);
			edge_back_put(&e, mid, 1022);
			CHECK(!e.held[0] && !e.held[1], "a cursor put in the middle (Wine's DirectInput) is not held");
			edge_back_init(&e, 0, 854, 480);
			edge_back_put(&e, top, 1000);
			edge_back_sent(&e, 0, -30);
			edge_back_put(&e, top, 1022);
			CHECK(!e.held[1], "edge_back 0: nothing held");
			edge_back_init(&e, 16, 854, 480);
			edge_back_put(&e, top, 1000);
			edge_back_sent(&e, 0, -30);
			edge_back_put(&e, top, 1022);
			edge_back_forget(&e);
			CHECK(!e.held[1], "a real mouse: forgotten");
		}
	}
}

/* The first-input nudge: a move and back with mouse = relative (places were
 * dropped there: Swashbucklers kept Windows' arrow in its menu), a place and
 * back otherwise */
static void test_nudge(void)
{
	struct nudge_step s[2];
	int n;

	n = nudge_steps(true, 427, 240, s);
	CHECK(n == 2 && s[0].relative && s[1].relative && (s[0].x || s[0].y) &&
	      s[0].x + s[1].x == 0 && s[0].y + s[1].y == 0, "relative: a move and back (%d,%d %d,%d)", s[0].x,
	      s[0].y, s[1].x, s[1].y);
	n = nudge_steps(true, 0, 0, s);
	CHECK(n == 2 && s[0].x == 1 && s[1].x == -1, "relative at the left edge: right and back");
	n = nudge_steps(false, 427, 240, s);
	CHECK(n == 2 && !s[0].relative && s[0].x == 426 && s[0].y == 240 && s[1].x == 427 && s[1].y == 240,
	      "absolute: a pixel aside and back");
	n = nudge_steps(false, 0, 10, s);
	CHECK(n == 2 && s[0].x == 1 && s[1].x == 0, "absolute at the left edge: right and back");
}

int main(void)
{
	test_ini_set();
	test_zoom();
	test_edge_back();
	test_nudge();
	if (failed) {
		printf("%d failed\n", failed);
		return 1;
	}
	printf("test_wine: ok\n");
	return 0;
}
