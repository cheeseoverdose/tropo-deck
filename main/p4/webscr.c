// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The web browser's screens: the page, with its address over it and its buttons under it, which get out of the way as it is moved down;
// tabs, bookmarks and the pages looked at, and its settings. The page itself is webtask.c's, which runs the engine; one page is in
// memory at a time, that of the tab that is up: another tab's is fetched again when it is gone to, and is where it was left.
#include "p4app.h"
#include "deep.h"
#include "dmtrk.h"
#include "webkeep.h"
#include "webnet.h"
#include "webtask.h"
#include "tcache.h"
#include "wifi.h"
#include "../inbox.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

#define N(a) (int)(sizeof(a) / sizeof((a)[0]))
#define BAR	(ui_wide() ? 68 : 76)	// the address's bar,
#define TOOL	(ui_wide() ? 0 : 100)	// ... and the buttons' under the page. Held sideways they are in the one bar
#define SLOP	14			// a finger that has gone this far moves the page
#define EDGE	28			// (a swipe from there is the way back, ui.c)
#define HOLD_MS	480u
#define AWAY_MS	90000u			// left alone this long, with another app up, it gives its memory back
#define PAPER	(dark() ? RGB(32, 32, 32) : 0xFFFF)

static EXT_BSS web_view_t V;		// what the engine said last, as it was looked at last
static uint32_t v_serial, v_painted;
static volatile bool up;		// the browser's app is
static uint32_t away_ms;		// ... since when it isn't
static float sy, vy;			// how far the page is moved up, and how fast that goes on by itself: dots, and dots a millisecond
static int sx;
static float hid;			// ... and how much of the address's bar is out of the way
static bool kb;				// the keyboard is up
static struct { bool is; uint32_t picked, pages; } off;	// Esc has left the field that was typed into: until another is touched, or the same one again
static uint32_t v_carets, v_picked, v_pages, v_goes, v_files, v_lists, v_session, v_card;

static const char *shown_name(char *b, size_t n, const char *utf8)
{
	d_from_utf8(b, n, (const uint8_t *)utf8, (int)strlen(utf8));
	return b;
}
static bool dark(void) { return WEB.light == WEB_DARK_ALWAYS || (WEB.light == WEB_LIGHT_AS_SCREEN && th_night); }

// ---- Addresses --------------------------------------------------------------------------------------------------------
static const struct { const char *name, *url; } search[WEB_SEARCHES] = {	// (these answer without a script)
	{ "DuckDuckGo", "https://html.duckduckgo.com/html/?q=" },
	{ "Mojeek", "https://www.mojeek.com/search?q=" },
	{ "Wikipedia", "https://en.wikipedia.org/w/index.php?search=" },
};

static bool is_address(const char *s)
{
	const size_t n = strcspn(s, "/?#");
	const char *colon = memchr(s, ':', n);
	const size_t h = colon ? (size_t)(colon - s) : n;
	const char *dot = NULL;
	if (!h || strchr(s, ' '))
		return false;
	for (size_t i = 0; i < h; i++) {
		if (!isalnum((unsigned char)s[i]) && !strchr("-._", s[i]))
			return false;
		if (s[i] == '.')
			dot = s + i;
	}
	if (colon) {
		const char *p = colon + 1;
		if (p == s + n)
			return false;
		for (; p < s + n; p++)
			if (!isdigit((unsigned char)*p))
				return false;
	}
	if (s[strspn(s, "0123456789.")] == 0 || strspn(s, "0123456789.") >= h) {	// figures: an address when there are four of them
		int dots = 0;
		for (size_t i = 0; i < h; i++)
			dots += s[i] == '.';
		return dots == 3;
	}
	if (!dot)
		return colon || s[n] == '/';		// (router/)
	size_t end = 0;
	for (const char *p = dot + 1; p < s + h; p++, end++)
		if (!isalpha((unsigned char)*p) && strncasecmp(dot + 1, "xn--", 4))
			return false;
	return end >= 2;
}

// What was typed, as an address: one it is, or what is looked for
static void address_of(const char *typed, char *out, size_t n)
{
	char t[600];
	while (*typed == ' ')
		typed++;
	snprintf(t, sizeof(t), "%s", typed);
	for (size_t k = strlen(t); k && t[k - 1] == ' ';)
		t[--k] = 0;
	if (!strncasecmp(t, "http://", 7) || !strncasecmp(t, "https://", 8)) {
		snprintf(out, n, "%s", t);
	} else if (is_address(t)) {
		snprintf(out, n, "http://%s", t);	// (HTTPS is tried first: webnet.c)
	} else {
		size_t k = (size_t)snprintf(out, n, "%s", search[WEB.search].url);
		for (const char *p = t; *p && k + 4 < n; p++) {
			if (isalnum((unsigned char)*p) || strchr("-_.~", *p))
				out[k++] = *p;
			else if (*p == ' ')
				out[k++] = '+';
			else
				k += (size_t)sprintf(out + k, "%%%02X", (unsigned)(unsigned char)*p);
		}
		out[k] = 0;
	}
}
static const char *host_at(const char *url, size_t *n)
{
	const char *p = strstr(url, "://");
	p = p ? p + 3 : url;
	const size_t k = strcspn(p, "/?#");
	const char *at = memchr(p, '@', k);
	const char *const h = at ? at + 1 : p;
	*n = k - (size_t)(h - p);
	return h;
}
static void host_text(char *b, size_t n, const char *url)	// for whoever reads it: without its www
{
	size_t k;
	const char *h = host_at(url, &k);
	if (k > 4 && !strncmp(h, "www.", 4)) {
		h += 4;
		k -= 4;
	}
	snprintf(b, n, "%.*s", (int)(k < n ? k : n - 1), h);
}
static bool same_host(const char *a, const char *b)
{
	size_t m, n;
	const char *const x = host_at(a, &m), *const y = host_at(b, &n);
	return m == n && !strncmp(x, y, m);
}
static bool same_page(const char *a, const char *b)
{
	const size_t n = strcspn(a, "#");
	return n && n == strcspn(b, "#") && !strncmp(a, b, n);
}

// ---- Tabs ---------------------------------------------------------------------------------------------------------------
#define TABS 12
#define STEPS 24
typedef struct {
	char *url, *title;
	int y;				// how far down it was left
	bool own;			// whoever holds the P4 gave its address, or it was gone to from one of its own site
} step_t;
typedef struct { step_t s[STEPS]; int n, at; } tab_t;	// n 0: nothing yet, it is at the start
static EXT_BSS tab_t tabs[TABS];
static int ntabs = 1, now;
enum { TO_NONE, TO_NEW, TO_STEP };
static struct { uint8_t what; int to; uint32_t ms; } to;	// where the page that is coming goes, and since when it is
static int want_y = -1;			// where it is to be once it is long enough
static uint32_t want_ms;
static void coming(int what, int step)
{
	to.what = (uint8_t)what;
	to.to = step;
	to.ms = hw_ms();
}

static tab_t *tab(void) { return &tabs[now]; }
static step_t *step(void) { return tab()->n ? &tab()->s[tab()->at] : NULL; }
static void step_free(step_t *s)
{
	free(s->url);
	free(s->title);
	memset(s, 0, sizeof(*s));
}
static void step_add(tab_t *t, const char *url, const char *title, bool own)
{
	while (t->n > t->at + 1)		// (what was gone back from is gone)
		step_free(&t->s[--t->n]);
	if (t->n == STEPS) {
		step_free(&t->s[0]);
		memmove(&t->s[0], &t->s[1], (STEPS - 1) * sizeof(step_t));
		memset(&t->s[STEPS - 1], 0, sizeof(step_t));
		t->n--;
	}
	t->s[t->n] = (step_t){ .url = strdup(url), .title = strdup(title), .own = own };
	if (t->s[t->n].url && t->s[t->n].title)
		t->at = t->n++;
	else
		step_free(&t->s[t->n]);
}
static void tabs_keep(void)		// for the next time, unless nothing is to be kept
{
	webkeep_clear(KEPT_TABS);
	if (WEB.no_past)
		return;
	for (int i = 0; i < ntabs; i++)
		if (tabs[i].n)
			webkeep_add(KEPT_TABS, tabs[i].s[tabs[i].at].url, tabs[i].s[tabs[i].at].title);
}
static void left(void)			// where this page is, for when it is come back to: seen to all the while, as it may go at any moment
{
	step_t *const s = step();
	if (s && !V.going[0] && want_y < 0 && to.what == TO_NONE && V.state == WT_UP)
		s->y = (int)sy;
}

static void still(void) { vy = 0; }
static void at_top(void)
{
	sy = 0;
	sx = 0;
	hid = 0;
	still();
	want_y = -1;
}
static void keyboard(bool on);

static void step_open(void)		// the page this tab is at
{
	step_t *const s = step();
	keyboard(false);
	if (!s) {
		webtask_move(2);
		at_top();
		return;
	}
	coming(TO_STEP, tab()->at);
	webtask_open(s->url, s->own);
	ui_dirty();
}
static void go(const char *url)		// to an address that was given
{
	left();
	coming(TO_NEW, 0);
	webtask_open(url, true);
	keyboard(false);
	hid = 0;
	ui_dirty();
}
static void step_by(int by)
{
	tab_t *const t = tab();
	if (t->at + by < 0 || t->at + by >= t->n)
		return;
	left();
	if (same_page(t->s[t->at].url, t->s[t->at + by].url) && V.state == WT_UP) {	// another place on the same page
		t->at += by;
		want_y = t->s[t->at].y;
		want_ms = hw_ms();
		ui_dirty();
		return;
	}
	t->at += by;
	step_open();
}
static void tab_to(int i)
{
	left();
	now = i;
	at_top();
	step_open();
}
static void tab_new(void)
{
	int i = 0;
	while (i < ntabs && tabs[i].n)		// (one that is empty still is as good)
		i++;
	if (i == ntabs && ntabs < TABS)
		ntabs++;
	else if (i == ntabs) {
		ui_toast("There are %d tabs open. Close one first", TABS);
		return;
	}
	tab_to(i);
}
static void tab_close(int i)
{
	for (int k = 0; k < tabs[i].n; k++)
		step_free(&tabs[i].s[k]);
	memmove(&tabs[i], &tabs[i + 1], (size_t)(TABS - 1 - i) * sizeof(tab_t));
	memset(&tabs[TABS - 1], 0, sizeof(tab_t));
	ntabs = ntabs > 1 ? ntabs - 1 : 1;
	const bool here = i == now;
	if (now > i || now >= ntabs)
		now--;
	now = now < 0 ? 0 : now;
	if (here) {
		at_top();
		step_open();
	}
}

// ---- Where things are ---------------------------------------------------------------------------------------------------
static int px, pw;			// the page's part of the screen: from there, so wide. How high it is depends on the bars
static void places(void)
{
	px = ui_wide() ? 64 : 0;	// (sideways clear of the camera's hole, and of the round corners at the other end)
	pw = D_W - 2 * px;
}
static bool start_up(void) { return !step() && !V.busy && to.what == TO_NONE; }
static void my_file(web_save_t *f)		// the file that the browser fetches: what comes for somebody else isn't its own
{
	if (webtask_lent())
		memset(f, 0, sizeof(*f));
	else
		webnet_saving(f);
}
// (while something is typed that bar stays, as it says where that goes; but for sideways, where it takes too much of what is left)
static float away(void) { return !kb ? hid : ui_wide() ? (float)BAR : 0; }
static int bar_y(void) { return UI_STATUS - (int)(away() + 0.5f); }			// the address's bar,
static int page_y(void) { return bar_y() + BAR; }					// the page under it,
static int foot_y(void)									// ... and where that ends
{
	if (kb)
		return ui_keys_top() - (ui_keys_top() < D_H ? 60 : 0);
	return D_H - TOOL + (int)(hid * (float)TOOL / (float)BAR + 0.5f);
}
#define TAIL 40				// so much of nothing after the page's end: the screen's corners are round
static float most_y(void)
{
	const int m = V.h + (V.h > foot_y() - page_y() ? TAIL : 0) - (foot_y() - page_y());
	return m > 0 ? (float)m : 0;
}
static int most_x(void) { return V.w > pw ? V.w - pw : 0; }

static bool popups_let;			// this page's pop-ups are let be seen
static uint32_t popups_page;
static void shape_now(void)
{
	static const int sizes[WEB_SIZES] = { 120, 135, 150, 170, 195, 230 };
	web_shape_t s;
	memset(&s, 0, sizeof(s));
	places();
	s.w = pw;
	s.h = D_H - UI_STATUS - BAR - TOOL;	// (as it is with everything up: what a page makes as high as the screen fits then)
	s.scale = sizes[WEB.size];
	s.flags = (WEB.no_popups && !(popups_let && popups_page == V.pages) ? WEB_NO_POPUPS : 0) | (WEB.no_ads ? WEB_NO_ADS | WEB_TRACKED : 0) | (WEB.no_pictures ? WEB_NO_PICTURES : 0) | (dark() ? WEB_DARK : 0);
	s.way = d_way;
	s.night = th_night;
	static web_shape_t was;
	if (memcmp(&was, &s, sizeof(s))) {
		// the same place on it, near enough, once it is as long as it will be
		if (was.w && (was.w != s.w || was.scale != s.scale) && V.h > 0 && V.state == WT_UP) {
			const float part = sy / (float)V.h;
			const float longer = (float)was.w / (float)s.w * (float)s.scale / (float)was.scale;
			want_y = (int)(part * (float)V.h * longer * (float)s.scale / (float)was.scale);
			want_ms = hw_ms();
		}
		was = s;
		webtask_shape(&s);
	}
}
static void begin(void)
{
	web_shape_t s;
	memset(&s, 0, sizeof(s));
	places();
	s.w = pw;
	s.h = D_H - UI_STATUS - BAR - TOOL;
	s.scale = 150;
	s.way = d_way;
	webtask_stay(WEB.stay);
	tc_trim();				// (the maps' squares, some 15 MB, that the card has. The 3D one's take a moment: webtask.c waits for them)
	deep_close();
	webtask_start(&s);
	shape_now();
}

// ---- Moved with a finger --------------------------------------------------------------------------------------------------
// The page goes up under the bar, and takes the bar with it: first that, then the page. Down again likewise
static void moved(float by)		// by so much further down the page
{
	const float bar = (float)BAR;
	const bool short_ = V.h <= D_H - UI_STATUS - BAR - TOOL;
	if (!short_ && !kb) {
		const float h = hid + by;
		const float to_ = h < 0 ? 0 : h > bar ? bar : h;
		by -= to_ - hid;
		hid = to_;
	}
	sy += by;
	if (sy > most_y())
		sy = most_y();
	if (sy < 0)
		sy = 0;
}

static struct {
	bool on;
	int f;				// which finger
	int x0, y0, x, y;
	uint32_t t0;
	uint8_t what;			// F_*
	uint32_t look;			// what was asked of the engine about the place it is at
	float sy0;
	struct { int y; uint32_t ms; } trail[6];
	int ntrail;
	int dx, dy;			// for what is moved on by itself: what hasn't been told yet
} fin;
enum { F_DOWN, F_PAGE, F_PART, F_PINCH, F_DONE };
static struct { float d0; int x, y; } two;	// a second finger

static void to_page(int x, int y, int *a, int *b)
{
	*a = x - px + sx;
	*b = y - page_y() + (int)sy;
}

static void look_again(void);
static bool page_touch(scr_t *s, int f, int ev, int x, int y, uint32_t ms)
{
	(void)s;
	int a, b;
	if (kb && ((ev == TOUCH_DOWN && y >= ui_keys_top() - 10) || (ev != TOUCH_DOWN && !(fin.on && fin.f == f))))
		return ui_keys_touch(f, ev, x, y, ms);
	if (ev == TOUCH_DOWN) {
		if (start_up() || V.state != WT_UP || x < EDGE || y < page_y() || y >= foot_y())
			return false;
		if (fin.on && fin.f != f) {		// two: how big it is
			const float dx = (float)(x - fin.x), dy = (float)(y - fin.y);
			two.d0 = sqrtf(dx * dx + dy * dy);
			two.x = x;
			two.y = y;
			fin.what = F_PINCH;
			still();
			return true;
		}
		const bool stops = vy != 0;		// (a finger on a page that is going only stops it)
		still();
		memset(&fin, 0, sizeof(fin));
		fin.on = true;
		fin.f = f;
		fin.x0 = fin.x = x;
		fin.y0 = fin.y = y;
		fin.t0 = ms;
		fin.what = stops ? F_DONE : F_DOWN;
		fin.trail[0].y = y;
		fin.trail[0].ms = ms;
		fin.ntrail = 1;
		to_page(x, y, &a, &b);
		if (b < V.h && !stops)
			fin.look = webtask_look(a, b);
		return true;
	}
	if (!fin.on)
		return true;
	if (ev == TOUCH_MOVE) {
		if (fin.what == F_PINCH) {
			if (f == fin.f) {
				fin.x = x;
				fin.y = y;
			} else {
				two.x = x;
				two.y = y;
			}
			return true;
		}
		if (f != fin.f)
			return true;
		const int dx = x - fin.x, dy = y - fin.y;
		if (fin.what == F_DOWN || fin.what == F_DONE) {
			const int ax = abs(x - fin.x0), ay = abs(y - fin.y0);
			if (ax <= SLOP && ay <= SLOP)
				return true;
			const int way = ax > ay ? 1 : 2;
			if (fin.look && V.looked != fin.look) {
				look_again();
				if (V.looked != fin.look && ms - fin.t0 < 90)	// (what is there isn't known yet: it soon is, unless a page is coming in)
					return true;
			}
			fin.what = V.looked == fin.look && fin.look && V.there.moves & way ? F_PART : F_PAGE;
			fin.x = x;
			fin.y = y;
			return true;
		}
		fin.x = x;
		fin.y = y;
		if (fin.what == F_PART) {
			fin.dx -= dx;
			fin.dy -= dy;
		} else {
			moved((float)-dy);
			sx = sx - dx < 0 ? 0 : sx - dx > most_x() ? most_x() : sx - dx;
			for (int i = N(fin.trail) - 1; i > 0; i--)
				fin.trail[i] = fin.trail[i - 1];
			fin.trail[0].y = y;
			fin.trail[0].ms = ms;
			fin.ntrail = fin.ntrail < N(fin.trail) ? fin.ntrail + 1 : fin.ntrail;
			ui_dirty_page();
		}
		return true;
	}
	// up
	if (fin.what == F_PINCH) {
		const float dx = (float)(two.x - fin.x), dy = (float)(two.y - fin.y), d = sqrtf(dx * dx + dy * dy);
		const int step_ = d > two.d0 * 1.25f ? 1 : d < two.d0 * 0.8f ? -1 : 0;
		const int size = WEB.size + step_ < 0 ? 0 : WEB.size + step_ >= WEB_SIZES ? WEB_SIZES - 1 : WEB.size + step_;
		if (size != WEB.size) {
			WEB.size = (uint8_t)size;
			webkeep_cfg_save();
			ui_toast(step_ > 0 ? "Bigger" : "Smaller");
		}
		fin.what = F_DONE;
		if (f == fin.f)
			fin.on = false;
		return true;
	}
	if (f != fin.f)
		return true;
	fin.on = false;
	if (fin.what == F_DOWN && ms - fin.t0 < HOLD_MS) {
		to_page(x, y, &a, &b);
		webtask_tap(a, b);
	} else if (fin.what == F_PAGE) {
		int i = fin.ntrail - 1;
		while (i > 0 && ms - fin.trail[i].ms > 100)
			i--;
		if (i > 0 && fin.trail[0].ms > fin.trail[i].ms && ms - fin.trail[0].ms < 60)
			vy = -(float)(fin.trail[0].y - fin.trail[i].y) / (float)(fin.trail[0].ms - fin.trail[i].ms);
		if (fabsf(vy) < 0.15f)
			still();
	}
	return true;
}

// ---- Typed into the page -----------------------------------------------------------------------------------------------
static void typed(int c)
{
	webtask_key(c == 8 ? WEB_KEY_BACK : c == '\n' ? WEB_KEY_ENTER : (uint32_t)c);
}
static void keyboard(bool on)
{
	if (on)
		ui_keys_up(!strcmp(V.kind, "textarea") ? "Line" : !strcmp(V.kind, "search") ? "Search" : "Enter", typed);
	if (kb)
		hid = 0;
	if (kb != on)
		ui_dirty();
	kb = on;
}
static void see_caret(void)		// what is typed is seen
{
	const int room = foot_y() - page_y(), y = V.caret_y - (int)sy;
	if (y > room - 16 || y < 60)
		sy = (float)(V.caret_y - room / 2);
	sy = sy > (float)(V.h - 40) ? (float)(V.h - 40) : sy;	// (under the keyboard there may be more room than there is page)
	sy = sy < 0 ? 0 : sy;
	const int x = V.caret_x - sx;
	if (x < 20 || x > pw - 20)
		sx = V.caret_x - pw / 2 < 0 ? 0 : V.caret_x - pw / 2 > most_x() ? most_x() : V.caret_x - pw / 2;
	still();
	ui_dirty();
}

// ---- What has come of it ------------------------------------------------------------------------------------------------
static void lists_open(void);
static void file_ask(void);
static void hold_menu(void);
static bool finding;
static char find_what[64];

static void page_came(void)
{
	tab_t *const t = tab();
	step_t *s = step();
	finding = false;
	if (to.what == TO_STEP && to.to < t->n) {	// one it was at before
		t->at = to.to;
		s = step();
		if (strcmp(s->url, V.url)) {
			char *const u = strdup(V.url);
			if (u) {
				free(s->url);
				s->url = u;
			}
		}
		want_y = s->y;
		want_ms = hw_ms();
	} else if (s && !strcmp(s->url, V.url)) {	// the same again
		want_y = to.what == TO_NEW ? 0 : (int)sy;
		want_ms = hw_ms();
	} else {
		step_add(t, V.url, "", to.what == TO_NEW || (s && s->own && same_host(s->url, V.url)));
	}
	const int y = want_y;
	at_top();
	want_y = y > 0 ? y : -1;
	to.what = TO_NONE;
}

static void titled(void)		// what it is called, once it has said so
{
	step_t *const s = step();
	if (!s || !V.title[0] || strcmp(s->url, V.url) || !strcmp(s->title, V.title))
		return;
	char *const t = strdup(V.title);
	if (!t)
		return;
	free(s->title);
	s->title = t;
	if (!WEB.no_past && !V.ours)
		webkeep_add(KEPT_PAST, s->url, V.title);
	tabs_keep();
}

static void look_again(void)		// the engine has said something
{
	v_serial = webtask_serial();
	const bool was = V.typing;
	webtask_view(&V);
	off.is = off.is && V.picked == off.picked && V.pages == off.pages;
	V.typing = V.typing && !off.is;
	if (V.session != v_session && V.state == WT_UP) {	// it was brought in anew, and has no page
		v_session = V.session;
		if (to.what != TO_NEW)
			step_open();
	}
	if (V.pages != v_pages) {
		v_pages = V.pages;
		v_goes = V.goes;
		if (V.state == WT_UP && V.url[0])
			page_came();
	} else if (V.goes != v_goes) {				// to a place on it
		v_goes = V.goes;
		if (!(V.go_y == 0 && want_y > 0)) {
			step_t *const s = step();
			if (s && strcmp(s->url, V.url) && same_page(s->url, V.url)) {
				s->y = (int)sy;
				step_add(tab(), V.url, s->title, s->own);
			}
			sx = V.go_x > most_x() ? most_x() : V.go_x;
			sy = (float)V.go_y;
			sy = sy > most_y() ? most_y() : sy;
			still();
		}
	}
	if (V.carets != v_carets) {
		v_carets = V.carets;
		if (V.typing) {
			// (one that was put away stays so while its field is typed into by itself; tapping a field brings it back)
			if (!kb && !hw_kb_there() && (!was || V.picked != v_picked))
				keyboard(true);
			v_picked = V.picked;
			see_caret();
		} else {
			keyboard(false);
		}
	}
	if (V.lists != v_lists) {
		v_lists = V.lists;
		lists_open();
	}
	if (V.files != v_files) {
		v_files = V.files;
		to.what = TO_NONE;
		file_ask();
	}
	if (to.what != TO_NONE && !V.busy && V.state == WT_UP && !V.going[0] && hw_ms() - to.ms > 60000u)
		to.what = TO_NONE;
	titled();
	if (V.state == WT_FELL)
		keyboard(false);
	ui_dirty();
}

static uint32_t tick_ms;
static void page_tick(scr_t *s)
{
	(void)s;
	const uint32_t t = hw_ms(), dt = t - tick_ms > 100 ? 100 : t - tick_ms;
	tick_ms = t;
	net_use();
	shape_now();
	if (webtask_serial() != v_serial)
		look_again();
	left();
	if (webtask_painted() != v_painted) {
		v_painted = webtask_painted();
		ui_dirty_page();
	}
	if (want_y >= 0) {			// where it was left, as soon as there is so much of it
		if (most_y() >= (float)want_y || !V.busy) {
			sy = (float)want_y > most_y() ? most_y() : (float)want_y;
			want_y = -1;
			ui_dirty_page();
		} else if (t - want_ms > 15000u) {
			want_y = -1;
		}
	}
	if (vy != 0) {				// it goes on by itself, and slows down
		const float was = sy + hid;
		moved(vy * (float)dt);
		vy *= powf(0.9975f, (float)dt);
		if (fabsf(vy) < 0.03f || fabsf(sy + hid - was) < 0.01f)
			still();
		ui_dirty_page();
	}
	if (fin.on && fin.what == F_DOWN && t - fin.t0 >= HOLD_MS && fin.look && V.looked == fin.look) {
		fin.what = F_DONE;
		if (V.there.link[0] || V.there.picture[0]) {
			hw_buzz(25);
			hold_menu();
		}
	}
	if (fin.dx || fin.dy) {
		int a, b;
		to_page(fin.x0, fin.y0, &a, &b);
		webtask_push(a, b, fin.dx, fin.dy);
		fin.dx = fin.dy = 0;
	}
	static bool had;			// LilyGO's keyboard was on: pulled off in the middle of a word, the one on the screen takes over
	if (V.typing && hw_kb_there() == kb && (kb || had))
		keyboard(!kb);
	had = hw_kb_there();
	if (kb)
		ui_keys_tick();
	static uint32_t slow, blink;
	if (V.typing && t / 530u != blink) {
		blink = t / 530u;
		ui_dirty_page();
	}
	if (t - slow > (V.busy || to.what != TO_NONE ? 90u : 1000u)) {	// (the line that says it is coming; and what a file has got to)
		slow = t;
		web_save_t f;
		my_file(&f);
		if (V.busy || to.what != TO_NONE || f.state == SAVE_GOING || webtask_stuck() > 8000u || start_up())
			ui_dirty_page();
	}
	webtask_seen(sx, (int)sy);
}

// ---- What is drawn over the page -----------------------------------------------------------------------------------------
enum { L_ADDR = 1, L_LOCK, L_AGAIN, L_BACK, L_ON, L_MARKS, L_TABS, L_MENU, L_APPS, L_START, L_MARK, L_PAST, L_WIFI, L_STRIP, L_STRIP_NO, L_FELL, L_FELL2,
       L_FIND, L_FIND_UP, L_FIND_DOWN, L_FIND_NO, L_NEXT, L_HIDE };

static void button(int id, int x, int y, int w, int h, int icon, bool on)
{
	if (ui_down(id, 0) && on)
		d_round(x + 4, y + 6, w - 8, h - 12, 18, th.press);
	d_icon(icon, 48, x + (w - 48) / 2, y + (h - 48) / 2, on ? th.fg : d_mix(th.panel, th.dim, 12));
	ui_zone(id, 0, x, y, w, h, on ? 0 : Z_DEAD);
}
static void tabs_button(int x, int y, int w, int h)
{
	char b[8];
	if (ui_down(L_TABS, 0))
		d_round(x + 4, y + 6, w - 8, h - 12, 18, th.press);
	d_frame(x + w / 2 - 19, y + h / 2 - 19, 38, 38, 9, 3, th.fg);
	snprintf(b, sizeof(b), "%d", ntabs);
	d_text_c(&f24, x + w / 2, y + h / 2 - f24.line / 2, b, th.fg);
	ui_zone(L_TABS, 0, x, y, w, h, 0);
}

// How private a page is, and then whose: from x to r, across the middle of a bar. Said is where the name begins
static int whose(int x, int y, int h, int r, const char *url, bool coming)
{
	char b[300], t[300];
	web_safe_t safe;
	const bool https = !strncmp(url, "https:", 6);
	webnet_safe(url, &safe);
	if (!coming && V.ours) {		// (nothing has come from there)
		d_icon(IC_WARN, 32, x, y + (h - 32) / 2, th.dim);
		x += 40;
	} else if (!coming) {
		if (https && safe.how == SAFE_YES) {
			d_icon(IC_LOCK, 32, x, y + (h - 32) / 2, th.dim);
			x += 40;
		} else {
			d_icon(IC_UNLOCKED, 32, x, y + (h - 32) / 2, th.warn);
			x = d_text(&f24, x + 38, y + (h - f24.line) / 2, https ? "Not sure " : "Not private ", th.warn);
		}
	}
	host_text(b, sizeof(b), url);
	const char *p = b;
	while (*p && d_textw(&f28, p) + (p > b ? 24 : 0) > r - x)	// (a long one loses its beginning: whose it is is at its end)
		p++;
	snprintf(t, sizeof(t), "%s%s", p > b ? T_ELL : "", p);
	d_text(&f28, x, y + (h - f28.line) / 2, t, coming ? th.dim : th.fg);
	return x;
}
static void address_bar(void)
{
	const int y = bar_y(), h = BAR;
	const step_t *const s = step();
	char t[60];
	d_clip(0, UI_STATUS, D_W, D_H - UI_STATUS);
	d_fill(0, y, D_W, h, th.panel);
	if (y + h <= UI_STATUS) {		// (all of it is out of the way)
		d_noclip();
		return;
	}
	ui_zone(-1, 0, 0, UI_STATUS, D_W, y + h - UI_STATUS, Z_DEAD);
	int x = 10, r = D_W - 10;
	if (ui_wide()) {			// everything is in the one bar
		x = 62;
		button(L_BACK, x, y, 74, h, IC_BACK, tab()->at > 0);
		button(L_ON, x + 74, y, 74, h, IC_NEXT, tab()->at + 1 < tab()->n);
		x += 156;
		r = D_W - 62;
		button(L_APPS, r - 74, y, 74, h, IC_APPS, true);
		button(L_MENU, r - 148, y, 74, h, IC_MORE, true);
		tabs_button(r - 222, y, 74, h);
		button(L_MARKS, r - 296, y, 74, h, IC_BOOKMARK, true);
		r -= 304;
	}
	if (finding) {
		snprintf(t, sizeof(t), V.of ? "%d of %d" : "None", V.found, V.of);
		button(L_FIND_NO, r - 62, y, 62, h, IC_CLOSE, true);
		button(L_FIND_DOWN, r - 124, y, 62, h, IC_DOWN, V.of > 0);
		button(L_FIND_UP, r - 186, y, 62, h, IC_UP, V.of > 0);
		d_text_r(&f24, r - 192, y + (h - f24.line) / 2, t, V.of ? th.dim : th.warn);
		const int w = r - 192 - d_textw(&f24, t) - x - 12;
		d_round(x, y + 9, w, h - 18, 16, th.card);
		d_text_fit(&f28, x + 14, y + (h - f28.line) / 2, w - 26, find_what, th.fg);
		ui_zone(L_FIND, 0, x, y, w, h, 0);
		d_noclip();
		return;
	}
	const bool busy = V.busy || to.what != TO_NONE;
	const int w = r - x;
	d_round(x, y + 8, w, h - 16, 20, ui_down(L_ADDR, 0) ? th.press : th.card);
	const char *const url = V.going[0] ? V.going : s && V.state == WT_UP && V.url[0] ? V.url : s ? s->url : "";
	int tx = x + 18;
	if (url[0]) {
		tx = whose(tx, y, h, r - 74, url, V.going[0] != 0);
		if (!V.going[0])
			ui_zone(L_LOCK, 0, x, y, tx - x, h, 0);
	} else {
		d_icon(IC_SEARCH, 32, tx, y + (h - 32) / 2, th.dim);
		d_text_fit(&f28, tx + 44, y + (h - f28.line) / 2, w - 80, busy ? "Opening" : "An address, or what to look for", th.dim);
	}
	ui_zone(L_ADDR, 0, tx, y, r - tx - (url[0] || busy ? 70 : 0), h, 0);
	if (url[0] || busy) {
		d_icon(busy ? IC_CLOSE : IC_REFRESH, 32, r - 51, y + (h - 32) / 2, ui_down(L_AGAIN, 0) ? th.acc : th.fg);
		ui_zone(L_AGAIN, 0, r - 70, y, 70, h, 0);
	}
	if (busy) {				// on its way: a mark that goes along under it
		const int k = (int)(hw_ms() / 5u % (unsigned)(D_W + 240)) - 240;
		d_fill(0, y + h - 5, D_W, 5, d_mix(th.panel, th.acc, 8));
		d_fill(k, y + h - 5, 240, 5, th.acc);
	} else {
		d_fill(0, y + h - 2, D_W, 2, th.line);
	}
	d_noclip();
}

static void tool_bar(void)
{
	const int y = foot_y(), h = TOOL, w = D_W / 6;
	if (!h || kb)
		return;
	d_fill(0, y, D_W, D_H - y, th.panel);
	d_fill(0, y, D_W, 2, th.line);
	ui_zone(-1, 0, 0, y, D_W, h, Z_DEAD);
	button(L_BACK, 0, y, w, h - 8, IC_BACK, tab()->at > 0);
	button(L_ON, w, y, w, h - 8, IC_NEXT, tab()->at + 1 < tab()->n);
	button(L_MARKS, 2 * w, y, w, h - 8, IC_BOOKMARK, true);
	tabs_button(3 * w, y, w, h - 8);
	button(L_MENU, 4 * w, y, w, h - 8, IC_MORE, true);
	button(L_APPS, 5 * w, y, w, h - 8, IC_APPS, true);
}

// ---- Said in a strip at the page's foot --------------------------------------------------------------------------------------
enum { SAY_NOTHING, SAY_STUCK, SAY_FILE, SAY_BAD, SAY_NET, SAY_POPUPS, SAY_CUT, SAY_LINK };
static uint8_t put_by;			// what was put away is not said again of the same page
static uint32_t put_by_page;
static int strip_say(char *b, size_t n, const char **what)
{
	web_save_t f;
	net_view_t w;
	*what = NULL;
	if (put_by_page != V.pages)
		put_by = 0;
	my_file(&f);
	if (V.state != WT_UP)
		return SAY_NOTHING;
	if (webtask_stuck() > 10000u) {
		snprintf(b, n, "The browser has been at this page for %lu seconds", (unsigned long)(webtask_stuck() / 1000u));
		*what = "Stop it";
		return SAY_STUCK;
	}
	if (f.state != SAVE_NONE) {
		char name[60];
		snprintf(name, sizeof(name), "%.40s", f.name);
		if (f.state == SAVE_GOING && f.all)
			snprintf(b, n, "%s: %lu%% of %.1f MB", name, (unsigned long)((uint64_t)f.have * 100u / f.all), (double)f.all / 1e6);
		else if (f.state == SAVE_GOING)
			snprintf(b, n, "%s: %.1f MB so far", name, (double)f.have / 1e6);
		else if (f.state == SAVE_DONE)
			snprintf(b, n, "Saved in the inbox, on the %s: %s", v_card ? "card" : "P4 itself", name);
		else
			snprintf(b, n, "%s: %s", name, f.why);
		*what = f.state == SAVE_GOING ? "Stop" : NULL;
		return SAY_FILE;
	}
	if (!V.busy && !(put_by & 1u << SAY_BAD) && V.url[0]) {
		char why[200];
		if (webnet_bad(V.url, why, sizeof(why))) {
			snprintf(b, n, "It was turned down, to be safe");
			*what = "Open it";
			return SAY_BAD;
		}
	}
	net_view(&w);
	if (!net_up() && !start_up() && !(put_by & 1u << SAY_NET)) {
		snprintf(b, n, "%s", w.mode == NET_HOTSPOT ? "The P4 is a hotspot now, so it isn't on the internet" : w.mode == NET_OFF ? "The Wi-Fi is off" :
			 w.state == NS_JOINING || w.state == NS_LOOKING || w.state == NS_STARTING ? "Joining a Wi-Fi network" : "Not on a Wi-Fi network");
		*what = "Wi-Fi";
		return SAY_NET;
	}
	if (V.popups > 0 && !(put_by & 1u << SAY_POPUPS)) {
		snprintf(b, n, "%d pop-up%s blocked", V.popups, V.popups == 1 ? "" : "s");
		*what = "Show";
		return SAY_POPUPS;
	}
	if (V.cut && !(put_by & 1u << SAY_CUT) && !V.busy) {
		snprintf(b, n, "This page stops short: there is no memory for the rest of it");
		return SAY_CUT;
	}
	return SAY_NOTHING;
}
static int strip_draw(void)		// how high it is
{
	char b[160];
	const char *what;
	const int k = kb ? SAY_NOTHING : strip_say(b, sizeof(b), &what);
	if (k == SAY_NOTHING)
		return 0;
	const int x = ui_wide() ? 80 : 12, w = D_W - 2 * x, bw = what ? d_textw(&f28, what) + 44 : 0, tw = w - 28 - bw - 60;
	const int lines = d_wrap(&f24, 0, 0, tw, b, 0, 2, false, false) / f24.line, h = lines > 1 ? 80 : 64, y = foot_y() - h - (ui_wide() || hid > 40 ? 26 : 10);
	d_round(x, y, w, h, 20, th_night ? th.card : th.fg);
	if (th_night)
		d_frame(x, y, w, h, 20, 2, th.line);
	const uint16_t c = th_night ? th.fg : th.bg;
	d_wrap(&f24, x + 20, y + (h - lines * f24.line) / 2, tw, b, c, 2, false, true);
	ui_zone(-1, 0, x, y, w, h, Z_DEAD);
	if (what) {
		const int bx = x + w - 52 - bw;
		d_text_c(&f28, bx + bw / 2, y + (h - f28.line) / 2, what, th_night ? th.fg : d_mix(th.acc, th.bg, ui_down(L_STRIP, 0) ? 4 : 14));
		ui_zone(L_STRIP, k, bx, y, bw, h, 0);
	}
	d_icon(IC_CLOSE, 32, x + w - 46, y + (h - 32) / 2, c);
	ui_zone(L_STRIP_NO, k, x + w - 58, y, 58, h, 0);
	return h;
}

static void turned_down_yes(void *ctx)
{
	(void)ctx;
	webnet_excuse(V.url);
	put_by = 0;
	webtask_open(V.url, true);
	coming(TO_STEP, tab()->at);
}
static void strip_tap(int k)
{
	char b[420], why[300];
	switch (k) {
	case SAY_STUCK: webtask_break(); break;
	case SAY_FILE: webnet_save_stop(); break;
	case SAY_NET: scr_wifi_open(); break;
	case SAY_BAD:
		if (webnet_bad(V.url, why, sizeof(why))) {
			snprintf(b, sizeof(b), "%s Open it all the same? Only do that with a device of your own, or a place you know: it may be somebody else who answers, and "
				 "who reads what you type.", why);
			ui_confirm(b, "Open it this once", true, turned_down_yes, NULL);
		}
		break;
	case SAY_POPUPS:
		popups_let = true;
		popups_page = V.pages;
		break;
	default: break;
	}
}

// ---- The start, a page of the P4's own -------------------------------------------------------------------------------------
// The letter that a site goes by: of its own name, not of what stands before it (en.wikipedia.org) or after it (co.nz)
static int letter_of(const char *host)
{
	static const char *const kinds[] = { "co", "com", "org", "net", "govt", "gov", "ac", "edu", "school", "gen", "geek", "iwi", "maori", "kiwi", "mil", "health", "cri" };
	const char *at = strrchr(host, '.');
	if (!at || strspn(at + 1, "0123456789") == strlen(at + 1))
		return (unsigned char)host[0];
	const char *from = at;
	while (from > host && from[-1] != '.')
		from--;
	for (int i = 0; from > host && i < N(kinds); i++)
		if ((size_t)(at - from) == strlen(kinds[i]) && !strncmp(from, kinds[i], (size_t)(at - from))) {
			for (from--; from > host && from[-1] != '.';)
				from--;
			break;
		}
	return (unsigned char)from[0];
}
static void start_draw(void)
{
	char b[160], h[100];
	const int y0 = page_y() + 14, x0 = ui_wide() ? 80 : UI_SIDE, w = D_W - 2 * x0, cols = ui_wide() ? 4 : 2, gap = 14;
	const int tw = (w - (cols - 1) * gap) / cols, th_ = 112, rows = ui_wide() ? 2 : 5, many = cols * rows;
	int y = y0, n = webkeep_n(KEPT_MARKS);
	net_view_t v;
	net_view(&v);
	if (!net_up()) {
		const bool coming = v.state == NS_JOINING || v.state == NS_LOOKING || v.state == NS_STARTING;
		d_round(x0, y, w, 78, 20, ui_down(L_WIFI, 0) ? th.press : th.card);
		d_icon(IC_WIFI, 48, x0 + 16, y + 15, coming ? th.dim : th.warn);
		net_line(b, sizeof(b));
		d_text_fit(&f28, x0 + 80, y + 10, w - 130, coming ? "Joining a Wi-Fi network" : "Not on a Wi-Fi network", th.fg);
		d_text_fit(&f24, x0 + 80, y + 43, w - 130, b, th.dim);
		d_icon(IC_NEXT, 32, x0 + w - 42, y + 23, th.dim);
		ui_zone(L_WIFI, 0, x0, y, w, 78, 0);
		y += 78 + gap;
	}
	if (!n) {
		d_wrap(&f28, x0, y + 30, w, "Touch the bar at the top and type an address, or what you are looking for. Pages you bookmark are shown here.", th.dim, 4, true, true);
		return;
	}
	for (int i = 0; i < n && i < many && y + (i / cols + 1) * (th_ + gap) < foot_y(); i++) {
		const web_kept_t *const k = webkeep_at(KEPT_MARKS, i);
		const int x = x0 + i % cols * (tw + gap), ty = y + i / cols * (th_ + gap);
		d_round(x, ty, tw, th_, 20, ui_down(L_MARK, i) ? th.press : th.card);
		host_text(h, sizeof(h), k->url);
		// its first letter, on a disc of a color of its own
		uint32_t c = 7;
		for (const char *p = h; *p; p++)
			c = c * 31 + (unsigned char)*p;
		static const uint16_t disc[6] = { RGB(38, 98, 174), RGB(28, 124, 92), RGB(158, 74, 38), RGB(118, 62, 148), RGB(160, 44, 84), RGB(84, 92, 104) };
		d_disc((float)x + 36, (float)ty + 36, 22, th_night ? th.acc : disc[c % 6]);
		snprintf(b, sizeof(b), "%c", toupper(letter_of(h)));
		d_text_c(&f28, x + 36, ty + 36 - f28.line / 2, b, th_night ? th.accfg : 0xFFFF);
		d_text_fit(&f24, x + 68, ty + 22, tw - 80, h, th.dim);
		shown_name(b, sizeof(b), k->title[0] ? k->title : h);
		d_text_fit(&f28, x + 16, ty + 68, tw - 30, b, th.fg);
		ui_zone(L_MARK, i, x, ty, tw, th_, Z_HOLD);
	}
}

static void fell_draw(void)
{
	const int y = page_y() + (ui_wide() ? 40 : 160), x = ui_wide() ? 200 : 40, w = D_W - 2 * x;
	d_icon(IC_WARN, 64, D_W / 2 - 32, y, th.warn);
	const int h = d_wrap(&f28, x, y + 84, w, V.why, th.fg, 4, true, true);
	const int by = y + 84 + h + 30, bw = ui_wide() ? 330 : w, bx = ui_wide() ? D_W / 2 - bw - 8 : x;
	ui_button(L_FELL, 0, bx, by, bw, 76, IC_REFRESH, "Open it again", B_MAIN, false);
	ui_button(L_FELL2, 0, ui_wide() ? D_W / 2 + 8 : x, ui_wide() ? by : by + 92, bw, 76, IC_NONE, "To the start", B_PLAIN, false);
}

static void page_draw(scr_t *s)
{
	(void)s;
	places();
	const int y = page_y(), foot = foot_y();
	scr_web.low = D_H - foot;
	d_clip(0, UI_STATUS, D_W, D_H - UI_STATUS);
	if (V.state == WT_FELL || start_up()) {
		d_fill(0, y, D_W, foot - y, th.bg);
		d_clip(0, UI_STATUS, D_W, foot - UI_STATUS);
		if (V.state == WT_FELL)
			fell_draw();
		else
			start_draw();
		d_clip(0, UI_STATUS, D_W, D_H - UI_STATUS);
	} else {
		uint16_t paper = PAPER;
		if (th_night)
			d_redden_dots(&paper, 1, dark() ? RED_DARK : RED_PAPER);
		webtask_seen(sx, (int)sy);
		(void)webtask_show(px, y, pw, foot - y, paper);
		if (px) {
			d_fill(0, y, px, foot - y, th.bg);
			d_fill(D_W - px, y, px, foot - y, th.bg);
		}
		if (V.typing && V.state == WT_UP && hw_ms() / 530u % 2u == 0) {	// where what is typed goes
			d_clip(px, y, pw, foot - y);
			d_fill(px + V.caret_x - sx - 1, y + V.caret_y - V.caret_h - (int)sy, 3, V.caret_h, th_night ? th.fg : th.acc);
			d_clip(0, UI_STATUS, D_W, D_H - UI_STATUS);
		}
		if (V.state != WT_UP)
			d_text_c(&f28, D_W / 2, y + (foot - y) / 2, "Opening the browser", dark() || th_night ? th.fg : RGB(90, 90, 90));
		// how far down it is
		const float all = (float)V.h, seen = (float)(foot - y);
		if (all > seen * 1.5f && (vy != 0 || (fin.on && fin.what == F_PAGE))) {
			const float len = seen * seen / all < 40 ? 40 : seen * seen / all;
			d_round(px + pw - 9, y + 4 + (int)((seen - len - 8) * sy / (all - seen > 1 ? all - seen : 1)), 6, (int)len, 3, RGB(128, 128, 128));
		}
	}
	(void)strip_draw();
	tool_bar();
	address_bar();
	if (kb) {
		const int ky = foot;		// a strip over the keys: to the next field, and away with them
		if (ui_keys_top() < D_H) {
			d_fill(0, ky, D_W, 60, th.panel);
			d_fill(0, ky, D_W, 2, th.line);
			ui_zone(-1, 0, 0, ky, D_W, 60, Z_DEAD);
			d_text(&f28, px + 24, ky + (60 - f28.line) / 2, "Next field", ui_down(L_NEXT, 0) ? th.acc : th.fg);
			ui_zone(L_NEXT, 0, px, ky, 220, 60, 0);
			if (ui_wide() && V.url[0])	// (there is no room for the bar that says so, and what is typed goes there)
				(void)whose(px + 330, ky, 60, D_W - px - 140, V.url, false);
			d_icon(IC_KEYSHIDE, 48, D_W - px - 76, ky + 6, ui_down(L_HIDE, 0) ? th.acc : th.fg);
			ui_zone(L_HIDE, 0, D_W - px - 130, ky, 130, 60, 0);
			ui_keys_draw();
		}
	}
	d_noclip();
}

// ---- What the buttons do ---------------------------------------------------------------------------------------------------
static void marks_open(void);
static void tabs_open(void);
static void set_open(void);

static void go_typed(const char *t, void *ctx)
{
	char url[1200];
	(void)ctx;
	if (!t[strspn(t, " ")])
		return;
	address_of(t, url, sizeof(url));
	go(url);
}
static void address_edit(const char *with)
{
	char hint[200];
	snprintf(hint, sizeof(hint), "An address like nzart.org.nz, or words to look for with %s.", search[WEB.search].name);
	ui_edit_text("Go to", hint, with, 600, ED_PLAIN, "Go", go_typed, NULL);
}

static void site_cb(int sel, void *ctx)
{
	(void)ctx;
	if (sel == 0)
		address_edit(V.url);
	else if (sel == 1) {
		webtask_cookies(1);
		ui_toast("This site's cookies are forgotten");
	}
}
static void site_menu(void)
{
	char note[600], host[200], day[40] = "";
	web_safe_t s;
	host_text(host, sizeof(host), V.url);
	webnet_safe(V.url, &s);
	if (s.until) {
		int yy, m, d;
		static const char *const mon[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
		trk_ymd((uint32_t)((s.until - 946684800) / 86400), &yy, &m, &d);
		snprintf(day, sizeof(day), " until %d %s %d", d, mon[(m - 1) % 12], yy);
	}
	if (V.ours)
		snprintf(note, sizeof(note), "This page is the browser's own: it says why the site's can't be shown.");
	else if (s.how == SAFE_YES)
		snprintf(note, sizeof(note), "Private: nobody in between can read or change what goes to and fro. %.60s vouches%s that this is %.80s.", s.by, day, host);
	else if (s.how == SAFE_EXCUSED)
		snprintf(note, sizeof(note), "Nobody in between can read it, but there is no telling who %.80s is: you said to open it all the same.", host);
	else
		snprintf(note, sizeof(note), "Not private: others on this Wi-Fi network, or anywhere in between, can read what goes to and fro, and change it. Don't type a password here.");
	static const mitem_t it[2] = { { IC_EDIT, "Its whole address", "See it, or change it", 0 }, { IC_TRASH, "Forget its cookies", "You are signed out there", 0 } };
	ui_menu(host, note, it, 2, site_cb, NULL);
}

static void size_cb(int sel, void *ctx)
{
	(void)ctx;
	WEB.size = (uint8_t)sel;
	webkeep_cfg_save();
}
static void size_menu(void)
{
	static const char *const name[WEB_SIZES] = { "Smallest", "Smaller", "As on a phone", "Bigger", "Bigger still", "Biggest" };
	mitem_t it[WEB_SIZES];
	for (int i = 0; i < WEB_SIZES; i++)
		it[i] = (mitem_t){ .icon = IC_TEXTSIZE, .label = name[i], .flags = i == WEB.size ? MI_ON : 0 };
	ui_menu("Page size", "Two fingers apart or together on a page do the same.", it, WEB_SIZES, size_cb, NULL);
}

static void find_typed(const char *t, void *ctx)
{
	(void)ctx;
	if (!t[0])
		return;
	snprintf(find_what, sizeof(find_what), "%s", t);
	finding = true;
	hid = 0;
	webtask_find(find_what, 0);
}
static void find_open(void) { ui_edit_text("Find on this page", NULL, find_what, (int)sizeof(find_what) - 1, ED_PLAIN, "Find", find_typed, NULL); }

enum { M_NEW, M_MARK, M_FIND, M_SIZE, M_SITE, M_SAVE, M_SET };
static void menu_cb(int sel, void *ctx)
{
	(void)ctx;
	const step_t *const s = step();
	switch (sel) {
	case M_NEW: tab_new(); break;
	case M_MARK:
		if (s) {
			const int i = webkeep_find(KEPT_MARKS, s->url);
			if (i >= 0)
				webkeep_drop(KEPT_MARKS, i);
			else
				webkeep_add(KEPT_MARKS, s->url, s->title);
			ui_toast(i >= 0 ? "The bookmark is gone" : webkeep_find(KEPT_MARKS, s->url) >= 0 ? "Bookmarked" : "There is no room for more bookmarks");
		}
		break;
	case M_FIND: find_open(); break;
	case M_SIZE: size_menu(); break;
	case M_SITE: site_menu(); break;
	case M_SAVE: marks_open(); break;
	case M_SET: set_open(); break;
	default: break;
	}
}
static void menu_open(void)
{
	const step_t *const s = step();
	const bool page = s && V.state == WT_UP;
	const bool marked = s && webkeep_find(KEPT_MARKS, s->url) >= 0;
	const mitem_t it[] = {
		{ IC_ADD, "New tab", NULL, 0 },
		{ IC_BOOKMARK, marked ? "Take the bookmark away" : "Bookmark this page", NULL, s ? 0 : MI_OFF },
		{ IC_SEARCH, "Find on this page", NULL, page ? 0 : MI_OFF },
		{ IC_TEXTSIZE, "How big pages are", NULL, 0 },
		{ IC_LOCK, "About this site", "How private it is, its address, its cookies", page ? 0 : MI_OFF },
		{ IC_HISTORY, "Bookmarks and history", NULL, 0 },
		{ IC_SETTINGS, "Settings", "Pop-ups, advertisements, what is kept", MI_LINE },
	};
	ui_menu(NULL, NULL, it, N(it), menu_cb, NULL);
}

// ---- Held: a link, or a picture ----
static char held_link[1024], held_pic[1024];
static uint8_t held_do[6];
enum { H_TAB, H_OPEN, H_MARK, H_SAVE, H_PIC, H_PIC_SAVE };
static void save_as(const char *url, const char *name);
static void hold_cb(int sel, void *ctx)
{
	(void)ctx;
	switch (held_do[sel]) {
	case H_TAB:
		if (ntabs < TABS) {
			left();
			memmove(&tabs[now + 2], &tabs[now + 1], (size_t)(TABS - 2 - now) * sizeof(tab_t));
			memset(&tabs[now + 1], 0, sizeof(tab_t));
			ntabs++;
			step_add(&tabs[now + 1], held_link, "", step() && step()->own && same_host(step()->url, held_link));
			ui_toast("Opened in a new tab");
		}
		break;
	case H_OPEN: go(held_link); break;
	case H_MARK:
		webkeep_add(KEPT_MARKS, held_link, "");
		ui_toast("Bookmarked");
		break;
	case H_SAVE: save_as(held_link, ""); break;
	case H_PIC: go(held_pic); break;
	case H_PIC_SAVE: save_as(held_pic, ""); break;
	default: break;
	}
}
static void hold_menu(void)
{
	mitem_t it[6];
	int n = 0;
	char note[220];
	snprintf(held_link, sizeof(held_link), "%s", V.there.link);
	snprintf(held_pic, sizeof(held_pic), "%s", V.there.picture);
	const bool web = !strncmp(held_link, "http", 4), pic = !strncmp(held_pic, "http", 4);
	if (web) {
		held_do[n] = H_TAB;
		it[n++] = (mitem_t){ IC_NEWTAB, "Open in a new tab", NULL, ntabs < TABS ? 0 : MI_OFF };
		held_do[n] = H_MARK;
		it[n++] = (mitem_t){ IC_BOOKMARK, "Bookmark it", NULL, 0 };
		held_do[n] = H_SAVE;
		it[n++] = (mitem_t){ IC_DOWNLOAD, "Download it", NULL, 0 };
	}
	if (pic) {
		held_do[n] = H_PIC;
		it[n++] = (mitem_t){ IC_PHOTO, "Open the picture", NULL, web ? MI_LINE : 0 };
		held_do[n] = H_PIC_SAVE;
		it[n++] = (mitem_t){ IC_DOWNLOAD, "Save the picture", NULL, 0 };
	}
	if (!n)
		return;
	snprintf(note, sizeof(note), "%.200s", web ? held_link : held_pic);
	ui_menu(NULL, note, it, n, hold_cb, NULL);
}

// ---- Files --------------------------------------------------------------------------------------------------------------------
static char file_url[1100], file_name[INBOX_NAME + 1];
static bool lent_out(void)
{
	if (webtask_lent())
		ui_toast("The DM-32's app is fetching something: once that is done");
	return webtask_lent();
}
static void save_yes(void *ctx)
{
	(void)ctx;
	if (lent_out())
		return;
	const bool card = hw_sd_ok();
	const char *const root = card ? hw_sd_root() : hw_flash_root();
	char path[240];
	struct stat st;
	if (!root) {
		ui_toast("There is nowhere to keep it");
		return;
	}
	snprintf(path, sizeof(path), "%s/inbox", root);
	(void)mkdir(path, 0777);
	for (int i = 0; i < 1000; i++) {	// (one that is there isn't written over)
		if (i)
			snprintf(path, sizeof(path), "%s/inbox/%d-%s", root, i, file_name);
		else
			snprintf(path, sizeof(path), "%s/inbox/%s", root, file_name);
		if (stat(path, &st) != 0)
			break;
	}
	char *const head = webtask_head(file_url);
	v_card = card;
	webnet_save_stop();
	if (!webnet_save(file_url, head, path, file_name))
		ui_toast("It can't be fetched");
	free(head);
}
static void save_as(const char *url, const char *name)
{
	char last[200], b[300];
	snprintf(file_url, sizeof(file_url), "%s", url);
	if (!name[0]) {				// what the end of its address says
		size_t n;
		const char *const h = host_at(url, &n), *p = h + n;
		const size_t k = strcspn(p, "?#");
		const char *e = p + k, *a = e;
		while (a > p && a[-1] != '/')
			a--;
		snprintf(last, sizeof(last), "%.*s", (int)(e - a), a);
		if (!last[0])
			snprintf(last, sizeof(last), "%.*s.html", (int)(n > 40 ? 40 : n), h);
		name = last;
	}
	(void)inbox_safe_name(name, file_name);
	web_save_t f;
	my_file(&f);
	if (f.state == SAVE_GOING) {
		ui_toast("One file is being fetched already");
		return;
	}
	if (lent_out())
		return;
	if (V.file_n > 0 && !strncmp(V.file, url, strlen(url)))
		snprintf(b, sizeof(b), "Save %s, %.1f MB? It goes in the inbox folder on the %s.", file_name, (double)V.file_n / 1e6 < 0.1 ? 0.1 : (double)V.file_n / 1e6, hw_sd_ok() ? "card" : "P4 itself, which holds little");
	else
		snprintf(b, sizeof(b), "Save %s? It goes in the inbox folder on the %s.", file_name, hw_sd_ok() ? "card" : "P4 itself, which holds little");
	ui_confirm(b, "Save it", false, save_yes, NULL);
}
static void file_ask(void)		// what was gone to isn't a page
{
	char t[sizeof(V.file)];
	snprintf(t, sizeof(t), "%s", V.file);
	char *name = strchr(t, '\n');
	if (name)
		*name++ = 0;
	else
		name = t + strlen(t);
	name[strcspn(name, "\n")] = 0;
	if (V.file_n >= 0) {
		save_as(t, name);
		return;
	}
	// an address of another kind
	double lat, lon;
	if (sscanf(t, "geo:%lf,%lf", &lat, &lon) == 2 && fabs(lat) <= 90 && fabs(lon) <= 180) {
		scr_map_spot((int32_t)(lat * 1e7), (int32_t)(lon * 1e7), "From a page");
		return;
	}
	const char *const at = strchr(t, ':') ? strchr(t, ':') + 1 : t;
	char b[300];
	snprintf(b, sizeof(b), "%.250s", at);
	b[strcspn(b, "?")] = 0;
	ui_tell(!strncmp(t, "mailto:", 7) ? "An e-mail address" : !strncmp(t, "tel:", 4) ? "A telephone number" : "This isn't for a browser", strncmp(t, "mailto:", 7) && strncmp(t, "tel:", 4) ? t : b);
}

// ---- A list a page has to choose from -------------------------------------------------------------------------------------
static char *choice, **choices;
static int nchoices;
static scr_t scr_choice;
static void choice_draw(scr_t *s)
{
	(void)s;
	char b[200];
	ui_card();
	for (int i = 0; i < nchoices; i++) {
		shown_name(b, sizeof(b), choices[i] + 1);
		ui_row(1, i, &(row_t){ .icon = IC_NONE, .label = b[0] ? b : " ", .flags = choices[i][0] == '*' ? R_CHECK : 0 });
	}
	ui_card_end();
}
static void choice_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == UI_ACT1) {
		ui_pop();
		return;
	}
	if (id != 1 || arg >= nchoices)
		return;
	webtask_choose(arg);
	if (V.many)
		choices[arg][0] = choices[arg][0] == '*' ? ' ' : '*';
	else
		ui_pop();
	ui_dirty();
}
static void choice_close(scr_t *s)
{
	(void)s;
	free(choice);
	free(choices);
	choice = NULL;
	choices = NULL;
	nchoices = 0;
}
static void lists_open(void)
{
	char *const t = webtask_list();
	int n = 1;
	if (!t || !t[0]) {
		free(t);
		return;
	}
	if (ui_top() == &scr_choice)		// (the same one, said again: more than one can be chosen)
		ui_pop();
	for (const char *p = t; *p; p++)
		n += *p == '\n';
	choices = malloc((size_t)n * sizeof(char *));
	if (!choices) {
		free(t);
		return;
	}
	choice = t;
	nchoices = 0;
	for (char *p = t; p && nchoices < n; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
		choices[nchoices++] = p;
	for (char *p = t; *p; p++)
		if (*p == '\n')
			*p = 0;
	keyboard(false);
	scr_choice = (scr_t){ .title = V.many ? "Choose any" : "Choose one", .draw = choice_draw, .tap = choice_tap, .close = choice_close,
			      .act = { 0, V.many ? IC_CHECK : IC_NONE }, .flags = SCR_NOTABS };
	if (!V.many)
		scr_choice.act[1] = 0;
	ui_push(&scr_choice);
}

// ---- Bookmarks, and the pages looked at --------------------------------------------------------------------------------------
enum { K_MARK = 1, K_PAST, K_CLEAR };
static int kept_at, kept_which;
static void kept_name(const char *t, void *ctx)
{
	(void)ctx;
	webkeep_name(kept_which, kept_at, t);
}
static void kept_cb(int sel, void *ctx)
{
	(void)ctx;
	const web_kept_t *const k = webkeep_at(kept_which, kept_at);
	if (!k)
		return;
	if (sel == 0) {
		char b[130];
		ui_edit_text("Its name", k->url, shown_name(b, sizeof(b), k->title), 100, ED_TEXT, "Keep", kept_name, NULL);
	} else {
		webkeep_drop(kept_which, kept_at);
	}
	ui_dirty();
}
static void marks_draw(scr_t *s)
{
	(void)s;
	char b[130], h[100];
	const int m = webkeep_n(KEPT_MARKS), n = webkeep_n(KEPT_PAST);
	ui_head("Bookmarks");
	if (!m)
		ui_note("None yet. The menu of a page puts one here.");
	for (int which = KEPT_MARKS; which <= KEPT_PAST; which++) {
		const int all = which == KEPT_MARKS ? m : n;
		if (which == KEPT_PAST) {
			ui_head("History");
			if (!all)
				ui_note(WEB.no_past ? "Nothing: the settings say that no history is kept." : "Nothing yet.");
		}
		if (!all)
			continue;
		ui_card();
		for (int i = 0; i < all; i++) {
			const web_kept_t *const k = webkeep_at(which, i);
			host_text(h, sizeof(h), k->url);
			shown_name(b, sizeof(b), k->title[0] ? k->title : h);
			ui_row(which == KEPT_MARKS ? K_MARK : K_PAST, i, &(row_t){ .icon = which == KEPT_MARKS ? IC_BOOKMARK : IC_HISTORY, .label = b, .sub = h, .flags = R_HOLD });
		}
		ui_card_end();
	}
	if (n) {
		ui_space(8);
		ui_card();
		ui_row(K_CLEAR, 0, &(row_t){ .icon = IC_TRASH, .label = "Clear the history", .flags = R_WARN });
		ui_card_end();
	}
	ui_note("Hold one to change its name, or to take it away.");
}
static void clear_yes(void *ctx)
{
	(void)ctx;
	webkeep_clear(KEPT_PAST);
	ui_dirty();
}
static void marks_tap(scr_t *s, int id, int arg)
{
	if (id == K_CLEAR) {
		ui_confirm("Forget the whole history? The bookmarks stay.", "Forget it", true, clear_yes, NULL);
		return;
	}
	const web_kept_t *const k = webkeep_at(id == K_MARK ? KEPT_MARKS : KEPT_PAST, arg);
	if (!k)
		return;
	char u[1100];
	snprintf(u, sizeof(u), "%s", k->url);
	ui_pop_to(&scr_web);
	(void)s;
	go(u);
}
static void marks_hold(scr_t *s, int id, int arg)
{
	(void)s;
	kept_which = id == K_MARK ? KEPT_MARKS : KEPT_PAST;
	kept_at = arg;
	const web_kept_t *const k = webkeep_at(kept_which, arg);
	if (!k)
		return;
	const mitem_t it[2] = { { IC_EDIT, "Change its name", NULL, id == K_MARK ? 0 : MI_OFF }, { IC_TRASH, "Take it away", NULL, MI_WARN } };
	char note[220];
	snprintf(note, sizeof(note), "%.200s", k->url);
	ui_menu(NULL, note, it, 2, kept_cb, NULL);
}
static scr_t scr_marks = { .title = "Bookmarks", .draw = marks_draw, .tap = marks_tap, .hold = marks_hold, .flags = SCR_NOTABS };
static void marks_open(void) { ui_push(&scr_marks); }

// ---- The tabs ----------------------------------------------------------------------------------------------------------------
enum { T_TAB = 1, T_CLOSE };
static void tabs_draw(scr_t *s)
{
	(void)s;
	char b[130], h[100];
	for (int i = 0; i < ntabs; i++) {
		const tab_t *const t = &tabs[i];
		const step_t *const p = t->n ? &t->s[t->at] : NULL;
		const int y = ui_y(), hh = 104;
		ui_cut(y);
		if (ui_visible(y, hh)) {
			d_round(UI_SIDE, y, UI_W, hh, 20, ui_down(T_TAB, i) ? th.press : th.card);
			if (i == now)
				d_frame(UI_SIDE, y, UI_W, hh, 20, 3, th_night ? th.fg : th.acc);
			h[0] = 0;
			if (p)
				host_text(h, sizeof(h), p->url);
			d_text_fit(&f28, UI_SIDE + 22, y + 18, UI_W - 110, p ? shown_name(b, sizeof(b), p->title[0] ? p->title : h) : "Empty", th.fg);
			d_text_fit(&f24, UI_SIDE + 22, y + 58, UI_W - 110, p ? h : "At the start", th.dim);
			d_icon(IC_CLOSE, 48, UI_SIDE + UI_W - 70, y + (hh - 48) / 2, ui_down(T_CLOSE, i) ? th.acc : th.dim);
			ui_zone(T_TAB, i, UI_SIDE, y, UI_W - 88, hh, 0);
			ui_zone(T_CLOSE, i, UI_SIDE + UI_W - 88, y, 88, hh, 0);
		}
		ui_space(hh + 12);
	}
	ui_note("One page is in memory at a time: another tab's is fetched again when you go there, and is where you left it.");
}
static void tabs_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == UI_ACT1) {
		ui_pop_to(&scr_web);
		tab_new();
	} else if (id == T_TAB && arg < ntabs) {
		ui_pop_to(&scr_web);
		if (arg != now)
			tab_to(arg);
	} else if (id == T_CLOSE && arg < ntabs) {
		tab_close(arg);
		tabs_keep();
		ui_dirty();
	}
}
static scr_t scr_tabs = { .title = "Tabs", .draw = tabs_draw, .tap = tabs_tap, .act = { 0, IC_ADD }, .flags = SCR_NOTABS };
static void tabs_open(void) { left(); ui_push(&scr_tabs); }

// ---- Settings ------------------------------------------------------------------------------------------------------------------
enum { S_POPUPS = 1, S_ADS, S_PICTURES, S_LIGHT, S_SIZE, S_SEARCH, S_PAST, S_STAY, S_FORGET };
static const char *const light_name[WEB_LIGHT_N] = { "As the screen", "Never", "Always" };
static void set_draw(scr_t *s)
{
	(void)s;
	static const char *const size[WEB_SIZES] = { "Smallest", "Smaller", "As on a phone", "Bigger", "Bigger still", "Biggest" };
	ui_card();
	ui_row(S_POPUPS, 0, &(row_t){ .icon = IC_BLOCKED, .label = "Block pop-ups", .sub = "Boxes that cover the page",
				      .flags = R_SWITCH | (WEB.no_popups ? R_ON : 0) });
	ui_row(S_ADS, 0, &(row_t){ .icon = IC_BLOCKED, .label = "Block advertisements", .sub = "And those who track you",
				   .flags = R_SWITCH | (WEB.no_ads ? R_ON : 0) });
	ui_row(S_PICTURES, 0, &(row_t){ .icon = IC_PHOTO, .label = "Show pictures", .flags = R_SWITCH | (WEB.no_pictures ? 0 : R_ON) });
	ui_card_end();
	ui_note("A strip at the foot of the page says that a pop-up was blocked, and shows it if you want it. Without advertisements pages come sooner too.");
	ui_card();
	ui_row(S_LIGHT, 0, &(row_t){ .icon = IC_MOON, .label = "Dark pages", .value = light_name[WEB.light], .flags = R_NEXT });
	ui_row(S_SIZE, 0, &(row_t){ .icon = IC_TEXTSIZE, .label = "Page size", .value = size[WEB.size], .flags = R_NEXT });
	ui_row(S_SEARCH, 0, &(row_t){ .icon = IC_SEARCH, .label = "Search with", .value = search[WEB.search].name, .flags = R_NEXT });
	ui_card_end();
	ui_head("What is kept");
	ui_card();
	ui_row(S_PAST, 0, &(row_t){ .icon = IC_HISTORY, .label = "Keep history", .sub = "And the tabs, for next time", .flags = R_SWITCH | (WEB.no_past ? 0 : R_ON) });
	ui_row(S_STAY, 0, &(row_t){ .icon = IC_KEY, .label = "Stay signed in", .sub = "Also after it was off",
				    .flags = R_SWITCH | (WEB.stay ? R_ON : 0) });
	ui_row(S_FORGET, 0, &(row_t){ .icon = IC_TRASH, .label = "Forget everything", .sub = "All but the bookmarks", .flags = R_WARN });
	ui_card_end();
	ui_note("Sites know you by their cookies. Those are gone when the browser closes, unless you stay signed in: whoever holds the P4 then is signed in too.");
	ui_note("Pages are private wherever the site can do it: HTTPS is tried first, and who answers is checked each time. A part of a page that comes from another site gets "
		"no cookies. A page from outside gets nothing from your own network.");
	ui_note("This browser runs no scripts: that is the biggest part of what makes one unsafe. Most of what is there to be read can be. Sites that are programs, "
		"like maps, banks and chats, can't be used with it.");
	ui_note("The engine is NetSurf (GPL 2), as changed for this P4. It is a program of its own: if a page upsets it, only it is closed.");
}
static void light_cb(int sel, void *ctx)
{
	(void)ctx;
	WEB.light = (uint8_t)sel;
	webkeep_cfg_save();
	ui_dirty();
}
static void search_cb(int sel, void *ctx)
{
	(void)ctx;
	WEB.search = (uint8_t)sel;
	webkeep_cfg_save();
	ui_dirty();
}
static void forget_yes(void *ctx)
{
	(void)ctx;
	for (int i = 0; i < ntabs; i++)
		for (int k = 0; k < tabs[i].n; k++)
			step_free(&tabs[i].s[k]);
	memset(tabs, 0, sizeof(tabs));
	ntabs = 1;
	now = 0;
	at_top();
	webkeep_clear(KEPT_PAST);
	webkeep_clear(KEPT_TABS);
	webtask_forget();
	ui_toast("Forgotten");
	ui_dirty();
}
static void set_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	mitem_t it[3];
	switch (id) {
	case S_POPUPS: WEB.no_popups = !WEB.no_popups; break;
	case S_ADS: WEB.no_ads = !WEB.no_ads; break;
	case S_PICTURES: WEB.no_pictures = !WEB.no_pictures; break;
	case S_PAST:
		WEB.no_past = !WEB.no_past;
		if (WEB.no_past) {
			webkeep_clear(KEPT_PAST);
			webkeep_clear(KEPT_TABS);
		}
		break;
	case S_STAY:
		WEB.stay = !WEB.stay;
		webtask_stay(WEB.stay);
		break;
	case S_SIZE: size_menu(); return;
	case S_LIGHT:
		for (int i = 0; i < WEB_LIGHT_N; i++)
			it[i] = (mitem_t){ .icon = i == 1 ? IC_SUN : i == 2 ? IC_MOON : IC_PHONE, .label = light_name[i], .flags = i == WEB.light ? MI_ON : 0 };
		ui_menu("Dark pages", "For pages that have both. Others stay as they are.", it, WEB_LIGHT_N, light_cb, NULL);
		return;
	case S_SEARCH:
		for (int i = 0; i < WEB_SEARCHES; i++)
			it[i] = (mitem_t){ .icon = IC_SEARCH, .label = search[i].name, .flags = i == WEB.search ? MI_ON : 0 };
		ui_menu("Look for things with", "These answer without a script. Google doesn't.", it, WEB_SEARCHES, search_cb, NULL);
		return;
	case S_FORGET:
		ui_confirm("Forget the cookies of every site, the history and the tabs? You will be signed out everywhere. The bookmarks stay.", "Forget everything", true, forget_yes, NULL);
		return;
	default: return;
	}
	webkeep_cfg_save();
	ui_dirty();
}
static scr_t scr_set = { .title = "The browser", .draw = set_draw, .tap = set_tap, .flags = SCR_NOTABS };
static void set_open(void) { ui_push(&scr_set); }

// ---- The page's own screen -----------------------------------------------------------------------------------------------------
static void page_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case L_ADDR: address_edit(""); break;
	case L_LOCK: site_menu(); break;
	case L_AGAIN:
		if (V.busy || to.what != TO_NONE) {
			webtask_move(2);
			to.what = TO_NONE;
		} else if (V.state == WT_UP) {
			left();
			coming(TO_STEP, tab()->at);
			webtask_move(0);
		}
		break;
	case L_BACK: step_by(-1); break;
	case L_ON: step_by(1); break;
	case L_MARKS: marks_open(); break;
	case L_TABS: tabs_open(); break;
	case L_MENU: menu_open(); break;
	case L_APPS: apps_open(); return;
	case L_MARK: {
		const web_kept_t *const k = webkeep_at(KEPT_MARKS, arg);
		if (k)
			go(k->url);
		break;
	}
	case L_WIFI: scr_wifi_open(); break;
	case L_STRIP: strip_tap(arg); break;
	case L_STRIP_NO:
		if (arg == SAY_FILE)
			webnet_save_stop();
		put_by |= (uint8_t)(1u << arg);
		put_by_page = V.pages;
		break;
	case L_FELL: begin(); break;
	case L_FELL2:
		for (int k = 0; k < tab()->n; k++)
			step_free(&tab()->s[k]);
		memset(tab(), 0, sizeof(tab_t));
		at_top();
		begin();
		break;
	case L_FIND: find_open(); break;
	case L_FIND_UP: webtask_find(find_what, -1); break;
	case L_FIND_DOWN: webtask_find(find_what, 1); break;
	case L_FIND_NO:
		finding = false;
		webtask_find(NULL, 0);
		break;
	case L_NEXT: webtask_key(WEB_KEY_TAB); break;
	case L_HIDE: keyboard(false); break;
	default: break;
	}
	ui_dirty();
}
static void page_hold(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == L_MARK)
		marks_hold(&scr_marks, K_MARK, arg);
}
static bool page_back(scr_t *s)
{
	(void)s;
	if (kb) {
		keyboard(false);
		return true;
	}
	if (finding) {
		page_tap(s, L_FIND_NO, 0);
		return true;
	}
	if (tab()->at > 0) {
		step_by(-1);
		return true;
	}
	return false;
}
static bool page_key(scr_t *s, const hw_key_t *k)
{
	const int c = k->key;
	const bool ctrl = k->mods & KB_CTRL, alt = k->mods & KB_ALT;
	(void)s;
	if (!k->down || c == KB_APPS || (c >= KB_F1 && c < KB_PGUP))
		return false;
	if (!V.typing && ui_marked() && (c == K_ENTER || c == ' ' || (c >= K_UP && c <= K_RIGHT)))	// (Tab goes to the buttons, and from one to the next)
		return false;
	if (ctrl) {
		switch (c) {
		case 'l': case 'L': address_edit(""); return true;
		case 't': case 'T': tab_new(); return true;
		case 'f': case 'F': find_open(); return true;
		case 'r': case 'R': page_tap(s, L_AGAIN, 0); return true;
		case 'd': case 'D': menu_cb(M_MARK, NULL); return true;
		default: return false;
		}
	}
	if (alt && (c == K_LEFT || c == K_RIGHT)) {
		step_by(c == K_LEFT ? -1 : 1);
		return true;
	}
	if (start_up()) {
		const char *const t = ui_types(k);
		if (t)
			address_edit(t);
		return t != NULL;
	}
	if (V.typing) {
		if (c == KB_ESC) {		// (what is typed is the page's until something else is touched; this moves it again)
			V.typing = false;
			off.is = true;
			off.picked = V.picked;
			off.pages = V.pages;
			return true;
		}
		const uint32_t w = c == K_BKSP ? WEB_KEY_BACK : c == K_ENTER ? WEB_KEY_ENTER : c == KB_TAB ? WEB_KEY_TAB : c == K_LEFT ? WEB_KEY_LEFT : c == K_RIGHT ? WEB_KEY_RIGHT :
				   c == K_UP ? WEB_KEY_UP : c == K_DOWN ? WEB_KEY_DOWN : c == KB_HOME ? WEB_KEY_HOME : c == KB_END ? WEB_KEY_END : c >= ' ' && c < 127 ? (uint32_t)c : 0;
		if (w)
			webtask_key(w);
		return true;
	}
	const float page = (float)(foot_y() - page_y()) - 60;
	switch (c) {
	case K_DOWN: moved(80); break;
	case K_UP: moved(-80); break;
	case ' ': moved(k->mods & KB_SHIFT ? -page : page); break;
	case KB_PGDN: moved(page); break;
	case KB_PGUP: moved(-page); break;
	case KB_HOME: moved(-1e7f); break;
	case KB_END: moved(1e7f); break;
	case K_LEFT: sx = sx > 60 ? sx - 60 : 0; break;
	case K_RIGHT: sx = sx + 60 > most_x() ? most_x() : sx + 60; break;
	case K_BKSP: step_by(-1); break;
	default: return false;
	}
	ui_dirty_page();
	return true;
}
static void page_show(scr_t *s)
{
	(void)s;
	memset(&fin, 0, sizeof(fin));
	still();
	if (kb)
		keyboard(true);
	webtask_rest(false);
}
scr_t scr_web = { .title = "Web", .draw = page_draw, .tap = page_tap, .hold = page_hold, .touch = page_touch, .tick = page_tick, .show = page_show, .back = page_back, .key = page_key,
		  .flags = SCR_PLAIN | SCR_FULL | SCR_NOTABS | SCR_ARROWS };

// ---- The app -------------------------------------------------------------------------------------------------------------------
static void app_opened(void)
{
	static bool first = true;
	webkeep_load();
	if (first) {				// the tabs it was left with
		first = false;
		int n = 0;
		for (int i = 0; i < webkeep_n(KEPT_TABS) && n < TABS; i++, n++) {
			const web_kept_t *const k = webkeep_at(KEPT_TABS, i);
			step_add(&tabs[n], k->url, k->title, true);
		}
		ntabs = n ? n : 1;
		now = 0;
	}
	up = true;
	webtask_view(&V);
	if (V.state != WT_UP)			// (else it is as it was left)
		at_top();
	begin();
}
static void app_closed(void)
{
	up = false;
	left();
	keyboard(false);
	away_ms = hw_ms();
	webtask_rest(true);
	tabs_keep();
}
static const ui_tabdef_t web_tabs[1] = { { "Web", IC_WORLD, &scr_web } };
const ui_app_t app_web = { .name = "Web browser", .tabs = web_tabs, .n = 1, .apps = true, .opened = app_opened, .closed = app_closed };

void web_poll(void)
{
	static bool slept;
	webkeep_poll();
	if (up && ui_asleep() != slept) {
		slept = ui_asleep();
		webtask_rest(slept);
	}
	if (!up && away_ms && hw_ms() - away_ms > AWAY_MS) {
		away_ms = 0;
		webtask_end();
	}
}
// Another part of the P4 needs the memory, whichever task that is: the browser gives up its own, if it isn't being looked at
bool web_make_room(void)
{
	if (up || !webtask_give())
		return false;
	for (int i = 0; i < 150 && !webtask_off(); i++) {
		if (i > 60)
			webtask_break();	// (it is in the middle of a long page)
#ifdef ESP_PLATFORM
		vTaskDelay(pdMS_TO_TICKS(10));
#else
		webtask_work();
#endif
	}
	return true;
}
void *web_or_give(size_t n)
{
	void *p = malloc(n);
	return p || !web_make_room() ? p : malloc(n);
}
void web_line(char *b, size_t n, bool *hot)	// for the start screen
{
	net_view_t v;
	net_view(&v);
	*hot = false;
	if (net_up())
		snprintf(b, n, "%s", v.ssid);
	else
		snprintf(b, n, "%s", v.mode == NET_WIFI ? "Looking for a Wi-Fi network" : v.mode == NET_HOTSPOT ? "The P4 is a hotspot itself now" : "The Wi-Fi is off");
}

#ifndef ESP_PLATFORM
// For the tests: how far the page is moved, and between which heights of the screen it is
void web_where(int *x, int *y, int *top, int *foot)
{
	*x = sx - px;
	*y = (int)sy;
	*top = page_y();
	*foot = foot_y();
}
#endif
