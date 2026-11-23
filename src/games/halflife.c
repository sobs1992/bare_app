/*
 * Half-Life (GAME_HALFLIFE): the Xash3D FWGS engine (GPLv3) built with its
 * bare_app platform and the game code of hlsdk-portable (SDK packages
 * xash3d-fwgs and hlsdk-portable). The engine renders with OpenGL ES on the
 * GPU (in software without Mesa) into the frames of the video layer; the
 * gamepad drives it as the engine's own gamepad. The game files (the valve
 * directory of a bought copy) are not included: see GAME_HALFLIFE_GAME.
 */
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <strings.h>
#include <sys/stat.h>

#include "core/log.h"
#include "game.h"
#include "hal/platform.h"

#define TAG "halflife"

/*
 * What the SDK packages install under the prefix: the engine, the game code
 * of hlsdk-portable (its library names carry the architecture: hl_arm64.so)
 * and the engine's own resources (fonts, the menu's pictures).
 */
#define PROGRAM "/bin/xash3d"
#define ENGINE_LIBS "/lib/xash3d"
#define GAME_LIBS ENGINE_LIBS "/valve"
#define EXTRAS "/share/xash3d/valve/extras.pk3"
/* the gamepad presets of the devices, as files (in extras.pk3 too) */
#define PRESETS "/share/xash3d/gamepad_presets"
/*
 * The engine's OpenGL ES renderer, on the GPU; installed with Mesa. Mesa's
 * panfrost packs textures it sees used often into AFBC in the background:
 * on the GO Ultra's Mali G52 (r0p0, Mesa 25.0) the GPU then finds invalid
 * job descriptors after a level loads and every fault stalls the game for
 * half a second. Without AFBC it runs clean.
 */
#define GLES_REF "gles3compat"
#define GLES_ENV "PAN_MESA_DEBUG=noafbc"

/* $BARE_APP_HALFLIFE_PREFIX: the engine installed elsewhere (tests) */
static const char *prefix(void)
{
	return game_setting("BARE_APP_HALFLIFE_PREFIX", CONFIG_GAME_HALFLIFE_PREFIX);
}

/* Directory with the game's valve directory, read only */
static const char *halflife_game(void)
{
	return game_setting("BARE_APP_HALFLIFE_GAME", CONFIG_GAME_HALFLIFE_GAME);
}

/* Settings and saved games */
static const char *halflife_data(void)
{
	return game_setting("BARE_APP_HALFLIFE_DATA", CONFIG_GAME_HALFLIFE_DATA);
}

/*
 * <prefix>/lib/xash3d/valve/<sub>/<name>*.so into buf; -1 if there is none
 * (buf then names the file looked for)
 */
static int game_lib(const char *sub, const char *name, char *buf, size_t size)
{
	size_t len = strlen(name);
	struct dirent *e;
	int dir_len, n;
	DIR *d;

	dir_len = snprintf(buf, size, "%s" GAME_LIBS "/%s/", prefix(), sub);
	if (dir_len < 0 || (size_t)dir_len >= size)
		return -1;
	buf[dir_len - 1] = '\0';
	d = opendir(buf);
	buf[dir_len - 1] = '/';
	while (d && (e = readdir(d))) {
		size_t l = strlen(e->d_name);

		if (l > len + 3 && !strncmp(e->d_name, name, len) &&
		    (e->d_name[len] == '.' || e->d_name[len] == '_') &&
		    !strcmp(e->d_name + l - 3, ".so")) {
			n = snprintf(buf + dir_len, size - dir_len, "%s", e->d_name);
			closedir(d);
			return n >= 0 && (size_t)n < size - dir_len ? 0 : -1;
		}
	}
	if (d)
		closedir(d);
	n = snprintf(buf + dir_len, size - dir_len, "%s.so", name);
	(void)n;
	return -1;
}

static const char *halflife_missing(int entry)
{
	static char path[PATH_MAX];

	(void)entry;
	snprintf(path, sizeof(path), "%s" PROGRAM, prefix());
	if (access(path, X_OK) < 0)
		return path;
	if (game_lib("dlls", "hl", path, sizeof(path)) < 0 ||
	    game_lib("cl_dlls", "client", path, sizeof(path)) < 0)
		return path;
	snprintf(path, sizeof(path), "%s/valve/liblist.gam", halflife_game());
	if (access(path, R_OK) < 0)
		return path;
	return NULL;
}

static bool has_gpu(void)
{
	char path[PATH_MAX];

	snprintf(path, sizeof(path), "%s" ENGINE_LIBS "/libref_" GLES_REF ".so", prefix());
	return access(path, R_OK) == 0;
}

/* The renderer chosen in the engine's menu (Video modes): r_refdll, which
 * the engine keeps in <data>/valve/video.cfg ("" until one is chosen) */
static bool menu_renderer(const char *data)
{
	char path[PATH_MAX + 32], line[256];
	bool chosen = false;
	FILE *f;

	snprintf(path, sizeof(path), "%s/valve/video.cfg", data);
	f = fopen(path, "r");
	if (!f)
		return false;
	while (!chosen && fgets(line, sizeof(line), f))
		chosen = !strncmp(line, "r_refdll \"", 10) && line[10] && line[10] != '"';
	fclose(f);
	return chosen;
}

/*
 * The renderer for -ref, which outranks the engine's menu:
 * $BARE_APP_HALFLIFE_REF; else none once the menu has one chosen; else the
 * platform's: software if it asks for it or OpenGL ES is not installed.
 */
static const char *renderer(const char *data, bool soft)
{
	const char *env = game_setting("BARE_APP_HALFLIFE_REF", NULL);

	if (env)
		return env;
	if (menu_renderer(data))
		return NULL;
	return !soft && has_gpu() ? GLES_REF : "soft";
}

/* bare_app's language code -> the engine's language name (Steam's) */
static const char *language(const char *lang)
{
	return lang && !strncmp(lang, "ru", 2) ? "russian" : "english";
}

/*
 * The game takes its texts from <game>/valve_<language> (a bought copy has
 * valve_russian) when there are some for bare_app's language. The renderer
 * is the one chosen in the game's menu (Video modes); until one is, OpenGL
 * ES if installed and the platform does not ask for software
 * ("halflife.renderer=soft" in its game_opts)
 * ($BARE_APP_HALFLIFE_REF overrides all of them). A platform's gamepad
 * preset ("halflife.gamepad=<name>": gamepad_presets/<name>.cfg) goes to
 * the engine, which applies it while the gamepad has its default keys.
 */
static struct game_proc *halflife_start(int entry, const struct game_env *ge)
{
	const char *pcm = ge->pcm, *lang = ge->lang;
	const char *ref_opt = platform_opt(ge->pf, "halflife.renderer");
	bool soft = ref_opt && !strcmp(ref_opt, "soft");
	const char *gamepad = platform_opt(ge->pf, "halflife.gamepad");
	char program[PATH_MAX], server[PATH_MAX], client[PATH_MAX], data[PATH_MAX];
	struct game_vars env = { 0 };
	char alsa[32] = "";
	const char *missing = halflife_missing(entry);

	if (missing) {
		LOGE(TAG, "%s: %s", missing, strerror(ENOENT));
		errno = ENOENT;
		return NULL;
	}
	if (game_proc_mkdir(halflife_data(), data, sizeof(data)) < 0) {
		LOGE(TAG, "%s: %s", data, strerror(errno));
		return NULL;
	}
	snprintf(program, sizeof(program), "%s" PROGRAM, prefix());
	game_lib("dlls", "hl", server, sizeof(server));
	game_lib("cl_dlls", "client", client, sizeof(client));
	if (pcm)
		game_proc_alsa_name(pcm, alsa, sizeof(alsa));

	/*
	 * Read-only game files and a writable base directory of the engine's
	 * own, where it keeps the settings and saved games (valve/SAVE)
	 */
	game_vars_add(&env, "XASH3D_BASEDIR=%s", data);
	game_vars_add(&env, "XASH3D_RODIR=%s", halflife_game());
	game_vars_add(&env, "XASH3D_EXTRAS_PAK1=%s" EXTRAS, prefix());
	/* the launcher loads the engine (libxash.so) by its name only */
	game_vars_add(&env, "LD_LIBRARY_PATH=%s" ENGINE_LIBS, prefix());
	/* for the GPU renderer, whoever chose it; ignored by the software one */
	game_vars_add(&env, GLES_ENV);
	/* the device's gamepad preset, applied by the engine once (patch 0011) */
	if (gamepad)
		game_vars_add(&env, "XASH3D_GAMEPAD_PRESET=%s", gamepad);

	const char *ref = renderer(data, soft);
	char *argv[16];
	int n = 0;

	argv[n++] = (char *)"xash3d";
	if (ref) {
		argv[n++] = (char *)"-ref";
		argv[n++] = (char *)ref;
	}
	argv[n++] = (char *)"-dll";
	argv[n++] = server;
	argv[n++] = (char *)"-clientlib";
	argv[n++] = client;
	/* every start: the engine keeps the last one in vfs.cfg */
	argv[n++] = (char *)"-language";
	argv[n++] = (char *)language(lang);
	if (alsa[0]) {
		argv[n++] = (char *)"-alsadev";
		argv[n++] = alsa;
	} else {
		argv[n++] = (char *)"-nosound";
	}
	argv[n] = NULL;
	struct game_spawn s = { .log = ge->log, .path = program, .argv = argv, .env = env.v, .dir = data,
				.width = ge->width, .height = ge->height,
				/* a USB keyboard and mouse as they are (Xash patch 0010) */
				.keyboard = true, .mouse = true };

	LOGI(TAG, "game %s, data %s, renderer %s, language %s, sound %s", halflife_game(), data,
	     ref ? ref : "of the game's menu", language(lang), alsa[0] ? alsa : "off");
	return game_proc_start(&s);
}

/* <game directory>/cover.png */
static void halflife_info(int entry, struct game_info *gi)
{
	static char cover[PATH_MAX];

	(void)entry;
	gi->cover = game_cover_in(cover, sizeof(cover), halflife_game());
}

/* L2 and R2 are the game's */
/*
 * What its buttons do: the engine's key of each button (xash3d-fwgs patch
 * 0001: F1 is Start, F2 Back, F3 and F4 the keys of quick save and load)
 * and what <data>/valve/config.cfg binds to it, so a change in the game's
 * own menu shows here too; without the file the engine's default binds.
 * The platform's gamepad preset instead while the engine is yet to apply it.
 */
static const char *const hl_keys[GAME_CONTROLS] = {
	[GP_UP] = "DPAD_UP", [GP_DOWN] = "DPAD_DOWN", [GP_LEFT] = "DPAD_LEFT",
	[GP_RIGHT] = "DPAD_RIGHT", [GP_A] = "A_BUTTON", [GP_B] = "B_BUTTON", [GP_X] = "X_BUTTON",
	[GP_Y] = "Y_BUTTON", [GP_L1] = "L1_BUTTON", [GP_R1] = "R1_BUTTON", [GP_L2] = "L2_BUTTON",
	[GP_R2] = "R2_BUTTON", [GP_SELECT] = "BACK", [GP_START] = "START",
	[GP_F1] = "START", [GP_F2] = "BACK", [GP_F3] = "F6", [GP_F4] = "F7",
};

/* The engine's own binds (FWGS defaults) and what Start and Back do */
static const char *const hl_default_binds[][2] = {
	{ "A_BUTTON", "+jump" }, { "B_BUTTON", "+use" }, { "X_BUTTON", "+reload" },
	{ "Y_BUTTON", "impulse 100" }, { "L1_BUTTON", "+duck" }, { "R1_BUTTON", "+attack" },
	{ "L2_BUTTON", "+speed" }, { "R2_BUTTON", "+attack2" }, { "DPAD_UP", "impulse 201" },
	{ "DPAD_DOWN", "lastinv" }, { "DPAD_LEFT", "invprev" }, { "DPAD_RIGHT", "invnext" },
	{ "F6", "savequick" }, { "F7", "loadquick" },
	{ "START", "cancelselect" }, { "BACK", "pause" },
};

static const struct {
	const char *cmd;
	enum str_id what;
} hl_cmds[] = {
	{ "+jump", S_HL_JUMP }, { "+use", S_HL_USE }, { "+reload", S_HL_RELOAD },
	{ "impulse 100", S_HL_FLASHLIGHT }, { "+duck", S_HL_DUCK }, { "+attack", S_HL_FIRE },
	{ "+attack2", S_HL_FIRE2 }, { "+speed", S_HL_WALK }, { "impulse 201", S_HL_SPRAY },
	{ "lastinv", S_HL_LAST_WEAPON }, { "invprev", S_HL_PREV_WEAPON },
	{ "invnext", S_HL_NEXT_WEAPON }, { "savequick", S_HL_QUICK_SAVE },
	{ "loadquick", S_HL_QUICK_LOAD }, { "togglemenu", S_HL_MENU }, { "escape", S_HL_MENU },
	{ "cancelselect", S_HL_MENU }, { "pause", S_HL_PAUSE }, { "+showscores", S_HL_SCORES },
	{ "+forward", S_HL_FORWARD }, { "+back", S_HL_BACK }, { "+moveleft", S_HL_LEFT },
	{ "+moveright", S_HL_RIGHT },
};

/* A text file whole, read again when it changed; NULL if there is none */
struct hl_text {
	char *text;
	char path[PATH_MAX];
	struct timespec time;
};

static const char *hl_text(struct hl_text *t, const char *path)
{
	struct stat st;

	if (stat(path, &st) < 0 || !S_ISREG(st.st_mode)) {
		free(t->text);
		t->text = NULL;
		t->path[0] = '\0';
		return NULL;
	}
	if (t->text && !strcmp(t->path, path) && st.st_mtim.tv_sec == t->time.tv_sec &&
	    st.st_mtim.tv_nsec == t->time.tv_nsec)
		return t->text;
	free(t->text);
	t->text = NULL;
	snprintf(t->path, sizeof(t->path), "%s", path);
	t->time = st.st_mtim;

	FILE *f = fopen(path, "r");

	if (f && st.st_size < 256 * 1024 && (t->text = calloc(1, (size_t)st.st_size + 1)) &&
	    fread(t->text, 1, (size_t)st.st_size, f) != (size_t)st.st_size) {
		free(t->text);
		t->text = NULL;
	}
	if (f)
		fclose(f);
	return t->text;
}

/* <data>/valve/config.cfg, the engine's settings */
static const char *hl_config(void)
{
	static struct hl_text cfg;
	char path[PATH_MAX], data[PATH_MAX];

	/* the data directory as the engine gets it ("~/" is $HOME), not made here */
	if (!strncmp(halflife_data(), "~/", 2))
		snprintf(data, sizeof(data), "%s/%s", getenv("HOME") ? getenv("HOME") : "", halflife_data() + 2);
	else
		snprintf(data, sizeof(data), "%s", halflife_data());
	if (snprintf(path, sizeof(path), "%s/valve/config.cfg", data) >= (int)sizeof(path))
		return NULL;
	return hl_text(&cfg, path);
}

/* The platform's gamepad preset as the SDK installs it for us beside the
 * engine's copy in extras.pk3 */
static const char *hl_preset(const struct platform *pf)
{
	static struct hl_text preset;
	const char *name = platform_opt(pf, "halflife.gamepad");
	char path[PATH_MAX];

	if (!name || snprintf(path, sizeof(path), "%s" PRESETS "/%s.cfg", prefix(), name) >= (int)sizeof(path))
		return NULL;
	return hl_text(&preset, path);
}

/* The value of the line `<what>"<value>"` of a config text, into buf */
static bool hl_line(const char *text, const char *what, char *buf, size_t size)
{
	size_t len = strlen(what);

	for (const char *p = text; p && (p = strcasestr(p, what)); p += len) {
		const char *v = p + len, *end = strchr(v, '"');

		if ((p == text || p[-1] == '\n') && end) {
			snprintf(buf, size, "%.*s", (int)(end - v), v);
			return true;
		}
	}
	return false;
}

/* What a config text binds key to, into buf */
static bool hl_bound(const char *text, const char *key, char *buf, size_t size)
{
	char what[48];

	snprintf(what, sizeof(what), "bind \"%s\" \"", key);
	return hl_line(text, what, buf, size);
}

/* A preset's version: the number after its last '_' (1 without one), the
 * name before it in *baselen (xash3d-fwgs patch 0013) */
static int hl_preset_version(const char *name, size_t *baselen)
{
	const char *p = strrchr(name, '_');

	*baselen = strlen(name);
	if (!p || !p[1] || strspn(p + 1, "0123456789") != strlen(p + 1))
		return 1;
	*baselen = (size_t)(p - name);
	return atoi(p + 1);
}

/* newer a later version of the preset older (odroid_go_advance_2 of
 * odroid_go_advance): the engine applies it over that one */
static bool hl_preset_replaces(const char *newer, const char *older)
{
	size_t n, o;
	int nv = hl_preset_version(newer, &n), ov = hl_preset_version(older, &o);

	return n == o && !strncasecmp(newer, older, n) && nv > ov;
}

/*
 * The platform's preset while the engine is yet to apply it: config.cfg
 * has none applied (joy_preset "") and the gamepad as it comes (the
 * engine's own check: every button bound as by default, the axes too), or
 * an older version of it applied (patch 0013). NULL if there is none or
 * config.cfg holds what the gamepad does.
 */
static const char *hl_pending(const struct platform *pf)
{
	const char *cfg = hl_config(), *preset = hl_preset(pf);
	const char *name = platform_opt(pf, "halflife.gamepad");
	char v[64];

	if (!preset || !cfg)
		return preset;
	if (hl_line(cfg, "joy_preset \"", v, sizeof(v)) && v[0])
		return hl_preset_replaces(name, v) ? preset : NULL;
	if (hl_line(cfg, "joy_axis_binding \"", v, sizeof(v)) && strcmp(v, "sfpyrl"))
		return NULL;
	for (size_t i = 0; i < sizeof(hl_default_binds) / sizeof(hl_default_binds[0]); i++)
		if (hl_bound(cfg, hl_default_binds[i][0], v, sizeof(v)) && v[0] &&
		    strcasecmp(v, hl_default_binds[i][1]))
			return NULL;
	return preset;
}

/* A key of the gamepad, which a preset unbinds first (joy_unbindall) */
static bool hl_pad_key(const char *key)
{
	return strstr(key, "_BUTTON") || !strncmp(key, "DPAD_", 5) || !strcmp(key, "START") ||
	       !strcmp(key, "BACK");
}

/* What key does, into buf; false if nothing */
static bool hl_bind(const struct platform *pf, const char *key, char *buf, size_t size)
{
	const char *cfg = hl_config(), *preset = hl_pending(pf);

	/* the preset's: the gamepad's keys (it unbinds them all first) and
	 * the others it binds (F6, F7) */
	if (preset && (hl_pad_key(key) || hl_bound(preset, key, buf, size)))
		return hl_bound(preset, key, buf, size);
	if (cfg && hl_bound(cfg, key, buf, size))
		return true;
	/* not in the file: the default, unless the file unbound a pad button
	 * (Start and Back are the engine's own, F6 and F7 its default keys) */
	for (size_t i = 0; i < sizeof(hl_default_binds) / sizeof(hl_default_binds[0]); i++)
		if (!strcmp(hl_default_binds[i][0], key) && (!cfg || !strstr(key, "_BUTTON"))) {
			snprintf(buf, size, "%s", hl_default_binds[i][1]);
			return true;
		}
	return false;
}

/* A stick by the engine's axis it is bound to (joy_axis_binding: the
 * left stick's X is the first letter, the right stick's X the fourth) */
static const char *hl_stick(const struct platform *pf, size_t axis)
{
	const char *text = hl_pending(pf);
	char bind[16] = "sfpyrl";

	if (!text)
		text = hl_config();
	if (text)
		hl_line(text, "joy_axis_binding \"", bind, sizeof(bind));
	if (axis >= strlen(bind))
		return NULL;
	switch (bind[axis]) {
	case 's': case 'f': return tr(S_HL_MOVE);
	case 'y': case 'p': return tr(S_HL_LOOK);
	default: return NULL;
	}
}

static const char *halflife_label(int entry, int c, const struct platform *pf)
{
	static char shown[96];
	char cmd[64];

	(void)entry;
	if (c == GAME_STICK_LEFT)
		return hl_stick(pf, 0);
	if (c == GAME_STICK_RIGHT)
		return hl_stick(pf, 3);
	if (c < 0 || c >= GAME_CONTROLS || !hl_keys[c] || !hl_bind(pf, hl_keys[c], cmd, sizeof(cmd)))
		return NULL;
	for (size_t i = 0; i < sizeof(hl_cmds) / sizeof(hl_cmds[0]); i++)
		if (!strcasecmp(hl_cmds[i].cmd, cmd))
			return tr(hl_cmds[i].what);
	snprintf(shown, sizeof(shown), "%s", cmd);	/* a command of its own */
	return shown;
}

/* The GO Ultra's preset (odroid_go_ultra_2): L1 the secondary fire */
static enum str_id halflife_hint(const struct platform *pf)
{
	const char *preset = platform_opt(pf, "halflife.gamepad");

	return preset && !strcmp(preset, "odroid_go_ultra_2") ? S_HALFLIFE_HINT_OGU : S_HALFLIFE_HINT;
}

/* Its files: the game's directory (valve and the rest); its saved games
 * and settings: Xash3D's data directory */
static void halflife_storage(int entry, struct game_storage *st)
{
	(void)entry;
	snprintf(st->files, sizeof(st->files), "%s", halflife_game());
	game_storage_add(st, "%s", halflife_data());
}

const struct game_def game_halflife = {
	.id = "halflife",
	.title = S_HALFLIFE,
	.hint = S_HALFLIFE_HINT,
	.every_frame = true,
	/* m_yaw, m_pitch 0.022 degrees a count, times sensitivity 3 */
	.gyro_on = true,
	.gyro_counts = 1 / (0.022f * 3),
	/* the screen's 60 Hz: the engine's own fps_max is 72 */
	.fps_limit = 60,
	.info = halflife_info,
	.missing = halflife_missing,
	.watch = halflife_game,
	.start = halflife_start,
	.label = halflife_label,
	.hint_for = halflife_hint,
	.storage = halflife_storage,
};
