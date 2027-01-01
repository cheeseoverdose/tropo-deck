// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The topo map's print on a small screen. LINZ's Topo50 is made for paper: its words are grey on the brown of a hillside's shade by the
// time a zoom or two has made them small, and this screen's dots are large. So each square is gone over as it comes off the card: the
// shade of the hills is taken most of the way down, what is darker than the paper round it is made darker still, words before all, and
// streams stay blue. It changes no line and no place. Pure, for the host tests (host/test_print.c)
#ifndef PRINT_H
#define PRINT_H

#include <stdint.h>

#define PRINT_SIDE 256
#define PRINT_WORK 4608		// bytes that it works in (begun at an even four): in quick memory where there is some
// idx: which of pal's ncol colors (RGB565) each dot is, PRINT_SIDE x PRINT_SIDE of them; px: how it is shown
void print_clear(const uint8_t *idx, const uint16_t *pal, unsigned ncol, uint16_t *px, void *work);

#endif
