/*
 * The memory calibration (SCREEN_MEMCAL, Settings > System; CTX_MEMCAL,
 * ctl_memcal): what it is for, the corrections kept now (and whether this
 * start uses them), an interrupted run (the device restarted in one).
 * "Start the calibration" (or "Continue") asks first - a game minimised is
 * closed if the player says so -, then ACT_MEMCAL_START; meanwhile how far
 * it is and "Stop" (ACT_MEMCAL_STOP). Done: the memory lines that need a
 * correction (the bit of the word each one carries, the steps), "Save and
 * restart", "Save" (ACT_MEMCAL_SAVE), "Do not save" (ACT_MEMCAL_DISCARD).
 * "Remove the corrections" asks first (ACT_MEMCAL_CLEAR). The status is
 * read again when the screen opens (ACT_MEMCAL_STATUS).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "games/game.h"
#include "gui/action.h"

struct memcal {
	lv_obj_t *scr, *list, *footer;
	lv_obj_t *kept, *not_used;		/* the info row's value, its note */
	lv_obj_t *dyn;				/* what depends on the state */
	lv_obj_t *progress;			/* RUNNING: its label */
	lv_group_t *group;
	unsigned seq_shown;			/* status reads shown, +1: none yet */
	enum memcal_state state_shown;
	int unfinished_shown;
	bool resume;				/* the dialog is about Continue */
};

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

static void on_focused(lv_event_t *e)
{
	/* the rows' parent does not scroll, the screen's body does: up the tree */
	lv_obj_scroll_to_view_recursive(lv_event_get_target_obj(e), LV_ANIM_ON);
}

/* A row: its name and its value at the right (returned); in the group if cb */
static lv_obj_t *row(struct memcal *m, lv_obj_t *parent, const char *name, lv_event_cb_t cb)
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
		lv_group_add_obj(m->group, r);
		lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, m);
		lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, m);
	}
	return value;
}

/* ---- what A does ------------------------------------------------------------ */

static void do_start(void *ud)
{
	struct memcal *m = ud;

	gui_action_post(ACT_MEMCAL_START, m->resume);
}

static void close_game_and_start(void *ud)
{
	view_video_set(VIDEO_NONE);	/* ends the minimised game */
	do_start(ud);
}

static void ask_start(struct memcal *m, bool resume)
{
	struct game_ref running = view_game();
	char text[512];

	m->resume = resume;
	if (view_video_minimized() != VIDEO_NONE && running.def) {
		snprintf(text, sizeof(text), tr(S_MC_GAME_FMT), game_title(running));
		ui_confirm(m->scr, text, tr(S_CLOSE_AND_START), close_game_and_start, m);
		return;
	}
	if (view_video_minimized() != VIDEO_NONE)
		view_video_set(VIDEO_NONE);	/* not a game: nothing to keep */
	ui_confirm(m->scr, tr(S_MC_START_ASK), resume ? tr(S_MC_RESUME) : tr(S_MC_START), do_start, m);
}

static void on_start(lv_event_t *e)
{
	ask_start(lv_event_get_user_data(e), false);
}

static void on_resume(lv_event_t *e)
{
	ask_start(lv_event_get_user_data(e), true);
}

static void on_stop(lv_event_t *e)
{
	(void)e;
	gui_action_post(ACT_MEMCAL_STOP, 0);
}

static void on_save_restart(lv_event_t *e)
{
	(void)e;
	gui_action_post(ACT_MEMCAL_SAVE, 1);
}

static void on_save(lv_event_t *e)
{
	(void)e;
	gui_action_post(ACT_MEMCAL_SAVE, 0);
}

static void on_discard(lv_event_t *e)
{
	(void)e;
	gui_action_post(ACT_MEMCAL_DISCARD, 0);
}

static void do_clear(void *ud)
{
	(void)ud;
	gui_action_post(ACT_MEMCAL_CLEAR, 0);
	ui_toast(tr(S_MC_CLEARED));
}

static void on_clear(lv_event_t *e)
{
	struct memcal *m = lv_event_get_user_data(e);

	ui_confirm(m->scr, tr(S_MC_CLEAR_ASK), tr(S_MC_CLEAR), do_clear, m);
}

static void on_restart(lv_event_t *e)
{
	(void)e;
	gui_action_post(ACT_REBOOT, 0);
}

/* ---- the parts that change -------------------------------------------------- */

static const char *why_text(const char *why)
{
	if (!strcmp(why, "trained"))
		return tr(S_MC_WHY_TRAINED);
	if (!strcmp(why, "lowering"))
		return tr(S_MC_WHY_LOWERING);
	if (!strcmp(why, "stopped"))
		return tr(S_MC_WHY_STOPPED);
	if (!strcmp(why, "save"))
		return tr(S_MC_WHY_SAVE);
	return tr(S_MC_WHY_OTHER);
}

static void show_progress(struct memcal *m, const struct gui_ctx *c)
{
	char text[128];

	if (!m->progress)
		return;
	snprintf(text, sizeof(text), tr(S_MC_RUNNING_FMT), c->memcal.percent > 0 ? c->memcal.percent : 0);
	ui_set_text(m->progress, text);
}

static void show_focused(struct memcal *m)
{
	lv_obj_t *f = lv_group_get_focused(m->group);

	if (!f)
		return;
	lv_obj_update_layout(m->scr);
	lv_obj_scroll_to_view_recursive(f, LV_ANIM_OFF);
}

/* The rows of the state: made again */
static void build(struct memcal *m, const struct gui_ctx *c)
{
	char text[256];
	lv_obj_t *v;

	lv_group_remove_all_objs(m->group);
	lv_obj_clean(m->dyn);
	lv_obj_scroll_to_y(m->list, 0, LV_ANIM_OFF);
	m->progress = NULL;

	switch (c->memcal.state) {
	case MEMCAL_RUNNING:
		m->progress = note(m->dyn, "", lv_color_white());
		lv_obj_set_style_text_font(m->progress, UI_FONT_MID, 0);
		note(m->dyn, tr(S_MC_RUNNING_NOTE), UI_COLOR_DIM);
		row(m, m->dyn, tr(S_MC_STOP), on_stop);
		show_progress(m, c);
		footer_set(m->footer, "B", tr(S_BACK), "A", tr(S_OK), NULL);
		show_focused(m);
		return;
	case MEMCAL_DONE:
		if (!c->memcal.n_lanes) {
			note(m->dyn, tr(S_MC_DONE_NONE), lv_color_white());
		} else {
			snprintf(text, sizeof(text), tr(S_MC_DONE_FMT), c->memcal.n_lanes);
			note(m->dyn, text, lv_color_white());
			for (int i = 0; i < c->memcal.n_lanes; i++) {
				snprintf(text, sizeof(text), tr(S_MC_LANE_FMT), c->memcal.lanes[i].bit);
				v = row(m, m->dyn, text, NULL);
				snprintf(text, sizeof(text), "%+d", c->memcal.lanes[i].steps);
				ui_set_text(v, text);
			}
		}
		row(m, m->dyn, tr(S_MC_SAVE_RESTART), on_save_restart);
		row(m, m->dyn, tr(S_MC_SAVE), on_save);
		row(m, m->dyn, tr(S_MC_DISCARD), on_discard);
		footer_set(m->footer, "B", tr(S_BACK), "A", tr(S_OK), NULL);
		show_focused(m);
		return;
	case MEMCAL_SAVED:
		note(m->dyn, c->memcal.line[0] ? tr(S_MC_SAVED) : tr(S_MC_SAVED_NONE), lv_color_white());
		row(m, m->dyn, tr(S_UPD_RESTART), on_restart);
		break;
	case MEMCAL_FAILED:
		snprintf(text, sizeof(text), tr(S_MC_FAILED_FMT), why_text(c->memcal.why));
		note(m->dyn, text, UI_COLOR_WARN);
		break;
	default:
		break;
	}
	if (c->memcal.unfinished > 0) {
		snprintf(text, sizeof(text), tr(S_MC_INTERRUPTED_FMT), c->memcal.unfinished);
		note(m->dyn, text, UI_COLOR_WARN);
		row(m, m->dyn, tr(S_MC_RESUME), on_resume);
	}
	row(m, m->dyn, tr(S_MC_START), on_start);
	if (c->memcal.kept > 0)
		row(m, m->dyn, tr(S_MC_CLEAR), on_clear);
	footer_set(m->footer, "B", tr(S_BACK), "A", tr(S_OK), NULL);
	show_focused(m);
}

/* ---- the screen ------------------------------------------------------------- */

static void *memcal_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct memcal *m = calloc(1, sizeof(*m));

	(void)parent;
	if (!m)
		return NULL;
	m->group = lv_group_get_default();
	m->seq_shown = (unsigned)-1;
	m->state_shown = (enum memcal_state)-1;
	m->unfinished_shown = -1;
	m->scr = console_screen(LV_SYMBOL_SETTINGS, tr(S_MEMCAL));
	m->footer = footer_create(m->scr);
	m->list = screen_body(m->scr);
	lv_obj_set_style_pad_row(m->list, 0, 0);
	lv_obj_set_scroll_dir(m->list, LV_DIR_VER);
	*root = m->scr;
	note(m->list, tr(S_MC_ABOUT), UI_COLOR_DIM);
	m->kept = row(m, m->list, tr(S_MC_CORRECTIONS), NULL);
	m->not_used = note(m->list, tr(S_MC_NOT_USED), UI_COLOR_WARN);
	lv_obj_set_hidden(m->not_used, true);
	m->dyn = lv_obj_create(m->list);
	lv_obj_remove_style_all(m->dyn);
	lv_obj_set_size(m->dyn, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(m->dyn, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scrollable(m->dyn, false);
	footer_set(m->footer, "B", tr(S_BACK), NULL);
	gui_action_post(ACT_MEMCAL_STATUS, 0);
	return m;
}

static void memcal_update(void *self, const struct gui_ctx *ctx, uint32_t changed)
{
	struct memcal *m = self;
	char text[64];

	(void)changed;
	if (ctx->memcal.kept < 0)
		ui_set_text(m->kept, "...");
	else if (!ctx->memcal.kept)
		ui_set_text(m->kept, tr(S_MC_NONE));
	else {
		snprintf(text, sizeof(text), tr(S_MC_LANES_FMT), ctx->memcal.kept);
		ui_set_text(m->kept, text);
	}
	lv_obj_set_hidden(m->not_used, ctx->memcal.kept < 0 || ctx->memcal.kept_used);
	if (ctx->memcal.seq != m->seq_shown || ctx->memcal.state != m->state_shown ||
	    ctx->memcal.unfinished != m->unfinished_shown) {
		m->seq_shown = ctx->memcal.seq;
		m->state_shown = ctx->memcal.state;
		m->unfinished_shown = ctx->memcal.unfinished;
		build(m, ctx);
	} else if (ctx->memcal.state == MEMCAL_RUNNING) {
		show_progress(m, ctx);
	}
}

static void memcal_deinit(void *self)
{
	struct memcal *m = self;

	lv_group_remove_all_objs(m->group);
	free(m);
}

const struct widget_ops memcal_screen = {
	.name = "memcal",
	.deps = CTX_MEMCAL,
	.init = memcal_init,
	.update = memcal_update,
	.deinit = memcal_deinit,
};
