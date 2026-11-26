/*
 * A recipe's layer (docs/web-service-plan.md, stage 3): a game's ini
 * (<game>/wine.ini, game.ini) and the player's changes kept beside it on
 * the card (<recipes>/<folder>/wine.ini), outside the game's directory, so
 * that installing the game again keeps them. The layer is merged over the
 * game's ini:
 *   - a key of its own (mode, exe, [keys] a, [labels.ru] x...) replaces
 *     the game's; keys are compared in any case, as both readers do
 *     (bare_app's ini.c and bare_app_wine);
 *   - a key the readers take more than once (INI_LAYER_LISTS: reg, modes,
 *     saves, needs, before the first section) is a list: its first line
 *     in the layer drops all of the game's lines of it, the layer's lines
 *     make the list again;
 *   - an empty value ("b =") drops the game's key (a list: no lines at all);
 *   - sections and keys nobody here knows go through as they are (by key):
 *     their reader decides.
 * The merge is written into one file (the effective ini, "; merged by
 * bare_app from <base> + <layer>" at its top), which is what bare_app then
 * reads too, so that the menu and the game see the same values.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define INI_LAYER_LISTS "reg", "modes", "saves", "needs"

enum ini_layer_state {
	INI_LAYER_NONE,		/* no layer: the game's ini as it is */
	INI_LAYER_APPLIED,	/* merged (and written, if a file was asked for) */
	INI_LAYER_BROKEN,	/* there, but not text of ini lines (or not written), or the
				 * game's ini has a line longer than the readers take
				 * (1000 bytes, a warning in the log): not used */
};

/*
 * base, then layer over it if that file is there (layer NULL: none), each
 * value through cb (may be NULL) as ini_read() gives them. out: the effective file
 * written for an applied layer (atomically: a temporary and rename), and
 * removed otherwise, so a stale one never stays; NULL: none written.
 * Without a layer applied cb gets base exactly as ini_read() reads it.
 * *state (may be NULL) says what came of the layer, err (may be NULL)
 * why it is broken. -1 if base cannot be read (errno), else 0.
 */
int ini_layer_read(const char *base, const char *layer, const char *out,
		   bool (*cb)(const char *section, const char *key, const char *value, void *ud), void *ud,
		   enum ini_layer_state *state, char *err, size_t err_size);

/* Whether path is a layer the merge takes: text of "key = value" lines,
 * "[section]" headers, comments; why not into err. */
bool ini_layer_check(const char *path, char *err, size_t err_size);

/* The directories made for path's file (mkdir -p of its parents, 0755) */
int ini_layer_mkdirs(const char *path);
