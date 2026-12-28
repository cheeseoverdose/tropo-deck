// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The 3D sea floor's map on the card (docs/maps.md): maps/sea3d/, with squares.ix, which says where each square is, squares-1.bin and so
// on, which have them (sqpack.h), scene.bin, what goes over the ground (sea3d.h), and info.txt, whose first line is what it is called.
// All of this waits for the card, so it is for the task that reads the squares (deep.c), one call at a time. Only sqs_there, sqs_info and
// sqs_first are for anybody
#ifndef SQUARES_H
#define SQUARES_H

#include "sqpack.h"

bool sqs_look(const char *root);	// is there such a map on the card in the slot? root: the card's own folder, NULL: no card
bool sqs_there(void);			// ... what the last look found
const char *sqs_info(void);		// ... and what that map is called, or ""
#define SQS_FIRST 64
const uint8_t *sqs_first(void);		// ... and the first SQS_FIRST bytes of its scene.bin: 0 if there are none
bool sqs_open(void);			// reads squares.ix. False: it can't be read, or there isn't the memory for it
void sqs_close(void);			// ... and all that took is given back
void sqs_corner(float *x, float *y);	// the map's south-west corner, metres from its middle
int sqs_count(void);
void sqs_key(int k, int *l, int *i, int *j);	// the one in that place of the list
bool sqs_has(int l, int i, int j);
// One of them into memory. from: NULL, or room for which survey each dot is from (RL_W * RL_W). 1: here it is; 0: there is none, or what is
// there is no square; -1: the card didn't give it, and perhaps it will later
int sqs_read(int l, int i, int j, rl_square_t *to, uint8_t *from);
// scene.bin, all of it, in memory of its own (free it): how many bytes, or 0
size_t sqs_scene(uint8_t **p);
extern uint32_t sqs_bytes, sqs_bad;	// how much has been read of them, and how many didn't pass their check (for the Hardware page)
#endif
