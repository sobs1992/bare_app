/*
 * System updates into the other A/B slot (CTX_UPDATE; the SDK's
 * /usr/sbin/ab-state and /usr/sbin/system-update, platform.ab_state and
 * platform.system_update, BARE_APP_AB_STATE and BARE_APP_SYSTEM_UPDATE
 * instead).
 *
 * ACT_UPDATE_SCAN (the update screen opened): the running system's
 * version and build number and the other slot's ("" no system there;
 * ab-state release: their /etc/sdk-release), and the update files there
 * are for this firmware: *.upd in UPDATE_DIRS, their version and build
 * number from the update.ini they start with (a tar archive: its first
 * member), by build number, newest first, those without one (made before
 * build numbers) last, by version. ACT_UPDATE_INSTALL (arg: one of those files) runs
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
	char build[UPDATE_BUILD_MAX];	/* the build number of the file it installs */
} up = { .out = -1 };

/* Update files looked at in one scan at most (UPDATE_FILES_MAX of them, the
 * newest, are shown) */
#define SCAN_MAX 64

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

/* A build number as BUILD= says it: digits, "-dirty" after them (a tree
 * with changes not committed); its number, -1 none (empty, anything else) */
static int build_number(const char *s)
{
	long n = 0;
	const char *p = s;

	for (; *p >= '0' && *p <= '9'; p++) {
		n = n * 10 + (*p - '0');
		if (n > 999999999)
			return -1;
	}
	if (p == s || (*p && strcmp(p, "-dirty")))
		return -1;
	return (int)n;
}

/* BUILD= of text into build ("" none or not a build number), its number */
static int build_of(const char *text, char *build, size_t size)
{
	int n;

	value_of(text, "BUILD", build, size);
	n = build_number(build);
	if (n < 0)
		build[0] = '\0';
	return n;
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

/* The newest first: by build number, those without one after all with
 * one, by version (as before build numbers), by path (the same file in
 * two places, always in one order) */
static int newest_first(const void *pa, const void *pb)
{
	const struct update_file *a = pa, *b = pb;
	int c;

	if ((a->number >= 0) != (b->number >= 0))
		return a->number >= 0 ? -1 : 1;
	if (a->number != b->number)
		return a->number > b->number ? -1 : 1;
	c = strcmp(b->version, a->version);
	return c ? c : strcmp(a->path, b->path);
}

/* The update files of this firmware, newest first (newest_first()): all of
 * them read (max at most), sorted */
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
			u->number = build_of(ini, u->build, sizeof(u->build));
			n++;
		}
		if (dir)
			closedir(dir);
	}
	qsort(files, n, sizeof(files[0]), newest_first);
	return n;
}

/* A slot's system (ab-state release SLOT: its /etc/sdk-release): version
 * "<built> <SDK commit>", build number; false no system there */
static bool slot_release(char slot, char *version, size_t vsize, char *build, size_t bsize, int *number)
{
	char out[512], built[16], sdk[32];
	const char s[2] = { slot, 0 };
	const char *argv[] = { up.ab_state, "release", s, NULL };

	version[0] = build[0] = '\0';
	*number = -1;
	if (run(argv, out, sizeof(out)) != 0 || !out[0])
		return false;
	value_of(out, "BUILT", built, sizeof(built));
	value_of(out, "SDK", sdk, sizeof(sdk));
	snprintf(version, vsize, "%s%s%s", built, built[0] && sdk[0] ? " " : "", sdk);
	*number = build_of(out, build, bsize);
	return true;
}

static void scan(void)
{
	char out[256], running[8], slot[2] = "", version[48] = "", other[48] = "";
	char build[UPDATE_BUILD_MAX] = "", other_build[UPDATE_BUILD_MAX] = "";
	int number = -1, other_number;
	struct update_file *files = calloc(SCAN_MAX, sizeof(*files));
	const char *state[] = { up.ab_state, NULL };
	struct gui_ctx *c;
	int n = files ? find_files(files, SCAN_MAX) : 0, shown = n < UPDATE_FILES_MAX ? n : UPDATE_FILES_MAX;

	if (run(state, out, sizeof(out)) == 0) {
		value_of(out, "running", running, sizeof(running));
		if (running[0] == 'a' || running[0] == 'b') {
			slot[0] = running[0];
			slot[1] = '\0';
			slot_release(running[0], version, sizeof(version), build, sizeof(build), &number);
			slot_release(running[0] == 'a' ? 'b' : 'a', other, sizeof(other), other_build,
				     sizeof(other_build), &other_number);
		}
	}
	c = ctx_lock();
	c->update.running = slot[0];
	snprintf(c->update.version, sizeof(c->update.version), "%s", version);
	snprintf(c->update.build, sizeof(c->update.build), "%s", build);
	c->update.number = number;
	snprintf(c->update.other, sizeof(c->update.other), "%s", other);
	snprintf(c->update.other_build, sizeof(c->update.other_build), "%s", other_build);
	c->update.n_files = shown;
	if (shown)
		memcpy(c->update.files, files, (size_t)shown * sizeof(*files));
	c->update.seq++;
	ctx_unlock(CTX_UPDATE);
	LOGI(TAG, "slot %s: build %s, %s, the other: build %s, %s, %d update file(s)%s", slot[0] ? slot : "?",
	     build[0] ? build : "none", version, other_build[0] ? other_build : "none", other[0] ? other : "none", n,
	     n > shown ? ", the newest shown" : "");
	for (int i = 0; i < shown; i++)
		LOGD(TAG, "file %d: build %s, %s, %s", i, files[i].build[0] ? files[i].build : "none",
		     files[i].version, files[i].path);
	free(files);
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
		struct gui_ctx *c;

		set_progress(UPDATE_RUNNING, -1, 0, NULL, 100, l + 5);
		c = ctx_lock();	/* system-update says the version: its build number is the file's */
		snprintf(c->update.result_build, sizeof(c->update.result_build), "%s", up.build);
		ctx_unlock(CTX_UPDATE);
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
	snprintf(up.build, sizeof(up.build), "%s", c->update.files[i].build);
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
	LOGI(TAG, "%s %s (build %s)", up.system_update, path, up.build[0] ? up.build : "none");
	set_progress(UPDATE_RUNNING, 0, 0, "", -1, "");
	{
		struct gui_ctx *w = ctx_lock();

		w->update.result_build[0] = '\0';
		ctx_unlock(0);
	}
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
	c->update.number = -1;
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
