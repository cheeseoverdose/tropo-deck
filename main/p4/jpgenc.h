// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A picture packed as a JPEG: baseline, its color at half the sharpness each way (4:2:0), as every phone and computer
// reads. The ESP32-P4 has a JPEG packer of its own; this one is used instead because the same code packs a photo on
// the radio and in the tests on a computer, where another program can check what came out. A photo of 1280 x 720 is
// some 22,000 small squares to work through: a few tenths of a second.
#ifndef JPGENC_H
#define JPGENC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define JPG_SIDE_MAX 4096

typedef struct {
	int w, h;			// 1 .. JPG_SIDE_MAX
	int quality;			// 1 .. 100, as libjpeg counts it: 85 for a photo to keep, 50 for a small one to send
	bool tight;			// go through the picture twice, and choose the codes by what is in it: some 5 to 10% smaller
	const uint8_t *app1;		// a whole segment to put in front (photo.h's), or NULL
	size_t app1_n;
	// n rows, from row y down, into rgb: red, green, blue, w of them a row, one row straight after the other
	void (*rows)(void *ctx, int y, int n, uint8_t *rgb);
	// the file, a piece at a time. False: no more of it is wanted (a full card), and the packing ends
	bool (*put)(void *ctx, const uint8_t *d, size_t n);
	void *ctx;
} jpg_enc_t;

bool jpg_encode(const jpg_enc_t *e);	// false: no memory, sides it can't do, or put said so

// The same into memory: *out is malloc'd, for the caller to free, and is max bytes at the most (more: false)
bool jpg_encode_mem(jpg_enc_t e, size_t max, uint8_t **out, size_t *out_n);

#endif
