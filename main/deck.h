// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Deck as the radio of a tablet with Tropo Tab on it, or of a Pi or a computer with Tropo Pi (cable.h, docs/cable.md):
// what the cable asks of this board is in scr_tablet.c, with the page in Settings.
#ifndef DECK_H
#define DECK_H

#include <stddef.h>

// The settings belong to the screens' task: what reads or changes them for another one is run there, and this returns once it is done
// (app_main.c). Not with the app's lock held
void deck_on_ui(void (*fn)(void *arg), void *arg);

void tablet_poll(void);				// from the main loop
void tablet_line(char *b, size_t n);		// how things stand with it, for a row: "on USB", "by Bluetooth", "3 wait for it"
void scr_tablet_open(void);
void scr_gps_open(void);				// scr_gps.c: where there is a GPS (G.present)

#endif
