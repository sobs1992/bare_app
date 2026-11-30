/*
 * The media viewer's player (SCREEN_MEDIA): bare_app_media next to this
 * program (ports/media) with the file media_select() named, as a game in
 * the video layer. Not one of games[]: the file manager opens it. Its
 * sound goes where the games' goes ($BARE_APP_MEDIA_PCM: an ALSA device
 * name instead, "" none).
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "core/log.h"
#include "game.h"

#define TAG "media"
#define PLAYER "bare_app_media"

static char media_path[PATH_MAX];

void media_select(const char *path)
{
	snprintf(media_path, sizeof(media_path), "%s", path);
}

const char *media_selected(void)
{
	return media_path;
}

static const char *media_missing(int entry)
{
	static char path[PATH_MAX];

	(void)entry;
	if (game_proc_sibling(PLAYER, path, sizeof(path)) < 0)
		return PLAYER;
	return access(path, X_OK) == 0 ? NULL : path;
}

static struct game_proc *media_start(int entry, const struct game_env *ge)
{
	char player[PATH_MAX], alsa[64] = "", dir[PATH_MAX];
	const char *pcm = game_setting("BARE_APP_MEDIA_PCM", NULL);
	char *argv[5];
	int n = 0;
	struct game_spawn s = { .path = player, .argv = argv, .dir = dir,
				.width = ge->width, .height = ge->height };

	(void)entry;
	if (!media_path[0]) {
		errno = EINVAL;
		return NULL;
	}
	if (game_proc_sibling(PLAYER, player, sizeof(player)) < 0 || access(player, X_OK) < 0) {
		LOGE(TAG, "no %s next to this program", PLAYER);
		errno = ENOENT;
		return NULL;
	}
	if (!pcm && ge->pcm && game_proc_alsa_out(ge->pcm, game_alsa_prefix(ge), alsa, sizeof(alsa)) == 0)
		pcm = alsa;
	argv[n++] = (char *)PLAYER;
	if (pcm && *pcm) {
		argv[n++] = (char *)"-pcm";
		argv[n++] = (char *)pcm;
	}
	argv[n++] = media_path;
	argv[n] = NULL;
	snprintf(dir, sizeof(dir), "/");
	LOGI(TAG, "%s, sound %s", media_path, pcm && *pcm ? pcm : "off");
	return game_proc_start(&s);
}

const struct game_def game_media = {
	.id = "media",
	.title = S_MEDIA,
	.missing = media_missing,
	.start = media_start,
};
