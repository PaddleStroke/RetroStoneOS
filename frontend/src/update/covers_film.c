/*
 * covers_film.c - films for rsos-covers: the poster, the description and the
 * details of the videos in roms/movies (docs/movies.md).
 *
 * Both sources are open to everyone, without an account or a key:
 *   en.wikipedia.org     finds the film: its article has the poster and the
 *                        description (the article's introduction), and says
 *                        how long the film is, its genre and director;
 *   query.wikidata.org   the data set behind it: release date, genres,
 *                        directors, review scores. When it is busy the film
 *                        only goes without its stars.
 * What is sent: the title and the year of the file name, nothing else.
 *
 * Wikimedia lets a program without a contact address make 10 requests a
 * minute (mediawiki.org, Wikimedia APIs/Rate limits). So a batch of videos
 * shares its requests: one asks for the articles their titles would have
 * ("Heat", "Heat (film)", "Heat (1995 film)"), one for the descriptions, one
 * for the details; only a title that is not found so is searched for by
 * itself. get() keeps to the limit and waits when the server says so.
 *
 * The details go into <file name>.nfo next to the poster, in Kodi's layout
 * (<movie><title>, <plot>, <year>, <premiered>, <genre>, <director>,
 * <runtime>, <rating>): ui/games.c shows them.
 *
 * Tests: RSOS_FILMS_URL=http://127.0.0.1:PORT takes both sources' place,
 * RSOS_FILMS_PER_MINUTE changes the limit.
 */
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "covers_film.h"
#include "covers_img.h"
#include "json.h"

#define PAGES_MAX 20
#define SEARCH_MAX 8
#define TITLES_MAX 50                 /* in one request */
#define URL_MAX 2000
#define REQUESTS_A_MINUTE 10
#define PLOT_MAX 700
#define JSON_MAX (2u * 1024 * 1024)
#define POSTER_MAX (8u * 1024 * 1024)

enum { NOT_A_FILM = 0, FILM, SERIES };

struct page {
	char title[256], item[24], poster[700];
	char also[3][200];            /* titles that lead to it ("Star Wars A New Hope") */
	int id;
	char *text;                   /* the article's introduction */
	int year, kind;
	int minutes;                  /* the length in its box of facts, 0: none */
	bool complete;                /* texts_get() asked for it */
};

struct details {
	char date[16];                /* 1999-03-31 */
	char genre[64], directors[128];
	int minutes;
	double rating;                /* 0..10, 0: none */
};

static int film_year(const char *s)
{
	int y;

	for (int i = 0; i < 4; i++)
		if (!isdigit((unsigned char)s[i]))
			return 0;
	y = atoi(s);
	return !isdigit((unsigned char)s[4]) && y >= 1888 && y <= 2039 ? y : 0;
}

/* the first year in s, 0: none */
static int find_year(const char *s, size_t max)
{
	for (size_t i = 0; s[i] && i < max; i++)
		if (isdigit((unsigned char)s[i]) && (!i || !isalnum((unsigned char)s[i - 1])) && film_year(s + i))
			return film_year(s + i);
	return 0;
}

/* ------------------------------------------------------------ file names */
/* "S01E02", "s1e2", "1x02" */
static bool episode_tag(const char *w, int *season, int *episode)
{
	int s = 0, e = 0, n = 0;

	if (((sscanf(w, "%*1[sS]%2d%*1[eE]%3d%n", &s, &e, &n) == 2 && n) ||
	     (n = 0, sscanf(w, "%2dx%3d%n", &s, &e, &n) == 2 && n)) && !isalnum((unsigned char)w[n])) {
		*season = s;
		*episode = e;
		return e > 0;
	}
	return false;
}

/* The words after the title in the names of video files. */
static bool release_tag(const char *w, bool after_year)
{
	static const char *const tags[] = {
		"4k", "uhd", "hdr", "hdr10", "bluray", "blu-ray", "brrip", "bdrip", "bdremux", "remux", "dvdrip",
		"dvdscr", "webrip", "web-dl", "webdl", "hdtv", "hdrip", "x264", "x265", "h264", "h265", "h.264",
		"h.265", "hevc", "avc", "xvid", "divx", "aac", "ac3", "dts", "10bit", "8bit",
	};
	/* words of titles too: only behind the year */
	static const char *const late[] = {
		"web", "dvd", "proper", "repack", "extended", "unrated", "uncut", "remastered", "imax", "multi",
		"dual", "limited", "internal",
	};
	size_t l = strcspn(w, "-"), d = strspn(w, "0123456789");

	if ((d == 3 || d == 4) && (w[d] == 'p' || w[d] == 'i') && !isalnum((unsigned char)w[d + 1]))
		return true;
	for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++)
		if (!strcasecmp(w, tags[i]) || (strlen(tags[i]) == l && !strncasecmp(w, tags[i], l)))
			return true;
	for (size_t i = 0; after_year && i < sizeof(late) / sizeof(late[0]); i++)
		if (!strcasecmp(w, late[i]))
			return true;
	return false;
}

/* "The.Matrix.1999.1080p.BluRay.x264-GRP" -> "The Matrix", 1999;
 * "Heat (1995) [remastered]" -> "Heat", 1995; "Show - S01E02 - Pilot" ->
 * "Show", 1, 2. */
void film_parse_name(const char *stem, struct film_name *q)
{
	char s[400], *w[64], *save = NULL;
	int nw = 0, end, dots = 0, spaces = 0, year_at = -1;
	size_t o = 0;

	memset(q, 0, sizeof(*q));
	for (const char *p = stem; *p; p++) {
		dots += *p == '.' || *p == '_';
		spaces += *p == ' ';
	}
	for (const char *p = stem; *p && o + 2 < sizeof(s); p++) {
		if (*p == '[' || *p == '{' || *p == '(') {
			const char close = *p == '[' ? ']' : *p == '{' ? '}' : ')', *c = strchr(p, close);

			if (c) {
				int y = c - p == 5 ? film_year(p + 1) : 0;

				/* "(1995)": the title ends here */
				if (y && o) {
					q->year = y;
					break;
				}
				p = c;
				s[o++] = ' ';
				continue;
			}
		}
		s[o++] = *p == '_' || (*p == '.' && dots > spaces) ? ' ' : *p;
	}
	s[o] = 0;
	for (char *t = strtok_r(s, " ", &save); t && nw < 64; t = strtok_r(NULL, " ", &save))
		if (strcmp(t, "-") || nw)
			w[nw++] = t;
	for (end = 0; end < nw; end++) {
		if (end && (episode_tag(w[end], &q->season, &q->episode) || release_tag(w[end], year_at >= 0)))
			break;
		/* the last one counts: "2001 A Space Odyssey 1968" */
		if (end && !q->year && film_year(w[end]) && !w[end][4])
			year_at = end;
	}
	if (year_at > 0 && !q->episode) {
		q->year = film_year(w[year_at]);
		end = year_at;
	}
	while (end > 1 && !strcmp(w[end - 1], "-"))
		end--;
	o = 0;
	for (int i = 0; i < end && o < sizeof(q->title); i++)
		o += (size_t)snprintf(q->title + o, sizeof(q->title) - o, "%s%s", i ? " " : "", w[i]);
}

/* -------------------------------------------------------------- requests */
static const char *test_server(void)
{
	const char *t = getenv("RSOS_FILMS_URL");

	return t && !strncmp(t, "http://127.0.0.1:", 17) ? t : NULL;
}

static bool wait_ms(int ms, const volatile int *cancel)
{
	for (; ms > 0 && !*cancel; ms -= 100)
		nanosleep(&(struct timespec){ 0, (ms < 100 ? ms : 100) * 1000000L }, NULL);
	return !*cancel;
}

static int64_t now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Not more than REQUESTS_A_MINUTE to the two sources; the posters, from a
 * server of their own, one a second. */
static bool take_turn(bool api, const volatile int *cancel)
{
	static int64_t at[REQUESTS_A_MINUTE], last_poster;
	static int next;
	const char *t = getenv("RSOS_FILMS_PER_MINUTE");
	int minute = t && atoi(t) > REQUESTS_A_MINUTE ? 60500 * REQUESTS_A_MINUTE / atoi(t) : 60500;
	int64_t since = now_ms() - (api ? at[next] : last_poster), gap = api ? minute : minute / 60;

	if ((api ? at[next] : last_poster) && since < gap && !wait_ms((int)(gap - since), cancel))
		return false;
	if (api) {
		at[next] = now_ms();
		next = (next + 1) % REQUESTS_A_MINUTE;
	} else {
		last_poster = now_ms();
	}
	return true;
}

static enum rsu_err get(const char *url, bool api, struct membuf *m, char *err, size_t errn)
{
	struct http_opts o;
	struct http_resp r;
	enum rsu_err e = RSU_OK;

	http_opts_init(&o);
	o.timeout_ms = 20000;
	o.user_agent = "film-info/1.0";
	o.accept = api ? "application/json" : NULL;
	o.allow_http = test_server() != NULL;
	for (int attempt = 0; attempt < 4; attempt++) {
		int s;

		if (!take_turn(api, o.cancel))
			return RSU_E_CANCELLED;
		m->len = 0;
		e = http_get(&o, url, 0, -1, NULL, mem_data, m, &r, err, errn);
		if (e != RSU_E_HTTP || (r.status != 429 && r.status != 503))
			return e;
		/* too many requests: as long as it says, and longer each time */
		s = r.retry_after > 5 << attempt ? r.retry_after : 5 << attempt;
		if (s > 90 || attempt == 3)
			return e;
		fprintf(stderr, "rsos-covers: %s: waiting %d s\n", err, s);
		if (!wait_ms(s * 1000, o.cancel))
			return RSU_E_CANCELLED;
	}
	return e;
}

static struct json *get_json(const char *url, enum rsu_err *ep, char *err, size_t errn)
{
	struct membuf m = { .max = JSON_MAX };
	struct json *j = NULL;

	*ep = get(url, true, &m, err, errn);
	if (!*ep) {
		j = m.b ? json_parse(m.b, m.len, err, errn) : NULL;
		if (!j)
			*ep = RSU_E_NETWORK;   /* a login page of the WiFi, for example */
	}
	free(m.b);
	return j;
}

/* --------------------------------------------------------- the articles */
static bool has(const char *s, const char *word)
{
	size_t l = strlen(word);

	for (const char *p = s; (p = strstr(p, word)); p++)
		if ((p == s || !isalnum((unsigned char)p[-1])) && !isalnum((unsigned char)p[l]))
			return true;
	return false;
}

/* What an article is about: its short description ("1999 film by the
 * Wachowskis", "American crime drama TV series (2008-2013)") up to the first
 * "by", "in"..., without one the first sentence ("Heat is a 1995 American
 * film"), and the brackets of its title ("Heat (1995 film)"). */
static int kind_of(const char *title, const char *desc, const char *text)
{
	static const char *const ends[] = { " by ", " in ", " to ", " of ", " about ", " based ", " from ", " written ",
					    " directed ", " that ", " produced ", ". " };
	static const char *const no[] = { "franchise", "soundtrack", "album", "song", "novel", "book", "character",
					  "characters", "film series", "festival", "studio", "director", "actor",
					  "actress", "producer", "score", "episodes", "episode", "season", "game",
					  "company", "filmography", "manga", "comic", "comics", "magazine", "award",
					  "list" };
	char s[400], tag[80] = "";
	const char *p = strrchr(title, '(');
	size_t cut;

	if (p && title[strlen(title) - 1] == ')')
		snprintf(tag, sizeof(tag), "%s", p);
	p = desc && *desc ? desc : text ? text : "";
	if (p == text) {
		static const char *const is[] = { " is a", " was a", " is the" };

		for (size_t i = 0; i < sizeof(is) / sizeof(is[0]); i++) {
			const char *q = strstr(p, is[i]);

			if (q && q - p < 200) {
				p = q + 1;
				break;
			}
		}
	}
	snprintf(s, sizeof(s) - sizeof(tag), "%s", p);
	cut = strlen(s);
	for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++)
		if ((p = strstr(s, ends[i])) && (size_t)(p - s) < cut)
			cut = (size_t)(p - s);
	snprintf(s + cut, sizeof(s) - cut, " %s", tag);
	for (char *c = s; *c; c++)
		*c = (char)tolower((unsigned char)*c);
	for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++)
		if (has(s, no[i]))
			return NOT_A_FILM;
	if (!strncasecmp(title, "List of ", 8))
		return NOT_A_FILM;
	if (has(s, "film") || has(s, "movie") || has(s, "documentary"))
		return FILM;
	if (has(s, "series") || has(s, "miniseries") || has(s, "sitcom") || has(s, "show"))
		return SERIES;
	return NOT_A_FILM;
}

static void pages_free(struct page *p, int n)
{
	for (int i = 0; i < n; i++)
		free(p[i].text);
}

/* One article of an answer into *g; false: not a film or a series. */
static bool page_read(const struct json *p, struct page *g)
{
	const char *title = json_str(p, "title"), *desc = json_str(p, "description"), *text = json_str(p, "extract");
	const char *b, *src;
	const struct json *th, *pp;

	memset(g, 0, sizeof(*g));
	/* a title without an article is in the answer too */
	g->kind = title && !json_get(p, "missing") && !json_get(p, "invalid") ? kind_of(title, desc, text) : NOT_A_FILM;
	if (!g->kind)
		return false;
	g->id = (int)json_num(p, "pageid", 0);
	snprintf(g->title, sizeof(g->title), "%s", title);
	b = strrchr(title, '(');
	g->year = b ? find_year(b, 80) : 0;
	if (!g->year && desc)
		g->year = find_year(desc, 200);
	if (!g->year && text)
		g->year = find_year(text, 300);
	pp = json_get(p, "pageprops");
	src = pp ? json_str(pp, "wikibase_item") : NULL;
	if (src && src[0] == 'Q' && src[1] && strspn(src + 1, "0123456789") == strlen(src + 1))
		snprintf(g->item, sizeof(g->item), "%s", src);
	th = json_get(p, "thumbnail");
	src = th ? json_str(th, "source") : NULL;
	if (src)
		snprintf(g->poster, sizeof(g->poster), "%.*s", (int)strcspn(src, "?"), src);
	if (text)
		g->text = strdup(text);
	return true;
}

/* The titles asked for that lead to another article ("redirects"). */
static void aliases_read(const struct json *query, struct page *p, int n)
{
	const struct json *a = json_get(query, "redirects");

	for (a = a ? a->child : NULL; a; a = a->next) {
		const char *from = json_str(a, "from"), *to = json_str(a, "to");

		for (int i = 0; from && to && i < n; i++)
			for (int k = 0; k < 3 && !strcmp(p[i].title, to); k++)
				if (!p[i].also[k][0]) {
					snprintf(p[i].also[k], sizeof(p[i].also[k]), "%s", from);
					break;
				}
	}
}

/* A search gives each article its place ("index"). */
static int cmp_rank(const void *a, const void *b)
{
	double x = json_num(*(const struct json *const *)a, "index", 0);
	double y = json_num(*(const struct json *const *)b, "index", 0);

	return (x > y) - (x < y);
}

/* The films and series among the articles of an answer, best first. */
static int pages_read(const struct json *j, struct page *out, int max)
{
	const struct json *q = json_get(j, "query"), *arr = q ? json_get(q, "pages") : NULL;
	const struct json *list[TITLES_MAX];
	int nl = 0, n = 0;

	for (const struct json *p = arr ? arr->child : NULL; p && nl < TITLES_MAX; p = p->next)
		list[nl++] = p;
	qsort(list, (size_t)nl, sizeof(list[0]), cmp_rank);
	for (int i = 0; i < nl && n < max; i++)
		n += page_read(list[i], &out[n]);
	if (q)
		aliases_read(q, out, n);
	return n;
}

#define WIKI_ARTICLES "/w/api.php?action=query&format=json&formatversion=2&redirects=1" \
	"&prop=pageimages%%7Cdescription%%7Cpageprops%%7Cextracts&ppprop=wikibase_item&piprop=thumbnail" \
	"&pithumbsize=400&pilicense=any&pilimit=50&exintro=1&explaintext=1&exlimit=20"
/* 50 titles at once: without the texts (20 at most). These are printf formats. */
#define WIKI_TITLES "/w/api.php?action=query&format=json&formatversion=2&redirects=1" \
	"&prop=pageimages%%7Cdescription%%7Cpageprops&ppprop=wikibase_item&piprop=thumbnail" \
	"&pithumbsize=400&pilicense=any&pilimit=50"
#define WIKI_TEXTS "/w/api.php?action=query&format=json&formatversion=2" \
	"&prop=extracts%%7Crevisions&exintro=1&explaintext=1&exlimit=20&rvprop=content&rvslots=main&rvsection=0"

static const char *wiki(void)
{
	return test_server() ? test_server() : "https://en.wikipedia.org";
}

static int pages_get(const char *url, struct page *out, int max, enum rsu_err *ep, char *err, size_t errn)
{
	struct json *j = get_json(url, ep, err, errn);
	int n;

	if (!j)
		return -1;
	n = pages_read(j, out, max);
	json_free(j);
	return n;
}

/* The articles of a search, or the one called title. -1: failed */
static int articles(const char *search, const char *title, int limit, struct page *out, enum rsu_err *ep, char *err,
		    size_t errn)
{
	char enc[900], url[URL_MAX];

	url_encode(title ? title : search, enc, sizeof(enc));
	if (title)
		snprintf(url, sizeof(url), "%s" WIKI_ARTICLES "&titles=%s", wiki(), enc);
	else
		snprintf(url, sizeof(url), "%s" WIKI_ARTICLES "&generator=search&gsrnamespace=0&gsrlimit=%d&gsrsearch=%s",
			 wiki(), limit, enc);
	return pages_get(url, out, limit, ep, err, errn);
}

/* -------------------------------------------------------- which one fits */
/* How alike two titles are, 0..100 (edit distance) */
static int alike(const char *a, const char *b)
{
	int row[128], la = (int)strlen(a), lb = (int)strlen(b), l = la > lb ? la : lb;

	if (!l || lb >= 127)
		return 0;
	for (int k = 0; k <= lb; k++)
		row[k] = k;
	for (int i = 1; i <= la; i++) {
		int diag = row[0];

		row[0] = i;
		for (int k = 1; k <= lb; k++) {
			int v = diag + (a[i - 1] != b[k - 1]);

			diag = row[k];
			if (row[k] + 1 < v)
				v = row[k] + 1;
			if (row[k - 1] + 1 < v)
				v = row[k - 1] + 1;
			row[k] = v;
		}
	}
	return 100 - 100 * row[lb] / l;
}

/* How well a title is the one wanted: 100 the same, 60 the same with a
 * subtitle, 50 spelled differently, 0 another one. off: the years' distance,
 * -1: unknown. */
static int title_score(const char *title, const char *want, const char *with_year, int off)
{
	char have[256], head[256];

	norm_title(title, have, sizeof(have), NULL);
	if (!have[0])
		return 0;
	if (!strcmp(have, want))
		return off > 1 ? 0 : 100;     /* a film of the same name */
	if (!strcmp(have, with_year))
		return 100;                   /* "Wonder Woman 1984" */
	snprintf(head, sizeof(head), "%.*s", (int)strcspn(title, ":"), title);
	norm_title(head, have, sizeof(have), NULL);
	if (off == 0 && !strcmp(have, want))
		return 60;                    /* "Dune: Part One" */
	norm_title(title, have, sizeof(have), NULL);
	if (off <= 1 && alike(want, have) >= (off == 0 ? 70 : 85))
		return 50;                    /* "Se7en" */
	return 0;
}

/* The article of the video, -1: none that is surely it. A wrong film is worse
 * than none (Poster and description lets the player choose), so another title
 * only counts with the same year. */
static int best_page(const struct film_name *q, const struct page *p, int n)
{
	char want[256], with_year[256] = "", t[260];
	int best = -1, best_score = 0;

	norm_title(q->title, want, sizeof(want), NULL);
	if (!want[0])
		return -1;
	if (q->year) {
		snprintf(t, sizeof(t), "%.199s %d", q->title, q->year);
		norm_title(t, with_year, sizeof(with_year), NULL);
	}
	for (int i = 0; i < n; i++) {
		int off = q->year && p[i].year ? abs(q->year - p[i].year) : -1, score;

		if (q->episode) {
			if (p[i].kind != SERIES)
				continue;
			off = -1;             /* the year of the episode, not of the series */
		}
		score = title_score(p[i].title, want, with_year, off);
		for (int k = 0; k < 3 && p[i].also[k][0]; k++) {
			int a = title_score(p[i].also[k], want, with_year, off);

			score = a > score ? a : score;
		}
		if (!score)
			continue;
		score += (off == 0 ? 20 : off == 1 ? 10 : 0) + (p[i].kind == FILM ? 5 : 0);
		if (score > best_score) {
			best = i;
			best_score = score;
		}
	}
	return best;
}

static void search_words(const struct film_name *q, char *s, size_t n)
{
	if (q->episode)
		snprintf(s, n, "%.199s television series", q->title);
	else if (q->year)
		snprintf(s, n, "%.199s %d film", q->title, q->year);
	else
		snprintf(s, n, "%.199s film", q->title);
}

/* The article for a file name by a search, into *out. 1, 0: none, -1: failed */
static int film_search(const struct film_name *q, struct page *out, enum rsu_err *ep, char *err, size_t errn)
{
	struct page p[SEARCH_MAX];

	for (int attempt = 0; attempt < 2; attempt++) {
		char s[260];
		int n, b;

		if (attempt)
			snprintf(s, sizeof(s), "%.199s%s", q->title, q->year && !q->episode ? " film" : "");
		else
			search_words(q, s, sizeof(s));
		n = articles(s, NULL, SEARCH_MAX, p, ep, err, errn);
		if (n < 0)
			return -1;
		b = best_page(q, p, n);
		if (b >= 0) {
			*out = p[b];
			p[b].text = NULL;
		}
		pages_free(p, n);
		if (b >= 0)
			return 1;
	}
	return 0;
}

/* The articles the films would have by their titles, as many films as one
 * request takes (from first on; found[i]: its article). known[i]: the title of
 * the article the film got before, "" none. How many films, or -1. */
static int films_by_title(const struct film_name *q, char known[][256], int first, int n, struct page **found,
			  enum rsu_err *ep, char *err, size_t errn)
{
	char url[URL_MAX], enc[900], t[260];
	struct page *p;
	size_t o = (size_t)snprintf(url, sizeof(url), "%s" WIKI_TITLES "&titles=", wiki());
	int titles = 0, i, np;

	for (i = first; i < n && titles + 3 <= TITLES_MAX; i++) {
		size_t before = o;
		const char *sep = titles ? "%7C" : "";
		bool full = false;

		if (!known[i][0] && (!q[i].title[0] || strpbrk(q[i].title, "|#<>[]{}")))
			continue;
		for (int k = 0; k < 3 && !full; k++) {
			if (known[i][0] && k)
				break;
			else if (known[i][0])
				snprintf(t, sizeof(t), "%s", known[i]);
			else if (k == 0)
				snprintf(t, sizeof(t), "%s", q[i].title);
			else if (k == 1)
				snprintf(t, sizeof(t), "%.199s (%s)", q[i].title, q[i].episode ? "TV series" : "film");
			else if (q[i].year && !q[i].episode)
				snprintf(t, sizeof(t), "%.199s (%d film)", q[i].title, q[i].year);
			else
				break;
			url_encode(t, enc, sizeof(enc));
			full = o + strlen(enc) + 4 > sizeof(url);
			if (!full)
				o += (size_t)snprintf(url + o, sizeof(url) - o, "%s%s", sep, enc);
			sep = "%7C";
		}
		if (full) {                   /* the next request takes it */
			url[o = before] = 0;
			if (!titles)
				i++;          /* a very long name: the search takes it */
			break;
		}
		titles += 3;
	}
	if (!titles)
		return i - first;
	p = calloc(TITLES_MAX, sizeof(*p));
	np = p ? pages_get(url, p, TITLES_MAX, ep, err, errn) : -1;
	for (int k = first; k < i && np > 0; k++) {
		int b = known[k][0] ? -1 : best_page(&q[k], p, np);

		for (int m = 0; m < np && known[k][0]; m++)
			if (!strcmp(p[m].title, known[k]))
				b = m;
		if (b >= 0 && (found[k] = malloc(sizeof(struct page)))) {
			*found[k] = p[b];
			found[k]->text = NULL;
		}
	}
	if (p)
		pages_free(p, np);
	free(p);
	return np < 0 ? -1 : i - first;
}

/* "| runtime = 136 minutes<!-- ... --><ref>", "2 hours 5 minutes",
 * "43\xe2\x80\x9358 minutes", "{{Duration|h=1|m=30}}" -> minutes */
static int runtime_of(const char *wikitext)
{
	char v[80];
	const char *p = wikitext, *h, *m;
	int a = 0, b = 0;

	for (; (p = strstr(p, "runtime")); p += 7) {
		const char *q = p, *e = p + 7;

		while (q > wikitext && q[-1] == ' ')
			q--;
		e += strspn(e, " ");
		if (q > wikitext && q[-1] == '|' && *e == '=') {
			p = e + 1;
			break;
		}
	}
	if (!p)
		return 0;
	snprintf(v, sizeof(v), "%.*s", (int)strcspn(p, "\n<"), p);
	if (strstr(v, "{{")) {
		h = strstr(v, "h=");
		m = strstr(v, "m=");
		a = (h ? 60 * atoi(h + 2) : 0) + (m ? atoi(m + 2) : 0);
	} else {
		p = v + strcspn(v, "0123456789");
		a = atoi(p);
		p += strspn(p, "0123456789");
		if (!strncmp(p, " hour", 5) || !strncmp(p, " h", 2)) {
			p += strcspn(p, "0123456789");
			b = atoi(p);
			a = a * 60 + b;
		}
	}
	return a > 0 && a <= 999 ? a : 0;
}

/* The introductions and the lengths, for all of them at once. */
static void texts_get(struct page *const *found, int n)
{
	char url[URL_MAX], err[512] = "";
	size_t o = (size_t)snprintf(url, sizeof(url), "%s" WIKI_TEXTS "&pageids=", wiki());
	const struct json *q;
	enum rsu_err e;
	struct json *j;
	int ids = 0;

	for (int i = 0; i < n; i++)
		if (found[i] && !found[i]->complete && found[i]->id && o + 20 < sizeof(url)) {
			o += (size_t)snprintf(url + o, sizeof(url) - o, "%s%d", ids++ ? "%7C" : "", found[i]->id);
			found[i]->complete = true;
		}
	if (!ids)
		return;
	j = get_json(url, &e, err, sizeof(err));
	if (!j) {
		fprintf(stderr, "rsos-covers: descriptions: %s\n", err);
		return;
	}
	q = json_get(j, "query");
	q = q ? json_get(q, "pages") : NULL;
	for (q = q ? q->child : NULL; q; q = q->next) {
		const struct json *rev = json_get(q, "revisions"), *slot;
		const char *text = json_str(q, "extract"), *wikitext = NULL;

		if (rev && rev->child && (slot = json_get(rev->child, "slots")) && (slot = json_get(slot, "main")))
			wikitext = json_str(slot, "content");
		for (int i = 0; i < n; i++) {
			if (!found[i] || found[i]->id != (int)json_num(q, "pageid", 0))
				continue;
			if (!found[i]->text && text)
				found[i]->text = strdup(text);
			if (wikitext)
				found[i]->minutes = runtime_of(wikitext);
		}
	}
	json_free(j);
}

/* -------------------------------------------------------------- details */
static const char *value(const struct json *row, const char *key)
{
	const struct json *v = json_get(row, key);
	const char *s = v ? json_str(v, "value") : NULL;

	return s ? s : "";
}

/* Two genres of the many a film has there, as short words. */
static void genres(const char *list, char *out, size_t n)
{
	static const struct {
		const char *key, *shown;
	} g[] = {
		{ "science fiction", "Sci-Fi" }, { "animated", "Animation" }, { "documentary", "Documentary" },
		{ "horror", "Horror" }, { "musical", "Musical" }, { "western", "Western" }, { "war", "War" },
		{ "fantasy", "Fantasy" }, { "comedy", "Comedy" }, { "romance", "Romance" }, { "romantic", "Romance" },
		{ "crime", "Crime" }, { "space opera", "Sci-Fi" }, { "superhero", "Action" },
		{ "action", "Action" }, { "thriller", "Thriller" }, { "mystery", "Mystery" },
		{ "adventure", "Adventure" }, { "family", "Family" }, { "children's", "Family" },
		{ "biographical", "Biography" }, { "historical", "History" }, { "drama", "Drama" },
	};
	char low[1024], *save = NULL, *part[40];
	int np = 0, found = 0;

	out[0] = 0;
	snprintf(low, sizeof(low), "%s", list);
	for (char *c = low; *c; c++)
		*c = (char)tolower((unsigned char)*c);
	for (char *t = strtok_r(low, "|", &save); t && np < 40; t = strtok_r(NULL, "|", &save))
		part[np++] = t;
	/* "crime film", "crime television series"; then "crime comedy film" */
	for (int pass = 0; pass < 2 && !found; pass++)
		for (size_t i = 0; i < sizeof(g) / sizeof(g[0]) && found < 2; i++)
			for (int k = 0; k < np; k++) {
				size_t l = strlen(g[i].key);
				bool exact = !strncmp(part[k], g[i].key, l) &&
					     (!part[k][l] || !strcmp(part[k] + l, " film") ||
					      !strcmp(part[k] + l, " television series"));

				if ((pass ? !has(part[k], g[i].key) : !exact) || strstr(out, g[i].shown))
					continue;
				snprintf(out + strlen(out), n - strlen(out), "%s%s", found ? ", " : "", g[i].shown);
				found++;
				break;
			}
}

/* The mean of the review scores: "83%", "8.7/10", "4.5/5" (others, "B" or
 * "wertvoll", do not count). 0..10 */
static double score(const char *list)
{
	char s[1024], *save = NULL;
	double sum = 0;
	int n = 0;

	snprintf(s, sizeof(s), "%s", list);
	for (char *t = strtok_r(s, "|", &save); t; t = strtok_r(NULL, "|", &save)) {
		char *e;
		double v = strtod(t, &e), of = 0;

		if (e == t || v < 0)
			continue;
		if (*e == '%' && !e[1])
			of = 100;
		else if (*e == '/')
			of = strtod(e + 1, &e);
		if (of < 4 || *e == '/' || v > of)
			continue;
		sum += v / of;
		n++;
	}
	return n ? 10 * sum / n : 0;
}

static void details_read(const struct json *b, const struct page *p, struct details *d)
{
	const char *v = value(b, "date");
	double m = atof(value(b, "min"));

	if (film_year(v) && v[4] == '-' && strlen(v) >= 10)
		snprintf(d->date, sizeof(d->date), "%.10s", v);
	if (m >= 1 && m <= 999)
		d->minutes = (int)(m + 0.5);
	genres(value(b, "genres"), d->genre, sizeof(d->genre));
	d->rating = score(value(b, "scores"));
	/* a series has dozens */
	v = value(b, "directors");
	if (p->kind == FILM && *v) {
		const char *bar = strchr(v, '|');
		int first = (int)strcspn(v, "|"), second = bar ? (int)strcspn(bar + 1, "|") : 0;

		snprintf(d->directors, sizeof(d->directors), "%.*s%s%.*s", first, v, bar ? ", " : "", second,
			 bar ? bar + 1 : "");
	}
}

/* What the first sentence of the article says, for what the data set did not:
 * "Heat is a 1995 American epic crime drama film written and directed by
 * Michael Mann and starring ...". */
static void details_from_text(const struct page *p, struct details *d)
{
	char s[400], low[400];
	const char *e, *by;

	/* the length as shown; the data set also has other cuts */
	if (p->minutes)
		d->minutes = p->minutes;
	if (!p->text)
		return;
	snprintf(s, sizeof(s), "%.*s", (int)strcspn(p->text, "\n"), p->text);
	if ((e = strstr(s, ". ")) && e - s > 40)
		s[e - s] = 0;
	if (!d->genre[0]) {
		size_t cut;

		snprintf(low, sizeof(low), "%s", s);
		for (char *c = low; *c; c++)
			*c = (char)(*c == '|' || *c == '-' ? ' ' : tolower((unsigned char)*c));
		e = strstr(low, p->kind == SERIES ? " series" : " film");
		cut = e ? (size_t)(e - low) : 0;
		low[cut] = 0;
		/* not the title: "The Family Man is a 2000 ..." */
		by = strstr(low, " is a");
		genres(by ? by : "", d->genre, sizeof(d->genre));
	}
	by = p->kind == FILM && !d->directors[0] ? strstr(s, "directed by ") : NULL;
	if (by) {
		static const char *const ends[] = { ",", ".", " and starring", " and written", " and produced", " from ",
						    " based ", " starring", " with ", " in ", " who ", " (" };
		size_t l = strlen(by += 12);

		for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++)
			if ((e = strstr(by, ends[i])) && (size_t)(e - by) < l)
				l = (size_t)(e - by);
		if (l < 60 && isupper((unsigned char)*by))
			snprintf(d->directors, sizeof(d->directors), "%.*s", (int)l, by);
	}
}

/* The details of n films (d[i] for p[i]), all in one request. */
static void details_get(struct page *const *p, struct details *d, int n)
{
	static const char head[] =
		"SELECT ?f (MIN(?d) AS ?date) (MIN(?r) AS ?min) (GROUP_CONCAT(DISTINCT ?g;separator=\"|\") AS ?genres) "
		"(GROUP_CONCAT(DISTINCT ?n;separator=\"|\") AS ?directors) "
		"(GROUP_CONCAT(DISTINCT ?s;separator=\"|\") AS ?scores) WHERE { VALUES ?f {";
	static const char tail[] =
		" } { ?f wdt:P577|wdt:P580 ?d } UNION { ?f wdt:P2047 ?r } "
		"UNION { ?f wdt:P136/rdfs:label ?g FILTER(LANG(?g)=\"en\") } "
		"UNION { ?f wdt:P57/rdfs:label ?n FILTER(LANG(?n)=\"en\") } UNION { ?f wdt:P444 ?s } } GROUP BY ?f";
	char q[1200], enc[1900], url[URL_MAX], err[512] = "";
	const struct json *r, *b;
	enum rsu_err e;
	struct json *j;
	size_t o;
	int asked = 0;

	memset(d, 0, sizeof(*d) * (size_t)n);
	o = (size_t)snprintf(q, sizeof(q), "%s", head);
	for (int i = 0; i < n; i++)
		if (p[i] && p[i]->item[0] && o + sizeof(tail) + 40 < sizeof(q)) {
			o += (size_t)snprintf(q + o, sizeof(q) - o, " wd:%s", p[i]->item);
			asked++;
		}
	if (!asked)
		return;
	snprintf(q + o, sizeof(q) - o, "%s", tail);
	url_encode(q, enc, sizeof(enc));
	snprintf(url, sizeof(url), "%s/sparql?format=json&query=%s", test_server() ? test_server() :
		 "https://query.wikidata.org", enc);
	j = get_json(url, &e, err, sizeof(err));
	if (!j) {
		/* the poster and the description are there: enough */
		fprintf(stderr, "rsos-covers: details: %s\n", err);
		return;
	}
	r = json_get(j, "results");
	b = r ? json_get(r, "bindings") : NULL;
	for (b = b ? b->child : NULL; b; b = b->next) {
		const char *id = strrchr(value(b, "f"), '/');

		for (int i = 0; id && i < n; i++)
			if (p[i] && !strcmp(p[i]->item, id + 1))
				details_read(b, p[i], &d[i]);
	}
	json_free(j);
}

/* --------------------------------------------------------------- output */
static void xml_put(FILE *f, const char *tag, const char *s, size_t n)
{
	if (!s || !*s || !n)
		return;
	fprintf(f, "  <%s>", tag);
	for (; n && *s; n--, s++)
		if (*s == '&')
			fputs("&amp;", f);
		else if (*s == '<')
			fputs("&lt;", f);
		else if (*s == '>')
			fputs("&gt;", f);
		else
			fputc((unsigned char)*s < 0x20 ? ' ' : *s, f);
	fprintf(f, "</%s>\n", tag);
}

/* The introduction up to PLOT_MAX, ended with a sentence. */
static size_t plot_len(const char *s)
{
	size_t l = strlen(s), end = 0;

	if (l <= PLOT_MAX)
		return l;
	for (size_t i = 80; i < PLOT_MAX; i++)
		if (s[i] == '\n' || (s[i] == '.' && (s[i + 1] == ' ' || s[i + 1] == '\n') &&
				     !isupper((unsigned char)s[i - 1])))
			end = i + (s[i] == '.');
	if (end)
		return end;
	for (end = PLOT_MAX; end && s[end] != ' '; end--)
		;
	return end;
}

static int nfo_write(const char *path, const char *stem, const struct page *p, const struct details *d)
{
	char tmp[1800], title[300], num[32];
	const char *b = strrchr(p->title, '(');
	struct film_name q;
	int year = p->year;
	FILE *f;

	/* "Heat (1995 film)" */
	snprintf(title, sizeof(title), "%.*s", b && b > p->title + 1 && b[-1] == ' ' ? (int)(b - p->title - 1) :
		 (int)strlen(p->title), p->title);
	film_parse_name(stem, &q);
	if (q.episode && p->kind == SERIES)
		snprintf(title + strlen(title), sizeof(title) - strlen(title), " S%02dE%02d", q.season, q.episode);
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	f = fopen(tmp, "w");
	if (!f)
		return -1;
	fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- %s -->\n<movie>\n",
		"from Wikipedia (CC BY-SA 4.0) and Wikidata");
	xml_put(f, "title", title, sizeof(title));
	if (p->text)
		xml_put(f, "plot", p->text, plot_len(p->text));
	if (!year)
		year = film_year(d->date);
	if (year) {
		snprintf(num, sizeof(num), "%d", year);
		xml_put(f, "year", num, sizeof(num));
	}
	if (film_year(d->date) == year)
		xml_put(f, "premiered", d->date, sizeof(d->date));
	xml_put(f, "genre", d->genre, sizeof(d->genre));
	xml_put(f, "director", d->directors, sizeof(d->directors));
	if (d->minutes)
		fprintf(f, "  <runtime>%d</runtime>\n", d->minutes);
	if (d->rating > 0)
		fprintf(f, "  <rating>%d.%d</rating>\n", (int)(d->rating * 10 + 0.5) / 10,
			(int)(d->rating * 10 + 0.5) % 10);
	xml_put(f, "source", p->title, sizeof(p->title));
	fprintf(f, "</movie>\n");
	if (ferror(f) | fclose(f) || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

/* Only from Wikimedia: the address comes with the answer. */
static bool poster_ok(const char *url)
{
	const char *t = test_server(), *host = url + 8, *end;

	if (t)
		return !strncmp(url, t, strlen(t));
	if (strncmp(url, "https://", 8))
		return false;
	end = strchr(host, '/');
	return end && end - host > 14 && !strncmp(end - 14, ".wikimedia.org", 14);
}

/* 0, or -1: no poster (one is not a must) */
static int poster_get(const struct page *p, const char *jpg, int max, bool chosen)
{
	struct membuf m = { .max = POSTER_MAX };
	char err[512] = "", tmp[1800];
	int rc = -1;

	if (!p->poster[0] || !poster_ok(p->poster))
		return -1;
	snprintf(tmp, sizeof(tmp), "%s.tmp", jpg);
	if (!get(p->poster, false, &m, err, sizeof(err)) && m.b) {
		if (covers_img_write(m.b, m.len, max, chosen, tmp) == 0 && rename(tmp, jpg) == 0)
			rc = 0;
		else
			snprintf(err, sizeof(err), "not a picture, or it could not be saved");
	}
	if (rc) {
		fprintf(stderr, "rsos-covers: %s: poster: %s\n", p->title, err);
		unlink(tmp);
	}
	free(m.b);
	return rc;
}

/* The article the details of a video come from: the player may have chosen it,
 * so it is not looked for again. "" when there is none. */
static void nfo_source(const char *jpg, char *out, size_t n)
{
	char path[1700], line[1024];
	FILE *f;

	out[0] = 0;
	snprintf(path, sizeof(path), "%.*s.nfo", (int)strlen(jpg) - 4, jpg);
	f = fopen(path, "r");
	while (f && !out[0] && fgets(line, sizeof(line), f)) {
		char *a = strstr(line, "<source>"), *b = a ? strstr(a, "</source>") : NULL;

		if (!b)
			continue;
		*b = 0;
		snprintf(out, n, "%s", a + 8);
		for (a = out; (a = strstr(a, "&amp;")); a++)
			memmove(a + 1, a + 5, strlen(a + 5) + 1);
	}
	if (f)
		fclose(f);
}

/* ----------------------------------------------------------------- calls */
static int film_save(const char *jpg, const struct page *p, const struct details *d, int max, bool keep, bool chosen)
{
	char stem[512], nfo[1700];

	stem_of(jpg, stem, sizeof(stem));
	snprintf(nfo, sizeof(nfo), "%.*s.nfo", (int)strlen(jpg) - 4, jpg);
	if (!(keep && access(jpg, F_OK) == 0) && poster_get(p, jpg, max, chosen) < 0 && chosen)
		unlink(jpg);              /* the poster of the film chosen before */
	if (nfo_write(nfo, stem, p, d) < 0) {
		fprintf(stderr, "rsos-covers: %s: %s\n", nfo, strerror(errno));
		return -1;
	}
	return 0;
}

int film_get(const char *jpg, const char *article, int max, enum rsu_err *ep, char *err, size_t errn)
{
	struct page p = { 0 }, *pp = &p;
	const char *bar = strstr(article, " | ");
	struct details d;
	char t[260];
	int r;

	*ep = RSU_OK;
	snprintf(t, sizeof(t), "%.*s", bar ? (int)(bar - article) : (int)strlen(article), article);
	r = articles(NULL, t, 1, &p, ep, err, errn);
	if (r <= 0)
		return r;
	texts_get(&pp, 1);
	details_get(&pp, &d, 1);
	details_from_text(&p, &d);
	r = film_save(jpg, &p, &d, max, false, true) < 0 ? -1 : 1;
	if (r < 0)
		snprintf(err, errn, "not saved");
	free(p.text);
	return r;
}

enum rsu_err film_batch(struct film_job *jobs, int n, int max, void (*step)(int done, void *user), void *user)
{
	struct film_name q[FILM_BATCH];
	char known[FILM_BATCH][256];
	struct page *found[FILM_BATCH] = { NULL };
	struct details d[FILM_BATCH];
	enum rsu_err e = RSU_OK, first = RSU_OK;
	char err[512] = "";
	int k = 0;

	n = n > FILM_BATCH ? FILM_BATCH : n;
	for (int i = 0; i < n; i++) {
		char stem[512];

		jobs[i].state = 0;
		stem_of(jobs[i].jpg, stem, sizeof(stem));
		film_parse_name(stem, &q[i]);
		nfo_source(jobs[i].jpg, known[i], sizeof(known[i]));
	}
	for (int i = 0; i < n && k >= 0; i += k)
		k = films_by_title(q, known, i, n, found, &e, err, sizeof(err));
	if (k < 0)
		first = e ? e : RSU_E_NETWORK;
	for (int i = 0; i < n; i++) {
		struct page p = { 0 };

		if (found[i] || !q[i].title[0] || (known[i][0] && !first))
			continue;
		/* once the network fails, each one would only wait for it */
		k = first ? -1 : film_search(&q[i], &p, &e, err, sizeof(err));
		if (k < 0) {
			jobs[i].state = -1;
			first = first ? first : e;
		} else if (k > 0 && (found[i] = malloc(sizeof(p)))) {
			*found[i] = p;
		}
	}
	if (first)
		fprintf(stderr, "rsos-covers: films: %s\n", err);
	texts_get(found, n);
	details_get(found, d, n);
	for (int i = 0; i < n; i++) {
		if (found[i]) {
			details_from_text(found[i], &d[i]);
			jobs[i].state = film_save(jobs[i].jpg, found[i], &d[i], max, jobs[i].keep, false) < 0 ? -1 : 1;
			free(found[i]->text);
			free(found[i]);
		}
		if (step)
			step(i + 1, user);
	}
	return first;
}

int film_suggest(const char *query, const char *out, int max, enum rsu_err *ep, char *err, size_t errn)
{
	struct film_name q;
	struct page *p;
	char tmp[1200], s[260];
	int n = 0;
	FILE *f;

	*ep = RSU_OK;
	film_parse_name(query, &q);
	if (!q.title[0])
		snprintf(q.title, sizeof(q.title), "%s", query);
	p = calloc(2 * PAGES_MAX, sizeof(*p));
	snprintf(tmp, sizeof(tmp), "%s.tmp", out);
	f = p ? fopen(tmp, "w") : NULL;
	if (!f) {
		snprintf(err, errn, "%s: %s", tmp, strerror(errno));
		free(p);
		return -1;
	}
	for (int attempt = 0; attempt < 2; attempt++) {
		int k;

		if (attempt)
			snprintf(s, sizeof(s), "%s", q.title);
		else
			search_words(&q, s, sizeof(s));
		k = articles(s, NULL, PAGES_MAX, p + n, ep, err, errn);
		if (k < 0) {
			pages_free(p, n);
			free(p);
			fclose(f);
			unlink(tmp);
			return -1;
		}
		n += k;
	}
	{
		int lines = 0;

		for (int i = 0; i < n && lines < max; i++) {
			bool twice = false;

			for (int k = 0; k < i; k++)
				twice |= !strcmp(p[k].title, p[i].title);
			if (twice)
				continue;
			snprintf(s, sizeof(s), "%d", p[i].year);
			if (p[i].year && !strstr(p[i].title, s))
				fprintf(f, "film\t%s | %s\n", p[i].title, s);
			else
				fprintf(f, "film\t%s\n", p[i].title);
			lines++;
		}
		pages_free(p, n);
		free(p);
		if (ferror(f) | fclose(f) || rename(tmp, out) != 0) {
			snprintf(err, errn, "%s: %s", out, strerror(errno));
			unlink(tmp);
			return -1;
		}
		return lines;
	}
}
