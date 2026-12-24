// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Small maps for the T-Display P4's tests and the T-Deck's, written the way docs/maps.md says: every tile of the blocks
// around a place, zooms 9 to 15, topo, aerial and sea floor, and the sea floor's names: one of each kind close by, and a
// crowd of them; and a coast in plain colors, to tell whose map is on the screen. (The pictures use a better one, by
// tools/mappack.)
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

// The tiles from (x0, y0) to (x1, y1) of a zoom, all of them this one; or only those with an even x
static void pack_range(const char *dir, int z, unsigned x0, unsigned y0, unsigned x1, unsigned y1, bool even,
		       const uint8_t *tile, size_t n)
{
	char p[200];
	size_t base = 32 + 4096 * 8;
	snprintf(p, sizeof(p), "%s/%d", dir, z);
	mkdir(p, 0755);
	for (unsigned by = y0 / 64; by <= y1 / 64; by++)
		for (unsigned bx = x0 / 64; bx <= x1 / 64; bx++) {
			uint8_t *f = calloc(1, base + n);
			memcpy(f, "TDPK", 4);
			f[4] = 1;
			f[6] = (uint8_t)z;
			for (unsigned e = 0; e < 4096; e++) {
				unsigned x = bx * 64 + e % 64, y = by * 64 + e / 64;
				bool in = x >= x0 && x <= x1 && y >= y0 && y <= y1 && !(even && x % 2);
				for (int i = 0; i < 4 && in; i++) {
					f[32 + e * 8 + (unsigned)i] = (uint8_t)(base >> (8 * i));
					f[36 + e * 8 + (unsigned)i] = (uint8_t)(n >> (8 * i));
				}
			}
			memcpy(f + base, tile, n);
			snprintf(p, sizeof(p), "%s/%d/%u_%u.tdp", dir, z, bx, by);
			FILE *o = fopen(p, "wb");
			if (o) {
				fwrite(f, 1, base + n, o);
				fclose(o);
			}
			free(f);
		}
}

static void pack_xy(double lat, double lon, int z, unsigned *x, unsigned *y)
{
	double w = ldexp(1.0, z), la = lat * 3.14159265358979 / 180.0;
	*x = (unsigned)((lon + 180.0) / 360.0 * w);
	*y = (unsigned)((1.0 - log(tan(la) + 1.0 / cos(la)) / 3.14159265358979) / 2.0 * w);
}

// A coast: the left half of every tile is land and the right half sea. On the topo map the land is all the orange that
// LINZ prints contour lines in, on the sea floor's all bush, as it is on a shaded slope, so that neither is missed where
// it shows. The topo map and the photos go some way round a place, the sea floor a few kilometers round another, and
// its sea is another blue at each zoom. Closer in than zoom 13 it has only every other tile, as a real one has none
// inland. which: 1 topo, 2 photos, 4 the sea floor, 8 and its other colors, dark ones (colours.txt)
#define PK_RGB(r, g, b) ((uint16_t)(((r) & 0xF8) << 8 | ((g) & 0xFC) << 3 | (b) >> 3))
#define PK_LINES PK_RGB(241, 145, 0)
#define PK_BUSH PK_RGB(200, 214, 174)
#define PK_WATER PK_RGB(209, 231, 245)
#define PK_BARE PK_RGB(238, 236, 226)		// what the land is on the bare map (tiles.c)
#define PK_PHOTO_LAND PK_RGB(24, 112, 24)
#define PK_PHOTO_SEA PK_RGB(120, 24, 88)
#define PK_SEA(z) PK_RGB(24, 40 + 24 * ((z) - 10), 200)
#define PK_DARK(z) PK_RGB(0, 24 * ((z) - 9), 120)
#define PK_DARK_LAND PK_RGB(58, 40, 12)		// what the land is in the dark, and the topo map's sea
#define PK_DARK_WATER PK_RGB(26, 32, 42)

// A color of the topo map's as the dark has it, by how dark it is: what a contour line or the bush would be there
static uint16_t pk_dim(uint16_t c)
{
	int r = c >> 11, g = c >> 5 & 63, b = c & 31;
	int dark = 255 - ((77 * (r << 3 | r >> 2) + 150 * (g << 2 | g >> 4) + 29 * (b << 3 | b >> 2)) >> 8);
	return PK_RGB(58 + 197 * dark / 255, 40 + 215 * dark / 255, 12 + 243 * dark / 255);
}

static void pack_coast(const char *root, double lat, double lon, double sea_lat, double sea_lon, int which)
{
	static const char *const name[3] = { "topo", "aerial", "sea" };
	static uint8_t px[256 * 256], t[5 + 1000];
	char dir[200];
	mkdir(root, 0755);
	snprintf(dir, sizeof(dir), "%s/maps", root);
	mkdir(dir, 0755);
	for (int i = 0; i < 256 * 256; i++)
		px[i] = i % 256 >= 128;
	uLongf n = sizeof(t) - 5;
	compress(t + 5, &n, px, sizeof(px));
	for (int l = 0; l < 3; l++) {
		if (!(which & 1 << l))
			continue;
		snprintf(dir, sizeof(dir), "%s/maps/%s", root, name[l]);
		mkdir(dir, 0755);
		for (int z = 10; z <= (l == 2 ? 17 : 15); z++) {
			uint16_t c[2] = { l == 0 ? PK_LINES : l == 1 ? PK_PHOTO_LAND : PK_BUSH,
					  l == 0 ? PK_WATER : l == 1 ? PK_PHOTO_SEA : PK_SEA(z) };
			unsigned x0, y0, x1, y1;	// (the same ground at every zoom: whole tiles of zoom 13)
			double a = l == 2 ? sea_lat : lat, o = l == 2 ? sea_lon : lon, da = l == 2 ? 0.03 : 0.8, dn = l == 2 ? 0.04 : 0.8;
			pack_xy(a + da, o - dn, 13, &x0, &y0);
			pack_xy(a - da, o + dn, 13, &x1, &y1);
			x0 = z < 13 ? x0 >> (13 - z) : x0 << (z - 13);
			y0 = z < 13 ? y0 >> (13 - z) : y0 << (z - 13);
			x1 = z < 13 ? x1 >> (13 - z) : ((x1 + 1) << (z - 13)) - 1;
			y1 = z < 13 ? y1 >> (13 - z) : ((y1 + 1) << (z - 13)) - 1;
			t[0] = 2;
			for (int i = 0; i < 4; i++)
				t[1 + i] = (uint8_t)(c[i / 2] >> (8 * (i % 2)));
			pack_range(dir, z, x0, y0, x1, y1, l == 2 && z > 13, t, n + 5);
		}
		snprintf(dir, sizeof(dir), "%s/maps/%s/info.txt", root, name[l]);
		FILE *f = fopen(dir, "w");
		if (f) {
			fprintf(f, "A coast's %s\n", name[l]);
			fclose(f);
		}
	}
	snprintf(dir, sizeof(dir), "%s/maps/sea/colours.txt", root);
	FILE *f = (which & 12) == 12 ? fopen(dir, "w") : NULL;
	if (!f)
		return;
	fprintf(f, "# colours 1\nDark\nsea\td1e7f5\t1a202a\nland\t3a280c\tffffff\nname\tffffff\t000000\nwater\t8ccbff\n"
		"closed\tff6a6a\n");
	for (int z = 10; z <= 17; z++)
		fprintf(f, "c\t%04x\t%04x\n", PK_SEA(z), PK_DARK(z));
	fclose(f);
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
