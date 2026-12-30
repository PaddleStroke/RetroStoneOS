/*
 * why.h - how rsos-stream ends: its exit status. The menu makes sentences of
 * them in the player's language (src/ui/steam_ui.c); on the command line the
 * program says it itself. The numbers only have to agree between the two and in
 * the tests (tests/stream-menu.sh, stream.mk): 10 to 25, in this order.
 */
#ifndef RSOS_STREAM_WHY_H
#define RSOS_STREAM_WHY_H

enum stream_why {
	WHY_OK = 0,              /* over: the player or the PC ended it */
	WHY_FAILED = 1,          /* the rest */
	WHY_USAGE = 2,
	WHY_STOPPED = 3,         /* the player gave up before it began */
	WHY_NO_NETWORK = 10,
	WHY_NO_PC,               /* nothing answers at that name or address */
	WHY_NO_ANSWER,           /* the PC is there, Steam does not go on */
	WHY_NOT_SIGNED_IN,
	WHY_OFFLINE,
	WHY_DENIED,
	WHY_CODE,                /* not typed in time, or a wrong one */
	WHY_BUSY,
	WHY_LOCKED,              /* Windows shows its lock screen */
	WHY_SWITCHED_OFF,        /* Remote Play, in Steam's settings */
	WHY_PIN,                 /* Steam wants a security code of its own */
	WHY_DRIVERS,
	WHY_GAME,                /* the game did not start on the PC */
	WHY_NO_STREAM,           /* agreed on, but nothing comes: a firewall */
	WHY_BROKE_OFF,
	WHY_NO_VIDEO = 25,       /* the video engine is not there */
};

#endif
