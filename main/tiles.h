// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
#ifndef TILES_H
#define TILES_H
#include <stdint.h>
#include <stdbool.h>

// The packs on the card: the topo maps and the aerial photos (tiles.c); and the world, which lies under both, with the sea of
// the one or the other
enum { TILES_TOPO, TILES_AERIAL, TILES_WORLD_PALE, TILES_WORLD_DEEP, TILES_LAYERS };
#define TILES_SEA 0xCF3Eu		// RGB565: round the topo maps ..
#define TILES_AERIAL_SEA 0x21EAu	// .. and round the photos
// The world's pack (tools/world/world_pack.py): all of it down to one zoom, that one without the ice at either end (these rows);
// New Zealand further, in this box at that zoom
#define TILES_WORLD_ALL 7
#define TILES_WORLD_Y0 22
#define TILES_WORLD_Y1 90
#define TILES_WORLD_HOME 10
#define TILES_HOME_X0 982
#define TILES_HOME_X1 1022
#define TILES_HOME_Y0 614
#define TILES_HOME_Y1 667

bool tiles_open(const char *sd_root);	// all of them; true if the topo maps or the photos are there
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
// Whether the pack has one there at all: only its place in the list is looked up, so it takes some thousandths of a second
bool tiles_there(int layer, uint8_t z, uint32_t x, uint32_t y);
void tiles_flush(void);
// Everything off the card as it is by night (print.h): a dark map with light lines, and the photos darker. What is here is read again then
void tiles_night(bool on);
uint16_t tiles_sea(bool photos);	// the sea round the topo maps, or round the photos, as it is now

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
