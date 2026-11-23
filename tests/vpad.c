/*
 * A virtual Bluetooth gamepad (uinput) for trying drivers/input_pad.c on a
 * board without a pad: laid out as an Xbox pad over Bluetooth LE through
 * hid-generic (right stick Z/RZ 0..65535, triggers BRAKE/GAS 0..1023,
 * D-pad hat, bus Bluetooth), it plays the steps given and goes.
 *
 *   vpad STEP...   sleep:MS  key:NAME:0|1  abs:NAME:VALUE (each then SYN)
 *   keys: south east north west tl tr select start mode thumbl thumbr
 *   axes: x y z rz brake gas hat0x hat0y
 *
 * Built by hand with the SDK's cross compiler (not by CMake), e.g.
 *   output/ogu/buildroot/host/bin/aarch64-buildroot-linux-gnu-gcc -O2 -o vpad tests/vpad.c
 * then on the board (modprobe uinput first), with bare_app's input test
 * open (echo "open input" > /tmp/bare_app.ctl):
 *   ./vpad sleep:1500 abs:x:65535 key:east:1 sleep:3000 abs:x:32768 key:east:0
 */
#include <fcntl.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const struct { const char *name; int code; } keys[] = {
	{ "south", BTN_SOUTH }, { "east", BTN_EAST }, { "north", BTN_NORTH }, { "west", BTN_WEST },
	{ "tl", BTN_TL }, { "tr", BTN_TR }, { "select", BTN_SELECT }, { "start", BTN_START },
	{ "mode", BTN_MODE }, { "thumbl", BTN_THUMBL }, { "thumbr", BTN_THUMBR },
};
static const struct { const char *name; int code, min, max; } axes[] = {
	{ "x", ABS_X, 0, 65535 }, { "y", ABS_Y, 0, 65535 }, { "z", ABS_Z, 0, 65535 }, { "rz", ABS_RZ, 0, 65535 },
	{ "brake", ABS_BRAKE, 0, 1023 }, { "gas", ABS_GAS, 0, 1023 },
	{ "hat0x", ABS_HAT0X, -1, 1 }, { "hat0y", ABS_HAT0Y, -1, 1 },
};
#define N(a) (sizeof(a) / sizeof(a[0]))

static void emit(int fd, int type, int code, int value)
{
	struct input_event e = { .type = type, .code = code, .value = value };

	if (write(fd, &e, sizeof(e)) != sizeof(e))
		perror("write");
}

int main(int argc, char **argv)
{
	struct uinput_setup us = { .id = { .bustype = BUS_BLUETOOTH, .vendor = 0x045e, .product = 0x0b13 } };
	int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK), i, j;

	if (fd < 0) {
		perror("/dev/uinput");
		return 1;
	}
	ioctl(fd, UI_SET_EVBIT, EV_KEY);
	ioctl(fd, UI_SET_EVBIT, EV_ABS);
	for (i = 0; i < (int)N(keys); i++)
		ioctl(fd, UI_SET_KEYBIT, keys[i].code);
	for (i = 0; i < (int)N(axes); i++) {
		struct uinput_abs_setup a = { .code = axes[i].code,
			.absinfo = { .minimum = axes[i].min, .maximum = axes[i].max,
				     .value = (axes[i].min + axes[i].max + 1) / 2 } };

		if (axes[i].min == -1 || axes[i].code == ABS_BRAKE || axes[i].code == ABS_GAS)
			a.absinfo.value = axes[i].min == -1 ? 0 : 0;
		ioctl(fd, UI_SET_ABSBIT, axes[i].code);
		ioctl(fd, UI_ABS_SETUP, &a);
	}
	snprintf(us.name, sizeof(us.name), "Test BT Pad");
	ioctl(fd, UI_DEV_SETUP, &us);
	if (ioctl(fd, UI_DEV_CREATE) < 0) {
		perror("UI_DEV_CREATE");
		return 1;
	}
	for (i = 1; i < argc; i++) {
		char *a = argv[i], *n = strchr(a, ':'), *v;

		if (!n)
			continue;
		*n++ = '\0';
		if (!strcmp(a, "sleep")) {
			usleep((useconds_t)atoi(n) * 1000);
			continue;
		}
		v = strchr(n, ':');
		if (!v)
			continue;
		*v++ = '\0';
		if (!strcmp(a, "key")) {
			for (j = 0; j < (int)N(keys); j++)
				if (!strcmp(keys[j].name, n))
					emit(fd, EV_KEY, keys[j].code, atoi(v));
		} else if (!strcmp(a, "abs")) {
			for (j = 0; j < (int)N(axes); j++)
				if (!strcmp(axes[j].name, n))
					emit(fd, EV_ABS, axes[j].code, atoi(v));
		}
		emit(fd, EV_SYN, SYN_REPORT, 0);
	}
	ioctl(fd, UI_DEV_DESTROY);
	close(fd);
	return 0;
}
