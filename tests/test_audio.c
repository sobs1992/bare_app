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
 *   - Bluetooth coming or going never writes the mixer.
 * The settings files: one of old ("volume" only: the same level for all
 * three, the new keys written), none (all at what the mixer has, nothing
 * written), all three set apart.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include "core/bus.h"
#include "core/mainloop.h"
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
	fm.st.route = r;
	fm_record();
	return 0;
}
static void fm_close(void *h) { (void)h; }

static const struct hal_mixer_ops fake_mixer = {
	.name = "fake", .open = fm_open, .fd = fm_fd, .read = fm_read, .set_volume = fm_set_volume,
	.set_route = fm_set_route, .close = fm_close,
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

static void next_step(void *ud)
{
	(void)ud;
	steps[step]();
	if (++step == nsteps)
		mainloop_quit(loop);
	else
		mainloop_add_timer(loop, 30, 0, next_step, NULL);
}

/*
 * One case: the settings file with text (NULL: none), the mixer at start;
 * the steps; then the file as it was saved into saved (its text)
 */
static void run_case(const char *text, struct hal_mixer_state start, const step_fn *s, unsigned n,
		     char *saved, size_t size)
{
	struct platform pf = { .name = "test", .mixer = { &fake_mixer, NULL } };
	struct control_env env;
	FILE *f;
	size_t len;

	snprintf(dir, sizeof(dir), "%s/test_audio.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	CHECK(mkdtemp(dir) != NULL);
	snprintf(conf, sizeof(conf), "%s/bare_app.conf", dir);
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
	unlink(conf);
	rmdir(dir);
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

int main(void)
{
	char saved[1024];

	run_case("volume=40\naudio_out=speaker\n", (struct hal_mixer_state){ .volume = 80, .has_route = true },
		 case_old, sizeof(case_old) / sizeof(case_old[0]), saved, sizeof(saved));
	/* the levels are in the file as they were left */
#ifdef BT_SINK
	CHECK(strstr(saved, "volume=60\n") && strstr(saved, "volume_headphones=20\n") &&
	      strstr(saved, "volume_bt=70\n"));
#else
	CHECK(strstr(saved, "volume=45\n") && strstr(saved, "volume_headphones=35\n") &&
	      strstr(saved, "volume_bt=40\n"));
#endif
	run_case(NULL, (struct hal_mixer_state){ .volume = 50, .has_route = true, .has_jack = true }, case_none,
		 sizeof(case_none) / sizeof(case_none[0]), saved, sizeof(saved));
	CHECK(!strstr(saved, "volume_bt=") && strstr(saved, "volume_headphones=15\n"));
	run_case("volume=30\nvolume_headphones=50\nvolume_bt=70\naudio_out=headphones\n",
		 (struct hal_mixer_state){ .volume = 90, .has_route = true }, case_apart,
		 sizeof(case_apart) / sizeof(case_apart[0]), saved, sizeof(saved));
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	printf("test_audio: ok\n");
	return 0;
}
