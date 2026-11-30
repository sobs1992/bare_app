#define _GNU_SOURCE
#include "game_proc.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "core/log.h"
#include "core/util.h"
#include "game_ipc.h"
#include "game_msgq.h"

#define TAG "game"
/* Room for the game's own picture (game_ipc.h) for the stream, as big as
 * the hardware encoders take (VCMI's 1708x960 on the GO Ultra); a memfd
 * takes memory only for what the game writes into it */
#ifdef CONFIG_STREAM
#define GAME_FULL_WIDTH 1920
#define GAME_FULL_HEIGHT 1088
#else
#define GAME_FULL_WIDTH 0
#define GAME_FULL_HEIGHT 0
#endif
#define STOP_WAIT_MS 1000	/* unless game_spawn.stop_wait_ms says otherwise */
#define STOP_WAIT_MAX_MS 10000

extern char **environ;

struct game_proc {
	pid_t pid;
	int sock;
	struct game_shm *shm;
	size_t shm_size;
	unsigned full_front;	/* the game's own picture held */
	struct hal_fb full_fb;
	uint64_t full_ms;	/* now_ms() it came, 0 none */
	uint64_t frame_ms;	/* now_ms() of the last frame (or "the same") */
	unsigned front;		/* buffer the view thread reads */
	struct hal_fb fb;
	bool ended;
	bool paused;
	bool paced;		/* the game says when a frame did not change */
	uint32_t held;		/* GP_BIT()s sent as pressed */
	uint32_t axes;		/* bits of the axes sent off centre */
	bool takes_keys, takes_mouse;	/* a keyboard's keys as they are, a mouse */
	int stop_wait_ms;	/* after SIGTERM, before SIGKILL */
	uint8_t keys[32];	/* key codes below 256 sent as pressed */
	uint8_t mouse;		/* mouse buttons sent as pressed */
	struct game_log *log;	/* NULL: it prints to our stderr */
	struct game_msgq input;	/* what its socket did not take yet */
};

int game_proc_mkdir(const char *dir, char *buf, size_t size)
{
	const char *home = getenv("HOME");
	char *p;

	if (!strncmp(dir, "~/", 2))
		snprintf(buf, size, "%s/%s", home && *home ? home : "/tmp", dir + 2);
	else
		snprintf(buf, size, "%s", dir);
	for (p = buf + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		if (mkdir(buf, 0755) < 0 && errno != EEXIST)
			return -1;
		*p = '/';
	}
	return mkdir(buf, 0755) < 0 && errno != EEXIST ? -1 : 0;
}

int game_proc_alsa_name(const char *node, char *buf, size_t size)
{
	unsigned card, dev;

	if (sscanf(node, "/dev/snd/pcmC%uD%up", &card, &dev) != 2)
		return -1;
	snprintf(buf, size, "plughw:%u,%u", card, dev);
	return 0;
}

int game_proc_alsa_out(const char *node, const char *prefix, char *buf, size_t size)
{
	unsigned card, dev;

	if (!prefix || !*prefix)
		return game_proc_alsa_name(node, buf, size);
	if (sscanf(node, "/dev/snd/pcmC%uD%up", &card, &dev) != 2)
		return -1;
	snprintf(buf, size, "%s:CARD=%u,DEV=%u", prefix, card, dev);
	return 0;
}

int game_proc_sibling(const char *name, char *buf, size_t size)
{
	char self[PATH_MAX], *slash;
	ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);

	if (n < 0)
		return -1;
	self[n] = '\0';
	slash = strrchr(self, '/');
	if (slash)
		*slash = '\0';
	return snprintf(buf, size, "%s/%s", self, name) < (int)size ? 0 : -1;
}

/* Our environment with s->env added (an entry there replaces ours) */
static char **make_env(const char *const *add)
{
	size_t n = 0, k = 0, i, j;
	char **env;

	while (environ[n])
		n++;
	while (add && add[k])
		k++;
	env = calloc(n + k + 1, sizeof(*env));
	if (!env)
		return NULL;
	for (i = 0, n = 0; environ[i]; i++) {
		size_t len = strcspn(environ[i], "=");

		for (j = 0; j < k; j++)
			if (!strncmp(add[j], environ[i], len) && add[j][len] == '=')
				break;
		if (j == k)
			env[n++] = environ[i];
	}
	for (j = 0; j < k; j++)
		env[n++] = (char *)add[j];
	return env;
}

static int spawn(struct game_proc *g, const struct game_spawn *s, int sock, int shm)
{
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t attr;
	sigset_t none, all;
	char **env = make_env(s->env);
	int err;

	if (!env)
		return -1;
	/* signals are blocked in all our threads (signalfd): not in the game */
	sigemptyset(&none);
	sigfillset(&all);
	posix_spawnattr_init(&attr);
	posix_spawnattr_setsigmask(&attr, &none);
	posix_spawnattr_setsigdefault(&attr, &all);
	/* a process group of its own: what the game starts (Wine's processes)
	 * pauses and ends with it */
	posix_spawnattr_setpgroup(&attr, 0);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF |
				 POSIX_SPAWN_SETPGROUP);
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, sock, GAME_IPC_SOCK);
	posix_spawn_file_actions_adddup2(&fa, shm, GAME_IPC_SHM);
	if (g->log) {
		posix_spawn_file_actions_adddup2(&fa, game_log_fd(g->log), STDOUT_FILENO);
		posix_spawn_file_actions_adddup2(&fa, game_log_fd(g->log), STDERR_FILENO);
	}
	posix_spawn_file_actions_addchdir_np(&fa, s->dir);
	err = posix_spawn(&g->pid, s->path, &fa, &attr, s->argv, env);
	posix_spawn_file_actions_destroy(&fa);
	posix_spawnattr_destroy(&attr);
	free(env);
	game_log_started(g->log);
	if (err) {
		LOGE(TAG, "%s: %s", s->path, strerror(err));
		game_log_close(g->log, -err, false);
		g->log = NULL;
		errno = err;
		return -1;
	}
	LOGI(TAG, "started %s (pid %d, in %s)", s->path, (int)g->pid, s->dir);
	return 0;
}

struct game_proc *game_proc_start(const struct game_spawn *s)
{
	struct game_proc *g;
	int sv[2] = { -1, -1 }, mem = -1, child_sock = -1, child_mem = -1, err;
	struct game_shm hdr = { .width = s->width, .height = s->height, .stride = s->width * 4,
				.full_width = GAME_FULL_WIDTH, .full_height = GAME_FULL_HEIGHT };

	g = calloc(1, sizeof(*g));
	if (!g)
		return NULL;
	g->takes_keys = s->keyboard;
	g->takes_mouse = s->mouse;
	g->stop_wait_ms = s->stop_wait_ms > 0 ? MIN(s->stop_wait_ms, STOP_WAIT_MAX_MS) : STOP_WAIT_MS;
	g->sock = -1;
	g->shm = MAP_FAILED;
	g->shm_size = game_shm_size(&hdr);
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, sv) < 0 ||
	    (mem = memfd_create("game-frames", MFD_CLOEXEC)) < 0 ||
	    ftruncate(mem, (off_t)g->shm_size) < 0)
		goto fail;
	g->shm = mmap(NULL, g->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, mem, 0);
	if (g->shm == MAP_FAILED)
		goto fail;
	*g->shm = hdr;
	atomic_store(&g->shm->middle, 1);	/* the game starts with 0, we hold 2 */
	atomic_store(&g->shm->full_middle, 1);
	g->full_front = 2;
	g->shm->magic = GAME_SHM_MAGIC;
	g->front = 2;
	g->fb = (struct hal_fb){ .width = s->width, .height = s->height, .stride = hdr.stride,
				 .format = HAL_FMT_XRGB8888 };
	/* above the target numbers, so that dup2() always makes a copy */
	child_sock = fcntl(sv[1], F_DUPFD_CLOEXEC, 10);
	child_mem = fcntl(mem, F_DUPFD_CLOEXEC, 10);
	g->log = game_log_open(s->log, s->path, s->argv, s->env, s->dir);
	if (child_sock < 0 || child_mem < 0 || spawn(g, s, child_sock, child_mem) < 0)
		goto fail;
	g->sock = sv[0];
	close(sv[1]);
	close(mem);
	close(child_sock);
	close(child_mem);
	return g;

fail:
	err = errno;
	if (g->shm != MAP_FAILED)
		munmap(g->shm, g->shm_size);
	if (sv[0] >= 0)
		close(sv[0]);
	if (sv[1] >= 0)
		close(sv[1]);
	if (mem >= 0)
		close(mem);
	if (child_sock >= 0)
		close(child_sock);
	if (child_mem >= 0)
		close(child_mem);
	game_log_close(g->log, -err, false);
	free(g);
	errno = err;
	return NULL;
}

bool game_proc_paced(const struct game_proc *g)
{
	return g->paced;
}

void game_proc_frame_limit(struct game_proc *g, int fps)
{
	atomic_store(&g->shm->frame_us, fps > 0 ? 1000000u / (unsigned)fps : 0u);
}

void game_proc_want_full(struct game_proc *g, bool want)
{
	if (g->shm->full_width && atomic_load(&g->shm->full_want) != want)
		atomic_store(&g->shm->full_want, want);
	if (!want)
		g->full_ms = 0;	/* what it gave before is old when asked again */
}

const struct hal_fb *game_proc_full(struct game_proc *g)
{
	uint64_t now = now_ms();

	if (atomic_load(&g->shm->full_middle) & GAME_SHM_FRESH) {
		uint32_t size;

		g->full_front = atomic_exchange(&g->shm->full_middle, g->full_front) & ~GAME_SHM_FRESH;
		size = atomic_load(&g->shm->full_size[g->full_front]);
		g->full_fb = (struct hal_fb){
			.pixels = game_shm_full(g->shm, g->full_front),
			.width = (int)MIN(size & 0xffff, g->shm->full_width),
			.height = (int)MIN(size >> 16, g->shm->full_height),
			.stride = (int)g->shm->full_width * 4,
			.format = HAL_FMT_XRGB8888,
		};
		g->full_ms = now;
	}
	/*
	 * The last one while the game draws nothing (loading, a new screen):
	 * the stream keeps its size. A game that draws its frames for a second
	 * without one has stopped giving it (a view no bigger than the frame).
	 */
	if (!g->full_ms || g->frame_ms > g->full_ms + 1000)
		return NULL;
	return g->full_fb.width && g->full_fb.height ? &g->full_fb : NULL;
}

int game_proc_pid(const struct game_proc *g)
{
	return (int)g->pid;
}

int game_proc_fd(struct game_proc *g)
{
	return g->sock;
}

const struct hal_fb *game_proc_frame(struct game_proc *g, bool *ended, bool *same)
{
	struct game_msg m;
	ssize_t n;

	/* it reads again: what waited for it goes now */
	if (g->input.n)
		game_msgq_flush(&g->input, g->sock);

	*same = false;
	while (!g->ended) {
		n = recv(g->sock, &m, sizeof(m), 0);
		if (n == (ssize_t)sizeof(m) && m.type == GAME_MSG_FRAME && (m.flags & GAME_FRAME_SAME)) {
			*same = g->paced = true;
			g->frame_ms = now_ms();
			continue;
		}
		if (n > 0)
			continue;	/* "frame published": the newest one is taken below */
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && errno == EAGAIN)
			break;
		g->ended = true;	/* EOF: the game process is gone */
	}
	*ended = g->ended;
	if (!(atomic_load(&g->shm->middle) & GAME_SHM_FRESH))
		return NULL;
	g->front = atomic_exchange(&g->shm->middle, g->front) & ~GAME_SHM_FRESH;
	g->frame_ms = now_ms();
	g->fb.pixels = game_shm_frame(g->shm, g->front);
	return &g->fb;
}

/* Sent now or as soon as the game reads (game_msgq.h): a release that its
 * full socket refused is not lost */
static void send_msg(struct game_proc *g, const struct game_msg *m)
{
	if (!game_msgq_send(&g->input, g->sock, m)) {
		LOGD(TAG, "input %d/%d lost: the game's socket is gone", m->type, m->code);
		return;
	}
	if (m->type == GAME_MSG_BUTTON && m->code < 32)
		g->held = m->pressed ? g->held | GP_BIT(m->code) : g->held & ~GP_BIT(m->code);
	else if (m->type == GAME_MSG_AXIS && m->code < 32)
		g->axes = m->value ? g->axes | 1u << m->code : g->axes & ~(1u << m->code);
}

bool game_proc_hid(const struct game_proc *g, bool mouse)
{
	return g && (mouse ? g->takes_mouse : g->takes_keys);
}

static void hid_input(struct game_proc *g, const struct gp_event *ev)
{
	struct game_msg m = { .pressed = ev->pressed };
	const int moves[3] = { ev->dx, ev->dy, ev->wheel };
	int i;

	switch (ev->type) {
	case GP_EV_KEY:
		if (ev->code < 0 || ev->code >= 256)
			return;
		m.type = GAME_MSG_KEY;
		m.value = (int16_t)ev->code;
		if (ev->pressed)
			g->keys[ev->code / 8] |= 1u << (ev->code % 8);
		else
			g->keys[ev->code / 8] &= ~(1u << (ev->code % 8));
		send_msg(g, &m);
		break;
	case GP_EV_MOUSE_BUTTON:
		if (ev->code < 0 || ev->code > 7)
			return;
		m.type = GAME_MSG_MOUSE_BUTTON;
		m.code = (uint8_t)ev->code;
		g->mouse = ev->pressed ? g->mouse | 1u << ev->code : g->mouse & ~(1u << ev->code);
		send_msg(g, &m);
		break;
	case GP_EV_MOUSE_MOVE:
		m.type = GAME_MSG_MOUSE_MOVE;
		for (i = 0; i < 3; i++)
			if (moves[i]) {
				m.code = (uint8_t)i;
				m.value = (int16_t)(moves[i] < -32767 ? -32767 : moves[i] > 32767 ? 32767 : moves[i]);
				send_msg(g, &m);
			}
		break;
	default:
		break;
	}
}

void game_proc_input(struct game_proc *g, const struct gp_event *ev)
{
	struct game_msg m = { .code = (uint8_t)ev->code };

	if (g->ended || g->paused)
		return;
	if (ev->type == GP_EV_KEY || ev->type == GP_EV_MOUSE_BUTTON || ev->type == GP_EV_MOUSE_MOVE) {
		if (game_proc_hid(g, ev->type != GP_EV_KEY))
			hid_input(g, ev);
		return;
	}
	if (ev->type == GP_EV_BUTTON) {
		if (ev->repeat)
			return;
		m.type = GAME_MSG_BUTTON;
		m.pressed = ev->pressed;
		m.flags = ev->stick ? GAME_BTN_STICK : 0;
	} else {
		m.type = GAME_MSG_AXIS;
		m.value = (int16_t)lrintf(ev->value * GAME_AXIS_MAX);
	}
	send_msg(g, &m);
}

void game_proc_pause(struct game_proc *g)
{
	unsigned i;

	if (g->ended || g->paused)
		return;
	/* the game reads them when it goes on: nothing stays held meanwhile */
	for (i = 0; i < 32; i++) {
		if (g->held & GP_BIT(i))
			send_msg(g, &(struct game_msg){ .type = GAME_MSG_BUTTON, .code = i });
		if (g->axes & 1u << i)
			send_msg(g, &(struct game_msg){ .type = GAME_MSG_AXIS, .code = i });
	}
	for (i = 0; i < 256; i++)
		if (g->keys[i / 8] & 1u << (i % 8))
			send_msg(g, &(struct game_msg){ .type = GAME_MSG_KEY, .value = (int16_t)i });
	for (i = 0; i < 8; i++)
		if (g->mouse & 1u << i)
			send_msg(g, &(struct game_msg){ .type = GAME_MSG_MOUSE_BUTTON, .code = i });
	memset(g->keys, 0, sizeof(g->keys));
	g->mouse = 0;
	kill(-g->pid, SIGSTOP);
	g->paused = true;
	LOGI(TAG, "paused (pid %d)", (int)g->pid);
}

const void *game_proc_user(const struct game_proc *g)
{
	return game_shm_user(g->shm);
}

void game_proc_menu(struct game_proc *g)
{
	if (g->ended || g->paused)
		return;
	send_msg(g, &(struct game_msg){ .type = GAME_MSG_MENU });
}

void game_proc_resume(struct game_proc *g)
{
	if (!g->paused)
		return;
	kill(-g->pid, SIGCONT);
	g->paused = false;
	LOGI(TAG, "resumed (pid %d)", (int)g->pid);
}

/* waitpid() with a deadline; 0 if the process is still there */
static pid_t wait_for(pid_t pid, int *status, int ms)
{
	struct timespec tick = { 0, 10 * 1000000L };
	pid_t r;

	for (;;) {
		r = waitpid(pid, status, WNOHANG);
		if (r != 0 || ms <= 0)
			return r;
		nanosleep(&tick, NULL);
		ms -= 10;
	}
}

int game_proc_stop(struct game_proc *g)
{
	int status = 0;
	bool stopped;

	if (!g)
		return 0;
	stopped = !g->ended;	/* still running: we end it */
	if (stopped)
		kill(-g->pid, SIGTERM);
	if (g->paused)
		kill(-g->pid, SIGCONT);	/* a stopped process gets SIGTERM only then */
	if (wait_for(g->pid, &status, g->stop_wait_ms) == 0) {
		LOGW(TAG, "the game does not stop, killing it");
		kill(-g->pid, SIGKILL);
		waitpid(g->pid, &status, 0);
	}
	/* whatever the game started and left behind */
	kill(-g->pid, SIGKILL);
	if (WIFEXITED(status))
		LOGI(TAG, "game ended, exit status %d", WEXITSTATUS(status));
	else if (WIFSIGNALED(status))
		LOGI(TAG, "game ended by signal %d", WTERMSIG(status));
	game_log_close(g->log, status, stopped);
	close(g->sock);
	munmap(g->shm, g->shm_size);
	free(g);
	return status;
}

const char *game_setting(const char *name, const char *def)
{
	const char *env = getenv(name);

	return env && *env ? env : def;
}

void game_vars_add(struct game_vars *gv, const char *fmt, ...)
{
	size_t room = sizeof(gv->buf) - gv->used;
	va_list ap;
	int n;

	if (gv->n == GAME_VARS_MAX) {
		LOGW(TAG, "too many variables for the game, %s dropped", fmt);
		return;
	}
	va_start(ap, fmt);
	n = vsnprintf(gv->buf + gv->used, room, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= room) {
		LOGW(TAG, "no room for a variable of the game, %s dropped", fmt);
		return;
	}
	gv->v[gv->n++] = gv->buf + gv->used;
	gv->v[gv->n] = NULL;
	gv->used += (size_t)n + 1;
}

void game_vars_alsa_default(struct game_vars *gv, const char *pcm)
{
	unsigned card, dev;

	if (!pcm || sscanf(pcm, "/dev/snd/pcmC%uD%up", &card, &dev) != 2)
		return;
	game_vars_add(gv, "ALSA_CARD=%u", card);
	game_vars_add(gv, "ALSA_PCM_DEVICE=%u", dev);
}

void game_vars_sdl_audio(struct game_vars *gv, const char *pcm, const char *prefix, char *alsa, size_t size)
{
	char name[64];

	if (pcm && game_proc_alsa_out(pcm, prefix, name, sizeof(name)) == 0) {
		game_vars_add(gv, "SDL_AUDIODRIVER=alsa");
		game_vars_add(gv, "AUDIODEV=%s", name);
	} else {
		game_vars_add(gv, "SDL_AUDIODRIVER=dummy");
		name[0] = '\0';
	}
	if (alsa)
		snprintf(alsa, size, "%s", name);
}
