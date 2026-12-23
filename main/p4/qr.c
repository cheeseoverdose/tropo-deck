// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Written from ISO/IEC 18004
#include "qr.h"
#include <stdlib.h>
#include <string.h>

#define DATA 80			// codewords of a version 4 code at level L: 80 of data and 20 to put mistakes right
#define ECC 20

static uint8_t gmul(uint8_t a, uint8_t b)
{
	uint8_t p = 0;
	for (int i = 0; i < 8; i++) {
		if (b & 1)
			p ^= a;
		b >>= 1;
		a = (uint8_t)(a << 1 ^ (a & 0x80 ? 0x1D : 0));
	}
	return p;
}

static bool masked(int k, int x, int y)
{
	switch (k) {
	case 0: return (x + y) % 2 == 0;
	case 1: return y % 2 == 0;
	case 2: return x % 3 == 0;
	case 3: return (x + y) % 3 == 0;
	case 4: return (y / 2 + x / 3) % 2 == 0;
	case 5: return x * y % 2 + x * y % 3 == 0;
	case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
	default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
	}
}

// What is fixed: the three finders and their borders, the timing lines, the small square, the format's places
static bool fixed(int x, int y)
{
	if ((x < 9 && y < 9) || (x >= QR_N - 8 && y < 9) || (x < 9 && y >= QR_N - 8))
		return true;
	if (x == 6 || y == 6)
		return true;
	return abs(x - 26) <= 2 && abs(y - 26) <= 2;
}

static void finder(uint8_t m[QR_N][QR_N], int cx, int cy)
{
	for (int j = -4; j <= 4; j++)
		for (int i = -4; i <= 4; i++) {
			int x = cx + i, y = cy + j, d = abs(i) > abs(j) ? abs(i) : abs(j);
			if (x >= 0 && x < QR_N && y >= 0 && y < QR_N)
				m[y][x] = d != 2 && d != 4;
		}
}

static void format(uint8_t m[QR_N][QR_N], int mask)
{
	uint32_t d = 1u << 3 | (uint32_t)mask, r = d << 10;	// level L is 01
	for (int i = 14; i >= 10; i--)
		if (r >> i & 1u)
			r ^= 0x537u << (i - 10);
	uint32_t f = (d << 10 | r) ^ 0x5412u;
	for (int i = 0; i < 15; i++) {
		uint8_t b = f >> i & 1u;
		if (i < 6)		// down the left side and along the top, by the first finder
			m[i][8] = b;
		else if (i < 8)
			m[i + 1][8] = b;
		else if (i == 8)
			m[8][7] = b;
		else
			m[8][14 - i] = b;
		if (i < 8)		// and once more by the other two
			m[8][QR_N - 1 - i] = b;
		else
			m[QR_N - 15 + i][8] = b;
	}
	m[QR_N - 8][8] = 1;
}

static int penalty(uint8_t m[QR_N][QR_N])
{
	int p = 0, dark = 0;
	for (int t = 0; t < 2; t++)
		for (int a = 0; a < QR_N; a++) {
			int run = 0;
			uint8_t last = 2;
			uint32_t bits = 0;
			for (int b = 0; b < QR_N; b++) {
				uint8_t v = t ? m[b][a] : m[a][b];
				run = v == last ? run + 1 : 1;
				last = v;
				if (run == 5)
					p += 3;
				else if (run > 5)
					p++;
				bits = (bits << 1 | v) & 0x7FFu;
				if (b >= 10 && (bits == 0x5D0u || bits == 0x05Du))	// looks like a finder
					p += 40;
			}
		}
	for (int y = 0; y < QR_N; y++)
		for (int x = 0; x < QR_N; x++) {
			dark += m[y][x];
			if (x && y && m[y][x] == m[y - 1][x] && m[y][x] == m[y][x - 1] && m[y][x] == m[y - 1][x - 1])
				p += 3;
		}
	int pct = dark * 100 / (QR_N * QR_N);
	return p + abs(pct - 50) / 5 * 10;
}

bool qr_make(const char *text, uint8_t m[QR_N][QR_N])
{
	size_t n = strlen(text);
	if (n > QR_MAX)
		return false;
	// the bits: byte mode (0100), how many, the bytes, four zeros, then filled up
	uint8_t cw[DATA + ECC] = { 0 };
	cw[0] = (uint8_t)(0x40 | n >> 4);
	cw[1] = (uint8_t)(n << 4);
	for (size_t i = 0; i < n; i++) {
		cw[1 + i] |= (uint8_t)((uint8_t)text[i] >> 4);
		cw[2 + i] = (uint8_t)((uint8_t)text[i] << 4);
	}
	for (size_t i = n + 2, k = 0; i < DATA; i++, k++)
		cw[i] = k & 1 ? 0x11 : 0xEC;
	// the Reed-Solomon codewords
	uint8_t g[ECC] = { 0 }, root = 1;
	g[ECC - 1] = 1;
	for (int i = 0; i < ECC; i++) {
		for (int j = 0; j < ECC; j++) {
			g[j] = gmul(g[j], root);
			if (j + 1 < ECC)
				g[j] ^= g[j + 1];
		}
		root = gmul(root, 2);
	}
	uint8_t *e = cw + DATA;
	for (int i = 0; i < DATA; i++) {
		uint8_t f = cw[i] ^ e[0];
		memmove(e, e + 1, ECC - 1);
		e[ECC - 1] = 0;
		for (int j = 0; j < ECC; j++)
			e[j] ^= gmul(g[j], f);
	}
	// drawn with each mask, and the one that looks least like something else kept
	static uint8_t t[QR_N][QR_N];
	int best = 1 << 30;
	for (int k = 0; k < 8; k++) {
		memset(t, 0, sizeof(t));
		for (int i = 0; i < QR_N; i++)
			t[6][i] = t[i][6] = i % 2 == 0;
		finder(t, 3, 3);
		finder(t, QR_N - 4, 3);
		finder(t, 3, QR_N - 4);
		for (int j = -2; j <= 2; j++)
			for (int i = -2; i <= 2; i++)
				t[26 + j][26 + i] = abs(i) == 2 || abs(j) == 2 || (!i && !j);
		format(t, k);
		int bit = 0;
		for (int r = QR_N - 1; r >= 1; r -= 2) {
			if (r == 6)
				r = 5;
			for (int v = 0; v < QR_N; v++)
				for (int j = 0; j < 2; j++) {
					int x = r - j, y = ((r + 1) & 2) == 0 ? QR_N - 1 - v : v;
					if (fixed(x, y))
						continue;
					uint8_t b = bit < (DATA + ECC) * 8 ? cw[bit >> 3] >> (7 - (bit & 7)) & 1 : 0;
					t[y][x] = b ^ masked(k, x, y);
					bit++;
				}
		}
		int p = penalty(t);
		if (p < best) {
			best = p;
			memcpy(m, t, sizeof(t));
		}
	}
	return true;
}
