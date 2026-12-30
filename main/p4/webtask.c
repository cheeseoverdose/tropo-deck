// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "webtask.h"
#include "webload.h"
#include "webnet.h"
#include "wifi.h"
#include "deep.h"
#include "p4app.h"
#include <setjmp.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
static SemaphoreHandle_t mx;
static TaskHandle_t task;
#define LOCK() (void)xSemaphoreTake(mx, portMAX_DELAY)
#define UNLOCK() (void)xSemaphoreGive(mx)
#define BIG(n) heap_caps_aligned_alloc(128, ((n) + 127) & ~(size_t)127, MALLOC_CAP_SPIRAM)
#define WAKE() do { if (task) xTaskNotifyGive(task); } while (0)
#define STACK (320u << 10)		// what is in what is in what, 160 deep, takes up to 234 KB
#include "esp_log.h"
#define LOG(...) ESP_LOGW("web", __VA_ARGS__)
#else
#define LOCK() ((void)0)
#define UNLOCK() ((void)0)
#define BIG(n) aligned_alloc(128, ((n) + 127) & ~(size_t)127)
#define WAKE() ((void)0)
#define LOG(...) ((void)printf("web: " __VA_ARGS__), (void)putchar('\n'))
#endif

#define AGENT "Mozilla/5.0 (Linux; Mobile; T-Display P4) NetSurf/3.12 Tropo/" APP_VERSION	// (many sites go by "Mobile" for what fits a small screen)
#define ROOM_MOST (16u << 20)		// the engine's memory: as much of this as there is
#define ROOM_LEAST (5u << 20)
#define ROOM_LEFT (3u << 20)		// ... and this much stays for the rest of the P4
#define ALIGNS 8192u			// so much less than the biggest free piece can be had of it, where it has to begin at a line of the cache

// ---- What the screens and the task share, under a lock of its own -----------------------------------------------------
static EXT_BSS web_view_t V;
static char *list;
static _Atomic uint32_t serial, painted;
static bool tapping;			// what is said meanwhile is what a tap led to
static web_shape_t shape;		// as it is to be
static bool wanted, resting;		// the engine is; nobody is looking
static _Atomic int seen_x, seen_y;
static _Atomic uint32_t at_since;	// since when the engine has been at one thing (hw_ms), 0: it isn't
static char *asked_url, *asked_head;	// the last page that was asked for, and what went along

enum { DO_OPEN, DO_MOVE, DO_TAP, DO_LOOK, DO_PUSH, DO_KEY, DO_CHOOSE, DO_FIND, DO_COOKIES };
typedef struct { uint8_t what; int a, b, c, d; char *s; } do_t;
#define DOS 32
static do_t dos[DOS];
static unsigned do_in, do_out;
static uint32_t looks;

static void changed(void) { serial++; }	// (the browser's page looks at it each time round)

static void tell(do_t d)		// the task is told to do it
{
	LOCK();
	if (do_in - do_out < DOS) {
		dos[do_in++ % DOS] = d;
		d.s = NULL;
	}
	UNLOCK();
	free(d.s);
	WAKE();
}

// ---- The page, in strips ------------------------------------------------------------------------------------------------
#define ROWS 64				// a strip is so many of its rows
#define POOL (3600u << 10)		// upright that is some 50 of them, three screens and more
#define STRIPS_MOST 64
enum { S_NONE, S_OLD, S_GOOD };		// S_OLD: it was painted, but isn't so any more
typedef struct {
	uint16_t *px;
	int at, sx;			// which strip of the page it is, and how far from the page's left edge
	uint8_t st;
} strip_t;
static strip_t strips[STRIPS_MOST];
static int nstrips;
static uint16_t *pool, *spare, *flat;
static int strip_w;
static int strip_way;			// they lie as the glass does: held sideways a strip's rows run down it
static int painting = -1;		// which one is being painted
static bool again;			// ... and isn't so any more already
static int red_how;			// the page in shades of red: dark letters on light, or it is dark by itself. -1: not known yet

static void cut_strips(void)		// (locked) for the shape there is now
{
	const size_t one = ((size_t)shape.w * ROWS * 2 + 127) & ~(size_t)127;
	int n = (int)(POOL / one) - 2;
	n = n > STRIPS_MOST ? STRIPS_MOST : n;
	flat = pool;
	spare = pool + one / 2;
	for (int i = 0; i < n; i++)
		strips[i] = (strip_t){ .px = pool + one / 2 * (size_t)(i + 2), .at = -1 };
	nstrips = n;
	strip_w = shape.w;
	strip_way = shape.way;
}

static void lay(const uint16_t *from, uint16_t *to)	// as it lies on the glass
{
	const int w = strip_w;
	if (strip_way == D_UP) {
		memcpy(to, from, (size_t)w * ROWS * 2);
		return;
	}
	// (in squares: what is read a row at a time is written down, and there is more of it than the cache holds)
	for (int x0 = 0; x0 < w; x0 += 16)
		for (int y = 0; y < ROWS; y++) {
			const uint16_t *p = from + y * w + x0;
			const int x1 = x0 + 16 > w ? w : x0 + 16;
			for (int x = x0; x < x1; x++)
				if (strip_way == D_LEFT)
					to[x * ROWS + ROWS - 1 - y] = *p++;
				else
					to[(w - 1 - x) * ROWS + y] = *p++;
		}
}

static const web_engine_t *E;

// Which strip of the page is to be painted next, or -1: those that are seen first, then those round them, the nearest first
static int next_strip(void)
{
	const int h = V.h > 0 ? V.h : 0, last = (h - 1) / ROWS, y = seen_y, sx = seen_x;
	const int a = y / ROWS, b = (y + shape.h - 1) / ROWS;
	if (!nstrips || h <= 0)
		return -1;
	for (int i = a; i <= b && i <= last; i++) {
		const strip_t *const s = &strips[i % nstrips];
		if (i >= 0 && (s->at != i || s->st != S_GOOD || s->sx != sx))
			return i;
	}
	const int more = nstrips - (b - a + 1);
	for (int k = 1; k <= more; k++) {
		const int i = k % 3 ? b + k - k / 3 : a - k / 3;	// two below for each above
		if (i < 0 || i > last)
			continue;
		const strip_t *const s = &strips[i % nstrips];
		if (s->at != i || s->st != S_GOOD || s->sx != sx)
			return i;
	}
	return -1;
}

static bool paint(int i)
{
	const int sx = seen_x;
	painting = i;
	again = false;
	const bool ok = E->draw(i * ROWS, ROWS, flat, strip_w);
	painting = -1;
	if (!ok)
		return false;
	if (shape.night) {
		if (red_how < 0) {		// by the first of it: is most of it light?
			uint32_t light = 0;
			for (int k = 0; k < strip_w * ROWS; k += 37)
				light += (flat[k] >> 5 & 63) > 31;
			red_how = light * 2 > (uint32_t)(strip_w * ROWS / 37) ? RED_PAPER : RED_DARK;
		}
		d_redden_dots(flat, strip_w * ROWS, red_how);
	}
	lay(flat, spare);
	LOCK();
	strip_t *const s = &strips[i % nstrips];
	uint16_t *const was = s->px;
	s->px = spare;
	s->at = i;
	s->sx = sx;
	s->st = again ? S_OLD : S_GOOD;
	spare = was;
	UNLOCK();
	painted++;
	return true;
}

bool webtask_show(int x, int y, int w, int h, uint16_t paper)
{
	const int top = seen_y, sx = seen_x;
	bool all = true;
	LOCK();
	const bool fits = nstrips && strip_w == w && strip_way == d_way && pool;
	for (int i = top / ROWS; i * ROWS < top + h; i++) {
		const strip_t *const s = fits ? &strips[i % nstrips] : NULL;
		int r0 = top - i * ROWS, r1 = top + h - i * ROWS;	// its rows that are seen
		r0 = r0 < 0 ? 0 : r0;
		r1 = r1 > ROWS ? ROWS : r1;
		const int sy = y + i * ROWS + r0 - top;
		if (!s || s->at != i || s->st == S_NONE) {
			d_fill(x, sy, w, r1 - r0, paper);
			all = all && i * ROWS >= V.h;
			continue;
		}
		all = all && s->st == S_GOOD && s->sx == sx;
		const int by = s->sx - sx, from = by < 0 ? -by : 0, to = by < 0 ? w : w - by;	// (it was painted for a place further along)
		if (by > 0)
			d_fill(x, sy, by < w ? by : w, r1 - r0, paper);
		else if (by < 0)
			d_fill(x + (w + by > 0 ? w + by : 0), sy, -by < w ? -by : w, r1 - r0, paper);
		if (from >= to)
			continue;
		uint16_t *p;
		if (d_way == D_UP) {
			p = hw_fb() + (size_t)sy * LCD_W + x + from + by;
			for (int r = r0; r < r1; r++, p += LCD_W)
				memcpy(p, s->px + (size_t)r * (size_t)w + from, (size_t)(to - from) * 2);
			continue;
		}
		int along, down;
		p = d_lies(x + from + by, sy, to - from, r1 - r0, &along, &down);
		const uint16_t *q = d_way == D_LEFT ? s->px + from * ROWS + ROWS - r1 : s->px + (w - to) * ROWS + r0;
		for (int k = 0; k < down; k++, p += LCD_W, q += ROWS)
			memcpy(p, q, (size_t)along * 2);
	}
	UNLOCK();
	return all;
}
void webtask_seen(int x, int y)
{
	if (x == seen_x && y == seen_y)
		return;
	seen_x = x;
	seen_y = y;
	WAKE();
}

// ---- What sites keep here ------------------------------------------------------------------------------------------------
// Two blocks of bytes that are the engine's: "session" is forgotten when the P4 is switched off, "cookies" too unless they are to stay;
// then they are in the P4's own flash, never on the card, which anyone can take out. The third is webnet.c's
enum { KEEP_SESSION, KEEP_COOKIES, KEEP_STRICT, KEEPS };
static const char *const keep_name[KEEPS] = { "session", "cookies", "strict" };
static struct { uint8_t *b; int n; bool read, later; } keep[KEEPS];
static bool stays;
static uint32_t kept_ms;

static bool keep_path(int i, char *p, size_t n, const char *ext)
{
	const char *const root = hw_flash_root();
	if (!root)
		return false;
	snprintf(p, n, "%s/web", root);
	(void)mkdir(p, 0777);
	snprintf(p, n, "%s/web/%s%s", root, keep_name[i], ext);
	return true;
}
static void keep_read(int i)
{
	char p[80];
	struct stat st;
	if (keep[i].read)
		return;
	keep[i].read = true;
	if (i == KEEP_SESSION || (i == KEEP_COOKIES && !stays) || !keep_path(i, p, sizeof(p), "") || stat(p, &st) != 0 || st.st_size <= 0 || st.st_size > 1 << 20)
		return;
	FILE *const f = fopen(p, "rb");
	uint8_t *const b = f ? malloc((size_t)st.st_size) : NULL;
	if (b && fread(b, 1, (size_t)st.st_size, f) == (size_t)st.st_size) {
		keep[i].b = b;
		keep[i].n = (int)st.st_size;
	} else {
		free(b);
	}
	if (f)
		fclose(f);
}
static void keep_write(int i)
{
	char p[80], q[80];
	keep[i].later = false;
	if (!keep_path(i, p, sizeof(p), "") || !keep_path(i, q, sizeof(q), ".new"))
		return;
	if (!keep[i].n) {
		(void)unlink(p);
		return;
	}
	FILE *const f = fopen(q, "wb");		// (written beside it first: what is there is good until all of the new one is)
	const bool ok = f && fwrite(keep[i].b, 1, (size_t)keep[i].n, f) == (size_t)keep[i].n;
	if (f && (fclose(f) != 0 || !ok)) {
		(void)unlink(q);
		return;
	}
	if (ok) {
		(void)unlink(p);
		(void)rename(q, p);
	}
}
static bool keep_set(int i, const void *b, int n)
{
	uint8_t *const c = n > 0 ? malloc((size_t)n) : NULL;
	if (n > 0 && !c)
		return false;
	if (n > 0)
		memcpy(c, b, (size_t)n);
	const bool same = keep[i].n == n && (!n || !memcmp(keep[i].b, c, (size_t)n));
	free(keep[i].b);
	keep[i].b = c;
	keep[i].n = n > 0 ? n : 0;
	keep[i].read = true;
	if (!same && (i == KEEP_STRICT || (i == KEEP_COOKIES && stays)))
		keep[i].later = true;
	return true;
}
static void keep_poll(bool now)		// to the flash at most once a minute, and when it is closed
{
	if (!now && hw_ms() - kept_ms < 60000u)
		return;
	kept_ms = hw_ms();
	const int n = webnet_strict(NULL, 0);
	uint8_t *const b = n > 4 || keep[KEEP_STRICT].n > 4 ? malloc((size_t)n + 1) : NULL;
	if (b)
		(void)keep_set(KEEP_STRICT, b, webnet_strict(b, n));
	free(b);
	for (int i = 0; i < KEEPS; i++)
		if (keep[i].later)
			keep_write(i);
}

// ---- What the engine asks of the P4 --------------------------------------------------------------------------------------
static jmp_buf out;			// where it goes on when the engine is over in the middle of something
static const char *fell_why;

static uint32_t h_ms(void) { return hw_ms(); }
int64_t webnet_utc(void)
{
	const uint32_t t = app_time();
	return t ? (int64_t)t + 946684800 : 0;
}
static uint32_t h_random(void) { return hw_rand(); }

static bool fresh;			// another page is up: what is said next is its address
static bool same_page(const char *a, const char *b)	// but for the place on it
{
	const size_t n = strcspn(a, "#");
	return n && n == strcspn(b, "#") && !strncmp(a, b, n);
}
static void h_say(int what, int a, int b, const char *text)
{
	const char *const t = text ? text : "";
	bool up = false;
	if (what == WEB_SAY_DRAW) {
		if (a < 0)
			a = 0;
		LOCK();
		for (int i = 0; i < nstrips; i++)
			if (strips[i].at >= 0 && strips[i].at * ROWS < b && (strips[i].at + 1) * ROWS > a && strips[i].st == S_GOOD)
				strips[i].st = S_OLD;
		again = again || (painting >= 0 && painting * ROWS < b && (painting + 1) * ROWS > a);
		UNLOCK();
		return;
	}
	LOCK();
	switch (what) {
	case WEB_SAY_BUSY:
		V.busy = a;
		if (!a)
			V.going[0] = 0;
		break;
	case WEB_SAY_TITLE:
		if (!V.going[0])		// (or else it is the next page's: it is said again when that has come up)
			snprintf(V.title, sizeof(V.title), "%s", t);
		break;
	case WEB_SAY_URL:
		// said when a page begins to come in, when it has come up, and when another place on it is gone to
		if (fresh || !V.busy || same_page(V.url, t)) {
			snprintf(V.url, sizeof(V.url), "%s", t);
			V.going[0] = 0;
			up = true;
			V.pages += fresh;
			fresh = false;
		} else {
			snprintf(V.going, sizeof(V.going), "%s", t);
		}
		break;
	case WEB_SAY_SIZE:
		V.w = a;
		V.h = b;
		for (int i = 0; i < nstrips; i++)	// (what is past its end now isn't there any more)
			if (strips[i].at * ROWS >= b)
				strips[i].st = S_NONE;
		break;
	case WEB_SAY_GOTO:
		V.go_x = a;
		V.go_y = b;
		V.goes++;
		break;
	case WEB_SAY_STATUS: snprintf(V.status, sizeof(V.status), "%s", t); break;
	case WEB_SAY_CARET:
		V.typing = a >= 0;
		V.picked += V.typing && tapping;
		V.caret_x = a & 0xFFFF;
		V.caret_h = a >> 16;
		V.caret_y = b;
		snprintf(V.kind, sizeof(V.kind), "%s", a >= 0 ? t : "");
		V.carets++;
		break;
	case WEB_SAY_FILE:
		snprintf(V.file, sizeof(V.file), "%s", t);
		V.file_n = a;
		V.files++;
		break;
	case WEB_SAY_FOUND:
		V.found = a;
		V.of = b;
		break;
	case WEB_SAY_POPUPS: V.popups = a; break;
	case WEB_SAY_CUT:			// said of each new page, just before its address is
		V.cut = a;
		V.ours = b;
		fresh = true;
		red_how = -1;
		break;
	case WEB_SAY_CHOICES:
		free(list);
		list = strdup(t);
		V.many = a;
		V.lists++;
		break;
	default: break;
	}
	UNLOCK();
	if (up)
		webnet_shown(t);
	changed();
}

static int h_ask(const web_ask_t *a)
{
	net_use();
	if (a->what == WEB_FOR_PAGE && !a->body) {
		LOCK();
		free(asked_url);
		free(asked_head);
		asked_url = strdup(a->url);
		asked_head = strdup(a->head ? a->head : "");
		UNLOCK();
	}
	return webnet_ask(a);
}
static int h_load(const char *name, void *b, int max)
{
	for (int i = 0; i < KEEP_STRICT; i++)
		if (!strcmp(name, keep_name[i])) {
			keep_read(i);
			if (b && max > 0 && keep[i].n)
				memcpy(b, keep[i].b, (size_t)(keep[i].n < max ? keep[i].n : max));
			return keep[i].n ? keep[i].n : -1;
		}
	return -1;
}
static bool h_keep(const char *name, const void *b, int n)
{
	for (int i = 0; i < KEEP_STRICT; i++)
		if (!strcmp(name, keep_name[i]))
			return keep_set(i, b, n);
	return false;
}
static void __attribute__((noreturn)) h_stop(const char *why)
{
	fell_why = why ? why : "";
	longjmp(out, 1);
}
static void hurt(void) { h_stop("fell"); }	// (webload.h: it did what can't be done, or was taken out of what it was at)

static const web_host_t host = { .version = WEB_API, .ms = h_ms, .utc = webnet_utc, .random = h_random, .say = h_say, .ask = h_ask, .got = webnet_got,
				 .drop = webnet_drop, .load = h_load, .keep = h_keep, .stop = h_stop };

// ---- Its beginning and its end -------------------------------------------------------------------------------------------
static void *room;
static size_t room_n;
static web_loaded_t in;
static web_setup_t setup;
static bool shaped;			// the engine goes by the shape there is now
static bool stopping;			// it is being taken out of what it is at
static bool forgetting;			// all that sites keep here is to go
static const void *lent;		// the web's part is fetching something for this other one (locked)

static void setup_now(void)		// (locked)
{
	setup.w = shape.w;
	setup.h = shape.h;
	setup.scale = shape.scale;
	setup.flags = shape.flags;
}

static void put_away(void)
{
	E = NULL;
	webload_net(NULL);
	webnet_leave();
	webunload();
	LOCK();
	free(room);
	free(pool);
	room = NULL;
	pool = spare = flat = NULL;
	nstrips = 0;
	room_n = 0;
	while (do_out != do_in)
		free(dos[do_out++ % DOS].s);
	UNLOCK();
	at_since = 0;
	keep_poll(true);
}

static void over(uint8_t state, const char *why)	// it is closed, or couldn't be opened
{
	put_away();
	LOCK();
	const uint32_t s[] = { V.pages, V.goes, V.carets, V.files, V.lists, V.looked, V.session, V.picked };
	memset(&V, 0, sizeof(V));		// (what is counted goes on: a screen that looks again sees that it has moved)
	V.pages = s[0] + 1;
	V.goes = s[1];
	V.carets = s[2] + 1;
	V.files = s[3];
	V.lists = s[4];
	V.looked = s[5];
	V.session = s[6];
	V.picked = s[7];
	V.state = state;
	snprintf(V.why, sizeof(V.why), "%s", why);
	if (state == WT_FELL)
		wanted = false;
	if (!lent)				// (a file for the DM-32's app comes all the same)
		webnet_stop();
	UNLOCK();
	changed();
}

static bool begin(void)
{
	char why[100] = "";
	LOCK();
	V.state = WT_OPENING;
	UNLOCK();
	changed();
	stopping = fresh = tapping = false;
	keep_read(KEEP_STRICT);
	if (keep[KEEP_STRICT].n)
		webnet_strict_load(keep[KEEP_STRICT].b, keep[KEEP_STRICT].n);
	bool ok = webload(&in, why, sizeof(why));
	uint16_t *const p = ok ? BIG(POOL) : NULL;
#ifdef ESP_PLATFORM
	const size_t one = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM), all = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
#else
	const size_t one = ROOM_MOST + ALIGNS, all = one + ROOM_LEFT;
#endif
	room_n = all > ROOM_LEFT ? all - ROOM_LEFT : 0;
	room_n = room_n + ALIGNS > one ? one > ALIGNS ? one - ALIGNS : 0 : room_n;
	room_n = (room_n > ROOM_MOST ? ROOM_MOST : room_n) & ~(size_t)4095;
	room = p && room_n >= ROOM_LEAST ? BIG(room_n) : NULL;
	if (ok && !room) {
		snprintf(why, sizeof(why), "There isn't enough memory free just now. Try again in a moment.");
		LOG("no room for it: %u free, %u in one piece", (unsigned)all, (unsigned)one);
		ok = false;
	}
	LOCK();
	pool = p;
	if (ok) {
		cut_strips();
		setup_now();
		shaped = true;
	}
	UNLOCK();
	if (ok) {
		setup.mem = room;
		setup.mem_n = room_n;
		setup.fonts = in.fonts;
		setup.fonts_n = in.fonts_n;
		setup.agent = AGENT;
		webnet_start(AGENT);
		webload_net(hurt);
		const web_engine_t *const e = in.way_in(&host);
		ok = e && e->version == WEB_API && e->start(&setup);
		if (!ok)
			snprintf(why, sizeof(why), "The browser didn't start.");
		E = ok ? e : NULL;
	}
	if (!ok) {
		over(WT_FELL, why);
		return false;
	}
	LOCK();
	V.state = WT_UP;
	V.session++;
	V.room = (uint32_t)room_n;
	red_how = -1;
	UNLOCK();
	changed();
	return true;
}

static void forget(void)
{
	char p[80];
	forgetting = false;
	for (int i = 0; i < KEEPS; i++) {
		free(keep[i].b);
		keep[i].b = NULL;
		keep[i].n = 0;
		keep[i].read = true;
		keep[i].later = false;
		if (keep_path(i, p, sizeof(p), ""))
			(void)unlink(p);
	}
	webnet_strict_forget();
}

// ---- A turn ----------------------------------------------------------------------------------------------------------------
static void do_it(const do_t *d)
{
	web_there_t t;
	switch (d->what) {
	case DO_OPEN: E->open(d->s, d->a); break;
	case DO_MOVE: E->move(d->a); break;
	case DO_TAP:
		tapping = true;
		E->tap(d->a, d->b);
		tapping = false;
		break;
	case DO_LOOK:
		E->there(d->a, d->b, &t);
		LOCK();
		V.there = t;
		V.looked = (uint32_t)d->c;
		UNLOCK();
		changed();
		break;
	case DO_PUSH: (void)E->push(d->a, d->b, d->c, d->d); break;
	case DO_KEY: (void)E->key((uint32_t)d->a); break;
	case DO_CHOOSE: E->choose(d->a); break;
	case DO_FIND: E->find(d->s, d->a); break;
	default: E->cookies(d->a); break;
	}
}

#ifndef ESP_PLATFORM
const char *webtask_try_fall;		// for the tests: it stops, saying that
#endif
static uint32_t turn(void)		// how long it may be left alone after it, ms
{
	static int sx = -1, sy = -1;
	LOCK();
	const bool on = wanted;
	UNLOCK();
	if (!E) {
		sx = sy = -1;
		if (forgetting)
			forget();
		static uint32_t since;		// it waits from then on
		if (!on) {
			since = 0;
			return 1000;
		}
		// The map in 3D has most of what the engine wants, and gives it back as the browser is opened (webscr.c), but not at once
		const int deep = deep_state();
		if (!since)
			since = ms_mark(hw_ms());
		if ((deep == DEEP_ON || deep == DEEP_OPENING) && hw_ms() - since < 10000u)
			return 30;
		since = 0;
		at_since = ms_mark(hw_ms());
		(void)begin();
		at_since = 0;
		return 0;
	}
	at_since = ms_mark(hw_ms());
	if (!on || forgetting) {		// (there is no other way to have it forget all: it is closed, and opened again)
		E->end();
		over(on ? WT_OPENING : WT_OFF, "");
		return 0;
	}
	if (!shaped) {
		LOCK();
		if (shape.w != strip_w || shape.way != strip_way || !nstrips)
			cut_strips();
		else
			for (int i = 0; i < nstrips; i++)
				strips[i].st = strips[i].st == S_GOOD ? S_OLD : strips[i].st;
		setup_now();
		shaped = true;
		red_how = -1;
		UNLOCK();
		E->change(&setup);
	}
	if (sx != seen_x || sy != seen_y)
		E->seen(sx = seen_x, sy = seen_y);
	for (int i = 0; i < 8; i++) {
		LOCK();
		do_t d = { 0 };
		const bool some = do_out != do_in;
		if (some)
			d = dos[do_out++ % DOS];
		UNLOCK();
		if (!some)
			break;
		do_it(&d);
		free(d.s);
	}
#ifndef ESP_PLATFORM
	if (webtask_try_fall) {
		const char *const why = webtask_try_fall;
		webtask_try_fall = NULL;
		h_stop(why);
	}
#endif
	uint32_t wait = E->turn();
	if (V.busy)
		net_use();
	if (!resting) {				// a strip, and then the engine again: a page that is coming in goes on coming
		const int k = next_strip();
		if (k >= 0 && paint(k))
			wait = 0;
	}
	at_since = 0;
	static uint32_t t0;
	if (hw_ms() - t0 > 1000u) {
		uint32_t most;
		t0 = hw_ms();
		E->memory(&V.held, &most);
		keep_poll(false);
	}
	return do_out != do_in ? 0 : resting && !V.busy && wait < 200 ? 200 : wait;
}

static uint32_t step(void)
{
	if (setjmp(out)) {			// it was over in the middle of that
		LOG("it stopped: %s", fell_why);
		over(WT_FELL, stopping ? "It was stopped." : !strcmp(fell_why, "memory") ? "That page takes more memory than there is." : "The browser stumbled over that page, and was closed.");
		return 0;
	}
	return turn();
}

#ifdef ESP_PLATFORM
static void web_task(void *arg)
{
	(void)arg;
	for (;;) {
		const uint32_t w = step();
		LOCK();
		if (!wanted && !E) {
			task = NULL;
			UNLOCK();
			vTaskDeleteWithCaps(NULL);
		}
		UNLOCK();
		// (at least a tick's rest each time: something else of this core's may be waiting that has no more right to it than this has)
		(void)ulTaskNotifyTake(pdTRUE, w ? pdMS_TO_TICKS(w > 1000 ? 1000 : w) + 1 : 1);
	}
}
static void task_up(void)
{
	LOCK();
	if (!task && xTaskCreatePinnedToCoreWithCaps(web_task, "browser", STACK, NULL, 2, &task, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
		task = NULL;
		wanted = false;
		V.state = WT_FELL;
		snprintf(V.why, sizeof(V.why), "There isn't enough memory free just now. Try again in a moment.");
	}
	UNLOCK();
}
static void lock_up(void)
{
	if (!mx)
		mx = xSemaphoreCreateMutex();
}
static bool task_there(void) { return mx != NULL; }
#else
void webtask_work(void)
{
	(void)step();
}
static void task_up(void) {}
static void lock_up(void) {}
static bool task_there(void) { return true; }
#endif

// ---- For the screens ------------------------------------------------------------------------------------------------------
void webtask_start(const web_shape_t *s)
{
	lock_up();
	LOCK();
	const bool was = wanted;
	wanted = true;
	resting = false;
	if (!was) {
		V.state = WT_OPENING;
		V.why[0] = 0;
	}
	UNLOCK();
	webtask_shape(s);
	task_up();
	WAKE();
	changed();
}
void webtask_end(void)
{
	lock_up();
	LOCK();
	wanted = false;
	UNLOCK();
	WAKE();
}
void webtask_shape(const web_shape_t *s)
{
	LOCK();
	if (memcmp(&shape, s, sizeof(shape))) {
		shape = *s;
		shaped = false;
	}
	UNLOCK();
	WAKE();
}
void webtask_rest(bool on)
{
	if (resting == on)
		return;
	resting = on;
	WAKE();
}
// From any task: it is closed, and its memory given back, unless it is being looked at. False: it wasn't open, or is up
bool webtask_give(void)
{
	if (!task_there())
		return false;
	LOCK();
	const bool go = wanted && resting;
	if (go)
		wanted = false;
	UNLOCK();
	if (go)
		WAKE();
	return go;
}
bool webtask_off(void)
{
	LOCK();
	const bool off = V.state == WT_OFF || V.state == WT_FELL;
	UNLOCK();
	return off;
}
uint32_t webtask_serial(void) { return serial; }
uint32_t webtask_painted(void) { return painted; }
bool webtask_lent(void) { return lent != NULL; }
bool webtask_lend(const void *to, bool on)
{
	web_save_t s;
	if (lent ? lent != to : !on)
		return false;
	if (!lent) {
		webnet_saving(&s);
		if (s.state == SAVE_GOING)
			return false;
	}
	lock_up();
	LOCK();
	lent = on ? to : NULL;
	const bool its_own = wanted || V.state == WT_UP || V.state == WT_OPENING;
	UNLOCK();
	if (its_own)
		return on;
	if (on)
		webnet_start(AGENT);
	else
		webnet_stop();
	return on;
}
void webtask_view(web_view_t *v)
{
	lock_up();
	LOCK();
	*v = V;
	UNLOCK();
}
void webtask_open(const char *url, bool by_hand)
{
	if (by_hand)
		webnet_by_hand(url);
	tell((do_t){ .what = DO_OPEN, .a = by_hand, .s = strdup(url) });
}
void webtask_move(int by) { tell((do_t){ .what = DO_MOVE, .a = by }); }
void webtask_tap(int x, int y) { tell((do_t){ .what = DO_TAP, .a = x, .b = y }); }
uint32_t webtask_look(int x, int y)
{
	looks++;
	tell((do_t){ .what = DO_LOOK, .a = x, .b = y, .c = (int)looks });
	return looks;
}
void webtask_push(int x, int y, int dx, int dy) { tell((do_t){ .what = DO_PUSH, .a = x, .b = y, .c = dx, .d = dy }); }
void webtask_key(uint32_t c) { tell((do_t){ .what = DO_KEY, .a = (int)c }); }
void webtask_choose(int which) { tell((do_t){ .what = DO_CHOOSE, .a = which }); }
void webtask_find(const char *what, int way) { tell((do_t){ .what = DO_FIND, .a = way, .s = what ? strdup(what) : NULL }); }
void webtask_cookies(int what) { tell((do_t){ .what = DO_COOKIES, .a = what }); }
char *webtask_list(void)
{
	LOCK();
	char *const s = list ? strdup(list) : NULL;
	UNLOCK();
	return s;
}
char *webtask_head(const char *url)
{
	LOCK();
	char *const s = asked_url && asked_head && !strcmp(asked_url, url) ? strdup(asked_head) : NULL;
	UNLOCK();
	return s;
}
uint32_t webtask_stuck(void)
{
	const uint32_t t = at_since;
	return t ? hw_ms() - t : 0;
}
void webtask_break(void)
{
	stopping = true;
	LOCK();					// (so that it isn't taken out with the lock in its hand)
	(void)webload_break();
	UNLOCK();
}

void webtask_stay(bool on)
{
	lock_up();
	if (stays == on)
		return;
	stays = on;
	if (on)
		keep[KEEP_COOKIES].later = keep[KEEP_COOKIES].n > 0;	// what there is already
	else {
		char p[80];
		if (keep_path(KEEP_COOKIES, p, sizeof(p), ""))
			(void)unlink(p);
	}
}
void webtask_forget(void)
{
	lock_up();
	LOCK();
	forgetting = true;
	const bool now = !wanted && !E;
	UNLOCK();
	if (now)
		forget();		// (nobody else is at it)
	WAKE();
}
