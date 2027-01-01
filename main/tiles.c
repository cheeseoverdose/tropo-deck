// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
//
// The map tiles on the microSD card (docs/maps.md, written by tools/mappack/build_mappack.py), three packs:
//   /maps/topo/<z>/<cx>_<cy>.tdp     LINZ Topo50 and Topo250
//   /maps/aerial/<z>/<cx>_<cy>.tdp   LINZ's aerial photos
//   /maps/sea/<z>/<cx>_<cy>.tdp      the sea floor: topo tiles with the depths drawn on their sea, only where
//                                    there are depths (the map screen shows the topo pack everywhere else, bare as
//                                    the land in these is: see below); its names are beside them (names.c)
// one file per block of 64 x 64 Web Mercator tiles (cx = x / 64, cy = y / 64). A file: "TDPK", version, zoom, the
// tiles' format, the block, then 4096 index entries (offset, length; length 0: no tile, the sea), then the tiles.
// Format 0 (topo, sea): its palette (count, then RGB565 little endian) and the zlib-packed 256 x 256 palette indices.
// Format 1 (aerial): a baseline JPEG, 256 x 256 (components/tjpgd). Decoded tiles stay in PSRAM, the most recently
// used kept, whichever pack they came from.
//   /maps/sea/colours.txt            the other colours the sea floor can be shown in (tools/mappack/sea.py writes it): the
//                                    tiles are in the map's own, and this says what each of those becomes
#include "tiles.h"
#include "names.h"
#include "hw.h"
#include "tjpgd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <errno.h>

#ifdef ESP_PLATFORM
#include "miniz.h"
#include "esp_heap_caps.h"
#define BIGALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#define FASTALLOC(n) heap_caps_malloc((n), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#else
#include <zlib.h>
#define BIGALLOC(n) malloc(n)
#define FASTALLOC(n) malloc(n)
#endif

#if KD_TDP4
#define CACHE 1		// not used there: p4/tcache.c keeps the tiles, a lot more of them
#define FILES 10	// a screen there can lie on four blocks, and take three packs for each square of it
#else
#define CACHE 24
#define FILES 4
#endif
#define BLOCK 64
#define JWORK (16 * 1024)	// TJpgDec's pool: its tables, the stream buffer and an MCU, with room to spare
enum { FMT_PALETTE, FMT_JPEG };

typedef struct {
	uint8_t layer, z;
	uint32_t x, y;
	uint32_t used;
	bool valid, empty;
	uint16_t *px;
} ctile_t;

typedef struct {
	FILE *f;
	uint8_t layer, z, fmt;
	uint32_t cx, cy;
	uint32_t used;
	bool missing;		// looked for and not there
} cfile_t;

typedef struct {
	const char *dir;	// under maps/
	const char *none;	// the info line with no pack on the card
	char root[48];
	uint8_t zmin, zmax;
	bool ready;
	char info[96];
} layer_t;

#define PACK_WORLD TILES_LAYERS	// after those that are picked from
#define PACKS (TILES_LAYERS + 1)
static layer_t L[PACKS] = {
	[TILES_TOPO] = { .dir = "topo", .none = "No map pack on the card" },
	[TILES_AERIAL] = { .dir = "aerial", .none = "None on the card" },
	[TILES_SEA] = { .dir = "sea", .none = "None on the card" },
	[PACK_WORLD] = { .dir = "world", .none = "None on the card" },
};
static int cur = TILES_TOPO;
static ctile_t cache[CACHE];
static cfile_t files[FILES];
static uint32_t clock_;
static uint8_t *zbuf, *idx, *jwork;

bool tiles_ready(void) { return L[cur].ready; }
uint8_t tiles_zmin(void) { return L[cur].zmin; }
uint8_t tiles_zmax(void) { return L[cur].zmax; }
const char *tiles_info(void) { return L[cur].info; }
static int pack_of(int layer) { return layer == TILES_BARE ? TILES_TOPO : layer >= TILES_WORLD ? PACK_WORLD : layer; }
bool tiles_has(int layer) { return layer >= 0 && layer <= TILES_WORLD_DEEP && L[pack_of(layer)].ready; }
bool tiles_any(void)
{
	for (int i = 0; i < TILES_LAYERS; i++)
		if (L[i].ready)
			return true;
	return false;
}
uint8_t tiles_layer_zmin(int layer) { return L[pack_of(layer)].zmin; }
uint8_t tiles_layer_zmax(int layer) { return L[pack_of(layer)].zmax; }
const char *tiles_layer_info(int layer) { return L[pack_of(layer)].info; }
int tiles_layer(void) { return cur; }

static bool dark_on;	// the sea floor's other colours are on

bool tiles_use(int layer)
{
	if (!tiles_has(layer) || layer >= TILES_LAYERS)
		return false;
	cur = layer;
	return true;
}

// ---- The sea floor's other colours ---------------------------------------------------------------------------------
#define DARK_MAX 512
typedef struct {
	uint16_t from, to;
} swap_t;
static swap_t swaps[DARK_MAX];	// a colour of the sea floor's own, as its tiles have it, and what it becomes; in order
static int nswaps;
static uint8_t dk_sea[2][3], dk_land[2][3];	// the topo map's sea and what it becomes; what its paper becomes, and its ink
static uint16_t dk_names[6];
static char dk_name[24];
static bool dark_there;

bool tiles_dark_has(void) { return dark_there && L[TILES_SEA].ready; }
bool tiles_dark(void) { return dark_on && tiles_dark_has(); }
const char *tiles_dark_name(void) { return dk_name; }
const uint16_t *tiles_dark_names(void) { return tiles_dark() ? dk_names : NULL; }

bool tiles_set_dark(bool on)
{
	if (on && !tiles_dark_has())
		return false;
	for (int i = 0; i < CACHE && on != dark_on; i++)
		if (cache[i].layer == TILES_SEA || cache[i].layer == TILES_BARE || cache[i].layer == TILES_WORLD)
			cache[i].valid = false;
	dark_on = on;
	return true;
}

static bool hex(const char *s, int digits, uint32_t *v)
{
	char *end;
	*v = strtoul(s, &end, 16);
	return end == s + digits && (*end == 0 || *end == '\t' || *end == '\r');
}

static bool rgb(const char *s, uint8_t c[3])
{
	uint32_t v;
	if (!s || !hex(s, 6, &v))
		return false;
	c[0] = (uint8_t)(v >> 16);
	c[1] = (uint8_t)(v >> 8);
	c[2] = (uint8_t)v;
	return true;
}

static uint16_t to565(const uint8_t c[3]) { return (uint16_t)((c[0] & 0xF8) << 8 | (c[1] & 0xFC) << 3 | c[2] >> 3); }

static int by_from(const void *a, const void *b) { return (int)((const swap_t *)a)->from - (int)((const swap_t *)b)->from; }

// colours.txt: "# colours 1", what they're called, then a line for each thing, between tabs (sea.py, write_colours())
static void dark_open(const char *root)
{
	dark_there = false;
	nswaps = 0;
	char p[64], line[96];
	snprintf(p, sizeof(p), "%s/colours.txt", root);
	FILE *f = fopen(p, "r");
	if (!f)
		return;
	unsigned got = 0;
	if (fgets(line, sizeof(line), f) && strncmp(line, "# colours 1", 11) == 0 && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		line[sizeof(dk_name) - 1] = 0;
		memcpy(dk_name, line, strlen(line) + 1);
		while (fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n")] = 0;
			char *a = strchr(line, '\t'), *b = a ? strchr(a + 1, '\t') : NULL;
			if (!a)
				continue;
			*a++ = 0;
			if (b)
				*b++ = 0;
			uint8_t c[3];
			uint32_t x, y;
			if (!strcmp(line, "c") && b && hex(a, 4, &x) && hex(b, 4, &y) && nswaps < DARK_MAX) {
				swaps[nswaps++] = (swap_t){ (uint16_t)x, (uint16_t)y };
			} else if (!strcmp(line, "sea") && rgb(a, dk_sea[0]) && rgb(b, dk_sea[1])) {
				got |= 1;
			} else if (!strcmp(line, "land") && rgb(a, dk_land[0]) && rgb(b, dk_land[1])) {
				got |= 2;
			} else if (!strcmp(line, "name") && rgb(a, c)) {
				dk_names[DARK_INK] = to565(c);
				if (rgb(b, c)) {
					dk_names[DARK_HALO] = to565(c);
					got |= 4;
				}
			} else if (!strcmp(line, "water") && rgb(a, c)) {
				dk_names[DARK_WATER] = to565(c);
				got |= 8;
			} else if (!strcmp(line, "closed") && rgb(a, c)) {
				dk_names[DARK_CLOSED] = to565(c);
				got |= 16;
			}
		}
	}
	fclose(f);
	qsort(swaps, (size_t)nswaps, sizeof(swaps[0]), by_from);
	dark_there = got == 31 && nswaps > 0 && dk_name[0];
	dk_names[DARK_SEA] = to565(dk_sea[1]);
	dk_names[DARK_PAPER] = to565(dk_land[0]);
}

// Is it one of the sea floor's own colours? Only its tiles have those in them: the builder keeps the topo map's pixels
// off them. (A tile of the topo pack may have a stream of the very colour of 30 m of water, and that is still a stream)
static const swap_t *own_colour(uint16_t c)
{
	int lo = 0, hi = nswaps - 1;
	while (lo < hi) {
		int mid = (lo + hi) / 2;
		if (swaps[mid].from < c)
			lo = mid + 1;
		else
			hi = mid;
	}
	return dark_there && swaps[lo].from == c ? &swaps[lo] : NULL;
}

// One of the topo map's in the other colours: its sea as theirs, and the rest by how dark it is, from its paper to its
// ink (the Pi's map_packs.py does the same)
static uint16_t in_the_dark(uint16_t c)
{
	int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
	uint8_t v[3] = { (uint8_t)(r << 3 | r >> 2), (uint8_t)(g << 2 | g >> 4), (uint8_t)(b << 3 | b >> 2) }, out[3];
	if (abs(v[0] - dk_sea[0][0]) <= 14 && abs(v[1] - dk_sea[0][1]) <= 14 && abs(v[2] - dk_sea[0][2]) <= 14)
		return to565(dk_sea[1]);
	int dark = 255 - ((77 * v[0] + 150 * v[1] + 29 * v[2]) >> 8);
	for (int k = 0; k < 3; k++)
		out[k] = (uint8_t)(dk_land[0][k] + (dk_land[1][k] - dk_land[0][k]) * dark / 255);
	return to565(out);
}

static void open_layer(layer_t *l, const char *sd_root)
{
	snprintf(l->root, sizeof(l->root), "%s/maps/%s", sd_root, l->dir);
	l->zmin = 255;
	l->zmax = 0;
	for (int z = 0; z <= 18; z++) {
		char p[64];
		snprintf(p, sizeof(p), "%s/%d", l->root, z);
		DIR *d = opendir(p);
		if (!d)
			continue;
		closedir(d);
		if (z < l->zmin)
			l->zmin = (uint8_t)z;
		if (z > l->zmax)
			l->zmax = (uint8_t)z;
	}
	l->ready = l->zmin <= l->zmax;
	if (l->ready)
		snprintf(l->info, sizeof(l->info), "Zoom %u to %u", l->zmin, l->zmax);
	else
		snprintf(l->info, sizeof(l->info), "%s", l->none);
	char p[64];
	snprintf(p, sizeof(p), "%s/info.txt", l->root);
	FILE *f = l->ready ? fopen(p, "r") : NULL;
	if (f) {
		if (fgets(l->info, sizeof(l->info), f)) {
			char *nl = strchr(l->info, '\n');
			if (nl)
				*nl = 0;
		}
		fclose(f);
	}
}

bool tiles_open(const char *sd_root)
{
	for (int i = 0; i < PACKS; i++)
		open_layer(&L[i], sd_root);
	names_open(sd_root);
	dark_open(L[TILES_SEA].root);
	if (!tiles_dark_has())
		dark_on = false;
	if (!zbuf)
		zbuf = BIGALLOC(256 * 256);
	if (!idx)
		idx = malloc(256 * 1024);
	if (!jwork)
		jwork = FASTALLOC(JWORK);
	for (int i = 0; i < CACHE && !KD_TDP4; i++)
		if (!cache[i].px)
			cache[i].px = BIGALLOC(256 * 256 * 2);
	tiles_flush();
	if (!L[cur].ready) {	// the first pack there is: the topo maps if they are
		cur = TILES_TOPO;
		for (int i = TILES_LAYERS - 1; i >= 0; i--)
			if (L[i].ready)
				cur = i;
	}
	return tiles_any();
}

// A read that failed because the card did (pulled out, a wrong answer, busy), and not because nothing is there or the
// pack is wrong: what was being read is tried again later, not taken for sea. On the T-Display P4, whose card can come
// and go (p4/sdcard.h) and whose tiles are asked for again in a while (p4/tcache.c); the T-Deck asks at every picture,
// and there a block that didn't open stays sea, as it always has
static bool trouble;
bool tiles_trouble(void) { return trouble; }

static bool card_failed(FILE *f)
{
	if (!KD_TDP4)
		return false;
	return (f && ferror(f)) || errno == EIO || errno == EBADF || errno == ENODEV || errno == ETIMEDOUT ||
	       errno == ENFILE || errno == ENOMEM;
}

static void file_drop(FILE *f)		// one the card failed under: opened afresh the next time
{
	for (int i = 0; i < FILES; i++) {
		if (files[i].f == f) {
			fclose(f);
			files[i].f = NULL;
			files[i].missing = false;
			files[i].used = 0;
		}
	}
}

static FILE *file_for(uint8_t layer, uint8_t z, uint32_t cx, uint32_t cy, uint8_t *fmt)
{
	int lru = 0;
	for (int i = 0; i < FILES; i++) {
		cfile_t *c = &files[i];
		if ((c->f || c->missing) && c->layer == layer && c->z == z && c->cx == cx && c->cy == cy) {
			c->used = ++clock_;
			*fmt = c->fmt;
			return c->f;
		}
		if (files[i].used < files[lru].used)
			lru = i;
	}
	cfile_t *c = &files[lru];
	if (c->f)
		fclose(c->f);
	char p[80];
	snprintf(p, sizeof(p), "%s/%u/%lu_%lu.tdp", L[layer].root, z, (unsigned long)cx, (unsigned long)cy);
	errno = 0;
	c->f = fopen(p, "rb");
	c->missing = c->f == NULL && (errno == ENOENT || !card_failed(NULL));	// no such block: remembered
	if (!c->f && !c->missing)
		trouble = true;				// ... and the card not answering isn't
	c->layer = layer;
	c->z = z;
	c->cx = cx;
	c->cy = cy;
	c->fmt = FMT_PALETTE;
	c->used = ++clock_;
	if (c->f) {
		uint8_t hdr[8];
		errno = 0;
		if (fread(hdr, 1, 8, c->f) != 8 || memcmp(hdr, "TDPK", 4) != 0 || hdr[7] > FMT_JPEG) {
			if (card_failed(c->f))
				trouble = true;
			fclose(c->f);
			c->f = NULL;
			c->missing = !trouble;
		} else {
			c->fmt = hdr[7];
		}
	}
	*fmt = c->fmt;
	return c->f;
}

static bool inflate_to(const uint8_t *src, size_t n, uint8_t *dst, size_t dn)
{
#ifdef ESP_PLATFORM
	size_t got = tinfl_decompress_mem_to_mem(dst, dn, src, n, TINFL_FLAG_PARSE_ZLIB_HEADER);
	return got == dn;
#else
	uLongf out = dn;
	return uncompress(dst, &out, src, n) == Z_OK && out == dn;
#endif
}

// A JPEG tile from memory into a 256 x 256 RGB565 tile
typedef struct {
	const uint8_t *p;
	size_t n, at;
	uint16_t *px;
} jsrc_t;

static size_t jpeg_in(JDEC *jd, uint8_t *buf, size_t n)
{
	jsrc_t *s = jd->device;
	if (n > s->n - s->at)
		n = s->n - s->at;
	if (buf)
		memcpy(buf, s->p + s->at, n);
	s->at += n;
	return n;
}

static int jpeg_out(JDEC *jd, void *bitmap, JRECT *r)
{
	jsrc_t *s = jd->device;
	if (r->right >= 256 || r->bottom >= 256)
		return 0;
	const uint16_t *src = bitmap;
	unsigned w = (unsigned)(r->right - r->left + 1);
	for (unsigned y = r->top; y <= r->bottom; y++, src += w)
		memcpy(&s->px[y * 256 + r->left], src, w * sizeof(uint16_t));
	return 1;
}

static bool jpeg_to(const uint8_t *src, size_t n, uint16_t *px)
{
	if (!jwork)
		return false;
	JDEC jd;
	jsrc_t s = { src, n, 0, px };
	if (jd_prepare(&jd, jpeg_in, jwork, JWORK, &s) != JDR_OK || jd.width != 256 || jd.height != 256)
		return false;
	return jd_decomp(&jd, jpeg_out, 0) == JDR_OK;
}

// ---- The bare map ---------------------------------------------------------------------------------------------------
// What the sea floor lies in: the land of its own tiles, which is the topo map's (tools/mappack/sea.py), and the topo
// maps round them, both without the topo. The sea floor's own colors are known (colours.txt), and stay. The rest is
// LINZ's, printed in a few inks (github.com/linz/topographic-qgis), and that tells what is what: orange is the contour
// lines and the roads' filling, green what grows, gray the shading and the towns. They go, and the land is one color.
// Black stays (names, the roads' edges, tracks, buildings), so do blue (the coast, rivers, lakes) and the highways' red.
// The soft edge of a black line is as gray as the shading is: it stays where there is black beside it. Where a tile has
// little black its colors may have none: a road's edge is a dark brown then, darker than a contour line is in the
// deepest shade (on LINZ's own maps none is under 165), and it stays as a gray line.
// A sea floor from before colours.txt has no list of its own colors. They are blue, navy and red, which stay, but for
// what dries at low water: that has the color of the bush, and goes with it
#define DRIES (230 >> 3 << 11 | 232 >> 2 << 5 | 196 >> 3)	// sea.py's first tint

// The land, as dark as a color this bright (0 to 255) is under `from`: at 40 it is ink
static uint16_t land(int bright, int from)
{
	static const uint8_t pale[2][3] = { { 238, 236, 226 }, { 0, 0, 0 } };
	const uint8_t (*of)[3] = tiles_dark() ? dk_land : pale;
	int k = bright >= from ? 32 : bright <= 40 ? 0 : (bright - 40) * 32 / (from - 40);
	uint8_t c[3];
	for (int i = 0; i < 3; i++)
		c[i] = (uint8_t)(of[1][i] + (of[0][i] - of[1][i]) * k / 32);
	return to565(c);
}

// Has the pixel p points at one of these beside it?
static bool beside(const bool *these, const uint8_t *p, int x, int y)
{
	return (x > 0 && these[p[-1]]) || (x < 255 && these[p[1]]) || (y > 0 && these[p[-256]]) || (y < 255 && these[p[256]]);
}

// t: a tile's 256 x 256 numbers in its list of colors, pal. sea: it's one of the sea floor's
static void bare(const uint8_t *t, const uint16_t *pal, bool sea, uint16_t *px)
{
	static uint16_t to[256], by_ink[256];	// what a color becomes, and what it does with black beside it
	static bool goes[256], ink[256], flat[256];	// it is the topo; it is black; it dries at low water
	const swap_t *dries = sea ? own_colour(DRIES) : NULL;
	const uint16_t paper = land(255, 255), shore = !dries ? 0 : tiles_dark() ? dries->to : dries->from;
	for (int i = 0; i < 256; i++) {
		const swap_t *own = sea ? own_colour(pal[i]) : NULL;
		int r = pal[i] >> 11, g = pal[i] >> 5 & 63, b = pal[i] & 31;
		r = r << 3 | r >> 2;
		g = g << 2 | g >> 4;
		b = b << 3 | b >> 2;
		int bright = r > g ? (r > b ? r : b) : (g > b ? g : b);
		bool blue = b >= r + 12 && b >= g - 30, red = r - b >= 110 && 2 * (g - b) < r - b;
		goes[i] = !own && !blue && !red;
		ink[i] = goes[i] && bright <= 80;
		flat[i] = own && own == dries;
		to[i] = goes[i] ? land(bright, r - b >= 50 ? 165 : 140) :
			!tiles_dark() ? pal[i] : own ? own->to : in_the_dark(pal[i]);
		by_ink[i] = land(bright, 200);
	}
	for (int y = 0; y < 256; y++)
		for (int x = 0; x < 256; x++, t++) {
			uint16_t c = to[*t];
			if (goes[*t]) {
				if (ink[*t] || beside(ink, t, x, y))
					c = by_ink[*t];
				if (dries && c == paper && beside(flat, t, x, y))
					c = shore;	// no land meets what dries, the coast is between: it's the soft edge of a line
			}
			*px++ = c;
		}
}

// The world's sea is one colour in its pack (16, 48, 74), lighter or darker beside a coast as a JPEG makes it: here it gets that of
// the map it lies under. Nothing else there is as dark and bluer than it is green
static void sea_to(uint16_t *px, uint16_t sea)
{
	for (int i = 0; i < 256 * 256; i++) {
		const unsigned r = px[i] >> 11, g = px[i] >> 5 & 63u, b = px[i] & 31u;
		if (r <= 6 && g <= 19 && 2 * b >= g)
			px[i] = sea;
	}
}

static bool decode(uint8_t layer, uint8_t z, uint32_t x, uint32_t y, uint16_t *px, bool *empty)
{
	*empty = false;
	trouble = false;
	uint8_t fmt;
	FILE *f = file_for((uint8_t)pack_of(layer), z, x / BLOCK, y / BLOCK, &fmt);
	if (!f) {
		*empty = !trouble;
		return false;
	}
	uint32_t e = (y % BLOCK) * BLOCK + (x % BLOCK);
	uint8_t ent[8];
	errno = 0;
	if (fseek(f, 32 + (long)e * 8, SEEK_SET) != 0 || fread(ent, 1, 8, f) != 8) {
		if (card_failed(f)) {
			trouble = true;
			file_drop(f);
		}
		return false;
	}
	uint32_t off = (uint32_t)ent[0] | (uint32_t)ent[1] << 8 | (uint32_t)ent[2] << 16 | (uint32_t)ent[3] << 24;
	uint32_t len = (uint32_t)ent[4] | (uint32_t)ent[5] << 8 | (uint32_t)ent[6] << 16 | (uint32_t)ent[7] << 24;
	if (len == 0) {
		*empty = true;
		return false;
	}
	if (len > 256 * 1024)
		return false;
	if (fseek(f, (long)off, SEEK_SET) != 0 || fread(idx, 1, len, f) != len) {
		if (card_failed(f)) {
			trouble = true;
			file_drop(f);
		}
		return false;
	}
	if (fmt == FMT_JPEG) {
		if (!jpeg_to(idx, len, px))
			return false;
		if (layer >= TILES_WORLD)
			sea_to(px, layer == TILES_WORLD_DEEP ? TILES_AERIAL_SEA : tiles_dark() ? dk_names[DARK_SEA] : TILES_PALE_SEA);
		return true;
	}
	unsigned ncol = idx[0] ? idx[0] : 256;
	size_t hdr = 1 + 2 * ncol;
	if (len <= hdr)
		return false;	// a tile cut short: its colors are not all there, or no picture follows them
	uint16_t pal[256];
	for (unsigned i = 0; i < 256; i++) {	// (a color that isn't in the list: the first)
		const uint8_t *p = idx + 1 + 2 * (i < ncol ? i : 0);
		pal[i] = (uint16_t)(p[0] | p[1] << 8);
	}
	if (!inflate_to(idx + hdr, len - hdr, zbuf, 256 * 256))
		return false;
	if (layer == TILES_SEA || layer == TILES_BARE) {
		bare(zbuf, pal, layer == TILES_SEA, px);
		return true;
	}
	for (int i = 0; i < 256 * 256; i++)
		px[i] = pal[zbuf[i]];
	return true;
}

bool tiles_read(int layer, uint8_t z, uint32_t x, uint32_t y, uint16_t *px, bool *empty)
{
	*empty = false;
	if (!tiles_has(layer) || z < tiles_layer_zmin(layer) || z > tiles_layer_zmax(layer))
		return false;
	return decode((uint8_t)layer, z, x, y, px, empty);
}

#define PLAIN 96	// bytes: only a tile of a single color, 87, is as short

void tiles_walk(int layer, uint8_t z, bool (*each)(uint32_t x, uint32_t y, void *ctx), void *ctx)
{
	if (!tiles_has(layer) || !idx)
		return;
	char p[64];
	layer = pack_of(layer);
	snprintf(p, sizeof(p), "%s/%u", L[layer].root, z);
	DIR *d = opendir(p);
	struct dirent *e;
	bool more = d != NULL;
	while (more && (e = readdir(d)) != NULL) {
		unsigned long cx, cy;
		char ext[5];
		uint8_t fmt;
		if (sscanf(e->d_name, "%lu_%lu.%4s", &cx, &cy, ext) != 3 || strcasecmp(ext, "tdp") != 0)
			continue;
		FILE *f = file_for((uint8_t)layer, z, (uint32_t)cx, (uint32_t)cy, &fmt);
		if (!f || fseek(f, 32, SEEK_SET) != 0 || fread(idx, 8, BLOCK * BLOCK, f) != BLOCK * BLOCK)
			continue;
		for (uint32_t i = 0; i < BLOCK * BLOCK && more; i++) {
			const uint8_t *n = idx + i * 8 + 4;
			uint32_t len = (uint32_t)n[0] | (uint32_t)n[1] << 8 | (uint32_t)n[2] << 16 | (uint32_t)n[3] << 24;
			if (len > PLAIN)
				more = each((uint32_t)cx * BLOCK + i % BLOCK, (uint32_t)cy * BLOCK + i / BLOCK, ctx);
		}
	}
	if (d)
		closedir(d);
}

const uint16_t *tiles_get(uint8_t z, uint32_t x, uint32_t y, bool *empty)
{
	return tiles_get_from(cur, z, x, y, empty);
}

const uint16_t *tiles_get_from(int layer, uint8_t z, uint32_t x, uint32_t y, bool *empty)
{
	*empty = false;
	if (!tiles_has(layer) || z < tiles_layer_zmin(layer) || z > tiles_layer_zmax(layer))
		return NULL;
	int lru = 0;
	for (int i = 0; i < CACHE; i++) {
		ctile_t *c = &cache[i];
		if (c->valid && c->layer == layer && c->z == z && c->x == x && c->y == y) {
			c->used = ++clock_;
			*empty = c->empty;
			return c->empty ? NULL : c->px;
		}
		if (cache[i].used < cache[lru].used)
			lru = i;
	}
	ctile_t *c = &cache[lru];
	if (!c->px)
		return NULL;
	bool emp = false;
	bool ok = decode((uint8_t)layer, z, x, y, c->px, &emp);
	c->valid = ok || emp;	// remember the sea too, so it isn't looked up every frame
	c->empty = !ok;
	c->layer = (uint8_t)layer;
	c->z = z;
	c->x = x;
	c->y = y;
	c->used = ++clock_;
	*empty = emp;
	return ok ? c->px : NULL;
}

void tiles_flush(void)
{
	for (int i = 0; i < CACHE; i++)
		cache[i].valid = false;
	for (int i = 0; i < FILES; i++) {
		if (files[i].f)
			fclose(files[i].f);
		files[i].f = NULL;
		files[i].missing = false;
		files[i].used = 0;
	}
}
