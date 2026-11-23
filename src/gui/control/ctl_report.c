/*
 * Reports for a bug report (ACT_REPORT): the platform's report command
 * (platform.report, the SDK's /usr/sbin/bare-report; BARE_APP_REPORT
 * instead) writes what the device runs, its state, its logs and, for a
 * game, that game's launch logs and settings into one text file, and
 * prints where. It runs in the background: its output is read in the
 * control loop, and once it ends NOTIFY_REPORT says how it went, with the
 * file's place (on the games card: relative to it). One at a time.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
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
#include "games/game_proc.h"
#include "gui/notify.h"
#include "hal/platform.h"

#define TAG "report"

static struct {
	struct mainloop *ml;
	const char *cmd;
	pid_t pid;		/* the command that runs, 0 none */
	int out;		/* its stdout */
	char buf[512];
	size_t len;
} rp = { .out = -1 };

/* The place it printed, as the player finds it: on the games card
 * without "/games/" (*card set), else as it is */
static const char *place(char *line, bool *card)
{
	char *nl = strchr(line, '\n');

	if (nl)
		*nl = '\0';
	*card = !strncmp(line, "/games/", 7);
	return *card ? line + 7 : line;
}

static void on_output(int fd, short revents, void *unused)
{
	ssize_t n;
	int status = 0;
	size_t room = rp.len < sizeof(rp.buf) - 1 ? sizeof(rp.buf) - 1 - rp.len : 0;

	(void)revents;
	(void)unused;
	n = room ? read(fd, rp.buf + rp.len, room) : 0;
	if (n > 0) {
		rp.len += (size_t)n;
		if (rp.len < sizeof(rp.buf) - 1)
			return;
	} else if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
		return;
	}
	/* the end of its output (or more than a path): it has ended or will */
	mainloop_remove_fd(rp.ml, fd);
	close(fd);
	rp.out = -1;
	rp.buf[rp.len] = '\0';
	while (waitpid(rp.pid, &status, 0) < 0 && errno == EINTR)
		;
	rp.pid = 0;
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && rp.len) {
		bool card;
		const char *where = place(rp.buf, &card);

		LOGI(TAG, "saved: %s", rp.buf);
		gui_notify_post_str(NOTIFY_REPORT, card ? 1 : 2, where);
	} else {
		LOGW(TAG, "%s failed (status %#x)", rp.cmd, status);
		gui_notify_post_str(NOTIFY_REPORT, 0, "");
	}
}

static void start(const char *game)
{
	int fds[2];
	pid_t pid;

	if (!rp.cmd) {
		gui_notify_post_str(NOTIFY_REPORT, 0, "");
		return;
	}
	if (rp.pid) {
		LOGI(TAG, "a report is being written already");
		return;
	}
	if (pipe2(fds, O_CLOEXEC) < 0) {
		LOGW(TAG, "pipe: %s", strerror(errno));
		gui_notify_post_str(NOTIFY_REPORT, 0, "");
		return;
	}
	pid = fork();
	if (pid < 0) {
		LOGW(TAG, "fork: %s", strerror(errno));
		close(fds[0]);
		close(fds[1]);
		gui_notify_post_str(NOTIFY_REPORT, 0, "");
		return;
	}
	if (pid == 0) {
		sigset_t none;

		/* our threads block every signal (signalfd): the command not */
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		dup2(fds[1], STDOUT_FILENO);
		if (*game)
			execl(rp.cmd, rp.cmd, game, (char *)NULL);
		else
			execl(rp.cmd, rp.cmd, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	rp.pid = pid;
	rp.out = fds[0];
	rp.len = 0;
	LOGI(TAG, "%s %s", rp.cmd, game);
	mainloop_add_fd(rp.ml, rp.out, POLLIN, on_output, NULL);
}

static int report_init(const struct control_env *env)
{
	rp.ml = env->ml;
	rp.cmd = game_setting("BARE_APP_REPORT", env->pf ? env->pf->report : NULL);
	return 0;
}

static void report_action(const struct gui_action *a)
{
	if (a->type == ACT_REPORT)
		start(a->str);
}

static void report_deinit(void)
{
	if (rp.out >= 0) {
		mainloop_remove_fd(rp.ml, rp.out);
		close(rp.out);
		rp.out = -1;
	}
	if (rp.pid) {
		/* it finishes the file on its own: not waited for */
		rp.pid = 0;
	}
}

const struct control_ops ctl_report = {
	.name = "report",
	.init = report_init,
	.on_action = report_action,
	.deinit = report_deinit,
};
