/*
 * Widget skeleton for the LVGL backend. Screens are widgets too.
 *
 *   init    create the LVGL objects under parent (NULL: a new screen),
 *           return private state, put the top object in *root
 *   update  show what changed in the sections listed in 'deps'; called
 *           once right after init with changed = CTX_ALL. Compare with
 *           what is shown before calling lv_*_set_*: every set redraws.
 *   deinit  free private state; LVGL deletes the objects itself
 *
 * The widget lives as long as its root object: deleting the root
 * unsubscribes it and calls deinit.
 */
#pragma once

#include "lvgl_view.h"

struct widget_ops {
	const char *name;
	uint32_t deps;		/* enum ctx_section mask, 0: no context */
	void *(*init)(lv_obj_t *parent, lv_obj_t **root);
	void (*update)(void *self, const struct gui_ctx *ctx, uint32_t changed);
	void (*deinit)(void *self);
};

lv_obj_t *widget_create(const struct widget_ops *ops, lv_obj_t *parent);
void *widget_self(lv_obj_t *root);

/* widgets/ */
extern const struct widget_ops statusbar_widget;
/* System monitor on the top layer, shown while CTX_SYSMON says so */
extern const struct widget_ops sysmon_widget;
/* symbol: LV_SYMBOL_* or NULL */
void statusbar_set_title(lv_obj_t *bar, const char *symbol, const char *title);
lv_obj_t *statusbar_create(lv_obj_t *parent, const char *symbol, const char *title);
/* widgets/quick.c: the quick menu (view_backend_ops quick_show, quick_shown) */
void quick_show(bool show);
bool quick_shown(void);
/* The screen under it was built again (screens_rebuild()): the menu stays,
 * its keys given back to that screen's new group when it goes (B12) */
void quick_keep(lv_group_t *under);
/* widgets/power.c: the power menu (view_backend_ops power_show, power_shown) */
void power_show(bool show);
bool power_shown(void);
/* widgets/lock.c: the lock screen (view_backend_ops lock_show) */
void lock_show(int presses);
/* widgets/dialog.c: text, Cancel and ok over scr; ok calls on_ok(ud) once it is
 * closed (Cancel or B: on_cancel(ud) of ui_confirm_ex(), if not NULL) */
void ui_confirm(lv_obj_t *scr, const char *text, const char *ok, void (*on_ok)(void *ud), void *ud);
void ui_confirm_ex(lv_obj_t *scr, const char *text, const char *ok, void (*on_ok)(void *ud),
		   void (*on_cancel)(void *ud), void *ud);
/* A dialog is up (home is not built again under it by the games' watch) */
bool ui_dialog_open(void);
/* widgets/battery.c: the battery as a frame with the percent inside */
lv_obj_t *battery_icon_create(lv_obj_t *parent);
void battery_icon_set(lv_obj_t *icon, int capacity, bool charging);

/* screens/ */
extern const struct widget_ops home_screen, settings_screen, input_test_screen, layers_screen,
	game_screen, wifi_screen, wifi_key_screen, usb_disk_screen, controls_screen, motion_screen,
	options_screen, library_screen, files_screen, tasks_screen, media_screen, battery_screen,
	bluetooth_screen, update_screen, install_screen, memcal_screen, web_screen;
/* A game screen is up: it says a low battery itself (screens/game.c) */
bool game_screen_battery(void);
/* NOTIFY_GAME_HEAL for the game's screen: enum game_heal_result, what was done */
void game_screen_healed(int result, const char *what);
/* home.c: the games' ini changed (FIFO "reload"): home or the library built
 * again with them if on screen (a scan there), else nothing (the next one scans) */
void home_games_changed(void);
/* NOTIFY_GAME_ENDED: the game in the layer has ended (closed, quit, crashed;
 * minimised too): home or the library built again, its tile as any other */
void home_game_ended(void);
/* The quick menu's "Close the game": the game minimised, home asks whether
 * to close it (on its tile, as X there); Cancel goes back to the game */
void home_close_game_ask(void);

/* widgets/console.c: what every screen shares (the grid: lvgl_view.h) */
/* A new screen: the background, the header with symbol and title, a line under it */
lv_obj_t *console_screen(const char *symbol, const char *title);
/* The header alone (the status bar: its ends near the edges, ui_edge()) */
lv_obj_t *console_header(lv_obj_t *screen, const char *symbol, const char *title);
/* A column in ui_body_area() */
lv_obj_t *screen_body(lv_obj_t *screen);
/* A line along the bottom with the buttons' hints at its right, "(B) Back  (A) OK" */
lv_obj_t *footer_create(lv_obj_t *screen);
/* Focused: a lighter box with the accent frame inside it (rows next to each
 * other need no room for it) */
void console_focus_box(lv_obj_t *o);
/* A row of a list: two cells high at least, a line under it, focus box */
lv_obj_t *console_row(lv_obj_t *parent);
/* What a row is (ARCHITECTURE.md "Сетка экранов", invariants 4, 5, 7): the
 * colour of its value, information as a caption, a row that cannot act now
 * grey all over (the focus still comes to it) */
enum ui_row_kind {
	UI_ROW_INFO,	/* information, not an item: grey, no line, no frame */
	UI_ROW_ACTION,	/* A does it here: a value of its own is information (grey) */
	UI_ROW_CHOICE,	/* A, Left or Right change its value: blue */
	UI_ROW_LINK,	/* A opens a screen: its value blue with UI_ARROW after it */
};
#define UI_ARROW "  " LV_SYMBOL_RIGHT
/* A gamepad (the settings' "Devices"): FontAwesome's U+F11B, put into the
 * UI fonts by tools/gen_font.py --icons; Montserrat alone has none */
#ifdef CONFIG_UI_FONT_CYRILLIC
#define UI_SYMBOL_GAMEPAD "\xEF\x84\x9B"
#else
#define UI_SYMBOL_GAMEPAD LV_SYMBOL_KEYBOARD
#endif
/* The sound (B1, one code for the settings and the quick menu): the volume
 * of the output heard now (-1: none to set), whether the output can be
 * chosen, what it is ("Auto: speaker", "Bluetooth: FreeBuds") */
int ui_audio_volume(const struct gui_ctx *c);
bool ui_audio_output_shown(const struct gui_ctx *c);
void ui_audio_output_text(const struct gui_ctx *c, char *buf, size_t size);
/* Invariant 10: the mark of a value changed from the default, before it */
#define UI_CHANGED LV_SYMBOL_BULLET " "
void ui_set_value(lv_obj_t *label, const char *text, bool changed);
lv_color_t ui_value_color(enum ui_row_kind kind);
/* A row's value on the name's line (a flex row): the rest of it, cut with
 * dots if longer (B12: a value never goes under the name, except
 * information that must be read whole) */
void ui_value_one_line(lv_obj_t *value);
void console_row_info(lv_obj_t *row);
void console_row_disabled(lv_obj_t *row, bool off);
/* A button as printed on the device: arrows, "A", "L1", "Select", "F1"; GP_NONE a dash */
const char *ui_button_name(enum gp_button b);
/* widgets/list.c: lists (ARCHITECTURE.md "Сетка экранов", invariants 1, 2).
 * ui_list(): obj's children are rows; it scrolls by whole rows (its window
 * inside its border, the paddings too; a row not seen whole is not drawn, one
 * seen whole is), the focus brings its row in whole (the first one to
 * focus the rows above it too, the last one those below), a thin
 * bar at its right while rows are out of it (in its right padding if there
 * is room, else just right of it: keep that free). ui_list_section(): a
 * child whose children are rows. ui_list_text(): a text that scrolls, only
 * the bar. ui_list_show(): obj (in a row) in whole now; ui_list_step(): a
 * row up (-1) or down (+1), for a list without focus (false: at its end).
 * ui_list_bar(): a list the screen draws itself, rows first.. of total,
 * shown of them, the bar beside track (screen coordinates). ui_list_exempt():
 * not a list (the library's tiles: the check leaves it alone).
 * ui_list_check(): BARE_APP_UI_CHECK=1, after a key: measures the lists */
void ui_list(lv_obj_t *obj);
void ui_list_section(lv_obj_t *obj);
void ui_list_text(lv_obj_t *obj);
void ui_list_show(lv_obj_t *list, lv_obj_t *obj);
bool ui_list_step(lv_obj_t *list, int dir);
void ui_list_bar(lv_obj_t *host, const lv_area_t *track, int first, int shown, int total);
void ui_list_exempt(lv_obj_t *obj);
void ui_list_init(lv_display_t *disp);
void ui_list_deinit(void);
void ui_list_check(void);
/* The bar's middle x pixels right of the list's right edge (the settings'
 * categories: on the line between the columns), not beside it */
void ui_list_bar_at(lv_obj_t *obj, int32_t x);
/* The hint line (invariant 11): one line at the body's bottom saying what
 * the focused row is for; body (the list over it) made shorter by it */
lv_obj_t *ui_hint_create(lv_obj_t *screen, lv_obj_t *body);
void ui_hint_set(lv_obj_t *hint, const char *text);
/* text (kept: tr()'s) on the hint line whenever row takes the focus */
void ui_hint_for(lv_obj_t *row, lv_obj_t *hint, const char *text);
/* Button, text pairs up to a NULL: a letter ("A") or symbols (arrows). Too
 * many for the screen's width: closer together, the longest texts cut */
void footer_set(lv_obj_t *footer, ...);
/* The screen's background: a dark vertical gradient */
void screen_console_style(lv_obj_t *screen);
