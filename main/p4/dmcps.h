// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: the radio's codeplug. It is backed up here whenever it has changed, edited here with the radio on the cable or not,
// and written to the radio once the radio's own has been read and kept. dmcps.c has the codeplugs and what is done with the radio,
// dmcpsscr.c the pages. Everything here is for the screens' task
#ifndef DMCPS_H
#define DMCPS_H

#include "dmapp.h"
#include "cplug.h"

// ---- Backups, the newest first -------------------------------------------------------------------------------------------
#define CB_KEEP		30		// of each radio
#define CB_MOST		60
enum { CBR_FOUND, CBR_ASKED, CBR_BEFORE, CBR_AFTER, CBR_FIRMWARE, CBR_N };	// why it was made: the radio's had changed; somebody asked; before a write, and after it; before another Tropo was put on the radio
typedef struct {
	uint32_t id, utc;		// utc: seconds since 2000, 0 not known
	uint32_t dmr_id;
	uint16_t channels, zones;
	uint8_t reason;
	char uid[26], name[9], firmware[20];	// whose it is; what it is called, and what it ran
} cb_t;
int cb_count(void);
bool cb_at(int i, cb_t *b);
bool cb_get(uint32_t id, cb_t *b);
void cb_delete(uint32_t id);

// ---- The one that the pages show: the radio's as it was last read, or its newest backup; with what was edited in it ----------
typedef struct {
	bool there;			// there is one
	bool live;			// ... of the radio that is on the cable now, read from it
	bool other;			// the radio's isn't any more what the edits were made in
	bool file;			// it came from a file
	uint32_t utc, serial;		// when it was read. serial moves with anything that a page shows
	char uid[26];
	cp_radio_t r;
	cp_diffs_t d;			// the edits
} cps_now_t;
void cps_open(void);			// a page is up: what there is is brought
const cps_now_t *cps_now(void);
const uint8_t *cps_img(void);		// to be looked at: NULL there is none
uint8_t *cps_edit(void);		// ... to be changed, and after that
void cps_edited(void);
void cps_discard(void);

// ---- What is done with the radio -----------------------------------------------------------------------------------------------
enum { CJ_NONE, CJ_LOOK, CJ_READ, CJ_EDITS, CJ_BACKUP, CJ_FIRMWARE };	// LOOK: by itself, to see whether the radio's has changed
typedef struct {
	uint8_t what;			// CJ_*, or what the last was that somebody asked for
	bool going, ok, ask;		// ask: the radio's has changed since the edits began, and nothing was written
	int done, of;			// blocks
	const char *step;		// what is being done
	char say[200];			// how it ended
} cps_job_t;
const cps_job_t *cps_job(void);
const char *cps_can(void);		// NULL: the radio is there and can do it; or why not
const char *cps_read(void);		// NULL, or why not; as the two after it
const char *cps_write(bool anyway);	// the edits: anyway, though the radio's own has changed since they began
const char *cps_restore(uint32_t id);	// a backup, whole
const char *cps_before_firmware(void);	// it is read and kept, before another Tropo is put on the radio (dmfw.c)
void cps_stop(void);
void cps_said(void);			// it has been read: not shown any more

// ---- Files ------------------------------------------------------------------------------------------------------------------------
void cps_to_file(uint32_t id);		// a backup, as the Codeplug Editor and RadioFoundry's tools read it, into inbox/; 0: the one that is shown
void cps_from_file(const char *name);	// one from inbox/: it takes the place of what is shown, as edits in it
void cps_from_backup(uint32_t id);	// ... and a backup

void cps_begin(void);			// once
void cps_poll(void);			// at each turn of the loop

#endif
