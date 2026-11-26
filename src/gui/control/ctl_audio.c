/*
 * Audio: mixer state into CTX_AUDIO, volume and output actions. "Auto"
 * follows the headphone plug: some codecs (the OGA's rk817) leave that to
 * userspace. The plug is the mixer state's jack: the board's switch while
 * there is one (services: platform.jack, the OGU's), else the mixer's own
 * jack control (the OGA's), else none (the speaker). "Speaker" and
 * "Headphones" never follow it. The output and the volumes are kept in the
 * settings file.
 *
 * Three sinks, each with a volume of its own (as a phone has): the speaker
 * ("volume", the one setting of old), the wired headphones
 * ("volume_headphones") and Bluetooth headphones ("volume_bt"); a level
 * missing from the file starts at "volume"'s. The sink heard now (ctx
 * audio.sink) is Bluetooth while there are headphones (the route sends the
 * games' sound there), else the headphones while the codec plays to them,
 * else the speaker. The volume keys and ACT_SET_VOLUME set its level.
 *
 * What always holds once an event or an action has been handled:
 *   - the route's volume is the Bluetooth level (the headphones have no
 *     mixer: the route scales their sound), whether they are there or not,
 *     so they start at theirs;
 *   - the codec's volume (Master) is the level of the sink it plays to,
 *     the speaker or the headphones: Bluetooth coming or going never
 *     touches it;
 *   - while the codec is switched from one to the other its volume is
 *     never above either's: first down to the lower of the two, then the
 *     switch, then the new one's;
 *   - a switch the codec did not take (an error, or it reads back on the
 *     old one) leaves it at the old one's level, once, and is not tried
 *     again for the same output until the plug, the setting or a choice of
 *     the output change it, or SWITCH_RETRY_MS have gone by: every write
 *     to the mixer comes back as a mixer event, so a retry at each one
 *     would never end.
 * Another program changing Master changes the level of the sink the codec
 * plays to (shown, not saved: as before).
 */
#include <string.h>

#include "control.h"
#include "core/bus.h"
#include "core/log.h"
#include "core/util.h"
#include "gui/ctx.h"
#include "gui/notify.h"
#include "services/config.h"
#include "services/services.h"
#ifdef CONFIG_AUDIO_ROUTE
#include "audio/route.h"
#endif

#define TAG "audio"
#define SWITCH_RETRY_MS 2000	/* a switch that failed: tried again after this */

#if defined(CONFIG_AUDIO_ROUTE) && defined(CONFIG_BLUETOOTH)
#define BT_SINK 1	/* Bluetooth headphones can be a sink */
#endif

static const char *const out_names[AUDIO_OUT_COUNT] = { "auto", "speaker", "headphones" };
static const char *const level_keys[AUDIO_SINK_COUNT] = { "volume", "volume_headphones", "volume_bt" };
static const char *const sink_names[AUDIO_SINK_COUNT] = { "speaker", "headphones", "bt" };

static struct {
	int sub, sub_bt;
	enum audio_output output;
	int level[AUDIO_SINK_COUNT];	/* percent */
	bool bt;			/* Bluetooth headphones: the sound goes there */
	bool failed;			/* the switch to failed_route did not take */
	enum hal_audio_route failed_route;
	uint64_t failed_ms;		/* when */
} au;

static enum hal_audio_route wanted_route(const struct hal_mixer_state *m)
{
	switch (au.output) {
	case AUDIO_OUT_SPEAKER:
		return HAL_ROUTE_SPEAKER;
	case AUDIO_OUT_HEADPHONES:
		return HAL_ROUTE_HEADPHONES;
	default:
		return m->has_jack && m->jack ? HAL_ROUTE_HEADPHONES : HAL_ROUTE_SPEAKER;
	}
}

static enum audio_sink sink_of(enum hal_audio_route r)
{
	return r == HAL_ROUTE_HEADPHONES ? AUDIO_SINK_HEADPHONES : AUDIO_SINK_SPEAKER;
}

/* The sink the codec plays to */
static enum audio_sink mixer_sink(const struct hal_mixer_state *m)
{
	return m->has_route ? sink_of(m->route) : AUDIO_SINK_SPEAKER;
}

/* The sink heard now */
static enum audio_sink active(const struct hal_mixer_state *m)
{
	return au.bt ? AUDIO_SINK_BT : mixer_sink(m);
}

static void publish(const struct hal_mixer_state *m)
{
	struct gui_ctx *c = ctx_lock();
	int i;

	c->audio.available = audio_available();
	c->audio.sink = m ? active(m) : AUDIO_SINK_SPEAKER;
	for (i = 0; i < AUDIO_SINK_COUNT; i++)
		c->audio.levels[i] = m ? au.level[i] : -1;
	c->audio.volume = m ? au.level[c->audio.sink] : -1;
	c->audio.can_route = m && m->has_route;
	c->audio.output = au.output;
	c->audio.headphones = m && m->has_route && m->route == HAL_ROUTE_HEADPHONES;
	c->audio.has_jack = m && m->has_jack;
	c->audio.jack = m && m->jack;
	ctx_unlock(CTX_AUDIO);
#ifdef CONFIG_AUDIO_ROUTE
	/* the headphones have no mixer: the route scales their sound */
	if (m)
		route_set_volume(au.level[AUDIO_SINK_BT]);
#endif
}

/* Master to percent; m: what the mixer took. -1: it did not */
static int mixer_put(int percent, struct hal_mixer_state *m)
{
	if (audio_set_volume(percent) < 0 || audio_get(m) < 0) {
		LOGW(TAG, "cannot set volume %d%%", percent);
		return -1;
	}
	return 0;
}

/*
 * The codec should be switched now: it plays elsewhere than it should, and
 * not to where it failed to go just before. It playing where it should
 * forgets a failure (the plug out and in again tries again).
 */
static bool switch_due(const struct hal_mixer_state *m)
{
	enum hal_audio_route r = wanted_route(m);

	if (!m->has_route || m->route == r) {
		au.failed = false;
		return false;
	}
	return !au.failed || au.failed_route != r || now_ms() - au.failed_ms >= SWITCH_RETRY_MS;
}

/*
 * The codec in line with the setting, the plug and the levels: switched
 * where it should play (its volume first down to the lower of the two
 * sinks', so neither is ever louder than its own), then at the level of
 * the sink it plays to (the mixer's own step of it from then on). A switch
 * that did not take: the old one's level back, remembered (switch_due()).
 */
static void sync_mixer(struct hal_mixer_state *m)
{
	enum hal_audio_route r = wanted_route(m);
	enum audio_sink s;

	if (switch_due(m)) {
		int low = MIN(au.level[sink_of(m->route)], au.level[sink_of(r)]), ret;

		LOGI(TAG, "output: %s", r == HAL_ROUTE_HEADPHONES ? "headphones" : "speaker");
		if (m->volume > low)
			mixer_put(low, m);
		ret = audio_set_route(r);
		audio_get(m);
		if (m->route != r) {	/* where it plays, whatever the driver said */
			LOGW(TAG, "cannot switch the output (%s): not tried again for %d s or till it changes",
			     ret < 0 ? "error" : "not taken", SWITCH_RETRY_MS / 1000);
			au.failed = true;
			au.failed_route = r;
			au.failed_ms = now_ms();
		} else {
			au.failed = false;
		}
	}
	s = mixer_sink(m);
	if (m->volume != au.level[s] && mixer_put(au.level[s], m) == 0)
		au.level[s] = m->volume;
}

static void on_mixer(const struct ev *e, void *ud)
{
	struct hal_mixer_state m;

	(void)e;
	(void)ud;
	if (audio_get(&m) < 0)		/* the latest state: events may queue up */
		return;
	if (switch_due(&m)) {
		sync_mixer(&m);		/* a plug change comes here */
	} else if (m.volume >= 0 && m.volume != au.level[mixer_sink(&m)]) {
		/* somebody else set it: the level of the sink it plays to */
		LOGI(TAG, "volume %d%% (%s) from outside", m.volume, sink_names[mixer_sink(&m)]);
		au.level[mixer_sink(&m)] = m.volume;
	}
	publish(&m);
}

#ifdef BT_SINK
/* Bluetooth headphones come or go: the route has their level already,
 * Master stays the speaker's or the wired headphones' */
static void on_bt(const struct ev *e, void *ud)
{
	struct hal_mixer_state m;
	bool bt = e->u.bt.audio.present;

	(void)ud;
	if (bt == au.bt)
		return;
	au.bt = bt;
	LOGI(TAG, "Bluetooth headphones %s", bt ? "in use" : "gone");
	if (audio_available() && audio_get(&m) == 0)
		publish(&m);
}
#endif

static int audio_init(const struct control_env *env)
{
	struct hal_mixer_state m;
	const char *out = config_get("audio_out");
	int vol = config_get_int("volume", -1), i;

	(void)env;
	memset(&au, 0, sizeof(au));
	au.output = AUDIO_OUT_AUTO;
	for (i = 0; out && i < AUDIO_OUT_COUNT; i++)
		if (!strcmp(out, out_names[i]))
			au.output = i;
	au.sub = bus_subscribe(EV_MIXER_CHANGED, on_mixer, NULL);
	if (au.sub <= 0)
		return -1;
#ifdef BT_SINK
	au.sub_bt = bus_subscribe(EV_BT_STATUS, on_bt, NULL);
	if (au.sub_bt <= 0)
		return -1;
#endif
	if (!audio_available() || audio_get(&m) < 0) {
		publish(NULL);
		return 0;
	}
	/* the speaker's: the setting, else what the mixer has; the others
	 * start at it, kept from their first start on when it was set */
	au.level[AUDIO_SINK_SPEAKER] = CLAMP(vol >= 0 ? vol : m.volume, 0, 100);
	for (i = AUDIO_SINK_SPEAKER + 1; i < AUDIO_SINK_COUNT; i++) {
		au.level[i] = CLAMP(config_get_int(level_keys[i], au.level[AUDIO_SINK_SPEAKER]), 0, 100);
		if (vol >= 0 && !config_get(level_keys[i]))
			config_set_int(level_keys[i], au.level[i]);
	}
	sync_mixer(&m);
	publish(&m);
	return 0;
}

/* The next multiple of the step up or down: levels stay on the slider's marks */
static int step_target(int volume, int delta)
{
	int n = delta < 0 ? -delta : delta;

	return delta > 0 ? (volume / n + 1) * n : ((volume + n - 1) / n - 1) * n;
}

/*
 * One sink's level. dir 0: as asked (a slider). dir +1/-1 (volume keys):
 * the mixer reads back to the nearest of its own steps, which may not move
 * at all, so go further until the level does, and show it. Only the sink
 * the codec plays to goes to the mixer (the other one gets it when the
 * codec is switched to it); Bluetooth's is the route's (publish()).
 */
static void set_level(enum audio_sink s, int percent, int dir, struct hal_mixer_state *m)
{
	int from = au.level[s];

	percent = CLAMP(percent, 0, 100);
	if (s != AUDIO_SINK_BT && s == mixer_sink(m)) {
		for (;; percent += dir) {
			if (mixer_put(percent, m) < 0)
				return;
			if (!dir || (dir > 0 ? m->volume > from : m->volume < from) || percent <= 0 ||
			    percent >= 100)
				break;
		}
		percent = m->volume;	/* what the mixer really took */
	}
	au.level[s] = percent;
	publish(m);
	config_set_int(level_keys[s], percent);
	if (s != active(m))
		return;		/* not heard now: no click at another's level */
	sound_play(SOUND_VOLUME);	/* hear the new level */
	if (dir)
		gui_notify_post(NOTIFY_VOLUME, NOTIFY_VOLUME_ARG(s, percent));
}

static void audio_action(const struct gui_action *a)
{
	struct hal_mixer_state m;
	enum audio_sink s;

	if (!audio_available() || audio_get(&m) < 0)
		return;
	s = active(&m);
	switch (a->type) {
	case ACT_SET_VOLUME:
		set_level(s, a->arg, 0, &m);
		break;
	case ACT_VOLUME_STEP:
		if (a->arg)
			set_level(s, step_target(au.level[s], a->arg), a->arg > 0 ? 1 : -1, &m);
		break;
	case ACT_SET_SINK_VOLUME:
		if (ACT_SINK_VOLUME_SINK(a->arg) < AUDIO_SINK_COUNT)
			set_level(ACT_SINK_VOLUME_SINK(a->arg), ACT_SINK_VOLUME_PERCENT(a->arg), 0, &m);
		break;
	case ACT_SET_AUDIO_OUT:
		if (a->arg < 0 || a->arg >= AUDIO_OUT_COUNT)
			break;
		au.output = a->arg;
		config_set("audio_out", out_names[au.output]);
		au.failed = false;	/* chosen: tried at once */
		sync_mixer(&m);
		publish(&m);
		break;
	default:
		break;
	}
}

static void audio_deinit(void)
{
	bus_unsubscribe(au.sub);
	if (au.sub_bt > 0)
		bus_unsubscribe(au.sub_bt);
}

const struct control_ops ctl_audio = {
	.name = "audio",
	.init = audio_init,
	.on_action = audio_action,
	.deinit = audio_deinit,
};
