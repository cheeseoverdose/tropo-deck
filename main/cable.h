// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The USB cable to a tablet or a computer (docs/cable.md): Tropo Tab on an Android tablet, Tropo Pi on a Raspberry Pi. A tablet
// asks the same without the cable, by Bluetooth (cable_ble.h).
// They speak to a DM-32UV over its programming cable already, in Tropo's debug link (frames A5 5A, command, number,
// length, payload, CRC), so this radio answers the same: who it is, the GPS track and waypoints (NAV), APRS and packet
// (PKT, APRS, GET_VIEW), the weather sentences a Kestrel sends. Two things differ, as this radio does more by itself:
// it runs the whole link, so messages and files are handed over whole and go at whatever level the other radio takes
// (LINK, operations from 16 up), and its own settings are read and changed (BOARD).
//
// The computer asks and the radio answers; it never sends unasked. This file knows nothing of USB (cable_usb.c does) or of
// Bluetooth (cable_ble.c), so all of it runs in the host tests (host/test_cable.c), and against the tablet's own programs
// (host/cable_sim.c).
#ifndef CABLE_H
#define CABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app.h"

#define CABLE_REQ_MAX	1024u		// a request's payload at most
#define CABLE_REPLY_MAX	1024u		// a reply's, its status byte included
#define CABLE_AWAY_MS	15000u		// a computer that has asked nothing for this long has gone

// The ways in. Each has frames of its own, and gets the answers to them; the callers of these take turns (cable_in, cable_gone)
enum { CABLE_USB, CABLE_BLE, CABLE_WAYS };
typedef void (*cable_write_fn)(const uint8_t *p, size_t n);	// a whole frame, to go out
void cable_init(int way, cable_write_fn write);
// Bytes that came. Frames are answered before it returns; a line beginning with $ is a sentence of a weather meter's
void cable_feed(int way, const uint8_t *p, size_t n);
void cable_unplugged(int way);		// nobody is on that way's other end any more
bool cable_there(void);			// a computer is, and has asked something within CABLE_AWAY_MS
bool cable_there_by(int way);		// ... that way
bool cable_spoke(int way);		// one has, since it was plugged in
int cable_held(void);			// what came over the link and waits for it
void cable_log(const char *line);	// a line of the firmware's log, kept for whoever asks (GET_LOG)

// ---- From the link (aprs_svc.c hands on what it is told, the app's lock held) -----------------------------------------
// A message that came whole: texts, files, mail and the rest wait here for the computer. An AX.25 frame: packet radio's
void cable_on_deliver(const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len, uint8_t level,
		      int rssi);
void cable_on_status(int handle, int state, uint32_t done, uint32_t total, uint8_t level);

// ---- What each board has of its own --------------------------------------------------------------------------------
#define BOARD_ID_LEN 12
void board_id(uint8_t out[BOARD_ID_LEN]);	// this radio's own number
const char *board_name(void);			// "T-BEAM-SUPREME": what a program knows it by
const char *board_radio(void);			// "SX1262, 865 MHz": the radio inside, as a person says it
const char *board_build(void);			// this firmware's version
char *board_settings(void);			// its settings, and its state, as JSON: the caller frees them
char *board_status(void);
char *board_settings_put(const char *json);	// changes some: what was refused, as JSON; NULL when it can't be read
void board_host(bool on_battery);		// the other end runs on a battery of its own: go easy on it
void board_say(const char *s);			// a word on its screen for a moment, from the main loop
const char *board_off(void);			// it switches itself off in a second, once this has gone out: how to switch it on again, for a person
bool board_set_ssid(int ssid);			// for the APRS page
bool board_set_freq(uint32_t hz);
bool board_beacon_wx(void);			// the weather meter's readings go in the position beacons
void board_set_beacon_wx(bool on);
bool board_keeps(void);				// what comes over the link is kept for a computer that isn't there at the moment

// The USB socket (cable_usb.c): its driver, the task that listens, and the log, which goes out as text for a person at a
// serial monitor until a program speaks
void cable_usb_start(void);
void cable_usb_poll(void);		// from the main loop, in place of that: it is started once a computer is there
void cable_in(int way, const uint8_t *p, size_t n);	// cable_feed and cable_unplugged, one task at a time
void cable_gone(int way);
bool cable_turns(void);			// before either way in begins: what has them take turns. False: no memory for it

#endif
