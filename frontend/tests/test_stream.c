/* test_stream.c - the console's one stick as two (src/stream/one_stick.c). */
#include <stdio.h>

#include "../src/input/input.h"
#include "../src/stream/one_stick.h"

static int g_bad;

#define CHECK(c) do { if (!(c)) { printf("FAILED line %d: %s\n", __LINE__, #c); g_bad++; } } while (0)
#define B(b) (1u << (b))

static struct one_stick O;
static int64_t T = 1000000;
static uint16_t OUT;
static int16_t AX[4];

/* As input.c does it: what is pressed while Select is held is a hotkey's (but
 * for A, Up and Down) and missing in btn until it is let go. */
static void step(int ms, uint16_t held, int x, int y)
{
	static const uint16_t hot = B(IN_START) | B(IN_R) | B(IN_L) | B(IN_RIGHT) | B(IN_LEFT) | B(IN_X) | B(IN_B) |
				    B(IN_R2) | B(IN_L2) | B(IN_Y);
	static uint16_t before, suppress;

	T += ms * 1000;
	suppress &= held;
	if (held & B(IN_SELECT))
		suppress |= held & (uint16_t)~before & hot;
	before = held;
	OUT = held & (uint16_t)~suppress;
	AX[0] = (int16_t)x;
	AX[1] = (int16_t)y;
	AX[2] = AX[3] = 0;
	one_stick(&O, T, held, &OUT, AX);
}

static void pads(void)
{
	/* without Select nothing changes */
	step(10, B(IN_A) | B(IN_L), 20000, -300);
	CHECK(OUT == (B(IN_A) | B(IN_L)) && AX[0] == 20000 && AX[1] == -300 && !AX[2] && !AX[3]);
	step(10, 0, 0, 0);

	/* a tap is Back, after it, for 100 ms */
	step(10, B(IN_SELECT), 0, 0);
	CHECK(!OUT);
	step(150, 0, 0, 0);
	CHECK(OUT == B(IN_SELECT));
	step(90, 0, 0, 0);
	CHECK(OUT == B(IN_SELECT));
	step(20, 0, 0, 0);
	CHECK(!OUT);

	/* also on the way somewhere */
	step(10, 0, 30000, 0);
	step(10, B(IN_SELECT), 30000, 0);
	step(100, 0, 30000, 0);
	CHECK(OUT == B(IN_SELECT) && AX[0] == 30000);
	step(200, 0, 0, 0);
	CHECK(!OUT);

	/* the camera: no Back, however short */
	step(10, B(IN_SELECT), 0, 0);
	step(50, B(IN_SELECT), -15000, 9000);
	CHECK(!OUT && !AX[0] && !AX[1] && AX[2] == -15000 && AX[3] == 9000);
	step(50, 0, -15000, 9000);
	CHECK(!OUT && AX[0] == -15000 && !AX[2]);
	step(10, 0, 0, 0);

	/* Select held for long and let go: nothing */
	step(10, B(IN_SELECT), 0, 0);
	step(800, 0, 0, 0);
	CHECK(!OUT);

	/* aiming and shooting while looking; aiming goes on without Select */
	step(10, B(IN_SELECT), 0, 0);
	step(10, B(IN_SELECT) | B(IN_L2), 5000, 0);
	CHECK(OUT == B(IN_L2) && AX[2] == 5000);
	step(10, B(IN_SELECT) | B(IN_L2) | B(IN_R2), 5000, 0);
	CHECK(OUT == (B(IN_L2) | B(IN_R2)));
	step(10, B(IN_L2), 5000, 0);
	CHECK(OUT == B(IN_L2) && AX[0] == 5000);
	step(10, 0, 0, 0);

	/* the stick buttons, held; L is no L when Select goes first */
	step(10, B(IN_SELECT), 0, 0);
	step(10, B(IN_SELECT) | B(IN_L), 0, 0);
	CHECK(OUT == B(IN_L3));
	step(300, B(IN_SELECT) | B(IN_L) | B(IN_R), 0, 0);
	CHECK(OUT == (B(IN_L3) | B(IN_R3)));
	step(10, B(IN_L), 0, 0);
	CHECK(!OUT);
	step(10, 0, 0, 0);

	/* L from before stays L */
	step(10, B(IN_L), 0, 0);
	step(10, B(IN_SELECT) | B(IN_L), 0, 0);
	CHECK(OUT == B(IN_L));
	step(10, 0, 0, 0);
	step(200, 0, 0, 0);

	/* the hotkeys do not reach the PC, nor does Back */
	step(10, B(IN_SELECT), 0, 0);
	step(10, B(IN_SELECT) | B(IN_X), 0, 0);
	CHECK(!OUT);
	step(10, B(IN_X), 0, 0);
	CHECK(!OUT);
	step(10, 0, 0, 0);
	CHECK(!OUT);
}

int main(void)
{
	pads();
	printf("%s\n", g_bad ? "one stick: FAILED" : "one stick: ok");
	return g_bad != 0;
}
