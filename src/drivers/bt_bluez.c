/*
 * Bluetooth through bluetoothd (BlueZ 5) on the D-Bus system bus.
 *
 * libdbus-1 in the caller's (control) thread: the connection's fd goes
 * into its loop, process() reads, dispatches and returns what changed.
 * Calls go out without waiting (only open() waits for its few), their
 * replies end a device's busy state and give the results of pair() and
 * connect(). A call can read what came meanwhile into libdbus' queue,
 * which the fd no longer shows: the caller runs process() after each one.
 *
 * bluetoothd's objects (the ObjectManager's adapters, devices and their
 * batteries) are mirrored here: from GetManagedObjects at open, then from
 * InterfacesAdded/Removed and PropertiesChanged. The first adapter by path
 * (hci0) is the one used; the others are kept for when it goes.
 *
 * Pairing goes through our agent (org.bluez.Agent1, KeyboardDisplay): a
 * keyboard gets a code to type on it (its passkey; for an old one a PIN
 * we choose), a device with a screen of its own a code to compare (yes or
 * no: answer()), pads and headphones pair with no question (Just Works;
 * an old headset with a PIN gets "0000"). A request for a device no pair()
 * asked for is refused unless accept_incoming() lets it through.
 *
 * bluealsa's PCMs are mirrored alike (its ObjectManager at /org/bluealsa,
 * read again whenever bluealsa starts): audio() names the A2DP sink of a
 * device on the adapter used, the headphones the sound can go to.
 */
#include "bt_bluez.h"

#include <dbus/dbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/stat.h>

#include "bluealsa.h"
#include "core/log.h"
#include "core/util.h"

#define TAG "bluez"
#define BLUEZ "org.bluez"
#define ADAPTER_IF "org.bluez.Adapter1"
#define DEVICE_IF "org.bluez.Device1"
#define BATTERY_IF "org.bluez.Battery1"
#define AGENT_IF "org.bluez.Agent1"
#define AGENT_MANAGER_IF "org.bluez.AgentManager1"
#define OBJMGR_IF "org.freedesktop.DBus.ObjectManager"
#define PROPS_IF "org.freedesktop.DBus.Properties"
#define REJECTED "org.bluez.Error.Rejected"
#define AGENT_PATH "/org/bare_app/agent"
#define CAPABILITY "KeyboardDisplay"
#define OPEN_CALL_MS 3000
#define PATH_MAX_LEN 64		/* /org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF */
#define MAX_ADAPTERS 4
#define MAX_DEVS 256		/* a crowded place has many heard */
#define MAX_RESULTS 8
#define MAX_PCMS 8
#define PCM_PATH_MAX 128
#define UUID_A2DP_SINK "0000110b-0000-1000-8000-00805f9b34fb"

struct bz_adapter {
	char path[PATH_MAX_LEN];
	char addr[HAL_BT_ADDR_MAX + 1];
	char alias[HAL_BT_NAME_MAX + 1];
	bool powered, discovering;
};

struct bz_dev {
	char path[PATH_MAX_LEN];
	char addr[HAL_BT_ADDR_MAX + 1];
	char alias[HAL_BT_NAME_MAX + 1];
	char icon[32];
	bool has_name;		/* the device told its name (the alias is not the address) */
	uint32_t cls;
	uint16_t appearance;
	bool paired, trusted, connected, audio;
	bool has_rssi;		/* heard by the discovery running now */
	int rssi;
	int battery;		/* -1 none */
	enum hal_bt_busy busy;
};

struct bz_pcm {
	char path[PCM_PATH_MAX];
	char device[PATH_MAX_LEN];	/* BlueZ's */
	char transport[24];
	unsigned format;
	int channels, rate;
};

struct bluez {
	DBusConnection *conn;
	bool agent;		/* ours is registered */
	bool lost;
	uint32_t events;
	struct bz_adapter adapters[MAX_ADAPTERS];
	int nadapters;
	struct bz_dev *devs;
	int ndevs;
	struct hal_bt_request req;
	DBusMessage *confirm;	/* RequestConfirmation waiting for answer() */
	struct hal_bt_result results[MAX_RESULTS];
	int nresults;
	bool accept_incoming;
	struct bz_pcm pcms[MAX_PCMS];
	int npcms;
};

/* What a pending call is for */
enum op_kind { OP_PAIR, OP_CONNECT, OP_CONNECT_AFTER_PAIR, OP_DISCONNECT, OP_IGNORE, OP_PCMS };

struct op {
	struct bluez *b;
	enum op_kind kind;
	char path[PATH_MAX_LEN];
};

static void copy(char *dst, size_t size, const char *src)
{
	snprintf(dst, size, "%s", src ? src : "");
}

/* ---- the mirror --------------------------------------------------------- */

static int adapter_cmp(const void *a, const void *b)
{
	return strcmp(((const struct bz_adapter *)a)->path, ((const struct bz_adapter *)b)->path);
}

static struct bz_adapter *adapter_get(struct bluez *b, const char *path, bool add)
{
	int i;

	for (i = 0; i < b->nadapters; i++)
		if (!strcmp(b->adapters[i].path, path))
			return &b->adapters[i];
	if (!add || b->nadapters == MAX_ADAPTERS || strlen(path) >= PATH_MAX_LEN)
		return NULL;
	memset(&b->adapters[b->nadapters], 0, sizeof(b->adapters[0]));
	copy(b->adapters[b->nadapters].path, PATH_MAX_LEN, path);
	b->nadapters++;
	qsort(b->adapters, (size_t)b->nadapters, sizeof(b->adapters[0]), adapter_cmp);
	return adapter_get(b, path, false);
}

/* The adapter used: the first by path, NULL without one */
static const struct bz_adapter *adapter_used(const struct bluez *b)
{
	return b->nadapters ? &b->adapters[0] : NULL;
}

static bool on_adapter(const struct bz_dev *d, const struct bz_adapter *a)
{
	size_t n = strlen(a->path);

	return !strncmp(d->path, a->path, n) && d->path[n] == '/';
}

static struct bz_dev *dev_get(struct bluez *b, const char *path, bool add)
{
	int i;

	for (i = 0; i < b->ndevs; i++)
		if (!strcmp(b->devs[i].path, path))
			return &b->devs[i];
	if (!add || b->ndevs == MAX_DEVS || strlen(path) >= PATH_MAX_LEN)
		return NULL;
	if (!b->devs) {
		b->devs = calloc(MAX_DEVS, sizeof(*b->devs));
		if (!b->devs)
			return NULL;
	}
	memset(&b->devs[b->ndevs], 0, sizeof(b->devs[0]));
	copy(b->devs[b->ndevs].path, PATH_MAX_LEN, path);
	b->devs[b->ndevs].battery = -1;
	return &b->devs[b->ndevs++];
}

static struct bz_dev *dev_by_addr(struct bluez *b, const char *addr)
{
	const struct bz_adapter *a = adapter_used(b);
	int i;

	for (i = 0; a && i < b->ndevs; i++)
		if (on_adapter(&b->devs[i], a) && !strcasecmp(b->devs[i].addr, addr))
			return &b->devs[i];
	return NULL;
}

static void dev_remove(struct bluez *b, const char *path)
{
	struct bz_dev *d = dev_get(b, path, false);

	if (!d)
		return;
	if (b->req.ask != HAL_BT_ASK_NONE && !strcasecmp(b->req.addr, d->addr)) {
		memset(&b->req, 0, sizeof(b->req));
		b->events |= HAL_BT_EV_REQUEST;
	}
	*d = b->devs[--b->ndevs];
	b->events |= HAL_BT_EV_DEVICES;
}

static void adapter_remove(struct bluez *b, const char *path)
{
	struct bz_adapter *a = adapter_get(b, path, false);
	int i;

	if (!a)
		return;
	/* its devices go with it (bluetoothd also says so of each) */
	for (i = b->ndevs - 1; i >= 0; i--)
		if (on_adapter(&b->devs[i], a))
			dev_remove(b, b->devs[i].path);
	*a = b->adapters[--b->nadapters];
	qsort(b->adapters, (size_t)b->nadapters, sizeof(b->adapters[0]), adapter_cmp);
	b->events |= HAL_BT_EV_STATUS | HAL_BT_EV_DEVICES;
}

static bool bluez_path(const char *path)
{
	return !strncmp(path, "/org/bluez/", 11);
}

static bool bluealsa_path(const char *path)
{
	return !strncmp(path, BLUEALSA_ROOT "/", sizeof(BLUEALSA_ROOT));
}

static struct bz_pcm *pcm_get(struct bluez *b, const char *path, bool add)
{
	int i;

	for (i = 0; i < b->npcms; i++)
		if (!strcmp(b->pcms[i].path, path))
			return &b->pcms[i];
	if (!add || b->npcms == MAX_PCMS || strlen(path) >= PCM_PATH_MAX)
		return NULL;
	memset(&b->pcms[b->npcms], 0, sizeof(b->pcms[0]));
	copy(b->pcms[b->npcms].path, PCM_PATH_MAX, path);
	return &b->pcms[b->npcms++];
}

static void pcm_remove(struct bluez *b, const char *path)
{
	struct bz_pcm *p = pcm_get(b, path, false);

	if (!p)
		return;
	*p = b->pcms[--b->npcms];
	b->events |= HAL_BT_EV_AUDIO;
}

/* ---- reading properties --------------------------------------------------- */

static bool get_str(DBusMessageIter *v, char *out, size_t size)
{
	const char *s;
	int t = dbus_message_iter_get_arg_type(v);

	if (t != DBUS_TYPE_STRING && t != DBUS_TYPE_OBJECT_PATH)
		return false;
	dbus_message_iter_get_basic(v, &s);
	copy(out, size, s);
	return true;
}

static bool get_bool(DBusMessageIter *v, bool *out)
{
	dbus_bool_t x;

	if (dbus_message_iter_get_arg_type(v) != DBUS_TYPE_BOOLEAN)
		return false;
	dbus_message_iter_get_basic(v, &x);
	*out = x;
	return true;
}

static bool get_int(DBusMessageIter *v, long *out)
{
	union { uint8_t y; int16_t n; uint16_t q; int32_t i; uint32_t u; } x;

	switch (dbus_message_iter_get_arg_type(v)) {
	case DBUS_TYPE_BYTE:   dbus_message_iter_get_basic(v, &x.y); *out = x.y; return true;
	case DBUS_TYPE_INT16:  dbus_message_iter_get_basic(v, &x.n); *out = x.n; return true;
	case DBUS_TYPE_UINT16: dbus_message_iter_get_basic(v, &x.q); *out = x.q; return true;
	case DBUS_TYPE_INT32:  dbus_message_iter_get_basic(v, &x.i); *out = x.i; return true;
	case DBUS_TYPE_UINT32: dbus_message_iter_get_basic(v, &x.u); *out = x.u; return true;
	default: return false;
	}
}

/* An array of strings has the A2DP sink's UUID */
static bool has_a2dp_sink(DBusMessageIter *v)
{
	DBusMessageIter a;
	const char *s;

	if (dbus_message_iter_get_arg_type(v) != DBUS_TYPE_ARRAY)
		return false;
	for (dbus_message_iter_recurse(v, &a); dbus_message_iter_get_arg_type(&a) == DBUS_TYPE_STRING;
	     dbus_message_iter_next(&a)) {
		dbus_message_iter_get_basic(&a, &s);
		if (!strcasecmp(s, UUID_A2DP_SINK))
			return true;
	}
	return false;
}

static void adapter_prop(struct bluez *b, struct bz_adapter *a, const char *key, DBusMessageIter *v)
{
	if (!strcmp(key, "Address"))
		get_str(v, a->addr, sizeof(a->addr));
	else if (!strcmp(key, "Alias"))
		get_str(v, a->alias, sizeof(a->alias));
	else if (!strcmp(key, "Powered"))
		get_bool(v, &a->powered);
	else if (!strcmp(key, "Discovering"))
		get_bool(v, &a->discovering);
	else
		return;
	b->events |= HAL_BT_EV_STATUS;
}

static void dev_prop(struct bluez *b, struct bz_dev *d, const char *key, DBusMessageIter *v)
{
	long n;

	if (!strcmp(key, "Address")) {
		get_str(v, d->addr, sizeof(d->addr));
	} else if (!strcmp(key, "Alias")) {
		get_str(v, d->alias, sizeof(d->alias));
	} else if (!strcmp(key, "Name")) {
		d->has_name = dbus_message_iter_get_arg_type(v) == DBUS_TYPE_STRING;
	} else if (!strcmp(key, "Icon")) {
		get_str(v, d->icon, sizeof(d->icon));
	} else if (!strcmp(key, "Class")) {
		if (get_int(v, &n))
			d->cls = (uint32_t)n;
	} else if (!strcmp(key, "Appearance")) {
		if (get_int(v, &n))
			d->appearance = (uint16_t)n;
	} else if (!strcmp(key, "Paired")) {
		get_bool(v, &d->paired);
	} else if (!strcmp(key, "Trusted")) {
		get_bool(v, &d->trusted);
	} else if (!strcmp(key, "Connected")) {
		get_bool(v, &d->connected);
	} else if (!strcmp(key, "RSSI")) {
		d->has_rssi = get_int(v, &n);
		d->rssi = d->has_rssi ? (int)n : 0;
	} else if (!strcmp(key, "UUIDs")) {
		d->audio = has_a2dp_sink(v);
	} else {
		return;
	}
	b->events |= HAL_BT_EV_DEVICES;
}

static void pcm_prop(struct bluez *b, struct bz_pcm *p, const char *key, DBusMessageIter *v)
{
	long n;

	if (!strcmp(key, "Device"))
		get_str(v, p->device, sizeof(p->device));
	else if (!strcmp(key, "Transport"))
		get_str(v, p->transport, sizeof(p->transport));
	else if (!strcmp(key, "Format") && get_int(v, &n))
		p->format = (unsigned)n;
	else if (!strcmp(key, "Channels") && get_int(v, &n))
		p->channels = (int)n;
	else if (!strcmp(key, "Sampling") && get_int(v, &n))
		p->rate = (int)n;
	else
		return;
	b->events |= HAL_BT_EV_AUDIO;
}

static void dev_unset(struct bluez *b, struct bz_dev *d, const char *key)
{
	if (!strcmp(key, "RSSI")) {
		d->has_rssi = false;
		d->rssi = 0;
	} else if (!strcmp(key, "Name")) {
		d->has_name = false;
	} else if (!strcmp(key, "Icon")) {
		d->icon[0] = '\0';
	} else {
		return;
	}
	b->events |= HAL_BT_EV_DEVICES;
}

/* The properties of one interface of path: dict is at its a{sv} */
static void apply_props(struct bluez *b, const char *path, const char *iface, DBusMessageIter *dict)
{
	struct bz_adapter *a = NULL;
	struct bz_dev *d = NULL;
	struct bz_pcm *p = NULL;
	DBusMessageIter arr, e, v;
	const char *key;
	long n;

	if (bluealsa_path(path) && !strcmp(iface, BLUEALSA_PCM_IF))
		p = pcm_get(b, path, true);
	else if (bluez_path(path) && !strcmp(iface, ADAPTER_IF))
		a = adapter_get(b, path, true);
	else if (bluez_path(path) && (!strcmp(iface, DEVICE_IF) || !strcmp(iface, BATTERY_IF)))
		d = dev_get(b, path, true);
	if ((!a && !d && !p) || dbus_message_iter_get_arg_type(dict) != DBUS_TYPE_ARRAY)
		return;
	for (dbus_message_iter_recurse(dict, &arr); dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY;
	     dbus_message_iter_next(&arr)) {
		dbus_message_iter_recurse(&arr, &e);
		if (dbus_message_iter_get_arg_type(&e) != DBUS_TYPE_STRING)
			continue;
		dbus_message_iter_get_basic(&e, &key);
		dbus_message_iter_next(&e);
		if (dbus_message_iter_get_arg_type(&e) != DBUS_TYPE_VARIANT)
			continue;
		dbus_message_iter_recurse(&e, &v);
		if (p)
			pcm_prop(b, p, key, &v);
		else if (a)
			adapter_prop(b, a, key, &v);
		else if (!strcmp(iface, DEVICE_IF))
			dev_prop(b, d, key, &v);
		else if (!strcmp(key, "Percentage") && get_int(&v, &n)) {
			d->battery = (int)n;
			b->events |= HAL_BT_EV_DEVICES;
		}
	}
}

/* An object's a{sa{sv}}: its interfaces with their properties */
static void apply_object(struct bluez *b, const char *path, DBusMessageIter *ifaces)
{
	DBusMessageIter arr, e;
	const char *iface;

	if (dbus_message_iter_get_arg_type(ifaces) != DBUS_TYPE_ARRAY)
		return;
	for (dbus_message_iter_recurse(ifaces, &arr); dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY;
	     dbus_message_iter_next(&arr)) {
		dbus_message_iter_recurse(&arr, &e);
		if (dbus_message_iter_get_arg_type(&e) != DBUS_TYPE_STRING)
			continue;
		dbus_message_iter_get_basic(&e, &iface);
		dbus_message_iter_next(&e);
		apply_props(b, path, iface, &e);
	}
}

static void remove_ifaces(struct bluez *b, const char *path, DBusMessageIter *list)
{
	DBusMessageIter a;
	const char *iface;
	struct bz_dev *d;

	if (dbus_message_iter_get_arg_type(list) != DBUS_TYPE_ARRAY)
		return;
	for (dbus_message_iter_recurse(list, &a); dbus_message_iter_get_arg_type(&a) == DBUS_TYPE_STRING;
	     dbus_message_iter_next(&a)) {
		dbus_message_iter_get_basic(&a, &iface);
		if (!strcmp(iface, DEVICE_IF)) {
			dev_remove(b, path);
		} else if (!strcmp(iface, ADAPTER_IF)) {
			adapter_remove(b, path);
		} else if (!strcmp(iface, BATTERY_IF) && (d = dev_get(b, path, false))) {
			d->battery = -1;
			b->events |= HAL_BT_EV_DEVICES;
		} else if (!strcmp(iface, BLUEALSA_PCM_IF)) {
			pcm_remove(b, path);
		}
	}
}

uint32_t bluez_model_feed(struct bluez *b, DBusMessage *m)
{
	DBusMessageIter it, arr, e;
	const char *path, *iface, *key;
	uint32_t before = b->events, ev;

	b->events = 0;
	if (!dbus_message_iter_init(m, &it))
		goto out;
	if (dbus_message_get_type(m) == DBUS_MESSAGE_TYPE_METHOD_RETURN) {
		/* GetManagedObjects: a{oa{sa{sv}}} */
		if (dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY)
			goto out;
		for (dbus_message_iter_recurse(&it, &arr);
		     dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&arr)) {
			dbus_message_iter_recurse(&arr, &e);
			if (dbus_message_iter_get_arg_type(&e) != DBUS_TYPE_OBJECT_PATH)
				continue;
			dbus_message_iter_get_basic(&e, &path);
			dbus_message_iter_next(&e);
			apply_object(b, path, &e);
		}
	} else if (dbus_message_is_signal(m, OBJMGR_IF, "InterfacesAdded") ||
		   dbus_message_is_signal(m, OBJMGR_IF, "InterfacesRemoved")) {
		if (dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_OBJECT_PATH)
			goto out;
		dbus_message_iter_get_basic(&it, &path);
		dbus_message_iter_next(&it);
		if (!bluez_path(path) && !bluealsa_path(path))
			goto out;
		if (dbus_message_is_signal(m, OBJMGR_IF, "InterfacesAdded"))
			apply_object(b, path, &it);
		else
			remove_ifaces(b, path, &it);
	} else if (dbus_message_is_signal(m, PROPS_IF, "PropertiesChanged")) {
		path = dbus_message_get_path(m);
		if (!path || (!bluez_path(path) && !bluealsa_path(path)) ||
		    dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING)
			goto out;
		dbus_message_iter_get_basic(&it, &iface);
		/* only what is known already: a removed object is not made again */
		if (!(!strcmp(iface, ADAPTER_IF) ? (void *)adapter_get(b, path, false) :
		      !strcmp(iface, DEVICE_IF) || !strcmp(iface, BATTERY_IF) ? (void *)dev_get(b, path, false) :
		      !strcmp(iface, BLUEALSA_PCM_IF) ? (void *)pcm_get(b, path, false) : NULL))
			goto out;
		dbus_message_iter_next(&it);
		apply_props(b, path, iface, &it);
		dbus_message_iter_next(&it);
		if (!strcmp(iface, DEVICE_IF) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
			struct bz_dev *d = dev_get(b, path, false);

			for (dbus_message_iter_recurse(&it, &arr);
			     dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRING; dbus_message_iter_next(&arr)) {
				dbus_message_iter_get_basic(&arr, &key);
				dev_unset(b, d, key);
			}
		}
	}
out:
	ev = b->events;
	b->events = before | ev;
	return ev;
}

struct bluez *bluez_model_new(void)
{
	return calloc(1, sizeof(struct bluez));
}

void bluez_model_free(struct bluez *b)
{
	if (!b)
		return;
	if (b->confirm)
		dbus_message_unref(b->confirm);
	free(b->devs);
	free(b);
}

/* ---- what a device is, why a call failed -------------------------------- */

enum hal_bt_kind bluez_kind(const char *icon, uint32_t cls, uint16_t appearance, bool audio)
{
	static const struct { const char *icon; enum hal_bt_kind kind; } icons[] = {
		{ "input-gaming", HAL_BT_GAMEPAD }, { "input-keyboard", HAL_BT_KEYBOARD },
		{ "input-mouse", HAL_BT_MOUSE }, { "input-tablet", HAL_BT_MOUSE },
		{ "audio-headset", HAL_BT_HEADPHONES }, { "audio-headphones", HAL_BT_HEADPHONES },
		{ "audio-card", HAL_BT_SPEAKER }, { "phone", HAL_BT_PHONE },
		{ "computer", HAL_BT_COMPUTER },
	};
	unsigned i, major = cls >> 8 & 0x1f, minor = cls >> 2 & 0x3f;

	for (i = 0; icon && i < sizeof(icons) / sizeof(icons[0]); i++)
		if (!strcmp(icon, icons[i].icon))
			return icons[i].kind;
	/* the LE appearance: category 0x0f is HID (keyboard 1, mouse 2,
	 * joystick 3, gamepad 4) */
	if (appearance >> 6 == 0x0f) {
		switch (appearance & 0x3f) {
		case 1: return HAL_BT_KEYBOARD;
		case 2: return HAL_BT_MOUSE;
		case 3: case 4: return HAL_BT_GAMEPAD;
		}
	}
	/* the class of device: major 5 is a peripheral, its minor's top bits
	 * keyboard (0x10) and pointing (0x20), the low ones a joystick (1) or
	 * a gamepad (2) */
	if (major == 5) {
		if ((minor & 0x0f) == 1 || (minor & 0x0f) == 2)
			return HAL_BT_GAMEPAD;
		if (minor & 0x10)
			return HAL_BT_KEYBOARD;
		if (minor & 0x20)
			return HAL_BT_MOUSE;
	}
	if (major == 4 || audio)
		return HAL_BT_HEADPHONES;
	if (major == 2)
		return HAL_BT_PHONE;
	if (major == 1)
		return HAL_BT_COMPUTER;
	return HAL_BT_OTHER;
}

enum hal_bt_error bluez_error(const char *name, const char *message)
{
	static const char *const refused[] = {
		"org.bluez.Error.AuthenticationFailed", "org.bluez.Error.AuthenticationRejected",
		"org.bluez.Error.AuthenticationCanceled", "org.bluez.Error.Rejected",
		"org.bluez.Error.Canceled",
	};
	static const char *const no_answer[] = {
		"org.bluez.Error.AuthenticationTimeout", "org.bluez.Error.ConnectionAttemptFailed",
		"org.freedesktop.DBus.Error.NoReply", "org.bluez.Error.NotReady",
	};
	unsigned i;

	if (!name || !strcmp(name, "org.bluez.Error.AlreadyExists") ||
	    !strcmp(name, "org.bluez.Error.AlreadyConnected"))
		return HAL_BT_ERR_NONE;
	for (i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
		if (!strcmp(name, refused[i]))
			return HAL_BT_ERR_REFUSED;
	for (i = 0; i < sizeof(no_answer) / sizeof(no_answer[0]); i++)
		if (!strcmp(name, no_answer[i]))
			return HAL_BT_ERR_NO_ANSWER;
	/* org.bluez.Error.Failed says what in its message: the page timeout of
	 * a classic device that is off or away, an LE one that never answered */
	if (message && (strstr(message, "page-timeout") || strstr(message, "Page Timeout") ||
			strstr(message, "abort-by-local") || strstr(message, "Host is down") ||
			strstr(message, "timeout") || strstr(message, "Timeout")))
		return HAL_BT_ERR_NO_ANSWER;
	return HAL_BT_ERR_FAILED;
}

/* ---- the list ------------------------------------------------------------- */

static bool listed(const struct bz_dev *d)
{
	return d->paired || d->busy != HAL_BT_IDLE || (d->has_rssi && d->has_name);
}

static int dev_cmp(const void *pa, const void *pb)
{
	const struct bz_dev *a = *(const struct bz_dev *const *)pa, *b = *(const struct bz_dev *const *)pb;

	if (a->paired != b->paired)
		return a->paired ? -1 : 1;
	if (a->paired && a->connected != b->connected)
		return a->connected ? -1 : 1;
	/* by name, also the ones heard: their signal changes every second,
	 * the list would never keep still */
	return strcasecmp(a->alias, b->alias);
}

static int bz_devices(void *h, struct hal_bt_dev *out, int max)
{
	struct bluez *b = h;
	const struct bz_adapter *a = adapter_used(b);
	const struct bz_dev *list[MAX_DEVS];
	int i, n = 0;

	for (i = 0; a && i < b->ndevs; i++)
		if (on_adapter(&b->devs[i], a) && listed(&b->devs[i]))
			list[n++] = &b->devs[i];
	qsort(list, (size_t)n, sizeof(list[0]), dev_cmp);
	n = MIN(n, max);
	for (i = 0; i < n; i++) {
		const struct bz_dev *d = list[i];

		memset(&out[i], 0, sizeof(out[i]));
		copy(out[i].addr, sizeof(out[i].addr), d->addr);
		copy(out[i].name, sizeof(out[i].name), d->alias[0] ? d->alias : d->addr);
		out[i].kind = bluez_kind(d->icon, d->cls, d->appearance, d->audio);
		out[i].paired = d->paired;
		out[i].connected = d->connected;
		out[i].audio = d->audio;
		out[i].busy = d->busy;
		out[i].rssi = d->has_rssi ? d->rssi : 0;
		out[i].battery = d->battery;
	}
	return n;
}

static bool read_line(const char *path, char *out, size_t size)
{
	FILE *f = fopen(path, "r");
	size_t n;

	out[0] = '\0';
	if (!f)
		return false;
	if (!fgets(out, (int)size, f))
		out[0] = '\0';
	fclose(f);
	n = strlen(out);
	while (n && (out[n - 1] == '\n' || out[n - 1] == ' '))
		out[--n] = '\0';
	return n > 0;
}

void bluez_adapter_model(const char *sysfs, const char *path, char *out, size_t size)
{
	const char *hci = strrchr(path, '/');
	char p[PATH_MAX_LEN + 96], maker[64], product[64];

	out[0] = '\0';
	hci = hci ? hci + 1 : path;
	if (strncmp(hci, "hci", 3))
		return;
	snprintf(p, sizeof(p), "%s/class/bluetooth/%s/device/../manufacturer", sysfs, hci);
	read_line(p, maker, sizeof(maker));
	snprintf(p, sizeof(p), "%s/class/bluetooth/%s/device/../product", sysfs, hci);
	if (read_line(p, product, sizeof(product))) {
		if (maker[0] && strncasecmp(product, maker, strlen(maker)))
			snprintf(out, size, "%s %s", maker, product);
		else
			snprintf(out, size, "%s", product);
		return;
	}
	snprintf(p, sizeof(p), "%s/class/bluetooth/%s/device/../idVendor", sysfs, hci);
	if (!read_line(p, maker, sizeof(maker)))
		return;
	snprintf(p, sizeof(p), "%s/class/bluetooth/%s/device/../idProduct", sysfs, hci);
	read_line(p, product, sizeof(product));
	snprintf(out, size, "USB %s:%s", maker, product);
}

static int bz_status(void *h, struct hal_bt_status *st)
{
	struct bluez *b = h;
	const struct bz_adapter *a = adapter_used(b);

	memset(st, 0, sizeof(*st));
	if (!a)
		return 0;
	st->adapter = true;
	st->powered = a->powered;
	st->discovering = a->discovering;
	copy(st->name, sizeof(st->name), a->alias);
	copy(st->addr, sizeof(st->addr), a->addr);
	bluez_adapter_model("/sys", a->path, st->model, sizeof(st->model));
	return 0;
}

/* ---- calls ---------------------------------------------------------------- */

static void push_result(struct bluez *b, const char *addr, bool pairing, enum hal_bt_error err)
{
	struct hal_bt_result *r;

	if (b->nresults == MAX_RESULTS)
		memmove(b->results, b->results + 1, sizeof(b->results[0]) * --b->nresults);
	r = &b->results[b->nresults++];
	copy(r->addr, sizeof(r->addr), addr);
	r->pairing = pairing;
	r->error = err;
	b->events |= HAL_BT_EV_DONE;
}

static void clear_request(struct bluez *b, const char *addr)
{
	if (b->req.ask == HAL_BT_ASK_NONE || (addr && strcasecmp(b->req.addr, addr)))
		return;
	if (b->confirm) {
		dbus_message_unref(b->confirm);
		b->confirm = NULL;
	}
	memset(&b->req, 0, sizeof(b->req));
	b->events |= HAL_BT_EV_REQUEST;
}

static void flush(struct bluez *b)
{
	if (b->conn)
		dbus_connection_flush(b->conn);
}

static void on_reply(DBusPendingCall *pc, void *ud);

/* Sends m (taken); kind says what its reply ends */
static int call(struct bluez *b, DBusMessage *m, enum op_kind kind, const char *path)
{
	DBusPendingCall *pc = NULL;
	struct op *o;

	if (!m)
		return -1;
	o = calloc(1, sizeof(*o));
	if (!o || !dbus_connection_send_with_reply(b->conn, m, &pc, DBUS_TIMEOUT_INFINITE) || !pc) {
		free(o);
		dbus_message_unref(m);
		return -1;
	}
	dbus_message_unref(m);
	o->b = b;
	o->kind = kind;
	copy(o->path, sizeof(o->path), path);
	if (!dbus_pending_call_set_notify(pc, on_reply, o, free)) {
		free(o);
		dbus_pending_call_cancel(pc);
		dbus_pending_call_unref(pc);
		return -1;
	}
	dbus_pending_call_unref(pc);
	flush(b);
	return 0;
}

static DBusMessage *method(const char *path, const char *iface, const char *name)
{
	return dbus_message_new_method_call(BLUEZ, path, iface, name);
}

/* Properties.Set of a boolean */
static int set_bool(struct bluez *b, const char *path, const char *iface, const char *prop, bool on)
{
	DBusMessage *m = method(path, PROPS_IF, "Set");
	DBusMessageIter it, v;
	dbus_bool_t x = on;

	if (!m)
		return -1;
	dbus_message_iter_init_append(m, &it);
	if (!dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &iface) ||
	    !dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &prop) ||
	    !dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, DBUS_TYPE_BOOLEAN_AS_STRING, &v) ||
	    !dbus_message_iter_append_basic(&v, DBUS_TYPE_BOOLEAN, &x) ||
	    !dbus_message_iter_close_container(&it, &v)) {
		dbus_message_unref(m);
		return -1;
	}
	return call(b, m, OP_IGNORE, path);
}

static void on_reply(DBusPendingCall *pc, void *ud)
{
	struct op *o = ud;
	struct bluez *b = o->b;
	DBusMessage *r = dbus_pending_call_steal_reply(pc);
	const char *name = NULL, *msg = NULL;
	enum hal_bt_error err;
	struct bz_dev *d = dev_get(b, o->path, false);
	char addr[HAL_BT_ADDR_MAX + 1] = "";

	if (r && dbus_message_get_type(r) == DBUS_MESSAGE_TYPE_ERROR) {
		name = dbus_message_get_error_name(r);
		if (!dbus_message_get_args(r, NULL, DBUS_TYPE_STRING, &msg, DBUS_TYPE_INVALID))
			msg = NULL;
	}
	err = r ? bluez_error(name, msg) : HAL_BT_ERR_FAILED;
	if (d)
		copy(addr, sizeof(addr), d->addr);
	if (name && o->kind != OP_IGNORE && o->kind != OP_PCMS)
		LOGI(TAG, "%s %s: %s%s%s", o->kind == OP_PAIR ? "pair" : o->kind == OP_DISCONNECT ? "disconnect" :
		     "connect", addr, name, msg ? ": " : "", msg ? msg : "");
	switch (o->kind) {
	case OP_PAIR:
		clear_request(b, addr);
		if (d && err == HAL_BT_ERR_NONE) {
			/* it may come back by itself from now on, then connected */
			set_bool(b, d->path, DEVICE_IF, "Trusted", true);
			d->busy = call(b, method(d->path, DEVICE_IF, "Connect"), OP_CONNECT_AFTER_PAIR,
				       d->path) == 0 ? HAL_BT_CONNECTING : HAL_BT_IDLE;
		} else if (d) {
			d->busy = HAL_BT_IDLE;
		}
		push_result(b, addr, true, err);
		break;
	case OP_CONNECT:
	case OP_CONNECT_AFTER_PAIR:
		if (d)
			d->busy = HAL_BT_IDLE;
		/* after a pairing that was reported, only a failure is news */
		if (o->kind == OP_CONNECT || err != HAL_BT_ERR_NONE)
			push_result(b, addr, false, err);
		break;
	case OP_DISCONNECT:
		if (d)
			d->busy = HAL_BT_IDLE;
		break;
	case OP_IGNORE:
		if (name)
			LOGD(TAG, "%s: %s", o->path, name);
		break;
	case OP_PCMS:
		if (r && !name)
			bluez_model_feed(b, r);	/* adds to b->events */
		break;
	}
	if (o->kind != OP_IGNORE && o->kind != OP_PCMS)
		b->events |= HAL_BT_EV_DEVICES;
	if (r)
		dbus_message_unref(r);
}

static int dev_call(struct bluez *b, const char *addr, const char *name, enum op_kind kind,
		    enum hal_bt_busy busy)
{
	struct bz_dev *d = dev_by_addr(b, addr);

	if (!d || d->busy != HAL_BT_IDLE)
		return -1;
	if (call(b, method(d->path, DEVICE_IF, name), kind, d->path) < 0)
		return -1;
	d->busy = busy;
	b->events |= HAL_BT_EV_DEVICES;
	return 0;
}

static int bz_pair(void *h, const char *addr)
{
	struct bluez *b = h;
	struct bz_dev *d = dev_by_addr(b, addr);

	if (d && d->paired)	/* known already: connecting is all that is left */
		return dev_call(b, addr, "Connect", OP_CONNECT, HAL_BT_CONNECTING);
	return dev_call(b, addr, "Pair", OP_PAIR, HAL_BT_PAIRING);
}

static int bz_connect(void *h, const char *addr)
{
	return dev_call(h, addr, "Connect", OP_CONNECT, HAL_BT_CONNECTING);
}

static int bz_disconnect(void *h, const char *addr)
{
	return dev_call(h, addr, "Disconnect", OP_DISCONNECT, HAL_BT_DISCONNECTING);
}

static int bz_forget(void *h, const char *addr)
{
	struct bluez *b = h;
	const struct bz_adapter *a = adapter_used(b);
	struct bz_dev *d = dev_by_addr(b, addr);
	DBusMessage *m;
	const char *path;

	if (!a || !d)
		return -1;
	m = method(a->path, ADAPTER_IF, "RemoveDevice");
	path = d->path;
	if (!m || !dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID)) {
		if (m)
			dbus_message_unref(m);
		return -1;
	}
	clear_request(b, addr);
	return call(b, m, OP_IGNORE, a->path);
}

static int bz_set_powered(void *h, bool on)
{
	struct bluez *b = h;
	const struct bz_adapter *a = adapter_used(b);

	return a ? set_bool(b, a->path, ADAPTER_IF, "Powered", on) : -1;
}

static int bz_discover(void *h, bool on)
{
	struct bluez *b = h;
	const struct bz_adapter *a = adapter_used(b);

	if (!a)
		return -1;
	/* errors (already running, switched off) say nothing: the
	 * Discovering property does */
	return call(b, method(a->path, ADAPTER_IF, on ? "StartDiscovery" : "StopDiscovery"), OP_IGNORE,
		    a->path);
}

static int bz_request(void *h, struct hal_bt_request *req)
{
	*req = ((struct bluez *)h)->req;
	return 0;
}

static int bz_answer(void *h, bool yes)
{
	struct bluez *b = h;
	struct bz_dev *d;
	DBusMessage *r;

	if (b->req.ask == HAL_BT_ASK_NONE)
		return -1;
	if (b->confirm) {
		r = yes ? dbus_message_new_method_return(b->confirm)
			: dbus_message_new_error(b->confirm, REJECTED, "refused by the user");
		if (r) {
			dbus_connection_send(b->conn, r, NULL);
			dbus_message_unref(r);
		}
	} else if (!yes && (d = dev_by_addr(b, b->req.addr)) && d->busy == HAL_BT_PAIRING) {
		call(b, method(d->path, DEVICE_IF, "CancelPairing"), OP_IGNORE, d->path);
	}
	clear_request(b, NULL);
	flush(b);
	return 0;
}

static int bz_result(void *h, struct hal_bt_result *res)
{
	struct bluez *b = h;

	if (!b->nresults)
		return 0;
	*res = b->results[0];
	memmove(b->results, b->results + 1, sizeof(b->results[0]) * --b->nresults);
	return 1;
}

static void bz_accept_incoming(void *h, bool on)
{
	((struct bluez *)h)->accept_incoming = on;
}

/* bluealsa's PCMs, asked for when it is there (its own service on the bus) */
static void fetch_pcms(struct bluez *b)
{
	call(b, dbus_message_new_method_call(BLUEALSA, BLUEALSA_ROOT, OBJMGR_IF, "GetManagedObjects"), OP_PCMS,
	     BLUEALSA_ROOT);
}

static int bz_audio(void *h, struct hal_bt_audio *out)
{
	struct bluez *b = h;
	const struct bz_adapter *a = adapter_used(b);
	const struct bz_dev *d;
	int i;

	memset(out, 0, sizeof(*out));
	for (i = 0; a && i < b->npcms; i++) {
		const struct bz_pcm *p = &b->pcms[i];
		size_t n = strlen(a->path);

		/* we are the A2DP source: its PCM is the one we write to */
		if (strcmp(p->transport, BLUEALSA_A2DP_SOURCE) || p->format != BLUEALSA_S16_LE ||
		    strncmp(p->device, a->path, n) || p->device[n] != '/')
			continue;
		out->present = true;
		copy(out->path, sizeof(out->path), p->path);
		d = dev_get(b, p->device, false);
		copy(out->addr, sizeof(out->addr), d ? d->addr : "");
		out->rate = p->rate;
		out->channels = p->channels;
		break;
	}
	return 0;
}

/* ---- the agent ------------------------------------------------------------ */

static void reply(struct bluez *b, DBusMessage *m, const char *error)
{
	DBusMessage *r = error ? dbus_message_new_error(m, error, "refused") : dbus_message_new_method_return(m);

	if (r) {
		dbus_connection_send(b->conn, r, NULL);
		dbus_message_unref(r);
	}
}

static void ask(struct bluez *b, enum hal_bt_ask kind, const char *addr, const char *code, int typed)
{
	b->req.ask = kind;
	copy(b->req.addr, sizeof(b->req.addr), addr);
	copy(b->req.code, sizeof(b->req.code), code);
	b->req.typed = typed;
	b->events |= HAL_BT_EV_REQUEST;
}

static DBusHandlerResult agent_message(DBusConnection *c, DBusMessage *m, void *ud)
{
	struct bluez *b = ud;
	const char *member = dbus_message_get_member(m), *path = NULL, *pin = NULL;
	struct bz_dev *d = NULL;
	dbus_uint32_t passkey = 0;
	dbus_uint16_t entered = 0;
	char code[HAL_BT_CODE_MAX + 1];
	bool asked, allowed;

	(void)c;
	if (!dbus_message_has_interface(m, AGENT_IF) || !member)
		return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
	if (!strcmp(member, "Release") || !strcmp(member, "Cancel")) {
		if (!strcmp(member, "Cancel"))
			clear_request(b, NULL);
		reply(b, m, NULL);
		flush(b);
		return DBUS_HANDLER_RESULT_HANDLED;
	}
	dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID);
	if (path)
		d = dev_get(b, path, false);
	asked = d && d->busy == HAL_BT_PAIRING;
	allowed = d && (asked || b->accept_incoming);
	LOGI(TAG, "agent: %s for %s%s", member, d ? d->addr : "?", allowed ? "" : ", refused");
	if (!strcmp(member, "AuthorizeService")) {
		reply(b, m, d && (d->paired || d->trusted || allowed) ? NULL : REJECTED);
	} else if (!allowed) {
		reply(b, m, REJECTED);
	} else if (!strcmp(member, "RequestAuthorization")) {
		reply(b, m, NULL);	/* Just Works, and someone asked for it */
	} else if (!strcmp(member, "RequestPinCode")) {
		/* an old device: a keyboard types the PIN we show, a headset
		 * has its fixed one, almost always 0000 */
		DBusMessage *r = dbus_message_new_method_return(m);

		if (bluez_kind(d->icon, d->cls, d->appearance, d->audio) == HAL_BT_KEYBOARD) {
			uint32_t rnd = 0;

			if (getrandom(&rnd, sizeof(rnd), 0) != sizeof(rnd))
				rnd = (uint32_t)now_ms();
			snprintf(code, sizeof(code), "%06u", (unsigned)(rnd % 1000000));
			ask(b, HAL_BT_ASK_TYPE, d->addr, code, -1);
		} else {
			snprintf(code, sizeof(code), "0000");
		}
		pin = code;
		if (r && dbus_message_append_args(r, DBUS_TYPE_STRING, &pin, DBUS_TYPE_INVALID))
			dbus_connection_send(b->conn, r, NULL);
		if (r)
			dbus_message_unref(r);
	} else if (!strcmp(member, "DisplayPinCode") &&
		   dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_STRING, &pin,
					 DBUS_TYPE_INVALID)) {
		ask(b, HAL_BT_ASK_TYPE, d->addr, pin, -1);
		reply(b, m, NULL);
	} else if (!strcmp(member, "DisplayPasskey") &&
		   dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_UINT32, &passkey,
					 DBUS_TYPE_UINT16, &entered, DBUS_TYPE_INVALID)) {
		snprintf(code, sizeof(code), "%06u", (unsigned)passkey);
		ask(b, HAL_BT_ASK_TYPE, d->addr, code, entered);
		reply(b, m, NULL);
	} else if (!strcmp(member, "RequestConfirmation") &&
		   dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_UINT32, &passkey,
					 DBUS_TYPE_INVALID)) {
		if (b->confirm) {	/* one at a time: the older one is refused */
			reply(b, b->confirm, REJECTED);
			dbus_message_unref(b->confirm);
		}
		b->confirm = dbus_message_ref(m);
		snprintf(code, sizeof(code), "%06u", (unsigned)passkey);
		ask(b, HAL_BT_ASK_CONFIRM, d->addr, code, -1);
	} else {
		/* RequestPasskey: a code shown by the device to type here; the
		 * handheld has no keys for it */
		reply(b, m, REJECTED);
	}
	flush(b);
	return DBUS_HANDLER_RESULT_HANDLED;
}

static const DBusObjectPathVTable agent_vtable = { .message_function = agent_message };

/* ---- the connection ------------------------------------------------------- */

static DBusHandlerResult filter(DBusConnection *c, DBusMessage *m, void *ud)
{
	struct bluez *b = ud;
	const char *name, *old, *now;

	(void)c;
	if (dbus_message_get_type(m) != DBUS_MESSAGE_TYPE_SIGNAL)
		return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
	if (dbus_message_is_signal(m, DBUS_INTERFACE_LOCAL, "Disconnected")) {
		b->lost = true;
	} else if (dbus_message_is_signal(m, DBUS_INTERFACE_DBUS, "NameOwnerChanged")) {
		if (!dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &old,
					   DBUS_TYPE_STRING, &now, DBUS_TYPE_INVALID))
			return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
		if (!strcmp(name, BLUEZ) && !now[0]) {
			b->lost = true;
		} else if (!strcmp(name, BLUEALSA)) {
			/* gone: its PCMs with it; back: read them again */
			if (b->npcms)
				b->events |= HAL_BT_EV_AUDIO;
			b->npcms = 0;
			if (now[0])
				fetch_pcms(b);
		}
	} else {
		bluez_model_feed(b, m);	/* adds to b->events */
	}
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static void dispatch(struct bluez *b)
{
	while (dbus_connection_dispatch(b->conn) == DBUS_DISPATCH_DATA_REMAINS)
		;
}

/* A blocking call at open: the reply, NULL on an error (logged) */
static DBusMessage *call_wait(struct bluez *b, DBusMessage *m)
{
	DBusError err;
	DBusMessage *r;

	if (!m)
		return NULL;
	dbus_error_init(&err);
	r = dbus_connection_send_with_reply_and_block(b->conn, m, OPEN_CALL_MS, &err);
	if (!r)
		LOGW(TAG, "%s: %s", dbus_message_get_member(m), err.message ? err.message : "no reply");
	dbus_error_free(&err);
	dbus_message_unref(m);
	return r;
}

static bool bus_socket(void)
{
	struct stat st;

	return getenv("DBUS_SYSTEM_BUS_ADDRESS") || stat("/run/dbus/system_bus_socket", &st) == 0 ||
	       stat("/var/run/dbus/system_bus_socket", &st) == 0;
}

static void register_agent(struct bluez *b)
{
	const char *path = AGENT_PATH, *cap = CAPABILITY;
	DBusMessage *m, *r;

	if (!dbus_connection_register_object_path(b->conn, AGENT_PATH, &agent_vtable, b))
		return;
	m = method("/org/bluez", AGENT_MANAGER_IF, "RegisterAgent");
	if (m && !dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_STRING, &cap,
					   DBUS_TYPE_INVALID)) {
		dbus_message_unref(m);
		m = NULL;
	}
	if (!(r = call_wait(b, m)))
		return;
	dbus_message_unref(r);
	b->agent = true;
	m = method("/org/bluez", AGENT_MANAGER_IF, "RequestDefaultAgent");
	if (m && dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID) &&
	    (r = call_wait(b, m)))
		dbus_message_unref(r);
	else if (m)
		dbus_message_unref(m);
}

static void bz_close(void *h);

static void *bz_open(const void *params)
{
	const struct bt_bluez_params *p = params;
	DBusConnection *c;
	DBusError err;
	struct bluez *b;
	DBusMessage *r;

	if (!bus_socket())
		return NULL;	/* the system bus starts with an adapter */
	dbus_threads_init_default();
	dbus_error_init(&err);
	c = dbus_bus_get_private(DBUS_BUS_SYSTEM, &err);
	dbus_error_free(&err);
	if (!c)
		return NULL;
	dbus_connection_set_exit_on_disconnect(c, FALSE);
	dbus_error_init(&err);
	if (!dbus_bus_name_has_owner(c, BLUEZ, &err)) {
		dbus_error_free(&err);
		dbus_connection_close(c);
		dbus_connection_unref(c);
		return NULL;
	}
	b = bluez_model_new();
	if (!b) {
		dbus_connection_close(c);
		dbus_connection_unref(c);
		return NULL;
	}
	b->conn = c;
	dbus_bus_add_match(c, "type='signal',sender='" BLUEZ "',interface='" OBJMGR_IF "'", NULL);
	dbus_bus_add_match(c, "type='signal',sender='" BLUEZ "',interface='" PROPS_IF "',member='PropertiesChanged'",
			   NULL);
	dbus_bus_add_match(c, "type='signal',sender='" DBUS_SERVICE_DBUS "',interface='" DBUS_INTERFACE_DBUS
			      "',member='NameOwnerChanged',arg0='" BLUEZ "'", NULL);
	dbus_bus_add_match(c, "type='signal',sender='" BLUEALSA "',interface='" OBJMGR_IF "'", NULL);
	dbus_bus_add_match(c, "type='signal',sender='" BLUEALSA "',interface='" PROPS_IF "',member='PropertiesChanged'",
			   NULL);
	dbus_bus_add_match(c, "type='signal',sender='" DBUS_SERVICE_DBUS "',interface='" DBUS_INTERFACE_DBUS
			      "',member='NameOwnerChanged',arg0='" BLUEALSA "'", NULL);
	if (!dbus_connection_add_filter(c, filter, b, NULL)) {
		bz_close(b);
		return NULL;
	}
	r = call_wait(b, method("/", OBJMGR_IF, "GetManagedObjects"));
	if (!r) {
		bz_close(b);
		return NULL;
	}
	bluez_model_feed(b, r);
	dbus_message_unref(r);
	if (!p || p->agent)
		register_agent(b);
	dbus_error_init(&err);
	if (dbus_bus_name_has_owner(c, BLUEALSA, &err))
		fetch_pcms(b);
	dbus_error_free(&err);
	dispatch(b);	/* signals that came while waiting */
	b->events |= HAL_BT_EV_STATUS | HAL_BT_EV_DEVICES | HAL_BT_EV_AUDIO;
	LOGI(TAG, "bluetoothd: %d adapter(s), %d device(s)%s", b->nadapters, b->ndevs, b->agent ? ", agent" : "");
	return b;
}

static int bz_fd(void *h)
{
	int fd = -1;

	return dbus_connection_get_unix_fd(((struct bluez *)h)->conn, &fd) ? fd : -1;
}

static uint32_t bz_process(void *h)
{
	struct bluez *b = h;
	uint32_t ev;

	if (!dbus_connection_read_write(b->conn, 0))
		b->lost = true;
	dispatch(b);
	if (!dbus_connection_get_is_connected(b->conn))
		b->lost = true;
	ev = b->events;
	b->events = 0;
	return ev | (b->lost ? HAL_BT_EV_LOST : 0);
}

static void bz_close(void *h)
{
	struct bluez *b = h;
	const char *path = AGENT_PATH;
	DBusMessage *m;

	if (b->confirm) {
		reply(b, b->confirm, REJECTED);
		dbus_message_unref(b->confirm);
		b->confirm = NULL;
	}
	if (b->agent && !b->lost) {
		m = method("/org/bluez", AGENT_MANAGER_IF, "UnregisterAgent");
		if (m && dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID))
			dbus_connection_send(b->conn, m, NULL);
		if (m)
			dbus_message_unref(m);
		flush(b);
	}
	dbus_connection_remove_filter(b->conn, filter, b);
	dbus_connection_close(b->conn);
	dbus_connection_unref(b->conn);
	bluez_model_free(b);
}

const struct hal_bt_ops bt_bluez = {
	.name = "bluez",
	.open = bz_open,
	.fd = bz_fd,
	.process = bz_process,
	.status = bz_status,
	.devices = bz_devices,
	.set_powered = bz_set_powered,
	.discover = bz_discover,
	.pair = bz_pair,
	.connect = bz_connect,
	.disconnect = bz_disconnect,
	.forget = bz_forget,
	.request = bz_request,
	.answer = bz_answer,
	.result = bz_result,
	.accept_incoming = bz_accept_incoming,
	.audio = bz_audio,
	.audio_open = bluealsa_open,
	.close = bz_close,
};
