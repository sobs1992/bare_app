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
 *
 * And a third: devices left unused are disconnected (bt_idle.h, the
 * setting's minutes: bt_set_idle_timeout()): a gamepad nothing is pressed
 * or moved on (drivers/input_pad.c tells; one it has no node of is left
 * alone: its use is not seen), headphones no sound goes to
 * (the route tells). Looked at every IDLE_CHECK_MS while Bluetooth is on
 * and has an adapter, never while a device is being paired or connected;
 * kept up to date with every change of the devices (one that comes back
 * by itself counts anew). Disconnected as the screen's Disconnect does: it
 * stays paired and trusted, comes back when it connects itself.
 */
#include <poll.h>
#include <string.h>
#include <time.h>

#include "core/bus.h"
#include "core/input.h"
#include "core/log.h"
#include "core/mainloop.h"
#include "core/util.h"
#include "hal/platform.h"
#include "bt_idle.h"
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
#define IDLE_CHECK_MS 20000	/* devices left unused looked for */
#define DEVS_MAX 64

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
	/* devices left unused */
	struct bt_idle idle;
	int idle_min;		/* the setting, 0 never */
	struct ml_timer *idle_timer;
	uint64_t (*mono)(void), (*boot)(void);	/* the clocks (tests: their own) */
} bt = { .fd = -1, .enabled = true };

static uint64_t boot_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_BOOTTIME, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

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

static void idle_check(bool decide);

static void drop(void)
{
	LOGI(TAG, "lost bluetoothd");
	mainloop_remove_fd(bt.ml, bt.fd);
	bt.ops->close(bt.h);
	bt.h = NULL;
	bt.fd = -1;
	memset(&bt.st, 0, sizeof(bt.st));
	bt.discovery_asked = bt.power_asked = false;
	idle_check(false);	/* none: what comes back counts from then */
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
	if (ev & (HAL_BT_EV_STATUS | HAL_BT_EV_DEVICES | HAL_BT_EV_AUDIO))
		idle_check(false);	/* one that came, went, came back */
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

/* ---- devices left unused ------------------------------------------------ */

static int dev_call(int (*fn)(void *h, const char *addr), const char *addr);

static void idle_check(bool decide)
{
	bool look = decide;
	struct hal_bt_dev devs[DEVS_MAX];
	struct bt_idle_dev in[BT_IDLE_MAX];
	char off[BT_IDLE_MAX][HAL_BT_ADDR_MAX + 1];
	struct pad_use pads[INPUT_PADS];
	int i, n, k, npads = 0, count;
	uint64_t heard = 0;
	struct ev e;

	if (!bt.h || !bt.enabled || !bt.st.adapter || !bt.st.powered || !bt.idle_min) {
		bt_idle_reset(&bt.idle);	/* counted anew from when it is on */
		return;
	}
	n = bt.ops->devices(bt.h, devs, DEVS_MAX);
	for (i = 0; i < n; i++)
		if (devs[i].busy == HAL_BT_PAIRING || devs[i].busy == HAL_BT_CONNECTING)
			decide = false;		/* not while a device is paired or connected */
#ifdef CONFIG_INPUT_PAD
	npads = input_pad_bt_use(pads, INPUT_PADS);
#endif
#ifdef CONFIG_AUDIO_ROUTE
	if (bt.audio.present)
		heard = route_headphones_heard();
#endif
	k = bt_idle_devs(devs, n, pads, npads, bt.audio.present ? bt.audio.addr : NULL, heard, in, BT_IDLE_MAX);
	if (look)	/* -v: what the look saw */
		for (i = 0; i < npads + k; i++) {
			const char *addr = i < npads ? pads[i].addr : in[i - npads].addr;
			uint64_t used = i < npads ? pads[i].used_ms : in[i - npads].used_ms;

			LOGD(TAG, "%s %s: used %lld s ago", i < npads ? "pad node" : "device", addr[0] ? addr : "(no address)",
			     used ? ((long long)bt.mono() - (long long)used) / 1000 : -1LL);
		}
	count = bt_idle_step(&bt.idle, in, k, decide, bt.mono(), bt.boot(), off, BT_IDLE_MAX);
	for (i = 0; i < count; i++) {
		LOGI(TAG, "%s: unused for %d min, disconnecting", off[i], bt.idle_min);
		if (dev_call(bt.ops->disconnect, off[i]) < 0) {
			LOGW(TAG, "%s: disconnect refused", off[i]);
			continue;
		}
		memset(&e, 0, sizeof(e));
		e.type = EV_BT_IDLE;
		memcpy(e.u.bt_idle.addr, off[i], sizeof(e.u.bt_idle.addr));
		bus_post(&e);
	}
}

static void on_idle_timer(void *ud)
{
	(void)ud;
	idle_check(true);
}

void bt_set_idle_timeout(int minutes)
{
	bt.idle_min = minutes > 0 ? minutes : 0;
	if (!bt.mono)
		bt.mono = now_ms;
	bt_idle_set_timeout(&bt.idle, (uint64_t)bt.idle_min * 60000, bt.mono());
	if (bt.idle_min)
		LOGI(TAG, "unused devices: disconnected after %d min", bt.idle_min);
	else
		LOGI(TAG, "unused devices: never disconnected");
	idle_check(false);	/* the ones connected now count from here */
}

void bt_service_test_clocks(uint64_t (*mono)(void), uint64_t (*boot)(void))
{
	bt.mono = mono ? mono : now_ms;
	bt.boot = boot ? boot : boot_ms;
}

void bt_service_idle_check(void)
{
	idle_check(true);
}

int bt_service_start(struct mainloop *ml, const struct platform *pf)
{
	bt.ml = ml;
	bt.ops = pf->bt.ops;
	bt.params = pf->bt.params;
	bt.have_last = false;
	if (!bt.mono)
		bt.mono = now_ms;
	if (!bt.boot)
		bt.boot = boot_ms;
	if (!bt.ops)
		return 0;
	/* the first try runs in the loop, after control has set bt_set_enabled() */
	bt.timer = mainloop_add_timer(ml, 0, RETRY_MS, on_timer, NULL);
	bt.idle_timer = mainloop_add_timer(ml, IDLE_CHECK_MS, IDLE_CHECK_MS, on_idle_timer, NULL);
	return bt.timer && bt.idle_timer ? 0 : -1;
}

void bt_service_stop(void)
{
	if (!bt.ops)
		return;
	mainloop_timer_cancel(bt.ml, bt.timer);
	mainloop_timer_cancel(bt.ml, bt.idle_timer);
	bt_idle_reset(&bt.idle);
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
	bt.idle_timer = NULL;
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
	idle_check(false);	/* off: forgotten; on: counted from now */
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
