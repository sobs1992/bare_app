/*
 * The power menu, as a console's "Power options": holding the power key
 * (view_input.c) or home's power button shows it over everything, also
 * over a game (view_input.c gives it the buttons while it is shown, the
 * game gets none). A box in the middle of a dimmed screen:
 *
 *   Sleep      what a short press of the power key does (the lock screen
 *              when it wakes up)
 *   Restart    the platform's reboot
 *   Turn off   the platform's poweroff (a PC without one: Quit)
 *
 * A choice the platform has not got is left out. Up and Down go along
 * them (its own focus group, round), A picks one, B or the power key
 * close it. It goes by itself when the screen changes (screens.c): what
 * had the keys before gets them back.
 */
#include <stdlib.h>

#include "../widget.h"
#include "hal/platform.h"

#define BOX_CELLS 18	/* the box's width */
/* the icons of the title and the choices, one above the other */
#define ICON_X (ui_cell() / 2)

enum choice { P_SLEEP, P_RESTART, P_OFF, P_COUNT };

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

	close_from_event();
	switch (c) {
	case P_SLEEP:
		view_power_sleep();
		break;
	case P_RESTART:
		view_power_off(true);
		break;
	case P_OFF:
		view_power_off(false);
		break;
	default:
		break;
	}
}

/* A choice: a box as the rows of the lists have it (no theme button: its
 * shadow and its colour fading after the focus left it), the focus frame
 * the only mark of the one chosen */
static void choice_new(struct power *p, lv_obj_t *parent, enum choice c, const char *symbol,
		       enum str_id text)
{
	lv_obj_t *btn = lv_obj_create(parent), *label;

	lv_obj_remove_style_all(btn);
	lv_obj_set_size(btn, LV_PCT(100), 2 * ui_cell());
	lv_obj_set_scrollable(btn, false);
	lv_obj_set_style_bg_color(btn, UI_COLOR_LINE, 0);
	lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
	console_focus_box(btn);
	lv_obj_set_style_radius(btn, ui_px(8), 0);
	lv_obj_add_event_cb(btn, on_click, LV_EVENT_CLICKED, (void *)(intptr_t)c);
	label = ui_icon_line_create(btn, UI_FONT_MID, symbol, tr(text), NULL);
	lv_obj_align(label, LV_ALIGN_LEFT_MID, ICON_X, 0);
	lv_group_add_obj(p->group, btn);
}

static void *power_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct power *p = calloc(1, sizeof(*p));
	const struct platform *pf = view_platform();
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	lv_obj_t *back, *box, *title, *hint;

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
	lv_obj_set_style_pad_all(box, ui_cell(), 0);
	lv_obj_set_style_pad_row(box, ui_cell() / 2, 0);
	lv_obj_set_scrollable(box, false);
	lv_obj_center(box);

	title = ui_icon_line_create(box, UI_FONT_MID, LV_SYMBOL_POWER, tr(S_POWER_MENU), NULL);
	lv_obj_set_style_margin_left(title, ICON_X, 0);

	/* sleep is a short press of the power key: there with a suspend command
	 * (the screen goes dark anyway) */
	if (pf && pf->suspend)
		choice_new(p, box, P_SLEEP, LV_SYMBOL_EYE_CLOSE, S_POWER_SLEEP);
	if (pf && pf->reboot)
		choice_new(p, box, P_RESTART, LV_SYMBOL_REFRESH, S_POWER_RESTART);
	choice_new(p, box, P_OFF, LV_SYMBOL_POWER, pf && pf->poweroff ? S_POWER_OFF : S_QUIT);

	/* the hints as the footers have them, at the right */
	hint = lv_obj_create(box);
	lv_obj_remove_style_all(hint);
	lv_obj_set_size(hint, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(hint, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(hint, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	footer_set(hint, "B", tr(S_CLOSE), "A", tr(S_POWER_PICK), NULL);

	port_input_set_group(p->group);
	lv_obj_add_state(lv_group_get_focused(p->group), LV_STATE_FOCUS_KEY);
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
