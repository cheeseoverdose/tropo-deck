// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// How much of its memory the engine has left (front.c). What a page takes is dozens of times its size in bytes, and there is no more
// to be had than what the P4 handed over: a page that is too long is cut off where it no longer fits, rather than not shown at all.
#ifndef FRONT_ROOM_H
#define FRONT_ROOM_H

#include <stdbool.h>

enum { FULL_TEXT, FULL_BOXES, FULL_PARTS };
bool front_full(int what);	// no more of a page's own text is to be taken in; no more of it laid out; no more pictures and the like fetched
void front_want_room(void);	// what can be given up is to be, at the next turn
void front_cut(void);		// the page that is coming in was cut off
struct nsurl;
void front_own(struct nsurl *url);	// what comes for this address is a page of ours, that says why there is none

struct form_control;
void front_control_gone(const struct form_control *c);	// a page's control is given up: if its choices are being asked for, they aren't any more

#endif
