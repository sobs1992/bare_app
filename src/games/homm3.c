/*
 * Heroes of Might and Magic III (GAME_HOMM3): VCMI's client (SDK package
 * vcmi, GPLv2) built with its bare_app link. VCMI draws in software into
 * an SDL window kept in memory (dummy video driver) and sends it fitted to
 * the frame as the platform's "homm3.view" says, or a 1:1 part of it around
 * the cursor; the gamepad drives it as an SDL game controller, laid out
 * alike on every board (homm3_label()).
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/log.h"
#include "game.h"
#include "hal/platform.h"

#define TAG "homm3"

/*
 * homm3.view, how VCMI fills the frame:
 *   double  (default) drawn at twice the frame, taken 2:1 or as a 1:1
 *           magnifier (L1)
 *   native  1:1: VCMI's screen the frame's size, at least the 800x600 its
 *           windows need; the frame is the part the cursor points at
 *   fit     the same screen whole in the frame, each axis by itself
 *           (854x480: 854x600 squashed down only), L1 a 1:1 magnifier
 */
static bool opt_is(const struct platform *pf, const char *key, const char *value)
{
	const char *v = platform_opt(pf, key);

	return v && !strcmp(v, value);
}

/* VCMI looks for the game in <dir>/vcmi of each $XDG_DATA_DIRS entry: this
 * directory gets the link vcmi -> the game directory */
#define LINK_DIR "/tmp/bare_app_homm3"

/* Game directory (Data, Maps, Mp3, Mods) */
static const char *homm3_game(void)
{
	return game_setting("BARE_APP_HOMM3_GAME", CONFIG_GAME_HOMM3_GAME);
}

/* Saved games in <data>/vcmi, settings in <data>/config/vcmi */
static const char *homm3_data(void)
{
	return game_setting("BARE_APP_HOMM3_DATA", CONFIG_GAME_HOMM3_DATA);
}

static const char *homm3_missing(int entry)
{
	static char path[PATH_MAX];

	(void)entry;
	if (access(CONFIG_GAME_HOMM3_PROGRAM, X_OK) < 0)
		return CONFIG_GAME_HOMM3_PROGRAM;
	snprintf(path, sizeof(path), "%s/Data", homm3_game());
	if (access(path, R_OK) < 0)
		return path;
	return NULL;
}

static int game_link(void)
{
	if (mkdir(LINK_DIR, 0755) < 0 && errno != EEXIST)
		return -1;
	unlink(LINK_DIR "/vcmi");
	return symlink(homm3_game(), LINK_DIR "/vcmi");
}

/* The language: VCMI's and its mods' texts; the original game's are in
 * the language of its data */
static struct game_proc *homm3_start(int entry, const struct game_env *ge)
{
	char *const argv[] = { (char *)"vcmiclient", (char *)"--nointro", NULL };
	const char *missing = homm3_missing(entry);
	struct game_vars env = { 0 };
	char alsa[32];

	if (missing) {
		LOGE(TAG, "%s: %s", missing, strerror(ENOENT));
		errno = ENOENT;
		return NULL;
	}
	if (game_link() < 0) {
		LOGE(TAG, "%s/vcmi: %s", LINK_DIR, strerror(errno));
		return NULL;
	}
	game_vars_add(&env, "SDL_VIDEODRIVER=dummy");
	/* SIGTERM ends the game; SDL would turn it into "quit?" */
	game_vars_add(&env, "SDL_NO_SIGNAL_HANDLERS=1");
	game_vars_add(&env, "XDG_DATA_DIRS=" LINK_DIR);
	game_vars_add(&env, "XDG_DATA_HOME=%s", homm3_data());
	game_vars_add(&env, "XDG_CONFIG_HOME=%s/config", homm3_data());
	game_vars_add(&env, "XDG_CACHE_HOME=%s/cache", homm3_data());
	/* VCMI's link turns it into its own language setting */
	game_vars_add(&env, "BARE_APP_LANG=%s", ge->lang);
	game_vars_sdl_audio(&env, ge->pcm, alsa, sizeof(alsa));
	if (opt_is(ge->pf, "homm3.view", "native"))
		game_vars_add(&env, "BARE_APP_VCMI_NATIVE=1");
	else if (opt_is(ge->pf, "homm3.view", "fit"))
		game_vars_add(&env, "BARE_APP_VCMI_FIT=1");
	/* VCMI's keys of a handheld (patches 0010, 0018; named after the GO
	 * Ultra, the first to have them): L2 and R2 the game's, a right stick
	 * the D-pad. The volume is the quick menu's (F6) where the device has
	 * no keys for it (the GO Advance) */
	game_vars_add(&env, "BARE_APP_VCMI_KEYS=ogu");
	struct game_spawn s = { .log = ge->log, .path = CONFIG_GAME_HOMM3_PROGRAM, .argv = argv, .env = env.v,
				.dir = homm3_data(), .width = ge->width, .height = ge->height,
				/* a USB keyboard and mouse as they are (VCMI patch 0012) */
				.keyboard = true, .mouse = true };

	LOGI(TAG, "game %s, data %s, sound %s, language %s", homm3_game(), homm3_data(),
	     alsa[0] ? alsa : "off", ge->lang);
	return game_proc_start(&s);
}

/* F5, as in every game (F1 is the game's options) */
static enum gp_button homm3_minimize(const struct platform *pf)
{
	(void)pf;
	return GP_F5;
}

/* What its buttons do: VCMI's bare_app platform (package vcmi, patches 0001,
 * 0016, 0017, 0018), alike on every board: the row of F keys (F1 the game's
 * options, as in every game), L2 waits, R2 casts, a right stick scrolls as
 * the D-pad, whose Up and Down choose a list's row */
static const char *homm3_label(int entry, int c, const struct platform *pf)
{
	static const enum str_id common[GAME_CONTROLS] = {
		[GP_UP] = S_H3_SCROLL_ROWS, [GP_DOWN] = S_H3_SCROLL_ROWS, [GP_LEFT] = S_CTL_SCROLL,
		[GP_RIGHT] = S_CTL_SCROLL, [GP_A] = S_CTL_LCLICK, [GP_Y] = S_H3_RCLICK,
		[GP_B] = S_H3_CANCEL, [GP_X] = S_H3_HERO_OK, [GP_R1] = S_H3_NEXT_HERO,
		[GP_L1] = S_CTL_MAGNIFY, [GP_L2] = S_H3_WAIT, [GP_R2] = S_H3_SPELL,
		[GP_SELECT] = S_H3_CANCEL, [GP_START] = S_H3_OPTIONS,
		[GAME_STICK_LEFT] = S_CTL_CURSOR, [GAME_STICK_RIGHT] = S_CTL_SCROLL,
	};
	static const enum str_id f_row[GP_F6 - GP_F1 + 1] = {
		S_H3_OPTIONS, S_H3_CTRL, S_H3_SHIFT, S_H3_END_TURN,
	};
	enum str_id s = 0;

	(void)entry;
	(void)pf;
	if (c < 0 || c >= GAME_CONTROLS)
		return NULL;
	if (c >= GP_F1 && c <= GP_F6)
		s = f_row[c - GP_F1];
	else
		s = common[c];
	/* 0 is a string too: only the ones set above */
	return s ? tr(s) : NULL;
}

/* <game directory>/cover.png */
static void homm3_info(int entry, struct game_info *gi)
{
	static char cover[PATH_MAX];

	(void)entry;
	gi->cover = game_cover_in(cover, sizeof(cover), homm3_game());
}

/* Its files: the game's directory; VCMI's saved games, settings and cache
 * under its XDG directories (homm3_start()) */
static void homm3_storage(int entry, struct game_storage *st)
{
	(void)entry;
	snprintf(st->files, sizeof(st->files), "%s", homm3_game());
	game_storage_add(st, "%s/vcmi", homm3_data());
	game_storage_add(st, "%s/config/vcmi", homm3_data());
	game_storage_add(st, "%s/cache/vcmi", homm3_data());
}

const struct game_def game_homm3 = {
	.id = "homm3",
	.title = S_HOMM3,
	.hint = S_HOMM3_HINT,
	/* L2 and R2 are the game's (wait, cast a spell) */
	.trigger_volume = false,
	/* a game of turns: the map scrolls as well at 30 */
	.fps_limit = 30,
	.info = homm3_info,
	.missing = homm3_missing,
	.watch = homm3_game,
	.start = homm3_start,
	.minimize_for = homm3_minimize,
	.label = homm3_label,
	.storage = homm3_storage,
};
