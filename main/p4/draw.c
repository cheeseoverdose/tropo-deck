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

// ---- The clip box -------------------------------------------------------------------------------------------------
static int cx0, cy0, cx1 = LCD_W, cy1 = LCD_H;

void d_clip(int x, int y, int w, int h)
{
	cx0 = x < 0 ? 0 : x;
	cy0 = y < 0 ? 0 : y;
	cx1 = x + w > LCD_W ? LCD_W : x + w;
	cy1 = y + h > LCD_H ? LCD_H : y + h;
}

void d_noclip(void)
{
	cx0 = cy0 = 0;
	cx1 = LCD_W;
	cy1 = LCD_H;
}

void d_clip_get(int *x, int *y, int *w, int *h)
{
	*x = cx0;
	*y = cy0;
	*w = cx1 - cx0;
	*h = cy1 - cy0;
}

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

void d_fill(int x, int y, int w, int h, uint16_t c)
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

void d_tint(int x, int y, int w, int h, uint16_t c, int a)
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

void d_redden(int x, int y, int w, int h, int what)
{
	static uint16_t red[3][64];	// for each brightness
	if (!red[RED_PAPER][0])
		for (int i = 0; i < 64; i++) {
			red[RED_PHOTO][i] = RGB(2 + i * 122 / 63, i * i * 34 / 3969, i * i * 24 / 3969);
			red[RED_DARK][i] = red[RED_PAPER][63 - i] = RGB(5 + i * 222 / 63, i * i * 88 / 3969, i * i * 66 / 3969);
		}
	const uint16_t *to = red[what];
	int x1 = x + w > cx1 ? cx1 : x + w, y1 = y + h > cy1 ? cy1 : y + h;
	uint16_t *fb = hw_fb();
	for (y = y < cy0 ? cy0 : y; y < y1; y++) {
		uint16_t *p = fb + y * LCD_W;
		for (int i = x < cx0 ? cx0 : x; i < x1; i++) {
			uint32_t c = p[i], l = ((c >> 11) * 10u + (c >> 5 & 63u) * 9u + (c & 31u) * 4u) >> 4;
			p[i] = to[l > 63 ? 63 : l];
		}
	}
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
	if (r > w / 2)
		r = w / 2;
	if (r > h / 2)
		r = h / 2;
	if (a >= 32) {
		d_fill(x, y + r, w, h - 2 * r, c);
	} else {
		d_tint(x, y + r, w, h - 2 * r, c, a);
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
			d_fill(x + in, y + j, w - 2 * in, 1, c);
			d_fill(x + in, y + h - 1 - j, w - 2 * in, 1, c);
		} else {
			d_tint(x + in, y + j, w - 2 * in, 1, c, a);
			d_tint(x + in, y + h - 1 - j, w - 2 * in, 1, c, a);
		}
	}
}

void d_round(int x, int y, int w, int h, int r, uint16_t c) { round_box(x, y, w, h, r, c, 32); }
void d_round_tint(int x, int y, int w, int h, int r, uint16_t c, int a) { round_box(x, y, w, h, r, c, a); }

void d_frame(int x, int y, int w, int h, int r, int t, uint16_t c)
{
	if (r < t)
		r = t;
	d_fill(x + r, y, w - 2 * r, t, c);
	d_fill(x + r, y + h - t, w - 2 * r, t, c);
	d_fill(x, y + r, t, h - 2 * r, c);
	d_fill(x + w - t, y + r, t, h - 2 * r, c);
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
	uint16_t *fb = hw_fb();
	int y0 = (int)floorf(cy - ro - 1), y1 = (int)ceilf(cy + ro + 1);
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
			int a = side < 0 ? (int)floorf(cx - xo) : (int)floorf(cx + xh);
			int b = side < 0 ? (int)ceilf(cx - xh) : (int)ceilf(cx + xo);
			if (xh == 0) {
				if (side > 0)
					break;
				b = (int)ceilf(cx + xo);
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

void d_line(float x0, float y0, float x1, float y1, float w, uint16_t c)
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
	int a = (int)floorf(x0), b = (int)ceilf(x1);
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
		int j0 = (int)floorf(e0), j1 = (int)ceilf(e1);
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

void d_dash(float x0, float y0, float x1, float y1, float w, float on, float off, uint16_t c)
{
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
			d_line(x0 + dx * a, y0 + dy * a, x0 + dx * b, y0 + dy * b, w, c);
	}
}

void d_tri(float x0, float y0, float x1, float y1, float x2, float y2, uint16_t c)
{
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
	int ax = (int)floorf(minx), bx = (int)ceilf(maxx), ay = (int)floorf(miny), by = (int)ceilf(maxy);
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
static void bitmap4(const uint8_t *bits, int x, int y, int w, int h, uint16_t c)
{
	int stride = (w + 1) / 2, i0 = x < cx0 ? cx0 - x : 0, i1 = x + w > cx1 ? cx1 - x : w;
	int j0 = y < cy0 ? cy0 - y : 0, j1 = y + h > cy1 ? cy1 - y : h;
	if (i0 >= i1)
		return;
	uint16_t *fb = hw_fb();
	for (int j = j0; j < j1; j++) {
		const uint8_t *b = bits + j * stride;
		uint16_t *p = fb + (y + j) * LCD_W + x;
		for (int i = i0; i < i1; i++) {
			unsigned v = i & 1 ? b[i >> 1] & 15u : b[i >> 1] >> 4;
			if (!v)
				continue;
			p[i] = v == 15 ? c : mix(p[i], c, (v * 34u + 8u) >> 4);
		}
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
	int x0 = x < cx0 ? cx0 : x, x1 = x + w > cx1 ? cx1 : x + w, y0 = y < cy0 ? cy0 : y, y1 = y + h > cy1 ? cy1 : y + h;
	if (x0 >= x1)
		return;
	uint16_t *fb = hw_fb();
	for (int j = y0; j < y1; j++)
		memcpy(fb + j * LCD_W + x0, px + (j - y) * stride + (x0 - x), (size_t)(x1 - x0) * sizeof(uint16_t));
}

int d_text(const font_t *f, int x, int y, const char *s, uint16_t c)
{
	if (y >= cy1 || y + f->line <= cy0)
		return x + d_textw(f, s);
	for (; *s; s++) {
		const tglyph_t *g = &f->g[(uint8_t)*s];
		if (g->w && x + g->x < cx1 && x + g->x + g->w > cx0)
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

int d_text_fit(const font_t *f, int x, int y, int w, const char *s, uint16_t c)
{
	if (d_textw(f, s) <= w)
		return d_text(f, x, y, s, c);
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
	if (y - GLOW >= cy1 || y + f->line + GLOW <= cy0)
		return;
	for (; *s; s++) {
		const tglyph_t *g = &f->g[(uint8_t)*s];
		int gx = x + g->x - GLOW, w = g->w + 2 * GLOW;
		const uint8_t *bits = g->w && gx < cx1 && gx + w > cx0 ? glow(f, (uint8_t)*s) : NULL;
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
