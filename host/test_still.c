// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A radio that sits still goes nowhere (main/still.c). A pretend GPS wanders as a real one does under open sky, in the bush, by a
// window, in a room and deep in a building; a pretend motion sensor feels a table, a hand, a walk; and what the trip computer and the
// track of components/tnb/navigate make of it, straight from that GPS and by way of still.c, is held against how far the radio went.
//
//   build/test_still            the checks
//   build/test_still 8          a table of all of it, from so many tries each
#include "app.h"
#include "still.h"
#include "navigate/navigate.h"
#include "navigate/nav_geo.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint32_t sim_ms;
bool tnb_glue_init(void);
void sim_gps(const char *line);
#if KD_SUPREME
extern bool sim_sure;
extern hw_gps_sure_t sim_sure_of;
#endif

static int checks, failed;
#define CHECK(c, ...) do { checks++; if (!(c)) { failed++; printf("still: line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint64_t rs = 1;
static double u01(void)
{
	rs ^= rs << 13;
	rs ^= rs >> 7;
	rs ^= rs << 17;
	return (double)(rs >> 11) / 9007199254740992.0;
}
static double gauss(void)
{
	const double u = u01() + 1e-300, v = u01();
	return sqrt(-2 * log(u)) * cos(6.283185307 * v);
}

// ---- The air: how far its place wanders, slowly and less slowly (meters and seconds), what is wrong with its speed (m/s), how often that
// jumps and how far, how far off it says that it is, and how often it loses its fix
typedef struct {
	const char *name;
	double far1, slow1, far2, slow2, v, v_s, jumps, jump, says, loses;
} air_t;
enum { SKY, BUSH, WINDOW, ROOM, DEEP, AIRS };
static const air_t airs[AIRS] = {
	[SKY] = { "open sky", 1.5, 300, 0.8, 30, 0.05, 2, 0, 0, 2.5, 0 },
	[BUSH] = { "bush", 4, 200, 3, 25, 0.20, 3, 1 / 200., 0.5, 5.5, 0 },
	[WINDOW] = { "by a window", 8, 240, 6, 25, 0.30, 3, 1 / 120., 1.0, 8, 0 },
	[ROOM] = { "in a room", 18, 300, 12, 30, 0.50, 4, 1 / 60., 1.5, 16, 1 / 600. },
	[DEEP] = { "deep inside", 40, 300, 25, 40, 0.80, 4, 1 / 40., 2.5, 30, 1 / 200. },
};

// ---- Where the radio is, and what its motion sensor feels
typedef struct {
	double x, y;
	int body;
} where_t;
static where_t table(double t) { (void)t; return (where_t){ 0, 0, BODY_STILL }; }
static where_t table_0(double t) { (void)t; return (where_t){ 0, 0, BODY_UNKNOWN }; }
static where_t handled(double t)	// picked up for a minute every quarter of an hour
{
	const double k = fmod(t, 900);
	return (where_t){ k < 60 ? 2 * sin(k / 5) : 0, 0, k >= 64 ? BODY_STILL : fmod(k, 10) < 5 ? BODY_WALKS : BODY_STIRS };
}
static where_t in_hand(double t) { (void)t; return (where_t){ 0, 0, BODY_STIRS }; }
static where_t walked(double t, int go, int rest)	// 1.3 m/s round blocks of 390 m, ten minutes' rest an hour
{
	const double k = fmod(t, 3600), m = floor(t / 3600) * 3000 + (k < 3000 ? k : 3000), side = 390, r = fmod(1.3 * m, 4 * side);
	const double x = r < side ? r : r < 2 * side ? side : r < 3 * side ? 3 * side - r : 0;
	const double y = r < side ? 0 : r < 2 * side ? r - side : r < 3 * side ? side : 4 * side - r;
	return (where_t){ x, y, k < 3000 ? go : rest };
}
static where_t walk(double t) { return walked(t, BODY_WALKS, BODY_STIRS); }
static where_t walk_0(double t) { return walked(t, BODY_UNKNOWN, BODY_UNKNOWN); }
static where_t slowly(double t, int b)
{
	const double m = 0.4 * t;
	return (where_t){ m * 0.8 + 10 * sin(m / 60), m * 0.6 + 8 * sin(m / 37), b };
}
static where_t slow(double t) { return slowly(t, BODY_WALKS); }
static where_t slow_0(double t) { return slowly(t, BODY_UNKNOWN); }
static where_t drift(double t) { return (where_t){ 0.25 * t, 0.1 * t, BODY_STIRS }; }
static where_t glide(double t) { return (where_t){ 0.5 * t, 0.2 * t, BODY_STILL }; }
static where_t drive(double t, int go, int rest)	// 50 km/h, and half a minute at the lights
{
	const double k = fmod(t, 90), a = k < 10 ? 0.7 * k * k : k < 50 ? 70 + 14 * (k - 10) : k < 60 ? 630 + 14 * (k - 50) - 0.7 * (k - 50) * (k - 50) : 700;
	return (where_t){ floor(t / 90) * 700 + a, 0, k < 60 ? go : rest };
}
static where_t car(double t) { return drive(t, BODY_STIRS, BODY_STILL); }
static where_t car_0(double t) { return drive(t, BODY_UNKNOWN, BODY_UNKNOWN); }
static where_t smooth(double t) { return (where_t){ 27.0 * t, 0, BODY_STILL }; }

typedef struct {
	const char *name;
	double hours;
	where_t (*at)(double t);
} way_t;
enum { TABLE, TABLE_0, HANDLED, IN_HAND, WALK, WALK_0, SLOW, SLOW_0, DRIFT, GLIDE, CAR, CAR_0, SMOOTH, WAYS };
static const way_t ways[WAYS] = {
	[TABLE] = { "on a table", 8, table }, [TABLE_0] = { "... with no motion sensor", 8, table_0 },
	[HANDLED] = { "... picked up now and then", 8, handled }, [IN_HAND] = { "in a hand, sitting", 2, in_hand },
	[WALK] = { "a walk with rests", 4, walk }, [WALK_0] = { "... with no motion sensor", 4, walk_0 },
	[SLOW] = { "0.4 m/s", 2, slow }, [SLOW_0] = { "... with no motion sensor", 2, slow_0 },
	[DRIFT] = { "a boat drifts, 0.27 m/s", 2, drift }, [GLIDE] = { "... and it lies still in it, 0.54", 1, glide },
	[CAR] = { "a car, and lights", 1, car }, [CAR_0] = { "... with no motion sensor", 1, car_0 }, [SMOOTH] = { "a car on glass", 0.5, smooth },
};

// A second of the motion sensor, thousandths of g
static void feels(int body)
{
	static double tx, ty, step;
	for (int i = 0; i < STILL_HZ; i++) {
		double noise = body == BODY_UNKNOWN ? 0 : 1.2, a = 0;	// (one that is stuck counts as none)
		if (body == BODY_STIRS || body == BODY_WALKS) {
			const double s = body == BODY_WALKS ? 8 : 6;
			noise = body == BODY_WALKS ? 45 : 14;
			tx += s * gauss() - 0.02 * tx;
			ty += s * gauss() - 0.02 * ty;
		}
		if (body == BODY_WALKS) {
			step += 6.283 * 1.9 / STILL_HZ;
			a = 170 * sin(step) + 60 * sin(2 * step);
		}
		if (body == BODY_UNKNOWN)
			still_shake(0, 0, 1000, sim_ms);
		else
			still_shake((float)(120 + tx + noise * gauss() + 0.4 * a), (float)(-60 + ty + noise * gauss()), (float)(985 + a + noise * gauss()),
				    sim_ms - 1000u + (uint32_t)(i + 1) * 1000u / STILL_HZ);
	}
}

typedef struct {
	double went, odo, track, off, still;	// how far it went; what the odometer and the track say; the farthest off it was; how much of the time it was still
	uint32_t points;
	double up;				// what it climbed
} got_t;

static double trk;
static bool first;
static nav_point_t last;
static uint32_t pts;
static bool pt(const nav_point_t *p, void *c)
{
	(void)c;
	if (!first && !p->seg_start)
		trk += nav_distance_m(p->lat, p->lon, last.lat, last.lon);
	first = false;
	last = *p;
	pts++;
	return true;
}

static void cksum(char *s)
{
	unsigned x = 0;
	for (const char *p = s + 1; *p; p++)
		x ^= (unsigned char)*p;
	sprintf(s + strlen(s), "*%02X\r\n", x);
}

enum { RAW, FILTERED, WHOLE };	// straight to the navigation; by way of still.c; and as the receiver's own sentences, through gps.c
static got_t run(const air_t *a, const way_t *w, int seed, int how, double cold)
{
	got_t g = { 0 };
	rs = 88172645463325252ull + (uint64_t)seed * 7919u;
	for (int i = 0; i < 50; i++)
		u01();
	navigate_trip_reset();
	navigate_track_clear();
	for (int i = 0; i < 20; i++)
		navigate_poll(sim_ms += 1000);
	still_reset();
	double e1x = a->far1 * gauss(), e1y = a->far1 * gauss(), e2x = a->far2 * gauss(), e2y = a->far2 * gauss(), wx = 0, wy = 0, jx = 0, jy = 0, vx = 0,
	       vy = 0, says = 0, up = 0, cx = cold * gauss(), cy = cold * gauss(), n = 0, still = 0;
	where_t was = w->at(0);
	double px = was.x + e1x, py = was.y + e1y;
	int gone = 0;
	const double lat0 = -37.7, lon0 = 175.2, mlat = 0.0111319, mlon = 0.0111319 * cos(lat0 * 0.0174532925);
	for (int t = 1; t <= (int)(w->hours * 3600); t++) {
		const where_t at = w->at(t);
		const double tx = at.x - was.x, ty = at.y - was.y;
		g.went += hypot(tx, ty);
		was = at;
		sim_ms += 1000;
		feels(at.body);
		e1x += -e1x / a->slow1 + a->far1 * sqrt(2 / a->slow1) * gauss();
		e1y += -e1y / a->slow1 + a->far1 * sqrt(2 / a->slow1) * gauss();
		e2x += -e2x / a->slow2 + a->far2 * sqrt(2 / a->slow2) * gauss();
		e2y += -e2y / a->slow2 + a->far2 * sqrt(2 / a->slow2) * gauss();
		wx += -wx / a->v_s + a->v * sqrt(2 / a->v_s) * gauss();
		wy += -wy / a->v_s + a->v * sqrt(2 / a->v_s) * gauss();
		jx *= 0.85;
		jy *= 0.85;
		if (u01() < a->jumps) {
			jx += a->jump * gauss();
			jy += a->jump * gauss();
		}
		says += -says / 60 + 0.25 * sqrt(2 / 60.) * gauss();
		up += -up / 200 + 1.5 * a->far1 * sqrt(2 / 200.) * gauss();
		vx += 0.6 * (tx + wx + jx - vx);
		vy += 0.6 * (ty + wy + jy - vy);
		px += vx + 0.12 * (at.x + e1x + e2x - px - vx);
		py += vy + 0.12 * (at.y + e1y + e2y - py - vy);
		cx *= 0.93;
		cy *= 0.93;
		cold *= 0.93;
		if (gone && !--gone) {		// back, and somewhere else
			px = at.x + e1x + e2x + 1.5 * a->far1 * gauss();
			py = at.y + e1y + e2y + 1.5 * a->far1 * gauss();
		} else if (!gone && u01() < a->loses) {
			gone = 5 + (int)(55 * u01());
		}
		if (gone) {
			if (how != WHOLE)
				navigate_fix(NULL, sim_ms);
			else
				gps_poll();
			navigate_poll(sim_ms);
			continue;
		}
		const double acc = hypot(a->says * exp(says), 1.4 * cold), sp = hypot(vx, vy);
		const int32_t lat = (int32_t)lround(lat0 * 1e7 + (py + cy) / mlat), lon = (int32_t)lround(lon0 * 1e7 + (px + cx) / mlon);
		still_fix_t f = { .ms = sim_ms, .lat = lat, .lon = lon, .alt_m = (int16_t)lround(40 + up), .acc_dm = (uint16_t)(acc * 10), .hdop10 = 12, .sats = 9,
				  .has_v = true, .vn = (int16_t)(vy * 100), .ve = (int16_t)(vx * 100), .v_acc = (uint16_t)(100 * (0.05 + 1.2 * a->v)) };
		still_place_t o = { f.lat, f.lon, f.alt_m, false };
		if (how == WHOLE) {
			char s[160];
			const double la = fabs(lat * 1e-7), lo = lon * 1e-7, knots = sp * 1.943844, to = fmod(atan2(vx, vy) * 57.29578 + 360, 360);
			sprintf(s, "$GNGGA,%02d%02d%02d.00,%02d%09.6f,S,%03d%09.6f,E,1,09,1.20,%.1f,M,20.0,M,,", t / 3600 % 24, t / 60 % 60, t % 60, (int)la, (la - (int)la) * 60,
				(int)lo, (lo - (int)lo) * 60, 40 + up);
			cksum(s);
			sim_gps(s);
			if (knots < 0.15)	// (it gives no course then)
				sprintf(s, "$GNRMC,%02d%02d%02d.00,A,%02d%09.6f,S,%03d%09.6f,E,%.3f,,291226,,,A", t / 3600 % 24, t / 60 % 60, t % 60, (int)la, (la - (int)la) * 60,
					(int)lo, (lo - (int)lo) * 60, knots);
			else
				sprintf(s, "$GNRMC,%02d%02d%02d.00,A,%02d%09.6f,S,%03d%09.6f,E,%.3f,%.2f,291226,,,A", t / 3600 % 24, t / 60 % 60, t % 60, (int)la,
					(la - (int)la) * 60, (int)lo, (lo - (int)lo) * 60, knots, to);
			cksum(s);
			sim_gps(s);
#if KD_SUPREME
			sim_sure_of = (hw_gps_sure_t){ .acc_dm = f.acc_dm, .vn = f.vn, .ve = f.ve, .v_acc = f.v_acc };
#endif
			gps_poll();
			nav_view_t v;
			navigate_view(&v);
			o = (still_place_t){ v.pos.lat, v.pos.lon, v.pos.alt_m, G.still };
			CHECK(!G.still || (v.pos.speed_kmh == 0 && v.pos.course == NAV_COURSE_NONE), "%u km/h", v.pos.speed_kmh);
		} else {
			if (how == FILTERED)
				still_fix(&f, &o);
			nav_fix_t d = { .lat = o.lat, .lon = o.lon, .alt_m = o.alt_m, .speed_kmh = o.still ? 0 : (uint16_t)(sp * 3.6), .course = NAV_COURSE_NONE,
					.time = 1000 + (uint32_t)t, .hdop10 = 12, .sats = 9, .mode = 3 };
			navigate_fix(&d, sim_ms);
		}
		navigate_poll(sim_ms);
		const double off = hypot((o.lon - lon0 * 1e7) * mlon - at.x, (o.lat - lat0 * 1e7) * mlat - at.y);
		if (off > g.off)
			g.off = off;
		still += o.still;
		n++;
	}
	nav_view_t v;
	navigate_view(&v);
	g.odo = v.trip.odo_m;
	g.up = v.trip.ascent_m;
	trk = 0;
	first = true;
	pts = 0;
	navigate_track_each(1u << 30, pt, NULL);
	g.track = trk;
	g.points = pts;
	g.still = still / n;
	return g;
}

static got_t tries(int air, int way, int how, int seeds, double cold)
{
	got_t m = { 0 };
	for (int s = 0; s < seeds; s++) {
		const got_t g = run(&airs[air], &ways[way], s, how, cold);
		m.went = g.went;
		m.odo += g.odo / seeds;
		m.track += g.track / seeds;
		m.up += g.up / seeds;
		m.still += g.still / seeds;
		m.points += g.points / (unsigned)seeds;
		if (g.off > m.off)
			m.off = g.off;
	}
	return m;
}

static void body_checks(void)
{
	// Each by what it feels like, within seconds
	static const struct {
		int feels, says;
	} k[] = { { BODY_STILL, BODY_STILL }, { BODY_WALKS, BODY_WALKS }, { BODY_STIRS, BODY_STIRS }, { BODY_STILL, BODY_STILL }, { BODY_UNKNOWN, BODY_UNKNOWN }, { BODY_STILL, BODY_STILL } };
	for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
		int right = 0;
		for (int t = 0; t < 60; t++) {
			sim_ms += 1000;
			feels(k[i].feels);
			right += t >= 6 && still_body(sim_ms) == k[i].says;
		}
		CHECK(right >= 53, "%d: %d of 54 seconds", k[i].feels, right);
	}
	// A knock on the table isn't lying still, and it lies still again soon
	for (int i = 0; i < STILL_HZ; i++)
		still_shake(0, i == 7 ? 260 : 0, i == 8 ? 700 : 1000, sim_ms += 50);
	CHECK(still_body(sim_ms) == BODY_STIRS, "%d", still_body(sim_ms));
	for (int t = 0; t < 6; t++) {
		sim_ms += 1000;
		feels(BODY_STILL);
	}
	CHECK(still_body(sim_ms) == BODY_STILL, "%d", still_body(sim_ms));
	// One that stops, or doesn't feel the earth, says nothing
	CHECK(still_body(sim_ms + 2900) == BODY_STILL && still_body(sim_ms + 3100) == BODY_UNKNOWN, "it goes on being believed");
	for (int i = 0; i < 6 * STILL_HZ; i++)
		still_shake((float)gauss(), (float)gauss(), (float)gauss(), sim_ms += 50);
	CHECK(still_body(sim_ms) == BODY_UNKNOWN, "%d", still_body(sim_ms));
}

int main(int argc, char **argv)
{
	sim_ms = 5000;
	settings_load();
	tnb_glue_init();
	navigate_init(hw_ms());
	gps_start();
	if (argc > 1) {
		printf("%-34s %-12s %8s |%9s %9s %6s %5s |%8s %8s %6s %5s %6s %5s\n", "", "", "km went", "odometer", "track", "points", "up", "odometer", "track", "points",
		       "up", "off", "still");
		for (int w = 0; w < WAYS; w++)
			for (int a = 0; a < AIRS; a++) {
				const got_t r = tries(a, w, RAW, atoi(argv[1]), 0), f = tries(a, w, FILTERED, atoi(argv[1]), 0);
				printf("%-34s %-12s %8.2f |%9.2f %9.2f %6u %5.0f |%8.2f %8.2f %6u %5.0f %4.0f m %4.0f%%\n", ways[w].name, airs[a].name, f.went / 1000,
				       r.odo / 1000, r.track / 1000, r.points, r.up, f.odo / 1000, f.track / 1000, f.points, f.up, f.off, f.still * 100);
			}
		return 0;
	}
	body_checks();
	got_t g;

	// What it was about: kilometers from a table, and with it none
	g = tries(WINDOW, TABLE, RAW, 2, 0);
	CHECK(g.odo > 8000 && g.track > 2000, "the pretend GPS doesn't wander: %.0f m, %.0f m", g.odo, g.track);
	static const double table_m[AIRS] = { 1, 20, 90, 250, 600 }, table_up[AIRS] = { 1, 12, 30, 70, 130 }, alone_m[AIRS] = { 1, 120, 900, 3300, 1e9 };
	for (int a = 0; a < AIRS; a++) {
		g = tries(a, TABLE, FILTERED, 4, 0);
		CHECK(g.odo <= table_m[a] && g.track <= table_m[a] && g.still > 0.99, "%s: %.0f m and %.0f m of track in 8 h", airs[a].name, g.odo, g.track);
		CHECK(g.up <= table_up[a], "%s: it climbed %.0f m", airs[a].name, g.up);
		g = tries(a, TABLE_0, FILTERED, 4, 0);
		CHECK(g.odo <= alone_m[a], "%s, no sensor: %.0f m in 8 h", airs[a].name, g.odo);
		g = tries(a, TABLE, FILTERED, 4, 60);		// from a cold start, which begins somewhere else
		CHECK(g.odo <= table_m[a] + 120, "%s, a cold start: %.0f m in 8 h", airs[a].name, g.odo);
	}
	g = tries(WINDOW, HANDLED, FILTERED, 4, 0);
	CHECK(g.odo <= 300, "picked up now and then: %.0f m in 8 h", g.odo);
	g = tries(WINDOW, IN_HAND, FILTERED, 4, 0);
	CHECK(g.odo <= 300, "in a hand: %.0f m in 2 h", g.odo);

	// ... and what does go somewhere still does, as far as it did, and is where it is
	static const struct {
		int air, way;
		double most_off, more;		// meters behind at most; how much too far the odometer may be (the navigation's own steps make some of it)
	} go[] = {
		{ SKY, WALK, 25, 0.14 }, { SKY, WALK_0, 25, 0.14 }, { BUSH, WALK, 45, 0.08 }, { BUSH, WALK_0, 45, 0.08 }, { SKY, SLOW, 15, 0.12 }, { SKY, SLOW_0, 20, 0.12 },
		{ BUSH, SLOW, 45, 0.2 }, { BUSH, SLOW_0, 75, 0.2 }, { SKY, DRIFT, 25, 0.1 }, { BUSH, DRIFT, 90, 0.15 }, { SKY, GLIDE, 70, 0.1 },
		{ SKY, CAR, 45, 0.03 }, { SKY, CAR_0, 45, 0.03 }, { BUSH, CAR, 60, 0.03 }, { SKY, SMOOTH, 40, 0.02 }, { WINDOW, SMOOTH, 70, 0.02 },
	};
	for (size_t i = 0; i < sizeof(go) / sizeof(go[0]); i++) {
		g = tries(go[i].air, go[i].way, FILTERED, 4, 0);
		CHECK(g.off <= go[i].most_off, "%s, %s: %.0f m off", ways[go[i].way].name, airs[go[i].air].name, g.off);
		CHECK(g.odo >= g.went * 0.93 && g.odo <= g.went * (1 + go[i].more), "%s, %s: %.0f m of %.0f", ways[go[i].way].name, airs[go[i].air].name, g.odo, g.went);
		CHECK(g.track >= g.went * 0.9 && g.track <= g.went * 1.06, "%s, %s: a track of %.0f m of %.0f", ways[go[i].way].name, airs[go[i].air].name, g.track, g.went);
	}

	// The whole way, from the receiver's sentences: with what else a u-blox says, and without
#if KD_SUPREME
	for (int s = 1; s >= 0; s--) {
		sim_sure = s;
		g = run(&airs[WINDOW], &ways[TABLE], 3, WHOLE, 0);
		CHECK(g.odo <= 120 && g.track <= 120 && g.still > 0.99, "%s: %.0f m, %.0f m of track in 8 h", s ? "u-blox" : "sentences alone", g.odo, g.track);
		g = run(&airs[BUSH], &ways[WALK], 3, WHOLE, 0);
		CHECK(g.odo >= g.went * 0.93 && g.odo <= g.went * 1.12 && g.off <= 60, "%s, a walk: %.0f m of %.0f, %.0f m off", s ? "u-blox" : "sentences alone", g.odo, g.went, g.off);
	}
#endif
	printf("still: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
