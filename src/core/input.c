#include "input.h"

#include <errno.h>
#include <math.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "joystick.h"
#include "log.h"
#include "mainloop.h"
#include "motion.h"
#include "util.h"

#define TAG "input"
#define KEY_SLOTS 256		/* key codes kept track of: a keyboard's are below */

#define DIR_MASK (GP_BIT(GP_UP) | GP_BIT(GP_DOWN) | GP_BIT(GP_LEFT) | GP_BIT(GP_RIGHT))
/* L2/R2 are volume keys in the UI and in Heroes III (games never get repeats) */
#define REPEAT_MASK (DIR_MASK | GP_BIT(GP_VOL_UP) | GP_BIT(GP_VOL_DOWN) | GP_BIT(GP_L2) | \
		     GP_BIT(GP_R2))

static struct {
	struct mainloop *ml;
	struct input_config cfg;
	input_cb cb;
	void *ud;
	uint32_t phys;		/* reported by drivers */
	uint32_t pads;		/* held on the external pads, all of them, triggers swapped if so */
	uint32_t pad_buttons[INPUT_PADS];	/* as each pad reports them */
	bool pad_swap;		/* L1 <-> L2, R1 <-> R2 on the pads */
	float pad_axes[INPUT_PADS][GP_AXIS_COUNT];
	float own[GP_AXIS_COUNT];	/* the device's sticks after their tune */
	uint32_t virt;		/* from the stick */
	uint32_t state;		/* phys | virt, what listeners saw */
	uint32_t from_stick;	/* of 'state': pressed by the stick alone */
	float axes[GP_AXIS_COUNT];	/* calibrated */
	float raw[GP_AXIS_COUNT], rest[GP_AXIS_COUNT];	/* joy_linear() units */
	struct {
		bool set;
		struct joy_stick_cal cal;
		struct input_stick_tune tune;
		struct joy_snap snap;
		struct joy_touch touch;
		struct ml_timer *touch_timer;	/* to look again at a stick held back */
	} stick[INPUT_STICKS];
	struct input_stick_tune tune_default;
	char cal_path[256];
	uint32_t buttons_present, axes_present;
	struct {
		int x, y;	/* -1/0/+1, the hysteresis of joy_direction() */
		bool armed;	/* back in the middle since it was turned on */
	} dir[INPUT_STICKS];
	unsigned dpad_sticks;	/* 1 << stick: its directions are the D-pad's */
	struct ml_timer *repeat;
	enum gp_button repeat_btn;
	bool (*raw_query)(bool mouse);
	uint8_t key_raw[KEY_SLOTS / 8], key_btn[KEY_SLOTS / 8];	/* where presses went */
	uint8_t mouse_raw;	/* bit per mouse button pressed raw */
	struct {
		bool present;
		float rate_hz;
		struct motion m;
		bool cal_set;	/* m.cal came from the file or the calibration */
		char id[INPUT_MOTION_ID_LEN];	/* the sensor now ("" none yet) */
		char name[17];
		unsigned channels;
		struct motion_synth synth;	/* the gyro of a sensor without one */
		/* calibrations by sensor id; "" the one from before sensors had ids */
		struct {
			char id[INPUT_MOTION_ID_LEN];
			struct motion_cal cal;
		} cals[INPUT_MOTION_CALS];
		int ncals;
		struct input_motion_tune tune;
		input_motion_cb cb;
		void *ud;
	} motion;
	uint32_t devices;	/* INPUT_DEV_* */
	void (*devices_cb)(uint32_t devices);
} in;

static void emit_button(enum gp_button b, bool pressed, bool repeat)
{
	struct gp_event ev = { .type = GP_EV_BUTTON, .code = b, .pressed = pressed, .repeat = repeat,
			       .stick = in.from_stick & GP_BIT(b) };

	if (in.cb)
		in.cb(&ev, in.ud);
}

static void on_repeat(void *ud)
{
	(void)ud;
	if (in.state & GP_BIT(in.repeat_btn))
		emit_button(in.repeat_btn, true, true);
}

static void stop_repeat(void)
{
	mainloop_timer_cancel(in.ml, in.repeat);
	in.repeat = NULL;
}

/* Bring 'state' to phys | virt, emitting an event per changed button */
static void sync_state(void)
{
	uint32_t held = in.phys | in.pads, want = held | in.virt, diff = want ^ in.state;
	int b;

	for (b = 0; b < GP_COUNT; b++) {
		bool pressed;

		if (!(diff & GP_BIT(b)))
			continue;
		pressed = want & GP_BIT(b);
		in.state ^= GP_BIT(b);
		/* a release keeps the source of its press */
		if (pressed && !(held & GP_BIT(b)))
			in.from_stick |= GP_BIT(b);
		else if (pressed)
			in.from_stick &= ~GP_BIT(b);
		if (GP_BIT(b) & REPEAT_MASK) {
			if (pressed) {
				/* the latest direction (or volume key) repeats */
				stop_repeat();
				in.repeat_btn = b;
				in.repeat = mainloop_add_timer(in.ml, in.cfg.repeat_delay_ms,
							       in.cfg.repeat_period_ms, on_repeat, NULL);
			} else if (in.repeat && in.repeat_btn == (enum gp_button)b) {
				stop_repeat();
			}
		}
		emit_button(b, pressed, false);
		if (!pressed)
			in.from_stick &= ~GP_BIT(b);
	}
}

void input_init(struct mainloop *ml, const struct input_config *cfg, input_cb cb, void *ud)
{
	static const struct input_config def = {
		.repeat_delay_ms = 400,
		.repeat_period_ms = 120,
		.stick_press = 0.5f,
		.stick_release = 0.3f,
		.stick_deadzone = 0.15f,
	};

	memset(&in, 0, sizeof(in));
	in.ml = ml;
	in.cfg = cfg ? *cfg : def;
	in.cb = cb;
	in.ud = ud;
	in.dpad_sticks = 1;	/* the left stick: games get its directions too */
	for (int s = 0; s < INPUT_STICKS; s++)
		in.dir[s].armed = true;
	input_set_stick_tune_default(NULL);
	motion_init(&in.motion.m);
	input_set_motion_tune(NULL);
}

static void touch_timer_cancel(int s)
{
	mainloop_timer_cancel(in.ml, in.stick[s].touch_timer);
	in.stick[s].touch_timer = NULL;
}

void input_deinit(void)
{
	int s;

	stop_repeat();
	for (s = 0; s < INPUT_STICKS; s++)
		touch_timer_cancel(s);
	in.cb = NULL;
}

void input_report_button(enum gp_button b, bool pressed)
{
	if (b < 0 || b >= GP_COUNT)
		return;
	if (pressed)
		in.phys |= GP_BIT(b);
	else
		in.phys &= ~GP_BIT(b);
	sync_state();
}

/* The directions of the sticks that make the D-pad (input_set_dpad_sticks()) */
static void dpad_update(void)
{
	uint32_t v = 0;
	int s;

	for (s = 0; s < INPUT_STICKS; s++) {
		int x = in.dir[s].x, y = in.dir[s].y;

		if (!(in.dpad_sticks & 1u << s) || !in.dir[s].armed)
			continue;
		v |= (x < 0 ? GP_BIT(GP_LEFT) : 0) | (x > 0 ? GP_BIT(GP_RIGHT) : 0) |
		     (y < 0 ? GP_BIT(GP_UP) : 0) | (y > 0 ? GP_BIT(GP_DOWN) : 0);
	}
	if (v == in.virt)
		return;
	in.virt = v;
	sync_state();
}

/* A stick's position as directions, with hysteresis; a stick of the D-pad
 * that came back to the middle counts from now on */
static void stick_to_dpad(int s)
{
	int x = joy_direction(in.dir[s].x, in.axes[2 * s], in.cfg.stick_press, in.cfg.stick_release);
	int y = joy_direction(in.dir[s].y, in.axes[2 * s + 1], in.cfg.stick_press, in.cfg.stick_release);

	in.dir[s].x = x;
	in.dir[s].y = y;
	if (!x && !y)
		in.dir[s].armed = true;
	dpad_update();
}

void input_set_dpad_sticks(unsigned mask)
{
	int s;

	mask &= (1u << INPUT_STICKS) - 1;
	if (mask == in.dpad_sticks)
		return;
	/* one turned on while pushed: not a press until it has been let go */
	for (s = 0; s < INPUT_STICKS; s++)
		if ((mask & ~in.dpad_sticks) & 1u << s)
			in.dir[s].armed = !in.dir[s].x && !in.dir[s].y;
	in.dpad_sticks = mask;
	LOGD(TAG, "D-pad sticks: %s%s%s", mask & 1 ? "left" : "", mask == 3 ? ", " : "",
	     mask & 2 ? "right" : mask ? "" : "none");
	dpad_update();
}

unsigned input_dpad_sticks(void)
{
	return in.dpad_sticks;
}

static void set_axis(enum gp_axis a, float value)
{
	struct gp_event ev = { .type = GP_EV_AXIS, .code = a, .value = value };

	if (in.axes[a] == value)
		return;
	in.axes[a] = value;
	if (in.cb)
		in.cb(&ev, in.ud);
}

static const struct joy_stick_cal *stick_cal(int s, struct joy_stick_cal *def)
{
	if (in.stick[s].set)
		return &in.stick[s].cal;
	joy_stick_default(def, in.rest[2 * s], in.rest[2 * s + 1]);
	return def;
}

static void update_stick(int s);

static void on_touch_timer(void *ud)
{
	int s = (int)(intptr_t)ud;

	in.stick[s].touch_timer = NULL;	/* a one-shot timer is gone once it has run */
	update_stick(s);
}

/* The touch filter (joy_touch_update()) when the stick's tune has it on */
static bool touch_passes(int s, uint64_t now, float r, float x, float y)
{
	unsigned wait = 0;
	bool pass = true;

	if (in.stick[s].tune.touch_filter)
		pass = joy_touch_update(&in.stick[s].touch, now, r, x != 0 || y != 0, &wait);
	else
		memset(&in.stick[s].touch, 0, sizeof(in.stick[s].touch));
	touch_timer_cancel(s);
	if (wait && in.ml)
		in.stick[s].touch_timer = mainloop_add_timer(in.ml, wait, 0, on_touch_timer,
							     (void *)(intptr_t)s);
	return pass;
}

/* The stick of the source pushing it furthest: the device's own or a pad's */
static void publish_stick(int s)
{
	float x = in.own[2 * s], y = in.own[2 * s + 1], r = hypotf(x, y), rp;
	int p;

	for (p = 0; p < INPUT_PADS; p++) {
		rp = hypotf(in.pad_axes[p][2 * s], in.pad_axes[p][2 * s + 1]);
		if (rp > r) {
			r = rp;
			x = in.pad_axes[p][2 * s];
			y = in.pad_axes[p][2 * s + 1];
		}
	}
	set_axis(2 * s, x);
	set_axis(2 * s + 1, y);
	stick_to_dpad(s);
}

/* Both axes of a stick move together: the edge and the dead zone are round */
static void update_stick(int s)
{
	const struct input_stick_tune *tune = &in.stick[s].tune;
	struct joy_stick_cal def;
	uint64_t now = now_ms();
	float x, y, r;

	r = joy_stick_apply(stick_cal(s, &def), tune->deadzone, tune->deadzone_down,
			    in.raw[2 * s], in.raw[2 * s + 1], &x, &y);
	if (!touch_passes(s, now, r, x, y))
		x = y = 0;
	if (joy_snap_update(&in.stick[s].snap, now, hypotf(x, y)) && tune->snapback)
		x = y = 0;
	joy_stick_gain(in.stick[s].tune.sensitivity, &x, &y);
	in.own[2 * s] = x;
	in.own[2 * s + 1] = y;
	publish_stick(s);
}

/* A pad's buttons as the listener gets them: its triggers swapped or not */
static uint32_t pad_triggers(uint32_t b)
{
	const uint32_t t = GP_BIT(GP_L1) | GP_BIT(GP_L2) | GP_BIT(GP_R1) | GP_BIT(GP_R2);

	if (!in.pad_swap)
		return b;
	return (b & ~t) | (b & GP_BIT(GP_L1) ? GP_BIT(GP_L2) : 0) | (b & GP_BIT(GP_L2) ? GP_BIT(GP_L1) : 0) |
	       (b & GP_BIT(GP_R1) ? GP_BIT(GP_R2) : 0) | (b & GP_BIT(GP_R2) ? GP_BIT(GP_R1) : 0);
}

/* What the pads hold, all of them, to the state */
static void pads_update(void)
{
	in.pads = 0;
	for (int p = 0; p < INPUT_PADS; p++)
		in.pads |= pad_triggers(in.pad_buttons[p]);
	sync_state();
}

void input_set_pad_triggers_swapped(bool swapped)
{
	if (in.pad_swap == swapped)
		return;
	in.pad_swap = swapped;
	LOGI(TAG, "the pads' triggers %s", swapped ? "swapped: L1/L2, R1/R2" : "as they are");
	pads_update();
}

bool input_pad_triggers_swapped(void)
{
	return in.pad_swap;
}

void input_report_pad(int pad, uint32_t buttons, const float axes[GP_AXIS_COUNT])
{
	int a, s;

	if (pad < 0 || pad >= INPUT_PADS)
		return;
	in.pad_buttons[pad] = buttons;
	for (a = 0; a < GP_AXIS_COUNT; a++)
		in.pad_axes[pad][a] = axes ? axes[a] : 0;
	pads_update();
	for (s = 0; s < INPUT_STICKS; s++)
		publish_stick(s);
}

void input_report_axis(enum gp_axis a, float value)
{
	if (a < 0 || a >= GP_AXIS_COUNT || in.raw[a] == value)
		return;
	in.raw[a] = value;
	update_stick(a / 2);
}

void input_report_axes(const float value[GP_AXIS_COUNT], uint32_t mask)
{
	uint32_t moved = 0;
	int a, s;

	for (a = 0; a < GP_AXIS_COUNT; a++)
		if ((mask & GP_BIT(a)) && in.raw[a] != value[a]) {
			in.raw[a] = value[a];
			moved |= GP_BIT(a / 2);
		}
	for (s = 0; s < INPUT_STICKS; s++)
		if (moved & GP_BIT(s))
			update_stick(s);
}

void input_report_rest(enum gp_axis a, float value)
{
	if (a < 0 || a >= GP_AXIS_COUNT)
		return;
	in.rest[a] = in.raw[a] = value;
	update_stick(a / 2);
}

void input_raw_stick(int stick, float *x, float *y)
{
	bool ok = stick >= 0 && stick < INPUT_STICKS;

	*x = ok ? in.raw[2 * stick] : 0;
	*y = ok ? in.raw[2 * stick + 1] : 0;
}

bool input_calibration(int stick, struct joy_stick_cal *c)
{
	if (stick < 0 || stick >= INPUT_STICKS)
		return false;
	*c = *stick_cal(stick, c);
	return in.stick[stick].set;
}

void input_set_calibration(int stick, const struct joy_stick_cal *c)
{
	if (stick < 0 || stick >= INPUT_STICKS)
		return;
	in.stick[stick].set = c != NULL;
	if (c)
		in.stick[stick].cal = *c;
	update_stick(stick);
}

static float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* In range: the dead zones, the sensitivity */
static void tune_clamp(struct input_stick_tune *t)
{
	t->deadzone = clampf(t->deadzone, 0, INPUT_DEADZONE_MAX);
	t->deadzone_down = clampf(t->deadzone_down, 0, INPUT_DEADZONE_MAX);
	t->sensitivity = clampf(t->sensitivity, INPUT_SENS_MIN, INPUT_SENS_MAX);
}

void input_stick_tune_default(struct input_stick_tune *t)
{
	*t = in.tune_default;
}

void input_set_stick_tune_default(const struct input_stick_tune *t)
{
	int s;

	if (t) {
		in.tune_default = *t;
	} else {
		in.tune_default = (struct input_stick_tune){
			.deadzone = in.cfg.stick_deadzone, .sensitivity = 1 };
	}
	tune_clamp(&in.tune_default);
	for (s = 0; s < INPUT_STICKS; s++)
		input_set_stick_tune(s, NULL);
}

void input_stick_tune(int stick, struct input_stick_tune *t)
{
	if (stick < 0 || stick >= INPUT_STICKS)
		input_stick_tune_default(t);
	else
		*t = in.stick[stick].tune;
}

void input_set_stick_tune(int stick, const struct input_stick_tune *t)
{
	struct input_stick_tune *to;

	if (stick < 0 || stick >= INPUT_STICKS)
		return;
	to = &in.stick[stick].tune;
	*to = t ? *t : in.tune_default;
	tune_clamp(to);
	update_stick(stick);
}

static const char *const stick_names[INPUT_STICKS] = { "left", "right" };

/* "left.deadzone = 0.15": a field of a stick's tune */
static bool load_tune_line(int s, const char *field, const char *value)
{
	struct input_stick_tune t = in.stick[s].tune;
	char *end;
	float v = strtof(value, &end);

	while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')
		end++;
	if (end == value || *end)
		return false;
	if (!strcmp(field, "deadzone"))
		t.deadzone = v;
	else if (!strcmp(field, "sensitivity"))
		t.sensitivity = v;
	else if (!strcmp(field, "snapback"))
		t.snapback = v != 0;
	else if (!strcmp(field, "deadzone_down"))
		t.deadzone_down = v;
	else if (!strcmp(field, "touch_filter"))
		t.touch_filter = v != 0;
	else
		return false;
	input_set_stick_tune(s, &t);
	return true;
}

static int cal_find(const char *id)
{
	for (int i = 0; i < in.motion.ncals; i++)
		if (!strcmp(in.motion.cals[i].id, id))
			return i;
	return -1;
}

/* The calibration of sensor id: kept, replaced or (c NULL) dropped */
static bool cal_store(const char *id, const struct motion_cal *c)
{
	int i = cal_find(id);

	if (!c || !(c->bias_set || c->axes_set || c->up_set)) {
		if (i >= 0)
			in.motion.cals[i] = in.motion.cals[--in.motion.ncals];
		return true;
	}
	if (i < 0) {
		if (in.motion.ncals == INPUT_MOTION_CALS || strlen(id) >= INPUT_MOTION_ID_LEN) {
			LOGW(TAG, "no room for the calibration of motion sensor %s", id);
			return false;
		}
		i = in.motion.ncals++;
		snprintf(in.motion.cals[i].id, INPUT_MOTION_ID_LEN, "%s", id);
	}
	in.motion.cals[i].cal = *c;
	return true;
}

/* The sensor's calibration into core/motion */
static void cal_apply(void)
{
	int i = in.motion.id[0] ? cal_find(in.motion.id) : -1;	/* no sensor named yet: none */

	in.motion.cal_set = i >= 0;
	motion_set_cal(&in.motion.m, i >= 0 ? &in.motion.cals[i].cal : NULL);
}

static bool id_ok(const char *id)
{
	for (; *id; id++)
		if (!((*id >= '0' && *id <= '9') || (*id >= 'A' && *id <= 'Z') ||
		      (*id >= 'a' && *id <= 'z') || *id == '-' || *id == '_'))
			return false;
	return true;
}

/*
 * The sensor's lines: "gyro.sensitivity = 1.0", "gyro.invert_x = 1" (the
 * tune), "gyro.<sensor id> = <motion_cal_format()>" (its calibration)
 */
static bool load_gyro_line(const char *field, const char *value)
{
	struct input_motion_tune t = in.motion.tune;
	char *end;
	float v;

	if (strcmp(field, "sensitivity") && strcmp(field, "invert_x") && strcmp(field, "invert_y")) {
		struct motion_cal mc;

		if (!*field || !id_ok(field) || !motion_cal_parse(value, &mc) || !cal_store(field, &mc))
			return false;
		cal_apply();
		return true;
	}
	v = strtof(value, &end);

	while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')
		end++;
	if (end == value || *end || !isfinite(v))
		return false;
	if (!strcmp(field, "sensitivity"))
		t.sensitivity = v;
	else if (!strcmp(field, "invert_x"))
		t.invert_x = v != 0;
	else if (!strcmp(field, "invert_y"))
		t.invert_y = v != 0;
	else
		return false;
	input_set_motion_tune(&t);
	return true;
}

int input_load_calibration(const char *path)
{
	const char *home = getenv("HOME");
	char line[512];
	FILE *f;

	in.cal_path[0] = '\0';
	if (!path)
		return 0;
	if (!strncmp(path, "~/", 2)) {
		if (!home)
			return 0;
		snprintf(in.cal_path, sizeof(in.cal_path), "%s/%s", home, path + 2);
	} else {
		snprintf(in.cal_path, sizeof(in.cal_path), "%s", path);
	}
	if (!(f = fopen(in.cal_path, "r"))) {
		if (errno != ENOENT)
			LOGW(TAG, "%s: %s", in.cal_path, strerror(errno));
		return errno == ENOENT ? 0 : -1;
	}
	while (fgets(line, sizeof(line), f)) {
		char *eq = strchr(line, '='), *key = line, *dot;
		struct joy_stick_cal c;
		int s;

		if (*line == '#' || !eq)
			continue;
		*eq = '\0';
		while (*key == ' ')
			key++;
		for (char *e = eq; e > key && e[-1] == ' '; )
			*--e = '\0';
		if (!strcmp(key, "gyro") || !strncmp(key, "gyro.", 5)) {
			if (!load_gyro_line(key[4] ? key + 5 : "", eq + 1))
				LOGW(TAG, "%s: bad line \"%s\"", in.cal_path, key);
			continue;
		}
		dot = strchr(key, '.');
		if (dot)
			*dot = '\0';
		for (s = 0; s < INPUT_STICKS; s++)
			if (!strcmp(key, stick_names[s]))
				break;
		if (dot) {
			if (s == INPUT_STICKS || !load_tune_line(s, dot + 1, eq + 1))
				LOGW(TAG, "%s: bad line \"%s.%s\"", in.cal_path, key, dot + 1);
			continue;
		}
		if (s == INPUT_STICKS || !joy_stick_parse(eq + 1, &c)) {
			LOGW(TAG, "%s: bad line \"%s\"", in.cal_path, key);
			continue;
		}
		input_set_calibration(s, &c);
		LOGI(TAG, "%s stick calibrated", stick_names[s]);
	}
	fclose(f);
	return 0;
}

int input_save_calibration(void)
{
	char tmp[sizeof(in.cal_path) + 8], buf[400];
	FILE *f;
	int s, err = 0;

	if (!in.cal_path[0])
		return 0;
	snprintf(tmp, sizeof(tmp), "%s.tmp", in.cal_path);
	if (!(f = fopen(tmp, "w"))) {
		LOGW(TAG, "%s: %s", tmp, strerror(errno));
		return -1;
	}
	fputs("# bare_app stick calibration, written by the input test\n", f);
	for (s = 0; s < INPUT_STICKS; s++) {
		const struct input_stick_tune *t = &in.stick[s].tune;
		const char *n = stick_names[s];

		if (in.stick[s].set && joy_stick_format(&in.stick[s].cal, buf, sizeof(buf)) > 0)
			fprintf(f, "%s = %s\n", n, buf);
		fprintf(f, "%s.deadzone = %.2f\n%s.deadzone_down = %.2f\n%s.sensitivity = %.2f\n"
			"%s.snapback = %d\n%s.touch_filter = %d\n",
			n, (double)t->deadzone, n, (double)t->deadzone_down, n,
			(double)t->sensitivity, n, t->snapback, n, t->touch_filter);
	}
	for (int i = 0; i < in.motion.ncals; i++)
		if (motion_cal_format(&in.motion.cals[i].cal, buf, sizeof(buf)) > 0)
			fprintf(f, "gyro.%s = %s\n", in.motion.cals[i].id, buf);
	fprintf(f, "gyro.sensitivity = %.1f\ngyro.invert_x = %d\ngyro.invert_y = %d\n",
		(double)in.motion.tune.sensitivity, in.motion.tune.invert_x, in.motion.tune.invert_y);
	if (fflush(f) || fsync(fileno(f)))
		err = -1;
	if (fclose(f) || err || rename(tmp, in.cal_path)) {
		LOGW(TAG, "%s: %s", in.cal_path, strerror(errno));
		unlink(tmp);
		return -1;
	}
	LOGI(TAG, "saved %s", in.cal_path);
	return 0;
}

/* ---- the motion sensor -------------------------------------------------- */

void input_motion_present(bool present, float rate_hz)
{
	/* (the motion's state is the stream's: a new port's first sample is a
	 * gap, the reader says it) */
	in.motion.present = present;
	in.motion.rate_hz = present ? rate_hz : 0;
	input_report_devices(INPUT_DEV_MOTION, present ? INPUT_DEV_MOTION : 0);
}

void input_motion_tune(struct input_motion_tune *t)
{
	*t = in.motion.tune;
}

void input_set_motion_tune(const struct input_motion_tune *t)
{
	struct input_motion_tune *to = &in.motion.tune;

	if (!t) {
		*to = (struct input_motion_tune){ .sensitivity = 1 };
		return;
	}
	*to = *t;
	if (!isfinite(to->sensitivity))
		to->sensitivity = 1;
	/* tenths, as the screen steps it */
	to->sensitivity = roundf(clampf(t->sensitivity, INPUT_GYRO_SENS_MIN, INPUT_GYRO_SENS_MAX) * 10) / 10;
}

void input_report_devices(uint32_t which, uint32_t present)
{
	uint32_t devices = (in.devices & ~which) | (present & which);

	if (devices == in.devices)
		return;
	in.devices = devices;
	if (in.devices_cb)
		in.devices_cb(devices);
}

uint32_t input_devices(void)
{
	return in.devices;
}

void input_set_devices_cb(void (*cb)(uint32_t devices))
{
	in.devices_cb = cb;
}

void input_motion_sensor(const struct input_motion_desc *d)
{
	const char *id = d->id && id_ok(d->id) && strlen(d->id) < INPUT_MOTION_ID_LEN ? d->id : "unknown";
	unsigned ch = d->channels & (MOTION_CH_GYRO | MOTION_CH_ACCEL);
	bool other = strcmp(id, in.motion.id) || ch != in.motion.channels;

	/* (said for each changed info; the gap of its stream's first sample follows) */
	if (other) {
		/* another sensor: its zero, its "up", its calibration */
		LOGI(TAG, "motion sensor %s:%s%s%s", id, ch & MOTION_CH_GYRO ? " gyro" : "",
		     ch & MOTION_CH_ACCEL ? " accelerometer" : "", ch ? "" : " nothing to aim with");
		motion_init(&in.motion.m);
	}
	snprintf(in.motion.id, sizeof(in.motion.id), "%s", id);
	snprintf(in.motion.name, sizeof(in.motion.name), "%s", d->name ? d->name : "");
	in.motion.channels = ch;
	/* no gyro: the one made from gravity, as noisy as the accelerometer makes it */
	motion_set_sensor(&in.motion.m, ch,
			  ch & MOTION_CH_GYRO ? d->gyro_noise
					      : motion_synth_setup(&in.motion.synth, d->accel_noise,
								   d->rate_hz),
			  d->accel_noise);
	/* its calibration; the same sensor (its noises, rate or magnetometer
	 * told anew) keeps its own and the zero measured since */
	if (other)
		cal_apply();
}

void input_motion_gap(void)
{
	/* the reader's word: what goes on from sample to sample starts anew */
	motion_synth_reset(&in.motion.synth);
	motion_gap(&in.motion.m);
}

void input_report_motion(const float gyro[3], const float accel[3], float dt)
{
	static const float none[3];
	float made[3];

	if (in.motion.id[0] && !in.motion.channels)
		return;		/* nothing to aim with */
	if (in.motion.id[0] && !(in.motion.channels & MOTION_CH_ACCEL))
		accel = none;
	if (in.motion.id[0] && !(in.motion.channels & MOTION_CH_GYRO)) {
		motion_synth_gyro(&in.motion.synth, accel, dt, made);
		gyro = made;
	}
	motion_feed(&in.motion.m, gyro, accel, dt);
	if (in.motion.cb)
		in.motion.cb(gyro, accel, dt, in.motion.ud);
}

void input_report_motion_end(void)
{
	struct gp_event ev = { .type = GP_EV_MOTION };

	motion_take(&in.motion.m, &ev.mx, &ev.my);
	ev.mx *= in.motion.tune.sensitivity * (in.motion.tune.invert_x ? -1 : 1);
	ev.my *= in.motion.tune.sensitivity * (in.motion.tune.invert_y ? -1 : 1);
	if ((ev.mx != 0 || ev.my != 0) && in.cb)
		in.cb(&ev, in.ud);
}

void input_motion_info(struct input_motion_info *mi)
{
	const struct motion *m = &in.motion.m;

	*mi = (struct input_motion_info){
		.present = in.motion.present, .rate_hz = in.motion.rate_hz,
		.bias_known = m->bias_known, .still = m->still, .channels = m->channels,
		.axes_set = m->cal.axes_set && (m->cal.up_set || (m->channels & MOTION_CH_ACCEL)),
		.rate_x = in.motion.present ? m->rate_x : 0, .rate_y = in.motion.present ? m->rate_y : 0,
	};
	motion_can_aim(m, &mi->aim_x, &mi->aim_y);
	snprintf(mi->name, sizeof(mi->name), "%s", in.motion.name);
}

const struct motion *input_motion(void)
{
	return &in.motion.m;
}

void input_motion_listen(input_motion_cb cb, void *ud)
{
	in.motion.cb = cb;
	in.motion.ud = ud;
}

bool input_motion_calibration(struct motion_cal *c)
{
	*c = in.motion.m.cal;
	return in.motion.cal_set;
}

void input_set_motion_calibration(const struct motion_cal *c)
{
	if (in.motion.id[0])
		cal_store(in.motion.id, c);
	cal_apply();
}

uint32_t input_buttons(void)
{
	return in.state;
}

uint32_t input_buttons_physical(void)
{
	return in.phys | in.pads;
}

float input_axis(enum gp_axis a)
{
	return a >= 0 && a < GP_AXIS_COUNT ? in.axes[a] : 0;
}

static int8_t pad_as[GP_COUNT];
static bool pad_as_known;

void input_pad_as_set(const int8_t as[GP_COUNT])
{
	pad_as_known = as != NULL;
	if (as)
		memcpy(pad_as, as, sizeof(pad_as));
}

enum gp_button input_pad_as(enum gp_button b)
{
	if (b < 0 || b >= GP_COUNT)
		return GP_NONE;
	return pad_as_known ? (enum gp_button)pad_as[b] : b;
}

void input_declare(uint32_t buttons, uint32_t axes)
{
	in.buttons_present |= buttons;
	in.axes_present |= axes;
}

uint32_t input_buttons_present(void)
{
	return in.buttons_present;
}

uint32_t input_axes_present(void)
{
	return in.axes_present;
}

/* ---- keyboards and mice ------------------------------------------------ */

static const struct { uint16_t code; enum gp_button button; } key_buttons[] = {
	{ KEY_UP, GP_UP }, { KEY_DOWN, GP_DOWN }, { KEY_LEFT, GP_LEFT }, { KEY_RIGHT, GP_RIGHT },
	{ KEY_ENTER, GP_A }, { KEY_KPENTER, GP_A }, { KEY_ESC, GP_B }, { KEY_BACKSPACE, GP_B },
	{ KEY_SPACE, GP_X }, { KEY_TAB, GP_Y },
	{ KEY_PAGEUP, GP_L1 }, { KEY_PAGEDOWN, GP_R1 },
	{ KEY_F1, GP_F1 }, { KEY_F2, GP_F2 }, { KEY_F3, GP_F3 },
	{ KEY_F4, GP_F4 }, { KEY_F5, GP_F5 }, { KEY_F6, GP_F6 },
	{ KEY_VOLUMEUP, GP_VOL_UP }, { KEY_VOLUMEDOWN, GP_VOL_DOWN },
};

enum gp_button input_key_button(unsigned code)
{
	for (size_t i = 0; i < sizeof(key_buttons) / sizeof(key_buttons[0]); i++)
		if (key_buttons[i].code == code)
			return key_buttons[i].button;
	return GP_NONE;
}

void input_set_raw_query(bool (*raw)(bool mouse))
{
	in.raw_query = raw;
}

static bool raw_now(bool mouse)
{
	return in.raw_query && in.raw_query(mouse);
}

#define BIT_SET(a, i) ((a)[(i) / 8] |= 1u << ((i) % 8))
#define BIT_CLR(a, i) ((a)[(i) / 8] &= ~(1u << ((i) % 8)))
#define BIT_GET(a, i) ((a)[(i) / 8] >> ((i) % 8) & 1u)

void input_report_key(unsigned code, bool pressed)
{
	struct gp_event ev = { .type = GP_EV_KEY, .code = (int)code, .pressed = pressed };
	enum gp_button b = input_key_button(code);

	if (code >= KEY_SLOTS)
		return;
	if (pressed) {
		if (raw_now(false)) {
			BIT_SET(in.key_raw, code);
			if (in.cb)
				in.cb(&ev, in.ud);
		} else if (b != GP_NONE) {
			BIT_SET(in.key_btn, code);
			input_report_button(b, true);
		}
		return;
	}
	if (BIT_GET(in.key_raw, code)) {
		BIT_CLR(in.key_raw, code);
		if (in.cb)
			in.cb(&ev, in.ud);
	}
	if (BIT_GET(in.key_btn, code)) {
		BIT_CLR(in.key_btn, code);
		input_report_button(b, false);
	}
}

void input_report_mouse_button(int button, bool pressed)
{
	struct gp_event ev = { .type = GP_EV_MOUSE_BUTTON, .code = button, .pressed = pressed };

	if (button < 0 || button > 7)
		return;
	if (pressed) {
		if (!raw_now(true))
			return;
		in.mouse_raw |= 1u << button;
	} else if (in.mouse_raw & 1u << button) {
		in.mouse_raw &= ~(1u << button);
	} else {
		return;
	}
	if (in.cb)
		in.cb(&ev, in.ud);
}

void input_report_mouse_move(int dx, int dy, int wheel)
{
	struct gp_event ev = { .type = GP_EV_MOUSE_MOVE, .dx = dx, .dy = dy, .wheel = wheel };

	if ((dx || dy || wheel) && raw_now(true) && in.cb)
		in.cb(&ev, in.ud);
}
