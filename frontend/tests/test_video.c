/*
 * test_video.c - the Movies section (src/video.c, docs/movies.md): what a
 * file is, whether the console plays it, the saved place, and the buttons as
 * the player gets them (a socket stands in for mpv).
 *   test_video <work dir>   (it exists; files of an earlier run may be there)
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "../src/video.h"

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); g_fail++; } else { printf("  ok: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void put(const char *path, const char *text, int mode)
{
	FILE *f = fopen(path, "w");

	if (!f) {
		printf("%s: %s\n", path, strerror(errno));
		exit(1);
	}
	fputs(text, f);
	fclose(f);
	chmod(path, (mode_t)mode);
}

static enum video_fit fit(const char *codec, const char *pix, int w, int h, double fps)
{
	struct video_info vi = { .width = w, .height = h, .fps = fps };

	snprintf(vi.codec, sizeof(vi.codec), "%s", codec);
	snprintf(vi.pix_fmt, sizeof(vi.pix_fmt), "%s", pix);
	return video_fits(&vi);
}

static void test_files(void)
{
	const char *player = "./player";
	struct video_info vi;
	struct timespec a, b;

	printf("what a file is\n");
	CHECK(video_parse_probe("codec_name=h264\nprofile=High\nwidth=1920\nheight=1080\npix_fmt=yuv420p\n"
				"avg_frame_rate=24000/1001\n", &vi) &&
	      !strcmp(vi.codec, "h264") && vi.width == 1920 && vi.height == 1080 && vi.fps > 23.9 && vi.fps < 24 &&
	      video_on_chip(&vi), "H.264 1080p24 is read, for the video engine");
	CHECK(video_parse_probe("codec_name=hevc\r\nwidth=3840\r\nheight=2160\r\npix_fmt=yuv420p10le\r\n"
				"avg_frame_rate=0/0\r\ncodec_name=mjpeg\nwidth=10\nheight=10\n", &vi) &&
	      !strcmp(vi.codec, "hevc") && vi.width == 3840 && vi.fps == 0 && !strcmp(vi.pix_fmt, "yuv420p10le"),
	      "the first video track counts, no frame rate is no error");
	CHECK(!video_parse_probe("", &vi) && !video_parse_probe("codec_name=aac\n", &vi) &&
	      !video_parse_probe("width=5\nheight=5", &vi), "no video in it");
	CHECK(!strcmp(video_codec_label("hevc"), "H.265") && !strcmp(video_codec_label("theora"), "theora"), "names");

	printf("what the console plays\n");
	CHECK(fit("h264", "yuv420p", 1920, 1080, 24) == VIDEO_FITS && fit("h264", "yuv420p", 1920, 1080, 30) == VIDEO_FITS &&
	      fit("h264", "yuv420p", 1280, 720, 60) == VIDEO_FITS && fit("mpeg2video", "yuv420p", 720, 576, 25) == VIDEO_FITS,
	      "H.264 up to 1080p30 and 720p60, DVD video");
	CHECK(fit("h264", "yuv420p", 1920, 1080, 60) == VIDEO_TOO_MUCH, "not 1080p60");
	CHECK(fit("h264", "yuv420p", 3840, 2160, 24) == VIDEO_TOO_MUCH && fit("hevc", "yuv420p10le", 3840, 2160, 24) == VIDEO_TOO_MUCH,
	      "not 4K, in no format");
	CHECK(fit("hevc", "yuv420p", 1920, 1080, 24) == VIDEO_TOO_MUCH && fit("hevc", "yuv420p", 1280, 720, 24) == VIDEO_TOO_MUCH &&
	      fit("vp9", "yuv420p", 1280, 720, 30) == VIDEO_TOO_MUCH && fit("av1", "yuv420p", 320, 240, 24) == VIDEO_TOO_MUCH,
	      "no H.265 or VP9 in HD, no AV1");
	CHECK(fit("hevc", "yuv420p", 854, 480, 24) == VIDEO_FITS && fit("h264", "yuv420p10le", 1280, 720, 24) == VIDEO_TOO_MUCH &&
	      fit("h264", "yuv420p10le", 854, 480, 24) == VIDEO_HEAVY, "small ones in software, 10-bit costs more");
	CHECK(fit("mpeg4", "yuv420p", 720, 576, 25) == VIDEO_FITS && fit("mpeg4", "yuv420p", 1280, 720, 30) == VIDEO_HEAVY,
	      "MPEG-4 (DivX, Xvid)");
	CHECK(fit("", "", 0, 0, 0) == VIDEO_FITS, "an unknown file is tried");

	printf("asking the player\n");
	put(player, "#!/bin/sh\n[ \"$1\" = --probe ] && [ \"$2\" = \"/a b'c.mkv\" ] || exit 1\n"
	    "echo codec_name=vp8\necho width=640\necho height=360\necho avg_frame_rate=25/1\necho noise >&2\n", 0755);
	CHECK(video_probe(player, "/a b'c.mkv", &vi, 5000, NULL) && !strcmp(vi.codec, "vp8") && vi.fps == 25,
	      "a name with a space and a quote");
	CHECK(!video_probe(player, "/other.mkv", &vi, 5000, NULL) && !vi.codec[0], "a file it cannot read");
	put(player, "#!/bin/sh\necho codec_name=h264\nsleep 30 & wait\n", 0755);
	clock_gettime(CLOCK_MONOTONIC, &a);
	CHECK(!video_probe(player, "/x", &vi, 400, NULL), "a drive that does not answer");
	clock_gettime(CLOCK_MONOTONIC, &b);
	CHECK(b.tv_sec - a.tv_sec < 4, "is not waited for");
}

static void test_place(void)
{
	const char *base = "movies", *f1 = "sd/Film.mkv", *f2 = "m2/Film.mkv";
	char d1[800], d2[800], p[900];

	printf("the place in a film\n");
	mkdir(base, 0755);
	mkdir("sd", 0755);
	mkdir("m2", 0755);
	put(f1, "12345", 0644);
	put(f2, "12345", 0644);
	video_place_dir(base, f1, d1, sizeof(d1));
	video_place_dir(base, f2, d2, sizeof(d2));
	CHECK(!strcmp(d1, d2) && !strncmp(d1, base, strlen(base)) && strlen(d1) == strlen(base) + 17,
	      "the same film on another drive keeps it");
	put(f2, "123456", 0644);
	video_place_dir(base, f2, d2, sizeof(d2));
	CHECK(strcmp(d1, d2), "another file of that name does not");
	snprintf(p, sizeof(p), "%s/ABCDEF", d1);
	unlink(p);
	rmdir(d1);
	CHECK(!video_has_place(base, f1), "never started");
	mkdir(d1, 0755);
	CHECK(!video_has_place(base, f1), "seen to the end (an empty folder)");
	put(p, "start=12\n", 0644);
	CHECK(video_has_place(base, f1), "left in the middle");
	video_forget_place(base, f1);
	CHECK(!video_has_place(base, f1) && access(f1, R_OK) == 0, "started over: the old place goes, not the film");
	video_forget_place(base, "sd/Never seen.mkv");
}

/* what the "player" got since the last call */
static const char *got(int fd)
{
	static char buf[4096];
	ssize_t n = recv(fd, buf, sizeof(buf) - 1, MSG_DONTWAIT);

	buf[n > 0 ? n : 0] = 0;
	return buf;
}

static int count(const char *s, const char *what)
{
	int n = 0;

	for (; (s = strstr(s, what)); s += strlen(what))
		n++;
	return n;
}

static void test_remote(void)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	struct video_remote r;
	int srv, fd;
	const char *g;

	printf("the buttons\n");
	strcpy(a.sun_path, "sock");
	unlink(a.sun_path);
	video_remote_init(&r, a.sun_path);
	video_remote_poll(&r);
	CHECK(r.fd < 0 && video_remote_button(&r, IN_B, IN_NAV_PRESS, 1) == 0, "the player is not there yet");
	srv = socket(AF_UNIX, SOCK_STREAM, 0);
	if (bind(srv, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(srv, 2) < 0) {
		printf("bind %s: %s\n", a.sun_path, strerror(errno));
		exit(1);
	}
	video_remote_poll(&r);
	fd = accept(srv, NULL, NULL);
	CHECK(r.fd >= 0 && strstr(got(fd), "[\"observe_property\",1,\"pause\"]"), "connected: asks to be told of pauses");
	CHECK(video_remote_button(&r, IN_A, IN_NAV_PRESS, 1000) == 1 && (g = got(fd)) && strstr(g, "[\"cycle\",\"pause\"]") &&
	      strstr(g, "write-watch-later-config") && g[strlen(g) - 1] == '\n', "A pauses and saves the place");
	CHECK(video_remote_button(&r, IN_A, IN_NAV_REPEAT, 2000) == 1 && !*got(fd) &&
	      video_remote_button(&r, IN_A, IN_NAV_RELEASE, 2010) == 1 && !*got(fd), "held or let go: nothing more");
	video_remote_button(&r, IN_RIGHT, IN_NAV_PRESS, 3000);
	for (int t = 3070; t < 4000; t += 70)
		video_remote_button(&r, IN_RIGHT, IN_NAV_REPEAT, t);
	g = got(fd);
	CHECK(count(g, "\"seek\",10,") == 3 || count(g, "\"seek\",10,") == 4, "Right held for a second: %d steps",
	      count(g, "\"seek\",10,"));
	video_remote_button(&r, IN_DOWN, IN_NAV_PRESS, 5000);
	CHECK(strstr(got(fd), "\"seek\",-60,\"relative+keyframes\"]"), "Down: a minute back");
	video_remote_button(&r, IN_X, IN_NAV_PRESS, 6000);
	g = got(fd);
	CHECK(strstr(g, "[\"cycle\",\"sid\"]") && strstr(g, "[\"expand-properties\",\"show-text\",\"Subtitles: ${"),
	      "X: the next subtitles, named");
	/* the last sound track, then mpv's "none": the first one is asked for */
	video_remote_button(&r, IN_Y, IN_NAV_PRESS, 6500);
	g = got(fd);
	CHECK(count(g, "[\"cycle\",\"aid\"]") == 1 && strstr(g, "\"Sound: ${"), "Y: the next language, named");
	for (int i = 0; i < 2; i++) {
		g = "{\"event\":\"property-change\",\"id\":2,\"name\":\"aid\",\"data\":false}\n";
		send(fd, g, strlen(g), 0);
		video_remote_poll(&r);
		g = got(fd);
		CHECK(count(g, "[\"cycle\",\"aid\"]") == !i, i ? "a film without sound: asked once" : "never silent: on to the first one");
	}
	video_remote_button(&r, IN_Y, IN_NAV_PRESS, 7000);
	got(fd);
	g = "{\"event\":\"property-change\",\"id\":2,\"name\":\"aid\",\"data\":2}\n";
	send(fd, g, strlen(g), 0);
	video_remote_poll(&r);
	CHECK(!*got(fd), "a track is there: nothing more");
	video_remote_text(&r, "a \"b\" \\ c\nd", 500);
	CHECK(strstr(got(fd), "\"a \\\"b\\\" \\\\ c\\nd\",500]}\n"), "text is escaped");

	/* in two pieces, with other events around it */
	g = "{\"event\":\"file-loaded\"}\n{\"event\":\"property-change\",\"id\":1,\"na";
	send(fd, g, strlen(g), 0);
	video_remote_poll(&r);
	CHECK(!r.paused, "half a line changes nothing");
	g = "me\":\"pause\",\"data\":true}\n";
	send(fd, g, strlen(g), 0);
	video_remote_poll(&r);
	CHECK(r.paused, "the player says it is paused");
	for (int i = 0; i < 200; i++) {
		g = "{\"request_id\":0,\"error\":\"success\"}\n";
		send(fd, g, strlen(g), 0);
	}
	g = "{\"event\":\"property-change\",\"id\":1,\"name\":\"pause\",\"data\":false}\n";
	send(fd, g, strlen(g), 0);
	video_remote_poll(&r);
	CHECK(!r.paused, "and that it goes on (after 200 answers)");
	CHECK(video_remote_button(&r, IN_B, IN_NAV_PRESS, 9000) == 2 && strstr(got(fd), "[\"quit\"]"), "B: back to the menu");
	close(fd);
	video_remote_poll(&r);
	CHECK(r.fd < 0 && !video_remote_send(&r, "{}"), "the player has gone: no crash");
	video_remote_close(&r);
	close(srv);
}

int main(int argc, char **argv)
{
	if (argc < 2 || chdir(argv[1]) < 0) {
		fprintf(stderr, "test_video <work dir>\n");
		return 2;
	}
	test_files();
	test_place();
	test_remote();
	printf(g_fail ? "test_video: %d FAILED\n" : "test_video: all passed\n", g_fail);
	return g_fail ? 1 : 0;
}
