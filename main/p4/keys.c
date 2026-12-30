// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The editors: a keyboard along the bottom for text, with the figures always on it (this is a radio: callsigns), and
// a number pad. A key is typed when the finger comes up, so it can be slid onto the right one first (the key under it
// is shown above it), or as soon as another finger goes down, so two thumbs can be quick. A tap in the text puts the
// cursor there. Held sideways the keyboard is as wide and lower, with the figures in a block of their own at its right.
// With LilyGO's keyboard board on there is none on the screen, and all of the text is in view.
// The keyboard is there by itself too, for a page that has something of its own to be typed into (the web browser's).
#include "ui.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TXT	1500		// letters, at the most

// ---- Text ---------------------------------------------------------------------------------------------------------
enum { KEY_SHIFT = 1, KEY_ERASE, KEY_SYM, KEY_DONE, KEY_SPACE = ' ' };	// the rest are their characters
typedef struct { int16_t x, y, w; uint8_t c; } key_t_;

// Where things are. Upright a row of keys is 88 tall and there are five; sideways there are four, clear of the camera's hole
static struct {
	int way;			// ... for this
	bool real;			// the keys are LilyGO's: none on the screen, but for the one to finish with
	int x, y, w, lines;		// the field: its text can be this many lines at once
	int kx, kw, ky, kh;		// the keyboard: its keys are between these, from there on down, a row so tall
} at = { .way = -1 };

static scr_t ed;
static char ttl[48], hint[96], done_word[12], txt[TXT + 1];
static int max, mode, cur;
static void (*tcb)(const char *, void *);
static void *tctx;
static bool sym, lock;
#define WORDS (mode == ED_TEXT || mode == ED_PLAIN || mode == ED_LETTER)
#define ALL_MARKS (mode == ED_PLAIN || mode == ED_LETTER)
static uint8_t shift;			// 1: the next letter only
static uint32_t shift_ms;
static key_t_ keys[48];
static int nkey;
static struct { int key; bool on, spent; uint32_t t0, rep; } kf[HW_FINGERS];
static int16_t px[TXT + 2], py[TXT + 2];
static int first;			// the line of the text that is at the top of the field
static void (*typed_)(int c);		// the keyboard is there by itself: what is typed goes there

static bool places(void)		// true: they have changed
{
	if (at.way == d_way && at.real == hw_kb_there())
		return false;
	at.way = d_way;
	at.real = hw_kb_there();
	if (at.real) {
		at.x = at.kx = ui_wide() ? UI_HOLE_END + 4 : 24;
		at.w = at.kw = D_W - 2 * at.x;
		at.y = UI_BODY_Y + (ui_wide() ? 8 : 20);
		at.lines = 6;
		at.kh = 80;
		at.ky = D_H - at.kh - 16;
	} else if (ui_wide()) {
		at.x = at.kx = UI_HOLE_END + 4;
		at.w = at.kw = D_W - 2 * at.x;
		at.y = UI_BODY_Y + 4;
		at.lines = 2;
		at.kh = 74;
		at.ky = D_H - 4 * at.kh - 12;
	} else {
		at.x = 24;
		at.w = LCD_W - 2 * at.x;
		at.y = UI_BODY_Y + 20;
		at.kx = 0;
		at.kw = LCD_W;
		at.kh = 88;
		at.ky = LCD_H - 5 * at.kh - 20;
		at.lines = (at.ky - at.y - 28 - 44) / f34.line;	// (and how much there is of it under them)
	}
	return true;
}

static void auto_shift(void)		// a capital starts a sentence
{
	if (!WORDS || lock)
		return;
	if (mode == ED_PLAIN) {
		shift = 0;
		return;
	}
	int i = cur;
	while (i > 0 && txt[i - 1] == ' ')
		i--;
	shift = i == 0 || txt[i - 1] == '\n' || (i < cur && strchr(".!?", txt[i - 1])) ? 1 : 0;
}

static void key(int x, int y, int w, uint8_t c)
{
	keys[nkey++] = (key_t_){ (int16_t)x, (int16_t)y, (int16_t)w, c };
}

static void put_keys(void)
{
	static const char *const low[4] = { "1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm" };
	static const char *const sm[4] = { "1234567890", "-/:;()&@\"'", ".,?!+=*%#$", "<>[]_^\\" };
	bool caps = !WORDS || shift || lock;
	places();
	nkey = 0;
	if (at.real) {
		key(at.kx + at.kw - 240, at.ky + 4, 240, KEY_DONE);
		return;
	}
	// the letters' own part of the keyboard: all of it, or sideways what the figures leave
	const bool wide = ui_wide();
	const int pad = wide ? 3 * 80 : 0, x0 = at.kx, x1 = at.kx + at.kw - (wide ? pad + 20 : 0), all = x1 - x0;
	int u = (all - 6) / 10, y = at.ky + 8;
	for (int r = wide ? 1 : 0; r < 4; r++, y += at.kh) {
		const char *s = !sym || !WORDS ? low[r] : r == 3 && ALL_MARKS && caps ? "{}|~`" : sm[r];
		int n = (int)strlen(s), x = x0 + (all - n * u) / 2;
		for (int i = 0; i < n; i++, x += u)
			key(x, y, u, (uint8_t)(caps && !sym ? toupper((unsigned char)s[i]) : s[i]));
	}
	int y3 = y - at.kh, y4 = y, side = (all - 6 - 7 * u) / 2;
	if (WORDS && (!sym || ALL_MARKS))
		key(x0 + 3, y3, side, KEY_SHIFT);
	else if (!WORDS)
		key(x0 + 3, y3, side, '-');
	key(x1 - 3 - side, y3, side, KEY_ERASE);
	int x = x0 + 3;
	if (WORDS) {
		key(x, y4, 96, KEY_SYM);
		x += 96;
		key(x, y4, 58, ',');
		x += 58;
	}
	int dw = 132, dot = mode == ED_CALL ? 0 : 58, ret = mode == ED_LETTER ? 72 : 0;
	if (mode != ED_CALL)
		key(x, y4, x1 - 3 - dw - ret - dot - x, KEY_SPACE);
	if (dot)
		key(x1 - 3 - dw - ret - dot, y4, dot, '.');
	if (ret)
		key(x1 - 3 - dw - ret, y4, ret, '\n');
	if (mode == ED_CALL)
		key(x0 + 3, y4, all - 6, KEY_DONE);
	else
		key(x1 - 3 - dw, y4, dw, KEY_DONE);
	if (wide) {			// 1 to 9 as on a telephone, and under them 0, in a text with what a callsign has beside it
		x = x1 + 20;
		for (int i = 0; i < 9; i++)
			key(x + i % 3 * 80, at.ky + 8 + i / 3 * at.kh, 80, (uint8_t)('1' + i));
		if (WORDS) {
			key(x, y4, 80, '-');
			key(x + 80, y4, 80, '0');
			key(x + 160, y4, 80, '/');
		} else {
			key(x, y4, pad, '0');
		}
	}
}

static int key_at(int x, int y)		// the nearest key: there are no gaps to miss into
{
	int best = -1;
	long bd = 1L << 30;
	for (int i = 0; i < nkey; i++) {
		int dx = x < keys[i].x ? keys[i].x - x : x > keys[i].x + keys[i].w ? x - keys[i].x - keys[i].w : 0;
		int dy = y < keys[i].y ? keys[i].y - y : y > keys[i].y + at.kh ? y - keys[i].y - at.kh : 0;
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
			if (txt[i] != '\n' && x + a > w && i > start && txt[i] != ' ') {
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
		if (i < n && txt[i] == '\n') {
			line++;
			x = 0;
			start = i + 1;
		} else if (i < n) {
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
	case KEY_DONE:
		if (typed_)
			typed_('\n');
		else
			finish();
		return;
	case KEY_ERASE:
		if (typed_) {
			typed_(8);
			return;
		}
		if (cur > 0) {
			memmove(txt + cur - 1, txt + cur, (size_t)(n - cur + 1));
			cur--;
		}
		auto_shift();
		return;
	default: break;
	}
	if (typed_) {
		if (c == ' ')
			sym = false;
		shift = 0;
		typed_(c);
		return;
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

// ---- Typed on LilyGO's keyboard ----
static bool in_text(int c)		// the letters that the keyboard on the screen has: some others mean something else on the air
{
	return c >= ' ' && c <= '~' && !strchr("`{|}~", c);
}
static bool takes(int c)
{
	return (ALL_MARKS && c >= ' ' && c <= '~') || (in_text(c) && (mode == ED_TEXT || isalnum(c) || c == '-' || (mode == ED_NAME && (c == ' ' || c == '.'))));
}
const char *ui_types(const hw_key_t *k)
{
	static char t[2];
	if (!k->down || k->again || k->key == ' ' || k->mods & (KB_CTRL | KB_ALT) || !in_text(k->key))
		return NULL;
	t[0] = (char)k->key;
	return t;
}
static void line_by(int by)		// the cursor a line up or down, to the letter that is nearest there
{
	const int n = (int)strlen(txt), line = py[cur] + by;
	int best = by < 0 ? 0 : n, bd = 1 << 30;
	for (int i = 0; i <= n; i++)
		if (py[i] == line && abs(px[i] - px[cur]) < bd) {
			bd = abs(px[i] - px[cur]);
			best = i;
		}
	cur = best;
}
static bool ed_key(scr_t *s, const hw_key_t *k)
{
	(void)s;
	const int n = (int)strlen(txt);
	if (k->key == KB_ESC)
		return false;			// (back, as ever)
	if (!k->down)
		return true;
	switch (k->key) {
	case K_ENTER:
		if (mode == ED_LETTER && !(k->mods & KB_CTRL)) {
			type('\n');
			break;
		}
		if (!k->again)
			finish();
		return true;
	case K_BKSP:
		do {				// with Ctrl a word at a time
			type(KEY_ERASE);
		} while (k->mods & KB_CTRL && cur > 0 && txt[cur - 1] != ' ');
		break;
	case K_LEFT: cur -= cur > 0; break;
	case K_RIGHT: cur += cur < n; break;
	case K_UP: line_by(-1); break;
	case K_DOWN: line_by(1); break;
	case KB_HOME: cur = 0; break;
	case KB_END: cur = n; break;
	default:
		if (k->key < ' ' || k->key > '~')
			break;
		if (!takes(k->key)) {
			if (!k->again)
				hw_buzz(30);
			break;
		}
		sym = false;
		type((uint8_t)(WORDS ? k->key : toupper(k->key)));
		break;
	}
	put_keys();
	ui_dirty();
	return true;
}

// A finger on the keys. False: it isn't any concern of theirs
static bool on_keys(int f, int ev, int x, int y, uint32_t ms)
{
	if (ev == TOUCH_DOWN) {
		for (int k = 0; k < HW_FINGERS; k++)
			if (k != f)
				commit(k);
		if (!typed_ && !ui_shown(&ed))	// that was Done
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
	if (typed_ || ui_top() == &ed)
		commit(f);
	kf[f].on = false;
	ui_dirty();
	return true;
}

static bool ed_touch(scr_t *s, int f, int ev, int x, int y, uint32_t ms)
{
	(void)s;
	if (ev == TOUCH_DOWN) {
		if (y < at.ky - 10) {	// in the text: the cursor goes to the letter nearest
			int line = (y - at.y - 14) / f34.line + first, best = -1, bd = 1 << 30, n = (int)strlen(txt);
			for (int i = 0; i <= n; i++) {
				int d = abs(px[i] - (x - at.x - 18)) + (abs(py[i] - line) << 12);
				if (d < bd) {
					bd = d;
					best = i;
				}
			}
			cur = best < 0 ? n : best;
			ui_dirty();
			return false;
		}
		return on_keys(f, ev, x, y, ms);
	}
	return on_keys(f, ev, x, y, ms);
}

static void keys_tick(void)
{
	uint32_t now = hw_ms();
	if (at.real != hw_kb_there()) {		// put on, or pulled off, in the middle of it
		memset(kf, 0, sizeof(kf));
		put_keys();
		ui_dirty();
	}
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
}

static void ed_tick(scr_t *s)
{
	(void)s;
	static uint32_t blink;
	keys_tick();
	if (hw_ms() / 530u != blink) {
		blink = hw_ms() / 530u;
		ui_dirty();
	}
}

static void draw_keys(void);

static void ed_draw(scr_t *s)
{
	(void)s;
	if (at.way != d_way || at.real != hw_kb_there())
		put_keys();
	int lines = lay(at.w - 36), show = mode == ED_LETTER ? 6 : at.real && max > 40 ? 3 : 1, n = (int)strlen(txt);
	show = lines > show ? lines : show;
	show = show > at.lines ? at.lines : show;
	const int edge = ui_wide() ? 8 : 14, fh = show * f34.line + 2 * edge;
	// (sideways it holds two lines: those about the cursor)
	first = py[cur] < first ? py[cur] : py[cur] >= first + show ? py[cur] - show + 1 : first;
	first = lines <= show ? 0 : first > lines - show ? lines - show : first;
	d_round(at.x, at.y, at.w, fh, 18, th.card);
	d_frame(at.x, at.y, at.w, fh, 18, 3, th_night ? th.fg : th.acc);
	for (int i = 0; i < n; i++) {
		char c[2] = { txt[i], 0 };
		if (py[i] >= first && py[i] < first + show && txt[i] != '\n')
			d_text(&f34, at.x + 18 + px[i], at.y + edge + (py[i] - first) * f34.line, c, th.fg);
	}
	if (hw_ms() / 530u % 2u == 0)
		d_fill(at.x + 17 + px[cur], at.y + edge + 4 + (py[cur] - first) * f34.line, 3, f34.line - 8, th_night ? th.fg : th.acc);
	char b[24];
	snprintf(b, sizeof(b), "%d / %d", n, max);
	int y = at.y + fh + (ui_wide() ? 4 : 10);
	if (at.real) {
		// what it is for and how long it may be under it; what the keys do beside the one that is left on the screen
		d_text_r(&f24, at.x + at.w - 8, y + 4, b, n >= max ? th.warn : th.dim);
		if (hint[0])
			d_wrap(&f24, at.x + 8, y + 4, at.w - 160, hint, th.dim, 3, false, true);
		char say[64];
		snprintf(say, sizeof(say), "%sEnter: %s" "   " T_DOT "   " "Esc: back", mode == ED_LETTER ? "Ctrl " : "", done_word);
		d_text_fit(&f24, at.x + 8, at.ky + (at.kh - f24.line) / 2 + 4, at.w - 270, say, th.dim);
	} else if (!ui_wide()) {
		d_text_r(&f24, at.x + at.w - 8, y, b, n >= max ? th.warn : th.dim);
		if (hint[0])
			d_wrap(&f24, at.x + 8, y, at.w - 130, hint, th.dim, 5, false, true);
	} else if (show < 2) {			// (with two lines there is no room for it: how long it may be shows when it is full)
		d_text_r(&f24, at.x + at.w - 8, y, b, n >= max ? th.warn : th.dim);
		if (hint[0])
			d_text_fit(&f24, at.x + 8, y, at.w - 150, hint, th.dim);
	} else if (n >= max - 20) {
		d_plate(&f24, at.x + at.w - 26 - d_textw(&f24, b), at.y + fh - 20, b, n >= max ? th.warn : th.dim, th.card);
	}
	draw_keys();
}

static void draw_keys(void)
{
	if (!at.real) {
		d_fill(0, at.ky, D_W, D_H - at.ky, th.panel);
		d_fill(0, at.ky, D_W, 2, th.line);
	}
	for (int i = 0; i < nkey; i++) {
		key_t_ *k = &keys[i];
		bool down = false;
		for (int f = 0; f < HW_FINGERS; f++)
			down |= kf[f].on && kf[f].key == i;
		bool act = k->c == KEY_SHIFT || k->c == KEY_ERASE || k->c == KEY_SYM || k->c == '\n';
		uint16_t bg = k->c == KEY_DONE ? th.acc : act ? d_mix(th.panel, th.dim, 9) : th.card;
		if (down)
			bg = k->c == KEY_DONE ? d_mix(th.acc, th.bg, 9) : th.press;
		if (k->c == KEY_SHIFT && (shift || lock))
			bg = th_night ? th.acc : d_mix(th.card, th.acc, 10);
		d_round(k->x + 3, k->y + 4, k->w - 6, at.kh - 8, 12, bg);
		int cx = k->x + k->w / 2, cy = k->y + at.kh / 2;
		if (k->c == KEY_SHIFT) {
			d_icon(lock ? IC_LOCK : IC_SHIFT, 48, cx - 24, cy - 24, th.fg);
		} else if (k->c == KEY_ERASE) {
			d_icon(IC_ERASE, 48, cx - 24, cy - 24, th.fg);
		} else if (k->c == '\n') {	// down, and back to the left
			d_fill(cx + 15, cy - 14, 4, 20, th.fg);
			d_fill(cx - 12, cy + 4, 31, 4, th.fg);
			d_tri((float)cx - 20, (float)cy + 6, (float)cx - 9, (float)cy - 4, (float)cx - 9, (float)cy + 16, th.fg);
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
		if (x > D_W - 4 - w)
			x = D_W - 4 - w;
		d_round(x, yy, w, 92, 18, th.acc);
		char c[2] = { (char)k->c, 0 };
		d_text_c(&f44b, x + w / 2, yy + 16, c, th.accfg);
	}
}

static bool ed_back(scr_t *s)		// out of a letter: what was typed isn't lost
{
	(void)s;
	finish();
	return true;
}

static void ed_show(scr_t *s)
{
	(void)s;
	typed_ = NULL;
	memset(kf, 0, sizeof(kf));
	at.way = -1;
	first = 0;
	put_keys();
}

// ---- The keyboard by itself -----------------------------------------------------------------------------------------
void ui_keys_up(const char *done, void (*typed)(int c))
{
	snprintf(done_word, sizeof(done_word), "%s", done);
	mode = ED_PLAIN;
	sym = lock = false;
	shift = 0;
	typed_ = typed;
	memset(kf, 0, sizeof(kf));
	at.way = -1;
	put_keys();
}
int ui_keys_top(void)
{
	if (at.way != d_way || at.real != hw_kb_there())
		put_keys();
	return at.real ? D_H : at.ky;
}
void ui_keys_draw(void)
{
	if (ui_keys_top() < D_H)
		draw_keys();
}
bool ui_keys_touch(int finger, int ev, int x, int y, uint32_t ms) { return on_keys(finger, ev, x, y, ms); }
void ui_keys_tick(void) { keys_tick(); }

#ifndef ESP_PLATFORM
bool ui_find_key(int c, int *x, int *y)	// c: a letter, a figure or a mark, 8 to erase, 14 for the shift, 15 for the marks, '\r' for a new line, '\n' for the last one
{
	const int k = c == 8 ? KEY_ERASE : c == 14 ? KEY_SHIFT : c == 15 ? KEY_SYM : c == '\r' ? '\n' : c == '\n' ? KEY_DONE : c;
	for (int i = 0; i < nkey; i++)
		if (keys[i].c == k) {
			*x = keys[i].x + keys[i].w / 2;
			*y = keys[i].y + at.kh / 2;
			return typed_ || ui_top() == &ed;
		}
	return false;
}
#endif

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
	ed = (scr_t){ .title = ttl, .draw = ed_draw, .touch = ed_touch, .tick = ed_tick, .show = ed_show, .key = ed_key, .back = md == ED_LETTER ? ed_back : NULL,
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
	case NU_SIGN:				// (before the figures as well as after them: what is typed next has it)
		if (typed[0] || !nv || -(int64_t)nv < nlo || -(int64_t)nv > nhi) {
			neg = !neg;
		} else {
			nv = -nv;
			neg = nv < 0;
		}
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

static bool nu_key(scr_t *s, const hw_key_t *k)
{
	const int c = k->key;
	if (c == KB_ESC || c == KB_TAB || (ui_marked() && (c == K_ENTER || (c >= K_UP && c <= K_RIGHT))))
		return false;			// (Tab marks the keys on the screen one after another, as on any page)
	if (!k->down || (c == K_ENTER && k->again))
		return true;
	if (c >= '0' && c <= '9')
		nu_tap(s, NU_KEY, c - '0');
	else if (c == '.' || c == ',') {
		if (ndec)
			nu_tap(s, NU_DOT, 0);
	} else if (c == '-') {
		if (nlo < 0)
			nu_tap(s, NU_SIGN, 0);
	} else if (c == K_BKSP)
		nu_tap(s, NU_ERASE, 0);
	else if (c == K_UP || c == K_RIGHT || c == '+' || c == '=')
		nu_tap(s, NU_MORE, 0);
	else if (c == K_DOWN || c == K_LEFT)
		nu_tap(s, NU_LESS, 0);
	else if (c == K_ENTER)
		nu_tap(s, NU_DONE, 0);
	ui_dirty();
	return true;
}

static void nu_draw(scr_t *s)
{
	(void)s;
	char b[24], r[64];
	if (typed[0] || (neg && nv >= 0))
		snprintf(b, sizeof(b), "%s%s", neg ? T_MINUS : "", typed);
	else
		fmt_num(b, sizeof(b), nv);
	const bool side = ui_wide();	// the number at the left then, and what it is typed with at the right
	ui_pane(0);
	int y = UI_BODY_Y + (side ? 92 : 56);
	const font_t *f = d_textw(&f72b, b) <= 304 ? &f72b : &f44b;	// between the two buttons
	d_text_c(f, UI_MID, y + (f72b.line - f->line) / 2, b, th.fg);
	d_text_c(&f28, UI_MID, y + 96, unit, th.dim);
	range_text(r, sizeof(r));
	d_text_c(&f24, UI_MID, y + 138, r, th.dim);
	int by = y + 6;
	for (int i = 0; i < 2; i++) {
		int id = i ? NU_MORE : NU_LESS, x = i ? UI_SIDE + UI_W - 88 : UI_SIDE;
		d_disc((float)x + 44, (float)by + 44, 44, ui_down(id, 0) ? th.press : th.card);
		d_ring((float)x + 44, (float)by + 44, 44, 2, th.line);
		d_icon(i ? IC_PLUS : IC_MINUS, 48, x + 20, by + 20, th.fg);
		ui_zone(id, 0, x - 10, by - 10, 108, 108, Z_REPEAT);
	}
	static const char *const cap[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "", "0", "" };
	if (ndec && nlo < 0)		// both a point and a sign: the sign has a button of its own, above the pad
		ui_button(NU_SIGN, 0, UI_SIDE, y + 122, 104, 64, IC_NONE, "+/" T_MINUS, B_PLAIN, false);
	ui_pane(1);
	int gy = side ? UI_BODY_Y + 12 : y + 206, w = (UI_W - 2 * 12) / 3, h = side ? 68 : 112, g = side ? 10 : 12;
	for (int i = 0; i < 12; i++) {
		int x = UI_SIDE + (i % 3) * (w + 12), ky = gy + (i / 3) * (h + g);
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
	ui_button(NU_DONE, 0, UI_SIDE, gy + 4 * (h + g) + (side ? 2 : 14), UI_W, side ? 76 : 92, IC_NONE, "Done", B_MAIN, false);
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
	nu = (scr_t){ .title = nttl, .draw = nu_draw, .tap = nu_tap, .key = nu_key, .flags = SCR_PLAIN | SCR_NOTABS | SCR_ARROWS };
	ui_push(&nu);
}
