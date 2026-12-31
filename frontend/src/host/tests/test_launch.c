/*
 * test_launch.c - the UI side of the process model: host_launch() runs
 * rsos-run (headless) with the test core and must report a normal exit, a
 * start error with its message, a crash (SIGSEGV) and a hang (watchdog),
 * while the SRAM flushed before the crash stays on disk.
 *
 * usage: rsos-launch-test RSOS_RUN TESTCORE.so WORKDIR
 */
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../host.h"
#include "../host_png.h"
#include "../hutil.h"

static int failures;

#define CHECK(cond, ...)                                                   \
	do {                                                               \
		int ok_ = (cond); /* evaluated once: it launches a game */ \
		printf(ok_ ? "  ok    " : "  FAIL  ");                     \
		if (!ok_)                                                  \
			failures++;                                        \
		printf(__VA_ARGS__);                                       \
		printf("\n");                                              \
	} while (0)

/* host_launch_opts.idle: once the game process has become the benchmark
 * driver, the power module's sleep then wake signals (a power-key tap during
 * a benchmark). Review F-M12: their default action killed the driver. */
static int g_bench_sleeps;

/* The game process has become the benchmark driver. */
static bool child_is_driver(pid_t c)
{
	char p[64], cmd[4096];
	FILE *f;
	size_t n;

	snprintf(p, sizeof(p), "/proc/%d/cmdline", (int)c);
	f = fopen(p, "rb");
	if (!f)
		return false;
	n = fread(cmd, 1, sizeof(cmd) - 1, f);
	fclose(f);
	cmd[n] = 0;
	for (size_t i = 0; i < n; i += strlen(cmd + i) + 1)
		if (!strcmp(cmd + i, "--bench-driver"))
			return true;
	return false;
}

/* Also the idle power-off notice and its cancel (review B1-3: no handler,
 * their default action killed every unattended benchmark). */
static bool sleep_wake_driver(void *user)
{
	static int phase;
	pid_t c = host_child_pid();

	(void)user;
	if (c <= 0)
		return false;
	if (phase == 0) {
		if (child_is_driver(c)) {
			kill(c, SIGRTMIN + 3);           /* RSOS_SIG_IDLE_WARN */
			kill(c, SIGRTMIN + 1);           /* RSOS_SIG_SLEEP */
			phase = 1;
		}
	} else if (phase++ == 3) {
		kill(c, SIGRTMIN + 2);                   /* RSOS_SIG_WAKE */
		kill(c, SIGRTMIN + 4);                   /* RSOS_SIG_IDLE_CANCEL */
		g_bench_sleeps++;
	}
	return false;
}

/* A power-off (RSOS_SIG_POWEROFF) about 300 ms into the benchmark. */
static bool poweroff_driver(void *user)
{
	static int phase;
	pid_t c = host_child_pid();

	(void)user;
	if (c <= 0)
		return false;
	if (phase == 0 && child_is_driver(c))
		phase = 1;
	else if (phase > 0 && phase++ == 3)
		kill(c, SIGUSR2);
	return false;
}

/* host_launch_opts.idle (every ~100 ms): the power module's power-off signal
 * to the game after about 300 ms. */
static bool poweroff_after_300ms(void *user)
{
	static int calls;
	pid_t c = host_child_pid();

	(void)user;
	if (++calls % 3 == 0 && c > 0)
		kill(c, SIGUSR2);   /* RSOS_SIG_POWEROFF */
	return false;
}

/* ------------------------------------------------------------ batch 2 */
static char g_status[8192];

/* host_launch_opts.on_status: every line, as it arrives */
static void collect_status(const char *kind, const char *arg, void *user)
{
	size_t l = strlen(g_status);

	(void)user;
	if (l < sizeof(g_status))
		snprintf(g_status + l, sizeof(g_status) - l, "%s %s\n", kind, arg);
}

/* base args + more (NULL-terminated) into out */
static const char *const *more_args(const char *const *base, const char **out, int max, ...)
{
	va_list ap;
	const char *s;
	int n = 0;

	while (base[n] && n < max - 1) {
		out[n] = base[n];
		n++;
	}
	va_start(ap, max);
	while ((s = va_arg(ap, const char *)) && n < max - 1)
		out[n++] = s;
	va_end(ap);
	out[n] = NULL;
	return out;
}

static int count_lines(const char *txt, const char *prefix)
{
	int n = 0;

	for (const char *p = txt; p && (p = strstr(p, prefix)); p++)
		if (p == txt || p[-1] == '\n')
			n++;
	return n;
}

static void test_batch2(char **argv, const char *const *args, struct host_launch_opts *o)
{
	char sw[600], rom[600], other[600], st[600], shots[700], log[600], *txt = NULL;
	const char *a2[64];
	struct host_launch_result r;
	struct host_switch_entry e[2], back[HOST_SWITCHER_MAX];

	snprintf(sw, sizeof(sw), "%s/switcher.tsv", argv[3]);
	snprintf(rom, sizeof(rom), "%s/roms/test/game.bin", argv[3]);
	snprintf(other, sizeof(other), "%s/roms/test/other.bin", argv[3]);
	snprintf(st, sizeof(st), "%s/states/test/game.state.auto", argv[3]);
	snprintf(shots, sizeof(shots), "%s/screenshots", argv[3]);
	snprintf(log, sizeof(log), "%s/game.log", argv[3]);
	hwrite_atomic(other, "y", 1, false);

	printf("game switcher: the file, \"switch <n>\", exit 6, the game saved\n");
	memset(e, 0, sizeof(e));
	snprintf(e[0].name, sizeof(e[0].name), "Game");
	snprintf(e[0].system, sizeof(e[0].system), "test");
	snprintf(e[0].rom, sizeof(e[0].rom), "%s", rom);
	snprintf(e[0].core, sizeof(e[0].core), "rsos-testcore");
	e[0].current = true;
	snprintf(e[1].name, sizeof(e[1].name), "Other\tgame");     /* a tab cannot break the file */
	snprintf(e[1].system, sizeof(e[1].system), "test");
	snprintf(e[1].rom, sizeof(e[1].rom), "%s", other);
	snprintf(e[1].thumb, sizeof(e[1].thumb), "%s/states/test/other.state.auto.png", argv[3]);
	CHECK(host_switcher_write(sw, e, 2) == 0 && host_switcher_read(sw, back, HOST_SWITCHER_MAX) == 2 &&
	      back[0].current && !back[1].current && !strcmp(back[1].rom, other) &&
	      !strcmp(back[1].name, "Other game") && !strcmp(back[1].thumb, e[1].thumb),
	      "switcher file round trip (\"%s\")", back[1].name);
	remove(st);
	o->extra_args = more_args(args, a2, 64, "--switcher", sw, "--switcher-pick", "1", "--no-autosave", NULL);
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_SWITCH && r.switch_to == 1 &&
	      r.auto_state_saved && hfile_exists(st),
	      "entry 1 picked: exit %d, switch_to %d, auto state saved %d (auto-save on exit is off)", r.exit_code,
	      r.switch_to, r.auto_state_saved);
	o->extra_args = more_args(args, a2, 64, "--switcher", sw, "--switcher-shot", shots, "--frames", "20",
				  "--fonts", "third_party/fonts", NULL);
	/* (the picture itself: rsos-run --switcher-shot, docs/ui-previews) */
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK && hfile_size(shots) > 1000,
	      "the switcher drawn (--switcher-shot, %lld bytes)", hfile_size(shots));
	remove(shots);

	printf("play time: \"playtime\" lines while the game runs and at exit\n");
	g_status[0] = 0;
	setenv("RSOS_TESTCORE", "slow", 1);          /* ~20 ms a frame: 150 frames = 3 s */
	o->on_status = collect_status;
	o->extra_args = more_args(args, a2, 64, "--frames", "150", "--playtime-report", "1", NULL);
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK && r.playtime_s >= 2 &&
	      r.playtime_s <= 5 && count_lines(g_status, "playtime ") >= 2,
	      "%lld s played, %d \"playtime\" lines seen as they came", r.playtime_s,
	      count_lines(g_status, "playtime "));
	unsetenv("RSOS_TESTCORE");

	printf("per-game settings from the in-game menu (\"setting\" lines)\n");
	g_status[0] = 0;
	o->extra_args = more_args(args, a2, 64, "--menu-script", "sel=Scaling,r,sel=CPU profile,r", "--frames", "40",
				  NULL);
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && strstr(g_status, "setting scale integer\n") &&
	      strstr(g_status, "setting cpu performance\n"),
	      "Scaling -> Integer, CPU profile -> Performance reported for this game");
	o->extra_args = more_args(args, a2, 64, "--scale", "stretch", "--cpu-profile", "powersave", "--frames", "5",
				  NULL);
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && (txt = hread_file(log, NULL)) &&
	      strstr(txt, "scaling: stretch (--scale), cpu profile: powersave"),
	      "the game's own scaling and CPU profile at start");
	free(txt);
	txt = NULL;
	o->on_status = NULL;

	printf("fast-forward (Select+R2): x3, then the normal speed at once (clock pacing)\n");
	o->extra_args = more_args(args, a2, 64, "--timer-pacing", "--ff-speed", "3", "--hotkey-script",
				  "60:ff,120:ff,180:mark", "--frames", "190", NULL);
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK, "run with the hotkeys");
	txt = hread_file(log, NULL);
	{
		const char *p = txt ? strstr(txt, "fast-forward off at frame 120:") : NULL;
		const char *q = txt ? strstr(txt, "mark: frame 180") : NULL;
		double runs = 0, x = 0;
		long long ms = 0, after = 0;

		if (p)
			sscanf(p, "fast-forward off at frame 120: %lf runs in %lld ms (x%lf)", &runs, &ms, &x);
		if (q && (q = strstr(q, "(")))
			sscanf(q, "(%lld ms after", &after);
		CHECK(p && runs == 180 && x > 2.5 && x < 3.3,
		      "60 frames shown at x3: %.0f runs in %lld ms, x%.2f", runs, ms, x);
		CHECK(q && after > 900 && after < 1300,
		      "then 60 frames at the normal speed: %lld ms (no catch-up burst, no stall)", after);
	}
	free(txt);
	txt = NULL;

	printf("screenshot (Select+L2): a PNG of the game picture, 2x for a small one\n");
	o->extra_args = more_args(args, a2, 64, "--screenshots", shots, "--hotkey-script", "20:shot,21:shot",
				  "--frames", "30", NULL);
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK, "run with Select+L2 twice");
	{
		char dir[800], path[1100] = "";
		DIR *d;
		struct dirent *de;
		int n = 0, w = 0, h = 0, colors = 0;
		uint8_t *px = NULL;

		snprintf(dir, sizeof(dir), "%s/test", shots);
		d = opendir(dir);
		while (d && (de = readdir(d)))
			if (!strncmp(de->d_name, "game-", 5) && strstr(de->d_name, ".png")) {
				n++;
				snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
			}
		if (d)
			closedir(d);
		if (path[0])
			px = host_png_read_rgb(path, &w, &h);
		for (int i = 1; px && i < w * h; i++)
			colors += memcmp(px, px + 3 * i, 3) != 0;
		CHECK(n == 2 && px && w == 320 && h == 240 && colors > 1000,
		      "%d files in %s (the second one -2), %s decodes: %dx%d (the core's 160x120, 2x)", n, dir,
		      hpath_base(path), w, h);
		host_png_free(px);
	}
	o->extra_args = args;
}

/* ------------------------------------------ battery saves and resume (B1) */

/* path holds n bytes, all equal to c */
static bool file_is(const char *path, char c, size_t n)
{
	size_t size = 0;
	char *d = hread_file(path, &size);
	bool ok = d && size == n;

	for (size_t i = 0; ok && i < n; i++)
		ok = d[i] == c;
	free(d);
	return ok;
}

static void put_save(const char *path, char c)
{
	char buf[1024];

	memset(buf, c, sizeof(buf));
	hwrite_atomic(path, buf, sizeof(buf), false);
}

static bool log_has(const char *log, const char *what)
{
	char *txt = hread_file(log, NULL);
	bool ok = txt && strstr(txt, what);

	free(txt);
	return ok;
}

/*
 * Review B1-1: resuming from an auto state older than the .srm (a "Start
 * fresh" session saved in the game, a crash, auto-save on exit off) turned
 * the card's newer save back into the state's copy. Review B1-4: a save
 * memory the core exposes only after its first frame was written (fresh
 * memory) over a .srm never loaded. Review B1-2: "nostate".
 */
static void test_saves_resume(char **argv, const char *const *args, struct host_launch_opts *o)
{
	char srm[600], bak[620], st[600], ref[620], set_on[600], log[600], rom[600];
	const char *a2[64];
	struct host_launch_result r;
	int k;

	snprintf(rom, sizeof(rom), "%s/roms/test/game.bin", argv[3]);
	snprintf(srm, sizeof(srm), "%s/saves/test/game.srm", argv[3]);
	snprintf(bak, sizeof(bak), "%s.bak", srm);
	snprintf(st, sizeof(st), "%s/states/test/game.state.auto", argv[3]);
	snprintf(ref, sizeof(ref), "%s.sram", st);
	snprintf(set_on, sizeof(set_on), "%s/settings-b1.ini", argv[3]);
	snprintf(log, sizeof(log), "%s/game.log", argv[3]);
	hwrite_atomic(set_on, "autosave_exit = 1\n", 18, false);
	for (k = 0; args[k] && k < 60; k++)
		a2[k] = !strcmp(args[k], "/dev/null") ? set_on : !strcmp(args[k], "3000") ? "30" : args[k];
	a2[k] = NULL;
	o->extra_args = a2;

	printf("resume and battery saves: a newer .srm is never lost to an older auto state\n");
	setenv("RSOS_TESTCORE_SRAM", "state", 1);   /* the state carries its copy of the SRAM */
	remove(st);
	remove(ref);
	remove(bak);
	put_save(srm, 'A');
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK && r.auto_state_saved &&
	      hfile_exists(ref) && file_is(srm, 'A', 1024),
	      "session 1: auto state with the save 'A' in it, and its saves reference");
	/* "Start fresh" then an in-game save: the card's .srm is newer */
	put_save(srm, 'B');
	o->resume = true;
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK && file_is(srm, 'B', 1024) &&
	      file_is(bak, 'B', 1024) && log_has(log, "is newer than the auto state"),
	      "resume from the older state: the newer .srm stays (given back to the core, kept as .bak)");
	remove(bak);
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK && file_is(srm, 'B', 1024) &&
	      !log_has(log, "is newer than the auto state") && !hfile_exists(bak),
	      "resume again, nothing changed since the state: no backup, no re-apply");
	/* a state without its reference (older version, copied from a backup):
	 * the dates decide */
	remove(ref);
	{
		struct timespec ts[2] = { { time(NULL) - 100, 0 }, { time(NULL) - 100, 0 } };

		utimensat(AT_FDCWD, st, ts, 0);
	}
	put_save(srm, 'C');
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK && file_is(srm, 'C', 1024) &&
	      file_is(bak, 'C', 1024),
	      "no reference, the .srm newer than the state: the .srm stays (and its .bak)");
	o->resume = false;
	remove(bak);

	printf("a save memory the core exposes after its first frame\n");
	setenv("RSOS_TESTCORE_SRAM", "late", 1);
	put_save(srm, 'L');
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK && file_is(srm, 'L', 1024) &&
	      log_has(log, "when the core exposed the memory"),
	      "loaded when it appears (frame 5), the .srm never overwritten with fresh memory");
	unsetenv("RSOS_TESTCORE_SRAM");

	/* a save of another core or device, larger than this core's memory: only
	 * its start is loaded, and the first write cut the file on the card */
	printf("a save file larger than the core's memory\n");
	{
		char big[4096];

		memset(big, 'G', sizeof(big));
		hwrite_atomic(srm, big, sizeof(big), false);
		remove(bak);
		CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK &&
		      hfile_size(srm) == 1024 && file_is(bak, 'G', sizeof(big)),
		      "the whole file is kept as .bak before the first write (srm %lld, bak %lld bytes)",
		      hfile_size(srm), hfile_size(bak));
		CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK &&
		      file_is(bak, 'G', sizeof(big)),
		      "the next session leaves that .bak alone");
		remove(bak);
	}

	printf("\"nostate\": a core without save states is reported\n");
	g_status[0] = 0;
	o->on_status = collect_status;
	setenv("RSOS_TESTCORE", "nosavestates", 1);
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK &&
	      count_lines(g_status, "nostate ") == 1 && !r.auto_state_saved,
	      "\"nostate\" once, no auto state");
	unsetenv("RSOS_TESTCORE");
	g_status[0] = 0;
	CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK &&
	      count_lines(g_status, "nostate ") == 0,
	      "a core with save states: no \"nostate\"");
	o->on_status = NULL;
	remove(srm);
	remove(st);
	remove(ref);
	o->extra_args = args;
}

/* Review B1-6: a crafted thumbnail (stb's default limit is 2^24 pixels a
 * side) is refused before decoding. */
static void test_png_caps(const char *dir)
{
	char p[600];
	int w = 0, h = 0;
	uint8_t *rgb = calloc(5000 * 3, 1), *px = NULL;
	size_t size;
	void *png;

	printf("PNG thumbnails: size limits\n");
	snprintf(p, sizeof(p), "%s/wide.png", dir);
	png = rgb ? host_png_encode(rgb, 4096, 1, &size) : NULL;
	CHECK(png && hwrite_atomic(p, png, size, false) == 0 && (px = host_png_read_rgb(p, &w, &h)) && w == 4096,
	      "4096x1 decodes");
	host_png_free(px);
	free(png);
	png = rgb ? host_png_encode(rgb, 5000, 1, &size) : NULL;
	CHECK(png && hwrite_atomic(p, png, size, false) == 0 && !host_png_read_rgb(p, &w, &h),
	      "5000x1 is refused (over %d pixels a side)", HOST_PNG_MAX_DIM);
	free(png);
	free(rgb);
	{
		size_t n = HOST_PNG_MAX_FILE + 1;
		char *big = calloc(n, 1);

		if (big)
			memcpy(big, "\x89PNG\r\n\x1a\n", 8);
		CHECK(big && hwrite_atomic(p, big, n, false) == 0 && !host_png_read_rgb(p, &w, &h),
		      "a file over %d bytes is not even read", HOST_PNG_MAX_FILE);
		free(big);
	}
	remove(p);
}

/* Issue #21: a core that asks for SET_ROTATION and sends the frame lying on
 * its side (FBNeo's vertical games): what the player sees is upright. The
 * test core's frame is 160x120, red top left, green top right. */
static void test_rotation(char **argv, const char *const *args, struct host_launch_opts *o, const char *rom)
{
	static const struct { const char *mode; int w, h, red_x, red_y, green_x, green_y; } t[] = {
		{ "rot0", 160, 120, 0, 0, 159, 0 }, { "rot1", 120, 160, 0, 159, 0, 0 },
		{ "rot2", 160, 120, 159, 119, 0, 119 }, { "rot3", 120, 160, 119, 0, 119, 159 },
	};
	struct host_launch_result r;
	const char *a2[64];
	char png[600];

	printf("SET_ROTATION: the host turns the frame\n");
	snprintf(png, sizeof(png), "%s/rotation.png", argv[3]);
	o->extra_args = more_args(args, a2, 64, "--frames", "5", "--dump", png, NULL);
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		int w = 0, h = 0;
		uint8_t *px = NULL;
		bool red, green;

		remove(png);
		setenv("RSOS_TESTCORE", t[i].mode, 1);
		CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK &&
		      (px = host_png_read_rgb(png, &w, &h)) && w == t[i].w && h == t[i].h,
		      "%s: the frame is %dx%d", t[i].mode, w, h);
#define RGB_AT(x, y) (px + ((size_t)(y) * (size_t)w + (size_t)(x)) * 3)
		red = px && w == t[i].w && h == t[i].h && RGB_AT(t[i].red_x, t[i].red_y)[0] > 200 &&
		      RGB_AT(t[i].red_x, t[i].red_y)[1] < 50;
		green = px && w == t[i].w && h == t[i].h && RGB_AT(t[i].green_x, t[i].green_y)[1] > 200 &&
			RGB_AT(t[i].green_x, t[i].green_y)[0] < 50;
#undef RGB_AT
		CHECK(strcmp(t[i].mode, "rot0") ? red && green : !red && !green, "%s: the corners are where they belong",
		      t[i].mode);
		host_png_free(px);
	}
	unsetenv("RSOS_TESTCORE");
	remove(png);
	o->extra_args = args;
}

/*
 * The RetroStone VC games have save states (the SDK serializes the whole
 * console): with no content they must work like any other game. No
 * "nostate" (the idle power-off is not held), the auto state's thumbnail and
 * saves reference (B1), the in-game menu's slots with their thumbnails, and
 * the game switcher, all named after the menu entry in the system's folders.
 */
static void test_no_content_states(char **argv, const char *const *args, struct host_launch_opts *o,
				   const char *entry, const char *srm, const char *st)
{
	char png[800], ref[800], slot[800], slot_png[800], sw[600], other[600], log[600], *txt = NULL;
	const char *a2[64];
	struct host_launch_result r;
	struct host_switch_entry e[2];

	snprintf(png, sizeof(png), "%s.png", st);
	snprintf(ref, sizeof(ref), "%s.sram", st);
	snprintf(slot, sizeof(slot), "%s/states/retrostone/Test Game.state1", argv[3]);
	snprintf(slot_png, sizeof(slot_png), "%s.png", slot);
	snprintf(sw, sizeof(sw), "%s/switcher-vc.tsv", argv[3]);
	snprintf(other, sizeof(other), "%s/roms/test/other.bin", argv[3]);
	snprintf(log, sizeof(log), "%s/game.log", argv[3]);
	hwrite_atomic(other, "y", 1, false);

	printf("a game built into its core, with save states: as any game\n");
	remove(st);
	remove(png);
	remove(ref);
	g_status[0] = 0;
	o->on_status = collect_status;
	o->extra_args = args;
	CHECK(host_launch(argv[2], entry, "retrostone", o, &r) == 0 && r.status == HOST_EXIT_OK &&
	      count_lines(g_status, "nostate ") == 0 && r.auto_state_saved,
	      "no \"nostate\" status line (the idle power-off is not held), the auto state written");
	o->on_status = NULL;
	CHECK(hfile_size(png) > 100 && (txt = hread_file(ref, NULL)) && strstr(txt, "\nsrm ") &&
	      !strstr(txt, "srm none"),
	      "its thumbnail and its saves reference (Test Game.state.auto.png, .sram with the .srm's hash)");
	free(txt);
	txt = NULL;

	remove(slot);
	remove(slot_png);
	o->extra_args = more_args(args, a2, 64, "--menu-script", "sel=Save state,r,a", "--frames", "40", NULL);
	CHECK(host_launch(argv[2], entry, "retrostone", o, &r) == 0 && r.status == HOST_EXIT_OK &&
	      hfile_size(slot) > 0 && hfile_size(slot_png) > 100,
	      "in-game menu > Save state, slot 1: states/retrostone/Test Game.state1 and its thumbnail");
	o->extra_args = more_args(args, a2, 64, "--menu-script", "sel=Load state,r,a", "--frames", "40", NULL);
	CHECK(host_launch(argv[2], entry, "retrostone", o, &r) == 0 && r.status == HOST_EXIT_OK &&
	      (txt = hread_file(log, NULL)) && strstr(txt, "retrostone/Test Game.state1 (") &&
	      strstr(strstr(txt, "retrostone/Test Game.state1 ("), "): ok") && strstr(txt, "testcore: content none"),
	      "in-game menu > Load state, slot 1: loaded, still without content");
	free(txt);
	txt = NULL;
	CHECK(hfile_size(srm) == 1024, "the .srm is still there (%lld bytes)", hfile_size(srm));

	printf("the game switcher leaves a game built into its core: saved, resumed there later\n");
	memset(e, 0, sizeof(e));
	snprintf(e[0].name, sizeof(e[0].name), "Test Game");
	snprintf(e[0].system, sizeof(e[0].system), "retrostone");
	snprintf(e[0].rom, sizeof(e[0].rom), "%s", entry);
	snprintf(e[0].core, sizeof(e[0].core), "vctest");
	e[0].current = true;
	snprintf(e[1].name, sizeof(e[1].name), "Other");
	snprintf(e[1].system, sizeof(e[1].system), "test");
	snprintf(e[1].rom, sizeof(e[1].rom), "%s", other);
	host_switcher_write(sw, e, 2);
	remove(st);
	remove(png);
	o->extra_args = more_args(args, a2, 64, "--switcher", sw, "--switcher-pick", "1", "--no-autosave", NULL);
	CHECK(host_launch(argv[2], entry, "retrostone", o, &r) == 0 && r.status == HOST_EXIT_SWITCH &&
	      r.switch_to == 1 && r.auto_state_saved && hfile_exists(st) && hfile_size(png) > 100,
	      "entry 1 picked: exit %d, the auto state and its thumbnail written (auto-save on exit off)",
	      r.exit_code);
	o->extra_args = args;
	remove(slot);
	remove(slot_png);
	remove(sw);
	remove(ref);
	remove(png);
}

/*
 * A game built into its core (the RetroStone VC games, docs/vc-games.md):
 * the core .ini says no_content = true, the menu launches a stub entry
 * file. The core must get retro_load_game(NULL), and the SRAM, the auto
 * state and the resume must be named after the entry, in the system's
 * folders (saves/retrostone/<entry name>.srm).
 */
static void test_no_content(char **argv, const char *const *args, struct host_launch_opts *o)
{
	static const char ini[] = "[core]\nsystems = retrostone\nextensions = vctest\nno_content = true\n";
	static const char stub[] = "RetroStone VC menu entry (never read)\n";
	char info_ini[600], dir[600], entry[700], srm[600], st[700], states[600], log[600];
	char *txt = NULL;
	struct host_launch_result r;

	printf("a game built into its core (no_content): no content, saves named after the menu entry\n");
	snprintf(info_ini, sizeof(info_ini), "%s/cores/rsos-testcore.ini", argv[3]);
	snprintf(dir, sizeof(dir), "%s/games/retrostone", argv[3]);
	snprintf(entry, sizeof(entry), "%s/Test Game.vctest", dir);
	snprintf(srm, sizeof(srm), "%s/saves/retrostone/Test Game.srm", argv[3]);
	snprintf(states, sizeof(states), "%s/states", argv[3]);
	snprintf(st, sizeof(st), "%s/retrostone/Test Game.state.auto", states);
	snprintf(log, sizeof(log), "%s/game.log", argv[3]);
	hmkdir_p(dir, 0755);
	hwrite_atomic(entry, stub, sizeof(stub) - 1, false);
	hwrite_atomic(info_ini, ini, sizeof(ini) - 1, false);
	remove(srm);
	remove(st);
	o->extra_args = args;
	CHECK(host_launch(argv[2], entry, "retrostone", o, &r) == 0 && r.status == HOST_EXIT_OK && !r.crashed &&
	      (txt = hread_file(log, NULL)) && strstr(txt, "testcore: content none") &&
	      strstr(txt, "Test Game.vctest is a menu entry"),
	      "the core gets retro_load_game(NULL) (status %d)", r.status);
	free(txt);
	txt = NULL;
	CHECK(hfile_size(srm) == 1024, "SRAM in saves/retrostone/Test Game.srm (%lld bytes)", hfile_size(srm));
	/* (the menu looks for the same name: host_auto_state_path() takes the
	 * entry's stem, check-frontend step 8) */
	CHECK(r.auto_state_saved && hfile_exists(st), "auto state states/retrostone/Test Game.state.auto");
	o->resume = true;
	CHECK(host_launch(argv[2], entry, "retrostone", o, &r) == 0 && r.status == HOST_EXIT_OK &&
	      (txt = hread_file(log, NULL)) && strstr(txt, "testcore: content none") &&
	      strstr(txt, "Test Game.state.auto") && strstr(txt, "): ok"),
	      "resume: the game starts from its auto state, still without content");
	free(txt);
	txt = NULL;
	o->resume = false;
	test_no_content_states(argv, args, o, entry, srm, st);
	/* without the key, the same file is ordinary content */
	remove(info_ini);
	CHECK(host_launch(argv[2], entry, "retrostone", o, &r) == 0 && r.status == HOST_EXIT_OK &&
	      (txt = hread_file(log, NULL)) && strstr(txt, "testcore: content ") &&
	      !strstr(txt, "testcore: content none"),
	      "without no_content the entry is passed as content (the key is what makes the difference)");
	free(txt);
	remove(srm);
	remove(st);
}

/*
 * The user's language reaches the core (RetroStone VC games translate their
 * texts): GET_LANGUAGE gives the libretro enum (no Danish there: English),
 * the `rsos_language` variable the RetroStoneOS code for all 22 languages,
 * from settings.ini even without the menu's catalog.
 */
static void test_language(char **argv, const char *const *args, struct host_launch_opts *o, const char *rom)
{
	static const struct { const char *setting, *expect; } cases[] = {
		{ "", "testcore: language 0 rsos_language=en" },
		{ "language = fr\n", "testcore: language 2 rsos_language=fr" },
		{ "language = da\n", "testcore: language 0 rsos_language=da" },
		{ "language = nb\n", "testcore: language 34 rsos_language=nb" },
		{ "language = pt_BR\n", "testcore: language 7 rsos_language=pt_BR" },
		{ "language = zh_CN\n", "testcore: language 12 rsos_language=zh_CN" },
		{ "language = xx\n", "testcore: language 0 rsos_language=en" },
	};
	char set[600], log[600];
	const char *a2[48];
	struct host_launch_result r;
	int k;

	printf("the user's language for the core (GET_LANGUAGE, rsos_language)\n");
	snprintf(set, sizeof(set), "%s/settings-lang.ini", argv[3]);
	snprintf(log, sizeof(log), "%s/game.log", argv[3]);
	for (k = 0; args[k] && k < 44; k++)
		a2[k] = !strcmp(args[k], "/dev/null") ? set : !strcmp(args[k], "3000") ? "20" : args[k];
	a2[k] = NULL;
	o->extra_args = a2;
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char *txt = NULL;

		hwrite_atomic(set, cases[i].setting, strlen(cases[i].setting), false);
		CHECK(host_launch(argv[2], rom, "test", o, &r) == 0 && r.status == HOST_EXIT_OK &&
		      (txt = hread_file(log, NULL)) && strstr(txt, cases[i].expect),
		      "settings \"%.*s\": the core logs \"%s\"", (int)strcspn(cases[i].setting, "\n"),
		      cases[i].setting, cases[i].expect);
		free(txt);
	}
	o->extra_args = args;
	remove(set);
}

/* What a button is for the menu while a native program runs: a byte when it
 * goes down, one when it goes up. Both in one read = the tap was missed. */
static int g_wake_fd, g_wake_reads, g_wake_idles;

static bool wake_idle(void *user)
{
	char b[16];

	(void)user;
	g_wake_idles++;
	if (read(g_wake_fd, b, sizeof(b)) > 0)
		g_wake_reads++;
	return false;
}

static void test_native_wake(const char *dir, const char *log)
{
	const int taps = 8;
	char script[600];
	int p[2], code = -1, st;
	pid_t pid;

	printf("a native program: a tap of 40 ms wakes the menu\n");
	snprintf(script, sizeof(script), "%s/native.sh", dir);
	hwrite_atomic(script, "sleep 1.4\nexit 3\n", 17, false);
	if (pipe2(p, O_CLOEXEC | O_NONBLOCK) < 0)
		return;
	pid = fork();
	if (pid == 0) {
		usleep(100 * 1000);
		for (int i = 0; i < taps; i++) {
			if (write(p[1], "d", 1) != 1)
				_exit(1);
			usleep(40 * 1000);
			if (write(p[1], "u", 1) != 1)
				_exit(1);
			usleep(90 * 1000);
		}
		_exit(0);
	}
	g_wake_fd = p[0];
	g_wake_reads = g_wake_idles = 0;
	CHECK(host_launch_native(script, dir, NULL, log, wake_idle, NULL, p[0], &code) == 0 && code == 3,
	      "ran to its end: exit %d", code);
	CHECK(g_wake_reads >= 2 * taps - 3, "%d of %d ups and downs seen one by one", g_wake_reads, 2 * taps);
	CHECK(g_wake_idles < 60, "and it sleeps in between: %d rounds in 1.4 s", g_wake_idles);
	waitpid(pid, &st, 0);
	close(p[0]);
	close(p[1]);
}

/* A native game's script: see host_launch_native() */
struct native_run {
	char dir[512], ready[600];
	int signal;           /* sent to the group once <dir>/ready is there (0: none) */
	int kill_after_ms;    /* then idle() asks for SIGKILL after this long (0: never) */
	int64_t sent_at;
};

static int64_t test_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool native_idle(void *user)
{
	struct native_run *n = user;

	if (n->signal && !n->sent_at && access(n->ready, F_OK) == 0) {
		kill(-host_child_pid(), n->signal);
		n->sent_at = test_ms();
	}
	return n->kill_after_ms && n->sent_at && test_ms() - n->sent_at >= n->kill_after_ms;
}

/* Runs the script in a folder of its own; how long it took (ms) */
static int native_run(struct native_run *n, const char *work, const char *name, const char *script, int *code)
{
	char p[600], log[600];
	int64_t t = test_ms();

	snprintf(n->dir, sizeof(n->dir), "%.400s/native-%s", work, name);
	hmkdir_p(n->dir, 0755);
	snprintf(n->ready, sizeof(n->ready), "%s/ready", n->dir);
	snprintf(p, sizeof(p), "%s/game.sh", n->dir);
	snprintf(log, sizeof(log), "%s/log", n->dir);
	hwrite_atomic(p, script, strlen(script), false);
	*code = -2;
	if (host_launch_native(p, n->dir, NULL, log, native_idle, n, -1, code) < 0)
		return -1;
	return (int)(test_ms() - t);
}

static bool native_has(const struct native_run *n, const char *file)
{
	char p[600];

	snprintf(p, sizeof(p), "%s/%s", n->dir, file);
	return access(p, F_OK) == 0;
}

static void test_native(const char *work)
{
	/* the game: saves for a second when it is asked to end */
	static const char game[] =
		"cat > game <<'E'\n"
		"trap 'sleep 1; echo x > saved; exit 0' TERM\n"
		"echo x > ready\nwhile :; do sleep 0.1; done\nE\n";
	char script[600];
	struct native_run a = { .signal = SIGTERM }, b = a, c = { 0 }, d = a, e = a;
	int code, ms;

	printf("native games (host_launch_native): what the script started\n");
	snprintf(script, sizeof(script), "%ssh ./game\ntrue\n", game);
	ms = native_run(&a, work, "noexec", script, &code);
	CHECK(native_has(&a, "saved") && code == 128 + SIGTERM && ms >= 900 && ms < 6000,
	      "a script without exec: its game can save after SIGTERM (%d ms, exit %d)", ms, code);
	snprintf(script, sizeof(script), "%sexec sh ./game\n", game);
	ms = native_run(&b, work, "exec", script, &code);
	CHECK(native_has(&b, "saved") && code == 0 && ms < 6000, "with exec as before (%d ms, exit %d)", ms, code);
	ms = native_run(&c, work, "helper", "sleep 300 &\nexit 0\n", &code);
	CHECK(code == 0 && ms >= 0 && ms < 2000, "a helper left in the background goes at once (%d ms, exit %d)", ms, code);
	d.kill_after_ms = 700;
	ms = native_run(&d, work, "stuck",
			"(trap '' TERM; echo x > ready; while :; do sleep 0.1; done) &\nwait\n", &code);
	CHECK(ms >= 600 && ms < 3000, "a game that does not end: killed when the menu says so (%d ms)", ms);
	ms = native_run(&e, work, "stuck2",
			"(trap '' TERM; echo x > ready; while :; do sleep 0.1; done) &\nwait\n", &code);
	CHECK(ms >= HOST_NATIVE_GRACE_MS && ms < HOST_NATIVE_GRACE_MS + 4000,
	      "or after %d s (%d ms)", HOST_NATIVE_GRACE_MS / 1000, ms);
}

int main(int argc, char **argv)
{
	struct host_launch_opts o;
	struct host_launch_result r;
	char bios[512], saves[512], states[512], opts[512], ship[512], info[512], tmp[512], log[512];
	char rom[512], srm[512];
	const char *args[32];
	int n = 0;

	if (argc < 4) {
		fprintf(stderr, "usage: %s RSOS_RUN TESTCORE.so WORKDIR\n", argv[0]);
		return 2;
	}
	hlog_set_level(getenv("RSOS_TEST_VERBOSE") ? HLOG_INFO : HLOG_WARN);
	snprintf(bios, sizeof(bios), "%s/bios", argv[3]);
	snprintf(saves, sizeof(saves), "%s/saves", argv[3]);
	snprintf(states, sizeof(states), "%s/states", argv[3]);
	snprintf(opts, sizeof(opts), "%s/coreopts", argv[3]);
	snprintf(ship, sizeof(ship), "%s/ship", argv[3]);
	snprintf(info, sizeof(info), "%s/cores", argv[3]);
	snprintf(tmp, sizeof(tmp), "%s/tmp", argv[3]);
	snprintf(log, sizeof(log), "%s/game.log", argv[3]);
	snprintf(rom, sizeof(rom), "%s/roms/test/game.bin", argv[3]);
	snprintf(srm, sizeof(srm), "%s/saves/test/game.srm", argv[3]);
	hmkdir_p(info, 0755);
	{
		char d[512];

		snprintf(d, sizeof(d), "%s/roms/test", argv[3]);
		hmkdir_p(d, 0755);
		hwrite_atomic(rom, "x", 1, false);
	}
	args[n++] = "--headless";
	args[n++] = "--bios"; args[n++] = bios;
	args[n++] = "--saves"; args[n++] = saves;
	args[n++] = "--states"; args[n++] = states;
	args[n++] = "--coreopts"; args[n++] = opts;
	args[n++] = "--coreopts-ship"; args[n++] = ship;
	args[n++] = "--cores-info"; args[n++] = info;
	args[n++] = "--tmp"; args[n++] = tmp;
	args[n++] = "--settings"; args[n++] = "/dev/null";
	args[n++] = "--frames"; args[n++] = "3000";
	args[n] = NULL;
	memset(&o, 0, sizeof(o));
	o.exe = argv[1];
	o.extra_args = args;
	o.log_path = log;

	test_language(argv, args, &o, rom);
	test_native_wake(argv[3], log);
	test_native(argv[3]);

	printf("process model (host_launch)\n");
	unsetenv("RSOS_TESTCORE");
	CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_OK && !r.crashed,
	      "normal run: status %d, exit %d", r.status, r.exit_code);
	CHECK(hfile_size(srm) == 1024, "SRAM written at exit (%lld bytes)", hfile_size(srm));

	{
		char info_ini[600];

		snprintf(info_ini, sizeof(info_ini), "%s/rsos-testcore.ini", info);
		hwrite_atomic(info_ini, "[bios:needed.bin]\nrequired = yes\n", 33, false);
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_ERROR &&
		      strstr(r.message, "needed.bin"),
		      "missing BIOS: status %d, message \"%s\"", r.status, r.message);
		remove(info_ini);
	}

	remove(srm);
	setenv("RSOS_TESTCORE", "segv", 1);
	CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.crashed && r.signal == 11,
	      "crash: crashed %d, signal %d, message \"%s\"", r.crashed, r.signal, r.message);

	setenv("RSOS_TESTCORE", "hang", 1);
	CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_HANG,
	      "hang: status %d, message \"%s\"", r.status, r.message);
	unsetenv("RSOS_TESTCORE");

	/*
	 * The auto state (resume): written at a normal exit unless Settings >
	 * Games > Auto-save on exit is off, always at a power-off, reported to
	 * the supervisor ("autostate"), never replaced when the core cannot
	 * save, and loaded by opts.resume (--load-state auto).
	 */
	printf("auto state (exit, power-off, resume)\n");
	{
		char set_on[600], set_off[600], st[600], png[600], *txt = NULL;
		const char *a2[48];
		int k;

		snprintf(set_on, sizeof(set_on), "%s/settings-on.ini", argv[3]);
		snprintf(set_off, sizeof(set_off), "%s/settings-off.ini", argv[3]);
		snprintf(st, sizeof(st), "%s/test/game.state.auto", states);
		snprintf(png, sizeof(png), "%s/test/game.state.auto.png", states);
		hwrite_atomic(set_on, "autosave_exit = 1\n", 18, false);
		hwrite_atomic(set_off, "autosave_exit = 0\n", 18, false);
		for (k = 0; args[k]; k++)
			a2[k] = !strcmp(args[k], "/dev/null") ? set_off : args[k];
		a2[k] = NULL;
		o.extra_args = a2;
		remove(st);
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_OK &&
		      !r.auto_state_saved && !hfile_exists(st),
		      "autosave_exit = 0: exit without an auto state (reported %d)", r.auto_state_saved);
		for (k = 0; args[k]; k++)
			a2[k] = !strcmp(args[k], "/dev/null") ? set_on : args[k];
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_OK &&
		      r.auto_state_saved && hfile_exists(st) && hfile_exists(png),
		      "autosave_exit = 1: .state.auto + thumbnail at exit, reported (%lld bytes, %d ms)",
		      r.auto_state_bytes, r.auto_state_ms);
		o.extra_args = args;   /* no key: the default is on */
		remove(st);
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.auto_state_saved && hfile_exists(st),
		      "no setting: auto-save on exit is the default");

		/* the core cannot save now: the previous state stays as it was */
		hwrite_atomic(st, "GOOD", 4, true);
		o.extra_args = a2;
		setenv("RSOS_TESTCORE", "nostate", 1);
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_OK && !r.auto_state_saved &&
		      (txt = hread_file(st, NULL)) && !strncmp(txt, "GOOD", 4),
		      "a core that cannot save: the previous .state.auto is kept");
		free(txt);
		txt = NULL;
		unsetenv("RSOS_TESTCORE");
		remove(st);

		/* power-off during the game, with the exit auto-save off */
		for (k = 0; args[k]; k++)
			a2[k] = !strcmp(args[k], "/dev/null") ? set_off : args[k];
		setenv("RSOS_TESTCORE", "slow", 1);
		o.idle = poweroff_after_300ms;
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_POWEROFF &&
		      r.auto_state_saved && hfile_exists(st),
		      "power-off during the game: .state.auto written anyway (status %d, reported %d)", r.status,
		      r.auto_state_saved);
		o.idle = NULL;
		unsetenv("RSOS_TESTCORE");

		/* resume from it */
		o.resume = true;
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_OK &&
		      (txt = hread_file(log, NULL)) && strstr(txt, "game.state.auto") && strstr(txt, "): ok"),
		      "opts.resume: the game starts from .state.auto");
		free(txt);
		txt = NULL;
		o.resume = false;
		o.extra_args = args;
		remove(st);
		remove(png);
	}

	/*
	 * Core options regression (owner report: "changed the GFX plugin in
	 * Select+X > Core options, restarted, it was back"): a value changed in
	 * the menu must reach the core at the next start, without an explicit
	 * "Save", and "Save for all games" must not be overridden by an older
	 * per-game value.
	 */
	printf("core options: menu change -> restart\n");
	{
		char gopt[600], sopt[600], *txt = NULL;
		const char *a2[48];
		int k = 0;

		snprintf(gopt, sizeof(gopt), "%s/rsos-testcore/game.ini", opts);
		snprintf(sopt, sizeof(sopt), "%s/rsos-testcore.ini", opts);
		remove(gopt);
		remove(sopt);
		for (k = 0; args[k]; k++)
			a2[k] = args[k];
		a2[k++] = "--menu-script";
		a2[k++] = "sel=Core options,a,sel=Speed,r,b,b";
		a2[k++] = "--frames";
		a2[k++] = "40";
		a2[k] = NULL;
		o.extra_args = a2;
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_OK,
		      "run 1: menu sets Speed = fast, then exits (status %d)", r.status);
		txt = hread_file(gopt, NULL);
		CHECK(txt && strstr(txt, "testcore_speed = \"fast\""), "saved for this game without \"Save\": %s",
		      txt ? "yes" : "no file");
		free(txt);
		txt = NULL;
		a2[k - 4] = "--frames"; /* run 2: no menu */
		a2[k - 3] = "40";
		a2[k - 2] = NULL;
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_OK &&
		      (txt = hread_file(log, NULL)) && strstr(txt, "testcore_speed=fast"),
		      "run 2: the core receives testcore_speed=fast");
		free(txt);
		txt = NULL;
		a2[k - 4] = "--menu-script";
		a2[k - 3] = "sel=Core options,a,sel=Speed,l,sel=Save for all,a,b,b";
		a2[k - 2] = "--frames";
		a2[k - 1] = "40";
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_OK,
		      "run 3: menu sets Speed = normal, \"Save for all games\"");
		txt = hread_file(gopt, NULL);
		CHECK(!txt || !strstr(txt, "testcore_speed"), "the older per-game value is gone");
		free(txt);
		txt = NULL;
		a2[k - 4] = "--frames";
		a2[k - 3] = "40";
		a2[k - 2] = NULL;
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && (txt = hread_file(log, NULL)) &&
		      strstr(txt, "testcore_speed=normal"),
		      "run 4: the core receives testcore_speed=normal");
		free(txt);
		txt = NULL;
		remove(gopt);
		remove(sopt);

		/* Review F-H3: the menu's own item ids (D-pad as stick, info rows)
		 * equalled core options #1 and #2. Option #1 (Cost) must step, and
		 * A on an info row (Controls > Player 1) must not touch option #2
		 * (Crash). */
		a2[k - 4] = "--menu-script";
		a2[k - 3] = "sel=Core options,a,sel=Cost,r,b,sel=Controls,a,sel=Player 1,a,b,b";
		a2[k - 2] = "--frames";
		a2[k - 1] = "40";
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_OK,
		      "run 5: option #1 stepped, A on an info row");
		txt = hread_file(gopt, NULL);
		CHECK(txt && strstr(txt, "testcore_cost = \"4\""), "core option #1 (Cost) stepped to 4: %s",
		      txt ? txt : "no file");
		CHECK(!txt || !strstr(txt, "testcore_crash"), "core option #2 (Crash) untouched by an info row");
		free(txt);
		txt = NULL;
		remove(gopt);
		remove(sopt);
		o.extra_args = args;
	}

	/*
	 * Benchmark orchestration (headless): the plan's three configurations
	 * each run in a fresh process from the start state (one crashes), the
	 * report and screenshots are written, the game restarts from the start
	 * state with the results, and "Use this" writes the per-game options.
	 */
	printf("benchmark (driver, runs, report, \"use this\")\n");
	{
		char plan[600], logs[600], gopt[600], *txt = NULL, report[900] = "";
		const char *a2[48];
		int k = 0, pngs = 0;
		DIR *d;
		struct dirent *de;

		snprintf(plan, sizeof(plan), "%s/test.bench.ini", ship);
		snprintf(logs, sizeof(logs), "%s/logs", argv[3]);
		snprintf(gopt, sizeof(gopt), "%s/rsos-testcore/game.ini", opts);
		hmkdir_p(ship, 0755);
		{
			static const char p[] =
				"[bench]\nseconds = 1\nwarmup = 1\n\n"
				"[slow]\nlabel = Slow (12 ms per frame)\ntestcore_cost = 12\n\n"
				"[fast]\nlabel = Fast (0 ms per frame)\ntestcore_cost = 0\n\n"
				"[crashes]\nlabel = Crashes at frame 30\ntestcore_crash = yes\n";

			hwrite_atomic(plan, p, sizeof(p) - 1, false);
		}
		for (k = 0; args[k]; k++)
			a2[k] = args[k];
		a2[k++] = "--bench-start";
		a2[k++] = "30";
		a2[k++] = "--bench-seconds";
		a2[k++] = "1";
		a2[k++] = "--bench-auto-apply";
		a2[k++] = "--logs";
		a2[k++] = logs;
		a2[k++] = "--frames";
		a2[k++] = "120";
		a2[k] = NULL;
		o.extra_args = a2;
		o.idle = sleep_wake_driver;
		o.on_status = collect_status;
		g_status[0] = 0;
		CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_OK && !r.crashed,
		      "benchmark then resume: status %d, exit %d, crashed %d", r.status, r.exit_code, r.crashed);
		o.idle = NULL;
		o.on_status = NULL;
		CHECK(g_bench_sleeps == 1,
		      "a sleep + wake and an idle power-off notice + cancel during the benchmark did not kill the driver");
		CHECK(count_lines(g_status, "busy bench\n") == 1 && count_lines(g_status, "busy off\n") == 1 &&
		      strstr(g_status, "busy bench\n") < strstr(g_status, "busy off\n"),
		      "\"busy bench\" while the benchmark runs, \"busy off\" before the results");
		txt = hread_file(log, NULL);
		CHECK(txt && strstr(txt, "bench driver: run 1/3") && strstr(txt, "bench driver: run 3/3"),
		      "the driver ran the three configurations");
		CHECK(txt && strstr(txt, "bench: run 2/3 \"fast\""), "each run in its own game process with its options");
		CHECK(txt && strstr(txt, "\"crashes\": crash"), "a crashing run is recorded, the benchmark goes on");
		CHECK(txt && strstr(txt, "start.state") && strstr(txt, "bench: best fast"),
		      "the game restarted from the start state with the results, best = fast");
		free(txt);
		txt = NULL;
		d = opendir(logs);
		while (d && (de = readdir(d))) {
			size_t l = strlen(de->d_name);

			if (l > 4 && !strcmp(de->d_name + l - 4, ".png"))
				pngs++;
			if (l > 4 && !strcmp(de->d_name + l - 4, ".txt"))
				snprintf(report, sizeof(report), "%s/%s", logs, de->d_name);
		}
		if (d)
			closedir(d);
		txt = report[0] ? hread_file(report, NULL) : NULL;
		CHECK(txt && strstr(txt, "Best: fast") && strstr(txt, "crash") && strstr(txt, "Ranking"),
		      "report on the card: %s", report[0] ? report : "missing");
		if (txt && getenv("RSOS_TEST_VERBOSE"))
			fputs(txt, stdout);
		free(txt);
		txt = NULL;
		CHECK(pngs >= 2, "a screenshot per completed run (%d)", pngs);
		txt = hread_file(gopt, NULL);
		CHECK(txt && strstr(txt, "testcore_cost = \"0\""), "\"Use this for this game\" wrote %s", gopt);
		free(txt);
		txt = NULL;

		/* a power-off during the benchmark: the start state becomes the
		 * auto state, reported like a game's own ("autostate") */
		{
			char st[600], ref[620], start[600];
			size_t n1 = 0, n2 = 0;
			char *d1, *d2;

			snprintf(st, sizeof(st), "%s/test/game.state.auto", states);
			snprintf(ref, sizeof(ref), "%s.sram", st);
			snprintf(start, sizeof(start), "%s/bench/start.state", tmp);
			remove(st);
			remove(ref);
			remove(gopt);
			o.idle = poweroff_driver;
			o.on_status = collect_status;
			g_status[0] = 0;
			CHECK(host_launch(argv[2], rom, "test", &o, &r) == 0 && r.status == HOST_EXIT_POWEROFF &&
			      r.auto_state_saved && count_lines(g_status, "busy bench\n") == 1 &&
			      count_lines(g_status, "autostate ") == 1 && count_lines(g_status, "poweroff ") == 1,
			      "power-off during the benchmark: status %d, \"autostate\" reported %d", r.status,
			      r.auto_state_saved);
			o.idle = NULL;
			o.on_status = NULL;
			d1 = hread_file(st, &n1);
			d2 = hread_file(start, &n2);
			CHECK(d1 && d2 && n1 == n2 && !memcmp(d1, d2, n1) && hfile_exists(ref),
			      "the auto state is the start state, with its saves reference");
			free(d1);
			free(d2);
			remove(st);
			remove(ref);
		}
		o.extra_args = args;
	}

	test_no_content(argv, args, &o);
	test_batch2(argv, args, &o);
	test_saves_resume(argv, args, &o);
	test_png_caps(argv[3]);
	test_rotation(argv, args, &o, rom);
	printf("%s (%d failure%s)\n", failures ? "FAILED" : "ALL OK", failures, failures == 1 ? "" : "s");
	return failures ? 1 : 0;
}
