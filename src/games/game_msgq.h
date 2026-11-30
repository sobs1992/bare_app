/*
 * What bare_app sends a game (buttons, sticks, keys, a mouse) that the
 * game's socket did not take yet. A SOCK_SEQPACKET pair holds about 280
 * messages (the socket's send buffer, 6 bytes each with their overhead);
 * a game that reads nothing for a while (a level loading) fills it with
 * the sticks' moves, and send() says EAGAIN. Dropping a message there
 * lost a release for good (a button held on in the game) or a stick's
 * last position (it went on pushing).
 *
 * Messages that the socket refused wait here, in order, and go before
 * anything newer. A stick's axis already waiting takes the newer value
 * in place (the game wants where the stick is, not where it was); a
 * mouse's move (a USB mouse's: X, then Y) adds to the nearest waiting
 * move of the same axis if only the other axes (or sticks) are between
 * them: moves on both sides of a click, a key or a button stay apart, and
 * the sum moved is kept (a sum past a message's range waits as a second
 * move). Buttons, keys and mouse buttons keep every press and release in
 * their order. With the queue full, moves make the room: one summed into
 * the nearest earlier move of its axis over the clicks between them, else
 * the newest given up; a press or release is lost only when no move is
 * waiting. What is lost is warned of once an episode (until the queue is
 * empty again).
 */
#pragma once

#include <stdbool.h>

#include "game_ipc.h"

#define GAME_MSGQ_MAX 128	/* presses and releases waiting at most */

struct game_msgq {
	struct game_msg m[GAME_MSGQ_MAX];
	unsigned n;		/* waiting */
	unsigned dropped;	/* lost in this episode (a game that reads nothing for long) */
};

/* Sends what waits, then m, or keeps m to send later. False if the
 * socket is gone or broken (the game has ended): nothing is kept then. */
bool game_msgq_send(struct game_msgq *q, int sock, const struct game_msg *m);

/* Sends what waits, as much as the socket takes; the number still waiting */
unsigned game_msgq_flush(struct game_msgq *q, int sock);
