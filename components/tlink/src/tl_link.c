// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
#include "tl_int.h"
#include <string.h>
#include <stdlib.h>

// ---- Range sets ---------------------------------------------------------------------------------------------------
void tl_rset_clear(tl_rset_t *s) { s->n = 0; }

bool tl_rset_add(tl_rset_t *s, uint32_t a, uint32_t b)
{
	if (a >= b)
		return true;
	tl_rset_t o;
	o.n = 0;
	bool placed = false;
#define PUSH(x) do { if (o.n >= TL_MAX_RANGES) return false; o.r[o.n++] = (x); } while (0)
	for (unsigned i = 0; i < s->n; i++) {
		tl_range_t r = s->r[i];
		if (r.b < a) {
			PUSH(r);
		} else if (r.a > b) {
			if (!placed) {
				PUSH(((tl_range_t){ a, b }));
				placed = true;
			}
			PUSH(r);
		} else {
			if (r.a < a)
				a = r.a;
			if (r.b > b)
				b = r.b;
		}
	}
	if (!placed)
		PUSH(((tl_range_t){ a, b }));
#undef PUSH
	*s = o;
	return true;
}

void tl_rset_sub(tl_rset_t *s, uint32_t a, uint32_t b)
{
	if (a >= b)
		return;
	tl_rset_t o;
	o.n = 0;
	for (unsigned i = 0; i < s->n; i++) {
		tl_range_t r = s->r[i];
		if (r.b <= a || r.a >= b) {
			o.r[o.n++] = r;
			continue;
		}
		unsigned need = (r.a < a) + (r.b > b);
		if (o.n + need > TL_MAX_RANGES) {
			o.r[o.n++] = r;		// no room to split: keep it whole (it is sent again, harmless)
			continue;
		}
		if (r.a < a)
			o.r[o.n++] = (tl_range_t){ r.a, a };
		if (r.b > b)
			o.r[o.n++] = (tl_range_t){ b, r.b };
	}
	*s = o;
}

bool tl_rset_covers(const tl_rset_t *s, uint32_t a, uint32_t b)
{
	for (unsigned i = 0; i < s->n; i++)
		if (s->r[i].a <= a && s->r[i].b >= b)
			return true;
	return a >= b;
}

uint32_t tl_rset_total(const tl_rset_t *s)
{
	uint32_t t = 0;
	for (unsigned i = 0; i < s->n; i++)
		t += s->r[i].b - s->r[i].a;
	return t;
}

// ---- Levels -------------------------------------------------------------------------------------------------------
static int thermal_dbm(uint8_t calling)
{
	// -174 dBm/Hz + 6 dB noise figure + 10 log10(receive bandwidth)
	if (tl_levels[calling].mod != TL_MOD_LORA)
		return tl_wide(calling) ? -115 : -126;	// the fast calling level listens in 187 kHz
	return tl_levels[calling].rate < 15000u ? -128 : -125;	// LoRa in 10.4 kHz, or in 20.8 kHz
}

// Either end an FM radio: the answer comes later and takes longer (ours to it, or its own)
uint32_t tl_link_fm_ms(const tl_link_t *L, const tl_hdr_t *h)
{
	if (L->cfg.calling != TL_L_SHARED)
		return 0;
	if (h->top == TL_L_SHARED)
		return TL_FM_ACK_DELAY_MS + (TL_FM_ACK_PREAMBLE - TL_HDR_PREAMBLE) / 2u;
	const tl_peer_t *to = tl_link_peer(L, h->dst);
	return to != NULL && to->top == TL_L_SHARED ? TL_FM_ACK_WAIT_MS : 0;
}

int tl_link_noise_over(const tl_link_t *L) { return L->noise_dbm ? L->noise_dbm - thermal_dbm(L->cfg.calling) : 0; }

uint8_t tl_link_cap(uint8_t a, uint8_t b)
{
	if (a == TL_L_SHARED || b == TL_L_SHARED)
		return TL_L_SHARED;
	return tl_rung(a) <= tl_rung(b) ? a : b;
}

uint8_t tl_next_level_from(int floor, uint8_t cur, uint8_t cap, int rssi, int noise_over, unsigned nblk, unsigned nok)
{
	if (cap == TL_L_SHARED)
		return TL_L_SHARED;
	int capr = tl_rung(cap);
	if (floor < 0)
		floor = 0;
	if (capr < floor)
		capr = floor;
	int r = tl_rung(cur);
	if (r > capr)
		r = capr;
	if (r < floor)
		r = floor;
	unsigned lost = nblk > nok ? nblk - nok : 0;
	if (nblk > 0 && (lost >= 2 || nok == 0))
		return tl_ladder[r > floor ? r - 1 : floor];
	int eff = rssi - (noise_over > 0 ? noise_over : 0);
	int up = -1, hold = -1;
	for (int i = floor; i <= capr; i++) {
		int s = tl_levels[tl_ladder[i]].sens_dbm;
		if (eff >= s + 8)
			up = i;
		if (eff >= s + 3)
			hold = i;
	}
	if (cur == TL_L_SHARED) {
		// First contact: no history on the ladder, so go where the signal says (with the climbing margin)
		return tl_ladder[up >= 0 ? up : (hold >= 0 ? hold : floor)];
	}
	if (up > r && lost == 0)
		return tl_ladder[r + 1];
	if (hold < r)
		return tl_ladder[hold >= 0 ? hold : floor];
	return tl_ladder[r];
}

uint8_t tl_next_level(uint8_t cur, uint8_t cap, int rssi, int noise_over, unsigned nblk, unsigned nok)
{
	return tl_next_level_from(tl_floor_rung(TL_L_SHARED), cur, cap, rssi, noise_over, nblk, nok);
}

// ---- Peers --------------------------------------------------------------------------------------------------------
static tl_peer_t *peer_find(tl_link_t *L, const char *call)
{
	for (unsigned i = 0; i < TL_MAX_PEERS; i++)
		if (L->peers[i].used && tl_call_equal(L->peers[i].call, call))
			return &L->peers[i];
	return NULL;
}

static tl_peer_t *peer_get(tl_link_t *L, const char *call, uint32_t now)
{
	tl_peer_t *p = peer_find(L, call);
	if (p)
		return p;
	unsigned pick = 0;
	uint32_t oldest = 0;
	for (unsigned i = 0; i < TL_MAX_PEERS; i++) {
		if (!L->peers[i].used) {
			pick = i;
			break;
		}
		uint32_t age = now - L->peers[i].heard_ms;
		if (age >= oldest) {
			oldest = age;
			pick = i;
		}
	}
	p = &L->peers[pick];
	memset(p, 0, sizeof(*p));
	p->used = true;
	cpy(p->call, call);
	p->top = TL_L_SHARED;
	p->level = L->cfg.calling;
	p->heard_ms = 0;	// not heard yet: tl_link_rx_header sets it
	(void)now;
	return p;
}

const tl_peer_t *tl_link_peer(const tl_link_t *L, const char *call)
{
	return peer_find((tl_link_t *)L, call);
}

uint8_t tl_link_level_for(const tl_link_t *L, const char *call)
{
	const tl_peer_t *p = tl_link_peer(L, call);
	if (!p || p->heard_ms == 0)
		return L->cfg.calling;
	uint8_t cap = tl_link_cap(p->top, L->cfg.top);
	if (cap == TL_L_SHARED)
		return TL_L_SHARED;
	uint8_t lv = p->level;
	if (lv == TL_L_SHARED)
		return L->cfg.calling;	// not asked for a level yet
	if (tl_rung(lv) > tl_rung(cap))
		lv = cap;
	if (tl_rung(lv) < tl_floor_rung(L->cfg.calling))
		lv = tl_ladder[tl_floor_rung(L->cfg.calling)];
	return lv;
}

// The levels as a link may have them: a calling level that is one, and a top level that is one of the fast ones (on
// a weak-signal calling level a top of "shared only" would put blocks where nobody listening there hears them: the
// calling level itself is the top then)
static void fix_levels(tl_link_t *L)
{
	if (!tl_calling_ok(L->cfg.calling))
		L->cfg.calling = TL_L_SHARED;
	if (!tl_top_ok(L->cfg.top))
		L->cfg.top = TL_L_FSK15K;
	if (L->cfg.top == TL_L_SHARED && tl_weak(L->cfg.calling))
		L->cfg.top = TL_L_LORA9;
	// on the fast calling level the blocks are at least as fast as the header
	if (tl_wide(L->cfg.calling) && (L->cfg.top == TL_L_SHARED || tl_rung(L->cfg.top) < tl_rung(L->cfg.calling)))
		L->cfg.top = L->cfg.calling;
}

// ---- Setup --------------------------------------------------------------------------------------------------------
void tl_link_init(tl_link_t *L, const tl_cfg_t *cfg)
{
	memset(L, 0, sizeof(*L));
	L->cfg = *cfg;
	fix_levels(L);
	L->last_level = L->cfg.calling;
	L->next_msg = (uint8_t)(cfg->rand32 ? cfg->rand32(cfg->ctx) : 1);
	L->next_burst = (uint8_t)(L->next_msg * 7u);
}

void tl_link_free(tl_link_t *L)
{
	for (unsigned i = 0; i < TL_MAX_OUT; i++)
		free(L->out[i].data);
	for (unsigned i = 0; i < TL_MAX_IN; i++)
		free(L->in[i].buf);
	memset(L->out, 0, sizeof(L->out));
	memset(L->in, 0, sizeof(L->in));
}

void tl_link_set_call(tl_link_t *L, const char *call)
{
	cpy(L->cfg.mycall, call);
	L->cfg.mycall[TL_CALL_LEN - 1] = 0;
}

void tl_link_set_levels(tl_link_t *L, uint8_t calling, uint8_t top)
{
	L->cfg.calling = calling;
	L->cfg.top = top;
	fix_levels(L);
}

void tl_link_set_noise(tl_link_t *L, int dbm) { L->noise_dbm = dbm; }

void tl_link_set_relay(tl_link_t *L, tl_relay_t *r)
{
	if (r)
		memset(r, 0, sizeof(*r));
	L->relay = r;
	L->rx.keep = false;		// (a burst that is being heard just now)
}

bool tl_link_relay_near(const tl_link_t *L, uint32_t now) { return L->relay_ms && now - L->relay_ms < TL_RELAY_NEAR_MS; }

static void status(tl_link_t *L, tl_out_t *o, int st, uint32_t done, uint8_t level)
{
	if (L->cfg.status)
		L->cfg.status(L->cfg.ctx, o->handle, st, done, o->len, level);
}

static void out_free(tl_out_t *o)
{
	free(o->data);
	memset(o, 0, sizeof(*o));
}

int tl_link_send(tl_link_t *L, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len, bool reliable,
		 uint32_t now)
{
	if (len == 0 || len > TL_MAX_MSG || dst == NULL || dst[0] == 0)
		return -1;
	if (reliable && tl_call_equal(dst, TL_CALL_ALL))
		return -1;
	uint8_t pk[5];
	if (!tl_call_pack(dst, pk))
		return -1;
	for (unsigned i = 0; i < TL_MAX_OUT; i++) {
		tl_out_t *o = &L->out[i];
		if (o->used)
			continue;
		o->data = malloc(len);
		if (!o->data)
			return -1;
		memcpy(o->data, data, len);
		o->used = true;
		o->handle = ++L->next_handle;
		cpy(o->dst, dst);
		o->ptype = ptype;
		o->msg = L->next_msg++;
		o->reliable = reliable;
		o->len = len;
		tl_rset_clear(&o->todo);
		tl_rset_add(&o->todo, 0, len);
		o->tries = 0;
		o->queued_ms = now;
		status(L, o, TL_ST_QUEUED, 0, reliable ? tl_link_level_for(L, dst) : L->cfg.calling);
		return o->handle;
	}
	return -1;
}

bool tl_link_cancel(tl_link_t *L, int handle)
{
	for (unsigned i = 0; i < TL_MAX_OUT; i++) {
		tl_out_t *o = &L->out[i];
		if (!o->used || o->handle != handle)
			continue;
		if ((L->wait.active && L->wait.b.oi == (int)i) || (L->tx_what != TL_TX_NONE && L->tx_oi == (int)i)) {
			o->stop = true;	// on the air: this burst and its answer finish, then it ends (tl_link_poll)
			return true;
		}
		status(L, o, TL_ST_FAILED, o->len - tl_rset_total(&o->todo), 0);
		out_free(o);
		return true;
	}
	return false;
}

static tl_out_t *out_find(const tl_link_t *L, int handle)
{
	for (unsigned i = 0; i < TL_MAX_OUT; i++)
		if (L->out[i].used && L->out[i].handle == handle)
			return (tl_out_t *)&L->out[i];
	return NULL;
}

bool tl_link_set_air_max(tl_link_t *L, int handle, uint32_t ms)
{
	tl_out_t *o = out_find(L, handle);
	if (o)
		o->air_max_ms = ms;
	return o != NULL;
}

uint32_t tl_link_air_ms(const tl_link_t *L, int handle)
{
	const tl_out_t *o = out_find(L, handle);
	return o ? o->air_ms : 0;
}

unsigned tl_link_queued(const tl_link_t *L)
{
	unsigned n = 0;
	for (unsigned i = 0; i < TL_MAX_OUT; i++)
		n += L->out[i].used;
	return n;
}

// ---- Sending ------------------------------------------------------------------------------------------------------
#define TL_FIRST_BLK 2		// a reliable message's first burst to a station that hasn't named a level yet
#define TL_ASK_LEN 64		// ... and of one that had no answer, so many bytes: nobody may be there, or somebody else was on top of it

// A burst's shape at level with left bytes still to go: its blocks' length (all of a burst's are as long as its
// longest; the last bytes by themselves get a block only as long as they need), a block's data, the blocks it holds
static void burst_shape(uint8_t level, uint32_t left, unsigned *blen, unsigned *cap, unsigned *nmax)
{
	unsigned maxb = tl_levels[level].max_blen;
	unsigned over = TL_BLK_HEAD + 2 + tl_blk_par(level);
	unsigned bl = maxb;
	if (left + over < maxb)
		bl = left + over;
	if (bl < over + 1)
		bl = over + 1;
	unsigned per = tl_airtime_us(level, bl, 0) + 600u;
	unsigned n = (TL_MAX_BURST_MS * 1000u) / per;
	if (n < 1)
		n = 1;
	if (n > TL_MAX_BLK)
		n = TL_MAX_BLK;
	*blen = bl;
	*cap = tl_blk_cap(level, (uint8_t)bl);
	*nmax = n;
}

// A burst on the air: its header on the calling level, then n blocks of blen at level
static uint32_t burst_air_us(uint8_t calling, uint8_t level, unsigned n, unsigned blen)
{
	return tl_hdr_airtime_us(calling) + n * tl_airtime_us(level, blen, 0);
}

uint32_t tl_least_air_ms(uint8_t calling, uint8_t level, uint32_t len, unsigned first)
{
	uint64_t us = 0;
	uint32_t left = len;
	while (left > 0) {
		unsigned blen, cap, nmax;
		burst_shape(level, left, &blen, &cap, &nmax);
		if (first && nmax > first)
			nmax = first;
		first = 0;
		uint32_t blocks = (left + cap - 1u) / cap;
		if (blocks > nmax)
			blocks = nmax;
		us += burst_air_us(calling, level, blocks, blen);
		left = blocks * cap >= left ? 0 : left - blocks * cap;
	}
	return (uint32_t)((us + 999u) / 1000u);
}

// ... where each burst goes a rung faster than the one before, from one level up to another
static uint32_t climb_air_ms(uint8_t calling, uint8_t from, uint8_t to, uint32_t len)
{
	uint32_t us = 0;
	for (int r = tl_rung(from); len && r < tl_rung(to); r++) {
		unsigned blen, cap, nmax;
		burst_shape(tl_ladder[r], len, &blen, &cap, &nmax);
		uint32_t blocks = (len + cap - 1u) / cap;
		if (blocks > nmax)
			blocks = nmax;
		us += burst_air_us(calling, tl_ladder[r], blocks, blen);
		len = blocks * cap >= len ? 0 : len - blocks * cap;
	}
	return ms_of_us(us) + (len ? tl_least_air_ms(calling, to, len, 0) : 0);
}

// Where the level of a station that has named one leads, when it is still on its way up or what was lost lately has taken it down: to what its
// signal here is good for, or to what it was before
static uint8_t leads_to(const tl_link_t *L, const tl_peer_t *p, uint8_t level)
{
	const uint8_t cap = tl_link_cap(p->top, L->cfg.top);
	if (p->steady || level == TL_L_SHARED || cap == TL_L_SHARED)
		return level;
	uint8_t to = tl_next_level_from(tl_floor_rung(L->cfg.calling), TL_L_SHARED, cap, p->rssi, tl_link_noise_over(L), 0, 0);
	if (p->good != TL_L_SHARED && tl_rung(p->good) > tl_rung(to) && tl_rung(p->good) <= tl_rung(cap))
		to = p->good;
	return tl_rung(to) > tl_rung(level) ? to : level;
}

uint8_t tl_link_leads_to(const tl_link_t *L, const char *call)
{
	const tl_peer_t *p = tl_link_peer(L, call);
	const uint8_t level = tl_link_level_for(L, call);
	if (p && p->asked)
		return leads_to(L, p, level);
	const uint8_t cap = p && p->heard_ms ? tl_link_cap(p->top, L->cfg.top) : L->cfg.top;
	return cap == TL_L_SHARED || tl_rung(cap) <= tl_rung(level) ? level : cap;
}

uint32_t tl_link_least_air_ms(const tl_link_t *L, const char *call, uint32_t len)
{
	const tl_peer_t *p = tl_link_peer(L, call);
	const uint8_t level = tl_link_level_for(L, call), to = tl_link_leads_to(L, call);
	if (p && p->asked)
		return climb_air_ms(L->cfg.calling, level, to, len);
	if (to == level)
		return tl_least_air_ms(L->cfg.calling, level, len, TL_FIRST_BLK);	// nothing faster to hope for
	// the first burst as it will go; the rest at the fastest level both may have
	unsigned blen, bcap, nmax;
	burst_shape(level, len, &blen, &bcap, &nmax);
	uint32_t blocks = (len + bcap - 1u) / bcap;
	if (blocks > TL_FIRST_BLK)
		blocks = TL_FIRST_BLK;
	if (blocks > nmax)
		blocks = nmax;
	uint32_t ms = ms_of_us(burst_air_us(L->cfg.calling, level, blocks, blen));
	uint32_t rest = blocks * bcap >= len ? 0 : len - blocks * bcap;
	return ms + (rest ? tl_least_air_ms(L->cfg.calling, to, rest, 0) : 0);
}

// False: the message has ended instead (out of its time on the air)
static bool build_burst(tl_link_t *L, int oi, uint32_t now)
{
	tl_out_t *o = &L->out[oi];
	uint8_t level = o->reliable ? tl_link_level_for(L, o->dst) : L->cfg.calling;
	uint32_t left = tl_rset_total(&o->todo);
	unsigned blen, bcap, nmax;
	burst_shape(level, o->silent && left > TL_ASK_LEN ? TL_ASK_LEN : left, &blen, &bcap, &nmax);
	if (o->silent)
		nmax = 1;
	uint16_t cap = (uint16_t)bcap;
	// A reliable message to a station not yet asked for a level: a short first burst finds it out
	bool settled = true;	// the level is the one this message stays near: the receiver named it, or there is no other
	if (o->reliable) {
		const tl_peer_t *p = tl_link_peer(L, o->dst);
		if ((!p || !p->asked) && nmax > TL_FIRST_BLK)
			nmax = TL_FIRST_BLK;
		bool fm = (p && p->heard_ms != 0 && p->top == TL_L_SHARED) || L->cfg.top == TL_L_SHARED;
		settled = fm || (p && p->asked);
	}

	uint8_t burst = L->next_burst++;
	unsigned n = 0;
	uint32_t going = 0;
	for (unsigned ri = 0; ri < o->todo.n && n < nmax; ri++) {
		uint32_t off = o->todo.r[ri].a;
		while (off < o->todo.r[ri].b && n < nmax) {
			uint32_t dl = o->len - off;
			if (dl > cap)
				dl = cap;
			tl_blk_t b = { (uint8_t)n, (uint8_t)(burst & 15u), o->msg, o->ptype, 0, off, o->len,
				       o->data + off, (uint16_t)dl };
			tl_blk_encode(&b, level, (uint8_t)blen, L->blkbuf[n]);
			L->made.off[n] = off;
			L->made.len[n] = (uint16_t)dl;
			L->tx.blk[n] = L->blkbuf[n];
			n++;
			off += dl;
			going += dl;
		}
	}
	uint32_t air = ms_of_us(burst_air_us(L->cfg.calling, level, n, blen));
	if (o->air_max_ms) {
		// this burst, and the least the rest needs after it where that is known
		uint32_t rest = left > going ? left - going : 0;
		uint32_t more = settled && !o->silent && rest ? tl_least_air_ms(L->cfg.calling, level, rest, 0) : 0;
		const tl_peer_t *p = tl_link_peer(L, o->dst);
		const bool tight = o->air_ms + air + more > o->air_max_ms, up = !o->slow || tl_rung(level) > tl_rung(o->slow_at);
		bool ends = o->air_ms + air > o->air_max_ms;
		if (tight && !ends) {	// not at this level: then at the one that this leads to, if there is time for that, and it gets there soon
			const uint8_t to = p ? leads_to(L, p, level) : level, next = tl_rung(to) > tl_rung(level) ? tl_ladder[tl_rung(level) + 1] : level;
			ends = (!up && o->slow >= TL_SLOW_MOST) || o->air_ms + air + climb_air_ms(L->cfg.calling, next, to, rest) > o->air_max_ms;
		}
		o->slow = !tight ? 0 : up ? 1 : (uint8_t)(o->slow + 1u);
		if (up)
			o->slow_at = level;
		if (ends) {
			status(L, o, TL_ST_NO_AIR, o->len - left, level);
			out_free(o);
			return false;
		}
	}
	L->tx_air_ms = air;

	tl_hdr_t h;
	memset(&h, 0, sizeof(h));
	h.kind = o->reliable ? TL_K_DATA : TL_K_UI;
	cpy(h.src, L->cfg.mycall);
	cpy(h.dst, o->dst);
	h.level = level;
	h.top = L->cfg.top;
	h.nblk = (uint8_t)n;
	h.blen = (uint8_t)blen;
	h.burst = burst;
	h.flags = (uint8_t)((o->tries ? TL_HF_RETRY : 0) | (L->relay ? TL_HF_RELAY : 0));
	tl_hdr_encode(&h, L->tx.hdr);
	if (o->reliable)
		put_rest(L->tx.hdr, rest_of(left > going ? left - going : 0));
	L->tx.hdr_pre = 0;
	L->tx.calling = L->cfg.calling;
	L->tx.level = level;
	L->tx.nblk = (uint8_t)n;
	L->tx.blen = (uint8_t)blen;
	L->made.oi = oi;
	L->made.handle = o->handle;
	L->made.burst = burst;
	L->made.level = level;
	L->made.nblk = (uint8_t)n;
	L->tx_what = o->reliable ? TL_TX_DATA : TL_TX_UI;
	L->tx_oi = oi;
	L->last_level = level;
	status(L, o, TL_ST_SENDING, o->len - left, level);
	(void)now;
	return true;
}

// The message that our last burst for one station is of, if an answer to it from there still counts; else NULL
static tl_out_t *waiting(tl_link_t *L, const tl_hdr_t *h, const char *station)
{
	tl_out_t *o = &L->out[L->wait.b.oi];
	return L->wait.b.nblk && o->used && o->handle == L->wait.b.handle && h->burst == L->wait.b.burst && tl_call_equal(station, o->dst) ? o : NULL;
}

static void ack_timeout(tl_link_t *L, uint32_t now)
{
	tl_out_t *o = &L->out[L->wait.b.oi];
	L->wait.active = false;
	if (!o->used)
		return;
	o->tries++;
	o->silent = true;
	tl_peer_t *p = peer_get(L, o->dst, now);
	p->fails++;
	if (p->top != TL_L_SHARED && L->cfg.top != TL_L_SHARED && p->level != TL_L_SHARED) {
		int r = tl_rung(p->level);
		if (r > tl_floor_rung(L->cfg.calling))
			p->level = tl_ladder[r - 1];	// no answer: a rung lower
		p->steady = false;
	}
	if (o->tries >= TL_MAX_TRIES) {
		status(L, o, TL_ST_FAILED, o->len - tl_rset_total(&o->todo), p->level);
		out_free(o);
	}
	L->backoff_until = now + rnd(L, 100, 400) * (1u + (o->used ? o->tries : 0));
	// Around a relay there may be somebody that we don't hear, who sends at the same time: not both at once again
	if (o->used && tl_link_relay_near(L, now)) {
		const uint32_t air = 2u * L->tx_air_ms;
		L->backoff_until += rnd(L, 0, o->tries * (air < 500u ? 500u : air > 6000u ? 6000u : air));
	}
}

// A packet is on its way in: it may be the answer that is waited for
void tl_link_arriving(tl_link_t *L, uint32_t now)
{
	const uint32_t until = now + 60u;
	if (L->wait.active)
		L->wait.ack_by = later_of(L->wait.ack_by, until);
	if (L->relay)
		tl_relay_arriving(L->relay, until);
}

// Our own burst, sent on by a relay: its station answers that one, and the relay hands the answer on
static void ours_relayed(tl_link_t *L, const tl_hdr_t *h, uint32_t now)
{
	uint32_t until = now + ms_of_us(tl_blocks_airtime_us(h->level, h->nblk, h->blen)) + 30u;
	if (h->kind == TL_K_DATA) {
		until += TL_ACK_DELAY_MS + 2u * hdr_ms(L) + tl_relay_guard_ms(L->cfg.calling) + tl_link_fm_ms(L, h);
		if (L->wait.active && waiting(L, h, h->dst))
			L->wait.ack_by = until + 450u;
	}
	L->busy_until = later_of(L->busy_until, until);
}

static void handle_ack(tl_link_t *L, tl_out_t *o, const tl_hdr_t *h, uint32_t now)
{
	tl_ours_t *b = &L->wait.b;
	const bool whole = all_of(h->bitmap, b->nblk);
	L->wait.active = false;
	o->silent = false;
	uint32_t before = tl_rset_total(&o->todo);
	for (unsigned i = 0; i < b->nblk; i++)
		if (h->bitmap & (1u << i))
			tl_rset_sub(&o->todo, b->off[i], b->off[i] + b->len[i]);
	b->nblk = 0;		// (a relay may hand the same answer back twice)
	uint32_t after = tl_rset_total(&o->todo);
	tl_peer_t *p = peer_get(L, o->dst, now);
	p->top = h->top;
	uint8_t cap = tl_link_cap(h->top, L->cfg.top);
	uint8_t lv = h->level;
	if (cap == TL_L_SHARED)
		lv = TL_L_SHARED;
	else if (lv == TL_L_SHARED || tl_rung(lv) > tl_rung(cap))
		lv = lv == TL_L_SHARED ? TL_L_FSK4K8 : cap;
	if (lv != TL_L_SHARED && tl_rung(lv) < tl_floor_rung(L->cfg.calling))
		lv = tl_ladder[tl_floor_rung(L->cfg.calling)];
	p->steady = lv == TL_L_SHARED || (whole && tl_rung(lv) <= tl_rung(b->level));
	if (whole || !p->asked)
		p->good = lv;
	p->level = lv;
	p->asked = true;
	p->fails = 0;
	L->last_level = lv;
	o->tries = after < before ? 0 : (uint8_t)(o->tries + 1);
	if (after == 0) {
		status(L, o, TL_ST_DELIVERED, o->len, lv);
		out_free(o);
	} else if (o->tries >= TL_MAX_TRIES) {
		status(L, o, TL_ST_FAILED, o->len - after, lv);
		out_free(o);
	} else {
		status(L, o, TL_ST_SENDING, o->len - after, lv);
	}
	// The exchange goes on at once: the next burst may follow straight away
	L->busy_until = now;
	L->backoff_until = now + 5;
}

bool tl_link_poll(tl_link_t *L, uint32_t now, tl_tx_t **tx)
{
	if (L->tx_what != TL_TX_NONE || L->rx.active)
		return false;
	if (L->ack.due) {
		if (!at_or_after(now, L->ack.at_ms))
			return false;
		tl_hdr_encode(&L->ack.h, L->tx.hdr);
		L->tx.calling = L->cfg.calling;
		L->tx.level = L->cfg.calling;
		L->tx.nblk = 0;
		L->tx.blen = 0;
		L->tx.hdr_pre = L->cfg.calling == TL_L_SHARED ? L->ack.pre : 0;
		L->tx_ack_relayed = L->ack.relayed;
		L->ack.due = false;
		L->tx_what = TL_TX_ACK;
		*tx = &L->tx;
		return true;
	}
	if (L->wait.active) {
		if (!at_or_after(now, L->wait.ack_by))
			return false;
		ack_timeout(L, now);
	}
	if (L->relay) {
		if (tl_relay_poll(L, now)) {
			*tx = &L->tx;
			return true;
		}
		if (tl_relay_busy(L))	// the others first
			return false;
	}
	if (!at_or_after(now, L->busy_until) || !at_or_after(now, L->backoff_until))
		return false;
	// Oldest message first
	int pick = -1;
	for (unsigned i = 0; i < TL_MAX_OUT; i++) {
		if (!L->out[i].used)
			continue;
		if (pick < 0 || (int32_t)(L->out[i].handle - L->out[pick].handle) < 0)
			pick = (int)i;
	}
	if (pick < 0)
		return false;
	if (L->out[pick].stop) {	// cancelled while its last burst was going
		tl_out_t *o = &L->out[pick];
		status(L, o, TL_ST_FAILED, o->len - tl_rset_total(&o->todo), 0);
		out_free(o);
		return false;
	}
	if (!build_burst(L, pick, now))
		return false;
	*tx = &L->tx;
	return true;
}

// An answer to a burst, somebody else's or our own: how long to keep still, for the next one. One that is heard says itself how long it takes.
// But where a relay is, its sender may be out of our hearing, and then it is the relay's copy that we would hear, long after we had begun on
// top of it
static uint32_t others_go_on(const tl_link_t *L, const tl_hdr_t *a, uint32_t now)
{
	const tl_peer_t *p = tl_link_peer(L, a->dst);
	if (L->relay || !tl_link_relay_near(L, now) || (p && !p->relayed && p->heard_ms) || a->burst != L->others.burst ||
	    (!L->others.more && all_of(a->bitmap, L->others.nblk)) || !tl_call_equal(a->dst, L->others.src) || !tl_call_equal(a->src, L->others.dst))
		return 150;
	// The answer is handed back (or this was that), the next burst goes, as long as one can be (the relay may have it go slower than the answer
	// says), and then the relay listens for an answer once more, before its header can be made out
	const uint32_t guard = tl_relay_guard_ms(L->cfg.calling);
	return (a->rssi == TL_ACK_BACK ? 0 : guard + hdr_ms(L)) + 30u + hdr_ms(L) + TL_MAX_BURST_MS + TL_ACK_DELAY_MS + hdr_ms(L) + 2u * guard;
}

void tl_link_tx_deferred(tl_link_t *L, uint32_t now)
{
	if (L->tx_what == TL_TX_ACK) {
		L->ack.due = true;	// an ACK keeps its turn
		L->ack.at_ms = now + 10;
	} else if (L->tx_what == TL_TX_RELAY) {
		if (L->relay)
			tl_relay_deferred(L, now);
	} else {
		L->backoff_until = now + rnd(L, 60, 300);
	}
	L->tx_what = TL_TX_NONE;
}

void tl_link_tx_done(tl_link_t *L, uint32_t now)
{
	L->stat_tx++;
	if ((L->tx_what == TL_TX_DATA || L->tx_what == TL_TX_UI) && L->out[L->tx_oi].used)
		L->out[L->tx_oi].air_ms += L->tx_air_ms;
	switch (L->tx_what) {
	case TL_TX_ACK:
		// Give the sender the floor for its next burst, and the relay between the two its turn before that
		L->backoff_until = now + 250 + rnd(L, 0, 250) + (L->tx_ack_relayed ? tl_relay_guard_ms(L->cfg.calling) + hdr_ms(L) : 0u);
		if (L->tx_ack_relayed)
			L->backoff_until = later_of(L->backoff_until, now + others_go_on(L, &L->ack.h, now));
		break;
	case TL_TX_UI: {
		tl_out_t *o = &L->out[L->tx_oi];
		if (o->used) {
			for (unsigned i = 0; i < L->made.nblk; i++)
				tl_rset_sub(&o->todo, L->made.off[i], L->made.off[i] + L->made.len[i]);
			if (tl_rset_total(&o->todo) == 0) {
				status(L, o, TL_ST_SENT, o->len, L->cfg.calling);
				out_free(o);
			}
		}
		// (a relay sends it on right away: its header has come by then, and says for how long)
		L->backoff_until = now + rnd(L, 50, 250) + (!L->relay && tl_link_relay_near(L, now) ? TL_RELAY_SLOT_MS + hdr_ms(L) : 0u);
		break;
	}
	case TL_TX_DATA: {
		L->wait.b = L->made;
		L->wait.active = true;
		L->wait.ack_by = now + TL_ACK_DELAY_MS + hdr_ms(L) + 450;
		// With a relay near, no answer isn't the end of it: the relay waits for one as well, and then its header comes. (On a
		// weak-signal level a preamble alone takes that long to be told from noise: tl_link_arriving)
		if (tl_link_relay_near(L, now))
			L->wait.ack_by += tl_relay_guard_ms(L->cfg.calling) + hdr_ms(L);
		else if (tl_weak(L->cfg.calling))
			L->wait.ack_by += 2u * tl_relay_guard_ms(L->cfg.calling);
		// An FM radio's ACK comes later (TL_FM_ACK_WAIT_MS); so may that of a station not heard yet, on the level
		// such radios share
		const tl_peer_t *p = tl_link_peer(L, L->out[L->wait.b.oi].dst);
		if (L->cfg.calling == TL_L_SHARED && (p == NULL || p->top == TL_L_SHARED))
			L->wait.ack_by += TL_FM_ACK_WAIT_MS;
		break;
	}
	case TL_TX_RELAY:
		if (L->relay)			// (it can have been told to stop being one meanwhile)
			tl_relay_sent(L, now);
		break;
	default:
		break;
	}
	L->tx_what = TL_TX_NONE;
}

// ---- Receiving ----------------------------------------------------------------------------------------------------
static bool done_has(tl_link_t *L, const char *src, uint8_t msg, uint32_t total, uint32_t now)
{
	for (unsigned i = 0; i < TL_MAX_DONE; i++) {
		tl_done_t *d = &L->done[i];
		if (d->src[0] && d->msg == msg && d->total == total && now - d->ms < 600000u && tl_call_equal(d->src, src))
			return true;
	}
	return false;
}

static void done_add(tl_link_t *L, const char *src, uint8_t msg, uint32_t total, uint32_t now)
{
	tl_done_t *d = &L->done[L->done_next];
	L->done_next = (uint8_t)((L->done_next + 1u) % TL_MAX_DONE);
	cpy(d->src, src);
	d->msg = msg;
	d->total = total;
	d->ms = now;
}

static void accept(tl_link_t *L, const tl_hdr_t *h, const tl_blk_t *b, int rssi, uint32_t now)
{
	if (b->total == 0 || done_has(L, h->src, b->msg, b->total, now))
		return;
	if (b->offset == 0 && b->dlen == b->total) {
		done_add(L, h->src, b->msg, b->total, now);
		if (L->cfg.deliver)
			L->cfg.deliver(L->cfg.ctx, h->src, h->dst, b->ptype, b->data, b->total, h->level, rssi);
		return;
	}
	if (b->total > TL_MAX_MSG)
		return;
	tl_in_t *in = NULL;
	for (unsigned i = 0; i < TL_MAX_IN; i++) {
		tl_in_t *c = &L->in[i];
		if (c->used && c->msg == b->msg && tl_call_equal(c->src, h->src)) {
			if (c->total == b->total) {
				in = c;
			} else {
				free(c->buf);	// a new message under an old number
				memset(c, 0, sizeof(*c));
			}
			break;
		}
	}
	if (!in) {
		unsigned pick = 0;
		uint32_t oldest = 0;
		for (unsigned i = 0; i < TL_MAX_IN; i++) {
			if (!L->in[i].used) {
				pick = i;
				break;
			}
			if (now - L->in[i].last_ms >= oldest) {
				oldest = now - L->in[i].last_ms;
				pick = i;
			}
		}
		in = &L->in[pick];
		free(in->buf);
		memset(in, 0, sizeof(*in));
		in->buf = malloc(b->total);
		if (!in->buf)
			return;
		in->used = true;
		cpy(in->src, h->src);
		cpy(in->dst, h->dst);
		in->msg = b->msg;
		in->ptype = b->ptype;
		in->total = b->total;
	}
	memcpy(in->buf + b->offset, b->data, b->dlen);
	tl_rset_add(&in->have, b->offset, b->offset + b->dlen);
	in->last_ms = now;
	in->rssi = (int16_t)rssi;
	in->level = h->level;
	if (tl_rset_covers(&in->have, 0, in->total)) {
		done_add(L, in->src, in->msg, in->total, now);
		if (L->cfg.deliver)
			L->cfg.deliver(L->cfg.ctx, in->src, in->dst, in->ptype, in->buf, in->total, in->level, in->rssi);
		free(in->buf);
		memset(in, 0, sizeof(*in));
	}
}

static bool can_hear(const tl_link_t *L, uint8_t level)
{
	return L->cfg.top == TL_L_SHARED ? level == TL_L_SHARED : level < TL_L_COUNT;
}

bool tl_link_rx_header(tl_link_t *L, uint8_t *buf, const uint8_t *bad, int rssi, uint32_t now, tl_rxplan_t *plan)
{
	tl_hdr_t h;
	if (!tl_hdr_decode(buf, bad, &h)) {
		L->stat_bad_hdr++;
		return false;
	}
	const bool copy = h.kind == TL_K_ACK ? h.rssi == TL_ACK_BACK : (h.flags & TL_HF_RELAYED) != 0;
	const bool relay = h.kind != TL_K_ACK && !copy && (h.flags & TL_HF_RELAY);
	if (copy || relay)
		L->relay_ms = now ? now : 1;
	if (relay)
		cpy(L->relay_call, h.src);
	if (tl_call_equal(h.src, L->cfg.mycall)) {
		if (copy)
			ours_relayed(L, &h, now);
		if (copy || !L->relay)
			return false;
		L->relay->clash_ms = now ? now : 1;	// somebody else goes by this name: sent on like anybody's
	}
	L->stat_rx++;
	bool for_us = tl_call_equal(h.dst, L->cfg.mycall);
	tl_out_t *const answers = h.kind == TL_K_ACK && for_us ? waiting(L, &h, h.src) : NULL;
	tl_peer_t *p = peer_get(L, h.src, now);
	p->top = h.top;
	p->heard_ms = now ? now : 1;
	if (h.kind != TL_K_ACK)
		p->relay = (h.flags & TL_HF_RELAY) != 0;
	// Heard from itself, or only through a relay: then how strong it is says something about that
	if (!copy) {
		p->direct_ms = p->heard_ms;
		p->relayed = false;
		p->rssi = (int16_t)rssi;
	} else if (!p->direct_ms || now - p->direct_ms > 600000u) {
		p->relayed = true;
		p->rssi = (int16_t)rssi;
	}
	if (p->top == TL_L_SHARED)
		p->level = TL_L_SHARED;
	L->last_rssi = (int16_t)rssi;

	if (h.kind == TL_K_ACK) {
		if (answers) {
			handle_ack(L, answers, &h, now);
		} else {
			L->busy_until = later_of(L->busy_until, now + others_go_on(L, &h, now));	// its sender's next burst may follow
			if (L->relay && !for_us)
				tl_relay_answer(L, &h, now);
		}
		return false;
	}

	uint32_t blocks_ms = ms_of_us(tl_blocks_airtime_us(h.level, h.nblk, h.blen));
	uint32_t end = now + blocks_ms;
	uint32_t nav = end + (h.kind == TL_K_DATA ? TL_ACK_DELAY_MS + hdr_ms(L) + 60 : 30);
	// A relay near: its turn is after that, for its own header (which says for how long) or, when this is its copy, for the answer
	if (!L->relay && tl_link_relay_near(L, now)) {
		if (h.kind == TL_K_DATA)
			nav += tl_relay_guard_ms(L->cfg.calling) + hdr_ms(L);
		else if (!copy)
			nav += TL_RELAY_SLOT_MS + hdr_ms(L);
	}
	if (h.kind == TL_K_DATA) {
		nav += tl_link_fm_ms(L, &h);
		cpy(L->others.src, h.src);
		cpy(L->others.dst, h.dst);
		L->others.burst = h.burst;
		L->others.nblk = h.nblk;
		L->others.more = goes_on(buf[HDR_REST], &h);
	}
	L->busy_until = later_of(L->busy_until, nav);
	if (!(L->wait.active && for_us))
		L->backoff_until = L->busy_until + rnd(L, 20, 220);
	if (h.nblk == 0 || !can_hear(L, h.level))
		return false;
	const bool mine = h.kind == TL_K_UI || for_us;
	const bool keep = L->relay && !(h.kind == TL_K_DATA && for_us) && tl_relay_takes(L, &h, h.kind == TL_K_DATA ? buf[HDR_REST] : 0, now);
	if (!mine && !keep)
		return false;
	L->rx.active = true;
	L->rx.for_us = for_us;
	L->rx.mine = mine;
	L->rx.keep = keep;
	L->rx.end_ms = end;
	L->rx.h = h;
	L->rx.bitmap = 0;
	L->rx.rssi_sum = 0;
	L->rx.rssi_n = 0;
	L->rx.hdr_rssi = rssi;
	L->last_level = h.level;
	plan->level = h.level;
	plan->nblk = h.nblk;
	plan->blen = h.blen;
	plan->until_ms = end + 150;
	return true;
}

void tl_link_rx_block(tl_link_t *L, uint8_t *buf, const uint8_t *bad, int rssi, uint32_t now)
{
	if (!L->rx.active)
		return;
	tl_blk_t b;
	if (!tl_blk_decode(buf, L->rx.h.level, L->rx.h.blen, bad, &b) || b.burst4 != (L->rx.h.burst & 15u) ||
	    b.idx >= L->rx.h.nblk) {
		L->stat_bad_blk++;
		return;
	}
	L->rx.bitmap |= (uint16_t)(1u << b.idx);
	L->rx.rssi_sum += rssi;
	L->rx.rssi_n++;
	L->last_rssi = (int16_t)rssi;
	if (L->rx.keep && L->relay)
		tl_relay_block(L, b.idx, buf);
	if (L->rx.mine)
		accept(L, &L->rx.h, &b, rssi, now);
}

void tl_link_rx_end(tl_link_t *L, uint32_t now)
{
	if (!L->rx.active)
		return;
	L->rx.active = false;
	if (L->rx.keep && L->relay)
		tl_relay_end(L, L->rx.end_ms, now);
	if (L->rx.h.kind != TL_K_DATA || !L->rx.for_us)
		return;
	int rssi = L->rx.rssi_n ? L->rx.rssi_sum / L->rx.rssi_n : L->rx.hdr_rssi;
	// A relay sends the same burst again, or only what was missing of it: all that has come of it counts then
	const bool again = (L->rx.h.flags & TL_HF_RELAYED) && L->had.burst == L->rx.h.burst && L->had.nblk == L->rx.h.nblk && now - L->had.ms < 60000u &&
			   tl_call_equal(L->had.src, L->rx.h.src);
	const uint16_t got = (uint16_t)(L->rx.bitmap | (again ? L->had.bitmap : 0));
	unsigned nok = 0;
	for (unsigned i = 0; i < 16; i++)
		nok += (got >> i) & 1u;
	if (L->rx.h.flags & TL_HF_RELAYED)	// (what the relay itself didn't get isn't in its copy)
		nok = tl_relay_nok(L->rx.h.nblk, nok);
	cpy(L->had.src, L->rx.h.src);
	L->had.burst = L->rx.h.burst;
	L->had.nblk = L->rx.h.nblk;
	L->had.bitmap = got;
	L->had.ms = now;
	uint8_t cap = tl_link_cap(L->cfg.top, L->rx.h.top);
	uint8_t next = tl_next_level_from(tl_floor_rung(L->cfg.calling), L->rx.h.level, cap, rssi, tl_link_noise_over(L), L->rx.h.nblk, nok);
	tl_hdr_t *a = &L->ack.h;
	memset(a, 0, sizeof(*a));
	a->kind = TL_K_ACK;
	cpy(a->src, L->cfg.mycall);
	cpy(a->dst, L->rx.h.src);
	a->level = next;
	a->top = L->cfg.top;
	a->burst = L->rx.h.burst;
	a->bitmap = got;
	a->rssi = (uint8_t)(rssi <= -TL_ACK_BACK ? TL_ACK_BACK - 1 : (rssi > 0 ? 0 : -rssi));
	L->ack.due = true;
	// To an FM radio (its top level is the shared one): later, behind a long preamble, so its receive path, back
	// from sending, finds the header
	bool fm = L->rx.h.top == TL_L_SHARED && L->cfg.calling == TL_L_SHARED;
	L->ack.at_ms = now + (fm ? TL_FM_ACK_DELAY_MS : TL_ACK_DELAY_MS);
	L->ack.pre = fm ? TL_FM_ACK_PREAMBLE : 0;
	L->ack.relayed = (L->rx.h.flags & TL_HF_RELAYED) != 0;
	L->last_level = next;
	// Our own queued traffic waits for this exchange
	uint32_t free_at = L->ack.at_ms + 400 + (fm ? (TL_FM_ACK_PREAMBLE - TL_HDR_PREAMBLE) / 2u : 0u);
	if (at_or_after(free_at, L->busy_until))
		L->busy_until = free_at;
}

uint32_t tl_link_next_ms(const tl_link_t *L, uint32_t now, uint32_t max)
{
	uint32_t best = L->relay ? tl_relay_next(L, now, max) : max;
	if (L->ack.due) {
		uint32_t d = at_or_after(now, L->ack.at_ms) ? 0 : L->ack.at_ms - now;
		if (d < best)
			best = d;
	}
	if (L->wait.active) {
		uint32_t d = at_or_after(now, L->wait.ack_by) ? 0 : L->wait.ack_by - now;
		if (d < best)
			best = d;
	} else if (tl_link_queued(L)) {
		uint32_t t = L->busy_until;
		if (at_or_after(L->backoff_until, t))
			t = L->backoff_until;
		uint32_t d = at_or_after(now, t) ? 0 : t - now;
		if (d < best)
			best = d;
	}
	return best;
}
