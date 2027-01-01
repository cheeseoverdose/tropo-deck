// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The radio on a computer with something on the air: the real link (tl_link) at each end and a network port for the air
// between them. A burst takes the time it would take on the air, a radio that is sending hears nothing, one on another
// frequency or calling level hears nothing either, and a share of the blocks is lost if that is asked for (cable_sim.c)
#include "app.h"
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

typedef struct {
	uint32_t hz;
	uint8_t calling, level, nblk, blen, hdr[TL_HDR_LEN];
	uint8_t blk[TL_MAX_BLK][255];
} burst_t;
static burst_t going;		// ours on the air
static uint32_t going_until;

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
#if KD_TDP4
static bool parked;		// held off for a DM-32UV on its other socket
void radio_park(bool on) { parked = on; }
bool radio_parked(void) { return parked; }
static bool sleeping;
void radio_sleep(void)
{
	sleeping = true;
	radio_park(true);
}
bool radio_asleep(void) { return sleeping; }
bool radio_guarded(void) { return parked || !S.radio_on; }
bool radio_sstv(const sstv_job_t *job) { (void)job; return false; }
void radio_sstv_cancel(void) {}
#endif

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

static void hear(const burst_t *b)
{
	static burst_t h;
	h = *b;		// what reads it puts it right in place
	if (R.state == RADIO_TX || !app_radio_on() || h.hz != S.freq_hz || h.calling != S.calling)
		return;
	tl_rxplan_t plan;
	R.last_rssi = -70;
	R.last_rx_ms = hw_ms();
	R.rx_count++;
	if (!tl_link_rx_header(&LINK, h.hdr, NULL, -70, hw_ms(), &plan))
		return;
	for (unsigned i = 0; i < h.nblk; i++)
		if ((double)rand() / RAND_MAX >= air_loss)
			tl_link_rx_block(&LINK, h.blk[i], NULL, -70, hw_ms());
	tl_link_rx_end(&LINK, hw_ms());
}

void air_step(void)
{
	static burst_t in;
	ssize_t n;
	while ((n = recv(sock, &in, sizeof(in), 0)) > 0)
		if (n == (ssize_t)sizeof(in))
			hear(&in);
	uint32_t now = hw_ms();
	if (R.state == RADIO_TX) {
		if ((int32_t)(now - going_until) < 0)
			return;
		R.state = app_radio_on() ? RADIO_IDLE : RADIO_OFF;	// all of it has gone: now the others have heard it
		for (int i = 0; i < npeers; i++) {
			struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)peers[i]), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
			(void)!sendto(sock, &going, sizeof(going), 0, (struct sockaddr *)&a, sizeof(a));
		}
		R.tx_count++;
		tl_link_tx_done(&LINK, now);
		return;
	}
	R.state = app_radio_on() ? RADIO_IDLE : RADIO_OFF;
	if (!app_radio_on())
		return;
	tl_tx_t *tx;
	if (!tl_link_poll(&LINK, now, &tx))
		return;
	memset(&going, 0, sizeof(going));
	going.hz = S.freq_hz;
	going.calling = tx->calling;
	going.level = tx->level;
	going.nblk = tx->nblk;
	going.blen = tx->blen;
	memcpy(going.hdr, tx->hdr, TL_HDR_LEN);
	uint32_t us = tl_hdr_airtime_us(tx->calling);
	for (unsigned i = 0; i < tx->nblk; i++) {
		memcpy(going.blk[i], tx->blk[i], tx->blen);
		us += tl_airtime_us(tx->level, tx->blen, 0);
	}
	R.state = RADIO_TX;
	R.air_ms += us / 1000u;
	R.last_level = tx->nblk ? tx->level : tx->calling;
	going_until = now + us / 1000u + 1u;
}
