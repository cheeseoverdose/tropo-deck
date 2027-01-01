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
	print_clear(idx, &paper, 1, px, work);
	CHECK(all_near(paper, 0));
	print_clear(idx, &sea, 1, px, work);
	CHECK(all_near(sea, 9) && at(5, 5) == c565(200, 231, 247));
	const uint16_t none = c565(206, 228, 242);	// (what a square with no map in it is filled with: no seam between them)
	print_clear(idx, &none, 1, px, work);
	CHECK(all_near(none, 0));
	print_clear(idx, &shade, 1, px, work);
	CHECK(all_near(at(128, 128), 0) && light(at(0, 0)) > light(shade) + 30 && light(at(0, 0)) < 235);

	// Print on that shade, a stroke of a dot's width, and a stream beside it
	const uint16_t pal[3] = { shade, print, stream };
	for (int y = 40; y < 200; y++) {
		idx[y * N + 60] = 1;
		idx[y * N + 120] = 2;
	}
	idx[0] = idx[N - 1] = idx[N * N - 1] = idx[N * (N - 1)] = 1;	// (and in each corner)
	print_clear(idx, pal, 3, px, work);
	CHECK(light(at(60, 100)) < 40 && light(print) > 100);
	CHECK(light(at(0, 0)) < 40 && light(at(N - 1, 0)) < 40 && light(at(0, N - 1)) < 40 && light(at(N - 1, N - 1)) < 40);
	CHECK(light(at(59, 100)) > 170 && light(at(61, 100)) > 170 && light(at(80, 100)) > 190);	// (it is no wider than it was)
	CHECK(blue(at(120, 100)) > red(at(120, 100)) + 90 && blue(at(120, 100)) > 150);
	CHECK(light(at(90, 100)) - light(at(60, 100)) > 2 * (light(shade) - light(print)));

	// A color that isn't in its list is the first; no list at all, or all of 256, and dots of every kind: nothing outside is touched
	memset(idx, 200, sizeof(idx));
	print_clear(idx, &paper, 1, px, work);
	CHECK(all_near(paper, 9));
	print_clear(idx, &paper, 0, px, work);
	CHECK(all_near(paper, 9));
	srand(3);
	for (int k = 0; k < 24; k++) {
		static uint16_t p[256];
		const unsigned n = k % 3 ? 1u + (unsigned)rand() % 256u : 256u;
		for (unsigned i = 0; i < n; i++)
			p[i] = (uint16_t)(k == 1 ? 0 : k == 2 ? 0xFFFF : rand());
		for (int i = 0; i < N * N; i++)
			idx[i] = (uint8_t)(k % 2 ? rand() : rand() % (int)n);
		print_clear(idx, p, n, px, work);
		memset(work, 0xA5, PRINT_WORK);
		print_clear(idx, p, n, again, work);
		CHECK(!memcmp(px, again, sizeof(px)));		// (what it works in needs no emptying)
	}
	CHECK(work[PRINT_WORK / 4] == 0x12345678);
	printf("print: %d checks, %s\n", checks, failed ? "FAILED" : "ok");
	return failed != 0;
}
