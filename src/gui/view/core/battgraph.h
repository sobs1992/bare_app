/*
 * The window of the battery screen's level graph over the history kept
 * (services/battlog.h): how much of it is shown and where it ends. No
 * toolkit here: screens/battery.c draws it, the tests drive it.
 *
 * The zooms, the farthest first (ordered by their span, the one of
 * BG_SINCE moves with the time since the charge):
 *
 *   BG_ALL    everything kept (BATTLOG_KEEP_S at most) and the time left
 *   BG_SINCE  since the last full charge and the time left: the window of
 *             battlog_info (from_t), as Android shows it; the default
 *   BG_24H... that long, ending now or earlier (end_t): these move along
 *             the history (battgraph_pan), the others are where they are
 *
 * A zoom is offered only when it shows something the others do not: a
 * span shorter than everything kept, BG_SINCE only after a full charge
 * (else its window is everything). The time left (battlog_info.remain_min)
 * is drawn after now as long as the time shown before it at most, an hour
 * at least, in BG_ALL and BG_SINCE only.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "services/battlog.h"

enum battgraph_zoom {
	BG_ALL, BG_SINCE, BG_24H, BG_12H, BG_6H, BG_3H, BG_1H,
	BG_ZOOMS
};

struct battgraph {
	enum battgraph_zoom zoom;
	uint32_t end_t;		/* the end of a fixed span; 0: now, following it */
};

struct battgraph_win {
	uint32_t t0, t1;	/* shown: t1 past now_t with the time left */
	uint32_t span;		/* the zoom's own: t1 - t0 for a fixed one */
	bool fixed;		/* a fixed span: it moves (battgraph_pan) */
	bool now;		/* it ends at now_t (and the time left after it) */
};

/* The default zoom for this history: BG_SINCE after a full charge, else BG_ALL */
void battgraph_reset(struct battgraph *g, const struct battlog_info *in);
/* The window shown (a zoom not offered any more falls back to the default) */
void battgraph_window(const struct battgraph *g, const struct battlog_info *in, struct battgraph_win *w);
/* dir +1 closer (a shorter span), -1 farther: false if there is none.
 * A fixed span keeps the middle of what was shown, or follows now; moved
 * back from now, the steps skip BG_SINCE (it is at now) */
bool battgraph_zoom(struct battgraph *g, const struct battlog_info *in, int dir);
/* dir -1 earlier, +1 later, by half the span; false if it cannot move */
bool battgraph_pan(struct battgraph *g, const struct battlog_info *in, int dir);
/* The zoom's own span: a fixed one's, else 0 */
uint32_t battgraph_fixed_span(enum battgraph_zoom z);
