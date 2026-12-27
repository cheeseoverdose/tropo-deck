// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Voice memos as packets, in Tropo Pi's own format (its pi/README.md: Voice memos, the data format), so that a P4 and a Pi hear
// each other's: Codec2 speech cut into pieces of 224 bytes, each a UI frame to the station a memo is for, or to VMEMO for
// anyone. The first frame says in plain text what it is, the last has the sum of it all. The station it was for asks for the
// pieces it missed, twice at the most; anyone else has silence in their place. One memo isn't on the air for more than 2.5
// minutes, the pieces asked for again among them. Nothing here knows the radio, the codec or the screens
#ifndef PKMEMO_H
#define PKMEMO_H

#include "pkt.h"

#define PM_MAX_MS	60000u			// of speech
#define PM_PIECE	224			// bytes of speech in a frame: 1.28 s of the clear one, 2.24 of the short
#define PM_PIECES	47
#define PM_BYTES	(PM_PIECES * PM_PIECE)
enum { PM_CLEAR, PM_SHORT };			// Codec2 at 1300 bit/s, 7 bytes for each 40 ms; or 700C, 4 bytes
static inline int pm_frame(int mode) { return mode == PM_CLEAR ? 7 : 4; }
uint32_t pm_ms(int mode, uint32_t bytes);	// how long so many bytes last
uint32_t pm_bytes(int mode, uint32_t ms);
int pm_air_s(int mode, uint32_t ms);		// about how long a memo of that length keeps the channel, seconds

enum { PMS_NONE, PMS_GOING, PMS_ANSWER, PMS_AGAIN, PMS_DONE, PMS_DONE_AGAIN, PMS_FAILED };	// ours: on its way to the radio; it has all
						// gone, and whoever it is for may ask for pieces; those are going; it is over
typedef struct {
	char from[PK_CALL];
	bool to_us;				// or to anyone
	uint8_t mode;
	bool damaged;				// all of it came, and its sum is wrong
	uint32_t ms, missing_ms;
	uint32_t n;
	const uint8_t *bits;			// Codec2 frames, silence where a piece is missing
} pm_heard_t;
typedef struct {
	void *ctx;
	bool (*send)(void *ctx, const uint8_t *f, int n);
	uint32_t (*ms)(void *ctx);
	void (*heard)(void *ctx, const pm_heard_t *m);
	void (*moved)(void *ctx);
} pm_io_t;

#define PM_RX	4				// heard at once, at the most
typedef struct {
	bool used, ended, header;
	ax25_addr_t src, dst;
	bool to_us;
	uint16_t memo;
	uint8_t mode, pieces, asked, nback;
	ax25_addr_t back[AX25_MAX_DIGIS];
	uint32_t last, ask_at, ms, bytes, crc;
	uint8_t have[PM_PIECES];
	uint8_t data[PM_BYTES];
} pm_rx_t;
typedef struct {
	pm_io_t io;
	bool known;
	ax25_addr_t me;
	// ours, one at a time
	uint8_t state, mode, pieces, rounds, nvia;
	ax25_addr_t to, via[AX25_MAX_DIGIS];
	bool anyone;
	uint16_t memo, next;
	uint32_t ms, n, crc, ended_at;
	int total, sent;			// frames: to go in all, and with the radio
	float air;				// seconds on the air they take
	char why[96];
	uint8_t bits[PM_BYTES];
	// heard
	pm_rx_t rx[PM_RX];
	struct { char from[PK_CALL]; uint16_t memo; uint32_t at; bool used; } over[8];	// put together already: more of them is for others
} pm_t;

bool pm_is(const uint8_t *info, int n);		// a memo's frame, by how it begins
int pm_text(const pk_frame_t *f, char *out, size_t n);	// ... in words, for the monitor
void pm_init(pm_t *p, const pm_io_t *io, uint16_t first);
void pm_call(pm_t *p, const char *call);	// the radio's callsign with its number: whose ours are
// NULL: it is going. to: "" for anyone. bits: whole Codec2 frames
const char *pm_send(pm_t *p, const char *to, const char *via, int mode, const uint8_t *bits, uint32_t n);
void pm_gone(pm_t *p, const uint8_t *f, int n, const char *why);	// the radio has taken this frame; or (why) won't. f NULL: none will go
void pm_stop(pm_t *p);				// what is still to go of it doesn't: whoever has the frames lets go of them
void pm_seen(pm_t *p);				// how the last one ended has been read
bool pm_busy(const pm_t *p);			// packet mode has to be on: one is going, or may be asked for again
void pm_receive(pm_t *p, const pk_frame_t *f);
void pm_tick(pm_t *p);
int pm_coming(const pm_t *p, char *from, size_t n, int *of);	// one that is being heard: pieces so far. -1: none

#endif
