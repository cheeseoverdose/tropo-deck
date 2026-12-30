// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "relief.h"
#include "rows.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NEAR_M		1.5f			// nothing nearer than this is drawn, metres
#define TURN		2.0f			// a cell larger than this many dots is cut into finer ones, if there are any
#define FAST_BYTES	(56 * 1024)		// a core's band, best in the chip's own memory
#define FAST_ROWS	24			// ... and no more rows than that while it moves: the two cores' bands stay in the cache they share, and
						// the work is cut finely enough that neither waits long for the other
#define ALWAYS		static inline __attribute__((always_inline))
#define ASHORE		(RL_ZERO + 260)		// higher than the sea ever comes: 2.6 m
#ifndef PLAIN
#define PLAIN		4			// how much larger the pieces of the land are: rl_t's plain
#ifndef MESH
#define MESH		22			// a cell of the mesh is no wider than this many dots while it moves (17 before White Island, whose sides are steep: a sixth more cells)
#endif
// How far it is drawn: this many times as far off as what is looked at, and never less than so many metres. Over that there is nothing. From high up looking down
// that is more than the glass can show. Looking flat across the map from low down, everything from there to the horizon was a strip a few dots high that took
// as long as the rest: wide cells a fraction of a dot tall, squares to be read for them, and the whole coast
#ifndef FAR_K
#define FAR_K		4.5f
#define FAR_LEAST	3000.0f
#endif
// And past what is looked at the mesh gets coarser with the distance while it moves, until its cells are this much wider
#ifndef COARSER
#define COARSER		2.0f
#endif
#endif

#ifdef RL_COUNT
uint32_t *rl_work_;
#endif

// ---- The squares --------------------------------------------------------------------------------------------------
static int along(int l) { return (1 << RL_TOP) >> (l < RL_FINE ? l + 1 : l); }	// how many squares of a size there can be along the map
static int bit_of(int l, int i, int j)
{
	int at = 0;
	for (int k = 0; k < l; k++)
		at += along(k) * along(k);
	return at + j * along(l) + i;
}
static bool there(const rl_t *r, int l, int i, int j)
{
	int n = along(l), b;
	if (i < 0 || j < 0 || i >= n || j >= n)
		return false;
	b = bit_of(l, i, j);
	return r->have[b >> 3] >> (b & 7) & 1;
}
void rl_has(rl_t *r, int l, int i, int j, bool has)
{
	if (l < 0 || l > RL_TOP || i < 0 || j < 0 || i >= along(l) || j >= along(l))
		return;
	const int b = bit_of(l, i, j), one = 1 << (b & 7);
	r->have[b >> 3] = (uint8_t)(has ? r->have[b >> 3] | one : r->have[b >> 3] & ~one);
}

static unsigned hash(int l, int i, int j) { return ((unsigned)l * 151u ^ (unsigned)i * 37u ^ (unsigned)j * 277u) & 511u; }
static rl_slot_t *find(rl_t *r, int l, int i, int j)
{
	for (unsigned h = hash(l, i, j);; h = (h + 1) & 511u) {
		if (!r->find[h])
			return NULL;
		rl_slot_t *s = &r->slot[r->find[h] - 1];
		if (s->l == l && s->i == i && s->j == j)
			return s;
	}
}
static void refind(rl_t *r)			// the table made again: a square has given its place to another
{
	memset(r->find, 0, sizeof(r->find));
	for (int k = 0; k < RL_SLOTS; k++) {
		const rl_slot_t *s = &r->slot[k];
		if (s->state == RL_FREE)
			continue;
		unsigned h = hash(s->l, s->i, s->j);
		while (r->find[h])
			h = (h + 1) & 511u;
		r->find[h] = (uint16_t)(k + 1);
	}
}

// The square, if it is here; else it is wanted from now on
static const rl_square_t *square(rl_t *r, int l, int i, int j, float far)
{
	rl_slot_t *s = find(r, l, i, j);
	if (!s) {
		for (int k = 0; k < RL_SLOTS; k++) {	// a free place, or the one longest unused
			rl_slot_t *c = &r->slot[k];
			if (!c->sq || c->state == RL_READING || (c->state != RL_FREE && c->used + 1 >= r->frame))
				continue;
			if (!s || c->state == RL_FREE || c->used < s->used)
				s = c;
			if (c->state == RL_FREE)
				break;
		}
		if (!s) {
			r->missing++;
			return NULL;
		}
		s->state = RL_WANTED;
		s->l = (int8_t)l;
		s->i = (int16_t)i;
		s->j = (int16_t)j;
		refind(r);
	}
	s->used = r->frame;
	s->far = far;
	if (s->state == RL_HERE)
		return s->sq;
	r->missing++;
	return NULL;
}

rl_slot_t *rl_wanted(rl_t *r)
{
	rl_slot_t *b = NULL;
	for (int k = 0; k < RL_SLOTS; k++) {
		rl_slot_t *s = &r->slot[k];
		if (s->state == RL_WANTED && s->used == r->frame && (!b || s->far < b->far))
			b = s;
	}
	if (b)
		b->state = RL_READING;
	return b;
}
void rl_came(rl_t *r, rl_slot_t *s, bool ok)
{
	s->state = ok ? RL_HERE : RL_FREE;
	if (!ok)
		refind(r);
}

// ---- The colours: the Dark scheme of the flat sea-floor map, ready mixed --------------------------------------------
// (the flat map's water past 50 m is black. Here that left nothing between the lines to tell a rise from a hollow by, so the two
// deepest tints are a dark navy: enough for the light on it to show)
// The light on the sea floor: level ground is its tint as it is, and what leans to the light or away from it is that much lighter or
// darker (gain), between least and most of it. Gentle ground is all there is down deep, and at 0.58 (as it first was) it all looked alike.
// Bright is the flat map's own light set, pale water and dark lines as a paper chart has them; sharp is white shallows and black lines,
// for the sun straight on the glass. Neither has a glow: on pale water the shade alone does it
#ifndef PLAIN_TONE
#define PLAIN_TONE { 2, 15, 40 }
#endif
const rl_hues_t rl_dark = { { { 52, 74, 40 }, { 22, 78, 138 }, { 14, 60, 116 }, { 8, 44, 94 }, { 4, 30, 70 }, { 2, 18, 46 }, { 1, 12, 34 }, { 0, 10, 30 } },
	PLAIN_TONE, { 70, 180, 255 }, { 255, 70, 70 }, { 0, 3, 7 }, 1.7f, 0.25f, 1.85f, 1 };
const rl_hues_t rl_bright = { { { 230, 232, 196 }, { 214, 241, 243 }, { 191, 230, 241 }, { 168, 216, 238 }, { 144, 199, 233 }, { 121, 182, 226 }, { 101, 165, 217 }, { 84, 147, 203 } },
	{ 198, 222, 238 }, { 8, 34, 100 }, { 200, 16, 16 }, { 222, 234, 242 }, 0.55f, 0.60f, 1.10f, 0 };
const rl_hues_t rl_sharp = { { { 240, 226, 170 }, { 255, 255, 255 }, { 232, 244, 255 }, { 206, 230, 252 }, { 176, 212, 246 }, { 144, 192, 238 }, { 112, 170, 228 }, { 84, 148, 216 } },
	{ 214, 230, 244 }, { 0, 0, 0 }, { 220, 0, 0 }, { 255, 255, 255 }, 0.45f, 0.70f, 1.06f, 0 };
// Close in, the distance darkens from this many times the view's own distance on (as from 26 km when it is looked at from far off):
// seen from low down, one rise stands out from the next behind it
#define DIM_FROM	8.0f
// Where one tint gives way to the next: dries, then 2, 5, 10, 20, 30 and 50 m
static const uint16_t edges[8] = { 65535, RL_ZERO, RL_ZERO - 200, RL_ZERO - 500, RL_ZERO - 1000, RL_ZERO - 2000, RL_ZERO - 3000, RL_ZERO - 5000 };

static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float step_(float a, float b, float v) { float t = clampf((v - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }
// A colour with five bits more than the screen has of each: red, a bit to spare, blue, green. They lie so that two shifts and two
// masks make a dot of it (to565)
static uint32_t pack(float r, float g, float b)
{
	uint32_t R = (uint32_t)clampf(r * 4.0f, 0, 980), G = (uint32_t)clampf(g * 4.0f, 0, 1000), B = (uint32_t)clampf(b * 4.0f, 0, 980);
	return R << 22 | B << 11 | G << 1;
}
// a colour with so much of it left by the distance, the rest what is behind it all
static uint16_t p565(const float c[3], const float sky[3], float k)
{
	const float r = c[0] * k + sky[0] * (1 - k), g = c[1] * k + sky[1] * (1 - k), b = c[2] * k + sky[2] * (1 - k);
	return (uint16_t)((unsigned)r >> 3 << 11 | (unsigned)g >> 2 << 5 | (unsigned)b >> 3);
}

// The sea floor's own surface has two parts, each on or off. Its colours (RL_BED): the tints of the depths. And its shading
// (RL_SHADE): the light on it, lighter and darker as the ground leans. The shading alone is one dark tone for every depth, so the
// shape shows between the lines and nothing else does; the colours alone are flat. Neither: every dot of it is as black as where
// there is nothing, whatever the light on it and wherever the dither falls, and the lines are drawn over that. Whichever, it hides
// what is behind it
static void colours(rl_t *r)
{
	const rl_hues_t *const H = r->hues;
	const float *const plain = H->plain, *const skyc = H->sky, *const inkc = H->ink, *const redc = H->red;
	const bool bed = r->show & (RL_BED | RL_SHADE), tinted = r->show & RL_BED, lit = r->show & RL_SHADE;
	r->coloured = r->show & (RL_BED | RL_SHADE);
	for (int f = 0; f < RL_FOGS; f++) {
		float a = f < 8 ? (float)f * 0.05f : 0.35f + (float)(f - 7) * 0.08125f, k = 1 - a;	// how much of the dark distance is over it
		for (int t = 0; t < 8; t++)
			for (int l = 0; l < 32; l++) {
				float m = (lit ? clampf(1 + H->gain * ((float)l / 31.0f * 1.7f - 1), H->least, H->most) : 1) * k;
				const float *const c = tinted ? H->tints[t] : plain;
				// (with neither its colours nor its shading it is as where there is nothing: what is behind it all)
				r->mix[f][t].base[l] = bed ? pack(c[0] * m + skyc[0] * a, c[1] * m + skyc[1] * a, c[2] * m + skyc[2] * a) : pack(skyc[0], skyc[1], skyc[2]);
			}
		for (int t = 0; t < 8; t++)
			for (int g = 0; g < 64; g++) {	// no more of it than there is room for over the tint, so the sum never runs over
				const float *const u = tinted ? H->tints[t] : plain;
				const float m = lit ? (float)g / 63.0f * 0.42f * k * H->glow : 0, top = H->most * k, left[3] = { fmaxf(0, 247 - u[0] * top - skyc[0] * a), fmaxf(0, 247 - u[1] * top - skyc[1] * a), fmaxf(0, 247 - u[2] * top - skyc[2] * a) };
				const float c[3] = { inkc[0] * 0.55f * m, inkc[1] * 0.85f * m, inkc[2] * m };
				r->mix[f][t].glow[g] = bed ? pack(c[0] < left[0] ? c[0] : left[0], c[1] < left[1] ? c[1] : left[1], c[2] < left[2] ? c[2] : left[2]) : 0;
			}
		for (int t = 0; t < 8; t++)
			for (int i = 0; i < 2048; i++)
				r->dye[(f * 8 + t) * 2048 + i] = r->mix[f][t].base[i >> 6] + r->mix[f][t].glow[i & 63];
		r->red[f] = p565(redc, skyc, k);
		for (int c = 0; c < 3; c++)
			r->sky_add[f][c] = (uint16_t)(skyc[c] * 4.0f * a);
		r->fog_left[f] = (uint16_t)(32.0f * k + 0.5f);
		r->ink[f] = p565(inkc, skyc, k);
	}
	r->sky = p565(skyc, skyc, 1);
	for (int l = 0; l < 32; l++)				// a line on a side in the shade is fainter
		r->lk[l] = (uint8_t)((0.62f + 0.38f * clampf((float)l / 31.0f * 1.7f, 0, 1)) * 32.0f + 0.5f);
}

// Which lines show where the ground falls this steeply on the screen (centimetres over two dots, in fours): every 1, 5, 10 and 50 m,
// 0 to 32 each, 6 bits apiece, and over them the closest-set kind there is.
//
// How steep that is for each kind, in metres a dot: from all of it there to none (fades). The glass is 540 dots across, where
// a phone's picture of the full map is 780, so the two closest-set kinds go at 1.45 times the fall the full map lets them go
// at: the same lines from as far off. The 10 m and 50 m lines, which are what there is to see from far off, stay whole until
// they are WHOLE dots apart and fade until they are GONE dots apart, about as close as lines can be told apart on this glass.
// For that they are drawn thinner where they crowd (room): half a line's width is CROWD of the way to the next line of its kind
// at most, and beside lines of a closer-set kind it is as much thinner as theirs are, so that every fifth still stands out
#define STEEPEST 1023u
#ifndef CROWD
#define CROWD	0.18f
#endif
#ifndef WHOLE
#define WHOLE	3.8f
#endif
#ifndef GONE
#define GONE	2.4f
#endif
static const float halves[4] = { 0.45f, 0.52f, 0.62f, 0.95f };			// half a line's width, units
static const float apart_m[4] = { 1, 5, 10, 50 }, strong[4] = { 0.50f, 0.78f, 1, 1 };
static const float fades[4][2] = { { 0.123f, 0.247f }, { 0.725f, 1.38f }, { 10 / WHOLE, 10 / GONE }, { 50 / WHOLE, 50 / GONE } };
static float shows(int k, float w) { return step_(fades[k][1], fades[k][0], w); }
// Under 100 m there are far fewer of them: every 100 m (and 500), every 50 m only close in, and every 10 m down to 274 m on ground so gentle that there would be none on
// the glass without them; never every 1 or 5 m. There is less to see down there, and round White Island, where all of the sea floor is that deep, they were a clutter
// that took more of a picture's time than anything else. They count as the deep water's do, by tens of metres: dots of the glass from one to the next where a kind is
// whole, and where it has gone
#ifndef LOW_FADES
#define LOW_FADES { { 130, 80 }, { 60, 36 }, { 11, 7 }, { 6, 4 } }
#endif
static float shows_low(int k, float w, bool deep)	// w: metres a dot, as if the deep water were ten times shallower
{
	static const float room[4][2] = LOW_FADES;
	const float m = apart_m[k] * 10, a = deep ? w * 10 : w;
	return deep && !k ? 0 : step_(m / room[k][1], m / room[k][0], a);
}
static void lines(rl_t *r)
{
	if (r->shown == (r->show | 128))
		return;
	r->shown = r->show | 128;
	r->wide_unit = 0;
	for (int i = 0; i < 1024; i++) {
		const float w = (float)i / 50.0f, all = 255.0f / 32;	// metres a dot
		uint32_t a[4];
		for (int k = 0; k < 4; k++)
			a[k] = (uint32_t)(32 * strong[k] * shows(k, w) + 0.5f);
		for (int sort = 0; sort < 3; sort++) {
			if (sort)
				for (int k = 0; k < 4; k++)
					a[k] = (uint32_t)(32 * strong[k] * shows_low(k, w, sort == 2) + 0.5f);
			if (sort == 1)				// (there is no line for every 500 m between 100 m and 274: with none for every 100 m there is none)
				a[3] = a[2];
			const uint32_t first = a[0] ? 0 : a[1] ? 1 : a[2] ? 2 : 3;
			r->how[sort][i] = (r->show & RL_LINES) && a[3] ? a[0] | a[1] << 6 | a[2] << 12 | a[3] << 18 | first << 24 : 0;
		}
		for (int l = 0; l < 4; l++) {
			float most = i ? fminf(all, CROWD * apart_m[l] / w) : all;
			for (int k = 0; k < l && i; k++) {	// (a kind that is fading leaves it more room, the fainter it is)
				const float beside = fminf(all, CROWD * apart_m[k] / w * halves[l] / halves[k]);
				most = fminf(most, all + (beside - all) * shows(k, w));
			}
			r->room[i][l] = (uint8_t)(most * 32.0f + 0.5f);
		}
	}
	for (int i = 0; i < 256; i++) {			// up to 256 cm, and over that in sixteens
		r->inv[0][i] = (uint32_t)(238312.0f / (float)(i ? i : 1));
		r->inv[1][i] = (uint32_t)(238312.0f / (float)(i ? i * 16 + 8 : 1));
	}
}
// The metres are counted from 300 m under chart datum here, so that none is under 0. In the deep water under that the lines are ten times
// as far apart (10, 50, 100 and 500 m) and it is the tens of metres that are counted, from 4000 m down: their numbers are 50 apart, where the metres' are 100.
// (The two meet at 273.6 m, between lines: relief.h)
static uint32_t line_kind(uint32_t m) { return m % 10 ? m % 5 ? 0 : 1 : m % 50 ? 2 : 3; }
static void gaps(rl_t *r)
{
	static const uint8_t every[4] = { 1, 5, 10, 50 };
	for (uint32_t k = 0; k < 4; k++)
		for (uint32_t n = 0; n < RL_GAPS; n++) {
			const bool deep = n < RL_TENS;
			if (!deep && n - RL_TENS < (RL_LOW - RL_DEEP) / 100) {	// from 300 m to 100: tens of metres too, but numbers a centimetre apart
				const uint32_t e = k < 3 ? every[k] : every[2], t = (n - RL_TENS) / 10, low = t - t % e;
				r->gaps[k][n].from = (uint16_t)(RL_DEEP + low * 1000);
				r->gaps[k][n].below = (uint8_t)line_kind(30 - low);
				r->gaps[k][n].above = (uint8_t)line_kind(30 - low - e);
				continue;
			}
			const uint32_t m = deep ? n : n - RL_TENS, low = m - m % every[k], from = deep ? low * 50 : RL_DEEP + low * 100;
			r->gaps[k][n].from = (uint16_t)(from > 65535 ? 65535 : from);
			r->gaps[k][n].below = (uint8_t)line_kind(low);
			r->gaps[k][n].above = (uint8_t)line_kind(low + every[k]);
		}
}

void rl_colours(rl_t *r, const rl_hues_t *h)
{
	r->hues = h;
	r->shown = 0;				// (the tables are made again with the next picture: the lines' ...
	r->coloured = 255;			// ... and the colours', which are otherwise made only when the surface's switches change)
}

bool rl_init(rl_t *r, int slots, void *(*big)(size_t), void *(*fast)(size_t))
{
	memset(r, 0, sizeof(*r));
	r->share = &r->own;
	r->patch = big(sizeof(rl_patch_t) * RL_PATCHES);
	r->dye = big(RL_FOGS * 8 * 2048 * sizeof(uint32_t));
	bool ok = r->patch != NULL && r->dye != NULL;
	for (int i = 0; i < 2; i++)
		ok &= (r->g[i] = fast(FAST_BYTES)) != NULL;
	for (int i = 0; i < slots && i < RL_SLOTS; i++)
		ok &= (r->slot[i].sq = big(sizeof(rl_square_t))) != NULL;
	r->coarse = 1;
	r->plain = PLAIN;
	r->v.stretch = 2;
	r->show = RL_LINES | RL_RESERVE | RL_BED | RL_SHADE;
	r->hues = &rl_dark;
	if (ok)
		colours(r);
	gaps(r);
	return ok;
}
void rl_free(rl_t *r)
{
	free(r->patch);
	free(r->dye);
	for (int i = 0; i < 2; i++)
		free(r->g[i]);
	for (int i = 0; i < RL_SLOTS; i++)
		free(r->slot[i].sq);
	memset(r, 0, sizeof(*r));
}

// ---- The camera -----------------------------------------------------------------------------------------------------
float rl_fades(const rl_view_t *v, float off) { return step_(v->end * RL_FADES, v->end, off); }
void rl_look(rl_t *r, const rl_cam_t *c, int W, int H, int way, float f, float unit, float by, uint16_t *z)
{
	const float sy = sinf(c->yaw), cy = cosf(c->yaw), st = sinf(c->tilt), ct = cosf(c->tilt), k1 = 1 / by;
	const int w = (int)ceilf((float)W * k1 - 0.01f), h = (int)ceilf((float)H * k1 - 0.01f);
	rl_view_t *v = &r->v;
	r->cam = *c;
	r->few = 10 + (uint32_t)(6 * clampf((c->dist - 15000) / 45000, 0, 1) + 0.5f);		// (room_for)
	r->fine = by <= 1;
	r->unit = unit * k1;
	v->W = W;
	v->H = H;
	v->way = way;
	v->w = way == RL_UP ? w : h;
	v->h = way == RL_UP ? h : w;
	v->by = by;
	v->nudge = 0.5f - 0.5f * k1;
	v->z = z;
	v->fwd[0] = sy * st; v->fwd[1] = cy * st; v->fwd[2] = -ct;
	v->right[0] = cy; v->right[1] = -sy; v->right[2] = 0;
	v->up[0] = sy * ct; v->up[1] = cy * ct; v->up[2] = st;
	v->eye[0] = c->x - v->fwd[0] * c->dist;
	v->eye[1] = c->y - v->fwd[1] * c->dist;
	v->eye[2] = c->z - v->fwd[2] * c->dist;
	v->f = f;
	v->cx = (float)W * 0.5f * (1 + c->side);
	v->cy = (float)H * 0.5f * (1 - c->lift);
	const float s[4][3] = { { 1, 0, v->cx / f }, { -1, 0, ((float)W - v->cx) / f }, { 0, -1, v->cy / f }, { 0, 1, ((float)H - v->cy) / f } };
	for (int i = 0; i < 4; i++)
		for (int k = 0; k < 3; k++)
			r->planes[i][k] = v->right[k] * s[i][0] + v->up[k] * s[i][1] + v->fwd[k] * s[i][2];
	for (int i = 0; i < 4; i++)
		r->planes[i][3] = 0;
	const float near = c->dist * 0.04f > NEAR_M ? c->dist * 0.04f : NEAR_M;
	for (int k = 0; k < 3; k++)
		r->planes[4][k] = v->fwd[k];
	r->planes[4][3] = -near;
	v->end = c->dist * FAR_K > FAR_LEAST ? c->dist * FAR_K : FAR_LEAST;
	r->near_by = c->dist * 1.5f;
	for (int k = 0; k < 3; k++)
		r->planes[5][k] = -v->fwd[k];
	r->planes[5][3] = v->end;
	// as it lies in memory: with the radio's top to your left its rows go up what you see, and to your right down it
	for (int k = 0; k < 3; k++) {
		r->mr[k] = way == RL_UP ? v->right[k] : way == RL_LEFT ? v->up[k] : -v->up[k];
		r->mu[k] = way == RL_UP ? v->up[k] : way == RL_LEFT ? -v->right[k] : v->right[k];
	}
	r->mf = f * k1;
	r->mx = (way == RL_UP ? v->cx : way == RL_LEFT ? (float)H - v->cy : v->cy) * k1 + v->nudge;
	r->my = (way == RL_UP ? v->cy : way == RL_LEFT ? v->cx : (float)W - v->cx) * k1 + v->nudge;
	v->izk = 65000.0f * near;
	if (v->izk != r->fog_izk || v->end != r->fog_end) {
		const float close = c->dist * DIM_FROM < 26000 ? c->dist * DIM_FROM : 26000, far = c->dist * 2.6f > close ? c->dist * 2.6f : close;
		r->fog_izk = v->izk;
		r->fog_end = v->end;
		for (int i = 0; i < 512; i++) {
			const float d = v->izk / (i < 256 ? (float)i * 16 + 8 : (float)(i - 256) * 256 + 128), q = d / far, haze = fminf(1 - expf(-q * q), 0.35f), a = haze + (1 - haze) * rl_fades(v, d);
			r->fog_at[i] = (uint8_t)(a < 0.375f ? (int)(a / 0.05f + 0.5f) : 7 + (int)((a - 0.35f) / 0.08125f + 0.5f));
		}
	}
	if ((r->show & (RL_BED | RL_SHADE)) != r->coloured)
		colours(r);
	lines(r);
	if (r->unit != r->wide_unit) {			// the lines' widths in a picture of this size; their edges are soft, 0.55 of a dot
		r->wide_unit = r->unit;
		for (int l = 0; l < 4; l++) {
			const int half = (int)(halves[l] * r->unit * 32.0f + 0.5f);
			r->reach[l] = half * 4 + 70;
			for (int i = 0; i < 1024; i++)
				r->wide[i][l] = (int16_t)((half < r->room[i][l] ? half : r->room[i][l]) * 4 + 70);
		}
	}
	// a band: as many rows as fit, with one more over and under it for the slope of the ground
	r->band = FAST_BYTES / ((v->w + 4) * (r->fine ? 10 : 6)) - 2;
	if (r->band > v->h)
		r->band = v->h;
	if (r->band > FAST_ROWS)
		r->band = FAST_ROWS;
}

// A place on the glass, in the picture's own dots as they lie in memory
ALWAYS void lies(const rl_view_t *q, float x, float y, float *a, float *b)
{
	const float k = 1 / q->by;
	*a = (q->way == RL_UP ? x : q->way == RL_LEFT ? (float)q->H - y : y) * k + q->nudge;
	*b = (q->way == RL_UP ? y : q->way == RL_LEFT ? x : (float)q->W - x) * k + q->nudge;
}
static int within(int v, int n) { return v < 0 ? 0 : v < n ? v : n - 1; }

bool rl_project(const rl_view_t *q, float x, float y, float z, float *sx, float *sy, float *w)
{
	const float d[3] = { x - q->eye[0], y - q->eye[1], z * q->stretch - q->eye[2] };
	const float a = d[0] * q->right[0] + d[1] * q->right[1], b = d[0] * q->up[0] + d[1] * q->up[1] + d[2] * q->up[2],
		c = d[0] * q->fwd[0] + d[1] * q->fwd[1] + d[2] * q->fwd[2];
	*w = c;
	if (c < NEAR_M)
		return false;
	*sx = q->cx + q->f * a / c;
	*sy = q->cy - q->f * b / c;
	return true;
}
bool rl_seen(const rl_view_t *q, float sx, float sy, float w)
{
	float a, b;
	if (sx < 0 || sy < 0 || sx >= (float)q->W || sy >= (float)q->H)
		return true;
	lies(q, sx, sy, &a, &b);
	return (float)q->z[within((int)b, q->h) * q->w + within((int)a, q->w)] <= q->izk / w * 1.012f + 2;
}
bool rl_hit(const rl_view_t *q, float sx, float sy, float p[3])
{
	float u, v;
	lies(q, sx, sy, &u, &v);
	const int x = (int)floorf(u), y = (int)floorf(v);
	int z = 0;
	for (int d = 0; d < 6 && !z; d++)			// (a dot or two beside it, on the very edge)
		for (int k = 0; k < 4 && !z; k++) {
			int a = x + (k == 0 ? d : k == 1 ? -d : 0), b = y + (k == 2 ? d : k == 3 ? -d : 0);
			if (a >= 0 && b >= 0 && a < q->w && b < q->h)
				z = q->z[b * q->w + a];
		}
	if (!z)
		return false;
	const float w = q->izk / (float)z, a = (sx - q->cx) / q->f * w, b = (q->cy - sy) / q->f * w;
	if (rl_fades(q, w) > 0.9f)			// (there is ground, but it has faded away: there is nothing to be seen of it)
		return false;
	for (int k = 0; k < 3; k++)
		p[k] = q->eye[k] + q->fwd[k] * w + q->right[k] * a + q->up[k] * b;
	p[2] /= q->stretch;
	return true;
}

bool rl_height_of(rl_t *r, float x, float y, float *h, bool *best)
{
	x -= r->ox;
	y -= r->oy;
	*best = true;
	for (int l = 0; l <= RL_TOP; l++) {
		const float cell = (float)(1 << l), side = RL_SIDE * cell;
		const int i = (int)floorf(x / side), j = (int)floorf(y / side);
		if (!there(r, l, i, j))
			continue;
		const rl_slot_t *s = find(r, l, i, j);
		if (!s || s->state != RL_HERE) {
			*best = false;
			continue;
		}
		const float u = (x - (float)i * side) / cell, v = ((float)(j + 1) * side - y) / cell;
		const int c = (int)u, d = (int)v;
		const uint32_t *p = s->sq->px + d * RL_W + c;
		if (!(p[0] & RL_ANY))
			continue;
		const float a = rl_metres((int32_t)(p[0] >> 16)), b = rl_metres((int32_t)(p[1] >> 16)), e = rl_metres((int32_t)(p[RL_W] >> 16)), f = rl_metres((int32_t)(p[RL_W + 1] >> 16)), fu = u - (float)c, fv = v - (float)d;
		*h = (a * (1 - fu) + b * fu) * (1 - fv) + (e * (1 - fu) + f * fu) * fv;
		return true;
	}
	return false;
}

// ---- What is in view ------------------------------------------------------------------------------------------------
typedef struct { float x0, y0, x1, y1, z0, z1; } box_t;		// from the eye
static bool out_of_sight(const rl_t *r, const box_t *b)
{
	for (int i = 0; i < 6; i++) {
		const float *p = r->planes[i];
		if (p[0] * (p[0] > 0 ? b->x1 : b->x0) + p[1] * (p[1] > 0 ? b->y1 : b->y0) + p[2] * (p[2] > 0 ? b->z1 : b->z0) + p[3] < 0)
			return true;
	}
	return false;
}
static float over(float a, float b) { return a > 0 ? a : b < 0 ? -b : 0; }
static float how_far(const box_t *b)
{
	float x = over(b->x0, b->x1), y = over(b->y0, b->y1), z = over(b->z0, b->z1), d = sqrtf(x * x + y * y + z * z);
	return d > 1 ? d : 1;
}

// The lowest and highest of n x n sixteenths of a square from c, r; false: there is nothing in them
static bool span(const rl_square_t *q, int c, int r, int n, int *lo, int *hi)
{
	int a = 65535, b = 0;
	for (int y = r; y < r + n; y++)
		for (int x = c; x < c + n; x++) {
			if (q->lo[y * 8 + x] < a)
				a = q->lo[y * 8 + x];
			if (q->hi[y * 8 + x] > b)
				b = q->hi[y * 8 + x];
		}
	*lo = a;
	*hi = b;
	return a <= b;
}

// The height the mesh has at a corner: the mean round it, or a cliff would turn into spikes. Along a square's edge only what
// is on the edge counts, as the square beside it has the same there. In sixteenths of a centimetre over 4000 m down: whole numbers, so that two
// pieces side by side have the same at the corner they share, whichever way each comes by it (steps)
ALWAYS int32_t round_it(const uint32_t *px, int c, int r, int s, int32_t (*of)(int32_t))
{
	const uint32_t *p = px + r * RL_W + c;
	const int a = c && c < RL_SIDE ? s : 0, b = r && r < RL_SIDE ? s * RL_W : 0;
#define N(q) of((int32_t)((q) >> 16))
	return 4 * N(p[0]) + 2 * (N(p[a]) + N(p[-a]) + N(p[b]) + N(p[-b])) + N(p[a + b]) + N(p[a - b]) + N(p[b - a]) + N(p[-a - b]);
#undef N
}
ALWAYS int32_t as_it_is(int32_t n) { return n; }
static const int32_t by[3] = { 20, 1, 5 }, on[3] = { 0, 16 * 351368, 16 * 155640 };		// (rl_cm, of a sum of sixteen)
ALWAYS float corner(const uint32_t *px, int c, int r, int s, bool mixed, int32_t k, int32_t a)
{
	return (float)(mixed ? round_it(px, c, r, s, rl_cm) : round_it(px, c, r, s, as_it_is) * k + a);
}
// Which steps the numbers of these cells count, those half a cell of the mesh round them too (corner)
static uint8_t steps_of(const rl_square_t *q, int c, int r, int step)
{
	if (q->steps - 1 < 3)				// (the whole square is alike, as most are)
		return (uint8_t)(q->steps - 1);
	const int half = step >> 1, c0 = c - half < 0 ? 0 : (c - half) >> 4, r0 = r - half < 0 ? 0 : (r - half) >> 4;
	int c1 = (c + RL_N * step + half) >> 4, r1 = (r + RL_N * step + half) >> 4, lo = 65535, hi = 0;
	c1 = c1 > 7 ? 7 : c1;
	r1 = r1 > 7 ? 7 : r1;
	for (int y = r0; y <= r1; y++)
		for (int x = c0; x <= c1; x++) {
			const int k = y * 8 + x;
			if (q->lo[k] > q->hi[k])
				return 3;			// (nobody has measured there: its dots have the heights of others)
			lo = q->lo[k] < lo ? q->lo[k] : lo;
			hi = q->hi[k] > hi ? q->hi[k] : hi;
		}
	return hi < RL_DEEP ? 0 : lo >= RL_DEEP && hi < RL_DRY ? 1 : lo >= RL_DRY ? 2 : 3;
}

static int16_t s16(float v) { return (int16_t)(v < -32000 ? -32000 : v > 32000 ? 32000 : (int)v); }

// Where the pieces of a picture lie, to find the one beside another. Two of the same size, and with their heights from squares of the same size, have the very same
// corners along the side they share: nothing can show between them, so there is no skirt there. (On steep ground, as round White Island, the skirts were a fifth of all the cells drawn)
static uint16_t beside[256];
static unsigned place_of(int l, int step, int i, int j) { return ((unsigned)i * 7u ^ (unsigned)j * 61u ^ (unsigned)l * 37u ^ (unsigned)step * 11u) & 255u; }
static bool like(const rl_t *r, const rl_patch_t *p, int i, int j)
{
	for (int k = beside[place_of(p->l, p->step, i, j)]; k; k = r->patch[k - 1].next) {
		const rl_patch_t *const q = &r->patch[k - 1];
		if (q->i == i && q->j == j && q->l == p->l && q->step == p->step)
			return true;
	}
	return false;
}
static void skirts(rl_t *r)
{
	for (rl_patch_t *p = r->patch; p < r->patch + r->n; p++) {
		const int a = p->near_side & 3, b = p->near_side & 12;
		if (a && like(r, p, p->i + (a == 1 ? -1 : 1), p->j))
			p->skirts &= 12;
		if (b && like(r, p, p->i, p->j + (b == 4 ? 1 : -1)))
			p->skirts &= 3;
	}
}

static void put(rl_t *r, const rl_square_t *q, int l, int c0, int r0, int step, const box_t *b, int lo, int hi)
{
	if (r->n >= RL_PATCHES)
		return;
	rl_patch_t *p = &r->patch[r->n++];
	const float cell = (float)(1 << l), d = cell * (float)step, low = (rl_metres(hi) - rl_metres(lo)) * 0.12f;
	p->px = q->px;
	p->x = b->x0;
	p->y = b->y1;
	p->cell = cell;
	p->down = (low > 3 * cell ? low : 3 * cell) * r->v.stretch;
	p->c0 = (uint8_t)c0;
	p->r0 = (uint8_t)r0;
	p->step = (uint8_t)step;
	p->land = lo > ASHORE;
	p->steps = (lo < RL_DEEP) + (lo < RL_DRY) != (hi < RL_DEEP) + (hi < RL_DRY) ? 3 : steps_of(q, c0, r0, step);
	const int fc = b->x0 > 0 ? -1 : b->x1 < 0 ? RL_N : (int)(-b->x0 / d), fr = b->y1 < 0 ? -1 : b->y0 > 0 ? RL_N : (int)(b->y1 / d);
	p->fc = (int8_t)(fc > RL_N ? RL_N : fc);
	p->fr = (int8_t)(fr > RL_N ? RL_N : fr);
	p->near_side = p->skirts = (uint8_t)((b->x0 > 0 ? 1 : b->x1 < 0 ? 2 : 0) | (b->y1 < 0 ? 4 : b->y0 > 0 ? 8 : 0));
	const float along_ = 1 / (d * RL_N);
	p->l = (uint8_t)l;
	p->i = (int32_t)((b->x0 + r->v.eye[0] - r->ox) * along_ + 0.5f);
	p->j = (int32_t)((b->y0 + r->v.eye[1] - r->oy) * along_ + 0.5f);
	uint16_t *const at = &beside[place_of(l, step, p->i, p->j)];
	p->next = *at;
	*at = (uint16_t)r->n;				// (one more than its number)
}

// Where a piece's corners are on the picture, and the feet of its skirts: the edges nearest to you let down by a few cells
static void corners(const rl_t *r, rl_patch_t *p)
{
	const uint32_t *px = p->px;
	const int step = p->step, half = step >> 1;
	const bool mixed = p->steps == 3;
	const int32_t k16 = mixed ? 0 : by[p->steps], a16 = mixed ? 0 : on[p->steps];
	const float d = p->cell * (float)step, zk = r->v.stretch / 1600.0f, z0 = -4000.0f * r->v.stretch - r->v.eye[2];
	const float f16 = r->mf * 16, cx = r->mx * 16 - 8, cy = r->my * 16 - 8, izk = r->v.izk;		// (- 8: a dot's middle)
	const float Ra = r->mr[0] * d * f16, Rb = r->mr[1] * d * f16, Rz = r->mr[2] * zk * f16;		// one corner on, one row on, one up
	const float Ua = r->mu[0] * d * f16, Ub = r->mu[1] * d * f16, Uz = r->mu[2] * zk * f16;
	const float Fa = r->v.fwd[0] * d, Fb = r->v.fwd[1] * d, Fz = r->v.fwd[2] * zk;
	float a0 = (p->x * r->mr[0] + p->y * r->mr[1] + z0 * r->mr[2]) * f16, b0 = (p->x * r->mu[0] + p->y * r->mu[1] + z0 * r->mu[2]) * f16,
		w0 = p->x * r->v.fwd[0] + p->y * r->v.fwd[1] + z0 * r->v.fwd[2];
	int x0 = 32767, x1 = -32768, y0 = 32767, y1 = -32768, k = 0;
	for (int j = 0; j <= RL_N; j++) {
		float a = a0, b = b0, w = w0;
		int ya = 32767, yb = -32768;
		for (int i = 0; i <= RL_N; i++, k++) {
			const float z = corner(px, p->c0 + i * step, p->r0 + j * step, half, mixed, k16, a16), wz = w + z * Fz, v = 1.0f / (wz < NEAR_M ? NEAR_M : wz), n = izk * v;
			const int sx = s16(cx + (a + z * Rz) * v), sy = s16(cy - (b + z * Uz) * v);
			p->sx[k] = (int16_t)sx;
			p->sy[k] = (int16_t)sy;
			p->iz[k] = (uint16_t)(n > 65500 ? 65500 : n);
			if (sx < x0) x0 = sx;
			if (sx > x1) x1 = sx;
			if (sy < ya) ya = sy;
			if (sy > yb) yb = sy;
			a += Ra;
			b += Ua;
			w += Fa;
		}
		p->ry0[j] = (int16_t)ya;
		p->ry1[j] = (int16_t)yb;
		if (ya < y0) y0 = ya;
		if (yb > y1) y1 = yb;
		a0 -= Rb;
		b0 -= Ub;
		w0 -= Fb;
	}
	for (int s = 0; s < 2; s++) {
		if (!(p->skirts >> (2 * s) & 3))
			continue;
		const int far = p->near_side >> (2 * s + 1) & 1 ? RL_N : 0;
		const float dx = p->down * r->mr[2] * f16, dy = p->down * r->mu[2] * f16;
		for (int i = 0; i <= RL_N; i++) {
			const int v = s ? far * (RL_N + 1) + i : i * (RL_N + 1) + far;
			const float n = izk / (float)p->iz[v], nw = n - p->down * r->v.fwd[2], q = 1.0f / (nw < NEAR_M ? NEAR_M : nw);
			const int kx = s16(cx + (((float)p->sx[v] - cx) * n - dx) * q), ky = s16(cy - ((cy - (float)p->sy[v]) * n - dy) * q);
			p->kx[s][i] = (int16_t)kx;
			p->ky[s][i] = (int16_t)ky;
			p->kz[s][i] = p->iz[v];
			if (kx < x0) x0 = kx;
			if (kx > x1) x1 = kx;
			if (ky < y0) y0 = ky;
			if (ky > y1) y1 = ky;
		}
	}
	p->x0 = (int16_t)(x0 >> 4);
	p->x1 = (int16_t)((x1 >> 4) + 1);
	p->y0 = (int16_t)(y0 >> 4);
	p->y1 = (int16_t)((y1 >> 4) + 1);
	if (p->x1 < 0 || p->x0 >= r->v.w)
		p->y1 = p->y0 = -32000;				// beside the picture
}

// n x n cells of the mesh from c, row; cut smaller while a cell is large on the screen and has dots to give
static void part(rl_t *r, const rl_square_t *q, int l, int c, int row, int step, const box_t *b, int lo, int hi, float big)
{
	const float d = how_far(b), off = r->fine ? 1 : d / r->near_by;
	if (step == 1 || (float)step * (float)(1 << l) * r->mf / d <= big * (lo > ASHORE ? r->plain : off < 1 ? 1 : off < COARSER ? off : COARSER)) {
		put(r, q, l, c, row, step, b, lo, hi);
		return;
	}
	const int half = RL_N / 2 * step, right = b->x0 + b->x1 < 0, south = b->y0 + b->y1 > 0;	// the half you stand nearest to
	const float mx = (b->x0 + b->x1) / 2, my = (b->y0 + b->y1) / 2;
	for (int k = 0; k < 4; k++) {
		int i = (k & 1) ^ right, j = (k >> 1) ^ south, c1 = c + i * half, r1 = row + j * half, a = lo, z = hi;
		if (half >= 16 && !span(q, c1 >> 4, r1 >> 4, half >> 4, &a, &z))
			continue;
		const float z0 = rl_metres(a) * r->v.stretch - r->v.eye[2], z1 = rl_metres(z) * r->v.stretch - r->v.eye[2];
		const box_t s = { i ? mx : b->x0, j ? b->y0 : my, i ? b->x1 : mx, j ? my : b->y1, z0, z1 };
		if (!out_of_sight(r, &s))
			part(r, q, l, c1, r1, step / 2, &s, a, z, big);
	}
}

static void visit(rl_t *r, int l, int bi, int bj, const rl_square_t *q)
{
	const float side = (float)(64 << l), cell = (float)(1 << l);
	const int c = (bi & 1) * 64, row = bj & 1 ? 0 : 64;
	int lo, hi;
	if (!span(q, c >> 4, row >> 4, 4, &lo, &hi))
		return;
	box_t b = { r->ox + (float)bi * side - r->v.eye[0], r->oy + (float)bj * side - r->v.eye[1], 0, 0,
		    rl_metres(lo) * r->v.stretch - r->v.eye[2], rl_metres(hi) * r->v.stretch - r->v.eye[2] };
	b.x1 = b.x0 + side;
	b.y1 = b.y0 + side;
	if (out_of_sight(r, &b))
		return;
	// how large a cell is on the screen: across, and squeezed as the ground is seen from the side
	const float d = how_far(&b), up = -(b.z0 + b.z1) * 0.5f / d, k = up > 0.25f ? up < 1 ? sqrtf(up) : 1 : 0.5f;
	const float plain = lo > ASHORE ? r->plain : 1;
	if (cell * r->mf / d * (r->fine ? (1 + k) * 0.5f : k) > (r->fine ? 1.7f : TURN) * r->coarse * plain && l > 0 && there(r, l - 1, bi, bj)) {
		const rl_square_t *s = square(r, l - 1, bi, bj, d);
		if (s) {
			const int e = b.x0 + b.x1 < 0, n = b.y0 + b.y1 < 0;
			for (int m = 0; m < 4; m++)
				visit(r, l - 1, 2 * bi + ((m & 1) ^ e), 2 * bj + ((m >> 1) ^ n), s);
			return;
		}
	}
	part(r, q, l, c, row, 8, &b, lo, hi, r->fine ? 20 : MESH);			// (part eases off on land by itself)
}

void rl_scene(rl_t *r, float x, float y) { r->ox = x; r->oy = y; }
void rl_begin(rl_t *r)
{
	r->frame++;
	r->n = 0;
	r->missing = 0;
	memset(beside, 0, sizeof(beside));
	const rl_square_t *q = square(r, RL_TOP, 0, 0, 0);
	if (q) {
		const int e = r->ox + RL_SCENE / 2 < r->v.eye[0], n = r->oy + RL_SCENE / 2 < r->v.eye[1];
		for (int m = 0; m < 4; m++)
			visit(r, RL_TOP, (m & 1) ^ e, (m >> 1) ^ n, q);
	}
	skirts(r);
	if (r->n >= RL_PATCHES)				// too much for one picture: the next has larger cells
		r->coarse *= 1.12f;
	else if (r->coarse > 1 && r->n < RL_PATCHES * 3 / 4)
		r->coarse = r->coarse > 1.05f ? r->coarse / 1.05f : 1;
#ifdef RL_COUNT
	memset(r->work, 0, sizeof(r->work));
	rl_work_ = r->work;
#endif
	*r->share = (rl_share_t){ 0 };
	r->cut = false;
	r->last[0] = r->last[1] = -9;
}

// ---- Drawing the ground -----------------------------------------------------------------------------------------------
// One core's band: rows y0 to y1 of the picture, a row more over and under it than it is for
typedef struct { uint32_t *g; uint16_t *z; int w, y0, y1; uint32_t *full; } job_t;	// g: row y0's first dot, w + 2 a row; z: how near it is, w + 4

// How far along one row a slanted edge goes, 1/65536 dots: down from (x0, y0) to (x1, y1), both 1/16 dots
ALWAYS int32_t slant(int dx, int dy)
{
	static const uint32_t part[65] = {			// 2^20 / dy
		0, 1048576, 524288, 349525, 262144, 209715, 174763, 149797, 131072, 116508, 104858, 95325, 87381, 80660, 74898, 69905, 65536,
		61681, 58254, 55188, 52429, 49932, 47663, 45590, 43691, 41943, 40330, 38836, 37449, 36158, 34953, 33825, 32768, 31775, 30840,
		29959, 29127, 28340, 27594, 26887, 26214, 25575, 24966, 24385, 23831, 23302, 22795, 22310, 21845, 21400, 20972, 20560, 20165,
		19784, 19418, 19065, 18725, 18396, 18079, 17772, 17476, 17190, 16913, 16644, 16384 };
	if (dy <= 64)
		return (int32_t)(((int64_t)dx * part[dy]) >> 4);
	return (int32_t)((float)dx / (float)dy * 65536.0f);
}

// How a dot is kept for a smooth picture: the height's number in 1/256 of a step, and the light or the colour with more steps than one dot of the
// ground has. Sea and land aren't mixed: at the shore the nearest dot decides
//   sea   0 1 B LLLLL.LLLLLLLL KK GGGGGG.GGGGGGGG	land  1 RRRRR.RRRRR 0 GGGGG.GGGGG BBBBB.BBBBB
#define FULL	0x40000000u
#define FBARS	0x20000000u
#define SP(q)	(((q) & 0x7C00u) << 11 | ((q) & 0x03E0u) << 5 | ((q) & 0x1Fu))
#define LG(q)	(((q) >> 10 & 31u) << 16 | ((q) >> 4 & 63u))
ALWAYS uint32_t finer(uint32_t n)			// one dot of the ground that way
{
	return n & RL_LAND ? RL_LAND << 16 | SP(n) << 5 : FULL | (n & 3u) << 14 | (n & RL_BARS) << 26 | LG(n) << 8;
}
// The dots between four of the ground's. mixed: their light too, where the ground's dots are larger than the screen's
ALWAYS void smooth(const uint32_t *t, int32_t u, int32_t v, uint32_t *g, const bool mixed)
{
	const uint32_t *p = t + (v >> 16) * RL_W + (u >> 16);
	const uint32_t fu = (uint32_t)u >> 8 & 255u, fv = (uint32_t)v >> 8 & 255u;
	const uint32_t a = p[0], b = p[1], c = p[RL_W], d = p[RL_W + 1], n = fv < 128 ? fu < 128 ? a : b : fu < 128 ? c : d;
	if (!(n & RL_ANY))
		return;
	if (mixed && a & b & c & d & RL_LAND) {
		const uint32_t x = fu >> 4, y = fv >> 4, wb = (16 * x - x * y) >> 3, wc = (16 * y - x * y) >> 3, wa = (256 - 16 * x - 16 * y + x * y) >> 3;
		g[0] = (n >> 16) << 8;			// (near enough: there are no lines on it)
		g[1] = RL_LAND << 16 | ((SP(a) * wa + SP(b) * wb + SP(c) * wc + SP(d) * (32 - wa - wb - wc)) & 0x7FFFFFFFu);
		return;
	}
	const int32_t ha = (int32_t)(a >> 16), hb = (int32_t)(b >> 16), hc = (int32_t)(c >> 16), hd = (int32_t)(d >> 16);
	const int32_t top = (ha << 8) + (hb - ha) * (int32_t)fu, bot = (hc << 8) + (hd - hc) * (int32_t)fu;
	g[0] = (uint32_t)(top + (((bot - top) >> 4) * (int32_t)fv >> 4));
	if (mixed && !((a | b | c | d) & RL_LAND) && (a & 7u) && (b & 7u) && (c & 7u) && (d & 7u)) {
		const uint32_t x = fu >> 4, y = fv >> 4, wd = x * y, wb = 16 * x - wd, wc = 16 * y - wd, wa = 256 - 16 * x - 16 * y + wd;
		g[1] = FULL | (n & 3u) << 14 | (n & RL_BARS) << 26 | (LG(a) * wa + LG(b) * wb + LG(c) * wc + LG(d) * wd);
		return;
	}
	g[1] = finer(n);
}

// What changes over a cell: the place on the square and the nearness, from dot (x, y) of the screen
typedef struct {
	int x, y;
	uint32_t uv, uvx, uvy;			// quickly: row and column, 8.8 bits each, in one word
	// (the two below are right on the dots the cell has. On the way to them from the way's own corner a sum can run past what the
	// word holds, and comes back: they are added unsigned, where that is no more than going round)
	uint32_t u, v, ux, uy, vx, vy;		// smoothly: 16.16
	uint32_t iz, izx, izy;			// 16.14
	uint32_t dot, dot2;			// all of it one dot of the ground (a skirt)
} way_t;
enum { QUICK, LAND, SMOOTH, MIXED };		// how a picture is drawn: each has its own copy of what is below. LAND: quickly, and no lines on it
typedef struct { uint32_t *g; uint16_t *z; uint32_t uv, u, v, iz; } line_t;	// a row of the screen, where the way is at its dot x

typedef struct { int x, y; } pt_t;			// 1/16 dots
// Ground behind ground. Everything is drawn nearest first and a dot keeps what came first, so a piece all of whose dots in a band
// are taken already would change nothing there: it is passed over before any of the work for it is done. Looking down on the sea
// floor little lies behind anything; looking flat across it from low down, most of the map does. (The same was tried of every single
// cell, and of the skirts: on the pretend P4 the asking took as long as it saved, so it is asked of whole pieces alone.)
//
// Whether every dot of columns x0 to x1 - 1 in rows y0 to y1 - 1 of this band has ground on it: asked of whole blocks of eight dots,
// and what is found full is remembered, a bit for each row of each block (full: three words a block), so no full row of a block is
// looked at twice. per: words to a dot (2 in a sharp picture, where the second says whether there is anything)
#define FULL_WORDS	(RL_FULL / ((RL_ACROSS + 7) / 8))
static const uint8_t lowest[32] = { 0, 1, 28, 2, 29, 14, 24, 3, 30, 22, 20, 15, 25, 17, 4, 8, 31, 27, 13, 23, 21, 19, 16, 7, 26, 12, 18, 6, 11, 5, 10, 9 };
ALWAYS bool covered(const job_t *j, int x0, int x1, int y0, int y1, const int per)
{
	if (x0 < 0)
		x0 = 0;
	if (x1 > j->w)
		x1 = j->w;
	if (y0 < j->y0)
		y0 = j->y0;
	if (y1 > j->y1)
		y1 = j->y1;
	if (x0 >= x1 || y0 >= y1)
		return true;				// none of it is in this band
	const int a = y0 - j->y0, b = y1 - j->y0, last = (x1 - 1) >> 3, words = (j->w + 2) * per;
	for (int k = a >> 5; k <= (b - 1) >> 5; k++) {
		const int lo = k << 5, f = a > lo ? a - lo : 0, t = b - lo < 32 ? b - lo : 32;
		const uint32_t rows = (t == 32 ? ~0u : (1u << t) - 1) & ~((1u << f) - 1);
		for (int c = x0 >> 3; c <= last; c++) {
			uint32_t *const full = j->full + c * FULL_WORDS + k;
			uint32_t need = rows & ~*full;
			if (!need)
				continue;
			const uint32_t *const g0 = j->g + lo * words + ((c << 3) + 1) * per - 1;
			const int n = j->w - (c << 3) < 8 ? j->w - (c << 3) : 8;
			do {
				const uint32_t low = need & (0u - need);
				const uint32_t *g = g0 + lowest[(low * 0x077CB531u) >> 27] * words;
				for (int i = 0; i < n; i++)
					if (!g[i * per])
						return false;
				*full |= low;
				need ^= low;
			} while (need);
		}
	}
	return true;
}
// ... asked only where the dots in its middle and at its corners all have something on them: while one is bare, it isn't hidden
ALWAYS bool taken(const job_t *j, int x, int y, const int per)
{
	x = x < 0 ? 0 : x >= j->w ? j->w - 1 : x;
	y = y < j->y0 ? j->y0 : y >= j->y1 ? j->y1 - 1 : y;
	return j->g[(y - j->y0) * (j->w + 2) * per + (x + 1) * per - 1] != 0;
}
ALWAYS bool hidden(const job_t *j, int x0, int x1, int y0, int y1, const int per)
{
	if (!taken(j, (x0 + x1) >> 1, (y0 + y1) >> 1, per) || !taken(j, x0 + 1, y0, per) || !taken(j, x1 - 2, y0, per) || !taken(j, x0 + 1, y1 - 1, per) ||
	    !taken(j, x1 - 2, y1 - 1, per))
		return false;
	return covered(j, x0, x1, y0, y1, per);
}

#ifdef RL_CHECK
int rl_judged_piece, rl_wrong, rl_asked, rl_yes;	// a check: what was judged hidden is drawn all the same, and the dots it puts down counted (none)
#endif
ALWAYS void row(const uint32_t *tex, const way_t *q, const line_t *l, int w, int32_t left, int32_t right, const int how, const bool flat)
{
	int x = (left + 65535) >> 16, n = (right + 65535) >> 16;
	if (x < 0)
		x = 0;
	if (n > w)
		n = w;
	n -= x;
	if (n <= 0)
		return;
	RL_DID(RL_ROWS, 1);
	RL_DID(RL_DOTS, n);
	const int dx = x - q->x;
	const uint32_t izx = q->izx;
	uint32_t iz = l->iz + (uint32_t)dx * izx;
	uint16_t *z = l->z + x;
	if (how < SMOOTH) {
		uint32_t *g = l->g + x, uv = l->uv + (uint32_t)dx * q->uvx;
		const uint32_t uvx = q->uvx;
		uint32_t *const end = g + n;
		do {
			if (!*g) {
#ifdef RL_CHECK
				rl_wrong += rl_judged_piece;
#endif
				// row * RL_W + column in one multiplication, and in bytes: the two are in the halves of one word
				const uint32_t *p = (const uint32_t *)(const void *)((const uint8_t *)tex + ((uv >> 8 & 0x00FF00FFu) * (65536u + RL_W) >> 14 & ~3u));
				uint32_t t = flat ? q->dot : *p;
				if (t & RL_ANY) {
					if (!flat && how == QUICK) {	// the height goes on evenly to the dots east and south of it
						const int32_t a = (int32_t)(t >> 16);
						const int32_t d = ((int32_t)(p[1] >> 16) - a) * (int32_t)(uv & 255u) + ((int32_t)(p[RL_W] >> 16) - a) * (int32_t)(uv >> 16 & 255u);
						t += (uint32_t)(d >> 8) << 16;
					}
					*g = t;
					*z = (uint16_t)(iz >> 14);
				}
			}
			uv += uvx;
			iz += izx;
			z++;
		} while (++g != end);
	} else {
		uint32_t *g = l->g + 2 * x;
		uint32_t *const end = g + 2 * n;
		const uint32_t ux = q->ux, vx = q->vx;
		uint32_t us = l->u + (uint32_t)dx * ux, vs = l->v + (uint32_t)dx * vx;
		do {
			if (!g[1]) {
#ifdef RL_CHECK
				rl_wrong += rl_judged_piece;
#endif
				if (flat) {
					g[0] = q->dot;
					g[1] = q->dot2;
				} else {
					const int32_t u = (int32_t)us, v = (int32_t)vs;
					smooth(tex, u < 0 ? 0 : u, v < 0 ? 0 : v, g, how == MIXED);
				}
				if (g[1])
					*z = (uint16_t)(iz >> 14);
			}
			us += ux;
			vs += vx;
			iz += izx;
			z++;
		} while ((g += 2) != end);
	}
}

ALWAYS void start(line_t *l, const job_t *j, const way_t *q, int y, const int how)
{
	const int dy = y - q->y, n = y - j->y0;
	l->g = j->g + n * (j->w + 2) * (how < SMOOTH ? 1 : 2);
	l->z = j->z + n * (j->w + 4);
	l->iz = q->iz + (uint32_t)dy * q->izy;
	if (how < SMOOTH) {
		l->uv = q->uv + (uint32_t)dy * q->uvy;
	} else {
		l->u = q->u + (uint32_t)dy * q->uy;
		l->v = q->v + (uint32_t)dy * q->vy;
	}
}
ALWAYS void down(line_t *l, const job_t *j, const way_t *q, const int how)
{
	l->g += (j->w + 2) * (how < SMOOTH ? 1 : 2);
	l->z += j->w + 4;
	l->iz += q->izy;
	if (how < SMOOTH) {
		l->uv += q->uvy;
	} else {
		l->u += q->uy;
		l->v += q->vy;
	}
}

// Three or four corners, clockwise on the screen, filled: an edge has the same dots from both its sides, so nothing shows between two
// cells and none is drawn twice
ALWAYS void fill(const job_t *j, const uint32_t *tex, const pt_t *p, const int n, const way_t *q, const int how, const bool flat)
{
	int t = 0, top = p[0].y, bottom = p[0].y;
	for (int i = 1; i < n; i++) {
		if (p[i].y < top) {
			top = p[i].y;
			t = i;
		}
		if (p[i].y > bottom)
			bottom = p[i].y;
	}
	int y = (top + 15) >> 4, y1 = (bottom + 15) >> 4;
	if (y < j->y0)
		y = j->y0;
	if (y1 > j->y1)
		y1 = j->y1;
	if (y >= y1)
		return;
	RL_DID(RL_CELLS, 1);
	line_t l;
	start(&l, j, q, y, how);
	int il = t, ir = t, yl = y, yr = y;		// the corner each side is at, and the row it goes round that corner in
	int32_t xl = 0, xr = 0, sl = 0, sr = 0;
	while (y < y1) {
		for (int i = 0; y >= yl && i < n; i++) {
			const pt_t a = p[il], b = p[il = il ? il - 1 : n - 1];
			yl = (b.y + 15) >> 4;
			if (yl > y) {
				sl = slant(b.x - a.x, b.y - a.y);
				xl = a.x * 4096 + (int32_t)(((int64_t)sl * (y * 16 - a.y)) >> 4);
			}
		}
		for (int i = 0; y >= yr && i < n; i++) {
			const pt_t a = p[ir], b = p[ir = ir == n - 1 ? 0 : ir + 1];
			yr = (b.y + 15) >> 4;
			if (yr > y) {
				sr = slant(b.x - a.x, b.y - a.y);
				xr = a.x * 4096 + (int32_t)(((int64_t)sr * (y * 16 - a.y)) >> 4);
			}
		}
		int stop = yl < yr ? yl : yr;
		if (stop > y1)
			stop = y1;
		if (stop <= y)
			return;
		for (; y < stop; y++, xl += sl, xr += sr) {
			row(tex, q, &l, j->w, xl, xr, how, flat);
			down(&l, j, q, how);
		}
	}
}

// A slope as way_t keeps it. A sliver of a cell can be steeper from one dot to the next than the word holds: as steep as it holds,
// then. C doesn't say what becomes of such a number and chips differ, so it is asked first. But not on the P4, whose own instruction
// for this stops at what the word holds: asking, nine times a cell, was 3 to 10 ms of a picture at rest there
#ifdef __riscv
ALWAYS uint32_t word(float v) { return (uint32_t)(int32_t)v; }
#else
ALWAYS uint32_t word(float v) { return (uint32_t)(int32_t)(v > 2147483520.0f ? 2147483520.0f : v < -2147483648.0f ? -2147483648.0f : v); }
#endif

// The way over a triangle whose corner o is dot (u, v) of the square, U and V away along its columns and rows by step dots.
// 0: it faces away. mx, my: a whole cell is to be drawn in one go with it, and its fourth corner is that far (1/16 dots) from where
// the other three would have it. Its dots are reckoned from those three, so the far corner's can come out past the cell: 2 if that
// is past the edge of the square itself, where there are none to take (seen edge on, a cell a few hundredths of a dot thin puts
// hundreds of the ground's dots into one of the screen's). It is drawn as two halves then, which keep to their own corners
ALWAYS int way(way_t *q, pt_t o, pt_t U, pt_t V, int u, int v, int step, int iz, int izu, int izv, const int how, const int mx, const int my)
{
	const float d = (float)U.x * (float)V.y - (float)U.y * (float)V.x;
	if (d <= 0)
		return 0;
	q->x = o.x >> 4;
	q->y = o.y >> 4;
	float k = 16.0f / d;
	if (d < 96)
		k = 0;					// thinner than a dot: its corner does for all of it
	const float s = k * (float)step, ux = s * (float)V.y, uy = -s * (float)V.x, vx = -s * (float)U.y, vy = s * (float)U.x;
	if (mx | my) {
		// (how far past: step * nu / d dots of the ground along its columns, step * nv / d along its rows. Most cells have whole
		// dots of the square to either side of that corner, and are known to keep to them without a division)
		const int nu = V.y * mx - V.x * my, nv = U.x * my - U.y * mx, pu = (nu < 0 ? -nu : nu) * step, pv = (nv < 0 ? -nv : nv) * step;
		const int ru = u + step < RL_SIDE - u - step ? u + step : RL_SIDE - u - step, rv = v + step < RL_SIDE - v - step ? v + step : RL_SIDE - v - step;
		if ((float)pu > d * (float)ru || (float)pv > d * (float)rv) {
			const float cu = (float)(u + step) + (ux * (float)mx + uy * (float)my) * 0.0625f, cv = (float)(v + step) + (vx * (float)mx + vy * (float)my) * 0.0625f;
			if (cu < -0.05f || cv < -0.05f || cu > RL_SIDE + 0.2f || cv > RL_SIDE + 0.2f)
				return 2;
		}
	}
	const float zx = k * ((float)izu * (float)V.y - (float)izv * (float)U.y), zy = k * ((float)izv * (float)U.x - (float)izu * (float)V.x);
	const float fx = (float)(o.x & 15) * 0.0625f, fy = (float)(o.y & 15) * 0.0625f;	// how far the corner is past that dot
	const float u0 = (float)u - ux * fx - uy * fy, v0 = (float)v - vx * fx - vy * fy;
	if (how >= SMOOTH) {
		q->u = word(u0 * 65536.0f);
		q->v = word(v0 * 65536.0f);
		q->ux = word(ux * 65536.0f);
		q->uy = word(uy * 65536.0f);
		q->vx = word(vx * 65536.0f);
		q->vy = word(vy * 65536.0f);
	} else {
		q->uv = ((uint32_t)(int32_t)(v0 * 256.0f + 64.0f) << 16) + (uint32_t)(int32_t)(u0 * 256.0f + 64.0f);	// (never under 0)
		q->uvx = ((uint32_t)(int32_t)(vx * 256.0f) << 16) + (uint32_t)(int32_t)(ux * 256.0f);
		q->uvy = ((uint32_t)(int32_t)(vy * 256.0f) << 16) + (uint32_t)(int32_t)(uy * 256.0f);
	}
	q->iz = word(((float)iz - zx * fx - zy * fy) * 16384.0f);
	q->izx = word(zx * 16384.0f);
	q->izy = word(zy * 16384.0f);
	return 1;
}

ALWAYS pt_t from(pt_t a, pt_t b) { return (pt_t){ a.x - b.x, a.y - b.y }; }
ALWAYS void patch(const job_t *j, const rl_patch_t *p, const int how)
{
	const uint32_t *tex = p->px;
	const int s = p->step, top = j->y0 * 16, bottom = j->y1 * 16, edge = j->w * 16;
	way_t q;
	for (int k = 0; k < 2; k++) {			// the skirts
		if (!(p->skirts >> (2 * k) & 3))
			continue;
		const int far = p->near_side >> (2 * k + 1) & 1 ? RL_N : 0;
		for (int i = 0; i < RL_N; i++) {
			const int a = k ? far * (RL_N + 1) + i : i * (RL_N + 1) + far, b = a + (k ? 1 : RL_N + 1);
			const pt_t A = { p->sx[a], p->sy[a] }, B = { p->sx[b], p->sy[b] }, C = { p->kx[k][i], p->ky[k][i] }, D = { p->kx[k][i + 1], p->ky[k][i + 1] };
			if ((A.y >= bottom && B.y >= bottom && C.y >= bottom && D.y >= bottom) || (A.y < top && B.y < top && C.y < top && D.y < top))
				continue;
			const int e = far * s, m = i * s + (s >> 1);
			uint32_t t = tex[(p->r0 + (k ? e : m)) * RL_W + p->c0 + (k ? m : e)];
			if (!(t & RL_ANY))
				continue;
			if (!(t & RL_LAND))
				t = (t & ~15u) | RL_GAP;	// no lines on it
			memset(&q, 0, sizeof(q));
			q.iz = (uint32_t)p->iz[a] << 14;
			q.dot = how < SMOOTH ? t : (t >> 16) << 8;
			q.dot2 = finer(t);
			// (which way round it is depends on the side: a hanging quarter turns with the edge)
			const bool turn = (int64_t)(B.x - A.x) * (C.y - A.y) - (int64_t)(B.y - A.y) * (C.x - A.x) < 0;
			const pt_t one[4] = { A, B, D, C }, two[4] = { B, A, C, D };
			fill(j, tex, turn ? two : one, 4, &q, how, true);
		}
	}
	const bool first = p->near_side & 5;		// which half of a cell is the nearer one
	const int fr = p->fr < 0 ? 0 : p->fr, fc = p->fc < 0 ? 0 : p->fc;
	const bool part_out = p->x0 < 0 || p->x1 >= j->w;
	for (int n = 0; n < RL_N; n++) {
		const int y = n < RL_N - fr ? fr + n : RL_N - 1 - n;
		const int ya = p->ry0[y] < p->ry0[y + 1] ? p->ry0[y] : p->ry0[y + 1], yb = p->ry1[y] > p->ry1[y + 1] ? p->ry1[y] : p->ry1[y + 1];
		if (yb < top || ya >= bottom)
			continue;
		for (int m = 0; m < RL_N; m++) {
			const int x = m < RL_N - fc ? fc + m : RL_N - 1 - m, k = y * (RL_N + 1) + x;
			const pt_t a = { p->sx[k], p->sy[k] }, b = { p->sx[k + 1], p->sy[k + 1] }, c = { p->sx[k + RL_N + 1], p->sy[k + RL_N + 1] },
				d = { p->sx[k + RL_N + 2], p->sy[k + RL_N + 2] };
			if (part_out && ((a.x < 0 && b.x < 0 && c.x < 0 && d.x < 0) || (a.x >= edge && b.x >= edge && c.x >= edge && d.x >= edge)))
				continue;
			const int za = p->iz[k], zb = p->iz[k + 1], zc = p->iz[k + RL_N + 1], zd = p->iz[k + RL_N + 2], u = p->c0 + x * s, v = p->r0 + y * s;
			// a cell whose opposite sides are all but the same is drawn in one go, any other as two halves
			const int bx = a.x + d.x - b.x - c.x, by = a.y + d.y - b.y - c.y, most = how < SMOOTH ? 11 : 6;
			if (bx <= most && bx >= -most && by <= most && by >= -most) {
				const int w = way(&q, a, from(b, a), from(c, a), u, v, s, za, zb - za, zc - za, how, bx, by);
				if (w == 1)
					fill(j, tex, (const pt_t[4]){ a, b, d, c }, 4, &q, how, false);
				if (w != 2)
					continue;
			}
			for (int h = 0; h < 2; h++) {
				if ((h == 0) == first) {
					if (way(&q, a, from(b, a), from(c, a), u, v, s, za, zb - za, zc - za, how, 0, 0))
						fill(j, tex, (const pt_t[3]){ a, b, c }, 3, &q, how, false);
				} else if (way(&q, d, from(d, c), from(d, b), u + s, v + s, s, zd, zd - zc, zd - zb, how, 0, 0)) {
					fill(j, tex, (const pt_t[3]){ b, d, c }, 3, &q, how, false);
				}
			}
		}
	}
}

// ---- From heights and light to colours --------------------------------------------------------------------------------
ALWAYS uint32_t mix565(uint32_t under, uint32_t over, uint32_t a)	// a: 0 all under .. 32 all over
{
	uint32_t u = (under | under << 16) & 0x07E0F81Fu, o = (over | over << 16) & 0x07E0F81Fu;
	u = (u + ((o - u) * a >> 5)) & 0x07E0F81Fu;
	return (u | u >> 16) & 0xFFFFu;
}
ALWAYS uint32_t to565(uint32_t c) { return (c >> 16 & 0xF81Fu) | (c & 0x07E0u); }

// Between two of the screen's own steps of colour a pattern keeps the mean right (dark water is all small steps): sixteenths of a
// step, two in turn along each row
static const uint8_t pattern[4][2] = { { 1, 9 }, { 13, 5 }, { 3, 11 }, { 15, 7 } };
#define DI(d) ((uint32_t)(d) * 2 * (1u << 22 | 1u << 11 | 1u))

// The depth lines. Between two of them a run of dots needs no division: the last two are remembered, and what kind each is. In the deep
// water a number's step is worth two here: 50 of them to the closest-set line, as 100 are in the sea over it. span: how far the numbers count
// alike: the upper of two deep lines can lie past where they stop
typedef struct { uint32_t from, span, every, kind, below, above, deep; } gap_t;
static const uint32_t apart[3][4] = { { 100, 500, 1000, 5000 }, { 1000, 5000, 10000, 10000 }, { 50, 250, 500, 2500 } };	// down to 100 m, under that, in the deep water
ALWAYS void between(const rl_t *r, gap_t *g, uint32_t n, uint32_t kind)	// n: a height's number
{
	const uint32_t deep = n < RL_DEEP, sort = (n < RL_LOW) + deep, m = deep ? n / 50 : RL_TENS + (n - RL_DEEP) / 100, end = deep ? RL_DEEP : sort ? RL_LOW : 1u << 20;
	g->from = r->gaps[kind][m].from;
	g->every = apart[sort][kind];
	g->span = g->from + g->every > end ? end - g->from : g->every;
	g->kind = kind;
	g->deep = deep;
	g->below = r->gaps[kind][m].below;
	g->above = r->gaps[kind][m].above;
}

// The depth's tint at a height: which, and the heights it is for
ALWAYS uint32_t tint_of(uint32_t n, uint32_t *from, uint32_t *span)
{
	uint32_t t = 0;
	while (t < 7 && n <= edges[t + 1])
		t++;
	*from = t < 7 ? (uint32_t)edges[t + 1] + 1 : 0;
	*span = t ? (uint32_t)edges[t] + 1 - *from : 65536;
	return t;
}
// ... with the deep water apart from the sea over it, which has the same tint: its numbers count otherwise
ALWAYS uint32_t tint_in(uint32_t n, uint32_t *from, uint32_t *span, uint32_t *deep)
{
	const uint32_t t = tint_of(n, from, span), d = n < RL_DEEP;
	if (t == 7) {
		*span = d ? RL_DEEP : *span - RL_DEEP;
		*from = d ? 0 : RL_DEEP;
	}
	*deep = d;
	return t;
}

// An estimate's lines need two and a half times the room a survey's do before one sort shows, and from far off four times (rl_look: few, in quarters):
// it is asked as if the ground fell that much steeper. Nobody has sounded there, and drawn as close as a survey's they were a tangle
ALWAYS uint32_t room_for(const rl_t *r, uint32_t at, bool estimate)
{
	if (estimate)
		at = at * r->few >> 2;
	return at > STEEPEST ? STEEPEST : at;
}

// How far off a dot is, as one of the shades there are of that
ALWAYS uint32_t fog_of(const rl_t *r, uint32_t z) { return r->fog_at[z < 4096 ? z >> 4 : 256 + (z >> 8)]; }
// ... and for how many dots from here on that is so: for eight at a time, but where a near edge stands before something far behind it, for one (what is
// far off may have faded away altogether, and would take the edge with it)
ALWAYS int fogged(const rl_t *r, const uint16_t *z, int left, uint32_t *fog)
{
	const int n = left < 8 ? left : 8;
	if (!*z) {				// (nothing here: as far as that goes)
		int k = 1;
		while (k < n && !z[k])
			k++;
		return k;
	}
	const uint32_t a = fog_of(r, *z);
	*fog = a;
	return z[n - 1] && a - fog_of(r, z[n - 1]) + 1 < 3 ? n : 1;
}

// A row at rest: every dot looked at for a line
static __attribute__((noinline)) void shade_smooth(const rl_t *r, const uint32_t *g, const uint16_t *z, uint16_t *o, int y)
{
	const int next = (r->v.w + 2) * 2;
	uint32_t d = pattern[y & 3][0], from = 1, span = 0, tint = 0, fog = 0, deep = 0;
	const uint32_t flip = d ^ pattern[y & 3][1];
	const int16_t (*const wide)[4] = r->wide;
	gap_t gap = { 0, 0, 0, 9, 0, 0, 0 };
	int32_t hp, h = (int32_t)g[-2], hn = (int32_t)g[0];
	uint16_t *const last = o + r->v.w;
	while (o < last) {
		const int n = fogged(r, z, (int)(last - o), &fog);
		uint16_t *const end = o + n;
		z += n;
		if (fog == RL_FOGS - 1) {		// all faded away: as where there is nothing
			g += 2 * (end - o);
			hn = (int32_t)g[0];
			while (o < end)
				*o++ = r->sky;
			h = (int32_t)g[-2];
			continue;
		}
		const uint32_t left = r->fog_left[fog], ink = r->ink[fog], aR = r->sky_add[fog][0], aG = r->sky_add[fog][1], aB = r->sky_add[fog][2];
		const uint32_t *mix = r->mix[fog][tint].base;
		do {
			const uint32_t t = g[1];
			hp = h;
			h = hn;
			g += 2;
			hn = (int32_t)g[0];
			d ^= flip;
			if (t >> 31) {
				RL_DID(RL_LANDS, 1);
				const uint32_t R = ((t >> 21 & 1023u) * left >> 5) + 2 * d + aR, G = ((t >> 10 & 1023u) * left >> 5) + d + aG, B = ((t & 1023u) * left >> 5) + 2 * d + aB;
				*o = (uint16_t)((R > 1023 ? 31 : R >> 5) << 11 | (G > 1023 ? 63 : G >> 4) << 5 | (B > 1023 ? 31 : B >> 5));
				continue;
			}
			if (!t) {
				*o = r->sky;
				continue;
			}
			RL_DID(RL_SHADED, 1);
			// how steeply it falls on the screen, from the dots all round (g is at the next one already)
			const int32_t a = hn - hp, b = (int32_t)(g[next - 2] - g[-next - 2]);
			const uint32_t num = (uint32_t)h >> 8;
			if (num - from >= span) {
				tint = tint_in(num, &from, &span, &deep);
				mix = r->mix[fog][tint].base;
			}
			const uint32_t fall = ((uint32_t)(a < 0 ? -a : a) + (uint32_t)(b < 0 ? -b : b)) << deep;
			uint32_t light = (t >> 16 & 0x1FFFu) + 16 * d, gl = (t & 0x3FFFu) + 16 * d;
			const uint32_t at = fall >> 10 > STEEPEST ? STEEPEST : fall >> 10;
			light = light > 0x1FFF ? 31 : light >> 8;
			gl = gl > 0x3FFF ? 63 : gl >> 8;
			uint32_t c = to565(mix[light] + mix[32 + gl] + DI(d));
			const bool guess = t >> 15 & 1u;	// (or no lines at all: that is asked below)
			const uint32_t how = r->how[(num < RL_LOW) + deep][room_for(r, at, guess)];
			if (how) {
				const uint32_t kind = how >> 24;
				uint32_t m = (uint32_t)h - (gap.from << 8);
				if (m >= gap.span << 8 || kind < gap.kind) {
					between(r, &gap, num, kind);
					m = (uint32_t)h - (gap.from << 8);
				}
				uint32_t e = (gap.every << 8) - m, l = gap.above;	// to the nearest line, and what kind it is
				if (m < e) {
					e = m;
					l = gap.below;
				}
				const int32_t in = wide[at][l] * (int32_t)fall - (int32_t)(e << (8 + deep));
				RL_DID(RL_LINED, in > 0);
				if (in > 0 && (t >> 14 & 3u) != RL_GAP && num - RL_DEEP >= RL_HOLE) {
					uint32_t v = (uint32_t)((float)in / (float)fall * 0.22727f);
					v = (v > 32 ? 32 : v) * (how >> (6 * l) & 63u) >> 5;
					v -= guess ? v >> 2 : 0;
					c = mix565(c, ink, v * r->lk[light] >> 5);
				}
			}
			if (t & FBARS && r->show & RL_RESERVE)
				c = mix565(c, r->red[fog], 15);
			*o = (uint16_t)c;
		} while (++o < end);
	}
}

// A row while it moves: first the ground's own colours, then the lines, eight dots at a time: where no line can be near all eight
// are passed over
static __attribute__((noinline)) void shade_quick(const rl_t *r, const uint32_t *g, const uint16_t *z, uint16_t *o, int y)
{
	uint32_t d = DI(pattern[y & 3][0]), from = 1, span = 0, tint = 0, fog = 0;
	const uint32_t flip = d ^ DI(pattern[y & 3][1]), sky = r->sky;
	uint16_t *const last = o + r->v.w;
	while (o < last) {
		const int n = fogged(r, z, (int)(last - o), &fog);
		uint16_t *const end = o + n;
		z += n;
		if (fog == RL_FOGS - 1) {		// all faded away: as where there is nothing
			g += end - o;
			while (o < end)
				*o++ = (uint16_t)sky;
			continue;
		}
		const uint32_t left = r->fog_left[fog];
		const uint32_t *dye = r->dye + (fog * 8 + tint) * 2048;
		do {
			const uint32_t t = *g++;
			d ^= flip;
			if (t & RL_LAND) {
				RL_DID(RL_LANDS, 1);
				const uint32_t c = (t & 0x7FE0u) << 1 | (t & 0x1Fu);
				*o = (uint16_t)(left == 32 ? c : mix565(sky, c, left));
				continue;
			}
			if (!t) {
				*o = (uint16_t)sky;
				continue;
			}
			RL_DID(RL_SHADED, 1);
			if ((t >> 16) - from >= span) {
				tint = tint_of(t >> 16, &from, &span);
				dye = r->dye + (fog * 8 + tint) * 2048;
			}
			*o = (uint16_t)to565(dye[t >> 4 & 2047u] + d);
		} while (++o < end);
	}
}
#define UP(q) ((int32_t)((q) >> 16))
static __attribute__((noinline)) void lines_quick(const rl_t *r, const uint32_t *g, const uint16_t *z, uint16_t *o)
{
	const int w = r->v.w, next = w + 2;
	const int32_t *const reach = r->reach;
	const uint32_t bars = r->show & RL_RESERVE ? RL_BARS : 0;
	gap_t gap = { 0, 0, 0, 9, 0, 0, 0 };
	for (int x = 0; x < w; x += 8) {
		const int end = x + 8 < w ? x + 8 : w, mid = x + 4 < w ? x + 4 : x;
		const uint32_t a = g[x], b = g[end - 1], c = g[mid], any = a | b | c;
		uint32_t near = 65535;				// no farther from a line than this can a dot be on it (in the deep water half of this)
		if ((!a || a & RL_LAND) && (!b || b & RL_LAND) && (!c || c & RL_LAND))
			continue;
		if (!(any & RL_LAND) && a && b && c) {		// all sea: can there be a line?
			const int32_t across = UP(a) - UP(b), v = UP(g[mid + next]) - UP(g[mid - next]);
			const uint32_t H = (uint32_t)UP(c), deep = H < RL_DEEP, s = (uint32_t)(across < 0 ? -across : across) << deep, fall = (s >> 2) + ((uint32_t)(v < 0 ? -v : v) << deep), how = r->how[(H < RL_LOW) + deep][room_for(r, fall >> 2, (a & b & c & 3u) == RL_COARSE)];
			if (how) {
				near = ((uint32_t)(reach[3] * (int32_t)fall) >> 8) * 3 / 2 + 4;
				if (H - gap.from >= gap.span || how >> 24 != gap.kind)
					between(r, &gap, H, how >> 24);
				const uint32_t far = (near + (s >> 1) + 8 + deep) >> deep, room = gap.span - 2 * far, m0 = gap.from + far;
				if (gap.span > 2 * far && (uint32_t)UP(a) - m0 < room && (uint32_t)UP(b) - m0 < room && (uint32_t)UP(c) - m0 < room && !(any & bars))
					continue;
			} else if (!(any & bars)) {
				continue;
			}
		}
		uint32_t fog = fog_of(r, z[mid]);
		const bool edge = fog_of(r, z[x]) - fog + 1 > 2 || fog_of(r, z[end - 1]) - fog + 1 > 2;	// (something near before something far: fogged)
		if (fog >= RL_FOGS - 2 && !edge)		// (as good as gone)
			continue;
		for (int i = x; i < end; i++) {
			const uint32_t t = g[i], H = t >> 16;
			uint32_t m = H - gap.from;
			if (m >= gap.span && t) {
				between(r, &gap, H, gap.kind > 3 ? 3 : gap.kind);
				m = H - gap.from;
			}
			if (m > near && gap.every - m > near && !(t & bars))
				continue;
			if (!t || t & RL_LAND)
				continue;
			if (edge && (fog = fog_of(r, z[i])) >= RL_FOGS - 2)
				continue;
			RL_DID(RL_LINED, 1);
			const int32_t p = UP(g[i + 1]) - UP(g[i - 1]), q = UP(g[i + next]) - UP(g[i - next]);
			const uint32_t deep = gap.deep, fall = ((uint32_t)(p < 0 ? -p : p) + (uint32_t)(q < 0 ? -q : q)) << deep, at = fall >> 2 > STEEPEST ? STEEPEST : fall >> 2;
			const bool guess = t & 2u;		// (an estimate, or no lines at all)
			const uint32_t *const hows = r->how[(H < RL_LOW) + deep], how = guess ? (t & 1u ? hows[room_for(r, at, true)] : 0) : hows[at];
			if (how) {
				if (how >> 24 < gap.kind) {
					between(r, &gap, H, how >> 24);
					m = H - gap.from;
				}
				uint32_t e = gap.every - m, l = gap.above;	// to the nearest line, and what kind it is
				if (m < e) {
					e = m;
					l = gap.below;
				}
				const int32_t in = r->wide[at][l] * (int32_t)fall - (int32_t)(e << (8 + deep));
				if (in > 0 && H - RL_DEEP >= RL_HOLE) {
					uint32_t k = (uint32_t)in * (fall < 256 ? r->inv[0][fall] : r->inv[1][fall >> 4]) >> 20;
					k = (k > 32 ? 32 : k) * (how >> (6 * l) & 63u) >> 5;
					k -= guess ? k >> 2 : 0;
					o[i] = (uint16_t)mix565(o[i], r->ink[fog], k * r->lk[t >> 10 & 31u] >> 5);
				}
			}
			if (t & bars)
				o[i] = (uint16_t)mix565(o[i], r->red[fog], 11);
		}
	}
}

// A band: its rows in the core's own memory, then their colours. A core that did the band beside it has two of the rows already
static __attribute__((noinline)) void quick(const rl_t *r, const job_t *j, const rl_patch_t *p) { (void)r; patch(j, p, QUICK); }
static __attribute__((noinline)) void inland(const job_t *j, const rl_patch_t *p) { patch(j, p, LAND); }
static __attribute__((noinline)) void smoothly(const rl_t *r, const job_t *j, const rl_patch_t *p)
{
	(void)r;
	if (p->step == 8)
		patch(j, p, SMOOTH);
	else
		patch(j, p, MIXED);
}

static void empty(const rl_t *r, int y, uint16_t *o)	// a row over all of the ground
{
	RL_DID(RL_EMPTY, r->v.w);
	memset(r->v.z + y * r->v.w, 0, (size_t)r->v.w * 2);
	for (const uint16_t *const end = o + r->v.w; o < end; o++)
		*o = r->sky;
}
#define STOPPED	(1 << 20)			// so many bands taken: there are none left for anyone
void rl_stop(rl_t *r) { __atomic_store_n(&r->share->bands, STOPPED, __ATOMIC_RELAXED); }
ALWAYS bool stopped(const rl_t *r) { return __atomic_load_n(&r->share->bands, __ATOMIC_RELAXED) >= STOPPED; }
static void band(rl_t *r, int core, int n, int top, uint16_t *out, int stride)	// top: the first row with ground on it
{
	const int z0 = n * r->band, z1 = z0 + r->band < r->v.h ? z0 + r->band : r->v.h, words = (r->v.w + 2) * (r->fine ? 2 : 1), rows = r->band + 2;
	uint32_t *g = r->g[core];			// row z0 - 1; the first dot of a row is after one that stays empty (two for z)
	const int zw = r->v.w + 4;
	uint16_t *z = (uint16_t *)(g + rows * words);
	// (a band has 66 rows at most; the radio's own pictures are never more than 540 dots across in memory, and a wider one goes without)
	uint32_t *const full = r->v.w <= RL_ACROSS ? r->full[core] : NULL;
	job_t j = { NULL, NULL, r->v.w, z0 - 1, z1 + 1, full };
	const size_t gb = (size_t)words * 4, zb = (size_t)zw * 2;
	if (z1 < top) {					// (nothing in it, and nothing in the row under it either)
		for (int y = z0; y < z1; y++)
			empty(r, y, out + y * stride);
		r->last[core] = -9;
		return;
	}
	if (r->last[core] == n - 1) {			// going down: its last two are the first two of this one
		memcpy(g, g + (rows - 2) * words, 2 * gb);
		memcpy(z, z + (rows - 2) * zw, 2 * zb);
		j.y0 += 2;
	} else if (r->last[core] == n + 1 && z1 - z0 == r->band) {	// going up
		memcpy(g + (rows - 2) * words, g, 2 * gb);
		memcpy(z + (rows - 2) * zw, z, 2 * zb);
		j.y1 -= 2;
	}
	r->last[core] = n;
	memset(g + (j.y0 - (z0 - 1)) * words, 0, (size_t)(j.y1 - j.y0) * gb);
	memset(z + (j.y0 - (z0 - 1)) * zw, 0, (size_t)(j.y1 - j.y0) * zb);
	j.g = g + (j.y0 - (z0 - 1)) * words + (r->fine ? 2 : 1);
	j.z = z + (j.y0 - (z0 - 1)) * zw + 2;
	if (full)
		memset(full, 0, sizeof(uint32_t) * FULL_WORDS * (size_t)((j.w + 7) / 8));
	for (int i = 0; i < r->n; i++) {
		const rl_patch_t *p = &r->patch[i];
		if (p->y1 < j.y0 || p->y0 >= j.y1)
			continue;
		// No more of this picture (rl_stop, from either core; or a finger is back on the glass, which this core is asked
		// about): the band is left as it is, half made. Whoever stops a picture doesn't show it
		if (!core && r->enough && r->enough()) {
			r->cut = true;
			rl_stop(r);
		}
		if (stopped(r))
			return;
		const bool behind = full && (r->fine ? hidden(&j, p->x0 - 1, p->x1 + 1, p->y0, p->y1 + 1, 2) : hidden(&j, p->x0 - 1, p->x1 + 1, p->y0, p->y1 + 1, 1));
#ifdef RL_CHECK
		rl_judged_piece = behind;
		rl_asked++;
		rl_yes += behind;
#elif !defined(NO_PIECE_SKIP)
		if (behind) {
			RL_DID(RL_BEHIND, 1);
			continue;
		}
#endif
		RL_DID(RL_VISITS, 1);
		if (r->fine)
			smoothly(r, &j, p);
		else if (p->land)
			inland(&j, p);
		else
			quick(r, &j, p);
	}
	for (int y = z0; y < z1; y++) {
		if (y < top) {
			empty(r, y, out + y * stride);
			continue;
		}
		const uint32_t *a = g + (y - z0 + 1) * words + (r->fine ? 2 : 1);
		const uint16_t *b = z + (y - z0 + 1) * zw + 2;
		memcpy(r->v.z + y * r->v.w, b, (size_t)r->v.w * 2);	// (both on whole words, so this is quick)
		if (r->fine) {
			shade_smooth(r, a, b, out + y * stride, y);
		} else {
			shade_quick(r, a, b, out + y * stride, y);
			lines_quick(r, a, b, out + y * stride);
		}
	}
}

void rl_work(rl_t *r, int core, uint16_t *out, int stride)
{
	int i, n = 0;
	while ((i = __atomic_fetch_add(&r->share->todo, 1, __ATOMIC_RELAXED)) < r->n) {
		corners(r, &r->patch[i]);
		n++;
	}
	__atomic_fetch_add(&r->share->done, n, __ATOMIC_RELEASE);
	while (__atomic_load_n(&r->share->done, __ATOMIC_ACQUIRE) < r->n)
		;						// (the other core's last one: some microseconds)
	int top = r->v.h;
	for (const rl_patch_t *p = r->patch; p < r->patch + r->n; p++)
		if (p->y1 >= 0 && p->y0 < top)
			top = p->y0;
	// then the bands: one core from the top down, the other from the bottom up, until they meet
	const int bands = (r->v.h + r->band - 1) / r->band;
	for (int k = core ? bands - 1 : 0; __atomic_fetch_add(&r->share->bands, 1, __ATOMIC_RELAXED) < bands; k += core ? -1 : 1) {
		band(r, core, k, top, out, stride);		// (which looks, piece by piece, whether the picture is still wanted)
	}
}

// ---- Over the picture ---------------------------------------------------------------------------------------------------
ALWAYS int under(float v) { const int i = (int)v; return i - ((float)i > v); }		// the whole number under it, and over it
ALWAYS int over_(float v) { const int i = (int)v; return i + ((float)i < v); }
// One piece of a line, its edges smooth, where nothing is in front of it: a and b are x, y and the nearness
static void piece(const rl_view_t *q, uint16_t *out, int stride, const float *a, const float *b, float half, uint16_t c, int full)
{
	float dx = b[0] - a[0], dy = b[1] - a[1];
	const bool steep = fabsf(dy) > fabsf(dx);
	const int u = steep, v = !steep, nu = steep ? q->h : q->w, nv = steep ? q->w : q->h;
	if (a[u] > b[u]) {
		const float *t = a;
		a = b;
		b = t;
	}
	float len = b[u] - a[u];
	if (len < 1e-3f)
		return;
	const float k = (b[v] - a[v]) / len, kz = (b[2] - a[2]) / len, wide = half * sqrtf(1 + k * k);
	int i0 = over_(a[u] - 0.5f), i1 = over_(b[u] - 0.5f);
	if (i0 < 0)
		i0 = 0;
	if (i1 > nu)
		i1 = nu;
	for (int i = i0; i < i1; i++) {
		const float t = (float)i + 0.5f - a[u], m = a[v] + k * t - 0.5f, z = (a[2] + kz * t) * 1.012f + 2;
		int j0 = over_(m - wide - 0.5f), j1 = under(m + wide + 0.5f);
		if (j0 < 0)
			j0 = 0;
		if (j1 >= nv)
			j1 = nv - 1;
		for (int j = j0; j <= j1; j++) {
			const int x = steep ? j : i, y = steep ? i : j;
			if ((float)q->z[y * q->w + x] > z)
				continue;
			float cover = wide + 0.5f - fabsf((float)j - m);
			uint16_t *o = out + y * stride + x;
			*o = mix565(*o, c, (uint32_t)((cover > 1 ? 1 : cover) * (float)full));
		}
	}
}
void rl_line(const rl_view_t *q, uint16_t *out, int stride, const float *p, int n, int step, float width, uint16_t c, int a)
{
	float was[3] = { 0 }, now[3], x, y, w;
	bool had = false;
	for (int i = 0; i < n; i = i + step < n - 1 || i == n - 1 ? i + step : n - 1) {
		const bool have = rl_project(q, p[3 * i], p[3 * i + 1], p[3 * i + 2], &x, &y, &w);
		if (have) {
			lies(q, x, y, &now[0], &now[1]);
			now[2] = q->izk / w;
			if (had) {
				if (i < n - 1 && fabsf(now[0] - was[0]) + fabsf(now[1] - was[1]) < 0.7f)
					continue;	// less than a dot on: with the next
				if (!((now[0] < 0 && was[0] < 0) || (now[1] < 0 && was[1] < 0) || (now[0] > (float)q->w && was[0] > (float)q->w) ||
				      (now[1] > (float)q->h && was[1] > (float)q->h)))
					piece(q, out, stride, was, now, width * 0.5f, c, a);
			}
			memcpy(was, now, sizeof(now));
		}
		had = have;
	}
}
void rl_edges(const rl_view_t *q, rl_edges_t *e)	// each side of the picture as a plane through the eye: how much across, how much away
{
	const float s[4] = { q->cx, (float)q->W - q->cx, q->cy, (float)q->H - q->cy };
	float *const to[4] = { e->left, e->right, e->top, e->foot };
	for (int i = 0; i < 4; i++) {
		const float n = 1 / sqrtf(q->f * q->f + s[i] * s[i]);
		to[i][0] = q->f * n;
		to[i][1] = s[i] * n;
	}
}
bool rl_inside(const rl_view_t *q, const rl_edges_t *e, float x, float y, float z, float radius, float *off)
{
	const float d[3] = { x - q->eye[0], y - q->eye[1], z * q->stretch - q->eye[2] };
	const float a = d[0] * q->right[0] + d[1] * q->right[1], b = d[0] * q->up[0] + d[1] * q->up[1] + d[2] * q->up[2],
		c = d[0] * q->fwd[0] + d[1] * q->fwd[1] + d[2] * q->fwd[2];
	*off = c;
	return c > -radius && a * e->left[0] + c * e->left[1] > -radius && c * e->right[1] - a * e->right[0] > -radius &&
	       c * e->top[1] - b * e->top[0] > -radius && b * e->foot[0] + c * e->foot[1] > -radius;
}

// ---- A small picture to the size of the glass ----------------------------------------------------------------------------
// Each of its rows is made longer first, in the chip's own memory (rows.h: dots half way and a quarter of the way to the next), and the
// screen's rows are those, and what lies between two of them. Any part of it can be made by itself, so the cores can share it
typedef uint32_t __attribute__((may_alias)) two_t;	// two dots in one word
#define TWO(p) ((const two_t *)(const void *)(p))
#define LONG_DOTS ((RL_ACROSS + 31) & ~7)		// dots of the glass along a row in memory, at most, and room to run over in
#define PART_DOTS ((RL_ACROSS / 2 + 23) & ~7)		// (each row on 16 bytes, for the vector unit)
#define ROW_ALIGNED __attribute__((aligned(16)))

// Three dots of one: it, and two on the way to the next
static __attribute__((noinline)) void threes(uint16_t *out, const uint16_t *s, const uint16_t *near, const uint16_t *far, int n)
{
	const two_t *a = TWO(s), *p = TWO(near), *q = TWO(far);
	two_t *o = (two_t *)(void *)out;
	for (const two_t *const end = a + (n + 1) / 2; a < end; o += 3) {
		const uint32_t A = *a++, P = *p++, Q = *q++;
		o[0] = (A & 0xFFFF) | P << 16;
		o[1] = (Q & 0xFFFF) | (A & 0xFFFF0000u);
		o[2] = P >> 16 | (Q & 0xFFFF0000u);
	}
}
// Five dots of two
static __attribute__((noinline)) void fives(uint16_t *out, const uint16_t *s, const uint16_t *mid, const uint16_t *near, const uint16_t *far, int n)
{
	const two_t *a = TWO(s), *m = TWO(mid), *p = TWO(near), *q = TWO(far);
	two_t *o = (two_t *)(void *)out;
	for (const two_t *const end = a + (n + 3) / 4 * 2; a < end; a += 2, m += 2, p += 2, q += 2, o += 5) {
		const uint32_t M = m[0], N = m[1];
		o[0] = (a[0] & 0xFFFF) | M << 16;
		o[1] = (q[0] & 0xFFFF) | (p[0] & 0xFFFF0000u);
		o[2] = M >> 16 | a[1] << 16;
		o[3] = (N & 0xFFFF) | q[1] << 16;
		o[4] = p[1] >> 16 | (N & 0xFFFF0000u);
	}
}
typedef struct { uint16_t dots[2][LONG_DOTS] ROW_ALIGNED; int of[2]; } long_t;	// rows made longer, the last two
static const uint16_t *longer(const rl_view_t *v, const uint16_t *in, int i, long_t *l)
{
	const int k = i & 1, w = v->w;
	if (l->of[k] == i)
		return l->dots[k];
	l->of[k] = i;
	uint16_t s[PART_DOTS] ROW_ALIGNED, next[PART_DOTS] ROW_ALIGNED, m[PART_DOTS] ROW_ALIGNED, p[PART_DOTS] ROW_ALIGNED, q[PART_DOTS] ROW_ALIGNED;
	const uint16_t *const row = in + i * w;
	const int n = (w + 7) & ~3;				// (a few more than there are: whole words come out, and the last dot goes on)
	memcpy(s, row, (size_t)w * 2);
	for (int x = w; x <= n; x++)
		s[x] = row[w - 1];
	row_next(next, s, n);
	uint16_t *const o = l->dots[k];
	if (v->by < 2.25f) {
		row_mid(m, s, next, n);
		row_zip(o, s, m, n);
	} else if (v->by < 2.75f) {
		row_mid(m, s, next, n);
		row_near(p, s, next, n);
		row_near(q, next, s, n);
		fives(o, s, m, p, q, n);
	} else {
		row_near(p, s, next, n);
		row_near(q, next, s, n);
		threes(o, s, p, q, n);
	}
	return o;
}
int rl_large_rows(const rl_view_t *v) { return v->way == RL_UP ? v->H : v->W; }
void rl_enlarge_rows(const rl_view_t *v, const uint16_t *in, uint16_t *out, int stride, int y0, int y1)
{
	const int W = v->way == RL_UP ? v->W : v->H, last = v->h - 1, kind = v->by < 2.25f ? 0 : v->by < 2.75f ? 1 : 2;
	long_t l;
	l.of[0] = l.of[1] = -1;
	for (int y = y0; y < y1; y++) {
		static const uint8_t fifth[5] = { 0, 2, 3, 1, 2 };
		const int at = kind == 0 ? y >> 1 : kind == 1 ? y * 2 / 5 : y / 3;
		int q = kind == 0 ? y & 1 ? 2 : 0 : kind == 1 ? fifth[y % 5] : y % 3 + (y % 3 == 2);	// quarters of the way to the next row
		const int i = at < last ? at : last, j = i < last ? i + 1 : i;
		uint16_t *const o = out + y * stride;
		const uint16_t *const a = longer(v, in, i, &l);
		if (i == j)
			q = 0;
		const uint16_t *const b = q ? longer(v, in, j, &l) : a;
		if (!q)
			row_copy(o, a, W);
		else if (q == 2)
			row_mid(o, a, b, W);
		else if (q == 1)
			row_near(o, a, b, W);
		else
			row_near(o, b, a, W);
	}
}
void rl_enlarge(const rl_view_t *v, const uint16_t *in, uint16_t *out, int stride) { rl_enlarge_rows(v, in, out, stride, 0, rl_large_rows(v)); }
