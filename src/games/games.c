/* The games of this build (game.h): one line each, in menu order */
#include "game.h"

#include "hal/platform.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <unistd.h>
#include <dirent.h>
#include <signal.h>
#include <sys/stat.h>

#include "core/log.h"
#include "game_proc.h"

#define TAG "games"

extern const struct game_def game_homm3, game_halflife, game_doom, game_native, game_wine;

const struct game_def *const games[] = {
#ifdef CONFIG_GAME_HOMM3
	&game_homm3,
#endif
#ifdef CONFIG_GAME_HALFLIFE
	&game_halflife,
#endif
#ifdef CONFIG_GAME_DOOM
	&game_doom,
#endif
#ifdef CONFIG_GAME_NATIVE
	&game_native,
#endif
#ifdef CONFIG_GAME_WINE
	&game_wine,
#endif
	NULL
};

int game_entries(const struct game_def *g, bool rescan)
{
	return g->entries ? g->entries(rescan) : 1;
}

static struct game_info info(struct game_ref g)
{
	struct game_info gi = { .trigger_volume = g.def->trigger_volume, .minimize = -1,
				.gyro_on = g.def->gyro_on, .gyro_counts = g.def->gyro_counts,
				.fps_limit = g.def->fps_limit, .gpu_top = g.def->gpu_top };

	if (g.def->info)
		g.def->info(g.entry, &gi);
	return gi;
}

const char *game_title(struct game_ref g)
{
	const char *name;

	if (!g.def)
		return "";
	name = info(g).name;
	return name ? name : tr(g.def->title);
}

bool game_find(const char *what, struct game_ref *out)
{
#ifdef CONFIG_GAME_BENCH
	/* not in games[]: a round button of home */
	if (!strcmp(what, game_bench.id) || !strcasecmp(tr(game_bench.title), what)) {
		*out = (struct game_ref){ &game_bench, 0 };
		return true;
	}
#endif
	for (const struct game_def *const *g = games; *g; g++) {
		int n = game_entries(*g, false);

		for (int e = 0; e < n; e++) {
			struct game_ref r = { *g, e };
			struct game_info gi = info(r);
			const char *base = gi.dir ? strrchr(gi.dir, '/') : NULL;
			char key[GAME_KEY_SIZE];

			base = base ? base + 1 : gi.dir;
			if ((base && !strcmp(base, what)) || !strcasecmp(game_title(r), what) ||
			    !strcmp(game_key(r, key), what) || (!(*g)->entries && !strcmp((*g)->id, what))) {
				*out = r;
				return true;
			}
		}
	}
	return false;
}

const char *game_key(struct game_ref g, char buf[GAME_KEY_SIZE])
{
	const char *name = g.def && g.def->entries ? info(g).name : NULL;
	uint32_t h = 2166136261u;	/* FNV-1a */
	const char *p;

	for (p = g.def ? g.def->id : ""; *p; p++)
		h = (h ^ (uint8_t)*p) * 16777619u;
	if (name) {
		h = (h ^ '/') * 16777619u;
		for (p = name; *p; p++)
			h = (h ^ (uint8_t)*p) * 16777619u;
	}
	snprintf(buf, GAME_KEY_SIZE, "%08x", (unsigned)h);
	return buf;
}

bool game_dir_reserved(const char *name)
{
	static const char *const reserved[] = { "backups", "recipes", "install", "redist", "updates" };

	for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++)
		if (!strcmp(name, reserved[i]))
			return true;
	return false;
}

/* The games' directories (see game_folder_ok()), spaces between */
static void game_roots(char *buf, size_t size)
{
	size_t n = 0;

	buf[0] = '\0';
#ifdef CONFIG_GAME_NATIVE
	n += (size_t)snprintf(buf + n, size - n, "%s ", game_setting("BARE_APP_NATIVE_DIRS", CONFIG_GAME_NATIVE_DIRS));
#endif
#ifdef CONFIG_GAME_WINE
	if (n < size)
		snprintf(buf + n, size - n, "%s", game_setting("BARE_APP_WINE_GAMES", CONFIG_GAME_WINE_GAMES));
#endif
	(void)n;
}

/* a is b or a directory above it (both real paths) */
static bool at_or_above(const char *a, const char *b)
{
	size_t n = strlen(a);

	if (!strcmp(a, "/"))
		return true;
	return !strncmp(a, b, n) && (b[n] == '\0' || b[n] == '/');
}

static bool quiet_check;	/* game_storage()'s: said where it matters, not at every list */

static bool refuse(const char *path, const char *reason, char *why, size_t size)
{
	if (why && size)
		snprintf(why, size, "%s", reason);
	if (!quiet_check)
		LOGW("games", "%s: not a game's own folder: %s", path && *path ? path : "(none)", reason);
	else
		LOGD("games", "%s: not a game's own folder: %s", path && *path ? path : "(none)", reason);
	return false;
}

bool game_folder_ok(const char *path, char *why, size_t size)
{
	static const char *const never[] = { "/", "/data", "/games", "/usr", "/run", "/tmp", "/home", "/media", "/mnt" };
	char real[PATH_MAX], roots[PATH_MAX * 2], parent[PATH_MAX], *save = NULL;
	struct stat st, up;
	const char *base;
	bool inside = false;

	if (!path || !*path)
		return refuse(path, "no path", why, size);
	if (lstat(path, &st) < 0)
		return refuse(path, strerror(errno), why, size);
	if (S_ISLNK(st.st_mode))
		return refuse(path, "a link", why, size);
	if (!S_ISDIR(st.st_mode))
		return refuse(path, "not a folder", why, size);
	if (!realpath(path, real))
		return refuse(path, strerror(errno), why, size);
	for (size_t i = 0; i < sizeof(never) / sizeof(never[0]); i++)
		if (!strcmp(real, never[i]))
			return refuse(path, "a directory of the system", why, size);
	base = strrchr(real, '/');
	if (!base || base == real)
		return refuse(path, "at the top", why, size);
	if (game_dir_reserved(base + 1))
		return refuse(path, "a directory of the card's own", why, size);
	snprintf(parent, sizeof(parent), "%.*s", (int)(base - real), real);
	if (stat(parent, &up) < 0 || up.st_dev != st.st_dev)
		return refuse(path, "a mount point", why, size);
	game_roots(roots, sizeof(roots));
	for (char *r = strtok_r(roots, " :", &save); r; r = strtok_r(NULL, " :", &save)) {
		char root[PATH_MAX];

		if (!realpath(r, root))
			continue;	/* not there: nothing of it */
		if (at_or_above(real, root))
			return refuse(path, "a games' directory or one above it", why, size);
		if (!strcmp(parent, root))
			inside = true;
	}
	if (!inside)
		return refuse(path, "not a folder right inside a games' directory", why, size);
	return true;
}

const struct game_def *game_def_by_id(const char *id)
{
	for (const struct game_def *const *g = games; id && *g; g++)
		if (!strcmp((*g)->id, id))
			return *g;
	return NULL;
}

/* A built-in game: one of its own (not the native ones', not Wine's) */
static bool builtin(const struct game_def *d)
{
#ifdef CONFIG_GAME_NATIVE
	if (d == &game_native)
		return false;
#endif
#ifdef CONFIG_GAME_WINE
	if (d == &game_wine)
		return false;
#endif
	return d != NULL;
}

/* path made real as far as it is there, the rest as it is (a directory not
 * made yet: its place) into out; false if not absolute */
static bool real_as_far(const char *path, char *out, size_t size)
{
	char head[PATH_MAX], tail[PATH_MAX] = "";

	if (!path || path[0] != '/' || strlen(path) >= sizeof(head))
		return false;
	snprintf(head, sizeof(head), "%s", path);
	for (;;) {
		char r[PATH_MAX], *slash;

		if (realpath(head, r)) {
			int n = snprintf(out, size, "%s%s%s", strcmp(r, "/") || !tail[0] ? r : "", tail[0] ? "/" : "", tail);

			return n > 0 && (size_t)n < size;
		}
		slash = strrchr(head, '/');
		if (!slash || slash == head) {
			snprintf(out, size, "/%s", tail);
			return true;
		}
		{
			char t[PATH_MAX];

			snprintf(t, sizeof(t), "%s%s%s", slash + 1, tail[0] ? "/" : "", tail);
			snprintf(tail, sizeof(tail), "%s", t);
		}
		*slash = '\0';
	}
}

#define SYS_MAX 192
struct sys_dirs {
	char p[SYS_MAX][PATH_MAX];
	int n;
};

static void sys_add(struct sys_dirs *s, const char *path)
{
	if (s->n < SYS_MAX && path && *path && real_as_far(path, s->p[s->n], sizeof(s->p[0])))
		s->n++;
}

/* The first directory of path under root ("/data/wine/prefix" under "/data":
 * "wine") into name; false if not under it */
static bool first_under(const char *path, const char *root, char *name, size_t size)
{
	size_t n = strlen(root);
	const char *rest;

	if (strncmp(path, root, n) || path[n] != '/')
		return false;
	rest = path + n + 1;
	snprintf(name, size, "%.*s", (int)strcspn(rest, "/"), rest);
	return *name;
}

/* The system's data directories and the other kinds of games' (see
 * game_saves_ok()) */
static void saves_system(struct sys_dirs *s, const struct game_def *self, char *prefix, size_t psize)
{
	static const char *const names[] = { "backups", "logs", "reports", "recipes", "updates", "battery", "hibernate",
					     "swap", "lost+found", "sdk-backup" };
	static const char *const top[] = { "/", "/data", "/games", "/usr", "/run", "/tmp", "/home", "/media", "/mnt" };
	char root[PATH_MAX] = "", dflt[PATH_MAX] = "", name[NAME_MAX + 1];
	int first;

	s->n = 0;
	prefix[0] = '\0';
	for (size_t i = 0; i < sizeof(top) / sizeof(top[0]); i++)
		sys_add(s, top[i]);
#ifdef CONFIG_GAME_NATIVE
	real_as_far(game_setting("BARE_APP_NATIVE_DATA", CONFIG_GAME_NATIVE_DATA), root, sizeof(root));
	real_as_far(CONFIG_GAME_NATIVE_DATA, dflt, sizeof(dflt));
#else
	snprintf(dflt, sizeof(dflt), "/data");
#endif
	sys_add(s, root);
#ifdef CONFIG_GAME_WINE
	{
		char parent[PATH_MAX], *slash;

		real_as_far(game_setting("BARE_APP_WINE_PREFIX", CONFIG_GAME_WINE_PREFIX), prefix, psize);
		sys_add(s, prefix);
		snprintf(parent, sizeof(parent), "%s", prefix);
		if ((slash = strrchr(parent, '/')) && slash != parent) {
			*slash = '\0';
			sys_add(s, parent);
			snprintf(slash, sizeof(parent) - (size_t)(slash - parent), "/games");
			sys_add(s, parent);
		}
	}
#endif
	/* the built-in games' data (their game_def says where) */
	for (const struct game_def *const *g = games; *g; g++) {
		struct game_storage st;

		if (!builtin(*g) || *g == self || !(*g)->storage)
			continue;
		memset(&st, 0, sizeof(st));
		(*g)->storage(0, &st);
		for (int i = 0; i < st.n_data; i++)
			sys_add(s, st.data[i]);
	}
	/* in the data root: the names of the system's and of those, under the
	 * running root and the default one (a card game.ini's folder of such a
	 * name gets <root>/<name>) */
	first = s->n;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		char p[PATH_MAX + NAME_MAX + 2];

		if (root[0]) {
			snprintf(p, sizeof(p), "%s/%s", root, names[i]);
			sys_add(s, p);
		}
		snprintf(p, sizeof(p), "%s/%s", dflt, names[i]);
		sys_add(s, p);
	}
	/* ...and each kind of game's own name (game_def.id: doom, homm3,
	 * halflife, wine, native) */
	for (const struct game_def *const *g = games; *g; g++) {
		char p[PATH_MAX + 64];

		if (*g == self)
			continue;
		if (root[0]) {
			snprintf(p, sizeof(p), "%s/%s", root, (*g)->id);
			sys_add(s, p);
		}
		snprintf(p, sizeof(p), "%s/%s", dflt, (*g)->id);
		sys_add(s, p);
	}
	for (int i = 0, n = first; i < n; i++)
		for (int k = 0; k < 2; k++)
			if (first_under(s->p[i], k ? dflt : root, name, sizeof(name))) {
				char p[PATH_MAX + NAME_MAX + 2];

				if (root[0]) {
					snprintf(p, sizeof(p), "%s/%s", root, name);
					sys_add(s, p);
				}
				snprintf(p, sizeof(p), "%s/%s", dflt, name);
				sys_add(s, p);
			}
}

bool game_saves_ok(const char *path, const struct game_def *self, char *why, size_t size)
{
	char real[PATH_MAX], prefix[PATH_MAX];
	struct sys_dirs *s;
	struct stat st, up;
	bool ok = true;

	if (!path || !*path)
		return refuse(path, "no path", why, size);
	if (lstat(path, &st) == 0) {
		char parent[PATH_MAX], *slash;

		if (S_ISLNK(st.st_mode))
			return refuse(path, "a link", why, size);
		if (!S_ISDIR(st.st_mode))
			return refuse(path, "not a folder", why, size);
		snprintf(parent, sizeof(parent), "%s/..", path);
		if (stat(parent, &up) == 0 && up.st_dev != st.st_dev)
			return refuse(path, "a mount point", why, size);
		(void)slash;
	}
	if (!real_as_far(path, real, sizeof(real)))
		return refuse(path, "not absolute", why, size);
	s = malloc(sizeof(*s));
	if (!s)
		return refuse(path, "no memory", why, size);
	saves_system(s, self, prefix, sizeof(prefix));
	for (int i = 0; i < s->n && ok; i++)
		if (at_or_above(real, s->p[i]))
			ok = refuse(path, "a directory of the system's data or of another game's", why, size);
	/* in the Wine prefix: in a user's profile, not the profile, drive_c, nor
	 * one of the profile's folders all games share (bare-backup's
	 * PROFILE_SHARED: Documents, AppData...) */
	if (ok && prefix[0] && !strncmp(real, prefix, strlen(prefix)) && real[strlen(prefix)] == '/') {
		static const char *const shared[] = { "appdata", "appdata/local", "appdata/roaming", "appdata/locallow",
						      "documents", "documents/my games", "saved games",
						      "application data", "local settings", "local settings/application data",
						      "my documents", "temp", "desktop", "downloads" };
		const char *rel = real + strlen(prefix), *rest = rel;
		int depth = 0;

		for (const char *c = rel; *c; c++)
			if (*c == '/' && ++depth == 4)
				rest = c + 1;
		if (depth < 4 || strncmp(rel, "/drive_c/users/", 15))
			ok = refuse(path, "the Wine prefix's own folder (drive_c, the profile)", why, size);
		for (size_t i = 0; ok && i < sizeof(shared) / sizeof(shared[0]); i++)
			if (!strcasecmp(rest, shared[i]))
				ok = refuse(path, "a folder of the Wine profile all games share", why, size);
	}
	free(s);
	return ok;
}

/* Another game (not g; a built-in one too) has a data directory the same as
 * path, in it or around it: their saves are shared (none of them deletes
 * them); its name in who */
static bool saves_shared(struct game_ref g, const char *path, char *who, size_t size)
{
	struct game_storage *st = malloc(sizeof(*st));
	bool shared = false;

	if (!st)
		return true;
	for (const struct game_def *const *d = games; *d && !shared; d++) {
		int n = game_entries(*d, false);

		for (int k = 0; k < n && !shared; k++) {
			if ((*d == g.def && k == g.entry) || !(*d)->storage)
				continue;
			memset(st, 0, sizeof(*st));
			(*d)->storage(k, st);
			for (int i = 0; i < st->n_data && !shared; i++)
				if (at_or_above(path, st->data[i]) || at_or_above(st->data[i], path)) {
					shared = true;
					snprintf(who, size, "%s", (*d)->id);
				}
		}
	}
	free(st);
	return shared;
}

/* Said once a directory (the list is built often) */
static void warn_once(const char *path, const char *why)
{
	static char said[32][PATH_MAX];
	static int next;

	for (int i = 0; i < 32; i++)
		if (!strcmp(said[i], path))
			return;
	snprintf(said[next], sizeof(said[0]), "%s", path);
	next = (next + 1) % 32;
	LOGW(TAG, "%s: not this game's own saves (%s): its saves are not deleted", path, why);
}

bool game_storage(struct game_ref g, struct game_storage *st)
{
	char why[96];
	int k = 0;

	memset(st, 0, sizeof(*st));
	if (!g.def || !g.def->storage)
		return false;
	g.def->storage(g.entry, st);
	/* its files only if they are a folder of its own (round 2's review of
	 * run 2: a description <root>/<id>.ini gave the root, the whole card) */
	quiet_check = true;
	if (st->files[0] && !game_folder_ok(st->files, why, sizeof(why)))
		st->files[0] = '\0';
	/* its saves only those of its own (the second review of run 2: a card
	 * game.ini in a folder "wine" had the Wine prefix as its saves); a
	 * built-in game's own are its: no other game's checked against them */
	for (int i = 0; i < st->n_data; i++) {
		char who[32];

		if (!game_saves_ok(st->data[i], g.def, why, sizeof(why))) {
			warn_once(st->data[i], why);
			st->n_refused++;
		} else if (!builtin(g.def) && saves_shared(g, st->data[i], who, sizeof(who))) {
			snprintf(why, sizeof(why), "shared with a game of %s", who);
			warn_once(st->data[i], why);
			st->n_refused++;
		} else if (k != i) {
			memcpy(st->data[k++], st->data[i], sizeof(st->data[0]));
		} else {
			k++;
		}
	}
	st->n_data = k;
	quiet_check = false;
	return true;
}

void game_storage_add(struct game_storage *st, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (st->n_data == GAME_DATA_MAX)
		return;
	va_start(ap, fmt);
	n = vsnprintf(st->data[st->n_data], sizeof(st->data[0]), fmt, ap);
	va_end(ap);
	if (n > 0 && (size_t)n < sizeof(st->data[0]))
		st->n_data++;
}

const char *game_log_name(struct game_ref g, char *buf, size_t size)
{
	struct game_info gi;
	const char *base;

	if (!g.def) {
		snprintf(buf, size, "game");
		return buf;
	}
	gi = info(g);
	base = gi.dir ? strrchr(gi.dir, '/') : NULL;
	base = base ? base + 1 : gi.dir;
	snprintf(buf, size, "%s", base && *base ? base : g.def->id);
	return buf;
}

void game_label_copy(char *dst, size_t size, const char *src, const char *where)
{
	size_t n = strlen(src);

	if (!size)
		return;
	if (n >= size) {
		n = size - 1;
		while (n > 0 && ((unsigned char)src[n] & 0xc0) == 0x80)
			n--;	/* src[n] starts a character: cut before it */
		LOGW("games", "%s: a label longer than %d bytes, cut: %.40s...", where ? where : "?",
		     (int)size - 1, src);
	}
	memcpy(dst, src, n);
	dst[n] = '\0';
}

const char *game_cover(struct game_ref g)
{
	const char *cover = g.def ? info(g).cover : NULL;

	return cover && *cover && access(cover, R_OK) == 0 ? cover : NULL;
}

const char *game_cover_in(char *buf, size_t size, const char *dir)
{
	if (!dir || !*dir || snprintf(buf, size, "%s/cover.png", dir) >= (int)size)
		return NULL;
	return buf;
}

/* The names of the controls in the games' ini files (wine.ini [keys] and
 * [labels], game.ini [labels]): the buttons' names (core/gp_names.c) up to
 * F6 (the volume and power keys are bare_app's own) and the two sticks */
const char *game_control_name(int c)
{
	if (c == GAME_STICK_LEFT)
		return "stick";
	if (c == GAME_STICK_RIGHT)
		return "rstick";
	return c >= 0 && c < GP_VOL_UP ? gp_button_name(c) : NULL;
}

int game_control_by_name(const char *name)
{
	int c;

	for (c = 0; c < GAME_CONTROLS; c++)
		if (game_control_name(c) && !strcasecmp(game_control_name(c), name))
			return c;
	return -1;
}

const char *game_control_label(struct game_ref g, int c, const struct platform *pf)
{
	const char *l;

	if (!g.def || !g.def->label || c < 0 || c >= GAME_CONTROLS)
		return NULL;
	l = g.def->label(g.entry, c, pf);
	return l && *l ? l : NULL;
}

bool game_control_labelled(struct game_ref g, int c, const struct platform *pf)
{
	if (!game_control_label(g, c, pf))
		return false;
	return !g.def->labelled || g.def->labelled(g.entry, c);
}

bool game_trigger_volume(struct game_ref g, const struct platform *pf)
{
	(void)pf;	/* alike on every board so far */
	return g.def && info(g).trigger_volume;
}

enum gp_button game_minimize_button(struct game_ref g, const struct platform *pf)
{
	int own = g.def ? info(g).minimize : -1;

	if (own >= 0)
		return own;
	return g.def && g.def->minimize_for ? g.def->minimize_for(pf) : GP_F5;
}

bool game_gyro(struct game_ref g, float *counts)
{
	struct game_info gi;

	if (!g.def) {
		*counts = GAME_GYRO_COUNTS;
		return false;
	}
	gi = info(g);
	*counts = gi.gyro_counts > 0 ? gi.gyro_counts : GAME_GYRO_COUNTS;
	return gi.gyro_on;
}

bool game_gpu_top(struct game_ref g)
{
	return g.def ? info(g).gpu_top : false;
}

int game_fps_limit(struct game_ref g)
{
	return g.def ? info(g).fps_limit : 0;
}

bool game_gpu_parse(const char *value, const char *who)
{
	if (!strcasecmp(value, "top"))
		return true;
	if (strcasecmp(value, "auto"))
		LOGW(TAG, "%s: gpu = %s? (top, auto)", who, value);
	return false;
}

int game_fps_limit_parse(const char *value, const char *who)
{
	char *end;
	long fps = strtol(value, &end, 10);

	if (!strcasecmp(value, "none") || !strcasecmp(value, "off"))
		return 0;
	if (end != value && !*end && (!fps || (fps >= GAME_FPS_MIN && fps <= GAME_FPS_MAX)))
		return (int)fps;
	LOGW(TAG, "%s: fps_limit = %s?", who, value);
	return 0;
}

bool game_missing_text(struct game_ref g, char *buf, size_t size)
{
	const char *missing = g.def ? g.def->missing(g.entry) : NULL;

	if (!missing)
		return false;
	snprintf(buf, size, tr(g.def->missing_fmt ? g.def->missing_fmt : S_GAME_MISSING_FMT), missing);
	return true;
}

bool game_available(struct game_ref g)
{
	return g.def && !g.def->missing(g.entry);
}

static uint32_t fnv(uint32_t h, const void *data, size_t n)
{
	const uint8_t *p = data;

	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

/* A file into h: its time and size, or that it is not there */
static uint32_t stamp_file(uint32_t h, const char *path)
{
	struct stat st;

	if (stat(path, &st) < 0)
		return fnv(h, "-", 1);
	h = fnv(h, &st.st_mtim, sizeof(st.st_mtim));
	return fnv(h, &st.st_size, sizeof(st.st_size));
}

/* One directory into h: what it is (or that it is not there), its names
 * and the game.ini of each (the names too: the root of an exFAT card has
 * no times of its own; the game.ini: a game copied on is a directory
 * first and its game.ini later) */
static uint32_t stamp_dir(uint32_t h, const char *dir)
{
	struct stat st;
	DIR *d;
	struct dirent *e;
	char path[PATH_MAX];

	h = fnv(h, dir, strlen(dir) + 1);
	if (stat(dir, &st) < 0 || !S_ISDIR(st.st_mode))
		return fnv(h, "-", 1);
	h = fnv(h, &st.st_dev, sizeof(st.st_dev));
	h = fnv(h, &st.st_ino, sizeof(st.st_ino));
	h = fnv(h, &st.st_mtim, sizeof(st.st_mtim));
	d = opendir(dir);
	/* in the order the file system gives them: the same while nothing changes */
	while (d && (e = readdir(d))) {
		h = fnv(h, e->d_name, strlen(e->d_name) + 1);
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "%s/%s/game.ini", dir, e->d_name);
		h = stamp_file(h, path);
	}
	if (d)
		closedir(d);
	return h;
}

uint32_t game_list_stamp(void)
{
	uint32_t h = 2166136261u;

	for (const struct game_def *const *g = games; *g; g++) {
		char dirs[1024], *dir, *save = NULL;

		if (!(*g)->watch)
			continue;
		snprintf(dirs, sizeof(dirs), "%s", (*g)->watch());
		for (dir = strtok_r(dirs, " :", &save); dir; dir = strtok_r(NULL, " :", &save))
			h = stamp_dir(h, dir);
	}
	/* which entries have their files: the last file of a game being
	 * copied on shows its tile (game_available()) */
	for (const struct game_def *const *g = games; *g; g++) {
		int n = game_entries(*g, false);

		for (int i = 0; i < n; i++) {
			uint8_t have = !(*g)->missing(i);

			h = fnv(h, &have, 1);
		}
	}
	return h;
}

/* ---- what bare_app says of the games: games.json, the effective ini ---- */

static const char *run_dir, *recipes_dir;

void game_dirs_set(const char *run, const char *recipes)
{
	run_dir = run;
	recipes_dir = recipes;
}

const char *game_run_dir(void)
{
	const char *env = getenv("BARE_APP_RUN");

	return env && *env ? env : run_dir;
}

const char *game_recipes(void)
{
	const char *env = getenv("BARE_APP_RECIPES");

	return env && *env ? env : recipes_dir;
}

bool game_deleting(const char *folder)
{
	const char *run = game_run_dir();
	char path[PATH_MAX], buf[32] = "";
	FILE *f;
	long pid;

	if (!run || !*run || !folder || !*folder || strchr(folder, '/') ||
	    snprintf(path, sizeof(path), "%s/deleting/%s", run, folder) >= (int)sizeof(path))
		return false;
	if (!(f = fopen(path, "re")))
		return false;
	if (!fgets(buf, sizeof(buf), f))
		buf[0] = '\0';
	fclose(f);
	pid = strtol(buf, NULL, 10);
	/* a mark left by a server that was killed: not deleting any more */
	return pid > 0 && (kill((pid_t)pid, 0) == 0 || errno == EPERM);
}

const char *game_effective_ini(const char *name, char *buf, size_t size)
{
	const char *run = game_run_dir();

	if (!run || !*run || snprintf(buf, size, "%s/ini/%s", run, name) >= (int)size) {
		if (size)
			buf[0] = '\0';
		return NULL;
	}
	return buf;
}

/* s as a JSON string */
static void json_str(FILE *f, const char *s)
{
	fputc('"', f);
	for (; s && *s; s++) {
		unsigned char c = (unsigned char)*s;

		if (c == '"' || c == '\\')
			fprintf(f, "\\%c", c);
		else if (c == '\n')
			fputs("\\n", f);
		else if (c < 0x20)
			fprintf(f, "\\u%04x", c);
		else
			fputc(c, f);
	}
	fputc('"', f);
}

static void publish_entry(FILE *f, struct game_ref r, bool first)
{
	static const char *const states[] = { "none", "applied", "broken" };
	char folder[128], key[GAME_KEY_SIZE], err[160] = "";
	struct game_storage st;
	struct game_info gi = info(r);
	int layer = r.def->layer ? r.def->layer(r.entry, false, err, sizeof(err)) : 0;
	bool known = game_storage(r, &st);

	fputs(first ? "\n  {" : ",\n  {", f);
	fputs("\"folder\": ", f);
	json_str(f, game_log_name(r, folder, sizeof(folder)));
	fputs(", \"name\": ", f);
	json_str(f, game_title(r));
	fputs(", \"kind\": ", f);
	json_str(f, r.def->id);
	fputs(", \"key\": ", f);
	json_str(f, game_key(r, key));
	fputs(", \"dir\": ", f);
	json_str(f, gi.dir ? gi.dir : known ? st.files : "");
	fputs(", \"files\": ", f);
	json_str(f, known ? st.files : "");
	fputs(", \"storage\": [", f);
	for (int i = 0; known && i < st.n_data; i++) {
		if (i)
			fputs(", ", f);
		json_str(f, st.data[i]);
	}
	fprintf(f, "], \"available\": %s, \"has_layer\": %s", game_available(r) ? "true" : "false",
		layer == 1 ? "true" : "false");
	fputs(", \"layer\": ", f);
	json_str(f, layer >= 0 && layer <= 2 ? states[layer] : "none");
	if (err[0]) {
		fputs(", \"layer_error\": ", f);
		json_str(f, err);
	}
	fputc('}', f);
}

void games_publish(struct game_ref running, int running_pid)
{
	char path[PATH_MAX], tmp[PATH_MAX + 16], folder[128], key[GAME_KEY_SIZE];
	const char *run = game_run_dir();
	bool first = true;
	FILE *f;
	int bad;

	if (!run || !*run)
		return;
	if (snprintf(path, sizeof(path), "%s/games.json", run) >= (int)sizeof(path))
		return;
	if (mkdir(run, 0755) < 0 && errno != EEXIST) {
		LOGW(TAG, "%s: %s", run, strerror(errno));
		return;
	}
	snprintf(tmp, sizeof(tmp), "%s.tmp%d", path, (int)getpid());
	f = fopen(tmp, "w");
	if (!f) {
		LOGW(TAG, "%s: %s", tmp, strerror(errno));
		return;
	}
	fprintf(f, "{\"version\": 1, \"pid\": %d, \"running\": ", (int)getpid());
	if (running.def) {
		fputs("{\"folder\": ", f);
		json_str(f, game_log_name(running, folder, sizeof(folder)));
		fputs(", \"key\": ", f);
		json_str(f, game_key(running, key));
		fprintf(f, ", \"pid\": %d}", running_pid);
	} else {
		fputs("null", f);
	}
	fputs(",\n \"games\": [", f);
	for (const struct game_def *const *g = games; *g; g++) {
		int n = game_entries(*g, false);

		for (int e = 0; e < n; e++) {
			publish_entry(f, (struct game_ref){ *g, e }, first);
			first = false;
		}
	}
	fputs("\n]}\n", f);
	bad = ferror(f);
	if (fclose(f) != 0 || bad || rename(tmp, path) < 0) {
		LOGW(TAG, "%s: %s", path, strerror(errno ? errno : EIO));
		unlink(tmp);
	}
}

/* The device itself (not the loopback while the route runs) */
static bool to_device(const struct game_env *ge)
{
	return ge && ge->pf && ge->pcm && !ge->loop && ge->pf->game_pcm && !strcmp(ge->pcm, ge->pf->game_pcm);
}

const char *game_alsa_prefix(const struct game_env *ge)
{
	return to_device(ge) ? ge->pf->game_alsa : NULL;
}

float game_pcm_gain(const struct game_env *ge)
{
	return to_device(ge) ? ge->pf->game_pcm_gain : 0;
}
