// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Which way up the radio is held, from what its motion sensor feels: upright, or on its side with its top to your left or
// to your right. Nothing of the board is in it, so it can be tried on a computer.
#ifndef HELD_H
#define HELD_H

#include <stdint.h>

typedef struct {
	uint8_t way;			// D_UP, D_LEFT, D_RIGHT: how the screen is to be drawn
	uint8_t felt;			// ... which of them the last reading was by itself, 255: it didn't say
	uint8_t next;			// what it looks like becoming, 255: nothing else
	uint32_t since;			// ... from when, ms
} held_t;
// Another reading: a is gravity's reaction in g, the way hw_motion has it (X to the top of the screen, Y to its left, Z out of it
// or into it). It has to be clearly another way, and stay so for a third of a second: on a boat it doesn't turn with each wave.
// Lying flat, or upside down, there is no telling, or no good way to draw it (the camera's hole would be in the tabs): it stays
int held_feel(held_t *h, const float a[3], uint32_t ms);

#endif

