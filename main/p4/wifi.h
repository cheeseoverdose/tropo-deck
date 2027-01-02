// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The P4's Wi-Fi: off, on a network that is there already (for the web browser and the time), or a hotspot of its own that
// a phone joins (for the phone app, phone.c). One at a time. What was chosen is kept, but for the hotspot, which is only
// ever on because somebody has just turned it on; the networks it has been on are kept with their passwords, and it goes
// back to them by itself. A task of its own does it: the Wi-Fi is a second chip's, which takes seconds to start
#ifndef WIFI_H
#define WIFI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { NET_OFF, NET_WIFI, NET_HOTSPOT };
enum {
	NS_OFF,
	NS_STARTING,		// the chip is being started
	NS_LOOKING,		// for a network it knows
	NS_JOINING,
	NS_ON,			// on it, with an address; or the hotspot is up
	NS_NONE,		// none that it knows is near. It looks again by itself
	NS_FAILED,		// why says what is the matter
	NS_STOPPING,
};
typedef struct {
	uint8_t mode, state;	// NET_*, what was chosen last; NS_*, how that stands
	int8_t rssi;		// how well it hears the one it is on, dBm; 0: not known
	char ssid[33];		// the one it is on, or joins
	char ip[16];
	char why[72];		// what went wrong last, "" when nothing has
	bool looking;		// the networks around are being looked for
	uint32_t serial;	// moves with the list of them
} net_view_t;
void net_view(net_view_t *v);
bool net_up(void);		// on somebody's network, with an address: what is beyond it can be reached

void net_mode(int mode);	// NET_*, from the screens
void net_boot(void);		// once, when the screens are up: back to what was chosen
void net_poll(void);		// from the main loop
void net_use(void);		// it is being used now, so it isn't put to rest while the screen is off

// The time from one of the internet's clocks by itself, to some hundredths of a second, with nothing in it of the GPS: what it said last, and hw_ms() then.
// False: none has said anything since the P4 was switched on. net_clock_ask: one is asked again now, if the P4 is on a network
bool net_clock(uint64_t *unix_ms, uint32_t *at);
void net_clock_ask(void);
uint32_t net_clock_took(void);	// how long that answer took to come, ms: it is right to within half of that

#define NET_KEEP 8		// networks kept
typedef struct {
	char ssid[33];
	int8_t rssi;		// 0: not heard at the last look
	uint8_t auth;		// WA_* (p4.h)
	bool kept;		// its password is known
} net_seen_t;
int net_list(net_seen_t *n, int max);	// heard at the last look, the strongest first, then those kept that weren't
void net_look(void);		// look again
void net_join(const char *ssid, const char *pw);	// pw NULL: the one that is kept. "": none is needed
void net_leave(void);		// ... and don't go back to it by itself until it is asked for, or the P4 has been off
void net_forget(const char *ssid);
bool net_by_itself(void);	// it goes to the networks it knows when it finds one
void net_set_by_itself(bool on);
const char *net_hotspot_pw(void);	// eight figures, made up the first time
void net_hotspot(bool on);	// the hotspot, and back to what was chosen before it
void net_page_left(void);	// a page of it was left: a hotspot that couldn't be started isn't wanted any more
uint32_t net_hotspot_left(void);	// seconds until it goes off for want of anybody using it

void scr_wifi_open(void);
void net_line(char *b, size_t n);	// how it stands, for a row that opens that page
// phone.c: the hotspot's part of that page, and what is shown when the chip doesn't answer (again: the id of its button)
void phone_hotspot(const net_view_t *v);
void phone_failed(const char *why, int again);

#endif
