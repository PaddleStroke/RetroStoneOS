/*
 * test_host_pads.c - the game process and its controllers while the in-game
 * menu or the game switcher is open, or the unit sleeps: what is plugged in or
 * out there reaches the core once the game goes on, and the motors stop. The real host.c,
 * menu.c and switcher.c on a fake display, a fake input layer (host_input.h)
 * and a fake core. No hardware needed.
 */
#include "../src/host/host.c"

static int failures;

#define CHECK(c, label) do { bool ok_ = (c); printf("  %s: %s\n", ok_ ? "ok" : "FAIL", label); \
	if (!ok_) failures++; } while (0)

/* ------------------------------------------------------ the fake display */
static struct display_surface surf;
static const struct display_output_info out_lcd = { .name = "LCD-1", .width = 640, .height = 480 };
static int drawn;            /* pictures the menu presented */

void display_config_defaults(struct display_config *cfg) { memset(cfg, 0, sizeof(*cfg)); }
int display_init(const struct display_config *cfg) { (void)cfg; return -1; }
void display_shutdown(void) { }
int display_get_fd(void) { return -1; }
int display_get_drm_fd(void) { return -1; }
int display_handle_events(void) { return 0; }
const struct display_surface *display_set_game_surface(int w, int h, uint32_t fmt, unsigned flags)
{
	(void)w; (void)h; (void)fmt; (void)flags;
	return &surf;
}
int display_set_scaling(enum display_scale_mode m, double a) { (void)m; (void)a; return 0; }
int display_begin_frame(int t) { (void)t; return -1; }
int display_present_copy(const void *src, int stride) { (void)src; (void)stride; drawn++; return 0; }
int display_present_frame(const void *s, int w, int h, int st) { (void)s; (void)w; (void)h; (void)st; return 0; }
bool display_flip_pending(void) { return false; }
int display_present_fb(const struct display_fb *fb, int t) { (void)fb; (void)t; return 0; }
int display_set_active(bool a) { (void)a; return 0; }
int display_set_panel_picture(const uint32_t *x, int w, int h, uint32_t bg)
{
	(void)x; (void)w; (void)h; (void)bg;
	return 0;
}
int display_set_overlay(const uint32_t *a, int w, int h, enum display_corner c, int m)
{
	(void)a; (void)w; (void)h; (void)c; (void)m;
	return 0;
}
void display_hide_overlay(void) { }
bool display_overlay_visible(void) { return false; }
int display_parse_lcd_refresh(const char *v) { (void)v; return 0; }
const struct display_output_info *display_output(void) { return &out_lcd; }
void display_get_stats(struct display_stats *st) { memset(st, 0, sizeof(*st)); }

/* -------------------------------------------------- the fake input layer */
static struct {
	struct input_port_info port[HOST_MAX_PORTS];
	bool dpad_analog[HOST_MAX_PORTS], stick_dpad[HOST_MAX_PORTS];
	bool rumble;
	enum input_hotkey hk[8];
	int nhk;
	int polls;               /* since the menu opened */
	void (*at_poll)(int n);
	struct input_nav nav[4];
	int nnav;
} I;

int hin_open(bool e, void (*f)(void *), void *u) { (void)e; (void)f; (void)u; return 0; }
void hin_close(void) { }
const char *hin_backend(void) { return "test"; }
int hin_fd(void) { return -1; }
int hin_timeout_ms(void) { return 0; }
void hin_poll(void)
{
	I.polls++;
	if (I.at_poll)
		I.at_poll(I.polls);
}
void hin_set_game_mode(bool g) { (void)g; I.nnav = 0; }
void hin_set_docked(bool d) { (void)d; }
void hin_set_p1_policy(enum input_p1_policy p) { (void)p; }
void hin_set_p1_device(const char *id) { (void)id; }
void hin_set_cz_buttons(bool f) { (void)f; }
bool hin_next_hotkey(enum input_hotkey *hk)
{
	if (!I.nhk)
		return false;
	*hk = I.hk[0];
	memmove(I.hk, I.hk + 1, sizeof(I.hk[0]) * (size_t)--I.nhk);
	return true;
}
bool hin_next_nav(struct input_nav *ev)
{
	if (!I.nnav)
		return false;
	*ev = I.nav[--I.nnav];
	return true;
}
const char *hin_last_pad(void) { return "USB pad"; }
uint16_t hin_buttons(int p) { (void)p; return 0; }
int16_t hin_analog(int p, int s, int a) { (void)p; (void)s; (void)a; return 0; }
int16_t hin_analog_button(int p, int b) { (void)p; (void)b; return 0; }
bool hin_has_analog(int p) { return I.port[p].has_analog; }
void hin_port_info(int p, struct input_port_info *out) { *out = I.port[p]; }
void hin_set_dpad_to_analog(int p, bool on) { I.dpad_analog[p] = on; }
void hin_set_stick_to_dpad(int p, bool on) { I.stick_dpad[p] = on; }
static bool ini_dpad_off;
const char *hin_load_remap(const char *s, const char *g)
{
	(void)g;
	if (strcmp(s, "n64"))
		return NULL;
	/* a player's own n64.ini with dpad_to_analog = 0 (test_input.c: what
	 * the real one does with and without that line) */
	if (ini_dpad_off)
		memset(I.dpad_analog, 0, sizeof(I.dpad_analog));
	return "n64.ini";
}
bool hin_rumble(int p, int e, uint16_t s) { (void)p; (void)e; (void)s; return I.rumble; }
void hin_set_rumble(bool on) { I.rumble = on; }

/* --------------------------------------------------------- the fake core */
static unsigned core_dev[HOST_MAX_PORTS];
static void set_port(unsigned p, unsigned dev) { core_dev[p] = dev; }

static void push_hk(enum input_hotkey hk) { I.hk[I.nhk++] = hk; }
static void press(enum input_btn b) { I.nav[I.nnav++] = (struct input_nav){ b, IN_NAV_PRESS, -1 }; }

static void pad_on(int p, bool stick)
{
	I.port[p] = (struct input_port_info){ .connected = true, .device = p, .has_analog = stick };
	snprintf(I.port[p].name, sizeof(I.port[p].name), "pad %d", p + 1);
}

static void start(const char *system)
{
	memset(&I, 0, sizeof(I));
	I.rumble = true;
	memset(core_dev, 0xff, sizeof(core_dev));
	hstrlcpy(H.system, system, sizeof(H.system));
	H.core.set_controller_port_device = set_port;
	H.display_ok = true;
	H.game_loaded = true;
	H.rumble = true;
	H.quit = H.paused_disconnect = false;
	H.cfg.status_fd = -1;
	for (int p = 0; p < HOST_MAX_PORTS; p++) {
		H.nctrl[p] = 1;
		H.ctrl[p][0].id = RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_ANALOG, 1);
		hstrlcpy(H.ctrl[p][0].desc, "DualShock", sizeof(H.ctrl[p][0].desc));
	}
	pad_on(0, false);        /* the built-in buttons */
	start_ports();
}

static bool rumble_in_menu;

/* A pad with sticks is plugged in while the menu is open; then B. */
static void plug_p2(int n)
{
	if (n == 2) {
		rumble_in_menu = I.rumble;
		pad_on(1, true);
		push_hk(IN_HK_PAD_CONNECTED);
		push_hk(IN_HK_PORTS_CHANGED);
	} else if (n == 4) {
		press(IN_B);
	}
}

/* The only pad goes away while the menu is open; a keyboard closes it. */
static void unplug_p1(int n)
{
	if (n == 2) {
		memset(&I.port[0], 0, sizeof(I.port[0]));
		push_hk(IN_HK_PAD_DISCONNECTED);
		push_hk(IN_HK_PORTS_CHANGED);
	} else if (n == 4) {
		press(IN_B);
	}
}

static void menu_plug(const char *system, enum input_hotkey hk, const char *what)
{
	char l[128];

	start(system);
	I.at_poll = plug_p2;
	push_hk(hk);
	handle_hotkeys();
	I.at_poll = NULL;
	printf("%s, %s: a pad with sticks plugged in\n", system, what);
	CHECK(I.polls >= 4, "the screen opened and closed");
	snprintf(l, sizeof(l), "the core gets an analog pad on port 2 (0x%x)", core_dev[1]);
	CHECK(core_dev[1] == RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_ANALOG, 1), l);
	if (!strcmp(system, "n64"))
		CHECK(!I.dpad_analog[1] && I.dpad_analog[0], "its stick is used, not its d-pad");
	CHECK(!rumble_in_menu, "the motors are off while the screen is open");
	CHECK(I.rumble, "and allowed again in the game");
}

#define ANALOG_SUB(n) RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_ANALOG, n)

/* The controller types the shipped cores list, in their order, and the one a
 * pad with a stick must get. A pad without one is always a RetroPad. */
static const struct {
	const char *core;
	struct { const char *desc; unsigned id; } t[8];
	unsigned want;
} lists[] = {
	{ "gearsystem", { { "Joypad Auto", RETRO_DEVICE_JOYPAD }, { "Joypad Port Empty", RETRO_DEVICE_NONE },
		{ "Master System / Game Gear Pad", RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 0) },
		{ "Sports Pad", ANALOG_SUB(1) } }, RETRO_DEVICE_JOYPAD },
	{ "smsplus", { { "Joypad Auto", RETRO_DEVICE_JOYPAD }, { "Joypad Port Empty", RETRO_DEVICE_NONE },
		{ "MS Joypad 2 Button", RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 0) },
		{ "MS Paddle Control", ANALOG_SUB(0) } }, RETRO_DEVICE_JOYPAD },
	{ "puae2021", { { "Automatic", RETRO_DEVICE_JOYPAD },
		{ "RetroPad", RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 0) }, { "CD32 Pad", ANALOG_SUB(1) },
		{ "Analog Joystick", ANALOG_SUB(2) }, { "Joystick", ANALOG_SUB(0) } }, RETRO_DEVICE_JOYPAD },
	{ "pcsx_rearmed", { { "standard", RETRO_DEVICE_JOYPAD }, { "dualshock", ANALOG_SUB(1) },
		{ "analog", ANALOG_SUB(0) }, { "negcon", ANALOG_SUB(2) } }, ANALOG_SUB(1) },
	{ "fbneo", { { "Classic", RETRO_DEVICE_ANALOG }, { "Modern", ANALOG_SUB(1) },
		{ "6-Button Panel", ANALOG_SUB(0) }, { "Mouse (ball only)", ANALOG_SUB(2) } }, RETRO_DEVICE_ANALOG },
	{ "parallel_n64", { { "Controller", RETRO_DEVICE_JOYPAD }, { "Mouse", RETRO_DEVICE_MOUSE },
		{ "RetroPad", RETRO_DEVICE_JOYPAD }, { "Analog", RETRO_DEVICE_ANALOG } }, RETRO_DEVICE_ANALOG },
	{ "prboom", { { "Doom Gamepad Modern (OG Xbox Doom 3)", ANALOG_SUB(2) },
		{ "Doom Gamepad Classic (PS1)", RETRO_DEVICE_JOYPAD },
		{ "Doom RetroKeyboard/Mouse", RETRO_DEVICE_KEYBOARD } }, ANALOG_SUB(2) },
	{ "a core without a list", { { NULL, 0 } }, RETRO_DEVICE_JOYPAD },
};

/* The stick is no reason to plug a paddle or a Sports Pad in: those ignore
 * the d-pad (issue #60). */
static void port_devices(void)
{
	char l[128];

	puts("the controller type a port gets");
	for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i++) {
		start("mastersystem");
		for (int p = 0; p < HOST_MAX_PORTS; p++) {
			H.nctrl[p] = 0;
			for (int t = 0; t < 8 && lists[i].t[t].desc; t++) {
				H.ctrl[p][t].id = lists[i].t[t].id;
				hstrlcpy(H.ctrl[p][t].desc, lists[i].t[t].desc, sizeof(H.ctrl[p][t].desc));
				H.nctrl[p]++;
			}
		}
		pad_on(0, true);
		pad_on(1, false);
		update_ports(true);
		snprintf(l, sizeof(l), "%s: with a stick 0x%x (want 0x%x)", lists[i].core, core_dev[0], lists[i].want);
		CHECK(core_dev[0] == lists[i].want, l);
		snprintf(l, sizeof(l), "%s: without one 0x%x, a RetroPad", lists[i].core, core_dev[1]);
		CHECK(core_dev[1] == RETRO_DEVICE_JOYPAD, l);
	}
}

int main(void)
{
	char dir[] = "/tmp/rsos-pads-XXXXXX", path[128];
	struct host_switch_entry e[2] = { { .current = true }, { .current = false } };

	if (!mkdtemp(dir))
		return 2;
	saves_init(dir, dir, "game");
	pt_start(&H.pt, hnow_ms());
	menu_plug("n64", IN_HK_MENU, "in-game menu");
	menu_plug("psx", IN_HK_MENU, "in-game menu");
	snprintf(path, sizeof(path), "%s/switcher", dir);
	for (int i = 0; i < 2; i++) {
		hstrlcpy(e[i].name, "Game", sizeof(e[i].name));
		hstrlcpy(e[i].rom, "/r", sizeof(e[i].rom));
	}
	host_switcher_write(path, e, 2);
	H.cfg.switcher_path = path;
	menu_plug("psx", IN_HK_SWITCHER, "game switcher");
	unlink(path);

	puts("n64 with the player's own remap file, no stick");
	start("n64");
	CHECK(I.dpad_analog[0], "the d-pad drives the stick from the start");
	ini_dpad_off = true;
	start("n64");
	CHECK(!I.dpad_analog[0], "unless that file says dpad_to_analog = 0");
	ini_dpad_off = false;

	puts("the only pad unplugged in the in-game menu");
	start("psx");
	I.at_poll = unplug_p1;
	push_hk(IN_HK_MENU);
	handle_hotkeys();
	I.at_poll = NULL;
	CHECK(H.paused_disconnect, "the game waits for it once the menu is closed");
	CHECK(!I.rumble, "no vibration while it waits");
	pad_on(0, false);
	push_hk(IN_HK_PAD_CONNECTED);
	handle_hotkeys();
	CHECK(!H.paused_disconnect && I.rumble, "plugged back: the game goes on");

	puts("the only pad switched itself off while the unit slept");
	start("psx");
	I.at_poll = unplug_p1;
	I.polls = 1;             /* gone at the first poll after the wake */
	H.sleep_sig = 2;
	sleep_until_wake();
	I.at_poll = NULL;
	handle_hotkeys();
	CHECK(H.paused_disconnect, "the game waits for it");
	pad_on(0, false);
	push_hk(IN_HK_PAD_CONNECTED);
	handle_hotkeys();

	puts("vibration switched off in Settings");
	start("psx");
	H.rumble = false;
	hin_set_rumble(false);
	I.at_poll = plug_p2;
	push_hk(IN_HK_MENU);
	handle_hotkeys();
	CHECK(!I.rumble, "stays off after the menu");
	H.rumble = true;

	puts("Stick as D-pad (in-game menu > Controls)");
	start("mastersystem");
	CHECK(!I.stick_dpad[0] && !I.stick_dpad[3], "off at first");
	CHECK(host_menu_script("sel=Controls,a,sel=Stick as D-pad,r") == 0 && H.stick_dpad && I.stick_dpad[0] &&
	      I.stick_dpad[3], "switched on for every player");
	start("mastersystem");
	CHECK(I.stick_dpad[0] && I.stick_dpad[3], "and on from the start when it is set");
	H.stick_dpad = false;
	saves_shutdown();
	rmdir(dir);
	port_devices();
	printf("%s\n", failures ? "FAILED" : "ALL OK");
	return failures ? 1 : 0;
}
