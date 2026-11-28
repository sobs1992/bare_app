/*
 * Installing games (SCREEN_INSTALL, the "+" round button of home;
 * CTX_INSTALL, ctl_install, the SDK's game-install): what the games card's
 * "install" folder holds (ACT_INSTALL_SCAN when the screen opens), a row
 * each: the game its recipe found (new, or on the card already: then A
 * replaces it after a question), a folder without a recipe (A: its
 * program chosen from the list, the likeliest first, then installed as a
 * Windows game), an installer (GOG's setup_*.exe: unpacked on the card
 * first, the percent shown, its files deleted after; an .exe that is not
 * one this device unpacks is said so). X deletes an entry after a question.
 * While a game installs the screen shows the step; then that it is on the
 * home screen, and what its recipe could not get on the device; or what
 * went wrong. Y scans again (a folder copied while the screen is open).
 *
 * A row shows an entry: a question is about that entry (its path), and the
 * action names it (control does nothing if its list has another there,
 * B-2's review 1); a scan that comes while the question is up and has not
 * that entry where it was takes the question away. A does what it does to
 * the entry (or program) the row in focus showed when it went down, let go
 * on a row showing the same (ui_press_down/up()); a scan builds the rows
 * again with the focus on the entry it was on. An installer this device
 * cannot unpack says why in a box with OK (not a notification: too long).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"
#include "gui/action.h"

struct install {
	lv_obj_t *scr, *list, *footer, *hint, *dyn, *progress;
	lv_group_t *group;
	unsigned seq_shown;
	enum install_state state_shown;
	struct install_entry entries[INSTALL_ENTRIES_MAX];
	int n;
	int picking;		/* the unknown entry whose program is chosen, -1 none */
	char picking_path[256];	/* ...its path */
	int asked;		/* INSTALL_ARG the dialog is about */
	int removing;		/* the entry the removal dialog is about, -1 an install's */
	char asked_path[256];	/* the entry the dialog is about (both) */
	struct dialog *dialog;
	struct ui_press press;	/* what A went down on */
};

#define PROGRAM_ROW 0x10000	/* + k: the user data of program k's row */

static void build(struct install *u, const struct gui_ctx *c);
static void on_key(lv_event_t *e);
static void on_press(lv_event_t *e);

static lv_obj_t *note(lv_obj_t *parent, const char *text, lv_color_t color)
{
	lv_obj_t *label = lv_label_create(parent);

	lv_obj_set_width(label, LV_PCT(100));
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_color(label, color, 0);
	lv_obj_set_style_pad_ver(label, ui_cell() / 2, 0);
	lv_label_set_text(label, text);
	return label;
}

/* A row: its name, its value at the right (returned); A calls cb with its
 * user data i */
static lv_obj_t *row(struct install *u, const char *name, lv_event_cb_t cb, int i)
{
	lv_obj_t *r = console_row(u->dyn), *label, *value;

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
		lv_obj_set_user_data(r, (void *)(intptr_t)i);
		lv_group_add_obj(u->group, r);
		lv_obj_add_event_cb(r, on_press, LV_EVENT_PRESSED, u);
		lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, u);
		lv_obj_add_event_cb(r, on_key, LV_EVENT_KEY, u);	/* keys go to the focus */
	}
	return value;
}

static void show_focused(struct install *u)
{
	lv_obj_t *f = lv_group_get_focused(u->group);

	if (!f)
		return;
	ui_list_show(u->list, f);
}

/* The entity row r shows as the text ui_press_*() compares: an entry (its
 * path) or, while its programs are listed, one of them; NULL not a row */
static const char *row_key(const struct install *u, lv_obj_t *r, char *buf, size_t size)
{
	int i;

	if (!r || r == u->list)
		return NULL;
	i = (int)(intptr_t)lv_obj_get_user_data(r);
	if (i >= PROGRAM_ROW) {	/* a program's row: of the entry picked, if one is */
		const struct install_entry *e = &u->entries[u->picking >= 0 ? u->picking : 0];

		i -= PROGRAM_ROW;
		if (u->picking < 0 || i >= e->n_exes)
			return NULL;
		snprintf(buf, size, "program %s of %s", e->exes[i], e->path);
	} else {
		if (i < 0 || i >= u->n)
			return NULL;
		snprintf(buf, size, "entry %s", u->entries[i].path);
	}
	return buf;
}

static void on_press(lv_event_t *e)
{
	struct install *u = lv_event_get_user_data(e);
	lv_obj_t *r = lv_event_get_current_target(e);
	char key[UI_PRESS_KEY_MAX];

	ui_press_down(&u->press, r, row_key(u, r, key, sizeof(key)));
}

/* A let go on r (the row in focus now): on the entity it went down on? */
static bool press_up(struct install *u, lv_obj_t *r)
{
	char key[UI_PRESS_KEY_MAX];

	return ui_press_up(&u->press, r, row_key(u, r, key, sizeof(key)), "install");
}

/* ---- what A does ------------------------------------------------------------ */

static void on_yes(void *ud)
{
	struct install *u = ud;
	char *path = strdup(u->asked_path);

	u->picking = -1;
	if (path)
		gui_action_post_data(ACT_INSTALL_GAME, u->asked, path);
}

static void ask(struct install *u, int arg)
{
	const struct install_entry *e = &u->entries[INSTALL_ARG_ENTRY(arg)];
	char text[1024];

	u->asked = arg;
	u->removing = -1;
	if (INSTALL_ARG_REPLACE(arg))
		snprintf(text, sizeof(text), tr(S_INST_REPLACE_FMT), e->title);
	else if (INSTALL_ARG_EXE(arg) >= 0)
		snprintf(text, sizeof(text), tr(S_INST_UNKNOWN_ASK_FMT), e->title, e->exes[INSTALL_ARG_EXE(arg)]);
	else if (e->installer)
		snprintf(text, sizeof(text), tr(S_INST_SETUP_ASK_FMT), e->title, e->size_mb);
	else
		snprintf(text, sizeof(text), tr(S_INST_ASK_FMT), e->title);
	if (e->installer && (INSTALL_ARG_REPLACE(arg) || INSTALL_ARG_EXE(arg) >= 0)) {
		size_t have = strlen(text);

		snprintf(text + have, sizeof(text) - have, tr(S_INST_SETUP_NOTE_FMT), e->size_mb);
	}
	if (e->needs[0]) {
		size_t have = strlen(text);

		snprintf(text + have, sizeof(text) - have, tr(S_INST_NEEDS_FMT), e->needs);
	}
	snprintf(u->asked_path, sizeof(u->asked_path), "%s", e->path);
	ui_confirm_owned(u->scr, text, tr(S_UPD_INSTALL), on_yes, NULL, u, &u->dialog);
}

static void on_entry(lv_event_t *e)
{
	struct install *u = lv_event_get_user_data(e);
	int i = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e));
	const struct gui_ctx *c = view_ctx();

	if (!press_up(u, lv_event_get_target_obj(e)) || i < 0 || i >= u->n)
		return;
	switch (u->entries[i].state) {
	case INSTALL_NEW:
		ask(u, INSTALL_ARG(i, -1, false));
		break;
	case INSTALL_THERE:
		ask(u, INSTALL_ARG(i, -1, true));
		break;
	case INSTALL_UNKNOWN:
		if (!u->entries[i].n_exes) {
			ui_note(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(S_INST_NO_PROGRAM));
			break;
		}
		u->picking = i;	/* the list of its programs */
		snprintf(u->picking_path, sizeof(u->picking_path), "%s", u->entries[i].path);
		if (c)
			build(u, c);
		break;
	default:
		ui_info(u->scr, tr(S_INST_INSTALLER));
		break;
	}
}

static void on_program(lv_event_t *e)
{
	struct install *u = lv_event_get_user_data(e);
	int k = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e)) - PROGRAM_ROW;

	if (!press_up(u, lv_event_get_target_obj(e)))
		return;
	if (u->picking >= 0 && k >= 0 && k < u->entries[u->picking].n_exes)
		ask(u, INSTALL_ARG(u->picking, k, false));
}

static void on_remove_yes(void *ud)
{
	struct install *u = ud;
	char *path = strdup(u->asked_path);

	if (path)
		gui_action_post_data(ACT_INSTALL_REMOVE, u->removing, path);
}

static void on_key(lv_event_t *e)
{
	struct install *u = lv_event_get_user_data(e);
	uint32_t key = lv_event_get_key(e);
	const struct gui_ctx *c = view_ctx();
	lv_obj_t *target = lv_event_get_target_obj(e);

	if (key == UI_LV_KEY_ALT && u->picking < 0 && target != u->list) {
		int i = (int)(intptr_t)lv_obj_get_user_data(target);	/* X: delete the entry */
		char text[512];

		if (i < 0 || i >= u->n)
			return;
		u->removing = i;
		snprintf(u->asked_path, sizeof(u->asked_path), "%s", u->entries[i].path);
		snprintf(text, sizeof(text), tr(S_INST_REMOVE_ASK_FMT), u->entries[i].title);
		ui_confirm_owned(u->scr, text, tr(S_FILES_DELETE), on_remove_yes, NULL, u, &u->dialog);
	} else if (key == LV_KEY_ESC && u->picking >= 0) {
		u->picking = -1;	/* B: back to the entries, not out */
		port_input_take_back();
		if (c)
			build(u, c);
	} else if (key == UI_LV_KEY_ALT2) {
		gui_action_post(ACT_INSTALL_SCAN, 0);
	}
}

/* ---- the parts that change -------------------------------------------------- */

static const char *step_text(const char *name)
{
	static const struct { const char *name; enum str_id id; } steps[] = {
		{ "find", S_INST_STEP_FIND }, { "unpack", S_INST_STEP_UNPACK },
		{ "files", S_INST_STEP_FILES }, { "extras", S_INST_STEP_EXTRAS },
		{ "cover", S_INST_STEP_COVER }, { "prepare", S_INST_STEP_PREPARE }, { "data", S_INST_STEP_DATA },
		{ "finish", S_INST_STEP_FINISH },
	};

	for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
		if (!strcmp(steps[i].name, name))
			return tr(steps[i].id);
	return "...";
}

static void show_progress(struct install *u, const struct gui_ctx *c)
{
	char text[256];

	if (!u->progress)
		return;
	if (c->install.removing)
		snprintf(text, sizeof(text), tr(S_INST_REMOVING_FMT), c->install.result);
	else if (c->install.percent >= 0 && !strcmp(c->install.step_name, "unpack"))
		snprintf(text, sizeof(text), tr(S_INST_RUNNING_PCT_FMT), c->install.result, c->install.step,
			 c->install.steps, step_text(c->install.step_name), c->install.percent);
	else
		snprintf(text, sizeof(text), tr(S_INST_RUNNING_FMT), c->install.result, c->install.step,
			 c->install.steps, step_text(c->install.step_name));
	ui_set_text(u->progress, text);
}

static const char *state_text(enum install_entry_state s)
{
	switch (s) {
	case INSTALL_NEW: return tr(S_INST_NEW);
	case INSTALL_THERE: return tr(S_INST_THERE);
	case INSTALL_UNKNOWN: return tr(S_INST_UNKNOWN);
	default: return tr(S_INST_INSTALLER_SHORT);
	}
}

/* The row showing key in focus, if there is one (the focus stays on its
 * entry when the rows are made again) */
static void focus_key(struct install *u, const char *key)
{
	char buf[UI_PRESS_KEY_MAX];
	uint32_t n = lv_group_get_obj_count(u->group);

	for (uint32_t k = 0; key && k < n; k++) {
		lv_obj_t *r = lv_group_get_obj_by_index(u->group, k);
		const char *rk = row_key(u, r, buf, sizeof(buf));

		if (rk && !strcmp(rk, key)) {
			lv_group_focus_obj(r);
			return;
		}
	}
}

static void build(struct install *u, const struct gui_ctx *c)
{
	char text[512], was_buf[UI_PRESS_KEY_MAX];
	/* the entity in focus, by the rows as they were */
	const char *was = row_key(u, lv_group_get_focused(u->group), was_buf, sizeof(was_buf));

	lv_group_remove_all_objs(u->group);
	ui_hint_set(u->hint, tr(S_INST_HINT_HOW));	/* the rows' own come with their focus */
	lv_obj_clean(u->dyn);
	/* from the top: what an install ended with is above the rows, then to
	 * the focus (show_focused()) only if it is below the screen */
	lv_obj_scroll_to_y(u->list, 0, LV_ANIM_OFF);
	u->progress = NULL;
	u->n = c->install.n;
	memcpy(u->entries, c->install.entries, sizeof(u->entries));
	/* what the question and the programs are about is still where it was */
	if (u->picking >= u->n || (u->picking >= 0 && strcmp(u->entries[u->picking].path, u->picking_path)))
		u->picking = -1;
	if (u->dialog) {
		int i = u->removing >= 0 ? u->removing : INSTALL_ARG_ENTRY(u->asked);

		if (i < 0 || i >= u->n || strcmp(u->entries[i].path, u->asked_path)) {
			LOGD("install", "the question's entry is gone from its place: taken away");
			ui_dialog_cancel(u->dialog);
		}
	}

	if (c->install.state == INSTALL_RUNNING) {
		u->progress = note(u->dyn, "", lv_color_white());
		ui_hint_set(u->hint, tr(S_INST_RUNNING_NOTE));
		show_progress(u, c);
		footer_set(u->footer, "B", tr(S_BACK), NULL);
		return;
	}
	if (c->install.state == INSTALL_DONE) {
		snprintf(text, sizeof(text), tr(c->install.removing ? S_INST_REMOVED_FMT : S_INST_DONE_FMT),
			 c->install.result);
		note(u->dyn, text, lv_color_white());
		if (c->install.n_skipped) {
			snprintf(text, sizeof(text), tr(S_INST_SKIPPED_FMT), c->install.skipped);
			note(u->dyn, text, UI_COLOR_WARN);
		}
		if (c->install.prepare_failed)
			note(u->dyn, tr(S_INST_PREPARE_FAILED), UI_COLOR_WARN);
	} else if (c->install.state == INSTALL_FAILED) {
		char why[256];

		switch (c->install.fail) {
		case INSTALL_FAIL_GONE:
			snprintf(why, sizeof(why), "%s", tr(S_INST_ERR_GONE));
			break;
		case INSTALL_FAIL_UNKNOWN:
			snprintf(why, sizeof(why), "%s", tr(S_INST_ERR_UNKNOWN));
			break;
		case INSTALL_FAIL_EXISTS:
			snprintf(why, sizeof(why), tr(S_INST_ERR_EXISTS_FMT), c->install.result);
			break;
		case INSTALL_FAIL_ROOM:
			snprintf(why, sizeof(why), tr(S_INST_ERR_ROOM_FMT), c->install.result);
			break;
		case INSTALL_FAIL_CARD:
			snprintf(why, sizeof(why), "%s", tr(S_INST_ERR_CARD));
			break;
		case INSTALL_FAIL_SETUP:
			snprintf(why, sizeof(why), "%s", tr(S_INST_ERR_SETUP));
			break;
		case INSTALL_FAIL_BUSY:
			snprintf(why, sizeof(why), "%s", tr(S_INST_ERR_BUSY));
			break;
		default:	/* game-install's own words */
			snprintf(why, sizeof(why), "%s", c->install.result);
			break;
		}
		snprintf(text, sizeof(text), tr(c->install.removing ? S_INST_REMOVE_FAILED_FMT : S_INST_FAILED_FMT),
			 why);
		note(u->dyn, text, UI_COLOR_WARN);
	}

	if (u->picking >= 0) {
		const struct install_entry *e = &u->entries[u->picking];

		snprintf(text, sizeof(text), tr(S_INST_PICK_FMT), e->title);
		note(u->dyn, text, UI_COLOR_DIM);
		for (int k = 0; k < e->n_exes; k++)
			row(u, e->exes[k], on_program, PROGRAM_ROW + k);
		focus_key(u, was);
		footer_set(u->footer, "B", tr(S_BACK), "A", tr(S_OK), NULL);
		show_focused(u);
		return;
	}
	if (!u->n) {
		note(u->dyn, c->install.seq ? tr(S_INST_EMPTY) : tr(S_OPT_COUNTING), UI_COLOR_DIM);
		footer_set(u->footer, "Y", tr(S_INST_RESCAN), "B", tr(S_BACK), NULL);
		/* no rows: the body takes Y */
		lv_group_add_obj(u->group, u->list);
		lv_group_focus_obj(u->list);
		return;
	}
	note(u->dyn, tr(S_INST_FOUND), UI_COLOR_DIM);
	for (int i = 0; i < u->n; i++) {
		lv_obj_t *value = row(u, u->entries[i].title, on_entry, i);

		ui_hint_for(lv_obj_get_parent(value), u->hint, tr(S_INST_HINT_HOW));
		if (u->entries[i].needs[0]) {	/* files to add first: said in the question */
			ui_set_text(value, tr(S_INST_NEEDS_SHORT));
			lv_obj_set_style_text_color(value, UI_COLOR_WARN, 0);
		} else {
			ui_set_text(value, state_text(u->entries[i].state));
		}
	}
	focus_key(u, was);
	footer_set(u->footer, "X", tr(S_FILES_DELETE), "Y", tr(S_INST_RESCAN), "B", tr(S_BACK), "A", tr(S_OK),
		   NULL);
	show_focused(u);
}

/* ---- the screen ------------------------------------------------------------- */

static void *install_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct install *u = calloc(1, sizeof(*u));

	(void)parent;
	if (!u)
		return NULL;
	u->group = lv_group_get_default();
	u->seq_shown = (unsigned)-1;
	u->state_shown = (enum install_state)-1;
	u->picking = -1;
	u->scr = console_screen(LV_SYMBOL_PLUS, tr(S_INSTALL_GAMES));
	u->footer = footer_create(u->scr);
	u->list = screen_body(u->scr);
	lv_obj_set_style_pad_row(u->list, 0, 0);
	u->hint = ui_hint_create(u->scr, u->list);
	ui_list(u->list);	/* the rows of dyn too: whole, the focused one in view */
	*root = u->scr;
	u->dyn = lv_obj_create(u->list);
	lv_obj_remove_style_all(u->dyn);
	lv_obj_set_size(u->dyn, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(u->dyn, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scrollable(u->dyn, false);
	ui_list_section(u->dyn);
	/* the keys go to the focused object: each row has on_key, the body
	 * too (in focus while there is no row) */
	lv_obj_set_style_outline_width(u->list, 0, LV_STATE_FOCUS_KEY);
	lv_obj_set_style_outline_width(u->list, 0, LV_STATE_FOCUSED);
	lv_obj_add_event_cb(u->list, on_key, LV_EVENT_KEY, u);
	footer_set(u->footer, "B", tr(S_BACK), NULL);
	gui_action_post(ACT_INSTALL_SCAN, 1);	/* 1: opened, the last result is old */
	return u;
}

static void install_update(void *self, const struct gui_ctx *ctx, uint32_t changed)
{
	struct install *u = self;

	(void)changed;
	if (ctx->install.seq != u->seq_shown || ctx->install.state != u->state_shown) {
		u->seq_shown = ctx->install.seq;
		u->state_shown = ctx->install.state;
		build(u, ctx);
	} else if (ctx->install.state == INSTALL_RUNNING) {
		show_progress(u, ctx);
	}
}

static void install_deinit(void *self)
{
	struct install *u = self;

	ui_dialog_forget(u->dialog);
	lv_group_remove_all_objs(u->group);
	free(u);
}

const struct widget_ops install_screen = {
	.name = "install",
	.deps = CTX_INSTALL,
	.init = install_init,
	.update = install_update,
	.deinit = install_deinit,
};
