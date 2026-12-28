// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "fake_cps.h"
#include "fake_dm32.h"
#include "../main/p4/cplug.h"
#include "dm32_link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

fake_cps_t FC;
int (*fake_cps_by)(const uint8_t *q, int n, uint8_t *r);
enum { S_IDLE, S_OPEN, S_BLOCK, S_PUTS, S_DONE, S_FAILED };

static uint32_t crc32_(const uint8_t *b, uint32_t n)	// (its own: bit by bit)
{
	uint32_t c = 0xFFFFFFFFu;
	while (n--) {
		c ^= *b++;
		for (int i = 0; i < 8; i++)
			c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
	}
	return ~c;
}

void fake_cps_reset(void)
{
	free(FC.img);
	memset(&FC, 0, sizeof(FC));
	fake_cps_by = NULL;
}
void fake_cps_fill(void)
{
	static uint8_t c[CP_SIZE];
	static const struct { const char *name; uint32_t rx, tx; bool dmr; const char *tone; } ch[] = {
		{ "VHF simplex", 146500000, 146500000, false, "" }, { "UHF simplex", 433500000, 433500000, false, "" }, { "Repeater 675", 146750000, 146150000, false, "" },
		{ "Hill 7000", 147000000, 147600000, false, "88.5" }, { "National 6 25", 146625000, 146025000, false, "D023N" }, { "DMR local", 439800000, 434800000, true, "" },
		{ "DMR simplex", 433550000, 433550000, true, "" }, { "Packet", 144650000, 144650000, false, "" }, { "Marine 16", 156800000, 156800000, false, "" } };
	static cp_zone_t z = { "At home", { 1, 2, 3, 6 }, 4 }, y = { "Tramping", { 4, 5, 1, 8, 7 }, 5 };
	cp_empty(c);
	memset(c + cp_at(0x8000), 0, 0x3000);	// (its zones' place is clear, in the layout with 80 channels)
	memcpy(c + cp_at(0x6000), "LUCZ", 4);
	memset(c + cp_at(0x6004), 0, CP_ZONES);
	cp_radio_put(c, "ZL1TST", 5300101);
	for (size_t i = 0; i < sizeof(ch) / sizeof(ch[0]); i++) {
		cp_chan_t k;
		cp_chan_new(&k);
		snprintf(k.name, sizeof(k.name), "%s", ch[i].name);
		k.rx = ch[i].rx;
		k.tx = ch[i].tx;
		k.dmr = ch[i].dmr;
		k.rx_only = k.rx == 156800000;
		k.wide = !k.dmr;
		cp_tone_word(ch[i].tone, &k.tx_tone);
		k.contact = k.dmr ? 1 : 0;
		k.list = k.dmr ? 1 : 0;
		cp_chan_put(c, (int)i + 1, &k);
	}
	cp_contact_put(c, 1, &(cp_contact_t){ "Local", 9, CPC_GROUP, 0 });
	cp_contact_put(c, 2, &(cp_contact_t){ "New Zealand", 530, CPC_GROUP, 1 });
	cp_contact_put(c, 3, &(cp_contact_t){ "Kim", 5300102, CPC_PRIVATE, 0 });
	cp_contact_put(c, 4, &(cp_contact_t){ "Everyone", CP_ALL_CALL, CPC_ALL, 0 });
	cp_list_put(c, 1, &(cp_list_t){ "Talk", { 1, 2 }, 2 });
	cp_zone_put(c, 0, &z);
	cp_zone_put(c, 1, &y);
	for (int i = 0; i < CP_BLOCKS; i++)
		memcpy(FC.img + cp_addr(i), c + (uint32_t)i * CP_BLOCK, CP_BLOCK);
}

static bool in_it(uint32_t a) { return !(a % 4096) && (a < 0x10000 || (a >= 0x20000 && a < FC_SIZE)); }
static int no(uint8_t *r, int why)
{
	r[0] = DL_REFUSED;
	r[1] = (uint8_t)why;
	FC.reason = why;
	FC.refused++;
	return 2;
}
static void put_in(void)
{
	for (int i = 0; i < FC.n; i++)
		memcpy(FC.img + FC.where[i], FC.stage[i], 4096);
	FC.copied = FC.n;
}
int fake_cps(const uint8_t *q, int n, uint8_t *r)
{
	static uint8_t s[CP_LZ_MOST + 8], b[4096];
	const int op = n ? q[0] : -1;
	if (!FC.img) {
		FC.img = malloc(FC_SIZE);
		memset(FC.img, 0xFF, FC_SIZE);
		fake_cps_fill();
	}
	if (FC.asked)
		FC.asked(op);
	if (fake_cps_by)
		return fake_cps_by(q, n, r);
	if ((FC.state == S_OPEN || FC.state == S_BLOCK) && FK.ms - FC.last_ms > 10000u)	// ten seconds with nothing: forgotten
		FC.state = S_IDLE;
	FC.last_ms = FK.ms;
	r[0] = DL_OK;
	switch (op) {
	case 0:
		memset(r + 1, 0, 26);
		r[1] = 1;
		r[2] = (uint8_t)((FC.no_staging ? 0 : 1) | (FC.locked ? 0 : 2));
		dl_p16(r + 3, 4096);
		r[5] = 16;
		r[6] = 61;
		dl_p16(r + 7, 1000);
		dl_p32(r + 9, 0x10000);
		dl_p32(r + 13, 0x20000);
		dl_p32(r + 17, 0x700000);
		dl_p32(r + 21, 0x700000);
		dl_p16(r + 25, FC.no_staging ? 0 : 63);
		return 27;
	case 1: {
		const uint32_t a = n == 6 ? dl_u32(q + 1) : 1;
		const int k = n == 6 ? q[5] : 0;
		if (n != 6 || k < 1 || k > 16)
			break;
		unsigned mask = 0;
		for (int i = 0; i < k; i++)
			if (!in_it(a + (uint32_t)i * 4096))
				return no(r, 1);
		for (int i = 0; i < k; i++) {
			const uint8_t *p = FC.img + a + i * 4096;
			dl_p32(r + 8 + 4 * i, crc32_(p, 4096));
			bool blank = true;
			for (int j = 0; blank && j < 4096; j++)
				blank = p[j] == 0xFF;
			mask |= (unsigned)blank << i;
		}
		memcpy(r + 1, q + 1, 5);
		dl_p16(r + 6, (uint16_t)mask);
		FC.sums++;
		return 8 + 4 * k;
	}
	case 2: {
		if (n != 7)
			break;
		const uint32_t a = dl_u32(q + 1);
		const int off = dl_u16(q + 5);
		if (!in_it(a))
			return no(r, 1);
		if (FC.state == S_BLOCK) {
			r[0] = DL_BUSY;
			return 1;
		}
		bool blank = true;
		for (int j = 0; blank && j < 4096; j++)
			blank = FC.img[a + (uint32_t)j] == 0xFF;
		const int len = blank ? 0 : cp_lz_pack(s, FC.img + a);
		if (off > len)
			break;
		const int k = len - off < 1000 ? len - off : 1000;
		dl_p32(r + 1, a);
		r[5] = blank ? 2 : 1;
		dl_p16(r + 6, (uint16_t)len);
		dl_p32(r + 8, crc32_(FC.img + a, 4096));
		dl_p16(r + 12, (uint16_t)off);
		r[14] = 0;
		memcpy(r + 15, s + off, (size_t)k);
		FC.reads++;
		return 15 + k;
	}
	case 3:
		if (n != 2 || q[1] > 1)
			break;
		if (FC.locked)
			return no(r, 2);
		if (q[1] && FC.no_staging)
			return no(r, 3);
		if (q[1] && FC.waiting)
			return no(r, 5);
		if (FC.state == S_OPEN || FC.state == S_BLOCK)
			return no(r, 6);
		FC.state = S_OPEN;
		FC.mode = q[1];
		FC.n = FC.count = FC.copied = FC.reason = 0;
		FC.begins++;
		dl_p16(r + 1, FC.mode ? 63 : 0);
		return 3;
	case 4:
		if (n != 12)
			break;
		if (FC.state != S_OPEN && FC.state != S_BLOCK)
			return no(r, 6);
		FC.at = dl_u32(q + 1);
		FC.format = q[5];
		FC.len = dl_u16(q + 6);
		FC.crc = dl_u32(q + 8);
		FC.have = 0;
		if (FC.format < 1 || FC.format > 2 || (FC.format == 2 && FC.len) || (FC.format == 1 && (FC.len < 1 || FC.len > 4096 + 4096 / 255 + 16)))
			break;
		if (!in_it(FC.at))
			return no(r, 1);
		FC.state = S_BLOCK;
		return 1;
	case 5: {
		if (n < 4 || n > 64)
			break;
		if (FC.state != S_BLOCK)
			return no(r, 6);
		const int off = dl_u16(q + 1), k = n - 3;
		if (off + k <= FC.have) {
			;			// (it has that already: the answer was lost)
		} else if (off != FC.have) {
			return no(r, 8);
		} else if (off + k > FC.len) {
			FC.state = S_OPEN;
			return no(r, 8);
		} else {
			memcpy(FC.stream + off, q + 3, (size_t)k);
			FC.have += k;
		}
		dl_p16(r + 1, (uint16_t)FC.have);
		return 3;
	}
	case 6:
		if (FC.state != S_BLOCK)
			return no(r, 6);
		FC.state = S_OPEN;
		if (FC.format == 2)
			memset(b, 0xFF, sizeof(b));
		else if (FC.have != FC.len || !cp_lz_open(b, FC.stream, FC.len))
			return no(r, 8);
		if (crc32_(b, 4096) != FC.crc)
			return no(r, 7);
		if (FC.bad_end && !--FC.bad_end)
			return no(r, 9);
		if (FC.mode) {
			int k = 0;
			while (k < FC.n && FC.where[k] != FC.at)
				k++;
			if (k == 63)
				return no(r, 4);
			FC.n += k == FC.n;
			FC.where[k] = FC.at;
			memcpy(FC.stage[k], b, 4096);
		} else {
			memcpy(FC.img + FC.at, b, 4096);
		}
		FC.count++;
		FC.blocks++;
		return 1;
	case 7:
		if (FC.state != S_OPEN)
			return no(r, 6);
		FC.commits++;
		FC.state = FC.mode && FC.n ? S_PUTS : S_DONE;
		return 1;
	case 8:
		if (FC.state == S_PUTS) {
			if (FC.slow) {
				FC.slow--;
			} else {
				FC.state = FC.cut ? S_FAILED : S_DONE;
				if (!FC.cut)
					put_in();
			}
		}
		r[1] = (uint8_t)FC.state;
		r[2] = (uint8_t)FC.mode;
		dl_p16(r + 3, (uint16_t)FC.count);
		dl_p16(r + 5, (uint16_t)FC.copied);
		r[7] = (uint8_t)FC.reason;
		return 8;
	case 9:
		if (FC.state == S_PUTS) {
			r[0] = DL_BUSY;
			return 1;
		}
		FC.state = S_IDLE;
		FC.aborts++;
		return 1;
	default: break;
	}
	r[0] = DL_BAD_ARG;
	return 1;
}
