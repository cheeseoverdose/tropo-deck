// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "print.h"
#include <string.h>

#define N PRINT_SIDE
#define R 8			// the paper round a dot is the mean of so many to each side of it
#define PAPER 224		// how light paper is: shade is taken up to it by FLAT of 256ths, and what is as light stays
#define FLAT 180
#define LINE 346		// 256ths: how much darker than its paper a dot is made, for what it is darker by. Lines;
#define WORD 742		// .. print, which is grey or black;
#define BLUE 230		// .. streams, and the names on water: blue that is as dark as black is black
#define FINE 205		// .. and by what it is darker than the four dots next to it
#define LIGHT 205		// what is lighter than its paper

typedef struct {
	uint8_t r, g, b, l;
	uint16_t gain;		// for what is darker than its paper
	uint16_t fine;
} ink_t;

typedef struct {
	ink_t ink[256];
	uint16_t over[256];		// 65536 / how light it is
	int16_t paper[256];
	uint16_t col[N];		// the rows round this one, summed by column
	uint8_t l[3][N];		// how light the row above it is, it, and the one below
} work_t;
_Static_assert(sizeof(work_t) <= PRINT_WORK, "PRINT_WORK");

static uint8_t light(unsigned r, unsigned g, unsigned b) { return (uint8_t)((77u * r + 151u * g + 28u * b) >> 8); }

void print_clear(const uint8_t *idx, const uint16_t *pal, unsigned ncol, uint16_t *px, void *work)
{
	work_t *w = work;
	ink_t *ink = w->ink;
	uint16_t *over = w->over, *col = w->col;
	int16_t *paper = w->paper;
	uint8_t *l0 = w->l[0], *l1 = w->l[1], *l2 = w->l[2];
	ncol = ncol > 256u ? 256u : ncol ? ncol : 1u;
	for (unsigned i = 0; i < 256; i++) {
		const uint16_t c = pal[i < ncol ? i : 0];
		ink_t *k = &ink[i];
		k->r = (uint8_t)((c >> 11) * 255u / 31u);
		k->g = (uint8_t)((c >> 5 & 63u) * 255u / 63u);
		k->b = (uint8_t)((c & 31u) * 255u / 31u);
		k->l = light(k->r, k->g, k->b);
		const int hi = k->r > k->g ? k->r > k->b ? k->r : k->b : k->g > k->b ? k->g : k->b;
		const int lo = k->r < k->g ? k->r < k->b ? k->r : k->b : k->g < k->b ? k->g : k->b;
		int grey = (75 - (hi - lo)) * 256 / 40;	// how near to grey it is, 0 .. 256
		grey = grey < 0 ? 0 : grey > 256 ? 256 : grey;
		k->gain = (uint16_t)(LINE + (WORD - LINE) * grey / 256);
		k->fine = FINE;
		if (k->b > k->r + 14) {		// water. (The sea and lakes are light, and stay as they are)
			k->gain = BLUE;
			k->fine = 0;
			if (k->l < 185) {
				k->r = (uint8_t)(k->r * 2 / 5);
				k->b = (uint8_t)(k->b > 170 ? 255 : k->b * 3 / 2);
				k->l = light(k->r, k->g, k->b);
			}
		}
		over[i] = (uint16_t)(i < 2 ? 65535u : (65536u + i - 1) / i);	// (up: what stays as light as it is stays what it is)
		paper[i] = (int16_t)(i < PAPER ? (int)i + ((PAPER - (int)i) * FLAT >> 8) : (int)i);
	}
	memset(col, 0, N * sizeof(*col));
	for (int y = 0; y < R; y++)
		for (int x = 0; x < N; x++)
			col[x] = (uint16_t)(col[x] + ink[idx[y * N + x]].l);
	for (int x = 0; x < N; x++) {
		l1[x] = ink[idx[x]].l;
		l2[x] = l1[x];
	}
	for (int y = 0; y < N; y++) {
		const uint8_t *row = idx + y * N, *in = y + R < N ? row + R * N : NULL, *out = y > R ? row - (R + 1) * N : NULL;
		uint8_t *t = l0;			// (the three rows move up)
		l0 = l1;
		l1 = l2;
		l2 = t;
		if (y + 1 < N)
			for (int x = 0; x < N; x++)
				l2[x] = ink[row[N + x]].l;
		else
			memcpy(l2, l1, N);
		if (!y)
			memcpy(l0, l1, N);
		for (int x = 0; x < N; x++)
			col[x] = (uint16_t)(col[x] + (in ? ink[in[x]].l : 0) - (out ? ink[out[x]].l : 0));
		const int rows = (y + R < N ? y + R : N - 1) - (y > R ? y - R : 0) + 1;
		uint32_t sum = 0;
		for (int x = 0; x < R; x++)
			sum += col[x];
		uint32_t part = 0;
		int was = 0;
		for (int x = 0; x < N; x++) {
			sum += x + R < N ? col[x + R] : 0;
			sum -= x > R ? col[x - R - 1] : 0;
			const int wide = (x + R < N ? x + R : N - 1) - (x > R ? x - R : 0) + 1;
			if (wide != was) {
				was = wide;
				part = 65536u / (uint32_t)(wide * rows);
			}
			const ink_t *k = &ink[row[x]];
			const int l = l1[x], m = (int)(sum * part >> 16), d = l - m;
			const int e = 4 * l - l0[x] - l2[x] - l1[x ? x - 1 : 0] - l1[x + 1 < N ? x + 1 : x];
			int want = paper[m > 255 ? 255 : m] + (d * (d < 0 ? k->gain : LIGHT) >> 8) + (e < 0 ? e * k->fine >> 10 : 0);
			want = want < 0 ? 0 : want > 255 ? 255 : want;
			const uint32_t f = (uint32_t)want * over[l] >> 8;	// 256ths
			uint32_t r = k->r * f >> 8, g = k->g * f >> 8, b = k->b * f >> 8;
			r = r > 255u ? 255u : r;
			g = g > 255u ? 255u : g;
			b = b > 255u ? 255u : b;
			px[y * N + x] = (uint16_t)((r & 0xF8u) << 8 | (g & 0xFCu) << 3 | b >> 3);
		}
	}
}
