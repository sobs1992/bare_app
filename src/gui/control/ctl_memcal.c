/*
 * The memory calibration (CTX_MEMCAL; the SDK's /usr/sbin/ddr-calibrate and
 * /usr/sbin/ddr-tune, platform.ddr_calibrate and platform.ddr_tune,
 * BARE_APP_DDR_CALIBRATE and BARE_APP_DDR_TUNE instead; docs/boards/ogu.md
 * of the SDK, "Память: подстройка задержек чтения").
 *
 * ACT_MEMCAL_STATUS (the screen opened): the corrections kept ("ddr-tune":
 * "kept: LINE|none", "applied by U-Boot at this start: CSR:was>now ...")
 * and whether this start uses them, an interrupted run ("ddr-calibrate
 * -s": "unfinished N this|before|running"). ACT_MEMCAL_START runs
 * "ddr-calibrate -p [-r]" in the background, its lines read in the control
 * loop into the context: "progress P", "lane CSR BIT STEPS" (the result's
 * lanes), "result LINE", "fail WHY". ACT_MEMCAL_SAVE keeps the result
 * ("ddr-tune set LINE", or "ddr-tune clear" when nothing needs one), then
 * restarts if asked; ACT_MEMCAL_CLEAR "ddr-tune clear"; ACT_MEMCAL_STOP
 * ends the run (SIGTERM: it puts the memory's registers back). After every
 * end of a run, "ddr-calibrate -R": a run that was killed (SIGKILL, out of
 * memory) left its registers moved and /data frozen; it puts them back.
 * Each event is one update of the context: the screen is built once.
 *
 * While it runs /data is frozen (ddr-calibrate: a word read wrong must not
 * reach the disk): nothing of this loop may write there meanwhile, or it
 * waits with the loop (Stop with it) until the next part of the run thaws
 * it. memcal_running() tells the battery's history to wait, config_hold()
 * the settings; the view keeps the device awake and starts no game
 * (memcal.state, MEMCAL_RUNNING).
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
#include "core/util.h"
#include "gui/ctx.h"
#include "hal/platform.h"
#include "services/config.h"

#define TAG "memcal"

static struct {
	struct mainloop *ml;
	const char *calibrate, *tune;
	pid_t pid;		/* ddr-calibrate running, 0 none */
	bool orphan;		/* one runs that this bare_app did not start (an earlier one died) */
	struct ml_timer *orphan_poll;
	int out;
	char line[512];
	size_t len;
	bool stopped;		/* ACT_MEMCAL_STOP: its end is no failure of its own */
	bool percent_seen;	/* its first "progress P" taken (memcal.percent_start) */
	char why[16];		/* its "fail WHY" */
	char result[256];	/* its "result LINE" */
	int n_lanes;
	struct memcal_lane lanes[MEMCAL_LANES_MAX];
} mc = { .out = -1 };

bool memcal_running(void)
{
	return mc.pid != 0 || mc.orphan;
}

/* $name if set and not empty, else def */
static const char *setting(const char *name, const char *def)
{
	const char *env = getenv(name);

	return env && *env ? env : def;
}

/* argv run, its output (first size - 1 bytes, the rest read away) into out; exit status, -1 */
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
	/* the rest read away: closed early, it would die of SIGPIPE and its status be lost */
	for (char rest[256]; (n = read(fd[0], rest, sizeof(rest))) > 0 || (n < 0 && errno == EINTR);)
		;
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
 * The kept line's lanes, and whether this start applied them all (an
 * older U-Boot, which does not say the line it read): each "CSR+N" of the
 * line is "CSR:was>now" in what U-Boot did, now = was + N (a lane at the
 * end of its range counts as applied too: U-Boot stops there)
 */
static int kept_lanes(const char *kept, const char *applied, bool *used)
{
	char buf[512], *save = NULL;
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

static void orphan_check(void *unused);
static void restore(void);

/* What is kept and an interrupted run, read outside the context's lock */
struct status {
	int kept;
	bool used;
	int unfinished;
	enum memcal_unfinished kind;
};

static void read_status(struct status *st)
{
	char out[2048], kept[512], applied[768], read_line[512], unf[32];
	const char *tune[] = { mc.tune, NULL };
	const char *cal[] = { mc.calibrate, "-s", NULL };

	*st = (struct status){ .kept = -1 };
	if (run(tune, out, sizeof(out)) == 0) {
		after(out, "kept: ", kept, sizeof(kept));
		after(out, "applied by U-Boot at this start: ", applied, sizeof(applied));
		after(out, "line U-Boot read at this start: ", read_line, sizeof(read_line));
		if (!strcmp(kept, "none")) {
			st->kept = 0;
			st->used = !strcmp(applied, "nothing");
		} else {
			st->kept = kept_lanes(kept, applied, &st->used);
		}
		/* U-Boot says the line it read (patch 0020 of 2026-11-25): in use = the line kept;
		 * a "CSR@+N" lane BL2 trained where it belongs is not moved, so not in "applied" */
		if (read_line[0])
			st->used = !strcmp(read_line, kept);
	}
	if (!mc.pid && run(cal, out, sizeof(out)) == 0) {
		after(out, "unfinished ", unf, sizeof(unf));
		st->unfinished = atoi(unf);
		st->kind = strstr(unf, " running") ? MEMCAL_UNF_RUNNING :
			   strstr(unf, " this") ? MEMCAL_UNF_THIS :
			   strstr(unf, " before") ? MEMCAL_UNF_BEFORE : MEMCAL_UNF_NONE;
		if (st->kind == MEMCAL_UNF_RUNNING && !mc.orphan && !mc.orphan_poll)
			mc.orphan_poll = mainloop_add_timer(mc.ml, 0, 0, orphan_check, NULL);
		if (st->kind == MEMCAL_UNF_THIS)
			restore();	/* a kill nobody saw: -R ("nothing" if done already) */
	}
	LOGI(TAG, "kept: %d lane(s)%s, interrupted run: %d part(s) (%d)", st->kept,
	     st->used ? "" : " (not used yet)", st->unfinished, st->kind);
}

static void restore(void);
static void publish(int state, int percent, bool with_status);

/*
 * A run that an earlier bare_app started (it died meanwhile; ddr-calibrate
 * goes on): the same guards as for one of ours (memcal_running(), the
 * view by unfinished_kind RUNNING) until "-s" no longer says "running",
 * then -R as after our own runs.
 */
static void orphan_check(void *unused)
{
	char out[64], unf[32];
	const char *cal[] = { mc.calibrate, "-s", NULL };
	bool running;

	(void)unused;
	mc.orphan_poll = NULL;
	unf[0] = '\0';
	running = run(cal, out, sizeof(out)) == 0 && (after(out, "unfinished ", unf, sizeof(unf)),
						      strstr(unf, " running") != NULL);
	/* killed at this start while no bare_app watched it: its registers back now */
	if (!running && !mc.pid && strstr(unf, " this"))
		restore();
	if (running) {
		if (!mc.orphan) {
			LOGW(TAG, "a calibration started before runs: waiting for it");
			config_hold(true);
		}
		mc.orphan = true;
		mc.orphan_poll = mainloop_add_timer(mc.ml, 5000, 0, orphan_check, NULL);
		return;
	}
	if (mc.orphan) {
		LOGI(TAG, "the calibration started before has ended");
		mc.orphan = false;
		restore();
		config_hold(false);
		publish(-1, 0, true);
	}
}

/*
 * One update of the context: the state (-1: as it is) with what goes with
 * it, and if with_status what is kept and an interrupted run, read anew
 */
static void publish(int state, int percent, bool with_status)
{
	struct status st;
	struct gui_ctx *c;

	if (with_status)
		read_status(&st);
	c = ctx_lock();
	if (state >= 0) {
		c->memcal.state = (enum memcal_state)state;
		c->memcal.percent = percent;
		if (state == MEMCAL_RUNNING) {
			c->memcal.started_ms = now_ms();
			c->memcal.percent_start = -1;
		}
		if (state == MEMCAL_DONE) {
			c->memcal.n_lanes = mc.n_lanes;
			memcpy(c->memcal.lanes, mc.lanes, sizeof(mc.lanes));
			snprintf(c->memcal.line, sizeof(c->memcal.line), "%s", mc.result);
		}
		if (state == MEMCAL_FAILED)
			snprintf(c->memcal.why, sizeof(c->memcal.why), "%s", mc.why);
	}
	if (with_status) {
		c->memcal.kept = st.kept;
		c->memcal.kept_used = st.used;
		if (!mc.pid) {
			c->memcal.unfinished = st.unfinished;
			c->memcal.unfinished_kind = st.kind;
		}
		c->memcal.seq++;
	}
	ctx_unlock(CTX_MEMCAL);
}

/* "ddr-calibrate -R": a killed run's registers back, /data thawed */
static void restore(void)
{
	char out[256];
	const char *argv[] = { mc.calibrate, "-R", NULL };
	int rc = run(argv, out, sizeof(out));

	out[strcspn(out, "\n")] = '\0';
	if (rc != 0 || strncmp(out, "nothing", 7))
		LOGW(TAG, "%s -R: %s (exit %d)", mc.calibrate, out, rc);
}

/* ---- the run --------------------------------------------------------------- */

/* One line of ddr-calibrate -p */
static void line(const char *l)
{
	int p, bit, steps;
	unsigned csr;

	if (sscanf(l, "progress %d", &p) == 1) {
		struct gui_ctx *c = ctx_lock();
		bool changed = c->memcal.percent != p || !mc.percent_seen;

		c->memcal.percent = p;
		if (!mc.percent_seen) {
			c->memcal.percent_start = p;	/* a run gone on with starts past 0 */
			c->memcal.started_ms = now_ms();	/* the minutes left count from here */
		}
		mc.percent_seen = true;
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
	restore();		/* killed: its registers were left moved */
	if (!mc.orphan)
		config_hold(false);	/* /data thawed: the settings that waited */
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && !mc.stopped && !mc.why[0]) {
		LOGI(TAG, "done: %d lane(s) to correct", mc.n_lanes);
		publish(MEMCAL_DONE, 100, true);
	} else {
		if (mc.stopped)
			snprintf(mc.why, sizeof(mc.why), "stopped");
		else if (!mc.why[0] && WIFSIGNALED(st))
			snprintf(mc.why, sizeof(mc.why), "killed");
		LOGW(TAG, "%s ended (status %#x): %s", mc.calibrate, st, mc.why[0] ? mc.why : "?");
		publish(MEMCAL_FAILED, -1, true);	/* with an interrupted run left, or not */
	}
}

static void start(bool resume)
{
	int fds[2];
	pid_t pid;

	if (mc.pid || !mc.calibrate)
		return;
	if (mc.orphan) {	/* one runs already: its own would only fail "busy" */
		LOGW(TAG, "not started: a calibration started before runs");
		return;
	}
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
	mc.percent_seen = false;
	mc.why[0] = '\0';
	mc.result[0] = '\0';
	mc.n_lanes = 0;
	config_hold(true);	/* it freezes /data */
	LOGI(TAG, "%s -p%s", mc.calibrate, resume ? " -r" : "");
	publish(MEMCAL_RUNNING, 0, false);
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
			publish(MEMCAL_FAILED, -1, true);
			return;
		}
	}
	LOGI(TAG, "kept: %s", keep[0] ? keep : "none");
	publish(MEMCAL_SAVED, -1, true);
	if (restart)
		gui_action_post(ACT_REBOOT, 0);
}

static void clear(void)
{
	char out[256];
	const char *argv[] = { mc.tune, "clear", NULL };

	if (run(argv, out, sizeof(out)) != 0)
		LOGW(TAG, "ddr-tune clear failed");
	publish(-1, 0, true);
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
	/* a run of an earlier bare_app (it died): "-s" alone, a few ms */
	if (mc.calibrate && mc.tune)
		orphan_check(NULL);
	if (mc.orphan) {
		c = ctx_lock();
		c->memcal.unfinished_kind = MEMCAL_UNF_RUNNING;
		ctx_unlock(CTX_MEMCAL);
	}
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
		publish(-1, 0, true);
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
		if (!mc.pid && !mc.orphan)
			save(a->arg != 0);
		break;
	case ACT_MEMCAL_DISCARD:
		if (!mc.pid)
			publish(MEMCAL_IDLE, -1, true);
		break;
	case ACT_MEMCAL_CLEAR:
		if (!mc.pid && !mc.orphan)
			clear();
		break;
	default:
		break;
	}
}

static void memcal_deinit(void)
{
	if (mc.orphan_poll) {
		mainloop_timer_cancel(mc.ml, mc.orphan_poll);
		mc.orphan_poll = NULL;
	}
	if (mc.pid) {
		/* it puts the registers back and thaws /data before the power goes */
		kill(mc.pid, SIGTERM);
		while (waitpid(mc.pid, NULL, 0) < 0 && errno == EINTR)
			;
		mc.pid = 0;
		restore();
		config_hold(false);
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
