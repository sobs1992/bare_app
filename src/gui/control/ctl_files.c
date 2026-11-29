/*
 * The file manager's jobs (CTX_FILES): ACT_FILES brings a job (struct
 * files_job, services/files.h), run in a thread of its own so that copying
 * gigabytes never holds the control loop; its progress comes back over the
 * bus (EV_FILES, at most every FILES_PROGRESS_MS) into the context. One job
 * at a time: another one while it runs is refused (the screen waits for
 * the end anyway). ACT_FILES_CANCEL stops it between two pieces of work.
 * A job that says install_lock (a game's folder deleted) runs under
 * game-install's lock (platform game_install_lock, BARE_APP_INSTALL_LOCK
 * instead), taken without waiting: held by an install or the site's delete,
 * the job fails at once with EBUSY, nothing done.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/file.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "control.h"
#include "core/bus.h"
#include "core/log.h"
#include "games/game.h"
#include "gui/ctx.h"
#include "hal/platform.h"
#include "services/files.h"

#define TAG "files"

static struct {
	int sub;
	pthread_t thread;
	bool running;		/* a thread to join */
	volatile bool cancel;
	struct files_job *job;
	unsigned job_no;
	const char *install_lock;	/* game-install's lock file, NULL none */
	int lock_fd;			/* held for the job, -1 none */
} cf = { .lock_fd = -1 };

static void unlock(void)
{
	if (cf.lock_fd >= 0)
		close(cf.lock_fd);
	cf.lock_fd = -1;
}

/* game-install's lock taken for the job: false if someone holds it */
static bool lock(void)
{
	int fd;

	if (!cf.install_lock)
		return true;
	fd = open(cf.install_lock, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0) {	/* no lock to keep: nothing else installs either */
		LOGW(TAG, "%s: %s", cf.install_lock, strerror(errno));
		return true;
	}
	if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
		close(fd);
		return false;
	}
	cf.lock_fd = fd;
	return true;
}

static const char *op_name(enum files_op op)
{
	static const char *const names[] = {
		[FILES_COPY] = "copy", [FILES_MOVE] = "move", [FILES_DELETE] = "delete",
		[FILES_MKDIR] = "mkdir", [FILES_MKFILE] = "mkfile", [FILES_RENAME] = "rename",
		[FILES_SAVE] = "save", [FILES_SIZE] = "size",
	};

	return op <= FILES_SIZE ? names[op] : "?";
}

/* the job's thread */
static void progress(const struct files_progress *p, void *ud)
{
	struct ev e = { .type = EV_FILES };

	(void)ud;
	e.u.files = *p;
	bus_post(&e);
}

static void *worker(void *arg)
{
	const struct files_job *j = arg;

	/* a game's own folder: the guard again, here, right before it goes
	 * (round 2's review of run 2: a description <root>/<id>.ini gave the
	 * whole card as the game's folder) */
	if (j->op == FILES_DELETE && j->game_folder)
		for (int i = 0; i < j->n; i++) {
			char why[96];

			if (!game_folder_ok(files_job_src(j, i), why, sizeof(why))) {
				struct files_progress p = { .state = FILES_FAILED, .op = j->op, .err = FILES_ERR_NOT_GAME };

				snprintf(p.failed, sizeof(p.failed), "%s", files_job_src(j, i));
				LOGW(TAG, "delete refused: %s is not a game's own folder (%s): nothing deleted",
				     files_job_src(j, i), why);
				progress(&p, NULL);
				return NULL;
			}
		}
	/* a game's saves: their guard again, here (the second review of round
	 * 2's run 2: a game.ini in a folder "wine" had the Wine prefix) */
	if (j->op == FILES_DELETE && j->game_saves)
		for (int i = 0; i < j->n; i++) {
			char why[96];

			if (!game_saves_ok(files_job_src(j, i), game_def_by_id(j->name), why, sizeof(why))) {
				struct files_progress p = { .state = FILES_FAILED, .op = j->op, .err = FILES_ERR_NOT_GAME };

				snprintf(p.failed, sizeof(p.failed), "%s", files_job_src(j, i));
				LOGW(TAG, "delete refused: %s is not the game's own saves (%s): nothing deleted",
				     files_job_src(j, i), why);
				progress(&p, NULL);
				return NULL;
			}
		}
	files_run(arg, progress, NULL, &cf.cancel);
	return NULL;
}

/* the control loop */
static void publish(const struct files_progress *p)
{
	struct gui_ctx *c = ctx_lock();

	c->files.job = cf.job_no;
	c->files.progress = *p;
	ctx_unlock(CTX_FILES);
}

static void on_progress(const struct ev *e, void *ud)
{
	const struct files_progress *p = &e->u.files;

	(void)ud;
	if (!cf.running)
		return;
	publish(p);
	if (p->state == FILES_RUNNING)
		return;
	/* the end: its last word */
	pthread_join(cf.thread, NULL);
	cf.running = false;
	if (p->state == FILES_FAILED)
		LOGW(TAG, "%s failed: %s: %s", op_name(p->op), p->failed, strerror(p->err));
	else
		LOGI(TAG, "%s %s: %d files, %llu bytes", op_name(p->op),
		     p->state == FILES_DONE ? "done" : "cancelled", p->files_done,
		     (unsigned long long)p->bytes_done);
	free(cf.job);
	cf.job = NULL;
	unlock();
}

static void start(const struct files_job *j)
{
	struct files_progress p = { .state = FILES_RUNNING, .op = j->op };

	if (cf.running) {
		LOGW(TAG, "%s refused: a job runs", op_name(j->op));
		return;
	}
	if (j->install_lock && !lock()) {
		LOGW(TAG, "%s refused: %s is held (an install or the site's delete)", op_name(j->op),
		     cf.install_lock);
		cf.job_no++;
		p.state = FILES_FAILED;
		p.err = EBUSY;
		publish(&p);
		return;
	}
	cf.job = files_job_dup(j);
	if (!cf.job) {
		unlock();
		return;
	}
	cf.cancel = false;
	cf.job_no++;
	publish(&p);	/* the screen sees it taken at once */
	if (pthread_create(&cf.thread, NULL, worker, cf.job) != 0) {
		p.state = FILES_FAILED;
		p.err = EAGAIN;
		publish(&p);
		free(cf.job);
		cf.job = NULL;
		unlock();
		return;
	}
	cf.running = true;
	LOGI(TAG, "%s: %d sources -> %s%s%s", op_name(j->op), j->n, j->dir, j->name[0] ? "/" : "",
	     j->name);
}

static int files_init(const struct control_env *env)
{
	struct gui_ctx *c;

	/* the card made writable through the platform's card-rw, where there
	 * is one (without it, as before: the job remounts it itself) */
	files_card_rw(env->pf && env->pf->card_rw && access(env->pf->card_rw, X_OK) == 0 ?
		      env->pf->card_rw : NULL, "/games");
	cf.install_lock = getenv("BARE_APP_INSTALL_LOCK");
	if (!cf.install_lock || !*cf.install_lock)
		cf.install_lock = env->pf ? env->pf->game_install_lock : NULL;
	cf.sub = bus_subscribe(EV_FILES, on_progress, NULL);
	if (cf.sub <= 0)
		return -1;
	c = ctx_lock();
	c->files.available = true;
	ctx_unlock(CTX_FILES);
	return 0;
}

static void files_action(const struct gui_action *a)
{
	if (a->type == ACT_FILES && a->data)
		start(a->data);
	else if (a->type == ACT_FILES_CANCEL && cf.running)
		cf.cancel = true;
}

static void files_deinit(void)
{
	if (cf.running) {
		cf.cancel = true;
		pthread_join(cf.thread, NULL);
		cf.running = false;
	}
	free(cf.job);
	cf.job = NULL;
	unlock();
	bus_unsubscribe(cf.sub);
}

const struct control_ops ctl_files = {
	.name = "files",
	.init = files_init,
	.on_action = files_action,
	.deinit = files_deinit,
};
