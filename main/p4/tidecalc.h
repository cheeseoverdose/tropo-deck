// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// High and low water around New Zealand, for any day, worked out here with no network and nothing on the card: 87 ports by
// the waves in their own tides, and others by how long after one of those and how high (tidedata.inc, tools/tides.py).
// Everything here is plain sums: no task, no lock.
#ifndef TIDECALC_H
#define TIDECALC_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	const char *name;		// UTF-8, as LINZ writes it
	int32_t lat, lon;		// 1e-7 degrees
	int16_t ref;			// the port it goes by, or -1: it has waves of its own
	int16_t hw, lw;			// ... high and low water there so many minutes after that one's
	float mean, ratio;		// its mean level, metres; and its range next to that one's
	bool about;			// LINZ calls it approximate
} tide_place_t;

typedef struct {
	uint32_t t;			// seconds since 2000, UTC
	float m;			// metres above chart datum, which is about as low as the tide ever gets
	bool high;
} tide_turn_t;

#define TIDE_FAR_KM 400			// further from any of them than this, none speaks for it

int tide_places(void);
const tide_place_t *tide_place(int i);
int tide_find(const char *name);	// -1: none is called that
float tide_km(int i, int32_t lat, int32_t lon);
int tide_nearest(int32_t lat, int32_t lon);	// -1: none within TIDE_FAR_KM
// Its highs and lows from one time to another, at most 16 days on, in order: how many
#define TIDE_DAYS 16
int tide_turns(int place, uint32_t from, uint32_t to, tide_turn_t *out, int max);
// How high it is between one and the next, as LINZ has it worked out: half a wave from one to the other
float tide_between(const tide_turn_t *a, const tide_turn_t *b, uint32_t t);

#endif
