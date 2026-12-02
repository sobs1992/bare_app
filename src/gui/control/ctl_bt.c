/*
 * Bluetooth: the adapter and the devices into CTX_BT, the Bluetooth
 * actions. On/off is kept in the settings file; pairings are kept by
 * bluetoothd.
 *
 * Toasts: what the user asked for ends with one (paired, connected, or
 * why not: EV_BT_DONE); a paired device that comes or goes by itself (a
 * pad switched on or off) gets one when it is seen to, never while it is
 * being paired, connected or disconnected on request. A pairing the user
 * cancelled is not reported as refused. A device the service disconnected
 * for being left unused (EV_BT_IDLE) gets one of its own.
 *
 * The minutes a pad or headphones may stay unused (the setting bt_idle,
 * BT_IDLE_DEFAULT; 0 never) go to the service at start and when changed.
 */
#include <stdio.h>
#include <string.h>

#include "control.h"
#include "core/bus.h"
#include "core/log.h"
#include "gui/ctx.h"
#include "gui/notify.h"
#include "services/config.h"
#include "services/services.h"

#define TAG "bt"
#define BT_IDLE_DEFAULT 10	/* minutes */
#define BT_IDLE_MAX_MIN 120

_Static_assert(BT_ADDR_MAX == HAL_BT_ADDR_MAX && BT_NAME_MAX == HAL_BT_NAME_MAX &&
	       BT_CODE_MAX == HAL_BT_CODE_MAX, "ctx.h and hal.h: the same sizes");

#define SUBS 5

static struct {
	int subs[SUBS];
	int count;			/* of the last read */
	struct hal_bt_dev devs[BT_MAX_DEVS];
	char cancelled[BT_ADDR_MAX + 1];	/* the user said no to its pairing */
} cb;

static enum bt_kind kind_of(enum hal_bt_kind k)
{
	switch (k) {
	case HAL_BT_GAMEPAD:    return BT_GAMEPAD;
	case HAL_BT_KEYBOARD:   return BT_KEYBOARD;
	case HAL_BT_MOUSE:      return BT_MOUSE;
	case HAL_BT_HEADPHONES: return BT_HEADPHONES;
	case HAL_BT_SPEAKER:    return BT_SPEAKER;
	case HAL_BT_PHONE:      return BT_PHONE;
	case HAL_BT_COMPUTER:   return BT_COMPUTER;
	default:                return BT_OTHER;
	}
}

static enum bt_busy busy_of(enum hal_bt_busy b)
{
	switch (b) {
	case HAL_BT_PAIRING:       return BT_PAIRING;
	case HAL_BT_CONNECTING:    return BT_CONNECTING;
	case HAL_BT_DISCONNECTING: return BT_DISCONNECTING;
	default:                   return BT_IDLE;
	}
}

static enum bt_error error_of(enum hal_bt_error e)
{
	switch (e) {
	case HAL_BT_ERR_NONE:      return BT_ERR_NONE;
	case HAL_BT_ERR_NO_ANSWER: return BT_ERR_NO_ANSWER;
	case HAL_BT_ERR_REFUSED:   return BT_ERR_REFUSED;
	default:                   return BT_ERR_FAILED;
	}
}

static const struct hal_bt_dev *find(const struct hal_bt_dev *devs, int n, const char *addr)
{
	int i;

	for (i = 0; i < n; i++)
		if (!strcmp(devs[i].addr, addr))
			return &devs[i];
	return NULL;
}

static const char *name_of(const char *addr)
{
	const struct hal_bt_dev *d = find(cb.devs, cb.count, addr);

	return d ? d->name : addr;
}

/* Paired devices that came or went by themselves */
static void tell_changes(const struct hal_bt_dev *now, int n)
{
	const struct hal_bt_dev *was;
	int i;

	for (i = 0; i < n; i++) {
		was = find(cb.devs, cb.count, now[i].addr);
		if (!now[i].paired || now[i].busy != HAL_BT_IDLE || !was || was->busy != HAL_BT_IDLE ||
		    !was->paired || was->connected == now[i].connected)
			continue;
		LOGI(TAG, "%s %s", now[i].name, now[i].connected ? "connected" : "disconnected");
		gui_notify_post_str(NOTIFY_BT_CONNECTED, now[i].connected, now[i].name);
	}
}

static void refresh_devices(void)
{
	struct hal_bt_dev devs[BT_MAX_DEVS];
	struct gui_ctx *c;
	int n = bt_devices(devs, BT_MAX_DEVS), i, connected = 0;

	/* against the last list: none at start or once bluetoothd went, so
	 * what is there then is no news */
	tell_changes(devs, n);
	memcpy(cb.devs, devs, sizeof(devs[0]) * (size_t)n);
	cb.count = n;
	c = ctx_lock();
	for (i = 0; i < n; i++) {
		struct bt_dev *d = &c->bt.devs[i];

		memset(d, 0, sizeof(*d));
		memcpy(d->addr, devs[i].addr, sizeof(d->addr));
		memcpy(d->name, devs[i].name, sizeof(d->name));
		d->kind = kind_of(devs[i].kind);
		d->paired = devs[i].paired;
		d->connected = devs[i].connected;
		d->audio = devs[i].audio;
		d->busy = busy_of(devs[i].busy);
		d->battery = devs[i].battery;
		connected += devs[i].connected;
	}
	c->bt.count = n;
	c->bt.connected = connected;
	ctx_unlock(CTX_BT);
}

static void on_status(const struct ev *e, void *ud)
{
	struct gui_ctx *c;

	(void)ud;
	c = ctx_lock();
	c->bt.available = e->u.bt.available;
	c->bt.adapter = e->u.bt.st.adapter;
	c->bt.enabled = e->u.bt.enabled;
	c->bt.powered = e->u.bt.st.powered;
	c->bt.discovering = e->u.bt.st.discovering;
	snprintf(c->bt.name, sizeof(c->bt.name), "%s", e->u.bt.st.name);
	snprintf(c->bt.model, sizeof(c->bt.model), "%s", e->u.bt.st.model);
	c->bt.audio = e->u.bt.audio.present;
	snprintf(c->bt.audio_name, sizeof(c->bt.audio_name), "%s",
		 e->u.bt.audio.present ? name_of(e->u.bt.audio.addr) : "");
	ctx_unlock(CTX_BT);
}

static void on_devices(const struct ev *e, void *ud)
{
	(void)e;
	(void)ud;
	refresh_devices();
}

static void on_request(const struct ev *e, void *ud)
{
	struct hal_bt_request req;
	struct gui_ctx *c;

	(void)e;
	(void)ud;
	bt_request(&req);
	c = ctx_lock();
	memset(&c->bt.request, 0, sizeof(c->bt.request));
	c->bt.request.ask = req.ask == HAL_BT_ASK_TYPE ? BT_ASK_TYPE :
			    req.ask == HAL_BT_ASK_CONFIRM ? BT_ASK_CONFIRM : BT_ASK_NONE;
	if (c->bt.request.ask != BT_ASK_NONE) {
		snprintf(c->bt.request.addr, sizeof(c->bt.request.addr), "%s", req.addr);
		snprintf(c->bt.request.name, sizeof(c->bt.request.name), "%s", name_of(req.addr));
		snprintf(c->bt.request.code, sizeof(c->bt.request.code), "%s", req.code);
		c->bt.request.typed = req.typed;
	}
	ctx_unlock(CTX_BT);
}

static void on_done(const struct ev *e, void *ud)
{
	const struct hal_bt_result *r = &e->u.bt_done;
	enum bt_error err = error_of(r->error);
	const char *name = name_of(r->addr);

	(void)ud;
	LOGI(TAG, "%s %s: %d", r->pairing ? "pairing" : "connecting", r->addr, err);
	if (err == BT_ERR_NONE) {
		gui_notify_post_str(r->pairing ? NOTIFY_BT_PAIRED : NOTIFY_BT_CONNECTED, 1, name);
	} else if (err == BT_ERR_REFUSED && r->pairing && !strcmp(cb.cancelled, r->addr)) {
		;	/* the user said no */
	} else {
		gui_notify_post_str(NOTIFY_BT_FAILED, NOTIFY_BT_FAIL(r->pairing, err), name);
	}
	if (r->pairing)
		cb.cancelled[0] = '\0';
}

static void on_idle(const struct ev *e, void *ud)
{
	(void)ud;
	LOGI(TAG, "%s disconnected: unused", e->u.bt_idle.addr);
	gui_notify_post_str(NOTIFY_BT_IDLE, 0, name_of(e->u.bt_idle.addr));
}

/* Minutes as the setting may say them, the default otherwise */
static int idle_minutes(int m)
{
	return m >= 0 && m <= BT_IDLE_MAX_MIN ? m : BT_IDLE_DEFAULT;
}

static void set_idle(int minutes)
{
	struct gui_ctx *c = ctx_lock();

	c->bt.idle_min = minutes;
	ctx_unlock(CTX_BT);
	bt_set_idle_timeout(minutes);
}

static int bt_init(const struct control_env *env)
{
	struct gui_ctx *c;
	bool on = config_get_int("bluetooth", 1) != 0;
	int i;

	(void)env;
	memset(&cb, 0, sizeof(cb));
	cb.subs[0] = bus_subscribe(EV_BT_STATUS, on_status, NULL);
	cb.subs[1] = bus_subscribe(EV_BT_DEVICES, on_devices, NULL);
	cb.subs[2] = bus_subscribe(EV_BT_REQUEST, on_request, NULL);
	cb.subs[3] = bus_subscribe(EV_BT_DONE, on_done, NULL);
	cb.subs[4] = bus_subscribe(EV_BT_IDLE, on_idle, NULL);
	for (i = 0; i < SUBS; i++)
		if (cb.subs[i] <= 0)
			return -1;
	c = ctx_lock();
	c->bt.enabled = on;
	ctx_unlock(CTX_BT);
	bt_set_enabled(on);	/* the service applies it once bluetoothd answers */
	set_idle(idle_minutes(config_get_int("bt_idle", BT_IDLE_DEFAULT)));
	return 0;
}

static void bt_action(const struct gui_action *a)
{
	struct gui_ctx *c;
	int ret = 0;

	switch (a->type) {
	case ACT_BT_ENABLE:
		config_set_int("bluetooth", a->arg != 0);
		c = ctx_lock();
		c->bt.enabled = a->arg != 0;
		ctx_unlock(CTX_BT);
		bt_set_enabled(a->arg != 0);
		break;
	case ACT_BT_DISCOVER:
		bt_set_discovery(a->arg != 0);
		break;
	case ACT_SET_BT_IDLE:
		config_set_int("bt_idle", idle_minutes(a->arg));
		set_idle(idle_minutes(a->arg));
		break;
	case ACT_BT_PAIR:
		LOGI(TAG, "pair %s", a->str);
		cb.cancelled[0] = '\0';
		ret = bt_pair(a->str);
		break;
	case ACT_BT_CONNECT:
		LOGI(TAG, "connect %s", a->str);
		ret = bt_connect(a->str);
		break;
	case ACT_BT_DISCONNECT:
		LOGI(TAG, "disconnect %s", a->str);
		bt_disconnect(a->str);
		break;
	case ACT_BT_FORGET:
		LOGI(TAG, "forget %s", a->str);
		bt_forget(a->str);
		break;
	case ACT_BT_ANSWER: {
		bool same;

		/* the answer is about one device's request (str): not another's
		 * that came meanwhile (B-2's review 12) */
		c = ctx_lock();
		same = c->bt.request.ask != BT_ASK_NONE && !strcmp(c->bt.request.addr, a->str);
		if (same && !a->arg)
			snprintf(cb.cancelled, sizeof(cb.cancelled), "%s", c->bt.request.addr);
		ctx_unlock(0);
		if (!same) {
			LOGI(TAG, "answer for %s: no such request now, nothing said", a->str);
			break;
		}
		bt_answer(a->arg != 0);
		break;
	}
	default:
		break;
	}
	if (ret < 0)
		gui_notify_post_str(NOTIFY_BT_FAILED, NOTIFY_BT_FAIL(a->type == ACT_BT_PAIR, BT_ERR_FAILED),
				    name_of(a->str));
}

static void bt_deinit(void)
{
	int i;

	for (i = 0; i < SUBS; i++)
		bus_unsubscribe(cb.subs[i]);
}

const struct control_ops ctl_bt = {
	.name = "bt",
	.init = bt_init,
	.on_action = bt_action,
	.deinit = bt_deinit,
};
