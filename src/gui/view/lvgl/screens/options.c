/*
 * A game's own options (SCREEN_OPTIONS, for the game of
 * view_game_selected(); Y on its tile in the home menu opens it).
 *
 * The frame limit: at most so many frames a second, or none. Each game
 * has one of its own by default (game_fps_limit(): what suits it on the
 * device, from its game_def or its wine.ini / game.ini "fps_limit"); Left
 * and Right go through the limits, A to the next one, X back to the
 * game's. A limit other than the game's is in the accent colour and kept
 * in the config (ACT_SET_FPS_LIMIT, ctx settings.options); the game's
 * screen gives it to the game at once (screens/game.c), a minimised one
 * when it comes back.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "games/game.h"
#include "gui/action.h"

/* The frame limits to choose from, in the order Right goes (more frames,
 * then none), the game's own put in among them if it is not one */
static const int fps_choices[] = { 20, 30, 35, 40, 50, 60, 0 };
#define FPS_CHOICES ((int)(sizeof(fps_choices) / sizeof(fps_choices[0])))

struct options {
	struct game_ref game;
	char key[GAME_KEY_SIZE];
	lv_obj_t *list, *footer;
	lv_obj_t *fps_row, *fps_value;
	int fps_default;		/* game_fps_limit() */
	int choices[FPS_CHOICES + 1], n_choices;
	int fps, fps_shown;		/* the limit, the one shown (-1 nothing yet) */
	int own_shown;			/* ctx_fps_limit_own() shown, -1 nothing yet */
	lv_group_t *group;		/* the screen's */
};

static void set_fps(struct options *o, int fps)
{
	/* the game's own: no entry of the options */
	gui_action_post_str_arg(ACT_SET_FPS_LIMIT, o->key, fps == o->fps_default ? GAME_OPTION_DEFAULT : fps);
}

/* The limit after (dir 1) or before (-1) the one now */
static int next_fps(const struct options *o, int dir)
{
	int i;

	for (i = 0; i < o->n_choices && o->choices[i] != o->fps; i++)
		;
	if (i == o->n_choices)	/* not one of them (the config): from none */
		i = o->n_choices - 1;
	return o->choices[(i + dir + o->n_choices) % o->n_choices];
}

static void on_key(lv_event_t *e)
{
	struct options *o = lv_event_get_user_data(e);
	uint32_t key = lv_event_get_key(e);

	if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT)
		set_fps(o, next_fps(o, key == LV_KEY_RIGHT ? 1 : -1));
	else if (key == UI_LV_KEY_ALT)
		set_fps(o, o->fps_default);
}

static void on_click(lv_event_t *e)
{
	struct options *o = lv_event_get_user_data(e);

	set_fps(o, next_fps(o, 1));
}

static void on_focused(lv_event_t *e)
{
	lv_obj_scroll_to_view(lv_event_get_target_obj(e), LV_ANIM_ON);
}

/* fps_choices[] with the game's own in its place (none is last) */
static void choices_make(struct options *o)
{
	int i;
	bool in = !o->fps_default;

	o->n_choices = 0;
	for (i = 0; i < FPS_CHOICES; i++) {
		if (!in && (!fps_choices[i] || o->fps_default < fps_choices[i])) {
			o->choices[o->n_choices++] = o->fps_default;
			in = true;
		}
		in |= o->fps_default == fps_choices[i];
		o->choices[o->n_choices++] = fps_choices[i];
	}
}

static lv_obj_t *note(lv_obj_t *list, const char *text)
{
	lv_obj_t *label = lv_label_create(list);

	lv_obj_set_width(label, LV_PCT(100));
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_color(label, UI_COLOR_DIM, 0);
	lv_obj_set_style_pad_bottom(label, ui_cell() / 2, 0);
	lv_label_set_text(label, text);
	return label;
}

static void *options_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct options *o = calloc(1, sizeof(*o));
	lv_group_t *group = lv_group_get_default();
	char title[160], fps[32], text[256];
	lv_obj_t *scr, *label;

	(void)parent;
	if (!o)
		return NULL;
	o->group = group;
	o->game = view_game_selected();
	game_key(o->game, o->key);
	o->fps_shown = o->own_shown = -1;
	snprintf(title, sizeof(title), "%s: %s", tr(S_OPTIONS),
		 o->game.def ? game_title(o->game) : "");
	scr = console_screen(LV_SYMBOL_SETTINGS, title);
	o->footer = footer_create(scr);
	o->list = screen_body(scr);
	lv_obj_set_style_pad_row(o->list, 0, 0);
	lv_obj_set_scroll_dir(o->list, LV_DIR_VER);
	*root = scr;
	if (!o->game.def)
		return o;
	o->fps_default = game_fps_limit(o->game);
	choices_make(o);

	note(o->list, tr(S_FPS_LIMIT_NOTE));
	o->fps_row = console_row(o->list);
	lv_group_add_obj(group, o->fps_row);
	lv_obj_add_event_cb(o->fps_row, on_focused, LV_EVENT_FOCUSED, o);
	lv_obj_add_event_cb(o->fps_row, on_click, LV_EVENT_CLICKED, o);
	lv_obj_add_event_cb(o->fps_row, on_key, LV_EVENT_KEY, o);
	label = lv_label_create(o->fps_row);
	lv_obj_set_flex_grow(label, 1);
	lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
	lv_label_set_text(label, tr(S_FPS_LIMIT));
	o->fps_value = lv_label_create(o->fps_row);
	lv_obj_set_style_text_font(o->fps_value, UI_FONT_MID, 0);
	if (o->fps_default)
		snprintf(fps, sizeof(fps), tr(S_FPS_FMT), o->fps_default);
	else
		snprintf(fps, sizeof(fps), "%s", tr(S_FPS_NONE));
	snprintf(text, sizeof(text), tr(S_FPS_DEFAULT_FMT), fps);
	label = note(o->list, text);
	lv_obj_set_style_pad_top(label, ui_cell() / 2, 0);
	footer_set(o->footer, "X", tr(S_DEFAULT), "B", tr(S_BACK),
		   LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_CHANGE), NULL);
	return o;
}

static void options_update(void *self, const struct gui_ctx *ctx, uint32_t changed)
{
	struct options *o = self;
	int own;

	(void)changed;
	if (!o->fps_value)
		return;
	o->fps = ctx_fps_limit(ctx, o->key, o->fps_default);
	own = ctx_fps_limit_own(ctx, o->key);
	if (o->fps_shown == o->fps && o->own_shown == own)
		return;
	o->fps_shown = o->fps;
	o->own_shown = own;
	if (o->fps)
		lv_label_set_text_fmt(o->fps_value, tr(S_FPS_FMT), o->fps);
	else
		lv_label_set_text(o->fps_value, tr(S_OFF));
	/* not the game's own: in the accent colour */
	lv_obj_set_style_text_color(o->fps_value, own ? UI_COLOR_ACCENT : lv_color_white(), 0);
}

static void options_deinit(void *self)
{
	struct options *o = self;

	/* LVGL deletes the rows after this: none may take the focus and call us */
	lv_group_remove_all_objs(o->group);
	free(o);
}

const struct widget_ops options_screen = {
	.name = "options",
	.deps = CTX_SETTINGS,
	.init = options_init,
	.update = options_update,
	.deinit = options_deinit,
};
