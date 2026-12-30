/*
 * picture.h - the stream's pictures: H.264 in (from the network's thread, or
 * a file), decoded by the video engine (FFmpeg, V4L2 request API), and handed
 * to the main thread, newest first: a picture that was not shown when the
 * next one is ready is skipped, never queued.
 */
#ifndef RSOS_STREAM_PICTURE_H
#define RSOS_STREAM_PICTURE_H

#include <stdbool.h>
#include <stdint.h>

#include <libavutil/frame.h>

/* When things happened to one picture: CLOCK_MONOTONIC, us. */
struct pic_times {
	int64_t in;          /* it was complete */
	int64_t end;         /* it was decoded */
	int bytes;
	int frame;           /* its number from the PC, 16 bits */
};

struct pic_counts {
	unsigned received;   /* pictures from the network */
	unsigned decoded;
	unsigned skipped;    /* decoded, replaced before they were shown */
	unsigned errors;     /* the decoder refused: a full picture is asked for */
	unsigned lost;       /* never came in (gaps in the numbering) */
};

/* drm_fd: the display's (the video engine's pictures stay on it), -1 = decode
 * in software (tests on a PC). dump: the H.264 goes there too, NULL = no. */
int picture_init(int drm_fd, const char *dump);
void picture_done(void);
/* A stream begins, or begins again: a new decoder. */
int picture_start(void);
/* One whole picture (Annex B). 0, or -1: the PC has to send a full one. */
int picture_submit(const uint8_t *data, size_t len, int frame);
/* What became of each picture, for the PC: it sends less when we are slow.
 * PIC_DECODING and PIC_DECODED, then one of the others. */
enum pic_note { PIC_DECODING, PIC_DECODED, PIC_SHOWN, PIC_LATE, PIC_BAD };
void picture_notes(void (*fn)(int frame, enum pic_note n));
void picture_note(int frame, enum pic_note n);

/* Readable when a picture is waiting. */
int picture_fd(void);
/* The newest picture (the caller frees it), NULL = none. */
AVFrame *picture_take(struct pic_times *t);
/* One we took and did not show. */
void picture_skipped(int frame);
/* Counts since the last call. */
void picture_counts(struct pic_counts *c);
/* The video engine does not start any more, also when tried again. */
bool picture_failed(void);
/* The video engine is decoding (false: software). */
bool picture_hw(void);

int64_t mono_us(void);

#endif
