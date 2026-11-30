/*
 * The first-input nudge (bare_app_wine's sync_tick()): a game that draws its
 * own pointer and hides Windows' cursor does so only once a mouse message
 * comes; until then the screen showed Windows' arrow in the middle beside
 * the game's own pointer (Tales of Monkey Island; Swashbucklers' main menu:
 * "the Windows cursor is seen until the stick is touched, it annoys"). Until
 * the first input the pointer is moved a pixel and back every second. With
 * "mouse = relative" that had to be two moves (+-1, then back): the places
 * it sent were dropped there (only clicks and the wheel go as places), so
 * such a game kept Windows' arrow. Pure, for tests/test_wine.c.
 */
#ifndef NUDGE_H
#define NUDGE_H

#include <stdbool.h>

struct nudge_step {
	bool relative;		/* x, y a move; else a place */
	int x, y;
};

/* The two steps of a nudge for the pointer at PX, PY */
static inline int nudge_steps(bool relative, int px, int py, struct nudge_step s[2])
{
	int d = px > 0 ? -1 : 1;

	if (relative) {
		s[0] = (struct nudge_step){ true, d, 0 };
		s[1] = (struct nudge_step){ true, -d, 0 };
	} else {
		s[0] = (struct nudge_step){ false, px + d, py };
		s[1] = (struct nudge_step){ false, px, py };
	}
	return 2;
}

#endif
