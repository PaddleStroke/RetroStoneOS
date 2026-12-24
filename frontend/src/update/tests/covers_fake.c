/*
 * covers_fake.c - stands in for http.c and covers_img.c in the test of
 * rsos-covers (covers_test.sh): a thumbnail server with "Game 1".."Game 99",
 * no network needed. COVERS_FAKE is one letter per request, '.' answered,
 * 'x' a network error; the last letter goes on for the requests after it.
 * Every request is a line on stdout.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "covers_img.h"
#include "http.h"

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
		data("png", 3, user);
	}
	return RSU_OK;
}

int covers_img_write(const void *data, size_t len, int max, int quality, const char *path)
{
	FILE *f = fopen(path, "w");

	(void)max, (void)quality;
	if (!f)
		return -1;
	fwrite(data, 1, len, f);
	return fclose(f) ? -1 : 0;
}
