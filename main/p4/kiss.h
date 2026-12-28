// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The radio as a KISS TNC for apps on the P4's Wi-Fi (APRSdroid, PinPoint, YAAC, Xastir ..: "KISS over TCP"), as Tropo Pi has it: each of
// them gets every frame that is heard, and theirs go out through the radio like ours. A task of its own has the connections
#ifndef KISS_H
#define KISS_H

#include <stdbool.h>
#include <stdint.h>

#define KISS_PORT	8001
#define KISS_APPS	4		// at once
#define KISS_LEAST	15		// a frame: two callsigns and what it is,
#define KISS_FRAME	328		// ... and what the radio takes at the most (DM_PKT_FRAME)

// Whether apps can connect. From the screens' task, as often as you like: it sees to it that it becomes so. out: one of theirs, for the air:
// from the task here. False: there is no room for it, and it is let go
void kiss_want(bool on, bool (*out)(const uint8_t *f, int n));
bool kiss_up(void);			// they can
extern uint16_t kiss_port;		// KISS_PORT (the tests have others)
int kiss_count(void);			// so many have
void kiss_heard(const uint8_t *f, int n);	// one for all of them, from any task

#endif
