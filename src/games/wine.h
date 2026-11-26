/* Windows games (wine.c): what is not a game_def's */
#pragma once

#include <stdbool.h>
#include <stddef.h>

/*
 * The file entry's bare_app_wine is started with (BARE_APP_WINE_INI): the
 * effective ini of the recipe's layer merged into its wine.ini, as the
 * last scan or game_def.layer() left it, into buf. false: none (no layer
 * applied: bare_app_wine reads the game's wine.ini, as before layers).
 */
bool wine_effective_ini(int entry, char *buf, size_t size);

/*
 * What entry's bare_app_wine is started with besides ours (the prefix, its
 * cache, Wine's programs, the effective ini; ALSA_CARD and ALSA_PCM_DEVICE
 * of game_env.pcm: the sound where bare_app sends the games'; on the
 * loopback (game_env.loop) ALSA_CONFIG_PATH, BARE_APP_WINE_ALSA or
 * <share>/wine-alsa.conf: 10 ms periods instead of the loopback's 21)
 */
struct game_env;
struct game_vars;
void wine_vars(int entry, const struct game_env *ge, struct game_vars *env);
