/* steam.c - see steam.h. */
#include "steam.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#include "picture.h"

#define NAME "RetroStone2"
#define FIND_AGAIN_MS 1000
#define PAIR_MS 180000           /* somebody has to walk to the PC */
#define START_MS 45000           /* Steam opens Big Picture or a game first */
#define GONE_MS 9000             /* no answer for so long: the PC is off */
#define PCS 16

/* What the callbacks have to say; they run inside IHS_ClientUpdate(). */
struct job {
	struct steam *s;
	struct steam_pc *pc;     /* found: the list; else the one we talk to */
	int n, max;
	const char *want;
	bool done, ok, coded;
	int auth, stream;        /* results, -100 = none */
	uint64_t account;
	struct steam_ticket *ticket;
};

/* ------------------------------------------------------------- files */

static void hex(char *out, const uint8_t *in, size_t n)
{
	for (size_t i = 0; i < n; i++)
		sprintf(out + 2 * i, "%02x", in[i]);
}

static bool unhex(uint8_t *out, const char *in, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		unsigned v;

		if (sscanf(in + 2 * i, "%2x", &v) != 1)
			return false;
		out[i] = (uint8_t)v;
	}
	return true;
}

/* One line: a number and a key. Written beside and moved, only for root. */
static int line_save(const struct steam *s, const char *name, uint64_t id, const uint8_t *key, const char *note)
{
	char path[300], tmp[310], k[65];
	FILE *f;
	int fd, bad;

	snprintf(path, sizeof(path), "%s/%s", s->dir, name);
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0)
		return -errno;
	f = fdopen(fd, "w");
	if (!f) {
		close(fd);
		return -ENOMEM;
	}
	hex(k, key, 32);
	fprintf(f, "%016" PRIx64 " %s %s\n", id, k, note);
	memset(k, 0, sizeof(k));
	bad = fflush(f) || fsync(fd);
	bad |= fclose(f);
	if (bad || rename(tmp, path) < 0) {
		int e = errno ? errno : EIO;

		unlink(tmp);
		return -e;
	}
	return 0;
}

/* note (64 letters at most, may be NULL): what line_save() was given. */
static bool line_load(const struct steam *s, const char *name, uint64_t *id, uint8_t *key, char *note)
{
	char path[300], line[256] = "", k[65] = "";
	bool ok;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", s->dir, name);
	f = fopen(path, "re");
	if (!f)
		return false;
	ok = fgets(line, sizeof(line), f) && sscanf(line, "%16" SCNx64 " %64s", id, k) == 2 && strlen(k) == 64 &&
	     unhex(key, k, 32);
	fclose(f);
	if (ok && note) {
		int at = 16 + 1 + 64 + 1;

		line[strcspn(line, "\n")] = 0;
		snprintf(note, 65, "%.64s", (int)strlen(line) > at ? line + at : "?");
	}
	memset(line, 0, sizeof(line));
	memset(k, 0, sizeof(k));
	return ok;
}

static void pc_file(char *out, size_t n, uint64_t id)
{
	snprintf(out, n, "pc-%016" PRIx64, id);
}

static void pc_save(struct steam *s, const IHS_HostInfo *h, uint64_t account, const uint8_t *key)
{
	char name[40], note[65];
	size_t i;
	int r;

	pc_file(name, sizeof(name), h->clientId);
	for (i = 0; h->hostname[i] && i < sizeof(note) - 1; i++)
		note[i] = h->hostname[i] < ' ' ? '_' : h->hostname[i];
	note[i] = 0;
	r = line_save(s, name, account, key, note);
	if (r < 0)
		fprintf(stderr, "steam: the key for %s was not saved: %s\n", h->hostname, strerror(-r));
}

/* --------------------------------------------------------- callbacks */

static void log_line(IHS_LogLevel level, const char *tag, const char *msg)
{
	if (level <= IHS_LogLevelWarn)
		fprintf(stderr, "steam: %s: %s\n", tag, msg);
}

static void log_all(IHS_LogLevel level, const char *tag, const char *msg)
{
	if (level <= IHS_LogLevelDebug)
		fprintf(stderr, "steam: %s %s: %s\n", IHS_LogLevelName(level), tag, msg);
}

static void addr_text(const IHS_HostInfo *h, char *out, size_t n)
{
	char *a = IHS_IPAddressToString(&h->address.ip);

	snprintf(out, n, "%s", a ? a : "?");
	free(a);
}

static void on_found(IHS_Client *cl, const IHS_HostInfo *h, void *ctx)
{
	struct steam *s = ctx;
	struct job *j = s->job;
	struct steam_pc *p;
	uint8_t key[32];
	uint64_t account;
	char addr[64], file[40];
	int i;

	(void)cl;
	if (!j || !j->want || j->done)
		return;
	addr_text(h, addr, sizeof(addr));
	if (*j->want && strcasecmp(j->want, h->hostname) && strcmp(j->want, addr))
		return;
	for (i = 0; i < j->n && j->pc[i].info.clientId != h->clientId; i++)
		;
	if (i == j->max)
		return;
	p = &j->pc[i];
	p->info = *h;
	snprintf(p->addr, sizeof(p->addr), "%s", addr);
	pc_file(file, sizeof(file), h->clientId);
	p->paired = line_load(s, file, &account, key, NULL);
	p->seen = mono_us();
	memset(key, 0, sizeof(key));
	if (i == j->n)
		j->n++;
	if (*j->want)
		j->done = true;
}

/* The key comes before the "all right": it must not be lost after it. */
static void on_key(IHS_Client *cl, const IHS_HostInfo *h, uint64_t account, const uint8_t key[32], void *ctx)
{
	struct steam *s = ctx;
	struct job *j = s->job;

	(void)cl;
	if (!j || !j->pc)
		return;
	j->account = account;
	/* the number of the PC we asked, whatever the answer says */
	(void)h;
	pc_save(s, &j->pc->info, account, key);
	j->pc->paired = true;
}

static void on_paired(IHS_Client *cl, const IHS_HostInfo *h, uint64_t account, void *ctx)
{
	struct job *j = ((struct steam *)ctx)->job;

	(void)cl;
	(void)h;
	if (!j)
		return;
	j->account = account;
	if (!j->ticket)
		j->ok = j->done = true;
}

static void on_not_paired(IHS_Client *cl, const IHS_HostInfo *h, IHS_AuthorizationResult r, void *ctx)
{
	struct job *j = ((struct steam *)ctx)->job;

	(void)cl;
	(void)h;
	if (!j)
		return;
	j->auth = r;
	j->done = true;
}

/* Steam does not know us: the library made a code (NULL: it was right). */
static void on_code(IHS_Client *cl, const IHS_HostInfo *h, const char *code, uint64_t account, void *ctx)
{
	struct steam *s = ctx;
	struct job *j = s->job;

	(void)cl;
	(void)h;
	(void)account;
	if (!j)
		return;
	j->coded = code != NULL;
	if (s->code)
		s->code(code, j->pc, s->user);
}

static void on_ticket(IHS_Client *cl, const IHS_HostInfo *h, const IHS_SocketAddress *a, const uint8_t *key, size_t n,
		      void *ctx)
{
	struct job *j = ((struct steam *)ctx)->job;

	(void)h;
	if (!j || !j->ticket || j->done)
		return;
	j->done = true;
	if (n > sizeof(j->ticket->session.sessionKey) || !a->port) {
		j->stream = IHS_StreamingFailed;
		return;
	}
	j->ticket->session.address = *a;
	j->ticket->session.sessionKeyLen = n;
	memcpy(j->ticket->session.sessionKey, key, n);
	IHS_ClientGetSecretKey(cl, j->ticket->key);
	j->ok = true;
}

static void on_refused(IHS_Client *cl, const IHS_HostInfo *h, IHS_StreamingResult r, void *ctx)
{
	struct job *j = ((struct steam *)ctx)->job;

	(void)cl;
	(void)h;
	if (!j)
		return;
	j->stream = r;
	j->done = true;
}

static const IHS_ClientDiscoveryCallbacks found_cb = { .discovered = on_found };
static const IHS_ClientAuthorizationCallbacks pair_cb = { .success = on_paired, .failed = on_not_paired, .persist = on_key };
static const IHS_ClientStreamingCallbacks stream_cb = {
	.success = on_ticket, .failed = on_refused, .authorization = on_code, .authorizationFailed = on_not_paired,
	.persistProof = on_key,
};

/* -------------------------------------------------------------- wait */

/* Until the job is done or ms are over. True: the player gave up. more: that
 * much longer once a code is on the screen. */
static bool wait_for(struct steam *s, struct job *j, int ms, int more)
{
	int64_t t0 = mono_us();
	bool longer = false, quit = false;

	s->job = j;
	while (!j->done && !quit) {
		IHS_ClientUpdate(s->cl, NULL, NULL, NULL);
		if (j->coded && !longer) {
			longer = true;
			ms += more;
		}
		if (j->done || mono_us() - t0 > ms * 1000LL)
			break;
		quit = s->idle && s->idle(s->user);
		usleep(20000);
	}
	s->job = NULL;
	return quit;
}

static const char *auth_text(int r)
{
	switch (r) {
	case IHS_AuthorizationDenied: return "Steam said no to this console";
	case IHS_AuthorizationNotLoggedIn: return "nobody is signed in to Steam on the PC";
	case IHS_AuthorizationOffline: return "Steam on the PC is offline";
	case IHS_AuthorizationBusy: return "Steam is busy: it is pairing with something else";
	case IHS_AuthorizationTimedOut: return "nobody typed the code into Steam in time";
	case IHS_AuthorizationCanceled: return "the code was not accepted in Steam";
	default: return "pairing did not work: was the code right?";
	}
}

static const char *stream_text(int r)
{
	switch (r) {
	case IHS_StreamingUnauthorized: return "Steam does not know this console yet";
	case IHS_StreamingScreenLocked: return "the PC is locked: unlock it first";
	case IHS_StreamingBusy: return "the PC is busy";
	case IHS_StreamingDriversNotInstalled: return "Steam on the PC wants to install its streaming drivers first";
	case IHS_StreamingDisabled: return "Remote Play is off in Steam's settings on the PC";
	case IHS_StreamingBroadcastingActive: return "the PC is broadcasting";
	case IHS_StreamingVRActive: return "the PC is in VR";
	case IHS_StreamingPINRequired: return "Steam on the PC asks for its own security code: take it out of its Remote Play settings";
	case IHS_StreamingInvisible: return "Steam on the PC is set to invisible";
	case IHS_StreamingGameLaunchFailed: return "the game did not start on the PC";
	case IHS_StreamingTimeout: return "Steam on the PC does not answer";
	default: return "Steam did not start the stream";
	}
}

static enum stream_why auth_why(int r)
{
	switch (r) {
	case IHS_AuthorizationDenied: return WHY_DENIED;
	case IHS_AuthorizationNotLoggedIn: return WHY_NOT_SIGNED_IN;
	case IHS_AuthorizationOffline: return WHY_OFFLINE;
	case IHS_AuthorizationBusy: return WHY_BUSY;
	default: return WHY_CODE;
	}
}

static enum stream_why stream_why(int r)
{
	switch (r) {
	case IHS_StreamingUnauthorized: return WHY_DENIED;
	case IHS_StreamingScreenLocked: return WHY_LOCKED;
	case IHS_StreamingBusy:
	case IHS_StreamingBroadcastingActive:
	case IHS_StreamingVRActive: return WHY_BUSY;
	case IHS_StreamingDriversNotInstalled: return WHY_DRIVERS;
	case IHS_StreamingDisabled: return WHY_SWITCHED_OFF;
	case IHS_StreamingPINRequired: return WHY_PIN;
	case IHS_StreamingInvisible: return WHY_OFFLINE;
	case IHS_StreamingGameLaunchFailed: return WHY_GAME;
	case IHS_StreamingTimeout: return WHY_NO_ANSWER;
	default: return WHY_FAILED;
	}
}

static int fail(struct steam *s, enum stream_why why, char *err, size_t n, const char *text, int code)
{
	s->why = why;
	if (code > 0)
		snprintf(err, n, "%s (%d)", text, code);
	else
		snprintf(err, n, "%s", text);
	return -1;
}

/* -------------------------------------------------------------- open */

IHS_ClientConfig steam_config(const struct steam *s, const uint8_t *key)
{
	return (IHS_ClientConfig){ .deviceId = s->id, .secretKey = key, .deviceName = NAME };
}

int steam_open(struct steam *s, const char *dir, char *err, size_t n)
{
	IHS_ClientConfig cfg;
	int r;

	snprintf(s->dir, sizeof(s->dir), "%s", dir);
	if (mkdir(dir, 0700) < 0 && errno != EEXIST) {
		return fail(s, WHY_FAILED, err, n, strerror(errno), 0);
	}
	if (!line_load(s, "console", &s->id, s->key, NULL)) {
		if (getrandom(&s->id, sizeof(s->id), 0) != sizeof(s->id) || getrandom(s->key, 32, 0) != 32)
			return fail(s, WHY_FAILED, err, n, "no random numbers", 0);
		s->id |= 1;
		r = line_save(s, "console", s->id, s->key, NAME);
		if (r < 0)
			return fail(s, WHY_FAILED, err, n, strerror(-r), 0);
	}
	IHS_Init();
	cfg = steam_config(s, s->key);
	s->cl = IHS_ClientCreatePolled(&cfg);
	if (!s->cl)
		return fail(s, WHY_NO_NETWORK, err, n, "no network", 0);
	IHS_ClientSetLogFunction(s->cl, s->verbose ? log_all : log_line);
	IHS_ClientSetDiscoveryCallbacks(s->cl, &found_cb, s);
	IHS_ClientSetAuthorizationCallbacks(s->cl, &pair_cb, s);
	IHS_ClientSetStreamingCallbacks(s->cl, &stream_cb, s);
	return 0;
}

void steam_close(struct steam *s)
{
	if (s->cl) {
		IHS_ClientStop(s->cl);
		IHS_ClientThreadedJoin(s->cl);
		IHS_ClientDestroy(s->cl);
		IHS_Quit();
	}
	s->cl = NULL;
	memset(s->key, 0, sizeof(s->key));
}

/* -------------------------------------------------------------- jobs */

int steam_find(struct steam *s, const char *want, struct steam_pc *pc, int max, int ms, char *err, size_t n)
{
	struct job j = { .s = s, .pc = pc, .max = max, .want = want ? want : "" };
	IHS_DiscoveryTarget t = { 0 };
	int64_t end = mono_us() + ms * 1000LL;
	bool quit = false;

	/* an address is asked directly too: broadcasts stay in one network */
	if (want && IHS_IPAddressFromString(&t.ip, want))
		IHS_ClientSetDiscoveryTargets(s->cl, &t, 1);
	if (!IHS_ClientEnableDiscovery(s->cl))
		return fail(s, WHY_NO_NETWORK, err, n, "no network", 0);
	while (!j.done && !quit && mono_us() < end) {
		int left = (int)((end - mono_us()) / 1000);

		quit = wait_for(s, &j, left < FIND_AGAIN_MS ? left : FIND_AGAIN_MS, 0);
		if (!j.done && !quit)
			IHS_ClientTriggerDiscovery(s->cl);
	}
	IHS_ClientDisableDiscovery(s->cl);
	IHS_ClientUpdate(s->cl, NULL, NULL, NULL);
	if (quit)
		return fail(s, WHY_STOPPED, err, n, "stopped", 0);
	if (want && !j.n) {
		s->why = WHY_NO_PC;
		snprintf(err, n, "no Steam at %s: is it running?", want);
		return -1;
	}
	return j.n;
}

/* The list steam_watch() keeps: who answers, then the paired ones that do not. */
static size_t watch_text(struct steam *s, struct job *j, char *out, size_t max)
{
	int64_t now = mono_us();
	struct dirent *de;
	size_t len = 0;
	DIR *d;

	out[0] = 0;
	for (int i = 0; i < j->n; i++) {
		struct steam_pc *p = &j->pc[i];
		char name[65];
		int k;

		if (now - p->seen > GONE_MS * 1000LL) {
			j->pc[i--] = j->pc[--j->n];
			continue;
		}
		for (k = 0; p->info.hostname[k] && k < (int)sizeof(name) - 1; k++)
			name[k] = (unsigned char)p->info.hostname[k] < ' ' ? '_' : p->info.hostname[k];
		name[k] = 0;
		if (len < max)
			len += (size_t)snprintf(out + len, max - len, "%016" PRIx64 "\t%s\t%s\t%s\n", p->info.clientId,
						!p->paired ? "new" : p->info.gamesRunning ? "busy" : "ready", p->addr, name);
	}
	d = opendir(s->dir);
	while (d && (de = readdir(d))) {
		uint64_t account;
		char id[17], note[65];
		uint8_t key[32];

		if (sscanf(de->d_name, "pc-%16[0-9a-f]", id) != 1 || strlen(de->d_name) != 19 || strstr(out, id) ||
		    !line_load(s, de->d_name, &account, key, note))
			continue;
		memset(key, 0, sizeof(key));
		if (len < max)
			len += (size_t)snprintf(out + len, max - len, "%s\toff\t\t%s\n", id, note);
	}
	if (d)
		closedir(d);
	return len < max ? len : max - 1;
}

int steam_watch(struct steam *s, const char *file, char *err, size_t n)
{
	static char text[PCS * 2 * 180], old[sizeof(text)] = "\n";
	struct steam_pc pc[PCS];
	struct job j = { .s = s, .pc = pc, .max = PCS, .want = "" };
	char tmp[300];
	int64_t next = 0, look = 0;
	int had = -1;

	memset(pc, 0, sizeof(pc));
	snprintf(tmp, sizeof(tmp), "%s.new", file);
	if (!IHS_ClientEnableDiscovery(s->cl))
		return fail(s, WHY_NO_NETWORK, err, n, "no network", 0);
	s->job = &j;
	while (!(s->idle && s->idle(s->user))) {
		size_t len;

		IHS_ClientUpdate(s->cl, NULL, NULL, NULL);
		if (mono_us() >= next) {
			next = mono_us() + FIND_AGAIN_MS * 1000LL;
			IHS_ClientTriggerDiscovery(s->cl);
		}
		usleep(50000);
		if (j.n == had && mono_us() < look)
			continue;            /* a new PC is shown at once, the rest once a second */
		look = mono_us() + 1000000;
		len = watch_text(s, &j, text, sizeof(text));
		had = j.n;
		if (strcmp(text, old)) {
			FILE *f = fopen(tmp, "we");
			bool ok = f && fwrite(text, 1, len, f) == len;

			if (f && fclose(f))
				ok = false;
			if (!ok || rename(tmp, file) < 0) {
				int e = errno;

				s->job = NULL;
				unlink(tmp);
				return fail(s, WHY_FAILED, err, n, strerror(e), 0);
			}
			strcpy(old, text);
		}
	}
	s->job = NULL;
	IHS_ClientDisableDiscovery(s->cl);
	IHS_ClientUpdate(s->cl, NULL, NULL, NULL);
	return 0;
}

int steam_forget(struct steam *s, const char *number, char *err, size_t n)
{
	char path[300];

	if (strlen(number) != 16 || strspn(number, "0123456789abcdef") != 16)
		return fail(s, WHY_USAGE, err, n, "not a PC's number", 0);
	snprintf(path, sizeof(path), "%s/pc-%s", s->dir, number);
	return unlink(path) < 0 ? fail(s, WHY_FAILED, err, n, strerror(errno), 0) : 0;
}

int steam_pair(struct steam *s, struct steam_pc *pc, char *err, size_t n)
{
	struct job j = { .s = s, .pc = pc, .auth = -100, .stream = -100 };
	char code[5];
	uint32_t r;
	bool quit;

	do {
		if (getrandom(&r, sizeof(r), 0) != sizeof(r))
			return fail(s, WHY_FAILED, err, n, "no random numbers", 0);
	} while (r % 10000 == 0);
	snprintf(code, sizeof(code), "%04u", (unsigned)(r % 10000));
	IHS_ClientSetSecretKey(s->cl, s->key);
	if (!IHS_ClientAuthorizationRequest(s->cl, &pc->info, code))
		return fail(s, WHY_NO_NETWORK, err, n, "Steam could not be asked", 0);
	if (s->code)
		s->code(code, pc, s->user);
	quit = wait_for(s, &j, PAIR_MS, 0);
	if (j.ok) {
		if (s->code)
			s->code(NULL, pc, s->user);
		return 0;
	}
	if (!j.done)
		IHS_ClientAuthorizationCancel(s->cl);
	IHS_ClientUpdate(s->cl, NULL, NULL, NULL);
	return quit ? fail(s, WHY_STOPPED, err, n, "stopped", 0) :
	       fail(s, auth_why(j.done ? j.auth : IHS_AuthorizationTimedOut), err, n,
		    auth_text(j.done ? j.auth : IHS_AuthorizationTimedOut), j.done ? j.auth : 0);
}

int steam_start(struct steam *s, struct steam_pc *pc, const struct steam_wish *w, struct steam_ticket *t, char *err,
		size_t n)
{
	struct job j = { .s = s, .pc = pc, .auth = -100, .stream = -100, .ticket = t };
	uint8_t key[32];
	uint64_t account = 0;
	char file[40];
	bool quit;
	IHS_StreamingRequest rq = {
		.streamingEnable = { true, true, true },
		.maxResolution = { w->w, w->h },
		.audioChannelCount = 2,
		.streamingInterface = w->desktop ? IHS_StreamInterfaceDesktop : IHS_StreamInterfaceBigPicture,
		.streamDesktop = w->desktop,
		.gamepadCount = w->pads,
		.gameId = w->game,
	};

	memset(t, 0, sizeof(*t));
	pc_file(file, sizeof(file), pc->info.clientId);
	pc->paired = line_load(s, file, &account, key, NULL);
	IHS_ClientSetSecretKey(s->cl, pc->paired ? key : s->key);
	memset(key, 0, sizeof(key));
	j.account = rq.keySteamId = account;
	if (!IHS_ClientStreamingRequest(s->cl, &pc->info, &rq))
		return fail(s, WHY_NO_NETWORK, err, n, "Steam could not be asked", 0);
	quit = wait_for(s, &j, START_MS, PAIR_MS);
	if (j.ok) {
		t->session.steamId = j.account;
		/* the ticket is ours now: closing the client must not give it back */
		IHS_ClientStreamingEstablished(s->cl);
		return 0;
	}
	if (!j.done)
		IHS_ClientStreamingCancel(s->cl);
	IHS_ClientUpdate(s->cl, NULL, NULL, NULL);
	if (quit)
		return fail(s, WHY_STOPPED, err, n, "stopped", 0);
	if (j.auth != -100)
		return fail(s, auth_why(j.auth), err, n, auth_text(j.auth), j.auth);
	if (!j.done)
		return j.coded ? fail(s, WHY_CODE, err, n, auth_text(IHS_AuthorizationTimedOut), 0) :
		       fail(s, WHY_NO_ANSWER, err, n, stream_text(IHS_StreamingTimeout), 0);
	return fail(s, stream_why(j.stream), err, n, stream_text(j.stream), j.stream);
}
