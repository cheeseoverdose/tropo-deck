// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The amateur satellites the P4 knows (satlist.inc, Tropo Pi's list of them), the elements of their orbits, and when they pass.
//
// The elements come in as the text AMSAT and CelesTrak publish: from files in sat/ on the card, or from the phone's page. All
// that came is kept in the P4's own flash, card or no card (sats.txt, the same three lines for each). A newer set takes an older
// one's place, never the other way.
//
// Nothing that takes long is done by whoever asks: files are read and written, and passes worked out, by the task that writes
// the photos (sats_work), a piece at a time. What a screen asks for it asks for again at each draw, until it is there
#ifndef SATS_H
#define SATS_H

#include <stddef.h>
#include "satcalc.h"

enum { SK_FM, SK_LINEAR, SK_DIGI, SK_SSTV, SK_SSDV, SK_BEACON, SK_TLM, SK_OTHER };
typedef struct {
	uint8_t kind;			// SK_*
	const char *id, *label;
	const char *mode, *via, *note;	// NULL: nothing to say
	uint64_t up, up_hi, down, down_hi;	// hertz, 0: none; _hi: the other end of a passband
	uint16_t tone, arm;		// tenths of a hertz; arm: one that has to be sent first
	int8_t inv;			// it turns the sideband over: 1; it doesn't: 0; -1: not said
} sat_mode_t;
typedef struct {
	const char *id, *full, *also, *note;	// (all but id can be NULL)
	uint32_t norad;			// its catalog number; 0: none yet
	uint16_t first, n;		// its modes
} sat_known_t;

// A satellite goes by a number that stays its own: its place in the list, or SATS_OTHER and its catalog number for one that
// isn't in the list and that there are elements of
#define SATS_OTHER 1000
#define SATS_SETS 400			// sets of elements that are kept
#define SATS_NAME 24
typedef struct {
	char name[SATS_NAME + 1];
	const sat_known_t *k;		// NULL: not in the list
	uint32_t norad;
	bool has;			// there are elements for it,
	uint32_t epoch;			// ... of this moment: seconds since 1970
} sat_t;
int sats_known(void);			// how many are in the list
const char *sats_as_of(void);		// ... and of what day it is
int sats_others(int *out, int max);	// the ones that aren't
bool sats_get(int sat, sat_t *s);
int sats_of(uint32_t norad);		// -1: nobody knows it
int sats_named(const char *id);
int sats_modes(int sat, sat_mode_t *m, int max);
bool sats_lines(int sat, char l1[70], char l2[70]);
bool sats_rec(int sat, sat_rec_t *r);	// false: no elements, or not ones that can be

// ---- Elements -----------------------------------------------------------------------------------------------------
typedef struct {
	int sets, changed;		// good ones in the text, and how many of them were news
	int refused;			// two lines that aren't elements after all
	int ahead;			// dated after now
	int left;			// no room for them
} sats_fed_t;
// A text comes in, in pieces of any size, from any task. NULL: no memory
typedef struct sats_feed sats_feed_t;
sats_feed_t *sats_feed(void);
void sats_feed_add(sats_feed_t *f, const char *b, size_t n);
void sats_feed_end(sats_feed_t *f, sats_fed_t *r);	// what it brought is among the others now. f is gone. r NULL: it doesn't count

enum { SATS_READY, SATS_READING, SATS_FAILED };	// the ones kept are being read, or a file on the card is; they can't be written down
typedef struct {
	uint8_t state;
	int sets;
	uint32_t newest;		// the newest one's moment: seconds since 1970, 0: none
	uint32_t serial;		// moves when any of them has changed
	uint8_t card;			// how the last look at the card went: SATS_CARD_*
	char file[40];			// the last file that was read there,
	sats_fed_t fed;			// ... and what it brought
} sats_state_t;
enum { SATS_CARD_NONE, SATS_CARD_LOOKING, SATS_CARD_EMPTY, SATS_CARD_OLD, SATS_CARD_READ, SATS_CARD_NO_CARD };
void sats_state(sats_state_t *s);
void sats_look(void);			// at the card again: a file there that was read before isn't read twice

// ---- Passes -------------------------------------------------------------------------------------------------------
// Where they are for, and how high one has to get to count. They are worked out again when that has moved a kilometer or so
void sats_from(double lat, double lon, double alt_m, int low);
void sats_nowhere(void);		// ... that isn't known
bool sats_place(sat_place_t *p);
double sats_now(void);			// seconds since 1970; 0: the time isn't known
enum { SN_WORKING, SN_PASS, SN_NONE, SN_NO_SET, SN_BAD_SET, SN_HIGH, SN_NOWHERE, SN_NO_TIME };
#define SATS_DAY_S 86400.0
int sats_next(int sat, sat_pass_t *p);	// its next in a day, the one under way among them
int sats_waiting(void);			// how many have been asked for and aren't there yet
#define SATS_PASSES 12
int sats_passes(int sat, sat_pass_t *p, int max, bool *all);	// the next two days', of one satellite at a time. all: that is all of them

void sats_start(void (*poke)(void));	// once: poke has the files' task look here
bool sats_work(void);			// that task's: a piece of what there is to do. False: nothing is
#ifndef ESP_PLATFORM
void sats_forget_all_of_it(void);	// for the tests: as if it had just been switched on
#endif

#endif
