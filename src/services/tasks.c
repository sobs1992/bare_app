/*
 * The task manager's readings from procfs (see tasks.h). Each sample walks
 * /proc: a process's stat for its name, memory and whether it is a kernel
 * thread, each of its threads' stat for the CPU time, state and core, and
 * the fdinfo of its files on /dev/dri for the GPU time of its DRM clients.
 * The counters of the previous sample (CPU ticks by thread, GPU nanoseconds
 * by client) give the loads; a thread is known by its id and start time,
 * so an id used again is a new thread.
 */
#include "tasks.h"

#include <dirent.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/util.h"

#define PATH_LEN 512
#define MAX_PROFILING 4		/* panfrost GPUs */
#define MAX_ENGINES 4		/* drm-engine-* names */
#define ENGINE_NAME 24
#define FDINFO_LEN 4096
#define PF_KTHREAD 0x00200000UL	/* stat's flags: a kernel thread */

struct tick_rec {
	int tid;
	unsigned long long start, ticks;
};

struct client_rec {
	unsigned long long id;
	unsigned long long ns[MAX_ENGINES];
};

struct tasks {
	char root[128];	/* PATH_LEN leaves room for /proc/<pid>/task/<tid>/stat */
	long clk_tck, page_kb;
	uint64_t prev_ms;	/* 0: no previous sample */
	/* CPU ticks by thread: the previous sample's (sorted by tid) and this one's */
	struct tick_rec *prev, *cur;
	size_t nprev, ncur, cap_prev, cap_cur;
	/* GPU time by DRM client: the same */
	struct client_rec *cprev, *ccur;
	size_t ncprev, nccur, cap_cprev, cap_ccur;
	int nengines;
	char engines[MAX_ENGINES][ENGINE_NAME];
	/* panfrost's profiling switches: what they were */
	int nprof;
	char prof_path[MAX_PROFILING][PATH_LEN];
	char prof_old[MAX_PROFILING][8];
	/* this sample's whole lists, cut to the busiest after sorting */
	struct task_thread *threads;
	struct task_proc *procs;
	size_t nthreads, nprocs, cap_threads, cap_procs;
};

/* ---- small things --------------------------------------------------------- */

static bool grow(void **p, size_t *cap, size_t need, size_t size)
{
	size_t n = *cap ? *cap : 64;
	void *q;

	if (need <= *cap)
		return true;
	while (n < need)
		n *= 2;
	q = realloc(*p, n * size);
	if (!q)
		return false;
	*p = q;
	*cap = n;
	return true;
}

static void copy_str(char *dst, size_t size, const char *src, size_t len)
{
	if (len > size - 1)
		len = size - 1;
	memcpy(dst, src, len);
	dst[len] = '\0';
}

/* A pid, a tid or an fd: digits, at most 15 of them (the paths' %.15s) */
static bool all_digits(const char *s)
{
	size_t n = 0;

	if (!*s)
		return false;
	for (; *s; s++, n++)
		if (*s < '0' || *s > '9' || n == 15)
			return false;
	return true;
}

static int percent(unsigned long long part, unsigned long long whole)
{
	unsigned long long p;

	if (!whole)
		return 0;
	p = (part * 100 + whole / 2) / whole;
	return p > 100000 ? 100000 : (int)p;
}

/* ---- stat ----------------------------------------------------------------- */

struct stat_line {
	char comm[TASKS_NAME];
	char state;
	unsigned long long ticks;	/* utime + stime */
	unsigned long long start;	/* starttime */
	long rss_pages;
	int core;
	bool kernel;
};

/* "pid (comm) S ppid ...": comm may hold spaces and ")", so it ends at the
 * last ")". Fields counted as in proc(5): 3 state, 9 flags, 14 utime, 15
 * stime, 22 starttime, 24 rss, 39 processor */
static bool parse_stat(char *buf, struct stat_line *st)
{
	char *l = strchr(buf, '('), *r = strrchr(buf, ')'), *p, *end;
	long long f[40] = { 0 };
	int i;

	if (!l || !r || r < l || r[1] != ' ' || !r[2])
		return false;
	copy_str(st->comm, sizeof(st->comm), l + 1, (size_t)(r - l - 1));
	st->state = r[2];
	p = r + 3;
	for (i = 4; i < 40; i++) {
		f[i] = strtoll(p, &end, 10);
		if (end == p)
			break;
		p = end;
	}
	if (i < 25)
		return false;
	st->ticks = (unsigned long long)f[14] + (unsigned long long)f[15];
	st->start = (unsigned long long)f[22];
	st->rss_pages = (long)f[24];
	st->core = i > 39 ? (int)f[39] : -1;
	st->kernel = ((unsigned long)f[9] & PF_KTHREAD) != 0;
	return true;
}

static bool read_stat(const struct tasks *t, const char *rel, struct stat_line *st)
{
	char path[PATH_LEN], buf[1024];

	snprintf(path, sizeof(path), "%s%s", t->root, rel);
	if (read_text_file(path, buf, sizeof(buf)) <= 0)
		return false;
	return parse_stat(buf, st);
}

static int by_tid(const void *a, const void *b)
{
	const struct tick_rec *x = a, *y = b;

	return (x->tid > y->tid) - (x->tid < y->tid);
}

/* The thread's ticks since the previous sample, -1 if it was not there */
static long long ticks_since(const struct tasks *t, int tid, unsigned long long start,
			     unsigned long long ticks)
{
	struct tick_rec key = { .tid = tid };
	const struct tick_rec *r = t->nprev ? bsearch(&key, t->prev, t->nprev, sizeof(key), by_tid) : NULL;

	if (!r || r->start != start)
		return -1;	/* new since then */
	return ticks >= r->ticks ? (long long)(ticks - r->ticks) : 0;
}

/* ---- the GPU -------------------------------------------------------------- */

static int engine_index(struct tasks *t, const char *name, size_t len)
{
	int i;

	for (i = 0; i < t->nengines; i++)
		if (strlen(t->engines[i]) == len && !strncmp(t->engines[i], name, len))
			return i;
	if (t->nengines == MAX_ENGINES || len >= ENGINE_NAME)
		return -1;
	copy_str(t->engines[t->nengines], ENGINE_NAME, name, len);
	return t->nengines++;
}

static const struct client_rec *client_find(const struct client_rec *list, size_t n,
					    unsigned long long id)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (list[i].id == id)
			return &list[i];
	return NULL;
}

/*
 * One fdinfo of a DRM file: its client and the nanoseconds of each engine
 * ("drm-engine-fragment:\t123 ns"). A client seen already in this sample
 * (a dup()ed or inherited file) is not counted twice. Into delta: what
 * each engine ran for it since the previous sample. True if it has engines.
 */
static bool drm_client(struct tasks *t, char *info, unsigned long long delta[MAX_ENGINES])
{
	struct client_rec rec = { 0 };
	const struct client_rec *old;
	bool has_id = false, engines = false;
	char *line, *save = NULL;
	int i;

	for (line = strtok_r(info, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *colon = strchr(line, ':');

		if (!colon)
			continue;
		if (!strncmp(line, "drm-client-id:", 14)) {
			rec.id = strtoull(colon + 1, NULL, 10);
			has_id = true;
		} else if (!strncmp(line, "drm-engine-", 11)) {
			i = engine_index(t, line + 11, (size_t)(colon - line - 11));
			if (i >= 0) {
				rec.ns[i] = strtoull(colon + 1, NULL, 10);
				engines = true;
			}
		}
	}
	if (!has_id || !engines || client_find(t->ccur, t->nccur, rec.id))
		return false;
	if (!grow((void **)&t->ccur, &t->cap_ccur, t->nccur + 1, sizeof(rec)))
		return false;
	t->ccur[t->nccur++] = rec;
	old = client_find(t->cprev, t->ncprev, rec.id);
	for (i = 0; i < MAX_ENGINES; i++)
		if (old && rec.ns[i] > old->ns[i])
			delta[i] += rec.ns[i] - old->ns[i];
	return true;
}

/* The GPU time of a process's DRM clients: false if it has none */
static bool proc_gpu(struct tasks *t, const char *pid, unsigned long long delta[MAX_ENGINES])
{
	char path[PATH_LEN], link[64], info[FDINFO_LEN];
	struct dirent *e;
	bool any = false;
	DIR *d;
	ssize_t n;

	snprintf(path, sizeof(path), "%s/proc/%.15s/fd", t->root, pid);
	d = opendir(path);
	if (!d)
		return false;
	while ((e = readdir(d)) != NULL) {
		if (!all_digits(e->d_name))
			continue;
		snprintf(path, sizeof(path), "%s/proc/%.15s/fd/%.15s", t->root, pid, e->d_name);
		n = readlink(path, link, sizeof(link) - 1);
		if (n < 9)
			continue;
		link[n] = '\0';
		if (strncmp(link, "/dev/dri/", 9))
			continue;
		snprintf(path, sizeof(path), "%s/proc/%.15s/fdinfo/%.15s", t->root, pid, e->d_name);
		if (read_text_file(path, info, sizeof(info)) <= 0)
			continue;
		any |= drm_client(t, info, delta);
	}
	closedir(d);
	return any;
}

static int busiest_engine(const unsigned long long delta[MAX_ENGINES], uint64_t dt_ms)
{
	unsigned long long top = 0;
	int i, p;

	for (i = 0; i < MAX_ENGINES; i++)
		if (delta[i] > top)
			top = delta[i];
	p = percent(top, dt_ms * 1000000ULL);
	return p > 100 ? 100 : p;
}

static void profiling_on(struct tasks *t)
{
	char pattern[PATH_LEN], buf[8];
	glob_t g;
	size_t i;

	snprintf(pattern, sizeof(pattern), "%s/sys/bus/platform/drivers/panfrost/*/profiling", t->root);
	if (glob(pattern, 0, NULL, &g))
		return;
	for (i = 0; i < g.gl_pathc && t->nprof < MAX_PROFILING; i++) {
		if (read_text_file(g.gl_pathv[i], buf, sizeof(buf)) <= 0)
			continue;
		buf[strcspn(buf, "\n")] = '\0';
		snprintf(t->prof_path[t->nprof], PATH_LEN, "%s", g.gl_pathv[i]);
		snprintf(t->prof_old[t->nprof], sizeof(t->prof_old[0]), "%s", buf);
		t->nprof++;
		if (strcmp(buf, "1"))
			write_int_file(g.gl_pathv[i], 1);
	}
	globfree(&g);
}

static void profiling_back(struct tasks *t)
{
	int i;

	for (i = 0; i < t->nprof; i++)
		if (strcmp(t->prof_old[i], "1"))
			write_int_file(t->prof_path[i], atoi(t->prof_old[i]));
	t->nprof = 0;
}

/* ---- a sample ------------------------------------------------------------- */

struct tasks *tasks_open(const char *root)
{
	struct tasks *t = calloc(1, sizeof(*t));

	if (!t)
		return NULL;
	snprintf(t->root, sizeof(t->root), "%s", root ? root : "");
	t->clk_tck = sysconf(_SC_CLK_TCK);
	if (t->clk_tck <= 0)
		t->clk_tck = 100;
	t->page_kb = sysconf(_SC_PAGESIZE) / 1024;
	if (t->page_kb <= 0)
		t->page_kb = 4;
	profiling_on(t);
	return t;
}

void tasks_close(struct tasks *t)
{
	if (!t)
		return;
	profiling_back(t);
	free(t->prev);
	free(t->cur);
	free(t->cprev);
	free(t->ccur);
	free(t->threads);
	free(t->procs);
	free(t);
}

/* The threads of process pid into t->threads, their CPU into p */
static void sample_threads(struct tasks *t, const char *pid, struct task_proc *p, uint64_t dt_ms,
			   int *running)
{
	char rel[PATH_LEN], path[PATH_LEN];
	unsigned long long sum = 0;
	struct stat_line st;
	struct dirent *e;
	bool known = dt_ms > 0;
	long long d;
	DIR *dir;

	snprintf(path, sizeof(path), "%s/proc/%.15s/task", t->root, pid);
	dir = opendir(path);
	if (!dir)
		return;
	while ((e = readdir(dir)) != NULL) {
		struct task_thread *th;

		if (!all_digits(e->d_name))
			continue;
		snprintf(rel, sizeof(rel), "/proc/%.15s/task/%.15s/stat", pid, e->d_name);
		if (!read_stat(t, rel, &st))
			continue;
		if (!grow((void **)&t->cur, &t->cap_cur, t->ncur + 1, sizeof(*t->cur)) ||
		    !grow((void **)&t->threads, &t->cap_threads, t->nthreads + 1, sizeof(*t->threads)))
			break;
		t->cur[t->ncur++] = (struct tick_rec){ atoi(e->d_name), st.start, st.ticks };
		th = &t->threads[t->nthreads++];
		memset(th, 0, sizeof(*th));
		snprintf(th->name, sizeof(th->name), "%s", st.comm);
		snprintf(th->proc, sizeof(th->proc), "%s", p->name);
		th->pid = p->pid;
		th->tid = atoi(e->d_name);
		th->state = st.state;
		th->core = st.core;
		th->cpu = -1;
		p->threads++;
		if (st.state == 'R')
			(*running)++;
		if (!known)
			continue;
		d = ticks_since(t, th->tid, st.start, st.ticks);
		if (d < 0)	/* new: all its time is since then, more or less */
			d = 0;
		th->cpu = percent((unsigned long long)d * 1000, (unsigned long long)t->clk_tck * dt_ms);
		sum += (unsigned long long)d;
	}
	closedir(dir);
	p->cpu = known ? percent(sum * 1000, (unsigned long long)t->clk_tck * dt_ms) : -1;
}

static int thread_order(const void *a, const void *b)
{
	const struct task_thread *x = a, *y = b;

	if (x->cpu != y->cpu)
		return y->cpu - x->cpu;
	return x->tid - y->tid;
}

static int proc_order(const void *a, const void *b)
{
	const struct task_proc *x = a, *y = b;

	if (x->cpu != y->cpu)
		return y->cpu - x->cpu;
	if (x->gpu != y->gpu)
		return y->gpu - x->gpu;
	return x->pid - y->pid;
}

void tasks_sample(struct tasks *t, uint64_t now, struct tasks_info *out)
{
	uint64_t dt_ms = t->prev_ms && now > t->prev_ms ? now - t->prev_ms : 0;
	unsigned long long gpu_all[MAX_ENGINES] = { 0 };
	char path[PATH_LEN], rel[PATH_LEN];
	struct stat_line st;
	bool gpu_seen = false;
	struct dirent *e;
	DIR *dir;
	void *swap;
	size_t i, n;

	memset(out, 0, sizeof(*out));
	t->ncur = t->nccur = t->nthreads = t->nprocs = 0;
	snprintf(path, sizeof(path), "%s/proc", t->root);
	dir = opendir(path);
	while (dir && (e = readdir(dir)) != NULL) {
		unsigned long long gpu[MAX_ENGINES] = { 0 };
		struct task_proc *p;

		if (!all_digits(e->d_name))
			continue;
		snprintf(rel, sizeof(rel), "/proc/%.15s/stat", e->d_name);
		if (!read_stat(t, rel, &st))
			continue;	/* gone meanwhile */
		if (!grow((void **)&t->procs, &t->cap_procs, t->nprocs + 1, sizeof(*t->procs)))
			break;
		p = &t->procs[t->nprocs++];
		memset(p, 0, sizeof(*p));
		snprintf(p->name, sizeof(p->name), "%s", st.comm);
		p->pid = atoi(e->d_name);
		p->kernel = st.kernel;
		p->rss_mb = st.rss_pages > 0 ? (uint32_t)((st.rss_pages * t->page_kb + 512) / 1024) : 0;
		p->gpu = -1;
		sample_threads(t, e->d_name, p, dt_ms, &out->running);
		if (!p->kernel && proc_gpu(t, e->d_name, gpu)) {
			gpu_seen = true;
			for (i = 0; i < MAX_ENGINES; i++)
				gpu_all[i] += gpu[i];
			if (dt_ms)
				p->gpu = busiest_engine(gpu, dt_ms);
		}
	}
	if (dir)
		closedir(dir);

	/* a GPU nobody uses is idle, if it is one whose time is counted */
	out->gpu = dt_ms && (gpu_seen || t->nprof) ? busiest_engine(gpu_all, dt_ms) : -1;
	out->nprocs_total = (int)t->nprocs;
	out->nthreads_total = (int)t->nthreads;
	qsort(t->threads, t->nthreads, sizeof(*t->threads), thread_order);
	n = t->nthreads < TASKS_MAX_THREADS ? t->nthreads : TASKS_MAX_THREADS;
	memcpy(out->threads, t->threads, n * sizeof(*t->threads));
	out->nthreads = (int)n;
	qsort(t->procs, t->nprocs, sizeof(*t->procs), proc_order);
	n = t->nprocs < TASKS_MAX_PROCS ? t->nprocs : TASKS_MAX_PROCS;
	memcpy(out->procs, t->procs, n * sizeof(*t->procs));
	out->nprocs = (int)n;

	/* this sample's counters are the next one's previous */
	qsort(t->cur, t->ncur, sizeof(*t->cur), by_tid);
	swap = t->prev;
	t->prev = t->cur;
	t->cur = swap;
	n = t->cap_prev;
	t->cap_prev = t->cap_cur;
	t->cap_cur = n;
	t->nprev = t->ncur;
	swap = t->cprev;
	t->cprev = t->ccur;
	t->ccur = swap;
	n = t->cap_cprev;
	t->cap_cprev = t->cap_ccur;
	t->cap_ccur = n;
	t->ncprev = t->nccur;
	t->prev_ms = now;
}
