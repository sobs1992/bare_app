/*
 * Simulated mixer, Wi-Fi and battery for the PC platforms: the screens can
 * be tried and tested without the hardware. The Wi-Fi sees a few made-up
 * networks; any key of 8 or more characters starting with "pass" is right
 * ($BARE_APP_SIM_NO_WIFI set: none, no adapter).
 * The battery is a directory named by $BARE_APP_SIM_BATTERY with the files
 * of a sysfs power_supply (capacity, status: "Discharging", "Charging"),
 * read as the board's are; none without it.
 * Bluetooth: a few made-up devices, two of them paired; the others are
 * heard while discovering. The keyboard pairs by its code typed (one digit
 * every 350 ms), the phone by a code to confirm, the old headset never
 * answers ($BARE_APP_SIM_NO_BT: no bluetoothd; $BARE_APP_SIM_BT_NO_ADAPTER:
 * bluetoothd without an adapter).
 */
#pragma once

#include "hal/hal.h"

extern const struct hal_mixer_ops mixer_sim;
extern const struct hal_wifi_ops wifi_sim;
extern const struct hal_power_ops power_sim;
/* $BARE_APP_SIM_BACKLIGHT: a directory as /sys/class/backlight/X (brightness,
 * max_brightness, bl_power); unset: none */
extern const struct hal_backlight_ops backlight_sim;
extern const struct hal_bt_ops bt_sim;
