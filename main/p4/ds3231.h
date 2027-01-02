// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A better clock for the T-Display P4: a DS3231 plugged into a socket beside the expansion header (docs/t-display-p4.md, A
// better clock). It keeps the time with the P4 off, on a coin cell of its own, and loses or gains a fifth of a second in a
// day (a little over two, the cheaper kind of it) where the P4's own clock chip may lose two seconds: Star fix goes by it when the
// internet's clock isn't to be had (starscr.c). Its wires are worked by hand, as the keyboard board's are, and on the first
// socket they are the keyboard's own (kbd.h). Nothing of the P4 is in here, so it is tried on a computer against a made-up
// one (host/test_ds3231.c); hw_p4_kb.c has the pins and the task.
//
// The chip counts whole seconds, and a fix wants the time to a hundredth of one. So its time is taken as one of its
// seconds begins: it is asked every few milliseconds until its seconds change, and that moment is kept (the P4's own
// clock carries on from there for some minutes). And it is set as a second begins: its count starts anew with what is
// written into its seconds, so that is written at that moment, and looked at afterwards.
#ifndef DS3231_H
#define DS3231_H

#include "kbd.h"

typedef struct {
	const kb_wires_t *w;
	hw_fine_t said;			// what the rest of the P4 is told of it (p4.h)
	uint8_t st;
	uint8_t misses;			// how often in a row it hasn't answered
	uint8_t tries;			// ... or hasn't said what it was set to
	bool kept;			// it says that it has kept the time
	bool moved;			// its seconds have been seen to change, since they are watched
	bool want;			// it is to be set: the time was want_ms ...
	uint64_t want_ms;
	uint32_t want_at;		// ... at this hw_ms()
	int16_t last;			// its seconds at the last look. Below 0: they haven't been looked at yet
	uint32_t last_ms;		// ... which was then,
	uint32_t since_ms;		// ... and the first of these looks
	uint32_t due_ms;		// when it is looked for, or watched, next
	uint32_t seen_ms;		// when it was last asked whether it is still there
	uint64_t told_ms;		// a setting that is being looked at: what it was told ...
	uint32_t told_at;		// ... and when that second began
} ds_t;

void ds_start(ds_t *d, const kb_wires_t *w);
bool ds_there(const kb_wires_t *w);	// one answers on these wires: asked once
// It is to be set: unix_ms was the time at hw_ms() == at. Done within a second or two, when said.sets counts. Nothing: none is there
void ds_set(ds_t *d, uint64_t unix_ms, uint32_t at);
// Every few milliseconds, from the task that has the wires. ms: hw_ms() now. calm: this task may be held for 25 ms, which setting it
// takes, once. True: what it says of itself (said) has changed
bool ds_poll(ds_t *d, uint32_t ms, bool calm);

#endif
