// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The simulator's apps on the Wi-Fi (../main/p4/kiss.h): as many as a scene says, and nothing of the real network (test_kiss.c has that)
#include "../main/p4/kiss.h"
#include <string.h>

uint16_t kiss_port = KISS_PORT;
int sim_kiss_apps;			// they are connected, if they can be
int sim_kiss_heard;			// frames that they have been given
bool (*sim_kiss_out)(const uint8_t *f, int n);	// what one of them sends goes here
static bool on;
void kiss_want(bool y, bool (*out)(const uint8_t *f, int n))
{
	on = y;
	sim_kiss_out = out;
	if (!y)
		sim_kiss_apps = 0;
}
bool kiss_up(void) { return on; }
int kiss_count(void) { return on ? sim_kiss_apps : 0; }
void kiss_heard(const uint8_t *f, int n)
{
	(void)f;
	(void)n;
	sim_kiss_heard += kiss_count() > 0;
}
