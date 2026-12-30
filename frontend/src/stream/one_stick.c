/* one_stick.c - see one_stick.h. */
#include "one_stick.h"

#include <stdlib.h>

#include "../input/input.h"

#define BIT(b) (1u << (b))
#define TAP_US 300000            /* Select held longer is no press of Back */
#define BACK_US 100000
#define STICK_USED 8000          /* of 32767: not a stick that rests off its middle */

void one_stick(struct one_stick *o, int64_t now, uint16_t held, uint16_t *btn, int16_t axes[4])
{
	/* btn lacks what was pressed while Select was held (the hotkeys), until
	 * it is let go. These are none here, with or without Select: */
	const uint16_t plain = BIT(IN_A) | BIT(IN_B) | BIT(IN_UP) | BIT(IN_DOWN) | BIT(IN_LEFT) | BIT(IN_RIGHT) |
			       BIT(IN_L2) | BIT(IN_R2);
	uint16_t b = (uint16_t)((*btn & ~BIT(IN_SELECT)) | (held & plain));
	bool stick = abs(axes[0]) > STICK_USED || abs(axes[1]) > STICK_USED;

	if (held & BIT(IN_SELECT)) {
		if (!o->since) {
			o->since = now;
			o->used = false;
			o->walking = stick;
			o->before = held;
		}
		if (held & ~o->before || (stick && !o->walking))
			o->used = true;
		if (held & ~*btn & BIT(IN_L))
			b |= BIT(IN_L3);
		if (held & ~*btn & BIT(IN_R))
			b |= BIT(IN_R3);
		axes[2] = axes[0];
		axes[3] = axes[1];
		axes[0] = axes[1] = 0;
	} else {
		if (o->since && !o->used && now - o->since < TAP_US)
			o->back_until = now + BACK_US;
		o->since = 0;
		if (now < o->back_until)
			b |= BIT(IN_SELECT);
	}
	*btn = b;
}
