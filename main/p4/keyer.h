// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// An iambic keyer: two paddles make dots and dashes of the right length by themselves (a dot is 1200 / wpm
// milliseconds, a dash three of them, one between). Both held: dots and dashes in turn. In mode B, letting go of both
// in the middle of one adds one more of the other; in mode A it doesn't. A paddle touched while the other's is being
// made is remembered. Called every few milliseconds by the radio's task (host/test_p4.c checks it).
#ifndef KEYER_H
#define KEYER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	uint8_t st;			// nothing, one being made, the gap after it
	bool dash;			// what the one being made is
	bool mem[2], was[2];		// remembered, and how the paddles were: dot, dash
	uint32_t until;
} keyer_t;
// Is the carrier on now? mode_b: iambic B, else A
bool keyer_step(keyer_t *k, bool mode_b, bool dot, bool dash, uint32_t now_ms, unsigned wpm);

#endif
