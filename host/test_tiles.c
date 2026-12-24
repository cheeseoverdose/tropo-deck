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

static struct { int n, stop; uint32_t x, y; } walked;
static bool walk(uint32_t x, uint32_t y, void *ctx)
{
	(void)ctx;
	walked.n++;
	walked.x = x;
	walked.y = y;
	return walked.n != walked.stop;
}

// ---- The bare map: the topo taken out of the topo maps' tiles and the sea floor's -----------------------------------
// The colors are LINZ's own, measured on its maps, and all those that tools/mappack/sea.py draws a sea floor with
#define LAND RGB565(238, 236, 226)
static const struct { uint8_t r, g, b; bool stays; } inks[] = {
	{ 250, 250, 248, false },	// the paper,
	{ 241, 145, 0, false }, { 218, 132, 0, false }, { 246, 198, 124, false }, { 248, 222, 186, false },	// contour lines,
	{ 201, 178, 111, false }, { 181, 143, 48, false },	// those over bush,
	{ 233, 239, 213, false }, { 211, 220, 195, false }, { 201, 210, 180, false }, { 188, 203, 164, false },	// bush, lit
	{ 184, 197, 148, false }, { 153, 166, 143, false },	// and in the shade,
	{ 236, 239, 235, false }, { 199, 203, 199, false },	// towns,
	{ 179, 183, 177, false }, { 143, 146, 143, false },	// shading
	{ 0, 0, 0, true }, { 0, 139, 202, true }, { 105, 185, 224, true }, { 177, 217, 238, true },	// ink, rivers, the coast,
	{ 209, 231, 245, true }, { 206, 228, 242, true }, { 234, 99, 0, true },	// water, the highways
	{ 214, 241, 243, true }, { 191, 230, 241, true }, { 168, 216, 238, true }, { 144, 199, 233, true },	// the depths,
	{ 121, 182, 226, true }, { 101, 165, 217, true }, { 74, 131, 192, true }, { 30, 82, 154, true },	// their contours
	{ 12, 46, 116, true }, { 14, 34, 94, true }, { 70, 92, 140, true }, { 200, 16, 16, true },	// and figures, closed areas
	{ 138, 182, 161, true },	// a stream's soft edge in the bush
	{ 178, 202, 98, false }, { 236, 243, 218, false }, { 225, 234, 195, false },	// trees; scrub and bush on the flat,
	{ 230, 232, 196, false },	// and what dries, which is the color of bush too: here it is, with paper round it. Last
};
#define INKS (sizeof(inks) / sizeof(inks[0]))

// A picture of n colors as the one tile of the topo pack, and of the sea floor's
static void in_both_packs(const char *root, const uint16_t *pal, unsigned n, const unsigned char *px)
{
	static unsigned char t[100000];
	char p[128];
	t[0] = (unsigned char)n;
	for (unsigned i = 0; i < n; i++) {
		t[1 + 2 * i] = (unsigned char)pal[i];
		t[2 + 2 * i] = (unsigned char)(pal[i] >> 8);
	}
	uLongf len = sizeof(t) - 1 - 2 * n;
	CHECK(compress(t + 1 + 2 * n, &len, px, 256 * 256) == Z_OK);
	snprintf(p, sizeof(p), "%s/maps/topo", root);
	write_block(p, 0, t, 1 + 2 * n + len);
	snprintf(p, sizeof(p), "%s/maps/sea", root);
	write_block(p, 0, t, 1 + 2 * n + len);
	CHECK(tiles_open(root));
}

static void test_bare(const char *root)
{
	static unsigned char px[256 * 256];
	const unsigned flat = INKS - 1, ink = 17, gray = 16, paper = 0;
	for (unsigned i = 0; i < 256 * 256; i++) {	// a square of each, 24 pixels to a side, with paper round it
		unsigned x = i % 256, y = i / 256, k = y / 32 * 8 + x / 32;
		px[i] = (unsigned char)(k < INKS && x % 32 >= 4 && x % 32 < 28 && y % 32 >= 4 && y % 32 < 28 ? k : paper);
		if (y >= 200 && x < 100 && x % 4 == 0 && y % 4 == 0)
			px[i] = (unsigned char)flat;	// the bush's color as it is on a hillside: here and there
	}
	for (unsigned y = 210; y < 250; y++) {		// a stroke of a letter, gray along its edges
		px[y * 256 + 150] = px[y * 256 + 152] = (unsigned char)gray;
		px[y * 256 + 151] = (unsigned char)ink;
		px[y * 256 + 200] = INKS;		// and a road's edge as a tile with hardly any black has it
	}
	for (unsigned x = 170; x < 190; x++) {		// (and a level stroke)
		px[215 * 256 + x] = px[217 * 256 + x] = (unsigned char)gray;
		px[216 * 256 + x] = (unsigned char)ink;
	}
	uint16_t pal[INKS + 1];
	for (unsigned i = 0; i <= INKS; i++)
		pal[i] = i < INKS ? RGB565(inks[i].r, inks[i].g, inks[i].b) : RGB565(132, 109, 57);
	in_both_packs(root, pal, INKS + 1, px);
	CHECK(tiles_has(TILES_BARE) && !tiles_use(TILES_BARE));
	CHECK(tiles_layer_zmin(TILES_BARE) == 15 && tiles_layer_zmax(TILES_BARE) == 15);
	static uint16_t got[256 * 256];
	bool empty;
	for (int l = 0; l < 2; l++) {		// the topo maps' pack bare, and the sea floor's, which always is
		CHECK(tiles_read(l ? TILES_SEA : TILES_BARE, 15, TX, TY, got, &empty));
		for (unsigned k = 0; k < INKS; k++) {
			uint16_t c = RGB565(inks[k].r, inks[k].g, inks[k].b);
			int as = 0;
			for (unsigned y = 8; y < 24; y++)
				for (unsigned x = 8; x < 24; x++)
					as += got[(k / 8 * 32 + y) * 256 + k % 8 * 32 + x] == (inks[k].stays ? c : LAND);
			if (as != 256)
				printf("ink %u (%u %u %u): %d of 256\n", k, inks[k].r, inks[k].g, inks[k].b, as);
			CHECK(as == 256);
		}
		int lands = 0;
		for (unsigned y = 200; y < 256; y++)
			for (unsigned x = 0; x < 100; x++)
				lands += got[y * 256 + x] == LAND;
		CHECK(lands == 56 * 100);
		uint16_t a = got[230 * 256 + 150], b = got[230 * 256 + 152];
		CHECK(got[230 * 256 + 151] == 0 && a == b && a != LAND && (a >> 5 & 63) < 48 && (a >> 5 & 63) > 16);
		CHECK(got[230 * 256 + 149] == LAND && got[230 * 256 + 153] == LAND);
		CHECK(got[216 * 256 + 180] == 0 && got[215 * 256 + 180] == a && got[217 * 256 + 180] == a);
		a = got[230 * 256 + 200];
		CHECK((a >> 5 & 63) < 48 && (a >> 5 & 63) > 32 && (a >> 11) - (a & 31) < 3);	// gray, and plain to see
	}
	// The topo map itself is as it was, also with the bare one read between
	const uint16_t *o = tiles_get_from(TILES_TOPO, 15, TX, TY, &empty);
	const uint16_t *q = tiles_get_from(TILES_BARE, 15, TX, TY, &empty);
	CHECK(o && q && o != q && o[16 * 256 + 48] == RGB565(241, 145, 0) && q[16 * 256 + 48] == LAND);
	CHECK(tiles_get_from(TILES_TOPO, 15, TX, TY, &empty) == o && tiles_get_from(TILES_BARE, 15, TX, TY, &empty) == q);
	CHECK(!tiles_get_from(TILES_BARE, 15, TX + 1, TY, &empty) && empty);
	CHECK(!tiles_read(TILES_BARE, 14, TX, TY, got, &empty) && !tiles_has(TILES_BARE + 1) && !tiles_has(-1));
}

// A shore: bush; the coast and the line's soft edge; a flat that dries, with sand on it (dots), something gray, and a
// jetty; the contour where the depths begin, and shallow water with the white round a number on it. What dries has the
// bush's color, and the sea floor's pack says which are its own (colours.txt): its builder keeps the bush a step off.
// The topo pack knows of no such thing, and a sea floor from before that list, or with half of one, has only the inks to
// go by: there it all goes
enum { S_BUSH, S_COAST, S_SOFT, S_FLAT, S_INK, S_GRAY, S_JETTY, S_CONTOUR, S_WATER, S_WHITE, S_COLORS };
#define HALO RGB565(255, 255, 247)
#define DRIES RGB565(230, 232, 196)
#define SHALLOW RGB565(214, 241, 243)
#define NAVY RGB565(12, 46, 116)

static int shore_at(int x, int y)
{
	if (y < 100)
		return S_BUSH;
	if (y < 103)
		return y < 102 ? S_COAST : S_SOFT;
	if (y >= 180)
		return y == 180 ? S_CONTOUR : x / 8 == 25 && y / 8 == 27 ? S_WHITE : S_WATER;
	return x % 16 == 5 && y % 16 == 9 ? S_INK : x % 16 == 12 && y % 16 == 3 ? S_GRAY :
		y == 156 && x > 100 && x < 140 ? S_JETTY : S_FLAT;
}

static void test_shore(const char *root)
{
	static unsigned char px[256 * 256];
	static uint16_t got[256 * 256];
	static const uint16_t dark[3] = { RGB565(52, 74, 40), RGB565(22, 78, 138), RGB565(70, 180, 255) };
	const uint16_t brown = RGB565(58, 40, 12), white = 0xFFFF;
	char list[128];
	bool empty;
	snprintf(list, sizeof(list), "%s/maps/sea/colours.txt", root);
	for (int i = 0; i < 256 * 256; i++)
		px[i] = (unsigned char)shore_at(i % 256, i / 256);
	for (int k = 0; k < 3; k++) {		// no list; half of one; and a whole one
		const bool listed = k == 2;
		uint16_t pal[S_COLORS] = { listed ? DRIES + 0x20 : DRIES, RGB565(0, 139, 202), RGB565(201, 221, 192), DRIES, 0,
			RGB565(143, 146, 143), RGB565(115, 116, 98), NAVY, SHALLOW, HALO };
		remove(list);
		FILE *o = k ? fopen(list, "w") : NULL;
		if (o) {
			fprintf(o, "# colours 1\nDark\nsea\tcee4f2\t1a202a\nland\t3a280c\tffffff\nname\tffffff\t000000\n"
				"water\t8ccbff\n%sc\t%04x\t%04x\nc\t%04x\t%04x\nc\t%04x\t%04x\nc\t%04x\t0000\n",
				listed ? "closed\tff6a6a\n" : "", DRIES, dark[0], SHALLOW, dark[1], NAVY, dark[2], HALO);
			fclose(o);
		}
		in_both_packs(root, pal, S_COLORS, px);
		CHECK(tiles_set_dark(true) == listed);
		for (int how = 0; how < 4; how++) {	// the sea floor's tile and the bare one, light and dark
			const bool sea = how < 2, night = how % 2;
			if (night && !listed)
				continue;
			tiles_set_dark(night);
			CHECK(tiles_dark() == night && tiles_read(sea ? TILES_SEA : TILES_BARE, 15, TX, TY, got, &empty));
			const uint16_t paper = night ? brown : LAND;
			const uint16_t shore = !sea || !listed ? paper : night ? dark[0] : DRIES;
			const uint16_t line = got[100 * 256], jetty = got[156 * 256 + 120];
			int off = 0;
			for (int i = 0; i < 256 * 256; i++) {
				uint16_t want = 0;
				switch (px[i]) {
				case S_BUSH: want = paper; break;
				case S_COAST: want = line; break;
				case S_INK: want = night ? white : 0; break;
				case S_JETTY: want = jetty; break;
				case S_CONTOUR: want = night ? sea ? dark[2] : got[180 * 256] : NAVY; break;
				case S_WATER: want = night ? sea ? dark[1] : got[181 * 256] : SHALLOW; break;
				case S_WHITE: want = !sea || !listed ? paper : night ? 0 : HALO; break;
				default: want = shore;	// the flat; and the soft edge and the gray on it
				}
				if (got[i] != want && !off++)
					printf("shore, listed %d, how %d: %d, %d is %04x, not %04x\n", listed, how, i % 256, i / 256, got[i],
					       want);
			}
			CHECK(!off);
			CHECK(night ? line >> 11 > brown >> 11 : line == RGB565(0, 139, 202));
			CHECK(jetty != shore && jetty != paper);	// a dark line on it is no soft edge
		}
	}
	remove(list);
	CHECK(tiles_open(root) && !tiles_dark_has());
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
	// What it covers: its one tile, whatever else is in the folder; nothing at another zoom
	snprintf(p, sizeof(p), "cd %s/maps/sea/15 && touch 1008_640.tdp.part 7_7.txt 9_9.tdp", root);
	CHECK(system(p) == 0);
	{	// and beside it one that is all of one color, as the mainland is: that is no sea floor
		unsigned char land[200] = { 1, 0x7C, 0xEF }, entry[8] = { 0 };
		static const unsigned char none[256 * 256];
		uLongf n = sizeof(land) - 3;
		CHECK(compress2(land + 3, &n, none, sizeof(none), 9) == Z_OK);
		char q[280];
		snprintf(q, sizeof(q), "%s/maps/sea/15/%u_%u.tdp", root, TX / 64, TY / 64);
		FILE *o = fopen(q, "r+b");
		CHECK(o && fseek(o, 0, SEEK_END) == 0);
		put32(entry, (uint32_t)ftell(o));
		put32(entry + 4, (uint32_t)n + 3);
		CHECK(fwrite(land, 1, n + 3, o) == n + 3);
		CHECK(fseek(o, 32 + ((TY % 64) * 64 + (TX + 1) % 64) * 8, SEEK_SET) == 0 && fwrite(entry, 1, 8, o) == 8);
		fclose(o);
		CHECK(tiles_open(root));
		const uint16_t *t = tiles_get_from(TILES_SEA, 15, TX + 1, TY, &empty);
		CHECK(t && t[0] == LAND && t[65535] == LAND);
	}
	tiles_walk(TILES_SEA, 15, walk, NULL);
	CHECK(walked.n == 1 && walked.x == TX && walked.y == TY);
	tiles_walk(TILES_SEA, 14, walk, NULL);
	CHECK(walked.n == 1);
	px = tiles_get(15, TX, TY, &empty);
	CHECK(px && px[10 * 256 + 10] == RGB565(101, 165, 217));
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
	tp = tiles_get_from(TILES_BARE, 15, TX, TY, &empty);	// the bare map round it: by how dark each colour is
	CHECK(tp && tp[10 * 256 + 10] != RGB565(200, 40, 40) && (tp[10 * 256 + 10] >> 11) > (RGB565(58, 40, 12) >> 11));
	CHECK(tp && tp[10 * 256 + 10] != 0x07e0);	// and never as one of the sea floor's, whatever its colour
	const uint16_t *nc = tiles_dark_names();
	CHECK(nc && nc[DARK_INK] == RGB565(240, 240, 240) && nc[DARK_HALO] == RGB565(16, 16, 16) &&
	      nc[DARK_WATER] == RGB565(0x8c, 0xcb, 0xff) && nc[DARK_CLOSED] == RGB565(0xff, 0x6a, 0x6a));
	// and what the screen is filled with where no pack has a tile: its sea, its land
	CHECK(nc && nc[DARK_SEA] == RGB565(0, 0, 8) && nc[DARK_PAPER] == RGB565(0x3a, 0x28, 0x0c));
	CHECK(tiles_use(TILES_TOPO));	// the topo map by itself is in its own colours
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
	test_bare(root);
	test_shore(root);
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
