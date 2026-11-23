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

struct game_error {
	bool failed;
	char rule[32];			/* the rule that matched, "" none */
	char text[GAME_ERROR_TEXT];	/* its text, "" none */
};

/* rules: the errors.ini file; log: the launch log; status: the game's
 * waitpid() status; lang: "ru", "en"... */
void game_error_find(const char *rules, const char *log, int status, const char *lang,
		     struct game_error *out);

/* The errors.ini bare_app reads: BARE_APP_ERRORS, else the installed one */
const char *game_error_rules(void);
