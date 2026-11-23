#include "battgraph.h"

#define HOUR 3600u

uint32_t battgraph_fixed_span(enum battgraph_zoom z)
{
	static const uint32_t spans[BG_ZOOMS] = {
		[BG_24H] = 24 * HOUR, [BG_12H] = 12 * HOUR, [BG_6H] = 6 * HOUR,
		[BG_3H] = 3 * HOUR, [BG_1H] = HOUR,
	};

	return (unsigned)z < BG_ZOOMS ? spans[z] : 0;
}

static uint32_t kept(const struct battlog_info *in)
{
	return in->now_t > in->hist_from_t ? in->now_t - in->hist_from_t : 0;
}

/* What the zoom spans back from now (the fixed ones their own) */
static uint32_t span_of(enum battgraph_zoom z, const struct battlog_info *in)
{
	if (z == BG_ALL)
		return kept(in);
	if (z == BG_SINCE)
		return in->now_t > in->from_t ? in->now_t - in->from_t : 0;
	return battgraph_fixed_span(z);
}

static bool offered(enum battgraph_zoom z, const struct battlog_info *in)
{
	if (z == BG_ALL)
		return true;
	if (z == BG_SINCE)
		return in->since_full && in->from_t > in->hist_from_t;
	return (unsigned)z < BG_ZOOMS && battgraph_fixed_span(z) < kept(in);
}

void battgraph_reset(struct battgraph *g, const struct battlog_info *in)
{
	g->zoom = offered(BG_SINCE, in) ? BG_SINCE : BG_ALL;
	g->end_t = 0;
}

static enum battgraph_zoom effective(const struct battgraph *g, const struct battlog_info *in)
{
	struct battgraph d;

	if (offered(g->zoom, in))
		return g->zoom;
	battgraph_reset(&d, in);
	return d.zoom;
}

/* A fixed span's end: within the history, now or before */
static uint32_t clamp_end(uint32_t end, uint32_t span, const struct battlog_info *in)
{
	if (!end || end > in->now_t)
		end = in->now_t;
	if (end < in->hist_from_t + span)
		end = in->hist_from_t + span;
	return end;
}

void battgraph_window(const struct battgraph *g, const struct battlog_info *in, struct battgraph_win *w)
{
	enum battgraph_zoom z = effective(g, in);
	uint32_t pred = 0;

	w->span = span_of(z, in);
	w->fixed = battgraph_fixed_span(z) != 0;
	if (w->fixed) {
		w->t1 = clamp_end(g->zoom == z ? g->end_t : 0, w->span, in);
		w->t0 = w->t1 - w->span;
		w->now = w->t1 == in->now_t;
		return;
	}
	w->t0 = in->now_t - w->span;
	w->now = true;
	if (in->remain_min > 0) {	/* as long as the time shown before now at most, an hour at least */
		uint32_t most = w->span > HOUR ? w->span : HOUR;

		pred = (uint32_t)in->remain_min * 60;
		if (pred > most)
			pred = most;
	}
	w->t1 = in->now_t + pred;
	if (w->t1 < w->t0 + HOUR)
		w->t1 = w->t0 + HOUR;
}

/* The zooms offered, the farthest (longest) first; ties in the enum's order */
static int ladder(const struct battlog_info *in, enum battgraph_zoom *out)
{
	int n = 0, i, k;

	for (i = 0; i < BG_ZOOMS; i++) {
		enum battgraph_zoom z = (enum battgraph_zoom)i;

		if (!offered(z, in))
			continue;
		for (k = n; k > 0 && span_of(out[k - 1], in) < span_of(z, in); k--)
			out[k] = out[k - 1];
		out[k] = z;
		n++;
	}
	return n;
}

bool battgraph_zoom(struct battgraph *g, const struct battlog_info *in, int dir)
{
	enum battgraph_zoom l[BG_ZOOMS], z = effective(g, in);
	struct battgraph_win w;
	int n = ladder(in, l), i = 0;
	uint32_t span, mid;

	battgraph_window(g, in, &w);
	while (i < n && l[i] != z)
		i++;
	/* moved back from now: "since the charge" (at now) is not a step closer */
	do
		i += dir > 0 ? 1 : -1;
	while (i >= 0 && i < n && l[i] == BG_SINCE && w.fixed && !w.now);
	if (i < 0 || i >= n)
		return false;
	g->zoom = l[i];
	g->end_t = 0;
	span = battgraph_fixed_span(g->zoom);
	if (span && w.fixed && !w.now) {	/* about the middle of what was shown */
		mid = w.t0 + (w.t1 - w.t0) / 2;
		g->end_t = clamp_end(mid + span / 2, span, in);
		if (g->end_t == in->now_t)
			g->end_t = 0;
	}
	return true;
}

bool battgraph_pan(struct battgraph *g, const struct battlog_info *in, int dir)
{
	struct battgraph_win w;
	uint32_t end;

	battgraph_window(g, in, &w);
	if (!w.fixed || (dir < 0 && w.t0 <= in->hist_from_t) || (dir > 0 && w.now))
		return false;
	g->zoom = effective(g, in);
	end = dir < 0 ? w.t1 - w.span / 2 : w.t1 + w.span / 2;
	end = clamp_end(end, w.span, in);
	g->end_t = end == in->now_t ? 0 : end;
	return true;
}
