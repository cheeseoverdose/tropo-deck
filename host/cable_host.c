// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What the cable asks of the board (../main/cable.h), for the tests: settings that are a text, and what was asked kept
#include "cable.h"
#include <stdlib.h>
#include <string.h>

char sim_put[1100];		// the last settings the computer sent
int sim_host = -1;		// ... and what it said of itself
const char *sim_settings = "{\"board\":\"LilyGO T-Beam Supreme\"}";
static bool wx = true;

void board_id(uint8_t out[BOARD_ID_LEN]) { memcpy(out, "TBSUPR\1\2\3\4\5\6", BOARD_ID_LEN); }
const char *board_name(void) { return "T-BEAM-SUPREME"; }
const char *board_radio(void) { return "SX1262, 865 MHz"; }
char *board_settings(void) { return strdup(sim_settings); }
char *board_status(void) { return strdup("{\"battery_pct\":67}"); }
char *board_settings_put(const char *json)
{
	if (json[0] != '{')
		return NULL;
	strncpy(sim_put, json, sizeof(sim_put) - 1);
	return strdup("{\"refused\":[]}");
}
void board_host(bool on_battery) { sim_host = on_battery; }
int sim_asked_off;			// so many times it was to be switched off
const char *board_off(void)
{
	sim_asked_off++;
	return "Press PWR to switch it on again.";
}
bool board_set_ssid(int ssid)
{
	S.ssid = (uint8_t)ssid;
	return true;
}
bool board_set_freq(uint32_t hz)
{
	if (!freq_ok(hz))
		return false;
	S.freq_hz = hz;
	return true;
}
bool board_beacon_wx(void) { return wx; }
#if !KD_TDP4			// (p4_host.c has the T-Display P4's)
const char *board_build(void) { return "test"; }
uint32_t sim_baud;		// what the port can do, if it is one with a speed
uint32_t board_baud(void) { return sim_baud; }
#endif
bool sim_keeps = true;
bool board_keeps(void) { return sim_keeps; }
void board_set_beacon_wx(bool on) { wx = on; }
