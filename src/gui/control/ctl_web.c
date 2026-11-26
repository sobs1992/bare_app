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
 *
 * The server itself (platform.web_service, the SDK's /etc/init.d/S43web) is
 * kept on or off by the setting "web" (ACT_SET_WEB_MODE: always, auto, off;
 * auto when unset): web_rule_step() every WEB_TICK_MS in the control loop
 * (and at once when the setting changes), the script run as a child of its
 * own ("up" or "stop", one at a time, reaped by the next tick, never waited
 * for). The reasons of auto: a computer on the USB cable (a device
 * controller's state "configured", /sys/class/udc/x/state) or an IPv4
 * address of an interface wlan* that is up. Running: the pid in the
 * server's pid file is alive and is bare-web's. Busy (its stop waits): it
 * has a child process (game-install, system-update, bare-backup...) or is a
 * writer of the games card (card-rw's state, <dir>/<pid>). The setting is
 * mirrored into /data/bare-web.mode (written whole, renamed over) for the
 * start of the system: S43web starts the server there only for "always".
 * Tests name every place (BARE_APP_WEB_SERVICE, _PIDFILE, _MODE_FILE, _UDC,
 * _CARD_RW, _WIFI the interfaces' prefix): one of them set and not all is
 * refused (no server kept at all), never the device's place for the rest.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "control.h"
#include "core/log.h"
#include "core/mainloop.h"
#include "core/util.h"
#include "games/game_proc.h"
#include "gui/ctx.h"
#include "hal/platform.h"
#include "services/config.h"

#define TAG "web"
#define WEB_TICK_MS 2000
#define WEB_SOON_MS 300		/* the script's end looked at so soon (it seldom takes longer) */

static const char *const mode_names[WEB_MODE_COUNT] = {
	[WEB_MODE_AUTO] = "auto", [WEB_MODE_ALWAYS] = "always", [WEB_MODE_OFF] = "off",
};

/* the server's places (see the top); cmd NULL: no server kept */
static struct {
	struct mainloop *ml;
	const char *cmd, *pidfile, *mode_file, *udc, *card_rw, *wifi;
	struct ml_timer *tick, *soon;	/* every WEB_TICK_MS; once just after the script */
	pid_t child;		/* the script running, 0 none */
	enum web_mode mode;
	struct web_rule rule;
} sv;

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

/* ---- the server on or off ------------------------------------------------ */

void web_rule_init(struct web_rule *w)
{
	w->lost_ms = -1;
	w->start_ms = -1;
	w->changed = false;
}

void web_rule_changed(struct web_rule *w)
{
	w->lost_ms = -1;
	w->start_ms = -1;
	w->changed = true;
}

enum web_step web_rule_step(struct web_rule *w, enum web_mode mode, bool connected, bool running, bool busy,
			    int64_t now)
{
	bool changed = w->changed;
	bool want = mode == WEB_MODE_ALWAYS || (mode == WEB_MODE_AUTO && connected);

	w->changed = false;
	if (mode == WEB_MODE_AUTO && !connected) {
		if (w->lost_ms < 0)	/* the mode changed: no cable to wait for */
			w->lost_ms = changed ? now - WEB_STOP_DELAY_MS : now;
	} else {
		w->lost_ms = -1;
	}
	if (want) {
		if (running || (w->start_ms >= 0 && now - w->start_ms < WEB_RETRY_MS))
			return WEB_STEP_NONE;
		w->start_ms = now;
		return WEB_STEP_START;
	}
	w->start_ms = -1;
	if (!running || busy)
		return WEB_STEP_NONE;
	if (mode == WEB_MODE_AUTO && now - w->lost_ms < WEB_STOP_DELAY_MS)
		return WEB_STEP_NONE;
	return WEB_STEP_STOP;
}

static enum web_mode mode_of(const char *name)
{
	for (int m = 0; m < WEB_MODE_COUNT; m++)
		if (name && !strcmp(name, mode_names[m]))
			return (enum web_mode)m;
	return WEB_MODE_AUTO;
}

/* The mode for the start of the system (S43web): written whole, renamed over */
static void mirror_mode(void)
{
	char tmp[300], text[16], now[16] = "";
	int fd, n = snprintf(text, sizeof(text), "%s\n", mode_names[sv.mode]);

	fd = open(sv.mode_file, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		ssize_t r = read(fd, now, sizeof(now) - 1);

		now[r > 0 ? r : 0] = '\0';
		close(fd);
		if (!strcmp(now, text))
			return;
	}
	if ((size_t)snprintf(tmp, sizeof(tmp), "%s.new", sv.mode_file) >= sizeof(tmp))
		return;
	unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (fd < 0 || write(fd, text, (size_t)n) != n || fsync(fd) < 0 || close(fd) < 0 ||
	    rename(tmp, sv.mode_file) < 0) {
		LOGW(TAG, "%s: %s", sv.mode_file, strerror(errno));
		if (fd >= 0)
			close(fd);
		unlink(tmp);
		return;
	}
	LOGI(TAG, "%s: %s", sv.mode_file, mode_names[sv.mode]);
}

/* A computer on the USB cable: a device controller configured by it */
static bool usb_configured(void)
{
	DIR *d = opendir(sv.udc);
	struct dirent *e;
	bool yes = false;

	if (!d)
		return false;
	while (!yes && (e = readdir(d))) {
		char path[512], state[32] = "";
		FILE *f;

		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "%s/%s/state", sv.udc, e->d_name);
		if (!(f = fopen(path, "re")))
			continue;
		if (fgets(state, sizeof(state), f))
			yes = !strncmp(state, "configured", 10);
		fclose(f);
	}
	closedir(d);
	return yes;
}

static bool wifi_address(void)
{
	struct ifaddrs *all = NULL;
	char ip[16];

	if (getifaddrs(&all) < 0)
		return false;
	address_of(all, sv.wifi, ip, sizeof(ip));
	freeifaddrs(all);
	return ip[0] != '\0';
}

/* The server's pid, 0 if it does not run (no pid file, gone, another program's) */
static pid_t server_pid(void)
{
	char buf[32] = "", path[64], cmd[512];
	FILE *f = fopen(sv.pidfile, "re");
	long pid;
	size_t n;

	if (!f)
		return 0;
	if (!fgets(buf, sizeof(buf), f))
		buf[0] = '\0';
	fclose(f);
	pid = strtol(buf, NULL, 10);
	if (pid <= 0 || (kill((pid_t)pid, 0) < 0 && errno != EPERM))
		return 0;
	/* "python3 -S /usr/sbin/bare-web": a pid of another program after a crash is not it */
	snprintf(path, sizeof(path), "/proc/%ld/cmdline", pid);
	if (!(f = fopen(path, "re")))
		return 0;
	n = fread(cmd, 1, sizeof(cmd) - 1, f);
	fclose(f);
	for (size_t i = 0; i < n; i++)
		if (!cmd[i])
			cmd[i] = ' ';
	cmd[n] = '\0';
	return strstr(cmd, "bare-web") ? (pid_t)pid : 0;
}

/* A job of the server runs: a child process of it, or it writes on the card */
static bool server_busy(pid_t pid)
{
	char path[512];
	DIR *d;
	struct dirent *e;
	bool yes;

	snprintf(path, sizeof(path), "%s/%d", sv.card_rw, (int)pid);
	if (access(path, F_OK) == 0)
		return true;
	if (!(d = opendir("/proc")))
		return false;
	yes = false;
	while (!yes && (e = readdir(d))) {
		char stat[512], *p;
		FILE *f;
		size_t n;

		if (e->d_name[0] < '1' || e->d_name[0] > '9')
			continue;
		snprintf(path, sizeof(path), "/proc/%s/stat", e->d_name);
		if (!(f = fopen(path, "re")))
			continue;
		n = fread(stat, 1, sizeof(stat) - 1, f);
		fclose(f);
		stat[n] = '\0';
		/* "pid (comm) state ppid ...": comm may hold anything but its last ")" */
		if ((p = strrchr(stat, ')')) && strtol(p + 3, NULL, 10) == pid)
			yes = true;
	}
	closedir(d);
	return yes;
}

static void service_tick(void *unused);

static void soon_tick(void *unused)
{
	sv.soon = NULL;		/* one-shot: gone after this call */
	service_tick(unused);
}

static void run_script(const char *verb)
{
	pid_t pid = fork();

	if (pid < 0) {
		LOGW(TAG, "fork: %s", strerror(errno));
		return;
	}
	if (pid == 0) {
		sigset_t none;
		int null = open("/dev/null", O_RDWR);

		/* our threads block every signal (signalfd): the script and the server not */
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		if (null >= 0) {
			dup2(null, STDIN_FILENO);
			dup2(null, STDOUT_FILENO);
			dup2(null, STDERR_FILENO);
		}
		/* none of bare_app's devices and sockets: the server keeps what it gets */
		for (int fd = 3; fd < 1024; fd++)
			close(fd);
		execl(sv.cmd, sv.cmd, verb, (char *)NULL);
		_exit(127);
	}
	sv.child = pid;
	LOGI(TAG, "%s %s", sv.cmd, verb);
	/* what it did, seen before the next tick */
	if (sv.ml && !sv.soon)
		sv.soon = mainloop_add_timer(sv.ml, WEB_SOON_MS, 0, soon_tick, NULL);
}

static void service_tick(void *unused)
{
	enum web_step step;
	pid_t server;
	bool connected, busy = false, want;
	struct gui_ctx *c;

	(void)unused;
	if (sv.child) {
		int status;
		pid_t r = waitpid(sv.child, &status, WNOHANG);

		if (r == 0)
			return;		/* the script still runs: the next tick */
		if (r > 0 && (!WIFEXITED(status) || WEXITSTATUS(status)))
			LOGW(TAG, "%s: status %#x", sv.cmd, status);
		sv.child = 0;
	}
	connected = usb_configured() || wifi_address();
	server = server_pid();
	want = sv.mode == WEB_MODE_ALWAYS || (sv.mode == WEB_MODE_AUTO && connected);
	if (server && !want)
		busy = server_busy(server);
	step = web_rule_step(&sv.rule, sv.mode, connected, server != 0, busy, (int64_t)now_ms());
	c = ctx_lock();
	if (c->web.running != (server != 0) || c->web.mode != sv.mode) {
		c->web.running = server != 0;
		c->web.mode = sv.mode;
		ctx_unlock(CTX_WEB);
	} else {
		ctx_unlock(0);
	}
	if (step == WEB_STEP_START)
		run_script("up");
	else if (step == WEB_STEP_STOP)
		run_script("stop");
}

static void set_mode(enum web_mode m)
{
	struct gui_ctx *c;

	if (m >= WEB_MODE_COUNT)
		return;
	sv.mode = m;
	config_set("web", mode_names[m]);
	mirror_mode();
	web_rule_changed(&sv.rule);
	c = ctx_lock();
	c->web.mode = m;
	ctx_unlock(CTX_WEB);
	service_tick(NULL);
}

/* The places of the server: the platform's, or every one a test names */
static bool service_places(const struct control_env *env)
{
	static const char *const hooks[] = { "BARE_APP_WEB_SERVICE", "BARE_APP_WEB_PIDFILE",
		"BARE_APP_WEB_MODE_FILE", "BARE_APP_WEB_UDC", "BARE_APP_WEB_CARD_RW", "BARE_APP_WEB_WIFI" };
	const char **out[] = { &sv.cmd, &sv.pidfile, &sv.mode_file, &sv.udc, &sv.card_rw, &sv.wifi };
	size_t set = 0, n = sizeof(hooks) / sizeof(hooks[0]);

	for (size_t i = 0; i < n; i++)
		set += getenv(hooks[i]) && *getenv(hooks[i]);
	if (set) {
		if (set != n) {
			LOGE(TAG, "test places of the server: not all of BARE_APP_WEB_SERVICE... set: none kept");
			return false;
		}
		for (size_t i = 0; i < n; i++)
			*out[i] = getenv(hooks[i]);
		return true;
	}
	if (!env->pf || !env->pf->web_service)
		return false;
	sv.cmd = env->pf->web_service;
	sv.pidfile = "/var/run/bare-web.pid";
	sv.mode_file = "/data/bare-web.mode";
	sv.udc = "/sys/class/udc";
	sv.card_rw = "/run/card-rw";
	sv.wifi = "wlan";
	return true;
}

static int web_init(const struct control_env *env)
{
	struct gui_ctx *c;
	bool service;

	pin_path = game_setting("BARE_APP_WEB_PIN", env->pf ? env->pf->web_pin : NULL);
	if (pin_path && !*pin_path)
		pin_path = NULL;
	memset(&sv, 0, sizeof(sv));
	sv.ml = env->ml;
	web_rule_init(&sv.rule);
	service = service_places(env);
	if (!service)
		sv.cmd = NULL;
	sv.mode = mode_of(config_get("web"));
	c = ctx_lock();
	c->web.available = pin_path != NULL;
	c->web.service = service;
	c->web.mode = sv.mode;
	c->web.running = false;
	ctx_unlock(CTX_WEB);
	if (!service)
		return 0;
	mirror_mode();
	if (sv.ml)
		sv.tick = mainloop_add_timer(sv.ml, WEB_TICK_MS, WEB_TICK_MS, service_tick, NULL);
	service_tick(NULL);	/* at once: a computer on the cable at the start has it soon */
	return 0;
}

static void web_action(const struct gui_action *a)
{
	if (a->type == ACT_WEB && pin_path)
		refresh(a->arg == 1);
	if (a->type == ACT_SET_WEB_MODE && sv.cmd)
		set_mode((enum web_mode)a->arg);
}

static void web_deinit(void)
{
	if (sv.tick && sv.ml)
		mainloop_timer_cancel(sv.ml, sv.tick);
	if (sv.soon && sv.ml)
		mainloop_timer_cancel(sv.ml, sv.soon);
	sv.tick = sv.soon = NULL;
	/* the server stays as it is; a script still running finishes on its own */
}

const struct control_ops ctl_web = {
	.name = "web",
	.init = web_init,
	.on_action = web_action,
	.deinit = web_deinit,
};
