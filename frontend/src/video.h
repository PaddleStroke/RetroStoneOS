/*
 * video.h - the Movies section (docs/movies.md): what the menu needs to play
 * a video file with /usr/bin/rsos-video (mpv).
 *
 *  - before the start: what the file is (ffprobe) and whether this console
 *    can play it;
 *  - the place in each film: a folder per film under /data/rsos/movies that
 *    mpv writes when it quits and deletes when the film has ended;
 *  - while it plays: the buttons, as mpv commands over its socket. The menu
 *    reads the controllers as always, so every pad set up in Settings works.
 *
 * No global state; nothing here touches the display.
 */
#ifndef RSOS_VIDEO_H
#define RSOS_VIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "input/input.h"

struct video_info {
	char codec[24];          /* ffprobe's name: "h264", "hevc", "mpeg4"... "" = unknown */
	char pix_fmt[24];        /* "yuv420p", "yuv420p10le"... */
	int width, height;
	double fps;              /* 0 = unknown */
};

enum video_fit {
	VIDEO_FITS = 0,          /* plays well (or nothing is known about it) */
	VIDEO_HEAVY,             /* plays, maybe not smoothly */
	VIDEO_TOO_MUCH,          /* not on this console: 4K, H.265 in HD... */
};

/* Reads rsos-video --probe's "key=value" lines. False: no video in them. */
bool video_parse_probe(const char *text, struct video_info *vi);
/* Runs `player --probe file`, calling idle() (may be NULL) every 50 ms.
 * False when it gave nothing within timeout_ms: play the file anyway. */
bool video_probe(const char *player, const char *file, struct video_info *vi, int timeout_ms, void (*idle)(void));
/* Decoded by the A20's video engine (else by the processor). */
bool video_on_chip(const struct video_info *vi);
enum video_fit video_fits(const struct video_info *vi);
/* "H.265" for "hevc"; an unknown name as it is. */
const char *video_codec_label(const char *codec);

/* The folder of a film's place: <base>/<16 hex digits>, from the file's name
 * and size, so that it is found again after "Move games" to another drive. */
void video_place_dir(const char *base, const char *file, char *out, size_t n);
bool video_has_place(const char *base, const char *file);
/* From the beginning: the old place goes (mpv keeps it, even at the end). */
void video_forget_place(const char *base, const char *file);

/* mpv's command socket. */
struct video_remote {
	char path[100];
	int fd;                  /* -1 = not connected (yet) */
	bool paused;             /* mpv said so */
	bool sound_next;         /* Y was pressed: "no sound" is not a choice */
	int64_t seek_at;         /* last repeated seek */
	char line[512];          /* a line received in pieces */
	size_t len;
};

void video_remote_init(struct video_remote *r, const char *path);
void video_remote_close(struct video_remote *r);
/* Connects once mpv listens and reads what it says. */
void video_remote_poll(struct video_remote *r);
/* One JSON command line, without the newline. False: not connected. */
bool video_remote_send(struct video_remote *r, const char *json);
/* Text on the film for ms milliseconds. */
bool video_remote_text(struct video_remote *r, const char *text, int ms);
/* A button: 1 = sent (or nothing to do), 0 = the player does not listen yet,
 * 2 = the player was asked to quit. */
int video_remote_button(struct video_remote *r, enum input_btn btn, enum input_nav_type type, int64_t now_ms);

#endif
