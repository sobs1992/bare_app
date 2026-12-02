/*
 * System services (control thread). They own the control-side HAL devices
 * and publish what they learn on the bus.
 */
#pragma once

#include <stdbool.h>

#include "hal/hal.h"

struct mainloop;
struct platform;

int services_start(struct mainloop *ml, const struct platform *pf);
void services_stop(void);

/* Power: polls the battery, posts EV_POWER_CHANGED on every change */
bool power_available(void);

/* Backlight, percent */
bool backlight_available(void);
int backlight_get(void);
int backlight_set(int percent);
int backlight_power(bool on);	/* -1 if the backlight cannot be switched off */

/* Audio mixer: posts EV_MIXER_CHANGED on every change */
bool audio_available(void);
int audio_get(struct hal_mixer_state *st);
int audio_set_volume(int percent);
int audio_set_route(enum hal_audio_route route);

/*
 * Interface sounds (services/sound.c): played by a thread of its own on
 * the platform's PCM device, which is free again a second after the last
 * one, or into the stream's loopback while the stream runs (it holds the
 * device then). Without a device nothing happens.
 */
enum sound_id { SOUND_VOLUME };
int sound_start(const struct platform *pf);
void sound_stop(void);
void sound_play(enum sound_id id);	/* control thread */
/* on: a game starts or runs, it plays to the device: no sound is played
 * and the device is put down (returns once it is: any thread); off: the
 * game has ended */
void sound_quiet(bool on);

/*
 * Wi-Fi (services/wifi.c): reaches the platform's daemon whenever it is
 * there, posts EV_WIFI_STATUS on changes, EV_WIFI_SCAN when
 * wifi_networks() has new results, EV_WIFI_WRONG_KEY.
 */
int wifi_service_start(struct mainloop *ml, const struct platform *pf);
void wifi_service_stop(void);
bool wifi_available(void);
void wifi_set_enabled(bool on);		/* kept, applied whenever the daemon comes */
int wifi_scan(void);
int wifi_networks(struct hal_wifi_net *nets, int max);
int wifi_connect(const char *ssid, const char *key);	/* key NULL: open or saved */
int wifi_forget(const char *ssid);

/*
 * Bluetooth (services/bt.c): reaches bluetoothd whenever it is there,
 * posts EV_BT_STATUS on changes, EV_BT_DEVICES when bt_devices() has
 * changed, EV_BT_REQUEST when pairing needs the user (bt_request()) or no
 * longer, EV_BT_DONE when a pairing or connection asked for ended. The
 * adapter's power follows bt_set_enabled(); devices are looked for while
 * bt_set_discovery() wants it and nothing is being paired or connected.
 */
int bt_service_start(struct mainloop *ml, const struct platform *pf);
void bt_service_stop(void);
bool bt_available(void);
void bt_set_enabled(bool on);		/* kept, applied whenever an adapter is there */
void bt_set_discovery(bool on);		/* the Bluetooth screen is open */
int bt_devices(struct hal_bt_dev *devs, int max);
int bt_request(struct hal_bt_request *req);
int bt_pair(const char *addr);		/* then connects: EV_BT_DONE for each */
int bt_connect(const char *addr);
int bt_disconnect(const char *addr);
int bt_forget(const char *addr);
int bt_answer(bool yes);
/* Devices left unused this many minutes are disconnected (0: never): a
 * gamepad nothing is pressed on, headphones nothing plays to (bt_idle.h);
 * EV_BT_IDLE for each. Kept, applied at once */
void bt_set_idle_timeout(int minutes);
/* Tests: the clocks it reads (CLOCK_MONOTONIC and CLOCK_BOOTTIME ms; NULL:
 * those), and a look for devices left unused now */
void bt_service_test_clocks(uint64_t (*mono)(void), uint64_t (*boot)(void));
void bt_service_idle_check(void);
