// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The made-up DM-32UV's data modes (fake_data.h)
#include "fake_data.h"
#include "fake_dm32.h"
#include "dm32_link.h"
#include <stdio.h>
#include <string.h>

fake_data_t FD;

// ---- DMR data -----------------------------------------------------------------------------------------------------
#define DG_MOST 568
static uint8_t dg_stage[DG_MOST];
static struct { uint32_t dst; uint16_t tag; int n, tries; bool confirmed; uint8_t b[DG_MOST]; } dq[2];
static int ndq;
static uint32_t dq_at;			// the try that is on the air now ends then
static struct { uint16_t tag; uint8_t how, detail; } ends[8];
static int nends;
static struct { uint32_t src; int n; uint8_t b[DG_MOST]; } dheard[2];
static int ndheard;
static uint32_t budget_ms;

static uint32_t try_ms(int n) { return (uint32_t)(4 + (9 + n + 4 + 9) / 10) * 60u; }
static void dg_end(uint16_t tag, int how, int detail)
{
	if (FD.dg_silent)
		return;
	if (nends == 8)
		memmove(&ends[0], &ends[1], sizeof(ends[0]) * (size_t)(--nends));
	ends[nends].tag = tag;
	ends[nends].how = (uint8_t)how;
	ends[nends++].detail = (uint8_t)detail;
}
static void dg_off(void)
{
	FD.dg_on = false;		// (what was queued is canceled, and nobody asks for its end any more)
	ndq = nends = ndheard = 0;
}
static void dg_time(void)
{
	if (FD.dg_on && FK.ms - FD.dg_ask_ms > 30000u)
		dg_off();
	const uint32_t past = FK.ms - budget_ms;
	budget_ms = FK.ms - past % 4u;
	FD.dg_budget += (int32_t)(past / 4u);
	FD.dg_budget = FD.dg_budget > 150000 ? 150000 : FD.dg_budget;
	while (ndq && (int32_t)(FK.ms - dq_at) >= 0) {
		const uint32_t ms = try_ms(dq[0].n);
		FD.dg_air_ms += ms;
		FD.dg_budget -= (int32_t)ms;
		dq[0].tries++;
		const bool away = dq[0].confirmed && (FD.dg_away || dq[0].tries < FD.dg_need);
		if (away && FD.dg_away > 0)
			FD.dg_away--;
		if (away && dq[0].tries < 4) {
			dq_at += try_ms(dq[0].n) + 360u;
			continue;
		}
		if (away)
			FD.dg_failed++;
		else
			FD.dg_delivered++;
		dg_end(dq[0].tag, away ? 1 : 0, 0);
		if (!away && FD.dg_air)
			FD.dg_air(dq[0].dst, dq[0].b, dq[0].n, dq[0].confirmed);
		if (!ndq)			// (whoever is there may have had the radio turned off)
			return;
		dq[0] = dq[1];
		ndq--;
		dq_at = FK.ms + (ndq ? try_ms(dq[0].n) + 300u : 0);
	}
}

void fake_dg_hear(uint32_t src, const uint8_t *b, int n)
{
	dg_time();
	if (!FD.dg_on || FD.dg_deny == 1)
		return;
	if (ndheard == 2) {
		FD.dg_lost++;
		return;
	}
	dheard[ndheard].src = src;
	dheard[ndheard].n = n;
	memcpy(dheard[ndheard++].b, b, (size_t)n);
	FD.dg_heard++;
	FD.dg_air_ms += 180;			// (its acknowledgment)
}

static int dg_send(const uint8_t *q, int len, uint8_t *why)
{
	if (!FD.dg_on)
		return 1;
	const uint32_t dst = dl_u32(q + 1);
	const int n = len >= 14 ? dl_u16(q + 12) : 0, c = (int)strcspn(FK.call, "-");
	if (n < 1 || n > DG_MOST || !dst || dst == FD.own_id || q[9] & ~3)
		return 2;
	if (!FK.call[0])
		return 4;
	if (n <= c || memcmp(dg_stage, FK.call, (size_t)c) || dg_stage[c] != ' ')
		return 3;
	if (FD.dg_deny || FD.dg_no) {
		*why = FD.dg_deny ? FD.dg_deny : FD.dg_no;
		FD.dg_no = 0;
		return 5;
	}
	if (ndq == 2 || FD.dg_full > 0) {
		FD.dg_full -= FD.dg_full > 0;
		return 6;
	}
	if (FD.dg_budget < (int32_t)try_ms(n))
		return 7;
	if (!ndq)
		dq_at = FK.ms + try_ms(n) + 200u;
	dq[ndq].dst = dst;
	dq[ndq].tag = dl_u16(q + 10);
	dq[ndq].n = n;
	dq[ndq].tries = 0;
	dq[ndq].confirmed = !(q[9] & 1);
	memcpy(dq[ndq++].b, dg_stage, (size_t)n);
	FD.dg_taken++;
	return 0;
}

int fake_dgram(const uint8_t *q, int len, uint8_t *p)
{
	dg_time();
	if (!FD.has_dg || len < 1) {
		p[0] = (uint8_t)(FD.has_dg ? DL_BAD_ARG : DL_UNAVAILABLE);
		return 1;
	}
	p[0] = DL_OK;
	switch (q[0]) {
	case 0: {
		if (len != 2 || q[1] > 2)
			break;
		if (q[1] == 0) {
			dg_off();
		} else if (q[1] == 1) {
			FD.dg_begins += !FD.dg_on;
			FD.dg_on = true;
			FD.dg_ask_ms = FK.ms;
		}
		uint8_t *r = p + 1;
		const size_t c = strcspn(FK.call, "-");
		memset(r, 0, 54);
		r[0] = 1;
		r[1] = (uint8_t)((FD.dg_on ? 1 : 0) | (FD.dg_deny ? 0 : 2) | (FD.dg_budget > 0 ? 4 : 0));
		r[2] = FD.dg_deny;
		dl_p32(r + 4, FD.own_id);
		dl_p32(r + 8, FK.rx_hz);
		dl_p32(r + 12, FK.tx_hz);
		dl_p16(r + 16, (uint16_t)(ndheard * 100));
		r[18] = (uint8_t)ndq;
		r[19] = (uint8_t)nends;
		dl_p16(r + 20, DG_MOST);
		dl_p32(r + 22, FD.dg_heard);
		dl_p32(r + 26, FD.dg_lost);
		dl_p32(r + 30, FD.dg_taken);
		dl_p32(r + 34, FD.dg_delivered);
		dl_p32(r + 38, FD.dg_failed);
		dl_p32(r + 42, FD.dg_air_ms);
		dl_p32(r + 46, (uint32_t)FD.dg_budget);
		r[50] = 4;
		r[51] = 4;
		r[52] = 10;
		r[53] = (uint8_t)c;
		memcpy(r + 54, FK.call, c);
		return 55 + (int)c;
	}
	case 1: {
		uint8_t *r = p + 1;
		int at = 2, k = 0;
		if (!FD.dg_on) {
			r[0] = r[1] = 0;
			return 3;
		}
		r[0] = (uint8_t)nends;
		for (int i = 0; i < nends; i++, at += 4) {
			dl_p16(r + at, ends[i].tag);
			r[at + 2] = ends[i].how;
			r[at + 3] = ends[i].detail;
		}
		nends = 0;
		for (; k < ndheard && at + 11 + dheard[k].n < 1020; k++) {
			dl_p32(r + at, dheard[k].src);
			dl_p16(r + at + 4, 40380);
			dl_p16(r + at + 6, 40380);
			r[at + 8] = 1;
			dl_p16(r + at + 9, (uint16_t)dheard[k].n);
			memcpy(r + at + 11, dheard[k].b, (size_t)dheard[k].n);
			at += 11 + dheard[k].n;
		}
		r[1] = (uint8_t)k;
		if (k == 1)
			dheard[0] = dheard[1];
		ndheard -= k;
		return 1 + at;
	}
	case 2:
		if (len < 4 || dl_u16(q + 1) + len - 3 > DG_MOST)
			break;
		memcpy(dg_stage + dl_u16(q + 1), q + 3, (size_t)(len - 3));
		return 1;
	case 3:
		if (len != 14)
			break;
		p[2] = 0;
		p[1] = (uint8_t)dg_send(q, len, &p[2]);
		return 3;
	default: break;
	}
	p[0] = DL_BAD_ARG;
	return 1;
}

// ---- The 70 cm link -----------------------------------------------------------------------------------------------
#define SLOT 112
static uint8_t lk_stage[4 * SLOT];
static struct { bool on; int kind, no, flags, nblk, blen; char dst[12]; uint32_t at; } lb;
static uint8_t lk_last, lk_serial;
static uint8_t recs[2048];
static int nrecs;

static void lk_put(char kind, const uint8_t *b, int n)
{
	if (nrecs + 2 + n > (int)sizeof(recs)) {
		FD.lk_lost++;
		return;
	}
	recs[nrecs] = (uint8_t)kind;
	recs[nrecs + 1] = (uint8_t)n;
	memcpy(recs + nrecs + 2, b, (size_t)n);
	nrecs += 2 + n;
}
static void lk_off(void)
{
	FD.lk_on = false;
	lb.on = false;
	nrecs = 0;
}
static void lk_time(void)
{
	if (FD.lk_on && FK.ms - FD.lk_ask_ms > 30000u)
		lk_off();
	if (!lb.on || (int32_t)(FK.ms - lb.at) < 0)
		return;
	const bool busy = FD.lk_busy > 0 || !FD.lk_on_channel;
	FD.lk_busy -= FD.lk_busy > 0;
	lb.on = false;
	lk_last = busy ? 2 : 1;
	lk_serial++;
	if (busy)
		return;
	FD.lk_sent++;
	if (FD.lk_air)
		FD.lk_air(lb.kind, lb.no, lb.flags, lb.nblk, lb.blen, lb.dst, lk_stage);
}
void fake_data_time(void)
{
	dg_time();
	lk_time();
}
void fake_link_hz(uint32_t hz) { FD.lk_hz = hz; }

void fake_lk_header(int kind, int top, int nblk, int blen, int no, int flags, int bitmap, const char *src, const char *dst)
{
	uint8_t h[30] = { (uint8_t)kind, 0, (uint8_t)top, (uint8_t)nblk, (uint8_t)blen, (uint8_t)no, (uint8_t)flags, (uint8_t)bitmap, (uint8_t)(bitmap >> 8), 90 };
	if (!FD.lk_on || !FD.lk_on_channel)
		return;
	memcpy(h + 10, src, strnlen(src, 10));
	memcpy(h + 20, dst, strnlen(dst, 10));
	FD.lk_headers++;
	lk_put('H', h, 30);
}
bool fake_lk_burst(const char *src, const char *dst, int no, int msg, int ptype, const uint8_t *all, int total, int first, int n, int miss)
{
	const bool ours = !strcmp(dst, FK.call), everyone = !strcmp(dst, "QST");
	lk_time();
	if (!FD.lk_on || !FD.lk_on_channel)
		return false;
	fake_lk_header(everyone ? 2 : 1, 0, n, 127, no, 0, 0, src, dst);
	if (!ours && !everyone)
		return false;
	for (int i = 0; i < n; i++) {
		const int at = first + i * 100, k = total - at < 100 ? total - at : 100;
		uint8_t b[112] = { (uint8_t)i, (uint8_t)(no & 15), (uint8_t)msg, (uint8_t)ptype, 0, (uint8_t)at, (uint8_t)(at >> 8), (uint8_t)(at >> 16),
				   (uint8_t)total, (uint8_t)(total >> 8), (uint8_t)(total >> 16), (uint8_t)k };
		if (miss >> i & 1)
			continue;
		memcpy(b + 12, all + at, (size_t)k);
		FD.lk_blocks++;
		lk_put('B', b, 12 + k);
	}
	FD.lk_taken++;
	FD.lk_acks += ours;
	return ours;
}

int fake_link(const uint8_t *q, int len, uint8_t *p)
{
	lk_time();
	if (!FD.has_lk || len < 1) {
		p[0] = (uint8_t)(FD.has_lk ? DL_BAD_ARG : DL_UNAVAILABLE);
		return 1;
	}
	p[0] = DL_OK;
	uint8_t *r = p + 1;
	switch (q[0]) {
	case 0: {
		if (len != 2 || q[1] > 2)
			break;
		if (q[1] == 0) {
			lk_off();
		} else if (q[1] == 1) {
			FD.lk_begins += !FD.lk_on;
			FD.lk_on = true;
			FD.lk_ask_ms = FK.ms;
		}
		const size_t c = strlen(FK.call);
		memset(r, 0, 44);
		r[0] = 1;
		r[1] = (uint8_t)((FD.lk_on ? 1 : 0) | (FD.lk_on && FD.lk_on_channel ? 2 : 0) | (FD.lk_on_channel ? 4 : 0) | (lb.on ? 8 : 0));
		dl_p32(r + 2, FD.lk_hz);
		dl_p16(r + 6, (uint16_t)nrecs);
		r[8] = lk_last;
		r[9] = lk_serial;
		r[10] = 4;
		r[11] = 100;
		dl_p32(r + 12, FD.lk_headers);
		dl_p32(r + 16, FD.lk_blocks);
		dl_p32(r + 24, FD.lk_sent);
		dl_p32(r + 28, FD.lk_taken);
		dl_p32(r + 32, FD.lk_acks);
		dl_p32(r + 36, FD.lk_lost);
		r[43] = (uint8_t)c;
		memcpy(r + 44, FK.call, c);
		return 45 + (int)c;
	}
	case 1: {
		int at = 0, k = 0;
		while (at < nrecs && at + 2 + recs[at + 1] < 1000) {
			at += 2 + recs[at + 1];
			k++;
		}
		r[0] = (uint8_t)k;
		memcpy(r + 1, recs, (size_t)at);
		memmove(recs, recs + at, (size_t)(nrecs - at));
		nrecs -= at;
		return 2 + at;
	}
	case 2:
		if (len < 4)
			break;
		if (lb.on || dl_u16(q + 1) + len - 3 > (int)sizeof(lk_stage)) {
			p[0] = DL_REFUSED;
			return 1;
		}
		memcpy(lk_stage + dl_u16(q + 1), q + 3, (size_t)(len - 3));
		return 1;
	case 3: {
		if (len < 7 || len > 16)
			break;
		int res = 0;
		if (!FD.lk_on) {
			res = 1;
		} else if (!FK.call[0] || FD.lk_no) {
			res = 3;
			FD.lk_no = false;
		} else if (lb.on) {
			res = 4;
		} else if ((q[1] != 1 && q[1] != 2) || q[4] < 1 || q[4] > 4 || q[5] < 28 || q[5] > 127) {
			res = 2;
		} else {
			for (int i = 0; i < q[4]; i++) {
				const uint8_t *s = lk_stage + i * SLOT;
				const int off = s[3] | s[4] << 8 | s[5] << 16, all = s[6] | s[7] << 8 | s[8] << 16;
				if (s[0] != i || s[9] < 1 || s[9] + 27 > q[5] || off + s[9] > all)
					res = 2;
			}
			if (!res) {
				lb.on = true;
				lb.kind = q[1];
				lb.no = q[2];
				lb.flags = q[3];
				lb.nblk = q[4];
				lb.blen = q[5];
				snprintf(lb.dst, sizeof(lb.dst), "%.*s", len - 6, (const char *)q + 6);
				lb.at = FK.ms + 200u + 508u + (uint32_t)q[4] * (32u + 8u * q[5]);
			}
		}
		r[0] = (uint8_t)res;
		return 2;
	}
	case 4:
		if (lb.on) {
			lb.on = false;
			lk_last = 2;
			lk_serial++;
		}
		return 1;
	default: break;
	}
	p[0] = DL_BAD_ARG;
	return 1;
}

void fake_data_reset(void)
{
	memset(&FD, 0, sizeof(FD));
	ndq = nends = ndheard = nrecs = 0;
	memset(&lb, 0, sizeof(lb));
	lk_last = lk_serial = 0;
	budget_ms = FK.ms;
	FD.has_dg = FD.has_lk = FD.lk_on_channel = true;
	FD.own_id = 5300101;
	FD.dg_budget = 150000;
	FD.lk_hz = 432650000;
}
