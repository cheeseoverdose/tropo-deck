// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>

const char UI_OPEN[] = "Open", UI_TURN_ON[] = "Turn on", UI_TURN_OFF[] = "Turn off", UI_MENU[] = "Menu";

#define STACK 12
static screen_t *stack[STACK];
static int depth;
static bool dirty = true;
static char toast[64];
static uint32_t toast_until, last_tick;

void ui_init(void) { depth = 0; }
screen_t *ui_top(void) { return depth ? stack[depth - 1] : NULL; }
bool ui_is_open(const screen_t *s)
{
	for (int i = 0; i < depth; i++)
		if (stack[i] == s)
			return true;
	return false;
}
void ui_dirty(void) { dirty = true; }
void ui_dirty_from_task(void) { dirty = true; }

void ui_push(screen_t *s)
{
	for (int i = 0; i < depth; i++)
		if (stack[i] == s)		// one that is open already: back to it, not a second time over it
			depth = i;
	if (depth < STACK)
		stack[depth++] = s;
	if (s->enter)
		s->enter(s);
	dirty = true;
}

void ui_pop(void)
{
	if (depth > 1)
		depth--;
	screen_t *t = ui_top();
	if (t && t->enter)
		t->enter(t);
	dirty = true;
}

void ui_home(void)
{
	depth = depth ? 1 : 0;
	if (depth && stack[0]->enter)
		stack[0]->enter(stack[0]);
	dirty = true;
}

void ui_toast(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	if (vsnprintf(toast, sizeof(toast), fmt, ap) >= (int)sizeof(toast))
		memcpy(toast + sizeof(toast) - 3, "..", 3);		// (there was more of it)
	va_end(ap);
	toast_until = hw_ms() + 2500;
	dirty = true;
}

char ui_digit_of(int k)
{
	if (k >= '0' && k <= '9')
		return (char)k;
	static const char letters[] = "wersdfzxc";	// the keys whose symbols are 1 .. 9
	const char *p = k > 0 && k < 128 ? strchr(letters, k | 0x20) : NULL;
	if (p && *p)
		return (char)('1' + (p - letters));
	if (k == ' ')
		return '0';	// the 0 is under the microphone key with Sym; space stands in for it
	return 0;
}

// ---- What the keys do: the bar along the bottom -------------------------------------------------------------------
#define CAP_H 14
#define CAP_GAP 3			// from a key to what it does
#define ACT_GAP 9			// ... and from there to the next

static const char *cap_text(int key, char b[2])	// what is on a key, or NULL for one that is drawn
{
	if (key == ' ')
		return "Space";
	if (key == K_MENU)
		return "$";
	if (key <= ' ' || key >= 0x7F)
		return NULL;
	b[0] = (char)(key >= 'a' && key <= 'z' ? key - 32 : key);
	b[1] = 0;
	return b;
}

int ui_cap_w(int key)
{
	char b[2];
	const char *t = cap_text(key, b);
	return t ? g_textw(&F6, t) + 6 : key == UI_UD ? 13 : 17;
}

int ui_cap(int x, int y, int key, uint16_t cap, uint16_t ink)
{
	char b[2];
	const char *t = cap_text(key, b);
	const int w = ui_cap_w(key), mx = x + w / 2, my = y + CAP_H / 2;
	g_fill(x + 1, y, w - 2, CAP_H, cap);
	g_fill(x, y + 1, w, CAP_H - 2, cap);
	if (t) {
		g_text(&F6, x + 3, y + 1, t, ink);
	} else if (key == K_OK) {		// the ball, pressed
		g_circle(mx, my, 5, ink);
		g_fcircle(mx, my, 2, ink);
	} else if (key == K_ENTER) {
		g_vline(x + 13, y + 3, 5, ink);
		g_hline(x + 6, y + 7, 8, ink);
		g_ftri(x + 3, y + 7, x + 7, y + 3, x + 7, y + 11, ink);
	} else if (key == K_BKSP || key == K_BACK) {
		g_fill(x + 7, y + 6, 7, 2, ink);
		g_ftri(x + 3, y + 7, x + 8, y + 2, x + 8, y + 12, ink);
	} else if (key == UI_UD || key == K_UP || key == K_DOWN) {
		if (key != K_DOWN)
			g_ftri(mx, y + 2, mx - 4, y + 5, mx + 4, y + 5, ink);
		if (key != K_UP)
			g_ftri(mx, y + 11, mx - 4, y + 8, mx + 4, y + 8, ink);
	} else {
		if (key != K_RIGHT)
			g_ftri(x + 3, my, x + 6, my - 4, x + 6, my + 4, ink);
		if (key != K_LEFT)
			g_ftri(x + w - 4, my, x + w - 7, my - 4, x + w - 7, my + 4, ink);
	}
	return w;
}

static struct { int key, x, w; } spots[UI_ACTS + 2];	// where each is on the bar, for a finger
static int nspots;

static int acts_of(screen_t *s, ui_act_t *a)
{
	const int n = s->acts ? s->acts(s, a) : 0;
	return n > UI_ACTS ? UI_ACTS : n;
}

static int act_w(int key, const char *label) { return ui_cap_w(key) + CAP_GAP + g_textw(&F6, label); }

static void act_draw(int x, int key, const char *label)
{
	const int w = ui_cap(x, UI_END + 2, key, th.barfg, th.bar);
	g_text(&F6, x + w + CAP_GAP, UI_END + 3, label, th.barfg);
	spots[nspots].key = key;
	spots[nspots].x = x;
	spots[nspots++].w = act_w(key, label);
}

static void foot_draw(screen_t *s)
{
	ui_act_t a[UI_ACTS];
	const int n = acts_of(s, a);
	const char *back = s->back ? s->back : "Back";
	int need = 0, right = LCD_W - 4, x = 4;
	bool more = false, own = false;		// some are only in the menu; the bar needn't say how to get there
	nspots = 0;
	g_fill(0, UI_END, LCD_W, UI_FOOT, th.bar);
	for (int i = 0; i < n; i++) {
		if (a[i].key == K_BKSP)
			back = a[i].label;
		else if (a[i].label)
			need += act_w(a[i].key, a[i].label) + ACT_GAP;
		else
			more = true;
		own |= a[i].key == K_MENU || a[i].label == UI_MENU;
	}
	if (back && back[0]) {			// at the right, on every screen
		right -= act_w(K_BKSP, back);
		act_draw(right, K_BKSP, back);
		right -= ACT_GAP;
	}
	if (!own && (more || need > right - x + ACT_GAP)) {
		right -= act_w(K_MENU, "More");
		act_draw(right, K_MENU, "More");
		right -= ACT_GAP;
	}
	for (int i = 0; i < n; i++) {
		if (a[i].key == K_BKSP || !a[i].label)
			continue;
		const int w = act_w(a[i].key, a[i].label);
		if (x + w > right)
			break;
		act_draw(x, a[i].key, a[i].label);
		x += w + ACT_GAP;
	}
}

static void draw_all(void)
{
	screen_t *s = ui_top();
	g_noclip();
	if (!s)
		return;
	if (s->full) {
		s->draw(s);
		g_noclip();
	} else {
		g_fill(0, UI_BAR, LCD_W, UI_END - UI_BAR, th.bg);
		g_clip(0, UI_BAR, LCD_W, UI_END - UI_BAR);
		s->draw(s);
		g_noclip();
		app_status_bar(s->title);
	}
	foot_draw(s);
	if (toast[0] && (int32_t)(toast_until - hw_ms()) > 0) {
		// One line in the letters the lists use when it fits; one that is longer goes in the small letters, on
		// two lines if it has to: none is cut off at the edge
		const font_t *f = &F8;
		const int inner = LCD_W - 8 - 16;
		int lines = 1;
		if (g_textw(f, toast) > inner) {
			f = &F6;
			lines = g_wrap_lines(f, inner, toast);
			if (lines > 3)
				lines = 3;
		}
		int w = lines > 1 ? inner + 16 : g_textw(f, toast) + 16, h = lines * f->h + 8;
		int x = (LCD_W - w) / 2, y = UI_END - 6 - h;
		g_fill(x, y, w, h, th.bar);
		g_rect(x, y, w, h, th.acc);
		g_clip(x + 4, y, w - 8, h);
		(void)g_wrap(f, x + 8, y + 4, inner, lines, toast, th.barfg);
		g_noclip();
	} else {
		toast[0] = 0;
	}
	hw_flush();
}

static screen_t *menu_scr(void);

// ---- The screen goes out by itself --------------------------------------------------------------------------------
#define ROLL_MS 400			// the rest of a roll of the ball that put it on, which is no more than that either

const char *const ui_off_names[UI_OFF_N] = { "15 s", "30 s", "1 min", "2 min", "5 min", "Never" };
static const uint32_t off_ms[UI_OFF_N] = { 15000, 30000, 60000, 120000, 300000, 0 };
static int8_t off_at = -1;		// -1: not looked up yet
static bool out, woken;			// woken: by what was pressed last, and a roll of the ball may not be over yet
static uint32_t used_ms, woke_ms;	// when something was pressed last; when that put the screen on

int ui_off(void)
{
	uint8_t v = 0;
	if (off_at < 0)
		off_at = hw_kv_get("screen_off", &v, 1) && v < UI_OFF_N ? (int8_t)v : 1;	// (30 s, as it comes)
	return off_at;
}
void ui_set_off(int i)
{
	const uint8_t v = (uint8_t)i;
	if (i < 0 || i >= UI_OFF_N)
		return;
	off_at = (int8_t)i;
	hw_kv_set("screen_off", &v, 1);
}
bool ui_out(void) { return out; }
void ui_hold(void) { used_ms = hw_ms(); }
void ui_wake(void)
{
	used_ms = hw_ms();
	if (!out)
		return;
	out = false;
	hw_screen_on(true);
	dirty = true;
}
static bool only_wakes(int k)		// it has put the screen on, and that was all
{
	const bool was = out;
	ui_wake();
	if (was)
		woke_ms = used_ms;
	woken = was || (woken && used_ms - woke_ms < ROLL_MS && (k == K_UP || k == K_DOWN || k == K_LEFT || k == K_RIGHT));
	return woken;
}

static void give(int k)			// a key to the screen that is on top, and what it means where that has no use for it
{
	screen_t *s = ui_top();
	if (!s)
		return;
	if (k == K_ENTER)
		k = K_OK;
	const bool done = s->key ? s->key(s, k) : false;
	if (!done && (k == K_BKSP || k == K_BACK || (k == K_MENU && s == menu_scr())))
		ui_pop();
	else if (!done && k == K_MENU)
		ui_menu();
	dirty = true;
}

// ---- Fingers, on a T-Deck that has a touch screen -----------------------------------------------------------------
#define FINGER_STILL 9			// a finger that has moved no more than this is a tap
#define FINGER_HOLD_MS 600

static int8_t fingers_on = -1;		// -1: not looked up yet
bool ui_fingers(void)
{
	uint8_t v = 1;
	if (fingers_on < 0)
		fingers_on = !hw_kv_get("touch", &v, 1) || v;
	return hw_touch_there() && fingers_on;
}
void ui_set_fingers(bool on)
{
	const uint8_t v = on;
	fingers_on = on;
	hw_kv_set("touch", &v, 1);
}

static void tapped(int x, int y)
{
	screen_t *s = ui_top();
	// the bar: a little of what is above it counts too, as it is lower than a finger is wide
	for (int i = 0; y >= UI_END - 6 && i < nspots; i++) {
		const int l = spots[i].x - 4, w = spots[i].w + 8, half = x < l + w / 2;
		if (x < l || x >= l + w)
			continue;
		const int k = spots[i].key;
		give(k == UI_LR ? (half ? K_LEFT : K_RIGHT) : k == UI_UD ? (half ? K_UP : K_DOWN) : k);
		return;
	}
	if (s && s->touch && y < UI_END)
		(void)s->touch(s, UI_TAP, x, y);
	dirty = true;
}

static void fingers(uint32_t now)
{
	static struct { bool on, moved, held; int x0, y0, x, y; uint32_t at; } f;
	static bool spent;			// this one has put the screen on: until it has gone
	hw_touch_t t;
	while (hw_touch(&t)) {			// what it did since the last look, one thing after another
		screen_t *s = ui_top();
		if (!ui_fingers()) {
			f.on = false;
		} else if (spent || only_wakes(K_NONE)) {
			spent = t.on;
			f.on = false;
		} else if (!t.on) {
			const bool tap = f.on && !f.moved && !f.held;
			f.on = false;
			if (tap)
				tapped(f.x0, f.y0);
		} else if (!f.on) {
			f.on = true;
			f.moved = f.held = false;
			f.x = f.x0 = t.x;
			f.y = f.y0 = t.y;
			f.at = t.ms;
		} else if (!f.held) {
			f.moved |= abs(t.x - f.x0) > FINGER_STILL || abs(t.y - f.y0) > FINGER_STILL;
			if (f.moved && f.y0 < UI_END && (t.x != f.x || t.y != f.y)) {
				if (s && s->touch && s->touch(s, UI_DRAG, t.x - f.x, t.y - f.y))
					dirty = true;
				f.x = t.x;
				f.y = t.y;
			}
		}
	}
	if (f.on && !f.moved && !f.held && f.y0 < UI_END && (int32_t)(now - f.at) > FINGER_HOLD_MS) {
		screen_t *s = ui_top();
		f.held = true;
		if (!(s && s->touch && s->touch(s, UI_HOLD, f.x0, f.y0)))
			give(K_MENU);
		dirty = true;
	}
}

void ui_run_once(void)
{
	int k;
	while (ui_top() && (k = hw_key()) != K_NONE)
		if (!only_wakes(k))
			give(k);
	screen_t *top = ui_top();
	hw_roll_t r;
	hw_roll_on(top && top->roll && !out);
	while (top && top->roll && hw_roll(&r))
		if (!only_wakes(K_UP))
			top->roll(top, r.dx, r.dy, r.ms);
	uint32_t now = hw_ms();
	fingers(now);
	if (!out && off_ms[ui_off()] && hw_ms() - used_ms > off_ms[ui_off()]) {
		out = true;
		hw_screen_on(false);
	}
	if (now - last_tick >= 250) {
		last_tick = now;
		screen_t *s = ui_top();
		if (s && s->tick)
			s->tick(s);
		if (toast[0] && (int32_t)(toast_until - now) <= 0)
			dirty = true;
		static uint32_t bar_t;
		if (now - bar_t >= 1000) {	// the clock and the battery
			bar_t = now;
			dirty = true;
		}
	}
	if (dirty && !out) {			// (nothing is drawn while nobody can see it)
		dirty = false;
		draw_all();
	}
}

bool ui_again(void) { return dirty && !out; }

// ---- Lists --------------------------------------------------------------------------------------------------------
static bool row_says(list_t *l, int i)	// one that is there to be read: it isn't picked, so what is picked always does something
{
	row_t r;
	memset(&r, 0, sizeof(r));
	l->row(l->ctx, i, &r);
	if (r.flags & (ROW_HEAD | ROW_SAYS))
		return true;
	return (r.flags & ROW_DIM) && l->act && l->verb && !l->verb(l->ctx, i) && !(l->adj && r.value[0] == '<');
}

// How many rows it has now, and the one that is picked among them: there can be fewer than when it was drawn last
static int list_count(list_t *l)
{
	const int n = l->count(l->ctx);
	if (l->s.sel >= n)
		l->s.sel = n ? n - 1 : 0;
	return n;
}

static const char *list_verb(list_t *l, int i)	// what OK does on a row, or NULL
{
	return !l->act || row_says(l, i) ? NULL : l->verb ? l->verb(l->ctx, i) : "Choose";
}

static int list_vis(const list_t *l) { return (UI_END - (l->y0 ? l->y0 : UI_BAR + 2)) / UI_ROW; }

static void draw_switch(int xr, int y, bool on, uint16_t c, uint16_t knob)	// its right end at xr
{
	const int x = xr - 24;
	g_fill(x + 2, y, 20, 12, c);
	g_fill(x, y + 2, 24, 8, c);
	g_fill(x + 1, y + 1, 22, 10, c);
	if (!on)
		g_fill(x + 3, y + 2, 18, 8, knob);
	g_fill(on ? x + 14 : x + 3, y + 2, 7, 8, on ? knob : c);
}

static void list_draw(screen_t *s)
{
	list_t *l = (list_t *)s;
	int y = UI_BAR + 2;
	if (l->header)
		l->header(l->ctx, &y);
	l->y0 = y;
	int n = list_count(l);
	const int vis = list_vis(l);
	const bool still = !l->act && !l->adj && !l->keyf;	// nothing to pick: a page of facts
	if (s->sel < s->top)
		s->top = s->sel;
	if (s->sel >= s->top + vis)
		s->top = s->sel - vis + 1;
	for (int i = s->top; i < n && i < s->top + vis; i++) {
		row_t r;
		memset(&r, 0, sizeof(r));
		l->row(l->ctx, i, &r);
		int ry = y + (i - s->top) * UI_ROW, right = LCD_W - 12;
		bool sel = i == s->sel && !still;
		uint16_t fg = r.flags & ROW_WARN ? th.warn : (r.flags & ROW_DIM ? th.dim : th.fg);
		if (r.flags & ROW_HEAD) {
			g_text(&F6, 6, ry + 6, r.label, th.acc);
			g_hline(6 + g_textw(&F6, r.label) + 4, ry + 12, LCD_W - 16 - g_textw(&F6, r.label), th.line);
			continue;
		}
		if (sel) {
			g_fill(2, ry, LCD_W - 10, UI_ROW - 1, th.sel);
			fg = th.selfg;
		}
		const uint16_t vc = sel ? th.selfg : r.flags & ROW_DIM ? th.dim : th.acc;
		const char *verb = list_verb(l, i);
		if (r.key) {
			right -= ui_cap_w(r.key);
			ui_cap(right, ry + 2, r.key, sel ? th.selfg : th.dim, sel ? th.sel : th.bg);
			right -= 6;
		} else if (verb == UI_OPEN) {		// another page opens
			g_line_w(right - 5, ry + 5, right - 1, ry + 9, 2, vc);
			g_line_w(right - 1, ry + 9, right - 5, ry + 13, 2, vc);
			right -= 11;
		} else if (verb == UI_TURN_ON || verb == UI_TURN_OFF) {
			draw_switch(right, ry + 4, verb == UI_TURN_OFF, sel ? th.selfg : verb == UI_TURN_OFF ? th.acc : th.dim, sel ? th.sel : th.bg);
			right -= 30;		// (its value says On or Off beside it: on the row that is picked the two look much the same)
		}
		const font_t *vf = &F8;
		int vw = r.value[0] ? g_textw(vf, r.value) : 0;
		if (vw && 8 + g_textw(&F8, r.label) + 6 > right - vw) {	// no room for both: this one in the small letters
			vf = &F6;
			vw = g_textw(vf, r.value);
		}
		g_clip(6, ry, right - 8 - vw, UI_ROW);
		g_text(&F8, 8, ry + 2, r.label, fg);
		g_clip(0, UI_BAR, LCD_W, UI_END - UI_BAR);
		if (r.value[0])
			g_text_r(vf, right, vf == &F8 ? ry + 2 : ry + 5, r.value, vc);
	}
	if (n > vis) {	// scroll bar
		int h = UI_END - y - 4, bh = h * vis / n;
		if (bh < 8)
			bh = 8;
		int by = y + (h - bh) * s->top / (n - vis);
		g_fill(LCD_W - 5, y, 3, h, th.line);
		g_fill(LCD_W - 5, by, 3, bh, th.dim);
	}
	if (n == 0)
		g_text(&F8, 8, y + 4, "Nothing here yet", th.dim);
}

static bool list_key(screen_t *s, int k)
{
	list_t *l = (list_t *)s;
	int n = list_count(l);
	if (k == K_UP || k == K_DOWN) {
		int i = s->sel;
		for (int t = 0; t < n; t++) {
			i = (i + (k == K_UP ? n - 1 : 1)) % n;
			if (!row_says(l, i))
				break;
		}
		if (k == K_DOWN && i <= s->sel && s->top + list_vis(l) < n && s->top < s->sel) {
			s->top++;		// under the last that can be picked there is more to read: that first
			return true;
		}
		if (n)
			s->sel = i;
		while (i > 0 && row_says(l, i - 1))	// ... and what stands over the one picked is seen with it
			i--;
		if (i < s->top)
			s->top = i;
		return true;
	}
	if (k == K_OK && n && l->act) {
		l->act(l->ctx, s->sel);
		return true;
	}
	if ((k == K_LEFT || k == K_RIGHT) && n && l->adj) {
		l->adj(l->ctx, s->sel, k == K_LEFT ? -1 : 1);
		return true;
	}
	if (l->keyf && l->keyf(l->ctx, s->sel, k))
		return true;
	// in one that is longer than the screen a letter goes to the next row that begins with it
	const int up = k >= 'a' && k <= 'z' ? k - 32 : k;
	for (int t = 1; n > list_vis(l) && ((up >= 'A' && up <= 'Z') || (k >= '0' && k <= '9')) && t <= n; t++) {
		row_t r;
		const int i = (s->sel + t) % n;
		memset(&r, 0, sizeof(r));
		l->row(l->ctx, i, &r);
		if (!row_says(l, i) && (r.label[0] == up || r.label[0] == k)) {
			s->sel = i;
			return true;
		}
	}
	return false;
}

static int list_acts(screen_t *s, ui_act_t *a)
{
	list_t *l = (list_t *)s;
	int n = 0;
	if (list_count(l)) {
		row_t r;
		const char *v = list_verb(l, s->sel);
		memset(&r, 0, sizeof(r));
		l->row(l->ctx, s->sel, &r);
		if (v) {
			static char what[72];		// ("Turn on: Keyboard light", in the menu)
			snprintf(what, sizeof(what), "%s: %s", v, r.label);
			a[n++] = (ui_act_t){ K_OK, v, what };
		}
		if (l->adj && r.value[0] == '<')	// "< 8 >"
			a[n++] = (ui_act_t){ UI_LR, "Change", NULL };
	}
	if (l->acts)
		n += l->acts(l->ctx, s->sel, a + n);
	return n;
}

static bool list_touch(screen_t *s, int how, int x, int y)
{
	static int rest;
	list_t *l = (list_t *)s;
	const int n = list_count(l), vis = list_vis(l);
	if (how == UI_DRAG) {
		if (n <= vis)
			return true;
		for (rest += y; rest >= UI_ROW; rest -= UI_ROW)
			s->top -= s->top > 0;
		for (; rest <= -UI_ROW; rest += UI_ROW)
			s->top += s->top < n - vis;
		if (s->sel < s->top)
			s->sel = s->top;
		if (s->sel >= s->top + vis)
			s->sel = s->top + vis - 1;
		for (int t = 1; row_says(l, s->sel) && t < vis; t++)	// (the nearest one in sight that can be)
			for (int d = -t; d <= t; d += 2 * t)
				if (s->sel + d >= s->top && s->sel + d < s->top + vis && !row_says(l, s->sel + d)) {
					s->sel += d;
					break;
				}
		return true;
	}
	rest = 0;
	const int i = y < l->y0 ? -1 : s->top + (y - l->y0) / UI_ROW;
	if (i < 0 || i >= n || i >= s->top + vis || row_says(l, i))
		return false;
	if (how == UI_HOLD || i != s->sel) {
		s->sel = i;
		return how == UI_TAP;		// (held: its menu)
	}
	row_t r;
	memset(&r, 0, sizeof(r));
	l->row(l->ctx, i, &r);
	give(l->adj && r.value[0] == '<' && x >= LCD_W / 2 ? (x >= LCD_W * 3 / 4 ? K_RIGHT : K_LEFT) : K_OK);
	return true;
}

static void list_enter(screen_t *s)
{
	list_t *l = (list_t *)s;
	const int n = list_count(l);
	for (int i = s->sel; i < n; i++)
		if (!row_says(l, i)) {
			s->sel = i;
			break;
		}
}

void list_init(list_t *l, const char *title, int (*count)(void *), void (*row)(void *, int, row_t *),
	       void (*act)(void *, int), void *ctx)
{
	memset(l, 0, sizeof(*l));
	l->s.title = title;
	l->s.draw = list_draw;
	l->s.key = list_key;
	l->s.enter = list_enter;
	l->s.acts = list_acts;
	l->s.touch = list_touch;
	l->count = count;
	l->row = row;
	l->act = act;
	l->ctx = ctx;
}

// ---- The menu: everything that can be done on the screen under it --------------------------------------------------
static struct {
	list_t l;
	ui_act_t a[UI_ACTS];
	char text[UI_ACTS][48];		// (their words are kept here: the screen's own can be others by the next look at it)
	int n;
	char title[40], about[160];
} mn;
static const struct { const char *what; int key; } every[] = {	// ... and what holds on all of them
	{ "Roll the ball: move", 0 }, { "OK: press the ball, or Enter", K_OK }, { "Go back", K_BKSP }, { "This menu: hold the ball, or", K_MENU }
};
#define EVERY ((int)(sizeof(every) / sizeof(every[0])))

static screen_t *menu_scr(void) { return &mn.l.s; }
static int mn_count(void *c) { (void)c; return mn.n + 1 + EVERY; }
static void mn_row(void *c, int i, row_t *r)
{
	(void)c;
	if (i < mn.n) {
		snprintf(r->label, sizeof(r->label), "%s", mn.text[i]);
		r->key = mn.a[i].key;
	} else if (i == mn.n) {
		snprintf(r->label, sizeof(r->label), "On every screen");
		r->flags = ROW_HEAD;
	} else {
		snprintf(r->label, sizeof(r->label), "%s", every[i - mn.n - 1].what);
		r->key = every[i - mn.n - 1].key;
		r->flags = ROW_DIM | ROW_SAYS;
	}
}
static void mn_do(int k)
{
	ui_pop();
	give(k);
}
static void mn_act(void *c, int i)
{
	(void)c;
	if (i < mn.n && mn.a[i].key < UI_UD)
		mn_do(mn.a[i].key);
}
static const char *mn_verb(void *c, int i) { (void)c; return i < mn.n && mn.a[i].key < UI_UD ? "Do it" : NULL; }
static bool mn_keyf(void *c, int i, int k)	// the keys that it shows work on it too
{
	(void)c;
	(void)i;
	const int low = k >= 'A' && k <= 'Z' ? k + 32 : k;
	for (int j = 0; j < mn.n; j++)
		if (k < 0x100 && k != K_BKSP && (mn.a[j].key == k || mn.a[j].key == low)) {
			mn_do(mn.a[j].key);
			return true;
		}
	return k > ' ' && k < 0x7F;
}
static void mn_header(void *c, int *y)
{
	(void)c;
	if (mn.about[0])
		*y += 12 * g_wrap(&F6, 8, *y, LCD_W - 16, 3, mn.about, th.dim) + 4;
}

void ui_menu(void)
{
	screen_t *s = ui_top();
	ui_act_t a[UI_ACTS];
	if (!s || s == &mn.l.s)
		return;
	const int n = acts_of(s, a);
	list_init(&mn.l, mn.title, mn_count, mn_row, mn_act, NULL);
	mn.l.verb = mn_verb;
	mn.l.keyf = mn_keyf;
	mn.l.header = mn_header;
	mn.l.s.back = "Close";
	mn.n = 0;
	for (int i = 0; i < n; i++)
		if (a[i].key != K_BKSP && !(a[i].more && !a[i].more[0])) {
			snprintf(mn.text[mn.n], sizeof(mn.text[0]), "%s", a[i].more ? a[i].more : a[i].label);
			mn.a[mn.n++] = a[i];
		}
	mn.about[0] = 0;
	if (s->about)
		s->about(s, mn.about, sizeof(mn.about));
	snprintf(mn.title, sizeof(mn.title), "%.30s menu", s->title ? s->title : "The");
	list_open(&mn.l);
}

// ---- Text editor --------------------------------------------------------------------------------------------------
#define ED_MAX 480			// as long as a text may be
#define ED_COLS 33			// letters on a line of it
static struct {
	screen_t s;
	char buf[ED_MAX + 1];
	int at;				// where the next letter goes
	int max, mode;
	bool changed;
	void (*done)(const char *, void *);
	void *ctx;
	char hint[100], verb[12];
} ed;
static char next_hint[100], next_verb[12];

void ui_edit_hint(const char *hint)
{
	snprintf(next_hint, sizeof(next_hint), "%s", hint);
}
void ui_edit_verb(const char *verb)
{
	snprintf(next_verb, sizeof(next_verb), "%s", verb);
}

// Where each line of the text begins: broken at its spaces, the last one being typed on
static int ed_lines(uint16_t *at, int max)
{
	int n = 1, p = 0;
	const int len = (int)strlen(ed.buf);
	at[0] = 0;
	while (len - p >= ED_COLS && n < max) {
		int take = ED_COLS;
		for (int k = ED_COLS; k > ED_COLS / 2; k--)
			if (ed.buf[p + k - 1] == ' ') {
				take = k;
				break;
			}
		p += take;
		at[n++] = (uint16_t)p;
	}
	return n;
}

// The line that the cursor is on
static int ed_line(const uint16_t *at, int n)
{
	int l = 0;
	while (l + 1 < n && at[l + 1] <= ed.at)
		l++;
	return l;
}

#define ED_LINES (ED_MAX / (ED_COLS / 2) + 2)

static void ed_draw(screen_t *s)
{
	(void)s;
	int y = UI_BAR + 8;
	y += 12 * g_wrap(&F6, 8, y, LCD_W - 16, 3, ed.hint[0] ? ed.hint : ed.mode == ED_NUMBER ? "Type the number. No Sym key needed: W E R, S D F and Z X C "
			 "are 1 to 9, Space is 0" : "Type it in", th.dim);
	y += 6;
	uint16_t at[ED_LINES];
	const int len = (int)strlen(ed.buf), n = ed_lines(at, ED_LINES), room = (UI_END - 26 - y) / F9.h, now = ed_line(at, n);
	int from = n > room ? n - room : 0;	// more than there is room for: its end, or where it is being typed in
	if (now < from)
		from = now;
	const int to = n - from > room ? from + room : n;
	g_rect(6, y, LCD_W - 12, 8 + F9.h * (to - from), th.acc);
	for (int i = from; i < to; i++) {
		char line[ED_COLS + 1];
		const int end = i + 1 < n ? at[i + 1] : len;
		snprintf(line, sizeof(line), "%.*s", end - at[i], ed.buf + at[i]);
		g_text(&F9, 12, y + 5 + (i - from) * F9.h, line, th.fg);
	}
	g_fill(12 + (ed.at - at[now]) * F9.w - (ed.at < len), y + 5 + (now - from) * F9.h, 2, F9.h, th.acc);	// cursor
	g_printf(&F6, 8, UI_END - 15, th.dim, "%d of %d", len, ed.max);
}

static void ed_leave(void *c)
{
	(void)c;
	if (ui_top() == &ed.s)
		ui_pop();
}

static bool ed_key(screen_t *s, int k)
{
	(void)s;
	const int len = (int)strlen(ed.buf);
	if (k == K_OK) {
		char keep[sizeof(ed.buf)];	// (what is done with it may open another)
		memcpy(keep, ed.buf, sizeof(keep));
		ui_pop();
		if (ed.done)
			ed.done(keep, ed.ctx);
		return true;
	}
	if (k == K_BKSP) {
		if (len == 0)
			return false;	// Back
		if (ed.at > 0) {
			memmove(ed.buf + ed.at - 1, ed.buf + ed.at, (size_t)(len - ed.at) + 1);
			ed.at--;
			ed.changed = true;
		}
		return true;
	}
	if (k == K_MENU) {			// away from it, as it was
		if (ed.changed && len)
			ui_confirm("Leave this, and lose what you typed?", "Leave", ed_leave, NULL);
		else
			ui_pop();
		return true;
	}
	if (k == K_LEFT || k == K_RIGHT) {
		ed.at += k == K_LEFT ? -(ed.at > 0) : ed.at < len;
		return true;
	}
	if (k == K_UP || k == K_DOWN) {
		uint16_t at[ED_LINES];
		const int n = ed_lines(at, ED_LINES), now = ed_line(at, n), to = now + (k == K_UP ? -1 : 1), col = ed.at - at[now];
		if (to >= 0 && to < n) {
			const int end = to + 1 < n ? at[to + 1] - 1 : len;
			ed.at = at[to] + col < end ? at[to] + col : end;
		} else {
			ed.at = k == K_UP ? 0 : len;
		}
		return true;
	}
	if (k == K_BACK)
		return false;
	if (k >= 0x20 && k < 0x7F && len < ed.max) {
		char c = (char)k;
		if (ed.mode == ED_UPPER && c >= 'a' && c <= 'z')
			c = (char)(c - 32);
		if (ed.mode == ED_NUMBER) {
			char d = ui_digit_of(k);
			if (d)
				c = d;
			else if (!(c == '.' || c == '-' || c == 'm' || c == 'i'))
				return true;
			if (c == 'm')
				c = '.';	// the . is on M with Sym
			if (c == 'i')
				c = '-';
		}
		memmove(ed.buf + ed.at + 1, ed.buf + ed.at, (size_t)(len - ed.at) + 1);
		ed.buf[ed.at++] = c;
		ed.changed = true;
		return true;
	}
	return true;
}

static int ed_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	int n = 0;
	a[n++] = (ui_act_t){ K_ENTER, ed.verb, NULL };
	a[n++] = (ui_act_t){ K_MENU, "Leave", NULL };
	if (ed.buf[0])
		a[n++] = (ui_act_t){ UI_LR, "Move", NULL };
	a[n++] = (ui_act_t){ K_BKSP, ed.buf[0] ? "Delete" : "Back", NULL };
	return n;
}

void ui_edit_text(const char *title, const char *init, int maxlen, int mode, void (*done)(const char *, void *), void *ctx)
{
	memset(&ed.s, 0, sizeof(ed.s));
	ed.s.title = title;
	ed.s.draw = ed_draw;
	ed.s.key = ed_key;
	ed.s.acts = ed_acts;
	snprintf(ed.buf, sizeof(ed.buf), "%s", init ? init : "");
	ed.at = (int)strlen(ed.buf);
	ed.changed = false;
	ed.max = maxlen < ED_MAX ? maxlen : ED_MAX;
	ed.mode = mode;
	ed.done = done;
	ed.ctx = ctx;
	snprintf(ed.hint, sizeof(ed.hint), "%s", next_hint);
	snprintf(ed.verb, sizeof(ed.verb), "%s", next_verb[0] ? next_verb : "Keep");
	next_hint[0] = next_verb[0] = 0;
	ui_push(&ed.s);
}

// ---- Number editor ------------------------------------------------------------------------------------------------
static struct {
	screen_t s;
	int32_t v, min, max, step;
	int dec;
	char unit[32];
	char typed[16];
	void (*done)(int32_t, void *);
	void *ctx;
} ne;

static void fmt_fixed(char *b, size_t n, int32_t v, int dec)
{
	if (dec == 0) {
		snprintf(b, n, "%ld", (long)v);
		return;
	}
	int32_t p = 1;
	for (int i = 0; i < dec; i++)
		p *= 10;
	snprintf(b, n, "%s%ld.%0*ld", v < 0 ? "-" : "", (long)(labs(v) / p), dec, (long)(labs(v) % p));
}

static void ne_draw(screen_t *s)
{
	(void)s;
	char b[32];
	if (ne.typed[0])
		snprintf(b, sizeof(b), "%s", ne.typed);
	else
		fmt_fixed(b, sizeof(b), ne.v, ne.dec);
	const int m = LCD_W / 2;
	g_ftri(m, UI_BAR + 18, m - 14, UI_BAR + 32, m + 14, UI_BAR + 32, th.acc);	// (up and down: the ball, or a finger there)
	g_ftri(m, UI_BAR + 124, m - 14, UI_BAR + 110, m + 14, UI_BAR + 110, th.acc);
	g_text_c(&F16, m, UI_BAR + 44, b, th.fg);
	g_text_c(&F8, m, UI_BAR + 82, ne.unit, th.dim);
	char lo[16], hi[16];
	fmt_fixed(lo, sizeof(lo), ne.min, ne.dec);
	fmt_fixed(hi, sizeof(hi), ne.max, ne.dec);
	g_printf(&F6, 8, UI_END - 46, th.dim, "From %s to %s", lo, hi);
	g_text(&F6, 8, UI_END - 31, "Roll the ball up or down, or type the number:", th.dim);
	g_text(&F6, 8, UI_END - 18, "WER SDF ZXC are 1 to 9 without Sym, Space is 0", th.dim);
}
static int ne_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	a[0] = (ui_act_t){ K_ENTER, "Keep", NULL };
	a[1] = (ui_act_t){ UI_UD, "Change", NULL };
	a[2] = (ui_act_t){ K_BKSP, ne.typed[0] ? "Delete" : "Back", NULL };
	return 3;
}
static bool ne_touch(screen_t *s, int how, int x, int y)
{
	(void)s;
	(void)x;
	if (how == UI_TAP)
		give(y < UI_BAR + 72 ? K_UP : K_DOWN);
	return how == UI_TAP;
}

static int32_t parse_fixed(const char *s, int dec)
{
	bool neg = *s == '-';
	if (neg)
		s++;
	int32_t ip = 0, fp = 0;
	int fd = 0;
	while (*s >= '0' && *s <= '9')
		ip = ip * 10 + (*s++ - '0');
	if (*s == '.') {
		s++;
		while (*s >= '0' && *s <= '9' && fd < dec) {
			fp = fp * 10 + (*s++ - '0');
			fd++;
		}
	}
	while (fd < dec) {
		fp *= 10;
		fd++;
	}
	int32_t p = 1;
	for (int i = 0; i < dec; i++)
		p *= 10;
	int32_t v = ip * p + fp;
	return neg ? -v : v;
}

static bool ne_key(screen_t *s, int k)
{
	(void)s;
	if (k == K_UP || k == K_DOWN) {
		if (ne.typed[0]) {
			ne.v = parse_fixed(ne.typed, ne.dec);
			ne.typed[0] = 0;
		}
		// to the next whole step, as the DM-32UV does
		int32_t st = ne.step, v = ne.v;
		if (k == K_UP)
			v = (v >= 0 ? v / st + 1 : -((-v - 1) / st)) * st;
		else
			v = (v > 0 ? (v - 1) / st : -((-v) / st + 1)) * st;
		if (v > ne.max)
			v = ne.max;
		if (v < ne.min)
			v = ne.min;
		ne.v = v;
		return true;
	}
	if (k == K_OK) {
		int32_t v = ne.typed[0] ? parse_fixed(ne.typed, ne.dec) : ne.v;
		if (v < ne.min || v > ne.max) {
			ui_toast("Out of range");
			return true;
		}
		ui_pop();
		if (ne.done)
			ne.done(v, ne.ctx);
		return true;
	}
	if (k == K_BKSP) {
		size_t n = strlen(ne.typed);
		if (n == 0)
			return false;
		ne.typed[n - 1] = 0;
		return true;
	}
	if (k == K_MENU || k == K_BACK)
		return false;
	char d = ui_digit_of(k);
	if (k == 'm' || k == '.')
		d = '.';
	if ((k == 'i' || k == '-') && ne.min < 0 && ne.typed[0] == 0)
		d = '-';
	if (d && strlen(ne.typed) < sizeof(ne.typed) - 1) {
		size_t n = strlen(ne.typed);
		ne.typed[n] = d;
		ne.typed[n + 1] = 0;
	}
	return true;
}

void ui_edit_num(const char *title, int32_t value, int32_t min, int32_t max, int32_t step, int dec, const char *unit,
		 void (*done)(int32_t, void *), void *ctx)
{
	memset(&ne.s, 0, sizeof(ne.s));
	ne.s.title = title;
	ne.s.draw = ne_draw;
	ne.s.key = ne_key;
	ne.s.acts = ne_acts;
	ne.s.touch = ne_touch;
	ne.v = value;
	ne.min = min;
	ne.max = max;
	ne.step = step > 0 ? step : 1;
	ne.dec = dec;
	snprintf(ne.unit, sizeof(ne.unit), "%s", unit ? unit : "");
	ne.typed[0] = 0;
	ne.done = done;
	ne.ctx = ctx;
	ui_push(&ne.s);
}

// ---- Picker -------------------------------------------------------------------------------------------------------
static struct {
	list_t l;
	const char *const *items;
	int n;
	void (*done)(int, void *);
	void *ctx;
} pk;

static int pk_count(void *c) { (void)c; return pk.n; }
static void pk_row(void *c, int i, row_t *r) { (void)c; snprintf(r->label, sizeof(r->label), "%s", pk.items[i]); }
static void pk_act(void *c, int i)
{
	(void)c;
	ui_pop();
	if (pk.done)
		pk.done(i, pk.ctx);
}

void ui_pick(const char *title, const char *const *items, int n, int sel, void (*done)(int, void *), void *ctx)
{
	list_init(&pk.l, title, pk_count, pk_row, pk_act, NULL);
	pk.items = items;
	pk.n = n;
	pk.done = done;
	pk.ctx = ctx;
	pk.l.s.sel = sel < n ? sel : 0;
	pk.l.s.top = 0;
	ui_push(&pk.l.s);
}

// ---- Confirm ------------------------------------------------------------------------------------------------------
static struct {
	list_t l;
	char q[96], yes[32];
	void (*fn)(void *);
	void *ctx;
} cf;

static int cf_count(void *c) { (void)c; return 2; }
static void cf_row(void *c, int i, row_t *r)
{
	(void)c;
	snprintf(r->label, sizeof(r->label), "%s", i == 0 ? "No" : cf.yes);
	if (i == 1)
		r->flags = ROW_WARN;
}
static void cf_act(void *c, int i)
{
	(void)c;
	ui_pop();
	if (i == 1 && cf.fn)
		cf.fn(cf.ctx);
}
static void cf_header(void *c, int *y)
{
	(void)c;
	int lines = g_wrap(&F8, 8, *y + 4, LCD_W - 16, 4, cf.q, th.fg);
	*y += lines * 16 + 12;
}

void ui_confirm(const char *question, const char *yes, void (*fn)(void *), void *ctx)
{
	list_init(&cf.l, "Are you sure?", cf_count, cf_row, cf_act, NULL);
	cf.l.header = cf_header;
	snprintf(cf.q, sizeof(cf.q), "%s", question);
	snprintf(cf.yes, sizeof(cf.yes), "%s", yes);
	cf.fn = fn;
	cf.ctx = ctx;
	cf.l.s.sel = 0;
	ui_push(&cf.l.s);
}

// ---- Info page ----------------------------------------------------------------------------------------------------
#define INF_LINES ((UI_END - UI_BAR - 6) / 12)
#define INF_W (LCD_W - 26)	// room at the right for the marks that say there is more
static struct {
	screen_t s;
	const char *text;
	int scroll;
	bool more;	// text goes on below what is shown
} inf;

static void inf_draw(screen_t *s)
{
	(void)s;
	const char *t = inf.text;
	for (int skip = inf.scroll; skip > 0 && *t; skip--) {	// a paragraph a step
		const char *nl = strchr(t, '\n');
		t = nl ? nl + 1 : t + strlen(t);
		while (*t == '\n')
			t++;
	}
	g_wrap(&F6, 6, UI_BAR + 4, INF_W, INF_LINES, t, th.fg);
	// a mark where there is more: below, and above once it has been moved
	inf.more = g_wrap_lines(&F6, INF_W, t) > INF_LINES;
	if (inf.more)
		g_ftri(LCD_W - 15, UI_END - 10, LCD_W - 5, UI_END - 10, LCD_W - 10, UI_END - 4, th.acc);
	if (inf.scroll)
		g_ftri(LCD_W - 15, UI_BAR + 10, LCD_W - 5, UI_BAR + 10, LCD_W - 10, UI_BAR + 4, th.acc);
}

static bool inf_key(screen_t *s, int k)
{
	(void)s;
	if (k == K_DOWN) {
		if (inf.more)	// not past its end
			inf.scroll++;
	} else if (k == K_UP) {
		if (inf.scroll > 0)
			inf.scroll--;
	} else if (k == K_OK) {
		ui_pop();
	} else {
		return false;
	}
	return true;
}

static int inf_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	a[0] = (ui_act_t){ K_OK, "Done", NULL };
	a[1] = (ui_act_t){ UI_UD, "Read on", NULL };
	return inf.more || inf.scroll ? 2 : 1;
}
static bool inf_touch(screen_t *s, int how, int x, int y)
{
	static int rest;
	(void)x;
	if (how != UI_DRAG)
		return false;
	for (rest += y; rest >= 24; rest -= 24)
		(void)inf_key(s, K_UP);
	for (; rest <= -24; rest += 24)
		(void)inf_key(s, K_DOWN);
	return true;
}

void ui_info(const char *title, const char *text)
{
	memset(&inf.s, 0, sizeof(inf.s));
	inf.s.title = title;
	inf.s.draw = inf_draw;
	inf.s.key = inf_key;
	inf.s.acts = inf_acts;
	inf.s.touch = inf_touch;
	inf.text = text;
	inf.scroll = 0;
	ui_push(&inf.s);
}
