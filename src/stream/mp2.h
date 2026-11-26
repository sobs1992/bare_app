/*
 * The stream's sound for a browser's player: MPEG-1 Layer II frames
 * (ISO/IEC 11172-3) of 16-bit stereo at 48 kHz, 192 kbit/s, by FFmpeg's
 * mp2fixed encoder. The players of the web pages (MSE, mpegts.js) read
 * no LPCM, which the other players get (ts.h).
 *
 * bare_app is not linked with FFmpeg: mp2_open() loads libavcodec (dlopen)
 * when a browser starts watching, mp2_close() unloads it after the last
 * one, so bare_app's memory does not grow by it while nobody watches.
 * Built without FFmpeg's headers (HAVE_MP2 unset) mp2_open() says so and
 * returns NULL: the browser gets the picture alone.
 *
 * One thread at a time per encoder; open and close on any.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define MP2_RATE 48000
#define MP2_KBPS 192
#define MP2_FRAME 1152		/* stereo samples in a frame: 24 ms */

struct mp2;

/* lib: the library's name or path, NULL: the libavcodec the build saw
 * (its major version). NULL if it does not load or has no mp2fixed (the
 * reason in the log) */
struct mp2 *mp2_open(const char *lib);
void mp2_close(struct mp2 *e);

/* A whole frame (or several), pts in samples: the first sample fed is 0 */
typedef void (*mp2_out_fn)(void *ud, const uint8_t *data, size_t size, int64_t pts);
/* count stereo samples (host order) in; out gets each frame as it is
 * ready, in this call. 0, or -1 when the encoder fails (then close it) */
int mp2_feed(struct mp2 *e, const int16_t *frames, int count, mp2_out_fn out, void *ud);
