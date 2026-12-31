/*
 * storage.c - the RetroStone2 "Pro" storage in Settings > Storage, through
 * the system helper rsos-storage (ui->cfg.storage_helper;
 * board/retrostone2/rootfs-overlay/usr/bin/rsos-storage):
 *   - the Internal eMMC and M.2 SATA switches (U-Boot's rsos_overlays);
 *   - "Install to internal storage": RetroStoneOS copied to the eMMC, then
 *     the console starts without the microSD;
 *   - started from the eMMC: the microSD turned into a games card, or erased
 *     for games; the M.2 drive prepared for games;
 *   - the game libraries of the other disks (/run/rsos/libraries), merged
 *     into the game lists by loader.c, and the hotplug of the microSD and
 *     the M.2 drive (the helper mounts them).
 * The long tasks run as helper jobs (hw_job_start) behind a full-screen
 * progress page that reads /run/rsos/storage-progress ("<percent> <step>").
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ui_internal.h"

/* in /run/rsos (RSOS_RUN overrides it, as for rsos-storage: previews, tests) */
#define ST_STATUS S.p_status
#define ST_PROGRESS S.p_progress
#define ST_LIBS S.p_libs
/* /sys/block (a card or a drive in or out): slowly, so the idle menu sleeps;
 * Settings > Storage starts its own refresh when it opens */
#define ST_POLL_MS 10000
/* RSOS_COVERS_HELPER overrides it (previews, tests) */
#define COVERS_HELPER S.p_covers
#define COVERS_MISSING S.p_missing

enum {
	ID_ST_EMMC = 500, ID_ST_INSTALL, ID_ST_BOOTINFO, ID_ST_SATA, ID_ST_M2, ID_ST_M2FORMAT,
	ID_ST_SD, ID_ST_SDGAMES, ID_ST_SDFORMAT, ID_ST_SDWARN, ID_ST_SDSTARTER, ID_ST_SDFULL, ID_ST_MOVE, ID_ST_LIB0 = 520,
	ID_ST_MODEL = 523, ID_ST_REDETECT,
};

enum { K_COVERS = 140 };   /* menu kind: Choose cover, Games without a picture */
enum { TASK_INSTALL = 1, TASK_INSTALL_KEEP, TASK_SDGAMES, TASK_FORMAT_SD, TASK_FORMAT_M2, TASK_SDSTARTER, TASK_COVERS, TASK_SDFULL };
enum { TS_RUNNING = 0, TS_DONE, TS_FAILED };

struct st_state {
	char boot[8];                /* sd, emmc, other */
	char model[12];              /* pro, regular ("" = not probed yet; boot.cmd) */
	bool emmc;
	int emmc_mb;
	char emmc_state[16];         /* rsos games bootable other empty ("" = the system disk) */
	bool sd_known, sd;
	int sd_mb;
	char sd_state[16];
	bool sata;                   /* the controller is enabled (overlay applied) */
	bool m2;
	int m2_mb;
	char m2_state[16];
	char overlays[128];
	bool starter;                /* started by a starter card (system on the eMMC) */
	bool emmc_ctrl;              /* the eMMC controller is enabled (overlay applied) */
	char lib[3][128];            /* emmc, sd, m2 mount points ("" = none) */
};

static struct {
	bool on;
	const char *helper;
	struct st_state st;
	int64_t next_poll;
	char sig[512];               /* the block devices last seen */
	char libs[512];              /* /run/rsos/libraries as last applied */
	int refresh_job;             /* a "refresh" runs */
	bool overlay_job;
	/* the task page */
	struct screen *task;
	int kind, state, pct, job, sel;
	char step[24], reason[24];
	int d1, d2, d3;              /* covers: done, total / found, missing, failed */
	char dsys[32];
	char p_status[256], p_progress[256], p_libs[256], p_request[256];
	char p_covers[256], p_missing[1100];
	char p_cache[1100], p_suggest[256];
	bool covers_replace;         /* the next cover task replaces the downloaded pictures */
	bool covers_films;           /* the request holds only videos: other words */
} S;

static const char *const g_lib_names[3] = { "emmc", "sd", "m2" };

/* the status the Storage menu was built from (storage_menu_changed) */
static char g_menu_status[1024];
static void status_text(char *out, size_t n);
static void block_sig(char *out, size_t n);

/* --------------------------------------------------------------- state */
static void read_status(void)
{
	FILE *f = fopen(ST_STATUS, "r");
	char line[256];
	struct st_state st;

	if (!f)
		return;
	memset(&st, 0, sizeof(st));
	while (fgets(line, sizeof(line), f)) {
		char *v = strchr(line, '=');

		if (!v)
			continue;
		*v++ = 0;
		v[strcspn(v, "\r\n")] = 0;
		if (!strcmp(line, "boot"))
			strlcpy_(st.boot, v, sizeof(st.boot));
		else if (!strcmp(line, "model"))
			strlcpy_(st.model, v, sizeof(st.model));
		else if (!strcmp(line, "emmc"))
			st.emmc = !strcmp(v, "present");
		else if (!strcmp(line, "emmc_mb"))
			st.emmc_mb = atoi(v);
		else if (!strcmp(line, "emmc_state"))
			strlcpy_(st.emmc_state, v, sizeof(st.emmc_state));
		else if (!strcmp(line, "sd")) {
			st.sd_known = true;
			st.sd = !strcmp(v, "present");
		} else if (!strcmp(line, "sd_mb"))
			st.sd_mb = atoi(v);
		else if (!strcmp(line, "sd_state"))
			strlcpy_(st.sd_state, v, sizeof(st.sd_state));
		else if (!strcmp(line, "sata"))
			st.sata = !strcmp(v, "enabled");
		else if (!strcmp(line, "m2"))
			st.m2 = !strcmp(v, "present");
		else if (!strcmp(line, "m2_mb"))
			st.m2_mb = atoi(v);
		else if (!strcmp(line, "m2_state"))
			strlcpy_(st.m2_state, v, sizeof(st.m2_state));
		else if (!strcmp(line, "starter"))
			st.starter = !strcmp(v, "1");
		else if (!strcmp(line, "emmc_ctrl"))
			st.emmc_ctrl = !strcmp(v, "enabled");
		else if (!strcmp(line, "overlays"))
			strlcpy_(st.overlays, v, sizeof(st.overlays));
		else
			for (int i = 0; i < 3; i++)
				if (!strncmp(line, "lib_", 4) && !strcmp(line + 4, g_lib_names[i]))
					strlcpy_(st.lib[i], v, sizeof(st.lib[i]));
	}
	fclose(f);
	S.st = st;
}

static bool has_overlay(const char *name)
{
	char buf[128], *save = NULL, *t;

	strlcpy_(buf, S.st.overlays, sizeof(buf));
	for (t = strtok_r(buf, " \t", &save); t; t = strtok_r(NULL, " \t", &save))
		if (!strcmp(t, name))
			return true;
	return false;
}

/* Settings > Game lists > Picture style: "boxarts" (the default) or "titles"
 * (title screens, 4:3, like the RetroStone games' pictures) */
static const char *covers_kind(struct ui *ui)
{
	return strcmp(settings_get(ui->settings, "covers_kind", "boxarts"), "titles") ? "boxarts" : "titles";
}

static bool booted_from_emmc(void)
{
	return !strcmp(S.st.boot, "emmc");
}

/* A regular RetroStone2: boot.cmd's probe found no eMMC, and nothing here
 * says otherwise (the system runs from it, or it answers). The internal
 * storage is then hidden; the M.2 slot stays. */
static bool model_regular(void)
{
	return !strcmp(S.st.model, "regular") && !booted_from_emmc() && !S.st.starter && !S.st.emmc;
}

const char *storage_model_name(void)
{
	if (!S.on)
		return NULL;
	if (!S.st.boot[0])
		read_status();    /* a refresh since the start may have written it */
	if (model_regular())
		return "RetroStone2";
	if (!strcmp(S.st.model, "pro") || booted_from_emmc() || S.st.starter || S.st.emmc)
		return "RetroStone2 Pro";
	return NULL;
}

static int job(const char *a1, const char *a2, const char *a3, int tag)
{
	const char *argv[] = { S.helper, a1, a2, a3, NULL };
	int id = hw_job_start(argv, tag);

	if (id < 0)
		LOGW("storage: cannot start %s %s: %s", S.helper, a1, strerror(-id));
	else
		LOGI("storage: %s %s%s%s%s", S.helper, a1, a2 ? " " : "", a2 ? a2 : "", a3 ? " ..." : "");
	return id;
}

bool storage_available(const struct ui *ui)
{
	(void)ui;
	return S.on;
}

void storage_init(struct ui *ui)
{
	const char *h = ui->cfg.storage_helper;

	const char *run = getenv("RSOS_RUN");

	memset(&S, 0, sizeof(S));
	if (!run || !*run)
		run = "/run/rsos";
	snprintf(S.p_status, sizeof(S.p_status), "%s/storage-status", run);
	snprintf(S.p_progress, sizeof(S.p_progress), "%s/storage-progress", run);
	snprintf(S.p_libs, sizeof(S.p_libs), "%s/libraries", run);
	snprintf(S.p_request, sizeof(S.p_request), "%s/covers-request.txt", run);
	snprintf(S.p_covers, sizeof(S.p_covers), "%s",
		 getenv("RSOS_COVERS_HELPER") ? getenv("RSOS_COVERS_HELPER") : "/usr/bin/rsos-covers");
	snprintf(S.p_missing, sizeof(S.p_missing), "%s/logs/covers-missing.txt", ui->cfg.data_dir);
	snprintf(S.p_cache, sizeof(S.p_cache), "%s/cache/covers", ui->cfg.data_dir);
	snprintf(S.p_suggest, sizeof(S.p_suggest), "%s/cover-suggest.txt", run);
	S.helper = h;
	S.on = h && *h && access(h, X_OK) == 0 && ui->cfg.storage_overlays &&
	       (strstr(ui->cfg.storage_overlays, "emmc") || strstr(ui->cfg.storage_overlays, "sata"));
	/* no "rsos-storage refresh" at start: the disks as they are now are the
	 * baseline (rsos-storage boot mounted the libraries, when there are
	 * other disks); a change, or Settings > Storage, starts one */
	if (S.on) {
		read_status();
		block_sig(S.sig, sizeof(S.sig));
	}
}

/* ----------------------------------------------------------- libraries */
/* The block devices that matter (the microSD, the eMMC, sd* disks): a
 * change starts "rsos-storage refresh" (mounts or unmounts the libraries). */
static void block_sig(char *out, size_t n)
{
	DIR *d = opendir("/sys/block");
	struct dirent *de;
	size_t len = 0;

	out[0] = 0;
	if (!d)
		return;
	while ((de = readdir(d)))
		if (!strncmp(de->d_name, "mmcblk", 6) || !strncmp(de->d_name, "sd", 2))
			len += (size_t)snprintf(out + len, len < n ? n - len : 0, "%s ", de->d_name);
	closedir(d);
}

static void apply_libraries(struct ui *ui)
{
	char buf[512] = "", *save = NULL, *line;
	const char *roots[3];
	char copy[512];
	int n = 0;
	FILE *f = fopen(ST_LIBS, "r");

	if (f) {
		size_t k = fread(buf, 1, sizeof(buf) - 1, f);

		buf[k] = 0;
		fclose(f);
	}
	if (!strcmp(buf, S.libs))
		return;
	strlcpy_(copy, buf, sizeof(copy));
	for (line = strtok_r(copy, "\n", &save); line && n < 3; line = strtok_r(NULL, "\n", &save)) {
		char *mp = strchr(line, ' ');

		if (mp && mp[1] == '/')
			roots[n++] = mp + 1;
	}
	if (loader_set_libraries(ui, roots, n))
		strlcpy_(S.libs, buf, sizeof(S.libs));
}

void storage_poll(struct ui *ui)
{
	char sig[512];

	if (!S.on || ui->now < S.next_poll)
		return;
	S.next_poll = ui->now + ST_POLL_MS;
	block_sig(sig, sizeof(sig));
	/* (not while a task runs: it refreshes at its end) */
	if (strcmp(sig, S.sig) && !S.refresh_job && !S.job) {
		int id;

		if (S.sig[0])
			LOGI("storage: disks changed (%s): refreshing the game libraries", sig);
		strlcpy_(S.sig, sig, sizeof(S.sig));
		id = job("refresh", NULL, NULL, UI_JOB_STORAGE);
		if (id > 0)
			S.refresh_job = id;
	}
	apply_libraries(ui);
}

void storage_page_opened(struct ui *ui)
{
	int id;

	(void)ui;
	if (!S.on || S.refresh_job || S.job)
		return;
	block_sig(S.sig, sizeof(S.sig));
	id = job("refresh", NULL, NULL, UI_JOB_STORAGE);
	if (id > 0)
		S.refresh_job = id;
}

/* ------------------------------------------------------------ the page */
static const char *step_text(const char *step)
{
	/* TRANSLATORS: storage task page, the step that runs */
	if (!strcmp(step, "system"))
		return _("Copying the system...");
	/* TRANSLATORS: storage task page, the step that runs */
	if (!strcmp(step, "verify"))
		return _("Checking the copy...");
	/* TRANSLATORS: storage task page, the step that runs */
	if (!strcmp(step, "data"))
		return _("Copying your settings and saves...");
	/* TRANSLATORS: storage task page, the step that runs */
	if (!strcmp(step, "games"))
		return _("Copying your games...");
	/* TRANSLATORS: storage task page, the step that runs */
	if (!strcmp(step, "bootloader"))
		return _("Writing the start-up files...");
	if (!strcmp(step, "covers") && S.covers_films)
		/* TRANSLATORS: task page: the posters and descriptions of the videos */
		return _("Getting posters and descriptions...");
	/* TRANSLATORS: storage task page, the step that runs */
	if (!strcmp(step, "covers"))
		return _("Downloading game covers...");
	/* TRANSLATORS: storage task page, the step that runs */
	return _("Preparing...");
}

static const char *reason_text(const char *r)
{
	if (!strcmp(r, "noemmc"))
		/* TRANSLATORS: storage task failed */
		return _("The internal storage was not found. Turn on Internal eMMC in Settings > Storage and "
			 "restart the console, then try again.");
	if (!strcmp(r, "nospace") && (S.kind == TASK_INSTALL || S.kind == TASK_INSTALL_KEEP))
		/* TRANSLATORS: storage task failed */
		return _("There is not enough room on the internal storage. Try again without copying the games.");
	if (!strcmp(r, "toosmall"))
		/* TRANSLATORS: storage task failed */
		return _("The internal storage is too small.");
	if (!strcmp(r, "verify") || !strcmp(r, "write") || !strcmp(r, "bootloader"))
		/* TRANSLATORS: storage task failed (write or read-back error) */
		return _("Writing to the disk failed: it may be faulty. The microSD card still works as before.");
	if (!strcmp(r, "busy"))
		/* TRANSLATORS: storage task failed */
		return _("The disk is in use. Restart the console and try again.");
	if (!strcmp(r, "network"))
		/* TRANSLATORS: game covers failed */
		return _("The cover server could not be reached. Check the WiFi connection (Settings > Network) "
			 "and try again later.");
	if (!strcmp(r, "clock") || !strcmp(r, "tls"))
		/* TRANSLATORS: game covers failed: HTTPS needs the right date */
		return _("The secure connection failed. Check the date and time (Settings > Date & time), then "
			 "try again.");
	if (!strcmp(r, "nospace"))
		/* TRANSLATORS: game covers failed */
		return _("The storage is full.");
	if (!strcmp(r, "notstarter"))
		/* TRANSLATORS: storage task failed */
		return _("This only works while the console is started by its SD starter card.");
	if (!strcmp(r, "notrsos"))
		/* TRANSLATORS: storage task failed */
		return _("This SD card does not hold RetroStoneOS.");
	if (!strcmp(r, "oldbootloader"))
		/* TRANSLATORS: storage task failed: the card's start-up files are from an older version */
		return _("This SD card's start-up files are too old to start the internal storage. Flash a new "
			 "RetroStoneOS card first, then try again. Nothing was changed.");
	/* TRANSLATORS: storage task failed (the reason is in the log) */
	return _("Something went wrong. Nothing was changed on the microSD card.");
}

static const char *task_title(void)
{
	switch (S.kind) {
	case TASK_INSTALL:
	case TASK_INSTALL_KEEP:
		/* TRANSLATORS: title of the page while RetroStoneOS is copied to the eMMC */
		return _("Install to internal storage");
	case TASK_SDGAMES:
		/* TRANSLATORS: title: the microSD becomes a card for games only */
		return _("SD card for games");
	case TASK_FORMAT_SD:
		/* TRANSLATORS: title */
		return _("Erase the SD card");
	case TASK_SDSTARTER:
		/* TRANSLATORS: title: the microSD keeps only the start-up files and the games */
		return _("SD starter card");
	case TASK_COVERS:
		if (S.covers_films)
			/* TRANSLATORS: title: the posters and descriptions of the videos, downloaded */
			return _("Posters and descriptions");
		/* TRANSLATORS: title: pictures of the game boxes, downloaded */
		return _("Game covers");
	case TASK_SDFULL:
		/* TRANSLATORS: title: the starter card becomes a full system again */
		return _("SD card system");
	default:
		/* TRANSLATORS: title */
		return _("Prepare the M.2 drive");
	}
}

static void task_text(char *out, size_t n)
{
	if (S.state == TS_RUNNING && S.kind == TASK_COVERS) {
		snprintf(out, n, "%s %d %%", step_text(S.step), S.pct);
		if (S.d2 > 0) {
			size_t l = strlen(out);

			snprintf(out + l, n - l, "\n\n");
			l = strlen(out);
			if (S.covers_films)
				/* TRANSLATORS: posters and descriptions: "12 of 30 videos" */
				snprintf(out + l, n - l, _("%d of %d videos"), S.d1, S.d2);
			else
				/* TRANSLATORS: game covers: "120 of 300 games" */
				snprintf(out + l, n - l, _("%d of %d games"), S.d1, S.d2);
		}
		return;
	}
	if (S.state == TS_RUNNING) {
		/* TRANSLATORS: storage task page: the step, then a warning */
		snprintf(out, n, "%s %d %%\n\n%s", step_text(S.step), S.pct,
			 _("Do not turn the console off."));
		return;
	}
	if (S.state == TS_FAILED) {
		strlcpy_(out, reason_text(S.reason), n);
		return;
	}
	switch (S.kind) {
	case TASK_INSTALL:
	case TASK_INSTALL_KEEP:
		/* TRANSLATORS: after the install to the eMMC: the starter card question */
		strlcpy_(out, _("RetroStoneOS is now on the internal storage.\n\nThe RetroStone2's processor cannot "
				"start from this internal storage by itself. Use this SD card as the starter card: it "
				"keeps its games and the start-up files, and the console then runs from the internal "
				"storage (keep the card in the slot)."), n);
		break;
	case TASK_SDFULL:
		/* TRANSLATORS: done: the starter card holds a full system again */
		strlcpy_(out, _("The SD card holds a full system again, with your current settings and saves. "
				"From the next start the console runs from the SD card; the internal storage keeps "
				"RetroStoneOS and its games appear as extra games."), n);
		break;
	case TASK_SDSTARTER:
		/* TRANSLATORS: done: the microSD is the starter card now */
		strlcpy_(out, _("This SD card is now the starter card. Keep it in the slot: from the next start, the "
				"console runs from the internal storage, and the card's games appear with the "
				"others."), n);
		break;
	case TASK_COVERS: {
		size_t l;

		if (S.covers_films)
			/* TRANSLATORS: posters and descriptions done: how many films were found */
			snprintf(out, n, _("Found for %d videos."), S.d1);
		else
			/* TRANSLATORS: game covers done: how many were found */
			snprintf(out, n, _("Covers found for %d games."), S.d1);
		if (S.d2 > 0 && S.covers_films) {
			l = strlen(out);
			snprintf(out + l, n - l, "\n\n");
			l = strlen(out);
			/* TRANSLATORS: posters and descriptions done: those not found, and how to pick
			 * them by hand ("Poster and description" is that menu item) */
			snprintf(out + l, n - l, _("%d not found. Press SELECT on a video, then Poster and description, "
						   "to choose its film yourself."), S.d2);
		} else if (S.d2 > 0) {
			l = strlen(out);
			snprintf(out + l, n - l, "\n\n");
			l = strlen(out);
			/* TRANSLATORS: game covers done: those not found, and how to pick them by hand */
			snprintf(out + l, n - l, _("%d not found (their file names do not match the libretro names; "
						   "arcade games need Skraper). Settings > Game lists > Choose "
						   "missing covers lets you pick them one by one."), S.d2);
		}
		if (S.d3 > 0) {
			l = strlen(out);
			snprintf(out + l, n - l, "\n");
			l = strlen(out);
			/* TRANSLATORS: game covers done */
			snprintf(out + l, n - l, _("%d could not be downloaded: try again later."), S.d3);
		}
		break;
	}
	case TASK_SDGAMES:
		/* TRANSLATORS: done: the microSD only holds games now */
		strlcpy_(out, _("The SD card is now a games card: its games appear with the others, and the "
				"console keeps starting from the internal storage."), n);
		break;
	default:
		/* TRANSLATORS: done: an erased disk ready for games */
		strlcpy_(out, _("Done. Copy games to its roms folder from a PC, or with Import games."), n);
		break;
	}
}

static void read_progress(void)
{
	FILE *f = fopen(ST_PROGRESS, "r");
	char a[24] = "", b[24] = "";

	if (!f)
		return;
	if (fscanf(f, "%23s %23s", a, b) == 2) {
		if (!strcmp(a, "error"))
			strlcpy_(S.reason, b, sizeof(S.reason));
		else {
			int x = 0, y = 0;
			char z[32] = "";

			S.pct = CLAMP(atoi(a), 0, 100);
			strlcpy_(S.step, b, sizeof(S.step));
			/* rsos-covers: "covers <done> <total> <system>",
			 * "done <found> <missing> <failed>" */
			if (fscanf(f, "%d %d %31s", &x, &y, z) >= 2) {
				S.d1 = x;
				S.d2 = y;
				S.d3 = atoi(z);
				strlcpy_(S.dsys, z, sizeof(S.dsys));
			}
		}
	}
	fclose(f);
}

/* The page's buttons once the task stopped; returns how many (1 or 2). */
static int done_buttons(const char **b0, const char **b1)
{
	*b1 = NULL;
	/* TRANSLATORS: storage task page button */
	*b0 = _("OK");
	if (S.state != TS_DONE)
		return 1;
	if (S.kind == TASK_INSTALL || S.kind == TASK_INSTALL_KEEP) {
		/* TRANSLATORS: install done: make the microSD the starter card */
		*b0 = _("Use as starter card");
		/* TRANSLATORS: install done: leave the microSD as it is */
		*b1 = _("Keep SD as it is");
		return 2;
	}
	if (S.kind == TASK_SDSTARTER || S.kind == TASK_SDFULL) {
		/* TRANSLATORS: storage task page button */
		*b0 = _("Restart now");
		/* TRANSLATORS: storage task page button: back to the menu */
		*b1 = _("Later");
		return 2;
	}
	return 1;
}

static void task_start(struct ui *ui, int kind);
static void sdstarter_ask(struct ui *ui);
static void cp_job_done(struct ui *ui, const struct hw_job_result *r);

static void task_render(struct ui *ui, struct screen *scr, struct gfx_surface *s)
{
	const struct menu_style *ms = &ui->ms;
	struct font *f = font_get(ms->font_path, ui_font_px(ui, ms->font_size));
	struct font *fb = font_get(ms->font_bold[0] ? ms->font_bold : NULL, ui_font_px(ui, ms->font_size * 1.15f));
	int W = ui->w, H = ui->h, pad = MAX(8, H / 30), w = W - 4 * pad, x = 2 * pad, y = pad * 2;
	int lh = font_height(f) * 3 / 2, bh = font_height(f) * 2, tlh = font_height(f) * 5 / 4;
	/* the buttons sit above the help bar, whatever the text's length */
	int by = H - bh - font_height(f) * 2 - pad;
	char text[1024];
	struct text_line lines[16];
	int n;
	static const struct help_prompt prompts[] = { { "leftright", N_("choose") }, { "a", N_("select") } };

	(void)scr;
	gfx_fill(s, 0, 0, W, H, 0xff000000u);
	gfx_fill(s, 0, 0, W, H, ms->bg);
	draw_text_box(ui, s, fb, task_title(), x, y, w, lh, AL_CENTER, ms->title);
	y += lh * 3 / 2;
	if (S.state == TS_RUNNING) {
		int bw = w - 2 * pad, fill = bw * S.pct / 100;

		gfx_fill_round(s, x + pad, y, bw, bh / 2, bh / 4, gfx_with_alpha(ms->text_dim, 60));
		if (fill > 0)
			gfx_fill_round(s, x + pad, y, MAX(fill, bh / 2), bh / 2, bh / 4, ms->selector);
		y += bh;
	}
	task_text(text, sizeof(text));
	n = font_wrap(f, text, w, lines, 16);
	for (int i = 0; i < n; i++)
		font_draw(s, f, x + (w - lines[i].width) / 2, font_baseline_in_box(f, y + i * tlh, tlh),
			  text + lines[i].start, lines[i].len, ms->text);
	y += MAX(n, 1) * tlh + pad;
	if (S.state == TS_RUNNING && S.kind == TASK_COVERS) {
		static const struct help_prompt bg[] = { { "b", N_("continue in the background") } };

		help_draw(ui, s, &ui->menu_help, bg, 1);
		return;
	}
	if (S.state == TS_RUNNING)
		return;
	y = MAX(y, MIN(by, H - bh - pad));
	{
		const char *b0, *b1;
		int nb = done_buttons(&b0, &b1);

		for (int i = 0; i < nb; i++) {
			bool sel = i == S.sel;
			int bx = x + pad + i * ((w - 2 * pad) / nb), bwid = (w - 2 * pad) / nb - pad / 2;

			gfx_fill_round(s, bx, y, bwid, bh, bh / 4, sel ? ms->selector : gfx_with_alpha(ms->text_dim, 50));
			draw_text_box(ui, s, f, i ? b1 : b0, bx, y, bwid, bh, AL_CENTER, sel ? ms->sel_text : ms->text);
		}
		help_draw(ui, s, &ui->menu_help, prompts, 2);
	}
}

static void task_button(struct ui *ui, struct screen *scr, enum input_btn b, enum input_nav_type t)
{
	const char *b0, *b1;
	bool two = done_buttons(&b0, &b1) == 2;

	(void)scr;
	if (t == IN_NAV_RELEASE)
		return;
	if (S.state == TS_RUNNING) {
		/* nothing stops a running task; the cover download can go on in
		 * the background (storage_job_done says when it is done) */
		if (S.kind == TASK_COVERS && b == IN_B && t == IN_NAV_PRESS) {
			LOGI("storage: covers continue in the background");
			ui_pop(ui);
			/* TRANSLATORS: toast: the cover download goes on while the player plays */
			ui_toastf(ui, "%s", S.covers_films ?
				  /* TRANSLATORS: toast: the download goes on while the player plays */
				  _("Posters and descriptions: downloading in the background") :
				  _("Game covers: downloading in the background"));
		}
		return;
	}
	if (b == IN_LEFT || b == IN_RIGHT) {
		S.sel = two ? !S.sel : 0;
		ui->dirty = true;
	} else if (b == IN_A && t == IN_NAV_PRESS) {
		bool first = two && S.sel == 0;
		int kind = S.kind, state = S.state;

		ui_pop(ui);
		if (kind == TASK_COVERS && state == TS_DONE) {
			ui_reload_games(ui, true);    /* the scan caches knew no covers */
			return;
		}
		if (first && (kind == TASK_INSTALL || kind == TASK_INSTALL_KEEP)) {
			/* never without the confirmation (CANCEL first) */
			sdstarter_ask(ui);
		} else if (first && (kind == TASK_SDSTARTER || kind == TASK_SDFULL)) {
			LOGI("storage: starter card ready: restarting (system on the eMMC)");
			ui_power(ui, UI_REBOOT);
		}
	} else if (b == IN_B && t == IN_NAV_PRESS) {
		bool reload = S.kind == TASK_COVERS && S.state == TS_DONE;

		ui_pop(ui);
		if (reload)
			ui_reload_games(ui, true);
	}
}

static bool task_update(struct ui *ui, struct screen *scr)
{
	int pct = S.pct;
	char step[24];

	(void)ui;
	(void)scr;
	if (S.state != TS_RUNNING)
		return false;
	strlcpy_(step, S.step, sizeof(step));
	read_progress();
	return pct != S.pct || strcmp(step, S.step);
}

static int task_timeout(struct ui *ui, struct screen *scr)
{
	(void)ui;
	(void)scr;
	return S.state == TS_RUNNING ? 250 : -1;
}

static void task_relayout(struct ui *ui, struct screen *scr)
{
	(void)ui;
	(void)scr;
}

static void task_destroy(struct ui *ui, struct screen *scr)
{
	(void)ui;
	if (S.task == scr)
		S.task = NULL;
	free(scr);
}

static void task_describe(struct ui *ui, struct screen *scr, char *buf, size_t n)
{
	static const char *const states[] = { "running", "done", "failed" };

	(void)ui;
	(void)scr;
	snprintf(buf, n, "storage-task:%d:%s %d %s %s", S.kind, states[S.state % 3], S.pct, S.step, S.reason);
}

static const struct screen_ops task_ops = {
	.button = task_button,
	.update = task_update,
	.render = task_render,
	.relayout = task_relayout,
	.destroy = task_destroy,
	.timeout = task_timeout,
	.opaque = true,
	.describe = task_describe,
};

static void task_page_open(struct ui *ui)
{
	struct screen *s;

	if (S.task)
		return;
	s = xcalloc(1, sizeof(*s));
	s->ops = &task_ops;
	if (ui_push(ui, s))
		S.task = s;
}

bool ui_storage_busy(const struct ui *ui)
{
	(void)ui;
	return S.job != 0;
}

static void task_start(struct ui *ui, int kind)
{
	const char *a1 = "install", *a2 = NULL, *a3 = NULL;
	int id;

	switch (kind) {
	case TASK_INSTALL:
		a2 = "--games";
		break;
	case TASK_INSTALL + 100:
		kind = TASK_INSTALL;    /* without the games */
		break;
	case TASK_INSTALL_KEEP:
		a2 = "--keep-data";
		break;
	case TASK_SDGAMES:
		a1 = "sd-games";
		break;
	case TASK_FORMAT_SD:
		a1 = "format";
		a2 = "sd";
		break;
	case TASK_SDSTARTER:
		a1 = "sd-starter";
		break;
	case TASK_SDFULL:
		a1 = "sd-full";
		break;
	default:
		a1 = "format";
		a2 = "m2";
		break;
	}
	if (S.job) {
		/* TRANSLATORS: a storage task or cover download is still running */
		message_open(ui, _("Please wait: another task is still running."));
		return;
	}
	unlink(ST_PROGRESS);
	if (kind == TASK_COVERS) {
		const char *argv[] = { COVERS_HELPER, "--kind", covers_kind(ui), "--cache", S.p_cache,
				       "--progress", ST_PROGRESS, "--missing", COVERS_MISSING,
				       S.covers_replace ? "--replace" : S.p_request, S.p_request, NULL };

		if (!S.covers_replace)
			argv[10] = NULL;
		S.covers_replace = false;
		id = hw_job_start(argv, UI_JOB_STORAGE_TASK);
		LOGI("storage: %s (covers)", COVERS_HELPER);
	} else {
		id = job(a1, a2, a3, UI_JOB_STORAGE_TASK);
	}
	if (id < 0) {
		/* TRANSLATORS: the storage helper could not be started */
		message_open(ui, _("This could not start."));
		return;
	}
	S.kind = kind;
	S.job = id;
	S.state = TS_RUNNING;
	S.pct = 0;
	S.sel = 0;
	S.d1 = S.d2 = S.d3 = 0;
	S.step[0] = S.reason[0] = 0;
	task_page_open(ui);
}

void storage_job_done(struct ui *ui, const struct hw_job_result *r)
{
	if (r->tag == UI_JOB_COVERPICK) {
		cp_job_done(ui, r);
		return;
	}
	if (r->tag == UI_JOB_STORAGE) {
		if (r->id == S.refresh_job)
			S.refresh_job = 0;
		if (S.overlay_job && r->status != 0)
			/* TRANSLATORS: Settings > Storage: the switch could not be saved */
			message_open(ui, _("The setting could not be saved."));
		S.overlay_job = false;
		read_status();
		apply_libraries(ui);
		ui->dirty = true;
		return;
	}
	if (r->tag != UI_JOB_STORAGE_TASK || r->id != S.job)
		return;
	S.job = 0;
	read_progress();
	read_status();
	if (r->status == 0) {
		S.state = TS_DONE;
		S.pct = 100;
		LOGI("storage: task %d done", S.kind);
	} else {
		S.state = TS_FAILED;
		if (!S.reason[0])
			strlcpy_(S.reason, "unknown", sizeof(S.reason));
		LOGW("storage: task %d failed (%d, %s): %s", S.kind, r->status, S.reason, r->out);
	}
	/* an install done: "Keep SD as it is" is preselected (the starter card
	 * asks again before it changes the card) */
	S.sel = S.state == TS_DONE && (S.kind == TASK_INSTALL || S.kind == TASK_INSTALL_KEEP) ? 1 : 0;
	apply_libraries(ui);
	if (S.kind == TASK_COVERS && !S.task) {
		char t[160];

		/* the lists take the covers at the next return to the carousel (no
		 * screen is pulled away); the scan caches knew no covers */
		for (int i = 0; i < systems_count(); i++)
			ui_invalidate_system(ui, systems_get(i)->name);
		ui->reload_pending = true;
		if (S.state == TS_DONE)
			/* TRANSLATORS: toast at the end of a cover download that ran in the background */
			snprintf(t, sizeof(t), S.covers_films ?
				 /* TRANSLATORS: toast at the end of a download that ran in the background */
				 _("Posters and descriptions: %d found, %d not found") :
				 _("Game covers: %d found, %d not found"), S.d1, S.d2);
		else
			snprintf(t, sizeof(t), "%s", reason_text(S.reason));
		ui_toast_long(ui, "%s", t);
	}
	ui->dirty = true;
}

/* ---------------------------------------------------------- the menu */
static void size_text(int mb, char *out, size_t n)
{
	i18n_format_size((uint64_t)mb * 1024 * 1024, out, n);
}

static const char *disk_state_text(const char *st)
{
	if (!strcmp(st, "rsos"))
		/* TRANSLATORS: what a disk holds (Settings > Storage) */
		return _("RetroStoneOS");
	if (!strcmp(st, "games"))
		/* TRANSLATORS: what a disk holds (Settings > Storage) */
		return _("games");
	if (!strcmp(st, "starter"))
		/* TRANSLATORS: what a disk holds: the start-up files and games (a starter card) */
		return _("starter + games");
	if (!strcmp(st, "bootable"))
		/* TRANSLATORS: what a disk holds: another system that can start the console */
		return _("another system");
	if (!strcmp(st, "empty"))
		/* TRANSLATORS: what a disk holds (Settings > Storage) */
		return _("empty");
	/* TRANSLATORS: what a disk holds: a format the console does not use */
	return _("not used");
}

void storage_menu_items(struct ui *ui, struct menu *m)
{
	struct menu_item *it;
	char a[32], b[96];
	bool emmc_ov = strstr(ui->cfg.storage_overlays, "emmc") != NULL;
	bool sata_ov = strstr(ui->cfg.storage_overlays, "sata") != NULL;
	const char *model;

	if (!S.on)
		return;
	read_status();
	status_text(g_menu_status, sizeof(g_menu_status));
	/* TRANSLATORS: Settings > Storage section header: which RetroStone2 this is */
	menu_add(m, MI_HEADER, 0, _("This console"));
	/* TRANSLATORS: Settings > Storage: RetroStone2 or RetroStone2 Pro (found at the first start) */
	it = menu_add(m, MI_INFO, ID_ST_MODEL, _("Model"));
	model = storage_model_name();
	/* TRANSLATORS: value of Model before the first start probed it */
	strlcpy_(it->value, model ? model : _("found at the next start"), sizeof(it->value));
	/* TRANSLATORS: Settings > Storage action: look for the eMMC again at the next start */
	menu_add(m, MI_ACTION, ID_ST_REDETECT, _("Detect the model again"));
	if (emmc_ov && !model_regular()) {
		/* TRANSLATORS: Settings > Storage section header: the Pro's built-in 16 GB eMMC */
		menu_add(m, MI_HEADER, 0, _("Internal storage"));
		if (booted_from_emmc()) {
			/* TRANSLATORS: Settings > Storage: the system runs from the eMMC */
			it = menu_add(m, MI_INFO, ID_ST_BOOTINFO, _("Started from"));
			size_text(S.st.emmc_mb, a, sizeof(a));
			if (S.st.starter)
				/* TRANSLATORS: Settings > Storage, Started from: the eMMC system, started by the SD starter card */
				strlcpy_(it->value, _("internal + SD starter card"), sizeof(it->value));
			else
				/* TRANSLATORS: "internal storage (15 GB)" */
				snprintf(it->value, sizeof(it->value), _("internal storage (%s)"), a);
		} else {
			/* TRANSLATORS: toggle: make the eMMC visible (needs a restart) */
			it = menu_add(m, MI_TOGGLE, ID_ST_EMMC, _("Internal eMMC"));
			it->on = has_overlay("emmc");
			it = menu_add(m, MI_ACTION, ID_ST_INSTALL,
				      !strcmp(S.st.emmc_state, "rsos") ?
				      /* TRANSLATORS: Settings > Storage action (the eMMC already has RetroStoneOS) */
				      _("Update internal storage") :
				      /* TRANSLATORS: Settings > Storage action: copy RetroStoneOS to the eMMC */
				      _("Install to internal storage"));
			if (S.st.emmc) {
				size_text(S.st.emmc_mb, a, sizeof(a));
				snprintf(it->value, sizeof(it->value), "%s, %s", a, disk_state_text(S.st.emmc_state));
			} else if (S.st.emmc_ctrl) {
				/* TRANSLATORS: value: the eMMC is switched on, but this unit has none (not a Pro) */
				strlcpy_(it->value, _("not fitted"), sizeof(it->value));
				it->disabled = true;
			} else {
				/* TRANSLATORS: value of "Install to internal storage" before the eMMC is on */
				strlcpy_(it->value, has_overlay("emmc") ? _("restart first") : _("turn on first"),
					 sizeof(it->value));
			}
			/* RetroStoneOS on the eMMC: this card can become its starter card */
			if (S.st.emmc && !strcmp(S.st.emmc_state, "rsos"))
				/* TRANSLATORS: Settings > Storage action: the SD card keeps only the start-up files and games */
				menu_add(m, MI_ACTION, ID_ST_SDSTARTER, _("Use this SD card as starter card"));
		}
	}
	if (booted_from_emmc() && S.st.sd_known) {
		/* TRANSLATORS: Settings > Storage section header: the card in the microSD slot */
		menu_add(m, MI_HEADER, 0, _("SD card"));
		it = menu_add(m, MI_INFO, ID_ST_SD, _("SD card"));
		if (!S.st.sd) {
			/* TRANSLATORS: value: no card in the slot */
			strlcpy_(it->value, _("none"), sizeof(it->value));
		} else {
			size_text(S.st.sd_mb, a, sizeof(a));
			snprintf(it->value, sizeof(it->value), "%s, %s", a, disk_state_text(S.st.sd_state));
			if (S.st.starter) {
				/* TRANSLATORS: Settings > Storage: the console needs the starter card to start */
				it = menu_add(m, MI_INFO, ID_ST_SDWARN, _("Keep it in: the console starts with it"));
				it->disabled = true;
			} else if (!strcmp(S.st.sd_state, "rsos") || !strcmp(S.st.sd_state, "bootable")) {
				/* TRANSLATORS: warning row: with this card in, the console starts from it */
				it = menu_add(m, MI_INFO, ID_ST_SDWARN, _("Starts the console instead"));
				it->disabled = true;
			}
			if (S.st.starter)
				/* TRANSLATORS: Settings > Storage action: undo the starter card */
				menu_add(m, MI_ACTION, ID_ST_SDFULL, _("Make this SD card a full system again"));
			else if (!strcmp(S.st.sd_state, "rsos"))
				/* TRANSLATORS: Settings > Storage action: keep the card's games, remove its system */
				menu_add(m, MI_ACTION, ID_ST_SDGAMES, _("Turn this SD card into a games card"));
			else if (strcmp(S.st.sd_state, "games") && strcmp(S.st.sd_state, "starter"))
				/* TRANSLATORS: Settings > Storage action: erase the card, then use it for games */
				menu_add(m, MI_ACTION, ID_ST_SDFORMAT, _("Erase it and use it for games"));
		}
	}
	if (sata_ov) {
		/* TRANSLATORS: Settings > Storage section header: the optional M.2 SSD */
		menu_add(m, MI_HEADER, 0, _("M.2 drive"));
		/* TRANSLATORS: toggle: make the M.2 slot work (needs a restart) */
		it = menu_add(m, MI_TOGGLE, ID_ST_SATA, _("M.2 SATA drive"));
		it->on = has_overlay("sata");
		if (S.st.sata) {
			it = menu_add(m, MI_INFO, ID_ST_M2, _("M.2 drive"));
			if (!S.st.m2) {
				/* TRANSLATORS: value: the M.2 slot is on, but no drive answers */
				strlcpy_(it->value, _("no drive found"), sizeof(it->value));
			} else {
				size_text(S.st.m2_mb, a, sizeof(a));
				snprintf(it->value, sizeof(it->value), "%s, %s", a, disk_state_text(S.st.m2_state));
				if (strcmp(S.st.m2_state, "games"))
					/* TRANSLATORS: Settings > Storage action: erase the M.2 drive for games */
					menu_add(m, MI_ACTION, ID_ST_M2FORMAT, _("Erase it and use it for games"));
			}
		}
	}
	/* games from one drive to another (the import screen, local source) */
	if (S.st.lib[0][0] || S.st.lib[1][0] || S.st.lib[2][0]) {
		/* TRANSLATORS: Settings > Storage section header: the drives that hold games */
		menu_add(m, MI_HEADER, 0, _("Game drives"));
		/* TRANSLATORS: Settings > Storage action: copy or move games from one drive to another */
		menu_add(m, MI_ACTION, ID_ST_MOVE, _("Move games between drives"));
	}
	/* free space of the other disks' libraries */
	for (int i = 0; i < 3; i++) {
		uint64_t fr, tot;
		char fa[32], ta[32];

		if (!S.st.lib[i][0] || !hw_storage(S.st.lib[i], &fr, &tot))
			continue;
		/* TRANSLATORS: Settings > Storage: free space of a game disk; %s: Internal storage, SD card, M.2 drive */
		snprintf(b, sizeof(b), _("Games on %s"), i == 0 ? _("internal storage") : i == 1 ? _("SD card") :
			 _("M.2 drive"));
		it = menu_add(m, MI_INFO, ID_ST_LIB0 + i, b);
		i18n_format_size(fr, fa, sizeof(fa));
		i18n_format_size(tot, ta, sizeof(ta));
		snprintf(it->value, sizeof(it->value), _("%s free of %s"), fa, ta);
	}
}

static void overlay_changed(struct ui *ui, int choice, void *user)
{
	(void)user;
	if (choice == 0)
		ui_power(ui, UI_REBOOT);
}

static void install_choice(struct ui *ui, int choice, void *user)
{
	bool keep_layout = user != NULL;

	if (keep_layout) {
		/* KEEP GAMES / ERASE / CANCEL */
		if (choice == 0)
			task_start(ui, TASK_INSTALL_KEEP);
		else if (choice == 1)
			task_start(ui, TASK_INSTALL);
		return;
	}
	/* WITH MY GAMES / WITHOUT / CANCEL */
	if (choice == 0)
		task_start(ui, TASK_INSTALL);
	else if (choice == 1)
		task_start(ui, TASK_INSTALL + 100);
}

static void confirm_task(struct ui *ui, int choice, void *user)
{
	if (choice == 1)
		task_start(ui, (int)(intptr_t)user);
}

static void sdstarter_ask(struct ui *ui)
{
	/* TRANSLATORS: dialog buttons, uppercase, short (CANCEL is selected) */
	const char *const buttons[] = { _("CANCEL"), _("CONTINUE"), NULL };

	/* TRANSLATORS: Settings > Storage > Use this SD card as starter card */
	dialog_select(dialog_open(ui, _("Make this SD card the starter card? It keeps its games and the "
					"start-up files; its own system is removed, and the console then "
					"runs from the internal storage. Keep the card in the slot. A "
					"freshly flashed card brings the SD system back."),
				  buttons, confirm_task, (void *)(intptr_t)TASK_SDSTARTER), 0);
}

static void install_ask(struct ui *ui)
{
	const struct power_status *bat = ui_battery(ui);
	struct screen *d;

	if (!S.st.emmc) {
		message_open(ui, has_overlay("emmc") ?
			     /* TRANSLATORS: Settings > Storage > Install: the eMMC switch is on, not applied yet */
			     _("Restart the console first: the internal storage appears after a restart.") :
			     /* TRANSLATORS: Settings > Storage > Install: the eMMC switch is off */
			     _("Turn on Internal eMMC above and restart the console first."));
		return;
	}
	if (bat && bat->battery_present && !bat->charger_online && bat->percent >= 0 && bat->percent < 30) {
		/* TRANSLATORS: Settings > Storage > Install */
		message_open(ui, _("Plug in the charger first (or charge the battery above 30 %)."));
		return;
	}
	if (!strcmp(S.st.emmc_state, "rsos")) {
		/* TRANSLATORS: dialog buttons, uppercase, short */
		const char *const buttons[] = { _("KEEP GAMES"), _("ERASE ALL"), _("CANCEL"), NULL };

		/* TRANSLATORS: Settings > Storage > Update internal storage */
		d = dialog_open(ui, _("The internal storage already has RetroStoneOS. Update its system with this one "
				      "and keep its games and saves, or erase everything on it and copy your settings, "
				      "saves and games from this SD card?"), buttons, install_choice, (void *)1);
	} else {
		/* TRANSLATORS: dialog buttons, uppercase, short */
		const char *const buttons[] = { _("WITH MY GAMES"), _("WITHOUT GAMES"), _("CANCEL"), NULL };
		char t[512];
		char a[32];

		size_text(S.st.emmc_mb, a, sizeof(a));
		/* TRANSLATORS: Settings > Storage > Install; %s: the eMMC's size ("15 GB") */
		snprintf(t, sizeof(t), _("Copy RetroStoneOS to the internal storage (%s), so the console starts "
					 "without the SD card? Everything on the internal storage is erased. Your "
					 "settings and saves come along, and your games too if you want. The SD card is "
					 "not changed."), a);
		d = dialog_open(ui, t, buttons, install_choice, NULL);
	}
	dialog_select(d, 2);
}

/* Move games between drives: the drives (the system disk's /data first).
 * Copies: a refresh while the dialog is open rewrites S.st.lib[]. */
static char g_move_roots[4][512];
static const char *g_move_labels[4];
static int g_move_n;

static void move_from_choice(struct ui *ui, int choice, void *user)
{
	(void)user;
	if (choice >= 0 && choice < g_move_n)
		import_open_drive(ui, g_move_roots[choice], g_move_labels[choice]);
}

static void move_ask(struct ui *ui)
{
	const char *buttons[6];
	int n = 0;

	read_status();
	strlcpy_(g_move_roots[n], ui->cfg.transfer && ui->cfg.transfer->data_root ?
		 ui->cfg.transfer->data_root : "/data", sizeof(g_move_roots[n]));
	g_move_labels[n++] = booted_from_emmc() ? _("Internal storage") : _("SD card");
	for (int i = 0; i < 3 && n < 4; i++) {
		if (!S.st.lib[i][0])
			continue;
		strlcpy_(g_move_roots[n], S.st.lib[i], sizeof(g_move_roots[n]));
		g_move_labels[n++] = i == 0 ? _("Internal storage") : i == 1 ? _("SD card") : _("M.2 drive");
	}
	g_move_n = n;
	for (int i = 0; i < n; i++)
		buttons[i] = g_move_labels[i];
	/* TRANSLATORS: dialog button, uppercase, short */
	buttons[n] = _("CANCEL");
	buttons[n + 1] = NULL;
	/* TRANSLATORS: Settings > Storage > Move games between drives: the source */
	dialog_select(dialog_open(ui, _("Copy or move games from which drive?"), buttons, move_from_choice, NULL), n);
}

bool storage_menu_item(struct ui *ui, struct menu *m, struct menu_item *it, int dir)
{
	(void)m;
	if (!S.on || it->id < ID_ST_EMMC || it->id > ID_ST_REDETECT)
		return false;
	switch (it->id) {
	case ID_ST_REDETECT:
		if (!dir) {
			/* TRANSLATORS: dialog buttons, uppercase, short */
			const char *const buttons[] = { _("RESTART NOW"), _("LATER"), NULL };

			if (job("redetect", NULL, NULL, UI_JOB_STORAGE) < 0) {
				message_open(ui, _("The setting could not be saved."));
				return true;
			}
			S.overlay_job = true;
			/* TRANSLATORS: Settings > Storage > Detect the model again */
			dialog_open(ui, _("The console looks for its internal storage at the next start, and shows the "
					  "options of the model it finds."), buttons, overlay_changed, NULL);
		}
		return true;
	case ID_ST_EMMC:
	case ID_ST_SATA: {
		/* TRANSLATORS: dialog buttons, uppercase, short */
		const char *const buttons[] = { _("RESTART NOW"), _("LATER"), NULL };

		if (job("overlay", it->id == ID_ST_EMMC ? "emmc" : "sata", it->on ? "on" : "off", UI_JOB_STORAGE) < 0) {
			it->on = !it->on;
			message_open(ui, _("The setting could not be saved."));
			return true;
		}
		S.overlay_job = true;
		dialog_open(ui, _("Restart required: the change applies at the next start."), buttons,
			    overlay_changed, NULL);
		return true;
	}
	case ID_ST_INSTALL:
		if (!dir)
			install_ask(ui);
		return true;
	case ID_ST_SDSTARTER:
		if (!dir)
			sdstarter_ask(ui);
		return true;
	case ID_ST_MOVE:
		if (!dir)
			move_ask(ui);
		return true;
	case ID_ST_SDFULL:
		if (!dir) {
			/* TRANSLATORS: dialog buttons, uppercase, short (CANCEL is selected) */
			const char *const buttons[] = { _("CANCEL"), _("CONTINUE"), NULL };

			/* TRANSLATORS: Settings > Storage > Make this SD card a full system again */
			dialog_select(dialog_open(ui, _("Put the system back on this SD card? The system that runs now "
							"and your current settings and saves are copied to it (its games "
							"stay). The console then starts from the SD card again; the "
							"internal storage keeps RetroStoneOS."),
						  buttons, confirm_task, (void *)(intptr_t)TASK_SDFULL), 0);
		}
		return true;
	case ID_ST_SDGAMES:
		if (!dir) {
			/* TRANSLATORS: dialog buttons, uppercase, short (CANCEL is selected) */
			const char *const buttons[] = { _("CANCEL"), _("CONTINUE"), NULL };

			/* TRANSLATORS: Settings > Storage > Turn this SD card into a games card */
			dialog_select(dialog_open(ui, _("Remove RetroStoneOS from this SD card and keep it for games? Its "
							"games stay on it and appear in the menu. Its settings and saves "
							"are not used any more. The console will no longer start from it."),
						  buttons, confirm_task, (void *)(intptr_t)TASK_SDGAMES), 0);
		}
		return true;
	case ID_ST_SDFORMAT:
	case ID_ST_M2FORMAT:
		if (!dir) {
			const char *const buttons[] = { _("CANCEL"), _("ERASE"), NULL };

			/* TRANSLATORS: Settings > Storage > Erase it and use it for games */
			dialog_select(dialog_open(ui, _("Erase everything on this drive and prepare it for games? This "
							"cannot be undone."), buttons, confirm_task,
						  (void *)(intptr_t)(it->id == ID_ST_SDFORMAT ? TASK_FORMAT_SD :
								      TASK_FORMAT_M2)), 0);
		}
		return true;
	default:
		return true;
	}
}

static void status_text(char *out, size_t n)
{
	FILE *f = fopen(ST_STATUS, "r");
	size_t k = 0;

	if (f) {
		k = fread(out, 1, n - 1, f);
		fclose(f);
	}
	out[k] = 0;
}

bool storage_menu_changed(void)
{
	char now[1024];

	if (!S.on)
		return false;
	status_text(now, sizeof(now));
	if (!strcmp(now, g_menu_status))
		return false;
	strlcpy_(g_menu_status, now, sizeof(g_menu_status));
	return true;
}

int storage_timeout(const struct ui *ui, int64_t now_ms)
{
	(void)ui;
	if (!S.on)
		return -1;
	return S.next_poll > now_ms ? (int)MIN(S.next_poll - now_ms, ST_POLL_MS) : 0;
}

/* ------------------------------------------- import destinations */
int storage_import_targets(struct ui *ui, const char **roots, const char **labels, int max)
{
	int n = 0;

	(void)ui;
	if (!S.on || max < 2)
		return 0;
	read_status();
	/* first the system disk's /data (NULL): where the console started from */
	roots[n] = NULL;
	labels[n++] = booted_from_emmc() ? _("Internal storage") : _("SD card");
	for (int i = 0; i < 3 && n < max; i++) {
		if (!S.st.lib[i][0])
			continue;
		roots[n] = S.st.lib[i];
		labels[n] = i == 0 ? _("Internal storage") : i == 1 ? _("SD card") : _("M.2 drive");
		n++;
	}
	return n > 1 ? n : 0;
}

/* ------------------------------------------------------- game covers */
static void covers_confirm(struct ui *ui, int choice, void *user)
{
	(void)user;
	if (choice == 1)
		task_start(ui, TASK_COVERS);
}

/* The request of the cover task: the games without a picture, and with
 * replace also those whose picture may be a download (a .jpg in media/covers:
 * rsos-covers looks into it and leaves the player's own and the chosen ones;
 * a .png there is the player's own); the videos without a poster, a
 * description or a length (they have no picture style: not with replace). films_only:
 * just those. The count of all of them, -1 if it cannot be written. */
static int covers_request(struct ui *ui, bool replace, bool films_only, int *nsys_out, int *nfilms_out)
{
	int n = 0, nsys = 0, nfilms = 0;
	FILE *f = fopen(S.p_request, "w");

	if (!f)
		return -1;
	for (int i = 0; i < ui->nsys; i++) {
		const struct sysent *se = &ui->sys[i];
		int before = n;

		if (se->is_collection || !se->games)
			continue;
		for (int j = 0; j < se->games->n; j++) {
			const struct game *g = &se->games->games[j];
			bool film = systems_is_movies(g->system);
			size_t lp, lr, li;

			/* the read-only built-in games */
			if (!g->path || !g->rel || !strncmp(g->path, "/usr/", 5) || (films_only && !film))
				continue;
			if (film) {
				if (replace || (g->image && g->desc && g->players))
					continue;
			} else if (g->image) {
				li = strlen(g->image);
				if (!replace || !strstr(g->image, "/media/covers/") || li < 4 ||
				    strcasecmp(g->image + li - 4, ".jpg"))
					continue;
			}
			lp = strlen(g->path);
			lr = strlen(g->rel);
			if (lr + 1 >= lp || strcmp(g->path + lp - lr, g->rel) || g->path[lp - lr - 1] != '/')
				continue;
			fprintf(f, "%s\t%.*s\t%s\n", systems_effective(g->system, g->path), (int)(lp - lr - 1), g->path, g->path);
			n++;
			nfilms += film;
		}
		nsys += n > before;
	}
	if (fclose(f) != 0)
		return -1;
	*nsys_out = nsys;
	*nfilms_out = nfilms;
	return n;
}

static void restyle_confirm(struct ui *ui, int choice, void *user)
{
	(void)user;
	if (choice == 1) {
		S.covers_replace = true;
		task_start(ui, TASK_COVERS);
	}
}

void covers_restyle(struct ui *ui)
{
	/* TRANSLATORS: dialog buttons, uppercase, short (LATER is selected) */
	const char *const buttons[] = { _("LATER"), _("DOWNLOAD"), NULL };
	char ip[64];
	int n, nsys = 0, nfilms = 0;

	if (access(COVERS_HELPER, X_OK) != 0 || S.job || !hw_has_ipv4(ip, sizeof(ip)))
		return;
	loader_complete_all(ui);
	n = covers_request(ui, true, false, &nsys, &nfilms);
	if (n <= 0)
		return;
	S.covers_films = false;
	/* TRANSLATORS: Settings > Game lists > Picture style was changed */
	dialog_select(dialog_open(ui, _("Download the pictures of your games again in this style? Pictures you "
					"added or chose yourself stay."), buttons, restyle_confirm, NULL), 0);
}

static void covers_ask(struct ui *ui, bool films_only)
{
	char ip[64], t[768];
	int n = 0, nsys = 0, nfilms = 0;

	if (S.job && S.kind == TASK_COVERS) {
		task_page_open(ui);      /* running in the background: show it */
		return;
	}

	if (access(COVERS_HELPER, X_OK) != 0) {
		/* TRANSLATORS: Settings > Game lists > Download game covers, on a system without the helper */
		message_open(ui, _("Cover downloads are not available on this system."));
		return;
	}
	if (!hw_has_ipv4(ip, sizeof(ip))) {
		/* TRANSLATORS: Settings > Game lists > Download game covers, without a network */
		message_open(ui, _("Connect to WiFi first (Settings > Network), then try again."));
		return;
	}
	loader_complete_all(ui);
	n = covers_request(ui, false, films_only, &nsys, &nfilms);
	if (n < 0) {
		message_open(ui, _("This could not start."));
		return;
	}
	S.covers_films = nfilms && nfilms == n;
	if (!n && films_only) {
		/* TRANSLATORS: a video's options > Get all posters and descriptions */
		message_open(ui, _("All your videos already have a poster and a description."));
		return;
	}
	if (!n) {
		/* TRANSLATORS: Settings > Game lists > Download game covers */
		message_open(ui, _("All your games already have a picture."));
		return;
	}
	{
		/* TRANSLATORS: dialog buttons, uppercase, short (CANCEL is selected) */
		const char *const buttons[] = { _("CANCEL"), _("DOWNLOAD"), NULL };

		if (S.covers_films)
			/* TRANSLATORS: the question before the posters and descriptions of %d videos are downloaded */
			snprintf(t, sizeof(t), _("Get posters and descriptions for %d videos from Wikipedia? The titles "
						 "in their file names are sent there. This can take a few minutes."), n);
		else
			/* TRANSLATORS: Settings > Game lists > Download game covers: %d games, %d systems; the
			 * picture style is Settings > Game lists > Picture style */
			snprintf(t, sizeof(t), _("Download pictures for %d games (%d systems) from the libretro thumbnail "
						 "server, as RetroArch does (style: %s)? Games that already have a "
						 "picture keep it. This can take a few minutes."), n - nfilms,
				 nsys - (nfilms > 0),
				 /* TRANSLATORS: a picture style, in a sentence and after a name in Choose cover */
				 strcmp(covers_kind(ui), "titles") ? _("box art") : _("title screen"));
		if (nfilms && !S.covers_films) {
			size_t l = strlen(t);

			/* TRANSLATORS: added to the question about the game covers when there are videos too */
			snprintf(t + l, sizeof(t) - l, _("\n\nAlso posters and descriptions for %d videos from Wikipedia: the "
							 "titles in their file names are sent there."), nfilms);
		}
		dialog_select(dialog_open(ui, t, buttons, covers_confirm, NULL), 0);
	}
}

void covers_start(struct ui *ui)
{
	covers_ask(ui, false);
}

void covers_start_films(struct ui *ui)
{
	covers_ask(ui, true);
}

/* ------------------------------------------------- multi-disc games */
struct disc {
	char key[1024];              /* folder + name without "(Disc N)" */
	char file[256];              /* the disc's file name */
	char base[256];              /* the .m3u's name, without .m3u */
	int num, of;                 /* "Disc 1 of 3": 1, 3 (of: 0 when it is not said) */
};

static int cmp_disc(const void *a, const void *b)
{
	const struct disc *x = a, *y = b;
	int c = strcmp(x->key, y->key);

	return c ? c : x->num - y->num;
}

/* The disc number of a file name and the name without it: "Name (USA) (Disc
 * 2).cue" -> "Name (USA)", also "[Disc 2]", "(Disk 2 of 3)", and as plain
 * words: "Name Disc 2.cue", "Name - CD2.chd", "Name_Disc_2 (USA).cue" ->
 * "Name", "Name (USA)". False when there is none (a word "Disc", "Disk" or
 * "CD" with a number, not at the start of the name). *of: the count, 0 when
 * the name does not say it. */
static bool disc_tag(const char *file, char *base, size_t n, int *num, int *of)
{
	const char *ext = strrchr(file, '.'), *tag = NULL, *after = NULL;
	size_t l;

	if (!ext)
		return false;
	for (const char *p = file + 1; p < ext && !tag; p++) {
		bool br = *p == '(' || *p == '[';
		const char *q = br ? p + 1 : p;
		size_t kw;
		int d, total = 0;

		/* plain words start after a space, a dash or an underscore */
		if (!br && p[-1] != ' ' && p[-1] != '-' && p[-1] != '_')
			continue;
		kw = !strncasecmp(q, "disc", 4) || !strncasecmp(q, "disk", 4) ? 4 : !strncasecmp(q, "cd", 2) ? 2 : 0;
		if (!kw)
			continue;
		q += kw;
		if (*q == ' ' || *q == '_')
			q++;
		if (!isdigit((unsigned char)*q))
			continue;
		d = atoi(q);
		while (isdigit((unsigned char)*q))
			q++;
		if ((!strncasecmp(q, " of ", 4) || !strncasecmp(q, "_of_", 4)) && isdigit((unsigned char)q[4])) {
			total = atoi(q + 4);
			for (q += 4; isdigit((unsigned char)*q); q++)
				;
		}
		if (br) {
			if (*q != ')' && *q != ']')
				continue;
			q++;
		} else if (q < ext && isalnum((unsigned char)*q)) {
			continue;                     /* "CD2X": not a disc */
		}
		*num = d;
		*of = total;
		tag = p;
		after = q;
	}
	if (!tag)
		return false;
	/* the base: before the tag (without its " ", "-", "_"), then whatever
	 * follows it up to the extension */
	l = (size_t)(tag - file);
	while (l && (file[l - 1] == ' ' || file[l - 1] == '-' || file[l - 1] == '_'))
		l--;
	snprintf(base, n, "%.*s", (int)l, file);
	if (after < ext) {
		size_t bl = strlen(base);

		snprintf(base + bl, n - bl, "%.*s", (int)(ext - after), after);
	}
	return l > 0;
}

/* Are these (sorted) the discs of one game? Numbered from 1, none missing:
 * "Demo Disc 1", "Demo Disc 2" and "Demo Disc 7" are three things that happen
 * to have a number, and a game without all its discs cannot be finished. */
static bool discs_complete(const struct disc *d, int n)
{
	if (d[0].num != 1 || d[n - 1].num < 2)
		return false;
	for (int i = 0; i < n; i++)
		if ((i && d[i].num > d[i - 1].num + 1) || d[i].of > d[n - 1].num)
			return false;
	return true;
}

void discs_group(struct ui *ui)
{
	struct disc *d = NULL;
	int n = 0, cap = 0, written = 0;
	char t[256];

	loader_complete_all(ui);
	for (int i = 0; i < ui->nsys; i++) {
		const struct sysent *se = &ui->sys[i];

		/* only where a core takes playlists: elsewhere the .m3u would hide
		 * the discs behind an entry that cannot start */
		if (se->is_collection || !se->games || !se->def || !systems_ext_ok(se->def->name, "m3u"))
			continue;
		for (int j = 0; j < se->games->n; j++) {
			const struct game *g = &se->games->games[j];
			const char *slash = g->path ? strrchr(g->path, '/') : NULL;
			const char *ext;
			char base[256];
			int num, of;

			if (!slash || !strncmp(g->path, "/usr/", 5))
				continue;
			ext = strrchr(slash, '.');
			if (ext && !strcasecmp(ext, ".m3u"))
				continue;
			if (!disc_tag(slash + 1, base, sizeof(base), &num, &of))
				continue;
			if (n == cap) {
				cap = cap ? cap * 2 : 64;
				d = xrealloc(d, sizeof(*d) * (size_t)cap);
			}
			snprintf(d[n].key, sizeof(d[n].key), "%.*s/%s", (int)(slash - g->path), g->path, base);
			strlcpy_(d[n].file, slash + 1, sizeof(d[n].file));
			strlcpy_(d[n].base, base, sizeof(d[n].base));
			d[n].num = num;
			d[n].of = of;
			n++;
		}
	}
	qsort(d, (size_t)n, sizeof(*d), cmp_disc);
	for (int i = 0; i < n;) {
		int j = i;
		char m3u[1100], tmp[1110];
		FILE *f;

		while (j < n && !strcmp(d[j].key, d[i].key))
			j++;
		snprintf(m3u, sizeof(m3u), "%s.m3u", d[i].key);
		snprintf(tmp, sizeof(tmp), "%s.tmp", m3u);
		/* all its discs, two at least, and never over an existing playlist; a
		 * temporary file, synced, then renamed: never a half-written
		 * playlist after a power cut */
		if (discs_complete(d + i, j - i) && access(m3u, F_OK) != 0 && (f = fopen(tmp, "w"))) {
			bool ok = true;

			for (int k = i; k < j; k++)
				ok = fprintf(f, "%s\n", d[k].file) > 0 && ok;
			ok = fflush(f) == 0 && ok;
			ok = fsync(fileno(f)) == 0 && ok;
			ok = fclose(f) == 0 && ok;
			if (ok && rename(tmp, m3u) == 0) {
				written++;
				LOGI("discs: %s (%d discs)", m3u, j - i);
			} else {
				LOGW("discs: cannot write %s: %s", m3u, strerror(errno));
				unlink(tmp);
			}
		}
		i = j;
	}
	free(d);
	if (!written) {
		/* TRANSLATORS: Settings > Game lists > Group multi-disc games: nothing to do */
		message_open(ui, _("No multi-disc game without a playlist was found."));
		return;
	}
	/* TRANSLATORS: Settings > Game lists > Group multi-disc games: %d playlists written */
	snprintf(t, sizeof(t), _("%d multi-disc games grouped: each is one entry now. Change discs in the "
				 "in-game menu (SELECT + X)."), written);
	ui_reload_games(ui, true);
	message_open(ui, t);
}

/* ---------------------------------------------------- memory speed */
/* The RetroStone2's DRAM clock (Settings > Power > Memory speed): the AXP209
 * register that U-Boot's SPL reads, through /usr/libexec/rsos/axpstamp
 * (RSOS_AXPSTAMP overrides it: previews). See its dram-* commands. */
static const char *axp_tool(void)
{
	const char *e = getenv("RSOS_AXPSTAMP");

	return e && *e ? e : "/usr/libexec/rsos/axpstamp";
}

bool memspeed_available(void)
{
	return access(axp_tool(), X_OK) == 0;
}

int memspeed_get(bool *failed, int *mhz)
{
	char cmd[300], state[24] = "", line[96] = "";
	int lvl = 0, clk = 0;
	FILE *p;

	*failed = false;
	*mhz = 0;
	snprintf(cmd, sizeof(cmd), "'%s' dram-get 2>/dev/null", axp_tool());
	p = popen(cmd, "r");
	if (!p)
		return -1;
	if (!fgets(line, sizeof(line), p) || sscanf(line, "%23s %d %d", state, &lvl, &clk) != 3) {
		pclose(p);
		return -1;
	}
	pclose(p);
	*mhz = clk;
	if (!strcmp(state, "failed")) {
		*failed = true;
		return 0;
	}
	return !strcmp(state, "normal") ? 0 : lvl;
}

int memspeed_set(int level)
{
	char arg[4];
	pid_t pid;
	int st = 0;

	snprintf(arg, sizeof(arg), "%d", level);
	pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0) {
		execl(axp_tool(), axp_tool(), "dram-set", arg, (char *)NULL);
		_exit(127);
	}
	if (waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st))
		return -1;
	LOGI("power: memory speed level %d requested (applies at the next start, as a trial)", level);
	return 0;
}

/* One game's cover (after Rename this game): the same task, a one-line
 * request. Quietly nothing without the helper or a network. */
bool covers_can_start(void)
{
	char ip[64];

	return access(COVERS_HELPER, X_OK) == 0 && !S.job && hw_has_ipv4(ip, sizeof(ip));
}

/* --------------------------------------------------------- Choose cover
 * A game's options > Choose cover: rsos-covers --suggest lists the names
 * closest to the game's file name (or to words typed in Search by name),
 * choosing one runs --get into <ROM folder>/media/covers/<stem>.jpg. Use my
 * own picture says where a picture of the player's own goes (a .png wins
 * over a download: games.c). Runs beside the cover task (its own job). For a
 * video the names are films on Wikipedia, and its details (.nfo) come and go
 * with the poster. */
#define CP_MAX 20
enum { ID_CP_SEARCH = 600, ID_CP_NONET, ID_CP_NONE, ID_CP_OWN, ID_CP_REMOVE, ID_CP0 = 620 };

static struct {
	struct menu *m;
	int job;
	bool getting, failed, typed, film;
	int get_row;
	char system[32], root[1024], path[1024], stem[256], name[96], query[96];
	int n;
	char kind[CP_MAX][8], names[CP_MAX][160];
} CP;

static void cp_file(const char *ext, char *out, size_t n)
{
	snprintf(out, n, "%s/media/covers/%s.%s", CP.root, CP.stem, ext);
}

static bool cp_has_picture(void)
{
	char f[1400];

	cp_file("png", f, sizeof(f));
	if (access(f, F_OK) == 0)
		return true;
	cp_file("jpg", f, sizeof(f));
	return access(f, F_OK) == 0;
}

/* The game's picture is new or gone: the loaded lists (the system's and the
 * collections') get it at once, the open game lists show it (relayout drops
 * their pictures); the scan cache is invalidated for the next load. Not
 * ui_reload_games(): it goes back to the carousel. */
static void cp_apply(struct ui *ui)
{
	char png[1400], jpg[1400], nfo[1400], name[256];
	const char *image = NULL;

	cp_file("png", png, sizeof(png));
	cp_file("jpg", jpg, sizeof(jpg));
	cp_file("nfo", nfo, sizeof(nfo));
	games_clean_name(CP.path, name, sizeof(name));
	if (access(png, F_OK) == 0)
		image = png;
	else if (access(jpg, F_OK) == 0)
		image = jpg;
	for (int i = 0; i < ui->nsys; i++) {
		struct gamelist *gl = ui->sys[i].games;

		for (int j = 0; gl && j < gl->n; j++)
			if (gl->games[j].path && !strcmp(gl->games[j].path, CP.path)) {
				struct game *g = &gl->games[j];

				g->image = image ? arena_strdup(&gl->arena, image) : NULL;
				if (CP.film) {
					g->desc = g->genre = g->developer = g->players = NULL;
					g->rating = -1;
					g->releasedate = 0;
					g->name = arena_strdup(&gl->arena, name);
					if (access(nfo, F_OK) == 0)
						games_film_info(&gl->arena, g, nfo);
				}
				/* a list that had no picture: the detailed view the next
				 * time it opens (an open one keeps its view) */
				gl->has_media |= image != NULL;
			}
	}
	for (int k = 0; k < ui->nstack; k++)
		if (ui->stack[k]->kind == SCR_GLVIEW && CP.film)
			glview_refresh(ui, ui->stack[k]);      /* its name changed: sorted again */
		else if (ui->stack[k]->kind == SCR_GLVIEW && ui->stack[k]->ops->relayout)
			ui->stack[k]->ops->relayout(ui, ui->stack[k]);
	ui_invalidate_system(ui, CP.system);
	ui->dirty = true;
}

static void cp_start(struct ui *ui, const char *mode, const char *kind, const char *arg)
{
	char out[1400];
	const char *argv[] = { COVERS_HELPER, "--kind", kind, "--cache", S.p_cache, mode, CP.system, arg,
			       out, NULL };

	(void)ui;
	if (CP.job)
		return;
	if (!strcmp(mode, "--get"))
		cp_file("jpg", out, sizeof(out));
	else
		strlcpy_(out, S.p_suggest, sizeof(out));
	CP.job = hw_job_start(argv, UI_JOB_COVERPICK);
	if (CP.job < 0) {
		CP.job = 0;
		CP.failed = true;
		return;
	}
	CP.getting = !strcmp(mode, "--get");
	if (!CP.getting)
		CP.failed = false;
}

static void cp_build(struct ui *ui, struct menu *m)
{
	struct menu_item *it;
	int cursor = m->cursor;
	char ip[64], t[160];
	bool net = hw_has_ipv4(ip, sizeof(ip));

	m->n = 0;
	/* TRANSLATORS: a game's Choose cover: type words to look for */
	it = menu_add(m, MI_ACTION, ID_CP_SEARCH, _("Search by name..."));
	if (CP.job && !CP.getting)
		/* TRANSLATORS: Choose cover: the search runs */
		strlcpy_(it->value, _("searching..."), sizeof(it->value));
	else if (CP.failed)
		strlcpy_(it->value, _("failed"), sizeof(it->value));
	if (!net) {
		/* TRANSLATORS: Choose cover without a network */
		it = menu_add(m, MI_INFO, ID_CP_NONET, _("Connect to WiFi to search"));
		it->disabled = true;
	} else if (CP.n) {
		if (CP.typed) {
			/* TRANSLATORS: Choose cover: section header; %s: the words typed */
			snprintf(t, sizeof(t), _("Found for \"%s\""), CP.query);
			menu_add(m, MI_HEADER, 0, t);
		} else {
			/* TRANSLATORS: Choose cover: section header: the names that look like the game's */
			menu_add(m, MI_HEADER, 0, _("Closest names"));
		}
		for (int i = 0; i < CP.n; i++) {
			it = menu_add(m, MI_ACTION, ID_CP0 + i, CP.names[i]);
			if (CP.getting && CP.get_row == i)
				/* TRANSLATORS: Choose cover: this picture is being downloaded */
				strlcpy_(it->value, _("downloading..."), sizeof(it->value));
			else if (!CP.film && strcmp(CP.kind[i], covers_kind(ui)))
				/* a name that only the other style has */
				strlcpy_(it->value, strcmp(CP.kind[i], "titles") ? _("box art") : _("title screen"),
					 sizeof(it->value));
		}
	} else if (!CP.job) {
		/* TRANSLATORS: Choose cover: the search found nothing close */
		it = menu_add(m, MI_INFO, ID_CP_NONE, _("Nothing similar found"));
		it->disabled = true;
	}
	/* TRANSLATORS: Choose cover: section header */
	menu_add(m, MI_HEADER, 0, _("Other"));
	/* TRANSLATORS: Choose cover: how to use a picture of your own */
	menu_add(m, MI_ACTION, ID_CP_OWN, _("Use my own picture..."));
	if (cp_has_picture())
		menu_add(m, MI_ACTION, ID_CP_REMOVE, CP.film ?
			 /* TRANSLATORS: a video's Poster and description: delete them */
			 _("Remove the poster and description") :
			 /* TRANSLATORS: Choose cover: delete this game's picture */
			 _("Remove the picture"));
	m->cursor = cursor < m->n ? cursor : m->n - 1;
	if (m->cursor < 0)
		m->cursor = 0;
	while (m->cursor < m->n - 1 && (m->items[m->cursor].type == MI_HEADER || m->items[m->cursor].disabled))
		m->cursor++;
}

static void cp_read(void)
{
	FILE *f = fopen(S.p_suggest, "r");
	char line[256];

	CP.n = 0;
	if (!f)
		return;
	while (CP.n < CP_MAX && fgets(line, sizeof(line), f)) {
		char *tab = strchr(line, '\t');

		line[strcspn(line, "\r\n")] = 0;
		if (!tab || !tab[1])
			continue;
		*tab = 0;
		strlcpy_(CP.kind[CP.n], line, sizeof(CP.kind[CP.n]));
		strlcpy_(CP.names[CP.n], tab + 1, sizeof(CP.names[CP.n]));
		CP.n++;
	}
	fclose(f);
}

static void cp_search_done(struct ui *ui, const char *text, bool ok, void *user)
{
	(void)user;
	if (!ok || !text[0] || CP.job)
		return;
	strlcpy_(CP.query, text, sizeof(CP.query));
	CP.typed = true;
	CP.n = 0;
	cp_start(ui, "--suggest", covers_kind(ui), text);
	if (CP.m)
		cp_build(ui, CP.m);
}

static void cp_remove_answer(struct ui *ui, int choice, void *user)
{
	char f[1400];

	(void)user;
	if (choice != 1)
		return;
	cp_file("jpg", f, sizeof(f));
	unlink(f);
	cp_file("png", f, sizeof(f));
	unlink(f);
	if (CP.film) {
		cp_file("nfo", f, sizeof(f));
		unlink(f);
	}
	cp_apply(ui);
	/* TRANSLATORS: toast after Choose cover > Remove the picture */
	ui_toastf(ui, "%s", _("Picture removed"));
	if (CP.m)
		cp_build(ui, CP.m);
}

/* where the player's own picture goes, as the player sees the drives */
static void cp_own_path(char *out, size_t n)
{
	static const struct {
		const char *prefix, *label;
	} where[] = {
		{ "/data/", "RETROSTONE/" },
		/* TRANSLATORS: Choose cover > Use my own picture: the drives */
		{ "/run/rsos/media/emmc/", N_("internal storage: ") },
		{ "/run/rsos/media/sd/", N_("SD card: ") },
		{ "/run/rsos/media/m2/", N_("M.2 drive: ") },
	};

	for (size_t i = 0; i < ARRAY_SIZE(where); i++) {
		size_t l = strlen(where[i].prefix);

		if (!strncmp(CP.root, where[i].prefix, l)) {
			snprintf(out, n, "%s%s/media/covers/", i ? _(where[i].label) : where[i].label, CP.root + l);
			return;
		}
	}
	snprintf(out, n, "%s/media/covers/", CP.root);
}

static void cp_item(struct ui *ui, struct menu *m, struct menu_item *it, int dir)
{
	(void)m;
	if (dir)
		return;
	if (it->id == ID_CP_SEARCH) {
		osk_open(ui, CP.film ?
			 /* TRANSLATORS: a video's Poster and description > Search by name: keyboard title */
			 _("Search films") :
			 /* TRANSLATORS: Choose cover > Search by name: keyboard title */
			 _("Search covers"), CP.typed ? CP.query : CP.name, false, cp_search_done, NULL);
	} else if (it->id == ID_CP_OWN) {
		char where[1200], t[1600];

		cp_own_path(where, sizeof(where));
		/* TRANSLATORS: Choose cover > Use my own picture; %s: the file name, then the folder */
		snprintf(t, sizeof(t), _("Copy a picture (PNG, or JPG) named\n%s.png\ninto\n%s\nfrom a computer. "
					 "It is shown instead of a downloaded one; 640 x 480 looks like the "
					 "RetroStone games."), CP.stem, where);
		message_open(ui, t);
	} else if (it->id == ID_CP_REMOVE) {
		/* TRANSLATORS: dialog buttons, uppercase, short (CANCEL is selected) */
		const char *const buttons[] = { _("CANCEL"), _("REMOVE"), NULL };

		dialog_select(dialog_open(ui, CP.film ?
					  /* TRANSLATORS: a video's Poster and description > Remove */
					  _("Remove this video's poster and description?") :
					  /* TRANSLATORS: Choose cover > Remove the picture */
					  _("Remove this game's picture?"), buttons, cp_remove_answer, NULL), 0);
	} else if (it->id >= ID_CP0 && it->id < ID_CP0 + CP.n && !CP.job) {
		int i = it->id - ID_CP0;

		CP.get_row = i;
		cp_start(ui, "--get", CP.kind[i], CP.names[i]);
		cp_build(ui, m);
	}
}

static void cp_destroy(struct ui *ui, struct menu *m)
{
	(void)ui;
	if (CP.m == m)
		CP.m = NULL;
}

static void cp_job_done(struct ui *ui, const struct hw_job_result *r)
{
	bool getting = CP.getting;

	CP.job = 0;
	CP.getting = false;
	if (getting) {
		if (r->status == 0) {
			cp_apply(ui);
			ui_toastf(ui, "%s", CP.film ?
				  /* TRANSLATORS: toast after choosing a film in a video's Poster and description */
				  _("Poster and description saved") :
				  /* TRANSLATORS: toast after choosing a picture in Choose cover */
				  _("Picture saved"));
		} else if (strstr(r->out, "error nospace")) {
			ui_toastf(ui, "%s", _("The storage is full."));
		} else {
			/* TRANSLATORS: Choose cover: the download failed */
			ui_toastf(ui, "%s", _("The picture could not be downloaded."));
		}
	} else {
		CP.failed = r->status != 0;
		if (CP.failed)
			LOGW("covers: suggest: %s", r->out);
		cp_read();
	}
	if (CP.m)
		cp_build(ui, CP.m);
}

void cover_choose(struct ui *ui, const char *system, const char *root, const char *path, const char *name)
{
	const char *base = strrchr(path, '/');
	char *dot;
	struct menu *m;
	char ip[64];

	if (CP.job) {
		message_open(ui, _("Please wait: another task is still running."));
		return;
	}
	memset(&CP, 0, sizeof(CP));
	strlcpy_(CP.system, system, sizeof(CP.system));
	CP.film = systems_is_movies(system);
	strlcpy_(CP.root, root, sizeof(CP.root));
	strlcpy_(CP.path, path, sizeof(CP.path));
	strlcpy_(CP.name, name ? name : "", sizeof(CP.name));
	strlcpy_(CP.stem, base ? base + 1 : path, sizeof(CP.stem));
	dot = strrchr(CP.stem, '.');
	if (dot && dot != CP.stem)
		*dot = 0;
	m = menu_new(ui, CP.film ?
		     /* TRANSLATORS: a video's options, and the title of its menu: choose the film whose
		      * poster and description the video gets */
		     _("Poster and description") :
		     /* TRANSLATORS: menu title: the pictures for one game */
		     _("Choose cover"), K_COVERS);
	if (!m)
		return;
	CP.m = m;
	if (access(COVERS_HELPER, X_OK) == 0 && hw_has_ipv4(ip, sizeof(ip)))
		cp_start(ui, "--suggest", covers_kind(ui), CP.stem);
	cp_build(ui, m);
	m->on_item = cp_item;
	m->on_destroy = cp_destroy;
	menu_open(ui, m);
}

void cover_choose_game(struct ui *ui, const struct game *g)
{
	char root[1024];
	size_t lp, lr;

	if (!g->path || !g->rel)
		return;
	lp = strlen(g->path);
	lr = strlen(g->rel);
	if (lr + 1 >= lp || g->path[lp - lr - 1] != '/')
		return;
	snprintf(root, sizeof(root), "%.*s", (int)(lp - lr - 1), g->path);
	cover_choose(ui, systems_effective(g->system, g->path), root, g->path, g->name);
}

/* ------------------------------------------- Games without a picture
 * Settings > Game lists > Choose missing covers: the games without a
 * picture (copied: the lists may be reloaded meanwhile), each opening Choose
 * cover; a game that got one is ticked. */
#define ML_MAX 90

struct ml_game {
	char system[32], root[512], path[1024], name[96];
};

static struct {
	struct ml_game *g;
	int n;
} ML;

static void ml_refresh(struct ui *ui, struct menu *m)
{
	(void)ui;
	for (int i = 0; i < ML.n; i++) {
		struct menu_item *it = menu_find(m, 700 + i);
		const char *base = strrchr(ML.g[i].path, '/');
		char stem[256], f[1400], *dot;
		bool has;

		if (!it)
			continue;
		strlcpy_(stem, base ? base + 1 : ML.g[i].path, sizeof(stem));
		dot = strrchr(stem, '.');
		if (dot && dot != stem)
			*dot = 0;
		snprintf(f, sizeof(f), "%s/media/covers/%s.png", ML.g[i].root, stem);
		has = access(f, F_OK) == 0;
		snprintf(f, sizeof(f), "%s/media/covers/%s.jpg", ML.g[i].root, stem);
		has = has || access(f, F_OK) == 0;
		snprintf(it->value, sizeof(it->value), "%s%s", has ? "\xe2\x9c\x93 " : "", ML.g[i].system);
	}
}

static void ml_item(struct ui *ui, struct menu *m, struct menu_item *it, int dir)
{
	(void)m;
	if (!dir && it->id >= 700 && it->id < 700 + ML.n) {
		const struct ml_game *g = &ML.g[it->id - 700];

		cover_choose(ui, g->system, g->root, g->path, g->name);
	}
}

static void ml_destroy(struct ui *ui, struct menu *m)
{
	(void)ui;
	(void)m;
	free(ML.g);
	ML.g = NULL;
	ML.n = 0;
}

void covers_missing_open(struct ui *ui)
{
	struct menu *m;
	int more = 0;

	loader_complete_all(ui);
	free(ML.g);
	ML.g = xcalloc(ML_MAX, sizeof(*ML.g));
	ML.n = 0;
	for (int i = 0; i < ui->nsys; i++) {
		const struct sysent *se = &ui->sys[i];

		if (se->is_collection || !se->games)
			continue;
		for (int j = 0; j < se->games->n; j++) {
			const struct game *g = &se->games->games[j];
			size_t lp, lr;

			if (g->image || !g->path || !g->rel || !strncmp(g->path, "/usr/", 5))
				continue;
			lp = strlen(g->path);
			lr = strlen(g->rel);
			if (lr + 1 >= lp || g->path[lp - lr - 1] != '/')
				continue;
			if (ML.n == ML_MAX) {
				more++;
				continue;
			}
			strlcpy_(ML.g[ML.n].system, systems_effective(g->system, g->path), sizeof(ML.g[ML.n].system));
			snprintf(ML.g[ML.n].root, sizeof(ML.g[ML.n].root), "%.*s", (int)(lp - lr - 1), g->path);
			strlcpy_(ML.g[ML.n].path, g->path, sizeof(ML.g[ML.n].path));
			strlcpy_(ML.g[ML.n].name, g->name ? g->name : g->rel, sizeof(ML.g[ML.n].name));
			ML.n++;
		}
	}
	if (!ML.n) {
		ml_destroy(ui, NULL);
		message_open(ui, _("All your games already have a picture."));
		return;
	}
	/* TRANSLATORS: menu title: Settings > Game lists > Choose missing covers */
	m = menu_new(ui, _("Games without a picture"), K_COVERS);
	if (!m) {
		ml_destroy(ui, NULL);
		return;
	}
	for (int i = 0; i < ML.n; i++)
		menu_add(m, MI_ACTION, 700 + i, ML.g[i].name);
	if (more) {
		struct menu_item *it;
		char t[96];

		/* TRANSLATORS: Choose missing covers: the list shows 90 games; %d more are not shown */
		snprintf(t, sizeof(t), _("%d more (give these a picture first)"), more);
		it = menu_add(m, MI_INFO, 0, t);
		it->disabled = true;
	}
	ml_refresh(ui, m);
	m->on_item = ml_item;
	m->on_refresh = ml_refresh;
	m->on_destroy = ml_destroy;
	m->refresh_every = 1000;
	menu_open(ui, m);
}

void covers_start_one(struct ui *ui, const char *system, const char *root, const char *path)
{
	FILE *f;

	if (!covers_can_start())
		return;
	f = fopen(S.p_request, "w");
	if (!f)
		return;
	fprintf(f, "%s\t%s\t%s\n", system, root, path);
	fclose(f);
	S.covers_films = systems_is_movies(system);
	task_start(ui, TASK_COVERS);
}
