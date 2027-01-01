// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A relay's part of the link: tl_relay_t in tl_link.h says what it does, docs/air-link.md (9) how the time is shared. tl_link.c
// calls it with what is heard and asks it, before the radio's own messages, whether there is something of others to send.
#include "tl_int.h"
#include <string.h>

static unsigned bits(uint16_t v)
{
	unsigned n = 0;
	for (; v; v &= (uint16_t)(v - 1u))
		n++;
	return n;
}

unsigned tl_relay_nok(unsigned nblk, unsigned nok) { return 2u * nok >= nblk ? nblk : nok; }

uint32_t tl_relay_guard_ms(uint8_t calling)
{
	const tl_level_t *l = &tl_levels[calling < TL_L_COUNT ? calling : 0];
	if (l->mod != TL_MOD_LORA)
		return 40;			// its strength says so at once
	return 30u + (uint32_t)(((uint64_t)5000u << l->sf) / l->rate);	// five symbols
}

// ---- What it remembers ----------------------------------------------------------------------------------------------------
static bool seen(const tl_relay_t *r, const tl_hdr_t *h, uint32_t now)
{
	for (unsigned i = 0; i < TL_RELAY_SEEN; i++)
		if (r->seen[i].src[0] && r->seen[i].burst == h->burst && r->seen[i].kind == h->kind && now - r->seen[i].ms < 60000u &&
		    tl_call_equal(r->seen[i].src, h->src))
			return true;
	return false;
}

static void see(tl_relay_t *r, const tl_hdr_t *h, uint32_t now)
{
	if (seen(r, h, now))
		return;
	const unsigned i = r->seen_next++ % TL_RELAY_SEEN;
	cpy(r->seen[i].src, h->src);
	r->seen[i].burst = h->burst;
	r->seen[i].kind = h->kind;
	r->seen[i].ms = now;
}

static int pair_find(const tl_relay_t *r, const char *a, const char *b)
{
	for (int i = 0; i < TL_RELAY_PAIRS; i++)
		if (r->pair[i].a[0] && tl_call_equal(r->pair[i].a, a) && tl_call_equal(r->pair[i].b, b))
			return i;
	return -1;
}

static bool pair_direct(const tl_relay_t *r, const tl_hdr_t *h, uint32_t now)
{
	const int i = pair_find(r, h->src, h->dst);
	return i >= 0 && now - r->pair[i].ms < TL_RELAY_LEAVE_MS;
}

static void pair_set(tl_relay_t *r, const tl_hdr_t *h, bool direct, uint32_t now)
{
	int i = pair_find(r, h->src, h->dst);
	if (!direct) {
		if (i >= 0)
			memset(&r->pair[i], 0, sizeof(r->pair[i]));
		return;
	}
	if (i < 0) {				// a free place, or the one that was seen the longest ago
		i = 0;
		for (int k = 0; k < TL_RELAY_PAIRS && r->pair[i].a[0]; k++)
			if (!r->pair[k].a[0] || now - r->pair[k].ms > now - r->pair[i].ms)
				i = k;
		cpy(r->pair[i].a, h->src);
		cpy(r->pair[i].b, h->dst);
	}
	r->pair[i].ms = now;
}

static void tell(tl_relay_t *r, const tl_hdr_t *h, const tl_rburst_t *b, uint32_t now)
{
	if (!r->told)
		return;
	tl_relayed_t t = { .ms = now, .kind = h->kind };
	cpy(t.src, h->src);
	cpy(t.dst, h->dst);
	for (unsigned i = 0; b && i < TL_MAX_BLK && !t.ptype; i++)
		if (b->have & (1u << i))
			t.ptype = b->blk[i][2] & 0x0Fu;
	r->told(r->ctx, &t);
}

static bool there(const tl_link_t *L, const char *call, uint32_t now, uint32_t lately)
{
	const tl_peer_t *p = tl_link_peer(L, call);
	return p && p->direct_ms && now - p->direct_ms < lately;
}

// With another relay about: the one that hears the station best goes first, and the others hear that it does. (By itself: at once)
static uint32_t turn_ms(const tl_link_t *L, const char *dst, uint32_t now)
{
	if (!tl_link_relay_near(L, now))
		return 0;
	unsigned slot = 4;
	if (there(L, dst, now, TL_RELAY_KNOWN_MS))
		slot = tl_link_peer(L, dst)->rssi >= tl_levels[L->cfg.calling].sens_dbm + 8 ? 0 : 2;
	return (slot + rnd(L, 0, 2)) * tl_relay_guard_ms(L->cfg.calling);
}

static bool same_way(const tl_hdr_t *a, const tl_hdr_t *b) { return tl_call_equal(a->src, b->src) && tl_call_equal(a->dst, b->dst); }

// From a burst's end until its station's answer would have come, had it one, and what its sender does then would be heard
static uint32_t answer_ms(const tl_link_t *L, const tl_hdr_t *h)
{
	return TL_ACK_DELAY_MS + hdr_ms(L) + tl_relay_guard_ms(L->cfg.calling) + tl_link_fm_ms(L, h);
}

// ---- What is heard --------------------------------------------------------------------------------------------------------
bool tl_relay_takes(tl_link_t *L, const tl_hdr_t *h, uint8_t rest, uint32_t now)
{
	tl_relay_t *r = L->relay;
	if (h->flags & TL_HF_RELAYED) {		// another relay is at it
		const uint32_t end = now + ms_of_us(tl_blocks_airtime_us(h->level, h->nblk, h->blen));
		see(r, h, now);
		for (unsigned i = 0; i < TL_RELAY_Q; i++)
			if (r->q[i].used && r->q[i].h.burst == h->burst && same_way(&r->q[i].h, h))
				r->q[i].at_ms = end + rnd(L, 10, TL_RELAY_SLOT_MS - 5u);	// (this one's goes too: others may hear only that)
		if (r->x.st != TL_RX_NONE && r->x.b.h.burst == h->burst && same_way(&r->x.b.h, h)) {
			if (r->x.st != TL_RX_BACK)	// (it has its answer already: that goes back if the other gets none)
				r->x.st = TL_RX_WAIT;
			r->x.second = true;
			r->x.b.at_ms = end + answer_ms(L, h);
			r->x.b.till_ms = r->x.b.at_ms + hdr_ms(L) + 600u;
		}
		return false;
	}
	if (h->kind == TL_K_UI) {
		if (seen(r, h, now))
			return false;
	} else {
		// Its sender goes on before anything was done for it: it has had its answer by itself. (Marked as sent before: it hasn't)
		if (r->x.st != TL_RX_NONE) {
			if (!r->x.sent && !r->x.backs && same_way(&r->x.b.h, h) && !(h->flags & TL_HF_RETRY))
				pair_set(r, h, true, now);
			r->x.st = TL_RX_NONE;	// (two at once is more than it does: the other's sender tries again)
		}
		// ... and one that isn't known here, or that its sender gets on with by itself, only when it says that it had no answer
		if (h->flags & TL_HF_RETRY)
			pair_set(r, h, false, now);
		else if (pair_direct(r, h, now) || !there(L, h->dst, now, TL_RELAY_KNOWN_MS))
			return false;
	}
	r->in.h = *h;
	r->in.rest = rest;
	r->in.have = 0;
	return true;
}

void tl_relay_block(tl_link_t *L, unsigned idx, const uint8_t *raw)
{
	tl_rburst_t *b = &L->relay->in;
	memcpy(b->blk[idx], raw, b->h.blen);
	b->have |= (uint16_t)(1u << idx);
}

void tl_relay_end(tl_link_t *L, uint32_t end, uint32_t now)
{
	tl_relay_t *r = L->relay;
	if (!r->in.have)
		return;				// nothing of it came: its sender will go slower by itself
	const int rssi = L->rx.rssi_n ? L->rx.rssi_sum / L->rx.rssi_n : L->rx.hdr_rssi;
	r->in.rssi = (int16_t)rssi;
	if (r->in.h.kind == TL_K_UI) {
		see(r, &r->in.h, now);
		unsigned pick = 0;		// a free place, or the one that has waited the longest
		for (unsigned i = 0; i < TL_RELAY_Q; i++) {
			if (!r->q[i].used) {
				pick = i;
				break;
			}
			if (at_or_after(r->q[pick].till_ms, r->q[i].till_ms))
				pick = i;
		}
		if (r->q[pick].used)
			r->n_lost++;
		r->q[pick] = r->in;
		r->q[pick].used = true;
		r->q[pick].at_ms = now + rnd(L, 10, TL_RELAY_SLOT_MS - 5u);	// (not all relays at once)
		r->q[pick].till_ms = now + TL_RELAY_HOLD_MS;
		return;
	}
	r->x.st = TL_RX_WAIT;
	r->x.b = r->in;
	r->x.got = 0;
	r->x.sent = r->x.backs = 0;
	r->x.second = false;
	r->x.a_level = tl_next_level_from(tl_floor_rung(L->cfg.calling), r->in.h.level, tl_link_cap(r->in.h.top, L->cfg.top), rssi,
					  tl_link_noise_over(L), r->in.h.nblk, tl_relay_nok(r->in.h.nblk, bits(r->in.have)));
	r->x.b.at_ms = later_of(end, now) + answer_ms(L, &r->in.h) + turn_ms(L, r->in.h.dst, now);
	r->x.b.till_ms = r->x.b.at_ms + hdr_ms(L) + 600u;
}

void tl_relay_answer(tl_link_t *L, const tl_hdr_t *a, uint32_t now)
{
	tl_relay_t *r = L->relay;
	const tl_hdr_t *h = &r->x.b.h;
	if (r->x.st == TL_RX_NONE || a->burst != h->burst || !tl_call_equal(a->src, h->dst) || !tl_call_equal(a->dst, h->src))
		return;
	if (a->rssi == TL_ACK_BACK)		// another relay has handed it back
		r->x.st = TL_RX_NONE;
	if (r->x.st == TL_RX_NONE || (r->x.st == TL_RX_BACK && !r->x.second))
		return;
	r->x.got |= a->bitmap;
	const uint16_t lacks = r->x.b.have & (uint16_t)~r->x.got;
	const uint32_t guard = tl_relay_guard_ms(L->cfg.calling);
	if (lacks && !r->x.second && (!r->x.sent || (r->x.sent < 2 && bits(lacks) <= 2))) {
		// It has some of it, and the rest is here: that goes, unless its sender has heard the answer too and goes on
		r->x.st = TL_RX_GO;
		r->x.b.at_ms = now + guard;
		r->x.b.till_ms = r->x.b.at_ms + hdr_ms(L) + 600u;
		return;
	}
	r->x.st = TL_RX_BACK;
	r->x.ack = *a;
	r->x.ack.rssi = TL_ACK_BACK;
	r->x.ack.bitmap |= r->x.got;
	if (a->level != TL_L_SHARED && r->x.a_level != TL_L_SHARED && tl_rung(r->x.a_level) < tl_rung(a->level))
		r->x.ack.level = r->x.a_level;		// no faster than the first half of the way can do
	r->x.b.at_ms = now + (h->top == TL_L_SHARED && L->cfg.calling == TL_L_SHARED ? TL_FM_ACK_DELAY_MS : guard);
	if (r->x.second)			// the other relay does that, unless it hasn't heard it
		r->x.b.at_ms += hdr_ms(L) + guard;
	else if (!r->x.sent && tl_link_relay_near(L, now))
		r->x.b.at_ms += rnd(L, 0, 2) * guard;
	r->x.b.till_ms = r->x.b.at_ms + 400u;
}

void tl_relay_arriving(tl_relay_t *r, uint32_t until)
{
	if (r->x.st == TL_RX_WAIT || r->x.st == TL_RX_SENT)
		r->x.b.at_ms = later_of(r->x.b.at_ms, until);
}

// ---- What is sent ---------------------------------------------------------------------------------------------------------
bool tl_relay_busy(const tl_link_t *L)
{
	const tl_relay_t *r = L->relay;
	bool is = r->x.st != TL_RX_NONE;
	for (unsigned i = 0; i < TL_RELAY_Q; i++)
		is |= r->q[i].used;
	return is;
}

static uint16_t to_go(const tl_relay_t *r) { return r->x.b.have & (uint16_t)~r->x.got; }

// A burst as it was, but for the mark on its header. Those of its blocks that aren't here, or that its station has, leave a gap: each says
// itself which it is
static void put_burst(tl_link_t *L, tl_rburst_t *b, uint16_t which)
{
	tl_hdr_t h = b->h;
	h.flags |= TL_HF_RELAYED;
	tl_hdr_encode(&h, L->tx.hdr);
	put_rest(L->tx.hdr, b->rest);
	L->tx.calling = L->cfg.calling;
	L->tx.level = h.level;
	L->tx.blen = h.blen;
	L->tx.hdr_pre = 0;
	L->tx.nblk = 0;
	for (unsigned i = 0; i < TL_MAX_BLK; i++)
		if (which & (1u << i))
			L->tx.blk[L->tx.nblk++] = b->blk[i];
	L->last_level = h.level;
}

bool tl_relay_poll(tl_link_t *L, uint32_t now)
{
	tl_relay_t *r = L->relay;
	if (r->x.st != TL_RX_NONE) {
		if (!at_or_after(now, r->x.b.at_ms))
			return false;
		// Nobody has answered: it is sent on, and once more from here when its station was heard just now, so that it is there. After that
		// its sender tries again all the way, or gives up
		if (r->x.st != TL_RX_BACK && (!to_go(r) || r->x.sent >= 2 || (r->x.sent && !there(L, r->x.b.h.dst, now, 60000)))) {
			r->x.st = TL_RX_NONE;
			return false;
		}
		if (r->x.st == TL_RX_BACK) {
			tl_hdr_encode(&r->x.ack, L->tx.hdr);
			L->tx.calling = L->tx.level = L->cfg.calling;
			L->tx.nblk = L->tx.blen = 0;
			L->tx.hdr_pre = r->x.b.h.top == TL_L_SHARED && L->cfg.calling == TL_L_SHARED ? TL_FM_ACK_PREAMBLE : 0;
		} else {
			r->x.st = TL_RX_GO;
			put_burst(L, &r->x.b, to_go(r));
		}
		r->qi = -1;
		L->tx_what = TL_TX_RELAY;
		return true;
	}
	int pick = -1;
	for (int i = 0; i < TL_RELAY_Q; i++) {
		if (r->q[i].used && at_or_after(now, r->q[i].till_ms)) {
			r->q[i].used = false;
			r->n_lost++;
		}
		if (r->q[i].used && at_or_after(now, r->q[i].at_ms) && (pick < 0 || !at_or_after(r->q[i].till_ms, r->q[pick].till_ms)))
			pick = i;
	}
	if (pick < 0 || !at_or_after(now + 35u, L->busy_until))	// (35: what is for everybody has the time right after it for this)
		return false;
	put_burst(L, &r->q[pick], r->q[pick].have);
	r->qi = pick;
	L->tx_what = TL_TX_RELAY;
	return true;
}

void tl_relay_deferred(tl_link_t *L, uint32_t now)
{
	tl_relay_t *r = L->relay;
	if (r->qi >= 0) {
		r->q[r->qi].at_ms = now + rnd(L, 30, 90);
		return;
	}
	r->x.b.at_ms = now + rnd(L, 15, 30);	// (it may be the sender itself, who goes on)
	if (at_or_after(now, r->x.b.till_ms)) {
		r->x.st = TL_RX_NONE;
		r->n_lost++;
	}
}

void tl_relay_sent(tl_link_t *L, uint32_t now)
{
	tl_relay_t *r = L->relay;
	L->backoff_until = now + rnd(L, 50, 250);
	if (r->qi >= 0) {
		tl_rburst_t *b = &r->q[r->qi];
		r->n_all++;
		tell(r, &b->h, b, now);
		b->used = false;
		for (unsigned i = 0; i < TL_RELAY_Q; i++)	// the next of them leaves room for an answer to this one
			if (r->q[i].used && !at_or_after(r->q[i].at_ms, now + 150u))
				r->q[i].at_ms = now + 150u + rnd(L, 0, 100);
		return;
	}
	if (r->x.st == TL_RX_BACK) {
		if (!r->x.backs++) {
			r->n_back++;
			tell(r, &r->x.ack, NULL, now);
		}
		// There is more to come, so its sender goes on at once. If it doesn't it hasn't heard this: a second time, before it gives this
		// burst up and sends all of it again
		const bool more = goes_on(r->x.b.rest, &r->x.b.h) || !all_of(r->x.ack.bitmap, r->x.b.h.nblk);
		if (!more || r->x.backs > 1)
			r->x.st = TL_RX_NONE;
		r->x.b.at_ms = now + tl_relay_guard_ms(L->cfg.calling) + 25u;
		r->x.b.till_ms = r->x.b.at_ms + 200u;
		return;
	}
	const tl_hdr_t *h = &r->x.b.h;
	r->n_one++;
	r->x.sent++;
	tell(r, h, &r->x.b, now);
	r->x.st = TL_RX_SENT;
	r->x.second = false;
	uint32_t by = now + answer_ms(L, h);
	if (L->tx.nblk < h->nblk)		// its station waits for those that weren't sent, too
		by += ms_of_us(tl_blocks_airtime_us(h->level, h->nblk, h->blen)) - ms_of_us(tl_blocks_airtime_us(h->level, L->tx.nblk, h->blen)) + 150u;
	L->busy_until = later_of(L->busy_until, by);
	if (tl_link_relay_near(L, now))		// (it's another's turn before this one's second)
		by += 2u * tl_relay_guard_ms(L->cfg.calling);
	r->x.b.at_ms = by;
	r->x.b.till_ms = by + hdr_ms(L) + 600u;
}

uint32_t tl_relay_next(const tl_link_t *L, uint32_t now, uint32_t max)
{
	const tl_relay_t *r = L->relay;
	uint32_t best = max;
	if (r->x.st != TL_RX_NONE) {
		const uint32_t d = at_or_after(now, r->x.b.at_ms) ? 0 : r->x.b.at_ms - now;
		return d < best ? d : best;
	}
	for (unsigned i = 0; i < TL_RELAY_Q; i++) {
		if (!r->q[i].used)
			continue;
		uint32_t t = r->q[i].at_ms;
		if (!at_or_after(t + 35u, L->busy_until))
			t = L->busy_until - 35u;
		const uint32_t d = at_or_after(now, t) ? 0 : t - now;
		if (d < best)
			best = d;
	}
	return best;
}
