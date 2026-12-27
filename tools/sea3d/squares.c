// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Display P4's squares of the 3D sea floor, made from the Pi's and packed for its card (README.md):
//   python3 feed.py <the Pi's map> | ./squares <the card's maps/sea3d>
//   python3 feed.py <the Pi's map> | ./squares --codes codes.h      counts how likely each step of the packing is, and writes the codes for that
// A square of the Pi's is 512 x 512 cells; the radio's are 128 x 128, sixteen of them to one of those (bake.c), and two sizes larger
// besides, so that one is the whole map. What it writes: squares.ix, which square is where, and squares-1.bin, -2 and so on, none of them
// larger than GitHub takes.
#include "../../main/p4/sqpack.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codes.h"

#define PART	(48u << 11)			// how much of it a file has, in pieces of 512 bytes: 48 MB
#define N	(RL_W * RL_W)
#define SQ_WIDEST	(SQ_SEAS > SQ_LANDS ? SQ_SEAS : SQ_LANDS)
static struct { double x, y, side, cx, cy; } world;

typedef struct { uint32_t key, order_hi, order_lo; uint8_t *p; uint32_t n; } packed_t;
static packed_t *all;
static size_t count, room;
static size_t bytes_all, bytes_from;
static rl_square_t *sample;			// some of the squares, for the codes
static size_t samples, sample_room;
static bool counting;

static void need(bool ok, const char *what)
{
	if (ok)
		return;
	fprintf(stderr, "squares: %s\n", what);
	exit(1);
}

// ---- Packing --------------------------------------------------------------------------------------------------------
typedef struct { uint8_t *p; uint32_t bits; int n; } out_t;
static void put(out_t *o, uint32_t v, int k)
{
	o->bits |= v << o->n;
	o->n += k;
	while (o->n >= 8) {
		*o->p++ = (uint8_t)o->bits;
		o->bits >>= 8;
		o->n -= 8;
	}
}
static void end_of(out_t *o, const uint8_t *from)	// (to a whole number of sixteens, as it is read)
{
	put(o, 0, (8 - o->n) & 7);
	if ((o->p - from) & 1)
		put(o, 0, 8);
}

typedef struct { uint8_t len[SQ_WIDEST]; uint32_t code[SQ_WIDEST]; } code_t;	// (the first bit lowest)
static code_t cstep[SQ_SETS], csea[SQ_SETS], cland[SQ_FEW];
static void codes_of(code_t *c, const uint8_t *len, int n)
{
	int many[SQ_BITS + 1] = { 0 };
	uint32_t next[SQ_BITS + 1], code = 0;
	for (int i = 0; i < n; i++)
		many[c->len[i] = len[i]]++;
	for (int k = 1; k <= SQ_BITS; k++) {
		next[k] = code;
		code = (code + (uint32_t)many[k]) << 1;
	}
	for (int i = 0; i < n; i++) {
		const uint32_t v = next[len[i]]++;
		c->code[i] = 0;
		for (int k = 0; k < len[i]; k++)
			c->code[i] |= (v >> k & 1) << (len[i] - 1 - k);
	}
}
static void codes_in(const uint8_t *len)
{
	for (int k = 0; k < SQ_SETS; k++, len += SQ_STEPS)
		codes_of(&cstep[k], len, SQ_STEPS);
	for (int k = 0; k < SQ_SETS; k++, len += SQ_SEAS)
		codes_of(&csea[k], len, SQ_SEAS);
	for (int k = 0; k < SQ_FEW; k++, len += SQ_LANDS)
		codes_of(&cland[k], len, SQ_LANDS);
}

// A row as symbols: how each height steps, and how what it looks like does. The same going on as in sq_unpack
#define SAME 255				// a dot of the sea there is no code for: one before it said that it is the same
#define ESC_SEA (SQ_SEAS - 1 - SQ_CALM)
typedef struct { int first; uint32_t sea_was; } pen_t;
typedef struct { uint8_t step[RL_W], look[RL_W]; uint16_t more[RL_W], raw[RL_W]; uint8_t bits[RL_W], sort[RL_W]; } symbols_t;
static int sort_of(uint32_t c) { return c & RL_LAND ? 16 : (int)(c & 15); }
static void row_of(const uint32_t *px, int y, pen_t *pen, symbols_t *r)
{
	const uint32_t *row = px + y * RL_W, *up = y ? row - RL_W : NULL, *far = y > 3 ? row - 4 * RL_W : NULL;
	uint32_t left = up ? up[0] >> 16 : 0, over = left, sea = pen->sea_was;
	bool found = false;
	int run = 0;
	for (int x = 0; x < RL_W; x++) {
		const uint32_t h = row[x] >> 16, c = row[x] & 65535, above = up ? up[x] >> 16 : 0;
		const int d = (int16_t)(uint16_t)(h - (left + above - over));
		const uint32_t z = (uint32_t)(d < 0 ? -2 * d - 1 : 2 * d);
		left = h;
		over = above;
		if (z < 32) {
			r->step[x] = (uint8_t)z;
			r->bits[x] = 0;
		} else {
			const int b = 31 - __builtin_clz(z);
			r->step[x] = (uint8_t)(32 + 2 * (b - 5) + (int)(z >> (b - 1) & 1));
			r->bits[x] = (uint8_t)(b - 1);
			r->more[x] = (uint16_t)(z & ((1u << (b - 1)) - 1));
		}
		r->sort[x] = (uint8_t)sort_of(c);
		if (!x || r->sort[x] != r->sort[x - 1])
			run = x;
		if (r->sort[x] < 16) {
			const int l = (int)(c >> 10 & 31) - (int)(sea >> 10 & 31), g = (int)(c >> 4 & 63) - (int)(sea >> 4 & 63);
			r->look[x] = l < -SQ_L || l > SQ_L || g < -SQ_G || g > SQ_G ? ESC_SEA : (uint8_t)((l + SQ_L) * (2 * SQ_G + 1) + g + SQ_G);
			sea = c & 0x7FF0;
			r->raw[x] = (uint16_t)(sea >> 4);
			if (!found) {
				found = true;
				pen->sea_was = sea;
			}
		} else {
			const uint32_t b = x - run > 3 ? row[x - 4] & 65535 : far && (far[x] & RL_LAND) ? far[x] & 65535 : 0x4210;
			const int R = (int)(c >> 10 & 31) - (int)(b >> 10 & 31), G = (int)(c >> 5 & 31) - (int)(b >> 5 & 31), B = (int)(c & 31) - (int)(b & 31);
			r->look[x] = abs(R) > 2 || abs(G) > 2 || abs(B) > 2 ? SQ_LANDS - 1 : (uint8_t)((R + 2) * 25 + (G + 2) * 5 + B + 2);
			r->raw[x] = (uint16_t)(c & 32767);
		}
	}
	for (int x = 0; x < RL_W;) {			// where the sea doesn't change for some dots, one code says so for all of them
		int e = x;
		while (e < RL_W && r->sort[e] == r->sort[x] && r->sort[x] < 16 && r->look[e] == SQ_L * (2 * SQ_G + 1) + SQ_G)
			e++;
		int k = 0;
		while (k < SQ_CALM && e - x >= 2 << k)
			k++;
		if (k) {
			r->look[x] = (uint8_t)(SQ_SEAS - 1 - SQ_CALM + k);
			memset(r->look + x + 1, SAME, (size_t)(1 << k) - 1);
			x += 1 << k;
		} else {
			x++;
		}
	}
	pen->first = r->sort[0];
}
static size_t pack(const rl_square_t *q, const uint8_t *from, uint8_t *to)	// -> how many bytes
{
	sq_head_t h = { .steps = (uint8_t)q->steps };
	uint8_t *const dots = to + sizeof(h) + sizeof(q->lo) + sizeof(q->hi);
	memcpy(to + sizeof(h), q->lo, sizeof(q->lo) + sizeof(q->hi));
	out_t o = { dots, 0, 0 };
	pen_t pen = { RL_VOID, 18 << 10 };
	for (int y = 0; y < RL_W; y++) {
		symbols_t r;
		int was = pen.first, a = 0, b = 0, c = 0;
		uint32_t best[3] = { ~0u, ~0u, ~0u };
		row_of(q->px, y, &pen, &r);
		for (int k = 0; k < SQ_SETS; k++) {	// the cheapest codes for this row
			uint32_t s = 0, t = 0;
			for (int x = 0; x < RL_W; x++) {
				s += cstep[k].len[r.step[x]];
				t += r.sort[x] < 16 && r.look[x] != SAME ? csea[k].len[r.look[x]] + (r.look[x] == ESC_SEA ? 11u : 0) : 0;
			}
			if (s < best[0]) {
				best[0] = s;
				a = k;
			}
			if (t < best[1]) {
				best[1] = t;
				b = k;
			}
		}
		for (int k = 0; k < SQ_FEW; k++) {
			uint32_t t = 0;
			for (int x = 0; x < RL_W; x++)
				t += r.sort[x] == 16 ? cland[k].len[r.look[x]] + (r.look[x] == SQ_LANDS - 1 ? 15u : 0) : 0;
			if (t < best[2]) {
				best[2] = t;
				c = k;
			}
		}
		put(&o, (uint32_t)(a | b << 3 | c << 6), 8);
		for (int x = 0; x < RL_W; x++) {
			put(&o, cstep[a].code[r.step[x]], cstep[a].len[r.step[x]]);
			if (r.bits[x])
				put(&o, r.more[x], r.bits[x]);
		}
		for (int x = 0; x < RL_W;) {
			int e = x;
			while (e < RL_W && r.sort[e] == r.sort[x])
				e++;
			if (e < RL_W && e - x > 128)
				e = x + 128;
			if (r.sort[x] == was)
				put(&o, 0, 1);
			else
				put(&o, 1u | (uint32_t)r.sort[x] << 1, 6);
			was = r.sort[x];
			if (e == RL_W)
				put(&o, 1, 1);
			else
				put(&o, (uint32_t)(e - x - 1) << 1, 8);
			for (; x < e; x++) {
				if (r.sort[x] < 16 && r.look[x] == SAME)
					continue;
				const code_t *const l = r.sort[x] < 16 ? &csea[b] : &cland[c];
				put(&o, l->code[r.look[x]], l->len[r.look[x]]);
				if (r.look[x] == (r.sort[x] < 16 ? ESC_SEA : SQ_LANDS - 1))
					put(&o, r.raw[x], r.sort[x] < 16 ? 11 : 15);
			}
		}
	}
	end_of(&o, dots);
	h.dots = (uint16_t)(o.p - dots);
	need(o.p - dots < 65536, "a square doesn't pack");
	uint8_t *const second = o.p;
	o = (out_t){ second, 0, 0 };
	for (int y = 0; y < RL_W; y++) {
		const uint8_t *const row = from + y * RL_W;
		if (y && !memcmp(row, row - RL_W, RL_W)) {
			put(&o, 1, 1);
			continue;
		}
		put(&o, 0, 1);
		for (int x = 0; x < RL_W;) {
			int e = x + 1;
			while (e < RL_W && row[e] == row[x] && e - x < 256)
				e++;
			put(&o, (uint32_t)(row[x] | (e - x - 1) << 4), 12);
			x = e;
		}
	}
	end_of(&o, second);
	h.from = (uint16_t)(o.p - second);
	h.check = sq_check(to + 4, sizeof(h) - 4);
	memcpy(to, &h, sizeof(h));
	h.check = sq_check(to + 4, (size_t)(o.p - to) - 4);
	memcpy(to, &h, sizeof(h));
	bytes_from += h.from;
	return (size_t)(o.p - to);
}

// ---- The codes ------------------------------------------------------------------------------------------------------
static void lengths(const uint32_t *many, int n, uint8_t *len)		// the best there are for so many of each, none longer than SQ_BITS
{
	static struct { uint64_t w; int a, b; } t[2 * SQ_WIDEST];
	bool used[2 * SQ_WIDEST] = { 0 };
	int m = n;
	for (int i = 0; i < n; i++) {
		t[i].w = (uint64_t)many[i] * 4096 + 1;		// (each can come)
		t[i].a = -1;
	}
	for (int left = n; left > 1; left--) {
		int p[2] = { -1, -1 };
		for (int i = 0; i < m; i++)
			if (!used[i]) {
				if (p[0] < 0 || t[i].w < t[p[0]].w) {
					p[1] = p[0];
					p[0] = i;
				} else if (p[1] < 0 || t[i].w < t[p[1]].w) {
					p[1] = i;
				}
			}
		used[p[0]] = used[p[1]] = true;
		t[m].w = t[p[0]].w + t[p[1]].w;
		t[m].a = p[0];
		t[m++].b = p[1];
	}
	int deep[2 * SQ_WIDEST];
	deep[m - 1] = 0;
	uint32_t room_ = 0;
	for (int i = m - 1; i >= 0; i--) {
		if (t[i].a >= 0) {
			deep[t[i].a] = deep[t[i].b] = deep[i] + 1;
		} else {
			len[i] = (uint8_t)(deep[i] > SQ_BITS ? SQ_BITS : deep[i] < 1 ? 1 : deep[i]);
			room_ += 1u << (SQ_BITS - len[i]);
		}
	}
	while (room_ > 1u << SQ_BITS) {			// too many short ones: the rarest of those that can be is a bit longer
		int k = -1;
		for (int i = 0; i < n; i++)
			if (len[i] < SQ_BITS && (k < 0 || many[i] * (1u << len[i]) < many[k] * (1u << len[k])))
				k = i;
		room_ -= 1u << (SQ_BITS - len[k] - 1);
		len[k]++;
	}
	for (bool more = true; more;) {			// and what is left over goes to the likeliest
		more = false;
		int k = -1;
		for (int i = 0; i < n; i++)
			if (len[i] > 1 && room_ + (1u << (SQ_BITS - len[i])) <= 1u << SQ_BITS && (k < 0 || many[i] > many[k]))
				k = i;
		if (k >= 0) {
			room_ += 1u << (SQ_BITS - len[k]);
			len[k]--;
			more = true;
		}
	}
}
// A handful of codes for a lot of rows: each row goes to the one that suits it best, each code is made for the rows it has, and again
static void teach(const uint8_t *sym, const uint8_t *has, size_t rows, int n, int sets, int long_, int most, uint8_t *len, const char *what)	// long_: the one with most bits after it
{
	uint8_t *of = malloc(rows);
	uint32_t (*many)[SQ_WIDEST] = malloc(sizeof(*many) * (size_t)sets);
	float *rough = malloc(rows * sizeof(float));
	size_t used = 0;
	for (size_t r = 0; r < rows; r++) {		// to begin with by how much of a row is the likeliest step of all
		uint32_t t[SQ_WIDEST] = { 0 }, k = 0;
		for (int x = 0; x < has[r]; x++)
			k += ++t[sym[r * RL_W + (size_t)x]];
		rough[r] = has[r] ? (float)k / (float)(has[r] * has[r]) : -1;
		used += has[r] > 0;
	}
	float cut[SQ_SETS];
	for (int k = 0; k < sets; k++) {
		size_t want = used * (size_t)k / (size_t)sets;
		float lo = 0, hi = 1;
		for (int i = 0; i < 30; i++) {
			const float mid = (lo + hi) / 2;
			size_t under = 0;
			for (size_t r = 0; r < rows; r++)
				under += rough[r] >= 0 && rough[r] < mid;
			if (under < want)
				lo = mid;
			else
				hi = mid;
		}
		cut[k] = k ? lo : -1;
	}
	for (size_t r = 0; r < rows; r++)
		for (int k = 0; k < sets; k++)
			if (rough[r] >= cut[k])
				of[r] = (uint8_t)k;
	double was = 0;
	for (int pass = 0; pass < 40; pass++) {
		memset(many, 0, sizeof(*many) * (size_t)sets);
		for (size_t r = 0; r < rows; r++)
			for (int x = 0; x < has[r]; x++)
				many[of[r]][sym[r * RL_W + (size_t)x]]++;
		for (int k = 0; k < sets; k++)
			lengths(many[k], n, len + k * n);
		uint64_t all_ = 0;
		for (size_t r = 0; r < rows; r++) {
			uint32_t best = ~0u;
			for (int k = 0; k < sets; k++) {
				uint32_t c = 0;
				const uint8_t *const l = len + k * n;
				for (int x = 0; x < has[r]; x++)
					c += l[sym[r * RL_W + (size_t)x]] + (sym[r * RL_W + (size_t)x] == long_ ? (uint32_t)most : 0);
				if (c < best) {
					best = c;
					of[r] = (uint8_t)k;
				}
			}
			all_ += best;
		}
		const double now = (double)all_ / 8 / ((double)rows / RL_W);
		if (pass && was - now < 0.05)
			break;
		was = now;
	}
	fprintf(stderr, "  %s: %.0f bytes a square\n", what, was);
	free(of);
	free(many);
	free(rough);
}
static __attribute__((unused)) void count_codes(const char *file)
{
	const size_t rows = samples * RL_W;
	uint8_t *step_ = malloc(rows * RL_W), *sea_ = malloc(rows * RL_W), *land_ = malloc(rows * RL_W), *ns = malloc(rows), *nw = malloc(rows), *nl = malloc(rows), len[SQ_CODES];
	need(step_ && sea_ && land_ && ns && nw && nl, "no memory");
	for (size_t s = 0; s < samples; s++) {
		pen_t pen = { RL_VOID, 18 << 10 };
		for (int y = 0; y < RL_W; y++) {
			const size_t r = s * RL_W + (size_t)y;
			symbols_t q;
			row_of(sample[s].px, y, &pen, &q);
			ns[r] = RL_W;
			nw[r] = nl[r] = 0;
			memcpy(step_ + r * RL_W, q.step, RL_W);
			for (int x = 0; x < RL_W; x++)
				if (q.sort[x] < 16 && q.look[x] == SAME)
					continue;
				else if (q.sort[x] < 16)
					sea_[r * RL_W + nw[r]++] = q.look[x];
				else
					land_[r * RL_W + nl[r]++] = q.look[x];
		}
	}
	fprintf(stderr, "%zu squares counted\n", samples);
	teach(step_, ns, rows, SQ_STEPS, SQ_SETS, SQ_STEPS - 1, 14, len, "heights");
	teach(sea_, nw, rows, SQ_SEAS, SQ_SETS, ESC_SEA, 11, len + SQ_SETS * SQ_STEPS, "the sea's light and glow");
	teach(land_, nl, rows, SQ_LANDS, SQ_FEW, SQ_LANDS - 1, 15, len + SQ_SETS * (SQ_STEPS + SQ_SEAS), "the land's colours");
	FILE *f = fopen(file, "w");
	need(f != NULL, "can't write the codes");
	fprintf(f, "// Made by squares --codes: how long each of the packing's codes is (sqpack.h)\nstatic const unsigned char codes[SQ_CODES] = {");
	for (int i = 0; i < SQ_CODES; i++)
		fprintf(f, "%s%d,", i % 48 ? "" : "\n\t", len[i]);
	fprintf(f, "\n};\n");
	fclose(f);
}

// ---- The squares ----------------------------------------------------------------------------------------------------
static void add(int l, int i, int j, const rl_square_t *q, const uint8_t *from)
{
	static uint8_t buf[200000];
	static rl_square_t back;
	static uint8_t back_from[N];
	static sq_codes_t *t;
	if (counting) {					// a good part of the larger ones and one in ten of the others
		static int n;
		if (n++ % (l > 5 ? 3 : 11))
			return;
		if (samples == sample_room) {
			sample_room = sample_room ? sample_room * 2 : 512;
			sample = realloc(sample, sample_room * sizeof(*sample));
			need(sample != NULL, "no memory");
		}
		sample[samples++] = *q;
		return;
	}
	const size_t n = pack(q, from, buf);
	need(n <= SQ_MOST, "a square is too large packed");
	if (!t) {
		t = malloc(sizeof(*t));
		need(t && sq_codes(t, codes), "the codes are wrong");
	}
	memset(buf + n, 0xA5, SQ_SLACK);		// each one is unpacked again, and has to come out as it went in
	memset(&back, 0, sizeof(back));
	need(sq_unpack(t, buf, n, &back, back_from) && !memcmp(&back, q, sizeof(back)) && !memcmp(back_from, from, N), "a square doesn't come out as it went in");
	if (count == room) {
		room = room ? room * 2 : 4096;
		all = realloc(all, room * sizeof(*all));
		need(all != NULL, "no memory");
	}
	packed_t *const p = &all[count++];
	p->key = (uint32_t)l << 24 | (uint32_t)i << 12 | (uint32_t)j;
	p->order_hi = (uint32_t)(RL_TOP - l);		// the largest first, and of a size those near one another together
	p->order_lo = 0;
	for (int k = 0; k < 12; k++)
		p->order_lo |= ((uint32_t)i >> k & 1) << (2 * k) | ((uint32_t)j >> k & 1) << (2 * k + 1);
	p->n = (uint32_t)n;
	p->p = malloc(n);
	need(p->p != NULL, "no memory");
	memcpy(p->p, buf, n);
	bytes_all += n;
}
#ifndef SQUARES_LIB			// (host/deep_card.c makes a small map of its own with what is over this and write_all)
static float step[16], zero[16], reserve[64][2];
static int levels, nreserve;
static int from_of(int k) { return k == 254 ? 12 : k >= 16 || (k >= 12 && k <= 14) ? 3 : k == 15 ? 8 : k; }	// (the land by what grows on it and White Island's ground: land; its lake: a lake)
static void bake(int l, int i, int j, const uint16_t *raw, const uint16_t *even, const uint8_t *kind, float st, float ze, int parts)
{
	const double cell = 1 << l, side = 512 * cell;
	bk_src_t s = { raw, even, kind, st, ze, (float)cell, (float)(world.x - world.cx + i * side), (float)(world.y - world.cy + (j + 1) * side), (const float (*)[2])reserve, nreserve };
	if (parts < 4)
		s.y = (float)(world.y - world.cy + world.side);
	for (int r = 0; r < parts; r++)
		for (int c = 0; c < parts; c++) {
			static rl_square_t q;
			static uint8_t from[N];
			memset(&q, 0, sizeof(q));
			if (!bk_square(&s, c, r, &q))
				continue;
			for (int y = 0; y < RL_W; y++)
				for (int x = 0; x < RL_W; x++)
					from[y * RL_W + x] = (uint8_t)from_of(kind[(6 + r * RL_SIDE + y) * BK_S + 6 + c * RL_SIDE + x]);
			add(l, i * 4 + c, parts < 4 ? parts - 1 - r : j * 4 + 3 - r, &q, from);
		}
}

#endif

static int by_order(const void *a, const void *b)
{
	const packed_t *p = a, *q = b;
	return p->order_hi != q->order_hi ? (p->order_hi < q->order_hi ? -1 : 1) : p->order_lo < q->order_lo ? -1 : p->order_lo > q->order_lo;
}
typedef struct { uint32_t key, where; } entry_t;
static int by_key(const void *a, const void *b) { const entry_t *p = a, *q = b; return p->key < q->key ? -1 : p->key > q->key; }
static void write_all(const char *to)
{
	char name[600];
	entry_t *e = malloc((count + 1) * sizeof(*e));
	need(e != NULL, "no memory");
	qsort(all, count, sizeof(*all), by_order);
	uint32_t at = 0;
	int part = -1;
	FILE *f = NULL;
	static const uint8_t none[512];
	for (size_t k = 0; k < count; k++) {
		const uint32_t many = (all[k].n + 511) / 512;
		if (at / PART != (at + many - 1) / PART) {	// it begins the next file, whole
			at = (at / PART + 1) * PART;
		}
		if ((int)(at / PART) != part) {
			if (f)
				need(!fclose(f), "can't write");
			part = (int)(at / PART);
			snprintf(name, sizeof(name), "%s/squares-%d.bin", to, part + 1);
			f = fopen(name, "wb");
			need(f != NULL, "can't write there");
		}
		need(at < 1u << 24, "too many of them");
		need(fwrite(all[k].p, 1, all[k].n, f) == all[k].n && fwrite(none, 1, many * 512 - all[k].n, f) == many * 512 - all[k].n, "can't write");
		e[k] = (entry_t){ all[k].key, at | many << 24 };
		at += many;
	}
	if (f)
		need(!fclose(f), "can't write");
	qsort(e, count, sizeof(*e), by_key);
	snprintf(name, sizeof(name), "%s/squares.ix", to);
	f = fopen(name, "wb");
	need(f != NULL, "can't write there");
	sq_index_t h = { .magic = "TR3S", .version = 1, .squares = (uint32_t)count, .part = PART, .parts = (uint32_t)part + 1, .x = (float)(world.x - world.cx), .y = (float)(world.y - world.cy) };
	memcpy(h.codes, codes, sizeof(h.codes));
	need(fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(e, sizeof(*e), count, f) == count && !fclose(f), "can't write");
	free(e);
	fprintf(stderr, "%zu squares, %.1f MB: %.0f bytes each on the average, %.0f of them for the surveys' names\n", count, at / 2048.0, (double)bytes_all / (double)count, (double)bytes_from / (double)count);
}

#ifndef SQUARES_LIB
static bool get(void *p, size_t n) { return fread(p, 1, n, stdin) == n; }
int main(int argc, char **argv)
{
	need(argc == 2 || (argc == 3 && !strcmp(argv[1], "--codes")), "feed.py's output | squares <folder>, or squares --codes codes.h");
	counting = argc == 3;
	char magic[4];
	int32_t h[3];
	need(get(magic, 4) && !memcmp(magic, "TR3F", 4) && get(h, sizeof(h)) && h[1] <= 16 && h[2] <= 64, "that isn't what feed.py makes");
	levels = h[1];
	nreserve = h[2];
	need(get(&world, sizeof(world)) && get(step, (size_t)levels * 4) && get(zero, (size_t)levels * 4) && get(reserve, (size_t)nreserve * 8), "it ends too soon");
	need(world.side == RL_SCENE && levels == RL_TOP - 1, "the map is of another size than the radio's");
	codes_in(codes);
	static uint16_t raw[BK_S * BK_S], even[BK_S * BK_S], raw2[BK_S * BK_S], even2[BK_S * BK_S];
	static uint8_t kind[BK_S * BK_S], kind2[BK_S * BK_S];
	static float work[4 * BK_S * BK_S];
	for (int k = 0; k < h[0]; k++) {
		int32_t at[3];
		need(get(at, sizeof(at)) && get(raw, sizeof(raw)) && get(kind, sizeof(kind)), "it ends too soon");
		const int l = at[0];
		bk_even(raw, even, l, step[l], zero[l], work);
		bake(l, at[1], at[2], raw, even, kind, step[l], zero[l], 4);
		if (l == levels - 1) {			// the two sizes over the Pi's largest
			bk_half(raw, even, kind, raw2, even2, kind2);
			bake(l + 1, 0, 0, raw2, even2, kind2, step[l], zero[l], 2);
			bk_half(raw2, even2, kind2, raw, even, kind);
			bake(l + 2, 0, 0, raw, even, kind, step[l], zero[l], 1);
		}
	}
	if (counting)
		count_codes(argv[2]);
	else
		write_all(argv[1]);
	return 0;
}
#endif
