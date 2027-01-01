// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The LilyGO T3-S3 as a relay (docs/t3-s3-relay.md). What makes it one is in the link (components/tlink/src/tl_relay.c), and for Tropo Chat
// it is a device on two networks at once, its own Wi-Fi and the one there is, with a copy of the board. This is its settings, beside those
// that every radio has (settings_t S) and a T-Beam's screen (tb_settings_t T), and what its screen and pages show of it
#ifndef RELAY_H
#define RELAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app.h"

#define RELAY_NAME "RELAY1"		// what it is called until somebody says otherwise: it needs no callsign (app.h)
#define RELAY_BEACON_MIN 10		// it says that it is there every so many minutes
#define RELAY_IP "192.168.77.1"		// its address on its own Wi-Fi: few homes have that for theirs
#define RELAY_AP_PW 63			// letters of that one's password at most, and
#define RELAY_AP_PW_MIN 8

typedef struct {
	uint16_t version;
	bool passes;			// it passes on what it hears. Off: a plain radio, for a tablet on its cable
	bool placed;			// where it stands is known:
	int32_t lat, lon;		// 1e-7 degrees
	bool ap;			// its own Wi-Fi is on
	char ap_pw[RELAY_AP_PW + 1];	// eight digits, made up at the first start
} relay_cfg_t;
extern relay_cfg_t P;
void relay_load(void);
void relay_save(void);

// ---- Changing one: what the buttons, the page and the cable all use. Each saves it, and does it -------------------------------------
void relay_set_passes(bool on);
bool relay_set_place(const char *text);	// "-37.78701, 175.27930", or "" for nowhere. False: it isn't a place
void relay_place_text(char *b, size_t n);
void relay_set_ap(bool on);
bool relay_set_ap_pw(const char *pw);	// 8 to 63 letters

// ---- The link -------------------------------------------------------------------------------------------------------------------------
void relay_link(void);			// this radio's link is told whether it is a relay (radio_start, and relay_set_passes)
bool relay_light(void);			// something was passed on just now: for the light
typedef struct {
	bool on;			// it passes things on, and the radio does work
	uint32_t all, one, back, lost;	// tl_relay_t's counts, since the start
	tl_relayed_t last;		// the last that was passed on (ms 0: nothing yet)
	bool clash;			// another radio here goes by its name
} relay_view_t;
void relay_view(relay_view_t *v);
int relay_heard(tl_peer_t *p, int max);	// those that it hears by themselves, the last heard first
void relay_who(char *b, size_t n, const tl_relayed_t *r);	// "ZL1ABC-7 > all"

// ---- What it says of itself (aprs_svc.c) ----------------------------------------------------------------------------------------------
void relay_comment(char *b, size_t n);	// its beacon's words, with its battery

// ---- Its Wi-Fi (rl_wifi.c): its own, and beside it the one that net.c looks for ---------------------------------------------------------
void relay_wifi_start(void);		// once, at the start
void relay_wifi_poll(void);		// from the main loop: it is as it is set
bool relay_ap_up(void);
const char *relay_ssid(void);		// "Tropo-RELAY1"
int relay_clients(void);		// how many are on it
void relay_ap_again(void);		// its name or password is another: those on it have to join again
bool relay_wifi_net(void);		// a network for Tropo Chat: either
void relay_chat_start(void);
#ifdef ESP_PLATFORM
bool relay_sta(bool on);		// the chip's other half, for net_sta.c: False: it didn't start
#endif

// ---- Its screen (rl_screens.c) ----------------------------------------------------------------------------------------------------------
void rl_splash(const char *line);
void rl_screens_poll(void);		// from the main loop: its button, and the page it is on

#endif
