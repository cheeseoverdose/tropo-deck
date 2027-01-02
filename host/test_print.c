// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The topo map's print made clear (../main/print.c): paper and sea stay, a hillside's shade goes, words get dark, streams stay blue
#include "print.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("test_print.c:%d: %s\n", __LINE__, #c); } } while (0)

#define N PRINT_SIDE
static uint8_t idx[N * N];
static uint16_t px[N * N], again[N * N];
static uint32_t work[PRINT_WORK / 4 + 1];

static uint16_t c565(int r, int g, int b) { return (uint16_t)(r >> 3 << 11 | g >> 2 << 5 | b >> 3); }
static int red(uint16_t c) { return (c >> 11) * 255 / 31; }
static int green(uint16_t c) { return (c >> 5 & 63) * 255 / 63; }
static int blue(uint16_t c) { return (c & 31) * 255 / 31; }
static int light(uint16_t c) { return (77 * red(c) + 151 * green(c) + 28 * blue(c)) >> 8; }
static uint16_t at(int x, int y) { return px[y * N + x]; }
static bool near(uint16_t a, uint16_t b, int by) { return abs(red(a) - red(b)) <= by && abs(green(a) - green(b)) <= by && abs(blue(a) - blue(b)) <= by; }
static bool all_near(uint16_t c, int by)
{
	for (int i = 0; i < N * N; i++)
		if (!near(px[i], c, by))
			return false;
	return true;
}

int main(void)
{
	const uint16_t paper = c565(252, 250, 244), sea = c565(200, 231, 247), shade = c565(172, 160, 128), print = c565(112, 108, 100), stream = c565(96, 160, 208);
	work[PRINT_WORK / 4] = 0x12345678;
	// What is all one color: paper and the sea as they were, to their edges; a hillside's shade most of the way to paper, and still a shade
	memset(idx, 0, sizeof(idx));
	print_clear(idx, &paper, 1, px, work, 0);
	CHECK(all_near(paper, 0));
	print_clear(idx, &sea, 1, px, work, 0);
	CHECK(all_near(sea, 9) && at(5, 5) == c565(200, 231, 247));
	const uint16_t none = c565(206, 228, 242);	// (what a square with no map in it is filled with: no seam between them)
	print_clear(idx, &none, 1, px, work, 0);
	CHECK(all_near(none, 0));
	print_clear(idx, &shade, 1, px, work, 0);
	CHECK(all_near(at(128, 128), 0) && light(at(0, 0)) > light(shade) + 30 && light(at(0, 0)) < 235);

	// Print on that shade, a stroke of a dot's width, and a stream beside it
	const uint16_t pal[3] = { shade, print, stream };
	for (int y = 40; y < 200; y++) {
		idx[y * N + 60] = 1;
		idx[y * N + 120] = 2;
	}
	idx[0] = idx[N - 1] = idx[N * N - 1] = idx[N * (N - 1)] = 1;	// (and in each corner)
	print_clear(idx, pal, 3, px, work, 0);
	CHECK(light(at(60, 100)) < 40 && light(print) > 100);
	CHECK(light(at(0, 0)) < 40 && light(at(N - 1, 0)) < 40 && light(at(0, N - 1)) < 40 && light(at(N - 1, N - 1)) < 40);
	CHECK(light(at(59, 100)) > 170 && light(at(61, 100)) > 170 && light(at(80, 100)) > 190);	// (it is no wider than it was)
	CHECK(blue(at(120, 100)) > red(at(120, 100)) + 90 && blue(at(120, 100)) > 150);
	CHECK(light(at(90, 100)) - light(at(60, 100)) > 2 * (light(shade) - light(print)));

	// A color that isn't in its list is the first; no list at all, or all of 256, and dots of every kind: nothing outside is touched
	memset(idx, 200, sizeof(idx));
	print_clear(idx, &paper, 1, px, work, 0);
	CHECK(all_near(paper, 9));
	print_clear(idx, &paper, 0, px, work, 0);
	CHECK(all_near(paper, 9));
	srand(3);
	for (int k = 0; k < 32; k++) {
		static uint16_t p[256];
		const unsigned n = k % 3 ? 1u + (unsigned)rand() % 256u : 256u;
		for (unsigned i = 0; i < n; i++)
			p[i] = (uint16_t)(k == 1 ? 0 : k == 2 ? 0xFFFF : rand());
		for (int i = 0; i < N * N; i++)
			idx[i] = (uint8_t)(k % 2 ? rand() : rand() % (int)n);
		print_clear(idx, p, n, px, work, k >> 2 & 3);
		memset(work, 0xA5, PRINT_WORK);
		print_clear(idx, p, n, again, work, k >> 2 & 3);
		CHECK(!memcmp(px, again, sizeof(px)));		// (what it works in needs no emptying)
	}
	CHECK(work[PRINT_WORK / 4] == 0x12345678);

	// Calmer: paper and the sea are what they were; a contour line is fainter, and the faintest is none; black print and streams stay
	const uint16_t bush_ = c565(200, 224, 176), line_ = c565(196, 150, 100), faint = c565(244, 240, 232);
	memset(idx, 0, sizeof(idx));
	print_clear(idx, &paper, 1, px, work, PRINT_CALM);
	CHECK(all_near(paper, 0));
	print_clear(idx, &none, 1, px, work, PRINT_CALM);
	CHECK(all_near(none, 0));
	for (int k = 0; k < 2; k++) {		// (on paper, and on the bush)
		const uint16_t on = k ? bush_ : paper, c[5] = { on, print, stream, line_, k ? c565(194, 217, 170) : faint };
		for (int y = 40; y < 200; y++)
			for (int i = 1; i < 5; i++)
				idx[y * N + 40 * i] = (uint8_t)i;
		print_clear(idx, c, 5, again, work, 0);
		print_clear(idx, c, 5, px, work, PRINT_CALM);
		const int y = 100 * N;
		CHECK(near(px[y + 40], again[y + 40], 0) && near(px[y + 80], again[y + 80], 9));
		CHECK(light(px[y + 120]) > light(again[y + 120]) + 25 && light(px[y + 120]) < light(on) - 35);
		CHECK(light(again[y + 160]) < light(px[y + 160]) && near(px[y + 160], px[y + 180], 9));
	}

	// By night: paper is all but black, and so are the sea and the bush, with a little of their color; each the same all over, and the
	// same as what print_night says of it, which fills the places beside it. A hill's shade is the darker side still
	const uint16_t bush = c565(200, 224, 176), line = c565(196, 150, 100), all[] = { paper, sea, none, bush, shade };
	memset(idx, 0, sizeof(idx));
	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		print_clear(idx, &all[i], 1, px, work, PRINT_NIGHT);
		CHECK(all_near(print_night(all[i]), 0) && light(at(7, 7)) < 30);
	}
	CHECK(blue(print_night(sea)) > red(print_night(sea)) + 30 && blue(print_night(none)) > red(print_night(none)) + 30);
	CHECK(green(print_night(bush)) > red(print_night(bush)) + 8 && green(print_night(bush)) > blue(print_night(bush)) + 8);
	CHECK(light(print_night(shade)) <= light(print_night(paper)) && red(print_night(shade)) < 30);
	// what is printed on it is light: black print the most, a stream still blue and a contour line still brown, and no wider than it was
	const uint16_t dark[4] = { paper, print, stream, line };
	for (int y = 40; y < 200; y++) {
		idx[y * N + 60] = 1;
		idx[y * N + 120] = 2;
		idx[y * N + 180] = 3;
	}
	print_clear(idx, dark, 4, px, work, PRINT_NIGHT);
	const int ink = light(at(60, 100)), blue_ = light(at(120, 100)), brown = light(at(180, 100));
	CHECK(ink > 150 && ink < 215 && red(at(60, 100)) >= blue(at(60, 100)));
	CHECK(blue_ > 80 && blue_ < ink && blue(at(120, 100)) > red(at(120, 100)) + 60);
	CHECK(brown > 50 && brown < ink && red(at(180, 100)) > blue(at(180, 100)) + 40);
	CHECK(light(at(59, 100)) < 30 && light(at(61, 100)) < 30 && light(at(119, 100)) < 30 && light(at(181, 100)) < 30);
	// ... and in the shade of a hill nearly as light: there all of it is darker by day, the print as well as the paper
	const uint16_t shaded[4] = { shade, c565(76, 69, 52), c565(66, 102, 108), c565(134, 96, 52) };
	print_clear(idx, shaded, 4, px, work, PRINT_NIGHT);
	CHECK(light(at(60, 100)) > ink - 30 && light(at(120, 100)) > blue_ - 40 && light(at(180, 100)) > brown - 20);
	CHECK(light(at(90, 100)) < 30 && red(at(90, 100)) < 30);
	// a photo is darker, all of it, and nothing in it changes places with anything else
	CHECK(print_dusk(0) == 0 && light(print_dusk(0xFFFF)) > 90 && light(print_dusk(0xFFFF)) < 120);
	for (int v = 8; v < 256; v++) {
		const uint16_t a = print_dusk(c565(v - 8, v - 8, v - 8)), b = print_dusk(c565(v, v, v));
		CHECK(red(b) >= red(a) && green(b) >= green(a) && blue(b) >= blue(a) && light(b) <= light(c565(v, v, v)));
	}
	printf("print: %d checks, %s\n", checks, failed ? "FAILED" : "ok");
	return failed != 0;
}
