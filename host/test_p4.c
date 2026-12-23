// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The T-Display P4's own arithmetic: the compass, the magnetic model, the keyer, the QR code
#include "p4/compass.h"
#include "p4/keyer.h"
#include "p4/qr.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// ---- The compass --------------------------------------------------------------------------------------------------
// A radio turned to heading h, its top tipped up by p, then rolled by r (degrees), in New Zealand's field
static void held(float h, float p, float r, const float off[3], float a[3], float m[3])
{
	h *= 0.0174533f;
	p *= 0.0174533f;
	r *= 0.0174533f;
	float ch = cosf(h), sh = sinf(h), cp = cosf(p), sp = sinf(p), cr = cosf(r), sr = sinf(r);
	float x[3] = { ch * cp, sh * cp, sp }, y0[3] = { sh, -ch, 0 }, z0[3] = { -ch * sp, -sh * sp, cp }, y[3], z[3];
	for (int i = 0; i < 3; i++) {
		y[i] = y0[i] * cr + z0[i] * sr;
		z[i] = z0[i] * cr - y0[i] * sr;
	}
	static const float field[3] = { 25, 0, 49 };	// north, east, up
	const float *ax[3] = { x, y, z };
	for (int i = 0; i < 3; i++) {
		a[i] = ax[i][2];
		m[i] = ax[i][0] * field[0] + ax[i][1] * field[1] + ax[i][2] * field[2] + off[i];
	}
}

static float apart(float a, float b)
{
	float d = fmodf(fabsf(a - b), 360.0f);
	return d > 180 ? 360 - d : d;
}

static void test_compass(void)
{
	static const float none[3] = { 0, 0, 0 }, off[3] = { 21.5f, -48, 9 };
	float a[3], m[3], d;
	int face = 0;
	// level, tipped any way up to upright and past it, and leaned to either side: the way it is held stays the same
	for (int h = 0; h < 360; h += 15)
		for (int p = 0; p <= 115; p += 5) {
			held((float)h, (float)p, 0, off, a, m);
			CHECK(compass_deg(a, m, off, &face, &d) && apart(d, (float)h) < 0.5f);
		}
	for (int h = 0; h < 360; h += 30)
		for (int r = -45; r <= 45; r += 15) {
			held((float)h, 20, (float)r, none, a, m);
			CHECK(compass_deg(a, m, none, &face, &d) && apart(d, (float)h) < 0.5f);
		}
	float nothing[3] = { 0, 0, 0 };
	held(10, 0, 0, none, a, m);
	CHECK(!compass_deg(nothing, m, none, &face, &d));
	CHECK(!compass_deg(a, nothing, none, &face, &d));

	// the calibration finds what the board adds, from readings with some noise on them
	compass_cal_t c;
	float o[3];
	srand(7);
	compass_cal_start(&c);
	int n = 0;
	for (; n < 3000 && !compass_cal_done(&c, o); n++) {
		held((float)(rand() % 360), (float)(rand() % 180 - 90), (float)(rand() % 360), off, a, m);
		for (int i = 0; i < 3; i++)
			m[i] += (float)(rand() % 100 - 50) * 0.01f;
		compass_cal_add(&c, m);
	}
	CHECK(n < 1000);
	for (int i = 0; i < 3; i++)
		CHECK(fabsf(o[i] - off[i]) < 0.4f);
	// lying on the table and only turned round: not enough to say
	compass_cal_start(&c);
	for (int i = 0; i < 2000; i++) {
		held((float)(i % 360), 0, 0, off, a, m);
		compass_cal_add(&c, m);
	}
	CHECK(!compass_cal_done(&c, o));
	// readings all over the place (beside a motor): no
	compass_cal_start(&c);
	for (int i = 0; i < 3000; i++) {
		for (int k = 0; k < 3; k++)
			m[k] = (float)(rand() % 160 - 80);
		compass_cal_add(&c, m);
	}
	CHECK(!compass_cal_done(&c, o));

	// The magnetic model, against pygeomag 1.1.0's own reading of WMM2025.COF
	static const struct { double lat, lon, year, east; } w[] = {
		{ -37.79, 175.28, 2026.97, 20.993 }, { -36.85, 174.76, 2026.97, 20.347 }, { -41.29, 174.78, 2026.97, 23.307 },
		{ -43.53, 172.63, 2026.97, 24.731 }, { -45.87, 170.5, 2026.97, 26.417 },
			{ 56.63079814762884, 176.33016537176928, 2025.4425904655486, -0.366 } };
	for (unsigned i = 0; i < sizeof(w) / sizeof(w[0]); i++) {
		float e = wmm_declination((int32_t)lround(w[i].lat * 1e7), (int32_t)lround(w[i].lon * 1e7),
					  (uint32_t)((w[i].year - 2000.0) * 31557600.0));
		CHECK(fabs(e - w[i].east) < 0.01);
	}
}

// ---- The keyer ----------------------------------------------------------------------------------------------------
// The paddles as a string, a character every 20 ms (a dot at 60 wpm is 20 ms; here 12 wpm, 100 ms): '.' the dot paddle,
// '-' the dash one, '=' both, ' ' neither. Out come the marks made, as dots and dashes
static const char *keyed(bool b, const char *pads)
{
	static char out[64];
	keyer_t k = { 0 };
	int n = 0;
	uint32_t t = 1000, up = 0, down = 0;
	bool was = false;
	size_t len = strlen(pads);
	for (size_t i = 0; i < len * 5 + 400; i++, t += 4) {
		char c = i / 5 < len ? pads[i / 5] : ' ';
		bool on = keyer_step(&k, b, c == '.' || c == '=', c == '-' || c == '=', t, 12);
		if (on && !was) {
			if (n)
				CHECK(t - up >= 96 && (n < 1 || t - up >= 96));	// a dot's gap at least
			down = t;
		}
		if (!on && was) {
			uint32_t ms = t - down;
			CHECK((ms >= 92 && ms <= 108) || (ms >= 292 && ms <= 308));
			out[n++] = ms > 200 ? '-' : '.';
			up = t;
		}
		was = on;
	}
	CHECK(!was);
	out[n] = 0;
	return out;
}

static void test_keyer(void)
{
	CHECK(!strcmp(keyed(false, "."), "."));
	CHECK(!strcmp(keyed(false, "-"), "-"));
	CHECK(!strcmp(keyed(false, "............................."), "..."));	// held for 580 ms: three dots and their gaps
	CHECK(!strcmp(keyed(false, "--------------------------------"), "--"));
	// C: a squeeze, the dash first, let go in the last dot's middle
	CHECK(!strcmp(keyed(false, "-==================================================     "), "-.-."));
	// the same squeeze let go during the second dash: mode A stops at it, mode B adds the dot
	CHECK(!strcmp(keyed(false, "-====================================="), "-.-"));
	CHECK(!strcmp(keyed(true, "-====================================="), "-.-."));
	// the other paddle touched and let go while a dash is being made is remembered, in both
	CHECK(!strcmp(keyed(false, "-----..   "), "-."));
	CHECK(!strcmp(keyed(true, "-----..   "), "-."));
	// A: dot then dash, rolled from one paddle to the other
	CHECK(!strcmp(keyed(false, "..=-------    "), ".-"));
	CHECK(!strcmp(keyed(false, ""), ""));
}

// ---- The QR code: read back with the mask and the correction codewords checked ------------------------------------
static uint8_t gm(uint8_t a, uint8_t b)
{
	unsigned r = 0;
	for (int i = 7; i >= 0; i--)
		r = (r << 1 ^ (r >> 7) * 0x11D) ^ (b >> i & 1) * a;
	return (uint8_t)r;
}

static bool not_data(int x, int y)
{
	bool finder = (y < 9 && (x < 9 || x > 24)) || (x < 9 && y > 24);
	return finder || x == 6 || y == 6 || (x >= 24 && x <= 28 && y >= 24 && y <= 28);
}

static bool read_back(uint8_t m[QR_N][QR_N], char *text)
{
	unsigned f = 0;			// the format, along the top left finder, the first bit first
	static const int fx[15] = { 0, 1, 2, 3, 4, 5, 7, 8, 8, 8, 8, 8, 8, 8, 8 },
		fy[15] = { 8, 8, 8, 8, 8, 8, 8, 8, 7, 5, 4, 3, 2, 1, 0 };
	for (int i = 0; i < 15; i++)
		f = f << 1 | m[fy[i]][fx[i]];
	f ^= 0x5412;
	unsigned r = f;
	for (int i = 14; i >= 10; i--)
		if (r >> i & 1)
			r ^= 0x537u << (i - 10);
	if (r || f >> 13 != 1)		// not a codeword, or not level L
		return false;
	int k = f >> 10 & 7, bit = 0;
	uint8_t cw[101] = { 0 };
	bool up = true;
	for (int right = 32; right > 0; right -= 2, up = !up) {
		if (right == 6)
			right = 5;
		for (int i = 0; i < 33; i++)
			for (int j = 0; j < 2; j++) {
				int x = right - j, y = up ? 32 - i : i;
				if (not_data(x, y))
					continue;
				bool inv;
				switch (k) {
				case 0: inv = (y + x) % 2 == 0; break;
				case 1: inv = y % 2 == 0; break;
				case 2: inv = x % 3 == 0; break;
				case 3: inv = (y + x) % 3 == 0; break;
				case 4: inv = (y / 2 + x / 3) % 2 == 0; break;
				case 5: inv = (y * x) % 2 + (y * x) % 3 == 0; break;
				case 6: inv = ((y * x) % 2 + (y * x) % 3) % 2 == 0; break;
				default: inv = ((y + x) % 2 + (y * x) % 3) % 2 == 0; break;
				}
				cw[bit >> 3] |= (uint8_t)((m[y][x] ^ inv) << (7 - (bit & 7)));
				bit++;
			}
	}
	if (bit != 807)
		return false;
	uint8_t root = 1;
	for (int i = 0; i < 20; i++, root = gm(root, 2)) {	// no mistakes: the polynomial is nothing at each root
		uint8_t s = 0;
		for (int j = 0; j < 100; j++)
			s = gm(s, root) ^ cw[j];
		if (s)
			return false;
	}
	if (cw[0] >> 4 != 4)
		return false;
	int n = (cw[0] & 15) << 4 | cw[1] >> 4;
	for (int i = 0; i < n; i++)
		text[i] = (char)(cw[1 + i] << 4 | cw[2 + i] >> 4);
	text[n] = 0;
	return true;
}

static void test_qr(void)
{
	static uint8_t m[QR_N][QR_N];
	char back[128], t[QR_MAX + 2];
	CHECK(qr_make("WIFI:T:WPA;S:Tropo-ZL0TST;P:12345678;;", m) && read_back(m, back) &&
	      !strcmp(back, "WIFI:T:WPA;S:Tropo-ZL0TST;P:12345678;;"));
	for (int n = 0; n <= QR_MAX; n++) {
		for (int i = 0; i < n; i++)
			t[i] = (char)(33 + rand() % 94);
		t[n] = 0;
		CHECK(qr_make(t, m) && read_back(m, back) && !strcmp(back, t));
	}
	memset(t, 'x', sizeof(t) - 1);
	t[QR_MAX + 1] = 0;
	CHECK(!qr_make(t, m));
}

int main(void)
{
	test_compass();
	test_keyer();
	test_qr();
	printf("T-Display P4: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
