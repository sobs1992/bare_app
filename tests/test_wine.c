/*
 * bare_app_wine's pure parts on the host: "ini_set" (ports/wine/ini_set.h).
 * The tree they go into, through the program itself: tests/wine_tree.py.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ini_set.h"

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

int main(void)
{
	test_ini_set();
	if (failed) {
		printf("%d failed\n", failed);
		return 1;
	}
	printf("test_wine: ok\n");
	return 0;
}
