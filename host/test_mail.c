// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Mail over the radio: an email as it goes on the air (p4/mailfmt.c), against one that Tropo Pi packed; the lists' JSON (p4/json.c);
// check-ins (p4/maillink.c) with a home station made up from the format alone (fake_home.c), over a channel that loses frames, directly
// and by way of a relay; and the power that mail goes at (dm32_power.c), against the made-up radio. Then damage, everywhere
#include "dm32.h"
#include "dm32_own.h"
#include "fake_dm32.h"
#include "fake_home.h"
#include "json.h"
#include "mailfmt.h"
#include "maillink.h"
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 40) printf("FAILED test_mail.c:%d: %s\n", __LINE__, #x); } } while (0)
static uint32_t seed = 777;
static uint32_t rnd(uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }
uint32_t hw_ms(void) { return FK.ms; }
uint32_t hw_rand(void) { return rnd(0x7FFFFFFF); }

// ---- JSON -------------------------------------------------------------------------------------------------------------
static bool right(const char *t) { return js_open(t, strlen(t)).n > 0; }
static void test_json(void)
{
	static const char *const good[] = { "{}", "[]", " [ ] ", "0", "-12.5e+3", "\"\"", "true", "[1,[2,{\"a\":null}]]", "{\"a\":{\"b\":[1 , 2]} , \"c\":\"\\u0101\\n\\\"\"}" };
	static const char *const bad[] = { "", "{", "[1,]", "[1 2]", "{\"a\"}", "{\"a\":}", "{a:1}", "01", "1.", "-", "+1", "tru", "\"\\x\"", "\"\\u12\"", "\"a", "[1]]", "nul", "{\"a\":1,}",
					   "[[[[[[[[[[1]]]]]]]]]]", "\"\n\"" };
	for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++)
		CHECK(right(good[i]));
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		CHECK(!right(bad[i]));
	static const char t[] = "{\"send\":[[5, 1200,4294967295,\"Tama \\u0101\\ud83d\\ude00 \\\"X\\\"\",\"\"],[6,1]], \"held\":3,\"budget\":73.5,\"direct\":true, \"held\":4}";
	js_t j = js_open(t, strlen(t)), v, l, e, w;
	int64_t n;
	double d;
	char s[40];
	CHECK(js_whole(js_get(j, "held"), 0, 10, &n) && n == 4 && !js_whole(js_get(j, "held"), 0, 3, &n) && !js_get(j, "hel").n && !js_get(j, "send\"").n);
	CHECK(js_number(js_get(j, "budget"), &d) && d == 73.5 && !js_whole(js_get(j, "budget"), 0, 100, &n) && js_true(js_get(j, "direct")) && !js_true(js_get(j, "held")));
	l = js_list(js_get(j, "send"));
	CHECK(js_next(&l, &v));
	e = js_list(v);
	CHECK(js_next(&e, &w) && js_whole(w, 0, 0xFFFF, &n) && n == 5 && js_next(&e, &w) && js_next(&e, &w) && js_whole(w, 0, 0xFFFFFFFF, &n) && n == 0xFFFFFFFF);
	CHECK(js_next(&e, &w) && js_text(w, s, sizeof(s)) && !strcmp(s, "Tama \xC4\x81\xF0\x9F\x98\x80 \"X\"") && js_text(w, s, 7) && !strcmp(s, "Tama ") && js_text(w, s, 8) && !strcmp(s, "Tama \xC4\x81"));
	CHECK(js_next(&e, &w) && js_text(w, s, sizeof(s)) && !s[0] && !js_next(&e, &w) && js_next(&l, &v) && !js_next(&l, &v));
	l = js_list(js_get(j, "held"));
	CHECK(!js_next(&l, &v) && !js_text(js_get(j, "held"), s, sizeof(s)) && !js_get(js_get(j, "held"), "x").n);
	char b[64];
	jw_t k = { b, 0, sizeof(b), false };
	jw_put(&k, "[%d,", 7);
	jw_text(&k, "a\"b\\\n");
	jw_put(&k, "]");
	CHECK(!k.full && !strcmp(b, "[7,\"a\\\"b\\\\\\u000a\"]") && right(b));
	for (int i = 0; i < 20; i++)
		jw_text(&k, "more");
	CHECK(k.full && k.n < sizeof(b));
	for (int i = 0; i < 60000; i++) {	// damaged: whatever it is taken for, nothing past its end is read (the sanitizers would say)
		const size_t len = i % 3 ? strlen(t) : rnd((uint32_t)strlen(t));
		char *c = malloc(len ? len : 1);
		memcpy(c, t, len);
		for (uint32_t x = rnd(4); x && len; x--)
			c[rnd((uint32_t)len)] = i % 2 ? "[]{}\",:\\u0 "[rnd(11)] : (char)rnd(256);
		j = js_open(c, len);
		l = js_list(js_get(j, "send"));
		while (js_next(&l, &v)) {
			e = js_list(v);
			while (js_next(&e, &w)) {
				js_text(w, s, 1 + rnd(sizeof(s)));
				js_whole(w, 0, 99, &n);
				js_number(w, &d);
			}
		}
		free(c);
	}
	checks++;
}

// ---- An email -----------------------------------------------------------------------------------------------------------
static const char pi_made[] =	// what Tropo Pi's mail_format.py made of the one below
	"\x4d\x31\x00\x91\x73\x03\xaa\xb3\x02\x46\x61\x2e\xd0\xf9\x40\xae\x4d\x71\x62\xae\x43\x6a\x05\x30\xb9\xe7\xa4\xea\x25\xe7\xe7\xda\x71\x85\xe4\x5b\x29\x24\x22\x0b\xe9\x28\x24\xc1\xb9"
	"\x79\x55\x5c\xc1\xa5\x49\x59\xa9\xc9\x25\x56\x40\x0f\x03\x83\xf3\xe8\xea\x12\x2e\x97\xc4\x92\x54\x2b\x05\x43\x73\x4b\x0b\x03\x30\xe0\xf2\x05\x26\x67\x2b\x05\x53\x43\x23\x2e\xc7\x82"
	"\x82\x22\xa0\xd7\x81\xb2\x5c\x7e\xf9\x20\x55\xd1\x69\x99\x39\xb9\x7a\xb9\xf9\x65\x3a\x0a\xc6\x0a\xbe\x4e\x3a\x60\xd7\x15\x03\x73\x63\x2c\x17\x97\x47\xa6\x0e\x22\x36\x40\xc1\xad\xc7"
	"\x15\x0c\x0d\x2b\x58\x12\xd3\x81\x84\x64\x70\x62\x2e\x00\x02\x46\x0a\x77\x61\x79\x20\x69\x6e\x2e\x67\x70\x78\x00\x0d\xb3\x29\x29\xca\x2e\x28\xd1\xb7\xb3\x19\xa4\x34\x00\x50\x06\x70"
	"\x2e\x77\x65\x62\x70\x00\x14\x52\x49\x46\x46\x78\x78\x78\x78\x57\x45\x42\x50\x56\x50\x38\x20\x79\x79\x79\x79";
#define NPI ((uint32_t)sizeof(pi_made) - 1)
static void test_format(void)
{
	mf_t e, g;
	uint32_t n = 0;
	size_t k = 0;
	CHECK(NPI == 207 && !mf_open((const uint8_t *)pi_made, NPI, &e));
	CHECK(!strcmp(e.from, "Sam Hill <sam@example.com>") && !strcmp(e.to, "a@example.com, b@example.nz") && !strcmp(e.subject, "The h\xC5\xABt") && e.date == 1798000000u && e.more == 512 && e.approve);
	CHECK(!strcmp(e.notes, "[film.mov, 3 MB, not sent]\n") && !strcmp(e.text, "Hi, all good here.\nSee you tomorrow, love Sam") && e.natt == 2 && !e.left_out);
	CHECK(!e.att[0].photo && !strcmp(e.att[0].name, "way in.gpx") && e.att[1].photo && !strcmp(e.att[1].name, "p.webp") && e.att[1].n == 20 && !memcmp(e.att[1].b, "RIFF", 4));
	uint8_t *f = mf_open_file(e.att[0].b, e.att[0].n, 1000, &k);
	CHECK(f && k == 160 && !memcmp(f, "<trkpt/><trkpt/>", 16));
	free(f);
	uint8_t *b = mf_pack(&e, &n);		// ours of the same is read as the same
	CHECK(b && n < NPI + 12 && !mf_open(b, n, &g) && !strcmp(g.from, e.from) && !strcmp(g.to, e.to) && !strcmp(g.subject, e.subject) && g.date == e.date && g.more == e.more &&
	      g.approve && !strcmp(g.notes, e.notes) && !strcmp(g.text, e.text) && g.natt == 2 && g.att[0].n == e.att[0].n && !memcmp(g.att[0].b, e.att[0].b, g.att[0].n));
	free((void *)g.text);
	free(b);
	free((void *)e.text);
	// as little as there can be, and a file that packing makes no smaller
	memset(&e, 0, sizeof(e));
	b = mf_pack(&e, &n);
	CHECK(b && !mf_open(b, n, &g) && !g.text[0] && !g.natt && !g.subject[0]);
	free((void *)g.text);
	free(b);
	uint8_t raw[300];
	for (size_t i = 0; i < sizeof(raw); i++)
		raw[i] = (uint8_t)rnd(256);
	b = mf_pack_file(raw, sizeof(raw), &n);
	f = b ? mf_open_file(b, n, 300, &k) : NULL;
	CHECK(b && n == 305 && f && k == 300 && !memcmp(f, raw, 300));
	free(f);
	f = b ? mf_open_file(b, n, 299, &k) : NULL;
	CHECK(!f);
	free(b);
	b = mf_pack_file(raw, 0, &n);
	f = b ? mf_open_file(b, n, 10, &k) : NULL;
	CHECK(b && f && !k);
	free(f);
	free(b);
	for (int i = 0; i < 60000; i++) {	// damaged
		uint32_t len = i % 3 ? NPI : rnd(NPI);
		uint8_t *c = malloc(len ? len : 1);
		memcpy(c, pi_made, len);
		for (uint32_t x = rnd(4); x && len; x--)
			c[rnd(len)] = (uint8_t)rnd(256);
		const char *why = mf_open(c, len, &g);
		for (int a = 0; !why && a < g.natt; a++) {
			CHECK(g.att[a].b >= c && g.att[a].b + g.att[a].n <= c + len);
			free(mf_open_file(g.att[a].b, g.att[a].n, 5000, &k));
		}
		if (!why)
			free((void *)g.text);
		free(c);
	}
	// time on the air, as Tropo Pi counts it: (bytes + 4) * 8 * 1.03 / 1200 + 0.25 s
	CHECK(mf_frame_ms(262) == 2077 && mf_pieces(0) == 1 && mf_pieces(232) == 1 && mf_pieces(233) == 2 && mf_air_ms(464) == 2 * 2077 && mf_room(60000) == 28 * 232);
	char a[MF_ADDRESS], list[420], bad[MF_ADDRESS];
	CHECK(mf_address(a, " Sam.H+x@Example.CO.nz ") && !strcmp(a, "sam.h+x@example.co.nz") && mf_address(a, "Sam <s@x.nz>") && !strcmp(a, "s@x.nz"));
	static const char *const no[] = { "", "@", "a@", "@b.c", "a@b", "a@b.", "a@.b", "a@b..c", "a b@c.d", "a@b@c.d", "a@b_c.d", "a,b@c.d", "Sam <>", "a@b.c>" };
	for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++)
		CHECK(!mf_address(a, no[i]));
	CHECK(mf_addresses(list, sizeof(list), "A@b.nz, c@d.nz;a@b.nz  e@f.nz ,", bad) == 3 && !strcmp(list, "a@b.nz, c@d.nz, e@f.nz"));
	CHECK(mf_addresses(list, sizeof(list), "aa@b.nz, a@b.nz", bad) == 2 && !mf_addresses(list, sizeof(list), "a@b.nz, me", bad) && !strcmp(bad, "me") && !mf_addresses(list, sizeof(list), " , ", bad) && !bad[0]);
	CHECK(!mf_addresses(list, sizeof(list), "a@b.nz b@b.nz c@b.nz d@b.nz e@b.nz f@b.nz g@b.nz h@b.nz i@b.nz j@b.nz k@b.nz", bad) && !bad[0]);
	char name[40];
	mf_who("Sam H <s@x.nz>", name, sizeof(name), a, sizeof(a));
	CHECK(!strcmp(name, "Sam H") && !strcmp(a, "s@x.nz"));
	mf_who("s@x.nz", name, sizeof(name), a, sizeof(a));
	CHECK(!strcmp(name, "s@x.nz") && !strcmp(a, "s@x.nz"));
}

// ---- Check-ins: the field, a relay and the home on one channel -------------------------------------------------------------
static uint32_t clk;
typedef struct { int n; uint8_t b[ML_FRAME]; } fr_t;
typedef struct {
	ml_t m;
	fr_t q[ML_PLAN * 2], radio[2];
	int nq, nradio;
	uint32_t next, air;
	bool relay;
} st_t;
static st_t F, Y;			// the field, the relay
static fh_t H;
static fr_t hq[2];
static int nhq;
static struct { uint16_t num; uint32_t crc, n; uint8_t *b; } kept[64];
static int nkept, nhome, results, waits_n, held_n, overs;
static uint32_t at_home[40];
static struct { bool on; uint32_t at; uint16_t num; uint32_t crc; bool ok; } keeping[16];
static bool full;			// there is no room for what comes
static ml_state_t ended;

static uint32_t t_ms(void *c) { (void)c; return clk; }
static uint32_t t_rnd(void *c) { (void)c; return rnd(0x7FFFFFFF); }
static bool t_send(void *c, const uint8_t *f, int n)
{
	st_t *s = c;
	CHECK(s->nq < ML_PLAN * 2 && n > 25 && n <= ML_FRAME);
	s->q[s->nq].n = n;
	memcpy(s->q[s->nq++].b, f, (size_t)n);
	return true;
}
static void t_drop(void *c) { ((st_t *)c)->nq = 0; }
static bool t_have(void *c, uint16_t num, uint32_t crc)
{
	(void)c;
	for (int i = 0; i < nkept; i++)
		if (kept[i].num == num && kept[i].crc == crc)
			return true;
	return false;
}
static void t_came(void *c, const ml_in_t *in)
{
	(void)c;
	CHECK(!t_have(c, in->num, in->crc) && nkept < 64);
	if (!full) {
		kept[nkept].num = in->num;
		kept[nkept].crc = in->crc;
		kept[nkept].n = in->n;
		kept[nkept].b = malloc(in->n);
		memcpy(kept[nkept++].b, in->b, in->n);
	}
	for (int i = 0; i < 16; i++)
		if (!keeping[i].on) {
			keeping[i].on = true;
			keeping[i].at = clk + rnd(3000);
			keeping[i].num = in->num;
			keeping[i].crc = in->crc;
			keeping[i].ok = !full;
			break;
		}
}
static void t_home(void *c, uint32_t row, uint16_t num)
{
	(void)c;
	CHECK((uint16_t)row == num && nhome < 40);
	for (int i = 0; i < nhome; i++)
		CHECK(at_home[i] != row);
	at_home[nhome++] = row;
}
static void t_waits(void *c, const ml_wait_t *w, int n, int held)
{
	(void)c;
	waits_n = n;
	held_n = held;
	for (int i = 0; i < n; i++)
		CHECK(w[i].photo && !w[i].file && w[i].from[0]);
}
static void t_result(void *c, uint16_t num, bool ok, const char *why) { (void)c; results += num == 77 && !ok && !strcmp(why, "no such person"); }
static void t_over(void *c, const ml_state_t *s) { if (c == &F) { ended = *s; overs++; } }
static const ml_io_t t_io = { .ms = t_ms, .rnd = t_rnd, .send = t_send, .drop = t_drop, .have = t_have, .came = t_came, .at_home = t_home, .waits = t_waits, .result = t_result, .over = t_over };

static int losing;			// of a hundred frames
static bool near_;			// the field and the home hear each other
static void call(ax25_addr_t *a, const char *t) { CHECK(ax25_addr_parse(t, strlen(t), a)); }
static ml_setup_t setup(int role, int through)
{
	ml_setup_t s = { .role = (uint8_t)role, .way = ML_FM, .through = (uint8_t)through, .frame_ms = 2600, .air = mf_frame_ms };
	call(&s.field, "ZL1TST-7");
	call(&s.home, "ZL1TST-10");
	call(&s.relay, "ZL1TST-2");
	s.me = role == MLR_RELAY ? s.relay : s.field;
	return s;
}
static void to_all(const uint8_t *f, int n, const void *from)
{
	pk_frame_t g;
	CHECK(pk_decode(f, n, &g) && pk_is_ui(&g) && ml_is(g.info, g.len) && g.pid == AX25_PID_NONE);
	char w[200];
	CHECK(ml_words(&g, w, sizeof(w)) < (int)sizeof(w) && strstr(w, "mail ") && !strchr(w, '?'));
	if (from != &F && (from == &Y || near_) && (int)rnd(100) >= losing)
		ml_receive(&F.m, &g);
	if (from != &Y && Y.relay && (int)rnd(100) >= losing)
		ml_receive(&Y.m, &g);
	if (from != &H && (from == &Y || near_) && (int)rnd(100) >= losing)
		fh_hear(&H, f, n);
}
static void step(void)			// a tenth of a second
{
	static struct { const void *who; fr_t f; uint32_t end; bool on; } air;
	static uint32_t home_at;
	clk += 100;
	for (int i = 0; i < 16; i++)
		if (keeping[i].on && (int32_t)(clk - keeping[i].at) >= 0) {
			keeping[i].on = false;
			ml_kept(&F.m, keeping[i].num, keeping[i].crc, keeping[i].ok);
		}
	for (int k = 0; k < 2; k++) {
		st_t *s = k ? &Y : &F;
		if (k && !Y.relay)
			continue;
		ml_tick(&s->m);
		if (s->nq && s->nradio < 2) {
			const fr_t f = s->q[0];
			memmove(&s->q[0], &s->q[1], sizeof(s->q[0]) * (size_t)--s->nq);
			s->radio[s->nradio++] = f;
			ml_gone(&s->m, f.b, f.n, NULL);
		}
		if (clk % 2000 == 0 && !s->nq && !s->nradio)
			ml_quiet(&s->m);
	}
	if (nhq < 2 && (hq[nhq].n = fh_say(&H, hq[nhq].b)) > 0)
		nhq++;
	if (H.on && H.at == H.nout && !nhq && clk - home_at > 40000 && H.listed) {	// (the field's O was lost: its turn is over all the same)
		home_at = clk;
		fh_quiet(&H);
	}
	if (air.on && (int32_t)(clk - air.end) >= 0) {
		air.on = false;
		to_all(air.f.b, air.f.n, air.who);
		air.end = clk + 200;
		if (air.who != &H)
			home_at = clk;
	} else if (!air.on && (int32_t)(clk - air.end) >= 0) {
		const void *who = F.nradio ? (const void *)&F : Y.nradio ? (const void *)&Y : nhq ? (const void *)&H : NULL;
		if (who) {
			fr_t *q = who == &F ? F.radio : who == &Y ? Y.radio : hq;
			air.f = q[0];
			q[0] = q[1];
			F.nradio -= who == &F;
			Y.nradio -= who == &Y;
			nhq -= who == &H;
			air.who = who;
			air.on = true;
			const uint32_t t = mf_frame_ms(air.f.n);
			air.end = clk + t;
			F.air += who == &F ? t : 0;
			Y.air += who == &Y ? t : 0;
			home_at = clk;
		}
	}
}
static int check_in(const ml_out_t *o, int n)
{
	ml_out_t c[ML_OUT];
	for (int i = 0; i < n; i++) {		// (the engine lets go of the bytes)
		c[i] = o[i];
		c[i].b = malloc(o[i].n);
		memcpy((void *)c[i].b, o[i].b, o[i].n);
	}
	F.air = Y.air = 0;
	const int was = overs;
	CHECK(!ml_start(&F.m, c, n));
	for (uint32_t t = 0; (F.m.on || F.nradio || F.nq) && t < 2000000; t += 100)
		step();
	CHECK(!F.m.on && overs == was + 1 && F.air <= ML_CHECKIN_MS + 500 && Y.air <= ML_CHECKIN_MS + 500);
	for (int i = 0; i < 1000 && (ml_wants(&F.m) || Y.m.on || nhq); i++)
		step();
	CHECK(!ml_wants(&F.m));
	return ended.state;
}

static void test_checkins(void)
{
	static uint8_t mail[40][9000];
	for (int t = 0; t < 260; t++) {
		ml_setup_t s = setup(MLR_FIELD, t % 4 == 0 ? MLT_OFF : t % 4 == 1 ? MLT_ALWAYS : MLT_AUTO);
		losing = t < 40 ? 0 : (int)rnd(45);
		near_ = t % 4 != 1 && t % 4 != 2;
		full = t % 13 == 12;
		memset(&F, 0, sizeof(F));
		memset(&Y, 0, sizeof(Y));
		ml_io_t io = t_io;
		io.ctx = &F;
		ml_init(&F.m, &io);
		ml_set(&F.m, &s);
		io.ctx = &Y;
		ml_init(&Y.m, &io);
		Y.relay = t % 4 != 0;
		s = setup(MLR_RELAY, MLT_OFF);
		ml_set(&Y.m, Y.relay ? &s : NULL);
		fh_init(&H, "ZL1TST-10", "ZL1TST-7");
		H.held = t % 5;
		H.most = 3 + (int)rnd(7);
		snprintf(H.results, sizeof(H.results), "[77, \"failed\", \"no such person\"],[1,\"gone\",\"\"]");
		nkept = nhome = results = 0;
		memset(keeping, 0, sizeof(keeping));
		// some each way, of every length
		ml_out_t o[8];
		const int no = (int)rnd(5), ni = (int)rnd(5);
		uint16_t nums[8];
		for (int i = 0; i < no; i++) {
			memset(&o[i], 0, sizeof(o[i]));
			o[i].row = 65530u + (uint32_t)i + rnd(3) * 65536u;	// (its number is the lower half of that)
			o[i].n = 1 + rnd(rnd(3) ? 700 : 4000);
			for (uint32_t k = 0; k < o[i].n; k++)
				mail[i][k] = (uint8_t)rnd(256);
			o[i].b = mail[i];
		}
		for (int i = 0; i < ni; i++) {
			const uint32_t n = 1 + rnd(rnd(3) ? 700 : 4000);
			for (uint32_t k = 0; k < n; k++)
				mail[20 + i][k] = (uint8_t)rnd(256);
			nums[i] = (uint16_t)(65533 + i);
			fh_put(&H, nums[i], mail[20 + i], n, "Sam", "It's \xC4\x81 \\u0101 one");
		}
		int state = 0, went = 0;
		for (int k = 0; k < 8; k++) {	// again until all of it is there, as somebody would
			ml_out_t left[8];
			int nl = 0;
			for (int i = 0; i < no; i++) {
				bool gone = false;
				for (int h = 0; h < nhome; h++)
					gone |= at_home[h] == o[i].row;
				if (!gone)
					left[nl++] = o[i];
			}
			state = check_in(left, nl);
			went++;
			full = false;
			// whatever is said to be at home is there, to the byte; and the other way
			for (int h = 0; h < nhome; h++)
				for (int i = 0; i < no; i++)
					if (o[i].row == at_home[h]) {
						const fh_mail_t *g = fh_got(&H, (uint16_t)o[i].row);
						CHECK(g && g->n == o[i].n && !memcmp(g->b, o[i].b, g->n));
					}
			for (int i = 0; i < H.nwait; i++) {
				bool here = false;
				for (int j = 0; j < nkept; j++)
					if (kept[j].num == H.wait[i].num) {
						here = true;
						CHECK(kept[j].n == H.wait[i].n && !memcmp(kept[j].b, H.wait[i].b, kept[j].n));
					}
				CHECK(here || !H.wait[i].gone);
			}
			if (nhome == no && nkept == ni && state == MLS_DONE)
				break;
		}
		CHECK(H.ngot <= no);
		if (!losing)
			CHECK(state == MLS_DONE && nhome == no && nkept == ni && went <= 1 + (t % 13 == 12) + (no + ni > 4) + 1);
		if (state == MLS_DONE)
			CHECK(results > 0 && held_n == t % 5);
		if (!losing && t % 4 == 2)
			CHECK(F.m.ask.by_relay && ended.via[0] && ended.budget_ms == 73000);	// (it goes that way at once the next time)
		if (!losing && t % 4 == 3)
			CHECK(!F.m.ask.by_relay && !ended.via[0]);
		for (int j = 0; j < nkept; j++)
			free(kept[j].b);
		ml_set(&F.m, NULL);
		ml_set(&Y.m, NULL);
		fh_free(&H);
		F.nq = F.nradio = Y.nq = Y.nradio = nhq = 0;
		for (int i = 0; i < 40; i++)
			step();
	}
}

// What a check-in does when things go wrong here
static void test_trouble(void)
{
	ml_setup_t s = setup(MLR_FIELD, MLT_OFF);
	ml_io_t io = t_io;
	io.ctx = &F;
	memset(&F, 0, sizeof(F));
	Y.relay = false;
	ml_init(&F.m, &io);
	CHECK(ml_start(&F.m, NULL, 0) != NULL);
	ml_set(&F.m, &s);
	ml_channel(&F.m, false);
	CHECK(ml_start(&F.m, NULL, 0) != NULL);
	ml_channel(&F.m, true);
	fh_init(&H, "ZL1TST-10", "ZL1TST-7");
	losing = 0;
	near_ = true;
	nkept = nhome = 0;
	H.deaf = true;				// nobody there: called four times
	CHECK(check_in(NULL, 0) == MLS_FAILED && strstr(ended.why, "No answer") && F.air < 20000);
	H.deaf = false;
	// a check-in with nothing either way; the radio leaves the channel, refuses a frame, goes away; it is stopped; the settings change
	CHECK(check_in(NULL, 0) == MLS_DONE && !ended.to_send && !ended.to_come && H.byes == 1);
	for (int k = 0; k < 5; k++) {
		CHECK(!ml_start(&F.m, NULL, 0) && ml_start(&F.m, NULL, 0) != NULL);
		for (int i = 0; i < 8; i++)
			step();
		ml_setup_t c = s;
		c.through = MLT_ALWAYS;
		if (k == 0)
			ml_channel(&F.m, false);
		else if (k == 1 && F.nq)
			ml_gone(&F.m, F.q[0].b, F.q[0].n, "not here");
		else if (k == 1)
			ml_failed(&F.m, "The radio didn't send it: not here");
		else if (k == 2)
			ml_failed(&F.m, "The radio has gone");
		else if (k == 3)
			ml_stop(&F.m);
		else
			ml_set(&F.m, &c);
		CHECK(!F.m.on && !F.nq && ended.state == (k < 3 ? MLS_FAILED : MLS_STOPPED) && ended.why[0]);
		ml_channel(&F.m, true);
		for (int i = 0; i < 400; i++)
			step();
	}
	ml_set(&F.m, &s);
	// anything at all on the channel, in the middle of one and out of it, to the field and to a relay
	memset(&Y, 0, sizeof(Y));
	io.ctx = &Y;
	ml_init(&Y.m, &io);
	s = setup(MLR_RELAY, MLT_OFF);
	ml_set(&Y.m, &s);
	Y.relay = true;
	static uint8_t some[3000];
	for (size_t i = 0; i < sizeof(some); i++)
		some[i] = (uint8_t)rnd(256);
	fh_put(&H, 5, some, 2500, "Kim", "x");
	fr_t seen[24] = { { 0 } };
	int ns = 0, starts = 0;
	for (int i = 0; i < 120000; i++) {
		if (!F.m.on && rnd(200) == 0) {
			ml_out_t o = { .row = 9, .b = malloc(1500), .n = 1500 };
			memcpy((void *)o.b, some, 1500);
			nkept = nhome = 0;
			starts += !ml_start(&F.m, &o, 1);
		}
		if (F.nq && ns < 24)
			seen[ns++] = F.q[0];
		else if (F.nq)
			seen[rnd(24)] = F.q[0];
		step();
		if (!ns)
			continue;
		fr_t f = seen[rnd((uint32_t)ns)];
		pk_frame_t g;
		if (rnd(3) == 0 && pk_decode(f.b, f.n, &g)) {	// ... from the home, one way or the other
			ax25_addr_t a = g.src;
			g.src = g.dst;
			g.dst = a;
			g.ndigi = (uint8_t)rnd(2);
			g.digi[0] = s.relay;
			g.digi[0].h = rnd(2);
			static uint8_t info[300];
			memcpy(info, g.info, g.len);
			if (g.len > 7 && rnd(4)) {
				info[5] = (uint8_t)"HLPOB"[rnd(5)];
				info[6] = (uint8_t)(F.m.id >> 8);
				info[7] = (uint8_t)F.m.id;
				info[8] = F.m.turn;
			}
			g.info = info;
			f.n = pk_encode(&g, f.b, ML_FRAME);
		}
		for (uint32_t x = rnd(3); x && f.n; x--)
			f.b[14 + rnd((uint32_t)f.n - 14)] = (uint8_t)rnd(256);
		if (f.n && pk_decode(f.b, rnd(8) ? f.n : 14 + (int)rnd((uint32_t)f.n - 13), &g)) {
			ml_receive(&F.m, &g);
			ml_receive(&Y.m, &g);
		}
	}
	CHECK(starts > 20);
	for (int j = 0; j < nkept; j++)
		free(kept[j].b);
	nkept = 0;
	ml_set(&F.m, NULL);
	ml_set(&Y.m, NULL);
	fh_free(&H);
}

// ---- The power --------------------------------------------------------------------------------------------------------------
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
static int using_;			// how mail has the radio
static dm_power_hold_t written;		// what was written down last
static int writes, sets_then;
static int p_use(void) { return using_; }
static void p_keep(const dm_power_hold_t *h)
{
	written = *h;
	writes++;
	if (h->how)
		sets_then = (int)FK.power_sets;	// (before the radio is touched)
}
static void run(uint32_t ms)
{
	for (const uint32_t end = FK.ms + ms; (int32_t)(FK.ms - end) < 0;) {
		const uint32_t w = dm32_step();
		FK.ms += w < 5 ? 5 : w > 20 ? 20 : w;
	}
}
static dm_power_t seen(void)
{
	dm_power_t p;
	dm32_power(&p);
	return p;
}
static void put_in(void)		// a radio on the cable
{
	plugged = false;
	run(1500);
	plugged = true;
	run(3000);
}
static uint32_t waited(void)		// how long one of mail's frames waits for its power
{
	const uint32_t t = FK.ms;
	while (dm32_power_wait() && FK.ms - t < 9000)
		run(20);
	return FK.ms - t;
}
static void test_power(void)
{
	static const dm_hw_t hw = { { port_read, port_write, port_drop, port_ms, NULL, NULL }, cable, utc, NULL, NULL, NULL };
	static const dm_power_io_t io = { p_use, p_keep };
	const dm_power_hold_t none = { 0 };
	fake_reset();
	dm32_init(&hw);
	dm32_power_io(&io, &none);
	dm32_want(true);
	put_in();
	// the radio's own: nothing is changed, and the page can say what that is
	dm32_power_want(-1, DMP_APRS);
	dm32_watch(DMW_MAIL);
	using_ = DMP_APRS;
	run(3000);
	CHECK(!waited() && !FK.power_sets && !writes && seen().known && seen().count == 5 && seen().own == 3 && !seen().held);
	FK.aprs_power = 2;
	run(31000);
	CHECK(seen().own == 1);
	using_ = DMP_NONE;
	// a level: on the radio before mail's first frame, and written down before that; its own back some seconds after its last
	dm32_power_want(4, DMP_APRS);
	run(2000);
	CHECK(FK.aprs_power == 2 && !FK.power_sets);
	using_ = DMP_APRS;
	CHECK(waited() < 1500 && FK.aprs_power == 5 && FK.power_sets == 1 && sets_then == 0 && written.how == DMP_APRS && written.was == 2 && written.set == 5 && written.radio[0]);
	run(300);
	CHECK(seen().held && seen().own == 1 && !waited());
	using_ = DMP_NONE;
	run(2000);
	CHECK(FK.aprs_power == 5);		// (a gap isn't the end)
	using_ = DMP_APRS;
	run(3000);
	using_ = DMP_NONE;
	run(6000);
	CHECK(FK.aprs_power == 2 && FK.power_sets == 2 && written.how == DMP_NONE && !seen().held);
	// whoever changes it on the radio meanwhile keeps that; and one that is there already is left alone
	using_ = DMP_APRS;
	CHECK(waited() < 1500 && FK.aprs_power == 5);
	FK.aprs_power = 1;
	using_ = DMP_NONE;
	run(8000);
	CHECK(FK.aprs_power == 1 && written.how == DMP_NONE);
	FK.aprs_power = 5;
	const uint32_t sets = FK.power_sets;
	using_ = DMP_APRS;
	CHECK(waited() < 1500);
	using_ = DMP_NONE;
	run(8000);
	CHECK(FK.aprs_power == 5 && FK.power_sets == sets);
	// the cable pulled out in the middle; the P4 switched off in the middle: put back when the radio is there again
	FK.aprs_power = 3;
	using_ = DMP_APRS;
	CHECK(waited() < 1500 && FK.aprs_power == 5 && written.was == 3);
	using_ = DMP_NONE;
	put_in();
	CHECK(FK.aprs_power == 5);
	run(12000);
	CHECK(FK.aprs_power == 3);
	using_ = DMP_APRS;
	CHECK(waited() < 1500 && FK.aprs_power == 5);
	using_ = DMP_NONE;
	const dm_power_hold_t kept_ = written;
	dm32_power_io(&io, &kept_);
	put_in();
	run(12000);
	CHECK(FK.aprs_power == 3 && written.how == DMP_NONE);
	dm_power_hold_t other = kept_;		// ... but not on another radio
	snprintf(other.radio, sizeof(other.radio), "somebody else's");
	dm32_power_io(&io, &other);
	FK.aprs_power = 5;
	put_in();
	run(15000);
	CHECK(FK.aprs_power == 5);
	FK.aprs_power = 0;
	// DMR data: the power where it is, a step at a time round and round; not where it isn't any more
	dm32_power_want(0, DMP_HERE);
	using_ = DMP_HERE;
	CHECK(waited() < 1500 && FK.level == 0 && FK.aprs_power == 0);
	run(1000);
	CHECK(seen().held && seen().own == 3);
	using_ = DMP_NONE;
	run(6000);
	CHECK(FK.level == 3);
	using_ = DMP_HERE;
	CHECK(waited() < 1500 && FK.level == 0);
	FK.vfo = true;				// the owner goes to the VFO, that is at the same power by its own
	using_ = DMP_NONE;
	run(8000);
	CHECK(FK.level == 0 && written.how == DMP_NONE);
	FK.vfo = false;
	FK.level = 3;
	// a radio that says busy now and then; one whose firmware can't: mail goes on at its own, and the page says so
	dm32_power_want(1, DMP_APRS);
	FK.busy = 6;
	using_ = DMP_APRS;
	CHECK(waited() < 2500 && FK.aprs_power == 2);
	using_ = DMP_NONE;
	run(8000);
	CHECK(FK.aprs_power == 0);
	FK.aprs_power = -1;
	using_ = DMP_APRS;
	CHECK(waited() < 3500 && !dm32_power_wait() && strstr(seen().note, "update Tropo"));
	using_ = DMP_NONE;
	run(8000);
	FK.aprs_power = 0;
	FK.on = false;				// ... and one that doesn't answer: mail's frames don't wait for ever
	using_ = DMP_APRS;
	CHECK(waited() <= 4500);
	FK.on = true;
	using_ = DMP_NONE;
	run(20000);
	CHECK(FK.aprs_power == 0);
	dm32_want(false);
	run(500);
}

int main(void)
{
	test_json();
	test_format();
	test_checkins();
	test_trouble();
	test_power();
	printf("mail: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
