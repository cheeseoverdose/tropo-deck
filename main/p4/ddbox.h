// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Messages, photos and files between stations as data through the DM-32UV: the one table for both ways they go, DMR data and the
// 70 cm link. dmrdata.c and linkdata.c move what is in it along, dmdata.c shows it. All of it is under the lock. And all of it as
// bytes, for a file, so that it is there again when the P4 has been off
#ifndef DDBOX_H
#define DDBOX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DD_MAX		120		// messages kept: with more, the oldest that is over goes
#define DD_TEXT		600		// a text, bytes of UTF-8
#define DD_NAME		60		// a file's name
#define DD_WHY		104

enum { DDW_DMR, DDW_LINK, DDW_N };
enum { DDK_TEXT, DDK_FILE, DDK_PHOTO };
enum {
	DDS_QUEUED,			// ours: it waits its turn
	DDS_SENDING,
	DDS_THERE,			// DMR: the other radio has acknowledged all of it. Whether the station itself answers is in rcpt
	DDS_RECEIVED,			// the other station has it all and says so; on the link, its radio has acknowledged every block
	DDS_SENT,			// to everyone: nobody acknowledges it
	DDS_FAILED,			// why says what happened. One of theirs too, that never came to an end
	DDS_COMING,			// theirs: not all of it is here
	DDS_CAME,
};
enum { DDR_WAIT, DDR_CAME, DDR_NONE };	// its receipt: may still come, came, didn't

typedef struct {
	uint32_t id;			// from 1, never the same again
	uint32_t utc;			// app_time() when it was written, or came; 0 not known
	uint32_t ms;			// ... by the P4's own clock: 0 for one from before it was switched on
	uint8_t way, kind, state, rcpt;
	bool out, read, told;		// told: whoever has the P4 has been told of it
	uint16_t most;			// ours, a photo that is to be made to fit so many bytes
	uint16_t num;			// the number it goes by on the air (DMR), or came by
	uint16_t w, h;			// a photo's size
	uint32_t done, total;		// how much of it has gone or come: pieces of a DMR one, bytes on the link
	uint32_t bytes, orig;		// as it goes, and what it was before it was packed
	uint32_t crc;
	uint32_t air_ms;		// ours: on the air so far
	uint32_t peer;			// DMR: the other radio's ID
	char call[12];			// whom it is to or from: on the link always, over DMR once it is known
	char text[DD_TEXT + 1];		// UTF-8. A file's: its name
	char file[DD_NAME + 16];	// ... and where it is: "inbox/..", or "sent/.." for a photo of ours as it goes; "" it isn't kept
	char why[DD_WHY];
} dd_msg_t;

typedef struct {
	dd_msg_t m[DD_MAX];		// oldest first
	int n;
	uint32_t last, serial;		// the last number given; and what moves with every change
} dd_box_t;

bool dd_over(const dd_msg_t *m);	// nothing more happens to it
// A new one, the last. The oldest that is over makes room for it. NULL: none of them is
dd_msg_t *dd_add(dd_box_t *b, int way, bool out, int kind, int state, uint32_t utc, uint32_t ms);
dd_msg_t *dd_get(dd_box_t *b, uint32_t id);
void dd_delete(dd_box_t *b, uint32_t id);
void dd_clear(dd_box_t *b, int way);	// all that is over, of that way
dd_msg_t *dd_next(dd_box_t *b, int way);	// the oldest of ours that waits
int dd_waiting(const dd_box_t *b, int way);	// ours that wait, or are going
int dd_unread(const dd_box_t *b, int way);
void dd_read(dd_box_t *b, int way);
void dd_moved(dd_box_t *b);		// something in one has been changed
void dd_fail(dd_box_t *b, dd_msg_t *m, const char *why);
void dd_stop(dd_box_t *b, int way, bool all, const char *why);	// ours that wait don't go; all: nor what is going or coming
bool dd_named(const dd_box_t *b, const char *file);	// one of ours has this file

#define DD_BYTES (16 + DD_MAX * (64 + 12 + DD_TEXT + DD_NAME + 16 + DD_WHY))
int dd_pack(const dd_box_t *b, uint8_t *out, int max);	// how many bytes; 0: more than max
// ... and back. What was going, coming or waiting then isn't any more: why says so. False: that isn't one, and nothing has changed
bool dd_unpack(dd_box_t *b, const uint8_t *in, int n, const char *why);

#endif
