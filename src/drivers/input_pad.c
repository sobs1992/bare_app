/*
 * Gamepads on USB or Bluetooth: every /dev/input/eventN on those buses (its
 * sysfs id/bustype: the device's own buttons and sticks are never opened)
 * with gamepad buttons and a way to steer (a stick or a hat),
 * there at start or coming later (uevents of the input subsystem); not a
 * pad's motion sensors or touchpad (other devices of their own). Half a
 * pad too: hid-nintendo makes each Joy-Con a device of its own (the left
 * one's stick and D-pad, the right one's buttons and stick), and side by
 * side as sources in core/input two of them are one pad; and retro pads
 * without a stick (the NES, SNES and Mega Drive pads of Switch Online).
 *
 * A Joy-Con's rail: hid-nintendo gives its SL and SR as the other half's
 * triggers (the left one's BTN_TR/TR2, the right one's BTN_TL/TL2), for a
 * Joy-Con held alone, sideways. While the other half is there too the two
 * are one pad held upright, and the rail's would press the other half's
 * triggers: they are left out (the left one's L/ZL, the right one's R/ZR
 * stay). Which half: the id hid-nintendo gives (057e:2006 left, 2007
 * right; a Bluetooth name can be anything) and the stick of its own (the
 * NES pads of Switch Online say the same ids and have none).
 *
 * Laid out as the kernel's gamepad API (Documentation/input/gamepad.rst)
 * gives them: buttons by their place, the D-pad as buttons or a hat
 * (ABS_HAT0X/Y), the left stick ABS_X/Y. The right stick is ABS_RX/RY
 * (xpad, hid-playstation, hid-nintendo) or, without those, ABS_Z/RZ (HID
 * pads through hid-generic: an Xbox pad over Bluetooth, 8BitDo). Triggers:
 * ABS_Z/RZ beside an RX/RY stick, ABS_BRAKE/GAS, or plain buttons
 * (BTN_TL2/TR2); an analog one presses L2 or R2 past half way. The
 * platform's table says which of our buttons each key is.
 *
 * Each pad is a source of its own (input_report_pad()): its whole state
 * at every SYN_REPORT, read again from the device after a SYN_DROPPED.
 * Pads are grabbed (EVIOCGRAB): a game's own evdev reader would get them
 * twice, beside what bare_app passes on.
 *
 * A pad on Bluetooth is told to services/bt.c (input_pad_bt_use(): its
 * idle timeout) with its address and when it was last used: opened (it
 * has just connected), or what it reports changed (a button, the stick out
 * of its dead zone, a trigger, the D-pad; the stick's jitter inside the
 * dead zone, and the same state again, are no use). A Joy-Con used is its
 * pair's use too: two halves are one pad, the one hand that rests is not
 * left out. The address: the HID device's HID_UNIQ (bluez gives it the
 * peer's, through uhid too) or the input device's uniq (hidp and
 * hid-nintendo set it), in either case.
 */
#include "input_pad.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "core/log.h"
#include "core/mainloop.h"
#include "core/uevent.h"
#include "core/util.h"

#define TAG "pad"
#define MAX_NODES 64
#define RETRY_MS 100		/* mdev creates the node shortly after the uevent */
#define RETRIES 10
#define DEADZONE 0.12f		/* round, of the stick's reach */
#define TRIGGER_PRESS 0.5f	/* of an analog trigger's travel */
#define TRIGGER_RELEASE 0.3f
#define USE_STEP_MS 1000	/* a use told at most this often */

const struct evdev_key_map pad_keys_default[] = {
	{ BTN_DPAD_UP, GP_UP }, { BTN_DPAD_DOWN, GP_DOWN },
	{ BTN_DPAD_LEFT, GP_LEFT }, { BTN_DPAD_RIGHT, GP_RIGHT },
	{ BTN_EAST, GP_A }, { BTN_SOUTH, GP_B }, { BTN_NORTH, GP_X }, { BTN_WEST, GP_Y },
	{ BTN_TL, GP_L1 }, { BTN_TR, GP_R1 }, { BTN_TL2, GP_L2 }, { BTN_TR2, GP_R2 },
	{ BTN_SELECT, GP_SELECT }, { BTN_START, GP_START }, { BTN_MODE, GP_MENU },
	{ 0 }
};

/* What an axis of the device is to us */
enum role { R_LX, R_LY, R_RX, R_RY, R_HAT_X, R_HAT_Y, R_L2, R_R2, R_ROLES };

/* A Joy-Con: half of a pad */
enum half { HALF_NONE, HALF_LEFT, HALF_RIGHT };
#define NINTENDO 0x057e
#define JOYCON_L 0x2006
#define JOYCON_R 0x2007

struct pads;

struct pad {
	struct pads *p;
	bool on;		/* a pad in the slot */
	int fd;			/* its device; -1: none (the tests') */
	int node;
	enum half half;
	struct {
		bool has;	/* the device has it (ABS_X is code 0) */
		uint16_t code;
		int min, max, value;
	} axis[R_ROLES];
	uint32_t keys;		/* GP_BIT() of the keys held */
	uint32_t rail;		/* ...of a Joy-Con's rail (SL, SR) held */
	bool l2, r2;		/* an analog trigger held */
	bool dropped;		/* SYN_DROPPED: read it all again */
	/* its use (input_pad_bt_use()) */
	bool bt;		/* on Bluetooth */
	char addr[HAL_BT_ADDR_MAX + 1];	/* "" not known */
	uint64_t used;		/* the last use told */
	bool reported;		/* what it holds is in: */
	uint32_t last_buttons;
	float last_axes[GP_AXIS_COUNT];
};

struct pads {
	struct mainloop *ml;
	const struct evdev_key_map *keys;
	struct pad pad[INPUT_PADS];
	struct uevent_mon *mon;
	struct ml_timer *retry;
	int retries;
};

/* The pads on Bluetooth, by slot: the control thread reads them */
static struct {
	pthread_mutex_t lock;
	bool on[INPUT_PADS];
	struct pad_use use[INPUT_PADS];
} uses = { .lock = PTHREAD_MUTEX_INITIALIZER };

static bool has_bit(const uint8_t *bits, unsigned n)
{
	return bits[n / 8] >> (n % 8) & 1;
}

void pad_stick(int x, int xmin, int xmax, int y, int ymin, int ymax, float *ox, float *oy)
{
	float fx = xmax > xmin ? 2.0f * (float)(x - xmin) / (float)(xmax - xmin) - 1 : 0;
	float fy = ymax > ymin ? 2.0f * (float)(y - ymin) / (float)(ymax - ymin) - 1 : 0;
	float r = hypotf(fx, fy), k;

	if (r <= DEADZONE) {
		*ox = *oy = 0;
		return;
	}
	/* from the dead zone's edge to the reach, the reach at most */
	k = MIN((r - DEADZONE) / (1 - DEADZONE), 1.0f) / r;
	*ox = fx * k;
	*oy = fy * k;
}

static float travel(const struct pad *d, enum role r)
{
	int span = d->axis[r].max - d->axis[r].min;

	return span > 0 ? (float)(d->axis[r].value - d->axis[r].min) / (float)span : 0;
}

/* An analog trigger: pressed past TRIGGER_PRESS, let go under TRIGGER_RELEASE */
static bool trigger(const struct pad *d, enum role r, bool was)
{
	float t = travel(d, r);

	return d->axis[r].has && (was ? t >= TRIGGER_RELEASE : t > TRIGGER_PRESS);
}

/* The rail's SL or SR of a Joy-Con */
static bool rail_key(const struct pad *d, unsigned code)
{
	switch (d->half) {
	case HALF_LEFT:
		return code == BTN_TR || code == BTN_TR2;
	case HALF_RIGHT:
		return code == BTN_TL || code == BTN_TL2;
	default:
		return false;
	}
}

/* A Joy-Con with the other half there: one pad, upright */
static bool paired(const struct pad *d)
{
	for (int i = 0; i < INPUT_PADS; i++) {
		const struct pad *o = &d->p->pad[i];

		if (o != d && o->on && o->half != HALF_NONE && o->half != d->half)
			return true;
	}
	return false;
}

static uint64_t (*use_clock)(void) = now_ms;

/* Its slot in the table: in (a pad on Bluetooth opened: a use) or out */
static void use_set(struct pad *d, bool on)
{
	int slot = (int)(d - d->p->pad);

	d->used = use_clock();
	pthread_mutex_lock(&uses.lock);
	uses.on[slot] = on && d->bt;
	memcpy(uses.use[slot].addr, d->addr, sizeof(uses.use[slot].addr));
	uses.use[slot].used_ms = d->used;
	pthread_mutex_unlock(&uses.lock);
}

static unsigned use_step = USE_STEP_MS;

static void stamp(struct pad *d, uint64_t now)
{
	if (!d->bt || now - d->used < use_step)
		return;
	d->used = now;
	pthread_mutex_lock(&uses.lock);
	uses.use[d - d->p->pad].used_ms = now;
	pthread_mutex_unlock(&uses.lock);
}

/* What it holds changed: a use of it, and of its pair's other half */
static void note_use(struct pad *d)
{
	uint64_t now = use_clock();

	stamp(d, now);
	if (d->half == HALF_NONE || !paired(d))
		return;
	for (int i = 0; i < INPUT_PADS; i++) {
		struct pad *o = &d->p->pad[i];

		if (o != d && o->on && o->half != HALF_NONE && o->half != d->half)
			stamp(o, now);
	}
}

int input_pad_bt_use(struct pad_use *out, int max)
{
	int n = 0;

	pthread_mutex_lock(&uses.lock);
	for (int i = 0; i < INPUT_PADS && n < max; i++)
		if (uses.on[i])
			out[n++] = uses.use[i];
	pthread_mutex_unlock(&uses.lock);
	return n;
}

static void report(struct pad *d)
{
	float axes[GP_AXIS_COUNT] = { 0 };
	uint32_t buttons = d->keys | (d->half != HALF_NONE && paired(d) ? 0 : d->rail);
	int hx = d->axis[R_HAT_X].value, hy = d->axis[R_HAT_Y].value;

	if (d->axis[R_LX].has && d->axis[R_LY].has)
		pad_stick(d->axis[R_LX].value, d->axis[R_LX].min, d->axis[R_LX].max, d->axis[R_LY].value,
			  d->axis[R_LY].min, d->axis[R_LY].max, &axes[GP_AXIS_LX], &axes[GP_AXIS_LY]);
	if (d->axis[R_RX].has && d->axis[R_RY].has)
		pad_stick(d->axis[R_RX].value, d->axis[R_RX].min, d->axis[R_RX].max, d->axis[R_RY].value,
			  d->axis[R_RY].min, d->axis[R_RY].max, &axes[GP_AXIS_RX], &axes[GP_AXIS_RY]);
	if (d->axis[R_HAT_X].has || d->axis[R_HAT_Y].has)
		buttons |= (hx < 0 ? GP_BIT(GP_LEFT) : 0) | (hx > 0 ? GP_BIT(GP_RIGHT) : 0) |
			   (hy < 0 ? GP_BIT(GP_UP) : 0) | (hy > 0 ? GP_BIT(GP_DOWN) : 0);
	d->l2 = trigger(d, R_L2, d->l2);
	d->r2 = trigger(d, R_R2, d->r2);
	buttons |= (d->l2 ? GP_BIT(GP_L2) : 0) | (d->r2 ? GP_BIT(GP_R2) : 0);
	if (!d->reported || buttons != d->last_buttons || memcmp(axes, d->last_axes, sizeof(axes))) {
		if (d->reported)
			note_use(d);
		d->reported = true;
		d->last_buttons = buttons;
		memcpy(d->last_axes, axes, sizeof(axes));
	}
	input_report_pad((int)(d - d->p->pad), buttons, axes);
}

/* A half came or went: the Joy-Cons' rails in or out */
static void report_halves(struct pads *p)
{
	for (int i = 0; i < INPUT_PADS; i++)
		if (p->pad[i].on && p->pad[i].half != HALF_NONE)
			report(&p->pad[i]);
}

static enum gp_button key_button(const struct pads *p, unsigned code)
{
	const struct evdev_key_map *k;

	for (k = p->keys; k->code; k++)
		if (k->code == code)
			return k->button;
	return GP_NONE;
}

/* The whole state from the device: at open, after a SYN_DROPPED */
static void read_state(struct pad *d)
{
	uint8_t keys[KEY_MAX / 8 + 1] = { 0 };
	const struct evdev_key_map *k;
	struct input_absinfo ai;
	int r;

	d->keys = d->rail = 0;
	if (ioctl(d->fd, EVIOCGKEY(sizeof(keys)), keys) >= 0)
		for (k = d->p->keys; k->code; k++)
			if (has_bit(keys, k->code))
				*(rail_key(d, k->code) ? &d->rail : &d->keys) |= GP_BIT(k->button);
	for (r = 0; r < R_ROLES; r++)
		if (d->axis[r].has && ioctl(d->fd, EVIOCGABS(d->axis[r].code), &ai) >= 0)
			d->axis[r].value = ai.value;
}

static void detach(struct pad *d)
{
	if (!d->on)
		return;
	if (d->fd >= 0) {
		LOGI(TAG, "event%d went away", d->node);
		mainloop_remove_fd(d->p->ml, d->fd);
		close(d->fd);
	}
	d->fd = -1;
	d->on = false;
	use_set(d, false);
	input_report_pad((int)(d - d->p->pad), 0, NULL);
	report_halves(d->p);	/* the other half alone now */
}

static void report_devices(struct pads *p)
{
	bool any = false;

	for (int i = 0; i < INPUT_PADS; i++)
		any |= p->pad[i].on;
	input_report_devices(INPUT_DEV_PAD, any ? INPUT_DEV_PAD : 0);
}

static void handle(struct pad *d, const struct input_event *e)
{
	enum gp_button b;
	int r;

	if (e->type == EV_KEY && e->value != 2) {
		b = key_button(d->p, e->code);
		if (b != GP_NONE) {
			uint32_t *held = rail_key(d, e->code) ? &d->rail : &d->keys;

			if (e->value)
				*held |= GP_BIT(b);
			else
				*held &= ~GP_BIT(b);
		}
	} else if (e->type == EV_ABS) {
		for (r = 0; r < R_ROLES; r++)
			if (d->axis[r].has && d->axis[r].code == e->code)
				d->axis[r].value = e->value;
	} else if (e->type == EV_SYN && e->code == SYN_DROPPED) {
		d->dropped = true;
	} else if (e->type == EV_SYN && e->code == SYN_REPORT) {
		if (d->dropped)
			read_state(d);
		d->dropped = false;
		report(d);
	}
}

static void on_readable(int fd, short revents, void *ud)
{
	struct pad *d = ud;
	struct input_event buf[64];
	ssize_t n;

	for (;;) {
		n = read(fd, buf, sizeof(buf));
		if (n <= 0)
			break;
		for (size_t i = 0; i < (size_t)n / sizeof(buf[0]); i++)
			handle(d, &buf[i]);
	}
	if ((n < 0 && errno != EAGAIN) || (revents & (POLLERR | POLLHUP))) {
		struct pads *p = d->p;

		detach(d);	/* ENODEV once it is gone */
		report_devices(p);
	}
}

/* Its bus from sysfs: only USB (3) and Bluetooth (5) are opened */
static unsigned bus_of(int node)
{
	char path[64], buf[16];
	FILE *f;
	unsigned bus = 0;

	snprintf(path, sizeof(path), "/sys/class/input/event%d/device/id/bustype", node);
	f = fopen(path, "re");
	if (!f)
		return 0;
	if (!fgets(buf, sizeof(buf), f) || sscanf(buf, "%x", &bus) != 1)
		bus = 0;
	fclose(f);
	return bus;
}

/* "aa:bb:cc:dd:ee:ff" in either case, then a line's end: upper case into
 * out; false: no address */
static bool bt_addr_norm(const char *s, char out[HAL_BT_ADDR_MAX + 1])
{
	static const char hex[] = "0123456789ABCDEF";
	int i;

	for (i = 0; i < HAL_BT_ADDR_MAX; i++) {
		char ch = s[i];

		if (i % 3 == 2) {
			if (ch != ':')
				return false;
			out[i] = ':';
			continue;
		}
		if (ch >= 'a' && ch <= 'f')
			ch = (char)(ch - 'a' + 'A');
		if (!ch || !strchr(hex, ch))
			return false;
		out[i] = ch;
	}
	if (s[i] && s[i] != '\n')
		return false;
	out[i] = '\0';
	return true;
}

bool pad_bt_addr(const char *sysfs, int node, char out[HAL_BT_ADDR_MAX + 1])
{
	char path[256], line[128];
	bool ok = false;
	FILE *f;

	/* the HID device's: HID_UNIQ= in its uevent */
	snprintf(path, sizeof(path), "%s/class/input/event%d/device/device/uevent", sysfs, node);
	f = fopen(path, "re");
	if (f) {
		while (!ok && fgets(line, sizeof(line), f))
			if (!strncmp(line, "HID_UNIQ=", 9))
				ok = bt_addr_norm(line + 9, out);
		fclose(f);
	}
	if (ok)
		return true;
	/* the input device's */
	snprintf(path, sizeof(path), "%s/class/input/event%d/device/uniq", sysfs, node);
	f = fopen(path, "re");
	if (f) {
		ok = fgets(line, sizeof(line), f) && bt_addr_norm(line, out);
		fclose(f);
	}
	if (!ok)
		out[0] = '\0';
	return ok;
}

/* What a device has: its key, axis and property bits, its axes' ranges
 * (absinfo: per ABS code, NULL: asked of the device) */
struct caps {
	const uint8_t *keys, *abs, *props;
	const struct input_absinfo *absinfo;
};

/* Gamepad buttons (BTN_SOUTH..BTN_THUMBR) and a stick or a hat to steer;
 * not a pad's motion sensors or touchpad */
static bool is_pad(const struct caps *c)
{
	bool buttons = false, steer;
	unsigned k;

	for (k = BTN_SOUTH; k <= BTN_THUMBR; k++)
		buttons |= has_bit(c->keys, k);
	steer = (has_bit(c->abs, ABS_X) && has_bit(c->abs, ABS_Y)) ||
		(has_bit(c->abs, ABS_RX) && has_bit(c->abs, ABS_RY)) ||
		(has_bit(c->abs, ABS_HAT0X) && has_bit(c->abs, ABS_HAT0Y));
	return buttons && steer && !has_bit(c->props, INPUT_PROP_ACCELEROMETER) &&
	       !has_bit(c->props, INPUT_PROP_POINTER);
}

static void setup_axis(struct pad *d, const struct caps *c, enum role r, uint16_t code)
{
	struct input_absinfo ai;

	if (!has_bit(c->abs, code))
		return;
	if (c->absinfo)
		ai = c->absinfo[code];
	else if (ioctl(d->fd, EVIOCGABS(code), &ai) < 0)
		return;
	if (ai.maximum <= ai.minimum)
		return;
	d->axis[r].has = true;
	d->axis[r].code = code;
	d->axis[r].min = ai.minimum;
	d->axis[r].max = ai.maximum;
	d->axis[r].value = ai.value;
}

/* A Joy-Con by its id and its own stick (the file's comment) */
static enum half half_of(const struct input_id *id, const struct caps *c)
{
	if (!id || id->vendor != NINTENDO)
		return HALF_NONE;
	if (id->product == JOYCON_L && has_bit(c->abs, ABS_X) && has_bit(c->abs, ABS_Y))
		return HALF_LEFT;
	if (id->product == JOYCON_R && has_bit(c->abs, ABS_RX) && has_bit(c->abs, ABS_RY))
		return HALF_RIGHT;
	return HALF_NONE;
}

/* Which axis is what (the file's comment) */
static void setup(struct pad *d, const struct caps *c)
{
	setup_axis(d, c, R_LX, ABS_X);
	setup_axis(d, c, R_LY, ABS_Y);
	if (has_bit(c->abs, ABS_RX) && has_bit(c->abs, ABS_RY)) {
		setup_axis(d, c, R_RX, ABS_RX);
		setup_axis(d, c, R_RY, ABS_RY);
		setup_axis(d, c, R_L2, ABS_Z);
		setup_axis(d, c, R_R2, ABS_RZ);
	} else if (has_bit(c->abs, ABS_Z) && has_bit(c->abs, ABS_RZ)) {
		setup_axis(d, c, R_RX, ABS_Z);
		setup_axis(d, c, R_RY, ABS_RZ);
	}
	if (!d->axis[R_L2].has) {
		setup_axis(d, c, R_L2, ABS_BRAKE);
		setup_axis(d, c, R_R2, ABS_GAS);
	}
	setup_axis(d, c, R_HAT_X, ABS_HAT0X);
	setup_axis(d, c, R_HAT_Y, ABS_HAT0Y);
}

static bool open_node(struct pads *p, int node)
{
	uint8_t keys[KEY_MAX / 8 + 1] = { 0 }, abs[ABS_MAX / 8 + 1] = { 0 }, props[INPUT_PROP_MAX / 8 + 1] = { 0 };
	struct caps c = { keys, abs, props, NULL };
	struct input_id id = { 0 };
	struct pad *d = NULL;
	char path[32], name[128] = "";
	unsigned bus;
	int fd, i;

	for (i = 0; i < INPUT_PADS; i++) {
		if (p->pad[i].on && p->pad[i].node == node)
			return false;	/* ours already */
		if (!p->pad[i].on && !d)
			d = &p->pad[i];
	}
	if (!d)
		return false;
	bus = bus_of(node);
	if (bus != BUS_USB && bus != BUS_BLUETOOTH)
		return false;
	snprintf(path, sizeof(path), "/dev/input/event%d", node);
	fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return false;
	ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys);
	ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs)), abs);
	ioctl(fd, EVIOCGPROP(sizeof(props)), props);
	if (!is_pad(&c)) {
		close(fd);
		return false;
	}
	ioctl(fd, EVIOCGID, &id);
	memset(d, 0, sizeof(*d));
	d->p = p;
	d->on = true;
	d->fd = fd;
	d->node = node;
	d->half = half_of(&id, &c);
	d->bt = bus == BUS_BLUETOOTH;
	if (d->bt && !pad_bt_addr("/sys", node, d->addr))
		LOGW(TAG, "event%d: no Bluetooth address (its use counts for every pad's)", node);
	use_set(d, true);
	setup(d, &c);
	ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
	if (ioctl(fd, EVIOCGRAB, 1) < 0)
		LOGW(TAG, "%s: not grabbed: %s", path, strerror(errno));
	read_state(d);
	mainloop_add_fd(p->ml, fd, POLLIN, on_readable, d);
	report(d);
	report_halves(p);	/* a half: the other one's rail out */
	report_devices(p);
	LOGI(TAG, "%s: \"%s\" as pad %d, right stick %s, triggers %s%s%s%s", path, name, (int)(d - p->pad),
	     !d->axis[R_RX].has ? "none" : d->axis[R_RX].code == ABS_RX ? "RX/RY" : "Z/RZ",
	     !d->axis[R_L2].has ? "buttons" : d->axis[R_L2].code == ABS_Z ? "Z/RZ" : "brake/gas",
	     d->half == HALF_LEFT ? ", Joy-Con (L)" : d->half == HALF_RIGHT ? ", Joy-Con (R)" : "",
	     d->bt ? ", Bluetooth " : "", d->bt ? (d->addr[0] ? d->addr : "(no address)") : "");
	return true;
}

static struct pads test_pads;
static char test_addr[HAL_BT_ADDR_MAX + 1];

void pad_test_set_addr(const char *addr)
{
	snprintf(test_addr, sizeof(test_addr), "%s", addr ? addr : "");
}

void pad_test_use_step(unsigned ms)
{
	use_step = ms;
}

void pad_test_use_clock(uint64_t (*clock)(void))
{
	use_clock = clock ? clock : now_ms;
}

bool pad_test(int slot, const struct pad_params *params, const uint8_t *keys, const uint8_t *abs,
	      const uint8_t *props, const struct input_absinfo *absinfo, const struct input_id *id,
	      const struct input_event *ev, int n)
{
	struct pads *pp = &test_pads;
	struct caps c = { keys, abs, props, absinfo };
	struct pad *d = &pp->pad[slot];
	int i;

	if (!keys) {		/* the same pad goes on */
		for (i = 0; i < n; i++)
			handle(d, &ev[i]);
		return true;
	}
	memset(d, 0, sizeof(*d));
	pp->keys = params && params->keys ? params->keys : pad_keys_default;
	d->p = pp;
	d->fd = -1;
	if (!is_pad(&c))
		return false;
	d->on = true;
	d->half = half_of(id, &c);
	d->bt = id && id->bustype == BUS_BLUETOOTH;
	memcpy(d->addr, test_addr, sizeof(d->addr));
	use_set(d, true);
	setup(d, &c);
	report(d);
	report_halves(pp);
	for (i = 0; i < n; i++)
		handle(d, &ev[i]);
	return true;
}

void pad_test_gone(int slot)
{
	detach(&test_pads.pad[slot]);
}

/* true if something new was found */
static bool scan(struct pads *p)
{
	bool found = false;

	for (int node = 0; node < MAX_NODES; node++)
		found |= open_node(p, node);
	return found;
}

#ifdef CONFIG_INPUT_HOTPLUG
static void on_retry(void *ud)
{
	struct pads *p = ud;

	if (scan(p) || --p->retries <= 0) {
		mainloop_timer_cancel(p->ml, p->retry);
		p->retry = NULL;
	}
}

static void on_uevent(const struct uevent *u, void *ud)
{
	struct pads *p = ud;

	if (strcmp(u->action, "add") || !u->devname || strncmp(u->devname, "input/event", 11))
		return;
	p->retries = RETRIES;
	if (!p->retry)
		p->retry = mainloop_add_timer(p->ml, RETRY_MS, RETRY_MS, on_retry, p);
}
#endif

void pad_keys_as(const struct evdev_key_map *keys, int8_t as[GP_COUNT])
{
	/* what each of a pad's buttons is here: its key's in keys */
	memset(as, GP_NONE, GP_COUNT);
	for (const struct evdev_key_map *d = pad_keys_default; d->code; d++)
		for (const struct evdev_key_map *k = keys; k->code; k++)
			if (k->code == d->code) {
				as[d->button] = (int8_t)k->button;
				break;
			}
}

static void *pad_open(const void *params, struct mainloop *ml)
{
	const struct pad_params *pp = params;
	struct pads *p = calloc(1, sizeof(*p));

	if (!p)
		return NULL;
	p->ml = ml;
	p->keys = pp && pp->keys ? pp->keys : pad_keys_default;
	{
		int8_t as[GP_COUNT];

		pad_keys_as(p->keys, as);
		input_pad_as_set(as);
	}
	for (int i = 0; i < INPUT_PADS; i++)
		p->pad[i].fd = -1;
#ifdef CONFIG_INPUT_HOTPLUG
	p->mon = uevent_open(ml, "input", on_uevent, p);
#endif
	scan(p);
	return p;
}

static void pad_close(void *h)
{
	struct pads *p = h;

#ifdef CONFIG_INPUT_HOTPLUG
	mainloop_timer_cancel(p->ml, p->retry);
	uevent_close(p->mon);
#endif
	for (int i = 0; i < INPUT_PADS; i++)
		detach(&p->pad[i]);
	input_report_devices(INPUT_DEV_PAD, 0);
	input_pad_as_set(NULL);
	free(p);
}

const struct hal_input_ops input_pad = {
	.name = "pad",
	.open = pad_open,
	.close = pad_close,
};
