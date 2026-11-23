#include "game_errors.h"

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
	int n_match, n_require;
	char match[PIECES_MAX][PIECE_MAX];
	char require[PIECES_MAX][PIECE_MAX];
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

/* The first line of text with the piece in it; a "*" in the piece stands
 * for any text of that line, copied into cap */
static bool find_piece(const char *text, const char *piece, char *cap, size_t size)
{
	const char *star = strchr(piece, '*');
	char head[PIECE_MAX];
	const char *tail, *p;
	size_t hl;

	if (!star)
		return strstr(text, piece) != NULL;
	hl = (size_t)(star - piece);
	memcpy(head, piece, hl);
	head[hl] = '\0';
	tail = star + 1;
	for (p = text; (p = hl ? strstr(p, head) : p); p++) {
		const char *from = p + hl, *eol = strchr(from, '\n'), *t;

		if (!eol)
			eol = from + strlen(from);
		/* the tail in the same line: the first one after the head */
		t = *tail ? strstr(from, tail) : eol;
		if (t && t <= eol) {
			size_t len = (size_t)(t - from);

			while (len && isspace((unsigned char)from[len - 1]))
				len--;
			while (len && isspace((unsigned char)*from)) {
				from++;
				len--;
			}
			if (len >= size)
				len = size - 1;
			memcpy(cap, from, len);
			cap[len] = '\0';
			return true;
		}
		if (!hl)
			p = eol;	/* no head: line by line */
		if (!*p)
			break;
	}
	return false;
}

static bool rule_matches(const struct rule *r, const char *text, char *cap, size_t size)
{
	bool found = false;

	cap[0] = '\0';
	for (int i = 0; i < r->n_match && !found; i++)
		found = find_piece(text, r->match[i], cap, size);
	for (int i = 0; found && i < r->n_require; i++)
		found = find_piece(text, r->require[i], (char[GAME_ERROR_CAPTURE]){ 0 }, GAME_ERROR_CAPTURE);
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
	char *buf = NULL, *game = NULL, *kernel = NULL, cap[GAME_ERROR_CAPTURE];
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
		if (rule_matches(&rs.r[i], rs.r[i].kernel ? kernel : game, cap, sizeof(cap)))
			hit = &rs.r[i];
	if (hit && (out->failed || hit->crash)) {
		out->failed = true;
		snprintf(out->rule, sizeof(out->rule), "%s", hit->name);
		fill(out->text, sizeof(out->text), hit->text_lang[0] ? hit->text_lang : hit->text, cap);
		LOGI(TAG, "%s: [%s]%s", log, hit->name, cap[0] ? cap : "");
	}
	free(buf);
	free(rs.r);
}
