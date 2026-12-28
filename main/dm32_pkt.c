// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The DM-32UV as a modem for packet radio (dm32.h; Tropo's docs/spec/packet.md): frames it hears on the FM channel it is on are
// handed on, and ours go to it a frame at a time. What is in them is whoever's who has them (p4/dmpkt.c). The radio keeps packet
// mode on for 30 s after it was last asked to, so with the cable out, or this side off, it is itself again by itself
#include "dm32_own.h"
#include "hw.h"
#include <string.h>

enum { PKT_POLL, PKT_READ, PKT_PUT, PKT_SEND };
#define READ_MS		250u		// heard frames are asked for this often: the radio has room for some three seconds of them
#define READ_SOON_MS	50u		// ... with one just come: it may be one of several
#define FULL_MS		500u		// the radio has no room for ours now (its queue is two frames): tried again after this
#define POWER_MS	50u		// one of mail's waits for its power to be on the radio: looked at again after this
#define PUT_MAX		61		// bytes of a frame in a request
#define QUEUE		96
static EXT_BSS struct { uint8_t whose; uint16_t n; uint8_t b[DM_PKT_FRAME]; } q[QUEUE];	// ours, oldest first, round and round
static int q_at, q_n;			// (this and what is in it: under the lock)
static bool want;			// packet mode is to be on
static bool on;				// ... and is, as the radio last said
static bool ours;			// ... because it was asked to from here
static uint32_t next_read, next_send;
static dm_pkt_io_t io;
static EXT_BSS uint8_t in[DL_REPLY_MAX], out[DM_PKT_FRAME];

static const char *refusal(int result)
{
	switch (result) {
	case 1: return "packet mode is off on the radio";
	case 2: return "the radio says it isn't a packet frame";
	case 3: return "it isn't from the radio's own callsign";
	case 4: return "the radio has no callsign: set it in its Tools > APRS";
	case 5: return "this channel can't send packet: it has to be FM simplex in the amateur band, with transmit allowed";
	default: return "the radio refused it";
	}
}

static void none_go(const char *why)	// what was waiting never will
{
	dm_lock();
	q_n = 0;
	dm_unlock();
	if (io.over)
		io.over(why);
}

uint8_t dm_pkt_ask(void)		// what its next POLL asks: 1 keep packet mode on, 0 end it, 2 neither
{
	return want ? 1 : on && ours ? 0 : 2;
}

void dm_pkt_polled(const dm_pkt_t *p)
{
	const bool was = on;
	on = p->on;
	ours = on && (ours || want);
	if (on && !was) {
		next_read = next_send = dm_ms();
	} else if (!on && was && want) {	// it ended by itself: the channel's knob, a setting. It is asked for again at the next
		none_go("packet mode ended on the radio");
	}
	if (io.polled)
		io.polled(p);
}

void dm_pkt_found(void)
{
	on = ours = false;
	next_read = next_send = dm_ms();
}
void dm_pkt_lost(void)
{
	on = ours = false;
	none_go("the radio stopped answering on the cable");
}

static void hear(void)
{
	const uint8_t r = PKT_READ;
	int got = 0;
	next_read = dm_ms() + READ_MS;
	if (dm_ask(DL_PKT, &r, 1, in, sizeof(in), &got) != DL_OK || got < 1)
		return;
	int at = 1;
	for (int i = 0; i < in[0] && at + 2 <= got; i++) {
		const int n = dl_u16(in + at);
		at += 2;
		if (at + n > got)
			break;
		if (io.got && n)
			io.got(in + at, n);
		at += n;
		next_read = dm_ms() + READ_SOON_MS;
	}
}

static void send_one(void)
{
	uint8_t r[3 + PUT_MAX], result = 0;
	int got = 0;
	dm_lock();
	const int n = q_n ? q[q_at].n : 0, whose = q[q_at].whose;
	memcpy(out, q[q_at].b, (size_t)n);
	dm_unlock();
	next_send = dm_ms();
	if (n && whose == DMK_MAIL && dm32_power_wait()) {
		next_send = dm_ms() + POWER_MS;
		return;
	}
	for (int at = 0; at < n; at += PUT_MAX) {
		const int k = n - at < PUT_MAX ? n - at : PUT_MAX;
		r[0] = PKT_PUT;
		dl_p16(r + 1, (uint16_t)at);
		memcpy(r + 3, out + at, (size_t)k);
		if (dm_ask(DL_PKT, r, 3 + k, NULL, 0, NULL) != DL_OK) {
			next_send = dm_ms() + FULL_MS;
			return;
		}
	}
	r[0] = PKT_SEND;
	dl_p16(r + 1, (uint16_t)n);
	const int st = n ? dm_ask(DL_PKT, r, 3, &result, 1, &got) : DL_NO_ANSWER;
	if (st != DL_OK || got < 1 || result == 6) {
		next_send = dm_ms() + FULL_MS;
		return;
	}
	// the radio has it, or won't. (While it was on its way everything that waited may have been called off)
	dm_lock();
	const bool still = q_n && q[q_at].n == n && !memcmp(q[q_at].b, out, (size_t)n);
	if (still) {
		q_at = (q_at + 1) % QUEUE;
		q_n--;
	}
	dm_unlock();
	if (io.gone && (still || !result))
		io.gone(out, n, whose, result ? refusal(result) : NULL);
}

bool dm_pkt_step(uint32_t *wait)
{
	if (io.tick)
		io.tick();
	if (!on)
		return false;
	if (dm_due(next_read)) {
		hear();
		return true;
	}
	if (q_n && dm_due(next_send)) {
		send_one();
		return true;
	}
	const uint32_t in_ms = next_read - dm_ms();
	if (in_ms < *wait)
		*wait = in_ms;
	return false;
}
bool dm_pkt_busy(void) { return want || on; }

// ---- For the screens ----------------------------------------------------------------------------------------------
void dm32_pkt_io(const dm_pkt_io_t *i) { io = *i; }
void dm32_pkt_on(bool w)
{
	if (w != want) {
		want = w;
		dm_pkt_soon();
		if (!w)
			none_go("packet was turned off");
	}
}
bool dm32_pkt_wanted(void) { return want; }

bool dm32_pkt_send(const uint8_t *f, int n, int whose)
{
	if (n < 1 || n > DM_PKT_FRAME || q_n >= QUEUE)
		return false;
	const int at = (q_at + q_n) % QUEUE;
	q[at].whose = (uint8_t)whose;
	q[at].n = (uint16_t)n;
	memcpy(q[at].b, f, (size_t)n);
	q_n++;
	return true;
}

void dm32_pkt_drop(int whose)
{
	int left = 0;
	for (int i = 0; i < q_n; i++) {
		const int from = (q_at + i) % QUEUE, to = (q_at + left) % QUEUE;
		if (q[from].whose == whose)
			continue;
		if (to != from)
			q[to] = q[from];
		left++;
	}
	q_n = left;
}

int dm32_pkt_waiting(void) { return q_n; }
