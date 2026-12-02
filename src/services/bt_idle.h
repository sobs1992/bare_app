/*
 * Bluetooth devices left unused are disconnected (services/bt.c drives it,
 * the setting bt_idle says after how long): a pad nobody touches (one whose
 * use input_pad sees; another is left alone). Headphones never: true
 * wireless ones do not come back by themselves once the host has
 * disconnected them (they call it only when their case opens), so put in
 * the ears they would stay silent. The rule alone, without the driver and
 * the clocks: the control thread calls bt_idle_step() with what is
 * connected now and when each was last used, it says which to disconnect.
 *
 * A device counts from the latest of: when it was first seen connected (it
 * connected, or came back by itself: a new count), when it was last used,
 * when the timeout was set, when the count restarted (the system slept,
 * the steps stopped for a while: below). Busy (being paired, connected or
 * disconnected on request) is in use. Once it is told to go, it counts
 * again from then: still there a whole timeout later, it is told again.
 *
 * Time is CLOCK_MONOTONIC (it stands still while the system sleeps or
 * hibernates); a sleep is no idleness at all: when CLOCK_BOOTTIME went on
 * further than the monotonic clock between two steps (the system slept), or
 * the steps stopped for longer than BT_IDLE_GAP_MS (the thread was held),
 * every device counts anew from now: waking up never disconnects anything
 * at once.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "drivers/input_pad.h"
#include "hal/hal.h"

#define BT_IDLE_MAX 16			/* devices watched; more are left alone */
#define BT_IDLE_GAP_MS 90000		/* steps further apart: counted anew */
#define BT_IDLE_SLEPT_MS 2000		/* the boot clock ahead by this much: slept */

/* What a device is to the timeout */
#define BT_IDLE_PAD (1u << 0)		/* a gamepad whose use input_pad sees */

struct bt_idle_dev {
	char addr[HAL_BT_ADDR_MAX + 1];
	unsigned what;		/* BT_IDLE_*; 0: never disconnected (headphones, a keyboard...) */
	bool busy;		/* paired, connected or disconnected on request now */
	uint64_t used_ms;	/* monotonic ms of its last use, 0 none seen */
};

struct bt_idle {
	struct {
		char addr[HAL_BT_ADDR_MAX + 1];
		uint64_t since;		/* counted from */
	} t[BT_IDLE_MAX];
	int n;
	uint64_t timeout_ms;	/* 0: never */
	bool stepped;
	uint64_t last_mono, last_boot;
};

void bt_idle_init(struct bt_idle *s);
/*
 * What bt_idle_step() takes, from what bluetoothd has (devs) and the pads
 * open on Bluetooth (input_pad_bt_use()): a connected device that is no
 * keyboard nor mouse and a gamepad whose use is seen (a pad open has its
 * address: its use is theirs; a pad open whose address is not known: its
 * use is every gamepad's by kind). A gamepad by kind with no pad open of
 * its address nor of an unknown one is left alone (its use is not seen: a
 * pad past input_pad's slots, one a game reads itself, its node not open
 * yet). Headphones (an A2DP sink) are no pad and left alone; a pad that
 * is headphones too goes by its pad's use alone, the sound does not count.
 * Addresses in either case, out's upper case. Returns the count
 */
int bt_idle_devs(const struct hal_bt_dev *devs, int n, const struct pad_use *pads, int npads,
		 struct bt_idle_dev *out, int max);

/* The timeout (0: never; nothing is kept then). A change counts every
 * device anew from mono */
void bt_idle_set_timeout(struct bt_idle *s, uint64_t timeout_ms, uint64_t mono);
/* Nothing to watch (Bluetooth off, no bluetoothd, no adapter): all forgotten,
 * what is connected later counts from then */
void bt_idle_reset(struct bt_idle *s);
/*
 * The devices connected now (the others are forgotten), the clocks now.
 * decide false: only kept up to date (a device that came, one used...).
 * Returns how many of them to disconnect, their addresses in out (max).
 */
int bt_idle_step(struct bt_idle *s, const struct bt_idle_dev *devs, int n, bool decide, uint64_t mono,
		 uint64_t boot, char out[][HAL_BT_ADDR_MAX + 1], int max);
