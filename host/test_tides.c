// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The tides (main/p4/tidecalc.c) against LINZ's own printed tables, some days of each quarter of 2027 at each port; against its
// table for a month of 2028 that was never used to work them out; and against themselves, over years and at the joins
#include "tidecalc.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define N(a) (int)(sizeof(a) / sizeof((a)[0]))
static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("%s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static const struct { int16_t port; uint32_t t; float m; } ref[] = {
#include "tides_ref.inc"
};
// Tauranga, 1 to 30 June 2028, as LINZ prints it (CC BY 4.0)
static const struct { uint32_t t; float m; } june[] = {
	{ 896751360, 1.9f }, { 896772960, 0.4f }, { 896796060, 2.0f }, { 896818440, 0.4f }, { 896841360, 1.9f }, { 896862960, 0.4f }, { 896885880, 1.9f },
	{ 896908260, 0.3f }, { 896931360, 1.9f }, { 896952960, 0.4f }, { 896975640, 1.9f }, { 896998140, 0.3f }, { 897021360, 1.9f }, { 897042960, 0.4f },
	{ 897065460, 1.9f }, { 897087960, 0.3f }, { 897111180, 1.9f }, { 897132840, 0.4f }, { 897155160, 1.9f }, { 897177600, 0.3f }, { 897200880, 2.0f },
	{ 897222540, 0.4f }, { 897244860, 1.9f }, { 897267180, 0.3f }, { 897290400, 2.0f }, { 897312120, 0.4f }, { 897334380, 1.9f }, { 897356520, 0.3f },
	{ 897379740, 2.0f }, { 897401580, 0.4f }, { 897423720, 1.9f }, { 897445800, 0.3f }, { 897468960, 2.0f }, { 897490920, 0.4f }, { 897513000, 1.8f },
	{ 897534900, 0.3f }, { 897558060, 1.9f }, { 897580080, 0.4f }, { 897602160, 1.8f }, { 897623940, 0.4f }, { 897647100, 1.9f }, { 897669180, 0.5f },
	{ 897691200, 1.8f }, { 897712920, 0.4f }, { 897736140, 1.9f }, { 897758280, 0.5f }, { 897780240, 1.7f }, { 897801900, 0.5f }, { 897825120, 1.8f },
	{ 897847260, 0.5f }, { 897869340, 1.7f }, { 897890940, 0.6f }, { 897914160, 1.8f }, { 897936300, 0.5f }, { 897958500, 1.7f }, { 897980100, 0.6f },
	{ 898003200, 1.8f }, { 898025400, 0.6f }, { 898047840, 1.7f }, { 898069380, 0.6f }, { 898092300, 1.7f }, { 898114620, 0.6f }, { 898137300, 1.6f },
	{ 898158840, 0.7f }, { 898181520, 1.7f }, { 898203900, 0.6f }, { 898226820, 1.7f }, { 898248360, 0.7f }, { 898270860, 1.7f }, { 898293240, 0.5f },
	{ 898316400, 1.7f }, { 898337880, 0.6f }, { 898360260, 1.7f }, { 898382640, 0.5f }, { 898405920, 1.7f }, { 898427460, 0.6f }, { 898449720, 1.7f },
	{ 898472100, 0.4f }, { 898495380, 1.8f }, { 898516980, 0.6f }, { 898539240, 1.8f }, { 898561500, 0.4f }, { 898584720, 1.9f }, { 898606440, 0.5f },
	{ 898628760, 1.8f }, { 898650840, 0.3f }, { 898674120, 1.9f }, { 898695960, 0.4f }, { 898718280, 1.9f }, { 898740240, 0.2f }, { 898763460, 2.0f },
	{ 898785420, 0.4f }, { 898807800, 1.9f }, { 898829640, 0.2f }, { 898852860, 2.0f }, { 898874940, 0.3f }, { 898897320, 1.9f }, { 898919040, 0.2f },
	{ 898942260, 2.1f }, { 898964400, 0.3f }, { 898986840, 1.9f }, { 899008500, 0.2f }, { 899031720, 2.1f }, { 899053920, 0.3f }, { 899076480, 1.9f },
	{ 899098020, 0.3f }, { 899121240, 2.0f }, { 899143440, 0.3f }, { 899166180, 1.9f }, { 899187720, 0.3f }, { 899210820, 2.0f }, { 899233080, 0.3f },
};

static int near(int32_t lat, int32_t lon, const char *name)
{
	const int i = tide_nearest(lat, lon);
	const bool is = name ? i >= 0 && strstr(tide_place(i)->name, name) == tide_place(i)->name : i < 0;
	if (!is)
		printf("  (it says %s)\n", i < 0 ? "none" : tide_place(i)->name);
	return is;
}

int main(void)
{
	tide_turn_t q[80];
	const int all = tide_places();
	int own = 0;
	// against the printed tables: as many highs and lows, each when and as high as it says, to the minute and the tenth it is printed to
	double st = 0, sh = 0, wt = 0, wh = 0;
	int rows = 0, over = 0, extra = 0;
	for (int i = 0; i < N(ref);) {
		int k = i + 1;
		while (k < N(ref) && ref[k].port == ref[i].port && ref[k].t - ref[k - 1].t < 86400)
			k++;
		const int n = tide_turns(ref[i].port, ref[i].t - 7200, ref[k - 1].t + 7200, q, N(q));
		if (n != k - i) {
			extra++;
			printf("  (%s: %d in a table of %d)\n", tide_place(ref[i].port)->name, n, k - i);
		}
		for (int j = i; j < k; j++) {
			int b = 0;
			for (int a = 1; a < n; a++)
				if (abs((int)(q[a].t - ref[j].t)) < abs((int)(q[b].t - ref[j].t)))
					b = a;
			const double dt = (int)(q[b].t - ref[j].t) / 60.0, dh = q[b].m - ref[j].m;
			st += dt * dt;
			sh += dh * dh;
			wt = fmax(wt, fabs(dt));
			wh = fmax(wh, fabs(dh));
			over += fabs(dt) > 5;
			rows++;
		}
		i = k;
	}
	st = sqrt(st / rows);
	sh = sqrt(sh / rows);
	CHECK(rows == N(ref) && rows > 3000 && st < 1.5 && sh < 0.035 && wt < 25 && wh < 0.2 && over < rows / 100 && extra <= 2);
	// a month nobody had when they were worked out
	const int ta = tide_find("Tauranga");
	double jt = 0, jh = 0;
	const int jn = tide_turns(ta, june[0].t - 7200, june[N(june) - 1].t + 7200, q, N(q));
	CHECK(ta >= 0 && tide_find("Atlantis") < 0);
	int seen = jn;
	for (int j = 0, a = 0; j < N(june); j++) {
		if (a >= jn) {		// (a month is more than it does at once)
			a = 0;
			seen = tide_turns(ta, june[j].t - 7200, june[N(june) - 1].t + 7200, q, N(q));
		}
		if (a >= seen)
			break;
		jt = fmax(jt, abs((int)(q[a].t - june[j].t)) / 60.0);
		jh = fmax(jh, fabsf(q[a].m - june[j].m));
		a++;
	}
	CHECK(jt < 5 && jh < 0.12);
	// every place, some days of each year for thirty years: a high, a low, a high, hours apart, and the same whatever they are asked with
	srand(1);
	double rise = 0, slack = 0, gap0 = 1e9, gap1 = 0;
	int odd = 0;			// at Mana it can be high, or low, twice over a couple of hours: there is next to no tide in that strait
	for (int p = 0; p < all; p++) {
		const tide_place_t *w = tide_place(p);
		own += w->ref < 0;
		CHECK(w->name[0] && w->ref < all && (w->ref < 0 || tide_place(w->ref)->ref < 0) && tide_find(w->name) == p);
		CHECK(w->lat < -290000000 && w->lat > -530000000 && (w->lon > 1650000000 || w->lon < -1750000000));
		CHECK(w->mean > 0.2f && w->mean < 3 && w->ratio > 0.2f && w->ratio < 1.5f && abs(w->hw) < 200 && abs(w->lw) < 200);
		for (int y = 0; y < 30; y++) {
			const uint32_t a = (uint32_t)((20 + y) * 31557600.0) + (uint32_t)(rand() % 31557600), b = a + 16 * 86400u;
			const int n = tide_turns(p, a, b, q, N(q));
			CHECK(n >= 56 && n <= 70);
			for (int i = 1; i < n; i++) {
				CHECK(q[i].t > q[i - 1].t && q[i].high != q[i - 1].high);
				CHECK(q[i].high ? q[i].m > q[i - 1].m : q[i].m < q[i - 1].m);
				const double gap = (q[i].t - q[i - 1].t) / 3600.0;
				if (strcmp(w->name, "Mana Marina")) {
					gap0 = fmin(gap0, gap);
					gap1 = fmax(gap1, gap);
				} else {
					odd += gap < 4 || gap > 9;
					CHECK(gap > 1 && gap < 12);
				}
			}
			for (int i = 0; i < n; i++)
				CHECK(q[i].t >= a && q[i].t < b && q[i].m > -0.5f && q[i].m < 6 && !isnan(q[i].m));
			tide_turn_t o[40];
			const uint32_t c = a + 86400 + (uint32_t)(rand() % (6 * 86400));
			const int m = tide_turns(p, c, c + 5 * 86400u, o, N(o));
			int at = 0;
			while (at < n && q[at].t < o[0].t)
				at++;
			CHECK(m >= 16 && at + m <= n);
			for (int i = 0; i < m && at + i < n; i++) {
				CHECK(q[at + i].high == o[i].high);
				slack = fmax(slack, fabs((double)q[at + i].t - o[i].t));
				rise = fmax(rise, fabsf(q[at + i].m - o[i].m));
			}
		}
	}
	CHECK(own == 87 && all > own && slack == 0 && rise == 0 && gap0 > 4.4 && gap1 < 9.5 && odd < 60);
	// a port that goes by another
	for (int p = 0; p < all; p++) {
		const tide_place_t *w = tide_place(p);
		if (w->ref < 0)
			continue;
		tide_turn_t o[12];
		const uint32_t a = 850000000u;
		const int n = tide_turns(p, a, a + 86400, o, N(o)), m = tide_turns(w->ref, a - 43200, a + 129600, q, N(q));
		int hit = 0;
		for (int i = 0; i < n; i++)
			for (int j = 0; j < m; j++)
				if (o[i].high == q[j].high && abs((int)(o[i].t - q[j].t) - 60 * (o[i].high ? w->hw : w->lw)) < 90) {
					hit++;
					CHECK(fabsf(o[i].m - ((q[j].m - tide_place(w->ref)->mean) * w->ratio + w->mean)) < 0.004f);
				}
		CHECK(n >= 3 && hit == n);
	}
	// which one is nearest
	CHECK(near(-377870000, 1752790000, "Raglan"));			// from Hamilton
	CHECK(near(-368330000, 1757100000, "Whitianga"));
	CHECK(near(-370050000, 1758600000, "Tairua"));
	CHECK(near(-412900000, 1747900000, "Wellington"));
	CHECK(near(-439500000, -1765600000, "Waitangi"));		// the Chathams: over the line, and from the other side of it
	CHECK(near(-439500000, 1799000000, "Waitangi"));
	CHECK(near(515000000, -1000000, NULL) && near(-338600000, 1512100000, NULL) && near(0, 0, NULL));	// London, Sydney, nowhere
	CHECK(fabsf(tide_km(ta, tide_place(ta)->lat + 10000000, tide_place(ta)->lon) - 111.2f) < 0.3f);
	// what isn't a time or a place
	CHECK(!tide_turns(-1, 850000000, 850086400, q, N(q)) && !tide_turns(all, 850000000, 850086400, q, N(q)));
	CHECK(!tide_turns(ta, 850000000, 850000000, q, N(q)) && !tide_turns(ta, 0, 86400, q, N(q)) && !tide_turns(ta, 4294967000u, 4294967290u, q, N(q)));
	CHECK(tide_turns(ta, 850000000, 850000000 + 90 * 86400, q, 5) == 5);
	// between one and the next
	const tide_turn_t lo = { 1000, 0.4f, false }, hi = { 23000, 1.8f, true };
	CHECK(fabsf(tide_between(&lo, &hi, 1000) - 0.4f) < 1e-6f && fabsf(tide_between(&lo, &hi, 23000) - 1.8f) < 1e-6f &&
	      fabsf(tide_between(&lo, &hi, 12000) - 1.1f) < 1e-3f && tide_between(&lo, &hi, 3000) < 0.6f && tide_between(&lo, &hi, 0) == 0.4f);
	const clock_t c0 = clock();
	for (int i = 0; i < 200; i++)
		tide_turns(ta, 850000000u + (uint32_t)i * 86400, 850000000u + (uint32_t)i * 86400 + 7 * 86400, q, N(q));
	const double ms = (double)(clock() - c0) * 1000 / CLOCKS_PER_SEC / 200;
	printf("tides: %d checks, %d failed; %d places, %d with waves of their own. %d highs and lows of LINZ's: %.1f minutes and %.1f cm off (rms), "
	       "%.0f and %.0f at worst, %d over 5 minutes. A month of 2028: %.1f minutes and %.0f cm at worst. A week in %.2f ms\n",
	       checks, failed, all, own, rows, st, sh * 100, wt, wh * 100, over, jt, jh * 100, ms);
	return failed != 0;
}
