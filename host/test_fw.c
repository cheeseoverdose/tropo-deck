// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo put on the DM-32UV down its cable (dm32_fw.c), against a made-up radio (fake_stub.c) that keeps count of what is written where:
// frames lost and spoilt, the cable out at either end after any request, the P4 switched off in the middle and gone on with, a memory
// that doesn't keep what it is given, a radio on the air. Whatever happens, what starts the radio and its codec are as they were, and a
// radio of which nothing has been written runs what it ran. And in its update mode (dm32_boot.c), with somebody at its keys. With "--talk"
// or "--talk-keys" it is only the P4's end of the cable, on its standard input and output, for RadioFoundry's own simulated radio, or
// loader, at the other end
#include "dm32.h"
#include "dm32_own.h"
#include "cplug.h"
#include "hrcodec.h"
#include "fake_dm32.h"
#include "fake_stub.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 40) printf("FAILED test_fw.c:%d: %s\n", __LINE__, #x); } } while (0)
static uint32_t seed = 815;
static uint32_t rnd(uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

static uint8_t A[0xDC000 + 4096], B[0xDC000];
static bool plugged = true;
static int port_read(void *c, uint8_t *b, int max, uint32_t wait)
{
	(void)c;
	const int n = fake_take(b, max);
	if (!n)
		FK.ms += wait ? wait : 1;
	return n;
}
static bool port_write(void *c, const uint8_t *b, int n)
{
	(void)c;
	if (plugged)
		fake_feed(b, n);
	FK.ms += (uint32_t)n / 11u;
	return plugged;
}
static void port_drop(void *c) { (void)c; fake_drop(); }
static uint32_t port_ms(void) { return FK.ms; }
static int cable(char *chip, size_t n) { snprintf(chip, n, "CH340"); return plugged ? DMC_SERIAL : DMC_NONE; }
static uint32_t utc(void) { return 851000000u + FK.ms / 1000u; }
static dm_fw_t F;
static dm_view_t V;
static int stages;				// a bit for each stage that has been seen
static void step(void)
{
	const uint32_t w = dm32_step();
	FK.ms += w < 1 ? 1 : w > 20 ? 20 : w;
	dm32_fw(&F);
	stages |= 1 << F.stage;
}
static void run(uint32_t ms)
{
	for (const uint32_t end = FK.ms + ms; (int32_t)(FK.ms - end) < 0;)
		step();
	dm32_view(&V);
}
static bool over(uint32_t most)			// until it is: whether it was within that long
{
	const uint32_t end = FK.ms + most;
	while (dm32_fw_going() && (int32_t)(FK.ms - end) < 0)
		step();
	dm32_view(&V);
	return !dm32_fw_going();
}
static const dm_hw_t hw = { { port_read, port_write, port_drop, port_ms, NULL, NULL }, cable, utc, NULL, NULL, NULL };
static void ready(void)
{
	fake_reset();
	plugged = true;
	stages = 0;
	dm32_init(&hw);
	dm32_fw_look(false);
	run(10);
	dm32_want(true);
	run(4000);
	CHECK(V.state == DM_READY && !dm32_fw_can());
}
static bool has(const uint8_t *img, uint32_t n) { return !memcmp(FS.flash + FS_APP, img, n); }

// ---- As it should go ---------------------------------------------------------------------------------------------------------------
static void test_plain(void)
{
	static const uint32_t sizes[] = { 0x10000, 517000, 0xDC000, 4096 * 30 + 1, 4096 * 31 - 1 };
	for (int t = 0; t < 5; t++) {
		ready();
		fake_stub_image(A, sizes[t], "1234abcd", 9u + (uint32_t)t);
		CHECK(!dm32_fw_install(A, sizes[t], "1234abcd"));
		CHECK(dm32_fw_going() && dm32_fw_install(A, sizes[t], "1234abcd") != NULL);
		CHECK(over(400000) && F.stage == DMFW_DONE && F.left == DMFL_SAME && !F.why[0] && !F.waits && !strcmp(F.git, "1234abcd"));
		CHECK(has(A, sizes[t]) && fake_stub_whole() && !FS.wrong && !FS.hasty && FS.starts == 1 && FS.entered == 1);
		CHECK(FS.writes + F.same == (int)((sizes[t] + 4095) / 4096) && F.same <= 3);	// (where both are empty they are the same)
		CHECK((stages & 0x7E) == 0x7E);
		CHECK(V.state == DM_READY && !strcmp(V.firmware, "1234abcd"));
		if (t == 1)
			printf("firmware: %d pieces of 4 KB in %u s of the radio's time\n", FS.writes, (unsigned)((FK.ms - 758000u) / 1000u));
		// the same once more: there is nothing to write
		const int w = FS.writes;
		CHECK(!dm32_fw_install(A, sizes[t], "1234abcd") && over(60000) && F.stage == DMFW_DONE && FS.writes == w && F.same == (sizes[t] + 4095) / 4096);
		// ... and one that differs in a few places: only those
		memcpy(B, A, sizes[t]);
		for (int i = 0; i < 5; i++)
			B[0x1000 + rnd(sizes[t] - 0x1000)] ^= 0x55;
		CHECK(!dm32_fw_install(B, sizes[t], "") && over(200000) && FS.writes <= w + 5 && FS.writes > w && has(B, sizes[t]) && fake_stub_whole() && !FS.wrong && !FS.hasty);
		CHECK(F.stage == DMFW_DONE && F.left == DMFL_GONE && FS.dead);	// (it doesn't start: its own sum isn't right any more)
	}
}
static void test_refused(void)
{
	ready();
	CHECK(dm32_fw_install(A, 1000, "") && dm32_fw_install(A, FS_CODEC - FS_APP + 1, "") && !dm32_fw_going());
	memset(B, 0xFF, 0x20000);
	CHECK(dm32_fw_install(B, 0x20000, "") != NULL && !dm32_fw_going());
	CHECK(dm32_fw_restart() != NULL);
	fake_stub_image(A, 0x20000, "1234abcd", 9);
	// a Tropo that can't be left; no room; a radio of another kind; none; the port off
	FS.none = true;
	CHECK(!dm32_fw_install(A, 0x20000, "1234abcd") && over(20000) && F.stage == DMFW_FAILED && F.left == DMFL_SAME && strstr(F.why, "update mode") && !FS.entered);
	ready();
	FS.room = 4096;
	CHECK(!dm32_fw_install(A, 0x20000, "1234abcd") && over(20000) && F.left == DMFL_SAME && strstr(F.why, "no room"));
	ready();
	FS.load = 0x2F000;			// it would copy itself over itself
	CHECK(!dm32_fw_install(A, 0x20000, "1234abcd") && over(20000) && F.left == DMFL_SAME && strstr(F.why, "no room"));
	ready();
	FS.load = 0x30000;
	CHECK(!dm32_fw_install(A, 0x20000, "1234abcd") && over(200000) && F.stage == DMFW_DONE);
	fake_reset();
	snprintf(FK.board, sizeof(FK.board), "DM-1801 Pro");
	dm32_init(&hw);
	dm32_want(true);
	run(4000);
	CHECK(V.state == DM_READY && dm32_fw_can() && strstr(dm32_fw_can(), "DM-1801 Pro") && dm32_fw_install(A, 0x20000, "1234abcd"));
	ready();
	FK.on = false;
	run(20000);
	CHECK(dm32_fw_can() && dm32_fw_install(A, 0x20000, "1234abcd"));
	ready();
	dm32_want(false);
	run(1000);
	CHECK(dm32_fw_can() && strstr(dm32_fw_can(), "off"));
	// what answers isn't a DM-32UV's memory, or none, or something that starts another way: it is started again as it was
	for (int t = 0; t < 3; t++) {
		ready();
		if (t < 2)
			FS.id = t ? 1 : 0xFF;
		uint8_t was[4];
		fake_stub_whole();
		memcpy(was, FS.flash + FS_APP, 4);
		if (t == 2)
			memcpy(FS.flash + FS_APP, "\x2C\x11\x01\xC0", 4);
		CHECK(!dm32_fw_install(A, 0x20000, "1234abcd"));
		if (t == 2) {
			for (int i = 0; i < 100000 && F.stage != DMFW_RESTART; i++)
				step();
			memcpy(FS.flash + FS_APP, was, 4);
		}
		CHECK(over(100000) && F.stage == DMFW_FAILED && F.left == DMFL_SAME && !FS.writes && FS.starts == 1);
		CHECK(V.state == DM_READY && !strcmp(V.firmware, "bde55720"));
	}
	// its timer runs at another pace
	ready();
	FS.hz_off = 12;				// (by one part in a hundred: that is only this side's clock)
	CHECK(!dm32_fw_install(A, 0x20000, "1234abcd") && over(200000) && F.stage == DMFW_DONE && !FS.wrong && !FS.hasty);
	// a cable that sends everything back
	ready();
	CHECK(!dm32_fw_install(A, 0x20000, "1234abcd"));
	for (int i = 0; i < 100000 && !FS.in; i++)
		step();
	FS.echo = true;
	CHECK(over(100000) && F.stage == DMFW_FAILED && strstr(F.why, "another") && !FS.writes && !strcmp(V.firmware, "bde55720"));
	// it comes back with something else than it was given
	ready();
	CHECK(!dm32_fw_install(A, 0x20000, "99999999") && over(200000) && F.stage == DMFW_FAILED && F.left == DMFL_OTHER && strstr(F.why, "1234abcd") && has(A, 0x20000));
}
// The codec's place behind Tropo, out of its maker's firmware file (hrcodec.c)
static void test_place(void)
{
	static uint8_t s[HRC_MOST], was[HRC_MOST], f[HRC_FILE_MOST];
	uint32_t size, n;
	unsigned tag;
	CHECK(hrc_files() == 13 && !hrc_file(13) && !hrc_file(-1));
	for (int i = 0; i < hrc_files(); i++) {
		const uint8_t *const made = fake_maker_file(hrc_file(i)->tag, 3u + (uint32_t)i, &size);
		memcpy(f, made, size);
		const hrc_file_t *const g = hrc_known(f, size);	// (made up as it is, it is only known because the test says so)
		CHECK(g && g == hrc_also && g->tag == hrc_file(i)->tag && size > 860000 && size < 900000);
		if (!g)
			continue;
		const uint32_t k = hrc_make(g, f, s);
		CHECK(k == (g->code_n == 0x140DC ? 94432u : 95748u) && !memcmp(s + 128, f + g->code_at - 0x0300C000u + 256, g->code_n));
		CHECK(hrc_right(s, k, &n, &tag) && n == k && tag == g->tag);
		CHECK(hrc_right(s, HRC_MOST, &n, &tag) && n == k);	// (whatever is behind it)
		CHECK(!hrc_right(s, k - 1, &n, &tag) && !hrc_right(s, 100, &n, &tag));
		memcpy(was, s, k);
		for (int t = 0; t < 60; t++) {		// one bit of what is run
			s[128 + rnd(g->code_n)] ^= (uint8_t)(1u << rnd(8));
			CHECK(!hrc_right(s, k, &n, &tag));
			memcpy(s, was, k);
			s[k - 1 - rnd(12 + g->tables_n)] ^= (uint8_t)(1u << rnd(8));
			CHECK(!hrc_right(s, k, &n, &tag));
			memcpy(s, was, k);
			memset(s + rnd(k - 64), (int)rnd(256), 64);
			CHECK(!hrc_right(s, k, &n, &tag) || !memcmp(s, was, k) || (!memcmp(s + 128, was + 128, k - 128)));	// (the empty rest of its head)
			memcpy(s, was, k);
		}
		f[rnd(size)] ^= 1;
		CHECK(!hrc_known(f, size) && !hrc_known(f, size - 1));
		f[0] = 'X';
		CHECK(!hrc_known(f, size));
	}
	hrc_also = NULL;
}
// The radio's codec is read out of it once, before anything is written
static void test_codec(void)
{
	uint32_t n, check = 0;
	const uint8_t *c;
	fake_stub_image(A, 0x20000, "1234abcd", 9);
	dm32_fw_codec_known(0);
	dm32_fw_codec_taken();
	for (int t = 0; t < 30; t++) {
		ready();
		FS.lost = t ? (int)rnd(60) : 0;
		FS.spoilt = t ? (int)rnd(60) : 0;
		CHECK(!strcmp(V.codec, "dm32-049"));
		CHECK(!dm32_fw_install(A, 0x20000, "1234abcd") && over(900000) && F.stage == DMFW_DONE && has(A, 0x20000));
		c = dm32_fw_codec(&n);
		CHECK((c && n == 95748 && !memcmp(c, FS.flash + FS_CODEC, n)) || t);	// (one that was hurt on the way three times isn't kept)
		if (!t) {
			CHECK((stages & 1 << DMFW_CODEC) != 0);
			check = dl_u32(FS.flash + FS_CODEC + 64);
		}
		if (c)
			CHECK(n == 95748 && !memcmp(c, FS.flash + FS_CODEC, n));
		dm32_fw_codec_taken();
		CHECK(!dm32_fw_codec(&n) && !n);
	}
	// the one that is known isn't read again; one that isn't taken stays; there may be none
	ready();
	dm32_fw_codec_known(check);
	CHECK(!dm32_fw_install(A, 0x20000, "1234abcd") && over(300000) && F.stage == DMFW_DONE && !dm32_fw_codec(&n) && !(stages & 1 << DMFW_CODEC));
	dm32_fw_codec_known(check ^ 1);
	stages = 0;
	CHECK(!dm32_fw_install(A, 0x20000, "1234abcd") && over(300000) && F.stage == DMFW_DONE && dm32_fw_codec(&n) && (stages & 1 << DMFW_CODEC));
	stages = 0;
	CHECK(!dm32_fw_install(A, 0x20000, "1234abcd") && over(300000) && F.stage == DMFW_DONE && dm32_fw_codec(&n) && !(stages & 1 << DMFW_CODEC));
	dm32_fw_codec_taken();
	ready();
	fake_stub_whole();
	memset(FS.flash + FS_CODEC, 0xFF, 4096);
	FK.on = false;
	run(8000);
	FK.on = true;
	run(4000);
	CHECK(V.state == DM_READY && !V.codec[0]);
	CHECK(!dm32_fw_install(A, 0x20000, "1234abcd") && over(300000) && F.stage == DMFW_DONE && !dm32_fw_codec(&n));
	dm32_fw_codec_known(0);
	// the cable is pulled out while it is being read, or it is stopped then: nothing has been written yet
	for (int t = 0; t < 24; t++) {
		dm32_fw_codec_taken();
		ready();
		CHECK(!dm32_fw_install(A, 0x20000, "1234abcd"));
		const int where = (int)rnd(90);
		while (dm32_fw_going() && !(F.stage == DMFW_CODEC && F.done >= where))
			step();
		CHECK(F.stage == DMFW_CODEC && !FS.writes);
		if (t % 3 == 0) {
			dm32_fw_stop();
			CHECK(over(60000) && F.stage == DMFW_FAILED && F.left == DMFL_SAME && strstr(F.why, "Stopped") && !FS.writes && !strcmp(V.firmware, "bde55720") && !dm32_fw_codec(&n));
			continue;
		}
		plugged = t % 3 == 1;
		FS.deaf = t % 3 == 2;
		run(1000 + rnd(40000));
		plugged = true;
		FS.deaf = false;
		CHECK(over(300000) && F.stage == DMFW_DONE && has(A, 0x20000));
		c = dm32_fw_codec(&n);
		CHECK(c && n == 95748 && !memcmp(c, FS.flash + FS_CODEC, n));
	}
	dm32_fw_codec_taken();
}
// Somebody wants it to stop: until it is being written it does, and the radio is as it was
static void test_stop(void)
{
	fake_stub_image(A, 0x30000, "1234abcd", 9);
	for (int t = 0; t < 60; t++) {
		ready();
		CHECK(!dm32_fw_install(A, 0x30000, "1234abcd"));
		dm32_fw(&F);
		for (int i = (int)rnd(170); i > 0 && F.stage < DMFW_WRITE; i--)
			step();
		const int stage = F.stage;
		dm32_fw_stop();
		CHECK(over(200000));
		if (stage < DMFW_WRITE && !FS.writes)
			CHECK(F.stage == DMFW_FAILED && F.left == DMFL_SAME && strstr(F.why, "Stopped") && !strcmp(V.firmware, "bde55720"));
		else
			CHECK(F.stage == DMFW_DONE && has(A, 0x30000));
		CHECK(V.state == DM_READY && fake_stub_whole() && !FS.wrong && !FS.hasty);
	}
	// it is on the air as it is asked to make way: once it is done. Or always
	ready();
	FS.busy = 20;
	CHECK(!dm32_fw_install(A, 0x30000, "1234abcd") && over(200000) && F.stage == DMFW_DONE);
	ready();
	FS.busy = 100000;
	CHECK(!dm32_fw_install(A, 0x30000, "1234abcd") && over(300000) && F.stage == DMFW_FAILED && F.left == DMFL_SAME && strstr(F.why, "on the air") && !FS.entered);
	FS.busy = 0;
	run(5000);
	CHECK(V.state == DM_READY && !strcmp(V.firmware, "bde55720"));
	// ... or it goes on the air just then, and stays what it was: once more
	ready();
	FS.drops = true;
	CHECK(!dm32_fw_install(A, 0x30000, "1234abcd") && over(300000) && F.stage == DMFW_DONE && FS.entered == 1);
}

// ---- A bad cable ----------------------------------------------------------------------------------------------------------------------
static void test_losses(void)
{
	int done = 0;
	for (int t = 0; t < 120; t++) {
		ready();
		const uint32_t n = 0x10000 + rnd(0x30000);
		fake_stub_image(A, n, "1234abcd", 100u + (uint32_t)t);
		FS.lost = (int)rnd(t % 3 ? 60 : 300);
		FS.spoilt = (int)rnd(t % 3 ? 60 : 300);
		FS.bad_writes = rnd(3) ? 0 : (int)rnd(3);
		CHECK(!dm32_fw_install(A, n, "1234abcd"));
		CHECK(over(3000000));
		CHECK(!FS.wrong && !FS.hasty && fake_stub_whole());
		if (F.stage == DMFW_DONE) {
			done++;
			CHECK(has(A, n) && (F.left == DMFL_GONE || !strcmp(V.firmware, "1234abcd")));
		} else {			// (it may have been too bad)
			CHECK(FS.lost + FS.spoilt > 300 || F.left == DMFL_GONE);
		}
	}
	printf("firmware: %d of 120 installed over cables that lose or spoil up to 300 frames in 1000, each\n", done);
	CHECK(done > 110);
	// a memory that doesn't keep it: nothing else can be done but to say so. It waits, and can be gone on with
	ready();
	fake_stub_image(A, 0x30000, "1234abcd", 9);
	FS.bad_writes = 1000;
	CHECK(!dm32_fw_install(A, 0x30000, "1234abcd") && over(300000) && F.stage == DMFW_FAILED && F.left == DMFL_WAITS && F.waits && strstr(F.why, "keep"));
	FS.bad_writes = 0;
	CHECK(!dm32_fw_can() && !dm32_fw_install(A, 0x30000, "1234abcd") && over(300000) && F.stage == DMFW_DONE && has(A, 0x30000));
	for (int st = 0x0B; st < 0x10; st++) {
		ready();
		FS.no = (uint8_t)st;
		CHECK(!dm32_fw_install(A, 0x30000, "1234abcd") && over(300000) && F.stage == DMFW_FAILED && F.left == DMFL_WAITS && F.waits);
		CHECK(st != 0x0F || strstr(F.why, "locked"));
		FS.no = 0;
		CHECK(!dm32_fw_install(A, 0x30000, "1234abcd") && over(300000) && F.stage == DMFW_DONE);
	}
}

// ---- Pulled out, and switched off --------------------------------------------------------------------------------------------------------
static int asks, at_ask, how;
static void asked(uint8_t op, uint32_t at)
{
	(void)op;
	(void)at;
	if (++asks != at_ask)
		return;
	if (how == 0)
		plugged = false;		// at the P4's end
	else if (how == 1)
		FS.deaf = true;			// at the radio's
}
static void test_pulled(void)
{
	const uint32_t n = 0x18000;
	fake_stub_image(A, n, "1234abcd", 9);
	int most = 0, waited = 0;
	for (int a = 1; a < 90; a++)
		for (int h = 0; h < 4; h++) {	// at either end, for a moment or for good
			ready();
			asks = 0;
			at_ask = a;
			how = h & 1;
			FS.asked = asked;
			CHECK(!dm32_fw_install(A, n, "1234abcd"));
			for (int i = 0; i < 400000 && dm32_fw_going() && plugged && !FS.deaf; i++)
				step();
			if (asks < a)
				break;
			most = a;
			const bool wrote = FS.writes > 0;
			if (h < 2) {			// back in after half a minute: it goes on by itself
				run(30000);
				CHECK(dm32_fw_going() || F.stage == DMFW_FAILED);
				plugged = true;
				FS.deaf = false;
				CHECK(over(400000));
				CHECK(!FS.wrong && !FS.hasty && fake_stub_whole());
				if (F.stage != DMFW_DONE) {
					CHECK(!wrote || F.waits || F.left == DMFL_GONE);
					dm32_fw_look(true);
					run(20000);
					if (F.waits)
						CHECK(!dm32_fw_install(A, n, "1234abcd") && over(300000) && F.stage == DMFW_DONE);
				}
				CHECK(FS.starts && (F.stage != DMFW_DONE || has(A, n)));
				continue;
			}
			// ... or not until it was given up; and the P4 has been switched off since
			CHECK(over(600000) && (F.stage == DMFW_FAILED || (F.stage == DMFW_DONE && F.left == DMFL_GONE && has(A, n))));
			CHECK(F.left != DMFL_SAME || !wrote);
			CHECK(F.left == DMFL_GONE || F.left == DMFL_WAITS || F.left == DMFL_SAME);
			plugged = true;
			FS.deaf = false;
			dm32_init(&hw);
			dm32_want(true);
			dm32_fw_look(true);
			run(20000);
			dm32_fw(&F);
			CHECK(F.waits == FS.in);
			if (F.waits) {
				waited++;
				CHECK(V.state != DM_READY && !dm32_fw_can());
				run(60000);		// (and waits)
				CHECK(F.waits && FS.in);
				if (!wrote && a & 1) {	// nothing had been written: it is started as it is
					CHECK(!dm32_fw_restart() && dm32_fw_restart() && over(100000) && F.stage == DMFW_NONE);
					CHECK(V.state == DM_READY && !strcmp(V.firmware, "bde55720") && !F.waits);
				}
				if (FS.in || !strcmp(V.firmware, "bde55720"))
					CHECK(!dm32_fw_install(A, n, "1234abcd") && over(400000) && F.stage == DMFW_DONE);
				CHECK(has(A, n) && !F.waits && V.state == DM_READY && !strcmp(V.firmware, "1234abcd"));
			}
			CHECK(!FS.wrong && !FS.hasty && fake_stub_whole());
		}
	printf("firmware: the cable pulled out at each of %d requests, at either end; %d radios waited, and all were gone on with\n", most, waited);
	CHECK(most > 40 && waited > 40);
	// the word that starts it again is lost; it never comes back; it comes back dark
	ready();
	CHECK(!dm32_fw_install(A, n, "1234abcd"));
	for (int i = 0; i < 400000 && F.stage != DMFW_RESTART; i++)
		step();
	for (int i = 0; i < 6; i++)
		step();
	FS.deaf = true;
	run(3000);
	FS.deaf = false;
	CHECK(over(100000) && F.stage == DMFW_DONE);
	ready();
	FS.dark = true;
	CHECK(!dm32_fw_install(A, n, "1234abcd") && over(300000) && F.stage == DMFW_DONE && F.left == DMFL_GONE && !F.waits && strstr(F.why, "doesn't answer yet"));
	// the port is switched off in the middle, and on again
	ready();
	CHECK(!dm32_fw_install(A, n, "1234abcd"));
	for (int i = 0; i < 400000 && F.stage != DMFW_WRITE; i++)
		step();
	dm32_want(false);
	run(20000);
	CHECK(dm32_fw_going() && F.quiet);
	dm32_want(true);
	CHECK(over(300000) && F.stage == DMFW_DONE && has(A, n));
}

// ---- In its update mode: its maker's loader ---------------------------------------------------------------------------------------------
static uint8_t C[DM_FW_MOST];
static uint32_t with_codec(uint32_t app, const char *git, uint32_t s)	// a build and a codec behind it, as they go in together: how long that is
{
	memset(C, 0xFF, sizeof(C));
	fake_stub_image(C, app, git, s);
	return DM_FW_CODEC + fake_codec(C + DM_FW_CODEC, 47, s);
}
static int switched;
static int deaf_at = -1;			// the cable comes out at the P4's end before the so manieth thing it is told
static int heard_;
static void hears(int st, uint32_t block)
{
	(void)st;
	(void)block;
	if (heard_++ == deaf_at)
		plugged = false;
}
// Somebody does what the page says: switches it off, and on with the keys held, and again whenever that has to be
static int again = -1;				// what it has been asked for already; when it is switched on, and the cable put back in
static uint32_t at, in;
static const char *update(const uint8_t *img, uint32_t n, const char *git)
{
	again = -1;
	at = in = 0;
	return dm32_fw_update(img, n, git);
}
static bool updated(uint32_t most)
{
	const uint32_t end = FK.ms + most;
	while (dm32_fw_going() && (int32_t)(FK.ms - end) < 0) {
		step();
		if (!plugged && !in)
			in = FK.ms + 1000u + rnd(8000);
		if (!plugged && (int32_t)(FK.ms - in) >= 0) {
			plugged = true;
			in = 0;
		}
		if (F.stage == DMFW_KEYS && F.done != again) {
			again = F.done;
			FK.on = FS.loader = false;
			at = FK.ms + 2000u + rnd(6000);
		}
		if (at && plugged && (int32_t)(FK.ms - at) >= 0) {
			at = 0;
			fake_loader_on();
			switched++;
		}
	}
	dm32_view(&V);
	return !dm32_fw_going();
}
static void test_update(void)
{
	uint32_t n = with_codec(517000, "1234abcd", 9), t0;
	// a radio that runs a Tropo, one that is dark, and one that is only switched on later: it goes in whole, and starts
	for (int t = 0; t < 3; t++) {
		ready();
		if (t) {
			FK.on = false;
			run(20000);
			CHECK(V.state != DM_READY && dm32_fw_can());
		}
		switched = 0;
		t0 = FK.ms;
		CHECK(!update(C, n, "1234abcd") && dm32_fw_going() && update(C, n, "1234abcd"));
		run(300);
		CHECK(F.stage == DMFW_KEYS && !F.done && V.state != DM_READY);
		CHECK(updated(400000) && F.stage == DMFW_DONE && F.left == DMFL_SAME && !F.why[0] && !strcmp(F.git, "1234abcd"));
		CHECK(has(C, n) && fake_loader_whole() && FS.wiped == 1 && FS.starts == 1 && !FS.naks && FS.blocks == (int)((n + 1023) / 1024) && switched == 1);
		CHECK((stages & 1 << DMFW_WIPE) && (stages & 1 << DMFW_WRITE) && (stages & 1 << DMFW_RESTART) && V.state == DM_READY && !strcmp(V.firmware, "1234abcd"));
		for (uint32_t i = FS_APP + n; i < FS_APP + (n + 1023) / 1024 * 1024; i++)
			CHECK(!FS.flash[i]);
		if (!t)
			printf("firmware: in its update mode %d blocks of 1 KB in %u s of the radio's time\n", FS.blocks, (unsigned)((FK.ms - t0) / 1000u));
	}
	// it says late that it is there, again and again
	for (int t = 1; t < 9; t++) {
		ready();
		FS.knocks = t;
		CHECK(!update(C, n, "1234abcd") && updated(400000) && F.stage == DMFW_DONE && has(C, n) && FS.wiped == 1);
	}
	// what isn't to go in; no cable; the port off
	ready();
	CHECK(update(C, 517000, "1234abcd") && strstr(update(C, 517000, "1234abcd"), "codec") && update(C, DM_FW_MOST + 1, ""));
	C[DM_FW_CODEC] ^= 1;
	CHECK(update(C, n, "1234abcd") && !dm32_fw_going());
	C[DM_FW_CODEC] ^= 1;
	memset(B, 0xFF, 64);
	CHECK(update(B, n, "") && !dm32_fw_going());
	plugged = false;
	run(1000);
	CHECK(strstr(update(C, n, "1234abcd"), "no cable"));
	plugged = true;
	dm32_want(false);
	run(1000);
	CHECK(strstr(update(C, n, "1234abcd"), "off"));
	// another radio's loader: nothing of it is touched
	ready();
	FS.who = "BF1801-V1";
	CHECK(!update(C, n, "1234abcd") && updated(100000) && F.stage == DMFW_FAILED && F.left == DMFL_SAME && strstr(F.why, "BF1801-V1") && !FS.wiped && fake_stub_whole());
	// nobody switches it on so; somebody stops it; the cable is out all the time
	ready();
	t0 = FK.ms;
	CHECK(!update(C, n, "1234abcd") && over(400000) && F.stage == DMFW_FAILED && F.left == DMFL_SAME && FK.ms - t0 > 170000u && FK.ms - t0 < 200000u);
	run(5000);
	CHECK(V.state == DM_READY && !strcmp(V.firmware, "bde55720"));	// (it was only never switched off)
	CHECK(!update(C, n, "1234abcd"));
	run(9000);
	CHECK(F.stage == DMFW_KEYS);
	dm32_fw_stop();
	CHECK(over(3000) && F.stage == DMFW_FAILED && F.left == DMFL_SAME && strstr(F.why, "Stopped"));
	CHECK(!update(C, n, "1234abcd"));
	plugged = false;
	run(5000);
	CHECK(dm32_fw_going() && F.quiet);
	CHECK(over(400000) && F.stage == DMFW_FAILED && F.left == DMFL_SAME);
	// it takes no block; then it is stopped while it waits: it says that the radio has nothing now. Then it goes in after all
	ready();
	FS.shut = true;
	CHECK(!update(C, n, "1234abcd"));
	(void)updated(120000);
	CHECK(dm32_fw_going() && F.done >= 1 && FS.wiped >= 1);
	while (F.stage != DMFW_KEYS)
		(void)updated(100);
	dm32_fw_stop();
	CHECK(over(3000) && F.stage == DMFW_FAILED && F.left == DMFL_EMPTY && strstr(F.why, "no whole program"));
	FS.shut = false;
	CHECK(!update(C, n, "1234abcd") && updated(400000) && F.stage == DMFW_DONE && has(C, n));
	// stop while it is being written: it isn't heard
	ready();
	CHECK(!update(C, n, "1234abcd"));
	while (dm32_fw_going() && F.stage != DMFW_WRITE)
		(void)updated(200);
	dm32_fw_stop();
	CHECK(updated(400000) && F.stage == DMFW_DONE && has(C, n));
	// it doesn't come up
	ready();
	FS.dark = true;
	CHECK(!update(C, n, "1234abcd") && updated(400000) && F.stage == DMFW_DONE && F.left == DMFL_GONE && strstr(F.why, "battery"));
	// things are lost and spoilt on the way: up to one of a hundred
	int most = 0, broken = 0;
	n = with_codec(0x10000, "5678cdef", 4);
	for (int t = 0; t < 60; t++) {
		ready();
		FS.lost = (int)rnd(8);
		FS.spoilt = (int)rnd(8);
		FS.nags = rnd(2);
		switched = 0;
		CHECK(!update(C, n, "5678cdef") && updated(4000000) && F.stage == DMFW_DONE && fake_loader_whole());
		CHECK(has(C, n) && !strcmp(V.codec, "dm32-047"));
		most = switched > most ? switched : most;
	}
	printf("firmware: ... 60 times over cables that lose and spoil things: the radio had to be switched on again up to %d times\n", most - 1);
	CHECK(most < 9);
	// a loader that says no to a piece that it has already, because its yes was lost: from the beginning then. And one that takes it for
	// the next one: what is in the radio then isn't right, and it isn't said to be
	for (int t = 0; t < 40; t++) {
		ready();
		FS.twice = 1 + t % 2;
		FS.lost = t % 2 ? 2 : 1;
		CHECK(!update(C, n, "5678cdef") && updated(20000000) && fake_loader_whole());
		CHECK(F.stage == DMFW_DONE);
		const bool right = has(C, n);
		CHECK(right || FS.twice == 2);
		CHECK(right || F.left == DMFL_GONE || !V.codec[0]);
		broken += !right;
	}
	printf("firmware: ... with a loader that takes a piece twice: %d of 20 weren't right, and every one of them was seen\n", broken);
	// the cable is pulled out before each thing that it is told, up to the first blocks, and at some of the others
	for (int k = 0; k < 1900; k += k < 24 ? 1 : 1 + (int)rnd(90)) {
		ready();
		FS.hears = hears;
		heard_ = 0;
		deaf_at = k;
		CHECK(!update(C, n, "5678cdef") && updated(4000000) && F.stage == DMFW_DONE && has(C, n) && fake_loader_whole());
		FS.hears = NULL;
	}
	deaf_at = -1;
	// the P4 is switched off in the middle: it is begun with again
	for (int t = 0; t < 12; t++) {
		ready();
		CHECK(!update(C, n, "5678cdef"));
		(void)updated(rnd(140000));
		dm32_init(&hw);
		dm32_want(true);
		run(3000);
		CHECK(!update(C, n, "5678cdef") && updated(4000000) && F.stage == DMFW_DONE && has(C, n));
	}
}

// ---- The P4's end of the cable, for somebody else's radio -------------------------------------------------------------------------------------
static uint32_t real_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000) + 5000u;
}
static int real_read(void *c, uint8_t *b, int max, uint32_t wait)
{
	(void)c;
	struct pollfd p = { .fd = 0, .events = POLLIN };
	if (poll(&p, 1, (int)wait) <= 0)
		return 0;
	const int n = (int)read(0, b, (size_t)max);
	return n > 0 ? n : -1;
}
static bool real_write(void *c, const uint8_t *b, int n)
{
	(void)c;
	while (n > 0) {
		const int k = (int)write(1, b, (size_t)n);
		if (k <= 0)
			return false;
		b += k;
		n -= k;
	}
	return true;
}
static void real_drop(void *c)
{
	(void)c;
	uint8_t junk[256];
	struct pollfd p = { .fd = 0, .events = POLLIN };
	while (poll(&p, 1, 0) > 0 && read(0, junk, sizeof(junk)) > 0)
		;
}
static void real_sleep(uint32_t ms) { usleep(ms * 1000u); }
static int real_cable(char *chip, size_t n) { snprintf(chip, n, "pipe"); return DMC_SERIAL; }
static uint32_t real_utc(void) { return 851000000u; }
static int talk(const char *path, const char *git, bool keys)	// keys: in its update mode
{
	static const dm_hw_t real = { { real_read, real_write, real_drop, real_ms, real_sleep, NULL }, real_cable, real_utc, NULL, NULL, NULL };
	FILE *f = fopen(path, "rb");
	const uint32_t n = f ? (uint32_t)fread(keys ? C : A, 1, keys ? sizeof(C) : sizeof(A), f) : 0;
	if (!f)
		return 2;
	fclose(f);
	dm32_init(&real);
	dm32_want(true);
	dm32_fw_look(true);
	bool begun = false;
	const uint32_t t0 = real_ms();
	uint8_t last = 255;
	while (real_ms() - t0 < 200000u) {
		const uint32_t w = dm32_step();
		dm32_fw(&F);
		if (F.stage != last) {
			last = F.stage;
			fprintf(stderr, "stage %d (%d of %d) %s\n", F.stage, F.done, F.of, F.why);
		}
		if (!begun && (keys || !dm32_fw_can())) {
			const char *why = keys ? dm32_fw_update(C, n, git) : dm32_fw_install(A, n, git);
			if (why) {
				fprintf(stderr, "not begun: %s\n", why);
				return 3;
			}
			begun = true;
		} else if (begun && !dm32_fw_going()) {
			fprintf(stderr, "over: %d left %d same %d git %s %s\n", F.stage, F.left, F.same, F.git, F.why);
			return F.stage == DMFW_DONE ? 0 : 1;
		}
		usleep(w * 1000u);
	}
	fprintf(stderr, "it took too long\n");
	return 4;
}

int main(int argc, char **argv)
{
	if (argc > 3 && (!strcmp(argv[1], "--talk") || !strcmp(argv[1], "--talk-keys")))
		return talk(argv[2], argv[3], argv[1][6] != 0);
	test_plain();
	test_refused();
	test_place();
	test_codec();
	test_stop();
	test_losses();
	test_pulled();
	test_update();
	printf("firmware: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
