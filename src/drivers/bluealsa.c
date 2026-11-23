/*
 * PCM1.Open() of bluealsa (see bluealsa.h). A private system bus
 * connection per call: it happens when sound starts after a pause, and
 * the descriptors outlive it (bluealsa ends the session when they close).
 */
#include "bluealsa.h"

#include <dbus/dbus.h>

#include "core/log.h"

#define TAG "bluealsa"
#define OPEN_MS 5000		/* the headphones' link may have to start */

int bluealsa_open(const char *path, int *pcm_fd, int *ctrl_fd)
{
	DBusConnection *c;
	DBusMessage *m, *r = NULL;
	DBusError err;
	int pcm = -1, ctrl = -1, ret = -1;

	dbus_threads_init_default();
	dbus_error_init(&err);
	c = dbus_bus_get_private(DBUS_BUS_SYSTEM, &err);
	if (!c) {
		LOGW(TAG, "system bus: %s", err.message ? err.message : "?");
		dbus_error_free(&err);
		return -1;
	}
	dbus_connection_set_exit_on_disconnect(c, FALSE);
	m = dbus_message_new_method_call(BLUEALSA, path, BLUEALSA_PCM_IF, "Open");
	if (m)
		r = dbus_connection_send_with_reply_and_block(c, m, OPEN_MS, &err);
	if (!r) {
		LOGW(TAG, "%s: Open: %s", path, err.message ? err.message : "no reply");
	} else if (!dbus_message_get_args(r, &err, DBUS_TYPE_UNIX_FD, &pcm, DBUS_TYPE_UNIX_FD, &ctrl,
					  DBUS_TYPE_INVALID)) {
		LOGW(TAG, "%s: Open: %s", path, err.message ? err.message : "no descriptors");
	} else {
		*pcm_fd = pcm;
		*ctrl_fd = ctrl;
		ret = 0;
	}
	dbus_error_free(&err);
	if (r)
		dbus_message_unref(r);
	if (m)
		dbus_message_unref(m);
	dbus_connection_close(c);
	dbus_connection_unref(c);
	return ret;
}
