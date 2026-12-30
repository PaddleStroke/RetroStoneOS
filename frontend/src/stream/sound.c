/* sound.c - see sound.h. */
#include "sound.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include <opus.h>

#define MAX_FRAMES 5760          /* 120 ms, the longest an Opus packet can be */
#define MAKE_UP 5                /* lost packets in a row that Opus fills in */

static struct {
	pthread_mutex_t mu;      /* src/audio has one stream and no lock */
	OpusDecoder *dec;
	enum sound_codec codec;
	int channels;
	int last;                /* the last packet's number, -1 = none */
	int frames;              /* and its length */
	int16_t pcm[MAX_FRAMES * 2];
	struct audio_config cfg;
	enum audio_output out;
	bool wanted;
	unsigned packets, lost, dropped, last_under;
} S = { .mu = PTHREAD_MUTEX_INITIALIZER, .last = -1 };

int sound_start(enum sound_codec codec, int rate, int channels)
{
	int e = 0;

	sound_stop();
	/* Opus gives 48 kHz stereo whatever went in */
	if (codec != SOUND_OPUS && (rate != AUDIO_RATE || channels < 1 || channels > 2)) {
		fprintf(stderr, "sound: %d Hz with %d channels is not possible\n", rate, channels);
		return -1;
	}
	S.codec = codec;
	S.channels = channels;
	S.last = -1;
	S.frames = 0;
	if (codec == SOUND_OPUS) {
		S.dec = opus_decoder_create(AUDIO_RATE, 2, &e);
		if (!S.dec) {
			fprintf(stderr, "sound: %s\n", opus_strerror(e));
			return -1;
		}
	}
	return 0;
}

void sound_stop(void)
{
	if (S.dec)
		opus_decoder_destroy(S.dec);
	S.dec = NULL;
}

static void play(int n)
{
	pthread_mutex_lock(&S.mu);
	if (audio_is_open()) {
		/* the PC's clock is a little faster or slower than ours: too
		 * much waiting is delay, so a packet is left out */
		if (audio_queued() > audio_buffer_frames() - n || audio_write(S.pcm, n) < n)
			S.dropped++;
	}
	pthread_mutex_unlock(&S.mu);
}

/* Plain samples: to 16 bit stereo, as many as fit. Bytes used. */
static size_t plain(const uint8_t *d, size_t len, int *n)
{
	size_t one = S.codec == SOUND_FLOAT ? 4 : 2, each = one * (size_t)S.channels, frames = len / each;

	if (frames > MAX_FRAMES)
		frames = MAX_FRAMES;
	for (size_t i = 0; i < frames; i++) {
		for (int c = 0; c < 2; c++) {
			const uint8_t *p = d + i * each + (S.channels == 2 ? (size_t)c * one : 0);
			int16_t v;

			if (S.codec == SOUND_FLOAT) {
				float f;

				memcpy(&f, p, sizeof(f));
				v = (int16_t)(f >= 1.0f ? 32767 : f > -1.0f ? f * 32767.0f : -32767);
			} else {
				memcpy(&v, p, sizeof(v));
			}
			S.pcm[2 * i + (size_t)c] = v;
		}
	}
	*n = (int)frames;
	return frames * each;
}

void sound_submit(const uint8_t *data, size_t len, int number)
{
	unsigned gap = S.last < 0 ? 0 : (uint16_t)(number - S.last - 1);
	int n;

	if (gap >= 0x8000)
		return;                      /* late: its place is taken */
	S.last = number;
	pthread_mutex_lock(&S.mu);
	S.packets++;
	S.lost += gap;
	pthread_mutex_unlock(&S.mu);
	if (S.codec != SOUND_OPUS) {
		while (len) {
			size_t used = plain(data, len, &n);

			if (!used)
				break;
			play(n);
			data += used;
			len -= used;
		}
		return;
	}
	if (!S.dec)
		return;
	for (; gap && gap <= MAKE_UP && S.frames; gap--) {
		n = opus_decode(S.dec, NULL, 0, S.pcm, S.frames, 0);
		if (n > 0)
			play(n);
	}
	n = opus_decode(S.dec, data, (opus_int32)len, S.pcm, MAX_FRAMES, 0);
	if (n <= 0)
		return;
	S.frames = n;
	play(n);
}

static void open_locked(void)
{
	int r = audio_open(&S.cfg, S.out, S.cfg.latency_ms / 2);

	if (r < 0)
		fprintf(stderr, "sound: %s\n", strerror(-r));
}

void sound_open(const struct audio_config *cfg, enum audio_output out)
{
	pthread_mutex_lock(&S.mu);
	S.cfg = *cfg;
	S.out = out;
	S.wanted = true;
	S.last_under = 0;
	open_locked();
	pthread_mutex_unlock(&S.mu);
}

void sound_close(void)
{
	pthread_mutex_lock(&S.mu);
	S.wanted = false;
	if (audio_is_open())
		audio_close();
	pthread_mutex_unlock(&S.mu);
}

void sound_check(void)
{
	pthread_mutex_lock(&S.mu);
	if (S.wanted && audio_is_open() && audio_lost()) {
		audio_close();
		open_locked();
	}
	pthread_mutex_unlock(&S.mu);
}

void sound_counts(struct sound_counts *c)
{
	struct audio_stats st;

	memset(c, 0, sizeof(*c));
	pthread_mutex_lock(&S.mu);
	c->packets = S.packets;
	c->lost = S.lost;
	c->dropped = S.dropped;
	S.packets = S.lost = S.dropped = 0;
	if (audio_is_open()) {
		audio_get_stats(&st);
		c->underruns = st.underruns - S.last_under;
		S.last_under = st.underruns;
		c->queued_ms = audio_queued() * 1000 / AUDIO_RATE;
		c->bluetooth = audio_is_bluetooth();
	}
	pthread_mutex_unlock(&S.mu);
}
