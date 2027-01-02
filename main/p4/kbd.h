// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// LilyGO's keyboard board for the T-Display P4 (T-Display-P4-Keyboard), in two parts that have nothing of the P4 in them,
// so they can be tried on a computer (host/test_kb.c). kbd_: what its keys are, and what was typed: the board only says
// that key number 31 went down. kb_: the board itself, down its two wires: an I/O expander, and the chip that reads the
// keys. hw_p4_kb.c has the pins, its light and the task that asks it.
#ifndef KBD_H
#define KBD_H

#include "p4.h"
#include <stdatomic.h>

// ---- What was typed -----------------------------------------------------------------------------------------------
#define KBD_KEYS 68			// numbered from 1, as the board's chip numbers them: ten to a row of its wiring
#define KBD_WAITING 64			// a power of two
typedef struct {
	uint16_t as[KBD_KEYS + 1];	// what each key that is down went down as (it comes up as that too), or 0
	uint8_t mods;			// KB_SHIFT .. that are down now, and KB_CAPS while that is on
	uint8_t rep;			// the key that is being held, which comes again and again; 0: none
	uint32_t rep_ms;
	_Atomic uint8_t contacts;	// KB_DOT .., for the radio's task
	// One task puts them in and another takes them out
	hw_key_t q[KBD_WAITING];
	_Atomic unsigned in, out;
} kbd_t;
void kbd_event(kbd_t *k, int n, bool down, uint32_t ms);	// key n went down, or came up
void kbd_held(kbd_t *k, uint32_t ms);				// every few milliseconds: one that is held comes again
void kbd_all_up(kbd_t *k, uint32_t ms);				// the board is gone, or lost count: none is down any more
bool kbd_next(kbd_t *k, hw_key_t *e);				// the other task's

// ---- The board ----------------------------------------------------------------------------------------------------
// Its two wires, worked by hand: both of the P4's I2C ports have their own chips. up: let go of, a resistor pulls it up
typedef struct {
	void (*sda)(bool up);
	void (*scl)(bool up);
	bool (*sda_up)(void);
	bool (*scl_up)(void);
	bool (*line_up)(void);		// the key chip's own wire. Up: the board is there; down: a key waits, or there is no board
	void (*wait_us)(int us);
	void (*wait_ms)(int ms);	// (others may run meanwhile)
} kb_wires_t;
enum { KB_LED_CAPS = 1, KB_LED_TX = 2, KB_LED_NEWS = 4 };	// its three small lights: green, red, yellow
typedef struct {
	const kb_wires_t *w;
	bool on;			// it is there and has been set up
	bool odd;			// something is there, but not its key chip
	uint8_t out;			// what the expander's first eight pins were last told to be
	uint8_t first, fails, misses;	// how often it was asked at the start; how often in a row it wasn't there, or didn't answer
	uint32_t up_ms, retry_ms, look_ms;
} kb_board_t;
enum { KB_SAME, KB_CAME, KB_WENT };
void kb_start(kb_board_t *b, const kb_wires_t *w);
int kb_poll(kb_board_t *b, kbd_t *k, uint32_t ms);	// every few milliseconds: what was pressed goes to k
bool kb_leds(kb_board_t *b, int leds);			// KB_LED_*: those are on, the others off

// ---- What else may be on its two wires ------------------------------------------------------------------------------
// A chip that isn't the board's, at an address of its own: the clock on the socket beside the header, whose wires these are
// (ds3231.h). n of its registers from reg on, in one go. False: it didn't answer
bool kb_wire_put(const kb_wires_t *w, uint8_t chip, uint8_t reg, const uint8_t *v, int n);
bool kb_wire_get(const kb_wires_t *w, uint8_t chip, uint8_t reg, uint8_t *v, int n);
void kb_wire_clear(const kb_wires_t *w);		// a chip that was cut off in the middle of a byte lets go of the wires

#endif
