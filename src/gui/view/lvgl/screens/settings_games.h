/*
 * Settings > Games: the space and every game with its size
 * (screens/settings_games.c). In the settings' panel: built with the
 * category, freed when another one is shown or the screen goes; back():
 * the focus to the categories (Left, B).
 */
#pragma once

#include <stdint.h>

#include "../widget.h"

struct sgames;
struct sgames *sgames_build(lv_obj_t *panel, lv_group_t *group, void (*back)(void *ud), void *ud);
/* The game whose data was opened from the list, focused again (deleted: the
 * one now in its place); false if none */
bool sgames_focus_kept(struct sgames *g);
void sgames_update(struct sgames *g, const struct gui_ctx *c, uint32_t changed);
void sgames_free(struct sgames *g);
/* A game's folder deleted by bare_app (the options): its size forgotten, the
 * others kept */
void sgames_deleted(const char *path, uint64_t before);
/* The card's writers' stamp now (taken before a delete: sgames_deleted()) */
uint64_t sgames_card_stamp(void);
