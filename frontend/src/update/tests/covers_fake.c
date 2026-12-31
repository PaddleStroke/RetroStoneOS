/*
 * covers_fake.c - stands in for http.c and the drive's free space in the test
 * of rsos-covers (covers_test.sh): a thumbnail server with "Game 1".."Game
 * 99" and a picture of 2 x 2 dots, no network needed. COVERS_FAKE is one letter per request, '.' answered,
 * 'x' a network error; the last letter goes on for the requests after it.
 * Every request is a line on stdout.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

#include "http.h"

static const unsigned char g_png[] = {
	0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
	0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x02, 0x00, 0x00, 0x00, 0xfd, 0xd4, 0x9a,
	0x73, 0x00, 0x00, 0x00, 0x14, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xf8, 0xcf, 0xc0, 0xc0,
	0x00, 0xc2, 0x0c, 0xff, 0xff, 0xff, 0xff, 0x0f, 0x00, 0x1f, 0xee, 0x05, 0xfb, 0x60, 0x6c, 0x70,
	0xf2, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

enum rsu_err http_get(const struct http_opts *o, const char *url, int64_t from, int64_t to,
		      http_head_fn head, http_data_fn data, void *user, struct http_resp *resp,
		      char *err, size_t errlen)
{
	static size_t n;
	const char *plan = getenv("COVERS_FAKE");
	char c = plan[n + 1 < strlen(plan) ? n : strlen(plan) - 1];

	(void)o, (void)from, (void)to, (void)head, (void)resp;
	n++;
	printf("GET %c %s\n", c, url);
	if (c == 'x') {
		snprintf(err, errlen, "no route to host");
		return RSU_E_NETWORK;
	}
	if (url[strlen(url) - 1] == '/') {
		for (int i = 1; i < 100; i++) {
			char a[64];
			int l = snprintf(a, sizeof(a), "<a href=\"Game%%20%d.png\">\n", i);

			data(a, (size_t)l, user);
		}
	} else {
		data(g_png, sizeof(g_png), user);
	}
	return RSU_OK;
}

/* COVERS_FAKE_FREE: the free bytes of every drive (unset: plenty) */
int statvfs(const char *path, struct statvfs *b)
{
	const char *v = getenv("COVERS_FAKE_FREE");

	(void)path;
	memset(b, 0, sizeof(*b));
	b->f_bsize = b->f_frsize = 1;
	b->f_bavail = v ? (fsblkcnt_t)atoll(v) : 1u << 30;
	return 0;
}
