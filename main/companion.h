// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The companion app's side of the radio (docs/companion.md): a phone, tablet or computer joins the radio's own Wi-Fi
// and opens its page (web.c serves it). From there the owner sends a file or a message to a station on the link,
// watches it go, and fetches the files that came. This is the part that knows nothing of Wi-Fi: what may be sent,
// the sends in hand, and the page's state as JSON. Everything here is kept under the app's lock.
//
// A file is one message on the link (TL_PT_FILE, inbox.h): acknowledged block by block at the level the receiver
// asks for. Its bursts may add up to 2 min 30 s on the air at most (APP_AIR_MAX_MS, the owner's rule), so how big a
// file may be depends on the station: some 14 KB to a radio on the shared level (a DM-32UV with its computer), the
// link's own limit between two fast radios with a good signal. A file that can't fit is refused before anything is
// sent where that is known, or stopped after one short burst where the first answer shows it.
#ifndef COMPANION_H
#define COMPANION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app.h"
#include "inbox.h"

#define COMP_AIR_MAX_MS	APP_AIR_MAX_MS			// a file on the air, all its bursts told
#define COMP_FILE_MAX	(TL_MAX_MSG - INBOX_HEAD_MAX)	// a file's content, bytes at most
#define COMP_JOBS	6				// sends remembered, those over included
#define COMP_ACTIVE	3				// ... going or waiting at once (the link keeps room for APRS)
#define COMP_JSON_MAX	24576u				// a buffer companion_json always fits in
#define COMP_INBOX_MAX	40				// files listed
#define COMP_MSGS	30				// messages listed

enum {
	COMP_OK,
	COMP_E_NOCALL,		// this radio has no callsign yet
	COMP_E_RADIO,		// its radio is off, or missing
	COMP_E_CW,		// it is in CW mode, off the link
	COMP_E_CALL,		// not a callsign
	COMP_E_SELF,		// this radio's own
	COMP_E_EMPTY,		// nothing to send
	COMP_E_BIG,		// more than the link carries
	COMP_E_AIR,		// more than fits in its time on the air to that station
	COMP_E_BUSY,		// as many going as may
	COMP_E_TEXT,		// a message longer than a line
	COMP_E_MEM,
};
const char *companion_err(int e);	// a sentence for the page

// A callsign as typed: trimmed and in capitals. False: not one the link can address
bool companion_call(const char *typed, char out[TL_CALL_LEN]);

// Can this radio send to station to now? COMP_OK and call, to as the link addresses it; or why not. to NULL: to anybody
int companion_ready(const char *to, char call[TL_CALL_LEN]);
// May a file of len bytes go to station to now? COMP_OK, or why not
int companion_file_check(const char *to, uint32_t len);
// Sends one. msg: the whole file message (inbox_file_begin, the content, inbox_file_end), msg_len its bytes. COMP_OK
// and *id, the send's number, or why not. The caller keeps msg
int companion_send_file(const char *to, const uint8_t *msg, uint32_t msg_len, int *id);
// An APRS message, as the radio's own screen sends them: text is UTF-8 as a phone types it (the quotes and dashes a
// phone puts in become ASCII's)
int companion_send_msg(const char *to, const char *text);
// Stops a send: at once, or after the burst that is on the air. False: no such send going
bool companion_cancel(int id);
int companion_going(void);		// files going or waiting now
// How a send stands: TL_ST_* (tl_link.h), the bytes acknowledged, the message's bytes, and whether it was stopped.
// False: that send isn't remembered any more
bool companion_progress(int id, uint8_t *state, uint32_t *done, uint32_t *total, bool *cancelled);

// From the link (the radio task, the app's lock held): a message of ours moved on
void companion_on_status(int handle, int state, uint32_t done, uint32_t total, uint8_t level);

// The most a file to station to may hold now, bytes (0: none can go)
uint32_t companion_fits(const char *to);
// The page's state as JSON, into buf (COMP_JSON_MAX is enough). Returns its length; 0: it didn't fit
size_t companion_json(char *buf, size_t max);
#if KD_TDP4
// The photos on the radio, from the newest but `from`: COMP_PHOTOS of them at most
#define COMP_PHOTOS 24
size_t companion_photos_json(char *buf, size_t max, int from);
#endif

// %XX and + of a URL's query undone, in place; false: malformed
bool companion_urldecode(char *s);
// The value of key in a query string ("to=ZL1ABC&name=a%20b.jpg"), decoded. False: not there, or too long
bool companion_query(const char *query, const char *key, char *out, size_t max);

#endif
