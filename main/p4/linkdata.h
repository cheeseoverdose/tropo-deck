// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Messages and files over the 70 cm link through the DM-32UV: what Tropo Pi does (its pi/tlink.py). The link is one channel shared by
// radios of several speeds (docs/air-link.md): every transmission begins with a short header on the level all of them hear, which says
// who sends, to whom, and how fast the blocks after it are. A DM-32UV has that level alone, 1 kbit/s through its FM side; two LilyGO
// radios go faster between themselves.
//
// The radio (../dm32_70cm.c) does what has to be quick: it takes the bursts sent to its callsign, acknowledges each at once, and
// hands on every header it hears and those bursts' blocks. The rest is here: a message cut into blocks and bursts, sent again where
// the other radio's acknowledgment says a block didn't come, and given up after six bursts with nothing new acknowledged; and the
// blocks heard put together again. One message is on the air for 2.5 minutes at most, repeats included. Nothing is encrypted, and
// every header has both callsigns in plain text
#ifndef LINKDATA_H
#define LINKDATA_H

#include "ddbox.h"

#define LK_TEXT		600		// a message, bytes
#define LK_FILE		10240		// a file: most of the time one message may have on the air through an FM radio
#define LK_CAP		100		// bytes of a message in a block
#define LK_BURST	4		// blocks in a burst
#define LK_SLOT		112		// a block's room on the radio
#define LK_AIR_MS	150000u
#define LK_ALL		"QST"		// everyone
#define LK_HZ		432650000u	// the link's channel until it is set: New Zealand's band plan's packet and data frequency
#define LK_HZ_MIN	430000000u
#define LK_HZ_MAX	440000000u

enum { LKK_DATA = 1, LKK_UI, LKK_ACK };		// what a header is of
enum { LKP_AX25 = 1, LKP_MAIL, LKP_OBJECT, LKP_FILE, LKP_TEXT };	// what a message is
typedef struct lk_head {		// a header as the radio hands it on
	uint8_t kind, level, top, nblk, blen, burst, flags, rssi;
	uint16_t bitmap;
	char src[11], dst[11];
} lk_head_t;
typedef struct lk_block {		// ... and a block
	uint8_t idx, msg, ptype;
	uint32_t offset, total;
	int n;
	const uint8_t *data;
} lk_block_t;
typedef struct lk_burst {		// a burst for the radio
	uint8_t kind, no, flags, blen, n;
	char dst[11];
	uint8_t len[LK_BURST], slot[LK_BURST][LK_SLOT];
} lk_burst_t;

#define LK_PEERS	24
typedef struct { char call[11]; uint8_t top, level; bool acked; uint32_t ms; } lk_peer_t;

typedef struct {
	uint32_t (*ms)(void);
	uint32_t (*utc)(void);
	uint32_t (*rnd)(void);
	void (*mail)(const char *src, const uint8_t *f, int n);	// a mail check-in's frame has come
	void (*posted)(bool there, const char *why, uint32_t air_ms);	// ... one of ours has ended: the other radio has all of it, or (why) not
} lk_io_t;

#define LK_COMING	4		// messages put together at once
#define LK_PARTS	48
#define LK_MESSAGE	(LK_FILE + 80)
#define LK_MAIL		320		// a mail check-in's frame
typedef struct {
	bool on, whole;
	char src[11], dst[11];
	uint8_t msg, ptype;
	uint32_t total, row, ms;
	int parts;
	struct { uint32_t from, to; } part[LK_PARTS];	// what is here of it, in order
	uint8_t *b;
} lk_in_t;

typedef struct lk {
	const lk_io_t *io;
	dd_box_t *box;
	bool on;
	char call[11];			// ours, with its number, from the radio; "" none
	int blocks;			// in a burst, at the most
	struct {			// ours that goes now
		bool on, reliable, mail;
		uint32_t row, air_ms, most;	// most: that long on the air, and no longer
		char dst[11];
		uint8_t ptype, msg;
		int n, nblocks, tries;
		uint8_t is[LK_MESSAGE / LK_CAP + 1];	// of each block: 1 there, 2 it has been on the air
	} o;
	uint8_t data[LK_MESSAGE];
	struct { uint8_t state, no, n, blen; uint8_t blk[LK_BURST]; uint32_t ms, air; bool counted; } b;	// its burst
	struct { bool on; char dst[11]; int n; uint32_t most; uint8_t b[LK_MAIL]; } post;	// a mail check-in's frame that is to go next
	bool hold;			// a check-in goes on: messages and files of ours wait for its end
	uint32_t wait_from, wait_ms;	// none before that long after then
	uint8_t next_msg, next_no;
	lk_in_t in[LK_COMING];
	struct { char src[11]; uint8_t msg; uint32_t total, ms; } done[24];	// delivered: its blocks sent again are not a new one
	int ndone;
	lk_peer_t peer[LK_PEERS];	// who has been heard, the last one first
	int npeers;
	lk_head_t head;			// the blocks that follow are its
	bool headed;
	uint32_t want, have;
	int nfile;
	char fname[DD_NAME + 1];
	uint8_t file[LK_FILE];
	bool moved;
} lk_t;

void lk_init(lk_t *g, const lk_io_t *io, dd_box_t *box);
void lk_on(lk_t *g, bool on);
// A callsign as the link carries it: capitals, an SSID of 0 left off. False: it can't
bool lk_norm(char out[11], const char *call);
void lk_radio(lk_t *g, const char *call, int blocks);
void lk_over(lk_t *g, const char *why);	// nothing more can go: what was going has failed
bool lk_next(lk_t *g, lk_burst_t *b);	// the burst for the radio now: the same one until one of these two
void lk_taken(lk_t *g);			// it has it,
void lk_refused(lk_t *g, const char *why);	// or never will
void lk_ended(lk_t *g, bool sent);	// it has been on the air; or couldn't be: the channel stayed busy
void lk_header(lk_t *g, const lk_head_t *h);
void lk_block(lk_t *g, const lk_block_t *b);
void lk_tick(lk_t *g);
bool lk_busy(const lk_t *g);
bool lk_coming(const lk_t *g);
void lk_stop(lk_t *g, uint32_t row);
// A mail check-in's frame, for one station, most ms of it on the air at the most, blocks sent again and all. One at a time: false,
// there is one. lk_io_t's posted says how it went
bool lk_post(lk_t *g, const char *dst, const uint8_t *f, int n, uint32_t most);
void lk_unpost(lk_t *g);		// it doesn't go, or no further
const char *lk_level(int level);	// "15 kbit/s"

// As dmrdata.h has it: the file of which message is wanted, and one that has come
uint32_t lk_wants(const lk_t *g);
void lk_file(lk_t *g, uint32_t row, const char *name, const uint8_t *b, int n);
int lk_came(const lk_t *g);
void lk_kept(lk_t *g, int i, const char *name, const char *file, uint32_t size, int kind, int w, int h, const char *why);

// The least time that many bytes are on the air; and about how long they take through two FM radios, acknowledgments and all
uint32_t lk_air_ms(int bytes, bool all);
uint32_t lk_takes_ms(int bytes);

#endif
