/*
 * The games' covers as the tiles show them (B9): each cover.png decoded
 * once, scaled to the tile (filled, the middle kept) and its corners made
 * round in its alpha, kept until the games change. A tile then draws its
 * picture as it is: no scaling, no rounded clip, no decoding while the
 * library scrolls (before, LVGL decoded the PNGs into its 4 MB image
 * cache, too small for the library's 33 covers of 240x240: every pass
 * decoded most of them again, five in one frame, and each frame scaled
 * every cover and clipped its corners through a layer).
 *
 * Kept: a tile's size and corners per cover, home's and the library's,
 * COVERS_MAX of them (then the least used of those the screen built last
 * does not show goes: ui_covers_screen() starts a screen); on the GO Ultra
 * 10 of 210 px and 33 of 135 px, 4.2 MB, about what LVGL's cache held of
 * them before (4 MB).
 * ui_cover_make() does one (decoding a 240x240 PNG takes 4-5 ms there),
 * the screens one a timer tick, so that a frame waits for at most one.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "../widget.h"
#include "core/log.h"
/* lv_image_decoder_dsc_t, its args: LVGL's private API */
#include "src/image/lv_image_decoder_private.h"

#define COVERS_MAX 128

struct cover {
	char path[256];
	int32_t size, radius;
	bool failed;
	uint32_t used;		/* a counter: the least used goes */
	uint32_t screen;	/* the screen that took it last */
	lv_image_dsc_t img;
};

static struct cover covers[COVERS_MAX];
static uint32_t use_count, screen_count = 1;

void ui_covers_screen(void)
{
	screen_count++;
}

static struct cover *find(const char *path, int32_t size, int32_t radius)
{
	for (int i = 0; i < COVERS_MAX; i++)
		if (covers[i].path[0] && covers[i].size == size && covers[i].radius == radius &&
		    !strcmp(covers[i].path, path))
			return &covers[i];
	return NULL;
}

static void forget(struct cover *c)
{
	free((void *)c->img.data);
	memset(c, 0, sizeof(*c));
}

/* A free place, else the least used one the screen does not show; NULL:
 * the screen shows them all */
static struct cover *slot(void)
{
	struct cover *least = NULL;

	for (int i = 0; i < COVERS_MAX; i++) {
		if (!covers[i].path[0])
			return &covers[i];
		if (covers[i].screen != screen_count && (!least || covers[i].used < least->used))
			least = &covers[i];
	}
	if (least)
		forget(least);
	return least;
}

const lv_image_dsc_t *ui_cover_get(const char *path, int32_t size, int32_t radius)
{
	struct cover *c = find(path, size, radius);

	if (!c || c->failed)
		return NULL;
	c->used = ++use_count;
	c->screen = screen_count;
	return &c->img;
}

bool ui_cover_known(const char *path, int32_t size, int32_t radius)
{
	return find(path, size, radius) != NULL;
}

/* Alpha of a pixel at (x, y) of a size x size square with round corners */
static uint8_t corner_alpha(int32_t x, int32_t y, int32_t size, int32_t r)
{
	float cx, cy, d;

	if (r <= 0)
		return 255;
	if (x >= r && x < size - r)
		return 255;
	if (y >= r && y < size - r)
		return 255;
	cx = x < r ? r - 0.5f : size - r - 0.5f;
	cy = y < r ? r - 0.5f : size - r - 0.5f;
	d = sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy));
	if (d <= r - 0.5f)
		return 255;
	if (d >= r + 0.5f)
		return 0;
	return (uint8_t)((r + 0.5f - d) * 255.0f + 0.5f);
}

/*
 * src (ARGB8888, w x h, stride bytes a row) filled into size x size: scaled
 * by the larger of the two ratios, the middle kept, each pixel the average
 * of the source area it covers (a box filter, exact at the edges)
 */
static void scale(uint8_t *out, int32_t size, const uint8_t *src, int32_t w, int32_t h, uint32_t stride,
		  int32_t radius)
{
	float s = LV_MAX((float)size / w, (float)size / h);	/* destination pixels a source pixel */
	float step = 1.0f / s;					/* source pixels a destination pixel */
	float x_off = (w - size * step) / 2, y_off = (h - size * step) / 2;

	for (int32_t y = 0; y < size; y++) {
		float sy0 = y_off + y * step, sy1 = sy0 + step;

		for (int32_t x = 0; x < size; x++) {
			float sx0 = x_off + x * step, sx1 = sx0 + step, acc[4] = { 0 }, area = 0;
			uint8_t *d = out + ((size_t)y * size + x) * 4;

			for (int32_t yy = (int32_t)sy0; yy < h && yy < sy1; yy++) {
				float wy = LV_MIN(sy1, yy + 1.0f) - LV_MAX(sy0, (float)yy);

				if (wy <= 0 || yy < 0)
					continue;
				for (int32_t xx = (int32_t)sx0; xx < w && xx < sx1; xx++) {
					float wx = LV_MIN(sx1, xx + 1.0f) - LV_MAX(sx0, (float)xx), wt;
					const uint8_t *p = src + (size_t)yy * stride + (size_t)xx * 4;

					if (wx <= 0 || xx < 0)
						continue;
					wt = wx * wy;
					/* colour weighted by alpha: no dark fringe at a transparent edge */
					acc[0] += p[0] * p[3] * wt;
					acc[1] += p[1] * p[3] * wt;
					acc[2] += p[2] * p[3] * wt;
					acc[3] += p[3] * wt;
					area += wt;
				}
			}
			if (acc[3] > 0) {
				d[0] = (uint8_t)(acc[0] / acc[3] + 0.5f);
				d[1] = (uint8_t)(acc[1] / acc[3] + 0.5f);
				d[2] = (uint8_t)(acc[2] / acc[3] + 0.5f);
			} else {
				d[0] = d[1] = d[2] = 0;
			}
			d[3] = area > 0 ? (uint8_t)(acc[3] / area * corner_alpha(x, y, size, radius) / 255.0f + 0.5f) : 0;
		}
	}
}

bool ui_cover_make(const char *path, int32_t size, int32_t radius)
{
	char src[sizeof(((struct cover *)0)->path) + 4];
	lv_image_decoder_args_t args = { .no_cache = true, .stride_align = false };
	lv_image_decoder_dsc_t dsc;
	struct cover *c;
	uint8_t *px;

	if (find(path, size, radius))
		return true;
	c = slot();
	if (!c)
		return false;	/* no room: the tile keeps its title */
	snprintf(c->path, sizeof(c->path), "%s", path);
	c->size = size;
	c->radius = radius;
	c->used = ++use_count;
	snprintf(src, sizeof(src), "A:%s", path);
	if (lv_image_decoder_open(&dsc, src, &args) != LV_RESULT_OK || !dsc.decoded ||
	    dsc.decoded->header.cf != LV_COLOR_FORMAT_ARGB8888) {
		if (dsc.decoded)
			lv_image_decoder_close(&dsc);
		LOGW("covers", "%s: not decoded", path);
		c->failed = true;
		return true;
	}
	px = malloc((size_t)size * size * 4);
	if (!px) {
		lv_image_decoder_close(&dsc);
		c->failed = true;
		return true;
	}
	scale(px, size, dsc.decoded->data, dsc.decoded->header.w, dsc.decoded->header.h,
	      dsc.decoded->header.stride, radius);
	lv_image_decoder_close(&dsc);
	c->img.header.magic = LV_IMAGE_HEADER_MAGIC;
	c->img.header.cf = LV_COLOR_FORMAT_ARGB8888;
	c->img.header.w = (uint32_t)size;
	c->img.header.h = (uint32_t)size;
	c->img.header.stride = (uint32_t)size * 4;
	c->img.data_size = (uint32_t)size * size * 4;
	c->img.data = px;
	return true;
}

void ui_covers_drop(void)
{
	for (int i = 0; i < COVERS_MAX; i++)
		if (covers[i].path[0])
			forget(&covers[i]);
}
