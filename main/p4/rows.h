// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Rows of dots (RGB565), and what comes between two of them: a small picture is made larger out of these (relief.c).
// In plain C two dots at a time. The ESP32-P4 has a vector unit that does eight at a time (rows_p4.S); it is used once it
// has been seen to give the same as the C does, which rows_start tries. Nothing here has been on the board.
#ifndef ROWS_H
#define ROWS_H

#include <stdbool.h>
#include <stdint.h>

bool rows_start(void);			// tries the vector unit, the first time; true if it is what is used
// n dots each. o may be the screen's memory; a and b are best on 16 bytes, and o on 8: elsewhere the C does it
extern void (*row_copy)(uint16_t *o, const uint16_t *a, int n);
extern void (*row_mid)(uint16_t *o, const uint16_t *a, const uint16_t *b, int n);	// half of each
extern void (*row_near)(uint16_t *o, const uint16_t *a, const uint16_t *b, int n);	// three quarters of a, one of b
extern void (*row_zip)(uint16_t *o, const uint16_t *a, const uint16_t *b, int n);	// a dot of a, one of b, and so on: 2n
extern void (*row_next)(uint16_t *o, const uint16_t *a, int n);	// each dot's neighbour: a from its second dot on. Up to seven past those may be read
// Two at once: half of each dot, or a quarter of what differs less. No multiplying, and nothing runs over into the next
#define ROW_HALVES(a, b) (((a) & (b)) + ((((a) ^ (b)) & 0xF7DEF7DEu) >> 1))

#endif
