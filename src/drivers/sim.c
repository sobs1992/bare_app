#include "sim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include "core/util.h"
#ifdef CONFIG_POWER
#include "sysfs.h"
#endif

/* ---- mixer: values in memory, no jack --------------------------------- */

static struct hal_mixer_state mixer = { .volume = 60, .has_route = true };

static void *msim_open(const void *params)
{
	(void)params;
	return &mixer;
}

static int msim_fd(void *h)
{
	(void)h;
	return -1;
}

static int msim_read(void *h, struct hal_mixer_state *st)
{
	*st = *(struct hal_mixer_state *)h;
	return 0;
}

static int msim_set_volume(void *h, int percent)
{
	((struct hal_mixer_state *)h)->volume = CLAMP(percent, 0, 100);
	return 0;
}

static int msim_set_route(void *h, enum hal_audio_route route)
{
	((struct hal_mixer_state *)h)->route = route;
	return 0;
}

static void msim_close(void *h)
{
	(void)h;
}

const struct hal_mixer_ops mixer_sim = {
	.name = "mixer-sim",
	.open = msim_open,
	.fd = msim_fd,
	.read = msim_read,
	.set_volume = msim_set_volume,
	.set_route = msim_set_route,
	.close = msim_close,
};

/* ---- Wi-Fi: made-up networks, answers after a short delay -------------- */

/*
 * The networks: seven of all kinds; BARE_APP_SIM_WIFI_NETS=N (0..30) N
 * made up instead (the first one saved and joined), with
 * BARE_APP_SIM_WIFI_LONG=1 names too long for a row; with
 * BARE_APP_SIM_WIFI_CHURN=1 every scan changes the list while it is shown
 * (the signals move, a network goes and the one gone before comes back).
 * BARE_APP_SIM_WIFI_SAVED=SSID,...: those saved too.
 * BARE_APP_SIM_WIFI_DROP=SSID: that network out of range while the file
 * $BARE_APP_SIM_WIFI_DROP_FILE is there (a test's switch), the list
 * scanned again and again meanwhile (the tests of rows that show another
 * network than when a button went down: B-2's review 1).
 * BARE_APP_SIM_WIFI_STAY=SSID: churn never takes that one out of range and
 * joining it always fails (a wrong key): A on it can be pressed again and
 * again while the list moves it from row to row (its recheck).
 */
#define SIM_NETS 7	/* more than a screen holds */
#define SIM_NETS_MAX 30
#define SCAN_MS 600
#define CONNECT_MS 1200

static const struct hal_wifi_net sim_nets[SIM_NETS] = {
	{ "Home", 82, true, true },
	{ "Cafe guests", 64, false, false },
	{ "Neighbour", 41, true, false },
	{ "Printer-3F2A", 23, true, false },
	{ "Office-5G", 19, true, false },
	{ "Garage", 12, true, false },
	{ "Upstairs", 8, false, false },
};

struct wsim {
	int tfd;
	bool on;
	struct hal_wifi_status st;
	struct hal_wifi_net nets[SIM_NETS_MAX];
	int count;
	bool saved[SIM_NETS_MAX];
	bool churn;
	const char *drop, *drop_file;	/* BARE_APP_SIM_WIFI_DROP{,_FILE}, NULL none */
	const char *stay;		/* BARE_APP_SIM_WIFI_STAY, NULL none */
	int gone;		/* churn: the network out of range now, -1 none */
	unsigned scans;
	enum { IDLE, SCANNING, JOINING } pending;
	bool key_right;
	uint32_t events;
};

static void arm(struct wsim *s, int ms)
{
	struct itimerspec t = { .it_value = { ms / 1000, (ms % 1000) * 1000000L } };

	timerfd_settime(s->tfd, 0, &t, NULL);
}

static int find(const struct wsim *s, const char *ssid)
{
	int i;

	for (i = 0; i < s->count; i++)
		if (!strcmp(s->nets[i].ssid, ssid))
			return i;
	return -1;
}

static void *wsim_open(const void *params)
{
	struct wsim *s;
	const char *n = getenv("BARE_APP_SIM_WIFI_NETS");
	bool lng = getenv("BARE_APP_SIM_WIFI_LONG") && *getenv("BARE_APP_SIM_WIFI_LONG") == '1';
	int i;

	(void)params;
	if (getenv("BARE_APP_SIM_NO_WIFI"))
		return NULL;	/* no adapter: as the GO Ultra without its USB one */
	s = calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	s->tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
	if (s->tfd < 0) {
		free(s);
		return NULL;
	}
	s->on = true;
	s->gone = -1;
	s->churn = getenv("BARE_APP_SIM_WIFI_CHURN") && *getenv("BARE_APP_SIM_WIFI_CHURN") == '1';
	s->drop = getenv("BARE_APP_SIM_WIFI_DROP");
	s->drop_file = getenv("BARE_APP_SIM_WIFI_DROP_FILE");
	if (!s->drop || !*s->drop || !s->drop_file || !*s->drop_file)
		s->drop = s->drop_file = NULL;
	s->stay = getenv("BARE_APP_SIM_WIFI_STAY");
	if (s->stay && !*s->stay)
		s->stay = NULL;
	if (n) {
		s->count = CLAMP(atoi(n), 0, SIM_NETS_MAX);
		for (i = 0; i < s->count; i++) {
			struct hal_wifi_net *w = &s->nets[i];

			snprintf(w->ssid, sizeof(w->ssid), lng ? "A rather long network name %02d" :
				 "Network %02d", i + 1);
			w->signal = 95 - i * 90 / SIM_NETS_MAX;
			w->secured = i % 4 != 2;
		}
	} else {
		s->count = SIM_NETS;
		memcpy(s->nets, sim_nets, sizeof(sim_nets));
	}
	/* BARE_APP_SIM_WIFI_SAVED=SSID,SSID: saved too (the tests of forgetting) */
	if (getenv("BARE_APP_SIM_WIFI_SAVED"))
		for (i = 0; i < s->count; i++) {
			const char *l = getenv("BARE_APP_SIM_WIFI_SAVED"), *hit = strstr(l, s->nets[i].ssid);
			size_t len = strlen(s->nets[i].ssid);

			if (hit && (hit == l || hit[-1] == ',') && (hit[len] == ',' || !hit[len]))
				s->saved[i] = true;
		}
	if (s->count) {
		s->saved[0] = true;
		s->st = (struct hal_wifi_status){ HAL_WIFI_CONNECTED, "", "192.168.1.23" };
		snprintf(s->st.ssid, sizeof(s->st.ssid), "%s", s->nets[0].ssid);
	} else {
		s->st = (struct hal_wifi_status){ HAL_WIFI_DISCONNECTED, "", "" };
	}
	return s;
}

static int wsim_scan(void *h);

/* churn: the signals move, one network goes out of range, the one gone comes back */
static void churn(struct wsim *s)
{
	int i;

	s->scans++;
	for (i = 0; i < s->count; i++)
		s->nets[i].signal = CLAMP(s->nets[i].signal + ((int)((s->scans + (unsigned)i) % 5) - 2) * 7, 3, 99);
	if (s->count > 2)
		s->gone = s->gone < 0 ? 1 + (int)(s->scans % (unsigned)(s->count - 1)) : -1;
	if (s->gone >= 0 && s->stay && !strcmp(s->nets[s->gone].ssid, s->stay))
		s->gone = -1;	/* that one stays in range */
}

static int wsim_fd(void *h)
{
	return ((struct wsim *)h)->tfd;
}

static uint32_t wsim_process(void *h)
{
	struct wsim *s = h;
	uint64_t n;
	uint32_t ev;

	if (read(s->tfd, &n, sizeof(n)) != sizeof(n))
		return 0;
	if (s->pending == SCANNING) {
		s->events |= HAL_WIFI_EV_SCAN;
		if (s->churn || s->drop) {
			/* and again, as a supplicant scanning by itself */
			if (s->churn)
				churn(s);
			s->pending = IDLE;
			wsim_scan(s);
			ev = s->events;
			s->events = 0;
			return ev;
		}
	} else if (s->pending == JOINING && s->key_right) {
		int i = find(s, s->st.ssid);

		if (i < 0)
			i = 0;
		s->st.link = HAL_WIFI_CONNECTED;
		snprintf(s->st.ip, sizeof(s->st.ip), "192.168.1.%d", 20 + i % SIM_NETS_MAX);
		s->saved[i] = true;
		s->events |= HAL_WIFI_EV_STATUS;
	} else if (s->pending == JOINING) {
		s->st = (struct hal_wifi_status){ HAL_WIFI_DISCONNECTED, "", "" };
		s->events |= HAL_WIFI_EV_STATUS | HAL_WIFI_EV_WRONG_KEY;
	}
	if (s->pending == JOINING && (s->churn || s->drop)) {
		/* joined or not, the scans go on (a join took the timer) */
		s->pending = IDLE;
		wsim_scan(s);
		ev = s->events;
		s->events = 0;
		return ev;
	}
	s->pending = IDLE;
	ev = s->events;
	s->events = 0;
	return ev;
}

static int wsim_status(void *h, struct hal_wifi_status *st)
{
	struct wsim *s = h;

	*st = s->st;
	if (!s->on)
		st->link = HAL_WIFI_DOWN;
	return 0;
}

static int wsim_scan(void *h)
{
	struct wsim *s = h;

	if (s->pending != IDLE)
		return -1;
	s->pending = SCANNING;
	arm(s, SCAN_MS);
	return 0;
}

static int wsim_networks(void *h, struct hal_wifi_net *nets, int max)
{
	struct wsim *s = h;
	int i, n = 0;

	if (!s->on)
		return 0;
	for (i = 0; i < s->count && n < max; i++) {
		if (i == s->gone || (s->drop && !strcmp(s->nets[i].ssid, s->drop) && access(s->drop_file, F_OK) == 0))
			continue;
		nets[n] = s->nets[i];
		nets[n++].saved = s->saved[i];
	}
	return n;
}

static int wsim_connect(void *h, const char *ssid, const char *key)
{
	struct wsim *s = h;
	int i = find(s, ssid);

	if (i < 0 || !s->on || (key && strlen(key) < 8))
		return -1;
	s->key_right = !s->nets[i].secured || (key ? !strncmp(key, "pass", 4) : s->saved[i]);
	if (s->stay && !strcmp(ssid, s->stay))
		s->key_right = false;	/* BARE_APP_SIM_WIFI_STAY: never joins */
	s->st = (struct hal_wifi_status){ HAL_WIFI_CONNECTING, "", "" };
	snprintf(s->st.ssid, sizeof(s->st.ssid), "%s", ssid);
	s->pending = JOINING;
	arm(s, CONNECT_MS);
	return 0;
}

static int wsim_forget(void *h, const char *ssid)
{
	struct wsim *s = h;
	int i = find(s, ssid);

	if (i < 0)
		return -1;
	s->saved[i] = false;
	if (!strcmp(s->st.ssid, ssid))
		s->st = (struct hal_wifi_status){ HAL_WIFI_DISCONNECTED, "", "" };
	return 0;
}

static int wsim_set_enabled(void *h, bool on)
{
	struct wsim *s = h;
	int i;

	if (on == s->on)
		return 0;
	s->on = on;
	s->st = (struct hal_wifi_status){ HAL_WIFI_DISCONNECTED, "", "" };
	s->pending = IDLE;
	for (i = 0; on && i < s->count; i++)
		if (s->saved[i])	/* like a supplicant: back to a saved network */
			return wsim_connect(s, s->nets[i].ssid, NULL);
	return 0;
}

static void wsim_close(void *h)
{
	struct wsim *s = h;

	close(s->tfd);
	free(s);
}

const struct hal_wifi_ops wifi_sim = {
	.name = "wifi-sim",
	.open = wsim_open,
	.fd = wsim_fd,
	.process = wsim_process,
	.status = wsim_status,
	.scan = wsim_scan,
	.networks = wsim_networks,
	.connect = wsim_connect,
	.forget = wsim_forget,
	.set_enabled = wsim_set_enabled,
	.close = wsim_close,
};

/* ---- Bluetooth: made-up devices, answers after a short delay ------------ */

#ifdef CONFIG_BLUETOOTH
#define BT_SIM_DEVS 8		/* those of the table */
#define BT_SIM_MAX 30		/* with made-up ones (BARE_APP_SIM_BT_DEVS) */
#define BT_CHURN_POLLS 1	/* churn: the list changes every poll */
#define BT_FOUND_MS 700		/* discovery hears the devices nearby */
#define BT_STEP_MS 900		/* a pairing or connection step */
#define BT_TYPE_MS 350		/* a keyboard's digit */

enum bsim_how { JUST_WORKS, TYPE_CODE, CONFIRM, NO_ANSWER };

static const struct {
	const char *addr, *name;
	enum hal_bt_kind kind;
	bool audio, paired, connected;
	int battery;
	enum bsim_how how;
} bsim_devs[BT_SIM_DEVS] = {
	{ "E4:17:D8:00:00:01", "Xbox Wireless Controller", HAL_BT_GAMEPAD, false, true, true, 80, JUST_WORKS },
	{ "38:18:4C:00:00:02", "WH-1000XM4", HAL_BT_HEADPHONES, true, true, false, -1, JUST_WORKS },
	{ "34:88:5D:00:00:03", "Keyboard K380", HAL_BT_KEYBOARD, false, false, false, -1, TYPE_CODE },
	{ "E4:17:D8:00:00:04", "8BitDo Pro 2", HAL_BT_GAMEPAD, false, false, false, 60, JUST_WORKS },
	{ "B8:7B:C5:00:00:05", "Pixel 7", HAL_BT_PHONE, false, false, false, -1, CONFIRM },
	{ "C8:7B:23:00:00:06", "JBL Flip 5", HAL_BT_SPEAKER, true, false, false, -1, JUST_WORKS },
	{ "00:1A:7D:00:00:07", "Old headset", HAL_BT_HEADPHONES, true, false, false, -1, NO_ANSWER },
	{ "F0:5C:77:00:00:08", "MX Master 3", HAL_BT_MOUSE, false, false, false, 90, JUST_WORKS },
};

struct bsim {
	int tfd;
	int count;		/* of bsim_devs[] there, then made-up ones */
	bool adapter, powered, discovering, found;
	struct hal_bt_dev devs[BT_SIM_MAX];
	int busy;		/* index being paired or connected, -1 none */
	bool after_pair;	/* ...connecting once paired */
	int step;		/* digits typed (TYPE_CODE) */
	struct hal_bt_request req;
	struct hal_bt_result res;
	bool has_res;
	uint32_t events;
	bool incoming;
	/* BARE_APP_SIM_BT_DROP=ADDR: that device gone from the list while the
	 * file $BARE_APP_SIM_BT_DROP_FILE is there (a test's switch), looked
	 * at every BT_POLL_MS (B-2's review 1, 12) */
	const char *drop, *drop_file;
	bool dropped;
	/* BARE_APP_SIM_BT_CHURN=1: every BT_CHURN_POLLS polls a device goes
	 * (not BARE_APP_SIM_BT_STAY=ADDR, nor one being paired or connected)
	 * and the one gone before comes back: the list moves the devices from
	 * row to row (B-2's review 1, its recheck) */
	bool churn;
	const char *stay;
	int gone;		/* the device gone now, -1 none */
	unsigned polls;
};
#define BT_POLL_MS 200

static bool bsim_dropped(const struct bsim *s, const char *addr)
{
	return s->drop && !strcmp(addr, s->drop) && access(s->drop_file, F_OK) == 0;
}

/* How pairing device i goes (a made-up one: just works) */
static enum bsim_how bsim_how(int i)
{
	return i < BT_SIM_DEVS ? bsim_devs[i].how : JUST_WORKS;
}

/* The list changes looked at again and again (the drop's switch, churn) */
static bool bsim_polls(const struct bsim *s)
{
	return s->drop || s->churn;
}

static void bsim_churn(struct bsim *s)
{
	int i;

	if (++s->polls % BT_CHURN_POLLS || s->count < 3)
		return;
	if (s->gone >= 0) {
		s->gone = -1;	/* back */
	} else {
		i = 1 + (int)((s->polls / BT_CHURN_POLLS) % (unsigned)(s->count - 1));
		if (!(s->stay && !strcmp(s->devs[i].addr, s->stay)) && i != s->busy)
			s->gone = i;
	}
	s->events |= HAL_BT_EV_DEVICES;
}

static void bsim_arm(struct bsim *s, int ms)
{
	struct itimerspec t = { .it_value = { ms / 1000, (ms % 1000) * 1000000L } };

	timerfd_settime(s->tfd, 0, &t, NULL);
}

static int bsim_find(struct bsim *s, const char *addr)
{
	int i;

	for (i = 0; i < s->count; i++)
		if (!strcmp(s->devs[i].addr, addr))
			return i;
	return -1;
}

static void *bsim_open(const void *params)
{
	struct bsim *s;
	int i;

	(void)params;
	if (getenv("BARE_APP_SIM_NO_BT"))
		return NULL;	/* no bluetoothd: as the GO Ultra without its USB adapter */
	s = calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	s->tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
	if (s->tfd < 0) {
		free(s);
		return NULL;
	}
	s->adapter = !getenv("BARE_APP_SIM_BT_NO_ADAPTER");
	s->drop = getenv("BARE_APP_SIM_BT_DROP");
	s->drop_file = getenv("BARE_APP_SIM_BT_DROP_FILE");
	if (!s->drop || !*s->drop || !s->drop_file || !*s->drop_file)
		s->drop = s->drop_file = NULL;
	s->churn = getenv("BARE_APP_SIM_BT_CHURN") && *getenv("BARE_APP_SIM_BT_CHURN") == '1';
	s->stay = getenv("BARE_APP_SIM_BT_STAY");
	s->gone = -1;
	if (bsim_polls(s))
		bsim_arm(s, BT_POLL_MS);
	s->powered = true;
	s->busy = -1;
	/* BARE_APP_SIM_BT_DEVS=N: the first N only, past the table's made-up
	 * ones ("Device 09".., every third paired); BARE_APP_SIM_BT_LONG=1:
	 * names too long for a row */
	s->count = getenv("BARE_APP_SIM_BT_DEVS") ? CLAMP(atoi(getenv("BARE_APP_SIM_BT_DEVS")), 0, BT_SIM_MAX)
						  : BT_SIM_DEVS;
	for (i = BT_SIM_DEVS; i < BT_SIM_MAX; i++) {
		static const enum hal_bt_kind kinds[] = { HAL_BT_GAMEPAD, HAL_BT_HEADPHONES, HAL_BT_KEYBOARD,
							  HAL_BT_SPEAKER, HAL_BT_PHONE };
		struct hal_bt_dev *d = &s->devs[i];

		snprintf(d->addr, sizeof(d->addr), "02:00:00:00:00:%02X", i + 1);
		snprintf(d->name, sizeof(d->name), "Device %02d", i + 1);
		d->kind = kinds[i % 5];
		d->paired = i % 3 == 0;
		d->battery = -1;
	}
	for (i = 0; i < BT_SIM_DEVS; i++) {
		struct hal_bt_dev *d = &s->devs[i];

		snprintf(d->addr, sizeof(d->addr), "%s", bsim_devs[i].addr);
		if (getenv("BARE_APP_SIM_BT_LONG") && *getenv("BARE_APP_SIM_BT_LONG") == '1')
			snprintf(d->name, sizeof(d->name), "%s with a long name", bsim_devs[i].name);
		else
			snprintf(d->name, sizeof(d->name), "%s", bsim_devs[i].name);
		d->kind = bsim_devs[i].kind;
		d->audio = bsim_devs[i].audio;
		d->paired = bsim_devs[i].paired;
		d->connected = bsim_devs[i].connected;
		d->battery = bsim_devs[i].battery;
	}
	return s;
}

static int bsim_fd(void *h)
{
	return ((struct bsim *)h)->tfd;
}

static void bsim_done(struct bsim *s, bool pairing, enum hal_bt_error err)
{
	struct hal_bt_dev *d = &s->devs[s->busy];

	snprintf(s->res.addr, sizeof(s->res.addr), "%s", d->addr);
	s->res.pairing = pairing;
	s->res.error = err;
	s->has_res = true;
	s->events |= HAL_BT_EV_DONE | HAL_BT_EV_DEVICES;
	if (s->req.ask != HAL_BT_ASK_NONE) {
		memset(&s->req, 0, sizeof(s->req));
		s->events |= HAL_BT_EV_REQUEST;
	}
}

static void bsim_ask(struct bsim *s, enum hal_bt_ask ask, int typed)
{
	s->req.ask = ask;
	snprintf(s->req.addr, sizeof(s->req.addr), "%s", s->devs[s->busy].addr);
	snprintf(s->req.code, sizeof(s->req.code), "%s", ask == HAL_BT_ASK_TYPE ? "482915" : "731604");
	s->req.typed = typed;
	s->events |= HAL_BT_EV_REQUEST;
}

/* The next step of what is being done to s->busy */
static void bsim_step(struct bsim *s)
{
	struct hal_bt_dev *d = &s->devs[s->busy];
	int i = s->busy;

	if (d->busy == HAL_BT_PAIRING) {
		switch (bsim_how(i)) {
		case NO_ANSWER:
			d->busy = HAL_BT_IDLE;
			bsim_done(s, true, HAL_BT_ERR_NO_ANSWER);
			s->busy = -1;
			return;
		case CONFIRM:
			if (s->req.ask == HAL_BT_ASK_NONE)
				bsim_ask(s, HAL_BT_ASK_CONFIRM, -1);
			return;		/* answer() goes on */
		case TYPE_CODE:
			if (s->step < 6) {
				bsim_ask(s, HAL_BT_ASK_TYPE, s->step++);
				bsim_arm(s, BT_TYPE_MS);
				return;
			}
			break;
		case JUST_WORKS:
			break;
		}
		d->paired = true;
		bsim_done(s, true, HAL_BT_ERR_NONE);
		d->busy = HAL_BT_CONNECTING;
		s->after_pair = true;
		bsim_arm(s, BT_STEP_MS);
	} else if (d->busy == HAL_BT_CONNECTING) {
		d->busy = HAL_BT_IDLE;
		if (bsim_how(i) == NO_ANSWER) {
			bsim_done(s, false, HAL_BT_ERR_NO_ANSWER);
		} else {
			d->connected = true;
			if (!s->after_pair)
				bsim_done(s, false, HAL_BT_ERR_NONE);
			s->events |= HAL_BT_EV_DEVICES;
		}
		s->busy = -1;
	} else if (d->busy == HAL_BT_DISCONNECTING) {
		d->busy = HAL_BT_IDLE;
		d->connected = false;
		s->events |= HAL_BT_EV_DEVICES;
		s->busy = -1;
	}
}

static uint32_t bsim_process(void *h)
{
	struct bsim *s = h;
	uint64_t n;
	uint32_t ev;

	if (read(s->tfd, &n, sizeof(n)) == sizeof(n)) {
		bool waits = s->busy >= 0 && s->req.ask == HAL_BT_ASK_CONFIRM;

		if (s->busy >= 0 && !waits)
			bsim_step(s);
		else if (s->discovering && !s->found) {
			s->found = true;
			s->events |= HAL_BT_EV_DEVICES;
		}
		if (s->drop && s->dropped != bsim_dropped(s, s->drop)) {
			s->dropped = !s->dropped;
			s->events |= HAL_BT_EV_DEVICES;
		}
		if (s->churn && (s->busy < 0 || s->req.ask == HAL_BT_ASK_CONFIRM))
			bsim_churn(s);
		/* the drop's switch looked at again, unless a step comes */
		if (bsim_polls(s) && (s->busy < 0 || (s->req.ask == HAL_BT_ASK_CONFIRM)))
			bsim_arm(s, BT_POLL_MS);
	}
	ev = s->events;
	s->events = 0;
	return ev;
}

static int bsim_status(void *h, struct hal_bt_status *st)
{
	struct bsim *s = h;

	memset(st, 0, sizeof(*st));
	st->adapter = s->adapter;
	st->powered = s->adapter && s->powered;
	st->discovering = st->powered && s->discovering;
	snprintf(st->name, sizeof(st->name), "bare_app");
	snprintf(st->model, sizeof(st->model), "%s", getenv("BARE_APP_SIM_BT_MODEL") ? getenv("BARE_APP_SIM_BT_MODEL")
										 : "Simulated Bluetooth Adapter");
	snprintf(st->addr, sizeof(st->addr), "00:1A:7D:DA:71:13");
	return 0;
}

static int bsim_devices(void *h, struct hal_bt_dev *out, int max)
{
	struct bsim *s = h;
	int i, n = 0, pass;

	if (!s->adapter)
		return 0;
	/* paired (connected first), then heard: as BlueZ's driver lists */
	for (pass = 0; pass < 3; pass++)
		for (i = 0; i < s->count && n < max; i++) {
			const struct hal_bt_dev *d = &s->devs[i];
			bool heard = s->powered && s->found && (s->discovering || d->busy != HAL_BT_IDLE);

			if (bsim_dropped(s, d->addr) || i == s->gone)
				continue;
			if ((pass == 0 && d->paired && d->connected) || (pass == 1 && d->paired && !d->connected) ||
			    (pass == 2 && !d->paired && (heard || d->busy != HAL_BT_IDLE))) {
				out[n] = *d;
				out[n].rssi = d->paired ? 0 : -50 - 5 * i;
				n++;
			}
		}
	return n;
}

static int bsim_set_powered(void *h, bool on)
{
	struct bsim *s = h;
	int i;

	if (!s->adapter)
		return -1;
	s->powered = on;
	for (i = 0; !on && i < BT_SIM_MAX; i++) {
		s->devs[i].connected = false;
		s->devs[i].busy = HAL_BT_IDLE;
	}
	if (!on) {
		s->discovering = s->found = false;
		s->busy = -1;
	}
	s->events |= HAL_BT_EV_STATUS | HAL_BT_EV_DEVICES;
	return 0;
}

static int bsim_discover(void *h, bool on)
{
	struct bsim *s = h;

	if (!s->adapter || !s->powered)
		return -1;
	s->discovering = on;
	if (on && !s->found && s->busy < 0)
		bsim_arm(s, BT_FOUND_MS);
	if (!on)
		s->found = false;
	s->events |= HAL_BT_EV_STATUS | HAL_BT_EV_DEVICES;
	return 0;
}

static int bsim_start(struct bsim *s, const char *addr, enum hal_bt_busy busy)
{
	int i = bsim_find(s, addr);

	if (i < 0 || s->busy >= 0 || !s->powered || s->devs[i].busy != HAL_BT_IDLE)
		return -1;
	s->busy = i;
	s->after_pair = false;
	s->step = 0;
	s->devs[i].busy = busy;
	s->events |= HAL_BT_EV_DEVICES;
	bsim_arm(s, BT_STEP_MS);
	return 0;
}

static int bsim_pair(void *h, const char *addr)
{
	struct bsim *s = h;
	int i = bsim_find(s, addr);

	return bsim_start(s, addr, i >= 0 && s->devs[i].paired ? HAL_BT_CONNECTING : HAL_BT_PAIRING);
}

static int bsim_connect(void *h, const char *addr)
{
	return bsim_start(h, addr, HAL_BT_CONNECTING);
}

static int bsim_disconnect(void *h, const char *addr)
{
	return bsim_start(h, addr, HAL_BT_DISCONNECTING);
}

static int bsim_forget(void *h, const char *addr)
{
	struct bsim *s = h;
	int i = bsim_find(s, addr);

	if (i < 0 || s->busy == i)
		return -1;
	s->devs[i].paired = s->devs[i].connected = false;
	s->events |= HAL_BT_EV_DEVICES;
	return 0;
}

static int bsim_request(void *h, struct hal_bt_request *req)
{
	*req = ((struct bsim *)h)->req;
	return 0;
}

static int bsim_answer(void *h, bool yes)
{
	struct bsim *s = h;
	struct hal_bt_dev *d;

	if (s->req.ask == HAL_BT_ASK_NONE || s->busy < 0)
		return -1;
	d = &s->devs[s->busy];
	memset(&s->req, 0, sizeof(s->req));
	s->events |= HAL_BT_EV_REQUEST;
	if (!yes) {
		d->busy = HAL_BT_IDLE;
		bsim_done(s, true, HAL_BT_ERR_REFUSED);
		s->busy = -1;
		return 0;
	}
	/* CONFIRM: the pairing goes on */
	d->paired = true;
	bsim_done(s, true, HAL_BT_ERR_NONE);
	d->busy = HAL_BT_CONNECTING;
	s->after_pair = true;
	bsim_arm(s, BT_STEP_MS);
	return 0;
}

static int bsim_result(void *h, struct hal_bt_result *res)
{
	struct bsim *s = h;

	if (!s->has_res)
		return 0;
	*res = s->res;
	s->has_res = false;
	return 1;
}

static void bsim_accept_incoming(void *h, bool on)
{
	((struct bsim *)h)->incoming = on;
}

static void bsim_close(void *h)
{
	struct bsim *s = h;

	close(s->tfd);
	free(s);
}

const struct hal_bt_ops bt_sim = {
	.name = "bt-sim",
	.open = bsim_open,
	.fd = bsim_fd,
	.process = bsim_process,
	.status = bsim_status,
	.devices = bsim_devices,
	.set_powered = bsim_set_powered,
	.discover = bsim_discover,
	.pair = bsim_pair,
	.connect = bsim_connect,
	.disconnect = bsim_disconnect,
	.forget = bsim_forget,
	.request = bsim_request,
	.answer = bsim_answer,
	.result = bsim_result,
	.accept_incoming = bsim_accept_incoming,
	.close = bsim_close,
};
#endif

/* ---- battery: a power_supply directory of $BARE_APP_SIM_BATTERY ---------- */

#ifdef CONFIG_POWER
static struct power_sysfs_params sim_battery;

static void *psim_open(const void *params)
{
	(void)params;
	sim_battery.battery = getenv("BARE_APP_SIM_BATTERY");
	return sim_battery.battery ? power_sysfs.open(&sim_battery) : NULL;
}

static int psim_read(void *h, struct hal_power_state *st)
{
	return power_sysfs.read(h, st);
}

static void psim_close(void *h)
{
	power_sysfs.close(h);
}

const struct hal_power_ops power_sim = {
	.name = "power-sim",
	.open = psim_open,
	.read = psim_read,
	.close = psim_close,
};
#endif

/* ---- backlight: a backlight directory of $BARE_APP_SIM_BACKLIGHT ---------- */

static struct backlight_sysfs_params sim_backlight = { .min_percent = 5 };

static void *blsim_open(const void *params)
{
	(void)params;
	sim_backlight.path = getenv("BARE_APP_SIM_BACKLIGHT");
	return sim_backlight.path && *sim_backlight.path ? backlight_sysfs.open(&sim_backlight) : NULL;
}

static int blsim_get(void *h)
{
	return backlight_sysfs.get(h);
}

static int blsim_set(void *h, int percent)
{
	return backlight_sysfs.set(h, percent);
}

static int blsim_power(void *h, bool on)
{
	return backlight_sysfs.power(h, on);
}

static void blsim_close(void *h)
{
	backlight_sysfs.close(h);
}

/* the quick menu's and the settings' brightness on the PC (tests: every row
 * the GO Ultra shows) */
const struct hal_backlight_ops backlight_sim = {
	.name = "backlight-sim",
	.open = blsim_open,
	.get = blsim_get,
	.set = blsim_set,
	.power = blsim_power,
	.close = blsim_close,
};
