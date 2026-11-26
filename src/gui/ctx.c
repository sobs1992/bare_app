#include "ctx.h"

#include <pthread.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

static struct {
	pthread_mutex_t lock;
	struct gui_ctx live;
	uint32_t dirty;
	int fd;
} cx = { .lock = PTHREAD_MUTEX_INITIALIZER, .fd = -1 };

int ctx_init(void)
{
	memset(&cx.live, 0, sizeof(cx.live));
	cx.live.power.capacity = -1;
	cx.live.audio.volume = -1;
	for (int i = 0; i < AUDIO_SINK_COUNT; i++)
		cx.live.audio.levels[i] = -1;
	cx.live.nav.stack[0] = SCREEN_HOME;
	cx.live.nav.depth = 1;
	cx.dirty = CTX_ALL;	/* the first snapshot sees everything */
	cx.fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	return cx.fd < 0 ? -1 : 0;
}

void ctx_deinit(void)
{
	if (cx.fd >= 0)
		close(cx.fd);
	cx.fd = -1;
}

struct gui_ctx *ctx_lock(void)
{
	pthread_mutex_lock(&cx.lock);
	return &cx.live;
}

void ctx_unlock(uint32_t changed)
{
	uint64_t one = 1;
	bool wake = changed && !cx.dirty;

	cx.dirty |= changed;
	pthread_mutex_unlock(&cx.lock);
	if (wake && write(cx.fd, &one, sizeof(one)) < 0) {
		/* the counter cannot overflow here; nothing to do */
	}
}

uint32_t ctx_snapshot(struct gui_ctx *snap)
{
	uint32_t changed;

	pthread_mutex_lock(&cx.lock);
	changed = cx.dirty;
	if (changed)
		*snap = cx.live;
	cx.dirty = 0;
	pthread_mutex_unlock(&cx.lock);
	return changed;
}

int ctx_fd(void)
{
	return cx.fd;
}

void ctx_ack(void)
{
	uint64_t v;

	if (read(cx.fd, &v, sizeof(v)) < 0) {
		/* EAGAIN: nothing pending */
	}
}

const struct gp_remap *ctx_controls(const struct gui_ctx *c, const char *game)
{
	int i;

	for (i = 0; c && game && i < c->settings.ncontrols; i++)
		if (!strcmp(c->settings.controls[i].game, game))
			return &c->settings.controls[i].map;
	return NULL;
}

static const struct game_options *options_of(const struct gui_ctx *c, const char *game)
{
	int i;

	for (i = 0; c && game && i < c->settings.noptions; i++)
		if (!strcmp(c->settings.options[i].game, game))
			return &c->settings.options[i];
	return NULL;
}

int ctx_fps_limit(const struct gui_ctx *c, const char *game, int game_default)
{
	const struct game_options *o = options_of(c, game);

	return o && o->fps_limit != GAME_OPTION_DEFAULT ? o->fps_limit : game_default;
}

bool ctx_fps_limit_own(const struct gui_ctx *c, const char *game)
{
	const struct game_options *o = options_of(c, game);

	return o && o->fps_limit != GAME_OPTION_DEFAULT;
}

void saves_wait_begin(struct saves_wait *w, const struct gui_ctx *c, enum saves_state want)
{
	w->want = want;
	w->seq = c->saves.seq + 1;
	w->busy_seq = c->saves.busy_seq + 1;
	w->refused = false;
}

enum saves_step saves_wait_step(struct saves_wait *w, const struct gui_ctx *c, const char *folder)
{
	bool running = c->saves.state == SAVES_LISTING || c->saves.state == SAVES_RESTORING;
	bool mine = !strcmp(c->saves.folder, folder);

	if (!w->want)
		return SAVES_STEP_WAIT;
	if (!w->refused && c->saves.busy_seq >= w->busy_seq && !strcmp(c->saves.busy_folder, folder))
		w->refused = true;
	if (!w->refused || (running && mine)) {
		if (running && mine)	/* the folder's own: its end answers */
			w->want = c->saves.state;
		w->refused = false;
		/* an end of the folder's other kind is an earlier one's */
		if (!mine || running || c->saves.seq < w->seq || c->saves.restore != (w->want == SAVES_RESTORING))
			return SAVES_STEP_WAIT;
		w->want = SAVES_IDLE;
		return SAVES_STEP_DONE;
	}
	if (running)
		return SAVES_STEP_OTHER;
	if (mine && c->saves.seq >= w->seq) {	/* the folder's one ended before it was seen */
		w->want = SAVES_IDLE;
		return SAVES_STEP_DONE;
	}
	return SAVES_STEP_ASK;
}
