// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The 3D sea floor as one of the map's layers (map.c): what its page (sea3d.h) needs of the radio. The map's files on the card
// (squares.h) are opened when it is first looked at and its memory taken, some 20 MB; the squares are read as they come into view, by
// a task of their own; the second core draws half of each picture; and where you are and where you've been come from the navigation.
#ifndef DEEP_H
#define DEEP_H

#include <stdbool.h>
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
#endif
