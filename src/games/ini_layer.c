/* A recipe's layer over a game's ini (ini_layer.h) */
#include "ini_layer.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/log.h"
#include "ini.h"

#define TAG "layer"
#define LAYER_MAX (64 * 1024)	/* a layer larger than this is no layer of changes */
#define LINE_MAX_LEN 1000	/* both readers read lines of 1023 bytes at most */
#define SECTION_MAX 63		/* ini.c keeps 63 bytes of a section's name */

struct entry {
	char *section, *key, *value;
};

struct doc {
	struct entry *e;
	size_t n, cap;
	bool nomem;
};

static void doc_free(struct doc *d)
{
	for (size_t i = 0; i < d->n; i++) {
		free(d->e[i].section);
		free(d->e[i].key);
		free(d->e[i].value);
	}
	free(d->e);
	memset(d, 0, sizeof(*d));
}

static bool doc_add(struct doc *d, const char *section, const char *key, const char *value)
{
	struct entry *e;

	if (d->n == d->cap) {
		size_t cap = d->cap ? d->cap * 2 : 64;
		struct entry *grown = realloc(d->e, cap * sizeof(*grown));

		if (!grown) {
			d->nomem = true;
			return false;
		}
		d->e = grown;
		d->cap = cap;
	}
	e = &d->e[d->n];
	e->section = strdup(section);
	e->key = strdup(key);
	e->value = strdup(value);
	if (!e->section || !e->key || !e->value) {
		free(e->section);
		free(e->key);
		free(e->value);
		d->nomem = true;
		return false;
	}
	d->n++;
	return true;
}

static bool collect(const char *section, const char *key, const char *value, void *ud)
{
	return doc_add(ud, section, key, value);
}

/* Entry i out of d (the order of the others kept) */
static void doc_drop(struct doc *d, size_t i)
{
	free(d->e[i].section);
	free(d->e[i].key);
	free(d->e[i].value);
	memmove(&d->e[i], &d->e[i + 1], (d->n - i - 1) * sizeof(d->e[0]));
	d->n--;
}

static bool same(const struct entry *e, const char *section, const char *key)
{
	return !strcasecmp(e->section, section) && !strcasecmp(e->key, key);
}

static bool is_list(const char *section, const char *key)
{
	static const char *const lists[] = { INI_LAYER_LISTS };

	if (*section)
		return false;
	for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i++)
		if (!strcasecmp(key, lists[i]))
			return true;
	return false;
}

/* The layer's entries over base's (ini_layer.h); false: no memory */
static bool merge(struct doc *base, const struct doc *layer)
{
	/* the lists the layer has begun: their lines in base are gone */
	bool *begun = calloc(layer->n ? layer->n : 1, sizeof(*begun));

	if (!begun)
		return false;
	for (size_t l = 0; l < layer->n; l++) {
		const struct entry *le = &layer->e[l];
		bool list = is_list(le->section, le->key), first = true;
		size_t i;

		if (list) {
			for (size_t k = 0; k < l; k++)
				if (begun[k] && same(&layer->e[k], le->section, le->key))
					first = false;
			if (first) {
				begun[l] = true;
				for (i = base->n; i-- > 0;)
					if (same(&base->e[i], le->section, le->key))
						doc_drop(base, i);
			}
			if (*le->value && !doc_add(base, le->section, le->key, le->value))
				break;
			continue;
		}
		/* one value: the first line of it takes the layer's, the others go */
		for (i = base->n, first = true; i-- > 0;)
			if (same(&base->e[i], le->section, le->key)) {
				bool keep = false;

				if (*le->value) {
					size_t j;

					for (j = 0; j < i && !same(&base->e[j], le->section, le->key); j++)
						;
					keep = j == i;	/* the first of them */
				}
				if (keep) {
					char *v = strdup(le->value);

					if (!v) {
						base->nomem = true;
						break;
					}
					free(base->e[i].value);
					base->e[i].value = v;
					first = false;
				} else {
					doc_drop(base, i);
				}
			}
		if (base->nomem)
			break;
		if (first && *le->value && !doc_add(base, le->section, le->key, le->value))
			break;
	}
	free(begun);
	return !base->nomem;
}

/*
 * The entries before any section, then the sections in the order they
 * first come, the entries of each in theirs: every value through cb, and
 * into f if f (as "key = value" under "[section]")
 */
static bool doc_each(const struct doc *d, FILE *f,
		     bool (*cb)(const char *section, const char *key, const char *value, void *ud), void *ud)
{
	bool *done = calloc(d->n ? d->n : 1, sizeof(*done)), go = true;
	size_t i, k;

	if (!done)
		return false;
	for (k = 0; k < d->n && go; k++)
		if (!*d->e[k].section) {
			done[k] = true;
			if (f)
				fprintf(f, "%s = %s\n", d->e[k].key, d->e[k].value);
			if (cb)
				go = cb("", d->e[k].key, d->e[k].value, ud);
		}
	for (i = 0; i < d->n && go; i++) {
		const char *section = d->e[i].section;

		if (done[i])
			continue;
		if (f)
			fprintf(f, "\n[%s]\n", section);
		for (k = i; k < d->n && go; k++)
			if (!done[k] && !strcasecmp(d->e[k].section, section)) {
				done[k] = true;
				if (f)
					fprintf(f, "%s = %s\n", d->e[k].key, d->e[k].value);
				if (cb)
					go = cb(section, d->e[k].key, d->e[k].value, ud);
			}
	}
	free(done);
	return true;
}

int ini_layer_mkdirs(const char *path)
{
	char dir[PATH_MAX], *p;

	if (snprintf(dir, sizeof(dir), "%s", path) >= (int)sizeof(dir)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	p = strrchr(dir, '/');
	if (!p || p == dir)
		return 0;
	*p = '\0';
	for (p = dir + 1; ; p++) {
		if (*p == '/' || !*p) {
			char c = *p;

			*p = '\0';
			if (mkdir(dir, 0755) < 0 && errno != EEXIST)
				return -1;
			*p = c;
			if (!c)
				break;
		}
	}
	return 0;
}

/* d into path (a temporary first, then renamed over it) */
static int write_doc(const char *path, const struct doc *d, const char *base, const char *layer)
{
	char tmp[PATH_MAX + 32];
	FILE *f;
	int bad;

	if (ini_layer_mkdirs(path) < 0)
		return -1;
	snprintf(tmp, sizeof(tmp), "%s.tmp%d", path, (int)getpid());
	f = fopen(tmp, "w");
	if (!f)
		return -1;
	fprintf(f, "; merged by bare_app from %s + %s\n", base, layer);
	doc_each(d, f, NULL, NULL);
	bad = ferror(f);
	if (fclose(f) != 0 || bad || rename(tmp, path) < 0) {
		int e = errno ? errno : EIO;

		unlink(tmp);
		errno = e;
		return -1;
	}
	return 0;
}

/* One line of a layer: "" if the readers take it, else why not */
static const char *check_line(char *line)
{
	char *s, *e, *c;

	for (c = line; *c; c++) {
		unsigned char u = (unsigned char)*c;

		if ((u < 0x20 && u != '\t' && u != '\r') || u == 0x7f)
			return "not text";
	}
	/* comments: from ";" or "#" at the start or after a blank (bare_app_wine) */
	for (c = line; *c; c++)
		if ((*c == ';' || *c == '#') && (c == line || isspace((unsigned char)c[-1]))) {
			*c = '\0';
			break;
		}
	for (s = line; isspace((unsigned char)*s); s++)
		;
	for (e = s + strlen(s); e > s && isspace((unsigned char)e[-1]); e--)
		;
	*e = '\0';
	if (!*s)
		return "";
	if (*s == '[') {
		char *close = strchr(s, ']');

		if (!close || close[1])
			return "a section without \"]\"";
		for (s++; isspace((unsigned char)*s); s++)
			;
		for (e = close; e > s && isspace((unsigned char)e[-1]); e--)
			;
		return e == s || e - s > SECTION_MAX ? "a section's name" : "";
	}
	e = strchr(s, '=');
	if (!e)
		return "not \"key = value\"";
	while (e > s && isspace((unsigned char)e[-1]))
		e--;
	return e == s ? "no key" : "";
}

bool ini_layer_check(const char *path, char *err, size_t err_size)
{
	FILE *f = fopen(path, "rb");
	char *buf, line[LINE_MAX_LEN + 1];
	const char *why = "";
	size_t len, start, n, lineno = 0;

	if (err && err_size)
		err[0] = '\0';
	if (!f) {
		if (err && err_size)
			snprintf(err, err_size, "%s", strerror(errno));
		return false;
	}
	buf = malloc(LAYER_MAX + 1);
	len = buf ? fread(buf, 1, LAYER_MAX + 1, f) : 0;
	fclose(f);
	if (!buf || len > LAYER_MAX) {
		if (err && err_size)
			snprintf(err, err_size, buf ? "larger than %d bytes" : "no memory", LAYER_MAX);
		free(buf);
		return false;
	}
	for (start = 0; start < len && !*why; start += n + 1) {
		lineno++;
		for (n = 0; start + n < len && buf[start + n] != '\n'; n++)
			;
		if (n > LINE_MAX_LEN) {
			why = "too long";
			break;
		}
		memcpy(line, buf + start, n);
		line[n] = '\0';
		if (memchr(buf + start, '\0', n))
			why = "not text";
		else
			why = check_line(line);
	}
	free(buf);
	if (*why && err && err_size)
		snprintf(err, err_size, "line %zu: %s", lineno, why);
	return !*why;
}

/*
 * base's lines all fit the readers' buffer (1023 bytes: a longer one is read
 * as pieces, and its value written whole into the merged file would be read
 * so too); false: why (the line), and the layer is not used
 */
static bool base_fits(const char *base, char *why, size_t why_size)
{
	FILE *f = fopen(base, "rb");
	size_t n = 0, lineno = 1;
	int c;

	if (!f)
		return true;	/* ini_read() says so */
	while ((c = getc(f)) != EOF) {
		if (c == '\n') {
			n = 0;
			lineno++;
		} else if (++n > LINE_MAX_LEN) {
			snprintf(why, why_size, "%s line %zu: longer than %d bytes", base, lineno, LINE_MAX_LEN);
			fclose(f);
			return false;
		}
	}
	fclose(f);
	return true;
}

static bool nothing(const char *section, const char *key, const char *value, void *ud)
{
	(void)section;
	(void)key;
	(void)value;
	(void)ud;
	return true;
}

int ini_layer_read(const char *base, const char *layer, const char *out,
		   bool (*cb)(const char *section, const char *key, const char *value, void *ud), void *ud,
		   enum ini_layer_state *state, char *err, size_t err_size)
{
	struct doc b = { 0 }, l = { 0 };
	enum ini_layer_state st = INI_LAYER_NONE;
	struct stat sb;
	char why[160] = "";
	int rc;

	if (!cb)
		cb = nothing;
	if (err && err_size)
		err[0] = '\0';
	if (layer && stat(layer, &sb) == 0) {
		st = INI_LAYER_BROKEN;
		if (!S_ISREG(sb.st_mode))
			snprintf(why, sizeof(why), "not a file");
		else if (!base_fits(base, why, sizeof(why)))
			;	/* said below, base as it is */
		else if (ini_layer_check(layer, why, sizeof(why))) {
			if (ini_read(base, collect, &b) < 0) {
				int e = errno;

				doc_free(&b);
				if (out)
					unlink(out);
				if (state)
					*state = INI_LAYER_NONE;
				errno = e;
				return -1;
			}
			if (ini_read(layer, collect, &l) < 0)
				snprintf(why, sizeof(why), "%s", strerror(errno));
			else if (b.nomem || l.nomem || !merge(&b, &l))
				snprintf(why, sizeof(why), "no memory");
			else if (out && write_doc(out, &b, base, layer) < 0)
				snprintf(why, sizeof(why), "%s: %s", out, strerror(errno));
			else
				st = INI_LAYER_APPLIED;
		}
		if (st == INI_LAYER_BROKEN)
			LOGW(TAG, "%s: %s (not used: %s as it is)", layer, why, base);
	}
	if (err && err_size)
		snprintf(err, err_size, "%s", st == INI_LAYER_BROKEN ? why : "");
	if (state)
		*state = st;
	if (st != INI_LAYER_APPLIED) {
		doc_free(&b);
		doc_free(&l);
		if (out && unlink(out) < 0 && errno != ENOENT)
			LOGW(TAG, "%s: %s", out, strerror(errno));
		return ini_read(base, cb, ud);
	}
	doc_free(&l);
	if (out) {
		/* what bare_app_wine reads, read the same way */
		doc_free(&b);
		rc = ini_read(out, cb, ud);
		return rc;
	}
	doc_each(&b, NULL, cb, ud);
	doc_free(&b);
	return 0;
}
