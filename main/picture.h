// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// JPEG files as the T-Deck reads them, for Tropo Chat's photos (pics.c): how big one is and which way up, and the picture at
// whatever size it is wanted. A file can come from anybody, so nothing in it is taken for granted. Nothing here knows of the
// screen or the card: a file is read through a function. (The T-Display P4's branch has this with more to it: main/p4/picture.h)
#ifndef PICTURE_H
#define PICTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// n bytes of the file from at on, into buf. Returns how many there were
typedef size_t (*pic_read_t)(void *ctx, uint32_t at, uint8_t *buf, size_t n);

#define PIC_SIDE_MAX	8192

typedef struct {
	uint16_t w, h;			// its sides as it is packed, before any turn
	bool plain;			// baseline, one or three colors: a kind pic_draw can unpack
	bool says;			// there is more in it than the picture: when and where it was taken, a small copy ..
	uint8_t turn;			// quarter turns clockwise that make it upright
} pic_info_t;

// False: not a JPEG, or one with no picture in it
bool pic_info(pic_read_t read, void *ctx, pic_info_t *i);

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
