/* Files of the file manager (files.h) */
#include "files.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/util.h"

#define COPY_CHUNK (256 * 1024)
#define SAVE_SUFFIX ".bare_app-new"

/* ---- paths ---------------------------------------------------------------- */

bool files_join(char *buf, size_t size, const char *dir, const char *name)
{
	size_t d = strlen(dir);
	int n = snprintf(buf, size, "%s%s%s", dir, d && dir[d - 1] == '/' ? "" : "/", name);

	return n >= 0 && (size_t)n < size;
}

void files_parent(char *buf, size_t size, const char *path)
{
	const char *slash = strrchr(path, '/');
	size_t n = slash ? (size_t)(slash - path) : 0;

	if (n == 0) {
		snprintf(buf, size, "/");
		return;
	}
	snprintf(buf, size, "%.*s", (int)n, path);
}

const char *files_base(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash && slash[1] ? slash + 1 : path;
}

bool files_inside(const char *path, const char *dir)
{
	size_t n = strlen(dir);

	while (n > 1 && dir[n - 1] == '/')
		n--;
	return !strncmp(path, dir, n) && (path[n] == '\0' || path[n] == '/' || (n == 1 && dir[0] == '/'));
}

/* A name of one part: not empty, no '/', not . or .. */
static bool name_ok(const char *name)
{
	return name[0] && !strchr(name, '/') && strcmp(name, ".") && strcmp(name, "..");
}

/* ---- reading -------------------------------------------------------------- */

static int by_kind_and_name(const void *a, const void *b)
{
	const struct file_entry *x = a, *y = b;
	int c;

	if (x->dir != y->dir)
		return x->dir ? -1 : 1;
	c = strcasecmp(x->name, y->name);
	return c ? c : strcmp(x->name, y->name);
}

int files_list(const char *dir, struct file_entry **out)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	struct file_entry *list = NULL;
	int n = 0, cap = 0;

	*out = NULL;
	if (!d)
		return -errno;
	while ((de = readdir(d))) {
		char path[PATH_MAX];
		struct stat st;
		struct file_entry *e;

		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		if (n == cap) {
			struct file_entry *more = realloc(list, (size_t)(cap ? cap * 2 : 64) * sizeof(*list));

			if (!more) {
				free(list);
				closedir(d);
				return -ENOMEM;
			}
			list = more;
			cap = cap ? cap * 2 : 64;
		}
		e = &list[n];
		memset(e, 0, sizeof(*e));
		snprintf(e->name, sizeof(e->name), "%s", de->d_name);
		if (files_join(path, sizeof(path), dir, de->d_name) && lstat(path, &st) == 0) {
			e->link = S_ISLNK(st.st_mode);
			if (e->link)	/* what it points to, if it is there */
				stat(path, &st);
			e->dir = S_ISDIR(st.st_mode);
			e->size = (uint64_t)st.st_size;
			e->mtime = st.st_mtime;
			e->mode = st.st_mode;
		}
		n++;
	}
	closedir(d);
	if (n)
		qsort(list, (size_t)n, sizeof(*list), by_kind_and_name);
	*out = list;
	return n;
}

int files_read_text(const char *path, size_t max, char **text, size_t *len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	struct stat st;
	char *buf;
	size_t got = 0;

	*text = NULL;
	*len = 0;
	if (fd < 0)
		return -errno;
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
		int err = S_ISDIR(st.st_mode) ? EISDIR : errno ? errno : EINVAL;

		close(fd);
		return -err;
	}
	if ((uint64_t)st.st_size > max) {
		close(fd);
		return -EFBIG;
	}
	buf = malloc((size_t)st.st_size + 1);
	if (!buf) {
		close(fd);
		return -ENOMEM;
	}
	for (;;) {
		ssize_t r = read(fd, buf + got, (size_t)st.st_size + 1 - got);

		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0) {
			int err = errno;

			free(buf);
			close(fd);
			return -err;
		}
		if (r == 0 || got + (size_t)r > (size_t)st.st_size) {
			got += (size_t)r;
			break;
		}
		got += (size_t)r;
	}
	close(fd);
	if (got > (size_t)st.st_size) {	/* it grew while read */
		free(buf);
		return -EFBIG;
	}
	if (memchr(buf, '\0', got)) {
		free(buf);
		return -EILSEQ;
	}
	buf[got] = '\0';
	*text = buf;
	*len = got;
	return 0;
}

/* ---- jobs ----------------------------------------------------------------- */

struct files_job *files_job_new(enum files_op op, int n, const char *text, size_t len)
{
	size_t size = sizeof(struct files_job) + (size_t)n * PATH_MAX + (text ? len + 1 : 0);
	struct files_job *j = calloc(1, size);

	if (!j)
		return NULL;
	j->size = size;
	j->op = op;
	j->n = n;
	if (text) {
		j->text = (char *)(j->src + n);
		memcpy(j->text, text, len);
		j->text[len] = '\0';
		j->len = len;
	}
	return j;
}

struct files_job *files_job_dup(const struct files_job *j)
{
	struct files_job *c = malloc(j->size);

	if (!c)
		return NULL;
	memcpy(c, j, j->size);
	if (j->text)
		c->text = (char *)c + (j->text - (const char *)j);
	return c;
}

struct run {
	const struct files_job *j;
	files_progress_cb cb;
	void *ud;
	const volatile bool *cancel;
	struct files_progress p;
	uint64_t last_ms;
	char *buf;
};

static void report(struct run *r, bool now)
{
	uint64_t t = now_ms();

	if (now || t - r->last_ms >= FILES_PROGRESS_MS) {
		r->last_ms = t;
		r->cb(&r->p, r->ud);
	}
}

static void working_on(struct run *r, const char *path)
{
	snprintf(r->p.current, sizeof(r->p.current), "%s", files_base(path));
	report(r, false);
}

static int fail(struct run *r, int err, const char *path)
{
	if (!r->p.err) {
		r->p.err = err;
		snprintf(r->p.failed, sizeof(r->p.failed), "%s", files_base(path));
	}
	return -err;
}

static bool cancelled(const struct run *r)
{
	return r->cancel && *r->cancel;
}

/* What a job will go through: files (and, deleting, directories) and bytes */
static void count(struct run *r, const char *path, bool dirs_too)
{
	struct stat st;
	DIR *d;
	struct dirent *de;

	if (lstat(path, &st) < 0)
		return;
	if (!S_ISDIR(st.st_mode)) {
		r->p.files_total++;
		if (S_ISREG(st.st_mode))
			r->p.bytes_total += (uint64_t)st.st_size;
		return;
	}
	if (dirs_too)
		r->p.files_total++;
	d = opendir(path);
	while (d && (de = readdir(d)) && !cancelled(r)) {
		char sub[PATH_MAX];

		if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..") &&
		    files_join(sub, sizeof(sub), path, de->d_name))
			count(r, sub, dirs_too);
	}
	if (d)
		closedir(d);
}

static int write_all(int fd, const char *p, size_t n)
{
	while (n) {
		ssize_t w = write(fd, p, n);

		if (w < 0 && errno == EINTR)
			continue;
		if (w < 0)
			return -errno;
		p += w;
		n -= (size_t)w;
	}
	return 0;
}

static int copy_file(struct run *r, const char *src, const char *dst, const struct stat *st)
{
	int in, out, err = 0;
	struct timespec times[2];

	in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0)
		return fail(r, errno, src);
	out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, (st->st_mode & 07777) | 0200);
	if (out < 0) {
		err = errno;
		close(in);
		return fail(r, err, dst);
	}
	for (;;) {
		ssize_t n = read(in, r->buf, COPY_CHUNK);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			err = fail(r, errno, src);
			break;
		}
		if (n == 0)
			break;
		if ((err = write_all(out, r->buf, (size_t)n)) < 0) {
			err = fail(r, -err, dst);
			break;
		}
		r->p.bytes_done += (uint64_t)n;
		report(r, false);
		if (cancelled(r)) {
			err = -ECANCELED;
			break;
		}
	}
	close(in);
	if (!err) {
		fchmod(out, st->st_mode & 07777);
		times[0] = st->st_atim;
		times[1] = st->st_mtim;
		futimens(out, times);	/* not every file system keeps them */
	}
	if (close(out) < 0 && !err)
		err = fail(r, errno, dst);
	if (err)
		unlink(dst);	/* no half file left */
	return err;
}

static int delete_tree(struct run *r, const char *path);

static int copy_tree(struct run *r, const char *src, const char *dst)
{
	struct stat st, there;
	bool exists = lstat(dst, &there) == 0;
	int err = 0;

	if (cancelled(r))
		return -ECANCELED;
	working_on(r, src);
	if (lstat(src, &st) < 0)
		return fail(r, errno, src);
	/* overwriting: what is there of another kind goes first */
	if (exists && (S_ISDIR(st.st_mode) != S_ISDIR(there.st_mode) || S_ISLNK(there.st_mode))) {
		if ((err = delete_tree(r, dst)) < 0)
			return err;
		exists = false;
	}
	if (S_ISDIR(st.st_mode)) {
		DIR *d;
		struct dirent *de;

		if (!exists && mkdir(dst, (st.st_mode & 07777) | 0700) < 0)
			return fail(r, errno, dst);
		d = opendir(src);
		if (!d)
			return fail(r, errno, src);
		while (!err && (de = readdir(d))) {
			char s[PATH_MAX], t[PATH_MAX];

			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
				continue;
			if (!files_join(s, sizeof(s), src, de->d_name) ||
			    !files_join(t, sizeof(t), dst, de->d_name))
				err = fail(r, ENAMETOOLONG, de->d_name);
			else
				err = copy_tree(r, s, t);
		}
		closedir(d);
		if (!err)
			chmod(dst, st.st_mode & 07777);
		return err;
	}
	if (S_ISLNK(st.st_mode)) {
		char target[PATH_MAX];
		ssize_t n = readlink(src, target, sizeof(target) - 1);

		if (n < 0)
			return fail(r, errno, src);
		target[n] = '\0';
		if (symlink(target, dst) < 0)
			return fail(r, errno, dst);
	} else if (S_ISREG(st.st_mode)) {
		if ((err = copy_file(r, src, dst, &st)) < 0)
			return err;
	}
	/* devices, pipes, sockets: not copied */
	r->p.files_done++;
	report(r, false);
	return 0;
}

static int delete_tree(struct run *r, const char *path)
{
	struct stat st;
	int err = 0;

	if (cancelled(r))
		return -ECANCELED;
	if (lstat(path, &st) < 0)
		return errno == ENOENT ? 0 : fail(r, errno, path);
	working_on(r, path);
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(path);
		struct dirent *de;

		if (!d)
			return fail(r, errno, path);
		while (!err && (de = readdir(d))) {
			char sub[PATH_MAX];

			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
				continue;
			if (!files_join(sub, sizeof(sub), path, de->d_name))
				err = fail(r, ENAMETOOLONG, de->d_name);
			else
				err = delete_tree(r, sub);
		}
		closedir(d);
		if (err)
			return err;
		if (rmdir(path) < 0)
			return fail(r, errno, path);
	} else if (unlink(path) < 0) {
		return fail(r, errno, path);
	}
	r->p.files_done++;
	report(r, false);
	return 0;
}

/* Where source i goes (COPY, MOVE), checked: not onto or into itself, not
 * over something unless overwrite */
static int target_of(struct run *r, const char *src, char *dst, size_t size)
{
	struct stat st;

	if (!files_join(dst, size, r->j->dir, files_base(src)))
		return fail(r, ENAMETOOLONG, src);
	if (!strcmp(src, dst) || files_inside(r->j->dir, src))
		return fail(r, EINVAL, src);
	if (!r->j->overwrite && lstat(dst, &st) == 0)
		return fail(r, EEXIST, dst);
	return 0;
}

static int copy_or_move(struct run *r, bool move)
{
	int err = 0;

	for (int i = 0; i < r->j->n && !err; i++)
		count(r, r->j->src[i], false);
	report(r, true);
	for (int i = 0; i < r->j->n && !err; i++) {
		const char *src = r->j->src[i];
		char dst[PATH_MAX];
		struct stat st;

		if (cancelled(r))
			return -ECANCELED;
		if ((err = target_of(r, src, dst, sizeof(dst))) < 0)
			break;
		/* moving: the whole tree renamed at once; over what is there (a
		 * directory joined), or onto another file system, copied and
		 * deleted */
		if (move && lstat(dst, &st) < 0) {
			struct run part = { .cancel = r->cancel };

			working_on(r, src);
			if (rename(src, dst) == 0) {
				count(&part, dst, false);
				r->p.files_done += part.p.files_total;
				r->p.bytes_done += part.p.bytes_total;
				report(r, false);
				continue;
			}
			if (errno != EXDEV) {
				err = fail(r, errno, src);
				break;
			}
		}
		if ((err = copy_tree(r, src, dst)) < 0)
			break;
		if (move) {
			/* what the copy counted once, the deletion would count again */
			int done = r->p.files_done;

			err = delete_tree(r, src);
			r->p.files_done = done;
		}
	}
	return err;
}

static int save(struct run *r)
{
	const struct files_job *j = r->j;
	char tmp[PATH_MAX];
	struct stat st, lst;
	bool exists = stat(j->dir, &st) == 0;
	int fd, err;

	r->p.bytes_total = j->len;
	r->p.files_total = 1;
	working_on(r, j->dir);
	/* a link is written through (the link stays); else a new file renamed
	 * over the old one: never half a file */
	if (lstat(j->dir, &lst) == 0 && S_ISLNK(lst.st_mode)) {
		fd = open(j->dir, O_WRONLY | O_TRUNC | O_CLOEXEC);
		if (fd < 0)
			return fail(r, errno, j->dir);
		err = write_all(fd, j->text, j->len);
		if (close(fd) < 0 && !err)
			err = -errno;
		return err ? fail(r, -err, j->dir) : 0;
	}
	if (snprintf(tmp, sizeof(tmp), "%s" SAVE_SUFFIX, j->dir) >= (int)sizeof(tmp))
		return fail(r, ENAMETOOLONG, j->dir);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, exists ? st.st_mode & 07777 : 0644);
	if (fd < 0)
		return fail(r, errno, j->dir);
	err = write_all(fd, j->text, j->len);
	if (!err && fsync(fd) < 0)
		err = -errno;
	if (exists)
		fchmod(fd, st.st_mode & 07777);
	if (close(fd) < 0 && !err)
		err = -errno;
	if (!err && rename(tmp, j->dir) < 0)
		err = -errno;
	if (err) {
		unlink(tmp);
		return fail(r, -err, j->dir);
	}
	r->p.bytes_done = j->len;
	r->p.files_done = 1;
	return 0;
}

static int run_job(struct run *r)
{
	const struct files_job *j = r->j;
	char path[PATH_MAX];
	int err = 0, fd;
	struct stat st;

	switch (j->op) {
	case FILES_COPY:
		return copy_or_move(r, false);
	case FILES_MOVE:
		return copy_or_move(r, true);
	case FILES_DELETE:
		for (int i = 0; i < j->n; i++)
			count(r, j->src[i], true);
		report(r, true);
		for (int i = 0; i < j->n && !err; i++)
			err = delete_tree(r, j->src[i]);
		return err;
	case FILES_MKDIR:
	case FILES_MKFILE:
		if (!name_ok(j->name))
			return fail(r, EINVAL, j->name);
		if (!files_join(path, sizeof(path), j->dir, j->name))
			return fail(r, ENAMETOOLONG, j->name);
		working_on(r, path);
		if (j->op == FILES_MKDIR)
			return mkdir(path, 0755) < 0 ? fail(r, errno, path) : 0;
		fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
		if (fd < 0)
			return fail(r, errno, path);
		close(fd);
		return 0;
	case FILES_RENAME: {
		char dir[PATH_MAX];

		if (j->n < 1 || !name_ok(j->name))
			return fail(r, EINVAL, j->name);
		files_parent(dir, sizeof(dir), j->src[0]);
		if (!files_join(path, sizeof(path), dir, j->name))
			return fail(r, ENAMETOOLONG, j->name);
		working_on(r, j->src[0]);
		/* not over another file; the same one under other letters on a
		 * file system without case (FAT, exFAT) is fine */
		if (lstat(path, &st) == 0) {
			struct stat old;

			if (lstat(j->src[0], &old) < 0 || old.st_ino != st.st_ino || old.st_dev != st.st_dev)
				return fail(r, EEXIST, path);
		}
		return rename(j->src[0], path) < 0 ? fail(r, errno, j->src[0]) : 0;
	}
	case FILES_SAVE:
		return save(r);
	}
	return fail(r, EINVAL, "");
}

void files_run(const struct files_job *j, files_progress_cb cb, void *ud, const volatile bool *cancel)
{
	struct run r = { .j = j, .cb = cb, .ud = ud, .cancel = cancel };
	int err;

	r.p.state = FILES_RUNNING;
	r.p.op = j->op;
	r.buf = malloc(COPY_CHUNK);
	if (!r.buf) {
		r.p.state = FILES_FAILED;
		r.p.err = ENOMEM;
		cb(&r.p, ud);
		return;
	}
	report(&r, true);
	err = run_job(&r);
	free(r.buf);
	r.p.state = err == -ECANCELED ? FILES_CANCELLED : err ? FILES_FAILED : FILES_DONE;
	r.p.current[0] = '\0';
	report(&r, true);
}
