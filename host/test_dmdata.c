// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Messages and files as data through a DM-32UV: the table of them (p4/ddbox.c), what is said over DMR data (p4/dmrdata.c) and over
// the 70 cm link (p4/linkdata.c), and the cable's side of both (dm32_dgram.c, dm32_70cm.c) against a radio made up here (fake_dm32.c,
// fake_data.c). At the other end of the air is another of the same engines, with a table of its own; what the format is byte by byte
// is checked against lines written out here, as Tropo Pi has them. Then thousands of damaged pieces
#include "dm32.h"
#include "ddbox.h"
#include "dmrdata.h"
#include "linkdata.h"
#include "pack.h"
#include "inbox.h"
#include "fake_data.h"
#include "fake_dm32.h"
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("FAILED test_dmdata.c:%d: %s\n", __LINE__, #x); } } while (0)
static uint32_t seed = 12345;
static uint32_t rnd(uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

// ---- What the cable's side asks of the rest of the P4 ----------------------------------------------------------------
static int port_read(void *c, uint8_t *b, int max, uint32_t wait)
{
	(void)c;
	const int n = fake_take(b, max);
	if (!n)
		FK.ms += wait ? wait : 1;
	return n;
}
static bool port_write(void *c, const uint8_t *b, int n) { (void)c; fake_feed(b, n); return true; }
static void port_drop(void *c) { (void)c; fake_drop(); }
static uint32_t port_ms(void) { return FK.ms; }
static bool plugged = true;
static int cable(char *chip, size_t n) { snprintf(chip, n, "CH340"); return plugged ? DMC_SERIAL : DMC_NONE; }
static uint32_t utc(void) { return 851000000u + FK.ms / 1000u; }
static uint32_t dice(void) { return rnd(0x7FFFFFFF); }
uint32_t hw_ms(void) { return FK.ms; }
uint32_t hw_rand(void) { return dice(); }

// ---- Two stations: this one, with the radio; and the other, whose radio is nothing but these functions ---------------
static dd_box_t box, box2;
static dg_t G, G2;
static lk_t L, L2;
static const dg_io_t gio = { port_ms, utc, NULL };
static char mail_from[12];
static uint8_t mail_is[400];
static int mail_n;
static void mail(const char *src, const uint8_t *f, int n)
{
	snprintf(mail_from, sizeof(mail_from), "%s", src);
	memcpy(mail_is, f, (size_t)n);
	mail_n = n;
}
static void mail_dg(uint32_t src, const char *call, const uint8_t *f, int n) { (void)src; mail(call, f, n); }
static const dg_io_t gio_mail = { port_ms, utc, mail_dg };
static int posts;			// mail's frames over the link that have ended; and how the last did
static bool post_there;
static char post_why[160];
static uint32_t post_air;
static void posted(bool ok, const char *why, uint32_t air)
{
	posts++;
	post_there = ok;
	snprintf(post_why, sizeof(post_why), "%s", why ? why : "");
	post_air = air;
}
static bool post_over(void) { return posts > 0; }
static const lk_io_t lio = { port_ms, utc, dice, mail, posted };

static void r_is(const dm_dg_t *d)
{
	dg_radio(&G, d->call, d->own_id, d->tries, d->block);
	G.poll_now = false;
	dg_air(&G, d->air_ms);
}
static bool r_busy(void) { return dg_busy(&G); }
static bool r_soon(void) { return G.poll_now; }
static bool r_next(dg_out_t *o) { return dg_next(&G, o); }
static void r_handed(const dg_ref_t *r, int n) { dg_handed(&G, r, n); }
static void r_refused(const dg_ref_t *r, const char *why) { dg_refused(&G, r, why); }
static void r_ended(const dg_ref_t *r, int how, int detail) { dg_ended(&G, r, how, detail); }
static void r_heard(uint32_t src, uint16_t sp, uint16_t dp, const uint8_t *b, int n) { dg_receive(&G, src, sp, dp, b, n); }
static void r_over(const char *why) { dg_over(&G, why); }
static void r_tick(void) { dg_tick(&G); }
static void k_is(const dm_lk_t *d) { lk_radio(&L, d->call, d->blocks); }
static bool k_busy(void) { return lk_busy(&L); }
static bool k_coming(void) { return lk_coming(&L); }
static bool k_next(lk_burst_t *b) { return lk_next(&L, b); }
static void k_taken(void) { lk_taken(&L); }
static void k_refused(const char *why) { lk_refused(&L, why); }
static void k_ended(bool sent) { lk_ended(&L, sent); }
static void k_header(const lk_head_t *h) { lk_header(&L, h); }
static void k_block(const lk_block_t *b) { lk_block(&L, b); }
static void k_over(const char *why) { lk_over(&L, why); }
static void k_tick(void) { lk_tick(&L); }

#define THEIR_ID 5300102u
#define THEIRS "ZL1TST-7"
// what went out from here, for the other station: its radio has acknowledged it
static bool there = true;			// that station is on
static struct { int n; uint8_t b[568]; } theirs[8];
static int ntheirs;
static void on_air(uint32_t dst, const uint8_t *b, int n, bool confirmed)
{
	CHECK(dst == THEIR_ID && confirmed);
	CHECK(n > 11 && !memcmp(b, "ZL0TST TP1 ", 11));
	if (there && ntheirs < 8) {
		theirs[ntheirs].n = n;
		memcpy(theirs[ntheirs++].b, b, (size_t)n);
	}
}

// The files' part of a P4, for both ends: what is asked for is brought, what has come is kept in memory
static uint8_t file_b[20000];
static int file_n;
static char file_k = 'B', file_name[80];
static uint8_t got_b[40000];
static size_t got_n;
static int got_files;
static bool no_room;
static void bring(dg_t *g, lk_t *l)
{
	uint32_t id;
	int i;
	if (g && (id = dg_wants(g)) != 0)
		dg_file(g, id, file_k, file_b, file_n);
	if (l && (id = lk_wants(l)) != 0)
		lk_file(l, id, file_name, file_b, file_n);
	if (g && (i = dg_came(g)) >= 0) {
		size_t n = g->in[i].size;
		uint8_t *own = g->in[i].k == 'Z' ? pack_open(g->in[i].b, n, NULL, 0, sizeof(got_b), &n) : NULL;
		const bool ok = g->in[i].k != 'Z' || own;
		if (ok)
			memcpy(got_b, own ? own : g->in[i].b, n);
		got_n = n;
		got_files += ok;
		free(own);
		dg_kept(g, i, "inbox/x", (uint32_t)n, 0, 0, !ok ? "It came damaged: it can't be unpacked" : no_room ? "There was no room" : NULL);
	}
	if (l && (i = lk_came(l)) >= 0) {
		char name[INBOX_NAME + 1];
		const uint8_t *body;
		uint32_t size = 0;
		const bool ok = inbox_file_parse(l->in[i].b, l->in[i].total, name, &body, &size);
		if (ok)
			memcpy(got_b, body, size);
		got_n = size;
		got_files += ok;
		lk_kept(l, i, ok ? name : "", ok ? "inbox/y" : "", size, DDK_FILE, 0, 0, ok ? NULL : "Its check doesn't match");
	}
}

// ... and the other station's own cable and radio: a datagram at a time, each acknowledged by ours unless it is lost
static uint32_t their_at;
static int lose;				// so many of theirs don't get through at all
static void their_turn(void)
{
	static dg_out_t o;
	for (int i = 0; i < ntheirs; i++)
		dg_receive(&G2, FD.own_id, DG_PORT, DG_PORT, theirs[i].b, theirs[i].n);
	ntheirs = 0;
	dg_tick(&G2);
	bring(&G2, NULL);
	if ((int32_t)(FK.ms - their_at) < 0 || !dg_next(&G2, &o))
		return;
	CHECK(o.n > 0 && o.n <= DG_PAYLOAD && o.dst == FD.own_id && o.confirmed);
	dg_handed(&G2, &o.ref, o.n);
	const bool lost = lose > 0;
	lose -= lost;
	if (!lost)
		fake_dg_hear(THEIR_ID, o.b, o.n);
	dg_ended(&G2, &o.ref, lost ? DG_NOT_DELIVERED : DG_DELIVERED, 0);
	dg_air(&G2, G2.air_last + 1000u);
	their_at = FK.ms + 1500u;
}

static void run(uint32_t ms)
{
	for (const uint32_t end = FK.ms + ms; (int32_t)(FK.ms - end) < 0;) {
		fake_data_time();
		const uint32_t w = dm32_step();
		FK.ms += w < 5 ? 5 : w > 20 ? 20 : w;
		bring(&G, &L);
		their_turn();
	}
}
static bool until(bool (*is)(void), uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 50) {
		if (is())
			return true;
		run(50);
	}
	return is();
}

static dd_msg_t *write_to(dd_box_t *b, int way, int kind, uint32_t peer, const char *call, const char *text)
{
	dd_msg_t *m = dd_add(b, way, true, kind, DDS_QUEUED, utc(), FK.ms);
	m->peer = peer;
	snprintf(m->call, sizeof(m->call), "%s", call);
	snprintf(m->text, sizeof(m->text), "%s", text);
	return m;
}
static dd_msg_t *last_of(dd_box_t *b) { return b->n ? &b->m[b->n - 1] : NULL; }

static void ready(void)
{
	static bool init;
	fake_reset();
	snprintf(FK.call, sizeof(FK.call), "ZL0TST");
	snprintf(FK.mode, sizeof(FK.mode), "dmr");
	FK.rx_hz = FK.tx_hz = 433550000;
	FD.dg_air = on_air;
	memset(&box, 0, sizeof(box));
	memset(&box2, 0, sizeof(box2));
	dg_init(&G, &gio, &box, 41);
	dg_init(&G2, &gio, &box2, 7);
	dg_radio(&G2, "ZL0TST", THEIR_ID, 4, 10);
	dg_on(&G2, true);
	lk_init(&L, &lio, &box);
	lk_init(&L2, &lio, &box2);
	there = true;
	ntheirs = lose = got_files = 0;
	no_room = false;
	plugged = true;
	if (!init) {
		static const dm_hw_t hw = { { port_read, port_write, port_drop, port_ms, NULL, NULL }, cable, utc, NULL, NULL, NULL };
		static const dm_dg_io_t dio = { r_is, r_busy, r_soon, r_next, r_handed, r_refused, r_ended, r_heard, r_over, r_tick };
		static const dm_lk_io_t kio = { k_is, k_busy, k_coming, k_next, k_taken, k_refused, k_ended, k_header, k_block, k_over, k_tick };
		dm32_init(&hw);
		dm32_dg_io(&dio);
		dm32_lk_io(&kio);
		init = true;
	}
	dm32_want(false);
	dm32_dg_on(false);
	dm32_lk_on(false);
	dm32_watch(DMW_NONE);
	(void)dm32_step();
	dm32_want(true);
	run(3000);
	dm_view_t v;
	dm32_view(&v);
	CHECK(v.state == DM_READY);
}

// ---- The table --------------------------------------------------------------------------------------------------------
static void test_box(void)
{
	static dd_box_t a, b;
	static uint8_t file[DD_BYTES];
	memset(&a, 0, sizeof(a));
	for (int i = 0; i < DD_MAX; i++) {
		dd_msg_t *m = dd_add(&a, i & 1, i % 3 == 0, i % 3, i % 3 == 0 ? DDS_RECEIVED : DDS_CAME, 1000u + (uint32_t)i, 5);
		CHECK(m && m->id == (uint32_t)i + 1);
		snprintf(m->text, sizeof(m->text), "%d %.*s", i, (int)rnd(590), "x");
		memset(m->text + strlen(m->text), 'y', rnd(500));
		snprintf(m->call, sizeof(m->call), "ZL1ABC-%d", i % 16);
		snprintf(m->file, sizeof(m->file), "inbox/%d.webp", i);
		m->peer = rnd(9999999);
		m->num = (uint16_t)rnd(65536);
		m->crc = dice() * 2u;
		m->most = (uint16_t)rnd(65536);
		m->done = m->total = rnd(100);
	}
	CHECK(dd_unread(&a, 0) == 40 && dd_unread(&a, 1) == 40);
	const int n = dd_pack(&a, file, sizeof(file));
	CHECK(n > 1000 && dd_pack(&a, file, n - 1) == 0 && dd_pack(&a, file, n) == n);
	CHECK(dd_unpack(&b, file, n, "off") && b.n == DD_MAX && b.last == a.last);
	for (int i = 0; i < DD_MAX; i++) {
		const dd_msg_t *x = &a.m[i], *y = &b.m[i];
		CHECK(x->id == y->id && x->utc == y->utc && x->way == y->way && x->kind == y->kind && x->state == y->state && x->out == y->out && x->read == y->read &&
		      x->num == y->num && x->crc == y->crc && x->most == y->most && x->peer == y->peer && x->done == y->done && y->told && !y->ms &&
		      !strcmp(x->text, y->text) && !strcmp(x->call, y->call) && !strcmp(x->file, y->file));
	}
	// full: the oldest that is over makes room; when none is, there is none
	a.m[0].state = DDS_QUEUED;
	const uint32_t second = a.m[1].id;
	CHECK(dd_add(&a, 0, true, DDK_TEXT, DDS_QUEUED, 1, 1) && a.n == DD_MAX && !dd_get(&a, second) && a.m[0].id == 1);
	for (int i = 0; i < DD_MAX; i++) {
		a.m[i].state = DDS_QUEUED;
		a.m[i].out = true;
	}
	CHECK(!dd_add(&a, 0, true, DDK_TEXT, DDS_QUEUED, 1, 1));
	CHECK(dd_waiting(&a, 0) + dd_waiting(&a, 1) == DD_MAX && dd_next(&a, 1)->id < dd_next(&a, 1)[1].id);
	// what was going when the P4 was switched off isn't any more
	a.m[3].state = DDS_SENDING;
	a.m[5].out = false;
	a.m[5].state = DDS_COMING;
	a.m[6].state = DDS_THERE;
	const int k = dd_pack(&a, file, sizeof(file));
	CHECK(dd_unpack(&b, file, k, "The P4 was switched off"));
	CHECK(b.m[2].state == DDS_FAILED && !strcmp(b.m[3].why, "The P4 was switched off") && !strcmp(b.m[5].why, "It stopped coming") && b.m[6].state == DDS_THERE &&
	      b.m[6].rcpt == DDR_NONE);
	dd_stop(&a, 0, false, "off");
	CHECK(dd_waiting(&a, 0) == (a.m[3].way == 0) && a.m[4].state == (a.m[4].way ? DDS_QUEUED : DDS_FAILED));
	dd_clear(&a, 0);
	CHECK(!dd_next(&a, 0) && dd_next(&a, 1));
	// a damaged file is none
	for (int t = 0; t < 3000; t++) {
		static uint8_t f[DD_BYTES];
		memcpy(f, file, (size_t)k);
		f[rnd((uint32_t)k)] ^= (uint8_t)(1u << rnd(8));
		CHECK(!dd_unpack(&b, f, k, ""));
		CHECK(!dd_unpack(&b, file, (int)rnd((uint32_t)k), ""));
	}
}

// ---- What is said over DMR data, byte by byte ------------------------------------------------------------------------
static bool is(const dg_out_t *o, const char *line, const uint8_t *body, int n)
{
	const int l = (int)strlen(line);
	return o->n == l + n && !memcmp(o->b, line, (size_t)l) && (!n || !memcmp(o->b + l, body, (size_t)n));
}
static void hear(dg_t *g, uint32_t src, const char *line, const uint8_t *body, int n)
{
	uint8_t b[700];
	const int l = (int)strlen(line);
	memcpy(b, line, (size_t)l);
	if (n)
		memcpy(b + l, body, (size_t)n);
	dg_receive(g, src, DG_PORT, DG_PORT, b, l + n);
}
static void test_format(void)
{
	static dg_t g;
	static dd_box_t b;
	static dg_out_t o;
	char t[80];
	FK.ms = 5000;
	memset(&b, 0, sizeof(b));
	dg_init(&g, &gio_mail, &b, 99);
	CHECK(!dg_next(&g, &o));
	dg_on(&g, true);
	(void)write_to(&b, DDW_DMR, DDK_TEXT, 5300102, "", "Tide's in at H\xC5\xABnua");
	CHECK(!dg_next(&g, &o));		// no radio yet: no callsign, no ID
	dg_radio(&g, "ZL0TST-7", 5300101, 4, 10);
	dg_air(&g, 0);
	CHECK(dg_next(&g, &o) && is(&o, "ZL0TST TP1 M 100\nTide's in at H\xC5\xABnua", NULL, 0) && o.dst == 5300102 && o.confirmed);
	dg_handed(&g, &o.ref, o.n);
	CHECK(b.m[0].state == DDS_SENDING && !dg_next(&g, &o));
	const dg_ref_t first = { DGR_PIECE, 0, g.a.serial };
	dg_ended(&g, &first, DG_DELIVERED, 0);
	CHECK(b.m[0].state == DDS_THERE && b.m[0].rcpt == DDR_WAIT);
	hear(&g, 5300102, "ZL0TST TP1 R 101 M", NULL, 0);		// another's number
	hear(&g, 5300103, "ZL0TST TP1 R 100 M", NULL, 0);		// another station
	CHECK(b.m[0].state == DDS_THERE);
	hear(&g, 5300102, "ZL0TST TP1 R 100 M", NULL, 0);
	CHECK(b.m[0].state == DDS_RECEIVED && b.m[0].rcpt == DDR_CAME && !strcmp(dg_who(&g, 5300102), "ZL0TST"));
	dg_air(&g, 900);
	CHECK(b.m[0].air_ms == 900);

	// a file in three pieces: the first has its name; two are with the radio at once, once one has been acknowledged
	uint8_t f[1100];
	for (int i = 0; i < 1100; i++)
		f[i] = (uint8_t)(i * 7 + i / 256);
	dd_msg_t *m = write_to(&b, DDW_DMR, DDK_FILE, 5300102, "", "a day.gpx");
	CHECK(!dg_next(&g, &o) && dg_wants(&g) == m->id);
	dg_file(&g, m->id, 'Z', f, 1100);
	const unsigned c = inbox_crc32(f, 1100);
	snprintf(t, sizeof(t), "ZL0TST TP1 F 101 0 3 1100 %08x Z a day.gpx\n", c);
	CHECK(dg_next(&g, &o) && is(&o, t, f, 480));
	dg_handed(&g, &o.ref, o.n);
	dg_ref_t r0 = o.ref;
	CHECK(!dg_next(&g, &o));
	dg_ended(&g, &r0, DG_DELIVERED, 0);
	snprintf(t, sizeof(t), "ZL0TST TP1 F 101 1 3 1100 %08x\n", c);
	CHECK(dg_next(&g, &o) && is(&o, t, f + 480, 480));
	dg_handed(&g, &o.ref, o.n);
	const dg_ref_t r1 = o.ref;
	snprintf(t, sizeof(t), "ZL0TST TP1 F 101 2 3 1100 %08x\n", c);
	CHECK(dg_next(&g, &o) && is(&o, t, f + 960, 140));
	dg_handed(&g, &o.ref, o.n);
	const dg_ref_t r2 = o.ref;
	CHECK(!dg_next(&g, &o));
	dg_ended(&g, &r1, DG_DELIVERED, 0);
	CHECK(m->state == DDS_SENDING && m->done == 2 && m->total == 3);
	dg_ended(&g, &r2, DG_DELIVERED, 0);
	CHECK(m->state == DDS_THERE);
	hear(&g, 5300102, "ZL0TST TP1 R 101 F miss 1", NULL, 0);
	CHECK(m->state == DDS_FAILED && !strcmp(m->why, "The other station missed 1 of its 3 pieces"));

	// ... and one that comes. Its last piece before the others: how many are missing is said, and all of it again is no other one
	memset(&b, 0, sizeof(b));
	snprintf(t, sizeof(t), "ZL0TST-7 TP1 F 9 2 3 1100 %08x\n", c);
	hear(&g, 5300102, t, f + 960, 140);
	CHECK(b.n == 1 && b.m[0].state == DDS_COMING && b.m[0].done == 1 && b.m[0].total == 3);
	CHECK(dg_next(&g, &o) && is(&o, "ZL0TST TP1 R 9 F miss 2", NULL, 0));
	dg_handed(&g, &o.ref, o.n);
	dg_ended(&g, &o.ref, DG_DELIVERED, 0);
	snprintf(t, sizeof(t), "ZL0TST-7 TP1 F 9 0 3 1100 %08x B ../a/day.txt\n", c);
	hear(&g, 5300102, t, f, 480);
	CHECK(!strcmp(b.m[0].text, "_a_day.txt") && dg_came(&g) < 0);
	snprintf(t, sizeof(t), "ZL0TST-7 TP1 F 9 1 3 1100 %08x\n", c);
	hear(&g, 5300102, t, f + 480, 480);
	CHECK(dg_came(&g) == 0 && !memcmp(g.in[0].b, f, 1100) && !dg_next(&g, &o));
	dg_kept(&g, 0, "inbox/day.txt", 1100, 0, 0, NULL);
	CHECK(b.m[0].state == DDS_CAME && dg_next(&g, &o) && is(&o, "ZL0TST TP1 R 9 F ok", NULL, 0));
	dg_handed(&g, &o.ref, o.n);
	for (int i = 0; i < 3; i++) {
		snprintf(t, sizeof(t), i ? "ZL0TST-7 TP1 F 9 %d 3 1100 %08x\n" : "ZL0TST-7 TP1 F 9 %d 3 1100 %08x B day.txt\n", i, c);
		hear(&g, 5300102, t, f + i * 480, i < 2 ? 480 : 140);
	}
	CHECK(b.n == 1 && dg_came(&g) < 0 && dg_next(&g, &o) && is(&o, "ZL0TST TP1 R 9 F ok", NULL, 0));
	dg_refused(&g, &o.ref, "no");
	CHECK(!dg_next(&g, &o));
	// a file whose check doesn't match, one for a station of another callsign, a text twice, a test
	hear(&g, 5300102, "ZL0TST TP1 F 10 0 1 5 00000001 B x\n", f, 5);
	CHECK(b.n == 2 && b.m[1].state == DDS_FAILED && dg_next(&g, &o) && is(&o, "ZL0TST TP1 R 10 F bad", NULL, 0));
	dg_handed(&g, &o.ref, o.n);
	hear(&g, 5300200, "ZL9XYZ TP1 M 3\nGood morning", NULL, 0);
	hear(&g, 5300200, "ZL9XYZ TP1 M 3\nGood morning", NULL, 0);
	CHECK(b.n == 3 && !strcmp(b.m[2].text, "Good morning") && !strcmp(b.m[2].call, "ZL9XYZ") && !dg_next(&g, &o));
	hear(&g, 5300102, "ZL0TST TP1 M 3\nGood morning", NULL, 0);
	hear(&g, 5300102, "ZL0TST TP1 M 3\nGood morning", NULL, 0);
	CHECK(b.n == 4 && g.nrcpt == 2);
	g.nrcpt = 0;
	hear(&g, 5300102, "ZL0TST TP1 T 77 0 3\n..", NULL, 0);
	hear(&g, 5300102, "ZL0TST TP1 T 77 2 3\n..", NULL, 0);
	CHECK(dg_next(&g, &o) && is(&o, "ZL0TST TP1 R 77 T 2", NULL, 0));
	dg_handed(&g, &o.ref, o.n);
	hear(&g, 5300102, "ZL0TST TP1 E\n", f, 60);
	CHECK(mail_n == 60 && !memcmp(mail_is, f, 60) && !strcmp(mail_from, "ZL0TST"));
	// what isn't the format's is nobody's
	static const char *const bad[] = { "", "\n", "ZL0TST", "ZL0TST TP1", "ZL0TST TP1 M", "ZL0TST TP1 M \n", "ZL0TST TP1 M 0\nx", "ZL0TST TP1 M 65536\nx", "ZL0TST TP2 M 5\nx",
					   "zl0tst TP1 M 5\nx", "ZL0TST-16 TP1 M 5\nx", "ZL TP1 M 5\nx", "ZL0TST  TP1 M 5\nx", "ZL0TST TP1 M -5\nx", "ZL0TST TP1 M 5x\nx",
					   "ZL0TST TP1 F 5 0 0 5 0 B x\nabcde", "ZL0TST TP1 F 5 1 1 5 0 B x\nabcde", "ZL0TST TP1 F 5 0 1 5 0 B x\nabcd", "ZL0TST TP1 F 5 0 99 5 0 B x\nabcde",
					   "ZL0TST TP1 F 5 0 1 0 0 B x\n", "ZL0TST TP1 F 5 0 1 5 g B x\nabcde", "ZL0TST TP1 F 5 0 1 5\nabcde", "ZL0TST TP1 R 5", "ZL0TST TP1 R 5 F", "ZL0TST TP1 R 5 F miss",
					   "ZL0TST TP1 T 5 0 65\n", "ZL0TST TP1 T 5 3 3\n", "ZL0TST TP1 Q 5\nx", "ZL0TST TP1 MM 5\nx" };
	const int had = b.n;
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		hear(&g, 5300102, bad[i], NULL, 0);
	CHECK(b.n == had && !g.nrcpt && dg_came(&g) < 0);
	dg_on(&g, false);
	hear(&g, 5300102, "ZL0TST TP1 M 4\nWhile it is off", NULL, 0);
	CHECK(b.n == had && !g.nrcpt);

	// names
	static const struct { const char *in, *out; } name[] = { { "a/b\\c.txt", "a_b_c.txt" }, { "  .hidden  ", "hidden" }, { "", "file" }, { "...", "file" }, { "tab\there", "tab_here" },
								 { "123456789012345678901234567890123456789012345.geojson", "12345678901234567890123456789012.geojson" },
								 { "\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81.x",
								   "\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81\xC4\x81.x" } };
	for (size_t i = 0; i < sizeof(name) / sizeof(name[0]); i++) {
		dg_clean_name(t, DG_NAME, name[i].in);
		CHECK(!strcmp(t, name[i].out) && strlen(t) <= DG_NAME);
	}
}

// ---- DMR data, through the radio --------------------------------------------------------------------------------------
static bool m0_there(void) { return box.n && (box.m[0].state == DDS_RECEIVED || box.m[0].state == DDS_FAILED); }
static bool last_over(void) { return box.n && dd_over(last_of(&box)) && !(last_of(&box)->state == DDS_THERE && last_of(&box)->rcpt == DDR_WAIT); }
static bool test_is_over(void) { return G.test.state == DGT_DONE || G.test.state == DGT_FAILED; }
static bool theirs_over(void) { return box2.n && dd_over(last_of(&box2)); }

static void test_dmr(void)
{
	dm_dg_t d;
	ready();
	dm32_dg(&d);
	CHECK(d.known && d.built && !d.on && d.can && d.own_id == 5300101 && !strcmp(d.call, "ZL0TST") && d.tx_hz == 433550000 && d.tries == 4 && d.block == 10);
	const int quiet = FK.seen[DL_DGRAM];
	run(20000);
	CHECK(FK.seen[DL_DGRAM] == quiet);		// off, and nobody looks: the radio isn't asked
	dm32_watch(DMW_DG);
	run(6000);
	CHECK(FK.seen[DL_DGRAM] >= quiet + 3 && !FD.dg_begins);
	dm32_watch(DMW_NONE);
	dg_on(&G, true);
	dm32_dg_on(true);
	run(1000);
	dm32_dg(&d);
	CHECK(d.on && FD.dg_begins == 1);
	run(100000);
	CHECK(FD.dg_on && FD.dg_begins == 1);		// kept on

	// a message, and its receipt; one back
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "At the hut. All well");
	CHECK(until(m0_there, 20000) && box.m[0].state == DDS_RECEIVED && box.m[0].air_ms > 300);
	CHECK(box2.n == 1 && !strcmp(box2.m[0].text, "At the hut. All well") && box2.m[0].state == DDS_CAME && !strcmp(box2.m[0].call, "ZL0TST"));
	(void)write_to(&box2, DDW_DMR, DDK_TEXT, FD.own_id, "", "Good. Tide is at nine");
	CHECK(until(theirs_over, 20000));
	run(5000);
	CHECK(box.n == 2 && !strcmp(box.m[1].text, "Good. Tide is at nine") && last_of(&box2)->state == DDS_RECEIVED && dd_unread(&box, DDW_DMR) == 1);

	// a file of the biggest kind, there and back
	for (int i = 0; i < DG_FILE; i++)
		file_b[i] = (uint8_t)dice();
	file_n = DG_FILE;
	file_k = 'P';
	dd_msg_t *m = write_to(&box, DDW_DMR, DDK_PHOTO, THEIR_ID, "", "20261228-174500.webp");
	const uint32_t t0 = FK.ms;
	CHECK(until(last_over, 400000));
	m = last_of(&box);
	CHECK(m->state == DDS_RECEIVED && m->total == 35 && m->done == 35 && m->bytes == DG_FILE && got_files == 1 && got_n == DG_FILE && !memcmp(got_b, file_b, DG_FILE));
	CHECK(m->air_ms > 100000 && m->air_ms <= DG_AIR_MS && FK.ms - t0 < 260000);
	CHECK(last_of(&box2)->kind == DDK_PHOTO && !strcmp(last_of(&box2)->text, "20261228-174500.webp"));
	memset(file_b, 'q', 3000);
	size_t pn;
	uint8_t *p = pack_bytes(file_b, 3000, NULL, 0, &pn);
	memcpy(file_b, p, pn);
	free(p);
	file_n = (int)pn;
	file_k = 'Z';
	(void)write_to(&box2, DDW_DMR, DDK_FILE, FD.own_id, "", "qs.txt");
	CHECK(until(theirs_over, 30000));
	run(8000);
	CHECK(got_files == 2 && got_n == 3000 && got_b[2999] == 'q' && last_of(&box)->state == DDS_CAME && last_of(&box)->orig == 3000 && last_of(&box2)->state == DDS_RECEIVED);

	// its radio isn't there for a while: the pieces are tried again. Then not at all
	FD.dg_away = 3;
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "Again");
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED && last_of(&box)->air_ms > 1500);
	FD.dg_away = -1;
	file_n = 4000;
	(void)write_to(&box, DDW_DMR, DDK_FILE, THEIR_ID, "", "x.bin");
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_FAILED && strstr(last_of(&box)->why, "didn't acknowledge"));
	CHECK(last_of(&box)->air_ms < 14000);		// (only one of its pieces was tried)
	FD.dg_away = 0;
	// the radio there has it, and nobody is behind it
	there = false;
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "Anybody?");
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_THERE && last_of(&box)->rcpt == DDR_NONE);
	there = true;
	// so much is lost that it doesn't fit in its time on the air: it stops by itself
	file_n = DG_FILE;
	FD.dg_need = 3;
	(void)write_to(&box, DDW_DMR, DDK_FILE, THEIR_ID, "", "big.bin");
	const uint32_t before = FD.dg_air_ms;
	CHECK(until(last_over, 1000000));
	CHECK(last_of(&box)->state == DDS_FAILED && strstr(last_of(&box)->why, "2.5 minutes") && FD.dg_air_ms - before <= DG_AIR_MS && FD.dg_air_ms - before > 100000);
	FD.dg_need = 0;
	run(60000);

	// the test of the link, short and long; and with nobody there
	CHECK(!dg_try(&G, false, THEIR_ID) && dg_try(&G, false, THEIR_ID));
	CHECK(until(test_is_over, 60000) && G.test.state == DGT_DONE && G.test.rcpt == 1 && G.test.ack_ms > 300);
	CHECK(!dg_try(&G, true, THEIR_ID) && until(test_is_over, 200000) && G.test.state == DGT_DONE && G.test.rcpt == 10 && G.test.acked == 10 && G.test.bytes == 5680);
	run(3000);
	CHECK(G.test.air_ms > 30000 && G.test.air_ms < 60000);
	FD.dg_away = -1;
	CHECK(!dg_try(&G, true, THEIR_ID) && until(test_is_over, 60000) && G.test.state == DGT_FAILED);
	FD.dg_away = 0;
	CHECK(!dg_try(&G, true, THEIR_ID));
	run(3000);
	dg_try_stop(&G);
	CHECK(G.test.state == DGT_FAILED && !strcmp(G.test.why, "Stopped"));
	// the radio has used up its time on the air for now: what is written waits, and goes once some of it is back
	FD.dg_budget = -2000;
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "Patience");
	run(6000);
	CHECK(last_of(&box)->state == DDS_QUEUED && FD.dg_budget < 0);
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED);
	run(600000);

	// stopped on its way; deleted on its way; and what waits behind goes on
	(void)write_to(&box, DDW_DMR, DDK_FILE, THEIR_ID, "", "a.bin");
	const uint32_t a = last_of(&box)->id;
	(void)write_to(&box, DDW_DMR, DDK_FILE, THEIR_ID, "", "b.bin");
	const uint32_t b = last_of(&box)->id;
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "and this");
	run(6000);
	CHECK(dd_get(&box, a)->state == DDS_SENDING);
	dg_stop(&G, a);
	CHECK(dd_get(&box, a)->state == DDS_FAILED && !strcmp(dd_get(&box, a)->why, "Stopped"));
	run(6000);
	CHECK(dd_get(&box, b)->state == DDS_SENDING);
	dd_delete(&box, b);
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED && !strcmp(last_of(&box2)->text, "and this"));

	// the channel can't take data; the radio has no callsign; its queue is full; it never says how one ended
	FD.dg_deny = DMDG_NOT_SIMPLEX;
	run(3000);
	dm32_dg(&d);
	CHECK(d.on && !d.can && d.deny == DMDG_NOT_SIMPLEX && dm32_dg_why(d.deny)[0]);
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "Later");
	run(10000);
	CHECK(last_of(&box)->state == DDS_QUEUED);
	FD.dg_deny = 0;
	FD.dg_full = 3;
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED && !FD.dg_full);
	FD.dg_silent = true;			// (its receipt says it is there, whatever the radio doesn't say)
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "Silence");
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED);
	there = false;				// (nothing queued and no end to say, twice: it has gone)
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "More of it");
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_FAILED);
	there = true;
	FD.dg_silent = false;
	// the radio lets data mode go, with one of ours in it: it is asked for again, and what waits goes
	(void)write_to(&box, DDW_DMR, DDK_FILE, THEIR_ID, "", "c.bin");
	run(3000);
	FD.dg_ask_ms = FK.ms - 40000;
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "After that");
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED && last_of(&box)[-1].state == DDS_FAILED && FD.dg_begins == 2);
	// the cable is pulled while one goes; it comes back, and goes on by itself
	(void)write_to(&box, DDW_DMR, DDK_FILE, THEIR_ID, "", "d.bin");
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "Behind it");
	run(4000);
	plugged = false;
	run(2000);
	CHECK(last_of(&box)[-1].state == DDS_FAILED && last_of(&box)->state == DDS_QUEUED);
	dm32_dg(&d);
	CHECK(!d.known);
	run(40000);
	plugged = true;
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED);
	// a file comes, and its sender goes away in the middle: given up after three minutes. One there is no room for has no receipt
	file_n = 3000;
	(void)write_to(&box2, DDW_DMR, DDK_FILE, FD.own_id, "", "half.bin");
	run(4000);
	dg_over(&G2, "gone");
	CHECK(last_of(&box)->state == DDS_COMING);
	run(190000);
	CHECK(last_of(&box)->state == DDS_FAILED && strstr(last_of(&box)->why, "of its 7 pieces came"));
	no_room = true;
	(void)write_to(&box2, DDW_DMR, DDK_FILE, FD.own_id, "", "full.bin");
	CHECK(until(theirs_over, 60000));
	run(40000);
	CHECK(last_of(&box)->state == DDS_FAILED && last_of(&box2)->state == DDS_THERE && last_of(&box2)->rcpt == DDR_NONE);
	no_room = false;
	// off: what waits and what goes has failed, and the radio is told
	(void)write_to(&box, DDW_DMR, DDK_FILE, THEIR_ID, "", "e.bin");
	(void)write_to(&box, DDW_DMR, DDK_TEXT, THEIR_ID, "", "Never");
	run(3000);
	dg_on(&G, false);
	dm32_dg_on(false);
	CHECK(last_of(&box)->state == DDS_FAILED && last_of(&box)[-1].state == DDS_FAILED && !strcmp(last_of(&box)->why, "DMR data was turned off"));
	run(1000);
	CHECK(!FD.dg_on);
	// a firmware without it
	ready();
	FD.has_dg = false;
	plugged = false;
	run(1000);
	plugged = true;
	run(5000);
	dm32_dg(&d);
	CHECK(d.known && !d.built);
	dg_on(&G, true);
	dm32_dg_on(true);
	const int q = FK.seen[DL_DGRAM];
	run(20000);
	CHECK(FK.seen[DL_DGRAM] == q);
	dm32_dg_on(false);
	dg_on(&G, false);
}

// ---- The 70 cm link, through the radio --------------------------------------------------------------------------------
static struct { int kind, no, nblk, blen, flags; char dst[12]; uint8_t s[4][112]; } bu;
static int bursts, lose_blocks, lose_ack, their_top;
static uint8_t whole[LK_MESSAGE + 10];
static bool here_[200];
static int whole_n, whole_type;
static void lk_out(int kind, int no, int flags, int nblk, int blen, const char *dst, const uint8_t *stage)	// a burst of ours has gone out
{
	int bm = 0;
	bursts++;
	bu.kind = kind;
	bu.no = no;
	bu.nblk = nblk;
	bu.blen = blen;
	bu.flags = flags;
	snprintf(bu.dst, sizeof(bu.dst), "%s", dst);
	memcpy(bu.s, stage, sizeof(bu.s));
	for (int i = 0; i < nblk; i++) {
		const uint8_t *s = stage + i * 112;
		const int off = s[3] | s[4] << 8 | s[5] << 16;
		if (lose_blocks > 0 && (int)rnd(100) < lose_blocks)
			continue;
		bm |= 1 << i;
		whole_n = s[6] | s[7] << 8 | s[8] << 16;
		whole_type = s[2] & 15;
		CHECK(off + s[9] <= (int)sizeof(whole));
		memcpy(whole + off, s + 10, s[9]);
		here_[off / 100] = true;
	}
	if (kind == 1 && there && !(lose_ack > 0 && (int)rnd(100) < lose_ack))
		fake_lk_header(3, their_top, 0, 0, no, 0, bm, THEIRS, FK.call);
}
static bool all_here(void)
{
	for (int i = 0; i < (whole_n + 99) / 100; i++)
		if (!here_[i])
			return false;
	return whole_n > 0;
}

static void test_link(void)
{
	dm_lk_t d;
	ready();
	FD.lk_air = lk_out;
	snprintf(FK.mode, sizeof(FK.mode), "fm");
	snprintf(FK.call, sizeof(FK.call), "ZL0TST-9");
	run(3000);
	dm32_lk(&d);
	CHECK(d.known && d.built && !d.on && d.on_channel && d.hz == 432650000);
	lk_on(&L, true);
	dm32_lk_on(true);
	run(1000);
	dm32_lk(&d);
	CHECK(d.on && !strcmp(d.call, "ZL0TST-9") && !strcmp(L.call, "ZL0TST-9"));
	run(60000);
	CHECK(FD.lk_begins == 1);
	// a text of one block, to a station that hasn't been heard: one burst, only as long as it needs to be
	(void)write_to(&box, DDW_LINK, DDK_TEXT, 0, THEIRS, "Kia ora from the ridge");
	CHECK(until(m0_there, 30000) && box.m[0].state == DDS_RECEIVED && bursts == 1 && bu.kind == 1 && bu.nblk == 1 && bu.blen == 22 + 27 && !strcmp(bu.dst, THEIRS));
	CHECK(whole_type == LKP_TEXT && whole_n == 22 && !memcmp(whole, "Kia ora from the ridge", 22) && box.m[0].air_ms == 300 + 208 + 32 + 8 * 49);
	// a file: a short burst first, now that it is known full ones; some blocks and some acknowledgments are lost
	for (int i = 0; i < LK_FILE; i++)
		file_b[i] = (uint8_t)dice();
	file_n = 5000;
	snprintf(file_name, sizeof(file_name), "photo.webp");
	memset(here_, 0, sizeof(here_));
	bursts = whole_n = 0;
	(void)write_to(&box, DDW_LINK, DDK_PHOTO, 0, THEIRS, "photo.webp");
	CHECK(until(last_over, 200000) && last_of(&box)->state == DDS_RECEIVED && bursts == 13 && all_here() && whole_n == 6 + 10 + 5000 && whole_type == LKP_FILE);
	CHECK(whole[0] == 1 && whole[1] == 10 && !memcmp(whole + 2, "photo.webp", 10) && !memcmp(whole + 16, file_b, 5000) &&
	      (whole[12] | whole[13] << 8 | whole[14] << 16 | (uint32_t)whole[15] << 24) == inbox_crc32(file_b, 5000));
	CHECK(last_of(&box)->air_ms < 90000 && last_of(&box)->total == 5016);
	lose_blocks = 30;
	lose_ack = 20;
	for (int t = 0; t < 12; t++) {
		file_n = 1 + (int)rnd(4000);
		memset(here_, 0, sizeof(here_));
		(void)write_to(&box, DDW_LINK, DDK_FILE, 0, THEIRS, "x.bin");
		CHECK(until(last_over, 400000));
		if (last_of(&box)->state == DDS_RECEIVED)
			CHECK(all_here() && !memcmp(whole + 6 + 10, file_b, (size_t)file_n));
		else
			CHECK(last_of(&box)->why[0]);
		CHECK(last_of(&box)->air_ms <= LK_AIR_MS);
	}
	lose_blocks = lose_ack = 0;
	// nobody there: six bursts, and it is given up. To everyone: once, with no acknowledgment. A file can't go to everyone
	there = false;
	bursts = 0;
	(void)write_to(&box, DDW_LINK, DDK_TEXT, 0, "ZL9XYZ", "Hello?");
	CHECK(until(last_over, 120000) && last_of(&box)->state == DDS_FAILED && bursts == 6 && strstr(last_of(&box)->why, "ZL9XYZ didn't acknowledge it") && (bu.flags & 1));
	bursts = 0;
	char t[601];
	memset(t, 'e', 600);
	t[600] = 0;
	(void)write_to(&box, DDW_LINK, DDK_TEXT, 0, LK_ALL, t);
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_SENT && bursts == 2 && bu.kind == 2 && !strcmp(bu.dst, "QST"));
	(void)write_to(&box, DDW_LINK, DDK_FILE, 0, LK_ALL, "x.bin");
	CHECK(until(last_over, 5000) && last_of(&box)->state == DDS_FAILED);
	there = true;
	// the channel is busy, and clear again; it is another channel, and nothing goes until the radio is back on it
	FD.lk_busy = 3;
	(void)write_to(&box, DDW_LINK, DDK_TEXT, 0, THEIRS, "Busy");
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED && !FD.lk_busy);
	FD.lk_on_channel = false;
	run(3000);
	bursts = 0;
	(void)write_to(&box, DDW_LINK, DDK_TEXT, 0, THEIRS, "Off channel");
	run(30000);
	CHECK(!bursts && last_of(&box)->state == DDS_QUEUED);
	FD.lk_on_channel = true;
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED);
	// a frame of a mail check-in's: it isn't in the table, goes before what is waiting there, and what became of it is said
	{
		uint8_t m[LK_MAIL];
		const int in_table = box.n;
		for (int i = 0; i < LK_MAIL; i++)
			m[i] = (uint8_t)dice();
		posts = 0;
		CHECK(lk_post(&L, THEIRS, m, LK_MAIL, 60000) && !lk_post(&L, THEIRS, m, 20, 60000) && !lk_post(&L, "nobody at all", m, 20, 60000));
		(void)write_to(&box, DDW_LINK, DDK_TEXT, 0, THEIRS, "After that");
		CHECK(until(post_over, 60000) && posts == 1 && post_there && post_air > 2000 && whole_type == LKP_MAIL && whole_n == LK_MAIL && !memcmp(whole, m, LK_MAIL));
		CHECK(last_of(&box)->state == DDS_QUEUED || last_of(&box)->state == DDS_SENDING);
		CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED && box.n == in_table + 1);
		// some of it is lost, and goes again, as long as there is time for that; then no more
		lose_blocks = 40;
		for (int k = 0; k < 20; k++) {
			posts = 0;
			const uint32_t most = 2000u + rnd(20000);
			CHECK(lk_post(&L, THEIRS, m, 1 + (int)rnd(LK_MAIL), most) && until(post_over, 120000) && post_air <= most && post_there == !post_why[0]);
		}
		lose_blocks = 0;
		there = false;			// nobody there; and called off
		posts = 0;
		CHECK(lk_post(&L, "ZL9XYZ", m, 50, 60000) && until(post_over, 120000) && !post_there && strstr(post_why, "ZL9XYZ didn't acknowledge it"));
		posts = 0;
		CHECK(lk_post(&L, "ZL9XYZ", m, 50, 60000));
		run(2500);
		lk_unpost(&L);
		run(20000);
		CHECK(!posts && !lk_busy(&L));
		there = true;
	}
	// the link's channel is set
	dm32_lk_hz(432575000);
	run(3000);
	dm32_lk(&d);
	CHECK(FD.lk_hz == 432575000 && d.hz == 432575000);

	// what others send: a text for us in two bursts, with a block missing at first and the first burst twice; one to everyone
	const char *hello = "This one is a good deal longer than the hundred letters that a block of the link has room for, so it comes in three of them, and one of those "
			    "goes missing on the way the first time, as things do on a hill in the rain with a wet aerial.";
	const int hn = (int)strlen(hello);
	const int had = box.n;
	CHECK(fake_lk_burst(THEIRS, "ZL0TST-9", 7, 40, LKP_TEXT, (const uint8_t *)hello, hn, 0, 3, 2));
	run(2000);
	CHECK(box.n == had && lk_coming(&L));
	CHECK(fake_lk_burst(THEIRS, "ZL0TST-9", 8, 40, LKP_TEXT, (const uint8_t *)hello, hn, 0, 3, 0));
	run(1000);
	CHECK(box.n == had + 1 && !strcmp(last_of(&box)->text, hello) && !strcmp(last_of(&box)->call, THEIRS) && !last_of(&box)->num);
	CHECK(fake_lk_burst(THEIRS, "ZL0TST-9", 9, 40, LKP_TEXT, (const uint8_t *)hello, hn, 0, 3, 0));
	run(1000);
	CHECK(box.n == had + 1);
	CHECK(!fake_lk_burst("ZL9XYZ", "QST", 1, 3, LKP_TEXT, (const uint8_t *)"To all", 6, 0, 1, 0));
	run(1000);
	CHECK(box.n == had + 2 && last_of(&box)->num == 1 && !strcmp(last_of(&box)->text, "To all"));
	CHECK(!fake_lk_burst("ZL9XYZ", "ZL3KEA", 1, 4, LKP_TEXT, (const uint8_t *)"Not ours", 8, 0, 1, 0));
	run(1000);
	CHECK(box.n == had + 2);
	// a file for us, from its last burst to its first; and one whose check is wrong; mail; a frame of another kind
	uint8_t msg[3000];
	int mn = (int)inbox_file_begin("track.gpx", msg);
	for (int i = 0; i < 2000; i++)
		msg[mn + i] = (uint8_t)dice();
	inbox_file_end(msg, 2000);
	mn += 2000;
	got_files = 0;
	for (int at = (mn - 1) / 400 * 400; at >= 0; at -= 400) {
		const int k = (mn - at + 99) / 100 < 4 ? (mn - at + 99) / 100 : 4;
		CHECK(fake_lk_burst(THEIRS, "ZL0TST-9", at / 400, 41, LKP_FILE, msg, mn, at, k, 0));
		run(700);
		if (at)
			CHECK(last_of(&box)->state == DDS_COMING && !strcmp(last_of(&box)->text, "file") && last_of(&box)->done == (uint32_t)(mn - at));
	}
	run(500);
	CHECK(got_files == 1 && got_n == 2000 && !memcmp(got_b, msg + mn - 2000, 2000) && last_of(&box)->state == DDS_CAME && !strcmp(last_of(&box)->text, "track.gpx"));
	msg[1500] ^= 1;
	for (int at = 0; at < mn; at += 400) {
		(void)fake_lk_burst(THEIRS, "ZL0TST-9", 50 + at / 400, 42, LKP_FILE, msg, mn, at, (mn - at + 99) / 100 < 4 ? (mn - at + 99) / 100 : 4, 0);
		run(700);
	}
	CHECK(got_files == 1 && last_of(&box)->state == DDS_FAILED);
	mail_n = 0;
	(void)fake_lk_burst(THEIRS, "ZL0TST-9", 60, 43, LKP_MAIL, msg, 90, 0, 1, 0);
	(void)fake_lk_burst(THEIRS, "ZL0TST-9", 61, 44, LKP_OBJECT, msg, 90, 0, 1, 0);
	run(1000);
	CHECK(mail_n == 90 && !strcmp(mail_from, THEIRS) && L.npeers == 2 && !strcmp(L.peer[0].call, THEIRS));
	// one that stops coming is given up after ten minutes. Five at once: the one not heard of for the longest makes room
	(void)fake_lk_burst("ZL3KEA", "ZL0TST-9", 1, 1, LKP_FILE, msg, mn, 0, 4, 0);
	run(1000);
	CHECK(last_of(&box)->state == DDS_COMING);
	run(610000);
	CHECK(last_of(&box)->state == DDS_FAILED && !strcmp(last_of(&box)->why, "It stopped coming"));
	for (int i = 0; i < 6; i++) {
		(void)fake_lk_burst("ZL3KEA", "ZL0TST-9", 10 + i, 10 + i, LKP_FILE, msg, mn, 0, 4, 0);
		run(1000);
	}
	int coming = 0;
	for (int i = 0; i < box.n; i++)
		coming += box.m[i].state == DDS_COMING;
	CHECK(coming == LK_COMING && last_of(&box)[-5].state == DDS_FAILED && last_of(&box)[-4].state == DDS_FAILED);
	// stopped; the cable; off
	file_n = 8000;
	(void)write_to(&box, DDW_LINK, DDK_FILE, 0, THEIRS, "y.bin");
	run(8000);
	CHECK(last_of(&box)->state == DDS_SENDING);
	lk_stop(&L, last_of(&box)->id);
	CHECK(last_of(&box)->state == DDS_FAILED && !strcmp(last_of(&box)->why, "Stopped"));
	(void)write_to(&box, DDW_LINK, DDK_FILE, 0, THEIRS, "z.bin");
	run(12000);
	CHECK(last_of(&box)->state == DDS_SENDING);
	plugged = false;
	run(1000);
	CHECK(last_of(&box)->state == DDS_FAILED && !strcmp(last_of(&box)->why, "The radio stopped answering on the cable"));
	plugged = true;
	run(8000);
	(void)write_to(&box, DDW_LINK, DDK_TEXT, 0, THEIRS, "Back again");
	CHECK(until(last_over, 60000) && last_of(&box)->state == DDS_RECEIVED);
	(void)write_to(&box, DDW_LINK, DDK_TEXT, 0, THEIRS, "Never");
	lk_on(&L, false);
	dm32_lk_on(false);
	run(1000);
	CHECK(last_of(&box)->state == DDS_FAILED && !FD.lk_on);
	lk_on(&L2, false);
	// callsigns
	static const struct { const char *in, *out; } call[] = { { "zl1tst-7", "ZL1TST-7" }, { " ZL1TST ", "ZL1TST" }, { "ZL1TST-0", "ZL1TST" }, { "ZL1TST-", "ZL1TST" }, { "ZL1TST-07", "ZL1TST-7" },
								  { "ZL1TST-16", NULL }, { "ZL1TSTX", NULL }, { "", NULL }, { "ZL1/TST", NULL }, { "ZL1TST-A", NULL }, { "QST", "QST" } };
	for (size_t i = 0; i < sizeof(call) / sizeof(call[0]); i++) {
		char o[11];
		CHECK(lk_norm(o, call[i].in) == (call[i].out != NULL) && (!call[i].out || !strcmp(o, call[i].out)));
	}
}

// ---- Damaged, and made up ---------------------------------------------------------------------------------------------
static void test_damage(void)
{
	static dg_t g;
	static lk_t l;
	static dd_box_t b;
	static dg_out_t o;
	static lk_burst_t bst;
	static const char *const line[] = { "ZL0TST TP1 M 12\nHello there", "ZL0TST TP1 F 13 0 2 500 1234abcd B name.txt\n", "ZL0TST TP1 F 13 1 2 500 1234abcd\n", "ZL0TST TP1 R 101 F miss 3",
					    "ZL0TST TP1 R 100 M", "ZL0TST TP1 T 9 1 4\nxx", "ZL0TST TP1 E\n...." };
	memset(&b, 0, sizeof(b));
	dg_init(&g, &gio_mail, &b, 99);
	dg_radio(&g, "ZL0TST", 5300101, 4, 10);
	dg_on(&g, true);
	lk_init(&l, &lio, &b);
	lk_radio(&l, "ZL0TST-9", 4);
	lk_on(&l, true);
	for (int t = 0; t < 200000; t++) {
		uint8_t p[600];
		const char *s = line[rnd(7)];
		int n = (int)strlen(s);
		memcpy(p, s, (size_t)n);
		if (s[11] == 'F') {
			const int k = strstr(s, " 0 2 ") ? 480 : 20;
			memset(p + n, 'z', (size_t)k);
			n += k;
		}
		for (int i = (int)rnd(4); i > 0; i--)
			p[rnd((uint32_t)n)] = (uint8_t)dice();
		if (rnd(4) == 0)
			n = (int)rnd((uint32_t)n + 1);
		dg_receive(&g, rnd(3) ? 5300102 : rnd(20000000), DG_PORT, (uint16_t)(rnd(50) ? DG_PORT : 7), p, n);
		if (rnd(3) == 0 && dg_next(&g, &o)) {
			if (rnd(3)) {
				dg_handed(&g, &o.ref, o.n);
				if (rnd(3))
					dg_ended(&g, &o.ref, (int)rnd(4), (int)rnd(120));
			} else {
				dg_refused(&g, &o.ref, "no");
			}
		}
		// the link's: headers and blocks with anything in them
		lk_head_t h = { .kind = (uint8_t)rnd(5), .top = (uint8_t)rnd(9), .burst = (uint8_t)rnd(4), .bitmap = (uint16_t)rnd(65536) };
		snprintf(h.src, sizeof(h.src), "%s", rnd(3) ? THEIRS : "zl9xyz");
		snprintf(h.dst, sizeof(h.dst), "%s", rnd(3) ? "ZL0TST-9" : "QST");
		if (rnd(3) == 0)
			lk_header(&l, &h);
		const uint32_t total = rnd(4) ? rnd(700) : rnd(300000);
		const lk_block_t k = { .msg = (uint8_t)rnd(6), .ptype = (uint8_t)rnd(8), .offset = rnd(4) ? rnd(7) * 100 : rnd(300000), .total = total, .n = (int)rnd(101), .data = p };
		lk_block(&l, &k);
		if (rnd(8) == 0 && lk_next(&l, &bst)) {
			if (rnd(5))
				lk_taken(&l);
			else
				lk_refused(&l, "no");
			if (rnd(2))
				lk_ended(&l, rnd(4) != 0);
		}
		if (rnd(40) == 0) {
			dd_msg_t *m = dd_add(&b, (int)rnd(2), true, (int)rnd(3), DDS_QUEUED, utc(), FK.ms);
			if (m) {
				m->peer = 5300102;
				snprintf(m->call, sizeof(m->call), "%s", rnd(4) ? THEIRS : rnd(2) ? "QST" : "not a call");
				snprintf(m->text, sizeof(m->text), "%.*s", (int)rnd(40), "A name or a text, whichever it is to be");
			}
		}
		if (rnd(60) == 0 && b.n)
			dd_delete(&b, b.m[rnd((uint32_t)b.n)].id);
		if (rnd(300) == 0)
			dg_over(&g, "over");
		if (rnd(300) == 0)
			lk_over(&l, "over");
		if (rnd(500) == 0)
			(void)dg_try(&g, rnd(2), 5300102);
		if (rnd(900) == 0) {
			dg_on(&g, false);
			dg_on(&g, true);
			lk_on(&l, false);
			lk_on(&l, true);
		}
		if (rnd(5) == 0) {
			file_n = (int)rnd(12000);
			bring(&g, &l);
		}
		dg_air(&g, g.air_last + rnd(2000));
		dg_tick(&g);
		lk_tick(&l);
		FK.ms += rnd(rnd(50) ? 500 : 200000);
		CHECK(b.n <= DD_MAX && g.nrcpt <= 8 && g.nside <= 8);
	}
	lk_on(&l, false);
	for (int i = 0; i < LK_COMING; i++)	// (what is whole waits for whoever keeps it)
		if (l.in[i].on)
			lk_kept(&l, i, "", "", 0, DDK_FILE, 0, 0, "gone");
}

int main(void)
{
	test_box();
	test_format();
	test_dmr();
	test_link();
	test_damage();
	printf("data through the DM-32UV: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
