/*
 * The view core's gamepad (view_priv.h): what every event goes through
 * before a screen or the toolkit sees it. The power key (sleep, holding
 * it: the power menu), the lock screen after waking up (it takes every
 * button), the quit combo (a tap: the quick menu; held: quits where the
 * platform has no power-off, nothing over a game or on a device: a game is
 * closed from its tile or the quick menu, view_game_close()), F5 held for
 * the system monitor, the volume keys;
 * then the power menu or the quick menu while one is shown, the screen
 * that grabbed the gamepad, or UI keys for the backend.
 */
#include "view_priv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/mainloop.h"
#include "core/util.h"
#include "gui/action.h"

#define TAG "view"
#define HOLD_MS 2000		/* the quit combo acts once held this long */
#define QUIT_TAP_MS 500		/* the quit combo let go sooner: a tap (the quick menu) */
#define POWER_SHORT_MS 500	/* the power key let go sooner: sleep; later: a hint, */
#define POWER_MENU_MS 1500	/* ...and held this long: the power menu */
#define LOCK_PRESSES 3		/* presses of one button in a row unlock the lock screen */
#define LOCK_GAP_MS 1500	/* ...each within this of the one before */
#define AUTO_SLEEP_CHECK_MS 15000	/* how often idleness is looked at */
#define AUTO_SLEEP_PUSH 0.3f	/* a stick pushed further is a use of the device */
#define SCREEN_OFF_MS 10000	/* asleep with the screen off this long: real sleep */
#define SYSMON_HOLD_MS 600	/* F5 held this long shows or hides the system monitor */

/* ---- input ------------------------------------------------------------ */

void view_input_grab(view_grab_cb cb, void *ud)
{
	vcore.grab = cb;
	vcore.grab_ud = ud;
	vcore.grab_all = false;
	vcore.grab_keys = false;
}

void view_input_grab_all(view_grab_cb cb, void *ud)
{
	view_input_grab(cb, ud);
	vcore.grab_all = true;
}

void view_input_release(void *ud)
{
	if (vcore.grab_ud == ud) {
		vcore.grab = NULL;
		vcore.grab_ud = NULL;
		vcore.grab_all = false;
		vcore.grab_keys = false;
	}
}

void view_input_keys(void *ud, bool on)
{
	if (vcore.grab_ud == ud)
		vcore.grab_keys = on;
}

static int button_to_key(enum gp_button b)
{
	switch (b) {
	case GP_UP:    return UI_KEY_UP;
	case GP_DOWN:  return UI_KEY_DOWN;
	case GP_LEFT:  return UI_KEY_LEFT;
	case GP_RIGHT: return UI_KEY_RIGHT;
	case GP_A:     return UI_KEY_ACCEPT;
	case GP_B:     return UI_KEY_BACK;
	case GP_L1:    return UI_KEY_PREV;
	case GP_R1:    return UI_KEY_NEXT;
	case GP_START: return UI_KEY_MENU;
	case GP_X:     return UI_KEY_ALT;
	case GP_Y:     return UI_KEY_ALT2;
	default:       return -1;
	}
}

void view_notify_backend(enum notify_kind kind, int value)
{
	struct gui_notify n = { .kind = kind, .value = value };

	if (vcore.be->on_notify)
		vcore.be->on_notify(&n);
}


static void quick_toggle(void);
static bool in_quick(void);

static void on_quit_hold(void *ud)
{
	(void)ud;
	vcore.quit_hold = NULL;
	if (!vcore.quit_long) {
		/* no tap: from now on it warns, then acts; a device's menu
		 * is not left by it (the application is all there is on it,
		 * the power key turns it off), nor a game (closed from its
		 * tile or the quick menu: one way for all, view_game_close()) */
		vcore.quit_long = true;
		if (vcore.pf->poweroff || view_game_in_front())
			return;
		vcore.quit_hold = mainloop_add_timer(vcore.ml, HOLD_MS - QUIT_TAP_MS, 0, on_quit_hold,
						     NULL);
		view_notify_backend(NOTIFY_QUIT_HOLD, HOLD_MS - QUIT_TAP_MS);
		return;
	}
	vcore.quit_down = false;
	vcore.quit_sent = true;
	gui_action_post(ACT_QUIT, 0);
}

/* A tap of the quit combo (let go within QUIT_TAP_MS) shows or hides the
 * quick menu. Held on in a menu of a platform without power-off (the PC),
 * the backend warns, and at HOLD_MS it quits; held over a game in front
 * or on a device, nothing. */
static void quit_combo_changed(void)
{
	uint32_t combo = vcore.pf->quit_combo;
	bool held = (input_buttons() & combo) == combo;

	if (held && !vcore.quit_down && !vcore.quit_sent) {
		vcore.quit_down = true;
		vcore.quit_long = false;
		vcore.quit_hold = mainloop_add_timer(vcore.ml, QUIT_TAP_MS, 0, on_quit_hold, NULL);
	} else if (!held && vcore.quit_down) {
		vcore.quit_down = false;
		if (vcore.quit_hold)
			mainloop_timer_cancel(vcore.ml, vcore.quit_hold);
		vcore.quit_hold = NULL;
		if (!vcore.quit_long)
			quick_toggle();
		else
			view_notify_backend(NOTIFY_QUIT_HOLD, 0);	/* its warning, if any, goes */
	}
}

/*
 * The power key. A short press turns the screen off and takes all other
 * input away; a press brings the screen back. Ten seconds later the device
 * really sleeps (the platform's suspend command) until the power key wakes
 * it. That wake press arrives once it is awake again: everything until
 * shortly after NOTIFY_RESUMED is ignored. The game in front stops with
 * the screen (view_video_hold()). Holding the key: past POWER_SHORT_MS the
 * backend hints, letting go then does nothing; at POWER_MENU_MS the power
 * menu comes (sleep, restart, turn off).
 *
 * Waking up (the screen back on) shows the lock screen when the setting
 * says so: every button goes to it, LOCK_PRESSES presses of one button in
 * a row take it away, and only then the game goes on.
 */
static void lock_count(enum gp_button b);
static bool in_power(void);
static void menus_away(void);

static bool lock_wanted(void)
{
	return vcore.be->lock_show && vcore.snap.settings.lock_screen;
}

/*
 * The lock screen is what the screen shows before it goes dark and when it
 * comes on again, never what was under it (round 2's R3: home flashed for
 * a moment before the lock screen): the screen going dark locks first and
 * the backlight goes off only once a frame of the lock screen has gone to
 * the display; coming on (a press, waking from sleep or hibernation) it is
 * there already, the backlight comes on under it. The power menu's Lock
 * locks with the screen on.
 */
static void lock_now(void)
{
	if (!vcore.locked)
		LOGI(TAG, "locked");
	vcore.locked = true;
	vcore.lock_presses = 0;
	vcore.lock_button = GP_NONE;
	vcore.be->lock_show(0);
	view_sticks_follow();	/* the sticks are nothing to it */
}

/* After the frame (be->after_frame): dark, if it is still to be */
static void dark_now(void)
{
	if (!vcore.screen_off)
		return;		/* on again before the frame was drawn */
	LOGI(TAG, "the screen goes dark%s", vcore.locked ? " (locked)" : "");
	gui_action_post(ACT_SCREEN_OFF, 1);
}

static void light_now(void)
{
	if (vcore.screen_off || vcore.asleep)
		return;		/* dark again before the frame was drawn */
	LOGI(TAG, "the screen comes on%s", vcore.locked ? " (locked)" : "");
	gui_action_post(ACT_SCREEN_OFF, 0);
}

static void after_frame(void (*done)(void))
{
	if (vcore.be->after_frame)
		vcore.be->after_frame(done);
	else
		done();
}

void view_screen_on(void)
{
	bool was_locked = vcore.locked;

	if (vcore.deep_sleep)
		mainloop_timer_cancel(vcore.ml, vcore.deep_sleep);
	vcore.deep_sleep = NULL;
	vcore.sleep_held = false;
	vcore.screen_off = false;
	if (lock_wanted() || vcore.locked) {
		lock_now();	/* the presses counted again from none */
		/* locked as it went dark: on at once, the lock is on the display */
		if (was_locked)
			light_now();
		else
			after_frame(light_now);
	} else {
		view_video_hold(false);
		light_now();
	}
}

void view_lock(void)
{
	if (!vcore.be->lock_show || vcore.locked || vcore.screen_off || vcore.asleep || vcore.quit_sent)
		return;
	menus_away();
	view_video_hold(true);	/* the game in front waits, as with the screen dark */
	lock_now();
}

bool view_can_lock(void)
{
	return vcore.be->lock_show != NULL;
}

bool view_locked(void)
{
	return vcore.locked;
}

static void unlock(void)
{
	vcore.locked = false;
	vcore.be->lock_show(-1);
	view_sticks_follow();
	LOGI(TAG, "unlocked");
	view_video_hold(false);
}

/*
 * What must not be cut short holds the sleep (view_sleep_held(): the memory
 * calibration with /data frozen, the games card with the computer, a
 * deletion, an install, an update): the screen stays off and locked, the
 * device sleeps (or hibernates) once that has ended.
 */
static void on_deep_sleep(void *ud)
{
	const char *why = view_sleep_held();

	(void)ud;
	vcore.deep_sleep = NULL;
	if (why) {
		if (!vcore.sleep_held)
			LOGI(TAG, "no sleep: %s", why);
		vcore.sleep_held = true;
		vcore.deep_sleep = mainloop_add_timer(vcore.ml, SCREEN_OFF_MS, 0, on_deep_sleep, NULL);
		return;
	}
	if (vcore.sleep_held)
		LOGI(TAG, "nothing holds the sleep any more: sleeping");
	vcore.sleep_held = false;
	vcore.asleep = true;
	gui_action_post(ACT_SUSPEND, 0);
}

static void menus_away(void)
{
	if (vcore.be->quick_show)
		vcore.be->quick_show(false);
	if (vcore.be->power_show)
		vcore.be->power_show(false);
}

static void screen_off(void)
{
	menus_away();
	view_video_hold(true);
	vcore.screen_off = true;
	if (lock_wanted()) {
		lock_now();
		after_frame(dark_now);	/* the lock screen on the display first */
	} else {
		dark_now();
	}
	if (vcore.pf->suspend || (getenv("BARE_APP_SUSPEND") && *getenv("BARE_APP_SUSPEND")))	/* (tests) */
		vcore.deep_sleep = mainloop_add_timer(vcore.ml, SCREEN_OFF_MS, 0, on_deep_sleep, NULL);
}

void view_power_sleep(void)
{
	if (!vcore.screen_off && !vcore.asleep && !vcore.quit_sent)
		screen_off();
}

void view_power_off(bool restart)
{
	if (vcore.quit_sent)
		return;
	menus_away();
	vcore.quit_sent = true;
	/* dark at once: the device turns off by itself */
	gui_action_post(ACT_SCREEN_OFF, 1);
	gui_action_post(restart ? ACT_REBOOT : ACT_POWER_OFF, 0);
}

/*
 * A menu comes over what had the input (the quick menu, the power menu):
 * what is held lets go there now, where it was pressed (a game, a screen),
 * the sticks too, and none of it goes on to the menu as pressed: its
 * repeats and its release are nobody's (B-1's review: Right held into the
 * quick menu over a game changed the volume there, and the game never
 * saw it let go).
 */
static void let_go(uint32_t held)
{
	static const enum gp_axis axes[] = { GP_AXIS_LX, GP_AXIS_LY, GP_AXIS_RX, GP_AXIS_RY };

	vcore.quick_held = held;
	for (int b = 0; b < GP_COUNT; b++) {
		struct gp_event up = { .type = GP_EV_BUTTON, .code = b, .pressed = false };
		int key;

		if (!(held & GP_BIT(b)))
			continue;
		if (vcore.grab) {
			vcore.grab(&up, vcore.grab_ud);
		} else if ((key = button_to_key((enum gp_button)b)) >= 0) {
			vcore.be->on_key(key, false, false);
		}
	}
	for (size_t i = 0; vcore.grab && i < sizeof(axes) / sizeof(axes[0]); i++) {
		struct gp_event centre = { .type = GP_EV_AXIS, .code = axes[i] };

		vcore.grab(&centre, vcore.grab_ud);
	}
}

/* An event of a button held when a menu came: nobody's until it is let go */
static bool held_before(const struct gp_event *ev)
{
	if (ev->type != GP_EV_BUTTON || !(vcore.quick_held & GP_BIT(ev->code)))
		return false;
	if (!ev->pressed)
		vcore.quick_held &= ~GP_BIT(ev->code);
	return true;
}

void view_power_menu(void)
{
	if (!vcore.be->power_show || vcore.locked || vcore.screen_off || vcore.quit_sent || in_power())
		return;
	if (vcore.be->quick_show)
		vcore.be->quick_show(false);
	let_go(input_buttons() & ~GP_BIT(GP_POWER));
	vcore.be->power_show(true);
}

static bool in_power(void)
{
	return vcore.be->power_shown && vcore.be->power_shown();
}

static void on_power_hold(void *ud)
{
	(void)ud;
	if (!vcore.power_warned) {
		vcore.power_warned = true;
		vcore.power_hold = mainloop_add_timer(vcore.ml, POWER_MENU_MS - POWER_SHORT_MS, 0,
						      on_power_hold, NULL);
		view_notify_backend(NOTIFY_POWER_HOLD, POWER_MENU_MS - POWER_SHORT_MS);
		return;
	}
	vcore.power_hold = NULL;
	vcore.power_down = false;	/* its release does nothing more */
	view_notify_backend(NOTIFY_POWER_HOLD, 0);
	if (vcore.be->power_show) {
		view_power_menu();
	} else {
		/* a backend without the menu: held, it turns off as it did */
		view_power_off(false);
	}
}

static void power_key(const struct gp_event *ev)
{
	if (ev->repeat)
		return;
	if (vcore.asleep || now_ms() < vcore.power_quiet_until || vcore.quit_sent)
		return;
	if (ev->pressed) {
		if (vcore.screen_off) {
			view_screen_on();	/* this press is done: its release does nothing */
		} else if (!vcore.power_down) {
			/* the menu open: it goes, and this is a press as any */
			if (in_power())
				vcore.be->power_show(false);
			vcore.power_down = true;
			vcore.power_warned = false;
			vcore.power_hold = mainloop_add_timer(vcore.ml, POWER_SHORT_MS, 0, on_power_hold, NULL);
		}
		return;
	}
	if (!vcore.power_down)
		return;
	vcore.power_down = false;
	mainloop_timer_cancel(vcore.ml, vcore.power_hold);
	vcore.power_hold = NULL;
	if (vcore.power_warned)
		view_notify_backend(NOTIFY_POWER_HOLD, 0);	/* let go: nothing */
	else
		screen_off();
}

/* The lock screen takes every button: presses count (lock_count()), the
 * releases of what was pressed meanwhile stay here even once unlocked.
 * The volume keys still set the volume. True: it took the event. */
static bool lock_input(const struct gp_event *ev)
{
	if (ev->type == GP_EV_BUTTON && !ev->pressed && (vcore.lock_swallow & GP_BIT(ev->code))) {
		vcore.lock_swallow &= ~GP_BIT(ev->code);
		return true;
	}
	if (!vcore.locked)
		return false;
	if (ev->type == GP_EV_BUTTON) {
		if (ev->code == GP_VOL_UP || ev->code == GP_VOL_DOWN) {
			if (ev->pressed)
				gui_action_post(ACT_VOLUME_STEP, ev->code == GP_VOL_UP ? VIEW_VOLUME_STEP
										 : -VIEW_VOLUME_STEP);
			return true;
		}
		if (ev->pressed && !ev->repeat) {
			vcore.lock_swallow |= GP_BIT(ev->code);
			lock_count(ev->code);
		}
		return true;
	}
	if (ev->type == GP_EV_KEY && ev->pressed && !ev->repeat)
		lock_count(GP_NONE);	/* a keyboard's key: a press too, of "a key" */
	/* the sticks, a mouse, the motion sensor: nothing (no stick is the
	 * D-pad while it is locked: sticks_now()) */
	return true;
}

static void lock_count(enum gp_button b)
{
	uint64_t now = now_ms();

	if (b == vcore.lock_button && vcore.lock_presses > 0 && now - vcore.lock_last_ms <= LOCK_GAP_MS)
		vcore.lock_presses++;
	else
		vcore.lock_presses = 1;
	vcore.lock_button = b;
	vcore.lock_last_ms = now;
	if (vcore.lock_presses >= LOCK_PRESSES)
		unlock();
	else
		vcore.be->lock_show(vcore.lock_presses);
}

static void deliver(const struct gp_event *ev);
static bool power_input(const struct gp_event *ev);

#ifdef CONFIG_SYSMON
static void on_f5_hold(void *ud)
{
	enum sysmon_mode mode;

	(void)ud;
	vcore.f5_hold = NULL;
	vcore.f5_held = true;
	/* hidden -> everything -> over a game only its frame times -> hidden */
	if (!vcore.snap.sysmon.shown)
		mode = SYSMON_FULL;
	else if (!vcore.snap.sysmon.frames_only && view_video_shown() != VIDEO_NONE)
		mode = SYSMON_FRAMES;
	else
		mode = SYSMON_HIDDEN;
	gui_action_post(ACT_SYSMON, mode);
}

/*
 * F5 held shows or hides the system monitor, over everything, also over
 * a game that grabbed the gamepad. Its press is kept back until it is
 * clear which one it is: a short one goes on as press and release when
 * F5 is let go (minimise a game, its own meaning in a game).
 */
static void f5_key(const struct gp_event *ev)
{
	struct gp_event press;

	if (ev->repeat)
		return;
	if (ev->pressed) {
		if (!vcore.f5_down) {
			vcore.f5_down = true;
			vcore.f5_held = false;
			vcore.f5_hold = mainloop_add_timer(vcore.ml, SYSMON_HOLD_MS, 0, on_f5_hold, NULL);
		}
		return;
	}
	if (!vcore.f5_down) {
		deliver(ev);	/* a release whose press was not seen here */
		return;
	}
	vcore.f5_down = false;
	if (vcore.f5_hold)
		mainloop_timer_cancel(vcore.ml, vcore.f5_hold);
	vcore.f5_hold = NULL;
	if (vcore.f5_held)
		return;
	press = *ev;
	press.pressed = true;
	deliver(&press);
	deliver(ev);
}
#endif

/*
 * Auto sleep (Settings > Screen): no press, no stick pushed for that many
 * minutes, the screen goes off as a short press of the power key does (the
 * game pauses, real sleep 10 s later). Not while the media viewer plays,
 * nor while somebody watches the stream, nor while something holds the
 * sleep (view_sleep_held(): the memory calibration, the games card with
 * the computer...).
 */
static void on_auto_sleep_check(void *ud)
{
	int minutes = vcore.snap.settings.auto_sleep;
	struct game_ref g = view_game();

	(void)ud;
	if (minutes <= 0 || vcore.screen_off || vcore.asleep || vcore.locked || vcore.quit_sent)
		return;
	if (view_sleep_held()) {
		/* held: the minutes counted again from when it lets go (not asleep
		 * seconds after the card came back: round 2's review of run 2) */
		vcore.last_input_ms = now_ms();
		return;
	}
	if (now_ms() - vcore.last_input_ms < (uint64_t)minutes * 60000)
		return;
	if (view_video_shown() == VIDEO_GAME && g.def && !strcmp(g.def->id, "media"))
		return;
#ifdef CONFIG_STREAM
	if (vcore.stream_watched)
		return;
#endif
	LOGI(TAG, "auto sleep after %d min", minutes);
	screen_off();
}

void view_input_start(void)
{
	vcore.last_input_ms = now_ms();
	mainloop_add_timer(vcore.ml, AUTO_SLEEP_CHECK_MS, AUTO_SLEEP_CHECK_MS, on_auto_sleep_check, NULL);
}

static void note_use(const struct gp_event *ev)
{
	bool used;

	switch (ev->type) {
	case GP_EV_BUTTON:
	case GP_EV_KEY:
	case GP_EV_MOUSE_BUTTON:
		used = ev->pressed;
		break;
	case GP_EV_AXIS:
		used = ev->value > AUTO_SLEEP_PUSH || ev->value < -AUTO_SLEEP_PUSH;
		break;
	case GP_EV_MOUSE_MOVE:
		used = true;
		break;
	default:
		used = false;	/* the motion sensor moves with the hands at rest */
		break;
	}
	if (used)
		vcore.last_input_ms = now_ms();
}

void view_on_gamepad(const struct gp_event *ev, void *ud)
{
	uint32_t combo = vcore.pf->quit_combo;

	(void)ud;
	note_use(ev);
	if (ev->type == GP_EV_KEY || ev->type == GP_EV_MOUSE_BUTTON || ev->type == GP_EV_MOUSE_MOVE) {
		/* a keyboard and a mouse as they are: only a game in front gets
		 * them (core/input asked view_hid_game_in_front()); presses not while
		 * the screen is off, locked or under the power menu, releases always */
		if ((vcore.screen_off || vcore.asleep) && (ev->type == GP_EV_MOUSE_MOVE || ev->pressed))
			return;
		if ((vcore.locked || in_power()) && (ev->type == GP_EV_MOUSE_MOVE || ev->pressed)) {
			if (vcore.locked && ev->type == GP_EV_KEY)
				lock_input(ev);
			return;
		}
		/* ...or the screen typing into a text (view_input_keys()) */
		if (ev->type == GP_EV_KEY && vcore.grab && vcore.grab_keys && !view_game_in_front()) {
			vcore.grab(ev, vcore.grab_ud);
			return;
		}
		view_video_input(ev);
		return;
	}
	if (ev->type == GP_EV_MOTION) {
		/* to the screen that grabbed the gamepad: a game turns its view by
		 * it (screens/game.c), the motion screen shows it */
		if (!vcore.screen_off && !vcore.asleep && !vcore.locked && vcore.grab && !in_quick() &&
		    !in_power())
			vcore.grab(ev, vcore.grab_ud);
		return;
	}
	if (ev->type == GP_EV_BUTTON) {
		LOGD(TAG, "%s %s%s", gp_button_name(ev->code), ev->pressed ? "down" : "up",
		     ev->repeat ? " (repeat)" : "");
		/* both belong to the view core, also over a game that grabbed the gamepad */
		if (ev->code == GP_POWER) {
			power_key(ev);
			return;
		}
	}
	/* Nobody sees what presses would do. Releases still go: a button held
	 * when the screen went off must not stay pressed in a game. */
	if ((vcore.screen_off || vcore.asleep) && (ev->type == GP_EV_BUTTON ? ev->pressed : ev->value != 0))
		return;
	if (lock_input(ev) || held_before(ev) || power_input(ev))
		return;
	if (ev->type == GP_EV_BUTTON && !(vcore.grab && vcore.grab_all)) {
		if (combo && (GP_BIT(ev->code) & combo)) {
			if (!ev->repeat)
				quit_combo_changed();
			return;
		}
		/* volume keys work everywhere, also in a game that grabbed the gamepad */
		if (ev->pressed && (ev->code == GP_VOL_UP || ev->code == GP_VOL_DOWN))
			gui_action_post(ACT_VOLUME_STEP, ev->code == GP_VOL_UP ? VIEW_VOLUME_STEP
									 : -VIEW_VOLUME_STEP);
#ifdef CONFIG_SYSMON
		if (ev->code == GP_F5 && vcore.snap.sysmon.available) {
			f5_key(ev);
			return;
		}
#endif
	} else if (ev->type == GP_EV_BUTTON && ev->pressed &&
		   (ev->code == GP_VOL_UP || ev->code == GP_VOL_DOWN)) {
		/* the volume keys set the volume also under a grab of all */
		gui_action_post(ACT_VOLUME_STEP, ev->code == GP_VOL_UP ? VIEW_VOLUME_STEP
								 : -VIEW_VOLUME_STEP);
	}
	deliver(ev);
	view_sticks_follow();	/* a menu shown or gone, a screen of its own sticks */
}

/* ---- the sticks in menus ------------------------------------------------ */

/*
 * In the menus the D-pad and both sticks are the same arrows, with the
 * same auto-repeat: core/input makes the sticks' directions (with
 * hysteresis, the stick flag set) and repeats them as the D-pad's. What
 * takes a stick for itself is listed here, and only here, by what is going
 * on, not by the screen: a game running in front that gets the input (its
 * own: the left stick's directions too, GAME_BTN_STICK; the game's screen
 * telling why it did not start or ended is a menu), the input test (the
 * sticks under test, their tune and calibration), the media viewer (a
 * picture zoomed and moved by them), the lock screen (only presses of a
 * button unlock it: lock_input()). The quick menu and the power menu over
 * any of them are menus again.
 */
#define STICKS_BOTH 3u
static unsigned sticks_now(void)
{
	if (in_quick() || in_power())
		return STICKS_BOTH;
	if (vcore.locked)
		return 0u;
	switch (ctx_screen(&vcore.snap)) {
	case SCREEN_INPUT_TEST:
	case SCREEN_MEDIA:
		return 0u;
	default:
		break;
	}
	return view_game_in_front() ? 1u : STICKS_BOTH;
}

void view_sticks_follow(void)
{
	input_set_dpad_sticks(sticks_now());
}

/* ---- the power menu ---------------------------------------------------- */

/* While it is shown: its keys, as the quick menu's (B on release, the
 * volume keys still the volume). What was held when it came lets go where
 * it was pressed. False: not the menu's. */
static bool power_input(const struct gp_event *ev)
{
	int key;

	if (!in_power())
		return false;
	if (ev->type != GP_EV_BUTTON)
		return true;	/* the sticks, the motion sensor: nothing to the game */
	if (ev->code == GP_VOL_UP || ev->code == GP_VOL_DOWN) {
		if (ev->pressed)
			gui_action_post(ACT_VOLUME_STEP, ev->code == GP_VOL_UP ? VIEW_VOLUME_STEP
									 : -VIEW_VOLUME_STEP);
		return true;
	}
	if (ev->code == GP_B) {
		if (!ev->pressed)
			vcore.be->power_show(false);
		return true;
	}
	key = button_to_key(ev->code);
	if (key >= 0)
		vcore.be->on_key(key, ev->pressed, ev->repeat);
	return true;
}

/* ---- the quick menu ---------------------------------------------------- */

static bool in_quick(void)
{
	return vcore.be->quick_shown && vcore.be->quick_shown();
}

/* What was held when it came lets go where it was pressed (let_go()) */
static void quick_toggle(void)
{
	bool show = !in_quick();

	if (!vcore.be->quick_show)
		return;
	if (show)
		let_go(input_buttons() & ~vcore.pf->quit_combo);
	vcore.be->quick_show(show);
}

/* While the menu is shown: its keys. B leaves it when let go (its release
 * would reach what is under it otherwise). False: not the menu's. */
static bool quick_input(const struct gp_event *ev)
{
	int key;

	if (!in_quick())
		return false;
	if (ev->type != GP_EV_BUTTON)
		return true;	/* the sticks, the motion sensor: nothing to the game */
	if (ev->code == GP_B) {
		if (!ev->pressed)
			vcore.be->quick_show(false);
		return true;
	}
	key = button_to_key(ev->code);
	if (key >= 0)
		vcore.be->on_key(key, ev->pressed, ev->repeat);
	return true;
}

/* To the quick menu, the screen that grabbed the gamepad, or as UI keys */
static void deliver(const struct gp_event *ev)
{
	int key;

	if (quick_input(ev))
		return;
	if (vcore.grab) {
		vcore.grab(ev, vcore.grab_ud);
		return;
	}
	if (ev->type != GP_EV_BUTTON)
		return;
	if (ev->code == GP_F5 || ev->code == view_game_minimize_button()) {
		if (ev->pressed && !ev->repeat)
			view_game_unminimize();
		return;
	}
	key = button_to_key(ev->code);
	if (key < 0)
		return;
	if (!vcore.be->on_key(key, ev->pressed, ev->repeat) && key == UI_KEY_BACK && ev->pressed &&
	    !ev->repeat)
		gui_action_post(ACT_BACK, 0);
}

const char *ui_key_name(enum ui_key key)
{
	static const char *const names[UI_KEY_COUNT] = {
		"up", "down", "left", "right", "accept", "back", "prev", "next", "menu", "alt", "alt2",
	};

	return key < UI_KEY_COUNT ? names[key] : "?";
}
