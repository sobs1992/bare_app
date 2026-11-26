#include "session.h"

void stream_session_ask(struct stream_session *s, bool on, uint64_t now_ms)
{
	if (on) {
		s->on = true;
		s->ending = false;
		s->idle = true;
		s->idle_since = now_ms;
	} else if (s->on) {
		s->ending = true;
	}
}

bool stream_session_want(struct stream_session *s, bool setting, int viewers, uint64_t now_ms)
{
	if (!s->on)
		return setting;
	if (viewers > 0) {
		s->idle = false;
		return true;
	}
	if (!s->idle) {
		s->idle = true;
		s->idle_since = now_ms;
	}
	if (s->ending || now_ms - s->idle_since >= STREAM_SESSION_IDLE_MS) {
		s->on = s->ending = false;
		return setting;
	}
	return true;
}
