// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "draw.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

#include "assets/fonts.inc"
#include "assets/icons.inc"

#define FONT(name, U) const font_t name = { name##_glyphs, name##_bits, U##_PX, U##_ASCENT, U##_LINE, U##_CAP }
FONT(f24, F24);
FONT(f28, F28);
FONT(f34, F34);
FONT(f34b, F34B);
FONT(f44b, F44B);
FONT(f72b, F72B);
FONT(f128b, F128B);
FONT(f19m, F19M);

theme_t th;
bool th_night;

void d_theme(bool night)
{
	th_night = night;
	if (night)	// red on black, for eyes used to the dark
		th = (theme_t){ .bg = RGB(0, 0, 0), .fg = RGB(230, 120, 100), .dim = RGB(150, 72, 60), .acc = RGB(120, 28, 20),
				.accfg = RGB(255, 190, 170), .bar = RGB(26, 6, 4), .barfg = RGB(230, 120, 100),
				.bardim = RGB(140, 66, 54), .warn = RGB(255, 60, 40), .ok = RGB(200, 140, 60),
				.line = RGB(66, 24, 20), .panel = RGB(22, 6, 5), .card = RGB(34, 10, 8), .press = RGB(74, 20, 15) };
	else
		th = (theme_t){ .bg = RGB(244, 246, 240), .fg = RGB(20, 24, 28), .dim = RGB(88, 96, 98), .acc = RGB(0, 110, 70),
				.accfg = RGB(255, 255, 255), .bar = RGB(28, 44, 36), .barfg = RGB(240, 245, 240),
				.bardim = RGB(158, 176, 164), .warn = RGB(192, 36, 18), .ok = RGB(0, 128, 56),
				.line = RGB(206, 212, 204), .panel = RGB(230, 234, 226), .card = RGB(255, 255, 255),
				.press = RGB(206, 226, 212) };
}

// ---- How it is held, and the clip box -----------------------------------------------------------------------------
// The panel sends its rows as they are in the frame, so a turned picture is drawn turned: a shape's corners are turned first
// and it is drawn where they are then; only letters and icons are gone through dot by dot, by steps that are turned
int d_way, d_w = LCD_W, d_h = LCD_H;
static int stepx = 1, stepy = LCD_W, first;	// from one dot to the one right of it, and under it; where dot 0, 0 is
static int over_by;				// how far from the screen's left edge what is drawn at 0 lies (d_shift)
static int lx0, ly0, lx1 = LCD_W, ly1 = LCD_H;	// the box, as you see it
static int cx0, cy0, cx1 = LCD_W, cy1 = LCD_H;	// ... and as it lies in the frame

static inline void turn_box(int *x, int *y, int *w, int *h)
{
	if (d_way == D_UP)
		return;
	const int a = *x + over_by, b = *y, c = *w, d = *h;
	*x = d_way == D_LEFT ? LCD_W - b - d : b;
	*y = d_way == D_LEFT ? a : LCD_H - a - c;
	*w = d;
	*h = c;
}
static inline void turn_at(float *x, float *y)
{
	if (d_way == D_UP)
		return;
	const float a = *x + (float)over_by, b = *y;
	*x = d_way == D_LEFT ? (float)LCD_W - b : b;
	*y = d_way == D_LEFT ? a : (float)LCD_H - a;
}
void d_from_glass(int *x, int *y)
{
	if (d_way == D_UP)
		return;
	const int a = *x, b = *y;
	*x = d_way == D_LEFT ? b : LCD_H - 1 - b;
	*y = d_way == D_LEFT ? LCD_W - 1 - a : a;
}
uint16_t *d_lies(int x, int y, int w, int h, int *along, int *down)
{
	turn_box(&x, &y, &w, &h);
	*along = w;
	*down = h;
	return hw_fb() + y * LCD_W + x;
}

void d_clip(int x, int y, int w, int h)
{
	lx0 = x < -over_by ? -over_by : x;
	ly0 = y < 0 ? 0 : y;
	lx1 = x + w > d_w - over_by ? d_w - over_by : x + w;
	ly1 = y + h > d_h ? d_h : y + h;
	int a = lx0, b = ly0, c = lx1 - lx0, d = ly1 - ly0;
	turn_box(&a, &b, &c, &d);
	cx0 = a;
	cy0 = b;
	cx1 = a + c;
	cy1 = b + d;
}

void d_noclip(void) { d_clip(-over_by, 0, d_w, d_h); }

void d_clip_get(int *x, int *y, int *w, int *h)
{
	*x = lx0;
	*y = ly0;
	*w = lx1 - lx0;
	*h = ly1 - ly0;
}

void d_turn(int way)
{
	d_way = way;
	d_w = way == D_UP ? LCD_W : LCD_H;
	d_h = way == D_UP ? LCD_H : LCD_W;
	stepx = way == D_UP ? 1 : way == D_LEFT ? LCD_W : -LCD_W;
	stepy = way == D_UP ? LCD_W : way == D_LEFT ? -1 : 1;
	d_shift(0);
}

void d_shift(int by)
{
	over_by = d_way == D_UP ? 0 : by;
	first = (d_way == D_UP ? 0 : d_way == D_LEFT ? LCD_W - 1 : (LCD_H - 1) * LCD_W) + over_by * stepx;
	d_noclip();
}
int d_shifted(void) { return over_by; }

static inline int under(float v) { const int i = (int)v; return i - ((float)i > v); }
static inline int over(float v) { const int i = (int)v; return i + ((float)i < v); }

// ---- Pixels -------------------------------------------------------------------------------------------------------
// The three colors of a pixel mixed in one multiplication: green moved up out of the way of red and blue
static inline uint16_t mix(uint16_t under, uint16_t over, uint32_t a)
{
	uint32_t u = (under | (uint32_t)under << 16) & 0x07E0F81Fu, o = (over | (uint32_t)over << 16) & 0x07E0F81Fu;
	u = (u + ((o - u) * a >> 5)) & 0x07E0F81Fu;
	return (uint16_t)(u | u >> 16);
}

uint16_t d_mix(uint16_t under, uint16_t over, int a)
{
	return mix(under, over, (uint32_t)(a < 0 ? 0 : a > 32 ? 32 : a));
}

typedef uint32_t __attribute__((may_alias)) two_t;	// two pixels at once: the compiler is told they are the same memory
static inline void span(uint16_t *p, int n, uint16_t c)
{
	if (n > 0 && ((uintptr_t)p & 2u)) {
		*p++ = c;
		n--;
	}
	uint32_t cc = c | (uint32_t)c << 16;
	two_t *q = (two_t *)(void *)p;
	for (; n >= 8; n -= 8, q += 4) {
		q[0] = cc;
		q[1] = cc;
		q[2] = cc;
		q[3] = cc;
	}
	p = (uint16_t *)q;
	while (n-- > 0)
		*p++ = c;
}

// One pixel, as much of it as cov (0 to 1) says
static inline void dot(uint16_t *fb, int x, int y, uint16_t c, float cov)
{
	if (x < cx0 || x >= cx1 || y < cy0 || y >= cy1 || cov <= 0.02f)
		return;
	uint16_t *p = fb + y * LCD_W + x;
	*p = cov >= 0.98f ? c : mix(*p, c, (uint32_t)(cov * 32.0f + 0.5f));
}

static void fill(int x, int y, int w, int h, uint16_t c)
{
	int x1 = x + w, y1 = y + h;
	if (x < cx0)
		x = cx0;
	if (y < cy0)
		y = cy0;
	if (x1 > cx1)
		x1 = cx1;
	if (y1 > cy1)
		y1 = cy1;
	if (x >= x1)
		return;
	uint16_t *fb = hw_fb();
	for (; y < y1; y++)
		span(fb + y * LCD_W + x, x1 - x, c);
}

static void tint(int x, int y, int w, int h, uint16_t c, int a)
{
	int x1 = x + w, y1 = y + h;
	if (x < cx0)
		x = cx0;
	if (y < cy0)
		y = cy0;
	if (x1 > cx1)
		x1 = cx1;
	if (y1 > cy1)
		y1 = cy1;
	uint16_t *fb = hw_fb();
	for (; y < y1; y++) {
		uint16_t *p = fb + y * LCD_W;
		for (int i = x; i < x1; i++)
			p[i] = mix(p[i], c, (uint32_t)a);
	}
}

void d_redden_dots(uint16_t *px, int n, int what)
{
	static uint16_t red[3][64];	// for each brightness
	if (!red[RED_PAPER][0])
		for (int i = 0; i < 64; i++) {
			red[RED_PHOTO][i] = RGB(2 + i * 122 / 63, i * i * 34 / 3969, i * i * 24 / 3969);
			red[RED_DARK][i] = red[RED_PAPER][63 - i] = RGB(5 + i * 222 / 63, i * i * 88 / 3969, i * i * 66 / 3969);
		}
	const uint16_t *to = red[what];
	for (int i = 0; i < n; i++) {
		uint32_t c = px[i], l = ((c >> 11) * 10u + (c >> 5 & 63u) * 9u + (c & 31u) * 4u) >> 4;
		px[i] = to[l > 63 ? 63 : l];
	}
}
void d_redden(int x, int y, int w, int h, int what)
{
	turn_box(&x, &y, &w, &h);
	int x1 = x + w > cx1 ? cx1 : x + w, y1 = y + h > cy1 ? cy1 : y + h;
	x = x < cx0 ? cx0 : x;
	for (y = y < cy0 ? cy0 : y; y < y1; y++)
		d_redden_dots(hw_fb() + y * LCD_W + x, x1 - x, what);
}

void d_fill(int x, int y, int w, int h, uint16_t c)
{
	turn_box(&x, &y, &w, &h);
	fill(x, y, w, h, c);
}
void d_tint(int x, int y, int w, int h, uint16_t c, int a)
{
	turn_box(&x, &y, &w, &h);
	tint(x, y, w, h, c, a);
}

// ---- Round corners ------------------------------------------------------------------------------------------------
// How much of the pixel at (i, j) of a corner's r x r square is inside its quarter circle, the corner itself at (0, 0)
static inline float corner(int i, int j, int r)
{
	float dx = (float)r - (float)i - 0.5f, dy = (float)r - (float)j - 0.5f, d2 = dx * dx + dy * dy, in = (float)r - 0.8f;
	if (d2 <= in * in)
		return 1.0f;
	float out = (float)r + 0.6f;
	if (d2 >= out * out)
		return 0.0f;
	float cov = (float)r - sqrtf(d2) + 0.5f;
	return cov < 0 ? 0 : cov > 1 ? 1 : cov;
}

static void round_box(int x, int y, int w, int h, int r, uint16_t c, int a)
{
	if (w <= 0 || h <= 0)
		return;
	turn_box(&x, &y, &w, &h);
	if (x >= cx1 || y >= cy1 || x + w <= cx0 || y + h <= cy0)
		return;			// (none of it is in the box: its corners needn't be worked out)
	if (r > w / 2)
		r = w / 2;
	if (r > h / 2)
		r = h / 2;
	if (a >= 32) {
		fill(x, y + r, w, h - 2 * r, c);
	} else {
		tint(x, y + r, w, h - 2 * r, c, a);
	}
	uint16_t *fb = hw_fb();
	float k = (float)a / 32.0f;
	for (int j = 0; j < r; j++) {
		int in = r;	// the first pixel of this row that is all inside
		for (int i = r - 1; i >= 0; i--) {
			float cov = corner(i, j, r);
			if (cov <= 0)
				break;
			if (cov >= 1) {
				in = i;
				continue;
			}
			cov *= k;
			dot(fb, x + i, y + j, c, cov);
			dot(fb, x + w - 1 - i, y + j, c, cov);
			dot(fb, x + i, y + h - 1 - j, c, cov);
			dot(fb, x + w - 1 - i, y + h - 1 - j, c, cov);
		}
		if (a >= 32) {
			fill(x + in, y + j, w - 2 * in, 1, c);
			fill(x + in, y + h - 1 - j, w - 2 * in, 1, c);
		} else {
			tint(x + in, y + j, w - 2 * in, 1, c, a);
			tint(x + in, y + h - 1 - j, w - 2 * in, 1, c, a);
		}
	}
}

void d_round(int x, int y, int w, int h, int r, uint16_t c) { round_box(x, y, w, h, r, c, 32); }
void d_round_tint(int x, int y, int w, int h, int r, uint16_t c, int a) { round_box(x, y, w, h, r, c, a); }

void d_frame(int x, int y, int w, int h, int r, int t, uint16_t c)
{
	turn_box(&x, &y, &w, &h);
	if (x >= cx1 || y >= cy1 || x + w <= cx0 || y + h <= cy0)
		return;
	if (r < t)
		r = t;
	fill(x + r, y, w - 2 * r, t, c);
	fill(x + r, y + h - t, w - 2 * r, t, c);
	fill(x, y + r, t, h - 2 * r, c);
	fill(x + w - t, y + r, t, h - 2 * r, c);
	uint16_t *fb = hw_fb();
	for (int j = 0; j < r; j++)
		for (int i = 0; i < r; i++) {
			float cov = corner(i, j, r);
			if (i >= t && j >= t)
				cov -= corner(i - t, j - t, r - t);
			if (cov <= 0.02f)
				continue;
			dot(fb, x + i, y + j, c, cov);
			dot(fb, x + w - 1 - i, y + j, c, cov);
			dot(fb, x + i, y + h - 1 - j, c, cov);
			dot(fb, x + w - 1 - i, y + h - 1 - j, c, cov);
		}
}

// ---- Circles, lines, triangles ------------------------------------------------------------------------------------
// From (cx, cy), in pixels whose middles are at the half: what is between ri and ro away
static void annulus(float cx, float cy, float ri, float ro, uint16_t c)
{
	turn_at(&cx, &cy);
	uint16_t *fb = hw_fb();
	int y0 = under(cy - ro - 1), y1 = over(cy + ro + 1);
	if (y0 < cy0)
		y0 = cy0;
	if (y1 > cy1)
		y1 = cy1;
	for (int y = y0; y < y1; y++) {
		float dy = (float)y + 0.5f - cy, dy2 = dy * dy;
		float xo2 = (ro + 0.5f) * (ro + 0.5f) - dy2;
		if (xo2 <= 0)
			continue;
		float xo = sqrtf(xo2);
		float hole2 = ri > 0.5f ? (ri - 0.5f) * (ri - 0.5f) - dy2 : 0;
		float xh = hole2 > 0 ? sqrtf(hole2) : 0;	// nothing nearer the middle than this
		float so2 = (ro - 0.5f) * (ro - 0.5f) - dy2, si2 = (ri + 0.5f) * (ri + 0.5f) - dy2;
		float so = ro > 0.5f && so2 > 0 ? sqrtf(so2) : 0, si = ri > 0 && si2 > 0 ? sqrtf(si2) : 0;	// all of it from si to so
		for (int side = -1; side <= 1; side += 2) {
			int a = side < 0 ? under(cx - xo) : under(cx + xh);
			int b = side < 0 ? over(cx - xh) : over(cx + xo);
			if (xh == 0) {
				if (side > 0)
					break;
				b = over(cx + xo);
			}
			if (a < cx0)
				a = cx0;
			if (b > cx1)
				b = cx1;
			for (int x = a; x < b; x++) {
				float dx = (float)x + 0.5f - cx, ax = fabsf(dx);
				if (ax < so - 0.5f && ax > si + 0.5f) {	// a whole stretch at once
					float end = dx < 0 ? cx - si - 1.0f : cx + so - 1.0f;
					if (ri <= 0 || xh == 0) {
						if (si == 0)
							end = cx + so - 1.0f;
					}
					int e = (int)end;
					if (e > b)
						e = b;
					if (e > x) {
						span(fb + y * LCD_W + x, e - x, c);
						x = e - 1;
						continue;
					}
				}
				float d = sqrtf(dx * dx + dy2), cov = ro - d + 0.5f, in = d - ri + 0.5f;
				if (cov > 1)
					cov = 1;
				if (ri > 0 && in < cov)
					cov = in;
				dot(fb, x, y, c, cov);
			}
		}
	}
}

void d_disc(float cx, float cy, float r, uint16_t c) { annulus(cx, cy, 0, r, c); }
void d_ring(float cx, float cy, float r, float t, uint16_t c) { annulus(cx, cy, r - t > 0 ? r - t : 0, r, c); }

// A line's part that is on the screen, or within m of it: false when none is. Its ends can be anything at all (a target
// on the other side of the world, tens of millions of pixels away), so this is worked out in doubles, and what comes
// out is small. skipped: how much of the line was cut off before it
static bool clip_line(float *x0, float *y0, float *x1, float *y1, float m, double *skipped)
{
	double p[2] = { *x0, *y0 }, d[2] = { (double)*x1 - *x0, (double)*y1 - *y0 }, s = 0, e = 1;
	double lo[2] = { cx0 - m, cy0 - m }, hi[2] = { cx1 + m, cy1 + m };
	for (int k = 0; k < 2; k++) {
		if (!isfinite(p[k]) || !isfinite(d[k]))
			return false;
		if (d[k] == 0) {
			if (p[k] < lo[k] || p[k] > hi[k])
				return false;
			continue;
		}
		double t0 = (lo[k] - p[k]) / d[k], t1 = (hi[k] - p[k]) / d[k];
		s = fmax(s, fmin(t0, t1));
		e = fmin(e, fmax(t0, t1));
	}
	if (s >= e)
		return false;
	*x0 = (float)(p[0] + d[0] * s);
	*y0 = (float)(p[1] + d[1] * s);
	*x1 = (float)(p[0] + d[0] * e);
	*y1 = (float)(p[1] + d[1] * e);
	*skipped = s * sqrt(d[0] * d[0] + d[1] * d[1]);
	return true;
}

static void line(float x0, float y0, float x1, float y1, float w, uint16_t c)
{
	uint16_t *fb = hw_fb();
	double cut;
	if (!(fabsf(x0) < 3000 && fabsf(y0) < 3000 && fabsf(x1) < 3000 && fabsf(y1) < 3000) &&
	    !clip_line(&x0, &y0, &x1, &y1, w + 2, &cut))
		return;
	float dx = x1 - x0, dy = y1 - y0;
	bool steep = fabsf(dy) > fabsf(dx);
	if (steep) {	// along y: the same with the two swapped
		float t = x0;
		x0 = y0;
		y0 = t;
		t = x1;
		x1 = y1;
		y1 = t;
	}
	if (x0 > x1) {
		float t = x0;
		x0 = x1;
		x1 = t;
		t = y0;
		y0 = y1;
		y1 = t;
	}
	float len = x1 - x0, slope = len > 0.01f ? (y1 - y0) / len : 0;
	float half = w * 0.5f * sqrtf(1.0f + slope * slope);
	int lo = steep ? cy0 : cx0, hi = steep ? cy1 : cx1, olo = steep ? cx0 : cy0, ohi = steep ? cx1 : cy1;
	int a = under(x0), b = over(x1);
	if (a < lo)
		a = lo;
	if (b > hi)
		b = hi;
	for (int i = a; i < b; i++) {
		float along = 1.0f;	// the first and last pixels have only part of it
		if ((float)i < x0)
			along -= x0 - (float)i;
		if ((float)(i + 1) > x1)
			along -= (float)(i + 1) - x1;
		float m = y0 + ((float)i + 0.5f - x0) * slope, e0 = m - half, e1 = m + half;
		int j0 = under(e0), j1 = over(e1);
		if (j0 < olo)
			j0 = olo;
		if (j1 > ohi)
			j1 = ohi;
		for (int j = j0; j < j1; j++) {
			float cov = 1.0f;
			if ((float)j < e0)
				cov -= e0 - (float)j;
			if ((float)(j + 1) > e1)
				cov -= (float)(j + 1) - e1;
			cov *= along;
			if (cov > 0.98f)
				fb[steep ? i * LCD_W + j : j * LCD_W + i] = c;
			else
				dot(fb, steep ? j : i, steep ? i : j, c, cov);
		}
	}
}

void d_line(float x0, float y0, float x1, float y1, float w, uint16_t c)
{
	turn_at(&x0, &y0);
	turn_at(&x1, &y1);
	line(x0, y0, x1, y1, w, c);
}

void d_dash(float x0, float y0, float x1, float y1, float w, float on, float off, uint16_t c)
{
	turn_at(&x0, &y0);
	turn_at(&x1, &y1);
	double cut;
	if (on + off < 1 || !clip_line(&x0, &y0, &x1, &y1, w + 2, &cut))
		return;
	float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
	if (len < 1.0f)
		return;
	dx /= len;
	dy /= len;
	// from the dash the screen's edge is in the middle of: they stay where they are along the line as the map moves
	for (float t = -(float)fmod(cut, on + off); t < len; t += on + off) {
		float a = t > 0 ? t : 0, b = t + on < len ? t + on : len;
		if (b > a)
			line(x0 + dx * a, y0 + dy * a, x0 + dx * b, y0 + dy * b, w, c);
	}
}

void d_tri(float x0, float y0, float x1, float y1, float x2, float y2, uint16_t c)
{
	turn_at(&x0, &y0);
	turn_at(&x1, &y1);
	turn_at(&x2, &y2);
	uint16_t *fb = hw_fb();
	float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
	if (fabsf(area) < 0.5f)
		return;
	if (area < 0) {
		float t = x1;
		x1 = x2;
		x2 = t;
		t = y1;
		y1 = y2;
		y2 = t;
	}
	float px[3] = { x0, x1, x2 }, py[3] = { y0, y1, y2 }, ex[3], ey[3];
	for (int k = 0; k < 3; k++) {	// each side as how far inside of it a point is
		float dx = px[(k + 1) % 3] - px[k], dy = py[(k + 1) % 3] - py[k], n = sqrtf(dx * dx + dy * dy);
		ex[k] = -dy / n;
		ey[k] = dx / n;
	}
	float minx = fminf(x0, fminf(x1, x2)), maxx = fmaxf(x0, fmaxf(x1, x2));
	float miny = fminf(y0, fminf(y1, y2)), maxy = fmaxf(y0, fmaxf(y1, y2));
	int ax = under(minx), bx = over(maxx), ay = under(miny), by = over(maxy);
	if (ax < cx0)
		ax = cx0;
	if (bx > cx1)
		bx = cx1;
	if (ay < cy0)
		ay = cy0;
	if (by > cy1)
		by = cy1;
	for (int y = ay; y < by; y++)
		for (int x = ax; x < bx; x++) {
			float cov = 1.0f;
			for (int k = 0; k < 3; k++) {
				float d = ((float)x + 0.5f - px[k]) * ex[k] + ((float)y + 0.5f - py[k]) * ey[k] + 0.5f;
				if (d < cov)
					cov = d;
			}
			dot(fb, x, y, c, cov);
		}
}

// ---- Letters and icons --------------------------------------------------------------------------------------------
// 4 bits a pixel, the left one in the high half, each row starting on a byte
static inline void ink(uint16_t *p, unsigned v, uint16_t c)	// v: fifteenths of a dot
{
	if (v)
		*p = v == 15 ? c : mix(*p, c, (v * 34u + 8u) >> 4);
}
static void bitmap4(const uint8_t *bits, int x, int y, int w, int h, uint16_t c)
{
	int stride = (w + 1) / 2, i0 = x < lx0 ? lx0 - x : 0, i1 = x + w > lx1 ? lx1 - x : w;
	int j0 = y < ly0 ? ly0 - y : 0, j1 = y + h > ly1 ? ly1 - y : h;
	if (i0 >= i1)
		return;
	uint16_t *fb = hw_fb() + first;
	const int right = stepx;
	for (int j = j0; j < j1; j++) {
		const uint8_t *b = bits + j * stride + (i0 >> 1);
		uint16_t *p = fb + (y + j) * stepy + (x + i0) * right;
		int n = i1 - i0;
		if (i0 & 1) {
			ink(p, *b++ & 15u, c);
			p += right;
			n--;
		}
		for (; n > 1; n -= 2, p += 2 * right) {
			const unsigned v = *b++;
			if (!v)
				continue;
			if (v == 255) {
				p[0] = c;
				p[right] = c;
				continue;
			}
			ink(p, v >> 4, c);
			ink(p + right, v & 15u, c);
		}
		if (n)
			ink(p, *b >> 4, c);
	}
}

void d_icon(int icon, int size, int x, int y, uint16_t c)
{
	if (icon < 0 || icon >= IC_COUNT)
		return;
	const uint32_t *off = size >= 64 ? icon64_off : size >= 48 ? icon48_off : icon32_off;
	size = size >= 64 ? 64 : size >= 48 ? 48 : 32;
	bitmap4(icon_bits + off[icon], x, y, size, size, c);
}

void d_image(int x, int y, int w, int h, const uint16_t *px, int stride)
{
	int x0 = x < lx0 ? lx0 : x, x1 = x + w > lx1 ? lx1 : x + w, y0 = y < ly0 ? ly0 : y, y1 = y + h > ly1 ? ly1 : y + h;
	if (x0 >= x1)
		return;
	uint16_t *fb = hw_fb() + first;
	for (int j = y0; j < y1; j++) {
		const uint16_t *q = px + (j - y) * stride + (x0 - x);
		uint16_t *p = fb + j * stepy + x0 * stepx;
		if (d_way == D_UP)
			memcpy(p, q, (size_t)(x1 - x0) * sizeof(uint16_t));
		else
			for (int i = x0; i < x1; i++, p += stepx)
				*p = *q++;
	}
}

int d_text(const font_t *f, int x, int y, const char *s, uint16_t c)
{
	if (y >= ly1 || y + f->line <= ly0)
		return x + d_textw(f, s);
	for (; *s; s++) {
		const tglyph_t *g = &f->g[(uint8_t)*s];
		if (g->w && x + g->x < lx1 && x + g->x + g->w > lx0)
			bitmap4(f->bits + g->off, x + g->x, y + g->y, g->w, g->h, c);
		x += g->adv;
	}
	return x;
}

int d_textw(const font_t *f, const char *s)
{
	int w = 0;
	for (; *s; s++)
		w += f->g[(uint8_t)*s].adv;
	return w;
}

int d_text_c(const font_t *f, int cx, int y, const char *s, uint16_t c)
{
	return d_text(f, cx - d_textw(f, s) / 2, y, s, c);
}
int d_text_r(const font_t *f, int right, int y, const char *s, uint16_t c)
{
	return d_text(f, right - d_textw(f, s), y, s, c);
}

#ifndef ESP_PLATFORM
void (*d_cut_short)(const char *s);
#endif
int d_text_fit(const font_t *f, int x, int y, int w, const char *s, uint16_t c)
{
	if (d_textw(f, s) <= w)
		return d_text(f, x, y, s, c);
#ifndef ESP_PLATFORM
	if (d_cut_short && y < ly1 && y + f->line > ly0)
		d_cut_short(s);
#endif
	int dots = f->g[(uint8_t)T_ELL[0]].adv, at = 0;
	char b[160];
	unsigned n = 0;
	for (; s[n] && n < sizeof(b) - 2; n++) {
		int a = f->g[(uint8_t)s[n]].adv;
		if (at + a + dots > w)
			break;
		b[n] = s[n];
		at += a;
	}
	while (n && b[n - 1] == ' ')
		n--;
	b[n++] = T_ELL[0];
	b[n] = 0;
	return d_text(f, x, y, b, c);
}

int d_wrap(const font_t *f, int x, int y, int w, const char *s, uint16_t c, int lines, bool center, bool draw)
{
	int n = 0, y0 = y;
	while (*s && (!lines || n < lines)) {
		// as many whole words as go on the line; a word wider than the line is cut where it has to be
		int at = 0, len = 0, brk = -1;
		while (s[len] && s[len] != '\n') {
			int a = f->g[(uint8_t)s[len]].adv;
			if (at + a > w && len > 0)
				break;
			if (s[len] == ' ')
				brk = len;
			at += a;
			len++;
		}
		int next = len;
		if (s[len] == '\n') {
			next = len + 1;
		} else if (s[len] && s[len] == ' ') {
			next = len + 1;
		} else if (s[len] && brk > 0) {
			len = brk;
			next = brk + 1;
		}
		char b[200];
		int k = len < (int)sizeof(b) - 1 ? len : (int)sizeof(b) - 1;
		memcpy(b, s, (size_t)k);
		b[k] = 0;
		if (draw) {
			if (lines && n == lines - 1 && s[next]) {	// there is more than fits: the last line says so
				char rest[200];
				strncpy(rest, s, sizeof(rest) - 1);
				rest[sizeof(rest) - 1] = 0;
				for (char *p = rest; *p; p++)
					if (*p == '\n')
						*p = ' ';
				d_text_fit(f, x, y, w, rest, c);
			} else {
				d_text(f, center ? x + (w - d_textw(f, b)) / 2 : x, y, b, c);
			}
		}
		y += f->line;
		n++;
		s += next;
	}
	return y - y0;
}

// A letter grown by GLOW pixels all round, with a smooth edge, 4 bits a pixel as the letters are. Made the first time
// it is wanted, and kept: NULL when there is no memory for it
#define GLOW 3
#define GLOW_FONTS 3
static const uint8_t *glow(const font_t *f, uint8_t ch)
{
	static EXT_BSS struct { const font_t *f; uint8_t *of[256]; } have[GLOW_FONTS];
	// how much of a pixel this far off, across and down, the light of one reaches: 2.6 pixels, in sixteenths
	static const uint8_t reach[GLOW + 1][GLOW + 1] = {
		{ 16, 16, 16, 2 }, { 16, 16, 14, 0 }, { 16, 14, 4, 0 }, { 2, 0, 0, 0 } };
	const tglyph_t *g = &f->g[ch];
	int k = 0;
	while (k < GLOW_FONTS && have[k].f && have[k].f != f)
		k++;
	if (k == GLOW_FONTS || !g->w)
		return NULL;
	have[k].f = f;
	if (have[k].of[ch])
		return have[k].of[ch];
	int w = g->w + 2 * GLOW, h = g->h + 2 * GLOW, stride = (w + 1) / 2, from = (g->w + 1) / 2;
#ifdef ESP_PLATFORM
	uint8_t *o = heap_caps_calloc((size_t)(stride * h), 1, MALLOC_CAP_SPIRAM);
#else
	uint8_t *o = calloc((size_t)(stride * h), 1);
#endif
	if (!o)
		return NULL;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			unsigned best = 0;
			for (int dy = -GLOW; dy <= GLOW; dy++)
				for (int dx = -GLOW; dx <= GLOW; dx++) {
					int i = x - GLOW + dx, j = y - GLOW + dy;
					unsigned r = reach[dy < 0 ? -dy : dy][dx < 0 ? -dx : dx];
					if (!r || i < 0 || j < 0 || i >= g->w || j >= g->h)
						continue;
					uint8_t b = f->bits[g->off + (uint32_t)(j * from + (i >> 1))];
					unsigned v = (i & 1 ? b & 15u : b >> 4) * r / 16;
					best = v > best ? v : best;
				}
			o[y * stride + (x >> 1)] |= (uint8_t)(x & 1 ? best : best << 4);
		}
	have[k].of[ch] = o;
	return o;
}

void d_glow(const font_t *f, int x, int y, const char *s, uint16_t c)
{
	if (y - GLOW >= ly1 || y + f->line + GLOW <= ly0)
		return;
	for (; *s; s++) {
		const tglyph_t *g = &f->g[(uint8_t)*s];
		int gx = x + g->x - GLOW, w = g->w + 2 * GLOW;
		const uint8_t *bits = g->w && gx < lx1 && gx + w > lx0 ? glow(f, (uint8_t)*s) : NULL;
		if (bits)
			bitmap4(bits, gx, y + g->y - GLOW, w, g->h + 2 * GLOW, c);
		x += g->adv;
	}
}

void d_plate(const font_t *f, int x, int cy, const char *s, uint16_t c, uint16_t plate)
{
	int w = d_textw(f, s), h = f->cap + 14;
	d_round_tint(x, cy - h / 2, w + 14, h, 6, plate, 28);
	d_text(f, x + 7, cy - h / 2 + 7 - (f->ascent - f->cap), s, c);
}

void d_letters(uint8_t *rgb, int w, int h, const font_t *f, int x, int y, const char *s, uint8_t shade)
{
	for (; *s; s++) {
		const tglyph_t *g = &f->g[(uint8_t)*s];
		int gx = x + g->x, gy = y + g->y;
		for (int j = 0; j < g->h; j++) {
			const uint8_t *b = f->bits + g->off + (size_t)j * (size_t)((g->w + 1) / 2);
			if (gy + j < 0 || gy + j >= h)
				continue;
			for (int i = 0; i < g->w; i++) {
				int v = i & 1 ? b[i >> 1] & 15 : b[i >> 1] >> 4;
				if (!v || gx + i < 0 || gx + i >= w)
					continue;
				uint8_t *p = rgb + ((size_t)(gy + j) * (size_t)w + (size_t)(gx + i)) * 3;
				for (int k = 0; k < 3; k++)
					p[k] = (uint8_t)((p[k] * (15 - v) + shade * v + 7) / 15);
			}
		}
		x += g->adv;
	}
}

// What came from elsewhere in the screens' letters: UTF-8 when it is that, else Latin-1
void d_from_utf8(char *out, size_t max, const uint8_t *t, int n)
{
	static const struct { uint16_t u; uint8_t c; } more[] = {
		{ 0x101, 0x80 }, { 0x113, 0x81 }, { 0x12B, 0x82 }, { 0x14D, 0x83 }, { 0x16B, 0x84 }, { 0x100, 0x85 }, { 0x112, 0x86 }, { 0x12A, 0x87 },
		{ 0x14C, 0x88 }, { 0x16A, 0x89 }, { 0x2018, '\'' }, { 0x2019, '\'' }, { 0x201C, '"' }, { 0x201D, '"' }, { 0x2013, '-' }, { 0x2014, '-' },
		{ 0x2010, '-' }, { 0x2011, '-' }, { 0x2022, '\xB7' }, { 0x2002, ' ' }, { 0x2003, ' ' }, { 0x2009, ' ' }, { 0x202F, ' ' },
	};
	bool utf = true;
	for (int i = 0; i < n && utf; i++) {
		const int k = t[i] < 0x80 ? 0 : t[i] >= 0xF0 ? 3 : t[i] >= 0xE0 ? 2 : t[i] >= 0xC2 ? 1 : -1;
		utf = k >= 0 && i + k < n;
		for (int j = 0; j < k && utf; j++)
			utf = (t[++i] & 0xC0) == 0x80;
	}
	size_t at = 0;
	for (int i = 0; i < n && at + 1 < max; i++) {
		uint32_t u = t[i];		// (what only joins others, or colors one, isn't shown; the dots of what goes on are three)
		const int k = !utf || u < 0x80 ? 0 : u >= 0xF0 ? 3 : u >= 0xE0 ? 2 : 1;
		if (k)
			u &= 0x3Fu >> k;
		for (int j = 0; j < k; j++)
			u = u << 6 | (t[++i] & 0x3Fu);
		if (u == 0x2026 && at + 3 < max) {
			memcpy(out + at, "...", 3);
			at += 3;
			continue;
		}
		if ((u >= 0x200B && u <= 0x200F) || u == 0x2060 || (u >= 0xFE00 && u <= 0xFE0F) || u == 0xFEFF || (u >= 0x1F3FB && u <= 0x1F3FF))
			continue;
		char c = '?';
		if (u == '\n' || (u >= 0x20 && u < 0x7F) || (u >= 0xA0 && u <= 0xFF))
			c = (char)u;
		else if (u == '\t')
			c = ' ';
		else if (u < 0x20 || u == 0x7F)
			continue;
		for (size_t m = 0; u > 0xFF && m < sizeof(more) / sizeof(more[0]); m++)
			if (more[m].u == u)
				c = (char)more[m].c;
		out[at++] = c;
	}
	out[at] = 0;
}

size_t d_to_utf8(char *out, size_t max, const char *t)
{
	static const uint16_t bar[10] = { 0x101, 0x113, 0x12B, 0x14D, 0x16B, 0x100, 0x112, 0x12A, 0x14C, 0x16A };
	static const char sign[7] = "-'.^v-";	// 0x8A to 0x8F: the screens' own signs, as near as plain letters come
	size_t n = 0;
	for (; *t; t++) {
		const uint8_t c = (uint8_t)*t;
		const uint16_t u = c >= 0x80 && c < 0x8A ? bar[c - 0x80] : c >= 0x8A && c < 0x90 ? (uint8_t)sign[c - 0x8A] : c;
		if (n + (u >= 0x80 ? 2 : 1) >= max)
			break;
		if (u >= 0x80) {
			out[n++] = (char)(0xC0 | u >> 6);
			out[n++] = (char)(0x80 | (u & 0x3F));
		} else {
			out[n++] = (char)u;
		}
	}
	out[n] = 0;
	return n;
}
