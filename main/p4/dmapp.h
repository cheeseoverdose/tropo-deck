// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What the files of the DM-32's app share: dmscr.c has the app itself and most of its pages, dmair.c the pictures and the
// voice it sends and hears
#ifndef DMAPP_H
#define DMAPP_H

#include "p4app.h"
#include "../dm32.h"
#include "pkt.h"

const dm_view_t *dm_now(void);		// what the cable's task knew at the last turn of the loop
bool dm_trouble(bool whole);		// says why there is no radio to talk to, when there isn't. True: there is one
// A card that says something: an icon, a line in bold, and what there is to know about it under that
void dm_notice(int icon, const char *title, const char *text, bool warn);
void dm_mhz_text(char *b, size_t n, uint32_t hz);

// ---- dmair.c ------------------------------------------------------------------------------------------------------
extern scr_t dm_pics;			// the app's Pictures tab
void dm_say_open(void);			// the page to talk on
void dm_air_start(void);		// once, when the link is first turned on
void dm_air_poll(void);			// behind every screen, while the link is on
int dm_pics_new(void);			// pictures that have come and haven't been looked at

void dm_dur_text(char *b, size_t n, uint32_t s);	// "2 h 05 min"
void dm_show(void (*open)(void));	// a page of this app's, from whatever app is up

// ---- dmdays.c: the radio's track by the day -------------------------------------------------------------------------
void dm_days_start(const char *uid);	// once: with the number of the last radio there was
void dm_days_poll(const char *uid);	// behind every screen: the number of the one that is on the cable now, "" for none
void dm_days_row(int id);		// the row on the GPS page
void dm_days_open(void);
void dm_day_open(uint32_t day);

// ---- dmsat.c: the satellites ----------------------------------------------------------------------------------------
void dm_sats_start(void);		// once
void dm_sats_poll(void);		// behind every screen
void dm_sats_row(int id);		// the row on the More page
void dm_sats_open(void);

// ---- dmpkt.c: packet radio, the radio its modem ---------------------------------------------------------------------
void dm_pkt_start(void);		// once, before the cable's task
void dm_pkt_poll(void);			// behind every screen
void dm_pkt_row(int id);		// the row on the More page
void dm_pkt_open(void);
int dm_pkt_new(void);			// messages in the mailbox that haven't been read
void dm_boxes_open(void);
void dm_term_call(const char *call);	// the terminal, connecting to that station
void dm_from_air(char *out, size_t max, const uint8_t *t, int n);	// text that was sent, in the screens' letters
void dm_to_air(char *out, size_t max, const char *t);			// ... and the other way

// ---- dmmemo.c: voice memos as packets --------------------------------------------------------------------------------
void dm_memo_start(void);
void dm_memo_poll(void);
void dm_memo_row(int id);
void dm_memo_open(void);
int dm_memo_new(void);			// heard, and not played yet
// ... with the lock held, from the packet side: a memo's frame heard; the radio has taken one of ours, or (why) won't; time goes by
void dm_memo_frame(const pk_frame_t *f);
void dm_memo_gone(const uint8_t *f, int n, const char *why);
void dm_memo_tick(void);
void dm_memo_call(const char *call);
bool dm_memo_busy(void);		// packet mode has to be on for one
void dm_pkt_want(void);			// ... look at that again (dmpkt.c)

// ---- dmheard.c: who the radio hears by packet, and what APRS says of them -------------------------------------------
void dm_heard_frame(const pk_frame_t *f);	// with the lock held: each frame of another station,
void dm_heard_aprs(const pk_frame_t *f);	// ... and before that each that may be APRS
void dm_heard_clear(void);
int dm_heard_count(int *placed);	// placed: how many of them have said where they are
void dm_heard_open(void);

// ---- dmdata.c: messages, photos and files as data: DMR's own, and over the 70 cm link --------------------------------
void dm_data_start(void);		// once, before the cable's task
void dm_data_poll(void);		// behind every screen
void dm_data_row(int id, int way);	// DDW_* (ddbox.h): its row on the More page
void dm_data_open(int way);
void dm_data_dmr(void);			// what has been said, from whatever app is up
void dm_data_link(void);
int dm_data_new(void);			// what has come and hasn't been looked at

// ---- dmkeep.c: the messages over a restart ------------------------------------------------------------------------
void dm_keep_start(void);		// once, after dm32_init and before the cable's task: reads the ones kept
void dm_keep_poll(void);		// behind every screen: has them written down when they have changed
bool dm_keep_failed(void);		// that couldn't be done
// A file of the app's in the P4's own flash, by its name without an ending: written whole beside the old one, which goes then (from
// the files' task). And read, from malloc, NULL when there is none: the new one is there only when the P4 was switched off before
// the old one had gone, and may not be whole; then the older is
bool dm_keep_write(const char *name, const uint8_t *b, int n);
uint8_t *dm_keep_read(const char *name, bool older, int max, int *n);

#endif
