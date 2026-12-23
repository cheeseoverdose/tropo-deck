// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Written from ITU-T T.81 (the JPEG standard): the tables are its Annex K's, the transform is the one of Arai, Agui and
// Nakajima, which leaves its scale factors to be taken up in the division that follows
#include "jpgenc.h"
#include <stdlib.h>
#include <string.h>

// ---- The standard's tables ----------------------------------------------------------------------------------------
static const uint8_t zigzag[64] = {	// where each coefficient, in the order they are written, is in the square
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55,
	62, 63 };
static const uint8_t quant[2][64] = {	// brightness and color, as they are in the square
	{ 16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51,
	  87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101,
	  72, 92, 95, 98, 112, 100, 103, 99 },
	{ 17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99,
	  99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
	  99, 99, 99, 99, 99 } };

typedef struct { uint8_t bits[16], val[162]; int n; } huff_t;	// how many codes of each length, and what they stand for
static const huff_t std_dc[2] = {
	{ { 0, 1, 5, 1, 1, 1, 1, 1, 1 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }, 12 },
	{ { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }, 12 } };
static const huff_t std_ac[2] = {
	{ { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7D },
	  { 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14,
	    0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09,
	    0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A,
	    0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65,
	    0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88,
	    0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9,
	    0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA,
	    0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA,
	    0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA }, 162 },
	{ { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 },
	  { 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32,
	    0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0, 0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16,
	    0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39,
	    0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64,
	    0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86,
	    0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
	    0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8,
	    0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9,
	    0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA }, 162 } };

// ---- At work ------------------------------------------------------------------------------------------------------
typedef struct { uint16_t code[256]; uint8_t len[256]; } codes_t;
typedef struct {
	const jpg_enc_t *e;
	float div[2][64];		// what each coefficient is multiplied by: one over its step, and the transform's scale
	uint8_t q[2][64];
	huff_t dc[2], ac[2];
	codes_t cdc[2], cac[2];
	uint32_t fdc[2][256], fac[2][256];	// counting: how often each comes
	bool counting, ok;
	int last[3];			// the average of each color's square before this one
	uint32_t acc;			// bits waiting, at the top
	int nacc;
	uint8_t buf[1024];
	size_t nbuf;
} enc_t;

static void flush(enc_t *s)
{
	if (s->nbuf && s->ok)
		s->ok = s->e->put(s->e->ctx, s->buf, s->nbuf);
	s->nbuf = 0;
}

static inline void byte(enc_t *s, uint8_t b)
{
	s->buf[s->nbuf++] = b;
	if (s->nbuf == sizeof(s->buf))
		flush(s);
}

static void word(enc_t *s, unsigned v) { byte(s, (uint8_t)(v >> 8)); byte(s, (uint8_t)v); }

static inline void put_bits(enc_t *s, uint32_t v, int n)	// up to 16 of them
{
	s->acc |= v << (32 - s->nacc - n);
	s->nacc += n;
	while (s->nacc >= 8) {
		uint8_t b = (uint8_t)(s->acc >> 24);
		byte(s, b);
		if (b == 0xFF)
			byte(s, 0);	// or it would be taken for a marker
		s->acc <<= 8;
		s->nacc -= 8;
	}
}

static void make_codes(const huff_t *h, codes_t *c)
{
	unsigned code = 0;
	int k = 0;
	memset(c, 0, sizeof(*c));
	for (int len = 1; len <= 16; len++, code <<= 1)
		for (int i = 0; i < h->bits[len - 1]; i++, k++) {
			c->code[h->val[k]] = (uint16_t)code++;
			c->len[h->val[k]] = (uint8_t)len;
		}
}

// The best codes for symbols that come this often (T.81, K.2): none longer than 16 bits, and none all ones
static void best_codes(uint32_t f[257], huff_t *h)
{
	int size[257] = { 0 }, next[257];
	uint8_t bits[260] = { 0 };
	for (int i = 0; i < 257; i++)
		next[i] = -1;
	f[256] = 1;			// a symbol nobody has, so that the code of all ones isn't given to one
	for (;;) {
		int a = -1, b = -1;	// the two that come least
		for (int i = 0; i < 257; i++)
			if (f[i] && (a < 0 || f[i] <= f[a]))
				a = i;
		for (int i = 0; i < 257; i++)
			if (f[i] && i != a && (b < 0 || f[i] <= f[b]))
				b = i;
		if (b < 0)
			break;
		f[a] += f[b];
		f[b] = 0;
		for (size[a]++; next[a] >= 0; size[a]++)
			a = next[a];
		next[a] = b;
		for (size[b]++; next[b] >= 0; size[b]++)
			b = next[b];
	}
	for (int i = 0; i < 257; i++)
		if (size[i])
			bits[size[i]]++;
	for (int i = 256; i > 16; i--)
		while (bits[i]) {	// two of the longest go, one of them up a place, the other under one that was shorter
			int j = i - 2;
			while (!bits[j])
				j--;
			bits[i] = (uint8_t)(bits[i] - 2);
			bits[i - 1]++;
			bits[j + 1] = (uint8_t)(bits[j + 1] + 2);
			bits[j]--;
		}
	int last = 16;
	while (!bits[last])
		last--;
	bits[last]--;			// nobody's symbol
	memcpy(h->bits, bits + 1, 16);
	h->n = 0;
	for (int len = 1; len < 257; len++)
		for (int i = 0; i < 256; i++)
			if (size[i] == len)
				h->val[h->n++] = (uint8_t)i;
}

// ---- One square of 8 x 8 ------------------------------------------------------------------------------------------
static inline void dct8(float *d, int step)
{
	float a0 = d[0] + d[7 * step], a7 = d[0] - d[7 * step], a1 = d[step] + d[6 * step], a6 = d[step] - d[6 * step];
	float a2 = d[2 * step] + d[5 * step], a5 = d[2 * step] - d[5 * step];
	float a3 = d[3 * step] + d[4 * step], a4 = d[3 * step] - d[4 * step];
	float b0 = a0 + a3, b3 = a0 - a3, b1 = a1 + a2, b2 = a1 - a2;
	d[0] = b0 + b1;
	d[4 * step] = b0 - b1;
	float z1 = (b2 + b3) * 0.707106781f;
	d[2 * step] = b3 + z1;
	d[6 * step] = b3 - z1;
	b0 = a4 + a5;
	b1 = a5 + a6;
	b2 = a6 + a7;
	float z5 = (b0 - b2) * 0.382683433f, z2 = 0.541196100f * b0 + z5, z4 = 1.306562965f * b2 + z5, z3 = b1 * 0.707106781f;
	float z11 = a7 + z3, z13 = a7 - z3;
	d[5 * step] = z13 + z2;
	d[3 * step] = z13 - z2;
	d[step] = z11 + z4;
	d[7 * step] = z11 - z4;
}

static inline int width_of(int v)	// how many bits it takes to say v
{
	unsigned a = (unsigned)(v < 0 ? -v : v);
	int n = 0;
	while (a) {
		n++;
		a >>= 1;
	}
	return n;
}

static void square(enc_t *s, float *d, int comp)
{
	int t = comp ? 1 : 0, c[64];
	for (int i = 0; i < 8; i++)
		dct8(d + 8 * i, 1);
	for (int i = 0; i < 8; i++)
		dct8(d + i, 8);
	for (int i = 0; i < 64; i++) {
		float v = d[zigzag[i]] * s->div[t][zigzag[i]];
		c[i] = (int)(v + 16384.5f) - 16384;	// to the nearest
	}
	int diff = c[0] - s->last[comp], n = width_of(diff);
	s->last[comp] = c[0];
	if (s->counting) {
		s->fdc[t][n]++;
	} else {
		put_bits(s, s->cdc[t].code[n], s->cdc[t].len[n]);
		if (n)
			put_bits(s, (uint32_t)(diff < 0 ? diff - 1 : diff) & ((1u << n) - 1), n);
	}
	int run = 0;
	for (int i = 1; i < 64; i++) {
		if (!c[i]) {
			run++;
			continue;
		}
		for (; run > 15; run -= 16) {
			if (s->counting)
				s->fac[t][0xF0]++;
			else
				put_bits(s, s->cac[t].code[0xF0], s->cac[t].len[0xF0]);
		}
		n = width_of(c[i]);
		int sym = run << 4 | n;
		if (s->counting) {
			s->fac[t][sym]++;
		} else {
			put_bits(s, s->cac[t].code[sym], s->cac[t].len[sym]);
			put_bits(s, (uint32_t)(c[i] < 0 ? c[i] - 1 : c[i]) & ((1u << n) - 1), n);
		}
		run = 0;
	}
	if (run) {
		if (s->counting)
			s->fac[t][0]++;
		else
			put_bits(s, s->cac[t].code[0], s->cac[t].len[0]);
	}
}

// ---- The picture --------------------------------------------------------------------------------------------------
static void picture(enc_t *s, uint8_t *rgb)
{
	int w = s->e->w, h = s->e->h;
	memset(s->last, 0, sizeof(s->last));
	for (int y = 0; y < h && s->ok; y += 16) {
		int n = h - y < 16 ? h - y : 16;
		s->e->rows(s->e->ctx, y, n, rgb);
		for (int x = 0; x < w; x += 16) {
			float lum[4][64], cb[64], cr[64];
			memset(cb, 0, sizeof(cb));
			memset(cr, 0, sizeof(cr));
			for (int j = 0; j < 16; j++) {
				const uint8_t *row = rgb + (size_t)(j < n ? j : n - 1) * (size_t)w * 3;	// past the edge: the edge again
				for (int i = 0; i < 16; i++) {
					const uint8_t *p = row + (size_t)(x + i < w ? x + i : w - 1) * 3;
					float r = p[0], g = p[1], b = p[2];
					lum[(j >> 3) * 2 + (i >> 3)][(j & 7) * 8 + (i & 7)] = 0.299f * r + 0.587f * g + 0.114f * b - 128.0f;
					int k = (j >> 1) * 8 + (i >> 1);
					cb[k] += -0.168736f * r - 0.331264f * g + 0.5f * b;
					cr[k] += 0.5f * r - 0.418688f * g - 0.081312f * b;
				}
			}
			for (int k = 0; k < 64; k++) {
				cb[k] *= 0.25f;
				cr[k] *= 0.25f;
			}
			for (int k = 0; k < 4; k++)
				square(s, lum[k], 0);
			square(s, cb, 1);
			square(s, cr, 2);
		}
	}
}

static void put_table(enc_t *s, int id, const huff_t *h)
{
	word(s, 0xFFC4);
	word(s, 19u + (unsigned)h->n);
	byte(s, (uint8_t)id);
	for (int i = 0; i < 16; i++)
		byte(s, h->bits[i]);
	for (int i = 0; i < h->n; i++)
		byte(s, h->val[i]);
}

static void head(enc_t *s)
{
	const jpg_enc_t *e = s->e;
	word(s, 0xFFD8);
	if (e->app1 && e->app1_n) {	// (a file with an EXIF segment starts with that one, not with JFIF's)
		for (size_t i = 0; i < e->app1_n; i++)
			byte(s, e->app1[i]);
	} else {
		static const uint8_t jfif[18] = { 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0 };
		for (unsigned i = 0; i < sizeof(jfif); i++)
			byte(s, jfif[i]);
	}
	for (int t = 0; t < 2; t++) {
		word(s, 0xFFDB);
		word(s, 67);
		byte(s, (uint8_t)t);
		for (int i = 0; i < 64; i++)
			byte(s, s->q[t][zigzag[i]]);
	}
	word(s, 0xFFC0);
	word(s, 17);
	byte(s, 8);
	word(s, (unsigned)e->h);
	word(s, (unsigned)e->w);
	byte(s, 3);
	for (int c = 0; c < 3; c++) {
		byte(s, (uint8_t)(c + 1));
		byte(s, c ? 0x11 : 0x22);
		byte(s, c ? 1 : 0);
	}
	for (int t = 0; t < 2; t++) {
		put_table(s, t, &s->dc[t]);
		put_table(s, 0x10 | t, &s->ac[t]);
	}
	word(s, 0xFFDA);
	word(s, 12);
	byte(s, 3);
	for (int c = 0; c < 3; c++) {
		byte(s, (uint8_t)(c + 1));
		byte(s, c ? 0x11 : 0x00);
	}
	byte(s, 0);
	byte(s, 63);
	byte(s, 0);
}

bool jpg_encode(const jpg_enc_t *e)
{
	if (e->w < 1 || e->h < 1 || e->w > JPG_SIDE_MAX || e->h > JPG_SIDE_MAX)
		return false;
	enc_t *s = calloc(1, sizeof(*s));
	uint8_t *rgb = malloc((size_t)e->w * 3 * 16);
	if (!s || !rgb) {
		free(s);
		free(rgb);
		return false;
	}
	s->e = e;
	s->ok = true;
	int quality = e->quality < 1 ? 1 : e->quality > 100 ? 100 : e->quality;
	int scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
	static const float aan[8] = { 1.0f, 1.387039845f, 1.306562965f, 1.175875602f, 1.0f, 0.785694958f, 0.541196100f,
				     0.275899379f };
	for (int t = 0; t < 2; t++) {
		for (int i = 0; i < 64; i++) {
			int q = (quant[t][i] * scale + 50) / 100;
			s->q[t][i] = (uint8_t)(q < 1 ? 1 : q > 255 ? 255 : q);
			s->div[t][i] = 1.0f / ((float)s->q[t][i] * aan[i >> 3] * aan[i & 7] * 8.0f);
		}
		s->dc[t] = std_dc[t];
		s->ac[t] = std_ac[t];
	}
	if (e->tight) {
		uint32_t f[257];
		s->counting = true;
		picture(s, rgb);
		s->counting = false;
		for (int t = 0; t < 2; t++) {
			memcpy(f, s->fdc[t], sizeof(s->fdc[t]));
			best_codes(f, &s->dc[t]);
			memcpy(f, s->fac[t], sizeof(s->fac[t]));
			best_codes(f, &s->ac[t]);
		}
	}
	for (int t = 0; t < 2; t++) {
		make_codes(&s->dc[t], &s->cdc[t]);
		make_codes(&s->ac[t], &s->cac[t]);
	}
	head(s);
	picture(s, rgb);
	if (s->nacc)
		put_bits(s, (1u << (8 - s->nacc)) - 1, 8 - s->nacc);	// the last byte is filled up with ones
	word(s, 0xFFD9);
	flush(s);
	bool ok = s->ok;
	free(s);
	free(rgb);
	return ok;
}

// ---- Into memory --------------------------------------------------------------------------------------------------
typedef struct {
	const jpg_enc_t *e;
	uint8_t *b;
	size_t n, room, max;
} mem_t;

static void mem_rows(void *ctx, int y, int n, uint8_t *rgb)
{
	const mem_t *m = ctx;
	m->e->rows(m->e->ctx, y, n, rgb);
}

static bool mem_put(void *ctx, const uint8_t *d, size_t n)
{
	mem_t *m = ctx;
	if (m->n + n > m->max)
		return false;
	if (m->n + n > m->room) {
		size_t room = m->room ? m->room * 2 : 8192;
		if (room < m->n + n)
			room = m->n + n;
		uint8_t *b = realloc(m->b, room);
		if (!b)
			return false;
		m->b = b;
		m->room = room;
	}
	memcpy(m->b + m->n, d, n);
	m->n += n;
	return true;
}

bool jpg_encode_mem(jpg_enc_t e, size_t max, uint8_t **out, size_t *out_n)
{
	mem_t m = { .e = &e, .max = max };
	jpg_enc_t in = e;
	in.rows = mem_rows;
	in.put = mem_put;
	in.ctx = &m;
	*out = NULL;
	*out_n = 0;
	if (!jpg_encode(&in)) {
		free(m.b);
		return false;
	}
	*out = m.b;
	*out_n = m.n;
	return true;
}
