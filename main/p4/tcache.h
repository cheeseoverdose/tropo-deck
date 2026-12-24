// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The map's tiles on the T-Display P4: 96 of them kept in PSRAM (some three screens of a layer over another), read
// off the card by a task of their own, so a finger never waits for the card. The map says each time it is drawn which
// it wants; the ones wanted last, nearest the middle, are read first, and those no longer wanted aren't read at all.
#ifndef TCACHE_H
#define TCACHE_H

#include "../tiles.h"
#include <stdbool.h>
#include <stdint.h>

enum { TC_LOADING, TC_READY, TC_EMPTY };	// on its way; here; the pack has nothing there

bool tc_open(const char *sd_root);	// the packs on the card (tiles_open), and nothing kept from before
void tc_again(void);			// every tile is read afresh: the colours they come in have changed
void tc_frame(void);			// the map is about to be drawn: what it asks for from here on is what it wants
// The tile, 256 x 256 RGB565, or NULL: *state says why. far: how far from the middle of the screen, any unit
const uint16_t *tc_get(int layer, uint8_t z, uint32_t x, uint32_t y, uint32_t far, int *state);
const uint16_t *tc_peek(int layer, uint8_t z, uint32_t x, uint32_t y);	// only if it is here: nothing is asked for
uint32_t tc_serial(void);		// moves when a tile comes: the map is drawn again
bool tc_busy(void);			// some are still on their way
// Every tile of a pack at a zoom, now: it waits for the card, some 10 ms for a block of 64 x 64
void tc_walk(int layer, uint8_t z, bool (*each)(uint32_t x, uint32_t y, void *ctx), void *ctx);
// The loader's work, one tile at a time: its task on the radio, the loop itself on a computer. False: nothing to do
bool tc_work(void);
void tc_wake(void (*wake)(void));	// called when there is something to read
void tc_trim(void);			// gives their memory back, up to 12 MB. From the screens' task: a map being drawn has them

#endif
