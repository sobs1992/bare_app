/*
 * The power menu, as a console's: holding the power key (view_input.c) or
 * home's power button shows it over everything, also over a game
 * (view_input.c gives it the buttons while it is shown, the game gets
 * none). A box in the middle of a dimmed screen, no title (round 2's R2),
 * a row each, its own icon each:
 *
 *   Cancel     the focus is here at first: nothing done
 *   Lock       the lock screen now (the one after the screen went dark)
 *   Sleep      what a short press of the power key does (where the
 *              platform can sleep)
 *   Restart    the platform's reboot
 *   Turn off   the platform's poweroff
 *   Quit       a PC's, without reboot and poweroff: the application ends
 *
 * A choice the platform has not got is left out. Up and Down go along
 * them (its own focus group, round), A picks one, B or the power key
 * close it ("B Close, A Choose"). It goes by itself when the screen changes
 * (screens.c): what had the keys before gets them back.
 */
#include <stdlib.h>

#include "../widget.h"
#include "core/log.h"
#include "hal/platform.h"

#define BOX_CELLS 18	/* the box's width */
/* the choices' icons, one above the other */
#define ICON_X (ui_cell() / 2)

enum choice { P_CANCEL, P_LOCK, P_SLEEP, P_RESTART, P_OFF, P_QUIT, P_COUNT };

struct power {
	lv_obj_t *root;
	lv_group_t *group, *prev_group;
};

static lv_obj_t *power_root;	/* shown */
static struct power *power_cur;

/* From its own button's event: deleted after the event, the keys given
 * back now */
static void close_from_event(void)
{
	if (!power_root)
		return;
	if (port_input_group() == power_cur->group)
		port_input_set_group(power_cur->prev_group);
	lv_obj_delete_async(power_root);	/* power_deinit() frees the rest */
	power_root = NULL;
}

static void on_click(lv_event_t *e)
{
	enum choice c = (enum choice)(intptr_t)lv_event_get_user_data(e);

	LOGI("power", "menu: %s", c == P_CANCEL ? "cancel" : c == P_LOCK ? "lock" : c == P_SLEEP ? "sleep"
		 : c == P_RESTART ? "restart" : c == P_OFF ? "turn off" : "quit");
	close_from_event();
	/* the games card with the computer: not asleep, off or restarted under
	 * it (a copy on the computer cut short); said, nothing done (round 2's
	 * review of run 1). Quitting (the PC) takes it back first itself */
	if ((c == P_SLEEP || c == P_RESTART || c == P_OFF) && view_card_away()) {
		LOGI("power", "refused: the games card is with the computer");
		ui_note(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(S_POWER_CARD_AWAY));
		return;
	}
	/* nor while a game's folder is deleted (the coordinator's answer to
	 * round 2's review of run 2; holding the power key as before) */
#if defined(CONFIG_SCREEN_FILES) && defined(CONFIG_SCREEN_SETTINGS)
	if ((c == P_SLEEP || c == P_RESTART || c == P_OFF) && options_game_deleting()) {
		LOGI("power", "refused: a game is deleted");
		ui_note(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(S_POWER_DELETING));
		return;
	}
#endif
	switch (c) {
	case P_LOCK:
		view_lock();
		break;
	case P_SLEEP:
		view_power_sleep();
		break;
	case P_RESTART:
		view_power_off(true);
		break;
	case P_OFF:
	case P_QUIT:
		view_power_off(false);
		break;
	default:
		break;
	}
}

/* A choice: a box as the rows of the lists have it (no theme button: its
 * shadow and its colour fading after the focus left it), the focus frame
 * the only mark of the one chosen */
static lv_obj_t *choice_new(struct power *p, lv_obj_t *parent, enum choice c, const char *symbol,
			    enum str_id text)
{
	lv_obj_t *btn = lv_obj_create(parent), *label;

	lv_obj_remove_style_all(btn);
	/* a small grid (the Go Advance's five rows): lower rows, the status bar
	 * stays clear (round 2's review of run 1) */
	lv_obj_set_size(btn, LV_PCT(100), ui_big() ? 2 * ui_cell() : 3 * ui_cell() / 2);
	lv_obj_set_scrollable(btn, false);
	lv_obj_set_style_bg_color(btn, UI_COLOR_LINE, 0);
	lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
	console_focus_box(btn);
	lv_obj_set_style_radius(btn, ui_px(8), 0);
	lv_obj_add_event_cb(btn, on_click, LV_EVENT_CLICKED, (void *)(intptr_t)c);
	LOGD("power", "menu row: %s", tr(text));
	label = ui_icon_line_create(btn, UI_FONT_MID, symbol, tr(text), NULL);
	lv_obj_align(label, LV_ALIGN_LEFT_MID, ICON_X, 0);
	lv_group_add_obj(p->group, btn);
	return btn;
}

static void *power_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct power *p = calloc(1, sizeof(*p));
	const struct platform *pf = view_platform();
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	lv_obj_t *back, *box, *hint, *cancel;

	if (!p)
		return NULL;
	p->prev_group = port_input_group();
	p->group = lv_group_create();
	lv_group_set_wrap(p->group, true);

	back = lv_obj_create(parent);
	lv_obj_remove_style_all(back);
	lv_obj_set_size(back, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(back, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(back, LV_OPA_60, 0);
	lv_obj_set_scrollable(back, false);

	box = lv_obj_create(back);
	lv_obj_set_size(box, LV_MIN(BOX_CELLS * ui_cell(), w - 2 * ui_margin()), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_color(box, UI_COLOR_BG, 0);
	lv_obj_set_style_bg_grad_color(box, UI_COLOR_BG2, 0);
	lv_obj_set_style_bg_grad_dir(box, LV_GRAD_DIR_VER, 0);
	lv_obj_set_style_border_color(box, UI_COLOR_LINE, 0);
	lv_obj_set_style_border_width(box, 1, 0);
	lv_obj_set_style_radius(box, ui_px(10), 0);
	lv_obj_set_style_text_color(box, lv_color_white(), 0);
	lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_all(box, ui_big() ? ui_cell() : ui_cell() / 2, 0);
	lv_obj_set_style_pad_row(box, ui_big() ? ui_cell() / 2 : ui_cell() / 4, 0);
	lv_obj_set_scrollable(box, false);
	lv_obj_center(box);

	cancel = choice_new(p, box, P_CANCEL, LV_SYMBOL_CLOSE, S_CANCEL);
	if (view_can_lock())
		choice_new(p, box, P_LOCK, UI_SYMBOL_LOCK, S_POWER_LOCK);
	/* sleep is a short press of the power key: there with a suspend command
	 * (the screen goes dark anyway) */
	if (pf && pf->suspend)
		choice_new(p, box, P_SLEEP, UI_SYMBOL_MOON, S_POWER_SLEEP);
	if (pf && pf->reboot)
		choice_new(p, box, P_RESTART, LV_SYMBOL_REFRESH, S_POWER_RESTART);
	if (pf && pf->poweroff)
		choice_new(p, box, P_OFF, LV_SYMBOL_POWER, S_POWER_OFF);
	else
		choice_new(p, box, P_QUIT, UI_SYMBOL_QUIT, S_QUIT);

	/* the hints as the footers have them, at the right */
	hint = lv_obj_create(box);
	lv_obj_remove_style_all(hint);
	lv_obj_set_size(hint, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(hint, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(hint, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	footer_set(hint, "B", tr(S_CLOSE), "A", tr(S_POWER_PICK), NULL);

	port_input_set_group(p->group);
	lv_group_focus_obj(cancel);	/* nothing done by A at once */
	lv_obj_add_state(cancel, LV_STATE_FOCUS_KEY);
	p->root = back;
	power_cur = p;
	*root = back;
	return p;
}

static void power_deinit(void *self)
{
	struct power *p = self;

	/* LVGL deletes the buttons after this: none may take the focus then */
	lv_group_remove_all_objs(p->group);
	if (port_input_group() == p->group)	/* not given back yet */
		port_input_set_group(p->prev_group);
	lv_group_delete(p->group);
	if (power_root == p->root)
		power_root = NULL;	/* one at a time */
	if (power_cur == p)
		power_cur = NULL;
	free(p);
}

static const struct widget_ops power_widget = {
	.name = "power",
	.deps = 0,
	.init = power_init,
	.deinit = power_deinit,
};

void power_show(bool show)
{
	if (show && !power_root) {
		quick_show(false);	/* one menu at a time */
		power_root = widget_create(&power_widget, lv_layer_top());
	} else if (!show && power_root) {
		lv_obj_delete(power_root);	/* power_deinit() clears it */
	}
}

bool power_shown(void)
{
	return power_root != NULL;
}
