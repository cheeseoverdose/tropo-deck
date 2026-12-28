// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What the files of the DM-32's app share: dmscr.c has the app itself and most of its pages, dmair.c the pictures and the
// voice it sends and hears
#ifndef DMAPP_H
#define DMAPP_H

#include "p4app.h"
#include "photo.h"
#include "../dm32.h"
#include "pkt.h"

const dm_view_t *dm_now(void);		// what the cable's task knew at the last turn of the loop
bool dm_trouble(bool whole);		// says why there is no radio to talk to, when there isn't. True: there is one
// A card that says something: an icon, a line in bold, and what there is to know about it under that
void dm_notice(int icon, const char *title, const char *text, bool warn);
void dm_job_notice(bool ok, bool warn, const char *no, const char *say);	// ... what became of something that was asked for: no: its title if it didn't work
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
void dm_data_want(void);		// whether the radio's data modes have to be on: for their owner, or for mail
const char *dm_data_cant_mail(int way);	// why a check-in can't go that way now, or NULL
void dm_data_unpost(void);		// with the lock held: mail's frame that the link's engine has doesn't go
// One of the files in inbox/: those that end so (NULL: any), and that are no bigger (0: than what can be packed for the air)
void dm_files_pick(const char *title, const char *note, const char *ends, uint32_t most, void (*cb)(const char *name));

// ---- dmmail.c, dmmailscr.c: mail, by way of a home station --------------------------------------------------------------
struct dg_out;
struct lk;
void dm_mail_start(void);		// once, before the cable's task
void dm_mail_poll(void);		// behind every screen
void dm_mail_row(int id);		// the row on the More page
void dm_mail_open(void);
// ... and the codeplug (dmcps.c, dmcpsscr.c)
void dm_cps_start(void);
void dm_cps_poll(void);
void dm_cps_row(int id);
void dm_cps_open(void);
// ... and Tropo for the radio (dmfw.c, dmfwscr.c)
void dm_fw_start(void);
void dm_fw_poll(void);
void dm_fw_row(int id);
void dm_fw_open(void);
// ... its contour map (dmtopo.c)
void dm_topo_start(void);
void dm_topo_poll(void);
void dm_topo_row(int id);
void dm_topo_open(void);
bool dm_topo_busy(void);		// something is being done with the radio's: the port has to stay on, and its codeplug and firmware wait
bool dm_topo_fetches(void);		// it is coming over Wi-Fi
bool dm_fw_notice(void);		// Tropo is being put on the radio, or the radio waits for that: says so. True: it did
void dm_mail_show(void);		// ... from whatever app is up
int dm_mail_new(void);
// How the radio is, each time it has been asked: from the cable's task, without the lock
void dm_mail_polled(const dm_pkt_t *p);
void dm_mail_dmr(const dm_dg_t *d);
void dm_mail_link(const dm_lk_t *d);
// ... and with the lock held: a frame heard, as a packet or by data (ML_*); one of ours that has gone to the radio, or (why) won't; nothing
// can go that way now; time goes by
void dm_mail_frame(const pk_frame_t *f);
void dm_mail_heard(int way, const uint8_t *b, int n);
void dm_mail_gone(const uint8_t *f, int n, const char *why);
void dm_mail_over(int way, const char *why);
void dm_mail_tick(void);
bool dm_mail_wants(int way);		// the radio has to be in that way's mode
bool dm_mail_holds(int way);		// a check-in goes on there: messages and files of ours wait
bool dm_mail_waits(int way);		// it has something for the radio
bool dm_mail_dgram(struct dg_out *o, uint32_t to);	// DMR data: the next, for that radio; then this:
void dm_mail_took(const char *why);
void dm_mail_ended(bool sent, const char *why);
bool dm_mail_post(struct lk *g);	// the 70 cm link: the next one, to its engine; and how that went
void dm_mail_posted(bool sent, const char *why, uint32_t air);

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
