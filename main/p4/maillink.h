// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Mail over the radio between a field station and its home station: the check-in, as Tropo Pi has it (its pi/mail_link.py; its
// pi/README.md, "The mail format"), so that a P4 in the field checks in with a Pi at home. The field station begins it; the home
// station only ever answers, within one that its field station began. Where the two can't hear each other a third station of the same
// callsign, the relay, sends each one's turn on to the other once it is over.
//
// Every frame is an AX.25 UI frame (protocol F0) from our own callsign, to our own other station. As packets on an FM channel that is
// what goes out; over DMR data and the 70 cm link each travels as one datagram or message of those. What follows the callsigns:
//
//   "MAIL", u8 version (1), a letter: what it is, u16 which check-in, u8 which turn of it, u8 how many more frames follow in this turn
//   H  the field's hello, in parts: u8 which, u8 of how many, then that part of: a line of text, a zero, and packed JSON: what it sends,
//      what it wants first, what it has
//   L  the home's list, in the same way: what it sends now, what it has, what else waits there
//   P  a piece of an email (mailfmt.h): u16 which email, u16 which piece, up to 232 bytes
//   O  over, the turn is the other's: u8 flags, then a report on the other's emails: which pieces are missing
//   B  the field's goodbye, with what it has
//
// A turn's pieces are on the air for 20 s at the most, and each station's frames of one check-in for 2.5 minutes, half that each
// through a relay, which sends both's. Nothing is encrypted.
//
// Nothing here knows the radio, the files or the screens: whoever has it (dmmail.c) gives it those (ml_io_t), and calls it with the
// lock held. This is the field station's side and the relay's; the home station is a Tropo Pi, on the internet
#ifndef MAILLINK_H
#define MAILLINK_H

#include "mailfmt.h"
#include "pkt.h"

#define ML_CHECKIN_MS	150000u		// one station's frames in one check-in
#define ML_EMAILS	12		// each way in one
#define ML_OUT		20		// ... from so many that wait
#define ML_PIECES	((MF_EMAIL + MF_PIECE - 1) / MF_PIECE)
#define ML_BITS		((ML_PIECES + 7) / 8)
#define ML_FRAME	300		// the longest of ours, and more
#define ML_PLAN		44		// frames in one turn
#define ML_WAITING	10
#define ML_WANT		20
#define ML_REST		5
#define ML_WHO		42
#define ML_SUBJECT	64
#define ML_WHY		150

enum { ML_FM, ML_DMR, ML_70CM };		// how its frames travel
enum { MLR_OFF, MLR_FIELD, MLR_RELAY };
enum { MLT_OFF, MLT_AUTO, MLT_ALWAYS };		// through the relay; auto: directly first, or as it worked the last time
enum { MLS_NONE, MLS_CALLING, MLS_GOING, MLS_PASSING, MLS_DONE, MLS_STOPPED, MLS_FAILED };

typedef struct {
	uint8_t role, way, through;
	ax25_addr_t me, field, home, relay;
	uint32_t frame_ms;			// one of the other side's frames at the most, and the gap to the next
	uint32_t (*air)(int bytes);		// a frame's time on the air this way, by its bytes without the check sum
} ml_setup_t;

typedef struct {				// one of ours. b is from malloc, and ml_start takes it over
	uint32_t row;				// whoever has it knows it by this
	const uint8_t *b;
	uint32_t n;
	char who[ML_WHO], subject[ML_SUBJECT];
	// the engine's:
	bool on, acked;				// it is in this check-in; it is at home
	uint16_t num;
	uint32_t crc;
	int pieces, next;
	uint8_t again[ML_BITS];
} ml_out_t;
typedef struct {				// one of the home's
	bool done, keeping, lost;		// it is kept here; it is whole, and is being; and couldn't be
	uint16_t num;
	uint32_t n, crc;
	uint8_t *b;
	int pieces, got;
	uint8_t have[ML_BITS];
	char who[ML_WHO], subject[ML_SUBJECT];
} ml_in_t;

typedef struct {				// what waits at home, as it was said at the last check-in
	uint16_t num, air_s;
	uint32_t bytes;
	bool photo, file;
	char from[ML_WHO], subject[ML_SUBJECT];
} ml_wait_t;
typedef struct {				// what the next hello says. Kept by whoever has the engine, over a restart as well
	uint16_t want[ML_WANT], rest[ML_REST];	// emails at home that are to come first; that the rest of is wanted
	uint8_t nwant, nrest, ngot;
	bool by_relay;				// auto: the way that worked last time
	struct { uint16_t num; uint32_t crc; } got[ML_EMAILS];	// ... what came last time: if our goodbye wasn't heard it is said again
} ml_ask_t;

typedef struct {				// how it stands, or how the last one ended
	uint8_t state, role;
	bool again;				// calling: not for the first time
	uint8_t sent, to_send, came, to_come;	// emails
	uint16_t pieces, of_pieces, passed;	// passed: frames, by a relay
	char peer[PK_CALL], via[PK_CALL], home[PK_CALL];
	uint32_t tx_ms, rx_ms, budget_ms;	// on the air
	char why[ML_WHY];
} ml_state_t;

typedef struct {
	void *ctx;
	uint32_t (*ms)(void *ctx);
	uint32_t (*rnd)(void *ctx);
	bool (*send)(void *ctx, const uint8_t *f, int n);	// a frame for the radio, in its turn
	void (*drop)(void *ctx);				// those that it hasn't got yet don't go
	bool (*have)(void *ctx, uint16_t num, uint32_t crc);	// this one of the home's is here already
	void (*came)(void *ctx, const ml_in_t *m);		// one is whole: to be kept, then ml_kept. Its bytes stay where they are
	void (*at_home)(void *ctx, uint32_t row, uint16_t num);	// one of ours is there
	void (*waits)(void *ctx, const ml_wait_t *w, int n, int held);	// what else is there; and how many it holds back
	void (*result)(void *ctx, uint16_t num, bool mailed, const char *why);	// what became of an earlier one of ours
	void (*over)(void *ctx, const ml_state_t *s);		// it has ended
	void (*moved)(void *ctx);				// something that a page shows has
} ml_io_t;

typedef struct { char kind; int n; uint8_t b[244]; } ml_part_t;
typedef struct {
	ml_io_t io;
	bool set;
	ml_setup_t s;
	bool on_channel;			// the radio is where mail goes
	bool draining;				// the last frames of one that has ended are still with the radio, until
	uint32_t drained;
	ml_ask_t ask;
	ml_state_t last;
	// the check-in there is now
	bool on;
	uint8_t role;
	bool through;				// its frames go by the relay
	bool other, other_through;		// auto: the other way is still to be tried, and is that
	uint16_t id;
	uint8_t turn, retries, their;		// their: the flags of their last O
	int turns;
	uint32_t budget, tx, turn_tx, rx;	// ms on the air
	uint32_t began, last_heard, seen;
	bool listed, home_direct, direct;	// the home's list is here; its frames were heard directly as well; ours were there
	bool heard;				// one of theirs since our turn
	bool due;				// their turn is over: ours, once what came of it is kept
	uint32_t due_ms;
	bool expects, relays, homes;		// when their turn's last frame was due; when the relay should be done with ours; and the home
	uint32_t expect, relay_end, home_end;	// with its own, heard directly
	int mine;				// frames of ours that the radio hasn't got yet
	bool handed, aired;			// it has the last of them; and that has been on the air
	uint32_t handed_ms, aired_ms;
	bool closing;				// our goodbye is on its way
	uint8_t end;
	char why[ML_WHY];
	ml_part_t plan[ML_PLAN], said[ML_PLAN];	// a turn's frames until they go together; and what of our last turn is said again
	int nplan, nsaid;
	uint8_t info[MF_HEAD + 244], raw[ML_FRAME];	// one of them as it is made
	uint8_t parts[ML_PLAN - 4][240], part_n[ML_PLAN - 4];	// the home's list as it comes
	uint64_t part_have;
	int part_of;
	ml_out_t out[ML_OUT];
	int nout;
	ml_in_t in[ML_EMAILS];
	int nin;
	// a relay's: the turn that is being heard
	uint8_t side;				// whose: 0 nobody's, 1 the field's, 2 the home's
	bool ending;				// the goodbye has been passed on
	uint16_t passed;
	int nheld;
	struct { uint16_t n; uint8_t b[ML_FRAME]; } held[ML_PLAN];
} ml_t;

bool ml_is(const uint8_t *info, int n);		// a mail frame, by how it begins
int ml_words(const pk_frame_t *f, char *out, size_t n);	// ... in words, for the monitor

void ml_init(ml_t *m, const ml_io_t *io);
void ml_set(ml_t *m, const ml_setup_t *s);	// NULL: mail is off, or something is missing. One that goes on is stopped by a change
// A check-in: ours that wait, the oldest first (their bytes are the engine's from now on, whatever becomes of it). NULL: it has begun
const char *ml_start(ml_t *m, const ml_out_t *out, int n);
void ml_stop(ml_t *m);
void ml_channel(ml_t *m, bool there);		// each time the radio has said where it is
void ml_quiet(ml_t *m);				// ... that it has nothing of ours and isn't sending
void ml_gone(ml_t *m, const uint8_t *f, int n, const char *why);	// it has taken this frame, or (why) won't
void ml_failed(ml_t *m, const char *why);	// nothing can go now
void ml_more_air(ml_t *m, uint32_t ms);		// ours took so much longer on the air than their length says: sent again on the way
uint32_t ml_air_left(const ml_t *m);
void ml_receive(ml_t *m, const pk_frame_t *f);
void ml_kept(ml_t *m, uint16_t num, uint32_t crc, bool ok);	// one that came has been kept, or couldn't be: it stays at home then
void ml_tick(ml_t *m);
static inline bool ml_busy(const ml_t *m) { return m->on; }
bool ml_wants(const ml_t *m);			// the radio's data mode has to be on
void ml_state(const ml_t *m, ml_state_t *s);	// the one there is, or the last

#endif
