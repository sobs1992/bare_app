/*
 * Bluetooth through bluetoothd (BlueZ 5) on the D-Bus system bus, with
 * libdbus-1 in the caller's thread: no thread of its own, the connection's
 * fd goes into the caller's loop. See bt_bluez.c.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/hal.h"

struct DBusMessage;

struct bt_bluez_params {
	/* Pairing through our agent, the default one. Off: no agent (the
	 * computer's desktop keeps its own; pairing needs it then) */
	bool agent;
};

extern const struct hal_bt_ops bt_bluez;

/* Exposed for the unit tests: the mirror of bluetoothd's objects without a
 * connection, fed with the messages it would get */
struct bluez;
struct bluez *bluez_model_new(void);
void bluez_model_free(struct bluez *b);
/* A reply of ObjectManager.GetManagedObjects, or a signal of org.bluez
 * (InterfacesAdded, InterfacesRemoved, PropertiesChanged): hal_bt_event */
uint32_t bluez_model_feed(struct bluez *b, struct DBusMessage *m);
/* What a device is from what it says of itself */
enum hal_bt_kind bluez_kind(const char *icon, uint32_t cls, uint16_t appearance, bool audio);
/* The adapter itself as the kernel knows it, for an adapter object path
 * (".../hci0"): its USB maker and product (sysfs <sysfs>/class/bluetooth/
 * hciN/device/../manufacturer, product; without them "USB vvvv:pppp"), the
 * product alone when it names the maker already; "" when nothing says */
void bluez_adapter_model(const char *sysfs, const char *path, char *out, size_t size);
/* A D-Bus error of Pair() or Connect() */
enum hal_bt_error bluez_error(const char *name, const char *message);
