// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The 3D sea floor as one of the map's layers (map.c): what its page (sea3d.h) needs of the radio. The map's files on the card
// (squares.h) are opened when it is first looked at and its memory taken, some 20 MB; the squares are read as they come into view, by
// a task of their own; the second core draws half of each picture; and where you are and where you've been come from the navigation.
#ifndef DEEP_H
#define DEEP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { DEEP_OFF, DEEP_OPENING, DEEP_ON, DEEP_FAILED };
void deep_look(const char *root);	// what card is in: its folder, or NULL for none. From any task
bool deep_there(void);			// it has such a map
const char *deep_info(void);		// ... and what it is called, or ""
int deep_state(void);
const char *deep_why(void);		// what was the matter, in a line
void deep_open(void);			// its page is up: from here on it is DEEP_OPENING, and then one of the last two
void deep_close(void);			// its memory is wanted by something else. It is given back in a moment (deep_state: DEEP_OFF by then)
void deep_poll(void);			// from the main loop: it is closed when its page hasn't been up for a while
// On the screens' task, each time round while its page is up: what has been read is handed over and more is asked for, and what the
// GPS says goes on the map
void deep_tick(void);
void deep_show(void);			// its page has come up again: the track may have changed meanwhile
// Where it is looked at from is the flat map's place and scale, and back: metres of ground to a dot of the screen. go false: that place
// isn't on this map
bool deep_go(int32_t lat, int32_t lon, float m_per_dot, bool follow);
bool deep_at(int32_t *lat, int32_t *lon, float *m_per_dot, bool *follow);
bool deep_covers(int32_t lat, int32_t lon);	// that place is on the map that is on the card. Without opening it: whether anybody has measured there isn't known
// What the flat map (map.c) draws over the 3D one, and what it asks of it: sea3d.h's functions, for places as the rest of the radio has them
bool deep_spot(int32_t lat, int32_t lon, float *x, float *y);	// that place, metres from the scene's middle. False: it is off the map
bool deep_glass(int32_t lat, int32_t lon, float *x, float *y, bool *behind);
void deep_stalk(int32_t lat, int32_t lon, uint16_t c);
void deep_leg(const int32_t from[2], const int32_t to[2], bool dashed, uint16_t c);	// latitude, longitude; from NULL: from you
void deep_depth(int32_t lat, int32_t lon, char *b, size_t n);
void deep_near(int32_t lat, int32_t lon);
void deep_see(const int32_t a[2], const int32_t b[2]);
void deep_spot_card(int32_t lat, int32_t lon, const char *name);	// sea3d_pick
void deep_follow(void);				// it goes after you from now on, if there is a fix
#endif
