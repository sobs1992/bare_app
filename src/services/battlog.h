/*
 * The battery's history (services/battlog.c): its level, the charge that
 * went in and out of it and what the device did meanwhile, kept since
 * the last full charge as Android does, at most BATTLOG_KEEP_S back.
 *
 * The control thread calls battlog_tick() every few seconds and whenever
 * what the device does changes (a game starts or ends, the screen goes
 * dark): the battery's current read then is taken as the current since
 * the tick before, so the charge is counted (integrated) by bare_app; the
 * drivers here have no charge counter of their own. The time between two
 * ticks goes into an interval, closed into a record (struct battlog_rec)
 * after BATTLOG_REC_S or when the state changes. Time bare_app did not
 * run (the device asleep, off, or bare_app restarted) is a record of its
 * own with the charge from the change of the level.
 *
 * At every record the processes' CPU time (/proc/<pid>/stat) is read: a
 * process's share of the time the CPUs were busy is its share of what the
 * device drew above its floor then. The floor is the lowest mean current
 * of an interval seen off the charger, one with the screen on and one with
 * it dark: what the device draws doing nothing (the screen, the SoC idle).
 * That estimate is the processes' (battlog_info.procs); what the states
 * and games drew (battlog_info.uses) is measured.
 *
 * The records go to "<path>.hist" (appended one by one), the processes'
 * sums to "<path>.procs", read back at battlog_open().
 *
 * Every reading also goes to "<path>.raw" as a line of text (BATTLOG_RAW_HEAD
 * names the fields): the voltage and the current of the same moment, for
 * fitting the battery's model (its capacity, OCV curve and resistance)
 * on a PC. A new one starts when the battery turns full on the charger
 * (the one before kept as "<path>.raw.prev"), so it holds the cycle since
 * the last full charge; or when it outgrows BATTLOG_RAW_MAX.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BATTLOG_KEY 9		/* game_key() and its end */
#define BATTLOG_NAME 16		/* a process's comm and its end */
#define BATTLOG_KEEP_S (48 * 3600)
#define BATTLOG_REC_S 60
#define BATTLOG_RECS 4096	/* records kept at most: 48 h a minute apart, and the changes */
#define BATTLOG_POINTS (BATTLOG_RECS + 1)	/* in battlog_info: all of them and the open one */
#define BATTLOG_USES 16
#define BATTLOG_PROCS 24
#define BATTLOG_LIVE 256	/* the latest readings */
#define BATTLOG_KERNEL "[kernel]"	/* the kernel's threads, all of them */
#define BATTLOG_OTHER "[other]"	/* processes past the ones counted by name */
#define BATTLOG_RAW_MAX (16 << 20)
#define BATTLOG_RAW_HEAD "real_ms,boot_ms,mono_ms,mv,ma,cap,ocv_mv,state,flags,game"

enum battlog_state {
	BATTLOG_MENU,		/* awake, the screen on, no game running */
	BATTLOG_GAME,		/* a game running (its game_key()) */
	BATTLOG_SCREEN_OFF,	/* awake, the screen dark */
	BATTLOG_SLEEP,		/* asleep (suspended, hibernated) */
	BATTLOG_OFF,		/* bare_app not running: off, or restarted */
	BATTLOG_STATES
};

/* battlog_rec.flags */
#define BATTLOG_F_ONLINE 1	/* the charger was in */
#define BATTLOG_F_FULL 2	/* ...and the battery full */
#define BATTLOG_F_LEVEL 4	/* the charge from the change of the level, not the current */

struct battlog_rec {
	uint32_t t;		/* the end: Unix seconds */
	uint32_t dur_s;
	int32_t uah;		/* the charge into the battery, - out of it */
	uint16_t mv;		/* at the end, 0 unknown */
	uint8_t cap;		/* the level at the end, percent, 255 unknown */
	uint8_t state;		/* enum battlog_state */
	uint8_t flags;
	char game[BATTLOG_KEY];	/* the game's key, "" */
};

/* A record of the window as the graph needs it */
struct battlog_point {
	uint32_t t, dur_s;
	uint8_t cap, state, flags;
};

/* What a state or a game drew (BATTLOG_MENU, BATTLOG_GAME + game...) */
struct battlog_use {
	uint8_t state;
	char game[BATTLOG_KEY];
	uint32_t dur_s;
	uint32_t uah;		/* out of the battery off the charger */
};

struct battlog_proc {
	char name[BATTLOG_NAME];	/* comm, BATTLOG_KERNEL, BATTLOG_OTHER */
	uint32_t cpu_s;		/* CPU time off the charger */
	uint32_t uah;		/* the estimate: its share above the floor */
};

struct battlog_sample {
	uint64_t ms;		/* now_ms() */
	int16_t ma;		/* + into the battery */
};

struct battlog_info {
	bool battery;		/* there is one to read */
	int capacity;		/* percent, -1 unknown */
	int ma, mv, mw;		/* now: + into the battery, - out of it */
	int full_mah;		/* what it holds full, 0 unknown */
	bool online, full;
	int nlive;
	struct battlog_sample live[BATTLOG_LIVE];	/* oldest first */
	/*
	 * The points: every record kept, oldest first, from hist_from_t;
	 * the last one is the interval still open, ending at now_t. The
	 * window (the totals below) is points[window...] from from_t: from
	 * the end of the last full charge the battery was taken off the
	 * charger after (since_full), or from the oldest record kept.
	 */
	uint32_t hist_from_t, from_t, now_t;
	bool since_full;
	int npoints, window;
	struct battlog_point points[BATTLOG_POINTS];
	/* in the window, off the charger */
	uint32_t drained_uah;
	uint32_t awake_s, screen_s, sleep_s;
	int remain_min;		/* to empty at the recent rate awake, -1 unknown */
	int nuses;
	struct battlog_use uses[BATTLOG_USES];	/* the most first */
	/* the processes' estimate, since procs_from_t */
	uint32_t procs_from_t;
	uint32_t idle_uah;	/* the floor's part: the screen, the SoC idle */
	int floor_ma, floor_off_ma;	/* the floors, screen on and off; 0 unknown */
	int nprocs;
	struct battlog_proc procs[BATTLOG_PROCS];	/* the most first */
};

/* What the device does now and the clocks, for battlog_tick() */
struct battlog_now {
	uint64_t mono_ms;	/* CLOCK_MONOTONIC: stops while asleep */
	uint64_t boot_ms;	/* CLOCK_BOOTTIME: goes on */
	uint64_t real_ms;	/* CLOCK_REALTIME */
	bool clock_set;		/* the date and time were set since the tick before */
	bool online, full;	/* the charger in, the battery full on it */
	enum battlog_state state;	/* BATTLOG_MENU, _GAME or _SCREEN_OFF */
	const char *game;	/* BATTLOG_GAME's game_key() */
};

struct battlog;

/*
 * root: prefix for /proc and /sys (tests), NULL or "" for the real ones;
 * battery: the battery's power_supply directory, NULL: the first one of
 * type "Battery" under /sys/class/power_supply; path: where the history
 * is kept ("<path>.hist", "<path>.procs", "<path>.raw"), NULL: only in memory. now_s:
 * the Unix time, records older than BATTLOG_KEEP_S are dropped.
 */
struct battlog *battlog_open(const char *root, const char *battery, const char *path, uint32_t now_s);
/* It has a battery to read */
bool battlog_battery(const struct battlog *b);
/* Closes the open interval into a record, keeps the processes' sums */
void battlog_close(struct battlog *b, const struct battlog_now *now);
/* Reads the battery; true if it closed a record */
bool battlog_tick(struct battlog *b, const struct battlog_now *now);
/* The last tick's voltage (mV, 0 unknown) and current (mA, + into the battery); false none yet */
bool battlog_last(const struct battlog *b, int *mv, int *ma);
void battlog_summary(const struct battlog *b, struct battlog_info *out);
/* The records kept, oldest first (tests) */
const struct battlog_rec *battlog_records(const struct battlog *b, int *n);
