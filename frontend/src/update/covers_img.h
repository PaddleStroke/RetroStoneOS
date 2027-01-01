/*
 * covers_img.h - rsos-covers' image step (covers_img.c).
 */
#ifndef RSOS_COVERS_IMG_H
#define RSOS_COVERS_IMG_H

#include <stdbool.h>
#include <stddef.h>

/* Decodes a PNG/JPEG in memory, scales it to fit max x max (aspect kept,
 * never enlarged) and writes a JPEG to path, with a comment that says how it
 * came there. 0, COVERS_IMG_BAD when it cannot be decoded, COVERS_IMG_IO when
 * the file cannot be written (errno; ENOSPC: the card is full). */
enum { COVERS_IMG_BAD = -1, COVERS_IMG_IO = -2 };
int covers_img_write(const void *data, size_t len, int max, bool chosen, const char *path);

/* Is the JPEG at path one that Download game covers got by itself? Not one
 * that was picked in Choose cover, nor a picture of the player's own. */
bool covers_img_is_auto(const char *path);

/* Is the file at path there and not one of this writer's (neither got by
 * itself nor picked in Choose cover)? Then it is the player's own picture. */
bool covers_img_is_own(const char *path);

#endif
