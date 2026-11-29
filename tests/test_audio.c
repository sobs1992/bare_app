/*
 * The volume of each sink (gui/control/ctl_audio.c): the speaker, the wired
 * headphones, Bluetooth headphones, each with its own, through the real
 * entries (services with a mixer of the test's own, the bus, ctl_audio's
 * actions, the settings file) and these invariants after every step:
 *   - the route's volume is the Bluetooth level, with or without them;
 *   - Master is the level of the sink the codec plays to;
 *   - no state the mixer went through played a sink louder than its own
 *     level (switching the codec: down first, then the switch);
 *   - a step or a level set changes that one sink's level only, and its
 *     key in the settings file;
 *   - Bluetooth coming or going never writes the mixer;
 *   - a switch the codec does not take (set_route() -1, or 0 with the
 *     codec where it was): Master back at the old sink's level after one
 *     try, no other try (every write is a mixer event) till the plug or
 *     the choice changes or SWITCH_RETRY_MS are gone; the click only at
 *     the level of the sink heard.
 * The settings files: one of old ("volume" only: the same level for all
 * three, the new keys written), none (all at what the mixer has, nothing
 * written), all three set apart.
 *
 * The plug of a board switch (drivers/jack_evdev.c, the OGU's gpio-keys
 * "headphones"): the real driver over a world of the case's own, in its
 * temporary directory (the driver's dev_dir and sys_dir point there, never
 * at /dev or /sys): each device a FIFO for its events and the sysfs files
 * the driver reads; this file's ioctl() answers EVIOCGSW/EVIOCGNAME for
 * those FIFOs (any other fd goes to the kernel), its uevent_open() stands
 * for the kernel's input uevents (core/uevent.c is not linked in). And on
 * top of the invariants above:
 *   - "Auto": the codec plays to the headphones exactly while the plug
 *     says in: the switch's while there is one (over the mixer's jack),
 *     else the mixer's jack, else not; the plug as it is at start
 *     (EVIOCGSW), when the device comes later, after a SYN_DROPPED;
 *   - "Speaker" and "Headphones": the plug never writes the mixer;
 *   - only the board's switch: not one on USB, not another switch (a lid);
 *   - a switch replaced (its successor's "add" before the old node closed)
 *     is found; the retries for a node mdev has not made end.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "core/bus.h"
#include "core/mainloop.h"
#include "core/uevent.h"
#include "drivers/jack_evdev.h"
#include "core/util.h"
#include "gui/action.h"
#include "gui/control/control.h"
#include "gui/ctx.h"
#include "gui/notify.h"
#include "hal/platform.h"
#include "services/config.h"
#include "services/services.h"
#ifdef CONFIG_AUDIO_ROUTE
#include "audio/route.h"
#endif

#if defined(CONFIG_AUDIO_ROUTE) && defined(CONFIG_BLUETOOTH)
#define BT_SINK 1
#endif

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

/* ---- the mixer: a codec with a speaker/headphones switch, a plug, its own steps */

#define HIST_MAX 64

static struct {
	struct hal_mixer_state st;
	int efd;		/* "something changed" (the plug, another program) */
	int quant;		/* the steps the codec takes, percent */
	int writes;		/* set_volume() and set_route() calls */
	int route_fails;	/* set_route(): 1 says -1, 2 says 0; the codec stays */
	struct hal_mixer_state hist[HIST_MAX];	/* every state it went through */
	int nhist;
} fm;

static void fm_record(void)
{
	fm.writes++;
	if (fm.nhist < HIST_MAX)
		fm.hist[fm.nhist++] = fm.st;
}

static void *fm_open(const void *p) { (void)p; return &fm; }
static int fm_fd(void *h) { (void)h; return fm.efd; }
static int fm_read(void *h, struct hal_mixer_state *st)
{
	uint64_t n;

	(void)h;
	if (read(fm.efd, &n, sizeof(n)) < 0) {
		/* nothing raised */
	}
	*st = fm.st;
	return 0;
}
static int fm_set_volume(void *h, int percent)
{
	(void)h;
	percent = CLAMP(percent, 0, 100);
	fm.st.volume = percent / fm.quant * fm.quant;	/* its step at or below */
	fm_record();
	return 0;
}
static int fm_set_route(void *h, enum hal_audio_route r)
{
	(void)h;
	if (fm.route_fails) {
		fm_record();
		return fm.route_fails == 1 ? -1 : 0;
	}
	fm.st.route = r;
	fm_record();
	return 0;
}
static void fm_close(void *h) { (void)h; }

static const struct hal_mixer_ops fake_mixer = {
	.name = "fake", .open = fm_open, .fd = fm_fd, .read = fm_read, .set_volume = fm_set_volume,
	.set_route = fm_set_route, .close = fm_close,
};

/* ---- the interface sounds' device: the clicks counted (sound.c's thread) */

static atomic_int clicks;
static int fp_dev;

static atomic_int fp_open_now;		/* the device held: opened, not yet closed */
static atomic_int fp_write_ms;		/* a write takes this long (a click playing) */

static void *fp_open(const void *p, int *rate)
{
	(void)p;
	(void)rate;
	atomic_fetch_add(&fp_open_now, 1);
	return &fp_dev;
}
static int fp_write(void *h, const int16_t *frames, int count)
{
	(void)h;
	(void)frames;
	(void)count;
	if (atomic_load(&fp_write_ms))
		usleep((useconds_t)atomic_load(&fp_write_ms) * 1000);
	atomic_fetch_add(&clicks, 1);
	return 0;
}
static void fp_drain(void *h) { (void)h; }
static void fp_close(void *h)
{
	(void)h;
	atomic_fetch_sub(&fp_open_now, 1);
}

static const struct hal_pcm_ops fake_pcm = {
	.name = "fake", .open = fp_open, .write = fp_write, .drain = fp_drain, .close = fp_close,
};

/* Something outside changed the mixer: its fd says so */
static void fm_raise(void)
{
	uint64_t one = 1;

	if (write(fm.efd, &one, sizeof(one)) < 0)
		perror("eventfd");
}

/* ---- the case's world -------------------------------------------------------- */

static struct mainloop *loop;
static struct gui_ctx c;
static char dir[64], conf[96];

/* ---- evdev devices of the case's own (in dir/dev, dir/sys) ------------------- */

#define FAKE_NODES 8

static struct {
	bool sys, node;		/* its sysfs files, its node are there */
	int wfd;		/* the FIFO's other end: the kernel's */
	dev_t dev;
	ino_t ino;
	bool in;		/* the switch as EVIOCGSW says */
} fd_[FAKE_NODES];
static char dev_dir[96], sys_dir[96];
static const struct jack_evdev_params fake_jack = { dev_dir, sys_dir };

static void put_file(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	CHECK(f != NULL);
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

/* eventN's sysfs: its capabilities/sw ("4": SW_HEADPHONE_INSERT), bus, name */
static void fake_sys(int n, const char *sw, unsigned bus, bool in)
{
	char path[160], text[16];

	fd_[n].in = in;
	snprintf(path, sizeof(path), "%s/event%d", sys_dir, n);
	CHECK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/event%d/device", sys_dir, n);
	CHECK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/event%d/device/capabilities", sys_dir, n);
	CHECK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/event%d/device/id", sys_dir, n);
	CHECK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/event%d/device/capabilities/sw", sys_dir, n);
	put_file(path, sw);
	snprintf(path, sizeof(path), "%s/event%d/device/id/bustype", sys_dir, n);
	snprintf(text, sizeof(text), "%04x\n", bus);
	put_file(path, text);
	snprintf(path, sizeof(path), "%s/event%d/device/name", sys_dir, n);
	put_file(path, "headphones\n");
	fd_[n].sys = true;
}

/* Its node, as mdev makes it */
static void fake_node(int n)
{
	char path[160];
	struct stat st;

	snprintf(path, sizeof(path), "%s/event%d", dev_dir, n);
	CHECK(mkfifo(path, 0600) == 0);
	fd_[n].wfd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	CHECK(fd_[n].wfd >= 0 && fstat(fd_[n].wfd, &st) == 0);
	fd_[n].dev = st.st_dev;
	fd_[n].ino = st.st_ino;
	fd_[n].node = true;
}

static void fake_add(int n, const char *sw, unsigned bus, bool in)
{
	fake_sys(n, sw, bus, in);
	fake_node(n);
}

static void fake_emit(int n, int type, int code, int value)
{
	struct input_event e = { .type = (uint16_t)type, .code = (uint16_t)code, .value = value };

	CHECK(write(fd_[n].wfd, &e, sizeof(e)) == (ssize_t)sizeof(e));
}

/* The plug moves: the switch's event as gpio-keys sends it */
static void fake_plug(int n, bool in)
{
	fd_[n].in = in;
	fake_emit(n, EV_SW, SW_HEADPHONE_INSERT, in);
	fake_emit(n, EV_SYN, SYN_REPORT, 0);
}

/* It moved while the client's buffer was full: the event lost */
static void fake_plug_dropped(int n, bool in)
{
	fd_[n].in = in;
	fake_emit(n, EV_SYN, SYN_DROPPED, 0);
	fake_emit(n, EV_SYN, SYN_REPORT, 0);
}

/* The device goes: the node closed (POLLHUP, as ENODEV), its files gone */
static void fake_remove(int n)
{
	static const char *const files[] = { "capabilities/sw", "id/bustype", "name", "capabilities",
					     "id", "" };
	char path[160];

	if (fd_[n].node) {
		close(fd_[n].wfd);
		snprintf(path, sizeof(path), "%s/event%d", dev_dir, n);
		CHECK(unlink(path) == 0);
		fd_[n].node = false;
	}
	if (fd_[n].sys) {
		for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
			snprintf(path, sizeof(path), "%s/event%d/device/%s", sys_dir, n, files[i]);
			CHECK((i < 3 ? unlink(path) : rmdir(path)) == 0);
		}
		snprintf(path, sizeof(path), "%s/event%d", sys_dir, n);
		CHECK(rmdir(path) == 0);
		fd_[n].sys = false;
	}
}

/* The kernel's ioctls for the fake devices' FIFOs; the rest to the kernel */
int ioctl(int fd, unsigned long req, ...)
{
	struct stat st;
	va_list ap;
	void *arg;
	int n;

	va_start(ap, req);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (fstat(fd, &st) == 0 && S_ISFIFO(st.st_mode))
		for (n = 0; n < FAKE_NODES; n++) {
			if (!fd_[n].node || fd_[n].dev != st.st_dev || fd_[n].ino != st.st_ino)
				continue;
			if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) == _IOC_NR(EVIOCGSW(0)) && _IOC_SIZE(req)) {
				memset(arg, 0, _IOC_SIZE(req));
				((uint8_t *)arg)[SW_HEADPHONE_INSERT / 8] |=
					(uint8_t)(fd_[n].in << (SW_HEADPHONE_INSERT % 8));
				return 0;
			}
			if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) == _IOC_NR(EVIOCGNAME(0)) && _IOC_SIZE(req)) {
				snprintf(arg, _IOC_SIZE(req), "headphones");
				return 0;
			}
			errno = ENOTTY;
			return -1;
		}
	return (int)syscall(SYS_ioctl, fd, req, arg);
}

/* ---- the kernel's input uevents (core/uevent.c's entries) --------------------- */

struct uevent_mon {
	bool used;
	char subsystem[32];
	uevent_cb cb;
	void *ud;
};
static struct uevent_mon mons[8];

struct uevent_mon *uevent_open(struct mainloop *ml, const char *subsystem, uevent_cb cb, void *ud)
{
	(void)ml;
	for (size_t i = 0; i < sizeof(mons) / sizeof(mons[0]); i++)
		if (!mons[i].used) {
			mons[i] = (struct uevent_mon){ true, "", cb, ud };
			snprintf(mons[i].subsystem, sizeof(mons[i].subsystem), "%s", subsystem);
			return &mons[i];
		}
	return NULL;
}

void uevent_close(struct uevent_mon *m)
{
	if (m)
		m->used = false;
}

int uevent_parse(char *buf, int len, struct uevent *ev)
{
	(void)buf;
	(void)len;
	memset(ev, 0, sizeof(*ev));
	return -1;
}

/* "add"/"remove" of input/eventN (n < 0: input/inputN, no node) */
static void fake_uevent(const char *action, int n)
{
	char devname[32], devpath[64];
	struct uevent u = { .action = action, .subsystem = "input", .devpath = devpath };

	snprintf(devpath, sizeof(devpath), "/devices/platform/headphones/input/input%d/event%d", 7, n);
	snprintf(devname, sizeof(devname), "input/event%d", n);
	u.devname = n < 0 ? NULL : devname;
	for (size_t i = 0; i < sizeof(mons) / sizeof(mons[0]); i++)
		if (mons[i].used && !strcmp(mons[i].subsystem, "input"))
			mons[i].cb(&u, mons[i].ud);
}

static void act(enum gui_action_type t, int arg)
{
	struct gui_action a = { .type = t, .arg = arg };

	ctl_audio.on_action(&a);
}

#ifdef BT_SINK
/* What services/bt.c posts when headphones come or go */
static void bt_headphones(bool present)
{
	struct ev e;

	memset(&e, 0, sizeof(e));
	e.type = EV_BT_STATUS;
	e.u.bt.available = e.u.bt.enabled = true;
	e.u.bt.audio.present = present;
	if (present) {
		snprintf(e.u.bt.audio.addr, sizeof(e.u.bt.audio.addr), "00:11:22:33:44:55");
		e.u.bt.audio.rate = 48000;
		e.u.bt.audio.channels = 2;
	}
	bus_post(&e);
}
#endif

static int conf_int(const char *key)
{
	return config_get_int(key, -1);
}

/* The NOTIFY_VOLUME values so far, "sink:percent" each; others skipped */
static void osd(char *out, size_t size)
{
	struct gui_notify n;
	size_t len = 0;

	out[0] = '\0';
	while (notify_pop(&n))
		if (n.kind == NOTIFY_VOLUME && len + 16 < size)
			len += (size_t)snprintf(out + len, size - len, "%s%d:%d", len ? " " : "",
						NOTIFY_VOLUME_SINK(n.value), NOTIFY_VOLUME_PERCENT(n.value));
}

#define CHECK_OSD(want) do { \
	char got_[128]; \
	osd(got_, sizeof(got_)); \
	if (strcmp(got_, want)) { \
		fprintf(stderr, "%s:%d: OSD \"%s\", want \"%s\"\n", __FILE__, __LINE__, got_, want); \
		failures++; \
	} \
} while (0)

static enum audio_sink sink_of(enum hal_audio_route r)
{
	return r == HAL_ROUTE_HEADPHONES ? AUDIO_SINK_HEADPHONES : AUDIO_SINK_SPEAKER;
}

/*
 * After every step: the context's levels against want (spk, hp, bt), the
 * sink heard, Master at the level of the sink the codec plays to, the
 * route at Bluetooth's; every state the mixer went through since the last
 * check no louder than the higher of that sink's level before and now
 */
static int was[AUDIO_SINK_COUNT];

static void check_at(int line, int spk, int hp, int bt, enum audio_sink sink)
{
	int want[AUDIO_SINK_COUNT] = { spk, hp, bt }, i;
	bool ok = true;

	ctx_snapshot(&c);
	for (i = 0; i < AUDIO_SINK_COUNT; i++)
		ok &= c.audio.levels[i] == want[i];
	ok &= c.audio.sink == sink && c.audio.volume == want[sink];
	ok &= fm.st.volume == want[sink_of(fm.st.route)];
#ifdef CONFIG_AUDIO_ROUTE
	ok &= route_volume() == want[AUDIO_SINK_BT];
#endif
	for (i = 0; i < fm.nhist; i++) {
		enum audio_sink s = sink_of(fm.hist[i].route);

		if (fm.hist[i].volume > MAX(was[s], want[s])) {
			fprintf(stderr, "%s:%d: the %s played at %d%% (its level %d%% -> %d%%)\n", __FILE__,
				line, s == AUDIO_SINK_HEADPHONES ? "headphones" : "speaker", fm.hist[i].volume,
				was[s], want[s]);
			failures++;
		}
	}
	if (!ok) {
		fprintf(stderr,
			"%s:%d: levels %d/%d/%d sink %d volume %d, Master %d on %s, route %d; want %d/%d/%d sink %d\n",
			__FILE__, line, c.audio.levels[0], c.audio.levels[1], c.audio.levels[2], c.audio.sink,
			c.audio.volume, fm.st.volume, fm.st.route == HAL_ROUTE_HEADPHONES ? "HP" : "SPK",
#ifdef CONFIG_AUDIO_ROUTE
			route_volume(),
#else
			-1,
#endif
			spk, hp, bt, sink);
		failures++;
	}
	memcpy(was, want, sizeof(was));
	fm.nhist = 0;
}
#define CHECK_AT(spk, hp, bt, sink) check_at(__LINE__, spk, hp, bt, sink)

/* ---- the steps of a case: each runs once the loop has handled the one before */

typedef void (*step_fn)(void);
static const step_fn *steps;
static unsigned nsteps, step;
static unsigned next_ms;	/* a step may wait longer for the next one */

static void next_step(void *ud)
{
	(void)ud;
	next_ms = 30;
	steps[step]();
	if (++step == nsteps)
		mainloop_quit(loop);
	else
		mainloop_add_timer(loop, next_ms, 0, next_step, NULL);
}

/*
 * One case: the settings file with text (NULL: none), the mixer at start;
 * jack: the platform has the plug's switch (drivers/jack_evdev.c over the
 * case's devices; NULL: none, as the OGA), jack() makes the devices there
 * at start; the steps; then the file as it was saved into saved (its text)
 */
static void run_case(const char *text, struct hal_mixer_state start, void (*jack)(void), const step_fn *s,
		     unsigned n, char *saved, size_t size)
{
	struct platform pf = { .name = "test", .mixer = { &fake_mixer, NULL }, .pcm = { &fake_pcm, NULL } };
	struct control_env env;
	FILE *f;
	size_t len;
	int i;

	snprintf(dir, sizeof(dir), "%s/test_audio.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	CHECK(mkdtemp(dir) != NULL);
	snprintf(conf, sizeof(conf), "%s/bare_app.conf", dir);
	snprintf(dev_dir, sizeof(dev_dir), "%s/dev", dir);
	snprintf(sys_dir, sizeof(sys_dir), "%s/sys", dir);
	memset(fd_, 0, sizeof(fd_));
	if (jack) {
		CHECK(mkdir(dev_dir, 0755) == 0 && mkdir(sys_dir, 0755) == 0);
		pf.jack = (struct hal_dev){ &jack_evdev, &fake_jack };
		jack();
	}
	if (text && (f = fopen(conf, "w"))) {
		fputs(text, f);
		fclose(f);
	}
	memset(&fm, 0, sizeof(fm));
	fm.st = start;
	fm.quant = 1;
	fm.efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	loop = mainloop_new("audio");
	env = (struct control_env){ .ml = loop, .pf = &pf };
	CHECK(bus_init(loop) == 0 && ctx_init() == 0 && notify_init() == 0);
	CHECK(config_open(loop, conf) == 0);
	CHECK(services_start(loop, &pf) == 0);
	CHECK(ctl_audio.init(&env) == 0);
	/* from the start on (the codec as it came up is not ctl_audio's):
	 * every state at most the level of its sink */
	memset(was, 0, sizeof(was));
	steps = s;
	nsteps = n;
	step = 0;
	mainloop_add_timer(loop, 30, 0, next_step, NULL);
	mainloop_run(loop);
	CHECK(step == n);
	ctl_audio.deinit();
	services_stop();
	config_close();		/* writes what is pending */
	notify_deinit();
	ctx_deinit();
	bus_deinit();
	mainloop_free(loop);
	close(fm.efd);
	saved[0] = '\0';
	if ((f = fopen(conf, "r"))) {
		len = fread(saved, 1, size - 1, f);
		saved[len] = '\0';
		fclose(f);
	}
	for (i = 0; i < FAKE_NODES; i++)
		fake_remove(i);
	for (i = 0; i < (int)(sizeof(mons) / sizeof(mons[0])); i++)
		CHECK(!mons[i].used);	/* every monitor closed */
	if (jack)
		CHECK(rmdir(dev_dir) == 0 && rmdir(sys_dir) == 0);
	unlink(conf);
	CHECK(rmdir(dir) == 0);
}

/* ---- case 1: the file of old, "volume" only; the speaker chosen ------------ */

static void a_start(void)
{
	/* all three at it, the new keys written; Master the speaker's, the
	 * route Bluetooth's */
	CHECK_AT(40, 40, 40, AUDIO_SINK_SPEAKER);
	CHECK(conf_int("volume") == 40 && conf_int("volume_headphones") == 40 && conf_int("volume_bt") == 40);
	CHECK_OSD("");
	/* a volume key: the speaker's alone */
	act(ACT_VOLUME_STEP, 5);
}

static void a_to_headphones(void)
{
	CHECK_AT(45, 40, 40, AUDIO_SINK_SPEAKER);
	CHECK(conf_int("volume") == 45 && conf_int("volume_headphones") == 40 && conf_int("volume_bt") == 40);
	CHECK_OSD("0:45");
	/* the headphones chosen: their level, the speaker down first */
	act(ACT_SET_AUDIO_OUT, AUDIO_OUT_HEADPHONES);
}

static void a_step_hp(void)
{
	CHECK_AT(45, 40, 40, AUDIO_SINK_HEADPHONES);
	CHECK(fm.st.route == HAL_ROUTE_HEADPHONES);
	act(ACT_VOLUME_STEP, -5);
}

static void a_to_speaker(void)
{
	CHECK_AT(45, 35, 40, AUDIO_SINK_HEADPHONES);
	CHECK(conf_int("volume") == 45 && conf_int("volume_headphones") == 35 && conf_int("volume_bt") == 40);
	CHECK_OSD("1:35");
	/* back to the speaker: its own again, the headphones never above theirs */
	act(ACT_SET_AUDIO_OUT, AUDIO_OUT_SPEAKER);
}

static int writes;

static void a_bt_comes(void)
{
	CHECK_AT(45, 35, 40, AUDIO_SINK_SPEAKER);
	CHECK(fm.st.route == HAL_ROUTE_SPEAKER);
#ifdef BT_SINK
	/* Bluetooth headphones come: theirs (the route had it), Master untouched */
	writes = fm.writes;
	bt_headphones(true);
#endif
}

#ifdef BT_SINK
static void a_bt_step(void)
{
	CHECK_AT(45, 35, 40, AUDIO_SINK_BT);
	CHECK(fm.writes == writes);
	/* a key: Bluetooth's alone */
	act(ACT_VOLUME_STEP, -5);
}

static void a_bt_set(void)
{
	CHECK_AT(45, 35, 35, AUDIO_SINK_BT);
	CHECK(fm.writes == writes);
	CHECK(conf_int("volume") == 45 && conf_int("volume_headphones") == 35 && conf_int("volume_bt") == 35);
	CHECK_OSD("2:35");
	/* the quick menu's slider: the sink heard */
	act(ACT_SET_VOLUME, 70);
}

static void a_rows(void)
{
	CHECK_AT(45, 35, 70, AUDIO_SINK_BT);
	CHECK(fm.writes == writes);
	/* the settings' rows: the headphones' (not played to: kept for later),
	 * the speaker's (the codec plays to it: Master) */
	act(ACT_SET_SINK_VOLUME, ACT_SINK_VOLUME_ARG(AUDIO_SINK_HEADPHONES, 20));
	CHECK_AT(45, 20, 70, AUDIO_SINK_BT);
	CHECK(fm.writes == writes);
	act(ACT_SET_SINK_VOLUME, ACT_SINK_VOLUME_ARG(AUDIO_SINK_SPEAKER, 60));
	CHECK_AT(60, 20, 70, AUDIO_SINK_BT);
	CHECK(conf_int("volume") == 60 && conf_int("volume_headphones") == 20 && conf_int("volume_bt") == 70);
	CHECK_OSD("");		/* no key: no OSD */
	writes = fm.writes;
	/* Bluetooth goes: the speaker at its own, Master untouched */
	bt_headphones(false);
}

static void a_bt_gone(void)
{
	CHECK_AT(60, 20, 70, AUDIO_SINK_SPEAKER);
	CHECK(fm.writes == writes);
	/* comes again while the headphones are chosen: their Master stays */
	act(ACT_SET_AUDIO_OUT, AUDIO_OUT_HEADPHONES);
	CHECK_AT(60, 20, 70, AUDIO_SINK_HEADPHONES);
	writes = fm.writes;
	bt_headphones(true);
}

static void a_bt_over_hp(void)
{
	CHECK_AT(60, 20, 70, AUDIO_SINK_BT);
	CHECK(fm.writes == writes);
	/* the output switched under Bluetooth: Master follows the codec */
	act(ACT_SET_AUDIO_OUT, AUDIO_OUT_SPEAKER);
	CHECK_AT(60, 20, 70, AUDIO_SINK_BT);
	CHECK(fm.st.route == HAL_ROUTE_SPEAKER);
	bt_headphones(false);
}
#endif

static void a_end(void)
{
#ifdef BT_SINK
	CHECK_AT(60, 20, 70, AUDIO_SINK_SPEAKER);
#else
	CHECK_AT(45, 35, 40, AUDIO_SINK_SPEAKER);
#endif
	CHECK_OSD("");
}

static const step_fn case_old[] = {
	a_start, a_to_headphones, a_step_hp, a_to_speaker, a_bt_comes,
#ifdef BT_SINK
	a_bt_step, a_bt_set, a_rows, a_bt_gone, a_bt_over_hp,
#endif
	a_end,
};

/* ---- case 2: no file; "auto" with a plug; another program; the codec's steps */

static void b_start(void)
{
	/* all at what the mixer had, nothing written */
	CHECK_AT(50, 50, 50, AUDIO_SINK_SPEAKER);
	CHECK(conf_int("volume") == -1 && conf_int("volume_headphones") == -1 && conf_int("volume_bt") == -1);
	act(ACT_SET_SINK_VOLUME, ACT_SINK_VOLUME_ARG(AUDIO_SINK_HEADPHONES, 15));
	CHECK_AT(50, 15, 50, AUDIO_SINK_SPEAKER);
	CHECK(conf_int("volume") == -1 && conf_int("volume_headphones") == 15);
	/* plugged in: the headphones at theirs, the speaker down before */
	fm.st.jack = true;
	fm_raise();
}

static void b_plugged(void)
{
	CHECK_AT(50, 15, 50, AUDIO_SINK_HEADPHONES);
	CHECK(fm.st.route == HAL_ROUTE_HEADPHONES);
	fm.st.jack = false;
	fm_raise();
}

static void b_unplugged(void)
{
	CHECK_AT(50, 15, 50, AUDIO_SINK_SPEAKER);
	CHECK(fm.st.route == HAL_ROUTE_SPEAKER);
	/* another program sets Master: the speaker's level (shown, not saved) */
	fm.st.volume = 30;
	fm_raise();
}

static void b_outside(void)
{
	CHECK_AT(30, 15, 50, AUDIO_SINK_SPEAKER);
	CHECK(conf_int("volume") == -1);
	/* a codec of 3% steps: a key goes to the step it takes, kept as such */
	fm.quant = 3;
	act(ACT_VOLUME_STEP, 5);
	CHECK_AT(33, 15, 50, AUDIO_SINK_SPEAKER);
	CHECK(conf_int("volume") == 33);
	act(ACT_VOLUME_STEP, -5);
	CHECK_AT(30, 15, 50, AUDIO_SINK_SPEAKER);
	CHECK_OSD("0:33 0:30");
	/* plugged in again: 15 is a step of its own */
	fm.st.jack = true;
	fm_raise();
}

static void b_end(void)
{
	CHECK_AT(30, 15, 50, AUDIO_SINK_HEADPHONES);
}

static const step_fn case_none[] = { b_start, b_plugged, b_unplugged, b_outside, b_end };

/* ---- case 3: all three set apart, the headphones chosen ---------------------- */

static void c_start(void)
{
	/* the codec came up on the speaker at 90: switched, never the
	 * headphones above theirs */
	CHECK_AT(30, 50, 70, AUDIO_SINK_HEADPHONES);
	CHECK(fm.st.route == HAL_ROUTE_HEADPHONES);
	CHECK(conf_int("volume") == 30 && conf_int("volume_headphones") == 50 && conf_int("volume_bt") == 70);
	/* the end: out of range, a sink that is none */
	act(ACT_SET_SINK_VOLUME, ACT_SINK_VOLUME_ARG(AUDIO_SINK_COUNT, 10));
	act(ACT_VOLUME_STEP, 0);
	CHECK_AT(30, 50, 70, AUDIO_SINK_HEADPHONES);
	/* past the top: the top */
	act(ACT_SET_VOLUME, 250);
	CHECK_AT(30, 100, 70, AUDIO_SINK_HEADPHONES);
	CHECK(conf_int("volume_headphones") == 100);
}

static const step_fn case_apart[] = { c_start };

/* ---- case 4: "auto" and the board's switch (the plug in at start) ----------- */

/* The case's devices at start: a USB headset's plug and a lid, both saying
 * in (they must not be taken), the board's switch with the plug in */
static void d_devices(void)
{
	fake_add(1, "4", BUS_USB, true);
	fake_add(2, "1", BUS_HOST, true);
	fake_add(3, "4", BUS_HOST, true);
}

static void d_start(void)
{
	/* the switch over the mixer's jack (it says out): the headphones at
	 * theirs, the speaker down to 20 before the switch */
	CHECK_AT(60, 20, 40, AUDIO_SINK_HEADPHONES);
	CHECK(fm.st.route == HAL_ROUTE_HEADPHONES);
	CHECK(c.audio.headphones && c.audio.has_jack && c.audio.jack);	/* "Auto: headphones" */
	fake_plug(3, false);
}

static void d_out(void)
{
	CHECK_AT(60, 20, 40, AUDIO_SINK_SPEAKER);
	CHECK(fm.st.route == HAL_ROUTE_SPEAKER && !c.audio.headphones);
	/* a key: the speaker's */
	act(ACT_VOLUME_STEP, 5);
}

static void d_key_spk(void)
{
	CHECK_AT(65, 20, 40, AUDIO_SINK_SPEAKER);
	CHECK_OSD("0:65");
	fake_plug(3, true);
}

static void d_in(void)
{
	CHECK_AT(65, 20, 40, AUDIO_SINK_HEADPHONES);
	CHECK(fm.st.route == HAL_ROUTE_HEADPHONES);
	/* a key: the headphones' */
	act(ACT_VOLUME_STEP, -5);
}

static void d_key_hp(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_HEADPHONES);
	CHECK_OSD("1:15");
	CHECK(conf_int("volume") == 65 && conf_int("volume_headphones") == 15);
	/* the speaker by hand: the plug moving writes nothing */
	act(ACT_SET_AUDIO_OUT, AUDIO_OUT_SPEAKER);
	CHECK_AT(65, 15, 40, AUDIO_SINK_SPEAKER);
	writes = fm.writes;
	fake_plug(3, false);
}

static void d_hand_spk(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_SPEAKER);
	CHECK(fm.writes == writes && c.audio.has_jack && !c.audio.jack);
	fake_plug(3, true);
}

static void d_hand_spk_in(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_SPEAKER);
	CHECK(fm.writes == writes && fm.st.route == HAL_ROUTE_SPEAKER && c.audio.jack);
	/* the headphones by hand: the plug pulled writes nothing either */
	act(ACT_SET_AUDIO_OUT, AUDIO_OUT_HEADPHONES);
	CHECK_AT(65, 15, 40, AUDIO_SINK_HEADPHONES);
	writes = fm.writes;
	fake_plug(3, false);
}

static void d_hand_hp(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_HEADPHONES);
	CHECK(fm.writes == writes && fm.st.route == HAL_ROUTE_HEADPHONES);
	/* "Auto" again: the plug is out, the speaker */
	act(ACT_SET_AUDIO_OUT, AUDIO_OUT_AUTO);
	CHECK_AT(65, 15, 40, AUDIO_SINK_SPEAKER);
	/* in while its events were lost */
	fake_plug_dropped(3, true);
}

static void d_dropped(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_HEADPHONES);
#ifdef BT_SINK
	/* Bluetooth headphones come: heard, the codec stays on the wired ones */
	writes = fm.writes;
	bt_headphones(true);
#endif
}

#ifdef BT_SINK
static void d_bt(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_BT);
	CHECK(fm.writes == writes && fm.st.route == HAL_ROUTE_HEADPHONES);
	/* the plug pulled under Bluetooth: the codec follows, Bluetooth heard */
	fake_plug(3, false);
}

static void d_bt_out(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_BT);
	CHECK(fm.st.route == HAL_ROUTE_SPEAKER);
	bt_headphones(false);
	fake_plug(3, true);
}

static void d_bt_gone(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_HEADPHONES);
}
#endif

static void d_remove(void)
{
	/* the switch goes with the plug in: the mixer's jack says (out) */
	fake_remove(3);
	fake_uevent("remove", 3);
}

static void d_gone(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_SPEAKER);
	CHECK(c.audio.has_jack && !c.audio.jack);
	/* the mixer's jack in: it is the plug while there is no switch */
	fm.st.jack = true;
	fm_raise();
}

static void d_mixer_jack(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_HEADPHONES);
	/* a switch comes back as event5, out: the uevents before the node */
	fake_sys(5, "4", BUS_HOST, false);
	fake_uevent("add", -1);
	fake_uevent("add", 5);
}

static void d_no_node(void)
{
	CHECK_AT(65, 15, 40, AUDIO_SINK_HEADPHONES);
	fake_node(5);		/* mdev made it: found by the retry */
	next_ms = 300;
}

static void d_back(void)
{
	/* the switch over the mixer's jack again (and not the USB plug or the
	 * lid saying in) */
	CHECK_AT(65, 15, 40, AUDIO_SINK_SPEAKER);
	CHECK(c.audio.has_jack && !c.audio.jack);
}

static const step_fn case_switch[] = {
	d_start, d_out, d_key_spk, d_in, d_key_hp, d_hand_spk, d_hand_spk_in, d_hand_hp, d_dropped,
#ifdef BT_SINK
	d_bt, d_bt_out, d_bt_gone,
#endif
	d_remove, d_gone, d_mixer_jack, d_no_node, d_back,
};

/* ---- case 5: a kernel without the switch: "auto" is the speaker ---------------- */

static void e_devices(void)
{
	fake_add(2, "1", BUS_HOST, true);	/* a lid only */
}

static void e_start(void)
{
	CHECK_AT(50, 30, 50, AUDIO_SINK_SPEAKER);
	CHECK(!c.audio.has_jack && !c.audio.headphones);
	/* another device comes, no switches */
	fake_add(4, "0", BUS_HOST, false);
	fake_uevent("add", 4);
	next_ms = 300;
}

static void e_end(void)
{
	CHECK_AT(50, 30, 50, AUDIO_SINK_SPEAKER);
	CHECK(!c.audio.has_jack);
}

static const step_fn case_no_switch[] = { e_start, e_end };

/* ---- case 6: the OGU's: no mixer jack, the switch comes after the start, in --- */

static void f_devices(void)
{
}

static void f_start(void)
{
	CHECK_AT(70, 25, 40, AUDIO_SINK_SPEAKER);
	CHECK(!c.audio.has_jack);
	fake_add(0, "4", BUS_HOST, true);
	fake_uevent("add", 0);
	next_ms = 300;
}

static void f_in(void)
{
	CHECK_AT(70, 25, 40, AUDIO_SINK_HEADPHONES);
	CHECK(fm.st.route == HAL_ROUTE_HEADPHONES && c.audio.has_jack && c.audio.jack);
	fake_plug(0, false);
}

static void f_out(void)
{
	CHECK_AT(70, 25, 40, AUDIO_SINK_SPEAKER);
	CHECK(fm.st.route == HAL_ROUTE_SPEAKER);
	/* the switch replaced at once, in: the new one's "add" comes while
	 * the old node is still open (its POLLHUP not read yet) */
	fake_remove(0);
	fake_add(6, "4", BUS_HOST, true);
	fake_uevent("remove", 0);
	fake_uevent("add", 6);
	next_ms = 300;
}

static void f_replaced(void)
{
	/* looked for again once the old one went: found */
	CHECK_AT(70, 25, 40, AUDIO_SINK_HEADPHONES);
	CHECK(c.audio.has_jack && c.audio.jack);
	fake_remove(6);
	fake_uevent("remove", 6);
}

static void f_gone(void)
{
	CHECK_AT(70, 25, 40, AUDIO_SINK_SPEAKER);
	CHECK(!c.audio.has_jack);
	/* another comes, its node never made while the retries last */
	fake_sys(7, "4", BUS_HOST, true);
	fake_uevent("add", 7);
	next_ms = 1300;		/* > RETRIES x RETRY_MS */
}

static void f_no_node(void)
{
	CHECK_AT(70, 25, 40, AUDIO_SINK_SPEAKER);
	fake_node(7);
	next_ms = 300;
}

static void f_retries_over(void)
{
	/* the retries are over: not found till the next uevent */
	CHECK_AT(70, 25, 40, AUDIO_SINK_SPEAKER);
	CHECK(!c.audio.has_jack);
	fake_uevent("add", 7);
	next_ms = 300;
}

static void f_found(void)
{
	CHECK_AT(70, 25, 40, AUDIO_SINK_HEADPHONES);
	CHECK(c.audio.has_jack && c.audio.jack);
}

static const step_fn case_later[] = {
	f_start, f_in, f_out, f_replaced, f_gone, f_no_node, f_retries_over, f_found,
};

/* ---- case 7: a codec that cannot switch; the clicks ------------------------------ */

/* The mixer writes since the last call, shown */
static int writes_since(int line)
{
	int n = fm.writes - writes;

	fprintf(stderr, "%s:%d: %d mixer write(s)\n", __FILE__, line, n);
	writes = fm.writes;
	return n;
}
#define WRITES() writes_since(__LINE__)

static void g_start(void)
{
	CHECK_AT(60, 20, 40, AUDIO_SINK_SPEAKER);
	/* plugged in, the switch fails: every write is a mixer event, none
	 * may try again */
	fm.route_fails = 1;
	writes = fm.writes;
	fm.st.jack = true;
	fm_raise();
	next_ms = 500;
}

static void g_failed(void)
{
	/* down to 20, the switch, the speaker's 60 back: once */
	CHECK(WRITES() == 3);
	CHECK_AT(60, 20, 40, AUDIO_SINK_SPEAKER);
	CHECK(fm.st.route == HAL_ROUTE_SPEAKER && c.audio.jack && !c.audio.headphones);
	/* another program meanwhile: the speaker's level, no switch tried */
	fm.st.volume = 50;
	fm_raise();
}

static void g_outside(void)
{
	CHECK(WRITES() == 0);
	CHECK_AT(50, 20, 40, AUDIO_SINK_SPEAKER);
	/* the plug out: where it plays, nothing to do */
	fm.st.jack = false;
	fm_raise();
}

static void g_out(void)
{
	CHECK(WRITES() == 0);
	CHECK_AT(50, 20, 40, AUDIO_SINK_SPEAKER);
	/* in again: tried again at once; the driver says it switched, the
	 * codec did not */
	fm.route_fails = 2;
	fm.st.jack = true;
	fm_raise();
}

static void g_in_again(void)
{
	CHECK(WRITES() == 3);
	CHECK_AT(50, 20, 40, AUDIO_SINK_SPEAKER);
	/* a key: the speaker's level, its write no retry */
	act(ACT_VOLUME_STEP, 5);
}

static void g_key(void)
{
	CHECK(WRITES() == 1);
	CHECK_AT(55, 20, 40, AUDIO_SINK_SPEAKER);
	CHECK_OSD("0:55");
	/* the headphones chosen: tried at once */
	fm.route_fails = 1;
	act(ACT_SET_AUDIO_OUT, AUDIO_OUT_HEADPHONES);
}

static void g_chosen(void)
{
	CHECK(WRITES() == 3);
	CHECK_AT(55, 20, 40, AUDIO_SINK_SPEAKER);
	CHECK(fm.st.route == HAL_ROUTE_SPEAKER);
	/* the codec can switch again; nothing happens for a while */
	fm.route_fails = 0;
	next_ms = 2100;		/* > SWITCH_RETRY_MS */
}

static void g_due(void)
{
	/* no timer of its own: still on the speaker */
	CHECK(WRITES() == 0);
	CHECK_AT(55, 20, 40, AUDIO_SINK_SPEAKER);
	/* a key: its mixer event tries again */
	act(ACT_VOLUME_STEP, -5);
}

static void g_switched(void)
{
	CHECK_AT(50, 20, 40, AUDIO_SINK_HEADPHONES);
	CHECK(fm.st.route == HAL_ROUTE_HEADPHONES);
	CHECK_OSD("0:50");
	/* the speaker's row while the headphones are heard: no click */
	atomic_store(&clicks, 0);
	act(ACT_SET_SINK_VOLUME, ACT_SINK_VOLUME_ARG(AUDIO_SINK_SPEAKER, 45));
	next_ms = 100;
}

static void g_no_click(void)
{
	CHECK(atomic_load(&clicks) == 0);
	CHECK_AT(45, 20, 40, AUDIO_SINK_HEADPHONES);
	/* the headphones' row: a click at their level */
	act(ACT_SET_SINK_VOLUME, ACT_SINK_VOLUME_ARG(AUDIO_SINK_HEADPHONES, 25));
	next_ms = 100;
}

static void g_click(void)
{
	CHECK(atomic_load(&clicks) > 0);
	CHECK_AT(45, 25, 40, AUDIO_SINK_HEADPHONES);
}

static const step_fn case_no_switch_codec[] = {
	g_start, g_failed, g_outside, g_out, g_in_again, g_key, g_chosen, g_due, g_switched, g_no_click,
	g_click,
};

/*
 * Interface sounds while a game starts and runs (services/sound.c,
 * sound_quiet()): the device is never held then, so the game opening it
 * finds it free (2026-11-29: a volume step's click held it for a second
 * and Syberia, starting, played into the unheard loopback). Through the
 * real thread with the counting device:
 *   - a click opens the device and keeps it (a second);
 *   - sound_quiet(true) returns with it closed, also when called while a
 *     click is being written;
 *   - no click opens it while quiet; one after sound_quiet(false) does.
 */
static bool wait_clicks(int n, int ms)
{
	for (; ms > 0 && atomic_load(&clicks) < n; ms -= 5)
		usleep(5000);
	return atomic_load(&clicks) >= n;
}

static void test_sound_quiet(void)
{
	struct platform pf = { .name = "test", .pcm = { &fake_pcm, NULL } };
	int n;

	atomic_store(&clicks, 0);
	atomic_store(&fp_open_now, 0);
	atomic_store(&fp_write_ms, 0);
	sound_start(&pf);
	sound_play(SOUND_VOLUME);
	CHECK(wait_clicks(1, 1000));
	usleep(50000);
	CHECK(atomic_load(&fp_open_now) == 1);		/* kept for the next one */
	sound_quiet(true);
	CHECK(atomic_load(&fp_open_now) == 0);		/* down when it returns */
	n = atomic_load(&clicks);
	sound_play(SOUND_VOLUME);
	usleep(200000);
	CHECK(atomic_load(&clicks) == n && atomic_load(&fp_open_now) == 0);
	sound_quiet(false);
	sound_play(SOUND_VOLUME);
	CHECK(wait_clicks(n + 1, 1000));
	usleep(20000);
	CHECK(atomic_load(&fp_open_now) == 1);
	/* quiet while a click is being written: back only once it is down */
	atomic_store(&fp_write_ms, 150);
	n = atomic_load(&clicks);
	sound_play(SOUND_VOLUME);
	usleep(30000);					/* the write has begun */
	sound_quiet(true);
	CHECK(atomic_load(&fp_open_now) == 0);
	atomic_store(&fp_write_ms, 0);
	sound_quiet(false);
	sound_stop();
	CHECK(atomic_load(&fp_open_now) == 0);
}

int main(void)
{
	char saved[1024];

	test_sound_quiet();

	run_case("volume=40\naudio_out=speaker\n", (struct hal_mixer_state){ .volume = 80, .has_route = true },
		 NULL, case_old, sizeof(case_old) / sizeof(case_old[0]), saved, sizeof(saved));
	/* the levels are in the file as they were left */
#ifdef BT_SINK
	CHECK(strstr(saved, "volume=60\n") && strstr(saved, "volume_headphones=20\n") &&
	      strstr(saved, "volume_bt=70\n"));
#else
	CHECK(strstr(saved, "volume=45\n") && strstr(saved, "volume_headphones=35\n") &&
	      strstr(saved, "volume_bt=40\n"));
#endif
	run_case(NULL, (struct hal_mixer_state){ .volume = 50, .has_route = true, .has_jack = true }, NULL,
		 case_none,
		 sizeof(case_none) / sizeof(case_none[0]), saved, sizeof(saved));
	CHECK(!strstr(saved, "volume_bt=") && strstr(saved, "volume_headphones=15\n"));
	run_case("volume=30\nvolume_headphones=50\nvolume_bt=70\naudio_out=headphones\n",
		 (struct hal_mixer_state){ .volume = 90, .has_route = true }, NULL, case_apart,
		 sizeof(case_apart) / sizeof(case_apart[0]), saved, sizeof(saved));
	run_case("volume=60\nvolume_headphones=20\nvolume_bt=40\n",
		 (struct hal_mixer_state){ .volume = 60, .has_route = true, .has_jack = true }, d_devices,
		 case_switch, sizeof(case_switch) / sizeof(case_switch[0]), saved, sizeof(saved));
	CHECK(strstr(saved, "volume=65\n") && strstr(saved, "volume_headphones=15\n") &&
	      strstr(saved, "audio_out=auto\n"));
	run_case("volume=50\nvolume_headphones=30\n", (struct hal_mixer_state){ .volume = 50, .has_route = true },
		 e_devices, case_no_switch, sizeof(case_no_switch) / sizeof(case_no_switch[0]), saved,
		 sizeof(saved));
	run_case("volume=70\nvolume_headphones=25\nvolume_bt=40\naudio_out=auto\n",
		 (struct hal_mixer_state){ .volume = 70, .has_route = true }, f_devices, case_later,
		 sizeof(case_later) / sizeof(case_later[0]), saved, sizeof(saved));
	run_case("volume=60\nvolume_headphones=20\nvolume_bt=40\n",
		 (struct hal_mixer_state){ .volume = 60, .has_route = true, .has_jack = true }, NULL,
		 case_no_switch_codec, sizeof(case_no_switch_codec) / sizeof(case_no_switch_codec[0]), saved,
		 sizeof(saved));
	CHECK(strstr(saved, "volume=45\n") && strstr(saved, "volume_headphones=25\n") &&
	      strstr(saved, "audio_out=headphones\n"));
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	printf("test_audio: ok\n");
	return 0;
}
