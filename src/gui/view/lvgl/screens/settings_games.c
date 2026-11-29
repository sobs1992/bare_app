/*
 * Settings > Games (round 2's run 2, the user: "the whole list of the
 * games installed, each one's size and Delete, as the Nintendo Switch"):
 * the space first, then every game of the menu with what it takes on the
 * games card; A on one opens its data (the options screen in its data
 * mode: screens/options.c, the one place a game or its saves are deleted).
 *
 *   Games card       12.3 GB free of 58.3 GB    and a bar of what is used
 *   Device's memory   5.6 GB free of 10.2 GB    (the games' saves are there)
 *   ---- the list: the games only, all of one height (round 3) ----
 *   [cover] Need for Speed: Most Wanted   6.1 GB  ›
 *   [cover] Doom                              —   ›   (built in: no files on the card)
 *
 * A row is a game (its key, game_key()): the list is built again when the
 * games change (game_list_stamp(), every WATCH_MS: deleted on the site, a
 * card taken out), the focus stays on the game it was on, or on the one in
 * its place if it went (deleted: the next one). The sizes are counted in
 * the background one game at a time (the file manager's FILES_SIZE, its
 * thread: the interface never waits), "…" until then; kept (size_cache:
 * the folder's path, its time and the card's writers' stamp, card_stamp())
 * so the list opened again shows them at once and counts only what is new
 * or changed; leaving the list (another category, another screen) cancels
 * the game being counted, the next time goes on from there. The order is
 * the games' names until every size is known, then the largest first (the
 * games without files last): one reordering, the focus follows its game.
 * While the games card is with the computer (the USB disk) no games: a
 * line says so. What the space and the sizes say: space as statvfs() says
 * it (the card: BARE_APP_CARD_DIR or the platform's card_dir; the memory:
 * BARE_APP_DATA_DIR or data_dir), a game's size what its files take on
 * the card (blocks: what deleting it frees).
 *
 * The hint line under the list (invariant 11): "A: the game's data, deleting it".
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include "../widget.h"
#include "core/log.h"
#include "games/game.h"
#include "gui/action.h"
#include "hal/platform.h"
#include "services/files.h"
#include "settings_games.h"

#define TAG "settings-games"
#define GAMES_MAX 64
#define WATCH_MS 2000		/* the games looked at again */
#define TICK_MS 100		/* a cover made a tick */
#define CACHE_MAX 128
#define QUIET_MS 700		/* after a game deleted: the list takes no button yet */

enum size_state { SZ_NONE, SZ_WAIT, SZ_KNOWN, SZ_FAILED };

struct entry {
	struct game_ref ref;
	char key[GAME_KEY_SIZE];
	char title[128];
	char files[PATH_MAX];	/* its folder on the card, "" none (built in) */
	char cover[PATH_MAX];	/* "" none */
	enum size_state st;
	uint64_t size;
	lv_obj_t *row, *pic, *value;
	bool pic_set;
};

struct sgames {
	lv_obj_t *panel, *scr, *hint;
	lv_obj_t *head;		/* the space, over the list (not rows of it: round 3) */
	lv_group_t *group;
	void (*back)(void *ud);
	void *ud;
	int32_t panel_h;	/* the panel's height before the hint line */
	int32_t panel_y;	/* its top before the space over it */
	int32_t room;		/* for the space and the list: the panel's height less the hint line */
	struct entry e[GAMES_MAX];
	int n;
	bool more;		/* more games than GAMES_MAX: the first shown, a line says so */
	int first;		/* the panel's index of the first game's row */
	int job;		/* the entry counted, -1 none */
	unsigned job_no;	/* its files.job */
	bool by_size;		/* the order: every size known */
	uint32_t stamp;		/* game_list_stamp() of the list */
	int away;		/* the card with the computer: 1, coming back 2 */
	int32_t thumb;
	lv_timer_t *timer;
	unsigned ticks;
	struct ui_press press;
	uint64_t ended;		/* when the last count ended, ms */
	uint32_t gap;		/* between two counts, ms (BARE_APP_GAMES_COUNT_GAP_MS: the
				 * tests see the sizes come one by one) */
};

/* The game whose data was opened: focused again when the list comes back */
static char kept_key[GAME_KEY_SIZE];
static int kept_index = -1;

/* ---- the sizes kept ----------------------------------------------------------- */

struct size_cache {
	char path[PATH_MAX];
	struct timespec mtime;	/* the folder's when counted */
	uint64_t card;		/* card_stamp() then */
	uint64_t bytes;
};

static struct size_cache cache[CACHE_MAX];
static int n_cache;

/* Anything written onto the card since (card-rw's writers come and go:
 * its state directory; the card mounted again: games-mount's state); a
 * change deep in a folder leaves the folder's own time as it was. The
 * paths: BARE_APP_CARD_STAMPS (spaces between), else the SDK's */
static uint64_t card_stamp(void)
{
	const char *env = getenv("BARE_APP_CARD_STAMPS");
	char list[512], *save = NULL;
	uint64_t h = 1469598103934665603ull;
	struct stat st;

	snprintf(list, sizeof(list), "%s", env ? env : "/run/card-rw " FILES_CARD_STATE);
	for (char *p = strtok_r(list, " ", &save); p; p = strtok_r(NULL, " ", &save))
		if (stat(p, &st) == 0)
			h = (h ^ ((uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec)) *
			    1099511628211ull;
	return h;
}

static struct size_cache *cache_find(const char *path)
{
	for (int i = 0; i < n_cache; i++)
		if (!strcmp(cache[i].path, path))
			return &cache[i];
	return NULL;
}

/* The size kept for path if it is as it was then */
static bool cache_get(const char *path, uint64_t *bytes)
{
	struct size_cache *c = cache_find(path);
	struct stat st;

	if (!c || stat(path, &st) < 0 || st.st_mtim.tv_sec != c->mtime.tv_sec ||
	    st.st_mtim.tv_nsec != c->mtime.tv_nsec || c->card != card_stamp())
		return false;
	*bytes = c->bytes;
	return true;
}

static void cache_put(const char *path, uint64_t bytes)
{
	struct size_cache *c = cache_find(path);
	struct stat st;

	if (stat(path, &st) < 0)
		return;
	if (!c) {
		if (n_cache == CACHE_MAX)
			n_cache = 0;	/* more folders than ever: start over */
		c = &cache[n_cache++];
		snprintf(c->path, sizeof(c->path), "%s", path);
	}
	c->mtime = st.st_mtim;
	c->card = card_stamp();
	c->bytes = bytes;
}

uint64_t sgames_card_stamp(void)
{
	return card_stamp();
}

/* A game deleted by bare_app itself (its options): its size forgotten, the
 * others' kept as they are if they were current before it (before: the
 * card's stamp then; the stamp moved for that deletion only: the list after
 * it shows them at once). One counted before another writer's change (its
 * stamp older than before) stays old: counted again (round 2's review of
 * run 2, "Первая = 112 КБ" of 3.1 MB) */
void sgames_deleted(const char *path, uint64_t before)
{
	uint64_t now = card_stamp();

	for (int i = 0; i < n_cache; i++)
		if (!strcmp(cache[i].path, path))
			cache[i] = cache[--n_cache];
	for (int i = 0; i < n_cache; i++)
		if (cache[i].card == before)
			cache[i].card = now;
}

/* ---- the space ------------------------------------------------------------------- */

static const char *place(const char *env, const char *(*of)(const struct platform *))
{
	const char *v = getenv(env);
	const struct platform *pf = view_platform();

	if (v)
		return *v ? v : NULL;	/* set empty: none (never the platform's: a test) */
	return pf ? of(pf) : NULL;
}

static const char *card_of(const struct platform *pf)
{
	return pf->card_dir;
}

static const char *data_of(const struct platform *pf)
{
	return pf->data_dir;
}

/* "12.3 GB free of 58.3 GB" and the part used (0..100), false if not known */
static bool space(const char *dir, char *text, size_t size, int *used)
{
	struct statvfs v;
	uint64_t total, avail;
	char a[32], b[32];

	if (!dir || statvfs(dir, &v) < 0 || !v.f_blocks)
		return false;
	total = (uint64_t)v.f_blocks * v.f_frsize;
	avail = (uint64_t)v.f_bavail * v.f_frsize;
	ui_size_text(a, sizeof(a), avail);
	ui_size_text(b, sizeof(b), total);
	snprintf(text, size, tr(S_GAMES_SPACE_FMT), a, b);
	*used = (int)((total - LV_MIN(avail, total)) * 100 / total);
	return true;
}

/* A line of the space over the list: its name, the words, a bar under
 * them (information, invariant 7; not a row of the list: round 3) */
static void space_row(struct sgames *g, enum str_id name, const char *dir)
{
	char text[96];
	int used;
	lv_obj_t *r, *l, *bar;

	if (!space(dir, text, sizeof(text), &used))
		return;
	if (!ui_big()) {
		/* the small screen: one compact line a place, no bar (round 2's
		 * review of run 2: two places took two thirds of the panel) */
		char line[160];

		r = lv_obj_create(g->head);
		lv_obj_remove_style_all(r);
		lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
		lv_obj_set_style_pad_hor(r, ui_cell() / 2, 0);
		lv_obj_set_style_pad_ver(r, ui_px(2), 0);
		lv_obj_set_scrollable(r, false);
		l = lv_label_create(r);
		lv_obj_set_size(l, LV_PCT(100), lv_font_get_line_height(ui_font(UI_TEXT_COMPACT)));	/* one line */
		lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
		lv_obj_set_style_text_font(l, ui_font(UI_TEXT_COMPACT), 0);
		lv_obj_set_style_text_color(l, used >= 90 ? UI_COLOR_WARN : UI_COLOR_DIM, 0);
		/* the short name: the line whole on 480 px (round 3) */
		snprintf(line, sizeof(line), "%s: %s", tr(name == S_GAMES_CARD ? S_GAMES_CARD_SHORT : S_GAMES_MEMORY_SHORT),
			 text);
		lv_label_set_text(l, line);
		LOGD(TAG, "%s: %s, %d%% used", tr(name), text, used);
		return;
	}
	r = lv_obj_create(g->head);
	lv_obj_remove_style_all(r);
	lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_style_pad_hor(r, ui_cell() / 2, 0);
	lv_obj_set_style_pad_row(r, ui_px(2), 0);	/* tight: three games under the two (round 3) */
	lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scrollable(r, false);
	l = lv_label_create(r);
	lv_obj_set_style_text_font(l, UI_FONT_SMALL, 0);
	lv_obj_set_style_text_color(l, lv_color_white(), 0);
	lv_label_set_text(l, tr(name));
	l = lv_label_create(r);
	lv_obj_set_style_text_font(l, UI_FONT_SMALL, 0);
	lv_obj_set_style_text_color(l, UI_COLOR_DIM, 0);
	lv_label_set_text(l, text);
	bar = lv_bar_create(r);
	lv_obj_set_size(bar, LV_PCT(100), ui_px(3));
	lv_obj_set_style_bg_color(bar, lv_color_lighten(UI_COLOR_LINE, LV_OPA_20), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_bg_color(bar, used >= 90 ? UI_COLOR_WARN : UI_COLOR_ACCENT, LV_PART_INDICATOR);
	lv_obj_set_style_radius(bar, ui_px(2), LV_PART_MAIN);
	lv_obj_set_style_radius(bar, ui_px(2), LV_PART_INDICATOR);
	lv_bar_set_range(bar, 0, 100);
	lv_bar_set_value(bar, used, LV_ANIM_OFF);
	/* no line, no frame: information (not console_row_info(): it would grey the bar) */
	LOGD(TAG, "%s: %s, %d%% used", tr(name), text, used);
}

/* ---- the rows ---------------------------------------------------------------------- */

static void show_size(struct entry *en)
{
	char text[32];

	switch (en->st) {
	case SZ_NONE:
		ui_set_text(en->value, "\xe2\x80\x94");	/* — */
		break;
	case SZ_WAIT:
		ui_set_text(en->value, "\xe2\x80\xa6");	/* … */
		break;
	case SZ_KNOWN:
		ui_size_text(text, sizeof(text), en->size);
		ui_set_text(en->value, text);
		break;
	case SZ_FAILED:
		ui_set_text(en->value, "?");
		break;
	}
}

static struct entry *entry_of(struct sgames *g, lv_obj_t *row)
{
	for (int i = 0; i < g->n; i++)
		if (g->e[i].row == row)
			return &g->e[i];
	return NULL;
}

static void hint_for(struct sgames *g, const struct entry *en)
{
	ui_hint_set(g->hint, en && en->st == SZ_NONE ? tr(S_GAMES_NO_FILES_HINT) : tr(S_GAMES_HINT));
}

static void on_focused(lv_event_t *e)
{
	struct sgames *g = lv_event_get_user_data(e);

	hint_for(g, entry_of(g, lv_event_get_target_obj(e)));
}

static void on_defocused(lv_event_t *e)
{
	struct sgames *g = lv_event_get_user_data(e);

	ui_hint_set(g->hint, "");
}

/* Back from a game deleted just now: a press now belongs to the burst that
 * said Delete (A twice), not to the game in its place: dropped */
static bool quiet(const char *what)
{
	if (options_since_delete() >= QUIET_MS)
		return false;
	LOGD(TAG, "%s dropped: a game deleted just now", what);
	return true;
}

/* The next row to focus from obj in dir */
static lv_obj_t *next_row(struct sgames *g, lv_obj_t *obj, int dir)
{
	int32_t n = (int32_t)lv_obj_get_child_count(g->panel);

	for (int32_t i = lv_obj_get_index(obj) + dir; i >= 0 && i < n; i += dir) {
		lv_obj_t *o = lv_obj_get_child(g->panel, i);

		if (lv_obj_get_group(o) && !lv_obj_is_hidden(o))
			return o;
	}
	return NULL;
}

static void on_key(lv_event_t *e)
{
	struct sgames *g = lv_event_get_user_data(e);
	lv_obj_t *to;

	if (quiet("a key"))
		return;
	switch (lv_event_get_key(e)) {
	case LV_KEY_UP:
	case LV_KEY_DOWN:
		to = next_row(g, lv_event_get_target_obj(e), lv_event_get_key(e) == LV_KEY_UP ? -1 : 1);
		if (to)
			lv_group_focus_obj(to);
		break;
	case LV_KEY_LEFT:
		g->back(g->ud);
		break;
	default:
		break;
	}
}

static void on_cancel(lv_event_t *e)
{
	struct sgames *g = lv_event_get_user_data(e);

	port_input_take_back();	/* B: back to the categories, not out of the settings */
	if (!quiet("B"))
		g->back(g->ud);
}

static const char *press_key(const struct entry *en, char *buf, size_t size)
{
	if (!en)
		return NULL;
	snprintf(buf, size, "game %s", en->key);
	return buf;
}

static void on_press(lv_event_t *e)
{
	struct sgames *g = lv_event_get_user_data(e);
	lv_obj_t *r = lv_event_get_current_target(e);
	char key[UI_PRESS_KEY_MAX];

	ui_press_down(&g->press, r, press_key(entry_of(g, r), key, sizeof(key)));
}

/* A let go on a game: its data (the options' data mode), for the game A
 * went down on (the list may be reordered under a held A: the focus
 * follows the game) */
static void on_click(lv_event_t *e)
{
	struct sgames *g = lv_event_get_user_data(e);
	lv_obj_t *r = lv_event_get_target_obj(e);
	struct entry *en = entry_of(g, r);
	char key[UI_PRESS_KEY_MAX];

	if (!ui_press_up(&g->press, r, press_key(en, key, sizeof(key)), TAG) || !en || quiet("A"))
		return;
	snprintf(kept_key, sizeof(kept_key), "%s", en->key);
	kept_index = (int)lv_obj_get_index(r) - g->first;
	LOGI(TAG, "the data of %s", en->title);
	view_game_select(en->ref);
	options_open_data();
	gui_action_post(ACT_OPEN_SCREEN, SCREEN_OPTIONS);
}

static void row_add(struct sgames *g, struct entry *en)
{
	lv_obj_t *r = console_row(g->panel), *l;

	en->row = r;
	lv_obj_set_style_pad_column(r, ui_px(8), 0);
	en->pic = lv_image_create(r);
	lv_obj_set_size(en->pic, g->thumb, g->thumb);
	lv_obj_set_style_radius(en->pic, ui_px(4), 0);
	lv_obj_set_style_bg_color(en->pic, UI_COLOR_LINE, 0);
	lv_obj_set_style_bg_opa(en->pic, LV_OPA_COVER, 0);
	if (!ui_big()) {
		/* the small screen: the size under the name in the small font, the
		 * name the row's whole width (round 2's review of run 2) */
		lv_obj_t *col = lv_obj_create(r);

		lv_obj_remove_style_all(col);
		lv_obj_set_flex_grow(col, 1);
		lv_obj_set_height(col, LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
		lv_obj_set_scrollable(col, false);
		lv_obj_set_clickable(col, false);
		l = lv_label_create(col);
		lv_obj_set_width(l, LV_PCT(100));
		lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
		lv_obj_set_height(l, lv_font_get_line_height(UI_FONT_MID));
		lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
		lv_label_set_text(l, en->title);
		en->value = lv_label_create(col);
		lv_obj_set_style_text_font(en->value, ui_font(UI_TEXT_COMPACT), 0);
		lv_obj_set_style_text_color(en->value, ui_value_color(UI_ROW_INFO), 0);
	} else {
		l = lv_label_create(r);
		lv_obj_set_flex_grow(l, 1);
		lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
		lv_obj_set_height(l, lv_font_get_line_height(UI_FONT_MID));
		lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
		lv_label_set_text(l, en->title);
		en->value = lv_label_create(r);
		lv_obj_set_style_text_font(en->value, UI_FONT_MID, 0);
		lv_obj_set_style_text_color(en->value, ui_value_color(UI_ROW_INFO), 0);
	}
	l = lv_label_create(r);
	lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(l, ui_value_color(UI_ROW_LINK), 0);
	lv_label_set_text(l, LV_SYMBOL_RIGHT);
	show_size(en);
	lv_group_add_obj(g->group, r);
	lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, g);
	lv_obj_add_event_cb(r, on_defocused, LV_EVENT_DEFOCUSED, g);
	lv_obj_add_event_cb(r, on_key, LV_EVENT_KEY, g);
	lv_obj_add_event_cb(r, on_cancel, LV_EVENT_CANCEL, g);
	lv_obj_add_event_cb(r, on_press, LV_EVENT_PRESSED, g);
	lv_obj_add_event_cb(r, on_click, LV_EVENT_CLICKED, g);
}

/* ---- the order --------------------------------------------------------------------- */

/* Names without case for the letters of both alphabets the games have */
static int name_cmp(const char *a, const char *b)
{
	return strcasecmp(a, b);
}

static int by_name(const void *x, const void *y)
{
	const struct entry *a = *(const struct entry *const *)x, *b = *(const struct entry *const *)y;

	return name_cmp(a->title, b->title);
}

static uint64_t weight(const struct entry *en)
{
	return en->st == SZ_KNOWN ? en->size + 1 : 0;	/* none and failed last */
}

static int by_size(const void *x, const void *y)
{
	const struct entry *a = *(const struct entry *const *)x, *b = *(const struct entry *const *)y;

	if (weight(a) != weight(b))
		return weight(a) > weight(b) ? -1 : 1;
	return by_name(x, y);
}

static void log_order(struct sgames *g)
{
	char line[2048];
	size_t n = 0;

	line[0] = '\0';
	for (int i = 0; i < g->n && n < sizeof(line) - 1; i++) {
		lv_obj_t *r = lv_obj_get_child(g->panel, g->first + i);
		const struct entry *en = entry_of(g, r);

		if (en)
			n += (size_t)snprintf(line + n, sizeof(line) - n, "%s%s=%s", n ? " | " : "", en->title,
					      lv_label_get_text(en->value));
	}
	LOGD(TAG, "%s: %s", g->by_size ? "by size" : "by name", line);
}

/* The rows in the order the sizes known now give (see the top) */
static void order(struct sgames *g)
{
	struct entry *list[GAMES_MAX];
	bool all = true;
	lv_obj_t *f = lv_group_get_focused(g->group);

	for (int i = 0; i < g->n; i++) {
		list[i] = &g->e[i];
		all &= g->e[i].st != SZ_WAIT;
	}
	if (all && !g->by_size)
		LOGI(TAG, "every size known (%d games): the largest first", g->n);
	g->by_size = all;
	qsort(list, (size_t)g->n, sizeof(list[0]), all ? by_size : by_name);
	for (int i = 0; i < g->n; i++)
		lv_obj_move_to_index(list[i]->row, g->first + i);
	if (f && lv_obj_get_parent(f) == g->panel)
		ui_list_show(g->panel, f);	/* the focus followed its game: in view */
	log_order(g);
}

/* ---- counting ---------------------------------------------------------------------- */

static void count_next(struct sgames *g, const struct gui_ctx *c)
{
	const char *src[1];
	struct files_job *j;

	if (g->job >= 0 || !c || !c->files.available || c->files.progress.state == FILES_RUNNING || g->away)
		return;
	if (g->gap && lv_tick_elaps((uint32_t)g->ended) < g->gap)
		return;	/* on_tick asks again */
	/* in the order shown: what the player sees first */
	for (int k = 0; k < g->n; k++) {
		struct entry *en = entry_of(g, lv_obj_get_child(g->panel, g->first + k));

		if (!en || en->st != SZ_WAIT)
			continue;
		src[0] = en->files;
		j = files_job_new(FILES_SIZE, src, 1, NULL, 0);
		if (!j)
			return;
		g->job = (int)(en - g->e);
		g->job_no = c->files.job + 1;
		LOGD(TAG, "counting %s", en->files);
		gui_action_post_data(ACT_FILES, 0, j);
		return;
	}
}

/* ---- the list ------------------------------------------------------------------------ */

/* The games card with the computer (view_card_away()): no games */
static int card_away(const struct gui_ctx *c)
{
	(void)c;
	return view_card_away();
}

static void away_line(struct sgames *g)
{
	lv_obj_t *r = lv_obj_create(g->panel), *l;

	lv_obj_remove_style_all(r);
	lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_style_pad_all(r, ui_cell() / 2, 0);
	lv_obj_set_flex_flow(r, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(r, ui_px(4), 0);
	lv_obj_set_scrollable(r, false);
	l = lv_label_create(r);
	lv_obj_set_width(l, LV_PCT(100));
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(l, lv_color_white(), 0);
	lv_label_set_text(l, g->away == 3 ? tr(S_USB_DISK_AWAY_STUCK) : g->away == 2 ? tr(S_USB_DISK_AWAY_BACK) :
			     g->away ? tr(S_USB_DISK_AWAY) : tr(S_GAMES_NONE));
	if (g->away) {
		l = lv_label_create(r);
		lv_obj_set_width(l, LV_PCT(100));
		lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
		lv_obj_set_style_text_font(l, UI_FONT_SMALL, 0);
		lv_obj_set_style_text_color(l, UI_COLOR_DIM, 0);
		lv_label_set_text(l, tr(S_GAMES_AWAY_DETAIL));
	}
	console_row_info(r);
	LOGI(TAG, "%s", g->away ? "the games card is with the computer: no games" : "no games");
}

/* The last line when not every game fits the list (information) */
static void more_line(struct sgames *g)
{
	lv_obj_t *r = lv_obj_create(g->panel), *l;
	char text[96];

	lv_obj_remove_style_all(r);
	lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_style_pad_all(r, ui_cell() / 2, 0);
	lv_obj_set_scrollable(r, false);
	l = lv_label_create(r);
	lv_obj_set_width(l, LV_PCT(100));
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_font(l, UI_FONT_SMALL, 0);
	lv_obj_set_style_text_color(l, UI_COLOR_DIM, 0);
	snprintf(text, sizeof(text), tr(S_GAMES_NOT_ALL_FMT), GAMES_MAX);
	lv_label_set_text(l, text);
	console_row_info(r);
}

/* The games of the menu now (as home's: the running one too) */
static void entries_find(struct sgames *g)
{
	struct game_ref running = view_game();
	struct game_storage *st = malloc(sizeof(*st));

	g->n = 0;
	g->more = false;
	if (!st)
		return;
	for (const struct game_def *const *d = games; *d; d++) {
		int n = game_entries(*d, running.def != *d);	/* not while one of it runs: its numbers stay */

		for (int k = 0; k < n; k++) {
			struct game_ref r = { *d, k };
			struct entry *en;
			const char *cover;

			if (!game_available(r) && !game_ref_eq(r, running))
				continue;
			if (g->n == GAMES_MAX) {
				if (!g->more)
					LOGW(TAG, "more than %d games: %s and the rest not listed", GAMES_MAX, game_title(r));
				g->more = true;
				continue;
			}
			en = &g->e[g->n++];
			memset(en, 0, sizeof(*en));
			en->ref = r;
			game_key(r, en->key);
			snprintf(en->title, sizeof(en->title), "%s", game_title(r));
			if (game_storage(r, st))
				snprintf(en->files, sizeof(en->files), "%s", st->files);
			cover = game_cover(r);
			snprintf(en->cover, sizeof(en->cover), "%s", cover ? cover : "");
			en->st = !en->files[0] ? SZ_NONE : cache_get(en->files, &en->size) ? SZ_KNOWN : SZ_WAIT;
		}
	}
	free(st);
}

/*
 * The space over the list, the list under it as many whole games high as
 * fit (round 3, the user's recording: the space as rows of the list made
 * the window jump between them and the games, a game's height from the
 * bottom empty): what is left over, a few pixels, between the two.
 */
static void place_list(struct sgames *g)
{
	int32_t head = 0, row = 0, room, n;

	lv_obj_set_hidden(g->head, !lv_obj_get_child_count(g->head));
	lv_obj_update_layout(g->scr);
	if (!lv_obj_is_hidden(g->head))
		head = lv_obj_get_height(g->head) + ui_px(4);
	if (g->n)
		row = lv_obj_get_height(g->e[0].row);
	room = g->room - head;
	n = row > 0 ? room / row : 0;
	if (n > 0) {
		head += room - n * row;
		room = n * row;
	}
	lv_obj_set_y(g->panel, g->panel_y + head);
	lv_obj_set_height(g->panel, room);
	LOGD(TAG, "the space %d px over the list, %d games of %d px in its window", (int)head, (int)n, (int)row);
}

/* The panel's rows from the games found now; the focus on the game key
 * names, or on the row index had if it went (none: as it was) */
static void build(struct sgames *g, const char *key, int index)
{
	const struct gui_ctx *c = view_ctx();
	lv_obj_t *f = lv_group_get_focused(g->group);
	bool here = f && lv_obj_get_parent(f) == g->panel;

	/* the focus out of the rows before they go: LVGL would move it on to
	 * the next of the group, a category (which shows its own rows) */
	if (here)
		g->back(g->ud);
	f = NULL;
	if (g->job >= 0 && c && c->files.job == g->job_no && c->files.progress.state == FILES_RUNNING)
		gui_action_post(ACT_FILES_CANCEL, 0);	/* that game may be gone */
	g->job = -1;
	lv_obj_clean(g->panel);
	lv_obj_clean(g->head);
	g->stamp = game_list_stamp();
	g->away = card_away(c);
	g->n = 0;
	if (!g->away) {
		space_row(g, S_GAMES_CARD, place("BARE_APP_CARD_DIR", card_of));
		space_row(g, S_GAMES_MEMORY, place("BARE_APP_DATA_DIR", data_of));
	}
	g->first = (int)lv_obj_get_child_count(g->panel);
	if (!g->away)
		entries_find(g);
	if (!g->n) {
		away_line(g);
		place_list(g);
		return;
	}
	for (int i = 0; i < g->n; i++)
		row_add(g, &g->e[i]);
	if (g->more)
		more_line(g);
	place_list(g);
	order(g);
	for (int i = 0; key && i < g->n; i++)
		if (!strcmp(g->e[i].key, key))
			f = g->e[i].row;
	if (!f && index >= 0)
		f = lv_obj_get_child(g->panel, g->first + LV_MIN(index, g->n - 1));
	if (f && (here || index >= 0))
		lv_group_focus_obj(f);
	count_next(g, c);
}

/* The covers, one a tick; the games' directories every WATCH_MS */
static void on_tick(lv_timer_t *t)
{
	struct sgames *g = lv_timer_get_user_data(t);

	for (int i = 0; i < g->n; i++) {
		struct entry *en = &g->e[i];

		if (en->pic_set || !en->cover[0])
			continue;
		if (!ui_cover_known(en->cover, g->thumb, ui_px(4)))
			ui_cover_make(en->cover, g->thumb, ui_px(4));
		if (ui_cover_get(en->cover, g->thumb, ui_px(4)))
			lv_image_set_src(en->pic, ui_cover_get(en->cover, g->thumb, ui_px(4)));
		en->pic_set = true;
		break;
	}
	if (g->gap)
		count_next(g, view_ctx());
	if (++g->ticks % (WATCH_MS / TICK_MS))
		return;
	if (g->stamp != game_list_stamp() && !ui_dialog_open()) {
		lv_obj_t *f = lv_group_get_focused(g->group);
		struct entry *en = f ? entry_of(g, f) : NULL;
		char key[GAME_KEY_SIZE] = "";

		if (en)
			snprintf(key, sizeof(key), "%s", en->key);
		LOGI(TAG, "the games changed: the list again");
		build(g, en ? key : NULL, en ? (int)lv_obj_get_index(f) - g->first : -1);
	}
}

struct sgames *sgames_build(lv_obj_t *panel, lv_group_t *group, void (*back)(void *ud), void *ud)
{
	struct sgames *g = calloc(1, sizeof(*g));
	lv_area_t a;
	int32_t line = lv_font_get_line_height(UI_FONT_SMALL);

	if (!g)
		return NULL;
	g->panel = panel;
	g->scr = lv_obj_get_screen(panel);
	g->group = group;
	g->back = back;
	g->ud = ud;
	g->job = -1;
	g->thumb = ui_cell() * 3 / 2;
	if (getenv("BARE_APP_GAMES_COUNT_GAP_MS"))
		g->gap = (uint32_t)atoi(getenv("BARE_APP_GAMES_COUNT_GAP_MS"));
	/* the hint line at the panel's bottom (invariant 11) */
	g->panel_h = lv_obj_get_style_height(panel, 0);
	g->panel_y = lv_obj_get_style_y(panel, 0);
	lv_obj_get_coords(panel, &a);
	g->hint = lv_label_create(g->scr);
	lv_obj_set_style_text_font(g->hint, UI_FONT_SMALL, 0);
	lv_obj_set_style_text_color(g->hint, UI_COLOR_DIM, 0);
	lv_label_set_long_mode(g->hint, LV_LABEL_LONG_MODE_DOTS);
	/* as wide as it is seen: the panel's less the margin it starts at (the
	 * check measures it so: round 2's review of run 2) */
	lv_obj_set_size(g->hint, lv_obj_get_style_width(panel, 0) - ui_cell(), line);
	lv_obj_set_pos(g->hint, lv_obj_get_style_x(panel, 0) + ui_cell() / 2,
		       lv_obj_get_style_y(panel, 0) + g->panel_h - line);
	lv_label_set_text(g->hint, "");
	g->room = g->panel_h - line - ui_cell() / 4;
	lv_obj_set_height(panel, g->room);
	/* the space: at the panel's top, as wide (place_list() puts the list under it) */
	g->head = lv_obj_create(g->scr);
	lv_obj_remove_style_all(g->head);
	lv_obj_set_pos(g->head, lv_obj_get_style_x(panel, 0), g->panel_y);
	lv_obj_set_size(g->head, lv_obj_get_style_width(panel, 0), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(g->head, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scrollable(g->head, false);
	lv_obj_set_clickable(g->head, false);
	g->timer = lv_timer_create(on_tick, TICK_MS, g);
	build(g, NULL, -1);
	return g;
}

bool sgames_focus_kept(struct sgames *g)
{
	bool done = false;

	if (g && kept_index >= 0) {
		lv_obj_t *f = NULL;

		for (int i = 0; i < g->n; i++)
			if (!strcmp(g->e[i].key, kept_key))
				f = g->e[i].row;
		if (!f && g->n)
			f = lv_obj_get_child(g->panel, g->first + LV_MIN(kept_index, g->n - 1));	/* the next one */
		if (f) {
			lv_group_focus_obj(f);
			done = true;
		}
	}
	kept_index = -1;
	kept_key[0] = '\0';
	return done;
}

void sgames_update(struct sgames *g, const struct gui_ctx *c, uint32_t changed)
{
	if (!g || !c)
		return;
	if ((changed & CTX_USB_DISK) && card_away(c) != g->away) {
		build(g, NULL, -1);
		return;
	}
	if (!(changed & CTX_FILES))
		return;
	if (g->job >= 0 && c->files.job == g->job_no && c->files.progress.state != FILES_RUNNING &&
	    c->files.progress.state != FILES_IDLE) {
		struct entry *en = &g->e[g->job];

		g->job = -1;
		g->ended = lv_tick_get();
		if (c->files.progress.state == FILES_DONE) {
			en->st = SZ_KNOWN;
			en->size = c->files.progress.disk_bytes;
			cache_put(en->files, en->size);
		} else {
			en->st = c->files.progress.state == FILES_CANCELLED ? SZ_WAIT : SZ_FAILED;
		}
		show_size(en);
		LOGD(TAG, "%s: %s", en->title, lv_label_get_text(en->value));
		if (!g->by_size)
			order(g);
		else
			log_order(g);
	} else if (g->job >= 0 && c->files.job != g->job_no && c->files.job + 1 != g->job_no) {
		g->job = -1;	/* refused: another job took the turn; asked again below */
	}
	count_next(g, c);
}

void sgames_free(struct sgames *g)
{
	const struct gui_ctx *c = view_ctx();

	if (!g)
		return;
	/* leaving the list: the game counted stops (the next time goes on) */
	if (g->job >= 0 && c && c->files.job == g->job_no && c->files.progress.state == FILES_RUNNING)
		gui_action_post(ACT_FILES_CANCEL, 0);
	lv_timer_delete(g->timer);
	if (lv_obj_is_valid(g->hint))
		lv_obj_delete(g->hint);
	if (lv_obj_is_valid(g->head))
		lv_obj_delete(g->head);
	if (lv_obj_is_valid(g->panel)) {
		lv_obj_set_y(g->panel, g->panel_y);
		lv_obj_set_height(g->panel, g->panel_h);
	}
	free(g);
}
