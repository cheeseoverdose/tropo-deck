// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The 3D sea floor's files on the card and the quick ways it draws, without its page (the P4 simulator has that): a square comes back as
// it was packed, whatever is wrong with it; a card with parts of the map missing or damaged; positions there and back; and a small
// picture made large in parts is the same as in one go.
#include "dm32.h"
#include "p4/relief.h"
#include "p4/rows.h"
#include "p4/sea3d.h"
#include "p4/squares.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// What the screens' toolkit under the page asks of the radio
static uint16_t frame[LCD_W * LCD_H];
uint16_t *hw_fb(void) { return frame; }
uint16_t *hw_frame(void) { return frame; }
bool hw_frame_keeps(void) { return false; }
void hw_flush(void) {}
uint32_t hw_ms(void) { return 1000; }
int hw_button(void) { return HW_BTN_NONE; }
bool hw_button_down(void) { return false; }
void hw_buzz(int ms) { (void)ms; }
void hw_backlight(uint8_t l) { (void)l; }
bool hw_screen_on(bool on) { (void)on; return true; }
uint8_t p4_backlight_level(void) { return 8; }
void app_tab_badges(int n[TAB_N]) { (void)n; }
void app_status_bar(void) {}
bool hw_touch_next(hw_touch_t *t) { (void)t; return false; }
bool hw_key_next(hw_key_t *k) { (void)k; return false; }
bool hw_kb_there(void) { return false; }
const dm_pt_t *map_day(int *n) { return *n = 0, NULL; }

int deep_card(const char *root);
float deep_card_ground(float x, float y);
static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
static unsigned seed = 7;
static unsigned rnd(unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

#define ROOT "/tmp/deep-test"
static uint8_t *slurp(const char *name, size_t *n)
{
	char p[200];
	snprintf(p, sizeof(p), ROOT "/maps/sea3d/%s", name);
	FILE *f = fopen(p, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	*n = (size_t)ftell(f);
	rewind(f);
	uint8_t *b = malloc(*n + 1);
	if (fread(b, 1, *n, f) != *n)
		*n = 0;
	fclose(f);
	return b;
}
static void spew(const char *name, const uint8_t *b, size_t n)
{
	char p[200];
	snprintf(p, sizeof(p), ROOT "/maps/sea3d/%s", name);
	FILE *f = fopen(p, "wb");
	fwrite(b, 1, n, f);
	fclose(f);
}

static void test_card(void)
{
	static rl_square_t q, again;
	static uint8_t from[RL_W * RL_W];
	int n = deep_card(ROOT);
	CHECK(n > 300);
	CHECK(sqs_look(ROOT) && sqs_open() && sqs_count() == n && !strcmp(sqs_info(), "Made-up island 2026-12-27"));
	float cx, cy;
	sqs_corner(&cx, &cy);
	CHECK(cx == -155372.0f && cy == -105832.0f);
	int l, i, j, last = -1, seen[RL_TOP + 1] = { 0 };
	for (int k = 0; k < sqs_count(); k++) {		// every one of them, and the ground in it where the test map has it
		sqs_key(k, &l, &i, &j);
		CHECK(l >= last && l <= RL_TOP && sqs_has(l, i, j));
		last = l;
		seen[l]++;
		if (sqs_read(l, i, j, &q, from) != 1) {
			CHECK(!"a square can't be read");
			continue;
		}
		const float cell = (float)(1 << l);
		int wrong = 0;
		for (int t = 0; t < 60; t++) {
			const int x = (int)rnd(RL_W), y = (int)rnd(RL_W);
			const uint32_t v = q.px[y * RL_W + x];
			if (!(v & RL_ANY))
				continue;
			const float X = cx + ((float)i * RL_SIDE + (float)x) * cell, Y = cy + ((float)(j + 1) * RL_SIDE - (float)y) * cell, h = deep_card_ground(X, Y);
			wrong += fabsf(rl_metres((int32_t)(v >> 16)) - h) > (h < -273 ? 0.21f : 0.03f) || (fabsf(h - 2.1f) > 0.05f && (from[y * RL_W + x] == S3_LAND) != (h > 2.1f));
		}
		CHECK(!wrong);
	}
	CHECK(seen[2] > 100 && seen[RL_TOP] == 1 && !seen[1]);
	CHECK(!sqs_has(1, 2, 3) && !sqs_has(-1, 0, 0) && !sqs_has(2, 5000, 0) && sqs_read(1, 2, 3, &q, NULL) == 0);
	uint8_t *scene;
	size_t m = sqs_scene(&scene);
	CHECK(m > 1000 && !memcmp(scene, "TR3D", 4));
	free(scene);

	// a square with anything at all wrong in it: never read or written past its ends, and with the check as it should be too
	size_t size, all;
	uint8_t *ix = slurp("squares.ix", &size), *sq = slurp("squares-1.bin", &all);
	static sq_codes_t codes;
	const sq_index_t *head = (const void *)ix;
	CHECK(sq_codes(&codes, head->codes));
	const uint32_t *e = (const uint32_t *)(const void *)(ix + sizeof(*head));
	sqs_key(20, &l, &i, &j);
	CHECK(sqs_read(l, i, j, &again, NULL) == 1);
	const size_t at = (size_t)(e[41] & 0xFFFFFF) * 512, len = (size_t)(e[41] >> 24) * 512;
	uint8_t *b = aligned_alloc(128, (len + SQ_SLACK + 127) & ~(size_t)127);
	int through = 0, taken = 0;
	for (int t = 0; t < 3000; t++) {
		memcpy(b, sq + at, len);
		memset(b + len, (int)rnd(256), SQ_SLACK);
		for (int k = 1 + (int)rnd(6); k > 0; k--)
			b[t & 1 ? 4 + rnd((unsigned)len - 4) : 4 + rnd(600)] ^= (uint8_t)(1u << rnd(8));
		taken += sq_unpack(&codes, b, len, &q, from);
		sq_head_t h;
		memcpy(&h, b, sizeof(h));
		const size_t whole = sizeof(h) + 256 + h.dots + h.from;
		if (whole <= len) {			// ... as if it had been written like that
			h.check = sq_check(b + 4, whole - 4);
			memcpy(b, &h, 4);
			through += sq_unpack(&codes, b, len, &q, from);
		}
	}
	CHECK(taken < 700 && through > 100);		// (what lies after a square's end isn't in its check)
	for (size_t k = 0; k < 300; k++)		// ... and cut short
		CHECK(!sq_unpack(&codes, b, k, &q, from));
	free(b);

	// the card's own troubles
	sqs_close();
	CHECK(!sqs_has(l, i, j) && sqs_count() == 0);
	spew("squares.ix", ix, size - 8);			// a list that ends too soon
	CHECK(sqs_look(ROOT) && !sqs_open());
	uint8_t *two = malloc(size);
	memcpy(two, ix, size);
	memcpy(two + sizeof(*head) + 8 * 30, ix + sizeof(*head), 8);	// ... or isn't in order
	spew("squares.ix", two, size);
	CHECK(!sqs_open());
	memcpy(two, ix, size);
	two[0] = 'X';
	spew("squares.ix", two, size);
	CHECK(!sqs_open());
	memcpy(two, ix, size);
	two[offsetof(sq_index_t, codes) + 5] = 1;		// codes that can't be
	two[offsetof(sq_index_t, codes) + 6] = 1;
	two[offsetof(sq_index_t, codes) + 7] = 1;
	spew("squares.ix", two, size);
	CHECK(!sqs_open());
	spew("squares.ix", ix, size);
	CHECK(sqs_open());
	sq[at + 300] ^= 4;					// one damaged square: it isn't there, and the others are
	spew("squares-1.bin", sq, all);
	sqs_bad = 0;
	CHECK(sqs_read(l, i, j, &q, NULL) == 0 && sqs_bad == 2);
	int l2, i2, j2;
	sqs_key(21, &l2, &i2, &j2);
	CHECK(sqs_read(l2, i2, j2, &q, NULL) == 1);
	sq[at + 300] ^= 4;
	spew("squares-1.bin", sq, all);
	CHECK(sqs_open() && sqs_read(l, i, j, &q, NULL) == 1 && !memcmp(&q, &again, sizeof(q)));
	unlink(ROOT "/maps/sea3d/squares-1.bin");		// a file of the map that isn't there
	CHECK(sqs_open() && sqs_read(l, i, j, &q, NULL) == 0);
	unlink(ROOT "/maps/sea3d/scene.bin");
	CHECK(!sqs_look(ROOT) && !sqs_there() && !sqs_look(NULL) && !sqs_look("/nowhere") && !sqs_scene(&scene));
	sqs_close();
	free(ix);
	free(sq);
	free(two);
}

static void test_places(void)
{
	float x, y, worst = 0;
	double la, lo;
	sea3d_spot(-37.0, 177.0, &x, &y);			// on the zone's middle: its easting is 500 km to the metre
	CHECK(fabsf(x - (500000 - 433900)) < 0.02f);
	for (int k = 0; k < 400; k++) {
		const double a = -38.5 + rnd(30000) / 10000.0, b = 174.6 + rnd(40000) / 10000.0;
		sea3d_spot(a, b, &x, &y);
		sea3d_from(x, y, &la, &lo);
		worst = fmaxf(worst, (float)hypot((la - a) * 111000, (lo - b) * 88000));
	}
	CHECK(worst < 0.03f);
}

// The rows' own arithmetic, and what they make of a small picture
static uint16_t half(uint16_t a, uint16_t b) { return (uint16_t)((a & b) + (((a ^ b) & 0xF7DE) >> 1)); }
static void test_rows(void)
{
	static uint16_t a[1200] __attribute__((aligned(16))), b[1200] __attribute__((aligned(16))), o[2400] __attribute__((aligned(16)));
	rows_start();
	for (int k = 0; k < 1200; k++) {
		a[k] = (uint16_t)rnd(65536);
		b[k] = (uint16_t)rnd(65536);
	}
	for (int n = 1; n < 600; n += 1 + (int)rnd(23)) {
		int wrong = 0;
		row_copy(o, a, n);
		for (int k = 0; k < n; k++)
			wrong += o[k] != a[k];
		row_mid(o, a, b, n);
		for (int k = 0; k < n; k++)
			wrong += o[k] != half(a[k], b[k]);
		row_near(o, a, b, n);
		for (int k = 0; k < n; k++)
			wrong += o[k] != half(a[k], half(a[k], b[k]));
		row_zip(o, a, b, n);
		for (int k = 0; k < n; k++)
			wrong += o[2 * k] != a[k] || o[2 * k + 1] != b[k];
		row_next(o, a, n);
		for (int k = 0; k < n; k++)
			wrong += o[k] != a[k + 1];
		CHECK(!wrong);
	}
	static uint16_t small[400 * 600], whole[1168 * 1180], parts[1168 * 1180];
	for (int k = 0; k < 400 * 600; k++)
		small[k] = (uint16_t)rnd(65536);
	static const float by[3] = { 2, 2.5f, 3 };
	for (int t = 0; t < 24; t++) {
		rl_view_t v = { .W = 540 - (int)rnd(9), .H = 1000 + (int)rnd(17), .by = by[t % 3], .nudge = 0 };
		v.w = (int)ceilf((float)v.W / v.by);
		v.h = (int)ceilf((float)v.H / v.by);
		memset(whole, 0x55, sizeof(whole));
		memset(parts, 0x55, sizeof(parts));
		rl_enlarge(&v, small, whole, 1168);
		const int n = rl_large_rows(&v);
		for (int y = 0; y < n;) {
			int e = y + 1 + (int)rnd(90);
			e = e > n ? n : e;
			rl_enlarge_rows(&v, small, parts, 1168, y, e);
			y = e;
		}
		CHECK(n >= v.H && !memcmp(whole, parts, sizeof(whole)));
	}
}

int main(void)
{
	mkdir(ROOT, 0755);
	test_card();
	test_places();
	test_rows();
	printf("3D sea floor: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
