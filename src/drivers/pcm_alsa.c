/*
 * The hardware parameters are given exactly (16-bit interleaved stereo,
 * the rate, period and buffer); everything else is left to the kernel to
 * choose, like tinyalsa does. If the rate is refused, 48 and 44.1 kHz are
 * tried.
 */
#include "pcm_alsa.h"

#include <errno.h>
#include <math.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <sound/asound.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "core/log.h"

#define TAG "pcm"
#define PERIOD 512		/* frames */
#define PERIODS 4

struct pcm {
	int fd;
	float gain;		/* pcm_alsa_params.gain, 0: none */
	int lead;		/* pcm_alsa_params.lead, frames */
	bool led;		/* the lead is in since the device was prepared */
};

static void mask_set(struct snd_pcm_hw_params *p, int param, unsigned bit)
{
	struct snd_mask *m = &p->masks[param - SNDRV_PCM_HW_PARAM_FIRST_MASK];

	memset(m, 0, sizeof(*m));
	m->bits[bit >> 5] = 1u << (bit & 31);
}

static void interval_set(struct snd_pcm_hw_params *p, int param, unsigned v)
{
	struct snd_interval *i = &p->intervals[param - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];

	i->min = i->max = v;
	i->integer = 1;
}

static int setup(int fd, unsigned rate)
{
	struct snd_pcm_hw_params p;
	unsigned n;

	memset(&p, 0, sizeof(p));
	for (n = 0; n < sizeof(p.masks) / sizeof(p.masks[0]); n++)
		memset(&p.masks[n], 0xff, sizeof(p.masks[n]));
	for (n = 0; n < sizeof(p.intervals) / sizeof(p.intervals[0]); n++)
		p.intervals[n].max = ~0u;
	p.rmask = ~0u;
	p.info = ~0u;
	mask_set(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
	mask_set(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
	mask_set(&p, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
	interval_set(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
	interval_set(&p, SNDRV_PCM_HW_PARAM_RATE, rate);
	interval_set(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD);
	interval_set(&p, SNDRV_PCM_HW_PARAM_PERIODS, PERIODS);
	if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p) < 0)
		return -1;
	return ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
}

static void *pcm_open(const void *params, int *rate)
{
	const struct pcm_alsa_params *p = params;
	const int rates[] = { *rate, 48000, 44100 };
	/* without O_NONBLOCK a busy device makes open() wait until it is free */
	int fd = open(p->device, O_RDWR | O_CLOEXEC | O_NONBLOCK);
	struct pcm *h;
	size_t i;

	if (fd < 0) {
		/* EBUSY: a game plays */
		LOGD(TAG, "%s: %s", p->device, strerror(errno));
		return NULL;
	}
	/* drain waits again; writes keep the open's O_NONBLOCK and poll */
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
	for (i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
		if (setup(fd, rates[i]) == 0) {
			*rate = rates[i];
			h = malloc(sizeof(*h));
			if (!h)
				break;
			*h = (struct pcm){ fd, p->gain > 0 && p->gain < 1 ? p->gain : 0, p->lead > 0 ? p->lead : 0,
					   false };
			return h;
		}
	LOGW(TAG, "%s: cannot set up 16-bit stereo: %s", p->device, strerror(errno));
	close(fd);
	return NULL;
}

/* Writes frames; after an underrun (or a sleep) the device is prepared
 * again and the write stops there. 0: all written, 1: stopped after
 * *done frames by a restart, -1: an error. */
static int write_frames(int fd, const int16_t *frames, int count, int *done)
{
	*done = 0;
	while (*done < count) {
		struct snd_xferi x = { 0, (void *)(frames + 2 * *done), (snd_pcm_uframes_t)(count - *done) };

		if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) {
			if (errno == EAGAIN) {
				struct pollfd pfd = { fd, POLLOUT, 0 };

				poll(&pfd, 1, -1);
				continue;
			}
			if (errno == EINTR)
				continue;
			if (errno != EPIPE && errno != ESTRPIPE)
				return -1;
			ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);	/* underrun, or the device slept */
			return 1;
		}
		*done += (int)x.result;
	}
	return 0;
}

/*
 * Written frames start the device at once (start threshold 1). Written a
 * period at a time as they come, they leave it a period from running dry,
 * and again after every underrun: a late write under load and it runs dry
 * again (a game's sound passed on from the loopback crackled on and on).
 * With a lead the device starts with that much silence in hand.
 */
/* The frames scaled by the gain (pcm_alsa_params.gain), rounded */
void pcm_alsa_scale(const int16_t *in, int16_t *out, int samples, float gain)
{
	int i;

	for (i = 0; i < samples; i++)
		out[i] = (int16_t)lrintf((float)in[i] * gain);
}

static int pcm_write(void *h, const int16_t *frames, int count)
{
	static const int16_t silence[2 * 256];
	int16_t scaled[2 * 512];
	struct pcm *p = h;
	int r, done;

	if (p->gain > 0) {	/* a piece at a time through the scaled copy */
		while (count > 0) {
			int n = count < 512 ? count : 512;
			struct pcm plain = *p;

			pcm_alsa_scale(frames, scaled, 2 * n, p->gain);
			plain.gain = 0;
			r = pcm_write(&plain, scaled, n);
			p->led = plain.led;
			if (r < 0)
				return -1;
			frames += 2 * n;
			count -= n;
		}
		return 0;
	}
	while (count > 0) {
		while (p->lead && !p->led) {
			int left = p->lead;

			p->led = true;
			while (left > 0 && p->led) {
				int n = left < 256 ? left : 256;

				if ((r = write_frames(p->fd, silence, n, &done)) < 0)
					return -1;
				if (r)
					p->led = false;	/* ran dry under the lead: again */
				left -= n;
			}
		}
		if ((r = write_frames(p->fd, frames, count, &done)) < 0)
			return -1;
		frames += 2 * done;
		count -= done;
		if (r)
			p->led = false;
	}
	return 0;
}

/* A capture device ("...c"): starts with the first read */
static int pcm_read(void *h, int16_t *frames, int count)
{
	int fd = ((struct pcm *)h)->fd;

	while (count > 0) {
		struct snd_xferi x = { 0, frames, (snd_pcm_uframes_t)count };

		if (ioctl(fd, SNDRV_PCM_IOCTL_READI_FRAMES, &x) < 0) {
			if (errno == EAGAIN) {
				struct pollfd pfd = { fd, POLLIN, 0 };

				if (poll(&pfd, 1, 1000) == 0)
					return -1;	/* nothing comes */
				continue;
			}
			if (errno != EPIPE && errno != ESTRPIPE && errno != EINTR)
				return -1;
			ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);	/* overrun */
			continue;
		}
		frames += 2 * x.result;
		count -= (int)x.result;
	}
	return 0;
}

static void pcm_drain(void *h)
{
	struct pcm *p = h;

	ioctl(p->fd, SNDRV_PCM_IOCTL_DRAIN);
	ioctl(p->fd, SNDRV_PCM_IOCTL_PREPARE);	/* ready for the next write */
	p->led = false;
}

static int pcm_delay(void *h)
{
	snd_pcm_sframes_t d;

	if (ioctl(((struct pcm *)h)->fd, SNDRV_PCM_IOCTL_DELAY, &d) < 0)
		return -1;
	return d < 0 ? 0 : (int)d;
}

static void pcm_close(void *h)
{
	close(((struct pcm *)h)->fd);
	free(h);
}

const struct hal_pcm_ops pcm_alsa = {
	.name = "pcm-alsa",
	.open = pcm_open,
	.write = pcm_write,
	.read = pcm_read,
	.drain = pcm_drain,
	.delay = pcm_delay,
	.close = pcm_close,
};
