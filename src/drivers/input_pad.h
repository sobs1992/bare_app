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
/* A pad's buttons as pad_keys_default names them -> ours by keys (the
 * platform's table): Start -> F1 on the GO Ultra; GP_NONE not in it.
 * core/input's input_pad_as() answers it while the driver is open */
void pad_keys_as(const struct evdev_key_map *keys, int8_t as[GP_COUNT]);

extern const struct hal_input_ops input_pad;

/* Exposed for the unit tests: a stick's position in -1..1 from its two
 * axes' values and ranges, with a round dead zone */
void pad_stick(int x, int xmin, int xmax, int y, int ymin, int ymax, float *ox, float *oy);
/* A device of these capabilities without a device (absinfo: per ABS code,
 * ABS_CNT of them), fed events as it would send them; it reports to
 * core/input as pad slot (0..INPUT_PADS-1). id: EVIOCGID's (NULL: none).
 * keys NULL: the slot's goes on with ev. false: it is no pad */
struct input_absinfo;
struct input_event;
struct input_id;
bool pad_test(int slot, const struct pad_params *params, const uint8_t *keys, const uint8_t *abs,
	      const uint8_t *props, const struct input_absinfo *absinfo, const struct input_id *id,
	      const struct input_event *ev, int n);
/* The slot's pad goes, as its device would */
void pad_test_gone(int slot);
