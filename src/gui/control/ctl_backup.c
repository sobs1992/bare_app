/*
 * Copies of the saved games (the platform's backup command, platform.backup:
 * the SDK's /usr/sbin/bare-backup; BARE_APP_BACKUP instead).
 *
 * ACT_GAME_ENDED: once a game ends, "<cmd> auto FOLDER" runs in the
 * background: it makes a copy only if the game's data changed since its
 * last one and keeps the last three. Nothing waits for it: it is a process
 * of its own (the child that started it ends at once), its errors go to
 * bare_app's log. "autobackup=0" in the settings file (Settings, System,
 * ACT_SET_AUTOBACKUP): none.
 *
 * ACT_SAVES_LIST, ACT_SAVES_RESTORE (a game's options screen): "<cmd>
 * copies FOLDER" (its copies on the card and in the device's memory, a line
 * each) and "<cmd> restore ZIP --game FOLDER" (refused while the game runs:
 * the screen closes a minimised one first) run in the background, their
 * output and errors read in the control loop; ctx saves says which one runs
 * (state, folder, restore) and how it ended (seq counts the ends). One at a
 * time: another one asked for meanwhile is refused at once, the one running
 * left as it is (busy_seq, busy_folder: the screen waits for its end and
 * asks again).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "control.h"
#include "core/log.h"
#include "core/mainloop.h"
#include "gui/ctx.h"
#include "games/game_proc.h"
#include "hal/platform.h"
#include "services/config.h"

#define TAG "backup"

static const char *cmd;

/* the command of the options screen that runs */
static struct {
	struct mainloop *ml;
	pid_t pid;		/* 0 none */
	int out;		/* its output (restore: with its errors) */
	bool restore;		/* restore, else copies */
	char folder[128];	/* the game it is of */
	char buf[4096];
	size_t len;
} job = { .out = -1 };

static void start(const char *folder)
{
	pid_t pid;
	int status;

	if (!cmd || !*cmd || !folder || !*folder || folder[0] == '-' || strchr(folder, '/'))
		return;
	if (!config_get_int("autobackup", 1)) {
		LOGD(TAG, "%s: no copy (autobackup=0)", folder);
		return;
	}
	pid = fork();
	if (pid < 0) {
		LOGW(TAG, "fork: %s", strerror(errno));
		return;
	}
	if (pid == 0) {
		/* the command's own process, nobody's child here: never waited for */
		sigset_t none;
		int null;

		if (fork() != 0)
			_exit(0);
		setsid();
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		null = open("/dev/null", O_RDWR);
		if (null >= 0) {
			dup2(null, STDIN_FILENO);
			dup2(null, STDOUT_FILENO);
		}
		/* none of bare_app's devices and sockets: stderr stays (its log) */
		for (int fd = 3; fd < 1024; fd++)
			close(fd);
		setpriority(PRIO_PROCESS, 0, 10);
		execl(cmd, cmd, "auto", folder, (char *)NULL);
		_exit(127);
	}
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	LOGI(TAG, "%s auto %s", cmd, folder);
}

/* ---- the options screen's commands ---------------------------------------- */

static void saves_end(enum saves_state state, const char *why)
{
	struct gui_ctx *c = ctx_lock();

	c->saves.state = state;
	snprintf(c->saves.result, sizeof(c->saves.result), "%s", why ? why : "");
	c->saves.seq++;
	ctx_unlock(CTX_SAVES);
}

/* "WHERE\tPATH\tSIZE\tDATE\tauto|-" lines into the ctx */
static void listed(char *text)
{
	struct gui_ctx *c = ctx_lock();
	char *line, *save = NULL;

	c->saves.n = 0;
	for (line = strtok_r(text, "\n", &save); line && c->saves.n < SAVES_COPIES_MAX;
	     line = strtok_r(NULL, "\n", &save)) {
		char *f[5], *p = line;
		int n = 0;
		struct saves_copy *k = &c->saves.copies[c->saves.n];

		while (n < 5 && p) {
			f[n++] = p;
			p = strchr(p, '\t');
			if (p)
				*p++ = '\0';
		}
		if (n != 5 || p || f[1][0] != '/' || strlen(f[1]) >= sizeof(k->path))
			continue;
		snprintf(k->path, sizeof(k->path), "%s", f[1]);
		snprintf(k->date, sizeof(k->date), "%s", f[3]);
		k->size = strtoull(f[2], NULL, 10);
		k->card = !strcmp(f[0], "card");
		k->automatic = !strcmp(f[4], "auto");
		c->saves.n++;
	}
	c->saves.state = SAVES_LISTED;
	c->saves.result[0] = '\0';
	c->saves.seq++;
	ctx_unlock(CTX_SAVES);
}

/* The last line it wrote (bare-backup's reason, in Russian) */
static const char *last_line(void)
{
	char *end = job.buf + job.len, *p;

	while (end > job.buf && (end[-1] == '\n' || end[-1] == ' '))
		*--end = '\0';
	p = end;
	while (p > job.buf && p[-1] != '\n')
		p--;
	return p;
}

static void on_job_output(int fd, short revents, void *unused)
{
	ssize_t n;
	int status = 0;
	size_t room = job.len < sizeof(job.buf) - 1 ? sizeof(job.buf) - 1 - job.len : 0;

	(void)revents;
	(void)unused;
	if (!room) {	/* more than it should say: the rest thrown away */
		char sink[512];

		n = read(fd, sink, sizeof(sink));
	} else {
		n = read(fd, job.buf + job.len, room);
		if (n > 0)
			job.len += (size_t)n;
	}
	if (n > 0 || (n < 0 && (errno == EAGAIN || errno == EINTR)))
		return;
	mainloop_remove_fd(job.ml, fd);
	close(fd);
	job.out = -1;
	job.buf[job.len] = '\0';
	while (waitpid(job.pid, &status, 0) < 0 && errno == EINTR)
		;
	job.pid = 0;
	if (!job.restore) {
		if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
			listed(job.buf);
		} else {
			LOGW(TAG, "%s copies: status %#x: %s", cmd, status, job.buf);
			saves_end(SAVES_FAILED, last_line());
		}
		return;
	}
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
		LOGI(TAG, "restored: %s", job.buf);
		saves_end(SAVES_RESTORED, NULL);
	} else {
		LOGW(TAG, "%s restore: status %#x: %s", cmd, status, job.buf);
		saves_end(SAVES_FAILED, last_line());
	}
}

/* argv run with its output (and, if errors, its stderr) read */
static void run_job(char *const argv[], bool restore, bool errors, const char *folder)
{
	int fds[2];
	pid_t pid;
	struct gui_ctx *c;

	if (job.pid) {
		LOGI(TAG, "%s: busy (%s of %s runs)", folder, job.restore ? "restore" : "copies", job.folder);
		c = ctx_lock();
		snprintf(c->saves.busy_folder, sizeof(c->saves.busy_folder), "%s", folder);
		c->saves.busy_seq++;
		ctx_unlock(CTX_SAVES);
		return;
	}
	snprintf(job.folder, sizeof(job.folder), "%s", folder);
	c = ctx_lock();
	snprintf(c->saves.folder, sizeof(c->saves.folder), "%s", folder);
	c->saves.state = restore ? SAVES_RESTORING : SAVES_LISTING;
	c->saves.restore = restore;
	if (!restore)
		c->saves.n = 0;
	ctx_unlock(CTX_SAVES);
	if (pipe2(fds, O_CLOEXEC) < 0) {
		LOGW(TAG, "pipe: %s", strerror(errno));
		saves_end(SAVES_FAILED, strerror(errno));
		return;
	}
	pid = fork();
	if (pid < 0) {
		LOGW(TAG, "fork: %s", strerror(errno));
		close(fds[0]);
		close(fds[1]);
		saves_end(SAVES_FAILED, strerror(errno));
		return;
	}
	if (pid == 0) {
		sigset_t none;

		/* our threads block every signal (signalfd): the command not */
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		dup2(fds[1], STDOUT_FILENO);
		if (errors)
			dup2(fds[1], STDERR_FILENO);
		/* none of bare_app's devices and sockets */
		for (int fd = 3; fd < 1024; fd++)
			close(fd);
		execv(argv[0], argv);
		_exit(127);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	job.pid = pid;
	job.out = fds[0];
	job.len = 0;
	job.restore = restore;
	LOGI(TAG, "%s %s %s", argv[0], argv[1], argv[2]);
	mainloop_add_fd(job.ml, job.out, POLLIN, on_job_output, NULL);
}

static bool folder_ok(const char *folder)
{
	return folder && *folder && folder[0] != '-' && folder[0] != '.' && !strchr(folder, '/') &&
	       strlen(folder) < sizeof(((struct gui_ctx *)0)->saves.folder);
}

static void list_copies(const char *folder)
{
	char *argv[] = { (char *)cmd, "copies", (char *)folder, NULL };

	if (!cmd || !folder_ok(folder))
		return;
	run_job(argv, false, true, folder);	/* its reason if it fails */
}

static void restore_copy(const struct saves_restore *r)
{
	char *argv[] = { (char *)cmd, "restore", (char *)r->path, "--game", (char *)r->folder, NULL };

	if (!cmd || !folder_ok(r->folder) || r->path[0] != '/')
		return;
	run_job(argv, true, true, r->folder);
}

static int backup_init(const struct control_env *env)
{
	struct gui_ctx *c;

	job.ml = env->ml;
	cmd = game_setting("BARE_APP_BACKUP", env->pf ? env->pf->backup : NULL);
	if (cmd && !*cmd)
		cmd = NULL;
	c = ctx_lock();
	c->saves.available = cmd != NULL;
	ctx_unlock(CTX_SAVES);
	return 0;
}

static void backup_action(const struct gui_action *a)
{
	if (a->type == ACT_GAME_ENDED)
		start(a->data);
	else if (a->type == ACT_SAVES_LIST && a->data)
		list_copies(a->data);
	else if (a->type == ACT_SAVES_RESTORE && a->data)
		restore_copy(a->data);
}

static void backup_deinit(void)
{
	if (job.out >= 0) {
		mainloop_remove_fd(job.ml, job.out);
		close(job.out);
		job.out = -1;
	}
	job.pid = 0;	/* it ends on its own: not waited for */
}

const struct control_ops ctl_backup = {
	.name = "backup",
	.init = backup_init,
	.on_action = backup_action,
	.deinit = backup_deinit,
};
