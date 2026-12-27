// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A tide is a sum of waves, each at a speed of the moon's or the sun's, or of two or three of those together. What each is
// at a port, its size and how late it comes, was fitted to LINZ's own tables (tools/tides.py, which says how, and how well);
// here they are added up again. When it turns is where the sum's slope goes through nothing.
#include "tidecalc.h"
#include <math.h>
#include <string.h>
#include "tidedata.inc"

#define STEP 600			// the slope is looked at this often, seconds: the quickest wave goes round in over two hours
#define PIECE (10 * 86400u)		// the moon's node, which swells them and holds them back, is taken as still for this long
#define PAD 43200			// looked at this far either side too: whether a wobble at an end is one takes its neighbors
#define WOBBLE 0.015f			// a rise or fall of less isn't a tide
#define SOME 170			// highs and lows kept while they are gone through: 17 days, with wobbles in some

int tide_places(void) { return PLACES; }
const tide_place_t *tide_place(int i) { return i >= 0 && i < PLACES ? &place[i] : NULL; }

int tide_find(const char *name)
{
	for (int i = 0; i < PLACES; i++)
		if (!strcmp(place[i].name, name))
			return i;
	return -1;
}

float tide_km(int i, int32_t lat, int32_t lon)
{
	const float rad = 1.7453293e-9f;	// (of a 1e-7 degree)
	int64_t dl = (int64_t)lon - place[i].lon;	// the Chathams are over the line
	dl += dl > 1800000000 ? -3600000000LL : dl < -1800000000 ? 3600000000LL : 0;
	const float a = (float)((int64_t)lat - place[i].lat) * rad, b = (float)dl * rad, ca = cosf((float)lat * rad), cb = cosf((float)place[i].lat * rad);
	const float s = sinf(a / 2), q = sinf(b / 2), h = s * s + ca * cb * q * q;
	return 12742 * asinf(sqrtf(h > 1 ? 1 : h));
}

int tide_nearest(int32_t lat, int32_t lon)
{
	int best = -1;
	float d = TIDE_FAR_KM;
	for (int i = 0; i < PLACES; i++) {
		const float k = tide_km(i, lat, lon);
		if (k < d) {
			d = k;
			best = i;
		}
	}
	return best;
}

typedef struct { float w, c, n; } speed_t;	// a wave's speed, radians a second; the cosine and sine of a step of it
typedef struct { float v, s; } spin_t;		// how high it is now, and its slope over its speed: how high it was a quarter of a turn on

// The waves of a port as they stand at t
static void set_off(speed_t y[WAVES], spin_t z[WAVES], int p, uint32_t t, uint32_t mid)
{
	const double r = 0.017453292519943295, d = mid / 86400.0 - 0.5;	// days since noon on 1 January 2000
	const double moon = 218.3164477 + 13.17639648 * d, sun = 280.4664567 + 0.98564736 * d, near_ = 83.3532465 + 0.11140353 * d,
		     p1 = 282.93768 + 0.00004708 * d, tau = 360.0 * ((mid % 86400u) / 86400.0) + sun - moon;
	const float n = (float)(fmod(125.0445479 - 0.05295377 * d, 360) * r), cn = cosf(n), sn = sinf(n);
	const float x = (float)((double)t - (double)mid);
	for (int i = 0; i < WAVES; i++) {
		float f = 1, u = 0;
		for (int k = 0; k < KINDS; k++)
			for (int j = 0; j < wave[i].by[k]; j++) {
				f *= node[k][0] + node[k][1] * cn;
				u += node[k][2] * sn;
			}
		const double w = (wave[i].l * (360 + 0.98564736 - 13.17639648) + wave[i].s * 13.17639648 + wave[i].h * 0.98564736 +
				  wave[i].p * 0.11140353 + wave[i].q * 0.00004708) * r / 86400;
		const float a = (float)fmod((wave[i].l * tau + wave[i].s * moon + wave[i].h * sun + wave[i].p * near_ + wave[i].q * p1 + u) * r + w * x,
					    2 * 3.141592653589793);
		const float C = f * port[p][i][0] * 1e-4f, S = f * port[p][i][1] * 1e-4f, ca = cosf(a), sa = sinf(a);
		z[i] = (spin_t){ C * ca + S * sa, S * ca - C * sa };
		y[i] = (speed_t){ (float)w, cosf((float)w * STEP), sinf((float)w * STEP) };
	}
}

// Where the slope is nothing within the step from here: seconds on, and how high it is then
static float top(const speed_t y[WAVES], const spin_t z[WAVES], float at, float *m)
{
	float v = 0;
	for (int turn = 0; turn < 4; turn++) {
		float s = 0, b = 0;
		v = 0;
		for (int i = 0; i < WAVES; i++) {
			const float w = y[i].w, c = cosf(w * at), n = sinf(w * at), q = z[i].v * c + z[i].s * n;
			v += q;
			s += w * (z[i].s * c - z[i].v * n);
			b -= w * w * q;
		}
		if (turn == 3 || fabsf(b) < 1e-12f)
			break;
		at -= s / b;
		at = at < 0 ? 0 : at > STEP ? STEP : at;
	}
	*m = v;
	return at;
}

// A port's own, and no wobbles. Each piece is gone through from its beginning whatever was asked for, so that a tide is the
// same to the second on every page that has it
static int found(int p, uint32_t from, uint32_t to, tide_turn_t *out, int max)
{
	speed_t y[WAVES];
	spin_t two[2][WAVES], *z = two[0], *on = two[1];
	int n = 0;
	for (uint32_t a = from - from % PIECE; a < to; a += PIECE) {
		set_off(y, z, p, a, a + PIECE / 2);
		float was = 0;
		for (int i = 0; i < WAVES; i++)
			was += y[i].w * z[i].s;
		// (a step past its end: one that turns just there would else be missed from both sides)
		for (uint32_t t = a; t < a + PIECE + STEP && t < to; t += STEP) {
			float now = 0;
			for (int i = 0; i < WAVES; i++) {
				on[i].v = z[i].v * y[i].c + z[i].s * y[i].n;
				on[i].s = z[i].s * y[i].c - z[i].v * y[i].n;
				now += y[i].w * on[i].s;
			}
			if ((was > 0) != (now > 0) && t + STEP > from) {
				float m;
				const float at = top(y, z, STEP * was / (was - now), &m);
				const tide_turn_t q = { t + (uint32_t)(at + 0.5f), m + place[p].mean, was > 0 };
				if (n && out[n - 1].high == q.high)	// (two highs running are the same one, found from both sides of the join)
					out[n - 1] = q;
				else if (n < max)
					out[n++] = q;
			}
			was = now;
			spin_t *const o = z;
			z = on;
			on = o;
		}
	}
	while (n > 3) {			// the least of the rises and falls that is only a wobble goes, and both its ends with it
		int k = 0;
		for (int i = 1; i + 1 < n; i++)
			if (fabsf(out[i + 1].m - out[i].m) < fabsf(out[k + 1].m - out[k].m))
				k = i;
		if (fabsf(out[k + 1].m - out[k].m) > WOBBLE)
			break;
		memmove(&out[k], &out[k + 2], (size_t)(n - k - 2) * sizeof(*out));
		n -= 2;
	}
	return n;
}

int tide_turns(int i, uint32_t from, uint32_t to, tide_turn_t *out, int max)
{
	if (i < 0 || i >= PLACES || from < PAD || to <= from || to > UINT32_MAX - 2 * PAD)
		return 0;
	if (to - from > TIDE_DAYS * 86400u)
		to = from + TIDE_DAYS * 86400u;
	const tide_place_t *p = &place[i];
	tide_turn_t some[SOME];
	const int n = found(p->ref < 0 ? i : p->ref, from - PAD, to + PAD, some, SOME);
	int k = 0;
	for (int j = 0; j < n; j++) {
		tide_turn_t t = some[j];
		if (p->ref >= 0) {
			t.t += (uint32_t)(60 * (t.high ? p->hw : p->lw));
			t.m = (t.m - place[p->ref].mean) * p->ratio + p->mean;
		}
		if (t.t >= from && t.t < to && k < max)
			out[k++] = t;
	}
	return k;
}

float tide_between(const tide_turn_t *a, const tide_turn_t *b, uint32_t t)
{
	const float x = b->t > a->t ? (float)((double)t - a->t) / (float)(b->t - a->t) : 0;
	return a->m + (b->m - a->m) * (1 - cosf(3.14159265f * (x < 0 ? 0 : x > 1 ? 1 : x))) / 2;
}
