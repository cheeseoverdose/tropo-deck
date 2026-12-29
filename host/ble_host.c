// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The T-Beam Supreme's Bluetooth on a computer: on and off, a code while one may pair, and nobody about, so that its page can be
// drawn and its settings read
#include "cable_ble.h"
#include <stdio.h>
#include <string.h>

ble_view_t sim_ble = { .on = true, .up = true, .name = "Tropo T-Beam 1A2B", .addr = "7C:DF:A1:00:1A:2B" };

void cable_ble_start(void) {}
void cable_ble_set(bool on)
{
	sim_ble.on = sim_ble.up = on;
	sim_ble.crashed = false;
	if (!on)
		sim_ble.there = sim_ble.open = false;
}
void cable_ble_open(bool open) { sim_ble.open = open && sim_ble.on; }
void cable_ble_forget(void)
{
	sim_ble.paired = 0;
	sim_ble.there = false;
}
void cable_ble_view(ble_view_t *v)
{
	*v = sim_ble;
	snprintf(v->code, sizeof(v->code), "%s", v->open ? "048213" : "");
}
