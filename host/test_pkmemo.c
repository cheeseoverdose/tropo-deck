// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Voice memos as packets (main/p4/pkmemo.c): one station to another over a channel that loses frames, against what was sent; and
// frames that nobody would send
#include "pkmemo.h"
#include "codec2/codec2.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int bad, checks;
#define CHECK(x) do { checks++; if (!(x)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
static uint32_t ms = 1000, seed = 1;
static uint32_t rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

typedef struct {
	pm_t p;
	struct { int n; uint8_t b[PK_FRAME_MAX]; } q[80];
	int nq, nheard;
	pm_heard_t h;
	uint8_t bits[PM_BYTES];
} st_t;
static st_t A, B;
static bool send(void *c, const uint8_t *f, int n)
{
	st_t *s = c;
	if (s->nq == 80)
		return false;
	s->q[s->nq].n = n;
	memcpy(s->q[s->nq++].b, f, (size_t)n);
	return true;
}
static uint32_t clock_ms(void *c) { (void)c; return ms; }
static void heard(void *c, const pm_heard_t *h)
{
	st_t *s = c;
	s->nheard++;
	s->h = *h;
	CHECK(h->n <= PM_BYTES);
	memcpy(s->bits, h->bits, h->n);
}
static void moved(void *c) { (void)c; }
static void start(st_t *s, const char *call)
{
	const pm_io_t io = { .ctx = s, .send = send, .ms = clock_ms, .heard = heard, .moved = moved };
	memset(s, 0, sizeof(*s));
	pm_init(&s->p, &io, (uint16_t)rnd());
	pm_call(&s->p, call);
}
static bool one(st_t *from, st_t *to, bool lost)
{
	pk_frame_t f;
	if (!from->nq)
		return false;
	uint8_t b[PK_FRAME_MAX];
	const int n = from->q[0].n;
	memcpy(b, from->q[0].b, (size_t)n);
	memmove(&from->q[0], &from->q[1], sizeof(from->q[0]) * (size_t)--from->nq);
	pm_gone(&from->p, b, n, NULL);
	if (!lost && pk_decode(b, n, &f))
		pm_receive(&to->p, &f);
	ms += (uint32_t)n * 7 + 300;
	return true;
}
static void settle(int loss)
{
	for (int i = 0; i < 1600; i++) {
		st_t *const f = rnd() & 1 ? &A : &B, *const o = f == &A ? &B : &A;
		if (!one(f, o, (int)(rnd() % 100) < loss) && !one(o, f, (int)(rnd() % 100) < loss))
			ms += 250;
		pm_tick(&A.p);
		pm_tick(&B.p);
	}
}

int main(void)
{
	static uint8_t bits[PM_BYTES];
	// what silence is, as the codec makes it
	for (int k = 0; k < 2; k++) {
		struct CODEC2 *c = codec2_create(k ? CODEC2_MODE_700C : CODEC2_MODE_1300);
		short z[320] = { 0 };
		uint8_t want[8] = { 0 };
		CHECK(c && codec2_samples_per_frame(c) == 320 && codec2_bytes_per_frame(c) == pm_frame(k));
		codec2_encode(c, want, z);
		codec2_destroy(c);
		start(&A, "ZL1TST-7");
		start(&B, "ZL2TDK");
		memset(bits, 0x5A, sizeof(bits));
		CHECK(!pm_send(&A.p, "", "", k, bits, PM_PIECE * 3));
		one(&A, &B, false);
		one(&A, &B, false);
		one(&A, &B, true);
		one(&A, &B, false);
		one(&A, &B, false);
		CHECK(B.nheard == 0);
		pm_tick(&B.p);
		CHECK(B.nheard == 1 && B.h.missing_ms == pm_ms(k, PM_PIECE) && B.h.n == PM_PIECE * 3 && !B.h.to_us && !B.h.damaged && A.p.state == PMS_DONE);
		for (int i = 0; i < PM_PIECE; i++)
			CHECK(B.bits[PM_PIECE + i] == want[i % pm_frame(k)] && B.bits[i] == 0x5A);
	}
	int whole = 0, gaps = 0, asks = 0;
	for (int t = 0; t < 400; t++) {
		seed = (unsigned)t * 7919 + 1;
		const int mode = t & 1, loss = (int[]){ 0, 5, 15, 30 }[t / 2 % 4];
		const bool us = t & 8;
		const uint32_t n = (1 + rnd() % 47 * 32 % (PM_BYTES / 7)) * (uint32_t)pm_frame(mode) % PM_BYTES;
		const uint32_t len = n - n % (uint32_t)pm_frame(mode) ? n - n % (uint32_t)pm_frame(mode) : (uint32_t)pm_frame(mode);
		for (uint32_t i = 0; i < len; i++)
			bits[i] = (uint8_t)rnd();
		start(&A, "ZL1TST-7");
		start(&B, "ZL2TDK-9");
		const char *why = pm_send(&A.p, us ? "ZL2TDK" : "", t & 16 ? "ZL2DIG" : "", mode, bits, len);
		CHECK(!why && pm_busy(&A.p) && pm_send(&A.p, "", "", mode, bits, len));
		// (through a digipeater: as if it had repeated them)
		for (int i = 0; i < A.nq && t & 16; i++)
			A.q[i].b[20] |= 0x80;
		settle(loss);
		CHECK(!pm_busy(&A.p) && A.p.state != PMS_FAILED);
		asks += A.p.rounds;
		CHECK(B.nheard == 1 || loss == 30);
		if (!B.nheard)
			continue;
		CHECK(B.h.to_us == us && B.h.mode == mode && !strcmp(B.h.from, "ZL1TST-7") && !B.h.damaged);
		if (!B.h.missing_ms) {
			whole++;
			CHECK(B.h.n == len && !memcmp(B.bits, bits, len));
		} else {
			gaps++;
		}
		pm_seen(&A.p);
		CHECK(A.p.state == PMS_NONE);
	}
	printf("memos: %d whole, %d with gaps, asked again %d times\n", whole, gaps, asks);
	CHECK(whole > 200 && gaps > 20 && asks > 40);
	// one that comes wrong is said to be
	start(&A, "ZL1TST-7");
	start(&B, "ZL2TDK-9");
	CHECK(!pm_send(&A.p, "ZL2TDK-9", "", 0, bits, 700));
	A.q[2].b[60] ^= 1;
	settle(0);
	CHECK(B.nheard == 1 && B.h.damaged && !B.h.missing_ms);
	// refused by the radio, stopped, with nowhere to go
	CHECK(!pm_send(&A.p, "", "", 0, bits, 700));
	pm_gone(&A.p, A.q[0].b, A.q[0].n, "this channel can't");
	CHECK(A.p.state == PMS_FAILED && !strcmp(A.p.why, "this channel can't") && !pm_busy(&A.p));
	A.nq = 0;
	CHECK(!pm_send(&A.p, "", "", 0, bits, 700));
	pm_stop(&A.p);
	CHECK(A.p.state == PMS_FAILED && !strcmp(A.p.why, "Stopped"));
	CHECK(pm_send(&A.p, "", "", 0, bits, 701) && pm_send(&A.p, "", "", 0, bits, 0) && pm_send(&A.p, "no call", "", 0, bits, 700));
	pm_call(&A.p, "");
	CHECK(pm_send(&A.p, "", "", 0, bits, 700));
	// the longest there is stays inside its two and a half minutes, however often it is asked for again
	start(&A, "ZL1TST-7");
	start(&B, "ZL2TDK-9");
	CHECK(!pm_send(&A.p, "ZL2TDK-9", "", 0, bits, PM_BYTES));
	settle(60);
	CHECK(A.p.air <= 150.0f && A.p.air > 90.0f);
	// anything at all
	start(&B, "ZL2TDK-9");
	for (int i = 0; i < 400000; i++) {
		uint8_t info[300];
		static const char kinds[] = "HDERX";
		for (int k = 0; k < 40; k++)
			info[k] = (uint8_t)rnd();
		memcpy(info, "VMEM\x01", 5);
		info[5] = (uint8_t)kinds[rnd() % 5];
		info[6] = 0;
		info[7] = (uint8_t)(rnd() % 6);
		info[8] = (uint8_t)(rnd() % 3);
		info[9] = 0;
		info[10] = (uint8_t)(rnd() % 50);
		info[11] = 0;
		pk_frame_t f = { .command = true, .control = PK_UI, .pid = 0xF0, .info = info, .len = (uint16_t)(rnd() % 3 ? rnd() % 60 : rnd() % 300) };
		snprintf(f.src.call, sizeof(f.src.call), "ZL%uTDK", (unsigned)(rnd() % 3));
		snprintf(f.dst.call, sizeof(f.dst.call), rnd() & 1 ? "ZL2TDK" : "VMEMO");
		f.ndigi = (uint8_t)(rnd() % 3);
		pm_receive(&B.p, &f);
		char t[300];
		(void)pm_text(&f, t, 40 + rnd() % 200);
		B.nq = 0;
		ms += rnd() % 4000;
		pm_tick(&B.p);
		B.nq = 0;
	}
	printf("voice memos as packets: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
