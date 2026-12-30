// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "picture.h"
#include "webp.h"
#include "jpgdec.h"
#include <stdio.h>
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
	*e = (ent_t){ .tag = (uint16_t)num(w, b, 2), .count = num(w, b + 4, 4) };
	e->type = (uint16_t)num(w, b + 2, 2);
	if (e->type == 0 || e->type > 12 || e->count > 65536u) {
		e->type = 0;		// nothing that is looked for: passed over
		return true;
	}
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

static bool text(win_t *w, const ent_t *e, char *out, size_t max)	// what is printable of it
{
	size_t n = e->count < max ? e->count : max - 1;
	uint8_t b[32];
	if (e->type != 2 || n > sizeof(b) || !tiff(w, e->at, b, n))
		return false;
	size_t k = 0;
	for (size_t i = 0; i < n && b[i]; i++)
		if (b[i] > 0x20 || (b[i] == 0x20 && k))
			out[k++] = b[i] < 0x7F ? (char)b[i] : '?';
	out[k] = 0;
	return k > 0;
}

static bool digits(const char *s, int n, int *v)
{
	*v = 0;
	for (int i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		*v = *v * 10 + s[i] - '0';
	}
	return true;
}

static void when(win_t *w, const ent_t *e, pic_info_t *p)	// "2026:12:23 17:45:12"
{
	char s[24];
	int y, mo, d, h, mi, se;
	if (!text(w, e, s, sizeof(s)) || strlen(s) < 19 || !digits(s, 4, &y) || !digits(s + 5, 2, &mo) || !digits(s + 8, 2, &d) ||
	    !digits(s + 11, 2, &h) || !digits(s + 14, 2, &mi) || !digits(s + 17, 2, &se))
		return;
	if (y < 1970 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60)
		return;
	p->year = (int16_t)y;
	p->mon = (uint8_t)mo;
	p->day = (uint8_t)d;
	p->hour = (uint8_t)h;
	p->min = (uint8_t)mi;
	p->sec = (uint8_t)se;
}

static bool ratio(win_t *w, uint32_t at, double *v)
{
	uint8_t b[8];
	if (!tiff(w, at, b, 8))
		return false;
	uint32_t n = num(w, b, 4), d = num(w, b + 4, 4);
	if (!d)
		return false;
	*v = (double)n / (double)d;
	return true;
}

static bool degrees(win_t *w, const ent_t *e, double *v)
{
	double p[3] = { 0, 0, 0 };
	if (e->type != 5 || e->count < 1 || e->count > 3)
		return false;
	for (uint32_t i = 0; i < e->count; i++)
		if (!ratio(w, e->at + 8u * i, &p[i]))
			return false;
	*v = p[0] + p[1] / 60.0 + p[2] / 3600.0;
	return true;
}

static void place(win_t *w, uint32_t ifd, pic_info_t *p)
{
	double lat = 0, lon = 0, alt = 0;
	int have = 0, n = entries(w, ifd), below = 0;
	char ns[4] = "", ew[4] = "";
	for (int i = 0; i < n; i++) {
		ent_t e;
		if (!entry(w, ifd, i, &e))
			return;
		switch (e.tag) {
		case 1: text(w, &e, ns, sizeof(ns)); break;
		case 2: have |= degrees(w, &e, &lat) ? 1 : 0; break;
		case 3: text(w, &e, ew, sizeof(ew)); break;
		case 4: have |= degrees(w, &e, &lon) ? 2 : 0; break;
		case 5: below = e.type == 1 && (e.val & 0xFF) == 1; break;
		case 6: have |= e.type == 5 && ratio(w, e.at, &alt) ? 4 : 0; break;
		default: break;
		}
	}
	if ((have & 3) != 3 || !(lat <= 90) || !(lon <= 180) || (ns[0] != 'N' && ns[0] != 'S') || (ew[0] != 'E' && ew[0] != 'W') ||
	    (lat == 0 && lon == 0))	// (some phones write noughts for "I don't know")
		return;
	p->pos = true;
	p->lat = (int32_t)((ns[0] == 'S' ? -lat : lat) * 1e7 + (ns[0] == 'S' ? -0.5 : 0.5));
	p->lon = (int32_t)((ew[0] == 'W' ? -lon : lon) * 1e7 + (ew[0] == 'W' ? -0.5 : 0.5));
	if ((have & 4) && alt < 30000)
		p->alt = (int16_t)(below ? -alt - 0.5 : alt + 0.5);
}

static void exif(win_t *w, pic_info_t *p)
{
	uint8_t b[8];
	if (!look(w, w->tiff, b, 8) || !((b[0] == 'I' && b[1] == 'I') || (b[0] == 'M' && b[1] == 'M')))
		return;
	w->big = b[0] == 'M';
	if (num(w, b + 2, 2) != 42)
		return;
	uint32_t ifd = num(w, b + 4, 4), more = 0, gps = 0;
	int n = entries(w, ifd);
	for (int i = 0; i < n; i++) {
		ent_t e;
		if (!entry(w, ifd, i, &e))
			return;
		if (e.tag == 0x0112 && e.type == 3 && e.count == 1) {
			// 1 upright, 6 a quarter turn, 3 half, 8 three; the even ones are the same seen in a mirror, which nothing makes
			p->turn = e.val == 6 || e.val == 5 ? 1 : e.val == 3 || e.val == 4 ? 2 : e.val == 8 || e.val == 7 ? 3 : 0;
			p->turn_at = w->tiff + e.at;
			p->turn_big = w->big;
		} else if (e.tag == 0x0132 && !p->year) {
			when(w, &e, p);
		} else if (e.tag == 0x013B) {
			text(w, &e, p->who, sizeof(p->who));
		} else if (e.tag == 0x8769 && e.type == 4) {
			more = e.val;
		} else if (e.tag == 0x8825 && e.type == 4) {
			gps = e.val;
		}
	}
	uint32_t second = 0;
	if (n && tiff(w, ifd + 2u + 12u * (uint32_t)n, b, 4))
		second = num(w, b, 4);
	int k = entries(w, more);
	for (int i = 0; i < k; i++) {
		ent_t e;
		char s[8];
		int h, m;
		if (!entry(w, more, i, &e))
			break;
		if (e.tag == 0x9003)
			when(w, &e, p);
		else if (e.tag == 0x9011 && text(w, &e, s, sizeof(s)) && strlen(s) == 6 && (s[0] == '+' || s[0] == '-') &&
			 digits(s + 1, 2, &h) && digits(s + 4, 2, &m) && h < 15 && m < 60)
			p->ahead = (int16_t)((s[0] == '-' ? -1 : 1) * (h * 60 + m));
	}
	if (gps)
		place(w, gps, p);
	uint32_t at = 0, len = 0;
	k = entries(w, second);
	for (int i = 0; i < k; i++) {
		ent_t e;
		if (!entry(w, second, i, &e))
			break;
		if (e.tag == 0x0201 && e.type == 4)
			at = e.val;
		else if (e.tag == 0x0202 && e.type == 4)
			len = e.val;
	}
	if (at && len > 100 && len <= PIC_THUMB_MAX && at < w->end - w->tiff && len <= w->end - w->tiff - at) {
		p->thumb_at = w->tiff + at;
		p->thumb_n = len;
	}
}

static bool webp_info(win_t *w, pic_info_t *p)	// a WebP: what a photo is that came as data through a DM-32UV
{
	uint8_t b[WEBP_HEAD];
	int pw, ph;
	uint32_t at, n;
	if (w->read(w->ctx, 0, b, sizeof(b)) != sizeof(b) || !webp_head(b, sizeof(b), &pw, &ph))
		return false;
	p->w = (uint16_t)pw;
	p->h = (uint16_t)ph;
	p->plain = p->webp = true;
	if (webp_exif(w->read, w->ctx, &at, &n)) {
		w->tiff = at;
		w->end = at + n;
		exif(w, p);
		p->turn_at = 0;		// (it is turned as it is shown, and not in its file)
	}
	return true;
}

bool pic_info(pic_read_t read, void *ctx, pic_info_t *p)
{
	memset(p, 0, sizeof(*p));
	p->ahead = INT16_MIN;
	p->alt = PIC_ALT_NONE;
	win_t w = { .read = read, .ctx = ctx };
	uint8_t b[16];
	if (!look(&w, 0, b, 2))
		return false;
	if (b[0] == 'R')
		return webp_info(&w, p);
	if (b[0] != 0xFF || b[1] != 0xD8)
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
			exif(&w, p);
		}
		at += 2 + len;
	}
	return false;
}

bool pic_mark_find(pic_read_t read, void *ctx, uint32_t *at, uint32_t *n)
{
	win_t w = { .read = read, .ctx = ctx };
	uint8_t b[6];
	uint32_t p = 2;
	for (int i = 0; i < 100 && look(&w, p, b, 4) && b[0] == 0xFF; i++) {
		uint32_t len = (uint32_t)b[2] << 8 | b[3];
		uint8_t m = b[1];
		if (m == 0xFF) {
			p++;
			continue;
		}
		if (len < 2 || m < 0xE0 || m > 0xFE || (m > 0xEF && m != 0xFE))	// past what comes before the picture's own
			return false;
		if (m == 0xE1 && len >= 8 && look(&w, p + 4, b, 6) && memcmp(b, "Exif\0\0", 6) == 0) {
			*at = p;
			*n = 2 + len;
			return true;
		}
		p += 2 + len;
	}
	return false;
}

// ---- Writing it ------------------------------------------------------------------------------------------------------
typedef struct { uint8_t *b; size_t n, max, base; bool over; } put_t;	// base: where the TIFF part starts in b
static void w8(put_t *p, unsigned v)
{
	if (p->n < p->max)
		p->b[p->n] = (uint8_t)v;
	else
		p->over = true;
	p->n++;
}
static void w16(put_t *p, unsigned v) { w8(p, v); w8(p, v >> 8); }
static void w32(put_t *p, uint32_t v) { w16(p, v & 0xFFFF); w16(p, v >> 16); }
static void w32_at(put_t *p, size_t at, uint32_t v)
{
	for (int i = 0; i < 4 && at + 4 <= p->max; i++)
		p->b[at + (size_t)i] = (uint8_t)(v >> 8 * i);
}

// An IFD: its entries first, then the values too long to be in them
typedef struct { size_t start; int n; struct { uint8_t d[32]; uint8_t len; size_t at; } later[14]; int nlater; } ifd_t;
static void ifd_open(put_t *p, ifd_t *f)
{
	memset(f, 0, sizeof(*f));
	f->start = p->n;
	w16(p, 0);
}
static void ifd_put(put_t *p, ifd_t *f, unsigned tag, unsigned type, uint32_t count, const uint8_t *d, size_t len)
{
	w16(p, tag);
	w16(p, type);
	w32(p, count);
	if (len <= 4) {
		for (size_t i = 0; i < 4; i++)
			w8(p, i < len ? d[i] : 0);
	} else if (f->nlater < 14 && len <= 32) {
		memcpy(f->later[f->nlater].d, d, len);
		f->later[f->nlater].len = (uint8_t)len;
		f->later[f->nlater++].at = p->n;
		w32(p, 0);
	} else {
		p->over = true;
	}
	f->n++;
}
static void ifd_text(put_t *p, ifd_t *f, unsigned tag, const char *s)
{
	ifd_put(p, f, tag, 2, (uint32_t)strlen(s) + 1, (const uint8_t *)s, strlen(s) + 1);
}
static void ifd_16(put_t *p, ifd_t *f, unsigned tag, unsigned v)
{
	const uint8_t d[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
	ifd_put(p, f, tag, 3, 1, d, 2);
}
static size_t ifd_32(put_t *p, ifd_t *f, unsigned tag, uint32_t v)	// where its value is, to be filled in later
{
	const uint8_t d[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
	ifd_put(p, f, tag, 4, 1, d, 4);
	return p->n - 4;
}
static void ifd_ratios(put_t *p, ifd_t *f, unsigned tag, const uint32_t (*r)[2], int n)
{
	uint8_t d[24];
	for (int i = 0; i < n * 2; i++)
		for (int k = 0; k < 4; k++)
			d[4 * i + k] = (uint8_t)(r[i / 2][i % 2] >> 8 * k);
	ifd_put(p, f, tag, 5, (uint32_t)n, d, (size_t)n * 8);
}
static size_t ifd_close(put_t *p, ifd_t *f)	// where the next IFD's place is to be written
{
	size_t next = p->n;
	w32(p, 0);
	for (int i = 0; i < f->nlater; i++) {
		if (p->n & 1)
			w8(p, 0);
		w32_at(p, f->later[i].at, (uint32_t)(p->n - p->base));
		for (int k = 0; k < f->later[i].len; k++)
			w8(p, f->later[i].d[k]);
	}
	if (f->start + 2 <= p->max) {
		p->b[f->start] = (uint8_t)f->n;
		p->b[f->start + 1] = 0;
	}
	if (p->n & 1)
		w8(p, 0);
	return next;
}

static void dms(int32_t v, uint32_t r[3][2])
{
	uint64_t a = v < 0 ? (uint64_t)-(int64_t)v : (uint64_t)v;	// 1e-7 degree
	uint64_t s = (a % 10000000u) * 3600u;				// 1e-7 second of what is under a degree
	r[0][0] = (uint32_t)(a / 10000000u);
	r[1][0] = (uint32_t)(s / 600000000u);
	r[2][0] = (uint32_t)((s % 600000000u + 500u) / 1000u);		// 1e-4 second: 3 mm
	r[0][1] = r[1][1] = 1;
	r[2][1] = 10000;
}

// Days since 1970 of a date, and back
static int32_t days_of(int y, int m, int d)
{
	y -= m <= 2;
	int era = y / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
static void date_of(int32_t z, int *y, int *m, int *d)
{
	z += 719468;
	int era = z / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
	*d = doy - (153 * mp + 2) / 5 + 1;
	*m = mp < 10 ? mp + 3 : mp - 9;
	*y = yoe + era * 400 + (*m <= 2);
}

void pic_turn_bytes(uint8_t turn, bool big, uint8_t out[2])
{
	static const uint8_t v[4] = { 1, 6, 3, 8 };
	out[big ? 1 : 0] = v[turn & 3];
	out[big ? 0 : 1] = 0;
}

size_t pic_mark(const pic_info_t *i, bool lean, const uint8_t *thumb, size_t thumb_n, uint8_t *out, size_t max)
{
	put_t p = { .b = out, .max = max };
	char s[40];
	static const uint8_t start[10] = { 0xFF, 0xE1, 0, 0, 'E', 'x', 'i', 'f', 0, 0 };
	for (int k = 0; k < 10; k++)
		w8(&p, start[k]);
	p.base = p.n;
	w8(&p, 'I');
	w8(&p, 'I');
	w16(&p, 42);
	w32(&p, 8);
	ifd_t f;
	size_t more = 0, gps = 0;
	ifd_open(&p, &f);
	if (!lean) {
		ifd_text(&p, &f, 0x010F, "LilyGO");
		ifd_text(&p, &f, 0x0110, "T-Display P4");
		uint8_t t[2];
		pic_turn_bytes(i->turn, false, t);
		ifd_16(&p, &f, 0x0112, t[0]);
		ifd_text(&p, &f, 0x0131, "Tropo P4");
	}
	if (i->year) {
		snprintf(s, sizeof(s), "%04d:%02u:%02u %02u:%02u:%02u", i->year, i->mon, i->day, i->hour, i->min, i->sec);
		ifd_text(&p, &f, 0x0132, s);
	}
	if (i->who[0])
		ifd_text(&p, &f, 0x013B, i->who);
	if (i->year)
		more = ifd_32(&p, &f, 0x8769, 0);
	if (i->pos)
		gps = ifd_32(&p, &f, 0x8825, 0);
	size_t next = ifd_close(&p, &f);
	if (more) {
		w32_at(&p, more, (uint32_t)(p.n - p.base));
		ifd_open(&p, &f);
		ifd_put(&p, &f, 0x9000, 7, 4, (const uint8_t *)"0232", 4);
		ifd_text(&p, &f, 0x9003, s);
		if (i->ahead != INT16_MIN) {
			int a = i->ahead < 0 ? -i->ahead : i->ahead;
			char o[16];
			snprintf(o, sizeof(o), "%c%02d:%02d", i->ahead < 0 ? '-' : '+', a / 60 % 100, a % 60);
			ifd_text(&p, &f, 0x9011, o);
		}
		ifd_close(&p, &f);
	}
	if (gps) {
		uint32_t r[3][2];
		static const uint8_t ver[4] = { 2, 3, 0, 0 };
		w32_at(&p, gps, (uint32_t)(p.n - p.base));
		ifd_open(&p, &f);
		ifd_put(&p, &f, 0, 1, 4, ver, 4);
		ifd_text(&p, &f, 1, i->lat < 0 ? "S" : "N");
		dms(i->lat, r);
		ifd_ratios(&p, &f, 2, r, 3);
		ifd_text(&p, &f, 3, i->lon < 0 ? "W" : "E");
		dms(i->lon, r);
		ifd_ratios(&p, &f, 4, r, 3);
		if (i->alt != PIC_ALT_NONE) {
			uint8_t below = i->alt < 0;
			r[0][0] = (uint32_t)(i->alt < 0 ? -i->alt : i->alt);
			r[0][1] = 1;
			ifd_put(&p, &f, 5, 1, 1, &below, 1);
			ifd_ratios(&p, &f, 6, r, 1);
		}
		if (!lean && i->year && i->ahead != INT16_MIN) {	// the same moment by UTC
			int32_t day = days_of(i->year, i->mon, i->day), sec = i->hour * 3600 + i->min * 60 + i->sec - i->ahead * 60;
			while (sec < 0) {
				sec += 86400;
				day--;
			}
			while (sec >= 86400) {
				sec -= 86400;
				day++;
			}
			int y, m, d;
			date_of(day, &y, &m, &d);
			r[0][0] = (uint32_t)(sec / 3600);
			r[1][0] = (uint32_t)(sec / 60 % 60);
			r[2][0] = (uint32_t)(sec % 60);
			r[0][1] = r[1][1] = r[2][1] = 1;
			ifd_ratios(&p, &f, 7, r, 3);
			ifd_text(&p, &f, 0x12, "WGS-84");
			snprintf(s, sizeof(s), "%04d:%02d:%02d", y, m, d);
			ifd_text(&p, &f, 0x1D, s);
		}
		ifd_close(&p, &f);
	}
	if (thumb && thumb_n) {
		w32_at(&p, next, (uint32_t)(p.n - p.base));
		ifd_open(&p, &f);
		ifd_16(&p, &f, 0x0103, 6);
		size_t at = ifd_32(&p, &f, 0x0201, 0);
		ifd_32(&p, &f, 0x0202, (uint32_t)thumb_n);
		ifd_close(&p, &f);
		w32_at(&p, at, (uint32_t)(p.n - p.base));
		if (p.n + thumb_n <= max)
			memcpy(out + p.n, thumb, thumb_n);
		p.n += thumb_n;
	}
	if (p.over || p.n > max || p.n - 2 > 0xFFFFu)
		return 0;
	out[2] = (uint8_t)((p.n - 2) >> 8);
	out[3] = (uint8_t)(p.n - 2);
	return p.n;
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

#define WEBP_MOST (4u << 20)
static bool webp_whole(pic_read_t read, void *ctx, const pic_to_t *to, int n)	// (it is read whole: those that come are small)
{
	uint8_t b[8];
	if (read(ctx, 0, b, 8) != 8)
		return false;
	const uint32_t size = ((uint32_t)b[4] | (uint32_t)b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24) + 8u;
	uint8_t *all = size > 20 && size <= WEBP_MOST ? malloc(size) : NULL;
	const size_t got = all ? read(ctx, 0, all, size) : 0;
	const bool ok = got > 20 && webp_draw(all, got, to, n);
	free(all);
	return ok;
}

bool pic_draw(pic_read_t read, void *ctx, const pic_to_t *to, int n)
{
	JDEC jd;
	job_t j = { .read = read, .ctx = ctx, .n = n };
	bool ok = false;
	uint8_t two[2];
	if (read(ctx, 0, two, 2) == 2 && two[0] == 'R')
		return webp_whole(read, ctx, to, n);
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
