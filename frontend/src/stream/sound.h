/*
 * sound.h - the stream's sound: Opus (or plain samples) from the network's
 * thread to the console's sound output (src/audio), with a short queue. The
 * output is opened and closed by the main thread, with the picture's.
 */
#ifndef RSOS_STREAM_SOUND_H
#define RSOS_STREAM_SOUND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../audio/audio.h"

enum sound_codec { SOUND_OPUS, SOUND_S16, SOUND_FLOAT };

/* A stream begins: 0, or -1 when we cannot play it. */
int sound_start(enum sound_codec codec, int rate, int channels);
void sound_stop(void);
/* One packet; its number (16 bits) shows what was lost before it. */
void sound_submit(const uint8_t *data, size_t len, int number);

void sound_open(const struct audio_config *cfg, enum audio_output out);
void sound_close(void);
/* Now and then, main thread: headphones that went away. */
void sound_check(void);

struct sound_counts {
	unsigned packets, lost, dropped, underruns;
	int queued_ms;
	bool bluetooth;
};
/* Counts since the last call. */
void sound_counts(struct sound_counts *c);

#endif
