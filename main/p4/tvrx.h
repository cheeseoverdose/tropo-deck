// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Slow scan TV read in color out of what a DM-32UV hears: the radio measures the tone's frequency 4000 times a second
// and sends that down its cable (Tropo's docs/spec/sstv.md 6.3), and this finds the pictures in it. It works as Tropo
// Pi's does (its pi/sstv_rx.py, past the part that measures the tone there): the header says which mode it is, each
// line's sync is looked for, and a straight line through them all takes out a sender's clock that is a little off.
// Nothing here knows of the radio, the card or the screen, and it runs in the host tests (host/test_tvrx.c).
#ifndef TVRX_H
#define TVRX_H

#include <stdbool.h>
#include <stdint.h>

// The modes, as the radio numbers them (its sstv_mode_t)
enum { TV_R36, TV_R72, TV_M1, TV_M2, TV_S1, TV_S2, TV_SDX, TV_PD50, TV_PD90, TV_PD120, TV_PD180, TV_MODES };
typedef struct {
	const char *name;
	uint8_t vis;			// the code a picture of this mode begins with
	uint16_t w, h;
	uint32_t ms;			// how long the picture takes, without its header and the callsign after it
} tv_mode_t;
extern const tv_mode_t tv_modes[TV_MODES];

#define TVRX_BLOCK	128		// values in a block from the radio: 32 ms
#define TVRX_HZ(v)	(900.0f + 6.25f * (float)(v))	// what a value is

enum { TVRX_LISTENING, TVRX_PICTURE, TVRX_ENDING };
typedef struct {
	uint8_t state;			// TVRX_*
	int8_t mode;			// TV_* of the picture that is coming
	bool sent;			// ... which is one the radio itself sends
	uint16_t line, lines;		// how much of it is there
	uint16_t w, h;
	const uint8_t *rgb;		// it, three bytes a dot, as far as it has come. NULL: there is none
	uint32_t pictures;		// how many have begun
	uint32_t lost;			// values the radio couldn't hold on to until they were asked for
} tvrx_view_t;

// A picture has ended: w x h (fewer rows than the mode has when it was cut short). rgb is the caller's to free
typedef void (*tvrx_got_t)(void *ctx, uint8_t *rgb, int w, int h, int mode, bool sent, bool whole);

typedef struct tvrx tvrx_t;
tvrx_t *tvrx_new(tvrx_got_t got, void *ctx);	// some 1.2 MB, and a picture's own while one comes. NULL: no room for it
void tvrx_free(tvrx_t *r);
// The next block: the number of its first value (a gap is values that were lost), whether the radio was sending, and
// its TVRX_BLOCK values
void tvrx_block(tvrx_t *r, uint32_t seq, bool sent, const uint8_t *v);
bool tvrx_work(tvrx_t *r);		// a little of what there is to do with them. False: there is nothing for now
// No more will come, or what comes has nothing to do with what was: the picture that was coming ends where it is
// (tvrx_work has its last pass to do yet)
void tvrx_stop(tvrx_t *r);
void tvrx_view(const tvrx_t *r, tvrx_view_t *v);

#endif
