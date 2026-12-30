/*
 * covers_film.h - posters and details of films for rsos-covers
 * (covers_film.c), and what it uses of rsos-covers.c.
 */
#ifndef RSOS_COVERS_FILM_H
#define RSOS_COVERS_FILM_H

#include <stdbool.h>
#include <stddef.h>

#include "http.h"

#define FILM_SYSTEM "movies"

/* What a video's file name says. */
struct film_name {
	char title[200];
	int year;                     /* 0: none */
	int season, episode;          /* 0: not an episode of a series */
};

void film_parse_name(const char *stem, struct film_name *q);

/* A video whose film is wanted. */
struct film_job {
	/* <folder>/media/covers/<file name without extension>.jpg: the poster;
	 * <...>.nfo next to it gets the details */
	const char *jpg;
	bool keep;                    /* a poster that is there stays */
	int state;                    /* out: 1 found, 0 no such film, -1 failed */
};

/* The films of up to FILM_BATCH videos. step(n, user): n of them are done.
 * RSU_OK, or why requests failed (the jobs with state -1). */
#define FILM_BATCH 15
enum rsu_err film_batch(struct film_job *jobs, int n, int max, void (*step)(int done, void *user), void *user);

/* One film the player chose: the Wikipedia article ("Title" or "Title | year",
 * as film_suggest() writes it). 1, 0 no such article, -1 failed (*ep, err). */
int film_get(const char *jpg, const char *article, int max, enum rsu_err *ep, char *err, size_t errn);

/* The films and series closest to query, best first, one per line in out:
 * "film TAB Title | year". How many, or -1 (*ep, err; RSU_OK: out). */
int film_suggest(const char *query, const char *out, int max, enum rsu_err *ep, char *err, size_t errn);

/* ---- rsos-covers.c */
struct membuf {
	char *b;
	size_t len, cap, max;
};

int mem_data(const void *data, size_t n, void *user);
void url_encode(const char *s, char *out, size_t n);
void norm_title(const char *s, char *out, size_t n, int *disc);
void http_opts_init(struct http_opts *o);
void stem_of(const char *path, char *out, size_t n);

#endif
