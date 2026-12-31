// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// What the camera's chip gives when it looks at made-up stars (../main/p4/starfix.h: star_pretend), for the tests: so many looks on top of one another, one
// color to a dot. 13,000 electrons to a dot, 4.6 of noise at each reading, 25 a second of its own warmth, a black that isn't nothing, and faults that
// shine. A star of magnitude 0 is some 11,400 electrons a second behind a lens like the P4's
#ifndef STAR_PIC_H
#define STAR_PIC_H
#include "p4/starfix.h"
#include <math.h>
#include <stdlib.h>

#define PIC_FULL 1023
typedef struct { int x, y; double rate; } star_fault_t;
typedef struct {
	int w, h, looks, gain;
	double secs, sky, blur;		// how long each look is; how bright the sky is, electrons a second; how wide a star is, dots
	const star_fault_t *fault;
	int faults;
} star_pic_t;

static double pic_any(uint32_t *seed)
{
	*seed = *seed * 1664525u + 1013904223u;
	return *seed / 4294967296.0;
}
static double pic_bell(uint32_t *seed) { return sqrt(-2 * log(1 - pic_any(seed))) * cos(6.283185307179586 * pic_any(seed)); }
static float pic_rough(uint32_t *seed)		// the same out of a list, for the two million dots of a picture
{
	static float list[4096];
	if (list[1] == 0) {
		uint32_t own = 1;
		for (int i = 0; i < 4096; i++)
			list[i] = (float)pic_bell(&own);
	}
	*seed = *seed * 1664525u + 1013904223u;
	return list[*seed >> 20];
}

static void star_draw(const star_pic_t *o, const star_dot_t *d, int n, uint32_t *seed, uint16_t *sum)
{
	const int W = o->w, H = o->h;
	const double per = 13000.0 / PIC_FULL / o->gain;	// electrons to a step
	float *light = calloc((size_t)(W * H), sizeof(float));
	for (int k = 0; k < n; k++) {
		const double all = d[k].light / 100 * 11400 * o->secs, red = 0.7 + 0.6 * pic_any(seed), blue = 1.7 - red;
		const int cx = (int)lround(d[k].x), cy = (int)lround(d[k].y), r = (int)ceil(o->blur * 4) + 1;
		for (int y = cy - r; y <= cy + r; y++)
			for (int x = cx - r; x <= cx + r; x++)
				if (x >= 0 && y >= 0 && x < W && y < H) {
					const double q = (x - d[k].x) * (x - d[k].x) + (y - d[k].y) * (y - d[k].y);
					light[y * W + x] += (float)(all / (2 * 3.14159265 * o->blur * o->blur) * exp(-q / (2 * o->blur * o->blur)) * (y & 1 ? (x & 1 ? red : 1) : x & 1 ? 1 : blue));
				}
	}
	for (int k = 0; k < o->faults; k++)
		light[o->fault[k].y * W + o->fault[k].x] += (float)(o->fault[k].rate * o->secs);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			const float dx = (float)(x - W / 2) / 1100, dy = (float)(y - H / 2) / 1100, dim = 1 / (1 + 0.6f * (dx * dx + dy * dy)), c = y & 1 ? (x & 1 ? 0.7f : 1) : x & 1 ? 1 : 0.5f;
			const float e = light[y * W + x] + (25 + (float)o->sky * dim * c) * (float)o->secs;		// ... of one look
			float v = 32 + (e < 13000 ? e : 13000) / (float)per + pic_rough(seed) * sqrtf((e + 21) / (float)o->looks) / (float)per;
			v = v < 0 ? 0 : v > PIC_FULL ? PIC_FULL : v;
			sum[y * W + x] = (uint16_t)(v * (float)o->looks + 0.5f);
		}
	free(light);
}
#endif
