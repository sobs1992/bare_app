/*
 * USB disk (CTX_USB_DISK): the games card for the computer while this
 * screen is open. Opening it gives the card to the computer (control,
 * ctl_usb_disk.c: one command at a time in the background); the screen
 * says which of the states it is in (round 2's R1):
 *
 *   off -> giving it (a spinner) -> with the computer -> taking it back (a
 *   spinner) -> back: the screen closes itself; or it could not be given
 *   (a game has its files open, it failed), or the computer ejected it
 *   (back on the device), A gives it again, B back.
 *
 * While a command runs (giving, taking back, and from the moment the
 * screen posts an action until control has answered it: usb_disk.answered)
 * no button does anything and none waits: presses then are dropped, held
 * ones too (only a press acts, never its repeat nor its release), so a
 * series of A and B makes one change, not one each later. With the
 * computer, B first says to eject the disk there; B again, a second at the
 * least (a bounce or a repeat is not that) and AGAIN_MS at most later,
 * takes it back anyway.
 */
#include <stdlib.h>

#include "../widget.h"
#include "core/log.h"
#include "core/util.h"
#include "gui/action.h"

#define AGAIN_MIN_MS 1000	/* B again sooner: nothing */
#define AGAIN_MS 3000		/* B again later: asked again */
#define TEXT_CELLS 20		/* the text's width */

struct usb_disk {
	lv_obj_t *scr, *icon, *spinner, *text, *hint, *footer;
	enum usb_disk_state state;
	bool available, shown;	/* shown: state drawn once */
	bool install;		/* the card has an install folder */
	bool pending;		/* an action posted (or the opening) not answered yet */
	unsigned base;		/* usb_disk.answered when it was posted */
	bool left;		/* given back: ACT_BACK posted */
	uint64_t b_at;		/* when B asked to eject first, 0 not asked */
};

static bool working(enum usb_disk_state s)
{
	return s == USB_DISK_OFF || s == USB_DISK_STARTING || s == USB_DISK_STOPPING;
}

static bool retry_allowed(enum usb_disk_state s)
{
	return s == USB_DISK_EJECTED || s == USB_DISK_BUSY || s == USB_DISK_FAILED;
}

static void post(struct usb_disk *d, enum gui_action_type type, int arg)
{
	d->pending = true;
	d->base = view_ctx() ? view_ctx()->usb_disk.answered : 0;
	gui_action_post(type, arg);
}

static void on_input(const struct gp_event *ev, void *ud)
{
	struct usb_disk *d = ud;
	uint64_t now;

	if (ev->type != GP_EV_BUTTON || !ev->pressed || ev->repeat)
		return;
	if (ev->code != GP_A && ev->code != GP_B)
		return;
	if (!d->available) {
		if (ev->code == GP_B && !d->left) {
			d->left = true;
			gui_action_post(ACT_BACK, 0);
		}
		return;
	}
	if (d->pending || working(d->state) || d->left || d->state == USB_DISK_GIVEN_BACK) {
		LOGD("usb-disk", "%s dropped: %s", gp_button_name(ev->code),
		     d->pending ? "not answered yet" : "a command runs");
		return;
	}
	if (ev->code == GP_A) {
		if (retry_allowed(d->state))
			post(d, ACT_USB_DISK, 1);
		else if (d->state == USB_DISK_STUCK)
			post(d, ACT_USB_DISK, 0);	/* taking it back once more */
		return;
	}
	now = now_ms();
	if (d->state == USB_DISK_SHARED) {
		if (d->b_at && now - d->b_at < AGAIN_MIN_MS)
			return;		/* a bounce or a repeat, not B again */
		if (!d->b_at || now - d->b_at > AGAIN_MS) {
			d->b_at = now;
			ui_note(LV_SYMBOL_WARNING, UI_NOTE_WARN, tr(S_USB_DISK_AGAIN));
			return;
		}
		post(d, ACT_USB_DISK, 0);	/* taken back anyway, then the screen goes */
		return;
	}
	if (d->state == USB_DISK_NO_HOST) {
		post(d, ACT_USB_DISK, 0);	/* no computer to eject it: back at once */
		return;
	}
	d->left = true;		/* not shared: nothing to take back */
	gui_action_post(ACT_BACK, 0);
}

static void *usb_disk_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct usb_disk *d = calloc(1, sizeof(*d));
	const struct gui_ctx *c = view_ctx();
	lv_obj_t *scr, *body, *top;

	(void)parent;
	if (!d)
		return NULL;
	scr = d->scr = console_screen(LV_SYMBOL_USB, tr(S_USB_DISK));
	body = screen_body(scr);
	lv_obj_set_flex_align(body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_row(body, ui_cell() / 2, 0);
	lv_obj_set_scrollable(body, false);

	/* the icon, or the spinner in its place while a command runs */
	/* a box of its own size (not its content's: the spinner shown first,
	 * the icon hidden, left it 0 wide), both in its middle */
	top = lv_obj_create(body);
	lv_obj_remove_style_all(top);
	lv_obj_set_size(top, 2 * lv_font_get_line_height(UI_FONT_MID), lv_font_get_line_height(UI_FONT_MID));
	lv_obj_set_scrollable(top, false);
	d->icon = lv_label_create(top);
	lv_obj_set_style_text_font(d->icon, UI_FONT_MID, 0);
	lv_label_set_text(d->icon, "");
	lv_obj_center(d->icon);
	d->spinner = ui_spinner_create(top, lv_font_get_line_height(UI_FONT_MID));
	lv_obj_center(d->spinner);
	d->text = lv_label_create(body);
	lv_obj_set_width(d->text, LV_MIN(TEXT_CELLS * ui_cell(), lv_obj_get_style_width(body, 0)));
	lv_label_set_long_mode(d->text, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_align(d->text, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(d->text, UI_FONT_MID, 0);
	lv_label_set_text(d->text, "");
	d->hint = ui_hint_create(scr, body);
	d->footer = footer_create(scr);

	d->state = c ? c->usb_disk.state : USB_DISK_OFF;
	d->available = c && c->usb_disk.available;
	/* opened (not back from a screen over it): control has not taken it
	 * yet, its answer comes once the card has been given */
	if (d->available && d->state == USB_DISK_OFF) {
		d->pending = true;
		d->base = c->usb_disk.answered;
	}
	view_input_grab(on_input, d);
	*root = scr;
	return d;
}

/* The text in the middle font if it fits the body (480x320), else smaller */
static void set_text(struct usb_disk *d, const char *text)
{
	lv_obj_t *body = lv_obj_get_parent(d->text);
	int32_t room, w = lv_obj_get_style_width(d->text, 0);
	lv_point_t size;

	lv_obj_update_layout(body);
	room = lv_obj_get_content_height(body) - lv_font_get_line_height(UI_FONT_MID) - ui_cell() / 2;
	lv_text_get_size(&size, text, UI_FONT_MID, 0, 0, w, LV_TEXT_FLAG_NONE);
	lv_obj_set_style_text_font(d->text, size.y <= room ? UI_FONT_MID : UI_FONT_SMALL, 0);
	lv_label_set_text(d->text, text);
}

static void usb_disk_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct usb_disk *d = self;
	enum str_id text;
	int hint = -1;
	const char *icon = LV_SYMBOL_USB;
	lv_color_t color = lv_color_white();

	(void)changed;
	if (d->pending && c->usb_disk.answered != d->base) {
		d->pending = false;
		LOGD("usb-disk", "answered");
	}
	if (d->shown && d->state == c->usb_disk.state && d->available == c->usb_disk.available &&
	    d->install == c->install.available)
		return;
	d->shown = true;
	d->state = c->usb_disk.state;
	d->available = c->usb_disk.available;
	d->install = c->install.available;
	if (d->state != USB_DISK_SHARED)
		d->b_at = 0;

	if (!d->available) {
		text = S_USB_DISK_UNAVAILABLE;
		icon = LV_SYMBOL_WARNING;
		color = UI_COLOR_DIM;
		footer_set(d->footer, "B", tr(S_BACK), NULL);
	} else {
		switch (d->state) {
		case USB_DISK_OFF:	/* opened, control not there yet */
		case USB_DISK_STARTING:
			text = S_USB_DISK_STARTING;
			hint = S_USB_DISK_HINT_WAIT;
			icon = NULL;
			break;
		case USB_DISK_STOPPING:
			text = S_USB_DISK_STOPPING;
			hint = S_USB_DISK_HINT_WAIT;
			icon = NULL;
			break;
		case USB_DISK_SHARED:
			/* where games go: the install folder, where the device installs them */
			text = d->install ? S_USB_DISK_SHARED_INSTALL : S_USB_DISK_SHARED;
			hint = S_USB_DISK_HINT_EJECT;
			color = UI_COLOR_ON;
			break;
		case USB_DISK_NO_HOST:
			text = S_USB_DISK_NO_HOST;
			break;
		case USB_DISK_EJECTED:
			text = d->install ? S_USB_DISK_EJECTED_INSTALL : S_USB_DISK_EJECTED;
			icon = LV_SYMBOL_OK;
			break;
		case USB_DISK_BUSY:
			text = S_USB_DISK_BUSY;
			icon = LV_SYMBOL_WARNING;
			color = UI_COLOR_WARN;
			break;
		case USB_DISK_GIVEN_BACK:
			text = S_USB_DISK_GIVEN_BACK;
			icon = LV_SYMBOL_OK;
			break;
		case USB_DISK_STUCK:
			text = S_USB_DISK_STUCK;
			icon = LV_SYMBOL_WARNING;
			color = UI_COLOR_WARN;
			break;
		case USB_DISK_FAILED:
		default:
			text = S_USB_DISK_FAILED;
			icon = LV_SYMBOL_WARNING;
			color = UI_COLOR_WARN;
			break;
		}
		if (working(d->state) || d->state == USB_DISK_GIVEN_BACK)
			footer_set(d->footer, NULL);	/* no button does anything */
		else if (d->state == USB_DISK_SHARED)
			footer_set(d->footer, "B", tr(S_USB_DISK_DISCONNECT), NULL);
		else if (d->state == USB_DISK_NO_HOST)
			footer_set(d->footer, "B", tr(S_BACK), NULL);
		else if (d->state == USB_DISK_STUCK)
			footer_set(d->footer, "B", tr(S_BACK), "A", tr(S_USB_DISK_RETRY), NULL);
		else
			footer_set(d->footer, "B", tr(S_BACK), "A", tr(S_USB_DISK_CONNECT), NULL);
	}
	lv_obj_set_hidden(d->spinner, icon != NULL);
	lv_obj_set_hidden(d->icon, icon == NULL);
	if (icon) {
		lv_label_set_text(d->icon, icon);
		lv_obj_set_style_text_color(d->icon, color, 0);
	}
	set_text(d, tr(text));
	ui_hint_set(d->hint, hint < 0 ? "" : tr((enum str_id)hint));
	lv_obj_update_layout(d->scr);
	LOGD("usb-disk", "screen: state %d%s%s", d->state, d->pending ? ", waiting for control" : "",
	     !lv_obj_is_hidden(d->spinner) && lv_obj_get_width(d->spinner) > 0 &&
	     lv_obj_get_width(lv_obj_get_parent(d->spinner)) >= lv_obj_get_width(d->spinner) ? ", a spinner" : "");
	/* back on the device as asked: the screen goes (once) */
	if (d->state == USB_DISK_GIVEN_BACK && !d->left) {
		d->left = true;
		gui_action_post(ACT_BACK, 0);
	}
}

static void usb_disk_deinit(void *self)
{
	view_input_release(self);
	free(self);
}

const struct widget_ops usb_disk_screen = {
	.name = "usb-disk",
	.deps = CTX_USB_DISK | CTX_INSTALL,
	.init = usb_disk_init,
	.update = usb_disk_update,
	.deinit = usb_disk_deinit,
};
