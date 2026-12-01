/*
 * edge_back (wine.ini [keys] "edge_back = N", with "mouse = relative"): for
 * a game that turns its camera while its cursor is past an edge of its view
 * and puts the cursor back past that edge itself, frame after frame
 * (SetCursorPos). Swashbucklers at sea: its aim stays in the middle half of
 * the screen, past an edge of it the camera turns and the game sets the
 * cursor 7 pixels past that edge every frame (and the other coordinate where
 * the cursor is), so it turns until one move of more than 7 pixels between
 * two frames brings the cursor back in. A mouse does that with a flick; a
 * stick moves the cursor a few pixels a frame and never got back: the camera
 * turned for ever.
 *
 * The model. A shadow of where Wine has the cursor, in whole pixels: the
 * place of the game's last SetCursorPos ("put") and every move sent since,
 * the player's (edge_back_sent()) and its own jumps back. Only the player's
 * moves are evidence ("moved", per axis, since the last put, and which
 * ways they went, this interval and the one before). At each put W, per
 * axis, with P the last put, S the shadow and SIDE the side of W from the
 * screen's middle:
 *   A. the game put the cursor further out than the shadow, (W - S) * SIDE
 *      > 0, and no move of the player's went towards the middle this
 *      interval nor the one before (and some went out): the cursor crossed
 *      the edge by less than the game's 7 pixels and the game pressed it on
 *      to them; a late read of the game's cannot look like that. Held at
 *      once (also on the first put after a pause: an edge is crossed so);
 *   B. moves sent and the put where the last one was: the game ate them;
 *      EDGE_BACK_RUN (3) such puts in a row (puts with nothing sent between
 *      do not break the run) hold the axis. Not 2: a free axis's moves
 *      wobbling around 0 are eaten twice in a row by late reads now and then
 *      (in the test's model 93 jumps of a free axis in 72 minutes, 0 at 3);
 *   C. a put somewhere else than the last one, not A: the axis goes on, it
 *      is not held, the run is over;
 *   D. nothing sent and the same put: nothing learnt.
 * A held axis goes back in once the inputs that move the cursor no longer
 * push it to its side (let go or pushed back): edge_back_tick(), one move to
 * N pixels in from where the game put it, on the first tick after a put (a
 * move sent while the game's frame has read the cursor and not yet put it
 * is undone by that put). The jump uses the evidence up; one made while
 * pushed back blocks the axis till that push ends. So a game that keeps the
 * cursor anywhere without looking at the moves gets at most one jump an
 * axis per gesture of the player's, and nothing without one. An axis whose
 * moves the game passes on is never held: the stick against the top edge
 * with its X wobbling does not throw the aim sideways.
 * Not seen: a cursor taken 7 pixels or more past the edge in one frame and
 * let go at once (neither pressed on, A, nor eaten, B), and any first touch
 * before the game's first put (or a real mouse's move): the shadow is not
 * known yet. The camera turns till the player's next move along that axis,
 * which is eaten and frees it. The first put after a pause
 * (EDGE_BACK_PAUSE_MS without one) ends a run.
 * Pure, for tests/test_wine.c.
 */
#ifndef EDGE_BACK_H
#define EDGE_BACK_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#define EDGE_BACK_RUN 3		/* puts in a row that ate moves: held */
#define EDGE_BACK_PAUSE_MS 250	/* without a put that long: the run is over */

struct edge_back {
	int n;			/* pixels back towards the middle; 0: off */
	int held[2];		/* across, down: the side the game holds the cursor on
				 * (-1 left/top, 1 right/bottom), 0 not held */
	int size[2];		/* the screen */
	bool synced;		/* shadow and last are the game's last put */
	int shadow[2];		/* where Wine has the cursor: last put + moves since */
	int last[2];		/* the last put */
	int run[2];		/* puts in a row that ate the player's moves */
	int moved[2];		/* the player's moves since the last put */
	bool went[2][2];	/* since the last put: some move of the player's
				 * [axis][0] to the left/top, [axis][1] the other way */
	bool went_prev[2][2];	/* the same between the two puts before */
	int spent[2];		/* a jump made while pushed back that way (-1, 1),
				 * till that push ends; 0 none */
	bool fresh;		/* a put since the last tick */
	uint64_t put_ms;	/* the last put's time */
};

static inline void edge_back_init(struct edge_back *e, int n, int width, int height)
{
	*e = (struct edge_back){ .n = n, .size = { width, height } };
}

static inline int edge_back_clamp(int v, int size)
{
	return v < 0 ? 0 : v > size - 1 ? size - 1 : v;
}

static inline void edge_back_shift(struct edge_back *e, int dx, int dy)
{
	e->shadow[0] = edge_back_clamp(e->shadow[0] + dx, e->size[0]);
	e->shadow[1] = edge_back_clamp(e->shadow[1] + dy, e->size[1]);
}

/* A move of the player's sent to the game (the sticks, the D-pad, ctl) */
static inline void edge_back_sent(struct edge_back *e, int dx, int dy)
{
	if (e->n <= 0)
		return;
	edge_back_shift(e, dx, dy);
	e->moved[0] += dx;
	e->moved[1] += dy;
	if (dx)
		e->went[0][dx > 0] = true;
	if (dy)
		e->went[1][dy > 0] = true;
}

static inline int edge_back_side(const struct edge_back *e, int i, int v)
{
	int mid = e->size[i] / 2;

	return v > mid ? 1 : v < mid ? -1 : 0;
}

/* No move of the player's on axis I towards the middle from SIDE this
 * interval nor the one before, and some move away from it */
static inline bool edge_back_pressed(const struct edge_back *e, int i, int side)
{
	int in = side < 0, out = side > 0;

	return !e->went[i][in] && !e->went_prev[i][in] && (e->went[i][out] || e->went_prev[i][out]);
}

/* The game put the cursor at W (SetCursorPos) at NOW_MS, in the pixels of the rows shown */
static inline void edge_back_put(struct edge_back *e, const int w[2], uint64_t now_ms)
{
	bool pause = now_ms - e->put_ms > EDGE_BACK_PAUSE_MS;
	int i, k;

	if (e->n <= 0)
		return;
	if (!e->synced)
		e->run[0] = e->run[1] = e->held[0] = e->held[1] = 0;
	for (i = 0; i < 2 && e->synced; i++) {
		int side = edge_back_side(e, i, w[i]);

		if (pause) {
			e->run[i] = 0;
			e->went_prev[i][0] = e->went_prev[i][1] = false;
		}
		if (side && !e->spent[i] && (w[i] - e->shadow[i]) * side > 0 && edge_back_pressed(e, i, side)) {
			e->held[i] = side;			/* A: pressed on */
			e->run[i] = 0;
		} else if (e->spent[i]) {
			e->held[i] = 0;				/* the push that jumped */
			e->run[i] = 0;
		} else if (w[i] != e->last[i]) {
			e->held[i] = 0;				/* C: goes on */
			e->run[i] = 0;
		} else if (e->moved[i] && !pause) {		/* B: eaten */
			if (++e->run[i] >= EDGE_BACK_RUN)
				e->held[i] = side;	/* 0 in the middle */
		}						/* D: nothing learnt */
	}
	for (i = 0; i < 2; i++) {
		for (k = 0; k < 2; k++) {
			e->went_prev[i][k] = e->synced && e->went[i][k];
			e->went[i][k] = false;
		}
		e->moved[i] = 0;
		e->shadow[i] = e->last[i] = w[i];
	}
	e->synced = true;
	e->fresh = true;
	e->put_ms = now_ms;
}

/*
 * A tick at NOW_MS: PUSH the inputs moving the cursor now on each axis
 * (their speed, any scale; at rest 0). MOVE gets the move to send (pixels;
 * 0 on an axis not let go); true when there is one. The jump waits for the
 * tick after a put: sent while the game's frame has read the cursor and not
 * yet put it, its put would undo the jump. The shadow takes it, the
 * evidence of that axis is used up. Held with no put for
 * EDGE_BACK_PAUSE_MS: the game no longer holds it.
 */
static inline bool edge_back_tick(struct edge_back *e, const float push[2], uint64_t now_ms, int move[2])
{
	bool any = false;
	int i;

	for (i = 0; i < 2; i++) {
		move[i] = 0;
		if (e->spent[i] && push[i] * (float)e->spent[i] <= 0)
			e->spent[i] = 0;	/* that push is over */
		if (e->held[i] && now_ms - e->put_ms > EDGE_BACK_PAUSE_MS)
			e->held[i] = 0;
		if (e->n <= 0 || !e->held[i] || push[i] * (float)e->held[i] > 0 || !e->fresh)
			continue;
		e->spent[i] = push[i] < 0 ? -1 : push[i] > 0;
		/* to N in from where the game put it (the cursor may be further
		 * out by the moves since), never out */
		move[i] = e->last[i] - e->held[i] * e->n - e->shadow[i];
		if (move[i] * e->held[i] > 0)
			move[i] = 0;
		any |= move[i] != 0;
		e->held[i] = 0;
		e->run[i] = 0;
		e->moved[i] = 0;
		e->went[i][0] = e->went[i][1] = false;
		e->went_prev[i][0] = e->went_prev[i][1] = false;
	}
	e->fresh = false;
	if (any)
		edge_back_shift(e, move[0], move[1]);
	return any;
}

static inline bool edge_back_holding(const struct edge_back *e)
{
	return e->held[0] || e->held[1];
}

/* A real mouse moved the cursor: its user brings it back himself */
static inline void edge_back_forget(struct edge_back *e)
{
	e->held[0] = e->held[1] = 0;
	e->synced = false;
}

#endif
