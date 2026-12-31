/*
 * test_wizard.c - Settings > Controls > Configure a controller, with virtual
 * pads (uinput): a trigger that is a button and an axis counts once, a second
 * identical pad gets the mapping too, a pad unplugged during the steps ends
 * them, a keyboard is not offered. The real screens.c and input layer.
 * Without /dev/uinput or an evdev node: SKIP, but for the steps themselves
 * (which are waited for, which can be skipped).
 *
 * usage: test_wizard THEMES RES
 */
#include "../src/ui/screens.c"

#include <fcntl.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(c, label) do { bool ok_ = (c); printf("  %s: %s\n", ok_ ? "ok" : "FAIL", label); \
	if (!ok_) failures++; } while (0)

static char dir[] = "/tmp/rsos-wiz-XXXXXX";
static struct input *in;
static struct ui *ui;
static int64_t now = 1000;

static void emit(int fd, int type, int code, int value)
{
	struct input_event ev = { .type = (uint16_t)type, .code = (uint16_t)code, .value = value };

	if (write(fd, &ev, sizeof(ev)) != sizeof(ev))
		exit(2);
}

/* A pad no database knows: joystick button codes, a stick, a trigger axis; or
 * a keyboard. Its node is linked into the test's own input folder. */
static int plug(const char *name, bool keyboard, char *link, size_t n)
{
	struct uinput_setup us = { .id = { .bustype = BUS_USB, .vendor = 0x1234, .product = 0x4321, .version = 1 } };
	static const int axes[] = { ABS_X, ABS_Y, ABS_RX, ABS_HAT0X, ABS_HAT0Y };
	char sys[64], p[256];
	int fd = open("/dev/uinput", O_RDWR | O_NONBLOCK | O_CLOEXEC);

	if (fd < 0)
		return -1;
	snprintf(us.name, sizeof(us.name), "%s", name);
	ioctl(fd, UI_SET_EVBIT, EV_KEY);
	if (keyboard) {
		us.id.product++;
		ioctl(fd, UI_SET_KEYBIT, KEY_A);
		ioctl(fd, UI_SET_KEYBIT, KEY_ENTER);
	} else {
		for (int b = 0; b < 12; b++)
			ioctl(fd, UI_SET_KEYBIT, BTN_TRIGGER + b);
		ioctl(fd, UI_SET_EVBIT, EV_ABS);
		for (size_t i = 0; i < ARRAY_SIZE(axes); i++) {
			struct uinput_abs_setup a = { .code = (uint16_t)axes[i] };

			a.absinfo.maximum = axes[i] >= ABS_HAT0X ? 1 : 255;
			a.absinfo.minimum = axes[i] >= ABS_HAT0X ? -1 : 0;
			a.absinfo.value = axes[i] <= ABS_Y ? 128 : 0;
			ioctl(fd, UI_ABS_SETUP, &a);
		}
	}
	if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0 ||
	    ioctl(fd, UI_GET_SYSNAME(sizeof(sys)), sys) < 0)
		return -1;
	for (int t = 0; t < 40; t++) {
		for (int m = 0; m < 64; m++) {
			snprintf(p, sizeof(p), "/sys/devices/virtual/input/%s/event%d", sys, m);
			if (access(p, F_OK) != 0)
				continue;
			snprintf(p, sizeof(p), "/dev/input/event%d", m);
			if (access(p, R_OK) != 0)
				continue;
			snprintf(link, n, "%s/event%d", dir, m);
			return symlink(p, link) == 0 ? fd : -1;
		}
		usleep(50000);
	}
	return -1;
}

static void step(void)
{
	struct input_nav ev;
	enum input_hotkey hk;

	usleep(3000);
	input_poll(in);
	while (input_next_nav(in, &ev))
		;
	while (input_next_hotkey(in, &hk))
		;
	ui_update(ui, now += 50);
}

/* One control pushed and let go: a button, an axis (with its rest value), or
 * both in the same report as a trigger does. */
static void push(int fd, int btn, int axis, int value, int rest)
{
	if (btn >= 0)
		emit(fd, EV_KEY, BTN_TRIGGER + btn, 1);
	if (axis >= 0)
		emit(fd, EV_ABS, axis, value);
	emit(fd, EV_SYN, SYN_REPORT, 0);
	step();
	if (axis >= 0)
		emit(fd, EV_ABS, axis, rest);
	if (btn >= 0)
		emit(fd, EV_KEY, BTN_TRIGGER + btn, 0);
	emit(fd, EV_SYN, SYN_REPORT, 0);
	step();
}

static int slot_of(const char *path)
{
	struct input_device_info di;

	for (int i = 0; i < INPUT_MAX_DEVICES; i++) {
		input_device_info(in, i, &di);
		if (di.present && !strcmp(di.path, path))
			return i;
	}
	return -1;
}

static bool wizard_up(void)
{
	return ui_top(ui) && ui_top(ui)->ops == &wiz_ops;
}

/* A step no pad of the kind can do without: waited for, however long. */
static bool needed(enum input_pad_type type, const char *target)
{
	static const char *const all[] = { "dpup", "dpdown", "dpleft", "dpright", "a", "b", "start" };

	for (size_t i = 0; i < ARRAY_SIZE(all); i++)
		if (!strcmp(target, all[i]))
			return true;
	return type == IN_PAD_MODERN && !strcmp(target, "back");
}

/* The steps of every kind of pad, without a pad */
static void steps(void)
{
	static struct ui u;

	puts("configure a controller: the steps");
	for (int t = 0; t < IN_PAD_TYPES; t++) {
		struct wizard w = { .slot = 0 };
		bool waits = true, moves = true, again = true, skips = true;
		int n = 0;

		wiz_set_type(&w, (enum input_pad_type)t);
		for (u.now = 1000; w.step < w.nsteps; u.now += 10) {
			const struct wstep *st = &w.steps[w.step];
			char e[16];
			int at = w.step;

			w.step_t0 = u.now;
			if (needed(w.type, st->target)) {
				waits = waits && !wiz_waited(&w, u.now + 3600 * 1000);
				u.now += 2 * WIZ_BOUNCE_MS;
				for (int i = 0; i < at; i++)     /* the buttons already set */
					if (w.result[i][0])
						wiz_record(&u, &w, w.result[i]);
				if (w.step != at) {
					again = false;
					break;
				}
			} else {
				moves = moves && !wiz_waited(&w, u.now + WIZ_SKIP_MS) &&
					wiz_waited(&w, u.now + WIZ_SKIP_MS + 1);
				if (!st->axis) {
					u.now += 2 * WIZ_BOUNCE_MS;
					wiz_record(&u, &w, w.result[0]);
					skips = skips && w.step == at + 1 && !w.result[at][0];
					w.step = at;
					w.step_t0 = u.now;
				}
			}
			snprintf(e, sizeof(e), st->axis ? "+a%d" : "b%d", n++);
			wiz_record(&u, &w, e);
			if (w.step != at + 1) {
				moves = false;
				break;
			}
		}
		printf(" %s\n", input_pad_type_id((enum input_pad_type)t));
		CHECK(waits, "the d-pad, A, B, Start (and Select) are waited for");
		CHECK(again, "a button already set does not skip them");
		CHECK(moves, "any other step ends after 6 seconds, or with its button");
		CHECK(skips, "or with a button already set");
	}
}

int main(int argc, char **argv)
{
	char l1[64], l2[64], lk[64], roms[64], map[1200] = "", *s;
	struct input_device_info d1, d2;
	struct input_config ic;
	struct ui_config c;
	struct wizard *w;
	int p1, p2, kb, a, b;

	if (argc < 3 || !mkdtemp(dir))
		return 2;
	steps();
	puts("configure a controller (uinput)");
	p1 = plug("Odd Pad", false, l1, sizeof(l1));
	if (p1 < 0) {
		puts("  SKIP: no uinput pad with an evdev node here");
		rmdir(dir);
		return failures ? 1 : 0;
	}
	p2 = plug("Odd Pad", false, l2, sizeof(l2));
	kb = plug("Odd Keyboard", true, lk, sizeof(lk));
	input_config_defaults(&ic);
	ic.dev_dir = ic.user_map_dir = ic.remap_sys_dir = ic.remap_user_dir = ic.backlight_dir = dir;
	ic.gcdb_path = "/nonexistent";
	in = input_open(&ic);
	snprintf(roms, sizeof(roms), "%s/none", dir);
	mkdir(roms, 0755);
	snprintf(map, sizeof(map), "%s/settings.ini", roms);
	file_write_atomic(map, "language=en\n", 12);   /* no language question */
	ui_config_defaults(&c);
	c.roms_dir = c.data_dir = c.cache_dir = c.themes_user = c.cores_dir = roms;
	c.themes_builtin = argv[1];
	c.res_dir = argv[2];
	c.boot_env = "";
	c.net_helper = "/bin/false";
	c.input = in;
	ui = ui_create(&c);
	ui_set_size(ui, 640, 480);
	a = slot_of(l1);
	b = slot_of(l2);
	input_device_info(in, a, &d1);
	input_device_info(in, b, &d2);
	CHECK(a >= 0 && b >= 0 && !d1.configured && !d2.configured, "two identical unknown pads");

	for (int i = 0; i < 200 && !ui_lists_complete(ui); i++)
		step();          /* the menu loads */

	/* the list */
	open_padcfg(ui);
	{
		struct menu_item *it = menu_find((struct menu *)ui_top(ui), ID_PAD0 + slot_of(lk));

		CHECK(it && it->disabled, "a keyboard's keys are fixed: listed, not offered");
	}
	ui_pop(ui);

	/* every step on the first pad */
	wizard_open(ui, a, IN_PAD_MODERN);
	w = (struct wizard *)ui_top(ui);
	now += 3 * WIZ_SKIP_MS;
	step();
	CHECK(w->step == 0, "the d-pad is waited for");
	push(p1, -1, ABS_HAT0Y, -1, 0);
	push(p1, -1, ABS_HAT0Y, 1, 0);
	push(p1, -1, ABS_HAT0X, -1, 0);
	push(p1, -1, ABS_HAT0X, 1, 0);
	for (int i = 0; i < 6; i++)
		push(p1, i, -1, 0, 0);
	CHECK(w->step == 10 && !strcmp(w->steps[w->step].target, "lefttrigger"), "d-pad and six buttons: L2 is next");
	push(p1, 6, ABS_RX, 255, 0);
	CHECK(w->step == 11, "an L2 that is a button and an axis is one step");
	push(p1, 7, -1, 0, 0);
	push(p1, 8, -1, 0, 0);
	push(p1, 9, -1, 0, 0);
	emit(p1, EV_ABS, ABS_X, 210);            /* the stick leans, then clicks */
	emit(p1, EV_SYN, SYN_REPORT, 0);
	step();
	push(p1, 10, -1, 0, 0);
	emit(p1, EV_ABS, ABS_X, 128);
	emit(p1, EV_SYN, SYN_REPORT, 0);
	step();
	CHECK(w->step == 15, "a stick pushed in while it leans is L3");
	push(p1, 11, -1, 0, 0);
	push(p1, -1, ABS_X, 255, 128);
	CHECK(w->step == 17, "a stick at rest at 128 of 0..255, pushed right");
	push(p1, -1, ABS_Y, 255, 128);
	CHECK(w->step == 18, "and down");
	for (int i = 0; i < 2 && wizard_up(); i++) {     /* no right stick */
		now += WIZ_SKIP_MS;
		step();
	}
	CHECK(!wizard_up(), "the steps end");
	snprintf(map, sizeof(map), "%s/%s.cfg", dir, d1.guid);
	s = file_read(map, NULL);
	printf("  mapping: %s", s ? s : "none\n");
	CHECK(s && strstr(s, ",lefttrigger:b6,righttrigger:b7,back:b8,start:b9,"), "L2, R2, Select, Start are right");
	CHECK(s && strstr(s, ",leftx:a0,lefty:a1,"), "and the left stick");
	free(s);
	unlink(map);
	input_device_info(in, a, &d1);
	input_device_info(in, b, &d2);
	CHECK(d1.source == IN_MAP_USER, "the pad uses it");
	CHECK(d2.source == IN_MAP_USER, "so does the second, identical pad");

	/* both triggers on one axis (three pads of the SDL database; the steps
	 * above write it for others): right half L2, left half R2 */
	{
		struct input_port_info pi;
		int port = 0;

		input_save_user_mapping(in, a, "a:b0,lefttrigger:+a2,righttrigger:-a2");
		for (int i = 0; i < INPUT_MAX_PORTS; i++) {
			input_port_info(in, i, &pi);
			if (pi.device == a)
				port = i;
		}
		emit(p1, EV_ABS, ABS_RX, 128);
		emit(p1, EV_SYN, SYN_REPORT, 0);
		step();
		CHECK(!input_port_buttons(in, port) && input_port_analog_button(in, port, IN_R2) < 0x400,
		      "one axis for L2 and R2: none at rest");
		emit(p1, EV_ABS, ABS_RX, 255);
		emit(p1, EV_SYN, SYN_REPORT, 0);
		step();
		CHECK(input_port_buttons(in, port) == 1 << IN_L2, "pushed one way: L2");
		emit(p1, EV_ABS, ABS_RX, 0);
		emit(p1, EV_SYN, SYN_REPORT, 0);
		step();
		CHECK(input_port_buttons(in, port) == 1 << IN_R2, "the other way: R2");
		CHECK(input_port_analog_button(in, port, IN_R2) > 0x7f00, "with its full analog value");
	}

	/* unplugged in the middle */
	wizard_open(ui, b, IN_PAD_MODERN);
	push(p2, -1, ABS_HAT0Y, -1, 0);
	CHECK(wizard_up(), "configuring the second pad");
	ioctl(p2, UI_DEV_DESTROY);
	usleep(50000);
	step();
	CHECK(slot_of(l2) < 0 && !wizard_up(), "unplugged: the steps end");

	ui_destroy(ui);
	input_close(in);
	close(p1);
	close(p2);
	close(kb);
	snprintf(map, sizeof(map), "rm -rf %s", dir);
	if (system(map) != 0)
		puts("  (temporary folder left behind)");
	printf("%s\n", failures ? "FAILED" : "ALL OK");
	return failures ? 1 : 0;
}
