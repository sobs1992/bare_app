/*
 * A question over the screen: a dimmed backdrop, a box with the text and
 * two buttons, Cancel first (focused) and the one that does it. It has a
 * focus group of its own while it is up; B on a button cancels. Closing
 * gives the keys back to the group that had them.
 */
#include <stdlib.h>

#include "../widget.h"

#define DIALOG_W 20	/* cells */

struct dialog {
	lv_obj_t *backdrop;
	lv_group_t *group, *menu_group;
	void (*on_ok)(void *ud);
	void *ud;
};

static void dialog_close(struct dialog *d)
{
	port_input_set_group(d->menu_group);
	/* from an event of its own button: deleted after the event */
	lv_obj_delete_async(d->backdrop);	/* on_delete frees the rest */
}

static void on_delete(lv_event_t *e)
{
	struct dialog *d = lv_event_get_user_data(e);

	/* also when the screen is rebuilt under it: its new group is set by then */
	lv_group_delete(d->group);
	free(d);
}

static void on_cancel(lv_event_t *e)
{
	/* B: the dialog's, not also a step back out of the screen */
	if (lv_event_get_code(e) == LV_EVENT_CANCEL)
		port_input_take_back();
	dialog_close(lv_event_get_user_data(e));
}

static void on_ok(lv_event_t *e)
{
	struct dialog *d = lv_event_get_user_data(e);

	dialog_close(d);
	d->on_ok(d->ud);	/* d is freed later, by on_delete */
}

static void button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, struct dialog *d)
{
	lv_obj_t *btn = lv_button_create(parent), *label;

	lv_obj_set_size(btn, LV_PCT(100), 2 * ui_cell());
	ui_focus_style(btn);
	lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, d);
	lv_obj_add_event_cb(btn, on_cancel, LV_EVENT_CANCEL, d);	/* B */
	label = lv_label_create(btn);
	lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
	lv_label_set_text(label, text);
	lv_obj_center(label);
}

void ui_confirm(lv_obj_t *scr, const char *text, const char *ok, void (*on_ok_cb)(void *ud),
		void *ud)
{
	struct dialog *d = calloc(1, sizeof(*d));
	lv_obj_t *box, *label;

	if (!d)
		return;
	d->on_ok = on_ok_cb;
	d->ud = ud;
	d->menu_group = lv_group_get_default();
	d->group = lv_group_create();
	lv_group_set_wrap(d->group, true);
	lv_group_set_default(d->group);	/* the buttons join it */

	d->backdrop = lv_obj_create(scr);
	lv_obj_remove_style_all(d->backdrop);
	lv_obj_set_floating(d->backdrop, true);
	lv_obj_set_size(d->backdrop, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(d->backdrop, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(d->backdrop, LV_OPA_60, 0);
	lv_obj_add_event_cb(d->backdrop, on_delete, LV_EVENT_DELETE, d);

	box = lv_obj_create(d->backdrop);
	lv_obj_set_size(box, LV_MIN(DIALOG_W * ui_cell(), lv_obj_get_width(scr) - 2 * ui_margin()),
			LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_all(box, ui_cell(), 0);
	lv_obj_set_style_pad_row(box, ui_cell() / 2, 0);
	lv_obj_set_scrollable(box, false);
	lv_obj_center(box);
	label = lv_label_create(box);
	lv_obj_set_width(label, LV_PCT(100));
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
	lv_label_set_text(label, text);
	button(box, tr(S_CANCEL), on_cancel, d);
	button(box, ok, on_ok, d);

	lv_group_set_default(d->menu_group);
	port_input_set_group(d->group);
	lv_obj_add_state(lv_group_get_focused(d->group), LV_STATE_FOCUS_KEY);
}
