// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The Kestrel's Bluetooth stack on a computer: there is none. Tests call the kesc_ functions as the stack would
#include "kestrel.h"

bool sim_bt_ok = true;
int sim_bt_starts;
bool kestrel_stack_start(void) { sim_bt_starts++; return sim_bt_ok; }
#if KD_TDP4
int sim_bt_stops;
void kestrel_stack_stop(void) { sim_bt_stops++; }
#endif
