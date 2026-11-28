/*
 * The memory calibration (SCREEN_MEMCAL, Settings > System; CTX_MEMCAL,
 * ctl_memcal). At rest: the corrections kept now (and
 * whether this start uses them), an interrupted run (killed at this start,
 * or the device restarted in it; one that goes on in the background), the
 * last run's end. "Start the calibration" (or "Continue") asks first - a
 * minimised game or other program is closed if the player says so -, then
 * ACT_MEMCAL_START. Running: only how far it is (a bar, the minutes left),
 * what not to do, "Stop the calibration" (ACT_MEMCAL_STOP); the status bar
 * shows the percent on every screen. Done: one line of what needs a
 * correction (the bits of the word), "Save and restart", "Save"
 * (ACT_MEMCAL_SAVE), "Do not save" (ACT_MEMCAL_DISCARD); with nothing to
 * correct, saving also removes corrections kept from before, and it says
 * so. "Remove the corrections" asks first (ACT_MEMCAL_CLEAR). The status
 * is read again when the screen opens (ACT_MEMCAL_STATUS); the rows are
 * made again only when the state, a status read or the interrupted run
 * changed (ctl_memcal publishes each in one update). What each action
 * does (what the calibration is for, what not to do while it runs) is on
 * the hint line while its row has the focus (invariant 11).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"
#include "core/util.h"
#include "games/game.h"
#include "gui/action.h"

#define RUN_MIN 8	/* minutes a whole run takes (ddr-calibrate: 7.5) */

struct memcal {
	lv_obj_t *scr, *list, *footer, *hint;
	lv_obj_t *info;				/* at rest: what it is for, what is kept */
	lv_obj_t *kept, *not_used;		/* the kept row's value, its note */
	lv_obj_t *dyn;				/* what depends on the state */
	lv_obj_t *progress, *bar, *left;	/* RUNNING */
	lv_group_t *group;
	unsigned seq_shown;			/* status reads shown, +1: none yet */
	enum memcal_state state_shown;
	int unfinished_shown, kind_shown;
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

/* A row: its name and its value at the right (returned); in the group if cb */
static lv_obj_t *row(struct memcal *m, lv_obj_t *parent, const char *name, lv_event_cb_t cb);

/* An action's row with what it does on the hint line (invariant 11) */
static void action(struct memcal *m, const char *name, lv_event_cb_t cb, enum str_id hint)
{
	lv_obj_t *value = row(m, m->dyn, name, cb);

	ui_hint_for(lv_obj_get_parent(value), m->hint, tr(hint));
}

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
		lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, m);
	} else {
		console_row_info(r);	/* information ("Corrections"): a caption, not an item */
	}
	return value;
}

/* "N lines" with the noun as the number wants it */
static void lines_text(char *buf, size_t size, int n)
{
	bool ru = !strcmp(i18n_lang(), "ru");
	int one = ru ? n % 10 == 1 && n % 100 != 11 : n == 1;
	int few = ru && n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14);

	snprintf(buf, size, tr(one ? S_MC_LINES_ONE_FMT : few ? S_MC_LINES_FEW_FMT : S_MC_LINES_MANY_FMT), n);
}

/* ---- what A does ------------------------------------------------------------ */

static void do_start(void *ud)
{
	struct memcal *m = ud;

	gui_action_post(ACT_MEMCAL_START, m->resume);
}

static void close_and_start(void *ud)
{
	view_video_set(VIDEO_NONE);	/* ends what is minimised */
	do_start(ud);
}

static void ask_start(struct memcal *m, bool resume)
{
	struct game_ref running = view_game();
	char text[512];

	m->resume = resume;
	if (view_video_minimized() != VIDEO_NONE) {
		if (running.def) {
			/* the one question about closing a game, about this run */
			snprintf(text, sizeof(text), tr(S_MC_GAME_FMT), game_title(running));
			ui_close_and_start_text(m->scr, text, do_start, m);
			return;
		}
		snprintf(text, sizeof(text), "%s", tr(S_MC_OTHER_MINIMISED));
		ui_confirm(m->scr, text, tr(S_CLOSE_AND_START), close_and_start, m);
		return;
	}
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
	ui_note(LV_SYMBOL_OK, UI_NOTE_OK, tr(S_MC_CLEARED));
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
	if (!strcmp(why, "killed"))
		return tr(S_MC_WHY_KILLED);
	if (!strcmp(why, "busy"))
		return tr(S_MC_WHY_BUSY);
	if (!strcmp(why, "save"))
		return tr(S_MC_WHY_SAVE);
	return tr(S_MC_WHY_OTHER);
}

/* RUNNING: the percent, the bar, the minutes left (from how fast it went so far) */
static void show_progress(struct memcal *m, const struct gui_ctx *c)
{
	int p = c->memcal.percent > 0 ? c->memcal.percent : 0, p0 = c->memcal.percent_start, left;
	uint64_t ms = now_ms() - c->memcal.started_ms;
	char text[128];

	if (!m->progress)
		return;
	snprintf(text, sizeof(text), tr(S_MC_RUNNING_FMT), p);
	ui_set_text(m->progress, text);
	lv_bar_set_value(m->bar, p, LV_ANIM_OFF);
	if (p0 >= 0 && p - p0 >= 3)	/* started_ms: at its first percent */
		left = (int)((ms * (uint64_t)(100 - p) / (uint64_t)(p - p0) + 59999) / 60000);
	else
		left = (RUN_MIN * (100 - p) + 99) / 100;
	snprintf(text, sizeof(text), tr(S_MC_LEFT_FMT), left > 0 ? left : 1);
	ui_set_text(m->left, text);
}

static void show_focused(struct memcal *m)
{
	lv_obj_t *f = lv_group_get_focused(m->group);

	lv_obj_update_layout(m->scr);
	lv_obj_scroll_to_y(m->list, 0, LV_ANIM_OFF);
	if (f)
		ui_list_show(m->list, f);
}

static void build_running(struct memcal *m, const struct gui_ctx *c)
{
	m->progress = note(m->dyn, "", lv_color_white());
	lv_obj_set_style_text_font(m->progress, UI_FONT_MID, 0);
	m->bar = lv_bar_create(m->dyn);
	lv_obj_set_size(m->bar, LV_PCT(100), ui_px(10));
	lv_obj_set_style_radius(m->bar, ui_px(5), 0);
	lv_obj_set_style_radius(m->bar, ui_px(5), LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(m->bar, UI_COLOR_LINE, 0);
	lv_obj_set_style_bg_opa(m->bar, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(m->bar, UI_COLOR_ACCENT, LV_PART_INDICATOR);
	lv_bar_set_range(m->bar, 0, 100);
	m->left = note(m->dyn, "", UI_COLOR_DIM);
	action(m, tr(S_MC_STOP), on_stop, S_MC_HINT_RUNNING);
	show_progress(m, c);
}

static void build_done(struct memcal *m, const struct gui_ctx *c)
{
	char text[256], bits[128] = "", lines[48];
	size_t n = 0;

	if (!c->memcal.n_lanes) {
		note(m->dyn, tr(S_MC_DONE_NONE), lv_color_white());
		if (c->memcal.kept > 0) {
			lines_text(lines, sizeof(lines), c->memcal.kept);
			snprintf(text, sizeof(text), tr(S_MC_DONE_CLEARS_FMT), lines);
			note(m->dyn, text, UI_COLOR_DIM);
			LOGD("memcal", "done: %s", text);
		}
	} else {
		for (int i = 0; i < c->memcal.n_lanes && n < sizeof(bits); i++)
			n += (size_t)snprintf(bits + n, sizeof(bits) - n, "%s%d", i ? ", " : "", c->memcal.lanes[i].bit);
		lines_text(lines, sizeof(lines), c->memcal.n_lanes);
		snprintf(text, sizeof(text), tr(c->memcal.n_lanes == 1 ? S_MC_DONE_ONE_FMT : S_MC_DONE_FMT), lines, bits);
		note(m->dyn, text, lv_color_white());
		LOGD("memcal", "done: %s", text);
	}
	action(m, tr(S_MC_SAVE_RESTART), on_save_restart, S_MC_HINT_SAVE_RESTART);
	action(m, tr(S_MC_SAVE), on_save, S_MC_HINT_SAVE);
	action(m, tr(S_MC_DISCARD), on_discard, S_MC_HINT_DISCARD);
}

static void build_rest(struct memcal *m, const struct gui_ctx *c)
{
	char text[256];

	switch (c->memcal.state) {
	case MEMCAL_SAVED:
		note(m->dyn, c->memcal.line[0] ? tr(S_MC_SAVED) : tr(S_MC_SAVED_NONE), lv_color_white());
		action(m, tr(S_UPD_RESTART), on_restart, S_MC_HINT_RESTART);
		break;
	case MEMCAL_FAILED:
		if (!strcmp(c->memcal.why, "killed") && c->memcal.unfinished_kind == MEMCAL_UNF_THIS)
			break;	/* the interrupted run below says it */
		if (!strcmp(c->memcal.why, "stopped")) {
			note(m->dyn, tr(S_MC_STOPPED), lv_color_white());
		} else {
			snprintf(text, sizeof(text), tr(S_MC_FAILED_FMT), why_text(c->memcal.why));
			note(m->dyn, text, UI_COLOR_WARN);
		}
		break;
	default:
		break;
	}
	switch (c->memcal.unfinished_kind) {
	case MEMCAL_UNF_RUNNING:
		/* nothing to start or remove until it has ended */
		note(m->dyn, tr(S_MC_RUNNING_ELSEWHERE), UI_COLOR_WARN);
		return;
	case MEMCAL_UNF_THIS:
	case MEMCAL_UNF_BEFORE:
		snprintf(text, sizeof(text),
			 tr(c->memcal.unfinished_kind == MEMCAL_UNF_BEFORE ? S_MC_INTERRUPTED_BEFORE_FMT :
									      S_MC_INTERRUPTED_THIS_FMT),
			 c->memcal.unfinished);
		note(m->dyn, text, UI_COLOR_WARN);
		if (c->memcal.unfinished > 0)
			action(m, tr(S_MC_RESUME), on_resume, S_MC_HINT_START);
		break;
	default:
		break;
	}
	action(m, tr(S_MC_START), on_start, S_MC_HINT_START);
	if (c->memcal.kept > 0)
		action(m, tr(S_MC_CLEAR), on_clear, S_MC_HINT_CLEAR);
}

/* The rows of the state: made again */
static void build(struct memcal *m, const struct gui_ctx *c)
{
	bool rest = c->memcal.state != MEMCAL_RUNNING && c->memcal.state != MEMCAL_DONE;

	lv_group_remove_all_objs(m->group);
	ui_hint_set(m->hint, "");	/* the rows' own come with their focus */
	lv_obj_clean(m->dyn);
	m->progress = m->bar = m->left = NULL;
	/* running or done, the screen is about that alone; what it is for only
	 * while there is nothing else to say (the rows stay on the screen) */
	lv_obj_set_hidden(m->info, !rest);
	if (c->memcal.state == MEMCAL_RUNNING)
		build_running(m, c);
	else if (c->memcal.state == MEMCAL_DONE)
		build_done(m, c);
	else
		build_rest(m, c);
	if (lv_group_get_obj_count(m->group))
		footer_set(m->footer, "B", tr(S_BACK), "A", tr(S_OK), NULL);
	else	/* nothing to choose (a calibration of an earlier bare_app runs) */
		footer_set(m->footer, "B", tr(S_BACK), NULL);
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
	m->unfinished_shown = m->kind_shown = -1;
	m->scr = console_screen(LV_SYMBOL_SETTINGS, tr(S_MEMCAL));
	m->footer = footer_create(m->scr);
	m->list = screen_body(m->scr);
	lv_obj_set_style_pad_row(m->list, 0, 0);
	m->hint = ui_hint_create(m->scr, m->list);
	ui_list(m->list);	/* the rows of info and dyn: whole, the focused one in view */
	*root = m->scr;
	m->info = lv_obj_create(m->list);
	lv_obj_remove_style_all(m->info);
	lv_obj_set_size(m->info, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(m->info, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scrollable(m->info, false);
	ui_list_section(m->info);
	m->kept = row(m, m->info, tr(S_MC_CORRECTIONS), NULL);
	m->not_used = note(m->info, tr(S_MC_NOT_USED), UI_COLOR_WARN);
	lv_obj_set_hidden(m->not_used, true);
	m->dyn = lv_obj_create(m->list);
	lv_obj_remove_style_all(m->dyn);
	lv_obj_set_size(m->dyn, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(m->dyn, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scrollable(m->dyn, false);
	ui_list_section(m->dyn);
	footer_set(m->footer, "B", tr(S_BACK), NULL);
	gui_action_post(ACT_MEMCAL_STATUS, 0);
	return m;
}

static void memcal_update(void *self, const struct gui_ctx *ctx, uint32_t changed)
{
	struct memcal *m = self;
	char text[64];

	(void)changed;
	if (ctx->memcal.kept < 0) {
		ui_set_text(m->kept, "...");
	} else if (!ctx->memcal.kept) {
		ui_set_text(m->kept, tr(S_MC_NONE));
	} else {
		/* "Memory lines corrected: 6" (round 2's R8): the number alone */
		snprintf(text, sizeof(text), "%d", ctx->memcal.kept);
		ui_set_text(m->kept, text);
	}
	/* SAVED says the same itself */
	lv_obj_set_hidden(m->not_used, ctx->memcal.kept < 0 || ctx->memcal.kept_used || ctx->memcal.state == MEMCAL_SAVED);
	if (ctx->memcal.seq != m->seq_shown || ctx->memcal.state != m->state_shown ||
	    ctx->memcal.unfinished != m->unfinished_shown || (int)ctx->memcal.unfinished_kind != m->kind_shown) {
		m->seq_shown = ctx->memcal.seq;
		m->state_shown = ctx->memcal.state;
		m->unfinished_shown = ctx->memcal.unfinished;
		m->kind_shown = (int)ctx->memcal.unfinished_kind;
		LOGD("memcal", "built: state %d, seq %u", ctx->memcal.state, ctx->memcal.seq);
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
