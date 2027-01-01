// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The link: messages in and out, the speed header before every burst, the receiver choosing the next level in its
// acknowledgement, selective repeat. It knows nothing of the radio chip: the radio task (the PHY) asks it what to send
// and tells it what it heard, with the time in milliseconds. One task calls it (no locking inside).
//
// How a reliable message goes (docs/air-link.md):
//  1. The sender's header, on the calling level, names the level of the blocks that follow, their number and size.
//  2. The blocks follow at that level a few milliseconds later; every radio that heard the header knows how long the
//     channel is busy.
//  3. The receiver answers with an ACK header on the calling level: which blocks arrived, the signal, and the level
//     it wants next. Up one rung when the signal has margin, down after two lost blocks.
//  4. No ACK: the sender tries again a rung lower. Unknown stations are called on the calling level; a station whose
//     top level is the shared level (a DM-32UV) is only ever sent the shared level.
#ifndef TL_LINK_H
#define TL_LINK_H

#include "tl_frame.h"

#define TL_MAX_OUT	8		// messages queued
#define TL_MAX_IN	4		// messages being put together
#define TL_MAX_PEERS	24
#define TL_MAX_DONE	24		// messages that came lately: none is given on twice (a relay's copy comes after the first)
#define TL_MAX_RANGES	24
#define TL_MAX_MSG	(256u * 1024u)
#define TL_MAX_TRIES	6		// bursts in a row with nothing acknowledged
#define TL_ACK_DELAY_MS	25		// after a burst ends, before its ACK
// A station whose top level is the shared level sends and hears through an FM radio's audio path (a handheld with a
// computer on its cable): its transmitter and its receive path take longer to turn around than a LilyGO's chip does
#define TL_FM_ACK_DELAY_MS	150		// after its burst ends, before our ACK: its receive path is back by then
#define TL_FM_ACK_PREAMBLE	480		// ... and our ACK header's preamble, chips (240 ms): wherever its receiver
						// joins, it still has the sync ahead of it
#define TL_FM_ACK_WAIT_MS	500		// its own ACK of a burst of ours comes this much later: its transmitter's
						// start and a 200 ms lead-in before the header
#define TL_MAX_BURST_MS	9000u		// one burst's blocks, at most (far inside the owner's 2 min 30 s on the air)
#define TL_SLOW_MOST	5		// (tl_link_set_air_max)
// ---- Relays (docs/air-link.md, 9) ----
// (here and not in tl_frame.h, which is the DM-32UV's too: that has nothing to do with either)
#define TL_HF_RELAYED	0x02		// a header's flag: a relay's copy of somebody else's burst; the callsigns are theirs
#define TL_HF_RELAY	0x04		// ... and this one: the burst's own sender is a relay
#define TL_ACK_BACK	255		// an ACK has no flags: this for the signal it tells of when a relay hands it back (0: not known, an FM radio's)
#define TL_RELAY_NEAR_MS 2700000u	// one that was heard this lately is still there: its turn is kept free for it
#define TL_RELAY_SLOT_MS 45		// it repeats what is for everybody within this of the burst's end

// A message of ours: queued, a burst going, sent once (UI), acknowledged whole, given up or cancelled, or ended
// because the rest of it couldn't fit in its time on the air (tl_link_set_air_max)
enum { TL_ST_QUEUED, TL_ST_SENDING, TL_ST_SENT, TL_ST_DELIVERED, TL_ST_FAILED, TL_ST_NO_AIR };

typedef struct {
	char call[TL_CALL_LEN];
	uint8_t top;		// their top level, from their headers
	uint8_t level;		// the level to send them at, from their last ACK
	int16_t rssi;		// dBm when last heard
	uint32_t heard_ms;
	uint8_t fails;
	bool used;
	bool asked;		// its ACK has named a level
	bool steady;		// ... its last one, to a burst that had come whole, and nothing faster: that is what the way can do
	uint8_t good;		// the level that the last of those to a whole burst named. (level can be lower for a while, after losses)
	bool relayed;		// it is heard through a relay, not from itself (rssi is the relay's signal then)
	bool relay;		// it is one itself
	uint32_t direct_ms;	// when it was last heard from itself (0: never)
} tl_peer_t;

typedef struct {
	uint32_t a, b;		// [a, b)
} tl_range_t;
typedef struct {
	tl_range_t r[TL_MAX_RANGES];
	uint8_t n;
} tl_rset_t;

typedef struct {
	char mycall[TL_CALL_LEN];
	uint8_t top;		// this radio's top level
	uint8_t calling;	// TL_L_SHARED (works with DM-32UVs) or TL_L_LORA7 (T-Decks only, farther)
	void *ctx;
	// A whole message arrived
	void (*deliver)(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len,
			uint8_t level, int rssi);
	// A message of ours moved on: TL_ST_*, bytes acknowledged so far, the level in use
	void (*status)(void *ctx, int handle, int state, uint32_t done, uint32_t total, uint8_t level);
	uint32_t (*rand32)(void *ctx);
} tl_cfg_t;

// What the radio sends: the header on the calling level, then nblk blocks of blen bytes at level
typedef struct {
	uint8_t calling;
	uint8_t hdr[TL_HDR_LEN];
	uint8_t level, nblk, blen;
	uint8_t *blk[TL_MAX_BLK];
	uint16_t hdr_pre;	// the header's preamble on the shared level, chips (0: TL_HDR_PREAMBLE): longer for an ACK to an
				// FM radio
} tl_tx_t;

// What the radio listens for after a header: nblk blocks of blen at level, until until_ms
typedef struct {
	uint8_t level, nblk, blen;
	uint32_t until_ms;
} tl_rxplan_t;

typedef struct {
	bool used;
	int handle;
	char dst[TL_CALL_LEN];
	uint8_t ptype, msg;
	bool reliable;
	uint8_t *data;
	uint32_t len;
	tl_rset_t todo;		// not yet acknowledged (reliable) or not yet sent (UI)
	uint8_t tries;
	uint32_t queued_ms;
	uint32_t air_ms;	// its bursts on the air so far, those sent again included
	uint32_t air_max_ms;	// ... at most (0: no limit)
	bool stop;		// cancelled while a burst of it was going: it ends at its next turn
	bool silent;		// its last burst had no answer at all: the next is a short one, to find out whether anybody is there
	uint8_t slow;		// bursts in a row that went although the rest wouldn't fit at their level, as that may be about to rise:
				// those since the first at the fastest of their levels,
	uint8_t slow_at;	// ... this one
} tl_out_t;

typedef struct {			// a burst of ours, and what of its message is in each block
	int oi, handle;		// whose: index in out[], and that one's handle
	uint8_t burst, level, nblk;
	uint32_t off[TL_MAX_BLK];
	uint16_t len[TL_MAX_BLK];
} tl_ours_t;

typedef struct {
	bool used;
	char src[TL_CALL_LEN], dst[TL_CALL_LEN];
	uint8_t msg, ptype, level;
	uint32_t total;
	uint8_t *buf;
	tl_rset_t have;
	uint32_t last_ms;
	int16_t rssi;
} tl_in_t;

typedef struct {
	char src[TL_CALL_LEN];
	uint8_t msg;
	uint32_t total;
	uint32_t ms;
} tl_done_t;

// ---- A relay: a radio that passes on what the others send ----------------------------------------------------------------
// It keeps one burst at a time and no messages, so "delivered" means what it always did: the station the message is for has it.
//   - A burst for everybody (UI: positions, APRS messages, weather, packets) is sent once more, as it was, marked TL_HF_RELAYED.
//   - A burst for one station (DATA: files, photos, voice memos, mail, texts) is sent once more only if that station didn't answer
//     it. The answer goes back the same way, and asks for no more than both halves of the way can do.
//   - Two that hear each other are left to it.
//   - With more than one relay about, each sends what is for everybody on once; what is for one station goes through the one that hears it
//     best, and another's turn is only when nobody answers that. Nothing goes through two of them in a row.
// Every radio that isn't one has tl_link_t.relay NULL. What goes on it is heard in relay->told
#define TL_RELAY_Q	6	// bursts for everybody that wait to be sent on
#define TL_RELAY_SEEN	24	// ... and those that were lately: none is sent on twice
#define TL_RELAY_PAIRS	16
#define TL_RELAY_HOLD_MS 45000u	// a burst for everybody that found no gap for so long is let go
#define TL_RELAY_LEAVE_MS 300000u	// two that were seen to hear each other are left to it for this long
#define TL_RELAY_KNOWN_MS 7200000u	// one that was heard here this lately can be sent to from here
typedef struct {
	tl_hdr_t h;
	uint16_t have;		// which of its blocks came
	int16_t rssi;		// how well, dBm
	uint8_t rest;		// its header's byte 15
	uint32_t at_ms, till_ms;	// when it goes, and after which it doesn't any more
	bool used;
	uint8_t blk[TL_MAX_BLK][255];	// as they are on the air (put right by their Reed-Solomon)
} tl_rburst_t;
typedef struct {		// one that was passed on, for a screen
	uint32_t ms;
	char src[TL_CALL_LEN], dst[TL_CALL_LEN];
	uint8_t kind;		// TL_K_*
	uint8_t ptype;		// TL_PT_* of its first block (0: an answer)
} tl_relayed_t;
typedef struct {
	tl_rburst_t in;		// the burst that is being heard
	tl_rburst_t q[TL_RELAY_Q];
	struct { char src[TL_CALL_LEN]; uint8_t kind, burst; uint32_t ms; } seen[TL_RELAY_SEEN];
	uint8_t seen_next;
	struct { char a[TL_CALL_LEN], b[TL_CALL_LEN]; uint32_t ms; } pair[TL_RELAY_PAIRS];	// a gets b's answers by itself: when that was last seen
	struct {		// a burst for one station, from when it was heard until its answer is back
		enum { TL_RX_NONE, TL_RX_WAIT, TL_RX_GO, TL_RX_SENT, TL_RX_BACK } st;
		tl_rburst_t b;
		uint16_t got;	// what its station has of it, by its answers
		uint8_t sent;	// how often it was sent on,
		uint8_t backs;	// ... and its answer handed back
		bool second;	// another relay sends it on: this one's turn is when nobody answers that
		uint8_t a_level;	// the level its sender could send at, by how it was heard here
		tl_hdr_t ack;	// the answer that goes back
	} x;
	int qi;			// the one of q that is on the air
	uint32_t n_all, n_one, n_back, n_lost;	// bursts sent on for everybody, for one station, answers handed back; let go unsent
	uint32_t clash_ms;	// another radio here goes by this relay's own name: when that was last heard (0: never)
	void (*told)(void *ctx, const tl_relayed_t *r);
	void *ctx;
} tl_relay_t;

typedef struct {
	tl_cfg_t cfg;
	tl_relay_t *relay;	// this radio is one (tl_link_set_relay), or NULL
	uint32_t relay_ms;	// a relay was last heard (0: never)
	char relay_call[TL_CALL_LEN];	// ... and what it is called, once it said so itself
	tl_out_t out[TL_MAX_OUT];
	tl_in_t in[TL_MAX_IN];
	tl_done_t done[TL_MAX_DONE];
	uint8_t done_next;
	tl_peer_t peers[TL_MAX_PEERS];
	int next_handle;
	uint8_t next_msg, next_burst;
	tl_ours_t made;		// the one in tx
	struct {		// our last burst for one station
		bool active;	// its ACK is waited for, until ack_by. (One that comes later still counts, until the next burst has gone)
		uint32_t ack_by;
		tl_ours_t b;	// nblk 0: it has been answered
	} wait;
	struct {		// a burst we're hearing
		bool active, for_us;
		bool mine;	// ... for us or for everybody: what is in it is taken
		bool keep;	// ... it is sent on (a relay)
		tl_hdr_t h;
		uint16_t bitmap;
		int rssi_sum, rssi_n, hdr_rssi;
		uint32_t end_ms;	// when all of its blocks have had their time
	} rx;
	struct {		// the last burst that was heard from one of the others, to another or to us
		char src[TL_CALL_LEN], dst[TL_CALL_LEN];
		uint8_t burst, nblk;
		bool more;	// its message goes on, by what its header says or the length of its blocks
	} others;
	struct {		// an ACK to send
		bool due;
		tl_hdr_t h;
		uint32_t at_ms;
		uint16_t pre;	// its header's preamble (tl_tx_t.hdr_pre)
		bool relayed;	// to a burst that came through a relay: that hands it on
	} ack;
	struct {		// the last burst that was answered, and what had come of it
		char src[TL_CALL_LEN];
		uint8_t burst, nblk;
		uint16_t bitmap;
		uint32_t ms;
	} had;
	uint32_t busy_until, backoff_until;
	int noise_dbm;		// idle noise on the calling level (0: not measured)
	uint8_t blkbuf[TL_MAX_BLK][255];
	tl_tx_t tx;
	enum { TL_TX_NONE, TL_TX_DATA, TL_TX_UI, TL_TX_ACK, TL_TX_RELAY } tx_what;
	int tx_oi;
	bool tx_ack_relayed;	// the ACK in tx is to a burst that came through a relay
	uint32_t tx_air_ms;	// the burst in tx on the air, header and blocks
	uint8_t last_level;	// the level of the last burst to or from anyone
	int16_t last_rssi;
	uint32_t stat_tx, stat_rx, stat_bad_hdr, stat_bad_blk;
} tl_link_t;

void tl_link_init(tl_link_t *L, const tl_cfg_t *cfg);
// Gives back the memory a link holds (messages waiting to go, and ones partly received) before it is set up again
// or done with. A radio sets its one link up once and never needs this; the tests set theirs up many times
void tl_link_free(tl_link_t *L);
void tl_link_set_call(tl_link_t *L, const char *call);
void tl_link_set_levels(tl_link_t *L, uint8_t calling, uint8_t top);
void tl_link_set_noise(tl_link_t *L, int dbm);
// This radio is a relay from now on, with *r for what it keeps (some 37 KB; cleared here, so told and ctx go in afterwards), or none any
// more (NULL). It can be told either at any time
void tl_link_set_relay(tl_link_t *L, tl_relay_t *r);
bool tl_link_relay_near(const tl_link_t *L, uint32_t now);	// one was heard lately

// Queues a message. reliable: acknowledged, at the level the receiver asks for (to one station); otherwise sent once
// on the calling level for everyone in range (UI, like an APRS frame). Returns a handle > 0, or -1 (queue full, too
// big, or a reliable message to everyone)
int tl_link_send(tl_link_t *L, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len, bool reliable,
		 uint32_t now);
// Ends a message with TL_ST_FAILED: now, or after the burst of it that is on the air and that burst's answer. False:
// no such message
bool tl_link_cancel(tl_link_t *L, int handle);
unsigned tl_link_queued(const tl_link_t *L);

// A message's bursts may add up to ms on the air at most (0: no limit). It ends with TL_ST_NO_AIR instead of a burst
// that would run over, or as soon as the rest couldn't fit at the level in use even with nothing lost: so a file too
// big for a slow station costs one short burst, not its whole time. Where that level is still on its way up, or was taken
// down by what was lost lately, the one that it leads to counts, for as long as it gets there: TL_SLOW_MOST bursts at most
// that are no faster than the ones before
bool tl_link_set_air_max(tl_link_t *L, int handle, uint32_t ms);
uint32_t tl_link_air_ms(const tl_link_t *L, int handle);	// its time on the air so far (0: no such message)
// The least time len bytes are on the air in bursts at level behind headers on calling: every block once. first: the
// first burst's blocks at most (0: as many as a burst holds)
uint32_t tl_least_air_ms(uint8_t calling, uint8_t level, uint32_t len, unsigned first);
// ... to call, as far as is known now. What might fit isn't refused: a station that hasn't named a level yet and may have
// fast ones is reckoned at the fastest both ends could use after a short first burst, and one whose level is still on its way
// up, or was taken down by what was lost lately, at what its signal here is good for, by way of the levels up to that
uint32_t tl_link_least_air_ms(const tl_link_t *L, const char *call, uint32_t len);

// The radio, listening on the calling level, asks whether to send now. True: send *tx, then call tl_link_tx_done
bool tl_link_poll(tl_link_t *L, uint32_t now, tl_tx_t **tx);
// Before that, while a packet is on its way in: nobody is taken for silent whose answer that may be. (It matters while an answer is waited
// for, and on a relay)
void tl_link_arriving(tl_link_t *L, uint32_t now);
// The radio heard the channel busy just before sending: back off and try later
void tl_link_tx_deferred(tl_link_t *L, uint32_t now);
void tl_link_tx_done(tl_link_t *L, uint32_t now);

// A header on the calling level: decoded bytes (24) with Manchester erasure flags (or NULL). True: listen for blocks
bool tl_link_rx_header(tl_link_t *L, uint8_t *buf, const uint8_t *bad, int rssi, uint32_t now, tl_rxplan_t *plan);
void tl_link_rx_block(tl_link_t *L, uint8_t *buf, const uint8_t *bad, int rssi, uint32_t now);
// Done listening for blocks (all came, or until_ms passed)
void tl_link_rx_end(tl_link_t *L, uint32_t now);

// The milliseconds until the link wants tl_link_poll again (a timer), at most max
uint32_t tl_link_next_ms(const tl_link_t *L, uint32_t now, uint32_t max);

const tl_peer_t *tl_link_peer(const tl_link_t *L, const char *call);
// What there is to say of the way it is heard, after its signal on a line: that it is a relay, or that it comes through one, whose signal that is then
static inline const char *tl_peer_way(const tl_peer_t *p) { return p->relay ? ", a relay" : p->relayed ? ", through a relay" : ""; }
// The level a reliable message to call would start at,
uint8_t tl_link_level_for(const tl_link_t *L, const char *call);
// ... and the one that most of a big one would go at, as tl_link_least_air_ms reckons
uint8_t tl_link_leads_to(const tl_link_t *L, const char *call);

// The receiver's choice. cur: the level the burst came at; cap: the highest level both ends have; rssi in dBm;
// noise_over: how far the measured noise is above the thermal floor, dB; nblk blocks sent, nok of them arrived
uint8_t tl_next_level(uint8_t cur, uint8_t cap, int rssi, int noise_over, unsigned nblk, unsigned nok);
// ... with the slowest rung it may name (tl_floor_rung of the calling level: tl_next_level's is LoRa SF9's)
uint8_t tl_next_level_from(int floor, uint8_t cur, uint8_t cap, int rssi, int noise_over, unsigned nblk, unsigned nok);
// Around a relay there are some who don't hear each other, so two send at once now and then, and what that costs isn't the signal's doing. While
// half of a burst comes its next level goes by its strength alone then: nok as that function is to have it
unsigned tl_relay_nok(unsigned nblk, unsigned nok);
// How long a relay listens, after an answer's time, whether something has begun: a LoRa preamble takes a while to be told from noise
uint32_t tl_relay_guard_ms(uint8_t calling);

// ---- Between tl_link.c and tl_relay.c -------------------------------------------------------------------------------------
bool tl_relay_takes(tl_link_t *L, const tl_hdr_t *h, uint8_t rest, uint32_t now);	// a burst's header: its blocks are to be kept
void tl_relay_block(tl_link_t *L, unsigned idx, const uint8_t *raw);
void tl_relay_end(tl_link_t *L, uint32_t end, uint32_t now);	// end: when all of its blocks had their time
void tl_relay_answer(tl_link_t *L, const tl_hdr_t *ack, uint32_t now);	// an ACK that isn't for this radio
void tl_relay_arriving(tl_relay_t *r, uint32_t until);	// (tl_link_arriving)
bool tl_relay_busy(const tl_link_t *L);	// something of others is in hand: its own waits
bool tl_relay_poll(tl_link_t *L, uint32_t now);	// true: L->tx is to go
void tl_relay_deferred(tl_link_t *L, uint32_t now);
void tl_relay_sent(tl_link_t *L, uint32_t now);
uint32_t tl_relay_next(const tl_link_t *L, uint32_t now, uint32_t max);
uint32_t tl_link_fm_ms(const tl_link_t *L, const tl_hdr_t *h);	// how much later than a LilyGO radio's the answer to that burst comes
int tl_link_noise_over(const tl_link_t *L);	// the measured noise over the thermal floor, dB
uint8_t tl_link_cap(uint8_t a, uint8_t b);	// the lower of two top levels

// Range sets (shared with tests)
void tl_rset_clear(tl_rset_t *s);
bool tl_rset_add(tl_rset_t *s, uint32_t a, uint32_t b);
void tl_rset_sub(tl_rset_t *s, uint32_t a, uint32_t b);
bool tl_rset_covers(const tl_rset_t *s, uint32_t a, uint32_t b);
uint32_t tl_rset_total(const tl_rset_t *s);

#endif
