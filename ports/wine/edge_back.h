/*
 * edge_back (wine.ini [keys] "edge_back = N", with "mouse = relative"): for
 * a game that turns its camera while its cursor is past an edge of its view
 * and puts the cursor back past that edge itself, frame after frame
 * (SetCursorPos). Swashbucklers at sea: its aim stays in the middle half of
 * the screen, past an edge of it the camera turns and the game sets the
 * cursor 7 pixels past that edge every frame, so it turns until one move of
 * more than 7 pixels between two frames brings the cursor back in. A mouse
 * does that with a flick; a stick moves the cursor a few pixels a frame and
 * never got back: the camera turned for ever.
 *
 * The model: the game moving the cursor on an axis (a SetCursorPos away from
 * where the moves had it) to a side of the screen's middle holds it on that
 * side. Once the inputs that move the cursor no longer push it that way (at
 * rest, or pushed back), the cursor goes N pixels towards the middle on that
 * axis in one move, and is no longer held: the camera stops with the stick.
 * Held again if the game puts it back (N too small: the next tick moves it
 * again). Pure, for tests/test_wine.c.
 */
#ifndef EDGE_BACK_H
#define EDGE_BACK_H

#include <stdbool.h>

struct edge_back {
	int n;			/* pixels back towards the middle; 0: off */
	int held[2];		/* across, down: the side the game holds the cursor on
				 * (-1 left/top, 1 right/bottom), 0 not held */
};

/*
 * The game put the cursor at W (SetCursorPos), the moves had it at CUR; the
 * screen SIZE. Both in the same pixels (the rows shown).
 */
static inline void edge_back_put(struct edge_back *e, const int cur[2], const int w[2], const int size[2])
{
	int i;

	if (e->n <= 0)
		return;
	for (i = 0; i < 2; i++) {
		int mid = size[i] / 2, side = w[i] > mid ? 1 : w[i] < mid ? -1 : 0;

		if (w[i] != cur[i] && side)
			e->held[i] = side;
	}
}

/*
 * A tick: PUSH the inputs moving the cursor now on each axis (their speed,
 * any scale; at rest 0). MOVE gets the move to send (pixels; 0 on an axis
 * not let go); true when there is one.
 */
static inline bool edge_back_tick(struct edge_back *e, const float push[2], int move[2])
{
	bool any = false;
	int i;

	for (i = 0; i < 2; i++) {
		move[i] = 0;
		if (e->n <= 0 || !e->held[i] || push[i] * (float)e->held[i] > 0)
			continue;
		move[i] = -e->held[i] * e->n;
		e->held[i] = 0;
		any = true;
	}
	return any;
}

/* A real mouse moved the cursor: its user brings it back himself */
static inline void edge_back_forget(struct edge_back *e)
{
	e->held[0] = e->held[1] = 0;
}

#endif
