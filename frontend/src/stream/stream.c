/*
 * rsos-stream - games streamed from Steam on a PC in the network.
 *
 *   rsos-stream find                      which PCs run Steam
 *   rsos-stream pair PC                   shows a code to type into Steam
 *   rsos-stream play PC [WHAT]            Big Picture; "desktop"; a game's number
 *   rsos-stream watch FILE                the PCs, kept up to date in FILE (steam.h)
 *   rsos-stream forget NUMBER             a PC of that list: its key goes
 *   rsos-stream file FILE.h264            shows a recording the same way (tests)
 *
 * The menu's Steam section (src/ui/steam_ui.c) uses watch, pair --null --code
 * FILE and forget, and starts "play --menu" through rsos-steam. Its exit
 * status says why it ended (why.h).
 *
 * PC: its name or its address. The PC runs nothing but Steam: this is its own
 * Remote Play, spoken by ihslib (LGPLv3, a shared library of its own).
 * Decoding, screen, sound and controllers are the console's: picture.c,
 * src/display.c, sound.c with src/audio, pads.c with src/input.
 *
 * Select + Start leaves (the game goes on on the PC), Select + X is the
 * Steam button, Select + Y shows the numbers. On the console's own controls
 * Select also makes the one stick the right one (one_stick.h).
 */
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <ihslib.h>
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/pixdesc.h>

#include "../board_apply.h"
#include "../font8x8.h"
#include "../gfx/font.h"
#include "../i18n/i18n.h"
#include "pads.h"
#include "picture.h"
#include "sound.h"
#include "steam.h"

struct opts {
	const char *cmd, *host, *what, *state, *dump, *log, *code, *fonts;
	int w, h, fps, kbit, seconds;
	bool null, stretch, numbers, no_bt, verbose, end, menu;
};

static volatile sig_atomic_t g_stop;
static volatile sig_atomic_t g_ended;    /* the stream is over */
static volatile sig_atomic_t g_connected;
static bool g_no_video;                  /* run(): the video engine gave up */
static IHS_Session *g_session;           /* set while it runs */

static void on_signal(int s)
{
	(void)s;
	g_stop = 1;
}

/* ------------------------------------------------------------ screen */

struct shown {
	AVFrame *f;
	uint32_t fb;
};

static struct {
	bool on;
	struct input *in;
	struct audio_config ac;
	bool numbers, stretch;
	bool fonts;              /* text as in the menu, else 8x8 letters */
	const char *hint;        /* from the menu, in its language: instead of our own words */
	const char *code;        /* the file for the code (pair) */
	int w, h;                /* of the pictures on the screen */
} C;

static void on_audio(enum display_audio_phase phase, const struct display_output_info *out, void *user)
{
	bool hdmi = out->type == DISPLAY_OUTPUT_HDMI;

	(void)user;
	if (phase == DISPLAY_AUDIO_RELEASE) {
		sound_close();
		return;
	}
	if (hdmi && !strncmp(out->name, "HDMI-A-", 7) && atoi(out->name + 7) > 0)
		C.ac.hdmi_port = atoi(out->name + 7) - 1;
	sound_open(&C.ac, hdmi ? AUDIO_OUT_HDMI : AUDIO_OUT_LCD);
	if (C.in)
		input_set_docked(C.in, hdmi);
}

static int console_open(const struct opts *o)
{
	const struct board_profile *b = board_init(NULL);
	struct input_config ic;
	struct display_config dc;
	int r;

	input_config_defaults(&ic);
	board_apply_input(b, &ic);
	C.in = input_open(&ic);
	if (C.in)
		input_set_mode(C.in, INPUT_MODE_GAME);
	audio_config_defaults(&C.ac);
	C.ac.latency_ms = 40;
	if (b->audio_internal_dev[0])
		C.ac.device_lcd = b->audio_internal_dev;
	if (b->audio_hdmi_dev[0])
		C.ac.device_hdmi = b->audio_hdmi_dev;
	C.ac.device_bt = o->no_bt ? NULL : "plug:bluealsa";
	display_config_defaults(&dc);
	board_apply_display(b, &dc);
	dc.lcd_refresh_hz = 60;
	dc.on_audio = on_audio;
	dc.log_level = o->verbose ? DISPLAY_LOG_INFO : DISPLAY_LOG_WARN;
	r = display_init(&dc);
	if (r < 0) {
		fprintf(stderr, "screen: %s\n", strerror(-r));
		if (C.in)
			input_close(C.in);
		C.in = NULL;
		return r;
	}
	C.on = true;
	C.numbers = o->numbers;
	C.stretch = o->stretch;
	i18n_set_language(getenv("RSOS_LANG"));     /* which Chinese or Japanese letters */
	font_setup_dir(o->fonts);
	C.fonts = font_get(NULL, 24) != NULL;
	return 0;
}

static void console_close(void)
{
	if (!C.on)
		return;
	sound_close();
	display_shutdown();
	if (C.in)
		input_close(C.in);
	C.in = NULL;
	C.on = false;
}

static void put_text(uint32_t *px, int stride, int w, int h, int x, int y, int sx, int sy, uint32_t color, const char *s)
{
	for (; *s && x + 8 * sx <= w; s++, x += 8 * sx) {
		const uint8_t *g = font8x8_glyph((unsigned char)*s);

		for (int r = 0; r < 8 * sy && y + r < h; r++)
			for (int c = 0; c < 8 * sx; c++)
				if (g[r / sy] & (0x80 >> (c / sx)))
					px[(y + r) * stride + x + c] = color;
	}
}

/* Without the screen (--null) the video engine still decodes: it wants a DRM
 * device, not the right to show anything. -1 on a PC: software. */
static int any_drm_fd(void)
{
	char p[32];
	int fd = -1;

	for (int i = 0; i < 4 && fd < 0; i++) {
		snprintf(p, sizeof(p), "/dev/dri/card%d", i);
		fd = open(p, O_RDWR | O_CLOEXEC);
	}
	if (fd >= 0)
		drmDropMaster(fd);           /* the first to open one gets it */
	return fd;
}

/* say() with the menu's fonts, at the menu's size. */
static void say_in_font(const char *t)
{
	enum { W = 640, H = 480, LINES = 14 };
	const struct display_surface *s = display_set_game_surface(W, H, DRM_FORMAT_XRGB8888, 0);
	struct font *f = font_get(NULL, 24), *big = font_get(NULL, 96);
	struct text_line l[LINES];
	struct gfx_surface g;
	int i, n, h = 0, y;

	if (!s)
		return;
	C.w = C.h = 0;
	display_set_scaling(DISPLAY_SCALE_ASPECT, 4.0 / 3.0);
	i = display_begin_frame(200);
	if (i < 0)
		return;
	gfx_surface_init(&g, s->buffers[i].pixels, W, H, s->buffers[i].stride / 4);
	gfx_fill(&g, 0, 0, W, H, 0xff101114);
	n = font_wrap(f, t, W - 60, l, LINES);
	for (int k = 0; k < n; k++)
		h += t[l[k].start] == '#' ? 130 : 36;    /* "#1234": the code, large */
	y = (H - h) / 2;
	for (int k = 0; k < n; k++) {
		bool code = t[l[k].start] == '#';
		struct font *use = code ? big : f;
		const char *p = t + l[k].start + code;
		int len = l[k].len - code, row = code ? 130 : 36;

		font_draw(&g, use, (W - font_text_width(use, p, len)) / 2, font_baseline_in_box(use, y, row), p, len,
			  code ? 0xffffffff : 0xffd8dade);
		y += row;
	}
	display_present();
}

/* A few words in the middle of an empty screen, lines split at '\n'. */
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	const struct display_surface *s;
	char t[400], *line, *save = NULL;
	int n = 1, y, i;
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(t, sizeof(t), fmt, ap);
	va_end(ap);
	fprintf(stderr, "%s\n", t);
	if (C.on && C.fonts) {
		say_in_font(t);
		return;
	}
	if (!C.on || !(s = display_set_game_surface(320, 240, DRM_FORMAT_XRGB8888, 0)))
		return;
	C.w = C.h = 0;
	display_set_scaling(DISPLAY_SCALE_ASPECT, 4.0 / 3.0);
	i = display_begin_frame(200);
	if (i < 0)
		return;
	for (y = 0; y < 240; y++)
		memset((uint8_t *)s->buffers[i].pixels + y * s->buffers[i].stride, 0, 320 * 4);
	for (const char *p = t; *p; p++)
		n += *p == '\n';
	y = 120 - n * 8;
	for (line = strtok_r(t, "\n", &save); line; line = strtok_r(NULL, "\n", &save), y += 16) {
		int big = *line == '#' ? 4 : 1, len;     /* "#1234": the code, large */

		line += big > 1;
		len = (int)strlen(line) * 8 * big;
		put_text(s->buffers[i].pixels, s->buffers[i].stride / 4, 320, 240, len < 320 ? 160 - len / 2 : 0, y, big,
			 big, 0xffffff, line);
		y += (big - 1) * 8;
	}
	display_present();
}

static void numbers_show(const char *text)
{
	enum { COLS = 40, LINES = 6 };
	static uint32_t px[(COLS * 8 + 8) * (LINES * 16 + 8)];
	const int w = COLS * 8 + 8, h = LINES * 16 + 8;
	char t[400], *save = NULL;
	int y = 4;

	for (int i = 0; i < w * h; i++)
		px[i] = 0xa0000000;
	snprintf(t, sizeof(t), "%s", text);
	for (char *l = strtok_r(t, "\n", &save); l && y + 16 <= h; l = strtok_r(NULL, "\n", &save), y += 16)
		put_text(px, w, w, h, 4, y, 1, 2, 0xffffffff, l);
	display_set_overlay(px, w, h, DISPLAY_CORNER_TOP_LEFT, 8);
}

static void picture_released(uint32_t fb, void *user)
{
	struct shown *s = user;

	drmModeRmFB(display_get_drm_fd(), fb);
	av_frame_free(&s->f);
	free(s);
}

/* The decoder's buffer straight to the display engine. Takes f if it is 0. */
static int picture_show(AVFrame *f)
{
	const AVDRMFrameDescriptor *d = (const AVDRMFrameDescriptor *)f->data[0];
	uint32_t handles[4] = { 0 }, pitches[4] = { 0 }, offsets[4] = { 0 }, h = 0;
	uint64_t mods[4] = { 0 };
	int fd = display_get_drm_fd(), r;
	struct display_fb fb = { 0 };
	struct shown *s;

	if (f->format != AV_PIX_FMT_DRM_PRIME || d->nb_objects != 1 || d->nb_layers != 1 || d->layers[0].nb_planes > 4)
		return -EINVAL;
	if (drmPrimeFDToHandle(fd, d->objects[0].fd, &h) < 0)
		return -errno;
	for (int i = 0; i < d->layers[0].nb_planes; i++) {
		handles[i] = h;
		pitches[i] = (uint32_t)d->layers[0].planes[i].pitch;
		offsets[i] = (uint32_t)d->layers[0].planes[i].offset;
		mods[i] = d->objects[0].format_modifier;
	}
	r = drmModeAddFB2WithModifiers(fd, (uint32_t)f->width, (uint32_t)f->height, d->layers[0].format, handles,
				       pitches, offsets, mods, &fb.fb_id, DRM_MODE_FB_MODIFIERS);
	r = r ? -errno : 0;
	drmCloseBufferHandle(fd, h);         /* the FB holds the buffer */
	if (r < 0)
		return r;
	s = calloc(1, sizeof(*s));
	if (!s) {
		drmModeRmFB(fd, fb.fb_id);
		return -ENOMEM;
	}
	if (f->width != C.w || f->height != C.h) {
		/* the PC changes the size now and then: a game, its desktop */
		C.w = f->width;
		C.h = f->height;
		display_set_scaling(C.stretch ? DISPLAY_SCALE_STRETCH : DISPLAY_SCALE_ASPECT, (double)C.w / C.h);
		fprintf(stderr, "picture: %dx%d, colours %s, %s\n", C.w, C.h, av_color_space_name(f->colorspace),
			av_color_range_name(f->color_range));
	}
	s->f = f;
	fb.format = d->layers[0].format;
	fb.width = f->width;
	fb.height = f->height;
	fb.src = (struct display_rect){ 0, 0, f->width, f->height };
	fb.release = picture_released;
	fb.user = s;
	r = display_present_fb(&fb, 0);
	if (r < 0) {
		drmModeRmFB(fd, fb.fb_id);
		free(s);
	}
	return r;
}

/* ----------------------------------------------------------- numbers */

struct sums {
	int n;
	int64_t dec, screen, total, bytes;
	int64_t dec_max, total_max, screen_max;
};

static void sums_add(struct sums *s, const struct pic_times *t, int64_t shown)
{
	int64_t total = shown - t->in, dec = t->end - t->in, screen = shown - t->end;

	s->n++;
	s->dec += dec;
	s->screen += screen;
	s->total += total;
	s->bytes += t->bytes;
	if (dec > s->dec_max)
		s->dec_max = dec;
	if (screen > s->screen_max)
		s->screen_max = screen;
	if (total > s->total_max)
		s->total_max = total;
}

static void sums_merge(struct sums *a, const struct sums *b)
{
	a->n += b->n;
	a->dec += b->dec;
	a->screen += b->screen;
	a->total += b->total;
	a->bytes += b->bytes;
	a->dec_max = a->dec_max > b->dec_max ? a->dec_max : b->dec_max;
	a->screen_max = a->screen_max > b->screen_max ? a->screen_max : b->screen_max;
	a->total_max = a->total_max > b->total_max ? a->total_max : b->total_max;
}

static double ms(int64_t sum, int n)
{
	return n ? (double)sum / n / 1000.0 : 0.0;
}

static void counts_add(struct pic_counts *a, const struct pic_counts *b)
{
	a->received += b->received;
	a->decoded += b->decoded;
	a->skipped += b->skipped;
	a->errors += b->errors;
	a->lost += b->lost;
}

/* -------------------------------------------------------------- loop */

/*
 * Runs until the stream ends, the player leaves or the time is up, or there
 * are no pictures to show any more (g_no_video). live: a stream (buttons, the
 * network); else a recording.
 */
static void run(const struct opts *o, bool live, volatile sig_atomic_t *over)
{
	struct sums sec = { 0 }, all = { 0 };
	struct pic_counts call = { 0 };
	struct pic_times next_t = { 0 }, fly_t = { 0 };
	struct sound_counts sound_all = { 0 };
	int64_t t0 = mono_us(), sec_at = t0 + 1000000;
	AVFrame *next = NULL;
	bool flying = false, first = true;
	int refused = 0, secs = 0;
	FILE *log = o->log ? fopen(o->log, "we") : NULL;

	if (log)
		fprintf(log, "second,received,shown,skipped,lost,errors,net_ms,net_loss,decode_ms,decode_max_ms,screen_ms,"
			"total_ms,total_max_ms,kbit,sound_ms,sound_lost,sound_dropped,sound_gaps\n");
	while (!g_stop && !g_ended && !*over && (!o->seconds || mono_us() - t0 < o->seconds * 1000000LL)) {
		struct pollfd p[3] = { { picture_fd(), POLLIN, 0 }, { -1, POLLIN, 0 }, { -1, POLLIN, 0 } };
		int64_t now = mono_us();
		int wait = (int)((sec_at - now) / 1000) + 1, t;

		if (C.on) {
			p[1].fd = display_get_fd();
			if (C.in) {
				p[2].fd = input_fd(C.in);
				t = input_timeout_ms(C.in);
				if (t >= 0 && t < wait)
					wait = t;
			}
		}
		if (wait > 50)
			wait = 50;           /* the Steam button's end, rumble, signals */
		poll(p, 3, wait < 0 ? 0 : wait);

		if (C.on && display_handle_events() < 0)
			break;
		if (flying && !display_flip_pending()) {
			struct display_stats st;

			display_get_stats(&st);
			sums_add(&sec, &fly_t, st.last_flip_us);
			picture_note(fly_t.frame, PIC_SHOWN);
			flying = false;
		}
		if (C.in) {
			enum input_hotkey hk;
			struct input_nav nav;

			input_poll(C.in);
			while (input_next_nav(C.in, &nav))
				;
			while (input_next_hotkey(C.in, &hk)) {
				if (hk == IN_HK_EXIT)
					g_stop = 1;
				else if (hk == IN_HK_MENU)
					pads_guide(150);
				else if (hk == IN_HK_SWITCHER && !(C.numbers = !C.numbers))
					display_hide_overlay();
			}
		}
		if (live && pads_update(C.in))
			IHS_SessionHIDNotifyDeviceChange(g_session);
		if (p[0].revents & POLLIN) {
			struct pic_times nt;
			AVFrame *f = picture_take(&nt);

			if (f) {
				if (next) {
					av_frame_free(&next);
					picture_skipped(next_t.frame);
				}
				next = f;
				next_t = nt;
			}
		}
		if (next && !C.on) {
			sums_add(&sec, &next_t, mono_us());
			picture_note(next_t.frame, PIC_SHOWN);
			av_frame_free(&next);
		} else if (next && !display_flip_pending()) {
			int r = picture_show(next);

			if (r == 0) {
				next = NULL;
				fly_t = next_t;
				flying = true;
				if (first)
					fprintf(stderr, "first picture after %.1f s, %s\n",
						(double)(mono_us() - t0) / 1e6,
						picture_hw() ? "video engine" : "software");
				first = false;
			} else if (r != -EBUSY) {
				if (refused++ < 5)
					fprintf(stderr, "picture not shown: %s\n", strerror(-r));
				av_frame_free(&next);
				picture_skipped(next_t.frame);
				if (r == -EINVAL && refused > 100) {
					fprintf(stderr, "the screen does not take these pictures\n");
					g_no_video = true;
					break;
				}
			}
		}
		if (picture_failed()) {
			g_no_video = true;
			break;
		}

		now = mono_us();
		if (now >= sec_at) {
			struct pic_counts c;
			struct sound_counts sc;
			IHS_SessionMediaNetworkStats net = { 0 };
			char t[400];

			picture_counts(&c);
			sound_check();
			sound_counts(&sc);
			if (live)
				IHS_SessionGetMediaNetworkStats(g_session, &net);
			secs++;
			snprintf(t, sizeof(t),
				 "%dx%d  %.1f Mbit/s\n"
				 "in %u  shown %d  skipped %u  lost %u\n"
				 "network %.1f ms  lost %.1f%%\n"
				 "decode %.1f (max %.1f)  screen %.1f\n"
				 "both %.1f (max %.1f) ms\n"
				 "sound %d ms%s  lost %u  gaps %u",
				 C.w, C.h, (double)sec.bytes * 8 / 1e6, c.received, sec.n, c.skipped, c.lost,
				 (double)net.windowMeanNetworkMs, (double)net.windowLossPercent, ms(sec.dec, sec.n),
				 (double)sec.dec_max / 1000.0, ms(sec.screen, sec.n), ms(sec.total, sec.n),
				 (double)sec.total_max / 1000.0, sc.queued_ms, sc.bluetooth ? " BT" : "", sc.lost,
				 sc.underruns);
			if (C.on && C.numbers)
				numbers_show(t);
			if (log)
				fprintf(log, "%d,%u,%d,%u,%u,%u,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.0f,%d,%u,%u,%u\n", secs,
					c.received, sec.n, c.skipped, c.lost, c.errors, (double)net.windowMeanNetworkMs,
					(double)net.windowLossPercent, ms(sec.dec, sec.n), (double)sec.dec_max / 1000.0,
					ms(sec.screen, sec.n), ms(sec.total, sec.n), (double)sec.total_max / 1000.0,
					(double)sec.bytes * 8 / 1000.0, sc.queued_ms, sc.lost, sc.dropped, sc.underruns);
			sound_all.packets += sc.packets;
			sound_all.lost += sc.lost;
			sound_all.dropped += sc.dropped;
			sound_all.underruns += sc.underruns;
			sums_merge(&all, &sec);
			counts_add(&call, &c);
			memset(&sec, 0, sizeof(sec));
			sec_at += 1000000;
			if (sec_at < now)
				sec_at = now + 1000000;
		}
	}
	av_frame_free(&next);
	{
		struct pic_counts c;

		picture_counts(&c);
		counts_add(&call, &c);
		sums_merge(&all, &sec);
	}
	if (log)
		fclose(log);
	printf("%.1f s: %u pictures in, %d shown, %u skipped, %u lost, %u errors, %s\n", (double)(mono_us() - t0) / 1e6,
	       call.received, all.n, call.skipped, call.lost, call.errors, picture_hw() ? "video engine" : "software");
	printf("ms: decode %.1f (max %.1f), screen %.1f (max %.1f), whole picture in to screen %.1f (max %.1f)\n",
	       ms(all.dec, all.n), (double)all.dec_max / 1000.0, ms(all.screen, all.n),
	       (double)all.screen_max / 1000.0, ms(all.total, all.n), (double)all.total_max / 1000.0);
	if (live) {
		struct pads_counts pc;

		pads_counts(&pc);
		printf("sound: %u packets, %u lost, %u left out, %u gaps; pads: opened %u times, %u reports, %u rumbles\n",
		       sound_all.packets, sound_all.lost, sound_all.dropped, sound_all.underruns, pc.opened, pc.reports,
		       pc.rumbles);
	}
	fflush(stdout);
}

/* ------------------------------------------------------------ stream */

/* What the session's threads tell us. */

static int cb_video_start(IHS_Session *se, const IHS_StreamVideoConfig *cfg, void *ctx)
{
	(void)se;
	(void)ctx;
	fprintf(stderr, "stream: video %ux%u, codec %d\n", cfg->width, cfg->height, cfg->codec);
	return cfg->codec == IHS_StreamVideoCodecH264 ? picture_start() : -1;
}

static IHS_StreamVideoSubmitResult cb_video(IHS_Session *se, uint16_t frame, IHS_Buffer *data,
					    IHS_StreamVideoFrameFlag flags, void *ctx)
{
	(void)se;
	(void)flags;
	(void)ctx;
	if (picture_submit(IHS_BufferPointer(data), data->size, frame) == 0)
		return IHS_StreamVideoSubmitOK;
	return IHS_StreamVideoSubmitReportLost;
}

static void cb_video_stop(IHS_Session *se, void *ctx)
{
	(void)se;
	(void)ctx;
}

/* The PC says how fast it sends: a slow game, or a network that is full. */
static void cb_rate(IHS_Session *se, uint32_t num, uint32_t den, uint32_t why, void *ctx)
{
	(void)se;
	(void)ctx;
	fprintf(stderr, "stream: %.0f pictures a second%s%s%s%s\n", den ? (double)num / den : 0.0,
		why & (IHS_StreamFramerateSlowCapture | IHS_StreamFramerateSlowConvert) ? ", slow capture" : "",
		why & IHS_StreamFramerateSlowEncode ? ", slow encoding" : "",
		why & IHS_StreamFramerateSlowNetwork ? ", slow network" : "",
		why & IHS_StreamFramerateSlowDecode ? ", slow decoding here" : "");
}

/* A number out of the sound's format description (protobuf, small numbers). */
static unsigned format_number(const uint8_t *d, size_t len, unsigned field)
{
	size_t i = 0;

	while (d && i < len) {
		unsigned tag = d[i++], v = 0;

		for (int shift = 0; i < len && shift < 32; shift += 7) {
			v |= (unsigned)(d[i] & 0x7f) << shift;
			if (!(d[i++] & 0x80))
				break;
		}
		if (tag & 7)
			break;               /* there are only plain numbers */
		if (tag >> 3 == field)
			return v;
	}
	return 0;
}

static int cb_sound_start(IHS_Session *se, const IHS_StreamAudioConfig *cfg, void *ctx)
{
	unsigned rate = cfg->frequency, ch = cfg->channels, fmt;

	(void)se;
	(void)ctx;
	fprintf(stderr, "stream: sound %u Hz, %u channels, codec %d\n", rate, ch, cfg->codec);
	if (cfg->codec == IHS_StreamAudioCodecOpus)
		return sound_start(SOUND_OPUS, (int)rate, (int)ch);
	if (cfg->codec != IHS_StreamAudioCodecRaw)
		return -1;
	/* 1: 16 bit or float, 2: rate, 3: channels */
	fmt = format_number(cfg->codecData, cfg->codecDataLen, 1);
	rate = format_number(cfg->codecData, cfg->codecDataLen, 2);
	ch = format_number(cfg->codecData, cfg->codecDataLen, 3);
	return fmt == 1 || fmt == 2 ? sound_start(fmt == 2 ? SOUND_FLOAT : SOUND_S16, (int)rate, (int)ch) : -1;
}

static int cb_sound(IHS_Session *se, const IHS_StreamAudioFrameInfo *info, IHS_Buffer *data, void *ctx)
{
	(void)se;
	(void)ctx;
	sound_submit(IHS_BufferPointer(data), data->size, info->id);
	return 0;
}

static void cb_sound_stop(IHS_Session *se, void *ctx)
{
	(void)se;
	(void)ctx;
	sound_stop();
}

static void cb_configuring(IHS_Session *se, IHS_SessionConfig *c, void *ctx)
{
	const struct opts *o = ctx;

	(void)se;
	c->enableAudio = true;
	c->enableHevc = false;       /* the A20's video engine has no such thing */
	c->maxWidth = (uint32_t)o->w;
	c->maxHeight = (uint32_t)o->h;
	c->maxFps = (uint32_t)o->fps;
	c->maxBitrateKbps = (uint32_t)o->kbit;
}

static void cb_connected(IHS_Session *se, void *ctx)
{
	(void)se;
	(void)ctx;
	g_connected = 1;
}

static void cb_over(IHS_Session *se, void *ctx)
{
	(void)se;
	(void)ctx;
	g_ended = 1;
}

/* The PC's mouse pointer: not drawn here, so its picture is not asked for. */
static bool cb_cursor(IHS_Session *se, uint64_t id, void *ctx)
{
	(void)se;
	(void)id;
	(void)ctx;
	return true;
}

static void cb_log(IHS_LogLevel level, const char *tag, const char *msg)
{
	if (level <= IHS_LogLevelWarn)
		fprintf(stderr, "stream: %s: %s\n", tag, msg);
}

static void cb_log_all(IHS_LogLevel level, const char *tag, const char *msg)
{
	if (level <= IHS_LogLevelDebug)
		fprintf(stderr, "stream: %s %s: %s\n", IHS_LogLevelName(level), tag, msg);
}

/* What became of a picture, for the PC. */
static void tell_pc(int frame, enum pic_note n)
{
	uint16_t f = (uint16_t)frame;

	switch (n) {
	case PIC_DECODING:
		IHS_SessionReportVideoFrameStage(g_session, f, IHS_VideoFrameStageDecodeBegin, 0);
		break;
	case PIC_DECODED:
		IHS_SessionReportVideoFrameStage(g_session, f, IHS_VideoFrameStageDecodeEnd, 0);
		break;
	case PIC_SHOWN:
		IHS_SessionReportVideoFrameComplete(g_session, f, IHS_VideoFrameResultDisplayed);
		break;
	case PIC_LATE:
		IHS_SessionReportVideoFrameComplete(g_session, f, IHS_VideoFrameResultDroppedLate);
		break;
	case PIC_BAD:
		IHS_SessionReportVideoFrameComplete(g_session, f, IHS_VideoFrameResultDroppedDecodeCorrupt);
		break;
	}
}

/* While Steam is asked: the screen and the buttons go on. True: give up. */
static bool idle(void *user)
{
	enum input_hotkey hk;
	struct input_nav nav;

	(void)user;
	if (C.on)
		display_handle_events();
	if (C.in) {
		input_poll(C.in);
		while (input_next_nav(C.in, &nav))
			;
		while (input_next_hotkey(C.in, &hk))
			if (hk == IN_HK_EXIT)
				g_stop = 1;
	}
	return g_stop;
}

static void show_code(const char *code, const struct steam_pc *pc, void *user)
{
	(void)user;
	if (!code) {
		say("%s knows this console now", pc->info.hostname);
		return;
	}
	printf("code %s: type it into the window Steam opens on %s\n", code, pc->info.hostname);
	fflush(stdout);
	if (C.code) {
		FILE *f = fopen(C.code, "we");

		if (f) {
			fprintf(f, "%s\n", code);
			fclose(f);
		}
		return;
	}
	if (getenv("RSOS_STREAM_CODE")) {
		say("%s\n\n#%s", getenv("RSOS_STREAM_CODE"), code);
		return;
	}
	say("On %s, Steam asks for a code.\nType this one:\n \n#%s\n \n \n \nSelect + Start: stop", pc->info.hostname, code);
}

/* The words of a moment that can last: the menu's, when it gave us some. */
static void say_waiting(const char *fmt, const char *pc)
{
	if (C.hint)
		say("%s", C.hint);
	else
		say(fmt, pc);
}

/* An error the player has to be able to read; from the menu: it says it. */
static int sorry(const char *err, enum stream_why why)
{
	int64_t end = mono_us() + 6000000;

	if (C.hint) {
		fprintf(stderr, "%s\n", err);
		return why;
	}
	say("%s", err);
	while (C.on && !g_stop && mono_us() < end) {
		idle(NULL);
		usleep(20000);
	}
	return why;
}

static int stream(const struct opts *o, const struct steam *s, const struct steam_ticket *t)
{
	static const IHS_StreamSessionCallbacks on = { .configuring = cb_configuring, .connected = cb_connected,
						       .disconnected = cb_over };
	static const IHS_StreamVideoCallbacks video = { .start = cb_video_start, .submit = cb_video, .stop = cb_video_stop,
							.setTargetFramerate = cb_rate };
	static const IHS_StreamAudioCallbacks audio = { .start = cb_sound_start, .submitFrame = cb_sound,
							.stop = cb_sound_stop };
	static const IHS_StreamInputCallbacks input = { .setCursor = cb_cursor };
	const IHS_StreamClientCapabilities caps = { .decoderInfo = "Allwinner A20 video engine",
						    .hasVideoDecoderCapabilities = true, .supportsVideoHevc = false };
	IHS_ClientConfig cfg = steam_config(s, t->key);
	int64_t end = mono_us() + 15000000;
	volatile sig_atomic_t never = 0;
	bool broke;
	int r = WHY_STOPPED;

	g_session = IHS_SessionCreate(&cfg, &t->session);
	if (!g_session)
		return sorry("no network for the stream", WHY_NO_NETWORK);
	IHS_SessionSetLogFunction(g_session, o->verbose ? cb_log_all : cb_log);
	IHS_SessionSetClientCapabilities(g_session, &caps);
	IHS_SessionSetSessionCallbacks(g_session, &on, (void *)o);
	IHS_SessionSetVideoCallbacks(g_session, &video, NULL);
	IHS_SessionSetAudioCallbacks(g_session, &audio, NULL);
	IHS_SessionSetInputCallbacks(g_session, &input, NULL);
	IHS_SessionHIDAddProvider(g_session, pads_provider());
	picture_notes(tell_pc);
	if (IHS_SessionConnect(g_session)) {
		while (!g_connected && !g_ended && !idle(NULL) && mono_us() < end)
			usleep(5000);
		if (g_connected) {
			pads_update(C.in);
			IHS_SessionHIDNotifyDeviceChange(g_session);
			run(o, true, &never);
			r = WHY_OK;
			pads_release();
			usleep(30000);           /* the last report goes out */
			if (o->end && !g_ended) {
				IHS_SessionStopGame(g_session);
				usleep(300000);
			}
		}
	}
	broke = g_ended && !IHS_SessionHostRequestedStop(g_session);
	picture_notes(NULL);
	IHS_SessionDisconnect(g_session);
	IHS_SessionThreadedJoin(g_session);
	IHS_SessionDestroy(g_session);
	g_session = NULL;
	sound_stop();
	if (r && !g_stop)
		return sorry("Steam opened no stream: is a firewall in the way?", WHY_NO_STREAM);
	if (g_no_video && !g_stop)
		return sorry("the video engine does not start", WHY_NO_VIDEO);
	if (broke && !g_stop)
		return sorry("the stream broke off", WHY_BROKE_OFF);
	return r;
}

static int play(const struct opts *o, struct steam *s)
{
	struct steam_wish w = { .w = o->w, .h = o->h };
	struct steam_ticket t;
	struct steam_pc pc;
	char err[300], *rest;
	int r;

	if (o->what && !strcasecmp(o->what, "desktop")) {
		w.desktop = true;
	} else if (o->what && strcasecmp(o->what, "steam")) {
		w.game = strtoull(o->what, &rest, 10);
		if (*rest || !w.game) {
			fprintf(stderr, "what to play: steam, desktop, or a Steam game's number\n");
			return 2;
		}
	}
	if (!o->null && console_open(o) < 0)
		return WHY_FAILED;
	say_waiting("Looking for Steam on\n%s", o->host);
	r = steam_find(s, o->host, &pc, 1, 8000, err, sizeof(err)) < 0;
	if (!r) {
		w.pads = pads_count(C.in);
		if (!C.hint)
			say("%s\n \nSteam starts the stream", pc.info.hostname);
		r = steam_start(s, &pc, &w, &t, err, sizeof(err)) < 0;
	}
	if (r) {
		r = g_stop ? WHY_STOPPED : sorry(err, s->why);
	} else if (picture_init(C.on ? display_get_drm_fd() : any_drm_fd(), o->dump) < 0) {
		r = sorry("the video engine is not there", WHY_NO_VIDEO);
	} else {
		r = stream(o, s, &t);
	}
	memset(&t, 0, sizeof(t));
	console_close();
	picture_done();
	return r;
}

static int pair(const struct opts *o, struct steam *s)
{
	struct steam_pc pc;
	char err[300];
	int r;

	if (!o->null && console_open(o) < 0)
		return WHY_FAILED;
	say("Looking for Steam on\n%s", o->host);
	r = steam_find(s, o->host, &pc, 1, 8000, err, sizeof(err)) < 0 || steam_pair(s, &pc, err, sizeof(err)) < 0;
	if (r)
		r = g_stop ? WHY_STOPPED : sorry(err, s->why);
	else if (C.on)
		sleep(3);
	console_close();
	return r;
}

static int find(struct steam *s)
{
	struct steam_pc pc[16];
	char err[300];
	int n = steam_find(s, NULL, pc, 16, 3000, err, sizeof(err));

	for (int i = 0; i < n; i++)
		printf("%s\t%s\t%s%s\n", pc[i].info.hostname, pc[i].addr, pc[i].paired ? "paired" : "not paired",
		       pc[i].info.gamesRunning ? "\ta game is running" : "");
	if (n < 0)
		fprintf(stderr, "%s\n", err);
	else if (!n)
		fprintf(stderr, "no PC with Steam answers\n");
	return n < 0 ? s->why : n ? WHY_OK : WHY_NO_PC;
}

/* --------------------------------------------------------- recording */

struct feed {
	FILE *f;
	int fps;
	volatile sig_atomic_t over;
	unsigned late;
};

/* One picture after the other, at the rate of the stream. */
static void *feeder(void *arg)
{
	struct feed *fd = arg;
	AVCodecParserContext *pa = av_parser_init(AV_CODEC_ID_H264);
	AVCodecContext *cc = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_H264));
	static uint8_t in[65536 + AV_INPUT_BUFFER_PADDING_SIZE];
	int64_t t0 = mono_us();
	int n = 1, num = 1;

	while (pa && cc && n > 0 && !g_stop && !fd->over) {
		uint8_t *p = in;

		n = (int)fread(in, 1, 65536, fd->f);
		memset(in + n, 0, AV_INPUT_BUFFER_PADDING_SIZE);
		do {
			uint8_t *out;
			int len, used = av_parser_parse2(pa, cc, &out, &len, p, n - (int)(p - in), AV_NOPTS_VALUE,
							 AV_NOPTS_VALUE, 0);

			if (used < 0)
				break;
			p += used;
			if (len) {
				int64_t due = t0 + (int64_t)num * 1000000 / fd->fps, now = mono_us();

				if (now < due)
					usleep((useconds_t)(due - now));
				else if (now > due + 1000000 / fd->fps)
					fd->late++;
				picture_submit(out, (size_t)len, num & 0xffff);
				num++;
			}
		} while (p < in + n && !g_stop && !fd->over);
	}
	av_parser_close(pa);
	avcodec_free_context(&cc);
	usleep(100000);
	fd->over = 1;
	return NULL;
}

static int play_file(const struct opts *o)
{
	struct feed fd = { .fps = o->fps };
	pthread_t th;
	int r = 1;

	fd.f = fopen(o->host, "re");
	if (!fd.f) {
		fprintf(stderr, "%s: %s\n", o->host, strerror(errno));
		return 1;
	}
	if (!o->null && console_open(o) < 0)
		return 1;
	if (picture_init(C.on ? display_get_drm_fd() : any_drm_fd(), NULL) == 0) {
		if (picture_start() == 0 && pthread_create(&th, NULL, feeder, &fd) == 0) {
			run(o, false, &fd.over);
			fd.over = 1;
			pthread_join(th, NULL);
			printf("%u pictures were given to the decoder late\n", fd.late);
			r = g_no_video ? WHY_NO_VIDEO : WHY_OK;
		}
	}
	console_close();
	picture_done();
	fclose(fd.f);
	return r;
}

/* -------------------------------------------------------------- main */

static int usage(void)
{
	fprintf(stderr,
		"rsos-stream find\n"
		"rsos-stream pair PC                           (its name or address)\n"
		"rsos-stream play PC [steam|desktop|NUMBER]    (a Steam game's number)\n"
		"rsos-stream watch FILE\n"
		"rsos-stream forget NUMBER\n"
		"rsos-stream file FILE.h264\n"
		"  --size WxH (640x480)  --fps N (60)  --bitrate KBIT  --time SECONDS\n"
		"  --stretch  --numbers  --no-bluetooth  --end (end the game on the PC too)\n"
		"  --state DIR (/data/rsos/stream)  --log FILE.csv  --dump FILE.h264\n"
		"  --null (no screen, sound, buttons)  --verbose\n"
		"  --code FILE (pair: the code goes there)  --fonts DIR (/usr/share/rsos/fonts)\n"
		"  --menu (started by it: errors are only the exit status, why.h)\n");
	return 2;
}

int main(int argc, char **argv)
{
	enum { O_SIZE = 256, O_FPS, O_RATE, O_TIME, O_STRETCH, O_NUMBERS, O_NOBT, O_END, O_STATE, O_LOG, O_DUMP, O_NULL,
	       O_VERBOSE, O_CODE, O_FONTS, O_MENU };
	static const struct option lo[] = {
		{ "size", 1, NULL, O_SIZE }, { "fps", 1, NULL, O_FPS }, { "bitrate", 1, NULL, O_RATE },
		{ "time", 1, NULL, O_TIME }, { "stretch", 0, NULL, O_STRETCH }, { "numbers", 0, NULL, O_NUMBERS },
		{ "no-bluetooth", 0, NULL, O_NOBT }, { "end", 0, NULL, O_END }, { "state", 1, NULL, O_STATE },
		{ "log", 1, NULL, O_LOG }, { "dump", 1, NULL, O_DUMP }, { "null", 0, NULL, O_NULL },
		{ "verbose", 0, NULL, O_VERBOSE }, { "code", 1, NULL, O_CODE }, { "fonts", 1, NULL, O_FONTS },
		{ "menu", 0, NULL, O_MENU }, { NULL, 0, NULL, 0 },
	};
	struct opts o = { .state = "/data/rsos/stream", .w = 640, .h = 480, .fps = 60,
			  .fonts = "/usr/share/rsos/fonts" };
	struct sigaction sa = { .sa_handler = on_signal };
	struct steam s = { .idle = idle, .code = show_code };
	char err[300] = "";
	int c, r;

	while ((c = getopt_long(argc, argv, "", lo, NULL)) != -1) {
		switch (c) {
		case O_SIZE:
			if (sscanf(optarg, "%dx%d", &o.w, &o.h) != 2)
				return usage();
			break;
		case O_FPS: o.fps = atoi(optarg); break;
		case O_RATE: o.kbit = atoi(optarg); break;
		case O_TIME: o.seconds = atoi(optarg); break;
		case O_STRETCH: o.stretch = true; break;
		case O_NUMBERS: o.numbers = true; break;
		case O_NOBT: o.no_bt = true; break;
		case O_END: o.end = true; break;
		case O_STATE: o.state = optarg; break;
		case O_LOG: o.log = optarg; break;
		case O_DUMP: o.dump = optarg; break;
		case O_NULL: o.null = true; break;
		case O_VERBOSE: o.verbose = true; break;
		case O_CODE: o.code = optarg; break;
		case O_FONTS: o.fonts = optarg; break;
		case O_MENU: o.menu = true; break;
		default: return usage();
		}
	}
	argc -= optind;
	argv += optind;
	o.cmd = argc > 0 ? argv[0] : "";
	o.host = argc > 1 ? argv[1] : NULL;
	o.what = argc > 2 ? argv[2] : NULL;
	if (strcmp(o.cmd, "find") ? argc < 2 || argc > (strcmp(o.cmd, "play") ? 2 : 3) : argc != 1)
		return usage();
	/* the video engine: 84 million pixels a second at the most */
	if (o.w < 256 || o.h < 144 || o.w > 1920 || o.h > 1088 || o.fps < 10 || o.fps > 120) {
		fprintf(stderr, "%dx%d at %d a second: not possible\n", o.w, o.h, o.fps);
		return 2;
	}
	if (!o.kbit) {
		o.kbit = (int)((int64_t)o.w * o.h * o.fps / 5000);
		if (o.kbit < 5000)
			o.kbit = 5000;
	}
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	C.code = o.code;
	if (o.menu) {
		C.hint = getenv("RSOS_STREAM_HINT");
		if (!C.hint)
			C.hint = "...";
	}
	/* helpers of the menu's screen: they end with it */
	if (o.code || !strcmp(o.cmd, "watch"))
		prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (!strcmp(o.cmd, "file"))
		return play_file(&o);

	s.verbose = o.verbose;
	if (steam_open(&s, o.state, err, sizeof(err)) < 0) {
		fprintf(stderr, "%s\n", err);
		return s.why;
	}
	if (!strcmp(o.cmd, "find"))
		r = find(&s);
	else if (!strcmp(o.cmd, "pair"))
		r = pair(&o, &s);
	else if (!strcmp(o.cmd, "play"))
		r = play(&o, &s);
	else if (!strcmp(o.cmd, "watch"))
		r = steam_watch(&s, o.host, err, sizeof(err)) < 0 ? sorry(err, s.why) : WHY_OK;
	else if (!strcmp(o.cmd, "forget"))
		r = steam_forget(&s, o.host, err, sizeof(err)) < 0 ? sorry(err, s.why) : WHY_OK;
	else
		r = usage();
	steam_close(&s);
	return r;
}
