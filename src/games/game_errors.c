#include "game_errors.h"

#define _GNU_SOURCE
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>

#include "core/log.h"
#include "game_proc.h"
#include "ini.h"

#define TAG "errors"
#define RULES_MAX 64
#define PIECES_MAX 8
#define PIECE_MAX 160
#define LOG_MAX (1024 * 1024)	/* a launch log is about 300 KB at most */

#ifndef BARE_APP_SHARE_DIR
#define BARE_APP_SHARE_DIR "/usr/share/bare_app"
#endif

struct rule {
	char name[32];
	bool kernel;		/* where = kernel */
	bool crash;
	int n_match, n_require, n_exclude;
	char match[PIECES_MAX][PIECE_MAX];
	char require[PIECES_MAX][PIECE_MAX];
	char exclude[PIECES_MAX][PIECE_MAX];	/* a match line with one of these is none */
	char text[GAME_ERROR_TEXT];		/* English */
	char text_lang[GAME_ERROR_TEXT];	/* the language asked for */
};

struct rules {
	struct rule *r;
	int n;
	char lang_key[16];	/* "text.ru" */
};

const char *game_error_rules(void)
{
	return game_setting("BARE_APP_ERRORS", BARE_APP_SHARE_DIR "/errors.ini");
}

static bool rule_value(const char *section, const char *key, const char *value, void *ud)
{
	struct rules *rs = ud;
	struct rule *r;

	if (!*section)
		return true;
	if (!rs->n || strcmp(rs->r[rs->n - 1].name, section)) {
		if (rs->n == RULES_MAX) {
			LOGW(TAG, "more than %d rules: [%s] and the rest left out", RULES_MAX, section);
			return false;
		}
		r = &rs->r[rs->n++];
		memset(r, 0, sizeof(*r));
		snprintf(r->name, sizeof(r->name), "%s", section);
	}
	r = &rs->r[rs->n - 1];
	if (!strcasecmp(key, "where"))
		r->kernel = !strcasecmp(value, "kernel");
	else if (!strcasecmp(key, "crash"))
		r->crash = ini_yes(value);
	else if (!strcasecmp(key, "match") && r->n_match < PIECES_MAX)
		snprintf(r->match[r->n_match++], PIECE_MAX, "%s", value);
	else if (!strcasecmp(key, "require") && r->n_require < PIECES_MAX)
		snprintf(r->require[r->n_require++], PIECE_MAX, "%s", value);
	else if (!strcasecmp(key, "exclude") && r->n_exclude < PIECES_MAX)
		snprintf(r->exclude[r->n_exclude++], PIECE_MAX, "%s", value);
	else if (!strcasecmp(key, "text"))
		ini_copy_lines(r->text, sizeof(r->text), value);
	else if (!strcasecmp(key, rs->lang_key))
		ini_copy_lines(r->text_lang, sizeof(r->text_lang), value);
	return true;
}

/* The log in memory, its two parts NUL-terminated: the game's lines, the
 * kernel's (none: ""). NULL if it cannot be read. */
static char *read_log(const char *path, char **game, char **kernel)
{
	static const char game_mark[] = "--- what the game printed ---\n";
	static const char end_mark[] = "\n--- the end ---\n";
	static const char kernel_mark[] = "--- what the kernel said meanwhile ---\n";
	FILE *f = fopen(path, "r");
	char *buf, *p, *end = NULL;
	size_t n;

	if (!f)
		return NULL;
	buf = malloc(LOG_MAX + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	n = fread(buf, 1, LOG_MAX, f);
	fclose(f);
	buf[n] = '\0';
	/* the game's lines may say anything: the foot is the last "the end" */
	for (p = buf; (p = strstr(p, end_mark)); p++)
		end = p;
	*kernel = end ? strstr(end, kernel_mark) : NULL;
	*kernel = *kernel ? *kernel + strlen(kernel_mark) : buf + n;
	p = strstr(buf, game_mark);
	*game = p && (!end || p < end) ? p + strlen(game_mark) : buf;
	if (end)
		end[1] = '\0';	/* the game's part keeps its last newline */
	return buf;
}

/*
 * The first line of text with the piece in it and none of the n pieces of
 * excl; a "*" in the piece stands for any text of that line, copied into
 * cap
 */
static bool find_piece(const char *text, const char *piece, const char (*excl)[PIECE_MAX], int n,
		       char *cap, size_t size, char *whole, size_t whole_size)
{
	const char *star = strchr(piece, '*');
	size_t hl = star ? (size_t)(star - piece) : strlen(piece);
	const char *tail = star ? star + 1 : NULL;
	size_t tl = tail ? strlen(tail) : 0;

	for (const char *line = text, *next; *line; line = next) {
		const char *eol = strchr(line, '\n'), *h, *from, *t;
		size_t len = eol ? (size_t)(eol - line) : strlen(line);
		bool out = false;

		next = eol ? eol + 1 : line + len;
		h = hl ? memmem(line, len, piece, hl) : line;
		if (!h)
			continue;
		from = h + hl;
		t = tl ? memmem(from, (size_t)(line + len - from), tail, tl) : line + len;
		if (!t)
			continue;
		for (int i = 0; i < n && !out; i++)
			out = memmem(line, len, excl[i], strlen(excl[i])) != NULL;
		if (out)
			continue;
		if (whole && whole_size) {
			size_t w = len < whole_size ? len : whole_size - 1;

			memcpy(whole, line, w);
			whole[w] = '\0';
		}
		if (star && cap) {
			size_t c = (size_t)(t - from);

			while (c && isspace((unsigned char)from[c - 1]))
				c--;
			while (c && isspace((unsigned char)*from)) {
				from++;
				c--;
			}
			if (c >= size)
				c = size - 1;
			memcpy(cap, from, c);
			cap[c] = '\0';
		}
		return true;
	}
	return false;
}

static bool rule_matches(const struct rule *r, const char *text, char *cap, size_t size, char *line,
			 size_t line_size)
{
	bool found = false;

	cap[0] = '\0';
	line[0] = '\0';
	for (int i = 0; i < r->n_match && !found; i++)
		found = find_piece(text, r->match[i], r->exclude, r->n_exclude, cap, size, line, line_size);
	for (int i = 0; found && i < r->n_require; i++)
		found = find_piece(text, r->require[i], NULL, 0, NULL, 0, NULL, 0);
	return found;
}

/* text with %1 as cap */
static void fill(char *dst, size_t size, const char *text, const char *cap)
{
	size_t n = 0;

	for (const char *p = text; *p && n + 1 < size; p++) {
		if (p[0] == '%' && p[1] == '1') {
			n += (size_t)snprintf(dst + n, size - n, "%s", cap);
			if (n >= size)
				n = size - 1;
			p++;
			continue;
		}
		dst[n++] = *p;
	}
	dst[n] = '\0';
}

void game_error_find(const char *rules, const char *log, int status, const char *lang,
		     struct game_error *out)
{
	struct rules rs = { 0 };
	char *buf = NULL, *game = NULL, *kernel = NULL, cap[GAME_ERROR_CAPTURE], line[GAME_ERROR_LINE];
	const struct rule *hit = NULL;

	memset(out, 0, sizeof(*out));
	out->failed = WIFSIGNALED(status) || (WIFEXITED(status) && WEXITSTATUS(status));
	snprintf(rs.lang_key, sizeof(rs.lang_key), "text.%s", lang ? lang : "en");
	rs.r = calloc(RULES_MAX, sizeof(*rs.r));
	if (rules && log && rs.r) {
		if (ini_read(rules, rule_value, &rs) == 0)
			buf = read_log(log, &game, &kernel);
		else
			LOGW(TAG, "%s: cannot be read: no explanations", rules);
	}
	for (int i = 0; buf && i < rs.n && !hit; i++)
		if (rule_matches(&rs.r[i], rs.r[i].kernel ? kernel : game, cap, sizeof(cap), line, sizeof(line)))
			hit = &rs.r[i];
	if (hit && (out->failed || hit->crash)) {
		out->failed = true;
		snprintf(out->rule, sizeof(out->rule), "%s", hit->name);
		fill(out->text, sizeof(out->text), hit->text_lang[0] ? hit->text_lang : hit->text, cap);
		snprintf(out->arg, sizeof(out->arg), "%s", cap);
		snprintf(out->line, sizeof(out->line), "%s", line);
		LOGI(TAG, "%s: [%s]%s", log, hit->name, cap[0] ? cap : "");
	}
	free(buf);
	free(rs.r);
}

bool game_heal_of(const struct game_error *e, const char *folder, bool wine, struct game_heal *out)
{
	memset(out, 0, sizeof(*out));
	if (!e || !e->failed || !folder || !*folder || strchr(folder, '/'))
		return false;
	snprintf(out->folder, sizeof(out->folder), "%s", folder);
	if (!strcmp(e->rule, "wine-missing-dll")) {
		/* the library's own name ("x.dll"): letters, digits, _ . + - */
		const char *n = strrchr(e->arg, '\\');
		size_t len;

		n = n ? n + 1 : e->arg;
		len = strlen(n);
		if (len < 5 || len >= sizeof(out->arg) || strcasecmp(n + len - 4, ".dll"))
			return false;
		for (const char *p = n; *p; p++)
			if (!isalnum((unsigned char)*p) && !strchr("_.+-", *p))
				return false;
		out->kind = GAME_HEAL_DLL;
		snprintf(out->arg, sizeof(out->arg), "%s", n);
		return true;
	}
	if (!strcmp(e->rule, "card-read-only") && wine) {
		static const char *const tops[] = { "/games/", "/data/wine/games/" };

		for (size_t t = 0; t < sizeof(tops) / sizeof(tops[0]); t++) {
			char pre[160];
			const char *p, *end;
			size_t len;

			snprintf(pre, sizeof(pre), "%s%s/", tops[t], folder);
			p = strstr(e->line, pre);
			if (!p)
				continue;
			p += strlen(pre);
			for (end = p; *end && !isspace((unsigned char)*end) && !strchr(":'\"", *end); end++)
				;
			while (end > p && strchr(".,)", end[-1]))
				end--;
			len = (size_t)(end - p);
			if (!len || len >= sizeof(out->arg))
				return false;
			memcpy(out->arg, p, len);
			out->arg[len] = '\0';
			if (strstr(out->arg, ".."))
				return false;
			out->kind = GAME_HEAL_WRITABLE;
			return true;
		}
	}
	return false;
}
