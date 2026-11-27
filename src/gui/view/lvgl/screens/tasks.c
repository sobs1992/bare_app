/*
 * Task manager (CTX_TASKS): what runs and how busy the device is, read by
 * ctl_tasks every second while this screen is open. At the top a row per
 * CPU cluster (its cores' loads as bars, its clock), the GPU's clock and
 * load, memory and swap, temperatures, how many processes and threads
 * there are; under it a table of the busiest threads (their share of a
 * CPU, the core they ran on last, their process) or, after X, of the
 * processes (CPU, GPU, memory, threads). It only shows: nothing is
 * stopped or changed from here. A game minimised (F5) stops in the
 * background, except while this screen is open: then it goes on (no
 * picture, no buttons) so that what it loads is seen.
 *
 * The screen takes the buttons itself: up and down scroll the table a
 * row, L1 and R1 a page, X switches threads and processes, B goes back.
 * The table is dense (the compact font), the same on every screen size.
 * With a game in the layer (minimised: a game in front has no way here) Y
 * asks whether to close it (invariant 13: a game that hangs is closed from
 * here too, view_game_close()); the question takes the keys while it is up.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "games/game.h"
#include "gui/action.h"

#define FONT ui_font(UI_TEXT_COMPACT)
#define COL_GAP 6
#define CLUSTER_W 120		/* "A73 2208 MHz" */
#define CORE_W 40		/* a core's bar, its percent in it */
#define HOT 90			/* percent: drawn in the warning colour */
#define HOT_MDEG 80000
#define MAX_COLS 6
#define MAX_ROWS (TASKS_MAX_THREADS > TASKS_MAX_PROCS ? TASKS_MAX_THREADS : TASKS_MAX_PROCS)

#ifdef CONFIG_UI_FONT_CYRILLIC
#define DEGREE "\xc2\xb0"
#else
#define DEGREE ""		/* Montserrat has none */
#endif

enum mode { MODE_THREADS, MODE_PROCS };

struct col {
	int32_t w;		/* 0: takes what is left (shared) */
	bool right;		/* numbers: aligned right */
};

static const struct col thread_cols[] = {
	{ 44, true }, { 40, true }, { 0, false }, { 0, false }, { 56, true },
};
static const struct col proc_cols[] = {
	{ 44, true }, { 44, true }, { 64, true }, { 40, true }, { 0, false }, { 56, true },
};

struct row {
	lv_obj_t *obj;
	lv_obj_t *cell[MAX_COLS];
	bool dim, hot;
};

struct tasks_view {
	enum mode mode;
	lv_obj_t *footer, *body;
	lv_obj_t *clusters[SYSMON_MAX_CLUSTERS], *cluster_title[SYSMON_MAX_CLUSTERS];
	lv_obj_t *core_bar[SYSMON_MAX_CPUS], *core_text[SYSMON_MAX_CPUS];
	int ncores_built;	/* the cluster rows are built for this many CPUs */
	lv_obj_t *info, *totals, *head, *list;
	struct row rows[MAX_ROWS];
	int nrows;		/* built */
	int32_t row_h;
	bool have;		/* a sample shown */
	lv_obj_t *scr;
	bool game;		/* a game in the layer: Y in the footer */
};

/* ---- small things ---------------------------------------------------------- */

static lv_obj_t *text_new(lv_obj_t *parent, int32_t w, bool right)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_label_set_text(l, "");
	lv_obj_set_style_text_font(l, FONT, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_height(l, lv_font_get_line_height(FONT));
	if (w)
		lv_obj_set_width(l, w);
	else
		lv_obj_set_flex_grow(l, 1);
	if (right)
		lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
	return l;
}

static lv_obj_t *line_new(lv_obj_t *parent)
{
	lv_obj_t *o = lv_obj_create(parent);

	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(o, COL_GAP, 0);
	lv_obj_set_scrollable(o, false);
	return o;
}

static void set_color(lv_obj_t *l, lv_color_t c)
{
	if (!lv_color_eq(lv_obj_get_style_text_color(l, LV_PART_MAIN), c))
		lv_obj_set_style_text_color(l, c, 0);
}

static void fmt_mb(char *buf, size_t size, uint32_t mb)
{
	if (mb >= 1024)
		snprintf(buf, size, "%u.%u GB", mb / 1024, (mb % 1024) * 10 / 1024);
	else
		snprintf(buf, size, "%u MB", mb);
}

static void fmt_pct(char *buf, size_t size, int p)
{
	if (p < 0)
		snprintf(buf, size, "\xe2\x80\x93");	/* – unknown */
	else
		snprintf(buf, size, "%d", p);
}

/* ---- the summary ------------------------------------------------------------ */

static void build_clusters(struct tasks_view *v, const struct sysmon_info *in)
{
	int32_t h = lv_font_get_line_height(FONT);
	int i, k;

	for (i = 0; i < SYSMON_MAX_CLUSTERS; i++)
		if (v->clusters[i]) {
			lv_obj_delete(v->clusters[i]);
			v->clusters[i] = NULL;
		}
	memset(v->core_bar, 0, sizeof(v->core_bar));
	memset(v->core_text, 0, sizeof(v->core_text));
	for (i = 0; i < in->nclusters; i++) {
		const struct sysmon_cluster *cl = &in->clusters[i];
		lv_obj_t *line = line_new(v->body);

		lv_obj_move_to_index(line, i);
		v->clusters[i] = line;
		/* many cores (a PC) go on under the first ones */
		lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW_WRAP);
		lv_obj_set_style_pad_row(line, 2, 0);
		v->cluster_title[i] = text_new(line, CLUSTER_W, false);
		set_color(v->cluster_title[i], UI_COLOR_DIM);
		for (k = cl->first; k < cl->first + cl->count && k < SYSMON_MAX_CPUS; k++) {
			lv_obj_t *b = lv_bar_create(line);
			lv_obj_t *t;

			lv_obj_set_size(b, CORE_W, h);
			lv_obj_set_style_radius(b, 2, 0);
			lv_obj_set_style_radius(b, 2, LV_PART_INDICATOR);
			lv_obj_set_style_bg_color(b, lv_color_hex(0x3a3f48), 0);
			lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
			lv_obj_set_style_bg_color(b, UI_COLOR_ON, LV_PART_INDICATOR);
			lv_bar_set_range(b, 0, 100);
			t = lv_label_create(b);
			lv_obj_set_style_text_font(t, FONT, 0);
			lv_obj_set_style_text_color(t, lv_color_white(), 0);
			lv_label_set_text(t, "");
			lv_obj_center(t);
			v->core_bar[k] = b;
			v->core_text[k] = t;
		}
	}
	v->ncores_built = in->ncpus;
}

static void show_clusters(struct tasks_view *v, const struct sysmon_info *in)
{
	char buf[48];
	int i, k;

	for (i = 0; i < in->nclusters && i < SYSMON_MAX_CLUSTERS; i++) {
		const struct sysmon_cluster *cl = &in->clusters[i];

		if (!v->clusters[i])
			continue;
		if (cl->mhz)
			snprintf(buf, sizeof(buf), "%s %d MHz", cl->core[0] ? cl->core : "CPU", cl->mhz);
		else
			snprintf(buf, sizeof(buf), "%s", cl->core[0] ? cl->core : "CPU");
		ui_set_text(v->cluster_title[i], buf);
		for (k = cl->first; k < cl->first + cl->count && k < SYSMON_MAX_CPUS; k++) {
			int p = in->cpu[k];

			if (!v->core_bar[k])
				continue;
			lv_bar_set_value(v->core_bar[k], p < 0 ? 0 : p > 100 ? 100 : p, LV_ANIM_OFF);
			lv_obj_set_style_bg_color(v->core_bar[k], p >= HOT ? UI_COLOR_WARN : UI_COLOR_ON,
						  LV_PART_INDICATOR);
			fmt_pct(buf, sizeof(buf), p);
			ui_set_text(v->core_text[k], buf);
		}
	}
}

static void show_info(struct tasks_view *v, const struct sysmon_info *in, const struct tasks_info *tk)
{
	char buf[256], a[24], b[24];
	size_t n = 0;
	int i;

	buf[0] = '\0';
	if (in->gpu_mhz) {
		n += snprintf(buf + n, sizeof(buf) - n, "GPU %d MHz", in->gpu_mhz);
		if (tk->gpu >= 0)
			n += snprintf(buf + n, sizeof(buf) - n, " %d%%", tk->gpu);
		n += snprintf(buf + n, sizeof(buf) - n, "   ");
	} else if (tk->gpu >= 0) {
		n += snprintf(buf + n, sizeof(buf) - n, "GPU %d%%   ", tk->gpu);
	}
	fmt_mb(a, sizeof(a), in->mem_used_mb);
	fmt_mb(b, sizeof(b), in->mem_total_mb);
	n += snprintf(buf + n, sizeof(buf) - n, "%s %s / %s", tr(S_TASKS_MEM), a, b);
	if (in->swap_total_mb && n < sizeof(buf)) {
		fmt_mb(a, sizeof(a), in->swap_used_mb);
		fmt_mb(b, sizeof(b), in->swap_total_mb);
		n += snprintf(buf + n, sizeof(buf) - n, "   %s %s / %s", tr(S_TASKS_SWAP), a, b);
	}
	for (i = 0; i < in->ntemps && i < 3 && n < sizeof(buf); i++)
		n += snprintf(buf + n, sizeof(buf) - n, "%s%s %d%s", i ? " " : "   ", in->temps[i].name,
			      (in->temps[i].mdeg + 500) / 1000, DEGREE);
	ui_set_text(v->info, buf);
	snprintf(buf, sizeof(buf), tr(S_TASKS_TOTALS_FMT), tk->nprocs_total, tk->nthreads_total,
		 tk->running);
	ui_set_text(v->totals, buf);
}

/* ---- the table -------------------------------------------------------------- */

static const struct col *cols_of(enum mode m, int *n)
{
	if (m == MODE_THREADS) {
		*n = (int)(sizeof(thread_cols) / sizeof(thread_cols[0]));
		return thread_cols;
	}
	*n = (int)(sizeof(proc_cols) / sizeof(proc_cols[0]));
	return proc_cols;
}

static void build_table(struct tasks_view *v)
{
	static const enum str_id thread_head[] = { 0, S_TASKS_COL_CORE, S_TASKS_COL_THREAD,
						   S_TASKS_COL_PROC, 0 };
	static const enum str_id proc_head[] = { 0, 0, S_TASKS_COL_MEM, S_TASKS_COL_NTHREADS,
						 S_TASKS_COL_PROC, 0 };
	const enum str_id *head = v->mode == MODE_THREADS ? thread_head : proc_head;
	const char *fixed[MAX_COLS] = { "CPU%", NULL, NULL, NULL, NULL, NULL };
	int ncols, i, r;
	const struct col *cols = cols_of(v->mode, &ncols);

	if (v->mode == MODE_THREADS) {
		fixed[4] = "TID";
	} else {
		fixed[1] = "GPU%";
		fixed[5] = "PID";
	}
	lv_obj_clean(v->head);
	for (i = 0; i < ncols; i++) {
		lv_obj_t *l = text_new(v->head, cols[i].w, cols[i].right);

		lv_label_set_text(l, fixed[i] ? fixed[i] : tr(head[i]));
		set_color(l, UI_COLOR_DIM);
	}
	lv_obj_clean(v->list);
	v->nrows = v->mode == MODE_THREADS ? TASKS_MAX_THREADS : TASKS_MAX_PROCS;
	for (r = 0; r < v->nrows; r++) {
		struct row *row = &v->rows[r];

		memset(row, 0, sizeof(*row));
		row->obj = line_new(v->list);
		lv_obj_set_height(row->obj, v->row_h);
		for (i = 0; i < ncols; i++)
			row->cell[i] = text_new(row->obj, cols[i].w, cols[i].right);
		lv_obj_set_hidden(row->obj, true);
	}
	lv_obj_scroll_to_y(v->list, 0, LV_ANIM_OFF);
}

static void row_look(struct row *row, int ncols, bool dim, bool hot)
{
	int i;

	if (row->dim == dim && row->hot == hot)
		return;
	row->dim = dim;
	row->hot = hot;
	for (i = 0; i < ncols; i++)
		set_color(row->cell[i], hot ? UI_COLOR_WARN : dim ? UI_COLOR_DIM : lv_color_white());
}

static void row_shown(struct row *row, bool shown)
{
	if (lv_obj_is_hidden(row->obj) == shown)
		lv_obj_set_hidden(row->obj, !shown);
}

static void show_threads(struct tasks_view *v, const struct tasks_info *tk)
{
	char buf[16];
	int r, ncols;

	cols_of(MODE_THREADS, &ncols);
	for (r = 0; r < v->nrows; r++) {
		struct row *row = &v->rows[r];
		const struct task_thread *th = &tk->threads[r];

		row_shown(row, r < tk->nthreads);
		if (r >= tk->nthreads)
			continue;
		fmt_pct(buf, sizeof(buf), th->cpu);
		ui_set_text(row->cell[0], buf);
		snprintf(buf, sizeof(buf), "%d", th->core);
		ui_set_text(row->cell[1], th->core >= 0 ? buf : "");
		ui_set_text(row->cell[2], th->name);
		ui_set_text(row->cell[3], th->proc);
		snprintf(buf, sizeof(buf), "%d", th->tid);
		ui_set_text(row->cell[4], buf);
		row_look(row, ncols, th->cpu <= 0 && th->state != 'R', th->cpu >= HOT);
	}
}

static void show_procs(struct tasks_view *v, const struct tasks_info *tk)
{
	char buf[24];
	int r, ncols;

	cols_of(MODE_PROCS, &ncols);
	for (r = 0; r < v->nrows; r++) {
		struct row *row = &v->rows[r];
		const struct task_proc *p = &tk->procs[r];

		row_shown(row, r < tk->nprocs);
		if (r >= tk->nprocs)
			continue;
		fmt_pct(buf, sizeof(buf), p->cpu);
		ui_set_text(row->cell[0], buf);
		if (p->gpu >= 0)
			snprintf(buf, sizeof(buf), "%d", p->gpu);
		else
			buf[0] = '\0';
		ui_set_text(row->cell[1], buf);
		if (p->kernel)
			buf[0] = '\0';
		else
			fmt_mb(buf, sizeof(buf), p->rss_mb);
		ui_set_text(row->cell[2], buf);
		snprintf(buf, sizeof(buf), "%d", p->threads);
		ui_set_text(row->cell[3], buf);
		ui_set_text(row->cell[4], p->name);
		snprintf(buf, sizeof(buf), "%d", p->pid);
		ui_set_text(row->cell[5], buf);
		row_look(row, ncols, p->kernel || (p->cpu <= 0 && p->gpu <= 0), p->cpu >= HOT || p->gpu >= HOT);
	}
}

static void set_footer(struct tasks_view *v)
{
	v->game = view_game_running();
	if (v->game)
		footer_set(v->footer, LV_SYMBOL_UP LV_SYMBOL_DOWN, tr(S_TASKS_SCROLL), "X",
			   tr(v->mode == MODE_THREADS ? S_TASKS_PROCS : S_TASKS_THREADS), "Y", tr(S_CLOSE_GAME),
			   "B", tr(S_BACK), NULL);
	else
		footer_set(v->footer, LV_SYMBOL_UP LV_SYMBOL_DOWN, tr(S_TASKS_SCROLL), "X",
			   tr(v->mode == MODE_THREADS ? S_TASKS_PROCS : S_TASKS_THREADS), "B", tr(S_BACK), NULL);
}

static void on_input(const struct gp_event *ev, void *ud);

/* The question answered: the keys back to the screen */
static void close_yes(void *ud)
{
	view_game_close();
	view_input_grab(on_input, ud);
	set_footer(ud);
}

static void close_no(void *ud)
{
	view_input_grab(on_input, ud);
}

static void ask_close(struct tasks_view *v)
{
	char text[256];
	struct game_ref g = view_game();

	if (!g.def)
		return;
	snprintf(text, sizeof(text), tr(S_GAME_CLOSE_ASK_FMT), game_title(g));
	view_input_release(v);	/* the question's keys */
	ui_confirm_ex(v->scr, text, tr(S_CLOSE), close_yes, close_no, v);
}

static void show(struct tasks_view *v, const struct gui_ctx *c)
{
	if (!c->tasks.seq) {
		ui_set_text(v->totals, tr(S_TASKS_READING));
		return;
	}
	if (v->ncores_built != c->tasks.sys.ncpus)
		build_clusters(v, &c->tasks.sys);
	show_clusters(v, &c->tasks.sys);
	show_info(v, &c->tasks.sys, &c->tasks.tasks);
	if (v->mode == MODE_THREADS)
		show_threads(v, &c->tasks.tasks);
	else
		show_procs(v, &c->tasks.tasks);
	v->have = true;
}

/* ---- buttons ---------------------------------------------------------------- */

/* rows: up (-), down (+); whole rows (a list) */
static void scroll(struct tasks_view *v, int rows)
{
	for (int i = 0; i < (rows < 0 ? -rows : rows); i++)
		if (!ui_list_step(v->list, rows < 0 ? -1 : 1))
			break;
}

static void on_input(const struct gp_event *ev, void *ud)
{
	struct tasks_view *v = ud;
	int page;

	if (ev->type != GP_EV_BUTTON || !ev->pressed)
		return;
	page = (int)LV_MAX(lv_obj_get_height(v->list) / v->row_h - 1, 1);
	switch (ev->code) {
	case GP_UP:
		scroll(v, -1);
		break;
	case GP_DOWN:
		scroll(v, 1);
		break;
	case GP_L1:
		scroll(v, -page);
		break;
	case GP_R1:
		scroll(v, page);
		break;
	case GP_X:
		if (ev->repeat)
			break;
		v->mode = v->mode == MODE_THREADS ? MODE_PROCS : MODE_THREADS;
		build_table(v);
		set_footer(v);
		/* the rows fill at the next sample; the last one is the view's */
		{
			const struct gui_ctx *c = view_ctx();

			if (c)
				show(v, c);
		}
		break;
	case GP_Y:
		if (!ev->repeat && view_game_running())
			ask_close(v);
		break;
	case GP_B:
		if (!ev->repeat)
			gui_action_post(ACT_BACK, 0);
		break;
	default:
		break;
	}
}

/* ---- the widget --------------------------------------------------------------- */

static void *tasks_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct tasks_view *v = calloc(1, sizeof(*v));
	lv_obj_t *scr;

	(void)parent;
	if (!v)
		return NULL;
	v->ncores_built = -1;
	v->row_h = lv_font_get_line_height(FONT) + 2;
	scr = v->scr = console_screen(LV_SYMBOL_BARS, tr(S_TASKS));
	v->body = screen_body(scr);
	lv_obj_set_style_pad_row(v->body, 3, 0);
	/* in the body's column: as wide as it, one line high */
	v->info = text_new(v->body, 0, false);
	lv_obj_set_flex_grow(v->info, 0);
	lv_obj_set_width(v->info, LV_PCT(100));
	v->totals = text_new(v->body, 0, false);
	lv_obj_set_flex_grow(v->totals, 0);
	lv_obj_set_width(v->totals, LV_PCT(100));
	set_color(v->totals, UI_COLOR_DIM);
	v->head = line_new(v->body);
	lv_obj_set_style_pad_top(v->head, 4, 0);
	lv_obj_set_style_border_side(v->head, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_set_style_border_width(v->head, 1, 0);
	lv_obj_set_style_border_color(v->head, UI_COLOR_LINE, 0);
	v->list = lv_obj_create(v->body);
	lv_obj_remove_style_all(v->list);
	lv_obj_set_width(v->list, LV_PCT(100));
	lv_obj_set_flex_grow(v->list, 1);
	lv_obj_set_flex_flow(v->list, LV_FLEX_FLOW_COLUMN);
	/* whole rows, the bar in its right padding */
	lv_obj_set_style_pad_right(v->list, ui_px(8), 0);
	ui_list(v->list);
	v->footer = footer_create(scr);
	build_table(v);
	set_footer(v);
	view_input_grab(on_input, v);
	view_video_minimized_run(true);
	*root = scr;
	return v;
}

static void tasks_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct tasks_view *v = self;

	(void)changed;
	show(v, c);
	if (v->game != view_game_running())
		set_footer(v);	/* the game has ended (or a minimised one is there) */
}

static void tasks_deinit(void *self)
{
	view_video_minimized_run(false);
	view_input_release(self);
	free(self);
}

const struct widget_ops tasks_screen = {
	.name = "tasks",
	.deps = CTX_TASKS,
	.init = tasks_init,
	.update = tasks_update,
	.deinit = tasks_deinit,
};
