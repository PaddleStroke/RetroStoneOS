/* picture.c - see picture.h. */
#include "picture.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>

#define RING 64
#define REFUSED_MAX 5            /* starts of the video engine that fail, one after the other */

static struct {
	int drm_fd, efd;
	FILE *dump;
	AVBufferRef *hw;
	AVCodecContext *cc;
	AVPacket *pkt;
	AVFrame *frame;
	uint8_t *buf;
	size_t cap;
	struct pic_times ring[RING];
	int64_t n;                   /* pictures given to the decoder */
	int last;                    /* their last number from the PC */
	uint8_t sps[128];            /* the stream's description, as last seen */
	size_t sps_len;
	bool refused;                /* the video engine did not start */
	int refusals;
	bool hw_used;
	pthread_mutex_t mu;
	AVFrame *newest;
	struct pic_times newest_t;
	struct pic_counts c;
	void (*note)(int frame, enum pic_note n);
} P = { .drm_fd = -1, .efd = -1, .mu = PTHREAD_MUTEX_INITIALIZER };

int64_t mono_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static enum AVPixelFormat pick_format(AVCodecContext *cc, const enum AVPixelFormat *f)
{
	(void)cc;
	if (P.hw) {
		for (; *f != AV_PIX_FMT_NONE; f++)
			if (*f == AV_PIX_FMT_DRM_PRIME)
				return *f;
		/* asked again without it: it did not start. Pictures from
		 * software would be of no use, the screen does not take them */
		P.refused = true;
		return AV_PIX_FMT_NONE;
	}
	/* the last one is the software format */
	for (; f[0] != AV_PIX_FMT_NONE && f[1] != AV_PIX_FMT_NONE; f++)
		;
	return *f;
}

int picture_init(int drm_fd, const char *dump)
{
	P.drm_fd = drm_fd;
	P.efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (P.efd < 0)
		return -errno;
	if (dump && !(P.dump = fopen(dump, "we"))) {
		fprintf(stderr, "%s: %s\n", dump, strerror(errno));
		return -errno;
	}
	return 0;
}

static void close_decoder(void)
{
	avcodec_free_context(&P.cc);
	av_packet_free(&P.pkt);
	av_frame_free(&P.frame);
	av_buffer_unref(&P.hw);
}

void picture_done(void)
{
	close_decoder();
	av_frame_free(&P.newest);
	free(P.buf);
	P.buf = NULL;
	P.cap = 0;
	if (P.dump)
		fclose(P.dump);
	P.dump = NULL;
	if (P.efd >= 0)
		close(P.efd);
	P.efd = -1;
}

void picture_notes(void (*fn)(int frame, enum pic_note n))
{
	pthread_mutex_lock(&P.mu);
	P.note = fn;
	pthread_mutex_unlock(&P.mu);
}

void picture_note(int frame, enum pic_note n)
{
	void (*fn)(int, enum pic_note);

	pthread_mutex_lock(&P.mu);
	fn = P.note;
	pthread_mutex_unlock(&P.mu);
	if (fn)
		fn(frame, n);
}

int picture_start(void)
{
	const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
	int r;

	if (!codec)
		return -1;
	close_decoder();
	if (P.drm_fd >= 0 && (P.hw = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_DRM))) {
		AVDRMDeviceContext *d = ((AVHWDeviceContext *)P.hw->data)->hwctx;

		d->fd = P.drm_fd;    /* the display's: FFmpeg does not close it */
		r = av_hwdevice_ctx_init(P.hw);
		if (r < 0) {
			fprintf(stderr, "picture: no video engine: %s\n", av_err2str(r));
			av_buffer_unref(&P.hw);
		}
	}
	P.cc = avcodec_alloc_context3(codec);
	P.pkt = av_packet_alloc();
	P.frame = av_frame_alloc();
	if (!P.cc || !P.pkt || !P.frame)
		return -1;
	P.cc->flags |= AV_CODEC_FLAG_LOW_DELAY;      /* out as soon as it is in */
	P.cc->flags2 |= AV_CODEC_FLAG2_FAST;
	P.cc->thread_count = 1;                      /* threads keep pictures back */
	P.cc->get_format = pick_format;
	if (P.hw) {
		P.cc->hw_device_ctx = av_buffer_ref(P.hw);
		P.cc->extra_hw_frames = 4;           /* waiting, next, on screen, one spare */
	}
	r = avcodec_open2(P.cc, codec, NULL);
	if (r < 0) {
		fprintf(stderr, "picture: decoder: %s\n", av_err2str(r));
		return -1;
	}
	P.last = -1;
	P.sps_len = 0;
	P.refused = false;
	return 0;
}

/* The stream's description (SPS) in a whole picture: its length, 0 = none.
 * It comes first, so the search ends at the picture itself. */
static size_t find_sps(const uint8_t *d, size_t len, const uint8_t **sps)
{
	for (size_t i = 0; i + 3 < len; i++) {
		size_t end;
		int type;

		if (d[i] || d[i + 1] || d[i + 2] != 1)
			continue;
		type = d[i + 3] & 0x1f;
		if (type >= 1 && type <= 5)
			return 0;
		if (type != 7)
			continue;
		for (end = i + 3; end + 2 < len && (d[end] || d[end + 1] || d[end + 2] > 1); end++)
			;
		if (end + 2 >= len)
			end = len;
		*sps = d + i + 3;
		return end - (i + 3);
	}
	return 0;
}

/*
 * The PC changes its encoder in the middle of a stream (a game that needs the
 * whole graphics chip), or the size. FFmpeg would set the video engine up again
 * while it still holds the pictures of before: twice the memory, more than
 * there is. So a new description gets a new decoder, after the old one is gone.
 * The picture that brings it needs none of the earlier ones.
 */
static int check_sps(const uint8_t *data, size_t len)
{
	const uint8_t *sps;
	size_t n = find_sps(data, len, &sps);
	int last = P.last;

	if (!n)
		return 0;
	if (n > sizeof(P.sps))
		n = sizeof(P.sps);
	if (P.refused || (P.sps_len && (P.sps_len != n || memcmp(P.sps, sps, n)))) {
		struct pic_times t;
		AVFrame *f = picture_take(&t);

		if (f) {
			av_frame_free(&f);
			picture_skipped(t.frame);
		}
		fprintf(stderr, "picture: %s\n", P.refused ? "trying the video engine again" : "the PC changed the stream");
		if (picture_start() < 0)
			return -1;
		P.last = last;
	}
	memcpy(P.sps, sps, n);
	P.sps_len = n;
	return 0;
}

static void publish(AVFrame *f, const struct pic_times *t)
{
	AVFrame *n = av_frame_alloc(), *old;
	uint64_t one = 1;
	int late;

	if (!n)
		return;
	av_frame_move_ref(n, f);
	pthread_mutex_lock(&P.mu);
	old = P.newest;
	late = P.newest_t.frame;
	P.newest = n;
	P.newest_t = *t;
	P.c.decoded++;
	if (old)
		P.c.skipped++;
	pthread_mutex_unlock(&P.mu);
	if (old)
		picture_note(late, PIC_LATE);
	av_frame_free(&old);
	if (write(P.efd, &one, sizeof(one)) < 0) {
		/* full: it is readable already */
	}
}

int picture_submit(const uint8_t *data, size_t len, int frame)
{
	struct pic_times *t = &P.ring[P.n % RING];
	size_t need = len + AV_INPUT_BUFFER_PADDING_SIZE;
	bool bad = false, out = false;
	int r;

	if (!P.cc || !len)
		return -1;
	if (need > P.cap) {
		uint8_t *b = realloc(P.buf, need * 2);

		if (!b)
			return -1;
		P.buf = b;
		P.cap = need * 2;
	}
	memcpy(P.buf, data, len);
	memset(P.buf + len, 0, AV_INPUT_BUFFER_PADDING_SIZE);
	if (P.dump)
		fwrite(P.buf, 1, len, P.dump);

	*t = (struct pic_times){ .in = mono_us(), .bytes = (int)len, .frame = frame };
	pthread_mutex_lock(&P.mu);
	P.c.received++;
	if (P.last >= 0) {
		unsigned gap = (uint16_t)(frame - P.last - 1);

		if (gap < 0x8000)
			P.c.lost += gap;
	}
	pthread_mutex_unlock(&P.mu);
	P.last = frame;

	picture_note(frame, PIC_DECODING);
	if (check_sps(P.buf, len) < 0) {
		picture_note(frame, PIC_BAD);
		return -1;
	}
	if (P.refused) {
		/* until the next full picture, which the PC is asked for */
		pthread_mutex_lock(&P.mu);
		P.c.errors++;
		pthread_mutex_unlock(&P.mu);
		picture_note(frame, PIC_BAD);
		return -1;
	}
	P.pkt->data = P.buf;
	P.pkt->size = (int)len;
	P.pkt->pts = P.n++;
	r = avcodec_send_packet(P.cc, P.pkt);
	while (r >= 0) {
		struct pic_times done;

		r = avcodec_receive_frame(P.cc, P.frame);
		if (r < 0)
			break;
		done = P.ring[(uint64_t)P.frame->pts % RING];
		done.end = mono_us();
		P.hw_used = P.frame->format == AV_PIX_FMT_DRM_PRIME;
		if (P.frame->decode_error_flags)
			bad = true;
		out = true;
		P.refusals = 0;
		picture_note(done.frame, PIC_DECODED);
		publish(P.frame, &done);
	}
	if (r < 0 && r != AVERROR(EAGAIN)) {
		static int told;

		if (P.refused && P.sps_len) {
			/* with the next full picture, which the PC now sends */
			P.sps_len = 0;
			P.refusals++;
		}

		if (told++ < 10)
			fprintf(stderr, "picture %d: %s\n", frame, av_err2str(r));
		bad = true;
	}
	if (bad) {
		pthread_mutex_lock(&P.mu);
		P.c.errors++;
		pthread_mutex_unlock(&P.mu);
		if (!out)
			picture_note(frame, PIC_BAD);
	}
	return bad ? -1 : 0;
}

int picture_fd(void)
{
	return P.efd;
}

AVFrame *picture_take(struct pic_times *t)
{
	AVFrame *f;
	uint64_t n;

	if (read(P.efd, &n, sizeof(n)) < 0) {
		/* nothing new since the last time */
	}
	pthread_mutex_lock(&P.mu);
	f = P.newest;
	P.newest = NULL;
	*t = P.newest_t;
	pthread_mutex_unlock(&P.mu);
	return f;
}

void picture_skipped(int frame)
{
	pthread_mutex_lock(&P.mu);
	P.c.skipped++;
	pthread_mutex_unlock(&P.mu);
	picture_note(frame, PIC_LATE);
}

void picture_counts(struct pic_counts *c)
{
	pthread_mutex_lock(&P.mu);
	*c = P.c;
	memset(&P.c, 0, sizeof(P.c));
	pthread_mutex_unlock(&P.mu);
}

bool picture_failed(void)
{
	return P.refusals >= REFUSED_MAX;
}

bool picture_hw(void)
{
	return P.hw_used;
}
