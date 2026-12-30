// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Display P4's photos: packing and unpacking them, what a file says of itself, other sizes and turns, the
// camera's colors, slow scan TV's tones, and the store: taking, listing, showing, turning, sending. And files that are
// broken in every way a bad link or a bad card can break them
#include "p4/camtune.h"
#include "p4/jpgenc.h"
#include "p4/photo.h"
#include "p4/picture.h"
#include "p4/sstv.h"
#include "p4/webp.h"
#include "app.h"
#include "companion.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

extern uint32_t sim_ms;
extern const char *sim_sd;
extern bool sim_sd_in, sim_cam_there;
bool sim_cam_held(void);
void sim_scene(int x, int y, uint8_t c[3]);
bool tnb_glue_init(void);
void ui_dirty_from_task(void) {}

// ---- Pictures to try things with -----------------------------------------------------------------------------------
typedef struct { uint8_t *rgb; int w, h; } im_t;
static void im_rows(void *c, int y, int n, uint8_t *rgb)
{
	const im_t *m = c;
	memcpy(rgb, m->rgb + (size_t)y * (size_t)m->w * 3, (size_t)n * (size_t)m->w * 3);
}
static float lump(int x, int y, int step, int seed)	// a hill or a hollow every so many dots, smooth between them
{
	float v[2][2], fx = (float)(x % step) / (float)step, fy = (float)(y % step) / (float)step;
	for (int j = 0; j < 2; j++)
		for (int i = 0; i < 2; i++) {
			uint32_t n = (uint32_t)(x / step + i) * 73856093u ^ (uint32_t)(y / step + j) * 19349663u ^ (uint32_t)seed * 83492791u;
			n = (n ^ n >> 13) * 1274126177u;
			v[j][i] = (float)((n ^ n >> 16) & 255) / 255.0f - 0.5f;
		}
	fx = fx * fx * (3 - 2 * fx);
	fy = fy * fy * (3 - 2 * fy);
	return (v[0][0] * (1 - fx) + v[0][1] * fx) * (1 - fy) + (v[1][0] * (1 - fx) + v[1][1] * fx) * fy;
}
static im_t im_new(int w, int h, int kind)	// 0: smooth; 1: noise; 2: four colors, one in each quarter; 3: outdoors, as much of it as there is
{
	im_t m = { malloc((size_t)w * (size_t)h * 3), w, h };
	static const uint8_t four[4][3] = { { 220, 30, 30 }, { 30, 200, 40 }, { 30, 40, 210 }, { 240, 240, 240 } };
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			uint8_t *p = m.rgb + ((size_t)y * (size_t)w + (size_t)x) * 3;
			if (kind == 3) {
				float v = 0, c = lump(x, y, 90, 9);
				for (int step = 256, k = 0; step >= 2; step /= 2, k++)
					v += lump(x, y, step, k) * powf((float)step, 0.45f) * 9.0f * (y > h / 3 ? 1.0f : 0.2f);
				p[0] = (uint8_t)fminf(255, fmaxf(0, 100 + v + c * 30));
				p[1] = (uint8_t)fminf(255, fmaxf(0, 120 + v));
				p[2] = (uint8_t)fminf(255, fmaxf(0, (y > h / 3 ? 70 : 190) + v - c * 30));
				continue;
			}
			for (int k = 0; k < 3; k++)
				p[k] = kind == 1 ? (uint8_t)rand() : kind == 2 ? four[(y >= h / 2) * 2 + (x >= w / 2)][k] :
					(uint8_t)(k == 0 ? x * 255 / w : k == 1 ? y * 255 / h : (x + y) * 255 / (w + h));
		}
	return m;
}
typedef struct { const uint8_t *d; size_t n; } mem_t;
static size_t mem_read(void *c, uint32_t at, uint8_t *b, size_t n)
{
	const mem_t *m = c;
	if (at >= m->n)
		return 0;
	if (n > m->n - at)
		n = m->n - at;
	memcpy(b, m->d + at, n);
	return n;
}
static double psnr(const uint8_t *a, const uint8_t *b, size_t n)
{
	double s = 0;
	for (size_t i = 0; i < n; i++)
		s += (double)(a[i] - b[i]) * (a[i] - b[i]);
	return s == 0 ? 99 : 10 * log10(255.0 * 255.0 * (double)n / s);
}

static bool no_more(void *c, const uint8_t *d, size_t n) { (void)d; (void)n; return ++*(int *)c < 2; }

static void test_pack(void)
{
	static const int side[][2] = { { 1, 1 }, { 17, 5 }, { 16, 16 }, { 33, 47 }, { 256, 144 }, { 513, 289 } };
	for (unsigned i = 0; i < sizeof(side) / sizeof(side[0]); i++) {
		im_t m = im_new(side[i][0], side[i][1], 0);
		uint8_t *a = NULL, *b = NULL, *back = malloc((size_t)m.w * (size_t)m.h * 3);
		size_t na = 0, nb = 0;
		jpg_enc_t e = { .w = m.w, .h = m.h, .quality = 85, .rows = im_rows, .ctx = &m };
		CHECK(jpg_encode_mem(e, 1u << 22, &a, &na));
		e.tight = true;
		CHECK(jpg_encode_mem(e, 1u << 22, &b, &nb));
		CHECK(na > 100 && nb > 100 && nb <= na);
		mem_t f = { b, nb };
		pic_info_t in;
		CHECK(pic_info(mem_read, &f, &in) && in.w == m.w && in.h == m.h && in.plain && !in.year && !in.pos && !in.turn);
		const pic_to_t to = { .w = m.w, .h = m.h, .rgb = back };
		CHECK(pic_draw(mem_read, &f, &to, 1));
		CHECK(psnr(m.rgb, back, (size_t)m.w * (size_t)m.h * 3) > (m.w < 20 ? 24 : 38));
		free(a);
		CHECK(!jpg_encode_mem(e, nb - 1, &a, &na));	// one byte too many
		free(b);
		free(back);
		free(m.rgb);
	}
	im_t m = im_new(400, 300, 1);
	int calls = 0;
	jpg_enc_t e = { .w = 400, .h = 300, .quality = 95, .rows = im_rows, .put = no_more, .ctx = &m };
	(void)calls;
	e.ctx = &m;
	uint8_t *a;
	size_t n;
	e.put = NULL;
	CHECK(jpg_encode_mem(e, 1u << 22, &a, &n));
	free(a);
	e.w = 0;
	CHECK(!jpg_encode_mem(e, 1u << 22, &a, &n));
	e.w = JPG_SIDE_MAX + 1;
	CHECK(!jpg_encode_mem(e, 1u << 22, &a, &n));
	free(m.rgb);
}

// ---- What a file says of itself ------------------------------------------------------------------------------------
static uint8_t *with_mark(const im_t *m, const pic_info_t *i, bool lean, const uint8_t *th, size_t thn, size_t *n)
{
	static uint8_t mark[PIC_MARK_MAX + PIC_THUMB_MAX];
	size_t k = pic_mark(i, lean, th, thn, mark, sizeof(mark));
	CHECK(k > 0 && k <= PIC_MARK_MAX + thn);
	uint8_t *out = NULL;
	im_t mm = *m;
	CHECK(jpg_encode_mem((jpg_enc_t){ .w = m->w, .h = m->h, .quality = 80, .app1 = mark, .app1_n = k, .rows = im_rows,
					  .ctx = &mm }, 1u << 22, &out, n));
	return out;
}

static const pic_info_t about = { .year = 2026, .mon = 12, .day = 23, .hour = 17, .min = 45, .sec = 12, .ahead = 780,
				 .pos = true, .lat = -392010123, .lon = 1755600987, .alt = 1385, .turn = 1, .who = "ZL0TST-7" };

static void test_mark(void)
{
	im_t m = im_new(320, 180, 0), s = im_new(64, 36, 2);
	uint8_t *th = NULL;
	size_t thn = 0, n = 0;
	CHECK(jpg_encode_mem((jpg_enc_t){ .w = 64, .h = 36, .quality = 70, .rows = im_rows, .ctx = &s }, 60000, &th, &thn));
	for (int k = 0; k < 8; k++) {
		pic_info_t i = about, o;
		bool lean = k & 1;
		i.turn = (uint8_t)(k & 3);
		if (k & 2)
			i.lat = -i.lat, i.lon = -i.lon, i.alt = -12, i.ahead = -210;
		if (k & 4)
			i.alt = PIC_ALT_NONE, i.ahead = INT16_MIN;
		uint8_t *f = with_mark(&m, &i, lean, lean ? NULL : th, lean ? 0 : thn, &n);
		mem_t c = { f, n };
		CHECK(pic_info(mem_read, &c, &o));
		CHECK(o.year == 2026 && o.mon == 12 && o.day == 23 && o.hour == 17 && o.min == 45 && o.sec == 12);
		CHECK(o.ahead == i.ahead && o.pos && abs(o.lat - i.lat) <= 1 && abs(o.lon - i.lon) <= 1 && o.alt == i.alt);
		CHECK(!strcmp(o.who, "ZL0TST-7") && o.turn == (lean ? 0 : i.turn));
		CHECK((o.thumb_n == thn) == !lean && (lean || !memcmp(f + o.thumb_at, th, thn)));
		uint32_t at, len;
		CHECK(pic_mark_find(mem_read, &c, &at, &len) && at == 2 && f[at] == 0xFF && f[at + 1] == 0xE1 && at + len < n);
		if (!lean) {		// turned in the file, two bytes
			uint8_t b[2];
			CHECK(o.turn_at > 0 && o.turn_at + 2 < n && !o.turn_big);
			pic_turn_bytes(3, o.turn_big, b);
			memcpy(f + o.turn_at, b, 2);
			CHECK(pic_info(mem_read, &c, &o) && o.turn == 3);
		}
		free(f);
	}
	// as a camera with its high bytes first writes it, the values wherever it likes
	static const uint8_t be[] = { 0xFF, 0xD8, 0xFF, 0xFF, 0xE1, 0, 118, 'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42,
	      0, 0, 0, 8,
		0, 3, 0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, 6, 0, 0, 0x01, 0x32, 0, 2, 0, 0, 0, 20, 0, 0, 0, 50,
		0x88, 0x25, 0, 4, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0,
		'2', '0', '2', '5', ':', '0', '7', ':', '0', '4', ' ', '0', '8', ':', '0', '9', ':', '1', '0', 0,
		0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
		      0, 0, 0,
		0xFF, 0xC0, 0, 11, 8, 0, 48, 0, 64, 1, 1, 0x11, 0 };
	mem_t c = { be, sizeof(be) };
	pic_info_t o;
	CHECK(pic_info(mem_read, &c, &o) && o.w == 64 && o.h == 48 && o.turn == 1 && o.turn_big && o.year == 2025 &&
	      o.mon == 7 &&
	      o.hour == 8 && !o.pos);
	free(th);
	free(m.rgb);
	free(s.rgb);
}

// ---- Other sizes and turns -----------------------------------------------------------------------------------------
static void test_sizes(void)
{
	int w, h;
	pic_fit(1280, 720, 0, 540, 1000, true, &w, &h);
	CHECK(w == 540 && h == 304);
	pic_fit(1280, 720, 1, 540, 1000, true, &w, &h);
	CHECK(w == 540 && h == 960);
	pic_fit(100, 50, 0, 540, 1000, false, &w, &h);
	CHECK(w == 100 && h == 50);
	pic_fit(8000, 3, 0, 160, 120, true, &w, &h);
	CHECK(w == 160 && h == 1);
	im_t m = im_new(200, 100, 2);
	uint8_t *f = NULL;
	size_t n = 0;
	CHECK(jpg_encode_mem((jpg_enc_t){ .w = 200, .h = 100, .quality = 95, .rows = im_rows, .ctx = &m }, 1u << 20, &f, &n));
	mem_t c = { f, n };
	// which quarter's color ends up at the top left, top right, bottom left, bottom right, for each turn clockwise
	static const int where[4][4] = { { 0, 1, 2, 3 }, { 2, 0, 3, 1 }, { 3, 2, 1, 0 }, { 1, 3, 0, 2 } };
	static const uint8_t four[4][3] = { { 220, 30, 30 }, { 30, 200, 40 }, { 30, 40, 210 }, { 240, 240, 240 } };
	static const int big[][2] = { { 200, 100 }, { 60, 30 }, { 37, 91 }, { 311, 170 }, { 400, 20 } };
	for (int t = 0; t < 4; t++)
		for (unsigned k = 0; k < sizeof(big) / sizeof(big[0]); k++) {
			int W = big[k][0], H = big[k][1];
			uint16_t *px = malloc((size_t)(W + 3) * (size_t)H * 2);
			uint8_t *rgb = malloc((size_t)W * (size_t)H * 3);
			for (int i = 0; i < (W + 3) * H; i++)
				px[i] = 0x1234;
			const pic_to_t to[2] = { { .w = W, .h = H, .turn = (uint8_t)t, .px = px, .stride = W + 3 },
						 { .w = W, .h = H, .turn = (uint8_t)t, .rgb = rgb } };
			CHECK(pic_draw(mem_read, &c, to, 2));
			for (int q = 0; q < 4; q++) {
				int x = q & 1 ? W * 7 / 8 : W / 8, y = q & 2 ? H * 7 / 8 : H / 8;
				const uint8_t *g = four[where[t][q]], *p = rgb + (y * W + x) * 3;
				CHECK(abs(p[0] - g[0]) < 12 && abs(p[1] - g[1]) < 12 && abs(p[2] - g[2]) < 12);
				CHECK(px[y * (W + 3) + x] == ((p[0] & 0xF8) << 8 | (p[1] & 0xFC) << 3 | p[2] >> 3));
			}
			for (int y = 0; y < H; y++)	// and nothing past the end of a row
				CHECK(px[y * (W + 3) + W] == 0x1234 && px[y * (W + 3) + W + 2] == 0x1234);
			free(px);
			free(rgb);
		}
	free(f);
	free(m.rgb);
}

// ---- Broken ones ---------------------------------------------------------------------------------------------------
static void test_broken(void)
{
	im_t m = im_new(160, 90, 0), s = im_new(32, 18, 0);
	uint8_t *th = NULL;
	size_t thn = 0, n = 0;
	CHECK(jpg_encode_mem((jpg_enc_t){ .w = 32, .h = 18, .quality = 50, .rows = im_rows, .ctx = &s }, 60000, &th, &thn));
	uint8_t *f = with_mark(&m, &about, false, th, thn, &n), *g = malloc(n);
	uint8_t *rgb = malloc(80 * 45 * 3);
	const pic_to_t to = { .w = 80, .h = 45, .rgb = rgb };
	int read = 0, drawn = 0;
	for (int k = 0; k < 6000; k++) {
		memcpy(g, f, n);
		size_t len = n;
		if (k % 3 == 0)
			len = (size_t)rand() % n;
		for (int j = 0; j < k % 5; j++)		// most of them where it says what it is
			g[(size_t)rand() % (k % 2 ? n : 700)] = (uint8_t)rand();
		mem_t c = { g, len };
		pic_info_t i;
		uint32_t at, mn;
		if (pic_info(mem_read, &c, &i)) {
			read++;
			CHECK(i.w && i.h && strlen(i.who) < PIC_WHO && i.turn < 4);
			CHECK(!i.thumb_n || i.thumb_n <= PIC_THUMB_MAX);
			CHECK(!i.pos || (abs(i.lat) <= 900000000 && abs(i.lon) <= 1800000000));
			if (i.w <= PIC_SIDE_MAX && i.h <= PIC_SIDE_MAX)
				drawn += pic_draw(mem_read, &c, &to, 1);
		}
		(void)pic_mark_find(mem_read, &c, &at, &mn);
	}
	CHECK(read > 1000 && drawn > 500);
	// entries of no kind that there is: passed over, whatever is in them. (The names in it stay where they are, as do the other entries' values)
	{
		int turns = 0;
		for (size_t at = 0; at + 12 < n && at < 700; at++)
			for (int way = 0; way < 2; way++)
				if (f[at + (size_t)way] == 0x12 && f[at + 1 - (size_t)way] == 0x01 && f[at + 2 + (size_t)way] == 3) {	// the orientation, a short
					mem_t c = { g, n };
					pic_info_t i;
					memcpy(g, f, n);
					g[at + 2 + (size_t)way] = 0;		// (no kind at all)
					CHECK(pic_info(mem_read, &c, &i) && i.turn == 0 && i.w == 160 && !strcmp(i.who, about.who));
					g[at + 2 + (size_t)way] = 3;
					memset(g + at + 4, 0xFF, 4);		// (more of them than can be)
					CHECK(pic_info(mem_read, &c, &i) && i.turn == 0 && i.w == 160);
					turns++;
				}
		CHECK(turns == 1);
	}
	free(f);
	free(g);
	free(th);
	free(rgb);
	free(m.rgb);
	free(s.rgb);
}

// ---- WebP: photos as data through a DM-32UV ------------------------------------------------------------------------
static im_t scene(int w, int h)		// what the camera sees, that big
{
	im_t m = { malloc((size_t)w * (size_t)h * 3), w, h };
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			sim_scene(x * CAM_W / w, y * CAM_H / h, m.rgb + ((size_t)y * (size_t)w + (size_t)x) * 3);
	return m;
}
static void test_webp(void)
{
	static const int side[][2] = { { 16, 16 }, { 33, 47 }, { 320, 180 }, { 513, 289 } };
	int w, h;
	size_t n = 0, m_;
	for (unsigned i = 0; i < sizeof(side) / sizeof(side[0]); i++) {
		im_t m = i < 2 ? im_new(side[i][0], side[i][1], 0) : scene(side[i][0], side[i][1]);
		uint8_t *f = webp_pack(m.rgb, m.w, m.h, 80, i & 1, NULL, 0, &n), *back = malloc((size_t)m.w * (size_t)m.h * 3);
		CHECK(f && n > 60 && webp_head(f, n, &w, &h) && w == m.w && h == m.h && !memcmp(f + 8, "WEBPVP8 ", 8));
		mem_t c = { f, n };
		pic_info_t in;
		CHECK(pic_info(mem_read, &c, &in) && in.webp && in.plain && in.w == m.w && in.h == m.h && !in.year && !in.pos && !in.turn && !in.thumb_n);
		const pic_to_t to = { .w = m.w, .h = m.h, .rgb = back };
		CHECK(pic_draw(mem_read, &c, &to, 1) && psnr(m.rgb, back, (size_t)m.w * (size_t)m.h * 3) > (i == 2 ? 26 : 30));
		free(f);
		free(back);
		free(m.rgb);
	}
	// four colors, one in each quarter: at other sizes, and turned; several at once; as the screen has them
	im_t q = im_new(200, 120, 2);
	uint8_t *f = webp_pack(q.rgb, 200, 120, 90, true, NULL, 0, &n);
	mem_t c = { f, n };
	uint8_t *a = malloc(300 * 300 * 3), *b = malloc(300 * 300 * 3);
	uint16_t *px = malloc(300 * 300 * 2);
	for (int t = 0; t < 4; t++) {
		const pic_to_t to[3] = { { .w = t & 1 ? 60 : 100, .h = t & 1 ? 100 : 60, .turn = (uint8_t)t, .rgb = a }, { .w = t & 1 ? 180 : 300, .h = t & 1 ? 300 : 180, .turn = (uint8_t)t, .rgb = b },
					 { .w = 50, .h = 50, .turn = (uint8_t)t, .px = px, .stride = 50 } };
		CHECK(pic_draw(mem_read, &c, to, 3));
		static const uint8_t first[4] = { 0, 2, 3, 1 };		// (the quarter that is at the top left then)
		static const uint8_t four[4][3] = { { 220, 30, 30 }, { 30, 200, 40 }, { 30, 40, 210 }, { 240, 240, 240 } };
		for (int k = 0; k < 2; k++) {
			const pic_to_t *x = &to[k];
			const uint8_t *p = x->rgb + (x->h / 4 * x->w + x->w / 4) * 3, *w_ = four[first[t]];
			CHECK(abs(p[0] - w_[0]) < 14 && abs(p[1] - w_[1]) < 14 && abs(p[2] - w_[2]) < 14);
		}
		const uint16_t p = px[12 * 50 + 12];
		CHECK(abs((p >> 11) * 8 - four[first[t]][0]) < 20 && abs((p >> 5 & 63) * 4 - four[first[t]][1]) < 20 && abs((p & 31) * 8 - four[first[t]][2]) < 20);
	}
	// what it says of itself: when, where and whose go with it
	uint8_t mark[PIC_MARK_MAX];
	const size_t mn = pic_mark(&about, true, NULL, 0, mark, sizeof(mark));
	free(f);
	f = webp_pack(q.rgb, 200, 120, 60, false, mark + 10, mn - 10, &n);
	c = (mem_t){ f, n };
	pic_info_t in;
	CHECK(f && pic_info(mem_read, &c, &in) && in.w == 200 && in.h == 120 && in.webp && in.year == 2026 && in.mon == 12 && in.day == 23 && in.hour == 17 && in.pos &&
	      abs(in.lat - about.lat) < 5 && abs(in.lon - about.lon) < 5 && in.alt == 1385 && !strcmp(in.who, "ZL0TST-7") && !in.turn_at);
	const pic_to_t to = { .w = 100, .h = 60, .rgb = a };
	CHECK(pic_draw(mem_read, &c, &to, 1));
	// broken in every way
	uint8_t *g = malloc(n);
	int read = 0, drawn = 0;
	for (int k = 0; k < 6000; k++) {
		memcpy(g, f, n);
		const size_t len = k % 3 ? n : (size_t)rand() % n;
		for (int j = 0; j < k % 5; j++)
			g[(size_t)rand() % (k % 2 ? n : 60)] = (uint8_t)rand();
		mem_t x = { g, len };
		if (pic_info(mem_read, &x, &in)) {
			read++;
			CHECK(in.w && in.h && in.w <= PIC_SIDE_MAX && in.h <= PIC_SIDE_MAX && strlen(in.who) < PIC_WHO && in.turn < 4);
			drawn += pic_draw(mem_read, &x, &to, 1);
		}
		(void)webp_exif(mem_read, &x, &(uint32_t){ 0 }, &(uint32_t){ 0 });
		(void)webp_draw(g, len, &to, 1);
	}
	CHECK(read > 1000 && drawn > 100);
	CHECK(!webp_pack(q.rgb, 0, 5, 50, false, NULL, 0, &m_) && !webp_head(f, 29, &w, &h) && !webp_draw(f, 0, &to, 1));
	free(f);
	free(g);
	free(a);
	free(b);
	free(px);
	free(q.rgb);
}

// ---- The camera's colors -------------------------------------------------------------------------------------------
static void test_tune(void)
{
	CHECK(abs(cam_kelvin(143, 100, 47) - 2314) < 150);	// what the sensor said of lights that were measured
	CHECK(abs(cam_kelvin(96, 100, 72) - 4310) < 400);
	CHECK(abs(cam_kelvin(68, 100, 89) - 7847) < 400);
	CHECK(cam_kelvin(0, 0, 0) == 0 && cam_kelvin(200, 100, 1) == 2300);
	int last = 0;
	float was[3][3] = { { 0 } };
	for (int k = 1500; k < 12000; k += 50) {
		float m[3][3];
		cam_matrix(k, 90, m);
		for (int r = 0; r < 3; r++) {
			float sum = m[r][0] + m[r][1] + m[r][2];
			CHECK(sum > 0.9f && sum < 1.1f);	// white stays white
			for (int c = 0; c < 3; c++)
				CHECK(fabsf(m[r][c]) < 4);
		}
		if (k > 1500)			// no jumps from one light to the next
			for (int j = 0; j < 9; j++)
				CHECK(fabsf(m[j / 3][j % 3] - was[j / 3][j % 3]) < 0.2f);
		memcpy(was, m, sizeof(m));
	}
	float m[3][3];
	cam_matrix(5000, 5, m);
	CHECK(m[0][0] == 1 && m[0][1] == 0 && m[2][2] == 1);	// in the dark nothing is done
	for (int l = 0; l < 256; l += 15) {
		uint8_t x[16], y[16];
		cam_curve(l, x, y);
		last = 0;
		for (int i = 0; i < 16; i++) {
			int d = (i == 15 ? 256 : x[i]) - last;
			CHECK(d > 0 && (d & (d - 1)) == 0 && (!i || y[i] > y[i - 1]) && y[i] >= x[i]);
			last = x[i];
		}
		CHECK(x[15] == 255 && y[15] == 255);
	}
	CHECK(cam_detail(1)->noise == 3 && cam_detail(16) == cam_detail(1) && cam_detail(5000)->noise == 6 &&
	      cam_detail(0)->gain == 1);
}

// ---- Slow scan TV --------------------------------------------------------------------------------------------------
static void test_sstv(void)
{
	for (int k = 0; k < SSTV_MODES; k++) {
		const sstv_mode_t *md = &sstv_modes[k];
		im_t m = im_new(md->w, md->h, 2);
		sstv_t s;
		uint16_t hz = 0;
		uint64_t end = 0, was = 0;
		sstv_begin(&s, k, m.rgb, "zl0tst-7ab");
		// the head: which mode it is, seven bits and their parity
		int code = 0, ones = 0, line = 0;
		uint32_t quickest = 1u << 30;
		static const uint16_t first[4] = { 19000, 12000, 19000, 12000 };
		for (int i = 0; i < 13; i++) {
			CHECK(sstv_next(&s, &hz, &end));
			if (i < 4)
				CHECK(hz == first[i]);
			if (i >= 4 && i < 11)
				code |= (hz == 11000) << (i - 4);
			if (i >= 4 && i < 12)
				ones += hz == 11000;
			CHECK(i < 4 || end - was == 30000000);
			was = end;
		}
		CHECK(code == md->vis && ones % 2 == 0 && end == 910000000);
		int tail = 0;
		uint8_t bits[600];
		while (sstv_next(&s, &hz, &end)) {
			CHECK(hz >= 12000 && hz <= 23000 && end > was);
			CHECK(sstv_line(&s) >= line && sstv_line(&s) <= md->h);
			line = sstv_line(&s);
			if (end - was < quickest)
				quickest = (uint32_t)(end - was);
			if (line == md->h && end - was == 22000000 && tail < 600)
				bits[tail++] = hz == 19000;
			was = end;
		}
		CHECK((end + 500000) / 1000000 == md->ms && md->ms < APP_AIR_MAX_MS);
		CHECK(quickest >= 270000);		// the radio can be stepped so fast
		// the callsign: a start bit, 2A, the letters, 01, and what they come to
		char call[16] = "";
		int x = 0, at = 0;
		for (int i = 0; i < tail / 6; i++) {
			int c = 0;
			for (int b = 0; b < 6; b++)
				c |= bits[1 + 6 * i + b] << b;
			if (i == 0)
				CHECK(c == 0x2A);
			else if (at < 10)
				call[at++] = (char)(c + 32), x ^= c;
			else if (i == 11)
				CHECK(c == 1);
			else if (i == 12)
				CHECK(c == x);
		}
		CHECK(!strcmp(call, "ZL0TST-7AB") && tail == 1 + 6 * 13);
		CHECK(!sstv_next(&s, &hz, &end));
		sstv_begin(&s, k, m.rgb, "");		// nobody's: no letters after it
		while (sstv_next(&s, &hz, &end))
			;
		CHECK(end / 1000000 < md->ms - 1500);
		free(m.rgb);
	}
	// a pixel's tone: black, white, and Martin's order of colors
	static uint8_t flat[320 * 256 * 3];
	for (int i = 0; i < 320 * 256; i++)
		flat[3 * i] = 255, flat[3 * i + 1] = 0, flat[3 * i + 2] = 128;
	sstv_t s;
	uint16_t hz;
	uint64_t end;
	sstv_begin(&s, SSTV_M1, flat, "");
	for (int i = 0; i < 13 + 3; i++)
		sstv_next(&s, &hz, &end);
	CHECK(hz == 15000);			// green: none
	for (int i = 0; i < 321; i++)
		sstv_next(&s, &hz, &end);
	CHECK(hz == 19016 || hz == 19015);	// blue: half
	for (int i = 0; i < 321; i++)
		sstv_next(&s, &hz, &end);
	CHECK(hz == 23000);			// red: all
}

// ---- The store -----------------------------------------------------------------------------------------------------
static int woken;
static void woke(void) { woken++; }
static void work(void)
{
	for (int i = 0; i < 5000 && photo_work(); i++)
		;
}
static struct { int w, h, n; uint16_t mid, corner; } drew;
static void got(void *c, const uint16_t *px, int w, int h)
{
	(void)c;
	drew.w = w;
	drew.h = h;
	drew.n++;
	drew.mid = px[h / 2 * w + w / 2];
	drew.corner = px[0];
}
static void copy_file(const char *from, const char *to, size_t less)
{
	FILE *a = fopen(from, "rb"), *b = fopen(to, "wb");
	static uint8_t d[1 << 21];
	size_t n = a ? fread(d, 1, sizeof(d), a) : 0;
	if (b)
		fwrite(d, 1, n > less ? n - less : 0, b);
	if (a)
		fclose(a);
	if (b)
		fclose(b);
}
static int files_in(const char *dir)
{
	char c[300];
	snprintf(c, sizeof(c), "ls %s 2>/dev/null | wc -l", dir);
	FILE *p = popen(c, "r");
	int n = -1;
	if (p) {
		if (fscanf(p, "%d", &n) != 1)
			n = -1;
		pclose(p);
	}
	return n;
}

extern size_t photo_try_room;		// no piece of memory larger than that is to be had
static int gave;
static bool gives(void) { gave++; photo_try_room = 0; return true; }		// somebody gives some back
static bool gives_none(void) { gave++; return false; }

static const char *out;			// where what the phone app gets of them is kept, for test_page.js
static void test_store(void)
{
	static char sd[64] = "/tmp/tropo-photo-XXXXXX";
	char path[300], path2[300], why[80];
	CHECK(mkdtemp(sd) != NULL);
	sim_sd = sd;
	photo_start(woke);
	photo_look();
	CHECK(woken == 1 && photo_listing());
	work();
	CHECK(photo_count() == 0 && !photo_listing());
	shot_t at = { .t = 851316312u, .pos = true, .lat = -392010000, .lon = 1755600000, .alt = 1385 };	// 2026-12-23 04:45:12
	CHECK(!photo_take(&at));		// the camera is off
	hw_cam(true);
	sim_ms += 1000;
	CHECK(photo_take(&at));
	CHECK(sim_cam_held() && !photo_take(&at) && photo_taken(NULL, NULL, 0) == SHOT_SAVING);
	work();
	photo_id_t id;
	CHECK(!sim_cam_held() && photo_taken(&id, why, sizeof(why)) == SHOT_SAVED && !why[0]);
	CHECK(!id.came && !strcmp(id.name, "20261223-174512.jpg"));	// New Zealand's summer time
	photo_t p;
	CHECK(photo_count() == 1 && photo_get(0, &p) && p.known && p.ok && photo_same(&p.id, &id) && p.i.w == CAM_W &&
	      p.i.h == CAM_H);
	CHECK(p.i.pos && abs(p.i.lat + 392010000) <= 1 && p.i.alt == 1385 && p.i.ahead == 780 && !strcmp(p.i.who,
	      "ZL0TST-7") &&
	      p.i.thumb_n > 1000);
	// the photo is as others see it: the flag at the hut's right
	snprintf(path, sizeof(path), "%s/photos/%s", sd, id.name);
	FILE *f = fopen(path, "rb");
	CHECK(f != NULL);
	static uint8_t file[1 << 20];
	size_t n = f ? fread(file, 1, sizeof(file), f) : 0;
	if (f)
		fclose(f);
	mem_t c = { file, n };
	uint8_t *rgb = malloc(CAM_W * CAM_H * 3), *want = malloc(CAM_W * CAM_H * 3);
	const pic_to_t whole = { .w = CAM_W, .h = CAM_H, .rgb = rgb };
	for (int y = 0; y < CAM_H; y++)
		for (int x = 0; x < CAM_W; x++)
			sim_scene(x, y, want + (y * CAM_W + x) * 3);
	CHECK(pic_draw(mem_read, &c, &whole, 1) && psnr(rgb, want, CAM_W * CAM_H * 3) > 36);
	mem_t small = { file + p.i.thumb_at, p.i.thumb_n };	// and so is its small copy
	const pic_to_t up = { .w = CAM_W, .h = CAM_H, .rgb = rgb };
	CHECK(pic_draw(mem_read, &small, &up, 1) && psnr(rgb, want, CAM_W * CAM_H * 3) > 24);
	free(rgb);
	free(want);

	// two more in one second, one an hour before, one with no clock and no position
	CHECK(photo_take(&at));
	work();
	CHECK(photo_taken(&id, NULL, 0) == SHOT_SAVED && !strcmp(id.name, "20261223-174512-2.jpg"));
	at.t -= 3600;
	at.turn = 1;
	CHECK(photo_take(&at));
	work();
	at = (shot_t){ .alt = PIC_ALT_NONE };
	CHECK(photo_take(&at));
	work();
	CHECK(photo_taken(&id, NULL, 0) == SHOT_SAVED && !strcmp(id.name, "photo-0001.jpg"));
	CHECK(photo_count() == 4 && photo_get(0, &p) && !strcmp(p.id.name, "20261223-174512-2.jpg"));
	CHECK(photo_get(2, &p) && !strcmp(p.id.name, "20261223-164512.jpg") && p.i.turn == 1);
	CHECK(photo_get(3, &p) && !p.i.pos && !p.i.year && p.when == 0);

	// made small enough for data through a DM-32UV: as near to so many bytes as it comes, and no more of them
	static const uint32_t most[] = { 2400, 4000, 5000, 8000, 10040, 16184 };
	char path3[300];
	for (int t = 0; t < 3; t++) {
		static const char *const which[3] = { "20261223-174512.jpg", "20261223-164512.jpg", "photo-0001.jpg" };	// (the second stands upright)
		photo_id_t from = { PHOTO_OURS, "" };
		snprintf(from.name, sizeof(from.name), "%s", which[t]);
		int before = 0;
		for (int k = 0; k < 6; k++) {
			size_t fn = 0;
			int fw = 0, fh = 0, hw, hh;
			char name[40];
			uint8_t *b = photo_fit(&from, most[k], 800, k & 1, &fn, &fw, &fh, name, sizeof(name));
			CHECK(b && fn <= most[k] && (fn > most[k] / 2 || fw * fh > 350000) && webp_head(b, fn, &hw, &hh) && hw == fw && hh == fh && fw >= 160 && fw <= 800);
			CHECK(t == 1 ? fh > fw : fw > fh);
			CHECK(abs(fw * (t == 1 ? 16 : 9) - fh * (t == 1 ? 9 : 16)) <= 16);
			CHECK(fw * 5 > before * 4 && !strcmp(name + strlen(name) - 5, ".webp") && !strncmp(name, which[t], strlen(which[t]) - 4));
			before = fw;
			if (getenv("SAY"))
				printf("%s: %u bytes at the most: %zu, %d x %d\n", which[t], (unsigned)most[k], fn, fw, fh);
			mem_t x = { b, fn };
			pic_info_t in;
			CHECK(pic_info(mem_read, &x, &in) && in.pos == (t < 2 && (k & 1)));
			free(b);
		}
	}
	// one with as much in it as there is outdoors: bush, scree and water. With nothing but noise in it; one that is there already
	// as it has to be; and none
	im_t bush = im_new(1280, 720, 3);
	uint8_t *bj = NULL;
	size_t bn = 0;
	CHECK(jpg_encode_mem((jpg_enc_t){ .w = 1280, .h = 720, .quality = 90, .rows = im_rows, .ctx = &bush }, 1u << 22, &bj, &bn));
	snprintf(path3, sizeof(path3), "%s/inbox", sd);
	mkdir(path3, 0775);
	snprintf(path3, sizeof(path3), "%s/inbox/bush.jpg", sd);
	f = fopen(path3, "wb");
	CHECK(f && fwrite(bj, 1, bn, f) == bn && fclose(f) == 0);
	for (int k = 0; k < 6; k++) {
		size_t kn = 0;
		int kw, kh;
		char name[40];
		const clock_t t0 = clock();
		uint8_t *b = photo_fit(&(photo_id_t){ PHOTO_CAME, "bush.jpg" }, most[k], 800, false, &kn, &kw, &kh, name, sizeof(name));
		CHECK(b && kn <= most[k] && kn > most[k] * 7 / 10);
		if (getenv("SAY"))
			printf("bush: %u bytes at the most: %zu, %d x %d; it took %.0f ms\n", (unsigned)most[k], kn, kw, kh, (double)(clock() - t0) * 1e3 / CLOCKS_PER_SEC);
		free(b);
	}
	remove(path3);
	free(bj);
	free(bush.rgb);
	im_t noise = im_new(900, 600, 1);
	uint8_t *nj = NULL;
	size_t njn = 0, fn = 0;
	int fw, fh;
	char fname[40];
	CHECK(jpg_encode_mem((jpg_enc_t){ .w = 900, .h = 600, .quality = 90, .rows = im_rows, .ctx = &noise }, 1u << 22, &nj, &njn));
	snprintf(path3, sizeof(path3), "%s/inbox", sd);
	mkdir(path3, 0775);
	snprintf(path3, sizeof(path3), "%s/inbox/noise.jpg", sd);
	f = fopen(path3, "wb");
	CHECK(f && fwrite(nj, 1, njn, f) == njn && fclose(f) == 0);
	uint8_t *fb = photo_fit(&(photo_id_t){ PHOTO_CAME, "noise.jpg" }, 4000, 800, false, &fn, &fw, &fh, fname, sizeof(fname));
	CHECK(fb && fn <= 4000);
	free(fb);
	remove(path3);
	im_t sc = scene(480, 270);
	uint8_t *wb = webp_pack(sc.rgb, 480, 270, 42, true, NULL, 0, &njn);
	snprintf(path3, sizeof(path3), "%s/inbox/there.webp", sd);
	f = fopen(path3, "wb");
	CHECK(f && fwrite(wb, 1, njn, f) == njn && fclose(f) == 0);
	fb = photo_fit(&(photo_id_t){ PHOTO_CAME, "there.webp" }, 16184, 800, true, &fn, &fw, &fh, fname, sizeof(fname));
	CHECK(fb && fn == njn && !memcmp(fb, wb, fn) && fw == 480 && fh == 270);	// (as it is: each making takes something from it)
	free(fb);
	CHECK(!photo_fit(&(photo_id_t){ PHOTO_CAME, "none.jpg" }, 4000, 800, false, &fn, &fw, &fh, fname, sizeof(fname)));
	// ... which is among the photos too, is shown, isn't turned, and goes over the P4's own link as a JPEG
	photo_look();
	work();
	photo_id_t wid = { PHOTO_CAME, "there.webp" };
	CHECK(photo_count() == 5 && photo_find(&wid) >= 0 && photo_get(photo_find(&wid), &p) && p.ok && p.i.w == 480 && !photo_turns(&wid) && photo_turns(&id));
	(void)photo_thumb(&wid, 160, 120, true, got, NULL);
	work();
	CHECK(photo_thumb(&wid, 160, 120, true, got, NULL) == PIC_HERE && drew.w == 160 && drew.h == 120);
	photo_pack_t pk[PHOTO_PACKS];
	(void)photo_packs(&wid, true, pk);
	work();
	CHECK(photo_packs(&wid, true, pk) == 2 && pk[0].w == 480 && pk[1].w == 320 && pk[1].bytes > 1000);
	photo_packs_done();
	CHECK(photo_delete(&wid) && photo_count() == 4);
	free(wb);
	free(sc.rgb);
	free(nj);
	free(noise.rgb);

	// others' photos, over the link
	uint8_t *msg = malloc(INBOX_HEAD_MAX + n);
	static const char *const names[4] = { "ZL2TDK_20261223-180000.jpg", "PXL_20250704_080910123.MP.jpeg", "notes.txt",
					     "ZL2TDK_20261223-180000.jpg" };
	im_t im = im_new(512, 288, 0);
	pic_info_t say = about;
	size_t sn = 0;
	uint8_t *sent = with_mark(&im, &say, true, NULL, 0, &sn);
	CHECK(sn < n);
	for (int k = 0; k < 4; k++) {
		uint32_t h = inbox_file_begin(names[k], msg);
		memcpy(msg + h, sent, sn);
		inbox_file_end(msg, (uint32_t)sn);
		aprs_on_deliver("ZL2TDK-7", "ZL0TST-7", TL_PT_FILE, msg, h + (uint32_t)sn, 3, -90);
	}
	photo_look();
	static char js[9000];		// (the phone app asks before these have been looked into)
	CHECK(photo_work() && companion_photos_json(js, sizeof(js), 0) && strstr(js, "\"ok\":null") && strstr(js,
	      "\"ok\":true"));
	work();
	CHECK(companion_photos_json(js, sizeof(js), 0) && !strstr(js, "\"ok\":null"));
	CHECK(photo_count() == 7 && msg_count() == 4);
	CHECK(photo_get(0, &p) && p.id.came && p.i.pos && !strcmp(p.i.who, "ZL0TST-7"));
	CHECK(photo_of_line(msg_at(3)->text, &id) && id.came && !strcmp(id.name, names[0]));
	CHECK(photo_of_line(msg_at(2)->text, &id) && !strcmp(id.name, names[1]));	// a name too long for the line
	CHECK(!photo_of_line(msg_at(1)->text, &id));
	CHECK(photo_of_line(msg_at(0)->text, &id) && photo_find(&id) >= 0);
	CHECK(!photo_of_line("File a.jpg didn't arrive whole", &id) && !photo_of_line("See you there", &id) &&
	      !photo_of_line("File , 3 B: inbox/", &id) && !photo_of_line("File x.jpg, 3 B: nowhere to keep it", &id));

	// small ones: the same middle, upright
	CHECK(photo_get(2, &p));
	drew.n = 0;
	CHECK(photo_thumb(&p.id, 160, 120, true, got, NULL) == PIC_COMING && !drew.n);
	work();
	CHECK(photo_thumb(&p.id, 160, 120, true, got, NULL) == PIC_HERE && drew.n == 1 && drew.w == 160 && drew.h == 120);
	photo_get(photo_find(&(photo_id_t){ false, "20261223-164512.jpg" }), &p);
	(void)photo_thumb(&p.id, 300, 300, false, got, NULL);
	work();
	CHECK(photo_thumb(&p.id, 300, 300, false, got, NULL) == PIC_HERE && drew.w == 169 && drew.h == 300);
	(void)photo_thumb(&p.id, 200, 200, false, got, NULL);
	sim_ms += 5000;				// scrolled past before it was made
	work();
	drew.n = 0;
	CHECK(photo_thumb(&p.id, 200, 200, false, got, NULL) == PIC_COMING && !drew.n);
	for (int i = 0; i < 300; i++) {		// and more than there is room to keep
		photo_get(i % photo_count(), &p);
		(void)photo_thumb(&p.id, 150 + i, 260, i & 1, got, NULL);
		if (i % 7 == 0)
			work();
	}
	work();
	photo_trim();

	// one big: roughly, then sharp, then turned in its file
	photo_id_t mine = { false, "20261223-174512.jpg" };
	photo_view(&mine, 540, 960, 0);
	CHECK(photo_view_draw(got, NULL) == PIC_COMING);
	CHECK(photo_work() && photo_view_draw(got, NULL) == PIC_HERE && drew.w == 540 && drew.h == 304);
	work();
	photo_view(&mine, 540, 960, 1);
	work();
	CHECK(photo_view_draw(got, NULL) == PIC_HERE && drew.w == 540 && drew.h == 960);
	photo_turn(&mine);
	work();
	CHECK(photo_get(photo_find(&mine), &p) && p.i.turn == 1);
	photo_view(&mine, 540, 960, 0);
	work();
	CHECK(photo_view_draw(got, NULL) == PIC_HERE && drew.w == 540 && drew.h == 960);
	photo_id_t theirs = { true, "ZL2TDK_20261223-180000.jpg" };	// this one's file had no place for it
	for (int k = 1; k <= 5; k++) {
		photo_turn(&theirs);
		work();
		CHECK(photo_get(photo_find(&theirs), &p) && p.ok && p.i.turn == (k & 3) && p.i.pos && !strcmp(p.i.who, "ZL0TST-7") &&
		      p.i.year == 2026 && p.i.w == 512);
	}
	photo_view(NULL, 0, 0, 0);

	// packed to send
	photo_pack_t k4[PHOTO_PACKS];
	photo_id_t first = { false, "20261223-174512-2.jpg" };
	CHECK(photo_packs(&first, true, k4) == 0);
	work();
	CHECK(photo_packs(&first, true, k4) == 4 && k4[0].w == 1280 && k4[1].w == 800 && k4[2].w == 512 && k4[3].w == 320 &&
	      k4[3].h == 180);
	for (int i = 0; i < 4; i++)
		CHECK(k4[i].bytes > 1500 && k4[i].bytes < 200000 && (!i || k4[i].bytes < k4[i - 1].bytes));
	uint32_t marked = k4[3].bytes;
	(void)photo_packs(&first, false, k4);
	work();
	CHECK(photo_packs(&first, false, k4) == 4 && marked - k4[3].bytes > 150 && marked - k4[3].bytes < 400);
	int job = 0;
	CHECK(photo_send(3, "ZL2TDK-7", &job) == COMP_OK && job > 0);
	CHECK(photo_send(3, "nobody", &job) == COMP_E_CALL && photo_send(9, "ZL2TDK-7", &job) == COMP_E_EMPTY);
	photo_packs_done();
	CHECK(photo_send(3, "ZL2TDK-7", &job) == COMP_E_EMPTY);
	photo_id_t tall = { false, "20261223-164512.jpg" };
	(void)photo_packs(&tall, true, k4);
	work();
	CHECK(photo_packs(&tall, true, k4) == 4 && k4[0].w == 720 && k4[0].h == 1280 && k4[3].w == 180);
	photo_id_t was_small = { true, "1-ZL2TDK_20261223-180000.jpg" };
	(void)photo_packs(&was_small, true, k4);
	work();
	CHECK(photo_packs(&was_small, true, k4) == 2 && k4[0].w == 512 && k4[0].bytes <= sn && k4[1].w == 320);
	photo_packs_done();

	// for SSTV
	CHECK(!photo_tv(&first, 320, 256, "ZL0TST-7 23 Dec 17:45"));
	work();
	const uint8_t *tv = photo_tv(&first, 320, 256, "ZL0TST-7 23 Dec 17:45");
	CHECK(tv != NULL);
	int white = 0;
	for (int i = 0; tv && i < 320 * 28; i++)
		white += tv[3 * i] > 200;
	CHECK(white > 300 && white < 320 * 14);
	CHECK(!photo_tv(NULL, 0, 0, ""));

	// broken ones: they are listed, and say they can't be shown
	snprintf(path2, sizeof(path2), "%s/photos/20261224-000001.jpg", sd);
	copy_file(path, path2, n / 2);
	snprintf(path2, sizeof(path2), "%s/photos/20261224-000002.jpg", sd);
	copy_file("/dev/null", path2, 0);
	snprintf(path2, sizeof(path2), "%s/photos/20261224-000003.jpg", sd);
	copy_file("/proc/self/exe", path2, 0);
	photo_look();
	work();
	CHECK(photo_count() == 10 && photo_get(0, &p) && !strcmp(p.id.name, "20261224-000003.jpg") && p.known && !p.ok);
	CHECK(photo_get(1, &p) && !p.ok && photo_get(2, &p) && p.ok);
	for (int i = 0; i < 3; i++) {
		photo_get(i, &p);
		(void)photo_thumb(&p.id, 160, 120, true, got, NULL);
		photo_view(&p.id, 540, 960, 0);
		(void)photo_packs(&p.id, true, k4);
		(void)photo_tv(&p.id, 320, 256, "");
		work();
		if (i < 2)
			CHECK(photo_thumb(&p.id, 160, 120, true, got, NULL) == PIC_NONE && photo_view_draw(got, NULL) == PIC_NONE);
		CHECK(photo_packs(&p.id, true, k4) == -1 && !photo_tv(&p.id, 320, 256, ""));
		photo_turn(&p.id);
		work();
		CHECK(photo_get(i, &p) && p.ok == (i == 2));
	}
	photo_view(NULL, 0, 0, 0);
	photo_packs_done();
	(void)photo_tv(NULL, 0, 0, "");

	// one that couldn't be read, that once, isn't given up for good: it is looked into again as the photos are listed again, and shown
	snprintf(path2, sizeof(path2), "%s/photos/20261224-000004.jpg", sd);
	f = fopen(path2, "wb");
	for (size_t i = 0; f && i < n; i++)
		fputc(0, f);
	CHECK(f && fclose(f) == 0);
	photo_look();
	work();
	photo_id_t once = { false, "20261224-000004.jpg" };
	CHECK(photo_get(photo_find(&once), &p) && p.known && !p.ok);
	copy_file(path, path2, 0);
	photo_look();
	work();
	CHECK(photo_get(photo_find(&once), &p) && p.known && p.ok && p.i.w == CAM_W);
	CHECK(photo_delete(&once));

	// there isn't the memory for one whole: it is asked for elsewhere, once, and what was wanted is made if some comes of that
	{
		size_t bn2 = 0;
		int bw, bh;
		uint8_t *b;
		photo_try_room = 600000;
		CHECK(!photo_jpeg(&first, 256u * 1024u, 1280, &bn2, &bw, &bh));
		photo_short(gives_none);
		CHECK(!photo_jpeg(&first, 256u * 1024u, 1280, &bn2, &bw, &bh) && gave > 0);
		photo_short(gives);
		gave = 0;
		b = photo_jpeg(&first, 256u * 1024u, 1280, &bn2, &bw, &bh);
		CHECK(b && bw == 1280 && bh == 720 && bn2 > 10000 && gave == 1);
		free(b);
		photo_try_room = 300000;
		photo_view(&first, 540, 960, 0);
		work();
		CHECK(photo_view_draw(got, NULL) == PIC_HERE && drew.w == 540 && drew.h == 304 && gave == 2);
		photo_view(NULL, 0, 0, 0);
		photo_try_room = 300000;
		(void)photo_packs(&first, true, k4);
		work();
		CHECK(photo_packs(&first, true, k4) == 4 && gave == 3);
		photo_packs_done();
		photo_short(NULL);
		photo_try_room = 0;
	}

	// for the phone app: the list, and each one's bytes
	size_t jn = companion_photos_json(js, sizeof(js), 0);
	CHECK(jn && js[jn - 1] == '}' && strstr(js, "\"total\":10,") && strstr(js,
	      "\"name\":\"20261223-174512-2.jpg\",\"in\":false") &&
	      strstr(js, "\"lat\":-39.20100,\"lon\":175.56000") && strstr(js, "\"who\":\"ZL0TST-7\"") && strstr(js,
	      "\"ok\":false"));
	if (out && jn) {
		f = fopen(out, "w");
		if (f) {
			fwrite(js, 1, jn, f);
			fclose(f);
		}
	}
	CHECK(companion_photos_json(js, 700, 0) == 0 && companion_photos_json(js, sizeof(js), 9) && strstr(js,
	      "photo-0001.jpg") &&
	      companion_photos_json(js, sizeof(js), 50) && strstr(js, "\"photos\":[]}"));
	CHECK(companion_json(js, sizeof(js)) && strstr(js, ",\"photos\":10,"));
	uint32_t bytes = 0, all = 0;
	uint8_t two[2] = { 0, 0 };
	f = photo_open(&first, true, &bytes);
	CHECK(f && fread(two, 1, 2, f) == 2 && two[0] == 0xFF && two[1] == 0xD8 && bytes > 1000 && bytes < 40000);
	if (f)
		fclose(f);
	f = photo_open(&first, false, &all);
	CHECK(f && fread(two, 1, 2, f) == 2 && two[0] == 0xFF && two[1] == 0xD8 && all > 20000 && all > bytes);
	if (f)
		fclose(f);
	f = photo_open(&theirs, true, &bytes);	// one without a small copy: all of it
	CHECK(f && bytes > 5000);
	if (f)
		fclose(f);
	CHECK(!photo_open(&(photo_id_t){ false, "../inbox/notes.txt" }, false, &bytes) &&
	      !photo_open(&(photo_id_t){ true, "notes.txt" }, false, &bytes) && !photo_open(&(photo_id_t){ false, "" },
	      false, &bytes));

	// gone
	CHECK(photo_delete(&mine) && !photo_delete(&mine) && photo_find(&mine) < 0 && photo_count() == 9);
	photo_look();
	work();
	CHECK(photo_count() == 9);

	// without a card: in the radio's own flash, and only so many
	char flash[] = "/tmp/photos", cmd[400];
	bool there = access(flash, F_OK) == 0;
	if (!there) {				// (hw_flash_root is /tmp here)
		sim_sd_in = false;
		photo_look();
		work();
		at = (shot_t){ .t = 851316312u, .alt = PIC_ALT_NONE };
		int saved = 0;
		for (int i = 0; i < PHOTOS_FLASH + 2; i++, at.t += 60) {
			CHECK(photo_take(&at));
			work();
			saved += photo_taken(&id, why, sizeof(why)) == SHOT_SAVED;
		}
		CHECK(saved == PHOTOS_FLASH && photo_taken(NULL, why, sizeof(why)) == SHOT_FAILED && strstr(why, "card") &&
		      files_in(flash) == PHOTOS_FLASH);
		CHECK(!sim_cam_held());
		sim_sd_in = true;
		snprintf(cmd, sizeof(cmd), "rm -rf %s", flash);
		CHECK(system(cmd) == 0);
	}
	// a card that can't be written to
	photo_look();
	work();
	snprintf(cmd, sizeof(cmd), "rm -rf %s/photos && echo x > %s/photos", sd, sd);
	CHECK(system(cmd) == 0);
	at.t = 851316312u;
	CHECK(photo_take(&at));
	work();
	CHECK(photo_taken(NULL, why, sizeof(why)) == SHOT_FAILED && why[0] && !sim_cam_held());
	hw_cam(false);
	photo_trim();
	free(msg);
	free(sent);
	free(im.rgb);
	snprintf(cmd, sizeof(cmd), "rm -rf %s", sd);
	CHECK(system(cmd) == 0);
}

int main(int argc, char **argv)
{
	srand(7);
	out = argc > 1 ? argv[1] : NULL;
	settings_load();
	snprintf(S.call, sizeof(S.call), "ZL0TST");
	S.ssid = 7;
	S.radio_on = true;
	tnb_glue_init();
	navigate_init(0);
	radio_start();
	test_pack();
	test_mark();
	test_sizes();
	test_broken();
	test_webp();
	test_tune();
	test_sstv();
	test_store();
	printf("photo: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
