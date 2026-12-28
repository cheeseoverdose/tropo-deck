// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The radio's own Wi-Fi and the pages it serves over it (web.c): the companion app on both boards
// (docs/companion.md), and on the T-Beam its settings page as well. An access point named after the callsign, WPA2
// with the password the radio's screen shows; a phone's captive-portal check opens the page by itself (any name it
// looks up is answered with the radio's address). On only while the radio's Wi-Fi screen is open, and off by itself
// WEB_MIN minutes after the last request.
#ifndef WEB_H
#define WEB_H

#include <stdbool.h>
#include <stdint.h>

#define WEB_IP "192.168.4.1"
#define WEB_MIN 10		// minutes the Wi-Fi stays on after the phone's last request

bool web_start(const char *password);	// eight characters or more. False: the Wi-Fi didn't start
void web_stop(void);
bool web_on(void);
const char *web_ssid(void);
int web_clients(void);			// phones joined now
uint32_t web_left_s(void);		// until it turns itself off; 0: it should be off now
void web_hit(void);			// a request came, or something else uses it: it stays on for WEB_MIN more minutes

#endif
