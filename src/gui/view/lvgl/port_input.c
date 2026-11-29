/*
 * UI keys -> LVGL keypad in event mode: no polling timer, every key state
 * is queued and fed with one lv_indev_read() each. Auto-repeat comes from
 * core/input as press events with 'repeat' set; LVGL needs a release in
 * between to see a new press.
 *
 * Up/Down move the focus (PREV/NEXT), except in a button matrix (the
 * on-screen keyboard) and in the group of port_input_set_2d() (the home
 * screen's rows), which take them like Left/Right; Left/Right go to
 * the focused widget (sliders, rollers), Accept is ENTER, X is
 * UI_LV_KEY_ALT for screens that give the focused item a second action, Y
 * UI_LV_KEY_ALT2 for a third.
 */
#include <string.h>

#include "lvgl_view.h"
#include "widget.h"

#include "core/log.h"
#include "core/util.h"

#define QLEN 32

static struct {
	lv_indev_t *indev;
	struct { uint32_t key; lv_indev_state_t state; } q[QLEN];
	int head, count;
	uint32_t last_key;
	lv_indev_state_t last_state;
	lv_group_t *nav2d;	/* its objects get Up/Down as keys */
	bool back_taken;	/* port_input_take_back() during this key */
} pi;

/* The first text in obj or under it (the focus in the debug log) */
static const char *first_text(lv_obj_t *obj)
{
	uint32_t i, n;

	if (lv_obj_check_type(obj, &lv_label_class)) {
		const char *t = lv_label_get_text(obj);

		/* an icon (a symbol of U+F000.., its slot): the words after it */
		return t && (unsigned char)t[0] == 0xEF && strlen(t) <= 4 ? NULL : t;
	}
	n = lv_obj_get_child_count(obj);
	for (i = 0; i < n; i++) {
		const char *t = first_text(lv_obj_get_child(obj, (int32_t)i));

		if (t && *t)
			return t;
	}
	return NULL;
}

static lv_obj_t *focused(void)
{
	lv_group_t *g = lv_indev_get_group(pi.indev);

	return g ? lv_group_get_focused(g) : NULL;
}

/* The focus after a key that moved it: "focus 3/7 Wi-Fi" (tests compare
 * where the D-pad and the sticks take it) */
static void log_focus(lv_obj_t *was)
{
	lv_group_t *g = lv_indev_get_group(pi.indev);
	lv_obj_t *f = g ? lv_group_get_focused(g) : NULL;
	uint32_t i, n = g ? lv_group_get_obj_count(g) : 0;
	const char *t;

	if (f == was || log_get_level() < LOG_DEBUG)
		return;
	for (i = 0; f && i < n && lv_group_get_obj_by_index(g, i) != f; i++)
		;
	t = f ? first_text(f) : NULL;
	LOGD("focus", "%u/%u %s", f ? i + 1 : 0, n, t ? t : "-");
}

/* "where: screen 3, focus 2/9 "Wi-Fi", dialog 0, quick menu 0" at the info
 * level (the FIFO's "where": a tool checks where it got); a question up:
 * ', asking "Delete ...?"' after it */
void port_input_where(void)
{
	lv_group_t *g = lv_indev_get_group(pi.indev);
	lv_obj_t *f = g ? lv_group_get_focused(g) : NULL;
	uint32_t i, n = g ? lv_group_get_obj_count(g) : 0;
	const char *t;

	for (i = 0; f && i < n && lv_group_get_obj_by_index(g, i) != f; i++)
		;
	t = ui_where_text() ? ui_where_text() : f ? first_text(f) : NULL;
	LOGI("where", "screen %d, focus %u/%u \"%s\", dialog %d, quick menu %d%s%s%s", screens_shown(), f ? i + 1 : 0, n,
	     t ? t : "-", ui_dialog_open(), quick_shown(), ui_dialog_open() ? ", asking \"" : "",
	     ui_dialog_asking(), ui_dialog_open() ? "\"" : "");
}

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	if (pi.count) {
		pi.last_key = pi.q[pi.head].key;
		pi.last_state = pi.q[pi.head].state;
		pi.head = (pi.head + 1) % QLEN;
		pi.count--;
	}
	data->key = pi.last_key;
	data->state = pi.last_state;
}

static void push(uint32_t key, lv_indev_state_t state)
{
	if (pi.count == QLEN)
		return;
	pi.q[(pi.head + pi.count) % QLEN].key = key;
	pi.q[(pi.head + pi.count) % QLEN].state = state;
	pi.count++;
}

static uint32_t to_lv_key(enum ui_key key)
{
	lv_group_t *g = lv_indev_get_group(pi.indev);
	lv_obj_t *f = g ? lv_group_get_focused(g) : NULL;
	bool grid = (f && lv_obj_has_class(f, &lv_buttonmatrix_class)) || (g && g == pi.nav2d);

	switch (key) {
	case UI_KEY_UP:     return grid ? LV_KEY_UP : LV_KEY_PREV;
	case UI_KEY_DOWN:   return grid ? LV_KEY_DOWN : LV_KEY_NEXT;
	case UI_KEY_LEFT:   return LV_KEY_LEFT;
	case UI_KEY_RIGHT:  return LV_KEY_RIGHT;
	case UI_KEY_ACCEPT: return LV_KEY_ENTER;
	case UI_KEY_BACK:   return LV_KEY_ESC;
	case UI_KEY_PREV:   return LV_KEY_PREV;
	case UI_KEY_NEXT:   return LV_KEY_NEXT;
	case UI_KEY_ALT:    return UI_LV_KEY_ALT;
	case UI_KEY_ALT2:   return UI_LV_KEY_ALT2;
	default:            return 0;
	}
}

bool port_input_key(enum ui_key key, bool pressed, bool repeat)
{
	uint32_t k = to_lv_key(key);
	lv_obj_t *was = focused();

	if (!k)
		return false;
	/* a key whose release went elsewhere (B of a question that gave the
	 * gamepad back to a game): let go first, or this press is lost; let go
	 * quietly (LVGL skips the release it waits for): no click of Enter */
	ui_list_before_key();	/* the check: the lists before this key */
	/* the rows past a list's last (first) row to focus: a row a press,
	 * the focus stays (round 4); LVGL sees no press, a held one let go */
	if (pressed && ui_list_arrow(key == UI_KEY_DOWN || key == UI_KEY_NEXT ? 1
				     : key == UI_KEY_UP || key == UI_KEY_PREV ? -1 : 0)) {
		if (pi.last_state == LV_INDEV_STATE_PRESSED) {
			push(pi.last_key, LV_INDEV_STATE_RELEASED);
			while (pi.count)
				lv_indev_read(pi.indev);
		}
		ui_list_check();
		return true;
	}
	if (pressed && !repeat && pi.last_state == LV_INDEV_STATE_PRESSED && pi.last_key != k) {
		lv_indev_wait_release(pi.indev);
		push(pi.last_key, LV_INDEV_STATE_RELEASED);
	}
	if (repeat)
		push(k, LV_INDEV_STATE_RELEASED);
	push(k, pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED);
	pi.back_taken = false;
	while (pi.count)
		lv_indev_read(pi.indev);
	log_focus(was);
	ui_list_check();
	/* BACK is left to the view core (it closes the screen) unless taken */
	return key != UI_KEY_BACK || pi.back_taken;
}

void port_input_take_back(void)
{
	pi.back_taken = true;
}

void port_input_set_group(lv_group_t *g)
{
	lv_indev_set_group(pi.indev, g);
}

lv_group_t *port_input_group(void)
{
	return pi.indev ? lv_indev_get_group(pi.indev) : NULL;
}

void port_input_set_2d(lv_group_t *g)
{
	pi.nav2d = g;
}

lv_group_t *port_input_2d(void)
{
	return pi.nav2d;
}

int port_input_init(void)
{
	memset(&pi, 0, sizeof(pi));
	pi.last_state = LV_INDEV_STATE_RELEASED;
	pi.indev = lv_indev_create();	/* after the display: it binds to the default one */
	if (!pi.indev)
		return -1;
	lv_indev_set_type(pi.indev, LV_INDEV_TYPE_KEYPAD);
	lv_indev_set_read_cb(pi.indev, read_cb);
	lv_indev_set_mode(pi.indev, LV_INDEV_MODE_EVENT);
	return 0;
}

void port_input_deinit(void)
{
	if (pi.indev)
		lv_indev_delete(pi.indev);
	pi.indev = NULL;
}
