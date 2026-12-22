// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// WSPR, sending only (docs/wspr.md): the 2-minute beacon of K1JT's Weak Signal Propagation Reporter, as a T-Deck or
// a T-Beam can make it. A message is a callsign, a four-character locator and a power; 50 bits, coded to 162
// four-tone symbols of 8192/12000 s each, 110.6 s in all, starting one second into an even minute of UTC. The radio
// chip can't hand a WSPR decoder the signal it would need, so these radios never receive it: a receiver with
// WSJT-X does.
//
// This file is the part without a radio: the message's symbols, the tones as the chip's synthesizer can make them,
// the locator of a position, and when the next transmission starts. Written from the protocol's published
// description (K1JT, "WSPR" in QEX and the WSPR 2.0 guide; G4JNT's "The WSPR coding process").
#ifndef WSPR_H
#define WSPR_H

#include <stdbool.h>
#include <stdint.h>

#define WSPR_SYMBOLS	162
#define WSPR_SYMBOL_US	682667u		// 8192 / 12000 s
#define WSPR_TX_MS	110592u		// 162 of them
#define WSPR_PERIOD_S	120u		// a transmission may start every even minute of UTC ...
#define WSPR_START_MS	1000u		// ... one second into it
#define WSPR_TONE_UHZ	1464844u	// the tones' spacing, 12000 / 8192 Hz, in microhertz

// 70 cm: the dial frequency WSPR stations set (upper sideband), and the 200 Hz of audio above it that receivers
// search (1400 to 1600 Hz). A transmission goes at the dial frequency plus an audio frequency in that window
#define WSPR_DIAL_HZ	432300000u
#define WSPR_AUDIO_MIN	1400u
#define WSPR_AUDIO_MAX	1600u
#define WSPR_AUDIO_MID	1500u

// The message's 162 symbols, each 0..3 (the tone, lowest first). call: a standard callsign (one or two characters,
// a digit, one to three letters: "ZL1ABC", "K1JT"), an SSID after it ignored; loc: a locator's first four characters
// ("RF72"); dbm: 0..60. False: not something a WSPR message of this kind can carry
bool wspr_encode(const char *call, const char *loc, int dbm, uint8_t sym[WSPR_SYMBOLS]);
// Is call (its SSID aside) one wspr_encode takes?
bool wspr_call_ok(const char *call);
// The power as a WSPR message states it: the nearest of 0, 3, 7, 10, 13, 17 ... 60 dBm
int wspr_dbm(int dbm);
// The Maidenhead locator of a position (1e-7 degrees), six characters ("RF72mq"); the first four go in the message
void wspr_locator(int32_t lat, int32_t lon, char out[7]);
// The four tones on a synthesizer that moves in steps of step_uhz microhertz: for each tone, the steps above the
// lowest that come nearest the true spacing, as a set (the best fit of all four, not each by itself).
// *worst_uhz: how far the worst tone is from where it should be, once the set is centred
void wspr_tone_steps(uint32_t step_uhz, int steps[4], uint32_t *worst_uhz);
// From a time (seconds since 2000-01-01 UTC and the milliseconds into that second): the milliseconds until the next
// transmission may start, 0 to 119999
uint32_t wspr_wait_ms(uint32_t t, uint32_t ms);

#endif
