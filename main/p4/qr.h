// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// A QR code for a short text, for a phone's camera to read off the screen: version 4 (33 x 33), level L, bytes: 78 at
// the most. All one size keeps this small (host/test_p4.c reads them back)
#ifndef QR_H
#define QR_H

#include <stdbool.h>
#include <stdint.h>

#define QR_N 33
#define QR_MAX 78
// m[y][x]: 1 dark. False: the text is too long
bool qr_make(const char *text, uint8_t m[QR_N][QR_N]);

#endif
