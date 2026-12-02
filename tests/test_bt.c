/*
 * Bluetooth and gamepads. Bluetooth: the BlueZ driver's mirror of bluetoothd fed with the D-Bus
 * messages bluetoothd sends (built here), and the service's policies with
 * a driver of the test's own, through the service's and ctl_bt's real
 * entries (actions in, events and notifications out):
 *   - discovery runs while it is wanted, the adapter is on and nothing is
 *     being paired or connected; one call per change, none repeated while
 *     bluetoothd has not answered; a pairing stops it first
 *   - the adapter's power follows the setting, also an adapter that comes
 *   - a lost bluetoothd is opened again
 *   - toasts: a paired device that comes or goes by itself, never one
 *     being paired or connected, nothing for the first list; a pairing
 *     the user cancelled is no failure
 * Headphones: bluealsa's PCMs mirrored, the A2DP sink of a device on the
 * adapter used is the one; the route takes the sound to their rate and
 * channels at the volume, continuous across its chunks.
 * A pad's battery (hid-playstation, hid-nintendo: power_supply of scope
 * Device) is never the device's (battlog, sysmon).
 * Gamepads (drivers/input_pad.c, core/input.c): a pad's stick with its
 * round dead zone; a pad and the device's own controls as sources side by
 * side: a button held by either is held, a stick is where the one pushed
 * furthest puts it, the device's stick jittering at rest never takes it
 * from a pad.
 * Devices left unused (services/bt_idle.c, the pads' use, the service):
 * the rule with clocks of the test's own (test_idle_rule), what the service
 * gives it (test_idle_devs), the pads' use and address (test_pad_use,
 * test_pad_bt_addr), and the whole through ctl_bt and the service with the
 * fake driver and clocks (test_idle_service): a pad left alone goes at the
 * timeout, one used, headphones playing never; a gamepad whose use is not
 * seen (no pad node) never; a keyboard never; "never",
 * a change on the way, Bluetooth off or unpowered, a device being
 * connected, a sleep, a gap, a device back by itself, bluetoothd lost: no
 * disconnect at once; the setting kept in the settings file.
 */
#include <dbus/dbus.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <math.h>

#include "core/bus.h"
#include "core/input.h"
#include "core/mainloop.h"
#include "audio/route.h"
#include "drivers/bt_bluez.h"
#include "drivers/input_pad.h"
#include "gui/action.h"
#include "gui/control/control.h"
#include "gui/ctx.h"
#include "gui/notify.h"
#include "hal/platform.h"
#include "services/battlog.h"
#include "services/bt_idle.h"
#include "services/config.h"
#include "services/services.h"
#include "services/sysmon.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define NEAR(a, b) (fabsf((a) - (b)) < 1e-3f)

/* ---- D-Bus messages as bluetoothd sends them --------------------------- */

static void prop(DBusMessageIter *props, const char *key, int type, const void *val)
{
	DBusMessageIter e, v;
	char sig[2] = { (char)type, 0 };

	dbus_message_iter_open_container(props, DBUS_TYPE_DICT_ENTRY, NULL, &e);
	dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &key);
	dbus_message_iter_open_container(&e, DBUS_TYPE_VARIANT, sig, &v);
	dbus_message_iter_append_basic(&v, type, val);
	dbus_message_iter_close_container(&e, &v);
	dbus_message_iter_close_container(props, &e);
}

static void p_str(DBusMessageIter *p, const char *k, const char *s) { prop(p, k, DBUS_TYPE_STRING, &s); }
static void p_bool(DBusMessageIter *p, const char *k, int b) { dbus_bool_t x = b; prop(p, k, DBUS_TYPE_BOOLEAN, &x); }
static void p_i16(DBusMessageIter *p, const char *k, int n) { dbus_int16_t x = (dbus_int16_t)n; prop(p, k, DBUS_TYPE_INT16, &x); }
static void p_u32(DBusMessageIter *p, const char *k, unsigned n) { dbus_uint32_t x = n; prop(p, k, DBUS_TYPE_UINT32, &x); }
static void p_byte(DBusMessageIter *p, const char *k, int n) { unsigned char x = (unsigned char)n; prop(p, k, DBUS_TYPE_BYTE, &x); }

static void p_uuids(DBusMessageIter *props, const char *const *uuids)
{
	DBusMessageIter e, v, a;
	const char *key = "UUIDs";

	dbus_message_iter_open_container(props, DBUS_TYPE_DICT_ENTRY, NULL, &e);
	dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &key);
	dbus_message_iter_open_container(&e, DBUS_TYPE_VARIANT, "as", &v);
	dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "s", &a);
	for (; *uuids; uuids++)
		dbus_message_iter_append_basic(&a, DBUS_TYPE_STRING, uuids);
	dbus_message_iter_close_container(&v, &a);
	dbus_message_iter_close_container(&e, &v);
	dbus_message_iter_close_container(props, &e);
}

/* What an object has: its interfaces, each with a function adding its
 * properties */
typedef void (*props_fn)(DBusMessageIter *props);

struct iface {
	const char *name;
	props_fn fn;
};

static void add_ifaces(DBusMessageIter *it, const struct iface *ifs)
{
	DBusMessageIter arr, e, props;

	dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "{sa{sv}}", &arr);
	for (; ifs->name; ifs++) {
		dbus_message_iter_open_container(&arr, DBUS_TYPE_DICT_ENTRY, NULL, &e);
		dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &ifs->name);
		dbus_message_iter_open_container(&e, DBUS_TYPE_ARRAY, "{sv}", &props);
		if (ifs->fn)
			ifs->fn(&props);
		dbus_message_iter_close_container(&e, &props);
		dbus_message_iter_close_container(&arr, &e);
	}
	dbus_message_iter_close_container(it, &arr);
}

struct object {
	const char *path;
	struct iface ifs[4];
};

static DBusMessage *managed(const struct object *objs, int n)
{
	DBusMessage *m = dbus_message_new(DBUS_MESSAGE_TYPE_METHOD_RETURN);
	DBusMessageIter it, arr, e;
	int i;

	dbus_message_iter_init_append(m, &it);
	dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{oa{sa{sv}}}", &arr);
	for (i = 0; i < n; i++) {
		dbus_message_iter_open_container(&arr, DBUS_TYPE_DICT_ENTRY, NULL, &e);
		dbus_message_iter_append_basic(&e, DBUS_TYPE_OBJECT_PATH, &objs[i].path);
		add_ifaces(&e, objs[i].ifs);
		dbus_message_iter_close_container(&arr, &e);
	}
	dbus_message_iter_close_container(&it, &arr);
	return m;
}

static DBusMessage *added(const struct object *o)
{
	DBusMessage *m = dbus_message_new_signal("/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded");
	DBusMessageIter it;

	dbus_message_iter_init_append(m, &it);
	dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &o->path);
	add_ifaces(&it, o->ifs);
	return m;
}

static DBusMessage *removed(const char *path, const char *iface)
{
	DBusMessage *m = dbus_message_new_signal("/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved");
	DBusMessageIter it, a;

	dbus_message_iter_init_append(m, &it);
	dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &path);
	dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &a);
	dbus_message_iter_append_basic(&a, DBUS_TYPE_STRING, &iface);
	dbus_message_iter_close_container(&it, &a);
	return m;
}

/* PropertiesChanged of path's iface: fn's properties, gone the invalidated one (or NULL) */
static DBusMessage *changed(const char *path, const char *iface, props_fn fn, const char *invalidated)
{
	DBusMessage *m = dbus_message_new_signal(path, "org.freedesktop.DBus.Properties", "PropertiesChanged");
	DBusMessageIter it, props, a;

	dbus_message_iter_init_append(m, &it);
	dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &iface);
	dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &props);
	if (fn)
		fn(&props);
	dbus_message_iter_close_container(&it, &props);
	dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &a);
	if (invalidated)
		dbus_message_iter_append_basic(&a, DBUS_TYPE_STRING, &invalidated);
	dbus_message_iter_close_container(&it, &a);
	return m;
}

static uint32_t feed(struct bluez *b, DBusMessage *m)
{
	uint32_t ev = bluez_model_feed(b, m);

	dbus_message_unref(m);
	return ev;
}

/* hci0 on, hci1 too (with a device of its own, never listed while hci0 is there) */
static void hci0(DBusMessageIter *p)
{
	p_str(p, "Address", "00:1A:7D:DA:71:13");
	p_str(p, "Alias", "odroid");
	p_bool(p, "Powered", 1);
	p_bool(p, "Discovering", 0);
}
static void hci1(DBusMessageIter *p)
{
	p_str(p, "Address", "00:1A:7D:DA:71:14");
	p_str(p, "Alias", "second");
	p_bool(p, "Powered", 1);
}
/* a paired pad, connected, with its battery */
static void pad(DBusMessageIter *p)
{
	p_str(p, "Address", "E4:17:D8:00:00:01");
	p_str(p, "Name", "Xbox Wireless Controller");
	p_str(p, "Alias", "Xbox Wireless Controller");
	p_str(p, "Icon", "input-gaming");
	p_bool(p, "Paired", 1);
	p_bool(p, "Connected", 1);
}
static void pad_battery(DBusMessageIter *p) { p_byte(p, "Percentage", 77); }
/* headphones heard by discovery, by their class only (no icon) */
static void phones(DBusMessageIter *p)
{
	static const char *const uuids[] = { "0000110B-0000-1000-8000-00805F9B34FB", NULL };

	p_str(p, "Address", "38:18:4C:00:00:02");
	p_str(p, "Name", "WH-1000XM4");
	p_str(p, "Alias", "WH-1000XM4");
	p_u32(p, "Class", 0x240404);
	p_i16(p, "RSSI", -60);
	p_uuids(p, uuids);
}
/* something heard without a name: not listed */
static void nameless(DBusMessageIter *p)
{
	p_str(p, "Address", "7A:00:00:00:00:03");
	p_str(p, "Alias", "7A-00-00-00-00-03");
	p_i16(p, "RSSI", -80);
}
/* a keyboard heard by its LE appearance */
static void keyboard(DBusMessageIter *p)
{
	dbus_uint16_t a = 0x03c1;

	p_str(p, "Address", "34:88:5D:00:00:03");
	p_str(p, "Name", "Keyboard K380");
	p_str(p, "Alias", "Keyboard K380");
	prop(p, "Appearance", DBUS_TYPE_UINT16, &a);
	p_i16(p, "RSSI", -50);
}
static void on_adapter1(DBusMessageIter *p) { p_str(p, "Address", "00:1A:7D:DA:71:15"); }
static void off_line(DBusMessageIter *p) { p_bool(p, "Connected", 0); }
static void battery_low(DBusMessageIter *p) { p_byte(p, "Percentage", 12); }
static void discovering(DBusMessageIter *p) { p_bool(p, "Discovering", 1); }

static const struct hal_bt_dev *dev(const struct hal_bt_dev *d, int n, const char *addr)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(d[i].addr, addr))
			return &d[i];
	return NULL;
}

static void test_model(void)
{
	const struct object objs[] = {
		{ "/org/bluez", { { "org.bluez.AgentManager1", NULL }, { NULL } } },
		{ "/org/bluez/hci0", { { "org.bluez.Adapter1", hci0 }, { NULL } } },
		{ "/org/bluez/hci1", { { "org.bluez.Adapter1", hci1 }, { NULL } } },
		{ "/org/bluez/hci0/dev_E4_17_D8_00_00_01",
		  { { "org.bluez.Device1", pad }, { "org.bluez.Battery1", pad_battery }, { NULL } } },
		{ "/org/bluez/hci0/dev_38_18_4C_00_00_02", { { "org.bluez.Device1", phones }, { NULL } } },
		{ "/org/bluez/hci0/dev_7A_00_00_00_00_03", { { "org.bluez.Device1", nameless }, { NULL } } },
		{ "/org/bluez/hci1/dev_E4_17_D8_00_00_09", { { "org.bluez.Device1", pad }, { NULL } } },
	};
	const struct object kbd = { "/org/bluez/hci0/dev_34_88_5D_00_00_03", { { "org.bluez.Device1", keyboard }, { NULL } } };
	const struct object hci0_again = { "/org/bluez/hci0", { { "org.bluez.Adapter1", on_adapter1 }, { NULL } } };
	struct bluez *b = bluez_model_new();
	struct hal_bt_status st;
	struct hal_bt_dev d[8];
	const struct hal_bt_dev *x;
	uint32_t ev;
	int n;

	ev = feed(b, managed(objs, (int)(sizeof(objs) / sizeof(objs[0]))));
	CHECK(ev & HAL_BT_EV_STATUS && ev & HAL_BT_EV_DEVICES);
	bt_bluez.status(b, &st);
	CHECK(st.adapter && st.powered && !st.discovering);
	CHECK(!strcmp(st.name, "odroid") && !strcmp(st.addr, "00:1A:7D:DA:71:13"));
	/* hci0's: the paired pad first, then the headphones; not the nameless
	 * one, not hci1's pad */
	n = bt_bluez.devices(b, d, 8);
	CHECK(n == 2);
	CHECK(!strcmp(d[0].addr, "E4:17:D8:00:00:01") && d[0].paired && d[0].connected);
	CHECK(d[0].kind == HAL_BT_GAMEPAD && d[0].battery == 77 && !d[0].audio && d[0].rssi == 0);
	CHECK(!strcmp(d[1].name, "WH-1000XM4") && !d[1].paired && d[1].audio && d[1].rssi == -60);
	CHECK(d[1].kind == HAL_BT_HEADPHONES && d[1].battery == -1);
	CHECK(bt_bluez.devices(b, d, 1) == 1);		/* max kept */

	/* the pad goes; its battery changes; the headphones go out of hearing */
	ev = feed(b, changed("/org/bluez/hci0/dev_E4_17_D8_00_00_01", "org.bluez.Device1", off_line, NULL));
	CHECK(ev == HAL_BT_EV_DEVICES);
	feed(b, changed("/org/bluez/hci0/dev_E4_17_D8_00_00_01", "org.bluez.Battery1", battery_low, NULL));
	feed(b, changed("/org/bluez/hci0/dev_38_18_4C_00_00_02", "org.bluez.Device1", NULL, "RSSI"));
	n = bt_bluez.devices(b, d, 8);
	CHECK(n == 1 && !d[0].connected && d[0].battery == 12);
	/* the adapter discovers */
	ev = feed(b, changed("/org/bluez/hci0", "org.bluez.Adapter1", discovering, NULL));
	CHECK(ev == HAL_BT_EV_STATUS);
	bt_bluez.status(b, &st);
	CHECK(st.discovering);

	/* a keyboard heard: listed, by name after the paired ones */
	ev = feed(b, added(&kbd));
	CHECK(ev & HAL_BT_EV_DEVICES);
	n = bt_bluez.devices(b, d, 8);
	x = dev(d, n, "34:88:5D:00:00:03");
	CHECK(n == 2 && x == &d[1] && x->kind == HAL_BT_KEYBOARD);
	/* the battery goes away, then the device */
	feed(b, removed("/org/bluez/hci0/dev_E4_17_D8_00_00_01", "org.bluez.Battery1"));
	n = bt_bluez.devices(b, d, 8);
	CHECK(dev(d, n, "E4:17:D8:00:00:01")->battery == -1);
	feed(b, removed("/org/bluez/hci0/dev_E4_17_D8_00_00_01", "org.bluez.Device1"));
	n = bt_bluez.devices(b, d, 8);
	CHECK(n == 1 && !strcmp(d[0].addr, "34:88:5D:00:00:03"));
	/* a change of an object no longer there does not make it again */
	ev = feed(b, changed("/org/bluez/hci0/dev_E4_17_D8_00_00_01", "org.bluez.Device1", pad, NULL));
	CHECK(ev == 0 && bt_bluez.devices(b, d, 8) == 1);
	/* nor of something not bluetoothd's */
	CHECK(feed(b, changed("/org/bluealsa/hci0", "org.bluealsa.PCM1", NULL, NULL)) == 0);

	/* hci0 unplugged: hci1 is the one now, with its pad */
	ev = feed(b, removed("/org/bluez/hci0", "org.bluez.Adapter1"));
	CHECK(ev & HAL_BT_EV_STATUS);
	bt_bluez.status(b, &st);
	CHECK(st.adapter && !strcmp(st.name, "second"));
	n = bt_bluez.devices(b, d, 8);
	CHECK(n == 1 && !strcmp(d[0].addr, "E4:17:D8:00:00:01"));
	/* hci1 too: none */
	feed(b, removed("/org/bluez/hci1", "org.bluez.Adapter1"));
	bt_bluez.status(b, &st);
	CHECK(!st.adapter && bt_bluez.devices(b, d, 8) == 0);
	/* one comes back, sorted to the front again */
	feed(b, added(&hci0_again));
	bt_bluez.status(b, &st);
	CHECK(st.adapter && !strcmp(st.addr, "00:1A:7D:DA:71:15"));
	bluez_model_free(b);
}

static void test_kind_error(void)
{
	CHECK(bluez_kind("input-gaming", 0, 0, false) == HAL_BT_GAMEPAD);
	CHECK(bluez_kind("audio-card", 0, 0, true) == HAL_BT_SPEAKER);
	CHECK(bluez_kind(NULL, 0x002508, 0, false) == HAL_BT_GAMEPAD);	/* DualShock 4 */
	CHECK(bluez_kind(NULL, 0x002540, 0, false) == HAL_BT_KEYBOARD);
	CHECK(bluez_kind(NULL, 0x002580, 0, false) == HAL_BT_MOUSE);
	CHECK(bluez_kind(NULL, 0, 0x03c4, false) == HAL_BT_GAMEPAD);	/* LE gamepad */
	CHECK(bluez_kind(NULL, 0, 0x03c2, false) == HAL_BT_MOUSE);
	CHECK(bluez_kind(NULL, 0x5a020c, 0, false) == HAL_BT_PHONE);
	CHECK(bluez_kind(NULL, 0, 0, true) == HAL_BT_HEADPHONES);
	CHECK(bluez_kind("", 0, 0, false) == HAL_BT_OTHER);

	CHECK(bluez_error(NULL, NULL) == HAL_BT_ERR_NONE);
	CHECK(bluez_error("org.bluez.Error.AlreadyExists", NULL) == HAL_BT_ERR_NONE);
	CHECK(bluez_error("org.bluez.Error.AlreadyConnected", NULL) == HAL_BT_ERR_NONE);
	CHECK(bluez_error("org.bluez.Error.AuthenticationFailed", NULL) == HAL_BT_ERR_REFUSED);
	CHECK(bluez_error("org.bluez.Error.AuthenticationCanceled", NULL) == HAL_BT_ERR_REFUSED);
	CHECK(bluez_error("org.bluez.Error.AuthenticationTimeout", NULL) == HAL_BT_ERR_NO_ANSWER);
	CHECK(bluez_error("org.bluez.Error.Failed", "br-connection-page-timeout") == HAL_BT_ERR_NO_ANSWER);
	CHECK(bluez_error("org.bluez.Error.Failed", "Page Timeout") == HAL_BT_ERR_NO_ANSWER);
	CHECK(bluez_error("org.bluez.Error.Failed", "le-connection-abort-by-local") == HAL_BT_ERR_NO_ANSWER);
	CHECK(bluez_error("org.bluez.Error.Failed", "br-connection-profile-unavailable") == HAL_BT_ERR_FAILED);
}

static void pcm_sink(DBusMessageIter *p)
{
	const char *dev = "/org/bluez/hci0/dev_38_18_4C_00_00_02";
	dbus_uint16_t f = 0x8210;

	prop(p, "Device", DBUS_TYPE_OBJECT_PATH, &dev);
	p_str(p, "Transport", "A2DP-source");
	p_str(p, "Mode", "sink");
	prop(p, "Format", DBUS_TYPE_UINT16, &f);
	p_byte(p, "Channels", 2);
	p_u32(p, "Sampling", 44100);
}
/* the same device's other side (as a sink of ours: not where we play) */
static void pcm_source(DBusMessageIter *p)
{
	const char *dev = "/org/bluez/hci0/dev_38_18_4C_00_00_02";
	dbus_uint16_t f = 0x8210;

	prop(p, "Device", DBUS_TYPE_OBJECT_PATH, &dev);
	p_str(p, "Transport", "A2DP-sink");
	p_str(p, "Mode", "source");
	prop(p, "Format", DBUS_TYPE_UINT16, &f);
	p_byte(p, "Channels", 2);
	p_u32(p, "Sampling", 48000);
}
/* headphones on hci1 */
static void pcm_hci1(DBusMessageIter *p)
{
	const char *dev = "/org/bluez/hci1/dev_38_18_4C_00_00_09";
	dbus_uint16_t f = 0x8210;

	prop(p, "Device", DBUS_TYPE_OBJECT_PATH, &dev);
	p_str(p, "Transport", "A2DP-source");
	p_str(p, "Mode", "sink");
	prop(p, "Format", DBUS_TYPE_UINT16, &f);
	p_byte(p, "Channels", 2);
	p_u32(p, "Sampling", 48000);
}
static void rate48(DBusMessageIter *p) { p_u32(p, "Sampling", 48000); }

static void test_model_pcm(void)
{
	const struct object bz[] = {
		{ "/org/bluez/hci0", { { "org.bluez.Adapter1", hci0 }, { NULL } } },
		{ "/org/bluez/hci1", { { "org.bluez.Adapter1", hci1 }, { NULL } } },
		{ "/org/bluez/hci0/dev_38_18_4C_00_00_02", { { "org.bluez.Device1", phones }, { NULL } } },
	};
	const struct object ba[] = {
		{ "/org/bluealsa/hci1/dev_38_18_4C_00_00_09/a2dpsrc/sink", { { "org.bluealsa.PCM1", pcm_hci1 }, { NULL } } },
		{ "/org/bluealsa/hci0/dev_38_18_4C_00_00_02/a2dpsnk/source", { { "org.bluealsa.PCM1", pcm_source }, { NULL } } },
	};
	const struct object sink = { "/org/bluealsa/hci0/dev_38_18_4C_00_00_02/a2dpsrc/sink",
				     { { "org.bluealsa.PCM1", pcm_sink }, { NULL } } };
	struct bluez *b = bluez_model_new();
	struct hal_bt_audio a;
	uint32_t ev;

	feed(b, managed(bz, 3));
	/* bluealsa's: hci1's headphones and a source PCM: none to play to */
	ev = feed(b, managed(ba, 2));
	CHECK(ev & HAL_BT_EV_AUDIO);
	bt_bluez.audio(b, &a);
	CHECK(!a.present);
	/* the headphones on hci0 come */
	ev = feed(b, added(&sink));
	CHECK(ev == HAL_BT_EV_AUDIO);
	bt_bluez.audio(b, &a);
	CHECK(a.present && !strcmp(a.addr, "38:18:4C:00:00:02") && a.rate == 44100 && a.channels == 2);
	CHECK(!strcmp(a.path, "/org/bluealsa/hci0/dev_38_18_4C_00_00_02/a2dpsrc/sink"));
	/* their codec at 48 kHz now */
	ev = feed(b, changed(sink.path, "org.bluealsa.PCM1", rate48, NULL));
	CHECK(ev == HAL_BT_EV_AUDIO);
	bt_bluez.audio(b, &a);
	CHECK(a.present && a.rate == 48000);
	/* gone */
	ev = feed(b, removed(sink.path, "org.bluealsa.PCM1"));
	CHECK(ev == HAL_BT_EV_AUDIO);
	bt_bluez.audio(b, &a);
	CHECK(!a.present);
	/* hci0 unplugged: hci1's headphones are the ones */
	feed(b, removed("/org/bluez/hci0", "org.bluez.Adapter1"));
	bt_bluez.audio(b, &a);
	CHECK(a.present && a.rate == 48000 && !strcmp(a.path, ba[0].path));
	bluez_model_free(b);
}

/* ---- the headphones' samples ------------------------------------------------ */

static void test_resample(void)
{
	struct route_resampler r;
	int16_t in[2 * 480], out[2 * 600];
	double err = 0, want;
	int i, k, n, total = 0, chunk;

	CHECK(route_gain(100) == 1 && route_gain(0) == 0 && NEAR(route_gain(50), 0.125f));
	CHECK(route_gain(150) == 1 && route_gain(-5) == 0);

	/* 48 kHz stereo at full volume: the same samples, chunk after chunk */
	memset(&r, 0, sizeof(r));
	for (chunk = 0; chunk < 3; chunk++) {
		for (i = 0; i < 480; i++) {
			in[2 * i] = (int16_t)(chunk * 480 + i);
			in[2 * i + 1] = (int16_t)-(chunk * 480 + i);
		}
		k = route_resample(&r, in, 480, out, 600, 48000, 2, 1);
		CHECK(k == 480);
		for (i = 0; i < k; i++)
			if (out[2 * i] != in[2 * i] || out[2 * i + 1] != in[2 * i + 1])
				break;
		CHECK(i == k);
	}

	/* 44.1 kHz: a second of input gives a second of frames, a sine stays
	 * one (linear: a small error), no seam between chunks: chunks of 457
	 * frames and 997 Hz put the seams at every fraction of a frame */
	memset(&r, 0, sizeof(r));
	for (chunk = 0; chunk < 105; chunk++) {
		for (i = 0; i < 457; i++) {
			double t = (chunk * 457 + i) / 48000.0;

			in[2 * i] = in[2 * i + 1] = (int16_t)lrint(10000 * sin(2 * M_PI * 997 * t));
		}
		n = route_resample(&r, in, 457, out, 600, 44100, 2, 1);
		for (i = 0; i < n; i++) {
			want = 10000 * sin(2 * M_PI * 997 * (total + i) / 44100.0);
			err = fmax(err, fabs(out[2 * i] - want));
		}
		total += n;
	}
	CHECK(abs(total - 105 * 457 * 44100 / 48000) <= 1);
	CHECK(err < 10000 * 0.01);	/* within 1% of full scale */

	/* mono, at half volume */
	memset(&r, 0, sizeof(r));
	for (i = 0; i < 480; i++) {
		in[2 * i] = 8000;
		in[2 * i + 1] = 0;
	}
	k = route_resample(&r, in, 480, out, 600, 48000, 1, route_gain(50));
	CHECK(k == 480 && out[0] == 500 && out[479] == 500);
	/* loud enough to clip: kept in range */
	for (i = 0; i < 480; i++)
		in[2 * i] = in[2 * i + 1] = -32768;
	k = route_resample(&r, in, 480, out, 600, 48000, 2, 1);
	CHECK(out[2 * 10] == -32768);
	/* no room: what fits */
	k = route_resample(&r, in, 480, out, 100, 48000, 2, 1);
	CHECK(k == 100);
}

/* ---- the service with a driver of the test's own --------------------------- */

#define FAKE_DEVS 3

static struct {
	int efd;
	bool can_open;
	bool opened;
	bool echo;		/* bluetoothd does what is asked (Discovering follows) */
	struct hal_bt_status st;
	struct hal_bt_dev devs[FAKE_DEVS];
	uint32_t pending;
	char log[512];
	struct hal_bt_result res;
	bool has_res;
	struct hal_bt_request req;
	bool incoming;
	struct hal_bt_audio audio;
} fk;

static void fk_log(const char *s)
{
	if (strlen(fk.log) + strlen(s) + 2 < sizeof(fk.log)) {
		if (fk.log[0])
			strcat(fk.log, " ");
		strcat(fk.log, s);
	}
}

/* Something happened in "bluetoothd": the fd says so */
static void fk_raise(uint32_t ev)
{
	uint64_t one = 1;

	fk.pending |= ev;
	if (write(fk.efd, &one, sizeof(one)) < 0)
		perror("eventfd");
}

static void *fk_open(const void *p)
{
	(void)p;
	if (!fk.can_open)
		return NULL;
	fk.opened = true;
	fk_log("open");
	return &fk;
}
static int fk_fd(void *h) { (void)h; return fk.efd; }
static uint32_t fk_process(void *h)
{
	uint64_t n;
	uint32_t ev = fk.pending;

	(void)h;
	if (read(fk.efd, &n, sizeof(n)) < 0) {
		/* nothing raised */
	}
	fk.pending = 0;
	return ev;
}
static int fk_status(void *h, struct hal_bt_status *st) { (void)h; *st = fk.st; return 0; }
static int fk_devices(void *h, struct hal_bt_dev *d, int max)
{
	int n = 0;

	(void)h;
	for (int i = 0; i < FAKE_DEVS && n < max; i++)
		if (fk.devs[i].addr[0])
			d[n++] = fk.devs[i];
	return n;
}
static int fk_set_powered(void *h, bool on)
{
	(void)h;
	fk_log(on ? "power1" : "power0");
	if (fk.echo) {
		fk.st.powered = on;
		fk.st.discovering &= on;
		fk_raise(HAL_BT_EV_STATUS);
	}
	return 0;
}
static int fk_discover(void *h, bool on)
{
	(void)h;
	fk_log(on ? "disc1" : "disc0");
	if (fk.echo && fk.st.powered) {
		fk.st.discovering = on;
		fk_raise(HAL_BT_EV_STATUS);
	}
	return 0;
}
static struct hal_bt_dev *fk_dev(const char *addr)
{
	for (int i = 0; i < FAKE_DEVS; i++)
		if (!strcmp(fk.devs[i].addr, addr))
			return &fk.devs[i];
	return NULL;
}
static int fk_busy(const char *addr, enum hal_bt_busy busy, const char *what)
{
	struct hal_bt_dev *d = fk_dev(addr);

	fk_log(what);
	if (!d || d->busy != HAL_BT_IDLE)
		return -1;
	d->busy = busy;
	fk_raise(HAL_BT_EV_DEVICES);
	return 0;
}
static int fk_pair(void *h, const char *a) { (void)h; return fk_busy(a, HAL_BT_PAIRING, "pair"); }
static int fk_connect(void *h, const char *a) { (void)h; return fk_busy(a, HAL_BT_CONNECTING, "connect"); }
static int fk_disconnect(void *h, const char *a) { (void)h; return fk_busy(a, HAL_BT_DISCONNECTING, "disconnect"); }
static int fk_forget(void *h, const char *a) { (void)h; (void)a; fk_log("forget"); return 0; }
static int fk_request(void *h, struct hal_bt_request *r) { (void)h; *r = fk.req; return 0; }
static int fk_answer(void *h, bool yes)
{
	(void)h;
	fk_log(yes ? "yes" : "no");
	memset(&fk.req, 0, sizeof(fk.req));
	fk_raise(HAL_BT_EV_REQUEST);
	return 0;
}
static int fk_result(void *h, struct hal_bt_result *r)
{
	(void)h;
	if (!fk.has_res)
		return 0;
	*r = fk.res;
	fk.has_res = false;
	return 1;
}
static void fk_accept(void *h, bool on) { (void)h; fk.incoming = on; }
static int fk_audio(void *h, struct hal_bt_audio *a) { (void)h; *a = fk.audio; return 0; }
static void fk_close(void *h) { (void)h; fk.opened = false; fk_log("close"); }

static const struct hal_bt_ops fake_bt = {
	.name = "fake", .open = fk_open, .fd = fk_fd, .process = fk_process, .status = fk_status,
	.devices = fk_devices, .set_powered = fk_set_powered, .discover = fk_discover,
	.pair = fk_pair, .connect = fk_connect, .disconnect = fk_disconnect, .forget = fk_forget,
	.request = fk_request, .answer = fk_answer, .result = fk_result,
	.accept_incoming = fk_accept, .audio = fk_audio, .close = fk_close,
};

/* A device's call ends in "bluetoothd" */
static void fk_done(const char *addr, bool pairing, enum hal_bt_error err, bool paired, bool connected)
{
	struct hal_bt_dev *d = fk_dev(addr);

	d->busy = HAL_BT_IDLE;
	d->paired = paired;
	d->connected = connected;
	snprintf(fk.res.addr, sizeof(fk.res.addr), "%s", addr);
	fk.res.pairing = pairing;
	fk.res.error = err;
	fk.has_res = true;
	fk_raise(HAL_BT_EV_DEVICES | HAL_BT_EV_DONE);
}

/* The calls the driver got so far are want */
#define CHECK_LOG(want) do { \
	if (strcmp(fk.log, want)) { \
		fprintf(stderr, "%s:%d: calls \"%s\", want \"%s\"\n", __FILE__, __LINE__, fk.log, want); \
		failures++; \
	} \
} while (0)
/* The notifications so far are want */
#define CHECK_NOTES(want) do { \
	notes(got, sizeof(got)); \
	if (strcmp(got, want)) { \
		fprintf(stderr, "%s:%d: notes \"%s\", want \"%s\"\n", __FILE__, __LINE__, got, want); \
		failures++; \
	} \
} while (0)

static struct mainloop *loop;
static char got[512], want[256];

static void act(enum gui_action_type t, int arg, const char *str)
{
	struct gui_action a = { .type = t, .arg = arg };

	snprintf(a.str, sizeof(a.str), "%s", str ? str : "");
	ctl_bt.on_action(&a);
}

/* The notifications so far, "kind:value:str" each */
static void notes(char *out, size_t size)
{
	struct gui_notify n;
	size_t len = 0;

	out[0] = '\0';
	while (notify_pop(&n) && len + 64 < size)
		len += (size_t)snprintf(out + len, size - len, "%s%d:%d:%s", len ? " " : "", n.kind, n.value,
					n.str);
}

static void dev_set(int i, const char *addr, const char *name, bool paired, bool connected)
{
	memset(&fk.devs[i], 0, sizeof(fk.devs[i]));
	snprintf(fk.devs[i].addr, sizeof(fk.devs[i].addr), "%s", addr);
	snprintf(fk.devs[i].name, sizeof(fk.devs[i].name), "%s", name);
	fk.devs[i].paired = paired;
	fk.devs[i].connected = connected;
	fk.devs[i].battery = -1;
}

#define PAD "E4:17:D8:00:00:01"
#define KBD "34:88:5D:00:00:03"

static struct gui_ctx c;

static void snap(void)
{
	ctx_snapshot(&c);
}

/* Each step runs once the loop has handled what the one before did */
static void s_start(void)
{
	/* opened, the adapter on as the setting wants: nothing asked, no
	 * toast for what is there at start */
	CHECK_LOG("open");
	snap();
	CHECK(c.bt.available && c.bt.adapter && c.bt.powered && c.bt.count == 2);
	CHECK_NOTES("");
	/* the screen opens: discovery, once, also with more events coming */
	fk.log[0] = '\0';
	act(ACT_BT_DISCOVER, 1, NULL);
	fk_raise(HAL_BT_EV_DEVICES);
}

static void s_pair(void)
{
	CHECK_LOG("disc1");
	CHECK(fk.incoming);
	/* pairing: discovery stops first and stays stopped while the device
	 * is being paired */
	fk.log[0] = '\0';
	act(ACT_BT_PAIR, 0, KBD);
	fk_raise(HAL_BT_EV_DEVICES);
}

static void s_paired(void)
{
	CHECK_LOG("disc0 pair");
	fk_done(KBD, true, HAL_BT_ERR_NONE, true, true);
}

static void s_pad_comes(void)
{
	/* done: discovery again; the toast of the pairing, none of its
	 * connection seen meanwhile */
	CHECK_LOG("disc0 pair disc1");
	snprintf(want, sizeof(want), "%d:1:Keyboard", NOTIFY_BT_PAIRED);
	CHECK_NOTES(want);
	/* the pad comes by itself, then goes */
	fk.devs[0].connected = true;
	fk_raise(HAL_BT_EV_DEVICES);
}

static void s_pad_goes(void)
{
	fk.devs[0].connected = false;
	fk_raise(HAL_BT_EV_DEVICES);
}

static void s_connect(void)
{
	snprintf(want, sizeof(want), "%d:1:Pad %d:0:Pad", NOTIFY_BT_CONNECTED, NOTIFY_BT_CONNECTED);
	CHECK_NOTES(want);
	/* connecting it on request: one toast, from the result */
	fk.log[0] = '\0';
	act(ACT_BT_CONNECT, 0, PAD);
}

static void s_connected(void)
{
	CHECK_LOG("disc0 connect");
	fk_done(PAD, false, HAL_BT_ERR_NONE, true, true);
}

static void s_cancel(void)
{
	snprintf(want, sizeof(want), "%d:1:Pad", NOTIFY_BT_CONNECTED);
	CHECK_NOTES(want);
	CHECK_LOG("disc0 connect disc1");
	/* a pairing the user cancels at the code: no failure toast */
	dev_set(1, KBD, "Keyboard", false, false);
	act(ACT_BT_PAIR, 0, KBD);
	fk.req = (struct hal_bt_request){ .ask = HAL_BT_ASK_TYPE, .addr = KBD, .code = "123456" };
	fk_raise(HAL_BT_EV_REQUEST);
}

static void s_cancelled(void)
{
	snap();
	CHECK(c.bt.request.ask == BT_ASK_TYPE && !strcmp(c.bt.request.code, "123456") &&
	      !strcmp(c.bt.request.name, "Keyboard"));
	/* an answer about another device (its question went, this one came
	 * meanwhile): nothing said to bluetoothd (B-2's review 12) */
	fk.log[0] = '\0';
	act(ACT_BT_ANSWER, 1, PAD);
	CHECK_LOG("");
	act(ACT_BT_ANSWER, 0, KBD);
	CHECK_LOG("no");
	fk_done(KBD, true, HAL_BT_ERR_REFUSED, false, false);
}

static void s_refused(void)
{
	snap();
	CHECK(c.bt.request.ask == BT_ASK_NONE);
	CHECK_NOTES("");
	/* one the device refuses: a toast */
	act(ACT_BT_PAIR, 0, KBD);
	fk_done(KBD, true, HAL_BT_ERR_REFUSED, false, false);
}

static void s_close(void)
{
	snprintf(want, sizeof(want), "%d:%d:Keyboard", NOTIFY_BT_FAILED, NOTIFY_BT_FAIL(1, BT_ERR_REFUSED));
	CHECK_NOTES(want);
	/* the screen closes: discovery stops, incoming pairings refused */
	fk.log[0] = '\0';
	act(ACT_BT_DISCOVER, 0, NULL);
}

static void s_off(void)
{
	CHECK_LOG("disc0");
	CHECK(!fk.incoming);
	/* off: the adapter off, once, also while bluetoothd does not do it */
	fk.echo = false;
	fk.log[0] = '\0';
	act(ACT_BT_ENABLE, 0, NULL);
	fk_raise(HAL_BT_EV_STATUS);
}

static void s_unplug(void)
{
	CHECK_LOG("power0");
	fk.st.adapter = false;
	fk_raise(HAL_BT_EV_STATUS);
}

static void s_plug(void)
{
	/* an adapter that comes on is put off too, asked again */
	fk.echo = true;
	fk.st = (struct hal_bt_status){ .adapter = true, .powered = true };
	fk_raise(HAL_BT_EV_STATUS);
}

static void s_screen_while_off(void)
{
	CHECK_LOG("power0 power0");
	/* while off, the screen asks for nothing */
	act(ACT_BT_DISCOVER, 1, NULL);
}

static void s_on(void)
{
	CHECK_LOG("power0 power0");
	/* on: power, then discovery */
	act(ACT_BT_ENABLE, 1, NULL);
}

static void s_deaf(void)
{
	CHECK_LOG("power0 power0 power1 disc1");
	act(ACT_BT_DISCOVER, 0, NULL);
}

static void s_deaf2(void)
{
	/* bluetoothd that does not answer: discovery asked once, not again
	 * with every event before it would */
	fk.echo = false;
	fk.log[0] = '\0';
	act(ACT_BT_DISCOVER, 1, NULL);
	fk_raise(HAL_BT_EV_DEVICES);
}

static void s_deaf3(void)
{
	fk_raise(HAL_BT_EV_STATUS);
}

static void s_headphones(void)
{
	CHECK_LOG("disc1");
	/* headphones come: the context says the sound goes there */
	fk.audio = (struct hal_bt_audio){ .present = true, .addr = PAD, .path = "/org/bluealsa/x/sink",
					  .rate = 48000, .channels = 2 };
	fk_raise(HAL_BT_EV_AUDIO);
}

static void s_headphones_off(void)
{
	snap();
	CHECK(c.bt.audio && !strcmp(c.bt.audio_name, "Pad"));
	/* Bluetooth off: none, whatever bluealsa still has */
	act(ACT_BT_ENABLE, 0, NULL);
}

static void s_headphones_on(void)
{
	snap();
	CHECK(!c.bt.audio);
	act(ACT_BT_ENABLE, 1, NULL);
}

static void s_headphones_go(void)
{
	snap();
	CHECK(c.bt.audio);
	fk.audio.present = false;
	fk_raise(HAL_BT_EV_AUDIO);
}

static void s_lost(void)
{
	snap();
	CHECK(!c.bt.audio);
	/* bluetoothd goes away: closed, nothing in the context */
	fk.echo = true;
	fk.log[0] = '\0';
	fk.can_open = false;
	fk_raise(HAL_BT_EV_LOST);
}

static void s_back(void)
{
	snap();
	CHECK(!c.bt.available && c.bt.count == 0 && !fk.opened);
	fk.can_open = true;
	fk.st.discovering = false;
}

static void s_reopened(void)
{
	/* opened again when it is back, the screen's discovery with it */
	CHECK(fk.opened && strstr(fk.log, "close open") == fk.log && strstr(fk.log, "disc1"));
	snap();
	CHECK(c.bt.available && c.bt.count == 2);
}

static const struct {
	void (*fn)(void);
	int wait_ms;		/* before the next one */
} steps[] = {
	{ s_start, 40 }, { s_pair, 40 }, { s_paired, 40 }, { s_pad_comes, 40 }, { s_pad_goes, 40 },
	{ s_connect, 40 }, { s_connected, 40 }, { s_cancel, 40 }, { s_cancelled, 40 },
	{ s_refused, 40 }, { s_close, 40 }, { s_off, 40 }, { s_unplug, 40 }, { s_plug, 40 },
	{ s_screen_while_off, 40 }, { s_on, 40 }, { s_deaf, 40 }, { s_deaf2, 40 }, { s_deaf3, 40 },
	{ s_headphones, 40 }, { s_headphones_off, 40 }, { s_headphones_on, 40 }, { s_headphones_go, 40 },
	{ s_lost, 60 }, { s_back, 3300 }, { s_reopened, 0 },
};
static unsigned step;

static void next_step(void *ud)
{
	(void)ud;
	steps[step].fn();
	if (++step == sizeof(steps) / sizeof(steps[0]))
		mainloop_quit(loop);
	else
		mainloop_add_timer(loop, steps[step - 1].wait_ms, 0, next_step, NULL);
}

static void test_service(void)
{
	struct platform pf = { .name = "test", .bt = { &fake_bt, NULL } };
	struct control_env env;

	loop = mainloop_new("bt");
	env = (struct control_env){ .ml = loop, .pf = &pf };
	memset(&fk, 0, sizeof(fk));
	fk.efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	fk.can_open = true;
	fk.echo = true;
	fk.st = (struct hal_bt_status){ .adapter = true, .powered = true, .name = "odroid" };
	dev_set(0, PAD, "Pad", true, false);
	dev_set(1, KBD, "Keyboard", false, false);
	CHECK(bus_init(loop) == 0 && ctx_init() == 0 && notify_init() == 0);
	CHECK(bt_service_start(loop, &pf) == 0);
	CHECK(ctl_bt.init(&env) == 0);
	step = 0;
	mainloop_add_timer(loop, 60, 0, next_step, NULL);
	mainloop_run(loop);
	CHECK(step == sizeof(steps) / sizeof(steps[0]));
	ctl_bt.deinit();
	bt_service_stop();
	notify_deinit();
	ctx_deinit();
	bus_deinit();
	mainloop_free(loop);
	close(fk.efd);
}

/* ---- a pad's battery -------------------------------------------------------- */

/* root/rel with text, the directories made */
static void put(const char *root, const char *rel, const char *text)
{
	char path[512], *p;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	for (p = path + strlen(root) + 1; (p = strchr(p, '/')); p++) {
		*p = '\0';
		mkdir(path, 0755);
		*p = '/';
	}
	f = fopen(path, "w");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void test_pad_battery(void)
{
	char root[] = "/tmp/bare_app_padbat_XXXXXX", cmd[64];
	struct battlog_now now = { .mono_ms = 1000, .boot_ms = 1000, .real_ms = 1700000000000ULL };
	struct sysmon_info *info = calloc(1, sizeof(*info));
	struct battlog *b;
	struct sysmon *s;
	int mv = 0, ma = 0;

	if (!info || !mkdtemp(root)) {
		CHECK(!"mkdtemp");
		free(info);
		return;
	}
	/* only a pad's: no battery of the device */
	put(root, "sys/class/power_supply/ps-controller-battery-aa/type", "Battery\n");
	put(root, "sys/class/power_supply/ps-controller-battery-aa/scope", "Device\n");
	put(root, "sys/class/power_supply/ps-controller-battery-aa/capacity", "5\n");
	put(root, "sys/class/power_supply/ps-controller-battery-aa/voltage_now", "4200000\n");
	b = battlog_open(root, NULL, NULL, 1700000000);
	CHECK(b && !battlog_battery(b));
	battlog_close(b, &now);
	s = sysmon_open(root);
	sysmon_sample(s, 1000, info);
	CHECK(!info->battery);
	sysmon_close(s);
	/* the device's comes: that one, whatever the order */
	put(root, "sys/class/power_supply/rk818-battery/type", "Battery\n");
	put(root, "sys/class/power_supply/rk818-battery/capacity", "80\n");
	put(root, "sys/class/power_supply/rk818-battery/voltage_now", "3900000\n");
	put(root, "sys/class/power_supply/rk818-battery/status", "Discharging\n");
	b = battlog_open(root, NULL, NULL, 1700000000);
	CHECK(b && battlog_battery(b));
	battlog_tick(b, &now);
	CHECK(battlog_last(b, &mv, &ma) && mv == 3900);
	battlog_close(b, &now);
	s = sysmon_open(root);
	sysmon_sample(s, 1000, info);
	CHECK(info->battery && info->bat_capacity == 80);
	sysmon_close(s);
	snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	if (system(cmd) != 0)
		perror("rm");
	free(info);
}

/* ---- gamepads -------------------------------------------------------------- */

static struct {
	int down[GP_COUNT], up[GP_COUNT];
	bool stick[GP_COUNT];	/* the last press came from the stick */
} pev;

static void on_pad_input(const struct gp_event *e, void *ud)
{
	(void)ud;
	if (e->type != GP_EV_BUTTON || e->repeat)
		return;
	if (e->pressed) {
		pev.down[e->code]++;
		pev.stick[e->code] = e->stick;
	} else {
		pev.up[e->code]++;
	}
}

static void bit(uint8_t *bits, unsigned n)
{
	bits[n / 8] |= (uint8_t)(1u << (n % 8));
}

static void ev(struct input_event *e, int *n, int type, int code, int value)
{
	e[*n] = (struct input_event){ .type = (uint16_t)type, .code = (uint16_t)code, .value = value };
	(*n)++;
	if (type != EV_SYN) {
		e[*n] = (struct input_event){ .type = EV_SYN, .code = SYN_REPORT };
		(*n)++;
	}
}

/* The driver on devices as the kernel's drivers give them, through core/input */
/* An external pad's buttons as the platform makes them (the controls'
 * drawing of a pad: its Start says what F1 does on the GO Ultra) */
static void test_pad_as(void)
{
	static const struct evdev_key_map keys_ogu[] = {
		{ BTN_DPAD_UP, GP_UP }, { BTN_EAST, GP_A }, { BTN_SOUTH, GP_B }, { BTN_START, GP_F1 },
		{ BTN_SELECT, GP_F2 }, { BTN_MODE, GP_F6 }, { 0 }
	};
	int8_t as[GP_COUNT];

	pad_keys_as(keys_ogu, as);
	CHECK(as[GP_START] == GP_F1 && as[GP_SELECT] == GP_F2 && as[GP_MENU] == GP_F6);
	CHECK(as[GP_A] == GP_A && as[GP_UP] == GP_UP);
	CHECK(as[GP_X] == GP_NONE && as[GP_F1] == GP_NONE);	/* not in its table; not a pad's */
	input_pad_as_set(as);
	CHECK(input_pad_as(GP_START) == GP_F1 && input_pad_as(GP_X) == GP_NONE);
	input_pad_as_set(NULL);	/* no pad driver: as named */
	CHECK(input_pad_as(GP_START) == GP_START && input_pad_as(GP_MENU) == GP_MENU);
	pad_keys_as(pad_keys_default, as);
	for (int b = 0; b < GP_COUNT; b++)
		CHECK(as[b] == GP_NONE || as[b] == b);
}

static void test_pad_driver(void)
{
	static const struct evdev_key_map keys_ogu[] = {
		{ BTN_EAST, GP_A }, { BTN_SOUTH, GP_B }, { BTN_MODE, GP_F6 }, { BTN_START, GP_F1 }, { 0 }
	};
	const struct pad_params params = { .keys = keys_ogu };
	struct input_config cfg = { .repeat_delay_ms = 400, .repeat_period_ms = 120,
				    .stick_press = 0.5f, .stick_release = 0.3f, .stick_deadzone = 0.15f };
	uint8_t keys[KEY_MAX / 8 + 1], abs[ABS_MAX / 8 + 1], props[INPUT_PROP_MAX / 8 + 1];
	struct input_absinfo ai[ABS_CNT];
	struct input_event e[32];
	struct mainloop *ml = mainloop_new("pad");
	int n = 0;

	input_init(ml, &cfg, NULL, NULL);
	/* an Xbox pad over Bluetooth LE through hid-generic */
	memset(keys, 0, sizeof(keys));
	memset(abs, 0, sizeof(abs));
	memset(props, 0, sizeof(props));
	memset(ai, 0, sizeof(ai));
	bit(keys, BTN_SOUTH), bit(keys, BTN_EAST), bit(keys, BTN_MODE), bit(keys, BTN_START);
	for (int a = ABS_X; a <= ABS_RZ; a++)
		if (a != ABS_RX && a != ABS_RY) {
			bit(abs, (unsigned)a);
			ai[a] = (struct input_absinfo){ .minimum = 0, .maximum = 65535, .value = 32768 };
		}
	bit(abs, ABS_BRAKE), bit(abs, ABS_GAS), bit(abs, ABS_HAT0X), bit(abs, ABS_HAT0Y);
	ai[ABS_BRAKE] = ai[ABS_GAS] = (struct input_absinfo){ .minimum = 0, .maximum = 1023 };
	ai[ABS_HAT0X] = ai[ABS_HAT0Y] = (struct input_absinfo){ .minimum = -1, .maximum = 1 };
	ev(e, &n, EV_ABS, ABS_X, 65535);		/* ABS_X is code 0: still the left stick */
	ev(e, &n, EV_ABS, ABS_Z, 0);		/* the right stick left */
	ev(e, &n, EV_ABS, ABS_GAS, 1023);	/* R2 */
	ev(e, &n, EV_ABS, ABS_HAT0Y, 1);	/* down */
	ev(e, &n, EV_KEY, BTN_EAST, 1);		/* A by its place */
	ev(e, &n, EV_KEY, BTN_MODE, 1);		/* Home: F6 */
	CHECK(pad_test(0, &params, keys, abs, props, ai, NULL, e, n));
	CHECK(NEAR(input_axis(GP_AXIS_LX), 1) && NEAR(input_axis(GP_AXIS_RX), -1));
	CHECK(NEAR(input_axis(GP_AXIS_LY), 0) && NEAR(input_axis(GP_AXIS_RY), 0));
	CHECK(input_buttons_physical() == (GP_BIT(GP_R2) | GP_BIT(GP_DOWN) | GP_BIT(GP_A) | GP_BIT(GP_F6)));
	/* let go: the trigger under 30 % of its way, the rest at rest */
	n = 0;
	ev(e, &n, EV_ABS, ABS_X, 32768);
	ev(e, &n, EV_ABS, ABS_Z, 32768);
	ev(e, &n, EV_ABS, ABS_GAS, 400);		/* 39 %: still held */
	ev(e, &n, EV_ABS, ABS_HAT0Y, 0);
	ev(e, &n, EV_KEY, BTN_EAST, 0);
	ev(e, &n, EV_KEY, BTN_MODE, 0);
	ev(e, &n, EV_ABS, ABS_X, 65535);
	CHECK(pad_test(0, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	CHECK(input_buttons_physical() == GP_BIT(GP_R2) && NEAR(input_axis(GP_AXIS_LX), 1));
	n = 0;
	ev(e, &n, EV_ABS, ABS_GAS, 200);		/* 20 %: let go */
	ev(e, &n, EV_ABS, ABS_X, 32768);
	CHECK(pad_test(0, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	CHECK(input_buttons_physical() == 0 && NEAR(input_axis(GP_AXIS_LX), 0));

	/* a DualSense (hid-playstation): RX/RY the right stick, Z/RZ the triggers */
	memset(abs, 0, sizeof(abs));
	memset(ai, 0, sizeof(ai));
	for (int a = ABS_X; a <= ABS_RZ; a++) {
		bit(abs, (unsigned)a);
		ai[a] = (struct input_absinfo){ .minimum = 0, .maximum = 255,
						.value = a == ABS_Z || a == ABS_RZ ? 0 : 128 };
	}
	n = 0;
	ev(e, &n, EV_ABS, ABS_RY, 255);		/* the right stick down */
	ev(e, &n, EV_ABS, ABS_Z, 255);		/* L2, not the right stick */
	CHECK(pad_test(0, NULL, keys, abs, props, ai, NULL, e, n));
	/* 8 bits: the middle is 127.5, 128 is off by 0.004 */
	CHECK(fabsf(input_axis(GP_AXIS_RY) - 1) < 0.01f && fabsf(input_axis(GP_AXIS_RX)) < 0.01f);
	CHECK(input_buttons_physical() == GP_BIT(GP_L2));
	n = 0;
	ev(e, &n, EV_ABS, ABS_Z, 0);
	CHECK(pad_test(0, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	CHECK(input_buttons_physical() == 0);

	/* its motion sensors and touchpad are no pads */
	bit(props, INPUT_PROP_ACCELEROMETER);
	CHECK(!pad_test(0, NULL, keys, abs, props, ai, NULL, e, 0));
	memset(props, 0, sizeof(props));
	bit(props, INPUT_PROP_POINTER);
	CHECK(!pad_test(0, NULL, keys, abs, props, ai, NULL, e, 0));
	/* nor what has no gamepad buttons */
	memset(props, 0, sizeof(props));
	memset(keys, 0, sizeof(keys));
	bit(keys, BTN_LEFT);
	CHECK(!pad_test(0, NULL, keys, abs, props, ai, NULL, e, 0));
	input_report_pad(0, 0, NULL);

	/* two Joy-Cons (hid-nintendo: a device each): one pad. The left one's
	 * stick and D-pad, the right one's buttons and stick; Minus and Plus F2
	 * and F1 on the GO Ultra */
	memset(keys, 0, sizeof(keys));
	memset(abs, 0, sizeof(abs));
	memset(props, 0, sizeof(props));
	memset(ai, 0, sizeof(ai));
	bit(keys, BTN_TL), bit(keys, BTN_TL2), bit(keys, BTN_SELECT), bit(keys, BTN_THUMBL), bit(keys, BTN_Z);
	bit(keys, BTN_DPAD_UP), bit(keys, BTN_DPAD_DOWN), bit(keys, BTN_DPAD_LEFT), bit(keys, BTN_DPAD_RIGHT);
	bit(keys, BTN_TR), bit(keys, BTN_TR2);	/* SL, SR on its rail */
	bit(abs, ABS_X), bit(abs, ABS_Y);
	ai[ABS_X] = ai[ABS_Y] = (struct input_absinfo){ .minimum = -32767, .maximum = 32767 };
	n = 0;
	ev(e, &n, EV_ABS, ABS_X, 32767);
	ev(e, &n, EV_KEY, BTN_DPAD_UP, 1);
	CHECK(pad_test(0, NULL, keys, abs, props, ai, NULL, e, n));
	memset(keys, 0, sizeof(keys));
	memset(abs, 0, sizeof(abs));
	bit(keys, BTN_EAST), bit(keys, BTN_SOUTH), bit(keys, BTN_NORTH), bit(keys, BTN_WEST);
	bit(keys, BTN_TR), bit(keys, BTN_TR2), bit(keys, BTN_START), bit(keys, BTN_THUMBR), bit(keys, BTN_MODE);
	bit(keys, BTN_TL), bit(keys, BTN_TL2);
	bit(abs, ABS_RX), bit(abs, ABS_RY);
	ai[ABS_RX] = ai[ABS_RY] = (struct input_absinfo){ .minimum = -32767, .maximum = 32767 };
	n = 0;
	ev(e, &n, EV_ABS, ABS_RY, -32767);
	ev(e, &n, EV_KEY, BTN_EAST, 1);
	CHECK(pad_test(1, NULL, keys, abs, props, ai, NULL, e, n));
	CHECK(NEAR(input_axis(GP_AXIS_LX), 1) && NEAR(input_axis(GP_AXIS_RY), -1));
	CHECK(input_buttons_physical() == (GP_BIT(GP_UP) | GP_BIT(GP_A)));
	/* the left one goes: its stick and D-pad with it, the right one's stay */
	input_report_pad(0, 0, NULL);
	CHECK(NEAR(input_axis(GP_AXIS_LX), 0) && NEAR(input_axis(GP_AXIS_RY), -1));
	CHECK(input_buttons_physical() == GP_BIT(GP_A));
	input_report_pad(1, 0, NULL);

	/* the SNES pad of Switch Online: no stick, a hat */
	memset(keys, 0, sizeof(keys));
	memset(abs, 0, sizeof(abs));
	bit(keys, BTN_EAST), bit(keys, BTN_SOUTH), bit(keys, BTN_NORTH), bit(keys, BTN_WEST);
	bit(keys, BTN_TL), bit(keys, BTN_TR), bit(keys, BTN_SELECT), bit(keys, BTN_START);
	bit(abs, ABS_HAT0X), bit(abs, ABS_HAT0Y);
	ai[ABS_HAT0X] = ai[ABS_HAT0Y] = (struct input_absinfo){ .minimum = -1, .maximum = 1 };
	n = 0;
	ev(e, &n, EV_ABS, ABS_HAT0X, 1);
	ev(e, &n, EV_KEY, BTN_SOUTH, 1);
	CHECK(pad_test(0, NULL, keys, abs, props, ai, NULL, e, n));
	CHECK(input_buttons_physical() == (GP_BIT(GP_RIGHT) | GP_BIT(GP_B)) && NEAR(input_axis(GP_AXIS_LX), 0));
	input_report_pad(0, 0, NULL);
	/* buttons and nothing to steer with: no pad */
	memset(abs, 0, sizeof(abs));
	CHECK(!pad_test(0, NULL, keys, abs, props, ai, NULL, e, 0));
	input_deinit();
	mainloop_free(ml);
}

/* A copy of platforms/ogu.c's ogu_pad_keys */
static const struct evdev_key_map keys_ogu[] = {
	{ BTN_DPAD_UP, GP_UP }, { BTN_DPAD_DOWN, GP_DOWN },
	{ BTN_DPAD_LEFT, GP_LEFT }, { BTN_DPAD_RIGHT, GP_RIGHT },
	{ BTN_EAST, GP_A }, { BTN_SOUTH, GP_B }, { BTN_NORTH, GP_X }, { BTN_WEST, GP_Y },
	{ BTN_TL, GP_L1 }, { BTN_TR, GP_R1 }, { BTN_TL2, GP_L2 }, { BTN_TR2, GP_R2 },
	{ BTN_START, GP_F1 }, { BTN_SELECT, GP_F2 }, { BTN_THUMBL, GP_F3 }, { BTN_THUMBR, GP_F4 },
	{ BTN_Z, GP_F3 }, { BTN_MODE, GP_F6 },
	{ 0 }
};

/* A Joy-Con as hid-nintendo makes it (not in the charging grip): the rail's
 * SL/SR as the other half's triggers */
static void joycon_caps(bool left, uint8_t *keys, uint8_t *abs, struct input_absinfo *ai)
{
	memset(keys, 0, KEY_MAX / 8 + 1);
	memset(abs, 0, ABS_MAX / 8 + 1);
	memset(ai, 0, sizeof(*ai) * ABS_CNT);
	if (left) {
		bit(keys, BTN_TL), bit(keys, BTN_TL2), bit(keys, BTN_SELECT), bit(keys, BTN_THUMBL);
		bit(keys, BTN_DPAD_UP), bit(keys, BTN_DPAD_DOWN), bit(keys, BTN_DPAD_LEFT);
		bit(keys, BTN_DPAD_RIGHT), bit(keys, BTN_Z);
		bit(keys, BTN_TR), bit(keys, BTN_TR2);		/* SL, SR */
		bit(abs, ABS_X), bit(abs, ABS_Y);
		ai[ABS_X] = ai[ABS_Y] = (struct input_absinfo){ .minimum = -32767, .maximum = 32767 };
	} else {
		bit(keys, BTN_EAST), bit(keys, BTN_SOUTH), bit(keys, BTN_NORTH), bit(keys, BTN_WEST);
		bit(keys, BTN_TR), bit(keys, BTN_TR2), bit(keys, BTN_START), bit(keys, BTN_THUMBR);
		bit(keys, BTN_MODE);
		bit(keys, BTN_TL), bit(keys, BTN_TL2);		/* SL, SR */
		bit(abs, ABS_RX), bit(abs, ABS_RY);
		ai[ABS_RX] = ai[ABS_RY] = (struct input_absinfo){ .minimum = -32767, .maximum = 32767 };
	}
}

/*
 * Two Joy-Cons with hid-nintendo's ids and the GO Ultra's table (a copy of
 * platforms/ogu.c's ogu_pad_keys): one alone keeps its rail's SL/SR as
 * triggers; a pair leaves the rail out (the left one's BTN_TR/TR2, the
 * right one's BTN_TL/TL2), so each trigger is its own half's; the D-pad
 * and left stick the left one's, the face buttons and right stick the
 * right one's, Capture F3, Home F6, Minus F2, Plus F1. An NES pad of
 * Switch Online says the left Joy-Con's id: no half, its R stays.
 */
static void test_joycons(void)
{
	const struct pad_params params = { .keys = keys_ogu };
	const struct input_id id_l = { BUS_BLUETOOTH, 0x057e, 0x2006, 0 };
	const struct input_id id_r = { BUS_BLUETOOTH, 0x057e, 0x2007, 0 };
	struct input_config cfg = { .repeat_delay_ms = 400, .repeat_period_ms = 120,
				    .stick_press = 0.5f, .stick_release = 0.3f, .stick_deadzone = 0.15f };
	uint8_t keys[KEY_MAX / 8 + 1], abs[ABS_MAX / 8 + 1], props[INPUT_PROP_MAX / 8 + 1] = { 0 };
	struct input_absinfo ai[ABS_CNT];
	struct input_event e[32];
	struct mainloop *ml = mainloop_new("joycons");
	int n;

	input_init(ml, &cfg, NULL, NULL);
	/* the left one alone, sideways: SL and SR are R1 and R2 (as before) */
	joycon_caps(true, keys, abs, ai);
	n = 0;
	ev(e, &n, EV_KEY, BTN_TR, 1);
	ev(e, &n, EV_KEY, BTN_TR2, 1);
	CHECK(pad_test(0, &params, keys, abs, props, ai, &id_l, e, n));
	CHECK(input_buttons_physical() == (GP_BIT(GP_R1) | GP_BIT(GP_R2)));
	/* the right one comes: a pair, the left one's rail (still held) out */
	joycon_caps(false, keys, abs, ai);
	CHECK(pad_test(1, &params, keys, abs, props, ai, &id_r, e, 0));
	CHECK(input_buttons_physical() == 0);
	/* each trigger its own half's: L/ZL the left one's, R/ZR the right
	 * one's; the right one's rail (BTN_TL/TL2) presses nothing */
	n = 0;
	ev(e, &n, EV_KEY, BTN_TL, 1);
	ev(e, &n, EV_KEY, BTN_TL2, 1);
	CHECK(pad_test(0, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	n = 0;
	ev(e, &n, EV_KEY, BTN_TL, 1);		/* SL */
	ev(e, &n, EV_KEY, BTN_TL2, 1);		/* SR */
	CHECK(pad_test(1, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	CHECK(input_buttons_physical() == (GP_BIT(GP_L1) | GP_BIT(GP_L2)));
	n = 0;
	ev(e, &n, EV_KEY, BTN_TR, 1);		/* R */
	ev(e, &n, EV_KEY, BTN_TR2, 1);		/* ZR */
	CHECK(pad_test(1, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	CHECK(input_buttons_physical() == (GP_BIT(GP_L1) | GP_BIT(GP_L2) | GP_BIT(GP_R1) | GP_BIT(GP_R2)));
	/* let go of L and R: the other half's rails held do not keep them */
	n = 0;
	ev(e, &n, EV_KEY, BTN_TL, 0);
	CHECK(pad_test(0, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	n = 0;
	ev(e, &n, EV_KEY, BTN_TR, 0);
	CHECK(pad_test(1, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	CHECK(input_buttons_physical() == (GP_BIT(GP_L2) | GP_BIT(GP_R2)));
	n = 0;
	ev(e, &n, EV_KEY, BTN_TL2, 0);
	ev(e, &n, EV_KEY, BTN_TR, 0);		/* its rail let go */
	ev(e, &n, EV_KEY, BTN_TR2, 0);
	CHECK(pad_test(0, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	n = 0;
	ev(e, &n, EV_KEY, BTN_TR2, 0);
	ev(e, &n, EV_KEY, BTN_TL, 0);
	ev(e, &n, EV_KEY, BTN_TL2, 0);
	CHECK(pad_test(1, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	CHECK(input_buttons_physical() == 0);
	/* the rest of the pair: the left one's D-pad, stick, Capture, Minus */
	n = 0;
	ev(e, &n, EV_KEY, BTN_DPAD_UP, 1);
	ev(e, &n, EV_ABS, ABS_X, 32767);
	ev(e, &n, EV_KEY, BTN_Z, 1);
	ev(e, &n, EV_KEY, BTN_SELECT, 1);
	CHECK(pad_test(0, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	/* the right one's face buttons, stick, Home, Plus */
	n = 0;
	ev(e, &n, EV_KEY, BTN_EAST, 1);
	ev(e, &n, EV_ABS, ABS_RY, -32767);
	ev(e, &n, EV_KEY, BTN_MODE, 1);
	ev(e, &n, EV_KEY, BTN_START, 1);
	CHECK(pad_test(1, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	CHECK(input_buttons_physical() == (GP_BIT(GP_UP) | GP_BIT(GP_F3) | GP_BIT(GP_F2) | GP_BIT(GP_A) |
					   GP_BIT(GP_F6) | GP_BIT(GP_F1)));
	CHECK(NEAR(input_axis(GP_AXIS_LX), 1) && NEAR(input_axis(GP_AXIS_LY), 0));
	CHECK(NEAR(input_axis(GP_AXIS_RX), 0) && NEAR(input_axis(GP_AXIS_RY), -1));
	/* the left one takes SL again: nothing while paired */
	n = 0;
	ev(e, &n, EV_KEY, BTN_TR, 1);
	CHECK(pad_test(0, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	CHECK(!(input_buttons_physical() & GP_BIT(GP_R1)));
	/* the right one goes: the left one alone, its SL held is R1 again */
	pad_test_gone(1);
	CHECK(input_buttons_physical() == (GP_BIT(GP_UP) | GP_BIT(GP_F3) | GP_BIT(GP_F2) | GP_BIT(GP_R1)));
	CHECK(NEAR(input_axis(GP_AXIS_RY), 0));
	pad_test_gone(0);
	CHECK(input_buttons_physical() == 0);

	/* an NES pad (the left Joy-Con's id, a hat, no stick) and a right
	 * Joy-Con: no pair, the NES pad's R and the Joy-Con's SL both count */
	memset(keys, 0, sizeof(keys));
	memset(abs, 0, sizeof(abs));
	memset(ai, 0, sizeof(ai));
	bit(keys, BTN_SOUTH), bit(keys, BTN_EAST), bit(keys, BTN_TL), bit(keys, BTN_TR);
	bit(keys, BTN_SELECT), bit(keys, BTN_START);
	bit(abs, ABS_HAT0X), bit(abs, ABS_HAT0Y);
	ai[ABS_HAT0X] = ai[ABS_HAT0Y] = (struct input_absinfo){ .minimum = -1, .maximum = 1 };
	n = 0;
	ev(e, &n, EV_KEY, BTN_TR, 1);
	CHECK(pad_test(0, &params, keys, abs, props, ai, &id_l, e, n));
	joycon_caps(false, keys, abs, ai);
	n = 0;
	ev(e, &n, EV_KEY, BTN_TL, 1);
	CHECK(pad_test(1, &params, keys, abs, props, ai, &id_r, e, n));
	CHECK(input_buttons_physical() == (GP_BIT(GP_R1) | GP_BIT(GP_L1)));
	pad_test_gone(0);
	pad_test_gone(1);
	CHECK(input_buttons_physical() == 0);
	input_deinit();
	mainloop_free(ml);
}

/* A pad of hid-generic's or xpad's kind: shoulder buttons, triggers as
 * buttons (triggers 0), on Z/RZ beside an RX/RY stick (1, hid-playstation)
 * or on BRAKE/GAS (2, an Xbox pad over Bluetooth) */
static void trigger_pad_caps(int triggers, uint8_t *keys, uint8_t *abs, struct input_absinfo *ai)
{
	memset(keys, 0, KEY_MAX / 8 + 1);
	memset(abs, 0, ABS_MAX / 8 + 1);
	memset(ai, 0, sizeof(*ai) * ABS_CNT);
	bit(keys, BTN_SOUTH), bit(keys, BTN_EAST), bit(keys, BTN_NORTH), bit(keys, BTN_WEST);
	bit(keys, BTN_TL), bit(keys, BTN_TR), bit(keys, BTN_START), bit(keys, BTN_SELECT);
	if (!triggers)
		bit(keys, BTN_TL2), bit(keys, BTN_TR2);
	bit(abs, ABS_X), bit(abs, ABS_Y), bit(abs, ABS_RX), bit(abs, ABS_RY);
	ai[ABS_X] = ai[ABS_Y] = ai[ABS_RX] = ai[ABS_RY] =
		(struct input_absinfo){ .minimum = -32768, .maximum = 32767 };
	if (triggers == 1) {
		bit(abs, ABS_Z), bit(abs, ABS_RZ);
		ai[ABS_Z] = ai[ABS_RZ] = (struct input_absinfo){ .minimum = 0, .maximum = 255 };
	} else if (triggers == 2) {
		bit(abs, ABS_BRAKE), bit(abs, ABS_GAS);
		ai[ABS_BRAKE] = ai[ABS_GAS] = (struct input_absinfo){ .minimum = 0, .maximum = 1023 };
	}
}

/* One key or axis of slot's pad to value, what core/input holds then */
static uint32_t pad_set(int slot, int type, int code, int value)
{
	struct input_event e[2];
	int n = 0;

	ev(e, &n, type, code, value);
	CHECK(pad_test(slot, NULL, NULL, NULL, NULL, NULL, NULL, e, n));
	return input_buttons_physical();
}

#define L1 GP_BIT(GP_L1)
#define L2 GP_BIT(GP_L2)
#define R1 GP_BIT(GP_R1)
#define R2 GP_BIT(GP_R2)

/*
 * The setting pad_triggers (input_set_pad_triggers_swapped()): as they
 * are, BTN_TL is L1; swapped, each of the four the other one of its side,
 * analog triggers too; a change while held lets go of the old button and
 * presses the new one; the device's own buttons never swapped; a single
 * Joy-Con's rail by the same rule, a pair's rail still left out.
 */
static void test_pad_triggers(void)
{
	static const struct {
		int code;
		uint32_t normal, swapped;
	} buttons[] = {
		{ BTN_TL, L1, L2 }, { BTN_TL2, L2, L1 }, { BTN_TR, R1, R2 }, { BTN_TR2, R2, R1 },
	};
	static const struct {
		int triggers, code, full;
		uint32_t normal, swapped;
	} analog[] = {
		{ 1, ABS_Z, 255, L2, L1 }, { 1, ABS_RZ, 255, R2, R1 },
		{ 2, ABS_BRAKE, 1023, L2, L1 }, { 2, ABS_GAS, 1023, R2, R1 },
	};
	const struct pad_params params = { .keys = keys_ogu };
	const struct input_id id_l = { BUS_BLUETOOTH, 0x057e, 0x2006, 0 };
	const struct input_id id_r = { BUS_BLUETOOTH, 0x057e, 0x2007, 0 };
	struct input_config cfg = { .repeat_delay_ms = 400, .repeat_period_ms = 120,
				    .stick_press = 0.5f, .stick_release = 0.3f, .stick_deadzone = 0.15f };
	uint8_t keys[KEY_MAX / 8 + 1], abs[ABS_MAX / 8 + 1], props[INPUT_PROP_MAX / 8 + 1] = { 0 };
	struct input_absinfo ai[ABS_CNT];
	struct mainloop *ml = mainloop_new("triggers");
	size_t i;

	input_init(ml, &cfg, on_pad_input, NULL);
	memset(&pev, 0, sizeof(pev));
	CHECK(!input_pad_triggers_swapped());	/* the default: as they are */
	trigger_pad_caps(0, keys, abs, ai);
	CHECK(pad_test(0, &params, keys, abs, props, ai, NULL, NULL, 0));
	/* each button alone, as they are, then swapped */
	for (int sw = 0; sw < 2; sw++) {
		input_set_pad_triggers_swapped(sw);
		CHECK(input_pad_triggers_swapped() == sw);
		for (i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
			CHECK(pad_set(0, EV_KEY, buttons[i].code, 1) == (sw ? buttons[i].swapped : buttons[i].normal));
			CHECK(pad_set(0, EV_KEY, buttons[i].code, 0) == 0);
		}
	}
	/* analog ones: past half way, the same rule */
	for (i = 0; i < sizeof(analog) / sizeof(analog[0]); i++)
		for (int sw = 0; sw < 2; sw++) {
			input_set_pad_triggers_swapped(sw);
			trigger_pad_caps(analog[i].triggers, keys, abs, ai);
			CHECK(pad_test(1, &params, keys, abs, props, ai, NULL, NULL, 0));
			CHECK(pad_set(1, EV_ABS, analog[i].code, analog[i].full) ==
			      (sw ? analog[i].swapped : analog[i].normal));
			CHECK(pad_set(1, EV_ABS, analog[i].code, 0) == 0);
			pad_test_gone(1);
		}

	/* a change while held: swapped, BTN_TL is L2; as they are: L2 let go,
	 * L1 pressed; let go: nothing left */
	input_set_pad_triggers_swapped(true);
	memset(&pev, 0, sizeof(pev));
	CHECK(pad_set(0, EV_KEY, BTN_TL, 1) == L2 && pev.down[GP_L2] == 1);
	input_set_pad_triggers_swapped(false);
	CHECK(input_buttons_physical() == L1 && pev.up[GP_L2] == 1 && pev.down[GP_L1] == 1);
	CHECK(pad_set(0, EV_KEY, BTN_TL, 0) == 0 && pev.up[GP_L1] == 1);
	/* the other way, the right side: BTN_TR2 R2, swapped R1 */
	memset(&pev, 0, sizeof(pev));
	CHECK(pad_set(0, EV_KEY, BTN_TR2, 1) == R2);
	input_set_pad_triggers_swapped(true);
	CHECK(input_buttons_physical() == R1 && pev.up[GP_R2] == 1 && pev.down[GP_R1] == 1);
	/* the same again: nothing happens */
	input_set_pad_triggers_swapped(true);
	CHECK(input_buttons_physical() == R1 && pev.down[GP_R1] == 1 && pev.up[GP_R2] == 1);
	/* the pad goes while held: let go as what it is now */
	pad_test_gone(0);
	CHECK(input_buttons_physical() == 0 && pev.up[GP_R1] == 1);
	/* L1 and L2 held together: the same two either way, no event */
	trigger_pad_caps(0, keys, abs, ai);
	CHECK(pad_test(0, &params, keys, abs, props, ai, NULL, NULL, 0));
	pad_set(0, EV_KEY, BTN_TL, 1);
	CHECK(pad_set(0, EV_KEY, BTN_TL2, 1) == (L1 | L2));
	memset(&pev, 0, sizeof(pev));
	input_set_pad_triggers_swapped(false);
	CHECK(input_buttons_physical() == (L1 | L2) && !pev.up[GP_L1] && !pev.up[GP_L2]);
	pad_set(0, EV_KEY, BTN_TL, 0);
	CHECK(pad_set(0, EV_KEY, BTN_TL2, 0) == 0);

	/* the device's own buttons: never swapped, beside a pad's that are */
	input_set_pad_triggers_swapped(true);
	for (int b = GP_L1; b <= GP_R2; b++) {
		input_report_button((enum gp_button)b, true);
		CHECK(input_buttons_physical() == GP_BIT(b));
		input_report_button((enum gp_button)b, false);
	}
	input_report_button(GP_L1, true);
	CHECK(pad_set(0, EV_KEY, BTN_TL, 1) == (L1 | L2));
	CHECK(pad_set(0, EV_KEY, BTN_TL, 0) == L1);
	memset(&pev, 0, sizeof(pev));
	input_set_pad_triggers_swapped(false);	/* the device's L1 held: no event */
	CHECK(input_buttons_physical() == L1 && !pev.up[GP_L1] && !pev.down[GP_L1]);
	input_report_button(GP_L1, false);
	pad_test_gone(0);
	CHECK(input_buttons_physical() == 0);

	/* a left Joy-Con alone: its rail's SL (BTN_TR) R1, swapped R2 */
	input_set_pad_triggers_swapped(true);
	joycon_caps(true, keys, abs, ai);
	CHECK(pad_test(0, &params, keys, abs, props, ai, &id_l, NULL, 0));
	CHECK(pad_set(0, EV_KEY, BTN_TR, 1) == R2);
	CHECK(pad_set(0, EV_KEY, BTN_TR2, 1) == (R1 | R2));
	CHECK(pad_set(0, EV_KEY, BTN_TR, 0) == R1);	/* SR: R2, swapped R1 */
	/* the right one comes: a pair, the rail out (SR still held), each
	 * half's own L/ZL, R/ZR swapped */
	joycon_caps(false, keys, abs, ai);
	CHECK(pad_test(1, &params, keys, abs, props, ai, &id_r, NULL, 0));
	CHECK(input_buttons_physical() == 0);
	CHECK(pad_set(0, EV_KEY, BTN_TL, 1) == L2);	/* L */
	CHECK(pad_set(1, EV_KEY, BTN_TR2, 1) == (L2 | R1));	/* ZR */
	CHECK(pad_set(1, EV_KEY, BTN_TL, 1) == (L2 | R1));	/* the right one's rail: nothing */
	input_set_pad_triggers_swapped(false);
	CHECK(input_buttons_physical() == (L1 | R2));
	pad_test_gone(1);	/* the left one alone again: its SR held, R2 */
	CHECK(input_buttons_physical() == (L1 | R2));
	pad_test_gone(0);
	CHECK(input_buttons_physical() == 0);
	input_deinit();
	mainloop_free(ml);
}

#undef L1
#undef L2
#undef R1
#undef R2

static void test_pads(void)
{
	struct input_config cfg = { .repeat_delay_ms = 400, .repeat_period_ms = 120,
				    .stick_press = 0.5f, .stick_release = 0.3f, .stick_deadzone = 0.15f };
	struct mainloop *ml = mainloop_new("pads");
	float x, y, axes[GP_AXIS_COUNT] = { 0 };

	/* the stick: centre, inside the dead zone, the edges, a corner, a
	 * range of 0..255 with no middle value */
	pad_stick(0, -32768, 32767, 0, -32768, 32767, &x, &y);
	CHECK(NEAR(x, 0) && NEAR(y, 0));
	pad_stick(2500, -32768, 32767, -2500, -32768, 32767, &x, &y);	/* r 0.108 */
	CHECK(x == 0 && y == 0);
	pad_stick(32767, -32768, 32767, 0, -32768, 32767, &x, &y);
	CHECK(NEAR(x, 1) && NEAR(y, 0));
	pad_stick(-32768, -32768, 32767, 0, -32768, 32767, &x, &y);
	CHECK(NEAR(x, -1));
	pad_stick(32767, -32768, 32767, -32768, -32768, 32767, &x, &y);
	CHECK(NEAR(hypotf(x, y), 1) && NEAR(x, -y));
	pad_stick(128, 0, 255, 255, 0, 255, &x, &y);
	CHECK(fabsf(x) < 0.01f && NEAR(y, 1));
	pad_stick(0, 0, 0, 0, 0, 0, &x, &y);		/* no range: nothing */
	CHECK(x == 0 && y == 0);

	input_init(ml, &cfg, on_pad_input, NULL);
	memset(&pev, 0, sizeof(pev));
	/* the device's left stick at rest (its rest position 0.1) */
	input_report_rest(GP_AXIS_LX, 0.1f);
	input_report_rest(GP_AXIS_LY, 0);
	/* a pad pushes it right: the pad's */
	axes[GP_AXIS_LX] = 0.8f;
	input_report_pad(0, 0, axes);
	CHECK(NEAR(input_axis(GP_AXIS_LX), 0.8f));
	CHECK(pev.down[GP_RIGHT] == 1 && pev.stick[GP_RIGHT]);	/* the stick's D-pad */
	/* the device's stick jitters at rest: still the pad's */
	input_report_axis(GP_AXIS_LX, 0.12f);
	input_report_axis(GP_AXIS_LX, 0.1f);
	CHECK(NEAR(input_axis(GP_AXIS_LX), 0.8f));
	/* the device's stick pushed further left: its own; let go: the pad's */
	input_report_axis(GP_AXIS_LX, -1);
	CHECK(input_axis(GP_AXIS_LX) < -0.9f && pev.down[GP_LEFT] == 1);
	input_report_axis(GP_AXIS_LX, 0.1f);
	CHECK(NEAR(input_axis(GP_AXIS_LX), 0.8f) && pev.down[GP_RIGHT] == 2);
	/* the right stick from another pad */
	axes[GP_AXIS_LX] = 0;
	axes[GP_AXIS_RY] = -0.5f;
	input_report_pad(2, 0, axes);
	CHECK(NEAR(input_axis(GP_AXIS_RY), -0.5f) && NEAR(input_axis(GP_AXIS_LX), 0.8f));

	/* A held on the device and on the pad: one press, one release when
	 * both have let go */
	input_report_button(GP_A, true);
	axes[GP_AXIS_RY] = 0;
	input_report_pad(2, GP_BIT(GP_A), axes);
	CHECK(pev.down[GP_A] == 1 && !pev.stick[GP_A]);
	input_report_button(GP_A, false);
	CHECK(pev.up[GP_A] == 0 && (input_buttons_physical() & GP_BIT(GP_A)));
	input_report_pad(2, 0, axes);
	CHECK(pev.up[GP_A] == 1 && !(input_buttons() & GP_BIT(GP_A)));
	/* the pad's D-pad is no stick */
	input_report_pad(2, GP_BIT(GP_UP), axes);
	CHECK(pev.down[GP_UP] == 1 && !pev.stick[GP_UP]);
	/* the pads go: nothing held, the sticks the device's own */
	input_report_pad(2, 0, NULL);
	input_report_pad(0, 0, NULL);
	CHECK(pev.up[GP_UP] == 1 && pev.up[GP_RIGHT] == 2);
	CHECK(NEAR(input_axis(GP_AXIS_LX), 0) && NEAR(input_axis(GP_AXIS_RY), 0) && input_buttons() == 0);
	/* a pad number out of range is nothing */
	input_report_pad(INPUT_PADS, GP_BIT(GP_B), NULL);
	CHECK(input_buttons() == 0);
	input_deinit();
	mainloop_free(ml);
}

/* The adapter's name from a sysfs of the test's own: maker and product,
 * the product that names its maker alone, the USB ids, nothing */
static void put_file(const char *dir, const char *name, const char *text)
{
	char p[512];
	FILE *f;

	snprintf(p, sizeof(p), "%s/%s", dir, name);
	f = fopen(p, "w");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void test_adapter_model(void)
{
	char root[] = "/tmp/test_bt_sysfs.XXXXXX", usb[600], hci[600], cmd[700], out[48];

	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	/* .../usb1/1-1 (the device), its interface 1-1:1.0 under it: hci0/device */
	snprintf(usb, sizeof(usb), "%s/devices/usb1/1-1", root);
	snprintf(cmd, sizeof(cmd), "mkdir -p %s/1-1:1.0 %s/class/bluetooth/hci0", usb, root);
	CHECK(system(cmd) == 0);
	snprintf(hci, sizeof(hci), "%s/class/bluetooth/hci0/device", root);
	snprintf(cmd, sizeof(cmd), "%s/1-1:1.0", usb);
	CHECK(symlink(cmd, hci) == 0);

	bluez_adapter_model(root, "/org/bluez/hci0", out, sizeof(out));
	CHECK(!strcmp(out, ""));
	put_file(usb, "idVendor", "3625\n");
	put_file(usb, "idProduct", "010b\n");
	bluez_adapter_model(root, "/org/bluez/hci0", out, sizeof(out));
	CHECK(!strcmp(out, "USB 3625:010b"));
	put_file(usb, "manufacturer", "Realtek\n");
	put_file(usb, "product", "802.11ax WLAN Adapter\n");
	bluez_adapter_model(root, "/org/bluez/hci0", out, sizeof(out));
	CHECK(!strcmp(out, "Realtek 802.11ax WLAN Adapter"));
	put_file(usb, "product", "Realtek Bluetooth Radio\n");
	bluez_adapter_model(root, "/org/bluez/hci0", out, sizeof(out));
	CHECK(!strcmp(out, "Realtek Bluetooth Radio"));
	bluez_adapter_model(root, "/org/bluez/hci1", out, sizeof(out));	/* not there */
	CHECK(!strcmp(out, ""));
	bluez_adapter_model(root, "/org/bluez", out, sizeof(out));	/* not an adapter */
	CHECK(!strcmp(out, ""));
	snprintf(cmd, sizeof(cmd), "rm -r '%s'", root);
	CHECK(system(cmd) == 0);
}

/* ---- devices left unused (services/bt_idle.c, the pads' use, the service) ---- */

#define MIN_MS 60000ULL
#define T0 1000000ULL		/* the clocks at the start, ms */

static struct bt_idle_dev idev(const char *addr, unsigned what, bool busy, uint64_t used)
{
	struct bt_idle_dev d;

	memset(&d, 0, sizeof(d));
	snprintf(d.addr, sizeof(d.addr), "%s", addr);
	d.what = what;
	d.busy = busy;
	d.used_ms = used;
	return d;
}

/* One step at mono (the boot clock as far ahead as boot_ahead says), the
 * addresses it says to disconnect, " "-separated */
static uint64_t boot_ahead;

static const char *istep(struct bt_idle *s, const struct bt_idle_dev *d, int n, bool decide, uint64_t mono)
{
	static char out_s[1024];
	char out[BT_IDLE_MAX][HAL_BT_ADDR_MAX + 1];
	int k = bt_idle_step(s, d, n, decide, mono, mono + boot_ahead, out, BT_IDLE_MAX);

	out_s[0] = '\0';
	for (int i = 0; i < k; i++)
		snprintf(out_s + strlen(out_s), sizeof(out_s) - strlen(out_s), "%s%s", i ? " " : "", out[i]);
	return out_s;
}

/* Steps every 20 s from 'from' to 'to' (both in): what they said, joined */
static const char *isteps(struct bt_idle *s, const struct bt_idle_dev *d, int n, uint64_t from, uint64_t to)
{
	static char all[1024];
	const char *o;

	all[0] = '\0';
	for (uint64_t t = from; t <= to; t += 20000) {
		o = istep(s, d, n, true, t);
		if (*o)
			snprintf(all + strlen(all), sizeof(all) - strlen(all), "%s%llu:%s", all[0] ? " " : "",
				 (unsigned long long)((t - from) / 1000), o);
	}
	return all;
}

#define CHECK_STR(got_, want_) do { \
	const char *g_ = (got_); \
	if (strcmp(g_, want_)) { \
		fprintf(stderr, "%s:%d: \"%s\", want \"%s\"\n", __FILE__, __LINE__, g_, want_); \
		failures++; \
	} \
} while (0)

#define IPAD "E4:17:D8:00:00:01"
#define IPAD2 "E4:17:D8:00:00:02"
#define IHP "AC:D6:18:00:00:09"

/*
 * The rule (bt_idle_step) with clocks of the test's own, a step every 20 s
 * as the service's timer:
 *   - a pad left alone goes once its 10 minutes are up, not a step before;
 *     still there, it is told again only a whole timeout later
 *   - a pad used every 5 minutes never goes; headphones playing never go,
 *     silent ones 10 minutes after the sound stopped
 *   - one that went and came back (by itself: a pad's Home) counts anew
 *   - "never" keeps nothing; set again, counted from then; 30 -> 5 minutes
 *     on the way: from the change
 *   - busy (paired, connected, disconnected on request) is in use; decide
 *     false only keeps the count
 *   - the system slept (the boot clock jumped, the monotonic one stood),
 *     the steps stopped for long, the clock went back: counted anew from
 *     then, nothing goes at once
 *   - what = 0 (a keyboard, a mouse) is never told
 */
static void test_idle_rule(void)
{
	struct bt_idle s;
	struct bt_idle_dev d[3];
	const uint64_t T = 10 * MIN_MS;

	boot_ahead = 0;
	/* a pad left alone: at 10:00, not at 9:40 */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	d[0] = idev(IPAD, BT_IDLE_PAD, false, 0);
	CHECK_STR(isteps(&s, d, 1, T0, T0 + T - 20000), "");
	CHECK_STR(istep(&s, d, 1, true, T0 + T), IPAD);
	/* still connected (the disconnect did not take): again a timeout later */
	CHECK_STR(isteps(&s, d, 1, T0 + T + 20000, T0 + 2 * T - 20000), "");
	CHECK_STR(istep(&s, d, 1, true, T0 + 2 * T), IPAD);

	/* used every 5 minutes for half an hour: never; then 10 minutes after the last use */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	for (uint64_t t = T0; t <= T0 + 30 * MIN_MS; t += 20000) {
		if ((t - T0) % (5 * MIN_MS) == 0)
			d[0] = idev(IPAD, BT_IDLE_PAD, false, t);
		CHECK_STR(istep(&s, d, 1, true, t), "");
	}
	CHECK_STR(isteps(&s, d, 1, T0 + 30 * MIN_MS + 20000, T0 + 40 * MIN_MS),
		  "580:" IPAD);	/* 9:40 after 30:20, 10:00 after the use at 30:00 */

	/* headphones: the sound goes to them (heard each step), then stops at 12:00 */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	for (uint64_t t = T0; t <= T0 + 12 * MIN_MS; t += 20000) {
		d[0] = idev(IHP, BT_IDLE_AUDIO, false, t);
		CHECK_STR(istep(&s, d, 1, true, t), "");
	}
	CHECK_STR(isteps(&s, d, 1, T0 + 12 * MIN_MS + 20000, T0 + 23 * MIN_MS), "580:" IHP);

	/* gone at 9:00, back at 9:20 by itself: counted from 9:20 */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	d[0] = idev(IPAD, BT_IDLE_PAD, false, 0);
	d[1] = idev(IPAD2, BT_IDLE_PAD, false, 0);
	CHECK_STR(isteps(&s, d, 2, T0, T0 + 9 * MIN_MS - 20000), "");
	CHECK_STR(istep(&s, &d[1], 1, false, T0 + 9 * MIN_MS), "");	/* the first one went */
	CHECK_STR(isteps(&s, d, 2, T0 + 9 * MIN_MS + 20000, T0 + 19 * MIN_MS + 40000),
		  "40:" IPAD2 " 600:" IPAD);	/* the other one at 10:00 as before */

	/* never: nothing kept, nothing told */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, 0, T0);
	d[0] = idev(IPAD, BT_IDLE_PAD, false, 0);
	CHECK_STR(isteps(&s, d, 1, T0, T0 + 60 * MIN_MS), "");
	CHECK(s.n == 0);
	/* 10 minutes from 60:00 on: from then, not from the connection */
	bt_idle_set_timeout(&s, T, T0 + 60 * MIN_MS);
	CHECK_STR(isteps(&s, d, 1, T0 + 60 * MIN_MS + 20000, T0 + 80 * MIN_MS), "600:" IPAD);
	/* 30 minutes, then 5 at 20:00 (idle all along): from 20:00 */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, 30 * MIN_MS, T0);
	CHECK_STR(isteps(&s, d, 1, T0, T0 + 20 * MIN_MS), "");
	bt_idle_set_timeout(&s, 5 * MIN_MS, T0 + 20 * MIN_MS);
	CHECK_STR(isteps(&s, d, 1, T0 + 20 * MIN_MS + 20000, T0 + 26 * MIN_MS), "280:" IPAD);
	/* the same timeout set again changes nothing */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	CHECK_STR(isteps(&s, d, 1, T0, T0 + 5 * MIN_MS), "");
	bt_idle_set_timeout(&s, T, T0 + 5 * MIN_MS);
	CHECK_STR(isteps(&s, d, 1, T0 + 5 * MIN_MS + 20000, T0 + T), "280:" IPAD);

	/* busy until 4:00 (being connected): from 4:00 */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	d[0] = idev(IPAD, BT_IDLE_PAD, true, 0);
	CHECK_STR(isteps(&s, d, 1, T0, T0 + 4 * MIN_MS), "");
	d[0].busy = false;
	CHECK_STR(isteps(&s, d, 1, T0 + 4 * MIN_MS + 20000, T0 + 15 * MIN_MS), "580:" IPAD);
	/* decide false: kept, told at the first step that decides */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	d[0] = idev(IPAD, BT_IDLE_PAD, false, 0);
	for (uint64_t t = T0; t <= T0 + 12 * MIN_MS; t += 20000)
		CHECK_STR(istep(&s, d, 1, false, t), "");
	CHECK_STR(istep(&s, d, 1, true, T0 + 12 * MIN_MS + 20000), IPAD);

	/* asleep at 9:40 for an hour (the boot clock jumps, the monotonic one
	 * stands): nothing at once, 10 minutes from waking */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	CHECK_STR(isteps(&s, d, 1, T0, T0 + T - 20000), "");
	boot_ahead = 60 * MIN_MS;
	CHECK_STR(isteps(&s, d, 1, T0 + T, T0 + 2 * T - 20000), "");
	CHECK_STR(istep(&s, d, 1, true, T0 + 2 * T), IPAD);
	/* a short sleep, under BT_IDLE_SLEPT_MS: no matter */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	boot_ahead = 0;
	CHECK_STR(isteps(&s, d, 1, T0, T0 + T - 40000), "");
	boot_ahead = BT_IDLE_SLEPT_MS - 500;
	CHECK_STR(isteps(&s, d, 1, T0 + T - 20000, T0 + T), "20:" IPAD);
	boot_ahead = 0;
	/* steps that stopped for 2 minutes at 9:00 (the thread held): from then */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	CHECK_STR(isteps(&s, d, 1, T0, T0 + 9 * MIN_MS), "");
	CHECK_STR(isteps(&s, d, 1, T0 + 11 * MIN_MS, T0 + 21 * MIN_MS), "600:" IPAD);
	/* a step at 9:40 + 80 s: under the gap, counted on */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	CHECK_STR(isteps(&s, d, 1, T0, T0 + T - 20000), "");
	CHECK_STR(istep(&s, d, 1, true, T0 + T + 60000), IPAD);
	/* a clock that went back: counted anew, no wrap */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	CHECK_STR(isteps(&s, d, 1, T0, T0 + 9 * MIN_MS), "");
	CHECK_STR(istep(&s, d, 1, true, T0 + 5 * MIN_MS), "");
	CHECK_STR(isteps(&s, d, 1, T0 + 5 * MIN_MS + 20000, T0 + 15 * MIN_MS), "580:" IPAD);
	/* a use stamped after the step's clock (another thread's): no wrap */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	d[0] = idev(IPAD, BT_IDLE_PAD, false, T0 + 500);
	CHECK_STR(istep(&s, d, 1, true, T0), "");
	d[0].used_ms = 0;
	CHECK_STR(isteps(&s, d, 1, T0 + 20000, T0 + T), "580:" IPAD);

	/* a keyboard (what 0) is never told; a pad beside it is */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	d[0] = idev("34:88:5D:00:00:03", 0, false, 0);
	d[1] = idev(IPAD, BT_IDLE_PAD, false, 0);
	CHECK_STR(isteps(&s, d, 2, T0, T0 + 2 * T), "600:" IPAD " 1200:" IPAD);
	/* Bluetooth off, on again (bt_idle_reset()): counted from on */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	CHECK_STR(isteps(&s, &d[1], 1, T0, T0 + 9 * MIN_MS), "");
	bt_idle_reset(&s);
	CHECK_STR(isteps(&s, &d[1], 1, T0 + 9 * MIN_MS + 20000, T0 + 20 * MIN_MS), "600:" IPAD);
	/* the same device twice in a list: once */
	bt_idle_init(&s);
	bt_idle_set_timeout(&s, T, T0);
	d[0] = d[1];
	CHECK_STR(isteps(&s, d, 2, T0, T0 + T), "600:" IPAD);
	CHECK(s.n == 1);
}

/*
 * What the service gives the rule (bt_idle_devs): connected only; a
 * keyboard and a mouse never, a pad's nodes in them or not; a pad only
 * while its use is seen: any device with a pad node of its address
 * (either case), used when its node was; a node whose address is not
 * known is every gamepad's (by kind) use; a gamepad by kind without such
 * a node (another's address only, or none at all) is left alone, by its
 * sound alone if it is headphones too; headphones (an A2DP sink) used when
 * the sound went to them, if they are the ones it goes to
 */
static void test_idle_devs(void)
{
	struct hal_bt_dev devs[7];
	struct pad_use pads[3];
	struct bt_idle_dev out[8];
	int n;

	memset(devs, 0, sizeof(devs));
	memset(pads, 0, sizeof(pads));
	snprintf(devs[0].addr, sizeof(devs[0].addr), "e4:17:d8:00:00:01");	/* a gamepad, its node */
	devs[0].kind = HAL_BT_GAMEPAD;
	snprintf(devs[1].addr, sizeof(devs[1].addr), "E4:17:D8:00:00:02");	/* a gamepad, no node */
	devs[1].kind = HAL_BT_GAMEPAD;
	snprintf(devs[2].addr, sizeof(devs[2].addr), "98:B6:E9:00:00:04");	/* "other", a pad node */
	devs[2].kind = HAL_BT_OTHER;
	snprintf(devs[3].addr, sizeof(devs[3].addr), "34:88:5D:00:00:03");	/* a keyboard with a pad node */
	devs[3].kind = HAL_BT_KEYBOARD;
	snprintf(devs[4].addr, sizeof(devs[4].addr), "34:88:5D:00:00:05");
	devs[4].kind = HAL_BT_MOUSE;
	snprintf(devs[5].addr, sizeof(devs[5].addr), IHP);
	devs[5].kind = HAL_BT_HEADPHONES;
	devs[5].audio = true;
	snprintf(devs[6].addr, sizeof(devs[6].addr), "11:22:33:44:55:66");	/* a phone */
	devs[6].kind = HAL_BT_PHONE;
	for (int i = 0; i < 7; i++)
		devs[i].connected = true;
	devs[1].busy = HAL_BT_CONNECTING;
	devs[2].busy = HAL_BT_DISCONNECTING;
	snprintf(pads[0].addr, sizeof(pads[0].addr), "E4:17:D8:00:00:01");
	pads[0].used_ms = 500;
	snprintf(pads[1].addr, sizeof(pads[1].addr), "98:b6:e9:00:00:04");
	pads[1].used_ms = 700;
	snprintf(pads[2].addr, sizeof(pads[2].addr), "34:88:5D:00:00:03");
	pads[2].used_ms = 900;
	/* the gamepad without a node of its own (only others' addresses): none */
	n = bt_idle_devs(devs, 7, pads, 3, "ac:d6:18:00:00:09", 1200, out, 8);
	CHECK(n == 3);
	CHECK(!strcmp(out[0].addr, "E4:17:D8:00:00:01") && out[0].what == BT_IDLE_PAD && out[0].used_ms == 500 &&
	      !out[0].busy);
	CHECK(!strcmp(out[1].addr, "98:B6:E9:00:00:04") && out[1].what == BT_IDLE_PAD && out[1].used_ms == 700 &&
	      out[1].busy);
	CHECK(!strcmp(out[2].addr, IHP) && out[2].what == BT_IDLE_AUDIO && out[2].used_ms == 1200);
	/* the sound goes to others: the headphones are not used */
	n = bt_idle_devs(devs, 7, pads, 3, "AC:D6:18:00:00:0A", 1200, out, 8);
	CHECK(n == 3 && out[2].used_ms == 0);
	n = bt_idle_devs(devs, 7, pads, 3, NULL, 1200, out, 8);
	CHECK(n == 3 && out[2].used_ms == 0);
	/* no pad node at all (a build without input_pad, every pad past its
	 * slots): no pad, gamepads by kind or not; the headphones still */
	n = bt_idle_devs(devs, 7, pads, 0, IHP, 1200, out, 8);
	CHECK(n == 1 && !strcmp(out[0].addr, IHP) && out[0].what == BT_IDLE_AUDIO);
	/* a gamepad that is headphones too, no node: by its sound alone */
	devs[1].audio = true;
	n = bt_idle_devs(devs, 7, pads, 3, "e4:17:d8:00:00:02", 1500, out, 8);
	CHECK(n == 4 && !strcmp(out[1].addr, "E4:17:D8:00:00:02") && out[1].what == BT_IDLE_AUDIO &&
	      out[1].used_ms == 1500 && out[1].busy);
	n = bt_idle_devs(devs, 7, pads, 3, IHP, 1500, out, 8);
	CHECK(n == 4 && out[1].what == BT_IDLE_AUDIO && out[1].used_ms == 0);
	devs[1].audio = false;
	/* a node without an address: every gamepad's (by kind) use, the one
	 * without a node of its own a pad by it; not the "other" device whose
	 * node it was, not the headphones' */
	pads[1].addr[0] = '\0';
	n = bt_idle_devs(devs, 7, pads, 3, NULL, 0, out, 8);
	CHECK(n == 3);
	CHECK(!strcmp(out[0].addr, "E4:17:D8:00:00:01") && out[0].what == BT_IDLE_PAD && out[0].used_ms == 700);
	CHECK(!strcmp(out[1].addr, "E4:17:D8:00:00:02") && out[1].what == BT_IDLE_PAD && out[1].used_ms == 700);
	CHECK(!strcmp(out[2].addr, IHP) && out[2].what == BT_IDLE_AUDIO && out[2].used_ms == 0);
	/* not connected: none */
	for (int i = 0; i < 7; i++)
		devs[i].connected = false;
	CHECK(bt_idle_devs(devs, 7, pads, 3, IHP, 1200, out, 8) == 0);
	/* out's room */
	devs[0].connected = devs[1].connected = true;
	CHECK(bt_idle_devs(devs, 7, pads, 3, NULL, 0, out, 1) == 1);
}

/* The pad on Bluetooth of slot: its use now, 0 none open */
static uint64_t pad_used(const char *addr)
{
	struct pad_use u[INPUT_PADS];
	int n = input_pad_bt_use(u, INPUT_PADS);

	for (int i = 0; i < n; i++)
		if (!strcmp(u[i].addr, addr))
			return u[i].used_ms;
	return 0;
}

/* Did the event (on slot) tell a use of the pad of addr? */
static bool used_by(const char *addr, int slot, int type, int code, int value)
{
	uint64_t before = pad_used(addr);

	usleep(3000);		/* now_ms() moves on */
	pad_set(slot, type, code, value);
	return pad_used(addr) != before;
}

/*
 * The pads' use (drivers/input_pad.c): a pad on Bluetooth is told with its
 * address when it opens; a button, a stick out of its dead zone, an
 * analog trigger pressed, the D-pad are uses; the stick's jitter inside
 * the dead zone, a trigger touched under its press, the same state again
 * are not; a USB pad is not told; a Joy-Con's use is its pair's; one that
 * goes is no longer told; uses are told at most every use step
 */
static void test_pad_use(void)
{
	const struct input_id bt = { BUS_BLUETOOTH, 0x045e, 0x0b13, 0 };
	const struct input_id usb = { BUS_USB, 0x045e, 0x0b12, 0 };
	const struct input_id id_l = { BUS_BLUETOOTH, 0x057e, 0x2006, 0 };
	const struct input_id id_r = { BUS_BLUETOOTH, 0x057e, 0x2007, 0 };
	struct input_config cfg = { .repeat_delay_ms = 400, .repeat_period_ms = 120,
				    .stick_press = 0.5f, .stick_release = 0.3f, .stick_deadzone = 0.15f };
	uint8_t keys[KEY_MAX / 8 + 1], abs[ABS_MAX / 8 + 1], props[INPUT_PROP_MAX / 8 + 1] = { 0 };
	struct input_absinfo ai[ABS_CNT];
	struct pad_use u[INPUT_PADS];
	struct mainloop *ml = mainloop_new("paduse");

	input_init(ml, &cfg, NULL, NULL);
	for (int i = 0; i < INPUT_PADS; i++)
		pad_test_gone(i);
	CHECK(input_pad_bt_use(u, INPUT_PADS) == 0);
	pad_test_use_step(0);
	/* opened: told, with its address */
	trigger_pad_caps(1, keys, abs, ai);
	pad_test_set_addr(IPAD);
	CHECK(pad_test(0, NULL, keys, abs, props, ai, &bt, NULL, 0));
	CHECK(input_pad_bt_use(u, INPUT_PADS) == 1 && !strcmp(u[0].addr, IPAD) && u[0].used_ms > 0);
	/* a USB pad beside it: not told */
	pad_test_set_addr(NULL);
	CHECK(pad_test(1, NULL, keys, abs, props, ai, &usb, NULL, 0));
	CHECK(input_pad_bt_use(u, INPUT_PADS) == 1);
	/* uses */
	CHECK(used_by(IPAD, 0, EV_KEY, BTN_SOUTH, 1));
	CHECK(!used_by(IPAD, 0, EV_KEY, BTN_SOUTH, 1));		/* the same again */
	CHECK(used_by(IPAD, 0, EV_KEY, BTN_SOUTH, 0));
	CHECK(!used_by(IPAD, 0, EV_ABS, ABS_X, 2000));		/* jitter in the dead zone */
	CHECK(!used_by(IPAD, 0, EV_ABS, ABS_RY, -2500));
	CHECK(used_by(IPAD, 0, EV_ABS, ABS_X, 20000));		/* the stick pushed */
	CHECK(used_by(IPAD, 0, EV_ABS, ABS_X, 20500));		/* ...and moved */
	CHECK(!used_by(IPAD, 0, EV_ABS, ABS_X, 20500));
	CHECK(used_by(IPAD, 0, EV_ABS, ABS_X, 0));		/* let go */
	CHECK(!used_by(IPAD, 0, EV_ABS, ABS_Z, 60));		/* a trigger touched */
	CHECK(used_by(IPAD, 0, EV_ABS, ABS_Z, 255));		/* pressed */
	CHECK(used_by(IPAD, 0, EV_ABS, ABS_Z, 0));
	/* the USB pad's use is not the Bluetooth one's */
	CHECK(!used_by(IPAD, 1, EV_KEY, BTN_SOUTH, 1));
	/* at most every use step */
	pad_test_use_step(60000);
	CHECK(!used_by(IPAD, 0, EV_KEY, BTN_EAST, 1));
	pad_test_use_step(0);
	CHECK(used_by(IPAD, 0, EV_KEY, BTN_EAST, 0));
	pad_test_gone(0);
	pad_test_gone(1);
	CHECK(input_pad_bt_use(u, INPUT_PADS) == 0);

	/* two Joy-Cons: either half's use is both's; alone, its own */
	joycon_caps(true, keys, abs, ai);
	pad_test_set_addr(IPAD);
	CHECK(pad_test(0, NULL, keys, abs, props, ai, &id_l, NULL, 0));
	joycon_caps(false, keys, abs, ai);
	pad_test_set_addr(IPAD2);
	CHECK(pad_test(1, NULL, keys, abs, props, ai, &id_r, NULL, 0));
	CHECK(input_pad_bt_use(u, INPUT_PADS) == 2);
	CHECK(used_by(IPAD2, 0, EV_KEY, BTN_DPAD_UP, 1));	/* the left one's D-pad: the right one used */
	CHECK(used_by(IPAD, 1, EV_KEY, BTN_EAST, 1));		/* the right one's A: the left one used */
	CHECK(!used_by(IPAD, 1, EV_ABS, ABS_RX, 1500));		/* jitter: neither */
	pad_test_gone(1);
	CHECK(input_pad_bt_use(u, INPUT_PADS) == 1);
	CHECK(used_by(IPAD, 0, EV_KEY, BTN_DPAD_UP, 0));
	pad_test_gone(0);
	pad_test_set_addr(NULL);
	pad_test_use_step(1000);
	input_deinit();
	mainloop_free(ml);
}

/* The address of a node from a sysfs of the test's own: the HID device's
 * HID_UNIQ first (lower case from bluez), the input device's uniq, upper
 * case; a USB serial or nothing is none */
static void test_pad_bt_addr(void)
{
	const char *tmp = getenv("TMPDIR") && *getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
	char root[256], dir[400], cmd[600], out[HAL_BT_ADDR_MAX + 1];

	snprintf(root, sizeof(root), "%s/test_bt_uniq.XXXXXX", tmp);
	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(dir, sizeof(dir), "%s/class/input/event7/device/device", root);
	snprintf(cmd, sizeof(cmd), "mkdir -p '%s'", dir);
	CHECK(system(cmd) == 0);
	snprintf(dir, sizeof(dir), "%s/class/input/event7/device", root);
	CHECK(!pad_bt_addr(root, 7, out) && !out[0]);			/* nothing */
	put_file(dir, "uniq", "e4:17:d8:0a:bc:01\n");
	CHECK(pad_bt_addr(root, 7, out) && !strcmp(out, "E4:17:D8:0A:BC:01"));
	put_file(dir, "device/uevent", "DRIVER=nintendo\nHID_ID=0005:0000057E:00002009\n"
				       "HID_NAME=Pro Controller\nHID_PHYS=d4:d6:df:9f:bc:99\n"
				       "HID_UNIQ=98:b6:e9:12:34:56\nMODALIAS=hid:b0005\n");
	CHECK(pad_bt_addr(root, 7, out) && !strcmp(out, "98:B6:E9:12:34:56"));
	put_file(dir, "device/uevent", "HID_UNIQ=0001\n");		/* a USB serial */
	CHECK(pad_bt_addr(root, 7, out) && !strcmp(out, "E4:17:D8:0A:BC:01"));
	put_file(dir, "device/uevent", "HID_UNIQ=\n");
	put_file(dir, "uniq", "E4:17:D8:0A:BC:01:FF\n");		/* longer */
	CHECK(!pad_bt_addr(root, 7, out) && !out[0]);
	put_file(dir, "uniq", "E4-17-D8-0A-BC-01\n");
	CHECK(!pad_bt_addr(root, 7, out));
	put_file(dir, "uniq", "E4:17:D8:0A:BC:0G\n");
	CHECK(!pad_bt_addr(root, 7, out));
	put_file(dir, "uniq", "E4:17:D8:0A:BC:01");			/* no line end */
	CHECK(pad_bt_addr(root, 7, out) && !strcmp(out, "E4:17:D8:0A:BC:01"));
	CHECK(!pad_bt_addr(root, 8, out));				/* no such node */
	snprintf(cmd, sizeof(cmd), "rm -r '%s'", root);
	CHECK(system(cmd) == 0);
}

/* The service with the fake driver and clocks of the test's own */
static uint64_t fmono, fboot;
static uint64_t f_mono(void) { return fmono; }
static uint64_t f_boot(void) { return fboot; }

/* Looks every 20 s of the fake clock until it has gone 'until' ms on, or a
 * disconnect is asked; returns the ms it went on */
static uint64_t idle_until(uint64_t until)
{
	uint64_t t0 = fmono;

	fk.log[0] = '\0';
	while (fmono - t0 < until) {
		fmono += 20000;
		fboot += 20000;
		bt_service_idle_check();
		if (strstr(fk.log, "disconnect"))
			break;
	}
	return fmono - t0;
}

#define IKBD "34:88:5D:00:00:03"

static uint8_t ipad_keys[KEY_MAX / 8 + 1], ipad_abs[ABS_MAX / 8 + 1], ipad_props[INPUT_PROP_MAX / 8 + 1];
static struct input_absinfo ipad_ai[ABS_CNT];
static const struct input_id ipad_id = { BUS_BLUETOOTH, 0x045e, 0x0b13, 0 };

/* The pad's node opens (input_pad, slot 0) with the address addr, on
 * the test's clock: its use from now */
static void ipad_open(const char *addr)
{
	pad_test_use_clock(f_mono);
	pad_test_use_step(0);
	pad_test_set_addr(addr);
	trigger_pad_caps(1, ipad_keys, ipad_abs, ipad_ai);
	CHECK(pad_test(0, NULL, ipad_keys, ipad_abs, ipad_props, ipad_ai, &ipad_id, NULL, 0));
}

/* ...and goes */
static void ipad_gone(void)
{
	pad_test_gone(0);
	pad_test_set_addr(NULL);
	pad_test_use_step(1000);
	pad_test_use_clock(NULL);
}

/*
 * Through the service's and ctl_bt's real entries: the setting (5 min) is
 * kept in the settings file and read back at the next start; a gamepad
 * whose use is not seen (no pad node of its address) never, for an hour;
 * once its node is open, left alone it is disconnected at 5:00 (the
 * driver's Disconnect: still paired), once, with a toast "disconnected:
 * idle" and its name; back by itself, nothing until its node opens; the
 * keyboard beside it never; "never" disconnects nothing for an hour;
 * nothing while Bluetooth is off; nothing while another device is being
 * connected (then at the next look); waking up after an hour asleep
 * disconnects nothing at once
 */
/* Each step once the loop has delivered what the one before posted */
static void i_start(void)
{
	snap();
	CHECK(c.bt.idle_min == 10);		/* the default */
	act(ACT_SET_BT_IDLE, 5, NULL);
	snap();
	CHECK(c.bt.idle_min == 5 && c.bt.available && c.bt.connected == 2);
	CHECK_NOTES("");
	/* a gamepad input_pad has no node of (its slots all taken, a game
	 * reads it itself): its use is not seen, it stays */
	CHECK(idle_until(60 * MIN_MS) == 60 * MIN_MS);
	CHECK_LOG("");
	/* its node opens: a pad from the next look (nothing tells the service
	 * of a node), at 5:00 from it, not before; the keyboard never */
	ipad_open(PAD);
	CHECK(idle_until(10 * MIN_MS) == 5 * MIN_MS + 20000);
	CHECK_LOG("disconnect");
	CHECK(fk.devs[0].busy == HAL_BT_DISCONNECTING && fk.devs[1].busy == HAL_BT_IDLE);
}

static void i_gone(void)
{
	snprintf(want, sizeof(want), "%d:0:Pad", NOTIFY_BT_IDLE);
	CHECK_NOTES(want);
	fk.devs[0].busy = HAL_BT_IDLE;		/* bluetoothd did it: still paired */
	fk.devs[0].connected = false;
	ipad_gone();				/* its node with it */
	fk_raise(HAL_BT_EV_DEVICES);
}

static void i_back(void)
{
	CHECK_NOTES("");			/* no "disconnected" of its own besides */
	CHECK(idle_until(30 * MIN_MS) == 30 * MIN_MS);	/* the keyboard alone: never */
	CHECK_LOG("");
	/* the pad back by itself */
	fk.devs[0].connected = true;
	fk_raise(HAL_BT_EV_DEVICES);
}

static void i_counted(void)
{
	snprintf(want, sizeof(want), "%d:1:Pad", NOTIFY_BT_CONNECTED);	/* as any that comes by itself */
	CHECK_NOTES(want);
	/* its node not open yet: no pad, looked at however long */
	CHECK(idle_until(10 * MIN_MS) == 10 * MIN_MS);
	CHECK_LOG("");
	/* it opens */
	ipad_open(PAD);
	fmono += 4 * MIN_MS;			/* no look for 4 minutes: a gap... */
	fboot += 4 * MIN_MS;
	bt_service_idle_check();		/* ...counted anew from here */
	CHECK(idle_until(10 * MIN_MS) == 5 * MIN_MS);
	fk.devs[0].busy = HAL_BT_IDLE;
}

static void i_never(void)
{
	snprintf(want, sizeof(want), "%d:0:Pad", NOTIFY_BT_IDLE);
	CHECK_NOTES(want);
	/* never: nothing for an hour */
	act(ACT_SET_BT_IDLE, 0, NULL);
	CHECK(idle_until(60 * MIN_MS) == 60 * MIN_MS);
	CHECK_LOG("");
	/* 5 again: from the change, not from the hour */
	act(ACT_SET_BT_IDLE, 5, NULL);
	CHECK(idle_until(10 * MIN_MS) == 5 * MIN_MS);
	fk.devs[0].busy = HAL_BT_IDLE;
	/* Bluetooth off, bluetoothd slow to power the adapter off */
	fk.echo = false;
	act(ACT_BT_ENABLE, 0, NULL);
}

static void i_off(void)
{
	/* nothing (the fake keeps the pad connected) */
	CHECK(fk.st.powered);
	CHECK(idle_until(17 * MIN_MS) == 17 * MIN_MS);	/* not a whole number of timeouts */
	CHECK(!strstr(fk.log, "disconnect"));
	act(ACT_BT_ENABLE, 1, NULL);
	fk.echo = true;
}

static void i_on(void)
{
	CHECK(fk.st.powered);
	CHECK(idle_until(10 * MIN_MS) == 5 * MIN_MS);	/* from on */
	fk.devs[0].busy = HAL_BT_IDLE;
	/* another device being connected: not meanwhile, at the next look after */
	fk.devs[1].busy = HAL_BT_CONNECTING;
	CHECK(idle_until(8 * MIN_MS) == 8 * MIN_MS);
	CHECK_LOG("");
	fk.devs[1].busy = HAL_BT_IDLE;
	CHECK(idle_until(MIN_MS) == 20000);
	fk.devs[0].busy = HAL_BT_IDLE;
	/* asleep for an hour at 4:40: nothing at once, 5 minutes from waking */
	CHECK(idle_until(4 * MIN_MS + 40000) == 4 * MIN_MS + 40000);
	fboot += 60 * MIN_MS;
	CHECK(idle_until(10 * MIN_MS) == 5 * MIN_MS + 20000);
	fk.devs[0].busy = HAL_BT_IDLE;
}

/* The adapter off by itself (bluetoothd does not power it): nothing */
static void i_unpowered(void)
{
	fk.echo = false;
	fk.st.powered = false;
	fk_raise(HAL_BT_EV_STATUS);
}

static void i_unpowered2(void)
{
	CHECK(idle_until(17 * MIN_MS) == 17 * MIN_MS);
	CHECK(!strstr(fk.log, "disconnect"));
	fk.echo = true;
	fk.st.powered = true;
	fk_raise(HAL_BT_EV_STATUS);
}

/* Disconnected and back within one look (the pad's Home): from then */
static void i_quick(void)
{
	/* "5 again", "from on", after the connection, after waking */
	snprintf(want, sizeof(want), "%d:0:Pad %d:0:Pad %d:0:Pad %d:0:Pad", NOTIFY_BT_IDLE, NOTIFY_BT_IDLE,
		 NOTIFY_BT_IDLE, NOTIFY_BT_IDLE);
	CHECK_NOTES(want);
	CHECK(idle_until(4 * MIN_MS + 40000) == 4 * MIN_MS + 40000);
	fk.devs[0].connected = false;
	fk_raise(HAL_BT_EV_DEVICES);
}

static void i_quick2(void)
{
	fk.devs[0].connected = true;
	fk_raise(HAL_BT_EV_DEVICES);
}

static void i_quick3(void)
{
	CHECK(idle_until(10 * MIN_MS) == 5 * MIN_MS);
	fk.devs[0].busy = HAL_BT_IDLE;
	/* bluetoothd lost at 4:40, back 3 s later: from then */
	CHECK(idle_until(4 * MIN_MS + 40000) == 4 * MIN_MS + 40000);
	fk_raise(HAL_BT_EV_LOST);
}

static void i_lost(void)
{
	CHECK(fk.opened);
	CHECK(idle_until(10 * MIN_MS) == 5 * MIN_MS);
	fk.devs[0].busy = HAL_BT_IDLE;
	fk.devs[0].connected = false;		/* the pad off, headphones come */
	ipad_gone();
	dev_set(2, IHP, "Phones", true, true);
	fk.devs[2].kind = HAL_BT_HEADPHONES;
	fk.devs[2].audio = true;
	fk.audio = (struct hal_bt_audio){ .present = true, .addr = IHP, .path = "/org/bluealsa/x/sink",
					  .rate = 48000, .channels = 2 };
	fk_raise(HAL_BT_EV_DEVICES | HAL_BT_EV_AUDIO);
}

/* Headphones: never while the sound goes to them, 5 minutes after it stopped */
static void i_phones(void)
{
	notes(got, sizeof(got));
	fk.log[0] = '\0';
	for (int i = 0; i < 30; i++) {		/* 10 minutes of sound */
		fmono += 20000;
		fboot += 20000;
		route_test_heard(fmono - 300);
		bt_service_idle_check();
	}
	CHECK_LOG("");
	CHECK(idle_until(10 * MIN_MS) == 5 * MIN_MS);
	CHECK(fk.devs[2].busy == HAL_BT_DISCONNECTING);
}

static void i_phones2(void)
{
	snprintf(want, sizeof(want), "%d:0:Phones", NOTIFY_BT_IDLE);
	CHECK_NOTES(want);
	route_test_heard(0);
	fk.devs[2].busy = HAL_BT_IDLE;
	fk.devs[2].connected = false;
	fk.audio.present = false;
	/* a pad known only by its node (no kind): its use through input_pad */
	fk.devs[0].connected = true;
	fk.devs[0].kind = HAL_BT_OTHER;
	fk_raise(HAL_BT_EV_DEVICES | HAL_BT_EV_AUDIO);
}

static void i_pad(void)
{
	snprintf(want, sizeof(want), "%d:1:Pad", NOTIFY_BT_CONNECTED);
	CHECK_NOTES(want);
	/* no node: no pad, never */
	CHECK(idle_until(20 * MIN_MS) == 20 * MIN_MS);
	CHECK_LOG("");
	/* its node opens (lower case, as bluez writes HID_UNIQ): from then */
	ipad_open("e4:17:d8:00:00:01");
	CHECK(idle_until(4 * MIN_MS + 40000) == 4 * MIN_MS + 40000);
	/* a press at 4:40: 5 minutes from it */
	pad_set(0, EV_KEY, BTN_SOUTH, 1);
	CHECK(idle_until(10 * MIN_MS) == 5 * MIN_MS);
	fk.devs[0].busy = HAL_BT_IDLE;
	/* the stick's jitter in its dead zone at 4:40: still 20 s after */
	CHECK(idle_until(4 * MIN_MS + 40000) == 4 * MIN_MS + 40000);
	pad_set(0, EV_ABS, ABS_X, 1500);
	CHECK(idle_until(10 * MIN_MS) == 20000);
	ipad_gone();
}

static void i_end(void)
{
	snprintf(want, sizeof(want), "%d:0:Pad %d:0:Pad", NOTIFY_BT_IDLE, NOTIFY_BT_IDLE);
	CHECK_NOTES(want);
}

static const struct {
	void (*fn)(void);
	int wait_ms;		/* before the next one */
} isteps_fn[] = {
	{ i_start, 40 }, { i_gone, 40 }, { i_back, 40 }, { i_counted, 40 }, { i_never, 40 }, { i_off, 40 },
	{ i_on, 40 }, { i_unpowered, 40 }, { i_unpowered2, 40 }, { i_quick, 40 }, { i_quick2, 40 }, { i_quick3, 3300 }, { i_lost, 40 },
	{ i_phones, 40 }, { i_phones2, 40 }, { i_pad, 40 }, { i_end, 0 },
};
static unsigned istep_n;

static void inext(void *ud)
{
	(void)ud;
	isteps_fn[istep_n].fn();
	if (++istep_n == sizeof(isteps_fn) / sizeof(isteps_fn[0]))
		mainloop_quit(loop);
	else
		mainloop_add_timer(loop, (uint32_t)isteps_fn[istep_n - 1].wait_ms, 0, inext, NULL);
}

static void test_idle_service(void)
{
	struct platform pf = { .name = "test", .bt = { &fake_bt, NULL } };
	const char *tmp = getenv("TMPDIR") && *getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
	char conf_dir[256], conf[300];
	struct control_env env;
	struct input_config cfg = { .repeat_delay_ms = 400, .repeat_period_ms = 120,
				    .stick_press = 0.5f, .stick_release = 0.3f, .stick_deadzone = 0.15f };
	struct mainloop *iml = mainloop_new("btidle-input");

	input_init(iml, &cfg, NULL, NULL);
	snprintf(conf_dir, sizeof(conf_dir), "%s/test_bt_conf.XXXXXX", tmp);
	if (!mkdtemp(conf_dir)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(conf, sizeof(conf), "%s/bare_app.conf", conf_dir);
	loop = mainloop_new("btidle");
	env = (struct control_env){ .ml = loop, .pf = &pf };
	memset(&fk, 0, sizeof(fk));
	fk.efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	fk.can_open = fk.echo = true;
	fk.st = (struct hal_bt_status){ .adapter = true, .powered = true, .name = "odroid" };
	dev_set(0, PAD, "Pad", true, true);
	fk.devs[0].kind = HAL_BT_GAMEPAD;
	dev_set(1, IKBD, "Keyboard", true, true);
	fk.devs[1].kind = HAL_BT_KEYBOARD;
	fmono = fboot = T0;
	bt_service_test_clocks(f_mono, f_boot);
	CHECK(bus_init(loop) == 0 && ctx_init() == 0 && notify_init() == 0);
	CHECK(config_open(loop, conf) == 0);
	CHECK(bt_service_start(loop, &pf) == 0);
	CHECK(ctl_bt.init(&env) == 0);
	istep_n = 0;
	mainloop_add_timer(loop, 60, 0, inext, NULL);
	mainloop_run(loop);
	CHECK(istep_n == sizeof(isteps_fn) / sizeof(isteps_fn[0]));

	/* kept: the next start reads 5 from the file */
	ctl_bt.deinit();
	bt_service_stop();
	config_close();
	CHECK(config_open(loop, conf) == 0);
	CHECK(config_get_int("bt_idle", -1) == 5);
	CHECK(ctl_bt.init(&env) == 0);
	snap();
	CHECK(c.bt.idle_min == 5);
	/* a value the file should not have: the default */
	act(ACT_SET_BT_IDLE, -3, NULL);
	snap();
	CHECK(c.bt.idle_min == 10 && config_get_int("bt_idle", -1) == 10);
	ctl_bt.deinit();
	config_close();
	input_deinit();
	mainloop_free(iml);
	bt_service_test_clocks(NULL, NULL);
	notify_deinit();
	ctx_deinit();
	bus_deinit();
	mainloop_free(loop);
	close(fk.efd);
	unlink(conf);
	rmdir(conf_dir);
}

int main(void)
{
	test_resample();
	test_model_pcm();
	test_pad_battery();
	test_pad_as();
	test_pad_driver();
	test_joycons();
	test_pad_triggers();
	test_pads();
	test_kind_error();
	test_model();
	test_adapter_model();
	test_service();
	test_idle_rule();
	test_idle_devs();
	test_pad_use();
	test_pad_bt_addr();
	test_idle_service();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	printf("test_bt: ok\n");
	return 0;
}
