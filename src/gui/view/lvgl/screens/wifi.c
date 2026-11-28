/*
 * Wi-Fi (CTX_WIFI), laid out as a console's (B4): the switch first, then
 * the networks in groups with a caption each, "Connected" (the one joined
 * or being joined), "Saved" (known ones in range), "Available" (the rest);
 * a group with nothing in it is not shown. A row: the signal in four steps
 * (ui_wifi_bars()), the name, a lock if it needs a key, its state in grey
 * at the right ("Connected · 192.168.1.23", "Saved", "Connecting…",
 * "Wrong key"). Scans when opened and then now and again: a spinner after
 * "Available" while it does. Nothing to list: what is so in the middle of
 * the body (off, no adapter, looking, none found). The hint line says what
 * the row in focus is (invariant 11).
 *
 * A on a network connects (a new secured one asks for the key on the key
 * screen), X twice forgets a saved one.
 *
 * Rows are made once and reused, so a new scan does not rebuild the list;
 * they are put in the order of the groups each time, and the focus follows
 * the network it was on (its group may change).
 */
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"
#include "core/util.h"
#include "gui/action.h"

#define RESCAN_MS 15000
#define FORGET_MS 3000		/* X twice within this time */

enum group { G_CONNECTED, G_SAVED, G_AVAILABLE, GROUPS };

struct wifi_screen {
	lv_obj_t *body, *head, *sw, *footer, *hint;
	lv_obj_t *group[GROUPS], *group_text[GROUPS], *spinner;
	lv_obj_t *empty, *empty_title, *empty_detail;
	lv_obj_t *rows[WIFI_MAX_NETS], *icons[WIFI_MAX_NETS], *names[WIFI_MAX_NETS];
	lv_obj_t *locks[WIFI_MAX_NETS], *states[WIFI_MAX_NETS];
	struct wifi_net nets[WIFI_MAX_NETS];	/* what the rows show, in their order */
	int count;
	enum wifi_link link;
	char ssid[WIFI_SSID_MAX + 1];		/* of the link */
	char ip[16];
	char wrong[WIFI_SSID_MAX + 1];		/* the last one a key was wrong for */
	lv_timer_t *rescan;
	int forget_row;				/* X pressed once on it, -1 none */
	uint32_t forget_at;
};

static struct wifi_screen *shown;	/* for wifi_screen_wrong_key() */

/* A on the switch's row: on or off (the switch is the row's picture of it) */
static void on_head_click(lv_event_t *e)
{
	struct wifi_screen *w = lv_event_get_user_data(e);

	if (!lv_obj_has_state(w->sw, LV_STATE_DISABLED))
		gui_action_post(ACT_WIFI_ENABLE, !lv_obj_has_state(w->sw, LV_STATE_CHECKED));
}

static void on_rescan(lv_timer_t *t)
{
	(void)t;
	gui_action_post(ACT_WIFI_SCAN, 0);
}

static int row_index(struct wifi_screen *w, lv_obj_t *row)
{
	int i;

	for (i = 0; i < w->count; i++)
		if (w->rows[i] == row)
			return i;
	return -1;
}

static bool is_current(const struct wifi_screen *w, const struct wifi_net *n)
{
	return w->link >= WIFI_CONNECTING && !strcmp(n->ssid, w->ssid);
}

static enum group group_of(const struct wifi_screen *w, const struct wifi_net *n)
{
	return is_current(w, n) ? G_CONNECTED : n->saved ? G_SAVED : G_AVAILABLE;
}

static void on_click(lv_event_t *e)
{
	struct wifi_screen *w = lv_event_get_user_data(e);
	int i = row_index(w, lv_event_get_current_target(e));
	const struct wifi_net *n;

	if (i < 0)
		return;
	n = &w->nets[i];
	if (is_current(w, n))
		return;		/* already there */
	if (!strcmp(w->wrong, n->ssid))
		w->wrong[0] = '\0';	/* tried again: its state from now on */
	if (n->saved || !n->secured) {
		gui_action_post_secret(ACT_WIFI_CONNECT, n->ssid, "");
	} else {
		gui_action_post_str(ACT_WIFI_ASK_KEY, n->ssid);
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_WIFI_KEY);
	}
}

/* What the buttons do on the row focused, what the row is (the body is a
 * list: it brings the row in whole itself) */
static void hints(struct wifi_screen *w)
{
	lv_group_t *g = lv_obj_get_group(w->head);
	lv_obj_t *f = g ? lv_group_get_focused(g) : NULL;
	int i = row_index(w, f);
	const struct wifi_net *n = i >= 0 ? &w->nets[i] : NULL;

	if (f == w->head) {
		if (lv_obj_has_state(w->sw, LV_STATE_DISABLED))
			footer_set(w->footer, "B", tr(S_BACK), NULL);
		else
			footer_set(w->footer, "B", tr(S_BACK), "A", tr(S_CHANGE), NULL);
		ui_hint_set(w->hint, lv_obj_has_state(w->sw, LV_STATE_CHECKED) ? tr(S_WIFI_HINT_SWITCH) : "");
	} else if (n && is_current(w, n)) {
		footer_set(w->footer, "X", tr(S_FORGET), "B", tr(S_BACK), NULL);
		ui_hint_set(w->hint, tr(S_HINT_FORGET));
	} else if (n && n->saved) {
		footer_set(w->footer, "X", tr(S_FORGET), "B", tr(S_BACK), "A", tr(S_CONNECT), NULL);
		ui_hint_set(w->hint, tr(S_HINT_FORGET));
	} else if (n) {
		footer_set(w->footer, "B", tr(S_BACK), "A", tr(S_CONNECT), NULL);
		ui_hint_set(w->hint, tr(n->secured ? S_WIFI_HINT_KEY : S_WIFI_HINT_OPEN));
	} else {
		footer_set(w->footer, "B", tr(S_BACK), NULL);
		ui_hint_set(w->hint, "");
	}
}

static void on_focused(lv_event_t *e)
{
	hints(lv_event_get_user_data(e));
}

static void on_key(lv_event_t *e)
{
	struct wifi_screen *w = lv_event_get_user_data(e);
	int i = row_index(w, lv_event_get_current_target(e));
	char text[96];

	if (lv_event_get_key(e) != UI_LV_KEY_ALT || i < 0 || !w->nets[i].saved)
		return;
	if (w->forget_row == i && lv_tick_elaps(w->forget_at) < FORGET_MS) {
		gui_action_post_str(ACT_WIFI_FORGET, w->nets[i].ssid);
		w->forget_row = -1;
		return;
	}
	w->forget_row = i;
	w->forget_at = lv_tick_get();
	lv_snprintf(text, sizeof(text), tr(S_WIFI_FORGET_AGAIN_FMT), w->nets[i].ssid);
	ui_note(LV_SYMBOL_TRASH, UI_NOTE_INFO, text);
}

static lv_obj_t *dim_small(lv_obj_t *parent)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, UI_FONT_SMALL, 0);
	lv_obj_set_style_text_color(l, UI_COLOR_DIM, 0);
	lv_label_set_text(l, "");
	return l;
}

static void *wifi_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct wifi_screen *w = calloc(1, sizeof(*w));
	lv_obj_t *scr, *body, *r, *label;
	int i;

	(void)parent;
	if (!w)
		return NULL;
	w->forget_row = -1;
	w->link = -1;
	scr = console_screen(LV_SYMBOL_WIFI, tr(S_WIFI));
	body = w->body = screen_body(scr);
	lv_obj_set_style_pad_row(body, 0, 0);
	w->footer = footer_create(scr);
	w->hint = ui_hint_create(scr, body);

	ui_list(body);	/* whole rows, a bar while some are out */

	/* the switch first, in a row of the list: the row takes the focus
	 * (the frame of every row, inside the screen), A turns it over */
	r = w->head = console_row(body);
	lv_group_add_obj(lv_group_get_default(), r);
	lv_obj_add_event_cb(r, on_head_click, LV_EVENT_CLICKED, w);
	lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, w);
	ui_icon_slot_create(r, UI_FONT_MID, LV_SYMBOL_WIFI);
	label = lv_label_create(r);
	lv_obj_set_flex_grow(label, 1);
	lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
	lv_label_set_text(label, tr(S_WIFI));
	w->sw = lv_switch_create(r);
	lv_group_remove_obj(w->sw);
	lv_obj_set_clickable(w->sw, false);
	lv_obj_set_size(w->sw, ui_px(50), ui_px(26));

	for (int g = 0; g < GROUPS; g++) {
		w->group[g] = ui_group_create(body, &w->group_text[g], g == G_AVAILABLE ? &w->spinner : NULL);
		lv_label_set_text(w->group_text[g], tr(g == G_CONNECTED ? S_GROUP_CONNECTED : g == G_SAVED ?
						      S_GROUP_SAVED : S_GROUP_AVAILABLE));
		lv_obj_set_hidden(w->group[g], true);
	}
	for (i = 0; i < WIFI_MAX_NETS; i++) {
		r = w->rows[i] = console_row(body);
		lv_group_add_obj(lv_group_get_default(), r);
		lv_obj_add_event_cb(r, on_click, LV_EVENT_CLICKED, w);
		lv_obj_add_event_cb(r, on_key, LV_EVENT_KEY, w);
		lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, w);
		/* the icons on the grid: the names start at one x */
		w->icons[i] = ui_wifi_icon_create(r, UI_FONT_MID);
		label = w->names[i] = lv_label_create(r);
		lv_obj_set_flex_grow(label, 1);
		lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
		lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
		lv_obj_set_height(label, lv_font_get_line_height(UI_FONT_MID));
		w->locks[i] = dim_small(r);
		lv_label_set_text(w->locks[i], UI_SYMBOL_LOCK);
		w->states[i] = dim_small(r);
		lv_obj_set_hidden(r, true);
	}
	w->empty = ui_empty_create(scr, &w->empty_title, &w->empty_detail);

	shown = w;
	gui_action_post(ACT_WIFI_SCAN, 0);
	w->rescan = lv_timer_create(on_rescan, RESCAN_MS, NULL);
	*root = scr;
	return w;
}

/* Net n in row i, unless it shows it already as it is */
static void show_row(struct wifi_screen *w, int i, const struct wifi_net *n)
{
	char state[64];
	bool cur = is_current(w, n);
	lv_color_t state_color = UI_COLOR_DIM;

	if (cur && w->link == WIFI_CONNECTED && w->ip[0])
		lv_snprintf(state, sizeof(state), "%s \xc2\xb7 %s", tr(S_STATE_CONNECTED), w->ip);
	else if (cur && w->link == WIFI_CONNECTED)
		lv_snprintf(state, sizeof(state), "%s", tr(S_STATE_GETTING_IP));
	else if (cur)
		lv_snprintf(state, sizeof(state), "%s", tr(S_STATE_CONNECTING));
	else if (!strcmp(w->wrong, n->ssid)) {
		lv_snprintf(state, sizeof(state), "%s", tr(S_STATE_WRONG_KEY));
		state_color = UI_COLOR_WARN;
	} else if (n->saved)
		lv_snprintf(state, sizeof(state), "%s", tr(S_STATE_SAVED));
	else
		state[0] = '\0';
	w->nets[i] = *n;
	ui_wifi_icon_set(w->icons[i], ui_wifi_bars(n->signal));
	lv_obj_set_style_text_color(w->icons[i], cur && w->link == WIFI_CONNECTED ? UI_COLOR_ACCENT
						 : lv_color_white(), 0);
	ui_set_text(w->names[i], n->ssid);
	lv_obj_set_hidden(w->locks[i], !n->secured);
	ui_set_text(w->states[i], state);
	lv_obj_set_hidden(w->states[i], !state[0]);
	lv_obj_set_style_text_color(w->states[i], state_color, 0);
	lv_obj_set_hidden(w->rows[i], false);
}

/* obj at index at of the body, unless it is there */
static void put_at(lv_obj_t *obj, int at)
{
	if (lv_obj_get_index(obj) != at)
		lv_obj_move_to_index(obj, at);
}

static void update_list(struct wifi_screen *w, const struct gui_ctx *c)
{
	lv_group_t *g = lv_obj_get_group(w->head);
	lv_obj_t *focused = g ? lv_group_get_focused(g) : NULL, *want;
	int was = row_index(w, focused), i, k = 0, at = 1, n[GROUPS] = { 0 };
	char focus_ssid[WIFI_SSID_MAX + 1] = "";
	bool on = c->wifi.available && c->wifi.enabled;
	int total = on ? c->wifi.count : 0;

	if (was >= 0)
		memcpy(focus_ssid, w->nets[was].ssid, sizeof(focus_ssid));
	/* the rows in the groups' order, each group after its caption */
	for (int gr = 0; gr < GROUPS; gr++) {
		for (i = 0; i < total; i++)
			if (group_of(w, &c->wifi.nets[i]) == (enum group)gr)
				n[gr]++;
		lv_obj_set_hidden(w->group[gr], !n[gr] && !(gr == G_AVAILABLE && c->wifi.scanning && total));
		put_at(w->group[gr], at++);
		for (i = 0; i < total && k < WIFI_MAX_NETS; i++) {
			if (group_of(w, &c->wifi.nets[i]) != (enum group)gr)
				continue;
			show_row(w, k, &c->wifi.nets[i]);
			put_at(w->rows[k], at++);
			k++;
		}
	}
	w->count = k;
	for (i = k; i < WIFI_MAX_NETS; i++)
		lv_obj_set_hidden(w->rows[i], true);
	lv_obj_set_hidden(w->spinner, !c->wifi.scanning);
	if (was >= 0) {
		/* stay on the same network; if it is gone, on the same place */
		for (i = 0; i < w->count && strcmp(w->nets[i].ssid, focus_ssid); i++)
			;
		if (i == w->count)
			i = MIN(was, w->count - 1);
		want = i >= 0 ? w->rows[i] : w->head;
		if (want != focused) {
			lv_group_focus_obj(want);
			lv_obj_add_state(want, LV_STATE_FOCUS_KEY);
			w->forget_row = -1;
		}
	}

	/* nothing to list: what is so, in the middle */
	lv_obj_set_hidden(w->empty, total > 0);
	if (!c->wifi.available) {
		ui_set_text(w->empty_title, tr(S_WIFI_EMPTY_NONE));
		ui_set_text(w->empty_detail, tr(S_WIFI_EMPTY_NONE_WHY));
	} else {
		ui_set_text(w->empty_title, tr(!c->wifi.enabled ? S_WIFI_EMPTY_OFF : c->wifi.scanning ?
					       S_WIFI_EMPTY_SEARCHING : S_NO_NETWORKS));
		ui_set_text(w->empty_detail, "");
	}
	lv_obj_set_hidden(w->empty_detail, !*lv_label_get_text(w->empty_detail));
	LOGD("wifi", "%d networks: %d connected%s%s%s, %d saved, %d available%s", total, n[G_CONNECTED],
	     n[G_CONNECTED] ? " (" : "", n[G_CONNECTED] ? w->ssid : "", n[G_CONNECTED] ? ")" : "", n[G_SAVED],
	     n[G_AVAILABLE], c->wifi.scanning ? ", scanning" : "");
	hints(w);
}

/* NOTIFY_WIFI_WRONG_KEY: the network being joined says so in its row */
void wifi_screen_wrong_key(void)
{
	if (!shown || !shown->ssid[0])
		return;
	memcpy(shown->wrong, shown->ssid, sizeof(shown->wrong));
	if (view_ctx())
		update_list(shown, view_ctx());
}

static void wifi_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct wifi_screen *w = self;

	(void)changed;
	if (c->wifi.link >= WIFI_CONNECTING)	/* the last one tried, for a wrong key */
		memcpy(w->ssid, c->wifi.ssid, sizeof(w->ssid));
	w->link = c->wifi.link;
	memcpy(w->ip, c->wifi.ip, sizeof(w->ip));
	if (w->link == WIFI_CONNECTING && !strcmp(w->wrong, w->ssid))
		w->wrong[0] = '\0';	/* being tried again */

	lv_obj_set_state(w->sw, LV_STATE_CHECKED, c->wifi.enabled);
	lv_obj_set_state(w->sw, LV_STATE_DISABLED, !c->wifi.available);
	console_row_disabled(w->head, !c->wifi.available);	/* no adapter: grey all over */
	update_list(w, c);
}

static void wifi_deinit(void *self)
{
	struct wifi_screen *w = self;

	if (shown == w)
		shown = NULL;
	lv_timer_delete(w->rescan);
	/* LVGL deletes the rows after this: none of them may take the focus
	 * (and call us, hints()) as the one focused goes */
	if (lv_obj_get_group(w->head))
		lv_group_remove_all_objs(lv_obj_get_group(w->head));
	free(w);
}

const struct widget_ops wifi_screen = {
	.name = "wifi",
	.deps = CTX_WIFI,
	.init = wifi_init,
	.update = wifi_update,
	.deinit = wifi_deinit,
};
