/*
 * Games installed on the device (CTX_INSTALL; the SDK's /usr/bin/game-install,
 * platform.game_install, BARE_APP_GAME_INSTALL instead).
 *
 * An entry is a folder of a game or an installer (GOG's setup_*.exe with
 * its .bin parts, by itself or in a folder): game-install unpacks it on
 * the card first ("progress N" lines: install.percent) and deletes it once
 * the game is in. ACT_INSTALL_REMOVE deletes an entry (game-install
 * remove), the same way in the background.
 *
 * ACT_INSTALL_SCAN (arg 1: the install screen opened, the last install's
 * result forgotten; 0: Y, or a game installed): what
 * game-install finds in the games card's "install" folder: each entry's
 * game by its recipe (games.manifest), its state (new, installed already,
 * unknown: then its programs, the likeliest first; an installer .exe,
 * which is not installed here). ACT_INSTALL_GAME (arg: INSTALL_ARG of an
 * entry, the program chosen for an unknown game, whether to replace the
 * one on the card) runs game-install in the background, its lines read in
 * the control loop into the context: the step, what was left out, how it
 * ended. The home screen sees the new game by itself (the /games listing
 * changed).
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

#define TAG "install"

static struct {
	struct mainloop *ml;
	const char *cmd;
	pid_t pid;		/* game-install install running, 0 none */
	int out;
	char line[512];
	size_t len;
	char error[160];
	enum install_fail fail;
	bool fail_said;		/* a "fail" line came: its words, not stderr's */
} in = { .out = -1 };

static const char *setting(const char *name, const char *def)
{
	const char *env = getenv(name);

	return env && *env ? env : def;
}

/* A child with stdout (and stderr if both) to a pipe; its pid, -1 */
static pid_t spawn(char *const argv[], int *out, bool both)
{
	int fds[2];
	pid_t pid;

	if (pipe2(fds, O_CLOEXEC) < 0)
		return -1;
	pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return -1;
	}
	if (pid == 0) {
		sigset_t none;

		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		dup2(fds[1], STDOUT_FILENO);
		if (both)
			dup2(fds[1], STDERR_FILENO);
		execv(argv[0], argv);
		_exit(127);
	}
	close(fds[1]);
	*out = fds[0];
	return pid;
}

/* the TAB-separated fields of a line, at most max; their number */
static int fields(char *line, char **f, int max)
{
	int n = 0;

	while (n < max) {
		f[n++] = line;
		line = strchr(line, '\t');
		if (!line)
			break;
		*line++ = '\0';
	}
	return n;
}

static void scan(void)
{
	char *argv[] = { (char *)in.cmd, (char *)"scan", NULL };
	struct install_entry *e = calloc(INSTALL_ENTRIES_MAX, sizeof(*e));
	char buf[16384];
	size_t len = 0;
	ssize_t r;
	int fd, n = 0, status;
	pid_t pid = e ? spawn(argv, &fd, false) : -1;
	struct gui_ctx *c;

	if (pid < 0) {
		free(e);
		return;
	}
	while (len + 1 < sizeof(buf) && ((r = read(fd, buf + len, sizeof(buf) - 1 - len)) > 0 ||
					(r < 0 && errno == EINTR)))
		if (r > 0)
			len += (size_t)r;
	buf[len] = '\0';
	close(fd);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	for (char *l = buf, *next; l && *l; l = next) {
		char *f[8];
		int k;

		next = strchr(l, '\n');
		if (next)
			*next++ = '\0';
		k = fields(l, f, 8);
		if (k == 7 && !strcmp(f[0], "entry") && n < INSTALL_ENTRIES_MAX) {
			struct install_entry *x = &e[n++];

			snprintf(x->path, sizeof(x->path), "%s", f[1]);
			snprintf(x->recipe, sizeof(x->recipe), "%s", strcmp(f[3], "-") ? f[3] : "");
			snprintf(x->title, sizeof(x->title), "%s", f[4]);
			x->state = !strcmp(f[6], "new") ? INSTALL_NEW : !strcmp(f[6], "installed") ? INSTALL_THERE :
				   !strcmp(f[6], "unknown") ? INSTALL_UNKNOWN : INSTALL_INSTALLER;
			x->installer = !strcmp(f[2], "installer") && x->state != INSTALL_INSTALLER;
		} else if (k == 3 && !strcmp(f[0], "size") && n && !strcmp(f[1], e[n - 1].path)) {
			e[n - 1].size_mb = atoi(f[2]);
		} else if (k == 3 && !strcmp(f[0], "need") && n && !strcmp(f[1], e[n - 1].path)) {
			struct install_entry *x = &e[n - 1];
			char *save = NULL;

			for (char *t = strtok_r(f[2], "|", &save); t; t = strtok_r(NULL, "|", &save)) {
				size_t have = strlen(x->needs);

				snprintf(x->needs + have, sizeof(x->needs) - have, "%s%s", have ? ", " : "", t);
			}
		} else if (k == 3 && !strcmp(f[0], "exe") && n && !strcmp(f[1], e[n - 1].path)) {
			struct install_entry *x = &e[n - 1];

			for (char *p = f[2], *bar; p && *p && x->n_exes < INSTALL_EXES_MAX; p = bar) {
				bar = strchr(p, '|');
				if (bar)
					*bar++ = '\0';
				snprintf(x->exes[x->n_exes++], sizeof(x->exes[0]), "%s", p);
			}
		}
	}
	c = ctx_lock();
	c->install.n = n;
	memcpy(c->install.entries, e, (size_t)n * sizeof(*e));
	c->install.seq++;
	ctx_unlock(CTX_INSTALL);
	free(e);
	LOGI(TAG, "%d entries in the install folder", n);
}

/* The card's install and redist folders with their notes, and the user
 * guide on it (game-install prepare-card: quick when they are there) */
static void prepare_card(void)
{
	char *argv[] = { (char *)in.cmd, (char *)"prepare-card", NULL };
	char buf[256];
	int fd, status;
	pid_t pid = spawn(argv, &fd, true);

	if (pid < 0)
		return;
	while (read(fd, buf, sizeof(buf)) > 0)
		;
	close(fd);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (!WIFEXITED(status) || WEXITSTATUS(status))
		LOGW(TAG, "%s prepare-card failed (status %#x)", in.cmd, status);
}

/* ---- installing ------------------------------------------------------------- */

/* fail: why, for INSTALL_FAILED */
static void set_state(enum install_state state, enum install_fail fail, const char *result)
{
	struct gui_ctx *c = ctx_lock();

	c->install.state = state;
	c->install.fail = fail;
	if (result)
		snprintf(c->install.result, sizeof(c->install.result), "%.*s",
			 (int)sizeof(c->install.result) - 1, result);
	ctx_unlock(CTX_INSTALL);
}

/* "fail CODE ARG" of game-install. The SDK's bare-web (the device in a
 * browser, board/common/buildroot/rootfs-overlay/usr/sbin/bare-web) says
 * these codes in the words of i18n.c's S_INST_ERR_* too, a copy of them:
 * a code or its words changed here are changed there. */
static void fail_line(const char *l)
{
	static const char *const codes[] = {
		[INSTALL_FAIL_GONE] = "gone", [INSTALL_FAIL_UNKNOWN] = "unknown",
		[INSTALL_FAIL_EXISTS] = "exists", [INSTALL_FAIL_ROOM] = "room", [INSTALL_FAIL_CARD] = "card",
		[INSTALL_FAIL_SETUP] = "setup", [INSTALL_FAIL_BUSY] = "busy",
	};
	const char *arg = strchr(l, ' ');
	size_t len = arg ? (size_t)(arg - l) : strlen(l);

	in.fail = INSTALL_FAIL_OTHER;
	for (size_t i = 1; i < sizeof(codes) / sizeof(codes[0]); i++)
		if (strlen(codes[i]) == len && !strncmp(l, codes[i], len))
			in.fail = (enum install_fail)i;
	snprintf(in.error, sizeof(in.error), "%.*s", (int)sizeof(in.error) - 1, arg ? arg + 1 : "");
	in.fail_said = true;
}

/* "step N/M NAME", "progress N", "skip WHAT", "done FOLDER TITLE", "fail
 * CODE ARG", "game-install: ..." (stderr) */
static void line(const char *l)
{
	int step, steps, pct;
	char name[16];

	if (sscanf(l, "progress %d", &pct) == 1) {
		struct gui_ctx *c = ctx_lock();

		c->install.percent = pct;
		ctx_unlock(CTX_INSTALL);
	} else if (sscanf(l, "step %d/%d %15s", &step, &steps, name) == 3) {
		struct gui_ctx *c = ctx_lock();

		c->install.step = step;
		c->install.steps = steps;
		snprintf(c->install.step_name, sizeof(c->install.step_name), "%s", name);
		ctx_unlock(CTX_INSTALL);
		LOGI(TAG, "step %d/%d %s", step, steps, name);
	} else if (!strncmp(l, "skip file ", 10)) {
		struct gui_ctx *c = ctx_lock();
		size_t have = strlen(c->install.skipped);

		c->install.n_skipped++;
		snprintf(c->install.skipped + have, sizeof(c->install.skipped) - have, "%s%s",
			 have ? ", " : "", l + 10);
		ctx_unlock(CTX_INSTALL);
		LOGI(TAG, "left out: %s", l + 10);
	} else if (!strncmp(l, "skip prepare ", 13)) {
		struct gui_ctx *c = ctx_lock();

		c->install.prepare_failed = true;
		ctx_unlock(CTX_INSTALL);
		LOGW(TAG, "its preparation failed: %s", l + 13);
	} else if (!strncmp(l, "skip ", 5)) {
		LOGI(TAG, "left out: %s", l + 5);	/* its cover: the program's icon instead */
	} else if (!strncmp(l, "done ", 5)) {
		const char *title = strchr(l + 5, ' ');
		struct gui_ctx *c = ctx_lock();
		bool removing = c->install.removing;

		ctx_unlock(0);
		if (!removing)	/* a removal keeps the entry's title, not its file's name */
			set_state(INSTALL_RUNNING, INSTALL_FAIL_OTHER, title ? title + 1 : l + 5);
	} else if (!strncmp(l, "fail ", 5)) {
		fail_line(l + 5);
	} else if (!strncmp(l, "game-install: ", 14)) {
		if (!in.fail_said)
			snprintf(in.error, sizeof(in.error), "%.*s", (int)sizeof(in.error) - 1, l + 14);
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
		if (buf[i] == '\n' || in.len == sizeof(in.line) - 1) {
			in.line[in.len] = '\0';
			line(in.line);
			in.len = 0;
			if (buf[i] == '\n')
				continue;
		}
		in.line[in.len++] = buf[i];
	}
	if (n > 0)
		return;
	mainloop_remove_fd(in.ml, fd);
	close(fd);
	in.out = -1;
	while (waitpid(in.pid, &status, 0) < 0 && errno == EINTR)
		;
	in.pid = 0;
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
		struct gui_ctx *c = ctx_lock();
		bool removing = c->install.removing;

		ctx_unlock(0);
		LOGI(TAG, "%s", removing ? "removed" : "installed");
		set_state(INSTALL_DONE, INSTALL_FAIL_OTHER, NULL);
	} else {
		LOGW(TAG, "%s failed (status %#x): %s", in.cmd, status, in.error);
		set_state(INSTALL_FAILED, in.fail, in.error[0] ? in.error : "?");
	}
	scan();
}

/* game-install for entry i (install, or remove): its job in the context.
 * path: the entry the player asked about (B-2's review 1): another one in
 * its place now (a scan came meanwhile), nothing is done */
static void run(int arg, bool removing, const char *path)
{
	static struct install_entry e;	/* argv points into it while the job runs */
	char *argv[8];
	int n = 0, i = INSTALL_ARG_ENTRY(arg), exe = removing ? -1 : INSTALL_ARG_EXE(arg);
	struct gui_ctx *c;

	if (in.pid || !in.cmd)
		return;
	c = ctx_lock();
	if (i < 0 || i >= c->install.n || exe >= c->install.entries[i].n_exes ||
	    (path && strcmp(c->install.entries[i].path, path))) {
		ctx_unlock(0);
		LOGI(TAG, "entry %d is not %s now: nothing done", i, path ? path : "?");
		return;
	}
	e = c->install.entries[i];
	c->install.state = INSTALL_RUNNING;
	c->install.removing = removing;
	c->install.step = c->install.steps = 0;
	c->install.percent = -1;
	c->install.step_name[0] = c->install.skipped[0] = c->install.result[0] = '\0';
	c->install.n_skipped = 0;
	c->install.prepare_failed = false;
	snprintf(c->install.result, sizeof(c->install.result), "%s", e.title);
	ctx_unlock(CTX_INSTALL);
	argv[n++] = (char *)in.cmd;
	argv[n++] = (char *)(removing ? "remove" : "install");
	argv[n++] = e.path;
	if (!removing && INSTALL_ARG_REPLACE(arg))
		argv[n++] = (char *)"--replace";
	if (exe >= 0) {
		argv[n++] = (char *)"--exe";
		argv[n++] = e.exes[exe];
	}
	argv[n] = NULL;
	in.error[0] = '\0';
	in.fail = INSTALL_FAIL_OTHER;
	in.fail_said = false;
	in.len = 0;
	in.pid = spawn(argv, &in.out, true);
	if (in.pid < 0) {
		in.pid = 0;
		set_state(INSTALL_FAILED, INSTALL_FAIL_OTHER, strerror(errno));
		return;
	}
	fcntl(in.out, F_SETFL, O_NONBLOCK);
	LOGI(TAG, "%s %s %s%s", in.cmd, argv[1], e.path, exe >= 0 ? " (a program chosen)" : "");
	mainloop_add_fd(in.ml, in.out, POLLIN, on_output, NULL);
}

static int install_init(const struct control_env *env)
{
	struct gui_ctx *c;

	in.ml = env->ml;
	in.cmd = setting("BARE_APP_GAME_INSTALL", env->pf ? env->pf->game_install : NULL);
	c = ctx_lock();
	c->install.available = in.cmd != NULL;
	ctx_unlock(CTX_INSTALL);
	return 0;
}

static void install_action(const struct gui_action *a)
{
	if (!in.cmd)
		return;
	if (a->type == ACT_INSTALL_SCAN && !in.pid) {
		if (a->arg) {	/* the screen opened: what was installed before is old news */
			set_state(INSTALL_IDLE, INSTALL_FAIL_OTHER, "");
			prepare_card();
		}
		scan();
	}
	else if (a->type == ACT_INSTALL_GAME)
		run(a->arg, false, a->data);
	else if (a->type == ACT_INSTALL_REMOVE)
		run(INSTALL_ARG(a->arg, -1, false), true, a->data);
}

static void install_deinit(void)
{
	if (in.out >= 0) {
		mainloop_remove_fd(in.ml, in.out);
		close(in.out);
		in.out = -1;
	}
}

const struct control_ops ctl_install = {
	.name = "install",
	.init = install_init,
	.on_action = install_action,
	.deinit = install_deinit,
};
