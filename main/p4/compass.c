// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "compass.h"
#include <math.h>
#include <string.h>

#define PI 3.14159265358979323846

bool compass_deg(const float a[3], const float m0[3], const float off[3], int *face, float *deg)
{
	float g = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
	if (g < 0.3f)
		return false;
	float u[3] = { a[0] / g, a[1] / g, a[2] / g }, m[3] = { m0[0] - off[0], m0[1] - off[1], m0[2] - off[2] };
	// east is the field crossed with up, north is up crossed with east
	float e[3] = { m[1] * u[2] - m[2] * u[1], m[2] * u[0] - m[0] * u[2], m[0] * u[1] - m[1] * u[0] };
	float n = sqrtf(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
	if (n < 2.0f)			// microtesla: hardly any of it is level
		return false;
	for (int i = 0; i < 3; i++)
		e[i] /= n;
	float nn[3] = { u[1] * e[2] - u[2] * e[1], u[2] * e[0] - u[0] * e[2], u[0] * e[1] - u[1] * e[0] };
	// ahead: the way the top points while that is anything like level (whichever side the radio leans to), the way into
	// the screen when the top points up, and from the one to the other between 30 and 55 degrees
	if (fabsf(u[2]) > 0.5f || !*face)
		*face = u[2] >= 0 ? 1 : -1;
	float w = (fabsf(u[0]) - 0.5f) / 0.32f;
	w = w < 0 ? 0 : w > 1 ? 1 : w;
	float s = *face > 0 ? -w : w;
	float fe = (1 - w) * e[0] + s * e[2], fn = (1 - w) * nn[0] + s * nn[2];
	if (fe * fe + fn * fn < 0.04f)
		return false;
	float d = atan2f(fe, fn) * (float)(180.0 / PI);
	*deg = d < 0 ? d + 360.0f : d;
	return true;
}

// ---- Calibration --------------------------------------------------------------------------------------------------
void compass_cal_start(compass_cal_t *c) { memset(c, 0, sizeof(*c)); }

// |m|^2 = 2 m.o + (r^2 - |o|^2): straight-line least squares for o and the last term
static bool solve(compass_cal_t *c)
{
	double a[4][5];
	memcpy(a, c->s, sizeof(a));
	for (int i = 0; i < 4; i++) {
		int p = i;
		for (int k = i + 1; k < 4; k++)
			if (fabs(a[k][i]) > fabs(a[p][i]))
				p = k;
		if (fabs(a[p][i]) < 1e-6)
			return false;
		for (int k = 0; k < 5; k++) {
			double t = a[i][k];
			a[i][k] = a[p][k];
			a[p][k] = t;
		}
		for (int j = 0; j < 4; j++) {
			if (j == i)
				continue;
			double f = a[j][i] / a[i][i];
			for (int k = i; k < 5; k++)
				a[j][k] -= f * a[i][k];
		}
	}
	double o[3] = { a[0][4] / a[0][0] / 2, a[1][4] / a[1][1] / 2, a[2][4] / a[2][2] / 2 };
	double r2 = a[3][4] / a[3][3] + o[0] * o[0] + o[1] * o[1] + o[2] * o[2];
	if (!(r2 > 1))
		return false;
	for (int i = 0; i < 3; i++)
		c->o[i] = (float)o[i];
	c->r = (float)sqrt(r2);
	return true;
}

// One of 18 directions about the middle: 6 faces and 12 edges of a cube
static int bin(const float d[3])
{
	float ax = fabsf(d[0]), ay = fabsf(d[1]), az = fabsf(d[2]), n = sqrtf(ax * ax + ay * ay + az * az);
	if (n < 1)
		return -1;
	float v[3] = { ax / n, ay / n, az / n };
	for (int i = 0; i < 3; i++)
		if (v[i] > 0.92f)
			return 2 * i + (d[i] > 0);
	int lo = v[0] < v[1] ? (v[0] < v[2] ? 0 : 2) : (v[1] < v[2] ? 1 : 2), p = (lo + 1) % 3, q = (lo + 2) % 3;
	return 6 + 4 * lo + 2 * (d[p] > 0) + (d[q] > 0);
}

void compass_cal_add(compass_cal_t *c, const float m[3])
{
	double v[5] = { m[0], m[1], m[2], 1.0, (double)m[0] * m[0] + (double)m[1] * m[1] + (double)m[2] * m[2] };
	for (int i = 0; i < 4; i++)
		for (int k = 0; k < 5; k++)
			c->s[i][k] += v[i] * v[k];
	c->n++;
	if (c->n < 20 || !solve(c))
		return;
	float d[3] = { m[0] - c->o[0], m[1] - c->o[1], m[2] - c->o[2] };
	float r = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), e = fabsf(r - c->r) / c->r;
	c->err += (e - c->err) * 0.02f;
	int b = bin(d);
	if (b >= 0 && e < 0.3f)
		c->seen |= 1u << b;
}

int compass_cal_pct(const compass_cal_t *c)
{
	int n = 0;
	for (int i = 0; i < 18; i++)
		n += c->seen >> i & 1;
	return n >= 13 ? 100 : n * 100 / 13;
}

bool compass_cal_done(const compass_cal_t *c, float off[3])
{
	if (compass_cal_pct(c) < 100 || c->n < 100 || c->r < 20 || c->r > 90 || c->err > 0.12f)
		return false;		// the Earth's field is 22 to 67 microtesla, 53 or so in New Zealand
	memcpy(off, c->o, sizeof(c->o));
	return true;
}

// ---- The World Magnetic Model -------------------------------------------------------------------------------------
#define DEG_N 12
static const float wmm[90][4] = {
#include "wmm2025.inc"
};

float wmm_declination(int32_t lat_e7, int32_t lon_e7, uint32_t t)
{
	double la = lat_e7 / 1e7 * PI / 180.0, lo = lon_e7 / 1e7 * PI / 180.0;
	double yr = t ? 2000.0 + t / 31557600.0 : 2027.0, dt = yr - 2025.0;
	if (dt < 0)
		dt = 0;
	if (dt > 7)			// past its time it goes on a little; then the last it can say
		dt = 7;
	// where that is from the Earth's middle (WGS 84), at sea level: a kilometer up changes nothing that shows
	double a = 6378.137, b = 6356.7523142, sl = sin(la), cl = cos(la);
	double rc = a * a / sqrt(a * a * cl * cl + b * b * sl * sl), x = rc * cl, z = rc * (b * b) / (a * a) * sl;
	double r = sqrt(x * x + z * z), ct = z / r, st = x / r;		// of the angle from the pole
	if (st < 1e-6)
		st = 1e-6;
	double p[DEG_N + 1][DEG_N + 1] = { { 0 } }, dp[DEG_N + 1][DEG_N + 1] = { { 0 } }, s[DEG_N + 1][DEG_N + 1] = { { 0 } };
	p[0][0] = s[0][0] = 1;
	double bx = 0, by = 0, bz = 0, q = 6371.2 / r, k = q * q;
	const float(*w)[4] = wmm;
	for (int n = 1; n <= DEG_N; n++) {
		k *= q;
		for (int m = 0; m <= n; m++, w++) {
			if (n == m) {
				p[n][n] = st * p[n - 1][n - 1];
				dp[n][n] = st * dp[n - 1][n - 1] + ct * p[n - 1][n - 1];
			} else {
				double c = n > 1 ? (double)((n - 1) * (n - 1) - m * m) / ((2 * n - 1) * (2 * n - 3)) : 0;
				double p2 = n > 1 ? p[n - 2][m] : 0, d2 = n > 1 ? dp[n - 2][m] : 0;
				p[n][m] = ct * p[n - 1][m] - c * p2;
				dp[n][m] = ct * dp[n - 1][m] - st * p[n - 1][m] - c * d2;
			}
			s[n][m] = m ? s[n][m - 1] * sqrt((double)(n - m + 1) * (m == 1 ? 2 : 1) / (n + m)) : s[n - 1][0] * (2 * n - 1) / n;
			double g = (*w)[0] + dt * (*w)[2], h = (*w)[1] + dt * (*w)[3], cm = cos(m * lo), sm = sin(m * lo);
			double gh = g * cm + h * sm;
			bx += k * gh * s[n][m] * dp[n][m];
			by += k * m * (g * sm - h * cm) * s[n][m] * p[n][m] / st;
			bz -= k * (n + 1) * gh * s[n][m] * p[n][m];
		}
	}
	double e = la - atan2(ct, st);	// from the Earth's middle's idea of level to the ground's
	double north = bx * cos(e) + bz * sin(e);
	return (float)(atan2(by, north) * 180.0 / PI);
}
