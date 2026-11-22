/*
 * Settings kept in the config file (CTX_SETTINGS): the UI language, the
 * games in the order they were played, the controls hint at a game's
 * start, the stream, sleeping by hibernation, each game's own controls
 * ("controls.<game_key()>") and options ("options.<game_key()>").
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static int settings_init(const struct control_env *env)
{
	const char *lang = env->lang && *env->lang ? env->lang : config_get("lang");
	const char *recent = config_get("recent");

	set_lang(lang ? lang : "en");
	set_recent(recent ? recent : "");
	set_game_hint(config_get_int("game_hint", 0));
	set_stream(config_get_int("stream", 0));
	set_hibernate(config_get_int("hibernate", 1));
	set_lock_screen(config_get_int("lock_screen", 1));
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
