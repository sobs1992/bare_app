/*
 * Why a launch of a game failed: its launch log (game_log.h) read against
 * the rules of errors.ini (data/errors.ini says how they are written).
 *
 * For a game that ended by itself (not one the player quit). Its launch
 * failed when it ended with a signal or an exit status other than 0, or
 * when a rule with "crash = yes" matches its log, whatever its status:
 * Wine games and Half-Life end with 0 after a crash. The text is that of
 * the first rule that matches, in the language asked for, else English;
 * a rule without "crash" explains only a launch that failed anyway. With
 * no rule that matches (or no rules, no log) the text is empty: the
 * screen says what the status says.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define GAME_ERROR_TEXT 640
#define GAME_ERROR_CAPTURE 96	/* the "*" of a match, %1 of the text */
#define GAME_ERROR_LINE 256

struct game_error {
	bool failed;
	char rule[32];			/* the rule that matched, "" none */
	char text[GAME_ERROR_TEXT];	/* its text, "" none */
	char arg[GAME_ERROR_CAPTURE];	/* the "*" of its match (%1), "" none */
	char line[GAME_ERROR_LINE];	/* the line of the log it matched (cut), "" none */
};

/* rules: the errors.ini file; log: the launch log; status: the game's
 * waitpid() status; lang: "ru", "en"... */
void game_error_find(const char *rules, const char *log, int status, const char *lang,
		     struct game_error *out);

/* The errors.ini bare_app reads: BARE_APP_ERRORS, else the installed one */
const char *game_error_rules(void);

/*
 * What the device can fix by itself of a failed launch of a Windows game
 * (docs/web-service-plan.md, stage 8): the rule wine-missing-dll (its %1 a
 * library: "game-install heal FOLDER dll NAME" puts it from the card's
 * redist folder into the game's) and card-read-only (its line names a path
 * of the game's folder, /games/FOLDER/... or its copy /data/wine/games/
 * FOLDER/...: "game-install heal FOLDER writable PATH" adds it to the
 * game's layer). false: nothing to fix.
 */
enum game_heal_kind { GAME_HEAL_DLL, GAME_HEAL_WRITABLE };
struct game_heal {
	char folder[128];		/* game_log_name() */
	enum game_heal_kind kind;
	char arg[GAME_ERROR_LINE];
};
bool game_heal_of(const struct game_error *e, const char *folder, bool wine, struct game_heal *out);

/* How "game-install heal" ended (NOTIFY_GAME_HEAL's value): its "fail" codes */
enum game_heal_result {
	GAME_HEAL_FAILED,	/* it failed, or did not run */
	GAME_HEAL_DONE,
	GAME_HEAL_NEED,		/* the library is in no redist folder */
	GAME_HEAL_EXISTS,	/* it is in the game's folder already */
	GAME_HEAL_BUSY,		/* an install or removal runs */
};
