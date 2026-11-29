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
/* The same, *owner its handle until it goes (NULL then); ui_dialog_cancel():
 * taken away as Cancel would */
struct dialog;
void ui_confirm_owned(lv_obj_t *scr, const char *text, const char *ok, void (*on_ok)(void *ud),
		      void (*on_cancel)(void *ud), void *ud, struct dialog **owner);
void ui_dialog_cancel(struct dialog *d);
/* A question in other words: no (focused; B; NULL "Cancel"), yes (NULL:
 * no alone, e.g. "Cancel" while a code is typed elsewhere), code: a line in
 * the accent colour under the text (a PIN), NULL none; ui_dialog_text():
 * its text and code changed in place. ui_info(): a text and OK (a long
 * explanation is not a notification: B-2's review 3) */
void ui_ask_owned(lv_obj_t *scr, const char *text, const char *code, const char *no, const char *yes,
		  void (*on_yes)(void *ud), void (*on_no)(void *ud), void *ud, struct dialog **owner);
void ui_dialog_text(struct dialog *d, const char *text, const char *code);
/* The owner goes first (its screen's deinit): the dialog calls nothing of it */
void ui_dialog_forget(struct dialog *d);
void ui_info(lv_obj_t *scr, const char *text);
/* widgets/close_ask.c: the one question about closing the running game
 * (invariant 13, B-1's review): about the run it is asked for
 * (view_game_run_id()), gone with it (ui_close_game_ended()). ui_close_game():
 * "Close the game?" over scr; from_game: Cancel goes back to it; done(ud)
 * whenever the question goes (answered or taken away). ui_close_and_start():
 * "close it and start picked?". ui_close_game_later(): asked over the next
 * screen shown (the quick menu over a game: the game minimised first) */
void ui_close_game(lv_obj_t *scr, bool from_game, void (*done)(void *ud), void *ud);
void ui_close_and_start(lv_obj_t *scr, const char *picked, void (*start)(void *ud), void *ud);
void ui_close_and_start_text(lv_obj_t *scr, const char *text, void (*start)(void *ud), void *ud);
void ui_close_game_later(void);
void ui_close_game_screen(lv_obj_t *scr);
void ui_close_game_ended(void);
/* A dialog is up (home is not built again under it by the games' watch) */
bool ui_dialog_open(void);
/* Its question's first line, "" none (the FIFO's "where": a tool checks what
 * it is asked before it answers) */
const char *ui_dialog_asking(void);
/* widgets/battery.c: the battery as a frame with the percent inside */
lv_obj_t *battery_icon_create(lv_obj_t *parent);
void battery_icon_set(lv_obj_t *icon, int capacity, bool charging);

/* screens/ */
extern const struct widget_ops home_screen, settings_screen, input_test_screen, layers_screen,
	game_screen, wifi_screen, wifi_key_screen, usb_disk_screen, controls_screen, motion_screen,
	options_screen, library_screen, files_screen, tasks_screen, media_screen, battery_screen,
	bluetooth_screen, update_screen, install_screen, memcal_screen, web_screen;
/* NOTIFY_WIFI_WRONG_KEY: the Wi-Fi screen, if up, says it in the network's row */
void wifi_screen_wrong_key(void);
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

/* widgets/keyboard.c: the one on-screen keyboard (invariant 9). The owner
 * gives it its gamepad input (ui_kb_input(): true if used); done(ud, text)
 * on F1, Start or the done key (the owner closes it if it takes the text),
 * cancel(ud) on B. ui_kb_open(): a panel over the whole screen with the
 * header (symbol, title), the field, the keys, the footer; ui_kb_open_for():
 * the keys and the footer at the bottom for a text of the owner's (the
 * editor's, multiline: the done key makes a new line), ui_kb_height() high.
 * secret: the text not in the log (a Wi-Fi key) */
struct ui_kb_cfg {
	const char *symbol, *title, *placeholder, *text;
	const char *done_text, *cancel_text;	/* the footer's, NULL: OK, Cancel */
	int max_len;
	bool multiline, secret;
	void (*done)(void *ud, const char *text);
	void (*cancel)(void *ud);
	void *ud;
};
struct ui_kb;
struct ui_kb *ui_kb_open(lv_obj_t *scr, const struct ui_kb_cfg *cfg);
struct ui_kb *ui_kb_open_for(lv_obj_t *scr, lv_obj_t *ta, const struct ui_kb_cfg *cfg);
bool ui_kb_input(struct ui_kb *kb, const struct gp_event *ev);
lv_obj_t *ui_kb_textarea(struct ui_kb *kb);
void ui_kb_close(struct ui_kb *kb);
/* A text refused (done() did not take it): why, under the field */
void ui_kb_error(struct ui_kb *kb, const char *text);
/* its objects deleted with the screen already (a widget's deinit) */
void ui_kb_forget(struct ui_kb *kb);
int32_t ui_kb_height(void);
int32_t ui_kb_row_h(void);
int32_t ui_kb_keys_h(void);
#define UI_KB_ROW_CELLS 1.75f	/* a row of keys at most this many cells high */

/* The FIFO's "where" (port_input_where()): a screen that moves its own
 * cursor (the file manager's panels, its menu) says what it is on; NULL
 * none (the group's focus is said) */
void ui_where_set(const char *(*fn)(void));
const char *ui_where_text(void);

/* screens/options.c: "1.2 GB" in the language's units; the next options
 * screen opened in its data mode (the settings' list of games: the game's
 * data and deleting it, no controls or frame limit) */
void ui_size_text(char *buf, size_t size, uint64_t n);
void options_open_data(void);
/* ms since a game was deleted on it last (UINT32_MAX never): the list
 * back under it drops the presses of a burst meant for the question */
uint32_t options_since_delete(void);
/* A game's folder is deleted now (the options' delete) */
bool options_game_deleting(void);

/* widgets/padmap.c: the device drawn (B7) for the controls: its buttons
 * (GP_BIT), sticks; no labels (round 3: the controls' caption under it
 * says what the control in focus does). A control: a gp_button,
 * UI_PADMAP_LSTICK, UI_PADMAP_RSTICK, UI_PADMAP_DPAD; ui_padmap_focus() lights
 * it (-1 none).
 * ui_padmap_height_for(): the drawing's height at a width */
#define UI_PADMAP_LSTICK GP_COUNT
#define UI_PADMAP_RSTICK (GP_COUNT + 1)
#define UI_PADMAP_DPAD (GP_COUNT + 2)	/* the whole D-pad (one action for it) */
lv_obj_t *ui_padmap_create(lv_obj_t *parent, uint32_t buttons, bool left_stick, bool right_stick);
void ui_padmap_focus(lv_obj_t *pm, int ctl);
int32_t ui_padmap_height_for(lv_obj_t *pm, int32_t width);
/* Whether control ctl is drawn (on a pad: one of its buttons presses it);
 * whether the drawing is an external pad's */
bool ui_padmap_shows(lv_obj_t *pm, int ctl);
bool ui_padmap_is_pad(lv_obj_t *pm);

/* widgets/covers.c: covers made for a tile once (B9): size x size, round
 * corners of radius, made again when the file changes (B-2's review 15).
 * ui_cover_make(): decodes and scales one now (false: no room); ui_cover_get():
 * the picture, NULL not made (or not decoded); ui_cover_known(): made or
 * tried; ui_covers_screen(): a screen of tiles is built (what it takes stays) */
bool ui_cover_make(const char *path, int32_t size, int32_t radius);
const lv_image_dsc_t *ui_cover_get(const char *path, int32_t size, int32_t radius);
bool ui_cover_known(const char *path, int32_t size, int32_t radius);
void ui_covers_screen(void);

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
/* the same way (B-2): headphones U+F025, a lock U+F023, a pointer U+F245,
 * a phone U+F10B, a laptop U+F109 */
#define UI_SYMBOL_HEADPHONES "\xEF\x80\xA5"
#define UI_SYMBOL_LOCK "\xEF\x80\xA3"
#define UI_SYMBOL_POINTER "\xEF\x89\x85"
#define UI_SYMBOL_PHONE "\xEF\x84\x8B"
#define UI_SYMBOL_LAPTOP "\xEF\x84\x89"
/* the power menu's (round 2's R2): a moon U+F186 (sleep), out U+F08B (quit) */
#define UI_SYMBOL_MOON "\xEF\x86\x86"
#define UI_SYMBOL_QUIT "\xEF\x82\x8B"
#else
#define UI_SYMBOL_GAMEPAD LV_SYMBOL_KEYBOARD
#define UI_SYMBOL_HEADPHONES LV_SYMBOL_AUDIO
#define UI_SYMBOL_LOCK LV_SYMBOL_EYE_CLOSE
#define UI_SYMBOL_POINTER LV_SYMBOL_GPS
#define UI_SYMBOL_PHONE LV_SYMBOL_CALL
#define UI_SYMBOL_LAPTOP LV_SYMBOL_DRIVE
#define UI_SYMBOL_MOON LV_SYMBOL_EYE_CLOSE
#define UI_SYMBOL_QUIT LV_SYMBOL_NEW_LINE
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
/* A slider on the row's line, between its name and value (the value given,
 * already on the row): the row one line high as every other (round 3) */
lv_obj_t *ui_row_slider(lv_obj_t *row, lv_obj_t *value);
/* B4: Wi-Fi's and Bluetooth's state in words (settings, quick menu, their
 * screens): "Off", the network, "Connecting…"; "On", the device (its kind's
 * icon before its name), "connected: 2" */
void ui_wifi_state(const struct gui_ctx *c, char *buf, size_t size);
void ui_bt_state(const struct gui_ctx *c, char *buf, size_t size);
const char *ui_bt_kind_symbol(enum bt_kind k);
/* A group's caption in a list (a spinner after it, hidden), the empty
 * list's words in the middle of the body under its first row */
lv_obj_t *ui_group_create(lv_obj_t *list, lv_obj_t **text, lv_obj_t **spinner);
/* A small spinner, hidden, h high (the group's; the switch row's when the
 * group it would follow has no rows to show: B-2's review 11) */
lv_obj_t *ui_spinner_create(lv_obj_t *parent, int32_t h);
lv_obj_t *ui_empty_create(lv_obj_t *screen, lv_obj_t **title, lv_obj_t **detail);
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
/* obj draws texts of its own (an event of drawing): fn gives each of them
 * to the check (BARE_APP_UI_CHECK), its room and font, wrapped or one line */
void ui_list_texts(lv_obj_t *obj, void (*fn)(lv_obj_t *obj, void (*each)(lv_obj_t *obj, const lv_area_t *room,
									  const char *text, const lv_font_t *font,
									  bool wrap)));
/* A row shows an entity (a network, a device, an entry, a file, a copy) and
 * A does what it does to the entity the row in focus showed when A went
 * down, wherever that row is when A is let go (the focus follows its entity
 * when a list changes under a held A; LVGL then sends CLICKED to the row
 * focused now). ui_press_down() (LV_EVENT_PRESSED): A went down on row
 * showing key (a text naming the entity, "" or NULL none); ui_press_up()
 * (LV_EVENT_CLICKED): A let go on row showing key: true if the same entity
 * (then done, wherever its row went), false if another or none (nothing
 * done); either way forgotten. tag: the log's. */
#define UI_PRESS_KEY_MAX 320
struct ui_press {
	char key[UI_PRESS_KEY_MAX];
	lv_obj_t *row;		/* only compared: it may be gone */
	bool down;
};
void ui_press_down(struct ui_press *p, lv_obj_t *row, const char *key);
bool ui_press_up(struct ui_press *p, lv_obj_t *row, const char *key, const char *tag);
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
