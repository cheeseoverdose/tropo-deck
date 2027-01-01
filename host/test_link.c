// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The link over a simulated channel: stations with a signal level between each pair, packets with their real air
// time, half duplex, collisions (6 dB capture), a success chance that falls off around each level's sensitivity and
// a few corrupted bytes for Reed-Solomon to fix. Each station runs the same PHY loop as the T-Deck's radio task.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "tl_link.h"

#define NST 4
#define MAXAIR 512	// transmissions kept 2 s: the fastest levels send some 90 a second

typedef struct {
	int from;
	uint8_t level;
	bool hdr;
	uint8_t buf[255];
	uint16_t len;
	uint64_t t0, t1;	// microseconds
} air_t;

typedef struct {
	tl_link_t L;
	char call[10];
	enum { P_IDLE, P_TX, P_RXBLK } st;
	uint64_t tx_end;
	tl_rxplan_t plan;
	unsigned got;
	uint64_t rx_since;
	// results
	unsigned delivered;
	uint32_t delivered_bytes, last_len;
	uint8_t last_data[300000];
	int last_state, last_handle;
	uint32_t last_done;
	uint32_t level_ms[TL_L_COUNT];
} st_t;

static st_t S[NST];
static int nst;
static air_t air[MAXAIR];
static int nair;
static double rssi_tab[NST][NST];
static double (*rssi_fn)(int a, int b, uint64_t t);
static uint64_t now_us;
static unsigned long long rng = 88172645463325252ull;

static uint32_t xr(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (uint32_t)rng;
}
static double ur(void) { return (xr() >> 8) / 16777216.0; }
static uint32_t rand_cb(void *ctx) { (void)ctx; return xr(); }

static double rssi_of(int a, int b) { return rssi_fn ? rssi_fn(a, b, now_us) : rssi_tab[a][b]; }

static void deliver_cb(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len,
		       uint8_t level, int rssi)
{
	st_t *s = ctx;
	(void)src; (void)dst; (void)ptype; (void)level; (void)rssi;
	s->delivered++;
	s->delivered_bytes += len;
	s->last_len = len;
	if (len <= sizeof(s->last_data))
		memcpy(s->last_data, data, len);
}

static void status_cb(void *ctx, int handle, int state, uint32_t done, uint32_t total, uint8_t level)
{
	st_t *s = ctx;
	(void)total; (void)level;
	s->last_state = state;
	s->last_handle = handle;
	s->last_done = done;
}

static void add_air(int from, uint8_t level, bool hdr, const uint8_t *buf, uint16_t len, uint64_t t0, uint64_t dur)
{
	if (nair >= MAXAIR)
		return;
	air_t *a = &air[nair++];
	a->from = from;
	a->level = level;
	a->hdr = hdr;
	memcpy(a->buf, buf, len);
	a->len = len;
	a->t0 = t0;
	a->t1 = t0 + dur;
}

static bool audible(int to, const air_t *a) { return rssi_of(a->from, to) > tl_levels[a->level].sens_dbm - 8; }

static void phy_start_tx(int i, tl_tx_t *tx)
{
	st_t *s = &S[i];
	uint64_t t = now_us;
	uint64_t d = tx->hdr_pre ? tl_airtime_us(tx->calling, TL_HDR_LEN, tx->hdr_pre) : tl_hdr_airtime_us(tx->calling);
	add_air(i, tx->calling, true, tx->hdr, TL_HDR_LEN, t, d);
	t += d;
	if (tx->nblk) {
		t += TL_GAP_US;
		for (unsigned k = 0; k < tx->nblk; k++) {
			uint64_t bd = tl_airtime_us(tx->level, tx->blen, 0);
			add_air(i, tx->level, false, tx->blk[k], tx->blen, t, bd);
			t += bd + 600;
		}
	}
	s->st = P_TX;
	s->tx_end = t;
	s->level_ms[tx->level] += (uint32_t)((t - now_us) / 1000);
}

// A packet ended: does station j get it?
static void phy_air_end(const air_t *a)
{
	for (int j = 0; j < nst; j++) {
		if (j == a->from)
			continue;
		st_t *s = &S[j];
		bool listening;
		if (a->hdr)
			listening = s->st == P_IDLE && a->level == s->L.cfg.calling;
		else
			listening = s->st == P_RXBLK && s->plan.level == a->level && s->rx_since <= a->t0;
		if (!listening)
			continue;
		double r = rssi_of(a->from, j);
		bool col = false;
		for (int k = 0; k < nair; k++) {
			const air_t *b = &air[k];
			if (b == a || b->from == a->from || b->t1 <= a->t0 || b->t0 >= a->t1)
				continue;
			if (b->from == j || rssi_of(b->from, j) > r - 6)
				col = true;	// we were sending, or a strong one on top
		}
		if (col)
			continue;
		double m = r - tl_levels[a->level].sens_dbm;
		double p = 1.0 / (1.0 + exp(-m / 1.0));
		if (ur() > p)
			continue;
		uint8_t buf[255];
		memcpy(buf, a->buf, a->len);
		// a few bad bytes near the edge, for the Reed-Solomon (it fixes up to 4 in a header, 8 in a block)
		if (m < 6 && tl_levels[a->level].mod != TL_MOD_LORA) {	// LoRa's own CRC throws out bad packets
			int nbad = (int)(ur() * (a->hdr ? 3 : 6));
			for (int q = 0; q < nbad; q++)
				buf[xr() % a->len] ^= (uint8_t)(1 + xr() % 255);
		}
		int irssi = (int)lround(r);
		uint32_t ms = (uint32_t)(now_us / 1000);
		if (a->hdr) {
			tl_rxplan_t plan;
			if (tl_link_rx_header(&s->L, buf, NULL, irssi, ms, &plan)) {
				s->st = P_RXBLK;
				s->plan = plan;
				s->got = 0;
				s->rx_since = now_us;
			}
		} else {
			tl_link_rx_block(&s->L, buf, NULL, irssi, ms);
			if (++s->got >= s->plan.nblk) {
				tl_link_rx_end(&s->L, ms);
				s->st = P_IDLE;
			}
		}
	}
}

static void step(void)
{
	uint32_t ms = (uint32_t)(now_us / 1000);
	// packets ending now
	for (int k = 0; k < nair; k++)
		if (air[k].t1 <= now_us && air[k].t1 > now_us - 1000)
			phy_air_end(&air[k]);
	// drop old ones
	int w = 0;
	for (int k = 0; k < nair; k++)
		if (air[k].t1 + 2000000 > now_us)
			air[w++] = air[k];
	nair = w;
	for (int i = 0; i < nst; i++) {
		st_t *s = &S[i];
		if (s->st == P_TX && now_us >= s->tx_end) {
			s->st = P_IDLE;
			tl_link_tx_done(&s->L, ms);
		}
		if (s->st == P_RXBLK && (int32_t)(ms - s->plan.until_ms) >= 0) {
			tl_link_rx_end(&s->L, ms);
			s->st = P_IDLE;
		}
		if (s->st == P_IDLE) {
			tl_tx_t *tx;
			if (tl_link_poll(&s->L, ms, &tx)) {
				// listen before talk: anything strong on the calling level right now?
				bool busy = false;
				for (int k = 0; k < nair; k++)
					if (air[k].t0 <= now_us && air[k].t1 > now_us && air[k].from != i && audible(i, &air[k]))
						busy = true;
				if (busy)
					tl_link_tx_deferred(&s->L, ms);
				else
					phy_start_tx(i, tx);
			}
		}
	}
	now_us += 1000;
}

static void setup(int n, uint8_t calling, const uint8_t *tops)
{
	for (int i = 0; i < NST; i++)
		tl_link_free(&S[i].L);	// what the scenario before left half done
	memset(S, 0, sizeof(S));
	nst = n;
	nair = 0;
	now_us = 1000000;
	rssi_fn = NULL;
	for (int i = 0; i < n; i++) {
		snprintf(S[i].call, sizeof(S[i].call), "ZL%dTST", i + 1);
		tl_cfg_t c = { .top = tops ? tops[i] : TL_L_FSK15K, .calling = calling, .ctx = &S[i], .deliver = deliver_cb,
			       .status = status_cb, .rand32 = rand_cb };
		strcpy(c.mycall, S[i].call);
		tl_link_init(&S[i].L, &c);
		tl_link_set_noise(&S[i].L, -126);
	}
}

static void set_all(double dbm)
{
	for (int a = 0; a < NST; a++)
		for (int b = 0; b < NST; b++)
			rssi_tab[a][b] = dbm;
}

static int fails;
static void check(bool ok, const char *what)
{
	printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		fails++;
}

static uint8_t big[200000];

// Sends len bytes reliably from 0 to 1; returns seconds taken, or -1
static double transfer(uint32_t len, double max_s)
{
	for (uint32_t i = 0; i < len; i++)
		big[i] = (uint8_t)(xr());
	uint64_t t0 = now_us;
	int h = tl_link_send(&S[0].L, S[1].call, TL_PT_FILE, big, len, true, (uint32_t)(now_us / 1000));
	if (h < 0)
		return -1;
	unsigned before = S[1].delivered;
	while (now_us - t0 < (uint64_t)(max_s * 1e6)) {
		step();
		if (S[0].last_handle == h && (S[0].last_state == TL_ST_DELIVERED || S[0].last_state == TL_ST_FAILED))
			break;
	}
	bool ok = S[1].delivered > before && S[1].last_len == len && memcmp(S[1].last_data, big, len) == 0 &&
		  S[0].last_state == TL_ST_DELIVERED;
	return ok ? (now_us - t0) / 1e6 : -1;
}

static uint32_t air_of(const st_t *s)
{
	uint32_t t = 0;
	for (int i = 0; i < TL_L_COUNT; i++)
		t += s->level_ms[i];
	return t;
}

// Sends len bytes from 0 to 1 with max_ms on the air at most, until it ends; the state it ended in. *counted: the
// link's own count of its time on the air, as last read while it was going
static int limited(uint32_t len, uint32_t max_ms, double max_s, uint32_t *counted)
{
	for (uint32_t i = 0; i < len; i++)
		big[i] = (uint8_t)(xr());
	uint64_t t0 = now_us;
	int h = tl_link_send(&S[0].L, S[1].call, TL_PT_FILE, big, len, true, (uint32_t)(now_us / 1000));
	if (h < 0 || !tl_link_set_air_max(&S[0].L, h, max_ms))
		return -1;
	*counted = 0;
	while (now_us - t0 < (uint64_t)(max_s * 1e6)) {
		uint32_t a = tl_link_air_ms(&S[0].L, h);
		if (a)
			*counted = a;
		step();
		if (S[0].last_handle == h && S[0].last_state != TL_ST_QUEUED && S[0].last_state != TL_ST_SENDING)
			return S[0].last_state;
	}
	return -1;
}

// The most bytes that fit in ms on the air to call, by the link's own reckoning
static uint32_t most_bytes(const tl_link_t *L, const char *call, uint32_t ms)
{
	uint32_t lo = 0, hi = TL_MAX_MSG;
	while (lo < hi) {
		uint32_t mid = lo + (hi - lo + 1) / 2;
		if (tl_link_least_air_ms(L, call, mid) <= ms)
			lo = mid;
		else
			hi = mid - 1;
	}
	return lo;
}

static void levels_used(const char *who, const st_t *s)
{
	printf("    %s on the air:", who);
	for (int l = 0; l < TL_L_COUNT; l++)
		if (s->level_ms[l])
			printf(" %s %.1fs", tl_levels[l].name, s->level_ms[l] / 1000.0);
	printf("\n");
}

static double fade_fn(int a, int b, uint64_t t)
{
	(void)a; (void)b;
	double s = (double)(t - 1000000) / 1e6;
	// strong for 20 s, then down to -114 dBm over 40 s, back up after 120 s
	if (s < 20) return -95;
	if (s < 60) return -95 - (s - 20) / 40.0 * 19.0;
	if (s < 120) return -114;
	return -100;
}

// A station whose top level is the shared level is an FM radio with a computer on its cable (a DM-32UV with Tropo):
// it needs longer to turn around. Our ACK of its burst goes later and behind a long preamble; its ACK of ours is
// waited for longer. Two LilyGO radios keep their quick exchange
static tl_link_t F;
static void fm_deliver(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len,
		       uint8_t level, int rssi)
{
	(void)ctx; (void)src; (void)dst; (void)ptype; (void)data; (void)len; (void)level; (void)rssi;
}
static void fm_status(void *ctx, int handle, int state, uint32_t done, uint32_t total, uint8_t level)
{
	(void)ctx; (void)handle; (void)state; (void)done; (void)total; (void)level;
}
// A DATA burst of one block from src (whose top level is top) to us, heard whole; the time its blocks ended
static uint32_t fm_hear(const char *src, uint8_t top, uint8_t burst, uint32_t now)
{
	static const uint8_t text[5] = { 'h', 'e', 'l', 'l', 'o' };
	tl_hdr_t h = { .kind = TL_K_DATA, .level = TL_L_SHARED, .top = top, .nblk = 1, .blen = TL_BLK_MIN + 4, .burst = burst };
	snprintf(h.src, sizeof(h.src), "%s", src);
	snprintf(h.dst, sizeof(h.dst), "%s", "ZL2DEK");
	uint8_t hb[TL_HDR_LEN], bb[255];
	tl_hdr_encode(&h, hb);
	tl_rxplan_t plan;
	check(tl_link_rx_header(&F, hb, NULL, -90, now, &plan), "an FM-timing test burst is listened for");
	tl_blk_t b = { .idx = 0, .burst4 = (uint8_t)(burst & 15u), .msg = burst, .ptype = TL_PT_TEXT, .offset = 0, .total = 5,
		       .data = text, .dlen = 5 };
	tl_blk_encode(&b, TL_L_SHARED, h.blen, bb);
	uint32_t end = now + (uint32_t)(tl_blocks_airtime_us(TL_L_SHARED, 1, h.blen) / 1000u);
	tl_link_rx_block(&F, bb, NULL, -90, end);
	tl_link_rx_end(&F, end);
	return end;
}
static void test_fm_timing(void)
{
	tl_cfg_t c = { .top = TL_L_FSK15K, .calling = TL_L_SHARED, .deliver = fm_deliver, .status = fm_status, .rand32 = rand_cb };
	snprintf(c.mycall, sizeof(c.mycall), "%s", "ZL2DEK");
	tl_link_free(&F);
	tl_link_init(&F, &c);
	tl_tx_t *tx = NULL;
	tl_hdr_t a;
	uint8_t hb[TL_HDR_LEN];
	uint32_t hdr_ms = (uint32_t)((tl_hdr_airtime_us(TL_L_SHARED) + 999u) / 1000u);

	printf("An FM radio's burst to us: the ACK later, behind a long preamble\n");
	uint32_t end = fm_hear("ZL1FM-7", TL_L_SHARED, 7, 1000);
	check(!tl_link_poll(&F, end + TL_ACK_DELAY_MS + 5, &tx), "not at a LilyGO's 25 ms");
	check(!tl_link_poll(&F, end + TL_FM_ACK_DELAY_MS - 1, &tx), "not before its receive path is back");
	check(tl_link_poll(&F, end + TL_FM_ACK_DELAY_MS, &tx) && tx != NULL && tx->nblk == 0, "the ACK goes at 150 ms");
	check(tx != NULL && tx->hdr_pre == TL_FM_ACK_PREAMBLE, "its header behind 240 ms of preamble");
	if (tx != NULL) {
		memcpy(hb, tx->hdr, TL_HDR_LEN);
		check(tl_hdr_decode(hb, NULL, &a) && a.kind == TL_K_ACK && a.burst == 7 && a.bitmap == 1 &&
		      a.level == TL_L_SHARED && a.top == TL_L_FSK15K && tl_call_equal(a.dst, "ZL1FM-7"),
		      "it acknowledges the block and asks for the shared level, the fastest that radio has");
	}
	tl_link_tx_done(&F, end + 600);

	printf("A LilyGO radio's burst to us: the ACK as before\n");
	end = fm_hear("ZL3DEK", TL_L_FSK15K, 9, 5000);
	check(!tl_link_poll(&F, end + TL_ACK_DELAY_MS - 1, &tx), "not before 25 ms");
	check(tl_link_poll(&F, end + TL_ACK_DELAY_MS, &tx) && tx != NULL && tx->hdr_pre == 0, "at 25 ms, the usual preamble");
	tl_link_tx_done(&F, end + 300);

	printf("Our burst to an FM radio: its ACK is waited for longer\n");
	static const uint8_t msg[40] = { 1, 2, 3 };
	uint32_t now = 20000;
	check(tl_link_send(&F, "ZL1FM-7", TL_PT_TEXT, msg, sizeof(msg), true, now) > 0, "queued");
	check(tl_link_poll(&F, now, &tx) && tx != NULL && tx->nblk >= 1 && tx->level == TL_L_SHARED && tx->hdr_pre == 0,
	      "the burst goes on the shared level, the usual preamble");
	tl_link_tx_done(&F, now + 900);
	check(F.wait.active && F.wait.ack_by == now + 900 + TL_ACK_DELAY_MS + hdr_ms + 450 + TL_FM_ACK_WAIT_MS,
	      "half a second more than for a LilyGO radio");
	// its ACK, 700 ms after the burst: in time now (it would have been late before)
	tl_hdr_t ack = { .kind = TL_K_ACK, .level = TL_L_SHARED, .top = TL_L_SHARED, .burst = F.wait.b.burst, .bitmap = 0xFFFF };
	snprintf(ack.src, sizeof(ack.src), "%s", "ZL1FM-7");
	snprintf(ack.dst, sizeof(ack.dst), "%s", "ZL2DEK");
	tl_hdr_encode(&ack, hb);
	tl_rxplan_t plan;
	check(!tl_link_poll(&F, now + 900 + 700, &tx), "still waiting 700 ms after the burst");
	(void)tl_link_rx_header(&F, hb, NULL, -90, now + 900 + 700, &plan);
	check(!F.wait.active && tl_link_queued(&F) == 0, "its ACK 700 ms after the burst delivers the message");

	printf("Our burst to a LilyGO radio heard before: the usual wait\n");
	now = 40000;
	check(tl_link_send(&F, "ZL3DEK", TL_PT_TEXT, msg, sizeof(msg), true, now) > 0, "queued");
	check(tl_link_poll(&F, now, &tx) && tx != NULL, "sent");
	tl_link_tx_done(&F, now + 200);
	check(F.wait.active && F.wait.ack_by == now + 200 + TL_ACK_DELAY_MS + hdr_ms + 450, "no extra wait");
}

int main(void)
{
	uint8_t tops4[NST] = { TL_L_FSK15K, TL_L_FSK15K, TL_L_FSK15K, TL_L_SHARED };

	test_fm_timing();

	printf("Strong link (-95 dBm), shared calling level, 30 KB\n");
	setup(2, TL_L_SHARED, NULL);
	set_all(-95);
	double t = transfer(30000, 300);
	check(t > 0, "delivered intact");
	printf("    %.1f s, %.1f kbit/s of data; level now %s\n", t, t > 0 ? 30000 * 8 / t / 1000 : 0,
	       tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
	check(tl_link_level_for(&S[0].L, S[1].call) == TL_L_FSK15K, "climbed to 15k");
	levels_used("sender", &S[0]);

	printf("Middling link (-112 dBm), 8 KB\n");
	setup(2, TL_L_SHARED, NULL);
	set_all(-112);
	t = transfer(8000, 300);
	check(t > 0, "delivered intact");
	printf("    %.1f s, level %s\n", t, tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
	check(tl_rung(tl_link_level_for(&S[0].L, S[1].call)) <= tl_rung(TL_L_FSK4K8), "kept to a robust level");
	levels_used("sender", &S[0]);

	printf("Weak link (-125 dBm) with the LoRa calling level, 2 KB\n");
	setup(2, TL_L_LORA7, NULL);
	set_all(-125);
	t = transfer(2000, 600);
	check(t > 0, "delivered intact");
	printf("    %.1f s, level %s\n", t, tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
	levels_used("sender", &S[0]);

	printf("Same weak link with the shared calling level: no header gets through\n");
	setup(2, TL_L_SHARED, NULL);
	set_all(-125);
	t = transfer(500, 120);
	check(t < 0 && S[0].last_state == TL_ST_FAILED, "fails cleanly");

	// The weak-signal calling levels: the header, the blocks and the ACK all on LoRa SF11 or SF12
	printf("Very weak link (-136 dBm): the LoRa SF7 calling level hears nothing\n");
	setup(2, TL_L_LORA7, NULL);
	set_all(-136);
	t = transfer(60, 120);
	check(t < 0 && S[0].last_state == TL_ST_FAILED, "fails cleanly");

	printf("Same link with the weak-signal calling level (LoRa SF11), 300 bytes\n");
	setup(2, TL_L_LORA11, NULL);
	set_all(-136);
	t = transfer(300, 900);
	check(t > 0, "delivered intact");
	printf("    %.1f s, level %s\n", t, tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
	check(tl_rung(tl_link_level_for(&S[0].L, S[1].call)) <= tl_rung(TL_L_LORA10), "kept to a weak-signal level");
	check(tl_rung(tl_link_level_for(&S[0].L, S[1].call)) >= tl_floor_rung(TL_L_LORA11), "never below its calling level");
	levels_used("sender", &S[0]);

	printf("Weaker still (-140 dBm): SF11 hears nothing, SF12 gets 60 bytes through\n");
	setup(2, TL_L_LORA11, NULL);
	set_all(-140);
	t = transfer(60, 240);
	check(t < 0 && S[0].last_state == TL_ST_FAILED, "SF11 fails cleanly");
	setup(2, TL_L_LORA12, NULL);
	set_all(-140);
	t = transfer(60, 900);
	check(t > 0, "SF12 delivers it intact");
	printf("    %.1f s, level %s\n", t, tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
	check(tl_link_level_for(&S[0].L, S[1].call) == TL_L_LORA12, "stays on SF12");

	printf("A strong signal on the weak-signal calling level: the blocks climb, the header stays slow\n");
	setup(2, TL_L_LORA11, NULL);
	set_all(-100);
	t = transfer(4000, 900);
	check(t > 0, "delivered intact");
	printf("    %.1f s, level %s\n", t, tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
	check(tl_rung(tl_link_level_for(&S[0].L, S[1].call)) > tl_rung(TL_L_LORA9), "climbed past LoRa SF9");

	// The rules of the levels themselves
	printf("The narrow level (LoRa SF12 in 10.4 kHz) at -143 dBm: SF12 hears nothing, the narrow one gets 40 bytes through\n");
	setup(2, TL_L_LORA12, NULL);
	set_all(-143);
	t = transfer(40, 400);
	check(t < 0 && S[0].last_state == TL_ST_FAILED, "SF12 fails cleanly");
	setup(2, TL_L_LORA12N, NULL);
	set_all(-143);
	t = transfer(40, 1200);
	check(t > 0, "the narrow level delivers it intact");
	printf("    %.1f s, level %s\n", t, tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
	check(tl_link_level_for(&S[0].L, S[1].call) == TL_L_LORA12N, "stays on the narrow level");
	levels_used("sender", &S[0]);

	check(tl_calling_ok(TL_L_SHARED) && tl_calling_ok(TL_L_LORA7) && tl_calling_ok(TL_L_LORA11) &&
	      tl_calling_ok(TL_L_LORA12) && tl_calling_ok(TL_L_LORA12N) && tl_calling_ok(TL_L_FSK100K),
	      "the six calling levels");
	check(tl_weak(TL_L_LORA10) && tl_weak(TL_L_LORA11) && tl_weak(TL_L_LORA12) && tl_weak(TL_L_LORA12N) &&
	      !tl_weak(TL_L_SHARED) && !tl_weak(TL_L_LORA9) && !tl_weak(TL_L_LORA7) && !tl_weak(TL_L_FSK15K),
	      "which levels are weak-signal ones");
	check(tl_floor_rung(TL_L_LORA12N) == 0 && tl_ladder[0] == TL_L_LORA12N, "the narrow level is the ladder's bottom");
	check(!tl_calling_ok(TL_L_LORA9) && !tl_calling_ok(TL_L_LORA10) && !tl_calling_ok(TL_L_FSK15K) &&
	      !tl_calling_ok(TL_L_FSK300K) && !tl_calling_ok(TL_L_COUNT), "and no other");
	check(tl_floor_rung(TL_L_SHARED) == tl_rung(TL_L_LORA9) && tl_floor_rung(TL_L_LORA7) == tl_rung(TL_L_LORA9),
	      "blocks stop at LoRa SF9 on the usual calling levels");
	check(tl_floor_rung(TL_L_LORA11) == tl_rung(TL_L_LORA11) && tl_floor_rung(TL_L_LORA12) == tl_rung(TL_L_LORA12),
	      "and at the calling level on a weak-signal one");
	check(tl_next_level(TL_L_LORA9, TL_L_FSK15K, -140, 0, 4, 0) == TL_L_LORA9, "the usual ladder's bottom is LoRa SF9");
	check(tl_next_level_from(tl_floor_rung(TL_L_LORA12), TL_L_LORA9, TL_L_FSK15K, -140, 0, 4, 0) == TL_L_LORA10,
	      "a rung down from SF9 on a weak-signal calling level");
	check(tl_next_level_from(tl_floor_rung(TL_L_LORA11), TL_L_LORA11, TL_L_FSK15K, -141, 0, 1, 0) == TL_L_LORA11,
	      "and no lower than the calling level");
	check(tl_blk_par(TL_L_LORA10) == TL_BLK_PAR_LORA && tl_blk_par(TL_L_LORA12) == TL_BLK_PAR_LORA &&
	      tl_blk_par(TL_L_LORA12N) == TL_BLK_PAR_LORA &&
	      tl_blk_par(TL_L_SHARED) == TL_BLK_PAR && tl_blk_par(TL_L_FSK15K) == TL_BLK_PAR, "a LoRa block's parity");
	{
		// one block at its longest stays far inside two minutes on the air, header included
		for (int lv = TL_L_LORA10; lv <= TL_L_LORA12N; lv++) {
			uint32_t ms = (tl_hdr_airtime_us((uint8_t)lv) + tl_blocks_airtime_us((uint8_t)lv, 1, tl_levels[lv].max_blen)) / 1000u;
			printf("    %s: header %.1f s, a full block %.1f s\n", tl_levels[lv].name,
			       tl_hdr_airtime_us((uint8_t)lv) / 1e6, tl_blocks_airtime_us((uint8_t)lv, 1, tl_levels[lv].max_blen) / 1e6);
			check(ms < (lv == TL_L_LORA12N ? 60000u : 30000u), "a burst at a weak-signal level is under 30 s (60 s narrow)");
		}
		// a header of top level 9 from a newer radio is read as one of the fast tops
		tl_hdr_t h, back;
		uint8_t raw[TL_HDR_LEN];
		memset(&h, 0, sizeof(h));
		h.kind = TL_K_UI;
		snprintf(h.src, sizeof(h.src), "ZL1AAA-7");
		snprintf(h.dst, sizeof(h.dst), "QST");
		h.level = TL_L_LORA12;
		h.top = TL_L_FSK15K;
		h.nblk = 1;
		h.blen = 40;
		tl_hdr_encode(&h, raw);
		check(tl_hdr_decode(raw, NULL, &back) && back.level == TL_L_LORA12 && back.top == TL_L_FSK15K && back.blen == 40,
		      "a header naming a weak-signal level");
	}

	// The wide levels: only between stations whose top level is one of them
	{
		uint8_t wide[NST] = { TL_L_FSK100K, TL_L_FSK100K, TL_L_FSK100K, TL_L_FSK100K };
		uint8_t mixed[NST] = { TL_L_FSK100K, TL_L_FSK15K, TL_L_FSK100K, TL_L_FSK100K };
		uint8_t mid[NST] = { TL_L_FSK38K, TL_L_FSK100K, TL_L_FSK38K, TL_L_FSK38K };
		printf("Very strong link (-75 dBm), both tops 100 kbit/s, 190 KB\n");
		setup(2, TL_L_SHARED, wide);
		set_all(-75);
		t = transfer(190000, 600);
		check(t > 0, "delivered intact");
		printf("    %.1f s, %.1f kbit/s of data; level now %s\n", t, t > 0 ? 190000 * 8 / t / 1000 : 0,
		       tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
		check(tl_link_level_for(&S[0].L, S[1].call) == TL_L_FSK100K, "climbed to 100k");
		levels_used("sender", &S[0]);
		printf("The same link, the receiver's top 15 kbit/s: nothing wide is sent\n");
		setup(2, TL_L_SHARED, mixed);
		set_all(-75);
		t = transfer(30000, 300);
		check(t > 0, "delivered intact");
		check(tl_link_level_for(&S[0].L, S[1].call) == TL_L_FSK15K, "stays at 15k");
		check(S[0].L.cfg.top == TL_L_FSK100K && S[1].L.cfg.top == TL_L_FSK15K, "each top as it was set");
		printf("Tops 38.4 and 100 kbit/s: the lower one decides\n");
		setup(2, TL_L_SHARED, mid);
		set_all(-75);
		t = transfer(100000, 600);
		check(t > 0, "delivered intact");
		printf("    %.1f s, %.1f kbit/s of data; level now %s\n", t, t > 0 ? 100000 * 8 / t / 1000 : 0,
		       tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
		check(tl_link_level_for(&S[0].L, S[1].call) == TL_L_FSK38K, "38k, not 100k");
		printf("A signal too weak for the wide levels (-104 dBm), both tops 100 kbit/s\n");
		setup(2, TL_L_SHARED, wide);
		set_all(-104);
		t = transfer(20000, 600);
		check(t > 0, "delivered intact");
		check(!tl_wide(tl_link_level_for(&S[0].L, S[1].call)), "kept to the 25 kHz levels");
		check(tl_wide(TL_L_FSK38K) && tl_wide(TL_L_FSK100K) && tl_wide(TL_L_FSK300K) && !tl_wide(TL_L_FSK15K) &&
		      !tl_wide(TL_L_SHARED), "which levels are wide");
		// The chip's fastest, 300 kbit/s: with the shared calling level the header and the ACK are most of a burst's
		// time; with the fast calling level (100 kbit/s) they are a few milliseconds
		uint8_t full[NST] = { TL_L_FSK300K, TL_L_FSK300K, TL_L_FSK300K, TL_L_FSK300K };
		printf("Very strong link (-70 dBm), both tops 300 kbit/s, shared calling level, 190 KB\n");
		setup(2, TL_L_SHARED, full);
		set_all(-70);
		t = transfer(190000, 600);
		check(t > 0, "delivered intact");
		printf("    %.1f s, %.1f kbit/s of data; level now %s\n", t, t > 0 ? 190000 * 8 / t / 1000 : 0,
		       tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
		check(tl_link_level_for(&S[0].L, S[1].call) == TL_L_FSK300K, "climbed to 300k");
		levels_used("sender", &S[0]);
		printf("The same, on the fast calling level (100 kbit/s headers), 190 KB\n");
		setup(2, TL_L_FSK100K, full);
		set_all(-70);
		t = transfer(190000, 600);
		check(t > 0, "delivered intact");
		printf("    %.1f s, %.1f kbit/s of data; level now %s\n", t, t > 0 ? 190000 * 8 / t / 1000 : 0,
		       tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
		check(tl_link_level_for(&S[0].L, S[1].call) == TL_L_FSK300K, "climbed to 300k");
		check(t > 0 && 190000 * 8 / t > 100000, "over 100 kbit/s of data");
		levels_used("sender", &S[0]);
		printf("The fast calling level with the tops left at 15 kbit/s: the blocks go at 100 kbit/s, no slower\n");
		setup(2, TL_L_FSK100K, NULL);
		set_all(-70);
		t = transfer(50000, 300);
		check(t > 0, "delivered intact");
		check(S[0].L.cfg.top == TL_L_FSK100K && tl_link_level_for(&S[0].L, S[1].call) == TL_L_FSK100K,
		      "the calling level is the top");
		check(tl_floor_rung(TL_L_FSK100K) == tl_rung(TL_L_FSK100K), "and the floor");
		printf("The fast calling level at -108 dBm: too weak for it, nothing gets through\n");
		setup(2, TL_L_FSK100K, full);
		set_all(-108);
		t = transfer(500, 60);
		check(t < 0 && S[0].last_state == TL_ST_FAILED, "fails cleanly");
		check(tl_top_ok(TL_L_SHARED) && tl_top_ok(TL_L_LORA9) && tl_top_ok(TL_L_FSK15K) && tl_top_ok(TL_L_FSK100K) &&
		      tl_top_ok(TL_L_FSK300K) && !tl_top_ok(TL_L_LORA10) && !tl_top_ok(TL_L_LORA12N) && !tl_top_ok(TL_L_COUNT),
		      "what a top level may be");
		check(tl_ladder[TL_LADDER_FAST] == TL_L_LORA9 && tl_ladder[TL_LADDER_LEN - 1] == TL_L_FSK300K &&
		      tl_rung(TL_L_SHARED) == tl_rung(TL_L_FSK4K8), "the ladder's fast part starts at LoRa SF9");
		check(tl_hdr_airtime_us(TL_L_FSK100K) < 6000u && tl_hdr_airtime_us(TL_L_SHARED) > 200000u,
		      "a header on the fast calling level is a few milliseconds");
	}

	printf("Fading link during a 120 KB transfer (-95 down to -114 dBm and back)\n");
	setup(2, TL_L_SHARED, NULL);
	rssi_fn = fade_fn;
	t = transfer(120000, 900);
	check(t > 0, "delivered intact");
	printf("    %.1f s; level at the end %s\n", t, tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
	levels_used("sender", &S[0]);

	printf("DM-32UV-like station (top level: shared) among T-Decks\n");
	setup(4, TL_L_SHARED, tops4);
	set_all(-100);
	{
		const char aprs[] = ":ZL4TST   :hello from the T-Deck{01";
		tl_link_send(&S[0].L, TL_CALL_ALL, TL_PT_AX25, (const uint8_t *)aprs, sizeof(aprs) - 1, false, 1000);
		for (int k = 0; k < 3000; k++)
			step();
		check(S[3].delivered == 1 && S[1].delivered == 1 && S[2].delivered == 1, "everyone hears a UI frame");
		const char reply[] = ":ZL1TST   :ack01";
		tl_link_send(&S[3].L, TL_CALL_ALL, TL_PT_AX25, (const uint8_t *)reply, sizeof(reply) - 1, false,
			     (uint32_t)(now_us / 1000));
		for (int k = 0; k < 3000; k++)
			step();
		check(S[0].delivered == 1, "the T-Deck hears the DM-32UV's frame");
		check(tl_link_level_for(&S[0].L, S[3].call) == TL_L_SHARED, "a DM-32UV is only ever sent the shared level");
		check(tl_link_level_for(&S[3].L, S[0].call) == TL_L_SHARED, "and it sends only the shared level");
		check(S[3].level_ms[TL_L_SHARED] > 0 && S[3].level_ms[TL_L_FSK15K] == 0, "the DM-32UV never left it");
	}

	printf("Three stations: 1 sends 40 KB to 2 while 3 sends 2 KB to 2\n");
	setup(3, TL_L_SHARED, NULL);
	set_all(-98);
	{
		for (uint32_t i = 0; i < 2000; i++)
			big[150000 + i] = (uint8_t)i;
		tl_link_send(&S[2].L, S[1].call, TL_PT_TEXT, big + 150000, 2000, true, (uint32_t)(now_us / 1000));
		t = transfer(40000, 600);
		for (int k = 0; k < 60000 && S[1].delivered < 2; k++)
			step();
		check(t > 0, "the big one delivered");
		check(S[1].delivered == 2, "the small one delivered too");
		printf("    big one %.1f s; collisions seen: bad headers %u, bad blocks %u\n", t, S[1].L.stat_bad_hdr,
		       S[1].L.stat_bad_blk);
	}

	printf("A message's time on the air (2 min 30 s at most)\n");
	{
		uint8_t fm2[NST] = { TL_L_FSK15K, TL_L_SHARED, TL_L_FSK15K, TL_L_FSK15K };
		uint32_t counted = 0;
		// a station never heard: only what could never fit is refused before anything is sent
		setup(2, TL_L_SHARED, fm2);
		set_all(-95);
		uint32_t unknown = most_bytes(&S[0].L, S[1].call, 150000);
		check(unknown > 100000, "a station not heard yet is reckoned at the fastest level both may have");
		uint32_t tx0 = S[0].L.stat_tx;
		int st = limited(30000, 150000, 400, &counted);
		uint32_t spent = air_of(&S[0]);
		check(st == TL_ST_NO_AIR, "30 KB to an FM radio not heard before: ended, out of time on the air");
		check(S[0].L.stat_tx - tx0 == 1 && spent < 5000, "... after one short burst");
		check(S[1].delivered == 0 && tl_link_queued(&S[0].L) == 0, "nothing delivered, nothing left queued");
		printf("    one burst, %.1f s on the air, then stopped\n", spent / 1000.0);
		// now it is known to be an FM radio: the same file is refused with nothing sent
		uint32_t fm_most = most_bytes(&S[0].L, S[1].call, 150000);
		printf("    to an FM radio (the shared level): %u bytes fit in 2 min 30 s\n", fm_most);
		check(fm_most > 9000 && fm_most < 17000, "some 14 KB fit at the shared level");
		check(tl_link_least_air_ms(&S[0].L, S[1].call, fm_most) <= 150000 &&
		      tl_link_least_air_ms(&S[0].L, S[1].call, fm_most + 1) > 150000, "the reckoning turns over at that size");
		tx0 = S[0].L.stat_tx;
		st = limited(30000, 150000, 60, &counted);
		check(st == TL_ST_NO_AIR && S[0].L.stat_tx == tx0, "30 KB to a known FM radio: ended before a burst");
		// what fits goes, and the link's count of its air is the channel's
		uint32_t a0 = air_of(&S[0]);
		st = limited(fm_most, 150000, 900, &counted);
		uint32_t used = air_of(&S[0]) - a0;
		check(st == TL_ST_DELIVERED && S[1].last_len == fm_most && memcmp(S[1].last_data, big, fm_most) == 0,
		      "the most that fits is delivered intact");
		printf("    %u bytes: %.1f s on the air (the link counted %.1f s before its last burst)\n", fm_most,
		       used / 1000.0, counted / 1000.0);
		check(used <= 150500, "in 2 min 30 s on the air");
		check(counted <= used && counted + 10000 > used, "the link's count is the time the channel was held");

		// two fast radios: a big file fits, and one that can't is stopped once the level is known
		setup(2, TL_L_SHARED, NULL);
		set_all(-95);
		a0 = air_of(&S[0]);
		st = limited(150000, 150000, 900, &counted);
		used = air_of(&S[0]) - a0;
		check(st == TL_ST_DELIVERED && S[1].last_len == 150000, "150 KB between two fast radios: delivered");
		printf("    150 KB: %.1f s on the air\n", used / 1000.0);
		check(used <= 150500, "in 2 min 30 s on the air");
		uint32_t fast_most = most_bytes(&S[0].L, S[1].call, 150000);
		printf("    at the level it reached (%s): %u bytes fit\n",
		       tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name, fast_most);
		check(fast_most > 150000, "more than that would fit");
		setup(2, TL_L_SHARED, NULL);
		set_all(-112);	// the calling level gets through; of the data levels, LoRa at 2.6 kbit/s and slower
		a0 = air_of(&S[0]);
		st = limited(60000, 150000, 900, &counted);
		used = air_of(&S[0]) - a0;
		printf("    60 KB on a weak link: ended %s after %.1f s on the air, at %s\n",
		       st == TL_ST_NO_AIR ? "out of time" : st == TL_ST_DELIVERED ? "delivered" : "failed", used / 1000.0,
		       tl_levels[tl_link_level_for(&S[0].L, S[1].call)].name);
		check(st == TL_ST_NO_AIR && used < 15000, "60 KB on a weak link: stopped early, once its level was known");
		check(S[1].delivered == 0, "nothing delivered");
		// a limit that a message meets part way: it never runs over
		setup(2, TL_L_SHARED, fm2);
		set_all(-95);
		limited(400, 150000, 60, &counted);	// the FM radio is known now
		a0 = air_of(&S[0]);
		rssi_tab[0][1] = -140;	// and then out of range: every burst is sent again
		st = limited(3000, 20000, 900, &counted);
		used = air_of(&S[0]) - a0;
		check(st == TL_ST_NO_AIR || st == TL_ST_FAILED, "a message that isn't getting through ends");
		check(used <= 20000, "... within its time on the air");
	}

	printf("Cancelling a message while it is going\n");
	setup(2, TL_L_SHARED, NULL);
	set_all(-95);
	{
		for (uint32_t i = 0; i < 180000; i++)
			big[i] = (uint8_t)xr();
		int h = tl_link_send(&S[0].L, S[1].call, TL_PT_FILE, big, 180000, true, (uint32_t)(now_us / 1000));
		while (!(S[0].last_handle == h && S[0].last_state == TL_ST_SENDING && S[0].last_done > 20000))
			step();
		while (S[0].st != P_TX)
			step();		// a burst of it is on the air
		uint64_t t0 = now_us;
		check(tl_link_cancel(&S[0].L, h), "cancelled with a burst on the air");
		check(tl_link_queued(&S[0].L) == 1, "... which finishes");
		while (S[0].last_state != TL_ST_FAILED && now_us - t0 < 30000000u)
			step();
		check(S[0].last_state == TL_ST_FAILED && S[0].last_handle == h, "then the message ends");
		check(now_us - t0 < 12000000u, "within that burst and its answer");
		check(tl_link_queued(&S[0].L) == 0 && S[1].delivered == 0, "nothing more is sent, nothing delivered");
		uint32_t a0 = air_of(&S[0]);
		for (int k = 0; k < 20000; k++)
			step();
		check(air_of(&S[0]) == a0, "the channel stays quiet");
		check(!tl_link_cancel(&S[0].L, h), "it can't be cancelled twice");
		h = tl_link_send(&S[0].L, S[1].call, TL_PT_TEXT, big, 500, true, (uint32_t)(now_us / 1000));
		check(tl_link_cancel(&S[0].L, h) && S[0].last_state == TL_ST_FAILED && tl_link_queued(&S[0].L) == 0,
		      "one still waiting ends at once");
		double t = transfer(2000, 60);
		check(t > 0, "the next message goes as usual");
	}

	printf("%s\n", fails ? "SOME CHECKS FAILED" : "all link checks passed");
	return fails ? 1 : 0;
}
