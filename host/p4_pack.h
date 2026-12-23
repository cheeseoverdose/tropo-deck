// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// A small map for the T-Display P4's tests, written the way docs/maps.md says: every tile of the blocks around a place,
// zooms 9 to 15, topo, aerial and sea floor, and the sea floor's names: one of each kind close by, and a crowd of them.
// (The pictures use a better one, by tools/mappack.)
#ifndef P4_PACK_H
#define P4_PACK_H

#include "quad_jpeg.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

static void pack_block(const char *dir, int z, unsigned bx, unsigned by, int fmt, const uint8_t *tile, size_t n,
		       int half)
{
	char p[200];
	snprintf(p, sizeof(p), "%s/%d", dir, z);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/%d/%u_%u.tdp", dir, z, bx, by);
	size_t base = 32 + 4096 * 8;
	uint8_t *f = calloc(1, base + n);
	memcpy(f, "TDPK", 4);
	f[4] = 1;
	f[6] = (uint8_t)z;
	f[7] = (uint8_t)fmt;
	for (unsigned e = 0; e < 4096; e++) {
		if (half && e % 2)	// every other tile isn't there: what is under it shows
			continue;
		uint8_t *q = f + 32 + e * 8;
		for (int i = 0; i < 4; i++) {
			q[i] = (uint8_t)(base >> (8 * i));
			q[4 + i] = (uint8_t)(n >> (8 * i));
		}
	}
	memcpy(f + base, tile, n);
	FILE *o = fopen(p, "wb");
	if (o) {
		fwrite(f, 1, base + n, o);
		fclose(o);
	}
	free(f);
}

static void pack_make(const char *root, double lat, double lon)
{
	static const char *const name[3] = { "topo", "aerial", "sea" };
	static uint8_t px[256 * 256], z[100000];
	char dir[200];
	mkdir(root, 0755);
	snprintf(dir, sizeof(dir), "%s/maps", root);
	mkdir(dir, 0755);
	for (int l = 0; l < 3; l++) {
		snprintf(dir, sizeof(dir), "%s/maps/%s", root, name[l]);
		mkdir(dir, 0755);
		// palette tiles: four colors, a line every 32 pixels
		uint8_t head[9] = { 4, 0xBC, 0xEF, 0x20, 0x8A, 0x1F, 0x5C, 0x00, 0x00 };
		for (int i = 0; i < 256 * 256; i++)
			px[i] = (uint8_t)(i % 32 == 0 || i / 256 % 32 == 0 ? 1 : l == 2 ? 2 : 0);
		uLongf n = sizeof(z) - 9;
		memcpy(z, head, 9);
		compress(z + 9, &n, px, sizeof(px));
		for (int zoom = 9; zoom <= 15; zoom++) {
			double w = ldexp(1.0, zoom), la = lat * 3.14159265358979 / 180.0;
			unsigned x = (unsigned)((lon + 180.0) / 360.0 * w) / 64, y = (unsigned)((1.0 - log(tan(la) + 1.0 / cos(la)) /
				3.14159265358979) / 2.0 * w) / 64;
			for (unsigned j = 0; j < 9; j++) {
				unsigned bx = x + j % 3 - 1, by = y + j / 3 - 1;
				if (bx < 1u << 26 && by < 1u << 26)
					pack_block(dir, zoom, bx, by, l == 1, l == 1 ? quad_jpeg : z, l == 1 ? sizeof(quad_jpeg) : n + 9, l == 2);
			}
		}
		snprintf(dir, sizeof(dir), "%s/maps/%s/info.txt", root, name[l]);
		FILE *f = fopen(dir, "w");
		if (f) {
			fprintf(f, "A test's %s\n", name[l]);
			fclose(f);
		}
	}
	snprintf(dir, sizeof(dir), "%s/maps/sea/names.txt", root);
	FILE *f = fopen(dir, "w");
	if (!f)
		return;
	static const struct { char kind; double dy, dx; const char *text; } some[] = {
		{ 'x', 0.012, 0.004, "Te Whanganui-o-Hei /|Cathedral Cove Marine|Reserve: no fishing" },
		{ 'p', -0.004, -0.004, "Never Fail Rock" }, { 'w', -0.012, 0.004, "T\xC5\xAB" "hua Bay" },
		{ 'a', 0.004, -0.008, "An Island" } };
	fprintf(f, "# names 1\n");
	for (unsigned i = 0; i < sizeof(some) / sizeof(some[0]); i++)
		fprintf(f, "%.6f\t%.6f\t%c\t0\t9\t22\t%s\n", lat + some[i].dy, lon + some[i].dx, some[i].kind, some[i].text);
	for (int i = 0; i < 300; i++)
		fprintf(f, "%.6f\t%.6f\t%c\t2\t%d\t22\tPlace|number %d\n", lat + (i * 37 % 101 - 50) * 0.004,
			lon + (i * 53 % 103 - 51) * 0.004, "pwaPWA"[i % 6], 9 + i % 7, i);
	fclose(f);
}
#endif
