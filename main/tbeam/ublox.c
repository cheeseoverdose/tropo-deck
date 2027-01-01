// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "ublox.h"
#include <stdio.h>
#include <string.h>

const ubx_kv_t ubx_say[] = {
	{ 0x209100BBu, 1 },	// GGA on UART1, every fix
	{ 0x209100ACu, 1 },	// RMC
	{ 0x209100CAu, 0 },	// GLL
	{ UBX_KEY_GSA, 0 },	// (these two once its speed is set: hw_supreme.c)
	{ UBX_KEY_GSV, 0 },
	{ 0x209100B1u, 0 },	// VTG
	{ 0x30210001u, 1000 },	// a fix every 1000 ms
};
const size_t ubx_say_n = sizeof(ubx_say) / sizeof(ubx_say[0]);

const ubx_kv_t ubx_sure[] = {
	{ 0x20910007u, 1 },	// CFG-MSGOUT-UBX_NAV_PVT_UART1
};
const size_t ubx_sure_n = sizeof(ubx_sure) / sizeof(ubx_sure[0]);

const ubx_kv_t ubx_southpan[] = {
	{ 0x10360002u, 1 },	// CFG-SBAS-USE_TESTMODE: SouthPAN calls itself a test until it is certified for aircraft
	{ 0x10360003u, 0 },	// CFG-SBAS-USE_RANGING
	{ 0x10360004u, 1 },	// CFG-SBAS-USE_DIFFCORR
	{ 0x10360005u, 0 },	// CFG-SBAS-USE_INTEGRITY
	{ 0x50360006u, 4 },	// CFG-SBAS-PRNSCANMASK: bit 0 is PRN 120, so PRN 122 alone
};
const size_t ubx_southpan_n = sizeof(ubx_southpan) / sizeof(ubx_southpan[0]);

const ubx_kv_t ubx_orbits[] = {
	{ 0x10230001u, 1 },	// CFG-ANA-USE_ANA
};
const size_t ubx_orbits_n = sizeof(ubx_orbits) / sizeof(ubx_orbits[0]);

static void sum(const uint8_t *p, size_t n, uint8_t *a, uint8_t *b)
{
	while (n--) {
		*a = (uint8_t)(*a + *p++);
		*b = (uint8_t)(*b + *a);
	}
}

size_t ubx_frame(uint8_t *out, size_t max, uint8_t cls, uint8_t id, const uint8_t *p, size_t n)
{
	if (n + 8u > max || n > 0xFFFFu)
		return 0;
	out[0] = 0xB5;
	out[1] = 0x62;
	out[2] = cls;
	out[3] = id;
	out[4] = (uint8_t)n;
	out[5] = (uint8_t)(n >> 8);
	if (n)
		memmove(out + 6, p, n);
	uint8_t a = 0, b = 0;
	sum(out + 2, n + 4u, &a, &b);
	out[6 + n] = a;
	out[7 + n] = b;
	return n + 8u;
}

size_t ubx_valset(uint8_t *out, size_t max, const ubx_kv_t *kv, size_t n)
{
	static const uint8_t bytes[8] = { 0, 1, 1, 2, 4, 8, 0, 0 };	// by bits 28 to 30 of the key
	uint8_t p[200] = { 0x00, 0x03, 0x00, 0x00 };			// version 0; RAM and BBR
	size_t at = 4;
	for (size_t i = 0; i < n; i++) {
		unsigned vb = bytes[kv[i].key >> 28 & 7u];
		if (!vb || at + 4u + vb > sizeof(p))
			return 0;
		for (int k = 0; k < 4; k++)
			p[at++] = (uint8_t)(kv[i].key >> (8 * k));
		for (unsigned k = 0; k < vb; k++)
			p[at++] = (uint8_t)(kv[i].val >> (8 * k));
	}
	return ubx_frame(out, max, UBX_CFG, UBX_CFG_VALSET, p, at);
}

enum { S_1, S_2, S_CLS, S_ID, S_L0, S_L1, S_DATA, S_A, S_B };

bool ubx_feed(ubx_rx_t *r, uint8_t c)
{
	if (r->state >= S_CLS && r->state <= S_DATA) {
		r->a = (uint8_t)(r->a + c);
		r->b = (uint8_t)(r->b + r->a);
	}
	switch (r->state) {
	case S_1: r->state = c == 0xB5 ? S_2 : S_1; break;
	case S_2:
		r->state = c == 0x62 ? S_CLS : c == 0xB5 ? S_2 : S_1;
		r->a = r->b = 0;
		break;
	case S_CLS: r->cls = c; r->state = S_ID; break;
	case S_ID: r->id = c; r->state = S_L0; break;
	case S_L0: r->len = c; r->state = S_L1; break;
	case S_L1:
		r->len = (uint16_t)(r->len | c << 8);
		r->got = 0;
		// (longer than anything asked for: not a message, but two bytes that looked like the start of one)
		r->state = r->len > 2048u ? S_1 : r->len ? S_DATA : S_A;
		break;
	case S_DATA:
		if (r->got < UBX_KEEP)
			r->buf[r->got] = c;
		if (++r->got == r->len)
			r->state = S_A;
		break;
	case S_A: r->state = c == r->a ? S_B : S_1; break;
	case S_B:
		r->state = S_1;
		return c == r->b;
	default: r->state = S_1; break;
	}
	return false;
}

bool ubx_version(const ubx_rx_t *r, char *out, size_t max)
{
	if (r->cls != UBX_MON || r->id != UBX_MON_VER || r->len < 40u)
		return false;
	// 30 characters of software, 10 of hardware ("000A0000" is generation 10), then lines of 30 ("FWVER=SPG 5.10")
	char fw[31] = "";
	size_t n = r->len < UBX_KEEP ? r->len : UBX_KEEP;
	for (size_t at = 40; at + 30u <= n; at += 30)
		if (memcmp(r->buf + at, "FWVER=", 6) == 0) {
			memcpy(fw, r->buf + at + 6, 24);
			fw[24] = 0;
		}
	const char *gen = memcmp(r->buf + 30, "000A", 4) == 0 ? "u-blox M10" : memcmp(r->buf + 30, "0008", 4) == 0 ? "u-blox M8" :
			  "u-blox";
	for (char *q = fw; *q; q++)
		if (*q < 0x20 || *q > 0x7E)
			*q = 0;
	snprintf(out, max, "%s%s%s", gen, fw[0] ? " " : "", fw);
	return true;
}

static uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

bool ubx_pvt(const ubx_rx_t *r, ubx_pvt_t *out)
{
	if (r->cls != UBX_NAV || r->id != UBX_NAV_PVT || r->len < 92u)
		return false;
	const uint8_t *p = r->buf;
	if (p[20] < 2 || p[20] > 4 || !(p[21] & 1))	// the kind of fix, and whether it is within what the receiver takes for one
		return false;
	out->acc_mm = u32(p + 40);
	out->vn = (int32_t)u32(p + 48);
	out->ve = (int32_t)u32(p + 52);
	out->v_acc = u32(p + 68);
	return true;
}
