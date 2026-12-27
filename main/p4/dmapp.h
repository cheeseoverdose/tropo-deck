// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What the files of the DM-32's app share: dmscr.c has the app itself and most of its pages, dmair.c the pictures and the
// voice it sends and hears
#ifndef DMAPP_H
#define DMAPP_H

#include "p4app.h"
#include "../dm32.h"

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

// ---- dmkeep.c: the messages over a restart ------------------------------------------------------------------------
void dm_keep_start(void);		// once, after dm32_init and before the cable's task: reads the ones kept
void dm_keep_poll(void);		// behind every screen: has them written down when they have changed
bool dm_keep_failed(void);		// that couldn't be done

#endif
