// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: mail over the radio, through a home station: a Tropo Pi that is at home on the internet with a DM-32UV of its own.
// What is written here waits in the outbox; a check-in (maillink.c) takes it home, from where it goes out as email, and brings what
// has come for us. This is what the two halves of it share: dmmail.c has the settings, the emails and the radio's side, and
// dmmailscr.c the pages. Everything here is for the screens' task
#ifndef DMMAIL_H
#define DMMAIL_H

#include "dmapp.h"
#include "mailfmt.h"
#include "maillink.h"
#include "photo.h"

#define MAIL_IN		80		// emails kept that have come,
#define MAIL_OUT	ML_OUT		// ... that wait for a check-in
#define MAIL_SENT	30		// ... and that have gone
#define MAILS		(MAIL_IN + MAIL_OUT + MAIL_SENT)
#define MAIL_LEVEL_OWN	(-1)

typedef struct {
	uint16_t version;
	uint8_t role, way, through;	// MLR_*, ML_*, MLT_*
	int8_t level;			// the power that mail goes at: one of the radio's, or its own
	uint8_t ssid, relay_ssid;	// this station's number, in the field and as a relay
	uint32_t hz;			// the mail channel
	char home[PK_CALL], field[PK_CALL], relay[PK_CALL];	// field: a relay's, "" the radio's callsign with -7
} mail_cfg_t;
const mail_cfg_t *mail_cfg(void);
const char *mail_cfg_set(const mail_cfg_t *c);	// NULL, or why not
void mail_me(char out[PK_CALL]);		// this station's callsign for mail, "" when the radio hasn't said its own
const char *mail_missing(void);			// what mail still needs before it can go, or NULL
const char *mail_warning(void);			// ... and what is wrong with the way it goes now, or NULL

// ---- The emails -----------------------------------------------------------------------------------------------------
enum { MB_IN = 1, MB_OUT, MB_SENT };
enum { MS_NONE, MS_AT_HOME, MS_MAILED, MS_FAILED };	// what became of one that has gone
typedef struct {
	uint32_t id;			// from 1, never the same again; the lower half of it is its number on the air
	uint32_t utc, crc, bytes;	// utc: when it was written, seconds since 2000, 0 not known
	uint32_t more;			// letters of it that are still at home
	uint16_t num;			// one that came: its number at home
	uint8_t box, state, others;	// others: how many more it goes to
	bool read, photo, file;
	char who[MF_ADDRESS], name[ML_WHO], subject[MF_SUBJECT];	// UTF-8. name: one that came: whose
	char why[ML_WHY];
} mail_t;
int mail_count(int box, int *unread);
bool mail_at(int box, int i, mail_t *m);	// i: 0 the newest
bool mail_get(uint32_t id, mail_t *m);
void mail_read(uint32_t id);
void mail_delete(uint32_t id);
uint32_t mail_serial(void);			// moves with anything that a list shows

int mail_waits(ml_wait_t *w, int max, int *held, uint32_t *utc);	// what waited at home at the last check-in. utc 0: there has been none
bool mail_wanted(uint16_t num);			// ... that one is to come first
void mail_want(uint16_t num, bool first);
bool mail_rest_asked(uint16_t num);
void mail_rest(uint16_t num);			// the rest of a long one, at the next check-in
int mail_book(char list[][MF_ADDRESS], int max);	// addresses that were written to or heard from, the newest first

// One opened: read by the files' task. mail_view gives it once it is there, the same one until another is opened
typedef struct {
	uint32_t id;
	bool gone;			// its file isn't there, or can't be read
	mf_t e;
	uint8_t *b;
	char kept[MF_ATTS][64];		// where what was attached is: "inbox/x.webp"; "" it couldn't be kept
	uint32_t size[MF_ATTS];		// a file's, unpacked
	struct { uint16_t w, h; uint16_t *px; } pic[MF_ATTS];
} mail_view_t;
#define MAIL_PIC_W 460
void mail_open(uint32_t id);			// 0: none any more
const mail_view_t *mail_view(void);

// ---- The one that is being written ------------------------------------------------------------------------------------
enum { MZ_SMALL, MZ_MEDIUM, MZ_LARGE, MZ_N };
extern const uint16_t mail_sizes[MZ_N];		// bytes of a photo
typedef struct {
	bool photo;
	char name[MF_NAME + 1];		// UTF-8
	uint8_t *b;
	uint32_t n, orig;
	uint8_t size;			// MZ_*
	uint16_t w, h;
	photo_id_t from;		// the photo it was made of: "" for one whose size can't be changed any more
} mail_att_t;
typedef struct {
	bool there;
	char to[400], subject[MF_SUBJECT], text[MF_TEXT + 1];	// in the screens' letters
	bool approve;
	mail_att_t att[MF_ATTS];
	int natt;
	uint32_t bytes;			// as it would go now
	uint32_t serial;
} mail_draft_t;
const mail_draft_t *mail_draft(void);		// the screens' task may read it; it is changed by these alone
void mail_draft_new(const char *to, const char *subject);	// (the one before it goes)
void mail_draft_to(const char *t);
void mail_draft_subject(const char *t);
void mail_draft_text(const char *t);
void mail_draft_approve(bool on);
void mail_draft_drop(int att);
void mail_draft_away(void);
uint32_t mail_draft_room(int less);		// bytes that are left in it; less: with that attachment (-1 none) gone
void mail_draft_photo(const photo_id_t *id, int size, int in_place_of);	// made by the files' task: mail_draft_busy meanwhile
void mail_draft_file(const char *name);		// one in inbox/
bool mail_draft_busy(void);
const char *mail_draft_send(void);		// into the outbox: NULL, or why not
const char *mail_draft_said(void);		// what the files' task had to say: once. "" that it is in the outbox; NULL nothing

// ---- The check-in -----------------------------------------------------------------------------------------------------
const char *mail_checkin(void);			// NULL: asked for; or why it can't be
void mail_stop(void);
bool mail_asking(void);				// asked for, and the radio isn't ready yet
void mail_state(ml_state_t *s, uint32_t *utc);	// how it stands, or how the last one ended, and when

void mail_behind(void);				// at each turn of the loop
void mail_begin(void);				// once
int mail_new(void);

#endif
