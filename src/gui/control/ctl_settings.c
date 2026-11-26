/*
 * Settings kept in the config file (CTX_SETTINGS): the UI language, the
 * games in the order they were played, the controls hint at a game's
 * start, the external pads' triggers ("pad_triggers=normal|swapped",
 * anything else normal), the stream, sleeping by hibernation, each game's
 * own controls ("controls.<game_key()>") and options ("options.<game_key()>").
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "control.h"
#include "core/log.h"
#include "gui/ctx.h"
#include "services/config.h"

#define TAG "settings"

static void set_lang(const char *lang)
{
	struct gui_ctx *c = ctx_lock();

	snprintf(c->settings.lang, sizeof(c->settings.lang), "%.*s",
		 (int)sizeof(c->settings.lang) - 1, lang);
	ctx_unlock(CTX_SETTINGS);
}

/* key first, then the others of list but key, at most RECENT_MAX */
static void recent_put(char *out, size_t size, const char *list, const char *key)
{
	size_t len = (size_t)snprintf(out, size, "%s", key), klen = strlen(key);
	int n = 1;

	while (list && *list && n < RECENT_MAX) {
		size_t l = strcspn(list, ",");

		if (l && (l != klen || strncmp(list, key, l)) && len + 1 + l < size) {
			out[len++] = ',';
			memcpy(out + len, list, l);
			out[len += l] = '\0';
			n++;
		}
		list += l + (list[l] == ',');
	}
}

static void set_recent(const char *list)
{
	struct gui_ctx *c = ctx_lock();

	snprintf(c->settings.recent, sizeof(c->settings.recent), "%s", list);
	ctx_unlock(CTX_SETTINGS);
}

static void set_game_hint(bool on)
{
	struct gui_ctx *c = ctx_lock();

	c->settings.game_hint = on;
	ctx_unlock(CTX_SETTINGS);
}

static void set_pad_triggers(bool swapped)
{
	struct gui_ctx *c = ctx_lock();

	c->settings.pad_triggers_swapped = swapped;
	ctx_unlock(CTX_SETTINGS);
}

static void set_stream(bool on)
{
	struct gui_ctx *c = ctx_lock();

	c->settings.stream = on;
	ctx_unlock(CTX_SETTINGS);
}

static void set_hibernate(bool on)
{
	struct gui_ctx *c = ctx_lock();

	c->settings.hibernate = on;
	ctx_unlock(CTX_SETTINGS);
}

/* the key ctl_backup reads when a game ends (1 when not there) */
static void set_autobackup(bool on)
{
	struct gui_ctx *c = ctx_lock();

	c->settings.autobackup = on;
	ctx_unlock(CTX_SETTINGS);
}

static void set_lock_screen(bool on)
{
	struct gui_ctx *c = ctx_lock();

	c->settings.lock_screen = on;
	ctx_unlock(CTX_SETTINGS);
}

/* 0 (never) or one of the choices of the screen settings */
static void set_auto_sleep(int minutes)
{
	struct gui_ctx *c = ctx_lock();

	c->settings.auto_sleep = minutes > 0 && minutes <= 120 ? minutes : 0;
	ctx_unlock(CTX_SETTINGS);
}

/* ---- a game's own controls: "controls.<game_key()>" in the config ------ */

#define CONTROLS_KEY "controls."

static bool game_key_ok(const char *key)
{
	size_t n = strlen(key);

	return n > 0 && n < GAME_KEY_LEN && strspn(key, "0123456789abcdef") == n;
}

/* The entry of game (added if add), NULL: none or no room */
static struct game_controls *controls_of(struct gui_ctx *c, const char *game, bool add)
{
	struct game_controls *gc;
	int i;

	for (i = 0; i < c->settings.ncontrols; i++)
		if (!strcmp(c->settings.controls[i].game, game))
			return &c->settings.controls[i];
	if (!add || c->settings.ncontrols == CONTROLS_MAX)
		return NULL;
	gc = &c->settings.controls[c->settings.ncontrols++];
	snprintf(gc->game, sizeof(gc->game), "%s", game);
	gp_remap_reset(&gc->map);
	return gc;
}

static void load_controls(const char *key, const char *value, void *ud)
{
	struct gui_ctx *c = ud;
	const char *game = key + strlen(CONTROLS_KEY);
	struct gp_remap m;
	struct game_controls *gc;

	if (!game_key_ok(game))
		return;
	gp_remap_parse(&m, value);
	if (gp_remap_is_default(&m) || !(gc = controls_of(c, game, true)))
		return;
	gc->map = m;
}

/* A change to the controls of a game, kept in the config: one of its parts,
 * or (none set) all back to the default */
struct control_change {
	int from, to;		/* a button (from >= 0) and what it is for the game */
	int axis;		/* an axis (>= 0) inverted or not */
	bool invert;
	int gyro;		/* the motion sensor (>= GP_GYRO_GAME), sens > 0 its sensitivity */
	int gyro_sens;
	int stick;		/* a stick (>= 0) and its sensitivity, percent */
	int stick_sens;
};
#define CONTROL_CHANGE_NONE { .from = -1, .axis = -1, .gyro = -2, .stick = -1 }

static void change_controls(const char *game, const struct control_change *ch)
{
	struct gui_ctx *c;
	struct game_controls *gc;
	char key[sizeof(CONTROLS_KEY) + GAME_KEY_LEN], text[256];
	bool keep, gyro_change = ch->gyro >= GP_GYRO_GAME || ch->gyro_sens > 0;
	bool one = ch->from >= 0 || ch->axis >= 0 || gyro_change || ch->stick >= 0;

	if (!game_key_ok(game) || ch->from >= GP_COUNT || ch->to < GP_NONE || ch->to >= GP_COUNT ||
	    ch->axis >= GP_AXIS_COUNT || ch->gyro > 1 || ch->gyro_sens > GP_GYRO_SENS_MAX ||
	    ch->stick >= INPUT_STICKS ||
	    (ch->stick >= 0 && (ch->stick_sens < GP_STICK_SENS_MIN || ch->stick_sens > GP_STICK_SENS_MAX)))
		return;
	c = ctx_lock();
	gc = controls_of(c, game, one);
	if (!gc) {
		ctx_unlock(0);
		if (one)
			LOGW(TAG, "no room for the controls of another game");
		return;
	}
	if (gyro_change) {
		if (ch->gyro >= GP_GYRO_GAME)
			gc->map.gyro = (int8_t)ch->gyro;
		if (ch->gyro_sens > 0)
			gc->map.gyro_sens = (uint8_t)(ch->gyro_sens < GP_GYRO_SENS_MIN ? GP_GYRO_SENS_MIN
										: ch->gyro_sens);
	} else if (ch->stick >= 0)
		gc->map.stick_sens[ch->stick] = (uint8_t)ch->stick_sens;
	else if (ch->from >= 0)
		gc->map.to[ch->from] = (int8_t)ch->to;
	else if (ch->axis >= 0 && ch->invert)
		gc->map.invert |= (uint8_t)GP_BIT(ch->axis);
	else if (ch->axis >= 0)
		gc->map.invert &= (uint8_t)~GP_BIT(ch->axis);
	else
		gp_remap_reset(&gc->map);
	keep = !gp_remap_is_default(&gc->map);
	gp_remap_format(&gc->map, text, sizeof(text));
	if (!keep)	/* the default has no entry */
		*gc = c->settings.controls[--c->settings.ncontrols];
	ctx_unlock(CTX_SETTINGS);
	snprintf(key, sizeof(key), CONTROLS_KEY "%s", game);
	if (keep)
		config_set(key, text);
	else
		config_unset(key);
}

/* ---- a game's own options: "options.<game_key()>" in the config ------- */

/*
 * "fps=30": "name=value" for each option not at the game's default, ","
 * between them (more may come; names not known are skipped); "fps=0" no
 * limit where the game has one
 */
#define OPTIONS_KEY "options."
#define FPS_LIMIT_MIN 10	/* frames a second: what a limit may be (GAME_FPS_MIN, _MAX) */
#define FPS_LIMIT_MAX 240

static bool options_default(const struct game_options *o)
{
	return o->fps_limit == GAME_OPTION_DEFAULT;
}

static struct game_options *options_of(struct gui_ctx *c, const char *game, bool add)
{
	struct game_options *o;
	int i;

	for (i = 0; i < c->settings.noptions; i++)
		if (!strcmp(c->settings.options[i].game, game))
			return &c->settings.options[i];
	if (!add || c->settings.noptions == GAME_OPTIONS_MAX)
		return NULL;
	o = &c->settings.options[c->settings.noptions++];
	memset(o, 0, sizeof(*o));
	o->fps_limit = GAME_OPTION_DEFAULT;
	snprintf(o->game, sizeof(o->game), "%s", game);
	return o;
}

static bool fps_limit_ok(int fps)
{
	return !fps || (fps >= FPS_LIMIT_MIN && fps <= FPS_LIMIT_MAX);
}

static void options_parse(struct game_options *o, const char *text)
{
	while (*text) {
		size_t l = strcspn(text, ",");

		if (!strncmp(text, "fps=", 4) && l > 4) {
			char *end;
			long fps = strtol(text + 4, &end, 10);

			if (end == text + l && fps_limit_ok((int)fps))
				o->fps_limit = (int)fps;
		}
		text += l + (text[l] == ',');
	}
}

static void load_options(const char *key, const char *value, void *ud)
{
	struct gui_ctx *c = ud;
	const char *game = key + strlen(OPTIONS_KEY);
	struct game_options o = { .fps_limit = GAME_OPTION_DEFAULT }, *go;

	if (!game_key_ok(game))
		return;
	options_parse(&o, value);
	if (options_default(&o) || !(go = options_of(c, game, true)))
		return;
	go->fps_limit = o.fps_limit;
}

/* fps: frames a second, 0 none, GAME_OPTION_DEFAULT the game's own */
static void change_fps_limit(const char *game, int fps)
{
	struct gui_ctx *c;
	struct game_options *o;
	char key[sizeof(OPTIONS_KEY) + GAME_KEY_LEN], text[64];
	bool keep;

	if (!game_key_ok(game) || (fps != GAME_OPTION_DEFAULT && !fps_limit_ok(fps)))
		return;
	c = ctx_lock();
	o = options_of(c, game, fps != GAME_OPTION_DEFAULT);
	if (!o) {
		ctx_unlock(0);
		if (fps != GAME_OPTION_DEFAULT)
			LOGW(TAG, "no room for the options of another game");
		return;
	}
	o->fps_limit = fps;
	keep = !options_default(o);
	snprintf(text, sizeof(text), "fps=%d", o->fps_limit);
	if (!keep)	/* the default has no entry */
		*o = c->settings.options[--c->settings.noptions];
	ctx_unlock(CTX_SETTINGS);
	snprintf(key, sizeof(key), OPTIONS_KEY "%s", game);
	if (keep)
		config_set(key, text);
	else
		config_unset(key);
}

/* ---- the settings of games from a file (ACT_IMPORT_SETTINGS) ---------- */

#define IMPORT_MAX 64	/* games of one file */

struct import {
	char games[IMPORT_MAX][GAME_KEY_LEN];
	int n;
};

static bool import_game(struct import *im, const char *game)
{
	if (!game_key_ok(game))
		return false;
	for (int i = 0; i < im->n; i++)
		if (!strcmp(im->games[i], game))
			return true;
	if (im->n == IMPORT_MAX)
		return false;
	snprintf(im->games[im->n++], GAME_KEY_LEN, "%s", game);
	return true;
}

static char *trim(char *s)
{
	char *e;

	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r'))
		*--e = '\0';
	return s;
}

static bool imported(const struct import *im, const char *game)
{
	for (int i = 0; i < im->n; i++)
		if (!strcmp(im->games[i], game))
			return true;
	return false;
}

/* A "key=value" line of the file into *k, *v; false: none (blank, comment, section) */
static bool import_line(char *line, char **k, char **v)
{
	char *key = trim(line), *eq = strchr(key, '=');

	if (!*key || *key == '#' || *key == ';' || *key == '[' || !eq)
		return false;
	*eq = '\0';
	*k = trim(key);
	*v = trim(eq + 1);
	return true;
}

/* The game a key of the file is about, NULL none */
static const char *import_key_game(const char *k)
{
	if (!strncmp(k, CONTROLS_KEY, strlen(CONTROLS_KEY)))
		return k + strlen(CONTROLS_KEY);
	if (!strncmp(k, OPTIONS_KEY, strlen(OPTIONS_KEY)))
		return k + strlen(OPTIONS_KEY);
	return NULL;
}

/*
 * The games the file names ("game=<key>", "controls.<key>=", "options.<key>=")
 * lose their own controls and options, then get the file's: nothing else of
 * the settings changes, whatever else the file says.
 * The file is taken first (renamed to FILE.taken: who wrote it can still
 * take it back by removing FILE, then nothing happens); FILE.taken is
 * removed once the settings are in (their file is written a second later),
 * renamed to FILE.bad if they could not be: the writer knows which
 */
static void import_settings(const char *file)
{
	struct import im = { 0 };
	struct import_out { char key[sizeof(CONTROLS_KEY) + GAME_KEY_LEN]; char text[256]; } *out;
	char line[512], *k, *v, path[PATH_MAX], bad[PATH_MAX];
	struct gui_ctx *c;
	FILE *f;
	int i, n_out = 0, lines = 0;

	if (snprintf(path, sizeof(path), "%s.taken", file) >= (int)sizeof(path) ||
	    snprintf(bad, sizeof(bad), "%s.bad", file) >= (int)sizeof(bad)) {
		LOGW(TAG, "import %s: the name is too long", file);
		return;
	}
	if (rename(file, path) < 0) {
		LOGW(TAG, "import %s: %s", file, errno == ENOENT ? "taken back" : strerror(errno));
		return;
	}
	f = fopen(path, "r");
	if (!f) {
		LOGW(TAG, "import %s: cannot be read", path);
		rename(path, bad);
		return;
	}
	while (fgets(line, sizeof(line), f)) {
		const char *game;

		if (!import_line(line, &k, &v))
			continue;
		game = !strcmp(k, "game") ? v : import_key_game(k);
		if (!game || !import_game(&im, game))
			LOGW(TAG, "import %s: %s left out", path, k);
	}
	out = im.n ? calloc(2 * (size_t)im.n, sizeof(*out)) : NULL;
	if (!out) {
		fclose(f);
		LOGW(TAG, "import %s: %s", path, im.n ? "no memory" : "no games in it");
		rename(path, bad);
		return;
	}
	/* those games' entries go, then the file's come in */
	c = ctx_lock();
	for (i = 0; i < im.n; i++) {
		struct game_controls *gc = controls_of(c, im.games[i], false);
		struct game_options *o = options_of(c, im.games[i], false);

		if (gc)
			*gc = c->settings.controls[--c->settings.ncontrols];
		if (o)
			*o = c->settings.options[--c->settings.noptions];
	}
	rewind(f);
	while (fgets(line, sizeof(line), f)) {
		const char *game;

		if (!import_line(line, &k, &v) || !(game = import_key_game(k)) || !imported(&im, game))
			continue;
		if (k[0] == 'c')
			load_controls(k, v, c);
		else
			load_options(k, v, c);
		lines++;
	}
	fclose(f);
	/* the settings file as the context now says of those games */
	for (i = 0; i < im.n; i++) {
		struct game_controls *gc = controls_of(c, im.games[i], false);
		struct game_options *o = options_of(c, im.games[i], false);

		snprintf(out[n_out].key, sizeof(out[0].key), CONTROLS_KEY "%s", im.games[i]);
		if (gc)
			gp_remap_format(&gc->map, out[n_out].text, sizeof(out[0].text));
		n_out++;
		snprintf(out[n_out].key, sizeof(out[0].key), OPTIONS_KEY "%s", im.games[i]);
		if (o)
			snprintf(out[n_out].text, sizeof(out[0].text), "fps=%d", o->fps_limit);
		n_out++;
	}
	ctx_unlock(CTX_SETTINGS);
	for (i = 0; i < n_out; i++) {
		if (out[i].text[0])
			config_set(out[i].key, out[i].text);
		else
			config_unset(out[i].key);
	}
	free(out);
	unlink(path);
	LOGI(TAG, "import %s: %d games, %d settings", file, im.n, lines);
}

static int settings_init(const struct control_env *env)
{
	const char *lang = env->lang && *env->lang ? env->lang : config_get("lang");
	const char *recent = config_get("recent");
	const char *triggers = config_get("pad_triggers");

	set_lang(lang ? lang : "en");
	set_recent(recent ? recent : "");
	set_game_hint(config_get_int("game_hint", 0));
	set_pad_triggers(triggers && !strcmp(triggers, "swapped"));
	set_stream(config_get_int("stream", 0));
	set_hibernate(config_get_int("hibernate", 1));
	set_lock_screen(config_get_int("lock_screen", 1));
	set_autobackup(config_get_int("autobackup", 1));
	set_auto_sleep(config_get_int("auto_sleep", 0));
	config_each(CONTROLS_KEY, load_controls, ctx_lock());
	ctx_unlock(CTX_SETTINGS);
	config_each(OPTIONS_KEY, load_options, ctx_lock());
	ctx_unlock(CTX_SETTINGS);
	return 0;
}

static void settings_action(const struct gui_action *a)
{
	char list[sizeof(((struct gui_ctx *)0)->settings.recent)];

	if (a->type == ACT_SET_GAME_HINT) {
		set_game_hint(a->arg);
		config_set_int("game_hint", !!a->arg);
		return;
	}
	if (a->type == ACT_SET_PAD_TRIGGERS) {
		set_pad_triggers(a->arg);
		config_set("pad_triggers", a->arg ? "swapped" : "normal");
		return;
	}
	if (a->type == ACT_SET_STREAM) {
		set_stream(a->arg);
		config_set_int("stream", !!a->arg);
		return;
	}
	if (a->type == ACT_SET_HIBERNATE) {
		set_hibernate(a->arg);
		config_set_int("hibernate", !!a->arg);
		return;
	}
	if (a->type == ACT_SET_AUTOBACKUP) {
		set_autobackup(a->arg);
		config_set_int("autobackup", !!a->arg);
		return;
	}
	if (a->type == ACT_SET_LOCK_SCREEN) {
		set_lock_screen(a->arg);
		config_set_int("lock_screen", !!a->arg);
		return;
	}
	if (a->type == ACT_SET_AUTO_SLEEP) {
		set_auto_sleep(a->arg);
		config_set_int("auto_sleep", a->arg);
		return;
	}
	if (a->type == ACT_SET_CONTROL || a->type == ACT_SET_INVERT || a->type == ACT_SET_GYRO ||
	    a->type == ACT_SET_STICK_SENS || a->type == ACT_RESET_CONTROLS) {
		struct control_change ch = CONTROL_CHANGE_NONE;

		if (a->type == ACT_SET_CONTROL) {
			ch.from = ACT_CONTROL_FROM(a->arg);
			ch.to = ACT_CONTROL_TO(a->arg);
		} else if (a->type == ACT_SET_INVERT) {
			ch.axis = ACT_INVERT_AXIS(a->arg);
			ch.invert = ACT_INVERT_ON(a->arg);
		} else if (a->type == ACT_SET_GYRO) {
			ch.gyro = ACT_GYRO_ON(a->arg);
			ch.gyro_sens = ACT_GYRO_SENS(a->arg);
		} else if (a->type == ACT_SET_STICK_SENS) {
			ch.stick = ACT_STICK_SENS_STICK(a->arg);
			ch.stick_sens = ACT_STICK_SENS_PERCENT(a->arg);
		}
		change_controls(a->str, &ch);
		return;
	}
	if (a->type == ACT_SET_FPS_LIMIT) {
		change_fps_limit(a->str, a->arg);
		return;
	}
	if (a->type == ACT_IMPORT_SETTINGS) {
		if (a->data)
			import_settings(a->data);
		return;
	}
	if (!a->str[0] || strchr(a->str, ','))
		return;
	if (a->type == ACT_SET_LANG) {
		set_lang(a->str);
		config_set("lang", a->str);
	} else if (a->type == ACT_GAME_PLAYED) {
		recent_put(list, sizeof(list), config_get("recent"), a->str);
		set_recent(list);
		config_set("recent", list);
	}
}

const struct control_ops ctl_settings = {
	.name = "settings",
	.init = settings_init,
	.on_action = settings_action,
};
