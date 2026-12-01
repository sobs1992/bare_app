/*
 * bare_app_wine: a Windows game under Wine as a game of bare_app.
 *
 *   bare_app_wine <game directory>
 *   bare_app_wine --actions     what [keys] takes (print_actions())
 *   bare_app_wine --defaults    what a wine.ini without a key gets
 *
 * Started by bare_app's src/games/wine.c with the socket and the frame
 * memory of game_ipc.h. Reads <game directory>/wine.ini (see wine.ini in
 * this directory; $BARE_APP_WINE_INI instead if set: bare_app's merge of it
 * and the recipe's layer on the card, src/games/ini_layer.h), prepares the Wine prefix ($BARE_APP_WINE_PREFIX, made
 * by wineboot on the first start; drive D: is the parent of the game
 * directory) and starts Wine with WINEBARE_SOCKET. The winebare.drv driver
 * of every Wine process connects there and hands over the pixels of its
 * windows (winebare_proto.h); they are put together into one Windows
 * screen of the display mode, the cursor drawn over it, and the screen
 * scaled into bare_app's frame. While bare_app streams the screen, a
 * Windows screen bigger than the frame goes to the stream as it is, the
 * cursor drawn over it (game_ipc.h: the game's own picture). bare_app's
 * buttons and sticks become mouse and keyboard input after the [keys] of
 * wine.ini.
 *
 * Only pixels and input cross over: no code of Wine is linked here.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "core/input.h"
#include "games/game_ipc_client.h"
#include "games/wine_defaults.h"
#include "edge_back.h"
#include "ini_set.h"
#include "nudge.h"
#include "wine_view.h"
#include "winebare_proto.h"

extern char **environ;

#define MAX_CLIENTS 32
#define MAX_ENV 32
#define MAX_REG 16			/* "reg" lines of wine.ini */
#define TICK_NS (1000000000L / 60)	/* frames at most 60 a second */
/* Cursor and mouse moves while a stick is out: four or five of them in a
 * game's frame, so every frame gets its share. At 60 a second against a
 * game at 60 frames by its own clock some frames got two moves, others
 * none: the camera of Shade, turned by the mouse, stopped and jumped. */
#define MOVE_TICK_NS (1000000000L / 250)
#define STICK_DEAD 0.15f		/* stick deflection taken as rest */
#define FULL_CHECK_MS 500		/* whether the stream wants the screen, when idle */
#define WINEBOOT_ENV "WINEDLLOVERRIDES=mscoree,mshtml="	/* no Mono or Gecko dialogs */

static void msg(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	fputs("bare_app_wine: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

/* ---- wine.ini ------------------------------------------------------------ */

enum act_kind { ACT_NONE, ACT_KEYS, ACT_MOUSE, ACT_WHEEL, ACT_MAGNIFY, ACT_PAD };

/* What a button does: up to 4 keys pressed together (ctrl+s), a mouse
 * button (the WB_MOUSE_*_DOWN flag), a wheel step (+1 / -1), the
 * magnifier on and off, or a button of the gamepad (pad: enum
 * wb_pad_button, or PAD_LT / PAD_RT, a trigger pulled all the way) */
struct action {
	uint8_t kind, count;
	int16_t wheel;
	uint32_t mouse;
	uint16_t vk[4];
	uint8_t pad;
};

#define PAD_LT 16
#define PAD_RT 17

enum stick_use { STICK_NONE, STICK_MOUSE, STICK_ARROWS, STICK_WHEEL, STICK_NUMPAD, STICK_TURN, STICK_SCROLL, STICK_PAD };

static struct {
	char dir[PATH_MAX];		/* game directory */
	char exe[PATH_MAX];		/* relative to it */
	char args[1024];
	struct wb_mode mode;		/* the desktop's display mode */
	struct wb_mode modes[WB_MAX_MODES];
	unsigned mode_count;
	char dlls[512];			/* WINEDLLOVERRIDES */
	char locale[32];
	char env[1024];			/* NAME=value, space separated */
	char writable[512];		/* entries the game writes to, see make_tree() */
	char ini_set[512];		/* FILE KEY=VALUE...: its lines as the recipe wants them, see ini_set.h */
	char profile[PATH_MAX];		/* files for the user's profile, see fill_profile() */
	char profile_restore[256];	/* names of those put back when cut short, see restore_short() */
	int esc_delay_ms;		/* the gamepad's Esc held back that long after the start */
	char reg[MAX_REG][512];		/* KEY\NAME=DATA, see set_registry() */
	unsigned reg_count;
	enum stick_use lstick, rstick, dpad;
	bool cursor_keys;		/* arrows = cursor: the arrow keys are the cursor block's */
	float cursor_speed;		/* screen widths a second at full deflection */
	float mouse_speed;		/* desktop pixels a count of a real mouse */
	int edge_zone;			/* edge_zone: pixels of the screen's edge the pointer keeps
					 * out of unless the stick pushes it there */
	int edge_back;			/* edge_back: pixels a cursor the game holds past an
					 * edge goes back once let go, see edge_back.h */
	bool fill;			/* scale = fill: the whole frame, the aspect not kept */
	bool relative;			/* mouse = relative: moves sent as moves, see move_cursor() */
	bool no_cursor;			/* cursor = hidden: the Windows cursor never drawn */
	bool park_cursor;		/* cursor = corner: hidden and kept in the bottom-right corner */
	bool pad;			/* a gamepad for the game ("stick = pad", "a = pad_a"...) */
	float gamma;			/* gamma = G: the screen's values to the power 1/G */
	int rows;			/* rows = N [TOP [WxH]]: only N of the display mode's rows */
	int rows_top;			/* shown, from row TOP (0: the top ones), */
	uint32_t rows_w, rows_h;	/* in display mode WxH only (0: in any) */
	float zoom;			/* zoom = Z: the magnifier Z times the usual show (0: 1:1) */
	bool zoom_nearest;		/* zoom = Z nearest: its pixels not blended */
	struct action button[GP_COUNT];
	struct action stick_dir[2][4];	/* stick, rstick = arrows: up, down, left, right pushed */
} cfg;

static const struct { const char *name; uint16_t vk; } key_names[] = {
	{ "backspace", 0x08 }, { "tab", 0x09 }, { "enter", 0x0d }, { "shift", 0x10 },
	{ "ctrl", 0x11 }, { "alt", 0x12 }, { "pause", 0x13 }, { "capslock", 0x14 },
	{ "esc", 0x1b }, { "space", 0x20 }, { "pgup", 0x21 }, { "pgdn", 0x22 },
	{ "end", 0x23 }, { "home", 0x24 }, { "left", 0x25 }, { "up", 0x26 },
	{ "right", 0x27 }, { "down", 0x28 }, { "insert", 0x2d }, { "delete", 0x2e },
	{ "kp*", 0x6a }, { "kp+", 0x6b }, { "kp-", 0x6d }, { "kp/", 0x6f },
	{ "lshift", 0xa0 }, { "rshift", 0xa1 }, { "lctrl", 0xa2 }, { "rctrl", 0xa3 },
	{ "lalt", 0xa4 }, { "ralt", 0xa5 }, { "-", 0xbd }, { "=", 0xbb }, { ",", 0xbc },
	{ ".", 0xbe }, { "/", 0xbf }, { "`", 0xc0 }, { "[", 0xdb }, { "]", 0xdd },
	{ ";", 0xba }, { "'", 0xde }, { "\\", 0xdc },
};

/*
 * The keypad as a PC keyboard with NumLock off sends it, which is how
 * Wine's desktop starts: kp8 is VK_UP with the keypad's scan code (0x48,
 * not extended; winebare.drv takes the first scan code of a VK). Pirates!
 * reads its keys so: it maps the keypad's scan codes to VKs with
 * MapVirtualKey and looks at those (VK_NUMPAD8 never moves anything).
 */
/* In an action's keys: the keypad's key of that VK whatever "arrows" says */
#define VK_KEYPAD 0x100

static const uint16_t keypad_vk[10] = {
	0x2d, 0x23, 0x28, 0x22, 0x25, 0x0c, 0x27, 0x24, 0x26, 0x21,	/* Ins End Down PgDn Left Clear Right Home Up PgUp */
};

static int key_vk(const char *name)
{
	size_t i;
	int n;

	if (!name[1] && isalnum((unsigned char)name[0]))
		return toupper((unsigned char)name[0]);	/* VK_0..9, VK_A..Z */
	if ((name[0] == 'f' || name[0] == 'F') && (n = atoi(name + 1)) >= 1 && n <= 24)
		return 0x70 + n - 1;
	if (!strncmp(name, "kp", 2) && isdigit((unsigned char)name[2]) && !name[3])
		return keypad_vk[name[2] - '0'] | VK_KEYPAD;
	if (!strcmp(name, "kp."))
		return 0x2e | VK_KEYPAD;	/* Del */
	for (i = 0; i < sizeof(key_names) / sizeof(key_names[0]); i++)
		if (!strcasecmp(name, key_names[i].name))
			return key_names[i].vk;
	return -1;
}

/* pad_<name>: the gamepad's buttons (enum wb_pad_button), its triggers */
static const char *const pad_names[] = {
	[WB_PAD_A] = "a", [WB_PAD_B] = "b", [WB_PAD_X] = "x", [WB_PAD_Y] = "y",
	[WB_PAD_LB] = "lb", [WB_PAD_RB] = "rb", [WB_PAD_BACK] = "back",
	[WB_PAD_START] = "start", [WB_PAD_LS] = "ls", [WB_PAD_RS] = "rs",
	[PAD_LT] = "lt", [PAD_RT] = "rt",
};

/* The mouse's actions (parse_action()) */
static const char *const mouse_actions[] = { "lbutton", "rbutton", "mbutton", "wheelup", "wheeldown" };

/* "lbutton", "wheelup", "esc", "ctrl+s", "none" */
static int parse_action(const char *value, struct action *a)
{
	char buf[64], *p;
	int vk;

	memset(a, 0, sizeof(*a));
	if (!strcmp(value, "none"))
		return 0;
	if (!strcmp(value, "lbutton") || !strcmp(value, "rbutton") || !strcmp(value, "mbutton")) {
		a->kind = ACT_MOUSE;
		a->mouse = value[0] == 'l' ? WB_MOUSE_LEFT_DOWN :
			   value[0] == 'r' ? WB_MOUSE_RIGHT_DOWN : WB_MOUSE_MIDDLE_DOWN;
		return 0;
	}
	if (!strcmp(value, "magnify")) {
		a->kind = ACT_MAGNIFY;
		return 0;
	}
	if (!strncmp(value, "pad_", 4)) {
		unsigned i;

		for (i = 0; i < sizeof(pad_names) / sizeof(pad_names[0]); i++)
			if (pad_names[i] && !strcmp(value + 4, pad_names[i])) {
				a->kind = ACT_PAD;
				a->pad = i;
				cfg.pad = true;
				return 0;
			}
		return -1;
	}
	if (!strcmp(value, "wheelup") || !strcmp(value, "wheeldown")) {
		a->kind = ACT_WHEEL;
		a->wheel = value[5] == 'u' ? 1 : -1;
		return 0;
	}
	snprintf(buf, sizeof(buf), "%s", value);
	a->kind = ACT_KEYS;
	/* keys joined by "+"; the "+" of kp+ is its name's (kp+, ctrl+kp+, kp++shift) */
	for (p = buf; *p;) {
		size_t n = strcspn(p, "+");
		char sep;

		if (n == 2 && !strncmp(p, "kp", 2) && p[2] == '+')
			n = 3;
		sep = p[n];
		if (sep && sep != '+')
			return -1;
		p[n] = '\0';
		if (n && ((vk = key_vk(p)) < 0 || a->count == 4))
			return -1;
		if (n)
			a->vk[a->count++] = vk;
		if (!sep)
			break;
		p += n + 1;
	}
	return a->count ? 0 : -1;
}

static int parse_mode(const char *s, struct wb_mode *m)
{
	unsigned w, h;

	if (sscanf(s, "%ux%u", &w, &h) != 2 || w < 320 || h < 200 || w > 4096 || h > 4096)
		return -1;
	m->width = w;
	m->height = h;
	return 0;
}

static void add_mode(struct wb_mode m)
{
	unsigned i;

	for (i = 0; i < cfg.mode_count; i++)
		if (cfg.modes[i].width == m.width && cfg.modes[i].height == m.height)
			return;
	if (cfg.mode_count < WB_MAX_MODES)
		cfg.modes[cfg.mode_count++] = m;
}

/* What stick, rstick and dpad may be (wine.ini [keys]), and which of them
 * takes it: the one table of parse_stick() and --actions */
static const struct { const char *name; enum stick_use use; const char *takes; } stick_uses[] = {
	{ "mouse", STICK_MOUSE, "stick,rstick,dpad" }, { "arrows", STICK_ARROWS, "stick,rstick,dpad" },
	{ "wheel", STICK_WHEEL, "stick,rstick" }, { "numpad", STICK_NUMPAD, "rstick" },
	{ "turn", STICK_TURN, "rstick" }, { "scroll", STICK_SCROLL, "rstick,dpad" },
	{ "pad", STICK_PAD, "stick,rstick,dpad" }, { "none", STICK_NONE, "stick,rstick" },
};
#define STICK_USES (sizeof(stick_uses) / sizeof(stick_uses[0]))

static enum stick_use parse_stick(const char *v)
{
	for (size_t i = 0; i < STICK_USES; i++)
		if (!strcmp(v, stick_uses[i].name))
			return stick_uses[i].use;
	return STICK_NONE;
}

static const char *stick_use_name(enum stick_use u)
{
	for (size_t i = 0; i < STICK_USES; i++)
		if (stick_uses[i].use == u)
			return stick_uses[i].name;
	return "none";
}

static char *trim(char *s)
{
	char *e;

	while (isspace((unsigned char)*s))
		s++;
	e = s + strlen(s);
	while (e > s && isspace((unsigned char)e[-1]))
		*--e = '\0';
	return s;
}

/* [keys] names of the sticks' directions (stick, rstick = arrows), as cfg.stick_dir */
static const char *const stick_dir_names[2][4] = {
	{ "stick_up", "stick_down", "stick_left", "stick_right" },
	{ "rstick_up", "rstick_down", "rstick_left", "rstick_right" },
};

/* The buttons' and the sticks' defaults are games/wine_defaults.h: bare_app's
 * controls screen shows the same list */
static void set_defaults(void)
{
	static const struct wb_mode modes[] = { { 640, 480 }, { 800, 600 }, { 1024, 768 } };
	size_t i;
	int b;

	cfg.mode = (struct wb_mode){ 800, 600 };
	cfg.gamma = 1.0f;
	cfg.lstick = parse_stick(wine_default_stick(true));
	cfg.rstick = parse_stick(wine_default_stick(false));
	cfg.dpad = STICK_ARROWS;
	cfg.cursor_speed = 0.8f;
	cfg.mouse_speed = 1.0f;
	for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
		add_mode(modes[i]);
	for (i = 0; i < WINE_DEFAULT_KEYS; i++)
		if ((b = gp_button_from_name(wine_default_keys[i].control)) != GP_NONE)
			parse_action(wine_default_keys[i].action, &cfg.button[b]);
	for (i = 0; i < 4; i++) {
		parse_action(gp_button_name(GP_UP + i), &cfg.stick_dir[0][i]);
		parse_action(gp_button_name(GP_UP + i), &cfg.stick_dir[1][i]);
	}
}

/*
 * --actions: what [keys] takes, a line each, "GROUP<tab>NAME" (GROUP key,
 * mouse, pad, special) and "stick<tab>NAME<tab>WHERE" (what stick, rstick,
 * dpad may be, WHERE of them): for the web service's editor
 * (docs/web-service-plan.md, stage 4). The keys are what key_vk() takes;
 * keys pressed together are written with "+" (ctrl+s).
 */
static void print_actions(void)
{
	size_t i;
	int c;

	printf("special\tnone\nspecial\tmagnify\n");
	for (i = 0; i < sizeof(mouse_actions) / sizeof(mouse_actions[0]); i++)
		printf("mouse\t%s\n", mouse_actions[i]);
	for (i = 0; i < sizeof(pad_names) / sizeof(pad_names[0]); i++)
		if (pad_names[i])
			printf("pad\tpad_%s\n", pad_names[i]);
	for (i = 0; i < sizeof(key_names) / sizeof(key_names[0]); i++)
		printf("key\t%s\n", key_names[i].name);
	for (c = 'a'; c <= 'z'; c++)
		printf("key\t%c\n", c);
	for (c = '0'; c <= '9'; c++)
		printf("key\t%c\n", c);
	for (c = 1; c <= 24; c++)
		printf("key\tf%d\n", c);
	for (c = 0; c <= 9; c++)
		printf("key\tkp%d\n", c);
	printf("key\tkp.\n");
	for (i = 0; i < STICK_USES; i++)
		printf("stick\t%s\t%s\n", stick_uses[i].name, stick_uses[i].takes);
}

/* --defaults: what set_defaults() gives, as wine.ini lines (the keys a
 * wine.ini need not have) */
static void print_defaults(void)
{
	unsigned i;
	int b;

	set_defaults();
	printf("; bare_app_wine's defaults: what a wine.ini without these keys gets\n");
	printf("mode = %ux%u\n", cfg.mode.width, cfg.mode.height);
	for (i = 0; i < cfg.mode_count; i++)
		printf("modes = %ux%u\n", cfg.modes[i].width, cfg.modes[i].height);
	printf("zoom = 1:1\nscale = %s\nmouse = %s\ncursor = %s\ngamma = %.1f\nesc_delay = 0\n",
	       cfg.fill ? "fill" : "aspect", cfg.relative ? "relative" : "absolute",
	       cfg.park_cursor ? "corner" : cfg.no_cursor ? "hidden" : "shown", cfg.gamma);
	printf("\n[keys]\nstick = %s\nrstick = %s\ndpad = %s\narrows = %s\n", stick_use_name(cfg.lstick),
	       stick_use_name(cfg.rstick), stick_use_name(cfg.dpad), cfg.cursor_keys ? "cursor" : "keypad");
	printf("cursor_speed = %.1f\nmouse_speed = %.1f\nedge_zone = %d\nedge_back = %d\n", cfg.cursor_speed,
	       cfg.mouse_speed, cfg.edge_zone, cfg.edge_back);
	for (i = 0; i < WINE_DEFAULT_KEYS; i++)
		if ((b = gp_button_from_name(wine_default_keys[i].control)) != GP_NONE)
			printf("%s = %s\n", wine_default_keys[i].control, wine_default_keys[i].action);
	for (b = 0; b < 8; b++)
		printf("%s = %s\n", stick_dir_names[b / 4][b % 4], gp_button_name(GP_UP + b % 4));
}

static int read_ini(const char *path)
{
	char line[1024], *key, *value, *eq, *c;
	bool in_keys = false, in_other = false;
	int lineno = 0, b;
	FILE *f = fopen(path, "r");

	if (!f) {
		msg("%s: %s", path, strerror(errno));
		return -1;
	}
	while (fgets(line, sizeof(line), f)) {
		lineno++;
		/* comments: ";" or "#" at the start or after a blank */
		for (c = line; *c; c++)
			if ((*c == ';' || *c == '#') && (c == line || isspace((unsigned char)c[-1]))) {
				*c = '\0';
				break;
			}
		key = trim(line);
		if (!*key)
			continue;
		if (*key == '[') {
			in_keys = !strcasecmp(key, "[keys]");
			/* [labels], [labels.ru]: bare_app's (what the controls do) */
			in_other = !in_keys;
			continue;
		}
		if (in_other)
			continue;
		if (!(eq = strchr(key, '='))) {
			msg("%s:%d: no \"=\"", path, lineno);
			continue;
		}
		*eq = '\0';
		value = trim(eq + 1);
		key = trim(key);
		for (c = key; *c; c++)
			*c = tolower((unsigned char)*c);
		if (in_keys) {
			if (!strcmp(key, "stick"))
				cfg.lstick = parse_stick(value);
			else if (!strcmp(key, "rstick"))
				cfg.rstick = parse_stick(value);
			else if (!strcmp(key, "dpad"))
				cfg.dpad = parse_stick(value) == STICK_MOUSE ? STICK_MOUSE :
					   parse_stick(value) == STICK_SCROLL ? STICK_SCROLL :
					   parse_stick(value) == STICK_PAD ? STICK_PAD : STICK_ARROWS;
			else if (!strcmp(key, "cursor_speed"))
				cfg.cursor_speed = strtof(value, NULL);
			else if (!strcmp(key, "mouse_speed"))
				cfg.mouse_speed = strtof(value, NULL);
			else if (!strcmp(key, "edge_zone"))
				cfg.edge_zone = atoi(value);
			else if (!strcmp(key, "edge_back"))
				cfg.edge_back = atoi(value);
			else if (!strcmp(key, "arrows"))
				cfg.cursor_keys = !strcmp(value, "cursor");
			else {
				struct action *a = NULL;

				if ((b = gp_button_from_name(key)) != GP_NONE)
					a = &cfg.button[b];
				for (b = 0; b < 8 && !a; b++)
					if (!strcmp(stick_dir_names[b / 4][b % 4], key))
						a = &cfg.stick_dir[b / 4][b % 4];
				if (!a || parse_action(value, a) < 0)
					msg("%s:%d: %s = %s?", path, lineno, key, value);
			}
		} else if (!strcmp(key, "gamma")) {
			cfg.gamma = strtof(value, NULL);
		} else if (!strcmp(key, "exe")) {
			snprintf(cfg.exe, sizeof(cfg.exe), "%s", value);
		} else if (!strcmp(key, "args")) {
			snprintf(cfg.args, sizeof(cfg.args), "%s", value);
		} else if (!strcmp(key, "mode")) {
			if (parse_mode(value, &cfg.mode) < 0)
				msg("%s:%d: mode %s?", path, lineno, value);
		} else if (!strcmp(key, "modes")) {
			char *save = NULL, *m;
			struct wb_mode wm;

			for (m = strtok_r(value, " ,", &save); m; m = strtok_r(NULL, " ,", &save))
				if (parse_mode(m, &wm) == 0)
					add_mode(wm);
		} else if (!strcmp(key, "dlls")) {
			snprintf(cfg.dlls, sizeof(cfg.dlls), "%s", value);
		} else if (!strcmp(key, "env")) {
			snprintf(cfg.env, sizeof(cfg.env), "%s", value);
		} else if (!strcmp(key, "writable")) {
			snprintf(cfg.writable, sizeof(cfg.writable), "%s", value);
		} else if (!strcmp(key, "ini_set")) {
			snprintf(cfg.ini_set, sizeof(cfg.ini_set), "%s", value);
		} else if (!strcmp(key, "profile")) {
			snprintf(cfg.profile, sizeof(cfg.profile), "%s", value);
		} else if (!strcmp(key, "profile_restore")) {
			snprintf(cfg.profile_restore, sizeof(cfg.profile_restore), "%s", value);
		} else if (!strcmp(key, "locale")) {
			snprintf(cfg.locale, sizeof(cfg.locale), "%s", value);
		} else if (!strcmp(key, "reg")) {
			char *v = strchr(value, '='), *n = v ? memrchr(value, '\\', (size_t)(v - value)) : NULL;

			/* KEY\NAME=DATA: a key, a name and the "=" after it, whole */
			if (!n || n == value || n + 1 == v || cfg.reg_count == MAX_REG ||
			    strlen(value) >= sizeof(cfg.reg[0]))
				msg("%s:%d: reg = %s?", path, lineno, value);
			else
				snprintf(cfg.reg[cfg.reg_count++], sizeof(cfg.reg[0]), "%s", value);
		} else if (!strcmp(key, "rows")) {
			int n = sscanf(value, "%d %d %ux%u", &cfg.rows, &cfg.rows_top, &cfg.rows_w, &cfg.rows_h);

			if (n < 1 || n == 3 || cfg.rows <= 0 || cfg.rows_top < 0)
				msg("%s:%d: rows %s?", path, lineno, value);
			if (n < 4)
				cfg.rows_w = cfg.rows_h = 0;
		} else if (!strcmp(key, "zoom")) {
			char how[16] = "";
			int n = sscanf(value, "%f %15s", &cfg.zoom, how);

			if (!strncmp(value, "1:1", 3)) {
				cfg.zoom = 0;	/* the screen's own pixels, as without the key */
				n = sscanf(value, "%*s %15s", how) + 1;
			}
			if (n < 1 || (cfg.zoom && (cfg.zoom < 1 || cfg.zoom > 8)) ||
			    (n == 2 && strcmp(how, "nearest") && strcmp(how, "linear"))) {
				msg("%s:%d: zoom %s?", path, lineno, value);
				cfg.zoom = 0;
			}
			cfg.zoom_nearest = n == 2 && !strcmp(how, "nearest");
		} else if (!strcmp(key, "esc_delay")) {
			cfg.esc_delay_ms = (int)(strtof(value, NULL) * 1000);
		} else if (!strcmp(key, "mouse")) {
			cfg.relative = !strcmp(value, "relative");
		} else if (!strcmp(key, "cursor")) {
			if (strcmp(value, "hidden") && strcmp(value, "shown") && strcmp(value, "corner"))
				msg("%s:%d: cursor %s?", path, lineno, value);
			cfg.park_cursor = !strcmp(value, "corner");
			cfg.no_cursor = cfg.park_cursor || !strcmp(value, "hidden");
		} else if (!strcmp(key, "scale")) {
			if (strcmp(value, "fill") && strcmp(value, "aspect"))
				msg("%s:%d: scale %s?", path, lineno, value);
			cfg.fill = !strcmp(value, "fill");
		} else if (strcmp(key, "name") && strcmp(key, "render") && strcmp(key, "cover") &&
			   strcmp(key, "minimize") && strcmp(key, "volume") && strcmp(key, "fps_limit") &&
			   strcmp(key, "gpu") && strcmp(key, "saves") &&
			   strncmp(key, "hint", 4)) {	/* bare_app's: the menu entry, its buttons, frames, GPU,
							 * where its saved games are */
			msg("%s:%d: %s?", path, lineno, key);
		}
	}
	fclose(f);
	add_mode(cfg.mode);
	if (cfg.lstick == STICK_PAD || cfg.rstick == STICK_PAD || cfg.dpad == STICK_PAD)
		cfg.pad = true;
	if (!cfg.exe[0]) {
		msg("%s: no exe", path);
		return -1;
	}
	return 0;
}

/* ---- processes ------------------------------------------------------------ */

static const char *wine_bin(const char *name, char *buf, size_t size)
{
	const char *dir = getenv("BARE_APP_WINE_BIN");

	snprintf(buf, size, "%s/%s", dir && *dir ? dir : "/usr/bin", name);
	return buf;
}

/* argv[0] of Wine's bin directory with our environment and EXTRA added */
static pid_t spawn(char *const argv[], const char *dir, const char *extra)
{
	posix_spawn_file_actions_t fa;
	char path[PATH_MAX], *env[256];
	size_t n = 0, i;
	pid_t pid;
	int err;

	for (i = 0; environ[i] && n < 254; i++)
		if (!extra || strncmp(environ[i], extra, strchr(extra, '=') - extra + 1))
			env[n++] = environ[i];
	if (extra)
		env[n++] = (char *)extra;
	env[n] = NULL;
	posix_spawn_file_actions_init(&fa);
	if (dir)
		posix_spawn_file_actions_addchdir_np(&fa, dir);
	err = posix_spawn(&pid, wine_bin(argv[0], path, sizeof(path)), &fa, NULL, argv, env);
	posix_spawn_file_actions_destroy(&fa);
	if (err) {
		msg("%s: %s", path, strerror(err));
		return -1;
	}
	return pid;
}

/*
 * The Wine processes' socket served while a Wine program runs before the
 * game (wineboot, reg): set by main() once the socket listens, else NULL.
 * Such a program can start the desktop (explorer) or show windows: their
 * drivers say hello and give up on the config after 5 s (winebare.drv's
 * wait_config). Unserved, a start at which Wine updates its prefix (a new
 * Wine, or a prefix whose .update-timestamp was lost) left the desktop
 * without a driver for the whole session, Wine's display modes were its
 * defaults, and a game saved one of those (The Book of Unwritten Tales:
 * 1024x768 in its ogre.cfg, on a 854x480 screen).
 */
static void (*serve_wine)(int timeout_ms);

static int run(char *const argv[], const char *extra)
{
	int status;
	pid_t pid = spawn(argv, NULL, extra), r;

	if (pid < 0)
		return -1;
	for (;;) {
		r = waitpid(pid, &status, serve_wine ? WNOHANG : 0);
		if (r == pid)
			break;
		if (r < 0 && errno != EINTR)
			return -1;
		if (r == 0)
			serve_wine(50);
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int mkdirs(const char *path)
{
	char buf[PATH_MAX], *p;

	snprintf(buf, sizeof(buf), "%s", path);
	for (p = buf + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		if (mkdir(buf, 0755) < 0 && errno != EEXIST)
			return -1;
		*p = '/';
	}
	return mkdir(buf, 0755) < 0 && errno != EEXIST ? -1 : 0;
}

static void set_env(void)
{
	const char *prefix = getenv("BARE_APP_WINE_PREFIX");
	char buf[sizeof(cfg.env)], *p, *save = NULL, lang[48];

	setenv("WINEPREFIX", prefix && *prefix ? prefix : "/data/wine/prefix", 1);
	setenv("WINEDEBUG", "-all,err+all", 0);
	/* the 32-bit programs only: no 64-bit Windows dlls to look for */
	setenv("WINEARCH", "win64", 0);
	if (cfg.locale[0]) {
		snprintf(lang, sizeof(lang), "%s.UTF-8", cfg.locale);
		setenv("LANG", lang, 1);
		setenv("LC_ALL", lang, 1);
	}
	if (cfg.dlls[0])
		setenv("WINEDLLOVERRIDES", cfg.dlls, 1);
	snprintf(buf, sizeof(buf), "%s", cfg.env);
	for (p = strtok_r(buf, " \t", &save); p; p = strtok_r(NULL, " \t", &save)) {
		char *eq = strchr(p, '=');

		if (!eq || eq == p) {
			msg("env %s?", p);
			continue;
		}
		*eq = '\0';
		setenv(p, eq + 1, 1);
	}
}

/*
 * The prefix made on the first start, drive D: the directory of the
 * games. The windows of wineboot are shown like the game's.
 */
static int prepare_prefix(void)
{
	const char *prefix = getenv("WINEPREFIX");
	char path[PATH_MAX], games[PATH_MAX], *slash;
	char *const wineboot[] = { (char *)"wine", (char *)"wineboot", (char *)"-i", NULL };
	struct stat st;

	if (mkdirs(prefix) < 0) {
		msg("%s: %s", prefix, strerror(errno));
		return -1;
	}
	snprintf(path, sizeof(path), "%s/system.reg", prefix);
	if (stat(path, &st) < 0) {
		struct timespec t0, t1;

		msg("making the prefix %s", prefix);
		clock_gettime(CLOCK_MONOTONIC, &t0);
		if (run(wineboot, WINEBOOT_ENV) != 0 || stat(path, &st) < 0) {
			msg("wineboot failed");
			return -1;
		}
		clock_gettime(CLOCK_MONOTONIC, &t1);
		msg("prefix made in %ld s", (long)(t1.tv_sec - t0.tv_sec));
	}
	snprintf(games, sizeof(games), "%s", cfg.dir);
	slash = strrchr(games, '/');
	if (slash && slash != games)
		*slash = '\0';
	snprintf(path, sizeof(path), "%s/dosdevices/d:", prefix);
	unlink(path);
	if (symlink(games, path) < 0)
		msg("%s: %s", path, strerror(errno));
	return 0;
}

/*
 * The "reg" values of wine.ini (KEY\NAME=DATA, strings), set on each start
 * by Wine's reg in the view of a 32-bit program (HKLM\Software\X is then
 * HKLM\Software\Wow6432Node\X): what an installer would have written and
 * the game reads, Tales of Monkey Island its language. A value it cannot
 * set is only told: the game may still start.
 */
static void set_registry(void)
{
	unsigned i;

	for (i = 0; i < cfg.reg_count; i++) {
		char buf[sizeof(cfg.reg[0])], *eq, *bs;

		snprintf(buf, sizeof(buf), "%s", cfg.reg[i]);
		eq = strchr(buf, '=');
		*eq = '\0';
		bs = strrchr(buf, '\\');
		*bs = '\0';
		{
			char *const argv[] = {
				(char *)"wine", (char *)"reg", (char *)"add", buf, (char *)"/v", bs + 1,
				(char *)"/d", eq + 1, (char *)"/f", (char *)"/reg:32", NULL,
			};

			if (run(argv, NULL) != 0)
				msg("reg %s: not set", cfg.reg[i]);
		}
	}
}

/* What an entry of the game's directory is in the tree of make_tree() */
enum tree_kind {
	TREE_LINK,	/* a link to the game's */
	TREE_COPY,	/* a "writable" entry: the game's own copy */
	TREE_DIR,	/* a directory with "writable" entries deeper down: a
			 * directory of its own, its other entries links */
	TREE_EDIT,	/* the file of "ini_set": made anew from the game's */
};

static char ini_set_file[PATH_MAX];	/* of "ini_set", "/" between its parts */
static struct ini_set_edit ini_set_edits[INI_SET_MAX];
static int ini_set_count;		/* 0: no "ini_set" */
static bool ini_set_found;		/* the game has that file */

/*
 * PATH, relative to the game's directory ("Sbz1/Save"), by the "writable"
 * entries: blank or comma separated paths, any case, "/" or "\" between
 * their parts
 */
static enum tree_kind tree_kind(const char *path)
{
	char buf[sizeof(cfg.writable)], *p, *c, *save = NULL;
	size_t n = strlen(path);
	enum tree_kind kind = TREE_LINK;

	snprintf(buf, sizeof(buf), "%s", cfg.writable);
	for (p = strtok_r(buf, " \t,", &save); p; p = strtok_r(NULL, " \t,", &save)) {
		for (c = p; *c; c++)
			if (*c == '\\')
				*c = '/';
		while (c > p + 1 && c[-1] == '/')
			*--c = '\0';
		if (!strcasecmp(p, path))
			return TREE_COPY;	/* the game's own copy, as it left it */
		if (!strncasecmp(p, path, n) && p[n] == '/')
			kind = TREE_DIR;
	}
	if (ini_set_count && !strcasecmp(ini_set_file, path))
		return TREE_EDIT;
	if (ini_set_count && !strncasecmp(ini_set_file, path, n) && ini_set_file[n] == '/')
		kind = TREE_DIR;
	return kind;
}

static int copy_tree(const char *src, const char *dst)
{
	struct stat st;

	if (lstat(src, &st) < 0)
		return -1;
	if (S_ISDIR(st.st_mode)) {
		DIR *d;
		struct dirent *e;
		int ret = 0;

		if (mkdir(dst, 0755) < 0 && errno != EEXIST)
			return -1;
		if (!(d = opendir(src)))
			return -1;
		while ((e = readdir(d))) {
			char s2[PATH_MAX], d2[PATH_MAX];

			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
				continue;
			snprintf(s2, sizeof(s2), "%s/%s", src, e->d_name);
			snprintf(d2, sizeof(d2), "%s/%s", dst, e->d_name);
			if (copy_tree(s2, d2) < 0)
				ret = -1;
		}
		closedir(d);
		return ret;
	}
	if (S_ISREG(st.st_mode)) {
		char buf[65536];
		ssize_t n = 0;
		int in = open(src, O_RDONLY | O_CLOEXEC), out;

		if (in < 0)
			return -1;
		out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		if (out < 0) {
			close(in);
			return -1;
		}
		while ((n = read(in, buf, sizeof(buf))) > 0)
			if (write(out, buf, (size_t)n) != n) {
				n = -1;
				break;
			}
		close(in);
		if (close(out) < 0 || n < 0)
			return -1;
	}
	return 0;
}

/*
 * "ini_set": DST made anew from the game's SRC with the recipe's lines,
 * through a temporary file beside it (never half a file); the game's own
 * stays as it is. A key no line of it has is said, nothing is added.
 */
static void edit_file(const char *src, const char *dst)
{
	char tmp[PATH_MAX + 16], *text = NULL, *out = NULL;
	size_t len = 0, cap = 0, out_n;
	ssize_t r = 0;
	bool oom = false;
	int in, fd, k;

	snprintf(tmp, sizeof(tmp), "%s.ini-set", dst);
	if ((in = open(src, O_RDONLY | O_CLOEXEC)) < 0) {
		msg("ini_set: %s: %s", src, strerror(errno));
		unlink(dst);
		return;
	}
	for (;;) {
		if (len == cap) {
			char *t = realloc(text, cap = cap ? cap * 2 : 65536);

			if (!t) {
				oom = true;
				break;
			}
			text = t;
		}
		if ((r = read(in, text + len, cap - len)) <= 0)
			break;
		len += (size_t)r;
	}
	close(in);
	ini_set_found = true;
	if (r < 0 || oom) {
		msg("ini_set: %s: %s", src, r < 0 ? strerror(errno) : "out of memory");
		free(text);
		return;
	}
	for (k = 0; k < ini_set_count; k++)
		ini_set_edits[k].done = false;
	if (ini_set_apply(text, len, ini_set_edits, ini_set_count, &out, &out_n) < 0) {
		msg("ini_set: %s: out of memory", src);
		free(text);
		return;
	}
	free(text);
	for (k = 0; k < ini_set_count; k++)
		if (!ini_set_edits[k].done)
			msg("ini_set: no line of %s sets %s: left as it is", src, ini_set_edits[k].key);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0 || write(fd, out, out_n) != (ssize_t)out_n || close(fd) < 0 || rename(tmp, dst) < 0) {
		msg("ini_set: %s: %s", dst, strerror(errno));
		if (fd >= 0)
			unlink(tmp);
	} else {
		msg("%s: %s with the lines of ini_set", dst, src);
	}
	free(out);
}

/* The entries of the game's directory SRC (REL relative to the game's
 * directory, "" for itself) in DST, see make_tree() */
static int fill_tree(const char *src, const char *dst, const char *rel)
{
	char s2[PATH_MAX], d2[PATH_MAX], r2[PATH_MAX];
	struct dirent *e;
	struct stat st;
	DIR *d;

	if (!(d = opendir(src))) {
		msg("%s: %s", src, strerror(errno));
		return -1;
	}
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		snprintf(s2, sizeof(s2), "%s/%s", src, e->d_name);
		snprintf(d2, sizeof(d2), "%s/%s", dst, e->d_name);
		snprintf(r2, sizeof(r2), "%s%s%s", rel, *rel ? "/" : "", e->d_name);
		switch (tree_kind(r2)) {
		case TREE_COPY:
			if (lstat(d2, &st) == 0 && !S_ISLNK(st.st_mode))
				break;	/* the game's own copy */
			unlink(d2);
			msg("copying %s to %s", s2, d2);
			if (copy_tree(s2, d2) < 0)
				msg("%s: %s", d2, strerror(errno));
			break;
		case TREE_EDIT:
			edit_file(s2, d2);
			break;
		case TREE_DIR:
			if (lstat(d2, &st) == 0 && S_ISLNK(st.st_mode))
				unlink(d2);	/* a link until "writable" named a part */
			if (mkdir(d2, 0755) < 0 && errno != EEXIST)
				msg("%s: %s", d2, strerror(errno));
			else
				fill_tree(s2, d2, r2);
			break;
		case TREE_LINK:
			unlink(d2);	/* follows the game's directory as it is now */
			if (symlink(s2, d2) < 0)
				msg("%s: %s", d2, strerror(errno));
			break;
		}
	}
	closedir(d);
	return 0;
}

/*
 * Games that write into their own directory ("writable = Data" in wine.ini:
 * saved games, settings, logs) are started from a tree next to the prefix,
 * <prefix>/../games/<directory>: the writable entries are copies made on the
 * first start (kept from then on), everything else links to the game's
 * directory, which stays read-only on /games. An entry deeper down
 * ("Sbz1/Save") makes the directories above it directories of the tree,
 * with links to the rest of their entries.
 */
static int make_tree(void)
{
	const char *prefix = getenv("WINEPREFIX"), *name = strrchr(cfg.dir, '/');
	char tree[PATH_MAX], *slash;
	size_t len;
	int n;

	if (cfg.ini_set[0]) {
		ini_set_count = ini_set_parse(cfg.ini_set, ini_set_file, sizeof(ini_set_file), ini_set_edits,
					      INI_SET_MAX);
		if (ini_set_count <= 0) {
			msg("ini_set = %s?", cfg.ini_set);
			ini_set_count = 0;
		}
	}
	if (!cfg.writable[0] && !ini_set_count)
		return 0;
	snprintf(tree, sizeof(tree), "%s", prefix);
	if ((slash = strrchr(tree, '/')))
		*slash = '\0';
	len = strlen(tree);
	n = snprintf(tree + len, sizeof(tree) - len, "/games/%s", name ? name + 1 : cfg.dir);
	if (n < 0 || (size_t)n >= sizeof(tree) - len) {
		msg("the game's tree: path too long");
		return -1;
	}
	if (mkdirs(tree) < 0) {
		msg("%s: %s", tree, strerror(errno));
		return -1;
	}
	if (fill_tree(cfg.dir, tree, "") < 0)
		return -1;
	if (ini_set_count && !ini_set_found)
		msg("ini_set: %s not made (the game has none, or it is writable)", ini_set_file);
	snprintf(cfg.dir, sizeof(cfg.dir), "%s", tree);
	return 0;
}

/*
 * "profile_restore = NAME...": a profile file of one of these names (blank
 * or comma separated) whose copy in the Windows profile has shrunk under
 * RESTORE_SHARE of it: the game wrote its own defaults over the device's
 * settings (Tales of Monkey Island after a crash: a 756-byte prefs.prop
 * against 986, a window instead of the full screen). The game rewrites the
 * file on every start, the player's own changes in it keep its size: those
 * stay.
 */
#define RESTORE_SHARE 0.85
static bool restore_short(const char *src, off_t src_size, off_t dst_size)
{
	const char *name = strrchr(src, '/') ? strrchr(src, '/') + 1 : src;
	size_t n = strlen(name);

	for (const char *p = cfg.profile_restore; (p = strstr(p, name)); p += n) {
		bool start = p == cfg.profile_restore || p[-1] == ' ' || p[-1] == ',';
		bool end = !p[n] || p[n] == ' ' || p[n] == ',';

		if (start && end)
			return dst_size < (off_t)(src_size * RESTORE_SHARE);
	}
	return false;
}

/* SRC's files in DST where DST has none of that name, see fill_profile() */
static void copy_missing(const char *src, const char *dst)
{
	struct stat st, dst_st;
	struct dirent *e;
	DIR *d;

	if (stat(src, &st) < 0) {
		msg("%s: %s", src, strerror(errno));
		return;
	}
	if (!S_ISDIR(st.st_mode)) {
		if (lstat(dst, &dst_st) == 0 && S_ISREG(dst_st.st_mode) &&
		    restore_short(src, st.st_size, dst_st.st_size)) {
			char tmp[PATH_MAX];

			msg("%s cut short (%lld bytes): the device's settings again", dst,
			    (long long)dst_st.st_size);
			snprintf(tmp, sizeof(tmp), "%s.restore", dst);
			unlink(tmp);
			if (copy_tree(src, tmp) < 0 || rename(tmp, dst) < 0) {
				msg("%s: %s", dst, strerror(errno));
				unlink(tmp);
			}
			return;
		}
		if (lstat(dst, &dst_st) == 0 || errno != ENOENT)
			return;	/* the game's own, as the player left it */
		msg("copying %s to %s", src, dst);
		if (copy_tree(src, dst) < 0) {
			msg("%s: %s", dst, strerror(errno));
			unlink(dst);	/* never half a file */
		}
		return;
	}
	if (mkdir(dst, 0755) < 0 && errno != EEXIST) {
		msg("%s: %s", dst, strerror(errno));
		return;
	}
	if (!(d = opendir(src))) {
		msg("%s: %s", src, strerror(errno));
		return;
	}
	while ((e = readdir(d))) {
		char s2[PATH_MAX], d2[PATH_MAX];

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		snprintf(s2, sizeof(s2), "%s/%s", src, e->d_name);
		snprintf(d2, sizeof(d2), "%s/%s", dst, e->d_name);
		copy_missing(s2, d2);
	}
	closedir(d);
}

/*
 * "profile = DIR" of wine.ini: files the game finds in the Windows user's
 * profile (C:\users\<user>: Documents, AppData) on its first start, as the
 * device wants them (Tales of Monkey Island: its settings, a display mode
 * and quality that fit the screen). DIR, relative to the game's directory,
 * holds them at their places in the profile; a file the profile has
 * already, the game's own as the player changed it, is kept.
 */
static void fill_profile(void)
{
	const char *prefix = getenv("WINEPREFIX");
	struct passwd *pw = getpwuid(getuid());
	char src[PATH_MAX], dst[PATH_MAX];
	int n, m;

	if (!cfg.profile[0])
		return;
	n = snprintf(src, sizeof(src), "%s/%s", cfg.dir, cfg.profile);
	/* Wine names the profile after the Unix user */
	m = snprintf(dst, sizeof(dst), "%s/drive_c/users/%s", prefix, pw ? pw->pw_name : "root");
	if (n < 0 || (size_t)n >= sizeof(src) || m < 0 || (size_t)m >= sizeof(dst)) {
		msg("profile = %s: path too long", cfg.profile);
		return;
	}
	copy_missing(src, dst);
}

/* ---- the screen ----------------------------------------------------------- */

struct client;

struct surface {
	struct client *client;
	uint32_t id;
	uint32_t width, height, buffers;
	uint8_t *map;
	size_t size;
	uint64_t hwnd;
	int32_t x, y;
	uint32_t shown_w, shown_h;
	uint32_t layer, buffer;
	bool placed, visible, flushed;
	struct surface *next;
};

struct client {
	int fd;
	pid_t pid;
	unsigned serial;	/* the oldest one sends the input */
	bool hello;		/* WB_HELLO answered: a window driver, it may get input */
	bool pad;		/* winebus.sys's gamepad (WB_PAD_HELLO), no window driver */
};

static struct client clients[MAX_CLIENTS];
static unsigned client_count, client_serial;
static struct surface *surfaces;

static uint64_t zorder[60];
static unsigned zorder_count;

static struct wb_mode mode;		/* current */
static uint32_t *screen;		/* mode.width x mode.height */
static uint32_t *last_screen;		/* the screen as it was taken down last */
static bool dirty;

static float cur_x, cur_y;		/* the cursor on the screen */
static bool cursor_shown = true;
static uint32_t *cursor_pic;		/* its picture, BGRA straight alpha; NULL: an arrow */
static int cursor_w, cursor_h, cursor_hx, cursor_hy;

static bool trace;			/* $BARE_APP_WINE_TRACE: cursor and input */

static struct game_link app;		/* bare_app: frames, gamepad */
static int dst_x, dst_y, dst_w, dst_h;	/* the screen in the frame */

static bool magnify;			/* "magnify": the screen at 1:1 around the cursor */
static int view_x, view_y;		/* the magnifier's top left pixel on the screen */
static bool view_detached;		/* moved by the right stick, off the cursor */
static float view_fx, view_fy;		/* the same to the sub-pixel: "zoom" and the detached one */
static struct zoom_view zview;		/* "zoom": the magnifier's part of the screen and of the frame */
#define ZOOM_MARGIN 0.25f		/* the share of the view the cursor keeps out of on each side */

/*
 * The screen to the frame, on each axis by itself, in linear light. Taken
 * down, a frame pixel is the average of the screen pixels whose centres
 * lie in it: no thin stroke is skipped and text drawn over exactly those
 * pixels does not leak into the next one; taken up, bilinear. Linear light
 * keeps light text on a dark background as bright as it is drawn (an sRGB
 * average darkens and thins it out). Only the frame rows of screen rows
 * that changed are taken down again.
 */
#define WEIGHT_ONE 256			/* the weights of a frame pixel sum to this */
#define LINEAR_MAX ((1 << 15) - 1)	/* times both axes' weights it stays within 32 bits */
#define SRGB_BITS 14			/* of a linear sum, that pick its sRGB value */
#define SRGB_SHIFT (15 + 16 - SRGB_BITS)

struct axis {
	int taps;			/* screen pixels of a frame pixel, at most */
	int *first;			/* each frame pixel's first screen pixel */
	uint16_t *weight;		/* taps for each frame pixel; a 0 ends them */
};

static struct axis ax, ay;
static uint16_t to_linear[256];
static uint8_t to_srgb[(1 << SRGB_BITS) + 1];
static uint32_t *scaled;		/* dst_w x dst_h: the screen taken down */
static uint32_t *line;			/* one row's linear sums, 3 a screen pixel */
static uint8_t *row_changed;		/* each screen row, this time */
static bool redo_all;			/* every frame row taken down again */

static void make_tables(void)
{
	int i;

	for (i = 0; i < 256; i++) {
		double c = i / 255.0;

		to_linear[i] = (uint16_t)lround((c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4)) * LINEAR_MAX);
	}
	for (i = 0; i <= 1 << SRGB_BITS; i++) {
		double l = fmin(1.0, (i + 0.5) / (1 << SRGB_BITS));

		to_srgb[i] = (uint8_t)lround((l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1 / 2.4) - 0.055) * 255);
	}
}

/* The first screen pixel whose centre lies in frame pixel i, `from` screen
 * pixels to `to` frame pixels: i * from <= (s + 0.5) * to */
static int first_in(int i, int from, int to)
{
	int64_t num = 2 * (int64_t)i * from - to;

	return num <= 0 ? 0 : (int)((num + 2 * (int64_t)to - 1) / (2 * (int64_t)to));
}

static int build_axis(struct axis *a, int from, int to)
{
	int i, k, n, f, l;

	free(a->first);
	free(a->weight);
	a->taps = from > to ? (from + to - 1) / to + 1 : 2;
	a->first = calloc((size_t)to, sizeof(*a->first));
	a->weight = calloc((size_t)to * a->taps, sizeof(*a->weight));
	if (!a->first || !a->weight)
		return -1;
	for (i = 0; i < to; i++) {
		uint16_t *w = a->weight + (size_t)i * a->taps;

		if (from == to) {
			a->first[i] = i;
			w[0] = WEIGHT_ONE;
		} else if (from > to) {
			f = first_in(i, from, to);
			l = first_in(i + 1, from, to);
			if (f > from - 1)
				f = from - 1;
			if (l > from)
				l = from;
			n = l - f < 1 ? 1 : l - f > a->taps ? a->taps : l - f;
			a->first[i] = f;
			for (k = 0; k < n; k++)
				w[k] = WEIGHT_ONE / n;
			w[0] += WEIGHT_ONE % n;
		} else {
			/* the frame pixel's centre on the screen, 24.8 fixed point */
			int64_t s8 = ((2 * i + 1) * (int64_t)from * 128) / to - 128;

			if (s8 < 0)
				s8 = 0;
			a->first[i] = (int)(s8 >> 8);
			if (a->first[i] >= from - 1) {
				a->first[i] = from - 1;
				w[0] = WEIGHT_ONE;
			} else {
				w[0] = (uint16_t)(WEIGHT_ONE - (s8 & 0xff));
				w[1] = (uint16_t)(s8 & 0xff);
			}
		}
	}
	return 0;
}

/* Whether "rows" holds for display mode m */
static bool rows_apply(const struct wb_mode *m)
{
	return cfg.rows > 0 && (uint32_t)cfg.rows < m->height &&
	       (!cfg.rows_w || (m->width == cfg.rows_w && m->height == cfg.rows_h));
}

/* The display mode's rows shown: "rows" of them, else all */
static uint32_t shown_rows(const struct wb_mode *m)
{
	return rows_apply(m) ? (uint32_t)cfg.rows : m->height;
}

/* The first row shown. The cursor is kept in the rows shown, counted from
 * this one: Windows' positions are this much further down. */
static uint32_t shown_top(const struct wb_mode *m)
{
	uint32_t top = (uint32_t)cfg.rows_top;

	return !rows_apply(m) ? 0 : top > m->height - shown_rows(m) ? m->height - shown_rows(m) : top;
}

/* Row y of the rows shown */
static const uint32_t *shown_row(int y)
{
	return screen + (size_t)(shown_top(&mode) + y) * mode.width;
}

static void zoom_update(void);
static void follow_cursor(bool centre);

static void set_mode(struct wb_mode m)
{
	uint32_t mh = shown_rows(&m);

	uint32_t *s = calloc((size_t)m.width * m.height, 4), *ls = calloc((size_t)m.width * m.height, 4);

	if (!s || !ls) {
		msg("no memory for %ux%u", m.width, m.height);
		free(s);
		free(ls);
		return;
	}
	free(screen);
	free(last_screen);
	screen = s;
	last_screen = ls;
	mode = m;
	if (cfg.fill) {
		/* the whole frame, each axis scaled by itself */
		dst_w = app.shm->width;
		dst_h = app.shm->height;
	} else {
		/* the aspect kept, centred */
		dst_h = app.shm->height;
		dst_w = (int)((int64_t)dst_h * m.width / mh);
		if (dst_w > (int)app.shm->width) {
			dst_w = app.shm->width;
			dst_h = (int)((int64_t)dst_w * mh / m.width);
		}
	}
	dst_x = (app.shm->width - dst_w) / 2;
	dst_y = (app.shm->height - dst_h) / 2;
	free(scaled);
	free(line);
	free(row_changed);
	scaled = calloc((size_t)dst_w * dst_h, 4);
	line = malloc((size_t)m.width * 3 * sizeof(*line));
	row_changed = malloc(m.height);
	if (!scaled || !line || !row_changed || build_axis(&ax, m.width, dst_w) < 0 ||
	    build_axis(&ay, mh, dst_h) < 0) {
		msg("out of memory");
		exit(1);
	}
	redo_all = true;
	if (cur_x >= m.width)
		cur_x = m.width - 1;
	if (cur_y >= mh)
		cur_y = mh - 1;
	if (cfg.zoom > 0) {
		zoom_update();
		if (magnify) {
			view_detached = false;
			follow_cursor(true);
		}
	}
	dirty = true;
	msg("display mode %ux%u, shown %dx%d%s", m.width, m.height, dst_w, dst_h,
	    cfg.fill ? " (fill)" : mh < m.height ? " (some of its rows)" : "");
}

static void blit(const struct surface *s)
{
	const uint8_t *src = s->map + (size_t)s->buffer * s->width * s->height * 4;
	int x0 = s->x, y0 = s->y, x1 = s->x + (int)s->shown_w, y1 = s->y + (int)s->shown_h;
	int y;

	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > mode.width)
		x1 = mode.width;
	if (y1 > mode.height)
		y1 = mode.height;
	if (x0 >= x1 || y0 >= y1)
		return;
	for (y = y0; y < y1; y++)
		memcpy(screen + (size_t)y * mode.width + x0,
		       src + ((size_t)(y - s->y) * s->width + (x0 - s->x)) * 4, (size_t)(x1 - x0) * 4);
}

static bool drawable(const struct surface *s)
{
	return s->placed && s->visible && s->flushed && s->map;
}

static int z_index(uint64_t hwnd)
{
	unsigned i;

	for (i = 0; i < zorder_count; i++)
		if (zorder[i] == hwnd)
			return i;
	return -1;
}

/*
 * What each value of the screen's red, green and blue is shown as: the
 * gamma ramp the game set (SetDeviceGammaRamp, the brightness of old
 * games), then wine.ini's gamma; none (gamma_on false) while that is the
 * identity
 */
static uint8_t game_ramp[3][256];	/* red, green, blue */
static uint8_t gamma_lut[3][256];
static bool gamma_on;

static void update_gamma(void)
{
	uint8_t curve[256];
	int c, i;

	for (i = 0; i < 256; i++)
		curve[i] = (uint8_t)lroundf(255.0f * powf(i / 255.0f, 1.0f / cfg.gamma));
	gamma_on = false;
	for (c = 0; c < 3; c++)
		for (i = 0; i < 256; i++) {
			gamma_lut[c][i] = curve[game_ramp[c][i]];
			if (gamma_lut[c][i] != i)
				gamma_on = true;
		}
	dirty = true;
}

static void init_gamma(void)
{
	int c, i;

	if (!(cfg.gamma > 0.1f && cfg.gamma < 10.0f))
		cfg.gamma = 1.0f;
	for (c = 0; c < 3; c++)
		for (i = 0; i < 256; i++)
			game_ramp[c][i] = (uint8_t)i;
	update_gamma();
}

static void set_gamma(uint32_t channel, const uint8_t *ramp)
{
	if (channel > 2)
		return;
	memcpy(game_ramp[channel], ramp, 256);
	update_gamma();
}

/* The screen through gamma_lut (BGRX pixels) */
static void apply_gamma(void)
{
	const uint8_t *r = gamma_lut[0], *g = gamma_lut[1], *b = gamma_lut[2];
	size_t i, n = (size_t)mode.width * mode.height;

	for (i = 0; i < n; i++) {
		uint32_t p = screen[i];

		screen[i] = (uint32_t)r[(p >> 16) & 0xff] << 16 | (uint32_t)g[(p >> 8) & 0xff] << 8 |
			    b[p & 0xff];
	}
}

/* S, shown, covers the whole screen (surfaces are opaque) */
static bool covers_screen(const struct surface *s)
{
	return s->x <= 0 && s->y <= 0 && s->x + (int)s->shown_w >= (int)mode.width &&
	       s->y + (int)s->shown_h >= (int)mode.height;
}

#define MAX_DRAWN 128

static void compose(void)
{
	struct surface *s, *order[MAX_DRAWN];
	int i, n = 0, from = 0;
	unsigned layer;

	/* bottom first: windows not in the z-order (yet), then the z-order
	 * up, a window's GDI pixels under its GL ones; past MAX_DRAWN
	 * (n > MAX_DRAWN) all of them, cleared first, as they come */
	for (s = surfaces; s; s = s->next)
		if (drawable(s) && z_index(s->hwnd) < 0 && n++ < MAX_DRAWN)
			order[n - 1] = s;
	for (i = (int)zorder_count - 1; i >= 0; i--)
		for (layer = WB_LAYER_GDI; layer <= WB_LAYER_GL; layer++)
			for (s = surfaces; s; s = s->next)
				if (s->hwnd == zorder[i] && s->layer == layer && drawable(s) && n++ < MAX_DRAWN)
					order[n - 1] = s;
	if (n > MAX_DRAWN) {
		memset(screen, 0, (size_t)mode.width * mode.height * 4);
		for (s = surfaces; s; s = s->next)
			if (drawable(s) && z_index(s->hwnd) < 0)
				blit(s);
		for (i = (int)zorder_count - 1; i >= 0; i--)
			for (layer = WB_LAYER_GDI; layer <= WB_LAYER_GL; layer++)
				for (s = surfaces; s; s = s->next)
					if (s->hwnd == zorder[i] && s->layer == layer && drawable(s))
						blit(s);
		if (gamma_on)
			apply_gamma();
		return;
	}
	/*
	 * What a surface over the whole screen hides is not drawn: a game's
	 * GL pixels over its window's GDI ones, the screen not cleared
	 * (bare_app_wine took 39 % of a core at 60 frames a second)
	 */
	for (i = n - 1; i >= 0; i--)
		if (covers_screen(order[i])) {
			from = i;
			break;
		}
	if (i < 0)
		memset(screen, 0, (size_t)mode.width * mode.height * 4);
	for (i = from; i < n; i++)
		blit(order[i]);
	if (gamma_on)
		apply_gamma();
}

/* Frame row y of the screen into scaled */
static void take_down_row(int y)
{
	const uint16_t *wy = ay.weight + (size_t)y * ay.taps;
	uint32_t *out = scaled + (size_t)y * dst_w;
	uint32_t w = mode.width;
	int x, k;
	uint32_t s;

	if (wy[0] == WEIGHT_ONE && ax.taps == 2 && w == (uint32_t)dst_w) {
		memcpy(out, shown_row(ay.first[y]), (size_t)w * 4);	/* 1:1 */
		return;
	}
	memset(line, 0, (size_t)w * 3 * sizeof(*line));
	for (k = 0; k < ay.taps && wy[k]; k++) {
		const uint32_t *r = shown_row(ay.first[y] + k);
		uint32_t f = wy[k], *l = line;

		for (s = 0; s < w; s++, l += 3) {
			uint32_t p = r[s];

			l[0] += to_linear[p & 0xff] * f;
			l[1] += to_linear[(p >> 8) & 0xff] * f;
			l[2] += to_linear[(p >> 16) & 0xff] * f;
		}
	}
	for (x = 0; x < dst_w; x++) {
		const uint16_t *wx = ax.weight + (size_t)x * ax.taps;
		const uint32_t *l = line + 3 * (size_t)ax.first[x];
		uint32_t b = 0, g = 0, r = 0;

		for (k = 0; k < ax.taps && wx[k]; k++, l += 3) {
			b += l[0] * wx[k];
			g += l[1] * wx[k];
			r += l[2] * wx[k];
		}
		out[x] = (uint32_t)to_srgb[r >> SRGB_SHIFT] << 16 | (uint32_t)to_srgb[g >> SRGB_SHIFT] << 8 |
			 to_srgb[b >> SRGB_SHIFT];
	}
}

/* The frame rows of the screen rows that changed since last time */
static void take_down(void)
{
	size_t row = (size_t)mode.width * 4;
	int y, k;

	for (y = 0; y < (int)shown_rows(&mode); y++) {
		const uint32_t *now = shown_row(y);
		uint32_t *was = last_screen + (size_t)y * mode.width;

		row_changed[y] = redo_all || memcmp(now, was, row);
		if (row_changed[y])
			memcpy(was, now, row);
	}
	for (y = 0; y < dst_h; y++) {
		const uint16_t *wy = ay.weight + (size_t)y * ay.taps;
		bool changed = false;

		for (k = 0; k < ay.taps && wy[k] && !changed; k++)
			changed = row_changed[ay.first[y] + k];
		if (changed)
			take_down_row(y);
	}
	redo_all = false;
}

/* The magnifier's part of the screen: at most the frame's size */
static void magnifier_size(int *w, int *h)
{
	if (cfg.zoom > 0) {
		*w = (int)zview.w;
		*h = (int)zview.h;
		return;
	}
	*w = (int)app.shm->width < (int)mode.width ? (int)app.shm->width : (int)mode.width;
	*h = (int)app.shm->height < (int)shown_rows(&mode) ? (int)app.shm->height : (int)shown_rows(&mode);
}

/* "zoom": where its view is drawn from, at whole screen pixels: at the
 * screen's own pixels (1.25 times the usual show of 800x600 on the GO
 * Ultra) every frame pixel is a screen pixel, never a blend of two; the
 * view moves on by a whole one at a time */
static void zoom_at(float *vx, float *vy)
{
	*vx = floorf(view_fx + 0.5f);
	*vy = floorf(view_fy + 0.5f);
}

/* "zoom": its view of the screen as it is shown now */
static void zoom_update(void)
{
	zoom_size(cfg.zoom, (int)mode.width, (int)shown_rows(&mode), (int)app.shm->width, (int)app.shm->height,
		  dst_w, dst_h, &zview);
}

/* The magnifier around the cursor: it moves only when the cursor would
 * leave it (centred on it when CENTRE) */
static void follow_cursor(bool centre)
{
	int w, h, cx = (int)cur_x, cy = (int)cur_y;

	if (cfg.zoom > 0) {
		/* the cursor kept out of the view's outer quarters: the view goes
		 * with it smoothly, to the sub-pixel */
		zoom_follow(&zview, (float)cx, (float)cy, (int)mode.width, (int)shown_rows(&mode), ZOOM_MARGIN, centre,
			    &view_fx, &view_fy);
		view_x = (int)view_fx;
		view_y = (int)view_fy;
		return;
	}
	magnifier_size(&w, &h);
	if (centre) {
		view_x = cx - w / 2;
		view_y = cy - h / 2;
	} else {
		if (cx < view_x)
			view_x = cx;
		else if (cx >= view_x + w)
			view_x = cx - w + 1;
		if (cy < view_y)
			view_y = cy;
		else if (cy >= view_y + h)
			view_y = cy - h + 1;
	}
	view_x = view_x < 0 ? 0 : view_x > (int)mode.width - w ? (int)mode.width - w : view_x;
	view_y = view_y < 0 ? 0 : view_y > (int)shown_rows(&mode) - h ? (int)shown_rows(&mode) - h : view_y;
}

/* A standard arrow, 12 x 19: '#' outline, '.' fill */
static const char *const arrow[] = {
	"#           ", "##          ", "#.#         ", "#..#        ", "#...#       ",
	"#....#      ", "#.....#     ", "#......#    ", "#.......#   ", "#........#  ",
	"#.........# ", "#..........#", "#......#####", "#...#..#    ", "#..# #..#   ",
	"#.#  #..#   ", "##    #..#  ", "      #..#  ", "       ##   ",
};

static inline uint32_t over(uint32_t under, uint32_t p)
{
	uint32_t a = p >> 24, b = 255 - a, out = 0;
	int sh;

	if (a == 255)
		return p & 0xffffff;
	for (sh = 0; sh <= 16; sh += 8)
		out |= ((((p >> sh) & 0xff) * a + ((under >> sh) & 0xff) * b + 127) / 255) << sh;
	return out;
}

/* The cursor over a w x h picture of stride bytes a row, at the picture's
 * own pixels (as sharp as its picture), its hotspot at (fx, fy) */
static void draw_cursor(uint8_t *pic, int pw, int ph, size_t stride, int fx, int fy)
{
	int x, y;
	int w = cursor_pic ? cursor_w : 12, h = cursor_pic ? cursor_h : 19;
	int x0 = fx - (cursor_pic ? cursor_hx : 0), y0 = fy - (cursor_pic ? cursor_hy : 0);

	for (y = 0; y < h; y++) {
		uint32_t *out;

		if (y0 + y < 0 || y0 + y >= ph)
			continue;
		out = (uint32_t *)(pic + (size_t)(y0 + y) * stride);
		for (x = 0; x < w; x++) {
			if (x0 + x < 0 || x0 + x >= pw)
				continue;
			if (cursor_pic) {
				uint32_t p = cursor_pic[(size_t)y * w + x];

				if (p >> 24)
					out[x0 + x] = over(out[x0 + x], p);
			} else if (arrow[y][x] != ' ') {
				out[x0 + x] = arrow[y][x] == '#' ? 0 : 0xffffff;
			}
		}
	}
}

/* Two pixels A, B (XRGB) blended, F/256 of B: two channels at a time */
static inline uint32_t blend(uint32_t a, uint32_t b, uint32_t f)
{
	uint32_t g = 256 - f;

	return ((((a & 0xff00ff) * g + (b & 0xff00ff) * f) >> 8) & 0xff00ff) |
	       ((((a & 0x00ff00) * g + (b & 0x00ff00) * f) >> 8) & 0x00ff00);
}

/*
 * "zoom": the magnifier's part of the screen up to the frame, each frame
 * pixel the screen at its centre, blended from the four pixels around it
 * (bilinear) or the nearest one ("zoom = Z nearest"). Only while the
 * magnifier is on; its view to the sub-pixel, so it glides.
 */
#define ZOOM_MAX_W 4096
static void put_zoomed(uint8_t *frame, int fw, int fh)
{
	static int xa[ZOOM_MAX_W], xb[ZOOM_MAX_W];
	static uint16_t xf[ZOOM_MAX_W];
	int y, x, ow = zview.out_w < ZOOM_MAX_W ? zview.out_w : ZOOM_MAX_W, rows = (int)shown_rows(&mode);
	float vx, vy;

	zoom_at(&vx, &vy);
	if (zview.sx == 1.0f && zview.sy == 1.0f) {
		/* the screen's own pixels: its rows as they are */
		for (y = 0; y < fh; y++) {
			uint32_t *out = (uint32_t *)(frame + (size_t)y * app.shm->stride);

			if (y < zview.out_y || y >= zview.out_y + zview.out_h) {
				memset(out, 0, (size_t)fw * 4);
				continue;
			}
			memset(out, 0, (size_t)zview.out_x * 4);
			memcpy(out + zview.out_x, shown_row((int)vy + y - zview.out_y) + (int)vx, (size_t)ow * 4);
			memset(out + zview.out_x + ow, 0, (size_t)(fw - zview.out_x - ow) * 4);
		}
		return;
	}
	for (x = 0; x < ow; x++) {
		int a, b, f;

		zoom_tap(vx, zview.sx, x, (int)mode.width, &a, &b, &f);
		if (cfg.zoom_nearest) {
			a = b = f >= 128 ? b : a;
			f = 0;
		}
		xa[x] = a;
		xb[x] = b;
		xf[x] = (uint16_t)f;
	}
	for (y = 0; y < fh; y++) {
		uint32_t *out = (uint32_t *)(frame + (size_t)y * app.shm->stride);
		const uint32_t *r0, *r1;
		int a, b, f;

		if (y < zview.out_y || y >= zview.out_y + zview.out_h) {
			memset(out, 0, (size_t)fw * 4);
			continue;
		}
		memset(out, 0, (size_t)zview.out_x * 4);
		memset(out + zview.out_x + ow, 0, (size_t)(fw - zview.out_x - ow) * 4);
		out += zview.out_x;
		zoom_tap(vy, zview.sy, y - zview.out_y, rows, &a, &b, &f);
		if (cfg.zoom_nearest) {
			r0 = shown_row(f >= 128 ? b : a);
			for (x = 0; x < ow; x++)
				out[x] = r0[xa[x]];
			continue;
		}
		r0 = shown_row(a);
		r1 = shown_row(b);
		for (x = 0; x < ow; x++) {
			uint32_t top = blend(r0[xa[x]], r0[xb[x]], xf[x]), bottom = blend(r1[xa[x]], r1[xb[x]], xf[x]);

			out[x] = blend(top, bottom, (uint32_t)f);
		}
	}
}

/* The frame: the screen taken down (or the magnifier's part of it at 1:1,
 * or at "zoom"), black around, the cursor over it */
static void put_frame(void)
{
	uint8_t *frame = game_link_frame(&app);
	int fw = (int)app.shm->width, fh = (int)app.shm->height, y, fx, fy;

	if (magnify && cfg.zoom > 0) {
		float vx, vy;

		put_zoomed(frame, fw, fh);
		zoom_at(&vx, &vy);
		zoom_to_frame(&zview, vx, vy, (int)cur_x, (int)cur_y, &fx, &fy);
	} else if (magnify) {
		int w, h, mx, my;

		magnifier_size(&w, &h);
		mx = (fw - w) / 2;
		my = (fh - h) / 2;
		for (y = 0; y < fh; y++) {
			uint32_t *out = (uint32_t *)(frame + (size_t)y * app.shm->stride);

			if (y < my || y >= my + h) {
				memset(out, 0, (size_t)fw * 4);
				continue;
			}
			memset(out, 0, (size_t)mx * 4);
			memcpy(out + mx, shown_row(view_y + y - my) + view_x, (size_t)w * 4);
			memset(out + mx + w, 0, (size_t)(fw - mx - w) * 4);
		}
		fx = mx + (int)cur_x - view_x;
		fy = my + (int)cur_y - view_y;
	} else {
		for (y = 0; y < fh; y++) {
			uint32_t *out = (uint32_t *)(frame + (size_t)y * app.shm->stride);

			if (y < dst_y || y >= dst_y + dst_h) {
				memset(out, 0, (size_t)fw * 4);
				continue;
			}
			memset(out, 0, (size_t)dst_x * 4);
			memcpy(out + dst_x, scaled + (size_t)(y - dst_y) * dst_w, (size_t)dst_w * 4);
			memset(out + dst_x + dst_w, 0, (size_t)(fw - dst_x - dst_w) * 4);
		}
		/* the frame pixel the cursor's screen pixel (its centre) lies in */
		fx = dst_x + (int)(((int)cur_x * 2 + 1) * (int64_t)dst_w / (2 * (int64_t)mode.width));
		fy = dst_y + (int)(((int)cur_y * 2 + 1) * (int64_t)dst_h / (2 * (int64_t)shown_rows(&mode)));
	}
	if (cursor_shown)
		draw_cursor(frame, fw, fh, app.shm->stride, fx, fy);
}

/*
 * bare_app's stream wants the screen as Windows has it (game_ipc.h) when
 * it is bigger than the frame: Pirates!' 800x600, not the 640x480 it is
 * taken down to. The whole screen, the magnifier on or not.
 */
static bool full_wanted(void)
{
	return screen && (mode.width > app.shm->width || shown_rows(&mode) > app.shm->height) &&
	       game_link_full_wanted(&app, mode.width, shown_rows(&mode));
}

static bool full_given;		/* with the last frame published */

static void put_full(void)
{
	uint32_t *full = game_link_full(&app);
	size_t stride = (size_t)app.shm->full_width * 4;
	int y;

	for (y = 0; y < (int)shown_rows(&mode); y++)
		memcpy((uint8_t *)full + (size_t)y * stride, shown_row(y), (size_t)mode.width * 4);
	if (cursor_shown)
		draw_cursor((uint8_t *)full, mode.width, shown_rows(&mode), stride, (int)cur_x, (int)cur_y);
	game_link_full_publish(&app, mode.width, shown_rows(&mode));
}

static uint64_t mono_ns(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

/*
 * When the next frame may go: TICK_NS after the last one. A frame is
 * published as soon as it may, not a tick after it came: a timer started
 * by each new frame published a game of 59 fps at 34, a frame waiting
 * 16.7 ms and the next one coming just after.
 */
static uint64_t next_publish;

static int publish(void)
{
	next_publish = mono_ns() + TICK_NS;
	compose();
	if (magnify && !view_detached)
		follow_cursor(false);
	else
		take_down();
	put_frame();
	full_given = full_wanted();
	if (full_given)
		put_full();
	dirty = false;
	return game_link_publish(&app);
}

/* ---- the Wine processes ------------------------------------------------------ */

static void client_send(struct client *c, const struct wb_msg *m)
{
	if (send(c->fd, m, sizeof(*m), MSG_DONTWAIT | MSG_NOSIGNAL) < 0 && errno != EPIPE)
		msg("pid %d: message %u lost: %s", (int)c->pid, m->type, strerror(errno));
}

static uint32_t frame_us;		/* the frame limit sent to the drivers */

static void send_config(struct client *c)
{
	struct wb_msg m = { .type = WB_CONFIG };

	m.config.mode_count = cfg.mode_count;
	memcpy(m.config.modes, cfg.modes, sizeof(cfg.modes));
	m.config.current = mode;
	m.config.frame_us = frame_us;
	client_send(c, &m);
}

/*
 * The frame limit bare_app gives the game (game_ipc.h): the game's frames
 * are made in its Wine processes, so their drivers wait in a GL swap, not
 * this program when it publishes (app.self_paced). Sent with the config
 * and again when it changes.
 */
static void frame_limit_follow(void)
{
	uint32_t us = atomic_load(&app.shm->frame_us);
	unsigned i;

	if (us == frame_us)
		return;
	frame_us = us;
	msg("frame limit %u us", us);
	for (i = 0; i < client_count; i++)
		if (!clients[i].pad)
			send_config(&clients[i]);
}

/* Input goes to wineserver through any process: the oldest one, usually
 * the desktop (explorer), which lives as long as Wine. Only one that has
 * said hello and got its config: a driver still waiting for that took a
 * mouse move for the answer (the GO Advance's stick, never quite at rest,
 * moved the mouse while explorer started) and Wine had no screen. */
static struct client *input_client(void)
{
	struct client *best = NULL;
	unsigned i;

	for (i = 0; i < client_count; i++)
		if (clients[i].hello && (!best || clients[i].serial < best->serial))
			best = &clients[i];
	return best;
}

/*
 * The gamepad of wine.ini's "stick = pad", "dpad = pad", "a = pad_a"...:
 * its state, sent to winebus.sys (WB_PAD_HELLO's connection) whenever it
 * changes. Wine makes it an Xbox 360 pad for DirectInput and XInput.
 */
static struct {
	int16_t axis[WB_PAD_AXES];
	uint16_t buttons;
	int8_t hat_x, hat_y;
} pad;
static bool pad_dir[4];		/* dpad = pad: the D-pad's directions held */

static void pad_send_to(struct client *c)
{
	struct wb_msg m = { .type = WB_INPUT_PAD };

	memcpy(m.pad.axis, pad.axis, sizeof(pad.axis));
	m.pad.buttons = pad.buttons;
	m.pad.hat_x = pad.hat_x;
	m.pad.hat_y = pad.hat_y;
	client_send(c, &m);
}

static void pad_send(void)
{
	unsigned i;

	for (i = 0; i < client_count; i++)
		if (clients[i].pad)
			pad_send_to(&clients[i]);
}

/* a stick's axis (-1..1) as the pad's */
static int16_t pad_axis(float v)
{
	v = v < -1 ? -1 : v > 1 ? 1 : v;
	return (int16_t)lrintf(v * 32767);
}

/* The cursor to x,y: may be past the screen's edge (see move_tick()) */
/*
 * edge_zone, for a game scrolling its map while the mouse is at the
 * screen's edge (Heroes III): the stick's cursor may go to the edge, but
 * the game's pointer stays edge_zone pixels in from it unless the stick
 * pushes that way, so the map scrolls only while the stick is pushed (a
 * real mouse goes to the edge as it is).
 */
static float axis[GP_AXIS_COUNT];
static bool dpad_dir[4];		/* dpad = mouse, scroll: held */
static bool real_mouse_used;		/* the cursor last moved by a real mouse */
static struct edge_back edge_held;	/* edge_back: where the game holds the cursor */
static bool input_seen;			/* bare_app's input or a command since the start */
static int pointer_x = -1, pointer_y = -1;	/* where the pointer was sent last */

static int edge_keep(int v, int size, float push)
{
	int z = cfg.edge_zone;

	if (v < z && !(push < -STICK_DEAD))
		return z;
	if (v > size - 1 - z && !(push > STICK_DEAD))
		return size - 1 - z;
	return v;
}

/* The pointer for the cursor: the cursor, edge_zone aside */
static void pointer_at(int *x, int *y)
{
	*x = (int)cur_x;
	*y = (int)cur_y;
	if (cfg.edge_zone <= 0 || real_mouse_used || (int)mode.width <= 2 * cfg.edge_zone ||
	    (int)shown_rows(&mode) <= 2 * cfg.edge_zone)
		return;
	*x = edge_keep(*x, mode.width, cfg.lstick == STICK_MOUSE ? axis[GP_AXIS_LX] : 0);
	*y = edge_keep(*y, shown_rows(&mode), cfg.lstick == STICK_MOUSE ? axis[GP_AXIS_LY] : 0);
}

static void send_mouse_at(int x, int y, uint32_t flags, int wheel)
{
	struct client *c = input_client();
	struct wb_msg m = { .type = WB_INPUT_MOUSE };

	if (!c)
		return;
	if (trace && (flags || wheel))
		msg("mouse %d,%d flags %#x wheel %d", x, y, flags, wheel);
	if (cfg.relative) {
		/* the buttons and the wheel where the game's pointer is: moves are
		 * move_cursor()'s */
		if (!flags && !wheel)
			return;
		m.mouse.flags = flags | WB_MOUSE_RELATIVE;
		if (wheel) {
			m.mouse.flags |= WB_MOUSE_WHEEL;
			m.mouse.wheel = wheel;
		}
		client_send(c, &m);
		return;
	}
	m.mouse.x = pointer_x = x;
	pointer_y = y;
	m.mouse.y = y + (int)shown_top(&mode);
	m.mouse.flags = flags | WB_MOUSE_MOVE;
	if (wheel) {
		m.mouse.flags |= WB_MOUSE_WHEEL;
		m.mouse.wheel = wheel;
	}
	client_send(c, &m);
}

/*
 * rstick = scroll, for a map scrolled by the mouse at the screen's edge
 * (Heroes III): pushed, the Windows pointer goes to that edge (a corner for
 * a diagonal) while the cursor drawn stays where it is; back at rest, the
 * pointer comes back to the cursor. -1, 0, 1 across and down: what the
 * pointer does and what the stick asks for (scroll_update()).
 */
static int scroll_dir[2], scroll_want[2];
static int scroll_push[2];		/* where the stick or D-pad pushes: -1, 0, 1 */
static int stick_push[2];		/* where the right stick is pushed (hysteresis) */

static void scroll_update(bool settle);
static void set_magnifier(bool on);
static void scroll_input(void);

static bool scrolling(void)
{
	return scroll_dir[0] || scroll_dir[1];
}

/* The pointer where the stick's scrolling wants it */
static void scroll_send(void)
{
	int x, y;

	pointer_at(&x, &y);
	x = scroll_dir[0] < 0 ? 0 : scroll_dir[0] > 0 ? (int)mode.width - 1 : x;
	y = scroll_dir[1] < 0 ? 0 : scroll_dir[1] > 0 ? (int)shown_rows(&mode) - 1 : y;

	if (trace)
		msg("scroll %d,%d: pointer at %d,%d", scroll_dir[0], scroll_dir[1], x, y);
	send_mouse_at(x, y, 0, 0);
}

static void send_mouse(uint32_t flags, int wheel)
{
	int x, y;

	pointer_at(&x, &y);
	send_mouse_at(x, y, flags, wheel);
	/* a click while scrolling: where the cursor is, then back to the edge */
	if (scrolling())
		scroll_send();
}

/* A key of the cursor block, which the numeric keypad has too */
static bool cursor_block(uint16_t vk)
{
	return (vk >= 0x21 && vk <= 0x28) || vk == 0x2d || vk == 0x2e;	/* PgUp..Down, Ins, Del */
}

/* vk may have VK_KEYPAD */
static void send_key(uint16_t vk, bool pressed)
{
	struct client *c = input_client();
	struct wb_msg m = { .type = WB_INPUT_KEY };
	bool extended = !(vk & VK_KEYPAD) && cfg.cursor_keys && cursor_block(vk);

	if (trace)
		msg("key %#x%s %s%s", vk & 0xff, extended ? " (cursor block)" : "",
		    pressed ? "down" : "up", c ? "" : " (no window)");
	if (!c)
		return;
	m.key.vk = vk & 0xff;
	m.key.pressed = pressed;
	m.key.flags = extended ? WB_KEY_EXTENDED : 0;
	client_send(c, &m);
}

static struct surface *find_surface(struct client *c, uint32_t id)
{
	struct surface *s;

	for (s = surfaces; s; s = s->next)
		if (s->client == c && s->id == id)
			return s;
	return NULL;
}

static void free_surface(struct surface *s)
{
	struct surface **p;

	for (p = &surfaces; *p; p = &(*p)->next)
		if (*p == s) {
			*p = s->next;
			break;
		}
	if (s->map)
		munmap(s->map, s->size);
	if (drawable(s))
		dirty = true;
	free(s);
}

static void new_surface(struct client *c, const struct wb_msg *m, int fd)
{
	struct surface *s = find_surface(c, m->surface.id);
	size_t size = (size_t)m->surface.width * m->surface.height * 4 * m->surface.buffers;
	void *map;

	if (s)
		free_surface(s);
	if (fd < 0 || !size || m->surface.buffers > 2) {
		msg("pid %d: bad surface %u", (int)c->pid, m->surface.id);
		return;
	}
	map = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED || !(s = calloc(1, sizeof(*s)))) {
		msg("pid %d: surface %u: %s", (int)c->pid, m->surface.id, strerror(errno));
		if (map != MAP_FAILED)
			munmap(map, size);
		return;
	}
	s->client = c;
	s->id = m->surface.id;
	s->width = m->surface.width;
	s->height = m->surface.height;
	s->buffers = m->surface.buffers;
	s->map = map;
	s->size = size;
	s->next = surfaces;
	surfaces = s;
}

/* WB_CURSOR: shown or not, its picture from FD (an arrow without one) */
static void set_cursor(const struct wb_msg *m, int fd)
{
	size_t size = (size_t)m->cursor.width * m->cursor.height * 4;
	void *map;

	free(cursor_pic);
	cursor_pic = NULL;
	if (fd >= 0 && m->cursor.width && m->cursor.height && m->cursor.width <= 256 &&
	    m->cursor.height <= 256) {
		if ((map = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0)) != MAP_FAILED) {
			if ((cursor_pic = malloc(size)))
				memcpy(cursor_pic, map, size);
			munmap(map, size);
			cursor_w = m->cursor.width;
			cursor_h = m->cursor.height;
			cursor_hx = m->cursor.hot_x;
			cursor_hy = m->cursor.hot_y;
		}
	}
	cursor_shown = m->cursor.visible && !cfg.no_cursor;
	dirty = true;
}

static void on_client_msg(struct client *c, const struct wb_msg *m, int fd)
{
	struct surface *s;

	switch (m->type) {
	case WB_HELLO:
		c->pid = m->hello.pid;
		if (m->hello.version != WB_PROTO_VERSION)
			msg("pid %d: protocol %u, ours %u", (int)c->pid, m->hello.version, WB_PROTO_VERSION);
		send_config(c);
		c->hello = true;
		break;
	case WB_PAD_HELLO:
		c->pid = m->hello.pid;
		c->pad = true;
		if (m->hello.version != WB_PROTO_VERSION)
			msg("pid %d: protocol %u, ours %u", (int)c->pid, m->hello.version, WB_PROTO_VERSION);
		if (trace)
			msg("pid %d: gamepad%s", (int)c->pid, cfg.pad ? "" : " (none in wine.ini)");
		if (cfg.pad)
			pad_send_to(c);
		break;
	case WB_SURFACE:
		new_surface(c, m, fd);
		break;
	case WB_SURFACE_DEL:
		if ((s = find_surface(c, m->surface_del.id)))
			free_surface(s);
		break;
	case WB_PLACE:
		if (!(s = find_surface(c, m->place.id)))
			break;
		if (drawable(s))
			dirty = true;
		s->hwnd = m->place.hwnd;
		s->x = m->place.x;
		s->y = m->place.y;
		s->shown_w = m->place.width < s->width ? m->place.width : s->width;
		s->shown_h = m->place.height < s->height ? m->place.height : s->height;
		s->visible = m->place.visible;
		s->layer = m->place.layer;
		s->placed = true;
		if (drawable(s))
			dirty = true;
		break;
	case WB_FLUSH:
		if (!(s = find_surface(c, m->flush.id)))
			break;
		s->buffer = m->flush.buffer < s->buffers ? m->flush.buffer : 0;
		s->flushed = true;
		if (drawable(s))
			dirty = true;
		break;
	case WB_ZORDER:
		zorder_count = m->zorder.count < 60 ? m->zorder.count : 60;
		memcpy(zorder, m->zorder.hwnd, zorder_count * sizeof(zorder[0]));
		dirty = true;
		break;
	case WB_MODE_SET: {
		struct wb_mode wm = { m->mode_set.width, m->mode_set.height };
		unsigned i;

		if (wm.width == mode.width && wm.height == mode.height)
			break;
		if (wm.width < 1 || wm.height < 1 || wm.width > 4096 || wm.height > 4096)
			break;
		set_mode(wm);
		for (i = 0; i < client_count; i++)
			if (&clients[i] != c)
				send_config(&clients[i]);
		break;
	}
	case WB_CURSOR:
		if (trace)
			msg("pid %d: cursor %s, %ux%u hotspot %d,%d", (int)c->pid,
			    m->cursor.visible ? "shown" : "hidden", m->cursor.width, m->cursor.height,
			    m->cursor.hot_x, m->cursor.hot_y);
		set_cursor(m, fd);
		break;
	case WB_CURSOR_POS:
		if (trace)
			msg("pid %d: cursor moved to %d,%d", (int)c->pid, m->cursor_pos.x, m->cursor_pos.y);
		{
			const int at[2] = { m->cursor_pos.x, m->cursor_pos.y - (int32_t)shown_top(&mode) },
				  n = cfg.relative && !real_mouse_used ? cfg.edge_back : 0;

			if (edge_held.n != n || edge_held.size[0] != (int)mode.width ||
			    edge_held.size[1] != (int)shown_rows(&mode))
				edge_back_init(&edge_held, n, (int)mode.width, (int)shown_rows(&mode));
			edge_back_put(&edge_held, at, mono_ns() / 1000000);
			if (trace && edge_back_holding(&edge_held))
				msg("edge_back: held %d,%d", edge_held.held[0], edge_held.held[1]);
		}
		cur_x = m->cursor_pos.x < 0 ? 0 : m->cursor_pos.x >= mode.width ? mode.width - 1 : m->cursor_pos.x;
		{
			int32_t y = m->cursor_pos.y - (int32_t)shown_top(&mode);

			cur_y = y < 0 ? 0 : y >= (int32_t)shown_rows(&mode) ? (int32_t)shown_rows(&mode) - 1 : y;
		}
		/* the cursor drawn moves; a frame waiting to go still goes (Wine's
		 * DirectInput puts its hidden cursor back in the middle after
		 * moves: "dirty = cursor_shown" dropped most frames of a game
		 * turned by the stick, Shade's 60 came out at 30 with gaps) */
		if (cursor_shown)
			dirty = true;
		break;
	case WB_GAMMA:
		if (trace)
			msg("pid %d: gamma ramp %u, 64 -> %u, 128 -> %u, 192 -> %u", (int)c->pid,
			    m->gamma.channel, m->gamma.ramp[64], m->gamma.ramp[128], m->gamma.ramp[192]);
		set_gamma(m->gamma.channel, m->gamma.ramp);
		break;
	default:
		msg("pid %d: message %u?", (int)c->pid, m->type);
		break;
	}
	if (fd >= 0)
		close(fd);
}

static void drop_client(unsigned i)
{
	struct client *c = &clients[i];
	struct surface *s, *next;

	for (s = surfaces; s; s = next) {
		next = s->next;
		if (s->client == c)
			free_surface(s);
	}
	close(c->fd);
	/* surfaces point at their client: those of the last one move with it */
	if (i != client_count - 1) {
		clients[i] = clients[client_count - 1];
		for (s = surfaces; s; s = s->next)
			if (s->client == &clients[client_count - 1])
				s->client = c;
	}
	client_count--;
}

/* false once the client has gone */
static bool read_client(unsigned i)
{
	struct client *c = &clients[i];
	char control[CMSG_SPACE(sizeof(int))];
	struct wb_msg m;
	struct iovec iov = { &m, sizeof(m) };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1,
			     .msg_control = control, .msg_controllen = sizeof(control) };
	struct cmsghdr *cm;
	ssize_t n;
	int fd = -1;

	n = recvmsg(c->fd, &mh, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return true;
	if (n <= 0) {
		drop_client(i);
		return false;
	}
	for (cm = CMSG_FIRSTHDR(&mh); cm; cm = CMSG_NXTHDR(&mh, cm))
		if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS)
			memcpy(&fd, CMSG_DATA(cm), sizeof(fd));
	if ((size_t)n < sizeof(m.type)) {
		if (fd >= 0)
			close(fd);
		return true;
	}
	on_client_msg(c, &m, fd);
	return true;
}

static void accept_client(int listen_fd)
{
	int fd = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);

	if (fd < 0)
		return;
	if (client_count == MAX_CLIENTS) {
		msg("too many Wine processes");
		close(fd);
		return;
	}
	clients[client_count++] = (struct client){ .fd = fd, .serial = client_serial++ };
}

/* run()'s serve_wine: the socket and the Wine processes, as the main loop does */
static int listen_sock = -1;

static void serve_clients(int timeout_ms)
{
	struct pollfd pfd[1 + MAX_CLIENTS];
	unsigned n = 0, i;

	pfd[n++] = (struct pollfd){ .fd = listen_sock, .events = POLLIN };
	for (i = 0; i < client_count; i++)
		pfd[n++] = (struct pollfd){ .fd = clients[i].fd, .events = POLLIN };
	if (poll(pfd, n, timeout_ms) <= 0)
		return;
	if (pfd[0].revents)
		accept_client(listen_sock);
	/* backwards: a dropped client is replaced by the last one */
	for (i = n - 1; i >= 1; i--)
		if (pfd[i].revents && i - 1 < client_count)
			while (read_client(i - 1) && poll(&(struct pollfd){ .fd = clients[i - 1].fd, .events = POLLIN }, 1, 0) > 0)
				;
}

/* ---- gamepad -> mouse and keyboard ----------------------------------------- */

static struct action held[GP_COUNT];	/* what a held button did */
static float wheel_acc;
static struct timespec last_move;

static void do_action(const struct action *a, bool pressed)
{
	int i;

	switch (a->kind) {
	case ACT_KEYS:
		if (pressed)
			for (i = 0; i < a->count; i++)
				send_key(a->vk[i], true);
		else
			for (i = a->count - 1; i >= 0; i--)
				send_key(a->vk[i], false);
		break;
	case ACT_MOUSE:
		send_mouse(pressed ? a->mouse : a->mouse << 1, 0);	/* *_UP follows *_DOWN */
		break;
	case ACT_WHEEL:
		if (pressed)
			send_mouse(0, a->wheel);
		break;
	case ACT_PAD:
		if (a->pad == PAD_LT || a->pad == PAD_RT)
			pad.axis[a->pad == PAD_LT ? WB_PAD_LT : WB_PAD_RT] = pressed ? 32767 : 0;
		else if (pressed)
			pad.buttons |= 1u << a->pad;
		else
			pad.buttons &= ~(1u << a->pad);
		pad_send();
		break;
	case ACT_MAGNIFY:
		if (pressed)
			set_magnifier(!magnify);
		break;
	}
}

static struct timespec started;	/* main() began */

static void set_magnifier(bool on);

/*
 * The magnifier of a "zoom" off when the game goes on after bare_app
 * stopped it (SIGCONT: minimised, the screen off) and when bare_app's quick
 * menu comes over it (GAME_MSG_MENU): the game comes back as usually
 * shown. The 1:1 one without "zoom" (Heroes III) stays as it was.
 */
static void magnifier_away(void)
{
	if (cfg.zoom > 0)
		set_magnifier(false);
}

/*
 * The magnifier on or off: on, around the cursor
 */
static void set_magnifier(bool on)
{
	if (on == magnify)
		return;
	magnify = on;
	view_detached = false;
	if (magnify && cfg.zoom > 0)
		zoom_update();
	if (magnify)
		follow_cursor(true);
	msg("magnifier %s", magnify ? "on" : "off");
	if (cfg.rstick == STICK_SCROLL) {
		/* the stick scrolls the map at once again, or first moves the magnifier */
		scroll_want[0] = magnify ? 0 : scroll_push[0];
		scroll_want[1] = magnify ? 0 : scroll_push[1];
		scroll_update(false);
	}
	dirty = true;
}

/*
 * "esc_delay = S": a button that sends Esc does nothing for S seconds
 * after the start. Games where Esc in the main menu quits at once (Fallout,
 * Shade) closed when the player skipped their videos by pressing B twice;
 * A skips them as well.
 */
static bool esc_held_back(const struct action *a)
{
	struct timespec now;
	int i;

	if (cfg.esc_delay_ms <= 0 || a->kind != ACT_KEYS)
		return false;
	clock_gettime(CLOCK_MONOTONIC, &now);
	if ((now.tv_sec - started.tv_sec) * 1000 + (now.tv_nsec - started.tv_nsec) / 1000000 >=
	    cfg.esc_delay_ms)
		return false;
	for (i = 0; i < a->count; i++)
		if (a->vk[i] == 0x1b)	/* VK_ESCAPE */
			return true;
	return false;
}

static void on_button(enum gp_button b, bool pressed, bool stick)
{
	if ((unsigned)b >= GP_COUNT)
		return;
	if (stick) {
		/* the stick as a D-pad: arrows (or stick_up...) only if asked for */
		if (cfg.lstick == STICK_ARROWS && b <= GP_RIGHT)
			do_action(&cfg.stick_dir[0][b], pressed);
		return;
	}
	if (b <= GP_RIGHT && cfg.dpad == STICK_PAD) {
		pad_dir[b] = pressed;
		pad.hat_x = (int8_t)(pad_dir[GP_RIGHT] - pad_dir[GP_LEFT]);
		pad.hat_y = (int8_t)(pad_dir[GP_DOWN] - pad_dir[GP_UP]);
		pad_send();
		return;
	}
	if (b <= GP_RIGHT && (cfg.dpad == STICK_MOUSE || cfg.dpad == STICK_SCROLL)) {
		dpad_dir[b] = pressed;
		if (cfg.dpad == STICK_SCROLL)
			scroll_input();
		return;
	}
	if (pressed) {
		if (held[b].kind != ACT_NONE)
			return;
		if (esc_held_back(&cfg.button[b])) {
			msg("Esc held back (esc_delay)");
			return;
		}
		held[b] = cfg.button[b];
		do_action(&held[b], true);
	} else {
		do_action(&held[b], false);
		held[b].kind = ACT_NONE;
	}
}

static float curve(float v)
{
	float a = fabsf(v);

	if (a < STICK_DEAD)
		return 0;
	a = (a - STICK_DEAD) / (1 - STICK_DEAD);
	return copysignf(a * a, v);
}

/*
 * The right stick as the numeric keypad: its 8 directions are the keys
 * around 5 (up 8, up-right 9, right 6 ...), held while the stick is out.
 * Pushed out beyond NUMPAD_PRESS a key goes down; it changes only once
 * the stick turns clearly into another direction, and goes up once the
 * stick has stayed below NUMPAD_RELEASE for NUMPAD_REST_MS (a lone ADC
 * sample near the center is no release), but not before NUMPAD_MIN_MS:
 * a quick flick lasts at least a frame of the game.
 */
#define NUMPAD_PRESS 0.5f
#define NUMPAD_RELEASE 0.35f
#define NUMPAD_TURN (0.3927f + 0.17f)	/* half a direction (22.5 degrees) + 10 */
#define NUMPAD_MIN_MS 60
#define NUMPAD_REST_MS 20

static struct {
	int dir;		/* 0 right, then clockwise on the screen; -1 none */
	bool release;		/* back at rest, the key still down (move_tick() ends it) */
	struct timespec since, rest;
} numpad = { .dir = -1 };

static long ms_since(const struct timespec *t)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - t->tv_sec) * 1000 + (now.tv_nsec - t->tv_nsec) / 1000000;
}

static void numpad_set(int dir)
{
	/* right, down-right, down, down-left, left, up-left, up, up-right */
	static const uint8_t digit[8] = { 6, 3, 2, 1, 4, 7, 8, 9 };

	numpad.release = false;
	if (dir == numpad.dir)
		return;
	if (numpad.dir >= 0)
		send_key(keypad_vk[digit[numpad.dir]] | VK_KEYPAD, false);
	if (dir >= 0) {
		send_key(keypad_vk[digit[dir]] | VK_KEYPAD, true);
		clock_gettime(CLOCK_MONOTONIC, &numpad.since);
	}
	numpad.dir = dir;
}

/* After the messages from bare_app: both axes of a move are in */
static void numpad_update(void)
{
	float x = axis[GP_AXIS_RX], y = axis[GP_AXIS_RY], r = hypotf(x, y), a = atan2f(y, x);
	int dir = ((int)lrintf(a / 0.7854f) % 8 + 8) % 8;

	if (cfg.rstick != STICK_NUMPAD)
		return;
	if (numpad.dir < 0) {
		if (r > NUMPAD_PRESS)
			numpad_set(dir);
	} else if (r < NUMPAD_RELEASE) {
		if (!numpad.release) {
			numpad.release = true;
			clock_gettime(CLOCK_MONOTONIC, &numpad.rest);
		}
	} else if (dir != numpad.dir) {
		float d = fabsf(remainderf(a - (float)numpad.dir * 0.7854f, 6.2832f));

		if (d > NUMPAD_TURN)
			numpad_set(dir);
		else
			numpad.release = false;
	} else {
		numpad.release = false;
	}
}

/*
 * The right stick as a camera turned by the arrow keys and zoomed by the
 * wheel (rstick = turn: Daemonica turns its camera with Left and Right).
 * Left and right hold that key for a share of the time as big as the push
 * (after curve()), so a light push turns slowly: the push is owed as key
 * time, the key goes down once TURN_SLICE / 2 is owed and up once it has
 * been down that much too long, so it stays down or up for about
 * TURN_SLICE at least (a game looks at the key once a frame). Full out it
 * stays down. Up and down are the wheel, as "wheel".
 */
#define TURN_SLICE 0.08f	/* seconds */

static struct {
	float owed;		/* seconds of the key down the push asks for */
	uint16_t key;		/* down now, 0 none */
} turn;

static void turn_tick(float dt)
{
	float x = curve(axis[GP_AXIS_RX]);
	uint16_t want = x < 0 ? 0x25 : x > 0 ? 0x27 : 0;	/* VK_LEFT, VK_RIGHT */

	if (turn.key && turn.key != want) {
		send_key(turn.key, false);
		turn.key = 0;
		turn.owed = 0;
	}
	if (!want) {
		turn.owed = 0;
		return;
	}
	turn.owed += fabsf(x) * dt;
	if (turn.key) {
		turn.owed -= dt;
		if (turn.owed <= -TURN_SLICE / 2) {
			send_key(turn.key, false);
			turn.key = 0;
			turn.owed = 0;
		}
	} else if (turn.owed >= TURN_SLICE / 2) {
		send_key(want, true);
		turn.key = want;
		turn.owed = 0;
	}
}

/*
 * The pointer to where the right stick asks (rstick = scroll): out to an
 * edge at once, back from one only once the stick has stayed back for
 * SCROLL_REST_MS (a lone ADC sample near the center is no release);
 * SETTLE from move_tick() to end such a wait.
 */
#define SCROLL_REST_MS 60

static bool scroll_waiting;		/* back from an edge, after the rest */
static struct timespec scroll_since;

static void scroll_update(bool settle)
{
	bool back = (scroll_dir[0] && !scroll_want[0]) || (scroll_dir[1] && !scroll_want[1]);

	if (scroll_want[0] == scroll_dir[0] && scroll_want[1] == scroll_dir[1]) {
		scroll_waiting = false;
		return;
	}
	if (back) {
		if (!scroll_waiting) {
			scroll_waiting = true;
			clock_gettime(CLOCK_MONOTONIC, &scroll_since);
		}
		if (!settle || ms_since(&scroll_since) < SCROLL_REST_MS)
			return;
	}
	scroll_waiting = false;
	scroll_dir[0] = scroll_want[0];
	scroll_dir[1] = scroll_want[1];
	scroll_send();
}

/* Where the right stick (rstick = scroll) or the D-pad (dpad = scroll) push:
 * the map scrolls, or with the magnifier on the magnifier moves (and the
 * map scrolls once it is at the screen's edge: magnifier_tick()) */
static void scroll_input(void)
{
	int d[2] = { 0, 0 }, i;

	if (cfg.dpad == STICK_SCROLL) {
		d[0] = dpad_dir[GP_RIGHT] - dpad_dir[GP_LEFT];
		d[1] = dpad_dir[GP_DOWN] - dpad_dir[GP_UP];
	}
	for (i = 0; i < 2; i++)
		scroll_push[i] = stick_push[i] ? stick_push[i] : d[i];
	if (!magnify) {
		scroll_want[0] = scroll_push[0];
		scroll_want[1] = scroll_push[1];
		scroll_update(false);
	} else if (!scroll_push[0] && !scroll_push[1]) {
		/* back at rest with the magnifier: no more scrolling either */
		scroll_want[0] = scroll_want[1] = 0;
		scroll_update(false);
	}
}

/*
 * The right stick (or the D-pad) with the magnifier on (scroll), as VCMI's
 * magnifier: it moves the magnifier over the screen and leaves the cursor
 * where it is; pushed on (past half way) where the magnifier is at the
 * screen's edge, the map scrolls that way. Once the cursor moves it comes
 * into the magnifier at the edge it was beyond (move_cursor()).
 */
#define MAGNIFIER_SPEED 900.0f	/* screen pixels a second, full out */
#define DPAD_MAGNIFIER 0.6f	/* the D-pad's share of it */


static void magnifier_tick(float dt)
{
	float v[2] = { 0, 0 }, *f[2] = { &view_fx, &view_fy };
	int *view[2] = { &view_x, &view_y }, max[2], w, h, i;

	if (cfg.rstick == STICK_SCROLL) {
		v[0] = curve(axis[GP_AXIS_RX]);
		v[1] = curve(axis[GP_AXIS_RY]);
	}
	if (cfg.dpad == STICK_SCROLL) {
		if (!v[0])
			v[0] = (dpad_dir[GP_RIGHT] - dpad_dir[GP_LEFT]) * DPAD_MAGNIFIER;
		if (!v[1])
			v[1] = (dpad_dir[GP_DOWN] - dpad_dir[GP_UP]) * DPAD_MAGNIFIER;
	}
	magnifier_size(&w, &h);
	max[0] = (int)mode.width - w;
	max[1] = (int)shown_rows(&mode) - h;
	if (!view_detached && cfg.zoom <= 0) {
		view_fx = view_x;
		view_fy = view_y;
	}
	for (i = 0; i < 2; i++) {
		float n = *f[i] + v[i] * MAGNIFIER_SPEED * dt;

		n = n < 0 ? 0 : n > max[i] ? max[i] : n;
		scroll_want[i] = 0;
		if (n != *f[i]) {
			*f[i] = n;
			*view[i] = (int)lrintf(n);
			view_detached = true;
			dirty = true;
		} else if (v[i]) {
			scroll_want[i] = scroll_push[i];	/* at the screen's edge */
		}
	}
	scroll_update(true);
}

/*
 * A ctl move of a relative mouse (ctl_cursor()): its steps go one a tick
 * (ctl_move_tick()), the main loop running on between them. Slept through
 * in one go, no frame went out for a second or two and a game waiting for
 * one took all the steps in one frame: Call of Duty 2's menu pointer, all
 * of the push past the corner and the move back added up, stayed in the
 * corner. The ctl lines after it wait for its end.
 */
static struct ctl_move {
	bool on;
	int phase;		/* 0 past the top left corner, 1 to the point */
	int32_t dx, dy;		/* left of this phase */
	int32_t x, y;		/* the point */
	uint64_t next_ns;	/* the next step */
} ctl_move;

static bool moving(void)
{
	if (numpad.release || turn.key || scroll_waiting || ctl_move.on)
		return true;
	if (edge_back_holding(&edge_held))
		return true;	/* move_tick() lets it go once the stick does */
	if (cfg.rstick == STICK_SCROLL && magnify && (curve(axis[GP_AXIS_RX]) || curve(axis[GP_AXIS_RY])))
		return true;
	if (cfg.dpad == STICK_SCROLL && magnify && (dpad_dir[0] || dpad_dir[1] || dpad_dir[2] || dpad_dir[3]))
		return true;
	return (cfg.lstick == STICK_MOUSE && (curve(axis[GP_AXIS_LX]) || curve(axis[GP_AXIS_LY]))) ||
	       (cfg.rstick == STICK_MOUSE && (curve(axis[GP_AXIS_RX]) || curve(axis[GP_AXIS_RY]))) ||
	       ((cfg.rstick == STICK_WHEEL || cfg.rstick == STICK_TURN) && curve(axis[GP_AXIS_RY])) ||
	       (cfg.rstick == STICK_TURN && curve(axis[GP_AXIS_RX])) ||
	       (cfg.dpad == STICK_MOUSE && (dpad_dir[0] || dpad_dir[1] || dpad_dir[2] || dpad_dir[3]));
}

/* The cursor to nx, ny (the sticks, a mouse): clamped to the screen */
static void move_cursor(float nx, float ny)
{
	static float past_x, past_y;	/* pushed on past the screen's edge */
	int ox, oy, px, py;

	if (magnify && view_detached) {
		/* the magnifier was moved off the cursor: the cursor comes in at the
		 * edge it was beyond, the magnifier stays */
		int w, h;
		float cx, cy;

		magnifier_size(&w, &h);
		cx = cur_x < view_x ? view_x : cur_x > view_x + w - 1 ? view_x + w - 1 : cur_x;
		cy = cur_y < view_y ? view_y : cur_y > view_y + h - 1 ? view_y + h - 1 : cur_y;
		nx += cx - cur_x;
		ny += cy - cur_y;
		cur_x = cx;
		cur_y = cy;
		view_detached = false;
		if (!scrolling()) {
			int x, y;

			pointer_at(&x, &y);
			send_mouse_at(x, y, 0, 0);
		}
		dirty = true;
	}
	ox = (int)cur_x;
	oy = (int)cur_y;

	if (cfg.relative) {
		/*
		 * mouse = relative: the move itself, whole pixels, the rest kept
		 * for the next one, and not stopped at the screen's edge. Prince
		 * of Persia reads the mouse by DirectInput (raw input) while Wine
		 * holds its cursor in one place: a place sent was a move from
		 * there, the same move again with every later one, a click with
		 * it (its pointer, the dagger, jumped off a button when clicked).
		 */
		static float rel_x, rel_y;
		struct client *c = input_client();
		struct wb_msg m = { .type = WB_INPUT_MOUSE };

		rel_x += nx - cur_x;
		rel_y += ny - cur_y;
		cur_x = nx < 0 ? 0 : nx > mode.width - 1 ? mode.width - 1 : nx;
		cur_y = ny < 0 ? 0 : ny > shown_rows(&mode) - 1 ? shown_rows(&mode) - 1 : ny;
		m.mouse.x = (int32_t)rel_x;
		m.mouse.y = (int32_t)rel_y;
		if (c && (m.mouse.x || m.mouse.y)) {
			rel_x -= m.mouse.x;
			rel_y -= m.mouse.y;
			m.mouse.flags = WB_MOUSE_MOVE | WB_MOUSE_RELATIVE;
			client_send(c, &m);
			edge_back_sent(&edge_held, m.mouse.x, m.mouse.y);
		}
		if (((int)cur_x != ox || (int)cur_y != oy) && (cursor_shown || magnify))
			dirty = true;
		return;
	}
	cur_x = nx < 0 ? 0 : nx > mode.width - 1 ? mode.width - 1 : nx;
	cur_y = ny < 0 ? 0 : ny > shown_rows(&mode) - 1 ? shown_rows(&mode) - 1 : ny;
	/*
	 * Pushed on at the edge, the cursor goes to a point past it: Wine
	 * keeps its own cursor in, but the move still reaches raw input. A
	 * game reading the mouse by DirectInput moves its own cursor by those
	 * moves only, and it is often not where this one is (Wine clips the
	 * cursor of an exclusive DirectInput mouse to the window instead of
	 * centring it): without this, its cursor stopped short of the
	 * screen's edge once this one got there first.
	 */
	if (scrolling()) {
		/* the pointer stays at the edge; the cursor drawn moves */
		past_x = past_y = 0;
		if ((int)cur_x != ox || (int)cur_y != oy)
			dirty = true;
		return;
	}
	past_x = nx != cur_x ? past_x + (nx - cur_x) : 0;
	past_y = ny != cur_y ? past_y + (ny - cur_y) : 0;
	px = (int)past_x;
	py = (int)past_y;
	if ((int)cur_x != ox || (int)cur_y != oy || px || py) {
		if (cfg.edge_zone > 0) {
			int x, y;

			pointer_at(&x, &y);
			send_mouse_at(x, y, 0, 0);
		} else {
			send_mouse_at((int)cur_x + px, (int)cur_y + py, 0, 0);
		}
		past_x -= px;
		past_y -= py;
		if (cursor_shown || magnify)
			dirty = true;
	}
}

/* ---- a USB keyboard and mouse (GAME_MSG_KEY, GAME_MSG_MOUSE_*) ---------- */

/*
 * Linux key code -> Windows virtual key and PC scan code (set 1) of a US
 * keyboard. Below 89 the scan code is the key code itself; the rest are
 * the E0 keys. Shift, Ctrl, Alt are the generic VKs, as Windows reports
 * them, the scan code tells left from right.
 */
static const struct { uint8_t vk, scan; bool ext; } linux_keys[128] = {
	[1] = { 0x1b, 1 }, [2] = { '1', 2 }, [3] = { '2', 3 }, [4] = { '3', 4 }, [5] = { '4', 5 },
	[6] = { '5', 6 }, [7] = { '6', 7 }, [8] = { '7', 8 }, [9] = { '8', 9 }, [10] = { '9', 10 },
	[11] = { '0', 11 }, [12] = { 0xbd, 12 }, [13] = { 0xbb, 13 }, [14] = { 0x08, 14 },
	[15] = { 0x09, 15 }, [16] = { 'Q', 16 }, [17] = { 'W', 17 }, [18] = { 'E', 18 },
	[19] = { 'R', 19 }, [20] = { 'T', 20 }, [21] = { 'Y', 21 }, [22] = { 'U', 22 },
	[23] = { 'I', 23 }, [24] = { 'O', 24 }, [25] = { 'P', 25 }, [26] = { 0xdb, 26 },
	[27] = { 0xdd, 27 }, [28] = { 0x0d, 28 }, [29] = { 0x11, 29 }, [30] = { 'A', 30 },
	[31] = { 'S', 31 }, [32] = { 'D', 32 }, [33] = { 'F', 33 }, [34] = { 'G', 34 },
	[35] = { 'H', 35 }, [36] = { 'J', 36 }, [37] = { 'K', 37 }, [38] = { 'L', 38 },
	[39] = { 0xba, 39 }, [40] = { 0xde, 40 }, [41] = { 0xc0, 41 }, [42] = { 0x10, 42 },
	[43] = { 0xdc, 43 }, [44] = { 'Z', 44 }, [45] = { 'X', 45 }, [46] = { 'C', 46 },
	[47] = { 'V', 47 }, [48] = { 'B', 48 }, [49] = { 'N', 49 }, [50] = { 'M', 50 },
	[51] = { 0xbc, 51 }, [52] = { 0xbe, 52 }, [53] = { 0xbf, 53 }, [54] = { 0x10, 54 },
	[55] = { 0x6a, 55 }, [56] = { 0x12, 56 }, [57] = { 0x20, 57 }, [58] = { 0x14, 58 },
	[59] = { 0x70, 59 }, [60] = { 0x71, 60 }, [61] = { 0x72, 61 }, [62] = { 0x73, 62 },
	[63] = { 0x74, 63 }, [64] = { 0x75, 64 }, [65] = { 0x76, 65 }, [66] = { 0x77, 66 },
	[67] = { 0x78, 67 }, [68] = { 0x79, 68 }, [69] = { 0x90, 69 }, [70] = { 0x91, 70 },
	/* the keypad as with NumLock on */
	[71] = { 0x67, 71 }, [72] = { 0x68, 72 }, [73] = { 0x69, 73 }, [74] = { 0x6d, 74 },
	[75] = { 0x64, 75 }, [76] = { 0x65, 76 }, [77] = { 0x66, 77 }, [78] = { 0x6b, 78 },
	[79] = { 0x61, 79 }, [80] = { 0x62, 80 }, [81] = { 0x63, 81 }, [82] = { 0x60, 82 },
	[83] = { 0x6e, 83 }, [86] = { 0xe2, 86 }, [87] = { 0x7a, 87 }, [88] = { 0x7b, 88 },
	[96] = { 0x0d, 0x1c, true }, [97] = { 0x11, 0x1d, true }, [98] = { 0x6f, 0x35, true },
	[99] = { 0x2c, 0x37, true }, [100] = { 0x12, 0x38, true }, [102] = { 0x24, 0x47, true },
	[103] = { 0x26, 0x48, true }, [104] = { 0x21, 0x49, true }, [105] = { 0x25, 0x4b, true },
	[106] = { 0x27, 0x4d, true }, [107] = { 0x23, 0x4f, true }, [108] = { 0x28, 0x50, true },
	[109] = { 0x22, 0x51, true }, [110] = { 0x2d, 0x52, true }, [111] = { 0x2e, 0x53, true },
	[119] = { 0x13, 0x45 }, [125] = { 0x5b, 0x5b, true }, [126] = { 0x5c, 0x5c, true },
	[127] = { 0x5d, 0x5d, true },
};

static void on_real_key(int code, bool pressed)
{
	struct client *c = input_client();
	struct wb_msg m = { .type = WB_INPUT_KEY };

	if (code <= 0 || code >= 128 || !linux_keys[code].vk) {
		if (trace)
			msg("keyboard: key %d not known", code);
		return;
	}
	if (trace)
		msg("keyboard: key %d -> vk %#x scan %#x%s %s", code, linux_keys[code].vk,
		    linux_keys[code].scan, linux_keys[code].ext ? " E0" : "", pressed ? "down" : "up");
	if (!c)
		return;
	m.key.vk = (uint16_t)(linux_keys[code].vk << 8 | linux_keys[code].scan);
	m.key.pressed = pressed;
	m.key.flags = WB_KEY_SCANCODE | (linux_keys[code].ext ? WB_KEY_EXTENDED : 0);
	client_send(c, &m);
}

static void on_real_mouse_button(int button, bool pressed)
{
	static const uint32_t down[3] = { WB_MOUSE_LEFT_DOWN, WB_MOUSE_RIGHT_DOWN, WB_MOUSE_MIDDLE_DOWN };

	if (button < 0 || button > 2)
		return;
	send_mouse(pressed ? down[button] : down[button] << 1, 0);	/* *_UP follows *_DOWN */
}

/* moves of a message batch, sent once it is read (read_app()) */
static int mouse_dx, mouse_dy;

static void on_real_mouse_move(int what, int value)
{
	real_mouse_used = true;
	edge_back_forget(&edge_held);
	if (what == GAME_MOUSE_X)
		mouse_dx += value;
	else if (what == GAME_MOUSE_Y)
		mouse_dy += value;
	else if (what == GAME_MOUSE_WHEEL && value)
		send_mouse(0, value);
}

static void real_mouse_flush(void)
{
	if (!mouse_dx && !mouse_dy)
		return;
	move_cursor(cur_x + mouse_dx * cfg.mouse_speed, cur_y + mouse_dy * cfg.mouse_speed);
	mouse_dx = mouse_dy = 0;
}

/* cursor = corner: the Windows cursor kept in the screen's bottom-right
 * corner, where a game that draws its own pointer at the mouse shows
 * nothing of it (Cold Fear's menus, played by the D-pad). Put back there
 * half a second after anything else moved it; a USB mouse or the control
 * FIFO's moves keep it where they put it. */
static void park_tick(void)
{
	static struct timespec last;
	const int x = (int)mode.width - 1, y = (int)shown_rows(&mode) - 1;

	if (!cfg.park_cursor || real_mouse_used || ctl_move.on || !input_client())
		return;
	if ((int)cur_x == x && (int)cur_y == y && pointer_x == x && pointer_y == y)
		return;
	if (last.tv_sec && ms_since(&last) < 500)
		return;
	clock_gettime(CLOCK_MONOTONIC, &last);
	cur_x = (float)x;
	cur_y = (float)y;
	send_mouse_at(x, y, 0, 0);
}

/*
 * edge_back: a cursor the game holds past an edge (edge_held, from its
 * SetCursorPos) goes back in once the inputs moving it, VX and VY now, no
 * longer push it there: one move, right after the game's next put, see
 * edge_back.h
 */
static void edge_back_tick_send(float vx, float vy)
{
	const float push[2] = { vx, vy };
	struct client *c = input_client();
	struct wb_msg m = { .type = WB_INPUT_MOUSE };
	int move[2];

	if (!c || !cfg.relative || real_mouse_used || !edge_back_tick(&edge_held, push, mono_ns() / 1000000, move))
		return;
	if (trace)
		msg("edge_back: back by %d,%d", move[0], move[1]);
	m.mouse.flags = WB_MOUSE_MOVE | WB_MOUSE_RELATIVE;
	m.mouse.x = move[0];
	m.mouse.y = move[1];
	client_send(c, &m);
	cur_x += (float)move[0];
	cur_y += (float)move[1];
	cur_x = cur_x < 0 ? 0 : cur_x > mode.width - 1 ? mode.width - 1 : cur_x;
	cur_y = cur_y < 0 ? 0 : cur_y > shown_rows(&mode) - 1 ? shown_rows(&mode) - 1 : cur_y;
	if (cursor_shown || magnify)
		dirty = true;
}

/* The cursor and the wheel follow the sticks, once a tick */
static void move_tick(void)
{
	struct timespec now;
	float dt, vx = 0, vy = 0, speed;

	clock_gettime(CLOCK_MONOTONIC, &now);
	dt = (now.tv_sec - last_move.tv_sec) + (now.tv_nsec - last_move.tv_nsec) * 1e-9f;
	last_move = now;
	if (dt > 0.05f)
		dt = 0.05f;	/* after a pause */
	park_tick();
	if (numpad.release && ms_since(&numpad.since) >= NUMPAD_MIN_MS &&
	    ms_since(&numpad.rest) >= NUMPAD_REST_MS)
		numpad_set(-1);
	if (magnify && (cfg.rstick == STICK_SCROLL || cfg.dpad == STICK_SCROLL))
		magnifier_tick(dt);
	else if (scroll_waiting)
		scroll_update(true);
	if (cfg.lstick == STICK_MOUSE) {
		vx += curve(axis[GP_AXIS_LX]);
		vy += curve(axis[GP_AXIS_LY]);
	}
	if (cfg.rstick == STICK_MOUSE) {
		vx += curve(axis[GP_AXIS_RX]) * 0.3f;	/* the fine one */
		vy += curve(axis[GP_AXIS_RY]) * 0.3f;
	}
	if (cfg.dpad == STICK_MOUSE) {
		vx += (dpad_dir[GP_RIGHT] - dpad_dir[GP_LEFT]) * 0.25f;
		vy += (dpad_dir[GP_DOWN] - dpad_dir[GP_UP]) * 0.25f;
	}
	edge_back_tick_send(vx, vy);
	if (!moving())
		return;
	speed = cfg.cursor_speed * mode.width;
	if (vx || vy)
		move_cursor(cur_x + vx * speed * dt, cur_y + vy * speed * dt);
	if (cfg.rstick == STICK_TURN)
		turn_tick(dt);
	if (cfg.rstick == STICK_WHEEL || cfg.rstick == STICK_TURN) {
		int steps;

		wheel_acc -= curve(axis[GP_AXIS_RY]) * 8 * dt;	/* up = away = + */
		steps = (int)wheel_acc;
		if (steps) {
			wheel_acc -= steps;
			send_mouse(0, steps);
		}
	}
}

static void on_axis(enum gp_axis a, int value)
{
	if ((unsigned)a >= GP_AXIS_COUNT)
		return;
	if (!moving())
		clock_gettime(CLOCK_MONOTONIC, &last_move);
	axis[a] = (float)value / GAME_AXIS_MAX;
	if ((cfg.lstick == STICK_PAD && (a == GP_AXIS_LX || a == GP_AXIS_LY)) ||
	    (cfg.rstick == STICK_PAD && (a == GP_AXIS_RX || a == GP_AXIS_RY))) {
		static const enum wb_pad_axis to[GP_AXIS_COUNT] = {
			[GP_AXIS_LX] = WB_PAD_LX, [GP_AXIS_LY] = WB_PAD_LY,
			[GP_AXIS_RX] = WB_PAD_RX, [GP_AXIS_RY] = WB_PAD_RY,
		};
		int16_t v = pad_axis(axis[a]);

		if (v != pad.axis[to[a]]) {
			pad.axis[to[a]] = v;
			pad_send();
		}
	}
	if (cfg.rstick == STICK_SCROLL && (a == GP_AXIS_RX || a == GP_AXIS_RY)) {
		int i = a == GP_AXIS_RX ? 0 : 1, d = stick_push[i];
		float v = axis[a];

		/* out past half way, back in below 0.35 */
		if (!d || d * v < 0.35f)
			d = v < -0.5f ? -1 : v > 0.5f ? 1 : 0;
		stick_push[i] = d;
		scroll_input();
	}
	if (cfg.edge_zone > 0 && (a == GP_AXIS_LX || a == GP_AXIS_LY)) {
		int x, y;

		if (fabsf(axis[a]) > STICK_DEAD)
			real_mouse_used = false;
		/* pushed to the edge or let go there: the pointer to it or off it */
		pointer_at(&x, &y);
		if (!scrolling() && (x != pointer_x || y != pointer_y))
			send_mouse_at(x, y, 0, 0);
	}
	if (cfg.rstick == STICK_ARROWS && (a == GP_AXIS_RX || a == GP_AXIS_RY)) {
		/* a direction held while the stick is out: rstick_up... (the arrows) */
		static bool out[4];
		float v = axis[a];
		int neg = a == GP_AXIS_RX ? 2 : 0, pos = neg + 1;
		bool n = v < -0.5f, p = v > 0.5f;

		if (n != out[neg])
			do_action(&cfg.stick_dir[1][neg], out[neg] = n);
		if (p != out[pos])
			do_action(&cfg.stick_dir[1][pos], out[pos] = p);
	}
}

/* false once bare_app is gone */
static bool read_app(void)
{
	struct game_msg m;
	int n;

	for (;;) {
		n = game_link_recv(&m);
		if (n < 0)
			return false;
		if (n == 0) {
			numpad_update();
			real_mouse_flush();
			return true;
		}
		input_seen = true;
		if (m.type == GAME_MSG_BUTTON)
			on_button(m.code, m.pressed, m.flags & GAME_BTN_STICK);
		else if (m.type == GAME_MSG_AXIS)
			on_axis(m.code, m.value);
		else if (m.type == GAME_MSG_KEY)
			on_real_key(m.value, m.pressed);
		else if (m.type == GAME_MSG_MOUSE_BUTTON)
			on_real_mouse_button(m.code, m.pressed);
		else if (m.type == GAME_MSG_MOUSE_MOVE)
			on_real_mouse_move(m.code, m.value);
		else if (m.type == GAME_MSG_MENU)
			magnifier_away();	/* bare_app's quick menu over the game */
	}
}

/* ---- commands (tests and tools) --------------------------------------------- */

/*
 * CTL_PATH, a FIFO of command lines for tests and tools, the SDK's scripts
 * over ssh among them (Windows games' own cursors are hard to steer by the
 * stick from outside):
 *   move X Y        the cursor to X,Y of the Windows screen
 *   fmove X Y       the cursor to the pixel X,Y of bare_app's frame, as a
 *                   screenshot of the device shows it (the magnifier's
 *                   while it is on)
 *   click [right]   a click where the cursor is (pressed for 0.1 s)
 *   key NAME        a key or button as wine.ini's [keys] names it (enter,
 *                   esc, f1, ctrl+s, lbutton, magnify...), pressed for 0.1 s
 *   zoom Z [nearest|linear]  the magnifier's zoom as wine.ini's "zoom" (1:1
 *                   for 0), at once if it is on: one document seen at
 *                   several, to choose a game's
 */
#define CTL_PATH "/tmp/bare_app_wine.ctl"
#define CTL_PRESS_US 100000
#define CTL_STEP 16		/* ctl_cursor()'s steps of a relative mouse, pixels */
#define CTL_STEP_US 8000

static int ctl_fd = -1;
static char ctl_buf[256];
static size_t ctl_len;

static void ctl_open(void)
{
	unlink(CTL_PATH);
	if (mkfifo(CTL_PATH, 0600) < 0) {
		msg("%s: %s", CTL_PATH, strerror(errno));
		return;
	}
	/* read and write: no end of file when a writer closes it */
	ctl_fd = open(CTL_PATH, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (ctl_fd < 0)
		msg("%s: %s", CTL_PATH, strerror(errno));
}

static void ctl_close(void)
{
	if (ctl_fd >= 0) {
		close(ctl_fd);
		unlink(CTL_PATH);
	}
	ctl_fd = -1;
}

/* The cursor to x,y of the rows shown, the pointer after it */
static void ctl_cursor(long x, long y)
{
	long rows = (long)shown_rows(&mode);
	int px, py;

	cur_x = (float)(x < 0 ? 0 : x >= (long)mode.width ? (long)mode.width - 1 : x);
	cur_y = (float)(y < 0 ? 0 : y >= rows ? rows - 1 : y);
	if (cfg.relative) {
		/*
		 * mouse = relative: the game's pointer is its own, moved by
		 * moves only. Pushed far past the top left corner first (the
		 * game keeps it in the screen), then moved to the point: there
		 * where the game takes a move's pixels as its own (Fallout 2,
		 * Prince of Persia's menus). In steps of CTL_STEP, a few
		 * milliseconds apart (ctl_move_tick()): some games cut a bigger
		 * move of one poll short (Shade's menu).
		 */
		ctl_move = (struct ctl_move){
			.on = true,
			.dx = -2 * (int32_t)mode.width, .dy = -2 * (int32_t)rows,
			.x = (int32_t)cur_x, .y = (int32_t)cur_y,
			.next_ns = mono_ns(),
		};
		return;
	}
	pointer_at(&px, &py);
	send_mouse_at(px, py, 0, 0);
	dirty = true;
}

static void ctl_line(char *line)
{
	char cmd[16], arg[64];
	long x, y;
	int n = sscanf(line, "%15s %ld %ld", cmd, &x, &y);

	if (n < 1)
		return;
	input_seen = true;
	if (!strcmp(cmd, "move") && n == 3) {
		ctl_cursor(x, y - (long)shown_top(&mode));
	} else if (!strcmp(cmd, "fmove") && n == 3 && dst_w > 0 && dst_h > 0 && magnify) {
		/* the screen's pixel the magnifier shows there */
		int sx, sy, w, h;

		if (cfg.zoom > 0) {
			float vx, vy;

			zoom_at(&vx, &vy);
			zoom_to_screen(&zview, vx, vy, (int)x, (int)y, (int)mode.width, (int)shown_rows(&mode), &sx,
				       &sy);
		} else {
			magnifier_size(&w, &h);
			sx = view_x + (int)x - ((int)app.shm->width - w) / 2;
			sy = view_y + (int)y - ((int)app.shm->height - h) / 2;
		}
		ctl_cursor(sx, sy);
	} else if (!strcmp(cmd, "fmove") && n == 3 && dst_w > 0 && dst_h > 0) {
		ctl_cursor((x - dst_x) * (long)mode.width / dst_w,
			   (y - dst_y) * (long)shown_rows(&mode) / dst_h);
	} else if (!strcmp(cmd, "click")) {
		struct action a = { 0 };

		parse_action(sscanf(line, "%*s %63s", arg) == 1 && !strcmp(arg, "right") ? "rbutton" : "lbutton", &a);
		do_action(&a, true);
		usleep(CTL_PRESS_US);	/* a game polling its input sees it down */
		do_action(&a, false);
	} else if (!strcmp(cmd, "zoom") && sscanf(line, "%*s %63s", arg) == 1) {
		char how[16] = "";

		cfg.zoom = strncmp(arg, "1:1", 3) ? strtof(arg, NULL) : 0;
		cfg.zoom = cfg.zoom < 1 ? 0 : cfg.zoom > 8 ? 8 : cfg.zoom;
		cfg.zoom_nearest = sscanf(line, "%*s %*s %15s", how) == 1 && !strcmp(how, "nearest");
		msg("ctl: zoom %g%s", cfg.zoom, cfg.zoom_nearest ? " nearest" : "");
		if (magnify) {
			view_detached = false;
			if (cfg.zoom > 0)
				zoom_update();
			follow_cursor(true);
			dirty = true;
		}
	} else if (!strcmp(cmd, "key") && sscanf(line, "%*s %63s", arg) == 1) {
		struct action a = { 0 };

		if (parse_action(arg, &a) < 0) {
			msg("ctl: key %s?", arg);
			return;
		}
		do_action(&a, true);
		usleep(CTL_PRESS_US);
		do_action(&a, false);
	} else {
		msg("ctl: %s?", line);
	}
}

/* The lines read, until one starts a move that takes a while */
static void ctl_lines(void)
{
	char *nl;

	while (!ctl_move.on && (nl = strchr(ctl_buf, '\n'))) {
		*nl = '\0';
		ctl_line(ctl_buf);
		ctl_len -= (size_t)(nl + 1 - ctl_buf);
		memmove(ctl_buf, nl + 1, ctl_len + 1);
	}
}

/* Not while a move goes on: the FIFO keeps the lines after it */
static void ctl_read(void)
{
	ssize_t n;

	while (!ctl_move.on &&
	       (n = read(ctl_fd, ctl_buf + ctl_len, sizeof(ctl_buf) - 1 - ctl_len)) > 0) {
		ctl_len += (size_t)n;
		ctl_buf[ctl_len] = '\0';
		ctl_lines();
		if (!ctl_move.on && ctl_len == sizeof(ctl_buf) - 1) {
			ctl_len = 0;	/* a line too long: dropped */
			ctl_buf[0] = '\0';
		}
	}
}

/* The next step of a ctl move when it is due; at its end the lines after it */
static void ctl_move_tick(void)
{
	struct client *c = input_client();
	struct wb_msg m = { .type = WB_INPUT_MOUSE };
	uint64_t now = mono_ns();

	if (!ctl_move.on || now < ctl_move.next_ns)
		return;
	while (c && !ctl_move.dx && !ctl_move.dy && !ctl_move.phase++) {
		ctl_move.dx = ctl_move.x;
		ctl_move.dy = ctl_move.y;
	}
	if (!c || (!ctl_move.dx && !ctl_move.dy)) {
		ctl_move.on = false;
		dirty = true;
		ctl_lines();
		return;
	}
	m.mouse.flags = WB_MOUSE_MOVE | WB_MOUSE_RELATIVE;
	m.mouse.x = ctl_move.dx > CTL_STEP ? CTL_STEP : ctl_move.dx < -CTL_STEP ? -CTL_STEP : ctl_move.dx;
	m.mouse.y = ctl_move.dy > CTL_STEP ? CTL_STEP : ctl_move.dy < -CTL_STEP ? -CTL_STEP : ctl_move.dy;
	ctl_move.dx -= m.mouse.x;
	ctl_move.dy -= m.mouse.y;
	client_send(c, &m);
	edge_back_sent(&edge_held, m.mouse.x, m.mouse.y);
	ctl_move.next_ns = now + CTL_STEP_US * 1000ULL;
}

/*
 * A game that draws its own cursor and hides Windows' learns where the
 * pointer is, and hides it, only from a mouse message: until then the
 * screen showed Windows' arrow in the middle and the game's cursor at its
 * 0,0 (Tales of Monkey Island). Until the first input, the pointer is
 * nudged a pixel and back every second, for at most SYNC_MAX_NS; with mouse
 * = relative as two moves (nudge.h).
 */
#define SYNC_EVERY_MS 1000
#define SYNC_MAX_NS (120ULL * 1000000000ULL)

static uint64_t sync_start, sync_next;

static int sync_timeout(int timeout)
{
	uint64_t now = mono_ns();
	int ms;

	if (input_seen || now - sync_start > SYNC_MAX_NS)
		return timeout;
	ms = now >= sync_next ? 0 : (int)((sync_next - now) / 1000000) + 1;
	return timeout < 0 || ms < timeout ? ms : timeout;
}

static void sync_tick(void)
{
	uint64_t now = mono_ns();
	struct nudge_step step[2];
	int px, py, n, i;

	if (input_seen || now - sync_start > SYNC_MAX_NS || now < sync_next || !client_count)
		return;
	sync_next = now + SYNC_EVERY_MS * 1000000ULL;
	pointer_at(&px, &py);
	n = nudge_steps(cfg.relative, px, py, step);
	for (i = 0; i < n; i++) {
		if (step[i].relative) {
			struct client *c = input_client();
			struct wb_msg m = { .type = WB_INPUT_MOUSE };

			if (!c)
				return;
			m.mouse.flags = WB_MOUSE_MOVE | WB_MOUSE_RELATIVE;
			m.mouse.x = step[i].x;
			m.mouse.y = step[i].y;
			client_send(c, &m);
			edge_back_sent(&edge_held, step[i].x, step[i].y);
		} else {
			send_mouse_at(step[i].x, step[i].y, 0, 0);
		}
	}
}

/* ---- main ------------------------------------------------------------------ */

/* The tick: on, the first one after first_ns (> 0), then every TICK_NS */
static void set_timer(int fd, bool on, long first_ns, long every_ns)
{
	static bool armed;
	static long armed_every;
	struct itimerspec it = { 0 };

	if (on == armed && (!on || every_ns == armed_every))
		return;
	armed = on;
	armed_every = every_ns;
	if (on) {
		it.it_interval.tv_nsec = every_ns;
		it.it_value.tv_nsec = first_ns > 0 ? first_ns : 1;
	}
	timerfd_settime(fd, 0, &it, NULL);
}

static void kill_wine(void)
{
	char *const argv[] = { (char *)"wineserver", (char *)"-k", NULL };

	run(argv, NULL);
}

/* not for Wine and its children: the link is closed on exec */
static int open_shm(void)
{
	if (game_link_open(&app, false) < 0) {
		msg("started by bare_app only (%s)", strerror(errno));
		return -1;
	}
	app.self_paced = true;	/* the drivers wait (frame_limit_follow()) */
	return 0;
}

static int listen_socket(char *path, size_t size)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	const char *dir = getenv("XDG_RUNTIME_DIR");
	int fd;

	snprintf(path, size, "%s/bare_app_wine.%d", dir && *dir ? dir : "/tmp", (int)getpid());
	if (strlen(path) >= sizeof(addr.sun_path))
		return -1;
	strcpy(addr.sun_path, path);
	unlink(path);
	fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 16) < 0) {
		msg("%s: %s", path, strerror(errno));
		return -1;
	}
	setenv(WINEBARE_SOCKET_ENV, path, 1);
	return fd;
}

int main(int argc, char **argv)
{
	char ini[PATH_MAX + 16], sock_path[108], exe[PATH_MAX * 2], *wargv[64];
	const char *merged;
	struct pollfd pfd[5 + MAX_CLIENTS];
	pid_t game = -1, waiter = -1;
	int listen_fd, sig_fd, tick_fd, status = 0, wargc = 0, i;
	sigset_t mask;

	setvbuf(stderr, NULL, _IOLBF, 0);
	clock_gettime(CLOCK_MONOTONIC, &started);
	trace = getenv("BARE_APP_WINE_TRACE") != NULL;
	if (argc == 2 && !strcmp(argv[1], "--actions")) {
		print_actions();
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "--defaults")) {
		print_defaults();
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "--tree")) {
		/* the game's tree (make_tree()) as a start makes it, nothing
		 * started: for tests, in the WINEPREFIX they name (never a
		 * default one) */
		const char *p = getenv("WINEPREFIX"), *merged_ini = getenv("BARE_APP_WINE_INI");

		if (!p || !*p || !strchr(p, '/')) {
			fprintf(stderr, "--tree: WINEPREFIX must name the test's prefix\n");
			return 2;
		}
		snprintf(cfg.dir, sizeof(cfg.dir), "%s", argv[2]);
		if (merged_ini && *merged_ini)
			snprintf(ini, sizeof(ini), "%s", merged_ini);
		else
			snprintf(ini, sizeof(ini), "%s/wine.ini", cfg.dir);
		set_defaults();
		if (read_ini(ini) < 0 || make_tree() < 0)
			return 1;
		printf("%s\n", cfg.dir);
		return 0;
	}
	if (argc != 2) {
		fprintf(stderr, "usage: bare_app_wine <game directory> | --actions | --defaults | --tree <game directory>\n");
		return 2;
	}
	if (open_shm() < 0)
		return 2;
	snprintf(cfg.dir, sizeof(cfg.dir), "%s", argv[1]);
	/* bare_app's merge of the game's wine.ini and the recipe's layer
	 * (BARE_APP_WINE_INI), else the game's own; exe, writable, profile
	 * stay relative to the game's directory either way */
	merged = getenv("BARE_APP_WINE_INI");
	if (merged && *merged)
		snprintf(ini, sizeof(ini), "%s", merged);
	else
		snprintf(ini, sizeof(ini), "%s/wine.ini", cfg.dir);
	set_defaults();
	if (read_ini(ini) < 0)
		return 1;
	if (merged && *merged)
		msg("settings from %s: mode %ux%u", ini, cfg.mode.width, cfg.mode.height);
	set_env();
	make_tables();
	init_gamma();
	set_mode(cfg.mode);
	cur_x = mode.width / 2;
	cur_y = shown_rows(&mode) / 2;
	cursor_shown = !cfg.no_cursor;
	publish();	/* black until Wine draws */

	sigemptyset(&mask);
	sigaddset(&mask, SIGCHLD);
	sigaddset(&mask, SIGTERM);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGCONT);	/* bare_app let it go on (set_magnifier()) */
	sigprocmask(SIG_BLOCK, &mask, NULL);
	sig_fd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
	tick_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	if ((listen_fd = listen_socket(sock_path, sizeof(sock_path))) < 0 || sig_fd < 0 || tick_fd < 0)
		return 1;
	/* wineboot and reg below: their drivers answered too */
	listen_sock = listen_fd;
	serve_wine = serve_clients;

	/* children get the signals back (posix_spawn keeps the mask) */
	sigprocmask(SIG_UNBLOCK, &mask, NULL);
	if (prepare_prefix() < 0) {
		unlink(sock_path);
		return 1;
	}
	fill_profile();	/* from the game's directory, before make_tree() moves it */
	if (make_tree() < 0) {
		unlink(sock_path);
		return 1;
	}
	set_registry();
	serve_wine = NULL;	/* from here on the main loop serves them */
	sigprocmask(SIG_BLOCK, &mask, NULL);

	/* a Unix or Windows path of its own (C:\windows\notepad.exe) as it is */
	if (cfg.exe[0] == '/' || (cfg.exe[0] && cfg.exe[1] == ':'))
		snprintf(exe, sizeof(exe), "%s", cfg.exe);
	else
		snprintf(exe, sizeof(exe), "%s/%s", cfg.dir, cfg.exe);
	wargv[wargc++] = (char *)"wine";
	wargv[wargc++] = exe;
	{
		char *save = NULL, *a;

		for (a = strtok_r(cfg.args, " ", &save); a && wargc < 63; a = strtok_r(NULL, " ", &save))
			wargv[wargc++] = a;
	}
	wargv[wargc] = NULL;
	{
		sigset_t old;

		sigemptyset(&old);
		sigprocmask(SIG_SETMASK, &old, NULL);
		game = spawn(wargv, cfg.dir, NULL);
		sigprocmask(SIG_BLOCK, &mask, NULL);
	}
	if (game < 0) {
		unlink(sock_path);
		return 1;
	}
	msg("%s started (pid %d), prefix %s", exe, (int)game, getenv("WINEPREFIX"));
	ctl_open();
	sync_start = mono_ns();
	sync_next = sync_start + SYNC_EVERY_MS * 1000000ULL;

	for (;;) {
		unsigned n = 0, first_client;
		int ctl_idx;

		/*
		 * A frame goes as soon as it may, also while a stick moves the
		 * cursor: held for the next move tick, a game's 60 frames a
		 * second came out at 50 (Shade turned by the right stick). The
		 * move tick runs on while the stick is out.
		 */
		if (dirty) {
			uint64_t now = mono_ns();

			if (now >= next_publish && publish() < 0) {
				msg("bare_app is gone");
				break;
			}
			if (dirty && !moving())
				set_timer(tick_fd, true, (long)(next_publish - now), TICK_NS);
		}
		if (moving())
			set_timer(tick_fd, true, MOVE_TICK_NS, MOVE_TICK_NS);
		else if (!dirty)
			set_timer(tick_fd, false, TICK_NS, TICK_NS);
		pfd[n++] = (struct pollfd){ .fd = GAME_IPC_SOCK, .events = POLLIN };
		pfd[n++] = (struct pollfd){ .fd = listen_fd, .events = POLLIN };
		pfd[n++] = (struct pollfd){ .fd = sig_fd, .events = POLLIN };
		pfd[n++] = (struct pollfd){ .fd = tick_fd, .events = POLLIN };
		ctl_idx = -1;
		if (ctl_fd >= 0 && !ctl_move.on) {
			ctl_idx = (int)n;
			pfd[n++] = (struct pollfd){ .fd = ctl_fd, .events = POLLIN };
		}
		first_client = n;
		for (i = 0; i < (int)client_count; i++)
			pfd[n++] = (struct pollfd){ .fd = clients[i].fd, .events = POLLIN };
		/* the stream may start wanting the screen over a still picture:
		 * looked at twice a second */
		if (poll(pfd, n, sync_timeout(app.shm->full_width ? FULL_CHECK_MS : -1)) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (!full_given && !dirty && full_wanted())
			dirty = true;
		if (pfd[0].revents && !read_app()) {
			msg("bare_app is gone");
			break;
		}
		frame_limit_follow();
		if (pfd[1].revents)
			accept_client(listen_fd);
		if (ctl_idx >= 0 && pfd[ctl_idx].revents)
			ctl_read();
		sync_tick();
		if (pfd[2].revents) {
			struct signalfd_siginfo si;
			bool quit = false;

			while (read(sig_fd, &si, sizeof(si)) == sizeof(si))
				if (si.ssi_signo == SIGCONT)
					magnifier_away();
				else if (si.ssi_signo != SIGCHLD)
					quit = true;
			if (quit)
				break;
			for (;;) {
				int st;
				pid_t p = waitpid(-1, &st, WNOHANG);

				if (p <= 0)
					break;
				if (p == game) {
					char *const w[] = { (char *)"wineserver", (char *)"-w", NULL };

					/* a Windows program's exit code is its own: Tales of
					 * Monkey Island and Pirates! leave by their menus
					 * with 1. Only a killed Wine is an error to bare_app. */
					status = WIFEXITED(st) ? 0 : 1;
					msg("the game has ended (%s %d), waiting for Wine",
					    WIFEXITED(st) ? "exit code" : "signal",
					    WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st));
					game = -1;
					/* its other programs may go on: until wineserver ends */
					waiter = spawn(w, NULL, NULL);
				} else if (p == waiter) {
					ctl_close();
					unlink(sock_path);
					return status;
				}
			}
		}
		if (pfd[3].revents) {
			uint64_t ticks;

			if (read(tick_fd, &ticks, sizeof(ticks)) > 0) {
				move_tick();
				ctl_move_tick();
				/* the moves come oftener than frames may go */
				if (dirty && mono_ns() >= next_publish && publish() < 0) {
					msg("bare_app is gone");
					break;
				}
			}
		}
		/* backwards: a dropped client is replaced by the last one */
		for (i = (int)(n - first_client) - 1; i >= 0; i--)
			if (pfd[first_client + i].revents && i < (int)client_count)
				while (read_client(i) && (poll(&(struct pollfd){ .fd = clients[i].fd, .events = POLLIN }, 1, 0) > 0))
					;
	}
	kill_wine();
	ctl_close();
	unlink(sock_path);
	return status;
}
