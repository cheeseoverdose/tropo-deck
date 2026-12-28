// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The radio on a Wi-Fi that is there already: for Tropo Chat (chat.h), and for the time where the GPS hasn't given it. It is off
// until somebody turns it on, and stays as it was left. The networks it has been on are kept with their passwords, and it goes
// back to them by itself. The phone app's Wi-Fi is the radio's own (web.h) and another thing: the chip does one or the other, so
// it is lent to that while its page is up (net_lend). A task of its own does all of it, as starting and stopping take a while
#ifndef NET_H
#define NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	NS_OFF,
	NS_STARTING,
	NS_LOOKING,		// for a network it knows
	NS_JOINING,
	NS_ON,			// on it, with an address
	NS_NONE,		// none that it knows is near. It looks again by itself
	NS_FAILED,		// the chip didn't start: why says so
};
typedef struct {
	bool on;		// it is turned on (whatever it is lent to)
	uint8_t state;		// NS_*
	int8_t rssi;		// how well it hears the one it is on, dBm; 0: not known
	char ssid[33];		// the one it is on, or joins
	char ip[16];
	char why[64];		// what went wrong last, in the screens' letters; "" when nothing has
	bool looking;		// the networks around are being looked for
	uint32_t serial;	// moves with the list of them
} net_view_t;
void net_view(net_view_t *v);
bool net_up(void);		// on somebody's network, with an address
void net_line(char *b, size_t n);	// how it stands in a few words, 24 letters at most: "On Hill Road", "Off"

void net_boot(void);		// once, at the start: back to how it was left
void net_poll(void);		// from the main loop
void net_set(bool on);
void net_shown(bool on);	// its page is up: it looks for networks more often

#define NET_KEEP 8		// networks kept
typedef struct {
	char ssid[33];
	int8_t rssi;		// 0: not heard at the last look
	uint8_t auth;		// WA_*
	bool kept;		// its password is known
} net_seen_t;
#define NET_LIST (24 + NET_KEEP)
int net_list(net_seen_t *n, int max);	// heard at the last look, the strongest first, then those kept that weren't
void net_look(void);		// look again
void net_join(const char *ssid, const char *pw);	// pw NULL: the one that is kept. "": none is needed. Turns it on too
void net_keep(const char *ssid, const char *pw);	// known from now on, and gone to when it is near. Turns it on too
void net_forget(const char *ssid);
bool net_pw_ok(const char *pw);	// one that a network can have: 8 to 63 characters

// The chip lent to the phone app: it leaves the network it is on, and goes back to it afterwards
void net_lend(bool yes);
bool net_let_go(void);		// nothing of it is running any more: the phone app's may start
void net_peek(void);		// ... but first, if it never has, it looks at what is around, off or on: for a page there to pick from

// ---- The chip's side (net_sta.c; on a computer host/net_host.c), for net.c's own task ------------------------------------------
enum { WA_OPEN, WA_OPEN_SAFE, WA_WPA2, WA_WPA3, WA_OLD, WA_COMPANY };	// how one is protected: not at all; no password, but
						// private (OWE); WPA2; WPA3; WEP or the first WPA; a user name for each
typedef struct {
	char ssid[33];
	int8_t rssi;
	uint8_t auth;			// WA_*
} wifi_net_t;
bool hw_sta_start(void);
void hw_sta_stop(void);
void hw_sta_look(void);			// begins to look for networks
int hw_sta_nets(wifi_net_t *n, int max);	// those it found. Below 0: it is looking still
void hw_sta_join(const char *ssid, const char *pw);	// begins to. pw "": it has none
void hw_sta_leave(void);
enum { WS_OFF, WS_JOINING, WS_ON, WS_WRONG, WS_GONE, WS_REFUSED, WS_NO_ADDRESS };	// WS_WRONG: the password; WS_GONE: it isn't heard
typedef struct {
	uint8_t state;			// WS_*
	int8_t rssi;
	char ip[16];
} hw_sta_t;
void hw_sta_state(hw_sta_t *s);
bool hw_net_time(uint64_t *unix_ms);	// the time, from the network. Waits for it, some seconds at most

#endif
