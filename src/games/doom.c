/*
 * Doom (GAME_DOOM): bare_app_doom next to this program (ports/doom:
 * doomgeneric, GPLv2). It keeps its state in globals and leaves with
 * exit(), so a process is also the only way to restart the engine.
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/log.h"
#include "game.h"
#include "hal/platform.h"

#define TAG "doom"
#define GAME "bare_app_doom"

/* IWADs looked for in CONFIG_GAME_DOOM_GAME, the full games first */
static const char *const iwads[] = {
	"doom2.wad", "plutonia.wad", "tnt.wad", "doom.wad",
	"freedoom2.wad", "freedoom1.wad", "doom1.wad",
};

/* $BARE_APP_DOOM_WAD, else the first known IWAD in CONFIG_GAME_DOOM_GAME,
 * else CONFIG_GAME_DOOM_WAD */
static const char *doom_wad(void)
{
	static char path[PATH_MAX];
	const char *env = game_setting("BARE_APP_DOOM_WAD", NULL);

	if (env)
		return env;
	for (size_t i = 0; CONFIG_GAME_DOOM_GAME[0] && i < sizeof(iwads) / sizeof(iwads[0]); i++) {
		snprintf(path, sizeof(path), "%s/%s", CONFIG_GAME_DOOM_GAME, iwads[i]);
		if (access(path, R_OK) == 0)
			return path;
	}
	return CONFIG_GAME_DOOM_WAD;
}

static const char *doom_missing(int entry)
{
	(void)entry;
	return access(doom_wad(), R_OK) == 0 ? NULL : doom_wad();
}

/* Where the IWADs are looked for (the rootfs' shareware one does not come and go) */
static const char *doom_watch(void)
{
	return CONFIG_GAME_DOOM_GAME;
}

static struct game_proc *doom_start(int entry, const struct game_env *ge)
{
	const char *pcm = ge->pcm;
	char game[PATH_MAX], dir[PATH_MAX];
	char *const argv[] = { (char *)GAME, (char *)"-iwad", (char *)doom_wad(),
			       (char *)(pcm ? "-pcm" : "-nosound"), (char *)pcm, NULL };
	/* the GO Advance's one stick turns and walks (ports/doom/doom_main.c) */
	static const char *const one_stick[] = { "DOOM_ONE_STICK=1", NULL };
	struct game_spawn s = { .log = ge->log, .path = game, .argv = argv, .dir = dir,
				.env = platform_opt(ge->pf, "doom.sticks") &&
				       !strcmp(platform_opt(ge->pf, "doom.sticks"), "one") ? one_stick : NULL,
				.width = ge->width, .height = ge->height, .mouse = true };

	(void)entry;
	if (access(doom_wad(), R_OK) < 0) {
		LOGE(TAG, "IWAD %s: %s", doom_wad(), strerror(errno));
		errno = ENOENT;
		return NULL;
	}
	if (game_proc_sibling(GAME, game, sizeof(game)) < 0 || access(game, X_OK) < 0) {
		LOGE(TAG, "no %s next to this program", GAME);
		errno = ENOENT;
		return NULL;
	}
	/* config and saves go to "." */
	if (game_proc_mkdir(CONFIG_GAME_DOOM_DIR, dir, sizeof(dir)) < 0) {
		LOGE(TAG, "%s: %s", dir, strerror(errno));
		return NULL;
	}
	LOGI(TAG, "-iwad %s, sound %s", doom_wad(), pcm ? pcm : "off");
	return game_proc_start(&s);
}

/* <CONFIG_GAME_DOOM_GAME>/cover.png */
static void doom_info(int entry, struct game_info *gi)
{
	static char cover[PATH_MAX];

	(void)entry;
	gi->cover = game_cover_in(cover, sizeof(cover), CONFIG_GAME_DOOM_GAME);
}

/* What its buttons do: ports/doom/doom_main.c key_for(), laid out as the
 * SDK's other shooters (DOOM 3's); the left stick walks and strafes, the
 * right one turns (the GO Advance's one stick turns and walks) */
static const char *doom_label(int entry, int c, const struct platform *pf)
{
	static const enum str_id what[GAME_CONTROLS] = {
		[GP_UP] = S_DOOM_FORWARD, [GP_DOWN] = S_DOOM_BACK,
		[GP_LEFT] = S_DOOM_STRAFE_L, [GP_RIGHT] = S_DOOM_STRAFE_R,
		[GP_A] = S_DOOM_USE, [GP_B] = S_DOOM_RUN, [GP_R1] = S_DOOM_FIRE,
		[GP_L2] = S_DOOM_PREV_WEAPON, [GP_R2] = S_DOOM_WEAPON, [GP_Y] = S_DOOM_MAP,
		[GP_SELECT] = S_DOOM_MAP, [GP_START] = S_DOOM_MENU, [GP_F1] = S_DOOM_MENU,
		[GP_F2] = S_DOOM_QUICK_LOAD, [GP_F3] = S_DOOM_QUICK_SAVE, [GP_F4] = S_DOOM_MAP,
		[GAME_STICK_LEFT] = S_DOOM_MOVE, [GAME_STICK_RIGHT] = S_DOOM_TURN,
	};
	const char *sticks = platform_opt(pf, "doom.sticks");

	(void)entry;
	if (c == GAME_STICK_LEFT && sticks && !strcmp(sticks, "one"))
		return tr(S_DOOM_TURN_WALK);
	/* 0 is a string too: only the ones set above */
	return c >= 0 && c < GAME_CONTROLS && what[c] ? tr(what[c]) : NULL;
}

/* The GO Advance's one stick turns and walks */
static enum str_id doom_hint(const struct platform *pf)
{
	const char *sticks = platform_opt(pf, "doom.sticks");

	return sticks && !strcmp(sticks, "one") ? S_DOOM_HINT_ONE : S_DOOM_HINT;
}

/* Its IWAD is in the image (or BARE_APP_DOOM_WAD's): no files to delete;
 * its saved games and settings in its directory */
static void doom_storage(int entry, struct game_storage *st)
{
	const char *home = getenv("HOME");

	(void)entry;
	if (!strncmp(CONFIG_GAME_DOOM_DIR, "~/", 2))
		game_storage_add(st, "%s/%s", home && *home ? home : "/tmp", CONFIG_GAME_DOOM_DIR + 2);
	else
		game_storage_add(st, "%s", CONFIG_GAME_DOOM_DIR);
}

const struct game_def game_doom = {
	.id = "doom",
	.title = S_DOOM,
	.hint = S_DOOM_HINT,
	.missing_fmt = S_DOOM_NO_WAD_FMT,
	/* L2 and R2 change the weapon */
	.trigger_volume = false,
	/* a count turns Doom by 8 of the 65536 of a circle (mouse sensitivity 5) */
	.gyro_on = true,
	.gyro_counts = 65536.0f / 8 / 360,
	/* its own 35 tics a second: no frame is new between them, and fewer
	 * would show the tics unevenly */
	.fps_limit = 35,
	.info = doom_info,
	.missing = doom_missing,
	.watch = doom_watch,
	.start = doom_start,
	.hint_for = doom_hint,
	.label = doom_label,
	.storage = doom_storage,
};
