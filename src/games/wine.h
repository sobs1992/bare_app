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
