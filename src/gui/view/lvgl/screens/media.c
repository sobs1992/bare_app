/*
 * The media viewer (SCREEN_MEDIA): the file manager opens a picture, a
 * video or a sound file here. bare_app_media (games/media.c, ports/media)
 * shows it in the video layer as a game would; this screen is the
 * transparent layer over it: the file's name and its place in the
 * directory at the top, where it plays and the buttons at the bottom, in
 * the middle what it is doing when there is no picture (opening, an
 * error, a sound file without a cover). What the player shows comes from
 * its state in the frames' memory (games/media_status.h), looked at
 * every TICK_MS.
 *
 * The buttons go to the player (ports/media/bare_app_media.c says what
 * they do) but B, which goes back. Over a video that plays or a picture
 * the bars go away after HIDE_MS without a button; any button brings them
 * back.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include "../widget.h"
#include "core/util.h"
#include "games/game.h"
#include "games/media_status.h"
#include "gui/action.h"

#define TICK_MS 100
#define HIDE_MS 3000
#define OPENING_SHOW_MS 400	/* "opening" only for a slow file */

struct media {
	lv_obj_t *scr;
	lv_obj_t *top, *icon, *name, *count;
	lv_obj_t *bottom, *bar, *time, *info, *hints;
	lv_obj_t *middle;
	lv_timer_t *tick;
	struct media_status s;		/* shown */
	bool have;			/* s is the player's */
	uint64_t input_ms;		/* the last button */
	uint64_t opened_ms;
	int hints_for;			/* what the hints are for: kind * 16 + state, -1 none */
	bool ended;			/* the player is gone */
	char middle_text[400];
};

static lv_obj_t *band(lv_obj_t *parent, int32_t h)
{
	lv_obj_t *b = lv_obj_create(parent);

	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, LV_PCT(100), h);
	lv_obj_set_style_bg_opa(b, LV_OPA_60, 0);
	lv_obj_set_style_bg_color(b, lv_color_black(), 0);
	lv_obj_set_style_pad_hor(b, ui_edge(), 0);
	lv_obj_set_scrollable(b, false);
	return b;
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, lv_color_t color)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, color, 0);
	lv_label_set_text(l, "");
	return l;
}

/* h:mm:ss or m:ss */
static void clock_text(char *buf, size_t size, int64_t ms)
{
	long s = ms < 0 ? 0 : (long)(ms / 1000);

	if (s >= 3600)
		snprintf(buf, size, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
	else
		snprintf(buf, size, "%ld:%02ld", s / 60, s % 60);
}

static const char *base_of(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash && slash[1] ? slash + 1 : path;
}

static void set_hints(struct media *m)
{
	int key = (int)m->s.kind * 16 + (int)m->s.state + (m->s.zoom_pct ? 8 : 0);

	if (key == m->hints_for)
		return;
	m->hints_for = key;
	if (m->s.state == MEDIA_ERROR || m->s.state == MEDIA_OPENING)
		footer_set(m->hints, "L1", tr(S_MEDIA_PREV), "R1", tr(S_MEDIA_NEXT), "B", tr(S_BACK), NULL);
	else if (m->s.kind == MEDIA_IMAGE)
		footer_set(m->hints, "A", tr(S_MEDIA_ZOOM_IN), "X", tr(S_MEDIA_ZOOM_OUT), "Y", tr(S_MEDIA_TURN),
			   m->s.zoom_pct ? LV_SYMBOL_LEFT LV_SYMBOL_UP LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT LV_SYMBOL_RIGHT,
			   tr(m->s.zoom_pct ? S_MEDIA_MOVE : S_MEDIA_STEP),
			   /* the sticks: where the device has a right one, it zooms */
			   input_axes_present() & GP_BIT(GP_AXIS_RY) ? "R" LV_SYMBOL_UP LV_SYMBOL_DOWN : NULL,
			   tr(S_BATT_ZOOM), NULL);
	else
		footer_set(m->hints, "A",
			   tr(m->s.state == MEDIA_PAUSED ? S_MEDIA_PLAY
			      : m->s.state == MEDIA_ENDED ? S_MEDIA_AGAIN : S_MEDIA_PAUSE),
			   LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_MEDIA_SEEK), "R1", tr(S_MEDIA_NEXT), NULL);
}

static void set_middle(struct media *m, const char *t)
{
	if (strcmp(m->middle_text, t)) {
		snprintf(m->middle_text, sizeof(m->middle_text), "%s", t);
		lv_label_set_text(m->middle, t);
	}
	lv_obj_set_hidden(m->middle, !*t);
}

/* What the player shows now, onto the screen */
static void show(struct media *m)
{
	const struct media_status *s = &m->s;
	char buf[400], a[24], b[24];
	bool timed = s->kind != MEDIA_IMAGE && s->state != MEDIA_ERROR && s->state != MEDIA_OPENING;
	bool bars;
	uint64_t now = now_ms();

	if (!m->have) {
		set_middle(m, m->ended ? m->middle_text : "");
		return;
	}
	lv_label_set_text(m->icon, s->kind == MEDIA_IMAGE ? LV_SYMBOL_IMAGE
				   : s->kind == MEDIA_VIDEO ? LV_SYMBOL_VIDEO : LV_SYMBOL_AUDIO);
	/* a song with a cover: its title up here, the file's name otherwise */
	ui_set_text(m->name, s->kind == MEDIA_AUDIO && s->width && s->title[0] ? s->title : base_of(s->path));
	if (s->count > 1)
		snprintf(buf, sizeof(buf), "%u / %u", s->index, s->count);
	else
		buf[0] = '\0';
	ui_set_text(m->count, buf);

	/* the bottom: where it plays, or the picture's size */
	lv_obj_set_hidden(m->bar, !timed);
	if (timed) {
		clock_text(a, sizeof(a), s->pos_ms);
		if (s->dur_ms > 0) {
			clock_text(b, sizeof(b), s->dur_ms);
			snprintf(buf, sizeof(buf), "%s / %s", a, b);
			lv_bar_set_value(m->bar, (int32_t)(s->pos_ms * 1000 / s->dur_ms), LV_ANIM_OFF);
		} else {
			snprintf(buf, sizeof(buf), "%s", a);
			lv_bar_set_value(m->bar, 0, LV_ANIM_OFF);
		}
		ui_set_text(m->time, buf);
		ui_set_text(m->info, s->state == MEDIA_PAUSED ? LV_SYMBOL_PAUSE
				     : s->state == MEDIA_ENDED ? LV_SYMBOL_STOP : LV_SYMBOL_PLAY);
	} else {
		/* a picture: its size, and the zoom, where the time would be */
		if (s->kind == MEDIA_IMAGE && s->width && s->zoom_pct)
			snprintf(buf, sizeof(buf), "%u\xc3\x97%u    %u%%", s->width, s->height, s->zoom_pct);
		else if (s->kind == MEDIA_IMAGE && s->width)
			snprintf(buf, sizeof(buf), "%u\xc3\x97%u", s->width, s->height);
		else
			buf[0] = '\0';
		ui_set_text(m->time, buf);
		ui_set_text(m->info, "");
	}
	set_hints(m);

	/* the middle */
	if (s->state == MEDIA_ERROR)
		snprintf(buf, sizeof(buf), LV_SYMBOL_WARNING "  %s\n%s", tr(S_MEDIA_CANNOT), s->error);
	else if (s->state == MEDIA_OPENING && now - m->opened_ms > OPENING_SHOW_MS)
		snprintf(buf, sizeof(buf), "%s", tr(S_MEDIA_OPENING));
	else if (s->kind == MEDIA_AUDIO && !s->width)	/* no cover */
		snprintf(buf, sizeof(buf), LV_SYMBOL_AUDIO "\n%s", s->title[0] ? s->title : base_of(s->path));
	else
		buf[0] = '\0';
	set_middle(m, buf);

	/* the bars: over a video that plays or a picture only for a while */
	bars = s->state != MEDIA_PLAYING || s->kind == MEDIA_AUDIO || now - m->input_ms < HIDE_MS;
	lv_obj_set_hidden(m->top, !bars);
	lv_obj_set_hidden(m->bottom, !bars);
}

static void on_tick(lv_timer_t *t)
{
	struct media *m = lv_timer_get_user_data(t);
	const struct media_status *live = view_video_user();
	struct media_status s;

	if (live && media_status_read(live, &s)) {
		if (!m->have || s.state != m->s.state || strcmp(s.path, m->s.path))
			if (s.state == MEDIA_OPENING)
				m->opened_ms = now_ms();
		m->s = s;
		m->have = true;
		/* back in the file manager: on the file shown last */
		media_select(s.path);
	}
	show(m);
}

static void on_input(const struct gp_event *ev, void *ud)
{
	struct media *m = ud;

	if (ev->type == GP_EV_AXIS) {
		/* the sticks are the player's (a picture: the right one zooms,
		 * the left one moves it; view_input.c lists this screen as one
		 * whose sticks are no D-pad); pushed, the bars come back */
		if (ev->value > 0.3f || ev->value < -0.3f) {
			m->input_ms = now_ms();
			show(m);
		}
		view_video_input(ev);
		return;
	}
	if (ev->type != GP_EV_BUTTON)
		return;
	if (ev->code == GP_B) {
		if (ev->pressed && !ev->repeat)
			gui_action_post(ACT_BACK, 0);
		return;
	}
	if (ev->code == GP_F5)
		return;		/* nothing to minimise */
	if (ev->pressed) {
		m->input_ms = now_ms();
		show(m);
	}
	view_video_input(ev);
}

static void on_end(int status, bool quit, void *ud)
{
	struct media *m = ud;
	char buf[160];

	view_video_on_end(NULL, NULL);	/* the input stays: B goes back */
	if (quit || (WIFEXITED(status) && WEXITSTATUS(status) == 0)) {
		gui_action_post(ACT_BACK, 0);
		return;
	}
	m->have = false;
	m->ended = true;
	snprintf(buf, sizeof(buf), LV_SYMBOL_WARNING "  ");
	if (WIFSIGNALED(status))
		snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), tr(S_GAME_SIGNAL_FMT), WTERMSIG(status));
	else
		snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), tr(S_GAME_EXIT_FMT), WEXITSTATUS(status));
	snprintf(m->middle_text, sizeof(m->middle_text), "%s", buf);
	lv_label_set_text(m->middle, buf);
	lv_obj_set_hidden(m->middle, false);
	lv_obj_set_hidden(m->top, false);
	lv_obj_set_hidden(m->bottom, false);
}

static void *media_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct media *m = calloc(1, sizeof(*m));
	int32_t top_h = ui_header_h(), bottom_h = footer_height() + ui_cell();
	lv_obj_t *row;

	(void)parent;
	if (!m)
		return NULL;
	m->hints_for = -1;
	m->input_ms = m->opened_ms = now_ms();
	m->scr = lv_obj_create(NULL);
	*root = m->scr;
	lv_obj_set_style_bg_opa(m->scr, LV_OPA_TRANSP, 0);
	lv_obj_set_scrollable(m->scr, false);

	/* the top: what, which of how many */
	m->top = band(m->scr, top_h);
	lv_obj_align(m->top, LV_ALIGN_TOP_MID, 0, 0);
	lv_obj_set_flex_flow(m->top, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(m->top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(m->top, ui_px(8), 0);
	m->icon = text(m->top, UI_FONT_MID, UI_COLOR_ACCENT);
	m->name = text(m->top, UI_FONT_MID, lv_color_white());
	lv_label_set_long_mode(m->name, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
	lv_obj_set_flex_grow(m->name, 1);
	m->count = text(m->top, UI_FONT_SMALL, UI_COLOR_DIM);

	/* the bottom: the time and a bar over the state and the buttons */
	m->bottom = band(m->scr, bottom_h);
	lv_obj_align(m->bottom, LV_ALIGN_BOTTOM_MID, 0, 0);
	row = lv_obj_create(m->bottom);
	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, LV_PCT(100), ui_cell());
	lv_obj_align(row, LV_ALIGN_TOP_MID, 0, ui_px(4));
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(row, ui_px(10), 0);
	m->time = text(row, UI_FONT_SMALL, lv_color_white());
	m->bar = lv_bar_create(row);
	lv_bar_set_range(m->bar, 0, 1000);
	lv_obj_set_height(m->bar, ui_px(6));
	lv_obj_set_flex_grow(m->bar, 1);
	lv_obj_set_style_bg_color(m->bar, UI_COLOR_ACCENT, LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(m->bar, lv_color_hex(0x555a66), LV_PART_MAIN);
	m->info = text(m->bottom, UI_FONT_SMALL, UI_COLOR_DIM);
	lv_obj_align(m->info, LV_ALIGN_BOTTOM_LEFT, 0, -(footer_height() - lv_font_get_line_height(UI_FONT_SMALL)) / 2);
	m->hints = lv_obj_create(m->bottom);
	lv_obj_remove_style_all(m->hints);
	lv_obj_set_size(m->hints, LV_SIZE_CONTENT, footer_height());
	lv_obj_set_flex_flow(m->hints, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(m->hints, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(m->hints, ui_px(8), 0);
	lv_obj_align(m->hints, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

	/* the middle: opening, an error, a sound without a picture */
	m->middle = text(m->scr, UI_FONT_MID, lv_color_white());
	lv_obj_set_width(m->middle, lv_display_get_horizontal_resolution(lv_display_get_default()) - 4 * ui_margin());
	lv_label_set_long_mode(m->middle, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_align(m->middle, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_center(m->middle);
	lv_obj_set_hidden(m->middle, true);

	view_input_grab(on_input, m);
	view_game_select((struct game_ref){ &game_media, 0 });
	if (view_video_set(VIDEO_GAME) == 0) {
		view_video_on_end(on_end, m);
	} else {
		m->ended = true;
		snprintf(m->middle_text, sizeof(m->middle_text), LV_SYMBOL_WARNING "  %s",
			 tr(view_memcal_running() ? S_MC_GAME_BLOCKED :
			    view_video_available() ? S_MEDIA_NO_PLAYER : S_LAYERS_NO_VIDEO));
		lv_label_set_text(m->middle, m->middle_text);
		lv_obj_set_hidden(m->middle, false);
	}
	m->tick = lv_timer_create(on_tick, TICK_MS, m);
	show(m);
	return m;
}

static void media_deinit(void *self)
{
	struct media *m = self;

	lv_timer_delete(m->tick);
	view_input_release(m);
	view_video_on_end(NULL, NULL);
	view_video_set(VIDEO_NONE);
	free(m);
}

const struct widget_ops media_screen = {
	.name = "media",
	.init = media_init,
	.deinit = media_deinit,
};
