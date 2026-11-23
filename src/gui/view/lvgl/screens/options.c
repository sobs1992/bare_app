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
 *
 * The game's data (game_storage(), with the file manager's jobs: CTX_FILES):
 * how much its files take on the games card and its saved games and
 * settings (FILES_SIZE, one after the other, counted when the screen
 * opens), and A on "Delete saved games and settings" or "Delete the game"
 * deletes them (FILES_DELETE, the card writable for it) after the player
 * says yes. The game's files go, its saved games stay (they come back
 * with the game); its saved games go, it starts afresh. A game of this
 * one minimised is closed first. The game deleted, the screen goes home
 * (the tile goes with the files); its saved games deleted, it counts
 * again. Only what is there is offered.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../widget.h"
#include "games/game.h"
#include "gui/action.h"
#include "services/files.h"

/* The frame limits to choose from, in the order Right goes (more frames,
 * then none), the game's own put in among them if it is not one */
static const int fps_choices[] = { 20, 30, 35, 40, 50, 60, 0 };
#define FPS_CHOICES ((int)(sizeof(fps_choices) / sizeof(fps_choices[0])))

/* What the screen counts or deletes: the game's files, its saved games */
enum part { PART_FILES, PART_DATA, PARTS };

struct options {
	struct game_ref game;
	char key[GAME_KEY_SIZE];
	lv_obj_t *scr, *list, *footer;
	lv_obj_t *fps_row, *fps_value;
	int fps_default;		/* game_fps_limit() */
	int choices[FPS_CHOICES + 1], n_choices;
	int fps, fps_shown;		/* the limit, the one shown (-1 nothing yet) */
	int own_shown;			/* ctx_fps_limit_own() shown, -1 nothing yet */
	lv_group_t *group;		/* the screen's */

	/* the game's data */
	struct game_storage *st;	/* NULL: not known, no files jobs */
	const char *paths[PARTS][GAME_DATA_MAX];	/* of st, those that are there */
	int n_paths[PARTS];
	lv_obj_t *size_value[PARTS];	/* "Game on the card", "Saved games..." */
	lv_obj_t *delete_row[PARTS], *delete_value[PARTS];
	uint64_t size[PARTS];
	bool sized[PARTS];
	/* the files job of the screen: the part, the op, the ctx files.job it
	 * gets; -1 none. One at a time; what is to count next waits. */
	int job_part;
	enum files_op job_op;
	unsigned job_no;
	bool count_next[PARTS];		/* to count once no job runs */
	enum part asked;		/* what the player was asked to delete */
};

/* ---- the frame limit ------------------------------------------------------ */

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

/* ---- rows ----------------------------------------------------------------- */

static void hints(struct options *o, lv_obj_t *focused)
{
	if (focused == o->fps_row)
		footer_set(o->footer, "X", tr(S_DEFAULT), "B", tr(S_BACK),
			   LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_CHANGE), NULL);
	else
		footer_set(o->footer, "B", tr(S_BACK), "A", tr(S_FILES_DELETE), NULL);
}

static void on_focused(lv_event_t *e)
{
	struct options *o = lv_event_get_user_data(e);
	lv_obj_t *row = lv_event_get_target_obj(e);

	lv_obj_scroll_to_view(row, LV_ANIM_ON);
	hints(o, row);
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

/* A row: its name, its value at the right (returned); focusable (in the
 * group) or not */
static lv_obj_t *row(struct options *o, const char *name, bool focusable, lv_obj_t **row_out)
{
	lv_obj_t *r = console_row(o->list), *label, *value;

	label = lv_label_create(r);
	lv_obj_set_flex_grow(label, 1);
	lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
	lv_label_set_text(label, name);
	value = lv_label_create(r);
	lv_obj_set_style_text_font(value, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(value, UI_COLOR_DIM, 0);
	lv_label_set_text(value, "");
	if (focusable) {
		lv_group_add_obj(o->group, r);
		lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, o);
	}
	if (row_out)
		*row_out = r;
	return value;
}

/* ---- the game's data ------------------------------------------------------ */

/* "1.2 GB" in the language's units */
static void size_text(char *buf, size_t size, uint64_t n)
{
	static const enum str_id units[] = { S_UNIT_KB, S_UNIT_MB, S_UNIT_GB, S_UNIT_TB };
	double v = (double)n / 1024;
	int u = 0;

	if (n < 1024) {
		snprintf(buf, size, "%llu %s", (unsigned long long)n, tr(S_UNIT_B));
		return;
	}
	while (v >= 1024 && u < 3) {
		v /= 1024;
		u++;
	}
	snprintf(buf, size, v < 10 ? "%.1f %s" : "%.0f %s", v, tr(units[u]));
	/* a decimal comma where the language has one */
	if (!strncmp(i18n_lang(), "ru", 2) && strchr(buf, '.'))
		*strchr(buf, '.') = ',';
}

/* The game minimised now is this one: it is closed before its files go */
static bool minimised_here(const struct options *o)
{
	return view_video_minimized() == VIDEO_GAME && game_ref_eq(view_game(), o->game);
}

/* A files job of the screen for a part: the next number ctl_files gives */
static void post_job(struct options *o, enum part part, enum files_op op)
{
	const struct gui_ctx *c = view_ctx();
	struct files_job *j = files_job_new(op, o->paths[part], o->n_paths[part], NULL, 0);

	if (!j || !c)
		return;
	j->card_rw = true;	/* the player said yes (deleting); counting writes nothing */
	o->job_part = part;
	o->job_op = op;
	o->job_no = c->files.job + 1;
	o->count_next[part] = false;
	gui_action_post_data(ACT_FILES, 0, j);
}

/* What waits to be counted, once nothing runs */
static void count_more(struct options *o, const struct gui_ctx *c)
{
	if (o->job_part >= 0 || !c || c->files.progress.state == FILES_RUNNING)
		return;
	for (int p = 0; p < PARTS; p++)
		if (o->count_next[p]) {
			post_job(o, p, FILES_SIZE);
			return;
		}
}

static void show_part(struct options *o, enum part p)
{
	char text[48];

	if (!o->size_value[p])
		return;
	if (o->sized[p]) {
		size_text(text, sizeof(text), o->size[p]);
		ui_set_text(o->size_value[p], text);
	} else {
		ui_set_text(o->size_value[p], tr(S_OPT_COUNTING));
	}
}

/* Those of the part's paths that are there now */
static void find_paths(struct options *o)
{
	struct stat st;

	o->n_paths[PART_FILES] = o->n_paths[PART_DATA] = 0;
	if (o->st->files[0] && stat(o->st->files, &st) == 0)
		o->paths[PART_FILES][o->n_paths[PART_FILES]++] = o->st->files;
	for (int i = 0; i < o->st->n_data; i++)
		if (stat(o->st->data[i], &st) == 0)
			o->paths[PART_DATA][o->n_paths[PART_DATA]++] = o->st->data[i];
}

static void on_delete_yes(void *ud)
{
	struct options *o = ud;
	enum part p = o->asked;

	if (o->job_part >= 0)
		return;	/* the screen's own job runs: the row says so */
	if (minimised_here(o))
		view_video_set(VIDEO_NONE);
	ui_set_text(o->delete_value[p], tr(S_OPT_DELETING));
	post_job(o, p, FILES_DELETE);
}

static void on_delete(lv_event_t *e)
{
	struct options *o = lv_event_get_user_data(e);
	enum part p = lv_event_get_target_obj(e) == o->delete_row[PART_FILES] ? PART_FILES : PART_DATA;
	char text[1024], size[48] = "";
	int n;

	if (o->job_part >= 0 || !o->n_paths[p])
		return;
	o->asked = p;
	if (o->sized[p])
		size_text(size, sizeof(size), o->size[p]);
	if (p == PART_FILES) {
		n = snprintf(text, sizeof(text), tr(S_OPT_DEL_GAME_ASK_FMT), game_title(o->game), o->paths[p][0]);
		if (size[0] && n > 0 && (size_t)n < sizeof(text))
			n += snprintf(text + n, sizeof(text) - (size_t)n, " %s %s.", tr(S_OPT_FREES), size);
	} else {
		n = snprintf(text, sizeof(text), tr(S_OPT_DEL_DATA_ASK_FMT), game_title(o->game));
		for (int i = 0; i < o->n_paths[p] && n > 0 && (size_t)n < sizeof(text); i++)
			n += snprintf(text + n, sizeof(text) - (size_t)n, "\n%s", o->paths[p][i]);
	}
	if (minimised_here(o) && n > 0 && (size_t)n < sizeof(text))
		snprintf(text + n, sizeof(text) - (size_t)n, "\n\n%s", tr(S_OPT_CLOSES_GAME));
	ui_confirm(o->scr, text, tr(S_FILES_DELETE), on_delete_yes, o);
}

/* The rows of the game's data: what is there of it, counted one after
 * the other */
static void data_rows(struct options *o)
{
	lv_obj_t *label;

	if (!o->n_paths[PART_FILES] && !o->n_paths[PART_DATA])
		return;
	label = note(o->list, tr(S_OPT_DATA));
	lv_obj_set_style_pad_top(label, ui_cell(), 0);
	if (o->n_paths[PART_FILES]) {
		o->size_value[PART_FILES] = row(o, tr(S_OPT_FILES), false, NULL);
		o->count_next[PART_FILES] = true;
	}
	o->size_value[PART_DATA] = row(o, tr(S_OPT_SAVES), false, NULL);
	if (o->n_paths[PART_DATA])
		o->count_next[PART_DATA] = true;
	else
		ui_set_text(o->size_value[PART_DATA], tr(S_OPT_NONE));
	if (o->n_paths[PART_DATA]) {
		o->delete_value[PART_DATA] = row(o, tr(S_OPT_DEL_DATA), true, &o->delete_row[PART_DATA]);
		lv_obj_add_event_cb(o->delete_row[PART_DATA], on_delete, LV_EVENT_CLICKED, o);
	}
	if (o->n_paths[PART_FILES]) {
		o->delete_value[PART_FILES] = row(o, tr(S_OPT_DEL_GAME), true, &o->delete_row[PART_FILES]);
		lv_obj_add_event_cb(o->delete_row[PART_FILES], on_delete, LV_EVENT_CLICKED, o);
	}
	for (int p = 0; p < PARTS; p++)
		if (o->count_next[p])
			show_part(o, p);
}

/* The screen's files job has ended (progress p) */
static void job_done(struct options *o, const struct files_progress *p)
{
	enum part part = o->job_part;
	char text[160];

	o->job_part = -1;
	if (o->job_op == FILES_SIZE) {
		o->sized[part] = p->state == FILES_DONE;
		o->size[part] = p->disk_bytes;
		show_part(o, part);
		if (!o->sized[part])
			ui_set_text(o->size_value[part], "?");
		return;
	}
	/* deleted (or not all of it) */
	if (part == PART_FILES && p->state == FILES_DONE) {
		snprintf(text, sizeof(text), tr(S_OPT_GAME_DELETED_FMT), game_title(o->game));
		ui_toast(text);
		gui_action_post(ACT_BACK, 0);	/* its tile goes with its files */
		return;
	}
	ui_set_text(o->delete_value[part], "");
	if (p->state == FILES_DONE)
		ui_toast(tr(S_OPT_DATA_DELETED));
	else
		ui_toast(tr(S_OPT_DELETE_FAILED));
	/* what is left of it */
	find_paths(o);
	o->sized[part] = false;
	if (o->n_paths[part]) {
		o->count_next[part] = true;
		show_part(o, part);
	} else {
		ui_set_text(o->size_value[part], tr(S_OPT_NONE));
		if (o->delete_row[part])
			lv_obj_set_hidden(o->delete_row[part], true);
		if (o->fps_row)
			lv_group_focus_obj(o->fps_row);
	}
}

/* ---- the screen ------------------------------------------------------------- */

static void *options_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct options *o = calloc(1, sizeof(*o));
	lv_group_t *group = lv_group_get_default();
	const struct gui_ctx *c = view_ctx();
	char title[160], fps[32], text[256];
	lv_obj_t *label;

	(void)parent;
	if (!o)
		return NULL;
	o->group = group;
	o->job_part = -1;
	o->game = view_game_selected();
	game_key(o->game, o->key);
	o->fps_shown = o->own_shown = -1;
	snprintf(title, sizeof(title), "%s: %s", tr(S_OPTIONS),
		 o->game.def ? game_title(o->game) : "");
	o->scr = console_screen(LV_SYMBOL_SETTINGS, title);
	o->footer = footer_create(o->scr);
	o->list = screen_body(o->scr);
	lv_obj_set_style_pad_row(o->list, 0, 0);
	lv_obj_set_scroll_dir(o->list, LV_DIR_VER);
	*root = o->scr;
	if (!o->game.def)
		return o;
	o->fps_default = game_fps_limit(o->game);
	choices_make(o);

	note(o->list, tr(S_FPS_LIMIT_NOTE));
	o->fps_value = row(o, tr(S_FPS_LIMIT), true, &o->fps_row);
	lv_obj_set_style_text_color(o->fps_value, lv_color_white(), 0);
	lv_obj_add_event_cb(o->fps_row, on_click, LV_EVENT_CLICKED, o);
	lv_obj_add_event_cb(o->fps_row, on_key, LV_EVENT_KEY, o);
	if (o->fps_default)
		snprintf(fps, sizeof(fps), tr(S_FPS_FMT), o->fps_default);
	else
		snprintf(fps, sizeof(fps), "%s", tr(S_FPS_NONE));
	snprintf(text, sizeof(text), tr(S_FPS_DEFAULT_FMT), fps);
	label = note(o->list, text);
	lv_obj_set_style_pad_top(label, ui_cell() / 2, 0);

	/* the game's data, where the file manager's jobs run */
	if (c && c->files.available) {
		o->st = malloc(sizeof(*o->st));
		if (o->st && game_storage(o->game, o->st)) {
			find_paths(o);
			data_rows(o);
		} else {
			free(o->st);
			o->st = NULL;
		}
	}
	lv_group_focus_obj(o->fps_row);
	hints(o, o->fps_row);
	count_more(o, c);
	return o;
}

static void options_update(void *self, const struct gui_ctx *ctx, uint32_t changed)
{
	struct options *o = self;
	int own;

	if (!o->fps_value)
		return;
	if ((changed & CTX_FILES) && o->job_part >= 0 && ctx->files.job == o->job_no &&
	    ctx->files.progress.state != FILES_RUNNING && ctx->files.progress.state != FILES_IDLE)
		job_done(o, &ctx->files.progress);
	if (changed & CTX_FILES)
		count_more(o, ctx);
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
	free(o->st);
	free(o);
}

const struct widget_ops options_screen = {
	.name = "options",
	.deps = CTX_SETTINGS | CTX_FILES,
	.init = options_init,
	.update = options_update,
	.deinit = options_deinit,
};
