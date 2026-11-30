/*
 * bare_app_wine's pure parts on the host: "ini_set" (ports/wine/ini_set.h),
 * the magnifier's geometry at a "zoom" (ports/wine/wine_view.h).
 * The tree they go into, through the program itself: tests/wine_tree.py.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

int main(void)
{
	test_ini_set();
	test_zoom();
	if (failed) {
		printf("%d failed\n", failed);
		return 1;
	}
	printf("test_wine: ok\n");
	return 0;
}
