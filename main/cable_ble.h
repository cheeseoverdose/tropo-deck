// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The cable's requests without the cable: a tablet that is near asks them by Bluetooth (docs/cable.md, "By Bluetooth"). One
// tablet at a time, and only one that was let in: it pairs once, with six digits that are on this radio's screen while its
// Bluetooth page is open, or that the tablet reads down the cable. From then on it comes and goes by itself. A T-Beam Supreme, which is a
// tablet's radio first of all, has it on from the start; a T-Deck once somebody turns it on.
#ifndef CABLE_BLE_H
#define CABLE_BLE_H

#include <stdbool.h>
#include <stdint.h>

#define BLE_TABLETS 4		// so many are remembered; the next one takes the oldest's place

typedef struct {
	bool on;		// switched on (kept)
	bool up;		// ... and it runs
	bool crashed;		// ... or it doesn't, as the radio crashed twice with it: cable_ble_set(true) tries it again
	bool failed;		// ... or it didn't start, and won't before the radio does
	bool there;		// a tablet is connected, and may ask
	bool open;		// a tablet may pair now, with the code
	uint8_t paired;		// how many are remembered
	char name[24];		// what it is called on the tablet: "Tropo T-Beam 1A2B", "Tropo T-Deck 1A2B"
	char addr[18];		// "AA:BB:CC:DD:EE:FF" ("" until it runs)
	char code[7];		// six digits; "" while none may pair
	uint8_t left_s;		// ... and for how many seconds more one may
} ble_view_t;

void cable_ble_start(void);		// at the start-up, once a tablet's requests can be answered: on, if it was left on
void cable_ble_set(bool on);
void cable_ble_open(bool open);		// a tablet may pair for two minutes from now on; or no more
void cable_ble_forget(void);		// every tablet: each has to pair again
void cable_ble_view(ble_view_t *v);

#endif
