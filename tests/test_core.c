/* Host unit tests for the toolkit independent core. */
#include <fcntl.h>
#include <math.h>
#include <sys/file.h>
#include <signal.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/bus.h"
#include "core/frametimes.h"
#include "hal/platform.h"
#include "drivers/pcm_alsa.h"
#include "games/game_proc.h"
#include "games/game_msgq.h"
#include <sys/socket.h>
#include "core/remap.h"
#include "stream/rtp.h"
#include "stream/ts.h"
#include "stream/mp2.h"
#include "stream/session.h"
#include "core/input.h"
#include "core/joystick.h"
#include "core/mainloop.h"
#include "core/motion.h"
#include "core/msgq.h"
#include "core/uevent.h"
#include "core/volume.h"
#include "drivers/blit.h"
#include "media/mailbox.h"
#include "games/game.h"
#ifdef CONFIG_GAMES
#include <sys/wait.h>
#include "games/game_errors.h"
#endif
#include "gui/action.h"
#ifdef CONFIG_GAME_WINE
#include <pwd.h>
#include <sys/stat.h>
#endif
#include "gui/control/control.h"
#include "gui/ctx.h"
#include "services/config.h"
#ifdef CONFIG_SCREEN_BATTERY
#include <sys/stat.h>
#include "services/battlog.h"
#include "gui/view/core/battgraph.h"
#endif
#ifdef CONFIG_SYSMON
#include <sys/stat.h>
#include "services/sysmon.h"
#ifdef CONFIG_SCREEN_TASKS
#include "core/util.h"
#include "services/tasks.h"
#endif
#endif
#ifdef CONFIG_SCREEN_FILES
#include <errno.h>
#include <sys/stat.h>
#include "services/files.h"
#endif
#if defined(CONFIG_WIFI) && defined(CONFIG_PLATFORM_OGA)
#include "drivers/wifi_wpa.h"
#endif
#ifdef CONFIG_INPUT_IMU
#include "drivers/input_imu.h"
#endif

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define NEAR(a, b) (fabsf((a) - (b)) < 1e-3f)

/* A stick with a square gate, off center, each half axis its own reach:
 * the farthest point it reaches at angle a (radians) */
static void square_stick(float a, float *x, float *y)
{
	float cx = cosf(a), cy = sinf(a), m = fmaxf(fabsf(cx), fabsf(cy));

	cx /= m;
	cy /= m;
	*x = 0.1f + cx * (cx < 0 ? 0.6f : 0.8f);
	*y = -0.05f + cy * (cy < 0 ? 0.9f : 0.7f);
}

static void test_joystick(void)
{
	/* OGA rev 1.1 X axis: 172..772 */
	struct joy_axis_cal c = { .min = 172, .max = 772 };
	struct joy_stick_cal sc, back;
	struct joy_cal_rec rec;
	char buf[400];
	float x, y, a;
	int i;

	CHECK(NEAR(joy_linear(&c, 472), 0));
	CHECK(NEAR(joy_linear(&c, 772), 1));
	CHECK(NEAR(joy_linear(&c, 172), -1));
	CHECK(NEAR(joy_linear(&c, 900), 1));		/* clamped */
	CHECK(NEAR(joy_linear(&c, 622), 0.5f));
	c.invert = true;
	CHECK(NEAR(joy_linear(&c, 772), -1));

	/* no calibration: from the rest position to the range's ends */
	joy_stick_default(&sc, 0.2f, 0);
	joy_stick_apply(&sc, 0.1f, 0, 0.2f, 0, &x, &y);
	CHECK(NEAR(x, 0) && NEAR(y, 0));
	joy_stick_apply(&sc, 0.1f, 0, 1, 0, &x, &y);
	CHECK(NEAR(x, 1) && NEAR(y, 0));
	joy_stick_apply(&sc, 0.1f, 0, -1, 0, &x, &y);
	CHECK(NEAR(x, -1));
	joy_stick_apply(&sc, 0.1f, 0, 0.25f, 0.05f, &x, &y);	/* round dead zone */
	CHECK(NEAR(x, 0) && NEAR(y, 0));
	joy_stick_apply(&sc, 0.1f, 0, 0.2f, 0.5f, &x, &y);	/* half way down */
	CHECK(NEAR(x, 0) && NEAR(y, 0.4f / 0.9f));

	/* calibration: rest position, then turned along the edge twice */
	joy_cal_begin(&rec, 0.1f, -0.05f);
	CHECK(joy_cal_covered(&rec) == 0);
	for (i = 0; i < 60; i++) {
		square_stick((float)i * 0.07f, &x, &y);
		joy_cal_add(&rec, x, y);
	}
	CHECK(joy_cal_covered(&rec) < JOY_SECTORS);	/* not all the way round yet */
	CHECK(!joy_cal_finish(&rec, &sc));
	for (; i < 200; i++) {
		square_stick((float)i * 0.07f, &x, &y);
		joy_cal_add(&rec, x, y);
	}
	CHECK(joy_cal_covered(&rec) == JOY_SECTORS);
	CHECK(joy_cal_finish(&rec, &sc));
	/* the edge is now the unit circle everywhere, the rest position 0 */
	for (a = 0; a < 6.28f; a += 0.1f) {
		square_stick(a, &x, &y);
		joy_stick_apply(&sc, 0.15f, 0, x, y, &x, &y);
		CHECK(fabsf(hypotf(x, y) - 1) < 0.02f);
	}
	joy_stick_apply(&sc, 0.15f, 0, 0.1f, -0.05f, &x, &y);
	CHECK(NEAR(x, 0) && NEAR(y, 0));
	/* straight right and straight up stay so */
	joy_stick_apply(&sc, 0.15f, 0, 0.9f, -0.05f, &x, &y);
	CHECK(NEAR(x, 1) && NEAR(y, 0));
	joy_stick_apply(&sc, 0.15f, 0, 0.1f, -0.95f, &x, &y);
	CHECK(NEAR(x, 0) && NEAR(y, -1));

	/* the lower half of the dead zone wider: 0.25 straight down, 0.15 at the sides */
	joy_stick_default(&sc, 0, 0);
	CHECK(NEAR(joy_stick_apply(&sc, 0.15f, 0.25f, 0, 0.2f, &x, &y), 0.2f));
	CHECK(NEAR(x, 0) && NEAR(y, 0));			/* down: inside */
	joy_stick_apply(&sc, 0.15f, 0.25f, 0, -0.2f, &x, &y);	/* up: out */
	CHECK(NEAR(x, 0) && NEAR(y, -0.05f / 0.85f));
	joy_stick_apply(&sc, 0.15f, 0.25f, 0.2f, 0, &x, &y);	/* the side: out */
	CHECK(NEAR(x, 0.05f / 0.85f) && NEAR(y, 0));
	joy_stick_apply(&sc, 0.15f, 0.25f, 0, 0.3f, &x, &y);	/* continuous at its edge */
	CHECK(NEAR(x, 0) && NEAR(y, 0.05f / 0.75f));
	joy_stick_apply(&sc, 0.15f, 0.25f, 0, 1, &x, &y);
	CHECK(NEAR(y, 1));
	/* 45 degrees down: sin^2 = 0.5, 0.2 wide */
	joy_stick_apply(&sc, 0.15f, 0.25f, 0.19f * 0.7071f, 0.19f * 0.7071f, &x, &y);
	CHECK(NEAR(x, 0) && NEAR(y, 0));
	joy_stick_apply(&sc, 0.15f, 0.25f, 0.21f * 0.7071f, 0.21f * 0.7071f, &x, &y);
	CHECK(x > 0 && y > 0);
	{
		float x2, y2;

		/* narrower than the round one, or none: round */
		joy_stick_apply(&sc, 0.15f, 0.1f, 0.1f, 0.12f, &x, &y);
		joy_stick_apply(&sc, 0.15f, 0, 0.1f, 0.12f, &x2, &y2);
		CHECK(NEAR(x, x2) && NEAR(y, y2) && x > 0);
	}

	/* the touch filter, a reading every 10 ms */
	{
		struct joy_touch tf = { 0 };
		unsigned long long t = 1000;
		unsigned wait;
		int i;

		/* a touch: out to 0.4 for 90 ms, back: never passed */
		for (i = 0; i < 9; i++, t += 10) {
			CHECK(!joy_touch_update(&tf, t, 0.4f, true, &wait));
			CHECK(wait == JOY_TOUCH_MS - 10 * (unsigned)i);
		}
		CHECK(joy_touch_update(&tf, t, 0.1f, false, &wait) && wait == 0);
		/* out again: the time counts from here, not from the touch before */
		CHECK(!joy_touch_update(&tf, t += 10, 0.3f, true, &wait) && wait == JOY_TOUCH_MS);
		/* held out: passes at JOY_TOUCH_MS (the timer asks with the same reading) */
		CHECK(!joy_touch_update(&tf, t + JOY_TOUCH_MS - 1, 0.3f, true, &wait) && wait == 1);
		CHECK(joy_touch_update(&tf, t += JOY_TOUCH_MS, 0.3f, true, &wait) && wait == 0);
		/* and keeps passing while out, even close to the dead zone */
		CHECK(joy_touch_update(&tf, t += 10, 0.16f, true, &wait) && wait == 0);
		CHECK(joy_touch_update(&tf, t += 10, 0, false, &wait));
		/* pushed far: at once */
		CHECK(!joy_touch_update(&tf, t += 10, 0.3f, true, &wait));
		CHECK(joy_touch_update(&tf, t += 10, JOY_TOUCH_FAST, true, &wait) && wait == 0);
		CHECK(joy_touch_update(&tf, t += 10, 0, false, &wait));
		CHECK(joy_touch_update(&tf, t += 10, 1, true, &wait));
	}

	/* sensitivity: scaled, cut at the edge in the same direction */
	x = 0.3f, y = -0.4f;
	joy_stick_gain(1.5f, &x, &y);
	CHECK(NEAR(x, 0.45f) && NEAR(y, -0.6f));
	x = 0.6f, y = 0.8f;
	joy_stick_gain(2, &x, &y);
	CHECK(NEAR(x, 0.6f) && NEAR(y, 0.8f));
	x = 1, y = 0;
	joy_stick_gain(0.5f, &x, &y);
	CHECK(NEAR(x, 0.5f) && NEAR(y, 0));

	/* snap-back, a reading every 10 ms */
	{
		struct joy_snap sn = { 0 };
		unsigned long long t = 0;
		int i;
		bool held = false;

		/* held down, let go: 1 -> 0.3 in 40 ms, then creeping to 0 */
		for (i = 0; i < 20; i++, t += 10)
			CHECK(!joy_snap_update(&sn, t, 1));
		CHECK(!joy_snap_update(&sn, t += 10, 0.8f));
		CHECK(!joy_snap_update(&sn, t += 10, 0.6f));
		joy_snap_update(&sn, t += 10, 0.45f);
		CHECK(joy_snap_update(&sn, t += 10, 0.3f));	/* fell fast: at rest */
		for (i = 0; i < 100; i++)			/* the slow creep stays at rest */
			CHECK(joy_snap_update(&sn, t += 10, 0.3f - 0.003f * (float)i));
		CHECK(joy_snap_update(&sn, t += 10, 0.05f));	/* noise near the low */
		CHECK(!joy_snap_update(&sn, t += 10, 0.5f));	/* pushed out again */

		/* brought back slowly by hand: never "at rest" early */
		for (i = 0; i < 20; i++, t += 10)
			joy_snap_update(&sn, t, 1);
		for (i = 0; i <= 100; i++)
			held |= joy_snap_update(&sn, t += 10, 1 - 0.01f * (float)i);
		CHECK(!held);

		/* flicked across: at rest a moment, then the other side counts */
		for (i = 0; i < 20; i++, t += 10)
			joy_snap_update(&sn, t, 1);
		CHECK(joy_snap_update(&sn, t += 10, 0.1f));
		CHECK(!joy_snap_update(&sn, t += 10, 0.9f));
	}
	x = y = 0;
	joy_stick_gain(2, &x, &y);
	CHECK(x == 0 && y == 0);

	/* settings file text */
	CHECK(joy_stick_format(&sc, buf, sizeof(buf)) > 0);
	CHECK(joy_stick_parse(buf, &back));
	CHECK(NEAR(back.cx, sc.cx) && NEAR(back.yp, sc.yp) && NEAR(back.edge[5], sc.edge[5]));
	CHECK(!joy_stick_parse("0 0 1 1 1", &back));
	CHECK(!joy_stick_parse("", &back));

	CHECK(joy_direction(0, 0.6f, 0.5f, 0.3f) == 1);
	CHECK(joy_direction(1, 0.4f, 0.5f, 0.3f) == 1);		/* hysteresis holds */
	CHECK(joy_direction(1, 0.2f, 0.5f, 0.3f) == 0);
	CHECK(joy_direction(0, 0.4f, 0.5f, 0.3f) == 0);
	CHECK(joy_direction(1, -0.6f, 0.5f, 0.3f) == -1);	/* flick to the other side */
	CHECK(joy_direction(-1, -0.4f, 0.5f, 0.3f) == -1);
}

static void test_frametimes(void)
{
	static struct frametimes f;
	uint64_t t[FRAMETIMES_MAX];
	struct frametimes_summary s;
	unsigned n, i;
	uint64_t us = 1000000;

	frametimes_reset(&f);
	CHECK(frametimes_last(&f, t, FRAMETIMES_MAX) == 0);
	frametimes_summarize(t, 0, 0, 0, &s);
	CHECK(s.frames == 0 && s.fps_x10 == -1);
	/* 2000 frames at 30 fps (33.333 ms), one 200 ms stall, the ring keeps the last 1024 */
	for (i = 0; i < 2000; i++) {
		us += i == 1990 ? 200000 : 33333;
		frametimes_add(&f, us);
	}
	n = frametimes_last(&f, t, FRAMETIMES_MAX);
	CHECK(n == FRAMETIMES_MAX);
	CHECK(t[n - 1] == us);
	for (i = 1; i < n; i++)
		CHECK(t[i] > t[i - 1]);
	frametimes_summarize(t, n, us - 1000000, 0, &s);	/* the last second */
	CHECK(s.frames >= 25 && s.frames <= 27);
	CHECK(s.median_us == 33333);
	CHECK(s.worst_us == 200000);
	CHECK(s.hitches == 1);
	CHECK(s.fps_x10 >= 240 && s.fps_x10 <= 270);
	/* the same with 200 ms as a pause (a still picture): no hitch, 30 fps */
	frametimes_summarize(t, n, us - 1000000, 150000, &s);
	CHECK(s.idle_us == 200000);
	CHECK(s.hitches == 0 && s.worst_us == 33333);
	CHECK(s.fps_x10 >= 299 && s.fps_x10 <= 301);
	CHECK(frametimes_is_hitch(70000, 33333));
	CHECK(!frametimes_is_hitch(20000, 5000));	/* short ones never are */
	n = frametimes_last(&f, t, 10);
	CHECK(n == 10 && t[9] == us);
}

/* A stick's position for the game: every mode, through gp_remap_stick() */
static void test_remap_stick(void)
{
	static const struct {
		const char *controls;	/* the game's */
		int stick;
		float x, y;		/* the device's */
		float gx, gy;		/* what the game gets */
	} cells[] = {
		/* no controls, the default ones: as it is, every reach */
		{ NULL,                0,  0.3f, -0.4f,  0.3f, -0.4f },
		{ "",                  0,  0.3f, -0.4f,  0.3f, -0.4f },
		{ "",                  1, -1,     0,    -1,     0    },
		{ "",                  0,  0,     0,     0,     0    },
		/* inverted only: the sign, not the reach */
		{ "ly=invert",         0,  0.3f, -0.4f,  0.3f,  0.4f },
		{ "rx=invert",         1,  0.6f,  0.8f, -0.6f,  0.8f },
		{ "rx=invert",         0,  0.6f,  0.8f,  0.6f,  0.8f },	/* the other stick's */
		/* slower: the whole reach, the direction kept */
		{ "lsens=50",          0,  0.6f,  0.8f,  0.3f,  0.4f },
		{ "lsens=50",          0,  0.1f,  0,     0.05f, 0    },
		{ "lsens=50",          1,  0.6f,  0.8f,  0.6f,  0.8f },	/* the left one's only */
		{ "rsens=70",          1, -0.6f,  0.8f, -0.42f, 0.56f },
		/* faster: a lighter push is the full one, the edge stays the edge */
		{ "lsens=200",         0,  0.3f,  0.4f,  0.6f,  0.8f },
		{ "lsens=200",         0,  0.6f,  0.8f,  0.6f,  0.8f },
		{ "lsens=200",         0,  1,     0,     1,     0    },
		{ "lsens=150",         0, -0.6f, -0.8f, -0.6f, -0.8f },
		{ "rsens=150",         1,  0.2f,  0,     0.3f,  0    },
		{ "lsens=200",         0,  0,     0,     0,     0    },
		/* both: inverted, then times it */
		{ "lx=invert,lsens=50", 0, 0.6f,  0.8f, -0.3f,  0.4f },
		{ "ry=invert,rsens=200", 1, 0.3f, 0.4f,  0.6f, -0.8f },
	};
	unsigned i;

	for (i = 0; i < sizeof(cells) / sizeof(cells[0]); i++) {
		struct gp_remap m;
		float x, y;

		if (cells[i].controls)
			CHECK(gp_remap_parse(&m, cells[i].controls) == 0);
		gp_remap_stick(cells[i].controls ? &m : NULL, cells[i].stick, cells[i].x, cells[i].y, &x, &y);
		if (!NEAR(x, cells[i].gx) || !NEAR(y, cells[i].gy))
			fprintf(stderr, "remap stick cell %u (%s): %.3f %.3f\n", i,
				cells[i].controls ? cells[i].controls : "NULL", x, y);
		CHECK(NEAR(x, cells[i].gx) && NEAR(y, cells[i].gy));
	}
}

static void test_remap(void)
{
	struct gp_remap m;
	char buf[64];

	gp_remap_reset(&m);
	CHECK(gp_remap_is_default(&m));
	CHECK(gp_remap_format(&m, buf, sizeof(buf)) && !strcmp(buf, ""));
	CHECK(gp_remap_parse(&m, "a=b,b=a,x=-") == 0);
	CHECK(gp_remap_apply(&m, GP_A) == GP_B && gp_remap_apply(&m, GP_B) == GP_A);
	CHECK(gp_remap_apply(&m, GP_X) == GP_NONE && gp_remap_apply(&m, GP_Y) == GP_Y);
	CHECK(gp_remap_format(&m, buf, sizeof(buf)) && !strcmp(buf, "a=b,b=a,x=-"));
	CHECK(!gp_remap_format(&m, buf, 8));	/* too small: cut at a pair */
	CHECK(!strcmp(buf, "a=b,b=a"));
	/* unknown names are skipped, the rest is kept */
	CHECK(gp_remap_parse(&m, "a=zz,qq=b,l1=r1,") == -1);
	CHECK(gp_remap_apply(&m, GP_A) == GP_A && gp_remap_apply(&m, GP_L1) == GP_R1);
	CHECK(gp_remap_parse(&m, NULL) == 0 && gp_remap_is_default(&m));
	/* inverted axes: the value the other way round, the left stick's
	 * directions swapped with them */
	CHECK(gp_remap_parse(&m, "a=b,ly=invert,rx=invert") == 0 && !gp_remap_is_default(&m));
	CHECK(m.invert == (GP_BIT(GP_AXIS_LY) | GP_BIT(GP_AXIS_RX)));
	CHECK(gp_remap_axis(&m, GP_AXIS_LY, 0.5f) == -0.5f && gp_remap_axis(&m, GP_AXIS_LX, 0.5f) == 0.5f);
	CHECK(gp_remap_axis(&m, GP_AXIS_RX, -1) == 1 && gp_remap_axis(&m, GP_AXIS_RY, -1) == -1);
	CHECK(gp_remap_stick_dir(&m, GP_UP) == GP_DOWN && gp_remap_stick_dir(&m, GP_DOWN) == GP_UP);
	CHECK(gp_remap_stick_dir(&m, GP_LEFT) == GP_LEFT && gp_remap_stick_dir(&m, GP_A) == GP_A);
	CHECK(gp_remap_format(&m, buf, sizeof(buf)) && !strcmp(buf, "a=b,ly=invert,rx=invert"));
	CHECK(gp_remap_parse(&m, "lx=invert") == 0 && gp_remap_stick_dir(&m, GP_RIGHT) == GP_LEFT);
	CHECK(gp_remap_parse(&m, "ly=on,ry=invert") == -1 && m.invert == GP_BIT(GP_AXIS_RY));
	m.invert = 0;
	CHECK(gp_remap_is_default(&m));
	/* the motion sensor: on, off or the game's; its sensitivity in tenths */
	CHECK(!gp_remap_gyro(&m, false) && gp_remap_gyro(&m, true));
	CHECK(gp_remap_gyro_sens(&m) == GP_GYRO_SENS_DEFAULT / 10.0f);
	CHECK(gp_remap_gyro_sens(NULL) == GP_GYRO_SENS_DEFAULT / 10.0f && gp_remap_gyro(NULL, true));
	CHECK(gp_remap_parse(&m, "gyro=on,gyrosens=3.5") == 0 && !gp_remap_is_default(&m));
	CHECK(gp_remap_gyro(&m, false) && m.gyro_sens == 35);
	CHECK(gp_remap_format(&m, buf, sizeof(buf)) && !strcmp(buf, "gyro=on,gyrosens=3.5"));
	CHECK(gp_remap_parse(&m, "gyro=off") == 0 && !gp_remap_gyro(&m, true));
	CHECK(gp_remap_format(&m, buf, sizeof(buf)) && !strcmp(buf, "gyro=off"));
	CHECK(gp_remap_parse(&m, "gyro=maybe,gyrosens=99,gyrosens=x") == -1 && gp_remap_is_default(&m));

	/* a stick's sensitivity: kept as percent, only off the default */
	CHECK(gp_remap_parse(&m, "lsens=150,rsens=70") == 0 && !gp_remap_is_default(&m));
	CHECK(m.stick_sens[0] == 150 && m.stick_sens[1] == 70);
	CHECK(gp_remap_format(&m, buf, sizeof(buf)) && !strcmp(buf, "lsens=150,rsens=70"));
	CHECK(gp_remap_parse(&m, "a=b,ly=invert,rsens=50,gyro=on") == 0);
	CHECK(gp_remap_format(&m, buf, sizeof(buf)) && !strcmp(buf, "a=b,ly=invert,rsens=50,gyro=on"));
	CHECK(gp_remap_parse(&m, "lsens=100") == 0 && gp_remap_is_default(&m));
	CHECK(gp_remap_format(&m, buf, sizeof(buf)) && !strcmp(buf, ""));
	CHECK(gp_remap_parse(&m, "lsens=45,rsens=205,lsens=x,rsens=1.5,lsens=") == -1);
	CHECK(gp_remap_is_default(&m));
	CHECK(gp_remap_parse(&m, "lsens=50,rsens=200") == 0 && m.stick_sens[0] == GP_STICK_SENS_MIN &&
	      m.stick_sens[1] == GP_STICK_SENS_MAX);
	test_remap_stick();
}

/* n samples of a turn (deg/s) at 1 kHz, the accelerometer at 'up' */
static void motion_turn(struct motion *m, float wx, float wy, float wz, const float up[3], int n)
{
	const float bias[3] = { 0.4f, -0.2f, 0.1f };

	for (int i = 0; i < n; i++) {
		float g[3] = { wx + bias[0], wy + bias[1], wz + bias[2] };

		/* the noise of the real sensor, about 0.15 deg/s */
		g[0] += (float)((i * 7919 % 13) - 6) * 0.04f;
		g[1] += (float)((i * 104729 % 11) - 5) * 0.04f;
		motion_feed(m, g, up, 0.001f);
	}
}

static void test_motion(void)
{
	const float z_up[3] = { 0, 0, 1 }, y_up[3] = { 0, 1, 0 };
	struct motion_cal c, c2;
	struct motion m;
	struct motion_rec r;
	float x, y, right[3], bias[3];
	char buf[128];

	/* lying still: the bias is measured, nothing is turned */
	motion_init(&m);
	motion_turn(&m, 0, 0, 0, z_up, 900);
	CHECK(!m.bias_known);
	motion_turn(&m, 0, 0, 0, z_up, 200);
	CHECK(m.bias_known && m.still && fabsf(m.bias[0] - 0.4f) < 0.02f && fabsf(m.bias[2] - 0.1f) < 0.02f);
	motion_take(&m, &x, &y);
	motion_turn(&m, 0, 0, 0, z_up, 500);
	motion_take(&m, &x, &y);
	CHECK(fabsf(x) < 0.05f && y == 0);

	/* turned left about "up" by 30 degrees: x goes left; no up and down
	 * without the calibration */
	motion_turn(&m, 0, 0, 60, z_up, 500);
	motion_take(&m, &x, &y);
	CHECK(fabsf(x + 30) < 1 && y == 0);
	/* the same with the device upright (the sensor's y up) */
	motion_init(&m);
	motion_turn(&m, 0, 0, 0, y_up, 1100);
	motion_turn(&m, 0, -40, 0, y_up, 500);
	motion_take(&m, &x, &y);
	CHECK(fabsf(x - 20) < 1);
	/* a slow steady turn of a device lying still is not a new zero */
	motion_turn(&m, 0, 3, 0, y_up, 1100);
	CHECK(fabsf(m.bias[1] + 0.2f) < 0.05f);

	/* calibrated right = sensor x: the top towards the player looks down */
	c = (struct motion_cal){ .axes_set = true, .right = { 2, 0, 0 } };
	motion_set_cal(&m, &c);
	CHECK(m.cal.axes_set && m.cal.right[0] == 1);
	motion_take(&m, &x, &y);
	motion_turn(&m, 20, 0, 0, y_up, 500);
	motion_take(&m, &x, &y);
	CHECK(fabsf(y - 10) < 1 && fabsf(x) < 0.5f);

	/* small turns are smoothed, not lost */
	motion_take(&m, &x, &y);
	motion_turn(&m, 0, 1, 0, y_up, 1000);
	motion_turn(&m, 0, 0, 0, y_up, 100);
	motion_take(&m, &x, &y);
	CHECK(fabsf(x + 1) < 0.15f);

	/* the calibration: still, then a tilt about the sensor's x */
	motion_rec_begin(&r);
	CHECK(motion_rec_still(&r, (float[]){ 0.4f, -0.2f, 0.1f }, z_up));
	CHECK(motion_rec_still(&r, (float[]){ 0.5f, -0.1f, 0.1f }, z_up));
	CHECK(!motion_rec_still(&r, (float[]){ 9, 0, 0 }, z_up));
	CHECK(motion_rec_bias(&r, bias) && fabsf(bias[0] - 9.9f / 3) < 1e-3f);
	motion_rec_tilt_begin(&r, y_up);
	for (int i = 0; i < 1000; i++)
		x = motion_rec_tilt(&r, (float[]){ 30.4f, 2, 0.1f }, (float[]){ 0.4f, 0, 0.1f }, 0.001f);
	CHECK(fabsf(x - 30) < 0.01f);
	CHECK(motion_rec_right(&r, right) && fabsf(right[0] - 1) < 1e-3f);
	motion_rec_tilt_begin(&r, y_up);
	for (int i = 0; i < 1000; i++)
		motion_rec_tilt(&r, (float[]){ 2, 40, 0 }, (float[]){ 0, 0, 0 }, 0.001f);
	CHECK(!motion_rec_right(&r, right));	/* turned about "up" */

	/* kept as text */
	c = (struct motion_cal){ .bias_set = true, .bias = { 0.5f, -1, 0 }, .axes_set = true,
				 .right = { 0, 0, -1 } };
	CHECK(motion_cal_format(&c, buf, sizeof(buf)) > 0);
	CHECK(!strcmp(buf, "bias 0.5000 -1.0000 0.0000 right 0.0000 0.0000 -1.0000"));
	CHECK(motion_cal_parse(buf, &c2) && c2.bias_set && c2.axes_set && c2.bias[1] == -1 &&
	      c2.right[2] == -1);
	CHECK(motion_cal_parse(" right 0 3 0\n", &c2) && !c2.bias_set && c2.right[1] == 1);
	CHECK(!motion_cal_parse("bias 1 2", &c2) && !motion_cal_parse("right 0 0 0", &c2) &&
	      !motion_cal_parse("left 1 0 0", &c2));
	CHECK(motion_cal_format(&(struct motion_cal){ 0 }, buf, sizeof(buf)) == 0 && !buf[0]);

	/* no gyro: one made from a noisy accelerometer (0.0022 g rms at 1125 Hz,
	 * the span from that noise) must be quiet enough at rest for the
	 * calibration's "held steady" (under 8 deg/s) and the thresholds, and its
	 * tilt must give the right axis */
	{
		static struct motion_synth sy;
		float est = motion_synth_setup(&sy, 0.0022f, 1125);
		struct motion_rec r;
		const float dt = 1 / 1125.0f, bias0[3] = { 0, 0, 0 };
		unsigned rng = 1;
		double sq = 0;
		float peak = 0, deg = 0, axis[3];
		int n = 0;

		for (int i = 0; i < 4500; i++) {
			float a[3], g[3], th = i < 2250 ? 0 : fminf((i - 2250) * dt * 40, 25) * 0.017453293f;

			a[0] = 0;
			a[1] = sinf(th);
			a[2] = cosf(th);
			for (int k = 0; k < 3; k++) {
				float u = 0;	/* about normal: a sum of 12 uniforms */

				for (int j = 0; j < 12; j++) {
					rng = rng * 1664525u + 1013904223u;
					u += (rng >> 8) / 16777216.0f;
				}
				a[k] += (u - 6) * 0.0022f;
			}
			motion_synth_gyro(&sy, a, dt, g);
			if (i >= 200 && i < 2250) {	/* at rest */
				float s2 = g[0] * g[0] + g[1] * g[1] + g[2] * g[2];

				sq += s2;
				n++;
				peak = fmaxf(peak, sqrtf(s2));
			}
			if (i == 2250)
				motion_rec_tilt_begin(&r, (float[]){ 0, 0, 0 });
			if (i >= 2250)
				deg = motion_rec_tilt(&r, g, bias0, dt);
		}
		CHECK(fabsf(sy.span - 0.0996f) < 0.001f && est > 0.2f && est < 0.35f);
		CHECK(sqrt(sq / n) < 0.5 && peak < 2);
		CHECK(fabsf(deg - 25) < 2);
		CHECK(motion_rec_right(&r, axis) && axis[0] > 0.99f);
		/* the same accelerometer at 104 Hz: each sample counts more, the
		 * longest span, a bigger estimate; unknown noise: the longest */
		est = motion_synth_setup(&sy, 0.0022f, 104);
		CHECK(sy.span == MOTION_SYNTH_MAX_S && est > 0.5f && est < 0.9f);
		CHECK(motion_synth_setup(&sy, 0, 0) == 0 && sy.span == MOTION_SYNTH_MAX_S);
		/* the span is not stretched for a slow sensor: its window holds one
		 * sample then (no "gap" at every step: tested through the parser) */
		motion_synth_setup(&sy, 0.0001f, 10);
		CHECK(fabsf(sy.span - 0.0001f * sqrtf(1139.0f / 10) * 45) < 1e-3f && sy.span < 0.1f);
	}
}

#ifdef CONFIG_INPUT_IMU
static float imu_turned, imu_my;	/* GP_EV_MOTION seen: x, y */
static int imu_events;

static uint32_t imu_devices_seen;
static int imu_devices_calls;

static void on_imu_devices(uint32_t devices)
{
	imu_devices_seen = devices;
	imu_devices_calls++;
}

static void on_imu_event(const struct gp_event *ev, void *ud)
{
	(void)ud;
	if (ev->type == GP_EV_MOTION) {
		imu_turned += ev->mx;
		imu_my += ev->my;
		imu_events++;
	}
}

static size_t imu_frame(uint8_t *out, uint8_t type, const uint8_t *payload, uint8_t len)
{
	uint16_t crc;

	out[0] = 0xA5;
	out[1] = 0x5A;
	out[2] = type;
	out[3] = len;
	memcpy(out + 4, payload, len);
	crc = imu_crc16(out + 2, 2u + len);
	out[4 + len] = (uint8_t)crc;
	out[5 + len] = (uint8_t)(crc >> 8);
	return len + 6u;
}

#define IMU_SAMPLE_FRAME 26	/* a PKT_SAMPLES of one sample */

/* One sample as PKT_SAMPLES: turning gz about z, 1 g on z */
static size_t imu_sample(uint8_t *out, uint32_t t, uint16_t seq, int16_t gz)
{
	uint8_t p[20] = { 0 };

	memcpy(p, &t, 4);
	memcpy(p + 4, &seq, 2);
	p[6] = 1;
	memcpy(p + 8 + 4, &gz, 2);
	p[8 + 10] = 0x00;
	p[8 + 11] = 0x20;	/* accel z = 8192: 1 g at 4 g full scale */
	return imu_frame(out, 0x04, p, 20);
}

/* PKT_INFO: a sensor as the device describes it (60 bytes) */
static size_t imu_info(uint8_t *out, const char *name, uint8_t id, uint8_t channels, uint32_t odr,
		       float gs, float as, float gnoise, float anoise)
{
	uint8_t info[60] = { 3, 0, 3, id };

	strncpy((char *)info + 4, name, 16);
	info[20] = channels;
	info[21] = 4;
	memcpy(info + 24, &odr, 4);
	memcpy(info + 28, &gs, 4);
	memcpy(info + 32, &as, 4);
	memcpy(info + 52, &gnoise, 4);
	memcpy(info + 56, &anoise, 4);
	return imu_frame(out, 0x03, info, 60);
}

/* A sensor at 1125 Hz, +-2000 deg/s, +-4 g, all channels, noise unknown */
static size_t imu_info_test(uint8_t *out)
{
	return imu_info(out, "TESTIMU", 7, 1 | 2 | 4 | 8, 1125000, 2000.0f / 32768, 4.0f / 32768, 0, 0);
}

/* n samples of a turn (deg/s) through input_report_motion() at 1 kHz, the
 * accelerometer turned by 'tilt' degrees about x as it goes (0: flat) */
static void imu_feed(int n, float wx, float wy, float wz, float tilt0, float tilt1)
{
	for (int i = 0; i < n; i++) {
		float th = (tilt0 + (tilt1 - tilt0) * (i + 1) / n) * 0.017453293f;
		float g[3] = { wx, wy, wz }, a[3] = { 0, sinf(th), cosf(th) };

		input_report_motion(g, a, 0.001f);
		if (i % 4 == 3)
			input_report_motion_end();
	}
	input_report_motion_end();
}

/* An accelerometer-only stream at hz: n samples (one a frame) tilting about
 * x from tilt0 to tilt1 degrees; *sq and *t go on */
static size_t imu_acc_samples(uint8_t *out, uint16_t *sq, uint32_t *t, float hz, int n, float tilt0,
			      float tilt1)
{
	size_t m = 0;
	uint8_t hdr[8 + 12];

	for (int i = 0; i < n; i++) {
		float th = (tilt0 + (tilt1 - tilt0) * (i + 1) / n) * 0.017453293f;
		int16_t ay = (int16_t)lrintf(sinf(th) * 8192), az = (int16_t)lrintf(cosf(th) * 8192);

		memcpy(hdr, t, 4);
		memcpy(hdr + 4, sq, 2);
		hdr[6] = 1;
		hdr[7] = 0;
		memset(hdr + 8, 0, 12);
		memcpy(hdr + 8 + 8, &ay, 2);
		memcpy(hdr + 8 + 10, &az, 2);
		m += imu_frame(out + m, 0x04, hdr, 8 + 12);
		(*sq)++;
		*t += (uint32_t)lrintf(1e6f / hz);
	}
	return m;
}

/* The sensor (accelerometer only, at hz) told by its info, then calibrated:
 * its right is the sensor's x */
static void imu_acc_start(struct imu_parser *p, uint8_t *buf, const char *serial, float hz)
{
	uint8_t st3[36] = { 3, 0, 3, 0x0b };
	size_t m;

	imu_parser_init(p);
	snprintf(p->serial, sizeof(p->serial), "%s", serial);
	m = imu_info(buf, "ACCONLY", 9, 2, (uint32_t)lrintf(hz * 1000), 0, 1.0f / 8192, 0, 0.002f);
	m += imu_frame(buf + m, 0x02, st3, 36);
	imu_parser_feed(p, buf, m);
	input_set_motion_calibration(&(struct motion_cal){ .axes_set = true, .right = { 1, 0, 0 } });
}

/*
 * The motion sensor's scenario matrix: modes (gyro and accelerometer, gyro
 * alone, accelerometer alone) x rates (1, 5, 104, 1000 Hz) x events in the
 * stream, all through the parser (imu_parser_feed()). A simulated device
 * tilts about the sensor's x (its right) and turns about z (its vertical,
 * lying flat); the samples say its rates and its gravity, a gap loses
 * samples (their numbers skipped) or time (numbers going on). What the view
 * must do: take the turns the received samples show, never a jump for what
 * happened in a gap; with a gyro the tilt is the gyro's (a gap's tilt is
 * never seen), an accelerometer alone sees a tilt over a gap of 3 samples or
 * less (its gravity shows it) but takes no longer gap's.
 */
enum { MM_GA, MM_G, MM_A, MM_MODES };

static const uint8_t mm_channels[MM_MODES] = { 1 | 2, 1, 2 };

struct mstream {
	uint8_t *buf;
	size_t len, cap;
	uint16_t seq;
	uint32_t t;
	float hz, tilt;		/* the device's rate (may differ from the info's), tilt about x */
	int batch;		/* samples a frame, as the firmware: as many as come in 4 ms, 1..4 */
	int pending;		/* samples in the frame being made */
	int last_n;		/* ...in the last frame that went out */
	uint8_t frame[8 + 12 * 4];
};

static void ms_put(struct mstream *s, const uint8_t *frame, size_t n)
{
	if (s->len + n > s->cap) {
		s->cap = (s->len + n) * 2;
		s->buf = realloc(s->buf, s->cap);
	}
	memcpy(s->buf + s->len, frame, n);
	s->len += n;
}

/* the frame being made goes out (its time and number: its first sample's) */
static void ms_flush(struct mstream *s)
{
	uint8_t f[8 + 12 * 4 + 6];

	if (!s->pending)
		return;
	s->frame[6] = (uint8_t)s->pending;
	s->frame[7] = 0;
	ms_put(s, f, imu_frame(f, 0x04, s->frame, (uint8_t)(8 + 12 * s->pending)));
	s->last_n = s->pending;
	s->pending = 0;
}

/* n samples turning wx about x and wz about z (deg/s) */
static void ms_run(struct mstream *s, int n, float wx, float wz)
{
	for (int i = 0; i < n; i++) {
		int16_t g[3] = { (int16_t)lrintf(wx * 10), 0, (int16_t)lrintf(wz * 10) };	/* 0.1 deg/s */
		int16_t a[3];

		s->tilt += wx / s->hz;
		a[0] = 0;
		a[1] = (int16_t)lrintf(sinf(s->tilt * 0.017453293f) * 8192);
		a[2] = (int16_t)lrintf(cosf(s->tilt * 0.017453293f) * 8192);
		if (!s->pending) {
			memcpy(s->frame, &s->t, 4);
			memcpy(s->frame + 4, &s->seq, 2);
		}
		memcpy(s->frame + 8 + 12 * s->pending, g, 6);
		memcpy(s->frame + 8 + 12 * s->pending + 6, a, 6);
		if (++s->pending >= s->batch)
			ms_flush(s);
		s->seq++;
		s->t += (uint32_t)lrintf(1e6f / s->hz);
	}
}

/* n samples turning w (deg/s) about the world's vertical, however the device
 * is tilted (about x): its gyro sees it about (0, sin tilt, cos tilt) */
static void ms_run_vert(struct mstream *s, int n, float w)
{
	float th = s->tilt * 0.017453293f;

	for (int i = 0; i < n; i++) {
		int16_t g[3] = { 0, (int16_t)lrintf(sinf(th) * w * 10), (int16_t)lrintf(cosf(th) * w * 10) };
		int16_t a[3] = { 0, (int16_t)lrintf(sinf(th) * 8192), (int16_t)lrintf(cosf(th) * 8192) };

		if (!s->pending) {
			memcpy(s->frame, &s->t, 4);
			memcpy(s->frame + 4, &s->seq, 2);
		}
		memcpy(s->frame + 8 + 12 * s->pending, g, 6);
		memcpy(s->frame + 8 + 12 * s->pending + 6, a, 6);
		if (++s->pending >= s->batch)
			ms_flush(s);
		s->seq++;
		s->t += (uint32_t)lrintf(1e6f / s->hz);
	}
}

/* a gap: 'missing' samples lost, 'extra' seconds with none, the device
 * tilted by 'tilt' meanwhile (and turned too: no sample shows it) */
static void ms_gap(struct mstream *s, int missing, float extra, float tilt)
{
	ms_flush(s);
	s->seq = (uint16_t)(s->seq + missing);
	s->t += (uint32_t)lrintf(missing * 1e6f / s->hz + extra * 1e6f);
	s->tilt += tilt;
}

static void ms_feed(struct imu_parser *p, struct mstream *s)
{
	ms_flush(s);
	imu_parser_feed(p, s->buf, s->len);
	s->len = 0;
}

static int ms_n(float hz, float secs, int at_least)
{
	int n = (int)lrintf(hz * secs);

	return n < at_least ? at_least : n;
}

static float mm_noise_k = 1;	/* the infos' noises times this */

static size_t mm_info(uint8_t *f, int mode, float hz)
{
	uint8_t ch = mm_channels[mode];

	/* (both scales, as the firmware sends them: the channels say which count) */
	return imu_info(f, "MATRIX", 9, ch, (uint32_t)lrintf(hz * 1000), 0.1f, 1.0f / 8192,
			ch & 1 ? 0.1f * mm_noise_k : 0, ch & 2 ? 0.002f * mm_noise_k : 0);
}

/* The same sensor's info changed (its name, serial, gyro and accelerometer
 * the same): 1 twice the rate (the real one stays), 2 its noises, 3 a
 * magnetometer and a thermometer as well */
static size_t mm_info_changed(uint8_t *f, int mode, float hz, int kind)
{
	uint8_t ch = mm_channels[mode];
	float k = kind == 2 ? 1.2f : 1;

	return imu_info(f, "MATRIX", 9, (uint8_t)(ch | (kind == 3 ? 4 | 8 : 0)),
			(uint32_t)lrintf((kind == 1 ? 2 : 1) * hz * 1000), 0.1f, 1.0f / 8192,
			ch & 1 ? 0.1f * k : 0, ch & 2 ? 0.002f * k : 0);
}

/* What breaks a stream of the same sensor: 0 a gap (50 lost), 1..3 a
 * changed info (mm_info_changed()): what the samples showed stays alike */
enum { MM_BREAKS = 4 };
static const char *const mm_break_names[MM_BREAKS] = {
	"a gap", "an info at twice the rate", "an info with other noises", "an info with more channels"
};

static void ms_break(struct mstream *s, int mode, float hz, int how)
{
	uint8_t f[80];

	if (!how) {
		ms_gap(s, 50, 0, 0);
		return;
	}
	ms_flush(s);
	ms_put(s, f, mm_info_changed(f, mode, hz, how));
}

/* A fresh sensor of the mode, hz in its info, real_hz its real rate,
 * calibrated (right x; vertical z where there is no gravity), lain still
 * long enough for its zero (and its rate measured); its stream in s */
static void mm_start3(struct imu_parser *p, struct mstream *s, int mode, float hz, float real_hz,
		      unsigned id, float still);
static bool mm_no_bias;	/* the next start's calibration has no gyro zero */

static void mm_start2(struct imu_parser *p, struct mstream *s, int mode, float hz, float real_hz,
		      unsigned id)
{
	mm_start3(p, s, mode, hz, real_hz, id, 0);
}

/* ...lain still for 'still' seconds (0: 2 s and 10 batches, with the rate
 * off the info's 3 s and 18 batches: measured many times over); its gyro's
 * zero known from the calibration (0) */
static void mm_start3(struct imu_parser *p, struct mstream *s, int mode, float hz, float real_hz,
		      unsigned id, float still)
{
	uint8_t f[160], st3[36] = { 3, 0, 3, 0x0b };	/* info 66 + status 42 bytes */
	size_t n;
	int b = (int)(4000 / (1e6f / hz));	/* as the firmware: from the info's rate */

	input_set_motion_calibration(NULL);	/* the last one's: room for this one's */
	imu_parser_init(p);
	snprintf(p->serial, sizeof(p->serial), "MM%u", id);
	n = mm_info(f, mode, hz);
	n += imu_frame(f + n, 0x02, st3, 36);
	imu_parser_feed(p, f, n);
	input_set_motion_calibration(&(struct motion_cal){ .axes_set = true, .right = { 1, 0, 0 },
							   .up_set = !(mm_channels[mode] & 2),
							   .up = { 0, 0, 1 }, .bias_set = !mm_no_bias });
	s->len = 0;
	s->pending = 0;
	s->hz = real_hz;
	s->batch = b < 1 ? 1 : b > 4 ? 4 : b;
	s->tilt = 0;
	s->seq = 1000;
	s->t = 0;
	/* (measured each 0.25 s and 8 intervals; before the first measure a
	 * pause counts only beyond twice the info's period) */
	if (still > 0)
		ms_run(s, ms_n(real_hz, still, 1), 0, 0);
	else
		ms_run(s, real_hz == hz ? ms_n(real_hz, 2, 10 * s->batch)
					: ms_n(real_hz, 3, 18 * s->batch), 0, 0);
	ms_feed(p, s);
	imu_turned = imu_my = 0;
}

static void mm_start(struct imu_parser *p, struct mstream *s, int mode, float hz, unsigned id)
{
	mm_start2(p, s, mode, hz, hz, id);
}

static void mm_check2(const char *what, int mode, float hz, float x, float y, float xtol, float ytol)
{
	static const char *const names[MM_MODES] = { "gyro+accel", "gyro", "accel" };

	if (fabsf(imu_turned - x) <= xtol && fabsf(imu_my - y) <= ytol)
		return;
	fprintf(stderr, "matrix %s, %s, %g Hz: x %.2f y %.2f, want %.1f %.1f\n", what, names[mode],
		(double)hz, (double)imu_turned, (double)imu_my, (double)x, (double)y);
	failures++;
}

static void mm_check(const char *what, int mode, float hz, float x, float y, float tol)
{
	mm_check2(what, mode, hz, x, y, tol, tol);
}

static void test_motion_matrix(void)
{
	static const float rates[] = { 1, 5, 104, 1000 };
	static const int gaps[] = { 4, 50, 900 };
	struct imu_parser p;
	struct mainloop *ml = mainloop_new("matrix");
	struct mstream s = { 0 };
	unsigned id = 0;

	input_init(ml, NULL, on_imu_event, NULL);
	for (int mode = 0; mode < MM_MODES; mode++) {
		bool gyro = mode != MM_A;

		for (unsigned ri = 0; ri < sizeof(rates) / sizeof(rates[0]); ri++) {
			float hz = rates[ri];
			int nturn = ms_n(hz, 0.1f, 4);		/* 20 degrees in these */
			float w = 20 * hz / nturn;

			/* a steady stream: a turn of 45 degrees left, a tilt of 20;
			 * read in pieces, "present" said after each (the driver says
			 * it every second): nothing of it changes */
			{
				int n1 = ms_n(hz, 1, 4);

				mm_start(&p, &s, mode, hz, id++);
				for (int h = 0; h < 2; h++) {
					ms_run(&s, n1 / 2 + (h ? n1 % 2 : 0), 0, 45 * hz / n1);
					ms_feed(&p, &s);
					input_motion_present(true, hz);
				}
				ms_run(&s, ms_n(hz, 2, 3), 0, 0);
				for (int h = 0; h < 2; h++) {
					ms_run(&s, n1 / 2 + (h ? n1 % 2 : 0), 20 * hz / n1, 0);
					ms_feed(&p, &s);
					input_motion_present(true, hz);
				}
				ms_run(&s, ms_n(hz, 3, 4), 0, 0);
				ms_feed(&p, &s);
				input_motion_present(false, 0);
				mm_check("steady", mode, hz, gyro ? -45 : 0, 20, hz >= 104 ? 0.6f : 2.5f);
			}

			/* the real rate other than the info says (0.5x to 2x, the
			 * ends too): measured from the samples' times, the turn as it
			 * was; then 3 lost + 0.4 period paused is no gap, 3 + 0.6 is,
			 * in the real rate's periods */
			{
				static const float off[] = { 0.5f, 0.8f, 1.18f, 1.5f, 2.0f };

				for (unsigned oi = 0; oi < 5; oi++) {
					float rh = hz * off[oi];
					int nt = ms_n(rh, 1, 4);

					mm_start2(&p, &s, mode, hz, rh, id++);
					ms_run(&s, nt, 0, 45 * rh / nt);
					ms_run(&s, nt, 20 * rh / nt, 0);
					ms_run(&s, ms_n(rh, 3, 4), 0, 0);
					ms_feed(&p, &s);
					mm_check("real rate off the info's", mode, rh, gyro ? -45 : 0, 20, 2.5f);
					for (int ci = 0; ci < 2; ci++) {
						imu_turned = imu_my = 0;
						ms_gap(&s, 3, (ci ? 0.6f : 0.4f) / rh, 20);
						ms_run(&s, ms_n(rh, 3, 4), 0, 0);
						ms_feed(&p, &s);
						mm_check("real rate off, then lost and paused", mode, rh, 0,
							 ci == 0 && !gyro ? 20 : 0, 2);
					}
					/* ...and a gap (50 lost) keeps the measure: a turn
					 * right after it as it was (about the world's
					 * vertical, tilted by 60 by now: a gyro alone cos 60
					 * of it) */
					imu_turned = imu_my = 0;
					ms_gap(&s, 50, 0, 0);
					ms_run_vert(&s, ms_n(rh, 0.2f, 4), 20 * rh / ms_n(rh, 0.2f, 4));
					ms_run(&s, ms_n(rh, 2, 4), 0, 0);
					ms_feed(&p, &s);
					mm_check("real rate off, a gap, a turn at once", mode, rh,
						 mode == MM_GA ? -20 : mode == MM_G ? -10 : 0, 0,
						 hz >= 104 ? 0.6f : 2.5f);
				}
			}

			if (hz >= 104) {
				/* 0.5..2x is taken (RATE_SLOWEST 2.02: 2.015x is, 2.025x
				 * is not) */
				static const float off[] = { 0.5f, 1.5f, 2.0f, 1 / 2.015f, 2.015f };
				static const float outside[] = { 0.3f, 0.45f, 1 / 2.025f, 2.025f, 2.2f, 3.0f };
				int nt;

				/* plugged in with the rate off the info's, a turn 0.3 s
				 * later: measured each 0.25 s */
				for (unsigned oi = 0; oi < 5; oi++) {
					float rh = hz * off[oi];
					int nt = ms_n(rh, 1, 4);

					mm_start3(&p, &s, mode, hz, rh, id++, 0.3f);
					ms_run(&s, nt, 0, 45 * rh / nt);
					ms_run(&s, nt, 20 * rh / nt, 0);
					ms_run(&s, ms_n(rh, 2, 4), 0, 0);
					ms_feed(&p, &s);
					mm_check("rate off, a turn at once", mode, rh, gyro ? -45 : 0, 20, 0.6f);
				}
				/* a rate beyond 0.5..2x of the info's (just beyond too) is
				 * not taken: the info's period counts (a gyro's turn by
				 * its ratio); then a long pause (30 of the info's
				 * periods) with a tilt in it is a gap all the same */
				for (unsigned oi = 0; oi < 6; oi++) {
					float rh = hz * outside[oi], k = outside[oi];
					int nt = ms_n(rh, 1, 4);

					mm_start2(&p, &s, mode, hz, rh, id++);
					ms_run(&s, nt, 0, 45 * rh / nt);
					ms_run(&s, nt, 20 * rh / nt, 0);
					ms_run(&s, ms_n(rh, 2, 4), 0, 0);
					ms_feed(&p, &s);
					mm_check2("rate beyond 0.5..2x: the info's", mode, rh, gyro ? -45 * k : 0,
						  gyro ? 20 * k : 20, 0.6f * fmaxf(1, k), 0.6f * fmaxf(1, k));
					imu_turned = imu_my = 0;
					ms_gap(&s, 0, 30 / hz, 20);
					ms_run(&s, ms_n(rh, 2, 4), 0, 0);
					ms_feed(&p, &s);
					mm_check("rate beyond, a long pause", mode, rh, 0, 0, 1);
				}
				/* a long pause (30 of the info's periods: beyond anything
				 * a rate within 2x could make) right after the plug,
				 * before the first measure, with a tilt in it: a gap */
				mm_start3(&p, &s, mode, hz, hz, id++, 0.1f);
				ms_gap(&s, 0, 30 / hz, 20);
				ms_run(&s, ms_n(hz, 2, 4), 0, 0);
				ms_feed(&p, &s);
				mm_check("long pause before the first measure", mode, hz, 0, 0, 1);
				/* measured (1.5x), then beyond 2x without a new info
				 * (4x): the info's period again, not the last measure */
				mm_start2(&p, &s, mode, hz, 1.5f * hz, id++);
				s.hz = 4 * hz;
				ms_run(&s, ms_n(s.hz, 0.6f, 8), 0, 0);
				ms_feed(&p, &s);
				imu_turned = imu_my = 0;
				nt = ms_n(s.hz, 1, 4);
				ms_run(&s, nt, 0, 45 * s.hz / nt);
				ms_run(&s, ms_n(s.hz, 1, 4), 0, 0);
				ms_feed(&p, &s);
				mm_check("measured, then beyond 2x: the info's", mode, s.hz, gyro ? -45 * 4 : 0, 0,
					 2.4f);
				/* the rate halves or doubles (or changes a little: 1.18x,
				 * 1.03x and 0.97x, beyond RATE_SAME's 2 %) without a new
				 * info (the firmware never does it): taken within two
				 * windows of the measure (0.25 s each) to 1.1 %, all of it
				 * (0.01 %) within 8 (the window it fell in stays among
				 * them till then); a turn 0.55 s later as it was,
				 * wherever in a window it falls (4 places) */
				for (int ki = 0; ki < 5; ki++)
					for (int ph = 0; ph < 4; ph++) {
						static const float k[5] = { 0.5f, 2.0f, 1.18f, 1.03f, 0.97f };
						char what[64];
						float want = (float)lrintf(1e6f / (hz * k[ki])), off2, off8;

						mm_start(&p, &s, mode, hz, id++);
						ms_run(&s, ph * ms_n(hz, 0.25f / 4, 1), 0, 0);
						s.hz = hz * k[ki];
						ms_run(&s, ms_n(s.hz, 0.55f, 8), 0, 0);
						ms_feed(&p, &s);
						off2 = fabsf(p.period_us - want) / want;
						imu_turned = imu_my = 0;
						nt = ms_n(s.hz, 1, 4);
						ms_run(&s, nt, 0, 45 * s.hz / nt);
						ms_run(&s, nt, 20 * s.hz / nt, 0);
						ms_feed(&p, &s);	/* 2.55 s after */
						off8 = fabsf(p.period_us - want) / want;
						ms_run(&s, ms_n(s.hz, 2, 4), 0, 0);
						ms_feed(&p, &s);
						snprintf(what, sizeof(what), "rate %gx, no info, phase %d", (double)k[ki], ph);
						mm_check(what, mode, s.hz, gyro ? -45 : 0, 20, 0.6f);
						if (!(off2 < 0.011f && off8 < 1e-4f)) {
							fprintf(stderr, "matrix %s, %g Hz: off %.3f %% after 0.55 s, %.4f %% after 2.55 s\n",
								what, (double)hz, (double)off2 * 100, (double)off8 * 100);
							failures++;
						}
					}
				/* a new info mid-stream: twice the rate (it does run so),
				 * a turn right after (about the world's vertical: with
				 * gravity 45, a gyro alone cos 60 of it, see below) */
				{
					uint8_t f[80];
					int nt = ms_n(2 * hz, 1, 4);

					mm_start(&p, &s, mode, hz, id++);
					/* tilted between the last sample of the old rate
					 * and the first of the new, numbers and times going
					 * on: the first sample of a new rate is a gap (the
					 * "up" of before is stale) */
					ms_gap(&s, 0, 0, 60);
					ms_put(&s, f, mm_info(f, mode, 2 * hz));
					s.hz = 2 * hz;
					s.batch = (int)fminf(4, fmaxf(1, 2 * hz * 0.004f));
					ms_run_vert(&s, nt, 45 * 2 * hz / nt);
					ms_run(&s, ms_n(2 * hz, 2, 4), 0, 0);
					ms_feed(&p, &s);
					mm_check("new info, twice the rate", mode, 2 * hz,
						 mode == MM_GA ? -45 : mode == MM_G ? -22.5f : 0, 0, 0.6f);
				}
				/* a new info (twice the rate) while the real rate stays:
				 * no measure for it yet, nothing told, and no batch is a
				 * gap (an accelerometer alone sees a tilt right after it;
				 * a gyro's counts by the new info's period till measured) */
				{
					uint8_t f[80];
					struct imu_rate_told told = { 0 };
					int nt2 = ms_n(hz, 0.1f, 4);

					mm_start(&p, &s, mode, hz, id++);
					imu_rate_news(&p, &told);
					ms_flush(&s);
					ms_put(&s, f, mm_info(f, mode, 2 * hz));
					s.batch = (int)fminf(4, fmaxf(1, 2 * hz * 0.004f));
					ms_run(&s, 2 * s.batch, 0, 0);	/* (its first sample: a gap) */
					ms_run(&s, nt2, 20 * hz / nt2, 0);
					ms_feed(&p, &s);
					CHECK(imu_rate_news(&p, &told) == 0 && !p.period_measured);
					ms_run(&s, ms_n(hz, 3, 4), 0, 0);
					ms_feed(&p, &s);
					mm_check("new info, the real rate stays", mode, hz, 0, gyro ? 10 : 20, 1);
				}
				/* a new info off the old rate (1.95 %: within RATE_SAME,
				 * and more; the real one with it): its first window its
				 * own, no interval of the old rate in it (the stream's
				 * period, whole microseconds, to 0.01 %) */
				for (int ki = 0; ki < 4; ki++) {
					static const float k[4] = { 1.0195f, 1.05f, 1.12f, 0.9f };
					uint8_t f[80];
					float nh = hz * k[ki], want = (float)lrintf(1e6f / nh);

					mm_start(&p, &s, mode, hz, id++);
					ms_flush(&s);
					ms_put(&s, f, mm_info(f, mode, nh));
					s.hz = nh;
					ms_run(&s, ms_n(nh, 0.3f, 8), 0, 0);
					ms_feed(&p, &s);
					if (!(p.period_measured && fabsf(p.period_us - want) < 1e-4f * want)) {
						fprintf(stderr, "matrix new info at %gx, %g Hz: first window %.3f us, %.3f wanted\n",
							(double)k[ki], (double)hz, (double)p.period_us, (double)want);
						failures++;
					}
				}
				/* a new info with the same rate, the same name and serial
				 * but another gyro and accelerometer (the fake one's
				 * modes): another sensor, afresh (what the old one turned
				 * and tilted, not taken yet, is not the view's); measured
				 * anew too, nothing told before */
				{
					uint8_t f[80];
					struct imu_rate_told told = { 0 };
					int other = mode == MM_GA ? MM_G : MM_GA;
					int nt = ms_n(hz, 1, 4);

					mm_start(&p, &s, mode, hz, id++);
					imu_rate_news(&p, &told);
					ms_run(&s, nt, 0, 45 * hz / nt);
					ms_run(&s, nt, 20 * hz / nt, 0);
					ms_flush(&s);
					ms_put(&s, f, mm_info(f, other, hz));
					ms_run(&s, 2 * s.batch, 0, 0);
					ms_feed(&p, &s);
					mm_check("turned, then another gyro and accelerometer", mode, hz, 0, 0, 0.01f);
					CHECK(imu_rate_news(&p, &told) == 0 && !p.period_measured);
					ms_run(&s, ms_n(hz, 0.3f, 8), 0, 0);
					ms_feed(&p, &s);
					CHECK(imu_rate_news(&p, &told) == IMU_RATE_MEASURED && p.period_measured);
				}
				/* at the limit (0.5x and 2x of the info's: 1 % from the
				 * measure's edge, more than a window's error), a pause
				 * in the measure's window, wherever it falls in it, in the
				 * first window too: samples lost (3 + 0.4 period, 3 + 0.6:
				 * a gap, 1 + 0.3) or time only (0.15, 0.2, 0.45, 0.55
				 * period; 1 and 2: data-ready missed), then a turn (two
				 * batches later; after 0.3 s in the first window): the
				 * measure stays taken, the turn as it was */
				{
					static const float edge[2] = { 0.5f, 2.0f };
					static const int ev_lost[] = { 3, 3, 1, 0, 0, 0, 0, 0, 0 };
					static const float ev_pause[] = { 0.4f, 0.6f, 0.3f, 0.15f, 0.2f, 0.45f, 0.55f, 1, 2 };

					for (int fw = 0; fw < 2; fw++)
						for (int ei = 0; ei < 2; ei++)
							for (int vi = 0; vi < 9; vi++)
								for (int ph = 0; ph < 8; ph++) {
									float rh = hz * edge[ei];
									int n2 = ms_n(rh, 0.2f, 4);
									char what[80];

									if (fw)
										mm_start3(&p, &s, mode, hz, rh, id++, 0.01f);
									else
										mm_start2(&p, &s, mode, hz, rh, id++);
									ms_run(&s, ph * ms_n(rh, 0.25f / 8, 1), 0, 0);
									ms_gap(&s, ev_lost[vi], ev_pause[vi] / rh, 0);
									ms_run(&s, fw ? ms_n(rh, 0.3f, 8) : 2 * s.batch, 0, 0);
									ms_feed(&p, &s);
									imu_turned = imu_my = 0;
									ms_run(&s, n2, 0, 20 * rh / n2);
									ms_run(&s, ms_n(rh, 1, 4), 0, 0);
									ms_feed(&p, &s);
									snprintf(what, sizeof(what), "at the edge%s, %d lost + %.2g, phase %d",
										 fw ? " (first window)" : "", ev_lost[vi],
										 (double)ev_pause[vi], ph);
									mm_check(what, mode, rh, gyro ? -20 : 0, 0, 0.6f);
								}
				}
				/* the rate halves without an info a few samples into the
				 * first window, or a later one: a window where nothing
				 * counts against the mean of its middle half makes no
				 * measure (no 0/0), the next does */
				for (int at = 5; at <= 13 + 9; at++) {
					if (at <= 13) {
						mm_start3(&p, &s, mode, hz, hz, id++, 0.001f);
						ms_run(&s, at, 0, 0);
					} else {
						mm_start(&p, &s, mode, hz, id++);
						ms_run(&s, at - 9, 0, 0);
					}
					s.hz = hz / 2;
					for (int c = 0; c < 10; c++) {
						ms_run(&s, ms_n(s.hz, 0.1f, 4), 0, 0);
						ms_feed(&p, &s);
						CHECK(isfinite(p.period_us) && isfinite(p.period_refused) &&
						      !(p.period_refused > 0));
					}
					CHECK(p.period_measured && fabsf(p.period_us - 1e6f / s.hz) < 0.002f * 1e6f / s.hz);
				}
				/* a little change of the rate without an info (1.5 %:
				 * within RATE_SAME): the windows take it over 8 of them,
				 * all of it (within 0.1 %) after 1.9..2.3 s, not before */
				{
					float t = 0, all = 0;

					mm_start(&p, &s, mode, hz, id++);
					s.hz = hz * 1.015f;
					while (t < 3) {
						ms_run(&s, ms_n(s.hz, 0.02f, 1), 0, 0);
						ms_feed(&p, &s);
						t += ms_n(s.hz, 0.02f, 1) / s.hz;
						if (!all && fabsf(p.period_us - 1e6f / s.hz) < 0.001f * 1e6f / s.hz)
							all = t;
					}
					if (!(all > 1.9f && all <= 2.3f)) {
						fprintf(stderr, "matrix 1.5 %% without an info, %g Hz: all of it after %.2f s\n",
							(double)hz, (double)all);
						failures++;
					}
				}
				/* the same info again (asked for again, a scale for the
				 * channel it lacks in it, as the firmware sends it): no new
				 * stream, no gap (an accelerometer alone sees the tilt
				 * across it), the measure kept */
				{
					uint8_t f[80];
					unsigned seq_was;
					int nt2 = ms_n(hz, 0.1f, 4);

					mm_start(&p, &s, mode, hz, id++);
					seq_was = p.info_seq;
					ms_run(&s, nt2 / 2, 20 * hz / nt2, 0);
					ms_flush(&s);
					ms_put(&s, f, mm_info(f, mode, hz));
					ms_run(&s, nt2 - nt2 / 2, 20 * hz / nt2, 0);
					ms_run(&s, ms_n(hz, 3, 4), 0, 0);
					ms_feed(&p, &s);
					CHECK(p.info_seq == seq_was && p.period_measured);
					mm_check("the same info again", mode, hz, 0, 20, 0.6f);
				}
			}

			/* "present" said again (every second) is no gap: gravity's
			 * "up" kept, a knock in the first sample after it (70 degrees
			 * off in one sample: beyond what the yaw's relaxing hides) is
			 * not taken for it; a turn about the vertical right then as
			 * it was */
			if (mode == MM_GA && hz >= 104) {
				int nt = ms_n(hz, 1, 4);

				mm_start(&p, &s, mode, hz, id++);
				input_motion_present(true, hz);
				ms_gap(&s, 0, 0, 70);
				ms_run(&s, 1, 0, 0);
				ms_gap(&s, 0, 0, -70);
				ms_run_vert(&s, nt, 45 * hz / nt);
				ms_run(&s, ms_n(hz, 2, 4), 0, 0);
				ms_feed(&p, &s);
				input_motion_present(false, 0);
				mm_check("present again, a jolt, a turn", mode, hz, -45, 0, 0.6f);
			}
			/* a gap keeps the measure: right after it a pause of 3.6
			 * measured periods is a gap again (an accelerometer alone
			 * does not take the tilt in it) */
			mm_start(&p, &s, mode, hz, id++);
			ms_gap(&s, 50, 0, 0);
			ms_run(&s, ms_n(hz, 0.05f, 2), 0, 0);
			ms_gap(&s, 0, 3.6f / hz, 20);
			ms_run(&s, ms_n(hz, 3, 4), 0, 0);
			ms_feed(&p, &s);
			mm_check("a gap, then 3.6 periods paused", mode, hz, 0, 0, 1);
			/* a frame twice (sent again): its samples once */
			{
				int nt = ms_n(hz, 1, 4);
				uint8_t again[8 + 12 * 4 + 6];
				size_t fl;
				uint32_t had;

				mm_start(&p, &s, mode, hz, id++);
				had = p.samples;
				ms_run(&s, nt / 2, 0, 45 * hz / nt);
				ms_flush(&s);
				fl = 8 + 12 * (size_t)s.last_n + 6;
				memcpy(again, s.buf + s.len - fl, fl);
				ms_put(&s, again, fl);
				ms_run(&s, nt - nt / 2, 0, 45 * hz / nt);
				ms_run(&s, ms_n(hz, 2, 4), 0, 0);
				ms_feed(&p, &s);
				mm_check("a frame twice", mode, hz, gyro ? -45 : 0, 0, hz >= 104 ? 0.6f : 2.5f);
				CHECK(p.samples - had == (uint32_t)(nt + ms_n(hz, 2, 4)));
			}

			/* before the first measure the info's period may be off by
			 * up to 2x (RATE_SLOWEST): a pause counts only beyond twice
			 * the expected time, in such periods; 3.4 of them is no gap (an
			 * accelerometer alone sees the tilt in it), 3.6 is */
			for (int ci = 0; ci < 2; ci++) {
				float many = ci ? 3.6f : 3.4f;
				int last;

				mm_start3(&p, &s, mode, hz, hz, id++, 0.02f);
				last = s.last_n;	/* the interval's samples: the last frame's */
				ms_gap(&s, 0, (2.02f * many + 1.02f * last) / hz, 20);
				ms_run(&s, ms_n(hz, 3, 4), 0, 0);
				ms_feed(&p, &s);
				mm_check(ci ? "3.6 slow periods paused before the measure"
					    : "3.4 slow periods paused before the measure", mode, hz, 0,
					 ci == 0 && !gyro ? 20 : 0, 2);
			}
			/* ...so at half the info's rate no batch is a gap before it:
			 * an accelerometer alone sees a tilt then (a gyro's turn counts
			 * by the info's period until the measure) */
			if (!gyro) {
				int nt = ms_n(hz / 2, 0.1f, 4);

				mm_start3(&p, &s, mode, hz, hz / 2, id++, 0.02f);
				ms_run(&s, nt, 20 * hz / 2 / nt, 0);
				ms_run(&s, ms_n(hz / 2, 3, 4), 0, 0);
				ms_feed(&p, &s);
				mm_check("half the rate, a tilt before the measure", mode, hz / 2, 0, 20, 2);
			}
			/* turned 45 and tilted 20, a gap right after (or a changed
			 * info of the same sensor: its first sample is a gap), all in
			 * one read: what the samples showed is the view's whole.
			 * Without a gyro the part of the tilt the made-up gyro has not
			 * given yet is lost in a gap (not told from a jolt): 0.3 s
			 * after the tilt 15 % at most, 0.5 s after 3 % at most; right
			 * at the end of a tilt over 1 s 14..18 % (at 104 Hz and more) */
			for (int bi = 0; bi < MM_BREAKS; bi++)
				for (int si = 0; si < (gyro ? 1 : 3); si++) {
					int nt = ms_n(hz, 1, 4);
					char what[96];

					if (si == 2 && hz < 104)
						continue;
					mm_start(&p, &s, mode, hz, id++);
					ms_run(&s, nt, 0, 45 * hz / nt);
					ms_run(&s, nt, 20 * hz / nt, 0);
					if (!gyro && si < 2)
						ms_run(&s, ms_n(hz, si ? 0.3f : 0.5f, 2), 0, 0);
					ms_break(&s, mode, hz, bi);
					ms_run(&s, ms_n(hz, 2, 4), 0, 0);
					ms_feed(&p, &s);
					snprintf(what, sizeof(what), "%s, then %s at once",
						 si == 2 ? "tilted over 1 s" : si ? "tilted, 0.3 s" : "turned",
						 mm_break_names[bi]);
					if (si == 2)
						mm_check2(what, mode, hz, 0, 16.8f, 0.6f, 0.4f);
					else if (si)
						mm_check2(what, mode, hz, 0, 18.8f, 0.6f, 1.8f);
					else
						mm_check(what, mode, hz, gyro ? -45 : 0, 20,
							 hz >= 104 ? 0.6f : 2.5f);
				}
			/* the same sensor's info anew (noises 5x): from then on as
			 * one plugged in with it (and a gap at the same place): its
			 * thresholds, its made-up gyro. A slow turn (0.4 deg/s: the
			 * noise's zero tightens it more), a tilt over 1 s, a gap at
			 * once (what the made-up gyro has not given is lost) */
			if (hz >= 104) {
				float x[2], y[2];

				for (int pi = 0; pi < 2; pi++) {
					uint8_t f[80];

					mm_noise_k = pi ? 1 : 5;
					mm_start(&p, &s, mode, hz, id++);
					mm_noise_k = 5;
					if (pi) {
						ms_flush(&s);
						ms_put(&s, f, mm_info(f, mode, hz));
					} else {
						ms_gap(&s, 50, 0, 0);
					}
					mm_noise_k = 1;
					ms_run(&s, ms_n(hz, 2, 4), 0, 0);
					ms_feed(&p, &s);
					imu_turned = imu_my = 0;
					ms_run(&s, ms_n(hz, 0.6f, 4), 0, 0.4f);
					ms_run(&s, ms_n(hz, 1, 4), 20 * hz / ms_n(hz, 1, 4), 0);
					ms_gap(&s, 50, 0, 0);
					ms_run(&s, ms_n(hz, 2, 4), 0, 0);
					ms_feed(&p, &s);
					x[pi] = imu_turned;
					y[pi] = imu_my;
				}
				if (!(fabsf(x[1] - x[0]) < 0.005f && fabsf(y[1] - y[0]) < 0.005f)) {
					fprintf(stderr, "matrix info anew as plugged with it, %s, %g Hz: %.3f %.3f, plugged %.3f %.3f\n",
						mode == MM_GA ? "gyro+accel" : mode == MM_G ? "gyro" : "accel",
						(double)hz, (double)x[1], (double)y[1], (double)x[0], (double)y[0]);
					failures++;
				}
			}
			/* the gyro's zero measured across a gap (or a changed info of
			 * the same sensor): 0.6 s still, the gap, 0.6 s still is a
			 * still second (the window keeps its samples) */
			for (int bi = 0; bi < MM_BREAKS && gyro && hz >= 104; bi++) {
				struct input_motion_info mi;

				mm_no_bias = true;
				mm_start3(&p, &s, mode, hz, hz, id++, 0.6f);
				mm_no_bias = false;
				input_motion_info(&mi);
				CHECK(!mi.bias_known);
				ms_break(&s, mode, hz, bi);
				ms_run(&s, ms_n(hz, 0.6f, 4), 0, 0);
				ms_feed(&p, &s);
				input_motion_info(&mi);
				if (!mi.bias_known) {
					fprintf(stderr, "matrix zero across %s, %s, %g Hz: not known\n",
						mm_break_names[bi], mode == MM_GA ? "gyro+accel" : "gyro",
						(double)hz);
					failures++;
				}
			}
			/* the same sensor's info with another noise: its thresholds
			 * anew. Gyro noise 0.1 deg/s, then 0.3: lying still is now
			 * 1.2 deg/s rms (4x), not 0.4, and 0.8 deg/s of it is still */
			if (gyro && hz >= 104) {
				struct input_motion_info mi;
				uint8_t f[80];

				mm_no_bias = true;
				mm_start3(&p, &s, mode, hz, hz, id++, 0.1f);
				mm_no_bias = false;
				ms_flush(&s);
				ms_put(&s, f, imu_info(f, "MATRIX", 9, mm_channels[mode], (uint32_t)lrintf(hz * 1000),
						       0.1f, 1.0f / 8192, 0.3f, mm_channels[mode] & 2 ? 0.002f : 0));
				for (int i = 0; i < ms_n(hz, 1.2f, 4); i++)
					ms_run(&s, 1, 0, i & 1 ? 0.8f : -0.8f);
				ms_feed(&p, &s);
				input_motion_info(&mi);
				if (!mi.bias_known) {
					fprintf(stderr, "matrix another noise, %s, %g Hz: not still\n",
						mode == MM_GA ? "gyro+accel" : "gyro", (double)hz);
					failures++;
				}
			}
			/* the zero kept: one of 0.8 deg/s measured (lain still 2.5 s
			 * at it), a gap or a changed info of the same sensor, 0.5 s
			 * more at it: no turn (the calibration's zero, 0, is not
			 * taken again: that would turn it 0.4 degrees) */
			for (int bi = 0; bi < MM_BREAKS && gyro && hz >= 104; bi++) {
				mm_start(&p, &s, mode, hz, id++);
				ms_run(&s, ms_n(hz, 2.5f, 4), 0, 0.8f);
				ms_feed(&p, &s);
				imu_turned = imu_my = 0;
				ms_break(&s, mode, hz, bi);
				ms_run(&s, ms_n(hz, 0.5f, 4), 0, 0.8f);
				ms_feed(&p, &s);
				if (!(fabsf(imu_turned) < 0.05f)) {
					fprintf(stderr, "matrix zero kept across %s, %s, %g Hz: turned %.3f\n",
						mm_break_names[bi], mode == MM_GA ? "gyro+accel" : "gyro",
						(double)hz, (double)imu_turned);
					failures++;
				}
			}
			/* a slow turn (smoothed: slower than the smoothing's 2.5 deg/s),
			 * then a gap (or a changed info of the same sensor: other noises
			 * or channels; twice the rate halves the samples' time): the
			 * smoothing's tail still comes after it (about 1.2 deg/s * 20
			 * ms), what was turned is not lost */
			for (int bi = 0; bi < MM_BREAKS && gyro && hz >= 104; bi++) {
				if (bi == 1)
					continue;
				mm_start(&p, &s, mode, hz, id++);
				ms_run(&s, ms_n(hz, 0.4f, 4), 0, 1.2f);
				ms_feed(&p, &s);
				imu_turned = imu_my = 0;
				ms_break(&s, mode, hz, bi);
				ms_run(&s, ms_n(hz, 0.05f, 4), 0, 0);
				ms_feed(&p, &s);
				if (!(imu_turned < -0.012f && imu_turned > -0.035f)) {
					fprintf(stderr, "matrix slow turn, then %s, %s, %g Hz: tail %.4f\n",
						mm_break_names[bi], mode == MM_GA ? "gyro+accel" : "gyro",
						(double)hz, (double)imu_turned);
					failures++;
				}
			}

			/* tilted by 60 degrees (seen, or in a gap of 50 lost), then
			 * turned 45 degrees about the world's vertical: with gravity the
			 * view turns 45 (what was before the gap is stale: the "up" of
			 * then too); a gyro alone turns about the device's own vertical,
			 * cos 60 of it; an accelerometer alone sees no turn about gravity */
			for (int gi2 = 0; gi2 < 2; gi2++) {
				int nt = ms_n(hz, 1, 4);

				mm_start(&p, &s, mode, hz, id++);
				if (gi2) {
					ms_gap(&s, 50, 0, 60);	/* the turn right after */
				} else {
					ms_run(&s, ms_n(hz, 1, 4), 60 * hz / ms_n(hz, 1, 4), 0);
					ms_run(&s, ms_n(hz, 1, 3), 0, 0);	/* the tilt all told */
				}
				ms_feed(&p, &s);
				imu_turned = imu_my = 0;
				ms_run_vert(&s, nt, 45 * hz / nt);
				ms_run(&s, ms_n(hz, 2, 4), 0, 0);
				ms_feed(&p, &s);
				mm_check2(gi2 ? "tilted in a gap, turned about the vertical"
					      : "tilted, turned about the vertical", mode, hz,
					  mode == MM_GA ? -45 : mode == MM_G ? -22.5f : 0, 0,
					  hz >= 104 ? 0.6f : 2.5f, 1);
			}

			/* tilted by 60 degrees within one sample: the angle, not its sine */
			if (!gyro) {
				mm_start(&p, &s, mode, hz, id++);
				ms_run(&s, 1, 60 * hz, 0);
				ms_run(&s, ms_n(hz, 3, 4), 0, 0);
				ms_feed(&p, &s);
				mm_check("60 deg in one sample", mode, hz, 0, 60, 2);
			}

			for (unsigned gi = 0; gi < sizeof(gaps) / sizeof(gaps[0]); gi++) {
				/* samples lost while it turned: only what comes after counts */
				mm_start(&p, &s, mode, hz, id++);
				ms_gap(&s, gaps[gi], 0, 0);
				ms_run(&s, nturn, 0, w);
				ms_run(&s, ms_n(hz, 2, 3), 0, 0);
				ms_feed(&p, &s);
				mm_check("turn after lost samples", mode, hz, gyro ? -20 : 0, 0, 2.5f);
				/* samples lost while it tilted: never the view's */
				mm_start(&p, &s, mode, hz, id++);
				ms_gap(&s, gaps[gi], 0, 20);
				ms_run(&s, ms_n(hz, 3, 4), 0, 0);
				ms_feed(&p, &s);
				mm_check("tilt in lost samples", mode, hz, 0, 0, 1);
			}
			/* 3 samples lost while it tilted: an accelerometer alone sees it
			 * (a gyro decides the tilt where there is one: it saw none) */
			mm_start(&p, &s, mode, hz, id++);
			ms_gap(&s, 3, 0, 20);
			ms_run(&s, ms_n(hz, 3, 4), 0, 0);
			ms_feed(&p, &s);
			mm_check("tilt in 3 lost samples", mode, hz, 0, gyro ? 0 : 20, 2);
			/* 3 samples lost in the middle of a steady turn: no gap, the
			 * sample after counts their steps at its rate (the turn whole);
			 * at least 5 deg/s: a slower steady turn of a seconds-slow
			 * sensor is its gyro's zero as far as anyone can tell */
			{
				float r = fminf(fmaxf(20 * hz / 12, 5), 3000);	/* (int16 at 0.1 deg/s) */

				mm_start(&p, &s, mode, hz, id++);
				ms_run(&s, 8, 0, r);
				ms_gap(&s, 3, 0, 0);
				ms_run(&s, 1, 0, r);
				ms_run(&s, ms_n(hz, 3, 4), 0, 0);
				ms_feed(&p, &s);
				mm_check("3 lost in a steady turn", mode, hz, gyro ? -r * 12 / hz : 0, 0,
					 fmaxf(2.5f, r * 12 / hz * 0.05f));
			}
			/* time without samples, their numbers going on (the device set
			 * its sensor up again), a tilt in it, then a turn: up to 3.5
			 * periods it is no gap (2, 3, 3.45 periods; 0.5 s at 1 and 5 Hz),
			 * more is (3.55 and 10 periods; 0.5 s at 104 and 1000 Hz) */
			{
				static const float pauses[] = { 2, 3, 3.45f, 3.48f, 3.52f, 3.55f, 10, 0 };

				for (int pi = 0; pi < 8; pi++) {
					float extra = pauses[pi] > 0 ? pauses[pi] / hz : 0.5f;
					bool counted = extra * hz <= 3.5f && !gyro;

					mm_start(&p, &s, mode, hz, id++);
					ms_gap(&s, 0, extra, 20);
					ms_run(&s, nturn, 0, w);
					ms_run(&s, ms_n(hz, 3, 4), 0, 0);
					ms_feed(&p, &s);
					mm_check("tilt in a pause, then a turn", mode, hz, gyro ? -20 : 0,
						 counted ? 20 : 0, 2.5f);
				}
			}
			/* missing by number and by time together: one count (2 + 1 = 3
			 * is no gap, 3 + 3 = 6 is) */
			{
				static const int lost[2] = { 2, 3 }, pause[2] = { 1, 3 };

				for (int ci = 0; ci < 2; ci++) {
					bool counted = ci == 0 && !gyro;

					mm_start(&p, &s, mode, hz, id++);
					ms_gap(&s, lost[ci], pause[ci] / hz, 20);
					ms_run(&s, ms_n(hz, 3, 4), 0, 0);
					ms_feed(&p, &s);
					mm_check("lost and paused", mode, hz, 0, counted ? 20 : 0, 2);
				}
			}
			/* a data-ready missed now and then (a period with no sample
			 * after every 20th: one interval in 5 even with batches of 4;
			 * on the sensor's grid, as all its pauses short of a gap), 24
			 * s: not a slower rate, a turn while they go on as it was
			 * (each sample its own period: the missed one's time is no
			 * turn) */
			mm_start(&p, &s, mode, hz, id++);
			for (int r = 0; r < ms_n(hz, 24, 40) / 20; r++) {
				ms_run(&s, 20, 0, 0);
				ms_gap(&s, 0, 1 / hz, 0);
			}
			{
				int nt = ms_n(hz, 1, 4);

				imu_turned = imu_my = 0;
				for (int done = 0; done < nt; done += 20) {
					ms_run(&s, nt - done < 20 ? nt - done : 20, 0, 45 * hz / nt);
					ms_gap(&s, 0, 1 / hz, 0);
				}
				ms_run(&s, ms_n(hz, 2, 3), 0, 0);
				ms_feed(&p, &s);
				mm_check("pauses now and then, a turn", mode, hz, gyro ? -45 : 0, 0,
					 hz >= 104 ? 0.6f : 2.5f);
			}
			/* a slow sensor's few intervals: 3 lost + 0.4 period paused (no
			 * gap) does not move its rate, so 3 + 0.6 after it is a gap */
			mm_start2(&p, &s, mode, hz, hz * 1.0001f, id++);
			ms_gap(&s, 3, 0.4f / hz, 0);
			ms_run(&s, 3, 0, 0);
			ms_gap(&s, 3, 0.6f / hz, 20);
			ms_run(&s, ms_n(hz, 3, 4), 0, 0);
			ms_feed(&p, &s);
			mm_check("3+0.4, then 3+0.6", mode, hz, 0, 0, 1);
			/* two gaps close together, a tilt in each */
			mm_start(&p, &s, mode, hz, id++);
			ms_gap(&s, 6, 0, 20);
			ms_run(&s, ms_n(hz, 0.05f, 1), 0, 0);
			ms_gap(&s, 6, 0, 20);
			ms_run(&s, ms_n(hz, 3, 4), 0, 0);
			ms_feed(&p, &s);
			mm_check("two gaps close together", mode, hz, 0, 0, 1);
			/* a slow turn (smoothed), plugged out and in, tilted by 60
			 * meanwhile: a new parser, its numbers from anew; present only
			 * after the first read (a batch), as the driver says it. Its
			 * first sample is a gap, and no more: the tilt is not the
			 * view's, the smoothing's tail of the turn before still is */
			mm_start(&p, &s, mode, hz, id++);
			input_motion_present(true, hz);
			ms_run(&s, ms_n(hz, 0.4f, 4), 0, 1.2f);
			ms_feed(&p, &s);
			imu_turned = imu_my = 0;
			input_motion_present(false, 0);
			imu_parser_init(&p);
			snprintf(p.serial, sizeof(p.serial), "MM%u", id - 1);
			s.seq = 3;
			s.t += 5000000;
			s.tilt += 60;
			{
				uint8_t f[80];

				ms_put(&s, f, mm_info(f, mode, hz));
			}
			ms_run(&s, s.batch, 0, 0);
			ms_feed(&p, &s);
			input_motion_present(true, hz);
			ms_run(&s, ms_n(hz, 3, 4), 0, 0);
			ms_feed(&p, &s);
			input_motion_present(false, 0);
			mm_check("plugged in again", mode, hz, 0, 0, 1);
			if (gyro && hz >= 104 && !(imu_turned < -0.012f && imu_turned > -0.035f)) {
				fprintf(stderr, "matrix plugged in again, %s, %g Hz: tail %.4f\n",
					mode == MM_GA ? "gyro+accel" : "gyro", (double)hz, (double)imu_turned);
				failures++;
			}
			/* plugged out and in (tilted by 60 meanwhile), a turn about
			 * the world's vertical right after the first read: its zero
			 * kept, gravity anew (a gyro alone cos 60 of it); and a zero
			 * not known yet is measured across it (0.6 s + 0.6 s still) */
			for (int zi = 0; zi < (gyro && hz >= 104 ? 2 : 1); zi++) {
				uint8_t f[80];

				mm_no_bias = zi;
				mm_start3(&p, &s, mode, hz, hz, id++, zi ? 0.6f : 0);
				mm_no_bias = false;
				input_motion_present(true, hz);
				input_motion_present(false, 0);
				imu_parser_init(&p);
				snprintf(p.serial, sizeof(p.serial), "MM%u", id - 1);
				s.seq = 3;
				s.t += 5000000;
				s.tilt += zi ? 0 : 60;	/* (a tilt: not still, rightly) */
				ms_put(&s, f, mm_info(f, mode, hz));
				ms_run(&s, s.batch, 0, 0);
				ms_feed(&p, &s);
				input_motion_present(true, hz);
				if (zi) {
					struct input_motion_info mi;

					ms_run(&s, ms_n(hz, 0.6f, 4), 0, 0);
					ms_feed(&p, &s);
					input_motion_info(&mi);
					input_motion_present(false, 0);
					if (!mi.bias_known) {
						fprintf(stderr, "matrix zero across a reconnect, %s, %g Hz: not known\n",
							mode == MM_GA ? "gyro+accel" : "gyro", (double)hz);
						failures++;
					}
					continue;
				}
				imu_turned = imu_my = 0;
				{
					int nt = ms_n(hz, 1, 4);

					ms_run_vert(&s, nt, 45 * hz / nt);
				}
				ms_run(&s, ms_n(hz, 2, 4), 0, 0);
				ms_feed(&p, &s);
				input_motion_present(false, 0);
				mm_check("plugged in again, a turn at once", mode, hz,
					 mode == MM_GA ? -45 : mode == MM_G ? -22.5f : 0, 0, hz >= 104 ? 0.6f : 2.5f);
			}
		}
	}
	/* the samples' times as a real one's: found late by a delay that creeps
	 * (the firmware's polling beats with the sensor's clock) and wraps; the
	 * intervals are skewed (most a little long, a few short): the period
	 * is their long-run mean, not their median */
	/* the delay creeps slowly (7 us a batch, wraps at 200 us: every ~100
	 * ms) or fast (70 us, wraps at 350 us: every 5 batches, as wide as on
	 * the real sensor), or every other batch is found 270 us late (two
	 * intervals' times apart by twice the delay's spread); and now and
	 * then a frame's time is found 0.9 ms late, and a data-ready is missed
	 * (a period more, no number for it): a window's intervals hold
	 * no wrap or a few, so only a measure over several windows is right.
	 * Within 0.3 % from the first measure on (a pause in the first window
	 * takes its interval's delay out), 0.15 % after the first second (a
	 * late time takes its two intervals' share of the delay out), all
	 * along, a second without samples and 900 lost in it in 8 places each
	 * (in the first window too) */
	for (int ji = 0; ji < 3; ji++)
		for (int pk = 0; pk < 8; pk++) {
			static const int pause_b[8] = { 5, 33, 70, 1000, 1006, 1015, 1500, 1501 };
			static const int lost_b[8] = { 12, 50, 2000, 2007, 2013, 2025, 6, 9 };
			const float real_us = 1e6f / 1137.0f;
			const uint32_t creep = ji == 1 ? 70 : 7, wrap = ji == 1 ? 350 : ji == 2 ? 1 : 200;
			uint32_t delay = 0, base;
			float worst = 0, worst1 = 0;

			mm_start3(&p, &s, MM_GA, 1125, 1137, id++, 0.01f);
			base = s.t;
			for (int b = 0; b < 3000; b++) {	/* 12000 samples, 10.6 s */
				uint32_t at;

				if (b == pause_b[pk])
					base += 1000000;
				if (b == lost_b[pk]) {
					base += (uint32_t)lrintf(900 * real_us);
					s.seq = (uint16_t)(s.seq + 900);
				}
				if (b % 97 == 13)
					base += (uint32_t)lrintf(real_us);	/* a data-ready missed */
				at = base + (uint32_t)lrintf(4 * b * real_us);
				delay = ji == 2 ? (uint32_t)(b % 2) * 270u : (delay + creep) % wrap;
				s.t = at + delay + (b % 50 == 25 ? 900 : 0);
				ms_run(&s, 4, 0, 0);
				if (b % 10 == 9) {
					ms_feed(&p, &s);
					if (p.period_measured) {
						float off = fabsf(p.period_us - real_us) / real_us;

						worst = fmaxf(worst, off);
						if (b >= 285)	/* a second on */
							worst1 = fmaxf(worst1, off);
					}
				}
			}
			if (!p.period_measured || worst >= 0.003f || worst1 >= 0.0015f) {
				fprintf(stderr, "matrix jittered times (model %d, place %d): off by %.3f %%, "
					"%.3f %% after a second\n", ji, pk, (double)worst * 100,
					(double)worst1 * 100);
				failures++;
			}
		}
	/* the jittered stream with nothing in it: the first window within
	 * 0.15 % (the delay's spread over a quarter second), 0.05 % after a
	 * second; and a data-ready missed right where the creeping delay wraps
	 * (the interval 879 - 280 us beyond its numbers: the closest a missed
	 * period comes to the jitter) in the first window: out, within 0.3 %
	 * (0.1 % after a second).
	 * A window with 900 lost or a second without samples in it is as long:
	 * its first measure after 0.22 s of samples at least */
	for (int ci = 0; ci < 6; ci++) {
		const float real_us = 1e6f / 1137.0f;
		const int model = ci < 3 ? ci : 1;
		uint32_t delay = 0, base, had = 0;
		float worst = 0, worst1 = 0;

		mm_start3(&p, &s, MM_GA, 1125, 1137, id++, 0.001f);
		base = s.t;
		for (int b = 0; b < 1500; b++) {
			uint32_t at;

			if (ci == 3 && b == 19)
				base += (uint32_t)lrintf(real_us);	/* missed, as the delay wraps */
			if (ci == 4 && b == 5) {
				base += (uint32_t)lrintf(900 * real_us);
				s.seq = (uint16_t)(s.seq + 900);
			}
			if (ci == 5 && b == 5)
				base += 1000000;
			at = base + (uint32_t)lrintf(4 * b * real_us);
			delay = model == 2 ? (uint32_t)(b % 2) * 270u : (delay + (model ? 70 : 7)) % (model ? 350 : 200);
			s.t = at + delay;
			ms_run(&s, 4, 0, 0);
			ms_feed(&p, &s);
			if (p.period_measured) {
				float off = fabsf(p.period_us - real_us) / real_us;

				if (!had)
					had = p.samples;
				worst = fmaxf(worst, off);
				if (b >= 285)
					worst1 = fmaxf(worst1, off);
			}
		}
		if (worst >= (ci < 3 ? 0.0015f : 0.003f) || worst1 >= (ci < 3 ? 0.0005f : 0.001f) ||
		    (ci >= 4 && had < 0.22f * 1137)) {
			fprintf(stderr, "jitter edge case %d: off by %.3f %%, %.3f %% after a second, "
				"measured after %u samples\n", ci, (double)worst * 100, (double)worst1 * 100, had);
			failures++;
		}
	}
	/* the info changed in one thing only (its name, its id, a channel,
	 * the magnetometer's or the temperature's bit, a unit, a noise): a new
	 * stream each (told, measured anew); the same info: none. And a stream
	 * numbered from 0, as the firmware's: its first frame counts */
	for (int vi = 0; vi <= 9; vi++) {
		static const char *const names[2] = { "MATRIX", "MATRIY" };
		uint8_t f[80];
		unsigned was;

		mm_start(&p, &s, MM_GA, 1000, id++);
		was = p.info_seq;
		ms_flush(&s);
		ms_put(&s, f, imu_info(f, names[vi == 1], vi == 2 ? 10 : 9,
				       (uint8_t)(vi == 3 ? 1 : 3 | (vi == 4 ? 4 : 0) | (vi == 5 ? 8 : 0)), 1000000,
				       vi == 6 ? 0.2f : 0.1f, vi == 7 ? 2.0f / 8192 : 1.0f / 8192,
				       vi == 8 ? 0.2f : 0.1f, vi == 9 ? 0.003f : 0.002f));
		ms_run(&s, 8, 0, 0);
		ms_feed(&p, &s);
		if (vi == 0)
			CHECK(p.info_seq == was && p.period_measured);
		else if (!(p.info_seq == was + 1 && !p.period_measured)) {
			fprintf(stderr, "info changed in field %d: seq %u -> %u, measured %d\n", vi, was,
				p.info_seq, p.period_measured);
			failures++;
		}
	}
	{
		uint8_t f[80];

		input_set_motion_calibration(NULL);
		imu_parser_init(&p);
		snprintf(p.serial, sizeof(p.serial), "MM%u", id++);
		imu_parser_feed(&p, f, mm_info(f, MM_GA, 1000));
		s.len = 0;
		s.pending = 0;
		s.seq = 0;
		s.hz = 1000;
		s.batch = 4;
		ms_run(&s, 8, 0, 0);
		ms_feed(&p, &s);
		CHECK(p.samples == 8);
	}
	/* what the driver logs of the rate (imu_rate_news()): refused once;
	 * a new info does not tell the old refusal; its measure, once; a
	 * change within 0.5..2x nothing; beyond: refused, back: measured;
	 * each new info's measure anew */
	{
		struct imu_rate_told told = { 0 };
		uint8_t f[80];

		mm_start2(&p, &s, MM_GA, 1000, 300, id++);
		CHECK(imu_rate_news(&p, &told) == IMU_RATE_REFUSED && imu_rate_news(&p, &told) == 0);
		ms_flush(&s);
		ms_put(&s, f, mm_info(f, MM_GA, 2000));
		s.hz = 2000;
		s.batch = 4;
		ms_run(&s, 200, 0, 0);		/* 0.1 s: not measured yet */
		ms_feed(&p, &s);
		CHECK(imu_rate_news(&p, &told) == 0);
		ms_run(&s, 1000, 0, 0);
		ms_feed(&p, &s);
		CHECK(imu_rate_news(&p, &told) == IMU_RATE_MEASURED && imu_rate_news(&p, &told) == 0);
		CHECK(fabsf(p.period_us - 500) < 1);
		s.hz = 3000;
		ms_run(&s, 9000, 0, 0);
		ms_feed(&p, &s);
		CHECK(imu_rate_news(&p, &told) == 0 && p.period_measured && fabsf(p.period_us - 333) < 1);
		s.hz = 8000;
		ms_run(&s, 8000, 0, 0);
		ms_feed(&p, &s);
		CHECK(imu_rate_news(&p, &told) == IMU_RATE_REFUSED && fabsf(p.period_us - 500) < 1);
		s.hz = 2000;
		ms_run(&s, 1200, 0, 0);
		ms_feed(&p, &s);
		CHECK(imu_rate_news(&p, &told) == IMU_RATE_MEASURED && fabsf(p.period_us - 500) < 1);
		/* another info, measured too: told for it */
		ms_flush(&s);
		ms_put(&s, f, mm_info(f, MM_GA, 1000));
		s.hz = 1000;
		ms_run(&s, 600, 0, 0);
		ms_feed(&p, &s);
		CHECK(imu_rate_news(&p, &told) == IMU_RATE_MEASURED && fabsf(p.period_us - 1000) < 1);
	}
	input_set_motion_calibration(NULL);

	free(s.buf);
	input_deinit();
	mainloop_free(ml);

	/* the driver: a sensor is live while its samples came within 1.5 s or 3
	 * of its periods (a slow one is not "gone" between two samples) */
	CHECK(imu_live(10000, 8500, 5, 1000) && !imu_live(10000, 8499, 5, 1000));	/* 1.5 s */
	CHECK(imu_live(10000, 7000, 5, 1e6f) && !imu_live(10000, 6999, 5, 1e6f));	/* 3 periods */
	CHECK(!imu_live(10000, 10000, 0, 1000));	/* none yet */
	/* ...and says once that they stopped: live, gone (said), still gone
	 * (not again), back, gone again (said) */
	{
		bool live = false;

		CHECK(!imu_watch(&live, 1000, 900, 5, 1000) && live);
		CHECK(imu_watch(&live, 3000, 900, 5, 1000) && !live);
		CHECK(!imu_watch(&live, 4000, 900, 5, 1000) && !live);
		CHECK(!imu_watch(&live, 5000, 4900, 9, 1000) && live);
		CHECK(imu_watch(&live, 7000, 4900, 9, 1000) && !live);
	}
}

static void test_imu(void)
{
	static uint8_t stream[4000 * IMU_SAMPLE_FRAME + 256];
	uint8_t status[36] = { 3, 0, 2, 0x0b }, v2[36] = { 2, 0, 1, 0x0b }, v2imu[28] = { 0 };
	struct imu_parser p;
	struct mainloop *ml = mainloop_new("imu");
	size_t n = 0, off;
	int i;

	CHECK(imu_crc16((const uint8_t *)"123456789", 9) == 0x29B1);	/* CCITT-FALSE check value */
	input_init(ml, NULL, on_imu_event, NULL);
	n += imu_info_test(stream + n);
	n += imu_frame(stream + n, 0x02, status, 36);
	/* 2 s still at 1000 Hz (the sensor's clock, 1125 Hz nominal), then 1 s
	 * turning at 32.8 deg/s: raw 537 = 32.78 deg/s at 2000 deg/s full scale;
	 * one sample lost */
	for (i = 0; i < 3000; i++)
		if (i != 2500)
			n += imu_sample(stream + n, 1000u * i, (uint16_t)(i + 65000),
					i < 2000 ? 0 : 537);
	stream[n++] = 0xA5;	/* junk between frames */
	stream[n++] = 0x00;
	imu_parser_init(&p);
	for (off = 0; off < n; off += 77)	/* in pieces that cut frames */
		imu_parser_feed(&p, stream + off, n - off < 77 ? n - off : 77);
	CHECK(p.have_status && p.imu_ok && p.samples == 2999 && p.bad_crc == 0);
	CHECK(p.proto == 3 && !strcmp(p.name, "TESTIMU") && p.info_seq == 1 && p.channels == 15);
	CHECK(fabsf(p.period_us - 1000) < 1);	/* measured by the sensor's clock */
	CHECK(p.batch_bytes == IMU_SAMPLE_FRAME);
	CHECK(imu_events > 0 && fabsf(imu_turned + 32.78f) < 1.5f);
	/* a frame with a bad CRC is skipped */
	n = imu_sample(stream, 3000000, (uint16_t)(3000 + 65000), 0);
	stream[10] ^= 1;
	imu_parser_feed(&p, stream, n);
	CHECK(p.bad_crc > 0 && p.samples == 2999);
	/* protocol v2 (firmware 0.1) is not read: its samples are dropped */
	n = imu_frame(stream, 0x02, v2, 36);
	v2imu[11] = 0x20;
	n += imu_frame(stream + n, 0x01, v2imu, 28);
	imu_parser_feed(&p, stream, n);
	CHECK(p.samples == 2999 && p.proto == 2 && !p.have_info);
	n = imu_info_test(stream);
	n += imu_frame(stream + n, 0x02, status, 36);
	imu_parser_feed(&p, stream, n);
	CHECK(p.proto == 3 && p.have_info);

	/* the tune for every game: sensitivity, inverted axes */
	{
		struct input_motion_tune t = { .sensitivity = 2, .invert_x = true }, got;
		FILE *f;

		input_set_motion_tune(&t);
		imu_turned = 0;
		for (i = 0; i < 1000; i++)
			n = imu_sample(stream + IMU_SAMPLE_FRAME * (size_t)i, 3001000u + 1000u * i,
				       (uint16_t)(i + 3001 + 65000), 537);
		imu_parser_feed(&p, stream, IMU_SAMPLE_FRAME * 1000);
		/* the period starts again from the nominal one after the v2 frames */
		CHECK(fabsf(imu_turned - 2 * 32.78f * p.period_us / 1000) < 3);
		input_set_motion_tune(&(struct input_motion_tune){ .sensitivity = 9 });
		input_motion_tune(&got);
		CHECK(got.sensitivity == INPUT_GYRO_SENS_MAX && !got.invert_x);
		input_set_motion_tune(NULL);
		input_motion_tune(&got);
		CHECK(got.sensitivity == 1 && !got.invert_x && !got.invert_y);
		/* kept with the calibration */
		f = fopen("test_gyro.conf", "w");
		fputs("gyro.sensitivity = 1.5\ngyro.invert_y = 1\ngyro.bogus = 1\n", f);
		fclose(f);
		CHECK(input_load_calibration("test_gyro.conf") == 0);
		input_motion_tune(&got);
		CHECK(got.sensitivity == 1.5f && got.invert_y && !got.invert_x);
		CHECK(input_save_calibration() == 0);
		input_set_motion_tune(NULL);
		CHECK(input_load_calibration("test_gyro.conf") == 0);
		input_motion_tune(&got);
		CHECK(got.sensitivity == 1.5f && got.invert_y);
		unlink("test_gyro.conf");
		input_set_motion_tune(NULL);
	}

	/* the sensor says its units and rate (unlike the one above: 833 Hz, 70
	 * mdps and 0.122 mg a count, noise 0.12 deg/s and 0.0006 g), batches of
	 * 3; core/input learns it from the info, before its samples */
	{
		uint8_t hdr[8 + 36], st3[36] = { 3, 0, 3, 0x1b };
		size_t m = 0;
		struct motion_cal c;
		FILE *f = fopen("test_cal.conf", "w");

		/* this sensor's calibration is waiting for it */
		fputs("gyro.FAKE-SER1 = right 0 1 0\n", f);
		fclose(f);
		CHECK(input_load_calibration("test_cal.conf") == 0);
		unlink("test_cal.conf");
		imu_parser_init(&p);
		snprintf(p.serial, sizeof(p.serial), "SER1");
		/* samples before the info: units unknown, dropped */
		memset(hdr, 0, sizeof(hdr));
		hdr[6] = 3;
		m += imu_frame(stream + m, 0x04, hdr, 8 + 36);
		m += imu_info(stream + m, "FAKE", 2, 1 | 2 | 8, 833000, 0.07f, 0.000122f, 0.12f, 0.0006f);
		m += imu_frame(stream + m, 0x02, st3, 36);
		imu_turned = 0;
		/* 3 s still, then 1 s at 45 deg/s about z (643 counts of 0.07) */
		for (i = 0; i < 4 * 833 / 3; i++) {
			uint32_t t = 3000000u + (uint32_t)((uint64_t)3 * i * 1000000000u / 833000);
			uint16_t sq = (uint16_t)(3 * i + 65000);
			int16_t gz = 3 * i >= 3 * 833 ? 643 : 0, az = 8197;	/* 1 g */

			memcpy(hdr, &t, 4);
			memcpy(hdr + 4, &sq, 2);
			hdr[6] = 3;
			for (int k = 0; k < 3; k++) {
				memset(hdr + 8 + 12 * k, 0, 12);
				memcpy(hdr + 8 + 12 * k + 4, &gz, 2);
				memcpy(hdr + 8 + 12 * k + 10, &az, 2);
			}
			m += imu_frame(stream + m, 0x04, hdr, 8 + 36);
		}
		for (off = 0; off < m; off += 61)
			imu_parser_feed(&p, stream + off, m - off < 61 ? m - off : 61);
		CHECK(p.proto == 3 && p.have_info && p.imu_id == 2 && !strcmp(p.name, "FAKE"));
		CHECK(p.info_seq == 1 && p.gyro_noise == 0.12f && p.accel_noise == 0.0006f);
		CHECK(p.channels == (1 | 2 | 8) && p.fake && p.imu_ok && p.batch_bytes == 50);
		CHECK(p.samples == 3 * (4 * 833 / 3) && p.bad_crc == 0);
		CHECK(p.period_measured && fabsf(p.period_us - 1e6f / 833) < 1);
		/* core/input: the sensor, its channels and noise, its calibration */
		CHECK(input_motion()->channels == (MOTION_CH_GYRO | MOTION_CH_ACCEL));
		CHECK(fabsf(input_motion()->still_gyro - 0.48f) < 1e-5f &&
		      input_motion()->still_accel == MOTION_STILL_ACCEL_MIN);	/* 4 x 0.0006, at least */
		CHECK(input_motion_calibration(&c) && c.axes_set && c.right[1] == 1);
		/* about 45 degrees to the left: x negative (the zero measured meanwhile) */
		CHECK(fabsf(imu_turned + 45) < 2.5f);
		/* a channel without units is not there */
		n = imu_info(stream, "FAKE", 2, 1 | 2 | 8, 833000, 0, 0.000122f, 0.12f, 0.0006f);
		imu_parser_feed(&p, stream, n);
		CHECK(p.channels == (2 | 8) && p.info_seq == 2 && input_motion()->channels == MOTION_CH_ACCEL);
		/* no sensor on the device: units forgotten, its samples dropped */
		n = imu_info(stream, "", 0, 0, 0, 0, 0, 0, 0);
		imu_parser_feed(&p, stream, n);
		CHECK(p.imu_id == 0 && !p.name[0] && !p.channels && p.info_seq == 3);
		input_set_motion_calibration(NULL);
	}

	/* each sensor its own calibration, by its id alone */
	{
		struct motion_cal c;
		FILE *f = fopen("test_cal.conf", "w");
		char text[1024] = "";

		fputs("gyro = bias 0.1 0.2 0.3 right -1 0 0\ngyro.FAKE-X1 = right 0 1 0\n", f);
		fclose(f);
		CHECK(input_load_calibration("test_cal.conf") == 0);
		/* no sensor named yet: no calibration; a line without a sensor is no one's */
		CHECK(!input_motion_calibration(&c) && !input_motion()->cal.axes_set);
		input_motion_sensor(&(struct input_motion_desc){ "AAA-1", "AAA", 3, 0.15f, 0.0022f, 1000 });
		CHECK(!input_motion_calibration(&c));
		CHECK(fabsf(input_motion()->still_gyro - 0.6f) < 1e-5f &&
		      fabsf(input_motion()->still_accel - 0.0088f) < 1e-6f);
		CHECK(fabsf(input_motion()->smooth_dps - 3.75f) < 1e-5f &&
		      fabsf(input_motion()->tight_dps - 0.3f) < 1e-6f);
		input_motion_sensor(&(struct input_motion_desc){ "FAKE-X1", "FAKE", 3, 0.12f, 0, 1000 });
		CHECK(input_motion_calibration(&c) && c.right[1] == 1 && !c.bias_set);
		CHECK(!input_motion()->bias_known && input_motion()->still_accel == MOTION_STILL_ACCEL);
		input_motion_sensor(&(struct input_motion_desc){ "FAKE-X2", "FAKE", 3, 0, 0, 1000 });
		CHECK(!input_motion_calibration(&c) && input_motion()->still_gyro == MOTION_STILL_GYRO);
		CHECK(input_motion()->smooth_dps == MOTION_SMOOTH_DPS);
		input_set_motion_calibration(&(struct motion_cal){ .bias_set = true, .bias = { 1, 2, 3 } });
		input_motion_sensor(&(struct input_motion_desc){ "AAA-1", "AAA", 3, 0.15f, 0.0022f, 1000 });
		input_set_motion_calibration(&(struct motion_cal){ .axes_set = true, .right = { 0, 0, 1 } });
		CHECK(input_save_calibration() == 0);
		f = fopen("test_cal.conf", "r");
		CHECK(f && fread(text, 1, sizeof(text) - 1, f) > 0);
		if (f)
			fclose(f);
		CHECK(strstr(text, "gyro.FAKE-X1 = right 0.0000 1.0000 0.0000\n"));
		CHECK(strstr(text, "gyro.FAKE-X2 = bias 1.0000 2.0000 3.0000\n"));
		CHECK(strstr(text, "gyro.AAA-1 = right 0.0000 0.0000 1.0000\n"));
		CHECK(!strstr(text, "\ngyro = "));
		CHECK(input_load_calibration("test_cal.conf") == 0);
		input_motion_sensor(&(struct input_motion_desc){ "FAKE-X2", "FAKE", 3, 0, 0, 1000 });
		CHECK(input_motion_calibration(&c) && c.bias[2] == 3);
		unlink("test_cal.conf");
		input_set_motion_calibration(NULL);
	}

	/* a sensor without an accelerometer: its own axes, from the calibration */
	{
		struct input_motion_info mi;
		struct motion_cal c = { .axes_set = true, .right = { 1, 0, 0 }, .up_set = true, .up = { 0, 0, 1 } };

		input_motion_sensor(&(struct input_motion_desc){ "GYRO-1", "GYRO", MOTION_CH_GYRO, 0.15f, 0, 1000 });
		input_motion_info(&mi);
		CHECK(mi.channels == MOTION_CH_GYRO && !mi.aim_x && !mi.aim_y && !mi.axes_set);
		imu_feed(1100, 0, 0, 0, 0, 0);	/* still: the zero, by the gyro alone */
		CHECK(input_motion()->bias_known);
		imu_turned = 0;
		imu_feed(500, 0, 0, 60, 0, 0);
		CHECK(imu_turned == 0);		/* no vertical known: nothing */
		input_set_motion_calibration(&c);
		input_motion_info(&mi);
		CHECK(mi.aim_x && mi.aim_y && mi.axes_set);
		imu_turned = 0;
		imu_feed(500, 0, 0, 60, 0, 0);	/* 30 degrees to the left about its vertical */
		CHECK(fabsf(imu_turned + 30) < 1);
		input_set_motion_calibration(NULL);
	}

	/* a sensor without a gyro: one made from gravity; up and down only */
	{
		struct input_motion_info mi;
		float y0;

		imu_my = 0;
		input_motion_sensor(&(struct input_motion_desc){ "ACC-1", "ACC", MOTION_CH_ACCEL, 0, 0.002f, 1000 });
		/* a gyro's zero in the calibration is not this sensor's to take */
		input_set_motion_calibration(&(struct motion_cal){ .axes_set = true, .right = { 1, 0, 0 },
								   .bias_set = true, .bias = { 1, 1, 1 } });
		CHECK(input_motion()->bias[0] == 0);
		input_motion_info(&mi);
		CHECK(mi.bias_known && !mi.aim_x && mi.aim_y);
		imu_feed(300, 0, 0, 0, 0, 0);
		y0 = imu_my;
		imu_turned = 0;
		imu_feed(500, 0, 0, 0, 0, 20);	/* the top 20 degrees towards the player */
		imu_feed(200, 0, 0, 0, 20, 20);
		CHECK(fabsf(imu_my - y0 - 20) < 1.5f && fabsf(imu_turned) < 0.5f);
		imu_turned = 0;
		imu_feed(500, 0, 0, 90, 20, 20);	/* a gyro's turn is not seen */
		CHECK(fabsf(imu_turned) < 0.5f);
		input_set_motion_calibration(NULL);
	}

	/* no gyro, plugged out and in again (or the stream lost for a while)
	 * while the device was turned: no jump of the view when it comes back */
	{
		imu_my = 0;
		input_motion_sensor(&(struct input_motion_desc){ "ACC-2", "ACC", MOTION_CH_ACCEL, 0, 0.002f, 1000 });
		input_set_motion_calibration(&(struct motion_cal){ .axes_set = true, .right = { 1, 0, 0 } });
		input_motion_present(true, 1000);
		imu_feed(2000, 0, 0, 0, 0, 0);
		input_motion_present(false, 0);
		/* input_motion_gap() itself (the parser calls it on a new stream:
		 * the matrix tests that path), then 40 samples, then present */
		input_motion_gap();
		imu_my = 0;
		imu_feed(40, 0, 0, 0, 60, 60);
		input_motion_present(true, 1000);
		imu_feed(1960, 0, 0, 0, 60, 60);
		CHECK(fabsf(imu_my) < 1);
		imu_feed(500, 0, 0, 0, 0, 0);	/* the gap in the stream */
		input_motion_gap();
		imu_my = 0;
		imu_feed(2000, 0, 0, 0, 60, 60);
		CHECK(fabsf(imu_my) < 1);
		input_motion_present(false, 0);
		input_set_motion_calibration(NULL);
	}

	/* no gyro, gaps in the stream (samples lost, or none for a while with
	 * their numbers going on) while the device tilts by 20 degrees each
	 * time: the turn made meanwhile is never the view's (no jump) */
	{
		/* rate, then segments: seconds of samples, and before them a gap of
		 * lost samples (seconds) or of time alone (seconds) */
		static const struct { float hz; float seg[3][3]; } sc[] = {
			{ 1000, { { 1, 0, 0 }, { 1, 0.05f, 0 } } },
			{ 1000, { { 1, 0, 0 }, { 1, 0.2f, 0 } } },
			{ 1000, { { 1, 0, 0 }, { 1, 0.5f, 0 } } },
			{ 1000, { { 1, 0, 0 }, { 1, 0.9f, 0 } } },
			/* two gaps close together */
			{ 1000, { { 1, 0, 0 }, { 0.1f, 0.05f, 0 }, { 1, 0.05f, 0 } } },
			{ 1000, { { 1, 0, 0 }, { 0.05f, 0.09f, 0 }, { 1, 0.02f, 0 } } },
			{ 1000, { { 1, 0, 0 }, { 0.3f, 0.05f, 0 }, { 1, 0.05f, 0 } } },
			{ 104, { { 2, 0, 0 }, { 0.5f, 0.09f, 0 }, { 2, 0.09f, 0 } } },
			{ 104, { { 2, 0, 0 }, { 1, 0.09f, 0 }, { 2, 0.06f, 0 } } },
			/* the numbers go on, the time jumps (the sensor set up again) */
			{ 1000, { { 1, 0, 0 }, { 1, 0, 0.2f } } },
			{ 1000, { { 1, 0, 0 }, { 1, 0, 1.1f } } },
			{ 1000, { { 1, 0, 0 }, { 1, 0, 1.5f } } },
		};

		for (unsigned si = 0; si < sizeof(sc) / sizeof(sc[0]); si++) {
			uint8_t hdr[8 + 12], st3[36] = { 3, 0, 3, 0x0b };
			uint16_t sq = 100;
			uint32_t t = 0, per = (uint32_t)lrintf(1e6f / sc[si].hz);
			float tilt = 0;
			size_t m = 0;

			imu_parser_init(&p);
			snprintf(p.serial, sizeof(p.serial), "GAP%u", si);
			m += imu_info(stream + m, "ACCONLY", 9, 2, (uint32_t)(sc[si].hz * 1000), 0, 1.0f / 8192,
				      0, 0.002f);
			m += imu_frame(stream + m, 0x02, st3, 36);
			/* the sensor known first, then its calibration */
			imu_parser_feed(&p, stream, m);
			CHECK(p.channels == 2 && input_motion()->channels == MOTION_CH_ACCEL);
			input_set_motion_calibration(&(struct motion_cal){ .axes_set = true,
									   .right = { 1, 0, 0 } });
			m = 0;
			for (int sg = 0; sg < 3 && sc[si].seg[sg][0] > 0; sg++) {
				int16_t ay = (int16_t)lrintf(sinf(tilt * 0.017453293f) * 8192);
				int16_t az = (int16_t)lrintf(cosf(tilt * 0.017453293f) * 8192);
				int ns = (int)lrintf(sc[si].seg[sg][0] * sc[si].hz);

				sq = (uint16_t)(sq + lrintf(sc[si].seg[sg][1] * sc[si].hz));
				t += (uint32_t)lrintf((sc[si].seg[sg][1] + sc[si].seg[sg][2]) * 1e6f);
				for (int i = 0; i < ns; i++) {
					memcpy(hdr, &t, 4);
					memcpy(hdr + 4, &sq, 2);
					hdr[6] = 1;
					hdr[7] = 0;
					memset(hdr + 8, 0, 12);
					memcpy(hdr + 8 + 8, &ay, 2);
					memcpy(hdr + 8 + 10, &az, 2);
					m += imu_frame(stream + m, 0x04, hdr, 8 + 12);
					sq++;
					t += per;
				}
				tilt += 20;	/* during the next gap */
			}
			imu_my = 0;
			imu_parser_feed(&p, stream, m);
			CHECK(input_motion()->cal.axes_set && fabsf(imu_my) < 1);
			if (fabsf(imu_my) >= 1)
				fprintf(stderr, "gap scenario %u: the view moved %.2f deg\n", si, (double)imu_my);
			input_set_motion_calibration(NULL);
		}
	}

	/* no gyro, plugged out and in again (a new port: a new parser), turned
	 * 60 degrees meanwhile; the driver says it is present only after its
	 * first read, here all of the samples: no jump */
	{
		uint16_t sq = 10;
		uint32_t t = 0;
		size_t m;

		imu_acc_start(&p, stream, "RECON", 1000);
		input_motion_present(true, 1000);
		m = imu_acc_samples(stream, &sq, &t, 1000, 1000, 0, 0);
		imu_parser_feed(&p, stream, m);
		input_motion_present(false, 0);
		imu_parser_init(&p);	/* open_port() */
		snprintf(p.serial, sizeof(p.serial), "RECON");
		sq = 7;			/* the device started its numbers again */
		t = 123456;
		imu_my = 0;
		m = imu_info(stream, "ACCONLY", 9, 2, 1000000, 0, 1.0f / 8192, 0, 0.002f);
		m += imu_acc_samples(stream + m, &sq, &t, 1000, 1500, 60, 60);
		imu_parser_feed(&p, stream, m);
		input_motion_present(true, 1000);
		CHECK(input_motion()->cal.axes_set && fabsf(imu_my) < 1);
		input_motion_present(false, 0);
		input_set_motion_calibration(NULL);
	}

	/* slow sensors without a gyro: a tilt of 20 degrees over 4 s is the
	 * view's (no step cut short, no "gap" at every sample) */
	{
		static const float hz[] = { 1, 2, 5 };

		for (unsigned hi = 0; hi < sizeof(hz) / sizeof(hz[0]); hi++) {
			uint16_t sq = 1;
			uint32_t t = 0;
			size_t m;
			char serial[16];

			snprintf(serial, sizeof(serial), "SLOW%u", hi);
			imu_acc_start(&p, stream, serial, hz[hi]);
			m = imu_acc_samples(stream, &sq, &t, hz[hi], (int)(4 * hz[hi]), 0, 0);
			imu_parser_feed(&p, stream, m);
			imu_my = 0;
			m = imu_acc_samples(stream, &sq, &t, hz[hi], (int)(4 * hz[hi]), 0, 20);
			m += imu_acc_samples(stream + m, &sq, &t, hz[hi], (int)(6 * hz[hi]), 20, 20);
			imu_parser_feed(&p, stream, m);
			CHECK(fabsf(imu_my - 20) < 2);
			if (fabsf(imu_my - 20) >= 2)
				fprintf(stderr, "%.0f Hz: the view moved %.2f deg of 20\n", (double)hz[hi],
					(double)imu_my);
			input_set_motion_calibration(NULL);
		}
	}

	/* the sensor's rate from its info reaches the made-up gyro: its noise
	 * estimate, so the thresholds, follow a new rate */
	{
		float still_fast, still_slow;
		size_t m;

		imu_acc_start(&p, stream, "RATE", 1000);
		still_fast = input_motion()->still_gyro;
		m = imu_info(stream, "ACCONLY", 9, 2, 104000, 0, 1.0f / 8192, 0, 0.002f);
		imu_parser_feed(&p, stream, m);
		still_slow = input_motion()->still_gyro;
		CHECK(still_fast > 0.9f && still_fast < 1.3f && still_slow > still_fast);
		input_set_motion_calibration(NULL);
	}

	/* neither: nothing to aim with, the samples are not used */
	{
		struct input_motion_info mi;

		input_motion_sensor(&(struct input_motion_desc){ "MAG-1", "MAG", 0, 0, 0, 1000 });
		input_motion_info(&mi);
		CHECK(!mi.aim_x && !mi.aim_y && !mi.channels);
		imu_turned = 0;
		imu_feed(1500, 0, 0, 60, 0, 0);
		CHECK(imu_turned == 0);
	}

	/* devices plugged in: the listener hears each change once */
	input_set_devices_cb(on_imu_devices);
	input_report_devices(INPUT_DEV_KEYBOARD | INPUT_DEV_MOUSE, INPUT_DEV_MOUSE);
	input_motion_present(true, 1000);
	input_motion_present(true, 1000);
	CHECK(imu_devices_calls == 2 && imu_devices_seen == (INPUT_DEV_MOUSE | INPUT_DEV_MOTION));
	CHECK(input_devices() == (INPUT_DEV_MOUSE | INPUT_DEV_MOTION));
	input_motion_present(false, 0);
	input_report_devices(INPUT_DEV_KEYBOARD | INPUT_DEV_MOUSE, 0);
	CHECK(imu_devices_calls == 4 && imu_devices_seen == 0);
	input_set_devices_cb(NULL);
	input_deinit();
	mainloop_free(ml);
}
#endif

struct rtp_capture {
	uint8_t pkt[16][RTP_HEADER + RTP_MAX_PAYLOAD];
	size_t len[16];
	int n;
};

static void rtp_capture(void *ud, const uint8_t *p, size_t len)
{
	struct rtp_capture *c = ud;

	if (c->n < 16) {
		memcpy(c->pkt[c->n], p, len);
		c->len[c->n++] = len;
	}
}

static void test_rtp(void)
{
	static uint8_t au[4000];
	static struct rtp_capture c;
	struct rtp_track t = { .ssrc = 0x11223344, .seq = 65535, .pt = 96 };
	int16_t pcm[4] = { 1, -2, 256, -32768 };
	uint8_t sr[64];
	size_t n, i;

	/* SPS (5 bytes), PPS (4), an IDR slice of 3000: three FU-A packets */
	n = 0;
	memcpy(au + n, "\0\0\0\1\x67\x42\xe0\x1f\x01", 9);
	n += 9;
	memcpy(au + n, "\0\0\0\1\x68\xce\x38\x80", 8);
	n += 8;
	memcpy(au + n, "\0\0\1\x65", 4);
	n += 4;
	for (i = 0; i < 2999; i++)
		au[n++] = (uint8_t)(i % 251 + 1);
	rtp_h264(&t, au, n, 90000, rtp_capture, &c);
	CHECK(c.n == 5);
	CHECK(c.len[0] == RTP_HEADER + 5 && c.pkt[0][RTP_HEADER] == 0x67 && !(c.pkt[0][1] & 0x80));
	CHECK(c.len[1] == RTP_HEADER + 4 && c.pkt[1][RTP_HEADER] == 0x68);
	CHECK(c.pkt[0][2] == 0xff && c.pkt[0][3] == 0xff && c.pkt[1][2] == 0 && c.pkt[1][3] == 0);
	/* FU-A: indicator 0x7c (NRI of 0x65, type 28), S then E, marker on the last */
	CHECK(c.pkt[2][RTP_HEADER] == 0x7c && c.pkt[2][RTP_HEADER + 1] == 0x85);
	CHECK(c.pkt[3][RTP_HEADER + 1] == 0x05 && !(c.pkt[3][1] & 0x80));
	CHECK(c.pkt[4][RTP_HEADER + 1] == 0x45 && (c.pkt[4][1] & 0x80));
	CHECK(c.len[2] - RTP_HEADER - 2 + c.len[3] - RTP_HEADER - 2 + c.len[4] - RTP_HEADER - 2 == 2999);
	CHECK(c.pkt[2][RTP_HEADER + 2] == 1 && c.pkt[4][c.len[4] - 1] == (uint8_t)(2998 % 251 + 1));
	CHECK(c.pkt[0][4] == 0 && c.pkt[0][5] == 1 && c.pkt[0][6] == 0x5f && c.pkt[0][7] == 0x90);
	CHECK(t.packets == 5);
	/* L16: big-endian */
	c.n = 0;
	t.pt = 97;
	rtp_l16(&t, pcm, 2, 480, rtp_capture, &c);
	CHECK(c.n == 1 && c.len[0] == RTP_HEADER + 8);
	CHECK(!memcmp(c.pkt[0] + RTP_HEADER, "\0\1\xff\xfe\x01\0\x80\0", 8));
	/* SR + SDES: whole words, the length fields right */
	n = rtcp_sr(&t, 1000000ULL * 1700000000, 1234, "bare_app", sr, sizeof(sr));
	CHECK(n % 4 == 0 && n == 28 + 4 * (size_t)(sr[31] + 1));
	CHECK(sr[1] == 200 && sr[3] == 6 && sr[29] == 202 && sr[37] == 8);
	CHECK(sr[8] == 0xe8 && sr[9] == 0xfe && sr[10] == 0x6f && sr[11] == 0x80);	/* NTP seconds */
}

/* What players send back: RR (+ SDES), SR with a block, BYE, PLI, junk */
static void test_rtcp_in(void)
{
	/* RR from 0x1234 about 0xcafe0001: 25% lost (64/256), -1 in all,
	 * highest 0x10005, jitter 900, LSR 0x00010000, DLSR 0x8000 (0.5 s) */
	static const uint8_t rr_sdes[] = {
		0x81, 201, 0, 7, 0, 0, 0x12, 0x34,
		0xca, 0xfe, 0, 1, 64, 0xff, 0xff, 0xff, 0, 1, 0, 5, 0, 0, 3, 0x84,
		0, 1, 0, 0, 0, 0, 0x80, 0,
		0x81, 202, 0, 2, 0, 0, 0x12, 0x34, 1, 2, 'p', 'c',
	};
	static const uint8_t sr_block[] = {
		0x81, 200, 0, 12, 0, 0, 0x12, 0x34,
		1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20,
		0xca, 0xfe, 0, 2, 3, 0, 0, 7, 0, 0, 0, 9, 0, 0, 0, 90, 0, 0, 0, 0, 0, 0, 0, 0,
	};
	static const uint8_t bye_pli[] = {
		0x81, 206, 0, 2, 0, 0, 0x12, 0x34, 0xca, 0xfe, 0, 1,
		0x81, 203, 0, 1, 0, 0, 0x12, 0x34,
	};
	static const uint8_t cut[] = { 0x81, 201, 0, 7, 0, 0, 0x12, 0x34, 0xca, 0xfe };
	static const uint8_t rtp[] = { 0x80, 96, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1 };
	struct rtcp_info in;
	struct rtcp_block b = { .dlsr = 0x8000 };	/* 0.5 s at the player */
	uint64_t at;

	CHECK(rtcp_parse(rr_sdes, sizeof(rr_sdes), &in));
	CHECK(in.blocks == 1 && !in.bye && !in.key_frame);
	CHECK(in.block[0].ssrc == 0xcafe0001 && in.block[0].fraction == 64 && in.block[0].lost == -1);
	CHECK(in.block[0].highest == 0x10005 && in.block[0].jitter == 900);
	CHECK(in.block[0].lsr == 0x10000 && in.block[0].dlsr == 0x8000);
	CHECK(rtcp_parse(sr_block, sizeof(sr_block), &in));
	CHECK(in.blocks == 1 && in.block[0].ssrc == 0xcafe0002 && in.block[0].fraction == 3 &&
	      in.block[0].lost == 7 && in.block[0].jitter == 90 && !in.block[0].lsr);
	CHECK(rtcp_parse(bye_pli, sizeof(bye_pli), &in));
	CHECK(in.blocks == 0 && in.bye && in.key_frame);
	CHECK(!rtcp_parse(cut, sizeof(cut), &in));	/* says 32 bytes, has 10 */
	CHECK(!rtcp_parse(rtp, sizeof(rtp), &in));
	/* the round trip: now - LSR - DLSR */
	at = 1000000ULL * 1700000000;
	b.lsr = rtcp_ntp_mid(at) - 0x18000;	/* our SR left 1.5 s ago */
	CHECK(rtcp_rtt_ms(&b, at) == 1000);
	b.lsr = 0;
	CHECK(rtcp_rtt_ms(&b, at) == -1);
}

struct ts_capture {
	uint8_t data[64 * TS_PACKET];
	size_t len;
	int groups;
};

static void ts_capture(void *ud, const uint8_t *p, size_t len)
{
	struct ts_capture *c = ud;

	CHECK(len % TS_PACKET == 0 && len <= TS_GROUP * TS_PACKET);
	if (c->len + len <= sizeof(c->data)) {
		memcpy(c->data + c->len, p, len);
		c->len += len;
	}
	c->groups++;
}

/* The payload of pid's packets from at, put together; their count */
static int ts_payload(const struct ts_capture *c, int pid, uint8_t *out, size_t *len, bool *pcr)
{
	size_t i;
	int n = 0, cc = -1;

	*len = 0;
	*pcr = false;
	for (i = 0; i < c->len; i += TS_PACKET) {
		const uint8_t *p = c->data + i;
		size_t off = 4;

		CHECK(p[0] == 0x47);
		if (((p[1] & 0x1f) << 8 | p[2]) != pid)
			continue;
		if (cc >= 0)
			CHECK((p[3] & 15) == ((cc + 1) & 15));
		cc = p[3] & 15;
		if (p[3] & 0x20) {
			if (n == 0 && p[4] >= 7 && (p[5] & 0x10))
				*pcr = true;
			off += 1 + p[4];
		}
		memcpy(out + *len, p + off, TS_PACKET - off);
		*len += TS_PACKET - off;
		n++;
	}
	return n;
}

static bool ts_pmt_check(const uint8_t *p, int pcr_pid, bool hdmv, int audio_type);

static void test_ts(void)
{
	static struct ts_capture c;
	static uint8_t au[1000], pay[16 * TS_PACKET];
	struct ts_mux m;
	int16_t pcm[480 * 2];
	size_t len, i;
	bool pcr;
	uint32_t crc = 0xffffffff;
	int b;

	ts_init(&m, TS_SOUND_LPCM);
	memcpy(au, "\0\0\0\1\x65", 5);	/* an IDR slice without SPS: the params go first */
	for (i = 5; i < sizeof(au); i++)
		au[i] = (uint8_t)i;
	ts_video(&m, au, sizeof(au), true, (const uint8_t *)"\0\0\0\1\x67\x42", 6, 99000, 90000,
		 ts_capture, &c);
	/* PAT, PMT, then the PES: 14 + 6 (AUD) + 6 + 1000 bytes in 6 packets */
	CHECK(c.len == 8 * TS_PACKET && c.groups == 2);
	CHECK(c.data[1] == 0x40 && c.data[2] == 0 && c.data[5] == 0);	/* PAT */
	for (i = 5; i < 5 + 16; i++)	/* its CRC checks out: 0 over the whole section */
		for (crc ^= (uint32_t)c.data[i] << 24, b = 0; b < 8; b++)
			crc = crc & 0x80000000 ? crc << 1 ^ 0x04c11db7 : crc << 1;
	CHECK(crc == 0);
	/* PMT: PCR on the sound, "HDMV" registered, H.264 and LPCM */
	CHECK(ts_pmt_check(c.data + TS_PACKET, TS_PID_AUDIO, true, 0x80));
	CHECK(ts_payload(&c, TS_PID_VIDEO, pay, &len, &pcr) == 6 && !pcr);	/* PCR on the sound */
	CHECK(len == 14 + 6 + 6 + 1000);
	CHECK(!memcmp(pay, "\0\0\1\xe0", 4) && pay[7] == 0x80 && pay[8] == 5);
	CHECK(pay[9] == 0x21 && pay[13] == (uint8_t)(99000 << 1 | 1));	/* PTS 99000 */
	CHECK(!memcmp(pay + 14, "\0\0\0\1\x09\xf0\0\0\0\1\x67\x42\0\0\0\1\x65", 17));
	CHECK(!memcmp(pay + 26 + 5, au + 5, sizeof(au) - 5));
	/* 10 ms of sound: one PES, 18 + 1920 bytes in 11 packets, the PCR in the first */
	c.len = 0;
	for (i = 0; i < 960; i++)
		pcm[i] = (int16_t)(i * 7);
	ts_audio(&m, pcm, 480, 99900, 90900, ts_capture, &c);
	CHECK(ts_payload(&c, TS_PID_AUDIO, pay, &len, &pcr) == 11 && pcr && len == 18 + 1920);
	CHECK(pay[3] == 0xbd && (pay[4] << 8 | pay[5]) == 3 + 5 + 4 + 1920);
	CHECK((pay[14] << 8 | pay[15]) == 1920 && pay[16] == 0x31 && pay[17] == 0x40);
	CHECK(pay[18 + 2 * 959] == (uint8_t)(959 * 7 >> 8) && pay[18 + 2 * 959 + 1] == (uint8_t)(959 * 7));
	/* Layer II frames are not for this program */
	c.len = 0;
	ts_mp2(&m, au, 576, 99900, 90900, ts_capture, &c);
	CHECK(c.len == 0);
}

/*
 * The PMT section in packet p: PID 0x1000, CRC right, the PCR on pcr_pid,
 * the registration "HDMV" in the program info or none at all, H.264 on the
 * video's PID and the sound (audio_type, 0: none) on the audio's
 */
static bool ts_pmt_check(const uint8_t *p, int pcr_pid, bool hdmv, int audio_type)
{
	const uint8_t *sec = p + 5;
	size_t len, i, es;
	uint32_t crc = 0xffffffff;
	int b;

	if (p[0] != 0x47 || ((p[1] & 0x1f) << 8 | p[2]) != TS_PID_PMT || !(p[1] & 0x40) || p[4] != 0 ||
	    sec[0] != 0x02)
		return false;
	len = (size_t)((sec[1] & 0x0f) << 8 | sec[2]) + 3;
	for (i = 0; i < len; i++)
		for (crc ^= (uint32_t)sec[i] << 24, b = 0; b < 8; b++)
			crc = crc & 0x80000000 ? crc << 1 ^ 0x04c11db7 : crc << 1;
	if (crc != 0 || ((sec[8] & 0x1f) << 8 | sec[9]) != pcr_pid)
		return false;
	i = (size_t)((sec[10] & 0x0f) << 8 | sec[11]);	/* program info */
	if (hdmv ? i != 6 || memcmp(sec + 12, "\x05\x04HDMV", 6) : i != 0)
		return false;
	es = 12 + i;
	if (sec[es] != 0x1b || ((sec[es + 1] & 0x1f) << 8 | sec[es + 2]) != TS_PID_VIDEO)
		return false;
	es += 5;
	if (!audio_type)
		return es == len - 4;
	return sec[es] == audio_type && ((sec[es + 1] & 0x1f) << 8 | sec[es + 2]) == TS_PID_AUDIO &&
	       es + 5 == len - 4;
}

/* The browser's program: Layer II (0x03) without a registration, a frame a
 * PES (0xC0) with its length and PTS, the PCR on it; and video alone */
static void test_ts_mp2(void)
{
	static struct ts_capture c;
	static uint8_t au[300], frame[576], pay[16 * TS_PACKET];
	struct ts_mux m;
	int16_t pcm[480 * 2] = { 0 };
	size_t len, i;
	bool pcr;

	ts_init(&m, TS_SOUND_MP2);
	memcpy(au, "\0\0\0\1\x65", 5);
	ts_video(&m, au, sizeof(au), true, (const uint8_t *)"\0\0\0\1\x67\x42", 6, 99000, 90000,
		 ts_capture, &c);
	CHECK(ts_pmt_check(c.data + TS_PACKET, TS_PID_AUDIO, false, 0x03));
	CHECK(ts_payload(&c, TS_PID_VIDEO, pay, &len, &pcr) == 2 && !pcr);
	/* LPCM is not for it */
	c.len = 0;
	ts_audio(&m, pcm, 480, 99900, 90900, ts_capture, &c);
	CHECK(c.len == 0);
	/* one frame: 14 + 576 bytes, 176 in the first packet (PCR), then 184 each */
	frame[0] = 0xff;
	frame[1] = 0xfd;
	for (i = 2; i < sizeof(frame); i++)
		frame[i] = (uint8_t)(i * 3);
	ts_mp2(&m, frame, sizeof(frame), 99900, 90900, ts_capture, &c);
	CHECK(ts_payload(&c, TS_PID_AUDIO, pay, &len, &pcr) == 4 && pcr);
	CHECK(!memcmp(pay, "\0\0\1\xc0", 4) && (pay[4] << 8 | pay[5]) == 3 + 5 + 576);
	CHECK(pay[6] == 0x84 && pay[7] == 0x80 && pay[8] == 5);
	CHECK(pay[9] == 0x21 && pay[13] == (uint8_t)(99900 << 1 | 1));	/* PTS 99900 */
	CHECK(!memcmp(pay + 14, frame, sizeof(frame)));
	/* the PCR: 90900 in its base */
	CHECK(c.data[5] == 0x10 && (c.data[6] << 25 | c.data[7] << 17 | c.data[8] << 9 | c.data[9] << 1 |
				     c.data[10] >> 7) == 90900);
	/* nothing at all is not sent */
	c.len = 0;
	ts_mp2(&m, frame, 0, 99900, 90900, ts_capture, &c);
	CHECK(c.len == 0);

	/* without sound: no audio in the PMT, the PCR on the video */
	c.len = 0;
	ts_init(&m, TS_SOUND_NONE);
	ts_video(&m, au, sizeof(au), true, NULL, 0, 99000, 90000, ts_capture, &c);
	CHECK(ts_pmt_check(c.data + TS_PACKET, TS_PID_VIDEO, false, 0));
	CHECK(ts_payload(&c, TS_PID_VIDEO, pay, &len, &pcr) == 2 && pcr);
	c.len = 0;
	ts_mp2(&m, frame, sizeof(frame), 99900, 90900, ts_capture, &c);
	CHECK(c.len == 0);
}

/* The stream's session ("stream on|off" of the FIFO, stream/session.h) */
static void test_stream_session(void)
{
	struct stream_session s = { 0 };
	const uint64_t idle = STREAM_SESSION_IDLE_MS;

	/* none: the setting */
	CHECK(!stream_session_want(&s, false, 0, 1000));
	CHECK(stream_session_want(&s, true, 0, 1000));
	CHECK(!stream_session_want(&s, false, 3, 1000));	/* players alone start nothing */
	stream_session_ask(&s, false, 1000);	/* off with none: nothing */
	CHECK(!s.on && !stream_session_want(&s, false, 0, 1000));

	/* on, nobody comes: a minute from the ask, to the millisecond */
	stream_session_ask(&s, true, 5000);
	CHECK(stream_session_want(&s, false, 0, 5000));
	CHECK(stream_session_want(&s, false, 0, 5000 + idle - 1));
	CHECK(!stream_session_want(&s, false, 0, 5000 + idle));
	CHECK(!s.on && !stream_session_want(&s, false, 0, 5000 + idle + 1));

	/* a player for a while: the minute from when it left */
	stream_session_ask(&s, true, 0);
	CHECK(stream_session_want(&s, false, 1, 10000));
	CHECK(stream_session_want(&s, false, 1, 10000 + 2 * idle));
	CHECK(stream_session_want(&s, false, 0, 100000));
	CHECK(stream_session_want(&s, false, 0, 100000 + idle - 1));
	CHECK(!stream_session_want(&s, false, 0, 100000 + idle));

	/* on again while it waits: counted from the new ask */
	stream_session_ask(&s, true, 0);
	CHECK(stream_session_want(&s, false, 0, 50000));
	stream_session_ask(&s, true, 50000);
	CHECK(stream_session_want(&s, false, 0, idle + 1000));
	CHECK(stream_session_want(&s, false, 0, 50000 + idle - 1));
	CHECK(!stream_session_want(&s, false, 0, 50000 + idle));

	/* off while a player plays: on until it goes, then at once */
	stream_session_ask(&s, true, 0);
	CHECK(stream_session_want(&s, false, 2, 1000));
	stream_session_ask(&s, false, 2000);
	CHECK(stream_session_want(&s, false, 1, 3000));
	CHECK(!stream_session_want(&s, false, 0, 3001));
	CHECK(!s.on && !s.ending);
	/* off with nobody: at once */
	stream_session_ask(&s, true, 0);
	stream_session_ask(&s, false, 10);
	CHECK(!stream_session_want(&s, false, 0, 11));
	/* on after an off not yet done: the off is forgotten */
	stream_session_ask(&s, true, 0);
	CHECK(stream_session_want(&s, false, 1, 5));
	stream_session_ask(&s, false, 6);
	stream_session_ask(&s, true, 7);
	CHECK(stream_session_want(&s, false, 0, 8) && stream_session_want(&s, false, 0, 7 + idle - 1));

	/* the setting on: the session's end stops nothing */
	stream_session_ask(&s, true, 0);
	CHECK(stream_session_want(&s, true, 0, idle));
	CHECK(!s.on && stream_session_want(&s, true, 0, idle + 1));
	stream_session_ask(&s, true, 0);
	stream_session_ask(&s, false, 1);
	CHECK(stream_session_want(&s, true, 0, 2));
}

/* libavcodec mapped into this process now */
static bool avcodec_mapped(void)
{
	char line[512];
	bool found = false;
	FILE *f = fopen("/proc/self/maps", "r");

	while (f && fgets(line, sizeof(line), f))
		found |= strstr(line, "libavcodec") != NULL;
	if (f)
		fclose(f);
	return found;
}

struct mp2_capture {
	uint8_t data[8][1024];
	size_t size[8];
	int64_t pts[8];
	int n;
};

static void mp2_capture(void *ud, const uint8_t *data, size_t size, int64_t pts)
{
	struct mp2_capture *c = ud;

	if (c->n < 8 && size <= sizeof(c->data[0])) {
		memcpy(c->data[c->n], data, size);
		c->size[c->n] = size;
		c->pts[c->n] = pts;
	}
	c->n++;
}

/*
 * The Layer II encoder through the libavcodec of this machine (the build
 * has FFmpeg's headers: FFMPEG_INCLUDE_DIR): frames of 576 bytes (192
 * kbit/s at 48 kHz), MPEG-1 Layer II headers, a frame every 1152 samples
 * however they are fed; the library unloaded by mp2_close(). A library
 * that is not there or has no mp2fixed: NULL.
 */
static void test_mp2(void)
{
	static struct mp2_capture c;
	static int16_t pcm[2 * 3000];
	struct mp2 *e;
	int i;

	CHECK(!mp2_open("libbare_app_no_such_library.so"));
	CHECK(!mp2_open("libm.so.6"));	/* loads, has no encoder */
	CHECK(!avcodec_mapped());
	e = mp2_open(NULL);
#ifndef HAVE_MP2_TEST
	if (!e) {
		printf("test_mp2: no libavcodec with mp2fixed here, skipped\n");
		return;
	}
#endif
	CHECK(e != NULL);
	if (!e)
		return;
	CHECK(avcodec_mapped());
	for (i = 0; i < 3000; i++)
		pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(8000 * ((i / 24) & 1 ? 1 : -1));
	/* 1000 samples: no frame yet; 1000 more: one; then 1000: two */
	CHECK(mp2_feed(e, pcm, 1000, mp2_capture, &c) == 0 && c.n == 0);
	CHECK(mp2_feed(e, pcm + 2000, 1000, mp2_capture, &c) == 0 && c.n == 1);
	CHECK(mp2_feed(e, pcm + 4000, 1000, mp2_capture, &c) == 0 && c.n == 2);
	/* 10 ms chunks, as the route's: 3 * 480 more samples, 4440 in all: 3 frames */
	for (i = 0; i < 3; i++)
		CHECK(mp2_feed(e, pcm, 480, mp2_capture, &c) == 0);
	CHECK(c.n == 3);
	CHECK(c.pts[0] <= 0 && c.pts[0] > -MP2_FRAME);
	for (i = 0; i < 3 && i < c.n; i++) {
		CHECK(c.size[i] == 576);
		/* sync, MPEG-1, Layer II, no CRC; 192 kbit/s, 48 kHz, no padding */
		CHECK(c.data[i][0] == 0xff && c.data[i][1] == 0xfd && c.data[i][2] == 0xa4);
		/* the encoder's delay (481 samples) before them: the PTS of
		 * a frame is that of its first sample in the decoder's output */
		CHECK(c.pts[i] == c.pts[0] + (int64_t)i * MP2_FRAME);
	}
	mp2_close(e);
	CHECK(!avcodec_mapped());	/* dlclose took it out again */
}

static void test_msgq(void)
{
	struct msgq *q = msgq_new(sizeof(int), 3);
	int v, i;

	for (i = 1; i <= 3; i++)
		CHECK(msgq_post(q, &i));
	i = 4;
	CHECK(!msgq_post(q, &i));		/* full */
	for (i = 1; i <= 3; i++) {
		CHECK(msgq_pop(q, &v));
		CHECK(v == i);			/* FIFO */
	}
	CHECK(!msgq_pop(q, &v));
	msgq_free(q);
}

static void test_ctx(void)
{
	struct gui_ctx snap;
	struct gui_ctx *c;

	CHECK(ctx_init() == 0);
	CHECK(ctx_snapshot(&snap) == CTX_ALL);	/* first snapshot: everything */
	CHECK(ctx_snapshot(&snap) == 0);

	/* two writes before the view looks: one change, latest value */
	c = ctx_lock();
	c->power.capacity = 50;
	ctx_unlock(CTX_POWER);
	c = ctx_lock();
	c->power.capacity = 49;
	c->display.brightness = 70;
	ctx_unlock(CTX_POWER | CTX_DISPLAY);
	CHECK(ctx_snapshot(&snap) == (CTX_POWER | CTX_DISPLAY));
	CHECK(snap.power.capacity == 49);
	CHECK(snap.display.brightness == 70);
	ctx_deinit();
}

static void test_nav(void)
{
	struct control_env env = { 0 };
	struct gui_action a;
	struct gui_ctx snap;

	CHECK(ctx_init() == 0);
	ctl_nav.init(&env);
	ctx_snapshot(&snap);
	CHECK(ctx_screen(&snap) == SCREEN_HOME);

	a = (struct gui_action){ .type = ACT_BACK, .arg = 0 };
	ctl_nav.on_action(&a);			/* home has nothing to go back to */
	CHECK(ctx_snapshot(&snap) == 0);

	a = (struct gui_action){ .type = ACT_OPEN_SCREEN, .arg = SCREEN_SETTINGS };
	ctl_nav.on_action(&a);
	ctl_nav.on_action(&a);			/* same screen twice: one entry */
	CHECK(ctx_snapshot(&snap) == CTX_NAV);
	CHECK(ctx_screen(&snap) == SCREEN_SETTINGS && snap.nav.depth == 2);

	a = (struct gui_action){ .type = ACT_OPEN_SCREEN, .arg = SCREEN_COUNT };
	ctl_nav.on_action(&a);			/* invalid id ignored */
	CHECK(ctx_snapshot(&snap) == 0);

	a = (struct gui_action){ .type = ACT_BACK, .arg = 0 };
	ctl_nav.on_action(&a);
	CHECK(ctx_snapshot(&snap) == CTX_NAV);
	CHECK(ctx_screen(&snap) == SCREEN_HOME && snap.nav.depth == 1);

	/* out of a game: home, from wherever it was started */
	{
		static const enum screen_id from[][3] = {
			{ SCREEN_GAME },				/* home */
			{ SCREEN_LIBRARY, SCREEN_GAME },		/* the library */
			{ SCREEN_SETTINGS, SCREEN_GAME },		/* the stress test */
			{ SCREEN_TASKS, SCREEN_OPTIONS, SCREEN_GAME },	/* brought back */
		};

		for (size_t i = 0; i < sizeof(from) / sizeof(from[0]); i++) {
			for (int k = 0; k < 3 && from[i][k] != SCREEN_HOME; k++) {
				a = (struct gui_action){ .type = ACT_OPEN_SCREEN, .arg = from[i][k] };
				ctl_nav.on_action(&a);
			}
			ctx_snapshot(&snap);
			CHECK(ctx_screen(&snap) == SCREEN_GAME);
			a = (struct gui_action){ .type = ACT_BACK, .arg = 0 };
			ctl_nav.on_action(&a);
			CHECK(ctx_snapshot(&snap) == CTX_NAV);
			CHECK(ctx_screen(&snap) == SCREEN_HOME && snap.nav.depth == 1);
		}
	}

	/* any other screen: one back */
	a = (struct gui_action){ .type = ACT_OPEN_SCREEN, .arg = SCREEN_SETTINGS };
	ctl_nav.on_action(&a);
	a = (struct gui_action){ .type = ACT_OPEN_SCREEN, .arg = SCREEN_WIFI };
	ctl_nav.on_action(&a);
	a = (struct gui_action){ .type = ACT_BACK, .arg = 0 };
	ctl_nav.on_action(&a);
	ctx_snapshot(&snap);
	CHECK(ctx_screen(&snap) == SCREEN_SETTINGS && snap.nav.depth == 2);
	ctx_deinit();
}

static void test_uevent(void)
{
	static const char msg[] =
		"add@/devices/platform/adc-joystick/input/input5/event5\0"
		"ACTION=add\0DEVPATH=/devices/platform/adc-joystick/input/input5/event5\0"
		"SUBSYSTEM=input\0MAJOR=13\0MINOR=69\0DEVNAME=input/event5\0SEQNUM=1234";
	static const char udev[] = "libudev\0\xfe\xed\xca\xfe";
	char buf[sizeof(msg)];
	struct uevent ev;

	memcpy(buf, msg, sizeof(msg));
	CHECK(uevent_parse(buf, sizeof(buf), &ev) == 0);
	CHECK(!strcmp(ev.action, "add") && !strcmp(ev.subsystem, "input"));
	CHECK(ev.devname && !strcmp(ev.devname, "input/event5"));
	CHECK(ev.name == NULL);

	memcpy(buf, udev, sizeof(udev));
	CHECK(uevent_parse(buf, sizeof(udev), &ev) < 0);	/* udev monitor format ignored */
}

static void quit_cb(void *ud)
{
	mainloop_quit(ud);
}

static void test_config(void)
{
	const char *path = "test_config.conf";
	struct mainloop *ml = mainloop_new("test");
	FILE *f;

	unlink(path);
	config_open(ml, path);
	CHECK(config_get("lang") == NULL);
	CHECK(config_get_int("brightness", -1) == -1);
	config_set("lang", "ru");
	config_set_int("brightness", 55);
	config_close();				/* writes the delayed save now */

	f = fopen(path, "r");
	CHECK(f != NULL);
	if (f)
		fclose(f);
	config_open(ml, path);
	CHECK(config_get("lang") && !strcmp(config_get("lang"), "ru"));
	CHECK(config_get_int("brightness", -1) == 55);
	config_close();
	unlink(path);

	config_open(ml, NULL);			/* memory only */
	config_set("lang", "en");
	CHECK(!strcmp(config_get("lang"), "en"));
	config_close();

	/* held (the memory calibration freezes /data): the delayed save waits,
	 * the file stays as it was; let go, what waited is written at once */
	{
		char line[64] = "";
		struct stat st0, st1;

		unlink(path);
		config_open(ml, path);
		config_set("lang", "ru");
		config_close();
		CHECK(stat(path, &st0) == 0);
		config_open(ml, path);
		config_hold(true);
		config_set("lang", "en");
		mainloop_add_timer(ml, 1300, 0, quit_cb, ml);	/* the 1 s save timer fires, held */
		mainloop_run(ml);
		f = fopen(path, "r");
		while (f && fgets(line, sizeof(line), f) && strncmp(line, "lang=", 5))
			;
		if (f)
			fclose(f);
		CHECK(!strcmp(line, "lang=ru\n"));	/* not written while held */
		CHECK(stat(path, &st1) == 0 && st1.st_ino == st0.st_ino);
		config_hold(false);			/* written now, no timer needed */
		f = fopen(path, "r");
		while (f && fgets(line, sizeof(line), f) && strncmp(line, "lang=", 5))
			;
		if (f)
			fclose(f);
		CHECK(!strcmp(line, "lang=en\n"));
		CHECK(stat(path, &st1) == 0 && st1.st_ino != st0.st_ino);
		/* held and let go with nothing changed: no write */
		config_hold(true);
		config_hold(false);
		CHECK(stat(path, &st0) == 0 && st0.st_ino == st1.st_ino);
		config_close();
		unlink(path);
	}
	/* the next tests set settings too: in memory, never on this loop (it
	 * goes now) nor into this file (ASan: a save timer on a freed loop) */
	config_open(NULL, NULL);
	mainloop_free(ml);
}

/* Producer fills every pixel of a frame with its number; a torn frame
 * would mix two numbers, a lost order would go backwards. */
#define MB_FRAMES 3000

static void *mb_producer(void *arg)
{
	struct mailbox *mb = arg;
	uint32_t n;
	int i;

	for (n = 1; n <= MB_FRAMES; n++) {
		struct hal_fb *fb = mailbox_begin(mb);

		for (i = 0; i < fb->width * fb->height; i++)
			fb->pixels[i] = n;
		mailbox_end(mb);
	}
	return NULL;
}

static void test_mailbox(void)
{
	struct mailbox *mb = mailbox_new(64, 32);
	uint32_t last = 0, taken = 0;
	pthread_t t;
	int i, torn = 0, backwards = 0;

	CHECK(mb && mailbox_take(mb) == NULL);
	pthread_create(&t, NULL, mb_producer, mb);
	while (last < MB_FRAMES) {
		struct hal_fb *fb = mailbox_take(mb);

		if (!fb)
			continue;
		for (i = 1; i < fb->width * fb->height; i++)
			torn += fb->pixels[i] != fb->pixels[0];
		backwards += fb->pixels[0] <= last;
		last = fb->pixels[0];
		taken++;
	}
	pthread_join(t, NULL);
	CHECK(torn == 0);
	CHECK(backwards == 0);
	CHECK(taken + mailbox_dropped(mb) == MB_FRAMES);
	mailbox_free(mb);
}

/* ---- input: repeat and stick -> D-pad, driven by a real loop ---------- */

static struct {
	int down, up, repeats;
	enum gp_button last;
} seen;

static void on_input(const struct gp_event *ev, void *ud)
{
	(void)ud;
	if (ev->type != GP_EV_BUTTON)
		return;
	seen.last = ev->code;
	if (ev->repeat)
		seen.repeats++;
	else if (ev->pressed)
		seen.down++;
	else
		seen.up++;
}

static void release_right(void *ud)
{
	input_report_button(GP_RIGHT, false);
	mainloop_quit(ud);
}

/* The touch filter through the module, steps on timers: a stick that
 * sends nothing more is let through by the module's own timer */
static int touch_step;

static void touch_steps(void *ud)
{
	struct mainloop *ml = ud;
	uint32_t next = 0;

	switch (touch_step++) {
	case 0:	/* half the time: held back */
		CHECK(input_axis(GP_AXIS_RX) == 0);
		next = JOY_TOUCH_MS;
		break;
	case 1:	/* past it, no new reading: through */
		CHECK(NEAR(input_axis(GP_AXIS_RX), 0.25f / 0.85f));
		input_report_axis(GP_AXIS_RX, 0.1f);
		CHECK(input_axis(GP_AXIS_RX) == 0);
		input_report_axis(GP_AXIS_RX, 0.4f);	/* out again: held back again */
		CHECK(input_axis(GP_AXIS_RX) == 0);
		next = JOY_TOUCH_MS / 2;
		break;
	case 2:	/* a touch: back before the time, the timer must not let it through */
		CHECK(input_axis(GP_AXIS_RX) == 0);
		input_report_axis(GP_AXIS_RX, 0.1f);
		next = JOY_TOUCH_MS;
		break;
	default:
		CHECK(input_axis(GP_AXIS_RX) == 0);
		mainloop_quit(ml);
		return;
	}
	mainloop_add_timer(ml, next, 0, touch_steps, ml);
}

static void test_touch_filter(void)
{
	struct input_config cfg = { .repeat_delay_ms = 50, .repeat_period_ms = 20,
				    .stick_press = 0.5f, .stick_release = 0.3f };
	struct input_stick_tune t = { .deadzone = 0.15f, .sensitivity = 1, .touch_filter = true };
	struct mainloop *ml = mainloop_new("test");

	input_init(ml, &cfg, on_input, NULL);
	input_set_stick_tune(1, &t);
	input_report_axis(GP_AXIS_RX, 0.4f);
	CHECK(input_axis(GP_AXIS_RX) == 0);
	touch_step = 0;
	mainloop_add_timer(ml, JOY_TOUCH_MS / 2, 0, touch_steps, ml);
	mainloop_run(ml);
	CHECK(touch_step == 4);
	input_report_axis(GP_AXIS_RX, 0.6f);	/* far: at once */
	CHECK(NEAR(input_axis(GP_AXIS_RX), 0.45f / 0.85f));
	input_report_axis(GP_AXIS_RX, 0);
	t.touch_filter = false;			/* off: at once */
	input_set_stick_tune(1, &t);
	input_report_axis(GP_AXIS_RX, 0.4f);
	CHECK(NEAR(input_axis(GP_AXIS_RX), 0.25f / 0.85f));
	input_deinit();
	mainloop_free(ml);
}

static void test_input(void)
{
	struct input_config cfg = { .repeat_delay_ms = 50, .repeat_period_ms = 20,
				    .stick_press = 0.5f, .stick_release = 0.3f };
	struct mainloop *ml = mainloop_new("test");

	input_init(ml, &cfg, on_input, NULL);

	/* stick: past press -> UP, inside hysteresis -> still UP, back -> released */
	input_report_axis(GP_AXIS_LY, -0.7f);
	CHECK(seen.down == 1 && seen.last == GP_UP && (input_buttons() & GP_BIT(GP_UP)));
	input_report_axis(GP_AXIS_LY, -0.4f);
	CHECK(seen.up == 0);
	input_report_axis(GP_AXIS_LY, 0);
	CHECK(seen.up == 1 && !(input_buttons() & GP_BIT(GP_UP)));

	/* D-pad held stays pressed even when the stick lets go of the same direction */
	input_report_button(GP_UP, true);
	input_report_axis(GP_AXIS_LY, -0.9f);
	input_report_axis(GP_AXIS_LY, 0);
	CHECK(input_buttons() & GP_BIT(GP_UP));
	input_report_button(GP_UP, false);

	/* held direction repeats: 50 ms delay, then every 20 ms; hold for 130 ms */
	memset(&seen, 0, sizeof(seen));
	input_report_button(GP_RIGHT, true);
	mainloop_add_timer(ml, 130, 0, release_right, ml);
	mainloop_run(ml);
	CHECK(seen.down == 1 && seen.up == 1);
	CHECK(seen.repeats >= 3 && seen.repeats <= 5);

	/* a stick's dead zone and sensitivity, kept in range, from and to the file */
	{
		const char *path = "test_sticks.conf";
		struct input_stick_tune t = { .deadzone = 0.2f, .sensitivity = 2 };
		FILE *f;

		input_set_stick_tune(1, &t);
		input_report_axis(GP_AXIS_RX, 0.1f);	/* in the dead zone */
		CHECK(NEAR(input_axis(GP_AXIS_RX), 0));
		input_report_axis(GP_AXIS_RX, 0.4f);	/* (0.4 - 0.2) / 0.8 * 2 */
		CHECK(NEAR(input_axis(GP_AXIS_RX), 0.5f));
		input_report_axis(GP_AXIS_RX, 0.9f);	/* cut at the edge */
		CHECK(NEAR(input_axis(GP_AXIS_RX), 1));
		t.deadzone = 3, t.sensitivity = 0;
		input_set_stick_tune(1, &t);
		input_stick_tune(1, &t);
		CHECK(NEAR(t.deadzone, INPUT_DEADZONE_MAX) && NEAR(t.sensitivity, INPUT_SENS_MIN));

		f = fopen(path, "w");
		CHECK(f != NULL);
		if (f) {
			fputs("left.deadzone = 0.07\nleft.sensitivity = 1.25\nright.bogus = 1\n", f);
			fclose(f);
		}
		CHECK(input_load_calibration(path) == 0);
		input_stick_tune(0, &t);
		CHECK(NEAR(t.deadzone, 0.07f) && NEAR(t.sensitivity, 1.25f));
		input_set_stick_tune(0, NULL);	/* the default: cfg's dead zone */
		input_stick_tune(0, &t);
		CHECK(NEAR(t.deadzone, cfg.stick_deadzone) && NEAR(t.sensitivity, 1));
		t.deadzone = 0.3f;
		input_set_stick_tune(0, &t);
		CHECK(input_save_calibration() == 0);
		input_set_stick_tune(0, NULL);
		CHECK(input_load_calibration(path) == 0);
		input_stick_tune(0, &t);
		CHECK(NEAR(t.deadzone, 0.3f));
		unlink(path);
		input_report_axis(GP_AXIS_RX, 0);
	}

	/* a platform's default (the OGA's): the sticks get it, a file without
	 * the new fields keeps them, the file keeps them all */
	{
		const char *path = "test_sticks.conf";
		const struct input_stick_tune oga = { .deadzone = 0.15f, .deadzone_down = 0.25f,
						      .sensitivity = 1, .touch_filter = true };
		struct input_stick_tune t;
		FILE *f;

		input_set_stick_tune_default(&oga);
		input_stick_tune(1, &t);
		CHECK(NEAR(t.deadzone_down, 0.25f) && t.touch_filter && !t.snapback);
		f = fopen(path, "w");
		CHECK(f != NULL);
		if (f) {
			fputs("left.deadzone = 0.20\nleft.snapback = 1\n", f);
			fclose(f);
		}
		CHECK(input_load_calibration(path) == 0);
		input_stick_tune(0, &t);
		CHECK(NEAR(t.deadzone, 0.2f) && t.snapback && NEAR(t.deadzone_down, 0.25f) &&
		      t.touch_filter);
		t.deadzone_down = 0.3f;
		t.touch_filter = false;
		input_set_stick_tune(0, &t);
		CHECK(input_save_calibration() == 0);
		input_set_stick_tune(0, NULL);
		input_stick_tune(0, &t);
		CHECK(NEAR(t.deadzone, 0.15f) && t.touch_filter);	/* the platform's */
		CHECK(input_load_calibration(path) == 0);
		input_stick_tune(0, &t);
		CHECK(NEAR(t.deadzone_down, 0.3f) && !t.touch_filter && t.snapback);
		unlink(path);
		input_set_stick_tune_default(NULL);
		input_stick_tune(0, &t);
		CHECK(NEAR(t.deadzone, cfg.stick_deadzone) && t.deadzone_down == 0 &&
		      !t.touch_filter);
	}


	input_deinit();
	mainloop_free(ml);
}

static struct {
	int keys, key_code, key_pressed, buttons, button, button_pressed, moves, mbuttons;
} hid_seen;
static bool hid_raw;
static bool hid_mouse_only;	/* a game that takes the mouse but not the keys (Doom) */

static void on_hid_input(const struct gp_event *ev, void *ud)
{
	(void)ud;
	if (ev->type == GP_EV_KEY) {
		hid_seen.keys++;
		hid_seen.key_code = ev->code;
		hid_seen.key_pressed = ev->pressed;
	} else if (ev->type == GP_EV_BUTTON && !ev->repeat) {
		hid_seen.buttons++;
		hid_seen.button = ev->code;
		hid_seen.button_pressed = ev->pressed;
	} else if (ev->type == GP_EV_MOUSE_MOVE) {
		hid_seen.moves++;
	} else if (ev->type == GP_EV_MOUSE_BUTTON) {
		hid_seen.mbuttons++;
	}
}

static bool hid_raw_query(bool mouse)
{
	return hid_raw || (mouse && hid_mouse_only);
}

/* Keyboards and mice: gamepad buttons in the UI, as they are to a game */
static void test_hid(void)
{
	struct mainloop *ml = mainloop_new("test");

	input_init(ml, NULL, on_hid_input, NULL);
	input_set_raw_query(hid_raw_query);
	memset(&hid_seen, 0, sizeof(hid_seen));
	hid_raw = false;
	input_report_key(28 /* KEY_ENTER */, true);
	CHECK(hid_seen.buttons == 1 && hid_seen.button == GP_A && hid_seen.button_pressed);
	hid_raw = true;		/* a game comes to the front: the release still frees A */
	input_report_key(28, false);
	CHECK(hid_seen.buttons == 2 && hid_seen.button == GP_A && !hid_seen.button_pressed);
	CHECK(hid_seen.keys == 0);
	input_report_key(30 /* KEY_A */, true);
	CHECK(hid_seen.keys == 1 && hid_seen.key_code == 30 && hid_seen.key_pressed);
	hid_raw = false;	/* back to the menu: the game still gets the release */
	input_report_key(30, false);
	CHECK(hid_seen.keys == 2 && !hid_seen.key_pressed);
	input_report_key(30, true);	/* a letter means nothing to the menu */
	input_report_key(30, false);
	CHECK(hid_seen.keys == 2 && hid_seen.buttons == 2);
	input_report_mouse_move(5, 0, 0);
	input_report_mouse_button(0, true);
	CHECK(hid_seen.moves == 0 && hid_seen.mbuttons == 0);
	hid_raw = true;
	input_report_mouse_move(5, -3, 1);
	input_report_mouse_button(0, true);
	hid_raw = false;
	input_report_mouse_button(0, false);
	CHECK(hid_seen.moves == 1 && hid_seen.mbuttons == 2);
	hid_mouse_only = true;	/* the mouse as it is, keys as buttons */
	input_report_mouse_move(1, 1, 0);
	input_report_key(28, true);
	input_report_key(28, false);
	CHECK(hid_seen.moves == 2 && hid_seen.keys == 2 && hid_seen.buttons == 4 && hid_seen.button == GP_A);
	hid_mouse_only = false;
	CHECK(input_key_button(1 /* KEY_ESC */) == GP_B && input_key_button(30) == GP_NONE);
	input_deinit();
	mainloop_free(ml);
}

static void test_volume(void)
{
	/* rk817 "Master Playback Volume": -95..0 dB in 0.01 dB */
	int p, db, back;

	CHECK(volume_db_to_percent(-9500, -9500, 0) == 0);
	CHECK(volume_db_to_percent(0, -9500, 0) == 100);
	CHECK(volume_percent_to_db(0, -9500, 0) == -9500);
	CHECK(volume_percent_to_db(100, -9500, 0) == 0);
	/* half way sounds like half: about -18 dB, nowhere near -47.5 */
	db = volume_percent_to_db(50, -9500, 0);
	CHECK(db > -2000 && db < -1600);
	for (p = 0; p <= 100; p++) {
		db = volume_percent_to_db(p, -9500, 0);
		back = volume_db_to_percent(db, -9500, 0);
		CHECK(back == p);
		if (p > 0)
			CHECK(db > volume_percent_to_db(p - 1, -9500, 0));
	}
	CHECK(volume_db_to_percent(-500, 0, 0) == 100);	/* no range */
}

#if defined(CONFIG_WIFI) && defined(CONFIG_PLATFORM_OGA)
static void test_wpa(void)
{
	static const char results[] =
		"bssid / frequency / signal level / flags / ssid\n"
		"10:7c:61:80:07:40\t2432\t-48\t[WPA2-PSK-CCMP][WPS][ESS]\t46B\n"
		"10:7c:61:80:07:41\t2412\t-80\t[WPA2-PSK-CCMP][ESS]\t46B\n"
		"aa:bb:cc:00:00:01\t2437\t-70\t[ESS]\tCafe \\\"Free\\\"\n"
		"aa:bb:cc:00:00:02\t2462\t-90\t[RSN-SAE-CCMP][ESS]\t\\xd0\\x94\\xd0\\xbe\\xd0\\xbc\n"
		"aa:bb:cc:00:00:03\t2462\t-60\t[WPA2-PSK-CCMP][ESS]\t\\x00\\x00\n"
		"aa:bb:cc:00:00:04\t2462\t-30\t[WEP][ESS]\t\n";
	static const char saved[] =
		"network id / ssid / bssid / flags\n"
		"0\t46B\tany\t[CURRENT]\n"
		"1\tsobs1992\tany\t\n";
	struct hal_wifi_net nets[8];
	char out[40];
	int n;

	wpa_unescape("a\\\\b\\\"c\\x41\\n", out, sizeof(out));
	CHECK(!strcmp(out, "a\\b\"cA\n"));
	wpa_unescape("abcdef", out, 4);
	CHECK(!strcmp(out, "abc"));

	n = wpa_parse_scan(results, saved, nets, 8);
	CHECK(n == 3);		/* 46B once, hidden ones dropped */
	CHECK(!strcmp(nets[0].ssid, "46B") && nets[0].signal == 100 && nets[0].secured &&
	      nets[0].saved);
	CHECK(!strcmp(nets[1].ssid, "Cafe \"Free\"") && nets[1].signal == 60 && !nets[1].secured &&
	      !nets[1].saved);
	CHECK(!strcmp(nets[2].ssid, "\xd0\x94\xd0\xbe\xd0\xbc") && nets[2].signal == 20 &&
	      nets[2].secured);
	CHECK(wpa_parse_scan(results, NULL, nets, 1) == 1);
}
#endif

/* blit_rotated() against a pixel by pixel turn, as fbcon=rotate:N */
static void test_blit(void)
{
	enum { LW = 37, LH = 21, PAD = 3 };	/* odd sizes: tiles end mid-way */
	static const struct hal_rect rects[] = {
		{ 0, 0, LW - 1, LH - 1 }, { 5, 3, 30, 19 }, { 0, 0, 0, 0 },
		{ LW - 1, LH - 1, LW - 1, LH - 1 }, { 2, 0, 2, LH - 1 }, { 0, 7, LW - 1, 7 },
	};
	static uint32_t src_px[LH][LW + PAD];
	static uint8_t out[LW * (LH + PAD) * 4], want[sizeof(out)];
	struct hal_fb src = { &src_px[0][0], LW, LH, (LW + PAD) * 4, 0 };
	int x, y, rot, mode, i;

	for (y = 0; y < LH; y++)
		for (x = 0; x < LW + PAD; x++)
			src_px[y][x] = (uint32_t)(x * 2654435761u ^ y * 40503u) | (x % 3 ? 0xff000000 : 0);
	for (rot = 0; rot < 4; rot++) {
		for (mode = BLIT_COPY; mode <= BLIT_RGB565; mode++) {
			int bpp = mode == BLIT_RGB565 ? 2 : 4;
			int nw = rot & 1 ? LH : LW, nh = rot & 1 ? LW : LH;
			struct blit_dst dst = { out, nw, nh, (nw + PAD) * bpp };

			for (i = 0; i < (int)(sizeof(rects) / sizeof(rects[0])); i++) {
				const struct hal_rect *r = &rects[i];
				struct blit_dst ref = { want, nw, nh, dst.stride };

				memset(out, 0x5a, sizeof(out));
				memset(want, 0x5a, sizeof(want));
				for (y = r->y1; y <= r->y2; y++) {
					for (x = r->x1; x <= r->x2; x++) {
						struct hal_fb one = { &src_px[y][x], 1, 1, 4, 0 };
						int nx = rot == 0 ? x : rot == 1 ? nw - 1 - y : rot == 2 ? nw - 1 - x : y;
						int ny = rot == 0 ? y : rot == 1 ? x : rot == 2 ? nh - 1 - y : nh - 1 - x;

						/* the conversion of one pixel, placed by hand */
						blit_rotated(&(struct blit_dst){ want + ny * ref.stride + nx * bpp, 1, 1, bpp },
							     &one, &(struct hal_rect){ 0, 0, 0, 0 }, 0, mode);
					}
				}
				blit_rotated(&dst, &src, r, rot, mode);
				CHECK(memcmp(out, want, sizeof(out)) == 0);
			}
		}
	}

	/* blit_compose: opaque wins, transparent shows the bottom, half red over blue */
	{
		uint32_t t[3] = { 0xff123456, 0x00ffffff, 0x80ff0000 };
		uint32_t b[3] = { 0xff0000ff, 0x000000ff, 0xff0000ff };
		uint32_t d[3] = { 0 };
		struct hal_fb top = { t, 3, 1, sizeof(t), 0 }, bottom = { b, 3, 1, sizeof(b), 0 };
		struct hal_fb out = { d, 3, 1, sizeof(d), 0 };

		blit_compose(&out, &top, &bottom, &(struct hal_rect){ 0, 0, 2, 0 });
		CHECK(d[0] == 0xff123456 && d[1] == 0xff0000ff && d[2] == 0xff80007f);
	}
	/* blit_compose in blocks of 8 (NEON): see-through, opaque and mixed
	 * blocks, a rect starting and ending inside blocks, the same as the
	 * three cases above pixel by pixel */
	{
		enum { N = 40 };
		uint32_t t[N], b[N], d[N];
		struct hal_fb top = { t, N, 1, sizeof(t), 0 }, bottom = { b, N, 1, sizeof(b), 0 };
		struct hal_fb out = { d, N, 1, sizeof(d), 0 };
		int i;

		for (i = 0; i < N; i++) {
			int block = i / 8;

			b[i] = i & 1 ? 0xff0000ff : 0x000000ff;
			t[i] = block == 0 || block == 3 ? 0x00ffffff :		/* see-through */
			       block == 1 ? 0xff123456 :			/* opaque */
			       i & 1 ? 0x80ff0000 : 0x00ffffff;		/* mixed */
		}
		memset(d, 0, sizeof(d));
		blit_compose(&out, &top, &bottom, &(struct hal_rect){ 3, 0, N - 4, 0 });
		for (i = 0; i < N; i++) {
			uint32_t want = i < 3 || i > N - 4 ? 0 :
					t[i] == 0xff123456 ? 0xff123456 :
					t[i] == 0x00ffffff ? 0xff0000ff :
					0xff80007f;	/* half red over blue */

			CHECK(d[i] == want);
		}
	}
}

static void test_damage(void)
{
	struct damage d = { 0 };
	struct hal_rect all = { 0, 0, 99, 49 }, part = { 10, 10, 20, 20 }, other = { 30, 5, 40, 8 };

	damage_add(&d, &part, 100, 50);
	damage_add(&d, &other, 100, 50);
	CHECK(d.n == 2);
	damage_add(&d, &part, 100, 50);		/* covered: nothing new */
	CHECK(d.n == 2);
	damage_add(&d, &all, 100, 50);		/* covers both */
	CHECK(d.n == 1 && memcmp(&d.r[0], &all, sizeof(all)) == 0);
	damage_add(&d, &all, 100, 50);		/* the next frame, the same area */
	CHECK(d.n == 1);
	damage_add(&d, &(struct hal_rect){ -5, -5, 200, 200 }, 100, 50);	/* clipped to the same */
	CHECK(d.n == 1);
}

#ifdef CONFIG_SYSMON
/* Write root/rel, making the directories on the way */
static void put(const char *root, const char *rel, const char *text)
{
	char path[512], *p;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	for (p = path + strlen(root) + 1; (p = strchr(p, '/')); p++) {
		*p = '\0';
		mkdir(path, 0755);
		*p = '/';
	}
	f = fopen(path, "w");
	if (!f) {
		CHECK(!"cannot write the fake tree");
		return;
	}
	fputs(text, f);
	fclose(f);
}

static void put_procs(const char *root, int self, int game, unsigned long game_ticks)
{
	char rel[64], text[256];
	int wine = game + 1;

	snprintf(rel, sizeof(rel), "proc/%d/stat", self);
	snprintf(text, sizeof(text), "%d (bare_app) S 1 1 1 0 -1 4194560 100 0 0 0 10 5 0 0 20 0 3 0 "
		 "100 1000000 2560 18446744073709551615\n", self);
	put(root, rel, text);
	snprintf(rel, sizeof(rel), "proc/%d/stat", game);
	/* a name with a space and a bracket, as /proc gives it */
	snprintf(text, sizeof(text), "%d (vcmi (main) x) R %d %d %d 0 -1 0 0 0 0 0 %lu 0 0 0 20 0 9 0 "
		 "200 900000000 25600\n", game, self, game, game, game_ticks);
	put(root, rel, text);
	put(root, "proc/1/stat", "1 (init) S 0 1 1 0 -1 0 0 0 0 0 1 1 0 0 20 0 1 0 1 100 50\n");
	/* a process of the game's group that bare_app did not start (Wine's
	 * .exe: its parent is gone), busier and bigger than the game's own */
	snprintf(rel, sizeof(rel), "proc/%d/stat", wine);
	snprintf(text, sizeof(text), "%d (speed.exe) R 1 %d %d 0 -1 0 0 0 0 0 %lu 0 0 0 20 0 12 0 "
		 "300 900000000 51200\n", wine, game, game, game_ticks * 2);
	put(root, rel, text);
}

#ifdef CONFIG_SCREEN_TASKS
static void put_thread(const char *root, int pid, int tid, const char *comm, char state,
		       unsigned long ticks, unsigned long start, int core, unsigned long flags)
{
	char rel[96], text[320];

	snprintf(text, sizeof(text), "%d (%s) %c 1 1 1 0 -1 %lu 0 0 0 0 %lu 0 0 0 20 0 1 0 %lu "
		 "1000 %d 0 0 0 0 0 0 0 0 0 0 0 0 0 17 %d 0 0\n",
		 tid, comm, state, flags, ticks, start, pid == tid ? 2560 : 0, core);
	snprintf(rel, sizeof(rel), "proc/%d/task/%d/stat", pid, tid);
	put(root, rel, text);
	if (pid == tid) {
		snprintf(rel, sizeof(rel), "proc/%d/stat", pid);
		put(root, rel, text);
	}
}

static void put_drm(const char *root, int pid, int fd, unsigned long long id,
		    unsigned long long frag_ns, unsigned long long vtx_ns)
{
	char rel[96], path[512], text[256];

	snprintf(rel, sizeof(rel), "proc/%d/fdinfo/%d", pid, fd);
	snprintf(text, sizeof(text), "pos:\t0\ndrm-driver:\tpanfrost\ndrm-client-id:\t%llu\n"
		 "drm-engine-fragment:\t%llu ns\ndrm-engine-vertex-tiler:\t%llu ns\n", id, frag_ns, vtx_ns);
	put(root, rel, text);
	snprintf(path, sizeof(path), "%s/proc/%d/fd", root, pid);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/proc/%d/fd/%d", root, pid, fd);
	unlink(path);
	CHECK(symlink("/dev/dri/renderD128", path) == 0);
}

/* Threads, their loads and cores, a reused tid, a kernel thread, a GPU
 * client seen through two files, panfrost's profiling on and back */
static void test_tasks(void)
{
	char root[] = "/tmp/bare_app_tasks_XXXXXX", path[512], buf[16], cmd[64];
	struct tasks_info *in = malloc(sizeof(*in));
	struct tasks *t;
	long hz = sysconf(_SC_CLK_TCK);
	int i;

	if (!in || !mkdtemp(root)) {
		CHECK(!"mkdtemp");
		free(in);
		return;
	}
	put(root, "sys/bus/platform/drivers/panfrost/ffe40000.gpu/profiling", "0\n");
	put_thread(root, 100, 100, "game", 'S', 0, 50, 4, 0);
	put_thread(root, 100, 101, "render (gl)", 'R', 0, 60, 5, 0);
	put_thread(root, 100, 102, "audio", 'S', 0, 70, 1, 0);
	put_thread(root, 2, 2, "kthreadd", 'S', 0, 1, 0, 0x00200000UL);
	put_drm(root, 100, 7, 42, 0, 0);
	put_drm(root, 100, 8, 42, 0, 0);	/* the same client, dup()ed */

	t = tasks_open(root);
	CHECK(t != NULL);
	if (!t)
		goto out;
	snprintf(path, sizeof(path), "%s/sys/bus/platform/drivers/panfrost/ffe40000.gpu/profiling", root);
	CHECK(read_text_file(path, buf, sizeof(buf)) > 0 && atoi(buf) == 1);
	tasks_sample(t, 1000, in);
	CHECK(in->nprocs_total == 2 && in->nthreads_total == 4 && in->running == 1);
	CHECK(in->gpu == -1 && in->threads[0].cpu == -1);	/* nothing to compare with yet */

	/* one second later: render a whole CPU, game a quarter, audio gone and
	 * its tid now a new thread; the GPU's fragment engine half the time */
	put_thread(root, 100, 100, "game", 'S', (unsigned long)hz / 4, 50, 4, 0);
	put_thread(root, 100, 101, "render (gl)", 'R', (unsigned long)hz, 60, 5, 0);
	put_thread(root, 100, 102, "audio2", 'S', 3, 999, 2, 0);
	put_drm(root, 100, 7, 42, 500000000ULL, 100000000ULL);
	put_drm(root, 100, 8, 42, 500000000ULL, 100000000ULL);
	tasks_sample(t, 2000, in);
	CHECK(in->nthreads == 4);
	CHECK(in->threads[0].tid == 101 && in->threads[0].cpu == 100 && in->threads[0].core == 5 &&
	      !strcmp(in->threads[0].name, "render (gl)") && !strcmp(in->threads[0].proc, "game"));
	CHECK(in->threads[1].tid == 100 && in->threads[1].cpu == 25);
	for (i = 0; i < in->nthreads; i++)
		if (in->threads[i].tid == 102)
			CHECK(in->threads[i].cpu == 0 && !strcmp(in->threads[i].name, "audio2"));
	CHECK(in->nprocs == 2 && in->procs[0].pid == 100 && in->procs[0].cpu == 125 &&
	      in->procs[0].threads == 3 && in->procs[0].rss_mb == 10 && !in->procs[0].kernel);
	CHECK(in->procs[0].gpu == 50 && in->gpu == 50);	/* counted once, the busiest engine */
	CHECK(in->procs[1].pid == 2 && in->procs[1].kernel && in->procs[1].gpu == -1);
	tasks_close(t);
	CHECK(read_text_file(path, buf, sizeof(buf)) > 0 && atoi(buf) == 0);	/* as it was */
out:
	snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	i = system(cmd);
	(void)i;
	free(in);
}
#endif

#ifdef CONFIG_SCREEN_FILES
/* The games card in a directory: "read-only" is a directory without write
 * permission (EACCES for the job), the remount gives it back or takes it */
static struct {
	char dir[256];
	bool ro;
	int rw_calls, ro_calls;
	int fail_rw;		/* -errno the remount to rw returns */
} fcard;

static bool fcard_ro(const char *dir)
{
	return !strcmp(dir, fcard.dir) && fcard.ro;
}

static int fcard_remount(const char *dir, bool rw)
{
	if (strcmp(dir, fcard.dir))
		return -EINVAL;
	if (rw && fcard.fail_rw)
		return fcard.fail_rw;
	if (rw)
		fcard.rw_calls++;
	else
		fcard.ro_calls++;
	fcard.ro = !rw;
	chmod(dir, rw ? 0755 : 0555);
	{
		char sub[300];

		snprintf(sub, sizeof(sub), "%s/doom", dir);
		chmod(sub, rw ? 0755 : 0555);
	}
	return 0;
}

static struct files_progress fcard_last;

static void fcard_progress(const struct files_progress *p, void *ud)
{
	(void)ud;
	fcard_last = *p;
}

static struct files_job *fcard_job(enum files_op op, const char *dir, const char *name, const char *src)
{
	struct files_job *j = files_job_new(op, &src, src ? 1 : 0, op == FILES_SAVE ? "text\n" : NULL, 5);

	if (j) {
		snprintf(j->dir, sizeof(j->dir), "%s", dir);
		snprintf(j->name, sizeof(j->name), "%s", name ? name : "");
	}
	return j;
}

/* Which jobs write onto the card (through /games' links too), that the
 * card is writable only while such a job with card_rw runs */
static void test_files_card(void)
{
	char root[] = "/tmp/bare_app_card_XXXXXX", p[600], q[600], state[64], data[64], games[64];
	struct files_card_ops ops = { state, fcard_ro, fcard_remount };
	struct files_job *j;
	struct stat st;
	FILE *f;
	int r;

	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(fcard.dir, sizeof(fcard.dir), "%s/card", root);
	snprintf(data, sizeof(data), "%s/data", root);
	snprintf(games, sizeof(games), "%s/games", root);
	snprintf(state, sizeof(state), "%s/mounted", root);
	mkdir(fcard.dir, 0755);
	mkdir(data, 0755);
	mkdir(games, 0755);
	snprintf(p, sizeof(p), "%s/doom", fcard.dir);
	mkdir(p, 0755);
	snprintf(q, sizeof(q), "%s/doom", games);
	CHECK(symlink(p, q) == 0);		/* /games of links (two partitions) */
	snprintf(p, sizeof(p), "%s/doom/game.ini", fcard.dir);
	f = fopen(p, "w");
	if (f) {
		fputs("x\n", f);
		fclose(f);
	}
	snprintf(p, sizeof(p), "%s/a.txt", data);
	f = fopen(p, "w");
	if (f) {
		fputs("a\n", f);
		fclose(f);
	}
	f = fopen(state, "w");
	if (f) {
		fprintf(f, "/dev/mmcblk0p1 %s\n", fcard.dir);
		fclose(f);
	}
	chmod(fcard.dir, 0555);
	snprintf(p, sizeof(p), "%s/doom", fcard.dir);
	chmod(p, 0555);
	fcard.ro = true;
	files_card_test(&ops);

	/* where things are */
	snprintf(p, sizeof(p), "%s/doom/new.txt", games);
	CHECK(files_card_ro(p));		/* not there yet, through the link */
	CHECK(!files_card_ro(data));
	snprintf(p, sizeof(p), "%s/doom", fcard.dir);

	/* which jobs write there */
	j = fcard_job(FILES_MKFILE, p, "new.txt", NULL);
	CHECK(j && files_job_on_card(j));
	free(j);
	snprintf(q, sizeof(q), "%s/a.txt", data);
	snprintf(p, sizeof(p), "%s/doom", games);
	j = fcard_job(FILES_COPY, p, NULL, q);	/* data -> card through the link */
	CHECK(j && files_job_on_card(j));
	free(j);
	snprintf(q, sizeof(q), "%s/doom/game.ini", games);
	j = fcard_job(FILES_COPY, data, NULL, q);	/* card -> data: only read */
	CHECK(j && !files_job_on_card(j));
	free(j);
	j = fcard_job(FILES_MOVE, data, NULL, q);	/* card -> data: the source goes */
	CHECK(j && files_job_on_card(j));
	free(j);
	j = fcard_job(FILES_DELETE, "", NULL, q);
	CHECK(j && files_job_on_card(j));
	free(j);
	j = fcard_job(FILES_SAVE, q, NULL, NULL);
	CHECK(j && files_job_on_card(j));
	free(j);
	snprintf(q, sizeof(q), "%s/a.txt", data);
	j = fcard_job(FILES_SAVE, q, NULL, NULL);
	CHECK(j && !files_job_on_card(j));
	free(j);

	/* without card_rw: refused by the file system, nothing remounted */
	snprintf(p, sizeof(p), "%s/doom", games);
	j = fcard_job(FILES_MKFILE, p, "new.txt", NULL);
	if (j) {
		files_run(j, fcard_progress, NULL, NULL);
		CHECK(fcard_last.state == FILES_FAILED && fcard.rw_calls == 0 && fcard.ro_calls == 0);
		/* with it: writable for the job, read-only after */
		j->card_rw = true;
		files_run(j, fcard_progress, NULL, NULL);
		CHECK(fcard_last.state == FILES_DONE);
		CHECK(fcard.rw_calls == 1 && fcard.ro_calls == 1 && fcard.ro);
		snprintf(q, sizeof(q), "%s/doom/new.txt", fcard.dir);
		CHECK(stat(q, &st) == 0);
		free(j);
	}
	/* the remount refused: the job fails before it writes, nothing to undo */
	fcard.fail_rw = -EPERM;
	j = fcard_job(FILES_MKDIR, p, "dir", NULL);
	if (j) {
		j->card_rw = true;
		files_run(j, fcard_progress, NULL, NULL);
		CHECK(fcard_last.state == FILES_FAILED && fcard_last.err == EPERM);
		CHECK(fcard.ro_calls == 1 && fcard.ro);
		snprintf(q, sizeof(q), "%s/doom/dir", fcard.dir);
		CHECK(stat(q, &st) < 0);
		free(j);
	}
	fcard.fail_rw = 0;
	/* writable already (games-mount rw): left as it is */
	fcard_remount(fcard.dir, true);
	fcard.rw_calls = 0;
	j = fcard_job(FILES_MKDIR, p, "dir", NULL);
	if (j) {
		CHECK(!files_job_on_card(j));
		j->card_rw = true;
		files_run(j, fcard_progress, NULL, NULL);
		CHECK(fcard_last.state == FILES_DONE && fcard.rw_calls == 0 && fcard.ro_calls == 1 && !fcard.ro);
		free(j);
	}

	files_card_test(NULL);
	snprintf(p, sizeof(p), "chmod -R u+w %s; rm -rf %s", root, root);
	r = system(p);
	(void)r;
}

/* A card-rw of the test: begin/end counted in <root>/count, the card's
 * directory writable from the first begin to the last end, each call a line
 * "begin|end PID" in <root>/calls; <root>/refuse makes begin say no */
static bool fcrw_ro(const char *dir)
{
	return !strcmp(dir, fcard.dir) && access(dir, W_OK) < 0;
}

static int fcrw_remount(const char *dir, bool rw)
{
	(void)dir;
	(void)rw;
	fcard.rw_calls++;	/* card-rw's partition: never remounted here */
	return -EPERM;
}

/* "begin PID" lines and "end PID" lines in calls; the pid of all of them
 * is ours */
static void fcrw_calls(const char *calls, int *begins, int *ends, bool *ours)
{
	char line[128];
	FILE *f = fopen(calls, "r");

	*begins = *ends = 0;
	*ours = true;
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		char what[16];
		long pid;

		if (sscanf(line, "%15s %ld", what, &pid) != 2)
			continue;
		if (pid != (long)getpid())
			*ours = false;
		if (!strcmp(what, "begin"))
			(*begins)++;
		else if (!strcmp(what, "end"))
			(*ends)++;
	}
	fclose(f);
}

/* The file manager's jobs through card-rw: every job that writes on the card
 * is a writer of it (begin before, end after: failed, cancelled, or with the
 * card writable for another writer too), none that does not write there */
static void test_files_card_rw(void)
{
	char root[] = "/tmp/bare_app_cardrw_XXXXXX", p[600], q[600], state[300], data[300], cmd[300],
	     calls[300], count[300], refuse[300];
	struct files_card_ops ops = { state, fcrw_ro, fcrw_remount };
	struct files_job *j;
	struct stat st;
	int begins, ends, r;
	bool ours;
	FILE *f;

	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(fcard.dir, sizeof(fcard.dir), "%s/card", root);
	snprintf(data, sizeof(data), "%s/data", root);
	snprintf(state, sizeof(state), "%s/mounted", root);
	snprintf(cmd, sizeof(cmd), "%s/card-rw", root);
	snprintf(calls, sizeof(calls), "%s/calls", root);
	snprintf(count, sizeof(count), "%s/count", root);
	snprintf(refuse, sizeof(refuse), "%s/refuse", root);
	mkdir(fcard.dir, 0755);
	mkdir(data, 0755);
	snprintf(p, sizeof(p), "%s/game", fcard.dir);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/game/a.txt", fcard.dir);
	if ((f = fopen(p, "w"))) {
		fputs("a\n", f);
		fclose(f);
	}
	snprintf(p, sizeof(p), "%s/b.txt", data);
	if ((f = fopen(p, "w"))) {
		fputs("b\n", f);
		fclose(f);
	}
	if ((f = fopen(state, "w"))) {
		fprintf(f, "/dev/mmcblk0p1 %s\n", fcard.dir);
		fclose(f);
	}
	if ((f = fopen(cmd, "w"))) {
		fprintf(f, "#!/bin/sh\n"
			   "echo \"$1 $2\" >> '%s'\n"
			   "n=$(cat '%s' 2>/dev/null || echo 0)\n"
			   "case $1 in\n"
			   "begin) [ -e '%s' ] && exit 1\n"
			   "  [ $n -eq 0 ] && chmod u+w '%s' '%s/game'\n"
			   "  echo $((n + 1)) > '%s' ;;\n"
			   "end) n=$((n - 1)); echo $n > '%s'\n"
			   "  [ $n -eq 0 ] && chmod u-w '%s' '%s/game' ;;\n"
			   "esac\n"
			   "exit 0\n",
			calls, count, refuse, fcard.dir, fcard.dir, count, count, fcard.dir, fcard.dir);
		fclose(f);
	}
	chmod(cmd, 0755);
	snprintf(p, sizeof(p), "%s/game", fcard.dir);
	chmod(p, 0555);
	chmod(fcard.dir, 0555);
	fcard.rw_calls = 0;
	files_card_test(&ops);
	files_card_rw(cmd, fcard.dir);

	/* the card read-only, the job allowed to write there: one writer */
	snprintf(p, sizeof(p), "%s/game", fcard.dir);
	j = fcard_job(FILES_MKFILE, p, "new.txt", NULL);
	CHECK(j && files_job_on_card(j));
	if (j) {
		j->card_rw = true;
		files_run(j, fcard_progress, NULL, NULL);
		fcrw_calls(calls, &begins, &ends, &ours);
		CHECK(fcard_last.state == FILES_DONE && begins == 1 && ends == 1 && ours);
		snprintf(q, sizeof(q), "%s/game/new.txt", fcard.dir);
		CHECK(stat(q, &st) == 0 && fcrw_ro(fcard.dir));
		/* not allowed: the file system says no, card-rw not asked */
		j->card_rw = false;
		snprintf(j->name, sizeof(j->name), "other.txt");
		files_run(j, fcard_progress, NULL, NULL);
		fcrw_calls(calls, &begins, &ends, &ours);
		CHECK(fcard_last.state == FILES_FAILED && begins == 1 && ends == 1);
		free(j);
	}
	/* the job fails while it writes (the name is there): begin and end */
	j = fcard_job(FILES_MKDIR, p, "a.txt", NULL);
	if (j) {
		j->card_rw = true;
		files_run(j, fcard_progress, NULL, NULL);
		fcrw_calls(calls, &begins, &ends, &ours);
		CHECK(fcard_last.state == FILES_FAILED && begins == 2 && ends == 2 && fcrw_ro(fcard.dir));
		free(j);
	}
	/* cancelled before its first piece of work: begin and end */
	snprintf(q, sizeof(q), "%s/game/new.txt", fcard.dir);
	j = fcard_job(FILES_DELETE, "", NULL, q);
	if (j) {
		static const volatile bool cancelled = true;

		j->card_rw = true;
		files_run(j, fcard_progress, NULL, &cancelled);
		fcrw_calls(calls, &begins, &ends, &ours);
		CHECK(fcard_last.state == FILES_CANCELLED && begins == 3 && ends == 3 && fcrw_ro(fcard.dir));
		free(j);
	}
	/* card-rw says no: the job fails before it writes, no end */
	if ((f = fopen(refuse, "w")))
		fclose(f);
	j = fcard_job(FILES_DELETE, "", NULL, q);
	if (j) {
		j->card_rw = true;
		files_run(j, fcard_progress, NULL, NULL);
		fcrw_calls(calls, &begins, &ends, &ours);
		CHECK(fcard_last.state == FILES_FAILED && fcard_last.err == EROFS && begins == 4 && ends == 3);
		CHECK(stat(q, &st) == 0);
		free(j);
	}
	unlink(refuse);
	/* writable for another writer (the site): the job a writer too even
	 * without card_rw, so the other one's end leaves it writable under it */
	if ((f = fopen(count, "w"))) {
		fputs("1\n", f);
		fclose(f);
	}
	chmod(fcard.dir, 0755);
	snprintf(p, sizeof(p), "%s/game", fcard.dir);
	chmod(p, 0755);
	j = fcard_job(FILES_DELETE, "", NULL, q);
	if (j) {
		CHECK(!files_job_on_card(j));	/* the screen does not ask */
		files_run(j, fcard_progress, NULL, NULL);
		fcrw_calls(calls, &begins, &ends, &ours);
		CHECK(fcard_last.state == FILES_DONE && begins == 5 && ends == 4 && ours);
		CHECK(stat(q, &st) < 0 && !fcrw_ro(fcard.dir));	/* the other writer's still */
		free(j);
	}
	/* only reading the card, or not on it: no writer */
	snprintf(q, sizeof(q), "%s/game/a.txt", fcard.dir);
	j = fcard_job(FILES_COPY, data, NULL, q);
	if (j) {
		j->card_rw = true;
		files_run(j, fcard_progress, NULL, NULL);
		free(j);
	}
	j = fcard_job(FILES_SIZE, "", NULL, p);
	if (j) {
		files_run(j, fcard_progress, NULL, NULL);
		free(j);
	}
	snprintf(q, sizeof(q), "%s/b.txt", data);
	j = fcard_job(FILES_DELETE, "", NULL, q);
	if (j) {
		j->card_rw = true;
		files_run(j, fcard_progress, NULL, NULL);
		free(j);
	}
	fcrw_calls(calls, &begins, &ends, &ours);
	CHECK(begins == 5 && ends == 4 && ours);
	CHECK(fcard.rw_calls == 0);	/* card-rw's partition never remounted by the job */

	files_card_rw(NULL, NULL);
	files_card_test(NULL);
	snprintf(p, sizeof(p), "chmod -R u+w %s; rm -rf %s", root, root);
	r = system(p);
	(void)r;
}

/* ---- the size of directories (FILES_SIZE) ---- */

static void fsize_file(const char *dir, const char *name, size_t bytes)
{
	char p[PATH_MAX];
	FILE *f;

	snprintf(p, sizeof(p), "%s/%s", dir, name);
	f = fopen(p, "w");
	if (!f) {
		CHECK(!"fopen");
		return;
	}
	for (size_t i = 0; i < bytes; i++)
		fputc('x', f);
	fclose(f);
}

/* files_run() of a FILES_SIZE job of the sources under root; cancel set
 * before it starts when asked */
static struct files_progress fsize_run(const char *root, const char *const *src, int n, bool cancel)
{
	char **paths = calloc((size_t)n, sizeof(*paths));
	struct files_job *j = NULL;
	volatile bool stop = cancel;

	memset(&fcard_last, 0, sizeof(fcard_last));
	for (int i = 0; paths && i < n; i++)
		if (asprintf(&paths[i], "%s/%s", root, src[i]) < 0)
			paths[i] = NULL;
	if (paths)
		j = files_job_new(FILES_SIZE, (const char *const *)paths, n, NULL, 0);
	for (int i = 0; paths && i < n; i++)
		free(paths[i]);
	free(paths);
	if (!j) {
		CHECK(!"job");
		return fcard_last;
	}
	CHECK(!files_job_on_card(j));		/* it writes nothing */
	files_run(j, fcard_progress, NULL, &stop);
	free(j);
	return fcard_last;
}

/* A job's sources at their own length: all there, the same after a copy
 * of the block, the text after them */
static void test_files_job(void)
{
	const char *src[] = { "/a", "/games/a long name/with spaces", "", "/x/y/z" };
	struct files_job *j = files_job_new(FILES_COPY, src, 4, "hello", 5), *c;
	struct files_job *none = files_job_new(FILES_SAVE, NULL, 0, "t", 1);

	CHECK(j && j->n == 4);
	for (int i = 0; j && i < 4; i++)
		CHECK(!strcmp(files_job_src(j, i), src[i]));
	CHECK(j && j->text && !strcmp(j->text, "hello") && j->len == 5);
	CHECK(j && j->size < sizeof(*j) + 4 * sizeof(size_t) + 64);	/* not PATH_MAX each */
	c = j ? files_job_dup(j) : NULL;
	free(j);			/* the copy stands alone */
	for (int i = 0; c && i < 4; i++)
		CHECK(!strcmp(files_job_src(c, i), src[i]));
	CHECK(c && !strcmp(c->text, "hello"));
	CHECK(none && none->n == 0 && !strcmp(none->text, "t"));
	free(c);
	free(none);
}

/* What a directory's size is (files.h): file sizes summed, hard links once,
 * links below not followed, a source link followed, unreadable counted */
#ifdef CONFIG_GAME_NATIVE
/* The guard of a game's own folder (round 2's review of run 2: a
 * description <root>/<id>.ini gave the whole card as its folder): only a
 * folder right inside a games' directory, real, no link, none of the
 * card's own directories; never the directory, one above it, "/" */
static void test_game_folder(void)
{
	char root[PATH_MAX], p[PATH_MAX + 64], games[PATH_MAX + 16], why[96];
	const char *tmp = getenv("TMPDIR");
	char *saved = getenv("BARE_APP_NATIVE_DIRS") ? strdup(getenv("BARE_APP_NATIVE_DIRS")) : NULL;
	char *saved_wine = getenv("BARE_APP_WINE_GAMES") ? strdup(getenv("BARE_APP_WINE_GAMES")) : NULL;

	snprintf(root, sizeof(root), "%s/bare_app_folder_XXXXXX", tmp && *tmp ? tmp : "/tmp");
	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(games, sizeof(games), "%s/games", root);
	mkdir(games, 0755);
	snprintf(p, sizeof(p), "%s/alpha", games);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/alpha/deep", games);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/backups", games);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/recipes", games);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/elsewhere", root);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/link", games);
	CHECK(symlink("../elsewhere", p) == 0);
	snprintf(p, sizeof(p), "%s/pkg.ini", games);
	fclose(fopen(p, "w"));
	setenv("BARE_APP_NATIVE_DIRS", games, 1);
	snprintf(p, sizeof(p), "%s/no-wine", root);
	setenv("BARE_APP_WINE_GAMES", p, 1);

	snprintf(p, sizeof(p), "%s/alpha", games);
	CHECK(game_folder_ok(p, why, sizeof(why)));
	snprintf(p, sizeof(p), "%s/./alpha", games);
	CHECK(game_folder_ok(p, why, sizeof(why)));		/* made real */
	CHECK(!game_folder_ok("", why, sizeof(why)));
	CHECK(!game_folder_ok(NULL, why, sizeof(why)));
	CHECK(!game_folder_ok(games, why, sizeof(why)));		/* the directory itself */
	CHECK(!game_folder_ok(root, why, sizeof(why)));		/* above it */
	CHECK(!game_folder_ok("/", why, sizeof(why)));
	snprintf(p, sizeof(p), "%s/alpha/..", games);
	CHECK(!game_folder_ok(p, why, sizeof(why)));		/* the directory, by "..": real */
	snprintf(p, sizeof(p), "%s/alpha/deep", games);
	CHECK(!game_folder_ok(p, why, sizeof(why)));		/* two levels in */
	snprintf(p, sizeof(p), "%s/backups", games);
	CHECK(!game_folder_ok(p, why, sizeof(why)));		/* the card's own */
	snprintf(p, sizeof(p), "%s/recipes", games);
	CHECK(!game_folder_ok(p, why, sizeof(why)));
	snprintf(p, sizeof(p), "%s/link", games);
	CHECK(!game_folder_ok(p, why, sizeof(why)));		/* a link */
	snprintf(p, sizeof(p), "%s/pkg.ini", games);
	CHECK(!game_folder_ok(p, why, sizeof(why)));		/* not a folder */
	snprintf(p, sizeof(p), "%s/elsewhere", root);
	CHECK(!game_folder_ok(p, why, sizeof(why)));		/* in no games' directory */
	snprintf(p, sizeof(p), "%s/nothing", games);
	CHECK(!game_folder_ok(p, why, sizeof(why)));		/* not there */
	/* the games' directory one level in another's: never a game of that one */
	setenv("BARE_APP_NATIVE_DIRS", root, 1);
	snprintf(p, sizeof(p), "%s/games", root);
	setenv("BARE_APP_WINE_GAMES", p, 1);
	CHECK(!game_folder_ok(p, why, sizeof(why)));
	snprintf(p, sizeof(p), "%s/games/alpha", root);
	CHECK(game_folder_ok(p, why, sizeof(why)));
	CHECK(game_dir_reserved("install") && game_dir_reserved("redist") && game_dir_reserved("updates") &&
	      !game_dir_reserved("alpha"));
	/* the saves' guard (the second review of round 2's run 2: a game.ini in
	 * a folder "wine" had the Wine prefix as its saves) */
	{
		extern const struct game_def game_native;
		char data[PATH_MAX + 16], q[PATH_MAX + 128];
		const char *bad[] = { "", "wine", "wine/prefix", "wine/games", "backups", "logs", "reports", "recipes",
				      "doom", "lost+found", "wine/prefix/drive_c",
				      "wine/prefix/drive_c/users", "wine/prefix/drive_c/users/me",
				      "wine/prefix/drive_c/users/me/Documents", "wine/prefix/drive_c/users/me/AppData/Roaming" };

		snprintf(data, sizeof(data), "%s/data", root);
		mkdir(data, 0755);
		setenv("BARE_APP_NATIVE_DATA", data, 1);
		snprintf(q, sizeof(q), "%s/wine/prefix", data);
		setenv("BARE_APP_WINE_PREFIX", q, 1);
		for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			snprintf(q, sizeof(q), "%s%s%s", data, bad[i][0] ? "/" : "", bad[i]);
			if (game_saves_ok(q, &game_native, why, sizeof(why)))
				fprintf(stderr, "saves guard took %s\n", q);
			CHECK(!game_saves_ok(q, &game_native, why, sizeof(why)));
		}
		CHECK(!game_saves_ok("/", &game_native, why, sizeof(why)));
		CHECK(!game_saves_ok(root, &game_native, why, sizeof(why)));	/* above the data */
		snprintf(q, sizeof(q), "%s/alpha", data);			/* a game's own, not made yet */
		CHECK(game_saves_ok(q, &game_native, why, sizeof(why)));
		mkdir(q, 0755);
		CHECK(game_saves_ok(q, &game_native, why, sizeof(why)));
		snprintf(q, sizeof(q), "%s/wine/prefix/drive_c/users/me/Documents/Game", data);
		CHECK(game_saves_ok(q, &game_native, why, sizeof(why)));
		snprintf(q, sizeof(q), "%s/wine/games/monkey1", data);
		CHECK(game_saves_ok(q, &game_native, why, sizeof(why)));
		snprintf(p, sizeof(p), "%s/alpha-link", data);			/* a link */
		snprintf(q, sizeof(q), "%s/alpha", data);
		CHECK(symlink(q, p) == 0);
		CHECK(!game_saves_ok(p, &game_native, why, sizeof(why)));
		unsetenv("BARE_APP_NATIVE_DATA");
		unsetenv("BARE_APP_WINE_PREFIX");
	}

	if (saved)
		setenv("BARE_APP_NATIVE_DIRS", saved, 1);
	else
		unsetenv("BARE_APP_NATIVE_DIRS");
	if (saved_wine)
		setenv("BARE_APP_WINE_GAMES", saved_wine, 1);
	else
		unsetenv("BARE_APP_WINE_GAMES");
	free(saved);
	free(saved_wine);
	snprintf(p, sizeof(p), "rm -rf -- '%s'", root);	/* the test's own directory only */
	CHECK(system(p) == 0);
}
#endif

static void test_files_size(void)
{
	char root[] = "/tmp/bare_app_size_XXXXXX", p[600], q[600];
	struct files_progress r;

	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	/* root/t: a(100) b(20) sub/c(3000) sub/deep/d(7) sub/hard(=c) sub/ln->c,
	 * empty/; root/o: e(5) hard2(=c); root/tl -> t; root/dangling -> nowhere */
	snprintf(p, sizeof(p), "%s/t", root);
	mkdir(p, 0755);
	fsize_file(p, "a", 100);
	fsize_file(p, "b", 20);
	snprintf(p, sizeof(p), "%s/t/empty", root);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/t/sub", root);
	mkdir(p, 0755);
	fsize_file(p, "c", 3000);
	snprintf(p, sizeof(p), "%s/t/sub/deep", root);
	mkdir(p, 0755);
	fsize_file(p, "d", 7);
	snprintf(p, sizeof(p), "%s/t/sub/c", root);
	snprintf(q, sizeof(q), "%s/t/sub/hard", root);
	CHECK(link(p, q) == 0);
	snprintf(q, sizeof(q), "%s/t/sub/ln", root);
	CHECK(symlink("c", q) == 0);		/* 1 byte of its own */
	snprintf(p, sizeof(p), "%s/o", root);
	mkdir(p, 0755);
	fsize_file(p, "e", 5);
	snprintf(p, sizeof(p), "%s/t/sub/c", root);
	snprintf(q, sizeof(q), "%s/o/hard2", root);
	CHECK(link(p, q) == 0);
	snprintf(q, sizeof(q), "%s/tl", root);
	CHECK(symlink("t", q) == 0);
	snprintf(q, sizeof(q), "%s/dangling", root);
	CHECK(symlink("nowhere-at-all", q) == 0);	/* 14 bytes */

	/* one directory: c once though linked twice, ln as itself */
	r = fsize_run(root, (const char *const[]){ "t" }, 1, false);
	CHECK(r.state == FILES_DONE && r.op == FILES_SIZE);
	CHECK(r.bytes_done == 100 + 20 + 3000 + 7 + 1);
	CHECK(r.files_done == 5);		/* a b c d ln */
	CHECK(r.dirs == 4);			/* t empty sub deep */
	CHECK(r.unreadable == 0);
	CHECK(r.disk_bytes > 0);	/* (small files may take no block of their own) */
	CHECK(r.bytes_total == 0 && r.files_total == 0);	/* not known */
	/* a link given is followed: the same as its directory */
	r = fsize_run(root, (const char *const[]){ "tl" }, 1, false);
	CHECK(r.state == FILES_DONE && r.bytes_done == 3128 && r.files_done == 5 && r.dirs == 4);
	/* a link that leads nowhere: itself */
	r = fsize_run(root, (const char *const[]){ "dangling" }, 1, false);
	CHECK(r.state == FILES_DONE && r.bytes_done == 14 && r.files_done == 1 && r.dirs == 0);
	/* an empty directory, a file alone */
	r = fsize_run(root, (const char *const[]){ "t/empty" }, 1, false);
	CHECK(r.state == FILES_DONE && r.bytes_done == 0 && r.files_done == 0 && r.dirs == 1);
	r = fsize_run(root, (const char *const[]){ "t/a" }, 1, false);
	CHECK(r.state == FILES_DONE && r.bytes_done == 100 && r.files_done == 1 && r.dirs == 0);
	/* marked ones together: a hard link shared by two of them once */
	r = fsize_run(root, (const char *const[]){ "t", "o" }, 2, false);
	CHECK(r.state == FILES_DONE && r.bytes_done == 3128 + 5 && r.files_done == 6 && r.dirs == 5);
	/* ...and the same with o first: who is counted does not matter */
	r = fsize_run(root, (const char *const[]){ "o", "t" }, 2, false);
	CHECK(r.state == FILES_DONE && r.bytes_done == 3128 + 5 && r.files_done == 6 && r.dirs == 5);
	/* a hard link counted once per job, not once forever */
	r = fsize_run(root, (const char *const[]){ "o" }, 1, false);
	CHECK(r.state == FILES_DONE && r.bytes_done == 3005 && r.files_done == 2);
	/* not there: failed, its name */
	r = fsize_run(root, (const char *const[]){ "gone" }, 1, false);
	CHECK(r.state == FILES_FAILED && r.err == ENOENT && !strcmp(r.failed, "gone"));
	/* cancelled */
	r = fsize_run(root, (const char *const[]){ "t" }, 1, true);
	CHECK(r.state == FILES_CANCELLED);
	/* a directory not allowed: counted, its entries not, said so (root
	 * reads it anyway) */
	snprintf(p, sizeof(p), "%s/t/sub/deep", root);
	chmod(p, 0);
	r = fsize_run(root, (const char *const[]){ "t" }, 1, false);
	CHECK(r.state == FILES_DONE && r.dirs == 4);
	if (geteuid() != 0)
		CHECK(r.unreadable == 1 && r.bytes_done == 3121 && r.files_done == 4);
	chmod(p, 0755);

	/* every one of many sources (a directory's every entry marked): no cap */
	{
		enum { MANY = 3000 };
		const char **names = calloc(MANY, sizeof(*names));
		char (*buf)[24] = calloc(MANY, sizeof(*buf));

		snprintf(p, sizeof(p), "%s/many", root);
		mkdir(p, 0755);
		for (int i = 0; names && buf && i < MANY; i++) {
			snprintf(buf[i], sizeof(buf[i]), "f%04d", i);
			fsize_file(p, buf[i], 1);
			snprintf(buf[i], sizeof(buf[i]), "many/f%04d", i);
			names[i] = buf[i];
		}
		r = fsize_run(root, names, MANY, false);
		CHECK(r.state == FILES_DONE && r.bytes_done == MANY && r.files_done == MANY && r.dirs == 0);
		free(names);
		free(buf);
	}
	snprintf(p, sizeof(p), "rm -rf '%s'", root);
	CHECK(system(p) == 0);
}
#endif

/* A GO Ultra-like system in a directory: two clusters, a battery zone to
 * leave out, an eMMC with boot areas, a game started by bare_app */
static void test_sysmon(void)
{
	char root[] = "/tmp/bare_app_sysmon_XXXXXX";
	struct sysmon_info in;
	struct sysmon *s;
	int self = (int)getpid(), game = self + 1, i;
	char cmd[64];

	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	put(root, "proc/cpuinfo", "processor\t: 0\nCPU part\t: 0xd03\n\nprocessor\t: 1\n"
				  "CPU part\t: 0xd09\n\nprocessor\t: 2\nCPU part\t: 0xd09\n");
	put(root, "sys/devices/system/cpu/cpufreq/policy0/related_cpus", "0\n");
	put(root, "sys/devices/system/cpu/cpufreq/policy0/scaling_cur_freq", "1000000\n");
	put(root, "sys/devices/system/cpu/cpufreq/policy0/cpuinfo_max_freq", "1704000\n");
	put(root, "sys/devices/system/cpu/cpufreq/policy1/related_cpus", "1 2\n");
	put(root, "sys/devices/system/cpu/cpufreq/policy1/scaling_cur_freq", "1398000\n");
	put(root, "sys/devices/system/cpu/cpufreq/policy1/cpuinfo_max_freq", "1908000\n");
	put(root, "proc/stat", "cpu  150 0 150 1050 150 0 0 0\n"
			       "cpu0 50 0 50 350 50 0 0 0\ncpu1 50 0 50 350 50 0 0 0\n"
			       "cpu2 50 0 50 350 50 0 0 0\nintr 1 2 3\n");
	put(root, "proc/meminfo", "MemTotal:        2048000 kB\nMemFree:          100000 kB\n"
				  "MemAvailable:    1024000 kB\nSwapTotal:             0 kB\n"
				  "SwapFree:              0 kB\n");
	put(root, "sys/class/thermal/thermal_zone0/type", "cpu-thermal\n");
	put(root, "sys/class/thermal/thermal_zone0/temp", "45500\n");
	put(root, "sys/class/thermal/thermal_zone1/type", "rk818-battery\n");
	put(root, "sys/class/thermal/thermal_zone1/temp", "20000\n");
	put(root, "sys/class/thermal/thermal_zone10/type", "ddr-thermal\n");
	put(root, "sys/class/thermal/thermal_zone10/temp", "40000\n");
	put(root, "sys/class/devfreq/ffe40000.gpu/cur_freq", "400000000\n");
	put(root, "sys/class/devfreq/ffe40000.gpu/max_freq", "800000000\n");
	put(root, "sys/class/power_supply/rk818-usb/type", "USB\n");
	put(root, "sys/class/power_supply/rk818-battery/type", "Battery\n");
	put(root, "sys/class/power_supply/rk818-battery/capacity", "87\n");
	put(root, "sys/class/power_supply/rk818-battery/voltage_now", "3900000\n");
	put(root, "sys/class/power_supply/rk818-battery/current_now", "500000\n");	/* wrong sign */
	put(root, "sys/class/power_supply/rk818-battery/status", "Discharging\n");
	put(root, "sys/class/power_supply/rk818-battery/charge_full", "4000000\n");
	put(root, "sys/block/mmcblk1/device/type", "MMC\n");
	put(root, "sys/block/mmcblk1boot0/device/type", "MMC\n");
	put(root, "sys/block/loop0/size", "0\n");
	put(root, "proc/diskstats", " 179 0 mmcblk1 10 0 2000 0 5 0 1000 0 0 100 0\n"
				    " 179 3 mmcblk1p3 1 0 8 0 0 0 0 0 0 0 0\n");
	put(root, "proc/mounts", "/dev/mmcblk1p3 /data ext4 rw 0 0\n"
				 "/dev/mmcblk1p1 /boot vfat rw 0 0\ntmpfs /tmp tmpfs rw 0 0\n");
	put(root, "data/.keep", "");
	put(root, "proc/uptime", "3725.50 100.00\n");
	put_procs(root, self, game, 100);

	s = sysmon_open(root);
	CHECK(s != NULL);
	if (!s)
		return;
	sysmon_sample(s, 1000, &in);
	CHECK(in.ncpus == 3 && in.cpu_total == -1 && in.cpu[0] == -1);	/* no loads yet */
	CHECK(in.nclusters == 2);
	CHECK(!strcmp(in.clusters[0].core, "A53") && in.clusters[0].first == 0 &&
	      in.clusters[0].count == 1 && in.clusters[0].mhz == 1000 && in.clusters[0].max_mhz == 1704);
	CHECK(!strcmp(in.clusters[1].core, "A73") && in.clusters[1].first == 1 &&
	      in.clusters[1].count == 2 && in.clusters[1].mhz == 1398);
	CHECK(in.mem_total_mb == 2000 && in.mem_used_mb == 1000);
	CHECK(in.ntemps == 2);				/* the battery's zone left out */
	CHECK(in.temps[0].kind == SYSMON_TEMP_CPU && !strcmp(in.temps[0].name, "cpu") &&
	      in.temps[0].mdeg == 45500);
	CHECK(in.temps[1].kind == SYSMON_TEMP_DDR && in.temps[1].mdeg == 40000);
	CHECK(in.gpu_mhz == 400 && in.gpu_max_mhz == 800);
	CHECK(in.battery && in.bat_capacity == 87 && in.bat_mv == 3900);
	CHECK(in.bat_ma == -500 && in.bat_mw == -1950);	/* out of the battery */
	CHECK(in.ndisks == 1);				/* no boot areas, no loop */
	CHECK(!strcmp(in.disks[0].name, "mmcblk1") && in.disks[0].kind == SYSMON_DISK_EMMC);
	CHECK(in.disks[0].busy == -1);
	CHECK(in.disks[0].nmounts == 1 && !strcmp(in.disks[0].mounts[0].path, "/data"));
	CHECK(in.disks[0].mounts[0].total_mb > 0 &&
	      in.disks[0].mounts[0].used_mb <= in.disks[0].mounts[0].total_mb &&
	      in.disks[0].used_mb == in.disks[0].mounts[0].used_mb &&
	      in.disks[0].free_mb == in.disks[0].mounts[0].free_mb);
	CHECK(in.nprocs == 2 && in.procs[0].self && in.procs[0].pid == self);
	CHECK(!strcmp(in.procs[0].name, "bare_app") && in.procs[0].cpu == -1);
	CHECK(in.procs[0].rss_mb == (uint32_t)(2560 * (sysconf(_SC_PAGESIZE) / 1024) / 1024));
	/* the game: its group, both processes; the bigger one's name (no loads yet) */
	CHECK(!in.procs[1].self && in.procs[1].pid == game && !strcmp(in.procs[1].name, "speed.exe"));
	CHECK(in.procs[1].nmembers == 2 && in.procs[1].cpu == -1 && in.procs[1].gpu == -1);
	CHECK(in.procs[1].rss_mb == (uint32_t)((25600 + 51200) * (sysconf(_SC_PAGESIZE) / 1024) / 1024));
	CHECK(in.gpu_busy == -1);			/* no DRM client */
	CHECK(in.bat_full_mah == 4000 && in.bat_left_min == -1);	/* one current: no average */
	CHECK(in.uptime_s == 3725);

	/* a second later: cpu0 half busy, cpu1 and cpu2 all busy; the disk read
	 * 1 MB, wrote 2 MB, busy a quarter of the time; the game used a CPU */
	put(root, "proc/stat", "cpu  400 0 150 1100 150 0 0 0\n"
			       "cpu0 100 0 50 400 50 0 0 0\ncpu1 150 0 50 350 50 0 0 0\n"
			       "cpu2 150 0 50 350 50 0 0 0\n");
	put(root, "proc/diskstats", " 179 0 mmcblk1 20 0 4000 0 9 0 5000 0 0 350 0\n");
	put_procs(root, self, game, 100 + sysconf(_SC_CLK_TCK));
	sysmon_sample(s, 2000, &in);
	CHECK(in.cpu[0] == 50 && in.cpu[1] == 100 && in.cpu[2] == 100);
	CHECK(in.cpu_total == 83);			/* 250 of 300 */
	CHECK(in.disks[0].read_kbs == 1024 && in.disks[0].write_kbs == 2048);
	CHECK(in.disks[0].busy == 25);
	/* the game a CPU, its .exe two: 300 % for the group, named by the busiest */
	CHECK(in.procs[0].cpu == 0 && in.procs[1].cpu == 300);
	CHECK(!strcmp(in.procs[1].name, "speed.exe") && in.procs[1].nmembers == 2);
	/* 87 % of 4000 mAh at 500 mA: 3480 mAh, 418 minutes */
	CHECK(in.bat_left_min == 418);
	sysmon_close(s);

	snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	i = system(cmd);
	(void)i;
}
#endif

#if defined(CONFIG_GAME_WINE) || defined(CONFIG_GAME_NATIVE)
#include "games/ini.h"

struct ini_seen { char text[512]; int n; };

static bool ini_collect(const char *section, const char *key, const char *value, void *ud)
{
	struct ini_seen *s = ud;
	size_t n = strlen(s->text);

	snprintf(s->text + n, sizeof(s->text) - n, "[%s]%s=%s;", section, key, value);
	return ++s->n < 100;
}

/* ini.c: sections, trimming, comments at the start and after a blank, no '=' */
static void test_ini(void)
{
	char path[] = "/tmp/bare_app_test_iniXXXXXX", lines[64];
	struct ini_seen seen = { "", 0 };
	int fd = mkstemp(path);
	FILE *f;

	CHECK(fd >= 0);
	if (fd < 0)
		return;
	f = fdopen(fd, "w");
	fputs("; a comment\n# another\n  name =  Game One  \nexe=game.exe ; trailing\n"
	      "url = http://x/#frag\nno equals here\n[ keys ]\na = enter+q\n\n[labels.ru]\na=удар\n", f);
	fclose(f);
	CHECK(ini_read(path, ini_collect, &seen) == 0);
	CHECK(!strcmp(seen.text, "[]name=Game One;[]exe=game.exe;[]url=http://x/#frag;"
				 "[keys]a=enter+q;[labels.ru]a=удар;"));
	CHECK(ini_read("/nonexistent/x.ini", ini_collect, &seen) == -1);
	unlink(path);
	ini_copy_lines(lines, sizeof(lines), "one\\ntwo\\n");
	CHECK(!strcmp(lines, "one\ntwo\n"));
	ini_copy_lines(lines, 4, "abcdef");
	CHECK(!strcmp(lines, "abc"));
	CHECK(ini_yes("yes") && ini_yes("TRUE") && ini_yes("1") && !ini_yes("no") && !ini_yes("") && !ini_yes("2"));
}

/* The controls' names: the buttons' table (any case) up to F6, the sticks */
static void test_control_names(void)
{
	int c;

	for (c = 0; c < GAME_CONTROLS; c++) {
		const char *name = game_control_name(c);

		if (c >= GP_VOL_UP && c < GP_COUNT)
			CHECK(name == NULL);
		else
			CHECK(name && game_control_by_name(name) == c);
	}
	CHECK(game_control_by_name("A") == GP_A && game_control_by_name("RSTICK") == GAME_STICK_RIGHT);
	CHECK(game_control_by_name("vol+") < 0 && game_control_by_name("power") < 0 &&
	      game_control_by_name("") < 0);
	CHECK(gp_button_from_name("VOL+") == GP_VOL_UP && gp_button_from_name("Power") == GP_POWER);
	CHECK(!strcmp(gp_button_name(GP_F6), "f6") && !strcmp(gp_button_name(GP_NONE), "?"));
}
#endif

#ifdef CONFIG_GAME_WINE
#ifdef CONFIG_GAME_HALFLIFE
/*
 * What Half-Life's buttons do: config.cfg's binds (as the game's menu left
 * them), the engine's defaults without the file, nothing for a pad button
 * the file unbound; Start and Back (F1, F2) are the engine's own
 */
static void test_halflife_labels(void)
{
	extern const struct game_def game_halflife;
	char root[] = "/tmp/bare_app_test_hlXXXXXX", path[256];
	struct game_ref g = { &game_halflife, 0 };
	FILE *f;

	CHECK(mkdtemp(root) != NULL);
	setenv("BARE_APP_HALFLIFE_DATA", root, 1);
	i18n_set("en");
	/* no config.cfg: the defaults */
	CHECK(!strcmp(game_control_label(g, GP_A, NULL), "jump"));
	CHECK(!strcmp(game_control_label(g, GP_Y, NULL), "flashlight"));
	CHECK(!strcmp(game_control_label(g, GP_F3, NULL), "quick save"));
	CHECK(!strcmp(game_control_label(g, GAME_STICK_RIGHT, NULL), "look"));
	snprintf(path, sizeof(path), "%s/valve", root);
	CHECK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/valve/config.cfg", root);
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (!f)
		return;
	fputs("// comment bind \"A_BUTTON\" \"+duck\"\nbind \"a_button\" \"+attack\"\n"
	      "bind \"Y_BUTTON\" \"say hello\"\nbind \"F6\" \"savequick\"\n", f);
	fclose(f);
	CHECK(!strcmp(game_control_label(g, GP_A, NULL), "fire"));		/* the file's, any case */
	CHECK(!strcmp(game_control_label(g, GP_Y, NULL), "say hello"));	/* a command as it is */
	CHECK(game_control_label(g, GP_X, NULL) == NULL);			/* unbound by the file */
	CHECK(!strcmp(game_control_label(g, GP_F1, NULL), "menu"));		/* Start: the engine's */
	CHECK(!strcmp(game_control_label(g, GP_F2, NULL), "pause"));
	CHECK(!strcmp(game_control_label(g, GP_F4, NULL), "quick load"));	/* F7's default */
	CHECK(game_control_label(g, GP_F5, NULL) == NULL);
	unlink(path);
	snprintf(path, sizeof(path), "%s/valve", root);
	rmdir(path);
	rmdir(root);
	unsetenv("BARE_APP_HALFLIFE_DATA");
}
#endif

/*
 * What a Windows game's controls do (game_control_label()): wine.ini's
 * [labels] and [labels.ru], else what [keys] sends, bare_app_wine's
 * defaults for what it leaves out
 */
static void test_game_labels(void)
{
	extern const struct game_def game_wine;
	char root[] = "/tmp/bare_app_test_wineXXXXXX", path[256];
	struct game_ref g = { &game_wine, 0 };
	FILE *f;

	CHECK(mkdtemp(root) != NULL);
	snprintf(path, sizeof(path), "%s/knights", root);
	CHECK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/knights/wine.ini", root);
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (!f)
		return;
	fputs("name = Knights\nexe = game.exe\n"
	      "[keys]\nstick = arrows\ndpad = mouse\nrstick = arrows\n"
	      "rstick_up = home\nrstick_down = end\nrstick_left = delete\nrstick_right = pgdn\n"
	      "a = enter+q\nb = none\nl1 = kp5 ; a comment\nl2 = shift+p\nr2 = lbutton\n"
	      "[labels]\na = attack\nstick = walk\n"
	      "[labels.ru]\na = удар\n", f);
	fclose(f);
	setenv("BARE_APP_WINE_GAMES", root, 1);
	CHECK(game_entries(&game_wine, true) == 1);

	i18n_set("en");
	CHECK(!strcmp(game_control_label(g, GP_A, NULL), "attack"));		/* [labels] */
	CHECK(!strcmp(game_control_label(g, GAME_STICK_LEFT, NULL), "walk"));
	CHECK(!strcmp(game_control_label(g, GP_L1, NULL), "Num 5"));		/* [keys] */
	CHECK(!strcmp(game_control_label(g, GP_R2, NULL), "left click"));
	CHECK(!strcmp(game_control_label(g, GP_X, NULL), "Enter"));		/* default */
	CHECK(!strcmp(game_control_label(g, GP_Y, NULL), "right click"));	/* wine.ini y = rbutton */
	CHECK(!strcmp(game_control_label(g, GP_UP, NULL), "cursor"));		/* dpad = mouse */
	CHECK(!strcmp(game_control_label(g, GAME_STICK_RIGHT, NULL), "Home/End/Del/PgDn"));
	CHECK(game_control_label(g, GP_B, NULL) == NULL);			/* none */
	CHECK(game_control_label(g, GP_NONE, NULL) == NULL);
	CHECK(game_control_label(g, GP_F5, NULL) == NULL);			/* nothing given */
#ifdef CONFIG_LANG_RU
	i18n_set("ru");
	CHECK(!strcmp(game_control_label(g, GP_A, NULL), "удар"));		/* [labels.ru] */
	CHECK(!strcmp(game_control_label(g, GP_X, NULL), "Enter"));
	CHECK(!strcmp(game_control_label(g, GP_Y, NULL), "правый клик"));
	CHECK(!strcmp(game_control_label(g, GAME_STICK_LEFT, NULL), "стрелки"));	/* not [labels] */
	i18n_set("en");
#endif
	CHECK(!strcmp(game_control_label(g, GP_A, NULL), "attack"));
	/* a combination: each key as shown */
	CHECK(!strcmp(game_control_label(g, GP_L2, NULL), "Shift+P"));
	CHECK(game_control_by_name("rstick") == GAME_STICK_RIGHT && game_control_by_name("L1") == GP_L1 &&
	      game_control_by_name("vol+") < 0);

	/* a recipe with [labels] only: shown in Russian too (B-2's review 16) */
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (f) {
		fputs("name = Knights\nexe = game.exe\n[keys]\nstick = arrows\n[labels]\na = attack\n", f);
		fclose(f);
	}
	CHECK(game_entries(&game_wine, true) == 1);
#ifdef CONFIG_LANG_RU
	i18n_set("ru");
	CHECK(!strcmp(game_control_label(g, GP_A, NULL), "attack"));		/* [labels]: no [labels.ru] */
	CHECK(!strcmp(game_control_label(g, GAME_STICK_LEFT, NULL), "стрелки"));	/* [keys] as before */
	i18n_set("en");
#endif

	/* round 2's R11: a label as long as it is (up to GAME_LABEL_MAX), cut
	 * only where a character ends; R10: hint and hint.ru read by nobody,
	 * the recipe as good without them */
	{
		char lng[600], want[GAME_LABEL_MAX];
		const char *ru70 = "ходьба, шаг в сторону (до упора — бег)";	/* 70 bytes: cut at 64 before */
		size_t n;

		lng[0] = '\0';
		while (strlen(lng) + strlen("бег ") < sizeof(lng) - 1)
			strcat(lng, "бег ");	/* 2-byte letters: 255 is in the middle of one */
		f = fopen(path, "w");
		CHECK(f != NULL);
		if (f) {
			fprintf(f, "name = Knights\nexe = game.exe\nhint = A  attack\nhint.ru = A  удар\n"
				"[labels]\na = attack\n[labels.ru]\na = %s\nb = %s\n", ru70, lng);
			fclose(f);
		}
		CHECK(game_entries(&game_wine, true) == 1);
		CHECK(!strcmp(game_title(g), "Knights"));
#ifdef CONFIG_LANG_RU
		i18n_set("ru");
		CHECK(strlen(ru70) > 64 && !strcmp(game_control_label(g, GP_A, NULL), ru70));	/* whole */
		n = strlen(game_control_label(g, GP_B, NULL));
		CHECK(n < GAME_LABEL_MAX && n >= GAME_LABEL_MAX - 4);
		memcpy(want, lng, n);
		want[n] = '\0';
		CHECK(!strcmp(game_control_label(g, GP_B, NULL), want));	/* a prefix of it */
		CHECK(((unsigned char)lng[n] & 0xc0) != 0x80);			/* cut where a letter starts */
		i18n_set("en");
#endif
	}
	unlink(path);
	snprintf(path, sizeof(path), "%s/knights", root);
	rmdir(path);
	rmdir(root);
	unsetenv("BARE_APP_WINE_GAMES");
	game_entries(&game_wine, true);
}
#endif

#ifdef CONFIG_GAME_NATIVE
/* game.ini's labels the same way (round 2's R11), hint keys skipped (R10) */
static void test_native_labels(void)
{
	extern const struct game_def game_native;
	char root[] = "/tmp/bare_app_test_nativeXXXXXX", path[256];
	struct game_ref g = { &game_native, 0 };
	const char *ru70 = "ходьба, шаг в сторону (до упора — бег)";
	FILE *f;

	CHECK(mkdtemp(root) != NULL);
	snprintf(path, sizeof(path), "%s/pad", root);
	CHECK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/pad/game.ini", root);
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (!f)
		return;
	fprintf(f, "name = Pad\nexe = /bin/true\nhint = A  jump\nhint.ru = A  прыжок\n[labels.ru]\nstick = %s\n", ru70);
	fclose(f);
	setenv("BARE_APP_NATIVE_DIRS", root, 1);
	CHECK(game_entries(&game_native, true) == 1);
	CHECK(!strcmp(game_title(g), "Pad"));
#ifdef CONFIG_LANG_RU
	i18n_set("ru");
	CHECK(game_control_label(g, GAME_STICK_LEFT, NULL) && !strcmp(game_control_label(g, GAME_STICK_LEFT, NULL), ru70));
	i18n_set("en");
#endif
	unlink(path);
	snprintf(path, sizeof(path), "%s/pad", root);
	rmdir(path);
	rmdir(root);
	unsetenv("BARE_APP_NATIVE_DIRS");
	game_entries(&game_native, true);
}
#endif

#ifdef CONFIG_SCREEN_BATTERY
static void bput(const char *root, const char *rel, const char *text)
{
	char path[512], *p;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	for (p = path + strlen(root) + 1; (p = strchr(p, '/')); p++) {
		*p = '\0';
		mkdir(path, 0755);
		*p = '/';
	}
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void bput_ll(const char *root, const char *rel, long long v)
{
	char text[32];

	snprintf(text, sizeof(text), "%lld\n", v);
	bput(root, rel, text);
}

/* A process's stat: utime is all its ticks */
static void bproc(const char *root, int pid, const char *comm, unsigned long flags, long long ticks,
		  long long start)
{
	char rel[64], text[320];

	snprintf(rel, sizeof(rel), "proc/%d/stat", pid);
	snprintf(text, sizeof(text), "%d (%s) S 1 1 1 0 -1 %lu 0 0 0 0 %lld 0 0 0 20 0 1 0 %lld 1000 10\n",
		 pid, comm, flags, ticks, start);
	bput(root, rel, text);
}

/* s seconds awake since the start, asleep_s asleep before them */
static struct battlog_now bnow(uint64_t s, uint64_t asleep_s, bool online, bool full,
			       enum battlog_state st, const char *game)
{
	return (struct battlog_now){ .mono_ms = 1000 + s * 1000, .boot_ms = 1000 + (s + asleep_s) * 1000,
				     .real_ms = (1700000000ULL + s + asleep_s) * 1000, .online = online,
				     .full = full, .state = st, .game = game };
}

/* Ticks every 5 s from s0 to s1 */
static void bticks(struct battlog *b, uint64_t s0, uint64_t s1, uint64_t asleep, bool online,
		   bool full, enum battlog_state st, const char *game)
{
	uint64_t s;

	for (s = s0; s <= s1; s += 5) {
		struct battlog_now n = bnow(s, asleep, online, full, st, game);

		battlog_tick(b, &n);
	}
}

#define BAT "sys/class/power_supply/bat/"
/* uAh: the floor is 799.98 mA (13333 uAh over 60 s), not 800 */
#define ABOUT(a, b) (llabs((long long)(a) - (long long)(b)) <= 1)

/*
 * The history: the current counted over the ticks, the records closed at
 * a minute and at a change, sleep from the level, the time not running,
 * the processes' estimate above the floor, the window since the last full
 * charge, all kept across a restart. The numbers worked out by hand:
 * 800 mA for 60 s = 13333 uAh, 1600 mA for 60 s = 26667 uAh, 2 % of
 * 4000 mAh = 80000 uAh, 900 mA for 60 s = 15000 uAh.
 */
static void test_battlog(void)
{
	char root[] = "/tmp/bare_app_battlog_XXXXXX", bat[600], path[600], cmd[64];
	struct battlog_info *in = malloc(sizeof(*in));
	const struct battlog_rec *r;
	long hz = sysconf(_SC_CLK_TCK);
	struct battlog_now n;
	struct battlog *b;
	int nr, i;

	if (!in || !mkdtemp(root)) {
		CHECK(!"mkdtemp");
		free(in);
		return;
	}
	bput(root, "sys/class/power_supply/ac/type", "Mains\n");
	bput(root, BAT "type", "Battery\n");
	bput_ll(root, BAT "charge_full", 4000000);
	bput_ll(root, BAT "capacity", 80);
	bput(root, BAT "status", "Discharging\n");
	bput_ll(root, BAT "voltage_now", 3900000);
	/* positive while discharging: the status turns it round */
	bput_ll(root, BAT "current_now", 800000);
	bproc(root, 100, "game", 0, 0, 5 * hz);
	bproc(root, 2, "kworker/0:1", 0x00200000UL, 0, 0);
	snprintf(path, sizeof(path), "%s/hist", root);
	snprintf(bat, sizeof(bat), "%s/" BAT, root);

	b = battlog_open(root, NULL, path, 1700000000);
	CHECK(b != NULL);
	if (!b)
		goto out;
	/* the menu: 30 s of the game's CPU, 10 s of the kernel's */
	bticks(b, 0, 55, 0, false, false, BATTLOG_MENU, NULL);
	bproc(root, 100, "game", 0, 30 * hz, 5 * hz);
	bproc(root, 2, "kworker/0:1", 0x00200000UL, 10 * hz, 0);
	bticks(b, 60, 60, 0, false, false, BATTLOG_MENU, NULL);
	r = battlog_records(b, &nr);
	CHECK(nr == 1 && r[0].state == BATTLOG_MENU && r[0].dur_s == 60 && r[0].uah == -13333 &&
	      r[0].cap == 80 && r[0].mv == 3900 && r[0].t == 1700000060 && !r[0].flags);
	/* a game at 1600 mA, all of the CPU's time its */
	bput_ll(root, BAT "current_now", 1600000);
	bticks(b, 60, 115, 0, false, false, BATTLOG_GAME, "abcd1234");
	bproc(root, 100, "game", 0, 90 * hz, 5 * hz);
	bticks(b, 120, 120, 0, false, false, BATTLOG_GAME, "abcd1234");
	r = battlog_records(b, &nr);
	CHECK(nr == 2 && r[1].state == BATTLOG_GAME && !strcmp(r[1].game, "abcd1234") &&
	      r[1].dur_s == 60 && r[1].uah == -26667);
	/* ten minutes asleep, 2 % gone */
	bput_ll(root, BAT "capacity", 78);
	n = bnow(125, 600, false, false, BATTLOG_MENU, NULL);
	CHECK(battlog_tick(b, &n));
	r = battlog_records(b, &nr);
	CHECK(nr == 3 && r[2].state == BATTLOG_SLEEP && r[2].dur_s == 600 && r[2].uah == -80000 &&
	      (r[2].flags & BATTLOG_F_LEVEL) && r[2].t == 1700000720 && r[2].cap == 78);

	battlog_summary(b, in);
	CHECK(in->battery && in->capacity == 78 && in->ma == -1600 && in->full_mah == 4000);
	CHECK(!in->since_full && in->from_t == 1700000000 && in->now_t == 1700000720);
	CHECK(in->npoints == 4 && in->points[3].dur_s == 0);	/* the interval just opened */
	CHECK(in->hist_from_t == 1700000000 && in->window == 0);
	CHECK(in->drained_uah == 120000 && in->awake_s == 120 && in->screen_s == 120 &&
	      in->sleep_s == 600);
	CHECK(in->nuses == 3 && in->uses[0].state == BATTLOG_SLEEP && in->uses[0].uah == 80000 &&
	      in->uses[1].state == BATTLOG_GAME && in->uses[1].uah == 26667 &&
	      in->uses[2].state == BATTLOG_MENU && in->uses[2].uah == 13333);
	/* the floor 800 mA: the game 3/4 of the first minute (all of it the
	 * floor's) and the whole second, 800 mA above it */
	CHECK(in->floor_ma == 800 && ABOUT(in->idle_uah, 26667));
	CHECK(in->nprocs == 2 && !strcmp(in->procs[0].name, "game") && ABOUT(in->procs[0].uah, 13333) &&
	      in->procs[0].cpu_s == 90 && !strcmp(in->procs[1].name, BATTLOG_KERNEL) &&
	      in->procs[1].uah == 0 && in->procs[1].cpu_s == 10);
	/* awake 2 minutes only: the time left from the readings, 1600 mA */
	CHECK(in->remain_min == 117);
	CHECK(in->nlive == 27 && in->live[26].ma == -1600 && in->live[0].ma == -800);

	/* restarted 200 s later: the time off a record, the processes kept */
	battlog_close(b, &n);
	b = battlog_open(root, bat, path, 1700000920);
	CHECK(b != NULL);
	if (!b)
		goto out;
	n = bnow(130, 790, false, false, BATTLOG_MENU, NULL);
	battlog_tick(b, &n);
	r = battlog_records(b, &nr);
	CHECK(nr == 4 && r[3].state == BATTLOG_OFF && r[3].dur_s == 200 && r[3].uah == 0);
	battlog_summary(b, in);
	CHECK(in->nprocs == 2 && ABOUT(in->procs[0].uah, 13333) && ABOUT(in->idle_uah, 26667));

	/* charged full, then off the charger: the window and the processes from there */
	bput_ll(root, BAT "capacity", 100);
	bput(root, BAT "status", "Full\n");
	bput_ll(root, BAT "current_now", 0);
	bticks(b, 135, 200, 790, true, true, BATTLOG_MENU, NULL);
	battlog_summary(b, in);
	CHECK(!in->since_full && in->online && in->remain_min == -1);
	bput(root, BAT "status", "Discharging\n");
	bput_ll(root, BAT "current_now", 900000);
	bticks(b, 205, 205, 790, false, false, BATTLOG_MENU, NULL);	/* the charger's record */
	r = battlog_records(b, &nr);
	CHECK(r[nr - 1].flags == (BATTLOG_F_ONLINE | BATTLOG_F_FULL));
	bticks(b, 210, 230, 790, false, false, BATTLOG_MENU, NULL);
	/* born since the last record (after boot 1021 s): all its ticks count */
	bproc(root, 300, "unzip", 0, 30 * hz, 1021 * hz);
	bticks(b, 235, 265, 790, false, false, BATTLOG_MENU, NULL);
	r = battlog_records(b, &nr);
	CHECK(!r[nr - 1].flags && r[nr - 1].uah == -15000 && r[nr - 1].dur_s == 60);
	battlog_summary(b, in);
	/* the points: all of the history; the totals: the window only */
	CHECK(in->since_full && in->from_t == r[nr - 2].t && in->drained_uah == 15000 &&
	      in->npoints == nr + 1 && in->window == nr - 1 && in->nuses == 1);
	CHECK(in->hist_from_t == r[0].t - r[0].dur_s && in->points[0].t == r[0].t &&
	      in->points[in->window].t == r[nr - 1].t);
	CHECK(in->procs_from_t == r[nr - 2].t && ABOUT(in->idle_uah, 13333));
	CHECK(in->nprocs == 1 && !strcmp(in->procs[0].name, "unzip") && in->procs[0].cpu_s == 30 &&
	      ABOUT(in->procs[0].uah, 1667));
	for (i = 0; i < nr - 1; i++)
		CHECK(r[i].t <= r[i + 1].t);
	battlog_close(b, NULL);
out:
	snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	i = system(cmd);
	(void)i;
	free(in);
}

/* The lines of a file, its first one into first ("" none); -1 no file */
static int blines(const char *path, char *first, size_t size)
{
	char line[256];
	int n = 0;
	FILE *f = fopen(path, "r");

	first[0] = '\0';
	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f))
		if (!n++)
			snprintf(first, size, "%s", line);
	fclose(f);
	return n;
}

/*
 * The level graph's window (gui/view/core/battgraph.c) over histories:
 * every zoom offered is inside the history, the ladder goes one way by
 * span, fixed spans move along it by halves and come back to now.
 */
#define BG_MAX(a, b) ((a) > (b) ? (a) : (b))
#define BG_MIN(a, b) ((a) < (b) ? (a) : (b))

static void bg_info(struct battlog_info *in, uint32_t kept_s, uint32_t since_s, bool full, int remain)
{
	memset(in, 0, sizeof(*in));
	in->battery = true;
	in->now_t = 1800000000;
	in->hist_from_t = in->now_t - kept_s;
	in->from_t = full ? in->now_t - since_s : in->hist_from_t;
	in->since_full = full;
	in->remain_min = remain;
	in->npoints = 1;
}

static void test_battgraph(void)
{
	static const struct {
		uint32_t kept, since;
		bool full;
		int remain;
		int nzooms;		/* offered */
		enum battgraph_zoom def, nearest;
	} cases[] = {
		{ 47 * 3600, 3 * 3600, true, 120, 7, BG_SINCE, BG_1H },	/* all of them */
		{ 47 * 3600, 3 * 3600, true, -1, 7, BG_SINCE, BG_1H },
		{ 1800, 1800, false, 40, 1, BG_ALL, BG_ALL },		/* half an hour: everything only */
		{ 2 * 3600, 2 * 3600, false, -1, 2, BG_ALL, BG_1H },	/* no charge: no "since" */
		{ 10 * 3600, 7 * 3600, true, 600, 5, BG_SINCE, BG_1H },	/* 24 h and 12 h longer than kept */
		{ 3 * 3600, 600, true, 40, 3, BG_SINCE, BG_SINCE },	/* "since" shorter than an hour */
		{ 5 * 3600, 5 * 3600, true, -1, 3, BG_ALL, BG_1H },	/* since == everything: one of them */
		{ 6 * 3600, 6 * 3600 - 1, true, -1, 4, BG_SINCE, BG_1H },	/* a tie with 6 h: the fixed one after it */
	};
	struct battlog_info *in = malloc(sizeof(*in));
	unsigned c;

	if (!in) {
		CHECK(0);
		return;
	}
	for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
		struct battgraph g, back;
		struct battgraph_win w, w2;
		uint32_t prev_span = UINT32_MAX;
		int n = 1, steps;

		bg_info(in, cases[c].kept, cases[c].since, cases[c].full, cases[c].remain);
		battgraph_reset(&g, in);
		CHECK(g.zoom == cases[c].def && g.end_t == 0);
		/* farthest first: from the default out to everything */
		while (battgraph_zoom(&g, in, -1))
			;
		CHECK(g.zoom == BG_ALL);
		CHECK(!battgraph_zoom(&g, in, -1));
		/* then closer and closer: each zoom inside the history, spans down */
		for (;;) {
			uint32_t span;

			battgraph_window(&g, in, &w);
			span = w.fixed ? w.t1 - w.t0 : in->now_t - w.t0;
			CHECK(w.t0 >= in->hist_from_t && w.t0 < w.t1);
			CHECK(span <= prev_span && (span < prev_span || g.zoom != BG_ALL));
			CHECK(w.now && g.end_t == 0);		/* zooming from now stays at now */
			if (w.fixed) {
				CHECK(w.t1 == in->now_t && w.span == battgraph_fixed_span(g.zoom) &&
				      w.span < cases[c].kept);
			} else {
				uint32_t pred = in->remain_min > 0 ? (uint32_t)in->remain_min * 60 : 0,
					 most = BG_MAX(span, 3600);

				CHECK(w.t0 == (g.zoom == BG_ALL ? in->hist_from_t : in->from_t));
				CHECK(w.t1 == BG_MAX(in->now_t + BG_MIN(pred, most), w.t0 + 3600));
			}
			CHECK(g.zoom != BG_SINCE || (in->since_full && in->from_t > in->hist_from_t));
			prev_span = span;
			if (!battgraph_zoom(&g, in, 1))
				break;
			n++;
		}
		CHECK(n == cases[c].nzooms);
		CHECK(g.zoom == cases[c].nearest);

		/* the fixed spans move by halves, back to now and no further */
		for (int z = BG_24H; z <= BG_1H; z++) {
			g.zoom = (enum battgraph_zoom)z;
			g.end_t = 0;
			battgraph_window(&g, in, &w);
			if (battgraph_fixed_span(g.zoom) >= cases[c].kept) {
				CHECK(!w.fixed);	/* not offered: the default's window */
				CHECK(!battgraph_pan(&g, in, -1));
				continue;
			}
			CHECK(w.fixed && w.now && w.span == battgraph_fixed_span(g.zoom));
			CHECK(!battgraph_pan(&g, in, 1) && g.end_t == 0);	/* not past now */
			CHECK(battgraph_pan(&g, in, -1));
			battgraph_window(&g, in, &w2);
			CHECK(!w2.now && w2.span == w.span &&
			      (w2.t0 == in->hist_from_t || w2.t1 == w.t1 - w.span / 2));
			back = g;
			CHECK(battgraph_pan(&back, in, 1) && back.end_t == 0);	/* back to now */
			for (steps = 0; battgraph_pan(&g, in, -1) && steps < 200; steps++)
				;
			battgraph_window(&g, in, &w2);
			CHECK(steps < 200 && w2.t0 == in->hist_from_t && w2.t1 - w2.t0 == w.span);
			CHECK(!battgraph_pan(&g, in, -1));
			for (steps = 0; battgraph_pan(&g, in, 1) && steps < 200; steps++)
				;
			CHECK(steps < 200 && g.end_t == 0);
		}
		battgraph_reset(&g, in);
		CHECK(!battgraph_pan(&g, in, -1) && !battgraph_pan(&g, in, 1));	/* not a fixed span */
	}

	/* zooming in keeps the middle of what was shown; out too, within the history */
	{
		static const enum battgraph_zoom order[] = { BG_ALL, BG_24H, BG_12H, BG_6H, BG_SINCE,
							     BG_3H, BG_1H };
		struct battgraph g = { BG_ALL, 0 };
		struct battgraph_win w, w2;
		unsigned k;

		/* the ladder, "since" (3 h) before the fixed 3 h of a tie */
		bg_info(in, 47 * 3600, 3 * 3600, true, 120);
		for (k = 1; k < sizeof(order) / sizeof(order[0]); k++)
			CHECK(battgraph_zoom(&g, in, 1) && g.zoom == order[k]);
		g.zoom = BG_6H;
		g.end_t = 0;
		g.end_t = in->now_t - 10 * 3600;
		battgraph_window(&g, in, &w);
		CHECK(battgraph_zoom(&g, in, 1) && g.zoom == BG_3H);
		battgraph_window(&g, in, &w2);
		CHECK(w2.t0 + (w2.t1 - w2.t0) / 2 == w.t0 + (w.t1 - w.t0) / 2);
		CHECK(battgraph_zoom(&g, in, -1) && battgraph_zoom(&g, in, -1) && g.zoom == BG_12H);
		battgraph_window(&g, in, &w2);
		CHECK(w2.t0 + (w2.t1 - w2.t0) / 2 == w.t0 + (w.t1 - w.t0) / 2);
		/* near the start: kept inside */
		g.zoom = BG_6H;
		g.end_t = in->hist_from_t + 6 * 3600;
		CHECK(battgraph_zoom(&g, in, -1) && g.zoom == BG_12H);
		battgraph_window(&g, in, &w2);
		CHECK(w2.t0 == in->hist_from_t && w2.t1 == in->hist_from_t + 12 * 3600);
		/* near now: following it */
		g.zoom = BG_1H;
		g.end_t = in->now_t - 600;
		CHECK(battgraph_zoom(&g, in, -1) && g.zoom == BG_3H && g.end_t == 0);
		/* a window left behind stays where it was as the time goes on */
		g.zoom = BG_3H;
		g.end_t = in->now_t - 5 * 3600;
		in->now_t += 600;
		battgraph_window(&g, in, &w2);
		CHECK(w2.t1 == in->now_t - 600 - 5 * 3600 && !w2.now);
		/* the zoom chosen gone (charged again: no "since"): the default's window */
		g.zoom = BG_SINCE;
		g.end_t = 0;
		in->since_full = false;
		in->from_t = in->hist_from_t;
		battgraph_window(&g, in, &w2);
		CHECK(w2.t0 == in->hist_from_t && !w2.fixed);
		CHECK(battgraph_zoom(&g, in, 1) && g.zoom == BG_24H);
	}
	free(in);
}

/*
 * The raw readings: a line a tick with the voltage and the current of the
 * same moment; a new file when the battery turns full on the charger, the
 * old one kept as .prev; a restart while full starts none.
 */
static void test_battlog_raw(void)
{
	char root[] = "/tmp/bare_app_battraw_XXXXXX", path[600], raw[620], prev[640], line[256],
	     cmd[64];
	struct battlog_now n;
	struct battlog *b;
	int mv, ma, i;

	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	bput(root, BAT "type", "Battery\n");
	bput_ll(root, BAT "charge_full", 4000000);
	bput_ll(root, BAT "capacity", 30);
	bput(root, BAT "status", "Discharging\n");
	bput_ll(root, BAT "voltage_now", 3650000);
	bput_ll(root, BAT "voltage_ocv", 3700000);
	bput_ll(root, BAT "current_now", 1500000);
	snprintf(path, sizeof(path), "%s/hist", root);
	snprintf(raw, sizeof(raw), "%s.raw", path);
	snprintf(prev, sizeof(prev), "%s.raw.prev", path);

	b = battlog_open(root, NULL, path, 1700000000);
	CHECK(b != NULL);
	if (!b)
		goto out;
	CHECK(!battlog_last(b, &mv, &ma));
	bticks(b, 0, 10, 0, false, false, BATTLOG_GAME, "abcd1234");
	CHECK(battlog_last(b, &mv, &ma) && mv == 3650 && ma == -1500);
	CHECK(blines(raw, line, sizeof(line)) == 4 && !strcmp(line, BATTLOG_RAW_HEAD "\n"));
	{
		FILE *f = fopen(raw, "r");
		char l2[256] = "";

		if (f) {
			for (i = 0; i < 2 && fgets(l2, sizeof(l2), f); i++)
				;
			fclose(f);
		}
		CHECK(!strcmp(l2, "1700000000000,1000,1000,3650,-1500,30,3700,1,0,abcd1234\n"));
	}
	/* on the charger, charging: the same file */
	bput(root, BAT "status", "Charging\n");
	bput_ll(root, BAT "current_now", 1200000);
	bticks(b, 15, 20, 0, true, false, BATTLOG_MENU, NULL);
	CHECK(blines(raw, line, sizeof(line)) == 6 && blines(prev, line, sizeof(line)) == -1);
	/* full: a new file, the cycle before kept */
	bput(root, BAT "status", "Full\n");
	bticks(b, 25, 35, 0, true, true, BATTLOG_MENU, NULL);
	CHECK(blines(prev, line, sizeof(line)) == 6);
	CHECK(blines(raw, line, sizeof(line)) == 4 && !strcmp(line, BATTLOG_RAW_HEAD "\n"));
	/* restarted while full: goes on in the same file */
	n = bnow(40, 0, true, true, BATTLOG_MENU, NULL);
	battlog_close(b, &n);
	b = battlog_open(root, NULL, path, 1700000040);
	CHECK(b != NULL);
	if (!b)
		goto out;
	bticks(b, 40, 40, 0, true, true, BATTLOG_MENU, NULL);
	CHECK(blines(raw, line, sizeof(line)) == 5 && blines(prev, line, sizeof(line)) == 6);
	/* off the charger and full again later: the next cycle */
	bput(root, BAT "status", "Discharging\n");
	bticks(b, 45, 45, 0, false, false, BATTLOG_MENU, NULL);
	bput(root, BAT "status", "Full\n");
	bticks(b, 50, 50, 0, true, true, BATTLOG_MENU, NULL);
	CHECK(blines(prev, line, sizeof(line)) == 6 && blines(raw, line, sizeof(line)) == 2);
	battlog_close(b, NULL);
out:
	snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	i = system(cmd);
	(void)i;
}
#endif


#ifdef CONFIG_GAMES
/* A launch log as games/game_log.c writes it: the game's lines, the foot,
 * the kernel's lines */
static void write_log(const char *path, const char *game, const char *kernel)
{
	FILE *f = fopen(path, "w");

	if (!f)
		return;
	fprintf(f, "bare_app: a launch of a game\ngame:     T (t, 00000000)\n"
		   "--- what the game printed ---\n%s--- the end ---\nended:    x\nhow:      x\n"
		   "--- what the kernel said meanwhile ---\n%s", game, kernel);
	fclose(f);
}

/*
 * game_error_find(): whether a launch failed and why, as a matrix of logs
 * and statuses through the real entry (files on disk). Invariants: exit 0
 * without a crash rule is no failure (a rule without crash only explains);
 * a signal or a status other than 0 always is; a crash rule makes exit 0 a
 * failure; a rule matches only in its part of the log (kernel, game); the
 * first rule in the file wins; "require" must be there too; the text is
 * the language's, else English; no rules or no log: the status alone.
 */
static void test_game_errors(void)
{
	static const char rules_text[] =
		"; rules for the test\n"
		"[k-crash]\nwhere = kernel\nmatch = Out of memory: Killed process\ncrash = yes\n"
		"text = OOM\ntext.ru = ООМ\n\n"
		"[dll]\nmatch = import_dll Library * (which is needed by\nrequire = loader_init\n"
		"crash = yes\ntext = needs %1\ntext.ru = нужна %1\n\n"
		"[hint]\nmatch = Read-only file system\ntext = ro\n\n"
		"[ex]\nmatch = boom\nexclude = helper\ncrash = yes\ntext = ex\n";
	static const char dll[] = "[ 1.0] 0024:err:module:import_dll Library d3dx9_43.dll (which is "
				  "needed by L\"C:\\\\WWP.exe\") not found\n";
	static const char init[] = "[ 1.0] 0024:err:module:loader_init Importing dlls for L\"C:\\\\WWP.exe\" "
				   "failed, status c0000135\n";
	static const char oom[] = "[ 99.1] Out of memory: Killed process 551 (Falloutw.exe)\n";
	enum { E0 = 0, E1 = 1 << 8, E3 = 3 << 8, S11 = 11, S9 = 9 };
	char dir[] = "/tmp/bare_app_test_errXXXXXX", rules[64], log[64], game[512], kernel[256];
	const struct {
		const char *name, *game, *kernel;
		int status;
		bool no_rules, no_log;
		const char *lang;
		bool failed;
		const char *rule, *text;
	} cells[] = {
		{ "quiet, exit 0", "", "(nothing)\n", E0, false, false, "ru", false, "", "" },
		{ "quiet, exit 3", "", "(nothing)\n", E3, false, false, "ru", true, "", "" },
		{ "quiet, signal 11", "", "(nothing)\n", S11, false, false, "ru", true, "", "" },
		{ "OOM in the kernel, exit 0", "", oom, E0, false, false, "ru", true, "k-crash", "ООМ" },
		{ "OOM in the kernel, signal 9", "", oom, S9, false, false, "ru", true, "k-crash", "ООМ" },
		{ "OOM words in the game's lines", oom, "(nothing)\n", E0, false, false, "ru", false, "", "" },
		{ "missing DLL, exit 0", "DLL+INIT", "(nothing)\n", E0, false, false, "ru", true, "dll",
		  "нужна d3dx9_43.dll" },
		{ "import_dll without loader_init", "DLL", "(nothing)\n", E0, false, false, "ru", false, "", "" },
		{ "a hint, exit 0", "x: Read-only file system\n", "(nothing)\n", E0, false, false, "ru", false,
		  "", "" },
		{ "a hint, exit 3, English text", "x: Read-only file system\n", "(nothing)\n", E3, false, false,
		  "ru", true, "hint", "ro" },
		{ "a language with no text: English", "DLL+INIT", "(nothing)\n", E0, false, false, "de", true,
		  "dll", "needs d3dx9_43.dll" },
		{ "two rules: the first in the file", "DLL+INIT", oom, E0, false, false, "en", true, "k-crash",
		  "OOM" },
		{ "no rules file, exit 3", "DLL+INIT", oom, E3, true, false, "ru", true, "", "" },
		{ "no rules file, exit 0", "DLL+INIT", oom, E0, true, false, "ru", false, "", "" },
		{ "no log, signal 11", "", "", S11, false, true, "ru", true, "", "" },
		{ "no log, exit 0", "", "", E0, false, true, "ru", false, "", "" },
		{ "an excluded piece in the only match line", "x: boom in a helper\n", "(nothing)\n", E0, false,
		  false, "ru", false, "", "" },
		{ "an excluded line, then one that is not", "x: boom in a helper\ny: boom in the game\n",
		  "(nothing)\n", E0, false, false, "ru", true, "ex", "ex" },
		{ "the game prints the foot's words", "--- the end ---\nhow: x\n--- what the kernel said "
		  "meanwhile ---\n" "[ 1.0] Out of memory: Killed process 1\n", "(nothing)\n", E0, false, false,
		  "ru", false, "", "" },
	};
	struct game_error e;
	FILE *f;

	CHECK(mkdtemp(dir) != NULL);
	snprintf(rules, sizeof(rules), "%s/errors.ini", dir);
	snprintf(log, sizeof(log), "%s/1.log", dir);
	f = fopen(rules, "w");
	CHECK(f != NULL);
	if (!f)
		return;
	fputs(rules_text, f);
	fclose(f);
	for (size_t i = 0; i < sizeof(cells) / sizeof(cells[0]); i++) {
		const char *g = cells[i].game;

		if (!strcmp(g, "DLL+INIT"))
			snprintf(game, sizeof(game), "%s%s", dll, init);
		else if (!strcmp(g, "DLL"))
			snprintf(game, sizeof(game), "%s", dll);
		else
			snprintf(game, sizeof(game), "%s", g);
		snprintf(kernel, sizeof(kernel), "%s", cells[i].kernel);
		write_log(log, game, kernel);
		game_error_find(cells[i].no_rules ? "/nonexistent/errors.ini" : rules,
				cells[i].no_log ? NULL : log, cells[i].status, cells[i].lang, &e);
		if (e.failed != cells[i].failed || strcmp(e.rule, cells[i].rule) ||
		    strcmp(e.text, cells[i].text)) {
			fprintf(stderr, "game_errors: %s: failed %d rule \"%s\" text \"%s\"\n", cells[i].name,
				e.failed, e.rule, e.text);
			failures++;
		}
	}

	/* the rules as installed, on lines the programs print */
	{
		static const struct {
			const char *name, *game, *kernel;
			int status;
			const char *rule;
		} real[] = {
			{ "Wine: a page fault, exit 0",
			  "[ 9.1] wine: Unhandled page fault on read access to 00000000 at address 004A1234 "
			  "(thread 0024), starting debugger...\n", "(nothing)\n", E0, "wine-crash" },
			{ "Wine: a missing DLL", dll, "(nothing)\n", E0, "" },
			{ "Wine: a missing DLL that stops it", "DLL+INIT", "(nothing)\n", E0, "wine-missing-dll" },
			{ "Half-Life: its own crash handler, exit 0",
			  "[ 24.8] Crash: signal 11 errno 0 with code 0 at 0x2d3 (nil)\n", "(nothing)\n", E0,
			  "xash-crash" },
			{ "OOM", "", "[ 3.0] Out of memory: Killed process 551 (Falloutw.exe) total-vm:1kB\n",
			  S9, "oom" },
			{ "winebare without bare_app_wine",
			  "[ 2.0] 0030:err:winebare:connect_app no answer from bare_app_wine\n", "(nothing)\n",
			  E0, "wine-no-driver" },
			{ "a GPU fault explains a crash", "",
			  "[ 5.0] panfrost ffe40000.gpu: js fault, js=1, status=DATA_INVALID_FAULT\n", S11,
			  "gpu-fault" },
			{ "Wine's own rundll32 does not start, the game quits",
			  "[ 20.0] wine: failed to start L\"C:\\\\windows\\\\sysarm32\\\\rundll32.exe\": c0000135\n"
			  "[ 30.0] bare_app_wine: the game has ended (exit code 0), waiting for Wine\n",
			  "(nothing)\n", E0, "" },
			{ "the game's own program does not start",
			  "[ 0.6] wine: failed to start L\"D:\\\\zz\\\\bad.exe\": c0000135\n", "(nothing)\n", E0,
			  "wine-start" },
			{ "a DLL a Wine program needs, the game quits",
			  "[ 1.0] 0040:err:module:import_dll Library foo.dll (which is needed by "
			  "L\"C:\\\\windows\\\\system32\\\\winedevice.exe\") not found\n"
			  "[ 1.0] 0040:err:module:loader_init Importing dlls for L\"C:\\\\windows\\\\system32\\\\"
			  "winedevice.exe\" failed, status c0000135\n", "(nothing)\n", E0, "" },
			{ "a GPU fault alone is no failure", "",
			  "[ 5.0] panfrost ffe40000.gpu: js fault, js=1, status=DATA_INVALID_FAULT\n", E0, "" },
			{ "Fallout as it quits",
			  "[ 0.5] 0074:err:vulkan:vulkan_init_once Wine was built without Vulkan support.\n"
			  "[ 0.7] bare_app_wine: the game has ended (exit code 0), waiting for Wine\n",
			  "[ 1.0]  fe.dai-link-1: ASoC: no backend DAIs enabled\n", E0, "" },
		};
		char installed[PATH_MAX];

		snprintf(installed, sizeof(installed), "%s/data/errors.ini", BARE_APP_SOURCE_DIR);
		for (size_t i = 0; i < sizeof(real) / sizeof(real[0]); i++) {
			if (!strcmp(real[i].game, "DLL+INIT"))
				snprintf(game, sizeof(game), "%s%s", dll, init);
			else
				snprintf(game, sizeof(game), "%s", real[i].game);
			write_log(log, game, real[i].kernel);
			game_error_find(installed, log, real[i].status, "ru", &e);
			if (strcmp(e.rule, real[i].rule) || (real[i].rule[0] && !e.text[0])) {
				fprintf(stderr, "game_errors (errors.ini): %s: rule \"%s\" text \"%s\"\n",
					real[i].name, e.rule, e.text);
				failures++;
			}
		}
		/* game_heal_of(): what the device fixes of those (stage 8), folder
		 * "wwp", a Windows game or not */
		static const struct {
			const char *name, *game;
			int status;
			bool wine, offer;
			enum game_heal_kind kind;
			const char *arg, *folder;
		} heal[] = {
			{ "a missing DLL", "DLL+INIT", E0, true, true, GAME_HEAL_DLL, "d3dx9_43.dll", "wwp" },
			{ "a missing DLL, not wine.ini", "DLL+INIT", E0, false, true, GAME_HEAL_DLL, "d3dx9_43.dll", "wwp" },
			{ "a DLL of a path", "[ 1.0] err:module:import_dll Library C:\\x\\Bink32.DLL (which is needed by "
			  "L\"D:\\\\wwp\\\\g.exe\") not found\n[ 1.0] err:module:loader_init x\n", E0, true, true,
			  GAME_HEAL_DLL, "Bink32.DLL", "wwp" },
			{ "not a DLL", "[ 1.0] err:module:import_dll Library x.drv (which is needed by L\"a\") not found\n"
			  "[ 1.0] err:module:loader_init x\n", E0, true, false, 0, "", "wwp" },
			{ "the card read-only", "[ 2.0] fopen /games/wwp/Save/slot1.sav: Read-only file system\n", E1,
			  true, true, GAME_HEAL_WRITABLE, "Save/slot1.sav", "wwp" },
			{ "its copy read-only", "[ 2.0] /data/wine/games/wwp/cfg.ini: Read-only file system.\n", E1,
			  true, true, GAME_HEAL_WRITABLE, "cfg.ini", "wwp" },
			{ "the card read-only, not wine.ini", "[ 2.0] fopen /games/wwp/Save/x: Read-only file system\n",
			  E1, false, false, 0, "", "wwp" },
			{ "another game's folder", "[ 2.0] fopen /games/other/x: Read-only file system\n", E1, true,
			  false, 0, "", "wwp" },
			{ "a folder that starts the same", "[ 2.0] fopen /games/wwp2/x: Read-only file system\n", E1,
			  true, false, 0, "", "wwp" },
			{ "out of the folder", "[ 2.0] fopen /games/wwp/../x: Read-only file system\n", E1, true,
			  false, 0, "", "wwp" },
			{ "no path", "[ 2.0] write: Read-only file system\n", E1, true, false, 0, "", "wwp" },
			{ "a path ending a sentence", "[ 2.0] cannot write /games/wwp/opt.cfg. Read-only file system\n",
			  E1, true, true, GAME_HEAL_WRITABLE, "opt.cfg", "wwp" },
			{ "a crash", "[ 9.1] wine: Unhandled page fault on read access\n", E0, true, false, 0, "", "wwp" },
		};
		for (size_t i = 0; i < sizeof(heal) / sizeof(heal[0]); i++) {
			struct game_heal h;
			bool offer;

			if (!strcmp(heal[i].game, "DLL+INIT"))
				snprintf(game, sizeof(game), "%s%s", dll, init);
			else
				snprintf(game, sizeof(game), "%s", heal[i].game);
			write_log(log, game, "(nothing)\n");
			game_error_find(installed, log, heal[i].status, "ru", &e);
			offer = game_heal_of(&e, heal[i].folder, heal[i].wine, &h);
			if (offer != heal[i].offer ||
			    (offer && (h.kind != heal[i].kind || strcmp(h.arg, heal[i].arg) || strcmp(h.folder, "wwp")))) {
				fprintf(stderr, "game_heal_of: %s: rule \"%s\" arg \"%s\": offer %d kind %d \"%s\"\n",
					heal[i].name, e.rule, e.arg, offer, h.kind, h.arg);
				failures++;
			}
		}
	}
	unlink(rules);
	unlink(log);
	rmdir(dir);
}
#endif

#ifdef CONFIG_GAME_WINE
/*
 * game_storage() of a Windows game: its directory on the games card, the
 * tree beside the prefix, each "saves" in the Windows user's profile ("\"
 * made "/", a trailing "/" dropped); what would leave the profile (a
 * "..", an absolute path, a drive) is left out, as are "saves" past the
 * room.
 */
static void test_wine_storage(void)
{
	extern const struct game_def game_wine;
	char root[] = "/tmp/bare_app_test_wsXXXXXX", path[256], want[512];
	struct game_ref g = { &game_wine, 0 };
	const struct passwd *pw = getpwuid(geteuid());
	struct game_storage st;
	FILE *f;

	CHECK(mkdtemp(root) != NULL && pw != NULL);
	if (!pw)
		return;
	snprintf(path, sizeof(path), "%s/monkey1", root);
	CHECK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/monkey1/wine.ini", root);
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (!f)
		return;
	fputs("name = Monkey\nexe = m.exe\n"
	      "saves = Documents\\Telltale Games\\monkey1\\\n"
	      "saves = ../../etc\nsaves = Documents/../../x\nsaves = /etc\nsaves = C:/windows\n"
	      "saves = AppData/Local/inXile entertainment/The Bard's Tale\n"
	      "saves = a\nsaves = b\nsaves = c\n", f);
	fclose(f);
	setenv("BARE_APP_WINE_GAMES", root, 1);
	setenv("BARE_APP_WINE_PREFIX", "/data/wine/prefix", 1);
	CHECK(game_entries(&game_wine, true) == 1);
	CHECK(game_storage(g, &st));
	snprintf(want, sizeof(want), "%s/monkey1", root);
	CHECK(!strcmp(st.files, want));
	CHECK(st.n_data == 5);	/* the tree and 4 "saves": c past the room */
	CHECK(!strcmp(st.data[0], "/data/wine/games/monkey1"));
	snprintf(want, sizeof(want), "/data/wine/prefix/drive_c/users/%s/Documents/Telltale Games/monkey1",
		 pw->pw_name);
	CHECK(!strcmp(st.data[1], want));
	snprintf(want, sizeof(want),
		 "/data/wine/prefix/drive_c/users/%s/AppData/Local/inXile entertainment/The Bard's Tale",
		 pw->pw_name);
	CHECK(!strcmp(st.data[2], want));
	CHECK(strstr(st.data[3], "/a") && strstr(st.data[4], "/b"));
	for (int i = 0; i < st.n_data; i++)
		CHECK(!strstr(st.data[i], "..") && !strstr(st.data[i], "/etc") && !strstr(st.data[i], ":"));
	unsetenv("BARE_APP_WINE_PREFIX");
	unsetenv("BARE_APP_WINE_GAMES");
	unlink(path);
	snprintf(path, sizeof(path), "%s/monkey1", root);
	rmdir(path);
	rmdir(root);
	game_entries(&game_wine, true);
}
#endif

#if defined(CONFIG_GAME_WINE) || defined(CONFIG_GAME_NATIVE)
#include <dirent.h>
#include "games/ini_layer.h"

/* text into root/rel, the directories made */
static void lput(const char *root, const char *rel, const char *text)
{
	char path[1024];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	CHECK(ini_layer_mkdirs(path) == 0);
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

/* root/rel whole ("" if it is not there) */
static const char *lget(const char *root, const char *rel)
{
	static char text[16384];
	char path[1024];
	size_t n = 0;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	text[0] = '\0';
	f = fopen(path, "r");
	if (f) {
		n = fread(text, 1, sizeof(text) - 1, f);
		fclose(f);
	}
	text[n] = '\0';
	return text;
}

static bool lexists(const char *root, const char *rel)
{
	char path[1024];

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	return access(path, F_OK) == 0;
}

/* how many times needle is in text */
static int count_of(const char *text, const char *needle)
{
	int n = 0;

	for (const char *p = text; (p = strstr(p, needle)); p += strlen(needle))
		n++;
	return n;
}

/* path and what is in it, never through a link or into another file system */
static void lrm_tree(const char *path, dev_t dev)
{
	struct stat st;
	struct dirent *e;
	DIR *d;

	if (lstat(path, &st) < 0 || st.st_dev != dev)
		return;
	if (!S_ISDIR(st.st_mode)) {
		unlink(path);
		return;
	}
	d = opendir(path);
	while (d && (e = readdir(d))) {
		char sub[1024];

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
		lrm_tree(sub, dev);
	}
	if (d)
		closedir(d);
	rmdir(path);
}

/* the test's own tree under /tmp, never past its file system */
static void lrm(const char *root)
{
	struct stat st;

	if (!strncmp(root, "/tmp/bare_app_test_", 19) && lstat(root, &st) == 0)
		lrm_tree(root, st.st_dev);
}
#endif

#ifdef CONFIG_GAME_WINE
#include "games/wine.h"

static const char layer_base[] =
	"name = Pirates\nexe = Pirates!.exe\nargs =\nmode = 800x600\nmodes = 1280x960\n"
	"reg = HKCU\\A\\x=1\nreg = HKCU\\A\\y=2\nreg = HKCU\\A\\z=3\n"
	"saves = Documents/My Games/pirates\n"
	"[keys]\nstick = mouse\na = lbutton ; a comment\nb = esc\n"
	"[labels]\nb = back\n"
	"[labels.ru]\nb = назад\n";

/* the entry of the wine game in folder, -1 none */
static int wine_entry(const char *folder)
{
	extern const struct game_def game_wine;
	int n = game_entries(&game_wine, false);

	for (int i = 0; i < n; i++) {
		struct game_ref r = { &game_wine, i };
		char name[64];

		if (!strcmp(game_log_name(r, name, sizeof(name)), folder))
			return i;
	}
	return -1;
}

/*
 * The recipe's layer over a game's wine.ini (ini_layer.h), through the
 * real scan (game_entries(rescan)), game_def.layer (what FIFO "reload"
 * calls) and what wine_start hands bare_app_wine (wine_effective_ini())
 */
/* var of a game_vars: its value, NULL if it is not there */
static const char *var_of(const struct game_vars *v, const char *name)
{
	size_t n = strlen(name);

	for (int k = 0; k < v->n; k++)
		if (!strncmp(v->v[k], name, n) && v->v[k][n] == '=')
			return v->v[k] + n + 1;
	return NULL;
}

/* A Windows game's sound where bare_app sends the games' (game_env.pcm):
 * winealsa plays to alsa-lib's "default", whose card (and hw's device)
 * alsa.conf takes from ALSA_CARD, ALSA_PCM_DEVICE */
static void wine_sound_vars(int i)
{
	struct game_env loop = { .pcm = "/dev/snd/pcmC1D0p", .loop = true }, dev = { .pcm = "/dev/snd/pcmC0D0p" };
	struct game_env odd = { .pcm = "/dev/snd/pcmC2D3p" }, none = { .loop = true }, bad = { .pcm = "/dev/dsp" };
	struct game_vars v = { 0 };
	const char *c, *d;

	wine_vars(i, &loop, &v);	/* the route runs: the loopback */
	c = var_of(&v, "ALSA_CARD");
	d = var_of(&v, "ALSA_PCM_DEVICE");
	CHECK(c && !strcmp(c, "1") && d && !strcmp(d, "0"));
	CHECK(var_of(&v, "BARE_APP_WINE_PREFIX") != NULL);	/* the rest as before */
	/* winealsa: "default" only, waited for while busy (Wine 0037) */
	c = var_of(&v, "WINEALSA_DEVICE");
	CHECK(c && !strcmp(c, "default"));
	/* ...with its "default" of 10 ms periods (data/wine-alsa.conf) */
	c = var_of(&v, "ALSA_CONFIG_PATH");
	CHECK(c && strlen(c) > 15 && !strcmp(c + strlen(c) - 15, "/wine-alsa.conf"));
	setenv("BARE_APP_WINE_ALSA", "/elsewhere/a.conf", 1);
	memset(&v, 0, sizeof(v));
	wine_vars(i, &loop, &v);
	c = var_of(&v, "ALSA_CONFIG_PATH");
	CHECK(c && !strcmp(c, "/elsewhere/a.conf"));
	unsetenv("BARE_APP_WINE_ALSA");
	memset(&v, 0, sizeof(v));
	wine_vars(i, &dev, &v);		/* it does not: the device, as "default" was */
	c = var_of(&v, "ALSA_CARD");
	CHECK(c && !strcmp(c, "0"));
	c = var_of(&v, "WINEALSA_DEVICE");
	CHECK(c && !strcmp(c, "default"));
	CHECK(!var_of(&v, "ALSA_CONFIG_PATH"));		/* alsa-lib's own configuration */
	memset(&v, 0, sizeof(v));
	wine_vars(i, &odd, &v);
	c = var_of(&v, "ALSA_CARD");
	d = var_of(&v, "ALSA_PCM_DEVICE");
	CHECK(c && !strcmp(c, "2") && d && !strcmp(d, "3"));
	memset(&v, 0, sizeof(v));
	wine_vars(i, &none, &v);	/* no sound device: nothing of ALSA */
	CHECK(!var_of(&v, "ALSA_CARD") && !var_of(&v, "ALSA_PCM_DEVICE") && !var_of(&v, "ALSA_CONFIG_PATH"));
	CHECK(!var_of(&v, "WINEALSA_DEVICE"));
	CHECK(var_of(&v, "BARE_APP_WINE_PREFIX") != NULL);
	memset(&v, 0, sizeof(v));
	wine_vars(i, &bad, &v);		/* no ALSA node */
	CHECK(!var_of(&v, "ALSA_CARD") && !var_of(&v, "ALSA_PCM_DEVICE") && !var_of(&v, "WINEALSA_DEVICE"));
}

static void test_ini_layer(void)
{
	extern const struct game_def game_wine;
	char root[] = "/tmp/bare_app_test_layerXXXXXX", games_dir[256], recipes[256], run[256], want[1024];
	char eff[512], err[128];
	struct game_storage st;
	const char *t;
	int i;

	CHECK(mkdtemp(root) != NULL);
	snprintf(games_dir, sizeof(games_dir), "%s/games", root);
	snprintf(recipes, sizeof(recipes), "%s/games/recipes", root);
	snprintf(run, sizeof(run), "%s/run", root);
	lput(root, "games/pirates/wine.ini", layer_base);
	setenv("BARE_APP_WINE_GAMES", games_dir, 1);
	setenv("BARE_APP_RECIPES", recipes, 1);
	setenv("BARE_APP_RUN", run, 1);
	setenv("BARE_APP_WINE_PREFIX", "/data/wine/prefix", 1);

	/* no layer: nothing given to bare_app_wine, no effective file (a stale
	 * one goes), the game as its wine.ini says */
	lput(root, "run/ini/pirates.ini", "mode = 1x1\n");
	CHECK(game_entries(&game_wine, true) == 1);	/* recipes/ has no wine.ini: no game */
	i = wine_entry("pirates");
	CHECK(i == 0);
	CHECK(game_wine.layer(i, false, err, sizeof(err)) == INI_LAYER_NONE && !err[0]);
	CHECK(!wine_effective_ini(i, eff, sizeof(eff)));
	CHECK(!lexists(root, "run/ini/pirates.ini"));
	CHECK(!strcmp(game_title((struct game_ref){ &game_wine, i }), "Pirates"));
	wine_sound_vars(i);

	/* a scalar: replaced once, the rest as it was; the file starts with
	 * where it came from; bare_app_wine is given it */
	lput(root, "games/recipes/pirates/wine.ini", "; mine\nmode = 1024x768\n");
	CHECK(game_entries(&game_wine, true) == 1);
	CHECK(game_wine.layer(0, false, NULL, 0) == INI_LAYER_APPLIED);
	snprintf(want, sizeof(want), "%s/ini/pirates.ini", run);
	CHECK(wine_effective_ini(0, eff, sizeof(eff)) && !strcmp(eff, want));
	t = lget(root, "run/ini/pirates.ini");
	snprintf(want, sizeof(want), "; merged by bare_app from %s/pirates/wine.ini + %s/pirates/wine.ini\n",
		 games_dir, recipes);
	CHECK(!strncmp(t, want, strlen(want)));
	CHECK(count_of(t, "mode = ") == 1 && strstr(t, "\nmode = 1024x768\n"));
	CHECK(strstr(t, "\nmodes = 1280x960\n") && count_of(t, "\nreg = ") == 3 && strstr(t, "\nargs = \n"));
	CHECK(strstr(t, "\n[keys]\nstick = mouse\na = lbutton\nb = esc\n"));
	CHECK(strstr(t, "\n[labels.ru]\nb = назад\n"));

	/* a list: its first line in the layer drops the game's (3 -> 2) */
	lput(root, "games/recipes/pirates/wine.ini", "reg = HKCU\\B\\p=7\nmode = 640x480\nreg = HKCU\\B\\q=8\n");
	game_wine.layer(0, true, NULL, 0);		/* as "reload" */
	t = lget(root, "run/ini/pirates.ini");
	CHECK(count_of(t, "\nreg = ") == 2 && strstr(t, "\nreg = HKCU\\B\\p=7\nreg = HKCU\\B\\q=8\n"));
	CHECK(!strstr(t, "HKCU\\A") && strstr(t, "\nmode = 640x480\n"));
	/* "saves" too: the menu's storage follows */
	lput(root, "games/recipes/pirates/wine.ini", "saves = Saved Games/p1\nsaves = Saved Games/p2\n");
	CHECK(game_entries(&game_wine, true) == 1);
	CHECK(game_storage((struct game_ref){ &game_wine, 0 }, &st) && st.n_data == 3);
	CHECK(strstr(st.data[1], "/Saved Games/p1") && strstr(st.data[2], "/Saved Games/p2"));
	/* an empty list line: no lines of it at all */
	lput(root, "games/recipes/pirates/wine.ini", "reg =\n");
	game_wine.layer(0, true, NULL, 0);
	t = lget(root, "run/ini/pirates.ini");
	CHECK(!strstr(t, "reg") && strstr(t, "\nmode = 800x600\n"));

	/* [keys] by key, in any case: a replaced, b kept; "b =" drops it;
	 * sections and keys nobody here knows go through */
	lput(root, "games/recipes/pirates/wine.ini",
	     "[KEYS]\nA = pad_b\nx = enter\n[labels]\nb =\n[other]\nk = v\n");
	CHECK(game_entries(&game_wine, true) == 1);
	t = lget(root, "run/ini/pirates.ini");
	CHECK(strstr(t, "\n[keys]\nstick = mouse\na = pad_b\nb = esc\nx = enter\n"));
	CHECK(!strstr(t, "b = back") && strstr(t, "\n[other]\nk = v\n"));
	CHECK(!strcmp(game_control_label((struct game_ref){ &game_wine, 0 }, GP_B, NULL), "Esc"));
	lput(root, "games/recipes/pirates/wine.ini", "[keys]\nb =\n");
	game_wine.layer(0, true, NULL, 0);
	t = lget(root, "run/ini/pirates.ini");
	CHECK(strstr(t, "\n[keys]\nstick = mouse\na = lbutton\n\n[") && !strstr(t, "b = esc"));

	/* a layer of a game not on the card: nothing of it */
	lput(root, "games/recipes/ghost/wine.ini", "name = Ghost\nexe = g.exe\n");
	CHECK(game_entries(&game_wine, true) == 1 && wine_entry("ghost") < 0);
	CHECK(!lexists(root, "run/ini/ghost.ini"));

	/* a broken layer: said so, the game's wine.ini as it is */
	lput(root, "games/recipes/pirates/wine.ini", "name = Broken\n\x01\x02\x7f garbage\n");
	CHECK(game_entries(&game_wine, true) == 1);
	CHECK(game_wine.layer(0, false, err, sizeof(err)) == INI_LAYER_BROKEN && strstr(err, "line 2"));
	CHECK(!wine_effective_ini(0, eff, sizeof(eff)) && !lexists(root, "run/ini/pirates.ini"));
	CHECK(!strcmp(game_title((struct game_ref){ &game_wine, 0 }), "Pirates"));
	lput(root, "games/recipes/pirates/wine.ini", "mode = 1024x768\njust words\n");
	CHECK(game_entries(&game_wine, true) == 1 && game_wine.layer(0, false, NULL, 0) == INI_LAYER_BROKEN);

	/* a line of the game's wine.ini longer than the readers' buffer (1023
	 * bytes: read in pieces): the layer is not used, said so; the game's
	 * wine.ini as it is; fine again once the line is short */
	{
		static char longbase[sizeof(layer_base) + 1100];

		snprintf(longbase, sizeof(longbase), "%sargs = %01001d\n", layer_base, 7);
		lput(root, "games/pirates/wine.ini", longbase);
		lput(root, "games/recipes/pirates/wine.ini", "mode = 1024x768\n");
		CHECK(game_entries(&game_wine, true) == 1);
		CHECK(game_wine.layer(0, false, err, sizeof(err)) == INI_LAYER_BROKEN);
		CHECK(strstr(err, "line 18: longer than 1000 bytes") != NULL);
		CHECK(!wine_effective_ini(0, eff, sizeof(eff)) && !lexists(root, "run/ini/pirates.ini"));
		/* exactly 1000 bytes: taken */
		snprintf(longbase, sizeof(longbase), "%sargs = %0993d\n", layer_base, 7);
		lput(root, "games/pirates/wine.ini", longbase);
		CHECK(game_entries(&game_wine, true) == 1 && game_wine.layer(0, false, NULL, 0) == INI_LAYER_APPLIED);
		lput(root, "games/pirates/wine.ini", layer_base);
	}

	/* the layer changed: "reload" (layer(again)) writes it anew; games.json says so */
	lput(root, "games/recipes/pirates/wine.ini", "name = Pirates!\n");
	CHECK(game_wine.layer(0, true, NULL, 0) == INI_LAYER_APPLIED);
	CHECK(strstr(lget(root, "run/ini/pirates.ini"), "\nname = Pirates!\n"));
	games_publish((struct game_ref){ 0 }, 0);
	t = lget(root, "run/games.json");
	CHECK(strstr(t, "\"folder\": \"pirates\"") && strstr(t, "\"kind\": \"wine\"") &&
	      strstr(t, "\"has_layer\": true") && strstr(t, "\"running\": null"));
	snprintf(want, sizeof(want), "\"storage\": [\"/data/wine/games/pirates\"");
	CHECK(strstr(t, want) != NULL);
	games_publish((struct game_ref){ &game_wine, 0 }, 4242);
	CHECK(strstr(lget(root, "run/games.json"), "\"running\": {\"folder\": \"pirates\", \"key\": \"") &&
	      strstr(lget(root, "run/games.json"), "\"pid\": 4242}"));
	/* its name from the layer once scanned */
	CHECK(game_entries(&game_wine, true) == 1);
	CHECK(!strcmp(game_title((struct game_ref){ &game_wine, 0 }), "Pirates!"));

	/* the game installed again (its directory new): the layer stays */
	lrm(games_dir);	/* not the recipes': they are inside, made again below */
	lput(root, "games/pirates/wine.ini", layer_base);
	CHECK(game_entries(&game_wine, true) == 0 || wine_entry("pirates") == 0);
	lput(root, "games/recipes/pirates/wine.ini", "mode = 1024x768\n");
	CHECK(game_entries(&game_wine, true) == 1 && game_wine.layer(0, false, NULL, 0) == INI_LAYER_APPLIED);
	lput(root, "games/pirates/wine.ini", "name = Pirates\nexe = Pirates!.exe\nmode = 800x600\n");
	CHECK(game_entries(&game_wine, true) == 1);
	CHECK(strstr(lget(root, "run/ini/pirates.ini"), "\nmode = 1024x768\n") &&
	      lexists(root, "games/recipes/pirates/wine.ini"));

	/* no run directory: no layer at all (bare_app_wine could not be given it) */
	unsetenv("BARE_APP_RUN");
	CHECK(game_entries(&game_wine, true) == 1 && game_wine.layer(0, false, NULL, 0) == INI_LAYER_NONE);

	unsetenv("BARE_APP_RECIPES");
	unsetenv("BARE_APP_WINE_PREFIX");
	unsetenv("BARE_APP_WINE_GAMES");
	lrm(root);
	game_entries(&game_wine, true);
}
#endif

#ifdef CONFIG_GAMES
/* ---- ctl_web: the PIN of the device in a browser over Wi-Fi ---------------- */

static bool pin_file(const char *path, char *pin)
{
	char buf[16] = "";
	FILE *f = fopen(path, "r");
	size_t n;

	if (!f)
		return false;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	if (n != 7 || buf[6] != '\n' || strspn(buf, "0123456789") != 6)
		return false;
	memcpy(pin, buf, 6);
	pin[6] = '\0';
	return true;
}

static void web_act(int arg, struct gui_ctx *snap)
{
	struct gui_action a = { .type = ACT_WEB, .arg = arg };

	ctl_web.on_action(&a);
	ctx_snapshot(snap);
}

static void test_ctl_web(void)
{
	char root[] = "/tmp/bare_app_web_XXXXXX", path[300], other[300], pin[8], pin2[8], tmp[320];
	struct control_env env = { 0 };
	struct gui_ctx snap;
	struct stat st;
	bool changed = false;
	FILE *f;

	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(path, sizeof(path), "%s/bare-web.pin", root);
	snprintf(other, sizeof(other), "%s/other", root);
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	CHECK(ctx_init() == 0);
	/* none on the platform: nothing offered, nothing written */
	unsetenv("BARE_APP_WEB_PIN");
	ctl_web.init(&env);
	ctx_snapshot(&snap);
	CHECK(!snap.web.available);
	web_act(0, &snap);
	CHECK(access(path, F_OK) != 0);

	setenv("BARE_APP_WEB_PIN", path, 1);
	ctl_web.init(&env);
	ctx_snapshot(&snap);
	CHECK(snap.web.available);
	/* the first open: one made, 0600, shown */
	web_act(0, &snap);
	CHECK(pin_file(path, pin));
	CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
	CHECK(!strcmp(snap.web.pin, pin) && !snap.web.failed);
	CHECK(access(tmp, F_OK) != 0);
	/* opened again: the same one */
	web_act(0, &snap);
	CHECK(pin_file(path, pin2) && !strcmp(pin, pin2) && !strcmp(snap.web.pin, pin));
	/* a new one (another, in a million: tried three times) */
	for (int i = 0; i < 3 && !changed; i++) {
		web_act(1, &snap);
		changed = pin_file(path, pin2) && strcmp(pin, pin2) && !strcmp(snap.web.pin, pin2);
	}
	CHECK(changed);
	CHECK(snap.web.made_ok && !snap.web.why[0]);
	CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
	/* not a PIN there: a new one; one with its newline only kept */
	for (int k = 0; k < 4; k++) {
		static const char *const bad[] = { "12345\n", "1234567\n", "abcdef\n", "12 456\n" };

		if ((f = fopen(path, "w"))) {
			fputs(bad[k], f);
			fclose(f);
		}
		web_act(0, &snap);
		CHECK(pin_file(path, pin2) && !strcmp(snap.web.pin, pin2));
	}
	if ((f = fopen(path, "w"))) {
		fputs("042001\r\n", f);
		fclose(f);
	}
	web_act(0, &snap);
	CHECK(!strcmp(snap.web.pin, "042001"));
	/* a link there: replaced by a file of its own, what it pointed at untouched */
	unlink(path);
	if ((f = fopen(other, "w"))) {
		fputs("111111\n", f);
		fclose(f);
	}
	CHECK(symlink(other, path) == 0);
	web_act(0, &snap);
	CHECK(lstat(path, &st) == 0 && S_ISREG(st.st_mode));
	CHECK(pin_file(other, pin2) && !strcmp(pin2, "111111"));
	CHECK(strcmp(snap.web.pin, "111111") && strlen(snap.web.pin) == 6);
	/* cannot be written: failed, no PIN shown */
	snprintf(path, sizeof(path), "%s/none/bare-web.pin", root);
	setenv("BARE_APP_WEB_PIN", path, 1);
	ctl_web.init(&env);
	web_act(0, &snap);
	CHECK(snap.web.failed && !snap.web.pin[0]);
	{
		unsigned made = snap.web.made;

		web_act(1, &snap);
		CHECK(snap.web.failed && !snap.web.pin[0]);
		CHECK(snap.web.made == made + 1 && !snap.web.made_ok && !strcmp(snap.web.why, strerror(ENOENT)));
	}
	unsetenv("BARE_APP_WEB_PIN");
	snprintf(path, sizeof(path), "%s/bare-web.pin", root);
	unlink(path);
	unlink(other);
	rmdir(root);
}

/* ---- ctl_web: the server kept on or off ------------------------------------ */

static void test_web_rule(void)
{
	struct web_rule w;
	const int64_t D = WEB_STOP_DELAY_MS, R = WEB_RETRY_MS;

	/* always: started when not running; a start that did not hold, again
	 * only after WEB_RETRY_MS; never stopped */
	web_rule_init(&w);
	CHECK(web_rule_step(&w, WEB_MODE_ALWAYS, false, false, false, 1000) == WEB_STEP_START);
	CHECK(web_rule_step(&w, WEB_MODE_ALWAYS, false, false, false, 1000 + R - 1) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_ALWAYS, false, false, false, 1000 + R) == WEB_STEP_START);
	CHECK(web_rule_step(&w, WEB_MODE_ALWAYS, false, true, false, 50000) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_ALWAYS, true, true, true, 60000) == WEB_STEP_NONE);
	/* off: stopped at once, not while busy, nothing when not running */
	web_rule_init(&w);
	CHECK(web_rule_step(&w, WEB_MODE_OFF, true, true, true, 1000) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_OFF, true, true, false, 1001) == WEB_STEP_STOP);
	CHECK(web_rule_step(&w, WEB_MODE_OFF, true, false, false, 1002) == WEB_STEP_NONE);
	/* auto: started with a reason, kept while it lasts */
	web_rule_init(&w);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, false, false, 1000) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, true, false, false, 2000) == WEB_STEP_START);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, true, true, false, 4000) == WEB_STEP_NONE);
	/* the reason gone: stopped after WEB_STOP_DELAY_MS, not before */
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, 10000) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, 10000 + D - 1) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, 10000 + D) == WEB_STEP_STOP);
	/* a cable plugged out and in within the delay: kept; out again: the delay anew */
	web_rule_init(&w);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, 0) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, true, true, false, D - 2000) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, D - 1000) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, D + 1000) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, 2 * D - 1000) == WEB_STEP_STOP);
	/* busy when it is due: kept until the job ends */
	web_rule_init(&w);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, true, 0) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, true, D + 5000) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, D + 7000) == WEB_STEP_STOP);
	/* the mode changed to auto without a reason: stopped at once, no delay */
	web_rule_init(&w);
	CHECK(web_rule_step(&w, WEB_MODE_ALWAYS, false, true, false, 0) == WEB_STEP_NONE);
	web_rule_changed(&w);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, 100) == WEB_STEP_STOP);
	/* ...but only that step: the next loss of the reason waits again */
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, true, false, false, 200) == WEB_STEP_START);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, 300) == WEB_STEP_NONE);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, false, true, false, 300 + D) == WEB_STEP_STOP);
	/* a changed mode starts again at once (no retry pause of the old one) */
	web_rule_init(&w);
	CHECK(web_rule_step(&w, WEB_MODE_ALWAYS, false, false, false, 1000) == WEB_STEP_START);
	web_rule_changed(&w);
	CHECK(web_rule_step(&w, WEB_MODE_AUTO, true, false, false, 1500) == WEB_STEP_START);
	/* off and on again: the start is not held back by the one before */
	web_rule_init(&w);
	CHECK(web_rule_step(&w, WEB_MODE_ALWAYS, false, false, false, 0) == WEB_STEP_START);
	CHECK(web_rule_step(&w, WEB_MODE_OFF, false, true, false, 100) == WEB_STEP_STOP);
	CHECK(web_rule_step(&w, WEB_MODE_ALWAYS, false, false, false, 200) == WEB_STEP_START);
}

/* the real ctl_web with a script and a server of the test's (its places all named) */
struct web_run {
	struct mainloop *ml;
	char root[64], calls[128], pid[128], udc[128], mode[128], card[128];
	int phase, ticks;
	int64_t at;		/* when the phase began */
	unsigned ups, stops;	/* calls seen when the phase began */
	struct gui_ctx snap;
	bool ok;
};

static unsigned web_calls(struct web_run *w, const char *verb)
{
	char line[64];
	unsigned n = 0;
	FILE *f = fopen(w->calls, "r");

	while (f && fgets(line, sizeof(line), f))
		n += !strncmp(line, verb, strlen(verb)) && line[strlen(verb)] == '\n';
	if (f)
		fclose(f);
	return n;
}

static void web_file(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static bool web_file_is(const char *path, const char *text)
{
	char buf[64] = "";
	FILE *f = fopen(path, "r");

	if (!f)
		return false;
	if (!fgets(buf, sizeof(buf), f))
		buf[0] = '\0';
	fclose(f);
	return !strcmp(buf, text);
}

static void web_mode(enum web_mode m)
{
	struct gui_action a = { .type = ACT_SET_WEB_MODE, .arg = m };

	ctl_web.on_action(&a);
}

static void web_next(struct web_run *w)
{
	w->phase++;
	w->at = (int64_t)now_ms();
	w->ups = web_calls(w, "up");
	w->stops = web_calls(w, "stop");
}

static void web_step_test(void *ud)
{
	struct web_run *w = ud;
	int64_t t = (int64_t)now_ms() - w->at;
	char path[400];

	ctx_snapshot(&w->snap);
	if (++w->ticks > 600) {		/* 60 s */
		CHECK(!"ctl_web: a phase never ended");
		fprintf(stderr, "web phase %d\n", w->phase);
		mainloop_quit(w->ml);
		return;
	}
	switch (w->phase) {
	case 0:	/* auto (unset), a computer on the cable: started at once */
		if (!w->snap.web.running)
			return;
		CHECK(web_calls(w, "up") == 1 && t < 1500);
		CHECK(web_file_is(w->mode, "auto\n"));
		web_next(w);
		web_mode(WEB_MODE_OFF);	/* off: stopped at once */
		return;
	case 1:
		if (w->snap.web.running)
			return;
		CHECK(web_calls(w, "stop") == w->stops + 1 && t < 1500);
		CHECK(web_file_is(w->mode, "off\n") && config_get("web") && !strcmp(config_get("web"), "off"));
		CHECK(w->snap.web.mode == WEB_MODE_OFF);
		web_next(w);
		web_mode(WEB_MODE_ALWAYS);
		return;
	case 2:
		if (!w->snap.web.running)
			return;
		CHECK(web_calls(w, "up") == w->ups + 1 && t < 1500);
		CHECK(web_file_is(w->mode, "always\n"));
		/* writing on the card (card-rw's writer): off waits for it */
		{
			char pid[32] = "";
			FILE *f = fopen(w->pid, "r");

			if (f) {
				if (!fgets(pid, sizeof(pid), f))
					pid[0] = '\0';
				fclose(f);
			}
			pid[strcspn(pid, "\n")] = '\0';
			snprintf(path, sizeof(path), "%s/%s", w->card, pid);
			web_file(path, "1 2 1\n");
		}
		web_next(w);
		web_mode(WEB_MODE_OFF);
		return;
	case 3:
		if (t < 4500)
			return;
		CHECK(w->snap.web.running && web_calls(w, "stop") == w->stops);
		/* a child process of it there too (a job): then the card's writer gone */
		snprintf(path, sizeof(path), "%s/child", w->root);
		web_file(path, "");
		w->phase = 29;	/* web_next(): phase 30 */
		web_next(w);
		return;
	case 30:
		if (t < 500)	/* the child started */
			return;
		{
			DIR *d = opendir(w->card);
			struct dirent *e;

			while (d && (e = readdir(d)))
				if (e->d_name[0] != '.') {
					snprintf(path, sizeof(path), "%s/%s", w->card, e->d_name);
					unlink(path);
				}
			if (d)
				closedir(d);
		}
		web_next(w);
		return;
	case 31:
		if (t < 4500)
			return;
		CHECK(w->snap.web.running && web_calls(w, "stop") == w->stops);
		snprintf(path, sizeof(path), "%s/child", w->root);
		unlink(path);
		w->phase = 3;	/* web_next(): phase 4 */
		web_next(w);
		return;
	case 4:	/* the job gone: stopped by the next tick */
		if (w->snap.web.running)
			return;
		CHECK(web_calls(w, "stop") == w->stops + 1 && t < 3000);
		web_file(w->udc, "not attached\n");
		web_next(w);
		web_mode(WEB_MODE_AUTO);	/* auto without a reason: not started */
		return;
	case 5:
		if (t < 4500)
			return;
		CHECK(!w->snap.web.running && web_calls(w, "up") == w->ups);
		CHECK(w->snap.web.mode == WEB_MODE_AUTO && web_file_is(w->mode, "auto\n"));
		web_file(w->udc, "configured\n");	/* the computer plugged in */
		web_next(w);
		return;
	case 6:
		if (!w->snap.web.running)
			return;
		CHECK(web_calls(w, "up") == w->ups + 1 && t < 2500);
		web_file(w->udc, "not attached\n");	/* plugged out: stopped after the delay */
		web_next(w);
		return;
	case 7:
		if (w->snap.web.running) {
			CHECK(t < WEB_STOP_DELAY_MS + 4500);
			if (t >= WEB_STOP_DELAY_MS + 4500)
				web_next(w);
			return;
		}
		CHECK(t >= WEB_STOP_DELAY_MS - 100 && web_calls(w, "stop") == w->stops + 1);
		web_next(w);
		web_mode(WEB_MODE_ALWAYS);
		return;
	case 8:
		if (!w->snap.web.running)
			return;
		/* a slow "stop" (3 s): the ticks meanwhile see it running and not
		 * wanted, yet start no second script */
		snprintf(path, sizeof(path), "%s/slow", w->root);
		web_file(path, "");
		web_next(w);
		web_mode(WEB_MODE_OFF);
		return;
	case 9:
		if (t < 2900) {	/* the script writes its call as it starts: not yet, or once */
			CHECK(web_calls(w, "stop") <= w->stops + 1);
			return;
		}
		if (w->snap.web.running)
			return;
		CHECK(web_calls(w, "stop") == w->stops + 1 && t < 7000);
		snprintf(path, sizeof(path), "%s/slow", w->root);
		unlink(path);
		w->ok = true;
		mainloop_quit(w->ml);
		return;
	default:
		mainloop_quit(w->ml);
	}
}

static void test_ctl_web_service(void)
{
	static struct web_run w;
	char script[160], udcdir[128], pidfile[128];
	struct control_env env = { 0 };
	struct ml_timer *t;
	FILE *f;

	memset(&w, 0, sizeof(w));
	snprintf(w.root, sizeof(w.root), "/tmp/bare_app_websvc_XXXXXX");
	if (!mkdtemp(w.root)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(w.calls, sizeof(w.calls), "%s/calls", w.root);
	snprintf(pidfile, sizeof(pidfile), "%s/bare-web.pid", w.root);
	snprintf(w.pid, sizeof(w.pid), "%s", pidfile);
	snprintf(udcdir, sizeof(udcdir), "%s/udc", w.root);
	snprintf(w.udc, sizeof(w.udc), "%s/udc/fe800000.usb/state", w.root);
	snprintf(w.mode, sizeof(w.mode), "%s/bare-web.mode", w.root);
	snprintf(w.card, sizeof(w.card), "%s/card-rw", w.root);
	snprintf(script, sizeof(script), "%s/S43web", w.root);
	mkdir(udcdir, 0755);
	{
		char d[160];

		snprintf(d, sizeof(d), "%s/udc/fe800000.usb", w.root);
		mkdir(d, 0755);
	}
	mkdir(w.card, 0755);
	web_file(w.udc, "configured\n");
	/* the script: "up" a server whose command line says bare-web (no child of its own), "stop" */
	if ((f = fopen(script, "w"))) {
		/* the server: a child process of its own while D/child is there (a job) */
		fprintf(f, "#!/bin/sh\nD=%s\necho \"$1\" >> $D/calls\n"
			"SERVER='import os, subprocess, sys, time\n"
			"d, c, end = sys.argv[1], None, time.time() + 120\n"
			"while time.time() < end:\n"
			"    want = os.path.exists(d + \"/child\")\n"
			"    if want and not c: c = subprocess.Popen([\"sleep\", \"100\"])\n"
			"    if c and not want: c.kill(); c.wait(); c = None\n"
			"    time.sleep(0.05)\n'\n"
			"case $1 in\n"
			"up) python3 -c \"$SERVER\" $D bare-web </dev/null >/dev/null 2>&1 &\n"
			"    echo $! > $D/bare-web.pid ;;\n"
			"stop) [ -e $D/slow ] && sleep 3\n"
			"    kill $(cat $D/bare-web.pid) 2>/dev/null; rm -f $D/bare-web.pid ;;\nesac\n", w.root);
		fclose(f);
	}
	chmod(script, 0755);

	CHECK(ctx_init() == 0);
	config_unset("web");
	/* not every place named: no server kept, no setting */
	setenv("BARE_APP_WEB_SERVICE", script, 1);
	setenv("BARE_APP_WEB_PIDFILE", pidfile, 1);
	ctl_web.init(&env);
	ctx_snapshot(&w.snap);
	CHECK(!w.snap.web.service && access(w.calls, F_OK) != 0 && access(w.mode, F_OK) != 0);
	setenv("BARE_APP_WEB_MODE_FILE", w.mode, 1);
	setenv("BARE_APP_WEB_UDC", udcdir, 1);
	setenv("BARE_APP_WEB_CARD_RW", w.card, 1);
	setenv("BARE_APP_WEB_WIFI", "nosuchif", 1);

	/* a pid file of a process alive that is not bare-web (a pid taken again
	 * after a crash): not running, so started */
	{
		char me[32];

		snprintf(me, sizeof(me), "%d\n", (int)getpid());
		web_file(pidfile, me);
	}
	w.ml = mainloop_new("web");
	env.ml = w.ml;
	w.at = (int64_t)now_ms();
	ctl_web.init(&env);
	ctx_snapshot(&w.snap);
	CHECK(w.snap.web.service && w.snap.web.mode == WEB_MODE_AUTO);
	t = mainloop_add_timer(w.ml, 100, 100, web_step_test, &w);
	mainloop_run(w.ml);
	mainloop_timer_cancel(w.ml, t);
	ctl_web.deinit();
	mainloop_free(w.ml);
	CHECK(w.ok);

	/* what is left: the server killed, the places removed */
	{
		char pid[32] = "";

		if ((f = fopen(pidfile, "r"))) {
			if (fgets(pid, sizeof(pid), f) && atoi(pid) > 0)
				kill(atoi(pid), SIGTERM);
			fclose(f);
		}
	}
	unsetenv("BARE_APP_WEB_SERVICE");
	unsetenv("BARE_APP_WEB_PIDFILE");
	unsetenv("BARE_APP_WEB_MODE_FILE");
	unsetenv("BARE_APP_WEB_UDC");
	unsetenv("BARE_APP_WEB_CARD_RW");
	unsetenv("BARE_APP_WEB_WIFI");
	config_unset("web");
	unlink(w.udc);
	{
		char d[160];

		snprintf(d, sizeof(d), "%s/udc/fe800000.usb", w.root);
		rmdir(d);
	}
	rmdir(udcdir);
	rmdir(w.card);
	unlink(w.calls);
	unlink(pidfile);
	unlink(w.mode);
	unlink(script);
	rmdir(w.root);
}

/* bare-web's mark of a game it deletes: bare_app does not start that game */
static void test_game_deleting(void)
{
	char root[] = "/tmp/bare_app_deleting_XXXXXX", dir[300], mark[340], text[32];
	pid_t dead;
	FILE *f;

	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	setenv("BARE_APP_RUN", root, 1);
	snprintf(dir, sizeof(dir), "%s/deleting", root);
	snprintf(mark, sizeof(mark), "%s/pirates", dir);
	CHECK(!game_deleting("pirates"));		/* no mark */
	mkdir(dir, 0755);
	snprintf(text, sizeof(text), "%d\n", (int)getpid());
	if ((f = fopen(mark, "w"))) {
		fputs(text, f);
		fclose(f);
	}
	CHECK(game_deleting("pirates"));		/* its pid alive */
	CHECK(!game_deleting("worms"));		/* another game's */
	CHECK(!game_deleting("../deleting/pirates") && !game_deleting(""));
	dead = fork();
	if (dead == 0)
		_exit(0);
	waitpid(dead, NULL, 0);
	if ((f = fopen(mark, "w"))) {		/* left by a server killed meanwhile */
		fprintf(f, "%d\n", (int)dead);
		fclose(f);
	}
	CHECK(!game_deleting("pirates"));
	if ((f = fopen(mark, "w")))		/* empty, not a pid */
		fclose(f);
	CHECK(!game_deleting("pirates"));
	unsetenv("BARE_APP_RUN");
	unlink(mark);
	rmdir(dir);
	rmdir(root);
}

#ifdef CONFIG_SCREEN_FILES
/* ctl_files: a game's folder deleted under game-install's lock */
static struct gui_ctx lock_snap;
static char lock_path[300];
static int lock_after;		/* held when the job had ended: 1, free 0 */

static int lock_held(const char *path);

static void lock_tick(void *ud)
{
	struct mainloop *ml = ud;

	ctx_snapshot(&lock_snap);
	if (lock_snap.files.progress.state != FILES_RUNNING) {
		lock_after = lock_held(lock_path);
		mainloop_quit(ml);
	}
}

static int lock_held(const char *path)
{
	int fd = open(path, O_RDWR | O_CREAT, 0644);
	int r;

	if (fd < 0)
		return -1;
	r = flock(fd, LOCK_EX | LOCK_NB) < 0;
	close(fd);
	return r;
}

static void lock_job(struct mainloop **ml, const char *src, bool install_lock)
{
	const char *paths[] = { src };
	struct files_job *j = files_job_new(FILES_DELETE, paths, 1, NULL, 0);
	struct gui_action a = { .type = ACT_FILES };
	struct ml_timer *t;

	j->install_lock = install_lock;
	a.data = j;
	ctl_files.on_action(&a);
	free(j);
	t = mainloop_add_timer(*ml, 20, 20, lock_tick, *ml);
	mainloop_run(*ml);
	mainloop_timer_cancel(*ml, t);
	/* a loop once quit stays so: a new one for the next job */
	ctl_files.deinit();
	bus_deinit();
	mainloop_free(*ml);
	*ml = mainloop_new("files");
	bus_init(*ml);
}

static void test_ctl_files_lock(void)
{
	char root[] = "/tmp/bare_app_filelock_XXXXXX", game[300], file[340], lockp[300];
	struct platform pf = { 0 };
	struct control_env env = { 0 };
	struct mainloop *ml = mainloop_new("files");
	unsigned job;
	int fd;
	FILE *f;

	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(game, sizeof(game), "%s/game", root);
	snprintf(file, sizeof(file), "%s/wine.ini", game);
	snprintf(lockp, sizeof(lockp), "%s/game-install.lock", root);
	snprintf(lock_path, sizeof(lock_path), "%s", lockp);
	mkdir(game, 0755);
	if ((f = fopen(file, "w"))) {
		fputs("name = x\n", f);
		fclose(f);
	}
	setenv("BARE_APP_INSTALL_LOCK", lockp, 1);
	CHECK(ctx_init() == 0);
	bus_init(ml);
	env.ml = ml;
	env.pf = &pf;
	ctl_files.init(&env);
	/* held (an install, the site's delete): refused at once, nothing deleted */
	fd = open(lockp, O_RDWR | O_CREAT, 0644);
	CHECK(fd >= 0 && flock(fd, LOCK_EX) == 0);
	ctx_snapshot(&lock_snap);
	job = lock_snap.files.job;
	lock_job(&ml, game, true);
	ctl_files.init(&env);
	CHECK(lock_snap.files.job == job + 1 && lock_snap.files.progress.state == FILES_FAILED &&
	      lock_snap.files.progress.err == EBUSY && lock_snap.files.progress.files_done == 0);
	CHECK(access(file, F_OK) == 0);
	/* a job that does not ask for it runs whoever holds it */
	{
		char other[320];

		snprintf(other, sizeof(other), "%s/other", root);
		if ((f = fopen(other, "w")))
			fclose(f);
		lock_job(&ml, other, false);
		ctl_files.init(&env);
		CHECK(lock_snap.files.progress.state == FILES_DONE && access(other, F_OK) != 0);
	}
	close(fd);
	/* free: deleted, the lock let go after */
	lock_job(&ml, game, true);
	CHECK(lock_snap.files.progress.state == FILES_DONE && access(game, F_OK) != 0);
	CHECK(lock_after == 0);		/* let go at the job's end */
	bus_deinit();
	mainloop_free(ml);
	unsetenv("BARE_APP_INSTALL_LOCK");
	unlink(lockp);
	rmdir(root);
}
#endif

/* ---- ctl_backup: a game's copies, one restored ---------------------------- */

struct saves_loop {
	struct mainloop *ml;
	unsigned seq;
	int ticks;
};

static struct gui_ctx saves_snap;	/* ctx_snapshot() copies only when something changed */

static void saves_tick(void *ud)
{
	struct saves_loop *w = ud;

	ctx_snapshot(&saves_snap);
	if (saves_snap.saves.seq >= w->seq || ++w->ticks > 200)
		mainloop_quit(w->ml);
}

/* the action, then a control loop (a new one: a loop once quit stays so)
 * until the command ends (10 s at most) */
static void saves_run(struct control_env *env, struct gui_action *a, struct gui_ctx *snap)
{
	struct saves_loop w = { mainloop_new("saves"), 0, 0 };
	struct ml_timer *t;

	env->ml = w.ml;
	ctl_backup.init(env);
	ctx_snapshot(&saves_snap);
	w.seq = saves_snap.saves.seq + 1;
	ctl_backup.on_action(a);
	t = mainloop_add_timer(w.ml, 50, 50, saves_tick, &w);
	mainloop_run(w.ml);
	mainloop_timer_cancel(w.ml, t);
	mainloop_free(w.ml);
	env->ml = NULL;
	ctx_snapshot(&saves_snap);
	*snap = saves_snap;
	CHECK(snap->saves.seq == w.seq);
}

/* saves_wait_step(): each request's one answer, in the ctx a screen sees */
static void saves_set(struct gui_ctx *c, enum saves_state st, bool restore, const char *folder, unsigned seq)
{
	c->saves.state = st;
	c->saves.restore = restore;
	snprintf(c->saves.folder, sizeof(c->saves.folder), "%s", folder);
	c->saves.seq = seq;
}

static void saves_busy(struct gui_ctx *c, const char *folder)
{
	snprintf(c->saves.busy_folder, sizeof(c->saves.busy_folder), "%s", folder);
	c->saves.busy_seq++;
}

static void test_saves_wait(void)
{
	static struct gui_ctx c;
	struct saves_wait w;

	for (int coalesced = 0; coalesced < 2; coalesced++) {
		/* B's copies asked for while A's restore runs: refused, waits, asked again */
		memset(&c, 0, sizeof(c));
		saves_set(&c, SAVES_RESTORING, true, "a", 5);
		saves_wait_begin(&w, &c, SAVES_LISTING);
		CHECK(saves_wait_step(&w, &c, "b") == SAVES_STEP_WAIT);
		saves_busy(&c, "b");
		if (!coalesced)
			CHECK(saves_wait_step(&w, &c, "b") == SAVES_STEP_OTHER);
		saves_set(&c, SAVES_RESTORED, true, "a", 6);
		CHECK(saves_wait_step(&w, &c, "b") == SAVES_STEP_ASK);
		/* asked again: A's ends are not its; its own is */
		saves_wait_begin(&w, &c, SAVES_LISTING);
		saves_set(&c, SAVES_LISTING, false, "b", 6);
		CHECK(saves_wait_step(&w, &c, "b") == SAVES_STEP_WAIT);
		saves_set(&c, SAVES_LISTED, false, "b", 7);
		CHECK(saves_wait_step(&w, &c, "b") == SAVES_STEP_DONE && w.want == SAVES_IDLE);

		/* A's copies asked for while A's restore runs: the restore's end answers */
		memset(&c, 0, sizeof(c));
		saves_set(&c, SAVES_RESTORING, true, "a", 5);
		saves_wait_begin(&w, &c, SAVES_LISTING);
		saves_busy(&c, "a");
		if (!coalesced) {
			CHECK(saves_wait_step(&w, &c, "a") == SAVES_STEP_WAIT);
			CHECK(w.want == SAVES_RESTORING);
		}
		saves_set(&c, SAVES_RESTORED, true, "a", 6);
		CHECK(saves_wait_step(&w, &c, "a") == SAVES_STEP_DONE);
	}
	/* the screen opened while A's restore runs: its end */
	memset(&c, 0, sizeof(c));
	saves_set(&c, SAVES_RESTORING, true, "a", 3);
	saves_wait_begin(&w, &c, c.saves.state);
	CHECK(saves_wait_step(&w, &c, "a") == SAVES_STEP_WAIT);
	saves_set(&c, SAVES_FAILED, true, "a", 4);
	CHECK(saves_wait_step(&w, &c, "a") == SAVES_STEP_DONE);
	/* a stale ctx: A's restore had ended (seq 4) when A's copies were asked
	 * for at seq 3: that end is not the copies' */
	saves_set(&c, SAVES_IDLE, false, "", 3);
	saves_wait_begin(&w, &c, SAVES_LISTING);
	saves_set(&c, SAVES_RESTORED, true, "a", 4);
	CHECK(saves_wait_step(&w, &c, "a") == SAVES_STEP_WAIT);
	saves_set(&c, SAVES_LISTED, false, "a", 5);
	CHECK(saves_wait_step(&w, &c, "a") == SAVES_STEP_DONE);
	/* another game's refusal is not this one's */
	memset(&c, 0, sizeof(c));
	saves_wait_begin(&w, &c, SAVES_LISTING);
	saves_busy(&c, "x");
	saves_set(&c, SAVES_LISTING, false, "a", 0);
	CHECK(saves_wait_step(&w, &c, "a") == SAVES_STEP_WAIT);
	/* nothing asked: nothing */
	w.want = SAVES_IDLE;
	saves_set(&c, SAVES_LISTED, false, "a", 9);
	CHECK(saves_wait_step(&w, &c, "a") == SAVES_STEP_WAIT);
}

static void test_ctl_saves(void)
{
	char root[] = "/tmp/bare_app_saves_XXXXXX", cmd[300], calls[300], line[400];
	struct control_env env = { 0 };
	struct gui_ctx snap;
	struct gui_action a;
	struct saves_restore *r;
	FILE *f;

	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(cmd, sizeof(cmd), "%s/bare-backup", root);
	snprintf(calls, sizeof(calls), "%s/calls", root);
	/* bare-backup of the test: "copies pirates" three (and a line not of
	 * the form), any other game none; "restore": a copy named "running"
	 * refused as bare-backup does (3, its reason on stderr) */
	if ((f = fopen(cmd, "w"))) {
		fprintf(f, "#!/bin/sh\necho \"$*\" >> %s\n"
			"case \"$1 $2\" in\n"
			"'copies pirates') printf 'data\\t/d/backups/saves-pirates-2026-11-25_09-00-00.zip\\t300\\t"
			"2026-11-25_09-00-00\\t-\\n'\n"
			"  printf 'card\\t/g/backups/saves-pirates-2026-11-24_08-00-00-auto.zip\\t7000\\t"
			"2026-11-24_08-00-00\\tauto\\n'\n"
			"  printf 'junk line\\n'\n"
			"  printf 'card\\t/g/backups/saves-pirates-2026-11-20_10-00-00.zip\\t5\\t2026-11-20_10-00-00\\t-\\n' ;;\n"
			"'copies broken') echo 'Каталог копий не читается' >&2; exit 2 ;;\n"
			"copies*) ;;\n"
			"restore*slow*) sleep 1; echo '{}' ;;\n"
			"restore*running*) echo 'Игра pirates сейчас запущена: закройте её и повторите.' >&2; exit 3 ;;\n"
			"restore*) echo '{\"restored\": [\"pirates\"]}' ;;\n"
			"esac\n", calls);
		fclose(f);
	}
	chmod(cmd, 0755);
	setenv("BARE_APP_BACKUP", cmd, 1);
	CHECK(ctx_init() == 0);
	ctl_backup.init(&env);
	ctx_snapshot(&saves_snap);
	CHECK(saves_snap.saves.available);

	a = (struct gui_action){ .type = ACT_SAVES_LIST, .data = strdup("pirates") };
	saves_run(&env, &a, &snap);
	free(a.data);
	CHECK(snap.saves.state == SAVES_LISTED && !strcmp(snap.saves.folder, "pirates"));
	CHECK(snap.saves.n == 3);
	CHECK(!strcmp(snap.saves.copies[0].path, "/d/backups/saves-pirates-2026-11-25_09-00-00.zip"));
	CHECK(!snap.saves.copies[0].card && !snap.saves.copies[0].automatic && snap.saves.copies[0].size == 300);
	CHECK(snap.saves.copies[1].card && snap.saves.copies[1].automatic && snap.saves.copies[1].size == 7000);
	CHECK(!strcmp(snap.saves.copies[1].date, "2026-11-24_08-00-00"));
	CHECK(!strcmp(snap.saves.copies[2].date, "2026-11-20_10-00-00"));
	/* another game: none */
	a = (struct gui_action){ .type = ACT_SAVES_LIST, .data = strdup("worms") };
	saves_run(&env, &a, &snap);
	free(a.data);
	CHECK(snap.saves.state == SAVES_LISTED && snap.saves.n == 0 && !strcmp(snap.saves.folder, "worms"));

	r = calloc(1, sizeof(*r));
	snprintf(r->folder, sizeof(r->folder), "pirates");
	snprintf(r->path, sizeof(r->path), "/d/backups/saves-pirates-2026-11-25_09-00-00.zip");
	a = (struct gui_action){ .type = ACT_SAVES_RESTORE, .data = r };
	saves_run(&env, &a, &snap);
	CHECK(snap.saves.state == SAVES_RESTORED);
	snprintf(r->path, sizeof(r->path), "/d/backups/running.zip");
	saves_run(&env, &a, &snap);
	CHECK(snap.saves.state == SAVES_FAILED);
	CHECK(!strcmp(snap.saves.result, "Игра pirates сейчас запущена: закройте её и повторите."));
	CHECK(snap.saves.restore);
	/* the copies not listed: why, from its stderr */
	a = (struct gui_action){ .type = ACT_SAVES_LIST, .data = strdup("broken") };
	saves_run(&env, &a, &snap);
	free(a.data);
	CHECK(snap.saves.state == SAVES_FAILED && !snap.saves.restore && !strcmp(snap.saves.folder, "broken"));
	CHECK(!strcmp(snap.saves.result, "Каталог копий не читается"));
	/* busy: while pirates' restore runs, the copies of worms and of
	 * pirates are refused (busy_seq, busy_folder the last one's), the
	 * restore's state, folder and seq left as they are; its end comes */
	{
		struct saves_loop w = { mainloop_new("saves"), 0, 0 };
		struct ml_timer *t;
		unsigned seq, busy;

		env.ml = w.ml;
		ctl_backup.init(&env);
		ctx_snapshot(&saves_snap);
		seq = saves_snap.saves.seq;
		busy = saves_snap.saves.busy_seq;
		snprintf(r->path, sizeof(r->path), "/d/backups/slow.zip");
		a = (struct gui_action){ .type = ACT_SAVES_RESTORE, .data = r };
		ctl_backup.on_action(&a);
		for (int k = 0; k < 2; k++) {
			struct gui_action l = { .type = ACT_SAVES_LIST, .data = strdup(k ? "pirates" : "worms") };

			ctl_backup.on_action(&l);
			free(l.data);
			ctx_snapshot(&saves_snap);
			CHECK(saves_snap.saves.busy_seq == busy + 1 + (unsigned)k);
			CHECK(!strcmp(saves_snap.saves.busy_folder, k ? "pirates" : "worms"));
			CHECK(saves_snap.saves.seq == seq && saves_snap.saves.state == SAVES_RESTORING);
			CHECK(saves_snap.saves.restore && !strcmp(saves_snap.saves.folder, "pirates"));
		}
		w.seq = seq + 1;
		t = mainloop_add_timer(w.ml, 50, 50, saves_tick, &w);
		mainloop_run(w.ml);
		mainloop_timer_cancel(w.ml, t);
		mainloop_free(w.ml);
		env.ml = NULL;
		ctx_snapshot(&saves_snap);
		CHECK(saves_snap.saves.seq == seq + 1 && saves_snap.saves.state == SAVES_RESTORED);
		CHECK(!strcmp(saves_snap.saves.folder, "pirates") && saves_snap.saves.busy_seq == busy + 2);
	}
	/* folders and copies it never passes on: nothing runs */
	for (int k = 0; k < 3; k++) {
		static const char *const bad[] = { "../x", "-x", "a/b" };

		a = (struct gui_action){ .type = ACT_SAVES_LIST, .data = strdup(bad[k]) };
		ctl_backup.on_action(&a);
		free(a.data);
	}
	snprintf(r->path, sizeof(r->path), "relative.zip");
	a = (struct gui_action){ .type = ACT_SAVES_RESTORE, .data = r };
	ctl_backup.on_action(&a);
	usleep(300000);
	free(r);
	/* what ran, in order */
	if ((f = fopen(calls, "r"))) {
		static const char *const want[] = {
			"copies pirates", "copies worms",
			"restore /d/backups/saves-pirates-2026-11-25_09-00-00.zip --game pirates",
			"restore /d/backups/running.zip --game pirates",
			"copies broken",
			"restore /d/backups/slow.zip --game pirates",
		};
		int n = 0;

		while (fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\n")] = '\0';
			CHECK(n < 6 && !strcmp(line, want[n]));
			n++;
		}
		fclose(f);
		CHECK(n == 6);
	} else {
		CHECK(!"calls");
	}
	unsetenv("BARE_APP_BACKUP");
	unlink(cmd);
	unlink(calls);
	rmdir(root);
}
#endif

#ifdef CONFIG_GAMES
/* state.json (ctl_state): the stream's "sound" as the view says it while a
 * game runs, false without a game whatever the view left in it */
static void state_of(const char *run, const struct game_state *st, char *text, size_t size)
{
	struct gui_action a = { .type = ACT_GAME_STATE, .data = (void *)st };
	char path[300];
	FILE *f;
	size_t n = 0;

	text[0] = '\0';
	ctl_state.on_action(&a);
	snprintf(path, sizeof(path), "%s/state.json", run);
	if ((f = fopen(path, "r"))) {
		n = fread(text, 1, size - 1, f);
		fclose(f);
	}
	text[n] = '\0';
}

static void test_ctl_state_sound(void)
{
	char run[] = "/tmp/bare_app_state_XXXXXX", text[2048], path[300];
	struct game_state st = { .folder = "fake", .pid = (int)getpid(), .fps_x10 = 300, .stream = true,
				 .stream_viewers = 1, .stream_kbps = 3000 };

	if (!mkdtemp(run)) {
		CHECK(!"mkdtemp");
		return;
	}
	setenv("BARE_APP_RUN", run, 1);
	CHECK(ctl_state.init(NULL) == 0);
	/* started while the route ran: its sound is in the stream */
	st.sound = true;
	state_of(run, &st, text, sizeof(text));
	CHECK(strstr(text, "\"stream\": {\"running\": true, \"viewers\": 1, \"kbps\": 3000, "
			   "\"sound\": true}, \"time\": ") != NULL);
	/* started before it */
	st.sound = false;
	state_of(run, &st, text, sizeof(text));
	CHECK(strstr(text, "\"kbps\": 3000, \"sound\": false}") != NULL);
	/* no game (the stream alone): no sound of one */
	st.folder[0] = '\0';
	st.sound = true;
	state_of(run, &st, text, sizeof(text));
	CHECK(strstr(text, "{\"running\": null") == text);
	CHECK(strstr(text, "\"kbps\": 3000, \"sound\": false}") != NULL);
	/* nothing at all (both have ended) */
	state_of(run, NULL, text, sizeof(text));
	CHECK(strstr(text, "\"stream\": {\"running\": false, \"viewers\": 0, \"kbps\": 0, \"sound\": false}") != NULL);
	ctl_state.deinit();
	unsetenv("BARE_APP_RUN");
	snprintf(path, sizeof(path), "%s/state.json", run);
	unlink(path);
	CHECK(rmdir(run) == 0);		/* no temporary left */
}
#endif

/*
 * The GO Ultra's codec headroom (docs/game-fixes-plan.md "A"): the games
 * that play to the device itself get it from alsa-lib ("speaker:CARD=c,
 * DEV=d" of the board's /etc/asound.conf: SDL, Xash3D, the media player),
 * Doom and bare_app's own writes by game_pcm_gain / pcm_alsa's gain; into
 * the loopback (the route) nothing; another board without it: plughw as
 * before. scripts/test-asound-conf.py checks the file's gain equals ours.
 */
static void test_headroom(void)
{
	/* a board as the GO Ultra's (ogu.c: AUDIO_HEADROOM, "speaker"), one
	 * without it (the GO Advance's) */
	const struct platform ogu = { .name = "ogu-like", .game_pcm = "/dev/snd/pcmC0D0p",
				      .game_pcm_gain = 0.708f, .game_alsa = "speaker" };
	const struct platform plain = { .name = "plain", .game_pcm = "/dev/snd/pcmC0D0p" };
	struct game_env dev = { .pf = &ogu, .pcm = "/dev/snd/pcmC0D0p" };
	struct game_env loop = { .pf = &ogu, .pcm = "/dev/snd/pcmC1D0p", .loop = true };
	struct game_env other = { .pf = &plain, .pcm = "/dev/snd/pcmC0D0p" };
	struct game_vars v = { 0 };
	char name[64];
	int16_t in[6] = { 32767, -32768, 1000, -1000, 1, 0 }, out[6];

	CHECK(game_alsa_prefix(&dev) && !strcmp(game_alsa_prefix(&dev), "speaker"));
	CHECK(game_pcm_gain(&dev) == 0.708f);
	CHECK(!game_alsa_prefix(&loop) && game_pcm_gain(&loop) == 0);	/* the loopback: none */
	CHECK(!game_alsa_prefix(&other) && game_pcm_gain(&other) == 0);	/* a board without it */
	CHECK(game_proc_alsa_out(dev.pcm, game_alsa_prefix(&dev), name, sizeof(name)) == 0 &&
	      !strcmp(name, "speaker:CARD=0,DEV=0"));
	CHECK(game_proc_alsa_out(loop.pcm, game_alsa_prefix(&loop), name, sizeof(name)) == 0 &&
	      !strcmp(name, "plughw:1,0"));
	CHECK(game_proc_alsa_out(other.pcm, game_alsa_prefix(&other), name, sizeof(name)) == 0 &&
	      !strcmp(name, "plughw:0,0"));
	CHECK(game_proc_alsa_out("/dev/dsp", "speaker", name, sizeof(name)) < 0);
	game_vars_sdl_audio(&v, dev.pcm, game_alsa_prefix(&dev), name, sizeof(name));
	CHECK(!strcmp(name, "speaker:CARD=0,DEV=0"));
#if defined(CONFIG_SOUND_FEEDBACK) || defined(CONFIG_AUDIO_ROUTE)
	pcm_alsa_scale(in, out, 6, 0.708f);
	CHECK(out[0] == 23199 && out[1] == -23200 && out[2] == 708 && out[3] == -708 && out[4] == 1 && out[5] == 0);
#else
	(void)in;
	(void)out;
#endif
#ifdef CONFIG_PLATFORM_OGU
	{
		extern const struct platform platform_ogu;
		const struct pcm_alsa_params *pp = platform_ogu.pcm.params;

		CHECK(platform_ogu.game_pcm_gain > 0.5f && platform_ogu.game_pcm_gain < 1);
		CHECK(pp && pp->gain == platform_ogu.game_pcm_gain);	/* interface sounds: the same */
		CHECK(platform_ogu.game_alsa && !strcmp(platform_ogu.game_alsa, "speaker"));
	}
#endif
}

/* game_msgq.h: a game that reads nothing for a while (a level loading)
 * while the sticks move: the socket fills (about 280 messages), the
 * release of a button held before must still come, after its press, and
 * each stick ends where it was last; moves of a mouse on both sides of a
 * click stay apart */
static void test_game_msgq(void)
{
	struct game_msgq q = { 0 };
	struct game_msg m, got[1024];
	int sv[2], n = 0, i, full = 0, press = -1, release = -1, pressed_after = 0;
	int16_t last[4] = { 0 }, seen[4] = { 0 }, mx[4];
	int clicks = 0, moves = 0, click_at = -1;

	CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0, sv) == 0);
	m = (struct game_msg){ .type = GAME_MSG_BUTTON, .code = GP_R1, .pressed = 1 };
	CHECK(game_msgq_send(&q, sv[0], &m) && q.n == 0);
	for (i = 0; i < 600; i++) {
		m = (struct game_msg){ .type = GAME_MSG_AXIS, .code = (uint8_t)(i % 4), .value = (int16_t)(i * 7 - 2000) };
		last[i % 4] = m.value;
		CHECK(game_msgq_send(&q, sv[0], &m));
		if (q.n && !full)
			full = i;
		if (i == 300) {	/* released while the game reads nothing */
			m = (struct game_msg){ .type = GAME_MSG_BUTTON, .code = GP_R1 };
			CHECK(game_msgq_send(&q, sv[0], &m));
		}
	}
	CHECK(full > 100);		/* the socket did fill up */
	CHECK(q.n >= 2 && q.n <= 5);	/* waiting: the release and the axes, each once */
	/* a USB mouse: a move, a click, a move (all waiting: the socket is full) */
	m = (struct game_msg){ .type = GAME_MSG_MOUSE_MOVE, .code = GAME_MOUSE_X, .value = 5 };
	CHECK(game_msgq_send(&q, sv[0], &m));
	m.value = 4;
	CHECK(game_msgq_send(&q, sv[0], &m));	/* adds to the one before */
	m = (struct game_msg){ .type = GAME_MSG_MOUSE_BUTTON, .code = GAME_MOUSE_LEFT, .pressed = 1 };
	CHECK(game_msgq_send(&q, sv[0], &m));
	m = (struct game_msg){ .type = GAME_MSG_MOUSE_MOVE, .code = GAME_MOUSE_X, .value = 3 };
	CHECK(game_msgq_send(&q, sv[0], &m));
	CHECK(q.dropped == 0);
	/* the game reads, bare_app sends what waited, the game reads again */
	for (int round = 0; round < 4; round++) {
		while (n < (int)(sizeof(got) / sizeof(got[0])) && recv(sv[1], &got[n], sizeof(got[0]), 0) == (ssize_t)sizeof(got[0]))
			n++;
		game_msgq_flush(&q, sv[0]);
	}
	CHECK(q.n == 0);
	for (i = 0; i < n; i++) {
		if (got[i].type == GAME_MSG_BUTTON && got[i].code == GP_R1) {
			if (got[i].pressed && press < 0)
				press = i;
			else if (got[i].pressed)
				pressed_after = 1;
			else
				release = i;
		} else if (got[i].type == GAME_MSG_AXIS && got[i].code < 4) {
			seen[got[i].code] = got[i].value;
		} else if (got[i].type == GAME_MSG_MOUSE_BUTTON) {
			clicks++;
			click_at = moves;
		} else if (got[i].type == GAME_MSG_MOUSE_MOVE && moves < 4) {
			mx[moves++] = got[i].value;
		}
	}
	CHECK(press == 0 && release > press && !pressed_after);
	CHECK(!memcmp(seen, last, sizeof(last)));
	CHECK(clicks == 1 && moves == 2 && mx[0] == 9 && mx[1] == 3 && click_at == 1);
	/* the game is gone: nothing waits for it */
	close(sv[1]);
	m = (struct game_msg){ .type = GAME_MSG_BUTTON, .code = GP_A, .pressed = 1 };
	CHECK(!game_msgq_send(&q, sv[0], &m) && q.n == 0);
	close(sv[0]);
}

/* game_msgq.h, a USB mouse while the game reads nothing: helpers. The
 * socket filled with raw sends (as a game that stopped reading leaves it) */
static int msgq_fill(int sock)
{
	struct game_msg m = { .type = GAME_MSG_AXIS, .code = 7 };
	int full = 0;

	while (send(sock, &m, sizeof(m), MSG_DONTWAIT) == (ssize_t)sizeof(m))
		full++;
	return full;
}

static int msgq_socket(int sv[2])
{
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0, sv) != 0)
		return -1;
	return msgq_fill(sv[0]);
}

/* the game reads everything: what it got after the filler, in order */
static int msgq_drain(struct game_msgq *q, int sv[2], struct game_msg *got, int max)
{
	struct game_msg m;
	int n = 0;

	for (int round = 0; round < 1000; round++) {
		while (recv(sv[1], &m, sizeof(m), 0) == (ssize_t)sizeof(m))
			if (!(m.type == GAME_MSG_AXIS && m.code == 7) && n < max)
				got[n++] = m;
		if (game_msgq_flush(q, sv[0]) == 0 && recv(sv[1], &m, sizeof(m), MSG_PEEK) < 0)
			break;
	}
	return n;
}

static void mouse_move(struct game_msgq *q, int sock, int code, int value)
{
	struct game_msg m = { .type = GAME_MSG_MOUSE_MOVE, .code = (uint8_t)code, .value = (int16_t)value };

	CHECK(game_msgq_send(q, sock, &m));
}

static void mouse_button(struct game_msgq *q, int sock, int pressed)
{
	struct game_msg m = { .type = GAME_MSG_MOUSE_BUTTON, .code = GAME_MOUSE_LEFT, .pressed = (uint8_t)pressed };

	CHECK(game_msgq_send(q, sock, &m));
}

/* stderr into a file for a while: the warnings counted */
static int stderr_to(const char *path)
{
	int saved = dup(2), fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);

	fflush(stderr);
	dup2(fd, 2);
	close(fd);
	return saved;
}

static int stderr_back(int saved, const char *path, const char *needle)
{
	char line[512];
	int n = 0;
	FILE *f;

	fflush(stderr);
	dup2(saved, 2);
	close(saved);
	f = fopen(path, "r");
	while (f && fgets(line, sizeof(line), f))
		n += strstr(line, needle) != NULL;
	if (f)
		fclose(f);
	unlink(path);
	return n;
}

/*
 * A USB mouse sends each move as two messages, X then Y (game_proc.c
 * hid_input). While the game reads nothing:
 *  - a move adds to the nearest waiting move of its axis over the other
 *    axis (and sticks), never over a button, key or click: a press, 200
 *    moves and the release take 4 places, the release comes, and the sum
 *    of the moves on each side of each click is what was moved there;
 *  - a sum past a message's range waits as a second move (nothing lost);
 *  - the queue full: moves make room for presses and releases (summed
 *    over clicks, then given up) and no press or release is lost while
 *    there is a move to give; what is lost is counted and warned of once
 *    an episode (the queue empty ends it).
 */
static void test_game_msgq_mouse(void)
{
	struct game_msgq q = { 0 };
	struct game_msg got[2048];
	int sv[2], n, i, presses, releases, sx, sy, seg, warned, saved;
	int segx[4] = { 0 }, segy[4] = { 0 };
	char log[] = "/tmp/bare_app_test_msgqXXXXXX";

	/* the reviewer's case: full socket, press, 200 mouse events, release */
	CHECK(msgq_socket(sv) > 100);
	{
		struct game_msg b = { .type = GAME_MSG_BUTTON, .code = GP_A, .pressed = 1 };

		CHECK(game_msgq_send(&q, sv[0], &b) && q.n == 1);
		for (i = 0; i < 200; i++) {
			mouse_move(&q, sv[0], GAME_MOUSE_X, 1);
			mouse_move(&q, sv[0], GAME_MOUSE_Y, -2);
		}
		b.pressed = 0;
		CHECK(game_msgq_send(&q, sv[0], &b));
	}
	CHECK(q.n == 4 && q.dropped == 0);
	n = msgq_drain(&q, sv, got, 2048);
	CHECK(n == 4 && q.n == 0);
	CHECK(n == 4 && got[0].type == GAME_MSG_BUTTON && got[0].pressed && got[3].type == GAME_MSG_BUTTON &&
	      !got[3].pressed);
	for (i = sx = sy = 0; i < n; i++)
		if (got[i].type == GAME_MSG_MOUSE_MOVE)
			*(got[i].code == GAME_MOUSE_X ? &sx : &sy) += got[i].value;
	CHECK(sx == 200 && sy == -400);
	close(sv[0]);
	close(sv[1]);

	/* order: moves, click, moves (both axes, a stick between), release,
	 * moves: each segment's sums on its side of the clicks */
	CHECK(msgq_socket(sv) > 100);
	mouse_move(&q, sv[0], GAME_MOUSE_X, 5);
	mouse_move(&q, sv[0], GAME_MOUSE_Y, 1);
	mouse_move(&q, sv[0], GAME_MOUSE_X, 2);
	mouse_button(&q, sv[0], 1);
	mouse_move(&q, sv[0], GAME_MOUSE_X, 3);
	{
		struct game_msg a = { .type = GAME_MSG_AXIS, .code = 0, .value = 100 };

		CHECK(game_msgq_send(&q, sv[0], &a));
	}
	mouse_move(&q, sv[0], GAME_MOUSE_Y, 7);
	mouse_move(&q, sv[0], GAME_MOUSE_X, 4);
	mouse_button(&q, sv[0], 0);
	mouse_move(&q, sv[0], GAME_MOUSE_X, -1);
	{
		struct game_msg k = { .type = GAME_MSG_KEY, .value = 30, .pressed = 1 };

		CHECK(game_msgq_send(&q, sv[0], &k));	/* a key: ordered too */
	}
	mouse_move(&q, sv[0], GAME_MOUSE_X, -6);
	n = msgq_drain(&q, sv, got, 2048);
	for (i = seg = presses = releases = 0; i < n; i++) {
		if (got[i].type == GAME_MSG_MOUSE_BUTTON || got[i].type == GAME_MSG_KEY) {
			presses += got[i].type == GAME_MSG_MOUSE_BUTTON && got[i].pressed;
			releases += got[i].type == GAME_MSG_MOUSE_BUTTON && !got[i].pressed;
			seg++;
		} else if (got[i].type == GAME_MSG_MOUSE_MOVE && seg < 4) {
			*(got[i].code == GAME_MOUSE_X ? &segx[seg] : &segy[seg]) += got[i].value;
		}
	}
	CHECK(seg == 3 && presses == 1 && releases == 1);
	CHECK(segx[0] == 7 && segy[0] == 1 && segx[1] == 7 && segy[1] == 7 && segx[2] == -1 && segx[3] == -6);
	CHECK(n == 10);		/* X Y | click | X axis Y | release | X | key | X */
	close(sv[0]);
	close(sv[1]);

	/* a sum past a message's range: a second move, nothing lost */
	CHECK(msgq_socket(sv) > 100);
	mouse_move(&q, sv[0], GAME_MOUSE_X, 30000);
	mouse_move(&q, sv[0], GAME_MOUSE_X, 30000);
	mouse_move(&q, sv[0], GAME_MOUSE_X, -100);
	CHECK(q.n == 2);
	n = msgq_drain(&q, sv, got, 2048);
	for (i = sx = 0; i < n; i++)
		sx += got[i].value;
	CHECK(n == 2 && sx == 59900);
	close(sv[0]);
	close(sv[1]);

	/* full: 64 clicks with a move before each fill the 128 places; 60
	 * more clicks and moves: moves are summed over clicks to make room,
	 * then given up; no click lost while a move was there to give */
	CHECK(msgq_socket(sv) > 100);
	for (i = 0; i < 64; i++) {
		mouse_move(&q, sv[0], GAME_MOUSE_X, 1);
		mouse_button(&q, sv[0], !(i & 1));
	}
	CHECK(q.n == GAME_MSGQ_MAX && q.dropped == 0);
	for (i = 64; i < 124; i++) {
		mouse_move(&q, sv[0], GAME_MOUSE_X, 1);
		mouse_button(&q, sv[0], !(i & 1));
	}
	CHECK(q.n == GAME_MSGQ_MAX && q.dropped == 0);	/* 124 clicks, 4 moves */
	n = msgq_drain(&q, sv, got, 2048);
	for (i = sx = presses = releases = 0; i < n; i++) {
		sx += got[i].type == GAME_MSG_MOUSE_MOVE ? got[i].value : 0;
		presses += got[i].type == GAME_MSG_MOUSE_BUTTON && got[i].pressed;
		releases += got[i].type == GAME_MSG_MOUSE_BUTTON && !got[i].pressed;
	}
	CHECK(presses == 62 && releases == 62 && sx == 124);
	for (i = 1; i < n; i++)	/* press, release, press... as sent */
		if (got[i].type == GAME_MSG_MOUSE_BUTTON) {
			int j = i - 1;

			while (j >= 0 && got[j].type != GAME_MSG_MOUSE_BUTTON)
				j--;
			CHECK(j < 0 || got[j].pressed != got[i].pressed);
		}
	/* past that: clicks only waiting, nothing to give: lost, counted,
	 * warned once; the next episode warns again */
	{
		int filled[2], counted[2], emptied[2];

		CHECK(mkstemp(log) >= 0);
		saved = stderr_to(log);	/* (CHECKs below, after it is back) */
		for (int ep = 0; ep < 2; ep++) {
			filled[ep] = msgq_fill(sv[0]);
			for (i = 0; i < GAME_MSGQ_MAX + 3; i++)
				mouse_button(&q, sv[0], !(i & 1));
			counted[ep] = q.n == GAME_MSGQ_MAX && q.dropped == 3;
			mouse_move(&q, sv[0], GAME_MOUSE_X, 1);	/* no room for a move either */
			counted[ep] = counted[ep] && q.dropped == 4;
			msgq_drain(&q, sv, got, 2048);
			emptied[ep] = q.n == 0 && q.dropped == 0;
		}
		warned = stderr_back(saved, log, "more dropped");
		for (int ep = 0; ep < 2; ep++)
			CHECK(filled[ep] > 100 && counted[ep] && emptied[ep]);
		CHECK(warned == 2);
	}
	close(sv[0]);
	close(sv[1]);
}

int main(void)
{
	test_joystick();
	test_headroom();
	test_game_msgq();
	test_game_msgq_mouse();
	test_msgq();
	test_ctx();
	test_nav();
	test_uevent();
	test_config();
	test_mailbox();
	test_input();
	test_touch_filter();
	test_volume();
	test_blit();
	test_damage();
	test_frametimes();
	test_remap();
	test_motion();
#ifdef CONFIG_INPUT_IMU
	test_imu();
	test_motion_matrix();
#endif
	test_rtp();
	test_rtcp_in();
	test_ts();
	test_ts_mp2();
	test_stream_session();
	test_mp2();
	test_hid();
#ifdef CONFIG_GAMES
	test_game_errors();
	test_ctl_state_sound();
#endif
#if defined(CONFIG_GAME_WINE) || defined(CONFIG_GAME_NATIVE)
	test_ini();
	test_control_names();
#endif
#ifdef CONFIG_GAME_NATIVE
	test_native_labels();
#endif
#ifdef CONFIG_GAME_WINE
	test_game_labels();
	test_wine_storage();
	test_ini_layer();
	test_ctl_web();
	test_web_rule();
	test_ctl_web_service();
	test_game_deleting();
#ifdef CONFIG_SCREEN_FILES
	test_ctl_files_lock();
#endif
	test_saves_wait();
	test_ctl_saves();
#ifdef CONFIG_GAME_HALFLIFE
	test_halflife_labels();
#endif
#endif
#ifdef CONFIG_SYSMON
	test_sysmon();
#endif
#if defined(CONFIG_SYSMON) && defined(CONFIG_SCREEN_TASKS)
	test_tasks();
#endif
#ifdef CONFIG_SCREEN_FILES
	test_files_card();
	test_files_card_rw();
	test_files_job();
	test_files_size();
#endif
#ifdef CONFIG_GAME_NATIVE
	test_game_folder();
#endif
#ifdef CONFIG_SCREEN_BATTERY
	test_battlog();
	test_battlog_raw();
	test_battgraph();
#endif
#if defined(CONFIG_WIFI) && defined(CONFIG_PLATFORM_OGA)
	test_wpa();
#endif
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all core tests passed");
	return 0;
}
