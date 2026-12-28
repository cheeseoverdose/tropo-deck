// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// DMR data through the DM-32UV (dm32.h; Tropo's docs/spec/debuglink.md 3.35 and host-dgram.md), as Tropo Pi has it (its
// pi/radio_dgram.py). A datagram handed to it goes to the other station's radio as confirmed data, and the radio says how each
// one ended. What is in them is p4/dmrdata.c's. The radio keeps data mode on for 30 s after it was last asked to, so with the cable
// out, or this side off, it is itself again by itself
#include "dm32_own.h"
#include "p4/dmrdata.h"
#include "hw.h"
#include <stdio.h>
#include <string.h>

enum { DGO_POLL, DGO_READ, DGO_PUT, DGO_SEND };
enum { ASK_OFF, ASK_ON, ASK_STATUS };
enum { DGF_ON = 1, DGF_CAN = 2 };
enum { SENT, S_OFF, S_BAD, S_NOT_OURS, S_NO_CALL, S_CHANNEL, S_FULL, S_NO_AIR };	// what it says to one
#define POLL_MS		2000u		// on, or looked at: its keep-alive, and what the page shows
#define READ_MS		250u		// what it has for us: it keeps two datagrams, and how eight of ours ended
#define READ_SOON_MS	50u
#define FULL_MS		500u		// its queue is full: again after this
#define NO_AIR_MS	4000u		// its time on the air is used up: a second of it is back after this
#define END_MS		120000u		// one it took and never said the end of: given up
#define ORPHAN_MS	1500u		// it has nothing of ours queued and no end to say, twice this far apart: ours have gone
#define AGAIN_MS	1000u		// it refused to say: asked again after this
#define PUT_MAX		61
static bool want;			// data mode is to be on
static bool ours;			// ... it was asked to from here
static dm_dg_t D;			// (under the lock)
static uint32_t next_poll, next_read, next_send, polled_ms, orphan_ms;
static bool orphan, asked;		// it has been asked since it was found
static struct { bool on; uint16_t tag; uint32_t ms; dg_ref_t ref; } with[DG_WINDOW];	// ours that the radio has, in the order it took them
static uint16_t tag;
static dm_dg_io_t io;
static EXT_BSS uint8_t in[DL_REPLY_MAX];
static EXT_BSS dg_out_t out;

const char *dm32_dg_why(int deny)
{
	switch (deny) {
	case DMDG_OK: return "";
	case DMDG_NOT_DMR: return "The radio isn't on a DMR channel";
	case DMDG_NOT_SIMPLEX: return "This DMR channel goes through a repeater: data goes direct, on one frequency";
	case DMDG_NOT_AMATEUR: return "This channel isn't in an amateur band";
	case DMDG_TX_DENIED: return "The radio won't transmit on this channel now: it only receives, is out of band, or its battery is low";
	case DMDG_PRIVACY: return "This channel has a privacy key, and data never goes encrypted: use one without";
	default: return "This channel can't send data";
	}
}
static const char *refusal(int result, int why)
{
	switch (result) {
	case S_BAD: return "The radio didn't take it: too long, or that isn't a radio's DMR ID";
	case S_NOT_OURS: return "It doesn't begin with the radio's callsign";
	case S_NO_CALL: return "The radio has no callsign: set it in its Tools > APRS";
	case S_CHANNEL: return dm32_dg_why(why ? why : 99);
	default: return "The radio refused it";
	}
}

static int held(void) { return with[0].on + with[1].on; }
static void drop_first(int how, int detail)	// the one it took first has ended
{
	const dg_ref_t r = with[0].ref;
	with[0] = with[1];
	with[1].on = false;
	if (io.ended)
		io.ended(&r, how, detail);
}
static void gone(const char *why)
{
	with[0].on = with[1].on = orphan = false;
	if (io.over)
		io.over(why);
}

void dm_dg_found(void)
{
	dm_lock();
	memset(&D, 0, sizeof(D));
	dm_unlock();
	ours = asked = false;
	next_poll = next_read = next_send = dm_ms();
}
void dm_dg_lost(void)
{
	const bool was = D.on || held();
	dm_lock();
	memset(&D, 0, sizeof(D));
	dm_unlock();
	if (was)
		gone("The radio stopped answering on the cable");
}

static void poll(void)
{
	const uint8_t q[2] = { DGO_POLL, want ? ASK_ON : D.on && ours ? ASK_OFF : ASK_STATUS };
	int got = 0;
	next_poll = dm_ms() + POLL_MS;
	const int st = dm_ask(DL_DGRAM, q, 2, in, sizeof(in), &got);
	if (st < 0)
		return;
	dm_dg_t d = { .known = true };
	const bool was = D.on;
	asked = true;
	if (st != DL_OK && D.built) {		// (it had said it has it: something else is in the way for now)
		next_poll = dm_ms() + AGAIN_MS;
		return;
	}
	if (st == DL_OK && got >= 54 && in[0] == 1) {
		d.built = true;
		d.on = (in[1] & DGF_ON) != 0;
		d.can = (in[1] & DGF_CAN) != 0;
		d.deny = in[2];
		d.own_id = dl_u32(in + 4);
		d.rx_hz = dl_u32(in + 8);
		d.tx_hz = dl_u32(in + 12);
		d.queued = in[18];
		d.ends = in[19];
		d.heard = dl_u32(in + 22);
		d.lost = dl_u32(in + 26);
		d.taken = dl_u32(in + 30);
		d.delivered = dl_u32(in + 34);
		d.failed = dl_u32(in + 38);
		d.air_ms = dl_u32(in + 42);
		d.budget_ms = (int32_t)dl_u32(in + 46);
		d.tries = in[51];
		d.block = in[52];
		int c = in[53] < got - 54 ? in[53] : got - 54;
		c = c < (int)sizeof(d.call) - 1 ? c : (int)sizeof(d.call) - 1;
		memcpy(d.call, in + 54, (size_t)c);
	}
	dm_lock();
	const bool moved = memcmp(&D, &d, sizeof(d)) != 0;
	D = d;
	dm_unlock();
	ours = d.on && (ours || want);
	if (io.radio && d.built)
		io.radio(&d);
	if (d.on && !was)
		next_read = next_send = dm_ms();
	if (!d.on && (was || held()))
		gone("Data mode ended on the radio");
	// Ours that it took before it was last asked, when it has nothing queued and no end to say: it let data mode go meanwhile
	// and dropped them. Said twice, some time apart: an end is on its way from its queue to its list for an instant
	if (d.on && held() && (int32_t)(polled_ms - with[0].ms) > 0 && !d.queued && !d.ends) {
		if (!orphan) {
			orphan = true;
			orphan_ms = dm_ms();
			next_poll = dm_ms() + ORPHAN_MS;
		} else if (dm_ms() - orphan_ms >= ORPHAN_MS) {
			orphan = false;
			while (with[0].on && (int32_t)(polled_ms - with[0].ms) > 0)
				drop_first(DG_DROPPED, DG_CANCELED);
		}
	} else {
		orphan = false;
	}
	polled_ms = dm_ms();
	if (moved)
		dm_changed();
}

static void read_(void)
{
	const uint8_t q = DGO_READ;
	int got = 0;
	next_read = dm_ms() + READ_MS;
	const int st = dm_ask(DL_DGRAM, &q, 1, in, sizeof(in), &got);
	if (st > 0)
		next_read = dm_ms() + AGAIN_MS;
	if (st != DL_OK || got < 2)
		return;
	int at = 2;
	for (int i = 0; i < in[0] && at + 4 <= got; i++, at += 4) {
		const uint16_t t = dl_u16(in + at);
		if (!(with[0].on && with[0].tag == t) && !(with[1].on && with[1].tag == t))
			continue;
		// They go in the order it took them, and end in it: one from before this that hasn't ended never will
		while (with[0].tag != t)
			drop_first(DG_DROPPED, DG_CANCELED);
		drop_first(in[at + 2], in[at + 3]);
		next_send = dm_ms();
		next_read = dm_ms() + READ_SOON_MS;
	}
	for (int i = 0; i < in[1] && at + 11 <= got; i++) {
		const int n = dl_u16(in + at + 9);
		if (at + 11 + n > got)
			break;
		if (io.heard)
			io.heard(dl_u32(in + at), dl_u16(in + at + 4), dl_u16(in + at + 6), in + at + 11, n);
		at += 11 + n;
		next_read = dm_ms() + READ_SOON_MS;
	}
}

static void send_one(void)
{
	uint8_t q[3 + PUT_MAX], r[2] = { S_BAD, 0 };
	int got = 0;
	if (!io.next || !io.next(&out)) {
		next_send = dm_ms() + READ_MS;
		return;
	}
	next_send = dm_ms();
	for (int at = 0; at < out.n; at += PUT_MAX) {
		const int k = out.n - at < PUT_MAX ? out.n - at : PUT_MAX;
		q[0] = DGO_PUT;
		dl_p16(q + 1, (uint16_t)at);
		memcpy(q + 3, out.b + at, (size_t)k);
		if (dm_ask(DL_DGRAM, q, 3 + k, NULL, 0, NULL) != DL_OK) {
			next_send = dm_ms() + AGAIN_MS;
			return;
		}
	}
	do
		tag++;
	while (!tag || (with[0].on && with[0].tag == tag) || (with[1].on && with[1].tag == tag));
	q[0] = DGO_SEND;
	dl_p32(q + 1, out.dst);
	dl_p16(q + 5, DG_PORT);
	dl_p16(q + 7, DG_PORT);
	q[9] = out.confirmed ? 0 : 1;
	dl_p16(q + 10, tag);
	dl_p16(q + 12, (uint16_t)out.n);
	if (dm_ask(DL_DGRAM, q, 14, r, 2, &got) != DL_OK || got < 1) {
		next_send = dm_ms() + AGAIN_MS;
		return;
	}
	if (r[0] == SENT) {
		const int i = with[0].on ? 1 : 0;
		with[i].on = true;
		with[i].tag = tag;
		with[i].ms = dm_ms();
		with[i].ref = out.ref;
		if (io.handed)
			io.handed(&out.ref, out.n);
		if ((int32_t)(next_read - dm_ms()) > 100)
			next_read = dm_ms() + 100u;
	} else if (r[0] == S_FULL || r[0] == S_NO_AIR) {
		next_send = dm_ms() + (r[0] == S_FULL ? FULL_MS : NO_AIR_MS);
	} else if (r[0] == S_OFF) {		// it let data mode go, and what it had of ours with it: asked for again at once
		gone("Data mode ended on the radio");
		next_poll = dm_ms();
	} else {
		if (io.refused)
			io.refused(&out.ref, refusal(r[0], got > 1 ? r[1] : 0));
		next_poll = dm_ms();
	}
}

bool dm_dg_step(uint32_t *wait)
{
	static int watched;
	const int w = dm_watched();
	if (io.tick)
		io.tick();
	if (w == DMW_DG && watched != w)
		next_poll = dm_ms();
	watched = w;
	if (with[0].on && dm_ms() - with[0].ms > END_MS)
		drop_first(DG_DROPPED, DG_NO_END);
	if (asked && !D.built)
		return false;
	if ((!asked || want || D.on || w == DMW_DG) && (dm_due(next_poll) || (D.on && io.soon && io.soon()))) {
		poll();
		return true;
	}
	if (!D.on)
		return false;
	if (dm_due(next_read)) {
		read_();
		return true;
	}
	if (D.can && held() < DG_WINDOW && dm_due(next_send) && io.busy && io.busy()) {
		send_one();
		return true;
	}
	const uint32_t in_ms = next_read - dm_ms();
	if (in_ms < *wait)
		*wait = in_ms;
	return false;
}

// ---- For the screens ----------------------------------------------------------------------------------------------
void dm32_dg_io(const dm_dg_io_t *i) { io = *i; }
void dm32_dg_on(bool w)
{
	if (w != want) {
		want = w;
		next_poll = dm_ms();
	}
}
bool dm32_dg_wanted(void) { return want; }
void dm32_dg(dm_dg_t *d)
{
	dm_lock();
	*d = D;
	dm_unlock();
}
