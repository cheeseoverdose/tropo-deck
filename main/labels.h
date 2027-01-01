// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The names that are written over the map, off the card: maps/names.tnm (tools/names/make_names.py, which says how it is laid out). The maps
// are pictures, and a zoom or two out of their own the words in them are too small for this screen; the aerial photos have none at all.
// Here they come out of the file, the ones that matter most first; scr_map.c finds them a place and writes them
#ifndef LABELS_H
#define LABELS_H

#include <stdbool.h>
#include <stdint.h>

enum { LB_TOWN, LB_HILL, LB_WATER, LB_LAND, LB_HUT, LB_PARK, LB_KINDS };
typedef struct {
	double x, y;			// world pixels at the zoom that was asked for
	uint8_t kind, from;		// LB_*; the zoom that it is shown from
	uint8_t len;
	const char *text;		// not ended by a 0. Latin-1, and 0x80 to 0x89 for a e i o u A E I O U with macrons
} label_t;

bool labels_open(const char *card_root);	// true: there are some
bool labels_there(void);
// Those in that box at that zoom (world pixels), by the zoom they are shown from, until fn says that it is enough
void labels_each(int zoom, double x0, double y0, double x1, double y1, bool (*fn)(const label_t *l, void *ctx), void *ctx);

#endif
