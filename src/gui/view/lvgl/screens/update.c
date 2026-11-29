/*
 * System update (SCREEN_UPDATE, Settings > System; CTX_UPDATE, ctl_update):
 * the version of the system that runs and of the spare one, in the other
 * A/B slot (the one before an update, or the one an update just
 * installed), the update files found (ACT_UPDATE_SCAN when the screen
 * opens), newest first, each "Install <version>" (but the one that
 * runs), and "Switch to the spare system" when the other slot holds one. A on one asks first; then
 * ACT_UPDATE_INSTALL, ACT_UPDATE_ROLLBACK (the device restarts). While an
 * update installs the screen shows its step and how far the unpacking is;
 * the device can be used meanwhile (the running system is not touched).
 * Installed: "Restart now" (ACT_REBOOT). A start that went back from an
 * updated slot that did not come up is said at the top.
 *
 * A row shows a file (its path), the spare system or the restart: A does
 * what it does to the one the row in focus showed when it went down, let go
 * on a row showing the same (ui_press_down/up()); a scan builds the rows
 * again with the focus on what it was on.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"
#include "gui/action.h"

struct update {
	lv_obj_t *scr, *list, *footer, *hint;
	lv_obj_t *version, *other, *failed;	/* the info rows' values, the note */
	lv_obj_t *dyn;				/* what depends on the files and the install */
	lv_obj_t *progress;			/* RUNNING: its label */
	lv_group_t *group;
	unsigned seq_shown;			/* scans shown, +1: none yet */
	enum update_state state_shown;
	int asked;				/* the file the dialog is about, -1 the rollback */
	char asked_path[256];			/* ...its path (B-2's review 1) */
	struct dialog *dialog;
	struct update_file files[UPDATE_FILES_MAX];	/* those shown */
	int n_files;
	struct ui_press press;			/* what A went down on */
};

/* the user data of a row: a file's index, or one of these */
#define ROW_ROLLBACK (-2)
#define ROW_RESTART (-3)

/* What row r shows as the text ui_press_*() compares, NULL not a row */
static const char *row_key(const struct update *u, lv_obj_t *r, char *buf, size_t size)
{
	int i;

	if (!r)
		return NULL;
	i = (int)(intptr_t)lv_obj_get_user_data(r);
	if (i == ROW_ROLLBACK || i == ROW_RESTART)
		return i == ROW_ROLLBACK ? "the spare system" : "restart";
	if (i < 0 || i >= u->n_files)
		return NULL;
	snprintf(buf, size, "file %s", u->files[i].path);
	return buf;
}

static void on_press(lv_event_t *e)
{
	struct update *u = lv_event_get_user_data(e);
	lv_obj_t *r = lv_event_get_current_target(e);
	char key[UI_PRESS_KEY_MAX];

	ui_press_down(&u->press, r, row_key(u, r, key, sizeof(key)));
}

/* A let go on r (the row in focus now): on what it went down on? */
static bool press_up(struct update *u, lv_obj_t *r)
{
	char key[UI_PRESS_KEY_MAX];

	return ui_press_up(&u->press, r, row_key(u, r, key, sizeof(key)), "update");
}

/* A note's height in whole half rows (round 4: a step onto the last row
 * moves the window as any step; a note out of the grid left part of itself
 * empty at the top, as the options' notes did in round 3's review) */
static void note_fit(lv_obj_t *label)
{
	int32_t unit = ui_caption_h(), h;

	lv_obj_set_height(label, LV_SIZE_CONTENT);
	lv_obj_update_layout(label);
	h = lv_obj_get_height(label);
	if (unit > 0 && h % unit)
		lv_obj_set_height(label, (h + unit - 1) / unit * unit);
}

static lv_obj_t *note(lv_obj_t *parent, const char *text, lv_color_t color)
{
	lv_obj_t *label = lv_label_create(parent);

	lv_obj_set_width(label, LV_PCT(100));
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_color(label, color, 0);
	lv_obj_set_style_pad_ver(label, ui_cell() / 2, 0);
	lv_label_set_text(label, text);
	note_fit(label);
	return label;
}

/* A row: its name and its value at the right (returned); in the group if
 * cb (A on it), what it shows the user data id (a file's index, ROW_*) */
static lv_obj_t *row(struct update *u, lv_obj_t *parent, const char *name, lv_event_cb_t cb, void *ud, int id)
{
	lv_obj_t *r = console_row(parent), *label, *value;

	label = lv_label_create(r);
	lv_obj_set_flex_grow(label, 1);
	lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
	lv_label_set_text(label, name);
	value = lv_label_create(r);
	lv_obj_set_style_text_font(value, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(value, UI_COLOR_DIM, 0);
	lv_label_set_text(value, "");
	if (cb) {
		lv_obj_set_user_data(r, (void *)(intptr_t)id);
		lv_group_add_obj(u->group, r);
		lv_obj_add_event_cb(r, on_press, LV_EVENT_PRESSED, ud);
		lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, ud);
	} else {
		console_row_info(r);	/* the versions: information, captions */
	}
	return value;
}

/* ---- what A does ------------------------------------------------------------ */

static void on_yes(void *ud)
{
	struct update *u = ud;

	if (u->asked >= 0) {
		char *path = strdup(u->asked_path);

		if (path)
			gui_action_post_data(ACT_UPDATE_INSTALL, u->asked, path);
	} else
		gui_action_post(ACT_UPDATE_ROLLBACK, 0);
}

static void on_install(lv_event_t *e)
{
	struct update *u = lv_event_get_user_data(e);
	lv_obj_t *r = lv_event_get_target_obj(e);
	char text[512];
	int i = (int)(intptr_t)lv_obj_get_user_data(r);

	if (!press_up(u, r) || i < 0 || i >= u->n_files)
		return;
	u->asked = i;
	snprintf(u->asked_path, sizeof(u->asked_path), "%s", u->files[i].path);
	snprintf(text, sizeof(text), tr(S_UPD_ASK_FMT), u->files[i].version);
	ui_confirm_owned(u->scr, text, tr(S_UPD_INSTALL), on_yes, NULL, u, &u->dialog);
}

static void on_rollback(lv_event_t *e)
{
	struct update *u = lv_event_get_user_data(e);
	char text[512];

	if (!press_up(u, lv_event_get_target_obj(e)))
		return;
	u->asked = -1;
	snprintf(text, sizeof(text), tr(S_UPD_ROLLBACK_ASK_FMT), lv_label_get_text(u->other));
	ui_confirm_owned(u->scr, text, tr(S_UPD_RESTART), on_yes, NULL, u, &u->dialog);
}

static void on_restart(lv_event_t *e)
{
	if (press_up(lv_event_get_user_data(e), lv_event_get_target_obj(e)))
		gui_action_post(ACT_REBOOT, 0);
}

/* ---- the parts that change -------------------------------------------------- */

static const char *step_text(const char *name)
{
	static const struct { const char *name; enum str_id id; } steps[] = {
		{ "check", S_UPD_STEP_CHECK }, { "verify", S_UPD_STEP_VERIFY },
		{ "format", S_UPD_STEP_FORMAT }, { "unpack", S_UPD_STEP_UNPACK },
		{ "keep", S_UPD_STEP_KEEP }, { "boot", S_UPD_STEP_BOOT },
	};

	for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
		if (!strcmp(steps[i].name, name))
			return tr(steps[i].id);
	return "...";
}

static void show_progress(struct update *u, const struct gui_ctx *c)
{
	char text[256];
	int n;

	if (!u->progress)
		return;
	n = snprintf(text, sizeof(text), tr(S_UPD_RUNNING_FMT), c->update.step, c->update.steps,
		     step_text(c->update.step_name));
	if (c->update.percent >= 0 && n > 0 && (size_t)n < sizeof(text))
		snprintf(text + n, sizeof(text) - (size_t)n, " %d%%", c->update.percent);
	ui_set_text(u->progress, text);
	note_fit(u->progress);
}

/* The row in focus where it is seen: its group gave it the focus when it
 * was added, before the layout knew where it is */
static void show_focused(struct update *u)
{
	lv_obj_t *f = lv_group_get_focused(u->group);

	if (!f)
		return;
	ui_list_show(u->list, f);
}

/* The files, the rollback, the install's state: made again */
static void build(struct update *u, const struct gui_ctx *c)
{
	char text[256], was_buf[UI_PRESS_KEY_MAX], key[UI_PRESS_KEY_MAX];
	lv_obj_t *first = NULL, *again = NULL;
	/* what is in focus, by the rows as they were */
	const char *was = row_key(u, lv_group_get_focused(u->group), was_buf, sizeof(was_buf));

	lv_group_remove_all_objs(u->group);
	ui_hint_set(u->hint, "");	/* the rows' own come with their focus */
	lv_obj_clean(u->dyn);
	/* from the top: what an install ended with is above the rows, then to
	 * the focus (show_focused()) only if it is below the screen */
	lv_obj_scroll_to_y(u->list, 0, LV_ANIM_OFF);
	u->progress = NULL;
	u->n_files = c->update.n_files;
	memcpy(u->files, c->update.files, sizeof(u->files));
	/* a question about a file no longer where it was: taken away */
	if (u->dialog && u->asked >= 0 &&
	    (u->asked >= u->n_files || strcmp(u->files[u->asked].path, u->asked_path))) {
		LOGD("update", "the question's file is gone from its place: taken away");
		ui_dialog_cancel(u->dialog);
	}

	switch (c->update.state) {
	case UPDATE_RUNNING:
		u->progress = note(u->dyn, "", lv_color_white());
		ui_hint_set(u->hint, tr(S_UPD_HINT_RUNNING));	/* what to do meanwhile */
		show_progress(u, c);
		footer_set(u->footer, "B", tr(S_BACK), NULL);
		return;
	case UPDATE_DONE:
		snprintf(text, sizeof(text), tr(S_UPD_DONE_FMT), c->update.result);
		note(u->dyn, text, lv_color_white());
		ui_hint_for(lv_obj_get_parent(row(u, u->dyn, tr(S_UPD_RESTART), on_restart, u, ROW_RESTART)), u->hint,
			    tr(S_UPD_HINT_RESTART));	/* the group's only one: focused */
		footer_set(u->footer, "B", tr(S_BACK), "A", tr(S_OK), NULL);
		show_focused(u);
		return;
	case UPDATE_FAILED:
		snprintf(text, sizeof(text), tr(S_UPD_FAILED_FMT), c->update.result);
		note(u->dyn, text, UI_COLOR_WARN);
		break;
	default:
		break;
	}
	note(u->dyn, tr(S_UPD_FILES), UI_COLOR_DIM);
	for (int i = 0; i < u->n_files; i++) {
		lv_obj_t *value;

		/* the version that runs: nothing to install */
		if (!strcmp(u->files[i].version, c->update.version))
			continue;

		snprintf(text, sizeof(text), tr(S_UPD_INSTALL_FMT), u->files[i].version);
		value = row(u, u->dyn, text, on_install, u, i);
		ui_hint_for(lv_obj_get_parent(value), u->hint, tr(S_UPD_HINT_INSTALL));
		/* where it is: the card or the device */
		ui_set_text(value, strncmp(u->files[i].path, "/games/", 7) ? tr(S_UPD_IN_MEMORY) : tr(S_UPD_ON_CARD));
		if (!first)
			first = lv_obj_get_parent(value);
		if (was && !strcmp(was, row_key(u, lv_obj_get_parent(value), key, sizeof(key))))
			again = lv_obj_get_parent(value);
	}
	if (!first)
		note(u->dyn, c->update.seq ? tr(S_UPD_NONE) : tr(S_OPT_COUNTING), UI_COLOR_DIM);
	if (c->update.other[0] && c->update.state != UPDATE_RUNNING) {
		lv_obj_t *value = row(u, u->dyn, tr(S_UPD_ROLLBACK), on_rollback, u, ROW_ROLLBACK);

		ui_hint_for(lv_obj_get_parent(value), u->hint, tr(S_UPD_HINT_ROLLBACK));
		if (!first)
			first = lv_obj_get_parent(value);
		if (was && !strcmp(was, "the spare system"))
			again = lv_obj_get_parent(value);
	}
	if (first)
		lv_group_focus_obj(again ? again : first);
	if (first)
		footer_set(u->footer, "B", tr(S_BACK), "A", tr(S_OK), NULL);
	else
		footer_set(u->footer, "B", tr(S_BACK), NULL);
	show_focused(u);
}

/* ---- the screen ------------------------------------------------------------- */

static void *update_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct update *u = calloc(1, sizeof(*u));

	(void)parent;
	if (!u)
		return NULL;
	u->group = lv_group_get_default();
	u->seq_shown = (unsigned)-1;
	u->state_shown = (enum update_state)-1;
	u->scr = console_screen(LV_SYMBOL_DOWNLOAD, tr(S_UPDATE));
	u->footer = footer_create(u->scr);
	u->list = screen_body(u->scr);
	lv_obj_set_style_pad_row(u->list, 0, 0);
	u->hint = ui_hint_create(u->scr, u->list);
	ui_list(u->list);	/* the rows of dyn too: whole, the focused one in view */
	*root = u->scr;
	{
		char text[192];

		lv_snprintf(text, sizeof(text), "%s. %s.", tr(S_UPD_LAST_FAILED), tr(S_UPD_LAST_FAILED_WHY));
		u->failed = note(u->list, text, UI_COLOR_WARN);	/* as it was, in one sentence */
	}
	lv_obj_set_hidden(u->failed, true);
	u->version = row(u, u->list, tr(S_UPD_INSTALLED), NULL, NULL, 0);
	u->other = row(u, u->list, tr(S_UPD_PREVIOUS), NULL, NULL, 0);
	u->dyn = lv_obj_create(u->list);
	lv_obj_remove_style_all(u->dyn);
	lv_obj_set_size(u->dyn, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(u->dyn, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scrollable(u->dyn, false);
	ui_list_section(u->dyn);
	footer_set(u->footer, "B", tr(S_BACK), NULL);
	gui_action_post(ACT_UPDATE_SCAN, 0);
	return u;
}

static void update_update(void *self, const struct gui_ctx *ctx, uint32_t changed)
{
	struct update *u = self;

	(void)changed;
	lv_obj_set_hidden(u->failed, !ctx->update.last_failed);
	ui_set_text(u->version, ctx->update.version[0] ? ctx->update.version : "?");
	ui_set_text(u->other, ctx->update.other[0] ? ctx->update.other : tr(S_OPT_NONE));
	if (ctx->update.seq != u->seq_shown || ctx->update.state != u->state_shown) {
		u->seq_shown = ctx->update.seq;
		u->state_shown = ctx->update.state;
		build(u, ctx);
	} else if (ctx->update.state == UPDATE_RUNNING) {
		show_progress(u, ctx);
	}
}

static void update_deinit(void *self)
{
	struct update *u = self;

	ui_dialog_forget(u->dialog);
	lv_group_remove_all_objs(u->group);
	free(u);
}

const struct widget_ops update_screen = {
	.name = "update",
	.deps = CTX_UPDATE,
	.init = update_init,
	.update = update_update,
	.deinit = update_deinit,
};
