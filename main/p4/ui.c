// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "ui.h"
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOP		16		// a finger that has moved this far isn't pressing any more, pixels
#define HOLD_MS		500u
#define EDGE		28		// a swipe from the left edge goes back
#define DIM_MS		6000u		// the light goes down this long before the screen sleeps

// The toolkit's own zones
enum { OWN_BACK = 10000, OWN_TAB, OWN_SHEET, OWN_SHEET_OUT, OWN_YES, OWN_NO, OWN_BANNER, OWN_TOAST, OWN_APPS, OWN_APPS_HOLD,
       OWN_NOTHING };

typedef struct {
	int16_t x, y, w, h;
	int16_t id;
	int32_t arg;
	uint8_t flags, part;		// P_*
	int32_t lo, hi, v;		// a slider's ends, and where it is
	int16_t sx, sw;			// ... and its track
} zone_t;
#define ZONES 192
static zone_t zones[ZONES];
static int nzone;
// What is being drawn: the page (its left half, held sideways), the right half, the strip at its foot that stays, the bar
// over it, the tabs, a sheet, or something else over the page
enum { P_PAGE, P_RIGHT, P_FOOT, P_TITLE, P_TABS, P_SHEET, P_OVER };
static uint8_t part_now;

static scr_t *stack[12];
static int depth;
static const ui_app_t *app;		// whose tabs are at the bottom
static ui_tabdef_t first_tabs[TAB_N];	// ui_start's, which is Tropo complete
static ui_app_t first;
static void (*apps_hook)(void);
static int tab;
static volatile bool dirty_task;
static bool dirty, dirty_page;		// all of it; only the page
static int held;			// D_UP, D_LEFT, D_RIGHT: how the radio is held, whatever is on the screen

// ---- The sheet ----------------------------------------------------------------------------------------------------
enum { SH_NONE, SH_MENU, SH_CONFIRM, SH_TELL };
static struct {
	uint8_t kind;
	char title[64], note[400], yes[32];
	bool warn;
	int n;
	char label[MENU_MAX][56], sub[MENU_MAX][72];
	uint8_t icon[MENU_MAX], flags[MENU_MAX];
	void (*pick)(int sel, void *ctx);
	void (*ok)(void *ctx);
	void *ctx;
	float scroll;
	int content, view;		// how tall its list is, and the room for it
} sheet;

// ---- The toast and the banner -------------------------------------------------------------------------------------
static char toast[96];
static uint32_t toast_ms;
static struct {
	bool on;
	uint32_t ms;
	int icon;
	char title[48], text[80];
	void (*tapped)(void);
} banner;

// ---- Fingers ------------------------------------------------------------------------------------------------------
enum { OWN_NONE_, OWN_ZONE_, OWN_RAW_ };
typedef struct {
	uint8_t own;
	bool on, live, held, rep;
	zone_t z;			// z.id < 0: on nothing
	int x0, y0, x, y;
	uint32_t t0, trep;
} fing_t;
#define ENTER	HW_FINGERS		// the keyboard's Enter presses what is marked just as a finger does: it is one more of them
#define FINGERS	(HW_FINGERS + 1)
static fing_t fing[FINGERS];
static int scroller = -1;		// the finger moving the body, or the sheet's list
static float scroll0, vel;		// where it was when that finger went down; the speed it was let go with, pixels a ms
static int scroll_y0;
static bool backswipe;
static struct { int y; uint32_t ms; } hist[6];
static int nhist;
static uint32_t last_ms;

// How long ago t was. The turn's clock was read before its fingers and its screen had their say, so a time set since
// then is a little ahead of it: that is no time at all, not 49 days
static uint32_t since(uint32_t now, uint32_t t) { return ms_ahead(now, t) ? 0 : now - t; }

// ---- Sleep --------------------------------------------------------------------------------------------------------
static uint32_t used_ms;
static int sleep_s;
static bool asleep, dimmed;
static uint32_t dark_ms, dark_for;	// it should be on, and didn't come on: when that was tried, and how long the next try waits
uint8_t p4_backlight_level(void);	// home.c: the setting

void ui_sleep_after(int seconds) { sleep_s = seconds; }
bool ui_asleep(void) { return asleep; }
uint32_t ui_idle_ms(void) { return since(hw_ms(), used_ms); }

void ui_wake(void)
{
	used_ms = hw_ms();
	if (asleep || dimmed)
		dirty = true;
	if (asleep) {
		asleep = false;
		ui_redraw();		// the picture first, then the light
		dark_ms = hw_screen_on(true) ? 0 : ms_mark(hw_ms());
		dark_for = 3000;
		dirty = true;
	}
	if (dimmed)
		hw_backlight(p4_backlight_level());
	dimmed = false;
	dirty_page = true;		// (a finger on it: the page may look otherwise under it)
}

static void drop_fingers(void);
static void go_to_sleep(void)
{
	drop_fingers();			// one that rests on the glass lets go of what it held: the talk key, the map
	for (int f = 0; f < FINGERS; f++)
		fing[f].on = false;
	asleep = true;
	dimmed = false;
	dark_ms = 0;
	hw_screen_on(false);
	hw_backlight(p4_backlight_level());	// for when it wakes
}

static void sleep_check(uint32_t now)
{
	if (asleep || !sleep_s || (ui_top()->flags & SCR_AWAKE)) {
		if (!asleep && (ui_top()->flags & SCR_AWAKE))
			used_ms = now;
		return;
	}
	uint32_t idle = since(now, used_ms), limit = (uint32_t)sleep_s * 1000u;
	if ((ui_top()->flags & SCR_LINGERS) && limit < UI_LINGER_MS)
		limit = UI_LINGER_MS;
	if (idle >= limit) {
		go_to_sleep();
	} else if (!dimmed && idle + DIM_MS >= limit) {
		dimmed = true;
		int l = p4_backlight_level() / 4;
		hw_backlight((uint8_t)(l ? l : 1));
	}
}

// ---- The stack ----------------------------------------------------------------------------------------------------
scr_t *ui_top(void) { return stack[depth - 1]; }
int ui_tab_now(void) { return tab; }
bool ui_shown(const scr_t *s) { return depth && stack[depth - 1] == s && !sheet.kind; }
void ui_dirty(void) { dirty = true; }
void ui_dirty_page(void) { dirty_page = true; }
void ui_dirty_from_task(void) { dirty_task = true; }

static void drop_fingers(void)		// what is under them has changed: they press nothing until they lift
{
	for (int f = 0; f < FINGERS; f++) {
		if (fing[f].own == OWN_ZONE_ && (fing[f].z.flags & Z_RAW) && fing[f].z.id >= 0 && depth && ui_top()->press)
			ui_top()->press(ui_top(), fing[f].z.id, fing[f].z.arg, false);
		fing[f].live = false;
		fing[f].z.id = -1;
		fing[f].z.flags = 0;
		if (fing[f].own == OWN_RAW_ && depth && ui_top()->touch)
			ui_top()->touch(ui_top(), f, TOUCH_UP, fing[f].x, fing[f].y, hw_ms());
		fing[f].own = OWN_ZONE_;
	}
	scroller = -1;
	vel = 0;
	backswipe = false;
}

// The screen on top is drawn the way the radio is held
int ui_title_h = 84, ui_col_w = LCD_W - 2 * UI_SIDE;
#define TITLE_WIDE 64
#define COL_WIDE 476			// beside an app's tabs, and clear of the camera's hole
void ui_held(int way) { held = way; }
bool ui_wide(void) { return d_way != D_UP; }
// The page on top is drawn in two halves, as a book: held sideways, and it neither lays itself out nor is as wide as the screen
static bool booked(void) { return d_way != D_UP && !(ui_top()->flags & (SCR_PLAIN | SCR_WIDE)); }
#define COLS_GAP 14			// between the two of them, beside an app's tabs
static bool finger_holds(void)		// one holds something down (to talk, to key) or moves something: it turns when that lifts
{
	for (int f = 0; f < FINGERS; f++)
		if (fing[f].on && (fing[f].own == OWN_RAW_ || (fing[f].own == OWN_ZONE_ && fing[f].z.flags & (Z_RAW | Z_SLIDE)) || scroller == f))
			return true;
	return false;
}
static void face(void)
{
	const int f = depth ? ui_top()->flags : 0, way = f & SCR_STAYS || finger_holds() ? d_way : held;
	ui_title_h = way == D_UP ? 84 : TITLE_WIDE;
	ui_col_w = way == D_UP || f & SCR_NOTABS ? LCD_W - 2 * UI_SIDE : f & SCR_WIDE ? 2 * COL_WIDE + COLS_GAP : COL_WIDE;
	if (way == d_way)
		return;
	d_turn(way);
	drop_fingers();			// (what they are on has gone from under them)
	nzone = 0;
	dirty = true;
}
void ui_body(int *x, int *y, int *w, int *h)
{
	const int f = ui_top()->flags, tabs = f & SCR_NOTABS ? 0 : d_way == D_UP ? UI_TABS : UI_RAIL, top = f & SCR_FULL ? UI_STATUS : UI_BODY_Y;
	*x = d_way == D_RIGHT ? tabs : 0;	// the tabs stay at the radio's own foot
	*y = top;
	*w = D_W - (d_way == D_UP ? 0 : tabs);
	*h = D_H - top - (d_way == D_UP ? tabs : 0);
}
int ui_low(void)
{
	int x, y, w, h;
	ui_body(&x, &y, &w, &h);
	return y + h;
}

// Where the column in the left half begins, sideways, and in the right one
static int pane_x(int k)
{
	int x, y, w, h;
	ui_body(&x, &y, &w, &h);
	const bool tabs = !(ui_top()->flags & SCR_NOTABS);
	const int gap = tabs ? COLS_GAP : 24, spare = w - (tabs ? UI_HOLE_END : 0) - 2 * (tabs ? COL_WIDE : UI_W) - gap;
	// with no tabs it is in the middle of the screen, which is clear of the hole at either end; beside them it is nearer to the hole
	x += !tabs ? spare / 2 : d_way == D_RIGHT ? spare * 6 / 7 : UI_HOLE_END + spare / 7;
	return x + k * (UI_W + gap);
}
void ui_pane(int k)
{
	int x, y, w, h;
	if (d_way == D_UP)
		return;
	ui_body(&x, &y, &w, &h);
	part_now = k == 1 ? P_RIGHT : P_PAGE;
	d_shift(k < 0 ? 0 : pane_x(k) - UI_SIDE);
	if (k < 0)
		d_clip(x, y, w, h);
	else
		d_clip(UI_SIDE - 12, y, UI_W + 24, h);
}

static void mark_new(void);
static void mark_keep(int at);
static void mark_back(int at);
static void shown(void)
{
	nzone = 0;
	if (ui_top()->show)
		ui_top()->show(ui_top());
	dirty = true;
}

void ui_push(scr_t *s)
{
	for (int i = 0; i < depth; i++)
		if (stack[i] == s) {
			ui_pop_to(s);
			return;
		}
	if (depth >= (int)(sizeof(stack) / sizeof(stack[0])))
		return;
	drop_fingers();
	mark_keep(depth - 1);
	stack[depth++] = s;
	s->scroll = 0;
	s->content = 0;
	mark_new();
	shown();
}

static void pop_one(void)
{
	scr_t *s = stack[--depth];
	if (s->close)
		s->close(s);
}

void ui_pop(void)
{
	if (depth <= 1)
		return;
	drop_fingers();
	pop_one();
	mark_back(depth - 1);
	shown();
}

void ui_pop_to(scr_t *s)
{
	int at = -1;
	for (int i = 0; i < depth; i++)
		if (stack[i] == s)
			at = i;
	if (at < 0 || at == depth - 1)
		return;
	drop_fingers();
	while (depth - 1 > at)
		pop_one();
	mark_back(at);
	shown();
}

void ui_tab(int t)
{
	if (t < 0 || t >= app->n)
		return;
	bool same = t == tab && depth == 1;
	drop_fingers();
	while (depth > 1)
		pop_one();
	if (depth && t != tab && stack[0]->close)
		stack[0]->close(stack[0]);
	tab = t;
	depth = 1;
	stack[0] = app->tabs[t].root;
	if (same)		// its tab again: back to the top of it
		stack[0]->scroll = 0;
	mark_new();
	shown();
}

const ui_app_t *ui_app_now(void) { return app; }
const ui_app_t *ui_app_complete(void) { return &first; }
void ui_apps_hook(void (*open)(void)) { apps_hook = open; }

void ui_app(const ui_app_t *a)
{
	if (!a || a->n < 1 || a->n > TAB_N)
		return;
	const ui_app_t *was = app;
	sheet.kind = SH_NONE;
	drop_fingers();
	while (depth > 1)
		pop_one();
	if (depth && stack[0]->close)
		stack[0]->close(stack[0]);
	depth = 0;
	tab = -1;
	if (was && was != a && was->closed)
		was->closed();
	app = a;
	if (was != a && a->opened)
		a->opened();
	ui_tab(0);
}

void ui_go(scr_t *root)
{
	for (int i = 0; i < app->n; i++)
		if (app->tabs[i].root == root) {
			ui_tab(i);
			return;
		}
	ui_push(root);			// not one of this app's tabs: over what is up, with the way back
}

int ui_depth(void) { return depth; }

void ui_start(scr_t *const r[TAB_N])
{
	static const char *const names[TAB_N] = { "Home", "Map", "Nav", "Messages", "Stations" };
	static const uint8_t icons[TAB_N] = { IC_HOME, IC_MAP, IC_COMPASS, IC_MESSAGE, IC_STATIONS };
	for (int i = 0; i < TAB_N; i++)
		first_tabs[i] = (ui_tabdef_t){ .name = names[i], .icon = icons[i], .root = r[i] };
	first = (ui_app_t){ .name = "Tropo", .tabs = first_tabs, .n = TAB_N, .badges = app_tab_badges };
	app = &first;
	depth = 0;
	tab = -1;
	memset(&sheet, 0, sizeof(sheet));
	memset(fing, 0, sizeof(fing));
	mark_new();
	banner.on = false;
	toast[0] = 0;
	asleep = dimmed = false;
	used_ms = last_ms = hw_ms();
	ui_tab(TAB_HOME);
}

static void go_back(void)
{
	scr_t *s = ui_top();
	if (s->back && s->back(s)) {
		dirty = true;
		return;
	}
	if (depth > 1)
		ui_pop();
	else if (tab != 0)		// (the first tab is an app's home)
		ui_tab(0);
}

// ---- A page held sideways -----------------------------------------------------------------------------------------
// There a column has room for less than half as much of itself, and beside it there is room for another. So the page is
// two pieces of its one long column, as a book has its text: what goes out over the head of the right one comes in at the
// foot of the left one, and a finger moves both. At rest nothing is cut through: the left one ends where something ends
// (ui_cut), and the right one begins with what comes next, both under the same bar
#define CUTS 1024
#define HEAD 10				// what is kept clear at the head of a page, and of each piece of it
static struct {
	const scr_t *of;		// whose: the last one drawn so
	int most;			// how far it can be moved: its end is at the foot of the right half then
	int free0, next;		// moved not at all: how much of the left half is left free under the last thing that fits.
					// ... and moved by next, the first place where it rests again, nothing is
	int cut;			// where on the screen the piece that is drawn ends (the first), or begins (the second)
	bool rests;			// it isn't being moved, and is where it may rest
} book;
static EXT_BSS int32_t cuts[CUTS];	// where it may be cut, from its head
static int ncuts, began, piece;		// where its head is on the screen, or would be; see ui_piece
static bool glued;

int ui_piece(void) { return piece; }
void ui_cut(int y)
{
	if (piece >= 0)
		return;
	if (!glued && ncuts < CUTS && (!ncuts || y - began > cuts[ncuts - 1]))
		cuts[ncuts++] = y - began;
	glued = false;
}
void ui_keep(void) { glued = true; }
static bool at_cut(int y0, int y1)	// it is cut between these two, and at rest: what ends and begins there looks like it
{
	return booked() && piece >= 0 && book.rests && book.cut > y0 && book.cut < y1;
}
static int cut_upto(int at)		// the last place at or over that. 0: none
{
	int c = 0;
	for (int i = 0; i < ncuts && cuts[i] <= at; i++)
		c = cuts[i];
	return c;
}
static int cut_from(int at)		// the first at or under that. INT_MAX: none
{
	for (int i = 0; i < ncuts; i++)
		if (cuts[i] >= at)
			return cuts[i];
	return INT_MAX;
}

// How far it can be moved, and where it rests. h0, h1: how tall the left half is, and the right one
static void book_plan(scr_t *s, int h0, int h1)
{
	const int all = s->content;
	int end = all <= h0 ? all : cut_upto(h0);	// where the left one ends, when it isn't moved
	if (end <= HEAD)
		end = h0;			// (one thing taller than that: cut through)
	book.of = s;
	book.free0 = all <= h0 ? 0 : h0 - end;
	book.most = 0;
	if (all > h0 && all > end - HEAD + h1) {
		const int from = all - h1 + HEAD, c = cut_from(from);	// the right half holds all from here on
		book.most = (c == INT_MAX || c > from + h0 ? from : c) - h0;
		if (book.most < 1) {	// (one thing too tall for its place: cut through)
			book.most = 0;
			book.free0 = h0 - from > 0 ? h0 - from : 0;
		}
	}
	// (what was left free closes as it is moved to there: not in a jump)
	const int c = cut_from(h0 + (book.free0 * 3 / 5 > 60 ? book.free0 * 3 / 5 : 60));
	book.next = c == INT_MAX || c - h0 > book.most ? book.most : c - h0;
}
// The nearest place where it may rest: 0, book.most, or wherever a thing ends at the foot of the left half
static float book_rest(float at, int h0)
{
	float best = at < (float)book.next / 2 ? 0 : fabsf(at - (float)book.next) < fabsf(at - (float)book.most) ? (float)book.next :
		(float)book.most;
	for (int i = 0; i < ncuts; i++) {
		const float r = (float)(cuts[i] - h0);
		if (r > (float)book.next && r < (float)book.most && fabsf(r - at) < fabsf(best - at))
			best = r;
	}
	return fabsf(best - at) > (float)h0 / 3 ? at : best;	// (in the middle of something very tall: there)
}

// ---- Zones --------------------------------------------------------------------------------------------------------
static zone_t *zone_add(int id, int arg, int x, int y, int w, int h, int flags)
{
	int cx, cy, cw, ch;
	d_clip_get(&cx, &cy, &cw, &ch);
	int x1 = x + w, y1 = y + h;
	if (x < cx)
		x = cx;
	if (y < cy)
		y = cy;
	if (x1 > cx + cw)
		x1 = cx + cw;
	if (y1 > cy + ch)
		y1 = cy + ch;
	if (x >= x1 || y >= y1 || nzone >= ZONES)
		return NULL;
	zone_t *z = &zones[nzone++];
	*z = (zone_t){ .x = (int16_t)(x + d_shifted()), .y = (int16_t)y, .w = (int16_t)(x1 - x), .h = (int16_t)(y1 - y), .id = (int16_t)id,
		       .arg = arg, .flags = (uint8_t)flags, .part = part_now };
	return z;
}

void ui_zone(int id, int arg, int x, int y, int w, int h, int flags) { zone_add(id, arg, x, y, w, h, flags); }

static const zone_t *zone_at(int x, int y)
{
	for (int i = nzone - 1; i >= 0; i--)	// the last drawn is on top
		if (x >= zones[i].x && x < zones[i].x + zones[i].w && y >= zones[i].y && y < zones[i].y + zones[i].h)
			return &zones[i];
	return NULL;
}

bool ui_down(int id, int arg)
{
	for (int f = 0; f < FINGERS; f++)
		if (fing[f].on && fing[f].own == OWN_ZONE_ && (fing[f].live || (fing[f].z.flags & (Z_RAW | Z_SLIDE))) &&
		    fing[f].z.id == id && fing[f].z.arg == arg)
			return true;
	return false;
}

static void sheet_gone(void);
static void sheet_pick(int i)
{
	void (*cb)(int, void *) = sheet.pick;
	void *ctx = sheet.ctx;
	sheet_gone();
	drop_fingers();
	if (cb)
		cb(i, ctx);
}

static void own_tap(int id, int arg)
{
	switch (id) {
	case OWN_BACK: go_back(); break;
	case OWN_TAB: ui_tab(arg); break;
	case OWN_SHEET: sheet_pick(arg); break;
	case OWN_SHEET_OUT:
	case OWN_NO: ui_sheet_close(); break;
	case OWN_YES: {
		void (*ok)(void *) = sheet.ok;
		void *ctx = sheet.ctx;
		sheet_gone();
		drop_fingers();
		if (ok)
			ok(ctx);
		break;
	}
	case OWN_BANNER:
		banner.on = false;
		if (banner.tapped)
			banner.tapped();
		break;
	case OWN_TOAST: toast[0] = 0; break;
	case OWN_APPS:
		if (apps_hook)
			apps_hook();
		break;
	default: break;		// (OWN_NOTHING; and OWN_APPS_HOLD: the top bar does nothing when it is only tapped)
	}
}

static void tapped(const zone_t *z)
{
	dirty = true;
	if (z->id >= OWN_BACK)
		own_tap(z->id, z->arg);
	else if (ui_top()->tap)
		ui_top()->tap(ui_top(), z->id, z->arg);
}

static float *scroll_of(int *room, int *content)
{
	if (sheet.kind) {
		*room = sheet.view;
		*content = sheet.content;
		return &sheet.scroll;
	}
	scr_t *s = ui_top();
	if (s->flags & SCR_PLAIN)
		return NULL;
	if (!booked()) {
		*room = ui_low() - s->foot_h - (s->flags & SCR_FULL ? UI_STATUS : UI_BODY_Y);
		*content = s->content;
	} else {
		*room = 0;
		*content = book.of == s ? book.most : 0;
	}
	return &s->scroll;
}

static bool scroll_clamp(void)		// true: it was past an end
{
	int room, content;
	float *p = scroll_of(&room, &content);
	if (!p)
		return true;
	float max = (float)(content > room ? content - room : 0);
	if (*p < 0) {
		*p = 0;
		return true;
	}
	if (*p > max) {
		*p = max;
		return true;
	}
	return false;
}

static void slide(fing_t *p, bool done)
{
	int32_t v = p->z.lo + (int32_t)(((int64_t)(p->x - p->z.sx) * (p->z.hi - p->z.lo) + p->z.sw / 2) /
					(p->z.sw ? p->z.sw : 1));
	if (v < p->z.lo)
		v = p->z.lo;
	if (v > p->z.hi)
		v = p->z.hi;
	if (ui_top()->slide)
		ui_top()->slide(ui_top(), p->z.id, (int)v, done);
	dirty = true;
}

static bool on_body(int x, int y)	// on what scrolls, not on the bars round it
{
	int bx, by, bw, bh;
	ui_body(&bx, &by, &bw, &bh);
	return sheet.kind || (x >= bx && x < bx + bw && y >= by && y < by + bh - ui_top()->foot_h);
}

static void mark_hide(void);
static void finger_down(int f, int x, int y, uint32_t ms)
{
	fing_t *p = &fing[f];
	memset(p, 0, sizeof(*p));
	p->on = true;
	p->x0 = p->x = x;
	p->y0 = p->y = y;
	p->t0 = ms;
	p->z.id = -1;
	mark_hide();
	float was = fabsf(vel);
	vel = 0;
	if (was > 0.12f && on_body(x, y)) {	// a finger on a list that is going only stops it; one all but at rest is at rest
		p->own = OWN_ZONE_;
		return;
	}
	const zone_t *z = zone_at(x, y);
	scr_t *s = ui_top();
	if (z) {
		p->own = OWN_ZONE_;
		p->z = *z;
		p->live = true;
		if (z->flags & Z_RAW) {
			if (z->id < OWN_BACK && s->press)
				s->press(s, z->id, z->arg, true);
		} else if (z->flags & Z_SLIDE) {
			slide(p, false);
		}
		dirty = true;
		return;
	}
	if (!sheet.kind && s->touch && s->touch(s, f, TOUCH_DOWN, x, y, ms)) {
		p->own = OWN_RAW_;
		return;
	}
	p->own = OWN_ZONE_;
}

static void finger_move(int f, int x, int y, uint32_t ms)
{
	fing_t *p = &fing[f];
	p->x = x;
	p->y = y;
	if (p->own == OWN_RAW_) {
		ui_top()->touch(ui_top(), f, TOUCH_MOVE, x, y, ms);
		return;
	}
	if (p->z.flags & Z_SLIDE) {
		slide(p, false);
		return;
	}
	if (p->z.flags & Z_RAW)
		return;
	if (scroller == f) {
		int room, content;
		float *s = scroll_of(&room, &content);
		if (s) {
			*s = scroll0 - (float)(y - scroll_y0);
			scroll_clamp();
			dirty = true;
		}
		for (int i = (int)(sizeof(hist) / sizeof(hist[0])) - 1; i > 0; i--)
			hist[i] = hist[i - 1];
		hist[0].y = y;
		hist[0].ms = ms;
		if (nhist < (int)(sizeof(hist) / sizeof(hist[0])))
			nhist++;
		return;
	}
	int dx = x - p->x0, dy = y - p->y0;
	if (backswipe || p->held || (abs(dx) <= SLOP && abs(dy) <= SLOP))
		return;
	if (p->live)
		dirty = true;
	p->live = false;
	if (scroller >= 0)
		return;
	if (p->x0 < EDGE && dx > 0 && abs(dx) > abs(dy)) {
		backswipe = true;
		return;
	}
	int room, content;
	float *s = scroll_of(&room, &content);
	if (s && abs(dy) >= abs(dx)) {
		scroller = f;
		scroll0 = *s;
		scroll_y0 = y;		// from here: no jump
		nhist = 0;
	}
}

static void finger_up(int f, int x, int y, uint32_t ms)
{
	fing_t *p = &fing[f];
	p->x = x;
	p->y = y;
	p->on = false;
	uint8_t own = p->own;
	p->own = OWN_NONE_;
	if (own == OWN_RAW_) {
		ui_top()->touch(ui_top(), f, TOUCH_UP, x, y, ms);
		return;
	}
	dirty = true;
	if (p->z.flags & Z_RAW) {
		if (p->z.id >= 0 && p->z.id < OWN_BACK && ui_top()->press)
			ui_top()->press(ui_top(), p->z.id, p->z.arg, false);
		return;
	}
	if (p->z.flags & Z_SLIDE) {
		slide(p, true);
		return;
	}
	if (scroller == f) {
		scroller = -1;
		// the speed of its last tenth of a second goes on
		int i = nhist - 1;
		while (i > 0 && ms - hist[i].ms > 100)
			i--;
		if (i > 0 && hist[0].ms > hist[i].ms && ms - hist[0].ms < 60)
			vel = -(float)(hist[0].y - hist[i].y) / (float)(hist[0].ms - hist[i].ms);
		if (fabsf(vel) < 0.15f)
			vel = 0;
		return;
	}
	if (backswipe) {
		backswipe = false;
		if (x - p->x0 > 90) {
			if (sheet.kind)
				ui_sheet_close();
			else
				go_back();
		}
		return;
	}
	if (!p->live || p->rep)
		return;
	const zone_t *z = zone_at(x, y);
	if (z && z->id == p->z.id && z->arg == p->z.arg) {
		zone_t hit = *z;
		tapped(&hit);
	}
}

// While the side button is pressed on a page that has a use for it, the hand round the radio is on the glass as well,
// and the radio may be turned away from who holds it: what touches it then, and until so long after, presses nothing
#define HANDS_OFF_MS 600u
static uint32_t hands_ms;
static void hands_off(uint32_t now)
{
	drop_fingers();
	for (int f = 0; f < FINGERS; f++)
		fing[f].held = true;	// (nor does it scroll or go back when it slides along the edge)
	hands_ms = ms_mark(now);
}

static void fingers(uint32_t now)
{
	hw_touch_t t;
	if (hands_ms && now - hands_ms > HANDS_OFF_MS)
		hands_ms = 0;
	while (hw_touch_next(&t)) {
		for (int f = 0; f < HW_FINGERS; f++) {
			int x = t.x[f], y = t.y[f];
			d_from_glass(&x, &y);
			t.x[f] = (int16_t)x;
			t.y[f] = (int16_t)y;
		}
		if (asleep)
			continue;	// a pocket is not a finger: the side button wakes it
		bool woke = dimmed;
		for (int f = 0; f < HW_FINGERS; f++)	// (one that was there all along is still doing what it was)
			woke &= !fing[f].on;
		ui_wake();
		if (woke || hands_ms) {	// that touch only kept the screen on; or it is the hand that presses the side button
			for (int f = 0; f < HW_FINGERS; f++) {
				memset(&fing[f], 0, sizeof(fing[f]));
				fing[f].on = t.on[f];
				fing[f].own = OWN_ZONE_;
				fing[f].z.id = -1;
				fing[f].held = hands_ms != 0;
				fing[f].x0 = fing[f].x = t.x[f];
				fing[f].y0 = fing[f].y = t.y[f];
			}
			continue;
		}
		for (int f = 0; f < HW_FINGERS; f++) {
			if (t.on[f] && !fing[f].on)
				finger_down(f, t.x[f], t.y[f], t.ms);
			else if (t.on[f] && (t.x[f] != fing[f].x || t.y[f] != fing[f].y))
				finger_move(f, t.x[f], t.y[f], t.ms);
			else if (!t.on[f] && fing[f].on)
				finger_up(f, t.x[f], t.y[f], t.ms);
		}
	}
	for (int f = 0; f < FINGERS; f++) {
		fing_t *p = &fing[f];
		if (!p->on || !p->live || p->own != OWN_ZONE_ || p->z.id < 0)
			continue;
		if ((p->z.flags & Z_HOLD) && !p->held && since(now, p->t0) >= HOLD_MS) {
			p->held = true;
			p->live = false;
			hw_buzz(20);
			dirty = true;
			if (p->z.id < OWN_BACK && ui_top()->hold)
				ui_top()->hold(ui_top(), p->z.id, p->z.arg);
			else if (p->z.id == OWN_APPS_HOLD && apps_hook)
				apps_hook();
		}
		if ((p->z.flags & Z_REPEAT) && since(now, p->t0) >= 400u && now - p->trep >= 80u) {
			p->rep = true;
			p->trep = now;
			tapped(&p->z);
		}
	}
}

// ---- The body -----------------------------------------------------------------------------------------------------
static int cur_y;
#define NO_CARD INT_MIN
static int card_y = NO_CARD;		// where the card being drawn began: over the top of the glass, when it is scrolled that far
static bool card_first;

int ui_y(void) { return cur_y; }
void ui_space(int h)
{
	ui_cut(cur_y);
	cur_y += h;
}

bool ui_visible(int y, int h)
{
	int x0, y0, w, hh;
	d_clip_get(&x0, &y0, &w, &hh);
	return y < y0 + hh && y + h > y0;
}

void ui_head(const char *s)
{
	ui_cut(cur_y + 8);
	cur_y += 22;
	if (ui_visible(cur_y, f24.line))
		d_text_fit(&f24, UI_SIDE + 14, cur_y, UI_W - 28, s, th.dim);
	cur_y += f24.line + 6;
	glued = true;			// it isn't the last thing in a piece: it goes with what it is over
}

// A paragraph may be cut between two of its lines, but not so that one of them is alone
static void lines_cut(int y, int h, int line)
{
	for (int i = 2; i * line <= h - 2 * line; i++)
		ui_cut(y + i * line);
}

void ui_note(const char *s)
{
	ui_cut(cur_y);
	cur_y += 8;
	int h = d_wrap(&f24, UI_SIDE + 14, cur_y, UI_W - 28, s, th.dim, 0, false, true);
	lines_cut(cur_y, h, f24.line);
	cur_y += h + 6;
}

void ui_para(const char *s)
{
	ui_cut(cur_y);
	int h = d_wrap(&f28, UI_SIDE + 14, cur_y, UI_W - 28, s, th.fg, 0, false, true);
	lines_cut(cur_y, h, f28.line);
	cur_y += h + 10;
}

void ui_card(void)
{
	card_y = cur_y;
	card_first = true;
}

void ui_corners(int x, int y, int w, int h, int r, uint16_t behind)
{
	for (int j = 0; j < r; j++) {
		float dy = (float)r - (float)j - 0.5f, in = sqrtf((float)(r * r) - dy * dy), gap = (float)r - in;
		int n = (int)gap;
		int a = (int)((gap - (float)n) * 32.0f);
		for (int k = 0; k < 2; k++) {
			int yy = k ? y + h - 1 - j : y + j;
			d_fill(x, yy, n, 1, behind);
			d_fill(x + w - n, yy, n, 1, behind);
			d_tint(x + n, yy, 1, 1, behind, a);
			d_tint(x + w - n - 1, yy, 1, 1, behind, a);
		}
	}
}

void ui_bar(int x, int y, int w, int h, int pct, uint16_t c)
{
	d_round(x, y, w, h, h / 2, d_mix(th.line, th.dim, 6));
	if (pct > 0)
		d_round(x, y, w * pct / 100 > h ? w * pct / 100 : h, h, h / 2, c);
}

void ui_card_end(void)
{
	if (card_y != NO_CARD && cur_y > card_y) {
		int y0 = card_y, y1 = cur_y;
		if (at_cut(y0, y1) && piece == 0)	// it goes on in the other half: each has a whole card's corners
			y1 = book.cut;
		else if (at_cut(y0, y1))
			y0 = book.cut;
		ui_corners(UI_SIDE, y0, UI_W, y1 - y0, 20, th.bg);
	}
	card_y = NO_CARD;
}

void ui_plate(int y, int h, uint16_t c)
{
	int y0 = y, y1 = y + h;
	if (at_cut(y0, y1) && piece == 0)
		y1 = book.cut;
	else if (at_cut(y0, y1))
		y0 = book.cut;
	d_round(UI_SIDE, y0, UI_W, y1 - y0, 20, c);
}

int ui_text(const font_t *f, int x, int y, int w, const char *s, uint16_t c)
{
	if (d_way != D_UP && f == &f28 && d_textw(f, s) > w) {
		y += (f28.line - f24.line + 1) / 2;
		f = &f24;
	}
	return d_text_fit(f, x, y, w, s, c);
}

static void chevron(int x, int cy, uint16_t c)
{
	d_line((float)x, (float)cy - 10, (float)x + 10, (float)cy, 3.4f, c);
	d_line((float)x + 10, (float)cy, (float)x, (float)cy + 10, 3.4f, c);
}

static void switch_at(int x, int cy, bool on, bool off)
{
	d_round(x, cy - 22, 78, 44, 22, on ? (off ? th.dim : th.acc) : d_mix(th.line, th.dim, 10));
	d_disc((float)(on ? x + 55 : x + 23), (float)cy, 17, on ? th.accfg : th.card);
}

void ui_row(int id, int arg, const row_t *r)
{
	bool alone = card_y == NO_CARD;
	ui_cut(cur_y);
	if (alone)
		ui_card();
	int h = r->sub && r->sub[0] ? 108 : 88, y = cur_y;
	bool still = (r->flags & (R_STILL | R_OFF)) != 0, down = !still && ui_down(id, arg);
	if (ui_visible(y, h)) {
		int x = UI_SIDE, right = UI_SIDE + UI_W - 20;
		uint16_t fg = r->flags & R_OFF ? th.dim : r->flags & R_WARN ? th.warn : th.fg;
		d_fill(x, y, UI_W, h, down ? th.press : th.card);
		int tx = x + 22;
		if (r->icon && r->icon != IC_NONE) {
			d_icon(r->icon, 48, x + 16, y + (h - 48) / 2, r->flags & R_OFF ? th.dim : r->color ? r->color : th_night ? th.fg :
			       th.acc);
			tx = x + 80;
		}
		if (!card_first && !at_cut(y - 1, y + 1))
			d_fill(tx, y, x + UI_W - tx, 2, th.line);
		if (r->flags & R_SWITCH) {
			switch_at(right - 78, y + h / 2, (r->flags & R_ON) != 0, (r->flags & R_OFF) != 0);
			right -= 78 + 14;
		} else if (r->flags & R_CHECK) {
			d_icon(IC_CHECK, 48, right - 44, y + (h - 48) / 2, th_night ? th.fg : th.acc);
			right -= 44 + 10;
		} else if (r->flags & R_NEXT) {
			chevron(right - 12, y + h / 2, th.dim);
			right -= 12 + (r->flags & R_BADGE ? 28 : 16);	// (the plate is wider than its text)
		}
		int ly = r->sub && r->sub[0] ? y + 16 : y + (h - f28.line) / 2;
		const font_t *lf = r->flags & R_STRONG ? &f34b : &f28;
		if (lf == &f34b)
			ly = r->sub && r->sub[0] ? y + 10 : y + (h - f34b.line) / 2;
		int lw = d_textw(lf, r->label ? r->label : ""), room = right - tx;
		if (r->value && r->value[0]) {
			int vw = d_textw(&f28, r->value), vmax = room - (lw < room / 2 ? lw : room / 2) - 18;
			if (vw > vmax && d_way != D_UP && !(r->flags & R_BADGE)) {	// (a narrower column: smaller letters first)
				if (lf == &f28 && lw > room / 2)
					lw = d_textw(&f24, r->label);
				vmax = room - (lw < room * 3 / 5 ? lw : room * 3 / 5) - 18;
				vw = d_textw(&f24, r->value);
			}
			if (vw > vmax)
				vw = vmax;
			int vy = y + (h - f28.line) / 2;
			if (r->sub && r->sub[0])
				vy = y + 16;
			if (r->flags & R_BADGE) {
				d_round(right - vw - 14, vy - 3, vw + 28 > 44 ? vw + 28 : 44, f28.line + 6, 21, th.acc);
				d_text_fit(&f28, right - vw, vy, vw, r->value, th.accfg);
			} else {
				ui_text(&f28, right - vw, vy, vw, r->value, r->flags & R_WARN ? th.warn : th.dim);
			}
			room -= vw + 18;
		}
		ui_text(lf, tx, ly, room, r->label ? r->label : "", fg);
		if (r->sub && r->sub[0])
			d_text_fit(&f24, tx, y + 58, right - tx + (d_way == D_UP ? 0 : r->flags & R_NEXT ? 24 : r->flags & (R_SWITCH | R_CHECK) ? 0 : 8),
				   r->sub, th.dim);	// (sideways a little further: under the chevron, nearer to the edge)
		if (!still)
			ui_zone(id, arg, x, y, UI_W, h, r->flags & R_HOLD ? Z_HOLD : 0);
	}
	card_first = false;
	cur_y += h;
	if (alone) {
		ui_card_end();
		cur_y += 10;
	}
}

void ui_slider(int id, const char *label, const char *value, int v, int lo, int hi)
{
	bool alone = card_y == NO_CARD;
	ui_cut(cur_y);
	if (alone)
		ui_card();
	int h = 118, y = cur_y, x = UI_SIDE;
	if (ui_visible(y, h)) {
		d_fill(x, y, UI_W, h, th.card);
		if (!card_first && !at_cut(y - 1, y + 1))
			d_fill(x + 22, y, UI_W - 22, 2, th.line);
		d_text(&f28, x + 22, y + 14, label, th.fg);
		d_text_r(&f28, x + UI_W - 22, y + 14, value, th.dim);
		int sx = x + 40, sw = UI_W - 80, cy = y + 82, at = hi > lo ? (int)((int64_t)(v - lo) * sw / (hi - lo)) : 0;
		d_round(sx - 5, cy - 5, sw + 10, 10, 5, d_mix(th.line, th.dim, 8));
		d_round(sx - 5, cy - 5, at + 10, 10, 5, th_night ? th.fg : th.acc);
		d_disc((float)(sx + at), (float)cy, ui_down(id, 0) ? 23 : 19, th_night ? th.fg : th.acc);
		zone_t *z = zone_add(id, 0, x, y + 48, UI_W, 70, Z_SLIDE);
		if (z) {
			z->lo = lo;
			z->hi = hi;
			z->v = v;
			z->sx = (int16_t)(sx + d_shifted());
			z->sw = (int16_t)sw;
		}
	}
	card_first = false;
	cur_y += h;
	if (alone) {
		ui_card_end();
		cur_y += 10;
	}
}

void ui_button(int id, int arg, int x, int y, int w, int h, int icon, const char *label, int kind, bool off)
{
	bool down = !off && ui_down(id, arg);
	uint16_t bg = kind == B_MAIN ? th.acc : kind == B_WARN ? th.warn : kind == B_BAR ? th.bar : th.card;
	uint16_t fg = kind == B_MAIN || kind == B_WARN ? th.accfg : kind == B_BAR ? th.barfg : th.fg;
	if (off) {
		bg = th.panel;
		fg = th.dim;
	} else if (down) {
		bg = kind == B_PLAIN ? th.press : d_mix(bg, th.bg, 9);
	}
	d_round(x, y, w, h, h < 72 ? h / 2 : 22, bg);
	if (kind == B_PLAIN)
		d_frame(x, y, w, h, h < 72 ? h / 2 : 22, 2, th.line);
	const font_t *f = &f28;
	int tw = label ? d_textw(f, label) : 0, iw = icon && icon != IC_NONE ? 48 : 0, gap = iw && tw ? 10 : 0;
	if (iw + gap + tw > w - 16) {	// a tight one: smaller letters, then no icon
		f = &f24;
		tw = d_textw(f, label ? label : "");
		if (iw + gap + tw > w - 12 && tw)
			iw = gap = 0;
	}
	int at = x + (w - iw - gap - tw) / 2;
	if (iw)
		d_icon(icon, 48, at, y + (h - 48) / 2, fg);
	if (tw)
		d_text_fit(f, at + iw + gap, y + (h - f->line) / 2, x + w - 6 - at - iw - gap, label, fg);
	if (!off)
		ui_zone(id, arg, x, y, w, h, 0);
}

void ui_buttons(int id0, const char *const *labels, const uint8_t *icons, int n, int main_one)
{
	int gap = 12, w = (UI_W - gap * (n - 1)) / n;
	ui_cut(cur_y);
	for (int i = 0; i < n; i++)
		ui_button(id0 + i, 0, UI_SIDE + i * (w + gap), cur_y, w, 84, icons ? icons[i] : IC_NONE, labels[i],
			  i == main_one ? B_MAIN : B_PLAIN, false);
	cur_y += 84 + 14;
}

void ui_fact(int x, int y, int w, const char *name, const char *value, uint16_t c)
{
	d_text_fit(&f24, x, y, w, name, th.dim);
	d_text_fit(d_textw(&f44b, value) <= w ? &f44b : &f34b, x, y + f24.line - 4, w, value, c);
}

void ui_icon_button(int id, int x, int y, int size, int icon, bool lit)
{
	float r = (float)size / 2;
	bool down = ui_down(id, 0);
	d_disc((float)x + r, (float)y + r + 2, r + 2, d_mix(th.card, 0, 14));
	d_disc((float)x + r, (float)y + r, r, lit ? th.acc : down ? th.press : th.card);
	d_icon(icon, 48, x + (size - 48) / 2, y + (size - 48) / 2, lit ? th.accfg : th.fg);
	ui_zone(id, 0, x - 6, y - 6, size + 12, size + 12, 0);
}

// ---- Over everything ----------------------------------------------------------------------------------------------
void ui_toast(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(toast, sizeof(toast), fmt, ap);
	va_end(ap);
	toast_ms = hw_ms();
	dirty = true;
}

void ui_banner(int icon, const char *title, const char *text, void (*cb)(void))
{
	banner.on = true;
	banner.ms = hw_ms();
	banner.icon = icon;
	snprintf(banner.title, sizeof(banner.title), "%s", title);
	snprintf(banner.text, sizeof(banner.text), "%s", text);
	banner.tapped = cb;
	dirty = true;
}

static void sheet_up(int kind, const char *title, const char *note)
{
	drop_fingers();
	if (!sheet.kind)
		mark_keep(-1);
	mark_new();
	memset(&sheet, 0, sizeof(sheet));
	sheet.kind = (uint8_t)kind;
	snprintf(sheet.title, sizeof(sheet.title), "%s", title ? title : "");
	snprintf(sheet.note, sizeof(sheet.note), "%s", note ? note : "");
	dirty = true;
}

void ui_menu(const char *title, const char *note, const mitem_t *it, int n, void (*cb)(int, void *), void *ctx)
{
	// the items may be the sheet's own text (a menu that opens another): copied out before it is cleared
	static char label[MENU_MAX][56], sub[MENU_MAX][72];
	if (n > MENU_MAX)
		n = MENU_MAX;
	for (int i = 0; i < n; i++) {
		snprintf(label[i], sizeof(label[i]), "%s", it[i].label ? it[i].label : "");
		snprintf(sub[i], sizeof(sub[i]), "%s", it[i].sub ? it[i].sub : "");
	}
	sheet_up(SH_MENU, title, note);
	memcpy(sheet.label, label, sizeof(label));
	memcpy(sheet.sub, sub, sizeof(sub));
	for (int i = 0; i < n; i++) {
		sheet.icon[i] = it[i].icon;
		sheet.flags[i] = it[i].flags;
	}
	sheet.n = n;
	sheet.pick = cb;
	sheet.ctx = ctx;
}

void ui_confirm(const char *text, const char *yes, bool warn, void (*cb)(void *), void *ctx)
{
	sheet_up(SH_CONFIRM, "", text);
	snprintf(sheet.yes, sizeof(sheet.yes), "%s", yes);
	sheet.warn = warn;
	sheet.ok = cb;
	sheet.ctx = ctx;
}

void ui_tell(const char *title, const char *text) { sheet_up(SH_TELL, title, text); }
bool ui_sheet_up(void) { return sheet.kind != SH_NONE; }
const char *ui_toast_text(void) { return toast; }

void ui_sheet_close(void)
{
	sheet_gone();
	drop_fingers();
	dirty = true;
}

static void draw_sheet(void)
{
	nzone = 0;			// nothing under it can be pressed
	part_now = P_SHEET;
	d_noclip();
	d_tint(0, 0, D_W, D_H, 0, 17);
	ui_zone(OWN_SHEET_OUT, 0, 0, 0, D_W, D_H, 0);
	// held sideways there is more width than a list needs and less height: a long one goes in two columns, the rest in the middle.
	// Where a line parts it in two halves or nearly, each of them is a column
	const bool wide = D_W > D_H;
	const int cols = wide && sheet.n > 3 ? 2 : 1;
	int rows = (sheet.n + cols - 1) / cols, parted = 0;
	for (int i = 1; i < sheet.n && cols > 1; i++)
		if (sheet.flags[i] & MI_LINE)
			parted = parted ? -1 : i;	// (one line only)
	parted = parted > 0 && abs(sheet.n - 2 * parted) < 3 ? parted : 0;
	if (parted)
		rows = parted > sheet.n - parted ? parted : sheet.n - parted;
	const int sw = !wide ? D_W : cols > 1 ? D_W - 2 * UI_HOLE_END : 680, sx = (D_W - sw) / 2, cw = sw / cols;
	int pad = 26, w = sw - 2 * pad;
	int th_ = sheet.title[0] ? f34b.line + 12 : 0;
	const font_t *nf = sheet.kind == SH_MENU ? &f24 : &f28;
	int nh = sheet.note[0] ? d_wrap(nf, 0, 0, w, sheet.note, 0, 0, false, false) + 14 : 0;
	// how tall each is, one line or two: what is beside each other is as tall as the taller of them, unless the two columns are apart
	const int one = wide ? 78 : 84, two = wide ? 94 : 104, head_at = wide ? 26 : 34;
	int list = 0, tall[2][MENU_MAX];
	for (int c = 0; c < cols; c++) {
		int sum = 0;
		for (int r = 0; r < rows; r++) {
			const int i = (parted ? c * parted : c * rows) + r, other = c ? r : rows + r;
			tall[c][r] = parted && (c ? i >= sheet.n : r >= parted) ? 0 : (i < sheet.n && sheet.sub[i][0]) ||
				(!parted && cols > 1 && other < sheet.n && sheet.sub[other][0]) ? two : one;
			sum += tall[c][r];
		}
		list = sum > list ? sum : list;
	}
	int foot = sheet.kind != SH_MENU ? 84 + 44 : wide ? 12 : 34;
	int head = head_at + th_ + nh, max = D_H - UI_STATUS - (wide ? 4 : 40);
	sheet.content = list;
	sheet.view = list < max - head - foot ? list : max - head - foot;
	if (sheet.scroll > (float)(list - sheet.view))	// (it has been turned: there is less of it to move)
		sheet.scroll = (float)(list - sheet.view);
	int h = head + sheet.view + foot, y = D_H - h;
	d_round(sx, y, sw, h + 40, 34, th.bg);
	d_round(D_W / 2 - 32, y + 12, 64, 6, 3, th.line);
	ui_zone(OWN_NOTHING, 0, sx, y, sw, h, 0);	// the sheet itself: a tap on it does nothing
	int yy = y + head_at;
	if (sheet.title[0]) {
		d_text_fit(&f34b, sx + pad, yy, w, sheet.title, th.fg);
		yy += th_;
	}
	if (sheet.note[0]) {
		d_wrap(nf, sx + pad, yy, w, sheet.note, sheet.kind == SH_MENU ? th.dim : th.fg, 0, false, true);
		yy += nh;
	}
	if (sheet.kind == SH_MENU) {
		d_clip(sx, yy, sw, sheet.view);
		for (int c = 0; c < cols; c++) {
			int ry = yy - (int)sheet.scroll;
			for (int r = 0; r < rows; ry += tall[c][r++]) {
				const int i = (parted ? c * parted : c * rows) + r, rh = tall[c][r], x = sx + c * cw;
				if (i >= sheet.n || !rh || !ui_visible(ry, rh))
					continue;
				bool off = sheet.flags[i] & MI_OFF;
				uint16_t col = off ? th.dim : sheet.flags[i] & MI_WARN ? th.warn : th.fg;
				if (sheet.flags[i] & MI_LINE && !(parted && i == parted))
					d_fill(x + pad, ry, cw - 2 * pad, 2, th.line);
				if (!off && ui_down(OWN_SHEET, i))
					d_round(x + 12, ry + 3, cw - 24, rh - 6, 18, th.press);
				int tx = x + pad;
				if (sheet.icon[i] && sheet.icon[i] != IC_NONE) {
					d_icon(sheet.icon[i], 48, x + pad, ry + (rh - 48) / 2, off ? th.dim : sheet.flags[i] & MI_WARN ? th.warn :
					       th_night ? th.fg : th.acc);
					tx += 64;
				}
				int rw = x + cw - pad - tx;
				if (sheet.flags[i] & MI_ON) {
					d_icon(IC_CHECK, 48, x + cw - pad - 48, ry + (rh - 48) / 2, th_night ? th.fg : th.acc);
					rw -= 56;
				}
				d_text_fit(&f28, tx, sheet.sub[i][0] ? ry + (rh - 104) / 2 + 16 : ry + (rh - f28.line) / 2, rw, sheet.label[i], col);
				if (sheet.sub[i][0])
					d_text_fit(&f24, tx, ry + (rh - 104) / 2 + 54, rw, sheet.sub[i], th.dim);
				if (!off)
					ui_zone(OWN_SHEET, i, x, ry, cw, rh, 0);
			}
		}
		if (parted)			// ... and the line is between them
			d_fill(sx + cw - 1, yy + 14, 2, sheet.view - 28, th.line);
		d_noclip();
		if (sheet.content > sheet.view) {	// there is more of it: where this is in it
			int bh = sheet.view * sheet.view / sheet.content;
			int by = yy + (int)(sheet.scroll * (float)(sheet.view - bh) / (float)(sheet.content - sheet.view));
			d_round(sx + sw - 10, by, 5, bh, 2, th.dim);
		}
		return;
	}
	int by = D_H - foot + 10;
	if (sheet.kind == SH_TELL) {
		ui_button(OWN_NO, 0, sx + pad, by, w, 84, IC_NONE, "OK", B_MAIN, false);
		return;
	}
	int bw = (w - 14) / 2;
	ui_button(OWN_NO, 0, sx + pad, by, bw, 84, IC_NONE, "Cancel", B_PLAIN, false);
	ui_button(OWN_YES, 0, sx + pad + bw + 14, by, bw, 84, IC_NONE, sheet.yes, sheet.warn ? B_WARN : B_MAIN, false);
}

static void draw_banner(void)
{
	part_now = P_OVER;
	int w = LCD_W - 28, x = (D_W - w) / 2, y = UI_STATUS + 6, h = 112;
	d_round_tint(x - 3, y, w + 6, h + 6, 26, 0, 9);
	d_round(x, y, w, h, 24, ui_down(OWN_BANNER, 0) ? th.press : th.card);
	d_frame(x, y, w, h, 24, 2, th_night ? th.fg : th.acc);
	d_icon(banner.icon, 48, x + 20, y + 32, th_night ? th.fg : th.acc);
	d_text_fit(&f28, x + 84, y + 14, w - 104, banner.title, th.fg);
	d_text_fit(&f24, x + 84, y + 58, w - 104, banner.text, th.dim);
	ui_zone(OWN_BANNER, 0, x, y, w, h, 0);
}

static void draw_toast(int bottom)
{
	int w = d_textw(&f28, toast), max = LCD_W - 80, bx, by, bw, bh;
	ui_body(&bx, &by, &bw, &bh);
	int tw = w < max ? w : max, h = d_wrap(&f28, 0, 0, tw, toast, 0, 3, true, false);
	int x = bx + (bw - tw) / 2, y = bottom - h - 44;
	d_round(x - 26, y, tw + 52, h + 28, 26, th_night ? th.acc : th.bar);
	d_wrap(&f28, x, y + 14, tw, toast, th_night ? th.accfg : th.barfg, 3, true, true);
	ui_zone(OWN_TOAST, 0, x - 26, y, tw + 52, h + 28, 0);
}

#define APPS_W 84			// the button at the left of an app's tabs that goes to the apps
static void draw_tabs(void)
{
	int badge[TAB_N] = { 0 };
	part_now = P_TABS;
	if (app->badges)
		app->badges(badge);
	// upright they are along the foot of the screen; sideways they stay at the radio's own foot, one under the other,
	// the apps' button first
	const bool side = d_way != D_UP;
	const int n = app->n, cells = n + (app->apps ? 1 : 0);
	const int x0 = d_way == D_LEFT ? D_W - UI_RAIL : 0, tall = side ? (D_H - UI_STATUS) / cells : UI_TABS;
	int y = side ? UI_STATUS - 2 : LCD_H - UI_TABS, left = 0, room = LCD_W, words = 0;
	// (six under one another beside the screen: smaller icons, or each name would stand on the next one's)
	const bool tight = tall < 90;
	const int icon = tight ? 32 : 48, icon_y = tight ? 8 : 10, name_y = tight ? 44 : 62, plate_y = tight ? 4 : 8, plate_h = tight ? 40 : 52;
	if (side)
		d_fill(x0, UI_STATUS, UI_RAIL, D_H - UI_STATUS, th.bar);
	else
		d_fill(0, y, LCD_W, UI_TABS, th.bar);
	if (app->apps) {
		const int ax = side ? x0 : 0, aw = side ? UI_RAIL : APPS_W, acx = ax + aw / 2;
		if (ui_down(OWN_APPS, 0))
			d_round(acx - 36, y + plate_y, 72, plate_h, plate_h / 2, d_mix(th.bar, th.barfg, 6));
		d_icon(IC_APPS, icon, acx - icon / 2, y + icon_y, th.bardim);
		d_text_c(&f24, acx, y + name_y, "Apps", th.bardim);
		if (side)
			d_fill(x0 + 16, y + tall - 1, UI_RAIL - 32, 2, d_mix(th.bar, th.barfg, 6));
		else
			d_fill(APPS_W - 1, y + 16, 2, UI_TABS - 32, d_mix(th.bar, th.barfg, 6));
		ui_zone(OWN_APPS, 0, ax, y, aw, tall, 0);
		left = APPS_W;
		room = LCD_W - APPS_W;
		// each tab as wide as its name and its share of what is over: five names don't fit five equal parts
		for (int i = 0; i < n; i++)
			words += d_textw(&f24, app->tabs[i].name);
		if (side)
			y += tall;
	}
	for (int i = 0, x = left; i < n; i++) {
		int w = side ? UI_RAIL : app->apps ? d_textw(&f24, app->tabs[i].name) + (room - words) / n : LCD_W / n;
		if (side)
			x = x0;
		else if (!app->apps)
			x = i * LCD_W / n;
		else if (i == n - 1)
			w = LCD_W - x;
		int cx = x + w / 2, pill = w < 92 ? w - 8 : 84;
		bool on = i == tab, down = ui_down(OWN_TAB, i);
		if (on || down)
			d_round(cx - pill / 2, y + plate_y, pill, plate_h, plate_h / 2,
				on ? (th_night ? th.acc : RGB(0, 110, 70)) : d_mix(th.bar, th.barfg, 6));
		d_icon(app->tabs[i].icon, icon, cx - icon / 2, y + icon_y, on ? th.accfg : th.barfg);
		d_text_c(&f24, cx, y + name_y, app->tabs[i].name, on ? th.barfg : th.bardim);
		if (badge[i]) {
			char b[8];
			snprintf(b, sizeof(b), "%d", badge[i] > 99 ? 99 : badge[i]);
			int bw = d_textw(&f24, b) + 16, bx = cx + 12, edge = (side ? x0 + UI_RAIL : LCD_W) - 8;
			bw = bw < 32 ? 32 : bw;
			bx = bx + bw > edge ? edge - bw : bx;		// (the last tab's is whole too)
			d_round(bx, y + 4, bw, 32, 16, th_night ? th.warn : RGB(255, 200, 40));
			d_text_c(&f24, bx + bw / 2, y + 4, b, RGB(20, 20, 20));
		}
		ui_zone(OWN_TAB, i, x, y, w, tall, 0);
		if (side)
			y += tall;
		else
			x += w;
	}
}

static void draw_title(scr_t *s)
{
	int from, y, w, h;
	part_now = P_TITLE;
	ui_body(&from, &y, &w, &h);
	// (lower when it is held sideways, so what is pressed in it goes on up into the bar over it)
	const int at = UI_STATUS + (d_way == D_UP ? 16 : 7), press = d_way == D_UP ? UI_STATUS : 0;
	d_fill(from, UI_STATUS, w, UI_TITLE, th.bar);
	int x = from + 26, right = from + w - 16;
	if (depth > 1) {
		if (ui_down(OWN_BACK, 0))
			d_disc((float)from + 44, (float)at + 24, d_way == D_UP ? 34 : 30, d_mix(th.bar, th.barfg, 6));
		d_icon(IC_BACK, 48, from + 18, at, th.barfg);
		ui_zone(OWN_BACK, 0, from, press, 92, UI_BODY_Y - press, 0);
		x = from + 80;
	}
	for (int i = 0; i < 2; i++) {
		if (!s->act[i] || s->act[i] == IC_NONE)
			continue;
		right -= 64;
		if (ui_down(UI_ACT0 + i, 0))
			d_disc((float)right + 32, (float)at + 24, d_way == D_UP ? 34 : 30, d_mix(th.bar, th.barfg, 6));
		d_icon(s->act[i], 48, right + 8, at, th.barfg);
		ui_zone(UI_ACT0 + i, 0, right - 6, press, 76, UI_BODY_Y - press, 0);
		right -= 8;
	}
	d_text_fit(&f34b, x, at, right - x - 8, s->title ? s->title : "", th.barfg);
}

// ---- With a keyboard on ---------------------------------------------------------------------------------------------
// One of the zones is marked. It is kept by what it is (id, arg), not by where it was in the list of them: the page is
// drawn anew at every change, and may have moved. A finger on the glass hides it; the next key shows it again
static struct {
	bool on;			// the last thing that was used was a key, not a finger: it shows
	bool fresh;			// another page or sheet is up: the first thing on it, once it has been drawn
	int id;				// -1: nothing
	int32_t arg;
	int x, y, w, h;			// where that was the last time
	uint8_t part;
} mark = { .id = -1 };
static struct { int id; int32_t arg; } marks[sizeof(stack) / sizeof(stack[0]) + 1];	// what was marked on a page when another
					// came over it; the last of them: on the one that has a sheet over it
#define UNDER_SHEET ((int)(sizeof(stack) / sizeof(stack[0])))
static struct { const scr_t *of; int id; int v; } slid;	// a slider that an arrow is moving, on that page
static uint16_t woke_by;		// the key that woke the screen: that is all it does, until it has come up

static void mark_new(void)
{
	mark.id = -1;
	mark.fresh = true;
}
static void mark_keep(int at)
{
	at = at < 0 ? UNDER_SHEET : at;
	marks[at].id = mark.id;
	marks[at].arg = mark.arg;
}
static void mark_back(int at)
{
	at = at < 0 ? UNDER_SHEET : at;
	mark.id = marks[at].id;
	mark.arg = marks[at].arg;
	mark.fresh = mark.id < 0;
}
static void sheet_gone(void)
{
	if (sheet.kind)
		mark_back(-1);
	sheet.kind = SH_NONE;
}
static void mark_hide(void)
{
	if (mark.on)
		dirty = true;
	mark.on = false;
}
bool ui_marked(void) { return mark.on && mark.id >= 0; }
void ui_mark(int id, int arg)
{
	mark.id = id;
	mark.arg = arg;
	mark.fresh = false;
	dirty = true;
}
void ui_unmark(void) { ui_mark(-1, 0); }

static bool can_mark(const zone_t *z)
{
	return z->id != OWN_APPS_HOLD && z->id != OWN_NOTHING && z->id != OWN_SHEET_OUT && z->id != OWN_TOAST && !(z->flags & Z_DEAD);
}
static int zone_of(int id, int32_t arg)
{
	for (int i = nzone - 1; i >= 0 && id >= 0; i--)
		if (zones[i].id == id && zones[i].arg == arg && can_mark(&zones[i]))
			return i;
	return -1;
}
static void mark_zone(int i)
{
	const zone_t *z = &zones[i];
	mark.id = z->id;
	mark.arg = z->arg;
	mark.x = z->x;
	mark.y = z->y;
	mark.w = z->w;
	mark.h = z->h;
	mark.part = z->part;
	mark.fresh = false;
}
static int first_in(int part)
{
	for (int i = 0; i < nzone; i++)
		if (zones[i].part == part && can_mark(&zones[i]))
			return i;
	return -1;
}
// Where it begins: on a sheet the choice that is made now, or the answer that does no harm; on a page the first thing there is
static int mark_first(void)
{
	if (sheet.kind == SH_MENU)
		for (int i = 0; i < nzone; i++)
			if (zones[i].id == OWN_SHEET && sheet.flags[zones[i].arg] & MI_ON)
				return i;
	if (sheet.kind == SH_CONFIRM && !sheet.warn)
		return zone_of(OWN_YES, 0);
	if (sheet.kind)
		return first_in(P_SHEET);
	int i = first_in(P_PAGE);
	i = i >= 0 ? i : first_in(P_RIGHT);
	return i >= 0 ? i : first_in(P_FOOT);
}
static bool arrows_own(void) { return !sheet.kind && ui_top()->flags & SCR_ARROWS; }
static void mark_find(void)		// it has been drawn: where what is marked is now
{
	if (!mark.on)
		return;
	int i = zone_of(mark.id, mark.arg);
	if (i < 0 && mark.id >= 0) {	// it is gone: what is nearest to where it was
		long best = LONG_MAX;
		for (int k = 0; k < nzone && !arrows_own(); k++) {
			const zone_t *z = &zones[k];
			const long dx = z->x + z->w / 2 - mark.x - mark.w / 2, dy = z->y + z->h / 2 - mark.y - mark.h / 2;
			const long d = dx * dx + dy * dy + (z->part == mark.part ? 0 : 4000000L);
			if (can_mark(z) && d < best) {
				best = d;
				i = k;
			}
		}
		if (i < 0) {
			mark.id = -1;
			mark.fresh = !arrows_own();
		}
	}
	if (i < 0 && mark.fresh && !arrows_own())
		i = mark_first();
	if (i >= 0)
		mark_zone(i);
}
static void draw_mark(void)		// two lines round it, a dark one and a light one: it shows on anything
{
	const bool bar = mark.part == P_TABS || mark.part == P_TITLE;
	const int least = mark.w < mark.h ? mark.w : mark.h, r = least / 2 < 22 ? least / 2 : 22;
	d_frame(mark.x + 1, mark.y + 1, mark.w - 2, mark.h - 2, r, 4, bar ? th.barfg : th.fg);
	if (least > 24)
		d_frame(mark.x + 5, mark.y + 5, mark.w - 10, mark.h - 10, r > 6 ? r - 4 : 2, 2, bar ? th.bar : th.bg);
}

// The nearest zone that way from what is marked, in these parts of the screen (1 << P_*). beside: only what is level with it
enum { TO_UP, TO_DOWN, TO_LEFT, TO_RIGHT };
static int nearest(int to, int parts, bool beside)
{
	const bool lies = to >= TO_LEFT, back = to == TO_UP || to == TO_LEFT;
	const int a0 = lies ? mark.x : mark.y, a1 = a0 + (lies ? mark.w : mark.h);	// along the way there
	const int c0 = lies ? mark.y : mark.x, c1 = c0 + (lies ? mark.h : mark.w);	// ... and across it
	int found = -1;
	long best = LONG_MAX;
	for (int i = 0; i < nzone; i++) {
		const zone_t *z = &zones[i];
		if (!(parts >> z->part & 1) || !can_mark(z) || (z->id == mark.id && z->arg == mark.arg))
			continue;
		const int b0 = lies ? z->x : z->y, b1 = b0 + (lies ? z->w : z->h), d0 = lies ? z->y : z->x, d1 = d0 + (lies ? z->h : z->w);
		// it begins past the middle of this one, and its own middle is farther than this one's
		if (back ? b1 > (a0 + a1) / 2 || b0 + b1 >= a0 + a1 : b0 < (a0 + a1) / 2 || b0 + b1 <= a0 + a1)
			continue;
		const int far = back ? a0 - b1 : b0 - a1, off = d0 >= c1 ? d0 - c1 + 1 : c0 >= d1 ? c0 - d1 + 1 : 0;
		if (beside && off)
			continue;
		const long d = (far > 0 ? far : 0) * 6L + off * 18L + labs((long)d0 + d1 - c0 - c1) / 2;
		if (d < best) {
			best = d;
			found = i;
		}
	}
	return found;
}
static int end_of(int part, bool foot)	// the highest thing in that part of the screen, or the lowest: the first of a line of them
{
	int found = -1;
	for (int i = 0; i < nzone; i++)
		if (zones[i].part == part && can_mark(&zones[i]) &&
		    (found < 0 || (foot ? zones[i].y > zones[found].y + 8 : zones[i].y < zones[found].y - 8)))
			found = i;
	return found;
}

// The page, or the sheet's list, moved: that far down, or as far as it goes. False: it was there already
static bool page_to(float to)
{
	int room, content, x, y, w, h;
	float *p = scroll_of(&room, &content);
	if (!p)
		return false;
	const float was = *p;
	*p = to;
	scroll_clamp();
	if (!sheet.kind && booked()) {		// (held sideways only to where it may rest)
		ui_body(&x, &y, &w, &h);
		*p = book_rest(*p, h);
	}
	if (fabsf(*p - was) < 0.5f)
		return false;
	ui_redraw();
	return true;
}
// ... on, or back, by as little as shows something more of it
static bool page_on(int by)
{
	int room, content;
	const float *p = scroll_of(&room, &content);
	if (!p)
		return false;
	const float was = *p;
	float to = was + (float)(by * (sheet.kind ? 94 : 130));
	if (!sheet.kind && booked()) {
		int x, y, w, h;
		ui_body(&x, &y, &w, &h);
		to = by > 0 ? (float)book.most : 0;
		for (int i = -1; i < ncuts; i++) {
			const float r = i < 0 ? (float)book.next : (float)(cuts[i] - h);
			if (r < (float)book.next || r > (float)book.most)
				continue;
			if (by > 0 ? r > was + 0.5f && r < to : r < was - 0.5f && r > to)
				to = r;
		}
	}
	return page_to(to);
}

static void mark_go(int to)
{
	const int page = 1 << P_PAGE | 1 << P_RIGHT, all = page | 1 << P_FOOT, bars = 1 << P_TITLE | 1 << P_OVER, tabs = 1 << P_TABS;
	const bool lies = to >= TO_LEFT;
	int bx, by, bw, bh;
	float gone = 0;
	ui_body(&bx, &by, &bw, &bh);
	for (;;) {
		const int p = mark.part;
		int i = nearest(to, 1 << p, lies);
		if (i < 0 && !sheet.kind && lies) {	// the other half, then the tabs, whichever side they are at; and back from there
			i = nearest(to, p == P_TITLE ? tabs : all, false);
			i = i < 0 && p != P_TABS ? nearest(to, tabs, false) : i;
		} else if (i < 0 && !sheet.kind) {
			if (to == TO_DOWN)
				i = p == P_PAGE ? end_of(P_RIGHT, false) : 1 << p & bars ? nearest(to, all, false) : -1;
			else
				i = p == P_RIGHT ? end_of(P_PAGE, true) : p == P_FOOT || p == P_TABS ? nearest(to, page, false) : -1;
		}
		if (i >= 0) {
			mark_zone(i);
			return;
		}
		if (lies || (p == P_TABS && !sheet.kind) || (p == P_FOOT && to == TO_DOWN))
			break;
		// There is more of the page that way, or of the list: from where the mark is then. A stretch of it with nothing to
		// press is there to be read: it goes by no faster than that
		int room, content;
		const float *at = scroll_of(&room, &content), was = at ? *at : 0;
		const int id = mark.id, arg = mark.arg;
		if (!page_on(to == TO_DOWN ? 1 : -1))
			break;
		gone += fabsf(*at - was);
		if (mark.id != id || mark.arg != arg || gone > (float)bh * 0.6f)
			return;			// (or it has gone off the screen, and the nearest thing there is now is marked)
	}
	if (lies || sheet.kind)
		return;
	// the end of the page: what is under it, or the bar over it
	int i = nearest(to, to == TO_UP ? bars : mark.part != P_FOOT ? 1 << P_FOOT : 0, false);
	if (i < 0 && to == TO_DOWN && d_way == D_UP)
		i = nearest(to, tabs, false);
	if (i >= 0)
		mark_zone(i);
}
static void mark_along(int by)		// the next of them all, in the order they were drawn in
{
	int at = zone_of(mark.id, mark.arg);
	if (at < 0)
		at = by > 0 ? -1 : 0;
	for (int k = 1; k <= nzone; k++) {
		const int i = ((at + by * k) % nzone + nzone) % nzone;
		if (can_mark(&zones[i])) {
			mark_zone(i);
			return;
		}
	}
}
static void mark_page(int by)		// a page on, or back; by 2: to its end
{
	int x, y, w, h;
	ui_body(&x, &y, &w, &h);
	page_to(abs(by) > 1 ? (float)by * 1e6f : (sheet.kind ? sheet.scroll : ui_top()->scroll) + (float)(by * h) * 0.9f);
	int i = by < 0 ? mark_first() : end_of(sheet.kind ? P_SHEET : booked() ? P_RIGHT : P_PAGE, true);
	i = i >= 0 ? i : mark_first();
	if (i >= 0)
		mark_zone(i);
}

// Enter goes down on what is marked, and comes up again: a finger on the middle of it
static void enter_down(void)
{
	const int i = zone_of(mark.id, mark.arg);
	fing_t *p = &fing[ENTER];
	if (i < 0)
		return;
	memset(p, 0, sizeof(*p));
	p->on = p->live = true;
	p->own = OWN_ZONE_;
	p->z = zones[i];
	p->x0 = p->x = p->z.x + p->z.w / 2;
	p->y0 = p->y = p->z.y + p->z.h / 2;
	p->t0 = hw_ms();
	if (p->z.flags & Z_RAW && p->z.id < OWN_BACK && ui_top()->press)
		ui_top()->press(ui_top(), p->z.id, p->z.arg, true);
}
static void enter_up(void)
{
	fing_t *p = &fing[ENTER];
	if (!p->on)
		return;
	p->on = false;
	p->own = OWN_NONE_;
	if (p->z.id < 0 || p->z.flags & Z_SLIDE)
		return;
	if (p->z.flags & Z_RAW) {
		if (p->z.id < OWN_BACK && ui_top()->press)
			ui_top()->press(ui_top(), p->z.id, p->z.arg, false);
		return;
	}
	const int i = zone_of(p->z.id, p->z.arg);
	if (!p->live || p->rep || i < 0)
		return;
	const zone_t hit = zones[i];
	tapped(&hit);
}

static void arrow(int to)
{
	scr_t *s = ui_top();
	const int i = zone_of(mark.id, mark.arg);
	if (!mark.on || i < 0) {	// the first one only shows it
		mark.on = true;
		const int k = i >= 0 ? i : mark_first();
		if (k >= 0)
			mark_zone(k);
		else if (to == TO_DOWN || (to == TO_UP && s->scroll > 0))
			page_on(to == TO_DOWN ? 1 : -1);	// (nothing to press: a page to read)
		else if (first_in(P_TITLE) >= 0)
			mark_zone(first_in(P_TITLE));
		return;
	}
	const zone_t *z = &zones[i];
	if (z->flags & Z_SLIDE && to >= TO_LEFT) {
		const int step = z->hi - z->lo > 40 ? (z->hi - z->lo) / 20 : 1, v = z->v + (to == TO_LEFT ? -step : step);
		slid.of = s;
		slid.id = z->id;
		slid.v = v < z->lo ? z->lo : v > z->hi ? z->hi : v;
		if (s->slide)
			s->slide(s, slid.id, slid.v, false);
		return;
	}
	mark_go(to);
}

static void key(const hw_key_t *k)
{
	scr_t *s = ui_top();
	if (asleep) {			// any of them wakes it
		if (k->down && !k->again) {
			woke_by = k->key;
			ui_wake();
		}
		return;
	}
	if (woke_by && k->key == woke_by) {
		if (!k->down)
			woke_by = 0;
		return;
	}
	if (k->down)
		ui_wake();
	if (k->down && arrows_own())
		mark.on = true;		// (nothing is marked there unless the page has it so)
	// (one that comes up is told to the page under a sheet too: it may have gone down before that was there)
	const bool used = s->key && (!sheet.kind || !k->down) && s->key(s, k) && !sheet.kind;
	dirty |= !used || !k->again;	// (a map that an arrow moves isn't held up by its bars being drawn again)
	if (used)
		return;
	if (!k->down) {
		if (k->key == K_ENTER || k->key == ' ')
			enter_up();
		else if ((k->key == K_LEFT || k->key == K_RIGHT) && slid.of) {
			if (slid.of == s && s->slide)
				s->slide(s, slid.id, slid.v, true);
			slid.of = NULL;
		}
		return;
	}
	const bool tabs = !(s->flags & SCR_NOTABS);	// (where there are none for a finger there are none for a key)
	const int by = k->mods & KB_SHIFT ? -1 : 1;
	switch (k->key) {
	case KB_ESC:
		mark.on = true;
		if (sheet.kind)
			ui_sheet_close();
		else if (arrows_own() && ui_marked())
			ui_unmark();
		else
			go_back();
		break;
	case KB_TAB:
		mark.on = true;
		if (tabs && !sheet.kind)
			ui_tab((tab + by + app->n) % app->n);
		else
			mark_along(by);
		break;
	case KB_APPS:
		if (tabs && apps_hook) {
			mark.on = true;
			ui_sheet_close();
			apps_hook();
		}
		break;
	case K_UP: arrow(TO_UP); break;
	case K_DOWN: arrow(TO_DOWN); break;
	case K_LEFT: arrow(TO_LEFT); break;
	case K_RIGHT: arrow(TO_RIGHT); break;
	case KB_PGUP:
	case KB_PGDN:
		if (arrows_own())	// (there is one page of it)
			break;
		mark.on = true;
		mark_page(k->key == KB_PGDN ? 1 : -1);
		break;
	case KB_HOME:
	case KB_END:
		if (arrows_own())
			break;
		mark.on = true;
		mark_page(k->key == KB_END ? 2 : -2);
		break;
	case K_ENTER:
	case ' ':
		if (k->again)
			break;
		if (mark.on && zone_of(mark.id, mark.arg) >= 0) {
			enter_down();
			break;
		}
		mark.on = true;		// (what isn't seen to be marked isn't pressed: it is shown first)
		if (zone_of(mark.id, mark.arg) < 0 && mark_first() >= 0)
			mark_zone(mark_first());
		break;
	default:
		if (k->key >= KB_F1 && k->key < KB_F1 + app->n && tabs) {
			mark.on = true;
			ui_sheet_close();
			ui_tab(k->key - KB_F1);
		}
		break;
	}
}

static void keys(void)
{
	hw_key_t k;
	while (hw_key_next(&k))
		key(&k);
	if (mark.on && !hw_kb_there())
		mark_hide();
}

// The bars over and beside the page, in each of the frames the glass is sent from: which state of them it has. A page that
// moves is drawn again and again with nothing else changed, and what isn't drawn anew is time for the page
static uint32_t bars_now;
static struct { const uint16_t *frame; uint32_t has; } bars[4];
static bool bars_there(const uint16_t *frame, bool drawn)	// they are in that frame, as they are now; drawn: from here on
{
	int at = 0;
	for (int i = 0; i < 4; i++) {
		if (bars[i].frame == frame) {
			at = i;
			break;
		}
		if (bars_now - bars[i].has > bars_now - bars[at].has)
			at = i;			// (a frame that isn't in use any more)
	}
	const bool there = bars[at].frame == frame && bars[at].has == bars_now && hw_frame_keeps();
	if (drawn) {
		bars[at].frame = frame;
		bars[at].has = bars_now;
	}
	return there;
}

// The page of one that is held sideways: measured first, for where it is cut
static void draw_book(scr_t *s, int left, int top, int across, int low)
{
	const int h0 = low - top, h1 = h0 - s->foot_h;
	d_clip(0, 0, 0, 0);
	piece = -1;
	ncuts = 0;
	glued = false;
	cur_y = (began = 1 << 20) + HEAD;	// (far under the screen: none of it is on it)
	card_y = NO_CARD;
	s->draw(s);
	ui_card_end();
	s->content = cur_y - began + HEAD;
	nzone = 0;
	book_plan(s, h0, h1);
	if (s->scroll > (float)book.most)
		s->scroll = (float)book.most;
	const int by = (int)s->scroll;
	const bool moves = scroller >= 0 || vel != 0;
	book.rests = !moves && fabsf(book_rest(s->scroll, h0) - s->scroll) < 0.5f;
	const int free_ = !book.next ? book.free0 : by < book.next ? book.free0 - book.free0 * by / book.next : 0;
	const int end = s->content <= h0 ? s->content : by + h0 - free_;

	d_noclip();
	d_fill(left, top, across, h0, th.bg);
	for (piece = 0; piece < 2; piece++) {
		const int foot = top + (piece ? h1 : h0);
		part_now = piece ? P_RIGHT : P_PAGE;
		began = piece ? top + HEAD - end : top - by;
		book.cut = piece ? top + HEAD : top - by + end;
		const int from = piece && book.rests ? book.cut : top, to = !piece && book.cut < foot ? book.cut : foot;
		if (piece && end >= s->content)
			break;			// (all of it is in the first)
		d_shift(pane_x(piece) - UI_SIDE);
		d_clip(UI_SIDE - 7, from, UI_W + 14, to - from);
		cur_y = began + HEAD;
		card_y = NO_CARD;
		s->draw(s);
		ui_card_end();
	}
	piece = 0;
	if (s->foot_h) {			// at the foot of the right half, where the page ends
		part_now = P_FOOT;
		d_shift(pane_x(1) - UI_SIDE);
		const int wide = left + across - pane_x(1) + 7;
		d_clip(UI_SIDE - 7, low - s->foot_h, wide, s->foot_h);
		d_fill(UI_SIDE - 7, low - s->foot_h, wide, s->foot_h, th.panel);
		d_fill(UI_SIDE - 7, low - s->foot_h, wide, 2, th.line);
		s->foot(s, low - s->foot_h);
	}
	d_shift(0);
	if (book.most > 0 && moves) {
		const int bh = h0 * (h0 + h1) / (h0 + h1 + book.most), y = top + (h0 - bh) * by / book.most;
		d_round(pane_x(1) + UI_W + 4, y, 5, bh, 2, th.dim);
	}
}

static void redraw(bool all)
{
	dirty = dirty_task = dirty_page = false;
	scr_t *s = ui_top();
	piece = 0;
	face();
	if (s->ready)
		s->ready(s);
	all |= dirty;			// (something else of it has changed meanwhile)
	dirty = dirty_page = false;
	const uint16_t *const frame = hw_frame();
	d_noclip();
	nzone = 0;
	part_now = P_PAGE;
	int left, top, across, low;
	ui_body(&left, &top, &across, &low);
	low += top;
	int bottom = low - s->foot_h;
	bool plain = (s->flags & SCR_PLAIN) != 0;
	if (booked()) {
		draw_book(s, left, top, across, low);
		goto bars;
	}
	const bool wide = !plain && d_way != D_UP;	// (one column of it, that starts where the first of two would)
	const int from = wide ? pane_x(0) - UI_SIDE : 0;
	if (!plain && s->scroll > 0 && !s->content) {	// opened part way down: how long it is has to be known first
		d_clip(0, 0, 0, 0);
		cur_y = 0;
		card_y = NO_CARD;
		s->draw(s);
		s->content = cur_y + 14 + 24;
		nzone = 0;
	}
	d_clip(left, top, across, bottom - top);
	if (!plain || !(s->flags & SCR_FULL))
		d_fill(left, top, across, bottom - top, th.bg);
	if (wide) {
		d_shift(from);
		d_clip(UI_SIDE - 7, top, UI_W + 14, bottom - top);
	}
	if (!plain && s->scroll > 0 && s->content > 0 && s->scroll > (float)(s->content - (bottom - top)))
		s->scroll = s->content > bottom - top ? (float)(s->content - (bottom - top)) : 0;
	cur_y = began = top - (plain ? 0 : (int)s->scroll);
	card_y = NO_CARD;
	if (!plain)
		cur_y += 14;
	s->draw(s);
	ui_card_end();
	d_shift(0);
	if (!plain) {
		s->content = cur_y - began + 24;
		int room = bottom - top;
		if (s->content > room && (scroller >= 0 || vel != 0)) {
			int bh = room * room / s->content, by = top + (int)(s->scroll * (float)(room - bh) / (float)(s->content - room));
			d_round(wide ? from + UI_SIDE + UI_W + 4 : LCD_W - 10, by, 5, bh, 2, th.dim);
		}
		if (s->scroll > 0 && s->content - room < (int)s->scroll) {	// it got shorter
			s->scroll = s->content > room ? (float)(s->content - room) : 0;
			dirty = true;
		}
	}
	d_noclip();
	if (s->foot_h) {
		part_now = P_FOOT;
		d_fill(wide ? left : 0, bottom, wide ? across : LCD_W, s->foot_h, th.panel);
		d_fill(wide ? left : 0, bottom, wide ? across : LCD_W, 2, th.line);
		d_shift(from);
		s->foot(s, bottom);
		d_shift(0);
	}
bars:
	if (all || banner.on || toast[0] || sheet.kind || s->foot_h || !(s->flags & SCR_FULL))
		bars_now++;
	const bool there = bars_there(frame, true);
	if (there)			// only where they can be touched is told again
		d_clip(0, 0, 0, 0);
	app_status_bar();
	if (apps_hook)			// a finger held on the bar at the very top: to the apps, from any of them
		ui_zone(OWN_APPS_HOLD, 0, 0, 0, D_W, UI_STATUS, Z_HOLD);
	if (!(s->flags & SCR_FULL))
		draw_title(s);
	if (!(s->flags & SCR_NOTABS))
		draw_tabs();
	d_noclip();
	if (banner.on)
		draw_banner();
	if (toast[0])
		draw_toast(bottom - s->low);
	if (sheet.kind)
		draw_sheet();
	d_noclip();
	mark_find();
	if (mark.on && mark.id >= 0)
		draw_mark();
	hw_flush();
}
void ui_redraw(void) { redraw(true); }

bool ui_loop(void)
{
	uint32_t now = hw_ms(), dt = now - last_ms;
	last_ms = now;
	static bool used;		// the page had a use for this press as it began: how long it lasts is nothing to anybody
	if (hw_button_down()) {		// the side button: on the camera's page a photo, at once
		scr_t *t = ui_top();
		used = !asleep && !sheet.kind && t->button && t->button(t);
		if (used) {
			hands_off(now);
			ui_wake();
		}
	}
	int b = hw_button();
	if (b != HW_BTN_NONE && used) {
		used = false;
		hands_off(now);
	} else if (b == HW_BTN_PRESS) {	// anywhere else the screen off, or on
		if (asleep)
			ui_wake();
		else
			go_to_sleep();
	} else if (b == HW_BTN_LONG && asleep) {
		ui_wake();
	}
	face();
	fingers(now);
	keys();
	scr_t *s = ui_top();
	if (s->tick)
		s->tick(s);
	if (vel != 0) {
		int room, content;
		float *p = scroll_of(&room, &content);
		if (dt > 50)
			dt = 50;
		if (p)
			*p += vel * (float)dt;
		vel *= expf(-(float)dt / 330.0f);
		if (scroll_clamp() || fabsf(vel) < 0.03f)
			vel = 0;
		dirty = true;
	}
	if (booked() && scroller < 0 && vel == 0 && book.of == s && !sheet.kind) {
		// let go: it goes on to the nearest place where nothing is cut through
		int x, y, w, h;
		ui_body(&x, &y, &w, &h);
		const float to = book_rest(s->scroll, h), left = to - s->scroll;
		if (left != 0) {
			s->scroll = fabsf(left) < 0.8f ? to : s->scroll + left * (1.0f - expf(-(float)(dt > 50 ? 50 : dt) / 60.0f));
			dirty = true;
		}
	}
	if (toast[0] && since(now, toast_ms) > 2600u) {
		toast[0] = 0;
		dirty = true;
	}
	if (banner.on && since(now, banner.ms) > 6000u) {
		banner.on = false;
		dirty = true;
	}
	sleep_check(now);
	if (asleep)
		return false;
	if (dark_ms && since(now, dark_ms) > dark_for) {	// (each try takes a second, and everything here waits for it)
		dark_ms = hw_screen_on(true) ? 0 : ms_mark(hw_ms());
		dark_for = dark_for < 40000u ? dark_for * 2 : 60000u;
	}
	if (dirty || dirty_task || dirty_page) {
		redraw(dirty || dirty_task);
		return true;
	}
	return vel != 0 || scroller >= 0;
}

#ifndef ESP_PLATFORM
int ui_zones(int i, int *id, int *arg, int box[4])
{
	if (i < nzone) {
		*id = zones[i].flags & Z_DEAD ? -1 : zones[i].id;
		*arg = zones[i].arg;
		box[0] = zones[i].x;
		box[1] = zones[i].y;
		box[2] = zones[i].w;
		box[3] = zones[i].h;
	}
	return nzone;
}
bool ui_mark_at(int *id, int *arg, int box[4])
{
	*id = mark.id;
	*arg = mark.arg;
	box[0] = mark.x;
	box[1] = mark.y;
	box[2] = mark.w;
	box[3] = mark.h;
	return ui_marked();
}
bool ui_mark_slides(void)
{
	const int i = zone_of(mark.id, mark.arg);
	return i >= 0 && zones[i].flags & Z_SLIDE;
}
void ui_try_key(int c, int mods)
{
	const uint32_t was = used_ms;
	for (int down = 1; down >= 0; down--) {
		const hw_key_t k = { .ms = hw_ms(), .key = (uint16_t)c, .mods = (uint8_t)mods, .down = down };
		key(&k);
		if (dirty)
			ui_redraw();
	}
	used_ms = was;
}
bool ui_scroll_to(int y)
{
	int room, content;
	float *p = scroll_of(&room, &content);
	if (p)
		*p = (float)y;
	ui_redraw();			// (which finds out how far it goes)
	if (!p || !(scroll_clamp() || *p < (float)y))
		return p != NULL;
	ui_redraw();
	return false;
}
int ui_scrolled(void)
{
	int room, content;
	const float *p = scroll_of(&room, &content);
	return p ? (int)*p : 0;
}
bool ui_find(int id, int arg, int *x, int *y)
{
	for (int i = nzone - 1; i >= 0; i--)
		if (zones[i].id == id && (arg < 0 || zones[i].arg == arg)) {
			*x = zones[i].x + zones[i].w / 2;
			*y = zones[i].y + zones[i].h / 2;
			return true;
		}
	return false;
}
#endif
