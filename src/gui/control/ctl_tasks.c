/*
 * Task manager (CTX_TASKS): while SCREEN_TASKS is the screen shown, the
 * threads and processes (services/tasks.c) and the system's loads
 * (services/sysmon.c) are read every second. The first sample comes at
 * once with the loads unknown, the second soon after with them. Another
 * screen over it, or going back, stops the readings (and panfrost's
 * profiling, which tasks_close() switches back off).
 *
 * After ctl_nav: an action that changes the screen has moved the stack
 * when this module looks at it.
 */
#include "control.h"
#include "core/log.h"
#include "core/mainloop.h"
#include "core/util.h"
#include "gui/ctx.h"
#include "services/sysmon.h"
#include "services/tasks.h"

#define TAG "tasks"
#define FIRST_MS 400		/* the second sample: loads over this long */
#define PERIOD_MS 1000

static struct {
	struct mainloop *ml;
	struct sysmon *mon;
	struct tasks *tasks;
	struct ml_timer *timer;
	unsigned seq;
} tm;

static void take(void *unused)
{
	/* static: two big structures, the control thread's only */
	static struct sysmon_info sys;
	static struct tasks_info tasks;
	struct gui_ctx *c;
	uint64_t now = now_ms();

	(void)unused;
	sysmon_sample(tm.mon, now, &sys);
	tasks_sample(tm.tasks, now, &tasks);
	c = ctx_lock();
	c->tasks.sys = sys;
	c->tasks.tasks = tasks;
	c->tasks.seq = ++tm.seq;
	ctx_unlock(CTX_TASKS);
}

static void stop(void)
{
	struct gui_ctx *c;

	if (!tm.tasks)
		return;
	mainloop_timer_cancel(tm.ml, tm.timer);
	tm.timer = NULL;
	tasks_close(tm.tasks);
	tm.tasks = NULL;
	sysmon_close(tm.mon);
	tm.mon = NULL;
	c = ctx_lock();
	c->tasks.seq = 0;
	ctx_unlock(CTX_TASKS);
	LOGI(TAG, "stopped");
}

static void start(void)
{
	if (tm.tasks)
		return;
	tm.mon = sysmon_open(NULL);
	tm.tasks = tasks_open(NULL);
	if (!tm.mon || !tm.tasks) {
		LOGW(TAG, "cannot read the system");
		sysmon_close(tm.mon);
		tasks_close(tm.tasks);
		tm.mon = NULL;
		tm.tasks = NULL;
		return;
	}
	tm.seq = 0;
	take(NULL);
	tm.timer = mainloop_add_timer(tm.ml, FIRST_MS, PERIOD_MS, take, NULL);
	LOGI(TAG, "started");
}

static int tasks_init(const struct control_env *env)
{
	struct gui_ctx *c;

	tm.ml = env->ml;
	c = ctx_lock();
	c->tasks.available = true;
	ctx_unlock(CTX_TASKS);
	return 0;
}

static void tasks_action(const struct gui_action *a)
{
	struct gui_ctx *c;
	bool shown;

	if (a->type != ACT_OPEN_SCREEN && a->type != ACT_BACK)
		return;
	c = ctx_lock();
	shown = ctx_screen(c) == SCREEN_TASKS;
	ctx_unlock(0);
	if (shown)
		start();
	else
		stop();
}

const struct control_ops ctl_tasks = {
	.name = "tasks",
	.init = tasks_init,
	.on_action = tasks_action,
	.deinit = stop,
};
