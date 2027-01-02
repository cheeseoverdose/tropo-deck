// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "print.h"
#include <stdbool.h>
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
// The same for a calmer one: less of each for what has a color, or is light
#define FLAT_C 192
#define LINE_C 250
#define FINE_C 75
#define LIGHT_C 120
#define QUIET 8			// .. and what is darker than its paper by no more than this is paper
// By night
#define DARK 16			// how light paper is then, and a hillside in its shade down to DARKER
#define DARKER 7
#define MOST 196		// the lightest that print gets
#define LINE_N 205		// as above: how much lighter than its paper a dot is made, for what it is darker by on paper
#define WORD_N 640
#define BLUE_N 330
#define TINT 330		// how much of its color it keeps;
#define TINT_BLUE 205		// .. streams and their names less: a deep blue on black is hard to see
#define TINT_SHADE 90		// .. and a hillside's shade little, which is paper's color and would be a dark red: but for a line on it,
#define LINE_LIT 40		// .. which is this much lighter than what it is on

typedef struct {
	uint8_t r, g, b, l;
	uint16_t gain;		// for what is darker than its paper
	uint16_t fine, pale;	// .. than the dots next to it; for what is lighter than its paper
	uint16_t quiet;
	int16_t cr, cg, cb;	// by night: its color, as what it has more or less of each than a grey has;
	uint16_t flat;		// .. and how much of that it keeps where it is no line, of 256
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
static int held(int v, int least, int most) { return v < least ? least : v > most ? most : v; }
static uint16_t as565(int r, int g, int b) { return (uint16_t)((held(r, 0, 255) & 0xF8) << 8 | (held(g, 0, 255) & 0xFC) << 3 | held(b, 0, 255) >> 3); }

// One of the map's colors, and what is made of a dot of it
static ink_t ink_of(uint16_t c, int how)
{
	const bool night = how & PRINT_NIGHT, calm = how & PRINT_CALM;
	ink_t k = { .r = (uint8_t)((c >> 11) * 255u / 31u), .g = (uint8_t)((c >> 5 & 63u) * 255u / 63u), .b = (uint8_t)((c & 31u) * 255u / 31u) };
	k.l = light(k.r, k.g, k.b);
	const int hi = k.r > k.g ? k.r > k.b ? k.r : k.b : k.g > k.b ? k.g : k.b;
	const int lo = k.r < k.g ? k.r < k.b ? k.r : k.b : k.g < k.b ? k.g : k.b;
	const int grey = held((75 - (hi - lo)) * 256 / 40, 0, 256);	// how near to grey it is, 0 .. 256
	const bool water = k.b > k.r + 14;		// (the sea and lakes are light, and stay as they are)
	const int word = calm ? grey * held((195 - k.l) * 256 / 60, 0, 256) / 256 : grey;	// how near to black print it is
	const int line = night ? LINE_N : calm ? LINE_C : LINE;	// (by night they are faint enough as they are)
	k.gain = (uint16_t)(line + ((night ? WORD_N : WORD) - line) * word / 256);
	k.fine = (uint16_t)(calm ? FINE_C + (FINE - FINE_C) * word / 256 : FINE);
	k.pale = calm ? LIGHT_C : LIGHT;
	k.quiet = (uint16_t)(!calm ? 0 : (night ? QUIET / 2 : QUIET) * (256 - word) / 256);
	if (water) {
		k.gain = night ? BLUE_N : BLUE;
		k.fine = k.quiet = 0;
		if (k.l < 185) {
			k.r = (uint8_t)(k.r * 2 / 5);
			k.b = (uint8_t)(k.b > 170 ? 255 : k.b * 3 / 2);
			k.l = light(k.r, k.g, k.b);
		}
	}
	if (night) {
		const int tint = water && k.l < 185 ? TINT_BLUE : TINT;
		k.flat = k.r < k.g || k.r > k.g + 40 ? 256 : 256 * TINT_SHADE / TINT;	// (the bush and the sea all of it, and roads)
		k.cr = (int16_t)(((int)k.r - k.l) * tint >> 8);
		k.cg = (int16_t)(((int)k.g - k.l) * tint >> 8);
		k.cb = (int16_t)((((int)k.b - k.l) * tint >> 8) - 12 * grey / 256);	// (black print is a warm white then)
	}
	return k;
}

static int ground(int m) { return m >= PAPER ? DARK : DARKER + (DARK - DARKER) * m / PAPER; }

void print_clear(const uint8_t *idx, const uint16_t *pal, unsigned ncol, uint16_t *px, void *work, int how)
{
	const bool night = how & PRINT_NIGHT;
	const int flat = how & PRINT_CALM ? FLAT_C : FLAT;
	work_t *w = work;
	ink_t *ink = w->ink;
	uint16_t *over = w->over, *col = w->col;
	int16_t *paper = w->paper;
	uint8_t *l0 = w->l[0], *l1 = w->l[1], *l2 = w->l[2];
	ncol = ncol > 256u ? 256u : ncol ? ncol : 1u;
	for (unsigned i = 0; i < 256; i++) {
		ink[i] = ink_of(pal[i < ncol ? i : 0], how);
		over[i] = (uint16_t)(i < 2 ? 65535u : (65536u + i - 1) / i);	// (up: what stays as light as it is stays what it is)
		paper[i] = (int16_t)(night ? ground((int)i) : i < PAPER ? (int)i + ((PAPER - (int)i) * flat >> 8) : (int)i);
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
			const int l = l1[x], m = (int)(sum * part >> 16), d = l - m > 0 ? l - m : l - m + k->quiet > 0 ? 0 : l - m + k->quiet;
			const int e = 4 * l - l0[x] - l2[x] - l1[x ? x - 1 : 0] - l1[x + 1 < N ? x + 1 : x];
			if (night) {
				// (in the shade all is darker, print and paper: it is by what part of it that counts)
				const int on = paper[m > 255 ? 255 : m], by = m < PAPER && m > 60 ? (int)((uint32_t)PAPER * over[m] >> 8) : 256;
				const int lit = held(on - (d < 0 ? (d * by >> 8) * k->gain >> 8 : 0) - (e < 0 ? (e * by >> 8) * k->fine >> 10 : 0), 0, MOST);
				const int over_it = lit - on;
				const int tint = k->flat == 256 || over_it >= LINE_LIT ? 256 : k->flat + (256 - k->flat) * (over_it < 0 ? 0 : over_it) / LINE_LIT;
				px[y * N + x] = tint == 256 ? as565(lit + k->cr, lit + k->cg, lit + k->cb) :
						as565(lit + (k->cr * tint >> 8), lit + (k->cg * tint >> 8), lit + (k->cb * tint >> 8));
				continue;
			}
			int want = paper[m > 255 ? 255 : m] + (d * (d < 0 ? k->gain : k->pale) >> 8) + (e < 0 ? e * k->fine >> 10 : 0);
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

uint16_t print_night(uint16_t c)
{
	const ink_t k = ink_of(c, PRINT_NIGHT);
	const int w = ground(k.l);
	return as565(w + (k.cr * k.flat >> 8), w + (k.cg * k.flat >> 8), w + (k.cb * k.flat >> 8));
}

uint16_t print_dusk(uint16_t c)
{
	static uint16_t of_r[32], of_g[64], of_b[32];	// (a photo has 65536 dots)
	static bool made;
	if (!made) {
		for (int i = 0; i < 64; i++) {
			const int v = i * 255 / 63, u = (i & 31) * 255 / 31;
			of_g[i] = (uint16_t)((v * 136 / 256 - v * v / 1700) >> 2 << 5);		// (255 is 97 then, 128 is 58, and 40 is 20)
			of_r[i & 31] = (uint16_t)((u * 136 / 256 - u * u / 1700) >> 3 << 11);
			of_b[i & 31] = (uint16_t)((u * 136 / 256 - u * u / 1700) * 7 / 8 >> 3);
		}
		made = true;
	}
	return of_r[c >> 11] | of_g[c >> 5 & 63u] | of_b[c & 31u];
}
