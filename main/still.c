// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// See still.h. It is in one of two states: it goes somewhere, and every fix is passed on; or it stays, and the place it stays at
// is what everybody gets. host/test_still.c has the pretend GPS that the numbers here were found with
#include "still.h"
#include <math.h>
#include <string.h>

typedef struct {
	int32_t lat, lon;
} at_t;
typedef struct {
	float e, n;		// meters, east and north
} vec_t;

#define SMOOTH_S 3.0f		// the place, smoothed over so long
#define SMOOTH_V_S 4.0f		// ... and the speed
#define BACK 30u		// so many places back it looks,
#define BACK_MS 5000u		// ... one of every so long
#define GAP_MS 10000u		// so long without a fix, and it may have gone somewhere meanwhile

// It leaves: from this many times as far as the receiver says that it may be off (that is what it is, two times of three), or
// three times as far as it has been seen to wander here, but not more than the second. Its speed has to have gone two thirds of
// that way too; and all that for so many seconds
#define FAR 2.4f
#define FAR_MOST 4.5f
#define WITH 0.65f
#define SURE_S 8.0f
#define PACE 3.5f		// a walk is one from its speed alone, at so many times as much as that may be off
// It stays: so long within so many times as far as it may be off, with a speed that is none by the receiver's own word
#define REST_S 10.0f
#define ROUND 1.6f
#define NONE_V 2.0f
#define NONE_RUN 2.2f

static volatile uint32_t lies_s;		// for so many seconds on end the motion sensor has said that it lies still
static struct {
	bool any, stays;
	uint32_t ms;		// the last fix
	at_t near;		// where it is, smoothed
	vec_t v;		// its speed, smoothed
	float knows;		// how much of the time it says one (1: always)
	at_t given;		// what was passed on last
	int16_t alt;
	// while it stays
	at_t at;		// the place that everybody gets
	vec_t run;		// what its speed adds up to since
	struct {
		uint32_t ms;
		at_t near;
		vec_t run;
	} back[BACK];		// where it was, and what its speed had added up to, for the last two and a half minutes
	uint8_t back_n, back_i;
	uint32_t lay_ms;	// when the motion sensor last said that it lies still: what the GPS says since then is a way, before it isn't
	at_t mean, lately;	// of all fixes since, and of the last minute's; how far they lie around it (squared), and how many they are
	float spread2;
	uint32_t n, looked_ms;
	float alt_at, alt_mean;	// the height that everybody gets, and that of all fixes since: a GPS's height wanders farther than its place,
	uint16_t alt_n;		// ... and the trip computer would climb a hill on a table
	uint8_t alt_moved;
	float fast_s, walk_s, slow_s, glide_s, gone_s;	// for so long it has looked like leaving
	uint8_t moved;		// so often the place was put right
	bool blind;		// there was a time without fixes, and it may have moved in it
	uint32_t blind_ms;
	// while it goes
	at_t base;		// it is near here since...
	uint32_t base_ms;
	vec_t base_run;
} s;

static float cos_lat = 1.0f;
static vec_t from(at_t a, at_t b)
{
	return (vec_t){ (float)(b.lon - a.lon) * 0.0111319f * cos_lat, (float)(b.lat - a.lat) * 0.0111319f };
}
static at_t by(at_t a, vec_t d)
{
	return (at_t){ a.lat + (int32_t)lroundf(d.n / 0.0111319f), a.lon + (int32_t)lroundf(d.e / (0.0111319f * cos_lat)) };
}
static float len(vec_t a) { return sqrtf(a.e * a.e + a.n * a.n); }
static vec_t times(vec_t a, float k) { return (vec_t){ a.e * k, a.n * k }; }
static vec_t plus(vec_t a, vec_t b) { return (vec_t){ a.e + b.e, a.n + b.n }; }
static float most(float a, float b) { return a > b ? a : b; }
static float least(float a, float b) { return a < b ? a : b; }
// How much of the way d the speed's own sum went with it
static float along(vec_t run, vec_t d)
{
	const float l = len(d);
	return l > 0.5f ? (run.e * d.e + run.n * d.n) / l : 0.0f;
}

void still_reset(void) { memset(&s, 0, sizeof(s)); }
bool still_now(void) { return s.any && s.stays; }

// How far off it may be, meters. Where the receiver doesn't say so itself: from the satellites' geometry
static float accuracy(const still_fix_t *f)
{
	float a = f->acc_dm ? (float)f->acc_dm / 10.0f : f->hdop10 ? (float)f->hdop10 * 0.4f : 8.0f;
	if (!f->acc_dm && f->sats && f->sats < 6)
		a *= 1.7f;
	return least(most(a, 2.0f), 200.0f);
}

static void stay(at_t at, uint32_t ms)
{
	s.stays = true;
	s.at = s.mean = s.lately = at;
	s.run = (vec_t){ 0, 0 };
	s.back_n = s.back_i = 0;
	s.lay_ms = ms;
	s.spread2 = 0;
	s.n = 0;
	s.alt_n = 0;
	s.alt_mean = 0;
	s.alt_moved = 0;
	s.looked_ms = ms;
	s.fast_s = s.walk_s = s.slow_s = s.glide_s = s.gone_s = 0;
	s.moved = 0;
	s.blind = false;
}

static void go(at_t p, uint32_t ms)
{
	s.stays = false;
	s.base = p;
	s.base_ms = ms;
	s.base_run = (vec_t){ 0, 0 };
}

static void count(float *for_s, bool yes, float dt) { *for_s = yes ? *for_s + dt : 0; }

// It stays: does this look like leaving?
static bool leaves(const still_fix_t *f, float acc, vec_t v, float v_acc, float dt, int body)
{
	const float spread = sqrtf(s.spread2), speed = len(v), smooth = len(s.v);
	const bool walks = body == BODY_WALKS, after = s.blind && f->ms - s.blind_ms < 60000u;
	if (body == BODY_STILL)
		s.lay_ms = f->ms;
	// Its places of the last minutes, each with this one: a way is one that its speed has gone too. A GPS that wanders says of its
	// place that it moves, and of its speed that it doesn't, or not that way
	const float r = walks ? most(8.0f, 0.75f * FAR * acc) : most(10.0f, least(most(FAR * acc, 3.0f * spread), FAR_MOST * acc));
	const bool mute = s.knows < 0.5f;	// (one that says no speed: by its places alone, and those have to be sure for longer)
	bool walk = false, slow = false, glide = false;
	for (unsigned i = 0; i < s.back_n; i++) {
		const vec_t d = from(s.back[i].near, s.near), run = plus(s.run, times(s.back[i].run, -1.0f));
		const float l = len(d), with = mute ? l : along(run, d);
		if (with < 0.6f * l || len(run) > 2.5f * l)
			continue;
		glide |= with >= 0.7f * l && l >= most(30.0f, 6.0f * acc);
		if ((int32_t)(s.back[i].ms - s.lay_ms) < 0)
			continue;	// (where it lay then it lay until lay_ms: how far off the GPS was isn't a way)
		walk |= l >= most(5.0f, 0.8f * acc);
		slow |= l >= (mute ? 1.6f * r : r) && with >= WITH * l;
	}
	// At a walking pace; more slowly, and then farther than it is ever off here; fast, and it is sure of it: a car, a boat
	count(&s.walk_s, walk && smooth >= most(walks ? 0.4f : 0.6f, PACE * v_acc), dt);
	count(&s.slow_s, slow, dt);
	count(&s.fast_s, speed >= 2.5f && v_acc <= speed / 4.0f && smooth >= 0.7f * speed, dt);
	// However still it lies: a smooth road, a boat that glides. And far away for good, however it got there; sooner after a time
	// without fixes
	const float far = len(from(s.at, s.near));
	count(&s.glide_s, glide, dt);
	count(&s.gone_s, after ? far >= 20.0f + 3.0f * acc : body != BODY_STILL && far >= most(100.0f, 8.0f * acc), dt);
	if (s.glide_s >= 30.0f || s.gone_s >= (after ? 10.0f : 60.0f))
		return true;
	if (body == BODY_STILL)
		return s.fast_s >= 8.0f && glide;
	return s.walk_s >= 3.0f || s.slow_s >= (mute ? 20.0f : SURE_S) || s.fast_s >= 3.0f;
}

void still_fix(const still_fix_t *f, still_place_t *out)
{
	const at_t p = { f->lat, f->lon };
	const float acc = accuracy(f);
	const vec_t v = f->has_v ? (vec_t){ (float)f->ve / 100.0f, (float)f->vn / 100.0f } : (vec_t){ 0, 0 };
	const float v_acc = f->v_acc ? (float)f->v_acc / 100.0f : 0.1f + 0.03f * acc;
	const int body = still_body(f->ms);
	cos_lat = cosf((float)f->lat * 1e-7f * 0.01745329f);
	if (!s.any) {
		s.any = true;
		s.near = s.given = p;
		s.v = v;
		s.knows = f->has_v;
		s.ms = f->ms;
		go(p, f->ms);
	}
	const uint32_t since = f->ms - s.ms;
	const float dt = least((float)since / 1000.0f, 5.0f);
	s.ms = f->ms;
	if (since > GAP_MS) {
		s.near = p;
		s.v = v;
		if (s.stays) {
			s.blind = body != BODY_STILL || lies_s < since / 1000u + 4u;	// (it takes four to say so)
			s.blind_ms = f->ms;
			s.back_n = s.back_i = 0;
		} else {
			go(p, f->ms);
		}
	}
	s.near = by(s.near, times(from(s.near, p), least(1.0f, dt / SMOOTH_S)));
	s.v = plus(times(s.v, 1.0f - least(1.0f, dt / SMOOTH_V_S)), times(v, least(1.0f, dt / SMOOTH_V_S)));
	s.knows += ((f->has_v ? 1.0f : 0.0f) - s.knows) * least(1.0f, dt / 30.0f);

	if (s.stays) {
		s.run = plus(s.run, times(v, dt));
		if (leaves(f, acc, v, v_acc, dt, body)) {
			go(p, f->ms);
		} else {
			const unsigned last = (s.back_i + BACK - 1u) % BACK;
			if (!s.back_n || f->ms - s.back[last].ms >= BACK_MS) {
				s.back[s.back_i].ms = f->ms;
				s.back[s.back_i].near = s.near;
				s.back[s.back_i].run = s.run;
				s.back_i = (uint8_t)((s.back_i + 1u) % BACK);
				s.back_n += s.back_n < BACK;
			}
			// Its place, better the longer it stays
			const vec_t d = from(s.mean, p);
			s.n++;
			s.mean = by(s.mean, times(d, 1.0f / (float)(s.n < 600u ? s.n : 600u)));
			s.lately = by(s.lately, times(from(s.lately, p), 1.0f / (float)(s.n < 60u ? s.n : 60u)));
			s.spread2 += (d.e * d.e + d.n * d.n - s.spread2) / (float)(s.n < 300u ? s.n : 300u);
			if (f->alt_m != STILL_NO_ALT) {
				s.alt_n += s.alt_n < 600u;
				s.alt_mean += ((float)f->alt_m - s.alt_mean) / (float)s.alt_n;
				if (s.alt_n <= 30u) {
					s.alt_at = s.alt_mean;
				} else if (fabsf(s.alt_mean - s.alt_at) > most(15.0f, 3.0f * acc) * (float)(1u << s.alt_moved)) {
					s.alt_at = s.alt_mean;
					s.alt_moved += s.alt_moved < 6;
				}
			}
			if (s.n <= 30u) {
				s.at = s.mean;
			} else if (f->ms - s.looked_ms >= 30000u) {	// it wasn't settled yet when it came to stay: put right, each time for a bigger mistake
				s.looked_ms = f->ms;
				const float off = most(30.0f, 2.5f * acc) * (float)(1u << s.moved);
				if (len(from(s.at, s.lately)) > off && len(from(s.at, s.mean)) > 0.4f * off) {
					s.at = s.mean = s.lately;
					s.n = 60;
					s.moved += s.moved < 6;
				}
			}
		}
	}
	if (!s.stays) {
		const float r = least(most((body == BODY_WALKS ? 1.0f : ROUND) * acc, 6.0f), 30.0f);
		if (len(from(s.base, s.near)) > r) {
			s.base = s.near;
			s.base_ms = f->ms;
			s.base_run = (vec_t){ 0, 0 };
		}
		s.base_run = plus(s.base_run, times(v, dt));
		const float t = (float)(f->ms - s.base_ms) / 1000.0f, need = body == BODY_STILL ? 5.0f : body == BODY_WALKS ? 40.0f : REST_S;
		if (t >= need && len(s.base_run) < (body == BODY_STILL ? r : most(2.0f, NONE_RUN * v_acc * sqrtf(6.0f * t))) &&
		    len(s.v) < (body == BODY_STILL ? 1.5f : most(0.35f, least(NONE_V * v_acc, 1.0f))))
			stay(s.near, f->ms);
	}
	if (s.stays) {
		s.given = s.at;
		s.alt = s.alt_n ? (int16_t)lroundf(s.alt_at) : f->alt_m;
	} else {
		// Where it hardly knows its place, less than half of what it may be off isn't a way
		if (acc <= 8.0f || len(from(s.given, p)) >= 0.5f * acc)
			s.given = p;
		s.alt = f->alt_m;
	}
	*out = (still_place_t){ s.given.lat, s.given.lon, s.alt, s.stays };
}

// ---- The motion sensor -------------------------------------------------------------------------------------------------
#define REST_MG 12.0f		// what shakes and tilts it on a table is less than this, thousandths of g; a breath moves it more,
#define STEP_MG 60.0f		// ... and a step in a pocket or a pack more than this
static struct {
	int n;
	float x0, y0, z0;		// this second's first sample; the sums are of the way from that
	float x, y, z, xx, yy, zz;
	bool differs;
	float px, py, pz;		// the second before's middle
	bool have;
	uint8_t quiet, stuck, steps;	// so many quiet seconds in a row; so many with one and the same reading; of the last five, those with a step (a bit each)
} b;
static volatile uint8_t body = BODY_UNKNOWN;
static volatile uint32_t body_ms;

int still_body(uint32_t ms) { return body != BODY_UNKNOWN && ms - body_ms > 3000u ? BODY_UNKNOWN : body; }

void still_shake(float x, float y, float z, uint32_t ms)
{
	if (b.n == 0) {
		b.x0 = x, b.y0 = y, b.z0 = z;
		b.x = b.y = b.z = b.xx = b.yy = b.zz = 0;
		b.differs = false;
	}
	x -= b.x0, y -= b.y0, z -= b.z0;
	b.differs |= x != 0 || y != 0 || z != 0;
	b.x += x, b.y += y, b.z += z;
	b.xx += x * x, b.yy += y * y, b.zz += z * z;
	if (++b.n < STILL_HZ)
		return;
	const float k = 1.0f / (float)b.n, mx = b.x * k, my = b.y * k, mz = b.z * k;
	const float shake = sqrtf(most(0.0f, b.xx * k - mx * mx + b.yy * k - my * my + b.zz * k - mz * mz));
	const float ax = b.x0 + mx, ay = b.y0 + my, az = b.z0 + mz;
	const float g = sqrtf(ax * ax + ay * ay + az * az);
	const float tilt = b.have ? sqrtf((ax - b.px) * (ax - b.px) + (ay - b.py) * (ay - b.py) + (az - b.pz) * (az - b.pz)) : 0.0f;
	b.px = ax, b.py = ay, b.pz = az;
	b.have = true;
	b.n = 0;
	b.steps = (uint8_t)((b.steps << 1 | (shake >= STEP_MG)) & 0x1Fu);
	b.quiet = shake < REST_MG && tilt < REST_MG ? (uint8_t)(b.quiet < 200 ? b.quiet + 1 : 200) : 0;
	b.stuck = b.differs ? 0 : (uint8_t)(b.stuck < 200 ? b.stuck + 1 : 200);
	body_ms = ms;
	// One that doesn't feel the earth, or never the least difference, isn't to be believed
	body = g < 700.0f || g > 1300.0f || b.stuck >= 2 ? BODY_UNKNOWN : b.quiet >= 4 ? BODY_STILL : __builtin_popcount(b.steps) >= 3 ? BODY_WALKS : BODY_STIRS;
	lies_s = body == BODY_STILL ? lies_s + 1u : 0;
}
