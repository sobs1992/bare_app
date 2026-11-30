/*
 * The games of bare_app. Each one is a program of its own, started per
 * session through game_proc.h, with only frames and gamepad events
 * crossing over (game_ipc.h). A game is one struct game_def in its own
 * src/games/<game>.c, listed in games.c: the main menu, the game screen
 * and the view core know the games only through that table.
 *
 * Adding a game: src/games/<game>.c with its game_def, a line in games.c,
 * a GAME_<GAME> symbol in Kconfig (select GAMES), add_if() in
 * CMakeLists.txt, its strings in i18n.
 *
 * View thread only.
 */
#pragma once

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/input.h"
#include "game_proc.h"
#include "gui/view/core/i18n.h"

struct platform;

/* What a game is started with */
struct game_env {
	const struct platform *pf;
	int width, height;	/* the video layer: the frames' size */
	const char *pcm;	/* ALSA PCM device node games play to; NULL: silent */
	bool loop;		/* ...the loopback's: the sound's route runs (audio/route.h) */
	const char *lang;	/* bare_app's language code ("en", "ru") */
	const struct game_log_req *log;	/* how the launch is logged (game_spawn.log), may be NULL */
};

/*
 * The board's codec headroom for a game playing to ge->pcm (the device,
 * not the loopback: the stream and Bluetooth need none): the alsa-lib PCM
 * to name instead of plughw (platform.game_alsa, NULL: plughw) and the
 * gain for a game writing the device without alsa-lib (Doom; 0: none)
 */
const char *game_alsa_prefix(const struct game_env *ge);
float game_pcm_gain(const struct game_env *ge);

/* What an entry found at run time says of itself (game_def.info) */
struct game_info {
	const char *name;	/* NULL: the game's title */
	const char *cover;	/* picture of it for the home screen (PNG), NULL none */
	const char *dir;	/* its directory (games found at run time), NULL none */
	bool trigger_volume;	/* as game_def.trigger_volume */
	int minimize;		/* its own minimise button (enum gp_button), -1: the game's */
	bool gyro_on;		/* as game_def.gyro_on, gyro_counts */
	float gyro_counts;
	int fps_limit;		/* as game_def.fps_limit */
	bool gpu_top;		/* as game_def.gpu_top */
};

/*
 * Where an entry keeps what is its own (game_def.storage): its files on the
 * games card, a directory deleting the game removes (its saved games stay),
 * and the directories of its saved games and settings, which deleting
 * starts it afresh (what it needs there it makes again, as on its first
 * start).
 */
#define GAME_DATA_MAX 6
struct game_storage {
	char files[PATH_MAX];			/* "" none: its files are in the image */
	char data[GAME_DATA_MAX][PATH_MAX];
	int n_data;
	int n_refused;				/* data directories not its own (game_saves_ok(),
						 * shared with another game): left out of data[];
						 * its saves may not be deleted then */
};

struct game_def {
	const char *id;		/* for the log */
	enum str_id title;	/* menu entry and screen title, unless info() names it */
	/* "%s" text that tells what missing() returned; 0: S_GAME_MISSING_FMT */
	enum str_id missing_fmt;
	bool trigger_volume;	/* L2, R2: the volume instead of the game */
	/*
	 * The motion sensor as the game's mouse (screens/game.c): on unless its
	 * controls turn it off (a view that turns, not a pointer), and the
	 * mouse's counts per degree that turn the view by as much as the device
	 * turned (the game's own mouse settings at their defaults), before the
	 * sensitivity of the controls. 0: GAME_GYRO_COUNTS.
	 */
	bool gyro_on;
	float gyro_counts;
	/* Publishes every frame it makes, changed or not (Xash3D): a gap in its
	 * frames is a stall, never a still picture (view_video_paced()) */
	bool every_frame;
	/* The frame limit it runs with unless its options choose another
	 * (frames a second, 0 none): what suits it on the device */
	int fps_limit;
	/* The GPU kept at its top clock while the game is in front and runs
	 * (ACT_GPU_TOP, the platform's gpu_freq "hold"): for a game whose CPU
	 * and GPU wait for each other, where the GPU's governor clocks down
	 * between frames and the next frame is late (Need for Speed: Most
	 * Wanted, its "gpu = top") */
	bool gpu_top;
	/*
	 * Games found at run time (Windows games of the games partition):
	 * how many entries there are, looked for again if rescan. NULL: one.
	 * Entry numbers stay valid until the next rescan.
	 */
	int (*entries)(bool rescan);
	/* The entry's own name, cover, triggers (starts from the game's); may be NULL */
	void (*info)(int entry, struct game_info *gi);
	/* The first thing the entry needs that is missing (a path), NULL if none */
	const char *(*missing)(int entry);
	/*
	 * Optional: the directories its entries and their files are found in,
	 * separated by spaces ("/games/heroes3"; for games found at run time
	 * the directories looked through). A change there (a games card put in
	 * or taken out, a game copied on) may change the menu: game_list_stamp().
	 */
	const char *(*watch)(void);
	/* NULL with errno set (ENOENT: see missing()) */
	struct game_proc *(*start)(int entry, const struct game_env *env);
	/* Optional, by platform: another minimise button (F5) */
	enum gp_button (*minimize_for)(const struct platform *pf);
	/*
	 * Optional: what control c (enum gp_button, GAME_STICK_LEFT or
	 * GAME_STICK_RIGHT) does in the entry's game, in the current
	 * language, for its controls screen, on platform pf (a game whose
	 * buttons differ by board); NULL or "" if nothing is known. The text
	 * may change with the next call.
	 */
	const char *(*label)(int entry, int c, const struct platform *pf);
	/* Optional: whether label() of c is the game's own word for it (a
	 * recipe's [labels]), not what bare_app makes of the keys it sends
	 * ("Enter", "gamepad"); NULL: label() always is */
	bool (*labelled)(int entry, int c);
	/* Optional: where the entry's files and saved games are; NULL: not known
	 * (its options offer no deleting) */
	void (*storage)(int entry, struct game_storage *st);
	/*
	 * Optional: the entry's recipe layer (<game_recipes()>/<its
	 * directory's name>/wine.ini or game.ini, ini_layer.h): whether one
	 * is merged into its ini (enum ini_layer_state), why not into err (if
	 * err). again: merged again first, the effective file written anew
	 * (the entry's number and the menu stay; what the menu shows of it
	 * follows at the next scan).
	 */
	int (*layer)(int entry, bool again, char *err, size_t err_size);
};

/* game_def.label(): the sticks after the buttons */
#define GAME_STICK_LEFT GP_COUNT
#define GAME_STICK_RIGHT (GP_COUNT + 1)
#define GAME_CONTROLS (GP_COUNT + 2)
/* A label of [labels]/[labels.ru] (what a control does) is kept up to this
 * many bytes, its terminator included; longer, cut where a character ends
 * (round 2's R11: 64 bytes cut "(до упора — бег)" in the middle of a letter) */
#define GAME_LABEL_MAX 256
void game_label_copy(char *dst, size_t size, const char *src, const char *where);

/* The games of this build in menu order, NULL-terminated */
extern const struct game_def *const games[];
/* The stress test (GAME_BENCH): a game, but a round button of home */
extern const struct game_def game_bench;
/* The media viewer's player (SCREEN_MEDIA): the file media_select() named */
extern const struct game_def game_media;
void media_select(const char *path);
/* That file, or the one the viewer showed last ("" none) */
const char *media_selected(void);

/* One entry of a game; def NULL: no game */
struct game_ref {
	const struct game_def *def;
	int entry;
};

static inline bool game_ref_eq(struct game_ref a, struct game_ref b)
{
	return a.def == b.def && (!a.def || a.entry == b.entry);
}

/* Menu entries of g (see game_def.entries) */
int game_entries(const struct game_def *g, bool rescan);
/* Its title in the current language, whether L2 and R2 are the volume */
const char *game_title(struct game_ref g);
bool game_trigger_volume(struct game_ref g, const struct platform *pf);
/* What control c (game_def.label()) does in the game; NULL if not known */
const char *game_control_label(struct game_ref g, int c, const struct platform *pf);
/* ...and that is what the game says it does (a label of its recipe), not
 * the keys bare_app sends for it: game_def.labelled() */
bool game_control_labelled(struct game_ref g, int c, const struct platform *pf);
/* A control by its name in the games' ini files ("a", "l1", "up", "stick",
 * "rstick": bare_app_wine's [keys]), -1 if none */
int game_control_by_name(const char *name);
/* Its name in those files ("a", "l1", "stick"), NULL for the keys bare_app keeps */
const char *game_control_name(int c);
/* A name of the entry that stays the same between runs and builds: 8 hex
 * digits of its id and, for a game found at run time, its name */
#define GAME_KEY_SIZE 9
const char *game_key(struct game_ref g, char buf[GAME_KEY_SIZE]);
/* The name its launch logs go under (game_log.h): its directory's name
 * (monkey1) or, for a game of its own, its id (homm3) */
const char *game_log_name(struct game_ref g, char *buf, size_t size);
/* Its cover picture if the file is there, else NULL */
const char *game_cover(struct game_ref g);
/* "<dir>/cover.png" into buf (dir may be "" for none: NULL) */
const char *game_cover_in(char *buf, size_t size, const char *dir);
enum gp_button game_minimize_button(struct game_ref g, const struct platform *pf);
/* The motion sensor's default for it (on or off) and its counts per degree */
#define GAME_GYRO_COUNTS 10.0f
bool game_gyro(struct game_ref g, float *counts);
/* Its frame limit unless its options choose another, frames a second (0: none) */
int game_fps_limit(struct game_ref g);
/* game_info.gpu_top of the entry */
bool game_gpu_top(struct game_ref g);
/* What a frame limit may be (frames a second), 0 none */
#define GAME_FPS_MIN 10
#define GAME_FPS_MAX 240
/* "fps_limit" of a game's ini: a number of them or none (0); who for the log */
int game_fps_limit_parse(const char *value, const char *who);
/* "gpu" of a game's ini: "top" (game_def.gpu_top) or "auto"; who for the log */
bool game_gpu_parse(const char *value, const char *who);
/* The entry WHAT names: its directory's name (monkey1), its title, its
 * game_key() or, for a game of its own, its id (heroes3); false if none */
bool game_find(const char *what, struct game_ref *out);
/* Its storage (game_def.storage), *st zeroed first; false if not known.
 * Its files only if they are a folder of its own (game_folder_ok()), else
 * "" (no files of its own on the card: a description <root>/<id>.ini, a
 * link): nothing to count, nothing to delete but its saves */
bool game_storage(struct game_ref g, struct game_storage *st);
/*
 * The one guard of a game's own folder on the card (counted, deleted:
 * Settings > Games, Options; the files job checks it again in its thread
 * right before it deletes): path, made real (realpath), must be a folder
 * exactly one level inside one of the games' directories (the native
 * ones, BARE_APP_NATIVE_DIRS, and Wine's, BARE_APP_WINE_GAMES; made real
 * too), not a link, not a mount point, not one of the directories of the
 * card's own (backups, recipes, install, redist, updates: never a game),
 * not "/", /data, /games, not a games' directory nor any above one. false
 * (why in why, logged) if not.
 */
bool game_folder_ok(const char *path, char *why, size_t size);
/* A directory of the games' directories that is the card's own, never a
 * game (backups, recipes, install, redist, updates) */
bool game_dir_reserved(const char *name);
/*
 * The one guard of a game's own saves directory (counted, deleted, backed up
 * and restored by bare-backup through games.json; the files job checks it
 * again in its thread right before it deletes): path (made real as far as
 * it is there) must not be, nor be above, a directory of the system's data
 * or of another kind of game: "/", /data, /games, the data root
 * (BARE_APP_NATIVE_DATA) and in it backups, logs, reports, recipes, updates,
 * battery, hibernate, swap, lost+found, sdk-backup; the Wine prefix
 * (BARE_APP_WINE_PREFIX), its directory and the Wine games' tree beside it;
 * the data directories of the built-in games (game_def.storage of every
 * game of games[] but the native and the Wine ones; not self's own) and
 * the first directory of each of those under the data root (the name a
 * folder of a card's game.ini would take: wine, doom, vcmi, halflife...).
 * Inside the Wine prefix: deeper than drive_c/users/<user>/<one folder>
 * (never the profile, drive_c, Documents whole). Not a link, not a mount
 * point. self: the game_def it is of (NULL: none of the built-in ones).
 */
bool game_saves_ok(const char *path, const struct game_def *self, char *why, size_t size);
/* The game_def of games[] of that id, NULL if none */
const struct game_def *game_def_by_id(const char *id);
/* One more data directory into st (the game's storage callback), cut ones
 * and those past GAME_DATA_MAX left out */
void game_storage_add(struct game_storage *st, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* Why it cannot start into buf; false if nothing is missing */
bool game_missing_text(struct game_ref g, char *buf, size_t size);
/* Nothing it needs is missing: its files are there (the menu shows only these) */
bool game_available(struct game_ref g);
/* A number that changes when the directories of game_def.watch() change:
 * mounted or not, another file system, other names in them. Cheap enough
 * to be read every few seconds (a stat and a readdir each) */
uint32_t game_list_stamp(void);

/*
 * Where bare_app keeps what it says of the games (BARE_APP_RUN, else the
 * platform's game_run_set() gave): games.json, the effective ini files
 * (ini/<folder>.ini); NULL none (nothing written). The recipes' layers
 * (BARE_APP_RECIPES, else the platform's); NULL none.
 */
void game_dirs_set(const char *run, const char *recipes);
const char *game_run_dir(void);
const char *game_recipes(void);
/* The SDK's bare-web deletes the game of this folder now: <run>/deleting/
 * <folder> holds a pid that is alive (the mark it writes for its job) */
bool game_deleting(const char *folder);
/* <run>/ini/<name> into buf, NULL if there is no run directory */
const char *game_effective_ini(const char *name, char *buf, size_t size);
/*
 * <run>/games.json, written anew (a temporary, then renamed): every entry
 * of games[] with its folder (game_log_name()), name, kind (game_def.id),
 * key, directory, files and data (game_def.storage), layer; pid: bare_app's
 * process; running: the game that runs (def NULL none) and its process.
 */
void games_publish(struct game_ref running, int running_pid);
