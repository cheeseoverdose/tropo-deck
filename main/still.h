// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Whether this radio goes anywhere. A GPS that sits still doesn't say so: outdoors its position wanders by some meters, in a
// room by tens of them and at a walking pace, and what adds that up makes kilometers of a day on a table. So every fix
// comes through here first (gps.c), on its way to the track, the trip computer, the beacons and the screens. While the radio
// sits still they all get one place, and no speed.
//
// Three things tell: how far off the receiver says that it may be; its speed, which it has from the satellites' Doppler and
// not from its positions, so that a wandering position has no speed to go with it; and on a board that has one (the T-Beam
// Supreme) the motion sensor, which knows a table from a hand or a pack. No hardware in here: host/test_still.c
#ifndef STILL_H
#define STILL_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	uint32_t ms;		// hw_ms
	int32_t lat, lon;	// 1e-7 degree
	int16_t alt_m;		// STILL_NO_ALT: unknown
	uint16_t acc_dm;	// how far off it may be, decimeters, as the receiver has it; 0: it doesn't say, and the next two have to do
	uint16_t hdop10;	// 0 unknown
	uint8_t sats;		// 0 unknown
	bool has_v;		// it knows its speed
	int16_t vn, ve;		// ... north and east, cm/s
	uint16_t v_acc;		// ... and how far off that may be, cm/s; 0: it doesn't say
} still_fix_t;
#define STILL_NO_ALT INT16_MIN

typedef struct {
	int32_t lat, lon;	// where it is
	int16_t alt_m;
	bool still;		// it goes nowhere: no speed, and no course
} still_place_t;

void still_reset(void);
void still_fix(const still_fix_t *f, still_place_t *out);	// each fix, one a second or so; a time without any it sees by itself
bool still_now(void);

// The motion sensor's accelerometer, STILL_HZ times a second, from any task: thousandths of g. (Never: there is none)
#define STILL_HZ 20
void still_shake(float x, float y, float z, uint32_t ms);
enum { BODY_UNKNOWN, BODY_STILL, BODY_STIRS, BODY_WALKS };	// no sensor; it lies on something; it is held, or in a car or a boat; it is carried
int still_body(uint32_t ms);		// at that time (hw_ms)

#endif
