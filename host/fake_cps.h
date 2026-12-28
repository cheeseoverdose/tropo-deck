// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The codeplug side of the made-up DM-32UV (fake_dm32.c): Tropo's fast codeplug protocol as its docs/spec/cps-fast.md has it, on a
// codeplug that is a piece of memory. What the radio would do it does: it checks, stages, puts in, forgets after ten seconds
#ifndef FAKE_CPS_H
#define FAKE_CPS_H

#include <stdbool.h>
#include <stdint.h>

#define FC_SIZE 0x700000u		// as far as its flash image goes: the codeplug, and what is behind it
typedef struct {
	uint8_t *img;			// the codeplug, by the radio's own addresses; NULL: it is made at the first request
	bool no_staging, locked, waiting;	// locked: its memory can't be written. waiting: an earlier write isn't in yet
	int bad_end;			// the so manieth block from now fails as it is written; 0 none
	int slow;			// it says so many times that it is still putting it in
	bool cut;			// ... and then that it couldn't finish
	void (*asked)(int op);		// before each request
	// counted
	int sums, reads, begins, blocks, commits, aborts, refused;
	// a session
	int state, mode, reason, count, copied;
	uint32_t last_ms;
	uint8_t stage[64][4096];
	uint32_t where[64];
	int n;
	uint32_t at, crc;		// the block that is open
	int format, len, have;
	uint8_t stream[4200];
} fake_cps_t;
extern fake_cps_t FC;

int fake_cps(const uint8_t *q, int n, uint8_t *r);	// a request's bytes; the answer's, its status the first. -> how many
extern int (*fake_cps_by)(const uint8_t *q, int n, uint8_t *r);	// somebody else answers: NULL nobody
void fake_cps_reset(void);
void fake_cps_fill(void);		// a small codeplug: channels, zones, contacts, lists

#endif
