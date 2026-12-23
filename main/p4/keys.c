// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The editors: a keyboard along the bottom for text, with the figures always on it (this is a radio: callsigns), and
// a number pad. A key is typed when the finger comes up, so it can be slid onto the right one first (the key under it
// is shown above it), or as soon as another finger goes down, so two thumbs can be quick. A tap in the text puts the
// cursor there.
#include "ui.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KH	88			// a row of keys
#define KEYS_H	(5 * KH + 20)
#define KEYS_Y	(LCD_H - KEYS_H)
#define TXT	160

// ---- Text ---------------------------------------------------------------------------------------------------------
enum { KEY_SHIFT = 1, KEY_ERASE, KEY_SYM, KEY_DONE, KEY_SPACE = ' ' };	// the rest are their characters
typedef struct { int16_t x, y, w; uint8_t c; } key_t_;

static scr_t ed;
static char ttl[48], hint[96], done_word[12], txt[TXT + 1];
static int max, mode, cur;
static void (*tcb)(const char *, void *);
static void *tctx;
static bool sym, lock;
static uint8_t shift;			// 1: the next letter only
static uint32_t shift_ms;
static key_t_ keys[48];
static int nkey;
static struct { int key; bool on, spent; uint32_t t0, rep; } kf[HW_FINGERS];
static int16_t px[TXT + 2], py[TXT + 2];
#define FIELD_Y (UI_BODY_Y + 20)
#define FIELD_X 24
#define FIELD_W (LCD_W - 2 * FIELD_X)

static void auto_shift(void)		// a capital starts a sentence
{
	if (mode != ED_TEXT || lock)
		return;
	int i = cur;
	while (i > 0 && txt[i - 1] == ' ')
		i--;
	shift = i == 0 || (i < cur && strchr(".!?", txt[i - 1])) ? 1 : 0;
}

static void put_keys(void)
{
	static const char *const low[4] = { "1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm" };
	static const char *const sm[4] = { "1234567890", "-/:;()&@\"'", ".,?!+=*%#$", "<>[]_^\\" };
	bool caps = mode != ED_TEXT || shift || lock;
	nkey = 0;
	int u = (LCD_W - 6) / 10;
	for (int r = 0; r < 4; r++) {
		const char *s = sym && mode == ED_TEXT ? sm[r] : low[r];
		int n = (int)strlen(s), x = (LCD_W - n * u) / 2;
		for (int i = 0; i < n; i++, x += u)
			keys[nkey++] = (key_t_){ (int16_t)x, (int16_t)(KEYS_Y + 8 + r * KH), (int16_t)u,
						 (uint8_t)(caps && !sym ? toupper((unsigned char)s[i]) : s[i]) };
	}
	int y3 = KEYS_Y + 8 + 3 * KH, y4 = KEYS_Y + 8 + 4 * KH, side = (LCD_W - 6 - 7 * u) / 2;
	if (mode == ED_TEXT && !sym)
		keys[nkey++] = (key_t_){ 3, (int16_t)y3, (int16_t)side, KEY_SHIFT };
	else if (mode != ED_TEXT)
		keys[nkey++] = (key_t_){ 3, (int16_t)y3, (int16_t)side, '-' };
	keys[nkey++] = (key_t_){ (int16_t)(LCD_W - 3 - side), (int16_t)y3, (int16_t)side, KEY_ERASE };
	int x = 3;
	if (mode == ED_TEXT) {
		keys[nkey++] = (key_t_){ (int16_t)x, (int16_t)y4, 96, KEY_SYM };
		x += 96;
		keys[nkey++] = (key_t_){ (int16_t)x, (int16_t)y4, 58, ',' };
		x += 58;
	}
	int dw = 132, dot = mode == ED_CALL ? 0 : 58;
	if (mode != ED_CALL)
		keys[nkey++] = (key_t_){ (int16_t)x, (int16_t)y4, (int16_t)(LCD_W - 3 - dw - dot - x), KEY_SPACE };
	if (dot)
		keys[nkey++] = (key_t_){ (int16_t)(LCD_W - 3 - dw - dot), (int16_t)y4, (int16_t)dot, '.' };
	if (mode == ED_CALL)
		keys[nkey++] = (key_t_){ 3, (int16_t)y4, (int16_t)(LCD_W - 6), KEY_DONE };
	else
		keys[nkey++] = (key_t_){ (int16_t)(LCD_W - 3 - dw), (int16_t)y4, (int16_t)dw, KEY_DONE };
}

static int key_at(int x, int y)		// the nearest key: there are no gaps to miss into
{
	int best = -1;
	long bd = 1L << 30;
	for (int i = 0; i < nkey; i++) {
		int dx = x < keys[i].x ? keys[i].x - x : x > keys[i].x + keys[i].w ? x - keys[i].x - keys[i].w : 0;
		int dy = y < keys[i].y ? keys[i].y - y : y > keys[i].y + KH ? y - keys[i].y - KH : 0;
		long d = (long)dx * dx + (long)dy * dy;
		if (d < bd) {
			bd = d;
			best = i;
		}
	}
	return best;
}

static int lay(int w)			// where each letter of the text goes: the line it is on and how far along it
{
	int n = (int)strlen(txt), x = 0, line = 0, start = 0, sp = -1;
	for (int i = 0; i <= n; i++) {
		if (i < n) {
			int a = f34.g[(uint8_t)txt[i]].adv;
			if (x + a > w && i > start && txt[i] != ' ') {
				int from = sp >= start ? sp + 1 : i;
				line++;
				x = 0;
				for (int k = from; k < i; k++) {
					px[k] = (int16_t)x;
					py[k] = (int16_t)line;
					x += f34.g[(uint8_t)txt[k]].adv;
				}
				start = from;
			}
		}
		px[i] = (int16_t)x;
		py[i] = (int16_t)line;
		if (i < n) {
			if (txt[i] == ' ')
				sp = i;
			x += f34.g[(uint8_t)txt[i]].adv;
		}
	}
	return line + 1;
}

static void finish(void)
{
	void (*cb)(const char *, void *) = tcb;
	void *ctx = tctx;
	static char out[TXT + 1];
	snprintf(out, sizeof(out), "%s", txt);
	ui_pop();
	if (cb)
		cb(out, ctx);
}

static void type(uint8_t c)
{
	int n = (int)strlen(txt);
	switch (c) {
	case KEY_SHIFT:
		if (lock) {
			lock = false;
			shift = 0;
		} else if (shift && hw_ms() - shift_ms < 400u) {
			lock = true;
		} else {
			shift = !shift;
		}
		shift_ms = hw_ms();
		return;
	case KEY_SYM: sym = !sym; return;
	case KEY_DONE: finish(); return;
	case KEY_ERASE:
		if (cur > 0) {
			memmove(txt + cur - 1, txt + cur, (size_t)(n - cur + 1));
			cur--;
		}
		auto_shift();
		return;
	default: break;
	}
	if (n >= max) {
		hw_buzz(30);
		return;
	}
	memmove(txt + cur + 1, txt + cur, (size_t)(n - cur + 1));
	txt[cur++] = (char)c;
	if (c == ' ' && sym)
		sym = false;		// a mark, then back to the letters
	auto_shift();
}

static void commit(int f)
{
	if (!kf[f].on || kf[f].spent || kf[f].key < 0)
		return;
	kf[f].spent = true;
	uint8_t c = keys[kf[f].key].c;
	type(c);
	put_keys();
	ui_dirty();
}

static bool ed_touch(scr_t *s, int f, int ev, int x, int y, uint32_t ms)
{
	(void)s;
	if (ev == TOUCH_DOWN) {
		if (y < KEYS_Y - 10) {	// in the text: the cursor goes to the letter nearest
			int line = (y - FIELD_Y - 14) / f34.line, best = -1, bd = 1 << 30, n = (int)strlen(txt);
			for (int i = 0; i <= n; i++) {
				int d = abs(px[i] - (x - FIELD_X - 18)) + (abs(py[i] - line) << 12);
				if (d < bd) {
					bd = d;
					best = i;
				}
			}
			cur = best < 0 ? n : best;
			ui_dirty();
			return false;
		}
		for (int k = 0; k < HW_FINGERS; k++)
			if (k != f)
				commit(k);
		if (!ui_shown(&ed))	// that was Done
			return false;
		kf[f].on = true;
		kf[f].spent = false;
		kf[f].key = key_at(x, y);
		kf[f].t0 = kf[f].rep = ms;
		ui_dirty();
		return true;
	}
	if (ev == TOUCH_MOVE) {
		int k = key_at(x, y);
		if (!kf[f].spent && k != kf[f].key) {
			kf[f].key = k;
			kf[f].t0 = ms;
			ui_dirty();
		}
		return true;
	}
	if (ui_top() == &ed)
		commit(f);
	kf[f].on = false;
	ui_dirty();
	return true;
}

static void ed_tick(scr_t *s)
{
	(void)s;
	uint32_t now = hw_ms();
	for (int f = 0; f < HW_FINGERS; f++) {
		if (!kf[f].on || kf[f].key < 0 || keys[kf[f].key].c != KEY_ERASE)
			continue;
		if (now - kf[f].t0 > 420u && now - kf[f].rep > 70u) {	// held: it goes on erasing
			kf[f].rep = now;
			kf[f].spent = true;
			type(KEY_ERASE);
			put_keys();
			ui_dirty();
		}
	}
	static uint32_t blink;
	if (now / 530u != blink) {
		blink = now / 530u;
		ui_dirty();
	}
}

static void ed_draw(scr_t *s)
{
	(void)s;
	int lines = lay(FIELD_W - 36), show = lines < 2 ? 1 : lines;
	int fh = show * f34.line + 28, n = (int)strlen(txt);
	d_round(FIELD_X, FIELD_Y, FIELD_W, fh, 18, th.card);
	d_frame(FIELD_X, FIELD_Y, FIELD_W, fh, 18, 3, th_night ? th.fg : th.acc);
	for (int i = 0; i < n; i++) {
		char c[2] = { txt[i], 0 };
		d_text(&f34, FIELD_X + 18 + px[i], FIELD_Y + 14 + py[i] * f34.line, c, th.fg);
	}
	if (hw_ms() / 530u % 2u == 0)
		d_fill(FIELD_X + 17 + px[cur], FIELD_Y + 18 + py[cur] * f34.line, 3, f34.line - 8, th_night ? th.fg : th.acc);
	char b[24];
	snprintf(b, sizeof(b), "%d / %d", n, max);
	int y = FIELD_Y + fh + 10;
	d_text_r(&f24, LCD_W - FIELD_X - 8, y, b, n >= max ? th.warn : th.dim);
	if (hint[0])
		d_wrap(&f24, FIELD_X + 8, y, FIELD_W - 130, hint, th.dim, 5, false, true);
	// the keyboard
	d_fill(0, KEYS_Y, LCD_W, KEYS_H, th.panel);
	d_fill(0, KEYS_Y, LCD_W, 2, th.line);
	for (int i = 0; i < nkey; i++) {
		key_t_ *k = &keys[i];
		bool down = false;
		for (int f = 0; f < HW_FINGERS; f++)
			down |= kf[f].on && kf[f].key == i;
		bool act = k->c == KEY_SHIFT || k->c == KEY_ERASE || k->c == KEY_SYM;
		uint16_t bg = k->c == KEY_DONE ? th.acc : act ? d_mix(th.panel, th.dim, 9) : th.card;
		if (down)
			bg = k->c == KEY_DONE ? d_mix(th.acc, th.bg, 9) : th.press;
		if (k->c == KEY_SHIFT && (shift || lock))
			bg = th_night ? th.acc : d_mix(th.card, th.acc, 10);
		d_round(k->x + 3, k->y + 4, k->w - 6, KH - 8, 12, bg);
		int cx = k->x + k->w / 2, cy = k->y + KH / 2;
		if (k->c == KEY_SHIFT) {
			d_icon(lock ? IC_LOCK : IC_SHIFT, 48, cx - 24, cy - 24, th.fg);
		} else if (k->c == KEY_ERASE) {
			d_icon(IC_ERASE, 48, cx - 24, cy - 24, th.fg);
		} else if (k->c == KEY_SYM) {
			d_text_c(&f28, cx, cy - f28.line / 2, sym ? "ABC" : "#+=", th.fg);
		} else if (k->c == KEY_DONE) {
			d_text_c(&f28, cx, cy - f28.line / 2, done_word, th.accfg);
		} else if (k->c == KEY_SPACE) {
			d_text_c(&f24, cx, cy - f24.line / 2, "space", th.dim);
		} else {
			char c[2] = { (char)k->c, 0 };
			d_text_c(&f34, cx, cy - f34.line / 2, c, th.fg);
		}
	}
	for (int f = 0; f < HW_FINGERS; f++) {	// what is under the finger, above it
		if (!kf[f].on || kf[f].spent || kf[f].key < 0 || keys[kf[f].key].c <= ' ')
			continue;
		key_t_ *k = &keys[kf[f].key];
		int w = 84, x = k->x + k->w / 2 - w / 2, yy = k->y - 92;
		if (x < 4)
			x = 4;
		if (x > LCD_W - 4 - w)
			x = LCD_W - 4 - w;
		d_round(x, yy, w, 92, 18, th.acc);
		char c[2] = { (char)k->c, 0 };
		d_text_c(&f44b, x + w / 2, yy + 16, c, th.accfg);
	}
}

static void ed_show(scr_t *s)
{
	(void)s;
	memset(kf, 0, sizeof(kf));
	put_keys();
}

void ui_edit_text(const char *title, const char *h, const char *init, int mx, int md, const char *done,
		  void (*cb)(const char *, void *), void *ctx)
{
	snprintf(ttl, sizeof(ttl), "%s", title);
	snprintf(hint, sizeof(hint), "%s", h ? h : "");
	snprintf(done_word, sizeof(done_word), "%s", done && done[0] ? done : "Done");
	max = mx > TXT ? TXT : mx;
	snprintf(txt, sizeof(txt), "%.*s", max, init ? init : "");
	cur = (int)strlen(txt);
	mode = md;
	tcb = cb;
	tctx = ctx;
	sym = lock = false;
	shift = 0;
	auto_shift();
	ed = (scr_t){ .title = ttl, .draw = ed_draw, .touch = ed_touch, .tick = ed_tick, .show = ed_show,
		      .flags = SCR_PLAIN | SCR_NOTABS };
	ui_push(&ed);
}

// ---- Numbers ------------------------------------------------------------------------------------------------------
static scr_t nu;
static char nttl[48], unit[24], typed[16];
static int32_t nv, nlo, nhi, nstep;
static int ndec;
static bool neg;
static void (*ncb)(int32_t, void *);
static void *nctx;
enum { NU_KEY = 1, NU_DOT, NU_SIGN, NU_ERASE, NU_LESS, NU_MORE, NU_DONE };

static void fmt_num(char *b, size_t n, int32_t v)
{
	int32_t p = 1;
	for (int i = 0; i < ndec; i++)
		p *= 10;
	uint32_t a = (uint32_t)(v < 0 ? -(int64_t)v : v);
	if (ndec)
		snprintf(b, n, "%s%lu.%0*lu", v < 0 ? T_MINUS : "", (unsigned long)(a / (uint32_t)p), ndec,
			 (unsigned long)(a % (uint32_t)p));
	else
		snprintf(b, n, "%s%lu", v < 0 ? T_MINUS : "", (unsigned long)a);
}

// What has been typed, as a number. False: it isn't one yet
static bool typed_value(int32_t *v)
{
	int64_t a = 0;
	int frac = -1, digits = 0;
	for (const char *p = typed; *p; p++) {
		if (*p == '.') {
			frac = 0;
			continue;
		}
		if (frac >= ndec)
			continue;
		a = a * 10 + (*p - '0');
		digits++;
		if (frac >= 0)
			frac++;
		if (a > 4000000000ll)
			return false;
	}
	for (int i = frac < 0 ? 0 : frac; i < ndec; i++)
		a *= 10;
	if (!digits || a > INT32_MAX)
		return false;
	*v = (int32_t)(neg ? -a : a);
	return true;
}

static void range_text(char *b, size_t n)
{
	char lo[16], hi[16];
	fmt_num(lo, sizeof(lo), nlo);
	fmt_num(hi, sizeof(hi), nhi);
	snprintf(b, n, "%s to %s", lo, hi);
}

static void nu_tap(scr_t *s, int id, int arg)
{
	(void)s;
	size_t n = strlen(typed);
	switch (id) {
	case NU_KEY:
		if (n < sizeof(typed) - 2) {
			const char *dot = strchr(typed, '.');
			if (dot && (int)strlen(dot + 1) >= ndec)
				break;
			if (n == 1 && typed[0] == '0')	// 05 is 5
				n = 0;
			typed[n] = (char)('0' + arg);
			typed[n + 1] = 0;
		}
		break;
	case NU_DOT:
		if (!strchr(typed, '.') && n < sizeof(typed) - 2) {
			if (!n)
				typed[n++] = '0';
			typed[n] = '.';
			typed[n + 1] = 0;
		}
		break;
	case NU_SIGN:
		if (typed[0])
			neg = !neg;
		else if (-(int64_t)nv >= nlo && -(int64_t)nv <= nhi)
			nv = -nv;
		break;
	case NU_ERASE:
		if (n)
			typed[n - 1] = 0;
		if (!typed[0])
			neg = false;
		break;
	case NU_LESS:
	case NU_MORE: {
		int32_t v = nv;
		if (typed[0] && !typed_value(&v))
			v = nv;
		typed[0] = 0;
		neg = false;
		int64_t w = (int64_t)v + (id == NU_LESS ? -nstep : nstep);
		nv = (int32_t)(w < nlo ? nlo : w > nhi ? nhi : w);
		break;
	}
	case NU_DONE: {
		int32_t v = nv;
		if (typed[0] && !typed_value(&v))
			v = INT32_MIN;
		if (v < nlo || v > nhi) {
			char r[64];
			range_text(r, sizeof(r));
			ui_toast("It goes from %s", r);
			break;
		}
		void (*cb)(int32_t, void *) = ncb;
		void *ctx = nctx;
		ui_pop();
		if (cb)
			cb(v, ctx);
		break;
	}
	default: break;
	}
}

static void nu_draw(scr_t *s)
{
	(void)s;
	char b[24], r[64];
	if (typed[0])
		snprintf(b, sizeof(b), "%s%s", neg ? T_MINUS : "", typed);
	else
		fmt_num(b, sizeof(b), nv);
	int y = UI_BODY_Y + 56;
	const font_t *f = d_textw(&f72b, b) <= 304 ? &f72b : &f44b;	// between the two buttons
	d_text_c(f, LCD_W / 2, y + (f72b.line - f->line) / 2, b, th.fg);
	d_text_c(&f28, LCD_W / 2, y + 96, unit, th.dim);
	range_text(r, sizeof(r));
	d_text_c(&f24, LCD_W / 2, y + 138, r, th.dim);
	int by = y + 6;
	for (int i = 0; i < 2; i++) {
		int id = i ? NU_MORE : NU_LESS, x = i ? LCD_W - 20 - 88 : 20;
		d_disc((float)x + 44, (float)by + 44, 44, ui_down(id, 0) ? th.press : th.card);
		d_ring((float)x + 44, (float)by + 44, 44, 2, th.line);
		d_icon(i ? IC_PLUS : IC_MINUS, 48, x + 20, by + 20, th.fg);
		ui_zone(id, 0, x - 10, by - 10, 108, 108, Z_REPEAT);
	}
	static const char *const cap[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "", "0", "" };
	int gy = y + 206, w = (LCD_W - 2 * 20 - 2 * 12) / 3, h = 112;
	for (int i = 0; i < 12; i++) {
		int x = 20 + (i % 3) * (w + 12), ky = gy + (i / 3) * (h + 12);
		if (i == 9 && !ndec && nlo >= 0)
			continue;
		int id = i == 9 ? (ndec ? NU_DOT : NU_SIGN) : i == 11 ? NU_ERASE : NU_KEY, arg = i == 10 ? 0 : i + 1;
		if (id != NU_KEY)
			arg = 0;
		d_round(x, ky, w, h, 20, ui_down(id, arg) ? th.press : th.card);
		d_frame(x, ky, w, h, 20, 2, th.line);
		if (i == 11)
			d_icon(IC_ERASE, 48, x + (w - 48) / 2, ky + (h - 48) / 2, th.fg);
		else
			d_text_c(&f44b, x + w / 2, ky + (h - f44b.line) / 2, i == 9 ? (ndec ? "." : "+/" T_MINUS) : cap[i], th.fg);
		ui_zone(id, arg, x, ky, w, h, i == 11 ? Z_REPEAT : 0);
	}
	if (ndec && nlo < 0)		// both a point and a sign: the sign has a button of its own, above the pad
		ui_button(NU_SIGN, 0, 20, y + 122, 104, 64, IC_NONE, "+/" T_MINUS, B_PLAIN, false);
	ui_button(NU_DONE, 0, 20, gy + 4 * (h + 12) + 14, LCD_W - 40, 92, IC_NONE, "Done", B_MAIN, false);
}

void ui_edit_num(const char *title, int32_t v, int32_t lo, int32_t hi, int32_t step, int decimals, const char *un,
		 void (*cb)(int32_t, void *), void *ctx)
{
	snprintf(nttl, sizeof(nttl), "%s", title);
	snprintf(unit, sizeof(unit), "%s", un ? un : "");
	nv = v < lo ? lo : v > hi ? hi : v;
	nlo = lo;
	nhi = hi;
	nstep = step;
	ndec = decimals;
	neg = false;
	typed[0] = 0;
	ncb = cb;
	nctx = ctx;
	nu = (scr_t){ .title = nttl, .draw = nu_draw, .tap = nu_tap, .flags = SCR_PLAIN | SCR_NOTABS };
	ui_push(&nu);
}
