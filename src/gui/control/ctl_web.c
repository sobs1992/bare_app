/*
 * The device in a browser (ACT_WEB, SCREEN_WEB; the SDK's bare-web): from
 * its USB computer the pages open as they are, from any other address
 * (Wi-Fi) only after the PIN shown on the screen. The PIN is six digits in
 * the platform's file (platform.web_pin, BARE_APP_WEB_PIN instead), mode
 * 0600, never in the settings file (a copy of the saves would carry it):
 * bare-web reads it at every check, so a new PIN ends the sessions of the
 * old one. It is made the first time the screen opens (ACT_WEB 0: kept if
 * the file holds one), anew on ACT_WEB 1. The addresses (usb*: the cable,
 * wlan*: Wi-Fi, which DHCP may change) are read again on each ACT_WEB 0:
 * the screen asks every few seconds.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#include "control.h"
#include "core/log.h"
#include "games/game_proc.h"
#include "gui/ctx.h"
#include "hal/platform.h"

#define TAG "web"

static const char *pin_path;
static int pin_errno;	/* why pin_new() failed */

/* The PIN in the file into pin (7 bytes), false: none there (no file, not
 * six digits, not a file of its own) */
static bool pin_read(char *pin)
{
	char buf[16];
	ssize_t n;
	int fd = open(pin_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);

	if (fd < 0)
		return false;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n < 6)
		return false;
	buf[n] = '\0';
	buf[strcspn(buf, "\r\n")] = '\0';
	if (strlen(buf) != 6 || strspn(buf, "0123456789") != 6)
		return false;
	memcpy(pin, buf, 7);
	return true;
}

/* A new PIN written (a temporary of mode 0600, then renamed over the old)
 * into pin; false: not written (the old one stays) */
static bool pin_new(char *pin)
{
	char tmp[256], text[8];
	uint32_t r;
	int fd;

	/* even over the million (no digit likelier than another) */
	pin_errno = EIO;
	do {
		if (getrandom(&r, sizeof(r), 0) != sizeof(r))
			return false;
	} while (r >= 4294000000u);
	snprintf(text, sizeof(text), "%06u", r % 1000000u);
	if ((size_t)snprintf(tmp, sizeof(tmp), "%s.new", pin_path) >= sizeof(tmp))
		return false;
	unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		pin_errno = errno;
		LOGW(TAG, "%s: %s", tmp, strerror(errno));
		return false;
	}
	if (fchmod(fd, 0600) < 0 || write(fd, text, 6) != 6 || write(fd, "\n", 1) != 1 || fsync(fd) < 0) {
		pin_errno = errno ? errno : EIO;
		LOGW(TAG, "%s: %s", tmp, strerror(errno));
		close(fd);
		unlink(tmp);
		return false;
	}
	close(fd);
	if (rename(tmp, pin_path) < 0) {
		pin_errno = errno;
		LOGW(TAG, "%s: %s", pin_path, strerror(errno));
		unlink(tmp);
		return false;
	}
	memcpy(pin, text, 7);
	LOGI(TAG, "a new PIN in %s", pin_path);
	return true;
}

/* The first IPv4 address of an interface whose name starts so */
static void address_of(const struct ifaddrs *all, const char *prefix, char *out, size_t size)
{
	out[0] = '\0';
	for (const struct ifaddrs *i = all; i; i = i->ifa_next) {
		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) ||
		    strncmp(i->ifa_name, prefix, strlen(prefix)))
			continue;
		inet_ntop(AF_INET, &((const struct sockaddr_in *)i->ifa_addr)->sin_addr, out, (socklen_t)size);
		return;
	}
}

static void refresh(bool new_pin)
{
	struct ifaddrs *all = NULL;
	char pin[8] = "", cable[16] = "", wifi[16] = "";
	bool ok;
	struct gui_ctx *c;

	ok = new_pin ? pin_new(pin) : (pin_read(pin) || pin_new(pin));
	if (!ok && new_pin)	/* not written: the one there still holds */
		pin_read(pin);
	if (getifaddrs(&all) == 0) {
		address_of(all, "usb", cable, sizeof(cable));
		address_of(all, "wlan", wifi, sizeof(wifi));
		freeifaddrs(all);
	}
	c = ctx_lock();
	snprintf(c->web.pin, sizeof(c->web.pin), "%s", pin);
	c->web.failed = !ok;
	if (new_pin) {	/* its answer: written or why not */
		c->web.made++;
		c->web.made_ok = ok;
		snprintf(c->web.why, sizeof(c->web.why), "%s", ok ? "" : strerror(pin_errno));
	}
	snprintf(c->web.cable, sizeof(c->web.cable), "%s", cable);
	snprintf(c->web.wifi, sizeof(c->web.wifi), "%s", wifi);
	ctx_unlock(CTX_WEB);
}

static int web_init(const struct control_env *env)
{
	struct gui_ctx *c;

	pin_path = game_setting("BARE_APP_WEB_PIN", env->pf ? env->pf->web_pin : NULL);
	if (pin_path && !*pin_path)
		pin_path = NULL;
	c = ctx_lock();
	c->web.available = pin_path != NULL;
	ctx_unlock(CTX_WEB);
	return 0;
}

static void web_action(const struct gui_action *a)
{
	if (a->type == ACT_WEB && pin_path)
		refresh(a->arg == 1);
}

const struct control_ops ctl_web = {
	.name = "web",
	.init = web_init,
	.on_action = web_action,
};
