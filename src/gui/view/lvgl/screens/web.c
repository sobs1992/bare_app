/*
 * The device in a browser (SCREEN_WEB, Settings, System; ctl_web): the
 * addresses to open on a computer, by the USB cable (no PIN) and over
 * Wi-Fi (the PIN, big, in the last row; A there: a new one, the old one's
 * sessions end with it). Opening the screen makes a PIN if there is none (ACT_WEB
 * 0); the addresses are asked for again every few seconds (DHCP may give
 * Wi-Fi another one). Where the platform starts the server (web.service),
 * a row in small letters in place of the note says whether it runs: running,
 * off in the settings, waiting for a connection (automatic), starting.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "gui/action.h"

#define REFRESH_MS 3000

#ifdef CONFIG_UI_FONT_CYRILLIC
#define PIN_FONT (&ui_font_clock)
#else
#define PIN_FONT UI_FONT_MID
#endif

struct web {
	lv_obj_t *scr, *list, *footer;
	lv_obj_t *note, *server, *server_row, *cable, *wifi, *pin, *new_row;
	lv_group_t *group;
	lv_timer_t *timer;
	unsigned made_wait;	/* ctx web.made the new PIN asked for gets, 0 none */
};

static lv_obj_t *note(lv_obj_t *list, const char *text)
{
	lv_obj_t *label = lv_label_create(list);

	lv_obj_set_width(label, LV_PCT(100));
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_color(label, UI_COLOR_DIM, 0);
	lv_obj_set_style_pad_bottom(label, ui_cell() / 2, 0);
	lv_label_set_text(label, text);
	return label;
}

/* A row: its name, its value at the right (returned) */
static lv_obj_t *row(struct web *w, const char *name, lv_obj_t **row_out)
{
	lv_obj_t *r = console_row(w->list), *label, *value;

	label = lv_label_create(r);
	lv_obj_set_flex_grow(label, 1);
	lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
	lv_label_set_text(label, name);
	value = lv_label_create(r);
	lv_obj_set_style_text_font(value, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(value, lv_color_white(), 0);
	lv_label_set_text(value, "");
	if (row_out)
		*row_out = r;
	return value;
}

static void on_new(lv_event_t *e)
{
	struct web *w = lv_event_get_user_data(e);
	const struct gui_ctx *c = view_ctx();

	if (!c || w->made_wait)
		return;
	w->made_wait = c->web.made + 1;	/* said once it is written, or why not */
	gui_action_post(ACT_WEB, 1);
}

static void on_timer(lv_timer_t *t)
{
	(void)t;
	gui_action_post(ACT_WEB, 0);
}

static void *web_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct web *w = calloc(1, sizeof(*w));
	lv_obj_t *label;

	(void)parent;
	if (!w)
		return NULL;
	w->group = lv_group_get_default();
	w->scr = console_screen(LV_SYMBOL_WIFI, tr(S_WEB));
	w->footer = footer_create(w->scr);
	w->list = screen_body(w->scr);
	lv_obj_set_style_pad_row(w->list, 0, 0);
	lv_obj_set_scroll_dir(w->list, LV_DIR_VER);
	*root = w->scr;

	label = w->note = note(w->list, tr(S_WEB_NOTE));
	lv_obj_set_style_pad_bottom(label, ui_cell() / 4, 0);
	w->server = row(w, tr(S_WEB_SERVER), &w->server_row);
	/* lower than the others (small letters): the PIN below still fits on the screen */
	lv_obj_set_style_min_height(w->server_row, 0, 0);
	lv_obj_set_style_pad_ver(w->server_row, ui_px(6), 0);
	for (uint32_t i = 0; i < lv_obj_get_child_count(w->server_row); i++)
		lv_obj_set_style_text_font(lv_obj_get_child(w->server_row, (int32_t)i), UI_FONT_SMALL, 0);
	w->cable = row(w, tr(S_WEB_CABLE), NULL);
	w->wifi = row(w, tr(S_WEB_WIFI), NULL);
	/* the PIN big at the right of its row; A on it: a new one */
	w->pin = row(w, tr(S_WEB_PIN_NOTE), &w->new_row);
	lv_obj_set_style_text_font(w->pin, PIN_FONT, 0);
	lv_obj_set_style_text_color(w->pin, UI_COLOR_ACCENT, 0);
	lv_obj_set_style_pad_ver(w->new_row, 0, 0);
	lv_group_add_obj(w->group, w->new_row);
	lv_obj_add_event_cb(w->new_row, on_new, LV_EVENT_CLICKED, w);
	lv_group_focus_obj(w->new_row);
	footer_set(w->footer, "B", tr(S_BACK), "A", tr(S_WEB_NEW_PIN), NULL);

	gui_action_post(ACT_WEB, 0);	/* a PIN made if there is none */
	w->timer = lv_timer_create(on_timer, REFRESH_MS, w);
	return w;
}

static void web_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct web *w = self;
	char text[64], why[160];

	if (!(changed & CTX_WEB))
		return;
	if (w->made_wait && c->web.made >= w->made_wait) {
		w->made_wait = 0;
		if (c->web.made_ok) {
			ui_toast(tr(S_WEB_PIN_MADE));
		} else {
			snprintf(why, sizeof(why), "%s: %s", tr(S_WEB_PIN_FAILED), c->web.why);
			ui_toast(why);
		}
	}
	/* the server's row in place of the note (the PIN's row fits under them) */
	lv_obj_set_hidden(w->server_row, !c->web.service);
	lv_obj_set_hidden(w->note, c->web.service);
	ui_set_text(w->server, tr(c->web.running ? S_WEB_RUNNING : c->web.mode == WEB_MODE_OFF ? S_WEB_OFF_SET :
				  c->web.mode == WEB_MODE_ALWAYS ? S_WEB_STARTING : S_WEB_WAITING));
	if (c->web.cable[0])
		snprintf(text, sizeof(text), "http://%s", c->web.cable);
	else
		snprintf(text, sizeof(text), "%s", tr(S_WEB_NOT_CONNECTED));
	ui_set_text(w->cable, text);
	if (c->web.wifi[0])
		snprintf(text, sizeof(text), "http://%s", c->web.wifi);
	else
		snprintf(text, sizeof(text), "%s", tr(S_WEB_NOT_CONNECTED));
	ui_set_text(w->wifi, text);
	if (c->web.pin[0]) {
		ui_set_text(w->pin, c->web.pin);
		lv_obj_set_style_text_font(w->pin, PIN_FONT, 0);
	} else {
		lv_obj_set_style_text_font(w->pin, UI_FONT_MID, 0);
		ui_set_text(w->pin, c->web.failed ? tr(S_WEB_PIN_FAILED) : "");
	}
}

static void web_deinit(void *self)
{
	struct web *w = self;

	lv_timer_delete(w->timer);
	lv_group_remove_all_objs(w->group);
	free(w);
}

const struct widget_ops web_screen = {
	.name = "web",
	.deps = CTX_WEB,
	.init = web_init,
	.update = web_update,
	.deinit = web_deinit,
};
