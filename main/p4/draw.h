// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Drawing on the T-Display P4's 540 x 1168 screen: smooth-edged letters, icons, rounded boxes, lines and circles,
// straight into the frame (hw_fb). Text is a byte a character: Latin-1, and in 0x80 to 0x8F the long vowels of te reo
// Maori and a few marks (the T_ strings below). The screen has round corners and a camera hole at the top.
#ifndef DRAW_H
#define DRAW_H

#include <stdbool.h>
#include <stdint.h>
#include "../hw.h"
#include "assets/icon_names.h"

#ifndef DEG
#define DEG "\xB0"
#endif
#define T_AA "\x80"		// a, e, i, o, u with a macron; 0x85 to 0x89 the capitals
#define T_DASH "\x8A"
#define T_APOS "\x8B"
#define T_ELL "\x8C"
#define T_UP "\x8D"
#define T_DOWN "\x8E"
#define T_MINUS "\x8F"
#define T_DOT "\xB7"

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

typedef struct {
	uint32_t off;		// where its bits start
	uint8_t adv;		// how far to the next letter
	int8_t x;		// its box, from the top left of the line: a j starts before it
	uint8_t y, w, h;
} tglyph_t;

typedef struct {
	const tglyph_t *g;
	const uint8_t *bits;	// 4 bits a pixel, a row at a time
	uint8_t px, ascent, line, cap;
} font_t;
// The names are the letters' size in pixels: 24 is about 1.9 mm of letter on this screen. b: bold. f128b: figures only
extern const font_t f24, f28, f34, f34b, f44b, f72b, f128b;
extern const font_t f19m;	// its letters are all 12 wide: for what is laid out in columns

typedef struct {
	uint16_t bg, fg, dim, acc, accfg, bar, barfg, bardim, warn, ok, line, panel, card, press;
} theme_t;
extern theme_t th;
extern bool th_night;
void d_theme(bool night);
uint16_t d_mix(uint16_t under, uint16_t over, int a);	// a: 0 all under .. 32 all over

// How the radio is held: upright, or on its side with its top to your left, or to your right. Everything here is drawn the
// right way up for that, on a screen D_W wide and D_H high; upright that is LCD_W and LCD_H, which stay what the glass is
enum { D_UP, D_LEFT, D_RIGHT };
extern int d_way, d_w, d_h;
#define D_W d_w
#define D_H d_h
void d_turn(int way);			// (and the box below is all of it again)
// Held sideways a page can be drawn in two halves beside each other: from here on 0 is so far from the screen's left edge,
// for everything that is drawn and for the box below, which is all of the screen again. Upright it is always the edge
void d_shift(int by);
int d_shifted(void);
void d_from_glass(int *x, int *y);	// a place on the glass (a finger), as it is on the screen now
// Where a box of the screen lies in the frame: its first dot, and how many it has along and down there. LCD_W a row
uint16_t *d_lies(int x, int y, int w, int h, int *along, int *down);

// Everything is drawn inside this box only
void d_clip(int x, int y, int w, int h);
void d_noclip(void);
void d_clip_get(int *x, int *y, int *w, int *h);

void d_fill(int x, int y, int w, int h, uint16_t c);
void d_tint(int x, int y, int w, int h, uint16_t c, int a);	// c over what is there
// What is there in shades of red, for the night. A photo is only darker; a map drawn dark on light, as on paper, becomes
// light on dark, its lines and names bright on black; and one that is light on dark already stays that way, as bright
enum { RED_PHOTO, RED_PAPER, RED_DARK };
void d_redden(int x, int y, int w, int h, int what);
void d_redden_dots(uint16_t *px, int n, int what);	// ... in a picture that isn't the screen's
void d_round(int x, int y, int w, int h, int r, uint16_t c);	// a box with round corners, filled
void d_round_tint(int x, int y, int w, int h, int r, uint16_t c, int a);
void d_frame(int x, int y, int w, int h, int r, int t, uint16_t c);	// its outline, t thick
void d_disc(float cx, float cy, float r, uint16_t c);
void d_ring(float cx, float cy, float r, float t, uint16_t c);	// r: its outside
void d_line(float x0, float y0, float x1, float y1, float w, uint16_t c);
void d_dash(float x0, float y0, float x1, float y1, float w, float on, float off, uint16_t c);
void d_tri(float x0, float y0, float x1, float y1, float x2, float y2, uint16_t c);
void d_icon(int icon, int size, int x, int y, uint16_t c);	// size: 32, 48 or 64
void d_image(int x, int y, int w, int h, const uint16_t *px, int stride);	// a picture as it is, stride pixels a row

// Text, from the top left of its line. Each returns where the next letter would go, or the height for the wrapped one
int d_text(const font_t *f, int x, int y, const char *s, uint16_t c);
int d_textw(const font_t *f, const char *s);
int d_text_c(const font_t *f, int cx, int y, const char *s, uint16_t c);
int d_text_r(const font_t *f, int right, int y, const char *s, uint16_t c);
int d_text_fit(const font_t *f, int x, int y, int w, const char *s, uint16_t c);	// cut with ... when it is wider
#ifndef ESP_PLATFORM
extern void (*d_cut_short)(const char *s);	// for the tests: told of each that was
#endif
// Wrapped to w, lines at most (0: as many as it takes); center: each line in the middle. draw false: only its height
int d_wrap(const font_t *f, int x, int y, int w, const char *s, uint16_t c, int lines, bool center, bool draw);
// The light round a line of text, for a name straight on the map: this first, then the text over it
void d_glow(const font_t *f, int x, int y, const char *s, uint16_t c);
// On a plate of its own color (a name on the map): x, y its left edge and middle
void d_plate(const font_t *f, int x, int cy, const char *s, uint16_t c, uint16_t plate);
// In a picture that isn't the screen's: w x h of red, green and blue bytes. shade: 255 white letters, 0 black ones
void d_letters(uint8_t *rgb, int w, int h, const font_t *f, int x, int y, const char *s, uint8_t shade);

// Text from elsewhere (UTF-8, or Latin-1 when it isn't that) in the letters the screens have: a byte each, '?' for one they haven't
void d_from_utf8(char *out, size_t max, const uint8_t *t, int n);
size_t d_to_utf8(char *out, size_t max, const char *t);	// ... and the other way: how many bytes

#endif
