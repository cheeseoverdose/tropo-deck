// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's codeplug: its records (p4/cplug.c), and how it is read and written down the cable (dm32_cps.c), against a radio made up
// from the protocol's specification (fake_cps.c): answers lost and spoilt, the radio busy, full, locked, changed meanwhile, and the
// cable pulled out after any request of a write: what is in the radio then is what was there or what was sent, never some of each.
// With the path of Tropo's own tests/host/cpsSim it is the radio's real code that is read and written
#include "dm32.h"
#include "dm32_own.h"
#include "cplug.h"
#include "fake_dm32.h"
#include "fake_cps.h"
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 40) printf("FAILED test_cps.c:%d: %s\n", __LINE__, #x); } } while (0)
static uint32_t seed = 4711;
static uint32_t rnd(uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

static uint8_t A[CP_SIZE], B[CP_SIZE], K[CP_SIZE], W[CP_SIZE];

// Edits of every kind, here and there
static void any_edits(uint8_t *img, int n)
{
	cp_chan_t c;
	cp_zone_t z;
	cp_contact_t p;
	cp_list_t g;
	while (n-- > 0) {
		const int ch = 1 + (int)rnd(rnd(2) ? 20 : CP_CHANNELS), s = (int)rnd(CP_ZONES), who = 1 + (int)rnd(rnd(2) ? 20 : CP_CONTACTS), l = 1 + (int)rnd(CP_LISTS);
		switch (rnd(9)) {
		case 0: case 1: case 2:
			if (rnd(2) || !cp_chan(img, ch, &c))
				cp_chan_new(&c);
			snprintf(c.name, sizeof(c.name), "Channel %u", rnd(1000));
			c.rx = c.tx = 144000000u + rnd(400000) * 10u;
			c.dmr = rnd(2);
			cp_chan_put(img, ch, &c);
			break;
		case 3: cp_chan_delete(img, ch); break;
		case 4:
			snprintf(z.name, sizeof(z.name), "Zone %u", rnd(1000));
			for (z.n = 0; z.n < (int)rnd(CP_IN_ZONE); z.n++)
				z.ch[z.n] = (uint16_t)(1 + rnd(CP_CHANNELS));
			cp_zone_put(img, s, &z);
			break;
		case 5: cp_zone_delete(img, s); break;
		case 6:
			snprintf(p.name, sizeof(p.name), "Who %u", rnd(1000));
			p.id = 1 + rnd(9999999);
			p.type = (uint8_t)rnd(3);
			p.ts = (uint8_t)rnd(3);
			cp_contact_put(img, who, &p);
			break;
		case 7: cp_contact_delete(img, who); break;
		default:
			snprintf(g.name, sizeof(g.name), "List %u", rnd(1000));
			for (g.n = 0; g.n < (int)rnd(CP_IN_LIST); g.n++)
				g.c[g.n] = (uint16_t)(1 + rnd(CP_CONTACTS));
			cp_list_put(img, l, &g);
			break;
		}
	}
	if (rnd(3) == 0)
		cp_radio_put(img, rnd(2) ? "ZL1TST" : "ZL2BBB", rnd(9999999));
}
// The radio's was edited at its keys, and what was made of the older one goes in: each record is ours where we changed it, else the radio's
static void test_merge(void)
{
	static cp_chan_t c[4];
	static cp_zone_t z[4];
	static cp_contact_t p[4];
	static cp_list_t g[4];
	const uint8_t *const all[4] = { B, A, K, W };	// what it was, ours, the radio's, and what becomes of them
	for (int t = 0; t < 400; t++) {
		cp_empty(B);
		if (t % 3)
			memset(B + cp_at(0x8000), 0, 0x3000);
		any_edits(B, (int)rnd(60));
		memcpy(A, B, CP_SIZE);
		memcpy(K, B, CP_SIZE);
		any_edits(A, (int)rnd(20));
		any_edits(K, t % 4 ? (int)rnd(20) : 0);
		cp_want(W, K, B, A);
		if (!memcmp(K, B, CP_SIZE))
			CHECK(cp_same_edits(W, A));
#define EACH(from, to, what, get) \
		for (int n = from; n <= to; n++) { \
			bool is[4]; \
			memset(what, 0, sizeof(what)); \
			for (int i = 0; i < 4; i++) \
				is[i] = get(all[i], n, &what[i]); \
			const bool ours = is[1] != is[0] || memcmp(&what[1], &what[0], sizeof(what[0])); \
			CHECK(is[3] == is[ours ? 1 : 2] && !memcmp(&what[3], &what[ours ? 1 : 2], sizeof(what[0]))); \
		}
		EACH(1, CP_CHANNELS, c, cp_chan)
		EACH(0, CP_ZONES - 1, z, cp_zone)
		EACH(1, CP_CONTACTS, p, cp_contact)
		EACH(1, CP_LISTS, g, cp_list)
	}
}

// ---- The records ------------------------------------------------------------------------------------------------------------
static void test_records(void)
{
	cp_chan_t c, d;
	cp_zone_t z, y;
	cp_contact_t p;
	cp_list_t g;
	cp_radio_t r;
	cp_diffs_t df;
	char t[8];
	uint16_t w;
	for (int i = 0; i < CP_BLOCKS; i++)
		CHECK(cp_at(cp_addr(i)) == i * (int)CP_BLOCK && cp_at(cp_addr(i) + 4095) == i * (int)CP_BLOCK + 4095);
	CHECK(cp_at(0xB000) < 0 && cp_at(0x10000) < 0 && cp_at(0x22000) < 0 && cp_at(0xAF000) < 0 && cp_addr(CP_SETTINGS) == 0xE000);
	cp_empty(A);				// one that has never been written: everything in it can be begun
	cp_radio(A, &r);
	CHECK(!r.name[0] && !r.id && !r.channels && !r.zones && !r.contacts && !r.lists && cp_chan_free(A) == 1 && cp_zone_free(A) == 0 && cp_contact_free(A) == 1 && cp_list_free(A) == 1);
	memcpy(B, A, CP_SIZE);
	cp_radio_put(A, "ZL1TST", 5300101);
	cp_chan_new(&c);
	CHECK(cp_chan_wrong(&c) != NULL);
	snprintf(c.name, sizeof(c.name), "Sixteen letters!");
	c.rx = 146750000;
	c.tx = 146150000;
	CHECK(!cp_chan_wrong(&c));
	c.power = 4;
	c.tot = 180;
	c.wide = c.skip = c.burst = true;
	CHECK(cp_tone_word("88.5", &c.tx_tone) && cp_tone_word("D754I", &c.rx_tone));
	static const int at[] = { 1, 128, 129, 700, 1024 };
	for (int i = 0; i < 5; i++) {
		c.power = (int8_t)(i - 1);
		cp_chan_put(A, at[i], &c);
		memset(&d, 0, sizeof(d));
		CHECK(cp_chan(A, at[i], &d) && !strcmp(d.name, c.name) && d.rx == c.rx && d.tx == c.tx && d.power == c.power && d.tot == 180 && d.wide && d.skip && d.burst && !d.dmr &&
		      d.rx_tone == c.rx_tone && d.tx_tone == c.tx_tone && d.ts == 1 && d.cc == 1);
	}
	CHECK(!cp_chan(A, 2, &d) && !cp_chan(A, 0, &d) && !cp_chan(A, 1025, &d) && cp_chan_free(A) == 2);
	z = (cp_zone_t){ "Hut", { 128, 1, 700 }, 3 };
	cp_zone_put(A, 3, &z);
	cp_zone_put(A, 9, &(cp_zone_t){ "Hill", { 1024 }, 1 });
	CHECK(cp_zone(A, 3, &y) && y.n == 3 && y.ch[2] == 700 && !strcmp(y.name, "Hut") && !cp_zone(A, 4, &y) && cp_zone_free(A) == 0);
	CHECK(cp_zone_move(A, 9, 1) == 9 && cp_zone_move(A, 9, -1) == 3 && cp_zone(A, 3, &y) && !strcmp(y.name, "Hill") && cp_zone(A, 9, &y) && !strcmp(y.name, "Hut"));
	cp_contact_put(A, 1, &(cp_contact_t){ "Kim", 5300102, CPC_PRIVATE, 2 });
	cp_contact_put(A, 1024, &(cp_contact_t){ "All", 1, CPC_ALL, 0 });
	CHECK(cp_contact(A, 1, &p) && p.id == 5300102 && p.type == CPC_PRIVATE && p.ts == 2 && cp_contact(A, 1024, &p) && p.id == CP_ALL_CALL && !p.ts);
	cp_list_put(A, 76, &(cp_list_t){ "Two", { 1, 1024 }, 2 });
	CHECK(cp_list(A, 76, &g) && g.n == 2 && !cp_list(A, 1, &g));
	c.dmr = true;
	c.contact = 1024;
	c.list = 76;
	cp_chan_put(A, 700, &c);
	cp_radio(A, &r);
	CHECK(!strcmp(r.name, "ZL1TST") && r.id == 5300101 && r.channels == 5 && r.zones == 2 && r.contacts == 2 && r.lists == 1);
	cp_diffs(B, A, &df);
	CHECK(df.ch.added == 5 && df.zone.added == 2 && df.contact.added == 2 && df.list.added == 1 && df.radio && df.all == 11);
	// what points to one that goes lets go of it
	memcpy(B, A, CP_SIZE);
	cp_chan_delete(A, 1);
	cp_contact_delete(A, 1024);
	cp_list_delete(A, 76);
	CHECK(!cp_chan(A, 1, &d) && cp_zone(A, 9, &y) && y.n == 2 && y.ch[0] == 128 && y.ch[1] == 700 && cp_chan(A, 700, &d) && !d.contact && !d.list && !cp_list(A, 76, &g));
	cp_diffs(B, A, &df);
	CHECK(df.ch.gone == 1 && df.ch.changed == 1 && df.zone.changed == 1 && df.contact.gone == 1 && df.list.gone == 1 && df.all == 5);
	// tones and names
	for (int i = 0; i < cp_nctcss + 2 * cp_ndcs; i++) {
		if (i < cp_nctcss)
			snprintf(t, sizeof(t), "%d.%d", cp_ctcss[i] / 10, cp_ctcss[i] % 10);
		else
			snprintf(t, sizeof(t), "D%03d%c", cp_dcs[(i - cp_nctcss) / 2], i % 2 ? 'N' : 'I');
		char u[8];
		CHECK(cp_tone_word(t, &w));
		cp_tone_text(u, sizeof(u), w);
		CHECK(!strcmp(t, u));
	}
	static const char *const no[] = { "88.6", "D024N", "D9", "D023X", "D023NN", "x", "-67", "67x" };
	for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++)
		CHECK(!cp_tone_word(no[i], &w));
	char n[CP_NAME + 1];
	CHECK(cp_name(n, " Ng\xC4\x81ruaw\xC4\x81hia ", 16) && !strcmp(n, "Ngaruawahia") && cp_name(n, "Sixteen letters and more", 16) && !strcmp(n, "Sixteen letters") && !cp_name(n, "", 16) &&
	      !cp_name(n, "\xE6\x97\xA5", 16) && !cp_name(n, "a\nb", 16) && !cp_name(n, "\xC4", 16));
	// what goes to the radio: the edits, over what it has now; or a whole one
	memcpy(K, B, CP_SIZE);			// K: the radio's, that B was read from and A made of
	K[cp_at(0x7590)] ^= 5;			// (its VFO has been turned, the channel in a zone changed, a setting changed)
	K[cp_at(0x6004)] = 7;
	K[cp_at(0xE010)] = 9;
	K[cp_at(0x7000)] = 11;			// (and this is nobody's here)
	CHECK(cp_same_edits(K, B) && !cp_same(K, B) && cp_sum(K) != cp_sum(B));
	K[cp_at(0xE010)] = B[cp_at(0xE010)];
	CHECK(cp_same(K, B) && cp_sum(K) == cp_sum(B) && cp_sum(A) != cp_sum(B));
	K[cp_at(0xE010)] = 9;
	cp_want(W, K, B, A);
	CHECK(W[cp_at(0x7590)] == K[cp_at(0x7590)] && W[cp_at(0x6004)] == 7 && W[cp_at(0xE010)] == 9 && W[cp_at(0x7000)] == 11 && cp_same_edits(W, A));
	cp_want(W, K, NULL, A);
	CHECK(W[cp_at(0x7590)] == A[cp_at(0x7590)] && W[cp_at(0x6004)] == A[cp_at(0x6004)] && W[cp_at(0xE010)] == A[cp_at(0xE010)] && W[cp_at(0x7000)] == 11 && cp_same(W, A));
	// any bytes at all can be looked at and edited: nothing outside them is (the sanitizers would say)
	for (int k = 0; k < 40; k++) {
		for (uint32_t i = 0; i < CP_SIZE; i++)
			A[i] = (uint8_t)(rnd(3) ? rnd(256) : rnd(2) ? 0 : 0xFF);
		cp_radio(A, &r);
		cp_diffs(B, A, &df);
		for (int i = 0; i < 30; i++) {
			cp_chan_delete(A, 1 + (int)rnd(CP_CHANNELS));
			cp_contact_delete(A, 1 + (int)rnd(CP_CONTACTS));
			cp_zone_move(A, (int)rnd(CP_ZONES), rnd(2) ? 1 : -1);
			if (cp_chan(A, 1 + (int)rnd(CP_CHANNELS), &c))
				cp_chan_put(A, 1 + (int)rnd(CP_CHANNELS), &c);
		}
	}
	// blocks as they travel: every one comes back, and damaged ones are refused or are some block
	static uint8_t s[CP_LZ_MOST], b[CP_BLOCK], o[CP_BLOCK];
	for (int k = 0; k < 4000; k++) {
		const int kind = (int)rnd(5);
		for (uint32_t i = 0; i < CP_BLOCK; i++)
			b[i] = (uint8_t)(!kind ? rnd(256) : kind == 1 ? 0xFF : kind == 2 ? i / 56 : kind == 3 ? (rnd(40) ? 0 : rnd(256)) : i >= 56 && rnd(20) ? b[i - 56] : rnd(4));
		const int l = cp_lz_pack(s, b);
		CHECK(l > 0 && l <= (int)CP_LZ_MOST && cp_lz_open(o, s, l) && !memcmp(o, b, CP_BLOCK));
		s[rnd((uint32_t)l)] = (uint8_t)rnd(256);
		uint8_t *cut = malloc((size_t)l);
		memcpy(cut, s, (size_t)l);
		(void)cp_lz_open(o, cut, l);
		free(cut);
		CHECK(!cp_lz_open(o, s, (int)rnd((uint32_t)l)));
	}
	CHECK(cp_crc((const uint8_t *)"123456789", 9) == 0xCBF43926u);
}

// ---- Down the cable -----------------------------------------------------------------------------------------------------------
static int port_read(void *c, uint8_t *b, int max, uint32_t wait)
{
	(void)c;
	const int n = fake_take(b, max);
	if (!n)
		FK.ms += wait ? wait : 1;
	return n;
}
static bool plugged = true;
static bool port_write(void *c, const uint8_t *b, int n) { (void)c; fake_feed(b, n); return plugged; }
static void port_drop(void *c) { (void)c; fake_drop(); }
static uint32_t port_ms(void) { return FK.ms; }
static int cable(char *chip, size_t n) { snprintf(chip, n, "CH340"); return plugged ? DMC_SERIAL : DMC_NONE; }
static uint32_t utc(void) { return 851000000u + FK.ms / 1000u; }
static dm_cps_t C;
static int asks, pull_at;		// requests of a job's so far; the cable is pulled out as that one is sent
static void asked(int op)
{
	(void)op;
	asks++;
	if (pull_at && asks == pull_at)
		plugged = false;
}
static void run(uint32_t ms)
{
	for (const uint32_t end = FK.ms + ms; (int32_t)(FK.ms - end) < 0;) {
		const uint32_t w = dm32_step();
		FK.ms += w < 5 ? 5 : w > 20 ? 20 : w;
	}
	dm32_cps(&C);
}
static bool over(void)			// until the job is: how it ended
{
	for (int i = 0; i < 40000; i++) {
		dm32_cps(&C);
		if (C.state > CPJ_GOES)
			return C.state == CPJ_DONE;
		const uint32_t w = dm32_step();
		FK.ms += w < 1 ? 1 : w > 20 ? 20 : w;
	}
	CHECK(false);
	return false;
}
static void ready(void)
{
	static const dm_hw_t hw = { { port_read, port_write, port_drop, port_ms, NULL, NULL }, cable, utc, NULL, NULL, NULL };
	fake_reset();
	plugged = true;
	dm32_init(&hw);
	CHECK(dm32_cps_read(A, false) != NULL);
	dm32_want(true);
	run(4000);
	CHECK(dm32_cps_can());
	FC.asked = asked;
	asks = pull_at = 0;
}
static bool has(const uint8_t *img)	// the radio's codeplug is that one
{
	for (int i = 0; i < CP_BLOCKS; i++)
		if (memcmp(FC.img + cp_addr(i), img + (uint32_t)i * CP_BLOCK, CP_BLOCK))
			return false;
	return true;
}
static void edit(uint8_t *to, const uint8_t *from, int how)	// some edits of it
{
	cp_chan_t c;
	memcpy(to, from, CP_SIZE);
	for (int i = 0; i <= how; i++) {
		cp_chan_new(&c);
		snprintf(c.name, sizeof(c.name), "New %u", rnd(1000));
		c.rx = c.tx = 144000000u + rnd(400000) * 10u;
		cp_chan_put(to, 1 + (int)rnd(CP_CHANNELS), &c);
	}
}

static void test_cable(void)
{
	ready();
	// all of it; and again, with only its checks asked for
	CHECK(!dm32_cps_read(A, false) && dm32_cps_read(A, false) != NULL && over() && has(A) && C.what == CPJ_READ && C.uid[0]);
	const int first = FC.reads;
	CHECK(first >= 6 && first < 20 && FC.sums == 5);
	memcpy(B, A, CP_SIZE);
	CHECK(!dm32_cps_read(B, true) && over() && has(B) && FC.reads == first && !C.of);
	FC.img[0x9B1C0 + 300] ^= 1;
	CHECK(!dm32_cps_read(B, true) && over() && has(B) && FC.reads > first && C.of == 1 && C.done == 1);
	// one channel more: one block is written, all of it at once
	edit(W, B, 0);
	CHECK(!dm32_cps_write(W, B) && over() && has(W) && FC.commits == 1 && FC.begins == 1 && FC.mode == 1 && C.of >= 1 && C.done == C.of);
	const int blocks = FC.blocks;
	CHECK(blocks <= 2);
	CHECK(!dm32_cps_write(W, W) && over() && FC.commits == 1 && !C.of);	// (nothing to be written)
	// the radio's isn't what was read: nothing is written, and that is said
	memcpy(B, W, CP_SIZE);
	edit(W, B, 0);
	for (int i = 0; i < CP_BLOCKS; i++)
		if (memcmp(W + (uint32_t)i * CP_BLOCK, B + (uint32_t)i * CP_BLOCK, CP_BLOCK))
			FC.img[cp_addr(i) + 4000] ^= 1;
	CHECK(!dm32_cps_write(W, B) && !over() && C.changed && strstr(C.why, "has changed") && FC.begins == 1);
	CHECK(!dm32_cps_read(B, true) && over());
	// ... it is locked, still busy with an earlier write, its memory fails: nothing in it has changed
	FC.locked = true;
	edit(W, B, 3);
	CHECK(!dm32_cps_write(W, B) && !over() && strstr(C.why, "can't be written") && has(B));
	FC.locked = false;
	FC.waiting = true;
	CHECK(!dm32_cps_write(W, B) && !over() && strstr(C.why, "earlier write") && has(B));
	FC.waiting = false;
	FC.bad_end = 2;
	CHECK(!dm32_cps_write(W, B) && !over() && strstr(C.why, "couldn't be written") && has(B) && FC.aborts == 1);
	// it takes its time to put it in; and says that it couldn't finish
	FC.slow = 100;
	CHECK(!dm32_cps_write(W, B) && over() && has(W) && !FC.slow);
	memcpy(B, W, CP_SIZE);
	edit(W, B, 3);
	FC.cut = true;
	CHECK(!dm32_cps_write(W, B) && !over() && C.in && strstr(C.why, "next switched on"));
	FC.cut = false;
	FC.state = 0;
	// stopped, before it is with the radio whole; a reading too
	CHECK(!dm32_cps_write(W, B));
	for (int i = 0; i < 100000 && FC.state != 2; i++)
		dm32_step();
	dm32_cps_stop();
	CHECK(!over() && !strcmp(C.why, "Stopped") && has(B) && FC.aborts == 2);
	CHECK(!dm32_cps_read(A, false));
	for (int i = FC.sums; FC.sums < i + 5;)
		dm32_step();
	dm32_cps_stop();
	CHECK(!over() && !strcmp(C.why, "Stopped") && !dm32_cps_read(A, false) && over() && has(A));
	// a radio with no room to take it first: block by block
	FC.no_staging = true;
	CHECK(!dm32_cps_write(W, B) && over() && has(W) && FC.mode == 0);
	FC.no_staging = false;
	// another block of its own has the VFO in it: that it has been turned since is no fault
	memcpy(B, W, CP_SIZE);
	memcpy(K, B, CP_SIZE);
	K[cp_at(0x7600)] ^= 0x55;
	int c = FC.commits;
	CHECK(!dm32_cps_write(K, B));
	for (int i = 0; i < 100000 && (FC.commits == c || FC.state != 4); i++)
		dm32_step();
	FC.img[0x7590] ^= 3;
	CHECK(over());
	// ... and that anything else is, is
	memcpy(B, K, CP_SIZE);
	B[cp_at(0x7590)] ^= 3;
	edit(W, B, 0);
	CHECK(!dm32_cps_write(W, B));
	c = FC.commits;
	for (int i = 0; i < 100000 && (FC.commits == c || FC.state != 4); i++)
		dm32_step();
	for (int i = 0; i < CP_BLOCKS; i++)
		if (memcmp(W + (uint32_t)i * CP_BLOCK, B + (uint32_t)i * CP_BLOCK, CP_BLOCK))
			FC.img[cp_addr(i) + 3000] ^= 1;
	CHECK(!over() && strstr(C.why, "doesn't have it as it was written"));

	// everything else, any bytes, there and back
	for (int k = 0; k < 6; k++) {
		CHECK(!dm32_cps_read(B, true) && over());
		memcpy(W, B, CP_SIZE);
		for (int i = 0; i < CP_BLOCKS; i++)
			for (uint32_t x = 0; x < CP_BLOCK; x++)
				W[(uint32_t)i * CP_BLOCK + x] = (uint8_t)(k == 1 ? 0xFF : i % 3 == k % 3 ? rnd(256) : i % 3 ? x / 24 : W[(uint32_t)i * CP_BLOCK + x]);
		CHECK(!dm32_cps_write(W, B) && over() && has(W));
	}
}

static void test_faults(void)
{
	// answers that are lost, spoilt, or say busy, all the way
	for (int k = 0; k < 60; k++) {
		ready();
		CHECK(!dm32_cps_read(A, false) && over());
		edit(W, A, (int)rnd(6));
		memcpy(K, FC.img + 0x3000, 4096);
		CHECK(!dm32_cps_write(W, A));
		for (int i = 0; i < 40000; i++) {
			dm32_cps(&C);
			if (C.state > CPJ_GOES)
				break;
			if (rnd(k < 30 ? 25 : 9) == 0)
				*(rnd(3) == 0 ? &FK.drop : rnd(2) ? &FK.garble : &FK.busy) = 1;
			const uint32_t w = dm32_step();
			FK.ms += w < 1 ? 1 : w > 20 ? 20 : w;
		}
		CHECK(C.state > CPJ_GOES && (C.state == CPJ_DONE ? has(W) : has(A) || has(W)));
		if (k < 30)
			CHECK(C.state == CPJ_DONE);
		FK.drop = FK.garble = FK.busy = 0;
		run(12000);
		CHECK(!dm32_cps_read(B, true) && over() && has(B));
	}
	// the cable is pulled out after each of its requests, one after another
	int all = 0, sure = 0;
	for (int at = 1; at < 400 && !all; at++) {
		ready();
		CHECK(!dm32_cps_read(A, false) && over());
		edit(W, A, 1);
		asks = 0;
		pull_at = at;
		FC.slow = 3;
		CHECK(!dm32_cps_write(W, A));
		const bool ok = over();
		if (ok)
			all = at;
		else
			CHECK(!plugged && strstr(C.why, "went away") && (C.in ? FC.state == 3 || has(W) || strstr(C.why, "or none") : has(A)));
		for (int i = 0; i < 9 && FC.state == 3; i++) {	// (the radio goes on by itself)
			uint8_t q = 8, r[16];
			fake_cps(&q, 1, r);
		}
		CHECK(has(A) || has(W));
		CHECK(ok || C.in || has(A));
		sure += C.in && has(W);
		plugged = true;
		pull_at = 0;
		run(14000);
		CHECK(!dm32_cps_read(B, true) && over() && has(B));
		edit(W, B, 2);
		CHECK(!dm32_cps_write(W, B) && over() && has(W));
	}
	CHECK(all > 20 && sure >= 3);
	// a firmware with everything there is in it: the list of that is long, and this near its end
	ready();
	for (int i = 0; i < 42; i++)
		snprintf(FK.features + strlen(FK.features), sizeof(FK.features) - strlen(FK.features), "SOME_OTHER%d,", i);
	snprintf(FK.features + strlen(FK.features), sizeof(FK.features) - strlen(FK.features), "HOSTLINK");
	{
		char *at = strstr(FK.features, "CPS_FAST,");
		memmove(at, at + 9, strlen(at + 9) + 1);
		snprintf(FK.features + strlen(FK.features), sizeof(FK.features) - strlen(FK.features), ",CPS_FAST");
	}
	CHECK(strlen(FK.features) > 600);
	plugged = false;
	run(1000);
	plugged = true;
	run(4000);
	CHECK(dm32_cps_can() && !dm32_cps_read(A, false) && over());
	// ... and one that hasn't got it
	ready();
	char *f = strstr(FK.features, "CPS_FAST,");
	CHECK(f != NULL);
	if (f)
		memmove(f, f + 9, strlen(f + 9) + 1);
	plugged = false;
	run(1000);
	plugged = true;
	run(4000);
	CHECK(!dm32_cps_can() && strstr(dm32_cps_read(A, false), "update Tropo"));
}

// ---- The radio's own code -------------------------------------------------------------------------------------------------------
static int to_sim, from_sim;
static int by_sim(const uint8_t *q, int n, uint8_t *r)
{
	static uint8_t seq, f[DL_FRAME_MAX], in[4096];
	static int have;
	const int k = dl_frame(f, DL_CODEPLUG, ++seq, q, n);
	if (write(to_sim, f, (size_t)k) != k)
		return -1;
	have = 0;
	for (;;) {
		struct pollfd p = { from_sim, POLLIN, 0 };
		if (poll(&p, 1, 3000) < 1)
			return -1;
		const ssize_t got = read(from_sim, in + have, sizeof(in) - (size_t)have);
		if (got <= 0)
			return -1;
		have += (int)got;
		while (have >= 2 && (in[0] != 0xA5 || in[1] != 0x5A))
			memmove(in, in + 1, (size_t)--have);
		const int len = have >= 6 ? in[4] | in[5] << 8 : 0;
		if (have >= 8 && have >= 8 + len) {
			CHECK(in[2] == (DL_CODEPLUG | 0x80) && in[3] == seq && dl_crc16(in + 2, (size_t)(4 + len)) == (in[6 + len] | in[7 + len] << 8));
			memcpy(r, in + 6, (size_t)len);
			return len;
		}
	}
}
static void test_real(const char *path)
{
	int in[2], out[2];
	if (pipe(in) || pipe(out))
		return;
	const pid_t pid = fork();
	if (!pid) {
		dup2(in[0], 0);
		dup2(out[1], 1);
		close(in[1]);
		close(out[0]);
		execl(path, path, "--populate", (char *)NULL);
		_exit(127);
	}
	close(in[0]);
	close(out[1]);
	to_sim = in[1];
	from_sim = out[0];
	signal(SIGPIPE, SIG_IGN);
	ready();
	fake_cps_by = by_sim;
	cp_radio_t r;
	cp_chan_t c;
	CHECK(!dm32_cps_read(A, false) && over());
	cp_radio(A, &r);
	CHECK(r.channels == 40 && cp_chan(A, 3, &c) && !strcmp(c.name, "Sim 3") && c.rx == 446037500 && !c.dmr && cp_chan(A, 2, &c) && c.dmr);
	printf("the radio's own code: \"%s\" %u, %d channels, %d zones, %d contacts, %d lists\n", r.name, (unsigned)r.id, r.channels, r.zones, r.contacts, r.lists);
	for (int k = 0; k < 40; k++) {		// edits, and what it gives back after each
		edit(W, A, (int)rnd(20));
		cp_chan_delete(W, 1 + (int)rnd(40));
		cp_zone_put(W, (int)rnd(CP_ZONES), &(cp_zone_t){ "Of three", { 2, 3, 4 }, 3 });
		cp_contact_put(W, 1 + (int)rnd(CP_CONTACTS), &(cp_contact_t){ "Somebody", 5300000 + rnd(9999), CPC_PRIVATE, 0 });
		CHECK(!dm32_cps_write(W, A) && over() && C.of > 0);
		if (C.state != CPJ_DONE)
			printf("%s\n", C.why);
		memset(B, 0xAA, CP_SIZE);
		CHECK(!dm32_cps_read(B, false) && over() && !memcmp(B, W, CP_SIZE));
		memcpy(A, B, CP_SIZE);
	}
	for (int i = 0; i < CP_BLOCKS; i++)	// and all of it another: any bytes, but for its settings, which it looks at first
		if (i != CP_SETTINGS)
			for (uint32_t x = 0; x < CP_BLOCK; x++)
				W[(uint32_t)i * CP_BLOCK + x] = (uint8_t)(i % 2 ? rnd(256) : x);
	CHECK(!dm32_cps_write(W, A) && over());
	CHECK(!dm32_cps_read(B, false) && over() && cp_same(B, W));
	close(to_sim);
	close(from_sim);
	waitpid(pid, NULL, 0);
	fake_cps_by = NULL;
}

int main(int argc, char **argv)
{
	test_records();
	test_merge();
	test_cable();
	test_faults();
	if (argc > 1)
		test_real(argv[1]);
	printf("codeplug: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
