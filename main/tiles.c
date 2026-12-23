// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
//
// The map tiles on the microSD card (docs/maps.md, written by tools/mappack/build_mappack.py), three packs:
//   /maps/topo/<z>/<cx>_<cy>.tdp     LINZ Topo50 and Topo250
//   /maps/aerial/<z>/<cx>_<cy>.tdp   LINZ's aerial photos
//   /maps/sea/<z>/<cx>_<cy>.tdp      the sea floor: topo tiles with the depths drawn on their sea, only where
//                                    there are depths (the map screen shows the topo pack everywhere else); its
//                                    names are beside them (names.c)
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
#include <dirent.h>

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
#else
#define CACHE 24
#endif
#define FILES 4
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

static layer_t L[TILES_LAYERS] = {
	[TILES_TOPO] = { .dir = "topo", .none = "No map pack on the card" },
	[TILES_AERIAL] = { .dir = "aerial", .none = "None on the card" },
	[TILES_SEA] = { .dir = "sea", .none = "None on the card" },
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
bool tiles_has(int layer) { return layer >= 0 && layer < TILES_LAYERS && L[layer].ready; }
bool tiles_any(void)
{
	for (int i = 0; i < TILES_LAYERS; i++)
		if (L[i].ready)
			return true;
	return false;
}
uint8_t tiles_layer_zmin(int layer) { return L[layer].zmin; }
uint8_t tiles_layer_zmax(int layer) { return L[layer].zmax; }
const char *tiles_layer_info(int layer) { return L[layer].info; }
int tiles_layer(void) { return cur; }

static bool dark_on;	// the sea floor's other colours are on

bool tiles_use(int layer)
{
	if (!tiles_has(layer))
		return false;
	if (cur != layer && dark_on)
		tiles_flush();	// the topo map's tiles are in the sea floor's colours only under it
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
const uint16_t *tiles_dark_names(void) { return tiles_dark() && cur == TILES_SEA ? dk_names : NULL; }

bool tiles_set_dark(bool on)
{
	if (on && !tiles_dark_has())
		return false;
	if (on != dark_on)
		tiles_flush();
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

// A tile's colours in the others: one of the sea floor's own as the list has it; the topo map's sea as its sea; and the
// rest of the topo map by how dark it is, from its paper to its ink (the Pi's map_packs.py does the same). own: it is one
// of the sea floor's tiles. Only those have its colours in them, and the builder keeps the topo map's pixels off them; a
// tile of the topo pack, shown under it, may have a stream of the very colour of 30 m of water, and that is still a stream
static void recolour(uint16_t *pal, unsigned n, bool own)
{
	for (unsigned i = 0; i < n; i++) {
		uint16_t c = pal[i];
		int lo = 0, hi = nswaps - 1;
		while (own && lo < hi) {
			int mid = (lo + hi) / 2;
			if (swaps[mid].from < c)
				lo = mid + 1;
			else
				hi = mid;
		}
		if (own && nswaps && swaps[lo].from == c) {
			pal[i] = swaps[lo].to;
			continue;
		}
		int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
		uint8_t v[3] = { (uint8_t)(r << 3 | r >> 2), (uint8_t)(g << 2 | g >> 4), (uint8_t)(b << 3 | b >> 2) }, out[3];
		if (abs(v[0] - dk_sea[0][0]) <= 14 && abs(v[1] - dk_sea[0][1]) <= 14 && abs(v[2] - dk_sea[0][2]) <= 14) {
			pal[i] = to565(dk_sea[1]);
			continue;
		}
		int dark = 255 - ((77 * v[0] + 150 * v[1] + 29 * v[2]) >> 8);
		for (int k = 0; k < 3; k++)
			out[k] = (uint8_t)(dk_land[0][k] + (dk_land[1][k] - dk_land[0][k]) * dark / 255);
		pal[i] = to565(out);
	}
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
	for (int i = 0; i < TILES_LAYERS; i++)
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
	c->f = fopen(p, "rb");
	c->missing = c->f == NULL;
	c->layer = layer;
	c->z = z;
	c->cx = cx;
	c->cy = cy;
	c->fmt = FMT_PALETTE;
	c->used = ++clock_;
	if (c->f) {
		uint8_t hdr[8];
		if (fread(hdr, 1, 8, c->f) != 8 || memcmp(hdr, "TDPK", 4) != 0 || hdr[7] > FMT_JPEG) {
			fclose(c->f);
			c->f = NULL;
			c->missing = true;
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

static bool decode(uint8_t layer, uint8_t z, uint32_t x, uint32_t y, uint16_t *px, bool *empty)
{
	*empty = false;
	uint8_t fmt;
	FILE *f = file_for(layer, z, x / BLOCK, y / BLOCK, &fmt);
	if (!f) {
		*empty = true;
		return false;
	}
	uint32_t e = (y % BLOCK) * BLOCK + (x % BLOCK);
	uint8_t ent[8];
	if (fseek(f, 32 + (long)e * 8, SEEK_SET) != 0 || fread(ent, 1, 8, f) != 8)
		return false;
	uint32_t off = (uint32_t)ent[0] | (uint32_t)ent[1] << 8 | (uint32_t)ent[2] << 16 | (uint32_t)ent[3] << 24;
	uint32_t len = (uint32_t)ent[4] | (uint32_t)ent[5] << 8 | (uint32_t)ent[6] << 16 | (uint32_t)ent[7] << 24;
	if (len == 0) {
		*empty = true;
		return false;
	}
	if (len > 256 * 1024 || fseek(f, (long)off, SEEK_SET) != 0 || fread(idx, 1, len, f) != len)
		return false;
	if (fmt == FMT_JPEG)
		return jpeg_to(idx, len, px);
	unsigned ncol = idx[0] ? idx[0] : 256;
	size_t hdr = 1 + 2 * ncol;
	if (len <= hdr)
		return false;	// a tile cut short: its colors are not all there, or no picture follows them
	uint16_t pal[256];
	for (unsigned i = 0; i < ncol; i++)
		pal[i] = (uint16_t)(idx[1 + 2 * i] | idx[2 + 2 * i] << 8);
	if (!inflate_to(idx + hdr, len - hdr, zbuf, 256 * 256))
		return false;
	if (tiles_dark() && cur == TILES_SEA && layer != TILES_AERIAL)
		recolour(pal, ncol, layer == TILES_SEA);
	for (int i = 0; i < 256 * 256; i++)
		px[i] = pal[zbuf[i] < ncol ? zbuf[i] : 0];
	return true;
}

bool tiles_read(int layer, uint8_t z, uint32_t x, uint32_t y, uint16_t *px, bool *empty)
{
	*empty = false;
	if (!tiles_has(layer) || z < L[layer].zmin || z > L[layer].zmax)
		return false;
	return decode((uint8_t)layer, z, x, y, px, empty);
}

const uint16_t *tiles_get(uint8_t z, uint32_t x, uint32_t y, bool *empty)
{
	return tiles_get_from(cur, z, x, y, empty);
}

const uint16_t *tiles_get_from(int layer, uint8_t z, uint32_t x, uint32_t y, bool *empty)
{
	*empty = false;
	if (!tiles_has(layer) || z < L[layer].zmin || z > L[layer].zmax)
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
