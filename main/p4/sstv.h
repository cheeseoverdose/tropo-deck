// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Slow scan television: a picture as a row of audio tones, 1500 Hz for black to 2300 Hz for white, which any SSTV
// program draws again as it hears them. The T-Display P4 sends one as upper sideband: its radio chip makes a bare
// carrier, stepped to where each tone would be over the dial frequency (radio.c), and a receiver on USB hears the tones.
// This part only works out the tones and when each ends; it knows nothing of the radio, and runs in the host tests.
//
// The modes are those every program has, and only ones that end inside the owner's 2 min 30 s (APP_AIR_MAX_MS). Their
// timings are the usual ones ("Proposal for SSTV Mode Specifications", J.L. Barber N7CXI, 2000; PD90 by Paul Turner
// G4IJE). After the picture comes the callsign as the FSK ID that MMSSTV and others read.
#ifndef SSTV_H
#define SSTV_H

#include <stdbool.h>
#include <stdint.h>

enum { SSTV_M1, SSTV_S1, SSTV_PD90, SSTV_R36, SSTV_MODES };
typedef struct {
	const char *name;
	uint8_t vis;			// the code at its start that tells a receiver which mode it is
	uint16_t w, h;
	uint32_t ms;			// how long all of it takes, with a callsign of ten characters after it
} sstv_mode_t;
extern const sstv_mode_t sstv_modes[SSTV_MODES];

#define SSTV_CALL 10
typedef struct {			// where a picture being sent has got to
	const uint8_t *rgb;
	uint8_t mode, part;		// SP_* in sstv.c
	char call[SSTV_CALL + 1];
	int line, seg, px;
	int at;				// in the head, or the callsign: which tone of it
	uint64_t ns;			// from the start to the end of the last tone given
} sstv_t;

// rgb: the mode's w x h, three bytes a pixel: red, green, blue. It is read as the picture goes. call: who sends it
void sstv_begin(sstv_t *s, int mode, const uint8_t *rgb, const char *call);
// The next tone: its frequency in tenths of a hertz, and when it ends, in nanoseconds from the first one's start.
// False: that was all
bool sstv_next(sstv_t *s, uint16_t *dhz, uint64_t *end_ns);
int sstv_line(const sstv_t *s);		// the line it is at, 0 to its mode's h

#endif
