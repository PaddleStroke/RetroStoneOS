/*
 * games.c - see games.h.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "games.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "fswarm.h"
#include "systems.h"
#include "xml.h"

#define CACHE_MAGIC "RSGC"
/* 6: gamelist.xml hidden games are kept in the list, flagged (the loader
 * drops them unless Settings > Game lists > Show hidden games is on)
 * 7: every folder is read, not the first 256 (an old cache lacks games) */
#define CACHE_VERSION 7u
/* One folder per game is common (PlayStation, DOS): thousands of folders are
 * normal, the limit only stops a runaway tree. */
#define MAX_DIRS 16384
/* A .cue or .m3u is a few lines; a disc image with that name is not read. */
#define MAX_PLAYLIST_BYTES (1 << 20)

/* ------------------------------------------------------------- helpers */
void games_clean_name(const char *file, char *out, size_t n)
{
	const char *base = path_basename(file);
	const char *dot = strrchr(base, '.');
	size_t len = dot && dot != base ? (size_t)(dot - base) : strlen(base);
	size_t o = 0;
	int depth = 0;
	bool space = false;

	for (size_t i = 0; i < len && o + 1 < n; i++) {
		char c = base[i];

		if (c == '(' || c == '[') {
			depth++;
			continue;
		}
		if ((c == ')' || c == ']') && depth > 0) {
			depth--;
			continue;
		}
		if (depth)
			continue;
		if (c == '_')
			c = ' ';
		if (c == ' ') {
			space = o > 0;
			continue;
		}
		if (space && o + 2 < n)
			out[o++] = ' ';
		space = false;
		out[o++] = c;
	}
	out[o] = 0;
	if (!o) {
		/* only tags: keep the raw name */
		if (len >= n)
			len = n - 1;
		memcpy(out, base, len);
		out[len] = 0;
	}
}

static int64_t mtime_ns(const struct stat *st)
{
	return (int64_t)st->st_mtim.tv_sec * 1000000000 + st->st_mtim.tv_nsec;
}

/* A folder's stamp for the caches: its mtime and its entries' names. The mtime
 * alone misses games copied from a PC: Windows does not update an exFAT
 * folder's mtime when it adds or removes a file in it (and the image's folders
 * keep their 1980 date), so the folder looked unchanged and its games never
 * appeared. One readdir, no stat() per file; the names are combined in any
 * order (readdir's order may change). */
int64_t games_dir_stamp(const char *dir, const struct stat *st)
{
	uint64_t h = 0, n = 0;
	DIR *d = opendir(dir);
	struct dirent *de;

	if (d) {
		while ((de = readdir(d)))
			if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..")) {
				h ^= hash64_str(de->d_name, 0x5bd1e995u);
				n++;
			}
		closedir(d);
	}
	return (int64_t)((uint64_t)mtime_ns(st) ^ (h + n * 0x9e3779b97f4a7c15ull));
}

static int64_t parse_es_date(const char *s)
{
	struct tm tm;
	int y, mo, d, h = 0, mi = 0, se = 0;

	if (!s || strlen(s) < 8 || sscanf(s, "%4d%2d%2d", &y, &mo, &d) != 3)
		return 0;
	if (s[8] == 'T')
		sscanf(s + 9, "%2d%2d%2d", &h, &mi, &se);
	if (y < 1900 || mo < 1 || mo > 12 || d < 1 || d > 31)
		return 0;
	memset(&tm, 0, sizeof(tm));
	tm.tm_year = y - 1900;
	tm.tm_mon = mo - 1;
	tm.tm_mday = d;
	tm.tm_hour = h;
	tm.tm_min = mi;
	tm.tm_sec = se;
	return (int64_t)timegm(&tm);
}

/* ---------------------------------------------------------------- scan */
struct scan {
	const char *system;
	const char *root;
	struct arena *a;
	struct game *games;
	int n, cap;
	/* directories seen, with mtimes (cache validation) */
	char **dirs;
	int64_t *dir_mtime;
	int ndirs, capdirs;
	bool full;                  /* MAX_DIRS reached (logged once) */
	bool incomplete;            /* something could not be read (a drive that went away) */
	/* files referenced by .cue/.m3u, hidden from the list */
	char **hide;
	int nhide, caphide;
};

static void dir_add(struct scan *sc, const char *dir, const struct stat *st)
{
	if (sc->ndirs == sc->capdirs) {
		sc->capdirs = sc->capdirs ? sc->capdirs * 2 : 32;
		sc->dirs = xrealloc(sc->dirs, sizeof(*sc->dirs) * (size_t)sc->capdirs);
		sc->dir_mtime = xrealloc(sc->dir_mtime, sizeof(*sc->dir_mtime) * (size_t)sc->capdirs);
	}
	sc->dirs[sc->ndirs] = xstrdup(dir);
	sc->dir_mtime[sc->ndirs++] = games_dir_stamp(dir, st);
}

static void hide_add(struct scan *sc, const char *dir, const char *rel, const char *playlist)
{
	char p[1024];

	path_join(dir, rel, p, sizeof(p));
	if (!strcasecmp(p, playlist))
		return;               /* a playlist that names itself stays listed */
	if (sc->nhide == sc->caphide) {
		sc->caphide = sc->caphide ? sc->caphide * 2 : 32;
		sc->hide = xrealloc(sc->hide, sizeof(char *) * (size_t)sc->caphide);
	}
	sc->hide[sc->nhide++] = xstrdup(p);
}

static int cmp_strp_case(const void *a, const void *b)
{
	return strcasecmp(*(char *const *)a, *(char *const *)b);
}

/* Takes the tracks and discs that a .cue or .m3u names out of the list. Only
 * when every folder was read: readdir() gives the folder of the discs before
 * or after the playlist next to it. Case-insensitive, like the card. */
static void drop_playlist_files(struct scan *sc)
{
	int w = 0;

	if (!sc->nhide)
		return;
	qsort(sc->hide, (size_t)sc->nhide, sizeof(char *), cmp_strp_case);
	for (int i = 0; i < sc->n; i++) {
		const char *path = sc->games[i].path;

		if (!bsearch(&path, sc->hide, (size_t)sc->nhide, sizeof(char *), cmp_strp_case))
			sc->games[w++] = sc->games[i];
	}
	sc->n = w;
}

/* Remembers the tracks of a .cue and the discs of a .m3u. */
static void parse_playlist(struct scan *sc, const char *dir, const char *path, bool cue)
{
	char *buf, *save = NULL, *line;
	struct stat st;

	if (stat(path, &st) == 0 && st.st_size > MAX_PLAYLIST_BYTES)
		return;
	if (!(buf = file_read(path, NULL))) {
		sc->incomplete = true;
		return;
	}
	for (line = strtok_r(buf, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
		line = str_trim(line);
		if (cue) {
			char *q1, *q2;

			if (strncasecmp(line, "FILE", 4))
				continue;
			q1 = strchr(line, '"');
			q2 = q1 ? strchr(q1 + 1, '"') : NULL;
			if (q1 && q2) {
				*q2 = 0;
				hide_add(sc, dir, q1 + 1, path);
			}
		} else if (line[0] && line[0] != '#') {
			hide_add(sc, dir, line, path);
		}
	}
	free(buf);
}

/* BIOS and device sets that live next to arcade games but are not games. */
static bool arcade_bios(const char *system, const char *file)
{
	static const char *const bios[] = {
		"neogeo.zip", "aes.zip", "pgm.zip", "skns.zip", "stvbios.zip", "decocass.zip",
		"naomi.zip", "awbios.zip", "cvs.zip", "konamigx.zip", "nmk004.zip", "ym2608.zip",
		"isgsm.zip", "bubsys.zip", "qsound.zip", "hng64.zip", "neocdz.zip", "coleco.zip",
		"neogeo.7z", "pgm.7z", "skns.7z",
	};

	if (strcmp(system, "arcade") && strcmp(system, "fbneo") && strcmp(system, "neogeo"))
		return false;
	for (size_t i = 0; i < ARRAY_SIZE(bios); i++)
		if (!strcasecmp(file, bios[i]))
			return true;
	return false;
}

static bool skip_dir(const char *name)
{
	static const char *const skip[] = {
		"images", "videos", "media", "snap", "snaps", "manuals", "downloaded_images",
		"downloaded_media", "marquees", "boxart", "screenshots", "wheel", "titles",
	};

	if (name[0] == '.')
		return true;
	for (size_t i = 0; i < ARRAY_SIZE(skip); i++)
		if (!strcasecmp(name, skip[i]))
			return true;
	return false;
}

static void scan_dir(struct scan *sc, const char *dir, int depth)
{
	DIR *d;
	struct dirent *de;
	struct stat st;

	ui_alive();
	if (depth > 4)
		return;
	if (stat(dir, &st) < 0) {
		sc->incomplete = true;
		return;
	}
	if (sc->ndirs >= MAX_DIRS) {
		if (!sc->full)
			LOGW("games: %s: more than %d folders, %s and the next ones are not read", sc->system,
			     MAX_DIRS, dir);
		sc->full = true;
		return;
	}
	dir_add(sc, dir, &st);
	d = opendir(dir);
	if (!d) {
		sc->incomplete = true;
		return;
	}
	while ((errno = 0, de = readdir(d))) {
		char p[1024], name[256];
		const char *ext;
		struct game *g;

		/* hidden files, macOS "._x" / .DS_Store / .Trashes / .fseventsd /
		 * .Spotlight-V100, and Windows junk */
		if (de->d_name[0] == '.' || !strcasecmp(de->d_name, "System Volume Information") ||
		    !strcasecmp(de->d_name, "Thumbs.db") || !strcasecmp(de->d_name, "desktop.ini") ||
		    !strcasecmp(de->d_name, "$RECYCLE.BIN"))
			continue;
		snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
		if (de->d_type == DT_DIR || (de->d_type == DT_UNKNOWN && dir_exists(p))) {
			if (!skip_dir(de->d_name) && !systems_is_native_dir(sc->system, sc->root))
				scan_dir(sc, p, depth + 1);
			continue;
		}
		ext = strrchr(de->d_name, '.');
		if (!ext)
			continue;
		ext++;
		if (!systems_ext_ok(sc->system, ext) || arcade_bios(sc->system, de->d_name))
			continue;
		/* Ports: a script in a game's own folder is no game, and roms/native
		 * holds nothing but launch scripts */
		if (!strcasecmp(ext, "sh") ? depth > 0 : systems_is_native_dir(sc->system, sc->root))
			continue;
		/* after the check: a playlist that is not listed itself (.m3u on
		 * the Neo Geo CD) must not hide its discs */
		if (!strcasecmp(ext, "cue"))
			parse_playlist(sc, dir, p, true);
		else if (!strcasecmp(ext, "m3u"))
			parse_playlist(sc, dir, p, false);
		if (sc->n == sc->cap) {
			sc->cap = sc->cap ? sc->cap * 2 : 128;
			sc->games = xrealloc(sc->games, sizeof(*sc->games) * (size_t)sc->cap);
		}
		g = &sc->games[sc->n++];
		memset(g, 0, sizeof(*g));
		g->path = arena_strdup(sc->a, p);
		g->rel = g->path + strlen(sc->root) + 1;
		games_clean_name(p, name, sizeof(name));
		g->name = arena_strdup(sc->a, name);
		g->rating = -1;
	}
	sc->incomplete |= errno != 0;
	closedir(d);
}

/* Resolves a gamelist path ("./x", "~/x", absolute) against the ROM dir. */
static const char *gl_path(struct arena *a, const char *root, const char *p)
{
	char out[1024];

	if (!p || !*p)
		return NULL;
	if (p[0] == '~' && p[1] == '/') {
		const char *home = getenv("HOME");

		snprintf(out, sizeof(out), "%s%s", home ? home : "", p + 1);
	} else if (p[0] == '/') {
		snprintf(out, sizeof(out), "%s", p);
	} else {
		snprintf(out, sizeof(out), "%s/%s", root, p);
	}
	path_normalize(out);
	return arena_strdup(a, out);
}

/*
 * The scanned games by path and by relative path, for apply_gamelist(): a
 * linear search per gamelist entry is quadratic (10,000 entries x 10,000
 * games). Open addressing, game index + 1 (0 = empty), at most half full;
 * a name listed twice finds its first game, as the linear search did.
 */
struct game_index {
	int *path, *rel;
	unsigned mask;
};

static void gidx_put(int *t, unsigned mask, uint64_t h, int i)
{
	unsigned k = (unsigned)h & mask;

	while (t[k])
		k = (k + 1) & mask;
	t[k] = i + 1;
}

static void gidx_build(struct game_index *x, const struct scan *sc)
{
	unsigned n = 16;

	while (n < 2u * (unsigned)sc->n)
		n *= 2;
	x->mask = n - 1;
	x->path = xcalloc(n, sizeof(int));
	x->rel = xcalloc(n, sizeof(int));
	for (int i = 0; i < sc->n; i++) {
		gidx_put(x->path, x->mask, hash64_str(sc->games[i].path, 0), i);
		gidx_put(x->rel, x->mask, hash64_str(sc->games[i].rel, 0), i);
	}
}

static void gidx_free(struct game_index *x)
{
	free(x->path);
	free(x->rel);
}

static struct game *gidx_find(const struct game_index *x, const int *t, const struct scan *sc,
			      const char *s, bool rel)
{
	for (unsigned k = (unsigned)hash64_str(s, 0) & x->mask; t[k]; k = (k + 1) & x->mask) {
		struct game *g = &sc->games[t[k] - 1];

		if (!strcmp(rel ? g->rel : g->path, s))
			return g;
	}
	return NULL;
}

static struct game *find_game(const struct game_index *x, struct scan *sc, const char *abs)
{
	struct game *g = gidx_find(x, x->path, sc, abs, false);

	if (g)
		return g;
	/* absolute path from another machine (/home/pi/RetroPie/roms/nes/x):
	 * match on the part after "/<system>/" */
	{
		char key[64];
		const char *p;

		snprintf(key, sizeof(key), "/%s/", sc->system);
		p = strstr(abs, key);
		if (p)
			return gidx_find(x, x->rel, sc, p + strlen(key), true);
	}
	return NULL;
}

static void apply_gamelist(struct scan *sc, const char *xml_path)
{
	struct xml_doc *doc = xml_load(xml_path);
	const struct xml_node *root, *n;
	struct game_index idx;
	int matched = 0;

	if (!doc)
		return;
	root = doc->root;
	while (root && strcmp(root->name, "gameList"))
		root = root->next;
	if (!root) {
		LOGW("games: %s has no <gameList>", xml_path);
		xml_free(doc);
		return;
	}
	gidx_build(&idx, sc);
	for (n = root->child; n; n = n->next) {
		const char *p, *v;
		struct game *g;
		const char *abs;

		if (strcmp(n->name, "game"))
			continue;
		p = xml_child_text(n, "path");
		if (!p || !*p)
			continue;
		abs = gl_path(sc->a, sc->root, p);
		g = find_game(&idx, sc, abs);
		if (!g)
			continue; /* ES also drops entries whose file is missing */
		matched++;
		if ((v = xml_child_text(n, "name")) && *v)
			g->name = arena_strdup(sc->a, v);
#define STR(field, tag) \
		if ((v = xml_child_text(n, tag)) && *v) g->field = arena_strdup(sc->a, v)
#define PATH(field, tag) \
		if ((v = xml_child_text(n, tag)) && *v) g->field = gl_path(sc->a, sc->root, v)
		STR(desc, "desc");
		PATH(image, "image");
		PATH(thumbnail, "thumbnail");
		PATH(marquee, "marquee");
		PATH(video, "video");
		STR(developer, "developer");
		STR(publisher, "publisher");
		STR(genre, "genre");
		STR(players, "players");
#undef STR
#undef PATH
		if ((v = xml_child_text(n, "rating")) && *v)
			g->rating = (float)atof(v);
		g->releasedate = parse_es_date(xml_child_text(n, "releasedate"));
		g->lastplayed = parse_es_date(xml_child_text(n, "lastplayed"));
		if ((v = xml_child_text(n, "playcount")))
			g->playcount = atoi(v);
		g->favorite = parse_bool(xml_child_text(n, "favorite"), false);
		g->hidden = parse_bool(xml_child_text(n, "hidden"), false);
		g->kidgame = parse_bool(xml_child_text(n, "kidgame"), false);
	}
	LOGI("games: %s: %d entries matched", xml_path, matched);
	gidx_free(&idx);
	xml_free(doc);
}

/* --------------------------------------------------------------- cache */
static void gl_add_dir(struct gamelist *gl, const char *d, int64_t mt)
{
	gl->dirs = xrealloc(gl->dirs, sizeof(char *) * (size_t)(gl->ndirs + 1));
	gl->dir_mtime = xrealloc(gl->dir_mtime, sizeof(int64_t) * (size_t)(gl->ndirs + 1));
	gl->dirs[gl->ndirs] = xstrdup(d);
	gl->dir_mtime[gl->ndirs++] = mt;
}

struct wbuf {
	char *p;
	size_t len, cap;
};

static void wb_put(struct wbuf *b, const void *d, size_t n)
{
	if (b->len + n > b->cap) {
		b->cap = (b->len + n) * 2 + 4096;
		b->p = xrealloc(b->p, b->cap);
	}
	memcpy(b->p + b->len, d, n);
	b->len += n;
}

static void wb_u32(struct wbuf *b, uint32_t v) { wb_put(b, &v, 4); }
static void wb_i64(struct wbuf *b, int64_t v) { wb_put(b, &v, 8); }
static void wb_str(struct wbuf *b, const char *s)
{
	uint32_t l = s ? (uint32_t)strlen(s) : 0xffffffffu;

	wb_u32(b, l);
	if (s)
		wb_put(b, s, l);
}

struct rbuf {
	const char *p, *end;
	bool bad;
};

static bool rb_get(struct rbuf *b, void *d, size_t n)
{
	if (b->bad || (size_t)(b->end - b->p) < n) {
		b->bad = true;
		return false;
	}
	memcpy(d, b->p, n);
	b->p += n;
	return true;
}

static uint32_t rb_u32(struct rbuf *b) { uint32_t v = 0; rb_get(b, &v, 4); return v; }
static int64_t rb_i64(struct rbuf *b) { int64_t v = 0; rb_get(b, &v, 8); return v; }
static const char *rb_str(struct rbuf *b, struct arena *a)
{
	uint32_t l = rb_u32(b);
	const char *s;

	if (b->bad || l == 0xffffffffu)
		return NULL;
	if ((size_t)(b->end - b->p) < l) {
		b->bad = true;
		return NULL;
	}
	s = arena_strndup(a, b->p, l);
	b->p += l;
	return s;
}

uint64_t games_ext_key(const char *system)
{
	const struct core_info *cs[MAX_CORES_PER_SYSTEM];
	int n = systems_cores_for(system, cs, MAX_CORES_PER_SYSTEM);
	uint64_t h = 0x1234;

	if (systems_is_movies(system))   /* its list is in systems.c */
		h = hash64_str(systems_find(system)->exts, h);
	for (int i = 0; i < n; i++) {
		h = hash64_str(cs[i]->exts, h);
		h ^= cs[i]->block_extract;
	}
	return h;
}

static void cache_file(const char *cache_dir, const char *system, char *out, size_t n)
{
	snprintf(out, n, "%s/scan/%s.bin", cache_dir, system);
}

static void gamelist_stat(const char *path, int64_t *mt, int64_t *sz)
{
	struct stat st;

	if (path && stat(path, &st) == 0) {
		*mt = mtime_ns(&st);
		*sz = st.st_size;
	} else {
		*mt = -1;
		*sz = -1;
	}
}

/* Returns true if the file was written (the caller syncs it later). */
static bool cache_save(const char *cache_dir, const struct scan *sc, const char *glpath,
		       const struct gamelist *gl)
{
	struct wbuf b = { 0 };
	char path[1024], dir[1024];
	int64_t mt, sz;
	bool ok;

	wb_put(&b, CACHE_MAGIC, 4);
	wb_u32(&b, CACHE_VERSION);
	wb_i64(&b, (int64_t)games_ext_key(sc->system));
	wb_u32(&b, (uint32_t)sc->ndirs);
	for (int i = 0; i < sc->ndirs; i++) {
		wb_str(&b, sc->dirs[i]);
		wb_i64(&b, sc->dir_mtime[i]);
	}
	gamelist_stat(glpath, &mt, &sz);
	wb_str(&b, glpath);
	wb_i64(&b, mt);
	wb_i64(&b, sz);
	wb_u32(&b, (uint32_t)gl->n);
	for (int i = 0; i < gl->n; i++) {
		const struct game *g = &gl->games[i];
		uint32_t flags = (g->hidden ? 1u : 0) | (g->kidgame ? 2u : 0) | (g->favorite ? 4u : 0);
		int32_t rating = (int32_t)(g->rating * 100000.0f);

		wb_str(&b, g->rel);
		wb_str(&b, g->name);
		wb_str(&b, g->desc);
		wb_str(&b, g->image);
		wb_str(&b, g->thumbnail);
		wb_str(&b, g->marquee);
		wb_str(&b, g->video);
		wb_str(&b, g->developer);
		wb_str(&b, g->publisher);
		wb_str(&b, g->genre);
		wb_str(&b, g->players);
		wb_put(&b, &rating, 4);
		wb_i64(&b, g->releasedate);
		wb_i64(&b, g->lastplayed);
		wb_u32(&b, (uint32_t)g->playcount);
		wb_u32(&b, flags);
	}
	cache_file(cache_dir, sc->system, path, sizeof(path));
	path_dirname(path, dir, sizeof(dir));
	mkdir_p(dir);
	ok = file_write_atomic_nosync(path, b.p, b.len) == 0;
	if (!ok)
		LOGW("games: cannot write the scan cache %s", path);
	free(b.p);
	return ok;
}

/* Warms the folders of a list before they are checked. By their parents: one
 * path per folder reads the whole parent again for each (seconds of processor
 * with thousands of game folders). The parents past the limit are left to the
 * kernel, one read per folder. */
#define MAX_WARM_PARENTS 64
static void warm_dirs(const char *const *dirs, int n, struct arena *a)
{
	const char *parents[MAX_WARM_PARENTS];
	int np = 0;

	for (int i = 0; i < n && np < MAX_WARM_PARENTS; i++) {
		const char *slash = strrchr(dirs[i], '/');
		size_t l = slash ? (size_t)(slash - dirs[i]) : 0;
		int k = np;

		if (!l)
			continue;
		while (k > 0 && (strncmp(parents[k - 1], dirs[i], l) || parents[k - 1][l]))
			k--;
		if (!k)
			parents[np++] = arena_printf(a, "%.*s", (int)l, dirs[i]);
	}
	/* a system of a few folders does not wait seconds for a big one's */
	fswarm(parents, np, FSW_CHILDREN | (n <= 32 ? FSW_TRY : 0), NULL);
}

static struct gamelist *cache_load(const char *cache_dir, const char *system,
				   const char *rom_dir, struct games_load_stats *st)
{
	char path[1024];
	size_t len;
	char *buf;
	struct rbuf b;
	struct gamelist *gl = NULL;
	char magic[4];
	uint32_t ndirs, ngames;
	struct arena tmp;
	const char **dirs = NULL;
	int64_t *mts = NULL, t = ui_now_us();

	cache_file(cache_dir, system, path, sizeof(path));
	buf = file_read(path, &len);
	st->read_us += ui_now_us() - t;
	if (!buf)
		return NULL;
	t = ui_now_us();
	b.p = buf;
	b.end = buf + len;
	b.bad = false;
	arena_init(&tmp, 4096);
	if (!rb_get(&b, magic, 4) || memcmp(magic, CACHE_MAGIC, 4) ||
	    rb_u32(&b) != CACHE_VERSION || (uint64_t)rb_i64(&b) != games_ext_key(system))
		goto out;
	ndirs = rb_u32(&b);
	if (b.bad || ndirs > MAX_DIRS + 1)
		goto out;
	dirs = xcalloc(MAX(ndirs, 1u), sizeof(*dirs));
	mts = xcalloc(MAX(ndirs, 1u), sizeof(*mts));
	gl = xcalloc(1, sizeof(*gl));
	arena_init(&gl->arena, 65536);
	strlcpy_(gl->system, system, sizeof(gl->system));
	strlcpy_(gl->rom_dir, rom_dir, sizeof(gl->rom_dir));
	for (uint32_t i = 0; i < ndirs; i++) {
		dirs[i] = rb_str(&b, &tmp);
		mts[i] = rb_i64(&b);
		if (b.bad || !dirs[i] || (i == 0 && strcmp(dirs[i], rom_dir)))
			goto fail;
	}
	st->parse_us += ui_now_us() - t;
	/* validation: one stat() and one readdir per scanned folder (its stamp).
	 * Subfolders (games in folders) are warmed first: a cold exFAT folder
	 * costs ~110 ms. */
	t = ui_now_us();
	if (ndirs > 1)
		warm_dirs(dirs + 1, (int)ndirs - 1, &tmp);
	for (uint32_t i = 0; i < ndirs; i++) {
		struct stat s;

		ui_alive();
		if (stat(dirs[i], &s) < 0 || games_dir_stamp(dirs[i], &s) != mts[i]) {
			st->stat_us += ui_now_us() - t;
			goto fail;
		}
		gl_add_dir(gl, dirs[i], mts[i]);
	}
	st->ndirs = (int)ndirs;
	{
		const char *glp = rb_str(&b, &tmp);
		int64_t mt = rb_i64(&b), sz = rb_i64(&b), mt2, sz2;

		if (b.bad) {
			st->stat_us += ui_now_us() - t;
			goto fail;
		}
		gamelist_stat(glp, &mt2, &sz2);
		st->stat_us += ui_now_us() - t;
		if (mt != mt2 || sz != sz2)
			goto fail;
		strlcpy_(gl->glpath, glp ? glp : "", sizeof(gl->glpath));
		gl->gl_mtime = mt;
		gl->gl_size = sz;
	}
	t = ui_now_us();
	ngames = rb_u32(&b);
	if (b.bad || ngames > 1000000)
		goto fail;
	gl->games = xcalloc(ngames ? ngames : 1, sizeof(struct game));
	gl->n = (int)ngames;
	for (uint32_t i = 0; i < ngames && !b.bad; i++) {
		struct game *g = &gl->games[i];
		int32_t rating = 0;
		uint32_t flags;
		char p[1024];

		g->rel = rb_str(&b, &gl->arena);
		g->name = rb_str(&b, &gl->arena);
		g->desc = rb_str(&b, &gl->arena);
		g->image = rb_str(&b, &gl->arena);
		g->thumbnail = rb_str(&b, &gl->arena);
		g->marquee = rb_str(&b, &gl->arena);
		g->video = rb_str(&b, &gl->arena);
		g->developer = rb_str(&b, &gl->arena);
		g->publisher = rb_str(&b, &gl->arena);
		g->genre = rb_str(&b, &gl->arena);
		g->players = rb_str(&b, &gl->arena);
		rb_get(&b, &rating, 4);
		g->rating = (float)rating / 100000.0f;
		g->releasedate = rb_i64(&b);
		g->lastplayed = rb_i64(&b);
		g->playcount = (int)rb_u32(&b);
		flags = rb_u32(&b);
		g->hidden = flags & 1;
		g->kidgame = flags & 2;
		g->favorite = flags & 4;
		if (!g->rel || !g->name) {
			b.bad = true;
			break;
		}
		snprintf(p, sizeof(p), "%s/%s", rom_dir, g->rel);
		g->path = arena_strdup(&gl->arena, p);
		g->system = gl->system;
	}
	st->parse_us += ui_now_us() - t;
	if (!b.bad) {
		gl->from_cache = true;
		goto out;
	}
fail:
	games_free(gl);
	gl = NULL;
out:
	free(dirs);
	free(mts);
	arena_free(&tmp);
	free(buf);
	return gl;
}

/* ---------------------------------------------------------------- load */
/* By display name, then by file: two games of the same name (Game.nes and
 * Game.zip, the same name in two folders) keep one order on every machine,
 * whatever order readdir() gave them in (it differs between filesystems). */
static int cmp_names(const struct game *x, const struct game *y)
{
	int c = str_casecmp_natural(x->name, y->name);

	if (c)
		return c;
	return strcmp(x->path ? x->path : "", y->path ? y->path : "");
}

static int cmp_name(const void *a, const void *b)
{
	return cmp_names(a, b);
}

static int cmp_fav_name(const void *a, const void *b)
{
	const struct game *x = a, *y = b;

	if (x->favorite != y->favorite)
		return x->favorite ? -1 : 1;
	return cmp_names(x, y);
}

void games_sort(struct gamelist *gl, bool favorites_first)
{
	if (gl && gl->n > 1)
		qsort(gl->games, (size_t)gl->n, sizeof(struct game),
		      favorites_first ? cmp_fav_name : cmp_name);
}

static int cmp_playtime(const void *a, const void *b)
{
	const struct game *x = a, *y = b;

	if (x->playtime != y->playtime)
		return x->playtime > y->playtime ? -1 : 1;
	return cmp_names(x, y);
}

static int cmp_fav_playtime(const void *a, const void *b)
{
	const struct game *x = a, *y = b;

	if (x->favorite != y->favorite)
		return x->favorite ? -1 : 1;
	return cmp_playtime(a, b);
}

static int cmp_recent(const void *a, const void *b)
{
	const struct game *x = a, *y = b;

	if (x->lastplayed != y->lastplayed)
		return x->lastplayed > y->lastplayed ? -1 : 1;
	return cmp_names(x, y);
}

static int cmp_fav_recent(const void *a, const void *b)
{
	const struct game *x = a, *y = b;

	if (x->favorite != y->favorite)
		return x->favorite ? -1 : 1;
	return cmp_recent(a, b);
}

void games_sort_by(struct gamelist *gl, bool favorites_first, enum games_sort how)
{
	int (*cmp)(const void *, const void *);

	if (!gl || gl->n < 2)
		return;
	switch (how) {
	case GAMES_SORT_PLAYTIME:
		cmp = favorites_first ? cmp_fav_playtime : cmp_playtime;
		break;
	case GAMES_SORT_LASTPLAYED:
		cmp = favorites_first ? cmp_fav_recent : cmp_recent;
		break;
	default:
		cmp = favorites_first ? cmp_fav_name : cmp_name;
		break;
	}
	qsort(gl->games, (size_t)gl->n, sizeof(struct game), cmp);
}

int games_drop_hidden(struct gamelist *gl)
{
	int w = 0, n;

	if (!gl)
		return 0;
	for (int i = 0; i < gl->n; i++)
		if (!gl->games[i].hidden)
			gl->games[w++] = gl->games[i];
	n = gl->n - w;
	gl->n = w;
	return n;
}

bool games_remove(struct gamelist *gl, const char *path)
{
	for (int i = 0; gl && i < gl->n; i++)
		if (!strcmp(gl->games[i].path, path)) {
			memmove(&gl->games[i], &gl->games[i + 1], sizeof(struct game) * (size_t)(gl->n - i - 1));
			gl->n--;
			return true;
		}
	return false;
}

/* Latin-1 Supplement and Latin Extended-A letters without their accent
 * (lowercase); 0 = not a letter we fold. */
static char fold_accent(uint32_t cp)
{
	static const char l1[] =   /* U+00C0..U+00FF */
		"aaaaaaaceeeeiiii" "dnooooo\0ouuuuyts"
		"aaaaaaaceeeeiiii" "dnooooo\0ouuuuyty";
	static const char la[] =   /* U+0100..U+017F */
		"aaaaaaccccccccdd" "ddeeeeeeeeeegggg" "gggghhhhiiiiiiii" "iijjjjkkklllllll"
		"lllnnnnnnnnnoooo" "oooorrrrrrssssss" "ssttttttuuuuuuuu" "uuuuwwyyyzzzzzzs";

	if (cp >= 0xc0 && cp <= 0xff)
		return l1[cp - 0xc0];
	if (cp >= 0x100 && cp <= 0x17f)
		return la[cp - 0x100];
	return 0;
}

static uint32_t utf8_cp(const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	uint32_t c = *p;
	int n = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;

	if (!c)
		return 0;
	if (n)
		c &= 0x3f >> n;
	(*s)++;
	while (n-- > 0 && ((unsigned char)**s & 0xc0) == 0x80) {
		c = (c << 6) | ((unsigned char)**s & 0x3f);
		(*s)++;
	}
	return c;
}

/* The next character of s, lowercased and without its accent (ASCII), or
 * the code point itself for other scripts. */
static uint32_t fold_next(const char **s)
{
	uint32_t c = utf8_cp(s);
	char f;

	if (c >= 'A' && c <= 'Z')
		return c + 32;
	if (c >= 0x80 && (f = fold_accent(c)))
		return (uint32_t)(unsigned char)f;
	return c;
}

void games_letter(const char *name, char *out, size_t n)
{
	const char *s = name ? name : "";
	uint32_t c;

	/* the first letter or digit: "'Splosion Man" is under S, "#" too */
	do {
		c = fold_next(&s);
	} while (c && c < 0x80 && !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')));
	if (!n)
		return;
	if (c >= 'a' && c <= 'z') {
		snprintf(out, n, "%c", (char)(c - 32));
	} else if (c >= 0x80) {
		/* another script: the character itself */
		const char *p = name, *start;

		do {
			start = p;
		} while (fold_next(&p) != c && *p);
		snprintf(out, n, "%.*s", (int)(p - start), start);
	} else {
		snprintf(out, n, "#");
	}
}

bool games_match(const char *name, const char *query)
{
	if (!query || !*query)
		return true;
	for (const char *h = name ? name : ""; *h; ) {
		const char *a = h, *b = query;
		uint32_t ca, cb;

		for (;;) {
			const char *bn = b;

			cb = fold_next(&bn);
			if (!cb)
				return true;
			ca = fold_next(&a);
			if (ca != cb)
				break;
			b = bn;
		}
		fold_next(&h);
	}
	return false;
}

static int cmp_strp(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

void games_film_info(struct arena *a, struct game *g, const char *nfo)
{
	struct xml_doc *doc = xml_load(nfo);
	const struct xml_node *m = doc && doc->root && !strcmp(doc->root->name, "movie") ? doc->root : NULL;
	const char *v;
	char t[256];

	if (!m) {
		if (doc)
			LOGW("games: %s has no <movie>", nfo);
		xml_free(doc);
		return;
	}
	games_clean_name(g->path, t, sizeof(t));
	if ((v = xml_child_text(m, "title")) && *v && (!g->name || !strcmp(g->name, t)))
		g->name = arena_strdup(a, v);
	if (!g->desc && (v = xml_child_text(m, "plot")) && *v)
		g->desc = arena_strdup(a, v);
	if (!g->genre && (v = xml_child_text(m, "genre")) && *v)
		g->genre = arena_strdup(a, v);
	if (!g->developer && (v = xml_child_text(m, "director")) && *v)
		g->developer = arena_strdup(a, v);
	if (!g->players && (v = xml_child_text(m, "runtime")) && atoi(v) > 0)
		g->players = arena_strdup(a, v);
	if (g->rating <= 0 && (v = xml_child_text(m, "rating")) && atof(v) > 0)
		g->rating = (float)MIN(atof(v) / 10, 1.0);
	if (!g->releasedate) {
		int y, mo, d;

		if ((v = xml_child_text(m, "premiered")) && sscanf(v, "%4d-%2d-%2d", &y, &mo, &d) == 3)
			snprintf(t, sizeof(t), "%04d%02d%02d", y, mo, d);
		else if ((v = xml_child_text(m, "year")) && sscanf(v, "%4d", &y) == 1)
			snprintf(t, sizeof(t), "%04d0101", y);
		else
			t[0] = 0;
		g->releasedate = parse_es_date(t);
	}
	xml_free(doc);
}

/* Covers downloaded by rsos-covers (Settings > Game lists > Download game
 * covers, Choose cover): <rom_dir>/media/covers/<ROM file name without
 * extension>.jpg, or a .png of the player's own, for the games the
 * gamelist.xml gave no image; for videos also their details (.nfo). One
 * readdir; the folder joins the change detection (and the scan cache's
 * validation). */
static void apply_covers(struct scan *sc, const char *rom_dir)
{
	/* .png first: a picture of the player's own wins over a download */
	static const char *const exts[] = { "png", "jpg" };
	char dir[1024], **names = NULL;
	bool film = systems_is_movies(sc->system);
	int n = 0, cap = 0;
	struct stat st;
	struct dirent *de;
	DIR *d;

	snprintf(dir, sizeof(dir), "%s/media/covers", rom_dir);
	if (stat(dir, &st) < 0) {
		sc->incomplete |= errno != ENOENT && errno != ENOTDIR;
		return;
	}
	if (!S_ISDIR(st.st_mode))
		return;
	dir_add(sc, dir, &st);
	d = opendir(dir);
	if (!d) {
		sc->incomplete = true;
		return;
	}
	while ((errno = 0, de = readdir(d))) {
		if (de->d_name[0] == '.')
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 256;
			names = xrealloc(names, sizeof(char *) * (size_t)cap);
		}
		names[n++] = xstrdup(de->d_name);
	}
	sc->incomplete |= errno != 0;
	closedir(d);
	qsort(names, (size_t)n, sizeof(char *), cmp_strp);
	for (int i = 0; n && i < sc->n; i++) {
		struct game *g = &sc->games[i];
		const char *base = strrchr(g->path, '/');
		char stem[512], want[600], *dot, *key = want;

		if (g->image && !film)
			continue;
		strlcpy_(stem, base ? base + 1 : g->path, sizeof(stem));
		dot = strrchr(stem, '.');
		if (dot && dot != stem)
			*dot = 0;
		if (film) {
			snprintf(want, sizeof(want), "%s.nfo", stem);
			if (bsearch(&key, names, (size_t)n, sizeof(char *), cmp_strp)) {
				char nfo[1700];

				snprintf(nfo, sizeof(nfo), "%s/%s", dir, want);
				games_film_info(sc->a, g, nfo);
			}
			if (g->image)
				continue;
		}
		for (size_t e = 0; e < ARRAY_SIZE(exts); e++) {
			snprintf(want, sizeof(want), "%s.%s", stem, exts[e]);
			if (bsearch(&key, names, (size_t)n, sizeof(char *), cmp_strp)) {
				g->image = arena_printf(sc->a, "%s/%s", dir, want);
				break;
			}
		}
	}
	for (int i = 0; i < n; i++)
		free(names[i]);
	free(names);
}

struct gamelist *games_load(const char *system, const char *rom_dir,
			    const char *cache_dir, const char *alt_gamelists,
			    struct games_load_stats *st)
{
	struct gamelist *gl;
	struct scan sc;
	char glpath[1024];
	int64_t t0 = ui_now_us(), t;
	bool have_gl = false;
	struct games_load_stats dummy;

	if (!st)
		st = &dummy;
	memset(st, 0, sizeof(*st));
	if (!dir_exists(rom_dir)) {
		st->dir_us = st->total_us = ui_now_us() - t0;
		return NULL;
	}
	st->dir_us = ui_now_us() - t0;
	if (cache_dir && (gl = cache_load(cache_dir, system, rom_dir, st))) {
		gl->load_us = st->total_us = ui_now_us() - t0;
		st->from_cache = true;
		for (int i = 0; i < gl->n; i++)
			if (gl->games[i].image || gl->games[i].desc)
				gl->has_media = true;
		return gl;
	}
	gl = xcalloc(1, sizeof(*gl));
	arena_init(&gl->arena, 65536);
	strlcpy_(gl->system, system, sizeof(gl->system));
	strlcpy_(gl->rom_dir, rom_dir, sizeof(gl->rom_dir));
	memset(&sc, 0, sizeof(sc));
	sc.system = gl->system;
	sc.root = gl->rom_dir;
	sc.a = &gl->arena;
	t = ui_now_us();
	fswarm(&rom_dir, 1, FSW_CHILDREN, NULL);   /* one folder per game: all in a few reads */
	scan_dir(&sc, rom_dir, 0);
	drop_playlist_files(&sc);
	st->scan_us = ui_now_us() - t;
	st->ndirs = sc.ndirs;

	t = ui_now_us();
	snprintf(glpath, sizeof(glpath), "%s/gamelist.xml", rom_dir);
	if (file_exists(glpath)) {
		have_gl = true;
	} else if (alt_gamelists) {
		snprintf(glpath, sizeof(glpath), "%s/%s/gamelist.xml", alt_gamelists, system);
		have_gl = file_exists(glpath);
	}
	if (have_gl)
		apply_gamelist(&sc, glpath);
	apply_covers(&sc, rom_dir);
	st->xml_us = ui_now_us() - t;
	/* hidden games (gamelist.xml hidden=true) stay in the list, flagged: the
	 * loader drops them unless "Show hidden games" is on (ES) */
	for (int i = 0; i < sc.n; i++)
		sc.games[i].system = gl->system;
	gl->games = sc.games;
	gl->n = sc.n;
	games_sort(gl, false);
	for (int i = 0; i < gl->n; i++)
		if (gl->games[i].image || gl->games[i].desc)
			gl->has_media = true;
	/* A bare empty folder is remembered by the carousel snapshot's mtime.
	 * Do not overwrite a populated alias's per-system cache with it when
	 * the loader checks an image-created primary folder before the alias.
	 * Nor a list that lacks games: with the drive back, its folders look
	 * unchanged and the games would stay away until a refresh. */
	gl->incomplete = sc.incomplete;
	if (sc.incomplete)
		LOGW("games: %s: %s could not be read completely, read again at the next start", system, rom_dir);
	else if (cache_dir && (gl->n || sc.ndirs > 1 || have_gl)) {
		t = ui_now_us();
		gl->cache_written = cache_save(cache_dir, &sc, have_gl ? glpath : NULL, gl);
		st->save_us = ui_now_us() - t;
	}
	for (int i = 0; i < sc.ndirs; i++) {
		gl_add_dir(gl, sc.dirs[i], sc.dir_mtime[i]);
		free(sc.dirs[i]);
	}
	if (have_gl) {
		strlcpy_(gl->glpath, glpath, sizeof(gl->glpath));
		gamelist_stat(glpath, &gl->gl_mtime, &gl->gl_size);
	} else {
		gl->gl_mtime = gl->gl_size = -1;
	}
	free(sc.dirs);
	free(sc.dir_mtime);
	for (int i = 0; i < sc.nhide; i++)
		free(sc.hide[i]);
	free(sc.hide);
	gl->load_us = st->total_us = ui_now_us() - t0;
	return gl;
}

void games_free(struct gamelist *gl)
{
	if (!gl)
		return;
	for (int i = 0; i < gl->ndirs; i++)
		free(gl->dirs[i]);
	free(gl->dirs);
	free(gl->dir_mtime);
	free(gl->games);
	arena_free(&gl->arena);
	free(gl);
}

static bool str_eq(const char *a, const char *b)
{
	return a == b || (a && b && !strcmp(a, b));
}

static int32_t rating_q(float r)
{
	return (int32_t)(r * 100000.0f + (r < 0 ? -0.5f : 0.5f));
}

static bool game_eq(const struct game *x, const struct game *y)
{
	return str_eq(x->path, y->path) && str_eq(x->name, y->name) && str_eq(x->desc, y->desc) &&
	       str_eq(x->image, y->image) && str_eq(x->thumbnail, y->thumbnail) &&
	       str_eq(x->marquee, y->marquee) && str_eq(x->video, y->video) &&
	       str_eq(x->developer, y->developer) && str_eq(x->publisher, y->publisher) &&
	       str_eq(x->genre, y->genre) && str_eq(x->players, y->players) &&
	       /* the scan cache keeps ratings in 1/100000 */
	       rating_q(x->rating) == rating_q(y->rating) &&
	       x->releasedate == y->releasedate &&
	       x->lastplayed == y->lastplayed && x->playcount == y->playcount &&
	       x->favorite == y->favorite && x->hidden == y->hidden && x->kidgame == y->kidgame &&
	       str_eq(x->core, y->core);
}

bool games_equal(const struct gamelist *a, const struct gamelist *b)
{
	if (!a || !b)
		return a == b;
	if (a->n != b->n)
		return false;
	for (int i = 0; i < a->n; i++)
		if (!game_eq(&a->games[i], &b->games[i]))
			return false;
	return true;
}

static const char *dup_or_null(struct arena *a, const char *s)
{
	return s ? arena_strdup(a, s) : NULL;
}

void games_merge(struct gamelist *dst, const struct gamelist *src)
{
	int n;

	if (!dst || !src || src == dst)
		return;
	if (src->n) {
		n = dst->n + src->n;
		dst->games = xrealloc(dst->games, (size_t)n * sizeof(*dst->games));
		for (int i = 0; i < src->n; i++) {
			const struct game *s = &src->games[i];
			struct game *g = &dst->games[dst->n + i];

			*g = *s;
			g->system = dst->system;
			g->path = dup_or_null(&dst->arena, s->path);
			g->rel = dup_or_null(&dst->arena, s->rel);
			g->name = dup_or_null(&dst->arena, s->name);
			g->desc = dup_or_null(&dst->arena, s->desc);
			g->image = dup_or_null(&dst->arena, s->image);
			g->thumbnail = dup_or_null(&dst->arena, s->thumbnail);
			g->marquee = dup_or_null(&dst->arena, s->marquee);
			g->video = dup_or_null(&dst->arena, s->video);
			g->developer = dup_or_null(&dst->arena, s->developer);
			g->publisher = dup_or_null(&dst->arena, s->publisher);
			g->genre = dup_or_null(&dst->arena, s->genre);
			g->players = dup_or_null(&dst->arena, s->players);
			g->core = dup_or_null(&dst->arena, s->core);
			g->scale = dup_or_null(&dst->arena, s->scale);
			g->cpu = dup_or_null(&dst->arena, s->cpu);
		}
		dst->n = n;
		dst->has_media |= src->has_media;
	}
	/* change detection covers the merged folders too */
	if (src->ndirs) {
		n = dst->ndirs + src->ndirs;
		dst->dirs = xrealloc(dst->dirs, (size_t)n * sizeof(*dst->dirs));
		dst->dir_mtime = xrealloc(dst->dir_mtime, (size_t)n * sizeof(*dst->dir_mtime));
		for (int i = 0; i < src->ndirs; i++) {
			dst->dirs[dst->ndirs + i] = xstrdup(src->dirs[i]);
			dst->dir_mtime[dst->ndirs + i] = src->dir_mtime[i];
		}
		dst->ndirs = n;
	}
	dst->from_cache = dst->from_cache && src->from_cache;
}

uint64_t games_digest(const struct gamelist *gl, uint64_t h)
{
	if (!gl)
		return hash64("", 0, h);
	h = hash64(&gl->n, sizeof(gl->n), h);
	for (int i = 0; i < gl->n; i++) {
		const struct game *g = &gl->games[i];
		int flags = g->favorite | g->kidgame << 1 | g->hidden << 2;

		h = hash64_str(g->path, h);
		h = hash64_str(g->name, h);
		h = hash64_str(g->desc ? g->desc : "", h);
		h = hash64_str(g->image ? g->image : "", h);
		h = hash64(&flags, sizeof(flags), h);
		h = hash64(&g->playcount, sizeof(g->playcount), h);
		h = hash64(&g->lastplayed, sizeof(g->lastplayed), h);
	}
	return h;
}

/* --------------------------------------------------------------- gamedb */
struct dbent {
	char *system, *rel;
	const char *core;             /* interned (gamedb.cores), never freed alone */
	int64_t lastplayed;
	int playcount;
	bool favorite;
	/* batch 2 */
	int64_t playtime;             /* seconds */
	bool hidden;
	const char *scale, *cpu;      /* interned like core */
};

struct gamedb {
	char path[1024];
	struct dbent *e;
	int n, cap;
	bool dirty;
	/* Core ids, interned for the database's lifetime: list entries and
	 * the Favorites / Last played copies all point at them (review F-H2:
	 * changing a game's core freed a string the copies still used). */
	char **cores;
	int ncores, cap_cores;
	bool read_failed;             /* the file exists but could not be read */
};

static const char *db_intern_core(struct gamedb *db, const char *core)
{
	for (int i = 0; i < db->ncores; i++)
		if (!strcmp(db->cores[i], core))
			return db->cores[i];
	if (db->ncores == db->cap_cores) {
		db->cap_cores = db->cap_cores ? db->cap_cores * 2 : 16;
		db->cores = xrealloc(db->cores, sizeof(*db->cores) * (size_t)db->cap_cores);
	}
	db->cores[db->ncores] = xstrdup(core);
	return db->cores[db->ncores++];
}

static struct dbent *db_find(struct gamedb *db, const char *system, const char *rel, bool create)
{
	for (int i = 0; i < db->n; i++)
		if (!strcmp(db->e[i].system, system) && !strcmp(db->e[i].rel, rel))
			return &db->e[i];
	if (!create)
		return NULL;
	if (db->n == db->cap) {
		db->cap = db->cap ? db->cap * 2 : 64;
		db->e = xrealloc(db->e, sizeof(*db->e) * (size_t)db->cap);
	}
	memset(&db->e[db->n], 0, sizeof(db->e[0]));
	db->e[db->n].system = xstrdup(system);
	db->e[db->n].rel = xstrdup(rel);
	return &db->e[db->n++];
}

struct gamedb *gamedb_open(const char *path)
{
	struct gamedb *db = xcalloc(1, sizeof(*db));
	char *buf, *save = NULL, *line;
	bool from_bak;
	int err;

	strlcpy_(db->path, path, sizeof(db->path));
	buf = file_read_user(path, NULL, &err, &from_bak);
	/* read error: the favourites and history come from the .bak if it can
	 * be read, and the file is never rewritten (review F-M7: the next save
	 * used to erase them all) */
	db->read_failed = err && err != -ENOENT;
	if (!buf)
		return db;
	/* system \t rel \t favorite \t lastplayed \t playcount \t core
	 * [\t playtime \t hidden \t scale \t cpu] (batch 2; older files have 6) */
	for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *f[10] = { 0 };
		int nf = 0;
		char *p = line;
		struct dbent *e;

		if (line[0] == '#')
			continue;
		while (nf < 10) {
			f[nf++] = p;
			p = strchr(p, '\t');
			if (!p)
				break;
			*p++ = 0;
		}
		if (nf < 2 || !*f[0] || !*f[1])
			continue;
		/* doom, cavestory and native are one list now ("ports"): what was
		 * kept for their games (favorites, play time...) is theirs still */
		e = db_find(db, systems_is_ports_member(f[0]) ? "ports" : f[0], f[1], true);
		e->favorite = nf > 2 && atoi(f[2]);
		e->lastplayed = nf > 3 ? strtoll(f[3], NULL, 10) : 0;
		e->playcount = nf > 4 ? atoi(f[4]) : 0;
		if (nf > 5 && *str_trim(f[5]))
			e->core = db_intern_core(db, str_trim(f[5]));
		e->playtime = nf > 6 ? MAX(0, strtoll(f[6], NULL, 10)) : 0;
		e->hidden = nf > 7 && atoi(f[7]);
		if (nf > 8 && *str_trim(f[8]))
			e->scale = db_intern_core(db, str_trim(f[8]));
		if (nf > 9 && *str_trim(f[9]))
			e->cpu = db_intern_core(db, str_trim(f[9]));
	}
	free(buf);
	return db;
}

void gamedb_close(struct gamedb *db)
{
	if (!db)
		return;
	for (int i = 0; i < db->n; i++) {
		free(db->e[i].system);
		free(db->e[i].rel);
	}
	for (int i = 0; i < db->ncores; i++)
		free(db->cores[i]);
	free(db->cores);
	free(db->e);
	free(db);
}

void gamedb_apply(struct gamedb *db, struct gamelist *gl)
{
	if (!db || !gl)
		return;
	for (int i = 0; i < gl->n; i++) {
		struct game *g = &gl->games[i];
		struct dbent *e = db_find(db, g->system, g->rel, false);

		if (!e)
			continue;
		g->favorite = e->favorite || g->favorite;
		if (e->lastplayed > g->lastplayed)
			g->lastplayed = e->lastplayed;
		if (e->playcount > g->playcount)
			g->playcount = e->playcount;
		g->core = e->core;
		g->playtime = e->playtime;
		g->hidden = e->hidden || g->hidden;
		g->scale = e->scale;
		g->cpu = e->cpu;
	}
}

void gamedb_add_playtime(struct gamedb *db, struct game *g, int64_t seconds)
{
	struct dbent *e;

	if (seconds <= 0)
		return;
	e = db_find(db, g->system, g->rel, true);
	e->playtime += seconds;
	g->playtime = e->playtime;
	db->dirty = true;
}

int64_t gamedb_playtime(struct gamedb *db, const char *system, const char *rel)
{
	struct dbent *e = db_find(db, system, rel, false);

	return e ? e->playtime : 0;
}

void gamedb_set_hidden(struct gamedb *db, struct game *g, bool hidden)
{
	struct dbent *e = db_find(db, g->system, g->rel, true);

	e->hidden = hidden;
	g->hidden = hidden;
	db->dirty = true;
}

void gamedb_set_scale(struct gamedb *db, struct game *g, const char *scale)
{
	struct dbent *e = db_find(db, g->system, g->rel, true);

	e->scale = scale && *scale ? db_intern_core(db, scale) : NULL;
	g->scale = e->scale;
	db->dirty = true;
}

void gamedb_set_cpu(struct gamedb *db, struct game *g, const char *cpu)
{
	struct dbent *e = db_find(db, g->system, g->rel, true);

	e->cpu = cpu && *cpu && strcmp(cpu, "auto") ? db_intern_core(db, cpu) : NULL;
	g->cpu = e->cpu;
	db->dirty = true;
}

/* A deleted game: its line goes (the play time, the favorite...). */
bool gamedb_rename(struct gamedb *db, const char *system, const char *rel, const char *new_rel)
{
	struct dbent *e = db_find(db, system, rel, false), *clash;

	if (!e)
		return false;
	/* an entry already under the new name (a game of that name existed
	 * once): it goes, the renamed game's data win */
	if ((clash = db_find(db, system, new_rel, false)) && clash != e) {
		/* removed, not emptied: db_find() returns the first entry of a
		 * name, the renamed game's data were out of reach behind it */
		free(clash->system);
		free(clash->rel);
		db->n--;
		memmove(clash, clash + 1, sizeof(*clash) * (size_t)(&db->e[db->n] - clash));
		if (e > clash)
			e--;
	}
	free(e->rel);
	e->rel = xstrdup(new_rel);
	db->dirty = true;
	return true;
}

void gamedb_forget(struct gamedb *db, const char *system, const char *rel)
{
	struct dbent *e = db_find(db, system, rel, false);

	if (!e)
		return;
	e->favorite = e->hidden = false;
	e->lastplayed = e->playtime = 0;
	e->playcount = 0;
	e->core = e->scale = e->cpu = NULL;
	db->dirty = true;
}

void gamedb_set_favorite(struct gamedb *db, struct game *g, bool fav)
{
	struct dbent *e = db_find(db, g->system, g->rel, true);

	e->favorite = fav;
	g->favorite = fav;
	db->dirty = true;
}

void gamedb_set_core(struct gamedb *db, struct game *g, const char *core)
{
	struct dbent *e = db_find(db, g->system, g->rel, true);

	/* the old string stays valid: other copies of this game may use it
	 * until the lists are rebuilt (gamedb_apply) */
	e->core = core && *core ? db_intern_core(db, core) : NULL;
	g->core = e->core;
	db->dirty = true;
}

void gamedb_played(struct gamedb *db, struct game *g, int64_t when)
{
	struct dbent *e = db_find(db, g->system, g->rel, true);

	e->lastplayed = when;
	e->playcount = MAX(e->playcount, g->playcount) + 1;
	g->lastplayed = when;
	g->playcount = e->playcount;
	db->dirty = true;
}

int gamedb_save(struct gamedb *db)
{
	struct wbuf b = { 0 };
	char dir[1024];
	int r;

	if (!db->dirty)
		return 0;
	if (db->read_failed) {
		LOGW("gamedb: %s could not be read at start: not rewritten", db->path);
		return -EIO;
	}
	{
		static const char hdr[] = "# RetroStoneOS per-game data: system, path, favorite, lastplayed, playcount, "
					  "core, playtime, hidden, scale, cpu\n";

		wb_put(&b, hdr, sizeof(hdr) - 1);
	}
	for (int i = 0; i < db->n; i++) {
		struct dbent *e = &db->e[i];
		char line[2048];
		int l;

		if (!e->favorite && !e->lastplayed && !e->playcount && !e->core && !e->playtime && !e->hidden &&
		    !e->scale && !e->cpu)
			continue;
		l = snprintf(line, sizeof(line), "%s\t%s\t%d\t%lld\t%d\t%s\t%lld\t%d\t%s\t%s\n", e->system, e->rel,
			     e->favorite ? 1 : 0, (long long)e->lastplayed, e->playcount,
			     e->core ? e->core : "", (long long)e->playtime, e->hidden ? 1 : 0,
			     e->scale ? e->scale : "", e->cpu ? e->cpu : "");
		wb_put(&b, line, (size_t)MIN(l, (int)sizeof(line) - 1));
	}
	path_dirname(db->path, dir, sizeof(dir));
	mkdir_p(dir);
	r = file_write_atomic_bak(db->path, b.p, b.len);
	free(b.p);
	if (r == 0)
		db->dirty = false;
	return r;
}

void gamedb_each(struct gamedb *db, bool favorites, gamedb_iter_fn fn, void *user)
{
	for (int i = 0; i < db->n; i++) {
		struct dbent *e = &db->e[i];

		if (favorites ? e->favorite : e->lastplayed > 0)
			fn(e->system, e->rel, e->lastplayed, user);
	}
}

bool games_changed(const struct gamelist *gl)
{
	struct stat st;
	int64_t mt, sz;

	if (!gl)
		return false;
	for (int i = 0; i < gl->ndirs; i++) {
		ui_alive();
		if (stat(gl->dirs[i], &st) < 0 || games_dir_stamp(gl->dirs[i], &st) != gl->dir_mtime[i])
			return true;
	}
	gamelist_stat(gl->glpath[0] ? gl->glpath : NULL, &mt, &sz);
	return mt != gl->gl_mtime || sz != gl->gl_size;
}

void games_invalidate(const char *cache_dir, const char *system)
{
	char p[1024];

	cache_file(cache_dir, system, p, sizeof(p));
	unlink(p);
}
