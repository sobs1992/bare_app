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
 * mouse's move adds to the move waiting last, if that is the same axis
 * (moves on both sides of a click stay apart). Buttons, keys and mouse
 * buttons keep every press and release in their order.
 */
#pragma once

#include <stdbool.h>

#include "game_ipc.h"

#define GAME_MSGQ_MAX 128	/* presses and releases waiting at most */

struct game_msgq {
	struct game_msg m[GAME_MSGQ_MAX];
	unsigned n;		/* waiting */
	unsigned dropped;	/* would not fit (a game that never reads) */
};

/* Sends what waits, then m, or keeps m to send later. False if the
 * socket is gone or broken (the game has ended): nothing is kept then. */
bool game_msgq_send(struct game_msgq *q, int sock, const struct game_msg *m);

/* Sends what waits, as much as the socket takes; the number still waiting */
unsigned game_msgq_flush(struct game_msgq *q, int sock);
