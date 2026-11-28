/*
 * System updates into the other A/B slot (CTX_UPDATE; the SDK's
 * /usr/sbin/ab-state and /usr/sbin/system-update, platform.ab_state and
 * platform.system_update, BARE_APP_AB_STATE and BARE_APP_SYSTEM_UPDATE
 * instead).
 *
 * ACT_UPDATE_SCAN (the update screen opened): the running system's
 * version and the other slot's ("" no system there), and the update files
 * there are for this firmware: *.upd in UPDATE_DIRS, their version from
 * the update.ini they start with (a tar archive: its first member),
 * newest first. ACT_UPDATE_INSTALL (arg: one of those files) runs
 * system-update in the background, its lines read in the control loop
 * into the context (the step, the percent of the unpacking, how it
 * ended). ACT_UPDATE_ROLLBACK: the other slot tried at the next start
 * (ab-state try), then the device restarts.
 *
 * A start that went back from a slot that did not come up (/run/ab-failed,
 * S99ab) is said once (NOTIFY_UPDATE_FAILED) and kept in the context.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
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
#include "gui/notify.h"
#include "hal/platform.h"

#define TAG "update"
#define AB_FAILED "/run/ab-failed"
#define SDK_RELEASE "/etc/sdk-release"

/* Where update files are looked for: the games card (copied there from a
 * computer, a USB disk) and the device's memory; BARE_APP_UPDATE_DIRS
 * (one directory) and BARE_APP_SDK_RELEASE instead for tests */
static const char *update_dirs[] = { "/games/updates", "/games", "/data/updates" };

static struct {
	struct mainloop *ml;
	const char *ab_state, *system_update;
	pid_t pid;		/* system-update running, 0 none */
	int out;
	char line[512];
	size_t len;
	char error[160];	/* its last "system-update: ..." line */
} up = { .out = -1 };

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

/* "name=value" of text into buf ("" none) */
static void value_of(const char *text, const char *name, char *buf, size_t size)
{
	size_t n = strlen(name);

	buf[0] = '\0';
	for (const char *p = text; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
		if (!strncmp(p, name, n) && p[n] == '=') {
			snprintf(buf, size, "%.*s", (int)strcspn(p + n + 1, "\n"), p + n + 1);
			return;
		}
}

/* The update.ini an update file starts with (its first tar member) */
static bool read_ini(const char *path, char *ini, size_t size)
{
	char hdr[512];
	FILE *f = fopen(path, "r");
	unsigned long len;
	size_t n;

	if (!f)
		return false;
	if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) || strncmp(hdr, "update.ini", 100) ||
	    sscanf(hdr + 124, "%11lo", &len) != 1 || len + 1 > size) {
		fclose(f);
		return false;
	}
	n = fread(ini, 1, len, f);
	fclose(f);
	ini[n] = '\0';
	return n == len;
}

static int by_version(const void *a, const void *b)
{
	return strcmp(((const struct update_file *)b)->version, ((const struct update_file *)a)->version);
}

/* The update files of this firmware, newest first */
static int find_files(struct update_file *files, int max)
{
	char ini[1024], mine[32], firmware[32], rel[256];
	int n = 0;
	FILE *f = fopen(setting("BARE_APP_SDK_RELEASE", SDK_RELEASE), "r");
	const char *one = setting("BARE_APP_UPDATE_DIRS", NULL);
	size_t dirs = one ? 1 : sizeof(update_dirs) / sizeof(update_dirs[0]);
	size_t got = f ? fread(rel, 1, sizeof(rel) - 1, f) : 0;

	if (f)
		fclose(f);
	rel[got] = '\0';
	value_of(rel, "FIRMWARE", mine, sizeof(mine));
	if (one)
		update_dirs[0] = one;
	for (size_t d = 0; d < dirs; d++) {
		DIR *dir = opendir(update_dirs[d]);
		struct dirent *e;

		while (dir && (e = readdir(dir)) && n < max) {
			size_t len = strlen(e->d_name);
			struct update_file *u = &files[n];

			if (len < 5 || strcmp(e->d_name + len - 4, ".upd") ||
			    snprintf(u->path, sizeof(u->path), "%s/%s", update_dirs[d], e->d_name) >=
				    (int)sizeof(u->path) ||
			    !read_ini(u->path, ini, sizeof(ini)))
				continue;
			value_of(ini, "FIRMWARE", firmware, sizeof(firmware));
			value_of(ini, "VERSION", u->version, sizeof(u->version));
			if (strcmp(firmware, mine) || !u->version[0]) {
				LOGI(TAG, "%s: for \"%s\", this is \"%s\"", u->path, firmware, mine);
				continue;
			}
			n++;
		}
		if (dir)
			closedir(dir);
	}
	qsort(files, n, sizeof(files[0]), by_version);
	return n;
}

static void scan(void)
{
	char out[256], running[8], slot[2] = "", version[48] = "", other[48] = "";
	struct update_file *files = calloc(UPDATE_FILES_MAX, sizeof(*files));
	const char *state[] = { up.ab_state, NULL };
	struct gui_ctx *c;
	int n = files ? find_files(files, UPDATE_FILES_MAX) : 0;

	if (run(state, out, sizeof(out)) == 0) {
		value_of(out, "running", running, sizeof(running));
		if (running[0] == 'a' || running[0] == 'b') {
			const char *mine[] = { up.ab_state, "version", running, NULL };
			char o[2] = { running[0] == 'a' ? 'b' : 'a', 0 };
			const char *theirs[] = { up.ab_state, "version", o, NULL };

			slot[0] = running[0];
			slot[1] = '\0';
			if (run(mine, out, sizeof(out)) == 0)
				snprintf(version, sizeof(version), "%.*s", (int)strcspn(out, "\n"), out);
			if (run(theirs, out, sizeof(out)) == 0)
				snprintf(other, sizeof(other), "%.*s", (int)strcspn(out, "\n"), out);
		}
	}
	c = ctx_lock();
	c->update.running = slot[0];
	snprintf(c->update.version, sizeof(c->update.version), "%s", version);
	snprintf(c->update.other, sizeof(c->update.other), "%s", other);
	c->update.n_files = n;
	if (n)
		memcpy(c->update.files, files, (size_t)n * sizeof(*files));
	c->update.seq++;
	ctx_unlock(CTX_UPDATE);
	free(files);
	LOGI(TAG, "slot %s: %s, the other: %s, %d update file(s)", slot[0] ? slot : "?", version,
	     other[0] ? other : "none", n);
}

/* ---- installing ------------------------------------------------------------- */

static void set_progress(enum update_state state, int step, int steps, const char *name, int percent,
			 const char *result)
{
	struct gui_ctx *c = ctx_lock();

	c->update.state = state;
	if (step >= 0) {
		c->update.step = step;
		c->update.steps = steps;
		snprintf(c->update.step_name, sizeof(c->update.step_name), "%s", name);
	}
	c->update.percent = percent;
	if (result)
		snprintf(c->update.result, sizeof(c->update.result), "%.*s",
			 (int)sizeof(c->update.result) - 1, result);
	ctx_unlock(CTX_UPDATE);
}

/* One line of system-update: "step N/M NAME", "progress P", "done VERSION",
 * "system-update: what went wrong" */
static void line(const char *l)
{
	int step, steps, p;
	char name[16];

	if (sscanf(l, "step %d/%d %15s", &step, &steps, name) == 3) {
		LOGI(TAG, "step %d/%d %s", step, steps, name);
		set_progress(UPDATE_RUNNING, step, steps, name, -1, NULL);
	} else if (sscanf(l, "progress %d", &p) == 1) {
		struct gui_ctx *c = ctx_lock();
		bool changed = c->update.percent != p;

		c->update.percent = p;
		ctx_unlock(changed ? CTX_UPDATE : 0);
	} else if (!strncmp(l, "done ", 5)) {
		set_progress(UPDATE_RUNNING, -1, 0, NULL, 100, l + 5);
	} else if (!strncmp(l, "system-update: ", 15)) {
		snprintf(up.error, sizeof(up.error), "%.*s", (int)sizeof(up.error) - 1, l + 15);
		LOGW(TAG, "%s", l);
	}
}

static void on_output(int fd, short revents, void *unused)
{
	char buf[256];
	ssize_t n;
	int status = 0;

	(void)revents;
	(void)unused;
	n = read(fd, buf, sizeof(buf));
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return;
	for (ssize_t i = 0; i < n; i++) {
		if (buf[i] == '\n' || up.len == sizeof(up.line) - 1) {
			up.line[up.len] = '\0';
			line(up.line);
			up.len = 0;
			if (buf[i] == '\n')
				continue;
		}
		up.line[up.len++] = buf[i];
	}
	if (n > 0)
		return;
	/* the end of its output: it has ended */
	mainloop_remove_fd(up.ml, fd);
	close(fd);
	up.out = -1;
	while (waitpid(up.pid, &status, 0) < 0 && errno == EINTR)
		;
	up.pid = 0;
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
		LOGI(TAG, "installed: the next start boots it");
		set_progress(UPDATE_DONE, -1, 0, NULL, 100, NULL);
	} else {
		LOGW(TAG, "%s failed (status %#x): %s", up.system_update, status, up.error);
		set_progress(UPDATE_FAILED, -1, 0, NULL, -1, up.error[0] ? up.error : "?");
	}
	scan();	/* the other slot now */
}

/* update file i; asked: its path as the player saw it (B-2's review 1):
 * another file there now (a scan came meanwhile), nothing is done */
static void install(int i, const char *asked)
{
	char path[sizeof(((struct update_file *)0)->path)];
	const struct gui_ctx *c;
	int fds[2];
	pid_t pid;

	if (up.pid || !up.system_update)
		return;
	c = ctx_lock();
	if (i < 0 || i >= c->update.n_files || (asked && strcmp(c->update.files[i].path, asked))) {
		ctx_unlock(0);
		LOGI(TAG, "update file %d is not %s now: nothing done", i, asked ? asked : "?");
		return;
	}
	snprintf(path, sizeof(path), "%s", c->update.files[i].path);
	ctx_unlock(0);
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
		dup2(fds[1], STDERR_FILENO);
		execl(up.system_update, up.system_update, path, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	up.pid = pid;
	up.out = fds[0];
	up.len = 0;
	up.error[0] = '\0';
	LOGI(TAG, "%s %s", up.system_update, path);
	set_progress(UPDATE_RUNNING, 0, 0, "", -1, "");
	mainloop_add_fd(up.ml, up.out, POLLIN, on_output, NULL);
}

/* The other slot tried at the next start, then the restart */
static void rollback(void)
{
	char out[256], running[8];
	const char *state[] = { up.ab_state, NULL };

	if (up.pid || run(state, out, sizeof(out)) != 0)
		return;
	value_of(out, "running", running, sizeof(running));
	if (running[0] != 'a' && running[0] != 'b')
		return;
	{
		const char *try[] = { up.ab_state, "try", running[0] == 'a' ? "b" : "a", NULL };

		if (run(try, out, sizeof(out)) != 0) {
			LOGW(TAG, "ab-state try failed");
			return;
		}
	}
	LOGI(TAG, "the other slot from the next start: restarting");
	gui_action_post(ACT_REBOOT, 0);
}

static int update_init(const struct control_env *env)
{
	struct gui_ctx *c;
	bool failed = access(AB_FAILED, F_OK) == 0;

	up.ml = env->ml;
	up.ab_state = setting("BARE_APP_AB_STATE", env->pf ? env->pf->ab_state : NULL);
	up.system_update = setting("BARE_APP_SYSTEM_UPDATE", env->pf ? env->pf->system_update : NULL);
	c = ctx_lock();
	c->update.available = up.ab_state && up.system_update;
	c->update.last_failed = failed;
	c->update.percent = -1;
	ctx_unlock(CTX_UPDATE);
	/* said once a start, not again when bare_app starts again */
	if (failed && access(AB_FAILED ".told", F_OK) != 0) {
		int fd = open(AB_FAILED ".told", O_CREAT | O_WRONLY | O_CLOEXEC, 0644);

		if (fd >= 0)
			close(fd);
		gui_notify_post(NOTIFY_UPDATE_FAILED, 0);
	}
	return 0;
}

static void update_action(const struct gui_action *a)
{
	const struct gui_ctx *c;
	bool available;

	if (a->type != ACT_UPDATE_SCAN && a->type != ACT_UPDATE_INSTALL && a->type != ACT_UPDATE_ROLLBACK)
		return;
	c = ctx_lock();
	available = c->update.available;
	ctx_unlock(0);
	if (!available)
		return;
	if (a->type == ACT_UPDATE_SCAN)
		scan();
	else if (a->type == ACT_UPDATE_INSTALL)
		install(a->arg, a->data);
	else
		rollback();
}

static void update_deinit(void)
{
	if (up.out >= 0) {
		mainloop_remove_fd(up.ml, up.out);
		close(up.out);
		up.out = -1;
	}
}

const struct control_ops ctl_update = {
	.name = "update",
	.init = update_init,
	.on_action = update_action,
	.deinit = update_deinit,
};
