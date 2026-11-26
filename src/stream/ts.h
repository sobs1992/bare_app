/*
 * The stream as an MPEG transport stream (ISO/IEC 13818-1), for players that
 * take RTP only as MP2T (RFC 2250): VLC built without live555, as Debian and
 * Ubuntu ship it, opens rtsp:// with its SAT>IP module, which SETUPs the
 * aggregate URL without a DESCRIBE and reads the RTP payload as a TS.
 *
 * One program: H.264 (stream type 0x1B) and the sound as Blu-ray LPCM
 * (0x80 in a program registered "HDMV", as VLC and FFmpeg read it), 16-bit
 * stereo at 48 kHz, big-endian; or, for a browser's player (mpegts.js reads
 * no LPCM), as MPEG-1 Layer II (0x03, no registration) the caller encoded
 * (mp2.h). PAT and PMT go before every key frame and at least every quarter
 * of a second; the PCR is on the sound when there is sound (a PES every
 * 10 ms, or every frame of Layer II: 24 ms), else on the video.
 *
 * No network here: packets go to a callback, up to TS_GROUP of them at a
 * time (one RTP packet), a PES never shares a group with another.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TS_PACKET 188
#define TS_GROUP 7		/* packets an RTP packet carries: 1316 bytes */
#define TS_PID_PMT 0x1000
#define TS_PID_VIDEO 0x100
#define TS_PID_AUDIO 0x101

/* The sound of the program */
enum ts_sound {
	TS_SOUND_NONE,
	TS_SOUND_LPCM,		/* ts_audio() */
	TS_SOUND_MP2,		/* ts_mp2() */
};

struct ts_mux {
	enum ts_sound sound;
	bool psi_due;		/* PAT and PMT before the next PES */
	uint64_t psi_at;	/* 90 kHz time they last went */
	uint8_t cc[4];		/* continuity counters: PAT, PMT, video, audio */
};

typedef void (*ts_send_fn)(void *ud, const uint8_t *packets, size_t len);

void ts_init(struct ts_mux *m, enum ts_sound sound);
/* A player came: PAT and PMT before anything else */
void ts_restart(struct ts_mux *m);
/* PAT and PMT now (to a player that joins while others play: what goes
 * next may not be for it, a frame it has to wait for) */
void ts_psi(struct ts_mux *m, uint64_t clock, ts_send_fn send, void *ud);
/*
 * An access unit (Annex B). On a key frame params (SPS and PPS, Annex B) go
 * before it unless it carries them itself. pts and clock (the PCR, now)
 * in 90 kHz.
 */
void ts_video(struct ts_mux *m, const uint8_t *au, size_t size, bool idr, const uint8_t *params,
	      size_t params_size, uint64_t pts, uint64_t clock, ts_send_fn send, void *ud);
/* TS_SOUND_LPCM: count stereo frames (host order) */
void ts_audio(struct ts_mux *m, const int16_t *frames, int count, uint64_t pts, uint64_t clock,
	      ts_send_fn send, void *ud);
/* TS_SOUND_MP2: one Layer II frame (or several, whole), a PES of its own */
void ts_mp2(struct ts_mux *m, const uint8_t *data, size_t size, uint64_t pts, uint64_t clock,
	    ts_send_fn send, void *ud);
