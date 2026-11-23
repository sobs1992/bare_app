/*
 * The log of one launch of a game: what the game prints (its stdout and
 * stderr, each line with the seconds since the start), between a head
 * (the game, its program, its variables, the time) and a foot (how it
 * ended and after how long, what the kernel said meanwhile). It is
 * <dir>/<name>/1.log; the two launches before it are 2.log and 3.log.
 *
 * A game that prints a lot keeps its first GAME_LOG_HEAD bytes and its
 * last GAME_LOG_TAIL ones, with a line saying how much was left out in
 * between. The end is written out again every GAME_LOG_FLUSH_MS while
 * the game prints, so a device that hangs keeps most of it.
 *
 * A thread of its own reads the game's pipe. game_log_close() waits for
 * what the game printed before it ended (the pipe stays open while what
 * the game started lives on: wineserver), then adds the foot.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define GAME_LOG_HEAD (128 * 1024)
#define GAME_LOG_TAIL (128 * 1024)
#define GAME_LOG_FLUSH_MS 5000
#define GAME_LOG_KERNEL (32 * 1024)	/* the kernel's last lines kept for the foot */
#define GAME_LOG_KEEP 3			/* launches kept: 1.log .. 3.log */

/* What a launch is logged as (game_spawn.log) */
struct game_log_req {
	const char *dir;	/* the logs' directory ("~/" = $HOME) */
	const char *name;	/* its subdirectory: the game's directory's name or id */
	const char *title;	/* for the head */
	const char *key;	/* game_key(), for the head */
};

struct game_log;

/* Turns the older logs over and starts 1.log with the head; NULL (logged)
 * if it cannot: the game then prints to our own stderr */
struct game_log *game_log_open(const struct game_log_req *r, const char *path,
			       char *const *argv, const char *const *env, const char *dir);
/* The pipe's end the game writes to (its stdout and stderr) */
int game_log_fd(const struct game_log *l);
/* The game was started (or could not be): our copy of that end goes */
void game_log_started(struct game_log *l);
/* The game has ended with this waitpid() status, stopped by us (SIGTERM
 * from bare_app: the player quit) or by itself: the foot, then closed */
void game_log_close(struct game_log *l, int status, bool stopped);

/* <dir>/<name>/<n>.log into buf (n 1 the last launch); false if it does
 * not fit or there is none */
bool game_log_path(const char *dir, const char *name, int n, char *buf, size_t size);

/* The log game_log_open() started last, "" none since game_log_forget():
 * whether a launch that failed got as far as a log of its own */
const char *game_log_last(void);
void game_log_forget(void);

/* The end of a log for a screen: the last size - 1 bytes of what the game
 * printed and the foot, from a line on; false if it cannot be read */
bool game_log_tail(const char *path, char *buf, size_t size);
