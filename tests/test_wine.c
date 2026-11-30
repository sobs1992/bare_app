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
 * each frame the cursor is read; past an edge of the aim's frame (here
 * 212..640 x 120..360 of 854x480) the camera turns that way and the game
 * sets the cursor 7 pixels past that edge. bare_app_wine's stick moves the
 * cursor every 4 ms by its speed (the right stick at full: 0.8 * 854 * 0.3
 * px/s), the game runs at 30 frames a second.
 */
struct sea {
	struct edge_back e;
	float x, y;		/* the Windows cursor */
	int turn_x, turn_y;	/* the camera turning this frame: -1, 0, 1 */
	int frames;
};

static void sea_frame(struct sea *s)
{
	const int size[2] = { 854, 480 };
	int cur[2] = { (int)s->x, (int)s->y }, w[2] = { cur[0], cur[1] };

	s->turn_x = s->x < 212 ? -1 : s->x > 640 ? 1 : 0;
	s->turn_y = s->y < 120 ? -1 : s->y > 360 ? 1 : 0;
	if (s->turn_x)
		w[0] = s->turn_x < 0 ? 212 - 7 : 640 + 7;
	if (s->turn_y)
		w[1] = s->turn_y < 0 ? 120 - 7 : 360 + 7;
	if (s->turn_x || s->turn_y) {
		edge_back_put(&s->e, cur, w, size);	/* SetCursorPos */
		s->x = (float)w[0];
		s->y = (float)w[1];
	}
	s->frames++;
}

/* MS milliseconds of the stick at SX, SY (-1..1, already curved) */
static void sea_run(struct sea *s, float sx, float sy, int ms)
{
	const float speed = 0.8f * 854 * 0.3f, dt = 0.004f;
	int t;

	for (t = 0; t < ms; t += 4) {
		const float push[2] = { sx, sy };
		int move[2];

		s->x += sx * speed * dt;
		s->y += sy * speed * dt;
		if (edge_back_tick(&s->e, push, move)) {
			s->x += (float)move[0];
			s->y += (float)move[1];
		}
		s->x = s->x < 0 ? 0 : s->x > 853 ? 853 : s->x;
		s->y = s->y < 0 ? 0 : s->y > 479 ? 479 : s->y;
		if ((t / 4) % 8 == 7)	/* ~ every 32 ms */
			sea_frame(s);
	}
}

/* frames of the next MS at rest in which the camera turned */
static int sea_turning(struct sea *s, int ms)
{
	int n = 0, t;

	for (t = 0; t < ms; t += 32) {
		sea_run(s, 0, 0, 32);
		n += s->turn_x || s->turn_y;
	}
	return n;
}

static void test_edge_back(void)
{
	static const struct { float sx, sy; int ms; const char *what; } push[] = {
		{ 1, 0, 3000, "right" }, { -1, 0, 3000, "left" }, { 0, -1, 2000, "up" },
		{ 0, 1, 2000, "down" }, { 1, 1, 3000, "down right" }, { 1, 0, 5000, "right, 5 s" },
	};
	struct sea s;
	size_t i;

	/* without it: the stick let go, the camera turns for ever (the bug) */
	s = (struct sea){ .e = { .n = 0 }, .x = 427, .y = 240 };
	sea_run(&s, 1, 0, 3000);
	CHECK(s.turn_x == 1, "no edge_back: turning right at the edge");
	CHECK(sea_turning(&s, 3000) > 80, "no edge_back: the model turns for ever let go");
	sea_run(&s, -1, 0, 1000);
	CHECK(s.turn_x == 1, "no edge_back: even pushed back the camera turns on");

	for (i = 0; i < sizeof(push) / sizeof(push[0]); i++) {
		int stop;

		s = (struct sea){ .e = { .n = 16 }, .x = 427, .y = 240 };
		sea_run(&s, push[i].sx, push[i].sy, push[i].ms);
		CHECK((push[i].sx == 0 || s.turn_x == (push[i].sx > 0 ? 1 : -1)) &&
		      (push[i].sy == 0 || s.turn_y == (push[i].sy > 0 ? 1 : -1)),
		      "%s: turning that way while pushed (%d,%d)", push[i].what, s.turn_x, s.turn_y);
		/* let go: stops within 0.3 s, then stands 3 s */
		for (stop = 0; stop < 300 && (s.turn_x || s.turn_y); stop += 32)
			sea_run(&s, 0, 0, 32);
		CHECK(!s.turn_x && !s.turn_y, "%s: still turning 0.3 s after letting go", push[i].what);
		CHECK(sea_turning(&s, 3000) == 0, "%s: turned again at rest", push[i].what);
		CHECK(s.x > 212 + 4 && s.x < 640 - 4 && s.y > 120 + 4 && s.y < 360 - 4,
		      "%s: the aim back near the edge it was at: %.0f,%.0f", push[i].what, s.x, s.y);
		CHECK(!s.e.held[0] && !s.e.held[1], "%s: still held", push[i].what);
	}

	/* pushed back without letting go: the turn stops, the aim comes back */
	s = (struct sea){ .e = { .n = 16 }, .x = 427, .y = 240 };
	sea_run(&s, 1, 0, 3000);
	sea_run(&s, -1, 0, 200);
	CHECK(s.turn_x == 0 && s.x < 640 - 16, "pushed back: %d at %.0f", s.turn_x, s.x);
	sea_run(&s, -1, 0, 3000);
	CHECK(s.turn_x == -1, "pushed on the other way: turning left");

	/* pushed on: it stays held, the camera turns, nothing sent */
	{
		struct edge_back e = { .n = 16, .held = { 1, 0 } };
		const float out[2] = { 0.5f, 0 }, back[2] = { -0.2f, 0 }, rest[2] = { 0, 0 };
		int move[2];

		CHECK(!edge_back_tick(&e, out, move) && e.held[0] == 1, "pushed on: nothing sent");
		CHECK(edge_back_tick(&e, back, move) && move[0] == -16 && move[1] == 0,
		      "pushed back: -16,0 (%d,%d)", move[0], move[1]);
		CHECK(!edge_back_tick(&e, rest, move), "once only");
	}
	/* what is not a hold */
	{
		const int size[2] = { 854, 480 }, cur[2] = { 300, 200 }, mid[2] = { 427, 240 },
			  same[2] = { 300, 200 }, left[2] = { 205, 200 };
		struct edge_back e = { .n = 16 }, off = { .n = 0 };

		edge_back_put(&e, cur, mid, size);
		CHECK(!e.held[0] && !e.held[1], "a cursor put in the middle (Wine's DirectInput) is not held");
		edge_back_put(&e, cur, same, size);
		CHECK(!e.held[0] && !e.held[1], "a cursor put where it was is not held");
		edge_back_put(&off, cur, left, size);
		CHECK(!off.held[0], "edge_back 0: nothing held");
		edge_back_put(&e, cur, left, size);
		CHECK(e.held[0] == -1 && !e.held[1], "held left, not down: %d,%d", e.held[0], e.held[1]);
		edge_back_forget(&e);
		CHECK(!e.held[0], "a real mouse: forgotten");
	}
}

int main(void)
{
	test_ini_set();
	test_zoom();
	test_edge_back();
	if (failed) {
		printf("%d failed\n", failed);
		return 1;
	}
	printf("test_wine: ok\n");
	return 0;
}
