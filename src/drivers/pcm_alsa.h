/* ALSA playback and capture through the ioctls of the PCM device (no alsa-lib). */
#pragma once

#include "hal/hal.h"

struct pcm_alsa_params {
	const char *device;	/* "/dev/snd/pcmC0D0p" */
	/* Playback: frames of silence written ahead of the sound whenever the
	 * device starts (opened, after an underrun), so that it starts with
	 * that much in hand rather than run dry at the first late write. 0:
	 * none (the device starts with the first frames written). */
	int lead;
};

extern const struct hal_pcm_ops pcm_alsa;
