/*
 * Bluetooth (CTX_BT): on/off, the paired devices, the ones nearby. A on a
 * device nearby pairs it (then connects), on a paired one connects or
 * disconnects it; X twice forgets a paired one. Devices are looked for
 * while the screen is open (ACT_BT_DISCOVER).
 *
 * Pairing that needs the user (bt.request) puts a box over the list with
 * the code: to type on the keyboard being paired (B cancels), or to
 * compare with the one the device shows (A yes, B no). It has the keys
 * while it is up and goes when the request does.
 *
 * Rows are made once and reused, one set per section; the focus stays on
 * the device it was on when the list changes.
 */
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/util.h"
#include "gui/action.h"

#define FORGET_MS 3000		/* X twice within this time */

enum section { PAIRED, NEARBY, SECTIONS };

struct bt_screen {
	lv_obj_t *scr, *head, *sw, *status, *footer;
	lv_obj_t *header[SECTIONS], *empty[SECTIONS];
	lv_obj_t *rows[SECTIONS][BT_MAX_DEVS], *icons[SECTIONS][BT_MAX_DEVS];
	lv_obj_t *names[SECTIONS][BT_MAX_DEVS], *infos[SECTIONS][BT_MAX_DEVS];
	struct bt_dev devs[SECTIONS][BT_MAX_DEVS];	/* what the rows show */
	int count[SECTIONS];
	bool on;
	int forget_sec, forget_row;	/* X pressed once on it, -1 none */
	uint32_t forget_at;
	/* the pairing box */
	lv_obj_t *backdrop, *box, *ask_text, *ask_code, *ask_typed, *ask_hint;
	lv_group_t *ask_group, *menu_group;
	enum bt_ask ask;
};

static const char *kind_symbol(enum bt_kind k)
{
	switch (k) {
	case BT_GAMEPAD:    return LV_SYMBOL_PLAY;
	case BT_KEYBOARD:   return LV_SYMBOL_KEYBOARD;
	case BT_MOUSE:      return LV_SYMBOL_GPS;	/* an arrow, as the pointer */
	case BT_HEADPHONES: return LV_SYMBOL_AUDIO;
	case BT_SPEAKER:    return LV_SYMBOL_VOLUME_MAX;
	case BT_PHONE:      return LV_SYMBOL_CALL;
	case BT_COMPUTER:   return LV_SYMBOL_DRIVE;
	default:            return LV_SYMBOL_BLUETOOTH;
	}
}

static bool find_row(struct bt_screen *b, lv_obj_t *obj, int *sec, int *row)
{
	int s, i;

	for (s = 0; s < SECTIONS; s++)
		for (i = 0; i < b->count[s]; i++)
			if (b->rows[s][i] == obj) {
				*sec = s;
				*row = i;
				return true;
			}
	return false;
}

static void update_footer(struct bt_screen *b)
{
	lv_group_t *g = lv_obj_get_group(b->head);
	lv_obj_t *f = g ? lv_group_get_focused(g) : NULL;
	const struct bt_dev *d;
	int s, i;

	if (!find_row(b, f, &s, &i)) {
		if (f == b->head && !lv_obj_has_state(b->sw, LV_STATE_DISABLED))
			footer_set(b->footer, "B", tr(S_BACK), "A", tr(S_CHANGE), NULL);
		else
			footer_set(b->footer, "B", tr(S_BACK), NULL);
		return;
	}
	d = &b->devs[s][i];
	if (d->busy != BT_IDLE)
		footer_set(b->footer, "B", tr(S_BACK), NULL);
	else if (!d->paired)
		footer_set(b->footer, "B", tr(S_BACK), "A", tr(S_BT_PAIR), NULL);
	else
		footer_set(b->footer, "X", tr(S_FORGET), "B", tr(S_BACK), "A",
			   tr(d->connected ? S_BT_DISCONNECT : S_BT_CONNECT), NULL);
}

/* A on the switch's row: on or off (the switch is the row's picture of it) */
static void on_head_click(lv_event_t *e)
{
	struct bt_screen *b = lv_event_get_user_data(e);

	if (!lv_obj_has_state(b->sw, LV_STATE_DISABLED))
		gui_action_post(ACT_BT_ENABLE, !lv_obj_has_state(b->sw, LV_STATE_CHECKED));
}

static void on_click(lv_event_t *e)
{
	struct bt_screen *b = lv_event_get_user_data(e);
	const struct bt_dev *d;
	int s, i;

	if (!find_row(b, lv_event_get_current_target(e), &s, &i))
		return;
	d = &b->devs[s][i];
	if (d->busy != BT_IDLE)
		return;
	if (!d->paired)
		gui_action_post_str(ACT_BT_PAIR, d->addr);
	else
		gui_action_post_str(d->connected ? ACT_BT_DISCONNECT : ACT_BT_CONNECT, d->addr);
}

static void on_key(lv_event_t *e)
{
	struct bt_screen *b = lv_event_get_user_data(e);
	char text[96];
	int s, i;

	if (lv_event_get_key(e) != UI_LV_KEY_ALT || !find_row(b, lv_event_get_current_target(e), &s, &i) ||
	    !b->devs[s][i].paired || b->devs[s][i].busy != BT_IDLE)
		return;
	if (b->forget_sec == s && b->forget_row == i && lv_tick_elaps(b->forget_at) < FORGET_MS) {
		gui_action_post_str(ACT_BT_FORGET, b->devs[s][i].addr);
		b->forget_row = -1;
		return;
	}
	b->forget_sec = s;
	b->forget_row = i;
	b->forget_at = lv_tick_get();
	lv_snprintf(text, sizeof(text), tr(S_BT_FORGET_AGAIN_FMT), b->devs[s][i].name);
	ui_toast(text);
}

/* The body is a list: it brings the row in whole itself */
static void on_focused(lv_event_t *e)
{
	update_footer(lv_event_get_user_data(e));
}

static lv_obj_t *dim_label(lv_obj_t *parent, bool wrap)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_width(l, LV_PCT(100));
	lv_obj_set_style_text_color(l, UI_COLOR_DIM, 0);
	if (wrap)
		lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	return l;
}

static void make_section(struct bt_screen *b, lv_obj_t *body, enum section s)
{
	lv_obj_t *r, *label;
	int i;

	b->header[s] = dim_label(body, false);
	lv_obj_set_style_margin_top(b->header[s], ui_px(8), 0);
	b->empty[s] = dim_label(body, true);
	for (i = 0; i < BT_MAX_DEVS; i++) {
		r = b->rows[s][i] = console_row(body);
		lv_group_add_obj(lv_group_get_default(), r);
		lv_obj_add_event_cb(r, on_click, LV_EVENT_CLICKED, b);
		lv_obj_add_event_cb(r, on_key, LV_EVENT_KEY, b);
		lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, b);
		b->icons[s][i] = ui_icon_slot_create(r, UI_FONT_MID, LV_SYMBOL_BLUETOOTH);
		label = b->names[s][i] = lv_label_create(r);
		lv_obj_set_flex_grow(label, 1);
		lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
		lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
		b->infos[s][i] = lv_label_create(r);
		lv_obj_set_style_text_color(b->infos[s][i], UI_COLOR_DIM, 0);
		lv_obj_set_hidden(r, true);
	}
}

/* ---- the pairing box ------------------------------------------------------ */

static void on_ask_yes(lv_event_t *e)
{
	struct bt_screen *b = lv_event_get_user_data(e);

	if (b->ask == BT_ASK_CONFIRM)
		gui_action_post(ACT_BT_ANSWER, 1);
}

static void on_ask_no(lv_event_t *e)
{
	(void)e;
	port_input_take_back();		/* B: the box's, the screen stays */
	gui_action_post(ACT_BT_ANSWER, 0);
}

static void ask_close(struct bt_screen *b)
{
	if (!b->backdrop)
		return;
	port_input_set_group(b->menu_group);
	lv_obj_delete(b->backdrop);
	lv_group_delete(b->ask_group);
	b->backdrop = NULL;
	b->ask = BT_ASK_NONE;
}

static void ask_open(struct bt_screen *b)
{
	lv_obj_t *box;

	b->menu_group = port_input_group();
	b->ask_group = lv_group_create();
	b->backdrop = lv_obj_create(b->scr);
	lv_obj_remove_style_all(b->backdrop);
	lv_obj_set_floating(b->backdrop, true);
	lv_obj_set_size(b->backdrop, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(b->backdrop, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(b->backdrop, LV_OPA_60, 0);

	box = b->box = lv_obj_create(b->backdrop);
	lv_obj_set_size(box, LV_MIN(24 * ui_cell(), lv_obj_get_width(b->scr) - 2 * ui_margin()), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_all(box, ui_cell(), 0);
	lv_obj_set_style_pad_row(box, ui_cell() / 2, 0);
	lv_obj_set_scrollable(box, false);
	lv_obj_set_clickable(box, true);
	lv_obj_center(box);
	b->ask_text = lv_label_create(box);
	lv_obj_set_width(b->ask_text, LV_PCT(100));
	lv_label_set_long_mode(b->ask_text, LV_LABEL_LONG_MODE_WRAP);
	b->ask_code = lv_label_create(box);
	lv_obj_set_style_text_font(b->ask_code, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(b->ask_code, UI_COLOR_ACCENT, 0);
	lv_obj_set_style_text_letter_space(b->ask_code, ui_px(4), 0);
	b->ask_typed = dim_label(box, false);
	lv_obj_set_style_text_align(b->ask_typed, LV_TEXT_ALIGN_CENTER, 0);
	b->ask_hint = dim_label(box, false);
	lv_obj_set_style_text_align(b->ask_hint, LV_TEXT_ALIGN_CENTER, 0);
	lv_group_add_obj(b->ask_group, box);
	lv_obj_add_event_cb(box, on_ask_yes, LV_EVENT_CLICKED, b);
	lv_obj_add_event_cb(box, on_ask_no, LV_EVENT_CANCEL, b);
	port_input_set_group(b->ask_group);
}

static void ask_update(struct bt_screen *b, const struct gui_ctx *c)
{
	char text[128], code[2 * BT_CODE_MAX + 2];
	const char *s;
	size_t n, i, j = 0;

	if (c->bt.request.ask == BT_ASK_NONE) {
		ask_close(b);
		return;
	}
	if (!b->backdrop)
		ask_open(b);
	b->ask = c->bt.request.ask;
	lv_snprintf(text, sizeof(text), tr(b->ask == BT_ASK_TYPE ? S_BT_TYPE_FMT : S_BT_CONFIRM_FMT),
		    c->bt.request.name);
	ui_set_text(b->ask_text, text);
	/* six digits read as two groups of three */
	s = c->bt.request.code;
	n = strlen(s);
	for (i = 0; i < n && j < sizeof(code) - 2; i++) {
		if (n == 6 && i == 3)
			code[j++] = ' ';
		code[j++] = s[i];
	}
	code[j] = '\0';
	ui_set_text(b->ask_code, code);
	if (b->ask == BT_ASK_TYPE && c->bt.request.typed >= 0) {
		lv_snprintf(text, sizeof(text), tr(S_BT_TYPED_FMT), c->bt.request.typed, (int)n);
		ui_set_text(b->ask_typed, text);
	}
	lv_obj_set_hidden(b->ask_typed, b->ask != BT_ASK_TYPE || c->bt.request.typed < 0);
	if (b->ask == BT_ASK_CONFIRM)
		lv_snprintf(text, sizeof(text), "B  %s      A  %s", tr(S_BT_NO), tr(S_BT_YES));
	else
		lv_snprintf(text, sizeof(text), "B  %s", tr(S_CANCEL));
	ui_set_text(b->ask_hint, text);
}

/* ---- the screen ----------------------------------------------------------- */

static void *bt_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct bt_screen *b = calloc(1, sizeof(*b));
	lv_obj_t *body, *r;

	(void)parent;
	if (!b)
		return NULL;
	b->forget_row = -1;
	b->scr = console_screen(LV_SYMBOL_BLUETOOTH, tr(S_BT));
	body = screen_body(b->scr);
	lv_obj_set_style_pad_row(body, 0, 0);

	ui_list(body);	/* whole rows, a bar while some are out */

	/* the switch in a row of the list: the row takes the focus (the
	 * frame of every row, inside the screen), A turns it over */
	r = b->head = console_row(body);
	lv_obj_set_style_pad_column(r, ui_px(16), 0);
	lv_group_add_obj(lv_group_get_default(), r);
	lv_obj_add_event_cb(r, on_head_click, LV_EVENT_CLICKED, b);
	lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, b);
	b->sw = lv_switch_create(r);
	lv_group_remove_obj(b->sw);
	lv_obj_set_clickable(b->sw, false);
	lv_obj_set_size(b->sw, ui_px(50), ui_px(26));
	b->status = lv_label_create(r);
	lv_obj_set_flex_grow(b->status, 1);
	lv_obj_set_style_text_font(b->status, UI_FONT_MID, 0);
	lv_label_set_long_mode(b->status, LV_LABEL_LONG_MODE_DOTS);

	make_section(b, body, PAIRED);
	make_section(b, body, NEARBY);
	b->footer = footer_create(b->scr);

	gui_action_post(ACT_BT_DISCOVER, 1);
	*root = b->scr;
	return b;
}

static void show_row(struct bt_screen *b, enum section s, int i, const struct bt_dev *d)
{
	char info[64];
	const char *state = NULL;

	if (!lv_obj_is_hidden(b->rows[s][i]) && !memcmp(&b->devs[s][i], d, sizeof(*d)))
		return;
	b->devs[s][i] = *d;
	ui_set_text(b->icons[s][i], kind_symbol(d->kind));
	lv_obj_set_style_text_color(b->icons[s][i], d->connected ? UI_COLOR_ACCENT : UI_COLOR_DIM, 0);
	ui_set_text(b->names[s][i], d->name);
	switch (d->busy) {
	case BT_PAIRING:       state = tr(S_BT_STATE_PAIRING); break;
	case BT_CONNECTING:    state = tr(S_BT_STATE_CONNECTING); break;
	case BT_DISCONNECTING: state = tr(S_BT_STATE_DISCONNECTING); break;
	default:               state = d->connected ? tr(S_BT_STATE_CONNECTED) : ""; break;
	}
	if (d->connected && d->busy == BT_IDLE && d->battery >= 0)
		lv_snprintf(info, sizeof(info), "%s   %d%%", state, d->battery);
	else
		lv_snprintf(info, sizeof(info), "%s", state);
	ui_set_text(b->infos[s][i], info);
	lv_obj_set_hidden(b->rows[s][i], false);
}

static void update_list(struct bt_screen *b, const struct gui_ctx *c)
{
	lv_group_t *g = lv_obj_get_group(b->head);
	lv_obj_t *focused = g ? lv_group_get_focused(g) : NULL, *want = NULL;
	char focus_addr[BT_ADDR_MAX + 1] = "";
	int was_sec = -1, was_row = -1, s, i, n[SECTIONS] = { 0 };
	struct bt_dev split[SECTIONS][BT_MAX_DEVS];

	if (find_row(b, focused, &was_sec, &was_row))
		memcpy(focus_addr, b->devs[was_sec][was_row].addr, sizeof(focus_addr));
	for (i = 0; b->on && i < c->bt.count; i++) {
		s = c->bt.devs[i].paired ? PAIRED : NEARBY;
		split[s][n[s]++] = c->bt.devs[i];
	}
	for (s = 0; s < SECTIONS; s++) {
		b->count[s] = n[s];
		for (i = 0; i < BT_MAX_DEVS; i++) {
			if (i < n[s])
				show_row(b, s, i, &split[s][i]);
			else
				lv_obj_set_hidden(b->rows[s][i], true);
		}
	}
	if (was_sec >= 0) {
		/* stay on the same device (it may have moved to the other
		 * section); if it is gone, on the same place */
		for (s = 0; s < SECTIONS && !want; s++)
			for (i = 0; i < n[s] && !want; i++)
				if (!strcmp(b->devs[s][i].addr, focus_addr))
					want = b->rows[s][i];
		if (!want && n[was_sec])
			want = b->rows[was_sec][MIN(was_row, n[was_sec] - 1)];
		if (!want && n[!was_sec])
			want = b->rows[!was_sec][0];
		if (!want)
			want = b->head;
		if (want != focused) {
			lv_group_focus_obj(want);
			lv_obj_add_state(want, LV_STATE_FOCUS_KEY);
			b->forget_row = -1;
		}
	}

	lv_obj_set_hidden(b->header[PAIRED], !b->on);
	ui_set_text(b->header[PAIRED], tr(S_BT_PAIRED));
	ui_set_text(b->empty[PAIRED], tr(S_BT_NONE_PAIRED));
	lv_obj_set_hidden(b->empty[PAIRED], !b->on || n[PAIRED] > 0);
	lv_obj_set_hidden(b->header[NEARBY], !b->on);
	lv_label_set_text_fmt(b->header[NEARBY], "%s%s%s", tr(S_BT_NEARBY), c->bt.discovering ? ", " : "",
			      c->bt.discovering ? tr(S_SEARCHING) : "");
	/* off or without an adapter the status line says so */
	ui_set_text(b->empty[NEARBY], tr(c->bt.available && c->bt.adapter ? S_BT_PAIR_HINT : S_BT_NO_DAEMON));
	lv_obj_set_hidden(b->empty[NEARBY], (b->on && n[NEARBY] > 0) ||
					     (c->bt.available && c->bt.adapter && !b->on));
	update_footer(b);
}

static void bt_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct bt_screen *b = self;
	char text[96];
	bool ready = c->bt.available && c->bt.adapter;

	(void)changed;
	b->on = ready && c->bt.enabled && c->bt.powered;
	lv_obj_set_state(b->sw, LV_STATE_CHECKED, c->bt.enabled);
	lv_obj_set_state(b->sw, LV_STATE_DISABLED, !ready);
	console_row_disabled(b->head, !ready);	/* no adapter: grey all over */
	if (!c->bt.available)
		ui_set_text(b->status, tr(S_BT_UNAVAILABLE));
	else if (!c->bt.adapter)
		ui_set_text(b->status, tr(S_BT_NO_ADAPTER));
	else if (!b->on)
		ui_set_text(b->status, tr(S_BT_OFF));
	else {
		if (c->bt.connected)
			lv_snprintf(text, sizeof(text), tr(S_BT_CONNECTED_N_FMT), c->bt.connected);
		else
			lv_snprintf(text, sizeof(text), "%s", tr(S_BT_ON));
		ui_set_text(b->status, text);
	}
	update_list(b, c);
	ask_update(b, c);
}

static void bt_deinit(void *self)
{
	struct bt_screen *b = self;

	gui_action_post(ACT_BT_DISCOVER, 0);
	/* the objects go with the screen; the box's group does not (deleting
	 * it takes it off the input too) */
	if (b->backdrop)
		lv_group_delete(b->ask_group);
	/* LVGL deletes the rows after this: none of them may take the focus
	 * (and call us) as the one focused goes */
	if (lv_obj_get_group(b->head))
		lv_group_remove_all_objs(lv_obj_get_group(b->head));
	free(b);
}

const struct widget_ops bluetooth_screen = {
	.name = "bluetooth",
	.deps = CTX_BT,
	.init = bt_init,
	.update = bt_update,
	.deinit = bt_deinit,
};
