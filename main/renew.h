// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// New firmware for this radio from the tablet that it is connected to, by Bluetooth or its cable (docs/cable.md, PROGRAM). The flash has room for two
// programs (partitions.csv): the one that runs, and beside it the one that comes, a piece at a time, while the radio goes on with what it does. Only when
// all of it is there, and the chip has found it whole, does the next start go to that one. It is on trial then: should it crash before it has been found
// good, the chip starts the one before it again. So neither a tablet that goes away in the middle nor firmware that doesn't run leaves a radio without any.
//
// What is kept in the flash beside the programs (settings, who is paired, tracks, messages) isn't touched.
#ifndef RENEW_H
#define RENEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RENEW_ID 8		// of a program: the first bytes of its SHA-256. The same one goes on from where it was left
typedef struct {
	uint32_t room;		// how large one may be. 0: this radio's flash has no room for a second one yet
	uint32_t size, got;	// of the one that is coming, and how much of it is here. 0: none is
	uint8_t id[RENEW_ID];
	uint32_t layout;	// the CRC-32 of the flash's table of its parts: a program that wants another one goes on by the chip's own loader
	bool trial;		// the one that runs hasn't been found good yet
} renew_t;

void renew_init(void);		// at the start, once the settings can be read
void renew_poll(void);		// from the main loop: the screen's word about it, the restart, and the trial's end
void renew_view(renew_t *v);
// Each: NULL when it is done, else why not, for a person
const char *renew_begin(const uint8_t id[RENEW_ID], uint32_t size, uint32_t layout, const char *board);
const char *renew_data(uint32_t at, const uint8_t *p, size_t n);	// what is out of turn is left: .got says where to go on
const char *renew_end(void);	// all of it has been sent: looked at, and the radio restarts in a second
void renew_drop(void);

#endif
