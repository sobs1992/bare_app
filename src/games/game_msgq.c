#include "game_msgq.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>

#include "core/log.h"

#define TAG "game"

/* 1 sent, 0 the socket is full, -1 broken */
static int send_one(int sock, const struct game_msg *m)
{
	for (;;) {
		if (send(sock, m, sizeof(*m), MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)sizeof(*m))
			return 1;
		if (errno == EINTR)
			continue;
		return errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS ? 0 : -1;
	}
}

unsigned game_msgq_flush(struct game_msgq *q, int sock)
{
	unsigned i = 0;
	int r = 1;

	while (i < q->n && (r = send_one(sock, &q->m[i])) > 0)
		i++;
	if (r < 0)
		i = q->n;	/* the game is gone: nothing to wait for */
	if (i) {
		memmove(q->m, q->m + i, (q->n - i) * sizeof(q->m[0]));
		q->n -= i;
	}
	if (q->n == 0 && q->dropped) {	/* the episode is over: the next one warns again */
		LOGW(TAG, "input waiting for the game: %u messages were dropped", q->dropped);
		q->dropped = 0;
	}
	return q->n;
}

/* Whether a mouse's move on axis code may be summed into an earlier one
 * of that axis over w: the mouse's other axes and the sticks are not
 * ordered with it; buttons, keys, mouse buttons and the rest are (a click
 * lands where the moves before it, and only those, put the pointer) */
static bool move_passes(const struct game_msg *w, uint8_t code)
{
	return (w->type == GAME_MSG_MOUSE_MOVE && w->code != code) || w->type == GAME_MSG_AXIS;
}

static bool sum_fits(int a, int b)
{
	return a + b >= -32767 && a + b <= 32767;
}

/* A waiting message that m may update instead of waiting after it: a
 * stick's axis anywhere (where it is now); a mouse's move the nearest
 * waiting move of its axis with nothing ordered between them, if the sum
 * fits a message (else it waits after it: nothing of the move is lost) */
static struct game_msg *merge_with(struct game_msgq *q, const struct game_msg *m)
{
	unsigned i;

	if (m->type == GAME_MSG_AXIS) {
		for (i = 0; i < q->n; i++)
			if (q->m[i].type == GAME_MSG_AXIS && q->m[i].code == m->code)
				return &q->m[i];
	} else if (m->type == GAME_MSG_MOUSE_MOVE) {
		for (i = q->n; i-- > 0;) {
			struct game_msg *w = &q->m[i];

			if (w->type == GAME_MSG_MOUSE_MOVE && w->code == m->code)
				return sum_fits(w->value, m->value) ? w : NULL;
			if (!move_passes(w, m->code))
				break;
		}
	}
	return NULL;
}

static void remove_at(struct game_msgq *q, unsigned i)
{
	memmove(q->m + i, q->m + i + 1, (q->n - i - 1) * sizeof(q->m[0]));
	q->n--;
}

/* The queue is full and m adds to nothing in it: a place for m if a
 * mouse's move can give one. First a move summed into the nearest earlier
 * move of its axis over the clicks between them (the pointer is where it
 * was meant to be in the end, a click between them lands off): 1; else,
 * for a press, release or a stick's axis, the newest move given up: 2
 * (lost); a move to come is lost rather than an older one: 0 */
static int make_room(struct game_msgq *q, const struct game_msg *m)
{
	unsigned i, j;

	for (j = q->n; j-- > 0;) {
		if (q->m[j].type != GAME_MSG_MOUSE_MOVE)
			continue;
		for (i = j; i-- > 0;)
			if (q->m[i].type == GAME_MSG_MOUSE_MOVE && q->m[i].code == q->m[j].code) {
				if (!sum_fits(q->m[i].value, q->m[j].value))
					break;
				q->m[i].value = (int16_t)(q->m[i].value + q->m[j].value);
				remove_at(q, j);
				return 1;
			}
	}
	if (m->type == GAME_MSG_MOUSE_MOVE)
		return 0;
	for (j = q->n; j-- > 0;)
		if (q->m[j].type == GAME_MSG_MOUSE_MOVE) {
			remove_at(q, j);
			return 2;
		}
	return 0;
}

static void lost(struct game_msgq *q)
{
	if (q->dropped++ == 0)
		LOGW(TAG, "input waiting for the game: %u messages, more dropped", q->n);
}

bool game_msgq_send(struct game_msgq *q, int sock, const struct game_msg *m)
{
	struct game_msg *w;
	int r;

	if (game_msgq_flush(q, sock) == 0) {
		r = send_one(sock, m);
		if (r)
			return r > 0;
	}
	w = merge_with(q, m);
	if (w && m->type == GAME_MSG_AXIS) {
		w->value = m->value;
		return true;
	}
	if (w) {
		w->value = (int16_t)(w->value + m->value);
		return true;
	}
	if (q->n == GAME_MSGQ_MAX) {
		r = make_room(q, m);
		if (r != 1)
			lost(q);	/* m itself (0) or the move given up (2) */
		if (r == 0)
			return true;
	}
	if (q->n == 0)
		LOGD(TAG, "input waits: the game's socket is full");
	q->m[q->n++] = *m;
	return true;
}
