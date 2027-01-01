// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What the T-Deck's side of the cable (../main/scr_tablet.c) has from the firmware's own start-up (../main/app_main.c, ../main/cable_usb.c), on a
// computer: there is one task, so what is to be done on the screens' is done at once
#include "cable.h"
#include "deck.h"
#include <stdlib.h>

const char *board_build(void) { const char *b = getenv("SIM_BUILD"); return b ? b : "test"; }
void deck_on_ui(void (*fn)(void *arg), void *arg) { fn(arg); }
