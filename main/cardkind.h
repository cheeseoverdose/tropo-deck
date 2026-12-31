// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// A microSD card that answers and can't be used: what it is, in a few words for the screen, so whoever has it knows what to do about it
#ifndef CARDKIND_H
#define CARDKIND_H

#include <stdbool.h>
#include <stdint.h>

// read: the card's sector, 512 bytes; false when it can't be read. sectors: how many it has
const char *card_kind(bool (*read)(void *ctx, uint32_t sector, uint8_t *b), void *ctx, uint32_t sectors);

#endif
