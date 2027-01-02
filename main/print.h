// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The topo map's print on a small screen. LINZ's Topo50 is made for paper: its words are grey on the brown of a hillside's shade by the
// time a zoom or two has made them small, and this screen's dots are large. So each square is gone over as it comes off the card: the
// shade of the hills is taken most of the way down, what is darker than the paper round it is made darker still, words before all, and
// streams stay blue. It changes no line and no place. Pure, for the host tests (host/test_print.c)
//
// And the same by night: paper all but black, the bush and the sea a little of their green and blue, and light what was dark on them, as
// light as is good for eyes that are used to the dark. It isn't the picture's negative, in which the hills would be hollows: what is in
// the shade by day is still the darker side
#ifndef PRINT_H
#define PRINT_H

#include <stdint.h>

#define PRINT_SIDE 256
#define PRINT_WORK 7424		// bytes that it works in (begun at an even four): in quick memory where there is some
// idx: which of pal's ncol colors (RGB565) each dot is, PRINT_SIDE x PRINT_SIDE of them; px: how it is shown
// how: by night; and calmer, for a map that is half the size that it was drawn for: its contour lines lie so close then that the finest of
// them are little but noise on this screen. They are made fainter, those least that stand out most, and all else stays
enum { PRINT_NIGHT = 1, PRINT_CALM = 2 };
void print_clear(const uint8_t *idx, const uint16_t *pal, unsigned ncol, uint16_t *px, void *work, int how);
uint16_t print_night(uint16_t c);		// what a square that is all of one color is by night
uint16_t print_dusk(uint16_t c);		// a dot of a photo by night: darker, and its dark parts less so

#endif
