// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Messages and files between two stations over DMR data, each one acknowledged: what Tropo Pi does (its pi/dmr_link.py), so the
// P4 can talk to one. The radio (../dm32_dgram.c) sends each datagram as confirmed data: the other radio acknowledges it, or it is
// tried again, and it says how each ended. On top of that the other station answers with a receipt once it has all of a message
// or file, checked: the radio's acknowledgment says the other radio has a piece, the receipt says the station has all of it.
//
// Within the amateur licence: every datagram begins with our callsign in plain text (the radio sends no other), nothing is encrypted,
// its first line says in plain text what it is, the format is written up where anyone can read it (Tropo Pi's guide, "DMR data"),
// and nothing of ours is on the air for more than 2.5 minutes: a piece goes only if it still fits with every try it may take. It
// answers by itself, with a receipt, only stations of its own callsign.
//
// The format, version 1. A datagram is UDP from port 40380 to port 40380, 568 bytes at most: a line of text, a line feed, the body:
//   <CALL> TP1 M <num>                                      a message: its text, UTF-8, 500 bytes at most
//   <CALL> TP1 F <num> <i> <n> <bytes> <crc> [<k> <name>]   piece i of n of a file of so many bytes as it travels, their CRC-32 in
//                                                           hex; the piece: 480 bytes, the last one the rest. Piece 0 names it:
//                                                           k is P (a photo, WebP), Z (raw DEFLATE) or B (as it is)
//   <CALL> TP1 T <num> <i> <n>                              piece i of n of a test: filler
//   <CALL> TP1 R <num> M  |  F ok  |  F bad  |  F miss <count>  |  T <got>       a receipt
//   <CALL> TP1 E                                            a frame of a mail check-in
#ifndef DMRDATA_H
#define DMRDATA_H

#include "ddbox.h"

#define DG_PORT		40380
#define DG_PAYLOAD	568
#define DG_TEXT		500		// a message, bytes
#define DG_PIECE	480
#define DG_FILE		(16 * 1024)	// a file as it travels
#define DG_NAME		40
#define DG_WINDOW	2		// pieces with the radio at once
#define DG_AIR_MS	150000u		// one message or file on the air, all told
#define DG_SPEED	10		// datagrams of the speed test

enum { DG_DELIVERED, DG_NOT_DELIVERED, DG_DROPPED };	// how the radio says one ended
#define DG_NO_END	99		// ... and what is said of one that it never said the end of
#define DG_CANCELED	6		// ... and of one that went with its data mode

enum { DGR_PIECE, DGR_RECEIPT, DGR_MAIL };
typedef struct dg_ref { uint8_t what, piece; uint32_t serial; } dg_ref_t;
typedef struct dg_out {			// one for the radio
	uint32_t dst;
	bool confirmed;
	dg_ref_t ref;
	int n;
	uint8_t b[DG_PAYLOAD];
} dg_out_t;

// The test of the link, as the page shows it
enum { DGT_NONE, DGT_QUEUED, DGT_RUNNING, DGT_WAITING, DGT_DONE, DGT_FAILED };
typedef struct {
	uint8_t state;			// DGT_*
	bool speed;			// ten full datagrams; else a short one
	uint8_t pieces, acked;
	int8_t rcpt;			// how many the other station says came: -1 it didn't say
	uint16_t num, bytes;
	uint32_t peer;
	uint32_t ack_ms, rcpt_ms, air_ms;	// from the first given to the radio to the last acknowledged; from there to its receipt
	char why[DD_WHY];
} dg_test_t;

#define DG_COMING	4		// files and tests coming at once
#define DG_CALLS	24
typedef struct {
	uint32_t src, row, last_ms;
	uint32_t size, crc;
	uint64_t got;			// a bit for each piece that is here
	uint16_t num;
	uint8_t n;
	bool on, test, again, whole, mine;
	char k, name[DG_NAME + 1];
	uint8_t b[DG_FILE];
} dg_in_t;

typedef struct {
	uint32_t (*ms)(void);
	uint32_t (*utc)(void);
	void (*mail)(uint32_t src, const char *call, const uint8_t *f, int n);	// a mail check-in's frame has come
} dg_io_t;

typedef struct {
	const dg_io_t *io;
	dd_box_t *box;
	bool on;			// messages and files are on for whoever has the P4
	char call[8];			// ours, without its number, from the radio; "" none
	uint32_t own_id;
	int tries, block;		// the radio's
	struct { uint32_t dst, serial; uint8_t n; char line[56]; } rcpt[8];	// receipts to go: before anything else
	int nrcpt;
	uint32_t serial;
	struct { uint32_t serial, worst; bool ended; } side[8];	// receipts with the radio, and those ended since it last said its air time
	int nside;
	struct {			// ours that goes now
		bool on, test;
		uint32_t row, serial, dst, first_ms, air_ms;
		uint64_t out, stale;	// pieces with the radio; pieces ended since it last said its air time
		uint16_t num;
		uint8_t n, next, acked;
		bool begun;
		int size;		// of its file, or of a test's datagram
		uint32_t crc;
		char k, name[DG_NAME + 1];
	} a;
	struct { bool on, test; uint32_t row, air_ms; } settling;	// just acknowledged: the radio's next count of air time is still its
	struct { bool on, test; uint32_t peer, row, since; uint16_t num; } waiting[8];	// acknowledged: the receipt is to come
	dg_test_t test;
	bool test_wanted;
	dg_in_t in[DG_COMING];
	struct { uint32_t id; char call[8]; } calls[DG_CALLS];	// who has been heard, by their DMR ID; the last one first
	int ncalls;
	bool air_known;
	uint32_t air_last;
	bool poll_now;			// the radio is to be asked how it is at once: the air time of what has just ended
	uint32_t look_ms, last_num;
	uint32_t want, have;		// the message whose file is asked for; and the one it is here for
	int nblob;
	char blob_k;
	uint8_t blob[DG_FILE];
	bool moved;			// something the page shows, that is not in the box
} dg_t;

void dg_init(dg_t *g, const dg_io_t *io, dd_box_t *box, uint32_t seed);
void dg_on(dg_t *g, bool on);		// off: what was waiting or going has failed
bool dg_call_ok(const char *call);
// The radio, as it is found: its callsign, its DMR ID, how often it tries one, and the bytes of a datagram one block of its carries
void dg_radio(dg_t *g, const char *call, uint32_t own_id, int tries, int block);
void dg_air(dg_t *g, uint32_t total_ms);	// ... and how long its data has been on the air, all told
void dg_over(dg_t *g, const char *why);	// nothing more can go: what was going has failed
bool dg_next(dg_t *g, dg_out_t *o);	// what is to go to the radio next: then one of these three
void dg_handed(dg_t *g, const dg_ref_t *r, int n);	// it has it (n: its payload)
void dg_refused(dg_t *g, const dg_ref_t *r, const char *why);	// it won't, and wouldn't the next time either
void dg_ended(dg_t *g, const dg_ref_t *r, int how, int detail);	// one it had has ended
void dg_receive(dg_t *g, uint32_t src, uint16_t sport, uint16_t dport, const uint8_t *p, int n);
void dg_tick(dg_t *g);
bool dg_busy(const dg_t *g);
const char *dg_dropped(int detail);	// why the radio let one go, in words
const char *dg_try(dg_t *g, bool speed, uint32_t peer);	// tests the link. NULL, or why it can't
void dg_try_stop(dg_t *g);
void dg_stop(dg_t *g, uint32_t row);	// that message or file goes no further
const char *dg_who(const dg_t *g, uint32_t id);	// the callsign last heard from that radio, or NULL

// Files, which take a while to read and write: not here. The file of which message is wanted (0 none), as it travels ...
uint32_t dg_wants(const dg_t *g);
void dg_file(dg_t *g, uint32_t row, char k, const uint8_t *b, int n);	// n 0: it has gone
// ... and one that has come, checked: to be unpacked and kept. Its place, or -1; and then how that went (why NULL: it is kept)
int dg_came(const dg_t *g);
void dg_kept(dg_t *g, int i, const char *file, uint32_t orig, int w, int h, const char *why);

// About how long that many bytes are on the air when nothing is lost
uint32_t dg_air_ms(const dg_t *g, int bytes);
// A file's name as it travels: no folders, nothing that isn't a letter, at most max bytes of UTF-8, its ending kept
void dg_clean_name(char *out, int max, const char *name);

#endif
