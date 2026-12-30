// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// CW (docs/cw.md): real Morse on the air from a radio chip that has no CW mode. Sending is the chip's bare carrier,
// keyed. Receiving is the chip's signal-strength reading, sampled every few milliseconds in a narrow filter: a
// carrier that comes and goes is taken as keying, timed, turned into letters, and logged as key-down and key-up
// events so the companion page (or the T-Deck) can play it as a tone. It hears a carrier, not a pitch: any signal
// in the filter keys it, and it needs the signal well above the noise, where an ear at a CW receiver digs deeper.
//
// This file knows nothing of the chip: the radio task (radio.c) calls it every few milliseconds while CW mode is on.
// While it is, the radio is off the link.
#ifndef CW_H
#define CW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Where it starts, by the band the radio is on (app.h)
#define CW_HZ_900	865100000u	// licence-free, beside the link's channel
#define CW_HZ_70CM	432400000u	// the band plan's "legacy modes" spot between the FM simplex blocks
#define CW_WPM_MIN	5
#define CW_WPM_MAX	35
#define CW_TEXT_MAX	120		// characters waiting to be keyed
#define CW_SHOWN	160		// characters of decoded text kept, each way
#define CW_EVENTS	256		// key-down and key-up events kept for the page
#define CW_IDLE_OFF_MS	600000u		// CW mode turns itself off after ten minutes with no keying either way

typedef struct {
	uint16_t version;
	uint32_t hz;
	uint8_t wpm;			// the speed text is keyed at, and where the decoders start
	int8_t power_dbm;
	uint8_t over_db;		// how far above the noise a carrier has to be to count: 4 to 20 dB
} cw_cfg_t;
extern cw_cfg_t CW;

typedef struct {
	uint32_t seq;			// counts every event since start-up
	uint32_t ms;			// hw_ms() when it happened
	uint8_t down;			// 1: the carrier came on
	uint8_t ours;			// 1: this radio's own keying; 0: heard
} cw_event_t;

void cw_start(void);			// loads the settings
void cw_save(void);
void cw_fit(void);			// the radio is on another band: so is this, if it isn't yet
void cw_mode(bool on, uint32_t now_ms);	// CW mode on or off (the radio task sees it)
bool cw_on(void);
// Text to key, at the set speed: letters, digits, the usual punctuation, spaces. False: too much waiting, or a
// character Morse has no code for (nothing is queued then)
bool cw_send_text(const char *text);
void cw_stop_sending(void);		// what is waiting isn't keyed
bool cw_sending(void);
// A setting by name ("mhz" as "432.400", "wpm", "power", "over") from text; false and why when it can't be
bool cw_set(const char *key, const char *value, char *why, size_t n);

// ---- For the radio task, every few milliseconds while CW mode is on -----------------------------------------------
// Should the carrier be on now? hand_key: the Morse key's contact is closed. Text being keyed and the hand key both
// count; no over runs past the owner's limit on the air (the carrier is dropped and stays off for a while)
bool cw_tx_key(uint32_t now_ms, bool hand_key);
// A signal-strength reading taken while listening
void cw_rx_sample(uint32_t now_ms, int rssi_dbm);
// The radio couldn't key (too hot): said once
void cw_tx_refused(const char *why);

// ---- For screens and the page -------------------------------------------------------------------------------------
const char *cw_heard(void);		// the text decoded off the air, the newest last
const char *cw_keyed(void);		// ... and this radio's own, hand-keyed or typed
int cw_noise_dbm(void);			// the noise floor it measures (0: not yet)
int cw_signal_dbm(void);		// the last carrier's strength (0: none yet)
bool cw_carrier(void);			// a carrier is being heard now
const char *cw_note(void);		// "" or why it isn't keying
uint32_t cw_seq(void);			// the newest event's number
int cw_events_since(uint32_t seq, cw_event_t *out, int max);
// CW as JSON for the companion page, with the events after since. Returns its length; 0: it didn't fit
size_t cw_json(char *buf, size_t max, uint32_t since, uint32_t now_ms);

// ---- Morse itself (also for tests) --------------------------------------------------------------------------------
const char *cw_code(char c);		// ".-" for 'A'; NULL for a character without a code
char cw_char(const char *code);		// 'A' for ".-"; 0 for none

#endif
