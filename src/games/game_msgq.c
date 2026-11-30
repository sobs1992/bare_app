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
	return q->n;
}

/* A waiting message that m may update instead of waiting after it */
static struct game_msg *merge_with(struct game_msgq *q, const struct game_msg *m)
{
	unsigned i;

	if (m->type == GAME_MSG_AXIS) {
		for (i = 0; i < q->n; i++)
			if (q->m[i].type == GAME_MSG_AXIS && q->m[i].code == m->code)
				return &q->m[i];
	} else if (m->type == GAME_MSG_MOUSE_MOVE && q->n) {
		struct game_msg *last = &q->m[q->n - 1];

		if (last->type == GAME_MSG_MOUSE_MOVE && last->code == m->code)
			return last;
	}
	return NULL;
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
	} else if (w) {
		int v = w->value + m->value;

		w->value = (int16_t)(v < -32767 ? -32767 : v > 32767 ? 32767 : v);
	} else if (q->n < GAME_MSGQ_MAX) {
		if (q->n == 0)
			LOGD(TAG, "input waits: the game's socket is full");
		q->m[q->n++] = *m;
	} else if (q->dropped++ == 0) {
		LOGW(TAG, "input waiting for the game: %u messages, more dropped", q->n);
	}
	return true;
}
