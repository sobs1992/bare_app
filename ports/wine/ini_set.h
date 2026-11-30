/*
 * "ini_set = FILE KEY=VALUE ..." of wine.ini: lines of a text file of the
 * game (its own settings, Pirates of the Caribbean's engine.ini) as the
 * recipe wants them. bare_app_wine makes the file anew in the game's tree
 * (make_tree()) on every start from the game's copy on the card, which stays
 * as it is: the settings come with wine.ini, the one file the recipe
 * replaces whole, so its display mode and the game's never disagree.
 *
 * Only the parsing and the edit, no I/O: tests/test_wine.c takes them too.
 */
#ifndef BARE_APP_WINE_INI_SET_H
#define BARE_APP_WINE_INI_SET_H

#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define INI_SET_MAX 16

struct ini_set_edit {
	char key[64];
	char value[128];
	bool done;		/* a line of the file had it */
};

/*
 * SPEC ("engine.ini screen_x=854 screen_y=480": the file, relative to the
 * game's directory, "/" or "\" between its parts, then KEY=VALUE pairs,
 * blank or comma separated, neither with blanks in it) into FILE and E.
 * The number of edits, -1 for a spec without a file, a pair without "=" or
 * a key, too many or too long ones.
 */
static inline int ini_set_parse(const char *spec, char *file, size_t file_size, struct ini_set_edit *e, int max)
{
	const char *p = spec;
	int n = 0;
	size_t len;

	while (*p == ' ' || *p == '\t')
		p++;
	len = strcspn(p, " \t,");
	if (!len || len >= file_size)
		return -1;
	memcpy(file, p, len);
	file[len] = '\0';
	for (char *c = file; *c; c++)
		if (*c == '\\')
			*c = '/';
	if (strchr(file, '=') || file[0] == '/' || strstr(file, ".."))
		return -1;	/* a pair, or a path out of the game's directory */
	p += len;
	for (;;) {
		const char *eq;

		p += strspn(p, " \t,");
		if (!*p)
			break;
		len = strcspn(p, " \t,");
		eq = memchr(p, '=', len);
		if (!eq || eq == p || n == max || (size_t)(eq - p) >= sizeof(e[0].key) ||
		    len - (size_t)(eq - p) - 1 >= sizeof(e[0].value))
			return -1;
		memcpy(e[n].key, p, (size_t)(eq - p));
		e[n].key[eq - p] = '\0';
		memcpy(e[n].value, eq + 1, len - (size_t)(eq - p) - 1);
		e[n].value[len - (size_t)(eq - p) - 1] = '\0';
		e[n].done = false;
		n++;
		p += len;
	}
	return n;
}

/* LEN bytes of S to the end of *BUF (*CAP big, *USED of it taken), growing it */
static inline int ini_set_put(char **buf, size_t *cap, size_t *used, const char *s, size_t len)
{
	if (*used + len > *cap) {
		size_t c = (*used + len) * 2 + 64;
		char *b = realloc(*buf, c);

		if (!b)
			return -1;
		*buf = b;
		*cap = c;
	}
	memcpy(*buf + *used, s, len);
	*used += len;
	return 0;
}

/*
 * IN (N bytes) with E's values: on every line that sets one of the keys
 * (blanks, the key in any case, blanks, "=": not a comment line, ";key"),
 * what follows the "=" and the blanks after it, up to the line's end (its
 * "\r\n" or "\n" kept), is the edit's value. Nothing else changes, nothing
 * is added for a key no line has (its "done" stays false: the caller says
 * so). The new text in *OUT (malloc'd, *OUT_N bytes); -1 without memory.
 */
static inline int ini_set_apply(const char *in, size_t n, struct ini_set_edit *e, int count, char **out,
				size_t *out_n)
{
	size_t cap = 0, used = 0, i = 0;
	char *buf = NULL;
	int k, err = 0;

	while (i < n && !err) {
		size_t end, body, s;
		const char *nl = memchr(in + i, '\n', n - i);

		end = nl ? (size_t)(nl - in) + 1 : n;
		body = end;
		if (body > i && in[body - 1] == '\n')
			body--;
		if (body > i && in[body - 1] == '\r')
			body--;
		s = i;
		while (s < body && (in[s] == ' ' || in[s] == '\t'))
			s++;
		for (k = 0; k < count; k++) {
			size_t kl = strlen(e[k].key), v = s + kl;

			if (v > body || strncasecmp(in + s, e[k].key, kl))
				continue;
			while (v < body && (in[v] == ' ' || in[v] == '\t'))
				v++;
			if (v == body || in[v] != '=')
				continue;	/* a longer key, or no "=" */
			v++;
			while (v < body && (in[v] == ' ' || in[v] == '\t'))
				v++;
			err = ini_set_put(&buf, &cap, &used, in + i, v - i) ||
			      ini_set_put(&buf, &cap, &used, e[k].value, strlen(e[k].value)) ||
			      ini_set_put(&buf, &cap, &used, in + body, end - body);
			e[k].done = true;
			break;
		}
		if (k == count)
			err = ini_set_put(&buf, &cap, &used, in + i, end - i);
		i = end;
	}
	if (err || (!buf && !(buf = malloc(1)))) {
		free(buf);
		return -1;
	}
	*out = buf;
	*out_n = used;
	return 0;
}

#endif
