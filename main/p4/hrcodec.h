// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's DMR voice codec. It is its maker's, and in no build of Tropo: Tropo runs the one that it finds in the radio's memory
// behind itself. What puts Tropo on a radio in its update mode wipes that place as well, so it needs one to put back: out of its maker's
// own firmware file, or what a radio of the owner's had there. After RadioFoundry's tools/hrc7000_codec.py
#ifndef HRCODEC_H
#define HRCODEC_H

#include <stdbool.h>
#include <stdint.h>

#define HRC_MOST	0x18000u	// the room that it has in the radio
#define HRC_FILE_MOST	0x100000u	// no firmware file of theirs is bigger
typedef struct {
	const char *name;
	uint16_t tag;			// which version: what Tropo says it has ("dm32-049")
	uint32_t size;
	uint32_t code_at, code_n, code_run, tables_at, tables_n, tables_run;	// where it is, how much, and where it is to run
	uint16_t fec;			// where one of the things it does begins: in the others that is the same in all of them
	uint16_t moves[3];		// words in it that say where it itself is
	uint8_t sum[32];		// the whole file's SHA-256
} hrc_file_t;
int hrc_files(void);
const hrc_file_t *hrc_file(int i);
extern const hrc_file_t *hrc_also;	// for the tests: one more that is known
const hrc_file_t *hrc_known(const uint8_t *file, uint32_t n);	// which of them it is, NULL none
uint32_t hrc_make(const hrc_file_t *f, const uint8_t *file, uint8_t out[HRC_MOST]);	// the codec as it goes behind Tropo: its length, 0 it isn't in there
bool hrc_right(const uint8_t *b, uint32_t room, uint32_t *n, unsigned *tag);	// is that one, and whole? *n: its length

#endif
