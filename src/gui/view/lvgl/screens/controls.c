/*
 * A game's own controls (SCREEN_CONTROLS, for the game of
 * view_game_selected(); the first row of its options opens it): a row
 * per button of the device the game gets, with what it does in the game
 * and, while it is in focus or changed, the button it is for the game.
 * Left and Right (or A) go through the buttons and "nothing", X sets the
 * row back; the last row sets them all back. Every change is an
 * ACT_SET_CONTROL at once (ctx settings.controls, kept in the config) and
 * counts from the next press, also in a minimised game. Under the buttons
 * a row per axis of each stick the device has (under its group's caption:
 * the stick and what it does in the game): the game gets it inverted or
 * not (A, Left or Right turn it over, X back to not; ACT_SET_INVERT), then
 * the stick's sensitivity for the game (50..200 %, Left and Right by 5 %, X
 * back to 100 %; ACT_SET_STICK_SENS; on top of the device's own of the
 * input test). What bare_app keeps of the buttons (the game's minimise
 * button, the quick menu's, L2 and R2 of a game that leaves them for the
 * volume) are rows too, grey all over (invariant 4): they show what the
 * console does with them; nothing changes them.
 *
 * Round 3 (the user's choice): at the left the device drawn
 * (widgets/padmap.c) without labels, as large as its column lets, the
 * control of the row in focus lit (a stick's rows: the stick); under it the
 * caption: the button's name ("D-pad up", "A", "L1", "Left stick"), then
 * what it does in the game whole (game_control_label() of the button it
 * gives the game, the stick's own; broken between words, never cut: the
 * caption's room is as many lines as the game's longest action takes, up
 * to 4, 3 on a small screen, measured when the screen is made), or in grey
 * what the console keeps it for. A recipe whose four D-pad directions say
 * the same (one action for the whole D-pad) shows it as the D-pad's: "D-pad"
 * and its action, the whole D-pad lit. The list at the right (the user,
 * round 3: no actions in it, they would not fit; as narrow as holds every
 * row's name and each value it can show whole: list_width()), its
 * rows one height: the button's icon and short name ("Up", "A", "F3"),
 * never cut, and its value, the button the game gets: with a dot before it
 * when changed (invariant 10; X only there sets it back), with the arrows
 * that change it in focus. The hint line at the bottom (invariant 11) says
 * what the row's value is.
 *
 * With the motion sensor in the build two rows more: gyro aiming on or off
 * for the game (A, Left or Right; X back to the game's default) and its
 * sensitivity (Left and Right, X back to the default); ACT_SET_GYRO.
 *
 * Not in the list: the power and volume keys (bare_app's alone).
 * BARE_APP_UI_CHECK=1: an action the caption would cut is logged as
 * "ui-check: ..."; the caption and the rows' actions at the debug level
 * ("controls: ...", the tests).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../widget.h"
#include "core/log.h"
#include "games/game.h"
#include "gui/action.h"

#define CAPTION_TEXT_MAX 320
#define TAG "controls"

struct controls {
	struct game_ref game;
	char key[GAME_KEY_SIZE];
	lv_obj_t *list, *footer, *reset, *hint, *pad;	/* pad: the drawing */
	lv_obj_t *cap_name, *cap_text;	/* the caption under it */
	int32_t cap_w;			/* its width */
	int cap_lines;			/* the lines its text has room for */
	lv_obj_t *rows[GP_COUNT], *values[GP_COUNT];
	int8_t action_of[GP_COUNT];	/* the button whose action was logged for each row, -2 none */
	enum str_id kept[GP_COUNT];	/* a row bare_app keeps: what for; 0 the game's */
	int8_t shown[GP_COUNT];		/* the button shown in each row, -2 nothing yet */
	int8_t shown_open[GP_COUNT];	/* ...with the arrows (in focus): 1, 0; -1 nothing yet */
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

static bool gyro_on(const struct controls *c);

/* The row's value is not its default (invariant 10) */
static bool changed(const struct controls *c, lv_obj_t *row)
{
	for (int b = 0; b < GP_COUNT; b++)
		if (c->rows[b] == row)
			return !c->kept[b] && c->map.to[b] != b;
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

/* What the row in focus is for: its value (invariant 11) */
static const char *hint_of(const struct controls *c, lv_obj_t *row)
{
	const char *t = NULL;

	for (int b = 0; b < GP_COUNT; b++)
		if (c->rows[b] == row)
			t = c->kept[b] ? "" : tr(S_CTL_HINT_BUTTON);
	for (int a = 0; a < GP_AXIS_COUNT; a++)
		if (c->axis_rows[a] == row)
			t = tr(S_CTL_HINT_INVERT);
	for (int s = 0; s < INPUT_STICKS; s++)
		if (c->stick_rows[s] == row)
			t = tr(S_CTL_HINT_SENS);
	if (row && row == c->gyro_row)
		t = tr(S_CTL_HINT_GYRO);
	if (row && row == c->sens_row)
		t = tr(S_CTL_HINT_GYRO_SENS);
	if (row && row == c->reset)
		t = tr(S_CTL_HINT_RESET);
	return t ? t : "";
}

static bool dpad_whole(const struct controls *c, int b);

/* The control of the drawing a row is about: its button (the whole D-pad
 * for a D-pad of one action), its stick */
static int pad_ctl(struct controls *c, lv_obj_t *row)
{
	int b = row_button(c, row), a = row_axis(c, row), s = row_stick(c, row);

	if (b >= 0)
		return dpad_whole(c, b) ? UI_PADMAP_DPAD : b;
	if (a >= 0)
		return a / 2 ? UI_PADMAP_RSTICK : UI_PADMAP_LSTICK;
	if (s >= 0)
		return s ? UI_PADMAP_RSTICK : UI_PADMAP_LSTICK;
	return -1;
}

/* What control ctl (a button the game gets, a stick) does in the game, ""
 * if its recipe does not say (the keys' words bare_app makes without a
 * label, "Enter", "gamepad", are not an action: the review of round 3) */
static const char *what(const struct controls *c, int ctl)
{
	const char *l;

	if (!game_control_labelled(c->game, ctl, view_platform()))
		return "";
	l = game_control_label(c->game, ctl, view_platform());
	return l ? l : "";
}

/* A row's action: what the button it gives the game does there */
static const char *row_action(const struct controls *c, int b)
{
	int to = c->map.to[b];

	if (c->kept[b])
		return tr(c->kept[b]);
	if (to == GP_NONE)
		return tr(S_CTL_NOTHING);
	return what(c, to);
}

/* The D-pad's one action: its four directions' the same (a recipe's one
 * action for the whole D-pad), NULL if not */
static const char *dpad_common(const struct controls *c)
{
	const char *t = what(c, GP_UP);

	if (!*t)
		return NULL;
	for (int d = GP_DOWN; d <= GP_RIGHT; d++)
		if (strcmp(what(c, d), t))
			return NULL;
	return t;
}

static bool is_dpad(int b)
{
	return b >= GP_UP && b <= GP_RIGHT;
}

/* A D-pad's row giving the game a D-pad's direction of one action: shown
 * as the whole D-pad's */
static bool dpad_whole(const struct controls *c, int b)
{
	return b >= 0 && is_dpad(b) && !c->kept[b] && is_dpad(c->map.to[b]) && dpad_common(c);
}

/* ---- the caption under the drawing ----------------------------------------------- */

static int32_t text_w(const char *t, const lv_font_t *font)
{
	lv_point_t p;

	lv_text_get_size(&p, t, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	return p.x;
}

/* t broken into lines of w pixels between words only (at spaces: LVGL's own
 * breaking would start a line with ", назад"), into out with '\n': how many
 * lines; 0 if a word is wider than w (it would be broken inside it) */
static int wrap_words(const char *t, const lv_font_t *font, int32_t w, char *out, size_t size)
{
	char line[CAPTION_TEXT_MAX];
	size_t n = 0, len = 0;
	int lines = 0;

	out[0] = line[0] = '\0';
	while (*t) {
		size_t wl = strcspn(t, " ");
		char cand[CAPTION_TEXT_MAX];

		if (wl) {
			snprintf(cand, sizeof(cand), "%s%s%.*s", line, len ? " " : "", (int)wl, t);
			if (len && text_w(cand, font) > w) {
				n += (size_t)snprintf(out + n, n < size ? size - n : 0, "%s%s", lines ? "\n" : "", line);
				lines++;
				snprintf(line, sizeof(line), "%.*s", (int)wl, t);
			} else {
				snprintf(line, sizeof(line), "%s", cand);
			}
			len = strlen(line);
			if (text_w(line, font) > w && !strchr(line, ' '))
				lines = -1000;	/* one word wider than the room */
		}
		t += wl;
		while (*t == ' ')
			t++;
	}
	if (len) {
		n += (size_t)snprintf(out + n, n < size ? size - n : 0, "%s%s", lines > 0 ? "\n" : "", line);
		lines++;
	}
	return lines < 0 ? 0 : lines;
}

/* The caption's text for a kept button, a button, a stick */
static void caption_of(const struct controls *c, lv_obj_t *row, char *name, size_t nsize, char *text,
		       size_t tsize, bool *grey)
{
	static const enum str_id dpad[] = { S_CTL_DPAD_UP, S_CTL_DPAD_DOWN, S_CTL_DPAD_LEFT, S_CTL_DPAD_RIGHT };
	int b = row_button((struct controls *)c, row), s = pad_ctl((struct controls *)c, row);

	name[0] = text[0] = '\0';
	*grey = false;
	if (b >= 0 && dpad_whole(c, b)) {
		snprintf(name, nsize, "%s", tr(S_CTL_DPAD));
		snprintf(text, tsize, "%s", dpad_common(c));
		return;
	}
	if (b >= 0) {
		if (b <= GP_RIGHT)
			snprintf(name, nsize, "%s  %s", ui_button_name(b), tr(dpad[b]));
		else
			snprintf(name, nsize, "%s", ui_button_name(b));
		if (c->kept[b]) {
			snprintf(text, tsize, tr(S_CTL_KEPT_FMT), tr(c->kept[b]));
			*grey = true;
		} else if (c->pad && ui_padmap_is_pad(c->pad) && !ui_padmap_shows(c->pad, b)) {
			/* an external pad's drawing: none of its buttons presses it */
			snprintf(text, tsize, "%s", tr(S_CTL_NOT_ON_PAD));
			*grey = true;
		} else if (*row_action(c, b)) {
			snprintf(text, tsize, "%s", row_action(c, b));
		} else {
			snprintf(text, tsize, "%s", tr(S_CTL_NO_LABEL));
			*grey = true;
		}
		return;
	}
	if (s == UI_PADMAP_LSTICK || s == UI_PADMAP_RSTICK) {
		const char *w = what(c, s == UI_PADMAP_LSTICK ? GAME_STICK_LEFT : GAME_STICK_RIGHT);

		snprintf(name, nsize, "%s", tr(s == UI_PADMAP_LSTICK ? S_CTL_LSTICK_GROUP : S_CTL_RSTICK_GROUP));
		snprintf(text, tsize, "%s", *w ? w : tr(S_CTL_NO_LABEL));
		*grey = !*w;
		return;
	}
	if (row && (row == c->gyro_row || row == c->sens_row))
		snprintf(name, nsize, "%s", tr(S_CTL_GYRO_GROUP));
	else if (row && row == c->reset)
		snprintf(name, nsize, "%s", tr(S_CONTROLS_RESET_ALL));
}

static void caption_set(struct controls *c, lv_obj_t *row)
{
	char name[64], text[CAPTION_TEXT_MAX], wrapped[CAPTION_TEXT_MAX + 16];
	const lv_font_t *font = UI_FONT_MID;
	bool grey;
	int lines;

	if (!c->cap_text)
		return;
	caption_of(c, row, name, sizeof(name), text, sizeof(text), &grey);
	lines = *text ? wrap_words(text, font, c->cap_w, wrapped, sizeof(wrapped)) : 0;
	if (*text && (!lines || lines > c->cap_lines)) {
		LOGW("ui-check", "screen %d: the controls' caption cut (%d lines of %d): \"%s\"", screens_shown(),
		     lines, c->cap_lines, text);
		snprintf(wrapped, sizeof(wrapped), "%s", text);	/* LVGL breaks it: seen cut */
	}
	ui_set_text(c->cap_name, name);
	ui_set_text(c->cap_text, *text ? wrapped : "");
	lv_obj_set_style_text_color(c->cap_text, grey ? UI_COLOR_DIM : lv_color_white(), 0);
	{
		/* tests: the lines as broken ("|" between them) */
		char shown[CAPTION_TEXT_MAX + 32];
		size_t n = 0;

		for (const char *p = *text ? wrapped : ""; *p && n + 4 < sizeof(shown); p++)
			n += *p == '\n' ? (size_t)snprintf(shown + n, sizeof(shown) - n, " | ") : (shown[n] = *p, 1);
		shown[n] = '\0';
		LOGD(TAG, "caption %s: %s%s (%d lines of %d: %s)", name, text, grey ? " (grey)" : "", lines, c->cap_lines,
		     shown);
	}
}

/* The lines the caption needs for every text it may show of the game: each
 * control's action (a row may give any button), a stick's, what the console
 * keeps, "does nothing" */
static int caption_lines(const struct controls *c, int32_t w, const lv_font_t *font, char *longest, size_t size)
{
	char text[CAPTION_TEXT_MAX], wrapped[CAPTION_TEXT_MAX + 16];
	int most = 1;

	for (int k = 0; k < GAME_CONTROLS + 4; k++) {
		const char *t = k < GAME_CONTROLS ? what(c, k) : NULL;

		if (k == GAME_CONTROLS)
			t = tr(S_CTL_NOTHING);
		else if (k > GAME_CONTROLS) {
			static const enum str_id kept[] = { S_PAD_MINIMISE, S_PAD_QUICK, S_PAD_VOLUME };

			snprintf(text, sizeof(text), tr(S_CTL_KEPT_FMT), tr(kept[k - GAME_CONTROLS - 1]));
			t = text;
		}
		if (t && *t) {
			int n = wrap_words(t, font, w, wrapped, sizeof(wrapped));

			if (!n)
				n = 99;	/* a word wider than the caption: never whole */
			if (n > most)
				snprintf(longest, size, "%s", t);
			most = LV_MAX(most, n);
		}
	}
	return most;
}

static void caption_create(struct controls *c, lv_obj_t *scr, int32_t x, int32_t y, int32_t w)
{
	const lv_font_t *font = UI_FONT_MID;
	int32_t lh = lv_font_get_line_height(font);

	c->cap_name = lv_label_create(scr);
	lv_obj_set_style_text_font(c->cap_name, font, 0);
	lv_obj_set_style_text_color(c->cap_name, UI_COLOR_ACCENT, 0);
	lv_obj_set_style_text_align(c->cap_name, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(c->cap_name, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_pos(c->cap_name, x, y);
	lv_obj_set_size(c->cap_name, w, lh);
	lv_label_set_text(c->cap_name, "");
	c->cap_text = lv_label_create(scr);
	lv_obj_set_style_text_font(c->cap_text, font, 0);
	lv_obj_set_style_text_align(c->cap_text, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(c->cap_text, LV_LABEL_LONG_MODE_CLIP);
	lv_obj_set_pos(c->cap_text, x, y + lh);
	lv_obj_set_size(c->cap_text, w, lh * c->cap_lines);
	lv_label_set_text(c->cap_text, "");
}

/* ---- the rows ------------------------------------------------------------------------ */

/* A button's row's name: a D-pad's arrow and its way ("↑  Up"), else the
 * button as printed ("A", "F3") */
static void button_row_name(int b, char *buf, size_t size)
{
	static const enum str_id dir[] = { S_CTL_UP, S_CTL_DOWN, S_CTL_LEFT, S_CTL_RIGHT };

	if (is_dpad(b))
		snprintf(buf, size, "%s  %s", ui_button_name(b), tr(dir[b]));
	else
		snprintf(buf, size, "%s", ui_button_name(b));
}

/* A button's value as shown: the button the game gets, the arrows in
 * focus, the dot (ui_set_value()) when changed */
static void button_value_text(int to, bool focused, char *buf, size_t size)
{
	if (focused)
		snprintf(buf, size, LV_SYMBOL_LEFT " %s " LV_SYMBOL_RIGHT, ui_button_name(to));
	else
		snprintf(buf, size, "%s", ui_button_name(to));
}


/* A button's row's value: the button the game gets, marked when changed,
 * with the arrows in focus */
static void button_value(struct controls *c, int b, bool focused)
{
	int to = c->map.to[b];
	bool mark = to != b;
	char text[48];

	if (!c->values[b] || (c->shown[b] == to && c->shown_open[b] == focused))
		return;
	c->shown[b] = (int8_t)to;
	c->shown_open[b] = (int8_t)focused;
	button_value_text(to, focused, text, sizeof(text));
	ui_set_value(c->values[b], text, mark);
	/* tests: as it is now on the screen */
	LOGD(TAG, "value %s: %s%s, %s", gp_button_name(b), mark ? "changed " : "", ui_button_name(to),
	     lv_obj_is_hidden(c->values[b]) ? "hidden" : strstr(lv_label_get_text(c->values[b]), LV_SYMBOL_LEFT) ?
	     "in focus" : "shown");
}

/* tests: what a row's button does in the game now (the caption's, when in focus) */
static void button_action(struct controls *c, int b)
{
	if (c->action_of[b] == c->map.to[b])
		return;
	c->action_of[b] = (int8_t)c->map.to[b];
	LOGD(TAG, "action %s: %s", gp_button_name(b), row_action(c, b));
}

static void hints(struct controls *c, lv_obj_t *row)
{
	int b = row_button(c, row);

	if (c->pad)
		ui_padmap_focus(c->pad, pad_ctl(c, row));
	for (int k = 0; k < GP_COUNT; k++)
		if (c->rows[k] && !c->kept[k])
			button_value(c, k, k == b);
	caption_set(c, row);
	if (row && row == c->reset)
		footer_set(c->footer, "B", tr(S_BACK), "A", tr(S_RESET), NULL);
	else if (b >= 0 && c->kept[b])
		footer_set(c->footer, "B", tr(S_BACK), NULL);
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
		return;		/* a kept row has no on_key: nothing changes it */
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
	else if (b >= 0 && !c->kept[b])
		set(c, b, next_target(c->map.to[b], 1));
}

/* The device's buttons in the list: what the game gets, what bare_app
 * keeps (*kept: GP_BIT of those) */
static uint32_t buttons_listed(struct game_ref g, uint32_t *kept)
{
	const struct platform *pf = view_platform();
	uint32_t present = input_buttons_present(), own;
	enum gp_button minimize = game_minimize_button(g, pf);

	if (!present)
		present = GP_BIT(GP_COUNT) - 1;	/* nothing declared: all */
	present &= ~(GP_BIT(GP_POWER) | GP_BIT(GP_VOL_UP) | GP_BIT(GP_VOL_DOWN));
	own = pf ? pf->quit_combo : 0;
	if (minimize >= 0 && minimize < GP_COUNT)
		own |= GP_BIT(minimize);
	if (game_trigger_volume(g, pf))
		own |= GP_BIT(GP_L2) | GP_BIT(GP_R2);
	*kept = present & own;
	return present;
}

/* What bare_app keeps button b for (0: the game's) */
static enum str_id kept_for(struct game_ref g, int b)
{
	const struct platform *pf = view_platform();

	if (b == (int)game_minimize_button(g, pf))
		return S_PAD_MINIMISE;
	if (pf && (pf->quit_combo & GP_BIT(b)))
		return S_PAD_QUICK;
	return S_PAD_VOLUME;
}

/* The sticks' axes of the device (none declared: all) */
static uint32_t axes_listed(void)
{
	uint32_t present = input_axes_present();

	return present ? present : GP_BIT(GP_AXIS_COUNT) - 1;
}

/* A row's name: as wide as it is, one line, never cut (B-2's review 4: a
 * cut would show in the check, BARE_APP_UI_CHECK, as "a text cut") */
static lv_obj_t *name_label(lv_obj_t *row)
{
	lv_obj_t *l = lv_label_create(row);

	lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
	lv_obj_set_height(l, lv_font_get_line_height(UI_FONT_MID));
	return l;
}

/* A value at the right of a row: the rest of it, never cut (the list is as
 * wide as its longest name and value: list_width(); a cut would show in the
 * check as "a text cut", dots would not) */
static lv_obj_t *value_label(lv_obj_t *row)
{
	lv_obj_t *l = lv_label_create(row);

	lv_obj_set_flex_grow(l, 1);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
	lv_obj_set_style_text_font(l, UI_FONT_MID, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
	lv_obj_set_height(l, lv_font_get_line_height(UI_FONT_MID));
	return l;
}

/* The widest of a row: its name, the column's gap, its widest value with
 * the dot of a change */
static int32_t row_need(const char *name, const char *value)
{
	char v[64];

	snprintf(v, sizeof(v), "%s%s", UI_CHANGED, value);
	return text_w(name, UI_FONT_MID) + (*value ? ui_px(8) + text_w(v, UI_FONT_MID) : 0);
}

/*
 * The list as narrow as holds every row whole (the review of round 3: no
 * name and no value is ever cut, the drawing as large as the rest lets):
 * the widest row of every button listed with every button it can give the
 * game (in focus: with the arrows), what the console keeps, the sticks'
 * axes on and off, their speeds, the gyro's, the last row; and the row's
 * and the list's paddings (console_row(): half a cell a side)
 */
static int32_t list_width(const struct controls *c, uint32_t listed, uint32_t kept, uint32_t axes)
{
	char name[64], v[64];
	int32_t most = 0;

	for (int b = 0; b < GP_COUNT; b++) {
		if (!(listed & GP_BIT(b)))
			continue;
		button_row_name(b, name, sizeof(name));
		if (kept & GP_BIT(b)) {
			most = LV_MAX(most, row_need(name, tr(kept_for(c->game, b))));
			continue;
		}
		for (int to = GP_NONE; to < GP_COUNT; to++)
			if (target_ok(to)) {
				button_value_text(to, true, v, sizeof(v));
				most = LV_MAX(most, row_need(name, v));
			}
	}
	for (int a = 0; a < GP_AXIS_COUNT; a++)
		if (axes & GP_BIT(a)) {
			const char *n = tr(a == GP_AXIS_LX || a == GP_AXIS_RX ? S_CTL_X_INVERTED : S_CTL_Y_INVERTED);

			most = LV_MAX(most, LV_MAX(row_need(n, tr(S_ON)), row_need(n, tr(S_OFF))));
		}
	for (int p = GP_STICK_SENS_MIN; p <= GP_STICK_SENS_MAX; p += GP_STICK_SENS_STEP) {
		snprintf(v, sizeof(v), "%d%%", p);
		most = LV_MAX(most, row_need(tr(S_CTL_SPEED), v));
	}
#ifdef CONFIG_INPUT_IMU
	most = LV_MAX(most, LV_MAX(row_need(tr(S_CTL_AIM), tr(S_ON)), row_need(tr(S_CTL_AIM), tr(S_OFF))));
	for (int g = GP_GYRO_SENS_MIN; g <= GP_GYRO_SENS_MAX; g++) {
		snprintf(v, sizeof(v), "%d.%d\xc3\x97", g / 10, g % 10);
		most = LV_MAX(most, row_need(tr(S_CTL_SPEED), v));
	}
#endif
	most = LV_MAX(most, row_need(tr(S_CONTROLS_RESET_ALL), ""));
	/* a pixel a side of room for the measure's rounding */
	return most + 2 * (ui_cell() / 2) + lv_obj_get_style_pad_left(c->list, 0) +
	       lv_obj_get_style_pad_right(c->list, 0) + 2;
}

static lv_obj_t *row_new(struct controls *c, lv_group_t *group)
{
	lv_obj_t *r = console_row(c->list);

	lv_group_add_obj(group, r);
	lv_obj_add_event_cb(r, on_focused, LV_EVENT_FOCUSED, c);
	lv_obj_add_event_cb(r, on_click, LV_EVENT_CLICKED, c);
	return r;
}

/* A stick's group caption: the stick (what it does: under the drawing) */
static void stick_group(struct controls *c, int st)
{
	lv_obj_t *text;
	char t[CAPTION_TEXT_MAX];

	ui_group_create(c->list, &text, NULL);
	snprintf(t, sizeof(t), "%s", tr(st ? S_CTL_RSTICK_GROUP : S_CTL_LSTICK_GROUP));
	lv_obj_set_flex_grow(text, 1);
	lv_obj_set_width(text, 0);
	lv_label_set_long_mode(text, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_height(text, lv_font_get_line_height(UI_FONT_SMALL));
	lv_label_set_text(text, t);
	LOGD(TAG, "group %s: %s", st ? "rstick" : "lstick", t);
}

static void *controls_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct controls *c = calloc(1, sizeof(*c));
	lv_group_t *group = lv_group_get_default();
	char title[160];
	lv_obj_t *scr, *label;
	uint32_t listed, kept;
	int b;

	(void)parent;
	if (!c)
		return NULL;
	c->group = group;
	c->game = view_game_selected();
	game_key(c->game, c->key);
	gp_remap_reset(&c->map);
	memset(c->shown, -2, sizeof(c->shown));
	memset(c->shown_open, -1, sizeof(c->shown_open));
	memset(c->action_of, -2, sizeof(c->action_of));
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
	LOGD(TAG, "of %s: %s", c->game.def->id, game_title(c->game));	/* tests: whose rows follow */
	{
		/* the drawing and its caption at the left, the list at the right:
		 * the drawing as large as the column's width and what the caption
		 * leaves of its height, the two together in the column's middle */
		uint32_t axes = axes_listed(), present = input_buttons_present(), kept_now, rows = buttons_listed(c->game, &kept_now);
		int32_t x = lv_obj_get_style_x(c->list, 0), y = lv_obj_get_style_y(c->list, 0);
		int32_t w = lv_obj_get_style_width(c->list, 0), h = lv_obj_get_style_height(c->list, 0);
		int32_t gap = ui_cell() / 2, lh = lv_font_get_line_height(UI_FONT_MID);
		int32_t list_w = list_width(c, rows, kept_now, axes);
		int32_t col = w - list_w - gap, pad_h, cap_h, top;
		int most = ui_big() ? 4 : 3;	/* the caption's lines at most */

		c->pad = ui_padmap_create(scr, present ? present : GP_BIT(GP_COUNT) - 1,
					  axes & (GP_BIT(GP_AXIS_LX) | GP_BIT(GP_AXIS_LY)),
					  axes & (GP_BIT(GP_AXIS_RX) | GP_BIT(GP_AXIS_RY)));
		char longest[CAPTION_TEXT_MAX] = "";
		int need;

		c->cap_w = col;
		need = caption_lines(c, col, UI_FONT_MID, longest, sizeof(longest));
		c->cap_lines = LV_MIN(need, most);
		if (need > most)	/* said once for the game, whichever row has the focus */
			LOGW("ui-check", "screen %d: the controls' caption would cut \"%s\" (%d lines, room for %d)",
			     screens_shown(), longest, need, most);
		cap_h = lh * (1 + c->cap_lines);
		pad_h = h - cap_h - gap;
		if (ui_padmap_height_for(c->pad, col) > 0)
			pad_h = LV_MIN(pad_h, ui_padmap_height_for(c->pad, col));
		top = y + (h - pad_h - gap - cap_h) / 2;
		lv_obj_set_pos(c->pad, x, top);
		lv_obj_set_size(c->pad, col, pad_h);
		caption_create(c, scr, x, top + pad_h + gap, col);
		/* tests: the room the drawing has (the column over the caption) */
		LOGD(TAG, "the column %d x %d over the caption, %d lines; the list %d px", (int)col, (int)(h - cap_h - gap),
		     c->cap_lines, (int)list_w);
		lv_obj_set_x(c->list, x + col + gap);
		lv_obj_set_width(c->list, w - col - gap);
	}
	ui_list(c->list);

	listed = buttons_listed(c->game, &kept);
	for (b = 0; b < GP_COUNT; b++) {
		lv_obj_t *r;

		if (!(listed & GP_BIT(b)))
			continue;
		r = c->rows[b] = row_new(c, group);
		/* the button: its icon and short name, as wide as it is ("Up",
		 * "A"); the value the rest, at its right: neither ever cut */
		label = name_label(r);
		{
			char t[64];

			button_row_name(b, t, sizeof(t));
			lv_label_set_text(label, t);
		}
		c->values[b] = value_label(r);
		if (kept & GP_BIT(b)) {
			/* what the console does with it, grey as the whole row */
			c->kept[b] = kept_for(c->game, b);
			lv_label_set_text(c->values[b], tr(c->kept[b]));
			console_row_disabled(r, true);
			button_action(c, b);
			LOGD(TAG, "kept %s: %s", gp_button_name(b), tr(c->kept[b]));
			continue;
		}
		lv_obj_add_event_cb(r, on_key, LV_EVENT_KEY, c);
		lv_obj_set_style_text_color(c->values[b], ui_value_color(UI_ROW_CHOICE), 0);
		lv_label_set_text(c->values[b], "");
	}
	listed = axes_listed();
	for (b = 0; b < GP_AXIS_COUNT; b++) {
		int st = b / 2;
		lv_obj_t *r;

		/* a stick's rows under its group's caption; the rows' names
		 * short (B-2's review 4) */
		if (b % 2 == 0 && (listed & (GP_BIT(b) | GP_BIT(b + 1))))
			stick_group(c, st);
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
	lv_obj_t *focused = lv_group_get_focused(c->group);
	int b, fb;

	(void)changed;
	if (m)
		c->map = *m;
	else
		gp_remap_reset(&c->map);
	if (focused && c->list && lv_obj_get_screen(focused) != lv_obj_get_screen(c->list))
		focused = NULL;
	fb = row_button(c, focused);
	for (b = 0; b < GP_COUNT; b++) {
		if (!c->rows[b])
			continue;
		button_action(c, b);
		if (!c->kept[b])
			button_value(c, b, b == fb);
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
	/* the caption, the drawing's focus and X come and go with the row in focus */
	if (focused)
		hints(c, focused);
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
