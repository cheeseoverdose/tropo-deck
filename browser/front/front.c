// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
//
// NetSurf's front end on the P4: what NetSurf asks of whatever it runs on, and what the P4 asks of it (webapi.h). There is one
// window: a link that asks for another opens in this one, from which one can go back. What is on the screen is the P4's business: it asks for
// strips of the page, and moves them about
#include "front.h"
#include "own.h"
#include "cookies.h"
#include "utils/config.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/nsoption.h"
#include "utils/nsurl.h"
#include "utils/utils.h"
#include "utils/corestrings.h"
#include "netsurf/inttypes.h"
#include "netsurf/bitmap.h"
#include "netsurf/browser.h"
#include "netsurf/browser_window.h"
#include "netsurf/clipboard.h"
#include "netsurf/content.h"
#include "netsurf/cookie_db.h"
#include "netsurf/download.h"
#include "netsurf/fetch.h"
#include "netsurf/form.h"
#include "netsurf/keypress.h"
#include "netsurf/layout.h"
#include "netsurf/misc.h"
#include "netsurf/mouse.h"
#include "netsurf/netsurf.h"
#include "netsurf/plotters.h"
#include "netsurf/window.h"
#include "netsurf/url_db.h"
#include "desktop/browser_history.h"
#include "desktop/download.h"
#include "desktop/gui_table.h"
#include "desktop/search.h"
#include "content/hlcache.h"
#include "content/textsearch.h"
#include <libcss/libcss.h>
#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const web_host_t *H;
web_setup_t W;

struct gui_window {
	struct browser_window *bw;
	int sx, sy;
	bool caret;
};
static struct gui_window win;
static bool began, open_;
extern int browser_window_sent_on;	// (browser_window.c) from page to page without anything being touched

// ---- What is to be done later ------------------------------------------------------------------------------------------
typedef struct job {
	struct job *next;
	uint32_t at;
	void (*cb)(void *);
	void *p;
} job_t;
static job_t *jobs;		// the soonest first

static void job_drop(void (*cb)(void *), void *p)
{
	for (job_t **j = &jobs; *j;)
		if ((*j)->cb == cb && (*j)->p == p) {
			job_t *d = *j;
			*j = d->next;
			free(d);
		} else {
			j = &(*j)->next;
		}
}

nserror front_schedule(int t, void (*cb)(void *p), void *p)
{
	job_drop(cb, p);
	if (t < 0)
		return NSERROR_OK;
	job_t *n = malloc(sizeof(*n)), **j = &jobs;
	if (!n)
		return NSERROR_NOMEM;
	*n = (job_t){ .at = H->ms() + (uint32_t)t, .cb = cb, .p = p };
	while (*j && (int32_t)((*j)->at - n->at) <= 0)
		j = &(*j)->next;
	n->next = *j;
	*j = n;
	return NSERROR_OK;
}

bool front_run(uint32_t *wait)
{
	bool did = false;
	const uint32_t now = H->ms();
	// (only what is due now: one that asks for another turn at once gets it at the next)
	for (int i = 0; i < 64 && jobs && (int32_t)(now - jobs->at) >= 0; i++) {
		job_t *j = jobs;
		jobs = j->next;
		void (*cb)(void *) = j->cb;
		void *p = j->p;
		free(j);
		cb(p);
		did = true;
	}
	const int32_t left = jobs ? (int32_t)(jobs->at - H->ms()) : 1000;
	*wait = left < 0 ? 0 : (uint32_t)left;
	return did;
}

static void quit(void) {}
static nserror launch_url(struct nsurl *url) { H->say(WEB_SAY_FILE, -1, 0, nsurl_access(url)); return NSERROR_OK; }
static struct gui_misc_table misc = { .schedule = front_schedule, .quit = quit, .launch_url = launch_url };

// ---- Its memory (room.h) -------------------------------------------------------------------------------------------------
#ifdef WEB_ALONE
extern size_t web_size, web_held, web_most;	// (p4/sys.c)
extern bool web_short;
void web_keep_back(void);
#else
__attribute__((weak)) size_t web_size, web_held, web_most;	// (test/heap.c has them, to try it out)
__attribute__((weak)) bool web_short;
__attribute__((weak)) void web_keep_back(void) {}
#endif
static bool cut;		// the page that is coming in
static bool wanted;		// room is

bool front_full(int what)
{
	const size_t n = web_size / 100;
	// (what is laid out takes as much again as the text it is made from)
	return web_size && (web_short || web_held > n * (what == FULL_TEXT ? 50 : what == FULL_BOXES ? 86 : 75));
}
void front_cut(void) { cut = true; }
static struct nsurl *own_url;	// where there is no page to be had, and ours says why
void front_own(struct nsurl *url)
{
	if (own_url)
		nsurl_unref(own_url);
	own_url = url ? nsurl_ref(url) : NULL;
}
static bool is_own(const struct gui_window *g)
{
	struct hlcache_handle *const c = browser_window_get_content(g->bw);
	return own_url && c && nsurl_compare(own_url, hlcache_handle_get_url(c), NSURL_COMPLETE);
}
void front_want_room(void) { wanted = true; }

static void clean(void *p) { (void)p; hlcache_clean_now(false); }

static void make_room(void)
{
	static uint32_t last;
	const uint32_t now = H->ms();
	if (!web_size || (!web_short && !wanted && (web_held < web_size / 100 * 45 || now - last < 300)))
		return;
	last = now;
	wanted = false;
	const bool bad = web_short || web_held > web_size / 100 * 70;
	if (win.bw)
		browser_window_let_go(win.bw);	// (the page that is shown, when the next one is on its way)
	hlcache_clean_now(bad);
	if (bad)
		pics_let_go();
	if (web_short)
		web_keep_back();
}

// ---- The window ---------------------------------------------------------------------------------------------------------
static struct form_control *asking;	// whose choices were handed over last
void front_control_gone(const struct form_control *c)
{
	if (asking == c)
		asking = NULL;
}
static struct gui_window *w_create(struct browser_window *bw, struct gui_window *existing, gui_window_create_flags flags)
{
	(void)existing;
	(void)flags;
	if (win.bw)
		return NULL;
	win = (struct gui_window){ .bw = bw };
	return &win;
}
static void w_destroy(struct gui_window *g) { g->bw = NULL; }
static nserror w_invalidate(struct gui_window *g, const struct rect *r)
{
	(void)g;
	if (r)
		H->say(WEB_SAY_DRAW, r->y0, r->y1, NULL);
	else
		H->say(WEB_SAY_DRAW, 0, 0x7FFFFFFF, NULL);
	return NSERROR_OK;
}
static bool w_get_scroll(struct gui_window *g, int *sx, int *sy) { *sx = g->sx; *sy = g->sy; return true; }
static nserror w_set_scroll(struct gui_window *g, const struct rect *r)
{
	int w = 0, h = 0;
	if (r->x0 == r->x1 && r->y0 == r->y1) {
		if (browser_window_get_extents(g->bw, true, &w, &h) != NSERROR_OK || w < W.w)
			w = W.w;
		g->sx = r->x0 > w - W.w ? w - W.w : r->x0;	// (a page that isn't wider than the screen stays where it is)
		g->sy = r->y0;
	} else if (r->y0 < g->sy || r->y1 > g->sy + W.h) {
		g->sy = r->y0 - 20 > 0 ? r->y0 - 20 : 0;
	}
	H->say(WEB_SAY_GOTO, g->sx, g->sy, NULL);
	return NSERROR_OK;
}
static nserror w_get_dimensions(struct gui_window *g, int *w, int *h) { (void)g; *w = W.w; *h = W.h; return NSERROR_OK; }
// Where what is typed goes. It is often taken away only to be put back, as when the page is laid out anew: that it has gone is said
// once it has stayed away
static bool typing;
static uint32_t caret_ms;		// since when it is away, 0: it isn't
static void caret_away(void)
{
	typing = false;
	caret_ms = 0;
	H->say(WEB_SAY_CARET, -1, 0, NULL);
}

static nserror w_event(struct gui_window *g, enum gui_window_event e)
{
	int w = 0, h = 0;
	switch (e) {
	case GW_EVENT_UPDATE_EXTENT:
		if (browser_window_get_extents(g->bw, true, &w, &h) == NSERROR_OK)
			H->say(WEB_SAY_SIZE, w, h, NULL);
		break;
	case GW_EVENT_START_THROBBER: H->say(WEB_SAY_BUSY, 1, 0, NULL); break;
	case GW_EVENT_STOP_THROBBER: H->say(WEB_SAY_BUSY, 0, 0, NULL); break;
	case GW_EVENT_REMOVE_CARET:
		if (typing && !caret_ms)
			caret_ms = H->ms() | 1u;
		break;
	case GW_EVENT_NEW_CONTENT:
		asking = NULL;
		g->sx = g->sy = 0;
		H->say(WEB_SAY_GOTO, 0, 0, NULL);
		caret_away();
		H->say(WEB_SAY_CUT, cut, is_own(g), NULL);
		cut = false;
		front_own(NULL);
		(void)front_schedule(50, clean, NULL);	// (what the page before it took is given back at once, not when it happens to be looked at)
		break;
	default: break;
	}
	return NSERROR_OK;
}
static void w_title(struct gui_window *g, const char *t) { (void)g; H->say(WEB_SAY_TITLE, 0, 0, t); }
static nserror w_url(struct gui_window *g, struct nsurl *u) { (void)g; H->say(WEB_SAY_URL, 0, 0, nsurl_access(u)); return NSERROR_OK; }
static void w_status(struct gui_window *g, const char *t) { (void)g; H->say(WEB_SAY_STATUS, 0, 0, t); }
static void w_caret(struct gui_window *g, int x, int y, int h, const struct rect *clip)
{
	char kind[16];
	(void)clip;
	browser_window_field_kind(g->bw, kind, sizeof(kind));
	typing = true;
	caret_ms = 0;
	H->say(WEB_SAY_CARET, (x < 0 ? 0 : x > 0xFFFF ? 0xFFFF : x) | (h < 1 ? 1 : h > 0x7FFF ? 0x7FFF : h) << 16, y + h, kind);
}
static void w_choices(struct gui_window *g, struct form_control *c)
{
	(void)g;
	size_t n = 1, most = 0;
	int count = 0;
	bool many = false;
	const struct form_option *o;
	for (int i = 0; (o = form_select_get_option(c, i)) != NULL; i++, count++)
		n += (o->text ? strlen(o->text) : 0) + 2;
	char *b = malloc(n);
	if (!b)
		return;
	for (int i = 0; i < count; i++) {
		o = form_select_get_option(c, i);
		b[most++] = o->selected ? '*' : ' ';
		for (const char *t = o->text ? o->text : ""; *t; t++)
			b[most++] = *t == '\n' ? ' ' : *t;
		b[most++] = '\n';
	}
	b[most ? most - 1 : 0] = 0;
	asking = c;
	many = form_control_many(c);
	H->say(WEB_SAY_CHOICES, many, 0, b);
	free(b);
}
static struct gui_window_table window = {
	.create = w_create, .destroy = w_destroy, .invalidate = w_invalidate, .get_scroll = w_get_scroll, .set_scroll = w_set_scroll,
	.get_dimensions = w_get_dimensions, .event = w_event, .set_title = w_title, .set_url = w_url, .set_status = w_status, .place_caret = w_caret,
	.create_form_select_menu = w_choices,
};

// ---- Bits and pieces ------------------------------------------------------------------------------------------------------
static char *clip_;
static size_t clip_n;
static void c_get(char **b, size_t *n)
{
	*n = 0;
	*b = clip_ ? malloc(clip_n + 1) : NULL;
	if (*b) {
		memcpy(*b, clip_, clip_n + 1);
		*n = clip_n;
	}
}
static void c_set(const char *b, size_t n, nsclipboard_styles st[], int k)
{
	(void)st;
	(void)k;
	char *c = malloc(n + 1);
	if (!c)
		return;
	memcpy(c, b, n);
	c[n] = 0;
	free(clip_);
	clip_ = c;
	clip_n = n;
}
static struct gui_clipboard_table clipboard = { .get = c_get, .set = c_set };

static const char *filetype(const char *p)
{
	const size_t n = strlen(p);
	return n > 4 && !strcmp(p + n - 4, ".css") ? "text/css" : "text/html";
}
static nserror own_file(const char *path, const uint8_t **b, size_t *n)
{
	for (int i = 0; own_files[i].name; i++)
		if (!strcmp(own_files[i].name, path)) {
			*b = own_files[i].b;
			*n = own_files[i].n;
			return NSERROR_OK;
		}
	return NSERROR_NOT_FOUND;
}
// Something that isn't shown but kept: the P4 is told what it is, and fetches it itself if it is wanted
static struct gui_download_window *d_create(struct download_context *c, struct gui_window *g)
{
	const char *u = nsurl_access(download_context_get_url(c)), *name = download_context_get_filename(c), *type = download_context_get_mime_type(c);
	const unsigned long long n = download_context_get_total_length(c);
	const size_t room = strlen(u) + (name ? strlen(name) : 0) + strlen(type) + 3;
	char *t = malloc(room);
	(void)g;
	if (t) {
		snprintf(t, room, "%s\n%s\n%s", u, name ? name : "", type);
		H->say(WEB_SAY_FILE, n > 0x7FFFFFFF ? 0x7FFFFFFF : (int)n, 0, t);
	}
	free(t);
	return NULL;
}
static nserror d_data(struct gui_download_window *d, const char *b, unsigned int n) { (void)d; (void)b; (void)n; return NSERROR_NOT_IMPLEMENTED; }
static void d_error(struct gui_download_window *d, const char *why) { (void)d; (void)why; }
static void d_done(struct gui_download_window *d) { (void)d; }
static struct gui_download_table downloads = { .create = d_create, .data = d_data, .error = d_error, .done = d_done };

static struct gui_fetch_table fetch = { .filetype = filetype, .get_resource_data = own_file };

static nserror defaults(struct nsoption_s *d)
{
	(void)d;
	nsoption_set_colour(sys_colour_AccentColor, 0x00a45c00);
	nsoption_set_colour(sys_colour_ButtonBorder, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_ButtonFace, 0x00eeeeee);
	nsoption_set_colour(sys_colour_ButtonText, 0x00000000);
	nsoption_set_colour(sys_colour_Canvas, 0x00ffffff);
	nsoption_set_colour(sys_colour_Field, 0x00ffffff);
	return NSERROR_OK;
}

static void options(void)
{
	nsoption_set_bool(enable_javascript, W.flags & WEB_SCRIPTS);
	nsoption_set_bool(disable_popups, W.flags & WEB_NO_POPUPS);
	nsoption_set_bool(block_advertisements, W.flags & WEB_NO_ADS);
	nsoption_set_bool(foreground_images, !(W.flags & WEB_NO_PICTURES));
	nsoption_set_bool(background_images, !(W.flags & WEB_NO_PICTURES));
	nsoption_set_bool(prefer_dark_mode, W.flags & WEB_DARK);
	nsoption_set_bool(do_not_track, true);
	nsoption_set_bool(animate_images, false);
	nsoption_set_bool(target_blank, false);
	nsoption_set_bool(core_select_menu, false);
	nsoption_set_int(max_fetchers, 6);
	nsoption_set_int(max_fetchers_per_host, 4);
	nsoption_set_int(memory_cache_size, 6 << 20);
	nsoption_set_int(font_size, 120);
	nsoption_set_int(font_min_size, 80);
	browser_set_dpi(96 * W.scale / 100);
	css_preprocess_set_viewport(W.w * 100 / W.scale, W.h * 100 / W.scale);
	css_preprocess_set_device(W.scale, (W.flags & WEB_DARK) != 0, (W.flags & WEB_SCRIPTS) != 0);
}

static bool start(const web_setup_t *s)
{
	static struct netsurf_table t;
	W = *s;
#ifdef WEB_ALONE
	extern void web_memory(void *mem, size_t n);
	web_memory(s->mem, s->mem_n);
#endif
	t = (struct netsurf_table){ .misc = &misc, .window = &window, .clipboard = &clipboard, .fetch = &fetch, .download = &downloads, .bitmap = framebuffer_bitmap_table,
				    .layout = text_layout() };
	if (!text_start(s->fonts, s->fonts_n) || netsurf_register(&t) != NSERROR_OK || nsoption_init(defaults, &nsoptions, &nsoptions_default) != NSERROR_OK)
		return false;
	options();
	(void)messages_add_from_inline(own_messages, own_messages_n);
	if (netsurf_init(NULL) != NSERROR_OK || net_register() != NSERROR_OK)
		return false;
	cookies_start();
	began = true;
	return true;
}

static uint32_t turn(void)
{
	uint32_t wait;
	make_room();
	front_run(&wait);
	static int popups;
	const int n = win.bw ? browser_window_popups(win.bw) : 0;
	if (n != popups)
		H->say(WEB_SAY_POPUPS, popups = n, 0, NULL);
	if (caret_ms && H->ms() - caret_ms > 120u)
		caret_away();
	if (caret_ms && wait > 60)
		wait = 60;
	cookies_keep(false);
	return wait;
}

static void change(const web_setup_t *s)
{
	const bool again = s->w != W.w || s->h != W.h || s->scale != W.scale || (s->flags ^ W.flags) & WEB_NO_POPUPS;
	W.w = s->w;
	W.h = s->h;
	W.scale = s->scale;
	W.flags = s->flags;
	options();
	if (again && win.bw)
		browser_window_schedule_reformat(win.bw);
}

bool front_found;		// the page that is asked for next was found on another site's page (net.c)
static void open_page(const char *url, bool by_hand)
{
	nsurl *u;
	if (nsurl_create(url, &u) != NSERROR_OK)
		return;
	front_found = !by_hand;
	browser_window_sent_on = 0;
	if (!open_) {
		struct browser_window *bw;
		open_ = browser_window_create(BW_CREATE_HISTORY, u, NULL, NULL, &bw) == NSERROR_OK;
	} else {
		(void)browser_window_navigate(win.bw, u, NULL, BW_NAVIGATE_HISTORY, NULL, NULL, NULL);
	}
	nsurl_unref(u);
}

static void move_(int by)
{
	if (!win.bw)
		return;
	browser_window_sent_on = 0;
	if (by == 2)
		browser_window_stop(win.bw);
	else if (by == 0)
		(void)browser_window_reload(win.bw, true);
	else if (by < 0 && browser_window_back_available(win.bw))
		(void)browser_window_history_back(win.bw, false);
	else if (by == 1 && browser_window_forward_available(win.bw))
		(void)browser_window_history_forward(win.bw, false);
}
static int can(void) { return win.bw ? (browser_window_back_available(win.bw) ? 1 : 0) | (browser_window_forward_available(win.bw) ? 2 : 0) : 0; }
static void seen(int x, int y) { win.sx = x; win.sy = y; }
void front_seen(const struct browser_window *bw, int *x, int *y)
{
	*x = bw && bw == win.bw ? win.sx : 0;
	*y = bw && bw == win.bw ? win.sy : 0;
}

// Eight bits of each color to the screen's five or six. What that loses is spread over sixteen dots, so that a light gray stays gray
// (it would turn pink: the greens are finer than the rest) and a sky has no steps in it
static void to_screen(const uint8_t *p, uint16_t *o, int w, int y)
{
	static uint8_t five[16][256], six[16][256];
	static bool made;
	if (!made) {
		static const uint8_t order[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
		made = true;
		for (int k = 0; k < 16; k++)
			for (int v = 0; v < 256; v++) {
				const int t = (order[k] * 2 + 1) * 255 / 32;
				five[k][v] = (uint8_t)((v * 31 + t) / 255);
				six[k][v] = (uint8_t)((v * 63 + t) / 255);
			}
	}
	const int row = (y & 3) * 4;
	for (int i = 0; i < w; i++, p += 4) {
		const int k = row + (i & 3);
		o[i] = (uint16_t)(five[k][p[0]] << 11 | six[k][p[1]] << 5 | five[k][p[2]]);
	}
}

static bool draw(int y, int h, uint16_t *px, int stride)
{
	static nsfb_t *s;		// red, green and blue bytes: what is over what is mixed in these
	static int sw, sh;
	if (!win.bw || !browser_window_redraw_ready(win.bw))
		return false;
	if (s && (sw != W.w || sh < h)) {
		nsfb_free(s);
		s = NULL;
	}
	if (!s) {
		s = nsfb_new(NSFB_SURFACE_RAM);
		if (!s)
			return false;
		nsfb_set_geometry(s, W.w, h, NSFB_FMT_XBGR8888);
		if (nsfb_init(s) == -1) {
			nsfb_free(s);
			s = NULL;
			return false;
		}
		sw = W.w;
		sh = h;
	}
	uint8_t *b;
	int line;
	nsfb_get_buffer(s, &b, &line);
	memset(b, 255, (size_t)line * (size_t)h);
	nsfb_bbox_t all = { 0, 0, W.w, h };
	const struct rect clip = { 0, 0, W.w, h };
	const struct redraw_context ctx = { .interactive = true, .background_images = !(W.flags & WEB_NO_PICTURES), .plot = &fb_plotters };
	nsfb_t *was = framebuffer_set_surface(s);
	nsfb_plot_set_clip(s, &all);
	const bool ok = browser_window_redraw(win.bw, -win.sx, -y, &clip, &ctx);
	framebuffer_set_surface(was);
	for (int j = 0; j < h; j++)
		to_screen(b + (size_t)line * (size_t)j, px + (size_t)stride * (size_t)j, W.w, y + j);
	return ok;
}

static void tap(int x, int y)
{
	if (!win.bw)
		return;
	browser_window_sent_on = 0;
	browser_window_mouse_track(win.bw, 0, x, y);
	browser_window_mouse_click(win.bw, BROWSER_MOUSE_PRESS_1, x, y);
	browser_window_mouse_click(win.bw, BROWSER_MOUSE_CLICK_1, x, y);
	browser_window_mouse_track(win.bw, 0, x, y);
}

static void there(int x, int y, web_there_t *t)
{
	struct browser_window_features f;
	memset(t, 0, sizeof(*t));
	if (!win.bw || browser_window_get_features(win.bw, x, y, &f) != NSERROR_OK)
		return;
	if (f.link)
		snprintf(t->link, sizeof(t->link), "%s", nsurl_access(f.link));
	if (f.object && hlcache_handle_get_url(f.object))
		snprintf(t->picture, sizeof(t->picture), "%s", nsurl_access(hlcache_handle_get_url(f.object)));
	t->field = f.form_features != CTX_FORM_NONE;
	t->moves = (uint8_t)f.moves;
}

static bool key(uint32_t c)
{
	static const struct { uint32_t from; uint32_t to; } k[] = {
		{ WEB_KEY_BACK, NS_KEY_DELETE_LEFT }, { WEB_KEY_ENTER, NS_KEY_NL }, { WEB_KEY_LEFT, NS_KEY_LEFT }, { WEB_KEY_RIGHT, NS_KEY_RIGHT },
		{ WEB_KEY_UP, NS_KEY_UP }, { WEB_KEY_DOWN, NS_KEY_DOWN }, { WEB_KEY_HOME, NS_KEY_LINE_START }, { WEB_KEY_END, NS_KEY_LINE_END },
		{ WEB_KEY_TAB, NS_KEY_TAB }, { WEB_KEY_CLEAR, NS_KEY_DELETE_LINE },
	};
	for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++)
		if (k[i].from == c)
			c = k[i].to;
	return win.bw && browser_window_key_press(win.bw, c);
}

static void choose(int which)
{
	if (asking && which >= 0 && form_select_get_option(asking, which))
		(void)form_select_process_selection(asking, which);
}

static bool push(int x, int y, int dx, int dy) { return win.bw && browser_window_scroll_at_point(win.bw, x, y, dx, dy); }

static void find(const char *what, int way)
{
	int at = 0, of = 0;
	if (!win.bw || !browser_window_has_content(win.bw))
		return;
	if (!what || !*what) {
		browser_window_search_clear(win.bw);
		return;
	}
	browser_window_search(win.bw, NULL, SEARCH_FLAG_SHOWALL | (way < 0 ? 0 : SEARCH_FLAG_FORWARDS), what);
	content_textsearch_where(browser_window_get_content(win.bw), &at, &of);
	H->say(WEB_SAY_FOUND, at, of, NULL);
}
static void cookies(int what)
{
	const char *host = NULL;
	lwc_string *h = NULL;
	if (what) {			// of the site that is shown
		if (win.bw && browser_window_has_content(win.bw))
			h = nsurl_get_component(hlcache_handle_get_url(browser_window_get_content(win.bw)), NSURL_HOST);
		if (!h)
			return;
		host = lwc_string_data(h);
	}
	cookies_forget(host);
	cookies_keep(true);
	if (h)
		lwc_string_unref(h);
}
static void memory(uint32_t *held, uint32_t *most)
{
	*held = (uint32_t)web_held;
	*most = (uint32_t)web_most;
}

static void end(void)
{
	if (win.bw)
		browser_window_destroy(win.bw);
	open_ = false;
	front_own(NULL);
	if (began) {
		cookies_end();
		netsurf_exit();
	}
	began = false;
}

void web_assert(const char *file, int line)
{
	char b[80];
	snprintf(b, sizeof(b), "%s %d", file, line);
	H->stop(b);
	__builtin_unreachable();
}

#ifndef WEB_ALONE
void web_dump(FILE *f) { if (win.bw) browser_window_debug_dump(win.bw, f, CONTENT_DEBUG_RENDER); }	// (for the tests: the page's boxes)
#endif

const web_engine_t *web_engine(const web_host_t *h)
{
	static const web_engine_t e = {
		.version = WEB_API, .start = start, .turn = turn, .change = change, .open = open_page, .move = move_, .can = can, .seen = seen, .draw = draw,
		.tap = tap, .there = there, .key = key, .choose = choose, .push = push, .find = find, .cookies = cookies, .memory = memory, .end = end,
	};
	if (h->version != WEB_API)
		return NULL;
	H = h;
	return &e;
}
