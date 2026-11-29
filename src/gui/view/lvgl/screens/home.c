/*
 * Home, laid out like a console's home menu: the games of games/game.h as
 * a row of big square tiles (their cover.png, or the title on a colour of
 * its own), the one played last first (ctx settings.recent, the games never
 * played after them in the order of games.c), the name of what is focused
 * above it, a row of round buttons for the other screens under it, and
 * what A does at the bottom. Left and Right go along a row, Up and Down
 * between the rows (port_input_set_2d()).
 *
 * The row holds the HOME_GAMES played last, then "All games": the library
 * (SCREEN_LIBRARY, the same file), every game as a grid of smaller tiles in
 * the same order, scrolled up and down, the name of the focused one above.
 *
 * On the grid (widgets/console.c, in cells): the header rows 0-2, the name
 * from 2.25, the tiles 7 cells square from row 4, a cell apart, the round
 * buttons 1.5 cells from row 12, the footer from row 14.
 *
 * Y on a game opens its options (screens/options.c; its controls are their
 * first row). Built again on the way back, home and the library give the
 * focus back to what had it (focus_remember()); back from the library, to
 * "All games".
 *
 * A minimised game has a pause mark, and X on its tile asks whether to
 * close it (invariant 13, as a console's home: "Close the game?", Cancel
 * focused; view_game_close(), the one way every close goes); X on any
 * other tile does nothing. The quick menu's "Close the game" over a game
 * minimises it and asks the same over the screen shown then (home for a
 * game of its tiles: widgets/close_ask.c, ui_close_game_later()), Cancel
 * going back to the game. Picking another entry that needs the video
 * layer (another game) or the games partition (the USB disk) first asks
 * whether to close the minimised one. Home built right after a game was
 * minimised has the focus on its tile. Whenever the game in the layer ends
 * (closed in any way, or by itself while minimised) home is built again:
 * its tile as any other at once (home_game_ended()). A game whose files
 * are missing is not shown (the running one stays; game_available()):
 * the menu is what the games card has. While home or the library is shown, the directories the
 * games come from are looked at every WATCH_MS (game_list_stamp()); when
 * they change (a card put in or taken out, a game copied on) the screen is
 * built again with the games found now.
 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"
#include "games/game.h"
#include "gui/action.h"

#define MENU_MAX 64
#define WATCH_MS 2000		/* how often the games' directories are looked at */

#define TILE_CELLS 7
#define HOME_GAMES 10		/* the games on home, then "All games" */
#define LIB_TILE_HALVES 9	/* the library's tiles: 4.5 cells */
#define LIB_GAP_QUARTERS 3	/* between them: 0.75 cell */
#define TILE_SMALL 160		/* below it the small font on the tile (the library's) */
#define TITLE_ROW 9		/* the name's top: 2.25 cells, in quarters */
#define TILES_ROW 4
#define ROUNDS_ROW 12
#define ROUND_HALVES 3		/* the round buttons' side: 1.5 cells */
#define COLOR_ROUND lv_color_hex(0x2a2f39)

struct entry {
	const char *symbol;
	enum str_id text;
	enum gui_action_type action;
	int arg;
	enum video_source video;	/* what the screen shows in the video layer */
	bool needs_games;		/* takes /games away: a minimised game must close */
	struct game_ref game;		/* a game: SCREEN_GAME plays it */
	bool power;			/* not a screen: the power menu (sleep, restart, off) */
};

static const struct entry entries[] = {
#ifdef CONFIG_SCREEN_USB_DISK
	{ LV_SYMBOL_USB, S_USB_DISK, ACT_OPEN_SCREEN, SCREEN_USB_DISK, VIDEO_NONE, true, { 0 }, false },
#endif
#ifdef CONFIG_SCREEN_SETTINGS
	/* the games copied onto the card installed: where the platform does */
	{ LV_SYMBOL_PLUS, S_INSTALL_GAMES, ACT_OPEN_SCREEN, SCREEN_INSTALL, VIDEO_NONE, false, { 0 }, false },
#endif
#ifdef CONFIG_SCREEN_FILES
	{ LV_SYMBOL_DIRECTORY, S_FILES, ACT_OPEN_SCREEN, SCREEN_FILES, VIDEO_NONE, false, { 0 }, false },
#endif
#ifdef CONFIG_SCREEN_TASKS
	{ LV_SYMBOL_BARS, S_TASKS, ACT_OPEN_SCREEN, SCREEN_TASKS, VIDEO_NONE, false, { 0 }, false },
#endif
#ifdef CONFIG_SCREEN_BATTERY
	/* not a battery: a level that is not the battery's would mislead */
	{ LV_SYMBOL_CHARGE, S_BATT, ACT_OPEN_SCREEN, SCREEN_BATTERY, VIDEO_NONE, false, { 0 }, false },
#endif
#ifdef CONFIG_SCREEN_SETTINGS
	{ LV_SYMBOL_SETTINGS, S_SETTINGS, ACT_OPEN_SCREEN, SCREEN_SETTINGS, VIDEO_NONE, false, { 0 }, false },
#endif
#ifdef CONFIG_SCREEN_LAYERS
	{ LV_SYMBOL_IMAGE, S_LAYERS, ACT_OPEN_SCREEN, SCREEN_LAYERS, VIDEO_TEST_PATTERN, false, { 0 }, false },
#endif
	/* last, as a console's sleep button: the power menu */
	{ LV_SYMBOL_POWER, S_POWER, ACT_BACK, 0, VIDEO_NONE, false, { 0 }, true },
};

#define N_ENTRIES (sizeof(entries) / sizeof(entries[0]))

/* The last tile of home: the library */
static const struct entry library_entry = {
	LV_SYMBOL_LIST, S_LIBRARY, ACT_OPEN_SCREEN, SCREEN_LIBRARY, VIDEO_NONE, false, { 0 }, false
};

/* Every game's entries, then entries[] */
static struct entry menu[MENU_MAX];
static size_t n_menu, n_games;

/* A round button (entries[] in menu): X and Y do nothing there, the
 * controls and options are the tiles' */
static bool is_round(const struct entry *en)
{
	return en >= menu + n_games && en < menu + n_menu;
}

/* Where g is in the list of the games played, the latest first; RECENT_MAX:
 * never played */
static int recent_rank(const char *recent, struct game_ref g)
{
	char key[GAME_KEY_SIZE];
	size_t klen = strlen(game_key(g, key));
	int i;

	for (i = 0; *recent; i++) {
		size_t l = strcspn(recent, ",");

		if (l == klen && !strncmp(recent, key, l))
			return i;
		recent += l + (recent[l] == ',');
	}
	return RECENT_MAX;
}

/* The games in the order they were played in (stable: the others keep theirs) */
static void sort_games(void)
{
	const struct gui_ctx *c = view_ctx();
	int rank[MENU_MAX];
	size_t i, j;

	if (!c)
		return;
	for (i = 0; i < n_games; i++) {
		struct entry en = menu[i];
		int r = recent_rank(c->settings.recent, en.game);

		for (j = i; j > 0 && rank[j - 1] > r; j--) {
			menu[j] = menu[j - 1];
			rank[j] = rank[j - 1];
		}
		menu[j] = en;
		rank[j] = r;
	}
}

static void build_menu(void)
{
	struct game_ref running = view_game();
	size_t i;

	n_menu = 0;
#ifdef CONFIG_GAMES
	for (const struct game_def *const *g = games; *g; g++) {
		/* not while one of it runs: its entry number must stay */
		int n = game_entries(*g, running.def != *g);

		for (int e = 0; e < n && n_menu < MENU_MAX - N_ENTRIES; e++) {
			struct game_ref r = { *g, e };

			/* only the games whose files are there, and the running one */
			if (!game_available(r) && !game_ref_eq(r, running))
				continue;
			menu[n_menu++] = (struct entry){ LV_SYMBOL_PLAY, 0, ACT_OPEN_SCREEN, SCREEN_GAME,
							 VIDEO_GAME, false, r, false };
		}
	}
#else
	(void)running;
#endif
	n_games = n_menu;
	/* what was found, for the device's tools (games.json) */
	view_games_publish();
	sort_games();
	for (i = 0; i < N_ENTRIES; i++) {
		const struct gui_ctx *c = view_ctx();

		if (entries[i].action == ACT_OPEN_SCREEN && entries[i].arg == SCREEN_INSTALL &&
		    !(c && c->install.available))
			continue;
		menu[n_menu++] = entries[i];
	}
}

static const char *entry_text(const struct entry *en)
{
	return en->game.def ? game_title(en->game) : tr(en->text);
}

static void start(const struct entry *en)
{
	if (en->power) {
		view_power_menu();
		return;
	}
	if (en->game.def)
		view_game_select(en->game);
	gui_action_post(en->action, en->arg);
}

/* ---- "close the minimised game?" ---------------------------------------- */

/* The entry of the game in the layer; one of its own for a game home does
 * not show (the stress test, started in the settings) */
static const struct entry *running_entry(void)
{
	static struct entry other = { LV_SYMBOL_PLAY, 0, ACT_OPEN_SCREEN, SCREEN_GAME, VIDEO_GAME,
				      false, { 0 }, false };
	struct game_ref g = view_game();
	size_t i;

	if (!g.def)
		return NULL;
	for (i = 0; i < n_menu; i++)
		if (game_ref_eq(menu[i].game, g))
			return &menu[i];
	other.game = g;
	return &other;
}

/* "close it and start the other?" answered Close: the minimised one is
 * closed (widgets/close_ask.c, that run only), then this */
static void start_picked(void *picked)
{
	start(picked);
}

static void on_click(lv_event_t *e)
{
	const struct entry *en = lv_event_get_user_data(e);
	const struct entry *running = view_video_minimized() != VIDEO_NONE ? running_entry() : NULL;

	if (running && (en->video != VIDEO_NONE || en->needs_games) && en != running) {
		ui_close_and_start(lv_obj_get_screen(lv_event_get_target_obj(e)), entry_text(en), start_picked,
				   (void *)en);
		return;
	}
	start(en);	/* the same game comes back */
}

/* ---- the menu ------------------------------------------------------------ */

struct home {
	lv_obj_t *scr, *title, *row, *rounds, *footer;
	lv_obj_t *tiles[MENU_MAX + 1], *buttons[N_ENTRIES + 1];
	const struct entry *tile_entry[MENU_MAX + 1], *button_entry[N_ENTRIES + 1];
	int n_tiles, n_buttons, last_tile, last_button;
	lv_group_t *group;
	lv_timer_t *watch;	/* the games' directories (WATCH_MS) */
	uint32_t stamp;		/* game_list_stamp() the menu was built at */
	int32_t tile;		/* side */
	bool library;		/* the library: the tiles in a grid, no round buttons */
	int cols;		/* the library's tiles a row */
	/* the covers (widgets/covers.c, B9): made one a tick, the focused
	 * tile's nearest first, the title shown until then */
	lv_obj_t *cover_img[MENU_MAX + 1];
	lv_obj_t *cover_under[MENU_MAX + 1][2];	/* the title and the play sign: hidden under a cover */
	const char *cover_path[MENU_MAX + 1];
	lv_timer_t *covers;
};

static struct home *home;	/* one home screen at a time */
static lv_obj_t *library_scr;	/* the library's screen while it is there */

/*
 * What had the focus on home or in the library last (focus_changed()). Built
 * again, back from a screen it opened (a round button's, a game's controls
 * or options, a game played), the screen gives the focus back to it if it
 * shows it. An entry is found by what it is, menu[] being built anew: a
 * game by its key, a round button by what it does.
 */
static struct {
	bool set;
	bool library;			/* the "All games" tile */
	char game[GAME_KEY_SIZE];	/* a game's tile: its key; "" none */
	enum gui_action_type action;	/* else a round button's */
	int arg;
	bool power;
} focused;

static void focus_remember(const struct entry *en)
{
	focused.set = true;
	focused.library = en == &library_entry;
	if (en->game.def)
		game_key(en->game, focused.game);
	else
		focused.game[0] = '\0';
	focused.action = en->action;
	focused.arg = en->arg;
	focused.power = en->power;
}

static bool focus_remembered(const struct entry *en)
{
	char key[GAME_KEY_SIZE];

	if (!focused.set || focused.library != (en == &library_entry))
		return false;
	if (en->game.def || focused.game[0])
		return en->game.def && focused.game[0] && !strcmp(game_key(en->game, key), focused.game);
	return en->action == focused.action && en->arg == focused.arg && en->power == focused.power;
}

/* A colour of its own for a game without a cover, from its title */
static lv_color_t title_color(const char *title)
{
	static const uint32_t palette[] = {
		0x2d5f9e, 0x7b3f9e, 0x9e3f5a, 0x2f7f5e, 0x9e6b2d, 0x3f709e, 0x5e3f9e, 0x7f2f2f,
	};
	uint32_t h = 2166136261u;

	for (; *title; title++)
		h = (h ^ (uint8_t)*title) * 16777619u;
	return lv_color_hex(palette[h % (sizeof(palette) / sizeof(palette[0]))]);
}

static int index_of(lv_obj_t *const *objs, int n, lv_obj_t *obj)
{
	for (int i = 0; i < n; i++)
		if (objs[i] == obj)
			return i;
	return -1;
}

static void set_action(const struct entry *en)
{
	const struct entry *running = view_video_minimized() != VIDEO_NONE ? running_entry() : NULL;
	enum str_id what = !en->game.def ? S_HOME_OPEN : en == running ? S_HOME_RESUME
			   : is_round(en) ? S_HOME_OPEN : S_HOME_START;

	if (en->game.def && !is_round(en) && en == running)
		footer_set(home->footer, "Y", tr(S_OPTIONS), "X", tr(S_CLOSE), "A", tr(what), NULL);
	else if (en->game.def && !is_round(en))
		footer_set(home->footer, "Y", tr(S_OPTIONS), "A", tr(what), NULL);
	else
		footer_set(home->footer, "A", tr(what), NULL);
}

static void focus_changed(lv_obj_t *obj, const struct entry *en)
{
	int i;

	if ((i = index_of(home->tiles, home->n_tiles, obj)) >= 0) {
		home->last_tile = i;
		lv_obj_scroll_to_view(obj, LV_ANIM_ON);
	} else if ((i = index_of(home->buttons, home->n_buttons, obj)) >= 0) {
		home->last_button = i;
	}
	focus_remember(en);
	lv_label_set_text(home->title, entry_text(en));
	set_action(en);
}

static void on_focused(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_target_obj(e);

	/* only the current screen's: the screen before it (home on the way to
	 * the library, the library on the way back) is deleted after it is
	 * built, and the focus goes through its objects as they go */
	if (home && lv_obj_get_screen(obj) == home->scr)
		focus_changed(obj, lv_event_get_user_data(e));
}

/* Left, Right along a row, Up, Down between them; the other keys as usual */
static void on_key(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_target_obj(e), *to = NULL;
	uint32_t key = lv_event_get_key(e);
	int t = index_of(home->tiles, home->n_tiles, obj);
	int b = index_of(home->buttons, home->n_buttons, obj);

	if (key == UI_LV_KEY_ALT2 && t >= 0 && home->tile_entry[t]->game.def) {	/* Y: its options */
		view_game_select(home->tile_entry[t]->game);
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_OPTIONS);
		return;
	}
	if (key == UI_LV_KEY_ALT) {	/* X: close the minimised game, on its tile only */
		const struct entry *running = view_video_minimized() != VIDEO_NONE ? running_entry() : NULL;

		if (t >= 0 && running && home->tile_entry[t] == running)
			ui_close_game(home->scr, false, NULL, NULL);
		return;
	}
	if (home->library && t >= 0) {
		int n = home->n_tiles, c = home->cols;

		if (key == LV_KEY_LEFT && t > 0)
			to = home->tiles[t - 1];
		else if (key == LV_KEY_RIGHT && t + 1 < n)
			to = home->tiles[t + 1];
		else if (key == LV_KEY_UP && t >= c)
			to = home->tiles[t - c];
		else if (key == LV_KEY_DOWN && t / c < (n - 1) / c)	/* a row below: its tile or the last */
			to = home->tiles[t + c < n ? t + c : n - 1];
		if (to)
			lv_group_focus_obj(to);
		return;
	}
	if (key == LV_KEY_LEFT)
		to = t > 0 ? home->tiles[t - 1] : b > 0 ? home->buttons[b - 1] : NULL;
	else if (key == LV_KEY_RIGHT)
		to = t >= 0 && t + 1 < home->n_tiles ? home->tiles[t + 1]
		     : b >= 0 && b + 1 < home->n_buttons ? home->buttons[b + 1] : NULL;
	else if (key == LV_KEY_DOWN && t >= 0 && home->n_buttons)
		to = home->buttons[home->last_button];
	else if (key == LV_KEY_UP && b >= 0 && home->n_tiles)
		to = home->tiles[home->last_tile];
	if (to)
		lv_group_focus_obj(to);
}

/* The focused tile's or button's frame: how far it reaches out of it */
static int32_t focus_reach(void)
{
	return 2 * ui_px(4);
}

/* Tests: the colour in the middle of the picture a tile shows (B-2's
 * review: each tile its own game's cover) */
static void cover_shown(const char *title, const lv_image_dsc_t *img, lv_obj_t *const under[2])
{
	const uint8_t *p = img->data + ((size_t)(img->header.h / 2) * img->header.stride + img->header.w / 2 * 4);

	LOGD("home", "cover of %s: %02x%02x%02x, its title %s", title, p[2], p[1], p[0],
	     lv_obj_is_hidden(under[0]) && lv_obj_is_hidden(under[1]) ? "hidden" : "shown");
}

/* One cover made a tick (B9), the one nearest the focused tile first: a
 * frame waits for one decoding at most; done, the timer goes */
static void covers_tick(lv_timer_t *t)
{
	int best = -1;

	for (int i = 0; i < home->n_tiles; i++)
		if (home->cover_path[i] && (best < 0 || abs(i - home->last_tile) < abs(best - home->last_tile)))
			best = i;
	if (best < 0) {
		lv_timer_delete(t);
		home->covers = NULL;
		return;
	}
	if (ui_cover_make(home->cover_path[best], home->tile, ui_px(12))) {
		const lv_image_dsc_t *img = ui_cover_get(home->cover_path[best], home->tile, ui_px(12));

		if (img) {
			lv_image_set_src(home->cover_img[best], img);
			lv_obj_set_hidden(home->cover_img[best], false);
			/* a cover with see-through parts: nothing of the stand-in under it */
			lv_obj_set_hidden(home->cover_under[best][0], true);
			lv_obj_set_hidden(home->cover_under[best][1], true);
			cover_shown(lv_label_get_text(home->cover_under[best][0]), img, home->cover_under[best]);
		}
	}
	home->cover_path[best] = NULL;
}

static void focus_frame(lv_obj_t *obj, int32_t radius)
{
	lv_obj_set_style_radius(obj, radius, 0);
	lv_obj_set_style_outline_width(obj, ui_px(4), LV_STATE_FOCUS_KEY);
	lv_obj_set_style_outline_color(obj, UI_COLOR_ACCENT, LV_STATE_FOCUS_KEY);
	lv_obj_set_style_outline_pad(obj, ui_px(4), LV_STATE_FOCUS_KEY);
	lv_obj_set_style_outline_opa(obj, LV_OPA_COVER, LV_STATE_FOCUS_KEY);
}

static lv_obj_t *tile_new(lv_obj_t *parent, const struct entry *en, bool minimized)
{
	lv_obj_t *t = lv_button_create(parent), *o;
	const char *title = entry_text(en), *cover = en->game.def ? game_cover(en->game) : NULL;
	char src[PATH_MAX + 4];
	lv_color_t c = title_color(title);

	lv_obj_remove_style_all(t);
	lv_obj_set_size(t, home->tile, home->tile);
	focus_frame(t, ui_px(12));	/* the cover's corners are round in itself (B9) */
	lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(t, c, 0);
	lv_obj_set_style_bg_grad_color(t, lv_color_darken(c, LV_OPA_50), 0);
	lv_obj_set_style_bg_grad_dir(t, LV_GRAD_DIR_VER, 0);
	lv_obj_set_style_text_color(t, lv_color_white(), 0);
	lv_obj_set_scrollable(t, false);

	if (cover && !en->game.def)
		cover = NULL;
	if (!en->game.def) {	/* "All games": its symbol over its name */
		lv_obj_set_style_bg_color(t, COLOR_ROUND, 0);
		lv_obj_set_style_bg_grad_color(t, lv_color_darken(COLOR_ROUND, LV_OPA_50), 0);
		o = lv_label_create(t);
		lv_obj_set_style_text_font(o, UI_FONT_MID, 0);
		lv_label_set_text(o, en->symbol);
		lv_obj_align(o, LV_ALIGN_CENTER, 0, -ui_cell() / 2);
		o = lv_label_create(t);
		lv_obj_set_width(o, home->tile - ui_cell());
		lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_style_text_font(o, home->tile < TILE_SMALL ? UI_FONT_SMALL : UI_FONT_MID, 0);
		lv_label_set_text(o, title);
		lv_obj_align(o, LV_ALIGN_CENTER, 0, ui_cell());
	} else {
		/* the title on its colour: for good without a cover, until its
		 * cover is made with one (then the picture over it) */
		lv_obj_t *under[2];

		o = under[0] = lv_label_create(t);
		lv_obj_set_width(o, home->tile - ui_cell());
		lv_label_set_long_mode(o, LV_LABEL_LONG_MODE_WRAP);
		lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_style_text_font(o, home->tile < TILE_SMALL ? UI_FONT_SMALL : UI_FONT_MID, 0);
		lv_label_set_text(o, title);
		lv_obj_center(o);
		o = under[1] = lv_label_create(t);
		lv_obj_set_style_text_opa(o, LV_OPA_50, 0);
		lv_label_set_text(o, LV_SYMBOL_PLAY);
		lv_obj_align(o, LV_ALIGN_TOP_LEFT, ui_px(10), ui_px(8));
		if (cover && home->n_tiles <= MENU_MAX) {
			const lv_image_dsc_t *img = ui_cover_get(cover, home->tile, ui_px(12));

			/* the title and the play sign while there is no cover (B-2's
			 * review 10: a cover's see-through parts showed them) */
			lv_obj_set_hidden(under[0], img != NULL);
			lv_obj_set_hidden(under[1], img != NULL);
			home->cover_under[home->n_tiles][0] = under[0];
			home->cover_under[home->n_tiles][1] = under[1];
			o = lv_image_create(t);
			lv_obj_set_size(o, home->tile, home->tile);
			if (img) {
				cover_shown(title, img, under);
				lv_image_set_src(o, img);
			}
			else if (!ui_cover_known(cover, home->tile, ui_px(12)))
				home->cover_path[home->n_tiles] = cover;	/* made by covers_tick() */
			lv_obj_set_hidden(o, !img);
			home->cover_img[home->n_tiles] = o;
		}
	}
	if (en->game.def && game_missing_text(en->game, src, sizeof(src))) {
		/* dimmed under a veil: the focus frame stays bright */
		o = lv_obj_create(t);
		lv_obj_remove_style_all(o);
		lv_obj_set_size(o, LV_PCT(100), LV_PCT(100));
		lv_obj_set_style_radius(o, ui_px(12), 0);
		lv_obj_set_style_bg_color(o, lv_color_black(), 0);
		lv_obj_set_style_bg_opa(o, LV_OPA_60, 0);
		o = lv_label_create(t);
		lv_obj_set_style_text_font(o, UI_FONT_SMALL, 0);
		lv_obj_set_style_bg_color(o, lv_color_black(), 0);
		lv_obj_set_style_bg_opa(o, LV_OPA_70, 0);
		lv_obj_set_style_pad_hor(o, ui_px(6), 0);
		lv_obj_set_style_radius(o, ui_px(4), 0);
		/* a small tile has no room for the words */
		lv_label_set_text(o, home->tile < TILE_SMALL ? LV_SYMBOL_WARNING : tr(S_HOME_NOT_INSTALLED));
		lv_obj_align(o, LV_ALIGN_BOTTOM_MID, 0, -ui_px(8));
	}
	if (minimized) {
		o = lv_label_create(t);
		int32_t d = ui_px(34);

		lv_obj_set_size(o, d, d);
		lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_bg_color(o, lv_color_black(), 0);
		lv_obj_set_style_bg_opa(o, LV_OPA_70, 0);
		lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_style_pad_top(o, (d - lv_font_get_line_height(UI_FONT_SMALL)) / 2, 0);
		lv_label_set_text(o, LV_SYMBOL_PAUSE);
		lv_obj_align(o, LV_ALIGN_TOP_RIGHT, -ui_px(8), ui_px(8));
	}
	lv_obj_add_event_cb(t, on_click, LV_EVENT_CLICKED, (void *)en);
	lv_obj_add_event_cb(t, on_focused, LV_EVENT_FOCUSED, (void *)en);
	lv_obj_add_event_cb(t, on_key, LV_EVENT_KEY, NULL);
	return t;
}

static lv_obj_t *round_new(lv_obj_t *parent, const struct entry *en, int32_t size)
{
	lv_obj_t *b = lv_button_create(parent), *label;

	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, size, size);
	focus_frame(b, LV_RADIUS_CIRCLE);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(b, COLOR_ROUND, 0);	/* focused: the frame only (invariant 12) */
	label = lv_label_create(b);
	lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(label, lv_color_white(), 0);
	lv_label_set_text(label, en->symbol);
	lv_obj_center(label);
	lv_obj_add_event_cb(b, on_click, LV_EVENT_CLICKED, (void *)en);
	lv_obj_add_event_cb(b, on_focused, LV_EVENT_FOCUSED, (void *)en);
	lv_obj_add_event_cb(b, on_key, LV_EVENT_KEY, NULL);
	return b;
}

static void on_screen_delete(lv_event_t *e)
{
	struct home *h = lv_event_get_user_data(e);

	if (h->watch)
		lv_timer_delete(h->watch);
	if (h->covers)
		lv_timer_delete(h->covers);
	if (port_input_2d() == h->group)
		port_input_set_2d(NULL);
	if (home == h)
		home = NULL;
	if (library_scr == h->scr)
		library_scr = NULL;
	free(h);
}

#ifdef CONFIG_GAMES
/* The games' directories changed: the screen again, with what is there now
 * (after this timer's call: the screen and the timer go) */
static void rebuild(void *unused)
{
	(void)unused;
	if (home)	/* still home or the library on screen */
		screens_rebuild();
}

void home_games_changed(void)
{
	if (home)
		lv_async_call(rebuild, NULL);
}

void home_game_ended(void)
{
	home_games_changed();	/* the minimised tile's mark and hints go */
}

static void on_watch(lv_timer_t *t)
{
	struct home *h = lv_timer_get_user_data(t);

	/* not under a question: looked at again at the next tick */
	if (game_list_stamp() == h->stamp || ui_dialog_open())
		return;
	lv_timer_pause(t);
	lv_async_call(rebuild, NULL);
}
#else
void home_game_ended(void)
{
}
#endif

/* The tiles of the row (home) or of the grid (the library) */
static lv_obj_t *tiles_area(lv_obj_t *scr, int32_t w, int32_t frame)
{
	int32_t u = ui_cell(), margin = ui_margin();
	lv_obj_t *area = lv_obj_create(scr);

	lv_obj_remove_style_all(area);
	if (!home->library) {
		/* the whole width: the tiles scroll under the margins */
		lv_obj_set_size(area, w, home->tile + 2 * frame);
		lv_obj_set_pos(area, 0, TILES_ROW * u - frame);
		lv_obj_set_flex_flow(area, LV_FLEX_FLOW_ROW);
		lv_obj_set_flex_align(area, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
		lv_obj_set_style_pad_left(area, margin, 0);
		lv_obj_set_style_pad_right(area, margin, 0);
		lv_obj_set_style_pad_column(area, u, 0);
		lv_obj_set_scroll_dir(area, LV_DIR_HOR);
	} else {
		/* rows of cols tiles, centred, scrolled up and down between the
		 * name and the footer */
		int32_t gap = LIB_GAP_QUARTERS * u / 4;
		int32_t span = home->cols * home->tile + (home->cols - 1) * gap;

		lv_obj_set_size(area, w, (ROUNDS_ROW + 2) * u - TILES_ROW * u + frame);
		lv_obj_set_pos(area, 0, TILES_ROW * u - frame);
		lv_obj_set_flex_flow(area, LV_FLEX_FLOW_ROW_WRAP);
		lv_obj_set_flex_align(area, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
		lv_obj_set_style_pad_left(area, (w - span) / 2, 0);
		lv_obj_set_style_pad_right(area, 0, 0);
		lv_obj_set_style_pad_top(area, frame, 0);
		lv_obj_set_style_pad_bottom(area, frame, 0);
		lv_obj_set_style_pad_column(area, gap, 0);
		lv_obj_set_style_pad_row(area, gap, 0);
		lv_obj_set_scroll_dir(area, LV_DIR_VER);
	}
	lv_obj_set_scrollbar_mode(area, LV_SCROLLBAR_MODE_OFF);
	ui_list_exempt(area);	/* tiles, not rows: no whole rows (ARCHITECTURE.md) */
	return area;
}

#ifdef CONFIG_SCREEN_USB_DISK
/* The games card with the computer (the USB disk, given or being taken
 * back, or it did not come back): home says so where its games were, not
 * an empty row (round 2's R1 and its review); view_card_away() */
static int card_away(const struct gui_ctx *c)
{
	(void)c;
	return view_card_away();
}

static int away_built = -1;	/* what home was built with */

/* A box of a tile's size first in the row: not a tile (no focus) */
static void away_box(lv_obj_t *row, int away)
{
	lv_obj_t *b = lv_obj_create(row), *o;

	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, home->tile, home->tile);
	lv_obj_set_style_radius(b, ui_px(12), 0);
	lv_obj_set_style_border_width(b, ui_px(2), 0);
	lv_obj_set_style_border_color(b, UI_COLOR_LINE, 0);
	lv_obj_set_style_text_color(b, lv_color_white(), 0);
	lv_obj_set_scrollable(b, false);
	lv_obj_set_clickable(b, false);
	/* the icon over the words, both in the middle: one under the other, never
	 * on each other (round 2's review of run 2: 480x320 in English) */
	lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_row(b, ui_px(4), 0);
	o = lv_label_create(b);
	lv_obj_set_style_text_font(o, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(o, UI_COLOR_ON, 0);
	lv_label_set_text(o, LV_SYMBOL_USB);
	o = lv_label_create(b);
	lv_obj_set_width(o, home->tile - ui_cell());
	lv_label_set_long_mode(o, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(o, UI_FONT_SMALL, 0);
	lv_label_set_text(o, tr(away == 3 ? S_USB_DISK_AWAY_STUCK : away == 2 ? S_USB_DISK_AWAY_BACK : S_USB_DISK_AWAY));
	LOGI("home", "the games card is %s", away == 3 ? "not back from the computer" :
						   away == 2 ? "coming back" : "with the computer");
}

static bool away_queued;

static void rebuild_away(void *unused)
{
	(void)unused;
	away_queued = false;
	if (home && !home->library)
		screens_rebuild();
}

/* Home built again when the card goes to the computer or comes back */
static void home_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	(void)self;
	(void)changed;
	if (home && !home->library && card_away(c) != away_built && !away_queued) {
		away_queued = true;
		lv_async_call(rebuild_away, NULL);
	}
}
#endif

static void *screen_init(lv_obj_t **root, bool library)
{
	lv_display_t *disp = lv_display_get_default();
	int32_t w = lv_display_get_horizontal_resolution(disp);
	int32_t u = ui_cell(), round = ROUND_HALVES * u / 2;
	int32_t frame = focus_reach(), margin = ui_margin();
	lv_obj_t *scr, *focus = NULL, *lib_tile = NULL, *minimized_tile = NULL;
	int shown = 0, t;
	size_t i;

	home = calloc(1, sizeof(*home));
	if (!home)
		return NULL;
#ifdef CONFIG_GAMES
	/* before the scan: a change while it reads shows up at the next look */
	home->stamp = game_list_stamp();
	/* a cover changed on the card is made again by itself (its file's
	 * time and size: widgets/covers.c), not every cover when home is built */
#endif
	build_menu();
	ui_covers_screen();
	home->group = lv_group_get_default();
	home->library = library;
	if (!library) {
		home->tile = TILE_CELLS * u;
	} else {
		int32_t gap = LIB_GAP_QUARTERS * u / 4;

		home->tile = LIB_TILE_HALVES * u / 2;
		home->cols = (int)((w - 2 * margin + gap) / (home->tile + gap));
		if (home->cols < 1)
			home->cols = 1;
	}

	scr = lv_obj_create(NULL);
	home->scr = scr;
	screen_console_style(scr);
	lv_obj_add_event_cb(scr, on_screen_delete, LV_EVENT_DELETE, home);
#ifdef CONFIG_GAMES
	home->watch = lv_timer_create(on_watch, WATCH_MS, home);
#endif
	console_header(scr, NULL, "");	/* the time, volume, Wi-Fi, battery */

	home->title = lv_label_create(scr);
	lv_obj_set_style_text_font(home->title, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(home->title, UI_COLOR_ACCENT, 0);
	lv_obj_set_width(home->title, w - 2 * margin);
	lv_label_set_long_mode(home->title, LV_LABEL_LONG_MODE_DOTS);
	lv_label_set_text(home->title, n_games ? "" : tr(S_HOME_NO_GAMES));
	lv_obj_set_pos(home->title, margin, TITLE_ROW * u / 4);

	home->row = tiles_area(scr, w, frame);
#ifdef CONFIG_SCREEN_USB_DISK
	if (!library) {
		away_built = card_away(view_ctx());
		if (away_built) {
			away_box(home->row, away_built);
			lv_label_set_text(home->title, "");	/* not "No games yet": the box says why */
		}
	}
#endif

	if (!library) {
		home->rounds = lv_obj_create(scr);
		lv_obj_remove_style_all(home->rounds);
		lv_obj_set_size(home->rounds, w, round + 2 * frame);
		lv_obj_set_pos(home->rounds, 0, ROUNDS_ROW * u - frame);
		lv_obj_set_flex_flow(home->rounds, LV_FLEX_FLOW_ROW);
		lv_obj_set_flex_align(home->rounds, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
				      LV_FLEX_ALIGN_CENTER);
		lv_obj_set_style_pad_column(home->rounds, u, 0);
		lv_obj_set_scrollable(home->rounds, false);
	}

	home->footer = footer_create(scr);

	for (i = 0; i < n_menu; i++) {
		bool minimized = view_video_minimized() != VIDEO_NONE && running_entry() == &menu[i];
		lv_obj_t *o;

		if (i < n_games) {	/* a game */
			if (!library && shown++ >= HOME_GAMES)
				continue;
			o = tile_new(home->row, &menu[i], minimized);
			home->tile_entry[home->n_tiles] = &menu[i];
			home->tiles[home->n_tiles++] = o;
			if (minimized)
				minimized_tile = o;
		} else if (!library) {
			if (n_games && !home->n_buttons) {	/* the row ends in "All games" */
				o = lib_tile = tile_new(home->row, &library_entry, false);
				home->tile_entry[home->n_tiles] = &library_entry;
				home->tiles[home->n_tiles++] = o;
			}
			o = round_new(home->rounds, &menu[i], round);
			home->button_entry[home->n_buttons] = &menu[i];
			home->buttons[home->n_buttons++] = o;
		}
	}
	if (!library && n_games && !home->n_buttons) {	/* no round buttons in this build */
		lv_obj_t *o = lib_tile = tile_new(home->row, &library_entry, false);

		home->tile_entry[home->n_tiles] = &library_entry;
		home->tiles[home->n_tiles++] = o;
	}
	LOGD("home", "%s built: %d games, %d tiles%s", library ? "the library" : "home", (int)n_games,
	     home->n_tiles, home->n_tiles && home->tile_entry[0]->game.def ? "" : " (no game tile)");
	port_input_set_2d(home->group);
	if (library)
		library_scr = scr;
	/* back from the library (still the screen shown while this one is
	 * built): its tile; else what had the focus last, if it is here; else
	 * the game that is minimised, else the first */
	if (lib_tile && library_scr && lv_screen_active() == library_scr)
		focus = lib_tile;
	for (t = 0; !focus && t < home->n_tiles; t++)
		if (focus_remembered(home->tile_entry[t]))
			focus = home->tiles[t];
	for (t = 0; !focus && t < home->n_buttons; t++)
		if (focus_remembered(home->button_entry[t]))
			focus = home->buttons[t];
	{
		/* a game minimised since home looked last: its tile, as a
		 * console's home after its Home button (also for a game started
		 * by the FIFO, not from its tile) */
		static unsigned seen;

		if (minimized_tile && seen != view_video_minimize_count())
			focus = minimized_tile;
		if (minimized_tile)
			seen = view_video_minimize_count();
	}
	if (!focus)
		focus = minimized_tile;
	if (!focus)
		focus = home->n_tiles ? home->tiles[0] : home->n_buttons ? home->buttons[0] : NULL;
	if (focus) {
		t = index_of(home->tiles, home->n_tiles, focus);

		/* the group focused its first object before it had our events */
		lv_group_focus_obj(focus);
		lv_obj_update_layout(scr);
		focus_changed(focus, t >= 0 ? home->tile_entry[t]
				    : home->button_entry[index_of(home->buttons, home->n_buttons, focus)]);
		lv_obj_scroll_to_view(focus, LV_ANIM_OFF);
	}
	for (t = 0; t < home->n_tiles; t++)
		if (home->cover_path[t]) {
			home->covers = lv_timer_create(covers_tick, 1, NULL);
			break;
		}
	*root = scr;
	return NULL;	/* the state goes with the screen (on_screen_delete) */
}

static void *home_init(lv_obj_t *parent, lv_obj_t **root)
{
	(void)parent;
	return screen_init(root, false);
}

static void *library_init(lv_obj_t *parent, lv_obj_t **root)
{
	(void)parent;
	return screen_init(root, true);
}

const struct widget_ops home_screen = {
	.name = "home",
#ifdef CONFIG_SCREEN_USB_DISK
	.deps = CTX_USB_DISK,
	.update = home_update,
#endif
	.init = home_init,
};

const struct widget_ops library_screen = {
	.name = "library",
	.init = library_init,
};
