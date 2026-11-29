/* LVGL backend internals. Only files under gui/view/lvgl include LVGL. */
#pragma once

#include "lvgl.h"

#include "gui/ctx.h"
#include "gui/view/core/view.h"

struct hal_display;

#include "gui/view/core/i18n.h"

#ifdef CONFIG_UI_FONT_CYRILLIC
/* Noto Sans with Cyrillic (fonts/, tools/gen_font.py); icons fall back to Montserrat */
extern const lv_font_t ui_font_14, ui_font_20, ui_font_28;
/* the lock screen's clock: digits and ':' only, 112 px */
extern const lv_font_t ui_font_clock;
#endif
/* The two text sizes, by the screen's size (widgets/console.c) */
enum ui_text {
	UI_TEXT_SMALL, UI_TEXT_MID,
	UI_TEXT_COMPACT,	/* 14 px everywhere: dense panels (the system monitor) */
};
const lv_font_t *ui_font(enum ui_text size);
#define UI_FONT_SMALL ui_font(UI_TEXT_SMALL)
#define UI_FONT_MID   ui_font(UI_TEXT_MID)
#define UI_COLOR_DIM  lv_color_hex(0x8a8f98)
#define UI_COLOR_ON   lv_color_hex(0x2f8cff)
#define UI_COLOR_WARN lv_color_hex(0xff6a3d)
/* The console-like screens (home, settings) */
#define UI_COLOR_BG     lv_color_hex(0x15181e)	/* top of the background */
#define UI_COLOR_BG2    lv_color_hex(0x0d0f13)	/* bottom */
#define UI_COLOR_LINE   lv_color_hex(0x2a2f39)
#define UI_COLOR_ACCENT lv_color_hex(0x31c6ff)	/* focus frames, what is chosen */
/*
 * The grid of every screen (widgets/console.c): UI_ROWS square cells high,
 * the margins at the sides equal; the header and the footer two rows each.
 */
#define UI_ROWS 16
int32_t ui_cell(void);		/* side of a cell, pixels */
bool ui_big(void);		/* a big screen (the GO Ultra's): the bigger fonts, room for more lines */
int32_t ui_px(int32_t px);	/* a size of the 480x320 layout (cell 20) on this screen */
int32_t ui_margin(void);	/* left and right of the body */
int32_t ui_edge(void);		/* left and right of the header and the footer: near the edges */
int32_t ui_header_h(void);
int32_t footer_height(void);
void ui_body_area(lv_area_t *a);	/* between them, half a cell off each */
/* A list's row (console_row(): one line in the middle font) and a group's
 * caption, half of it (round 3's review: a list whose rows are whole half
 * rows scrolls by a row, a caption with its first row, nothing left empty
 * under the row stepped to). A row is even: 64 px on 854x480, 46 on 480x320 */
int32_t ui_row_h(void);
int32_t ui_caption_h(void);
/* A list's row that is a caption or information (not an item): it goes
 * with the row under it (console_row_info() and ui_group_create() call it) */
void ui_list_caption(lv_obj_t *row);
/* The cursor of a list the screen draws itself (ui_list_bar()): the check
 * measures its steps */
void ui_list_cursor(lv_obj_t *host, int cursor);
/* The check (BARE_APP_UI_CHECK): every list's state before a key, so that
 * its step is measured against it */
void ui_list_before_key(void);
/* An arrow pressed (dir +1 Down or Next, -1 Up or Prev; 0 any other key,
 * pressed): the lists' one rule for their ends (round 4). True when it was
 * taken: the focus on a list's last row to focus (first, going up) with
 * rows past it not seen whole, the window moved by one of them; the focus
 * stays, the key goes nowhere else */
bool ui_list_arrow(int dir);
/* X as an LVGL key (LV_EVENT_KEY on the focused object); beyond Unicode, so
 * nothing types it */
#define UI_LV_KEY_ALT 0x110000u
/* Y as one more (UI_KEY_ALT2) */
#define UI_LV_KEY_ALT2 0x110001u

/* lv_label_set_text() redraws the label even when the text is the same:
 * this sets it only when it differs */
void ui_set_text(lv_obj_t *label, const char *text);

/* port_display.c: LVGL display drawing into the HAL UI layer */
lv_display_t *port_display_init(struct hal_display *d);

/* port_input.c: UI keys -> LVGL keypad */
int port_input_init(void);
void port_input_deinit(void);
bool port_input_key(enum ui_key key, bool pressed, bool repeat);
void port_input_set_group(lv_group_t *g);
lv_group_t *port_input_group(void);	/* the one getting the keys now */
/* The objects of g move the focus themselves: they get LV_KEY_UP/DOWN as
 * LV_EVENT_KEY instead of the focus going to the previous/next (NULL: none) */
void port_input_set_2d(lv_group_t *g);
lv_group_t *port_input_2d(void);
/* From LV_EVENT_CANCEL (B) of an object: B is used, the screen stays */
void port_input_take_back(void);
/* The FIFO's "where": the screen and the focus in the log (info) */
void port_input_where(void);

/* screens.c: shows the screen named by CTX_NAV */
int screens_init(void);
void screens_deinit(void);
/* The screen shown built again (what it shows changed under it) */
void screens_rebuild(void);
int screens_shown(void);	/* enum screen_id, -1 none */

/* widgets/notify.c: the one notification (invariant 8): a plate under the
 * status bar, over games too. ui_note(): an icon and the application's
 * words (tone: the icon's colour; LV_SYMBOL_WARNING with UI_NOTE_WARN for
 * every error), never cut: one line, else two in the small font ("\n"
 * breaks there). ui_note_ex(): with somebody else's name (a network, a
 * device, a file, a path; NULL none) where text says "%s" (its only %),
 * else on a line under it: the name alone is shortened, in its middle, if
 * all does not fit; for ms (0: the usual time). ui_note_drop(): that
 * message taken back (shown or waiting). ui_note_keyboard(): the on-screen
 * keyboard opened or closed: messages wait while it is open.
 * ui_note_volume(): the volume of an output (the same plate changed while
 * it shows); ui_note_hold(): a key held, the bar fills in ms (0: let go) */
enum ui_note_tone { UI_NOTE_INFO, UI_NOTE_OK, UI_NOTE_WARN };
void ui_note(const char *symbol, enum ui_note_tone tone, const char *text);
void ui_note_ex(const char *symbol, enum ui_note_tone tone, const char *text, const char *name, int ms);
void ui_note_drop(const char *text, const char *name);
void ui_note_keyboard(bool open);
void ui_note_volume(int percent, enum audio_sink sink);
void ui_note_hold(const char *symbol, const char *text, int ms);
void ui_note_deinit(void);
/* LV_SYMBOL_MUTE / VOLUME_MID / VOLUME_MAX for a level */
const char *ui_volume_symbol(int percent);
/* Status icons: a symbol's label exactly as wide as its glyph (ui_icon_w),
 * so the gaps between icons are the row's own. The volume is drawn as the
 * desktop's (GNOME Yaru): a loudspeaker and two arcs lit by the level, dim
 * otherwise; muted all dim and crossed by a slash with a gap around it. As
 * wide at every level: nothing moves when it changes */
int32_t ui_icon_w(const lv_font_t *font, const char *symbol);
lv_obj_t *ui_icon_create(lv_obj_t *parent, const lv_font_t *font, const char *symbol);
/* The icons before texts (menus, lists, titles) on one grid: each in a
 * slot as wide as the widest symbol of the font (1.25 em), centred in it,
 * the text ui_icon_gap() after it, so the texts of rows start at one x
 * whatever their icons. ui_icon_slot_create(): the slot (a label, NULL
 * symbol: empty); ui_icon_line_create(): a row of a slot and a label,
 * the label in *text (the row as wide as its content) */
int32_t ui_icon_slot_w(const lv_font_t *font);
int32_t ui_icon_gap(void);
lv_obj_t *ui_icon_slot_create(lv_obj_t *parent, const lv_font_t *font, const char *symbol);
lv_obj_t *ui_icon_line_create(lv_obj_t *parent, const lv_font_t *font, const char *symbol,
			      const char *str, lv_obj_t **text);
lv_obj_t *ui_volume_icon_create(lv_obj_t *parent, const lv_font_t *font);
void ui_volume_icon_set(lv_obj_t *icon, int percent);
/* A network's signal in 4 steps (ui_wifi_bars(): 1..4 of a percent), as
 * wide as the icon slot, the steps lit in the label colour, the rest dim */
int ui_wifi_bars(int signal);
lv_obj_t *ui_wifi_icon_create(lv_obj_t *parent, const lv_font_t *font);
void ui_wifi_icon_set(lv_obj_t *icon, int bars);
/* How far a focus frame reaches out of its object: keep that much free */
struct ui_frame {
	int32_t hor, ver;
};
/* Clear keypad focus frame; the default theme's outline is hard to see.
 * Around a slider it leaves room for the knob. */
struct ui_frame ui_focus_style(lv_obj_t *obj);
