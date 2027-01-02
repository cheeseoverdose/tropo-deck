// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
//
// The map tiles on the microSD card (docs/maps.md, written by tools/mappack/build_mappack.py), two packs, and one that lies under both:
//   /maps/topo/<z>/<cx>_<cy>.tdp     LINZ Topo50 and Topo250
//   /maps/aerial/<z>/<cx>_<cy>.tdp   LINZ's aerial photos
//   /maps/world/<z>/<cx>_<cy>.tdp    the whole world from far off (tools/world/world_pack.py)
// one file per block of 64 x 64 Web Mercator tiles (cx = x / 64, cy = y / 64). A file: "TDPK", version, zoom, the
// tiles' format, the block, then 4096 index entries (offset, length; length 0: no tile, the sea), then the tiles.
// Format 0 (topo): its palette (count, then RGB565 little endian) and the zlib-packed 256 x 256 palette indices.
// Format 1 (aerial, world): a baseline JPEG, 256 x 256 (components/tjpgd). Decoded tiles stay in PSRAM, the most recently
// used kept, whichever pack they came from.
//
// To read one and unpack it takes a tenth of a second or more, and a map that waited for that would stand still under the ball. So a
// task does it, on the other processor: a picture of the map takes what is here and says what it lacks (tiles_look), and is drawn
// again when that has come. Two locks: `own` for what is here and what is asked for, held for a moment; `card` for the files and the
// memory that a tile is unpacked with, held for as long as one takes. Whoever wants both takes the card's first.
#include "tiles.h"
#include "hw.h"
#include "print.h"
#include "tjpgd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#ifdef ESP_PLATFORM
#include "miniz.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#define BIGALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#define FASTALLOC(n) heap_caps_malloc((n), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT | MALLOC_CAP_DMA)
typedef SemaphoreHandle_t mutex_t;
static mutex_t own, card;
static TaskHandle_t task;
static void locks(void)			// (from the screens' task, before anything else here)
{
	if (!own)
		own = xSemaphoreCreateMutex();
	if (!card)
		card = xSemaphoreCreateMutex();
}
static void take(mutex_t *m) { xSemaphoreTake(*m, portMAX_DELAY); }
static void give(mutex_t *m) { xSemaphoreGive(*m); }
static void poke(void) { if (task) xTaskNotifyGive(task); }
#else
#include <pthread.h>
#include <zlib.h>
#define BIGALLOC(n) malloc(n)
#define FASTALLOC(n) malloc(n)
typedef pthread_mutex_t mutex_t;
static mutex_t own = PTHREAD_MUTEX_INITIALIZER, card = PTHREAD_MUTEX_INITIALIZER;
static void locks(void) {}
static void take(mutex_t *m) { pthread_mutex_lock(m); }
static void give(mutex_t *m) { pthread_mutex_unlock(m); }
static void poke(void) {}
#endif

#define CACHE 24
#define WANTS 32		// what one picture can ask for
#define NONES 64		// tiles that there are none of, kept in mind so that the card isn't asked for each picture
#define BADS 8			// ... and some that couldn't be read: not again before BAD_MS
#define BAD_MS 3000
#define FILES 5
#define BLOCK 64
#define HALF_Z 13		// Topo50 at half the size that it is meant to be seen at: a kilometer in the scale
#define WORK (16 * 1024)	// what a tile is unpacked with: TJpgDec's pool (its tables, the stream buffer and an MCU, with room to spare), or
				// zlib's tables. And before that what comes off the card
#define ROOT_LEN 160		// where a pack is
#define NAME_MOST 80		// ... in a folder with a name of no more than that
enum { FMT_PALETTE, FMT_JPEG };

typedef struct {
	uint8_t layer, z;
	uint32_t x, y;
} which_t;

typedef struct {
	which_t w;
	uint32_t used;
	bool valid;
	uint16_t *px;
} ctile_t;

typedef struct {
	int f;			// (not a FILE: one of those has the card read 128 bytes at a time)
	bool open;
	uint8_t layer, z, fmt;
	uint32_t cx, cy;
	uint32_t used;
	bool missing;		// looked for and not there
} cfile_t;

typedef struct {
	const char *dir;	// under maps/
	const char *none;	// the info line with no pack on the card
	char root[ROOT_LEN];
	uint8_t zmin, zmax;
	bool ready;
	char info[96];
} layer_t;

static layer_t L[TILES_LAYERS] = {
	[TILES_TOPO] = { .dir = "topo", .none = "no maps/topo folder" },
	[TILES_AERIAL] = { .dir = "aerial", .none = "no maps/aerial folder" },
	[TILES_WORLD_PALE] = { .dir = "world", .none = "no maps/world folder" },
};
static int cur = TILES_TOPO;
// `own`: what is here, and what is asked for
static ctile_t cache[CACHE];
static which_t none[NONES];
static struct { which_t w; uint32_t ms; } bad[BADS];
static unsigned nnone, nbad;		// how many there have been: the newest are kept
static struct { which_t w; int far; } want[WANTS];
static int nwant;
static uint32_t used_, picture;		// counts what is used; as the picture that is being drawn was begun
static bool apart;			// they are read by who calls tiles_step, not as they are asked for
// `card`
static cfile_t files[FILES];
static uint32_t fclock;
static uint8_t *zbuf, *idx, *work;
static bool night;			// (changed with both of them ours)

bool tiles_ready(void) { return L[cur].ready; }
uint8_t tiles_zmin(void) { return L[cur].zmin; }
uint8_t tiles_zmax(void) { return L[cur].zmax; }
const char *tiles_info(void) { return L[cur].info; }
bool tiles_has(int layer) { return layer >= 0 && layer < TILES_LAYERS && L[layer].ready; }
bool tiles_any(void) { return L[TILES_TOPO].ready || L[TILES_AERIAL].ready; }
uint8_t tiles_layer_zmin(int layer) { return L[layer].zmin; }
uint8_t tiles_layer_zmax(int layer) { return L[layer].zmax; }
const char *tiles_layer_info(int layer) { return L[layer].info; }
int tiles_layer(void) { return cur; }

bool tiles_use(int layer)
{
	if (!tiles_has(layer))
		return false;
	cur = layer;
	return true;
}

// Is it a pack? It is where there is a folder for a zoom in it
static bool look_in(layer_t *l, const char *dir)
{
	DIR *d = opendir(dir);
	if (!d)
		return false;
	closedir(d);
	l->zmin = 255;
	l->zmax = 0;
	for (int z = 0; z <= 18; z++) {
		char p[ROOT_LEN + 8];
		snprintf(p, sizeof(p), "%s/%d", dir, z);
		d = opendir(p);
		if (!d)
			continue;
		closedir(d);
		if (z < l->zmin)
			l->zmin = (uint8_t)z;
		if (z > l->zmax)
			l->zmax = (uint8_t)z;
	}
	if (l->zmin > l->zmax)
		return false;
	snprintf(l->root, sizeof(l->root), "%s", dir);
	return true;
}

// Where it belongs is /maps/<its name>. A folder that was copied by hand ends up a level too high or too low now and then, or inside
// another one: that is looked for too, so the map is there all the same
static bool find_pack(layer_t *l, const char *card)
{
	static const char *const at[] = { "maps/", "", "maps/maps/" };
	char p[ROOT_LEN];
	for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
		snprintf(p, sizeof(p), "%s/%s%s", card, at[i], l->dir);
		if (look_in(l, p))
			return true;
	}
	DIR *d = opendir(card);
	const struct dirent *e;
	bool is = false;
	for (int n = 0; d && !is && n < 60 && (e = readdir(d)) != NULL; n++) {
		if (e->d_type != DT_DIR || e->d_name[0] == '.' || strlen(e->d_name) > NAME_MOST)
			continue;
		snprintf(p, sizeof(p), "%s/%.80s/maps/%s", card, e->d_name, l->dir);
		is = look_in(l, p);
		if (is)
			break;
		snprintf(p, sizeof(p), "%s/%.80s/%s", card, e->d_name, l->dir);
		is = look_in(l, p);
	}
	if (d)
		closedir(d);
	return is;
}

static void open_layer(layer_t *l, const char *sd_root)
{
	l->ready = find_pack(l, sd_root);
	if (l->ready)
		snprintf(l->info, sizeof(l->info), "Zoom %u to %u", l->zmin, l->zmax);
	else
		snprintf(l->info, sizeof(l->info), "%s", l->none);
	char p[ROOT_LEN + 16];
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

static void flush(void)			// (the card is ours)
{
	take(&own);
	for (int i = 0; i < CACHE; i++)
		cache[i].valid = false;
	nnone = nbad = 0;
	nwant = 0;
	give(&own);
	for (int i = 0; i < FILES; i++) {
		if (files[i].open)
			close(files[i].f);
		files[i].open = files[i].missing = false;
		files[i].used = 0;
	}
}

void tiles_flush(void)
{
	take(&card);
	flush();
	give(&card);
}

void tiles_night(bool on)
{
	if (on == night)
		return;
	take(&card);			// (whoever reads one now is done with it first)
	night = on;
	flush();
	give(&card);
}

uint16_t tiles_sea(bool photos)
{
	return photos ? night ? print_dusk(TILES_AERIAL_SEA) : TILES_AERIAL_SEA : night ? print_night(TILES_SEA) : TILES_SEA;
}

bool tiles_open(const char *sd_root)
{
	locks();
	take(&card);
	for (int i = 0; i < TILES_WORLD_DEEP; i++)
		open_layer(&L[i], sd_root);
	L[TILES_WORLD_DEEP] = L[TILES_WORLD_PALE];	// (the same files)
	if (!zbuf)
		zbuf = BIGALLOC(256 * 256);
	if (!idx)
		idx = malloc(256 * 1024);
	if (!work)
		work = FASTALLOC(WORK);
	for (int i = 0; i < CACHE; i++)
		if (!cache[i].px)
			cache[i].px = BIGALLOC(256 * 256 * 2);
	flush();
	if (!L[cur].ready)
		cur = L[TILES_TOPO].ready || !L[TILES_AERIAL].ready ? TILES_TOPO : TILES_AERIAL;
	give(&card);
	return tiles_any();
}

// Whole sectors at a time, and into the chip's own memory first: the card's driver takes a run of them with one command then, and else one
// after another, which takes several times as long. (4 KB keep the wires for 2 ms: the screen and the radio are on them too)
#define RUN 4096u
static bool read_at(int f, uint32_t off, uint8_t *to, uint32_t len)
{
	uint32_t skip = off & 511u;
	if (!work || lseek(f, (off_t)(off - skip), SEEK_SET) < 0)
		return false;
	while (len) {
		const uint32_t ask = skip + len < RUN ? (skip + len + 511u) & ~511u : RUN;
		const ssize_t got = read(f, work, ask);
		if (got <= (ssize_t)skip)
			return false;
		const uint32_t n = (uint32_t)got - skip < len ? (uint32_t)got - skip : len;
		memcpy(to, work + skip, n);
		to += n;
		len -= n;
		if (len && (uint32_t)got < ask)		// (the file ends before the tile does)
			return false;
		skip = 0;
	}
	return true;
}

// The file with a block of them, or NULL: there is none
static const cfile_t *file_for(uint8_t layer, uint8_t z, uint32_t cx, uint32_t cy)
{
	int lru = 0;
	for (int i = 0; i < FILES; i++) {
		cfile_t *c = &files[i];
		if ((c->open || c->missing) && c->layer == layer && c->z == z && c->cx == cx && c->cy == cy) {
			c->used = ++fclock;
			return c->open ? c : NULL;
		}
		if (files[i].used < files[lru].used)
			lru = i;
	}
	cfile_t *c = &files[lru];
	if (c->open)
		close(c->f);
	char p[ROOT_LEN + 40];
	snprintf(p, sizeof(p), "%s/%u/%lu_%lu.tdp", L[layer].root, z, (unsigned long)cx, (unsigned long)cy);
	c->f = open(p, O_RDONLY);
	c->open = c->f >= 0;
	c->missing = !c->open;
	c->layer = layer;
	c->z = z;
	c->cx = cx;
	c->cy = cy;
	c->fmt = FMT_PALETTE;
	c->used = ++fclock;
	if (c->open) {
		uint8_t hdr[8];
		if (!read_at(c->f, 0, hdr, 8) || memcmp(hdr, "TDPK", 4) != 0 || hdr[7] > FMT_JPEG) {
			close(c->f);
			c->open = false;
			c->missing = true;
		} else {
			c->fmt = hdr[7];
		}
	}
	return c->open ? c : NULL;
}

static bool inflate_to(const uint8_t *src, size_t n, uint8_t *dst, size_t dn)
{
#ifdef ESP_PLATFORM
	_Static_assert(sizeof(tinfl_decompressor) <= WORK, "zlib's tables fit in there");
	tinfl_decompressor *d = (tinfl_decompressor *)work;	// (its 11 KB are on nobody's stack)
	size_t out = dn;
	if (!d)
		return false;
	tinfl_init(d);
	return tinfl_decompress(d, src, &n, dst, dst, &out, TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF) ==
	       TINFL_STATUS_DONE && out == dn;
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
	if (!work)
		return false;
	JDEC jd;
	jsrc_t s = { src, n, 0, px };
	if (jd_prepare(&jd, jpeg_in, work, WORK, &s) != JDR_OK || jd.width != 256 || jd.height != 256)
		return false;
	return jd_decomp(&jd, jpeg_out, 0) == JDR_OK;
}

// A tile's bytes off the card into idx, and what they are: TILE_HERE; TILE_NONE, the pack has none there; or TILE_LATER, it couldn't be read
static int bring(which_t w, uint32_t *len, uint8_t *fmt)
{
	if (!idx || !zbuf || !work)
		return TILE_LATER;
	const cfile_t *f = file_for(w.layer, w.z, w.x / BLOCK, w.y / BLOCK);
	const uint32_t e = (w.y % BLOCK) * BLOCK + (w.x % BLOCK);
	uint8_t ent[8];
	if (!f)
		return TILE_NONE;
	if (!read_at(f->f, 32 + e * 8, ent, 8))
		return TILE_LATER;
	const uint32_t off = (uint32_t)ent[0] | (uint32_t)ent[1] << 8 | (uint32_t)ent[2] << 16 | (uint32_t)ent[3] << 24;
	*len = (uint32_t)ent[4] | (uint32_t)ent[5] << 8 | (uint32_t)ent[6] << 16 | (uint32_t)ent[7] << 24;
	*fmt = f->fmt;
	if (*len == 0)
		return TILE_NONE;
	return *len <= 256 * 1024 && read_at(f->f, off, idx, *len) ? TILE_HERE : TILE_LATER;
}

static bool unpack(uint8_t fmt, uint32_t len, uint16_t *px, bool half)
{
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
	print_clear(zbuf, pal, ncol, px, work, (night ? PRINT_NIGHT : 0) | (half ? PRINT_CALM : 0));
	return true;
}

// The world's sea is one colour in its pack (16, 48, 74), lighter or darker beside a coast as a JPEG makes it: here it gets that of
// the map it lies under. Nothing else there is as dark and bluer than it is green
static void sea_to(uint16_t *px, uint16_t sea)
{
	for (int i = 0; i < 256 * 256; i++) {
		const unsigned r = px[i] >> 11, g = px[i] >> 5 & 63u, b = px[i] & 31u;
		if (r <= 6 && g <= 19 && 2 * b >= g)
			px[i] = sea;
		else if (night)
			px[i] = print_dusk(px[i]);
	}
}

// ---- What is here -------------------------------------------------------------------------------------------------
static bool same(const which_t *a, const which_t *b) { return a->x == b->x && a->y == b->y && a->z == b->z && a->layer == b->layer; }

static const uint16_t *here(const which_t *w)	// (`own`) and it has been used now
{
	for (int i = 0; i < CACHE; i++)
		if (cache[i].valid && same(&cache[i].w, w)) {
			cache[i].used = ++used_;
			return cache[i].px;
		}
	return NULL;
}

static bool is_none(const which_t *w)		// (`own`)
{
	for (unsigned i = 0; i < nnone && i < NONES; i++)
		if (same(&none[i], w))
			return true;
	return false;
}

static bool is_bad(const which_t *w)		// (`own`)
{
	for (unsigned i = 0; i < nbad && i < BADS; i++)
		if (same(&bad[i].w, w) && hw_ms() - bad[i].ms < BAD_MS)
			return true;
	return false;
}

// It is read, and put in the place of the one that was used longest ago: never of one that the picture has which is being drawn
static int fetch(which_t w)			// (`card`)
{
	uint32_t len = 0;
	uint8_t fmt = 0;
	int how = bring(w, &len, &fmt);
	if (how == TILE_HERE) {
		ctile_t *c = NULL;
		take(&own);
		for (int i = 0; i < CACHE; i++)
			if (cache[i].px && (!cache[i].valid || !apart || cache[i].used <= picture) &&
			    (!c || (cache[i].valid ? cache[i].used : 0) < (c->valid ? c->used : 0)))
				c = &cache[i];
		if (c)
			c->valid = false;
		give(&own);
		if (!c)
			return TILE_LATER;
		if (!unpack(fmt, len, c->px, w.layer == TILES_TOPO && w.z == HALF_Z)) {
			how = TILE_LATER;
		} else {
			if (w.layer >= TILES_WORLD_PALE)
				sea_to(c->px, tiles_sea(w.layer == TILES_WORLD_DEEP));
			else if (night && fmt == FMT_JPEG)
				for (int i = 0; i < 256 * 256; i++)
					c->px[i] = print_dusk(c->px[i]);
			take(&own);
			c->w = w;
			c->used = ++used_;
			c->valid = true;
			give(&own);
		}
	}
	take(&own);
	if (how == TILE_NONE) {
		none[nnone++ % NONES] = w;
	} else if (how == TILE_LATER) {
		bad[nbad % BADS].w = w;
		bad[nbad++ % BADS].ms = hw_ms();
	}
	give(&own);
	return how;
}

static bool has(int layer, uint8_t z) { return tiles_has(layer) && z >= L[layer].zmin && z <= L[layer].zmax; }

const uint16_t *tiles_get(uint8_t z, uint32_t x, uint32_t y, bool *empty)
{
	return tiles_get_from(cur, z, x, y, empty);
}

const uint16_t *tiles_get_from(int layer, uint8_t z, uint32_t x, uint32_t y, bool *empty)
{
	const which_t w = { (uint8_t)layer, z, x, y };
	*empty = false;
	if (!has(layer, z))
		return NULL;
	take(&card);
	take(&own);
	const uint16_t *px = here(&w);
	*empty = !px && is_none(&w);
	const bool ask = !px && !*empty && !is_bad(&w);
	give(&own);
	if (ask) {
		*empty = fetch(w) == TILE_NONE;
		take(&own);
		px = here(&w);
		give(&own);
	}
	give(&card);
	return px;
}

bool tiles_there(int layer, uint8_t z, uint32_t x, uint32_t y)
{
	uint8_t len[4] = { 0 };
	if (!has(layer, z))
		return false;
	take(&card);
	const cfile_t *f = work ? file_for((uint8_t)layer, z, x / BLOCK, y / BLOCK) : NULL;
	const bool is = f && read_at(f->f, 32 + (y % BLOCK * BLOCK + x % BLOCK) * 8 + 4, len, 4) && (len[0] | len[1] | len[2] | len[3]);
	give(&card);
	return is;
}

// ---- For a map that moves -----------------------------------------------------------------------------------------
void tiles_apart(bool on) { apart = on; }

void tiles_begin(void)
{
	if (!apart)
		return;
	take(&own);
	nwant = 0;
	picture = used_;
	give(&own);
}

const uint16_t *tiles_peek(int layer, uint8_t z, uint32_t x, uint32_t y)
{
	const which_t w = { (uint8_t)layer, z, x, y };
	if (!has(layer, z))
		return NULL;
	take(&own);
	const uint16_t *px = here(&w);
	give(&own);
	return px;
}

const uint16_t *tiles_look(int layer, uint8_t z, uint32_t x, uint32_t y, int far, int *how)
{
	const which_t w = { (uint8_t)layer, z, x, y };
	bool empty = false, asked = false;
	*how = TILE_NONE;
	if (!has(layer, z))
		return NULL;
	if (!apart) {
		const uint16_t *px = far < TILE_NEAR ? tiles_get_from(layer, z, x, y, &empty) : NULL;	// (what isn't in sight can wait)
		*how = px ? TILE_HERE : empty ? TILE_NONE : TILE_LATER;
		return px;
	}
	take(&own);
	const uint16_t *px = here(&w);
	if (px) {
		*how = TILE_HERE;
	} else if (!is_none(&w)) {
		*how = TILE_LATER;
		asked = !is_bad(&w) && nwant < WANTS;
		if (asked) {
			want[nwant].w = w;
			want[nwant++].far = far;
		}
	}
	give(&own);
	if (asked)
		poke();
	return px;
}

int tiles_step(void)
{
	int at = 0, far = 0;
	which_t w = { 0 };
	take(&own);
	const bool any = nwant > 0;
	if (any) {
		for (int i = 1; i < nwant; i++)
			if (want[i].far < want[at].far)
				at = i;
		w = want[at].w;
		far = want[at].far;
		want[at] = want[--nwant];
	}
	give(&own);
	if (!any)
		return 0;
	take(&card);
	take(&own);
	const bool known = here(&w) || is_none(&w) || is_bad(&w);	// (a picture asked for it again while it was being read)
	give(&own);
	if (!known && tiles_has(w.layer))
		(void)fetch(w);
	give(&card);
	return far < TILE_NEAR ? 2 : 1;
}

#ifdef ESP_PLATFORM
static void (*came_)(void);
static void tiles_task(void *arg)
{
	(void)arg;
	for (;;) {
		const int got = tiles_step();
		if (got == 2)
			came_();
		if (got)
			vTaskDelay(1);		// (the idle task's turn: it has to have one now and then)
		else
			ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
	}
}
bool tiles_start(void (*came)(void))
{
	locks();
	came_ = came;
	if (!task && own && card && xTaskCreatePinnedToCore(tiles_task, "tiles", 6144, NULL, 1, &task, 1) != pdPASS)
		task = NULL;
	tiles_apart(task != NULL);
	return task != NULL;
}
#else
bool tiles_start(void (*came)(void)) { (void)came; return false; }
#endif
