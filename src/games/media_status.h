/*
 * Between bare_app's media screen (screens/media.c) and the player,
 * bare_app_media (ports/media): what the player is showing, in the user
 * part of the frames' memory (game_shm_user(), game_ipc.h). The player
 * writes it, bare_app reads it: seq is odd while it is being written, so
 * a copy taken between two equal even values of it is whole
 * (media_status_read()).
 *
 * The buttons go the other way as a game's (GAME_MSG_BUTTON); B and the
 * triggers stay with bare_app (back, the volume).
 *
 * Also which files are shown at all (media_kind_of()), for the file
 * manager and for the player's previous and next file.
 *
 * Compiled into the player, which links FFmpeg, so under the MIT licence
 * as game_ipc.h is.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include "game_ipc.h"

#define MEDIA_STATUS_MAGIC 0x4149444du	/* "MDIA" */

enum media_kind {
	MEDIA_NONE,
	MEDIA_IMAGE,	/* a picture: fit, zoom, turn */
	MEDIA_VIDEO,	/* moving pictures, with or without sound */
	MEDIA_AUDIO,	/* sound (its cover picture, if it has one) */
};

enum media_state {
	MEDIA_OPENING,
	MEDIA_PLAYING,	/* an image: shown */
	MEDIA_PAUSED,
	MEDIA_ENDED,	/* at the end: A plays it again */
	MEDIA_ERROR,	/* error says why; only B (back) does something */
};

struct media_status {
	uint32_t magic;
	GAME_ATOMIC(uint32_t) seq;
	uint32_t kind, state;
	int64_t pos_ms, dur_ms;		/* where it plays, how long it is (-1: not known) */
	uint32_t width, height;		/* the picture as it is (0: none) */
	uint32_t zoom_pct;		/* an image: of its size; 0 while it fits the screen */
	uint32_t index, count;		/* the file among the directory's files it steps through (from 1) */
	char path[1024];
	char title[256];		/* "artist - title" of the file's tags, "" none */
	char error[128];
};

_Static_assert(GAME_SHM_USER + sizeof(struct media_status) <= GAME_SHM_HEADER,
	       "media_status does not fit in the header");

/* A whole copy of what the player last wrote; false if there is none */
static inline bool media_status_read(const struct media_status *s, struct media_status *out)
{
	for (int tries = 0; tries < 8; tries++) {
		uint32_t a = atomic_load(&((struct media_status *)s)->seq);

		if (a & 1)
			continue;
		memcpy(out, (const void *)s, sizeof(*out));
		if (atomic_load(&((struct media_status *)s)->seq) == a)
			return out->magic == MEDIA_STATUS_MAGIC;
	}
	return false;
}

/* What a file is by the end of its name: the ones the viewer opens */
static inline enum media_kind media_kind_of(const char *name)
{
	static const char *const images[] = {
		"jpg", "jpeg", "png", "bmp", "webp", "tga", "tif", "tiff", "pcx", "ppm", "pgm", NULL,
	};
	static const char *const videos[] = {
		"mp4", "m4v", "mkv", "webm", "avi", "mov", "mpg", "mpeg", "ts", "m2ts", "mts", "vob",
		"flv", "wmv", "asf", "3gp", "ogv", "gif", "bik", "smk", "mve", "roq", NULL,
	};
	static const char *const sounds[] = {
		"mp3", "ogg", "oga", "opus", "flac", "wav", "m4a", "aac", "wma", "mka", "ape", "wv",
		"mp2", "ac3", "aiff", "aif", "au", "voc", NULL,
	};
	static const char *const *const kinds[] = { images, videos, sounds };
	const char *dot = strrchr(name, '.');

	if (!dot || !dot[1])
		return MEDIA_NONE;
	for (int k = 0; k < 3; k++)
		for (int i = 0; kinds[k][i]; i++)
			if (!strcasecmp(dot + 1, kinds[k][i]))
				return (enum media_kind)(MEDIA_IMAGE + k);
	return MEDIA_NONE;
}
