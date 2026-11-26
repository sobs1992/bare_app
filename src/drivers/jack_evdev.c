/*
 * The headphone plug from an evdev switch. The device is found by what it
 * has, not by its name: the first eventN whose sysfs capabilities/sw has
 * SW_HEADPHONE_INSERT and that is the board's own (not on USB or
 * Bluetooth: a headset's plug says nothing of the codec's). Its sysfs is
 * read without opening the others (opening an adc-joystick starts its
 * SARADC, input_evdev.c).
 *
 * The state is the device's: EVIOCGSW when it is opened, then its EV_SW
 * events (committed at SYN_REPORT; after a SYN_DROPPED read again with
 * EVIOCGSW). No device, or it went away: -1, so the mixer's jack (if any)
 * says. A device that comes later (gpio-keys probed after bare_app started,
 * mdev making its node) is looked for on every "add" uevent of the input
 * subsystem, as input_evdev.c does, and when the one open goes away (its
 * successor's "add" may have come before its node closed).
 */
#include "jack_evdev.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "core/log.h"
#include "core/mainloop.h"
#include "core/uevent.h"

#define TAG "jack"
#define MAX_NODES 64
#define RETRY_MS 100		/* mdev creates the node shortly after the uevent */
#define RETRIES 10

struct jack {
	struct mainloop *ml;
	const struct jack_evdev_params *p;
	hal_jack_cb changed;
	void *ud;
	int fd;			/* -1: no device */
	int node;
	int state;		/* what get() says */
	int pending;		/* the events' since the last SYN_REPORT */
	bool dropped;		/* SYN_DROPPED: read the device again */
	struct uevent_mon *mon;
	struct ml_timer *retry;
	int retries;
};

/* The last word of a sysfs bitmap ("4", "1 4"...) holds bits 0..63 */
static bool sysfs_bit(const char *path, unsigned bit)
{
	char buf[256], *last;
	unsigned long word;
	FILE *f = fopen(path, "re");
	size_t n;

	if (!f)
		return false;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
		n--;
	buf[n] = '\0';
	last = strrchr(buf, ' ');
	last = last ? last + 1 : buf;
	if (!*last || sscanf(last, "%lx", &word) != 1)
		return false;
	return bit < 8 * sizeof(word) && (word >> bit & 1);
}

/* USB (3) or Bluetooth (5): somebody else's plug */
static bool external(const struct jack *j, int node)
{
	char path[256];
	unsigned bus = 0;
	FILE *f;

	snprintf(path, sizeof(path), "%s/event%d/device/id/bustype", j->p->sys_dir, node);
	f = fopen(path, "re");
	if (!f)
		return false;
	if (fscanf(f, "%x", &bus) != 1)
		bus = 0;
	fclose(f);
	return bus == BUS_USB || bus == BUS_BLUETOOTH;
}

/* The switch now: 0/1, -1 if the device does not tell */
static int read_switch(int fd)
{
	uint8_t sw[SW_MAX / 8 + 1] = { 0 };

	if (ioctl(fd, EVIOCGSW(sizeof(sw)), sw) < 0)
		return -1;
	return sw[SW_HEADPHONE_INSERT / 8] >> (SW_HEADPHONE_INSERT % 8) & 1;
}

static void set_state(struct jack *j, int state)
{
	if (state == j->state)
		return;
	j->state = state;
	LOGI(TAG, "headphones %s", state < 0 ? "unknown" : state ? "in" : "out");
	j->changed(j->ud);
}

static void look_again(struct jack *j);

/* Gone: looked for again at once, as after an "add" (that one may have
 * come while the old node was still open, and been passed over) */
static void detach(struct jack *j)
{
	if (j->fd < 0)
		return;
	LOGW(TAG, "event%d went away", j->node);
	mainloop_remove_fd(j->ml, j->fd);
	close(j->fd);
	j->fd = -1;
	set_state(j, -1);
	look_again(j);
}

static void on_readable(int fd, short revents, void *ud)
{
	struct jack *j = ud;
	struct input_event buf[32];
	ssize_t n;
	size_t i;

	for (;;) {
		n = read(fd, buf, sizeof(buf));
		if (n <= 0)
			break;
		for (i = 0; i < (size_t)n / sizeof(buf[0]); i++) {
			const struct input_event *e = &buf[i];

			if (e->type == EV_SW && e->code == SW_HEADPHONE_INSERT) {
				j->pending = e->value != 0;
			} else if (e->type == EV_SYN && e->code == SYN_DROPPED) {
				j->dropped = true;
			} else if (e->type == EV_SYN && e->code == SYN_REPORT) {
				if (j->dropped) {
					int now = read_switch(fd);

					if (now >= 0)
						j->pending = now;
				}
				j->dropped = false;
				set_state(j, j->pending);
			}
		}
	}
	if ((n < 0 && errno != EAGAIN) || (revents & (POLLERR | POLLHUP)))
		detach(j);	/* ENODEV once the device is gone */
}

/* The node if it is the plug: opened, its state read */
static bool attach_node(struct jack *j, int node)
{
	char path[256], name[128] = "";
	int fd, state;

	snprintf(path, sizeof(path), "%s/event%d/device/capabilities/sw", j->p->sys_dir, node);
	if (!sysfs_bit(path, SW_HEADPHONE_INSERT) || external(j, node))
		return false;
	snprintf(path, sizeof(path), "%s/event%d", j->p->dev_dir, node);
	fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return false;	/* no node yet: the next uevent's retry */
	state = read_switch(fd);
	if (state < 0) {
		close(fd);
		return false;
	}
	ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
	j->fd = fd;
	j->node = node;
	j->dropped = false;
	j->pending = state;
	mainloop_add_fd(j->ml, fd, POLLIN, on_readable, j);
	LOGI(TAG, "%s: \"%s\"", path, name);
	set_state(j, state);
	return true;
}

static bool attach(struct jack *j)
{
	for (int node = 0; node < MAX_NODES; node++)
		if (attach_node(j, node))
			return true;
	return false;
}

#ifdef CONFIG_INPUT_HOTPLUG
static void on_retry(void *ud)
{
	struct jack *j = ud;

	if (j->fd >= 0 || attach(j) || --j->retries <= 0) {
		mainloop_timer_cancel(j->ml, j->retry);
		j->retry = NULL;
	}
}

/* Tried every RETRY_MS, RETRIES times: mdev makes the node a little later */
static void look_again(struct jack *j)
{
	j->retries = RETRIES;
	if (!j->retry)
		j->retry = mainloop_add_timer(j->ml, RETRY_MS, RETRY_MS, on_retry, j);
}

static void on_uevent(const struct uevent *u, void *ud)
{
	struct jack *j = ud;

	if (j->fd >= 0 || strcmp(u->action, "add") || !u->devname || strncmp(u->devname, "input/event", 11))
		return;		/* while one is open: detach() looks again */
	look_again(j);
}
#else
static void look_again(struct jack *j)
{
	(void)j;	/* no uevents: nothing comes later either */
}
#endif

static void *jack_open(const void *params, struct mainloop *ml, hal_jack_cb changed, void *ud)
{
	const struct jack_evdev_params *p = params;
	struct jack *j;

	if (!p || !p->dev_dir || !p->sys_dir || !changed)
		return NULL;
	j = calloc(1, sizeof(*j));
	if (!j)
		return NULL;
	j->ml = ml;
	j->p = p;
	j->changed = changed;
	j->ud = ud;
	j->fd = -1;
	j->state = -1;
#ifdef CONFIG_INPUT_HOTPLUG
	j->mon = uevent_open(ml, "input", on_uevent, j);
#endif
	if (!attach(j)) {
		if (!j->mon) {
			LOGI(TAG, "no headphone switch");
			free(j);
			return NULL;
		}
		LOGI(TAG, "no headphone switch, waiting for one");
	}
	return j;
}

static int jack_get(void *h)
{
	return ((struct jack *)h)->state;
}

static void jack_close(void *h)
{
	struct jack *j = h;

#ifdef CONFIG_INPUT_HOTPLUG
	mainloop_timer_cancel(j->ml, j->retry);
	uevent_close(j->mon);
#endif
	if (j->fd >= 0) {
		mainloop_remove_fd(j->ml, j->fd);
		close(j->fd);
	}
	free(j);
}

const struct hal_jack_ops jack_evdev = {
	.name = "evdev",
	.open = jack_open,
	.get = jack_get,
	.close = jack_close,
};
