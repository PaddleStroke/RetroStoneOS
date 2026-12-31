/* Exercise the real polling loop with a pipe as evdev and a state-query
 * mock. EVIOCGKEY flushes queued kernel key events, but cannot flush old
 * events already copied into input_poll's read buffer. No hardware needed. */
#include <stdarg.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

static int state_ioctl(int fd, unsigned long request, ...);
#define ioctl state_ioctl
#include "../src/input/input.c"
#undef ioctl

static bool kernel_held;
static int queries, failures;

static int pad_ioctl(int fd, unsigned long request, void *arg);

static int state_ioctl(int fd, unsigned long request, ...)
{
	va_list ap;
	unsigned long *keys;
	int r;

	va_start(ap, request);
	r = pad_ioctl(fd, request, va_arg(ap, void *));
	va_end(ap);
	if (r != -2)
		return r;
	if (request != EVIOCGKEY(sizeof(unsigned long) * NBITS(KEY_CNT))) {
		errno = ENOTTY;
		return -1;
	}
	va_start(ap, request);
	keys = va_arg(ap, unsigned long *);
	va_end(ap);
	memset(keys, 0, sizeof(unsigned long) * NBITS(KEY_CNT));
	if (kernel_held)
		keys[BTN_EAST / BITS_PER_LONG_] |= 1ul << (BTN_EAST % BITS_PER_LONG_);
	queries++;
	return 0;
}

#define CHECK(c, label) do { printf("  %s: %s\n", (c) ? "ok" : "FAIL", label); \
	if (!(c)) failures++; } while (0)
#define CHECKF(c, ...) do { char l_[160]; snprintf(l_, sizeof(l_), __VA_ARGS__); CHECK(c, l_); } while (0)

static void overflow(bool held)
{
	struct input in = { 0 };
	struct dev d = { 0 }, shoulder = { 0 };
	struct input_event events[] = {
		{ .type = EV_SYN, .code = SYN_DROPPED },
		{ .type = EV_KEY, .code = BTN_SOUTH, .value = 1 }, /* incomplete frame */
		{ .type = EV_SYN, .code = SYN_REPORT },
		{ .type = EV_KEY, .code = BTN_EAST, .value = !held }, /* older than ioctl */
		{ .type = EV_SYN, .code = SYN_REPORT },
	};
	struct epoll_event watch = { .events = EPOLLIN, .data.u32 = 0 };
	int fds[2];

	if (pipe2(fds, O_NONBLOCK | O_CLOEXEC) < 0 || (in.epfd = epoll_create1(EPOLL_CLOEXEC)) < 0)
		exit(2);
	input_config_defaults(&in.cfg);
	in.cap_slot = -1;
	in.last_src = -3;
	in.builtin_present = true;
	for (int p = 0; p < INPUT_MAX_PORTS; p++) in.port_dev[p] = -2;
	in.port_dev[0] = -1;
	for (int b = 0; b < IN_NUM_BUTTONS; b++) in.remap[b] = (uint8_t)b;
	map_reset(&d);
	d.fd = fds[0];
	d.pad = &in.builtin;
	d.builtin = true;
	d.key_map[BTN_EAST] = IN_A;
	d.key_map[BTN_SOUTH] = IN_B;
	in.devs[0] = &d;
	/* A separate built-in device (the shoulder buttons) shares the pad. */
	shoulder.pad = &in.builtin;
	shoulder.builtin = true;
	in.devs[1] = &shoulder;
	in.builtin.cnt[IN_L] = 1;
	epoll_ctl(in.epfd, EPOLL_CTL_ADD, fds[0], &watch);
	kernel_held = held;
	queries = 0;
	if (write(fds[1], events, sizeof(events)) != sizeof(events)) exit(2);
	input_poll(&in);
	CHECK(queries == 1, "overflow queries the kernel's state");
	CHECK(!!(input_port_buttons(&in, 0) & BTN_MASK(IN_A)) == held,
	      held ? "an old release cannot cancel a real hold" : "an old press cannot stick a released button");
	CHECK(!(input_port_buttons(&in, 0) & BTN_MASK(IN_B)), "incomplete events are discarded");
	CHECK(input_port_buttons(&in, 0) & BTN_MASK(IN_L), "the other built-in device keeps its held button");
	CHECK(!!(in.nav_state & BTN_MASK(IN_A)) == held, "menu and game agree after recovery");
	/* Events arriving after the state query must still be processed. */
	events[0] = (struct input_event){ .type = EV_KEY, .code = BTN_EAST, .value = !held };
	events[1] = (struct input_event){ .type = EV_SYN, .code = SYN_REPORT };
	if (write(fds[1], events, 2 * sizeof(events[0])) != 2 * sizeof(events[0])) exit(2);
	input_poll(&in);
	CHECK(!!(input_port_buttons(&in, 0) & BTN_MASK(IN_A)) != held, "fresh input still works after recovery");
	close(fds[0]); close(fds[1]); close(in.epfd);
}

/* A device node that is gone before it is opened (a pad plugged in and out
 * while a game loads), and one that never opens. */
static void lost_node(void)
{
	char dir[] = "/tmp/rsos-input-XXXXXX", node[64];
	struct input_config cfg;
	struct input *in;
	int fd;

	puts("input: a device node that cannot be opened is given up");
	if (!mkdtemp(dir))
		exit(2);
	snprintf(node, sizeof(node), "%s/event7", dir);
	input_config_defaults(&cfg);
	cfg.dev_dir = cfg.user_map_dir = cfg.backlight_dir = dir;
	in = input_open(&cfg);
	fd = open(node, O_CREAT | O_WRONLY, 0600);
	close(fd);
	unlink(node);
	input_poll(in);
	CHECK(input_timeout_ms(in) < 0, "gone already: the menu does not wake up for it");
	if (symlink("/nonexistent", node) < 0)
		exit(2);
	input_poll(in);
	CHECK(input_timeout_ms(in) >= 0, "there but not ready: tried again soon");
	for (int i = 0; i < 25; i++) {
		usleep(100000);
		input_poll(in);
	}
	CHECK(input_timeout_ms(in) < 0, "given up after 2 s");
	unlink(node);
	input_close(in);
	rmdir(dir);
}

/* ------------------------------------------------- issue #10 (held buttons) */
struct rig {
	struct input in;
	struct dev pad, ext;      /* the built-in buttons, a USB pad */
	int fds[2], efds[2];
	uint16_t ext_bus;         /* the USB pad's bus, 0 = USB */
};

static void rig_open(struct rig *r)
{
	struct epoll_event w0 = { .events = EPOLLIN, .data.u32 = 0 };
	struct epoll_event w1 = { .events = EPOLLIN, .data.u32 = 1 };

	memset(r, 0, sizeof(*r));
	if (pipe2(r->fds, O_NONBLOCK | O_CLOEXEC) < 0 || pipe2(r->efds, O_NONBLOCK | O_CLOEXEC) < 0 ||
	    (r->in.epfd = epoll_create1(EPOLL_CLOEXEC)) < 0)
		exit(2);
	input_config_defaults(&r->in.cfg);
	r->in.cap_slot = -1;
	r->in.last_src = -3;
	r->in.builtin_present = true;
	for (int p = 0; p < INPUT_MAX_PORTS; p++) r->in.port_dev[p] = -2;
	r->in.port_dev[0] = -1;   /* P1: the built-in pad */
	r->in.port_dev[1] = 1;    /* P2: the USB pad */
	for (int b = 0; b < IN_NUM_BUTTONS; b++) r->in.remap[b] = (uint8_t)b;
	map_reset(&r->pad);
	r->pad.fd = r->fds[0];
	r->pad.pad = &r->in.builtin;
	r->pad.builtin = true;
	r->pad.key_map[BTN_EAST] = IN_A;
	r->pad.key_map[BTN_SOUTH] = IN_B;
	r->in.devs[0] = &r->pad;
	map_reset(&r->ext);
	r->ext.fd = r->efds[0];
	r->ext.slot = 1;
	r->ext.pad = &r->ext.own;
	r->ext.key_map[BTN_SOUTH] = IN_B;
	r->in.devs[1] = &r->ext;
	epoll_ctl(r->in.epfd, EPOLL_CTL_ADD, r->fds[0], &w0);
	epoll_ctl(r->in.epfd, EPOLL_CTL_ADD, r->efds[0], &w1);
}

static void rig_close(struct rig *r)
{
	close(r->fds[0]); close(r->fds[1]); close(r->efds[0]); close(r->efds[1]); close(r->in.epfd);
}

/* One key event + SYN_REPORT on a device's pipe, then a poll. */
static void key(struct rig *r, bool ext, int code, int value)
{
	struct input_event ev[2] = {
		{ .type = EV_KEY, .code = (uint16_t)code, .value = value },
		{ .type = EV_SYN, .code = SYN_REPORT },
	};

	if (write(ext ? r->efds[1] : r->fds[1], ev, sizeof(ev)) != sizeof(ev)) exit(2);
	input_poll(&r->in);
}

/* One axis event + SYN_REPORT on the USB pad's pipe, then a poll. */
static void axis(struct rig *r, int code, int value)
{
	struct input_event ev[2] = {
		{ .type = EV_ABS, .code = (uint16_t)code, .value = value },
		{ .type = EV_SYN, .code = SYN_REPORT },
	};

	if (write(r->efds[1], ev, sizeof(ev)) != sizeof(ev)) exit(2);
	input_poll(&r->in);
}

#define HELD(r, port, b) (!!(input_port_buttons(&(r)->in, port) & BTN_MASK(b)))

static void held_check(void)
{
	struct rig r;
	int t;

	puts("input: the kernel's key state is checked while a key is held");
	rig_open(&r);
	queries = 0;
	key(&r, false, BTN_EAST, 1);
	CHECK(HELD(&r, 0, IN_A) && queries == 0, "a press is not checked at once");
	t = input_timeout_ms(&r.in);
	CHECK(t >= 0 && t <= HELD_CHECK_MS, "the menu wakes up for the check while a key is held");
	/* the release never arrived: the next check applies it */
	kernel_held = false;
	r.pad.held_check_at = 0;
	input_poll(&r.in);
	CHECK(queries == 1 && !HELD(&r, 0, IN_A), "a lost release is corrected by the check");
	CHECK(!(r.in.nav_state & BTN_MASK(IN_A)), "the menu sees the release too");
	CHECK(input_timeout_ms(&r.in) < 0, "no wake-up once nothing is held");
	/* a real hold stays held, and a long one is logged once */
	key(&r, false, BTN_EAST, 1);
	kernel_held = true;
	r.pad.held_check_at = 0;
	input_poll(&r.in);
	CHECK(HELD(&r, 0, IN_A), "a hold the kernel confirms is kept");
	CHECK(!(r.pad.long_logged & BTN_MASK(IN_A)), "a short hold is not logged");
	r.pad.press_at[IN_A] -= HELD_LOG_MS;
	r.pad.held_check_at = 0;
	input_poll(&r.in);
	CHECK(HELD(&r, 0, IN_A) && (r.pad.long_logged & BTN_MASK(IN_A)), "a 30 s hold is logged");
	key(&r, false, BTN_EAST, 0);
	CHECK(!HELD(&r, 0, IN_A), "the release still works");
	rig_close(&r);
}

static void menu_to_game(void)
{
	struct rig r;

	puts("input: buttons held when a menu gives the pad back to the game");
	rig_open(&r);
	kernel_held = true;   /* (no check runs here: held_check_at is in the future) */
	r.in.mode = INPUT_MODE_UI;            /* the in-game menu is open */
	key(&r, false, BTN_EAST, 1);          /* A on "Resume" */
	key(&r, true, BTN_SOUTH, 1);          /* B on player 2's USB pad */
	input_set_mode(&r.in, INPUT_MODE_GAME);
	CHECK(!HELD(&r, 0, IN_A), "the A that closed the menu does not reach the core");
	CHECK(!HELD(&r, 1, IN_B), "nor a button held on another pad");
	input_poll(&r.in);
	CHECK(!r.in.builtin_used, "nor makes the built-in buttons a player's");
	key(&r, false, BTN_EAST, 0);
	r.pad.key_map[BTN_SELECT] = IN_SELECT;
	r.pad.key_map[BTN_NORTH] = IN_X;
	key(&r, false, BTN_SELECT, 1);
	key(&r, false, BTN_NORTH, 1);
	input_poll(&r.in);
	key(&r, false, BTN_NORTH, 0);
	key(&r, false, BTN_SELECT, 0);
	input_poll(&r.in);
	CHECK(!r.in.builtin_used, "nor does a hotkey (Select and X, the in-game menu)");
	key(&r, false, BTN_EAST, 1);
	input_poll(&r.in);
	CHECK(r.in.builtin_used, "a button on its own does");
	key(&r, false, BTN_SOUTH, 1);
	CHECK(HELD(&r, 0, IN_B), "a button pressed in the game counts at once");
	key(&r, false, BTN_EAST, 0);
	key(&r, true, BTN_SOUTH, 0);
	key(&r, false, BTN_EAST, 1);
	key(&r, true, BTN_SOUTH, 1);
	CHECK(HELD(&r, 0, IN_A), "A counts again once released and pressed");
	CHECK(HELD(&r, 1, IN_B), "player 2's B too (not a hotkey pad)");
	input_set_mode(&r.in, INPUT_MODE_GAME);
	CHECK(HELD(&r, 0, IN_A), "game to game: nothing is suppressed");
	rig_close(&r);
}

static void stick_detect(void)
{
	struct rig r;
	struct dev s;

	puts("input: the built-in stick is fitted only when it reads centred");
	rig_open(&r);
	memset(&s, 0, sizeof(s));
	map_reset(&s);
	s.builtin = s.builtin_stick = true;
	s.pad = &r.in.builtin;
	s.ax[ABS_X] = (struct axmap){ AX_STICK, 0, 0, false, false };
	s.ax[ABS_Y] = (struct axmap){ AX_STICK, 0, 1, false, false };
	for (int a = ABS_X; a <= ABS_Y; a++)
		s.absinfo[a] = (struct input_absinfo){ .minimum = 0, .maximum = 3000, .flat = 400 };
	/* floating inputs near an edge of the range: not a stick */
	r.in.stick_raw[0] = 2950;
	r.in.stick_raw[1] = 60;
	handle_abs(&r.in, &s, ABS_X, 2950);
	handle_abs(&r.in, &s, ABS_Y, 60);
	CHECK(!r.in.stick_fitted, "in range but far from the centre: not fitted");
	CHECK(!r.in.builtin.stick_nav[0] && !r.in.builtin.stick_nav[3] && !r.in.builtin.analog[0][0],
	      "no direction from an unfitted stick");
	handle_abs(&r.in, &s, ABS_X, 4000);
	CHECK(!r.in.stick_fitted, "out of range: not fitted");
	/* a real stick at rest (the RetroStone2's is centred near 1350..1650) */
	handle_abs(&r.in, &s, ABS_X, 1650);
	handle_abs(&r.in, &s, ABS_Y, 1350);
	CHECK(r.in.stick_fitted, "centred readings: fitted");
	CHECK(!r.in.builtin.stick_nav[0] && !r.in.builtin.stick_nav[1] && !r.in.builtin.stick_nav[2] &&
	      !r.in.builtin.stick_nav[3], "at rest: no direction");
	handle_abs(&r.in, &s, ABS_X, 3000);
	CHECK(r.in.builtin.stick_nav[3], "once fitted, a full push steers");
	handle_abs(&r.in, &s, ABS_X, 4095);
	CHECK(!r.in.stick_fitted && !r.in.builtin.stick_nav[3], "unplugged: not fitted, no direction");
	rig_close(&r);
}

/* ------------------------------------------- issue #6 (keyboard in a game) */
static bool next_hk(struct input *in, enum input_hotkey want)
{
	enum input_hotkey hk;
	bool seen = false;

	while (input_next_hotkey(in, &hk))
		if (hk == want)
			seen = true;
	return seen;
}

static void keyboard_in_game(void)
{
	struct rig r;
	enum input_hotkey hk;
	bool seen;

	puts("input: a keyboard can open the in-game menu and use the hotkeys");
	rig_open(&r);
	kernel_held = false;
	/* the second device is a USB keyboard: no player port */
	map_reset(&r.ext);
	r.ext.keyboard = true;
	map_keyboard(&r.ext);
	r.in.port_dev[1] = -2;
	r.in.mode = INPUT_MODE_GAME;
	while (input_next_hotkey(&r.in, &hk))
		;
	key(&r, true, KEY_ESC, 1);
	seen = next_hk(&r.in, IN_HK_MENU);   /* (CHECK evaluates its condition twice) */
	CHECK(seen, "Esc in a game opens the in-game menu");
	key(&r, true, KEY_ESC, 0);
	CHECK(!(pad_buttons(&r.ext.own) & BTN_MASK(IN_B)), "and is not a held B");
	/* Esc pressed in the menu (B: back to the game), released in the game */
	r.in.mode = INPUT_MODE_UI;
	key(&r, true, KEY_ESC, 1);
	CHECK(pad_buttons(&r.ext.own) & BTN_MASK(IN_B), "Esc is B in a menu");
	input_set_mode(&r.in, INPUT_MODE_GAME);
	key(&r, true, KEY_ESC, 0);
	CHECK(!(pad_buttons(&r.ext.own) & BTN_MASK(IN_B)), "its release in the game is not lost");
	seen = next_hk(&r.in, IN_HK_MENU);
	CHECK(!seen, "and does not reopen the menu");
	/* Tab (Select) + Space (Start) */
	key(&r, true, KEY_TAB, 1);
	key(&r, true, KEY_SPACE, 1);
	seen = next_hk(&r.in, IN_HK_EXIT);
	CHECK(seen, "Tab + Space exits the game");
	key(&r, true, KEY_SPACE, 0);
	key(&r, true, KEY_TAB, 0);
	/* nothing of it reaches a player */
	CHECK(!HELD(&r, 0, IN_START) && !HELD(&r, 0, IN_SELECT), "player 1 does not see the keyboard");
	rig_close(&r);
}

/* A Retrolink N64 pad (0079:0006, buttons as recorded on a console):
 * A b6, B b8, Z b7, L b4, R b5, Start b9, C-up b0, C-down b2, C-left b3,
 * C-right b1, in the database's names for an N64 pad (input.h) */
#define RETROLINK_N64 "a:b6,b:b8,-righty:b0,+righty:b2,-rightx:b3,+rightx:b1,lefttrigger:b7," \
	"leftshoulder:b4,rightshoulder:b5,start:b9,dpup:h0.1,type:n64"
#define N64B(i) (BTN_TRIGGER + (i))

static bool next_nav(struct input *in, enum input_btn want)
{
	struct input_nav ev;
	bool seen = false;

	while (input_next_nav(in, &ev))
		if (ev.btn == want && ev.type == IN_NAV_PRESS)
			seen = true;
	return seen;
}

static void n64_pad(void)
{
	struct rig r;
	enum input_hotkey hk;
	char sdl[2048];
	bool seen;

	puts("input: an N64 pad profile (type n64)");
	rig_open(&r);
	kernel_held = false;
	map_reset(&r.ext);
	for (int c = 0; c < KEY_CNT; c++)
		r.ext.btn_index[c] = -1;
	for (int i = 0; i < 12; i++)
		r.ext.btn_index[N64B(i)] = (int16_t)i;
	r.ext.hat_index[0] = 0;
	CHECK(apply_sdl_mapping(&r.ext, RETROLINK_N64) >= 10, "the profile applies");
	CHECK(r.ext.type == IN_PAD_N64, "its type is n64");
	strlcpy_(r.ext.guid, "03000000790000000600000010010000", sizeof(r.ext.guid));
	strlcpy_(r.ext.name, "Generic USB Joystick", sizeof(r.ext.name));
	r.ext.source = IN_MAP_USER;
	r.ext.configured = true;

	/* its stick: not in the profile, so the usual X / Y axes */
	{
		unsigned long absbits[ABS_CNT / (8 * sizeof(unsigned long)) + 1] = { 0 };
		struct input_event ev = { .type = EV_ABS, .code = ABS_X, .value = 255 };
		char elem[16];

		absbits[0] = (1UL << ABS_X) | (1UL << ABS_Y);
		default_left_stick(&r.ext, absbits);
		CHECK(r.ext.ax[ABS_X].kind == AX_STICK && r.ext.ax[ABS_Y].kind == AX_STICK,
		      "a profile without the stick gets X / Y");
		/* the wizard: an 8-bit stick (0..255, rest 128) pushed all the way */
		r.ext.axis_index[ABS_X] = 0;
		r.ext.axis_index[ABS_Y] = 1;
		for (int a = ABS_X; a <= ABS_Y; a++) {
			r.ext.absinfo[a] = (struct input_absinfo){ .minimum = 0, .maximum = 255 };
			r.ext.abs_rest[a] = 128;
		}
		r.in.cap_slot = 1;
		capture_event(&r.in, &r.ext, &ev);
		seen = input_capture_next(&r.in, elem, sizeof(elem)) && !strcmp(elem, "+a0");
		CHECK(seen, "the wizard sees an 8-bit stick pushed right");
		r.in.cap_slot = -1;
	}

	/* in a game: positional for the N64 core, C buttons also on the right stick */
	r.in.mode = INPUT_MODE_GAME;
	key(&r, true, N64B(6), 1);
	CHECK(HELD(&r, 1, IN_B), "A is RetroPad B (the N64 core's A)");
	key(&r, true, N64B(6), 0);
	key(&r, true, N64B(0), 1);
	CHECK(input_port_analog(&r.in, 1, 1, 1) == -0x7fff, "C-up pushes the right stick up");
	key(&r, true, N64B(0), 0);
	CHECK(input_port_analog(&r.in, 1, 1, 1) == 0, "and lets it go");
	key(&r, true, N64B(1), 1);
	CHECK(input_port_analog(&r.in, 1, 1, 0) == 0x7fff, "C-right pushes it right");
	key(&r, true, N64B(1), 0);

	/* Z + Start: a short press is ordinary play, a held second the menu */
	while (input_next_hotkey(&r.in, &hk))
		;
	key(&r, true, N64B(7), 1);
	key(&r, true, N64B(9), 1);
	CHECK(input_quit_combo_held(&r.in), "Z + Start counts as the quit combination");
	seen = next_hk(&r.in, IN_HK_MENU);
	CHECK(!seen, "Z + Start pressed: no menu yet");
	CHECK(input_timeout_ms(&r.in) > 0 && input_timeout_ms(&r.in) <= 1000, "the hold is timed");
	r.ext.held_check_at = ui_now_ms() + 60000;   /* the mock's kernel state says released */
	usleep(1100 * 1000);
	input_poll(&r.in);
	seen = next_hk(&r.in, IN_HK_MENU);
	CHECK(seen, "Z + Start held a second opens the in-game menu");
	key(&r, true, N64B(9), 0);
	key(&r, true, N64B(7), 0);

	/* in the menus: A confirms, B goes back */
	input_set_mode(&r.in, INPUT_MODE_UI);
	while (next_nav(&r.in, IN_A))
		;
	key(&r, true, N64B(6), 1);
	seen = next_nav(&r.in, IN_A);
	CHECK(seen, "in the menu, A confirms");
	key(&r, true, N64B(6), 0);
	key(&r, true, N64B(8), 1);
	seen = next_nav(&r.in, IN_B);
	CHECK(seen, "and B goes back");
	key(&r, true, N64B(8), 0);

	/* for the native games: SDL's layout, without our own fields */
	input_sdl_mappings(&r.in, sdl, sizeof(sdl));
	CHECK(strstr(sdl, "03000000790000000600000010010000,N64 Controller (Generic USB Joystick),") != NULL,
	      "an SDL line per pad, named N64 for the games that choose a layout by name");
	CHECK(strstr(sdl, "b:b8,") && strstr(sdl, "-righty:b0,") && strstr(sdl, "+rightx:b1,"),
	      "B on b, the C buttons on the right stick");
	CHECK(strstr(sdl, "rightshoulder:b5,") && strstr(sdl, "righttrigger:b5,"), "R on the shoulder and the trigger");
	CHECK(strstr(sdl, "a:b6,") && strstr(sdl, "lefttrigger:b7,") && strstr(sdl, "dpup:h0.1,"),
	      "A, Z and the d-pad as set up");
	CHECK(!strstr(sdl, "type:"), "no type field for SDL");
	CHECK(strstr(sdl, "leftx:a0,lefty:a1,") != NULL, "and the default stick for SDL");
	rig_close(&r);
}

/* ------------------------------------------ known pads (no hardware here) */
#define END (-1)

static void set_bits(unsigned long *bits, const int *codes)
{
	for (; *codes != END; codes++)
		bits[*codes / BITS_PER_LONG_] |= 1ul << (*codes % BITS_PER_LONG_);
}

/* The pad as the kernel would show it (bus, ids, driver, codes), resolved
 * as input_open() does, into the rig's USB slot */
static void plug_known(struct rig *r, uint16_t vendor, uint16_t product, uint16_t version,
		 const char *driver, const char *name, const int *keys, const int *abs)
{
	unsigned long kb[NBITS(KEY_CNT)] = { 0 }, ab[NBITS(ABS_CNT)] = { 0 };
	struct input_nav ev;
	enum input_hotkey hk;

	set_bits(kb, keys);
	set_bits(ab, abs);
	r->ext.id = (struct input_id){ .bustype = r->ext_bus ? r->ext_bus : BUS_USB, .vendor = vendor, .product = product,
				       .version = version };
	strlcpy_(r->ext.driver, driver, sizeof(r->ext.driver));
	strlcpy_(r->ext.name, name, sizeof(r->ext.name));
	resolve_mapping(&r->in, &r->ext, kb, ab);
	pad_release_all(&r->ext.own);
	memset(r->ext.down, 0, sizeof(r->ext.down));
	r->ext.own.has_analog = has_left_stick(&r->ext, ab);
	while (input_next_nav(&r->in, &ev))
		;
	while (input_next_hotkey(&r->in, &hk))
		;
}

/* A press and release in a game: the RetroPad buttons it held */
static uint16_t game_press(struct rig *r, int code)
{
	uint16_t b;

	input_set_mode(&r->in, INPUT_MODE_GAME);
	key(r, true, code, 1);
	b = input_port_buttons(&r->in, 1);
	key(r, true, code, 0);
	return b;
}

/* A press and release in the menus: did the menu see `want`? */
static bool ui_press(struct rig *r, int code, enum input_btn want)
{
	bool seen;

	input_set_mode(&r->in, INPUT_MODE_UI);
	while (next_nav(&r->in, want))
		;
	key(r, true, code, 1);
	seen = next_nav(&r->in, want);
	key(r, true, code, 0);
	return seen;
}

static void known_pads(void)
{
	/* linux 6.18 hid-nintendo, n64con_button_mappings */
	static const int nso_n64_keys[] = { BTN_A, BTN_B, BTN_C, BTN_X, BTN_Y, BTN_Z, BTN_TL, BTN_TR,
					    BTN_TL2, BTN_TR2, BTN_SELECT, BTN_START, BTN_MODE, END };
	static const int stick_hat[] = { ABS_X, ABS_Y, ABS_HAT0X, ABS_HAT0Y, END };
	/* a 16-button HID joystick (hid-generic) with six axes */
	static const int hid16[] = { 0x120, 0x121, 0x122, 0x123, 0x124, 0x125, 0x126, 0x127, 0x128,
				     0x129, 0x12a, 0x12b, 0x12c, 0x12d, 0x12e, 0x12f, END };
	static const int six_axes[] = { ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ, END };
	/* a 15-button HID gamepad (BTN_SOUTH ...) */
	static const int gp15[] = { 0x130, 0x131, 0x132, 0x133, 0x134, 0x135, 0x136, 0x137, 0x138,
				    0x139, 0x13a, 0x13b, 0x13c, 0x13d, 0x13e, END };
	static const int four_axes_hat[] = { ABS_X, ABS_Y, ABS_Z, ABS_RZ, ABS_HAT0X, ABS_HAT0Y, END };
	/* xpad: BTN_X (the kernel's NORTH) is the left button, BTN_Y (WEST) the
	 * top one; the first Xbox's black and white buttons are BTN_C / BTN_Z */
	static const int x360_keys[] = { BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_SELECT,
					 BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR, END };
	static const int x360_abs[] = { ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ, ABS_HAT0X,
					ABS_HAT0Y, END };
	static const int xbox1_keys[] = { BTN_A, BTN_B, BTN_X, BTN_Y, BTN_C, BTN_Z, BTN_SELECT,
					  BTN_START, BTN_THUMBL, BTN_THUMBR, END };
	/* an arcade stick (xpad, L2 / R2 as buttons) */
	static const int hori_abs[] = { ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y, END };
	/* hid-steam: its labels are the Xbox's */
	static const int steam_keys[] = { BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2,
					  BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR,
					  BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT,
					  BTN_THUMB, BTN_THUMB2, BTN_GEAR_DOWN, BTN_GEAR_UP, END };
	static const int steam_abs[] = { ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y, ABS_HAT2X,
					 ABS_HAT2Y, END };
	/* hid-playstation */
	static const int ps_keys[] = { BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2,
				       BTN_TR2, BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR, END };
	/* hid-nintendo gencon / nescon / a right Joy-Con (SL and SR are TL and
	 * TL2; its stick is RX / RY, and it has no other axis) */
	static const int gen_keys[] = { BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_Z, BTN_TL,
					BTN_TR, BTN_SELECT, BTN_START, BTN_MODE, END };
	static const int nes_keys[] = { BTN_SOUTH, BTN_EAST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, END };
	static const int jcr_keys[] = { BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TR, BTN_TR2,
					BTN_START, BTN_THUMBR, BTN_MODE, BTN_TL, BTN_TL2, END };
	static const int jcr_abs[] = { ABS_RX, ABS_RY, END };
	/* a DualSense's touch pad, a device of its own */
	static const int touch_keys[] = { BTN_LEFT, BTN_TOOL_FINGER, BTN_TOUCH, BTN_TOOL_DOUBLETAP, END };
	static const int touch_abs[] = { ABS_X, ABS_Y, ABS_MT_SLOT, ABS_MT_POSITION_X,
					 ABS_MT_POSITION_Y, END };
	struct rig r;
	char dir[] = "/tmp/rsos-input-XXXXXX", sdl[4096], path[128];
	unsigned long kb[NBITS(KEY_CNT)] = { 0 }, ab[NBITS(ABS_CNT)] = { 0 };
	enum input_hotkey hk;
	bool seen;
	uint16_t b;
	FILE *f;

	puts("input: known pads, as their kernel drivers and the database lay them out");
	rig_open(&r);
	kernel_held = false;
	if (!mkdtemp(dir))
		exit(2);
	r.in.cfg.user_map_dir = dir;
	r.in.cfg.gcdb_path = "third_party/sdl-gamecontrollerdb/gamecontrollerdb.txt";

	/* Nintendo Switch Online N64 (hid-nintendo) */
	plug_known(&r, 0x057e, 0x2019, 0x8111, "nintendo", "N64 Controller", nso_n64_keys, stick_hat);
	CHECK(r.ext.source == IN_MAP_PROFILE && r.ext.type == IN_PAD_N64, "NSO N64: a built-in N64 profile");
	input_set_mode(&r.in, INPUT_MODE_GAME);
	key(&r, true, BTN_SELECT, 1);
	CHECK(input_port_analog(&r.in, 1, 1, 1) == -0x7fff, "NSO N64: C-up (the kernel's Select) is C-up");
	key(&r, true, BTN_SELECT, 0);
	CHECK(game_press(&r, BTN_EAST) == BTN_MASK(IN_Y), "NSO N64: B (the kernel's EAST) is the N64 core's B");
	CHECK(game_press(&r, BTN_TL2) == BTN_MASK(IN_L2), "NSO N64: Z is L2");
	CHECK(ui_press(&r, BTN_SOUTH, IN_A), "NSO N64: A confirms in the menu");
	input_sdl_mappings(&r.in, sdl, sizeof(sdl));
	CHECK(strstr(sdl, "a:b0,") && strstr(sdl, "b:b1,") && strstr(sdl, "-righty:b10,") &&
	      strstr(sdl, "+rightx:b2,") && strstr(sdl, "lefttrigger:b8,") && strstr(sdl, "guide:b12,"),
	      "NSO N64: native games get the database's layout for it");
	{
		/* a port's layout renames the elements (all at once: two can swap) */
		static char s2[8192];

		input_sdl_mappings_layout(&r.in, s2, sizeof(s2),
					  "# comment\nz = righttrigger\ncup = leftshoulder\nl=back\nb = x\nr = none\n");
		CHECK(strstr(s2, "righttrigger:b8,") && !strstr(s2, "lefttrigger:"), "layout: Z moved to the right trigger");
		CHECK(strstr(s2, "leftshoulder:b10,") && !strstr(s2, "-righty:"), "layout: C-up moved to the left shoulder");
		CHECK(strstr(s2, "x:b1,") && !strstr(s2, "b:b1,"), "layout: B moved to x");
		CHECK(strstr(s2, "back:") && !strstr(s2, "rightshoulder:"), "layout: L is back, R dropped");
		CHECK(strstr(s2, "+rightx:b2,") && strstr(s2, "a:b0,"), "layout: what it does not name stays");
		CHECK(strstr(s2, "platform:Linux,\n"), "layout: the line still ends properly");
		input_sdl_mappings_layout(&r.in, s2, sizeof(s2), NULL);
		CHECK(strstr(s2, "lefttrigger:b8,") && strstr(s2, "b:b1,"), "no layout: unchanged");
	}

	/* Mayflash GameCube adapter, PC mode (hid-generic; the database knows it) */
	plug_known(&r, 0x0079, 0x1844, 0x0110, "hid-generic", "Mayflash GC", hid16, six_axes);
	CHECK(r.ext.source == IN_MAP_GCDB && r.ext.type == IN_PAD_GC, "Mayflash: a GameCube pad from the database");
	CHECK(game_press(&r, 0x121) == BTN_MASK(IN_B), "GameCube: A is RetroPad B");
	CHECK(game_press(&r, 0x120) == BTN_MASK(IN_Y), "GameCube: B (left of A) is RetroPad Y");
	CHECK(game_press(&r, 0x122) == BTN_MASK(IN_A), "GameCube: X (right of A) is RetroPad A");
	CHECK(game_press(&r, 0x127) == BTN_MASK(IN_R), "GameCube: Z is R1");
	CHECK(ui_press(&r, 0x121, IN_A), "GameCube: A confirms in the menu");
	CHECK(ui_press(&r, 0x120, IN_B), "GameCube: B goes back");
	input_set_mode(&r.in, INPUT_MODE_GAME);
	key(&r, true, 0x127, 1);
	key(&r, true, 0x129, 1);
	CHECK(input_quit_combo_held(&r.in), "GameCube: Z + Start is the quit combination");
	key(&r, true, 0x129, 0);
	key(&r, true, 0x127, 0);
	input_sdl_mappings(&r.in, sdl, sizeof(sdl));
	CHECK(strstr(sdl, "a:b1,") && strstr(sdl, "b:b0,") && strstr(sdl, "x:b2,") &&
	      strstr(sdl, "rightshoulder:b7,"), "GameCube: native games get the database's labels");

	/* 8BitDo N64 (hid-generic; the database knows it): C on a real stick */
	plug_known(&r, 0x2dc8, 0x2869, 0x0111, "hid-generic", "8BitDo N64", gp15, four_axes_hat);
	CHECK(r.ext.source == IN_MAP_GCDB && r.ext.type == IN_PAD_N64, "8BitDo N64: an N64 pad from the database");
	CHECK(game_press(&r, 0x131) == BTN_MASK(IN_Y), "8BitDo N64: B is the N64 core's B");
	CHECK(game_press(&r, 0x138) == BTN_MASK(IN_L2), "8BitDo N64: Z is L2");
	CHECK(r.ext.ax[ABS_Z].kind == AX_STICK && r.ext.ax[ABS_Z].a == 1, "8BitDo N64: its C stick is the right stick");

	/* Xbox pads (xpad), by position like every pad: the database's line, and
	 * the driver's own layout for one the database does not know */
	for (int i = 0; i < 2; i++) {
		const char *who = i ? "an unknown Xbox pad" : "Xbox 360";

		plug_known(&r, i ? 0x1234 : 0x045e, i ? 0x5678 : 0x028e, 0x0114, "xpad",
			   "Microsoft X-Box 360 pad", x360_keys, x360_abs);
		CHECKF(r.ext.source == (i ? IN_MAP_PROFILE : IN_MAP_GCDB) && r.ext.type == IN_PAD_MODERN,
		       "%s: %s", who, i ? "the driver's layout" : "the database's line");
		CHECKF(game_press(&r, BTN_A) == BTN_MASK(IN_B), "%s: A (bottom) is RetroPad B", who);
		CHECKF(game_press(&r, BTN_B) == BTN_MASK(IN_A), "%s: B (right) is RetroPad A", who);
		CHECKF(game_press(&r, BTN_X) == BTN_MASK(IN_Y), "%s: X (left) is RetroPad Y", who);
		CHECKF(game_press(&r, BTN_Y) == BTN_MASK(IN_X), "%s: Y (top) is RetroPad X", who);
		CHECKF(game_press(&r, BTN_TL) == BTN_MASK(IN_L) && game_press(&r, BTN_TR) == BTN_MASK(IN_R) &&
		       game_press(&r, BTN_SELECT) == BTN_MASK(IN_SELECT) &&
		       game_press(&r, BTN_START) == BTN_MASK(IN_START), "%s: L1, R1, Back and Start", who);
		CHECKF(r.ext.ax[ABS_Z].kind == AX_TRIGGER && r.ext.ax[ABS_RX].kind == AX_STICK &&
		       r.ext.ax[ABS_RX].a == 1, "%s: analog triggers, the right stick on RX / RY", who);
		CHECKF(r.ext.own.has_analog, "%s: it has a stick", who);
	}
	input_set_mode(&r.in, INPUT_MODE_GAME);
	while (input_next_hotkey(&r.in, &hk))
		;
	key(&r, true, BTN_MODE, 1);
	seen = next_hk(&r.in, IN_HK_MENU);
	CHECK(seen, "Guide in a game opens the in-game menu");
	CHECK(!input_quit_combo_held(&r.in), "Guide held (that switches many pads off) never ends a game");
	key(&r, true, BTN_MODE, 0);

	/* the first Xbox's pads: black and white are R1 and L1 */
	for (int i = 0; i < 2; i++) {
		plug_known(&r, i ? 0x1234 : 0x045e, i ? 0x5679 : 0x0202, 0x0100, "xpad",
			   "Microsoft X-Box pad v1 (US)", xbox1_keys, x360_abs);
		CHECKF(game_press(&r, BTN_Z) == BTN_MASK(IN_L) && game_press(&r, BTN_C) == BTN_MASK(IN_R) &&
		       game_press(&r, BTN_X) == BTN_MASK(IN_Y), "%s: white is L1, black R1, X on the left",
		       i ? "an unknown first Xbox pad" : "first Xbox");
	}

	/* a line made under another driver (8BitDo's own mode) is not used */
	plug_known(&r, 0x2dc8, 0x6001, 0x0111, "xpad", "8BitDo SN30 Pro", x360_keys, x360_abs);
	CHECK(game_press(&r, BTN_A) == BTN_MASK(IN_B) && game_press(&r, BTN_X) == BTN_MASK(IN_Y) &&
	      game_press(&r, BTN_START) == BTN_MASK(IN_START), "a database line that does not fit the driver is passed over");
	plug_known(&r, 0x2dc8, 0x6001, 0x0111, "hid-generic", "8BitDo SN30 Pro", gp15, four_axes_hat);
	CHECK(r.ext.source == IN_MAP_GCDB && game_press(&r, 0x131) == BTN_MASK(IN_B),
	      "and it is used under its own driver");

	/* fight sticks: the driver says they have a stick, the database knows better */
	plug_known(&r, 0x0f0d, 0x0016, 0x0100, "xpad", "Hori Real Arcade Pro.EX", ps_keys, hori_abs);
	CHECK(!r.ext.own.has_analog, "an arcade stick has no analog stick: its d-pad steers in N64 games");
	CHECK(game_press(&r, BTN_X) == BTN_MASK(IN_Y), "and its X is RetroPad Y");

	/* Steam Controller */
	for (int i = 0; i < 2; i++) {
		plug_known(&r, 0x28de, i ? 0x1199 : 0x1142, 0x0111, "hid-steam", "Steam Controller", steam_keys, steam_abs);
		CHECKF(game_press(&r, BTN_X) == BTN_MASK(IN_Y) && game_press(&r, BTN_Y) == BTN_MASK(IN_X) &&
		       game_press(&r, BTN_DPAD_UP) == BTN_MASK(IN_UP) && r.ext.ax[ABS_HAT0X].kind == AX_NONE,
		       "Steam Controller%s: X left, Y top, the pad's clicks are the d-pad", i ? " (unknown)" : "");
	}

	/* PlayStation, by a listed version and by one no line has */
	for (int i = 0; i < 2; i++) {
		plug_known(&r, 0x054c, 0x0ce6, i ? 0x9999 : 0x8111, "playstation", "DualSense", ps_keys, x360_abs);
		CHECKF(game_press(&r, BTN_NORTH) == BTN_MASK(IN_X) && game_press(&r, BTN_WEST) == BTN_MASK(IN_Y) &&
		       game_press(&r, BTN_SOUTH) == BTN_MASK(IN_B) && game_press(&r, BTN_THUMBL) == BTN_MASK(IN_L3),
		       "DualSense%s: triangle top, square left", i ? " (another version)" : "");
	}

	plug_known(&r, 0x054c, 0x0268, 0x0110, "sony", "PS3 pad", ps_keys, x360_abs);
	CHECK(r.ext.source == IN_MAP_GCDB, "a version the driver did not mark: the database's line, whatever it says");

	/* a pad without a stick that reports ABS_X / Y all the same */
	{
		static struct dev s;

		map_reset(&s);
		set_bits(kb, hid16);
		set_bits(ab, stick_hat);
		make_sdl_indices(&s, kb, ab);
		CHECK(apply_sdl_mapping(&s, "a:b0,b:b1,dpup:h0.1") == 3, "a set-up without a stick");
		default_left_stick(&s, ab);
		CHECK(!has_left_stick(&s, ab), "stays without one: its d-pad steers in N64 games");
		s.type = IN_PAD_N64;
		default_left_stick(&s, ab);
		CHECK(has_left_stick(&s, ab), "on an N64 pad the usual axes are its stick");
		memset(kb, 0, sizeof(kb));
		memset(ab, 0, sizeof(ab));
	}

	/* NSO Genesis: the kernel, not the database line for another layout */
	plug_known(&r, 0x057e, 0x201e, 0x8111, "", "Sega Genesis Control Pad", gen_keys, stick_hat);
	CHECK(r.ext.source == IN_MAP_PROFILE, "NSO Genesis: not the database's line");
	CHECK(game_press(&r, BTN_WEST) == BTN_MASK(IN_Y), "NSO Genesis: A is RetroPad Y");
	CHECK(game_press(&r, BTN_SOUTH) == BTN_MASK(IN_B), "NSO Genesis: B is RetroPad B");
	CHECK(game_press(&r, BTN_EAST) == BTN_MASK(IN_A), "NSO Genesis: C is RetroPad A");

	/* NSO NES (it says it is a Joy-Con) and a real right Joy-Con */
	plug_known(&r, 0x057e, 0x2007, 0x8111, "nintendo", "Joy-Con (R)", nes_keys, stick_hat);
	CHECK(game_press(&r, BTN_SOUTH) == BTN_MASK(IN_A), "NSO NES: A (the kernel's SOUTH) is RetroPad A");
	CHECK(game_press(&r, BTN_EAST) == BTN_MASK(IN_B), "NSO NES: B is RetroPad B");
	r.ext_bus = BUS_BLUETOOTH;
	plug_known(&r, 0x057e, 0x2007, 0x8001, "nintendo", "Joy-Con (R)", jcr_keys, jcr_abs);
	r.ext_bus = 0;
	CHECK(game_press(&r, BTN_EAST) == BTN_MASK(IN_B) && game_press(&r, BTN_NORTH) == BTN_MASK(IN_A) &&
	      game_press(&r, BTN_SOUTH) == BTN_MASK(IN_Y) && game_press(&r, BTN_WEST) == BTN_MASK(IN_X),
	      "a right Joy-Con, held sideways: the buttons by position");
	CHECK(game_press(&r, BTN_TL) == BTN_MASK(IN_L) && game_press(&r, BTN_TL2) == BTN_MASK(IN_R),
	      "SL and SR are L1 and R1");
	CHECK(r.ext.own.has_analog, "its stick (RX / RY) is the left stick");
	r.ext.absinfo[ABS_RX] = r.ext.absinfo[ABS_RY] = (struct input_absinfo){ .minimum = -32767, .maximum = 32767 };
	input_set_mode(&r.in, INPUT_MODE_GAME);
	axis(&r, ABS_RY, -32767);
	CHECK(input_port_analog(&r.in, 1, 0, 0) > 0x7f00, "turned with the Joy-Con: its up is right");
	axis(&r, ABS_RY, 0);
	axis(&r, ABS_RX, 32767);
	CHECK(input_port_analog(&r.in, 1, 0, 1) > 0x7f00, "its right is down");
	input_set_mode(&r.in, INPUT_MODE_UI);
	seen = next_nav(&r.in, IN_DOWN);
	axis(&r, ABS_RX, 0);
	axis(&r, ABS_RX, 32767);
	seen = next_nav(&r.in, IN_DOWN) || seen;
	CHECK(seen, "and it moves in the menus");
	axis(&r, ABS_RX, 0);

	/* names in the database */
	CHECK(type_from_name("Raphnet GC and N64 Adapter") == IN_PAD_GC &&
	      type_from_name("NSO GameCube Controller") == IN_PAD_GC &&
	      type_from_name("PS SS N64 Adapter") == IN_PAD_N64 &&
	      type_from_name("Hyperkin Admiral N64 Controller") == IN_PAD_N64 &&
	      type_from_name("MSI GC20 V2") == IN_PAD_MODERN &&
	      type_from_name("Be1 GC101 Xbox 360 Controller") == IN_PAD_MODERN,
	      "N64 and GameCube pads by their names in the database");

	/* not a pad: a PlayStation pad's touch pad */
	set_bits(kb, touch_keys);
	set_bits(ab, touch_abs);
	CHECK(!caps_are_pad(kb, ab, 4), "a DualSense touch pad is not a player");
	memset(kb, 0, sizeof(kb));
	set_bits(kb, hid16);
	CHECK(caps_are_pad(kb, ab, 16), "a HID joystick is");

	/* a user mapping wins; forgetting it goes back to the automatic one */
	snprintf(path, sizeof(path), "%s/03000000790000004418000010010000.cfg", dir);
	f = fopen(path, "w");
	if (!f)
		exit(2);
	fputs("03000000790000004418000010010000,Mayflash GC,a:b0,b:b1,start:b9,type:n64,platform:Linux,\n", f);
	fclose(f);
	plug_known(&r, 0x0079, 0x1844, 0x0110, "hid-generic", "Mayflash GC", hid16, six_axes);
	CHECK(r.ext.source == IN_MAP_USER && r.ext.type == IN_PAD_N64, "a user mapping wins over the database");
	b = game_press(&r, 0x121);
	CHECK(b == BTN_MASK(IN_Y), "with its own kind of pad");
	CHECK(input_forget_user_mapping(&r.in, 1) == 0 && access(path, F_OK) != 0, "forgetting it removes the file");
	CHECK(r.ext.source != IN_MAP_USER, "and the mapping is automatic again");
	rmdir(dir);
	rig_close(&r);
}

/* The buttons a hotkey or a menu consumed, on the paths that turn them into
 * axes: the d-pad as the left stick (N64) and the analog triggers. */
static void consumed_analog(void)
{
	struct rig r;

	puts("input: a hotkey's buttons do not move the stick or the triggers");
	rig_open(&r);
	kernel_held = true;
	r.pad.key_map[BTN_SELECT] = IN_SELECT;
	r.pad.key_map[BTN_DPAD_RIGHT] = IN_RIGHT;
	r.in.mode = INPUT_MODE_GAME;
	input_set_dpad_to_analog(&r.in, 0, true);
	key(&r, false, BTN_DPAD_RIGHT, 1);
	CHECK(input_port_analog(&r.in, 0, 0, 0) == 0x7fff, "the d-pad drives the stick");
	key(&r, false, BTN_DPAD_RIGHT, 0);
	key(&r, false, BTN_SELECT, 1);
	key(&r, false, BTN_DPAD_RIGHT, 1);
	CHECK(input_port_analog(&r.in, 0, 0, 0) == 0, "Select+Right (next slot) does not");
	key(&r, false, BTN_DPAD_RIGHT, 0);
	r.in.builtin.trig[0] = 0x7000;        /* an analog L2, pushed */
	r.in.builtin.axis_btns = BTN_MASK(IN_L2);
	CHECK(input_port_analog_button(&r.in, 0, IN_L2) == 0x7000, "an analog trigger");
	r.in.builtin.suppress = BTN_MASK(IN_L2);
	CHECK(input_port_analog_button(&r.in, 0, IN_L2) == 0, "Select+L2 (screenshot) does not reach the core");
	rig_close(&r);
}

/* N64 without a stick: the host turns the d-pad mode on, then the player's own
 * n64.ini is read. */
static void remap_dpad_mode(void)
{
	char dir[] = "/tmp/rsos-input-XXXXXX", file[64];
	struct rig r;

	puts("input: a remap file and the d-pad as the left stick");
	if (!mkdtemp(dir))
		exit(2);
	snprintf(file, sizeof(file), "%s/n64.ini", dir);
	rig_open(&r);
	r.in.cfg.remap_user_dir = dir;
	input_set_dpad_to_analog(&r.in, 0, true);
	file_write_atomic(file, "[remap]\na = b\n", 14);
	CHECK(input_load_remap(&r.in, "n64", "game") && r.in.remap[IN_A] == IN_B, "n64.ini is read");
	CHECK(r.in.dpad_analog[0], "without dpad_to_analog in it, the mode stays on");
	file_write_atomic(file, "[options]\ndpad_to_analog = 0\n", 29);
	input_load_remap(&r.in, "n64", "game");
	CHECK(!r.in.dpad_analog[0], "dpad_to_analog = 0: off");
	unlink(file);
	rmdir(dir);
	rig_close(&r);
}

/* ------------------------------ Bluetooth/USB keyboards and mice (classify) */
static void set_keys(unsigned long *bits, const int *codes, int n)
{
	for (int i = 0; i < n; i++)
		bits[codes[i] / BITS_PER_LONG_] |= 1ul << (codes[i] % BITS_PER_LONG_);
}

static enum dev_kind kind_of(const int *keys, int nk, const int *abs, int na)
{
	unsigned long kb[NBITS(KEY_CNT)] = { 0 }, ab[NBITS(ABS_CNT)] = { 0 };

	set_keys(kb, keys, nk);
	set_keys(ab, abs, na);
	return classify_dev(kb, ab, nk);
}

static void classify(void)
{
	static const int kbd[] = { KEY_ENTER, KEY_A, KEY_ESC, KEY_TAB, KEY_SPACE };
	static const int mouse[] = { BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA };
	static const int trackpad[] = { BTN_LEFT, BTN_TOUCH, BTN_TOOL_FINGER, BTN_TOOL_DOUBLETAP };
	static const int media[] = { KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_MUTE, KEY_PLAYPAUSE };
	static const int pad[] = { BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST };
	static const int cheap[] = { BTN_TRIGGER, BTN_THUMB, BTN_TOP, BTN_PINKIE };
	static const int absxy[] = { ABS_X, ABS_Y };

	puts("input: what a Bluetooth/USB keyboard, mouse or trackpad is");
	CHECK(kind_of(kbd, 5, NULL, 0) == DK_KEYBOARD, "a keyboard is a keyboard");
	CHECK(kind_of(mouse, 5, NULL, 0) == DK_OTHER, "a relative mouse is ignored");
	CHECK(kind_of(trackpad, 4, absxy, 2) == DK_OTHER, "an absolute trackpad is no gamepad");
	CHECK(kind_of(media, 4, NULL, 0) == DK_OTHER, "a keyboard's media-key node is ignored");
	CHECK(kind_of(pad, 4, absxy, 2) == DK_PAD, "a gamepad is a pad");
	CHECK(kind_of(cheap, 4, absxy, 2) == DK_PAD, "a joystick-style pad is a pad");
	CHECK(kind_of(cheap, 4, NULL, 0) == DK_PAD, "joystick buttons alone are a pad");
	{
		static const int hmm[] = { 0x2c0 /* BTN_TRIGGER_HAPPY1 */ };

		CHECK(kind_of(hmm, 1, NULL, 0) == DK_PAD, "a pad with only BTN_TRIGGER_HAPPY keys");
	}
}

/* ------------------------------------- a Bluetooth pad that comes back
 * Pads are named pipes in a folder watched like /dev/input: made and removed
 * for real (inotify), pad_ioctl() answers for the kernel. */
struct vpad {
	char tag;                 /* its letter in players() */
	const char *name;
	uint16_t bus;
	const char *uniq;         /* Bluetooth: the pad's address */
	char node[96];
	ino_t ino;
	int fd;
	bool present;
};

enum { VB, VA, V2, VC, VU, VW, VN };
static struct vpad vp[VN] = {
	[VB] = { 'b', "RetroStone2 buttons", BUS_HOST, "" },
	/* two pads of the same model */
	[VA] = { 'A', "8BitDo SN30", BUS_BLUETOOTH, "e4:17:d8:00:00:01" },
	[V2] = { 'B', "8BitDo SN30", BUS_BLUETOOTH, "E4:17:D8:00:00:02" },
	[VC] = { 'C', "Other pad", BUS_BLUETOOTH, "e4:17:d8:00:00:03" },
	/* two USB pads of one model, with the same serial number */
	[VU] = { 'U', "USB pad", BUS_USB, "123456" },
	[VW] = { 'W', "USB pad", BUS_USB, "123456" },
};
static char vdir[64];
static struct input *vin;

static int pad_ioctl(int fd, unsigned long request, void *arg)
{
	static const int keys[] = { BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_SELECT, BTN_START };
	unsigned nr = _IOC_NR(request), size = _IOC_SIZE(request);
	struct stat st;
	struct vpad *v = NULL;

	if (fstat(fd, &st) < 0 || !S_ISFIFO(st.st_mode))
		return -2;
	for (int i = 0; i < VN; i++)
		if (vp[i].ino && vp[i].ino == st.st_ino)
			v = &vp[i];
	if (!v)
		return -2;
	if (request == EVIOCGID) {
		*(struct input_id *)arg = (struct input_id){ v->bus, 0x2dc8, v->name[0], 1 };
	} else if (nr == _IOC_NR(EVIOCGNAME(0)) || nr == _IOC_NR(EVIOCGUNIQ(0))) {
		snprintf(arg, size, "%s", nr == _IOC_NR(EVIOCGNAME(0)) ? v->name : v->uniq);
	} else if (nr == _IOC_NR(EVIOCGBIT(0, 0))) {
		*(unsigned long *)arg = 1ul << EV_KEY;
	} else if (nr == _IOC_NR(EVIOCGBIT(EV_KEY, 0))) {
		for (size_t i = 0; i < ARRAY_SIZE(keys); i++)
			((unsigned long *)arg)[keys[i] / BITS_PER_LONG_] |= 1ul << (keys[i] % BITS_PER_LONG_);
	} else {
		errno = ENOTTY;
		return -1;
	}
	return 0;
}

/* The pad appears as the node eventN, or goes away; not polled yet. */
static void plug(int i, int n)
{
	struct stat st;

	snprintf(vp[i].node, sizeof(vp[i].node), "%s/event%d", vdir, n);
	if (mkfifo(vp[i].node, 0600) < 0 || (vp[i].fd = open(vp[i].node, O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0 ||
	    fstat(vp[i].fd, &st) < 0)
		exit(2);
	vp[i].ino = st.st_ino;
	vp[i].present = true;
}

static void unplug(int i)
{
	unlink(vp[i].node);
	close(vp[i].fd);
	vp[i].ino = 0;
	vp[i].present = false;
}

static void on(int i, int n) { plug(i, n); input_poll(vin); }
static void off(int i) { unplug(i); input_poll(vin); }

static void press(int i, int code, int value)
{
	struct input_event ev[2] = {
		{ .type = EV_KEY, .code = (uint16_t)code, .value = value },
		{ .type = EV_SYN, .code = SYN_REPORT },
	};

	if (write(vp[i].fd, ev, sizeof(ev)) != sizeof(ev)) exit(2);
	input_poll(vin);
}

/* The four players, e.g. "ABb-". */
static const char *players(void)
{
	static char s[INPUT_MAX_PORTS + 1];

	for (int p = 0; p < INPUT_MAX_PORTS; p++) {
		int slot = vin->port_dev[p];

		s[p] = slot == -1 ? 'b' : slot < 0 ? '-' : '?';
		for (int i = 0; i < VN && slot >= 0; i++)
			if (vp[i].present && !strcmp(vin->devs[slot]->path, vp[i].node))
				s[p] = vp[i].tag;
	}
	return s;
}

#define PLAYERS(want, label) do { const char *got_ = players(); bool ok_ = !strcmp(got_, want); \
	printf("  %s: %s (%s)\n", ok_ ? "ok" : "FAIL", label, got_); if (!ok_) failures++; } while (0)

static void open_layer(void)
{
	struct input_config cfg;

	input_config_defaults(&cfg);
	cfg.dev_dir = cfg.user_map_dir = cfg.remap_sys_dir = cfg.remap_user_dir = cfg.backlight_dir = vdir;
	cfg.gcdb_path = "/nonexistent";
	vin = input_open(&cfg);
}

/* A game launched by pad `p1` in the menu, with the given pads (in this
 * connection order, from event1) and the built-in buttons. */
static void game(const char *pads, int p1)
{
	char id[112];
	int n = 1;

	if (vin)
		input_close(vin);
	for (int i = 0; i < VN; i++)
		if (vp[i].present)
			unplug(i);
	open_layer();
	on(VB, 0);
	for (; *pads; pads++)
		for (int i = 0; i < VN; i++)
			if (vp[i].tag == *pads)
				on(i, n++);
	press(p1, BTN_SOUTH, 1);
	press(p1, BTN_SOUTH, 0);
	strlcpy_(id, input_last_source_id(vin), sizeof(id));
	input_set_mode(vin, INPUT_MODE_GAME);
	input_set_p1_device(vin, id);
	while (next_hk(vin, IN_HK_EXIT))
		;
}

static void pad_comes_back(void)
{
	bool seen;
	char id[112];

	strcpy(vdir, "/tmp/rsos-pads-XXXXXX");
	if (!mkdtemp(vdir))
		exit(2);
	kernel_held = false;

	puts("input: a Bluetooth pad that comes back has its place again");
	game("AB", VA);
	PLAYERS("ABb-", "at the start");
	off(VA);
	PLAYERS("Bb--", "player 1 gone: the others move up");
	next_hk(vin, IN_HK_EXIT);
	on(VA, 1);
	PLAYERS("ABb-", "back during the game");
	seen = next_hk(vin, IN_HK_PORTS_CHANGED);
	CHECK(seen, "and the host is told");
	press(VA, BTN_SELECT, 1);
	press(VA, BTN_START, 1);
	seen = next_hk(vin, IN_HK_EXIT);
	CHECK(seen, "with the hotkeys");
	off(V2);
	on(V2, 7);
	PLAYERS("ABb-", "player 2 too");

	game("AB", VA);
	off(VA);
	off(V2);
	on(VC, 1);
	PLAYERS("bC--", "another pad is not taken for it");
	off(VC);
	on(V2, 1);                       /* on the node player 1 had */
	PLAYERS("Bb--", "both gone, player 2 back first");
	on(VA, 2);
	PLAYERS("ABb-", "... then player 1");
	off(V2);
	off(VA);
	on(VA, 1);
	on(V2, 2);
	PLAYERS("ABb-", "both gone, player 1 back first");
	off(VA);
	on(VC, 1);
	PLAYERS("BCb-", "a new pad while player 1 is away");
	on(VA, 3);
	PLAYERS("ABCb", "it moves back one place");

	puts("input: ... whatever the others hold");
	game("AB", VA);
	off(VA);
	press(V2, BTN_SELECT, 1);
	press(V2, BTN_EAST, 1);
	next_hk(vin, IN_HK_EXIT);
	on(VA, 1);
	CHECK(!input_port_buttons(vin, 0), "no button of the other pad stays on player 1");
	CHECK(input_port_buttons(vin, 1) == (BTN_MASK(IN_SELECT) | BTN_MASK(IN_A)), "they are player 2's");
	press(V2, BTN_START, 1);
	seen = next_hk(vin, IN_HK_EXIT);
	CHECK(!seen, "who has no hotkeys any more");
	press(V2, BTN_SELECT, 0);
	press(V2, BTN_EAST, 0);
	press(V2, BTN_START, 0);
	CHECK(!input_port_buttons(vin, 0) && !input_port_buttons(vin, 1), "nothing sticks");

	puts("input: ... with somebody on the built-in buttons");
	game("A", VA);
	press(VB, BTN_SOUTH, 1);
	press(VB, BTN_SOUTH, 0);
	on(V2, 2);
	PLAYERS("AbB-", "the built-in buttons are player 2");
	off(VA);
	PLAYERS("bB--", "player 1 gone");
	on(VA, 1);
	PLAYERS("AbB-", "and back");
	game("A", VA);
	off(VA);
	on(VC, 2);
	on(VA, 1);
	PLAYERS("ACb-", "nobody used them: behind the pads");
	game("AB", VB);
	off(VA);
	on(VA, 1);
	PLAYERS("bAB-", "the game was launched with them: they stay player 1");

	puts("input: ... in the in-game menu, after sleep, with a TV");
	game("AB", VA);
	input_set_mode(vin, INPUT_MODE_UI);
	off(VA);
	on(VA, 5);
	PLAYERS("ABb-", "gone and back in the in-game menu");
	off(V2);
	on(V2, 6);
	PLAYERS("ABb-", "player 2 too");
	off(VA);
	input_set_mode(vin, INPUT_MODE_GAME);
	on(VA, 1);
	PLAYERS("ABb-", "gone in the menu, back in the game");
	unplug(VA);                      /* all of it read at the wake */
	unplug(V2);
	plug(V2, 1);
	plug(VA, 2);
	input_poll(vin);
	PLAYERS("ABb-", "gone and back while the console slept");
	off(VA);
	input_set_docked(vin, true);
	on(VA, 9);
	PLAYERS("ABb-", "TV plugged in while it was away");
	input_set_docked(vin, false);
	PLAYERS("ABb-", "TV unplugged");
	game("ABC", VA);
	off(VA);
	off(V2);
	input_set_docked(vin, true);
	input_set_docked(vin, false);
	on(VA, 1);
	on(V2, 2);
	PLAYERS("ABCb", "both gone, a TV plugged in and out");
	off(V2);
	on(V2, 9);
	input_set_docked(vin, true);
	PLAYERS("ABCb", "player 2 back, then a TV");
	game("A", VA);
	input_set_docked(vin, true);
	off(VA);
	press(VB, BTN_NORTH, 1);
	press(VB, BTN_NORTH, 0);
	input_set_mode(vin, INPUT_MODE_UI);
	on(VC, 2);
	PLAYERS("Cb--", "player 1's battery is empty, another pad turned on in the in-game menu");
	input_set_mode(vin, INPUT_MODE_GAME);
	on(VA, 1);
	PLAYERS("ACb-", "... player 1 is back after all");
	game("ABC", VB);
	input_set_p1_policy(vin, INPUT_P1_EXTERNAL);
	PLAYERS("ABCb", "Player 1 = External");
	off(VA);
	on(VA, 8);
	PLAYERS("ABCb", "... it comes back as player 1");
	input_set_p1_policy(vin, INPUT_P1_BUILTIN);
	off(VA);
	on(VA, 1);
	PLAYERS("bABC", "Player 1 = Built-in: as player 2");

	puts("input: ... in the main menu and in the next game");
	game("AB", VA);
	input_set_mode(vin, INPUT_MODE_UI);
	input_set_p1_device(vin, "");
	input_set_p1_policy(vin, INPUT_P1_EXTERNAL);
	off(VA);
	PLAYERS("Bb--", "gone in the menu");
	on(VA, 1);
	PLAYERS("ABb-", "back in the menu");
	press(VA, BTN_SOUTH, 1);
	press(VA, BTN_SOUTH, 0);
	strlcpy_(id, input_last_source_id(vin), sizeof(id));
	input_close(vin);
	vin = NULL;
	unplug(VA);                      /* the nodes change hands before the game starts */
	unplug(V2);
	plug(V2, 1);
	plug(VA, 2);
	open_layer();
	input_set_mode(vin, INPUT_MODE_GAME);
	input_set_p1_device(vin, id);
	PLAYERS("ABb-", "the pad that launched, not its twin on its old node");
	input_close(vin);
	unplug(VA);
	open_layer();
	input_set_mode(vin, INPUT_MODE_GAME);
	input_set_docked(vin, true);
	input_set_p1_device(vin, id);
	PLAYERS("Bb--", "away when the game starts");
	on(VA, 2);
	PLAYERS("ABb-", "player 1 once it is there");
	input_set_docked(vin, false);
	off(VA);
	input_set_docked(vin, false);
	PLAYERS("Bb--", "gone again: the others keep their order too");
	on(VA, 2);
	PLAYERS("ABb-", "... and back");
	CHECK(strstr(id, "|e4:17:d8:00:00:01") && id[input_id_log_len(id)] == '|' &&
	      !strcmp(id + input_id_log_len(id), "|e4:17:d8:00:00:01"), "a log line leaves the address out");
	CHECK(input_id_log_len("builtin") == 7 && input_id_log_len("/dev/input/event5|05") == 20,
	      "... and shows an id without one whole");

	puts("input: a USB pad (its number may be the same on every unit)");
	game("UW", VU);
	PLAYERS("UWb-", "two of one model");
	off(VU);
	on(VU, 1);
	PLAYERS("WUb-", "plugged in again: the next free place, as before");
	for (int i = 0; i < VN; i++)
		if (vp[i].present)
			unplug(i);
	input_close(vin);
	vin = NULL;
	rmdir(vdir);
}

int main(void)
{
	lost_node();
	puts("input: overflow recovery with stale events in the read buffer");
	overflow(false);
	overflow(true);
	held_check();
	menu_to_game();
	stick_detect();
	keyboard_in_game();
	n64_pad();
	known_pads();
	consumed_analog();
	remap_dpad_mode();
	classify();
	pad_comes_back();
	return failures ? 1 : 0;
}
