// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Packet radio with the DM-32UV as the modem: Tropo Pi's packet.py in C. AX.25 2.2's connected mode for a terminal (to a
// BBS, a node or another station) and for a mailbox others connect to; what is said to everyone on the channel, and what of
// that is heard; an ID beacon. Nothing here knows the radio, the screens or the time: whoever has the engine gives it those
// (pk_io_t), so two of them can talk to each other in a test.
//
// Connected mode is modulo 8, without SREJ or XID. The radio's queue holds two frames, so two with text are out at most
// before they are acknowledged, 128 bytes in each. While something waits for an answer a timer runs (T1); when it is over
// the other end is asked where it is (an RR with the poll bit), and what it missed goes again. An acknowledgement waits a
// moment after the last frame with text (T2), so that several share one, unless text of ours carries it first; a link with
// nothing going on is looked at every five minutes (T3). Ten tries, and the link is given up
#ifndef PKT_H
#define PKT_H

#include "aprs/ax25.h"

// ---- Frames -------------------------------------------------------------------------------------------------------
#define PK_TEXT		128		// bytes of text in one of ours
#define PK_FRAME_MAX	328		// what the radio takes, and hands on
#define PK_CALL		10		// room for "ZL1ABC-15"
enum { PK_RR = 0x01, PK_RNR = 0x05, PK_REJ = 0x09, PK_SREJ = 0x0D };			// S frames: the low half of the control byte
enum { PK_SABM = 0x2F, PK_SABME = 0x6F, PK_DISC = 0x43, PK_DM = 0x0F, PK_UA = 0x63,	// U frames: all of it but the P/F bit
       PK_FRMR = 0x87, PK_UI = 0x03, PK_XID = 0xAF, PK_TEST = 0xE3 };
#define PK_PF		0x10
typedef struct {
	ax25_addr_t dst, src, digi[AX25_MAX_DIGIS];	// (h: a digipeater that has repeated it)
	uint8_t ndigi;
	bool command;			// or a response
	uint8_t control;
	uint8_t pid;			// I and UI frames have one
	const uint8_t *info;
	uint16_t len;
} pk_frame_t;
static inline bool pk_is_i(const pk_frame_t *f) { return !(f->control & 1); }
static inline bool pk_is_s(const pk_frame_t *f) { return (f->control & 3) == 1; }
static inline bool pk_is_u(const pk_frame_t *f) { return (f->control & 3) == 3; }
static inline bool pk_is_ui(const pk_frame_t *f) { return (f->control & ~PK_PF) == PK_UI; }
static inline bool pk_direct(const pk_frame_t *f)	// no digipeater has had it
{
	for (int i = 0; i < f->ndigi; i++)
		if (f->digi[i].h)
			return false;
	return true;
}
int pk_encode(const pk_frame_t *f, uint8_t *out, int max);	// its length without the FCS, which the radio adds; 0: it doesn't fit
bool pk_decode(const uint8_t *b, int n, pk_frame_t *f);		// info points into b
const char *pk_kind(const pk_frame_t *f);			// "I", "RR", "SABM" ..
void pk_monitor(const pk_frame_t *f, char *out, size_t n);	// the line a TNC shows: "ZL2BBS-1>ZL1ABC,WIDE1-1*: <I C S0 R1 P> text"
void pk_via(const pk_frame_t *f, char *out, size_t n);		// the digipeaters: "ZL2DIG*,WIDE2-1", or ""
bool pk_path(const char *text, ax25_addr_t *digi, uint8_t *n);	// ... as somebody types them, commas or spaces between. False: they aren't

// ---- The mailbox's messages ---------------------------------------------------------------------------------------
#define PB_MAX		60
#define PB_BODY		4000		// of one, at most
#define PB_ALL		60000		// ... and of all of them
#define PB_SUBJECT	60
typedef struct {
	uint32_t id, utc;		// its number; seconds since 2000, 0 not known
	char from[PK_CALL], to[PK_CALL], subject[PB_SUBJECT + 1];
	bool read;
	uint16_t n;
	char *body;			// n bytes and a 0, lines ended by \n
} pb_msg_t;
typedef struct {
	pb_msg_t m[PB_MAX];		// oldest first
	int n;
	uint32_t last;			// the last number given
	uint32_t serial;		// moves with every change
} pb_t;
uint32_t pb_add(pb_t *b, uint32_t utc, const char *from, const char *to, const char *subject, const char *body, int n);	// its number; 0: no room
pb_msg_t *pb_get(pb_t *b, uint32_t id);
bool pb_delete(pb_t *b, uint32_t id);
void pb_clear(pb_t *b);
#define PB_FILE		(PB_ALL + PB_MAX * 96 + 16)
int pb_pack(const pb_t *b, uint8_t *out, int max);		// all of it, for a file; 0: more than max
bool pb_unpack(pb_t *b, const uint8_t *in, int n);		// ... and back. False: that isn't one, and nothing has changed

// ---- The engine ---------------------------------------------------------------------------------------------------
enum { PK_TERM, PK_BOX };		// whose a link is: the terminal's, or the mailbox's
enum { PK_OFF, PK_CALLING, PK_UP, PK_ENDING };
enum { PKL_SYS, PKL_RX, PKL_TX, PKL_UI, PKL_UITX };	// the terminal's lines: news, what came and went over the link, what was
							// said to everyone, by others and from here
enum { PKW_NONE, PKW_MEMO, PKW_MAIL };	// what a UI frame is, when it isn't for the terminal
typedef struct {
	void *ctx;
	bool (*send)(void *ctx, const uint8_t *f, int n);	// a frame for the radio
	uint32_t (*ms)(void *ctx);				// a clock that only goes forward
	uint32_t (*rnd)(void *ctx);
	uint32_t (*utc)(void *ctx);				// the time, seconds since 2000; 0 not known
	void (*when)(void *ctx, char *b, size_t n, uint32_t utc);	// ... as the mailbox writes it
	void (*line)(void *ctx, int kind, const char *peer, const char *text, int n, bool more, bool open);
						// for the terminal. open: its end hasn't come; more: this goes on from one like that
	void (*frame)(void *ctx, bool ours, const pk_frame_t *f, const uint8_t *raw, int n);	// each that goes and each heard
	void (*heard)(void *ctx, const pk_frame_t *f);		// each of another station's
	int (*what)(void *ctx, const pk_frame_t *f);		// PKW_*. NULL: none are
	void (*taken)(void *ctx, int what, const pk_frame_t *f);	// one that is one of those, once it has been through its digipeaters
								// (a mail's always: it knows its own way)
	void (*ui)(void *ctx, const pk_frame_t *f);		// each UI frame heard: APRS is in them
	void (*moved)(void *ctx);				// a link's state, or the mailbox
} pk_io_t;
typedef struct {
	uint8_t term_ssid, box_ssid;
	bool box_on;
	ax25_addr_t to;			// what is said to everyone goes to this
	ax25_addr_t via[AX25_MAX_DIGIS];
	uint8_t nvia;
	char beacon[PK_TEXT + 1];	// "": none
	uint16_t beacon_min;		// 0: none
} pk_setup_t;

#define PK_LINKS	3		// the terminal's, and two callers of the mailbox at a time
#define PK_QUEUE	8192		// bytes of text a link has room for
typedef struct {
	uint8_t role, state;
	ax25_addr_t local, remote, via[AX25_MAX_DIGIS];
	uint8_t nvia;
	uint8_t vs, vr, va;		// what we send next, what comes next, and the oldest they haven't acknowledged
	struct { bool out; uint8_t n; uint8_t b[PK_TEXT]; } sent[8];	// by its number, until it is acknowledged
	uint8_t q[PK_QUEUE];		// text waiting to go
	uint16_t q_at, q_n;
	bool t1_on, t3_on;
	uint32_t t1, t3;
	uint8_t tries;
	bool fresh;			// they called, and nothing has shown yet that they know it was answered
	bool their_busy, rejected, asking, owe, open, bye, cr;
	uint32_t last_rx;
	char rx[256];			// what has come of a line
	int nrx;
	char why[72];			// it ended because ..
	// ... with a caller of the mailbox
	uint8_t at;			// a command, a subject or a message is to come
	char to[PK_CALL], subject[PB_SUBJECT + 1];
	char *body;
	int nbody;
} pk_link_t;
typedef struct {
	pk_io_t io;
	pk_setup_t set;
	bool known;			// the radio's callsign is
	ax25_addr_t me;			// ... with the SSID its APRS has
	bool on;			// packet is on for whoever has the P4 (not only for a memo, or mail)
	bool beacon_on;
	uint32_t beacon_at;
	pk_link_t link[PK_LINKS];	// the first is the terminal's
	pb_t *box;
} pk_t;

void pk_init(pk_t *e, const pk_io_t *io, pb_t *box);
void pk_set(pk_t *e, const pk_setup_t *s);
void pk_call(pk_t *e, const char *call);	// the radio's callsign, "" none
void pk_power(pk_t *e, bool on);		// packet turned on or off
void pk_drop(pk_t *e, const char *why);		// every link ends at once, and nothing is sent: the radio has gone, packet is off
void pk_receive(pk_t *e, const uint8_t *b, int n);
void pk_tick(pk_t *e);				// often: its timers
// What is typed. NULL: done, else why it can't be, in words
const char *pk_connect(pk_t *e, const char *call, const char *via);
void pk_disconnect(pk_t *e);
const char *pk_say(pk_t *e, const char *text);	// a line: down the link, or to everyone when there is none
int pk_waiting(const pk_link_t *l);		// bytes of text not yet acknowledged
bool pk_mine(const pk_t *e, const char *call);	// one of ours, whatever its SSID

#endif
