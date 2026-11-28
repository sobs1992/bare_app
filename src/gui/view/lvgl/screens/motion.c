/*
 * Motion sensor (SCREEN_MOTION, Settings > Games): whether the sensor is
 * plugged in, which chip it is and how fast it samples, whether the gyro's zero (only
 * while not measured) and up and down are known, and a cross in a box that follows the device's turns
 * (GP_EV_MOTION) as a game's view would, MOTION_BOX_DEG across.
 *
 * A calibrates (core/motion.h): the device lies still for CAL_STILL_MS
 * (the gyro's zero), then is picked up and held as in a game; once held
 * steady its top is tilted towards the player by CAL_TILT_DEG, which gives
 * the device's right in the sensor's axes (up and down). A sensor without an
 * accelerometer is then turned to the left by as much: its vertical (left
 * and right). One without a gyro does the same with the gyro core/input
 * makes from gravity, without the first step (that gyro has no zero). What
 * the sensor lacks is said under its state. The result goes
 * to core/input and is saved with the sticks' calibration, as the
 * calibration of this sensor (another one plugged in has its own). X puts the
 * cross back in the middle (on a row whose value is not the default: sets
 * it back, invariant 10), Y removes the calibration, B leaves (or stops a
 * calibration).
 *
 * Over the state, the sensor's tune for every game (core/input
 * input_motion_tune): the sensitivity and each axis inverted or not. Up
 * and Down choose a row, Left and Right change it at once (the cross shows
 * it); it is saved with the calibration when the screen closes. A value
 * other than the default has a dot before it; the hint line at the bottom
 * says what the row chosen is for (invariant 11).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/motion.h"
#include "gui/action.h"

#define BOX_CELLS 9		/* the cross's box, square, at most the body's height */
#define CROSS_PX 18		/* of the 480x320 layout (ui_px()) */
#define MOTION_BOX_DEG 40.0f	/* the box from edge to edge */
#define STATUS_MS 250
#define CAL_STILL_MS 1500
#define CAL_PICKED_DPS 25.0f	/* faster: picked up */
#define CAL_STEADY_DPS 8.0f	/* slower for CAL_STEADY_MS: held as in a game */
#define CAL_STEADY_MS 400
#define CAL_TILT_DEG 25.0f
/* the column's spacing (ui_px()): all of it fits the OGA's 480x320 */
#define ROW_GAP 4
#define TUNE_PAD 4

enum cal_step { CAL_OFF, CAL_STILL, CAL_PICK_UP, CAL_STEADY, CAL_TILT, CAL_TURN };
enum tune_row { TUNE_SENS, TUNE_INVERT_X, TUNE_INVERT_Y, TUNE_ROWS };

struct motion_screen {
	lv_obj_t *box, *cross, *status, *chan, *zero, *axes, *note, *bar, *footer, *hint;
	lv_obj_t *tune;		/* the rows */
	/* the state's lines that say something (on_timer()); show_step() shows
	 * them unless a calibration takes their place */
	bool want_chan, want_zero, want_axes;
	int32_t half;		/* of the box */
	lv_timer_t *timer;
	float x, y;		/* the cross: degrees from the middle */
	enum cal_step step;
	struct motion_rec rec;
	float bias[3];
	float right[3];		/* found by the tilt */
	float step_s;		/* seconds of samples in this step */
	struct input_motion_info shown;
	bool shown_valid;
	lv_obj_t *rows[TUNE_ROWS], *values[TUNE_ROWS];
	int sel;		/* enum tune_row chosen */
	bool tuned;		/* changed: saved when the screen closes */
};

static void scroll_column(struct motion_screen *m);

/* The row's value is not the default (1.0, not inverted) */
static bool tune_changed(int row)
{
	struct input_motion_tune t;

	input_motion_tune(&t);
	if (row == TUNE_SENS)
		return lrintf(t.sensitivity * 10) != 10;
	return row == TUNE_INVERT_X ? t.invert_x : t.invert_y;
}

static void tune_reset(int row)
{
	struct input_motion_tune t;

	input_motion_tune(&t);
	if (row == TUNE_SENS)
		t.sensitivity = 1.0f;
	else if (row == TUNE_INVERT_X)
		t.invert_x = false;
	else
		t.invert_y = false;
	input_set_motion_tune(&t);
}

/*
 * What the column shows: the rows, the sensor's state, then the note; while
 * calibrating only the note (what to do) and its progress, at the top: a
 * small screen (the OGA's 480x320) has no room under the rest for them.
 */
static void show_step(struct motion_screen *m)
{
	bool cal = m->step != CAL_OFF;

	static const enum str_id hints[TUNE_ROWS] = {
		S_MOTION_HINT_SENS, S_MOTION_HINT_INVERT_X, S_MOTION_HINT_INVERT_Y,
	};

	if (cal)
		footer_set(m->footer, "B", tr(S_CANCEL), NULL);
	else
		/* the hints never cut (B-1's review): one word each, no arrows
		 * (the rows' values change by Left, Right as everywhere) */
		footer_set(m->footer, "A", tr(S_CALIBRATE),
			   "X", tr(tune_changed(m->sel) ? S_DEFAULT : S_MOTION_CENTRE), "Y",
			   tr(S_MOTION_CAL_CLEAR), "B", tr(S_BACK), NULL);
	ui_hint_set(m->hint, cal ? "" : tr(hints[m->sel]));
	lv_obj_set_hidden(m->tune, cal);
	lv_obj_set_hidden(m->status, cal);
	lv_obj_set_hidden(m->chan, cal || !m->want_chan);
	lv_obj_set_hidden(m->zero, cal || !m->want_zero);
	lv_obj_set_hidden(m->axes, cal || !m->want_axes);
	scroll_column(m);
}

static void show_tune(struct motion_screen *m)
{
	struct input_motion_tune t;
	int tenths;
	bool inv;

	char text[16];

	input_motion_tune(&t);
	tenths = (int)lrintf(t.sensitivity * 10);
	lv_snprintf(text, sizeof(text), "%d.%d\xc3\x97", tenths / 10, tenths % 10);
	ui_set_value(m->values[TUNE_SENS], text, tune_changed(TUNE_SENS));
	lv_obj_set_style_text_color(m->values[TUNE_SENS], ui_value_color(UI_ROW_CHOICE), 0);
	for (int r = TUNE_INVERT_X; r <= TUNE_INVERT_Y; r++) {
		inv = r == TUNE_INVERT_X ? t.invert_x : t.invert_y;
		ui_set_value(m->values[r], tr(inv ? S_ON : S_OFF), inv);
		lv_obj_set_style_text_color(m->values[r], ui_value_color(UI_ROW_CHOICE), 0);
	}
}

/*
 * The column scrolled: to its top while calibrating (the note is first);
 * otherwise the row chosen in view and, on the last row, as much of the
 * state under the rows as fits with it (lines too long for a small screen)
 */
static void scroll_column(struct motion_screen *m)
{
	lv_obj_t *col = lv_obj_get_parent(m->tune);
	uint32_t n = lv_obj_get_child_count(col);

	lv_obj_update_layout(col);
	if (m->step != CAL_OFF) {
		lv_obj_scroll_to_y(col, 0, LV_ANIM_OFF);
		ui_list_show(col, lv_obj_get_child(col, 0));
		return;
	}
	/* a list: whole rows; the last row with the state under it if it fits */
	if (m->sel == TUNE_ROWS - 1 && n)
		ui_list_show(col, lv_obj_get_child(col, (int32_t)n - 1));
	ui_list_show(col, m->rows[m->sel]);
}

static void select_row(struct motion_screen *m, int sel)
{
	lv_obj_remove_state(m->rows[m->sel], LV_STATE_FOCUSED);
	m->sel = (sel + TUNE_ROWS) % TUNE_ROWS;
	lv_obj_add_state(m->rows[m->sel], LV_STATE_FOCUSED);
	show_step(m);	/* its hints (and the column scrolled) */
}

/* Left (dir -1) or Right (+1) on the row chosen */
static void change_tune(struct motion_screen *m, int dir)
{
	struct input_motion_tune t;

	input_motion_tune(&t);
	if (m->sel == TUNE_SENS)
		t.sensitivity += dir * 0.1f;
	else if (m->sel == TUNE_INVERT_X)
		t.invert_x = !t.invert_x;
	else
		t.invert_y = !t.invert_y;
	input_set_motion_tune(&t);
	m->tuned = true;
	show_tune(m);
	show_step(m);	/* X: "Reset" while it is not the default */
}

static void place_cross(struct motion_screen *m)
{
	int32_t half = m->half, c = ui_px(CROSS_PX) / 2;
	float k = 2 * half / MOTION_BOX_DEG;

	m->x = fmaxf(-MOTION_BOX_DEG / 2, fminf(MOTION_BOX_DEG / 2, m->x));
	m->y = fmaxf(-MOTION_BOX_DEG / 2, fminf(MOTION_BOX_DEG / 2, m->y));
	lv_obj_set_pos(m->cross, half + (int32_t)lrintf(m->x * k) - c, half + (int32_t)lrintf(m->y * k) - c);
}

static void set_note(struct motion_screen *m, enum str_id id, lv_color_t color)
{
	lv_label_set_text(m->note, id < S_COUNT ? tr(id) : "");
	lv_obj_set_hidden(m->note, id >= S_COUNT);	/* no empty line */
	lv_obj_set_style_text_color(m->note, color, 0);
}

static void show_progress(struct motion_screen *m, float part)
{
	if (part < 0) {
		lv_obj_set_hidden(m->bar, true);
		return;
	}
	lv_obj_set_hidden(m->bar, false);
	lv_bar_set_value(m->bar, (int32_t)lrintf(fminf(part, 1) * 100), LV_ANIM_OFF);
}

static void cal_stop(struct motion_screen *m, enum str_id note, lv_color_t color)
{
	input_motion_listen(NULL, NULL);
	m->step = CAL_OFF;
	show_progress(m, -1);
	set_note(m, note, color);
	show_step(m);
}

static bool has_accel(void)
{
	return input_motion()->channels & MOTION_CH_ACCEL;
}

static void cal_save(struct motion_screen *m, const float *up)
{
	struct motion_cal c = { .bias_set = true, .axes_set = true };

	for (int k = 0; k < 3; k++) {
		c.bias[k] = m->bias[k];
		c.right[k] = m->right[k];
	}
	if (up) {
		c.up_set = true;
		for (int k = 0; k < 3; k++)
			c.up[k] = up[k];
	}
	input_set_motion_calibration(&c);
	input_save_calibration();
	m->x = m->y = 0;
	place_cross(m);
	cal_stop(m, S_COUNT, UI_COLOR_DIM);	/* the rows again, no note */
	ui_note(LV_SYMBOL_OK, UI_NOTE_OK, tr(S_MOTION_CAL_DONE));
}

/* The tilt done: the right; without an accelerometer the turn comes next */
static void cal_tilted(struct motion_screen *m)
{
	if (!motion_rec_right(&m->rec, m->right)) {
		/* turned about "up": a turn, not the tilt asked for */
		m->step = CAL_PICK_UP;
		m->step_s = 0;
		set_note(m, S_MOTION_CAL_TURNED, UI_COLOR_WARN);
		show_progress(m, 0);
		return;
	}
	if (has_accel()) {
		cal_save(m, NULL);
		return;
	}
	motion_rec_tilt_begin(&m->rec, m->right);	/* the turn less the tilt */
	m->step = CAL_TURN;
	m->step_s = 0;
	set_note(m, S_MOTION_CAL_TURN, lv_color_white());
	show_progress(m, 0);
}

/* The turn done (no accelerometer): the vertical */
static void cal_turned(struct motion_screen *m)
{
	float up[3];

	if (!motion_rec_right(&m->rec, up)) {
		motion_rec_tilt_begin(&m->rec, m->right);	/* tilted again: once more */
		set_note(m, S_MOTION_CAL_TILTED, UI_COLOR_WARN);
		show_progress(m, 0);
		return;
	}
	cal_save(m, up);
}

/* Each sample while calibrating (core/input calls it) */
static void on_sample(const float gyro[3], const float accel[3], float dt, void *ud)
{
	struct motion_screen *m = ud;
	float g[3], speed;
	int k;

	for (k = 0; k < 3; k++)
		g[k] = gyro[k] - m->bias[k];
	speed = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
	m->step_s += dt;
	switch (m->step) {
	case CAL_STILL:
		if (!motion_rec_still(&m->rec, gyro, accel)) {
			motion_rec_begin(&m->rec);	/* it moved: again */
			m->step_s = 0;
		}
		show_progress(m, m->step_s * 1000 / CAL_STILL_MS);
		if (m->step_s * 1000 >= CAL_STILL_MS && motion_rec_bias(&m->rec, m->bias)) {
			m->step = CAL_PICK_UP;
			m->step_s = 0;
			set_note(m, S_MOTION_CAL_TILT, lv_color_white());
			show_progress(m, 0);
		}
		break;
	case CAL_PICK_UP:
		if (speed > CAL_PICKED_DPS) {
			m->step = CAL_STEADY;
			m->step_s = 0;
		}
		break;
	case CAL_STEADY:
		if (speed > CAL_STEADY_DPS)
			m->step_s = 0;
		else if (m->step_s * 1000 >= CAL_STEADY_MS) {
			const struct motion *mo = input_motion();
			static const float none[3];

			if (has_accel() && !mo->up_set)
				break;
			/* the tilt less any turn about gravity, if there is one */
			motion_rec_tilt_begin(&m->rec, has_accel() ? mo->up : none);
			m->step = CAL_TILT;
			m->step_s = 0;
		}
		break;
	case CAL_TILT: {
		float deg = motion_rec_tilt(&m->rec, gyro, m->bias, dt);

		show_progress(m, deg / CAL_TILT_DEG);
		if (deg >= CAL_TILT_DEG)
			cal_tilted(m);
		break;
	}
	case CAL_TURN: {
		float deg = motion_rec_tilt(&m->rec, gyro, m->bias, dt);

		show_progress(m, deg / CAL_TILT_DEG);
		if (deg >= CAL_TILT_DEG)
			cal_turned(m);
		break;
	}
	case CAL_OFF:
	default:
		break;
	}
}

static void cal_start(struct motion_screen *m)
{
	struct input_motion_info mi;

	input_motion_info(&mi);
	if (!mi.present || !mi.channels)
		return;		/* nothing to calibrate */
	motion_rec_begin(&m->rec);
	m->step_s = 0;
	if (!(mi.channels & MOTION_CH_GYRO)) {
		/* a gyro made from gravity has no zero: straight to the tilt */
		memset(m->bias, 0, sizeof(m->bias));
		m->step = CAL_PICK_UP;
		set_note(m, S_MOTION_CAL_TILT, lv_color_white());
		show_progress(m, 0);
		show_step(m);
		input_motion_listen(on_sample, m);
		return;
	}
	m->step = CAL_STILL;
	set_note(m, S_MOTION_CAL_STILL, lv_color_white());
	show_progress(m, 0);
	show_step(m);
	input_motion_listen(on_sample, m);
}

static void on_input(const struct gp_event *ev, void *ud)
{
	struct motion_screen *m = ud;

	if (ev->type == GP_EV_MOTION) {
		if (m->step == CAL_OFF) {
			m->x += ev->mx;
			m->y += ev->my;
			place_cross(m);
		}
		return;
	}
	if (ev->type != GP_EV_BUTTON || !ev->pressed)
		return;
	if (m->step == CAL_OFF && (ev->code == GP_UP || ev->code == GP_DOWN)) {
		select_row(m, m->sel + (ev->code == GP_DOWN ? 1 : -1));
		return;
	}
	if (m->step == CAL_OFF && (ev->code == GP_LEFT || ev->code == GP_RIGHT)) {
		/* the sensitivity steps on while held, a switch once a press */
		if (!ev->repeat || m->sel == TUNE_SENS)
			change_tune(m, ev->code == GP_RIGHT ? 1 : -1);
		return;
	}
	if (ev->repeat)
		return;
	if (m->step != CAL_OFF) {
		if (ev->code == GP_B)
			cal_stop(m, S_COUNT, UI_COLOR_DIM);	/* as before it: no note */
		return;
	}
	switch (ev->code) {
	case GP_A:
		cal_start(m);
		break;
	case GP_X:
		if (tune_changed(m->sel)) {
			tune_reset(m->sel);	/* invariant 10 */
			m->tuned = true;
			show_tune(m);
			show_step(m);
			break;
		}
		m->x = m->y = 0;
		place_cross(m);
		break;
	case GP_Y:
		input_set_motion_calibration(NULL);
		input_save_calibration();
		ui_note(LV_SYMBOL_OK, UI_NOTE_OK, tr(S_MOTION_CAL_NONE));
		break;
	case GP_B:
		gui_action_post(ACT_BACK, 0);
		break;
	default:
		break;
	}
}

static lv_obj_t *line_new(lv_obj_t *parent)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_width(l, LV_PCT(100));
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	lv_label_set_text(l, "");
	return l;
}

/* The sensor's state, as often as STATUS_MS */
static void on_timer(lv_timer_t *t)
{
	struct motion_screen *m = lv_timer_get_user_data(t);
	struct input_motion_info mi;

	input_motion_info(&mi);
	if (m->shown_valid && mi.present == m->shown.present && mi.bias_known == m->shown.bias_known &&
	    mi.axes_set == m->shown.axes_set && fabsf(mi.rate_hz - m->shown.rate_hz) < 1 &&
	    !strcmp(mi.name, m->shown.name) && mi.channels == m->shown.channels &&
	    mi.aim_x == m->shown.aim_x && mi.aim_y == m->shown.aim_y)
		return;
	m->shown = mi;
	m->shown_valid = true;
	if (!mi.present) {
		lv_label_set_text(m->status, tr(S_MOTION_NONE));
		lv_obj_set_style_text_color(m->status, UI_COLOR_WARN, 0);
		m->want_chan = m->want_zero = m->want_axes = false;
		if (m->step != CAL_OFF)
			cal_stop(m, S_COUNT, UI_COLOR_DIM);
		else
			show_step(m);
		return;
	}
	lv_label_set_text_fmt(m->status, tr(S_MOTION_RATE_FMT), mi.name[0] ? mi.name : "?",
			      (int)lrintf(mi.rate_hz));
	lv_obj_set_style_text_color(m->status, UI_COLOR_ON, 0);
	/* what the sensor lacks */
	m->want_chan = mi.channels != (MOTION_CH_GYRO | MOTION_CH_ACCEL);
	lv_label_set_text(m->chan, tr(!mi.channels ? S_MOTION_NO_AIM
				       : !(mi.channels & MOTION_CH_GYRO) ? S_MOTION_NO_GYRO
				       : S_MOTION_NO_ACCEL));
	lv_obj_set_style_text_color(m->chan, UI_COLOR_WARN, 0);
	/* only while it is not: nothing to do once it is (no room on the OGA) */
	m->want_zero = (mi.channels & MOTION_CH_GYRO) && !mi.bias_known;
	m->want_axes = mi.channels;
	lv_label_set_text(m->zero, tr(mi.bias_known ? S_MOTION_ZERO_OK : S_MOTION_ZERO_WAIT));
	lv_obj_set_style_text_color(m->zero, mi.bias_known ? UI_COLOR_DIM : UI_COLOR_WARN, 0);
	lv_label_set_text(m->axes, tr(mi.axes_set ? S_MOTION_AXES_OK
				      : mi.aim_x ? S_MOTION_AXES_NONE : S_MOTION_AXES_NEEDED));
	lv_obj_set_style_text_color(m->axes, mi.axes_set ? UI_COLOR_DIM : UI_COLOR_WARN, 0);
	show_step(m);
}

static lv_obj_t *cross_new(lv_obj_t *box)
{
	int32_t size = ui_px(CROSS_PX), w = LV_MAX(ui_px(3), 2);
	lv_obj_t *cross = lv_obj_create(box), *bar;

	lv_obj_remove_style_all(cross);
	lv_obj_set_size(cross, size, size);
	lv_obj_set_scrollable(cross, false);
	for (int i = 0; i < 2; i++) {
		bar = lv_obj_create(cross);
		lv_obj_remove_style_all(bar);
		lv_obj_set_size(bar, i ? w : size, i ? size : w);
		lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(bar, UI_COLOR_ACCENT, 0);
		lv_obj_center(bar);
	}
	return cross;
}

static void *motion_screen_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct motion_screen *m = calloc(1, sizeof(*m));
	int32_t side;
	lv_obj_t *scr, *body, *col;
	lv_area_t a;

	(void)parent;
	if (!m)
		return NULL;
	ui_body_area(&a);
	scr = console_screen(LV_SYMBOL_GPS, tr(S_MOTION));
	m->footer = footer_create(scr);
	body = screen_body(scr);
	m->hint = ui_hint_create(scr, body);
	side = LV_MIN(BOX_CELLS * ui_cell(), lv_obj_get_style_height(body, 0));
	m->half = side / 2;
	lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_column(body, ui_cell(), 0);

	m->box = lv_obj_create(body);
	lv_obj_remove_style_all(m->box);
	lv_obj_set_size(m->box, side, side);
	lv_obj_set_style_border_width(m->box, 1, 0);
	lv_obj_set_style_border_color(m->box, UI_COLOR_LINE, 0);
	lv_obj_set_style_radius(m->box, ui_px(6), 0);
	lv_obj_set_scrollable(m->box, false);
	m->cross = cross_new(m->box);
	place_cross(m);

	col = lv_obj_create(body);
	lv_obj_remove_style_all(col);
	lv_obj_set_height(col, LV_PCT(100));
	lv_obj_set_flex_grow(col, 1);
	lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(col, ui_px(ROW_GAP), 0);
	lv_obj_set_style_pad_right(col, ui_px(8), 0);	/* the bar */
	ui_list(col);
	{
		static const enum str_id names[TUNE_ROWS] = { S_SENSITIVITY, S_GYRO_INVERT_X,
							       S_GYRO_INVERT_Y };
		lv_obj_t *rows = lv_obj_create(col), *label;

		lv_obj_remove_style_all(rows);
		lv_obj_set_size(rows, LV_PCT(100), LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(rows, LV_FLEX_FLOW_COLUMN);
		lv_obj_set_scrollable(rows, false);
		ui_list_section(rows);
		m->tune = rows;
		for (int r = 0; r < TUNE_ROWS; r++) {
			lv_obj_t *o = lv_obj_create(rows);

			lv_obj_remove_style_all(o);
			lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
			lv_obj_set_style_pad_hor(o, ui_cell() / 2, 0);
			lv_obj_set_style_pad_ver(o, ui_px(TUNE_PAD), 0);
			lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0);
			lv_obj_set_style_border_width(o, 1, 0);
			lv_obj_set_style_border_color(o, UI_COLOR_LINE, 0);
			lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
			lv_obj_set_flex_align(o, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
					      LV_FLEX_ALIGN_CENTER);
			lv_obj_set_scrollable(o, false);
			console_focus_box(o);
			label = lv_label_create(o);
			lv_label_set_text(label, tr(names[r]));
			m->values[r] = lv_label_create(o);
			m->rows[r] = o;
		}
		show_tune(m);
		lv_obj_add_state(m->rows[0], LV_STATE_FOCUSED);
	}
	m->status = line_new(col);
	m->chan = line_new(col);
	m->zero = line_new(col);
	m->axes = line_new(col);
	m->note = line_new(col);
	m->bar = lv_bar_create(col);
	lv_obj_set_size(m->bar, LV_PCT(100), ui_px(8));
	lv_bar_set_range(m->bar, 0, 100);
	lv_obj_set_style_bg_color(m->bar, UI_COLOR_LINE, LV_PART_MAIN);
	lv_obj_set_style_bg_color(m->bar, UI_COLOR_ACCENT, LV_PART_INDICATOR);
	show_progress(m, -1);
	set_note(m, S_COUNT, UI_COLOR_DIM);	/* the hint line says what the rows are for */

	m->timer = lv_timer_create(on_timer, STATUS_MS, m);
	on_timer(m->timer);
	view_input_grab(on_input, m);
	*root = scr;
	return m;
}

static void motion_screen_deinit(void *self)
{
	struct motion_screen *m = self;

	input_motion_listen(NULL, NULL);
	view_input_release(m);
	lv_timer_delete(m->timer);
	if (m->tuned)
		input_save_calibration();
	free(m);
}

const struct widget_ops motion_screen = {
	.name = "motion",
	.init = motion_screen_init,
	.deinit = motion_screen_deinit,
};
