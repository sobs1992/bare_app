/* Small control modules: application lifetime, navigation, system info. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "control.h"
#include "core/log.h"
#include "core/mainloop.h"
#include "gui/ctx.h"
#include "hal/platform.h"

/* ---- app: quitting, powering off -------------------------------------- */

static struct mainloop *app_loop;
static const char *app_poweroff_avail, *app_reboot_avail, *app_poweroff;

static int app_init(const struct control_env *env)
{
	app_loop = env->ml;
	app_poweroff_avail = env->pf->poweroff;
	app_reboot_avail = env->pf->reboot;
	return 0;
}

static void app_action(const struct gui_action *a)
{
	if (a->type == ACT_POWER_OFF && app_poweroff_avail) {
		LOGI("app", "power off requested");
		app_poweroff = app_poweroff_avail;
		mainloop_quit(app_loop);
	} else if (a->type == ACT_REBOOT && app_reboot_avail) {
		LOGI("app", "restart requested");
		app_poweroff = app_reboot_avail;
		mainloop_quit(app_loop);
	} else if (a->type == ACT_QUIT || a->type == ACT_POWER_OFF || a->type == ACT_REBOOT) {
		LOGI("app", "quit requested");
		mainloop_quit(app_loop);
	}
}

/* main() runs it after the screen has gone back to the console: the
 * platform's poweroff or reboot, NULL to just quit */
const char *control_poweroff_cmd(void)
{
	return app_poweroff;
}

const struct control_ops ctl_app = {
	.name = "app",
	.init = app_init,
	.on_action = app_action,
};

/* ---- nav: screen stack ------------------------------------------------ */

static int nav_init(const struct control_env *env)
{
	struct gui_ctx *c = ctx_lock();

	(void)env;
	c->nav.stack[0] = SCREEN_HOME;
	c->nav.depth = 1;
	ctx_unlock(CTX_NAV);
	return 0;
}

static void nav_action(const struct gui_action *a)
{
	struct gui_ctx *c;
	uint32_t changed = 0;

	if (a->type != ACT_OPEN_SCREEN && a->type != ACT_BACK)
		return;
	c = ctx_lock();
	if (a->type == ACT_OPEN_SCREEN) {
		if (a->arg >= 0 && a->arg < SCREEN_COUNT && c->nav.depth < NAV_DEPTH &&
		    c->nav.stack[c->nav.depth - 1] != (enum screen_id)a->arg) {
			c->nav.stack[c->nav.depth++] = a->arg;
			changed = CTX_NAV;
		}
	} else if (c->nav.depth > 1) {
		/* out of a game (ended, minimised, its error read): home,
		 * wherever it was started from */
		c->nav.depth = c->nav.stack[c->nav.depth - 1] == SCREEN_GAME ? 1 : c->nav.depth - 1;
		changed = CTX_NAV;
	}
	if (changed)
		LOGD("nav", "screen %d, depth %d", c->nav.stack[c->nav.depth - 1], c->nav.depth);
	ctx_unlock(changed);
}

const struct control_ops ctl_nav = {
	.name = "nav",
	.init = nav_init,
	.on_action = nav_action,
};

/* ---- system: what we run on, its clock, values its commands choose ---- */

static const char *clock_cmd;

/*
 * Runs argv[0] with argv and waits for it; its first line of output into
 * out (size > 0), "" if none. Returns the exit status, -1 if it did not run
 * or was killed.
 */
static int run_cmd(const char *const argv[], char *out, size_t size)
{
	int fd[2], status;
	pid_t pid;
	size_t len = 0;
	ssize_t n;

	if (out)
		out[0] = '\0';
	if (out && pipe(fd) < 0) {
		LOGW("system", "pipe: %s", strerror(errno));
		return -1;
	}
	pid = fork();
	if (pid < 0) {
		LOGW("system", "fork: %s", strerror(errno));
		if (out) {
			close(fd[0]);
			close(fd[1]);
		}
		return -1;
	}
	if (pid == 0) {
		if (out) {
			dup2(fd[1], STDOUT_FILENO);
			close(fd[0]);
			close(fd[1]);
		}
		execv(argv[0], (char *const *)argv);
		_exit(127);
	}
	if (out) {
		close(fd[1]);
		while (len + 1 < size && ((n = read(fd[0], out + len, size - 1 - len)) > 0 ||
					 (n < 0 && errno == EINTR)))
			if (n > 0)
				len += (size_t)n;
		out[len] = '\0';
		out[strcspn(out, "\n")] = '\0';
		close(fd[0]);
	}
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/*
 * Values of the device a platform command chooses (struct sys_choice): the
 * GPU's top clock, the level a charge ends at. An environment variable
 * stands in for the command on the PC (tests).
 */
enum { SYS_GPU, SYS_CHARGE, SYS_COUNT };

static const struct {
	const char *env;	/* in place of the platform's command */
	const char *what;	/* for the log */
} sys_choices[SYS_COUNT] = {
	[SYS_GPU]    = { "BARE_APP_GPU_FREQ", "GPU top clock (MHz)" },
	[SYS_CHARGE] = { "BARE_APP_CHARGE_LIMIT", "charge limit (%)" },
};

static const char *choice_cmd[SYS_COUNT];

static struct sys_choice *choice_of(struct gui_ctx *c, int which)
{
	return which == SYS_GPU ? &c->system.gpu : &c->system.charge;
}

/* "<cmd> get": the value, 0 unknown */
static int choice_read(int which)
{
	const char *argv[] = { choice_cmd[which], "get", NULL };
	char out[32];

	return run_cmd(argv, out, sizeof(out)) == 0 ? atoi(out) : 0;
}

/* "<cmd> list": the values to choose from into ch->choices */
static void choice_list(int which, struct sys_choice *ch)
{
	const char *argv[] = { choice_cmd[which], "list", NULL };
	char out[64], *p = out, *end;
	long v;

	ch->n = 0;
	if (run_cmd(argv, out, sizeof(out)) != 0)
		return;
	while (ch->n < SYS_CHOICES_MAX) {
		v = strtol(p, &end, 10);
		if (end == p || v <= 0 || v > 100000)
			break;
		ch->choices[ch->n++] = (int)v;
		p = end;
	}
}

/* "<cmd> set N", N one of the choices; the context then says the value */
static void choice_set(int which, int v)
{
	struct gui_ctx *c;
	char arg[16];
	const char *argv[] = { choice_cmd[which], "set", arg, NULL };
	const struct sys_choice *ch;
	bool known = false;
	int status, i, now;

	if (!choice_cmd[which])
		return;
	c = ctx_lock();
	ch = choice_of(c, which);
	for (i = 0; i < ch->n; i++)
		known |= ch->choices[i] == v;
	ctx_unlock(0);
	if (!known) {
		LOGW("system", "no %s of %d to choose", sys_choices[which].what, v);
		return;
	}
	snprintf(arg, sizeof(arg), "%d", v);
	status = run_cmd(argv, NULL, 0);
	if (status)
		LOGW("system", "%s set %d failed (status %d)", choice_cmd[which], v, status);
	now = choice_read(which);
	LOGI("system", "%s %d", sys_choices[which].what, now);
	c = ctx_lock();
	choice_of(c, which)->now = now;
	ctx_unlock(CTX_SYSTEM);
}

/* "<gpu_freq> hold": the GPU's lowest clock up to its top while a game
 * wants it (game_def.gpu_top); "release" lets the governor choose again */
static void gpu_top(bool on)
{
	static int held = -1;
	const char *argv[] = { choice_cmd[SYS_GPU], on ? "hold" : "release", NULL };
	int status;

	if (!choice_cmd[SYS_GPU] || held == on)
		return;
	held = on;
	status = run_cmd(argv, NULL, 0);
	if (status)
		LOGW("system", "%s %s failed (status %d)", argv[0], argv[1], status);
	else
		LOGI("system", "GPU %s", on ? "held at its top clock" : "released");
}

static int system_init(const struct control_env *env)
{
	const char *pf_cmd[SYS_COUNT] = {
		[SYS_GPU] = env->pf->gpu_freq, [SYS_CHARGE] = env->pf->charge_limit,
	};
	struct sys_choice ch[SYS_COUNT] = { 0 };
	struct gui_ctx *c;
	const char *e;
	char unit[16] = "";
	int i;

	clock_cmd = env->pf->clock;
	for (i = 0; i < SYS_COUNT; i++) {
		e = getenv(sys_choices[i].env);
		choice_cmd[i] = e && *e ? e : pf_cmd[i];
		if (!choice_cmd[i])
			continue;
		choice_list(i, &ch[i]);
		ch[i].now = choice_read(i);
		LOGI("system", "%s %d, %d to choose from", sys_choices[i].what, ch[i].now, ch[i].n);
	}
	gpu_top(false);	/* a hold left by an earlier run (it was killed) goes */
	/* this unit's name, else the platform's */
	e = getenv("BARE_APP_UNIT");
	if (!(e && *e) && env->pf->unit) {
		const char *argv[] = { env->pf->unit, "label", NULL };

		if (run_cmd(argv, unit, sizeof(unit)) == 0 && unit[0])
			e = unit;
	}
	c = ctx_lock();
	snprintf(c->system.platform, sizeof(c->system.platform), "%s", e && *e ? e : env->pf->name);
	/* "" when unknown: wording is the view's business */
	snprintf(c->system.model, sizeof(c->system.model), "%s", platform_model());
	c->system.can_hibernate = env->pf->hibernate != NULL;
	c->system.can_sleep = env->pf->suspend != NULL || (getenv("BARE_APP_SUSPEND") && *getenv("BARE_APP_SUSPEND"));
	c->system.can_set_clock = env->pf->clock != NULL;
	for (i = 0; i < SYS_COUNT; i++)
		*choice_of(c, i) = ch[i];
	ctx_unlock(CTX_SYSTEM);
	return 0;
}

/* "<clock> set 'YYYY-MM-DD hh:mm'": the system time and the RTC */
static void set_clock(const char *when)
{
	int y, mo, d, h, mi, n = 0, status;
	const char *argv[] = { clock_cmd, "set", when, NULL };

	if (!clock_cmd)
		return;
	if (sscanf(when, "%4d-%2d-%2d %2d:%2d%n", &y, &mo, &d, &h, &mi, &n) != 5 ||
	    when[n] || y < 2000 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59) {
		LOGW("system", "bad date and time \"%s\"", when);
		return;
	}
	status = run_cmd(argv, NULL, 0);
	if (status)
		LOGW("system", "%s set failed (status %d)", clock_cmd, status);
	else
		LOGI("system", "date and time set: %s", when);
}

static void system_action(const struct gui_action *a)
{
	struct gui_ctx *c;

	if (a->type == ACT_SET_CLOCK) {
		set_clock(a->str);
	} else if (a->type == ACT_SET_GPU_FREQ) {
		choice_set(SYS_GPU, a->arg);
	} else if (a->type == ACT_GPU_TOP) {
		gpu_top(a->arg != 0);
	} else if (a->type == ACT_SET_CHARGE_LIMIT) {
		choice_set(SYS_CHARGE, a->arg);
	} else if (a->type == ACT_INPUT_DEVICES) {
		c = ctx_lock();
		c->input.devices = (uint32_t)a->arg;
		ctx_unlock(CTX_INPUT);
	}
}

const struct control_ops ctl_system = {
	.name = "system",
	.init = system_init,
	.on_action = system_action,
};
