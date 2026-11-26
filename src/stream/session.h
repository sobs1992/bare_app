/*
 * The stream started for a while, not by the setting: the web service's
 * check of a game asks for it ("stream on" on bare_app's FIFO,
 * view_ctl.c) to show it in a browser, without the user's setting
 * `stream` written. It runs while the setting says so, or while the
 * session lasts:
 *   - "stream on" starts it (again), the time without players counted
 *     from then;
 *   - it ends after STREAM_SESSION_IDLE_MS without a player (nobody came,
 *     the last one left);
 *   - "stream off" ends it once nobody plays (at once if nobody does: a
 *     second browser or a VLC that plays keeps it until they go).
 * The setting on: the session changes nothing.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define STREAM_SESSION_IDLE_MS 60000

struct stream_session {
	bool on;
	bool ending;		/* "stream off": ends once nobody plays */
	bool idle;		/* nobody plays, since idle_since */
	uint64_t idle_since;
};

void stream_session_ask(struct stream_session *s, bool on, uint64_t now_ms);
/* The stream should run: the setting, or the session, which ends here when
 * its time is up (viewers: the players now) */
bool stream_session_want(struct stream_session *s, bool setting, int viewers, uint64_t now_ms);
