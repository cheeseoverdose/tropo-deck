// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Photos as WebP: at the few thousand bytes that data through a DM-32UV has room for, a JPEG is hardly a picture any more, and a WebP
// is. Tropo Pi's photos come as this and it takes them as this. libwebp does the work (components_p4/webp); nothing here knows of the
// screen or the card, and all of it runs in the host tests
#ifndef WEBP_H
#define WEBP_H

#include "picture.h"

// What a file's first bytes say: it is a WebP, so big. False: it isn't, or isn't one that can be read
#define WEBP_HEAD 30
bool webp_head(const uint8_t *b, size_t n, int *w, int *h);
// Where in the file its EXIF is (what a JPEG has after "Exif\0\0"), and its bytes. False: it has none
bool webp_exif(pic_read_t read, void *ctx, uint32_t *at, uint32_t *n);
// The picture at up to PIC_TO_MAX sizes, as pic_draw. b: all of the file
bool webp_draw(const uint8_t *b, size_t n, const pic_to_t *to, int nto);

// A picture packed: rows of red, green, blue bytes, w of them each. quality 0 to 100; hard: takes its time over it (on three
// photos, with a computer: 10 to 50 % longer, and 3 to 10 % smaller). exif: what goes with it, or NULL. From malloc, *n bytes; NULL: no memory
uint8_t *webp_pack(const uint8_t *rgb, int w, int h, int quality, bool hard, const uint8_t *exif, size_t nexif, size_t *n);

#endif
