// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The Kestrel's Bluetooth stack on a computer: there is none. Tests call the kesc_ functions as the stack would
#include "kestrel.h"

bool sim_bt_ok = true;
bool kestrel_stack_start(void) { return sim_bt_ok; }
