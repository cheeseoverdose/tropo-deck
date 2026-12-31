// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Star fix's sums (main/p4/starfix.c): against Tropo Tab's own, which have been held against astropy; on made-up nights in many places; and on pictures drawn
// as the camera's chip would give them, one color to a dot, with its grain and its faults.   test_star [NIGHTS]
#include "star_pic.h"
#include "p4/raw10.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define RAD 0.017453292519943295

static uint32_t now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
static uint32_t seed = 4;
static double any(void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed / 4294967296.0;
}
static double bell(void) { return sqrt(-2 * log(1 - any())) * cos(6.283185307179586 * any()); }

// ---- The sky, and how gravity leans ------------------------------------------------------------------------------------
static void test_sky(void)
{
	// 15 June 2027, 9:30 UTC, by web/starfix.js: how far the Earth has turned, and where the 1st, 2nd, 3rd, 10th and 401st star are
	static const double want[5][3] = { { -0.19231872, 0.93803541, -0.28827605 }, { -0.06471894, 0.60236302, -0.79559428 }, { -0.36984744, -0.31457309, -0.87421773 },
					   { 0.01449963, 0.99153997, 0.12898934 }, { -0.49413910, 0.14494754, -0.85721453 } };
	static const int which[5] = { 0, 1, 2, 9, 400 };
	star_sky_t s;
	star_sky(1813051800000.0, &s);
	CHECK(fabs(s.gast - 0.8019057894467423) < 1e-11);
	star_finder_t *f = star_finder(&s);
	CHECK(f != NULL);
	for (int i = 0; f && i < 5; i++)
		for (int k = 0; k < 3; k++)
			CHECK(fabs((double)star_dirs(f)[3 * which[i] + k] - want[i][k]) < 5e-7);	// a tenth of a second of arc
	star_finder_free(f);
	CHECK(!strcmp(star_name(0), "Sirius") && !strcmp(star_name(1), "Canopus") && !strcmp(star_name(8), "Achernar") && !strcmp(star_name(3000), ""));
	CHECK(fabs((double)star_mag(0) + 1.46) < 0.03 && star_mag(star_count() - 1) > 5.5f);
	CHECK(fabs(star_spin(1796083200000.0) + 0.091) < 1e-6 && fabs(star_spin(1900000000000.0) + 0.31) < 1e-6 && fabs(star_spin(0) + 0.091) < 1e-6);
}

static uint8_t small[32 + 2 * 3 * 4];		// a map of three rows and four columns, for the reader
static bool from_small(const star_lean_t *m, uint32_t at, void *to, uint32_t n)
{
	const uint32_t all = *(const uint32_t *)m->ctx;
	if (at > all || n > all - at)
		return false;
	memcpy(to, small + at, n);
	return true;
}

static void test_lean(void)
{
	// Tropo Tab's plumbAt with all of LINZ's map, m to the north and the east
	static const struct { double lat, lon, north, east; } w[] = { { -37.787, 175.283, -162.7, -92.7 }, { -36.833, 175.7, -204.6, 148.3 }, { -42.4, 173.68, -541.1, 507.8 },
								      { -46.413, 168.347, -66.0, 92.7 } };
	star_lean_t m[3];
	double l[2];
	bool coarse = true;
	star_lean_use(NULL, 0);
	CHECK(!star_lean_at(-37.787, 175.283, l, NULL));
	CHECK(star_lean_home(m) == 2);
	star_lean_use(m, 2);
	for (int i = 0; i < 4; i++) {
		const double most = w[i].lat > -41.6 ? 0.1 : 50;	// (the North Island's is all of it, the rest every third point)
		CHECK(star_lean_at(w[i].lat, w[i].lon, l, &coarse) && coarse == (most > 1));
		CHECK(fabs(l[0] * 30.887 - w[i].north) < most && fabs(l[1] * 30.887 - w[i].east) < most);
	}
	// all over the land there is something; far from it, and out at sea, there isn't
	static const double land[][2] = { { -34.43, 172.68 }, { -36.2, 175.4 }, { -37.75, 177.7 }, { -38.0, 178.5 }, { -41.6, 175.3 }, { -41.29, 174.78 }, { -41.1, 174.1 }, { -40.6, 172.5 }, { -44.7, 167.9 },
					  { -47.0, 167.9 }, { -46.6, 169.4 }, { -43.9, 173.0 }, { -40.88, 174.9 }, { -39.3, 174.06 }, { -36.61, 175.88 } };
	for (size_t i = 0; i < sizeof(land) / sizeof(land[0]); i++)
		CHECK(star_lean_at(land[i][0], land[i][1], l, NULL));
	CHECK(!star_lean_at(-33.87, 151.2, l, NULL) && !star_lean_at(-36.8, 180.2, l, NULL) && !star_lean_at(-90, 0, l, NULL) && !star_lean_at(-39, 171, l, NULL) && !star_lean_at(-44, 176, l, NULL));
	// One from a card, all round the world: read right, over the date line too; and one that was cut short, or is something else, isn't taken
	static const int32_t head[6] = { 3, 4, -90 * 3600, -180 * 3600, 120 * 3600, 1000 };
	uint32_t all = sizeof(small);
	memcpy(small, "LEANMAP1", 8);
	memcpy(small + 8, head, 24);
	((int32_t *)(void *)(small + 24))[0] = 120 * 3600;
	for (int i = 0; i < 24; i++)
		small[32 + i] = (uint8_t)(i % 8 >= 6 ? small[32 + i - 6] : i * 5 - 50);		// (its last column is its first)
	m[2] = (star_lean_t){ .read = from_small, .ctx = &all };
	CHECK(star_lean_open(&m[2]) && m[2].rows == 3 && m[2].cols == 4 && fabs(m[2].step - 120) < 1e-9);
	star_lean_use(m, 3);
	CHECK(star_lean_at(-37.787, 175.283, l, &coarse) && !coarse && fabs(l[0]) < 10);	// (the finest there is)
	CHECK(star_lean_at(-90, -180, l, &coarse) && coarse && fabs(l[0] + 50) < 1e-9 && fabs(l[1] + 45) < 1e-9);
	double k[2];
	CHECK(star_lean_at(-60, 179.999999, l, NULL) && star_lean_at(-60, -179.999999, k, NULL) && fabs(l[0] - k[0]) < 1e-3 && fabs(l[1] - k[1]) < 1e-3);
	CHECK(star_lean_at(-60, 540, l, NULL) && fabs(l[0] - k[0]) < 1e-3);
	all = sizeof(small) - 1;
	CHECK(!star_lean_open(&m[2]));
	all = sizeof(small);
	small[7] = '2';
	CHECK(!star_lean_open(&m[2]));
	star_lean_use(m, 2);
}

// ---- Whole nights ------------------------------------------------------------------------------------------------------
enum { LOW, MEDIUM, HIGH, SUPER, LEVELS };
static const struct { const char *name; int n; int16_t round[12]; uint8_t lift[12]; } plan[LEVELS] = {
	{ "low", 2, { 0, 180 }, { 0 } },
	{ "medium", 4, { 0, 90, 180, 270 }, { 0 } },
	{ "high", 6, { 0, 90, 180, 270, 360, 450 }, { 0, 0, 0, 0, 1, 2 } },
	{ "super", 12, { 0, 90, 180, 270, 360, 450, 540, 630, 720, 810, 900, 990 }, { 0, 0, 0, 0, 1, 1, 2, 2 } },
};
static star_shot_t shots[STAR_SHOTS];
static star_dot_t dots[1000];

static int by_number(const void *a, const void *b)
{
	const double p = *(const double *)a, q = *(const double *)b;
	return (p > q) - (p < q);
}

typedef struct { double lat, lon, ms, f, seen; int by; star_chip_t *known; bool rough; } where_t;	// rough: the camera's length isn't known yet
static bool night(int level, const where_t *o, star_fix_t *a, int *named)
{
	star_sky_t s;
	star_sky(o->ms, &s);
	star_finder_t *f = star_finder(&s);
	star_night_t n = { .lat = o->lat, .lon = o->lon, .w = 1920, .h = 1080, .f = o->f, .k1 = 0.015, .k2 = -0.004, .seen = o->seen, .noise = 6e-5, .seed = &seed,
			   .off = { bell() * 0.02, bell() * 0.02, bell() * 0.02 }, .gain = { bell() * 0.015, bell() * 0.015, bell() * 0.015, bell() * 0.009 },
			   .slope = { bell() * 0.7, bell() * 0.7 } };
	const double from = any() * 360;
	*named = 0;
	for (int i = 0; i < plan[level].n; i++) {
		star_shot_t *p = &shots[i];
		n.ms = p->ms = o->ms + i * 45000;
		n.round = from + plan[level].round[i] + (any() - 0.5) * 16;
		n.lift[0] = plan[level].lift[i] == 1 ? 5 : 0;
		n.lift[1] = plan[level].lift[i] == 2 ? 5 : 0;
		p->lifted = plan[level].lift[i] != 0;
		star_sky(n.ms, &s);
		const int k = star_pretend(&n, &s, f, dots, 1000, p->felt);
		// the camera's picture may lie another way round in the P4 than it is taken for
		for (int j = 0; j < k && o->by; j++) {
			const float x = dots[j].x - 960, y = dots[j].y - 540;
			dots[j].x = 960 + (o->by == 1 ? y : o->by == 2 ? -x : -y);
			dots[j].y = 540 + (o->by == 1 ? -x : o->by == 2 ? -y : x);
		}
		const star_guess_t rough = { 1250, 0, 28, -1 }, near = { o->f * (0.99 + 0.02 * any()), 0, 1, 0 };
		star_identify(dots, k, 1920, 1080, f, o->rough ? &rough : &near, 20000, now, NULL, &p->s);
		*named += p->s.how == STAR_OK;
	}
	star_finder_free(f);
	return star_solve(shots, plan[level].n, o->known, o->rough ? -1 : 0, a);
}

static void test_nights(int N)
{
	static const double half_most[LEVELS][2] = { { 3, 9 }, { 2.2, 7 }, { 0.9, 2.2 }, { 0.5, 1.2 } };
	double *km = malloc((size_t)N * sizeof(double));
	star_lean_t m[2];
	star_lean_use(m, star_lean_home(m));
	for (int level = 0; level < LEVELS; level++) {
		int inside = 0, all = 0, got = 0;
		double says = 0;
		for (int i = 0; i < N; i++) {
			star_fix_t a;
			int named;
			double la, lo, l[2];
			do {			// on land in New Zealand, or near it
				la = -46 + any() * 11;
				lo = 167.5 + any() * 11;
			} while (!star_lean_at(la, lo, l, NULL));
			const where_t o = { .lat = la, .lon = lo, .ms = 1798623600000.0 + (int)(any() * 340) * 864e5 + any() * 5 * 36e5, .f = 1100 + any() * 420,
					    .seen = 4.2 + any() * 0.8 };
			const bool ok = night(level, &o, &a, &named);
			CHECK(ok);
			km[i] = ok ? star_km(a.r.lat, a.r.lon, o.lat, o.lon) : 9999;
			inside += ok && km[i] <= a.within;
			got += named;
			all += plan[level].n;
			says += a.within / N;
			CHECK(!ok || a.r.leaned);
		}
		qsort(km, (size_t)N, sizeof(double), by_number);
		printf("star: %-7s half within %.2f km, 19 of 20 within %.2f km; it says %.2f, and was right in %d of %d; %d of %d pictures named\n", plan[level].name, km[N / 2], km[N * 19 / 20], says, inside,
		       N, got, all);
		CHECK(km[N / 2] < half_most[level][0] && km[N * 19 / 20] < half_most[level][1]);
		CHECK(inside * 10 >= N * 8 && got * 10 >= all * 9);
	}
	free(km);
}

// A P4 whose camera sits another way round, and whose lens isn't known: both show with the first photo that is lifted, and with none they don't
static void test_unknown(void)
{
	for (int by = 0; by < 4; by++) {
		star_fix_t a;
		int named;
		const where_t o = { .lat = -36.75, .lon = 175.8, .ms = 1798626600000.0 + by * 30 * 864e5, .f = 1010 + by * 170, .seen = 4.6, .by = by, .rough = true };
		CHECK(night(HIGH, &o, &a, &named) && named == 6);
		CHECK(a.by_sure && a.by == by && fabs(a.f - o.f) < 6);
		CHECK(star_km(a.r.lat, a.r.lon, o.lat, o.lon) < 2.5);
		CHECK(night(MEDIUM, &o, &a, &named) && !a.by_sure);
	}
}

static void test_average(void)
{
	star_reading_t r[2] = { { .lat = -36.75, .lon = 179.999, .own = 0.4, .photos = 6, .leaned = true }, { .lat = -36.752, .lon = -179.999, .own = 0.4, .photos = 6, .leaned = true } }, a;
	double within;
	star_average(r, 2, &a, &within);
	CHECK(fabs(a.lat + 36.751) < 1e-9 && fabs(fabs(a.lon) - 180) < 1e-6 && a.photos == 12 && a.leaned && !a.coarse);
	CHECK(fabs(a.own - 0.4 / sqrt(2)) < 1e-6 && fabs(within - hypot(a.own, 0.3)) < 1e-6);
	r[1].lat += 0.09;				// one of them was somewhere else: not sure at all
	star_average(r, 2, &a, &within);
	CHECK(within > 3);
	CHECK(fabs(star_km(-37.787, 175.283, -36.833, 175.7) - 112.3) < 0.6);
}

// ---- Pictures ----------------------------------------------------------------------------------------------------------
#define W 1920
#define H 1080
static uint16_t sum[W * H];
static star_fault_t faults[400];

static void test_pictures(void)
{
	static const struct { const char *name; int looks; double secs, sky, blur; int faults; double seen; int least; } p[] = {
		{ "dark, 4 looks", 4, 1.9, 1, 0.95, 120, 6, 25 }, { "town, 4 looks", 4, 1.9, 12, 0.95, 120, 6, 25 }, { "sharp lens", 4, 1.9, 6, 0.6, 120, 6, 25 },
		{ "soft lens", 6, 1.9, 6, 1.8, 120, 6, 12 }, { "many faults", 4, 1.9, 6, 0.95, 400, 6, 25 }, { "bright sky, short", 12, 0.5, 260, 0.95, 120, 6, 10 },
	};
	star_lean_t m[2];
	star_lean_use(m, star_lean_home(m));
	for (unsigned k = 0; k < sizeof(p) / sizeof(p[0]); k++) {
		const double lat = -36.75, lon = 175.8, ms = 1798626600000.0 + k * 40 * 864e5;
		star_sky_t s;
		star_sky(ms, &s);
		star_finder_t *f = star_finder(&s);
		for (int i = 0; i < p[k].faults; i++)
			faults[i] = (star_fault_t){ 20 + (int)(any() * (W - 40)), 20 + (int)(any() * (H - 40)), 60 * pow(10, any() * 2.2) };
		star_night_t n = { .lat = lat, .lon = lon, .w = W, .h = H, .f = 1300, .k1 = 0.015, .k2 = -0.004, .seen = p[k].seen, .noise = 6e-5, .seed = &seed, .off = { 0.012, -0.007, 0.004 },
				   .gain = { 0.008, -0.006, 0.004, 0.003 }, .slope = { 0.5, -0.3 } };
		int least = 999, most = 0, hot = 0;
		uint32_t find = 0;
		double err = 0;
		int count = 0;
		for (int i = 0; i < 4; i++) {
			star_seen_t seen;
			static star_dot_t d[STAR_DOTS];
			shots[i].ms = n.ms = ms + i * 45000;
			shots[i].lifted = false;
			n.round = 30 + 90 * i;
			star_sky(n.ms, &s);
			const int t = star_pretend(&n, &s, f, dots, 1000, shots[i].felt);
			star_draw(&(star_pic_t){ W, H, p[k].looks, 8, p[k].secs, p[k].sky, p[k].blur, faults, p[k].faults }, dots, t, &seed, sum);
			const uint32_t t0 = now();
			const int got = star_find(sum, W, H, 1023 * p[k].looks, d, STAR_DOTS, &seen);
			find += now() - t0;
			hot += seen.hot;
			star_identify(d, got, W, H, f, &(star_guess_t){ 1330, 0, 3, 0 }, 20000, now, NULL, &shots[i].s);
			const int in = shots[i].s.how == STAR_OK ? shots[i].s.n : 0;
			least = in < least ? in : least;
			most = in > most ? in : most;
			for (int j = 0; j < in; j++)		// how near each dot is to where its star was drawn
				for (int u = 0; u < t; u++) {
					const double off = hypot((double)(d[shots[i].s.p[j].i].x - dots[u].x), (double)(d[shots[i].s.p[j].i].y - dots[u].y));
					if (off < 1.5) {
						err += off * off;
						count++;
						break;
					}
				}
			if (getenv("STAR_SEE"))
				printf("  %d dots, sky %d, %d lone ones, grain %.2f, named %d%s\n", got, seen.sky, seen.hot, (double)seen.grain, in, shots[i].s.how == STAR_OK ? "" : shots[i].s.how == STAR_NONE ? " none" : " -");
		}
		star_finder_free(f);
		star_fix_t a;
		const bool ok = star_solve(shots, 4, NULL, 0, &a);
		printf("star: %-18s %d to %d stars named, to %.2f of a dot; %d of the chip's faults taken out; %u ms to find; %.2f km out, it says %.2f\n", p[k].name, least, most, sqrt(err / (count ? count : 1)), hot, find,
		       ok ? star_km(a.r.lat, a.r.lon, lat, lon) : 9999, a.within);
		CHECK(least >= p[k].least);
		CHECK(ok && star_km(a.r.lat, a.r.lon, lat, lon) < a.within + 1);
	}
	// Nothing to see: a cap on the lens, a lit ceiling, a black one, all white, stripes. No stars, and nothing goes wrong
	for (int k = 0; k < 5; k++) {
		star_seen_t seen;
		static star_dot_t d[STAR_DOTS];
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++)
				sum[y * W + x] = (uint16_t)(k == 0 ? 130 + bell() * 8 : k == 1 ? 1500 + 900 * sin(x / 300.0) * cos(y / 200.0) + bell() * 30 : k == 2 ? 0 : k == 3 ? 4092 : 600 + (x / 40 & 1) * 800);
		const int n = star_find(sum, W, H, 4092, d, STAR_DOTS, &seen);
		CHECK(n >= 0 && n < 12);
		CHECK(k != 1 || (seen.sky > 250 && seen.sky < 500));
		CHECK(k != 3 || seen.sky == 1000);
	}
}

// Dots that are no stars at all: it says so, and in time
static void test_none(void)
{
	star_sky_t s;
	star_sky(1798626600000.0, &s);
	star_finder_t *f = star_finder(&s);
	for (int k = 0; k < 3; k++) {
		static star_named_t a;
		for (int i = 0; i < 40; i++)
			dots[i] = (star_dot_t){ (float)(20 + any() * 1880), (float)(20 + any() * 1040), (float)(100 - i) };
		const uint32_t t = now();
		star_identify(dots, k == 2 ? 4 : 40, W, H, f, &(star_guess_t){ 1300, 0, 2, -1 }, 900, now, NULL, &a);
		CHECK(a.how == (k == 2 ? STAR_FEW : a.how) && a.how != STAR_OK && a.n == 0);
		CHECK(now() - t < 3000);
	}
	star_finder_free(f);
}

// The chip's ten bits, however they lie in memory: a night's picture, hardly more than its grain; one by day; and one with nothing in it at all
static void test_raw(void)
{
	enum { WIDE = 320, TALL = 60 };
	static uint8_t pic[WIDE * TALL * 10 / 8];
	static uint16_t dot[WIDE * TALL], onto[WIDE * TALL];
	uint32_t from = 5;
	for (int kind = 0; kind < 4; kind++)
		for (int how = 0; how < RAW10_WAYS; how++) {
			for (int i = 0; i < WIDE * TALL; i++) {
				const int x = i % WIDE, y = i / WIDE;
				const double v = kind == 0 ? 41 + 6 * pic_bell(&from) + (i % 997 == 0 ? 600 : 0) : kind == 1 ? 500 + 300 * sin(x * 0.02) * cos(y * 0.05) + 40 * ((x ^ y) & 1) + 5 * pic_bell(&from) : kind == 2 ? 1023 : 0;
				dot[i] = (uint16_t)(v < 0 ? 0 : v > 1023 ? 1023 : v);
			}
			for (int i = 0; i < WIDE * TALL; i += 4) {
				uint8_t *p = pic + i / 4 * 5;
				const uint16_t *d = dot + i;
				const uint64_t run = d[0] | (uint64_t)d[1] << 10 | (uint64_t)d[2] << 20 | (uint64_t)d[3] << 30;
				for (int k = 0; k < 4; k++)
					p[k] = (uint8_t)(d[k] >> 2);
				p[4] = (uint8_t)((d[0] & 3) | (d[1] & 3) << 2 | (d[2] & 3) << 4 | (d[3] & 3) << 6);
				for (int k = 0; k < 5 && how == RAW10_RUN; k++)
					p[k] = (uint8_t)(run >> (8 * k));
			}
			for (size_t i = 0; i < sizeof(pic) && how == RAW10_TURNED; i += 4)
				for (int k = 0; k < 2; k++) {
					const uint8_t t = pic[i + k];
					pic[i + k] = pic[i + 3 - k];
					pic[i + 3 - k] = t;
				}
			const int is = raw10_how(pic, WIDE, TALL);
			CHECK(is == (kind < 2 ? how : RAW10_MIPI));	// (all of it white or black is the same in any)
			memset(onto, 0, sizeof(onto));
			raw10_add(pic, onto, WIDE * TALL, is);
			raw10_add(pic, onto, WIDE * TALL, is);
			int wrong = 0;
			for (int i = 0; i < WIDE * TALL; i++)
				wrong += onto[i] != 2 * dot[i];
			CHECK(!wrong);
		}
}

int main(int argc, char **argv)
{
	test_raw();
	test_sky();
	test_lean();
	test_average();
	test_nights(argc > 1 ? atoi(argv[1]) : 20);
	test_unknown();
	test_pictures();
	test_none();
	star_lean_home_done();
	printf("star: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
