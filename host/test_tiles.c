// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// The tile reader (main/tiles.c): a topo pack and an aerial pack written here, read back through it; and read by another thread, while
// one draws with what is here
#define _DEFAULT_SOURCE
#include "print.h"
#include "tiles.h"
#include "cardkind.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <unistd.h>
#include <zlib.h>

static int fails, checks;
static uint32_t now_ms = 100000;
uint32_t hw_ms(void) { return now_ms; }
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#include "quad_jpeg.h"
#include "world_jpeg.h"

#define TX 64512u	// a zoom 15 tile, the first of its block (block 1008, 640)
#define TY 40960u
static bool red(uint16_t c) { return (c >> 11 << 3) > 130 && (c >> 11 << 3) > (c >> 5 & 63) * 4 + 90; }	// (the square in a topo tile, its print's clean-up done)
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

// ---- Read by a task of its own, while the map is drawn with what is here ----
static unsigned hue_of(uint32_t x, uint32_t y) { return (x * 7 + y * 13) % 200 + 20; }
static size_t pack_tile(uint32_t x, uint32_t y, unsigned char *t, size_t room)	// one color, its own
{
	static unsigned char ix[256 * 256];
	const uint16_t c = RGB565(hue_of(x, y), 255 - hue_of(x, y), 90);
	uLongf n = room - 3;
	t[0] = 1;
	t[1] = (unsigned char)c;
	t[2] = (unsigned char)(c >> 8);
	return compress2(t + 3, &n, ix, sizeof(ix), 6) == Z_OK ? n + 3 : 0;
}
// A whole block of 64 x 64, but for the tiles in its first row, which are the sea, and one that is broken
#define SEA_ROW 0
#define BROKEN_X 9
#define BROKEN_Y 9
static void write_many(const char *dir)
{
	char p[400];
	unsigned char head[32] = "TDPK", t[2000];
	static unsigned char ix[64 * 64][8];
	uint32_t off = 32 + sizeof(ix);
	snprintf(p, sizeof(p), "mkdir -p %s/15", dir);
	CHECK(system(p) == 0);
	snprintf(p, sizeof(p), "%s/info.txt", dir);
	FILE *f = fopen(p, "wb");
	fputs("Many\n", f);
	fclose(f);
	snprintf(p, sizeof(p), "%s/15/%u_%u.tdp", dir, TX / 64, TY / 64);
	f = fopen(p, "wb");
	fseek(f, off, SEEK_SET);
	for (unsigned i = 0; i < 64 * 64; i++) {
		size_t n = i / 64 == SEA_ROW ? 0 : pack_tile(i % 64, i / 64, t, sizeof(t));
		if (i == BROKEN_Y * 64 + BROKEN_X)
			n = 5;
		for (int k = 0; k < 4; k++) {
			ix[i][k] = (unsigned char)((n ? off : 0) >> (8 * k));
			ix[i][4 + k] = (unsigned char)(n >> (8 * k));
		}
		fwrite(t, 1, n, f);
		off += (uint32_t)n;
	}
	fseek(f, 0, SEEK_SET);
	head[7] = 0;
	fwrite(head, 1, 32, f);
	fwrite(ix, 1, sizeof(ix), f);
	fclose(f);
}
#define MX (TX / 64 * 64)
#define MY (TY / 64 * 64)
// (of one color, as the print's clean-up has it: print.h, and test_print.c for what that does)
static bool by_night;
static bool right(const uint16_t *px, uint32_t x, uint32_t y)
{
	static uint8_t flat[256 * 256];
	static uint16_t as[256 * 256];
	static uint32_t work[PRINT_WORK / 4];
	const uint16_t one = RGB565(hue_of(x, y), 255 - hue_of(x, y), 90);
	print_clear(flat, &one, 1, as, work, by_night ? PRINT_NIGHT : 0);
	const uint16_t c = as[0];
	return px && px[0] == c && px[256 * 256 - 1] == c && px[256 * 100 + 7] == c;
}

static atomic_bool stop;
static int stepped;
static void *stepper(void *arg)
{
	(void)arg;
	while (!stop)
		if (tiles_step())
			stepped++;
		else
			sched_yield();
	return NULL;
}

static void test_apart(const char *root)
{
	char p[300];
	int how;
	snprintf(p, sizeof(p), "%.200s/maps/topo", root);
	write_many(p);
	CHECK(tiles_open(root) && tiles_zmin() == 15);
	tiles_apart(true);
	// nothing is read as it is asked for: it is said to be coming, and comes by tiles_step, what is nearest first
	tiles_begin();
	CHECK(!tiles_look(TILES_TOPO, 15, MX + 3, MY + 3, 300, &how) && how == TILE_LATER);
	CHECK(!tiles_look(TILES_TOPO, 15, MX + 4, MY + 3, 40, &how) && how == TILE_LATER);
	CHECK(!tiles_look(TILES_TOPO, 15, MX + 5, MY + 3, TILE_NEAR + 10, &how) && how == TILE_LATER);
	CHECK(!tiles_look(TILES_TOPO, 14, MX / 2, MY / 2, 0, &how) && how == TILE_NONE);	// (not a zoom in the pack)
	CHECK(tiles_step() == 2 && right(tiles_peek(TILES_TOPO, 15, MX + 4, MY + 3), 4, 3) && !tiles_peek(TILES_TOPO, 15, MX + 3, MY + 3));
	CHECK(tiles_step() == 2 && right(tiles_peek(TILES_TOPO, 15, MX + 3, MY + 3), 3, 3) && !tiles_peek(TILES_TOPO, 15, MX + 5, MY + 3));
	CHECK(tiles_step() == 1 && right(tiles_peek(TILES_TOPO, 15, MX + 5, MY + 3), 5, 3));		// (not in sight: nobody has to draw again for it)
	CHECK(tiles_step() == 0);
	tiles_begin();
	CHECK(right(tiles_look(TILES_TOPO, 15, MX + 4, MY + 3, 0, &how), 4, 3) && how == TILE_HERE && tiles_step() == 0);
	// what isn't asked for any more isn't read
	tiles_begin();
	CHECK(!tiles_look(TILES_TOPO, 15, MX + 20, MY + 20, 0, &how) && how == TILE_LATER);
	tiles_begin();
	CHECK(tiles_step() == 0 && !tiles_peek(TILES_TOPO, 15, MX + 20, MY + 20));
	// the sea: known once it was looked for, and the card isn't asked again. One that can't be read isn't either, for a while
	CHECK(!tiles_look(TILES_TOPO, 15, MX + 2, MY + SEA_ROW, 0, &how) && how == TILE_LATER && tiles_step() == 2);
	CHECK(!tiles_look(TILES_TOPO, 15, MX + 2, MY + SEA_ROW, 0, &how) && how == TILE_NONE && tiles_step() == 0);
	CHECK(!tiles_look(TILES_TOPO, 15, MX + BROKEN_X, MY + BROKEN_Y, 0, &how) && how == TILE_LATER && tiles_step() == 2);
	CHECK(!tiles_look(TILES_TOPO, 15, MX + BROKEN_X, MY + BROKEN_Y, 0, &how) && how == TILE_LATER && tiles_step() == 0);
	now_ms += 3100;
	CHECK(!tiles_look(TILES_TOPO, 15, MX + BROKEN_X, MY + BROKEN_Y, 0, &how) && how == TILE_LATER && tiles_step() == 2);
	// a picture never loses a tile that it has, however many it asks for: there is room for 24
	tiles_flush();
	tiles_begin();
	const uint16_t *had[40];
	int n = 0;
	for (int i = 0; i < 40; i++) {
		(void)tiles_look(TILES_TOPO, 15, MX + 10 + i % 8, MY + 10 + i / 8, i, &how);
		(void)tiles_step();
		const uint16_t *px = tiles_look(TILES_TOPO, 15, MX + 10 + i % 8, MY + 10 + i / 8, i, &how);
		if (px)
			had[n++] = px;
		for (int k = 0; k < n; k++)
			CHECK(right(had[k], 10 + (unsigned)k % 8, 10 + (unsigned)k / 8));
	}
	CHECK(n == 24);
	// ... and one of the next picture takes the place of one that was used longest ago
	tiles_begin();
	now_ms += 3100;
	CHECK(!tiles_look(TILES_TOPO, 15, MX + 40, MY + 40, 0, &how) && tiles_step() == 2 && right(tiles_peek(TILES_TOPO, 15, MX + 40, MY + 40), 40, 40));
	CHECK(!tiles_peek(TILES_TOPO, 15, MX + 10, MY + 10) && tiles_peek(TILES_TOPO, 15, MX + 11, MY + 10));
	// a map that is rolled all over the place while another thread reads: what it is given is always the tile that it asked for, whole
	pthread_t th;
	stop = false;
	CHECK(pthread_create(&th, NULL, stepper, NULL) == 0);
	unsigned seed = 7;
	int x = 20, y = 20, good = 0, wrong = 0, later = 0;
	for (int k = 0; k < 6000; k++) {
		x += (int)(rand_r(&seed) % 3) - 1;
		y += (int)(rand_r(&seed) % 3) - 1;
		x = x < 1 ? 1 : x > 58 ? 58 : x;
		y = y < 1 ? 1 : y > 60 ? 60 : y;
		if (k % 1500 == 1499)
			CHECK(tiles_open(root));		// (a card put in meanwhile)
		if (k % 700 == 350)
			tiles_night(by_night = !by_night);	// (and the night colors: none of the day's squares is left then)
		tiles_begin();
		for (int j = 0; j < 6; j++) {
			const uint32_t tx = (uint32_t)(x + j % 3), ty = (uint32_t)(y + j / 3);
			const uint16_t *px = tiles_look(TILES_TOPO, 15, MX + tx, MY + ty, j, &how);
			good += px && right(px, tx, ty);
			wrong += px && !right(px, tx, ty);
			later += !px;
		}
		for (int j = 0; j < 4; j++)
			(void)tiles_look(TILES_TOPO, 15, MX + (uint32_t)(x - 1 + j), MY + (uint32_t)(y + 2), TILE_NEAR + j, &how);
		if (k % 4 == 0)
			usleep(300);			// (it moves on when some of it has come)
	}
	stop = true;
	pthread_join(th, NULL);
	printf("tiles, apart: %d here, %d still to come, %d wrong, %d read\n", good, later, wrong, stepped);
	CHECK(wrong == 0 && good > 1000 && stepped > 50);
	tiles_apart(false);
	tiles_night(by_night = false);
	// without a task: as they are asked for, but for what isn't in sight
	tiles_flush();
	tiles_begin();
	CHECK(right(tiles_look(TILES_TOPO, 15, MX + 30, MY + 30, 0, &how), 30, 30) && how == TILE_HERE);
	CHECK(!tiles_look(TILES_TOPO, 15, MX + 31, MY + 30, TILE_NEAR, &how) && how == TILE_LATER && tiles_step() == 0);
	CHECK(!tiles_look(TILES_TOPO, 15, MX + 31, MY + SEA_ROW, 0, &how) && how == TILE_NONE);
}

// By night: the sea of the dark map, or of the photos, which are darker; and a photo is what it was, darker. By day all is as before
static void night(int l)
{
	static uint16_t day[65536];
	bool empty;
	const uint16_t *px = tiles_get_from(l, 15, TX, TY, &empty), sea = l == TILES_WORLD_PALE ? TILES_SEA : TILES_AERIAL_SEA;
	CHECK(px != NULL);
	if (!px)
		return;
	memcpy(day, px, sizeof(day));
	tiles_night(true);
	CHECK(!tiles_peek(l, 15, TX, TY));
	px = tiles_get_from(l, 15, TX, TY, &empty);
	int n = 0;
	for (int i = 0; px && i < 65536; i++)
		n += px[i] == (l != TILES_AERIAL && day[i] == sea ? tiles_sea(l == TILES_WORLD_DEEP) : print_dusk(day[i]));
	CHECK(n == 65536);
	CHECK(tiles_sea(false) == print_night(TILES_SEA) && tiles_sea(true) == print_dusk(TILES_AERIAL_SEA));
	tiles_night(false);
	px = tiles_get_from(l, 15, TX, TY, &empty);
	CHECK(px && !memcmp(day, px, sizeof(day)) && tiles_sea(false) == TILES_SEA && tiles_sea(true) == TILES_AERIAL_SEA);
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
	CHECK(px && red(px[10 * 256 + 10]) && px[10 * 256 + 200] == RGB565(206, 228, 242));
	CHECK(!tiles_get(15, TX + 1, TY, &empty) && empty);		// the sea
	CHECK(!tiles_get(15, TX + 64, TY, &empty) && empty);		// no block there
	CHECK(!tiles_get(14, TX / 2, TY / 2, &empty) && !empty);	// not a zoom in the pack

	// At a kilometer in the scale (zoom 13) the topo map is drawn calmer (print.h), and at no other
	static uint8_t lines[256 * 256];
	static uint16_t as[2][256 * 256];
	static uint32_t room[PRINT_WORK / 4];
	static unsigned char u[7 + 4000];
	const uint16_t c[3] = { RGB565(252, 250, 244), RGB565(196, 150, 100), RGB565(40, 40, 40) };
	for (int i = 0; i < 256 * 256; i++)
		lines[i] = i % 256 % 16 ? 0 : i % 256 % 64 ? 1 : 2;
	u[0] = 3;
	for (int i = 0; i < 3; i++) {
		u[1 + 2 * i] = (unsigned char)c[i];
		u[2 + 2 * i] = (unsigned char)(c[i] >> 8);
	}
	uLongf un = sizeof(u) - 7;
	CHECK(compress2(u + 7, &un, lines, 256 * 256, 9) == Z_OK);
	write_block(p, 0, u, 7 + un);
	char cmd[1100];
	snprintf(cmd, sizeof(cmd), "cp -r %s/15 %s/13 && cp -r %s/15 %s/14", p, p, p, p);
	CHECK(system(cmd) == 0 && tiles_open(root) && tiles_zmin() == 13);
	print_clear(lines, c, 3, as[0], room, 0);
	print_clear(lines, c, 3, as[1], room, PRINT_CALM);
	CHECK(memcmp(as[0], as[1], sizeof(as[0])) != 0);
	for (uint8_t z = 13; z <= 15; z++) {
		px = tiles_get(z, TX, TY, &empty);
		CHECK(px && !memcmp(px, as[z == 13], sizeof(as[0])));
	}
	snprintf(cmd, sizeof(cmd), "rm -rf %s/13 %s/14", p, p);
	CHECK(system(cmd) == 0);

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
	CHECK(px && !empty && red(px[10 * 256 + 10]));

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
	CHECK(tp && tp != px && red(tp[10 * 256 + 10]));
	px = tiles_get(15, TX, TY, &empty);
	CHECK(px && near(px[64 * 256 + 64], 200, 40, 40) && px[64 * 256 + 64] != tp[10 * 256 + 10]);

	// A zoom the builder is still making is in a folder named <zoom>.part: not looked in, so the pack's closest
	// zoom stays the last whole one (tools/mappack/build_mappack.py, publish)
	snprintf(p, sizeof(p), "%s/maps/aerial/16.part", root);
	mkdir(p, 0755);
	CHECK(tiles_open(root));
	CHECK(tiles_layer_zmin(TILES_AERIAL) == 15 && tiles_layer_zmax(TILES_AERIAL) == 15);
	snprintf(p, sizeof(p), "%s/maps/aerial", root);

	night(TILES_AERIAL);

	// A broken photo: no tile, and no crash
	unsigned char bad[64];
	memcpy(bad, quad_jpeg, sizeof(bad));
	write_block(p, 1, bad, sizeof(bad));
	CHECK(tiles_open(root));
	CHECK(tiles_use(TILES_AERIAL));
	CHECK(!tiles_get(15, TX, TY, &empty) && !empty);

	// The world under them: the same pack twice, with the sea of the topo maps and with that of the photos. By itself it is no map to pick
	snprintf(p, sizeof(p), "%s/maps/world", root);
	write_block(p, 1, world_jpeg, sizeof(world_jpeg));
	CHECK(tiles_open(root) && tiles_has(TILES_WORLD_PALE) && tiles_has(TILES_WORLD_DEEP) && !tiles_use(TILES_LAYERS));
	for (int l = TILES_WORLD_PALE; l <= TILES_WORLD_DEEP; l++) {
		const uint16_t sea = l == TILES_WORLD_PALE ? TILES_SEA : TILES_AERIAL_SEA;
		px = tiles_get_from(l, 15, TX, TY, &empty);
		CHECK(px && !empty);
		int n = 0;
		for (int i = 0; px && i < 65536; i++)
			n += (px[i] == sea) == (i % 256 < 124);
		CHECK(n > 65536 - 256 * 9);		// (the coast itself is neither)
		CHECK(px && near(px[100 * 256 + 200], 70, 100, 50));
		CHECK(!tiles_get_from(l, 15, TX + 1, TY, &empty) && empty);
	}
	CHECK(TILES_SEA == RGB565(206, 228, 242) && TILES_AERIAL_SEA == RGB565(36, 60, 84));
	night(TILES_WORLD_PALE);
	night(TILES_WORLD_DEEP);
	snprintf(p, sizeof(p), "mkdir -p %s-a && mv %s/maps/aerial %s/maps/topo %s-a", root, root, root, root);	// (out of the card's sight)
	CHECK(system(p) == 0 && !tiles_open(root) && !tiles_any() && tiles_has(TILES_WORLD_PALE) && !tiles_ready());
	snprintf(p, sizeof(p), "mv %s-a/aerial %s-a/topo %s/maps && rm -rf %s/maps/world %s-a", root, root, root, root, root);
	CHECK(system(p) == 0 && tiles_open(root) && !tiles_has(TILES_WORLD_PALE) && strcmp(tiles_layer_info(TILES_WORLD_PALE), "no maps/world folder") == 0);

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
		CHECK(px && !empty && red(px[10 * 256 + 10]));
	}
	snprintf(p, sizeof(p), "mkdir -p %s/maps/topo", root);
	CHECK(system(p) == 0);
	snprintf(p, sizeof(p), "%s/maps/topo", root);
	write_block(p, 0, t, 3);			// (cut short, to tell it by)
	CHECK(tiles_open(root) && !tiles_get(15, TX, TY, &empty) && !empty);

	// Read in the background
	test_apart(root);

	// A card that answers and can't be used: what it is
	test_kinds();

	snprintf(p, sizeof(p), "rm -rf %s", root);
	CHECK(system(p) == 0);
	printf("tiles: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
