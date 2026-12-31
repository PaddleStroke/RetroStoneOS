/* video.c - the Movies section, see video.h and docs/movies.md */
#include "video.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "i18n/i18n.h"
#include "ui/util.h"

/* ------------------------------------------------------------- the file */
bool video_parse_probe(const char *text, struct video_info *vi)
{
	memset(vi, 0, sizeof(*vi));
	while (text && *text) {
		const char *nl = strchr(text, '\n');
		size_t l = nl ? (size_t)(nl - text) : strlen(text);
		char line[128], *eq;

		if (l < sizeof(line)) {
			memcpy(line, text, l);
			line[l] = 0;
			line[strcspn(line, "\r")] = 0;
			if ((eq = strchr(line, '='))) {
				const char *v = eq + 1;

				*eq = 0;
				if (!strcmp(line, "codec_name")) {
					if (vi->codec[0])
						break;          /* a second video track */
					strlcpy_(vi->codec, v, sizeof(vi->codec));
				} else if (!strcmp(line, "pix_fmt")) {
					strlcpy_(vi->pix_fmt, v, sizeof(vi->pix_fmt));
				} else if (!strcmp(line, "width")) {
					vi->width = atoi(v);
				} else if (!strcmp(line, "height")) {
					vi->height = atoi(v);
				} else if (!strcmp(line, "avg_frame_rate")) {
					int num = 0, den = 0;

					if (sscanf(v, "%d/%d", &num, &den) == 2 && num > 0 && den > 0)
						vi->fps = (double)num / den;
				}
			}
		}
		text = nl ? nl + 1 : NULL;
	}
	return vi->codec[0] && vi->width > 0 && vi->height > 0;
}

static int64_t mono_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

bool video_probe(const char *player, const char *file, struct video_info *vi, int timeout_ms, void (*idle)(void))
{
	char out[1024];
	size_t n = 0;
	int p[2], st;
	int64_t end = mono_ms() + timeout_ms;
	bool eof = false;
	pid_t pid;

	memset(vi, 0, sizeof(*vi));
	if (pipe2(p, O_CLOEXEC) < 0)
		return false;
	pid = fork();
	if (pid < 0) {
		close(p[0]);
		close(p[1]);
		return false;
	}
	if (pid == 0) {
		sigset_t none;

		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		signal(SIGPIPE, SIG_DFL);
		setsid();
		dup2(p[1], 1);
		execl("/bin/sh", "sh", player, "--probe", file, (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	while (!eof && mono_ms() < end) {
		struct pollfd pfd = { .fd = p[0], .events = POLLIN };

		if (idle)
			idle();
		if (poll(&pfd, 1, 50) <= 0)
			continue;
		for (;;) {
			char drop[256];
			bool room = n < sizeof(out) - 1;
			ssize_t r = room ? read(p[0], out + n, sizeof(out) - 1 - n) : read(p[0], drop, sizeof(drop));

			if (r > 0) {
				if (room)
					n += (size_t)r;
				continue;
			}
			if (r == 0)
				eof = true;
			break;
		}
	}
	close(p[0]);
	kill(-pid, SIGKILL);          /* gone already, unless it took too long */
	kill(pid, SIGKILL);
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	out[n] = 0;
	return eof && video_parse_probe(out, vi);
}

const char *video_codec_label(const char *codec)
{
	static const struct { const char *id, *label; } t[] = {
		{ "h264", "H.264" }, { "hevc", "H.265" }, { "av1", "AV1" }, { "vp9", "VP9" }, { "vp8", "VP8" },
		{ "mpeg2video", "MPEG-2" }, { "mpeg1video", "MPEG-1" }, { "mpeg4", "MPEG-4" }, { "vc1", "VC-1" },
		{ "wmv3", "WMV" }, { "msmpeg4v3", "DivX 3" }, { "mjpeg", "Motion JPEG" }, { "prores", "ProRes" },
	};

	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		if (!strcmp(t[i].id, codec))
			return t[i].label;
	return codec;
}

static bool eight_bit_420(const struct video_info *vi)
{
	return !vi->pix_fmt[0] || !strcmp(vi->pix_fmt, "yuv420p") || !strcmp(vi->pix_fmt, "yuvj420p") ||
	       !strcmp(vi->pix_fmt, "nv12");
}

bool video_on_chip(const struct video_info *vi)
{
	return (!strcmp(vi->codec, "h264") || !strcmp(vi->codec, "mpeg2video") || !strcmp(vi->codec, "vp8")) &&
	       eight_bit_420(vi) && vi->width <= 1920 && vi->height <= 1088;
}

/*
 * Measured on the console (docs/movies.md): the video engine decodes 84
 * million pixels a second (1080p at 40 frames a second); the processor 20
 * million of H.264 and 53 million of MPEG-2, and it also has to draw them.
 */
enum video_fit video_fits(const struct video_info *vi)
{
	double load = vi->width * (double)vi->height * (vi->fps > 0 ? vi->fps : 25) / 1e6;
	double ok, max;

	if (!vi->codec[0])
		return VIDEO_FITS;
	if (video_on_chip(vi)) {
		ok = 64;                 /* 1080p30, 720p60 */
		max = 84;
	} else if (!strcmp(vi->codec, "av1")) {
		return VIDEO_TOO_MUCH;   /* no software decoder in the image */
	} else if (!strcmp(vi->codec, "h264") || !strcmp(vi->codec, "hevc") || !strcmp(vi->codec, "vp9") ||
		   !strcmp(vi->codec, "vc1") || !strcmp(vi->codec, "wmv3") || !strcmp(vi->codec, "vp8")) {
		ok = 12.5;               /* 854x480 at 30 */
		max = 18;                /* 1024x576 at 30 */
	} else {
		ok = 23;                 /* MPEG-4 and older: 1280x720 at 25 */
		max = 32;
	}
	if (!eight_bit_420(vi)) {        /* 10-bit, 4:2:2, 4:4:4 */
		ok /= 1.6;
		max /= 1.6;
	}
	return load <= ok ? VIDEO_FITS : load <= max ? VIDEO_HEAVY : VIDEO_TOO_MUCH;
}

/* ------------------------------------------------------------ the place */
void video_place_dir(const char *base, const char *file, char *out, size_t n)
{
	const char *name = strrchr(file, '/');
	uint64_t h = 0xcbf29ce484222325ull;      /* FNV-1a */
	struct stat st;
	char size[24];

	name = name ? name + 1 : file;
	snprintf(size, sizeof(size), "/%lld", stat(file, &st) == 0 ? (long long)st.st_size : 0ll);
	for (const char *p = name; *p; p++)
		h = (h ^ (unsigned char)*p) * 0x100000001b3ull;
	for (const char *p = size; *p; p++)
		h = (h ^ (unsigned char)*p) * 0x100000001b3ull;
	snprintf(out, n, "%s/%016llx", base, (unsigned long long)h);
}

bool video_has_place(const char *base, const char *file)
{
	char dir[1200];
	struct dirent *de;
	bool found = false;
	DIR *d;

	video_place_dir(base, file, dir, sizeof(dir));
	d = opendir(dir);
	while (d && !found && (de = readdir(d)))
		found = de->d_name[0] != '.';
	if (d)
		closedir(d);
	return found;
}

void video_forget_place(const char *base, const char *file)
{
	char dir[1200], path[1500];
	struct dirent *de;
	DIR *d;

	video_place_dir(base, file, dir, sizeof(dir));
	d = opendir(dir);
	while (d && (de = readdir(d))) {
		if (de->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
		unlink(path);
	}
	if (d)
		closedir(d);
}

/* ----------------------------------------------------------- the remote */
void video_remote_init(struct video_remote *r, const char *path)
{
	memset(r, 0, sizeof(*r));
	r->fd = -1;
	strlcpy_(r->path, path, sizeof(r->path));
}

void video_remote_close(struct video_remote *r)
{
	if (r->fd >= 0)
		close(r->fd);
	r->fd = -1;
	r->paused = false;
	r->sound_next = false;
	r->len = 0;
}

static bool next_sound(struct video_remote *r)
{
	char t[200];

	video_remote_send(r, "{\"command\":[\"cycle\",\"aid\"]}");
	/* TRANSLATORS: over a film, after the button that changes the
	 * spoken language; %s is the track ("(2) French") */
	snprintf(t, sizeof(t), _("Sound: %s"), "${?aid==no:-}${!aid==no:${aid}}");
	return video_remote_text(r, t, 2500);
}

/* The two things asked about: {"event":"property-change","id":1,
 * "name":"pause","data":true} and "aid", the sound track (false = none).
 * Everything else is dropped. mpv counts "none" among the sound tracks: after
 * the last one, the first one comes next, once (it may not open). */
static void remote_line(struct video_remote *r, const char *line)
{
	if (!strstr(line, "\"property-change\""))
		return;
	if (strstr(line, "\"name\":\"pause\"")) {
		r->paused = strstr(line, "\"data\":true") != NULL;
	} else if (strstr(line, "\"name\":\"aid\"") && r->sound_next) {
		r->sound_next = false;
		if (strstr(line, "\"data\":false"))
			next_sound(r);
	}
}

void video_remote_poll(struct video_remote *r)
{
	char buf[1024];
	ssize_t n;

	if (r->fd < 0) {
		struct sockaddr_un a = { .sun_family = AF_UNIX };
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);

		if (fd < 0)
			return;
		strlcpy_(a.sun_path, r->path, sizeof(a.sun_path));
		if (connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0) {
			close(fd);
			return;
		}
		r->fd = fd;
		r->len = 0;
		video_remote_send(r, "{\"command\":[\"observe_property\",1,\"pause\"]}");
		video_remote_send(r, "{\"command\":[\"observe_property\",2,\"aid\"]}");
	}
	/* always read: mpv's answers must not fill the socket */
	while ((n = recv(r->fd, buf, sizeof(buf), 0)) > 0) {
		for (ssize_t i = 0; i < n; i++) {
			if (buf[i] == '\n') {
				r->line[r->len] = 0;
				remote_line(r, r->line);
				r->len = 0;
			} else if (r->len < sizeof(r->line) - 1) {
				r->line[r->len++] = buf[i];
			}
		}
	}
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
		video_remote_close(r);           /* mpv has gone */
}

bool video_remote_send(struct video_remote *r, const char *json)
{
	char buf[1024];
	int l;

	if (r->fd < 0)
		return false;
	l = snprintf(buf, sizeof(buf), "%s\n", json);
	if (l <= 0 || (size_t)l >= sizeof(buf))
		return false;
	if (send(r->fd, buf, (size_t)l, MSG_NOSIGNAL) == l)
		return true;
	if (errno != EAGAIN && errno != EWOULDBLOCK)
		video_remote_close(r);
	return false;
}

/* text: may hold mpv properties ("${sid}") */
bool video_remote_text(struct video_remote *r, const char *text, int ms)
{
	char json[900];
	size_t n;

	n = (size_t)snprintf(json, sizeof(json), "{\"command\":[\"expand-properties\",\"show-text\",\"");
	for (const char *p = text; *p && n < sizeof(json) - 40; p++) {
		if (*p == '"' || *p == '\\')
			json[n++] = '\\';
		if (*p == '\n') {
			json[n++] = '\\';
			json[n++] = 'n';
		} else {
			json[n++] = *p;
		}
	}
	snprintf(json + n, sizeof(json) - n, "\",%d]}", ms);
	return video_remote_send(r, json);
}

static bool seek(struct video_remote *r, int seconds)
{
	char json[128];

	snprintf(json, sizeof(json), "{\"command\":[\"osd-msg-bar\",\"seek\",%d,\"relative+keyframes\"]}", seconds);
	return video_remote_send(r, json);
}

int video_remote_button(struct video_remote *r, enum input_btn btn, enum input_nav_type type, int64_t now)
{
	char t[200];
	bool moves = btn == IN_LEFT || btn == IN_RIGHT || btn == IN_UP || btn == IN_DOWN || btn == IN_L || btn == IN_R;

	if (type == IN_NAV_RELEASE || (type == IN_NAV_REPEAT && !moves))
		return 1;
	if (r->fd < 0)
		return 0;
	/* held: a few steps a second, a seek takes the player a moment */
	if (type == IN_NAV_REPEAT && now - r->seek_at < 300)
		return 1;
	r->seek_at = now;
	switch (btn) {
	case IN_A:
	case IN_START:
		/* the place is written too: the batteries may run out in the pause */
		video_remote_send(r, "{\"command\":[\"cycle\",\"pause\"]}");
		video_remote_send(r, "{\"command\":[\"write-watch-later-config\"]}");
		return video_remote_send(r, "{\"command\":[\"show-progress\"]}");
	case IN_LEFT:
		return seek(r, -10);
	case IN_RIGHT:
		return seek(r, 10);
	case IN_DOWN:
		return seek(r, -60);
	case IN_UP:
		return seek(r, 60);
	case IN_L:
		return video_remote_send(r, "{\"command\":[\"osd-msg-bar\",\"add\",\"volume\",-5]}");
	case IN_R:
		return video_remote_send(r, "{\"command\":[\"osd-msg-bar\",\"add\",\"volume\",5]}");
	case IN_L2:
		return video_remote_send(r, "{\"command\":[\"osd-msg-bar\",\"add\",\"chapter\",-1]}");
	case IN_R2:
		return video_remote_send(r, "{\"command\":[\"osd-msg-bar\",\"add\",\"chapter\",1]}");
	case IN_X:
		video_remote_send(r, "{\"command\":[\"cycle\",\"sid\"]}");
		/* TRANSLATORS: over a film, after the button that changes the
		 * subtitles; %s is the track ("(1) English"), "-" = none */
		snprintf(t, sizeof(t), _("Subtitles: %s"), "${?sid==no:-}${!sid==no:${sid}}");
		return video_remote_text(r, t, 2500);
	case IN_Y:
		r->sound_next = true;
		return next_sound(r);
	case IN_SELECT:
		return video_remote_send(r, "{\"command\":[\"show-progress\"]}");
	case IN_B:
		return video_remote_send(r, "{\"command\":[\"quit\"]}") ? 2 : 0;
	default:
		return 1;
	}
}
