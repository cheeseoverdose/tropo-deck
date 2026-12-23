// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "sstv.h"
#include <stdio.h>
#include <string.h>

#define SYNC	12000			// tenths of a hertz
#define BLACK	15000
#define WHITE	23000
#define LEAD	19000

// What a line is made of: single tones, and 320 pixels of a channel. In PD90 one of these is two lines of the picture
enum { TONE, G, B, R, Y, Y2, RY, BY, C36 };
typedef struct { uint8_t what; uint16_t dhz; uint32_t ns; } seg_t;	// ns: the tone's, or each pixel's
static const seg_t m1[] = { { TONE, SYNC, 4862000 }, { TONE, BLACK, 572000 }, { G, 0, 457600 }, { TONE, BLACK, 572000 },
			   { B, 0, 457600 }, { TONE, BLACK, 572000 }, { R, 0, 457600 }, { TONE, BLACK, 572000 } };
static const seg_t s1[] = { { TONE, BLACK, 1500000 }, { G, 0, 432000 }, { TONE, BLACK, 1500000 }, { B, 0, 432000 },
			   { TONE, SYNC, 9000000 }, { TONE, BLACK, 1500000 }, { R, 0, 432000 } };
static const seg_t pd90[] = { { TONE, SYNC, 20000000 }, { TONE, BLACK, 2080000 }, { Y, 0, 532000 }, { RY, 0, 532000 },
			     { BY, 0, 532000 }, { Y2, 0, 532000 } };
// Robot 36 sends one of the two color channels with each line, and says which by the tone before it. Its color pixels
// are 0.1375 ms, quicker than the radio chip can be stepped: they go in twos
static const seg_t r36[] = { { TONE, SYNC, 9000000 }, { TONE, BLACK, 3000000 }, { Y, 0, 275000 }, { C36, 0, 4500000 },
			    { TONE, LEAD, 1500000 }, { RY, 0, 275000 } };

#define N(a) (int)(sizeof(a) / sizeof((a)[0]))
static const struct { const seg_t *seg; int n, lines; } make[SSTV_MODES] = {	// lines: of the picture in each
	{ m1, N(m1), 1 }, { s1, N(s1), 1 }, { pd90, N(pd90), 2 }, { r36, N(r36), 1 } };
const sstv_mode_t sstv_modes[SSTV_MODES] = { { "Martin 1", 44, 320, 256, 117038 }, { "Scottie 1", 60, 320, 256, 112381 },
					    { "PD 90", 99, 320, 256, 92737 }, { "Robot 36", 8, 320, 240, 38748 } };

enum { SP_HEAD, SP_PICTURE, SP_CALL, SP_END };
#define HEAD 13				// the lead tones, the start bit, seven bits of the code, their parity, the stop bit

void sstv_begin(sstv_t *s, int mode, const uint8_t *rgb, const char *call)
{
	memset(s, 0, sizeof(*s));
	s->mode = (uint8_t)mode;
	s->rgb = rgb;
	s->part = SP_HEAD;
	int n = 0;
	for (; *call && n < SSTV_CALL; call++) {
		char c = *call >= 'a' && *call <= 'z' ? (char)(*call - 32) : *call;
		if (c >= ' ' && c < 0x60)	// all it has codes for
			s->call[n++] = c;
	}
}

int sstv_line(const sstv_t *s)
{
	return s->part == SP_HEAD ? 0 : s->part == SP_PICTURE ? s->line : sstv_modes[s->mode].h;
}

static uint16_t head(int i, uint8_t vis, uint32_t *ns)
{
	*ns = 30000000;
	switch (i) {
	case 0: *ns = 300000000; return LEAD;
	case 1: *ns = 10000000; return SYNC;
	case 2: *ns = 300000000; return LEAD;
	case 3: case HEAD - 1: return SYNC;
	case HEAD - 2: return __builtin_popcount(vis & 127u) & 1 ? 11000 : 13000;	// even parity
	default: return vis >> (i - 4) & 1 ? 11000 : 13000;
	}
}

// The callsign: a guard tone and a start bit, then codes of six bits, the lowest first: 2A, each character less 20, 01,
// and all the characters' codes XORed
static bool name(const sstv_t *s, int i, uint16_t *dhz, uint32_t *ns)
{
	int n = (int)strlen(s->call), k = (i - 2) / 6;
	*ns = i ? 22000000 : 100000000;
	*dhz = i == 1 ? LEAD : 21000;
	if (!n)
		return false;
	if (i < 2)
		return true;
	uint8_t c = 0;
	if (k == 0) {
		c = 0x2A;
	} else if (k <= n) {
		c = (uint8_t)(s->call[k - 1] - 0x20);
	} else if (k == n + 1) {
		c = 0x01;
	} else if (k == n + 2) {
		for (int j = 0; j < n; j++)
			c ^= (uint8_t)(s->call[j] - 0x20);
	} else {
		return false;
	}
	*dhz = c >> (i - 2) % 6 & 1 ? LEAD : 21000;
	return true;
}

// How bright a channel is at a pixel, 0 to 255 in 1/1024: the colors as they are, or as brightness and two differences
static int32_t level(const sstv_t *s, int what, int x)
{
	int w = sstv_modes[s->mode].w, y = s->line;
	const uint8_t *p = s->rgb + ((size_t)(what == Y2 ? y + 1 : y) * (size_t)w + (size_t)x) * 3;
	switch (what) {
	case R: return p[0] << 10;
	case G: return p[1] << 10;
	case B: return p[2] << 10;
	case Y: case Y2: return (16 << 10) + (p[0] * 263 + p[1] * 516 + p[2] * 100);
	default: break;
	}
	// the color, over the two lines that share it
	y &= ~1;
	const uint8_t *a = s->rgb + ((size_t)y * (size_t)w + (size_t)x) * 3, *b = a + (size_t)w * 3;
	int r = a[0] + b[0], g = a[1] + b[1], bl = a[2] + b[2];
	return (128 << 10) + (what == RY ? r * 450 - g * 377 - bl * 73 : bl * 450 - r * 152 - g * 298) / 2;
}

bool sstv_next(sstv_t *s, uint16_t *dhz, uint64_t *end_ns)
{
	uint32_t ns = 0;
	switch (s->part) {
	case SP_HEAD:
		if (s->at < HEAD) {
			*dhz = head(s->at++, sstv_modes[s->mode].vis, &ns);
			break;
		}
		if (s->mode == SSTV_S1 && s->at == HEAD) {	// Scottie's sync is inside its line: one more goes before the first
			s->at++;
			*dhz = SYNC;
			ns = 9000000;
			break;
		}
		s->part = SP_PICTURE;
		s->at = 0;
		__attribute__((fallthrough));
	case SP_PICTURE:
		if (s->line < sstv_modes[s->mode].h) {
			const seg_t *g = &make[s->mode].seg[s->seg];
			bool next = true;
			ns = g->ns;
			if (g->what == TONE) {
				*dhz = g->dhz;
			} else if (g->what == C36) {
				*dhz = s->line & 1 ? WHITE : BLACK;
			} else {
				bool twos = s->mode == SSTV_R36 && g->what == RY;
				int what = twos && s->line & 1 ? BY : g->what;
				int32_t v = level(s, what, s->px);
				if (twos)
					v = (v + level(s, what, s->px + 1)) / 2;
				*dhz = (uint16_t)(BLACK + (v * 25 + 408) / 816);	// 8000 / 255 / 1024
				s->px += twos ? 2 : 1;
				next = s->px == sstv_modes[s->mode].w;
			}
			if (next) {
				s->px = 0;
				if (++s->seg == make[s->mode].n) {
					s->seg = 0;
					s->line += make[s->mode].lines;
				}
			}
			break;
		}
		s->part = SP_CALL;
		s->at = 0;
		__attribute__((fallthrough));
	case SP_CALL:
		if (name(s, s->at, dhz, &ns)) {
			s->at++;
			break;
		}
		s->part = SP_END;
		__attribute__((fallthrough));
	default:
		return false;
	}
	s->ns += ns;
	*end_ns = s->ns;
	return true;
}
