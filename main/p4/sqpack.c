// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "sqpack.h"
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_rom_crc.h"
#endif

uint32_t sq_check(const uint8_t *p, size_t n)			// CRC-32, zlib's
{
#ifdef ESP_PLATFORM
	return esp_rom_crc32_le(0, p, (uint32_t)n);
#else
	uint32_t c = ~0u;
	while (n--) {
		c ^= *p++;
		for (int k = 0; k < 8; k++)
			c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
	}
	return ~c;
#endif
}

// A code's table, by the next bits of the stream (the first of them lowest): what it stands for << 16, how many bits follow it or how many
// dots it is for << 8, and how long it is, and 16 more where there is more to it than a step. The codes themselves are the usual ones for
// those lengths, in order
static bool table(uint32_t *t, const uint8_t *len, int n, uint32_t (*means)(int sym))
{
	int many[SQ_BITS + 1] = { 0 };
	uint32_t next[SQ_BITS + 1], code = 0, room = 0;
	for (int i = 0; i < n; i++) {
		if (len[i] < 1 || len[i] > SQ_BITS)
			return false;
		many[len[i]]++;
		room += 1u << (SQ_BITS - len[i]);
	}
	if (room > 1u << SQ_BITS)
		return false;
	for (int k = 1; k <= SQ_BITS; k++) {
		next[k] = code;
		code = (code + (uint32_t)many[k]) << 1;
	}
	memset(t, 0, sizeof(uint32_t) << SQ_BITS);
	for (int i = 0; i < n; i++) {
		const uint32_t c = next[len[i]]++;
		uint32_t r = 0;
		for (int k = 0; k < len[i]; k++)
			r |= (c >> k & 1) << (len[i] - 1 - k);
		const uint32_t v = means(i) + len[i];
		for (; r < 1u << SQ_BITS; r += 1u << len[i])
			t[r] = v;
	}
	return true;
}
static uint32_t of_step(int s)					// a small one: itself; a larger one: its size, less the bits that follow
{
	if (s < 32)
		return (uint32_t)((s & 1 ? -(s + 1) : s) / 2) << 16;
	const int b = (s - 32) / 2 + 4;
	return (uint32_t)(2 + (s & 1)) << b << 16 | (uint32_t)b << 8 | 16;
}
static uint32_t of_sea(int s) { return s == SQ_SEAS - 1 - SQ_CALM ? 16 : s > SQ_SEAS - 1 - SQ_CALM ? 1u << (s - (SQ_SEAS - 1 - SQ_CALM)) << 8 | 16 : (((uint32_t)(s / (2 * SQ_G + 1) - SQ_L) << 10) + ((uint32_t)(s % (2 * SQ_G + 1) - SQ_G) << 4)) << 16; }
static uint32_t of_land(int s) { return s == SQ_LANDS - 1 ? 16 : (((uint32_t)(s / 25 - 2) << 10) + ((uint32_t)(s / 5 % 5 - 2) << 5) + (uint32_t)(s % 5 - 2)) << 16; }

bool sq_codes(sq_codes_t *t, const uint8_t *len)
{
	bool ok = true;
	for (int k = 0; k < SQ_SETS; k++, len += SQ_STEPS)
		ok &= table(t->step[k], len, SQ_STEPS, of_step);
	for (int k = 0; k < SQ_SETS; k++, len += SQ_SEAS)
		ok &= table(t->sea[k], len, SQ_SEAS, of_sea);
	for (int k = 0; k < SQ_FEW; k++, len += SQ_LANDS)
		ok &= table(t->land[k], len, SQ_LANDS, of_land);
	return ok;
}

// The stream is of sixteens, and lies on an even address. Its next bits are kept from the third of a word on, so that with the rest masked
// off they are the place in a code's table: m is how many of the word are in use, and there are always fifteen of the stream's after FILL
#define FILL() do { if (m <= 16) { bits |= (uint32_t)*p++ << m; m += 16; } } while (0)
#define TAKE(k) (bits >>= (k), m -= (k))
#define BITS(at, n) (bits >> (2 + (at)) & ((1u << (n)) - 1))
#define NEXT(t) (*(const uint32_t *)(const void *)((const uint8_t *)(t) + (bits & mask)))
#define LEN(e) ((e) & 31)			// ... or, from 16 on, it isn't a plain step: more bits follow, or it is for several dots
#define MORE 16u
#ifdef __riscv
#define HELD(v) __asm__("" : "+r"(v))		// in a register, as it is: the compiler would take it apart, and each dot would pay for that
#else
#define HELD(v) ((void)0)
#endif

bool sq_unpack(const sq_codes_t *t, const uint8_t *in, size_t size, rl_square_t *q, uint8_t *from)
{
	sq_head_t h;
	const size_t before = sizeof(h) + sizeof(q->lo) + sizeof(q->hi);
	if (size < before || ((uintptr_t)in & 1))
		return false;
	memcpy(&h, in, sizeof(h));
	if (before + h.dots + h.from > size || (h.dots & 1) || sq_check(in + 4, before - 4 + h.dots + h.from) != h.check)
		return false;
	memcpy(q->lo, in + sizeof(h), sizeof(q->lo) + sizeof(q->hi));
	q->steps = h.steps;
	const uint16_t *p = (const uint16_t *)(const void *)(in + before), *const end = p + h.dots / 2;
	uint32_t bits = 0, m = 2, mask = ((1u << SQ_BITS) - 1) << 2, more = MORE;
	HELD(mask);
	HELD(more);
	int first = RL_VOID;					// the first dot's sort in the row above
	uint32_t sea_was = 18 << 10;				// the light and the glow of its first dot of the sea
	// (a dot's halves: what it looks like, and then its height)
	uint16_t *row = (uint16_t *)(void *)q->px;
	for (int y = 0; y < RL_W; y++, row += 2 * RL_W) {
		FILL();
		const uint32_t *step = t->step[BITS(0, 3)], *look = t->sea[BITS(3, 3)], *land = t->land[BITS(6, 2)];
		TAKE(8);
		HELD(step);
		HELD(look);
		HELD(land);
		// the heights: each what the dots at its left, over it and over that make likely, and a step
		if (y) {
			uint16_t *o = row, *const stop = row + 2 * RL_W;
			uint32_t left = o[1 - 2 * RL_W], over = left;
			do {
				FILL();
				uint32_t e = NEXT(step);
				const uint32_t above = o[1 - 2 * RL_W], k = LEN(e);
				HELD(e);
				if (__builtin_expect(k >= more, 0)) {
					const uint32_t b = e >> 8 & 31;
					TAKE(k - MORE);
					FILL();
					uint32_t r = e >> 16 | BITS(0, b);
					TAKE(b);
					e = (r >> 1 ^ (0u - (r & 1))) << 16;
				} else {
					TAKE(k);
				}
				left += above - over;
				left += e >> 16;
				over = above;
				o[1] = (uint16_t)left;
				o += 2;
			} while (o != stop);
		} else {
			uint32_t left = 0;
			for (int x = 0; x < RL_W; x++) {
				FILL();
				const uint32_t e = NEXT(step), k = LEN(e);
				uint32_t r = e >> 16;
				if (k >= more) {
					const uint32_t b = e >> 8 & 31;
					TAKE(k - MORE);
					FILL();
					r |= BITS(0, b);
					TAKE(b);
					r = r >> 1 ^ (0u - (r & 1));
				} else {
					TAKE(k);
				}
				left += r;
				row[2 * x + 1] = (uint16_t)left;
			}
		}
		// what it looks like, in runs of one sort: 16 the land, or the sea's four lowest bits
		int x = 0, sort = first, run = 0;		// run: where that sort began
		bool found = false;				// (a dot of the sea in this row)
		uint32_t calm = 0;				// dots yet to come that are as the one before them
		uint32_t sea = sea_was;
		while (x < RL_W) {
			FILL();
			if (BITS(0, 1)) {			// another sort
				sort = (int)BITS(1, 5);
				run = x;
				TAKE(6);
			} else {
				TAKE(1);
			}
			FILL();
			int stop = RL_W;
			if (!BITS(0, 1)) {			// not as far as the row's end
				stop = x + 1 + (int)BITS(1, 7);
				TAKE(8);
				if (stop > RL_W)
					return false;
			} else {
				TAKE(1);
			}
			if (!x)
				first = sort;
			uint16_t *o = row + 2 * x, *const e_ = row + 2 * stop;
			if (sort < 16) {
				sea = (sea & 0x7FF0) | (uint32_t)sort;
				for (; calm && o != e_; calm--, o += 2)		// (a run that was cut in two)
					*o = (uint16_t)sea;
				while (o != e_) {
					FILL();
					const uint32_t e = NEXT(look), k = LEN(e);
					if (__builtin_expect(k >= more, 0)) {
						TAKE(k - MORE);
						calm = e >> 8 & 31;
						if (!calm) {		// neither: here they are
							FILL();
							sea = BITS(0, 11) << 4 | (uint32_t)sort;
							TAKE(11);
							calm = 1;
						}
						if (!found) {
							found = true;
							sea_was = sea & 0x7FF0;
						}
						for (; calm && o != e_; calm--, o += 2)
							*o = (uint16_t)sea;
						continue;
					}
					TAKE(k);
					sea += e >> 16;
					if (__builtin_expect(!found, 0)) {
						found = true;
						sea_was = sea & 0x7FF0;
					}
					*o = (uint16_t)sea;
					o += 2;
				}
			} else {
				for (int i = x; o != e_; i++, o += 2) {
					const uint16_t *const far = o - 8 * RL_W;
					uint32_t c = i - run > 3 ? o[-8] : y > 3 && (*far & RL_LAND) ? *far : 0x4210;
					FILL();
					const uint32_t e = NEXT(land), k = LEN(e);
					if (k < more) {
						TAKE(k);
						c += e >> 16;
					} else {
						TAKE(k - MORE);
						FILL();
						c = BITS(0, 15);
						TAKE(15);
					}
					*o = (uint16_t)((c & 32767) | RL_LAND);
				}
			}
			x = stop;
		}
		if (p > end + 1)
			return false;
	}
	if (!from)
		return true;
	p = end;						// the surveys: a row as the one above it, or in runs
	bits = 0;
	m = 2;
	for (int y = 0; y < RL_W; y++) {
		uint8_t *const row = from + y * RL_W;
		FILL();
		const bool same = BITS(0, 1);
		TAKE(1);
		if (same && !y)
			return false;
		for (int x = 0; x < RL_W && !same;) {
			FILL();
			const int k = (int)BITS(0, 4), run = (int)BITS(4, 8) + 1;
			TAKE(12);
			if (x + run > RL_W)
				return false;
			memset(row + x, k, (size_t)run);
			x += run;
		}
		if (same)
			memcpy(row, row - RL_W, RL_W);
		if (p > end + h.from / 2 + 1)
			return false;
	}
	return true;
}
