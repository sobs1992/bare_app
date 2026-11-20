/*
 * Battery (CTX_BATTERY): the history of services/battlog.c, kept all the
 * time bare_app runs. The battery is read every TICK_MS, every
 * TICK_SHOWN_MS while SCREEN_BATTERY is the screen shown; then the summary
 * goes into the context after each reading. What the device does comes
 * from the actions, each closing the interval at once: ACT_GAME_ACTIVE (a
 * game runs or not), ACT_SCREEN_OFF (dark or back), ACT_SET_CLOCK (the
 * jump of the time is no sleep), ACT_SUSPEND (before ctl_power puts the
 * device to sleep: this module comes before it).
 *
 * After ctl_nav: an action that changes the screen has moved the stack
 * when this module looks at it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "control.h"
#include "core/log.h"
#include "core/mainloop.h"
#include "core/util.h"
#include "gui/ctx.h"
#include "hal/platform.h"
#include "services/battlog.h"

#define TAG "battery"
#define TICK_MS 5000
#define TICK_SHOWN_MS 1000

static struct {
	struct mainloop *ml;
	struct battlog *log;
	struct ml_timer *timer;
	bool shown, screen_off, clock_set;
	char game[BATTLOG_KEY];
	unsigned seq;
} bt;

static uint64_t clock_ms(clockid_t id)
{
	struct timespec ts;

	clock_gettime(id, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

/* False while ctl_power has not read the battery yet: the charger unknown */
static bool now_of(struct battlog_now *n)
{
	struct gui_ctx *c = ctx_lock();
	bool known = !c->power.available || c->power.capacity >= 0;

	memset(n, 0, sizeof(*n));
	n->online = c->power.online;
	n->full = c->power.full;
	ctx_unlock(0);
	n->mono_ms = clock_ms(CLOCK_MONOTONIC);
	n->boot_ms = clock_ms(CLOCK_BOOTTIME);
	n->real_ms = clock_ms(CLOCK_REALTIME);
	n->clock_set = bt.clock_set;
	bt.clock_set = false;
	n->state = bt.screen_off ? BATTLOG_SCREEN_OFF : bt.game[0] ? BATTLOG_GAME : BATTLOG_MENU;
	n->game = bt.game;
	return known;
}

static void publish(void)
{
	/* static: big, the control thread's only */
	static struct battlog_info info;
	struct gui_ctx *c;

	battlog_summary(bt.log, &info);
	c = ctx_lock();
	c->battery.info = info;
	c->battery.seq = ++bt.seq;
	ctx_unlock(CTX_BATTERY);
}

static void tick(void *unused)
{
	struct battlog_now n;

	(void)unused;
	if (!now_of(&n))
		return;
	battlog_tick(bt.log, &n);
	if (bt.shown)
		publish();
}

static void set_period(unsigned ms)
{
	mainloop_timer_cancel(bt.ml, bt.timer);
	bt.timer = mainloop_add_timer(bt.ml, ms, ms, tick, NULL);
}

/* "~/" is $HOME's; NULL if there is none */
static const char *log_path(const char *path, char *buf, size_t size)
{
	const char *home = getenv("HOME");

	if (!path || strncmp(path, "~/", 2))
		return path;
	if (!home)
		return NULL;
	snprintf(buf, size, "%s/%s", home, path + 2);
	return buf;
}

static int battery_init(const struct control_env *env)
{
	const char *path = getenv("BARE_APP_BATTERY_LOG");
	struct gui_ctx *c;
	char buf[512];

	bt.ml = env->ml;
	if (!path)
		path = log_path(env->pf->battery_log, buf, sizeof(buf));
	/* the PC's simulated battery (drivers/sim.h), else the first one there is */
	bt.log = battlog_open(NULL, getenv("BARE_APP_SIM_BATTERY"), path,
			      (uint32_t)(clock_ms(CLOCK_REALTIME) / 1000));
	if (!bt.log)
		return 0;
	c = ctx_lock();
	c->battery.available = battlog_battery(bt.log);
	ctx_unlock(CTX_BATTERY);
	/* the first reading once ctl_power has the charger's state (now_of()) */
	bt.timer = mainloop_add_timer(bt.ml, TICK_MS, TICK_MS, tick, NULL);
	return 0;
}

static void battery_action(const struct gui_action *a)
{
	struct gui_ctx *c;
	bool shown;

	if (!bt.log)
		return;
	switch (a->type) {
	case ACT_GAME_ACTIVE:
		if (!strcmp(bt.game, a->str))
			return;
		snprintf(bt.game, sizeof(bt.game), "%.8s", a->str);
		break;
	case ACT_SCREEN_OFF:
		if (bt.screen_off == !!a->arg)
			return;
		bt.screen_off = a->arg;
		break;
	case ACT_SET_CLOCK:
		bt.clock_set = true;
		break;
	case ACT_SUSPEND:
		break;
	case ACT_OPEN_SCREEN:
	case ACT_BACK:
		c = ctx_lock();
		shown = ctx_screen(c) == SCREEN_BATTERY;
		if (!shown)
			c->battery.seq = 0;
		ctx_unlock(shown ? 0 : CTX_BATTERY);
		if (shown == bt.shown)
			return;
		bt.shown = shown;
		set_period(shown ? TICK_SHOWN_MS : TICK_MS);
		LOGD(TAG, shown ? "shown" : "hidden");
		break;
	default:
		return;
	}
	tick(NULL);
}

static void battery_deinit(void)
{
	struct battlog_now n;

	if (!bt.log)
		return;
	mainloop_timer_cancel(bt.ml, bt.timer);
	bt.timer = NULL;
	if (now_of(&n))
		battlog_tick(bt.log, &n);
	battlog_close(bt.log, &n);
	bt.log = NULL;
}

const struct control_ops ctl_battery = {
	.name = "battery",
	.init = battery_init,
	.on_action = battery_action,
	.deinit = battery_deinit,
};
