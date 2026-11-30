/*
 * Windows games under Wine (GAME_WINE): every <games>/<dir>/wine.ini is an
 * entry of the main menu. A game is played by bare_app_wine (ports/wine),
 * which runs Wine with the SDK's winebare.drv driver, turns its windows
 * into frames of the video layer and the gamepad into mouse and keyboard
 * (the [keys] of wine.ini). Nothing of Wine is linked into bare_app.
 * The player's changes are a layer over wine.ini (<recipes>/<directory's
 * name>/wine.ini, ini_layer.h): merged into <run>/ini/<name>.ini, which
 * this file reads then, and bare_app_wine too (BARE_APP_WINE_INI).
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/log.h"
#include "game.h"
#include "ini.h"
#include "ini_layer.h"
#include "wine.h"
#include "wine_defaults.h"

#ifndef BARE_APP_SHARE_DIR
#define BARE_APP_SHARE_DIR "/usr/share/bare_app"
#endif

#define TAG "wine"
#define HOST "bare_app_wine"
/* Directories with a wine.ini on /games: more are left out (and which
 * ones depends on the order the directory lists them). 16 were all of
 * them by 2026-11-19, with Fallout 1 and 2, Shade and NFSU */
#define WINE_MAX_GAMES 64
/* "saves" lines of a wine.ini (game_def.storage: two more of its own) */
#define WINE_SAVES_MAX (GAME_DATA_MAX - 2)

struct wine_game {
	char dir[PATH_MAX];
	char name[128];	/* a game's name: 63 bytes cut long Russian ones */
	char exe[256];
	char cover[PATH_MAX];		/* "cover" of wine.ini, relative to dir */
	int minimize;			/* "minimize": f1..f6, -1 F5 (games' own) */
	bool trigger_volume;		/* "volume = triggers": L2, R2 */
	int fps_limit;			/* "fps_limit": frames a second, 0 none */
	bool gpu_top;			/* "gpu = top": the GPU at its top clock (game_def.gpu_top) */
	/* "saves": its saved games and settings in the Windows user's profile
	 * (C:\users\<user>), relative to it, "/" between the parts */
	char saves[WINE_SAVES_MAX][160];
	int n_saves;
	/* [keys] as written: a control's action or a stick's use, "" not
	 * given; the D-pad's use, the sticks' direction keys ([0] stick_up..,
	 * [1] rstick_up..) */
	char keys[GAME_CONTROLS][48];
	char dpad[12], stick_dir[2][4][32];
	char labels[2][GAME_CONTROLS][GAME_LABEL_MAX];	/* [labels], [labels.ru] */
	/* the recipe's layer (ini_layer.h): enum ini_layer_state, why not used */
	int layer;
	char layer_err[96];
};

static struct wine_game found[WINE_MAX_GAMES];
static int count;

/* [keys] and [labels] of wine.ini */
static void section_value(struct wine_game *g, const char *section, const char *key, const char *value)
{
	static const char *const dirs[2][4] = {
		{ "stick_up", "stick_down", "stick_left", "stick_right" },
		{ "rstick_up", "rstick_down", "rstick_left", "rstick_right" },
	};
	int c = game_control_by_name(key), i, s;

	if (!strcasecmp(section, "keys")) {
		if (c >= 0)
			snprintf(g->keys[c], sizeof(g->keys[c]), "%s", value);
		else if (!strcasecmp(key, "dpad"))
			snprintf(g->dpad, sizeof(g->dpad), "%s", value);
		for (s = 0; s < 2; s++)
			for (i = 0; i < 4; i++)
				if (!strcasecmp(key, dirs[s][i]))
					snprintf(g->stick_dir[s][i], sizeof(g->stick_dir[s][i]), "%s", value);
	} else if (c >= 0 && (!strcasecmp(section, "labels") || !strcasecmp(section, "labels.ru"))) {
		i = !strcasecmp(section, "labels.ru");
		game_label_copy(g->labels[i][c], sizeof(g->labels[i][c]), value, g->dir);
	}
}

/* A "saves" path: in the profile, "/" between its parts, never above it */
static void add_saves(struct wine_game *g, const char *value)
{
	char path[160], *p;

	if (g->n_saves == WINE_SAVES_MAX) {
		LOGW(TAG, "%s: more than %d \"saves\", %s left out", g->dir, WINE_SAVES_MAX, value);
		return;
	}
	snprintf(path, sizeof(path), "%s", value);
	for (p = path; *p; p++)
		if (*p == '\\')
			*p = '/';
	while (path[0] && path[strlen(path) - 1] == '/')
		path[strlen(path) - 1] = '\0';
	if (!path[0] || path[0] == '/' || strstr(path, ":") || !strcmp(path, "..") ||
	    !strncmp(path, "../", 3) || strstr(path, "/../") ||
	    (strlen(path) >= 3 && !strcmp(path + strlen(path) - 3, "/.."))) {
		LOGW(TAG, "%s: saves = %s? (a path in the profile, not above it)", g->dir, value);
		return;
	}
	snprintf(g->saves[g->n_saves++], sizeof(g->saves[0]), "%s", path);
}

/* name, exe and the rest of wine.ini before its first [section], then the
 * [keys] and [labels] */
static bool ini_value(const char *section, const char *key, const char *value, void *ud)
{
	struct wine_game *g = ud;

	if (*section) {
		section_value(g, section, key, value);
		return true;
	}
	if (!strcasecmp(key, "name"))
		game_label_copy(g->name, sizeof(g->name), value, "name");	/* whole characters */
	else if (!strcasecmp(key, "exe"))
		snprintf(g->exe, sizeof(g->exe), "%s", value);
	else if (!strcasecmp(key, "cover"))
		snprintf(g->cover, sizeof(g->cover), "%s", value);
	else if (!strcasecmp(key, "minimize")) {
		static const enum gp_button f[] = { GP_F1, GP_F2, GP_F3, GP_F4, GP_F5, GP_F6 };

		if ((value[0] == 'f' || value[0] == 'F') && value[1] >= '1' && value[1] <= '6' && !value[2])
			g->minimize = f[value[1] - '1'];
		else
			LOGW(TAG, "%s: minimize = %s?", g->dir, value);
	} else if (!strcasecmp(key, "volume"))
		g->trigger_volume = !strcasecmp(value, "triggers");
	else if (!strcasecmp(key, "volume_triggers"))	/* as game.ini says it */
		g->trigger_volume = ini_yes(value);
	else if (!strcasecmp(key, "fps_limit"))
		g->fps_limit = game_fps_limit_parse(value, g->dir);
	else if (!strcasecmp(key, "gpu"))
		g->gpu_top = game_gpu_parse(value, g->dir);
	else if (!strcasecmp(key, "saves"))
		add_saves(g, value);
	return true;
}

/* <dir>/wine.ini, <recipes>/<folder>/wine.ini, <run>/ini/<folder>.ini of g
 * (layer, out "" if none) */
static void ini_paths(const struct wine_game *g, char *base, char *layer, char *out, size_t size)
{
	const char *folder = strrchr(g->dir, '/'), *recipes = game_recipes();
	char name[PATH_MAX];

	folder = folder ? folder + 1 : g->dir;
	layer[0] = out[0] = '\0';
	if (snprintf(base, size, "%s/wine.ini", g->dir) >= (int)size)
		base[0] = '\0';	/* no such file */
	if (!recipes || !*recipes || !*folder ||
	    snprintf(name, sizeof(name), "%s.ini", folder) >= (int)sizeof(name))
		return;
	/* no layer where its merge cannot be put for bare_app_wine */
	if (!game_effective_ini(name, out, size))
		return;
	if (snprintf(layer, size, "%s/%s/wine.ini", recipes, folder) >= (int)size)
		layer[0] = out[0] = '\0';
}

/* Its wine.ini with the recipe's layer over it (merged into the
 * effective file); false if there is no wine.ini. cb NULL: only the
 * effective file made again */
static bool read_ini(struct wine_game *g, bool values)
{
	char base[PATH_MAX], layer[PATH_MAX], out[PATH_MAX];
	enum ini_layer_state st;
	int rc;

	ini_paths(g, base, layer, out, sizeof(base));
	rc = ini_layer_read(base, layer[0] ? layer : NULL, out[0] ? out : NULL, values ? ini_value : NULL, g,
			    &st, g->layer_err, sizeof(g->layer_err));
	g->layer = st;
	return rc == 0;
}

static int by_name(const void *a, const void *b)
{
	return strcasecmp(((const struct wine_game *)a)->name, ((const struct wine_game *)b)->name);
}

static const char *wine_games(void)
{
	return game_setting("BARE_APP_WINE_GAMES", CONFIG_GAME_WINE_GAMES);
}

/* Looks for the games again, in the order of their names */
static int wine_scan(void)
{
	const char *root = wine_games();
	struct dirent *e;
	DIR *d = opendir(root);

	count = 0;
	while (d && (e = readdir(d))) {
		struct wine_game *g = &found[count];

		if (e->d_name[0] == '.' || game_dir_reserved(e->d_name))
			continue;	/* the card's own directories are never a game */
		if (count == WINE_MAX_GAMES) {
			LOGW(TAG, "%s: more than %d games, %s left out", root, WINE_MAX_GAMES, e->d_name);
			continue;
		}
		if (snprintf(g->dir, sizeof(g->dir), "%s/%s", root, e->d_name) >= (int)sizeof(g->dir))
			continue;
		g->name[0] = g->exe[0] = g->cover[0] = '\0';
		memset(g->keys, 0, sizeof(g->keys));
		memset(g->labels, 0, sizeof(g->labels));
		memset(g->stick_dir, 0, sizeof(g->stick_dir));
		g->dpad[0] = '\0';
		g->minimize = -1;
		g->trigger_volume = false;
		g->fps_limit = 0;
		g->gpu_top = false;
		g->n_saves = 0;
		if (!read_ini(g, true))
			continue;
		if (g->cover[0] != '/') {	/* relative to the game, cover.png by default */
			char cover[PATH_MAX];

			if (snprintf(cover, sizeof(cover), "%s/%s", g->dir,
				     g->cover[0] ? g->cover : "cover.png") < (int)sizeof(cover))
				snprintf(g->cover, sizeof(g->cover), "%s", cover);
		}
		if (!g->name[0])
			snprintf(g->name, sizeof(g->name), "%.63s", e->d_name);
		count++;
	}
	if (d)
		closedir(d);
	qsort(found, count, sizeof(found[0]), by_name);
	return count;
}

static int wine_entries(bool rescan)
{
	return rescan ? wine_scan() : count;
}

/* The "name" of wine.ini, else the directory's name */
static void wine_info(int i, struct game_info *gi)
{
	const struct wine_game *g = i >= 0 && i < count ? &found[i] : NULL;

	gi->name = g ? g->name : "";
	if (g) {
		gi->cover = g->cover;
		gi->dir = g->dir;
		gi->minimize = g->minimize;
		gi->trigger_volume = g->trigger_volume;
		gi->fps_limit = g->fps_limit;
		gi->gpu_top = g->gpu_top;
	}
}

/*
 * What a control does, for the controls screen: [labels] (or [labels.ru]
 * in Russian; a recipe without [labels.ru]: [labels] there too) of wine.ini, else what [keys] makes of it ("Enter+Q", "left
 * click", "mouse"), with the defaults bare_app_wine uses for what [keys]
 * leaves out (wine_defaults.h). NULL: nothing by default.
 */
static const char *default_key(int c)
{
	const char *name = game_control_name(c);
	size_t i;

	for (i = 0; name && i < WINE_DEFAULT_KEYS; i++)
		if (!strcmp(wine_default_keys[i].control, name))
			return wine_default_keys[i].action;
	return NULL;
}

/* One key or mouse action of [keys] as shown: "Esc", "Num 5", "left click" */
static void key_text(char *out, size_t size, const char *k)
{
	static const struct { const char *key; enum str_id id; } words[] = {
		{ "lbutton", S_CTL_LCLICK }, { "rbutton", S_CTL_RCLICK }, { "mbutton", S_CTL_MCLICK },
		{ "wheelup", S_CTL_WHEEL_UP }, { "wheeldown", S_CTL_WHEEL_DOWN },
		{ "magnify", S_CTL_MAGNIFY }, { "space", S_CTL_SPACE }, { "up", S_CTL_UP },
		{ "down", S_CTL_DOWN }, { "left", S_CTL_LEFT }, { "right", S_CTL_RIGHT },
	};
	static const struct { const char *key, *text; } names[] = {
		{ "esc", "Esc" }, { "enter", "Enter" }, { "tab", "Tab" }, { "backspace", "Backspace" },
		{ "shift", "Shift" }, { "lshift", "Shift" }, { "rshift", "Shift" },
		{ "ctrl", "Ctrl" }, { "lctrl", "Ctrl" }, { "rctrl", "Ctrl" },
		{ "alt", "Alt" }, { "lalt", "Alt" }, { "ralt", "Alt" },
		{ "pgup", "PgUp" }, { "pgdn", "PgDn" }, { "home", "Home" }, { "end", "End" },
		{ "insert", "Ins" }, { "delete", "Del" }, { "pause", "Pause" }, { "capslock", "CapsLock" },
	};
	size_t i;

	for (i = 0; i < sizeof(words) / sizeof(words[0]); i++)
		if (!strcasecmp(k, words[i].key)) {
			snprintf(out, size, "%s", tr(words[i].id));
			return;
		}
	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (!strcasecmp(k, names[i].key)) {
			snprintf(out, size, "%s", names[i].text);
			return;
		}
	if (!strncasecmp(k, "kp", 2) && k[2]) {
		snprintf(out, size, "Num %s", k + 2);
		return;
	}
	/* the gamepad's button: "gamepad A", "gamepad LT" */
	if (!strncasecmp(k, "pad_", 4) && k[4]) {
		size_t n = (size_t)snprintf(out, size, "%s ", tr(S_CTL_PAD));

		for (i = 4; k[i] && n + 1 < size; i++)
			out[n++] = (char)toupper((unsigned char)k[i]);
		if (n < size)
			out[n] = '\0';
		return;
	}
	/* f1..f24, letters, digits, signs: as on the key */
	for (i = 0; k[i] && i + 1 < size; i++)
		out[i] = (char)toupper((unsigned char)k[i]);
	if (size)
		out[i] = '\0';
}

/* An action of [keys] ("enter+q", "lbutton", "none") as shown */
static void action_text(char *out, size_t size, const char *v)
{
	char buf[48], part[32], *p, *save = NULL;
	size_t n = 0;

	out[0] = '\0';
	if (!strcasecmp(v, "none"))
		return;
	snprintf(buf, sizeof(buf), "%s", v);
	for (p = strtok_r(buf, "+", &save); p && n + 1 < size; p = strtok_r(NULL, "+", &save)) {
		key_text(part, sizeof(part), p);
		n += (size_t)snprintf(out + n, size - n, "%s%s", n ? "+" : "", part);
	}
}

/* What a stick is used as ([keys] stick, rstick) */
static void stick_text(const struct wine_game *g, int c, char *out, size_t size)
{
	const char *use = g->keys[c][0] ? g->keys[c] : default_key(c);
	static const struct { const char *use; enum str_id id; } uses[] = {
		{ "mouse", S_CTL_MOUSE }, { "arrows", S_CTL_ARROWS }, { "wheel", S_CTL_WHEEL },
		{ "numpad", S_CTL_NUMPAD }, { "turn", S_CTL_TURN }, { "scroll", S_CTL_SCROLL },
		{ "pad", S_CTL_PAD },
	};
	const char (*dir)[32] = g->stick_dir[c == GAME_STICK_RIGHT];
	size_t i, n = 0;

	out[0] = '\0';
	/* a stick's own keys: "Home/End/Del/PgDn", "W/S/A/D" */
	if (!strcasecmp(use, "arrows") && (dir[0][0] || dir[1][0] || dir[2][0] || dir[3][0])) {
		for (i = 0; i < 4 && n + 1 < size; i++) {
			char part[48];

			action_text(part, sizeof(part), dir[i][0] ? dir[i] : default_key(GP_UP + i));
			n += (size_t)snprintf(out + n, size - n, "%s%s", i ? "/" : "", part);
		}
		return;
	}
	for (i = 0; i < sizeof(uses) / sizeof(uses[0]); i++)
		if (!strcasecmp(use, uses[i].use)) {
			snprintf(out, size, "%s", tr(uses[i].id));
			return;
		}
}

static const char *wine_label(int i, int c, const struct platform *pf)
{
	static char shown[GAME_CONTROLS][96];
	const struct wine_game *g;
	int ru = !strncmp(i18n_lang(), "ru", 2);

	(void)pf;
	if (i < 0 || i >= count || c < 0 || c >= GAME_CONTROLS)
		return NULL;
	g = &found[i];
	if (ru) {	/* no [labels.ru] at all: [labels] in Russian too (B-2's review 16) */
		int k;

		for (k = 0; k < GAME_CONTROLS && !g->labels[1][k][0]; k++)
			;
		if (k == GAME_CONTROLS)
			ru = 0;
	}
	if (g->labels[ru][c][0])
		return g->labels[ru][c];
	if (c >= GAME_STICK_LEFT)
		stick_text(g, c, shown[c], sizeof(shown[c]));
	else if (c <= GP_RIGHT && !strcasecmp(g->dpad, "mouse"))
		snprintf(shown[c], sizeof(shown[c]), "%s", tr(S_CTL_CURSOR));
	else if (c <= GP_RIGHT && !strcasecmp(g->dpad, "scroll"))
		snprintf(shown[c], sizeof(shown[c]), "%s", tr(S_CTL_SCROLL));
	else if (c <= GP_RIGHT && !strcasecmp(g->dpad, "pad"))
		snprintf(shown[c], sizeof(shown[c]), "%s", tr(S_CTL_PAD));
	else
		action_text(shown[c], sizeof(shown[c]),
			    g->keys[c][0] ? g->keys[c] : default_key(c) ? default_key(c) : "none");
	return shown[c];
}

/* A label of [labels] / [labels.ru] (as wine_label() picks the section),
 * not the keys' words it makes without one */
static bool wine_labelled(int i, int c)
{
	const struct wine_game *g;
	int ru = !strncmp(i18n_lang(), "ru", 2), k;

	if (i < 0 || i >= count || c < 0 || c >= GAME_CONTROLS)
		return false;
	g = &found[i];
	for (k = 0; ru && k < GAME_CONTROLS && !g->labels[1][k][0]; k++)
		;
	if (k == GAME_CONTROLS)
		ru = 0;
	return g->labels[ru][c][0] != '\0';
}

static const char *wine_missing(int i)
{
	static char path[PATH_MAX * 2];
	const struct wine_game *g;

	if (i < 0 || i >= count)
		return wine_games();
	g = &found[i];
	if (game_proc_sibling(HOST, path, sizeof(path)) < 0 || access(path, X_OK) < 0)
		return path;
	snprintf(path, sizeof(path), "%s/wine", game_setting("BARE_APP_WINE_BIN", CONFIG_GAME_WINE_BIN));
	if (access(path, X_OK) < 0)
		return path;
	/* a path of its own (C:\...) is not checked */
	if (!g->exe[0] || g->exe[0] == '/' || g->exe[1] != ':') {
		if (g->exe[0] == '/')
			snprintf(path, sizeof(path), "%s", g->exe);
		else
			snprintf(path, sizeof(path), "%s/%s", g->dir, g->exe[0] ? g->exe : "wine.ini: exe");
		if (access(path, R_OK) < 0)
			return path;
	}
	return NULL;
}

bool wine_effective_ini(int i, char *buf, size_t size)
{
	const struct wine_game *g = i >= 0 && i < count ? &found[i] : NULL;
	char base[PATH_MAX], layer[PATH_MAX], out[PATH_MAX];

	if (!g || g->layer != INI_LAYER_APPLIED)
		return false;
	ini_paths(g, base, layer, out, sizeof(out));
	if (!out[0] || snprintf(buf, size, "%s", out) >= (int)size)
		return false;
	return true;
}

void wine_vars(int i, const struct game_env *ge, struct game_vars *env)
{
	struct wine_game *g = &found[i];

	/* the layer as it is now: merged again into the effective file, which
	 * bare_app_wine reads instead of the game's wine.ini (paths in it stay
	 * relative to the game's directory, its argument) */
	read_ini(g, false);
	const char *prefix = game_setting("BARE_APP_WINE_PREFIX", CONFIG_GAME_WINE_PREFIX);
	const char *slash = strrchr(prefix, '/');

	game_vars_add(env, "BARE_APP_WINE_PREFIX=%s", prefix);
	/* Mesa's compiled shaders (and GStreamer's registry) beside the prefix,
	 * /data/wine/cache, kept from one start to the next: not in ~/.cache
	 * on the system partition, which a reflash wipes. A game's shaders are
	 * compiled once, the first time each effect is drawn, then read back */
	game_vars_add(env, "XDG_CACHE_HOME=%.*s/cache",
		      slash && slash != prefix ? (int)(slash - prefix) : (int)strlen(prefix), prefix);
	game_vars_add(env, "BARE_APP_WINE_BIN=%s", game_setting("BARE_APP_WINE_BIN", CONFIG_GAME_WINE_BIN));
	{
		char out[PATH_MAX];

		if (wine_effective_ini(i, out, sizeof(out)))
			game_vars_add(env, "BARE_APP_WINE_INI=%s", out);
	}
	/* the sound where bare_app sends the games' (the loopback while the
	 * route runs, the device otherwise): winealsa plays to "default"; on
	 * the loopback a "default" of 10 ms periods (its own queues 85 ms) */
	game_vars_alsa_default(env, ge->pcm);
	/* winealsa plays to "default" only and waits while it is busy (Wine
	 * patch 0037): it took the next card that opened, the loopback, when
	 * the device was busy for a moment at its start, and played unheard */
	if (ge->pcm && !strncmp(ge->pcm, "/dev/snd/pcmC", 13))
		game_vars_add(env, "WINEALSA_DEVICE=default");
	if (ge->pcm && ge->loop) {
		game_vars_add(env, "ALSA_CONFIG_PATH=%s",
			      game_setting("BARE_APP_WINE_ALSA", BARE_APP_SHARE_DIR "/wine-alsa.conf"));
		/* ...whose PCM a board's /etc/asound.conf, loaded after it, keeps
		 * as "default" (the GO Ultra's: the speaker's headroom otherwise) */
		game_vars_add(env, "BARE_APP_ALSA_DEFAULT=bare_app_loop");
	}
}

static struct game_proc *wine_start(int i, const struct game_env *ge)
{
	char host[PATH_MAX];
	struct game_vars env = { 0 };
	const char *missing = wine_missing(i);
	struct wine_game *g;

	if (missing) {
		LOGE(TAG, "%s: %s", missing, strerror(ENOENT));
		errno = ENOENT;
		return NULL;
	}
	g = &found[i];
	wine_vars(i, ge, &env);
	game_proc_sibling(HOST, host, sizeof(host));

	char *const argv[] = { (char *)HOST, (char *)g->dir, NULL };
	struct game_spawn s = { .log = ge->log, .path = host, .argv = argv, .env = env.v, .dir = g->dir,
				.width = ge->width, .height = ge->height, .keyboard = true,
				.mouse = true };

	LOGI(TAG, "%s: %s", g->name, g->dir);
	return game_proc_start(&s);
}

/* L2 and R2 are the game's (wine.ini [keys]) unless "volume = triggers"; F5
 * minimises unless "minimize" names another F key */
/*
 * Its files: its directory on /games. Its saved games and settings: the
 * tree bare_app_wine keeps beside the prefix (<prefix's directory>/games/
 * <its directory's name>: what "writable" names, made again from the card
 * on the next start) and the "saves" of wine.ini in the Windows user's
 * profile in the prefix (drive_c/users/<user>: Wine's user is ours).
 */
static void wine_storage(int i, struct game_storage *st)
{
	const struct wine_game *g = i >= 0 && i < count ? &found[i] : NULL;
	const char *prefix = game_setting("BARE_APP_WINE_PREFIX", CONFIG_GAME_WINE_PREFIX);
	const char *slash = strrchr(prefix, '/'), *base;
	const struct passwd *pw = getpwuid(geteuid());

	if (!g)
		return;
	base = strrchr(g->dir, '/');
	snprintf(st->files, sizeof(st->files), "%s", g->dir);
	game_storage_add(st, "%.*s/games/%s", slash ? (int)(slash - prefix) : 0, prefix,
			 base ? base + 1 : g->dir);
	for (int k = 0; k < g->n_saves && pw; k++)
		game_storage_add(st, "%s/drive_c/users/%s/%s", prefix, pw->pw_name, g->saves[k]);
}

static int wine_layer(int i, bool again, char *err, size_t err_size)
{
	struct wine_game *g = i >= 0 && i < count ? &found[i] : NULL;

	if (!g)
		return INI_LAYER_NONE;
	if (again)
		read_ini(g, false);
	if (err && err_size)
		snprintf(err, err_size, "%s", g->layer == INI_LAYER_BROKEN ? g->layer_err : "");
	return g->layer;
}

const struct game_def game_wine = {
	.id = "wine",
	.entries = wine_entries,
	.info = wine_info,
	.missing = wine_missing,
	.watch = wine_games,
	.start = wine_start,
	.label = wine_label,
	.labelled = wine_labelled,
	.storage = wine_storage,
	.layer = wine_layer,
};
