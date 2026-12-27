// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Where a satellite is, and when it passes: the sums of Tropo Pi's sat_calc.py in C. SGP4 as in Spacetrack Report 3 and its
// 2006 revision, for satellites near the Earth (one that takes 225 minutes or more for a turn isn't worked out), from their
// own frame to a place on the ground by Greenwich sidereal time. Times are seconds since 1970 (UTC), whole ones and a part
#ifndef SATCALC_H
#define SATCALC_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	uint32_t norad;
	double epoch;			// of the elements: seconds since 1970
	double period;			// minutes
	bool deep;			// too far out for these sums
	bool isimp;
	double bstar, inclo, nodeo, ecco, argpo, mo, no, nou, ao, sinio, cosio, con41, x1mth2, x7thm1, cc1, cc4, cc5, mdot, argpdot, nodedot, omgcof,
	       xmcof, nodecf, t2cof, xlcof, aycof, delmo, sinmao, eta, d2, d3, d4, t3cof, t4cof, t5cof;
} sat_rec_t;

// A set of elements: two lines of 69 characters. False: they aren't one (their form, their sums, a field out of range)
bool sat_read(const char *l1, const char *l2, sat_rec_t *s);

typedef struct { double sp, cp, sl, cl, x, y, z; } sat_place_t;
void sat_place(sat_place_t *p, double lat, double lon, double alt_m);

typedef struct { float az, el, range, rate; bool lit; } sat_look_t;	// degrees, degrees, km, km/s (away from you: positive); in sunlight
bool sat_look(const sat_rec_t *s, const sat_place_t *p, double t, sat_look_t *l);

// The first pass that is over after t and begins before until, whose top is at least min_el degrees: the one under way at t
// among them. False: none
typedef struct {
	double aos, tca, los;		// it rises, is at its highest, sets
	float top, az0, az1, az2;	// how high that is; where it is at each of the three
	float range;			// at its highest: so far away, and in sunlight
	bool lit;
} sat_pass_t;
bool sat_pass(const sat_rec_t *s, const sat_place_t *p, double t, double until, float min_el, sat_pass_t *ps);

// What to set a radio to: a downlink as it comes in, or an uplink for it to reach the satellite as its own
double sat_doppler(double hz, float rate, bool up);

#endif
