// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The Bluetooth stack (NimBLE), one for both that use it: a tablet that asks this radio without a cable (cable_ble.c), and on the
// T-Deck a Kestrel that it reads (kestrel_nimble.c). The first that needs it starts it, with everything that either of them has to say
// before it runs; it stays up from then on, idle when neither has anything to do. A radio that never uses Bluetooth never spends the
// memory or the battery on it.
#ifndef BT_H
#define BT_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	bool (*before)(void);			// before it runs: services, and how it pairs. False: that failed. May be NULL
	void (*synced)(uint8_t own_type);	// it runs, or runs again after a reset. On the stack's own task, as all of its events are
	void (*reset)(void);			// it fell over, and every connection with it
} bt_use_t;
extern const bt_use_t cable_ble_use;		// cable_ble.c
extern const bt_use_t kestrel_use;		// kestrel_nimble.c, on the T-Deck

bool bt_start(void);				// it runs, or is about to (synced says when); false: it didn't start

#endif
