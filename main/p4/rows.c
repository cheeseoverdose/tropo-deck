// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "rows.h"
#include <string.h>

typedef uint32_t __attribute__((may_alias)) two_t;	// two dots in one word
#define TWO(p) ((const two_t *)(const void *)(p))
static inline __attribute__((always_inline)) uint32_t quarter(uint32_t a, uint32_t b)	// a quarter of the way from a to b
{
	const uint32_t m = ROW_HALVES(a, b);
	return ROW_HALVES(a, m);
}

// ---- In plain C: four words a turn, for what a turn itself costs ----------------------------------------------------------
static __attribute__((noinline)) void c_copy(uint16_t *o, const uint16_t *a, int n) { memcpy(o, a, (size_t)n * 2); }

static __attribute__((noinline)) void c_mid(uint16_t *out, const uint16_t *pa, const uint16_t *pb, int n)
{
	const two_t *a = TWO(pa), *b = TWO(pb);
	two_t *o = (two_t *)(void *)out;
	for (const two_t *const end = a + (n >> 3) * 4; a < end; a += 4, b += 4, o += 4) {
		const uint32_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3];
		o[0] = ROW_HALVES(a0, b0);
		o[1] = ROW_HALVES(a1, b1);
		o[2] = ROW_HALVES(a2, b2);
		o[3] = ROW_HALVES(a3, b3);
	}
	for (int i = 0; i < (n & 7); i++) {
		const uint32_t x = ((const uint16_t *)a)[i], y = ((const uint16_t *)b)[i];
		((uint16_t *)o)[i] = (uint16_t)ROW_HALVES(x, y);
	}
}

static __attribute__((noinline)) void c_near(uint16_t *out, const uint16_t *pa, const uint16_t *pb, int n)
{
	const two_t *a = TWO(pa), *b = TWO(pb);
	two_t *o = (two_t *)(void *)out;
	for (const two_t *const end = a + (n >> 3) * 4; a < end; a += 4, b += 4, o += 4) {
		const uint32_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3];
		o[0] = quarter(a0, b0);
		o[1] = quarter(a1, b1);
		o[2] = quarter(a2, b2);
		o[3] = quarter(a3, b3);
	}
	for (int i = 0; i < (n & 7); i++) {
		const uint32_t x = ((const uint16_t *)a)[i], y = ((const uint16_t *)b)[i];
		((uint16_t *)o)[i] = (uint16_t)quarter(x, y);
	}
}

static __attribute__((noinline)) void c_zip(uint16_t *out, const uint16_t *pa, const uint16_t *pb, int n)
{
	const two_t *a = TWO(pa), *b = TWO(pb);
	two_t *o = (two_t *)(void *)out;
	for (const two_t *const end = a + (n >> 2) * 2; a < end; a += 2, b += 2, o += 4) {
		const uint32_t a0 = a[0], b0 = b[0], a1 = a[1], b1 = b[1];
		o[0] = (a0 & 0xFFFF) | b0 << 16;
		o[1] = a0 >> 16 | (b0 & 0xFFFF0000u);
		o[2] = (a1 & 0xFFFF) | b1 << 16;
		o[3] = a1 >> 16 | (b1 & 0xFFFF0000u);
	}
	for (int i = 0; i < (n & 3); i++) {
		((uint16_t *)o)[2 * i] = ((const uint16_t *)a)[i];
		((uint16_t *)o)[2 * i + 1] = ((const uint16_t *)b)[i];
	}
}

static __attribute__((noinline)) void c_next(uint16_t *out, const uint16_t *pa, int n)
{
	const two_t *a = TWO(pa);
	two_t *o = (two_t *)(void *)out;
	uint32_t was = *a++;
	for (const two_t *const end = o + n / 2; o < end; o++) {
		const uint32_t t = *a++;
		*o = was >> 16 | t << 16;
		was = t;
	}
	if (n & 1)
		*(uint16_t *)o = (uint16_t)(was >> 16);
}

void (*row_copy)(uint16_t *, const uint16_t *, int) = c_copy;
void (*row_mid)(uint16_t *, const uint16_t *, const uint16_t *, int) = c_mid;
void (*row_near)(uint16_t *, const uint16_t *, const uint16_t *, int) = c_near;
void (*row_zip)(uint16_t *, const uint16_t *, const uint16_t *, int) = c_zip;
void (*row_next)(uint16_t *, const uint16_t *, int) = c_next;

// ---- In the vector unit ----------------------------------------------------------------------------------------------------
#if defined(__riscv_xesppie)
// (rows_p4.S: so many groups of eight dots)
void rows_v_copy(uint16_t *o, const uint16_t *a, int groups);
void rows_v_mid(uint16_t *o, const uint16_t *a, const uint16_t *b, int groups);
void rows_v_near(uint16_t *o, const uint16_t *a, const uint16_t *b, int groups);
void rows_v_zip(uint16_t *o, const uint16_t *a, const uint16_t *b, int groups);
void rows_v_next(uint16_t *o, const uint16_t *a, int groups);

#define ON(p, n) (!((uintptr_t)(p) & ((n) - 1)))
static void v_copy(uint16_t *o, const uint16_t *a, int n)
{
	const int g = ON(o, 8) && ON(a, 16) ? n >> 3 : 0;
	if (g)
		rows_v_copy(o, a, g);
	if (n - 8 * g)
		c_copy(o + 8 * g, a + 8 * g, n - 8 * g);
}
static void v_mid(uint16_t *o, const uint16_t *a, const uint16_t *b, int n)
{
	const int g = ON(o, 8) && ON(a, 16) && ON(b, 16) ? n >> 3 : 0;
	if (g)
		rows_v_mid(o, a, b, g);
	if (n - 8 * g)
		c_mid(o + 8 * g, a + 8 * g, b + 8 * g, n - 8 * g);
}
static void v_near(uint16_t *o, const uint16_t *a, const uint16_t *b, int n)
{
	const int g = ON(o, 8) && ON(a, 16) && ON(b, 16) ? n >> 3 : 0;
	if (g)
		rows_v_near(o, a, b, g);
	if (n - 8 * g)
		c_near(o + 8 * g, a + 8 * g, b + 8 * g, n - 8 * g);
}
static void v_zip(uint16_t *o, const uint16_t *a, const uint16_t *b, int n)
{
	const int g = ON(o, 8) && ON(a, 16) && ON(b, 16) ? n >> 3 : 0;
	if (g)
		rows_v_zip(o, a, b, g);
	if (n - 8 * g)
		c_zip(o + 16 * g, a + 8 * g, b + 8 * g, n - 8 * g);
}

static void v_next(uint16_t *o, const uint16_t *a, int n)
{
	const int g = ON(o, 8) && ON(a, 16) ? n >> 3 : 0;
	if (g)
		rows_v_next(o, a, g);
	if (n - 8 * g)
		c_next(o + 8 * g, a + 8 * g, n - 8 * g);
}

// Dots of every kind, on every place a row can begin at and of every length up to a few groups
static bool same(void)
{
	uint16_t a[72] __attribute__((aligned(16))), b[72] __attribute__((aligned(16))), x[152] __attribute__((aligned(16))), y[152] __attribute__((aligned(16)));
	uint32_t k = 0x9E3779B9u;
	for (int round = 0; round < 12; round++) {
		for (int i = 0; i < 72; i++) {
			k = k * 1664525u + 1013904223u;
			a[i] = round == 0 ? 0xFFFF : round == 1 ? 0 : round == 2 ? 0x7FFF : (uint16_t)(k >> 13);
			b[i] = round == 0 ? 0xFFFF : round == 1 ? 0xFFFF : round == 2 ? 0x8000 : (uint16_t)(k >> 5);
		}
		const int at = round % 3 * 4, n = 64 - round * 3;
		for (int what = 0; what < 5; what++) {
			memset(x, 0x5A, sizeof(x));
			memset(y, 0x5A, sizeof(y));
			switch (what) {
			case 0: c_copy(x + at, a, n); v_copy(y + at, a, n); break;
			case 1: c_mid(x + at, a, b, n); v_mid(y + at, a, b, n); break;
			case 2: c_near(x + at, a, b, n); v_near(y + at, a, b, n); break;
			case 3: c_next(x + at, a, n); v_next(y + at, a, n); break;
			default: c_zip(x + at, a, b, n); v_zip(y + at, a, b, n); break;
			}
			if (memcmp(x, y, sizeof(x)))
				return false;
		}
	}
	return true;
}
#endif

bool rows_start(void)
{
	static bool tried, vector;
	if (!tried) {
		tried = true;
#if defined(__riscv_xesppie) && !defined(ROWS_PLAIN)
		vector = same();
		if (vector) {
			row_copy = v_copy;
			row_mid = v_mid;
			row_near = v_near;
			row_zip = v_zip;
			row_next = v_next;
		}
#endif
	}
	return vector;
}
