/*
 * System event bus (control thread). Services post events from any
 * thread; subscribers run in the control loop, in posting order, never
 * nested inside another delivery.
 */
#pragma once

#include "hal/hal.h"
#include "services/files.h"

struct mainloop;

enum ev_type {
	EV_POWER_CHANGED,	/* u.power */
	EV_MIXER_CHANGED,	/* u.mixer */
	EV_WIFI_STATUS,		/* u.wifi */
	EV_WIFI_SCAN,		/* new results for wifi_networks() */
	EV_WIFI_WRONG_KEY,	/* a network refused the key */
	EV_FILES,		/* u.files: how the file manager's job goes (ctl_files) */
	EV_BT_STATUS,		/* u.bt */
	EV_BT_DEVICES,		/* the devices changed: bt_devices() */
	EV_BT_REQUEST,		/* pairing needs the user, or no longer: bt_request() */
	EV_BT_DONE,		/* u.bt_done: a pairing or connection asked for ended */
	EV_BT_IDLE,		/* u.bt_idle: a device left unused was disconnected */
	EV_COUNT
};

struct ev {
	enum ev_type type;
	union {
		struct hal_power_state power;
		struct hal_mixer_state mixer;
		struct {
			bool available;		/* the daemon answers */
			bool enabled;		/* wifi_set_enabled() */
			struct hal_wifi_status st;	/* link HAL_WIFI_DOWN when off */
		} wifi;
		struct files_progress files;
		struct {
			bool available;		/* bluetoothd answers */
			bool enabled;		/* bt_set_enabled() */
			struct hal_bt_status st;
			struct hal_bt_audio audio;	/* the headphones the sound goes to */
		} bt;
		struct hal_bt_result bt_done;
		struct {
			char addr[HAL_BT_ADDR_MAX + 1];
		} bt_idle;
	} u;
};

typedef void (*bus_cb)(const struct ev *e, void *ud);

int bus_init(struct mainloop *ml);
void bus_deinit(void);

void bus_post(const struct ev *e);			/* any thread */
int bus_subscribe(enum ev_type type, bus_cb cb, void *ud);	/* id > 0 */
void bus_unsubscribe(int id);
