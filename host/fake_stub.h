// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The made-up DM-32UV's program memory (fake_dm32.c), and what writes it: Tropo's side of stub entry (its docs/spec/stub-entry.md), the
// small program that is let in there (RadioFoundry's stub/stubtool.py has its frames), and the start of whatever is in the memory then
#ifndef FAKE_STUB_H
#define FAKE_STUB_H

#include <stdbool.h>
#include <stdint.h>

#define FS_FLASH	0x100000u
#define FS_APP		0xC000u		// what starts the radio is below,
#define FS_CODEC	0xE8000u	// ... and the codec from there on
typedef struct {
	uint8_t flash[FS_FLASH];
	bool none;			// its Tropo has no way in
	bool in;			// the small program runs
	uint32_t load, room;		// where the radio has room for it
	int busy;			// so many times it says that it is on the air
	bool drops;			// it goes on the air just as it was to let it in: it stays Tropo
	uint8_t id;			// its memory's; 0xFF, 1: it doesn't answer, with all ones or all noughts
	int hz_off;			// its timer runs that much faster than it says, in a thousand
	// going wrong: of a thousand frames so many are lost or spoilt, each way
	int lost, spoilt;
	int bad_writes;			// so many don't keep what they are given
	uint8_t no;			// each write is answered so
	bool echo;			// the cable sends back what goes down it
	bool deaf;			// the cable is out at the radio's end
	void (*asked)(uint8_t op, uint32_t at);	// before each request of the small program's
	int start_ms;			// how long it takes to start
	bool dark;			// ... and it doesn't come up
	// its maker's loader: it was switched on with PTT and the key below it held
	bool loader;
	const char *who;		// what it says it is, NULL a DM-32UV
	int knocks;			// it says so many times too many that it is there, late
	bool nags;			// a piece that doesn't come in one go: it says that it hasn't it, and otherwise nothing
	uint32_t wipe_ms;		// how long it wipes its memory for
	bool shut;			// it takes no block, whatever it is
	int twice;			// one that it has already: 0 it says yes and leaves it, 1 it says no, 2 it takes it for the next one
	void (*hears)(int step, uint32_t block);	// before each thing it is told
	int wiped, blocks, naks;	// seen: how often it was wiped, blocks it took and didn't
	// seen
	bool wrong;			// something was asked that mustn't be: a write outside of the application, or it was told of another radio
	bool hasty;			// ... or too soon: a write before it was told which radio it is, a start without all that has to be done before it
	int writes, sums, starts, entered;
	bool dead;			// what is in its memory doesn't start
} fake_stub_t;
extern fake_stub_t FS;

void fake_stub_reset(void);		// a radio with a Tropo in it (FK.git's)
// An image as a release has it: that long, its commit in it
void fake_stub_image(uint8_t *img, uint32_t n, const char *git, uint32_t seed);
bool fake_stub_whole(void);		// what starts the radio, and its codec, are as they were
const uint8_t *fake_maker_file(unsigned tag, uint32_t seed, uint32_t *n);	// its maker's firmware file, made up, and known from then on (hrc_also)
uint32_t fake_codec(uint8_t *out, unsigned tag, uint32_t seed);	// a codec as it goes behind Tropo, made up: its length
const char *fake_stub_codec(void);	// what the radio says of its own: "dm32-049", "absent"
bool fake_loader_whole(void);		// ... what starts it alone
void fake_loader_on(void);		// it is switched off, and on again in its update mode
int fake_stub_enter(const uint8_t *q, int n, uint8_t *r);	// DL_STUB's request; its answer
bool fake_stub_feed(const uint8_t *b, int n);	// what comes down the cable. False: it isn't there, it is Tropo's
void fake_stub_time(void);
void fake_say(const uint8_t *b, int n);	// (fake_dm32.c: bytes that go up the cable)

#endif
