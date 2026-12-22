// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The WSPR beacon (docs/wspr.md): when to send, what to send, and its settings. The message is this radio's
// callsign, the locator of where it is and the power it sends with; the radio task sends it (radio.c). Sending only:
// see wspr.h.
#ifndef WSPR_SVC_H
#define WSPR_SVC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint16_t version;
	uint8_t every_min;		// a transmission every 4, 10, 20 or 60 minutes; 0: the beacon is off
	uint16_t audio_hz;		// above the dial frequency: 1400 to 1600
	int8_t power_dbm;		// output power for WSPR, within the board's range
	int16_t drift_hz;		// drift correction: the carrier is moved this much from start to end (-200 to 200)
	char loc[7];			// a locator to use without a GPS fix ("" for none): four or six characters
} wspr_cfg_t;
extern wspr_cfg_t W;

enum { WSPR_ST_OFF, WSPR_ST_WAITING, WSPR_ST_READY, WSPR_ST_SENDING };
typedef struct {
	uint8_t state;			// WSPR_ST_*: off; waiting for its slot; handed to the radio; on the air
	bool once;			// one transmission asked for, in the next slot
	uint32_t next_in_ms;		// until the next transmission starts (valid when waiting or ready)
	uint32_t sent;			// transmissions sent whole since start-up
	char msg[24];			// the message as last built: "ZL1ABC RF72 10"
	char why[48];			// why nothing can go now, or why the last slot was passed up ("" when all is well)
} wspr_state_t;
extern wspr_state_t WS;

#define WSPR_EVERY_N 5
extern const uint8_t wspr_every[WSPR_EVERY_N];	// 0, 4, 10, 20, 60

void wspr_start(void);			// loads the settings
void wspr_save(void);
void wspr_poll(void);			// from the main loop, several times a second
void wspr_once(void);			// one transmission in the next slot, whether the beacon is on or not
void wspr_stop(void);			// what is waiting or going stops; the beacon's setting is left as it is
uint32_t wspr_hz(void);			// the frequency it sends on: the dial frequency and the audio offset
// The locator it would send now: the GPS's when it has a fix, else the one set. False: none. *gps: which
bool wspr_loc_now(char out[7], bool *gps);
// A setting by name ("every", "audio", "power", "drift", "loc") from text; false and why when it can't be
bool wspr_set(const char *key, const char *value, char *why, size_t n);
// The beacon as JSON for the companion page: {"every":10,...}. Returns its length, 0 if it doesn't fit
size_t wspr_json(char *buf, size_t max);

// The beacon's screen, the same rows on both boards (each draws them with its own list): a row's label and value,
// short enough for the T-Beam's display
enum { WSPR_ROW_BEACON, WSPR_ROW_ONCE, WSPR_ROW_STATUS, WSPR_ROW_AUDIO, WSPR_ROW_POWER, WSPR_ROW_DRIFT, WSPR_ROW_LOC,
       WSPR_ROW_SENT, WSPR_ROW_N };
void wspr_row(int i, char *label, size_t ln, char *value, size_t vn);
extern const char *const wspr_every_names[WSPR_EVERY_N];	// for the beacon row's picker
// What a board's editors call when the user is done: ctx is the setting's name for a number or a text
void wspr_ui_pick(int sel, void *ctx);
void wspr_ui_num(int32_t v, void *ctx);
void wspr_ui_text(const char *s, void *ctx);

#endif
