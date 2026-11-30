/*
 * The magnifier's geometry at a zoom of wine.ini's "zoom" (bare_app_wine's
 * "magnify" button): what part of the Windows screen it shows, where in
 * bare_app's frame, how it follows the cursor, and the frame's pixels back
 * to the screen's (a click where a screenshot shows a thing). No state, no
 * I/O: tests/test_wine.c takes it too.
 *
 * Screen: the rows shown of the Windows screen (mode_w x rows). Its usual
 * show: dst_w x dst_h of the frame (fw x fh). Zoom Z times that show: the
 * screen's pixels Z times as big as usually shown, as much of the screen as
 * fills the frame (all of it along an axis it does not fill, centred
 * there). Z = 1 is the usual show itself.
 */
#ifndef BARE_APP_WINE_VIEW_H
#define BARE_APP_WINE_VIEW_H

#include <math.h>

struct zoom_view {
	float sx, sy;		/* frame pixels a screen pixel */
	float w, h;		/* the part of the screen shown, in its pixels */
	int out_x, out_y;	/* where it goes in the frame */
	int out_w, out_h;
};

/* The view at ZOOM (> 0) of the usual show DST_W x DST_H */
static inline void zoom_size(float zoom, int mode_w, int rows, int fw, int fh, int dst_w, int dst_h,
			     struct zoom_view *z)
{
	z->sx = zoom * (float)dst_w / (float)mode_w;
	z->sy = zoom * (float)dst_h / (float)rows;
	z->w = fminf((float)mode_w, (float)fw / z->sx);
	z->h = fminf((float)rows, (float)fh / z->sy);
	z->out_w = (int)lrintf(z->w * z->sx);
	z->out_h = (int)lrintf(z->h * z->sy);
	if (z->out_w > fw)
		z->out_w = fw;
	if (z->out_h > fh)
		z->out_h = fh;
	z->out_x = (fw - z->out_w) / 2;
	z->out_y = (fh - z->out_h) / 2;
}

/*
 * The view's top left corner (*VX, *VY, screen pixels) for the cursor at
 * CX, CY: centred on it (CENTRE: the magnifier turned on), else moved only
 * as far as keeps the cursor out of the view's outer MARGIN (a share of its
 * size on each side): it follows the cursor without a jump, the text under
 * a cursor moved in the middle stays put. Never past the screen's edges.
 */
static inline void zoom_follow(const struct zoom_view *z, float cx, float cy, int mode_w, int rows, float margin,
			       int centre, float *vx, float *vy)
{
	float c[2] = { cx + 0.5f, cy + 0.5f }, size[2] = { z->w, z->h }, max[2] = { mode_w - z->w, rows - z->h };
	float *v[2] = { vx, vy };
	int i;

	for (i = 0; i < 2; i++) {
		float lo = margin * size[i], hi = size[i] - margin * size[i];

		if (centre)
			*v[i] = c[i] - size[i] / 2;
		else if (c[i] < *v[i] + lo)
			*v[i] = c[i] - lo;
		else if (c[i] > *v[i] + hi)
			*v[i] = c[i] - hi;
		*v[i] = *v[i] > max[i] ? max[i] : *v[i];
		*v[i] = *v[i] < 0 ? 0 : *v[i];
	}
}

/* The screen pixel (*X, *Y) frame pixel FX, FY shows (its centre's), clamped */
static inline void zoom_to_screen(const struct zoom_view *z, float vx, float vy, int fx, int fy, int mode_w, int rows,
				  int *x, int *y)
{
	float sx = vx + ((float)(fx - z->out_x) + 0.5f) / z->sx, sy = vy + ((float)(fy - z->out_y) + 0.5f) / z->sy;

	*x = (int)floorf(sx);
	*y = (int)floorf(sy);
	*x = *x < 0 ? 0 : *x >= mode_w ? mode_w - 1 : *x;
	*y = *y < 0 ? 0 : *y >= rows ? rows - 1 : *y;
}

/* The frame pixel screen pixel X, Y (its centre) lies in */
static inline void zoom_to_frame(const struct zoom_view *z, float vx, float vy, int x, int y, int *fx, int *fy)
{
	*fx = z->out_x + (int)floorf(((float)x + 0.5f - vx) * z->sx);
	*fy = z->out_y + (int)floorf(((float)y + 0.5f - vy) * z->sy);
}

/*
 * Frame pixel I (0 .. N-1 of the view's output along an axis) samples the
 * screen at its centre: between pixels *A and *A + 1 (*B, the last one at
 * the screen's edge), *F/256 of the way. V: the view's first screen pixel,
 * S frame pixels a screen pixel, LEN the screen's pixels along it.
 */
static inline void zoom_tap(float v, float s, int i, int len, int *a, int *b, int *f)
{
	float u = v + ((float)i + 0.5f) / s - 0.5f;
	int k = (int)floorf(u);

	*f = (int)lrintf((u - (float)k) * 256.0f);
	if (*f >= 256) {
		k++;
		*f = 0;
	}
	if (k < 0) {
		k = 0;
		*f = 0;
	}
	if (k >= len - 1) {
		k = len - 1;
		*f = 0;
	}
	*a = k;
	*b = k + 1 < len ? k + 1 : k;
}

#endif
