/*
 * steam_ui.c - the Steam section of the carousel (docs/streaming.md): the PCs
 * in the network that run Steam. A on a new one pairs with it (a code to type
 * into Steam there), on a paired one it offers Big Picture, the PC's desktop
 * and Forget. There are no files here: the section has no game list.
 *
 * The rsos-stream program (ui->cfg.stream_helper) does the work, as helper
 * jobs (hw_job_start) that never block the menu:
 *   rsos-stream --state DIR watch FILE     while the screen is open: the PCs,
 *                                          "NUMBER\tSTATE\tADDRESS\tNAME" lines,
 *                                          state ready|busy|new|off
 *   rsos-stream ... --null --code FILE pair ADDRESS
 *                                          the code appears in FILE; ends when
 *                                          it was typed in, or with a reason
 *   rsos-stream ... forget NUMBER
 * The stream itself is a launch like a game's (ui_launch_stream(), main.c).
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../stream/why.h"
#include "ui_internal.h"

enum { K_STEAM = 141 };
enum { ID_ST_HINT = 1, ID_ST_SEARCHING, ID_ST_NONET, ID_ST_PC0 = 100 };
enum { PC_READY, PC_BUSY, PC_NEW, PC_OFF };

#define ST_MAX 24
#define ST_LOOK_MS 300          /* how often FILE and the code are looked at */
#define ST_AGAIN_MS 4000        /* the list ended by itself (no network yet) */

struct pc {
	char id[17], addr[64], name[65];
	int state;
};

static struct {
	struct menu *m;                 /* the screen, while it is open */
	struct pc pc[ST_MAX];
	int n;
	char raw[4096];
	char list[64], code[64], state[1100];
	int watch;                      /* the list's job, 0 = none */
	int64_t watch_at;               /* not before that again */
	bool net;
	int pair;                       /* the pairing's job, 0 = none */
	bool pair_quit;                 /* the player stopped it */
	struct pc cur;                  /* the PC of the dialog, the pairing */
	struct screen *dlg;             /* the dialog with the code */
} S;

bool steam_available(const struct ui *ui)
{
	return ui->cfg.stream_helper && *ui->cfg.stream_helper && access(ui->cfg.stream_helper, X_OK) == 0;
}

/* What the player reads for an exit status of rsos-stream (stream/why.h);
 * NULL: nothing to say. */
const char *ui_stream_error(int why)
{
	switch (why) {
	case WHY_OK:
	case WHY_STOPPED:
		return NULL;
	case WHY_NO_NETWORK:
		/* TRANSLATORS: Steam streaming, error messages (up to about 5 lines
		 * of 40 letters); "Settings > Network" as in the menus */
		return _("The console is not in a network. Connect it in Settings > Network.");
	case WHY_NO_PC:
		return _("The PC does not answer. Is it switched on, is Steam open, and is it in the same network?");
	case WHY_NO_ANSWER:
		return _("Steam on the PC does not answer. Look at the PC's screen: Steam may be asking something there.");
	case WHY_NOT_SIGNED_IN:
		return _("Nobody is signed in to Steam on the PC.");
	case WHY_OFFLINE:
		return _("Steam on the PC is offline or set to invisible. Go online there and try again.");
	case WHY_DENIED:
		return _("Steam on the PC turned this console away. Pair again.");
	case WHY_CODE:
		return _("Pairing did not work: the code was not typed into Steam in time, or it was a different one.");
	case WHY_BUSY:
		return _("Steam on the PC is busy with something else. Try again in a moment.");
	case WHY_LOCKED:
		return _("The PC is locked. Unlock it first.");
	case WHY_SWITCHED_OFF:
		/* TRANSLATORS: "Remote Play" is the name in Steam's settings */
		return _("Remote Play is switched off on the PC. Switch it on in Steam: Settings > Remote Play.");
	case WHY_PIN:
		return _("Steam on the PC asks for a security code of its own. Remove it there: Settings > Remote Play.");
	case WHY_DRIVERS:
		return _("Steam on the PC wants to install its streaming drivers first. Look at the PC's screen.");
	case WHY_GAME:
		return _("The game did not start on the PC.");
	case WHY_NO_STREAM:
		return _("Steam agreed, but no picture came. A firewall on the PC may be in the way.");
	case WHY_BROKE_OFF:
		return _("The connection to the PC was lost.");
	case WHY_NO_VIDEO:
		return _("The console's video decoder did not start. Restart the console and try again.");
	default:
		return _("The stream could not be started.");
	}
}

static int run(struct ui *ui, int tag, const char *a, const char *b, const char *c, const char *d, const char *e)
{
	const char *argv[] = { ui->cfg.stream_helper, "--state", S.state, a, b, c, d, e, NULL };
	int id = hw_job_start(argv, tag);

	if (id < 0)
		LOGW("steam: cannot run %s", ui->cfg.stream_helper);
	return id;
}

static void watch(struct ui *ui, bool on)
{
	int id;

	if (!on) {
		if (S.watch)
			hw_job_kill(S.watch, SIGTERM);
		S.watch = 0;
		return;
	}
	if (S.watch || S.pair || ui->now < S.watch_at)
		return;
	S.watch_at = ui->now + ST_AGAIN_MS;
	id = run(ui, UI_JOB_STEAM_LIST, "watch", S.list, NULL, NULL, NULL);
	S.watch = id > 0 ? id : 0;
}

/* "NUMBER\tSTATE\tADDRESS\tNAME" */
static bool parse_line(char *l, struct pc *p)
{
	char *f[4] = { l };

	for (int i = 1; i < 4; i++) {
		f[i] = strchr(f[i - 1], '\t');
		if (!f[i])
			return false;
		*f[i]++ = 0;
	}
	memset(p, 0, sizeof(*p));
	strlcpy_(p->id, f[0], sizeof(p->id));
	strlcpy_(p->addr, f[2], sizeof(p->addr));
	strlcpy_(p->name, *f[3] ? f[3] : f[2], sizeof(p->name));
	p->state = !strcmp(f[1], "ready") ? PC_READY : !strcmp(f[1], "busy") ? PC_BUSY : !strcmp(f[1], "new") ? PC_NEW :
		   !strcmp(f[1], "off") ? PC_OFF : -1;
	return p->state >= 0 && *p->id && *p->name;
}

static void parse(const char *raw)
{
	char *copy = strdup(raw), *save = NULL;

	S.n = 0;
	for (char *l = copy ? strtok_r(copy, "\n", &save) : NULL; l && S.n < ST_MAX; l = strtok_r(NULL, "\n", &save))
		if (parse_line(l, &S.pc[S.n]))
			S.n++;
	free(copy);
}

static void items(struct menu *m)
{
	struct menu_item *it;
	bool any = false;

	m->n = 0;
	/* TRANSLATORS: the Steam section: the hint at the top (one line, short) */
	it = menu_add(m, MI_INFO, ID_ST_HINT, _("Open Steam on your PC, in the same network"));
	it->disabled = true;
	for (int pass = 0; pass < 2; pass++) {
		bool header = false;

		for (int i = 0; i < S.n; i++) {
			const struct pc *p = &S.pc[i];

			if ((p->state == PC_NEW) != (pass == 1))
				continue;
			if (!header) {
				/* TRANSLATORS: Steam section: list headings: the PCs this
				 * console is paired with, the other ones that answer */
				menu_add(m, MI_HEADER, 0, pass == 0 ? _("Your PCs") : _("New"));
				header = true;
			}
			any |= p->state != PC_OFF;
			it = menu_add(m, MI_ACTION, ID_ST_PC0 + i, p->name);
			strlcpy_(it->value,
				 /* TRANSLATORS: Steam section: the value right of a PC */
				 p->state == PC_READY ? _("ready") :
				 /* TRANSLATORS: a game runs on that PC */
				 p->state == PC_BUSY ? _("a game is running") :
				 /* TRANSLATORS: not paired yet: A pairs with it */
				 p->state == PC_NEW ? _("pair") :
				 /* TRANSLATORS: a paired PC that does not answer */
				 _("not found"), sizeof(it->value));
		}
	}
	if (!S.net) {
		it = menu_add(m, MI_INFO, ID_ST_NONET, _("No network: Settings > Network"));
		it->disabled = true;
	} else if (!any) {
		/* TRANSLATORS: Steam section: no PC answers yet, the search goes on */
		it = menu_add(m, MI_INFO, ID_ST_SEARCHING, _("Searching for PCs..."));
		it->disabled = true;
	}
}

static const struct pc *cursor_pc(const struct menu *m)
{
	int k = m->cursor >= 0 && m->cursor < m->n ? m->items[m->cursor].id - ID_ST_PC0 : -1;

	return k >= 0 && k < S.n ? &S.pc[k] : NULL;
}

/* again, the cursor kept on the same PC, else on the first one */
static void rebuild(struct ui *ui, struct menu *m, const char *id)
{
	items(m);
	m->cursor = -1;
	for (int i = 0; i < m->n; i++) {
		int k = m->items[i].id - ID_ST_PC0;

		if (k >= 0 && k < S.n && (m->cursor < 0 || !strcmp(S.pc[k].id, id)))
			m->cursor = i;
	}
	m->cursor = MAX(m->cursor, 0);
	m->top = MIN(m->top, m->cursor);
	ui->dirty = true;
}

static void dialog_gone(struct ui *ui)
{
	/* only when nothing came on top of it: else its button closes it */
	if (S.dlg && ui_top(ui) == S.dlg)
		ui_pop(ui);
	S.dlg = NULL;
}

static void code_choice(struct ui *ui, int choice, void *user)
{
	(void)ui;
	(void)choice;
	(void)user;
	S.dlg = NULL;
	if (S.pair) {
		S.pair_quit = true;
		hw_job_kill(S.pair, SIGTERM);
	}
}

/* The code is there: rsos-stream asked Steam, which shows its window now. */
static void look_for_code(struct ui *ui)
{
	const char *buttons[] = { _("CANCEL"), NULL };
	char text[400], *code;
	size_t len = 0;

	if (!S.pair || S.dlg || S.pair_quit || !(code = file_read(S.code, &len)))
		return;
	code[strcspn(code, "\r\n")] = 0;
	unlink(S.code);
	if (strlen(code) == 4) {
		/* TRANSLATORS: %1$s is the PC's name, %2$s...%5$s are the four digits
		 * of the code, on a line of their own */
		snprintf(text, sizeof(text), _("Steam on %1$s asks for a code. Type this one there:\n\n%2$c  %3$c  %4$c  %5$c"),
			 S.cur.name, code[0], code[1], code[2], code[3]);
		S.dlg = dialog_open(ui, text, buttons, code_choice, NULL);
	}
	free(code);
}

static void refresh(struct ui *ui, struct menu *m)
{
	const struct pc *cur = cursor_pc(m);
	char ip[64], id[17] = "", *buf;
	bool net = hw_has_ipv4(ip, sizeof(ip));

	if (cur)
		strlcpy_(id, cur->id, sizeof(id));
	look_for_code(ui);
	if (net)
		watch(ui, true);
	if (!S.watch && net == S.net)
		return;
	buf = file_read(S.list, NULL);
	if (net != S.net || (buf && strcmp(buf, S.raw))) {
		S.net = net;
		if (buf) {
			strlcpy_(S.raw, buf, sizeof(S.raw));
			parse(S.raw);
		}
		rebuild(ui, m, id);
	}
	free(buf);
}

static void play(struct ui *ui, const char *what)
{
	watch(ui, false);               /* one at a time talks to Steam */
	ui_launch_stream(ui, S.cur.addr, S.cur.name, what);
	S.watch_at = 0;
	if (S.m)
		refresh(ui, S.m);
}

static void start_pair(struct ui *ui)
{
	int id;

	if (S.pair) {
		ui_toastf(ui, "%s", _("please wait..."));
		return;
	}
	watch(ui, false);
	unlink(S.code);
	id = run(ui, UI_JOB_STEAM_PAIR, "--null", "--code", S.code, "pair", S.cur.addr);
	if (id < 0) {
		ui_toastf(ui, _("Cannot run %s"), ui->cfg.stream_helper);
		return;
	}
	S.pair = id;
	S.pair_quit = false;
	/* TRANSLATORS: toast; %s is the PC's name */
	ui_toastf(ui, _("Asking %s..."), S.cur.name);
}

static void ready_choice(struct ui *ui, int choice, void *user)
{
	(void)user;
	if (choice == 0)
		play(ui, "steam");
}

static void pc_choice(struct ui *ui, int choice, void *user)
{
	bool off = S.cur.state == PC_OFF;

	(void)user;
	if (!off && choice < 2 && choice >= 0) {
		play(ui, choice == 0 ? "steam" : "desktop");
	} else if (choice == (off ? 1 : 2)) {
		if (run(ui, UI_JOB_STEAM_FORGET, "forget", S.cur.id, NULL, NULL, NULL) > 0)
			/* TRANSLATORS: toast; %s is the PC's name */
			ui_toastf(ui, _("%s forgotten"), S.cur.name);
	}
}

static void item(struct ui *ui, struct menu *m, struct menu_item *it, int dir)
{
	const struct pc *p = cursor_pc(m);
	const char *b[4] = { NULL };
	char text[400];

	(void)it;
	if (dir || !p || S.pair)
		return;
	S.cur = *p;
	if (p->state == PC_NEW) {
		start_pair(ui);
		return;
	}
	if (p->state == PC_OFF) {
		/* TRANSLATORS: %s is the PC's name */
		snprintf(text, sizeof(text), _("%s does not answer. Switch it on and open Steam there."), p->name);
		b[0] = _("OK");
		b[1] = _("FORGET");
	} else {
		/* TRANSLATORS: before a stream starts: %s is the PC's name;
		 * Select, Start and X are buttons of the console */
		snprintf(text, sizeof(text), _("%s\n\nSelect + Start: back to this menu\nSelect + X: the Steam button\n"
			 "Select + stick: the camera"), p->name);
		if (p->state == PC_BUSY)
			/* somebody may be sitting there and playing. TRANSLATORS: the
			 * same with a game running on that PC */
			snprintf(text, sizeof(text), _("A game is running on %s. Playing here takes over its screen.\n\n"
				 "Select + Start: back to this menu\nSelect + X: the Steam button\n"
				 "Select + stick: the camera"), p->name);
		/* TRANSLATORS: dialog buttons, uppercase, short: opens Steam on the
		 * PC (its Big Picture), shows the PC's desktop */
		b[0] = _("PLAY");
		b[1] = _("PC DESKTOP");
		b[2] = _("FORGET");
	}
	dialog_open(ui, text, b, pc_choice, NULL);
}

static void destroy(struct ui *ui, struct menu *m)
{
	(void)m;
	S.m = NULL;
	watch(ui, false);
	if (S.pair) {
		S.pair_quit = true;
		hw_job_kill(S.pair, SIGTERM);
	}
	unlink(S.list);
	unlink(S.code);
}

void steam_open_screen(struct ui *ui)
{
	/* TRANSLATORS: the Steam section's title: the name of the PC program */
	struct menu *m = menu_new(ui, C_("system", "Steam"), K_STEAM);
	char ip[64];

	snprintf(S.list, sizeof(S.list), "/tmp/rsos-steam-%d.list", (int)getpid());
	snprintf(S.code, sizeof(S.code), "/tmp/rsos-steam-%d.code", (int)getpid());
	snprintf(S.state, sizeof(S.state), "%s/stream", ui->cfg.data_dir);
	unlink(S.list);
	S.n = 0;
	S.raw[0] = 0;
	S.watch_at = 0;
	S.dlg = NULL;
	S.net = hw_has_ipv4(ip, sizeof(ip));
	items(m);
	m->on_item = item;
	m->on_refresh = refresh;
	m->on_destroy = destroy;
	m->refresh_every = ST_LOOK_MS;
	S.m = m;
	menu_open(ui, m);
}

static void pair_done(struct ui *ui, const struct hw_job_result *r)
{
	bool quit = S.pair_quit;
	const char *b[3] = { NULL }, *why;
	char text[300];

	S.pair = 0;
	unlink(S.code);
	dialog_gone(ui);
	S.watch_at = 0;
	if (r->status != 0)
		LOGW("steam: pairing with %s: %d %s", S.cur.name, r->status, r->out);
	if (!S.m || quit)
		return;
	if (r->status == 0) {
		/* TRANSLATORS: paired: %s is the PC's name */
		snprintf(text, sizeof(text), _("%s knows this console now."), S.cur.name);
		b[0] = _("PLAY");
		/* TRANSLATORS: dialog button, uppercase, short: not now */
		b[1] = _("LATER");
		dialog_open(ui, text, b, ready_choice, NULL);
		return;
	}
	why = ui_stream_error(r->status);
	message_open(ui, why ? why : ui_stream_error(WHY_FAILED));
}

bool steam_job_done(struct ui *ui, const struct hw_job_result *r)
{
	switch (r->tag) {
	case UI_JOB_STEAM_LIST:
		if (r->id == S.watch) {
			LOGW("steam: the search ended: %d %s", r->status, r->out);
			S.watch = 0;
		}
		return true;
	case UI_JOB_STEAM_PAIR:
		if (r->id == S.pair)
			pair_done(ui, r);
		return true;
	case UI_JOB_STEAM_FORGET:
		if (r->status != 0)
			ui_toastf(ui, "%s", _("failed"));
		return true;
	}
	return false;
}
