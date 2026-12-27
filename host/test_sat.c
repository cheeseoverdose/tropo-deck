// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The satellites' sums (main/p4/satcalc.c) against two references that don't come from here: where they are against the model's
// own C++ code, and where to look for them and when they pass against Skyfield (tools/satlist.py says how those were had)
#include "satcalc.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "sat_ref.inc"

#define N(a) (int)(sizeof(a) / sizeof((a)[0]))
static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("%s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
bool sat_rv(const sat_rec_t *s, double minutes, double r[3], double v[3]);
float sat_rough(const sat_rec_t *s, const sat_place_t *p, double from, double t);

static double turn(double a, double b) { const double d = fabs(a - b); return d > 180 ? 360 - d : d; }

int main(void)
{
	sat_rec_t s[N(ref_sats)];
	sat_place_t at[N(ref_places)];
	for (int i = 0; i < N(ref_sats); i++)
		CHECK(sat_read(ref_sats[i][1], ref_sats[i][2], &s[i]));
	for (int i = 0; i < N(ref_places); i++)
		sat_place(&at[i], ref_places[i][0], ref_places[i][1], ref_places[i][2]);
	// where they are: a millimeter
	double worst = 0, worst_v = 0;
	int down = 0, deep = 0;
	for (int i = 0; i < N(ref_rv); i++) {
		double r[3], v[3];
		const double *q = ref_rv[i];
		const bool is = sat_rv(&s[(int)q[0]], q[1], r, v);
		if (q[2] == 0 && q[3] == 0) {
			CHECK(!is);
			down++;
			continue;
		}
		CHECK(is);
		if (!is)
			continue;
		worst = fmax(worst, sqrt(pow(r[0] - q[2], 2) + pow(r[1] - q[3], 2) + pow(r[2] - q[4], 2)));
		worst_v = fmax(worst_v, sqrt(pow(v[0] - q[5], 2) + pow(v[1] - q[6], 2) + pow(v[2] - q[7], 2)));
	}
	CHECK(worst < 1e-6 && worst_v < 1e-9 && down == 1);
	for (int i = 0; i < N(ref_sats); i++) {		// one that stands still over the equator isn't worked out
		sat_look_t l;
		sat_pass_t p;
		if (s[i].deep) {
			CHECK(!sat_look(&s[i], &at[0], REF_T0, &l) && !sat_pass(&s[i], &at[0], REF_T0, REF_T0 + 86400, 0, &p));
			deep++;
		}
		CHECK(fabs(s[i].epoch - REF_T0) < 2 * 86400);
	}
	CHECK(deep == 1);
	// where to look
	double az = 0, el = 0, km = 0, rate = 0;
	for (int i = 0; i < N(ref_look); i++) {
		const double *q = ref_look[i];
		sat_look_t l;
		CHECK(sat_look(&s[(int)q[0]], &at[(int)q[1]], q[2], &l));
		az = fmax(az, turn(l.az, q[3]) * cos(q[4] * 0.0174533));
		el = fmax(el, fabs(l.el - q[4]));
		km = fmax(km, fabs(l.range - q[5]));
		rate = fmax(rate, fabs(l.rate - q[6]));
	}
	CHECK(az < 0.06 && el < 0.03 && km < 1 && rate < 0.01);
	for (int i = 0; i < N(ref_lit); i++) {
		sat_look_t l;
		CHECK(sat_look(&s[(int)ref_lit[i][0]], &at[0], ref_lit[i][1], &l) && l.lit == (ref_lit[i][2] != 0));
	}
	// every pass of theirs is one of ours, in turn, and there are no others; whenever it is asked for
	double rise = 0, top = 0, set = 0, high = 0;
	int n = 0;
	for (int i = 0; i < N(ref_passes);) {
		const int a = (int)ref_passes[i][0], b = (int)ref_passes[i][1];
		int e = i;
		while (e < N(ref_passes) && (int)ref_passes[e][0] == a && (int)ref_passes[e][1] == b)
			e++;
		double t = REF_T0;
		for (; i < e; i++) {
			const double *q = ref_passes[i];
			sat_pass_t p;
			if (q[5] < 0.05) {		// (one that only just is may just not be)
				t = q[4] + 60;
				continue;
			}
			if (!sat_pass(&s[a], &at[b], t, REF_T0 + 3 * 86400, 0.05f, &p)) {
				CHECK(!"a pass");
				break;
			}
			// (one of ours that just is may not be one of theirs; and they left out one that was up as they began)
			if ((fabs(p.tca - q[3]) > 30 && p.top < 0.3f) || p.aos < REF_T0) {
				t = p.los + 1;
				i--;
				continue;
			}
			rise = fmax(rise, fabs(p.aos - q[2]) * (q[5] > 1));
			set = fmax(set, fabs(p.los - q[4]) * (q[5] > 1));
			top = fmax(top, fabs(p.tca - q[3]));
			high = fmax(high, fabs(p.top - q[5]));
			// asked for while it is under way, it is the same one
			for (int k = 1; k < 8; k += 3) {
				sat_pass_t w;
				CHECK(sat_pass(&s[a], &at[b], p.aos + (p.los - p.aos) * k / 8, REF_T0 + 3 * 86400, 0, &w) && fabs(w.tca - p.tca) < 3 &&
				      fabs(w.los - p.los) < 1 && fabs(w.aos - p.aos) < 1);
			}
			n++;
			t = p.los + 1;
		}
	}
	CHECK(n > 150);
	CHECK(rise < 3 && set < 3 && top < 4 && high < 0.02);
	printf("The satellites' sums: a position within %.6f mm; a direction within %.3f degrees; %d passes, their rise within %.1f s, their "
	       "set within %.1f s, their top within %.3f degrees\n", worst * 1e6, fmax(az, el), n, rise, set, high);
	// only high ones, as many as there are; none after the time given
	{
		sat_pass_t p;
		int all = 0, over = 0;
		for (double t = REF_T0; sat_pass(&s[0], &at[0], t, REF_T0 + 86400, 0, &p); t = p.los + 1) {
			all++;
			over += p.top >= 20;
			CHECK(p.aos < REF_T0 + 86400 && p.los > t && p.aos < p.tca && p.tca < p.los);
		}
		int got = 0;
		for (double t = REF_T0; sat_pass(&s[0], &at[0], t, REF_T0 + 86400, 20, &p); t = p.los + 1)
			got += p.top >= 20;
		CHECK(all > 3 && over > 0 && got == over);
	}
	// passes are looked for with an orbit that is only about right: it has to be right enough, whatever the orbit, and none may be
	// missed that a look every ten seconds finds
	{
		double off = 0, late = 0, longest = 0;
		int found = 0, there = 0, odd = 0;
		unsigned seed = 7;
		for (int k = 0; k < 150; k++) {
			sat_rec_t r;
			char a[80], b[80];
			double v[5];
			for (int i = 0; i < 5; i++) {
				seed = seed * 1103515245u + 12345u;
				v[i] = (seed >> 8 & 0xFFFFF) / 1048576.0;
			}
			// (from a few hundred kilometers up to the highest that are worked out; every third of them a long way from round)
			const double ecc = k % 3 ? v[0] * 0.02 : v[0] * 0.4, motion = k % 3 ? 16.2 - v[1] * 9.0 : 14.6 * pow(1 - ecc, 1.5) - v[1] * 0.2;
			if (motion < 6.6)
				continue;
			snprintf(a, sizeof(a), "1 90009U 98067A   26355.50000000  .00001000  00000-0  %05d-4 0  999", (int)(10000 + v[2] * 80000));
			snprintf(b, sizeof(b), "2 90009 %8.4f %8.4f %07d %8.4f %8.4f %11.8f12345", 20 + v[2] * 120, v[3] * 360, (int)(ecc * 1e7), v[4] * 360,
				 v[1] * 360, motion);
			for (int q = 0; q < 2; q++) {
				char *l = q ? b : a;
				int sum = 0;
				for (int c = 0; c < 68; c++)
					sum += l[c] >= '0' && l[c] <= '9' ? l[c] - '0' : l[c] == '-';
				l[68] = (char)('0' + sum % 10);
				l[69] = 0;
			}
			if (!sat_read(a, b, &r) || r.deep) {
				odd++;
				continue;
			}
			const double from = r.epoch + v[0] * 14 * 86400;
			const sat_place_t *p = &at[k % 3];
			sat_look_t l;
			sat_pass_t w;
			float before = -90, last = -90;
			double next = from, rose = 0, sets = 0;	// when it came up last; when it should go down, as found
			bool ok = sat_look(&r, p, from, &l);
			before = last = l.el;
			for (double t = from + 10; ok && t < from + 2 * 86400; t += 10) {
				if (!(ok = sat_look(&r, p, t, &l)))
					break;
				if (l.el > -8)
					off = fmax(off, fabs((double)(sat_rough(&r, p, from, t) - l.el)));
				if (l.el > 0 && last <= 0)
					rose = t;
				if (l.el <= 0 && last > 0 && sets > 0) {
					late = fmax(late, fabs(sets - (t - 5)) - 5);
					sets = 0;
				}
				if (last > 0.3f && last > before && last >= l.el) {	// the top of one
					there++;
					bool got = false;
					while (!got && sat_pass(&r, p, next, from + 3 * 86400, 0, &w)) {
						next = w.los + 1;
						if (w.tca > t + 20)
							break;
						// (nearly overhead it goes by faster than a look every ten seconds sees)
						got = fabs(w.tca - (t - 10)) < 12 && w.top >= last - 0.001f && w.top < last + (last > 60 ? 9 : 0.8f);
					}
					found += got;
					if (got) {
						sets = w.los;
						longest = fmax(longest, w.los - w.aos);
						if (rose > 0)
							late = fmax(late, fabs(w.aos - (rose - 5)) - 5);
					}
					if (!got && there - found < 5)
						printf("  missed: %s\n          %s\n  at %.0f, %.2f degrees\n", a, b, t - 10 - from, (double)last);
				}
				before = last;
				last = l.el;
			}
		}
		printf("The rough orbit is off by %.2f degrees at the most; %d of %d passes of made-up orbits found, the longest %.0f minutes, "
		       "none off by more than %.1f s\n", off, found, there, longest / 60, late);
		CHECK(off < 2.5 && there > 500 && found == there && odd < 40);
		CHECK(late < 0.5 && longest > 5400);
	}
	// Doppler
	CHECK(sat_doppler(436795000, 0, false) == 436795000);
	CHECK(fabs(sat_doppler(436795000, -7, false) - 436795000 - 436795000.0 * 7 / 299792.458) < 1);
	CHECK(fabs(sat_doppler(145850000, -7, true) - 145850000 + 145850000.0 * 7 / 299792.458) < 1);
	CHECK(sat_doppler(10489500000.0, -7, false) > 10489500000.0);
	// what isn't a set of elements
	{
		char a[80], b[80];
		sat_rec_t r;
		snprintf(a, sizeof(a), "%s", ref_sats[0][1]);
		snprintf(b, sizeof(b), "%s", ref_sats[0][2]);
		CHECK(sat_read(a, b, &r) && r.norad == 25544);
		a[68] = a[68] == '0' ? '1' : '0';
		CHECK(!sat_read(a, b, &r));
		snprintf(a, sizeof(a), "%s", ref_sats[0][1]);
		CHECK(!sat_read(a + 1, b, &r) && !sat_read(b, a, &r) && !sat_read(a, ref_sats[1][2], &r) && !sat_read("", "", &r));
		// any of its letters another one: read, or not, and nothing worse
		unsigned seed = 1;
		for (int i = 0; i < 200000; i++) {
			snprintf(a, sizeof(a), "%s", ref_sats[i % N(ref_sats)][1]);
			snprintf(b, sizeof(b), "%s", ref_sats[i % N(ref_sats)][2]);
			for (int k = 0; k < 3; k++) {
				seed = seed * 1103515245u + 12345u;
				char *l = seed >> 16 & 1 ? a : b;
				l[2 + (seed >> 17) % 66] = " .-+0123456789E"[(seed >> 24) % 15];
			}
			for (int k = 0; k < 2; k++) {
				char *l = k ? b : a;
				int sum = 0;
				for (int c = 0; c < 68; c++)
					sum += l[c] >= '0' && l[c] <= '9' ? l[c] - '0' : l[c] == '-';
				l[68] = (char)('0' + sum % 10);
			}
			sat_look_t l;
			sat_pass_t p;
			if (sat_read(a, b, &r) && i % 40 == 0 && sat_look(&r, &at[i % 3], r.epoch + i, &l)) {
				CHECK(l.el >= -90 && l.el <= 90 && l.az >= 0 && l.az <= 360 && l.range > 0);
				if (sat_pass(&r, &at[i % 3], r.epoch, r.epoch + 86400, 0, &p))
					CHECK(p.aos <= p.tca && p.tca <= p.los && p.top > 0);
			}
		}
	}
	// how long a day of one takes
	{
		const clock_t c = clock();
		sat_pass_t p;
		int got = 0;
		for (int i = 0; i < 20; i++)
			for (double t = REF_T0; sat_pass(&s[1], &at[0], t, REF_T0 + 86400, 0, &p); t = p.los + 1)
				got++;
		printf("A day of one: %.2f ms here, %d passes\n", (double)(clock() - c) * 1000 / CLOCKS_PER_SEC / 20, got / 20);
	}
	printf("Satellites: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
