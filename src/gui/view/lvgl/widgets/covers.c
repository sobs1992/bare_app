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
 *
 * A cover is made again when its file changes (its time or size: a game
 * installed anew), not when a screen is built again (B-2's review 15: home
 * built twice at the start decoded every cover twice). One bigger than
 * COVER_MAX_PX a side (or COVER_MAX_BYTES) is not decoded at all (3000 x
 * 3000 takes 87 ms on a PC, a stop of the library's scrolling): its tile
 * keeps its title. A path of any length (read here, decoded from memory).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <sys/stat.h>

#include "../widget.h"
#include "core/log.h"
/* lv_image_decoder_dsc_t, its args: LVGL's private API */
#include "src/image/lv_image_decoder_private.h"

#define COVERS_MAX 128
#define COVER_MAX_PX 1024
#define COVER_MAX_BYTES (4 * 1024 * 1024)

struct cover {
	char *path;
	struct timespec mtime;	/* of the file made from */
	off_t bytes;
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

static void forget(struct cover *c)
{
	free((void *)c->img.data);
	free(c->path);
	memset(c, 0, sizeof(*c));
}

/* The one made of path as it is now: made of another file there before,
 * it goes */
static struct cover *find(const char *path, int32_t size, int32_t radius)
{
	struct stat st;

	for (int i = 0; i < COVERS_MAX; i++)
		if (covers[i].path && covers[i].size == size && covers[i].radius == radius &&
		    !strcmp(covers[i].path, path)) {
			if (stat(path, &st) < 0 || st.st_size != covers[i].bytes ||
			    st.st_mtim.tv_sec != covers[i].mtime.tv_sec || st.st_mtim.tv_nsec != covers[i].mtime.tv_nsec) {
				LOGD("covers", "%s changed: made again", path);
				forget(&covers[i]);
				return NULL;
			}
			return &covers[i];
		}
	return NULL;
}

/* A free place, else the least used one the screen does not show; NULL:
 * the screen shows them all */
static struct cover *slot(void)
{
	struct cover *least = NULL;

	for (int i = 0; i < COVERS_MAX; i++) {
		if (!covers[i].path)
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

/* The PNG file whole (its size and sides within the limits): its bytes, NULL not */
static uint8_t *png_read(const char *path, const struct stat *st, uint32_t *w, uint32_t *h)
{
	FILE *f;
	uint8_t *buf;

	if (st->st_size < 24 || st->st_size > COVER_MAX_BYTES) {
		LOGW("covers", "%s: %lld bytes: not shown", path, (long long)st->st_size);
		return NULL;
	}
	buf = malloc((size_t)st->st_size);
	f = fopen(path, "rb");
	if (!buf || !f || fread(buf, 1, (size_t)st->st_size, f) != (size_t)st->st_size ||
	    memcmp(buf, "\x89PNG\r\n\x1a\n", 8)) {
		if (f)
			fclose(f);
		free(buf);
		LOGW("covers", "%s: not a PNG read", path);
		return NULL;
	}
	fclose(f);
	*w = (uint32_t)buf[16] << 24 | (uint32_t)buf[17] << 16 | (uint32_t)buf[18] << 8 | buf[19];
	*h = (uint32_t)buf[20] << 24 | (uint32_t)buf[21] << 16 | (uint32_t)buf[22] << 8 | buf[23];
	if (!*w || !*h || *w > COVER_MAX_PX || *h > COVER_MAX_PX) {
		LOGW("covers", "%s: %ux%u, more than %d a side: not shown", path, (unsigned)*w, (unsigned)*h,
		     COVER_MAX_PX);
		free(buf);
		return NULL;
	}
	return buf;
}

bool ui_cover_make(const char *path, int32_t size, int32_t radius)
{
	lv_image_decoder_args_t args = { .no_cache = true, .stride_align = false };
	lv_image_decoder_dsc_t dsc = { 0 };
	lv_image_dsc_t png = { 0 };
	struct cover *c;
	struct stat st;
	uint8_t *px, *file = NULL;
	uint32_t w = 0, h = 0;

	if (find(path, size, radius))
		return true;
	c = slot();
	if (!c)
		return false;	/* no room: the tile keeps its title */
	c->path = strdup(path);
	if (!c->path) {
		memset(c, 0, sizeof(*c));
		return false;
	}
	c->size = size;
	c->radius = radius;
	c->used = ++use_count;
	if (stat(path, &st) == 0) {
		c->mtime = st.st_mtim;
		c->bytes = st.st_size;
		file = png_read(path, &st, &w, &h);
	}
	if (!file) {
		c->failed = true;
		return true;
	}
	png.header.magic = LV_IMAGE_HEADER_MAGIC;
	png.header.cf = LV_COLOR_FORMAT_RAW_ALPHA;
	png.header.w = w;
	png.header.h = h;
	png.data = file;
	png.data_size = (uint32_t)st.st_size;
	if (lv_image_decoder_open(&dsc, &png, &args) != LV_RESULT_OK || !dsc.decoded ||
	    dsc.decoded->header.cf != LV_COLOR_FORMAT_ARGB8888) {
		if (dsc.decoded)
			lv_image_decoder_close(&dsc);
		free(file);
		LOGW("covers", "%s: not decoded", path);
		c->failed = true;
		return true;
	}
	px = malloc((size_t)size * size * 4);
	if (!px) {
		lv_image_decoder_close(&dsc);
		free(file);
		c->failed = true;
		return true;
	}
	scale(px, size, dsc.decoded->data, dsc.decoded->header.w, dsc.decoded->header.h,
	      dsc.decoded->header.stride, radius);
	lv_image_decoder_close(&dsc);
	free(file);
	LOGD("covers", "made %s", path);
	c->img.header.magic = LV_IMAGE_HEADER_MAGIC;
	c->img.header.cf = LV_COLOR_FORMAT_ARGB8888;
	c->img.header.w = (uint32_t)size;
	c->img.header.h = (uint32_t)size;
	c->img.header.stride = (uint32_t)size * 4;
	c->img.data_size = (uint32_t)size * size * 4;
	c->img.data = px;
	return true;
}
