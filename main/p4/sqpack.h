// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The squares of the 3D sea floor (relief.h) as they are packed on the card. A square is 68 KB in memory and about 9 on the card, and the
// packing is made to be quick to undo, for squares come by the dozen while the map is moved: a height is what the three dots round it
// make likely and a few bits, what it looks like the dot before it and a few bits. How likely each step is was counted over the
// whole map beforehand, into a handful of codes for calm and for rough ground, and each row of a square says which it is in.
#ifndef SQPACK_H
#define SQPACK_H

#include "relief.h"

#define SQ_BITS		10			// the longest code
#define SQ_STEPS	54			// what a height may be off by: 32 small steps, and 22 sizes of larger ones with bits after them
#define SQ_L		3			// what the light may step by either way in one code with the glow's step, and that
#define SQ_G		5
#define SQ_CALM		4			// no step at all for the next 2, 4, 8 or 16 dots: a code for each of those
#define SQ_SEAS		((2 * SQ_L + 1) * (2 * SQ_G + 1) + 1 + SQ_CALM)	// ... and one for "neither: here they are"
#define SQ_LANDS	126			// red's, green's and blue's, 5 x 5 x 5, and one for "none of those"
#define SQ_SETS		8			// codes for each of the first two
#define SQ_FEW		4			// ... and for the land
#define SQ_CODES	((SQ_STEPS + SQ_SEAS) * SQ_SETS + SQ_LANDS * SQ_FEW)	// how long each code is, a byte each: they come with the map
#define SQ_MOST		49152			// a packed square is no larger than this
#define SQ_SLACK	1024			// ... and is unpacked from memory that goes on for so much after it (one row reads no further)

// squares.ix: this, and then for each square, in the order of its key, the key (its size << 24, its place along the map << 12, and up it) and
// where it is: which piece of 512 bytes it begins at, counted through all the files, and how many of them it has << 24. A file (squares-1.bin,
// -2, ...) has part of those pieces, and no square is in two files
typedef struct { char magic[4]; uint32_t version, squares, part, parts; float x, y; uint8_t codes[SQ_CODES]; } sq_index_t;	// x, y: the map's south-west corner, metres from its middle

// A packed square: this, the lowest and highest of its pieces (rl_square_t's lo and hi), its dots, and the survey each dot is from
typedef struct { uint32_t check; uint16_t dots, from; uint8_t steps, spare[3]; } sq_head_t;	// check: over all that follows it; dots, from: bytes

typedef struct { uint32_t step[SQ_SETS][1 << SQ_BITS], sea[SQ_SETS][1 << SQ_BITS], land[SQ_FEW][1 << SQ_BITS]; } sq_codes_t;	// 80 KB
bool sq_codes(sq_codes_t *t, const uint8_t *lengths);		// (SQ_CODES of them)
// from: NULL, or room for RL_W * RL_W: which survey each dot is from (sea3d.h: S3_SHIP...). False: it isn't a square
bool sq_unpack(const sq_codes_t *t, const uint8_t *in, size_t n, rl_square_t *q, uint8_t *from);
uint32_t sq_check(const uint8_t *p, size_t n);
#endif
