/*
 * Bluetooth (CTX_BT), laid out as Wi-Fi's (B4): the switch first, then the
 * devices in groups with a caption each, "Connected", "Paired" (the others
 * paired), "Devices nearby" (heard, not paired; a spinner after it while
 * devices are looked for: all the time the screen is open,
 * ACT_BT_DISCOVER); a group with nothing in it is not shown. A row: the
 * device's kind (a pad, headphones, a speaker, a keyboard, a mouse...),
 * its name, its state in grey at the right ("Connected · 80 %", "Paired",
 * "Pairing…", "Connecting…"). Nothing to list: what is so in the middle of
 * the body. The hint line says how to pair what the row in focus is, or
 * how to forget it.
 *
 * A on a device nearby pairs it (then connects), on a paired one connects
 * or disconnects it; X twice forgets a paired one.
 *
 * Pairing that needs the user (bt.request) asks in the one dialog
 * (widgets/dialog.c: buttons as rows, its own footer, the focus on No):
 * whether the device shows the code (No / Yes), or the code to type on the
 * keyboard being paired, how many digits are typed (Cancel). The question
 * is about that device (B-2's review 12): it goes when the request does or
 * is for another one, and when the device is gone from the list (then
 * answered No); the answer names the device (control answers only the
 * request of that one).
 *
 * Rows are made once and reused, put in the groups' order each time; the
 * focus stays on the device it was on when the list changes (gone: the
 * same place). A row shows a device: what is done is done to a device, by
 * its address (B-2's review 1), the one the row in focus showed when A
 * went down (let go on the row in focus showing the same device, wherever
 * that row went meanwhile, else nothing: ui_press_down/up(); the switch is
 * one too), the one X was first pressed on ("X again: forget" taken back
 * once the row in focus shows another). A group's caption only above rows
 * of it; while devices are looked for, a spinner after "Devices nearby",
 * or after the switch's name when none is nearby (B-2's review 11).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"
#include "core/util.h"
#include "gui/action.h"

#define FORGET_MS 3000		/* X twice within this time */

enum group { G_CONNECTED, G_PAIRED, G_NEARBY, GROUPS };

struct bt_screen {
	lv_obj_t *scr, *body, *head, *sw, *footer, *hint;
	lv_obj_t *group[GROUPS], *group_text[GROUPS], *spinner;
	lv_obj_t *empty, *empty_title, *empty_detail;
	lv_obj_t *rows[BT_MAX_DEVS], *icons[BT_MAX_DEVS], *names[BT_MAX_DEVS], *states[BT_MAX_DEVS];
	struct bt_dev devs[BT_MAX_DEVS];	/* what the rows show, in their order */
	int count;
	bool on;
	lv_obj_t *head_spinner;
	struct ui_press press;		/* what A went down on */
	char forget[BT_ADDR_MAX + 1];	/* X pressed once on it, "" none */
	char forget_name[BT_NAME_MAX + 1];
	uint32_t forget_at;
	/* the pairing question: about ask_addr */
	struct dialog *dialog;
	enum bt_ask ask;
	char ask_addr[BT_ADDR_MAX + 1];
	bool taking_away;	/* the question goes without an answer of the player's */
};

static enum group group_of(const struct bt_dev *d)
{
	return d->paired && d->connected ? G_CONNECTED : d->paired ? G_PAIRED : G_NEARBY;
}

static int row_index(struct bt_screen *b, lv_obj_t *obj)
{
	for (int i = 0; i < b->count; i++)
		if (b->rows[i] == obj)
			return i;
	return -1;
}

static const char *pair_hint(enum bt_kind k)
{
	return tr(k == BT_GAMEPAD ? S_BT_HINT_PAD : k == BT_HEADPHONES || k == BT_SPEAKER ? S_BT_HINT_AUDIO
										      : S_BT_HINT_OTHER);
}

static void update_footer(struct bt_screen *b)
{
	lv_group_t *g = lv_obj_get_group(b->head);
	lv_obj_t *f = g ? lv_group_get_focused(g) : NULL;
	int i = row_index(b, f);
	const struct bt_dev *d;

	if (i < 0) {
		if (f == b->head && !lv_obj_has_state(b->sw, LV_STATE_DISABLED))
			footer_set(b->footer, "B", tr(S_BACK), "A", tr(S_CHANGE), NULL);
		else
			footer_set(b->footer, "B", tr(S_BACK), NULL);
		ui_hint_set(b->hint, f == b->head && b->on ? tr(S_BT_HINT_SWITCH) : "");
		return;
	}
	d = &b->devs[i];
	ui_hint_set(b->hint, d->paired ? tr(S_HINT_FORGET) : pair_hint(d->kind));
	if (d->busy != BT_IDLE)
		footer_set(b->footer, "B", tr(S_BACK), NULL);
	else if (!d->paired)
		footer_set(b->footer, "B", tr(S_BACK), "A", tr(S_BT_PAIR), NULL);
	else
		footer_set(b->footer, "X", tr(S_FORGET), "B", tr(S_BACK), "A",
			   tr(d->connected ? S_BT_DISCONNECT : S_BT_CONNECT), NULL);
}

#define KEY_SWITCH "the switch"

/* A on the switch's row: on or off (the switch is the row's picture of it),
 * if A went down on it (not on a device whose row went, the focus then
 * falling on the switch) */
static void on_head_press(lv_event_t *e)
{
	struct bt_screen *b = lv_event_get_user_data(e);

	ui_press_down(&b->press, b->head, KEY_SWITCH);
}

static void on_head_click(lv_event_t *e)
{
	struct bt_screen *b = lv_event_get_user_data(e);

	if (!ui_press_up(&b->press, b->head, KEY_SWITCH, "bt"))
		return;
	if (!lv_obj_has_state(b->sw, LV_STATE_DISABLED))
		gui_action_post(ACT_BT_ENABLE, !lv_obj_has_state(b->sw, LV_STATE_CHECKED));
}

/* "X again" taken back */
static void forget_disarm(struct bt_screen *b)
{
	if (!b->forget[0])
		return;
	ui_note_drop(tr(S_BT_FORGET_AGAIN_FMT), b->forget_name);
	LOGD("bt", "forget %s: asked no more", b->forget);
	b->forget[0] = '\0';
}

/* "X again" only while the row in focus shows the device it asks about */
static void forget_check(struct bt_screen *b)
{
	lv_group_t *g = lv_obj_get_group(b->head);
	int f;

	if (!b->forget[0])
		return;
	f = row_index(b, g ? lv_group_get_focused(g) : NULL);
	if (f < 0 || strcmp(b->devs[f].addr, b->forget) || !b->devs[f].paired || b->devs[f].busy != BT_IDLE)
		forget_disarm(b);
}

static void on_press(lv_event_t *e)
{
	struct bt_screen *b = lv_event_get_user_data(e);
	lv_obj_t *row = lv_event_get_current_target(e);
	int i = row_index(b, row);

	ui_press_down(&b->press, row, i >= 0 ? b->devs[i].addr : NULL);
}

/* A let go: LVGL sends it to the row in focus now, which may be another
 * than the one it went down on (the list changed, the focus followed the
 * device): done if this row shows the device A went down on */
static void on_click(lv_event_t *e)
{
	struct bt_screen *b = lv_event_get_user_data(e);
	lv_obj_t *row = lv_event_get_current_target(e);
	int i = row_index(b, row);
	const struct bt_dev *d;

	if (!ui_press_up(&b->press, row, i >= 0 ? b->devs[i].addr : NULL, "bt") || i < 0)
		return;
	d = &b->devs[i];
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
	int i = row_index(b, lv_event_get_current_target(e));

	if (lv_event_get_key(e) != UI_LV_KEY_ALT || i < 0 || !b->devs[i].paired || b->devs[i].busy != BT_IDLE)
		return;
	if (b->forget[0] && !strcmp(b->forget, b->devs[i].addr) && lv_tick_elaps(b->forget_at) < FORGET_MS) {
		LOGD("bt", "forget %s", b->forget);
		gui_action_post_str(ACT_BT_FORGET, b->forget);
		forget_disarm(b);
		return;
	}
	forget_disarm(b);
	snprintf(b->forget, sizeof(b->forget), "%s", b->devs[i].addr);
	snprintf(b->forget_name, sizeof(b->forget_name), "%s", b->devs[i].name);
	b->forget_at = lv_tick_get();
	ui_note_ex(LV_SYMBOL_TRASH, UI_NOTE_INFO, tr(S_BT_FORGET_AGAIN_FMT), b->forget_name, 0);
}

/* The body is a list: it brings the row in whole itself */
static void on_focused(lv_event_t *e)
{
	struct bt_screen *b = lv_event_get_user_data(e);

	forget_check(b);
	update_footer(b);
}

/* ---- the pairing question ------------------------------------------------- */

static void on_ask_yes(void *ud)
{
	struct bt_screen *b = ud;

	if (b->ask == BT_ASK_CONFIRM)
		gui_action_post_str_arg(ACT_BT_ANSWER, b->ask_addr, 1);
	b->ask = BT_ASK_NONE;
}

static void on_ask_no(void *ud)
{
	struct bt_screen *b = ud;

	if (!b->taking_away)	/* the player's No (or Cancel) */
		gui_action_post_str_arg(ACT_BT_ANSWER, b->ask_addr, 0);
	b->ask = BT_ASK_NONE;
}

/* The question taken away: answer says No for the player (its device gone) */
static void ask_close(struct bt_screen *b, bool answer_no)
{
	if (!b->dialog)
		return;
	LOGD("bt", "the question about %s goes%s", b->ask_addr, answer_no ? ": answered No" : "");
	b->taking_away = !answer_no;
	ui_dialog_cancel(b->dialog);
	b->taking_away = false;
	b->ask = BT_ASK_NONE;
}

static bool listed(const struct gui_ctx *c, const char *addr)
{
	for (int i = 0; i < c->bt.count; i++)
		if (!strcmp(c->bt.devs[i].addr, addr))
			return true;
	return false;
}

static void ask_update(struct bt_screen *b, const struct gui_ctx *c)
{
	char text[256], code[2 * BT_CODE_MAX + 2], typed[64];
	const char *s;
	size_t n, i, j = 0;

	/* about one device: gone with its request, another's, the device gone */
	if (b->dialog && (c->bt.request.ask == BT_ASK_NONE || c->bt.request.ask != b->ask ||
			  strcmp(c->bt.request.addr, b->ask_addr)))
		ask_close(b, false);
	if (b->dialog && !listed(c, b->ask_addr))
		ask_close(b, true);
	if (c->bt.request.ask == BT_ASK_NONE || !listed(c, c->bt.request.addr))
		return;
	lv_snprintf(text, sizeof(text), tr(c->bt.request.ask == BT_ASK_TYPE ? S_BT_TYPE_FMT : S_BT_CONFIRM_FMT),
		    c->bt.request.name);
	if (c->bt.request.ask == BT_ASK_TYPE && c->bt.request.typed >= 0) {
		lv_snprintf(typed, sizeof(typed), tr(S_BT_TYPED_FMT), c->bt.request.typed,
			    (int)strlen(c->bt.request.code));
		lv_snprintf(text + strlen(text), sizeof(text) - strlen(text), "\n%s", typed);
	}
	/* six digits read as two groups of three */
	s = c->bt.request.code;
	n = strlen(s);
	for (i = 0; i < n && j < sizeof(code) - 2; i++) {
		if (n == 6 && i == 3)
			code[j++] = ' ';
		code[j++] = s[i];
	}
	code[j] = '\0';
	if (b->dialog) {
		ui_dialog_text(b->dialog, text, code);
		return;
	}
	b->ask = c->bt.request.ask;
	snprintf(b->ask_addr, sizeof(b->ask_addr), "%s", c->bt.request.addr);
	LOGD("bt", "asks about %s", b->ask_addr);
	if (b->ask == BT_ASK_CONFIRM)
		ui_ask_owned(b->scr, text, code, tr(S_BT_NO), tr(S_BT_YES), on_ask_yes, on_ask_no, b, &b->dialog);
	else
		ui_ask_owned(b->scr, text, code, tr(S_CANCEL), NULL, NULL, on_ask_no, b, &b->dialog);
}

/* ---- the screen ----------------------------------------------------------- */

static void *bt_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct bt_screen *b = calloc(1, sizeof(*b));
	lv_obj_t *body, *r, *label;

	(void)parent;
	if (!b)
		return NULL;
	b->scr = console_screen(LV_SYMBOL_BLUETOOTH, tr(S_BT));
	body = b->body = screen_body(b->scr);
	lv_obj_set_style_pad_row(body, 0, 0);
	b->footer = footer_create(b->scr);
	b->hint = ui_hint_create(b->scr, body);

	ui_list(body);	/* whole rows, a bar while some are out */

	/* the switch first, in a row of the list: the row takes the focus
	 * (the frame of every row, inside the screen), A turns it over */
	r = b->head = console_row(body);
	lv_group_add_obj(lv_group_get_default(), r);
	lv_obj_add_event_cb(r, on_head_press, LV_EVENT_PRESSED, b);
	lv_obj_add_event_cb(r, on_head_click, LV_EVENT_CLICKED, b);
	lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, b);
	ui_icon_slot_create(r, UI_FONT_MID, LV_SYMBOL_BLUETOOTH);
	label = lv_label_create(r);
	lv_obj_set_flex_grow(label, 1);
	lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
	lv_label_set_text(label, tr(S_BT));
	b->head_spinner = ui_spinner_create(r, lv_font_get_line_height(UI_FONT_SMALL) * 3 / 4);
	b->sw = lv_switch_create(r);
	lv_group_remove_obj(b->sw);
	lv_obj_set_clickable(b->sw, false);
	lv_obj_set_size(b->sw, ui_px(50), ui_px(26));

	for (int g = 0; g < GROUPS; g++) {
		b->group[g] = ui_group_create(body, &b->group_text[g], g == G_NEARBY ? &b->spinner : NULL);
		lv_label_set_text(b->group_text[g], tr(g == G_CONNECTED ? S_GROUP_CONNECTED : g == G_PAIRED ?
						      S_BT_GROUP_PAIRED : S_BT_NEARBY));
		lv_obj_set_hidden(b->group[g], true);
	}
	for (int i = 0; i < BT_MAX_DEVS; i++) {
		r = b->rows[i] = console_row(body);
		lv_group_add_obj(lv_group_get_default(), r);
		lv_obj_add_event_cb(r, on_press, LV_EVENT_PRESSED, b);
		lv_obj_add_event_cb(r, on_click, LV_EVENT_CLICKED, b);
		lv_obj_add_event_cb(r, on_key, LV_EVENT_KEY, b);
		lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, b);
		b->icons[i] = ui_icon_slot_create(r, UI_FONT_MID, LV_SYMBOL_BLUETOOTH);
		label = b->names[i] = lv_label_create(r);
		lv_obj_set_flex_grow(label, 1);
		lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
		lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
		lv_obj_set_height(label, lv_font_get_line_height(UI_FONT_MID));
		b->states[i] = lv_label_create(r);
		lv_obj_set_style_text_font(b->states[i], UI_FONT_SMALL, 0);
		lv_obj_set_style_text_color(b->states[i], UI_COLOR_DIM, 0);
		lv_obj_set_hidden(r, true);
	}
	b->empty = ui_empty_create(b->scr, &b->empty_title, &b->empty_detail);

	gui_action_post(ACT_BT_DISCOVER, 1);
	*root = b->scr;
	return b;
}

static void show_row(struct bt_screen *b, int i, const struct bt_dev *d)
{
	char state[64];

	if (!lv_obj_is_hidden(b->rows[i]) && !memcmp(&b->devs[i], d, sizeof(*d)))
		return;
	b->devs[i] = *d;
	ui_set_text(b->icons[i], ui_bt_kind_symbol(d->kind));
	lv_obj_set_style_text_color(b->icons[i], d->connected ? UI_COLOR_ACCENT : lv_color_white(), 0);
	ui_set_text(b->names[i], d->name);
	switch (d->busy) {
	case BT_PAIRING:       lv_snprintf(state, sizeof(state), "%s", tr(S_STATE_PAIRING)); break;
	case BT_CONNECTING:    lv_snprintf(state, sizeof(state), "%s", tr(S_STATE_CONNECTING)); break;
	case BT_DISCONNECTING: lv_snprintf(state, sizeof(state), "%s", tr(S_STATE_DISCONNECTING)); break;
	default:
		if (d->connected && d->battery >= 0)
			lv_snprintf(state, sizeof(state), "%s \xc2\xb7 %d %%", tr(S_STATE_CONNECTED), d->battery);
		else if (d->connected || d->paired)
			lv_snprintf(state, sizeof(state), "%s", tr(d->connected ? S_STATE_CONNECTED : S_STATE_PAIRED));
		else
			state[0] = '\0';	/* nearby, nothing going on */
		break;
	}
	ui_set_text(b->states[i], state);
	lv_obj_set_hidden(b->states[i], !state[0]);
	lv_obj_set_hidden(b->rows[i], false);
}

static void put_at(lv_obj_t *obj, int at)
{
	if (lv_obj_get_index(obj) != at)
		lv_obj_move_to_index(obj, at);
}

static void update_list(struct bt_screen *b, const struct gui_ctx *c)
{
	lv_group_t *g = lv_obj_get_group(b->head);
	lv_obj_t *focused = g ? lv_group_get_focused(g) : NULL, *want = NULL;
	char focus_addr[BT_ADDR_MAX + 1] = "";
	int was = row_index(b, focused), i, k = 0, at = 1, n[GROUPS] = { 0 };
	int total = b->on ? c->bt.count : 0;

	if (was >= 0)
		memcpy(focus_addr, b->devs[was].addr, sizeof(focus_addr));
	for (int gr = 0; gr < GROUPS; gr++) {
		for (i = 0; i < total; i++)
			if (group_of(&c->bt.devs[i]) == (enum group)gr)
				n[gr]++;
		lv_obj_set_hidden(b->group[gr], !n[gr]);	/* a caption over rows only */
		put_at(b->group[gr], at++);
		for (i = 0; i < total && k < BT_MAX_DEVS; i++) {
			if (group_of(&c->bt.devs[i]) != (enum group)gr)
				continue;
			show_row(b, k, &c->bt.devs[i]);
			put_at(b->rows[k], at++);
			k++;
		}
	}
	b->count = k;
	for (i = k; i < BT_MAX_DEVS; i++)
		lv_obj_set_hidden(b->rows[i], true);
	lv_obj_set_hidden(b->spinner, !c->bt.discovering || !n[G_NEARBY]);
	lv_obj_set_hidden(b->head_spinner, !c->bt.discovering || !b->on || n[G_NEARBY] || !total);
	if (was >= 0) {
		/* stay on the same device (it may have moved to another group);
		 * if it is gone, on the same place */
		for (i = 0; i < b->count && !want; i++)
			if (!strcmp(b->devs[i].addr, focus_addr))
				want = b->rows[i];
		if (!want && b->count)
			want = b->rows[MIN(was, b->count - 1)];
		if (!want)
			want = b->head;
		if (want != focused) {
			lv_group_focus_obj(want);
			lv_obj_add_state(want, LV_STATE_FOCUS_KEY);
		}
	}
	forget_check(b);

	/* nothing to list: what is so, in the middle */
	lv_obj_set_hidden(b->empty, total > 0);
	if (!c->bt.available || !c->bt.adapter) {
		ui_set_text(b->empty_title, tr(S_BT_EMPTY_NONE));
		ui_set_text(b->empty_detail, tr(S_BT_EMPTY_NONE_WHY));
	} else {
		ui_set_text(b->empty_title, tr(!b->on ? S_BT_EMPTY_OFF : S_BT_EMPTY_SEARCHING));
		ui_set_text(b->empty_detail, "");
	}
	lv_obj_set_hidden(b->empty_detail, !*lv_label_get_text(b->empty_detail));
	LOGD("bt", "%d devices: %d connected, %d paired, %d nearby%s; captions %c%c%c, spinner %s", total,
	     n[G_CONNECTED], n[G_PAIRED], n[G_NEARBY], c->bt.discovering ? ", looking" : "",
	     lv_obj_is_hidden(b->group[G_CONNECTED]) ? '-' : 'C', lv_obj_is_hidden(b->group[G_PAIRED]) ? '-' : 'P',
	     lv_obj_is_hidden(b->group[G_NEARBY]) ? '-' : 'N',
	     !lv_obj_is_hidden(b->spinner) ? "after Devices nearby" : !lv_obj_is_hidden(b->head_spinner) ? "at the switch"
											     : "none");
	update_footer(b);
}

static void bt_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct bt_screen *b = self;
	bool ready = c->bt.available && c->bt.adapter;

	(void)changed;
	b->on = ready && c->bt.enabled && c->bt.powered;
	lv_obj_set_state(b->sw, LV_STATE_CHECKED, c->bt.enabled);
	lv_obj_set_state(b->sw, LV_STATE_DISABLED, !ready);
	console_row_disabled(b->head, !ready);	/* no adapter: grey all over */
	update_list(b, c);
	ask_update(b, c);
}

static void bt_deinit(void *self)
{
	struct bt_screen *b = self;

	gui_action_post(ACT_BT_DISCOVER, 0);
	/* the question goes with the screen (its objects are the screen's):
	 * nothing said for the player, nothing of ours called after this */
	ui_dialog_forget(b->dialog);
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
