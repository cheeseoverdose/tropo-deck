// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// The tile reader (main/tiles.c): a topo pack and an aerial pack written here, read back through it
#define _DEFAULT_SOURCE
#include "tiles.h"
#include "cardkind.h"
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

// A card of two sectors that matter: its first, and the first of its partition at 8
static uint8_t card[9][512];
static int unread = -1;
static bool sector(void *ctx, uint32_t n, uint8_t *b)
{
	(void)ctx;
	if ((int)n == unread || n > 8)
		return false;
	memcpy(b, card[n], 512);
	return true;
}
static bool kind_is(const char *want) { return strcmp(card_kind(sector, NULL, 9), want) == 0; }
static void ends(uint8_t *b) { b[510] = 0x55, b[511] = 0xAA; }
static void test_kinds(void)
{
	memset(card, 0, sizeof(card));
	CHECK(kind_is("not formatted yet"));
	memset(card, 0xFF, sizeof(card));
	CHECK(kind_is("not formatted yet"));
	memset(card, 0, sizeof(card));
	card[0][100] = 7;
	CHECK(kind_is("not FAT32 or exFAT"));
	unread = 0;
	CHECK(kind_is("it can't be read"));
	unread = -1;
	// the whole card one volume
	memset(card, 0, sizeof(card));
	ends(card[0]);
	memcpy(card[0] + 3, "NTFS    ", 8);
	CHECK(kind_is("NTFS: make it FAT32 or exFAT"));
	memcpy(card[0] + 3, "EXFAT   ", 8);
	CHECK(kind_is("damaged: check it on a PC"));
	// ... or in a partition
	memset(card, 0, sizeof(card));
	ends(card[0]);
	card[0][446 + 4] = 7;
	card[0][446 + 8] = 8;
	CHECK(kind_is("not formatted yet"));
	ends(card[8]);
	memcpy(card[8] + 3, "NTFS    ", 8);
	CHECK(kind_is("NTFS: make it FAT32 or exFAT"));
	memcpy(card[8] + 3, "MSDOS5.0", 8);
	memcpy(card[8] + 82, "FAT32   ", 8);
	CHECK(kind_is("damaged: check it on a PC"));
	unread = 8;
	CHECK(kind_is("it can't be read"));
	unread = -1;
	card[0][446 + 8] = 200;			// (past its end)
	CHECK(kind_is("not FAT32 or exFAT"));
	card[0][446 + 4] = 0xEE;
	CHECK(kind_is("make it FAT32 on a Windows PC"));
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
	CHECK(strcmp(tiles_layer_info(TILES_TOPO), "no maps/topo folder") == 0);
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
	CHECK(strcmp(tiles_layer_info(TILES_AERIAL), "no maps/aerial folder") == 0);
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

	// A broken photo: no tile, and no crash
	unsigned char bad[64];
	memcpy(bad, quad_jpeg, sizeof(bad));
	write_block(p, 1, bad, sizeof(bad));
	CHECK(tiles_open(root));
	CHECK(tiles_use(TILES_AERIAL));
	CHECK(!tiles_get(15, TX, TY, &empty) && !empty);

	// The aerial pack alone: the map starts on it
	snprintf(p, sizeof(p), "rm -rf %s/maps/topo", root);
	CHECK(system(p) == 0);
	tiles_use(TILES_TOPO);
	CHECK(tiles_open(root));
	CHECK(tiles_layer() == TILES_AERIAL && tiles_ready());

	// Copied to the card by hand, and not quite where it belongs: a level too high or too low, or inside another folder. It is found all the
	// same; and where there are two, the one in its place is taken
	static const char *const at[] = { "topo", "maps/maps/topo", "Tropo maps/maps/topo", "backup/topo" };
	for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
		snprintf(p, sizeof(p), "rm -rf %s && mkdir -p '%s/%s' %s/DCIM/100 %s/.hidden/maps/topo/15 && touch %s/readme.txt", root, root, at[i], root, root, root);
		CHECK(system(p) == 0);
		CHECK(!tiles_open(root));		// (an empty folder of that name is none)
		snprintf(p, sizeof(p), "%s/%s", root, at[i]);
		write_block(p, 0, t, 5 + zn);
		CHECK(tiles_open(root) && tiles_has(TILES_TOPO) && !tiles_has(TILES_AERIAL) && strcmp(tiles_layer_info(TILES_TOPO), "Topo test") == 0);
		px = tiles_get(15, TX, TY, &empty);
		CHECK(px && !empty && px[10 * 256 + 10] == RGB565(200, 40, 40));
	}
	snprintf(p, sizeof(p), "mkdir -p %s/maps/topo", root);
	CHECK(system(p) == 0);
	snprintf(p, sizeof(p), "%s/maps/topo", root);
	write_block(p, 0, t, 3);			// (cut short, to tell it by)
	CHECK(tiles_open(root) && !tiles_get(15, TX, TY, &empty) && !empty);

	// A card that answers and can't be used: what it is
	test_kinds();

	snprintf(p, sizeof(p), "rm -rf %s", root);
	CHECK(system(p) == 0);
	printf("tiles: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
