// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Relays (tl_relay.c, docs/air-link.md 9) on a pretend channel: radios with a signal strength between each two of them, or none, so that some
// hear each other and others only the relay. The radios are as main/radio.c works them: half duplex, a packet is heard only by one that was
// listening before its preamble was over, a LoRa preamble is told from noise after five symbols and a strong signal at once, of two packets on
// top of each other one is heard only if it is 6 dB stronger, and near a level's limit some are lost.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tl_link.h"

#define NMAX 6
#define NOISE -125
#define AIRS 1024
#define NEVER -200.0

typedef struct {
	int from;
	uint8_t level;
	bool hdr;
	uint8_t buf[255];
	uint16_t len;
	uint64_t t0, t1;		// microseconds
	uint32_t pre_us;		// its preamble
} air_t;

typedef struct {
	tl_link_t L;
	tl_relay_t R;
	bool relay;
	enum { LISTENS, SENDS, BLOCKS } st;
	uint64_t since, tx_end;		// it listens as it does since then; its burst is over then
	tl_rxplan_t plan;
	unsigned got;
	uint32_t air_ms, headers;
	// what came of it
	unsigned n, bytes;
	uint32_t last_len;
	char from[TL_CALL_LEN];
	uint8_t last[TL_MAX_MSG];
	int state, handle;
	bool deaf;			// switched off
} node_t;

static node_t N[NMAX];
static int nn;
static air_t air[AIRS];
static int nair;
static double sig[NMAX][NMAX];		// how strong a is at b, dBm
static double (*moving)(int a, int b, double s);
static double drops;			// the share of blocks that are lost whatever the signal
static int lose, lose_n = 1, lose_of;	// the so-many-th block from now of that one doesn't get to anybody, nor do those right after it
static uint64_t now_us;
static unsigned long long rng = 88172645463325252ull;
static int fails, checks;

static uint32_t xr(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (uint32_t)rng;
}
static double ur(void) { return (xr() >> 8) / 16777216.0; }
static uint32_t rand_cb(void *c) { (void)c; return xr(); }
static uint32_t ms(void) { return (uint32_t)(now_us / 1000); }
static double strength(int a, int b) { return moving ? moving(a, b, now_us / 1e6) : sig[a][b]; }

static void check(bool ok, const char *what)
{
	checks++;
	if (!ok)
		fails++;
	printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

// For the long run: what was given to be sent, and what came of it
#define SENT 4000
static struct { int from, to, handle, state; uint32_t len; uint32_t sum; uint8_t there[NMAX]; } given[SENT];
static int ngiven, twice, broken;
static uint32_t sum(const uint8_t *d, uint32_t n)
{
	uint32_t h = 2166136261u;
	while (n--)
		h = (h ^ *d++) * 16777619u;
	return h;
}

static void deliver(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *d, uint32_t len, uint8_t level, int rssi)
{
	node_t *n = ctx;
	if (ngiven) {
		uint32_t k;
		memcpy(&k, d, 4);
		if (k >= (uint32_t)ngiven || given[k].len != len || given[k].sum != sum(d, len))
			broken++;
		else if (given[k].there[n - N]++)
			twice++;
	}
	(void)dst; (void)ptype; (void)level; (void)rssi;
	n->n++;
	n->bytes += len;
	n->last_len = len;
	snprintf(n->from, sizeof(n->from), "%s", src);
	memcpy(n->last, d, len);
}

static void status(void *ctx, int handle, int state, uint32_t done, uint32_t total, uint8_t level)
{
	node_t *n = ctx;
	(void)done; (void)total; (void)level;
	for (int k = ngiven - 1; k >= 0 && k >= ngiven - 200; k--)
		if (given[k].from == (int)(n - N) && given[k].handle == handle)
			given[k].state = state;
	n->state = state;
	n->handle = handle;
}

static uint32_t symbol_us(uint8_t level) { return (uint32_t)((1000000ull << tl_levels[level].sf) / tl_levels[level].rate); }

static void put_air(int from, uint8_t level, bool hdr, const uint8_t *b, unsigned len, uint64_t t, uint64_t dur, unsigned pre)
{
	if (nair == AIRS) {
		printf("too much on the air\n");
		exit(1);
	}
	const tl_level_t *l = &tl_levels[level];
	air_t *a = &air[nair++];
	*a = (air_t){ .from = from, .level = level, .hdr = hdr, .len = (uint16_t)len, .t0 = t, .t1 = t + dur };
	a->pre_us = l->mod == TL_MOD_LORA ? pre * symbol_us(level) : (uint32_t)(pre * 1000000ull / l->rate);
	memcpy(a->buf, b, len);
}

static void begin(int i, const tl_tx_t *tx)
{
	const uint8_t mod = tl_levels[tx->calling].mod;
	const unsigned pre = tx->hdr_pre ? tx->hdr_pre : mod == TL_MOD_MANCH ? TL_HDR_PREAMBLE : mod == TL_MOD_LORA ? 8 : tl_levels[tx->calling].preamble;
	uint64_t t = now_us, d = tl_airtime_us(tx->calling, TL_HDR_LEN, pre);
	put_air(i, tx->calling, true, tx->hdr, TL_HDR_LEN, t, d, pre);
	t += d + (tx->nblk ? TL_GAP_US : 0);
	for (unsigned k = 0; k < tx->nblk; k++) {
		d = tl_airtime_us(tx->level, tx->blen, 0);
		put_air(i, tx->level, false, tx->blk[k], tx->blen, t, d, tl_levels[tx->level].preamble);
		t += d + 600;
	}
	N[i].st = SENDS;
	N[i].tx_end = t;
	N[i].air_ms += (uint32_t)((t - now_us) / 1000);
	N[i].headers++;
}

static bool stronger(const air_t *a, int at)	// than all else that is there meanwhile
{
	const double r = strength(a->from, at);
	for (int k = 0; k < nair; k++) {
		const air_t *b = &air[k];
		if (b->from != a->from && b->from != at && b->t1 > a->t0 && b->t0 < a->t1 && strength(b->from, at) > r - 6)
			return false;
	}
	return true;
}

static void over(const air_t *a)		// a packet has ended: who has it?
{
	if (!a->hdr && a->from == lose_of && lose && !--lose) {
		lose = --lose_n > 0;
		return;
	}
	for (int j = 0; j < nn; j++) {
		node_t *n = &N[j];
		if (j == a->from || n->deaf || n->st == SENDS)
			continue;
		const bool lora = tl_levels[a->level].mod == TL_MOD_LORA;
		const uint32_t needs = lora ? 5 * symbol_us(a->level) : a->pre_us / 3;	// of its preamble, to find it by
		if (a->hdr ? n->st != LISTENS || a->level != n->L.cfg.calling || n->since > a->t0 + a->pre_us - needs
			   : n->st != BLOCKS || a->level != n->plan.level || n->since > a->t0 + 2000)
			continue;
		const double r = strength(a->from, j), m = r - tl_levels[a->level].sens_dbm;
		if (!stronger(a, j) || ur() > 1.0 / (1.0 + exp(-m)) || (!a->hdr && drops && ur() < drops))
			continue;
		if (!a->hdr && lora && a->len != n->plan.blen)	// a LoRa packet says how long it is: this is none of the burst's
			continue;
		uint8_t b[255];
		for (unsigned k = a->len; k < sizeof(b); k++)	// ... any other is read to the length that was to come
			b[k] = (uint8_t)xr();
		memcpy(b, a->buf, a->len);
		if (m < 6 && !lora)		// a few bad bytes, for the Reed-Solomon to put right
			for (int q = (int)(ur() * (a->hdr ? 3 : 6)); q > 0; q--)
				b[xr() % a->len] ^= (uint8_t)(1 + xr() % 255);
		if (a->hdr) {
			if (tl_link_rx_header(&n->L, b, NULL, (int)lround(r), ms(), &n->plan)) {
				n->st = BLOCKS;
				n->since = now_us;
				n->got = 0;
			}
		} else {
			tl_link_rx_block(&n->L, b, NULL, (int)lround(r), ms());
			if (++n->got >= n->plan.nblk) {
				tl_link_rx_end(&n->L, ms());
				n->st = LISTENS;
				n->since = now_us + 1000;
			}
		}
	}
}

// Its look at the channel before it sends: a strong signal, or a LoRa preamble that it has made out
static bool strong(int i)
{
	for (int k = 0; k < nair; k++)
		if (air[k].from != i && air[k].t0 <= now_us && air[k].t1 > now_us && strength(air[k].from, i) > NOISE + 10)
			return true;
	return false;
}
static bool preamble(int i)
{
	const uint8_t c = N[i].L.cfg.calling;
	if (tl_levels[c].mod != TL_MOD_LORA)
		return false;
	for (int k = 0; k < nair; k++) {
		const air_t *a = &air[k];
		if (a->from != i && a->level == c && a->t1 > now_us && a->t0 + 5 * symbol_us(c) <= now_us && N[i].since <= a->t0 + a->pre_us - 5 * symbol_us(c) &&
		    strength(a->from, i) > tl_levels[c].sens_dbm - 1)
			return true;
	}
	return false;
}

static void step(void)
{
	for (int k = 0; k < nair; k++)
		if (air[k].t1 <= now_us && air[k].t1 > now_us - 1000)
			over(&air[k]);
	int w = 0;
	for (int k = 0; k < nair; k++)
		if (air[k].t1 + 60000000ull > now_us && (air[k].t1 + 1000 > now_us || nair < AIRS / 2))
			air[w++] = air[k];
	nair = w;
	for (int i = 0; i < nn; i++) {
		node_t *n = &N[i];
		if (n->deaf)
			continue;
		if (n->st == SENDS && now_us >= n->tx_end) {
			n->st = LISTENS;
			n->since = now_us + 1000;
			tl_link_tx_done(&n->L, ms());
		} else if (n->st == BLOCKS && (int32_t)(ms() - n->plan.until_ms) >= 0) {
			tl_link_rx_end(&n->L, ms());
			n->st = LISTENS;
			n->since = now_us + 1000;
		}
		if (n->st != LISTENS || (now_us / 1000) % 5 != (unsigned)i % 5)	// (it looks every few milliseconds)
			continue;
		tl_tx_t *tx;
		const bool pre = preamble(i);
		if (pre)
			tl_link_arriving(&n->L, ms());
		if (tl_link_poll(&n->L, ms(), &tx)) {
			if (pre || strong(i))
				tl_link_tx_deferred(&n->L, ms());
			else
				begin(i, tx);
		}
	}
	now_us += 1000;
}

static void run(double s)
{
	for (const uint64_t end = now_us + (uint64_t)(s * 1e6); now_us < end;)
		step();
}

static const char *const calls[NMAX] = { "ZL1ABC-7", "ZL2XYZ-7", "RELAY1", "ZL3DEF-9", "RELAY2", "ZL4GHI" };
enum { A, B, R, C, R2, D };		// (R and R2 are relays where a test says so)

static void setup(int n, uint8_t calling, bool relays)
{
	for (int i = 0; i < NMAX; i++)
		tl_link_free(&N[i].L);
	memset(N, 0, sizeof(N));
	nn = n;
	nair = 0;
	now_us = 5000000;
	moving = NULL;
	drops = 0;
	lose = 0;
	lose_n = 1;
	lose_of = R;
	for (int i = 0; i < NMAX; i++)
		for (int j = 0; j < NMAX; j++)
			sig[i][j] = NEVER;
	for (int i = 0; i < n; i++) {
		tl_cfg_t c = { .top = TL_L_FSK15K, .calling = calling, .ctx = &N[i], .deliver = deliver, .status = status, .rand32 = rand_cb };
		snprintf(c.mycall, sizeof(c.mycall), "%s", calls[i]);
		tl_link_init(&N[i].L, &c);
		tl_link_set_noise(&N[i].L, NOISE);
		if (relays && (i == R || i == R2)) {
			N[i].relay = true;
			tl_link_set_relay(&N[i].L, &N[i].R);
		}
	}
}
static void hear(int a, int b, double dbm) { sig[a][b] = sig[b][a] = dbm; }

static uint8_t big[TL_MAX_MSG];
static int give(int from, const char *to, uint32_t len, bool rel)
{
	for (uint32_t i = 0; i < len; i++)
		big[i] = (uint8_t)xr();
	return tl_link_send(&N[from].L, to, rel ? TL_PT_FILE : TL_PT_AX25, big, len, rel, ms());
}

// len bytes from one to another, until it is known what became of them: the seconds that took, or -1 when they didn't get there whole or its
// sender was told something else
static double moved(int from, int to, uint32_t len, double most)
{
	const uint64_t t0 = now_us;
	const unsigned had = N[to].n;
	const int h = give(from, calls[to], len, true);
	while (now_us - t0 < (uint64_t)(most * 1e6)) {
		step();
		if (N[from].handle == h && (N[from].state == TL_ST_DELIVERED || N[from].state == TL_ST_FAILED))
			break;
	}
	const bool there = N[to].n == had + 1 && N[to].last_len == len && !memcmp(N[to].last, big, len);
	const bool said = N[from].handle == h && N[from].state == TL_ST_DELIVERED;
	if (there != said)
		printf("    %s, and its sender was told %s\n", there ? "it got there" : "it didn't get there", said ? "that it did" : "that it didn't");
	return there && said ? (now_us - t0) / 1e6 : -1;
}

static double fades(int a, int b, double s)	// A and B lose each other after 12 s; the relay hears both all along
{
	if (a == R || b == R)
		return -98;
	return s < 17 ? -100 : NEVER;
}
static double comes(int a, int b, double s)	// ... and the other way round: they find each other
{
	if (a == R || b == R)
		return -98;
	return s < 25 ? NEVER : -97;
}

static void for_everybody(void)
{
	printf("Two that only the relay hears: what is for everybody\n");
	setup(3, TL_L_LORA7, true);
	hear(A, R, -105);
	hear(B, R, -108);
	give(A, TL_CALL_ALL, 60, false);
	run(4);
	check(N[B].n == 1 && !memcmp(N[B].last, big, 60) && !strcmp(N[B].from, calls[A]), "gets to the other, once, under its sender's name");
	check(N[R].n == 1, "and to the relay itself");
	check(N[R].R.n_all == 1 && N[R].headers == 1 && N[A].headers == 1, "sent on once, and that isn't sent on again");
	check(tl_link_relay_near(&N[A].L, ms()) && tl_link_relay_near(&N[B].L, ms()), "both know that a relay is near");
	const tl_peer_t *p = tl_link_peer(&N[B].L, calls[A]);
	check(p && p->relayed && p->rssi == -108 && !strcmp(tl_peer_way(p), ", through a relay"), "the other knows that it came through one");
	give(A, TL_CALL_ALL, 500, false);
	run(20);
	check(N[B].n == 2 && N[B].last_len == 500 && !memcmp(N[B].last, big, 500), "one of three blocks gets there whole");
	const unsigned had = N[B].n;
	for (int k = 0; k < 40; k++) {
		give(k & 1 ? A : B, TL_CALL_ALL, 40 + xr() % 100, false);
		run(2 + ur() * 5);
	}
	run(5);
	printf("    of 40 one after another, 20 each way: %u and %u got there\n", N[B].n - had, N[A].n);
	check(N[B].n - had >= 19 && N[A].n >= 19, "20 positions each way get there");
	give(A, TL_CALL_ALL, 60, false);
	give(B, TL_CALL_ALL, 60, false);	// both at once, and neither hears the other
	give(A, TL_CALL_ALL, 60, false);
	run(12);
	printf("    3 at once, from two that don't hear each other: the relay had %u\n", N[R].n - 42);

	printf("Everybody hears everybody, and there are two relays\n");
	setup(6, TL_L_LORA7, true);
	for (int i = 0; i < 6; i++)
		for (int j = 0; j < i; j++)
			hear(i, j, -95);
	give(A, TL_CALL_ALL, 60, false);
	run(6);
	check(N[B].n == 1 && N[C].n == 1 && N[D].n == 1 && N[R].n == 1 && N[R2].n == 1, "each has it once");
	check(N[R].headers == 1 && N[R2].headers == 1 && N[A].headers == 1, "each relay has sent it on once, and none another's copy");
	run(20);
	check(N[R].headers + N[R2].headers == 2, "and then it is quiet");
	setup(6, TL_L_LORA7, true);
	hear(A, R, -95);
	hear(A, R2, -100);
	hear(R, R2, -90);
	hear(R, B, -95);
	hear(R2, C, -95);
	give(B, TL_CALL_ALL, 60, false);
	run(4);
	give(C, TL_CALL_ALL, 60, false);
	run(4);
	for (int k = 0; k < 20; k++) {
		give(A, TL_CALL_ALL, 60, false);
		run(5);
	}
	check(N[B].n >= 19 && N[C].n >= 19, "one that hears only the one relay and one that hears only the other both have what is for everybody");
	const unsigned was = N[R].headers + N[R2].headers;
	const double t = moved(A, B, 6000, 200), u = moved(A, C, 6000, 200);
	printf("    6 KB to the one in %.1f s, to the other in %.1f s; the relays sent %u bursts\n", t, u, N[R].headers + N[R2].headers - was);
	check(t > 0 && u > 0 && t < 60 && u < 60, "and what is for one of them goes through the right one");
}

static void for_one(void)
{
	static const struct { double a, b; uint32_t len; double most; const char *what; } way[] = {
		{ -100, -100, 60, 12, "a text, both halves strong" },
		{ -100, -100, 30000, 200, "30 KB, both halves strong" },
		{ -124, -100, 2000, 300, "2 KB, the first half weak" },
		{ -100, -124, 2000, 300, "2 KB, the second half weak" },
		{ -126, -126, 1000, 240, "1 KB, both halves weak" },
		{ -110, -95, 12000, 240, "12 KB, one half better than the other" },
	};
	printf("Two that only the relay hears: what is for one of them\n");
	for (unsigned i = 0; i < sizeof(way) / sizeof(way[0]); i++) {
		setup(3, TL_L_LORA7, true);
		hear(A, R, way[i].a);
		hear(B, R, way[i].b);
		const double t = moved(A, B, way[i].len, way[i].most), u = moved(B, A, way[i].len, way[i].most);
		char s[120];
		snprintf(s, sizeof(s), "%s: there and back (%.1f s and %.1f s; at %s)", way[i].what, t, u, tl_levels[tl_link_level_for(&N[A].L, calls[B])].name);
		check(t > 0 && u > 0, s);
		check(N[R].n == 0, "the relay takes none of it for its own");
	}
	const tl_peer_t *p = tl_link_peer(&N[A].L, calls[B]);
	check(p && p->relayed, "each knows that the other is heard through a relay");
	setup(3, TL_L_LORA7, true);
	hear(A, R, -90);
	hear(B, R, -90);
	moved(A, B, 30000, 200);
	const uint8_t lv = tl_link_level_for(&N[A].L, calls[B]);
	const unsigned sent = N[A].headers, on = N[R].R.n_one;
	lose = 3;
	check(moved(A, B, 3000, 60) > 0 && N[A].headers == sent + 1 && N[R].R.n_one == on + 2 && tl_link_level_for(&N[A].L, calls[B]) == lv,
	      "a block that is lost after the relay comes from there again: its sender sends nothing twice, and goes no slower");
	drops = 0.02;
	double lossy = 0;
	for (int k = 0; k < 4; k++) {
		const double s = moved(A, B, 30000, 200);
		lossy += s > 0 ? s : 1000;
	}
	printf("    four times 30 KB with 2 of 100 blocks lost on each half: %.0f s, at %s in the end; %u bursts, and %u for what was missing\n", lossy,
	       tl_levels[tl_link_level_for(&N[A].L, calls[B])].name, N[A].headers, N[R].R.n_one - N[A].headers);
	check(lossy < 450, "all of it gets there, as fast as with none lost or nearly");
	setup(3, TL_L_LORA7, true);
	hear(A, R, -90);
	hear(B, R, -90);
	moved(A, B, 60, 60);
	const uint8_t at = tl_link_level_for(&N[A].L, calls[B]);
	unsigned h = N[A].headers;
	lose_of = A;
	lose = 4;
	lose_n = 3;
	give(A, calls[B], 9000, true);
	while (N[A].headers < h + 2 && now_us < 60000000)
		step();
	check(N[A].L.tx.nblk > 1 && tl_rung(N[A].L.tx.level) == tl_rung(at) + 1, "three of ten that are lost before it, strong as both are: the next burst goes faster all the same");
	run(60);
	check(N[B].last_len == 9000 && N[A].state == TL_ST_DELIVERED, "... and all of it gets there");
	// Somebody that A doesn't hear starts just as the relay would go on with A's burst: the relay waits, and A has stopped waiting when the answer comes
	double took[2];
	unsigned bursts[2];
	for (int k = 0; k < 2; k++) {
		setup(4, TL_L_LORA7, true);
		hear(A, R, -90);
		hear(B, R, -90);
		hear(C, R, -90);
		moved(A, B, 60, 60);
		moved(A, B, 3000, 60);
		h = N[A].headers;
		const uint64_t t0 = now_us;
		const int f = give(A, calls[B], 2400, true);
		while (N[A].st != SENDS)
			step();
		while (N[A].st == SENDS)
			step();
		if (k)
			tl_link_send(&N[C].L, TL_CALL_ALL, TL_PT_AX25, big, 200, false, ms());
		N[C].L.busy_until = N[C].L.backoff_until = ms();
		while (now_us - t0 < 60000000 && !(N[A].handle == f && N[A].state >= TL_ST_DELIVERED))
			step();
		took[k] = (now_us - t0) / 1e6;
		bursts[k] = N[A].headers - h;
		check(N[A].state == TL_ST_DELIVERED, k ? "somebody else comes in between it and its answer: it gets there" : "a file of one burst");
	}
	printf("    in %.1f s instead of %.1f s\n", took[1], took[0]);
	check(bursts[1] == bursts[0], "... and an answer that comes late counts: nothing is sent twice");

	printf("Without the relay none of it would\n");
	setup(3, TL_L_LORA7, false);
	hear(A, R, -100);
	hear(B, R, -100);
	check(moved(A, B, 60, 60) < 0 && N[A].state == TL_ST_FAILED, "a text fails");

	printf("To one that is switched off\n");
	setup(3, TL_L_LORA7, true);
	hear(A, R, -100);
	hear(B, R, -100);
	N[B].deaf = true;
	const uint64_t t0 = now_us;
	check(moved(A, B, 400, 120) < 0 && N[A].state == TL_ST_FAILED, "its sender is told that it failed");
	printf("    after %.0f s, %.1f s of it the relay's on the air\n", (now_us - t0) / 1e6, N[R].air_ms / 1000.0);
	N[B].deaf = false;
	N[B].since = now_us;
	check(moved(A, B, 400, 60) > 0, "and the next one gets there, once it is on again");
}

// A file, with 2 min 30 s on the air at most. Whether it gets there; *air: how long it was on the air, in seconds
static bool in_time(int from, int to, uint32_t len, double *air)
{
	const unsigned had = N[to].n;
	const int h = give(from, calls[to], len, true);
	uint32_t most = 0;
	tl_link_set_air_max(&N[from].L, h, 150000);
	for (const uint64_t t0 = now_us; now_us - t0 < 600000000ull && !(N[from].handle == h && N[from].state >= TL_ST_DELIVERED);) {
		const uint32_t a = tl_link_air_ms(&N[from].L, h);
		most = a > most ? a : most;
		step();
	}
	*air = most / 1000.0;
	return N[from].state == TL_ST_DELIVERED && N[to].n == had + 1 && N[to].last_len == len && !memcmp(N[to].last, big, len);
}

static bool taken(int from, int to, uint32_t len) { return tl_link_least_air_ms(&N[from].L, calls[to], len) <= 150000; }

// What fits in its time on the air is asked before a file goes, and after each of its bursts. Right after a text the level is still on its way
// up, a burst at a time: the file is judged by where that leads, and not by how far it has got
static void what_fits(void)
{
	printf("What fits in 2 min 30 s\n");
	char s[160];
	double air, sum = 0;
	for (int relay = 0; relay < 2; relay++) {
		const char *const way = relay ? "through the relay" : "from one to the other";
		for (int k = 0; k < 2; k++) {	// (k: the text's block is lost the first time)
			setup(relay ? 3 : 2, TL_L_LORA7, relay);
			hear(A, relay ? R : B, -90);
			hear(B, relay ? R : A, -90);
			lose_of = relay ? R : A;
			lose = k;
			moved(A, B, 24, 60);
			snprintf(s, sizeof(s), "%s, strong, after a short text%s: a photo of 60 KB is taken", way, k ? " that was lost once" : "");
			check(taken(A, B, 60000), s);
			const bool there = in_time(A, B, 60000, &air);
			snprintf(s, sizeof(s), "... and it gets there, in %.0f s on the air", air);
			check(there && air < 90, s);
		}
		// Where it can't be: no, at once, or after a few bursts that found it out
		setup(relay ? 3 : 2, TL_L_LORA7, relay);
		hear(A, relay ? R : B, -118);
		hear(B, relay ? R : A, -118);
		moved(A, B, 24, 90);
		snprintf(s, sizeof(s), "%s, weak: a file of 24 KB isn't", way);
		check(!taken(A, B, 24000), s);
	}
	setup(3, TL_L_LORA7, true);
	hear(A, R, -95);
	hear(B, R, -110);
	moved(A, B, 24, 60);
	const bool there = in_time(A, B, 90000, &air);
	snprintf(s, sizeof(s), "90 KB with the second half of the way weak, which its sender can't know: it is ended after %.0f s on the air", air);
	check(!there && N[A].state == TL_ST_NO_AIR && air < 40, s);
	int n = 0;
	for (int k = 0; k < 20; k++) {
		setup(3, TL_L_LORA7, true);
		hear(A, R, -90);
		hear(B, R, -90);
		drops = 0.05;
		n += in_time(A, B, 60000, &air);
		sum += air;
	}
	snprintf(s, sizeof(s), "60 KB as the first thing, with 5 of 100 blocks lost on each half: %d of 20 get there, in %.0f s on the air", n, sum / 20);
	check(n == 20 && sum / 20 < 90, s);
	n = 0;
	for (int k = 0; k < 20; k++) {
		setup(2, TL_L_LORA7, false);
		hear(A, B, -90);
		drops = 0.03;
		n += in_time(A, B, 45000, &air);
	}
	snprintf(s, sizeof(s), "45 KB from one to the other with 3 of 100 lost: %d of 20", n);
	check(n >= 19, s);
	// Two levels at each of which a block is lost in the first three bursts, which keeps it there: each is given its time
	setup(2, TL_L_LORA7, false);
	hear(A, B, -90);
	lose_of = A;
	const int h = give(A, calls[B], 90000, true);
	tl_link_set_air_max(&N[A].L, h, 150000);
	unsigned was = 0, at[TL_L_COUNT] = { 0 };
	while (now_us < 400000000 && !(N[A].handle == h && N[A].state >= TL_ST_DELIVERED)) {
		step();
		if (N[A].headers == was)
			continue;
		was = N[A].headers;
		const uint8_t l = N[A].L.tx.level;
		if ((l == TL_L_LORA5 || l == TL_L_FSK4K8) && at[l]++ < 3)
			lose = 2;
	}
	check(at[TL_L_LORA5] >= 4 && at[TL_L_FSK4K8] >= 4 && N[A].state == TL_ST_DELIVERED, "90 KB, held up at two levels on the way up: it gets there");
}

// A file from one to the other, with 2 min 30 s on the air at most, while the other has something for everybody every so many seconds. It can't
// hear when the file's bursts go: some of what it sends is on top of them
static void while_it_calls(uint32_t len, double every, double dbm, double most)
{
	const int n = 30;
	int there = 0, calls_there = 0, called = 0;
	double took = 0, longest = 0;
	for (int k = 0; k < n; k++) {
		setup(3, TL_L_LORA7, true);
		hear(A, R, dbm);
		hear(B, R, dbm);
		give(A, TL_CALL_ALL, 60, false);
		run(3);
		moved(A, B, 60, 60);
		const uint64_t t0 = now_us;
		const unsigned had = N[A].n;
		const int h = give(A, calls[B], len, true);
		tl_link_set_air_max(&N[A].L, h, 150000);
		double next = now_us / 1e6 + ur() * every;
		while (now_us - t0 < 600000000ull && !(N[A].handle == h && N[A].state >= TL_ST_DELIVERED)) {
			step();
			if (now_us / 1e6 < next)
				continue;
			next += every * (0.5 + ur());
			if (tl_link_queued(&N[B].L) < 2) {
				const uint8_t call[60] = "here";
				called++;
				tl_link_send(&N[B].L, TL_CALL_ALL, TL_PT_AX25, call, sizeof(call), false, ms());
			}
		}
		const double t = (now_us - t0) / 1e6;
		there += N[A].state == TL_ST_DELIVERED && N[B].last_len == len && !memcmp(N[B].last, big, len);
		took += t;
		longest = t > longest ? t : longest;
		run(20);
		calls_there += N[A].n - had;
	}
	char s[160];
	snprintf(s, sizeof(s), "%u KB at %.0f dBm, a call every %.0f s: %d of %d there, in %.0f s (%.0f s the longest); %d of %d calls", len / 1000, dbm, every,
		 there, n, took / n, longest, calls_there, called);
	check(there >= n - 1 && took / n < most, s);
}

static void with_calls(void)
{
	printf("A file through the relay, while the one that it is for calls to everybody\n");
	while_it_calls(24000, 1e6, -95, 80);
	while_it_calls(24000, 30, -95, 90);
	while_it_calls(24000, 10, -95, 110);
	while_it_calls(60000, 10, -95, 180);
	while_it_calls(24000, 10, -112, 230);
}

// The seconds that len bytes take with a relay beside, and without. The relay hears both, or one of them, or none
static void leaves_alone(double at_a, double at_b, double each, const char *what)
{
	double t[2] = { 0, 0 };
	unsigned bad = 0, helped = 0;
	for (int on = 0; on < 2; on++)
		for (int k = 0; k < 6; k++) {
			setup(3, TL_L_LORA7, on);
			hear(A, B, each);
			hear(A, R, at_a);
			hear(B, R, at_b);
			double u = moved(A, B, 9000, 300);
			bad += u < 0;
			t[on] += u;
			for (int m = 0; m < 5; m++) {
				u = moved(m & 1 ? A : B, m & 1 ? B : A, 80, 60);
				bad += u < 0;
				t[on] += u;
			}
			helped += N[R].R.n_one;
		}
	char s[160];
	snprintf(s, sizeof(s), "%s: %.0f s instead of %.0f s, bursts sent on for nothing: %u", what, t[1], t[0], helped);
	check(!bad && t[1] < t[0] * 1.12, s);
}

static void odds_and_ends(void)
{
	printf("Two that hear each other are left to it: 9 KB and five texts, six times over\n");
	leaves_alone(-100, -100, -100, "the relay hears both");
	leaves_alone(-100, NEVER, -100, "it hears only the sender");
	leaves_alone(NEVER, -100, -100, "it hears only the other");
	leaves_alone(-85, -120, -108, "it is much stronger than they are to each other");

	printf("They lose each other halfway through, and the relay has both\n");
	setup(3, TL_L_LORA7, true);
	moving = fades;
	double t = moved(A, B, 40000, 300);
	printf("    40 KB in %.1f s, %u bursts of them through the relay\n", t, N[R].R.n_one);
	check(t > 12 && N[R].R.n_one > 2, "the rest goes through it");
	setup(3, TL_L_LORA7, true);
	moving = comes;
	t = moved(A, B, 60000, 400);
	const unsigned by = N[R].R.n_one;
	printf("    and found each other: 60 KB in %.1f s, %u bursts of them through the relay\n", t, by);
	check(t > 0, "found each other: it gets there");
	moved(A, B, 9000, 100);
	moved(A, B, 9000, 100);
	const unsigned then = N[R].R.n_one;
	moved(A, B, 9000, 100);
	check(N[R].R.n_one - then <= 1, "and before long the relay leaves them to it");

	printf("One hears the other, but isn't heard by it\n");
	setup(3, TL_L_LORA7, true);
	hear(A, R, -100);
	hear(B, R, -100);
	sig[A][B] = -100;
	t = moved(A, B, 5000, 100);
	const double u = moved(B, A, 5000, 100);
	printf("    5 KB in %.1f s, and back in %.1f s\n", t, u);
	check(t > 0 && u > 0, "both ways get there");

	printf("Two send to a third at once, all of it through the relay, and somebody else's positions with it\n");
	setup(4, TL_L_LORA7, true);
	hear(A, R, -100);
	hear(B, R, -102);
	hear(C, R, -104);
	give(R, TL_CALL_ALL, 30, false);	// (its own position: so they know that it is there)
	run(3);
	N[B].n = N[B].bytes = 0;
	const int ha = give(A, calls[B], 8000, true);
	run(0.7);
	const int hc = give(C, calls[B], 3000, true);
	run(3);
	give(C, TL_CALL_ALL, 50, false);
	bool a_done = false, c_done = false;
	for (int k = 0; k < 400000 && !(a_done && c_done); k++) {
		step();
		a_done |= N[A].handle == ha && N[A].state == TL_ST_DELIVERED;
		c_done |= N[C].handle == hc && N[C].state == TL_ST_DELIVERED;
	}
	run(20);
	printf("    after %.0f s: %u messages of 3, %u bytes; let go unsent %u\n", now_us / 1e6 - 5, N[B].n, N[B].bytes, N[R].R.n_lost);
	check(a_done && c_done && N[B].n == 3 && N[B].bytes == 11050, "all three get there");

	printf("Two relays that both hear both\n");
	setup(5, TL_L_LORA7, true);
	hear(A, R, -100);
	hear(B, R, -102);
	hear(A, R2, -103);
	hear(B, R2, -98);
	hear(R, R2, -90);
	t = moved(A, B, 6000, 200);
	printf("    6 KB in %.1f s: %u bursts through the one, %u through the other\n", t, N[R].R.n_one, N[R2].R.n_one);
	check(t > 0, "with the relays hearing each other: it gets there");
	setup(5, TL_L_LORA7, true);
	hear(A, R, -100);
	hear(B, R, -104);
	hear(A, R2, -109);
	hear(B, R2, -95);
	t = moved(A, B, 6000, 300);
	printf("    6 KB in %.1f s: %u and %u\n", t, N[R].R.n_one, N[R2].R.n_one);
	check(t > 0, "and with them not");

	printf("A radio that goes by the relay's own name\n");
	setup(3, TL_L_LORA7, true);
	hear(A, R, -100);
	hear(B, R, -100);
	tl_link_set_call(&N[R].L, calls[A]);
	give(A, TL_CALL_ALL, 60, false);
	run(4);
	check(N[B].n == 1 && N[R].R.clash_ms, "is sent on all the same, and the relay knows");
	setup(3, TL_L_LORA7, true);
	hear(A, R, -100);
	hear(B, R, -100);

	printf("The relay's own\n");
	check(moved(A, R, 3000, 60) > 0 && moved(R, B, 3000, 60) > 0, "a file to it, and one from it");
	check(N[R].R.n_one == 0, "isn't sent on");
	give(R, TL_CALL_ALL, 60, false);
	run(3);
	const tl_peer_t *p = tl_link_peer(&N[A].L, calls[R]);
	check(N[A].n == 1 && N[B].n == 2 && !strcmp(N[A].L.relay_call, calls[R]) && p && !strcmp(tl_peer_way(p), ", a relay"), "its position gets to both, and says that it is a relay");
}

static void levels(void)
{
	static const struct { uint8_t calling; double dbm; uint32_t len; double most; } v[] = {
		{ TL_L_SHARED, -100, 6000, 120 }, { TL_L_FSK100K, -80, 60000, 120 }, { TL_L_LORA11, -134, 120, 900 }, { TL_L_LORA12, -137, 60, 1500 },
		{ TL_L_LORA12N, -140, 40, 2400 },
	};
	printf("On the other calling levels\n");
	for (unsigned i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
		setup(3, v[i].calling, true);
		hear(A, R, v[i].dbm);
		hear(B, R, v[i].dbm);
		const double t = moved(A, B, v[i].len, v[i].most), u = moved(B, A, v[i].len, v[i].most);
		const unsigned had = N[B].n;
		for (int k = 0; k < 3 && N[B].n == had; k++) {	// (nobody answers it, and near a level's limit one in twenty is lost)
			give(A, TL_CALL_ALL, 40, false);
			run(tl_hdr_airtime_us(v[i].calling) / 1e6 * 12 + 4);
		}
		char s[120];
		snprintf(s, sizeof(s), "%s at %.0f dBm: %u bytes there and back (%.1f s, %.1f s)", tl_levels[v[i].calling].name, v[i].dbm, v[i].len, t, u);
		check(t > 0 && u > 0, s);
		check(N[B].n == had + 1, "... and what is for everybody");
	}
	printf("One of them an FM radio's (it has the shared level alone, and is slow to turn round)\n");
	setup(3, TL_L_SHARED, true);
	hear(A, R, -100);
	hear(B, R, -100);
	tl_link_set_levels(&N[B].L, TL_L_SHARED, TL_L_SHARED);
	check(moved(A, B, 1500, 200) > 0 && moved(B, A, 1500, 200) > 0, "there and back");
}

// Anything at all for forty minutes, in any lie of the land: some hear each other well, some just about, some not at all, and with five or
// more of them two are relays. It is far more than such a channel ever has to carry: something is on the air half of the time
static void long_run(int rounds)
{
	unsigned told = 0, one = 0, all = 0, all_there = 0, all_could = 0, untold = 0, loud = 0, stuck = 0;
	uint64_t air_us[2] = { 0, 0 };
	printf("Anything at all, %d places of 40 minutes each\n", rounds);
	for (int r = 0; r < rounds; r++) {
		const int n = 3 + (int)(xr() % 4);
		setup(n, TL_L_LORA7, true);
		for (int i = 0; i < n; i++)
			for (int j = 0; j < i; j++) {
				const double base = i == R || j == R ? 0.12 : 0.5;	// the relay stands where it hears most of them
				hear(i, j, ur() < base ? NEVER : -85 - ur() * 40);
			}
		ngiven = 1;
		memset(given, 0, sizeof(given));
		for (int m = 0; m < 200; m++) {
			int from = (int)(xr() % (unsigned)n), to = (int)(xr() % (unsigned)n);
			const bool rel = to != from && ur() < 0.35;
			if (!tl_link_queued(&N[from].L)) {
				const uint32_t len = rel ? 20 + xr() % (ur() < 0.2 ? 4000 : 200) : 20 + xr() % 120;
				for (uint32_t i = 0; i < len; i++)
					big[i] = (uint8_t)xr();
				memcpy(big, &ngiven, 4);
				given[ngiven].from = from;
				given[ngiven].to = rel ? to : -1;
				given[ngiven].len = len;
				given[ngiven].sum = sum(big, len);
				given[ngiven].handle = -1;
				ngiven++;
				given[ngiven - 1].handle = tl_link_send(&N[from].L, rel ? calls[to] : TL_CALL_ALL, rel ? TL_PT_FILE : TL_PT_AX25, big, len, rel, ms());
			}
			run(ur() * 20);
		}
		run(400);
		unsigned before = 0;
		for (int i = 0; i < n; i++) {
			before += N[i].headers;
			stuck += tl_link_queued(&N[i].L) != 0;
			if (N[i].relay)
				stuck += tl_relay_busy(&N[i].L);
			air_us[N[i].relay] += N[i].air_ms;
		}
		run(60);
		for (int i = 0; i < n; i++)
			loud += N[i].headers;
		loud -= before;
		for (int k = 1; k < ngiven; k++) {
			const int f = given[k].from, t = given[k].to;
			if (t >= 0) {
				const bool way = sig[f][t] > -118 || (sig[f][R] > -118 && sig[R][t] > -118 && f != R && t != R);
				one += way;
				told += given[k].state == TL_ST_DELIVERED;
				untold += way && given[k].state != TL_ST_DELIVERED;
				if (given[k].state == TL_ST_DELIVERED && !given[k].there[t])
					broken++;
				for (int j = 0; j < n; j++)
					broken += j != t && given[k].there[j];
			} else {
				all++;
				for (int j = 0; j < n; j++) {
					const bool way = j != f && (sig[f][j] > -118 || (sig[f][R] > -118 && sig[R][j] > -118 && f != R && j != R));
					all_could += way;
					all_there += way && given[k].there[j];
				}
			}
		}
	}
	ngiven = 0;
	printf("    %u for one, where there was a way: %u of them not delivered. %u for everybody: %u of %u got to where they could\n", one, untold, all, all_there, all_could);
	printf("    on the air: the relays %.0f s, all the others %.0f s\n", air_us[1] / 1e3, air_us[0] / 1e3);
	check(told && !broken, "what its sender was told that it got there did, whole, and nobody else had it");
	check(!twice, "nothing came twice");
	check(untold * 50 <= one, "of what there was a way for, 98 of 100 got there");
	check(all_there * 100 >= all_could * 90, "and 9 of 10 of what was for everybody");
	check(!stuck && !loud, "and when nobody has anything to say it is quiet");
	check(air_us[1] < air_us[0] * 3 / 2, "the relays (with what they had to say themselves) send little more than the others do");
}

int main(int argc, char **argv)
{
	for_everybody();
	for_one();
	what_fits();
	with_calls();
	odds_and_ends();
	levels();
	long_run(argc > 1 ? atoi(argv[1]) : 12);
	printf("relays: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
