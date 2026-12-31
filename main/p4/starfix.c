// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Star fix, the sums (starfix.h). What is done often is done in the numbers that the ESP32-P4 has hardware for; what the place hangs
// on is done with twice the digits, which it has to work out by itself: that is some tens of thousands of sums, and well under a second.
#include "starfix.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "miniz.h"
#else
#include <zlib.h>
#endif

// This file is built small on the board (../CMakeLists.txt): there isn't much room in the program's part of the flash, and most of it is done once.
// What goes over two million dots, or tries a thousand patterns, is built fast
#if defined(__GNUC__) && !defined(__clang__)
#define FAST	_Pragma("GCC push_options") _Pragma("GCC optimize (\"O2\")")
#define SMALL	_Pragma("GCC pop_options")
#else
#define FAST
#define SMALL
#endif

#define PI	3.14159265358979323846
#define RAD	(PI / 180)
#define SEC	(PI / 180 / 3600)
#define G0	9.80665				// what a chip calls 1 g, m/s2

#include "star_data.inc"		// STARS, star_rows, STAR_NAMED, star_names, lean_ni, lean_nz (tools/stars.py)

// ---- Vectors, and turns: three by three, row by row ------------------------------------------------------------------
static void mul(const double A[9], const double B[9], double out[9])
{
	double C[9];
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 3; c++)
			C[3 * r + c] = A[3 * r] * B[c] + A[3 * r + 1] * B[3 + c] + A[3 * r + 2] * B[6 + c];
	memcpy(out, C, sizeof(C));
}
static void apply(const double A[9], const double v[3], double out[3])
{
	const double a = v[0], b = v[1], c = v[2];
	for (int r = 0; r < 3; r++)
		out[r] = A[3 * r] * a + A[3 * r + 1] * b + A[3 * r + 2] * c;
}
static void flip(const double A[9], double out[9])	// the other way round
{
	const double B[9] = { A[0], A[3], A[6], A[1], A[4], A[7], A[2], A[5], A[8] };
	memcpy(out, B, sizeof(B));
}
static double dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static double unit(double v[3])
{
	const double n = sqrt(dot(v, v));
	for (int i = 0; n > 0 && i < 3; i++)
		v[i] /= n;
	return n;
}
static void turn(double x, double y, double z, double R[9])	// a small one as a vector: its direction the axis, its length the angle
{
	const double a = sqrt(x * x + y * y + z * z);
	if (a < 1e-12) {
		const double T[9] = { 1, -z, y, z, 1, -x, -y, x, 1 };
		memcpy(R, T, sizeof(T));
		return;
	}
	x /= a;
	y /= a;
	z /= a;
	const double c = cos(a), s = sin(a), t = 1 - c;
	const double T[9] = { t * x * x + c, t * x * y - s * z, t * x * z + s * y, t * x * y + s * z, t * y * y + c, t * y * z - s * x,
			      t * x * z - s * y, t * y * z + s * x, t * z * z + c };
	memcpy(R, T, sizeof(T));
}
static double wrap(double a)
{
	a = fmod(a, 2 * PI);
	return a < 0 ? a + 2 * PI : a;
}

// A x = b, n by n, where they are. False: there is no answer
static bool solve(double *A, double *b, int n)
{
	for (int i = 0; i < n; i++) {
		int p = i;
		for (int r = i + 1; r < n; r++)
			if (fabs(A[r * n + i]) > fabs(A[p * n + i]))
				p = r;
		if (!(fabs(A[p * n + i]) > 1e-300))
			return false;
		for (int c = i; p != i && c < n; c++) {
			const double t = A[i * n + c];
			A[i * n + c] = A[p * n + c];
			A[p * n + c] = t;
		}
		const double t = b[i];
		b[i] = b[p];
		b[p] = t;
		for (int r = i + 1; r < n; r++) {
			const double f = A[r * n + i] / A[i * n + i];
			if (f == 0)
				continue;
			for (int c = i; c < n; c++)
				A[r * n + c] -= f * A[i * n + c];
			b[r] -= f * b[i];
		}
	}
	for (int i = n - 1; i >= 0; i--) {
		for (int c = i + 1; c < n; c++)
			b[i] -= A[i * n + c] * b[c];
		b[i] /= A[i * n + i];
		if (!isfinite(b[i]))
			return false;
	}
	return true;
}

FAST
static float dotf(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static void crossf(const float a[3], const float b[3], float c[3])
{
	c[0] = a[1] * b[2] - a[2] * b[1];
	c[1] = a[2] * b[0] - a[0] * b[2];
	c[2] = a[0] * b[1] - a[1] * b[0];
}
static float acos_(float c) { return acosf(c > 1 ? 1 : c < -1 ? -1 : c); }

static int by_size(const void *a, const void *b)
{
	const float p = *(const float *)a, q = *(const float *)b;
	return (p > q) - (p < q);
}
SMALL

// ---- The sky ---------------------------------------------------------------------------------------------------------
// The Earth doesn't turn quite as evenly as clocks go. It is ahead of UTC by so many seconds, every 30 days from 1 December 2026, as
// the IERS foretold it on the 28th (finals2000A, public). A tenth of a second is 37 m here. Before those days and after them: the nearest
double star_spin(double ms)
{
	static const float ahead[] = { -0.091f, -0.124f, -0.152f, -0.184f, -0.224f, -0.264f, -0.29f, -0.305f, -0.304f, -0.291f, -0.288f, -0.297f,
				       -0.31f };
	const int n = (int)(sizeof(ahead) / sizeof(ahead[0]));
	double k = (ms - 1796083200000.0) / 2592e6;
	k = k < 0 ? 0 : k > n - 1 ? n - 1 : k;
	int i = (int)k;
	i = i > n - 2 ? n - 2 : i;
	return ahead[i] + (ahead[i + 1] - ahead[i]) * (k - i);
}

double star_air(double z)			// at the sea, 1010 hPa, 10 degrees
{
	const double h = 90 - z / RAD;
	return h < 3 ? 0 : 1.02 / tan((h + 10.3 / (h + 5.11)) * RAD) / 60 * RAD;
}

void star_sky(double ms, star_sky_t *s)
{
	const double d = ms / 86400000.0 + 2440587.5 - 2451545.0, T = (d + 69.184 / 86400) / 36525;	// (terrestrial time: 37 leap seconds)
	// how the Earth's axis has moved since 2000 (IAU 2006), and how it nods (the largest of it: to half a second of arc)
	const double ze = (2.650545 + T * (2306.083227 + T * (0.2988499 + T * 0.01801828))) * SEC;
	const double zz = (-2.650545 + T * (2306.077181 + T * (1.0927348 + T * 0.01826837))) * SEC;
	const double th = T * (2004.191903 - T * (0.4294934 + T * 0.04182264)) * SEC;
	const double cz = cos(ze), sz = sin(ze), cZ = cos(zz), sZ = sin(zz), ct = cos(th), st = sin(th);
	const double P[9] = { cz * ct * cZ - sz * sZ, -sz * ct * cZ - cz * sZ, -st * cZ, cz * ct * sZ + sz * cZ, -sz * ct * sZ + cz * cZ, -st * sZ,
			      cz * st, -sz * st, ct };
	const double Om = (125.04452 - 1934.136261 * T) * RAD, L = (280.4665 + 36000.7698 * T) * RAD, Lm = (218.3165 + 481267.8813 * T) * RAD;
	const double dpsi = (-17.20 * sin(Om) - 1.32 * sin(2 * L) - 0.23 * sin(2 * Lm) + 0.21 * sin(2 * Om)) * SEC;
	const double deps = (9.20 * cos(Om) + 0.57 * cos(2 * L) + 0.10 * cos(2 * Lm) - 0.09 * cos(2 * Om)) * SEC;
	const double eps = (84381.406 - 46.836769 * T) * SEC + deps, ce = cos(eps), se = sin(eps);
	const double N[9] = { 1, -dpsi * ce, -dpsi * se, dpsi * ce, 1, -deps, dpsi * se, deps, 1 };
	mul(N, P, s->M);
	// the Earth's speed round the Sun, as a share of light's
	const double m = (357.52911 + 35999.05029 * T) * RAD;
	const double sun = (280.46646 + 36000.76983 * T + (1.914602 - 0.004817 * T) * sin(m) + 0.019993 * sin(2 * m) + 0.000289 * sin(3 * m)) * RAD;
	const double e = 0.016708634 - 0.000042037 * T, w = (102.93735 + 1.71946 * T) * RAD, k = 20.49552 * SEC;
	const double vy = k * (-cos(sun) + e * cos(w));
	s->V[0] = k * (sin(sun) - e * sin(w));
	s->V[1] = vy * ce;
	s->V[2] = vy * se;
	// how far the Earth has turned: Greenwich apparent sidereal time
	const double era = 2 * PI * (0.7790572732640 + 1.00273781191135448 * (d + star_spin(ms) / 86400));
	const double gmst = era + (0.014506 + T * (4612.156534 + T * 1.3915817)) * SEC;
	s->gast = wrap(gmst + dpsi * cos(eps) + (0.00264 * sin(Om) + 0.000063 * sin(2 * Om)) * SEC);
	s->ms = ms;
	s->T = T;
	s->eps = eps;
}

// ---- The stars it knows ----------------------------------------------------------------------------------------------
FAST
#define CELLS	24				// small boxes that the sky is sorted into, along each way
#define BRIGHT	4.3f				// those that patterns are looked for among
#define BRIGHTEST 3.5f				// ... and at first
#define LINE_UP	0.012f				// the widest a star is looked for: some 0.7 of a degree
#define WIDEST	((float)(78 * RAD))		// the furthest apart two of a pattern can be
#define PARTS	64				// that in so many parts: where each begins in a star's list is written down
#define FINE	(65535 / WIDEST)		// how far apart two are, as a whole number
typedef struct { uint16_t apart, who; } near_t;
struct star_finder {
	int bright, brightest;
	float dirs[STARS][3], mag[STARS];
	uint16_t cell[CELLS * CELLS * CELLS + 1], in[STARS];
	uint32_t *at;				// for each bright one, where the parts of its list begin in ...
	near_t *near;				// ... the other bright ones by how far they are from it, the nearest first
};

int star_count(void) { return STARS; }
float star_mag(int k) { return (float)star_rows[k][6] * 0.04f - 2.0f; }
const char *star_name(int k)
{
	const char *s = star_names;
	if (k < 0 || k >= STAR_NAMED)
		return "";
	while (k--)
		s += strlen(s) + 1;
	return s;
}
const float *star_dirs(const star_finder_t *f) { return &f->dirs[0][0]; }

static int cell_at(float x)
{
	const int c = (int)((x + 1.0f) * (CELLS / 2));
	return c < 0 ? 0 : c >= CELLS ? CELLS - 1 : c;
}
static int cell_of(const float v[3]) { return (cell_at(v[0]) * CELLS + cell_at(v[1])) * CELLS + cell_at(v[2]); }

static int by_apart(const void *a, const void *b) { return (int)((const near_t *)a)->apart - (int)((const near_t *)b)->apart; }

star_finder_t *star_finder(const star_sky_t *s)
{
	star_finder_t *f = calloc(1, sizeof(*f));
	if (!f)
		return NULL;
	for (int i = 0; i < STARS; i++) {
		const uint8_t *r = star_rows[i];
		const double ra = (double)(r[0] | r[1] << 8 | r[2] << 16) / 16777216.0 * 2 * PI, de = ((double)(r[3] | r[4] << 8 | r[5] << 16) / 16777215.0 - 0.5) * PI;
		double v[3] = { cos(de) * cos(ra), cos(de) * sin(ra), sin(de) };
		apply(s->M, v, v);
		for (int k = 0; k < 3; k++)
			v[k] += s->V[k];
		unit(v);
		for (int k = 0; k < 3; k++)
			f->dirs[i][k] = (float)v[k];
		f->mag[i] = star_mag(i);
		if (f->mag[i] < BRIGHT)
			f->bright = i + 1;		// (the brightest come first)
		if (f->mag[i] < BRIGHTEST)
			f->brightest = i + 1;
		f->cell[cell_of(f->dirs[i]) + 1]++;
	}
	for (int i = 0; i < CELLS * CELLS * CELLS; i++)
		f->cell[i + 1] = (uint16_t)(f->cell[i + 1] + f->cell[i]);
	for (int i = STARS - 1; i >= 0; i--) {		// from the back: each goes to the last free place of its cell, and the places before it are left
		const int c = cell_of(f->dirs[i]);
		int k = f->cell[c + 1] - 1;
		while (f->in[k])
			k--;
		f->in[k] = (uint16_t)(i + 1);
	}
	const int m = f->bright;
	const float widest = cosf(WIDEST);
	uint32_t all = 0;
	for (int a = 0; a < m; a++)
		for (int b = 0; b < m; b++)
			all += b != a && dotf(f->dirs[a], f->dirs[b]) > widest;
	f->at = malloc((size_t)(m * PARTS + 1) * sizeof(uint32_t));
	f->near = malloc(all * sizeof(near_t));
	if (!f->at || !f->near) {
		star_finder_free(f);
		return NULL;
	}
	uint32_t n = 0;
	for (int a = 0; a < m; a++) {
		const uint32_t from = n;
		for (int b = 0; b < m; b++) {
			const float c = dotf(f->dirs[a], f->dirs[b]);
			if (b != a && c > widest && n < all)
				f->near[n++] = (near_t){ (uint16_t)(acosf(c > 1 ? 1 : c) * FINE), (uint16_t)b };
		}
		qsort(f->near + from, n - from, sizeof(near_t), by_apart);
		uint32_t k = from;
		for (uint32_t part = 0; part < PARTS; part++) {
			while (k < n && f->near[k].apart < part * (65536 / PARTS))
				k++;
			f->at[(uint32_t)a * PARTS + part] = k;
		}
	}
	f->at[m * PARTS] = n;
	return f;
}

void star_finder_free(star_finder_t *f)
{
	if (f) {
		free(f->at);
		free(f->near);
	}
	free(f);
}

// The star nearest to a direction, within so much of it (as the crow flies on a ball of 1) and no fainter than that. Below 0: none
static int nearest(const star_finder_t *f, const float v[3], float within, float faint, float *far)
{
	int lo[3], hi[3], best = -1;
	float d2 = within * within;
	for (int k = 0; k < 3; k++) {
		lo[k] = cell_at(v[k] - LINE_UP);
		hi[k] = cell_at(v[k] + LINE_UP);
	}
	for (int x = lo[0]; x <= hi[0]; x++)
		for (int y = lo[1]; y <= hi[1]; y++)
			for (int z = lo[2]; z <= hi[2]; z++) {
				const int c = (x * CELLS + y) * CELLS + z;
				for (int i = f->cell[c]; i < f->cell[c + 1]; i++) {
					const int k = f->in[i] - 1;
					const float a = f->dirs[k][0] - v[0], b = f->dirs[k][1] - v[1], e = f->dirs[k][2] - v[2], d = a * a + b * b + e * e;
					if (d < d2 && f->mag[k] <= faint) {
						d2 = d;
						best = k;
					}
				}
			}
	if (far)
		*far = sqrtf(d2);
	return best;
}

// ---- The dots in a picture -------------------------------------------------------------------------------------------
#define BLOCK	32				// the sky's level is taken for squares of so many dots
#define ROWS	32				// so many rows of what is worked out are kept at a time
#define EDGE	10
#define FOUND	400

static uint16_t middle(uint16_t *v, int n)	// the one in the middle by size. They are moved about
{
	int lo = 0, hi = n - 1;
	const int k = n / 2;
	while (lo < hi) {
		const uint16_t p = v[(lo + hi) / 2];
		int i = lo, j = hi;
		while (i <= j) {
			while (v[i] < p)
				i++;
			while (v[j] > p)
				j--;
			if (i <= j) {
				const uint16_t t = v[i];
				v[i++] = v[j];
				v[j--] = t;
			}
		}
		if (k <= j)
			hi = j;
		else if (k >= i)
			lo = i;
		else
			break;
	}
	return v[k];
}

typedef struct {
	int w, h, bw, bh;
	int16_t *flat;				// the picture with the sky's level taken off, one color to a dot
	float *grey, *tmp, *soft;		// ROWS rows of each, the row y at y % ROWS: all colors in one, that blurred across, and down too
	float *grain;				// how rough it is, for each block
	uint16_t *left;				// for a column: the block to the left of it, and how far on from the middle of that
	float *on;
} look_t;
static float *row(float *of, const look_t *l, int y) { return of + (size_t)(y % ROWS) * (size_t)l->w; }

// Between the middles of the blocks: v has bw by bh numbers, step of them to a block
static float at_block(const look_t *l, const float *v, int step, int x, float fy)
{
	int j = (int)fy, i = l->left[x], i1 = i + 1 < l->bw ? i + 1 : i;
	const int j1 = j + 1 < l->bh ? j + 1 : j;
	const float a = l->on[x], b = fy - (float)j;
	const float *p = v + j * l->bw * step, *q = v + j1 * l->bw * step;
	return (p[i * step] * (1 - a) + p[i1 * step] * a) * (1 - b) + (q[i * step] * (1 - a) + q[i1 * step] * a) * b;
}
static float down(const look_t *l, int y)
{
	const float f = ((float)y + 0.5f) / BLOCK - 0.5f, most = (float)(l->bh - 1);
	return f < 0 ? 0 : f > most ? most : f;
}

// The next row, y, of the picture in one color, and of the two after it; the last of those is right for y - 2 then
static void next_row(look_t *l, int y)
{
	static const float K[3] = { 0.4026f, 0.2442f, 0.0545f };	// about a star's size
	const int w = l->w;
	float *g = row(l->grey, l, y), *t = row(l->tmp, l, y);
	memset(g, 0, (size_t)w * sizeof(float));
	memset(t, 0, (size_t)w * sizeof(float));
	if (y > 0 && y < l->h - 1) {
		// one part of red, two of green and one of blue wherever it is: that is what is in the nine dots round each with these weights
		const int16_t *b = l->flat + (size_t)y * (size_t)w, *a = b - w, *c = b + w;
		int p = a[0] + 2 * b[0] + c[0], q = a[1] + 2 * b[1] + c[1];
		for (int x = 1; x < w - 1; x++) {
			const int r = a[x + 1] + 2 * b[x + 1] + c[x + 1];
			g[x] = (float)(p + 2 * q + r) * 0.0625f;
			p = q;
			q = r;
		}
		for (int x = 2; x < w - 2; x++)
			t[x] = K[0] * g[x] + K[1] * (g[x - 1] + g[x + 1]) + K[2] * (g[x - 2] + g[x + 2]);
	}
	if (y < 4)
		return;
	const float *r0 = row(l->tmp, l, y - 4), *r1 = row(l->tmp, l, y - 3), *r2 = row(l->tmp, l, y - 2), *r3 = row(l->tmp, l, y - 1);
	float *s = row(l->soft, l, y - 2);
	for (int x = 0; x < w; x++)
		s[x] = K[0] * r2[x] + K[1] * (r1[x] + r3[x]) + K[2] * (r0[x] + t[x]);
}

static void roughness(look_t *l)		// by what is darker than the sky's level: stars leave that alone
{
	float *sum = calloc((size_t)(l->bw * l->bh), sizeof(float));
	uint32_t *n = calloc((size_t)(l->bw * l->bh), sizeof(uint32_t));
	for (int y = 0; sum && n && y < l->h; y++) {
		next_row(l, y);
		if (y < EDGE)
			continue;
		const float *s = row(l->soft, l, y - 2);
		for (int x = 4; x < l->w - 4; x++)
			if (s[x] < 0) {
				const int k = (y - 2) / BLOCK * l->bw + x / BLOCK;
				sum[k] += s[x] * s[x];
				n[k]++;
			}
	}
	for (int k = 0; k < l->bw * l->bh; k++)
		l->grain[k] = sum && n && n[k] > 8 ? sqrtf(sum[k] / (float)n[k]) : 0;
	free(sum);
	free(n);
}

static int brighter(const void *a, const void *b)
{
	const float p = ((const star_dot_t *)a)->light, q = ((const star_dot_t *)b)->light;
	return (p < q) - (p > q);
}

static bool is_star(const look_t *l, int x, int y, float grain, float typical, star_dot_t *d)
{
	static const int8_t ring[24][2] = { { 8, 0 }, { 8, 2 }, { 7, 4 }, { 6, 6 }, { 4, 7 }, { 2, 8 }, { 0, 8 }, { -2, 8 }, { -4, 7 }, { -6, 6 }, { -7, 4 },
					    { -8, 2 }, { -8, 0 }, { -8, -2 }, { -7, -4 }, { -6, -6 }, { -4, -7 }, { -2, -8 }, { 0, -8 }, { 2, -8 }, { 4, -7 },
					    { 6, -6 }, { 7, -4 }, { 8, -2 } };
	const float s = row(l->soft, l, y)[x], rough_is = fmaxf(4 * typical, 0.18f * s);
	// plain sky all round it: a gap in a tree or the edge of a roof has none
	int rough = 0, bar = 0;
	for (int k = 0; k < 24; k++) {
		const float v = row(l->soft, l, y + ring[k][1])[x + ring[k][0]];
		rough += fabsf(v) > rough_is;
		bar += v > 0.4f * s;
	}
	if (rough > 7 || bar > 1)
		return false;
	// its middle, by weighing the light round it a few times
	float cx = (float)x, cy = (float)y, sum = 0, wide = 0;
	for (int k = 0; k < 6; k++) {
		float w = 0, wx = 0, wy = 0;
		const int ix = (int)lroundf(cx), iy = (int)lroundf(cy);
		wide = 0;
		for (int dy = -5; dy <= 5; dy++) {
			const float *g = row(l->grey, l, iy + dy), ey = (float)(iy + dy) - cy;
			for (int dx = -5; dx <= 5; dx++) {
				const float ex = (float)(ix + dx) - cx, r = ex * ex + ey * ey, f = g[ix + dx] * expf(r * -0.125f);
				w += f;
				wx += f * ex;
				wy += f * ey;
				wide += f * r;
			}
		}
		if (w <= 0)
			return false;
		sum = w;
		cx += 1.6f * wx / w;
		cy += 1.6f * wy / w;
		if (fabsf(cx - (float)x) > 3 || fabsf(cy - (float)y) > 3)
			return false;
	}
	(void)grain;
	if (wide / sum > 6.6f)				// a lamp, the Moon, cloud
		return false;
	*d = (star_dot_t){ cx, cy, sum };
	return true;
}

int star_find(uint16_t *sum, int w, int h, int full, star_dot_t *out, int max, star_seen_t *seen)
{
	look_t l = { .w = w, .h = h, .bw = (w + BLOCK - 1) / BLOCK, .bh = (h + BLOCK - 1) / BLOCK, .flat = (int16_t *)(void *)sum };
	const size_t blocks = (size_t)(l.bw * l.bh);
	float *level = malloc(blocks * 4 * sizeof(float));		// for each of the four dots that make up a color picture's square
	star_dot_t *d = malloc(FOUND * sizeof(star_dot_t));
	l.grey = malloc((size_t)w * ROWS * 3 * sizeof(float));
	l.grain = malloc(blocks * sizeof(float));
	l.left = malloc((size_t)w * sizeof(uint16_t));
	l.on = malloc((size_t)w * sizeof(float));
	int n = -1;
	memset(seen, 0, sizeof(*seen));
	if (!level || !d || !l.grey || !l.grain || !l.left || !l.on)
		goto done;
	n = 0;
	l.tmp = l.grey + (size_t)w * ROWS;
	l.soft = l.tmp + (size_t)w * ROWS;
	for (int x = 0; x < w; x++) {
		float f = ((float)x + 0.5f) / BLOCK - 0.5f;
		f = f < 0 ? 0 : f > (float)(l.bw - 1) ? (float)(l.bw - 1) : f;
		l.left[x] = (uint16_t)f;
		l.on[x] = f - (float)l.left[x];
	}
	// The sky's level, the middle one of each square's dots, so that stars don't count, and that taken off
	for (int by = 0; by < l.bh; by++)
		for (int bx = 0; bx < l.bw; bx++)
			for (int c = 0; c < 4; c++) {
				uint16_t v[BLOCK * BLOCK / 4];
				int k = 0;
				for (int y = by * BLOCK + (c >> 1); y < h && y < (by + 1) * BLOCK; y += 2)
					for (int x = bx * BLOCK + (c & 1); x < w && x < (bx + 1) * BLOCK; x += 2)
						v[k++] = sum[(size_t)y * (size_t)w + (size_t)x];
				level[(by * l.bw + bx) * 4 + c] = k ? (float)middle(v, k) : 0;
			}
	float *sorted = l.grey;			// (not in use yet)
	size_t many = 0;
	for (size_t k = 0; k < blocks * 4 && k < (size_t)w * ROWS; k++)
		sorted[many++] = level[k];
	qsort(sorted, many, sizeof(float), by_size);
	seen->sky = (int)(sorted[many / 2] * 1000.0f / (float)full);
	for (int y = 0; y < h; y++) {
		const float fy = down(&l, y);
		uint16_t *p = sum + (size_t)y * (size_t)w;
		for (int x = 0; x < w; x++) {
			const float v = (float)p[x] - at_block(&l, level + ((y & 1) * 2 + (x & 1)), 4, x, fy);
			((int16_t *)(void *)p)[x] = (int16_t)(v < -32000 ? -32000 : v > 32000 ? 32000 : lroundf(v));
		}
	}
	// How rough single dots are; and those that stand alone: a star's light is on its neighbours as well, a fault of the chip's is not
	float dark = 0;
	int darks = 0;
	for (size_t i = 0; i < (size_t)w * (size_t)h; i += 7)
		if (l.flat[i] < 0) {
			dark += (float)l.flat[i] * (float)l.flat[i];
			darks++;
		}
	const float one = darks ? sqrtf(dark / (float)darks) + 0.5f : 1, high = 12 * one;
	for (int y = 2; y < h - 2; y++) {
		int16_t *p = l.flat + (size_t)y * (size_t)w;
		for (int x = 2; x < w - 2; x++) {
			if ((float)p[x] < high)
				continue;
			int most = -32768;
			for (int j = -1; j <= 1; j++)
				for (int i = -1; i <= 1; i++)
					if ((i || j) && p[j * w + x + i] > most)
						most = p[j * w + x + i];
			if ((float)most > 0.1f * (float)p[x] + 2.5f * one)
				continue;
			p[x] = (int16_t)((p[x - 2] + p[x + 2] + p[x - 2 * w] + p[x + 2 * w]) / 4);
			seen->hot++;
		}
	}
	roughness(&l);
	many = 0;
	for (size_t k = 0; k < blocks; k++)
		sorted[many++] = l.grain[k];
	qsort(sorted, many, sizeof(float), by_size);
	const float typical = fmaxf(sorted[many / 4], 0.02f);
	seen->grain = typical;
	// The dots: brighter than all round them, and well out of the grain
	for (int y = 0; y < h; y++) {
		next_row(&l, y);
		const int at = y - 2 - 8;	// (the light down to eight rows below it is needed)
		if (at < EDGE || at >= h - EDGE)
			continue;
		const float *s = row(l.soft, &l, at), *a = row(l.soft, &l, at - 1), *b = row(l.soft, &l, at + 1), fy = down(&l, at);
		for (int x = EDGE; x < w - EDGE; x++) {
			const float v = s[x];
			if (v < 5 * typical || v < s[x - 1] || v <= s[x + 1] || v < a[x] || v <= b[x] || v < a[x - 1] || v < a[x + 1] || v <= b[x - 1] || v <= b[x + 1])
				continue;
			const float g = at_block(&l, l.grain, 1, x, fy);
			star_dot_t e;
			if (v < 5 * g || !is_star(&l, x, at, g, typical, &e))
				continue;
			if (n < FOUND) {
				d[n++] = e;
				continue;
			}
			int k = 0;		// too many: the faintest goes
			for (int i = 1; i < FOUND; i++)
				if (d[i].light < d[k].light)
					k = i;
			if (d[k].light < e.light)
				d[k] = e;
		}
	}
	qsort(d, (size_t)n, sizeof(d[0]), brighter);
	int kept = 0;
	for (int i = 0; i < n && kept < max; i++) {	// two peaks on one bright star count once
		bool twice = false;
		for (int k = 0; k < kept && !twice; k++)
			twice = fabsf(out[k].x - d[i].x) < 7 && fabsf(out[k].y - d[i].y) < 7;
		if (!twice)
			out[kept++] = d[i];
	}
	n = seen->n = kept;
done:
	free(level);
	free(d);
	free(l.grey);
	free(l.grain);
	free(l.left);
	free(l.on);
	return n;
}

SMALL

// ---- The lens --------------------------------------------------------------------------------------------------------
static void project(const double c[3], const star_lens_t *l, double q[2])	// a direction to a place in the picture, from its middle
{
	const double X = c[0] / c[2], Y = c[1] / c[2], r = X * X + Y * Y, k = l->f * (1 + l->k1 * r + l->k2 * r * r);
	q[0] = k * X + l->cx;
	q[1] = k * Y + l->cy;
}
// The bend is only a sum of powers: far enough from the middle that turns back on itself, and what is far outside the picture would be drawn in it.
// No lens does that
static bool beyond(const double c[3], const star_lens_t *l)
{
	const double r = (c[0] * c[0] + c[1] * c[1]) / (c[2] * c[2]), low = l->k2 > 0 ? fmin(r, fmax(0, -0.3 * l->k1 / l->k2)) : r;
	return 1 + 3 * l->k1 * r + 5 * l->k2 * r * r <= 0 || 1 + 3 * l->k1 * low + 5 * l->k2 * low * low <= 0;
}
FAST
static void unproject(float x, float y, const star_lens_t *l, float v[3])	// ... and back
{
	const float f = (float)l->f, X = (x - (float)l->cx) / f, Y = (y - (float)l->cy) / f, R = X * X + Y * Y;
	float k = 1;
	for (int i = 0; i < 6 && (l->k1 != 0 || l->k2 != 0); i++) {
		const float r = R * k * k, q = 1 + (float)l->k1 * r + (float)l->k2 * r * r;
		k = q > 0.4f ? 1 / q : 2.5f;
	}
	const float n = 1 / sqrtf(R * k * k + 1);
	v[0] = X * k * n;
	v[1] = Y * k * n;
	v[2] = n;
}

// ---- Which stars they are ----------------------------------------------------------------------------------------------

static void frame_of(const float *a, const float *b, const float *c, float F[9])	// three axes that three directions make
{
	float x[3], e[3], *y = F + 3, *z = F + 6;
	for (int i = 0; i < 3; i++) {
		x[i] = a[i] + b[i] + c[i];
		e[i] = b[i] - a[i];
	}
	float n = 1 / sqrtf(dotf(x, x));
	for (int i = 0; i < 3; i++)
		F[i] = x[i] * n;
	crossf(F, e, z);
	n = 1 / sqrtf(dotf(z, z));
	for (int i = 0; i < 3; i++)
		z[i] *= n;
	crossf(z, F, y);
}

SMALL

// Least squares on one picture: three for the direction, one for how long the lens is, up to two for how it bends
static bool fit_one(const star_pair_t *p, int n, double R[9], star_lens_t *lens, int bend, float *rms)
{
	const int np = 4 + bend;
	star_lens_t use = *lens;		// (with too few to tell how it bends that stays as it was taken for)
	if (bend < 2)
		use.k2 = 0;
	float *size = malloc((size_t)n * sizeof(float));
	double (*res)[2] = malloc((size_t)n * sizeof(*res));
	bool ok = size && res;
	for (int round = 0; ok && round < 8; round++) {
		double A[36] = { 0 }, b[6] = { 0 }, sw = 0, sr = 0, tw[3][9];
		for (int i = 0; i < n; i++) {
			const double s[3] = { p[i].s[0], p[i].s[1], p[i].s[2] };
			double c[3], q[2];
			apply(R, s, c);
			project(c, &use, q);
			res[i][0] = p[i].x - q[0];
			res[i][1] = p[i].y - q[1];
			size[i] = (float)sqrt(res[i][0] * res[i][0] + res[i][1] * res[i][1]);
		}
		qsort(size, (size_t)n, sizeof(float), by_size);
		const double mid = size[n / 2] > 0.15f ? size[n / 2] : 0.15;
		for (int k = 0; k < 3; k++)
			turn(k == 0 ? 1e-5 : 0, k == 1 ? 1e-5 : 0, k == 2 ? 1e-5 : 0, tw[k]);
		for (int i = 0; i < n; i++) {
			const double s[3] = { p[i].s[0], p[i].s[1], p[i].s[2] }, e = sqrt(res[i][0] * res[i][0] + res[i][1] * res[i][1]) / (3 * mid);
			const double w = e >= 1 ? 0.02 : (1 - e * e) * (1 - e * e) + 0.02;
			double c[3], t[3], q0[2], q[2], J[6][2];
			apply(R, s, c);
			project(c, &use, q0);
			for (int k = 0; k < np; k++) {
				double by = 1e-5;
				if (k < 3) {
					apply(tw[k], c, t);
					project(t, &use, q);
				} else {
					star_lens_t m = use;
					by = k == 3 ? 0.1 : 1e-4;
					*(k == 3 ? &m.f : k == 4 ? &m.k1 : &m.k2) += by;
					project(c, &m, q);
				}
				J[k][0] = (q[0] - q0[0]) / by;
				J[k][1] = (q[1] - q0[1]) / by;
			}
			for (int u = 0; u < np; u++) {
				b[u] += w * (J[u][0] * res[i][0] + J[u][1] * res[i][1]);
				for (int v = 0; v < np; v++)
					A[u * np + v] += w * (J[u][0] * J[v][0] + J[u][1] * J[v][1]);
			}
			sw += w;
			sr += w * (res[i][0] * res[i][0] + res[i][1] * res[i][1]);
		}
		*rms = (float)sqrt(sr / sw / 2);
		double T[9];
		ok = solve(A, b, np);
		if (!ok)
			break;
		turn(b[0], b[1], b[2], T);
		mul(T, R, R);
		use.f += b[3];
		use.k1 += bend > 0 ? b[4] : 0;
		use.k2 += bend > 1 ? b[5] : 0;
		if (fabs(use.k1) > 0.6 || use.f < 50)
			ok = false;
		if (sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]) < 1e-8)
			break;
	}
	free(size);
	free(res);
	*lens = use;
	return ok;
}

// From a rough direction to an exact one: every dot to the star that is nearest to it, that fitted, and again with less room, a few times
static bool refine(const star_dot_t *d, int n, int w, int h, const star_finder_t *f, const float R0[9], const star_lens_t *lens, bool mirrored, star_named_t *out)
{
	static const float room[7] = { 0.0085f, 0.006f, 0.004f, 0.0028f, 0.002f, 0.0015f, 0.0015f };
	float apart[STAR_DOTS];
	star_pair_t *p = out->p;
	double *R = out->R;
	star_lens_t *l = &out->lens;
	const float half = hypotf((float)w, (float)h) / 2;
	int m = 0;
	for (int i = 0; i < 9; i++)
		R[i] = R0[i];
	*l = *lens;
	out->mirrored = mirrored;
	for (int pass = 0; pass < 7; pass++) {
		float back[9], far = 0;
		for (int i = 0; i < 9; i++)
			back[i] = (float)R[i / 3 + i % 3 * 3];
		m = 0;
		for (int i = 0; i < n; i++) {
			const float x = mirrored ? (float)w / 2 - d[i].x : d[i].x - (float)w / 2, y = d[i].y - (float)h / 2;
			float c[3], v[3], a;
			unproject(x, y, l, c);
			for (int k = 0; k < 3; k++)
				v[k] = dotf(back + 3 * k, c);
			const int s = nearest(f, v, room[pass], room[pass] > 0.003f ? 5.2f : 9, &a);
			if (s < 0)
				continue;
			int k = 0;
			while (k < m && p[k].k != s)
				k++;
			if (k < m && apart[k] <= a)
				continue;
			apart[k] = a;
			p[k] = (star_pair_t){ .x = x, .y = y, .s = { f->dirs[s][0], f->dirs[s][1], f->dirs[s][2] }, .k = (uint16_t)s, .i = (uint8_t)i };
			m += k == m;
		}
		if (m < 6)
			return false;
		for (int k = 0; k < m; k++)
			far = fmaxf(far, hypotf(p[k].x, p[k].y) / half);
		if (!fit_one(p, m, R, l, m >= 12 && far > 0.55f ? (m >= 28 && far > 0.75f ? 2 : 1) : 0, &out->rms))
			return false;
	}
	// How many would agree by luck alone, against how many do
	const double within = fmax(2.5, 3.5 * out->rms);
	int good = 0, view = 0, top = 0;
	for (int k = 0; k < m; k++) {
		const double s[3] = { p[k].s[0], p[k].s[1], p[k].s[2] };
		double c[3], q[2];
		apply(R, s, c);
		project(c, l, q);
		if (hypot(q[0] - p[k].x, q[1] - p[k].y) >= within)
			continue;
		top += p[k].i < 60;
		p[good++] = p[k];
	}
	for (int k = 0; k < STARS; k++) {
		const double s[3] = { f->dirs[k][0], f->dirs[k][1], f->dirs[k][2] };
		double c[3], q[2];
		if (f->dirs[k][0] * (float)R[6] + f->dirs[k][1] * (float)R[7] + f->dirs[k][2] * (float)R[8] < 0.5f)
			continue;
		apply(R, s, c);
		project(c, l, q);
		view += fabs(q[0]) < w / 2.0 && fabs(q[1]) < h / 2.0 && !beyond(c, l);
	}
	const float luck = (float)((n < 60 ? n : 60) * view * PI * within * within / ((double)w * h));
	float odds = -luck;			// the logarithm of how likely that many are by luck
	for (int k = 1; k <= top; k++)
		odds += logf(luck / (float)k);
	out->n = good;
	return top >= 7 && odds <= -18 && out->rms <= 0.0016 * l->f;
}

FAST
#define LOOK 24					// so many of the dots say whether a guess is right
typedef struct {
	const star_dot_t *d;
	int n, w, h, look, bright;
	const star_finder_t *f;
	star_lens_t lens;
	bool mirrored;
	float cam[LOOK][3];
	star_named_t *out;
} hunt_t;

// Of a star's list, those from lo to hi
static uint32_t within(const star_finder_t *f, int p, uint16_t lo, uint16_t hi, uint32_t *end)
{
	const uint32_t last = f->at[(p + 1) * PARTS];
	uint32_t k = f->at[p * PARTS + lo / (65536 / PARTS)], e;
	while (k < last && f->near[k].apart < lo)
		k++;
	for (e = k; e < last && f->near[e].apart <= hi; e++)
		;
	*end = e;
	return k;
}
static uint16_t fine(float a) { return (uint16_t)(a <= 0 ? 0 : a >= WIDEST ? 65535 : a * FINE); }

// Three dots, as a pattern: every three stars that make the same one, and whether the other dots are stars then as well
static bool three(const hunt_t *h, int i, int j, int k)
{
	const star_finder_t *f = h->f;
	const float *ci = h->cam[i], *cj = h->cam[j], *ck = h->cam[k];
	const float a = acos_(dotf(ci, cj)), b = acos_(dotf(ci, ck)), c = acos_(dotf(cj, ck));
	if (a < 0.07f || b < 0.07f || c < 0.07f || a > WIDEST || b > WIDEST)	// too close together to say much, or too far apart
		return false;
	const float ta = 0.0018f + 0.008f * a, tb = 0.0018f + 0.008f * b, tc = 0.0018f + 0.008f * c, c_lo = cosf(c + tc), c_hi = c > tc ? cosf(c - tc) : 1;
	const uint16_t a_lo = fine(a - ta), a_hi = fine(a + ta), b_lo = fine(b - tb), b_hi = fine(b + tb);
	float x[3], C[9];
	crossf(ci, cj, x);
	const float hand = dotf(x, ck);
	if (fabsf(hand) < 0.002f)
		return false;
	frame_of(ci, cj, ck, C);
	const int look = h->look, need = (look * 45 + 99) / 100 > 7 ? (look * 45 + 99) / 100 : 7;
	for (int p = 0; p < h->bright; p++) {
		uint32_t a1, b1;
		const uint32_t a0 = within(f, p, a_lo, a_hi, &a1);
		if (a0 == a1)
			continue;
		const uint32_t b0 = within(f, p, b_lo, b_hi, &b1);
		const float *vp = f->dirs[p];
		for (uint32_t u = a0; u < a1 && b0 < b1; u++) {
			const int g = f->near[u].who;
			if (g >= h->bright)
				continue;
			const float *vg = f->dirs[g];
			for (uint32_t v = b0; v < b1; v++) {
				const int o = f->near[v].who;
				if (o >= h->bright || o == g)
					continue;
				const float *vh = f->dirs[o], cc = dotf(vg, vh);
				if (cc < c_lo || cc > c_hi)
					continue;
				crossf(vp, vg, x);
				if (dotf(x, vh) * hand < 0)			// the pattern the wrong way round
					continue;
				float S[9], R[9];
				frame_of(vp, vg, vh, S);
				for (int r = 0; r < 3; r++)			// sky to camera
					for (int q = 0; q < 3; q++)
						R[3 * r + q] = C[r] * S[q] + C[3 + r] * S[3 + q] + C[6 + r] * S[6 + q];
				int hits = 0;
				for (int m = 0; m < look && hits + look - m >= need; m++) {
					const float *t = h->cam[m];
					const float s[3] = { R[0] * t[0] + R[3] * t[1] + R[6] * t[2], R[1] * t[0] + R[4] * t[1] + R[7] * t[2],
							     R[2] * t[0] + R[5] * t[1] + R[8] * t[2] };
					hits += nearest(f, s, 0.0085f, 5.2f, NULL) >= 0;
				}
				if (hits >= need && refine(h->d, h->n, h->w, h->h, f, R, &h->lens, h->mirrored, h->out))
					return true;
			}
		}
	}
	return false;
}

SMALL

void star_identify(const star_dot_t *d, int n, int w, int h, const star_finder_t *f, const star_guess_t *g, uint32_t most_ms, uint32_t (*now)(void),
		   bool (*stop)(void), star_named_t *out)
{
	// The brightest dots first, and at first among the brightest stars: that finds nearly all, for every length that the lens could have, before more
	// is tried. from, to: the sum of the three dots' numbers, of the dots up to last, and one of them at least from first on
	static const struct { uint8_t from, to, first, last; bool all; } go[4] = { { 3, 9, 0, 9, false }, { 10, 36, 0, 13, false }, { 3, 36, 0, 13, true }, { 16, 63, 13, 22, true } };
	const uint32_t t0 = now();
	n = n > STAR_DOTS ? STAR_DOTS : n;
	memset(out, 0, sizeof(*out));
	out->how = STAR_FEW;
	if (n < 6)
		return;
	hunt_t u = { .d = d, .n = n, .w = w, .h = h, .f = f, .out = out, .look = n < 20 ? n : 20 };
	const int bends = g->spread < 10 ? 1 : 3, sides = g->mirrored < 0 ? 2 : 1;	// (a wide lens may bend so that its corners are ten degrees off)
	for (int e = 0; e < 4; e++)
		for (int way = 0; way < sides * bends; way++) {
			const int N = n < go[e].last ? n : go[e].last;
			u.mirrored = g->mirrored < 0 ? way % 2 : g->mirrored;
			u.bright = go[e].all ? f->bright : f->brightest;
			for (int step = 0; step <= 2 * g->spread; step++) {
				u.lens = (star_lens_t){ .f = g->f * pow(1.015, (step + 1) / 2 * (step & 1 ? 1 : -1)), .k1 = g->k1 - 0.1 * (way / sides) };
				for (int i = 0; i < n && i < LOOK; i++)
					unproject(u.mirrored ? (float)w / 2 - d[i].x : d[i].x - (float)w / 2, d[i].y - (float)h / 2, &u.lens, u.cam[i]);
				for (int all = go[e].from; all <= go[e].to; all++)
					for (int i = 0; 3 * i + 3 <= all && i < N; i++)
						for (int j = i + 1; i + 2 * j + 1 <= all && j < N; j++) {
							const int k = all - i - j;
							if (k >= N || k < go[e].first)
								continue;
							if (now() - t0 > most_ms || (stop && stop())) {
								out->how = STAR_TIME;
								return;
							}
							if (three(&u, i, j, k)) {
								out->how = STAR_OK;
								return;
							}
						}
			}
		}
	out->n = 0;
	out->how = STAR_NONE;
}

// ---- How gravity leans ------------------------------------------------------------------------------------------------
// Straight up isn't quite where the maps have it: hills draw a plumb line to them, and deep sea lets it go. The tilt chip feels that too, so
// what the sums give is the place whose plumb line, on a smooth Earth, would point where this one does: 280 m from the true one at half the
// towns of New Zealand, 730 m at Kaikoura. By how much it leans is known, but differs from place to place, and the place is what is looked
// for. So first a rough place without it; then how much it leans there; and the place put right by that, with the same photos
static star_lean_t leans[STAR_MAPS];
static int leans_n;
static struct { uint8_t *b; uint32_t n; } home[2];	// New Zealand's, unpacked: the North Island's, and the rest

static int32_t i32(const uint8_t *b) { return (int32_t)((uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24); }

bool star_lean_open(star_lean_t *m)
{
	uint8_t b[32];
	if (!m->read(m, 0, b, 32) || memcmp(b, "LEANMAP1", 8))
		return false;
	m->rows = i32(b + 8);
	m->cols = i32(b + 12);
	m->south = i32(b + 16) / 3600.0;
	m->west = i32(b + 20) / 3600.0;
	m->step = i32(b + 24) / 3600.0;
	m->unit = i32(b + 28) / 1000.0;
	uint8_t end;				// its last byte is there: it hasn't been cut short
	return m->rows > 1 && m->rows < 20000 && m->cols > 1 && m->cols < 40000 && m->step > 0 && m->unit > 0 &&
		m->read(m, 32u + 2u * (uint32_t)m->rows * (uint32_t)m->cols - 1u, &end, 1);
}

static bool from_home(const star_lean_t *m, uint32_t at, void *to, uint32_t n)
{
	const int k = m->ctx == &home[1];
	if (!home[k].b || at > home[k].n || n > home[k].n - at)
		return false;
	memcpy(to, home[k].b + at, n);
	return true;
}

// As tools/stars.py packs them: which points there are, a bit each, and then for each number how much more it is than the ones before it, to the west
// and to the south, would have it. A point that isn't there is NOT_KNOWN
#define NOT_KNOWN	(-128)
static bool unpack(int k, const uint8_t *z, size_t zn, uint32_t rows, uint32_t cols)
{
	const uint32_t all = 32u + 2u * rows * cols, bits = (rows * cols + 7) / 8, step = 2u * cols;
	uint8_t *t = malloc(all + bits), *m = malloc(all);
	bool ok = t && m;
#ifdef ESP_PLATFORM
	ok = ok && tinfl_decompress_mem_to_mem(t, all + bits, z, zn, TINFL_FLAG_PARSE_ZLIB_HEADER) == all + bits;
#else
	uLongf got = all + bits;
	ok = ok && uncompress(t, &got, z, zn) == Z_OK && got == all + bits;
#endif
	if (ok) {
		const uint8_t *there = t + 32, *d = there + bits;
		uint8_t *b = m + 32;
		memcpy(m, t, 32);
		for (uint32_t r = 0, i = 0; r < rows; r++)
			for (uint32_t c = 0; c < step; c++, i++)
				b[i] = (uint8_t)(d[i] + (r ? b[i - step] : 0) + (c > 1 ? b[i - 2] : 0) - (r && c > 1 ? b[i - step - 2] : 0));
		for (uint32_t i = 0; i < rows * cols; i++)
			if (!(there[i / 8] >> (i % 8) & 1))
				b[2 * i] = (uint8_t)NOT_KNOWN;
		home[k].b = m;
		home[k].n = all;
		m = NULL;
	}
	free(t);
	free(m);
	return ok;
}

const char *const star_lean_of = LEAN_OF;
int star_lean_home(star_lean_t m[2])
{
	int n = 0;
	if (!home[0].b && !(unpack(0, lean_ni, sizeof(lean_ni), LEAN_NI_ROWS, LEAN_NI_COLS) && unpack(1, lean_nz, sizeof(lean_nz), LEAN_NZ_ROWS, LEAN_NZ_COLS))) {
		star_lean_home_done();
		return 0;
	}
	for (int k = 0; k < 2; k++) {
		m[n] = (star_lean_t){ .read = from_home, .ctx = &home[k] };
		n += star_lean_open(&m[n]);
	}
	return n;
}
void star_lean_home_done(void)
{
	for (int k = 0; k < 2; k++) {
		free(home[k].b);
		home[k].b = NULL;
		home[k].n = 0;
	}
}

void star_lean_use(const star_lean_t *maps, int n)
{
	leans_n = n > STAR_MAPS ? STAR_MAPS : n;
	for (int i = 0; i < leans_n; i++)
		leans[i] = maps[i];
}

bool star_lean_at(double lat, double lon, double lean[2], bool *coarse)
{
	for (int k = 0; k < leans_n; k++) {
		const star_lean_t *m = &leans[k];
		const double r = (lat - m->south) / m->step, c = fmod(fmod(lon - m->west, 360) + 360, 360) / m->step;
		if (!(r >= 0 && r <= m->rows - 1 && c <= m->cols - 1))
			continue;
		int i = (int)r, j = (int)c;
		i = i > m->rows - 2 ? m->rows - 2 : i;
		j = j > m->cols - 2 ? m->cols - 2 : j;
		int8_t q[2][4];			// north, east, and those of the point to the east of it; and the row to the north
		const uint32_t at = 32u + 2u * ((uint32_t)i * (uint32_t)m->cols + (uint32_t)j);
		if (!m->read(m, at, q[0], 4) || !m->read(m, at + 2u * (uint32_t)m->cols, q[1], 4))
			continue;		// (the card has been taken out: the next map does)
		if (q[0][0] == NOT_KNOWN || q[0][2] == NOT_KNOWN || q[1][0] == NOT_KNOWN || q[1][2] == NOT_KNOWN)
			continue;		// (out at sea, where there was no room for it)
		const double u = r - i, v = c - j;
		for (int e = 0; e < 2; e++)
			lean[e] = ((1 - u) * ((1 - v) * q[0][e] + v * q[0][e + 2]) + u * ((1 - v) * q[1][e] + v * q[1][e + 2])) * m->unit;
		if (coarse)
			*coarse = m->step > 0.02;	// (LINZ's own has a point every minute of arc, the South Island's in the firmware every three, the world's every five)
		return true;
	}
	return false;
}

static bool upright(double *lat, double *lon, double by[2], bool *coarse)	// from where the plumb line points to the place itself
{
	double la = *lat, lo = *lon, l[2];
	for (int k = 0; k < 2; k++) {
		if (!star_lean_at(la, lo, l, coarse))
			return false;
		const double c = cos(la * RAD);
		la = *lat - l[0] / 3600;
		lo = *lon - l[1] / 3600 / (c > 1e-3 ? c : 1e-3);
	}
	*lat = la;
	*lon = lo;
	by[0] = l[0] * SEC * STAR_KM * 1000;
	by[1] = l[1] * SEC * STAR_KM * 1000;
	return true;
}

// ---- The place ---------------------------------------------------------------------------------------------------------
// The stars say which way the P4 looked in the sky, to a few hundredths of a degree. Which way is straight up, the tilt chip says; and the
// point of the sky that is straight up from here is the place. A degree there is 111 km, so all depends on the chip, which can be a degree out.
// Turned on the spot, the P4 carries that error round with it, and so gives it away: straight up seems to go round in a circle, and the truth is
// its middle. What turning can't show is an error that grows with the slope of what it lies on (the chip's scale, and how straight it was
// soldered on): a picture or two with something under one edge shows that too, as the stars say by how much it was lifted. So, all at once:
//
//   what the chip read  =  gain x (straight up at the place)  +  off  +  drift x time        for each picture, all three of the chip's axes
#define TILT_OFF	0.03		// how far out the chip may be, as a share of g, before it is measured: nearly two degrees
static const double TILT_GAIN[4] = { 0.02, 0.02, 0.02, 0.012 };	// ... its scale along x, y and z, and how far round (radians) it sits on its board
#define TILT_DRIFT	0.0006		// ... and how far it drifts in ten minutes, as it warms or cools
#define DRIFT_FROM	5		// so many pictures can say how it drifts
#define TILT_GRAIN	0.00015		// how much one steady reading may differ from the next, before the pictures say
#define FLOOR_KM	0.7		// what no picture shows, 19 of 20: how gravity leans, and a fifth of a second of the clock
#define FLOOR_LEAN_KM	0.3		// ... where that is known and taken off
#define FLOOR_WORLD_KM	0.4		// ... by a coarser map: the world's, which has few measurements behind it in some mountains, or the South Island's in here

typedef struct { double f, k1, k2, px, py; } glass_t;		// one lens for them all, its middle along the P4's own axes
typedef struct {
	int n, first[STAR_SHOTS + 1];		// where each picture's stars begin
	const star_shot_t *s[STAR_SHOTS];
	double M[STAR_SHOTS][9], R[STAR_SHOTS][9], G[STAR_SHOTS][9];	// camera to P4; sky to camera; sky to Earth
	double (*sky)[3];			// where each star really appeared: the air lifts it a little
	float *size;
} set_t;

static double gravity(double lat)
{
	const double s = sin(lat) * sin(lat);
	return 9.780327 * (1 + 0.0053024 * s - 0.0000058 * 4 * s * (1 - s));
}

static star_lens_t in_camera(const glass_t *g, const double M[9])
{
	return (star_lens_t){ g->f, g->k1, g->k2, g->px * M[0] + g->py * M[3], g->px * M[1] + g->py * M[4] };
}

static void level(const double p[3], double axes[2][3])		// east and north at a place
{
	const double r0 = sqrt(p[0] * p[0] + p[1] * p[1]), r = r0 > 0 ? r0 : 1e-9, e[3] = { -p[1] / r, p[0] / r, 0 };
	memcpy(axes[0], e, sizeof(e));
	axes[1][0] = -p[2] * e[1];
	axes[1][1] = p[2] * e[0];
	axes[1][2] = r;
}

// All the pictures at once: a direction for each, and one lens for all of them. False: no memory
static bool together(set_t *s, glass_t *g)
{
	const int n = s->n, total = s->first[n], bend = total >= 40 ? 2 : total >= 16 ? 1 : 0, ns = 1 + bend + (n > 1 ? 2 : 0), size = 3 * n + ns;
	double *N = malloc((size_t)(size * size) * sizeof(double)), *b = malloc((size_t)size * sizeof(double));
	double *part[5] = { &g->f, &g->k1, &g->k2, &g->px, &g->py };
	static const double step[5] = { 0.1, 1e-4, 1e-4, 0.1, 0.1 };
	int of[5], k = 0;
	const bool ok = N && b;
	if (bend < 2)
		g->k2 = 0;
	if (bend < 1)
		g->k1 = 0;
	for (int i = 0; i < 5; i++)
		if (i == 0 || (i == 1 && bend > 0) || (i == 2 && bend > 1) || (i > 2 && n > 1))
			of[k++] = i;
	double tw[3][9];
	for (int i = 0; i < 3; i++)
		turn(i == 0 ? 1e-5 : 0, i == 1 ? 1e-5 : 0, i == 2 ? 1e-5 : 0, tw[i]);
	for (int round = 0; ok && round < 7; round++) {
		memset(N, 0, (size_t)(size * size) * sizeof(double));
		memset(b, 0, (size_t)size * sizeof(double));
		for (int i = 0; i < n; i++) {
			const star_lens_t l = in_camera(g, s->M[i]);
			for (int j = s->first[i]; j < s->first[i + 1]; j++) {
				const star_pair_t *p = &s->s[i]->s.p[j - s->first[i]];
				double c[3], q[2];
				apply(s->R[i], s->sky[j], c);
				project(c, &l, q);
				s->size[j] = (float)hypot(p->x - q[0], p->y - q[1]);
			}
		}
		qsort(s->size, (size_t)total, sizeof(float), by_size);
		const double mid = s->size[total / 2] > 0.15f ? s->size[total / 2] : 0.15;
		for (int i = 0; i < n; i++) {
			const star_lens_t l = in_camera(g, s->M[i]);
			star_lens_t m[5];
			for (int u = 0; u < ns; u++) {
				glass_t h = *g;
				*(of[u] == 0 ? &h.f : of[u] == 1 ? &h.k1 : of[u] == 2 ? &h.k2 : of[u] == 3 ? &h.px : &h.py) += step[of[u]];
				m[u] = in_camera(&h, s->M[i]);
			}
			for (int j = s->first[i]; j < s->first[i + 1]; j++) {
				const star_pair_t *p = &s->s[i]->s.p[j - s->first[i]];
				double c[3], t[3], q[2], v[2], J[8][2];
				int at[8];
				apply(s->R[i], s->sky[j], c);
				project(c, &l, q);
				const double rx = p->x - q[0], ry = p->y - q[1], e = hypot(rx, ry) / (3 * mid), w = e >= 1 ? 0.01 : (1 - e * e) * (1 - e * e) + 0.01;
				for (int u = 0; u < 3; u++) {
					apply(tw[u], c, t);
					project(t, &l, v);
					J[u][0] = (v[0] - q[0]) * 1e5;
					J[u][1] = (v[1] - q[1]) * 1e5;
					at[u] = 3 * i + u;
				}
				for (int u = 0; u < ns; u++) {
					project(c, &m[u], v);
					J[3 + u][0] = (v[0] - q[0]) / step[of[u]];
					J[3 + u][1] = (v[1] - q[1]) / step[of[u]];
					at[3 + u] = 3 * n + u;
				}
				for (int u = 0; u < 3 + ns; u++) {
					b[at[u]] += w * (J[u][0] * rx + J[u][1] * ry);
					for (int o = 0; o < 3 + ns; o++)
						N[at[u] * size + at[o]] += w * (J[u][0] * J[o][0] + J[u][1] * J[o][1]);
				}
			}
		}
		for (int u = 0; u < ns; u++)
			if (of[u] > 2) {			// the middle of the lens is near the middle of the picture
				const int at = 3 * n + u;
				const double w = mid * mid / (0.01 * g->f * 0.01 * g->f);
				N[at * size + at] += w;
				b[at] -= w * *part[of[u]];
			}
		if (!solve(N, b, size))
			break;
		double most = 0;
		for (int i = 0; i < n; i++) {
			double T[9];
			turn(b[3 * i], b[3 * i + 1], b[3 * i + 2], T);
			mul(T, s->R[i], s->R[i]);
			for (int u = 0; u < 3; u++)
				most = fmax(most, fabs(b[3 * i + u]));
		}
		for (int u = 0; u < ns; u++)
			*part[of[u]] += b[3 * n + u];
		if (most < 1e-8)
			break;
	}
	free(N);
	free(b);
	return ok;
}

static double floor_km(bool leaned, bool coarse) { return !leaned ? FLOOR_KM : coarse ? FLOOR_WORLD_KM : FLOOR_LEAN_KM; }

static int by_number(const void *a, const void *b)
{
	const double p = *(const double *)a, q = *(const double *)b;
	return (p > q) - (p < q);
}

// What the chip would read with straight up there, along its axes
static void reads(const double u[3], const double gain[4], const double off[3], const double drift[3], double late, double m[3])
{
	for (int k = 0; k < 3; k++)
		m[k] = (1 + gain[k]) * u[k] + off[k] + drift[k] * late + (k == 0 ? gain[3] * u[1] : k == 1 ? -gain[3] * u[0] : 0);
}

// by: the camera's picture lies so many quarter turns round from how the board has it
static bool solve_by(set_t *s, const star_chip_t *known, int by, star_fix_t *out)
{
	static const int8_t C[4] = { 1, 0, -1, 0 }, S[4] = { 0, 1, 0, -1 };
	const int n = s->n, K = n >= DRIFT_FROM ? 12 : 9;
	glass_t lens = { 0 };
	double late[STAR_SHOTS], felt[STAR_SHOTS][3], believe[STAR_SHOTS], left[STAR_SHOTS][3], mid = 0;
	double place[3] = { 0, 0, 0 }, cov[144], grain = TILT_GRAIN, gain[4] = { 0 }, g0[4] = { 0 }, loose[12], off[3] = { 0 }, drift[3] = { 0 }, dof = 0;
	int most = 0;
	bool there = false;
	for (int i = 0; i < n; i++) {
		const star_named_t *p = &s->s[i]->s;
		// The camera looks out of the glass, so its right is the P4's left; as the board has it its up is the P4's up. (A picture that is
		// the other way round, as in a mirror, has been turned over before its stars were named)
		const double right[2] = { -C[by], -S[by] }, up[2] = { -S[by], C[by] };
		const double M[9] = { right[0], -up[0], 0, right[1], -up[1], 0, 0, 0, 1 };
		memcpy(s->M[i], M, sizeof(M));
		memcpy(s->R[i], p->R, sizeof(p->R));
		star_sky_t k;
		star_sky(s->s[i]->ms, &k);
		const double c = cos(k.gast), v = sin(k.gast), G[9] = { c, v, 0, -v, c, 0, 0, 0, 1 };
		memcpy(s->G[i], G, sizeof(G));
		mid += s->s[i]->ms / n;
		most = p->n > s->s[most]->s.n ? i : most;
		believe[i] = 1;
		for (int a = 0; a < 3; a++)
			felt[i][a] = s->s[i]->felt[a] * G0;
	}
	lens.f = s->s[most]->s.lens.f;
	lens.k1 = s->s[most]->s.lens.k1;
	lens.k2 = s->s[most]->s.lens.k2;
	for (int i = 0; i < n; i++)
		late[i] = (s->s[i]->ms - mid) / 6e5;
	for (int i = 0; i < 12; i++)
		loose[i] = i < 2 ? INFINITY : i < 5 ? TILT_OFF : i < 9 ? TILT_GAIN[i - 5] : TILT_DRIFT;
	for (int i = 0; known && i < 4; i++) {
		gain[i] = g0[i] = known->gain[i];
		loose[5 + i] = fmin(TILT_GAIN[i], fmax(known->sd[i], 0.001));
	}
	for (int pass = 0; pass < 3; pass++) {
		double B[STAR_SHOTS][9];			// the Earth's axes to the P4's
		for (int i = 0; i < n; i++) {
			double z[3] = { 0 }, Gt[9];
			if (there) {
				flip(s->G[i], Gt);
				apply(Gt, place, z);
			}
			for (int j = s->first[i]; j < s->first[i + 1]; j++) {
				const star_pair_t *p = &s->s[i]->s.p[j - s->first[i]];
				double *v = s->sky[j];
				for (int a = 0; a < 3; a++)
					v[a] = p->s[a];
				if (!there)
					continue;
				const double c = fmin(1, dot(v, z)), zd = acos(c), r = star_air(zd), sn = sin(zd) > 0 ? sin(zd) : 1;
				for (int a = 0; a < 3; a++)
					v[a] += r * (z[a] - c * v[a]) / sn;
				unit(v);
			}
		}
		if (!together(s, &lens))
			return false;
		for (int i = 0; i < n; i++) {
			double Gt[9];
			flip(s->G[i], Gt);
			mul(s->M[i], s->R[i], B[i]);
			mul(B[i], Gt, B[i]);
			if (there)
				continue;
			double A[9], u[3] = { felt[i][0], felt[i][1], felt[i][2] };
			flip(B[i], A);
			unit(u);
			apply(A, u, u);
			for (int a = 0; a < 3; a++)
				place[a] += u[a];
		}
		there = true;
		unit(place);
		for (int k = 0; k < 8; k++) {
			double axes[2][3], N[144] = { 0 }, b[12] = { 0 };
			const double g = gravity(asin(place[2]));
			level(place, axes);
			for (int i = 0; i < n; i++) {
				double u[3], m[3], J[3][12] = { { 0 } };
				const double w = believe[i] / (grain * grain);
				apply(B[i], place, u);
				reads(u, gain, off, drift, late[i], m);
				for (int a = 0; a < 2; a++) {
					double d[3];
					apply(B[i], axes[a], d);
					J[0][a] = (1 + gain[0]) * d[0] + gain[3] * d[1];
					J[1][a] = (1 + gain[1]) * d[1] - gain[3] * d[0];
					J[2][a] = (1 + gain[2]) * d[2];
				}
				for (int r = 0; r < 3; r++) {
					J[r][2 + r] = 1;
					J[r][5 + r] = u[r];
					J[r][8] = r == 0 ? u[1] : r == 1 ? -u[0] : 0;
					J[r][9 + r] = late[i];
					const double y = felt[i][r] / g - m[r];
					for (int p = 0; p < K; p++) {
						b[p] += w * J[r][p] * y;
						for (int c = 0; c < K; c++)
							N[p * K + c] += w * J[r][p] * J[r][c];
					}
				}
			}
			for (int c = 2; c < K; c++) {		// what is known beforehand pulls towards itself
				const double w = 1 / (loose[c] * loose[c]), now = c < 5 ? off[c - 2] : c < 9 ? gain[c - 5] : drift[c - 9], was = c > 4 && c < 9 ? g0[c - 5] : 0;
				N[c * K + c] += w;
				b[c] += w * (was - now);
			}
			for (int c = 0; c < K; c++) {
				double A[144], e[12] = { 0 };
				memcpy(A, N, sizeof(A));
				e[c] = 1;
				if (!solve(A, e, K))
					return false;
				for (int r = 0; r < K; r++)
					cov[c * K + r] = e[r];
			}
			if (!solve(N, b, K))
				return false;
			for (int a = 0; a < 3; a++) {
				place[a] += b[0] * axes[0][a] + b[1] * axes[1][a];
				off[a] += b[2 + a];
				drift[a] += K > 9 ? b[9 + a] : 0;
			}
			unit(place);
			for (int a = 0; a < 4; a++)
				gain[a] += b[5 + a];
			// How well the pictures agree says how steady the readings really are; one that stands out (somebody touched the table) counts for less
			const double g2 = gravity(asin(place[2]));
			double size[STAR_SHOTS], sorted[STAR_SHOTS], sum = 0, count = 0, free_ = 0;
			for (int i = 0; i < n; i++) {
				double u[3], m[3];
				apply(B[i], place, u);
				reads(u, gain, off, drift, late[i], m);
				for (int a = 0; a < 3; a++)
					left[i][a] = felt[i][a] / g2 - m[a];
				sorted[i] = size[i] = sqrt(dot(left[i], left[i]));
			}
			for (int c = 2; c < K; c++)
				free_ += 1 - cov[c * K + c] / (loose[c] * loose[c]);
			qsort(sorted, (size_t)n, sizeof(double), by_number);
			for (int i = 0; i < n; i++) {
				if (n >= 6) {
					const double e = size[i] / (4 * fmax(sorted[n / 2], 0.00006));
					believe[i] = e < 1 ? 1 : 1 / (e * e);
				}
				sum += believe[i] * dot(left[i], left[i]);
				count += believe[i];
			}
			dof = fmax(0, 3 * count - 2 - free_);
			grain = sqrt((3 * TILT_GRAIN * TILT_GRAIN + sum) / (3 + dof));
			if (k > 1 && hypot(b[0], b[1]) < 1e-9)
				break;
		}
		if (pass < 2)
			continue;
		// What came of it
		double e[2][3], a[STAR_SHOTS];
		bool flat = true;
		level(place, e);
		for (int i = 0; i < n; i++) {
			const double up = dot(B[i] + 3, place), east = dot(B[i] + 3, e[0]), nor = dot(B[i] + 3, e[1]);	// (its second row is the way its top points)
			double u[3];
			apply(B[i], place, u);
			out->top[i] = wrap(atan2(east, nor)) / RAD;
			out->slope[i] = acos(fmin(1, fabs(u[2]))) / RAD;
			out->left[i] = sqrt(dot(left[i], left[i])) * STAR_KM;
			a[i] = out->top[i];
			flat = flat && fabs(up) < 0.7071;
		}
		qsort(a, (size_t)n, sizeof(double), by_number);
		out->turned = n < 2 || !flat ? 0 : 360 - (a[0] + 360 - a[n - 1]);
		for (int i = 1; n > 1 && flat && i < n; i++)
			out->turned = fmin(out->turned, 360 - (a[i] - a[i - 1]));
	}
	star_reading_t *r = &out->r;
	out->rough[0] = r->lat = asin(place[2]) / RAD;
	out->rough[1] = r->lon = atan2(place[1], place[0]) / RAD;
	r->by[0] = r->by[1] = 0;
	r->coarse = false;
	r->leaned = upright(&r->lat, &r->lon, r->by, &r->coarse);
	r->lon = r->lon > 180 ? r->lon - 360 : r->lon < -180 ? r->lon + 360 : r->lon;
	const double s1 = (cov[0] + cov[K + 1]) / 2, s2 = hypot((cov[0] - cov[K + 1]) / 2, cov[1]);
	r->own = 2.45 * sqrt(s1 + s2) * STAR_KM * (1 + 1.6 / (3 + dof));
	r->photos = (uint8_t)n;
	out->within = hypot(r->own, floor_km(r->leaned, r->coarse));
	for (int i = 0; i < 3; i++)
		out->off[i] = off[i];
	for (int i = 0; i < 4; i++) {
		out->gain[i] = gain[i];
		out->gain_sd[i] = sqrt(cov[(5 + i) * K + 5 + i]);
	}
	out->off_deg = hypot(off[0], off[1]) / RAD;
	out->grain_deg = grain / RAD;
	out->by = by;
	out->f = lens.f;
	out->k1 = lens.k1;
	out->n = n;
	return true;
}

bool star_solve(const star_shot_t *shots, int n, const star_chip_t *known, int by, star_fix_t *f)
{
	set_t *s = calloc(1, sizeof(*s));
	star_fix_t *g = malloc(sizeof(*g));
	bool ok = s && g;
	memset(f, 0, sizeof(*f));
	for (int i = 0; ok && i < n && s->n < STAR_SHOTS; i++)
		if (shots[i].s.how == STAR_OK && shots[i].s.n > 0) {
			s->s[s->n++] = &shots[i];
			s->first[s->n] = s->first[s->n - 1] + shots[i].s.n;
		}
	ok = ok && s->n > 0;
	if (ok) {
		s->sky = malloc((size_t)s->first[s->n] * sizeof(*s->sky));
		s->size = malloc((size_t)s->first[s->n] * sizeof(float));
		ok = s->sky && s->size && solve_by(s, known, by < 0 ? 0 : by & 3, f);
	}
	// Whether the camera's picture lies as was thought. Lying flat, however it is turned, another way round would fit as well, only somewhere
	// else: up to 200 km off. Lifted at one edge once, only the right one does
	const int was = by < 0 ? 0 : by & 3;
	bool lifted = false;
	for (int i = 0; ok && i < s->n; i++)
		lifted = lifted || s->s[i]->lifted;
	for (int k = 1; ok && lifted && s->n > 2 && f->grain_deg > 0.05 && k < 4; k++)
		if (solve_by(s, known, (was + k) & 3, g) && g->grain_deg < f->grain_deg / 4)
			*f = *g;
	f->by_sure = ok && lifted && s->n > 2 && f->grain_deg < 0.05;
	if (s) {
		free(s->sky);
		free(s->size);
	}
	free(s);
	free(g);
	return ok;
}

double star_km(double lat, double lon, double lat2, double lon2)
{
	const double p = lat * RAD, q = lat2 * RAD, a = sin((q - p) / 2), b = sin((lon2 - lon) * RAD / 2), h = a * a + cos(p) * cos(q) * b * b;
	return 2 * STAR_KM * asin(sqrt(h < 1 ? h : 1));
}

// Each has found for itself how far out the chip was, so it does no harm if the P4 warmed or cooled between them. Where they are further
// apart than they say they can be, the whole is that much less sure
void star_average(const star_reading_t *r, int n, star_reading_t *a, double *within)
{
	double w = 0, x = 0, y = 0, far = 1, by[2] = { 0, 0 };
	*a = r[0];
	a->photos = 0;
	for (int i = 0; i < n; i++) {
		const double o = fmax(0.05, r[i].own), k = 1 / (o * o);
		w += k;
		x += k * (fmod(r[i].lon - r[0].lon + 540, 360) - 180);
		y += k * (r[i].lat - r[0].lat);
		by[0] += k * r[i].by[0];
		by[1] += k * r[i].by[1];
		a->photos = (uint8_t)(a->photos + r[i].photos);
		a->leaned = a->leaned && r[i].leaned;
		a->coarse = a->coarse || r[i].coarse;
	}
	a->lat = r[0].lat + y / w;
	a->lon = fmod(r[0].lon + x / w + 540, 360) - 180;
	a->by[0] = by[0] / w;
	a->by[1] = by[1] / w;
	for (int i = 0; i < n; i++)
		far = fmax(far, star_km(r[i].lat, r[i].lon, a->lat, a->lon) / fmax(0.05, r[i].own));
	a->own = far / sqrt(w);
	*within = hypot(a->own, floor_km(a->leaned, a->coarse));
}

// ---- A made-up night ----------------------------------------------------------------------------------------------------
static double any(uint32_t *seed)
{
	*seed = *seed * 1664525u + 1013904223u;
	return (double)*seed / 4294967296.0;
}
static double bell(uint32_t *seed)
{
	const double r = sqrt(-2 * log(1 - any(seed)));
	return r * cos(2 * PI * any(seed));
}

int star_pretend(const star_night_t *o, const star_sky_t *s, const star_finder_t *f, star_dot_t *d, int max, double felt[3])
{
	double lean[2] = { 0, 0 }, D[9], L[9], T[9];
	(void)star_lean_at(o->lat, o->lon, lean, NULL);
	const double la = (o->lat + lean[0] / 3600) * RAD, th = s->gast + (o->lon + lean[1] / 3600 / cos(o->lat * RAD)) * RAD, h = o->round * RAD;
	const double U[3] = { cos(la) * cos(th), cos(la) * sin(th), sin(la) }, E[3] = { -sin(th), cos(th), 0 }, N[3] = { -sin(la) * cos(th), -sin(la) * sin(th), cos(la) };
	turn(o->slope[0] * RAD, o->slope[1] * RAD, 0, T);
	turn(o->lift[0] * RAD, o->lift[1] * RAD, 0, L);
	for (int i = 0; i < 3; i++) {			// the P4's axes, in the sky's
		double v[3] = { i == 0, i == 1, i == 2 }, q[3];
		apply(L, v, v);
		q[0] = v[0] * cos(h) + v[1] * sin(h);
		q[1] = -v[0] * sin(h) + v[1] * cos(h);
		q[2] = v[2];
		apply(T, q, q);
		for (int k = 0; k < 3; k++)
			D[3 * i + k] = E[k] * q[0] + N[k] * q[1] + U[k] * q[2];
	}
	const star_lens_t lens = { o->f, o->k1, o->k2, 6, -4 };
	int n = 0;
	for (int k = 0; k < STARS; k++) {
		const double mag = star_mag(k);
		if (mag > o->seen + bell(o->seed) * 0.2)
			continue;
		double v[3] = { f->dirs[k][0], f->dirs[k][1], f->dirs[k][2] }, c[3], p[2];
		const double cz = dot(v, U);
		if (cz < 0.05)
			continue;
		const double zd = acos(fmin(1, cz)), r = star_air(zd), sn = sin(zd) > 0 ? sin(zd) : 1;
		for (int a = 0; a < 3; a++)
			v[a] += r * (U[a] - cz * v[a]) / sn;
		unit(v);
		apply(D, v, v);
		c[0] = -v[0];				// the camera's right, down and ahead
		c[1] = -v[1];
		c[2] = v[2];
		if (c[2] < 0.25 || beyond(c, &lens))
			continue;
		project(c, &lens, p);
		const double off = 0.3 * (1 + 0.5 * fmax(0, mag - o->seen + 2)), x = p[0] + o->w / 2.0 + bell(o->seed) * off, y = p[1] + o->h / 2.0 + bell(o->seed) * off;
		if (x > EDGE && y > EDGE && x < o->w - EDGE && y < o->h - EDGE && n < max)
			d[n++] = (star_dot_t){ (float)x, (float)y, (float)(100 * pow(10, -0.4 * (mag + bell(o->seed) * 0.12))) };
	}
	qsort(d, (size_t)n, sizeof(d[0]), brighter);
	double u[3];
	apply(D, U, u);
	const double g = gravity(la) / G0;
	for (int j = 0; j < 3; j++)
		felt[j] = g * ((1 + o->gain[j]) * u[j] + (j == 0 ? o->gain[3] * u[1] : j == 1 ? -o->gain[3] * u[0] : 0) + o->off[j]) + bell(o->seed) * o->noise;
	return n;
}
