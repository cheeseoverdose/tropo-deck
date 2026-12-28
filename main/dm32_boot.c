// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// What answers on a DM-32UV's cable when it is switched on in its update mode, with PTT and the side key below it held: its maker's own
// loader. It is there whatever has become of the program above it, and is never written over. It wipes all of the program's place, the
// codec's with it, and takes what is to be there by the kilobyte. After RadioFoundry's docs/spec/hardware-dm32.md 13.2 and their
// tools/serial_loader.py.
//
// It says who it is once each time it is switched on. Whatever goes wrong after that, it is begun with again from the beginning, and the
// radio has to be switched off and on for it, with the keys held: so this waits for that, and goes on by itself
#include "dm32_own.h"
#include <stdio.h>
#include <string.h>

enum { SOH = 0x01, STX = 0x02, EOT = 0x04, ACK = 0x06, NAK = 0x15, MORE = 0x43, KNOCK = 0x52 };
#define KB		1024u
#define ANSWER_MS	2000u
#define ERASE_MS	30000u		// (it takes some 13 s)
#define LATE_MS		200u
#define RESENDS		4

static uint16_t sum16(const uint8_t *b, int n)	// CRC-16/XMODEM
{
	uint16_t c = 0;
	while (n-- > 0) {
		c ^= (uint16_t)(*b++ << 8);
		for (int i = 0; i < 8; i++)
			c = (uint16_t)(c & 0x8000u ? c << 1 ^ 0x1021 : c << 1);
	}
	return c;
}
static void tell(const uint8_t *b, int n)
{
	const dl_port_t *p = dm_port();
	(void)p->write(p->ctx, b, n);
}
static void drop(void)
{
	const dl_port_t *p = dm_port();
	if (p->drop)
		p->drop(p->ctx);
}
static int hear(uint8_t *r, int n, uint32_t ms)	// that many bytes, or what of them has come by then
{
	const dl_port_t *p = dm_port();
	int have = 0;
	for (const uint32_t t0 = p->ms(); have < n;) {
		const uint32_t gone = p->ms() - t0;
		if (gone >= ms)
			break;
		const int k = p->read(p->ctx, r + have, n - have, ms - gone < 100u ? ms - gone : 100u);
		if (k < 0)
			break;
		have += k;
	}
	return have;
}

void dm_boot_begin(dm_boot_t *b, const uint8_t *img, uint32_t n, const char *name)
{
	memset(b, 0, sizeof(*b));
	b->img = img;
	b->n = n;
	b->of = (n + KB - 1) / KB;
	snprintf(b->name, sizeof(b->name), "%s", name);
	b->since_ms = dm_ms();
}
void dm_boot_again(dm_boot_t *b)
{
	b->state = DBT_WAITS;
	b->again++;
	b->asked = false;
	b->at = 0;
	b->tries = 0;
	b->since_ms = dm_ms();
}
// It has said that it is there: who is it, and is it ready? True: it is
static bool known(dm_boot_t *b)
{
	static const struct { uint8_t n, nw, q[5]; const char *want; } ask[] = {
		{ 5, 3, { 0x4D, 0, 0, 0, 1 }, "\x4D\x01\x09" },
		{ 1, 9, { ACK }, "BFUV32-V2" },
		{ 5, 1, { 0x45, 0, 0, 0, 0 }, "\x06" },
		{ 1, 1, { 0x31 }, "\x43" },
		{ 1, 1, { SOH }, "\x43" },
	};
	uint8_t r[10];
	for (size_t i = 0; i < sizeof(ask) / sizeof(ask[0]); i++) {
		tell(ask[i].q, ask[i].n);
		memset(r, 0, sizeof(r));
		const int k = hear(r, ask[i].nw, ANSWER_MS);
		if (k == ask[i].nw && !memcmp(r, ask[i].want, (size_t)k))
			continue;
		if (i == 1 && k == 9 && r[0] == 'B' && r[1] == 'F' && r[2] >= '0' && r[2] <= 'Z' && r[7] == 'V') {	// one of its relatives
			snprintf(b->why, sizeof(b->why), "The radio says it is a %.9s in its update mode, and this is for a DM-32UV. Nothing in it has changed.", (const char *)r);
			b->state = DBT_FAILED;
		}
		return false;
	}
	return true;
}
static void header(dm_boot_t *b)		// and with that it wipes everything
{
	uint8_t *const o = b->out;
	memset(o, 0, 132);
	o[1] = 0xFF;
	const int k = snprintf((char *)o + 2, 100, "%s", b->name);
	snprintf((char *)o + 2 + k + 1, 12, "%lu", (unsigned long)b->n);
	const uint16_t c = sum16(o + 2, 128);
	o[130] = (uint8_t)(c >> 8);
	o[131] = (uint8_t)c;
	drop();
	b->erased = true;
	b->sent_ms = dm_ms();
	b->state = DBT_WIPES;
	b->half = false;
	tell(o, 132);
}
static void piece(dm_boot_t *b)			// the next kilobyte, once
{
	uint8_t *const o = b->out, r = 0;
	const uint32_t at = b->at * KB, k = b->n - at < KB ? b->n - at : KB;
	drop();
	o[0] = STX;
	tell(o, 1);
	if (hear(&r, 1, ANSWER_MS) == 1 && r == MORE) {
		o[0] = (uint8_t)(b->at + 1);
		o[1] = (uint8_t)~o[0];
		memcpy(o + 2, b->img + at, k);
		memset(o + 2 + k, 0, KB - k);
		const uint16_t c = sum16(o + 2, (int)KB);
		o[2 + KB] = (uint8_t)(c >> 8);
		o[3 + KB] = (uint8_t)c;
		tell(o, 4 + (int)KB);
		if (hear(&r, 1, ANSWER_MS + (4u + KB) / 11u) == 1 && r == ACK) {
			b->tries = 0;
			b->at++;
			return;
		}
	}
	if (++b->tries > RESENDS)
		dm_boot_again(b);
}
void dm_boot_step(dm_boot_t *b)
{
	uint8_t r[16];
	switch (b->state) {
	case DBT_WAITS:
		if (!b->asked || dm_ms() - b->sent_ms >= ANSWER_MS) {	// (not more often: each that it is asked too much it answers late)
			drop();
			r[0] = KNOCK;
			tell(r, 1);
			b->asked = true;
			b->sent_ms = dm_ms();
		}
		if (hear(r, 1, 250) != 1 || r[0] != ACK)	// (what else comes is from its being switched on, or not from the loader)
			return;
		for (const uint32_t t0 = dm_ms(); dm_ms() - t0 < LATE_MS;)
			(void)hear(r, sizeof(r), LATE_MS - (dm_ms() - t0));
		drop();
		if (known(b))
			header(b);
		else if (b->state != DBT_FAILED)
			dm_boot_again(b);
		return;
	case DBT_WIPES:
		if (hear(r, 1, 250) == 1) {
			if (!b->half && r[0] == ACK) {
				b->half = true;
			} else if (b->half && r[0] == MORE) {
				b->state = DBT_WRITES;
				b->at = 0;
				b->tries = 0;
			} else {
				dm_boot_again(b);
			}
		} else if (dm_ms() - b->sent_ms > ERASE_MS) {
			dm_boot_again(b);
		}
		return;
	case DBT_WRITES:
		if (b->at < b->of) {
			piece(b);
			return;
		}
		r[0] = EOT;			// and it starts what it has been given. (It says yes to that first, or it doesn't)
		drop();
		tell(r, 1);
		if (hear(r, 1, 500) == 1 && r[0] == ACK)
			b->tries = 3;
		if (++b->tries > 2)
			b->state = DBT_OVER;
		return;
	default: return;
	}
}
