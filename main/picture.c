// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "picture.h"
#include "jpgdec.h"
#include <stdlib.h>
#include <string.h>

// ---- Reading what a file says ---------------------------------------------------------------------------------------
// The file is looked at through a window: what is asked for is all near its start, a few bytes at a time
typedef struct {
	pic_read_t read;
	void *ctx;
	uint32_t at;
	size_t n;
	uint8_t b[1024];
	bool big;			// the TIFF part has its high bytes first
	uint32_t tiff, end;		// where that part starts, and where its segment ends
} win_t;

static bool look(win_t *w, uint32_t at, uint8_t *out, size_t n)
{
	if (n > sizeof(w->b) || at > 0x7FFFFFFFu)
		return false;
	if (at < w->at || at + n > w->at + w->n) {
		w->at = at;
		w->n = w->read(w->ctx, at, w->b, sizeof(w->b));
		if (w->n > sizeof(w->b))
			w->n = 0;
		if (w->n < n)
			return false;
	}
	memcpy(out, w->b + (at - w->at), n);
	return true;
}

static uint32_t num(const win_t *w, const uint8_t *b, int n)
{
	uint32_t v = 0;
	for (int i = 0; i < n; i++)
		v |= (uint32_t)b[i] << 8 * (w->big ? n - 1 - i : i);
	return v;
}

// n bytes of the TIFF part, at off from its start: only inside it
static bool tiff(win_t *w, uint32_t off, uint8_t *out, size_t n)
{
	return off < w->end - w->tiff && n <= w->end - w->tiff - off && look(w, w->tiff + off, out, n);
}

typedef struct { uint16_t tag, type; uint32_t count, val, at; } ent_t;	// at: where its value is, from the TIFF part's start
static const uint8_t type_size[13] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8 };

static bool entry(win_t *w, uint32_t ifd, int i, ent_t *e)
{
	uint8_t b[12];
	if (!tiff(w, ifd + 2u + 12u * (uint32_t)i, b, 12))
		return false;
	e->tag = (uint16_t)num(w, b, 2);
	e->type = (uint16_t)num(w, b + 2, 2);
	e->count = num(w, b + 4, 4);
	if (e->type == 0 || e->type > 12 || e->count > 65536u)
		return true;		// nothing that is looked for: passed over
	uint32_t n = type_size[e->type] * e->count;
	e->at = n <= 4 ? ifd + 2u + 12u * (uint32_t)i + 8u : num(w, b + 8, 4);
	e->val = num(w, b + 8, type_size[e->type] < 4 ? type_size[e->type] : 4);
	return true;
}

static int entries(win_t *w, uint32_t ifd)
{
	uint8_t b[2];
	if (ifd < 8 || !tiff(w, ifd, b, 2))
		return 0;
	int n = (int)num(w, b, 2);
	return n > 200 ? 0 : n;
}

static uint8_t turn_of(win_t *w)	// which way up it says it is, in the first list of what a camera writes beside a photo
{
	uint8_t b[8];
	if (!look(w, w->tiff, b, 8) || !((b[0] == 'I' && b[1] == 'I') || (b[0] == 'M' && b[1] == 'M')))
		return 0;
	w->big = b[0] == 'M';
	if (num(w, b + 2, 2) != 42)
		return 0;
	const uint32_t ifd = num(w, b + 4, 4);
	const int n = entries(w, ifd);
	for (int i = 0; i < n; i++) {
		ent_t e = { 0 };
		if (!entry(w, ifd, i, &e))
			return 0;
		// 1 upright, 6 a quarter turn, 3 half, 8 three; the even ones are the same seen in a mirror, which nothing makes
		if (e.tag == 0x0112 && e.type == 3 && e.count == 1)
			return e.val == 6 || e.val == 5 ? 1 : e.val == 3 || e.val == 4 ? 2 : e.val == 8 || e.val == 7 ? 3 : 0;
	}
	return 0;
}

bool pic_info(pic_read_t read, void *ctx, pic_info_t *p)
{
	memset(p, 0, sizeof(*p));
	win_t w = { .read = read, .ctx = ctx };
	uint8_t b[16];
	if (!look(&w, 0, b, 2) || b[0] != 0xFF || b[1] != 0xD8)
		return false;
	uint32_t at = 2;
	bool told = false;
	for (int i = 0; i < 100; i++) {		// a segment at a time, to the one that has the picture's sides
		if (!look(&w, at, b, 4) || b[0] != 0xFF)
			return false;
		if (b[1] == 0xFF) {		// (any number of them may come before one)
			at++;
			continue;
		}
		uint32_t len = (uint32_t)b[2] << 8 | b[3];
		uint8_t m = b[1];
		if (len < 2 || m == 0xD9 || m == 0xDA)
			return false;
		if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
			if (len < 8 || !look(&w, at + 4, b, 6))
				return false;
			p->h = (uint16_t)(b[1] << 8 | b[2]);
			p->w = (uint16_t)(b[3] << 8 | b[4]);
			p->plain = m == 0xC0 && b[0] == 8 && (b[5] == 1 || b[5] == 3);
			return p->w && p->h;
		}
		if (m == 0xE1 && len > 16 && !told && look(&w, at + 4, b, 6) && memcmp(b, "Exif\0\0", 6) == 0) {
			told = true;
			w.tiff = at + 10;
			w.end = at + 2 + len;
			p->turn = turn_of(&w);
		}
		if ((m >= 0xE1 && m <= 0xEF) || m == 0xFE)
			p->says = true;
		at += 2 + len;
	}
	return false;
}

// ---- Another size ----------------------------------------------------------------------------------------------------
void pic_fit(int sw, int sh, uint8_t turn, int room_w, int room_h, bool grow, int *w, int *h)
{
	if (turn & 1) {
		int t = sw;
		sw = sh;
		sh = t;
	}
	if (sw < 1 || sh < 1) {
		*w = *h = 1;
		return;
	}
	if (!grow && sw <= room_w && sh <= room_h) {
		*w = sw;
		*h = sh;
		return;
	}
	*w = room_w;
	*h = (int)(((int64_t)sh * room_w + sw / 2) / sw);
	if (*h > room_h) {
		*h = room_h;
		*w = (int)(((int64_t)sw * room_h + sh / 2) / sh);
	}
	*w = *w < 1 ? 1 : *w > room_w ? room_w : *w;
	*h = *h < 1 ? 1 : *h > room_h ? room_h : *h;
}

// Made smaller, each new pixel is the mean of all it covers; made bigger, it is mixed from the two nearest each way.
// Rows go in from the top, so only what is still being added up is kept
struct pic_scale {
	int sw, sh, dw, dh;		// from and to, before the turn
	pic_to_t to;
	int y, out;			// the next row in, the next one out
	uint32_t *sum;			// smaller: the row being added up, three colors
	uint32_t got;			// ... and how much of it there is, in 1/dh of a row
	uint16_t *a, *b;		// bigger: the two last rows in, at the new width
};

pic_scale_t *pic_scale_new(int sw, int sh, const pic_to_t *to)
{
	if (sw < 1 || sh < 1 || to->w < 1 || to->h < 1 || sw > PIC_SIDE_MAX || sh > PIC_SIDE_MAX || to->w > PIC_SIDE_MAX ||
	    to->h > PIC_SIDE_MAX)
		return NULL;
	pic_scale_t *s = calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	s->sw = sw;
	s->sh = sh;
	s->to = *to;
	s->dw = to->turn & 1 ? to->h : to->w;
	s->dh = to->turn & 1 ? to->w : to->h;
	s->sum = calloc((size_t)s->dw * 3, sizeof(uint32_t));
	s->a = calloc((size_t)s->dw * 3, sizeof(uint16_t));
	s->b = calloc((size_t)s->dw * 3, sizeof(uint16_t));
	if (!s->sum || !s->a || !s->b) {
		pic_scale_free(s);
		return NULL;
	}
	return s;
}

void pic_scale_free(pic_scale_t *s)
{
	if (!s)
		return;
	free(s->sum);
	free(s->a);
	free(s->b);
	free(s);
}

static inline void set(const pic_scale_t *s, int x, int y, unsigned r, unsigned g, unsigned b)	// before the turn
{
	int X = x, Y = y;
	switch (s->to.turn & 3) {
	case 1: X = s->to.w - 1 - y; Y = x; break;
	case 2: X = s->to.w - 1 - x; Y = s->to.h - 1 - y; break;
	case 3: X = y; Y = s->to.h - 1 - x; break;
	default: break;
	}
	if (s->to.px) {
		s->to.px[Y * s->to.stride + X] = (uint16_t)((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
	} else {
		uint8_t *p = s->to.rgb + ((size_t)Y * (size_t)s->to.w + (size_t)X) * 3;
		p[0] = (uint8_t)r;
		p[1] = (uint8_t)g;
		p[2] = (uint8_t)b;
	}
}

static void across(const pic_scale_t *s, const uint8_t *rgb, uint16_t *o)	// a row at the new width, 8 bits after the point
{
	int sw = s->sw, dw = s->dw;
	if (dw >= sw) {
		for (int x = 0; x < dw; x++) {
			int64_t at = ((int64_t)(2 * x + 1) * sw * 256) / (2 * dw) - 128;	// the middle of it, 1/256 of a pixel
			int i = at < 0 ? 0 : (int)(at >> 8), f = at < 0 ? 0 : (int)(at & 255), j = i + 1 < sw ? i + 1 : sw - 1;
			for (int c = 0; c < 3; c++)
				o[3 * x + c] = (uint16_t)(rgb[3 * i + c] * (256 - f) + rgb[3 * j + c] * f);
		}
		return;
	}
	// each old pixel is dw wide and each new one sw, counted in the same units
	int x = 0, left = sw;
	uint32_t c0 = 0, c1 = 0, c2 = 0;
	for (int i = 0; i < sw; i++, rgb += 3) {
		int part = dw < left ? dw : left;
		c0 += (uint32_t)part * rgb[0];
		c1 += (uint32_t)part * rgb[1];
		c2 += (uint32_t)part * rgb[2];
		left -= part;
		if (left)
			continue;
		o[3 * x] = (uint16_t)(((uint64_t)c0 * 256u) / (unsigned)sw);
		o[3 * x + 1] = (uint16_t)(((uint64_t)c1 * 256u) / (unsigned)sw);
		o[3 * x + 2] = (uint16_t)(((uint64_t)c2 * 256u) / (unsigned)sw);
		x++;
		int rest = dw - part;
		left = sw - rest;
		c0 = (uint32_t)rest * rgb[0];
		c1 = (uint32_t)rest * rgb[1];
		c2 = (uint32_t)rest * rgb[2];
	}
}

static void row_out(pic_scale_t *s, uint32_t whole)	// the sums, divided by how much went into them
{
	for (int x = 0; x < s->dw; x++) {
		unsigned v[3];
		for (int c = 0; c < 3; c++) {
			uint32_t t = (s->sum[3 * x + c] / whole + 128u) >> 8;
			v[c] = t > 255 ? 255 : t;
		}
		set(s, x, s->out, v[0], v[1], v[2]);
	}
	s->out++;
}

void pic_scale_row(pic_scale_t *s, const uint8_t *rgb)
{
	if (s->y >= s->sh)
		return;
	int sh = s->sh, dh = s->dh, n = 3 * s->dw;
	across(s, rgb, s->b);
	if (dh < sh || (dh == sh && s->dw < s->sw)) {
		uint32_t part = s->got + (uint32_t)dh <= (uint32_t)sh ? (uint32_t)dh : (uint32_t)sh - s->got, rest = (uint32_t)dh - part;
		for (int i = 0; i < n; i++)
			s->sum[i] += part * s->b[i];
		s->got += part;
		if (s->got == (uint32_t)sh && s->out < dh) {
			row_out(s, (uint32_t)sh);
			for (int i = 0; i < n; i++)
				s->sum[i] = rest * s->b[i];
			s->got = rest;
		}
		s->y++;
		return;
	}
	// rows whose middle is above this one's: mixed from the last and this one; after the last, the rest are it alone
	if (!s->y)
		memcpy(s->a, s->b, (size_t)n * sizeof(uint16_t));
	for (; s->out < dh;) {
		int64_t at = ((int64_t)(2 * s->out + 1) * sh * 256) / (2 * dh) - 128;
		int i = at < 0 ? -1 : (int)(at >> 8), f = at < 0 ? 0 : (int)(at & 255);
		if (i >= s->y && s->y < sh - 1)
			break;
		uint32_t up = i < 0 || i >= s->y ? 0 : 256u - (uint32_t)f;	// how much of the row before
		for (int k = 0; k < n; k++)
			s->sum[k] = s->a[k] * up + s->b[k] * (256u - up);
		row_out(s, 256);
	}
	uint16_t *t = s->a;
	s->a = s->b;
	s->b = t;
	s->y++;
}

// ---- Unpacking -------------------------------------------------------------------------------------------------------
#define POOL 12288			// tjpgdcnf.h's fastest way with the code tables, and squares of 16 x 16
typedef struct {
	pic_read_t read;
	void *ctx;
	uint32_t at;
	int w, h;
	uint8_t *band;			// 16 rows, as they fill up from the left
	pic_scale_t *s[PIC_TO_MAX];
	int n;
} job_t;

static size_t in_fn(JDEC *jd, uint8_t *buf, size_t n)
{
	job_t *j = jd->device;
	if (buf)
		n = j->read(j->ctx, j->at, buf, n);
	j->at += (uint32_t)n;
	return n;
}

static int out_fn(JDEC *jd, void *bitmap, JRECT *r)
{
	job_t *j = jd->device;
	const uint8_t *px = bitmap;
	size_t row = (size_t)j->w * 3, w = (size_t)(r->right - r->left + 1) * 3;
	if (r->right >= j->w || r->bottom >= j->h || r->bottom - r->top >= 16)
		return 0;
	for (int y = r->top; y <= r->bottom; y++, px += w)
		memcpy(j->band + (size_t)(y - r->top) * row + (size_t)r->left * 3, px, w);
	if (r->right == j->w - 1)			// the band is whole
		for (int y = r->top; y <= r->bottom; y++)
			for (int k = 0; k < j->n; k++)
				pic_scale_row(j->s[k], j->band + (size_t)(y - r->top) * row);
	return 1;
}

bool pic_draw(pic_read_t read, void *ctx, const pic_to_t *to, int n)
{
	JDEC jd;
	job_t j = { .read = read, .ctx = ctx, .n = n };
	bool ok = false;
	void *pool = malloc(POOL);
	if (n < 1 || n > PIC_TO_MAX || !pool || jd_prepare(&jd, in_fn, pool, POOL, &j) != JDR_OK || jd.width < 1 || jd.height < 1 ||
	    jd.width > PIC_SIDE_MAX || jd.height > PIC_SIDE_MAX)
		goto out;
	j.w = jd.width;
	j.h = jd.height;
	j.band = malloc((size_t)j.w * 16 * 3);
	ok = j.band != NULL;
	for (int k = 0; k < n; k++)
		ok = (j.s[k] = pic_scale_new(j.w, j.h, &to[k])) != NULL && ok;
	ok = ok && jd_decomp(&jd, out_fn, 0) == JDR_OK;
out:
	for (int k = 0; k < PIC_TO_MAX; k++)
		pic_scale_free(j.s[k]);
	free(j.band);
	free(pool);
	return ok;
}
