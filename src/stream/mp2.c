#include "mp2.h"

#include <stdlib.h>
#include <string.h>

#include "core/log.h"

#define TAG "mp2"

#ifdef HAVE_MP2

#include <dlfcn.h>
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/macros.h>

#define LIBAVCODEC "libavcodec.so." AV_STRINGIFY(LIBAVCODEC_VERSION_MAJOR)

struct mp2 {
	void *lib;
	/* libavcodec's and, through it, libavutil's */
	const AVCodec *(*find_encoder_by_name)(const char *name);
	AVCodecContext *(*alloc_context3)(const AVCodec *codec);
	int (*open2)(AVCodecContext *ctx, const AVCodec *codec, AVDictionary **options);
	void (*free_context)(AVCodecContext **ctx);
	int (*send_frame)(AVCodecContext *ctx, const AVFrame *frame);
	int (*receive_packet)(AVCodecContext *ctx, AVPacket *pkt);
	AVPacket *(*packet_alloc)(void);
	void (*packet_free)(AVPacket **pkt);
	void (*packet_unref)(AVPacket *pkt);
	AVFrame *(*frame_alloc)(void);
	void (*frame_free)(AVFrame **frame);
	int (*frame_get_buffer)(AVFrame *frame, int align);
	int (*frame_make_writable)(AVFrame *frame);

	AVCodecContext *ctx;
	AVFrame *frame;
	AVPacket *pkt;
	int have;		/* samples in the frame so far */
	int64_t fed;		/* samples fed before the frame */
};

#define SYM(name, sym)                                                        \
	do {                                                                  \
		*(void **)&e->name = dlsym(e->lib, sym);                     \
		if (!e->name) {                                               \
			LOGW(TAG, "%s: no %s", lib, sym);                     \
			goto fail;                                            \
		}                                                             \
	} while (0)

struct mp2 *mp2_open(const char *lib)
{
	struct mp2 *e = calloc(1, sizeof(*e));
	const AVCodec *codec;
	int err;

	if (!lib)
		lib = LIBAVCODEC;
	if (!e)
		return NULL;
	e->lib = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
	if (!e->lib) {
		LOGW(TAG, "%s", dlerror());
		free(e);
		return NULL;
	}
	SYM(find_encoder_by_name, "avcodec_find_encoder_by_name");
	SYM(alloc_context3, "avcodec_alloc_context3");
	SYM(open2, "avcodec_open2");
	SYM(free_context, "avcodec_free_context");
	SYM(send_frame, "avcodec_send_frame");
	SYM(receive_packet, "avcodec_receive_packet");
	SYM(packet_alloc, "av_packet_alloc");
	SYM(packet_free, "av_packet_free");
	SYM(packet_unref, "av_packet_unref");
	SYM(frame_alloc, "av_frame_alloc");
	SYM(frame_free, "av_frame_free");
	SYM(frame_get_buffer, "av_frame_get_buffer");
	SYM(frame_make_writable, "av_frame_make_writable");
	codec = e->find_encoder_by_name("mp2fixed");
	if (!codec) {
		LOGW(TAG, "%s has no mp2fixed encoder", lib);
		goto fail;
	}
	e->ctx = e->alloc_context3(codec);
	e->frame = e->frame_alloc();
	e->pkt = e->packet_alloc();
	if (!e->ctx || !e->frame || !e->pkt)
		goto fail;
	e->ctx->sample_fmt = AV_SAMPLE_FMT_S16;
	e->ctx->sample_rate = MP2_RATE;
	e->ctx->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_STEREO;
	e->ctx->bit_rate = MP2_KBPS * 1000;
	e->ctx->time_base = (AVRational){ 1, MP2_RATE };
	err = e->open2(e->ctx, codec, NULL);
	if (err < 0 || e->ctx->frame_size != MP2_FRAME) {
		LOGW(TAG, "mp2fixed does not open (%d, %d samples a frame)", err, e->ctx->frame_size);
		goto fail;
	}
	e->frame->format = AV_SAMPLE_FMT_S16;
	e->frame->sample_rate = MP2_RATE;
	e->frame->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_STEREO;
	e->frame->nb_samples = MP2_FRAME;
	if (e->frame_get_buffer(e->frame, 0) < 0)
		goto fail;
	LOGI(TAG, "%s loaded: Layer II, %d kbit/s", lib, MP2_KBPS);
	return e;
fail:
	mp2_close(e);
	return NULL;
}

void mp2_close(struct mp2 *e)
{
	if (!e)
		return;
	if (e->pkt)
		e->packet_free(&e->pkt);
	if (e->frame)
		e->frame_free(&e->frame);
	if (e->ctx)
		e->free_context(&e->ctx);
	dlclose(e->lib);
	free(e);
}

/* The packets the encoder has ready, out */
static int drain(struct mp2 *e, mp2_out_fn out, void *ud)
{
	int err;

	while ((err = e->receive_packet(e->ctx, e->pkt)) >= 0) {
		int64_t pts = e->pkt->pts != AV_NOPTS_VALUE ? e->pkt->pts : e->fed - MP2_FRAME;

		if (e->pkt->size > 0)
			out(ud, e->pkt->data, (size_t)e->pkt->size, pts);
		e->packet_unref(e->pkt);
	}
	return err == AVERROR(EAGAIN) ? 0 : -1;
}

int mp2_feed(struct mp2 *e, const int16_t *frames, int count, mp2_out_fn out, void *ud)
{
	while (count > 0) {
		int n = MP2_FRAME - e->have < count ? MP2_FRAME - e->have : count;

		if (!e->have && e->frame_make_writable(e->frame) < 0)
			return -1;
		memcpy(e->frame->data[0] + (size_t)e->have * 4, frames, (size_t)n * 4);
		e->have += n;
		frames += 2 * n;
		count -= n;
		if (e->have < MP2_FRAME)
			break;
		e->frame->pts = e->fed;
		e->fed += MP2_FRAME;
		e->have = 0;
		if (e->send_frame(e->ctx, e->frame) < 0 || drain(e, out, ud) < 0)
			return -1;
	}
	return 0;
}

#else /* no FFmpeg's headers */

struct mp2 *mp2_open(const char *lib)
{
	(void)lib;
	LOGW(TAG, "built without FFmpeg's headers: no Layer II sound");
	return NULL;
}

void mp2_close(struct mp2 *e)
{
	(void)e;
}

int mp2_feed(struct mp2 *e, const int16_t *frames, int count, mp2_out_fn out, void *ud)
{
	(void)e;
	(void)frames;
	(void)count;
	(void)out;
	(void)ud;
	return -1;
}

#endif
