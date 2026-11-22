#include "log.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "util.h"

static enum log_level max_level = LOG_INFO;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t t0;

void log_set_level(enum log_level level)
{
	max_level = level;
}

enum log_level log_get_level(void)
{
	return max_level;
}

void log_msg(enum log_level level, const char *tag, const char *fmt, ...)
{
	static const char letter[] = "EWID";
	uint64_t t;
	va_list ap;

	if (level > max_level)
		return;
	pthread_mutex_lock(&lock);
	t = now_ms();
	if (!t0)
		t0 = t;
	t -= t0;
	fprintf(stderr, "[%4u.%03u] %c %s: ", (unsigned)(t / 1000), (unsigned)(t % 1000),
		letter[level], tag);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	pthread_mutex_unlock(&lock);
}

void log_cap(long max, long keep)
{
	struct stat st;
	char *tail, *from;
	ssize_t n;
	int fd = STDERR_FILENO;

	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= max || keep <= 0 || keep >= max)
		return;
	tail = malloc((size_t)keep);
	if (!tail)
		return;
	pthread_mutex_lock(&lock);
	fflush(stderr);
	fflush(stdout);
	{
		/* opened for appending only: read through a new descriptor */
		int rd = open("/proc/self/fd/2", O_RDONLY | O_CLOEXEC);

		n = rd >= 0 ? pread(rd, tail, (size_t)keep, st.st_size - keep) : -1;
		if (rd >= 0)
			close(rd);
	}
	if (n > 0) {
		/* from the first whole line; the writers append (O_APPEND), the
		 * file shrinks under them and they go on at its new end */
		from = memchr(tail, '\n', (size_t)n);
		from = from ? from + 1 : tail;
		if (!ftruncate(fd, 0)) {
			char note[96];
			int len = snprintf(note, sizeof(note), "[log cut: %lld bytes before]\n",
					   (long long)(st.st_size - (n - (from - tail))));

			/* a failed write has nowhere to be told */
			if (write(fd, note, (size_t)len) >= 0)
				(void)!write(fd, from, (size_t)(n - (from - tail)));
		}
	}
	pthread_mutex_unlock(&lock);
	free(tail);
}
