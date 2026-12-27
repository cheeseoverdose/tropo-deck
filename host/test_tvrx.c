// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Slow scan TV as a DM-32UV hears it (main/p4/tvrx.c) on a computer: pictures are made into the tone's frequency here, in
// every mode, the way the radio measures and sends it, and read again; with the sender's clock and tuning off, with
// noise, with pieces missing, cut short, one straight after another. With a file's name behind it, it writes what it
// made the pictures of there, for another program to read (Tropo Pi's own reader was tried against the same)
#include "tv_tone.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, bad;
#define CHECK(x) do { checks++; if (!(x)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

// ---- What is read out of it -----------------------------------------------------------------------------------------
static struct { uint8_t *rgb; int w, h, mode; bool sent, whole; } got[8];
static int ngot;
static void have(void *ctx, uint8_t *rgb, int w, int h, int mode, bool sent, bool whole)
{
	(void)ctx;
	if (ngot == 8)
		free(got[--ngot].rgb);
	got[ngot].rgb = rgb, got[ngot].w = w, got[ngot].h = h, got[ngot].mode = mode, got[ngot].sent = sent;
	got[ngot++].whole = whole;
}
static void clear(void)
{
	while (ngot)
		free(got[--ngot].rgb);
}
static uint32_t skip_at, skip_n;	// so many values from there on never come
static int most;			// how much it had to do at once
static void stop(tvrx_t *r)
{
	tvrx_stop(r);
	while (tvrx_work(r)) {}
}
static void hear(tvrx_t *r, uint32_t seq, bool sent)	// all of the track, as it would come: up to four blocks at a time
{
	for (uint32_t at = 0; at + TVRX_BLOCK <= ntrack;) {
		for (int i = 1 + rand() % 4; i > 0 && at + TVRX_BLOCK <= ntrack; i--, at += TVRX_BLOCK)
			if (at < skip_at || at >= skip_at + skip_n)
				tvrx_block(r, seq + at, sent, track + at);
		int n = 0;
		while (tvrx_work(r))
			n++;
		most = n > most ? n : most;
	}
}
static double apart(const uint8_t *a, const uint8_t *b, int n)	// how far two pictures are from each other, of 255
{
	double d = 0;
	for (int i = 0; i < n; i++)
		d += abs(a[i] - b[i]);
	return n ? d / n : 255;
}

static void save(const char *name, const char *what)
{
	char path[300];
	snprintf(path, sizeof(path), "%s-%s.trk", name, what);
	FILE *f = fopen(path, "wb");
	if (f) {
		fwrite(track, 1, ntrack, f);
		fclose(f);
	}
	for (int i = 0; i < ngot; i++) {
		snprintf(path, sizeof(path), "%s-%s-%d.ppm", name, what, i);
		if ((f = fopen(path, "wb"))) {
			fprintf(f, "P6\n%d %d\n255\n", got[i].w, got[i].h);
			fwrite(got[i].rgb, 3, (size_t)(got[i].w * got[i].h), f);
			fclose(f);
		}
	}
}

int main(int argc, char **argv)
{
	static uint8_t rgb[640 * 496 * 3], two[640 * 496 * 3];
	const char *out = argc > 1 ? argv[1] : NULL;
	tvrx_t *r = tvrx_new(have, NULL);
	CHECK(r != NULL);
	if (!r)
		return 1;
	tvrx_view_t v;
	// every mode, as it should be; with the sender's clock 400 millionths slow and its tuning 45 Hz off; and with noise
	for (int m = 0; m < TV_MODES; m++)
		for (int how = 0; how < 3; how++) {
			const int w = tv_modes[m].w, h = tv_modes[m].h;
			source(1, w, h, rgb);
			restart();
			slow = how == 1 ? 1.0004 : how == 2 ? 0.9997 : 1;
			tune = how == 1 ? 45 : how == 2 ? -70 : 0;
			noise = how == 2 ? 60 : 0;
			quiet(500 + rand() % 900, false);
			const uint32_t n0 = ntrack;
			picture(m, rgb, h);
			const double ms = (ntrack - n0) * 0.25 / slow - 910;
			CHECK(fabs(ms - tv_modes[m].ms) < 2);
			quiet(700, false);
			const uint32_t before = (tvrx_view(r, &v), v.pictures);
			CHECK(v.state == TVRX_LISTENING && !v.rgb && v.mode == -1);
			stop(r);
			hear(r, 0, how == 1);
			tvrx_view(r, &v);
			CHECK(ngot == 1 && v.pictures == before + 1 && v.state == TVRX_LISTENING);
			if (ngot == 1) {
				const double d = apart(got[0].rgb, rgb, w * h * 3);
				CHECK(got[0].mode == m && got[0].whole && got[0].w == w && got[0].h == h && got[0].sent == (how == 1));
				CHECK(d < (how == 2 ? 20 : 3));		// (that noise alone is some 17 on a dot)
				if (argc > 2)
					printf("%-10s %d: %.2f of 255 off\n", tv_modes[m].name, how, d);
			}
			if (out && how == 1) {
				char what[8];
				snprintf(what, sizeof(what), "m%d", m);
				save(out, what);
			}
			clear();
		}
	CHECK(most < 200);
	// one straight after another, in another mode; and seen as it comes
	restart();
	source(1, 320, 256, rgb);
	source(0, 320, 240, two);
	picture(TV_PD50, rgb, 256);
	picture(TV_R36, two, 240);
	quiet(600, false);
	stop(r);
	uint32_t at = 0;
	int saw = 0, last = 0;
	for (; at + TVRX_BLOCK <= ntrack; at += TVRX_BLOCK) {
		tvrx_block(r, at, false, track + at);
		while (tvrx_work(r)) {}
		tvrx_view(r, &v);
		if (v.state == TVRX_PICTURE && v.mode == TV_PD50 && v.line > last) {
			CHECK(v.lines == 128 && v.w == 320 && v.h == 256 && v.rgb);
			saw++;
			last = v.line;
			if (last == 60)
				CHECK(apart(v.rgb, rgb, 320 * 100 * 3) < 6);
		}
	}
	CHECK(saw > 120 && ngot == 2);
	if (ngot == 2) {
		CHECK(got[0].mode == TV_PD50 && got[1].mode == TV_R36 && apart(got[0].rgb, rgb, 320 * 256 * 3) < 5);
		CHECK(apart(got[1].rgb, two, 320 * 240 * 3) < 5);
	}
	if (out)
		save(out, "two");
	clear();
	// cut short: it ends where it was; the next is heard again. And one of which there is too little isn't kept
	for (int k = 0; k < 2; k++) {
		restart();
		source(1, 320, 256, rgb);
		picture(TV_M1, rgb, k ? 40 : 150);
		quiet(8000, false);
		picture(TV_M2, rgb, 256);
		quiet(500, false);
		stop(r);
		hear(r, 5000, false);
		CHECK(ngot == 2 - k);
		if (ngot == 2) {
			CHECK(got[0].mode == TV_M1 && !got[0].whole && got[0].h > 145 && got[0].h < 156);
			CHECK(apart(got[0].rgb, rgb, 320 * 145 * 3) < 5);
		}
		if (ngot)
			CHECK(got[ngot - 1].mode == TV_M2 && got[ngot - 1].whole && apart(got[ngot - 1].rgb, rgb, 320 * 256 * 3) < 5);
		clear();
	}
	// a piece of it missing (the cable was slow): what is after it is where it should be. A long one ends the picture
	for (int k = 0; k < 2; k++) {
		restart();
		source(1, 320, 256, rgb);
		picture(TV_S1, rgb, 256);
		quiet(500, false);
		stop(r);
		skip_at = 128 * 1500;
		skip_n = 128 * (k ? 40 : 6);
		hear(r, 0, false);
		skip_n = 0;
		tvrx_view(r, &v);
		CHECK(ngot == 1 && v.lost >= 128 * 6);
		if (ngot == 1) {
			const int from = 320 * 3 * 130;
			CHECK(got[0].whole == !k);
			if (!k)
				CHECK(apart(got[0].rgb + from, rgb + from, 320 * 256 * 3 - from) < 5 && apart(got[0].rgb, rgb, 320 * 256 * 3) < 6);
			else
				CHECK(got[0].h > 90 && got[0].h < 130);
		}
		clear();
	}
	// a burst of noise over some lines, syncs and all: the lines after it are still in line
	restart();
	source(1, 320, 256, rgb);
	slow = 1.0005;
	picture(TV_M1, rgb, 256);
	for (uint32_t i = 200000; i < 200000 + 4000 * 3; i++)
		track[i] = (uint8_t)rand();
	quiet(500, false);
	stop(r);
	hear(r, 0, false);
	CHECK(ngot == 1 && got[0].whole);
	if (ngot == 1)
		CHECK(apart(got[0].rgb + 320 * 3 * 130, rgb + 320 * 3 * 130, 320 * 126 * 3) < 5);
	clear();
	// the screen on the radio is closed in the middle of one: what there is of it is kept. And it starts from nothing again
	restart();
	picture(TV_R72, rgb, 120);
	stop(r);
	hear(r, 77, false);
	CHECK(!ngot);
	stop(r);
	CHECK(ngot == 1 && !got[0].whole && got[0].h >= 118 && got[0].h <= 120);
	clear();
	// voices and noise aren't pictures, for ten minutes; nor is a header alone, or one of a mode there isn't
	restart();
	quiet(600000, true);
	for (int i = 0; i < 128; i++) {
		int m = 0;
		while (m < TV_MODES && tv_modes[m].vis != i)
			m++;
		if (m == TV_MODES)
			header(i), quiet(50, false);
	}
	stop(r);
	const uint32_t before = (tvrx_view(r, &v), v.pictures);
	hear(r, 0, false);
	tvrx_view(r, &v);
	CHECK(v.pictures == before && !ngot);
	header(8);
	quiet(6000, true);
	stop(r);
	hear(r, 0, false);
	CHECK(!ngot);
	// blocks in any order, of anything, stopped at any time
	srand(4);
	for (int i = 0; i < 60000; i++) {
		uint8_t b[TVRX_BLOCK];
		const uint32_t from = (uint32_t)rand() % (ntrack - TVRX_BLOCK);
		static uint32_t seq;
		memcpy(b, track + from, sizeof(b));
		seq += rand() % 40 ? TVRX_BLOCK : (uint32_t)rand() * 3u;
		tvrx_block(r, seq, rand() & 1, b);
		for (int k = rand() % 3; k > 0; k--)
			tvrx_work(r);
		if (rand() % 3000 == 0)
			stop(r);
		clear();
	}
	restart();
	source(1, 320, 240, rgb);
	quiet(300, false);
	picture(TV_R36, rgb, 240);
	quiet(700, false);
	stop(r);
	hear(r, 0xFFFFF000u - ntrack, false);
	CHECK(ngot == 1 && got[0].whole && apart(got[0].rgb, rgb, 320 * 240 * 3) < 7);
	clear();
	tvrx_free(r);
	free(track);
	printf("SSTV heard through the radio: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
