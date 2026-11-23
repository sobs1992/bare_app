/*
 * Gamepads on USB or Bluetooth (see input_pad.c): any number plugged in or
 * paired at start or later, each a source of its own in core/input.
 */
#pragma once

#include "drivers/input_evdev.h"
#include "hal/hal.h"

struct pad_params {
	/* Key codes as the kernel's gamepad API names them (BTN_SOUTH,
	 * BTN_START, BTN_DPAD_UP...) -> our buttons; ends with code 0. NULL:
	 * pad_keys_default */
	const struct evdev_key_map *keys;
};

/* By place as on the device's own pad (A right, B down), Select, Start,
 * Home as Menu */
extern const struct evdev_key_map pad_keys_default[];

extern const struct hal_input_ops input_pad;

/* Exposed for the unit tests: a stick's position in -1..1 from its two
 * axes' values and ranges, with a round dead zone */
void pad_stick(int x, int xmin, int xmax, int y, int ymin, int ymax, float *ox, float *oy);
