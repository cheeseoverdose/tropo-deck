// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The made-up DM-32UV's two data modes (fake_dm32.h): DMR data, and the 70 cm link's, as the radio's debug link has them (Tropo's
// docs/spec/debuglink.md 3.35 and 3.36). What goes out on the air is handed to whoever is at the other end, a test; what comes from
// there is put in with the functions below
#ifndef FAKE_DATA_H
#define FAKE_DATA_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	// ---- DMR data ----
	bool has_dg, dg_on;
	uint32_t dg_ask_ms, own_id;
	uint8_t dg_deny;		// why its channel takes none (1 to 5), 0: it does
	uint8_t dg_no;			// ... the next one alone, though it had said it would
	int dg_away;			// the other radio isn't there for so many tries of one; -1: never
	int dg_need;			// ... or each one takes so many of its tries
	uint32_t dg_heard, dg_lost, dg_taken, dg_delivered, dg_failed, dg_air_ms;
	int32_t dg_budget;
	int dg_full;			// so many SENDs are told there is no room
	bool dg_silent;			// it never says how one ended
	int dg_begins;
	void (*dg_air)(uint32_t dst, const uint8_t *b, int n, bool confirmed);	// one of ours that the other radio has
	// ---- the 70 cm link ----
	bool has_lk, lk_on, lk_on_channel, lk_no;	// lk_no: the next burst is refused, for want of a callsign
	uint32_t lk_ask_ms, lk_hz;
	int lk_busy;			// so many bursts can't go: the channel stays busy
	uint32_t lk_sent, lk_headers, lk_blocks, lk_taken, lk_acks, lk_lost;
	int lk_begins;
	void (*lk_air)(int kind, int no, int flags, int nblk, int blen, const char *dst, const uint8_t *stage);	// a burst of ours, as it ends
} fake_data_t;
extern fake_data_t FD;

void fake_data_reset(void);
void fake_data_time(void);		// their own time goes by, by FK's clock
int fake_dgram(const uint8_t *q, int len, uint8_t *p);	// a request, and the answer to it
int fake_link(const uint8_t *q, int len, uint8_t *p);
void fake_link_hz(uint32_t hz);		// the link's channel, one of the radio's settings

void fake_dg_hear(uint32_t src, const uint8_t *b, int n);	// a datagram for us
void fake_lk_header(int kind, int top, int nblk, int blen, int no, int flags, int bitmap, const char *src, const char *dst);
// A burst for us, or for everyone (dst QST), of blocks of one message: block i is what stands at first + i * 100 of it. miss: a bit for
// each block of it that isn't heard. True: the radio acknowledges it
bool fake_lk_burst(const char *src, const char *dst, int no, int msg, int ptype, const uint8_t *all, int total, int first, int n, int miss);

#endif
