/*
 * The lock screen, as a console's: up when the device wakes from sleep
 * (view_input.c: view_screen_on()), over everything, also over the menus.
 * The view core counts the presses (three of the same button unlock it,
 * the game in front stays paused until then) and tells how many came:
 * lock_show(presses), -1 takes it away.
 *
 *   the battery          top right, as in the status bar
 *   the time             big, in the middle (once the clock was set)
 *   the date             under it
 *   the game             paused, if one was in front
 *   "Press any button    at the bottom, three dots filled as the presses
 *    three times"        come
 */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "../widget.h"

#define CLOCK_VALID 1704067200	/* 2024-01-01: earlier is a clock never set */
#define DOTS 3			/* the presses it takes (view_input.c LOCK_PRESSES) */

#ifdef CONFIG_UI_FONT_CYRILLIC
#define CLOCK_FONT (&ui_font_clock)
#else
#define CLOCK_FONT UI_FONT_MID
#endif

struct lock {
	lv_obj_t *root, *time, *date, *game, *bat_icon, *bat_text, *dots[DOTS];
	lv_timer_t *tick;
	int shown_minute;
};

static lv_obj_t *lock_root;
static struct lock *lock_cur;

static const enum str_id weekdays[7] = {
	S_SUNDAY, S_MONDAY, S_TUESDAY, S_WEDNESDAY, S_THURSDAY, S_FRIDAY, S_SATURDAY,
};
static const enum str_id months[12] = {
	S_JANUARY, S_FEBRUARY, S_MARCH, S_APRIL, S_MAY, S_JUNE,
	S_JULY, S_AUGUST, S_SEPTEMBER, S_OCTOBER, S_NOVEMBER, S_DECEMBER,
};

static void update_time(struct lock *l)
{
	time_t now = time(NULL);
	struct tm tm;
	int minute = now >= CLOCK_VALID ? (int)(now / 60) : -1;
	char text[64];

	if (minute == l->shown_minute)
		return;
	l->shown_minute = minute;
	lv_obj_set_hidden(l->time, minute < 0);
	lv_obj_set_hidden(l->date, minute < 0);
	if (minute < 0 || !localtime_r(&now, &tm))
		return;
	lv_label_set_text_fmt(l->time, "%d:%02d", tm.tm_hour, tm.tm_min);
	snprintf(text, sizeof(text), tr(S_LOCK_DATE_FMT), tr(weekdays[tm.tm_wday % 7]), tm.tm_mday,
		 tr(months[tm.tm_mon % 12]));
	lv_label_set_text(l->date, text);
}

static void on_tick(lv_timer_t *t)
{
	update_time(lv_timer_get_user_data(t));
}

static void *lock_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct lock *l = calloc(1, sizeof(*l));
	int32_t h = lv_display_get_vertical_resolution(lv_display_get_default());
	struct game_ref g = view_game();
	lv_obj_t *back, *mid, *bottom, *row, *bat;

	if (!l)
		return NULL;
	l->shown_minute = -2;

	back = lv_obj_create(parent);
	lv_obj_remove_style_all(back);
	lv_obj_set_size(back, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(back, UI_COLOR_BG, 0);
	lv_obj_set_style_bg_grad_color(back, lv_color_black(), 0);
	lv_obj_set_style_bg_grad_dir(back, LV_GRAD_DIR_VER, 0);
	lv_obj_set_style_bg_opa(back, LV_OPA_COVER, 0);
	lv_obj_set_style_text_color(back, lv_color_white(), 0);
	lv_obj_set_scrollable(back, false);
	lv_obj_set_clickable(back, true);	/* nothing under it is touched */

	/* the battery: the status bar's icon and the percent in words for no level */
	bat = lv_obj_create(back);
	lv_obj_remove_style_all(bat);
	lv_obj_set_size(bat, LV_SIZE_CONTENT, ui_header_h());
	lv_obj_set_flex_flow(bat, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(bat, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(bat, ui_px(8), 0);
	lv_obj_align(bat, LV_ALIGN_TOP_RIGHT, -ui_edge(), 0);
	l->bat_text = lv_label_create(bat);
	lv_obj_set_style_text_font(l->bat_text, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(l->bat_text, UI_COLOR_DIM, 0);
	lv_label_set_text(l->bat_text, "");
	l->bat_icon = battery_icon_create(bat);
	lv_obj_set_hidden(l->bat_icon, true);

	/* the time and the date a little above the middle */
	mid = lv_obj_create(back);
	lv_obj_remove_style_all(mid);
	lv_obj_set_size(mid, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(mid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_row(mid, ui_px(4), 0);
	lv_obj_align(mid, LV_ALIGN_CENTER, 0, -h / 12);
	l->time = lv_label_create(mid);
	lv_obj_set_style_text_font(l->time, CLOCK_FONT, 0);
	lv_label_set_text(l->time, "");
	l->date = lv_label_create(mid);
	lv_obj_set_style_text_font(l->date, UI_FONT_MID, 0);
	lv_label_set_text(l->date, "");
	l->game = lv_label_create(mid);
	lv_obj_set_style_text_font(l->game, UI_FONT_MID, 0);
	lv_obj_set_style_text_color(l->game, UI_COLOR_DIM, 0);
	lv_obj_set_style_pad_top(l->game, ui_px(10), 0);
	lv_obj_set_style_max_width(l->game, LV_PCT(90), 0);
	lv_label_set_long_mode(l->game, LV_LABEL_LONG_MODE_DOTS);
	if (g.def && view_video_shown() == VIDEO_GAME)
		lv_label_set_text_fmt(l->game, LV_SYMBOL_PAUSE "  %s", game_title(g));
	else
		lv_obj_set_hidden(l->game, true);

	/* the hint and the presses counted */
	bottom = lv_obj_create(back);
	lv_obj_remove_style_all(bottom);
	lv_obj_set_size(bottom, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(bottom, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(bottom, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_row(bottom, ui_px(10), 0);
	lv_obj_align(bottom, LV_ALIGN_BOTTOM_MID, 0, -ui_cell());
	row = lv_obj_create(bottom);
	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_column(row, ui_px(14), 0);
	for (int i = 0; i < DOTS; i++) {
		lv_obj_t *d = lv_obj_create(row);

		lv_obj_remove_style_all(d);
		lv_obj_set_size(d, ui_px(14), ui_px(14));
		lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_border_width(d, ui_px(2), 0);
		lv_obj_set_style_border_color(d, UI_COLOR_ACCENT, 0);
		lv_obj_set_style_bg_color(d, UI_COLOR_ACCENT, 0);
		lv_obj_set_style_bg_opa(d, LV_OPA_TRANSP, 0);
		l->dots[i] = d;
	}
	{
		lv_obj_t *hint = lv_label_create(bottom);

		lv_obj_set_style_text_font(hint, UI_FONT_MID, 0);
		lv_obj_set_style_text_color(hint, UI_COLOR_DIM, 0);
		lv_label_set_text(hint, tr(S_LOCK_HINT));
	}

	update_time(l);
	l->tick = lv_timer_create(on_tick, 1000, l);
	l->root = back;
	lock_cur = l;
	*root = back;
	return l;
}

static void lock_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct lock *l = self;
	bool known;

	if (!c || !(changed & CTX_POWER))
		return;
	known = c->power.available && c->power.capacity >= 0;
	lv_obj_set_hidden(l->bat_icon, !known);
	if (known)
		battery_icon_set(l->bat_icon, c->power.capacity, c->power.charging);
	/* a bolt on the charger with the level unknown, else the icon says it */
	ui_set_text(l->bat_text, !known && c->power.online ? LV_SYMBOL_CHARGE : "");
}

static void lock_deinit(void *self)
{
	struct lock *l = self;

	lv_timer_delete(l->tick);
	if (lock_root == l->root)
		lock_root = NULL;
	if (lock_cur == l)
		lock_cur = NULL;
	free(l);
}

static const struct widget_ops lock_widget = {
	.name = "lock",
	.deps = CTX_POWER,
	.init = lock_init,
	.update = lock_update,
	.deinit = lock_deinit,
};

void lock_show(int presses)
{
	if (presses < 0) {
		if (lock_root)
			lv_obj_delete(lock_root);	/* lock_deinit() clears it */
		return;
	}
	if (!lock_root) {
		quick_show(false);	/* nothing of the menus over it */
		power_show(false);
		lock_root = widget_create(&lock_widget, lv_layer_top());
		if (!lock_root)
			return;
	}
	lv_obj_move_foreground(lock_root);	/* over the system monitor too */
	for (int i = 0; lock_cur && i < DOTS; i++)
		lv_obj_set_style_bg_opa(lock_cur->dots[i], i < presses ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
}
