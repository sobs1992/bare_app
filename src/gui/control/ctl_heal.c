/*
 * A failed launch fixed by the device (ACT_GAME_HEAL, docs/web-service-plan.md
 * stage 8): the platform's game-install (platform.game_install, the SDK's
 * /usr/bin/game-install; BARE_APP_GAME_INSTALL instead) runs "heal FOLDER
 * dll NAME" or "heal FOLDER writable PATH" in the background (a DirectX
 * cabinet may take seconds); its output is read in the control loop, and
 * once it ends NOTIFY_GAME_HEAL says how (enum game_heal_result) with what
 * it put in place (a path made writable is in the game's layer: the game's
 * screen has the view read the game's ini again, view_games_reload(), before
 * it starts the game again). One at a time.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "control.h"
#include "core/log.h"
#include "core/mainloop.h"
#include "games/game_errors.h"
#include "games/game_proc.h"
#include "gui/notify.h"
#include "hal/platform.h"

#define TAG "heal"

static struct {
	struct mainloop *ml;
	const char *cmd;
	pid_t pid;		/* the command that runs, 0 none */
	int out;		/* its stdout */
	char buf[2048];
	size_t len;
	struct game_heal job;
} hl = { .out = -1 };

/* The last "done ..." or "fail CODE ..." line of its output */
static enum game_heal_result result(char *what, size_t size)
{
	char *line = NULL, *p;
	enum game_heal_result r = GAME_HEAL_FAILED;

	what[0] = '\0';
	hl.buf[hl.len] = '\0';
	for (p = hl.buf; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
		if (!strncmp(p, "done ", 5) || !strncmp(p, "fail ", 5))
			line = p;
	if (!line)
		return r;
	line[strcspn(line, "\n")] = '\0';
	if (!strncmp(line, "done ", 5)) {
		/* "done dll PATH", "done writable VALUE" */
		p = strchr(line + 5, ' ');
		snprintf(what, size, "%s", p ? p + 1 : "");
		return GAME_HEAL_DONE;
	}
	p = line + 5;
	if (!strncmp(p, "need ", 5))
		r = GAME_HEAL_NEED;
	else if (!strncmp(p, "exists ", 7))
		r = GAME_HEAL_EXISTS;
	else if (!strncmp(p, "busy", 4))
		r = GAME_HEAL_BUSY;
	p = strchr(p, ' ');
	snprintf(what, size, "%s", p ? p + 1 : "");
	return r;
}

static void on_output(int fd, short revents, void *unused)
{
	ssize_t n;
	int status = 0;
	size_t room = hl.len < sizeof(hl.buf) - 1 ? sizeof(hl.buf) - 1 - hl.len : 0;
	enum game_heal_result r;
	char what[48];

	(void)revents;
	(void)unused;
	n = room ? read(fd, hl.buf + hl.len, room) : 0;
	if (n > 0) {
		hl.len += (size_t)n;
		return;
	} else if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
		return;
	}
	/* the end of its output (or more than the buffer: the rest unread) */
	mainloop_remove_fd(hl.ml, fd);
	close(fd);
	hl.out = -1;
	while (waitpid(hl.pid, &status, 0) < 0 && errno == EINTR)
		;
	hl.pid = 0;
	r = result(what, sizeof(what));
	if (r == GAME_HEAL_DONE && !(WIFEXITED(status) && WEXITSTATUS(status) == 0))
		r = GAME_HEAL_FAILED;
	if (r == GAME_HEAL_DONE)
		LOGI(TAG, "%s: %s %s done: %s", hl.job.folder, hl.job.kind == GAME_HEAL_DLL ? "dll" : "writable",
		     hl.job.arg, what);
	else
		LOGW(TAG, "%s: %s %s failed (%d, status %#x): %s", hl.job.folder,
		     hl.job.kind == GAME_HEAL_DLL ? "dll" : "writable", hl.job.arg, r, status, what);
	gui_notify_post_str(NOTIFY_GAME_HEAL, r, what);
}

static void start(const struct game_heal *job)
{
	char *argv[] = { (char *)hl.cmd, (char *)"heal", (char *)job->folder,
			 (char *)(job->kind == GAME_HEAL_DLL ? "dll" : "writable"), (char *)job->arg, NULL };
	int fds[2];
	pid_t pid;

	if (!hl.cmd || hl.pid) {
		LOGW(TAG, "%s", hl.cmd ? "a heal runs already" : "no game-install");
		gui_notify_post_str(NOTIFY_GAME_HEAL, GAME_HEAL_FAILED, "");
		return;
	}
	if (pipe2(fds, O_CLOEXEC) < 0) {
		LOGW(TAG, "pipe: %s", strerror(errno));
		gui_notify_post_str(NOTIFY_GAME_HEAL, GAME_HEAL_FAILED, "");
		return;
	}
	pid = fork();
	if (pid < 0) {
		LOGW(TAG, "fork: %s", strerror(errno));
		close(fds[0]);
		close(fds[1]);
		gui_notify_post_str(NOTIFY_GAME_HEAL, GAME_HEAL_FAILED, "");
		return;
	}
	if (pid == 0) {
		sigset_t none;

		/* our threads block every signal (signalfd): the command not */
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		dup2(fds[1], STDOUT_FILENO);
		execv(hl.cmd, argv);
		_exit(127);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	hl.pid = pid;
	hl.out = fds[0];
	hl.len = 0;
	hl.job = *job;
	LOGI(TAG, "%s heal %s %s %s", hl.cmd, job->folder, argv[3], job->arg);
	mainloop_add_fd(hl.ml, hl.out, POLLIN, on_output, NULL);
}

static int heal_init(const struct control_env *env)
{
	hl.ml = env->ml;
	hl.cmd = game_setting("BARE_APP_GAME_INSTALL", env->pf ? env->pf->game_install : NULL);
	return 0;
}

static void heal_action(const struct gui_action *a)
{
	if (a->type == ACT_GAME_HEAL && a->data)
		start(a->data);
}

static void heal_deinit(void)
{
	if (hl.out >= 0) {
		mainloop_remove_fd(hl.ml, hl.out);
		close(hl.out);
		hl.out = -1;
	}
	hl.pid = 0;	/* it finishes on its own: not waited for */
}

const struct control_ops ctl_heal = {
	.name = "heal",
	.init = heal_init,
	.on_action = heal_action,
	.deinit = heal_deinit,
};
