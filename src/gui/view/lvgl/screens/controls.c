/*
 * A game's own controls (SCREEN_CONTROLS, for the game of
 * view_game_selected(); the first row of its options opens it): a row
 * per button of the device the game gets, with the button it is for the
 * game. Left and Right (or A) go through the buttons and "nothing", X sets
 * the row back; the last row sets them all back. Every change is an
 * ACT_SET_CONTROL at once (ctx settings.controls, kept in the config) and
 * counts from the next press, also in a minimised game. Under the buttons
 * a row per axis of each stick the device has: the game gets it inverted
 * or not (A, Left or Right turn it over, X back to not; ACT_SET_INVERT),
 * then the stick's sensitivity for the game (50..200 %, Left and Right by
 * 5 %, X back to 100 %; ACT_SET_STICK_SENS; on top of the device's own of
 * the input test).
 * The device drawn at the left (widgets/padmap.c, B7; B-2's review 4: the
 * list a narrow column at the right, LIST_PART of the body, the drawing
 * and its labels the rest): on a big screen each of its controls says
 * what it does in the game beside it (game_control_label() of the button
 * it gives the game, the stick's own), what bare_app keeps (the minimise
 * button, the quick menu, the volume) in grey; a change of a row changes
 * its label at once. The control of the row in focus is lit. The rows'
 * names are short and never cut (a stick's and the gyro's under a caption
 * of their group: "Left stick" / "X inverted", "Y inverted", "Speed"), a
 * value may end in dots. The hint line at the bottom
 * (invariant 11) says what the row in focus is for, whole (on a small
 * screen the drawing has no labels: there it says the action). A value other than the default (the device's button for
 * itself, not inverted, 100 %, the game's gyro) has a dot before it, and X
 * (only there) sets it back (invariant 10).
 *
 * With the motion sensor in the build two rows more: gyro aiming on or off
 * for the game (A, Left or Right; X back to the game's default) and its
 * sensitivity (Left and Right, X back to the default); ACT_SET_GYRO.
 *
 * Not in the list: what bare_app keeps before the game sees it (the power
 * and volume keys, the quit combo, the game's minimise button, L2 and R2
 * of a game that leaves them for the volume).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "games/game.h"
#include "gui/action.h"

#define NAME_CELLS 3		/* the device's button */
#define LIST_PART 30		/* percent of the body's width: the list, with labels (round 2: the device larger) */

struct controls {
	struct game_ref game;
	char key[GAME_KEY_SIZE];
	lv_obj_t *list, *footer, *reset, *hint, *pad;	/* pad: the drawing */
	lv_obj_t *rows[GP_COUNT], *values[GP_COUNT];
	int8_t shown[GP_COUNT];		/* the button shown in each row, -2 nothing yet */
	lv_obj_t *axis_rows[GP_AXIS_COUNT], *axis_values[GP_AXIS_COUNT];
	int8_t axis_shown[GP_AXIS_COUNT];	/* inverted shown: 1, 0, -1 nothing yet */
	lv_obj_t *stick_rows[INPUT_STICKS], *stick_values[INPUT_STICKS];
	int stick_shown[INPUT_STICKS];		/* percent shown, -1 nothing yet */
	lv_obj_t *gyro_row, *gyro_value, *sens_row, *sens_value;
	int gyro_shown, sens_shown;	/* -10: nothing yet */
	bool gyro_default;		/* game_gyro() */
	struct gp_remap map;		/* the game's, as the context says */
	lv_group_t *group;		/* the screen's */
};

/* What a button can be for the game, in the order Left and Right go */
static bool target_ok(int b)
{
	return b == GP_NONE || (b >= 0 && b < GP_COUNT && b != GP_VOL_UP && b != GP_VOL_DOWN &&
				b != GP_POWER);
}

static int next_target(int b, int dir)
{
	/* GP_NONE (-1) after the last button and before the first */
	do {
		b += dir;
		if (b >= GP_COUNT)
			b = GP_NONE;
		else if (b < GP_NONE)
			b = GP_COUNT - 1;
	} while (!target_ok(b));
	return b;
}

static int row_axis(struct controls *c, lv_obj_t *row)
{
	int a;

	for (a = 0; a < GP_AXIS_COUNT; a++)
		if (c->axis_rows[a] == row)
			return a;
	return -1;
}

static int row_stick(struct controls *c, lv_obj_t *row)
{
	int s;

	for (s = 0; s < INPUT_STICKS; s++)
		if (c->stick_rows[s] == row)
			return s;
	return -1;
}

static int row_button(struct controls *c, lv_obj_t *row)
{
	int b;

	for (b = 0; b < GP_COUNT; b++)
		if (c->rows[b] == row)
			return b;
	return -1;
}

static const char *what(const struct controls *c, int ctl);
static bool gyro_on(const struct controls *c);

/* The row's value is not its default (invariant 10) */
static bool changed(const struct controls *c, lv_obj_t *row)
{
	for (int b = 0; b < GP_COUNT; b++)
		if (c->rows[b] == row)
			return c->map.to[b] != b;
	for (int a = 0; a < GP_AXIS_COUNT; a++)
		if (c->axis_rows[a] == row)
			return (c->map.invert & GP_BIT(a)) != 0;
	for (int s = 0; s < INPUT_STICKS; s++)
		if (c->stick_rows[s] == row)
			return c->map.stick_sens[s] != GP_STICK_SENS_DEFAULT;
	if (row && row == c->gyro_row)
		return c->map.gyro != GP_GYRO_GAME;
	if (row && row == c->sens_row)
		return c->map.gyro_sens != GP_GYRO_SENS_DEFAULT;
	return false;
}

/* What the row in focus is for, whole (the row's own is cut) */
static const char *hint_of(const struct controls *c, lv_obj_t *row)
{
	const char *t = NULL;

	for (int b = 0; b < GP_COUNT; b++)
		if (c->rows[b] == row)
			t = *what(c, c->map.to[b]) ? what(c, c->map.to[b]) : tr(S_CTL_HINT_BUTTON);
	for (int a = 0; a < GP_AXIS_COUNT; a++)
		if (c->axis_rows[a] == row)
			t = tr(S_CTL_HINT_INVERT);
	/* a stick's sensitivity: what the stick does in the game, whole (B-1's
	 * review: nowhere else is it whole); the invert rows say what they do */
	for (int s = 0; s < INPUT_STICKS; s++)
		if (c->stick_rows[s] == row)
			t = *what(c, s ? GAME_STICK_RIGHT : GAME_STICK_LEFT) ? what(c, s ? GAME_STICK_RIGHT : GAME_STICK_LEFT)
									  : tr(S_CTL_HINT_SENS);
	if (row && row == c->gyro_row)
		t = tr(S_CTL_HINT_GYRO);
	if (row && row == c->sens_row)
		t = tr(S_CTL_HINT_GYRO_SENS);
	if (row && row == c->reset)
		t = tr(S_CTL_HINT_RESET);
	return t ? t : "";
}

/* The control of the drawing a row is about: its button, its stick */
static int pad_ctl(struct controls *c, lv_obj_t *row)
{
	int b = row_button(c, row), a = row_axis(c, row), s = row_stick(c, row);

	if (b >= 0)
		return b;
	if (a >= 0)
		return a / 2 ? UI_PADMAP_RSTICK : UI_PADMAP_LSTICK;
	if (s >= 0)
		return s ? UI_PADMAP_RSTICK : UI_PADMAP_LSTICK;
	return -1;
}

static void hints(struct controls *c, lv_obj_t *row)
{
	if (c->pad)
		ui_padmap_focus(c->pad, pad_ctl(c, row));
	if (row && row == c->reset)
		footer_set(c->footer, "B", tr(S_BACK), "A", tr(S_RESET), NULL);
	else if (changed(c, row))
		footer_set(c->footer, "X", tr(S_DEFAULT), "B", tr(S_BACK),
			   LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_CHANGE), NULL);
	else
		footer_set(c->footer, "B", tr(S_BACK), LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_CHANGE), NULL);
	ui_hint_set(c->hint, hint_of(c, row));
}

static void on_focused(lv_event_t *e)
{
	struct controls *c = lv_event_get_user_data(e);

	hints(c, lv_event_get_target_obj(e));	/* the list brings the row in whole */
}

static void set(struct controls *c, int b, int to)
{
	gui_action_post_str_arg(ACT_SET_CONTROL, c->key, ACT_CONTROL_ARG(b, to));
}

static void set_invert(struct controls *c, int a, bool on)
{
	gui_action_post_str_arg(ACT_SET_INVERT, c->key, ACT_INVERT_ARG(a, on));
}

static bool inverted(const struct controls *c, int a)
{
	return c->map.invert & GP_BIT(a);
}

static void set_stick_sens(struct controls *c, int s, int percent)
{
	if (percent >= GP_STICK_SENS_MIN && percent <= GP_STICK_SENS_MAX)
		gui_action_post_str_arg(ACT_SET_STICK_SENS, c->key, ACT_STICK_SENS_ARG(s, percent));
}

static void set_gyro(struct controls *c, int on, int sens)
{
	gui_action_post_str_arg(ACT_SET_GYRO, c->key, ACT_GYRO_ARG(on, sens));
}

static bool gyro_on(const struct controls *c)
{
	return gp_remap_gyro(&c->map, c->gyro_default);
}

static void on_key(lv_event_t *e)
{
	struct controls *c = lv_event_get_user_data(e);
	lv_obj_t *obj = lv_event_get_target_obj(e);
	int b = row_button(c, obj), a = row_axis(c, obj), s = row_stick(c, obj);
	uint32_t key = lv_event_get_key(e);

	if (obj && obj == c->gyro_row) {
		if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT)
			set_gyro(c, !gyro_on(c), 0);
		else if (key == UI_LV_KEY_ALT)
			set_gyro(c, GP_GYRO_GAME, 0);
		return;
	}
	if (obj && obj == c->sens_row) {
		int sens = c->map.gyro_sens;

		if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
			sens += key == LV_KEY_RIGHT ? 1 : -1;
			if (sens >= GP_GYRO_SENS_MIN && sens <= GP_GYRO_SENS_MAX)
				set_gyro(c, GP_GYRO_GAME - 1, sens);
		} else if (key == UI_LV_KEY_ALT) {
			set_gyro(c, GP_GYRO_GAME - 1, GP_GYRO_SENS_DEFAULT);
		}
		return;
	}

	if (s >= 0) {
		if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT)
			set_stick_sens(c, s, c->map.stick_sens[s] +
						     (key == LV_KEY_RIGHT ? 1 : -1) * GP_STICK_SENS_STEP);
		else if (key == UI_LV_KEY_ALT)
			set_stick_sens(c, s, GP_STICK_SENS_DEFAULT);
		return;
	}
	if (a >= 0) {
		if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT)
			set_invert(c, a, !inverted(c, a));
		else if (key == UI_LV_KEY_ALT)
			set_invert(c, a, false);
		return;
	}
	if (b < 0)
		return;
	if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT)
		set(c, b, next_target(c->map.to[b], key == LV_KEY_RIGHT ? 1 : -1));
	else if (key == UI_LV_KEY_ALT)
		set(c, b, b);
}

static void on_click(lv_event_t *e)
{
	struct controls *c = lv_event_get_user_data(e);
	lv_obj_t *obj = lv_event_get_target_obj(e);
	int b = row_button(c, obj), a = row_axis(c, obj);

	if (obj == c->reset)
		gui_action_post_str(ACT_RESET_CONTROLS, c->key);
	else if (obj && obj == c->gyro_row)
		set_gyro(c, !gyro_on(c), 0);
	else if (a >= 0)
		set_invert(c, a, !inverted(c, a));
	else if (b >= 0)
		set(c, b, next_target(c->map.to[b], 1));
}

/* What the game gets of the device */
static uint32_t buttons_listed(struct game_ref g)
{
	const struct platform *pf = view_platform();
	uint32_t present = input_buttons_present();
	enum gp_button minimize = game_minimize_button(g, pf);

	if (!present)
		present = GP_BIT(GP_COUNT) - 1;	/* nothing declared: all */
	present &= ~(GP_BIT(GP_POWER) | GP_BIT(GP_VOL_UP) | GP_BIT(GP_VOL_DOWN));
	if (pf)
		present &= ~pf->quit_combo;
	if (minimize >= 0 && minimize < GP_COUNT)
		present &= ~GP_BIT(minimize);
	if (game_trigger_volume(g, pf))
		present &= ~(GP_BIT(GP_L2) | GP_BIT(GP_R2));
	return present;
}

/* The sticks' axes of the device (none declared: all) */
static uint32_t axes_listed(void)
{
	uint32_t present = input_axes_present();

	return present ? present : GP_BIT(GP_AXIS_COUNT) - 1;
}

/* What control ctl (a button the game gets, a stick) does in the game, "" unknown */
static const char *what(const struct controls *c, int ctl)
{
	const char *l = game_control_label(c->game, ctl, view_platform());

	return l ? l : "";
}

/* A row's name: the rest of it, one line, never cut (B-2's review 4: a cut
 * would show in the check, BARE_APP_UI_CHECK, as "a text cut") */
static lv_obj_t *name_label(lv_obj_t *row)
{
	lv_obj_t *l = lv_label_create(row);

	lv_obj_set_flex_grow(l, 1);
	lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
	lv_obj_set_height(l, lv_font_get_line_height(UI_FONT_MID));
	return l;
}

/* A value at the right of a row: what is left of it, cut with dots */
static lv_obj_t *value_label(lv_obj_t *row)
{
	lv_obj_t *l = lv_label_create(row);

	lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_height(l, lv_font_get_line_height(UI_FONT_MID));
	return l;
}

/* The drawing's labels: what each control does in the game now, what
 * bare_app keeps of them (grey) */
static void pad_labels(struct controls *c)
{
	const struct platform *pf = view_platform();
	enum gp_button minimize = game_minimize_button(c->game, pf);
	bool volume = game_trigger_volume(c->game, pf);

	if (!c->pad)
		return;
	for (int b = 0; b < GP_COUNT; b++) {
		int to = c->map.to[b];

		if (c->rows[b])
			ui_padmap_label(c->pad, b, to == GP_NONE ? ui_button_name(GP_NONE) : what(c, to), false);
		else if ((int)b == (int)minimize)
			ui_padmap_label(c->pad, b, tr(S_PAD_MINIMISE), true);
		else if (pf && (pf->quit_combo & GP_BIT(b)))
			ui_padmap_label(c->pad, b, tr(S_PAD_QUICK), true);
		else if (volume && (b == GP_L2 || b == GP_R2))
			ui_padmap_label(c->pad, b, tr(S_PAD_VOLUME), true);
	}
	ui_padmap_label(c->pad, UI_PADMAP_LSTICK, what(c, GAME_STICK_LEFT), false);
	ui_padmap_label(c->pad, UI_PADMAP_RSTICK, what(c, GAME_STICK_RIGHT), false);
}

static lv_obj_t *row_new(struct controls *c, lv_group_t *group)
{
	lv_obj_t *r = console_row(c->list);

	lv_group_add_obj(group, r);
	lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, c);
	lv_obj_add_event_cb(r, on_click, LV_EVENT_CLICKED, c);
	return r;
}

static void *controls_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct controls *c = calloc(1, sizeof(*c));
	lv_group_t *group = lv_group_get_default();
	char title[160];
	lv_obj_t *scr, *label;
	uint32_t listed;
	int b;

	(void)parent;
	if (!c)
		return NULL;
	c->group = group;
	c->game = view_game_selected();
	game_key(c->game, c->key);
	gp_remap_reset(&c->map);
	memset(c->shown, -2, sizeof(c->shown));
	memset(c->axis_shown, -1, sizeof(c->axis_shown));
	for (b = 0; b < INPUT_STICKS; b++)
		c->stick_shown[b] = -1;
	c->gyro_shown = c->sens_shown = -10;
	snprintf(title, sizeof(title), "%s: %s", tr(S_CONTROLS),
		 c->game.def ? game_title(c->game) : "");
	scr = console_screen(LV_SYMBOL_SHUFFLE, title);
	c->footer = footer_create(scr);
	c->list = screen_body(scr);
	lv_obj_set_style_pad_row(c->list, 0, 0);
	c->hint = ui_hint_create(scr, c->list);
	*root = scr;
	if (!c->game.def) {
		ui_list(c->list);
		return c;
	}
	{
		/* the drawing at the left, the list at the right (B7) */
		uint32_t axes = axes_listed(), present = input_buttons_present();
		int32_t x = lv_obj_get_style_x(c->list, 0), w = lv_obj_get_style_width(c->list, 0);
		int32_t gap = ui_cell() / 2;
		int32_t pad_w = ui_big() ? w - w * LIST_PART / 100 - gap : w * 36 / 100;

		c->pad = ui_padmap_create(scr, present ? present : GP_BIT(GP_COUNT) - 1,
					  axes & (GP_BIT(GP_AXIS_LX) | GP_BIT(GP_AXIS_LY)),
					  axes & (GP_BIT(GP_AXIS_RX) | GP_BIT(GP_AXIS_RY)), ui_big());
		lv_obj_set_pos(c->pad, x, lv_obj_get_style_y(c->list, 0));
		lv_obj_set_size(c->pad, pad_w, lv_obj_get_style_height(c->list, 0));
		lv_obj_set_x(c->list, x + pad_w + gap);
		lv_obj_set_width(c->list, w - pad_w - gap);
	}
	ui_list(c->list);

	listed = buttons_listed(c->game);
	for (b = 0; b < GP_COUNT; b++) {
		lv_obj_t *r;

		if (!(listed & GP_BIT(b)))
			continue;
		r = c->rows[b] = row_new(c, group);
		lv_obj_add_event_cb(r, on_key, LV_EVENT_KEY, c);
		label = lv_label_create(r);
		lv_obj_set_width(label, NAME_CELLS * ui_cell());
		lv_obj_set_style_text_font(label, UI_FONT_MID, 0);
		lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
		lv_label_set_text(label, ui_button_name(b));
		label = lv_label_create(r);
		lv_obj_set_style_text_color(label, UI_COLOR_DIM, 0);
		lv_label_set_text(label, "\xc2\xbb");	/* » */
		c->values[b] = value_label(r);
		lv_obj_set_style_pad_left(c->values[b], ui_cell() / 2, 0);
		lv_obj_set_flex_grow(c->values[b], 1);
	}
	listed = axes_listed();
	for (b = 0; b < GP_AXIS_COUNT; b++) {
		int st = b / 2;
		lv_obj_t *r;

		/* a stick's rows under its group's caption: short names (B-2's
		 * review 4); the hint line says what the row does */
		if (b % 2 == 0 && (listed & (GP_BIT(b) | GP_BIT(b + 1)))) {
			lv_obj_t *text;

			ui_group_create(c->list, &text, NULL);
			lv_label_set_text(text, tr(st ? S_CTL_RSTICK_GROUP : S_CTL_LSTICK_GROUP));
		}
		if (listed & GP_BIT(b)) {
			r = c->axis_rows[b] = row_new(c, group);
			lv_obj_add_event_cb(r, on_key, LV_EVENT_KEY, c);
			label = name_label(r);
			lv_label_set_text(label, tr(b == GP_AXIS_LX || b == GP_AXIS_RX ? S_CTL_X_INVERTED : S_CTL_Y_INVERTED));
			c->axis_values[b] = value_label(r);
		}
		/* after the stick's axes: its sensitivity */
		if (b % 2 == 0 || !(listed & (GP_BIT(b - 1) | GP_BIT(b))))
			continue;
		r = c->stick_rows[st] = row_new(c, group);
		lv_obj_add_event_cb(r, on_key, LV_EVENT_KEY, c);
		label = name_label(r);
		lv_label_set_text(label, tr(S_CTL_SPEED));
		c->stick_values[st] = value_label(r);
	}
#ifdef CONFIG_INPUT_IMU
	{
		float counts;

		c->gyro_default = game_gyro(c->game, &counts);
	}
	{
		lv_obj_t *text;

		ui_group_create(c->list, &text, NULL);
		lv_label_set_text(text, tr(S_CTL_GYRO_GROUP));
	}
	c->gyro_row = row_new(c, group);
	lv_obj_add_event_cb(c->gyro_row, on_key, LV_EVENT_KEY, c);
	label = name_label(c->gyro_row);
	lv_label_set_text(label, tr(S_CTL_AIM));
	c->gyro_value = value_label(c->gyro_row);
	c->sens_row = row_new(c, group);
	lv_obj_add_event_cb(c->sens_row, on_key, LV_EVENT_KEY, c);
	label = name_label(c->sens_row);
	lv_label_set_text(label, tr(S_CTL_SPEED));
	c->sens_value = value_label(c->sens_row);
#endif
	c->reset = row_new(c, group);
	label = name_label(c->reset);
	lv_label_set_text(label, tr(S_CONTROLS_RESET_ALL));
	return c;	/* the hints: when the first row takes the focus */
}

static void controls_update(void *self, const struct gui_ctx *ctx, uint32_t changed)
{
	struct controls *c = self;
	const struct gp_remap *m = ctx_controls(ctx, c->key);
	int b;

	(void)changed;
	if (m)
		c->map = *m;
	else
		gp_remap_reset(&c->map);
	for (b = 0; b < GP_COUNT; b++) {
		int to = c->map.to[b];

		if (!c->values[b] || c->shown[b] == to)
			continue;
		c->shown[b] = (int8_t)to;
		ui_set_value(c->values[b], ui_button_name(to), to != b);
		lv_obj_set_style_text_color(c->values[b], ui_value_color(UI_ROW_CHOICE), 0);
	}
	for (b = 0; b < GP_AXIS_COUNT; b++) {
		int on = inverted(c, b);

		if (!c->axis_values[b] || c->axis_shown[b] == on)
			continue;
		c->axis_shown[b] = (int8_t)on;
		ui_set_value(c->axis_values[b], tr(on ? S_ON : S_OFF), on);
		lv_obj_set_style_text_color(c->axis_values[b], ui_value_color(UI_ROW_CHOICE), 0);
	}
	for (b = 0; b < INPUT_STICKS; b++) {
		int p = c->map.stick_sens[b];

		if (!c->stick_values[b] || c->stick_shown[b] == p)
			continue;
		c->stick_shown[b] = p;
		{
			char text[16];

			snprintf(text, sizeof(text), "%d%%", p);
			ui_set_value(c->stick_values[b], text, p != GP_STICK_SENS_DEFAULT);
		}
		lv_obj_set_style_text_color(c->stick_values[b], ui_value_color(UI_ROW_CHOICE), 0);
	}
	if (c->gyro_value && c->gyro_shown != gyro_on(c) + 2 * (c->map.gyro != GP_GYRO_GAME)) {
		c->gyro_shown = gyro_on(c) + 2 * (c->map.gyro != GP_GYRO_GAME);
		ui_set_value(c->gyro_value, tr(gyro_on(c) ? S_ON : S_OFF), c->map.gyro != GP_GYRO_GAME);
		lv_obj_set_style_text_color(c->gyro_value, ui_value_color(UI_ROW_CHOICE), 0);
	}
	if (c->sens_value && c->sens_shown != c->map.gyro_sens) {
		c->sens_shown = c->map.gyro_sens;
		{
			char text[16];

			snprintf(text, sizeof(text), "%d.%d\xc3\x97", c->sens_shown / 10, c->sens_shown % 10);
			ui_set_value(c->sens_value, text, c->sens_shown != GP_GYRO_SENS_DEFAULT);
		}
		lv_obj_set_style_text_color(c->sens_value, ui_value_color(UI_ROW_CHOICE), 0);
	}
	pad_labels(c);
	/* X comes and goes with the mark of the row in focus */
	if (lv_group_get_focused(c->group) && lv_obj_get_screen(lv_group_get_focused(c->group)) ==
	    lv_obj_get_screen(c->list))
		hints(c, lv_group_get_focused(c->group));
}

static void controls_deinit(void *self)
{
	struct controls *c = self;

	/* LVGL deletes the rows after this: none may take the focus and call us */
	lv_group_remove_all_objs(c->group);
	free(c);
}

const struct widget_ops controls_screen = {
	.name = "controls",
	.deps = CTX_SETTINGS,
	.init = controls_init,
	.update = controls_update,
	.deinit = controls_deinit,
};
