// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// A file of names for the map (../tools/names/make_names.py says how it is laid out), written small for the tests
#ifndef NAMES_SIM_H
#define NAMES_SIM_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct { double lat, lon; int kind, from; const char *text; } sim_name_t;

static void sim_world(double lat, double lon, double *x, double *y)	// of the whole world, 0 to 1
{
	const double la = lat * M_PI / 180;
	*x = (lon + 180) / 360;
	*y = (1 - log(tan(la) + 1 / cos(la)) / M_PI) / 2;
}

static void sim_u32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }

// n names, by the zoom they are shown from, in squares of zoom 10 from (x0, y0). How long it is
static size_t sim_names(uint8_t *b, size_t room, const sim_name_t *v, int n, unsigned x0, unsigned y0, unsigned across, unsigned down)
{
	memset(b, 0, room);
	memcpy(b, "TNLB\1\0\12", 7);
	const uint16_t h[4] = { (uint16_t)x0, (uint16_t)y0, (uint16_t)across, (uint16_t)down };
	for (int i = 0; i < 8; i++)
		b[8 + i] = (uint8_t)(h[i / 2] >> 8 * (i % 2));
	sim_u32(b + 16, (uint32_t)n);
	size_t at = 32 + 4 * (across * down + 2);
	for (unsigned g = 0; g <= across * down; g++) {
		sim_u32(b + 32 + 4 * g, (uint32_t)at);
		for (int k = 0; k < 24 * n; k++) {	// (those shown from furthest off first)
			const int i = k % n;
			double x, y;
			if (v[i].from != k / n)
				continue;
			sim_world(v[i].lat, v[i].lon, &x, &y);
			const unsigned cx = (unsigned)(x * 1024), cy = (unsigned)(y * 1024), len = (unsigned)strlen(v[i].text);
			if (g ? cx != x0 + (g - 1) % across || cy != y0 + (g - 1) / across : v[i].from > 10)
				continue;
			if (g) {
				const uint16_t p[2] = { (uint16_t)((x * 1024 - cx) * 65536), (uint16_t)((y * 1024 - cy) * 65536) };
				for (int q = 0; q < 4; q++)
					b[at++] = (uint8_t)(p[q / 2] >> 8 * (q % 2));
			} else {
				sim_u32(b + at, (uint32_t)(x * 4294967296.0));
				sim_u32(b + at + 4, (uint32_t)(y * 4294967296.0));
				at += 8;
			}
			b[at++] = (uint8_t)v[i].kind;
			b[at++] = (uint8_t)v[i].from;
			b[at++] = (uint8_t)len;
			memcpy(b + at, v[i].text, len);
			at += len;
		}
	}
	sim_u32(b + 32 + 4 * (across * down + 1), (uint32_t)at);
	return at;
}

static void sim_names_to(const char *path, const uint8_t *b, size_t n)
{
	FILE *f = fopen(path, "wb");
	if (f) {
		fwrite(b, 1, n, f);
		fclose(f);
	}
}
#endif
