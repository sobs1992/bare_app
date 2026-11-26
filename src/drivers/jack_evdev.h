/*
 * The headphone plug as an evdev switch (SW_HEADPHONE_INSERT): the OGU's
 * gpio-keys "headphones" on GPIOAO_9 (SDK kernel patch), or any device of
 * the board with that switch.
 */
#pragma once

#include "hal/hal.h"

struct jack_evdev_params {
	const char *dev_dir;	/* the nodes eventN: "/dev/input" */
	const char *sys_dir;	/* eventN/device/... of each: "/sys/class/input" */
};

extern const struct hal_jack_ops jack_evdev;
