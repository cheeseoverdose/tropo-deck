// SPDX-License-Identifier: GPL-2.0-only
// run: the engine on this computer, with a pretend web: web.map says which file stands for which address.
//   run <web.map> <address> <out.ppm> [flags] [height]       flags: s scripts, d dark, p no pop-ups, a no ads, i no pictures
#include "webapi.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>

typedef struct { char *url, *path; } map_t;
static map_t *map;
static int nmap;
static char where[1100];
static int busy, pw, ph;
static bool verbose;

static uint32_t storm, tick;		// (a storm has a clock of its own, so that it comes out the same again)
static uint32_t ms(void)
{
	struct timespec t;
	if (storm)
		return ++tick;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
static int64_t utc(void) { return storm ? 1798400000 + tick / 1000 : time(NULL); }
static uint32_t rnd(void) { return (uint32_t)rand() ^ (uint32_t)rand() << 16; }
static void say(int what, int a, int b, const char *t)
{
	if (what == WEB_SAY_BUSY)
		busy = a;
	else if (what == WEB_SAY_SIZE)
		pw = a, ph = b;
	else if (what == WEB_SAY_URL)
		snprintf(where, sizeof(where), "%s", t);
	if (what == WEB_SAY_FOUND)
		fprintf(stderr, "found: %d of %d\n", a, b);
	if (verbose && (what != WEB_SAY_DRAW || *getenv("V") == '2') && what != WEB_SAY_STATUS)
		fprintf(stderr, "say %d %d %d %s\n", what, a, b, t ? t : "");
}

// ---- STORM=<seed>: a bad day. Files come in bits, late or not at all, HURT=<n> of their bytes and words wrong, and someone taps, types,
// goes back and turns the screen all the while. It is to stand all of that
static int hurt;
static uint32_t luck(uint32_t of)
{
	storm ^= storm << 13;
	storm ^= storm >> 17;
	storm ^= storm << 5;
	return of ? storm % of : storm;
}
static uint8_t *hurting(uint8_t *b, size_t *n, bool text)
{
	static const char *const words[] = { "<", ">", "</", "<!--", "-->", "<table>", "<tr>", "<td>", "</table>", "<div>", "</div>", "<svg>", "</svg>", "<path d=\"M0 0", "<select>",
		"<option>", "<input type=checkbox>", "<textarea>", "<iframe src=\"/\">", "<style>", "</style>", "<script>", "</script>", "{", "}", ";", ":", "(", ")", "\"", "'",
		"/*", "*/", "@media", "@supports (", "@import '/';", "display:flex;", "display:grid;", "display:none;", "display:table;", "display:inline-block;", "display:contents;",
		"position:absolute;", "position:fixed;", "position:sticky;", "float:left;", "width:-1px;", "width:99999999px;", "height:1e30em;", "width:calc(100% - ", "var(--a", "--a:var(--b);",
		"--b:var(--a);", "&#x10ffff;", "&#0;", "&nbsp;", "\xff", "\0", "\xf0\x9f", "\xe2\x80\xae", "*", "!important", "::before", ":not(", ":is(", ">", "+", "~", "grid-template-columns:repeat(9999,1fr);",
		"grid-column:span 999;", "font-size:0;", "font-size:9999px;", "line-height:-5;", "margin:-9999px;", "padding:99999px;", "border:9999px solid;", "border-radius:99999px;",
		"background:url(/);", "background:linear-gradient(red,", "transform:rotate(1e9deg);", "opacity:0;", "z-index:-99999999;", "overflow:scroll;", "colspan=9999 ", "rowspan=9999 ",
		"viewBox=\"0 0 0 0\" ", "<use href=\"#a\" id=a>", "<g transform=\"scale(1e30)\">", "<label>", "<button>", "<details>", "<summary>", "<a href=\"#\">", "<img src=\"data:image/svg+xml,<svg>\">",
		"<frameset cols=\"*,*\">", "<frame>", "<object>", "<template>", "<li>", "<ol start=2147483647>", "<caption>", "<col span=9999>", "<br>", "<hr>", "<pre>", "<form>", "<base href=\"//\">", "<meta http-equiv=refresh content=\"0;url=/\">" };
	for (int i = 0; i < hurt && *n > 4; i++) {
		const size_t at = luck((uint32_t)*n);
		const uint32_t how = luck(text ? 8 : 4);
		if (how == 0) {
			b[at] = (uint8_t)luck(256);
		} else if (how == 1) {
			b[at] ^= (uint8_t)(1u << luck(8));
		} else if (how == 2) {					// some of it gone
			size_t k = 1 + luck(luck(4) ? 16 : 2000);
			if (k > *n - at)
				k = *n - at;
			memmove(b + at, b + at + k, *n - at - k);
			*n -= k;
		} else if (how == 3) {					// some of it twice
			size_t k = 1 + luck(luck(4) ? 64 : 3000);
			const size_t from = luck((uint32_t)*n);
			if (k > *n - from)
				k = *n - from;
			uint8_t *t = malloc(k);
			memcpy(t, b + from, k);
			b = realloc(b, *n + k + 1);
			memmove(b + at + k, b + at, *n - at);
			memcpy(b + at, t, k);
			free(t);
			*n += k;
		} else {
			const char *w = words[luck(sizeof(words) / sizeof(words[0]))];
			const size_t k = *w ? strlen(w) : 1;
			b = realloc(b, *n + k + 1);
			memmove(b + at + k, b + at, *n - at);
			memcpy(b + at, w, k);
			*n += k;
		}
	}
	return b;
}

typedef struct { bool on; int step; uint8_t *b; size_t n, at; char head[400]; int status, fails; } get_t;
static get_t get[32];
static int asked, missed;
static int ask(const web_ask_t *a)
{
	int i = 1;
	while (i < 32 && get[i].on)
		i++;
	if (i == 32)
		return 0;
	get[i] = (get_t){ .on = true, .status = 404 };
	asked++;
	const char *path = NULL;
	char q[2048];
	for (int k = 0; k < nmap && !path; k++) {
		const size_t n = strlen(map[k].url);
		if (map[k].url[n - 1] == '*' ? !strncmp(map[k].url, a->url, n - 1) : !strcmp(map[k].url, a->url)) {
			snprintf(q, sizeof(q), "%s%s", map[k].path, map[k].url[n - 1] == '*' ? a->url + n - 1 : "");
			path = q;
		}
	}
	const char *type = "text/html; charset=utf-8";
	if (path && *path == '!') {		// "!4": it fails, for the fourth of the reasons there are
		get[i].fails = atoi(path + 1);
	} else if (path && *path == '?' && !strstr(a->head, "Authorization: Basic dXNlcjpwYXNz\r\n")) {	// "?file": for "user" with "pass"
		if (verbose)
			fprintf(stderr, "ask %d %s -> who is it?\n%s", i, a->url, a->head);
		get[i].status = 401;
		snprintf(get[i].head, sizeof(get[i].head), "Content-Type: text/html%cWWW-Authenticate: Basic realm=\"The <b>router</b>\"%c", 0, 0);
		return i;
	} else if (path) {
		if (*q == '?')
			memmove(q, q + 1, strlen(q));
		char *z = strchr(q, '?');
		if (z)
			*z = 0;
		struct stat st;
		if (!stat(q, &st) && S_ISDIR(st.st_mode))
			strcat(q, "/index.html");
		FILE *f = fopen(q, "rb");
		if (f) {
			fseek(f, 0, SEEK_END);
			get[i].n = (size_t)ftell(f);
			rewind(f);
			get[i].b = malloc(get[i].n + 1);
			get[i].n = fread(get[i].b, 1, get[i].n, f);
			fclose(f);
			get[i].status = 200;
			const char *e = strrchr(q, '.');
			if (e)
				type = !strcmp(e, ".css") ? "text/css" : !strcmp(e, ".js") ? "text/javascript" : !strcmp(e, ".png") ? "image/png" : !strcmp(e, ".jpg") ||
				       !strcmp(e, ".jpeg") ? "image/jpeg" : !strcmp(e, ".webp") ? "image/webp" : !strcmp(e, ".svg") ? "image/svg+xml" :
				       !strcmp(e, ".gif") ? "image/gif" : !strcmp(e, ".woff2") ? "font/woff2" : !strcmp(e, ".txt") ? "text/plain" : type;
		}
	}
	if (hurt && get[i].b)
		get[i].b = hurting(get[i].b, &get[i].n, strncmp(type, "image/", 6) != 0 || strstr(type, "svg"));
	if (get[i].status == 404)
		missed++;
	if (verbose)
		fprintf(stderr, "ask %d %s -> %s %d\n%s", i, a->url, path ? path : "-", get[i].status, a->head);
	int n = snprintf(get[i].head, sizeof(get[i].head), "Content-Type: %s", type);
	get[i].head[n + 1] = 0;
	return i;
}
static int got(int id, web_got_t *g)
{
	get_t *s = &get[id];
	if (storm && luck(3) == 0)
		return WEB_WAIT;
	if (storm && luck(400) == 0) {
		g->fault = WEB_BROKEN;
		return WEB_FAILED;
	}
	if (s->fails) {
		g->fault = s->fails;
		g->why = "It is no more than a test, and <b>it</b> is meant to fail.";
		return WEB_FAILED;
	}
	switch (s->step) {
	case 0: s->step = 1; return WEB_WAIT;
	case 1:
		s->step = 2;
		g->status = s->status;
		g->head = s->head;
		return WEB_HEAD;
	default:
		if (s->at >= s->n)
			return WEB_END;
		g->b = s->b + s->at;
		g->n = (uint32_t)(s->n - s->at > 4096 ? 4096 : s->n - s->at);
		if (storm && luck(2))
			g->n = 1 + luck(g->n);
		s->at += g->n;
		return WEB_BODY;
	}
}
static void anything(const web_engine_t *e, web_setup_t *s)
{
	static uint16_t px[1200 * 64];
	const int x = (int)luck((uint32_t)(pw > 0 ? pw : s->w) + 20) - 10, y = (int)luck((uint32_t)(ph > 0 ? ph : s->h) + 20) - 10;
	web_there_t t;
	switch (luck(24)) {
	case 0: case 1: case 2: case 3: case 4: case 5: e->tap(x, y); break;
	case 6: (void)e->push(x, y, (int)luck(400) - 200, (int)luck(400) - 200); break;
	case 7: for (int i = (int)luck(12); i >= 0; i--) e->key(luck(5) ? 32 + luck(95) : luck(2) ? luck(0x11000a) : 0x110001 + luck(8)); break;
	case 8: e->move((int)luck(4) - 1); break;
	case 9: e->there(x, y, &t); break;
	case 10: e->find(luck(4) ? "e" : "the ", (int)luck(3) - 1); break;
	case 11: e->find(NULL, 0); break;
	case 12: e->choose((int)luck(12) - 1); break;
	case 13:
		if (luck(6) == 0) {
			s->w = luck(2) ? 540 : 1168;
			s->h = 1500 - s->w;
			s->scale = 75 + (int)luck(5) * 50;
			s->flags = luck(64) & ~(uint32_t)WEB_SCRIPTS;
			e->change(s);
		}
		break;
	case 14: e->seen(0, y); break;
	case 15: e->key(WEB_KEY_ENTER); break;
	default: (void)e->draw(y < 0 ? 0 : y, 1 + (int)luck(64), px, s->w); break;
	}
}
static void drop(int id) { free(get[id].b); get[id].on = false; }
static int load(const char *name, void *b, int max) { (void)name; (void)b; (void)max; return -1; }
static bool keep(const char *name, const void *b, int n) { (void)name; (void)b; (void)n; return true; }
static void stop(const char *why) { fprintf(stderr, "STOPPED: %s\n", why); exit(3); }

static size_t used(void) { struct mallinfo2 m = mallinfo2(); return m.uordblks + m.hblkhd; }

void web_dump(FILE *f);
void heap_limit(size_t n);		// (heap.c)
extern size_t web_held, web_most;
int main(int argc, char **argv)
{
	if (argc < 4)
		return 2;
	verbose = getenv("V") != NULL;
	FILE *f = fopen(argv[1], "r");
	char u[1200], p[1200];
	while (f && fscanf(f, "%1199s %1199s", u, p) == 2) {
		map = realloc(map, sizeof(*map) * (size_t)(nmap + 1));
		map[nmap++] = (map_t){ strdup(u), strdup(p) };
	}
	if (f)
		fclose(f);
	const char *o = argc > 4 ? argv[4] : "";
	web_setup_t s = { .w = 540, .h = 1000, .scale = getenv("SCALE") ? atoi(getenv("SCALE")) : 150,
			  .flags = (strchr(o, 's') ? WEB_SCRIPTS : 0) | (strchr(o, 'd') ? WEB_DARK : 0) | (strchr(o, 'p') ? WEB_NO_POPUPS : 0) | (strchr(o, 'a') ? WEB_NO_ADS : 0) |
				   (strchr(o, 'i') ? WEB_NO_PICTURES : 0), .agent = "test" };
	if (getenv("WIDTH"))
		s.w = atoi(getenv("WIDTH"));
	if (getenv("HEIGHT"))
		s.h = atoi(getenv("HEIGHT"));
	f = fopen(getenv("FONTS") ? getenv("FONTS") : "fonts/web.fonts", "rb");
	if (!f)
		return 2;
	fseek(f, 0, SEEK_END);
	s.fonts_n = (size_t)ftell(f);
	rewind(f);
	void *fonts = malloc(s.fonts_n);
	if (fread(fonts, 1, s.fonts_n, f) != s.fonts_n)
		return 2;
	fclose(f);
	s.fonts = fonts;
	const web_host_t h = { .version = WEB_API, .ms = ms, .utc = utc, .random = rnd, .say = say, .ask = ask, .got = got, .drop = drop, .load = load, .keep = keep, .stop = stop };
	const size_t m0 = used();
	const web_engine_t *e = web_engine(&h);
	if (!e || !e->start(&s)) {
		fprintf(stderr, "didn't start\n");
		return 1;
	}
	const size_t m1 = used();
	const uint32_t t0 = ms();
	if (getenv("MEMORY"))
		heap_limit(web_held + ((size_t)atoi(getenv("MEMORY")) << 20));
	if (getenv("STORM")) {
		(void)t0;
		if (getenv("LIMIT")) {			// MB: what never stops growing is to be found, not to take the whole computer with it
			const rlim_t n = (rlim_t)atoi(getenv("LIMIT")) << 20;
			setrlimit(RLIMIT_AS, &(struct rlimit){ n, n });
		}
		storm = (uint32_t)strtoul(getenv("STORM"), NULL, 0) * 2654435761u | 1;
		hurt = getenv("HURT") ? atoi(getenv("HURT")) : 0;
		const int rounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 300;
		e->open(argv[2], true);
		for (int i = 0; i < rounds; i++) {
			for (uint32_t k = luck(luck(4) ? 6 : 60); k; k--)
				(void)e->turn();
			if (luck(40) == 0)
				e->open(luck(2) ? argv[2] : map[luck((uint32_t)nmap)].url, luck(2));
			else
				anything(e, &s);
		}
		if (luck(4)) {
			for (int i = 0; i < 400 && (busy || i < 40); i++)
				(void)e->turn();
		}
		e->end();
		fprintf(stderr, "left behind: %ld KB\n", (long)(used() - m0) >> 10);
		return 0;
	}
	e->open(argv[2], true);
	size_t most = 0;
	uint32_t quiet = ms();
	int turns = 0;
	while (ms() - quiet < 400 && ms() - t0 < 60000) {
		const uint32_t w = e->turn();
		turns++;
		const size_t m = used();
		if (m > most)
			most = m;
		if (busy)
			quiet = ms();
		if (w)
			(void)w;
	}
	const uint32_t t1 = quiet;
	static char looked[1024];
	// DO="tap 100 200;push 100 300 50 0;type hello;choose 2;key 10;move -1;open https://..": and what comes of each
	for (char *d = getenv("DO") ? strdup(getenv("DO")) : NULL, *one; (one = strsep(&d, ";")) != NULL;) {
		int a = 0, b = 0, c = 0, g = 0;
		char w[1024] = "";
		if (sscanf(one, " tap %d %d", &a, &b) == 2)
			e->tap(a, b);
		else if (sscanf(one, " push %d %d %d %d", &a, &b, &c, &g) == 4)
			fprintf(stderr, "push: %s\n", e->push(a, b, c, g) ? "it did" : "it didn't");
		else if (sscanf(one, " type %1023[^\n]", w) == 1)
			for (const char *t = w; *t; t++)
				e->key((unsigned char)*t);
		else if (sscanf(one, " choose %d", &a) == 1)
			e->choose(a);
		else if (sscanf(one, " size %d %d %d", &a, &b, &c) == 3) {	// the screen is turned, or things are bigger
			s.w = a;
			s.h = b;
			s.scale = c;
			e->change(&s);
		}
		else if (sscanf(one, " look %d %d", &a, &b) == 2) {
			web_there_t t;
			e->there(a, b, &t);
			printf("there: link %s, field %d, moves %d\n", t.link, t.field, t.moves);
		}
		else if (sscanf(one, " key %i", &a) == 1)
			e->key((uint32_t)a);
		else if (sscanf(one, " move %d", &a) == 1)
			e->move(a);
		else if (sscanf(one, " open %1023s", w) == 1)
			e->open(w, true);
		else if (sscanf(one, " wait %d", &a) == 1)
			for (const uint32_t w0 = ms(); ms() - w0 < (uint32_t)a;)
				e->turn();
		else if (!strcmp(one, "next") || !strcmp(one, "before"))
			e->find(w[0] ? w : looked, *one == 'n' ? 1 : -1);
		else if (sscanf(one, " again %d", &a) == 1)	// (what was looked for: the next, or the one before)
			e->find(looked, a);
		else if (sscanf(one, " find %1023[^\n]", w) == 1 && strcpy(looked, w))
			e->find(w, 0);
		quiet = ms();
		while (ms() - quiet < 300 && ms() - t0 < 300000) {
			e->turn();
			if (busy)
				quiet = ms();
		}
		fprintf(stderr, "%s: page %d x %d, %s (%zu KB)\n", one, pw, ph, where, (used() - m1) >> 10);
	}
	if (getenv("DUMP"))
		web_dump(stdout);
	int H = argc > 5 ? atoi(argv[5]) : ph;
	if (H > ph && ph > 0)
		H = ph;
	if (H > 30000)
		H = 30000;
	if (H <= 0)
		H = s.h;
	uint16_t *px = mmap(NULL, (size_t)s.w * (size_t)H * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);	// (not out of the engine's memory)
	if (px == MAP_FAILED)
		return 2;
	const uint32_t t2 = ms();
	for (int y = 0; y < H; y += 64)
		if (!e->draw(y, H - y < 64 ? H - y : 64, px + (size_t)s.w * (size_t)y, s.w))
			fprintf(stderr, "not drawn at %d\n", y);
	const uint32_t t3 = ms();
	const size_t m2 = used();
	f = fopen(argv[3], "wb");
	fprintf(f, "P6\n%d %d\n255\n", s.w, H);
	for (size_t i = 0; i < (size_t)s.w * (size_t)H; i++) {
		const uint8_t c[3] = { (uint8_t)((px[i] >> 11) * 255 / 31), (uint8_t)((px[i] >> 5 & 63) * 255 / 63), (uint8_t)((px[i] & 31) * 255 / 31) };
		fwrite(c, 1, 3, f);
	}
	fclose(f);
	printf("%s: page %d x %d, %d things asked for (%d not there), %u ms to lay out, %u ms to draw %d rows; memory: %zu KB when started, %zu KB with the page (at most %zu), %d turns\n",
	       where, pw, ph, asked, missed, t1 - t0, t3 - t2, H, (m1 - m0) >> 10, (m2 - m1) >> 10, (most - m1) >> 10, turns);
	e->end();
	fprintf(stderr, "left behind: %ld KB\n", (long)(used() - m0) >> 10);
	return 0;
}
