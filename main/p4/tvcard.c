// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "tvcard.h"
#include "draw.h"
#include <math.h>
#include <string.h>

const char *const tv_card_name[TC_ALL] = { "", "Color bars", "Gray steps", "Grid", "Test card" };
static uint8_t *px;
static int W, H;
#define INK(r, g, b) ((uint32_t)(r) << 16 | (uint32_t)(g) << 8 | (uint32_t)(b))
#define GRAY(v) INK(v, v, v)

static void box(int x0, int y0, int x1, int y1, uint32_t c)	// as far as x1 and y1, and not those
{
	x0 = x0 < 0 ? 0 : x0;
	y0 = y0 < 0 ? 0 : y0;
	x1 = x1 > W ? W : x1;
	y1 = y1 > H ? H : y1;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++) {
			uint8_t *const p = px + 3 * ((size_t)y * (size_t)W + (size_t)x);
			p[0] = (uint8_t)(c >> 16);
			p[1] = (uint8_t)(c >> 8);
			p[2] = (uint8_t)c;
		}
}
static void bars(int x0, int y0, int x1, int y1)
{
	static const uint32_t c[8] = { INK(255, 255, 255), INK(255, 255, 0), INK(0, 255, 255), INK(0, 255, 0), INK(255, 0, 255), INK(255, 0, 0), INK(0, 0, 255), 0 };
	for (int i = 0; i < 8; i++)
		box(x0 + (x1 - x0) * i / 8, y0, x0 + (x1 - x0) * (i + 1) / 8, y1, c[i]);
}
static void grays(int x0, int y0, int x1, int y1, int n)
{
	for (int i = 0; i < n; i++)
		box(x0 + (x1 - x0) * i / n, y0, x0 + (x1 - x0) * (i + 1) / n, y1, GRAY((uint32_t)(255 * i / (n - 1))));
}
static void disc(float cx, float cy, float from, float to, uint32_t c)	// what is so far from its middle
{
	for (int y = (int)(cy - to); y <= (int)(cy + to) + 1; y++)
		for (int x = (int)(cx - to); x <= (int)(cx + to) + 1; x++) {
			const float d = hypotf((float)x + 0.5f - cx, (float)y + 0.5f - cy);
			if (d >= from && d < to)
				box(x, y, x + 1, y + 1, c);
		}
}
static void net(float every, uint32_t c)
{
	for (int i = 0; every * (float)i <= (float)W; i++)
		box((int)lroundf(every * (float)i), 0, (int)lroundf(every * (float)i) + 1, H, c);
	for (int i = 0; every * (float)i <= (float)H; i++)
		box(0, (int)lroundf(every * (float)i), W, (int)lroundf(every * (float)i) + 1, c);
}
static const font_t *size_for(int high, int wide, const char *s)	// the biggest letters that fit in there
{
	static const font_t *const f[] = { &f72b, &f44b, &f34b, &f28, &f24 };
	for (size_t i = 0; i < sizeof(f) / sizeof(f[0]); i++)
		if (f[i]->line <= high + high / 5 && d_textw(f[i], s) <= wide)
			return f[i];
	return NULL;
}
static void letters(int y0, int y1, int wide, const char *s)	// in the middle of that stretch
{
	const font_t *const f = size_for(y1 - y0, wide, s);
	if (f && s[0])
		d_letters(px, W, H, f, (W - d_textw(f, s)) / 2, (y0 + y1 - f->line) / 2, s, 255);
}
static void foot(int y0, const char *call)
{
	box(0, y0, W, H, 0);
	letters(y0, H, W - 8, call);
}

void tv_card(uint8_t *rgb, int w, int h, int card, const char *call, const char *when)
{
	px = rgb;
	W = w;
	H = h;
	memset(rgb, 0, (size_t)w * (size_t)h * 3);
	const float cx = (float)w / 2, cy = (float)h / 2;
	const int line = h / 120 > 2 ? h / 120 : 2;
	switch (card) {
	case TC_BARS:				// full colors, and grays under them
		bars(0, 0, w, h * 64 / 100);
		grays(0, h * 64 / 100, w, h * 80 / 100, 16);
		foot(h * 80 / 100, call);
		break;
	case TC_GRAYS:				// in steps, and without
		grays(0, 0, w, h * 55 / 100, 16);
		for (int x = 0; x < w; x++)
			box(x, h * 55 / 100, x + 1, h * 80 / 100, GRAY((uint32_t)(255 * x / (w - 1))));
		foot(h * 80 / 100, call);
		break;
	case TC_GRID:				// squares and a circle: a picture that leans or is squashed shows
		net((float)w / 16, GRAY(255));
		disc(cx, cy, (float)h * 0.42f - (float)line, (float)h * 0.42f, INK(255, 255, 0));
		box((int)cx - line / 2, (int)(cy - (float)h * 0.08f), (int)cx - line / 2 + line, (int)(cy + (float)h * 0.08f), INK(255, 0, 0));
		box((int)(cx - (float)h * 0.08f), (int)cy - line / 2, (int)(cx + (float)h * 0.08f), (int)cy - line / 2 + line, INK(255, 0, 0));
		foot(h * 86 / 100, call);
		break;
	default: {				// some of everything, and lines as fine as one dot
		const float r = (float)h * 0.45f;
		const int x0 = (int)(cx - r * 0.85f), x1 = (int)(cx + r * 0.85f);
		box(0, 0, w, h, GRAY(128));
		net((float)w / 12, GRAY(200));
		disc(cx, cy, 0, r, GRAY(40));
		disc(cx, cy, r - (float)line, r, GRAY(255));
		bars(x0, h * 20 / 100, x1, h * 36 / 100);
		grays(x0, h * 62 / 100, x1, h * 72 / 100, 10);
		for (int k = 1, x = x0; k <= 4; k++, x += 6)
			for (int i = 0; i < 4; i++, x += 2 * k)
				box(x, h * 74 / 100, x + k, h * 82 / 100, GRAY(255));
		letters(h * 38 / 100, h * 60 / 100, x1 - x0, call);
		letters(h * 83 / 100, h * 93 / 100, h * 45 / 100, when);	// (only the bigger modes have the room)
		break;
	}
	}
}
