/* pads.c - see pads.h. */
#include "pads.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "one_stick.h"
#include "picture.h"

#define QUEUE 32                 /* states Steam has not got yet, per pad */
#define PATH "rsos://"

/* What Steam writes to a pad. */
enum { WRITE_RUMBLE = 0x01 };
/* What it asks a pad for. */
enum { ASK_BATTERY = 0x02, ASK_WHAT = 0x04, ASK_SERIAL = 0x07, ASK_FIRMWARE = 0x0c, ASK_SERIAL2 = 0x0e,
       ASK_POWER = 0x0f, ASK_LINK = 0x10 };

struct pad {
	struct pad_state q[QUEUE];   /* q[0]: the last one Steam has */
	int n;                       /* the ones after it */
	unsigned rumble;             /* strong << 16 | weak */
	int64_t rumble_end;
	unsigned rumble_now;         /* main thread */
};

/* One opened by Steam. */
struct dev {
	IHS_HIDDevice base;
	int port;
	size_t len;                  /* of a report, 0 = not asked for yet */
	struct pad_state sent;
};

static struct {
	pthread_mutex_t mu;          /* the main thread, the session's threads */
	struct pad pad[INPUT_MAX_PORTS];
	unsigned mask;
	int64_t guide_until;
	struct one_stick one;          /* main thread */
	struct pads_counts c;
} I = { .mu = PTHREAD_MUTEX_INITIALIZER, .mask = 1 };

/* ------------------------------------------------------------ states */

void pad_map(uint16_t btn, int16_t trig_l, int16_t trig_r, const int16_t axes[4], bool guide, struct pad_state *out)
{
	static const struct { enum input_btn ours; enum pad_button theirs; } map[] = {
		{ IN_B, PAD_A }, { IN_A, PAD_B }, { IN_Y, PAD_X }, { IN_X, PAD_Y },
		{ IN_UP, PAD_UP }, { IN_DOWN, PAD_DOWN }, { IN_LEFT, PAD_LEFT }, { IN_RIGHT, PAD_RIGHT },
		{ IN_L, PAD_LB }, { IN_R, PAD_RB }, { IN_START, PAD_START }, { IN_SELECT, PAD_BACK },
		{ IN_L3, PAD_LS }, { IN_R3, PAD_RS },
	};

	memset(out, 0, sizeof(*out));
	for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
		if (btn & (1u << map[i].ours))
			out->buttons |= (uint16_t)(1u << map[i].theirs);
	if (guide)
		out->buttons |= 1u << PAD_GUIDE;
	memcpy(out->axes, axes, 4 * sizeof(axes[0]));
	/* a trigger that is only a button is all the way down */
	out->axes[4] = btn & (1u << IN_L2) && trig_l < 0x100 ? INT16_MAX : (int16_t)(trig_l > 0 ? trig_l : 0);
	out->axes[5] = btn & (1u << IN_R2) && trig_r < 0x100 ? INT16_MAX : (int16_t)(trig_r > 0 ? trig_r : 0);
}

/*
 * Steam's "generic gamepad" report, little endian like the console: six axes,
 * 4 bytes of flags (motion sensors, none here), the buttons, and at 27 the
 * layout's version. After that only motion sensors and touchpads.
 */
void pad_wire(const struct pad_state *s, uint8_t *out, size_t len)
{
	uint8_t w[PAD_WIRE] = { 0 };

	memcpy(w, s->axes, sizeof(s->axes));
	memcpy(w + 16, &s->buttons, sizeof(s->buttons));
	w[27] = 3;
	memcpy(out, w, len < sizeof(w) ? len : sizeof(w));
}

/* ------------------------------------------------------ Steam's side */

static struct dev *dev_of(IHS_HIDDevice *d)
{
	return (struct dev *)d;
}

/* The whole state. A change of every byte: the library sends that as a full
 * report, and never leaves it out as "nothing new". */
static void send_full(struct dev *d)
{
	uint8_t now[PAD_WIRE], not[PAD_WIRE];

	if (!d->len)
		return;
	pad_wire(&d->sent, now, d->len);
	for (size_t i = 0; i < d->len; i++)
		not[i] = (uint8_t)~now[i];
	IHS_HIDDeviceReportAddDelta(&d->base, not, now, d->len);
	pthread_mutex_lock(&I.mu);
	I.c.reports++;
	pthread_mutex_unlock(&I.mu);
}

static void dev_free(IHS_HIDDevice *d)
{
	free(d);
}

static void dev_nothing(IHS_HIDDevice *d)
{
	(void)d;
}

static int dev_write(IHS_HIDDevice *d, const uint8_t *data, size_t len)
{
	struct pad *p = &I.pad[dev_of(d)->port];

	/* two 16 bit strengths, 32 bits of milliseconds */
	if (len >= 9 && data[0] == WRITE_RUMBLE) {
		uint32_t ms = data[5] | (uint32_t)data[6] << 8 | (uint32_t)data[7] << 16 | (uint32_t)data[8] << 24;

		pthread_mutex_lock(&I.mu);
		p->rumble = (unsigned)(data[1] | data[2] << 8) << 16 | (unsigned)(data[3] | data[4] << 8);
		p->rumble_end = mono_us() + (ms > 60000 ? 60000 : ms) * 1000LL;
		I.c.rumbles++;
		pthread_mutex_unlock(&I.mu);
	}
	return 0;                            /* lights and the like: we have none */
}

static int dev_read(IHS_HIDDevice *d, IHS_Buffer *out, size_t len, uint32_t ms)
{
	(void)d;
	(void)out;
	(void)len;
	(void)ms;
	return -1;
}

static int dev_set_feature(IHS_HIDDevice *d, const uint8_t *data, size_t len)
{
	(void)d;
	(void)data;
	(void)len;
	return 0;
}

static void answer(IHS_Buffer *out, const uint8_t *data, size_t len)
{
	/* the library's buffer comes empty; it frees what is in it */
	if (!out->data) {
		out->data = calloc(1, 256);
		out->capacity = out->data ? 256 : 0;
	}
	if (len > out->capacity - out->offset)
		len = out->capacity - out->offset;
	if (len)
		memcpy(out->data + out->offset, data, len);
	out->size = len;
}

static int dev_get_feature(IHS_HIDDevice *d, const uint8_t *what, size_t what_len, IHS_Buffer *out, size_t len)
{
	uint8_t a[21] = { 0 };
	size_t n = sizeof(a);

	if (!what_len || !len)
		return -1;
	a[0] = what[0];
	switch (what[0]) {
	case ASK_WHAT:
		a[1] = 1;                    /* valid; a[2]: not XInput */
		a[3] = 32;                   /* an Xbox One pad */
		a[7] = (uint8_t)(8 | (dev_of(d)->port & 7));     /* player */
		break;
	case ASK_BATTERY:
		a[1] = 4;                    /* on a cable */
		n = 2;
		break;
	case ASK_POWER:
		a[2] = 1;                    /* no battery */
		a[3] = 100;
		break;
	case ASK_LINK:
		a[1] = 1;                    /* on a cable */
		break;
	case ASK_SERIAL:
	case ASK_SERIAL2:
	case ASK_FIRMWARE:
		break;                       /* none */
	default:
		a[0] = 0;
		n = 1;
	}
	answer(out, a, n < len ? n : len);
	return 0;
}

static int dev_no_string(IHS_HIDDevice *d, IHS_Buffer *out)
{
	(void)d;
	answer(out, (const uint8_t *)"", 1);
	return 0;
}

static int dev_name(IHS_HIDDevice *d, IHS_Buffer *out)
{
	static const char name[] = "RetroStone2";

	(void)d;
	answer(out, (const uint8_t *)name, sizeof(name));
	return 0;
}

static int dev_start(IHS_HIDDevice *d, size_t len)
{
	dev_of(d)->len = len < PAD_WIRE ? len : PAD_WIRE;
	send_full(dev_of(d));
	return 0;
}

static int dev_full(IHS_HIDDevice *d)
{
	send_full(dev_of(d));
	return 0;
}

static int dev_disconnect(IHS_HIDDevice *d, int how, const uint8_t *data, size_t len)
{
	(void)d;
	(void)how;
	(void)data;
	(void)len;
	return 0;
}

/* Every 8 ms: the states since the last time, one after the other, so that a
 * short tap is not lost. */
static int dev_poll(IHS_HIDDevice *base)
{
	struct dev *d = dev_of(base);
	struct pad *p = &I.pad[d->port];
	struct pad_state q[QUEUE];
	int n, sent = 0;

	if (!d->len)
		return 0;
	pthread_mutex_lock(&I.mu);
	n = p->n;
	memcpy(q, p->q + 1, (size_t)n * sizeof(q[0]));
	if (n)
		p->q[0] = p->q[n];
	p->n = 0;
	/* opened after the first states, or behind: the newest is enough */
	if (!n && memcmp(&d->sent, &p->q[0], sizeof(d->sent))) {
		q[0] = p->q[0];
		n = 1;
	}
	pthread_mutex_unlock(&I.mu);
	for (int i = 0; i < n; i++) {
		uint8_t was[PAD_WIRE], now[PAD_WIRE];

		if (!memcmp(&q[i], &d->sent, sizeof(q[i])))
			continue;
		pad_wire(&d->sent, was, d->len);
		pad_wire(&q[i], now, d->len);
		IHS_HIDDeviceReportAddDelta(base, was, now, d->len);
		d->sent = q[i];
		sent++;
	}
	if (sent) {
		pthread_mutex_lock(&I.mu);
		I.c.reports += (unsigned)sent;
		pthread_mutex_unlock(&I.mu);
	}
	return sent;
}

static IHS_HIDDevice *dev_alloc(const IHS_HIDDeviceClass *cls)
{
	struct dev *d = calloc(1, sizeof(*d));

	if (d)
		d->base.cls = cls;
	return d ? &d->base : NULL;
}

static const IHS_HIDDeviceClass dev_class = {
	.alloc = dev_alloc, .free = dev_free, .opened = dev_nothing, .close = dev_nothing, .write = dev_write,
	.read = dev_read, .sendFeatureReport = dev_set_feature, .getFeatureReport = dev_get_feature,
	.getVendorString = dev_no_string, .getProductString = dev_name, .getSerialNumberString = dev_no_string,
	.startInputReports = dev_start, .requestFullReport = dev_full, .requestDisconnect = dev_disconnect,
	.poll = dev_poll,
};

/* The list of pads: one number each. */
struct entry { int port; char path[24]; };

static void prov_free(IHS_HIDProvider *p)
{
	(void)p;
}

static bool prov_supports(IHS_HIDProvider *p, const char *path)
{
	(void)p;
	return !strncmp(path, PATH, strlen(PATH));
}

static IHS_HIDDevice *prov_open(IHS_HIDProvider *p, const char *path)
{
	int port = atoi(path + strlen(PATH));
	IHS_HIDDevice *d;
	bool there;

	(void)p;
	pthread_mutex_lock(&I.mu);
	there = port >= 0 && port < INPUT_MAX_PORTS && I.mask & (1u << port);
	if (there)
		I.c.opened++;
	pthread_mutex_unlock(&I.mu);
	if (!there)
		return NULL;
	d = dev_alloc(&dev_class);
	if (d)
		dev_of(d)->port = port;
	return d;
}

static bool prov_changed(IHS_HIDProvider *p)
{
	(void)p;
	return false;                        /* the main thread says so */
}

static IHS_Enumeration *prov_list(IHS_HIDProvider *p)
{
	struct entry *e = calloc(INPUT_MAX_PORTS, sizeof(*e));
	size_t n = 0;
	unsigned mask;

	(void)p;
	pthread_mutex_lock(&I.mu);
	mask = I.mask;
	pthread_mutex_unlock(&I.mu);
	for (int i = 0; e && i < INPUT_MAX_PORTS; i++) {
		if (!(mask & (1u << i)))
			continue;
		e[n].port = i;
		snprintf(e[n].path, sizeof(e[n].path), PATH "%d", i);
		n++;
	}
	if (!n) {
		free(e);
		return IHS_EnumerationEmptyCreate();
	}
	return IHS_EnumerationArrayCreate(e, sizeof(*e), n, free);
}

static void prov_info(IHS_HIDProvider *p, IHS_Enumeration *list, IHS_HIDDeviceInfo *info)
{
	const struct entry *e = list->cls->get(list);

	(void)p;
	/* An Xbox One pad: Steam shows its button signs and passes it on to
	 * games as the pad they all know. */
	info->path = e ? e->path : PATH "0";
	info->product_string = "Xbox One Controller";
	info->serial_number = NULL;
	info->vendor_id = 0x045e;
	info->product_id = 0x02ea;
	info->product_version = 0x0301;
}

static const IHS_HIDProviderClass prov_class = {
	.free = prov_free, .supportsDevice = prov_supports, .openDevice = prov_open, .hasChange = prov_changed,
	.enumerateDevices = prov_list, .deviceInfo = prov_info,
};

IHS_HIDProvider *pads_provider(void)
{
	static IHS_HIDProvider p = { .cls = &prov_class };

	return &p;
}

/* ---------------------------------------------------------- our side */

static unsigned pads_mask(const struct input *in)
{
	unsigned mask = 0;

	for (int p = 0; in && p < INPUT_MAX_PORTS; p++) {
		struct input_port_info pi;

		input_port_info(in, p, &pi);
		if (pi.connected)
			mask |= 1u << p;
	}
	return mask ? mask : 1;
}

int pads_count(const struct input *in)
{
	return __builtin_popcount(pads_mask(in));
}

void pads_guide(int ms)
{
	I.guide_until = mono_us() + ms * 1000;
}

/* With the lock. */
static void push(struct pad *p, const struct pad_state *s)
{
	if (!memcmp(&p->q[p->n], s, sizeof(*s)))
		return;
	/* full (Steam does not listen): the newest takes the last place */
	if (p->n < QUEUE - 1)
		p->n++;
	p->q[p->n] = *s;
}

bool pads_update(struct input *in)
{
	bool guide = mono_us() < I.guide_until, changed;
	unsigned mask, want[INPUT_MAX_PORTS];

	if (!in)
		return false;
	mask = pads_mask(in);
	pthread_mutex_lock(&I.mu);
	changed = mask != I.mask;
	I.mask = mask;
	for (int p = 0; p < INPUT_MAX_PORTS; p++) {
		struct pad_state s = { 0 };

		if (mask & (1u << p)) {
			uint16_t btn = input_port_buttons(in, p);
			int16_t axes[4] = { input_port_analog(in, p, IN_STICK_LEFT, IN_AXIS_X),
					    input_port_analog(in, p, IN_STICK_LEFT, IN_AXIS_Y),
					    input_port_analog(in, p, IN_STICK_RIGHT, IN_AXIS_X),
					    input_port_analog(in, p, IN_STICK_RIGHT, IN_AXIS_Y) };
			struct input_port_info pi;

			input_port_info(in, p, &pi);
			if (pi.device == -1 && pi.has_analog)
				one_stick(&I.one, mono_us(), input_port_held(in, p), &btn, axes);
			pad_map(btn, input_port_analog_button(in, p, IN_L2), input_port_analog_button(in, p, IN_R2), axes,
				guide && p == 0, &s);
		}
		push(&I.pad[p], &s);
		want[p] = mono_us() < I.pad[p].rumble_end ? I.pad[p].rumble : 0;
	}
	pthread_mutex_unlock(&I.mu);
	for (int p = 0; p < INPUT_MAX_PORTS; p++) {
		if (want[p] == I.pad[p].rumble_now)
			continue;
		input_rumble(in, p, 0, (uint16_t)(want[p] >> 16));
		input_rumble(in, p, 1, (uint16_t)want[p]);
		I.pad[p].rumble_now = want[p];
	}
	return changed;
}

void pads_release(void)
{
	const struct pad_state none = { 0 };

	pthread_mutex_lock(&I.mu);
	for (int p = 0; p < INPUT_MAX_PORTS; p++) {
		push(&I.pad[p], &none);
		I.pad[p].rumble = 0;
	}
	pthread_mutex_unlock(&I.mu);
}

void pads_counts(struct pads_counts *c)
{
	pthread_mutex_lock(&I.mu);
	*c = I.c;
	pthread_mutex_unlock(&I.mu);
}
