// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
#ifndef TILES_H
#define TILES_H
#include <stdint.h>
#include <stdbool.h>

// The packs on the card: the topo maps, the aerial photos and the sea floor (tiles.c). TILES_BARE is the topo maps'
// pack once more, as the bare map that the sea floor lies in: no contour lines, no bush, no shading. It goes wherever
// a layer is asked for but tiles_use(). TILES_WORLD is the whole world from far off, which lies under all of them, its sea in the color
// that the sea has round the topo maps or the sea floor; TILES_WORLD_DEEP the same with the sea of the photos
enum { TILES_TOPO, TILES_AERIAL, TILES_SEA, TILES_LAYERS, TILES_BARE = TILES_LAYERS, TILES_WORLD, TILES_WORLD_DEEP };
#define TILES_PALE_SEA 0xCF3Eu		// RGB565: round the topo maps ..
#define TILES_AERIAL_SEA 0x21EAu	// .. and round the photos
// The world's pack (tools/world/world_pack.py on the main branch): all of it down to one zoom, that one without the ice at either end
// (these rows); New Zealand further, in this box at that zoom
#define TILES_WORLD_ALL 7
#define TILES_WORLD_Y0 22
#define TILES_WORLD_Y1 90
#define TILES_WORLD_HOME 10
#define TILES_HOME_X0 982
#define TILES_HOME_X1 1022
#define TILES_HOME_Y0 614
#define TILES_HOME_Y1 667

bool tiles_open(const char *sd_root);	// every pack; true if any but the world is there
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
// A 256 x 256 RGB565 tile, or NULL; *empty when the pack has nothing there (the sea, or off the map)
const uint16_t *tiles_get(uint8_t z, uint32_t x, uint32_t y, bool *empty);
const uint16_t *tiles_get_from(int layer, uint8_t z, uint32_t x, uint32_t y, bool *empty);
// The same read straight off the card into px (256 x 256), nothing kept: for the T-Display P4, whose map keeps its own
// tiles and reads them in a task of their own (p4/tcache.c). One caller at a time, and never beside tiles_open
bool tiles_trouble(void);	// the read just made failed because the card did: nothing is known of that tile
bool tiles_read(int layer, uint8_t z, uint32_t x, uint32_t y, uint16_t *px, bool *empty);
// Every tile a pack has at a zoom, told to each until it says false, but for those of a single color: the sea floor's
// pack has the mainland in such tiles, and nothing is on them. It reads the pack's lists: one caller, as above
void tiles_walk(int layer, uint8_t z, bool (*each)(uint32_t x, uint32_t y, void *ctx), void *ctx);
void tiles_flush(void);
// The sea floor's other colours (maps/sea/colours.txt, "Dark": black water and bright lines), where its pack has any.
// While they're on, its tiles come in them, and so do the bare map's, which shows where it has none
bool tiles_dark_has(void);
bool tiles_dark(void);
bool tiles_set_dark(bool on);		// false, and no change, if the pack has none
const char *tiles_dark_name(void);	// what they're called ("Dark")
// DARK_SEA, DARK_PAPER: what the topo map's sea and its paper become, for where the screen is filled with them
enum { DARK_INK, DARK_HALO, DARK_WATER, DARK_CLOSED, DARK_SEA, DARK_PAPER };
const uint16_t *tiles_dark_names(void);	// the names' colours while they're on (letters, round them, water's, closed areas'), or NULL
#endif
