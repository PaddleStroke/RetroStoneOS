/*
 * covers_img.c - the image part of rsos-covers: decode the server's PNG,
 * scale it to fit, write a JPEG. Built with the vendored stb headers in their
 * own translation unit (their style, not our extra warnings: update.mk).
 *
 * The JPEG gets a comment (COM segment) that tells a cover the download
 * picked by itself from one the player chose: a later download in another
 * style replaces only the first kind. The mark is in the file, so it stays
 * right when the game is renamed or moved to another drive.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "../../third_party/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../../third_party/stb/stb_image_write.h"

#include "covers_img.h"

/* Box filter: every output pixel averages the input pixels it covers. */
static unsigned char *scale(const unsigned char *src, int w, int h, int nw, int nh)
{
	unsigned char *dst = malloc((size_t)nw * nh * 3);

	if (!dst)
		return NULL;
	for (int y = 0; y < nh; y++) {
		int y0 = y * h / nh, y1 = (y + 1) * h / nh;

		if (y1 <= y0)
			y1 = y0 + 1;
		for (int x = 0; x < nw; x++) {
			int x0 = x * w / nw, x1 = (x + 1) * w / nw;
			unsigned sum[3] = { 0, 0, 0 }, n = 0;

			if (x1 <= x0)
				x1 = x0 + 1;
			for (int yy = y0; yy < y1 && yy < h; yy++)
				for (int xx = x0; xx < x1 && xx < w; xx++) {
					const unsigned char *p = src + ((size_t)yy * w + xx) * 3;

					sum[0] += p[0];
					sum[1] += p[1];
					sum[2] += p[2];
					n++;
				}
			for (int c = 0; c < 3; c++)
				dst[((size_t)y * nw + x) * 3 + c] = (unsigned char)(n ? sum[c] / n : 0);
		}
	}
	return dst;
}

#define QUALITY 85
#define JFIF_LEN 20                  /* SOI and the JFIF header; the comment comes after them */
#define TABLES_LEN (JFIF_LEN + 5 + 64 + 1 + 64)   /* ... and the two quantisation tables */

static const char g_mark_auto[] = "RetroStoneOS cover: automatic";
static const char g_mark_chosen[] = "RetroStoneOS cover: chosen";

struct jpeg {
	unsigned char *b;
	size_t len, cap;
	bool failed;
};

static void jpeg_data(void *user, void *data, int size)
{
	struct jpeg *j = user;

	if (j->failed)
		return;
	if (j->len + (size_t)size > j->cap) {
		size_t cap = j->cap ? j->cap * 2 : 65536;
		unsigned char *nb;

		while (cap < j->len + (size_t)size)
			cap *= 2;
		nb = realloc(j->b, cap);
		if (!nb) {
			j->failed = true;
			return;
		}
		j->b = nb;
		j->cap = cap;
	}
	memcpy(j->b + j->len, data, (size_t)size);
	j->len += (size_t)size;
}

/* 0, or COVERS_IMG_IO: also when the last bytes find no room (a full card
 * says so only at the flush or the close) */
static int jpeg_save(const struct jpeg *j, const char *mark, const char *path)
{
	size_t ml = strlen(mark);
	const unsigned char com[4] = { 0xff, 0xfe, 0, (unsigned char)(ml + 2) };
	FILE *f = fopen(path, "wb");
	bool ok;
	int e;

	if (!f)
		return COVERS_IMG_IO;
	ok = fwrite(j->b, 1, JFIF_LEN, f) == JFIF_LEN && fwrite(com, 1, sizeof(com), f) == sizeof(com) &&
	     fwrite(mark, 1, ml, f) == ml && fwrite(j->b + JFIF_LEN, 1, j->len - JFIF_LEN, f) == j->len - JFIF_LEN &&
	     fflush(f) == 0;
	e = errno;
	if (fclose(f) != 0 && ok) {
		e = errno;
		ok = false;
	}
	errno = e;
	return ok ? 0 : COVERS_IMG_IO;
}

/* A cover of RetroStoneOS 0.1.7 or older has no comment, and all of them were
 * picked by the download: they start as this writer starts every file (its
 * header with both tables in one segment, at our quality). */
static bool jpeg_is_old(const unsigned char *b, size_t n)
{
	static const unsigned char black[3];
	struct jpeg j = { 0 };
	bool same;

	stbi_write_jpg_to_func(jpeg_data, &j, 1, 1, 3, black, QUALITY);
	same = !j.failed && j.len >= TABLES_LEN && n >= TABLES_LEN && !memcmp(j.b, b, TABLES_LEN);
	free(j.b);
	return same;
}

/* Does the file start with the comment mark? */
static bool has_mark(const unsigned char *b, size_t n, const char *mark)
{
	size_t ml = strlen(mark);

	return n >= JFIF_LEN + 4 + ml && b[JFIF_LEN] == 0xff && b[JFIF_LEN + 1] == 0xfe &&
	       b[JFIF_LEN + 3] == ml + 2 && !memcmp(b + JFIF_LEN + 4, mark, ml);
}

enum origin { NO_FILE, OWN, AUTO, CHOSEN };

static enum origin origin_of(const char *path)
{
	unsigned char b[TABLES_LEN];
	FILE *f = fopen(path, "rb");
	size_t n;

	if (!f)
		return errno == ENOENT ? NO_FILE : OWN;
	n = fread(b, 1, sizeof(b), f);
	fclose(f);
	if (has_mark(b, n, g_mark_chosen))
		return CHOSEN;
	return has_mark(b, n, g_mark_auto) || jpeg_is_old(b, n) ? AUTO : OWN;
}

bool covers_img_is_auto(const char *path)
{
	return origin_of(path) == AUTO;
}

bool covers_img_is_own(const char *path)
{
	return origin_of(path) == OWN;
}

int covers_img_write(const void *data, size_t len, int max, bool chosen, const char *path)
{
	int w, h, n, nw, nh, r;
	unsigned char *px, *out;
	struct jpeg j = { 0 };

	if (len > 64u * 1024 * 1024)
		return COVERS_IMG_BAD;
	px = stbi_load_from_memory(data, (int)len, &w, &h, &n, 3);
	if (!px)
		return COVERS_IMG_BAD;
	nw = w;
	nh = h;
	if (w > max || h > max) {
		if (w >= h) {
			nw = max;
			nh = (int)((int64_t)h * max / w);
		} else {
			nh = max;
			nw = (int)((int64_t)w * max / h);
		}
		if (nw < 1)
			nw = 1;
		if (nh < 1)
			nh = 1;
	}
	out = (nw == w && nh == h) ? px : scale(px, w, h, nw, nh);
	if (!out) {
		stbi_image_free(px);
		return COVERS_IMG_BAD;
	}
	r = stbi_write_jpg_to_func(jpeg_data, &j, nw, nh, 3, out, QUALITY) && !j.failed && j.len > TABLES_LEN ?
	    jpeg_save(&j, chosen ? g_mark_chosen : g_mark_auto, path) : COVERS_IMG_BAD;
	if (out != px)
		free(out);
	stbi_image_free(px);
	free(j.b);
	return r;
}
