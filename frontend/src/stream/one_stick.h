/*
 * one_stick.h - the console's own controls as a pad with two sticks.
 *
 * The console's own controls have one stick and no stick buttons. With Select
 * held the stick is the right one (the camera), L and R are the stick buttons
 * L3 and R3. The others stay what they are, but for the hotkeys Select +
 * Start, X and Y. So Select itself (Back) goes to the PC when it is let go
 * after a short press, if nothing else was done with it; it is held there for
 * 100 ms.
 */
#ifndef RSOS_STREAM_ONE_STICK_H
#define RSOS_STREAM_ONE_STICK_H

#include <stdbool.h>
#include <stdint.h>

struct one_stick {
	int64_t since;               /* Select went down, us; 0 = it is up */
	uint16_t before;             /* held when it did */
	bool walking;                /* and the stick was pushed */
	bool used;                   /* with a button or the stick */
	int64_t back_until;          /* Back is held on the PC */
};
/* held: the buttons, hotkeys' too. Changes btn (as a game gets them) and axes. */
void one_stick(struct one_stick *o, int64_t now, uint16_t held, uint16_t *btn, int16_t axes[4]);

#endif
