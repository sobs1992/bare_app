/*
 * The memory calibration (CTX_MEMCAL; the SDK's /usr/sbin/ddr-calibrate and
 * /usr/sbin/ddr-tune, platform.ddr_calibrate and platform.ddr_tune,
 * BARE_APP_DDR_CALIBRATE and BARE_APP_DDR_TUNE instead; docs/boards/ogu.md
 * of the SDK, "Память: подстройка задержек чтения").
 *
 * ACT_MEMCAL_STATUS (the screen opened): the corrections kept ("ddr-tune":
 * "kept: LINE|none", "applied by U-Boot at this start: CSR:was>now ...")
 * and whether this start uses them, an interrupted run ("ddr-calibrate
 * -s": "unfinished N"). ACT_MEMCAL_START runs "ddr-calibrate -p [-r]" in
 * the background, its lines read in the control loop into the context:
 * "progress P", "lane CSR BIT STEPS" (the result's lanes), "result LINE",
 * "fail WHY". ACT_MEMCAL_SAVE keeps the result ("ddr-tune set LINE"), then
 * restarts if asked; ACT_MEMCAL_CLEAR "ddr-tune clear"; ACT_MEMCAL_STOP
 * ends the run (SIGTERM: it puts the memory's registers back).
 *
 * While it runs /data is frozen (ddr-calibrate: a word read wrong must not
 * reach the disk): memcal_running() tells the battery's history, written
 * there from this loop, to wait.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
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

#define TAG "memcal"

static struct {
	struct mainloop *ml;
	const char *calibrate, *tune;
	pid_t pid;		/* ddr-calibrate running, 0 none */
	int out;
	char line[512];
	size_t len;
	bool stopped;		/* ACT_MEMCAL_STOP: its end is no failure of its own */
	char why[16];		/* its "fail WHY" */
	char result[256];	/* its "result LINE" */
	int n_lanes;
	struct memcal_lane lanes[MEMCAL_LANES_MAX];
} mc = { .out = -1 };

bool memcal_running(void)
{
	return mc.pid != 0;
}

/* $name if set and not empty, else def */
static const char *setting(const char *name, const char *def)
{
	const char *env = getenv(name);

	return env && *env ? env : def;
}

/* argv run, its output (first size - 1 bytes) into out; exit status, -1 */
static int run(const char *const argv[], char *out, size_t size)
{
	int fd[2], status;
	size_t len = 0;
	ssize_t n;
	pid_t pid;

	out[0] = '\0';
	if (pipe2(fd, O_CLOEXEC) < 0)
		return -1;
	pid = fork();
	if (pid < 0) {
		close(fd[0]);
		close(fd[1]);
		return -1;
	}
	if (pid == 0) {
		sigset_t none;

		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		dup2(fd[1], STDOUT_FILENO);
		execv(argv[0], (char *const *)argv);
		_exit(127);
	}
	close(fd[1]);
	while (len + 1 < size && ((n = read(fd[0], out + len, size - 1 - len)) > 0 ||
				 (n < 0 && errno == EINTR)))
		if (n > 0)
			len += (size_t)n;
	out[len] = '\0';
	close(fd[0]);
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* the rest of the line of text that starts with prefix, into buf ("" none) */
static void after(const char *text, const char *prefix, char *buf, size_t size)
{
	size_t n = strlen(prefix);

	buf[0] = '\0';
	for (const char *p = text; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
		if (!strncmp(p, prefix, n)) {
			snprintf(buf, size, "%.*s", (int)strcspn(p + n, "\n"), p + n);
			return;
		}
}

/*
 * The kept line's lanes, and whether this start applied them all: each
 * "CSR+N" of the line is "CSR:was>now" in what U-Boot did, now = was + N
 * (a lane at the end of its range counts as applied too: U-Boot stops there)
 */
static int kept_lanes(const char *kept, const char *applied, bool *used)
{
	char buf[256], *save = NULL;
	int n = 0;

	*used = true;
	snprintf(buf, sizeof(buf), "%s", kept);
	for (char *t = strtok_r(buf, " ", &save); t; t = strtok_r(NULL, " ", &save)) {
		char key[8];
		const char *a;
		unsigned was, now;
		long steps = strtol(t + 5, NULL, 16);

		n++;
		snprintf(key, sizeof(key), "%.5s:", t);
		a = strstr(applied, key);
		if (!a || sscanf(a + 6, "%x>%x", &was, &now) != 2 ||
		    ((long)now - (long)was != steps && now != 0 && now != 0x3f))
			*used = false;
	}
	return n;
}

static void status(void)
{
	char out[1024], kept[256], applied[512], unf[16];
	const char *tune[] = { mc.tune, NULL };
	const char *cal[] = { mc.calibrate, "-s", NULL };
	int n = -1, unfinished = 0;
	bool used = false;
	struct gui_ctx *c;

	if (run(tune, out, sizeof(out)) == 0) {
		after(out, "kept: ", kept, sizeof(kept));
		after(out, "applied by U-Boot at this start: ", applied, sizeof(applied));
		if (!strcmp(kept, "none")) {
			n = 0;
			used = !strcmp(applied, "nothing");
		} else {
			n = kept_lanes(kept, applied, &used);
		}
	}
	if (!mc.pid && run(cal, out, sizeof(out)) == 0) {
		after(out, "unfinished ", unf, sizeof(unf));
		unfinished = atoi(unf);
	}
	c = ctx_lock();
	c->memcal.kept = n;
	c->memcal.kept_used = used;
	if (!mc.pid)
		c->memcal.unfinished = unfinished;
	c->memcal.seq++;
	ctx_unlock(CTX_MEMCAL);
	LOGI(TAG, "kept: %d lane(s)%s, interrupted run: %d part(s)", n, used ? "" : " (not used yet)", unfinished);
}

/* ---- the run --------------------------------------------------------------- */

static void set_state(enum memcal_state state, int percent)
{
	struct gui_ctx *c = ctx_lock();

	c->memcal.state = state;
	c->memcal.percent = percent;
	if (state == MEMCAL_DONE) {
		c->memcal.n_lanes = mc.n_lanes;
		memcpy(c->memcal.lanes, mc.lanes, sizeof(mc.lanes));
		snprintf(c->memcal.line, sizeof(c->memcal.line), "%s", mc.result);
	}
	if (state == MEMCAL_FAILED)
		snprintf(c->memcal.why, sizeof(c->memcal.why), "%s", mc.why);
	ctx_unlock(CTX_MEMCAL);
}

/* One line of ddr-calibrate -p */
static void line(const char *l)
{
	int p, bit, steps;
	unsigned csr;

	if (sscanf(l, "progress %d", &p) == 1) {
		struct gui_ctx *c = ctx_lock();
		bool changed = c->memcal.percent != p;

		c->memcal.percent = p;
		ctx_unlock(changed ? CTX_MEMCAL : 0);
	} else if (sscanf(l, "lane %x %d %d", &csr, &bit, &steps) == 3) {
		if (mc.n_lanes < MEMCAL_LANES_MAX)
			mc.lanes[mc.n_lanes++] = (struct memcal_lane){ .bit = bit, .steps = steps };
	} else if (!strncmp(l, "result ", 7) || !strcmp(l, "result")) {
		snprintf(mc.result, sizeof(mc.result), "%.*s", (int)sizeof(mc.result) - 1, l[6] ? l + 7 : "");
		LOGI(TAG, "result: %s", mc.result[0] ? mc.result : "nothing to correct");
	} else if (!strncmp(l, "fail ", 5)) {
		snprintf(mc.why, sizeof(mc.why), "%.*s", (int)sizeof(mc.why) - 1, l + 5);
		LOGW(TAG, "%s", l);
	}
}

static void on_output(int fd, short revents, void *unused)
{
	char buf[256];
	ssize_t n;
	int st = 0;

	(void)revents;
	(void)unused;
	n = read(fd, buf, sizeof(buf));
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return;
	for (ssize_t i = 0; i < n; i++) {
		if (buf[i] == '\n' || mc.len == sizeof(mc.line) - 1) {
			mc.line[mc.len] = '\0';
			line(mc.line);
			mc.len = 0;
			if (buf[i] == '\n')
				continue;
		}
		mc.line[mc.len++] = buf[i];
	}
	if (n > 0)
		return;
	/* the end of its output: it has ended */
	mainloop_remove_fd(mc.ml, fd);
	close(fd);
	mc.out = -1;
	while (waitpid(mc.pid, &st, 0) < 0 && errno == EINTR)
		;
	mc.pid = 0;
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && !mc.stopped) {
		LOGI(TAG, "done: %d lane(s) to correct", mc.n_lanes);
		set_state(MEMCAL_DONE, 100);
	} else {
		if (mc.stopped)
			snprintf(mc.why, sizeof(mc.why), "stopped");
		LOGW(TAG, "%s ended (status %#x): %s", mc.calibrate, st, mc.why[0] ? mc.why : "?");
		set_state(MEMCAL_FAILED, -1);
	}
	status();	/* an interrupted run left, or not */
}

static void start(bool resume)
{
	int fds[2];
	pid_t pid;

	if (mc.pid || !mc.calibrate)
		return;
	if (pipe2(fds, O_CLOEXEC) < 0)
		return;
	pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return;
	}
	if (pid == 0) {
		sigset_t none;

		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		dup2(fds[1], STDOUT_FILENO);
		if (resume)
			execl(mc.calibrate, mc.calibrate, "-p", "-r", (char *)NULL);
		else
			execl(mc.calibrate, mc.calibrate, "-p", (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	mc.pid = pid;
	mc.out = fds[0];
	mc.len = 0;
	mc.stopped = false;
	mc.why[0] = '\0';
	mc.result[0] = '\0';
	mc.n_lanes = 0;
	LOGI(TAG, "%s -p%s", mc.calibrate, resume ? " -r" : "");
	set_state(MEMCAL_RUNNING, 0);
	mainloop_add_fd(mc.ml, mc.out, POLLIN, on_output, NULL);
}

static void save(bool restart)
{
	char out[256], keep[256];
	const struct gui_ctx *c = ctx_lock();

	snprintf(keep, sizeof(keep), "%s", c->memcal.line);
	ctx_unlock(0);
	{
		const char *set[] = { mc.tune, "set", keep, NULL };
		const char *none[] = { mc.tune, "clear", NULL };

		/* nothing to correct: no corrections kept either */
		if (run(keep[0] ? set : none, out, sizeof(out)) != 0) {
			LOGW(TAG, "ddr-tune %s failed", keep[0] ? "set" : "clear");
			snprintf(mc.why, sizeof(mc.why), "save");
			set_state(MEMCAL_FAILED, -1);
			return;
		}
	}
	LOGI(TAG, "kept: %s", keep[0] ? keep : "none");
	set_state(MEMCAL_SAVED, -1);
	status();
	if (restart)
		gui_action_post(ACT_REBOOT, 0);
}

static void clear(void)
{
	char out[256];
	const char *argv[] = { mc.tune, "clear", NULL };

	if (run(argv, out, sizeof(out)) != 0)
		LOGW(TAG, "ddr-tune clear failed");
	status();
}

static int memcal_init(const struct control_env *env)
{
	struct gui_ctx *c;

	mc.ml = env->ml;
	mc.calibrate = setting("BARE_APP_DDR_CALIBRATE", env->pf ? env->pf->ddr_calibrate : NULL);
	mc.tune = setting("BARE_APP_DDR_TUNE", env->pf ? env->pf->ddr_tune : NULL);
	c = ctx_lock();
	c->memcal.available = mc.calibrate && mc.tune;
	c->memcal.kept = -1;
	c->memcal.percent = -1;
	ctx_unlock(CTX_MEMCAL);
	return 0;
}

static void memcal_action(const struct gui_action *a)
{
	const struct gui_ctx *c;
	bool available;

	if (a->type < ACT_MEMCAL_STATUS || a->type > ACT_MEMCAL_CLEAR)
		return;
	c = ctx_lock();
	available = c->memcal.available;
	ctx_unlock(0);
	if (!available)
		return;
	switch (a->type) {
	case ACT_MEMCAL_STATUS:
		status();
		break;
	case ACT_MEMCAL_START:
		start(a->arg != 0);
		break;
	case ACT_MEMCAL_STOP:
		if (mc.pid) {
			mc.stopped = true;
			kill(mc.pid, SIGTERM);	/* it puts the registers back, thaws /data */
		}
		break;
	case ACT_MEMCAL_SAVE:
		if (!mc.pid)
			save(a->arg != 0);
		break;
	case ACT_MEMCAL_DISCARD:
		if (!mc.pid) {
			set_state(MEMCAL_IDLE, -1);
			status();
		}
		break;
	case ACT_MEMCAL_CLEAR:
		if (!mc.pid)
			clear();
		break;
	default:
		break;
	}
}

static void memcal_deinit(void)
{
	if (mc.pid) {
		kill(mc.pid, SIGTERM);
		while (waitpid(mc.pid, NULL, 0) < 0 && errno == EINTR)
			;
		mc.pid = 0;
	}
	if (mc.out >= 0) {
		mainloop_remove_fd(mc.ml, mc.out);
		close(mc.out);
		mc.out = -1;
	}
}

const struct control_ops ctl_memcal = {
	.name = "memcal",
	.init = memcal_init,
	.on_action = memcal_action,
	.deinit = memcal_deinit,
};
