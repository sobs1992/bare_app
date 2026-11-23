/*
 * The battery's history (see battlog.h). The battery is a power_supply
 * directory: capacity, current_now (current_avg on the RK817), voltage_now
 * (voltage_avg), status, charge_full (charge_full_design). Drivers disagree
 * on the current's sign: the status says which way it flows, as in
 * sysmon.c. A tick's current counts for the time since the tick before.
 *
 * A gap between two ticks is time asleep when CLOCK_BOOTTIME went on
 * further than CLOCK_MONOTONIC, or (a clock that is not told of the sleep,
 * hibernation) when the Unix time did by more than REAL_GAP_MS and the
 * date was not set meanwhile.
 */
#include "battlog.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/log.h"
#include "core/util.h"

#define TAG "battlog"
#define PATH_LEN 512
#define GAP_MS 3000		/* asleep between two ticks */
#define REAL_GAP_MS 30000
#define OFF_GAP_S 90		/* not running between the last record and now */
#define FLOOR_MIN_S 30		/* an interval this long tells a floor */
#define RATE_S 1800		/* the rate to empty: of this much time awake */
#define RATE_MIN_S 300
#define LIVE_RATE_MS 60000	/* ...else of the readings over this long */
#define SAVE_EVERY 10		/* records between two saves of the processes */
#define TRIM_EVERY 360		/* ...and of the history file cut to BATTLOG_KEEP_S */
#define PACC_MAX 64		/* processes counted by name, BATTLOG_OTHER the last */
#define PF_KTHREAD 0x00200000UL

static const char hist_magic[4] = { 'B', 'L', 'H', '1' };
static const char procs_magic[4] = { 'B', 'L', 'P', '1' };

struct hist_head {
	char magic[4];
	uint32_t rec_size;
};

struct pacc {
	char name[BATTLOG_NAME];
	unsigned long long ticks;	/* off the charger */
	double a;			/* its share of the charge drawn, uAh */
	double b_on, b_off;		/* its share of the time, s: screen on, dark */
};

struct procs_head {
	char magic[4];
	uint32_t size;		/* of this header */
	uint32_t from_t, nacc;
	double floor_on, floor_off, t_on, t_off;
};

struct pstat {
	int pid;
	unsigned long long start, ticks;
};

struct battlog {
	char root[128];
	char bat[PATH_LEN];		/* "" none */
	char hist[PATH_LEN], procs[PATH_LEN], raw[PATH_LEN];	/* "" not kept */
	bool raw_known, raw_full;	/* the last reading's full, known */
	int full_uah;			/* 0 unknown */
	long clk_tck;

	struct battlog_rec *recs;
	int n, cap_recs;
	int since_trim;

	/* the open interval */
	bool started;
	uint64_t cursor_ms;		/* the Unix time of the timeline: the last tick */
	double q_uah;
	uint64_t awake_ms;
	enum battlog_state state;
	char game[BATTLOG_KEY];
	uint8_t flags;

	/* the last tick */
	uint64_t mono_ms, boot_ms, real_ms;
	int cap, ma, mv, mw;

	struct battlog_sample live[BATTLOG_LIVE];
	int live_head, live_n;

	/* the processes */
	struct pstat *prev, *cur;
	size_t nprev, ncur, cap_prev, cap_cur;
	bool procs_seen;
	unsigned long long prev_boot_ticks;
	struct pacc acc[PACC_MAX];
	int nacc;
	uint32_t procs_from_t;
	double floor_on, floor_off;	/* mA, 0 unknown */
	double t_on, t_off;		/* s off the charger the processes' sums cover */
	bool full_unplugged;		/* full on the charger since it was off it last */
	int unsaved;
};

/* ---- small things ----------------------------------------------------------- */

static void copy_str(char *dst, size_t size, const char *src)
{
	size_t n = strlen(src);

	if (n > size - 1)
		n = size - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static int read_ll(const char *dir, const char *name, long long *val)
{
	char path[PATH_LEN + 32], buf[32], *end;
	long long v;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if (read_text_file(path, buf, sizeof(buf)) <= 0)
		return -1;
	v = strtoll(buf, &end, 10);
	if (end == buf)
		return -1;
	*val = v;
	return 0;
}

static bool awake(uint8_t state)
{
	return state == BATTLOG_MENU || state == BATTLOG_GAME || state == BATTLOG_SCREEN_OFF;
}

static bool screen_on(uint8_t state)
{
	return state == BATTLOG_MENU || state == BATTLOG_GAME;
}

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

/* ---- the battery -------------------------------------------------------------- */

/* The device's battery, not a pad's or a mouse's (scope "Device": the HID
 * drivers' batteries of what is plugged in or paired) */
static void find_battery(struct battlog *b)
{
	char path[PATH_LEN], dir[PATH_LEN + 64], type[32], scope[32];
	struct dirent *e;
	DIR *d;

	snprintf(path, sizeof(path), "%s/sys/class/power_supply", b->root);
	d = opendir(path);
	if (!d)
		return;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(dir, sizeof(dir), "%.300s/%.200s/type", path, e->d_name);
		if (read_text_file(dir, type, sizeof(type)) <= 0 || strcmp(type, "Battery"))
			continue;
		snprintf(dir, sizeof(dir), "%.300s/%.200s/scope", path, e->d_name);
		if (read_text_file(dir, scope, sizeof(scope)) <= 0 || strcmp(scope, "Device")) {
			snprintf(b->bat, sizeof(b->bat), "%.300s/%.200s", path, e->d_name);
			break;
		}
	}
	closedir(d);
}

static void read_full(struct battlog *b)
{
	long long uah;

	if (!read_ll(b->bat, "charge_full", &uah) || !read_ll(b->bat, "charge_full_design", &uah))
		b->full_uah = uah > 0 && uah < 100000000 ? (int)uah : 0;
}

static bool read_battery(struct battlog *b, int *cap, int *ma, int *mv, int *mw)
{
	long long c = -1, ua = 0, uv = 0, uw;
	char path[PATH_LEN + 32], status[32] = "";
	bool have_current, have_power;

	read_ll(b->bat, "capacity", &c);
	have_current = !read_ll(b->bat, "current_now", &ua) || !read_ll(b->bat, "current_avg", &ua);
	if (read_ll(b->bat, "voltage_now", &uv))
		read_ll(b->bat, "voltage_avg", &uv);
	have_power = !read_ll(b->bat, "power_now", &uw);
	snprintf(path, sizeof(path), "%s/status", b->bat);
	read_text_file(path, status, sizeof(status));
	if ((!strcmp(status, "Discharging") && ua > 0) || (!strcmp(status, "Charging") && ua < 0))
		ua = -ua;
	if (!have_power)
		uw = uv * ua / 1000000;
	else if ((ua < 0) != (uw < 0))
		uw = -uw;
	if (c < 0 && !have_current)
		return false;
	*cap = c >= 0 && c <= 100 ? (int)c : -1;
	*ma = (int)CLAMP(ua / 1000, -32000, 32000);
	*mv = (int)(uv / 1000);
	*mw = (int)(uw / 1000);
	return true;
}

/* ---- the files ------------------------------------------------------------------ */

static void hist_rewrite(struct battlog *b)
{
	char tmp[PATH_LEN + 8];
	struct hist_head h;
	FILE *f;

	if (!b->hist[0])
		return;
	snprintf(tmp, sizeof(tmp), "%s.new", b->hist);
	f = fopen(tmp, "wb");
	if (!f) {
		LOGW(TAG, "%s: %s", tmp, strerror(errno));
		return;
	}
	memcpy(h.magic, hist_magic, sizeof(h.magic));
	h.rec_size = sizeof(struct battlog_rec);
	if (fwrite(&h, sizeof(h), 1, f) != 1 ||
	    (b->n && fwrite(b->recs, sizeof(*b->recs), (size_t)b->n, f) != (size_t)b->n)) {
		fclose(f);
		unlink(tmp);
		return;
	}
	if (fclose(f) || rename(tmp, b->hist))
		LOGW(TAG, "%s: %s", b->hist, strerror(errno));
}

static void hist_append(struct battlog *b, const struct battlog_rec *r)
{
	int fd;

	if (!b->hist[0])
		return;
	fd = open(b->hist, O_WRONLY | O_APPEND | O_CLOEXEC);
	if (fd < 0) {
		hist_rewrite(b);	/* gone: everything again, with the header */
		return;
	}
	if (write(fd, r, sizeof(*r)) != (ssize_t)sizeof(*r))
		LOGW(TAG, "%s: %s", b->hist, strerror(errno));
	close(fd);
}

static void hist_load(struct battlog *b)
{
	struct hist_head h;
	struct battlog_rec r;
	FILE *f = b->hist[0] ? fopen(b->hist, "rb") : NULL;

	if (!f)
		return;
	if (fread(&h, sizeof(h), 1, f) != 1 || memcmp(h.magic, hist_magic, sizeof(h.magic)) ||
	    h.rec_size != sizeof(r)) {
		LOGW(TAG, "%s: not a history of this build, started again", b->hist);
		fclose(f);
		return;
	}
	while (fread(&r, sizeof(r), 1, f) == 1) {
		size_t cap = (size_t)b->cap_recs;

		r.game[BATTLOG_KEY - 1] = '\0';
		if (r.state >= BATTLOG_STATES || (b->n && r.t < b->recs[b->n - 1].t))
			continue;	/* damaged */
		if (!grow((void **)&b->recs, &cap, (size_t)b->n + 1, sizeof(r)))
			break;
		b->cap_recs = (int)cap;
		b->recs[b->n++] = r;
	}
	fclose(f);
}

static void procs_save(struct battlog *b)
{
	char tmp[PATH_LEN + 8];
	struct procs_head h = { .size = sizeof(h) };
	FILE *f;

	b->unsaved = 0;
	if (!b->procs[0])
		return;
	snprintf(tmp, sizeof(tmp), "%s.new", b->procs);
	f = fopen(tmp, "wb");
	if (!f)
		return;
	memcpy(h.magic, procs_magic, sizeof(h.magic));
	h.from_t = b->procs_from_t;
	h.nacc = (uint32_t)b->nacc;
	h.floor_on = b->floor_on;
	h.floor_off = b->floor_off;
	h.t_on = b->t_on;
	h.t_off = b->t_off;
	if (fwrite(&h, sizeof(h), 1, f) != 1 ||
	    (b->nacc && fwrite(b->acc, sizeof(b->acc[0]), (size_t)b->nacc, f) != (size_t)b->nacc)) {
		fclose(f);
		unlink(tmp);
		return;
	}
	if (fclose(f) || rename(tmp, b->procs))
		LOGW(TAG, "%s: %s", b->procs, strerror(errno));
}

static void procs_load(struct battlog *b)
{
	struct procs_head h;
	FILE *f = b->procs[0] ? fopen(b->procs, "rb") : NULL;
	int i;

	if (!f)
		return;
	if (fread(&h, sizeof(h), 1, f) == 1 && !memcmp(h.magic, procs_magic, sizeof(h.magic)) &&
	    h.size == sizeof(h) && h.nacc <= PACC_MAX &&
	    fread(b->acc, sizeof(b->acc[0]), h.nacc, f) == h.nacc) {
		b->nacc = (int)h.nacc;
		b->procs_from_t = h.from_t;
		b->floor_on = h.floor_on;
		b->floor_off = h.floor_off;
		b->t_on = h.t_on;
		b->t_off = h.t_off;
		for (i = 0; i < b->nacc; i++)
			b->acc[i].name[BATTLOG_NAME - 1] = '\0';
	}
	fclose(f);
}

/* The records older than BATTLOG_KEEP_S, or past BATTLOG_RECS, out */
static void trim(struct battlog *b, uint32_t now_s)
{
	int drop = 0;

	while (drop < b->n && now_s > BATTLOG_KEEP_S && b->recs[drop].t < now_s - BATTLOG_KEEP_S)
		drop++;
	if (b->n - drop > BATTLOG_RECS)
		drop = b->n - BATTLOG_RECS;
	b->since_trim = 0;
	if (!drop)
		return;
	memmove(b->recs, b->recs + drop, (size_t)(b->n - drop) * sizeof(*b->recs));
	b->n -= drop;
	hist_rewrite(b);
}

/* ---- the processes --------------------------------------------------------------- */

static int by_pid(const void *a, const void *b)
{
	const struct pstat *x = a, *y = b;

	return (x->pid > y->pid) - (x->pid < y->pid);
}

/* "pid (comm) S ...": comm, flags (9), utime + stime (14, 15), starttime (22) */
static bool parse_stat(char *buf, char comm[BATTLOG_NAME], unsigned long *flags,
		       unsigned long long *ticks, unsigned long long *start)
{
	char *l = strchr(buf, '('), *r = strrchr(buf, ')'), *p, *end;
	unsigned long long f[23] = { 0 };
	size_t len;
	int i;

	if (!l || !r || r < l || r[1] != ' ' || !r[2])
		return false;
	len = (size_t)(r - l - 1);
	if (len > BATTLOG_NAME - 1)
		len = BATTLOG_NAME - 1;
	memcpy(comm, l + 1, len);
	comm[len] = '\0';
	p = r + 3;
	for (i = 4; i < 23; i++) {
		f[i] = strtoull(p, &end, 10);
		if (end == p)
			return false;
		p = end;
	}
	*flags = (unsigned long)f[9];
	*ticks = f[14] + f[15];
	*start = f[22];
	return true;
}

static int acc_of(struct battlog *b, const char *name)
{
	int i;

	for (i = 0; i < b->nacc; i++)
		if (!strcmp(b->acc[i].name, name))
			return i;
	if (b->nacc == PACC_MAX - 1)
		name = BATTLOG_OTHER;
	for (i = 0; i < b->nacc; i++)
		if (!strcmp(b->acc[i].name, name))
			return i;
	if (b->nacc == PACC_MAX)
		return PACC_MAX - 1;
	memset(&b->acc[b->nacc], 0, sizeof(b->acc[0]));
	copy_str(b->acc[b->nacc].name, BATTLOG_NAME, name);
	return b->nacc++;
}

/*
 * The CPU ticks of every process since the last time, by name into
 * d[] (indices of b->acc), all of them into *total. A process started
 * since then has all of its ticks since; the first time counts nothing.
 */
static void sample_procs(struct battlog *b, uint64_t boot_ms, unsigned long long d[PACC_MAX],
			 unsigned long long *total)
{
	char path[PATH_LEN], buf[1024], comm[BATTLOG_NAME];
	unsigned long long ticks, start;
	unsigned long flags;
	struct dirent *e;
	void *swap;
	size_t n;
	DIR *dir;

	*total = 0;
	b->ncur = 0;
	snprintf(path, sizeof(path), "%s/proc", b->root);
	dir = opendir(path);
	while (dir && (e = readdir(dir)) != NULL) {
		struct pstat key, *old;
		long long delta;

		if (e->d_name[0] < '1' || e->d_name[0] > '9' || strlen(e->d_name) > 10)
			continue;
		snprintf(path, sizeof(path), "%s/proc/%s/stat", b->root, e->d_name);
		if (read_text_file(path, buf, sizeof(buf)) <= 0 ||
		    !parse_stat(buf, comm, &flags, &ticks, &start))
			continue;
		if (!grow((void **)&b->cur, &b->cap_cur, b->ncur + 1, sizeof(*b->cur)))
			break;
		key.pid = atoi(e->d_name);
		key.start = start;
		key.ticks = ticks;
		b->cur[b->ncur++] = key;
		if (!b->procs_seen)
			continue;
		old = b->nprev ? bsearch(&key, b->prev, b->nprev, sizeof(key), by_pid) : NULL;
		if (old && old->start == start)
			delta = ticks >= old->ticks ? (long long)(ticks - old->ticks) : 0;
		else if (start >= b->prev_boot_ticks)
			delta = (long long)ticks;	/* new since then */
		else
			delta = 0;
		if (delta <= 0)
			continue;
		d[acc_of(b, flags & PF_KTHREAD ? BATTLOG_KERNEL : comm)] += (unsigned long long)delta;
		*total += (unsigned long long)delta;
	}
	if (dir)
		closedir(dir);
	qsort(b->cur, b->ncur, sizeof(*b->cur), by_pid);
	swap = b->prev;
	b->prev = b->cur;
	b->cur = swap;
	n = b->cap_prev;
	b->cap_prev = b->cap_cur;
	b->cap_cur = n;
	b->nprev = b->ncur;
	b->prev_boot_ticks = boot_ms * (unsigned long long)b->clk_tck / 1000;
	b->procs_seen = true;
}

/* What the processes did over record r (just closed) */
static void count_procs(struct battlog *b, const struct battlog_rec *r, uint64_t boot_ms)
{
	unsigned long long d[PACC_MAX] = { 0 }, total;
	bool on = screen_on(r->state);
	double q, mean;
	int i;

	sample_procs(b, boot_ms, d, &total);
	if ((r->flags & BATTLOG_F_ONLINE) || !awake(r->state) || !r->dur_s)
		return;
	q = r->uah < 0 ? -(double)r->uah : 0;
	mean = q * 3.6 / r->dur_s;	/* uAh over s: mA */
	if (r->dur_s >= FLOOR_MIN_S && mean > 0) {
		double *floor = on ? &b->floor_on : &b->floor_off;

		if (!*floor || mean < *floor)
			*floor = mean;
	}
	if (on)
		b->t_on += r->dur_s;
	else
		b->t_off += r->dur_s;
	for (i = 0; i < b->nacc && total; i++) {
		double s = (double)d[i] / (double)total;

		if (!d[i])
			continue;
		b->acc[i].ticks += d[i];
		b->acc[i].a += s * q;
		if (on)
			b->acc[i].b_on += s * r->dur_s;
		else
			b->acc[i].b_off += s * r->dur_s;
	}
}

/* ---- the records --------------------------------------------------------------- */

static void add_record(struct battlog *b, const struct battlog_rec *r, uint64_t boot_ms)
{
	size_t cap = (size_t)b->cap_recs;

	if (!grow((void **)&b->recs, &cap, (size_t)b->n + 1, sizeof(*r)))
		return;
	b->cap_recs = (int)cap;
	b->recs[b->n++] = *r;
	hist_append(b, r);
	/* off the charger after a full charge: the processes' sums start again */
	if (r->flags & BATTLOG_F_FULL) {
		b->full_unplugged = true;
	} else if (!(r->flags & BATTLOG_F_ONLINE) && b->full_unplugged) {
		uint32_t from = b->n >= 2 ? b->recs[b->n - 2].t : r->t - r->dur_s;

		b->full_unplugged = false;
		b->nacc = 0;
		b->t_on = b->t_off = 0;
		b->procs_from_t = from;
		b->unsaved = SAVE_EVERY;
	}
	count_procs(b, r, boot_ms);
	if (++b->unsaved >= SAVE_EVERY)
		procs_save(b);
	if (++b->since_trim >= TRIM_EVERY || b->n > BATTLOG_RECS)
		trim(b, r->t);
}

/* The open interval into a record (nothing if it is shorter than a second) */
static void close_interval(struct battlog *b, uint64_t boot_ms)
{
	struct battlog_rec r;

	if (b->awake_ms >= 1000) {
		memset(&r, 0, sizeof(r));
		r.t = (uint32_t)(b->cursor_ms / 1000);
		r.dur_s = (uint32_t)((b->awake_ms + 500) / 1000);
		r.uah = (int32_t)(b->q_uah < 0 ? b->q_uah - 0.5 : b->q_uah + 0.5);
		r.mv = (uint16_t)CLAMP(b->mv, 0, 65535);
		r.cap = b->cap >= 0 ? (uint8_t)b->cap : 255;
		r.state = (uint8_t)b->state;
		r.flags = b->flags;
		copy_str(r.game, sizeof(r.game), b->game);
		read_full(b);
		add_record(b, &r, boot_ms);
	}
	b->q_uah = 0;
	b->awake_ms = 0;
}

/* Time not awake: its charge from the levels before and after */
static void level_record(struct battlog *b, enum battlog_state state, uint32_t t, uint32_t dur_s,
			 int cap_before, int cap_after, uint8_t flags, uint64_t boot_ms)
{
	struct battlog_rec r;

	memset(&r, 0, sizeof(r));
	r.t = t;
	r.dur_s = dur_s;
	if (cap_before >= 0 && cap_after >= 0)
		r.uah = (int32_t)((long long)(cap_after - cap_before) * b->full_uah / 100);
	r.mv = (uint16_t)CLAMP(b->mv, 0, 65535);
	r.cap = cap_after >= 0 ? (uint8_t)cap_after : 255;
	r.state = (uint8_t)state;
	r.flags = flags | BATTLOG_F_LEVEL;
	add_record(b, &r, boot_ms);
}

static void open_interval(struct battlog *b, const struct battlog_now *in, uint8_t flags)
{
	b->state = in->state;
	copy_str(b->game, sizeof(b->game), in->state == BATTLOG_GAME && in->game ? in->game : "");
	b->flags = flags;
}

/* The first tick: the time since the last record was bare_app not running */
static void start(struct battlog *b, const struct battlog_now *in, int cap, uint8_t flags)
{
	uint32_t now_s = (uint32_t)(in->real_ms / 1000);

	b->cursor_ms = in->real_ms;
	if (b->n) {
		const struct battlog_rec *last = &b->recs[b->n - 1];

		if (now_s > last->t + OFF_GAP_S)
			level_record(b, BATTLOG_OFF, now_s, now_s - last->t,
				     last->cap == 255 ? -1 : last->cap, cap, flags, in->boot_ms);
		else if (now_s < last->t)
			b->cursor_ms = (uint64_t)last->t * 1000;	/* the clock behind */
	}
	if (!b->procs_seen) {	/* the processes' ticks to count from */
		unsigned long long d[PACC_MAX] = { 0 }, total;

		sample_procs(b, in->boot_ms, d, &total);
	}
	if (!b->procs_from_t)
		b->procs_from_t = (uint32_t)(b->cursor_ms / 1000);
	open_interval(b, in, flags);
}

/* ---- the raw readings --------------------------------------------------------- */

/* A full charge starts a new file: not a start of bare_app while full */
static void raw_append(struct battlog *b, const struct battlog_now *in, int cap, int ma, int mv,
		       uint8_t flags)
{
	bool full = flags & BATTLOG_F_FULL;
	long long ocv_uv = 0;
	struct stat st;
	FILE *f;

	if (!b->raw[0])
		return;
	if ((full && b->raw_known && !b->raw_full) ||
	    (!stat(b->raw, &st) && st.st_size > BATTLOG_RAW_MAX)) {
		char prev[PATH_LEN + 8];

		snprintf(prev, sizeof(prev), "%s.prev", b->raw);
		if (rename(b->raw, prev))
			LOGW(TAG, "%s: %s", prev, strerror(errno));
	}
	b->raw_known = true;
	b->raw_full = full;
	read_ll(b->bat, "voltage_ocv", &ocv_uv);
	f = fopen(b->raw, "a");
	if (!f) {
		LOGW(TAG, "%s: %s", b->raw, strerror(errno));
		return;
	}
	if (stat(b->raw, &st) || !st.st_size)
		fputs(BATTLOG_RAW_HEAD "\n", f);
	fprintf(f, "%llu,%llu,%llu,%d,%d,%d,%lld,%d,%u,%s\n", (unsigned long long)in->real_ms,
		(unsigned long long)in->boot_ms, (unsigned long long)in->mono_ms, mv, ma, cap,
		ocv_uv / 1000, (int)in->state, flags,
		in->state == BATTLOG_GAME && in->game ? in->game : "");
	fclose(f);
}

struct battlog *battlog_open(const char *root, const char *battery, const char *path, uint32_t now_s)
{
	struct battlog *b = calloc(1, sizeof(*b));
	int i;

	if (!b)
		return NULL;
	copy_str(b->root, sizeof(b->root), root ? root : "");
	if (battery && *battery)
		copy_str(b->bat, sizeof(b->bat), battery);
	else
		find_battery(b);
	if (path && *path) {
		snprintf(b->hist, sizeof(b->hist), "%.500s.hist", path);
		snprintf(b->procs, sizeof(b->procs), "%.500s.procs", path);
		snprintf(b->raw, sizeof(b->raw), "%.500s.raw", path);
	}
	b->clk_tck = sysconf(_SC_CLK_TCK);
	if (b->clk_tck <= 0)
		b->clk_tck = 100;
	b->cap = -1;
	if (b->bat[0])
		read_full(b);
	hist_load(b);
	procs_load(b);
	/* full on the charger since the last record off it */
	for (i = b->n - 1; i >= 0 && (b->recs[i].flags & BATTLOG_F_ONLINE); i--)
		if (b->recs[i].flags & BATTLOG_F_FULL)
			b->full_unplugged = true;
	trim(b, now_s);
	if (b->hist[0] && access(b->hist, F_OK))
		hist_rewrite(b);	/* the header */
	LOGI(TAG, "battery %s, %d records%s%s", b->bat[0] ? b->bat : "none", b->n,
	     b->hist[0] ? " in " : "", b->hist);
	return b;
}

void battlog_close(struct battlog *b, const struct battlog_now *now)
{
	if (!b)
		return;
	if (b->started && now)
		close_interval(b, now->boot_ms);
	procs_save(b);
	free(b->recs);
	free(b->prev);
	free(b->cur);
	free(b);
}

bool battlog_tick(struct battlog *b, const struct battlog_now *in)
{
	uint8_t flags = (in->online ? BATTLOG_F_ONLINE : 0) | (in->online && in->full ? BATTLOG_F_FULL : 0);
	int cap, ma, mv, mw, before = b->n;
	char game[BATTLOG_KEY];

	if (!b->bat[0] || !read_battery(b, &cap, &ma, &mv, &mw))
		return false;
	raw_append(b, in, cap, ma, mv, flags);
	if (!b->started) {
		b->started = true;
		b->mv = mv;
		start(b, in, cap, flags);
	} else {
		uint64_t dmono = in->mono_ms > b->mono_ms ? in->mono_ms - b->mono_ms : 0;
		int64_t gap = (int64_t)(in->boot_ms - b->boot_ms) - (int64_t)dmono;
		int64_t dreal = (int64_t)(in->real_ms - b->real_ms);

		if (gap < GAP_MS && !in->clock_set && dreal - (int64_t)dmono > REAL_GAP_MS)
			gap = dreal - (int64_t)dmono;
		if (gap >= GAP_MS) {
			close_interval(b, in->boot_ms);
			b->cursor_ms += (uint64_t)gap;
			level_record(b, BATTLOG_SLEEP, (uint32_t)(b->cursor_ms / 1000),
				     (uint32_t)((gap + 500) / 1000), b->cap, cap, flags, in->boot_ms);
			open_interval(b, in, flags);
		} else {
			b->q_uah += (double)ma * (double)dmono / 3600;	/* mA * ms = uA * s */
			b->awake_ms += dmono;
			b->cursor_ms += dmono;
		}
		if (in->clock_set) {
			uint64_t last = b->n ? (uint64_t)b->recs[b->n - 1].t * 1000 : 0;

			b->cursor_ms = in->real_ms > last ? in->real_ms : last;
		}
	}
	b->mono_ms = in->mono_ms;
	b->boot_ms = in->boot_ms;
	b->real_ms = in->real_ms;
	b->cap = cap;
	b->ma = ma;
	b->mv = mv;
	b->mw = mw;
	b->live[b->live_head] = (struct battlog_sample){ in->mono_ms, (int16_t)ma };
	b->live_head = (b->live_head + 1) % BATTLOG_LIVE;
	if (b->live_n < BATTLOG_LIVE)
		b->live_n++;

	copy_str(game, sizeof(game), in->state == BATTLOG_GAME && in->game ? in->game : "");
	if (b->awake_ms >= BATTLOG_REC_S * 1000ULL || in->state != b->state || strcmp(game, b->game) ||
	    flags != b->flags) {
		close_interval(b, in->boot_ms);
		open_interval(b, in, flags);
	}
	return b->n != before;
}

bool battlog_battery(const struct battlog *b)
{
	return b->bat[0] != '\0';
}

bool battlog_last(const struct battlog *b, int *mv, int *ma)
{
	if (!b->started)
		return false;
	*mv = b->mv > 0 ? b->mv : 0;
	*ma = b->ma;
	return true;
}

const struct battlog_rec *battlog_records(const struct battlog *b, int *n)
{
	*n = b->n;
	return b->recs;
}

/* ---- the summary ------------------------------------------------------------------ */

/* The open interval as a record */
static struct battlog_rec open_rec(const struct battlog *b)
{
	struct battlog_rec r;

	memset(&r, 0, sizeof(r));
	r.t = (uint32_t)(b->cursor_ms / 1000);
	r.dur_s = (uint32_t)(b->awake_ms / 1000);
	r.uah = (int32_t)b->q_uah;
	r.cap = b->cap >= 0 ? (uint8_t)b->cap : 255;
	r.state = (uint8_t)b->state;
	r.flags = b->flags;
	memcpy(r.game, b->game, sizeof(r.game));
	return r;
}

/* The first record of the window: after the last full charge followed by
 * time off the charger, else the oldest */
static int window_start(const struct battlog *b, bool *since_full)
{
	bool off = b->started && !(b->flags & BATTLOG_F_ONLINE);
	int i;

	for (i = b->n - 1; i >= 0; i--) {
		if ((b->recs[i].flags & BATTLOG_F_FULL) && off) {
			*since_full = true;
			return i + 1;
		}
		if (!(b->recs[i].flags & BATTLOG_F_ONLINE))
			off = true;
	}
	*since_full = false;
	return 0;
}

static void add_use(struct battlog_info *out, const struct battlog_rec *r)
{
	int i;

	for (i = 0; i < out->nuses; i++)
		if (out->uses[i].state == r->state && !strcmp(out->uses[i].game, r->game))
			break;
	if (i == out->nuses) {
		if (out->nuses == BATTLOG_USES)
			return;
		memset(&out->uses[i], 0, sizeof(out->uses[i]));
		out->uses[i].state = r->state;
		memcpy(out->uses[i].game, r->game, sizeof(r->game));
		out->nuses++;
	}
	out->uses[i].dur_s += r->dur_s;
	if (r->uah < 0)
		out->uses[i].uah += (uint32_t)-r->uah;
}

static int use_order(const void *a, const void *b)
{
	const struct battlog_use *x = a, *y = b;

	if (x->uah != y->uah)
		return x->uah < y->uah ? 1 : -1;
	return (x->dur_s < y->dur_s) - (x->dur_s > y->dur_s);
}

static int proc_order(const void *a, const void *b)
{
	const struct battlog_proc *x = a, *y = b;

	if (x->uah != y->uah)
		return x->uah < y->uah ? 1 : -1;
	return (x->cpu_s < y->cpu_s) - (x->cpu_s > y->cpu_s);
}

/* The minutes to empty at the rate of the last RATE_S awake off the charger */
static int remain(const struct battlog *b, const struct battlog_rec *open)
{
	double out = 0, dur = 0, rate_ua = 0;
	int i, k;

	if ((b->flags & BATTLOG_F_ONLINE) || b->cap < 0 || !b->full_uah)
		return -1;
	for (i = b->n; i >= 0 && dur < RATE_S; i--) {
		const struct battlog_rec *r = i == b->n ? open : &b->recs[i];

		if (r->flags & BATTLOG_F_ONLINE)
			break;
		if (!awake(r->state))
			continue;
		out -= r->uah;
		dur += r->dur_s;
	}
	if (dur >= RATE_MIN_S && out > 0) {
		rate_ua = out * 3600 / dur;
	} else {	/* just started: the readings */
		double sum = 0;
		int n = 0;

		for (k = 0; k < b->live_n; k++) {
			const struct battlog_sample *s =
				&b->live[(b->live_head - 1 - k + BATTLOG_LIVE) % BATTLOG_LIVE];

			if (s->ms + LIVE_RATE_MS < b->mono_ms)
				break;
			sum -= s->ma;
			n++;
		}
		if (n >= 5 && sum > 0)
			rate_ua = sum * 1000 / n;
	}
	if (rate_ua <= 0)
		return -1;
	return (int)((double)b->cap * b->full_uah / 100 / rate_ua * 60 + 0.5);
}

void battlog_summary(const struct battlog *b, struct battlog_info *out)
{
	struct battlog_rec open = open_rec(b);
	struct battlog_proc all[PACC_MAX];
	int i, k, first;

	memset(out, 0, sizeof(*out));
	out->battery = b->bat[0] && b->started;
	out->capacity = b->cap;
	out->ma = b->ma;
	out->mv = b->mv;
	out->mw = b->mw;
	out->full_mah = b->full_uah / 1000;
	out->online = b->flags & BATTLOG_F_ONLINE;
	out->full = b->flags & BATTLOG_F_FULL;
	for (k = 0; k < b->live_n; k++)
		out->live[k] = b->live[(b->live_head - b->live_n + k + BATTLOG_LIVE) % BATTLOG_LIVE];
	out->nlive = b->live_n;
	out->remain_min = -1;
	if (!out->battery)
		return;

	first = window_start(b, &out->since_full);
	/* trim() keeps b->n at BATTLOG_RECS (all of them fit); the newest if not */
	k = MAX(b->n - BATTLOG_RECS, 0);
	first = MAX(first, k);
	out->from_t = first < b->n ? b->recs[first].t - b->recs[first].dur_s : open.t - open.dur_s;
	if (out->since_full && first > 0)
		out->from_t = b->recs[first - 1].t;
	out->now_t = open.t;
	out->hist_from_t = k < b->n ? b->recs[k].t - b->recs[k].dur_s : open.t - open.dur_s;
	out->window = first - k;
	for (i = k; i <= b->n; i++) {
		const struct battlog_rec *r = i == b->n ? &open : &b->recs[i];
		struct battlog_point *p = &out->points[out->npoints++];

		p->t = r->t;
		p->dur_s = r->dur_s;
		p->cap = r->cap;
		p->state = r->state;
		p->flags = r->flags;
		if (i < first || (r->flags & BATTLOG_F_ONLINE))
			continue;
		add_use(out, r);
		if (r->uah < 0)
			out->drained_uah += (uint32_t)-r->uah;
		if (awake(r->state))
			out->awake_s += r->dur_s;
		if (screen_on(r->state))
			out->screen_s += r->dur_s;
		if (r->state == BATTLOG_SLEEP)
			out->sleep_s += r->dur_s;
	}
	qsort(out->uses, (size_t)out->nuses, sizeof(out->uses[0]), use_order);
	out->remain_min = remain(b, &open);

	out->procs_from_t = b->procs_from_t;
	out->floor_ma = (int)(b->floor_on + 0.5);
	out->floor_off_ma = (int)(b->floor_off + 0.5);
	out->idle_uah = (uint32_t)((b->floor_on * b->t_on + b->floor_off * b->t_off) / 3.6 + 0.5);
	for (i = k = 0; i < b->nacc; i++) {
		const struct pacc *a = &b->acc[i];
		double est = a->a - (b->floor_on * a->b_on + b->floor_off * a->b_off) / 3.6;
		struct battlog_proc *p = &all[k];

		if (!a->ticks)
			continue;
		memset(p, 0, sizeof(*p));
		copy_str(p->name, sizeof(p->name), a->name);
		p->cpu_s = (uint32_t)(a->ticks / (unsigned long long)b->clk_tck);
		p->uah = est > 0 ? (uint32_t)(est + 0.5) : 0;
		k++;
	}
	qsort(all, (size_t)k, sizeof(all[0]), proc_order);
	out->nprocs = MIN(k, BATTLOG_PROCS);
	memcpy(out->procs, all, (size_t)out->nprocs * sizeof(all[0]));
}
