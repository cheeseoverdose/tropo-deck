// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// JPEG files (and WebP ones, to look at) as the T-Display P4 reads and marks them: what a photo says about itself beside the picture (EXIF: when,
// where, whose, which way up, a small copy of itself), and the picture at whatever size it is wanted. A file can come
// from anybody, over the air or on a card, so nothing in it is taken for granted. Nothing here knows of the screen, the
// camera or the card: a file is read through a function, and all of it runs in the host tests (host/test_photo.c).
#ifndef PICTURE_H
#define PICTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// n bytes of the file from at on, into buf. Returns how many there were
typedef size_t (*pic_read_t)(void *ctx, uint32_t at, uint8_t *buf, size_t n);

#define PIC_ALT_NONE	INT16_MIN
#define PIC_WHO		10
#define PIC_SIDE_MAX	8192
#define PIC_THUMB_MAX	40000u

typedef struct {
	uint16_t w, h;			// its sides as it is packed, before any turn
	bool plain;			// baseline, one or three colors: a kind pic_draw can unpack
	bool webp;			// not a JPEG but a WebP (webp.h)
	// when it was taken, by the clock where that was; year 0: it doesn't say
	int16_t year;
	uint8_t mon, day, hour, min, sec;
	int16_t ahead;			// that clock's minutes ahead of UTC, INT16_MIN: it doesn't say
	bool pos;			// where: 1e-7 degree, and metres above the sea or PIC_ALT_NONE
	int32_t lat, lon;
	int16_t alt;
	uint8_t turn;			// quarter turns clockwise that make it upright
	uint32_t turn_at;		// where in the file that is written, to write another over it; 0: nowhere
	bool turn_big;			// ... with its high byte first
	char who[PIC_WHO];		// whose: our own photos have the callsign here
	uint32_t thumb_at, thumb_n;	// the small copy: where in the file, and its bytes (0: none)
} pic_info_t;

// False: neither a JPEG nor a WebP, or one with no picture in it
bool pic_info(pic_read_t read, void *ctx, pic_info_t *i);

// The segment with all that, to go in front of a picture (jpgenc.h), into out. lean: for a copy that goes over the air,
// only when, where and whose (some 250 bytes). thumb: the small copy, or NULL. Returns its bytes, 0: more than max
size_t pic_mark(const pic_info_t *i, bool lean, const uint8_t *thumb, size_t thumb_n, uint8_t *out, size_t max);
#define PIC_MARK_MAX 800u		// what it takes at most, without the small copy
// Where the file has such a segment, and its bytes, marker and all. False: it has none
bool pic_mark_find(pic_read_t read, void *ctx, uint32_t *at, uint32_t *n);
// What that field is set to for a turn (turn_at): two bytes
void pic_turn_bytes(uint8_t turn, bool big, uint8_t out[2]);

// ---- The picture --------------------------------------------------------------------------------------------------
// Where it goes: w x h of it after it has been turned, either as the screen's RGB565 or as red, green, blue bytes. It
// is stretched to that size: pic_fit first, for one that keeps its shape
typedef struct {
	int w, h;
	uint8_t turn;
	uint16_t *px;			// this, stride pixels a row
	int stride;
	uint8_t *rgb;			// ... or this, 3 * w bytes a row
} pic_to_t;
// Whole or nothing (false: a kind it can't unpack, a broken file, no memory); what is in the target then is part of it
bool pic_draw(pic_read_t read, void *ctx, const pic_to_t *to, int n);	// up to PIC_TO_MAX sizes in one reading
#define PIC_TO_MAX 4

// The biggest w x h of its shape, turned, that goes in the room, and no bigger than it is when !grow
void pic_fit(int sw, int sh, uint8_t turn, int room_w, int room_h, bool grow, int *w, int *h);

// The same stretching for a picture that is here already: rows of red, green, blue go in from the top, sw a row
typedef struct pic_scale pic_scale_t;
pic_scale_t *pic_scale_new(int sw, int sh, const pic_to_t *to);
void pic_scale_row(pic_scale_t *s, const uint8_t *rgb);
void pic_scale_free(pic_scale_t *s);

#endif
