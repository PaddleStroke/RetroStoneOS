/*
 * pads.h - the console's controllers as Steam on the PC sees them: Xbox pads,
 * by position (the console's bottom button is the Xbox A). Steam asks for the
 * list, opens a pad and gets its state whenever it changes.
 */
#ifndef RSOS_STREAM_PADS_H
#define RSOS_STREAM_PADS_H

#include <stdbool.h>
#include <stdint.h>

#include <ihslib.h>

#include "../input/input.h"

/* Bits as Steam numbers them. */
enum pad_button {
	PAD_A, PAD_B, PAD_X, PAD_Y, PAD_BACK, PAD_GUIDE, PAD_START, PAD_LS, PAD_RS, PAD_LB, PAD_RB, PAD_UP, PAD_DOWN,
	PAD_LEFT, PAD_RIGHT,
};

struct pad_state {
	int16_t axes[6];             /* LX LY RX RY (down is positive), LT RT 0..32767 */
	uint16_t buttons;            /* 1 << PAD_... */
};

/* One of our pads as an Xbox pad. trig: 0..0x7fff; axes: down is positive. */
void pad_map(uint16_t btn, int16_t trig_l, int16_t trig_r, const int16_t axes[4], bool guide, struct pad_state *out);
/* The report Steam gets: at most len bytes, the rest of it is zero. */
#define PAD_WIRE 72
void pad_wire(const struct pad_state *s, uint8_t *out, size_t len);

/* How many pads there are now (at least one). */
int pads_count(const struct input *in);
/* For the session, before it connects; the pads live as long as the program. */
IHS_HIDProvider *pads_provider(void);
/* Main thread, all the time: what changed goes to Steam, rumble to the pads.
 * True: a pad came or went, IHS_SessionHIDNotifyDeviceChange() is due. */
bool pads_update(struct input *in);
/* The Steam button is held that long. */
void pads_guide(int ms);
/* Everything released (the end). */
void pads_release(void);

struct pads_counts { unsigned opened, reports, rumbles; };
void pads_counts(struct pads_counts *c);

#endif
