// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's track as the P4 keeps it: a file for each day it went anywhere, by New Zealand's clock, in a folder for each
// radio (dm32/<the radio's number>/20261220.trk), on the card or without one in the P4's own flash. What the radio has
// logged since is added whenever it is on the cable (../dm32_trk.c); a day deleted here goes from the radio's own track too,
// at once or when that radio is next on the cable. All the files' work is done by one task that isn't in a hurry (trk_work),
// and nothing here waits for it: what isn't there yet is asked for and looked at again
#ifndef DMTRK_H
#define DMTRK_H

#include "../dm32.h"
#include <stddef.h>

typedef struct {
	uint32_t day;			// days since 2000-01-01
	uint32_t n, segs;		// points, and the pieces they are in: a new one after ten minutes with none
	uint32_t t0, t1;		// the first and the last: seconds since 2000-01-01 UTC
	float dist, up, down;		// meters; climbs of ten meters or more, a GPS's height wanders by less
	int32_t lat0, lat1, lon0, lon1;	// the box they are in, 1e-7 degree
	int16_t low, high;		// INT16_MIN: no heights
	// for the next point that comes
	int32_t lat, lon;
	float level;
	bool level_ok, mixed;		// mixed: they aren't in the order of their times in the file
} trk_day_t;
#define TRK_DAYS_MAX 1500

void trk_start(void (*poke)(void), const char *uid);	// uid: the last radio there was. poke: called when there is something to do for
bool trk_work(void);			// ... this. False: there wasn't
// Which radio's: the number of the one on the cable, "" for the last one there was; and where files go now (NULL: nowhere),
// with a number that moves when that is another card. From the screens' loop, over and over
void trk_which(const char *uid, const char *root, uint32_t gen);

enum { TRKS_NONE, TRKS_READING, TRKS_OPEN, TRKS_FAILED };	// no radio yet; its days are being looked through; there
								// they are; they can't be written: no room, or no card
int trk_state(void);
uint32_t trk_serial(void);		// moves with every change to what follows
int trk_days(void);
bool trk_day(int i, trk_day_t *d);	// the newest first
int trk_find(uint32_t day);		// its place, or -1
void trk_all(uint32_t *points, float *dist);

// A day's points, the oldest first. trk_take gives them once they have been read, and whoever takes them frees them. n: how
// many; -1 they can't be read; 0 not yet
void trk_read(uint32_t day);
dm_pt_t *trk_take(uint32_t day, int *n);

// Days that go from here, and from the radio's own track. False: too many are still waiting to go from there
bool trk_delete(const uint32_t *days, int n);
int trk_undeleted(void);		// days deleted here that are still in the radio's own track

#define TRK_ALL 0xFFFFFFFFu
enum { TRKG_NONE, TRKG_WRITING, TRKG_WRITTEN, TRKG_FAILED };
void trk_gpx(uint32_t day);		// written to inbox/, where the phone app finds it. TRK_ALL: every day in one
int trk_gpx_state(char *name, size_t n);
void trk_gpx_seen(void);

#ifndef ESP_PLATFORM
void trk_forget_all_of_it(void);	// (for the tests: as when the P4 has just been switched on)
#endif

void trk_ymd(uint32_t day, int *y, int *m, int *d);	// days since 2000-01-01 as a date
uint32_t trk_day_of(uint32_t utc);			// ... and which one a moment is in, in New Zealand

#endif
