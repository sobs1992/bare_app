/*
 * LVGL renders straight into the HAL layer buffer (direct mode: the buffer
 * keeps its content, LVGL redraws only invalidated areas). Each flushed
 * area becomes HAL damage; the last one of a frame submits it, and the
 * driver takes care of rotation.
 *
 * BARE_APP_FRAME_LOG=1 (a measure, off by default): every frame LVGL draws
 * is logged with how long it took (layout, decoding, drawing), the pixels
 * it drew and the time since the frame before ("frame: ..."), and every
 * PNG decoded with its time ("decode: ...").
 */
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lvgl_view.h"
#include "src/image/lv_image_decoder_private.h"

#include "core/log.h"
#include "core/util.h"
#include "hal/hal.h"

#define TAG "lvgl"

static struct hal_layer *layer;

static struct {
	bool on;
	uint64_t start_us, last_us;
	uint32_t px;
	lv_image_decoder_open_f_t png_open;	/* lodepng's own */
} fl;

static uint64_t us_now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void on_refr(lv_event_t *e)
{
	uint64_t t = us_now();

	if (lv_event_get_code(e) == LV_EVENT_REFR_START) {
		fl.start_us = t;
		fl.px = 0;
		return;
	}
	if (!fl.px)
		return;		/* nothing drawn */
	LOGI("frame", "%u us, %u px, %u ms since the last", (unsigned)(t - fl.start_us), (unsigned)fl.px,
	     fl.last_us ? (unsigned)((t - fl.last_us) / 1000) : 0);
	fl.last_us = t;
}

static lv_result_t png_open_timed(lv_image_decoder_t *d, lv_image_decoder_dsc_t *dsc)
{
	uint64_t t = us_now();
	lv_result_t r = fl.png_open(d, dsc);

	LOGI("decode", "%u us %s", (unsigned)(us_now() - t),
	     dsc->src_type == LV_IMAGE_SRC_FILE ? (const char *)dsc->src : "-");
	return r;
}

static void frame_log_init(lv_display_t *disp)
{
	lv_image_decoder_t *dec = NULL;

	fl.on = getenv("BARE_APP_FRAME_LOG") && *getenv("BARE_APP_FRAME_LOG") == '1';
	if (!fl.on)
		return;
	lv_display_add_event_cb(disp, on_refr, LV_EVENT_REFR_START, NULL);
	lv_display_add_event_cb(disp, on_refr, LV_EVENT_REFR_READY, NULL);
	while ((dec = lv_image_decoder_get_next(dec)) != NULL)
		if (dec->name && !strcmp(dec->name, "LODEPNG") && dec->open_cb != png_open_timed) {
			fl.png_open = dec->open_cb;
			dec->open_cb = png_open_timed;
		}
	LOGI("frame", "the frame log is on (image cache %u bytes)", (unsigned)LV_CACHE_DEF_SIZE);
}

static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
	struct hal_rect r = { area->x1, area->y1, area->x2, area->y2 };

	(void)px_map;
	if (fl.on)
		fl.px += (uint32_t)lv_area_get_size(area);
	hal_layer_damage(layer, &r);
	if (lv_display_flush_is_last(disp))
		hal_layer_submit(layer);
	lv_display_flush_ready(disp);
}

lv_display_t *port_display_init(struct hal_display *d)
{
	struct hal_display_info info;
	lv_display_t *disp;
	struct hal_fb *fb;

	layer = hal_display_layer(d, LAYER_UI);
	if (!layer) {
		LOGE(TAG, "display has no UI layer");
		return NULL;
	}
	hal_display_info(d, &info);
	fb = hal_layer_acquire(layer);
	if (fb->width != info.width || fb->height != info.height || fb->stride != fb->width * 4) {
		LOGE(TAG, "unexpected UI buffer %dx%d stride %d", fb->width, fb->height, fb->stride);
		return NULL;
	}
	disp = lv_display_create(info.width, info.height);
	if (!disp)
		return NULL;
	/* with alpha the layers below (video) show through transparent pixels */
	lv_display_set_color_format(disp, fb->format == HAL_FMT_ARGB8888 ? LV_COLOR_FORMAT_ARGB8888
									  : LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(disp, fb->pixels, NULL, (uint32_t)fb->stride * fb->height,
			       LV_DISPLAY_RENDER_MODE_DIRECT);
	lv_display_set_flush_cb(disp, flush);
	frame_log_init(disp);
	LOGI(TAG, "display %dx%d %s (rotation %d done by the driver)", info.width, info.height,
	     fb->format == HAL_FMT_ARGB8888 ? "ARGB8888" : "XRGB8888", info.rotation);
	return disp;
}
