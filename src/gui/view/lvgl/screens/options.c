/*
 * A game's own options (SCREEN_OPTIONS, for the game of
 * view_game_selected(); Y on its tile in the home menu opens it).
 *
 * "Controls ›" first: the game's controls (screens/controls.c, invariant
 * 13: the controls live in the options).
 *
 * The frame limit: at most so many frames a second, or none. Each game
 * has one of its own by default (game_fps_limit(): what suits it on the
 * device, from its game_def or its wine.ini / game.ini "fps_limit"); Left
 * and Right go through the limits, A to the next one, X back to the
 * game's (the value blue as every value that can be changed; a dot before
 * it while it is not the game's, invariant 10; X only then). A limit other
 * than the game's is kept in the config (ACT_SET_FPS_LIMIT, ctx
 * settings.options); the game's screen gives it to the game at once
 * (screens/game.c), a minimised one when it comes back.
 *
 * No paragraphs between the rows (B6, invariant 11): the hint line at the
 * bottom says what the row in focus is for (the frame limit: the one
 * recommended for the game).
 *
 * The game's data (game_storage(), with the file manager's jobs: CTX_FILES):
 * how much its files take on the games card and its saved games and
 * settings (FILES_SIZE, one after the other, counted when the screen
 * opens), and A on "Delete saved games and settings" or "Delete the game"
 * deletes them (FILES_DELETE, the card writable for it) after the player
 * says yes (the question about this game and its folder: Cancel focused,
 * the space it frees said; taken away if the game goes meanwhile). The
 * game's files go, its saved games stay (they come back with the game);
 * its saved games go, it starts afresh. A game of this one running
 * (minimised) is not deleted: a window says to close it first (round 2's
 * run 2; before, deleting closed it). While a deletion runs the screen
 * takes no button (each one dropped, none kept for later: the USB disk's
 * way) and says "deleting..." with a spinner; one that fails says why and
 * what is left (it is counted again). The game deleted, the screen goes
 * back (the tile and the list's row go with the files); its saved games
 * deleted, it counts again. Only what is there is offered. If the game's
 * folder goes by itself (deleted on the site, the card taken out) the
 * question goes and the screen goes back.
 *
 * Its data mode (options_open_data(): the settings' list of games) is
 * the same screen without "Controls" and the frame limit, titled "The
 * game's data: ...".
 *
 * "Restore saved games" (where the platform makes copies: CTX_SAVES) lists
 * the game's copies on the card and in the device's memory (ACT_SAVES_LIST:
 * bare-backup copies) under it; A on one and yes restores it
 * (ACT_SAVES_RESTORE: bare-backup restore, which refuses while the game
 * runs: a minimised one of this game is closed first, as for deleting),
 * the result shown under the copies, the saves counted again.
 * "Reset the Workshop's changes" only where the game has a layer
 * (<game_recipes()>/<folder>, games/ini_layer.h): A and yes delete that
 * folder (FILES_DELETE, the card writable for it), then the game's ini is
 * read again (view_games_reload()).
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../widget.h"
#include "core/log.h"
#include "games/game.h"
#include "gui/action.h"
#include "services/files.h"
#if defined(CONFIG_SCREEN_FILES) && defined(CONFIG_SCREEN_SETTINGS)
#include "settings_games.h"
#endif

/* The frame limits to choose from, in the order Right goes (more frames,
 * then none), the game's own put in among them if it is not one */
static const int fps_choices[] = { 20, 30, 35, 40, 50, 60, 0 };
#define FPS_CHOICES ((int)(sizeof(fps_choices) / sizeof(fps_choices[0])))

#define WATCH_MS 1000		/* the game's folder looked at */

static bool data_next;		/* options_open_data(): the next screen's mode */

void options_open_data(void)
{
	data_next = true;
}

static bool deleted_once;
static uint32_t deleted_at;	/* lv_tick_get() when a game was deleted last */

uint32_t options_since_delete(void)
{
	return deleted_once ? lv_tick_elaps(deleted_at) : UINT32_MAX;
}

/* A game's folder deleted now (the power menu's restart, turn off and sleep
 * wait for it: the coordinator's answer to round 2's review of run 2) */
static bool folder_deleting;
#if defined(CONFIG_SCREEN_FILES) && defined(CONFIG_SCREEN_SETTINGS)
static uint64_t card_before;	/* the sizes' card stamp before the delete */
#endif

bool options_game_deleting(void)
{
	return folder_deleting;
}

/* What the screen counts or deletes: the game's files, its saved games,
 * its recipe's layer (deleted only, never counted) */
enum part { PART_FILES, PART_DATA, PART_LAYER, PARTS };

struct options {
	struct game_ref game;
	char key[GAME_KEY_SIZE];
	lv_obj_t *scr, *list, *footer;
	lv_obj_t *controls_row, *fps_row, *fps_value, *hint;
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
	struct dialog *delete_dialog;	/* that question, NULL none */
	char asked_path[PATH_MAX];	/* ...about this folder (its first path) */
	bool delete_wait;		/* yes said: the delete waits for another job */
	bool deleting;			/* a delete of the screen runs: no button taken */
	bool saves_locked;		/* its saves not its own (game_storage(): n_refused): no delete */
	lv_obj_t *spinner;		/* in the row deleted */
	bool data_mode;			/* the settings' list of games opened it */
	lv_timer_t *watch;		/* the game's folder still there */
	bool gone;			/* ...it went: the screen goes back */

	char folder[128];		/* game_log_name(): bare-backup's, the layer's */
	char layer[256];		/* <recipes>/<folder>, "" none */
	/* the copies (CTX_SAVES): the row, those listed under it, the result */
	lv_obj_t *restore_row, *restore_value, *restore_note;
	lv_obj_t *copy_row[SAVES_COPIES_MAX];
	struct saves_copy copies[SAVES_COPIES_MAX];
	int n_copies, picked;
	char picked_path[200];		/* the copy the question is about (B-2's review 1) */
	struct dialog *copy_dialog;
	struct ui_press copy_press;	/* the copy A went down on */
	/* the command of the screen (SAVES_LISTING, SAVES_RESTORING; SAVES_IDLE
	 * none): asked for, or this game's one running when the screen opened */
	struct saves_wait wait;
	bool other_shown;		/* another game's command said on the row */
	struct saves_restore again;	/* the restore asked for */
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

/* The game's own limit, said as the row says limits */
static void fps_text(char *buf, size_t size, int fps)
{
	if (fps)
		snprintf(buf, size, tr(S_FPS_FMT), fps);
	else
		snprintf(buf, size, "%s", tr(S_OFF));
}

static void hints(struct options *o, lv_obj_t *focused)
{
	char text[160], fps[32];
	bool copy = false;

	for (int i = 0; i < o->n_copies; i++)
		copy |= focused == o->copy_row[i];
	if (focused == o->controls_row) {
		footer_set(o->footer, "B", tr(S_BACK), "A", tr(S_OK), NULL);
		ui_hint_set(o->hint, tr(S_OPT_CONTROLS_HINT));
	} else if (focused == o->fps_row) {
		/* X: back to the game's, when it is not */
		if (o->fps != o->fps_default)
			footer_set(o->footer, "X", tr(S_DEFAULT), "B", tr(S_BACK),
				   LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_CHANGE), NULL);
		else
			footer_set(o->footer, "B", tr(S_BACK), LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_CHANGE), NULL);
		if (o->fps_default)
			fps_text(fps, sizeof(fps), o->fps_default);
		else
			snprintf(fps, sizeof(fps), "%s", tr(S_FPS_NONE));
		snprintf(text, sizeof(text), tr(S_FPS_HINT_FMT), fps);
		ui_hint_set(o->hint, text);
	} else if (focused == o->restore_row || copy) {
		footer_set(o->footer, "B", tr(S_BACK), "A", tr(S_OPT_PICK), NULL);
		ui_hint_set(o->hint, tr(copy ? S_OPT_COPY_HINT : S_OPT_RESTORE_HINT));
	} else if (focused == o->delete_row[PART_LAYER]) {
		footer_set(o->footer, "B", tr(S_BACK), "A", tr(S_OPT_RESET), NULL);
		ui_hint_set(o->hint, tr(S_OPT_LAYER_HINT));
	} else if (focused == o->delete_row[PART_DATA] && o->saves_locked) {
		footer_set(o->footer, "B", tr(S_BACK), NULL);
		ui_hint_set(o->hint, tr(S_OPT_SAVES_SHARED_HINT));
	} else {
		footer_set(o->footer, "B", tr(S_BACK), "A", tr(S_FILES_DELETE), NULL);
		ui_hint_set(o->hint, tr(focused == o->delete_row[PART_FILES] ? S_OPT_DEL_GAME_HINT
							: S_OPT_DEL_DATA_HINT));
	}
}

static void on_controls(lv_event_t *e)
{
	struct options *o = lv_event_get_user_data(e);

	view_game_select(o->game);
	gui_action_post(ACT_OPEN_SCREEN, SCREEN_CONTROLS);
}

static void on_focused(lv_event_t *e)
{
	struct options *o = lv_event_get_user_data(e);

	hints(o, lv_event_get_target_obj(e));	/* the list brings the row in whole */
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

/* A note's height in whole half rows (round 3's review: the list on the
 * grid of ui_row_h(), a step leaves nothing of a row empty) */
static void note_fit(lv_obj_t *label)
{
	int32_t unit = ui_caption_h(), h;

	lv_obj_set_height(label, LV_SIZE_CONTENT);
	lv_obj_update_layout(label);
	h = lv_obj_get_height(label);
	lv_obj_set_height(label, (h + unit - 1) / unit * unit);
}

static void note_set(lv_obj_t *label, const char *text)
{
	ui_set_text(label, text);
	note_fit(label);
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
	} else {
		console_row_info(r);	/* the sizes: information, captions */
	}
	if (row_out)
		*row_out = r;
	return value;
}

/* ---- the game's data ------------------------------------------------------ */

/* "1.2 GB" in the language's units */
void ui_size_text(char *buf, size_t size, uint64_t n)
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
	/* the game's folder: not while an install or the site's delete runs;
	 * the guard again in the job's thread, its description deleted last */
	j->install_lock = part == PART_FILES && op == FILES_DELETE;
	j->game_folder = j->install_lock;
	/* its saves: their guard again in the job's thread */
	if (part == PART_DATA && op == FILES_DELETE && o->game.def) {
		j->game_saves = true;
		snprintf(j->name, sizeof(j->name), "%s", o->game.def->id);
	}
	if (j->game_folder) {
		folder_deleting = true;
#if defined(CONFIG_SCREEN_FILES) && defined(CONFIG_SCREEN_SETTINGS)
		card_before = sgames_card_stamp();
#endif
	}
	o->job_part = part;
	o->job_op = op;
	o->job_no = c->files.job + 1;
	o->count_next[part] = false;
	gui_action_post_data(ACT_FILES, 0, j);
}

/* What waits to be counted, once nothing runs */
static void count_more(struct options *o, const struct gui_ctx *c)
{
	if (o->job_part >= 0 || o->delete_wait || !c || c->files.progress.state == FILES_RUNNING)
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
		ui_size_text(text, sizeof(text), o->size[p]);
		ui_set_text(o->size_value[p], text);
	} else {
		ui_set_text(o->size_value[p], tr(S_OPT_COUNTING));
	}
}

/* Those of the part's paths that are there now */
static void find_paths(struct options *o)
{
	struct stat st;

	o->n_paths[PART_FILES] = o->n_paths[PART_DATA] = o->n_paths[PART_LAYER] = 0;
	/* the layer: a folder of its own (no link) */
	if (o->layer[0] && lstat(o->layer, &st) == 0 && S_ISDIR(st.st_mode))
		o->paths[PART_LAYER][o->n_paths[PART_LAYER]++] = o->layer;
	if (!o->st)
		return;
	if (o->st->files[0] && stat(o->st->files, &st) == 0)
		o->paths[PART_FILES][o->n_paths[PART_FILES]++] = o->st->files;
	for (int i = 0; i < o->st->n_data; i++)
		if (stat(o->st->data[i], &st) == 0)
			o->paths[PART_DATA][o->n_paths[PART_DATA]++] = o->st->data[i];
}

/* A button while the screen deletes: dropped (not kept for later) */
static void drop(const struct gp_event *ev, void *ud)
{
	(void)ud;
	if (ev->type == GP_EV_BUTTON && ev->pressed && !ev->repeat)
		LOGD("options", "%s dropped: deleting", gp_button_name(ev->code));
}

/* The delete asked for: now if no files job runs, else once it has ended */
static void delete_start(struct options *o, const struct gui_ctx *c)
{
	if (!o->delete_wait || o->job_part >= 0 || !c || c->files.progress.state == FILES_RUNNING)
		return;
	o->delete_wait = false;
	post_job(o, o->asked, FILES_DELETE);
}

static void on_delete_yes(void *ud)
{
	struct options *o = ud;
	enum part p = o->asked;
	struct stat st;

	if (o->deleting || o->delete_wait)
		return;	/* the screen's own delete runs: the row says so */
	/* the question was about this folder: gone meanwhile, nothing */
	if (!o->n_paths[p] || strcmp(o->paths[p][0], o->asked_path) || lstat(o->asked_path, &st) < 0)
		return;
	if (p != PART_LAYER && minimised_here(o))
		return;	/* it runs again (refused when asked) */
	o->deleting = true;
	o->delete_wait = true;
	view_input_grab(drop, o);	/* no button until it has ended */
	ui_set_text(o->delete_value[p], tr(S_OPT_DELETING));
	o->spinner = ui_spinner_create(o->delete_row[p], lv_font_get_line_height(UI_FONT_MID));
	lv_obj_set_hidden(o->spinner, false);
	if (o->job_part >= 0) {
		/* the screen's count runs: stopped, the delete after it */
		gui_action_post(ACT_FILES_CANCEL, 0);
		o->count_next[o->job_part] = false;
	}
	delete_start(o, view_ctx());
}

static void on_delete(lv_event_t *e)
{
	struct options *o = lv_event_get_user_data(e);
	lv_obj_t *target = lv_event_get_target_obj(e);
	enum part p = target == o->delete_row[PART_FILES] ? PART_FILES :
		      target == o->delete_row[PART_LAYER] ? PART_LAYER : PART_DATA;
	char text[1024], size[48] = "";
	int n;

	if (o->deleting || !o->n_paths[p])
		return;
	o->asked = p;
	snprintf(o->asked_path, sizeof(o->asked_path), "%s", o->paths[p][0]);
	if (p == PART_LAYER) {	/* the game's next start reads it: a minimised one runs on */
		snprintf(text, sizeof(text), tr(S_OPT_LAYER_ASK_FMT), game_title(o->game), o->paths[p][0]);
		ui_confirm_owned(o->scr, text, tr(S_OPT_RESET), on_delete_yes, NULL, o, &o->delete_dialog);
		return;
	}
	if (minimised_here(o)) {
		/* not under a running game: close it first (round 2's run 2) */
		snprintf(text, sizeof(text), tr(S_OPT_DEL_RUNNING_FMT), game_title(o->game));
		ui_info(o->scr, text);
		LOGI("options", "%s runs: not deleted", game_title(o->game));
		return;
	}
	if (o->sized[p])
		ui_size_text(size, sizeof(size), o->size[p]);
	if (p == PART_FILES) {
		n = snprintf(text, sizeof(text), tr(S_OPT_DEL_GAME_ASK_FMT), game_title(o->game), o->paths[p][0]);
		if (size[0] && n > 0 && (size_t)n < sizeof(text))
			n += snprintf(text + n, sizeof(text) - (size_t)n, " %s %s.", tr(S_OPT_FREES), size);
	} else {
		n = snprintf(text, sizeof(text), tr(S_OPT_DEL_DATA_ASK_FMT), game_title(o->game));
		for (int i = 0; i < o->n_paths[p] && n > 0 && (size_t)n < sizeof(text); i++)
			n += snprintf(text + n, sizeof(text) - (size_t)n, "\n%s", o->paths[p][i]);
	}
	ui_confirm_owned(o->scr, text, tr(S_FILES_DELETE), on_delete_yes, NULL, o, &o->delete_dialog);
}

/* The rows of the game's data: what is there of it, counted one after
 * the other */
static void data_rows(struct options *o)
{
	lv_obj_t *label;

	if (!o->n_paths[PART_FILES] && !o->n_paths[PART_DATA])
		return;
	if (!o->data_mode) {	/* the data mode's title says it */
		label = note(o->list, tr(S_OPT_DATA));
		/* the section's caption, a row high (two half rows: a step
		 * leaves at most half a row at the top), the words at its
		 * bottom; it goes with its first row */
		lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
		lv_obj_set_style_pad_bottom(label, ui_px(4), 0);
		lv_obj_set_style_pad_top(label, ui_row_h() - lv_font_get_line_height(lv_obj_get_style_text_font(label, 0)) -
						ui_px(4), 0);
		lv_obj_set_height(label, ui_row_h());
		ui_list_caption(label);
	}
	if (o->n_paths[PART_FILES]) {
		o->size_value[PART_FILES] = row(o, tr(S_OPT_FILES), false, NULL);
		o->count_next[PART_FILES] = true;
	}
	o->size_value[PART_DATA] = row(o, tr(S_OPT_SAVES), false, NULL);
	if (o->n_paths[PART_DATA])
		o->count_next[PART_DATA] = true;
	else
		ui_set_text(o->size_value[PART_DATA], tr(S_OPT_NONE));
	if (o->st && o->st->n_refused) {
		/* saves not its own (shared, the system's): no delete; the row
		 * there, grey, its hint says why (the second review of run 2) */
		o->saves_locked = true;
		o->n_paths[PART_DATA] = 0;
		o->count_next[PART_DATA] = false;
		ui_set_text(o->size_value[PART_DATA], tr(S_OPT_SAVES_SHARED));
		o->delete_value[PART_DATA] = row(o, tr(S_OPT_DEL_DATA), true, &o->delete_row[PART_DATA]);
		console_row_disabled(o->delete_row[PART_DATA], true);
		LOGI("options", "%s: its saves are not its own: no delete", game_title(o->game));
	} else if (o->n_paths[PART_DATA]) {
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

/* The first row to focus (a row gone: the focus there) */
static void focus_first(struct options *o)
{
	uint32_t n = lv_obj_get_child_count(o->list);

	for (uint32_t i = 0; i < n; i++) {
		lv_obj_t *r = lv_obj_get_child(o->list, (int32_t)i);

		if (lv_obj_get_group(r) && !lv_obj_is_hidden(r)) {
			lv_group_focus_obj(r);
			hints(o, r);
			return;
		}
	}
}

/* The screen's files job has ended (progress p) */
static void job_done(struct options *o, const struct files_progress *p)
{
	enum part part = o->job_part;

	o->job_part = -1;
	if (o->job_op == FILES_SIZE && p->state == FILES_CANCELLED) {
		o->count_next[part] = true;	/* stopped for a delete: counted after it */
		return;
	}
	if (o->job_op == FILES_SIZE) {
		o->sized[part] = p->state == FILES_DONE;
		o->size[part] = p->disk_bytes;
		show_part(o, part);
		if (!o->sized[part])
			ui_set_text(o->size_value[part], "?");
		return;
	}
	/* deleted (or not all of it): the buttons back, but for a game deleted
	 * whole (none until the screen has gone back: deinit) */
	o->deleting = false;
	if (part == PART_FILES)
		folder_deleting = false;
	if (!(part == PART_FILES && p->state == FILES_DONE))
		view_input_release(o);
	if (o->spinner)
		lv_obj_delete(o->spinner);
	o->spinner = NULL;
	if (part == PART_LAYER) {
		ui_set_text(o->delete_value[part], "");
		/* the game's ini without what is gone of it, all of it or not */
		view_games_reload(o->folder);
		if (p->state == FILES_DONE)
			ui_note(LV_SYMBOL_OK, UI_NOTE_OK, tr(S_OPT_LAYER_DONE));
		else
			ui_note(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(S_OPT_DELETE_FAILED));
		find_paths(o);
		if (!o->n_paths[PART_LAYER]) {
			lv_obj_set_hidden(o->delete_row[PART_LAYER], true);
			focus_first(o);
		}
		return;
	}
	if (part == PART_FILES && p->state == FILES_DONE) {
		ui_note_ex(LV_SYMBOL_TRASH, UI_NOTE_OK, tr(S_OPT_GAME_DELETED_FMT), game_title(o->game), 0);
		o->gone = true;
#if defined(CONFIG_SCREEN_FILES) && defined(CONFIG_SCREEN_SETTINGS)
		sgames_deleted(o->asked_path, card_before);	/* the list's other sizes stay */
#endif
		deleted_once = true;
		deleted_at = lv_tick_get();
		gui_action_post(ACT_BACK, 0);	/* its tile and its row go with its files */
		return;
	}
	ui_set_text(o->delete_value[part], "");
	if (part == PART_FILES && p->state == FILES_FAILED && p->err == EBUSY && !p->files_done) {
		ui_note(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(S_OPT_DEL_BUSY));	/* game-install's lock: nothing deleted */
		return;
	}
	if (part == PART_DATA && p->state == FILES_FAILED && p->err == FILES_ERR_NOT_GAME) {
		/* the saves' guard in the job's thread: nothing deleted */
		ui_info(o->scr, tr(S_OPT_DATA_NOT_OWN));
		LOGW("options", "%s: saves not deleted: %s is not its own", game_title(o->game), p->failed);
		find_paths(o);
		return;
	}
	if (part == PART_FILES && p->state == FILES_FAILED && p->err == FILES_ERR_NOT_GAME) {
		/* the guard in the job's thread: nothing deleted */
		ui_info(o->scr, tr(S_OPT_DEL_NO_FOLDER));
		LOGW("options", "%s: not deleted: %s is not a folder of its own", game_title(o->game), p->failed);
		return;
	}
	if (p->state == FILES_DONE) {
		ui_note(LV_SYMBOL_TRASH, UI_NOTE_OK, tr(S_OPT_DATA_DELETED));
	} else {
		/* why, and what of it is left: counted again below */
		char text[512];

		snprintf(text, sizeof(text), tr(part == PART_FILES ? S_OPT_DEL_PART_FMT : S_OPT_DATA_PART_FMT),
			 game_title(o->game), strerror(p->err ? p->err : EIO), p->failed[0] ? p->failed : "?");
		ui_info(o->scr, text);
		LOGW("options", "%s: %s not deleted wholly: %s", game_title(o->game),
		     part == PART_FILES ? "the game" : "its saves", strerror(p->err));
	}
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
		focus_first(o);
	}
}

/* ---- the copies of its saved games ---------------------------------------- */

/* "2026-11-26_03-11-24" as "26.11.2026 03:11" */
static void date_text(char *buf, size_t size, const char *date)
{
	int y, mo, d, h, mi, s;

	if (sscanf(date, "%4d-%2d-%2d_%2d-%2d-%2d", &y, &mo, &d, &h, &mi, &s) == 6)
		snprintf(buf, size, "%02d.%02d.%04d %02d:%02d", d, mo, y, h, mi);
	else
		snprintf(buf, size, "%s", date);
}

/* The command (SAVES_LISTING, SAVES_RESTORING: o->again) asked for */
static void saves_ask(struct options *o, const struct gui_ctx *c, enum saves_state want)
{
	struct saves_restore *r = NULL;
	char *folder = NULL;

	if (want == SAVES_RESTORING ? !(r = malloc(sizeof(*r))) : !(folder = strdup(o->folder)))
		return;
	saves_wait_begin(&o->wait, c, want);
	o->other_shown = false;
	ui_set_text(o->restore_value, tr(want == SAVES_RESTORING ? S_OPT_RESTORING : S_OPT_LISTING));
	lv_obj_set_hidden(o->restore_note, true);
	if (r) {
		*r = o->again;
		gui_action_post_data(ACT_SAVES_RESTORE, 0, r);
	} else {
		gui_action_post_data(ACT_SAVES_LIST, 0, folder);
	}
}

static void on_copy_yes(void *ud)
{
	struct options *o = ud;
	const struct gui_ctx *c = view_ctx();

	if (o->wait.want || o->picked < 0 || o->picked >= o->n_copies || !c ||
	    strcmp(o->copies[o->picked].path, o->picked_path))
		return;
	snprintf(o->again.folder, sizeof(o->again.folder), "%s", o->folder);
	snprintf(o->again.path, sizeof(o->again.path), "%s", o->picked_path);
	/* bare-backup refuses while the game runs: this one minimised is closed */
	if (minimised_here(o))
		view_game_close();
	saves_ask(o, c, SAVES_RESTORING);
}

/* The copy row r shows (its path) as the text ui_press_*() compares, NULL
 * not a copy's row */
static const char *copy_key(const struct options *o, lv_obj_t *r, char *buf, size_t size)
{
	for (int i = 0; r && i < o->n_copies; i++)
		if (o->copy_row[i] == r) {
			snprintf(buf, size, "copy %s", o->copies[i].path);
			return buf;
		}
	return NULL;
}

static void on_copy_press(lv_event_t *e)
{
	struct options *o = lv_event_get_user_data(e);
	lv_obj_t *r = lv_event_get_current_target(e);
	char key[UI_PRESS_KEY_MAX];

	ui_press_down(&o->copy_press, r, copy_key(o, r, key, sizeof(key)));
}

/* A let go on a copy's row (the one in focus now: the list may have been
 * made again meanwhile): about the copy it went down on, or nothing */
static void on_copy(lv_event_t *e)
{
	struct options *o = lv_event_get_user_data(e);
	lv_obj_t *target = lv_event_get_target_obj(e);
	char text[1024], date[32], key[UI_PRESS_KEY_MAX];
	int n;

	if (!ui_press_up(&o->copy_press, target, copy_key(o, target, key, sizeof(key)), "options") || o->wait.want)
		return;
	for (o->picked = 0; o->picked < o->n_copies && o->copy_row[o->picked] != target; o->picked++)
		;
	if (o->picked == o->n_copies)
		return;
	snprintf(o->picked_path, sizeof(o->picked_path), "%s", o->copies[o->picked].path);
	date_text(date, sizeof(date), o->copies[o->picked].date);
	n = snprintf(text, sizeof(text), tr(S_OPT_RESTORE_ASK_FMT), game_title(o->game), date);
	if (minimised_here(o) && n > 0 && (size_t)n < sizeof(text))
		snprintf(text + n, sizeof(text) - (size_t)n, "\n\n%s", tr(S_OPT_CLOSES_GAME));
	ui_confirm_owned(o->scr, text, tr(S_OPT_RESTORE), on_copy_yes, NULL, o, &o->copy_dialog);
}

static void on_restore(lv_event_t *e)
{
	struct options *o = lv_event_get_user_data(e);
	const struct gui_ctx *c = view_ctx();

	if (o->wait.want || !c)
		return;
	saves_ask(o, c, SAVES_LISTING);
}

/* The copies listed (c saves) as rows under "Restore saved games" */
static void copies_show(struct options *o, const struct gui_ctx *c)
{
	int32_t at = lv_obj_get_index(o->restore_row);
	char name[64], value[96], size[48], was_buf[UI_PRESS_KEY_MAX], key[UI_PRESS_KEY_MAX];
	/* the copy in focus, if one is: the focus stays on it */
	const char *was = copy_key(o, lv_group_get_focused(o->group), was_buf, sizeof(was_buf));
	lv_obj_t *again = NULL;

	for (int i = 0; i < o->n_copies; i++) {
		lv_group_remove_obj(o->copy_row[i]);
		lv_obj_delete(o->copy_row[i]);
		o->copy_row[i] = NULL;
	}
	o->n_copies = 0;
	for (int i = 0; i < c->saves.n && i < SAVES_COPIES_MAX; i++) {
		lv_obj_t *v;

		o->copies[i] = c->saves.copies[i];
		date_text(name, sizeof(name), o->copies[i].date);
		ui_size_text(size, sizeof(size), o->copies[i].size);
		snprintf(value, sizeof(value), "%s%s%s, %s", tr(o->copies[i].card ? S_OPT_COPY_CARD : S_OPT_COPY_MEMORY),
			 o->copies[i].automatic ? ", " : "", o->copies[i].automatic ? tr(S_OPT_COPY_AUTO) : "", size);
		v = row(o, name, true, &o->copy_row[i]);
		ui_set_text(v, value);
		lv_obj_move_to_index(o->copy_row[i], at + 2 + i);	/* under the result's note */
		lv_obj_add_event_cb(o->copy_row[i], on_copy_press, LV_EVENT_PRESSED, o);
		lv_obj_add_event_cb(o->copy_row[i], on_copy, LV_EVENT_CLICKED, o);
		o->n_copies++;
		if (was && !strcmp(was, copy_key(o, o->copy_row[i], key, sizeof(key))))
			again = o->copy_row[i];
	}
	ui_set_text(o->restore_value, o->n_copies ? "" : tr(S_OPT_NO_COPIES));
	LOGD("options", "%s: %d copies shown%s", o->folder, o->n_copies, o->fps_value ? "" : " (the data mode)");
	/* the question about a copy the new list has not where it was: taken away */
	if (o->copy_dialog && (o->picked < 0 || o->picked >= o->n_copies ||
			       strcmp(o->copies[o->picked].path, o->picked_path)))
		ui_dialog_cancel(o->copy_dialog);
	if (o->n_copies)
		lv_group_focus_obj(again ? again : o->copy_row[0]);
}

/* The command of the screen has ended (c saves.state) */
static void saves_done(struct options *o, const struct gui_ctx *c)
{
	char text[320];

	if (c->saves.state == SAVES_LISTED) {
		copies_show(o, c);
		return;
	}
	if (c->saves.state == SAVES_RESTORED) {
		ui_set_text(o->restore_value, "");
		ui_note(LV_SYMBOL_OK, UI_NOTE_OK, tr(S_OPT_RESTORED));
		/* what is there now */
		if (o->st && o->size_value[PART_DATA]) {
			find_paths(o);
			o->sized[PART_DATA] = false;
			o->count_next[PART_DATA] = o->n_paths[PART_DATA] > 0;
			if (o->n_paths[PART_DATA])
				show_part(o, PART_DATA);
			count_more(o, c);
		}
		return;
	}
	ui_set_text(o->restore_value, "");
	ui_note(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(c->saves.restore ? S_OPT_RESTORE_FAILED : S_OPT_LIST_FAILED));
	if (c->saves.result[0] || !c->saves.restore) {
		const char *why = c->saves.result;

		if (!strncmp(why, "bare-backup: ", 13))
			why += 13;
		if (c->saves.restore)
			snprintf(text, sizeof(text), "%s", why);
		else if (*why)
			snprintf(text, sizeof(text), tr(S_OPT_LIST_FAILED_FMT), why);
		else
			snprintf(text, sizeof(text), "%s", tr(S_OPT_LIST_FAILED));
		note_set(o->restore_note, text);
		lv_obj_set_hidden(o->restore_note, false);
		/* the note above the copy chosen: that one in view again */
		if (lv_group_get_focused(o->group))
			ui_list_show(o->list, lv_group_get_focused(o->group));
	}
}

/* Another game's command running said under the row (the note; hidden once
 * none runs) */
static void saves_other(struct options *o, const struct gui_ctx *c)
{
	bool running = c->saves.state == SAVES_LISTING || c->saves.state == SAVES_RESTORING;
	char text[320];
	struct game_ref g;

	if (!running || !strcmp(c->saves.folder, o->folder)) {
		if (o->other_shown) {
			ui_set_text(o->restore_value, "");
			lv_obj_set_hidden(o->restore_note, true);
			if (lv_group_get_focused(o->group))
				ui_list_show(o->list, lv_group_get_focused(o->group));
		}
		o->other_shown = false;
		return;
	}
	snprintf(text, sizeof(text), tr(c->saves.state == SAVES_RESTORING ? S_OPT_BUSY_RESTORE_FMT : S_OPT_BUSY_LIST_FMT),
		 game_find(c->saves.folder, &g) ? game_title(g) : c->saves.folder);
	ui_set_text(o->restore_value, tr(S_OPT_WAIT));
	note_set(o->restore_note, text);
	lv_obj_set_hidden(o->restore_note, false);
	ui_list_show(o->list, o->restore_note);	/* under the row */
	o->other_shown = true;
}

/* What ctx saves says of the screen's command (saves_wait_step()) */
static void saves_follow(struct options *o, const struct gui_ctx *c)
{
	enum saves_state was = o->wait.want;

	if (!o->restore_value)
		return;
	if (!was) {
		saves_other(o, c);
		return;
	}
	switch (saves_wait_step(&o->wait, c, o->folder)) {
	case SAVES_STEP_WAIT:
		if (o->other_shown || o->wait.want != was) {	/* this game's own runs */
			o->other_shown = false;
			ui_set_text(o->restore_value,
				    tr(o->wait.want == SAVES_RESTORING ? S_OPT_RESTORING : S_OPT_LISTING));
		}
		break;
	case SAVES_STEP_OTHER:
		saves_other(o, c);
		break;
	case SAVES_STEP_ASK:
		saves_ask(o, c, o->wait.want);	/* nothing runs now */
		break;
	case SAVES_STEP_DONE:
		saves_done(o, c);
		break;
	}
}

/* "Restore saved games" (its copies under it, the result under them), "Reset
 * the Workshop's changes" (only with a layer) */
static void more_rows(struct options *o, const struct gui_ctx *c)
{
	char name[128];

	if (!o->game.def || !game_log_name(o->game, name, sizeof(name)) || !name[0])
		return;
	snprintf(o->folder, sizeof(o->folder), "%s", name);
	if (c && c->saves.available) {
		o->restore_value = row(o, tr(S_OPT_RESTORE), true, &o->restore_row);
		lv_obj_add_event_cb(o->restore_row, on_restore, LV_EVENT_CLICKED, o);
		o->restore_note = note(o->list, "");
		lv_obj_set_hidden(o->restore_note, true);
		/* this game's command still runs (the screen left and opened
		 * again): its end is waited for; another game's is said */
		if ((c->saves.state == SAVES_LISTING || c->saves.state == SAVES_RESTORING) &&
		    !strcmp(c->saves.folder, o->folder)) {
			saves_wait_begin(&o->wait, c, c->saves.state);
			ui_set_text(o->restore_value, tr(c->saves.state == SAVES_RESTORING ? S_OPT_RESTORING : S_OPT_LISTING));
		} else {
			saves_other(o, c);
		}
	}
	/* the recipe's layer: a folder right inside the recipes (its folder's
	 * name: no "/", not "." or "..", none: no layer) */
	if (game_recipes() && (size_t)snprintf(o->layer, sizeof(o->layer), "%s/%s", game_recipes(), o->folder) >=
	    sizeof(o->layer))
		o->layer[0] = '\0';
	if (!o->folder[0] || strchr(o->folder, '/') || !strcmp(o->folder, ".") || !strcmp(o->folder, ".."))
		o->layer[0] = '\0';
	find_paths(o);
	if (o->n_paths[PART_LAYER] && c && c->files.available) {
		o->delete_value[PART_LAYER] = row(o, tr(S_OPT_LAYER_RESET), true, &o->delete_row[PART_LAYER]);
		lv_obj_add_event_cb(o->delete_row[PART_LAYER], on_delete, LV_EVENT_CLICKED, o);
	}
}

/* The game's folder gone by itself (deleted on the site, the card out):
 * the question about it goes, the screen goes back */
static void on_watch(lv_timer_t *t)
{
	struct options *o = lv_timer_get_user_data(t);
	struct stat st;

	if (o->gone || o->deleting || !o->st || !o->st->files[0] || !o->n_paths[PART_FILES] ||
	    lstat(o->st->files, &st) == 0)
		return;
	o->gone = true;
	LOGI("options", "%s: its folder went", game_title(o->game));
	if (o->delete_dialog)
		ui_dialog_cancel(o->delete_dialog);
	ui_note_ex(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(S_OPT_GAME_GONE_FMT), game_title(o->game), 0);
	gui_action_post(ACT_BACK, 0);
}

/* ---- the screen ------------------------------------------------------------- */

static void *options_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct options *o = calloc(1, sizeof(*o));
	lv_group_t *group = lv_group_get_default();
	const struct gui_ctx *c = view_ctx();
	char title[160];

	(void)parent;
	if (!o)
		return NULL;
	o->group = group;
	o->job_part = -1;
	o->game = view_game_selected();
	game_key(o->game, o->key);
	o->fps_shown = o->own_shown = -1;
	o->data_mode = data_next;
	data_next = false;
	snprintf(title, sizeof(title), "%s: %s", tr(o->data_mode ? S_OPT_DATA : S_OPTIONS),
		 o->game.def ? game_title(o->game) : "");
	o->scr = console_screen(LV_SYMBOL_SETTINGS, title);
	o->footer = footer_create(o->scr);
	o->list = screen_body(o->scr);
	lv_obj_set_style_pad_row(o->list, 0, 0);
	o->hint = ui_hint_create(o->scr, o->list);
	ui_list(o->list);
	*root = o->scr;
	if (!o->game.def)
		return o;
	o->fps_default = game_fps_limit(o->game);
	o->fps = o->fps_default;
	choices_make(o);
	o->watch = lv_timer_create(on_watch, WATCH_MS, o);
	if (o->data_mode)
		goto data;

	/* the controls first: they live in the options (invariant 13) */
	(void)row(o, tr(S_CONTROLS), true, &o->controls_row);
	{
		lv_obj_t *arrow = lv_label_create(o->controls_row);

		lv_obj_set_style_text_font(arrow, UI_FONT_MID, 0);
		lv_obj_set_style_text_color(arrow, ui_value_color(UI_ROW_LINK), 0);
		lv_label_set_text(arrow, LV_SYMBOL_RIGHT);
	}
	lv_obj_add_event_cb(o->controls_row, on_controls, LV_EVENT_CLICKED, o);
	o->fps_value = row(o, tr(S_FPS_LIMIT), true, &o->fps_row);
	lv_obj_set_style_text_color(o->fps_value, ui_value_color(UI_ROW_CHOICE), 0);
	lv_obj_add_event_cb(o->fps_row, on_click, LV_EVENT_CLICKED, o);
	lv_obj_add_event_cb(o->fps_row, on_key, LV_EVENT_KEY, o);

data:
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
	more_rows(o, c);
	focus_first(o);
	count_more(o, c);
	return o;
}

static void options_update(void *self, const struct gui_ctx *ctx, uint32_t changed)
{
	struct options *o = self;
	int own;

	if (!o->game.def)
		return;
	if ((changed & CTX_FILES) && o->job_part >= 0 && ctx->files.job == o->job_no &&
	    ctx->files.progress.state != FILES_RUNNING && ctx->files.progress.state != FILES_IDLE)
		job_done(o, &ctx->files.progress);
	if (changed & CTX_FILES) {
		delete_start(o, ctx);	/* first: a count waits for it */
		count_more(o, ctx);
	}
	/* the saves' copies in both modes (round 2's review of run 2: the data
	 * mode's "Restore saved games" waited for ever) */
	if (changed & CTX_SAVES)
		saves_follow(o, ctx);
	if (!o->fps_value)
		return;	/* the data mode: no frame limit (all below is the frame limit's) */
	o->fps = ctx_fps_limit(ctx, o->key, o->fps_default);
	own = ctx_fps_limit_own(ctx, o->key);
	if (o->fps_shown == o->fps && o->own_shown == own)
		return;
	o->fps_shown = o->fps;
	o->own_shown = own;
	{
		char text[32];

		fps_text(text, sizeof(text), o->fps);
		ui_set_value(o->fps_value, text, o->fps != o->fps_default);	/* invariant 10 */
	}
	if (lv_group_get_focused(o->group) == o->fps_row)
		hints(o, o->fps_row);	/* X only while it is not the game's */
}

static void options_deinit(void *self)
{
	struct options *o = self;

	ui_dialog_forget(o->copy_dialog);
	ui_dialog_forget(o->delete_dialog);
	view_input_release(o);
	if (o->watch)
		lv_timer_delete(o->watch);
	/* LVGL deletes the rows after this: none may take the focus and call us */
	lv_group_remove_all_objs(o->group);
	free(o->st);
	free(o);
}

const struct widget_ops options_screen = {
	.name = "options",
	.deps = CTX_SETTINGS | CTX_FILES | CTX_SAVES,
	.init = options_init,
	.update = options_update,
	.deinit = options_deinit,
};
