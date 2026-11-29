/*
 * A question over the screen: a dimmed backdrop, a box with the text and
 * two buttons, Cancel first (focused) and the one that does it, and at the
 * bottom the dialog's own footer (B Cancel, A OK: the hints of what is in
 * front, not of the screen under it; B12; a box of one button: B closes
 * it as A does, its footer says both, "B Close, A OK" for ui_info()). The
 * buttons look and take the focus as the rows of a list do (invariant 12:
 * one look of the focus, the accent frame, no ring of the theme, no fill of
 * their own). It has a focus group of its own while it is up; B on a
 * button cancels. Closing gives the keys back to the group that had them,
 * then calls what the answer does (on_cancel may be NULL).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"

#define DIALOG_W 20	/* cells */

struct dialog {
	lv_obj_t *backdrop, *text, *code;
	lv_group_t *group, *menu_group;
	void (*on_ok)(void *ud);
	void (*on_cancel)(void *ud);
	void *ud;
	bool answered;
	struct dialog **owner;	/* NULLed when it goes (ui_confirm_owned()) */
};

static int open_dialogs;	/* ui_dialog_open() */
#define ASKING_MAX 120
static char asking[ASKING_MAX + 1];	/* the last question's first line (the FIFO's "where") */

bool ui_dialog_open(void)
{
	return open_dialogs > 0;
}

const char *ui_dialog_asking(void)
{
	return open_dialogs > 0 ? asking : "";
}

static void dialog_close(struct dialog *d)
{
	d->answered = true;
	port_input_set_group(d->menu_group);
	/* from an event of its own button: deleted after the event */
	lv_obj_delete_async(d->backdrop);	/* on_delete frees the rest */
}

static void on_delete(lv_event_t *e)
{
	struct dialog *d = lv_event_get_user_data(e);

	/* also when the screen is rebuilt under it: its new group is set by then */
	if (d->owner && *d->owner == d)
		*d->owner = NULL;
	lv_group_delete(d->group);
	open_dialogs--;
	free(d);
}

static void on_cancel(lv_event_t *e)
{
	struct dialog *d = lv_event_get_user_data(e);

	if (d->answered)
		return;
	/* B: the dialog's, not also a step back out of the screen */
	if (lv_event_get_code(e) == LV_EVENT_CANCEL)
		port_input_take_back();
	dialog_close(d);
	if (d->on_cancel)
		d->on_cancel(d->ud);	/* d is freed later, by on_delete */
}

static void on_ok(lv_event_t *e)
{
	struct dialog *d = lv_event_get_user_data(e);

	if (d->answered)
		return;
	dialog_close(d);
	if (d->on_ok)
		d->on_ok(d->ud);	/* d is freed later, by on_delete */
}

static void info_ok(void *ud);

static void button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, struct dialog *d)
{
	lv_obj_t *btn = lv_obj_create(parent), *label;

	/* a row of a list: the same frame when focused (console_focus_box) */
	lv_obj_remove_style_all(btn);
	lv_obj_set_size(btn, LV_PCT(100), 2 * ui_cell());
	lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(btn, UI_COLOR_LINE, 0);
	lv_obj_set_scrollable(btn, false);
	console_focus_box(btn);
	lv_group_add_obj(d->group, btn);
	lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, d);
	lv_obj_add_event_cb(btn, on_cancel, LV_EVENT_CANCEL, d);	/* B */
	label = lv_label_create(btn);
	lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
	lv_label_set_text(label, text);
	lv_obj_center(label);
}

/* no: the first button's (focused; B), NULL "Cancel"; ok NULL: that one
 * alone. code: a line in the accent's middle font under the text (a PIN to
 * read), NULL none */
static struct dialog *confirm(lv_obj_t *scr, const char *text, const char *code, const char *no, const char *ok,
			      void (*on_ok_cb)(void *ud), void (*on_cancel_cb)(void *ud), void *ud)
{
	struct dialog *d = calloc(1, sizeof(*d));
	int32_t w = lv_obj_get_width(scr), h = lv_obj_get_height(scr);
	lv_obj_t *box, *label, *strip, *footer;

	if (!d)
		return NULL;
	/* tests: the question asked (its first line) */
	LOGD("dialog", "%.*s / %s", (int)strcspn(text, "\n"), text, ok ? ok : no ? no : tr(S_CANCEL));
	{
		/* its first line, at most ASKING_MAX bytes (the log's line holds it
		 * whole), cut between two letters, never inside one (UTF-8) */
		size_t n = strcspn(text, "\n");

		if (n > ASKING_MAX) {
			n = ASKING_MAX;
			while (n > 0 && ((unsigned char)text[n] & 0xc0) == 0x80)
				n--;
		}
		snprintf(asking, sizeof(asking), "%.*s", (int)n, text);
	}
	open_dialogs++;
	d->on_ok = on_ok_cb;
	d->on_cancel = on_cancel_cb;
	d->ud = ud;
	d->menu_group = port_input_group();
	d->group = lv_group_create();
	lv_group_set_wrap(d->group, true);

	d->backdrop = lv_obj_create(scr);
	lv_obj_remove_style_all(d->backdrop);
	lv_obj_set_floating(d->backdrop, true);
	lv_obj_set_size(d->backdrop, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(d->backdrop, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(d->backdrop, LV_OPA_60, 0);
	lv_obj_set_scrollable(d->backdrop, false);
	lv_obj_add_event_cb(d->backdrop, on_delete, LV_EVENT_DELETE, d);

	box = lv_obj_create(d->backdrop);
	lv_obj_remove_style_all(box);
	lv_obj_set_size(box, LV_MIN(DIALOG_W * ui_cell(), w - 2 * ui_margin()), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(box, UI_COLOR_BG, 0);
	lv_obj_set_style_border_width(box, 1, 0);
	lv_obj_set_style_border_color(box, UI_COLOR_LINE, 0);
	lv_obj_set_style_radius(box, ui_px(8), 0);
	lv_obj_set_style_text_color(box, lv_color_white(), 0);
	lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_all(box, ui_cell(), 0);
	lv_obj_set_style_pad_row(box, ui_cell() / 2, 0);
	lv_obj_set_scrollable(box, false);
	/* in the middle of the body: between the header and the footer */
	lv_obj_align(box, LV_ALIGN_CENTER, 0, 0);
	label = lv_label_create(box);
	lv_obj_set_width(label, LV_PCT(100));
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_font(label, UI_FONT_SMALL, 0);
	lv_label_set_text(label, text);
	d->text = label;
	d->code = lv_label_create(box);
	lv_obj_set_width(d->code, LV_PCT(100));
	lv_obj_set_style_text_font(d->code, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(d->code, UI_COLOR_ACCENT, 0);
	lv_obj_set_style_text_align(d->code, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_letter_space(d->code, ui_px(4), 0);
	lv_label_set_text(d->code, code ? code : "");
	lv_obj_set_hidden(d->code, !code);
	button(box, no ? no : tr(S_CANCEL), on_cancel, d);
	if (ok)
		button(box, ok, on_ok, d);

	/* the dialog's footer over the screen's, on the screen's colour */
	strip = lv_obj_create(d->backdrop);
	lv_obj_remove_style_all(strip);
	lv_obj_set_size(strip, w, footer_height());
	lv_obj_set_pos(strip, 0, h - footer_height());
	lv_obj_set_style_bg_opa(strip, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(strip, UI_COLOR_BG2, 0);
	footer = footer_create(d->backdrop);
	lv_obj_set_style_text_color(footer, lv_color_white(), 0);
	if (ok)
		footer_set(footer, "B", no ? no : tr(S_CANCEL), "A", tr(S_OK), NULL);
	else	/* the one button: A on it, B too (a box of information: B closes it) */
		footer_set(footer, "B", on_ok_cb == info_ok ? tr(S_CLOSE) : no ? no : tr(S_CANCEL), "A",
			   no ? no : tr(S_CANCEL), NULL);

	port_input_set_group(d->group);
	lv_group_focus_obj(lv_group_get_obj_by_index(d->group, 0));	/* Cancel */
	lv_obj_add_state(lv_group_get_focused(d->group), LV_STATE_FOCUS_KEY);
	return d;
}

void ui_confirm_ex(lv_obj_t *scr, const char *text, const char *ok, void (*on_ok_cb)(void *ud),
		   void (*on_cancel_cb)(void *ud), void *ud)
{
	confirm(scr, text, NULL, NULL, ok, on_ok_cb, on_cancel_cb, ud);
}

void ui_confirm_owned(lv_obj_t *scr, const char *text, const char *ok, void (*on_ok_cb)(void *ud),
		      void (*on_cancel_cb)(void *ud), void *ud, struct dialog **owner)
{
	struct dialog *d = confirm(scr, text, NULL, NULL, ok, on_ok_cb, on_cancel_cb, ud);

	*owner = d;
	if (d)
		d->owner = owner;
}

void ui_ask_owned(lv_obj_t *scr, const char *text, const char *code, const char *no, const char *yes,
		  void (*on_yes)(void *ud), void (*on_no)(void *ud), void *ud, struct dialog **owner)
{
	struct dialog *d = confirm(scr, text, code, no, yes, on_yes, on_no, ud);

	*owner = d;
	if (d)
		d->owner = owner;
}

/* Its owner goes (a screen's deinit: the dialog goes with the screen's
 * objects after it): nothing of the owner's is called or written to */
void ui_dialog_forget(struct dialog *d)
{
	if (!d)
		return;
	d->owner = NULL;
	d->on_ok = NULL;
	d->on_cancel = NULL;
	d->answered = true;
}

void ui_dialog_text(struct dialog *d, const char *text, const char *code)
{
	if (!d || d->answered)
		return;
	ui_set_text(d->text, text);
	ui_set_text(d->code, code ? code : "");
	lv_obj_set_hidden(d->code, !code);
}

static void info_ok(void *ud)
{
	(void)ud;
}

void ui_info(lv_obj_t *scr, const char *text)
{
	confirm(scr, text, NULL, tr(S_OK), NULL, info_ok, NULL, NULL);
}

/* Taken away as Cancel would (its on_cancel called): what it asked about is gone */
void ui_dialog_cancel(struct dialog *d)
{
	if (!d || d->answered)
		return;
	LOGD("dialog", "taken away");
	dialog_close(d);
	if (d->on_cancel)
		d->on_cancel(d->ud);
}

void ui_confirm(lv_obj_t *scr, const char *text, const char *ok, void (*on_ok_cb)(void *ud),
		void *ud)
{
	ui_confirm_ex(scr, text, ok, on_ok_cb, NULL, ud);
}
