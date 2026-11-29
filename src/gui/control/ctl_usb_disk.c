/*
 * USB disk: the games partition for the computer, over the USB-C cable,
 * while SCREEN_USB_DISK is open (CTX_USB_DISK). Done by the platform's
 * command, "<cmd> start|status|stop" (the SDK's /usr/sbin/usb-disk);
 * BARE_APP_USB_DISK overrides it (tests on the PC).
 *
 * One model (round 2's R1: the partition went to the computer and back
 * five times in 50 s, the screen frozen 5 s at each turn): what is wanted
 * (want: shared or not) and what is (shared), one command at a time run in
 * the background (start takes 5 s and more: the card's folders prepared,
 * /games unmounted; stop checks the card), the control thread never waits
 * for it. Opening the screen wants the partition shared (as before: the
 * screen is that), A after it came back or could not be shared wants it
 * again, ACT_USB_DISK 0 does not want it (then the screen closes itself
 * once it is back on the device: USB_DISK_GIVEN_BACK), leaving the screen in any other way does not
 * want it either, nor the computer ejecting the disk ("status" sees that
 * every second). Each time a command ends what is wanted is looked at
 * again (reconcile()): a change of mind while one runs is done after it,
 * none is lost or done twice.
 *
 * What is changes only by a command's result as checked (round 2's review
 * of run 1): "start" exiting 0 shares it; "stop" exiting 0 and then
 * "status" saying it is not shared (the command mounts /games again: exit
 * 1 when it could not) gives it back. A stop that failed leaves it shared
 * (USB_DISK_STUCK: no stop again by itself, A asks again; quitting tries
 * once more). Starting, bare_app asks "status": a partition a bare_app
 * before it left with the computer is taken back if no computer holds it
 * (status 3, 4), else shown as shared (home's frame, the screen's state).
 *
 * The state (ctx.h usb_disk_state) says which: STARTING and STOPPING while
 * a command runs; "answered" counts the actions taken (each ACT_USB_DISK
 * and each opening of the screen, once the command it led to has ended):
 * the screen takes no button from the moment it posts one until it sees
 * the count change (screens/usb_disk.c).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "control.h"
#include "core/log.h"
#include "core/mainloop.h"
#include "gui/action.h"
#include "gui/ctx.h"
#include "hal/platform.h"

#define TAG "usb-disk"

#define POLL_MS 1000
/* A game closed just before (from the home menu) may still hold /games */
#define BUSY_TRIES 10
#define BUSY_WAIT_MS 300

/* exit codes of the command */
enum { CMD_OK = 0, CMD_NOT_SHARED = 1, CMD_BUSY = 2, CMD_EJECTED = 3, CMD_NO_HOST = 4 };

enum job { JOB_NONE, JOB_START, JOB_STATUS, JOB_STOP, JOB_CHECK, JOB_FIRST };

static struct {
	struct mainloop *ml;
	const char *cmd;
	bool want;		/* the partition wanted on the computer */
	bool shared;		/* it is (start went through, stop not yet) */
	bool stuck;		/* a stop failed: not again until asked (ACT_USB_DISK 0) */
	bool opened;		/* the screen opened since: leaving it gives the card back */
	bool close_after;	/* ACT_USB_DISK 0: the screen closed once it is back */
	enum usb_disk_state fail;	/* a start that failed: BUSY or FAILED */
	enum job job;
	pid_t pid;
	int out;		/* the command's stdout: its end, the command's */
	char line[160];		/* its output, logged a line at a time */
	size_t len;
	int busy_tries;
	unsigned asked;		/* actions taken, not answered yet */
	struct ml_timer *poll, *retry;
} ud = { .out = -1 };

static void reconcile(void);

static void publish(enum usb_disk_state state, bool answer)
{
	struct gui_ctx *c = ctx_lock();
	uint32_t changed = 0;

	if (c->usb_disk.state != state) {
		c->usb_disk.state = state;
		changed = CTX_USB_DISK;
	}
	if (answer && ud.asked) {
		c->usb_disk.answered += ud.asked;
		ud.asked = 0;
		changed = CTX_USB_DISK;
	}
	ctx_unlock(changed);
}

static enum usb_disk_state state_now(void)
{
	struct gui_ctx *c = ctx_lock();
	enum usb_disk_state s = c->usb_disk.state;

	ctx_unlock(0);
	return s;
}

/* The command started with its stdout into a pipe; false if it did not */
static bool job_start(const char *what)
{
	int fds[2];
	pid_t pid;

	if (pipe2(fds, O_CLOEXEC) < 0) {
		LOGW(TAG, "pipe: %s", strerror(errno));
		return false;
	}
	pid = fork();
	if (pid < 0) {
		LOGW(TAG, "fork: %s", strerror(errno));
		close(fds[0]);
		close(fds[1]);
		return false;
	}
	if (pid == 0) {
		sigset_t none;

		/* our threads block every signal (signalfd): the command not */
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		dup2(fds[1], STDOUT_FILENO);
		execl(ud.cmd, ud.cmd, what, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	ud.pid = pid;
	ud.out = fds[0];
	return true;
}

static void job_ended(int code);

/* The end of the command's output: it has ended */
static void on_output(int fd, short revents, void *unused)
{
	char buf[256];
	ssize_t n;
	int status = 0, code = -1;

	(void)revents;
	(void)unused;
	while ((n = read(fd, buf, sizeof(buf))) > 0)
		for (ssize_t i = 0; i < n; i++) {
			if (buf[i] != '\n' && ud.len < sizeof(ud.line) - 1) {
				ud.line[ud.len++] = buf[i];
				continue;
			}
			if (buf[i] != '\n')
				continue;	/* longer: the rest of it dropped */
			ud.line[ud.len] = '\0';
			LOGI(TAG, "%s", ud.line);
			ud.len = 0;
		}
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return;
	if (ud.len) {
		ud.line[ud.len] = '\0';
		LOGI(TAG, "%s", ud.line);
		ud.len = 0;
	}
	mainloop_remove_fd(ud.ml, fd);
	close(fd);
	ud.out = -1;
	while (waitpid(ud.pid, &status, 0) < 0 && errno == EINTR)
		;
	ud.pid = 0;
	if (WIFEXITED(status) && WEXITSTATUS(status) != 127)
		code = WEXITSTATUS(status);
	job_ended(code);
}

static void run(enum job job, const char *what)
{
	ud.job = job;
	ud.len = 0;
	if (!job_start(what)) {
		job_ended(-1);	/* as a command that failed */
		return;
	}
	mainloop_add_fd(ud.ml, ud.out, POLLIN, on_output, NULL);
}

static void on_poll(void *unused)
{
	(void)unused;
	if (ud.job == JOB_NONE && ud.shared && ud.want)
		run(JOB_STATUS, "status");
}

static void on_retry(void *unused)
{
	(void)unused;
	ud.retry = NULL;
	reconcile();
}

static void poll_stop(void)
{
	if (ud.poll)
		mainloop_timer_cancel(ud.ml, ud.poll);
	ud.poll = NULL;
}

/* The screen in the screens' stack (shown, or under one opened over it) */
static bool screen_open(void)
{
	struct gui_ctx *c = ctx_lock();
	bool open = false;

	for (int i = 0; i < c->nav.depth; i++)
		open |= c->nav.stack[i] == SCREEN_USB_DISK;
	ctx_unlock(0);
	return open;
}

static void job_ended(int code)
{
	enum job job = ud.job;

	ud.job = JOB_NONE;
	switch (job) {
	case JOB_START:
		if (code == CMD_BUSY && ud.want && ++ud.busy_tries < BUSY_TRIES) {
			ud.retry = mainloop_add_timer(ud.ml, BUSY_WAIT_MS, 0, on_retry, NULL);
			return;		/* still STARTING */
		}
		if (code != CMD_OK) {
			LOGW(TAG, "%s start: %d", ud.cmd, code);
			ud.want = false;
			ud.fail = code == CMD_BUSY ? USB_DISK_BUSY : USB_DISK_FAILED;
			publish(ud.fail, true);
			break;
		}
		LOGI(TAG, "games partition shared");
		ud.shared = true;
		ud.fail = USB_DISK_OFF;
		if (!ud.poll)
			ud.poll = mainloop_add_timer(ud.ml, POLL_MS, POLL_MS, on_poll, NULL);
		run(JOB_STATUS, "status");	/* SHARED or NO_HOST: then answered */
		return;
	case JOB_STATUS:
		switch (code) {
		case CMD_OK:
			publish(USB_DISK_SHARED, true);
			break;
		case CMD_NO_HOST:
			publish(USB_DISK_NO_HOST, true);
			break;
		case CMD_EJECTED:
			LOGI(TAG, "ejected by the computer");
			ud.want = false;
			ud.fail = USB_DISK_EJECTED;
			break;
		default:
			LOGW(TAG, "no longer shared");
			ud.want = false;
			ud.fail = USB_DISK_FAILED;
			break;
		}
		break;
	case JOB_STOP:
		if (code != CMD_OK) {
			LOGW(TAG, "%s stop failed: %d: the games partition is not back", ud.cmd, code);
			ud.stuck = true;
			break;
		}
		run(JOB_CHECK, "status");	/* back as far as status says too */
		return;
	case JOB_CHECK:
		if (code != CMD_NOT_SHARED) {
			LOGW(TAG, "%s stop: status %d after it: the games partition is not back", ud.cmd, code);
			ud.stuck = true;
			break;
		}
		ud.shared = false;
		ud.stuck = false;
		LOGI(TAG, "the games partition is back");
		break;
	case JOB_FIRST:
		/* a bare_app before this one left it with the computer */
		if (code == CMD_OK) {
			LOGI(TAG, "starting: the games partition is with the computer (left so before)");
			ud.shared = true;
			ud.want = true;
			if (!ud.poll)
				ud.poll = mainloop_add_timer(ud.ml, POLL_MS, POLL_MS, on_poll, NULL);
			publish(USB_DISK_SHARED, false);
			return;
		}
		if (code == CMD_NO_HOST || code == CMD_EJECTED) {
			LOGI(TAG, "starting: the games partition left shared, no computer holds it: taken back");
			ud.shared = true;
		}
		break;
	default:
		break;
	}
	reconcile();
}

/* What is wanted against what is: one command at a time */
static void reconcile(void)
{
	if (ud.job != JOB_NONE || ud.retry)
		return;		/* once it has ended */
	if (ud.want && !ud.shared) {
		LOGI(TAG, "sharing the games partition");
		publish(USB_DISK_STARTING, false);
		run(JOB_START, "start");
		return;
	}
	if (!ud.want && ud.shared && ud.stuck) {
		poll_stop();
		publish(USB_DISK_STUCK, true);	/* asked again: ACT_USB_DISK 0 */
		return;
	}
	if (!ud.want && ud.shared) {
		poll_stop();
		LOGI(TAG, "taking the games partition back");
		publish(USB_DISK_STOPPING, false);
		run(JOB_STOP, "stop");
		return;
	}
	if (ud.want) {
		/* shared and wanted: what the last status said */
		enum usb_disk_state s = state_now();

		publish(s == USB_DISK_NO_HOST ? USB_DISK_NO_HOST : USB_DISK_SHARED, true);
		return;
	}
	poll_stop();
	/* neither: back on the device, or never left it; given back by the
	 * player, the screen closes itself (USB_DISK_GIVEN_BACK) */
	publish(ud.close_after ? USB_DISK_GIVEN_BACK : ud.fail, true);
}

static void want(bool on)
{
	if (!ud.cmd)
		return;
	if (on && !ud.want) {
		ud.busy_tries = 0;
		ud.fail = USB_DISK_OFF;
	}
	ud.want = on;
	ud.asked++;
	reconcile();
}

static int usb_disk_init(const struct control_env *env)
{
	const char *cmd = getenv("BARE_APP_USB_DISK");
	struct gui_ctx *c;

	ud.ml = env->ml;
	ud.cmd = cmd && *cmd ? cmd : env->pf->usb_disk;
	if (ud.cmd && access(ud.cmd, X_OK) < 0)
		ud.cmd = NULL;
	c = ctx_lock();
	c->usb_disk.available = ud.cmd != NULL;
	c->usb_disk.state = USB_DISK_OFF;
	ctx_unlock(CTX_USB_DISK);
	if (ud.cmd)
		run(JOB_FIRST, "status");	/* left with the computer before? */
	return 0;
}

static void usb_disk_action(const struct gui_action *a)
{
	switch (a->type) {
	case ACT_OPEN_SCREEN:
		if (a->arg == SCREEN_USB_DISK) {
			ud.close_after = false;
			ud.opened = true;
			if (ud.stuck && ud.shared) {
				/* a stop failed: the screen opened says so and offers it
				 * again (A), never shares anew (round 2's review of run 2) */
				reconcile();
				break;
			}
			want(true);
		}
		break;
	case ACT_USB_DISK:
		ud.close_after = !a->arg;	/* given back: the screen goes then */
		if (!a->arg)
			ud.stuck = false;	/* asked again after a failed stop */
		want(a->arg);
		break;
	case ACT_BACK:
		/* ctl_nav has run: the screen gone (B, the FIFO, its own close
		 * once given back): not wanted, OFF once it is back */
		if (ud.opened && !screen_open() && ud.cmd) {
			ud.opened = false;
			ud.close_after = false;
			ud.want = false;
			ud.fail = USB_DISK_OFF;
			reconcile();
		}
		break;
	default:
		break;
	}
}

/* Quitting: a command waited for at most QUIT_WAIT_MS (a stop that hangs
 * does not hold bare_app's end: round 2's review of run 2); false if it
 * has not ended then (said) */
#define QUIT_WAIT_MS 15000
static bool wait_quitting(pid_t pid, int *status, const char *what)
{
	for (int ms = 0; ms < QUIT_WAIT_MS; ms += 50) {
		pid_t r = waitpid(pid, status, WNOHANG);

		if (r == pid)
			return true;
		if (r < 0 && errno != EINTR)
			return false;
		usleep(50 * 1000);
	}
	LOGW(TAG, "quitting: %s %s has not ended in %d s: not waited for", ud.cmd, what, QUIT_WAIT_MS / 1000);
	return false;
}

/* Quitting: the partition back on the device before bare_app goes, the
 * command running waited for (nothing else happens any more), each at
 * most QUIT_WAIT_MS */
static void usb_disk_deinit(void)
{
	int status = 0;

	poll_stop();
	if (ud.retry)
		mainloop_timer_cancel(ud.ml, ud.retry);
	ud.retry = NULL;
	if (ud.out >= 0) {
		mainloop_remove_fd(ud.ml, ud.out);
		close(ud.out);
		ud.out = -1;
	}
	if (ud.pid > 0) {
		if (!wait_quitting(ud.pid, &status, "running")) {
			ud.pid = 0;
			ud.job = JOB_NONE;
			return;	/* hung: nothing more asked of it */
		}
		if (ud.job == JOB_START && WIFEXITED(status) && WEXITSTATUS(status) == CMD_OK)
			ud.shared = true;
		if (ud.job == JOB_STOP && WIFEXITED(status) && WEXITSTATUS(status) == CMD_OK)
			ud.shared = false;	/* (status not asked: quitting) */
		ud.pid = 0;
	}
	ud.job = JOB_NONE;
	if (ud.shared && ud.cmd) {
		pid_t pid;

		/* logged before the fork: the child of a program with threads
		 * only execs (a lock of the log held by another thread at the
		 * fork would never be let go in it) */
		LOGI(TAG, "quitting: taking the games partition back");
		pid = fork();
		if (pid == 0) {
			execl(ud.cmd, ud.cmd, "stop", (char *)NULL);
			_exit(127);
		}
		if (pid > 0)
			wait_quitting(pid, &status, "stop");
		ud.shared = false;
	}
}

const struct control_ops ctl_usb_disk = {
	.name = "usb-disk",
	.init = usb_disk_init,
	.on_action = usb_disk_action,
	.deinit = usb_disk_deinit,
};
