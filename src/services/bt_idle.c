/*
 * Bluetooth devices left unused (bt_idle.h): the rule.
 */
#include "bt_idle.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

void bt_idle_init(struct bt_idle *s)
{
	memset(s, 0, sizeof(*s));
}

/* Every device counts from mono at the earliest */
static void restart(struct bt_idle *s, uint64_t mono)
{
	for (int i = 0; i < s->n; i++)
		if (s->t[i].since < mono)
			s->t[i].since = mono;
}

void bt_idle_set_timeout(struct bt_idle *s, uint64_t timeout_ms, uint64_t mono)
{
	if (timeout_ms == s->timeout_ms)
		return;
	s->timeout_ms = timeout_ms;
	if (!timeout_ms)
		bt_idle_reset(s);
	else
		restart(s, mono);
}

void bt_idle_reset(struct bt_idle *s)
{
	s->n = 0;
	s->stepped = false;
}

int bt_idle_devs(const struct hal_bt_dev *devs, int n, const struct pad_use *pads, int npads,
		 const char *audio_addr, uint64_t heard_ms, struct bt_idle_dev *out, int max)
{
	int i, j, k = 0;
	bool anon = false;	/* a pad node whose address is not known */

	for (j = 0; j < npads; j++)
		if (!pads[j].addr[0])
			anon = true;
	for (i = 0; i < n && k < max; i++) {
		const struct hal_bt_dev *d = &devs[i];
		struct bt_idle_dev *o = &out[k];

		if (!d->connected || !d->addr[0] || d->kind == HAL_BT_KEYBOARD || d->kind == HAL_BT_MOUSE)
			continue;
		memset(o, 0, sizeof(*o));
		/* a pad only while its use is seen: a node of its address, or of
		 * none known (a gamepad by its kind may be it). A gamepad without
		 * one (no slot left, a game reads its evdev itself, the node not
		 * open yet) is no pad: nobody knows whether it is used */
		for (j = 0; j < npads; j++)
			if (!strcasecmp(pads[j].addr, d->addr))
				o->what |= BT_IDLE_PAD;
		if (d->kind == HAL_BT_GAMEPAD && anon)
			o->what |= BT_IDLE_PAD;
		if (o->what & BT_IDLE_PAD)
			for (j = 0; j < npads; j++)
				if ((!pads[j].addr[0] || !strcasecmp(pads[j].addr, d->addr)) && pads[j].used_ms > o->used_ms)
					o->used_ms = pads[j].used_ms;
		if (d->audio) {
			o->what |= BT_IDLE_AUDIO;
			if (audio_addr && !strcasecmp(audio_addr, d->addr) && heard_ms > o->used_ms)
				o->used_ms = heard_ms;
		}
		if (!o->what)
			continue;
		for (j = 0; j < HAL_BT_ADDR_MAX && d->addr[j]; j++)
			o->addr[j] = (char)toupper((unsigned char)d->addr[j]);
		o->addr[j] = '\0';
		o->busy = d->busy != HAL_BT_IDLE;
		k++;
	}
	return k;
}

static int find(const struct bt_idle *s, const char *addr)
{
	for (int i = 0; i < s->n; i++)
		if (!strcasecmp(s->t[i].addr, addr))
			return i;
	return -1;
}

int bt_idle_step(struct bt_idle *s, const struct bt_idle_dev *devs, int n, bool decide, uint64_t mono,
		 uint64_t boot, char out[][HAL_BT_ADDR_MAX + 1], int max)
{
	struct bt_idle keep;
	int i, k, count = 0;

	if (!s->timeout_ms) {
		bt_idle_reset(s);
		return 0;
	}
	/* slept (the boot clock went on, the monotonic one stood), held, or a
	 * clock that went back (unsigned: a gap as long as can be): what was
	 * counted is no idleness */
	if (s->stepped && (mono - s->last_mono > BT_IDLE_GAP_MS ||
			   boot - s->last_boot > mono - s->last_mono + BT_IDLE_SLEPT_MS))
		restart(s, mono);
	s->stepped = true;
	s->last_mono = mono;
	s->last_boot = boot;

	/* the ones connected now, in their order: the others go */
	keep = *s;
	keep.n = 0;
	for (i = 0; i < n && keep.n < BT_IDLE_MAX; i++) {
		if (!devs[i].what || !devs[i].addr[0] || find(&keep, devs[i].addr) >= 0)
			continue;
		k = find(s, devs[i].addr);
		memcpy(keep.t[keep.n].addr, devs[i].addr, sizeof(keep.t[0].addr));
		/* new: from now (it has just connected, or came back by itself) */
		keep.t[keep.n].since = k >= 0 ? s->t[k].since : mono;
		if (devs[i].busy)
			keep.t[keep.n].since = mono;
		else if (devs[i].used_ms > keep.t[keep.n].since)
			keep.t[keep.n].since = devs[i].used_ms < mono ? devs[i].used_ms : mono;
		if (decide && count < max && mono - keep.t[keep.n].since >= s->timeout_ms) {
			memcpy(out[count++], devs[i].addr, sizeof(out[0]));
			keep.t[keep.n].since = mono;	/* still there a timeout later: told again */
		}
		keep.n++;
	}
	*s = keep;
	return count;
}
