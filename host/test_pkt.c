// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Packet radio's engine (main/p4/pkt.c) against itself: two of them over a channel that takes its time, loses frames and
// repeats some, talking to each other and to each other's mailbox. And its frames, against bytes written out here
#include "pkt.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int bad, checks;
#define CHECK(x) do { checks++; if (!(x)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static uint32_t ms = 1000, seed = 1;
static uint32_t rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

// ---- A station ----------------------------------------------------------------------------------------------------
typedef struct { int n; uint8_t b[PK_FRAME_MAX]; } fr_t;
#define QUEUE 64
typedef struct {
	pk_t e;
	pb_t box;
	fr_t q[QUEUE];
	int nq;
	char log[65536];		// the terminal, a line each: a letter for what it is, and the line
	int nlog;
	int heard, memos, mails, aprs, frames;
} st_t;
static st_t A, B;

static bool send(void *c, const uint8_t *f, int n)
{
	st_t *s = c;
	CHECK(s->nq < QUEUE && n <= PK_FRAME_MAX);
	s->q[s->nq].n = n;
	memcpy(s->q[s->nq++].b, f, (size_t)n);
	return true;
}
static uint32_t clock_ms(void *c) { (void)c; return ms; }
static uint32_t dice(void *c) { (void)c; return rnd(); }
static uint32_t utc(void *c) { (void)c; return 851000000u; }
static void when(void *c, char *b, size_t n, uint32_t t) { (void)c; snprintf(b, n, "%u", (unsigned)(t - 850999900u)); }
static void line(void *c, int kind, const char *peer, const char *t, int n, bool more, bool open)
{
	st_t *s = c;
	(void)peer;
	(void)open;
	CHECK(s->nlog + n + 3 < (int)sizeof(s->log));
	int at = s->nlog;
	if (more) {			// on from the last one that came, whatever has been said since
		int k = s->nlog - 1;
		CHECK(kind == PKL_RX);
		for (at = k; k > 0; k--)
			if (s->log[k] == '\n')
				at = k;
			else if (s->log[k] == 'r' && s->log[k - 1] == '\n')
				break;
		memmove(s->log + at + n, s->log + at, (size_t)(s->nlog - at) + 1);
		memcpy(s->log + at, t, (size_t)n);
		s->nlog += n;
		return;
	}
	s->log[at++] = "srtuo"[kind];
	memcpy(s->log + at, t, (size_t)n);
	at += n;
	s->log[at++] = '\n';
	s->log[at] = 0;
	s->nlog = at;
}
static void frame(void *c, bool ours, const pk_frame_t *f, const uint8_t *raw, int n) { (void)ours; (void)f; (void)raw; (void)n; ((st_t *)c)->frames++; }
static void heard(void *c, const pk_frame_t *f) { (void)f; ((st_t *)c)->heard++; }
static int what(void *c, const pk_frame_t *f)
{
	(void)c;
	return f->len > 4 && !memcmp(f->info, "VMEM", 4) ? PKW_MEMO : f->len > 4 && !memcmp(f->info, "MAIL", 4) ? PKW_MAIL : PKW_NONE;
}
static void taken(void *c, int w, const pk_frame_t *f) { (void)f; if (w == PKW_MEMO) ((st_t *)c)->memos++; else ((st_t *)c)->mails++; }
static void ui(void *c, const pk_frame_t *f) { (void)f; ((st_t *)c)->aprs++; }
static void moved(void *c) { (void)c; }

static void start(st_t *s, const char *call)
{
	static const pk_io_t io = { .send = send, .ms = clock_ms, .rnd = dice, .utc = utc, .when = when, .line = line, .frame = frame, .heard = heard,
				    .what = what, .taken = taken, .ui = ui, .moved = moved };
	pk_io_t own = io;
	pb_clear(&s->box);
	memset(s, 0, sizeof(*s));
	own.ctx = s;
	pk_init(&s->e, &own, &s->box);
	pk_call(&s->e, call);
	pk_power(&s->e, true);
}

// ---- The air ------------------------------------------------------------------------------------------------------
static int lose;			// of a hundred frames
static struct { uint32_t at; st_t *to; fr_t f; } flying[16];
static int nfly;
static uint32_t busy;
static void air(int seconds)
{
	for (const uint32_t end = ms + (uint32_t)seconds * 1000u; ms < end;) {
		ms += 50;
		for (int i = 0; i < nfly;) {
			if (flying[i].at > ms) {
				i++;
				continue;
			}
			fr_t f = flying[i].f;
			st_t *to = flying[i].to;
			memmove(&flying[i], &flying[i + 1], sizeof(flying[0]) * (size_t)(--nfly - i));
			pk_receive(&to->e, f.b, f.n);
		}
		for (int k = 0, first = (int)(rnd() & 1); k < 2 && ms >= busy; k++) {
			st_t *s = (k ^ first) ? &B : &A;
			uint32_t t = ms + 300;
			for (int n = 0; n < 2 && s->nq; n++) {
				t += (uint32_t)s->q[0].n * 20 / 3 + 20;
				const int times = (int)(rnd() % 100) < lose ? 0 : (int)(rnd() % 600) < lose ? 2 : 1;
				for (int j = 0; j < times && nfly < 16; j++, nfly++) {
					flying[nfly].at = t + 40u * (unsigned)j;
					flying[nfly].to = s == &A ? &B : &A;
					flying[nfly].f = s->q[0];
				}
				memmove(&s->q[0], &s->q[1], sizeof(s->q[0]) * (size_t)--s->nq);
				busy = t + 200;
			}
		}
		pk_tick(&A.e);
		pk_tick(&B.e);
	}
}
static bool until(int seconds, bool (*done)(void))
{
	for (int i = 0; i < seconds && !done(); i++)
		air(1);
	return done();
}
static bool up(void) { return A.e.link[0].state == PK_UP && B.e.link[0].state == PK_UP; }
static bool down(void) { return A.e.link[0].state == PK_OFF && B.e.link[0].state == PK_OFF; }
static bool quiet(void) { return !up() || (!pk_waiting(&A.e.link[0]) && !pk_waiting(&B.e.link[0]) && !nfly && !A.nq && !B.nq); }
static bool a_down(void) { return A.e.link[0].state == PK_OFF; }
static const char *want;
static bool a_saw(void) { return strstr(A.log, want) || a_down(); }

// ---- Frames -------------------------------------------------------------------------------------------------------
static void test_frames(void)
{
	// ZL1ABC-7 to ZL2BBS-1 through ZL2DIG, repeated: an I frame with N(S) 3, N(R) 5 and the poll bit
	static const uint8_t raw[] = { 'Z' << 1, 'L' << 1, '2' << 1, 'B' << 1, 'B' << 1, 'S' << 1, 0xE0 | 1 << 1, 'Z' << 1, 'L' << 1, '1' << 1,
				       'A' << 1, 'B' << 1, 'C' << 1, 0x60 | 7 << 1, 'Z' << 1, 'L' << 1, '2' << 1, 'D' << 1, 'I' << 1, 'G' << 1,
				       0xE0 | 1, 5 << 5 | 0x10 | 3 << 1, 0xF0, 'h', 'i', '\r', 'y', 'o', 'u', '\r' };
	pk_frame_t f;
	char t[300];
	uint8_t b[PK_FRAME_MAX];
	CHECK(pk_decode(raw, sizeof(raw), &f) && f.command && f.ndigi == 1 && f.digi[0].h && f.len == 7 && !strcmp(pk_kind(&f), "I"));
	pk_monitor(&f, t, sizeof(t));
	CHECK(!strcmp(t, "ZL1ABC-7>ZL2BBS-1,ZL2DIG*: <I C S3 R5 P> hi | you"));
	pk_monitor(&f, t, 30);
	CHECK(strlen(t) == 29);
	CHECK(pk_encode(&f, b, sizeof(b)) == (int)sizeof(raw) && !memcmp(b, raw, sizeof(raw)));
	CHECK(pk_encode(&f, b, (int)sizeof(raw) - 1) == 0);
	CHECK(!pk_decode(raw, 21, &f) && !pk_decode(raw, 22, &f) && pk_decode(raw, 23, &f) && f.len == 0);
	uint8_t rr[15];
	memcpy(rr, raw, 14);
	rr[6] = 0x60 | 1 << 1;		// a response, and no digipeater
	rr[13] = 0xE0 | 7 << 1 | 1;
	rr[14] = 6 << 5 | 0x10 | PK_RR;
	CHECK(pk_decode(rr, 15, &f) && !f.command && f.ndigi == 0 && f.len == 0);
	pk_monitor(&f, t, sizeof(t));
	CHECK(!strcmp(t, "ZL1ABC-7>ZL2BBS-1: <RR R R6 F>"));
	// the ways somebody types digipeaters
	ax25_addr_t d[AX25_MAX_DIGIS];
	uint8_t n;
	CHECK(pk_path("", d, &n) && n == 0);
	CHECK(pk_path(" via zl2dig, WIDE1-1 ", d, &n) && n == 2 && !strcmp(d[0].call, "ZL2DIG") && d[1].ssid == 1);
	CHECK(!pk_path("ZL2DIG,no-good", d, &n) && !pk_path("A B C D E F G H I", d, &n));
	// anything at all that comes
	for (int i = 0; i < 200000; i++) {
		int k = (int)(rnd() % 60);
		memcpy(b, raw, sizeof(raw));
		for (int j = 0; j < 4; j++)
			b[rnd() % 60] = (uint8_t)rnd();
		if (pk_decode(b, k, &f)) {
			pk_monitor(&f, t, 20 + rnd() % 200);
			CHECK(f.info >= b && f.info + f.len == b + k);
		}
	}
}

// ---- One terminal to another --------------------------------------------------------------------------------------
static int lines_of(const char *log, char kind, char *to)	// the ones of a kind, one after another
{
	int n = 0;
	*to = 0;
	for (const char *p = log; *p;) {
		const char *e = strchr(p, '\n');
		if (*p == kind) {
			strncat(to, p, (size_t)(e - p) + 1);
			to[strlen(to) - (size_t)(e - p) - 1] = ' ';
			n++;
		}
		p = e + 1;
	}
	return n;
}

static void test_talk(int loss, unsigned s)
{
	static char said[65536], came[65536];
	seed = s * 7919 + (unsigned)loss;
	lose = loss;
	nfly = 0;
	start(&A, "ZL1TST-7");
	start(&B, "ZL2TDK");
	CHECK(!strcmp(pk_connect(&A.e, "ZL1TST", ""), "That is your own callsign"));
	CHECK(pk_connect(&A.e, "ZL2-TDK", "") && pk_connect(&A.e, "ZL2TDK", "ZL2DIG;"));
	CHECK(!pk_connect(&A.e, "zl2tdk ", "") && pk_connect(&A.e, "ZL2TDK", ""));
	const bool linked = until(400, up);
	CHECK(linked || loss > 20);
	if (!linked)
		return;
	for (int i = 0; i < 24; i++) {
		char t[256];
		int n = (int)(rnd() % 8);
		n = n == 0 ? 0 : n == 1 ? 127 : n == 2 ? 128 : n == 3 ? 129 : n == 4 ? 255 : (int)(rnd() % 80);
		for (int k = 0; k < n; k++)
			t[k] = (char)('a' + rnd() % 26);
		t[n] = 0;
		CHECK(!pk_say(i & 1 ? &A.e : &B.e, t));
		air((int)(rnd() % 12));
	}
	until(4000, quiet);
	air(25);
	if (!up()) {
		CHECK(loss > 20);
		return;
	}
	CHECK(lines_of(A.log, 't', said) == 12 && lines_of(B.log, 'r', came) == 12 && !strcmp(said, came));
	CHECK(lines_of(B.log, 't', said) == 12 && lines_of(A.log, 'r', came) == 12 && !strcmp(said, came));
	pk_disconnect(&B.e);
	CHECK(until(250, down) || loss);
	CHECK(strstr(A.log, "Disconnected from ZL2TDK") || loss);
}

// ---- One in the other's mailbox -----------------------------------------------------------------------------------
static void test_box(int loss, unsigned s)
{
	static const struct { const char *type, *want; } go[] = {
		{ NULL, "1 message for you. H for help." }, { "l", "Meeting" }, { "R 1", "[End of message 1]" }, { "R 2", "No message 2 for you" },
		{ "R x", "No message x for you" }, { "?", "K n      delete" }, { "S zl2tdk", "Subject:" }, { "  Re: meeting ", "Enter the message" },
		{ "", NULL }, { "I'll be there", NULL }, { "  with two radios", NULL }, { "", NULL }, { " /ex ", "Message 3 saved for ZL2TDK" },
		{ "S no-call", "CALL is a callsign, like ZL2TDK" }, { "S", "Subject:" }, { "To the owner", "Enter" }, { "x\x1A", "Message 4 saved for ZL2TDK" },
		{ "frobnicate", "FROBNICATE? H for help" }, { "K 2", "No message 2 of yours" }, { "k 1", "Message 1 deleted" }, { "b", "73, goodbye" },
	};
	seed = s * 104729 + (unsigned)loss;
	lose = loss;
	nfly = 0;
	start(&A, "ZL1TST-9");
	start(&B, "ZL2TDK");
	CHECK(pb_add(&B.box, 851000000u, "ZL2TDK", "ZL1TST", "Meeting", "Sunday at ten\nBring a radio", 27) == 1);
	CHECK(pb_add(&B.box, 851000000u, "ZL2TDK", "ZL9XYZ", "Private", "not for you", 11) == 2);
	CHECK(!pk_connect(&A.e, "ZL2TDK-1", ""));
	for (size_t i = 0; i < sizeof(go) / sizeof(go[0]); i++) {
		A.log[0] = 0, A.nlog = 0;
		if (go[i].type)
			CHECK(!pk_say(&A.e, go[i].type));
		if (go[i].want) {
			want = go[i].want;
			const bool saw = until(1500, a_saw) && strstr(A.log, want);
			CHECK(saw || loss > 20);
			if (!saw) {
				if (loss <= 20)
					printf("  %d%% lost, %u: no '%s' after '%s', but: %s\n", loss, s, want, go[i].type ? go[i].type : "", A.log);
				return;
			}
		}
		if (i == 2)
			CHECK(strstr(A.log, "rMsg 1 from ZL2TDK to ZL1TST, 100\nrSubject: Meeting\nr\nrSunday at ten\nrBring a radio\nr") != NULL &&
			      pb_get(&B.box, 1)->read);
	}
	CHECK(until(300, a_down) || loss);
	CHECK(B.box.n == 3 && B.box.last == 4 && !pb_get(&B.box, 1) && !strstr(A.log, "not for you"));
	const pb_msg_t *m = pb_get(&B.box, 3);
	CHECK(m && !strcmp(m->from, "ZL1TST") && !strcmp(m->to, "ZL2TDK") && !strcmp(m->subject, "Re: meeting") && !m->read &&
	      !strcmp(m->body, "I'll be there\n  with two radios"));
	m = pb_get(&B.box, 4);
	CHECK(m && !strcmp(m->subject, "To the owner") && !strcmp(m->body, "x"));
	// as a file, and back; and with any byte of it wrong, or not all of it there, nothing is taken
	static uint8_t file[PB_FILE];
	static pb_t back;
	const int n = pb_pack(&B.box, file, sizeof(file));
	CHECK(n > 0 && pb_pack(&B.box, file, 100) == 0 && pb_unpack(&back, file, n));
	CHECK(back.n == 3 && back.last == 4 && back.m[2].n == 1 && !strcmp(back.m[1].body, m[-1].body) && back.m[1].utc == 851000000u);
	const uint32_t was = back.serial;
	for (int i = 0; i < n; i++) {
		file[i] ^= 0x20;
		CHECK(!pb_unpack(&back, file, n));
		file[i] ^= 0x20;
		CHECK(!pb_unpack(&back, file, i));
	}
	CHECK(back.n == 3 && back.serial == was);
	pb_clear(&back);
}

// ---- The rest -----------------------------------------------------------------------------------------------------
static bool out_has(st_t *s, const char *what_)
{
	for (int i = 0; i < s->nq; i++) {
		pk_frame_t f;
		char t[400];
		if (pk_decode(s->q[i].b, s->q[i].n, &f)) {
			pk_monitor(&f, t, sizeof(t));
			if (strstr(t, what_))
				return true;
		}
	}
	return false;
}
static void from(st_t *s, const char *src, const char *dst, const char *via, uint8_t control, bool command, const char *text)
{
	pk_frame_t f = { .command = command, .control = control, .pid = 0xF0, .info = (const uint8_t *)text, .len = (uint16_t)strlen(text) };
	uint8_t b[PK_FRAME_MAX];
	ax25_addr_parse(src, strlen(src), &f.src);
	ax25_addr_parse(dst, strlen(dst), &f.dst);
	const bool through = strchr(via, '*') != NULL;
	char way[64];
	snprintf(way, sizeof(way), "%.*s", (int)strcspn(via, "*"), via);
	CHECK(pk_path(way, f.digi, &f.ndigi));
	for (int i = 0; i < f.ndigi; i++)
		f.digi[i].h = through;
	const int n = pk_encode(&f, b, sizeof(b));
	CHECK(n > 0);
	pk_receive(&s->e, b, n);
}

static void test_rest(void)
{
	nfly = 0;
	lose = 0;
	start(&A, "ZL1TST-7");
	// what is said to everyone, heard and sent
	from(&A, "ZL2TDK", "CQ", "", PK_UI, true, "hello\r\nall\r");
	CHECK(!strcmp(A.log, "uhello\nall\n") && A.heard == 1 && A.aprs == 1);
	from(&A, "ZL2TDK", "APRS", "WIDE1-1", PK_UI, true, "!3747.21S/17516.76E-");
	CHECK(A.heard == 2 && A.aprs == 2 && strlen(A.log) == 11);
	from(&A, "ZL1TST-9", "APRS", "ZL2DIG*", PK_UI, true, "!3747.21S/17516.76E-");	// (another of our own: on the map, and not somebody heard)
	CHECK(A.heard == 2 && A.aprs == 3);
	from(&A, "ZL2TDK", "CQ", "ZL2DIG", PK_UI, true, "not yet");	// not through its digipeater
	CHECK(strlen(A.log) == 11 && A.heard == 3);
	from(&A, "ZL2TDK", "VMEMO", "", PK_UI, true, "VMEM\x01...");
	from(&A, "ZL1TST-11", "ZL1TST-7", "", PK_UI, true, "MAIL\x01...");
	CHECK(A.memos == 1 && A.mails == 1 && strlen(A.log) == 11);
	pk_setup_t set = A.e.set;
	CHECK(pk_path("ZL2DIG", set.via, &set.nvia));
	pk_set(&A.e, &set);
	A.nq = 0;
	CHECK(!pk_say(&A.e, "good morning") && A.nq == 1 && out_has(&A, "ZL1TST>CQ,ZL2DIG: <UI C> good morning"));
	CHECK(!strcmp(pk_say(&A.e, "  "), "Nothing to send") && A.nq == 1);
	// nobody by that number here; and the mailbox off, busy, with both of its places taken
	A.nq = 0;
	from(&A, "ZL2TDK", "ZL1TST-5", "", PK_SABM | PK_PF, true, "");
	CHECK(A.nq == 0);
	from(&A, "ZL2TDK", "ZL1TST-1", "ZL2DIG*", PK_DISC | PK_PF, true, "");
	CHECK(A.nq == 1 && out_has(&A, "ZL1TST-1>ZL2TDK,ZL2DIG: <DM R F>"));
	A.nq = 0;
	for (int i = 0; i < 3; i++) {
		char c[8];
		snprintf(c, sizeof(c), "ZL%dTDK", i + 2);
		from(&A, c, "ZL1TST-1", "", PK_SABM | PK_PF, true, "");
	}
	CHECK(A.e.link[1].state == PK_UP && A.e.link[2].state == PK_UP && out_has(&A, "ZL1TST-1>ZL4TDK: <DM R F>"));
	A.nq = 0;
	set.box_on = false;
	pk_set(&A.e, &set);
	CHECK(A.e.link[1].state == PK_ENDING && out_has(&A, "ZL1TST-1>ZL2TDK: <DISC C P>"));
	from(&A, "ZL2TDK", "ZL1TST-1", "", PK_UA | PK_PF, false, "");
	CHECK(A.e.link[1].state == PK_OFF && A.e.link[2].state == PK_ENDING);
	A.nq = 0;
	from(&A, "ZL9TDK", "ZL1TST-1", "", PK_SABM | PK_PF, true, "");
	CHECK(A.nq == 1 && out_has(&A, "ZL1TST-1>ZL9TDK: <DM R F>"));
	// the terminal is called; and while it is busy, another isn't let in
	from(&A, "ZL2TDK", "ZL1TST", "", PK_SABM | PK_PF, true, "");
	from(&A, "ZL3TDK", "ZL1TST", "", PK_SABM | PK_PF, true, "");
	CHECK(A.e.link[0].state == PK_UP && strstr(A.log, "*** Connected to ZL2TDK") && strstr(A.log, "ZL3TDK tried to connect") &&
	      out_has(&A, "ZL1TST>ZL3TDK: <DM R F>"));
	// a prompt with no end to its line shows once it is quiet; the rest of a line goes on from what was shown
	A.nlog = 0, A.log[0] = 0;
	from(&A, "ZL2TDK", "ZL1TST", "", 0 << 1, true, "BBS>");
	CHECK(!A.log[0]);
	B.nq = 0;
	air(2);
	CHECK(!strcmp(A.log, "rBBS>\n"));
	from(&A, "ZL2TDK", "ZL1TST", "", 1 << 1, true, " ready\rnext");
	CHECK(!strcmp(A.log, "rBBS> ready\n"));
	// the radio goes, or packet is turned off: it is over at once, with nothing sent
	A.nq = 0;
	pk_power(&A.e, false);
	CHECK(A.e.link[0].state == PK_OFF && A.nq == 0 && strstr(A.log, "rnext\ns*** Disconnected from ZL2TDK: packet was turned off"));
	from(&A, "ZL2TDK", "ZL1TST", "", PK_SABM | PK_PF, true, "");
	from(&A, "ZL2TDK", "VMEMO", "", PK_UI, true, "VMEM\x01...");	// (on for a memo alone: nobody is answered)
	CHECK(A.nq == 0 && A.e.link[0].state == PK_OFF && A.memos == 2);
	pk_power(&A.e, true);
	// a beacon: the first after a minute, then each at its time
	set.beacon_min = 10;
	snprintf(set.beacon, sizeof(set.beacon), "ZL1TST in Hamilton");
	pk_set(&A.e, &set);
	A.nq = 0;
	const int f0 = A.frames;
	A.e.known = true;
	for (int i = 0; i < 3650; i++) {
		ms += 1000;
		pk_tick(&A.e);
		if (A.nq) {
			CHECK(out_has(&A, "ZL1TST>BEACON,ZL2DIG: <UI C> ZL1TST in Hamilton"));
			A.nq = 0;
		}
	}
	CHECK(A.frames - f0 == 6);
	// no answer at all: ten more tries, then it is given up
	CHECK(!pk_connect(&A.e, "ZL3TDK", ""));
	int calls = 0;
	for (int i = 0; i < 400 && A.e.link[0].state != PK_OFF; i++) {
		ms += 1000;
		pk_tick(&A.e);
		calls += out_has(&A, "<SABM C P>");
		A.nq = 0;
	}
	CHECK(calls == 11 && strstr(A.log, "*** No link to ZL3TDK: no answer"));
	// the callsign changes under it
	CHECK(!pk_connect(&A.e, "ZL3TDK", ""));
	pk_call(&A.e, "ZL9TST");
	CHECK(A.e.link[0].state == PK_OFF && strstr(A.log, "the radio's callsign has changed") && pk_mine(&A.e, "ZL9TST-3") && !pk_mine(&A.e, "ZL9TS"));
	pk_call(&A.e, "");
	CHECK(!A.e.known && pk_connect(&A.e, "ZL3TDK", "") && pk_say(&A.e, "hello"));
	// a mailbox that is full
	pk_call(&A.e, "ZL1TST");
	for (int i = 0; i < PB_MAX + 5; i++)
		CHECK((pb_add(&A.box, 1, "ZL2TDK", "ZL1TST", "x", "y", 1) != 0) == (i < PB_MAX));
	CHECK(pb_delete(&A.box, 3) && !pb_delete(&A.box, 3) && pb_add(&A.box, 1, "ZL2TDK", "ZL1TST", "x", "y", 1) == PB_MAX + 1);
	pb_clear(&A.box);
	static char big[PB_BODY + 100];
	memset(big, 'x', sizeof(big));
	int n = 0;
	while (pb_add(&A.box, 1, "ZL2TDK", "ZL1TST", "x", big, sizeof(big)))
		n++;
	CHECK(n == PB_ALL / PB_BODY && A.box.m[0].n == PB_BODY);
	// anything at all, whatever is going on
	static const char typed[] = "S ZL2TDK\rx\r/EX\rL\rR 1\rB\r";
	for (int i = 0; i < 300000; i++) {
		uint8_t b[80];
		pk_frame_t f = { .command = rnd() & 1, .control = (uint8_t)rnd(), .pid = 0xF0, .info = (const uint8_t *)typed, .len = (uint16_t)(rnd() % sizeof(typed)) };
		snprintf(f.src.call, sizeof(f.src.call), "ZL%uTDK", (unsigned)(rnd() % 4));
		snprintf(f.dst.call, sizeof(f.dst.call), "ZL1TST");
		f.dst.ssid = (uint8_t)(rnd() % 3);
		if (rnd() % 20 == 0)
			f.control = PK_SABM | PK_PF, f.command = true;
		const int k = pk_encode(&f, b, sizeof(b));
		if (rnd() % 4 == 0)
			b[rnd() % (unsigned)k] = (uint8_t)rnd();
		pk_receive(&A.e, b, k);
		A.nq = 0;
		A.nlog = 0;
		ms += rnd() % 3000;
		pk_tick(&A.e);
		A.nq = 0;
		if (rnd() % 50 == 0)
			(void)pk_connect(&A.e, "ZL2TDK", "");
		if (rnd() % 50 == 0)
			pk_disconnect(&A.e);
		A.nq = 0;
	}
	pk_drop(&A.e, "over");
	pb_clear(&A.box);
	pb_clear(&B.box);
}

int main(void)
{
	test_frames();
	for (unsigned s = 0; s < 30; s++) {
		static const int loss[4] = { 0, 5, 15, 30 };
		test_talk(loss[s % 4], s);
		test_box(loss[s % 4], s);
	}
	test_rest();
	printf("packet radio: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
