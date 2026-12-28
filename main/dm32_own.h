// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What the files of the DM-32UV's one owner share (dm32.c and the dm32_*.c beside it): only the cable's own task calls these.
// Each of them does one thing with the radio at a step, if it has something due, and leaves the rest to the others
#ifndef DM32_OWN_H
#define DM32_OWN_H

#include "dm32.h"

// A request and its answer, with what the cable's troubles mean for the radio (dl_request)
int dm_ask(uint8_t cmd, const uint8_t *req, int n, uint8_t *reply, int max, int *got);
void dm_lock(void);			// around what the screens copy
void dm_unlock(void);
void dm_changed(void);			// something they show has
uint32_t dm_ms(void);
bool dm_due(uint32_t at);
int dm_watched(void);			// DMW_*
const dm_nav_t *dm_own_nav(void);	// its navigation as it was last read
const char *dm_own_uid(void);		// its number, "radio" when it doesn't say
bool dm_kv(const char *text, const char *name, char *out, size_t n);	// a value of a view's: lines of name=value. False: it has none
void dm_view_read(void);		// its view (GET_VIEW's core), now: what follows a satellite hears of it (dm_sat_view)

// Something that goes to the radio a piece at a time, ahead of what goes out on the air: a picture's lines, a recording. The
// radio keeps some 2 KB of it (its ring) and starts once that is full and it is told to go. Pictures and voice are alike in
// this, by command: the third operation is DATA and the fourth GO
typedef struct {
	uint8_t cmd;			// DL_SSTV, DL_VOICE
	uint16_t ring;
	uint32_t total, wr, rd;		// its length, what the radio has of it, what has gone out
	bool go;			// it has been told to
	uint32_t asked_ms;
} dm_stream_t;
enum { DMS_NOT_DUE, DMS_DID, DMS_GONE };
#define DM_PIECE 59			// bytes a request carries
// The next piece, if there is room for one. give: so many bytes of it from there on. hold: no more of it, only how far it
// is. DMS_GONE: the radio has it no longer: it went, or was stopped or refused
int dm_stream_step(dm_stream_t *s, bool hold, void (*give)(uint32_t at, uint8_t *out, int n), uint32_t *wait);

// A step. True: it did something, and *wait is how long the next may wait. False: nothing was due; *wait is made shorter
// when something will be soon
bool dm_tv_step(uint32_t *wait);
bool dm_say_step(uint32_t *wait);
bool dm_trk_step(uint32_t *wait);	// (this one only while none of the above is at anything: its answers are long ones)
bool dm_sat_step(uint32_t *wait);
bool dm_pkt_step(uint32_t *wait);
bool dm_dg_step(uint32_t *wait);
bool dm_lk_step(uint32_t *wait);
bool dm_power_step(uint32_t *wait);
bool dm_cps_step(uint32_t *wait);
bool dm_cps_first(void);		// the codeplug is being written: that goes before everything, and is over soon
bool dm_tv_busy(void);
bool dm_say_busy(void);
void dm_sat_view(bool on, int index, int status);	// what its view says it follows
bool dm_sat_tracking(void);		// it follows one, or is about to: its view is read more often
uint8_t dm_pkt_ask(void);		// what the packet side is asked with its next POLL,
void dm_pkt_polled(const dm_pkt_t *p);	// ... and what it said to that
bool dm_pkt_busy(void);			// packet mode is on, or to be: it has to be asked to keep it so
void dm_pkt_soon(void);			// its next POLL is due now (dm32.c)
// The radio has been found; it has gone (or the cable, or nobody wants it any more)
void dm_tv_found(void);
void dm_tv_lost(void);
void dm_say_found(void);
void dm_say_lost(void);
void dm_trk_found(void);
void dm_trk_lost(void);
void dm_sat_found(void);
void dm_sat_lost(void);
void dm_pkt_found(void);
void dm_pkt_lost(void);
void dm_dg_found(void);
void dm_dg_lost(void);
void dm_lk_found(void);
void dm_lk_lost(void);
void dm_power_found(const char *number);
void dm_power_lost(void);
void dm_cps_found(void);
void dm_cps_lost(void);

#endif
