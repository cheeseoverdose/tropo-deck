// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The radio on a computer with something on the air: the real link (tl_link) at each end and a network port for the air
// between them. A burst takes the time it would take on the air, and each piece of it is heard once that is over; a radio that is sending
// hears nothing, nor does one on another frequency or calling level, nor anybody when two that both are heard send at once. A share of the
// blocks is lost if that is asked for (cable_sim.c). Who hears whom is in the ports that each is given: two that aren't given each other's
// only meet through a relay that is given both
#include "app.h"
#if KD_RELAY
#include "relay.h"
#endif
#include "radio_air.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

radio_state_t R;
tl_link_t LINK;
static int sock = -1;
static int peers[8], npeers;
double air_loss;
bool air_trace;

typedef struct {
	uint32_t hz;
	uint8_t calling, level, nblk, blen, hdr[TL_HDR_LEN];
	uint8_t blk[TL_MAX_BLK][255];
} burst_t;
static uint32_t going_until;	// ours on the air

// Those of the others that are on the air now, or were a moment ago: each tells of its burst as it begins. This radio hears one at a time, a
// piece of it once that is over, and not when it sent something itself meanwhile, or when two of them were on top of each other
typedef struct {
	burst_t b;
	uint32_t t0, end;
	uint8_t next;		// the piece that comes next: 0 its header, then its blocks
	bool used, heard;	// its header was: its blocks are listened for
} on_air_t;
#define ONS 6
static on_air_t on[ONS];
static uint32_t sent_from, sent_to;	// the last that this one sent

static void deliver_cb(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len,
		       uint8_t level, int rssi)
{
	(void)ctx;
	aprs_on_deliver(src, dst, ptype, data, len, level, rssi);
}
static void status_cb(void *ctx, int handle, int state, uint32_t done, uint32_t total, uint8_t level)
{
	(void)ctx;
	aprs_on_status(handle, state, done, total, level);
}
static uint32_t rand_cb(void *ctx) { (void)ctx; return hw_rand(); }

void radio_start(void)
{
	memset(&R, 0, sizeof(R));
	tl_cfg_t c = { .top = S.top, .calling = S.calling, .deliver = deliver_cb, .status = status_cb, .rand32 = rand_cb };
	app_mycall(c.mycall);
	tl_link_init(&LINK, &c);
#if KD_RELAY
	relay_link();
#endif
	R.present = true;
	R.state = RADIO_IDLE;
	R.noise = -121;
	R.last_level = S.calling;
}
void radio_reconfigure(void)
{
	char call[TL_CALL_LEN];
	app_mycall(call);
	tl_link_set_call(&LINK, call[0] ? call : "NOCALL");
	tl_link_set_levels(&LINK, S.calling, S.top);
}
int radio_send(const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len, bool reliable)
{
	return tl_link_send(&LINK, dst, ptype, data, len, reliable, hw_ms());
}
bool radio_wspr(const wspr_job_t *job) { (void)job; return false; }
void radio_wspr_cancel(void) {}

int air_open(int port, const int *to, int n)
{
	sock = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	if (sock < 0 || bind(sock, (struct sockaddr *)&a, sizeof(a)) != 0)
		return -1;
	npeers = n;
	memcpy(peers, to, sizeof(int) * (size_t)n);
	return sock;
}

static uint32_t hdr_ms(const burst_t *b) { return tl_hdr_airtime_us(b->calling) / 1000u; }
static uint32_t piece_end(const on_air_t *o, unsigned k)	// when its header is over (k 0), or its k-th block
{
	return o->t0 + hdr_ms(&o->b) + (k ? tl_blocks_airtime_us(o->b.level, k, o->b.blen) / 1000u : 0u);
}

static bool overlaps(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return (int32_t)(b - c) > 0 && (int32_t)(d - a) > 0; }

static bool clear(const on_air_t *o, uint32_t from, uint32_t to)
{
	if (sent_to && overlaps(from, to, sent_from, sent_to))
		return false;
	for (int i = 0; i < ONS; i++)
		if (on[i].used && &on[i] != o && on[i].b.hz == o->b.hz && overlaps(from, to, on[i].t0, on[i].end))
			return false;
	return true;
}

static void listen_to(on_air_t *o, uint32_t now)
{
	while (o->next <= o->b.nblk && (int32_t)(now - piece_end(o, o->next)) >= 0) {
		const unsigned k = o->next++;
		const uint32_t at = piece_end(o, k), from = k ? piece_end(o, k - 1u) : o->t0;
		const bool ok = S.radio_on && clear(o, from, at);
		if (k == 0) {
			tl_rxplan_t plan;
			if (!ok || LINK.rx.active || o->b.hz != S.freq_hz || o->b.calling != S.calling)
				continue;
			R.last_rssi = -70;
			R.last_rx_ms = at;
			R.rx_count++;
			o->heard = tl_link_rx_header(&LINK, o->b.hdr, NULL, -70, at, &plan);	// (what reads it puts it right in place)
		} else if (o->heard && ok && (double)rand() / RAND_MAX >= air_loss) {
			tl_link_rx_block(&LINK, o->b.blk[k - 1u], NULL, -70, at);
		}
	}
	if (o->next > o->b.nblk) {
		if (o->heard)
			tl_link_rx_end(&LINK, o->end);
		o->heard = false;
		if (now - o->end > 15000u)	// (until then it may have been on top of another)
			o->used = false;
	}
}

void air_step(void)
{
	static burst_t in;
	ssize_t n;
	const uint32_t now = hw_ms();
	while ((n = recv(sock, &in, sizeof(in), 0)) > 0) {
		if (n != (ssize_t)sizeof(in))
			continue;
		int k = 0;
		for (int i = 1; i < ONS; i++)	// a free place, or the one that was over first
			if (on[k].used && (!on[i].used || (int32_t)(on[k].end - on[i].end) > 0))
				k = i;
		on[k] = (on_air_t){ .b = in, .t0 = now, .used = true };
		on[k].end = piece_end(&on[k], in.nblk);
	}
	if (R.state == RADIO_TX && (int32_t)(now - going_until) >= 0) {
		R.state = S.radio_on ? RADIO_IDLE : RADIO_OFF;
		R.tx_count++;
		tl_link_tx_done(&LINK, going_until);
	}
	bool busy = false;
	for (int i = 0; i < ONS; i++)
		if (on[i].used) {
			listen_to(&on[i], now);
			busy |= on[i].used && (int32_t)(now - on[i].end) < 0 && on[i].b.hz == S.freq_hz;
		}
	if (R.state == RADIO_TX)
		return;
	R.state = S.radio_on ? RADIO_IDLE : RADIO_OFF;
	if (!S.radio_on)
		return;
	tl_tx_t *tx;
	if (busy)
		tl_link_arriving(&LINK, now);
	if (!tl_link_poll(&LINK, now, &tx))
		return;
	if (busy) {				// (it listens first)
		tl_link_tx_deferred(&LINK, now);
		return;
	}
	static burst_t going;
	memset(&going, 0, sizeof(going));
	going.hz = S.freq_hz;
	going.calling = tx->calling;
	going.level = tx->level;
	going.nblk = tx->nblk;
	going.blen = tx->blen;
	memcpy(going.hdr, tx->hdr, TL_HDR_LEN);
	for (unsigned i = 0; i < tx->nblk; i++)
		memcpy(going.blk[i], tx->blk[i], tx->blen);
	const on_air_t o = { .b = going, .t0 = now };
	going_until = piece_end(&o, going.nblk) + 1u;
	sent_from = now;
	sent_to = going_until;
	if (air_trace) {
		tl_hdr_t h;
		uint8_t b[TL_HDR_LEN];
		memcpy(b, tx->hdr, TL_HDR_LEN);
		if (tl_hdr_decode(b, NULL, &h))
			printf("%9.3f %s %s > %s burst %u, %s, %u of %u blocks, bitmap %x, flags %x, %u ms\n", now / 1000.0,
			       h.kind == TL_K_ACK ? "ACK" : h.kind == TL_K_UI ? "UI" : "DATA", h.src, h.dst, h.burst, tl_levels[h.level].name, tx->nblk, h.nblk,
			       h.bitmap, h.flags, going_until - now);
	}
	R.state = RADIO_TX;
	R.air_ms += going_until - now;
	R.last_level = tx->nblk ? tx->level : tx->calling;
	for (int i = 0; i < npeers; i++) {
		const struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)peers[i]), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
		(void)!sendto(sock, &going, sizeof(going), 0, (const struct sockaddr *)&a, sizeof(a));
	}
}
