// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The browser's engine as it lies in the P4's flash (browser/pack.py): put where there is room for it, and every address in it
// that depends on where that is made right. Plain C, for the tests too.
#ifndef WEBFIX_H
#define WEBFIX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
	char magic[4];			// "TWEB"
	uint16_t form;			// 2
	uint16_t build;
	uint32_t text, data, zeros;	// how much code and constants there is, what is written, and zeros after that: bytes
	uint32_t entry;			// where in the code its one way in is
	uint32_t fixes;			// the lists of addresses, bytes
	uint32_t fonts;			// after those, what it draws its letters from: bytes
	uint32_t crc;			// of all that follows this
} web_head_t;
#define WEB_PAGE 4096u			// both parts go to the beginning of one

// Is this one, whole? n: how much there is to read there
bool web_whole(const web_head_t *h, size_t n);
// at: the code and what is written have been copied to text and data, which the program will see at text_at and data_at
bool web_fix(const web_head_t *h, uint8_t *text, uint32_t text_at, uint8_t *data, uint32_t data_at);

#endif
