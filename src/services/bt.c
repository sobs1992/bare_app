/*
 * Bluetooth service (control thread). bluetoothd comes and goes with its
 * USB adapter (the SDK starts it when one is plugged in): until the driver
 * opens it is tried again every few seconds, and again after it is lost.
 *
 * The one owner of two policies:
 *   - the adapter's power follows the setting (bt_set_enabled()), also an
 *     adapter that comes later;
 *   - discovery runs while it is wanted (the Bluetooth screen is open),
 *     the adapter is on and no device is being paired or connected
 *     (BlueZ pairs and connects badly while it scans). Pairing requests
 *     nobody asked for are accepted only while it is wanted, too.
 * After every call into the driver its queue is read (bt_bluez.c: a call
 * may read what the fd then no longer shows).
 *
 * Headphones the driver has (audio()) are where the games' sound goes
 * (audio/route.h): the route opens them while sound comes.
 */
#include <poll.h>
#include <string.h>

#include "core/bus.h"
#include "core/log.h"
#include "core/mainloop.h"
#include "core/util.h"
#include "hal/platform.h"
#include "services.h"
#ifdef CONFIG_AUDIO_ROUTE
#include "audio/route.h"
#endif

#define TAG "bt"
#define RETRY_MS 3000		/* bluetoothd missing: try again */
/* A discovery asked for is taken as done this long; after it what
 * bluetoothd does counts (it stops by itself too, or refused) */
#define ASKED_MS 5000
#define PUMP_MAX 8		/* process() rounds after a call */

static struct {
	struct mainloop *ml;
	const struct hal_bt_ops *ops;
	const void *params;
	void *h;
	int fd;
	bool enabled;
	bool want_discovery;
	bool discovery_asked;	/* what the last discover() asked for */
	uint64_t asked_at;
	bool power_asked;	/* set_powered() sent since the adapter came */
	struct hal_bt_status st;	/* the last status read */
	struct hal_bt_audio audio;	/* ...and headphones */
	struct ml_timer *timer;
	struct ev last;
	bool have_last;
} bt = { .fd = -1, .enabled = true };

static void post(enum ev_type type)
{
	struct ev e = { .type = type };

	bus_post(&e);
}

static void post_status(void)
{
	struct ev e;

	memset(&e, 0, sizeof(e));
	e.type = EV_BT_STATUS;
	e.u.bt.available = bt.h != NULL;
	e.u.bt.enabled = bt.enabled;
	e.u.bt.st = bt.st;
	e.u.bt.audio = bt.audio;
	if (bt.have_last && !memcmp(&bt.last, &e, sizeof(e)))
		return;
	bt.last = e;
	bt.have_last = true;
	LOGD(TAG, "%s, adapter %d, powered %d, discovering %d", e.u.bt.available ? "up" : "no bluetoothd",
	     bt.st.adapter, bt.st.powered, bt.st.discovering);
	bus_post(&e);
}

/* A device is being paired or connected: discovery waits */
static bool devices_busy(void)
{
	struct hal_bt_dev devs[64];
	int i, n = bt.ops->devices(bt.h, devs, 64);

	for (i = 0; i < n; i++)
		if (devs[i].busy == HAL_BT_PAIRING || devs[i].busy == HAL_BT_CONNECTING)
			return true;
	return false;
}

static void handle(uint32_t ev);

/* Handle ev, then what the calls it led to have queued */
static void pump(uint32_t ev)
{
	int i;

	handle(ev);
	for (i = 0; i < PUMP_MAX && bt.h && (ev = bt.ops->process(bt.h)); i++)
		handle(ev);
}

static void drain(void)
{
	pump(0);
}

static void discover(bool on)
{
	bt.discovery_asked = on;
	bt.asked_at = now_ms();
	bt.ops->discover(bt.h, on);
}

/* The policies above, against the status just read */
static void follow(void)
{
	bool want;

	if (!bt.st.adapter) {
		bt.power_asked = bt.discovery_asked = false;
		return;
	}
	if (bt.st.powered != bt.enabled && !bt.power_asked) {
		LOGI(TAG, "adapter %s", bt.enabled ? "on" : "off");
		bt.power_asked = true;
		bt.ops->set_powered(bt.h, bt.enabled);
	}
	if (bt.st.powered == bt.enabled)
		bt.power_asked = false;		/* done: a later change is asked again */
	if (bt.discovery_asked != bt.st.discovering && now_ms() - bt.asked_at > ASKED_MS)
		bt.discovery_asked = bt.st.discovering;
	want = bt.want_discovery && bt.st.powered && bt.enabled && !devices_busy();
	if (want != bt.discovery_asked)
		discover(want);
}

/* The headphones the sound goes to: the driver's, none while off */
static void follow_audio(void)
{
	struct hal_bt_audio a;

	memset(&a, 0, sizeof(a));
	if (bt.h && bt.ops->audio && bt.enabled)
		bt.ops->audio(bt.h, &a);
	if (!memcmp(&a, &bt.audio, sizeof(a)))
		return;
	bt.audio = a;
	LOGI(TAG, "headphones: %s", a.present ? a.addr : "none");
#ifdef CONFIG_AUDIO_ROUTE
	route_set_headphones(bt.ops->audio_open, a.present ? a.path : NULL, a.rate, a.channels);
#endif
	post_status();
}

static void drop(void)
{
	LOGI(TAG, "lost bluetoothd");
	mainloop_remove_fd(bt.ml, bt.fd);
	bt.ops->close(bt.h);
	bt.h = NULL;
	bt.fd = -1;
	memset(&bt.st, 0, sizeof(bt.st));
	bt.discovery_asked = bt.power_asked = false;
	follow_audio();
	post_status();
	post(EV_BT_DEVICES);
	post(EV_BT_REQUEST);
}

static void handle(uint32_t ev)
{
	struct hal_bt_result res;
	struct ev e;

	if (ev & HAL_BT_EV_LOST) {
		drop();
		return;
	}
	while ((ev & HAL_BT_EV_DONE) && bt.ops->result(bt.h, &res) == 1) {
		memset(&e, 0, sizeof(e));
		e.type = EV_BT_DONE;
		e.u.bt_done = res;
		bus_post(&e);
	}
	if (ev & HAL_BT_EV_REQUEST)
		post(EV_BT_REQUEST);
	if (ev & HAL_BT_EV_DEVICES)
		post(EV_BT_DEVICES);
	if (ev & (HAL_BT_EV_STATUS | HAL_BT_EV_DEVICES)) {
		bt.ops->status(bt.h, &bt.st);
		post_status();
		follow();	/* may call: the next process() reads its queue */
	}
	if (ev & (HAL_BT_EV_AUDIO | HAL_BT_EV_DEVICES))
		follow_audio();	/* the headphones' device may have gone */
}

static void on_fd(int fd, short revents, void *ud)
{
	uint32_t ev;

	(void)fd;
	(void)ud;
	ev = bt.ops->process(bt.h);
	if (revents & (POLLERR | POLLHUP))
		ev |= HAL_BT_EV_LOST;
	pump(ev);
}

static void try_open(void)
{
	bt.h = bt.ops->open(bt.params);
	if (!bt.h)
		return;
	bt.fd = bt.ops->fd(bt.h);
	if (bt.fd >= 0)
		mainloop_add_fd(bt.ml, bt.fd, POLLIN, on_fd, NULL);
	bt.ops->accept_incoming(bt.h, bt.want_discovery);
	bt.have_last = false;
	pump(HAL_BT_EV_STATUS | HAL_BT_EV_DEVICES | HAL_BT_EV_REQUEST);
}

static void on_timer(void *ud)
{
	(void)ud;
	if (!bt.h)
		try_open();
}

int bt_service_start(struct mainloop *ml, const struct platform *pf)
{
	bt.ml = ml;
	bt.ops = pf->bt.ops;
	bt.params = pf->bt.params;
	bt.have_last = false;
	if (!bt.ops)
		return 0;
	/* the first try runs in the loop, after control has set bt_set_enabled() */
	bt.timer = mainloop_add_timer(ml, 0, RETRY_MS, on_timer, NULL);
	return bt.timer ? 0 : -1;
}

void bt_service_stop(void)
{
	if (!bt.ops)
		return;
	mainloop_timer_cancel(bt.ml, bt.timer);
	if (bt.h) {
		if (bt.discovery_asked)
			discover(false);
		if (bt.fd >= 0)
			mainloop_remove_fd(bt.ml, bt.fd);
		bt.ops->close(bt.h);
	}
	bt.h = NULL;
	bt.fd = -1;
	follow_audio();		/* none */
	bt.ops = NULL;
	bt.timer = NULL;
}

bool bt_available(void)
{
	return bt.h != NULL;
}

void bt_set_enabled(bool on)
{
	bt.enabled = on;
	bt.power_asked = false;
	if (!bt.h)
		return;
	post_status();
	follow();
	follow_audio();
	drain();
}

void bt_set_discovery(bool on)
{
	bt.want_discovery = on;
	if (!bt.h)
		return;
	bt.ops->accept_incoming(bt.h, on);
	follow();
	drain();
}

int bt_devices(struct hal_bt_dev *devs, int max)
{
	return bt.h ? bt.ops->devices(bt.h, devs, max) : 0;
}

int bt_request(struct hal_bt_request *req)
{
	memset(req, 0, sizeof(*req));
	return bt.h ? bt.ops->request(bt.h, req) : -1;
}

/* A call on a device: discovery stops before it starts (follow()) */
static int dev_call(int (*fn)(void *h, const char *addr), const char *addr)
{
	int ret;

	if (!bt.h || !bt.enabled)
		return -1;
	if (bt.discovery_asked && (fn == bt.ops->pair || fn == bt.ops->connect))
		discover(false);
	ret = fn(bt.h, addr);
	drain();
	return ret;
}

int bt_pair(const char *addr)
{
	return bt.ops ? dev_call(bt.ops->pair, addr) : -1;
}

int bt_connect(const char *addr)
{
	return bt.ops ? dev_call(bt.ops->connect, addr) : -1;
}

int bt_disconnect(const char *addr)
{
	return bt.ops ? dev_call(bt.ops->disconnect, addr) : -1;
}

int bt_forget(const char *addr)
{
	return bt.ops ? dev_call(bt.ops->forget, addr) : -1;
}

int bt_answer(bool yes)
{
	int ret;

	if (!bt.h)
		return -1;
	ret = bt.ops->answer(bt.h, yes);
	drain();
	return ret;
}
