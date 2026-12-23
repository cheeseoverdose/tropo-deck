// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The names on the sea floor. The map builder puts them beside its tiles (maps/sea/names.txt: write_names() in
// tools/mappack/sea.py), not in them, and they are written over the map each time it is drawn, in the screen's own
// letters: the same size and as sharp at every zoom. names_place() says where they go, for the T-Deck and the
// T-Display P4 both. A card from before this has its names in the tiles, and no names.txt: there are none here then.
#ifndef NAMES_H
#define NAMES_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	int32_t lat, lon;	// 1e-7 degree
	const char *text;	// a byte a character: Latin-1, and 0x80 to 0x89 for a e i o u A E I O U with macrons.
				// A long one goes on in a new line after a \n
	char kind;		// 'p' a rock, a reef or a pinnacle; 'w' water; 'a' an island, a point, a beach, a town;
				// 'x' an area closed to fishing
	char side;		// how it is held where the topo map had it (hlat, hlon): '<' it ends there, '>' it starts
				// there, '^' it stands on it, 'v' it hangs from it, 'o' its middle is there; 0: the topo
				// map hadn't it, and it goes over its own place (or a rock's beside it)
	int32_t hlat, hlon;
	bool printed;		// the topo map has it too, too small to read at these zooms
	uint8_t rank;		// 0 the best known
	uint8_t zmin, zmax;	// the zooms it is shown at
	uint8_t spot[3];	// where it went last, by each place it is held by (nput_t's by): tried first, so it stays
				// on its side while the map moves
} name_t;

int names_open(const char *sd_root);	// reads the card's: how many there are
int names_n(void);
const name_t *names_at(int i);		// the most important first

typedef struct { int x0, y0, x1, y1; } nbox_t;
typedef struct {
	int zoom;		// of the map
	bool fine;		// pixels so small that the topo map's print can't be read a zoom further in either
	nbox_t view;		// the map's part of the screen
	const nbox_t *taken;	// where no name goes: the buttons, the scale
	int ntaken;
	void (*at)(int32_t lat, int32_t lon, int *x, int *y);	// a place on the screen
	int (*size)(const name_t *n, bool small, int *h);	// its lettering's width and height (small: the smaller
								// letters, for one that has no room otherwise)
	int gap;		// from the middle of a rock's cross to its name
} nview_t;
typedef struct {
	const name_t *n;
	int x, y;		// where it is held
	char from;		// and how (as name_t's side; 0: over it, or a rock's beside it)
	uint8_t by;		// 0: where the topo map had it; 1: the other side of its own place; 2: that place
	bool cross;		// a rock's cross goes there
	int tx, ty, w, h;	// its lettering, from the top left. w 0: there was no room for it
	int8_t side;		// its lines go from the left (-1), or the right (1), or are in the middle
	bool small;
} nput_t;
#define NAMES_SHOWN 64
// Where each goes, the most important first: none over another, nor over another's cross, nor cut by the edge. Zoomed
// well out, where there isn't room for all, a rock gives way to the names before it
int names_place(const nview_t *v, nput_t out[NAMES_SHOWN]);

#endif
