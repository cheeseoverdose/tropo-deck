// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The squares relief.c draws, made from the joined surveys: the light on every dot, and the island's colours, are worked
// out here once, as the page's own drawing does it for every dot of every picture. Runs on a computer, not on the radio.
#include "relief.h"
#include <math.h>
#include <string.h>

#define S BK_S
#define EDGE 6
#define NONE 65535
#define HIGH 2.1f			// high water, metres over chart datum: where the land starts
#define TALL 2.0f			// the light is that on ground drawn twice as high
enum { K_LAND = 3, K_GUESS = 5, K_GRID = 6, K_ISLET = 7, K_LAKE = 8, K_ROUGH = 9, K_SWATH = 10, K_OCEAN = 11,
       K_ASH = 12, K_FLOOR = 13, K_PALE = 14, K_CRATER = 15, K_SHIP = 1, K_LANE = 254 };	// (what covers White Island, traced from photos: bare ash, the crater's floor, pale ground, its lake)

static float cl(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float ss(float a, float b, float v) { float t = cl((v - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }
static float mix(float a, float b, float t) { return a + (b - a) * t; }
// A sine, good to a thousandth: a dot of the land has a dozen of them, and the library's took most of the time a square of it did
static float wave_(float x)
{
	x *= 0.15915494f;
	x -= floorf(x + 0.5f);
	x *= 8 - 16 * fabsf(x);
	return x * (0.225f * fabsf(x) + 0.775f);
}

static bool inside(const float (*p)[2], int n, float x, float y)
{
	bool in = false;
	for (int i = 0, j = n - 1; i < n; j = i++)
		if ((p[i][1] > y) != (p[j][1] > y) && x < (p[j][0] - p[i][0]) * (y - p[i][1]) / (p[j][1] - p[i][1]) + p[i][0])
			in = !in;
	return in;
}

// Steps too small for the colours of a dot are kept on the average by a pattern
static const uint8_t bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
static uint32_t rgb555(const float c[3], int x, int y)
{
	uint32_t o = RL_LAND;
	float d = (bayer[y & 3][x & 3] + 0.5f) / 16.0f;
	for (int k = 0; k < 3; k++) {
		int v = (int)(cl(c[k], 0, 1) * 31.0f + d);
		o |= (uint32_t)(v > 31 ? 31 : v) << (10 - 5 * k);
	}
	return o;
}

static uint32_t dot(const bk_src_t *s, int x, int y)		// what it looks like
{
	const uint16_t *a = s->raw + y * S + x;
	float g[3][3], h0 = (float)a[0] * s->step - s->zero;
	for (int j = -1; j <= 1; j++)
		for (int i = -1; i <= 1; i++) {
			uint16_t v = a[j * S + i];
			g[j + 1][i + 1] = v == NONE ? h0 : (float)v * s->step - s->zero;
		}
	const float c = s->cell, X = s->x + (float)(x - EDGE) * c, Y = s->y - (float)(y - EDGE) * c;
	float soft[2] = { ((g[0][2] - g[0][0]) + 4 * (g[1][2] - g[1][0]) + (g[2][2] - g[2][0])) / (12 * c),
			  ((g[0][0] - g[2][0]) + 4 * (g[0][1] - g[2][1]) + (g[0][2] - g[2][2])) / (12 * c) };
	float crisp[2] = { (g[1][2] - g[1][0]) / (2 * c), (g[0][1] - g[2][1]) / (2 * c) };
	float bump = 0;
	for (int k = 0; k < 3; k++) {
		float w = (k == 1 ? 4.0f : 1.0f) / 6.0f;
		bump -= w * (g[k][0] - 2 * g[k][1] + g[k][2] + g[0][k] - 2 * g[1][k] + g[2][k]);
	}
	float sx = mix(soft[0], crisp[0], 0.55f) * TALL, sy = mix(soft[1], crisp[1], 0.55f) * TALL, l = 1 / sqrtf(sx * sx + sy * sy + 1);
	const float lx = -0.62f / 1.0354226f, ly = 0.55f / 1.0354226f, lz = 0.62f / 1.0354226f;	// where the light comes from
	float lit = (-sx * lx - sy * ly + lz) * l / lz, steep = 1 - l, crest = cl(bump / (c * 0.9f), -1, 1);
	if (lit < 0)
		lit = 0;
	int k = s->kind[y * S + x];
	if (k == K_LANE)
		k = K_SHIP;
	float bush = k >= 16 ? (float)(k - 16) * 0.2f : 0;
	if (k >= 16)
		k = K_LAND;
	float h = (float)s->even[y * S + x] * s->step - s->zero;
	if (k == K_LAKE || k == K_CRATER) {
		static const float lake[3] = { 0.030f, 0.105f, 0.095f }, milky[3] = { 0.73f, 0.83f, 0.78f };
		return rgb555(k == K_LAKE ? lake : milky, x, y);
	}
	if (h < HIGH) {
		float glow = 0.075f * lit * lit + 0.085f * crest * ss(0, 0.8f, fabsf(crest)) + 0.07f * ss(0.12f, 0.75f, steep) * lit;
		if (glow < 0) {			// a hollow: darker, instead of less than no glow
			lit += glow * 5;
			glow = 0;
		}
		int L = (int)(cl(lit / 1.7f, 0, 1) * 31 + 0.5f), G = (int)(cl(glow / 0.42f, 0, 1) * 63 + 0.5f);
		uint32_t kind = k == K_GRID || k == K_SWATH || k == K_OCEAN ? RL_COARSE : RL_SEA;	// (an estimate from a coarse grid, and ships' sonar known every 100 m or so: lines whole, but fewer and paler)
		if (k == K_GUESS || k == K_ISLET) {
			float every = c * 4 > 9 ? c * 4 : 9, q = (X + Y * 0.6f) / every, p = (X - Y) / (every * 0.667f);
			if (q - floorf(q) < 0.45f)
				kind = RL_GAP;
			if (p - floorf(p) >= 0.5f && G < 58)
				G += 5;
		}
		if (s->nreserve && inside(s->reserve, s->nreserve, X, Y)) {	// red bars, farther apart on the larger cells
			float gap = 130;
			while (gap < c * 26)
				gap *= 2;
			float q = (X + Y) / gap, bar = fabsf(q - floorf(q) - 0.5f) * gap * 0.7071f, p = (X - Y) / (gap * 0.45f);
			if (bar < c * 0.5f && p - floorf(p) >= 0.45f)
				kind |= RL_BARS;
		}
		return (uint32_t)L << 10 | (uint32_t)G << 4 | kind;
	}
	float o[3];
	if (k == K_ISLET) {				// its height is a guess
		float t = ss(6, 11, h), q = (X - Y) / 6, m = 0.35f + 0.65f * (lit > 1.7f ? 1.7f : lit), z = q - floorf(q) >= 0.5f ? 0.22f : 0;
		static const float rock[3] = { 0.50f, 0.45f, 0.37f }, leaf[3] = { 0.16f, 0.22f, 0.09f }, plain[3] = { 0.45f, 0.42f, 0.38f };
		for (int i = 0; i < 3; i++)
			o[i] = mix(mix(rock[i], leaf[i], t) * m, plain[i], z);
		return rgb555(o, x, y);
	}
	if (k == K_ROUGH) {				// land known only as a rough shape: bush, darker the higher it is, and bare rock where it is steep
		static const float l0[3] = { 0.150f, 0.215f, 0.085f }, l1[3] = { 0.100f, 0.160f, 0.070f }, rock[3] = { 0.50f, 0.45f, 0.37f };
		const float up = ss(40, 420, h), bare = ss(0.75f, 1.25f, sqrtf(soft[0] * soft[0] + soft[1] * soft[1])), m = (0.30f + 0.72f * (lit > 1.7f ? 1.7f : lit)) * 0.92f;
		for (int i = 0; i < 3; i++)
			o[i] = mix(mix(l0[i], l1[i], up), rock[i], bare) * m;
		return rgb555(o, x, y);
	}
	// the island: bush where the laser found treetops over the ground, bare rock where it is steep, sand and grass where not
	const uint8_t *b = s->kind + y * S + x;
	float t[3][3];
	for (int j = -1; j <= 1; j++)
		for (int i = -1; i <= 1; i++) {
			int v = b[j * S + i];
			t[j + 1][i + 1] = v > 16 && v != K_LANE ? (float)(v - 16) * 0.2f : 0;
		}
	float tall = (t[0][0] + t[0][2] + t[2][0] + t[2][2] + 4 * (t[0][1] + t[1][0] + t[1][2] + t[2][1]) + 16 * t[1][1]) / 36;
	float round_ = (t[0][0] + t[0][2] + t[2][0] + t[2][2] + t[0][1] + t[1][0] + t[1][2] + t[2][1]) / 8;
	float tx = ((t[0][2] - t[0][0]) + 4 * (t[1][2] - t[1][0]) + (t[2][2] - t[2][0])) / (12 * c);
	float ty = ((t[0][0] - t[2][0]) + 4 * (t[0][1] - t[2][1]) + (t[0][2] - t[2][2])) / (12 * c);
	float slope = sqrtf(soft[0] * soft[0] + soft[1] * soft[1]), leafy = ss(0.8f, 3.2f, tall), low = h - HIGH, tl = sqrtf(tx * tx + ty * ty) * 0.42f;
	float q = 0.42f * (tl > 1.6f ? 1.6f / tl : 1), nx = soft[0] * TALL + tx * q, ny = soft[1] * TALL + ty * q;
	float sun = (-nx * lx - ny * ly + lz) / sqrtf(nx * nx + ny * ny + 1) / lz, crown = cl((tall - round_) * 0.16f, -0.6f, 0.6f);
	sun = cl(sun, 0, 1.7f);
	float patchy = 0.5f + 0.5f * wave_(X * 0.011f + wave_(Y * 0.017f) * 1.7f) * wave_(Y * 0.013f + wave_(X * 0.009f) * 2.1f);
	float lf = cl(0.40f * patchy + 0.55f * crown + 0.25f, 0, 1), rk = cl(0.5f + crest * 0.6f + 0.25f * wave_(h * 0.9f + X * 0.02f), 0, 1);
	float bare = ss(0.55f, 1.05f, slope), beach = ss(4.5f, 2.5f, low) * ss(0.34f, 0.16f, slope), wave = ss(9, 3, low) * (1 - beach);
	(void)bush;
	if (wave > bare)
		bare = wave;
	static const float l0[3] = { 0.115f, 0.185f, 0.070f }, l1[3] = { 0.235f, 0.305f, 0.115f }, r0[3] = { 0.47f, 0.42f, 0.34f }, r1[3] = { 0.62f, 0.57f, 0.48f },
		sand[3] = { 0.66f, 0.59f, 0.46f }, g0[3] = { 0.27f, 0.32f, 0.13f }, g1[3] = { 0.36f, 0.37f, 0.17f };
	float lamp = 0.30f + 0.72f * sun, own[3] = { 0, 0, 0 };
	const float ax = X - 82300, ay = Y + 25600;	// from White Island's middle
	const bool white = fabsf(ax) < 1700 && fabsf(ay) < 1700, covered = k == K_ASH || k == K_FLOOR || k == K_PALE;
	if (white) {	// its crater opens to the south-east, away from the light: some comes back at it from there
		float back = (-nx * 0.70f + ny * 0.45f + 0.55f) / sqrtf(nx * nx + ny * ny + 1);
		lamp = 0.36f + 0.48f * sun + 0.36f * (back > 0 ? back : 0);
	}
	if (covered) {	// (as on the page: shaders.js)
		float grain = 0.5f + 0.25f * wave_(X * 0.071f + 2.3f * wave_(Y * 0.043f)) + 0.25f * wave_(Y * 0.087f + 1.9f * wave_(X * 0.037f));
		static const float a0[3] = { 0.41f, 0.35f, 0.32f }, a1[3] = { 0.73f, 0.64f, 0.575f }, rust[3] = { 1.00f, 0.87f, 0.79f }, s0[3] = { 0.39f, 0.35f, 0.34f }, s1[3] = { 0.53f, 0.40f, 0.34f },
			b0[3] = { 0.46f, 0.44f, 0.43f }, b1[3] = { 0.62f, 0.59f, 0.56f }, p0[3] = { 0.83f, 0.77f, 0.66f }, p1[3] = { 0.79f, 0.76f, 0.62f }, shore[3] = { 0.38f, 0.35f, 0.33f };
		float up = cl(0.56f + 0.62f * crest + 0.22f * (grain - 0.5f) + 0.12f * (patchy - 0.5f), 0, 1), band = 0.4f + 0.4f * wave_(h * 0.42f + 2.0f * wave_(X * 0.021f) + 1.6f * wave_(Y * 0.017f));
		float red = ss(560, 140, sqrtf((ax - 735) * (ax - 735) + (ay - 285) * (ay - 285))), cliff = ss(0.95f, 1.7f, slope) * 0.8f, bed = cl(0.3f + 0.55f * grain + 0.5f * crest, 0, 1);
		float wet = wave * 0.75f > beach * 0.45f ? wave * 0.75f : beach * 0.45f;
		for (int i = 0; i < 3; i++) {
			float v = k == K_PALE ? mix(p0[i], p1[i], grain) : k == K_FLOOR ? mix(b0[i], b1[i], bed) : mix(mix(a0[i], a1[i], up) * mix(1, rust[i], red), mix(s0[i], s1[i], band), cliff);
			own[i] = k == K_PALE ? v : mix(v, shore[i], wet);
		}
	}
	for (int i = 0; i < 3; i++) {
		float v = covered ? own[i] : mix(mix(mix(g0[i], g1[i], patchy), sand[i], beach), mix(r0[i], r1[i], rk), bare);
		o[i] = mix(v, mix(l0[i], l1[i], lf), leafy) * lamp * 0.92f;
	}
	return rgb555(o, x, y);
}

bool bk_square(const bk_src_t *s, int tc, int tr, rl_square_t *q)
{
	memset(q, 0, sizeof(*q));
	bool any = false;
	const int x0 = EDGE + tc * RL_SIDE, y0 = EDGE + tr * RL_SIDE;
	for (int b = 0; b < 64; b++) {
		q->lo[b] = 65535;
		q->hi[b] = 0;
	}
	for (int y = 0; y < RL_W; y++)
		for (int x = 0; x < RL_W; x++) {
			int p = (y0 + y) * S + x0 + x;
			uint32_t v = 0;
			if (s->raw[p] != NONE) {
				float m = (float)s->even[p] * s->step - s->zero;
				// (a height's number goes up to 833 m, and the ranges to 1750 m: over 600 m the rough land is drawn a fifth as steep, its
				// shape, lower than it is)
				if (s->kind[p] == K_ROUGH && m > 600)
					m = 600 + (m - 600) * 0.2f;
				const int h = rl_number(m);
				v = (uint32_t)h << 16 | dot(s, x0 + x, y0 + y);
				any |= x <= RL_SIDE && y <= RL_SIDE;
				for (int j = (y - 1) >> 4; j <= y >> 4; j++)
					for (int i = (x - 1) >> 4; i <= x >> 4; i++)
						if (i >= 0 && j >= 0 && i < 8 && j < 8 && x <= RL_SIDE && y <= RL_SIDE) {
							if (h < q->lo[j * 8 + i])
								q->lo[j * 8 + i] = (uint16_t)h;
							if (h > q->hi[j * 8 + i])
								q->hi[j * 8 + i] = (uint16_t)h;
						}
			}
			q->px[y * RL_W + x] = v;
		}
	if (!any)
		return false;
	// dots nobody has measured take the height of the nearest that somebody has, so the mesh has a corner there; they stay empty
	for (int pass = 0; pass < 2 * RL_W; pass++) {
		bool more = false;
		for (int k = 0; k < 2; k++)
			for (int n = 0; n < RL_W * RL_W; n++) {
				int p = k ? RL_W * RL_W - 1 - n : n, x = p % RL_W, y = p / RL_W;
				if (q->px[p])
					continue;
				int a = k ? (x < RL_W - 1 ? p + 1 : -1) : (x ? p - 1 : -1), b = k ? (y < RL_W - 1 ? p + RL_W : -1) : (y ? p - RL_W : -1);
				uint32_t va = a >= 0 ? q->px[a] >> 16 : 0, vb = b >= 0 ? q->px[b] >> 16 : 0;
				if (va || vb)
					q->px[p] = (va && vb ? (va + vb) / 2 : va + vb) << 16;
				else
					more = true;
			}
		if (!more)
			break;
	}
	int lo = 65535, hi = 0;				// (the dots that took theirs from another too)
	for (int n = 0; n < RL_W * RL_W; n++) {
		const int h = (int)(q->px[n] >> 16);
		lo = h < lo ? h : lo;
		hi = h > hi ? h : hi;
	}
	q->steps = hi < RL_DEEP ? 1 : lo >= RL_DEEP && hi < RL_DRY ? 2 : lo >= RL_DRY ? 3 : 4;
	return true;
}

// The survey's noise off, for the lines: a mean over about six cells each way, but no dot moved by more than the survey itself
// may be out (the page's even(), dot for dot)
static void blur(const float *in, float *out, int jump, int line)
{
	for (int q = 0; q < S; q++) {
		int o = q * line;
		float t = 0;
		for (int i = 0; i <= 2; i++)
			t += in[o + i * jump];
		for (int i = 0; i < S; i++) {
			out[o + i * jump] = t;
			if (i + 3 < S)
				t += in[o + (i + 3) * jump];
			if (i >= 2)
				t -= in[o + (i - 2) * jump];
		}
	}
}
void bk_even(const uint16_t *raw, uint16_t *even, int level, float step, float zero, float *work)
{
	static const float lim[6] = { 0, 0, 0.2f, 0.35f, 0.6f, 1 };
	const int n = S * S;
	float *a = work, *w = work + n, *b = work + 2 * n, *v = work + 3 * n;
	for (int i = 0; i < n; i++) {
		a[i] = raw[i] == NONE ? 0 : raw[i];
		w[i] = raw[i] != NONE;
	}
	for (int r = 0; r < 3; r++) {
		blur(a, b, 1, S);
		blur(b, a, S, 1);
		blur(w, v, 1, S);
		blur(v, w, S, 1);
	}
	for (int i = 0; i < n; i++) {
		even[i] = raw[i];
		if (raw[i] == NONE)
			continue;
		float d = raw[i], deep = zero - d * step, most = lim[level], m = a[i] / w[i] - d;
		if (most == 0)
			most = cl(0.1f + (deep > 30 ? deep - 30 : 0) * 0.0015f, 0, 0.2f);
		even[i] = (uint16_t)floorf(d + cl(m, -most / step, most / step) + 0.5f);
	}
}

void bk_half(const uint16_t *raw, const uint16_t *even, const uint8_t *kind, uint16_t *raw2, uint16_t *even2, uint8_t *kind2)
{
	for (int i = 0; i < S * S; i++) {
		raw2[i] = even2[i] = NONE;
		kind2[i] = 0;
	}
	for (int y = -EDGE / 2 + 1; y <= 256 + EDGE / 2 - 1; y++)
		for (int x = -EDGE / 2 + 1; x <= 256 + EDGE / 2 - 1; x++) {
			int p = (2 * y + EDGE) * S + 2 * x + EDGE, q = (y + EDGE) * S + x + EDGE;
			uint32_t a = 0, b = 0, w = 0;
			if (raw[p] == NONE)
				continue;
			for (int j = -1; j <= 1; j++)
				for (int i = -1; i <= 1; i++)
					if (raw[p + j * S + i] != NONE) {
						uint32_t k = (uint32_t)((2 - (i < 0 ? -i : i)) * (2 - (j < 0 ? -j : j)));
						a += raw[p + j * S + i] * k;
						b += even[p + j * S + i] * k;
						w += k;
					}
			raw2[q] = (uint16_t)((a + w / 2) / w);
			even2[q] = (uint16_t)((b + w / 2) / w);
			kind2[q] = kind[p];
		}
}
