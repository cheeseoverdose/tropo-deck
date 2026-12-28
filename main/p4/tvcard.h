// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Test pictures for slow scan TV, as Tropo Pi has them: to see what a picture comes out like at the other end, without a photo
#ifndef TVCARD_H
#define TVCARD_H

#include <stdint.h>

enum { TC_NONE, TC_BARS, TC_GRAYS, TC_GRID, TC_CARD, TC_ALL };
extern const char *const tv_card_name[TC_ALL];
// One of them, w x h of it, three bytes to a dot: with whose it is on it, and when
void tv_card(uint8_t *rgb, int w, int h, int card, const char *call, const char *when);

#endif
