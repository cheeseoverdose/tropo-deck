// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A picture just as the camera's chip sends it: ten bits to a dot, four dots in five bytes. On MIPI's wires those are the top eight bits of each of the four,
// and then the last two of all four, and in the P4's memory they should lie the same. But that isn't written down anywhere, and this has yet to run on a real P4. So the
// picture itself is asked: read the right way its dots are like their neighbors, and read any other way they are nonsense. There is nothing of the P4 in it, for
// host/test_star.c
#pragma once
#include <stdint.h>
#include <stdlib.h>

enum { RAW10_MIPI, RAW10_RUN, RAW10_TURNED, RAW10_WAYS };	// that; ten bits after ten bits; as the first, but each four bytes from back to front

static inline int raw10_dot(const uint8_t *p, int i, int how)	// the i-th dot of a row, whose bytes begin at p
{
	const int g = i / 4 * 5, k = i % 4;
	if (how == RAW10_RUN) {
		const int b = g + i % 4 * 10 / 8;
		return (p[b] | p[b + 1] << 8) >> (k * 2) & 1023;
	}
	const int turn = how == RAW10_TURNED ? 3 : 0;
	return p[(g + k) ^ turn] << 2 | (p[(g + 4) ^ turn] >> (2 * k) & 3);
}

// n dots, a multiple of 16, onto what is in s
static inline void raw10_add(const uint8_t *p, uint16_t *s, int n, int how)
{
	if (how != RAW10_MIPI) {
		for (int i = 0; i < n; i++)
			s[i] = (uint16_t)(s[i] + raw10_dot(p, i, how));
		return;
	}
	for (int i = 0; i < n; i += 4, p += 5, s += 4) {
		const uint32_t low = p[4];
		s[0] = (uint16_t)(s[0] + ((uint32_t)p[0] << 2 | (low & 3)));
		s[1] = (uint16_t)(s[1] + ((uint32_t)p[1] << 2 | (low >> 2 & 3)));
		s[2] = (uint16_t)(s[2] + ((uint32_t)p[2] << 2 | (low >> 4 & 3)));
		s[3] = (uint16_t)(s[3] + ((uint32_t)p[3] << 2 | low >> 6));
	}
}

static inline int raw10_how(const uint8_t *pic, int w, int h)
{
	uint32_t apart[RAW10_WAYS] = { 0 }, at = 1;
	for (int i = 0; i < 1500; i++) {
		at = at * 1664525u + 1013904223u;
		const int y = (int)((uint64_t)at * (uint32_t)h >> 32), x = (int)((at * 40503u >> 8) % (uint32_t)(w / 4 - 1)) * 4;
		const uint8_t *row = pic + (size_t)y * (size_t)w * 10 / 8;
		for (int how = 0; how < RAW10_WAYS; how++)
			for (int k = 0; k < 2; k++) {		// two along is the next one of the same color
				const int d = abs(raw10_dot(row, x + k, how) - raw10_dot(row, x + k + 2, how));
				apart[how] += (uint32_t)(d < 64 ? d : 64);
			}
	}
	int best = RAW10_MIPI;
	for (int how = 1; how < RAW10_WAYS; how++)
		if (apart[how] < apart[best] / 2)
			best = how;
	return best;
}
