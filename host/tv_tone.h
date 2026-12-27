// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Slow scan TV as a DM-32UV measures it, made up: the tone's frequency 4000 times a second, each value 900 Hz and 6.25 times
// itself (Tropo's docs/spec/sstv.md 6.3). For the tests of what reads pictures out of that (main/p4/tvrx.c)
#ifndef TV_TONE_H
#define TV_TONE_H

#include "../main/p4/tvrx.h"
#include <math.h>
#include <stdlib.h>
#define SOME __attribute__((unused))

SOME static uint8_t *track;			// its values, 4000 a second
SOME static uint32_t ntrack, room;
SOME static double tone_ms, bin;		// where the tone has got to; what there is of the value being made
SOME static double slow = 1, tune, noise;	// the sender's clock, its tuning in Hz, noise in Hz
SOME static double gauss(void)
{
	double u = (rand() + 1.0) / (RAND_MAX + 2.0), v = (rand() + 1.0) / (RAND_MAX + 2.0);
	return sqrt(-2 * log(u)) * cos(6.2831853 * v);
}
SOME static void put(double hz)
{
	double v = (hz + tune + noise * gauss() - 900) / 6.25;
	if (ntrack == room)
		track = realloc(track, room = room ? 2 * room : 1 << 20);
	track[ntrack++] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : lround(v));
}
SOME static void tone(double hz, double ms)
{
	double end = tone_ms + ms * slow;
	while (end >= (ntrack + 1) * 0.25) {
		const double to = (ntrack + 1) * 0.25;
		put((bin + hz * (to - tone_ms)) / 0.25);
		bin = 0;
		tone_ms = to;
	}
	bin += hz * (end - tone_ms);
	tone_ms = end;
}
SOME static void restart(void)
{
	ntrack = 0;
	tone_ms = bin = 0;
	slow = 1;
	tune = noise = 0;
}

SOME static void source(int kind, int w, int h, uint8_t *rgb)	// something to send: soft colors, with bars and a disc on them
{
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			uint8_t *p = rgb + (y * w + x) * 3;
			const double u = (double)x / w, v = (double)y / h;
			double r = 40 + 170 * u, g = 60 + 150 * v, b = 200 - 140 * u * v;
			if (kind && v > 0.7) {
				const int bar = (int)(u * 8);
				r = bar & 4 ? 0 : 230, g = bar & 2 ? 0 : 230, b = bar & 1 ? 0 : 230;
			}
			if (kind && hypot((u - 0.5) * w, (v - 0.35) * h) < h * 0.2)
				r = 240, g = 220, b = 40;
			p[0] = (uint8_t)r, p[1] = (uint8_t)g, p[2] = (uint8_t)b;
		}
}
SOME static double part(const uint8_t *rgb, int w, int h, int x, int y, int what)	// 'Y', 'r' R-Y, 'b' B-Y, 'R', 'G', 'B'
{
	const uint8_t *p = rgb + ((y < h ? y : h - 1) * w + x) * 3;
	const double r = p[0], g = p[1], b = p[2];
	return what == 'R' ? r : what == 'G' ? g : what == 'B' ? b : what == 'Y' ? 0.299 * r + 0.587 * g + 0.114 * b :
	       what == 'r' ? 128 + 0.5 * r - 0.418688 * g - 0.081312 * b : 128 - 0.168736 * r - 0.331264 * g + 0.5 * b;
}
SOME static void scan(const uint8_t *rgb, int w, int h, int y, int what, double ms)
{
	for (int x = 0; x < w; x++)
		tone(1500 + part(rgb, w, h, x, y, what) * 800 / 255, ms / w);
}
SOME static void header(int vis)
{
	tone(1900, 300), tone(1200, 10), tone(1900, 300), tone(1200, 30);
	int ones = 0;
	for (int i = 0; i < 7; i++) {
		ones += vis >> i & 1;
		tone(vis >> i & 1 ? 1100 : 1300, 30);
	}
	tone(ones & 1 ? 1100 : 1300, 30), tone(1200, 30);
}
SOME static void picture(int m, const uint8_t *rgb, int lines)	// that many of its lines
{
	const int w = tv_modes[m].w, h = tv_modes[m].h;
	static const double span[TV_MODES] = { 0, 0, 146.432, 73.216, 138.24, 88.064, 345.6, 91.52, 170.24, 121.6, 183.04 };
	const double s = span[m];
	header(tv_modes[m].vis);
	if (m == TV_S1 || m == TV_S2 || m == TV_SDX)
		tone(1200, 9);
	for (int y = 0; y < h && y < lines; y++)
		switch (m) {
		case TV_R36:
			tone(1200, 9), tone(1500, 3), scan(rgb, w, h, y, 'Y', 88);
			tone(y & 1 ? 2300 : 1500, 4.5), tone(1900, 1.5), scan(rgb, w, h, y, y & 1 ? 'b' : 'r', 44);
			break;
		case TV_R72:
			tone(1200, 9), tone(1500, 3), scan(rgb, w, h, y, 'Y', 138);
			tone(1500, 4.5), tone(1900, 1.5), scan(rgb, w, h, y, 'r', 69);
			tone(2300, 4.5), tone(1500, 1.5), scan(rgb, w, h, y, 'b', 69);
			break;
		case TV_M1: case TV_M2:
			tone(1200, 4.862), tone(1500, 0.572);
			scan(rgb, w, h, y, 'G', s), tone(1500, 0.572), scan(rgb, w, h, y, 'B', s), tone(1500, 0.572);
			scan(rgb, w, h, y, 'R', s), tone(1500, 0.572);
			break;
		case TV_S1: case TV_S2: case TV_SDX:
			tone(1500, 1.5), scan(rgb, w, h, y, 'G', s), tone(1500, 1.5), scan(rgb, w, h, y, 'B', s);
			tone(1200, 9), tone(1500, 1.5), scan(rgb, w, h, y, 'R', s);
			break;
		default:
			tone(1200, 20), tone(1500, 2.08), scan(rgb, w, h, y, 'Y', s), scan(rgb, w, h, y, 'r', s);
			scan(rgb, w, h, y, 'b', s), scan(rgb, w, h, y + 1, 'Y', s);
			y++;
			break;
		}
}
SOME static void quiet(double ms, bool loud)		// nothing but noise, or a voice
{
	for (double t = 0; t < ms; t += 0.25)
		tone(loud ? 900 + rand() % 1590 : 1700 + 300 * gauss(), 0.25);
}

#endif
