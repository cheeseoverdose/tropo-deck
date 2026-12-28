// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's debug link (Tropo's docs/spec/debuglink.md), from the computer's side: a request in a frame down the
// programming cable, and the radio's answer to it. One request at a time, and the next only after the answer or the
// wait for it is over: on this radio the cable's line is its PTT too, and both ends sending at once can latch it.
// Nothing here knows what the port is: a USB serial cable on the T-Display P4, a made-up radio in the tests.
#ifndef DM32_LINK_H
#define DM32_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DL_REQ_MAX	64		// a request's payload at most
#define DL_REPLY_MAX	1024		// a reply's, its status byte included
#define DL_FRAME_MAX	(8 + DL_REPLY_MAX)

// The commands this side uses
enum {
	DL_PING = 0x01, DL_VERSION = 0x02, DL_GET_VIEW = 0x09, DL_RADIO = 0x0A, DL_INFO_CHIP = 0x0B, DL_APRS = 0x11,
	DL_STUB = 0x1A, DL_CODEPLUG = 0x1C, DL_SATELLITE = 0x26, DL_NAV = 0x29, DL_SSTV = 0x2A, DL_PKT = 0x2B, DL_VOICE = 0x2C, DL_DGRAM = 0x2D, DL_LINK = 0x2F,
};

// How a request went: the radio's own status (0 and up), or what the cable did (below 0)
enum {
	DL_OK = 0, DL_UNKNOWN = 1, DL_BAD_ARG = 2, DL_BUSY = 3, DL_UNAVAILABLE = 4, DL_BAD_CRC = 5, DL_TOO_LONG = 6,
	DL_REFUSED = 7,
	DL_NO_ANSWER = -1,		// nothing came in time: the radio is off, or isn't a Tropo one
	DL_GONE = -2,			// the port itself: the cable was pulled out
	DL_UNREADABLE = -3,		// the radio said it couldn't read the request (an error frame)
};
const char *dl_status_text(int st);	// "busy", "no answer" ..

typedef struct {
	// Up to max bytes that have come, waiting at most wait_ms for the first. 0: none. Below 0: the port is gone
	int (*read)(void *ctx, uint8_t *b, int max, uint32_t wait_ms);
	bool (*write)(void *ctx, const uint8_t *b, int n);	// false: the port is gone
	void (*drop)(void *ctx);		// what has come and hasn't been read is thrown away
	uint32_t (*ms)(void);			// a clock that only goes forward
	void (*sleep)(uint32_t ms);		// NULL: there is nothing to wait for (the tests)
	void *ctx;
} dl_port_t;

typedef struct {
	dl_port_t port;
	uint8_t seq;
	uint32_t line_ms;		// when a line that wasn't a frame last went out (a frame waits a moment after one)
	bool line_sent;
	uint8_t buf[DL_FRAME_MAX + 8];
	int have;
	// counted since dl_init, for the page that shows how the cable is doing
	uint32_t asked, answered, late, garbled;
} dl_t;

void dl_init(dl_t *d, const dl_port_t *port);

// One request and its answer. req: its payload, at most DL_REQ_MAX. The answer's payload after its status byte goes to
// reply (at most max of it), its length to *got; both may be NULL when only how it went is wanted. Returns how it
// went: with a status above 0 the bytes that came after it are in reply as well (some refusals say why)
int dl_request(dl_t *d, uint8_t cmd, const uint8_t *req, int nreq, uint8_t *reply, int max, int *got, uint32_t wait_ms);

// A line that isn't a frame, as the radio's other protocols on the same port take them (a weather sentence). The frame
// after it waits 60 ms
bool dl_line(dl_t *d, const char *line);

// ---- The pieces, for whoever is the radio (the tests) --------------------------------------------------------------
uint16_t dl_crc16(const uint8_t *p, size_t n);
// A frame around a payload: cmd, seq, the payload. Returns its length (8 + n)
int dl_frame(uint8_t *out, uint8_t cmd, uint8_t seq, const uint8_t *payload, int n);

// Numbers as the link carries them: little endian
static inline uint16_t dl_u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t dl_u32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline void dl_p16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void dl_p32(uint8_t *p, uint32_t v) { dl_p16(p, (uint16_t)v); dl_p16(p + 2, (uint16_t)(v >> 16)); }

#endif
