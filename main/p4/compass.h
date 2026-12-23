// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The compass's arithmetic, with nothing of the board in it (host/test_p4.c checks it): which way the radio is held
// from what its sensors read, what the board itself adds to the field, and how far magnetic north is from true.
#ifndef COMPASS_H
#define COMPASS_H

#include <stdbool.h>
#include <stdint.h>

// Degrees from magnetic north of the way the radio is held: the way its top points when it lies flat, the way you look
// through it when it stands up, and between the two in between. a: gravity's reaction (up), m: the field, off: what the
// board adds to it, all in the sensor's axes, X towards the top of the screen and Z through it. face: which way along Z
// the screen looks, 1 or -1, kept by the caller from one call to the next: it is the side that was up when the radio
// last lay anything like flat, so one held upright, and a little past it, goes on being read the same way round.
// False: no direction in them (no gravity, no field, or a field straight up or down)
bool compass_deg(const float a[3], const float m[3], const float off[3], int *face, float *deg);

// Finding off: the radio is turned every way it goes, and the field's readings lie on a ball whose middle is off
typedef struct {
	double s[4][5];			// the sums a least-squares ball is worked out from
	uint32_t n;
	uint32_t seen;			// the directions covered, a bit each of 18
	float o[3], r, err;		// the ball so far, and how far the readings are from it (its share of the radius)
} compass_cal_t;
void compass_cal_start(compass_cal_t *c);
void compass_cal_add(compass_cal_t *c, const float m[3]);
int compass_cal_pct(const compass_cal_t *c);	// 100: enough
// Enough was seen, and it is a ball of about the Earth's field: off is filled in. False: turn it some more, or
// something magnetic is near
bool compass_cal_done(const compass_cal_t *c, float off[3]);

// Magnetic north from true north, degrees east (World Magnetic Model 2025). t: seconds since 2000-01-01, 0: 2027
float wmm_declination(int32_t lat_e7, int32_t lon_e7, uint32_t t);

#endif
