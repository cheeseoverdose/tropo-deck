// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
#ifndef TILES_H
#define TILES_H
#include <stdint.h>
#include <stdbool.h>

// The packs on the card: the topo maps and the aerial photos (tiles.c)
enum { TILES_TOPO, TILES_AERIAL, TILES_LAYERS };

bool tiles_open(const char *sd_root);	// both packs; true if either is there
bool tiles_any(void);
bool tiles_has(int layer);
bool tiles_use(int layer);		// the pack the map draws from (false, and no change, if it isn't there)
int tiles_layer(void);
uint8_t tiles_layer_zmin(int layer);
uint8_t tiles_layer_zmax(int layer);
const char *tiles_layer_info(int layer);	// the pack's info.txt first line, or what's missing
// The pack in use
bool tiles_ready(void);
uint8_t tiles_zmin(void);
uint8_t tiles_zmax(void);
const char *tiles_info(void);
// A 256 x 256 RGB565 tile, or NULL; *empty when the pack has nothing there (the sea, or off the map). It is read from the card
// now if it has to be, which takes a tenth of a second or more
const uint16_t *tiles_get(uint8_t z, uint32_t x, uint32_t y, bool *empty);
const uint16_t *tiles_get_from(int layer, uint8_t z, uint32_t x, uint32_t y, bool *empty);
void tiles_flush(void);

// ---- For a map that moves: nothing waits for the card ----
// A task of its own reads what the pictures ask for (tiles_start), and came() is called from it when something that is in sight
// has come. Without one (a computer; no memory for it) it is read as it is asked for, as above
bool tiles_start(void (*came)(void));
// A picture begins: what the last one asked for and hasn't got is forgotten, unless this one asks for it again
void tiles_begin(void);
enum { TILE_HERE, TILE_NONE, TILE_LATER };	// *how: here it is; the pack has nothing there; it is asked for, or can't be read
#define TILE_NEAR 0x10000			// how far off it is (in dots from the middle: the nearest is read first), and this much more
						// for one that isn't in sight yet
const uint16_t *tiles_look(int layer, uint8_t z, uint32_t x, uint32_t y, int far, int *how);
const uint16_t *tiles_peek(int layer, uint8_t z, uint32_t x, uint32_t y);	// one that is here already, or NULL
int tiles_step(void);				// one of those asked for is read: 0 there is none, 1 it is, 2 and it is one in sight
void tiles_apart(bool on);			// they are left to tiles_step, whoever calls it (the task does; and the tests)
#endif
