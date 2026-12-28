// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The 70 cm link's data through the DM-32UV (dm32.h; Tropo's docs/spec/debuglink.md 3.36 and link-data.md), as Tropo Pi has it (its
// pi/radio_tlink.py). With the link's data mode on, the radio takes the bursts sent to its callsign, acknowledges each at once, and
// keeps every header it hears and those bursts' blocks for us; ours go to it a burst at a time. What is in them is p4/linkdata.c's.
// The radio keeps data mode on for 30 s after it was last asked to
#include "dm32_own.h"
#include "p4/linkdata.h"
#include "hw.h"
#include <stdio.h>
#include <string.h>

enum { LKO_POLL, LKO_READ, LKO_PUT, LKO_SEND };
enum { ASK_OFF, ASK_ON, ASK_STATUS };
enum { LKF_ON = 1, LKF_RX = 2, LKF_ON_CHANNEL = 4, LKF_QUEUED = 8 };
enum { SENT, S_OFF, S_BAD, S_NO_CALL, S_BUSY };
#define LAST_SENT	1
#define APRS_SET	5		// its APRS settings, where the link's channel is one:
#define SET_LINK_HZ	29
#define POLL_MS		2000u
#define POLL_AIR_MS	300u		// ... while it has a burst of ours: how it ended
#define READ_MS		250u
#define READ_BUSY_MS	100u
#define AGAIN_MS	1000u
#define PUT_MAX		61
static bool want, ours, asked;
static dm_lk_t L;			// (under the lock)
static uint32_t next_poll, next_read, next_send;
static bool airing;			// it has a burst of ours,
static uint8_t air_serial;		// ... and this was its count of them then: it moves when that one has ended
static volatile uint32_t hz_ask;
static dm_lk_io_t io;
static EXT_BSS uint8_t in[DL_REPLY_MAX];
static EXT_BSS lk_burst_t burst;

static void gone(const char *why)
{
	airing = false;
	if (io.over)
		io.over(why);
}
void dm_lk_found(void)
{
	dm_lock();
	memset(&L, 0, sizeof(L));
	dm_unlock();
	ours = asked = airing = false;
	next_poll = next_read = next_send = dm_ms();
}
void dm_lk_lost(void)
{
	const bool was = L.on || airing;
	dm_lock();
	memset(&L, 0, sizeof(L));
	dm_unlock();
	hz_ask = 0;
	if (was)
		gone("The radio stopped answering on the cable");
}

static void poll(void)
{
	const uint8_t q[2] = { LKO_POLL, want ? ASK_ON : L.on && ours ? ASK_OFF : ASK_STATUS };
	int got = 0;
	next_poll = dm_ms() + (airing ? POLL_AIR_MS : POLL_MS);
	const int st = dm_ask(DL_LINK, q, 2, in, sizeof(in), &got);
	if (st < 0)
		return;
	dm_lk_t d = { .known = true };
	const bool was = L.on;
	asked = true;
	if (st != DL_OK && L.built) {
		next_poll = dm_ms() + AGAIN_MS;
		return;
	}
	if (st == DL_OK && got >= 44 && in[0] == 1) {
		d.built = true;
		d.on = (in[1] & LKF_ON) != 0;
		d.hears = (in[1] & LKF_RX) != 0;
		d.on_channel = (in[1] & LKF_ON_CHANNEL) != 0;
		d.queued = (in[1] & LKF_QUEUED) != 0;
		d.hz = dl_u32(in + 2);
		d.last = in[8];
		d.serial = in[9];
		d.blocks = in[10];
		d.headers = dl_u32(in + 12);
		d.heard = dl_u32(in + 16);
		d.bad = dl_u32(in + 20);
		d.sent = dl_u32(in + 24);
		d.taken = dl_u32(in + 28);
		d.acks = dl_u32(in + 32);
		d.lost = dl_u32(in + 36);
		d.top = in[40];
		int c = in[43] < got - 44 ? in[43] : got - 44;
		c = c < (int)sizeof(d.call) - 1 ? c : (int)sizeof(d.call) - 1;
		memcpy(d.call, in + 44, (size_t)c);
	}
	dm_lock();
	const bool moved = memcmp(&L, &d, sizeof(d)) != 0;
	L = d;
	dm_unlock();
	ours = d.on && (ours || want);
	if (io.radio && d.built)
		io.radio(&d);
	if (d.on && !was)
		next_read = next_send = dm_ms();
	if (!d.on && (was || airing)) {
		gone("The link's data mode ended on the radio");
	} else if (airing && d.serial != air_serial && !d.queued) {	// our burst has ended: it was on the air, or couldn't be
		airing = false;
		next_send = dm_ms();
		if (io.ended)
			io.ended(d.last == LAST_SENT);
	}
	if (moved)
		dm_changed();
}

static void call_in(char out[11], const uint8_t *b)
{
	int n = 0;
	for (; n < 10 && b[n] >= 0x20 && b[n] < 0x7F; n++)
		out[n] = (char)b[n];
	out[n] = 0;
}

static void read_(void)
{
	const uint8_t q = LKO_READ;
	int got = 0;
	const bool busy = (io.busy && io.busy()) || (io.coming && io.coming());
	next_read = dm_ms() + (busy ? READ_BUSY_MS : READ_MS);
	const int st = dm_ask(DL_LINK, &q, 1, in, sizeof(in), &got);
	if (st > 0)
		next_read = dm_ms() + AGAIN_MS;
	if (st != DL_OK || got < 1)
		return;
	int at = 1;
	for (int i = 0; i < in[0] && at + 2 <= got; i++) {
		const uint8_t kind = in[at], *p = in + at + 2;
		const int n = in[at + 1];
		if (at + 2 + n > got)
			break;
		at += 2 + n;
		if (kind == 'H' && n >= 30) {
			lk_head_t h = { .kind = p[0], .level = p[1], .top = p[2], .nblk = p[3], .blen = p[4], .burst = p[5], .flags = p[6], .bitmap = dl_u16(p + 7),
					.rssi = p[9] };
			call_in(h.src, p + 10);
			call_in(h.dst, p + 20);
			if (io.header)
				io.header(&h);
		} else if (kind == 'B' && n >= 12 && n == 12 + p[11]) {
			const lk_block_t b = { .idx = p[0], .msg = p[2], .ptype = p[3], .offset = dl_u16(p + 5) | (uint32_t)p[7] << 16,
					       .total = dl_u16(p + 8) | (uint32_t)p[10] << 16, .n = p[11], .data = p + 12 };
			if (io.block)
				io.block(&b);
		}
		next_read = dm_ms() + READ_BUSY_MS;
	}
}

static void send_one(void)
{
	uint8_t q[3 + PUT_MAX], r = S_BAD;
	int got = 0;
	if (!io.next || !io.next(&burst)) {
		next_send = dm_ms() + READ_BUSY_MS;
		return;
	}
	for (int i = 0; i < burst.n; i++)
		for (int at = 0; at < burst.len[i]; at += PUT_MAX) {
			const int k = burst.len[i] - at < PUT_MAX ? burst.len[i] - at : PUT_MAX;
			q[0] = LKO_PUT;
			dl_p16(q + 1, (uint16_t)(i * LK_SLOT + at));
			memcpy(q + 3, burst.slot[i] + at, (size_t)k);
			if (dm_ask(DL_LINK, q, 3 + k, NULL, 0, NULL) != DL_OK) {
				next_send = dm_ms() + AGAIN_MS;
				return;
			}
		}
	const int c = (int)strlen(burst.dst);
	q[0] = LKO_SEND;
	q[1] = burst.kind;
	q[2] = burst.no;
	q[3] = burst.flags;
	q[4] = burst.n;
	q[5] = burst.blen;
	memcpy(q + 6, burst.dst, (size_t)c);
	if (dm_ask(DL_LINK, q, 6 + c, &r, 1, &got) != DL_OK || got < 1) {
		next_send = dm_ms() + AGAIN_MS;
		return;
	}
	if (r == SENT) {
		airing = true;
		air_serial = L.serial;
		if (io.taken)
			io.taken();
		next_poll = dm_ms() + POLL_AIR_MS;
		next_read = dm_ms() + READ_BUSY_MS;
	} else if (r == S_BUSY) {		// its last burst is still there: asked how that stands, then again
		next_poll = dm_ms();
		next_send = dm_ms() + READ_MS;
	} else if (r == S_OFF) {
		gone("The link's data mode ended on the radio");
		next_poll = dm_ms();
	} else if (io.refused) {
		io.refused(r == S_NO_CALL ? "The radio has no callsign: set it in its Tools > APRS" : "The radio didn't take it");
	}
}

static void set_channel(void)		// the link's channel, a setting of the radio's: not while something goes
{
	uint8_t q[6] = { APRS_SET, SET_LINK_HZ };
	const uint32_t hz = hz_ask;
	hz_ask = 0;
	dl_p32(q + 2, hz);
	(void)dm_ask(DL_APRS, q, 6, NULL, 0, NULL);
	next_poll = dm_ms();
}

bool dm_lk_step(uint32_t *wait)
{
	static int watched;
	const int w = dm_watched();
	if (io.tick)
		io.tick();
	if (w == DMW_LK && watched != w)
		next_poll = dm_ms();
	watched = w;
	if (asked && !L.built)
		return false;
	if (hz_ask && !airing && !(io.busy && io.busy()) && !(io.coming && io.coming())) {
		set_channel();
		return true;
	}
	if ((!asked || want || L.on || w == DMW_LK) && dm_due(next_poll)) {
		poll();
		return true;
	}
	if (!L.on)
		return false;
	if (dm_due(next_read)) {
		read_();
		return true;
	}
	if (L.on_channel && !L.queued && !airing && dm_due(next_send) && io.busy && io.busy()) {
		send_one();
		return true;
	}
	const uint32_t in_ms = next_read - dm_ms();
	if (in_ms < *wait)
		*wait = in_ms;
	return false;
}

// ---- For the screens ----------------------------------------------------------------------------------------------
void dm32_lk_io(const dm_lk_io_t *i) { io = *i; }
void dm32_lk_on(bool w)
{
	if (w != want) {
		want = w;
		next_poll = dm_ms();
	}
}
bool dm32_lk_wanted(void) { return want; }
void dm32_lk_hz(uint32_t hz) { hz_ask = hz; }
void dm32_lk(dm_lk_t *d)
{
	dm_lock();
	*d = L;
	dm_unlock();
}
