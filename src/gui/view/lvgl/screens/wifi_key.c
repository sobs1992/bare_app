/*
 * Key for a new Wi-Fi network (the one in CTX_WIFI wifi.asked) on the one
 * on-screen keyboard (widgets/keyboard.c, invariant 9): the header names
 * the network, the field shows the key as it is typed (on a gamepad every
 * character costs several presses, and mistakes must be visible), the keys
 * under it. F1, Start or the done key connects and goes back (a key of 8
 * to 63 characters), B goes back without it.
 */
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "gui/action.h"

struct wifi_key {
	lv_obj_t *scr;
	struct ui_kb *kb;
	char ssid[WIFI_SSID_MAX + 1];
};

static void on_done(void *ud, const char *key)
{
	struct wifi_key *k = ud;
	size_t n = strlen(key);

	if (n < 8 || n > 63) {
		ui_kb_error(k->kb, tr(S_WIFI_KEY_SHORT));	/* under the field: the keyboard stays */
		return;
	}
	gui_action_post_secret(ACT_WIFI_CONNECT, k->ssid, key);
	gui_action_post(ACT_BACK, 0);
}

static void on_cancel(void *ud)
{
	(void)ud;
	gui_action_post(ACT_BACK, 0);
}

static void on_input(const struct gp_event *ev, void *ud)
{
	struct wifi_key *k = ud;

	if (k->kb)
		ui_kb_input(k->kb, ev);
}

/* The keyboard for the network asked (made again if another one is) */
static void open_kb(struct wifi_key *k)
{
	char title[WIFI_SSID_MAX + 64];
	struct ui_kb_cfg cfg = {
		.symbol = LV_SYMBOL_WIFI, .title = title, .placeholder = tr(S_WIFI_KEY),
		/* F1 "OK", as every keyboard's: "Connect" cut the footer at 480
		 * (B-2's review 2); the title says what the key is for */
		.max_len = 63, .secret = true,
		.done = on_done, .cancel = on_cancel, .ud = k,
	};

	lv_snprintf(title, sizeof(title), tr(S_WIFI_KEY_TITLE_FMT), k->ssid);
	ui_kb_close(k->kb);
	k->kb = ui_kb_open(k->scr, &cfg);
}

static void *wifi_key_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct wifi_key *k = calloc(1, sizeof(*k));

	(void)parent;
	if (!k)
		return NULL;
	k->scr = lv_obj_create(NULL);
	screen_console_style(k->scr);
	open_kb(k);
	view_input_grab(on_input, k);
	view_input_keys(k, true);	/* a USB keyboard types too */
	*root = k->scr;
	return k;
}

static void wifi_key_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct wifi_key *k = self;

	(void)changed;
	if (!strcmp(k->ssid, c->wifi.asked))
		return;
	memcpy(k->ssid, c->wifi.asked, sizeof(k->ssid));
	open_kb(k);
}

static void wifi_key_deinit(void *self)
{
	struct wifi_key *k = self;

	view_input_release(k);
	ui_kb_forget(k->kb);	/* its panel goes with the screen */
	free(k);
}

const struct widget_ops wifi_key_screen = {
	.name = "wifi-key",
	.deps = CTX_WIFI,
	.init = wifi_key_init,
	.update = wifi_key_update,
	.deinit = wifi_key_deinit,
};
