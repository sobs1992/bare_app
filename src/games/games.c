/* The games of this build (game.h): one line each, in menu order */
#include "game.h"

#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

#include "core/log.h"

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

bool game_storage(struct game_ref g, struct game_storage *st)
{
	memset(st, 0, sizeof(*st));
	if (!g.def || !g.def->storage)
		return false;
	g.def->storage(g.entry, st);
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

const char *game_hint(struct game_ref g, const struct platform *pf)
{
	const char *hint = info(g).hint;

	if (hint)
		return hint;
	return tr(g.def->hint_for ? g.def->hint_for(pf) : g.def->hint);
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
