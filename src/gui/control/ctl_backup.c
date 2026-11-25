/*
 * Copies of the saved games (ACT_GAME_ENDED): once a game ends, the
 * platform's backup command (platform.backup, the SDK's /usr/sbin/bare-backup;
 * BARE_APP_BACKUP instead) runs as "<cmd> auto FOLDER" in the background:
 * it makes a copy only if the game's data changed since its last one and
 * keeps the last three. Nothing waits for it: it is a process of its own
 * (the child that started it ends at once), its errors go to bare_app's
 * log. "autobackup=0" in the settings file: none.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "control.h"
#include "core/log.h"
#include "games/game_proc.h"
#include "hal/platform.h"
#include "services/config.h"

#define TAG "backup"

static const char *cmd;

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

static int backup_init(const struct control_env *env)
{
	cmd = game_setting("BARE_APP_BACKUP", env->pf ? env->pf->backup : NULL);
	return 0;
}

static void backup_action(const struct gui_action *a)
{
	if (a->type == ACT_GAME_ENDED)
		start(a->data);
}

const struct control_ops ctl_backup = {
	.name = "backup",
	.init = backup_init,
	.on_action = backup_action,
};
