#define _GNU_SOURCE
#include "game_log.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "core/log.h"
#include "core/util.h"

#define TAG "gamelog"

struct game_log {
	int file;
	int rd, wr;		/* the pipe: we read, the game writes */
	int quit;		/* eventfd: the game has ended, the thread finishes */
	int kmsg;		/* /dev/kmsg from the start on, -1 none */
	pthread_t thread;
	uint64_t start_ms;
	time_t start_time;
	char path[PATH_MAX];
	/* the thread's until it is joined */
	off_t head;		/* where the head of the game's text ends */
	off_t head_max;		/* the head's room: the header and GAME_LOG_HEAD */
	char *ring;		/* the tail, GAME_LOG_TAIL bytes */
	size_t ring_pos, ring_len;	/* where the next byte goes, bytes in it */
	unsigned long long left_out;	/* bytes between the head and the tail */
	bool dirty;		/* the tail changed since it was written */
	uint64_t flushed_ms;
	bool line_start;	/* the next byte starts a line: its time first */
	off_t end;		/* the file's end */
};

static char last[PATH_MAX];	/* game_log_last() */

const char *game_log_last(void)
{
	return last;
}

void game_log_forget(void)
{
	last[0] = '\0';
}

bool game_log_tail(const char *path, char *buf, size_t size)
{
	static const char mark[] = "--- what the game printed ---\n";
	char head[4096], *m;
	FILE *f = fopen(path, "r");
	long len, from;
	size_t n, got;

	if (!f || size < 2) {
		if (f)
			fclose(f);
		return false;
	}
	/* the head is short: where the game's part starts */
	got = fread(head, 1, sizeof(head) - 1, f);
	head[got] = '\0';
	m = strstr(head, mark);
	from = m ? (long)(m - head + sizeof(mark) - 1) : 0;
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	if (len - from > (long)size - 1)
		from = len - ((long)size - 1);
	fseek(f, from, SEEK_SET);
	n = fread(buf, 1, size - 1, f);
	fclose(f);
	buf[n] = '\0';
	/* cut: from the next whole line */
	if (m ? from > (long)(m - head + sizeof(mark) - 1) : from > 0) {
		char *nl = strchr(buf, '\n');

		if (nl)
			memmove(buf, nl + 1, strlen(nl + 1) + 1);
	}
	return true;
}

/* "~/" -> $HOME */
static bool expand(const char *dir, char *buf, size_t size)
{
	const char *home = getenv("HOME");
	int n;

	if (!strncmp(dir, "~/", 2))
		n = snprintf(buf, size, "%s/%s", home && *home ? home : "/tmp", dir + 2);
	else
		n = snprintf(buf, size, "%s", dir);
	return n >= 0 && (size_t)n < size;
}

/* A name that is one directory below the logs' */
static const char *safe_name(const char *name)
{
	return name && *name && *name != '.' && !strchr(name, '/') ? name : "game";
}

bool game_log_path(const char *dir, const char *name, int n, char *buf, size_t size)
{
	char top[PATH_MAX];
	int len;

	if (!dir || !*dir || !expand(dir, top, sizeof(top)))
		return false;
	len = snprintf(buf, size, "%s/%s/%d.log", top, safe_name(name), n);
	return len >= 0 && (size_t)len < size && access(buf, F_OK) == 0;
}

static void put_at(struct game_log *l, const void *data, size_t n, off_t at)
{
	const char *p = data;

	while (n) {
		ssize_t w = pwrite(l->file, p, n, at);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return;	/* the disk is full: what fits */
		p += w;
		n -= (size_t)w;
		at += w;
	}
}

/* At the end of the file (the head, the foot) */
static void put(struct game_log *l, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(struct game_log *l, const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if ((size_t)n >= sizeof(buf))
		n = sizeof(buf) - 1;
	put_at(l, buf, (size_t)n, l->end);
	l->end += n;
}

/* ---- the game's text: the head, then the tail ------------------------------ */

static void ring_add(struct game_log *l, const char *s, size_t n)
{
	size_t k;

	if (n >= GAME_LOG_TAIL) {
		l->left_out += l->ring_len + (n - GAME_LOG_TAIL);
		memcpy(l->ring, s + n - GAME_LOG_TAIL, GAME_LOG_TAIL);
		l->ring_pos = 0;
		l->ring_len = GAME_LOG_TAIL;
		return;
	}
	if (l->ring_len + n > GAME_LOG_TAIL) {
		l->left_out += l->ring_len + n - GAME_LOG_TAIL;
		l->ring_len = GAME_LOG_TAIL;
	} else {
		l->ring_len += n;
	}
	k = MIN(n, GAME_LOG_TAIL - l->ring_pos);
	memcpy(l->ring + l->ring_pos, s, k);
	memcpy(l->ring, s + k, n - k);
	l->ring_pos = (l->ring_pos + n) % GAME_LOG_TAIL;
}

static void emit(struct game_log *l, const char *s, size_t n)
{
	if (l->head < l->head_max) {
		size_t k = MIN(n, (size_t)(l->head_max - l->head));

		put_at(l, s, k, l->head);
		l->head += (off_t)k;
		l->end = l->head;
		s += k;
		n -= k;
	}
	if (n) {
		ring_add(l, s, n);
		l->dirty = true;
	}
}

/* The tail after the head, from a whole line on, over what was there */
static void flush_tail(struct game_log *l)
{
	size_t first = (l->ring_pos + GAME_LOG_TAIL - l->ring_len) % GAME_LOG_TAIL;
	size_t len = l->ring_len, skip = 0, a;
	unsigned long long left = l->left_out;
	off_t at = l->head;
	char mark[96];

	if (!l->dirty)
		return;
	/* a line cut in two by the ring: from the next one on */
	if (left) {
		while (skip < len && l->ring[(first + skip) % GAME_LOG_TAIL] != '\n')
			skip++;
		if (skip < len)
			skip++;
		else
			skip = 0;	/* one long line: as it is */
		left += skip;
		first = (first + skip) % GAME_LOG_TAIL;
		len -= skip;
		int n = snprintf(mark, sizeof(mark), "\n[... %llu bytes left out ...]\n", left);

		put_at(l, mark, (size_t)n, at);
		at += n;
	}
	a = MIN(len, GAME_LOG_TAIL - first);
	put_at(l, l->ring + first, a, at);
	at += (off_t)a;
	put_at(l, l->ring, len - a, at);
	at += (off_t)(len - a);
	if (ftruncate(l->file, at) < 0)
		LOGW(TAG, "%s: %s", l->path, strerror(errno));
	l->end = at;
	l->dirty = false;
	l->flushed_ms = now_ms();
}

/* What the game printed: each line with the seconds since the start */
static void add(struct game_log *l, const char *s, size_t n)
{
	while (n) {
		const char *nl = memchr(s, '\n', n);
		size_t k = nl ? (size_t)(nl - s) + 1 : n;

		if (l->line_start) {
			char t[24];
			uint64_t ms = now_ms() - l->start_ms;
			int len = snprintf(t, sizeof(t), "[%5llu.%03u] ", (unsigned long long)(ms / 1000),
					   (unsigned)(ms % 1000));

			emit(l, t, (size_t)len);
		}
		emit(l, s, k);
		l->line_start = nl != NULL;
		s += k;
		n -= k;
	}
}

static void *reader(void *arg)
{
	struct game_log *l = arg;
	char buf[4096];
	bool open = true;
	ssize_t n;

	for (;;) {
		struct pollfd p[2] = { { .fd = open ? l->rd : -1, .events = POLLIN },
				       { .fd = l->quit, .events = POLLIN } };
		int timeout = -1;

		if (l->dirty) {
			int64_t left = (int64_t)GAME_LOG_FLUSH_MS - (int64_t)(now_ms() - l->flushed_ms);

			timeout = left > 0 ? (int)left : 0;
		}
		if (poll(p, 2, timeout) < 0 && errno != EINTR)
			break;
		if (p[1].revents & POLLIN)
			break;	/* the game has ended */
		if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
			n = read(l->rd, buf, sizeof(buf));
			if (n > 0)
				add(l, buf, (size_t)n);
			else if (n == 0 || (errno != EAGAIN && errno != EINTR))
				open = false;	/* everything that writes to it is gone */
		}
		if (l->dirty && now_ms() - l->flushed_ms >= GAME_LOG_FLUSH_MS)
			flush_tail(l);
	}
	/* The game is gone: all it printed is in the pipe. What it left
	 * behind (wineserver) may hold it open: up to what is there now. */
	while (open) {
		n = read(l->rd, buf, sizeof(buf));
		if (n > 0)
			add(l, buf, (size_t)n);
		else if (n < 0 && errno == EINTR)
			continue;
		else
			break;
	}
	if (!l->line_start)
		add(l, "\n", 1);
	flush_tail(l);
	return NULL;
}

/* ---- the head and the foot -------------------------------------------------- */

static void when(char *buf, size_t size, time_t t)
{
	struct tm tm;

	localtime_r(&t, &tm);
	strftime(buf, size, "%Y-%m-%d %H:%M:%S", &tm);
}

static void head(struct game_log *l, const struct game_log_req *r, const char *path,
		 char *const *argv, const char *const *env, const char *dir)
{
	struct utsname u;
	char t[32];

	when(t, sizeof(t), l->start_time);
	put(l, "bare_app: a launch of a game\n");
	put(l, "game:     %s (%s, %s)\n", r->title ? r->title : "", safe_name(r->name), r->key ? r->key : "");
	put(l, "started:  %s\n", t);
	put(l, "program:  %s\n", path);
	put(l, "args:    ");
	for (int i = 1; argv && argv[i]; i++)
		put(l, " %s", argv[i]);
	put(l, "\nin:       %s\n", dir ? dir : "");
	for (int i = 0; env && env[i]; i++)
		put(l, "env:      %s\n", env[i]);
	if (uname(&u) == 0)
		put(l, "system:   %s %s %s %s\n", u.sysname, u.release, u.version, u.machine);
	put(l, "--- what the game printed ---\n");
}

/* The kernel's lines since the start, its last GAME_LOG_KERNEL bytes */
static void kernel(struct game_log *l)
{
	char rec[2048], *text = malloc(GAME_LOG_KERNEL);
	size_t len = 0;
	unsigned long long dropped = 0;

	put(l, "--- what the kernel said meanwhile ---\n");
	if (l->kmsg < 0 || !text) {
		put(l, "(not known)\n");
		free(text);
		return;
	}
	for (;;) {
		ssize_t n = read(l->kmsg, rec, sizeof(rec) - 1);
		unsigned long long us;
		char line[2100], *msg, *nl;
		int k;

		if (n < 0 && errno == EPIPE)
			continue;	/* records overwritten before we read them */
		if (n <= 0)
			break;		/* EAGAIN: no more */
		rec[n] = '\0';
		msg = strchr(rec, ';');
		if (!msg || sscanf(rec, "%*u,%*u,%llu", &us) != 1)
			continue;
		msg++;
		nl = strchr(msg, '\n');	/* then the record's KEY=value lines */
		if (nl)
			*nl = '\0';
		k = snprintf(line, sizeof(line), "[%5llu.%06llu] %s\n", us / 1000000, us % 1000000, msg);
		if (k < 0)
			continue;
		if ((size_t)k > GAME_LOG_KERNEL)
			k = GAME_LOG_KERNEL;
		if (len + (size_t)k > GAME_LOG_KERNEL) {
			size_t drop = len + (size_t)k - GAME_LOG_KERNEL;
			char *cut = memchr(text + drop, '\n', len - drop);

			drop = cut ? (size_t)(cut - text) + 1 : len;
			memmove(text, text + drop, len - drop);
			len -= drop;
			dropped += drop;
		}
		memcpy(text + len, line, (size_t)k);
		len += (size_t)k;
	}
	if (dropped)
		put(l, "[... %llu bytes of it left out ...]\n", dropped);
	if (!len)
		put(l, "(nothing)\n");
	put_at(l, text, len, l->end);
	l->end += (off_t)len;
	free(text);
}

static void foot(struct game_log *l, int status, bool stopped)
{
	uint64_t ms = now_ms() - l->start_ms;
	char t[32];

	when(t, sizeof(t), time(NULL));
	put(l, "--- the end ---\n");
	put(l, "ended:    %s, after %llu:%02u.%u\n", t, (unsigned long long)(ms / 60000),
	    (unsigned)(ms / 1000 % 60), (unsigned)(ms / 100 % 10));
	if (status < 0)
		put(l, "how:      did not start: %s\n", strerror(-status));
	else if (stopped)
		put(l, "how:      stopped by bare_app (the player quit), %s %d\n",
		    WIFSIGNALED(status) ? "signal" : "exit status",
		    WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
	else if (WIFSIGNALED(status))
		put(l, "how:      signal %d (%s)%s\n", WTERMSIG(status), strsignal(WTERMSIG(status)),
		    WCOREDUMP(status) ? ", core dumped" : "");
	else
		put(l, "how:      exit status %d\n", WEXITSTATUS(status));
	kernel(l);
}

/* ---- a launch --------------------------------------------------------------- */

static void turn_over(const char *dir)
{
	char from[PATH_MAX + 16], to[PATH_MAX + 16];

	for (int i = GAME_LOG_KEEP - 1; i >= 1; i--) {
		snprintf(from, sizeof(from), "%s/%d.log", dir, i);
		snprintf(to, sizeof(to), "%s/%d.log", dir, i + 1);
		if (rename(from, to) < 0 && errno != ENOENT)
			LOGW(TAG, "%s: %s", from, strerror(errno));
	}
}

static bool make_dirs(char *path)
{
	for (char *p = path + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		if (mkdir(path, 0755) < 0 && errno != EEXIST) {
			*p = '/';
			return false;
		}
		*p = '/';
	}
	return mkdir(path, 0755) == 0 || errno == EEXIST;
}

struct game_log *game_log_open(const struct game_log_req *r, const char *path,
			       char *const *argv, const char *const *env, const char *dir)
{
	struct game_log *l;
	char top[PATH_MAX], sub[PATH_MAX];
	int fds[2];

	if (!r || !r->dir || !*r->dir || !expand(r->dir, top, sizeof(top)))
		return NULL;
	if (snprintf(sub, sizeof(sub), "%s/%s", top, safe_name(r->name)) >= (int)sizeof(sub) ||
	    !make_dirs(sub)) {
		LOGW(TAG, "%s: %s", sub, strerror(errno));
		return NULL;
	}
	l = calloc(1, sizeof(*l));
	if (!l)
		return NULL;
	l->file = l->rd = l->wr = l->quit = l->kmsg = -1;
	l->ring = malloc(GAME_LOG_TAIL);
	turn_over(sub);
	snprintf(l->path, sizeof(l->path), "%.*s/1.log", (int)sizeof(l->path) - 8, sub);
	l->file = open(l->path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (!l->ring || l->file < 0 || pipe2(fds, O_CLOEXEC) < 0) {
		LOGW(TAG, "%s: %s", l->path, strerror(errno));
		goto fail;
	}
	l->rd = fds[0];
	l->wr = fds[1];
	fcntl(l->rd, F_SETFL, O_NONBLOCK);
	l->quit = eventfd(0, EFD_CLOEXEC);
	if (l->quit < 0)
		goto fail;
	/* the kernel's lines from now on */
	l->kmsg = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (l->kmsg >= 0 && lseek(l->kmsg, 0, SEEK_END) < 0) {
		close(l->kmsg);
		l->kmsg = -1;
	}
	l->start_ms = now_ms();
	l->start_time = time(NULL);
	l->line_start = true;
	l->flushed_ms = l->start_ms;
	head(l, r, path, argv, env, dir);
	l->head = l->end;
	l->head_max = l->head + GAME_LOG_HEAD;
	if (pthread_create(&l->thread, NULL, reader, l) != 0)
		goto fail;
	LOGI(TAG, "the game's log: %s", l->path);
	snprintf(last, sizeof(last), "%s", l->path);
	return l;
fail:
	if (l->kmsg >= 0)
		close(l->kmsg);
	if (l->quit >= 0)
		close(l->quit);
	if (l->rd >= 0)
		close(l->rd);
	if (l->wr >= 0)
		close(l->wr);
	if (l->file >= 0)
		close(l->file);
	free(l->ring);
	free(l);
	return NULL;
}

int game_log_fd(const struct game_log *l)
{
	return l ? l->wr : -1;
}

void game_log_started(struct game_log *l)
{
	if (l && l->wr >= 0) {
		close(l->wr);
		l->wr = -1;
	}
}

void game_log_close(struct game_log *l, int status, bool stopped)
{
	uint64_t one = 1;

	if (!l)
		return;
	game_log_started(l);
	if (write(l->quit, &one, sizeof(one)) != sizeof(one))
		LOGW(TAG, "%s: %s", l->path, strerror(errno));
	pthread_join(l->thread, NULL);
	foot(l, status, stopped);
	close(l->file);
	close(l->rd);
	close(l->quit);
	if (l->kmsg >= 0)
		close(l->kmsg);
	free(l->ring);
	free(l);
}
