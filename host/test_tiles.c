// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// The tile reader (main/tiles.c): a topo pack, an aerial pack and a sea-floor pack written here, read back through it
#define _DEFAULT_SOURCE
#include "tiles.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#include "quad_jpeg.h"

#define TX 64512u	// a zoom 15 tile, the first of its block (block 1008, 640)
#define TY 40960u
#define RGB565(r, g, b) (uint16_t)(((r) & 0xF8) << 8 | ((g) & 0xFC) << 3 | (b) >> 3)

static void put32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)(v >> 24);
}

// One block file holding tile (TX, TY) and, as the sea, the one beside it
static void write_block(const char *dir, unsigned fmt, const unsigned char *tile, size_t n)
{
	char p[256];
	snprintf(p, sizeof(p), "%s/15", dir);
	mkdir(dir, 0755);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/15/%u_%u.tdp", dir, TX / 64, TY / 64);
	size_t base = 32 + 4096 * 8;
	unsigned char *f = calloc(1, base + n);
	memcpy(f, "TDPK", 4);
	f[4] = 1;		// version
	f[6] = 15;		// zoom
	f[7] = (unsigned char)fmt;
	put32(f + 8, TX / 64);
	put32(f + 12, TY / 64);
	put32(f + 32, (uint32_t)base);	// entry 0: the tile
	put32(f + 36, (uint32_t)n);
	memcpy(f + base, tile, n);	// entry 1 stays 0, 0: the sea
	FILE *o = fopen(p, "wb");
	fwrite(f, 1, base + n, o);
	fclose(o);
	free(f);
	snprintf(p, sizeof(p), "%s/info.txt", dir);
	o = fopen(p, "w");
	fprintf(o, "%s\nmore\n", fmt ? "Aerial test" : "Topo test");
	fclose(o);
}

static int near(uint16_t px, int r, int g, int b)
{
	int pr = (px >> 11) << 3, pg = ((px >> 5) & 63) << 2, pb = (px & 31) << 3;
	return abs(pr - r) <= 24 && abs(pg - g) <= 24 && abs(pb - b) <= 24;
}

int main(void)
{
	char root[] = "/tmp/kd_tilesXXXXXX";
	if (!mkdtemp(root))
		return 1;
	char p[256];
	snprintf(p, sizeof(p), "%s/maps", root);
	mkdir(p, 0755);

	// Nothing on the card yet
	CHECK(!tiles_open(root));
	CHECK(!tiles_any() && !tiles_ready());
	CHECK(strcmp(tiles_layer_info(TILES_TOPO), "No map pack on the card") == 0);
	CHECK(!tiles_use(TILES_AERIAL) && tiles_layer() == TILES_TOPO);

	// The topo tile: two colours, the left half red, the right half the sea
	unsigned char t[1 + 4 + 600];
	t[0] = 2;
	t[1] = (unsigned char)RGB565(206, 228, 242);
	t[2] = (unsigned char)(RGB565(206, 228, 242) >> 8);
	t[3] = (unsigned char)RGB565(200, 40, 40);
	t[4] = (unsigned char)(RGB565(200, 40, 40) >> 8);
	unsigned char *ix = malloc(256 * 256);
	for (int i = 0; i < 256 * 256; i++)
		ix[i] = (i % 256) < 128;
	uLongf zn = sizeof(t) - 5;
	CHECK(compress2(t + 5, &zn, ix, 256 * 256, 9) == Z_OK);
	free(ix);
	snprintf(p, sizeof(p), "%s/maps/topo", root);
	write_block(p, 0, t, 5 + zn);

	// Topo only
	CHECK(tiles_open(root));
	CHECK(tiles_has(TILES_TOPO) && !tiles_has(TILES_AERIAL) && tiles_layer() == TILES_TOPO);
	CHECK(tiles_zmin() == 15 && tiles_zmax() == 15);
	CHECK(strcmp(tiles_info(), "Topo test") == 0);
	CHECK(strcmp(tiles_layer_info(TILES_AERIAL), "None on the card") == 0);
	CHECK(!tiles_use(TILES_AERIAL));
	bool empty;
	const uint16_t *px = tiles_get(15, TX, TY, &empty);
	CHECK(px && !empty);
	CHECK(px && px[10 * 256 + 10] == RGB565(200, 40, 40) && px[10 * 256 + 200] == RGB565(206, 228, 242));
	CHECK(!tiles_get(15, TX + 1, TY, &empty) && empty);		// the sea
	CHECK(!tiles_get(15, TX + 64, TY, &empty) && empty);		// no block there
	CHECK(!tiles_get(14, TX / 2, TY / 2, &empty) && !empty);	// not a zoom in the pack

	// A tile cut short on the card, inside its colors or right after them: no tile, and nothing is read as its
	// picture that isn't its own (the whole tile, read a moment ago, is still in the buffer behind it)
	write_block(p, 0, t, 3);
	CHECK(tiles_open(root));
	CHECK(!tiles_get(15, TX, TY, &empty) && !empty);
	write_block(p, 0, t, 5);
	CHECK(tiles_open(root));
	CHECK(!tiles_get(15, TX, TY, &empty) && !empty);
	unsigned char many[100] = { 0 };	// 256 colors, it says, and 100 bytes in all
	write_block(p, 0, many, sizeof(many));
	CHECK(tiles_open(root));
	CHECK(!tiles_get(15, TX, TY, &empty) && !empty);
	write_block(p, 0, t, 5 + zn);
	CHECK(tiles_open(root));
	px = tiles_get(15, TX, TY, &empty);
	CHECK(px && !empty && px[10 * 256 + 10] == RGB565(200, 40, 40));

	// And the aerial photos
	snprintf(p, sizeof(p), "%s/maps/aerial", root);
	write_block(p, 1, quad_jpeg, sizeof(quad_jpeg));
	CHECK(tiles_open(root));
	CHECK(tiles_has(TILES_TOPO) && tiles_has(TILES_AERIAL) && tiles_layer() == TILES_TOPO);
	CHECK(strcmp(tiles_layer_info(TILES_AERIAL), "Aerial test") == 0);
	CHECK(tiles_use(TILES_AERIAL) && tiles_layer() == TILES_AERIAL && strcmp(tiles_info(), "Aerial test") == 0);
	px = tiles_get(15, TX, TY, &empty);
	CHECK(px && !empty);
	if (px) {
		CHECK(near(px[64 * 256 + 64], 200, 40, 40));
		CHECK(near(px[64 * 256 + 192], 40, 180, 60));
		CHECK(near(px[192 * 256 + 64], 40, 60, 200));
		CHECK(near(px[192 * 256 + 192], 240, 240, 240));
	}
	CHECK(!tiles_get(15, TX + 1, TY, &empty) && empty);
	// The topo tile is still there beside it, each from its own pack
	const uint16_t *tp = tiles_get_from(TILES_TOPO, 15, TX, TY, &empty);
	CHECK(tp && tp != px && tp[10 * 256 + 10] == RGB565(200, 40, 40));
	px = tiles_get(15, TX, TY, &empty);
	CHECK(px && near(px[64 * 256 + 64], 200, 40, 40) && px[64 * 256 + 64] != tp[10 * 256 + 10]);

	// And the sea floor: the topo pack's format, in its own folder, with its own tile
	unsigned char st[sizeof(t)];
	memcpy(st, t, sizeof(t));
	st[3] = (unsigned char)RGB565(101, 165, 217);	// where the topo tile is red, deep water
	st[4] = (unsigned char)(RGB565(101, 165, 217) >> 8);
	CHECK(strcmp(tiles_layer_info(TILES_SEA), "None on the card") == 0 && !tiles_has(TILES_SEA));
	CHECK(!tiles_use(TILES_SEA) && tiles_layer() == TILES_AERIAL);
	snprintf(p, sizeof(p), "%s/maps/sea", root);
	write_block(p, 0, st, 5 + zn);
	{
		char q[280];
		snprintf(q, sizeof(q), "%s/info.txt", p);
		FILE *o = fopen(q, "w");
		fprintf(o, "Sea test\nmore\n");
		fclose(o);
	}
	CHECK(tiles_open(root));
	CHECK(tiles_has(TILES_SEA) && tiles_layer() == TILES_AERIAL);	// the pack in use stays the one in use
	CHECK(strcmp(tiles_layer_info(TILES_SEA), "Sea test") == 0);
	CHECK(tiles_layer_zmin(TILES_SEA) == 15 && tiles_layer_zmax(TILES_SEA) == 15);
	CHECK(tiles_use(TILES_SEA) && tiles_layer() == TILES_SEA && strcmp(tiles_info(), "Sea test") == 0);
	px = tiles_get(15, TX, TY, &empty);
	CHECK(px && !empty && px[10 * 256 + 10] == RGB565(101, 165, 217) && px[10 * 256 + 200] == RGB565(206, 228, 242));
	CHECK(!tiles_get(15, TX + 1, TY, &empty) && empty);	// no depths there: the map screen shows the topo tile
	tp = tiles_get_from(TILES_TOPO, 15, TX, TY, &empty);
	CHECK(tp && tp != px && tp[10 * 256 + 10] == RGB565(200, 40, 40));

	// The sea floor's other colours (colours.txt): none on the card, none to pick
	CHECK(!tiles_dark_has() && !tiles_dark() && !tiles_set_dark(true) && !tiles_dark_names());
	{
		char q[280];
		snprintf(q, sizeof(q), "%s/maps/sea/colours.txt", root);
		FILE *o = fopen(q, "w");
		// the deep water becomes black, a line in it (not in this tile) bright; the topo map's sea black too, its
		// paper brown and its ink white. (One of the sea floor's colours here is also the red of the topo pack's
		// tile: that tile has none of the sea floor in it, and its red is still the topo map's)
		fprintf(o, "# colours 1\nDark\nsea\tcee4f2\t000008\nland\t3a280c\tffffff\nname\tf0f0f0\t101010\n"
			"water\t8ccbff\nclosed\tff6a6a\nc\t%04x\t0000\nc\t1234\t45bf\nc\t%04x\t07e0\nnot a line of it\n",
			RGB565(101, 165, 217), RGB565(200, 40, 40));
		fclose(o);
	}
	CHECK(tiles_open(root) && tiles_use(TILES_SEA));
	CHECK(tiles_dark_has() && !tiles_dark() && strcmp(tiles_dark_name(), "Dark") == 0);
	px = tiles_get(15, TX, TY, &empty);
	CHECK(px && px[10 * 256 + 10] == RGB565(101, 165, 217) && !tiles_dark_names());	// in its own until they're picked
	CHECK(tiles_set_dark(true) && tiles_dark());
	px = tiles_get(15, TX, TY, &empty);
	CHECK(px && px[10 * 256 + 10] == 0x0000 && px[10 * 256 + 200] == RGB565(0, 0, 8));	// its water, and the topo map's sea
	tp = tiles_get_from(TILES_TOPO, 15, TX, TY, &empty);	// the topo map under it: by how dark each colour is
	CHECK(tp && tp[10 * 256 + 10] != RGB565(200, 40, 40) && (tp[10 * 256 + 10] >> 11) > (RGB565(58, 40, 12) >> 11));
	CHECK(tp && tp[10 * 256 + 10] != 0x07e0);	// and never as one of the sea floor's, whatever its colour
	const uint16_t *nc = tiles_dark_names();
	CHECK(nc && nc[DARK_INK] == RGB565(240, 240, 240) && nc[DARK_HALO] == RGB565(16, 16, 16) &&
	      nc[DARK_WATER] == RGB565(0x8c, 0xcb, 0xff) && nc[DARK_CLOSED] == RGB565(0xff, 0x6a, 0x6a));
	// and what the screen is filled with where no pack has a tile: its sea, its land
	CHECK(nc && nc[DARK_SEA] == RGB565(0, 0, 8) && nc[DARK_PAPER] == RGB565(0x3a, 0x28, 0x0c));
	CHECK(tiles_use(TILES_TOPO) && !tiles_dark_names());	// the topo map by itself is in its own colours
	tp = tiles_get(15, TX, TY, &empty);
	CHECK(tp && tp[10 * 256 + 10] == RGB565(200, 40, 40));
	CHECK(tiles_use(TILES_SEA) && tiles_set_dark(false) && !tiles_dark());
	px = tiles_get(15, TX, TY, &empty);
	CHECK(px && px[10 * 256 + 10] == RGB565(101, 165, 217));
	{	// one that isn't whole is left alone
		char q[280];
		snprintf(q, sizeof(q), "%s/maps/sea/colours.txt", root);
		FILE *o = fopen(q, "w");
		fprintf(o, "# colours 1\nDark\nsea\tcee4f2\t000008\nc\t1234\t45bf\n");
		fclose(o);
	}
	CHECK(tiles_set_dark(true) && tiles_open(root) && !tiles_dark_has() && !tiles_dark());
	snprintf(p, sizeof(p), "%s/maps/aerial", root);

	// A broken photo: no tile, and no crash
	unsigned char bad[64];
	memcpy(bad, quad_jpeg, sizeof(bad));
	write_block(p, 1, bad, sizeof(bad));
	CHECK(tiles_open(root));
	CHECK(tiles_use(TILES_AERIAL));
	CHECK(!tiles_get(15, TX, TY, &empty) && !empty);

	// No topo pack: the map starts on the aerial photos
	snprintf(p, sizeof(p), "rm -rf %s/maps/topo", root);
	CHECK(system(p) == 0);
	tiles_use(TILES_TOPO);
	CHECK(tiles_open(root));
	CHECK(tiles_layer() == TILES_AERIAL && tiles_ready());

	// The sea floor alone: on that
	snprintf(p, sizeof(p), "rm -rf %s/maps/aerial", root);
	CHECK(system(p) == 0);
	CHECK(tiles_open(root));
	CHECK(tiles_any() && tiles_layer() == TILES_SEA && tiles_ready());

	snprintf(p, sizeof(p), "rm -rf %s", root);
	CHECK(system(p) == 0);
	printf("tiles: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
