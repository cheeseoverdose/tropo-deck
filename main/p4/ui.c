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
enum { OWN_BACK = 10000, OWN_TAB, OWN_SHEET, OWN_SHEET_OUT, OWN_YES, OWN_NO, OWN_BANNER, OWN_TOAST, OWN_APPS, OWN_APPS_HOLD };

typedef struct {
	int16_t x, y, w, h;
	int16_t id;
	int32_t arg;
	uint8_t flags;
	int32_t lo, hi;			// a slider's ends
	int16_t sx, sw;			// ... and its track
} zone_t;
#define ZONES 192
static zone_t zones[ZONES];
static int nzone;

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
static fing_t fing[HW_FINGERS];
static int scroller = -1;		// the finger moving the body, or the sheet's list
static float scroll0, vel;		// where it was when that finger went down; the speed it was let go with, pixels a ms
static int scroll_y0;
static bool backswipe;
static struct { int y; uint32_t ms; } hist[6];
static int nhist;
static uint32_t last_ms;

// How long ago t was. The turn's clock was read before its fingers and its screen had their say, so a time set since
// then is a little ahead of it: that is no time at all, not 49 days
static uint32_t since(uint32_t now, uint32_t t) { return (int32_t)(now - t) < 0 ? 0 : now - t; }

// ---- Sleep --------------------------------------------------------------------------------------------------------
static uint32_t used_ms;
static int sleep_s;
static bool asleep, dimmed;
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
		hw_screen_on(true);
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
	for (int f = 0; f < HW_FINGERS; f++)
		fing[f].on = false;
	asleep = true;
	dimmed = false;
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
	for (int f = 0; f < HW_FINGERS; f++) {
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

// The screen on top is drawn the way the radio is held, if it can be, and else upright
void ui_held(int way) { held = way; }
static void face(void)
{
	const int way = depth && ui_top()->flags & SCR_TURNS ? held : D_UP;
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
	stack[depth++] = s;
	s->scroll = 0;
	s->content = 0;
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
	*z = (zone_t){ .x = (int16_t)x, .y = (int16_t)y, .w = (int16_t)(x1 - x), .h = (int16_t)(y1 - y), .id = (int16_t)id,
		       .arg = arg, .flags = (uint8_t)flags };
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
	for (int f = 0; f < HW_FINGERS; f++)
		if (fing[f].on && fing[f].own == OWN_ZONE_ && (fing[f].live || (fing[f].z.flags & (Z_RAW | Z_SLIDE))) &&
		    fing[f].z.id == id && fing[f].z.arg == arg)
			return true;
	return false;
}

static void sheet_pick(int i)
{
	void (*cb)(int, void *) = sheet.pick;
	void *ctx = sheet.ctx;
	sheet.kind = SH_NONE;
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
		sheet.kind = SH_NONE;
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
	default: break;		// (OWN_APPS_HOLD: the top bar does nothing when it is only tapped)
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
	*room = (s->flags & SCR_NOTABS ? LCD_H : LCD_H - UI_TABS) - s->foot_h - (s->flags & SCR_FULL ? UI_STATUS : UI_BODY_Y);
	*content = s->content;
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

static bool on_body(int y)		// on what scrolls, not on the bars over and under it
{
	scr_t *s = ui_top();
	return sheet.kind || (y >= (s->flags & SCR_FULL ? UI_STATUS : UI_BODY_Y) &&
			      y < (s->flags & SCR_NOTABS ? LCD_H : LCD_H - UI_TABS) - s->foot_h);
}

static void finger_down(int f, int x, int y, uint32_t ms)
{
	fing_t *p = &fing[f];
	memset(p, 0, sizeof(*p));
	p->on = true;
	p->x0 = p->x = x;
	p->y0 = p->y = y;
	p->t0 = ms;
	p->z.id = -1;
	float was = fabsf(vel);
	vel = 0;
	if (was > 0.12f && on_body(y)) {	// a finger on a list that is going only stops it; one all but at rest is at rest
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

static void fingers(uint32_t now)
{
	hw_touch_t t;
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
		if (woke) {		// that touch only kept the screen on
			for (int f = 0; f < HW_FINGERS; f++) {
				memset(&fing[f], 0, sizeof(fing[f]));
				fing[f].on = t.on[f];
				fing[f].own = OWN_ZONE_;
				fing[f].z.id = -1;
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
	for (int f = 0; f < HW_FINGERS; f++) {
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
void ui_space(int h) { cur_y += h; }

bool ui_visible(int y, int h)
{
	int x0, y0, w, hh;
	d_clip_get(&x0, &y0, &w, &hh);
	return y < y0 + hh && y + h > y0;
}

void ui_head(const char *s)
{
	cur_y += 22;
	if (ui_visible(cur_y, f24.line))
		d_text_fit(&f24, UI_SIDE + 14, cur_y, UI_W - 28, s, th.dim);
	cur_y += f24.line + 6;
}

void ui_note(const char *s)
{
	cur_y += 8;
	cur_y += d_wrap(&f24, UI_SIDE + 14, cur_y, UI_W - 28, s, th.dim, 0, false, true) + 6;
}

void ui_para(const char *s)
{
	cur_y += d_wrap(&f28, UI_SIDE + 14, cur_y, UI_W - 28, s, th.fg, 0, false, true) + 10;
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
	if (card_y != NO_CARD && cur_y > card_y)
		ui_corners(UI_SIDE, card_y, UI_W, cur_y - card_y, 20, th.bg);
	card_y = NO_CARD;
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
		if (!card_first)
			d_fill(tx, y, x + UI_W - tx, 2, th.line);
		if (r->flags & R_SWITCH) {
			switch_at(right - 78, y + h / 2, (r->flags & R_ON) != 0, (r->flags & R_OFF) != 0);
			right -= 78 + 14;
		} else if (r->flags & R_CHECK) {
			d_icon(IC_CHECK, 48, right - 44, y + (h - 48) / 2, th_night ? th.fg : th.acc);
			right -= 44 + 10;
		} else if (r->flags & R_NEXT) {
			chevron(right - 12, y + h / 2, th.dim);
			right -= 12 + 16;
		}
		int ly = r->sub && r->sub[0] ? y + 16 : y + (h - f28.line) / 2;
		const font_t *lf = r->flags & R_STRONG ? &f34b : &f28;
		if (lf == &f34b)
			ly = r->sub && r->sub[0] ? y + 10 : y + (h - f34b.line) / 2;
		int lw = d_textw(lf, r->label ? r->label : ""), room = right - tx;
		if (r->value && r->value[0]) {
			int vw = d_textw(&f28, r->value), vmax = room - (lw < room / 2 ? lw : room / 2) - 18;
			if (vw > vmax)
				vw = vmax;
			int vy = y + (h - f28.line) / 2;
			if (r->sub && r->sub[0])
				vy = y + 16;
			if (r->flags & R_BADGE) {
				d_round(right - vw - 14, vy - 3, vw + 28 > 44 ? vw + 28 : 44, f28.line + 6, 21, th.acc);
				d_text_fit(&f28, right - vw, vy, vw, r->value, th.accfg);
			} else {
				d_text_fit(&f28, right - vw, vy, vw, r->value, r->flags & R_WARN ? th.warn : th.dim);
			}
			room -= vw + 18;
		}
		d_text_fit(lf, tx, ly, room, r->label ? r->label : "", fg);
		if (r->sub && r->sub[0])
			d_text_fit(&f24, tx, y + 58, right - tx, r->sub, th.dim);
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
	if (alone)
		ui_card();
	int h = 118, y = cur_y, x = UI_SIDE;
	if (ui_visible(y, h)) {
		d_fill(x, y, UI_W, h, th.card);
		if (!card_first)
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
			z->sx = (int16_t)sx;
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
	sheet.kind = SH_NONE;
	drop_fingers();
	dirty = true;
}

static void draw_sheet(void)
{
	nzone = 0;			// nothing under it can be pressed
	d_noclip();
	d_tint(0, 0, D_W, D_H, 0, 17);
	ui_zone(OWN_SHEET_OUT, 0, 0, 0, D_W, D_H, 0);
	// held sideways there is more width than a list needs and less height: a long one goes in two columns, the rest in the middle
	const bool wide = D_W > D_H;
	const int cols = wide && sheet.n > 3 ? 2 : 1, rows = (sheet.n + cols - 1) / cols;
	const int sw = !wide ? D_W : cols > 1 ? D_W - 2 * UI_HOLE_END : 680, sx = (D_W - sw) / 2, cw = sw / cols;
	int pad = 26, w = sw - 2 * pad;
	int th_ = sheet.title[0] ? f34b.line + 12 : 0;
	const font_t *nf = sheet.kind == SH_MENU ? &f24 : &f28;
	int nh = sheet.note[0] ? d_wrap(nf, 0, 0, w, sheet.note, 0, 0, false, false) + 14 : 0;
	int list = 0, tall[MENU_MAX];
	for (int r = 0; r < rows; r++) {
		tall[r] = 84;
		for (int c = 0; c < cols; c++)
			if (c * rows + r < sheet.n && sheet.sub[c * rows + r][0])
				tall[r] = 104;
		list += tall[r];
	}
	int foot = sheet.kind == SH_MENU ? 34 : 84 + 44;
	int head = 34 + th_ + nh, max = D_H - UI_STATUS - (wide ? 8 : 40);
	sheet.content = list;
	sheet.view = list < max - head - foot ? list : max - head - foot;
	int h = head + sheet.view + foot, y = D_H - h;
	d_round(sx, y, sw, h + 40, 34, th.bg);
	d_round(D_W / 2 - 32, y + 12, 64, 6, 3, th.line);
	ui_zone(OWN_TOAST + 1, 0, sx, y, sw, h, 0);	// the sheet itself: a tap on it does nothing
	int yy = y + 34;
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
		int ry = yy - (int)sheet.scroll;
		for (int r = 0; r < rows; ry += tall[r++])
			for (int c = 0; c < cols && ui_visible(ry, tall[r]); c++) {
				const int i = c * rows + r, rh = tall[r], x = sx + c * cw;
				if (i >= sheet.n)
					continue;
				bool off = sheet.flags[i] & MI_OFF;
				uint16_t col = off ? th.dim : sheet.flags[i] & MI_WARN ? th.warn : th.fg;
				if (sheet.flags[i] & MI_LINE)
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
	if (app->badges)
		app->badges(badge);
	// upright they are along the foot of the screen; sideways they stay at the radio's own foot, one under the other,
	// the apps' button first
	const bool side = d_way != D_UP;
	const int n = app->n, cells = n + (app->apps ? 1 : 0);
	const int x0 = d_way == D_LEFT ? D_W - UI_RAIL : 0, tall = side ? (D_H - UI_STATUS) / cells : UI_TABS;
	int y = side ? UI_STATUS - 2 : LCD_H - UI_TABS, left = 0, room = LCD_W, words = 0;
	if (side)
		d_fill(x0, UI_STATUS, UI_RAIL, D_H - UI_STATUS, th.bar);
	else
		d_fill(0, y, LCD_W, UI_TABS, th.bar);
	if (app->apps) {
		const int ax = side ? x0 : 0, aw = side ? UI_RAIL : APPS_W, acx = ax + aw / 2;
		if (ui_down(OWN_APPS, 0))
			d_round(acx - 36, y + 8, 72, 52, 26, d_mix(th.bar, th.barfg, 6));
		d_icon(IC_APPS, 48, acx - 24, y + 10, th.bardim);
		d_text_c(&f24, acx, y + 62, "Apps", th.bardim);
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
			d_round(cx - pill / 2, y + 8, pill, 52, 26, on ? (th_night ? th.acc : RGB(0, 110, 70)) : d_mix(th.bar, th.barfg, 6));
		d_icon(app->tabs[i].icon, 48, cx - 24, y + 10, on ? th.accfg : th.barfg);
		d_text_c(&f24, cx, y + 62, app->tabs[i].name, on ? th.barfg : th.bardim);
		if (badge[i]) {
			char b[8];
			snprintf(b, sizeof(b), "%d", badge[i] > 99 ? 99 : badge[i]);
			int bw = d_textw(&f24, b) + 16;
			d_round(cx + 12, y + 4, bw < 32 ? 32 : bw, 32, 16, th_night ? th.warn : RGB(255, 200, 40));
			d_text_c(&f24, cx + 12 + (bw < 32 ? 16 : bw / 2), y + 4, b, RGB(20, 20, 20));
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
	d_fill(0, UI_STATUS, LCD_W, UI_TITLE, th.bar);
	int x = 26, right = LCD_W - 16;
	if (depth > 1) {
		if (ui_down(OWN_BACK, 0))
			d_disc(44, UI_STATUS + 40, 34, d_mix(th.bar, th.barfg, 6));
		d_icon(IC_BACK, 48, 18, UI_STATUS + 16, th.barfg);
		ui_zone(OWN_BACK, 0, 0, UI_STATUS, 92, UI_TITLE, 0);
		x = 80;
	}
	for (int i = 0; i < 2; i++) {
		if (!s->act[i] || s->act[i] == IC_NONE)
			continue;
		right -= 64;
		if (ui_down(UI_ACT0 + i, 0))
			d_disc((float)right + 32, UI_STATUS + 40, 34, d_mix(th.bar, th.barfg, 6));
		d_icon(s->act[i], 48, right + 8, UI_STATUS + 16, th.barfg);
		ui_zone(UI_ACT0 + i, 0, right - 6, UI_STATUS, 76, UI_TITLE, 0);
		right -= 8;
	}
	d_text_fit(&f34b, x, UI_STATUS + 16, right - x - 8, s->title ? s->title : "", th.barfg);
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

static void redraw(bool all)
{
	dirty = dirty_task = dirty_page = false;
	scr_t *s = ui_top();
	face();
	if (s->ready)
		s->ready(s);
	all |= dirty;			// (something else of it has changed meanwhile)
	dirty = dirty_page = false;
	const uint16_t *const frame = hw_frame();
	d_noclip();
	nzone = 0;
	int left, top, across, low;
	ui_body(&left, &top, &across, &low);
	low += top;
	int bottom = low - s->foot_h;
	bool plain = (s->flags & SCR_PLAIN) != 0;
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
	if (!plain && s->scroll > 0 && s->content > 0 && s->scroll > (float)(s->content - (bottom - top)))
		s->scroll = s->content > bottom - top ? (float)(s->content - (bottom - top)) : 0;
	cur_y = top - (plain ? 0 : (int)s->scroll);
	int began = cur_y;
	card_y = NO_CARD;
	if (!plain)
		cur_y += 14;
	s->draw(s);
	ui_card_end();
	if (!plain) {
		s->content = cur_y - began + 24;
		int room = bottom - top;
		if (s->content > room && (scroller >= 0 || vel != 0)) {
			int bh = room * room / s->content, by = top + (int)(s->scroll * (float)(room - bh) / (float)(s->content - room));
			d_round(LCD_W - 10, by, 5, bh, 2, th.dim);
		}
		if (s->scroll > 0 && s->content - room < (int)s->scroll) {	// it got shorter
			s->scroll = s->content > room ? (float)(s->content - room) : 0;
			dirty = true;
		}
	}
	d_noclip();
	if (s->foot_h) {
		d_fill(0, bottom, LCD_W, s->foot_h, th.panel);
		d_fill(0, bottom, LCD_W, 2, th.line);
		s->foot(s, bottom);
	}
	if (all || banner.on || toast[0] || sheet.kind || s->foot_h || !(s->flags & SCR_FULL))
		bars_now++;
	const bool there = bars_there(frame, true);
	if (there)			// only where they can be touched is told again
		d_clip(0, 0, 0, 0);
	app_status_bar();
	if (apps_hook)			// a finger held on the bar at the very top: to the apps, from any of them
		ui_zone(OWN_APPS_HOLD, 0, 0, 0, LCD_W, UI_STATUS, Z_HOLD);
	if (!(s->flags & SCR_FULL))
		draw_title(s);
	if (!(s->flags & SCR_NOTABS))
		draw_tabs();
	d_noclip();
	if (banner.on)
		draw_banner();
	if (toast[0])
		draw_toast(bottom);
	if (sheet.kind)
		draw_sheet();
	d_noclip();
	hw_flush();
}
void ui_redraw(void) { redraw(true); }

bool ui_loop(void)
{
	uint32_t now = hw_ms(), dt = now - last_ms;
	last_ms = now;
	int b = hw_button();
	if (b == HW_BTN_PRESS) {	// the side button: the screen off, or on; on the camera's page a photo
		scr_t *t = ui_top();
		if (asleep) {
			ui_wake();
		} else if (!sheet.kind && t->button && t->button(t)) {
			ui_wake();
		} else {
			go_to_sleep();
		}
	} else if (b == HW_BTN_LONG && asleep) {
		ui_wake();
	}
	face();
	fingers(now);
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
	if (dirty || dirty_task || dirty_page) {
		redraw(dirty || dirty_task);
		return true;
	}
	return vel != 0 || scroller >= 0;
}

#ifndef ESP_PLATFORM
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
