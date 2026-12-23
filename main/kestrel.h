// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// A Kestrel DROP over Bluetooth on the T-Deck (docs/bluetooth.md): its temperature, humidity and pressure become
// the radio's own weather (the Weather page, and the position beacon when that is wanted), exactly as a Kestrel
// bridged to a DM-32UV by Tropo Pi does. kestrel.c keeps what it gave and what the user set; the Bluetooth stack's
// side (kestrel_nimble.c on the T-Deck, a stand-in on the computer) finds it, connects, reads it every 15 seconds
// and calls the kesc_ functions. Nothing is ever written to the Kestrel. This is the only Bluetooth device the
// radio talks to.
#ifndef KESTREL_H
#define KESTREL_H

#include "hw.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "kestrel_parse.h"

// What the connection is doing
enum { KS_OFF, KS_NONE, KS_LOOKING, KS_CONNECTING, KS_SETUP, KS_READY };

typedef struct {
	bool on, known;
	uint8_t addr[6], addr_type;
	char name[24];
} kes_dev_t;

typedef struct {
	uint8_t state;		// KS_*
	bool failed;		// Bluetooth didn't start: text says why
	char text[56];
	int8_t rssi;
	uint32_t ms;		// when it was last read (hw_ms), 0 never
} kes_status_t;

#define KES_FOUND 16
typedef struct {
	uint8_t addr[6], addr_type;
	char name[32];
	int8_t rssi;
	bool kestrel;		// it looks like a Kestrel DROP
	uint32_t ms;
} kes_found_t;

// ---- For the screens ----------------------------------------------------------------------------------------------
void kestrel_init(void);		// the stored settings; Bluetooth itself starts when the Kestrel is first wanted
bool kestrel_available(void);		// false: Bluetooth was tried and didn't start
void kestrel_dev(kes_dev_t *out);
void kestrel_status(kes_status_t *out);
void kestrel_set_on(bool on);		// on with no Kestrel chosen: the first one heard is taken
void kestrel_forget(void);
void kestrel_find(bool on);		// the Find list: look for every device about
int kestrel_found(kes_found_t *out, int max);	// heard in the last half minute: Kestrels first, then the strongest
void kestrel_take(const kes_found_t *f);
bool kestrel_reading(bl_kestrel_t *out, uint32_t *ms);	// the last reading and when; false: none yet
// The weather in this radio's APRS position beacons, while there is a reading under ten minutes old
bool kestrel_send_wx(void);
void kestrel_set_send_wx(bool on);

// ---- For the stack side -------------------------------------------------------------------------------------------
typedef struct {
	bool find;
	kes_dev_t dev;
	bool forget;		// drop the connection: the device was forgotten or another taken
} kesc_wants_t;
void kesc_wants(kesc_wants_t *w);	// takes the one-shot request
void kesc_state(uint8_t state, const char *text);
void kesc_heard(const uint8_t addr[6], uint8_t type, int8_t rssi, const bl_adv_t *adv);
void kesc_reading(const bl_kestrel_t *k);

// The stack (kestrel_nimble.c on the T-Deck, a stand-in on the computer)
bool kestrel_stack_start(void);
// It didn't start after all: the T-Display P4's Bluetooth is in another chip, which is only known not to answer some
// seconds after kestrel_stack_start has said yes. It is tried again the next time it is needed
void kesc_failed(const char *why);
#if KD_TDP4
// Bluetooth off again a minute after the last thing that needed it: on the T-Display P4 it is a chip of its own that is
// kept on for it. From the screens' loop
void kestrel_rest(void);
void kestrel_stack_stop(void);
#endif

#endif
