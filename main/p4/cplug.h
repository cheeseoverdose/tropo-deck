// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's codeplug: its channels, zones, contacts and RX group lists, as RadioFoundry's open-firmware codeplug has them (Tropo's
// docs/spec/open-firmware-cps.md). The radio gives and takes it in blocks of 4 KB; an image here is the 34 of those that the editors
// use, one after another. Records are changed one at a time, as Tropo Pi's editor does it (its codeplug_edit.py): of one that is there
// already only what was edited changes, and what points to one that goes is let go of. It knows neither the radio nor the screens
#ifndef CPLUG_H
#define CPLUG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CP_BLOCK	4096u
#define CP_BLOCKS	34
#define CP_SIZE		(CP_BLOCKS * CP_BLOCK)
#define CP_SETTINGS	11		// the block with settings that are the radio's own
uint32_t cp_addr(int block);		// where in the radio's codeplug that block is
int cp_at(uint32_t addr);		// where in an image that address is, or -1
// Of a block an editor writes only a part, and some of that the radio changes by itself as it is used: its VFO, and the channel last
// used in each zone. That doesn't count when two are compared
bool cp_block_differs(const uint8_t a[CP_BLOCK], const uint8_t b[CP_BLOCK], int block);	// one block of each, that one
bool cp_differs(const uint8_t *a, const uint8_t *b, int block);	// ... of two images
bool cp_same(const uint8_t *a, const uint8_t *b);	// in all of them; the radio's own settings among them
bool cp_same_edits(const uint8_t *a, const uint8_t *b);	// ... but for those
uint32_t cp_sum(const uint8_t *img);	// a number that two have in common when cp_same is true, and all but never otherwise
// What the radio should have after a write, from what it has. base: mine is what was made of that one. A channel, a zone, a contact or a
// list that differs from it goes in whole, and so does any other byte that does; everything else stays as the radio has it now, and so
// do its own settings. base NULL: mine goes in whole, as a backup does
void cp_want(uint8_t *want, const uint8_t *has, const uint8_t *base, const uint8_t *mine);
void cp_empty(uint8_t *img);		// one with nothing in it

#define CP_NAME		16
#define CP_CHANNELS	1024
#define CP_ZONES	68
#define CP_IN_ZONE	80
#define CP_CONTACTS	1024
#define CP_LISTS	76
#define CP_IN_LIST	32
#define CP_POWERS	5
#define CP_NO_TONE	0xFFFFu
#define CP_ALL_CALL	0xFFFFFFu
#define CP_TOP_ID	16776415u

typedef struct { char name[9]; uint32_t id; int channels, zones, contacts, lists; } cp_radio_t;
void cp_radio(const uint8_t *img, cp_radio_t *r);	// its name and DMR ID (0 none), and how many it has of each
void cp_radio_put(uint8_t *img, const char *name, uint32_t id);

typedef struct {
	char name[CP_NAME + 1];
	uint32_t rx, tx;		// Hz
	bool dmr, wide, rx_only, skip, vox, dmo, burst;	// skip: in scans. dmo: DMR's direct mode with two slots
	int8_t power;			// 0 to 4; -1 the radio's own setting
	uint16_t tot;			// seconds, 0 none
	uint16_t rx_tone, tx_tone;	// as the radio has them
	uint8_t cc, ts, list;		// ts: 1 or 2. list, contact: 0 none
	uint16_t contact;
} cp_chan_t;
bool cp_chan(const uint8_t *img, int n, cp_chan_t *c);	// n: from 1. False: there is none
int cp_chan_free(const uint8_t *img);			// the first number that has none, 0: there is no room
void cp_chan_new(cp_chan_t *c);				// one with nothing set
const char *cp_chan_wrong(const cp_chan_t *c);		// NULL: the radio can have it so
void cp_chan_put(uint8_t *img, int n, const cp_chan_t *c);
void cp_chan_delete(uint8_t *img, int n);		// out of its zones too

typedef struct { char name[CP_NAME + 1]; uint16_t ch[CP_IN_ZONE]; int n; } cp_zone_t;
bool cp_zone(const uint8_t *img, int slot, cp_zone_t *z);	// slot: from 0
int cp_zone_free(const uint8_t *img);			// -1: there is no room
void cp_zone_put(uint8_t *img, int slot, const cp_zone_t *z);
void cp_zone_delete(uint8_t *img, int slot);
int cp_zone_move(uint8_t *img, int slot, int by);	// it changes places with the one before it or after it. -> its slot

enum { CPC_GROUP, CPC_PRIVATE, CPC_ALL, CPC_N };
typedef struct { char name[CP_NAME + 1]; uint32_t id; uint8_t type, ts; } cp_contact_t;	// ts: 0 the channel's
bool cp_contact(const uint8_t *img, int n, cp_contact_t *c);	// n: from 1
int cp_contact_free(const uint8_t *img);
void cp_contact_put(uint8_t *img, int n, const cp_contact_t *c);
void cp_contact_delete(uint8_t *img, int n);		// out of the lists and the channels too

typedef struct { char name[CP_NAME + 1]; uint16_t c[CP_IN_LIST]; int n; } cp_list_t;
bool cp_list(const uint8_t *img, int n, cp_list_t *g);	// n: from 1
int cp_list_free(const uint8_t *img);
void cp_list_put(uint8_t *img, int n, const cp_list_t *g);
void cp_list_delete(uint8_t *img, int n);		// out of the channels too

// ---- What the fields mean ----
extern const uint16_t cp_ctcss[];	// tenths of Hz
extern const int cp_nctcss;
extern const uint16_t cp_dcs[];		// 23 is D023
extern const int cp_ndcs;
void cp_tone_text(char *b, size_t n, uint16_t w);	// "88.5", "D023N", "" none
bool cp_tone_word(const char *t, uint16_t *w);		// false: the radio has no such tone
bool cp_name(char out[CP_NAME + 1], const char *utf8, int most);	// as the radio can have it: accents left off. False: a sign that it has none for, or nothing
bool cp_sends(uint32_t hz);		// the radio can transmit there
bool cp_ham(uint32_t hz);		// ... in New Zealand's 2 m or 70 cm

typedef struct { int added, changed, gone; } cp_diff_t;
typedef struct { cp_diff_t ch, zone, contact, list; bool radio; int all; } cp_diffs_t;
void cp_diffs(const uint8_t *was, const uint8_t *now, cp_diffs_t *d);	// what was edited

// ---- How a block travels: as an LZ4 block, with its CRC-32 ----
uint32_t cp_crc(const uint8_t *b, uint32_t n);
uint32_t cp_crc_on(uint32_t so_far, const uint8_t *b, uint32_t n);	// ... of what comes after what that is the check of
#define CP_LZ_MOST	(CP_BLOCK + CP_BLOCK / 255 + 16)
int cp_lz_pack(uint8_t *out, const uint8_t block[CP_BLOCK]);	// how long it is, CP_LZ_MOST at the most
bool cp_lz_open(uint8_t block[CP_BLOCK], const uint8_t *b, int n);	// false: damaged

#endif
