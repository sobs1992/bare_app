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
 * place of the game's last SetCursorPos ("put") and every move sent since
 * (edge_back_sent()). At each put, per axis, the moves sent since the last
 * put ("sent") against what the game did with that axis:
 *   - the put is somewhere else than the last one: the cursor goes on along
 *     that axis (the game passes the moves on), the axis is not held;
 *   - the same place although moves were sent: the game ate them; once
 *     EDGE_BACK_EATEN pixels are eaten in a row, the axis is held, on the
 *     side of the screen's middle the put is on;
 *   - nothing sent: nothing learnt.
 * The first put after a pause (EDGE_BACK_PAUSE_MS without one) only puts the
 * shadow there. The game putting the cursor at the same place
 * EDGE_BACK_IDLE times in a row with nothing sent and no axis held (the
 * stick touched the edge and let go at once): the axis of the last moves
 * sent is held (the other one if that was tried already, without moves of
 * the player in between).
 * A held axis goes N pixels towards the middle in one move once the inputs
 * that move the cursor no longer push it to its side (let go or pushed
 * back): edge_back_tick(). An axis whose moves the game passes on never
 * goes back: the stick against the top edge with its X wobbling does not
 * throw the aim sideways (the first rule, per put, by the shadow, made it
 * do that: the drawn cursor's fractions against Wine's whole pixels).
 * Pure, for tests/test_wine.c.
 */
#ifndef EDGE_BACK_H
#define EDGE_BACK_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#define EDGE_BACK_EATEN 4	/* pixels eaten in a row that make an axis held */
#define EDGE_BACK_PAUSE_MS 250	/* without a put that long: the next one only syncs */
#define EDGE_BACK_IDLE 3	/* the same put this many times, nothing sent: held */

struct edge_back {
	int n;			/* pixels back towards the middle; 0: off */
	int held[2];		/* across, down: the side the game holds the cursor on
				 * (-1 left/top, 1 right/bottom), 0 not held */
	int size[2];		/* the screen */
	bool synced;		/* shadow and last are the game's last put */
	int shadow[2];		/* where Wine has the cursor: last put + moves since */
	int last[2];		/* the last put */
	int eaten[2];		/* pixels eaten in a row */
	int moved[2];		/* the player's moves since the last put */
	int last_axis;		/* the axis of the player's last moves, -1 none */
	int tried;		/* the axis the idle rule held last, -1 none */
	int idle;		/* puts in a row at the same place, nothing sent */
	uint64_t put_ms;	/* the last put's time */
};

static inline void edge_back_init(struct edge_back *e, int n, int width, int height)
{
	*e = (struct edge_back){ .n = n, .size = { width, height }, .last_axis = -1, .tried = -1 };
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
	edge_back_shift(e, dx, dy);
	e->moved[0] += dx;
	e->moved[1] += dy;
	if (dx || dy)
		e->tried = -1;
}

static inline int edge_back_side(const struct edge_back *e, int i, int v)
{
	int mid = e->size[i] / 2;

	return v > mid ? 1 : v < mid ? -1 : 0;
}

/* The game put the cursor at W (SetCursorPos) at NOW_MS, in the pixels of the rows shown */
static inline void edge_back_put(struct edge_back *e, const int w[2], uint64_t now_ms)
{
	int sent[2], i;
	bool same = true;

	if (e->n <= 0)
		return;
	if (abs(e->moved[0]) || abs(e->moved[1]))
		e->last_axis = abs(e->moved[0]) >= abs(e->moved[1]) ? 0 : 1;
	e->moved[0] = e->moved[1] = 0;
	if (!e->synced || now_ms - e->put_ms > EDGE_BACK_PAUSE_MS) {
		e->synced = true;
		e->eaten[0] = e->eaten[1] = 0;
		e->idle = 0;
	} else {
		for (i = 0; i < 2; i++) {
			sent[i] = e->shadow[i] - e->last[i];
			if (w[i] != e->last[i]) {
				same = false;
				e->eaten[i] = 0;
				e->held[i] = 0;
			} else if (sent[i]) {
				e->eaten[i] += abs(sent[i]);
				if (e->eaten[i] >= EDGE_BACK_EATEN && edge_back_side(e, i, w[i]))
					e->held[i] = edge_back_side(e, i, w[i]);
			}
		}
		if (same && !sent[0] && !sent[1] && !e->held[0] && !e->held[1]) {
			if (++e->idle >= EDGE_BACK_IDLE && e->last_axis >= 0) {
				i = e->tried >= 0 ? 1 - e->tried : e->last_axis;
				e->held[i] = edge_back_side(e, i, w[i]);
				e->tried = i;
				e->idle = 0;
			}
		} else {
			e->idle = 0;
		}
	}
	for (i = 0; i < 2; i++)
		e->shadow[i] = e->last[i] = w[i];
	e->put_ms = now_ms;
}

/*
 * A tick: PUSH the inputs moving the cursor now on each axis (their speed,
 * any scale; at rest 0). MOVE gets the move to send (pixels; 0 on an axis
 * not let go); true when there is one. The shadow takes it.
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
		e->eaten[i] = 0;
		any = true;
	}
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
