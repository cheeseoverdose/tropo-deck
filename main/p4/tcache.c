// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "tcache.h"
#include "../hw.h"
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
static SemaphoreHandle_t mx, card;	// the table; the card's files (tiles.c has one reader at a time)
static void take(SemaphoreHandle_t *m)
{
	if (!*m)
		*m = xSemaphoreCreateMutex();
	xSemaphoreTake(*m, portMAX_DELAY);
}
#define LOCK() take(&mx)
#define UNLOCK() xSemaphoreGive(mx)
#define CARD_LOCK() take(&card)
#define CARD_UNLOCK() xSemaphoreGive(card)
#define BIG(n) heap_caps_aligned_alloc(128, (n), MALLOC_CAP_SPIRAM)
#else
#define LOCK() ((void)0)
#define UNLOCK() ((void)0)
#define CARD_LOCK() ((void)0)
#define CARD_UNLOCK() ((void)0)
#define BIG(n) malloc(n)
#endif

#define TILES 96
enum { S_FREE, S_WANT, S_BUSY, S_READY };
typedef struct {
	uint8_t state, layer, z;
	uint8_t tries;			// times the card failed to give it ...
	uint32_t again;			// ... and when it is asked for again (hw_ms; 0: whenever)
	uint32_t x, y;
	uint32_t frame;			// the picture it was last wanted for
	uint32_t far;
	uint16_t *px;
} slot_t;
static slot_t slots[TILES];
static uint32_t frame = 1, serial;
static uint32_t gen;			// the packs opened: a tile read off the ones before is thrown away
static uint32_t hold;			// no card in use: nothing is asked for again before then (hw_ms; 0: no wait)
static void (*waker)(void);

// What the packs have nothing for: remembered here, so that a layer with holes in it (the sea floor inland, the photos
// at sea) takes none of the tiles' places
#define NONE_N 2048u
static EXT_BSS struct { uint32_t x, y; uint8_t layer, z, on; } none[NONE_N];
static unsigned nnone;

static unsigned none_at(int layer, uint8_t z, uint32_t x, uint32_t y)	// where it is, or would be
{
	unsigned i = (x * 73856093u ^ y * 19349663u ^ z * 83492791u ^ (unsigned)layer * 2654435761u) % NONE_N;
	while (none[i].on && (none[i].x != x || none[i].y != y || none[i].z != z || none[i].layer != layer))
		i = (i + 1) % NONE_N;
	return i;
}

static void none_clear(void)
{
	memset(none, 0, sizeof(none));
	nnone = 0;
}

static void none_add(int layer, uint8_t z, uint32_t x, uint32_t y)
{
	if (nnone >= NONE_N / 2)	// full enough: what the map shows now is looked up once more
		none_clear();
	unsigned i = none_at(layer, z, x, y);
	if (none[i].on)
		return;
	none[i].on = 1;
	none[i].layer = (uint8_t)layer;
	none[i].z = z;
	none[i].x = x;
	none[i].y = y;
	nnone++;
}

uint32_t tc_serial(void) { return serial; }
void tc_wake(void (*w)(void))
{
	LOCK();				// both locks are made here, while there is one task to make them
	UNLOCK();
	CARD_LOCK();
	CARD_UNLOCK();
	waker = w;
}

bool tc_open(const char *root)
{
	LOCK();
	gen++;
	for (int i = 0; i < TILES; i++)
		if (slots[i].state != S_BUSY)
			slots[i].state = S_FREE;
	none_clear();
	UNLOCK();
	CARD_LOCK();
	bool ok = tiles_open(root);
	CARD_UNLOCK();
	serial++;
	return ok;
}

void tc_frame(void) { frame++; }

void tc_again(void)
{
	LOCK();
	gen++;
	for (int i = 0; i < TILES; i++)
		if (slots[i].state != S_BUSY)
			slots[i].state = S_FREE;
	UNLOCK();
	serial++;
}

static slot_t *find(int layer, uint8_t z, uint32_t x, uint32_t y)
{
	for (int i = 0; i < TILES; i++) {
		slot_t *s = &slots[i];
		if (s->state != S_FREE && s->x == x && s->y == y && s->z == z && s->layer == layer)
			return s;
	}
	return NULL;
}

const uint16_t *tc_peek(int layer, uint8_t z, uint32_t x, uint32_t y)
{
	LOCK();
	slot_t *s = find(layer, z, x, y);
	const uint16_t *px = NULL;
	if (s && s->state == S_READY) {
		s->frame = frame;
		px = s->px;
	}
	UNLOCK();
	return px;
}

const uint16_t *tc_get(int layer, uint8_t z, uint32_t x, uint32_t y, uint32_t far, int *state)
{
	*state = TC_EMPTY;
	if (!tiles_has(layer) || z < tiles_layer_zmin(layer) || z > tiles_layer_zmax(layer))
		return NULL;
	const uint16_t *px = NULL;
	bool ask = false;
	LOCK();
	if (none[none_at(layer, z, x, y)].on) {
		UNLOCK();
		return NULL;
	}
	slot_t *s = find(layer, z, x, y);
	if (!s) {
		// a free one, or the one longest unwanted; none that this picture needs, and not the one being read
		for (int i = 0; i < TILES; i++) {
			slot_t *c = &slots[i];
			if (c->state == S_FREE) {
				s = c;
				break;
			}
			if (c->state == S_BUSY || c->frame == frame)
				continue;
			if (!s || c->frame < s->frame)
				s = c;
		}
		if (s) {
			s->state = S_WANT;
			s->tries = 0;
			s->again = 0;
			s->layer = (uint8_t)layer;
			s->z = z;
			s->x = x;
			s->y = y;
			ask = true;
		}
	}
	if (s) {
		s->frame = frame;
		s->far = far;
		if (s->state == S_READY) {
			px = s->px;
			*state = TC_READY;
		} else {
			*state = TC_LOADING;
		}
	} else {
		*state = TC_LOADING;
	}
	UNLOCK();
	if (ask && waker)
		waker();
	return px;
}

void tc_trim(void)
{
	LOCK();
	for (int i = 0; i < TILES; i++) {
		if (slots[i].state == S_BUSY)
			continue;
		free(slots[i].px);
		slots[i].px = NULL;
		slots[i].state = S_FREE;
	}
	UNLOCK();
	serial++;
}

void tc_walk(int layer, uint8_t z, bool (*each)(uint32_t x, uint32_t y, void *ctx), void *ctx)
{
	CARD_LOCK();
	tiles_walk(layer, z, each, ctx);
	CARD_UNLOCK();
}

static bool due(const slot_t *s, uint32_t now) { return !s->again || (int32_t)(now - s->again) >= 0; }

static slot_t *next(void)
{
	slot_t *best = NULL;
	uint32_t now = hw_ms();
	for (int i = 0; i < TILES; i++) {
		slot_t *s = &slots[i];
		if (s->state != S_WANT)
			continue;
		if (s->frame + 2 < frame) {	// the map has moved on: not wanted any more
			s->state = S_FREE;
			continue;
		}
		if (due(s, now) && (!best || s->far < best->far))
			best = s;
	}
	return best;
}

bool tc_busy(void)
{
	bool b = false;
	uint32_t now = hw_ms();
	if (hold && (int32_t)(now - hold) < 0)
		return false;		// (waiting for the card isn't reading it: the map makes do with what it has)
	LOCK();
	for (int i = 0; i < TILES && !b; i++)
		b = slots[i].state == S_BUSY || (slots[i].state == S_WANT && slots[i].frame + 2 >= frame && due(&slots[i], now));
	UNLOCK();
	return b;
}

bool tc_work(void)
{
	if (hold && (int32_t)(hw_ms() - hold) < 0)
		return false;
	hold = 0;
	LOCK();
	slot_t *s = next();
	uint32_t g = gen;
	if (s)
		s->state = S_BUSY;
	UNLOCK();
	if (!s)
		return false;
	if (!s->px)
		s->px = BIG(256 * 256 * sizeof(uint16_t));
	if (!s->px) {			// no memory (the camera has it, for a moment more): asked for again when the map is drawn
		LOCK();
		s->state = S_FREE;
		serial++;
		UNLOCK();
		return false;
	}
	bool empty = false, ok = false, trouble = false;
	CARD_LOCK();
	ok = tiles_read(s->layer, s->z, s->x, s->y, s->px, &empty);
	trouble = !ok && tiles_trouble();
	CARD_UNLOCK();
	LOCK();
	bool card = hw_sd_ok();
	if (trouble && g == gen && (!card || ++s->tries < 3)) {
		// The card didn't give it: neither here nor known to be nothing. It stays wanted, and is asked for again in a
		// second. With no card in use, so is everything else: a card that is out fails as fast as it is asked. With
		// one, the other tiles go on being read meanwhile, and this one is asked for three times: then it is a bad spot
		// on the card under this tile, which is left out like one that can't be unpacked
		s->state = S_WANT;
		s->again = hw_ms() + 1000u;
		s->again += !s->again;
		if (!card)
			hold = s->again;
		UNLOCK();
		return card;
	}
	s->state = g == gen && ok ? S_READY : S_FREE;
	if (g == gen && !ok)		// (one that can't be read is left out too, not tried for ever)
		none_add(s->layer, s->z, s->x, s->y);
	serial++;
	UNLOCK();
	return true;
}
