// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
//
// The letters: how wide a text is, where it may be cut, and drawing it. They come from the typefaces that the P4 hands over
// (a pack of TrueType files, fonts.py), never from a site: a font is a program for a complicated machine, and one from
// a stranger is a way in. A letter none of them has is a small box. Each is drawn once at each size and kept while there is room
#include "front.h"
#include "svgdraw.h"
#include "netsurf/layout.h"
#include "netsurf/plot_style.h"
#include "netsurf/plotters.h"
#include "utils/utf8.h"
#include "netsurf/browser.h"
#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_assert(x) ((void)0)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"	// (only some of it is used)
#include "stb_truetype.h"
#pragma GCC diagnostic pop

#define FACES 12
typedef struct {
	stbtt_fontinfo f;
	uint8_t family, bold, italic, order;	// order: 0 one of the text's own; others are asked for what those lack
	float asc, desc;		// of the size
} face_t;
static face_t face[FACES];
static int nface;

typedef struct glyph {
	struct glyph *next, *older, *newer;
	uint32_t c;
	uint16_t px;
	uint8_t f;			// the face that was asked for
	int16_t adv, left, top, w, h;	// adv: in 64ths of a pixel
	uint8_t b[];
} glyph_t;
#define BUCKETS 1024
static glyph_t *table[BUCKETS], *oldest, *newest;
static size_t held;
#define HOLD (640u << 10)

bool text_start(const void *pack, size_t n)
{
	const uint8_t *b = pack;
	nface = 0;
	if (n < 8 || memcmp(b, "TWF1", 4))
		return false;
	const int k = b[4];
	for (int i = 0; i < k && i < FACES; i++) {
		const uint8_t *e = b + 8 + 12 * i;
		const uint32_t at = e[0] | e[1] << 8 | e[2] << 16 | (uint32_t)e[3] << 24, len = e[4] | e[5] << 8 | e[6] << 16 | (uint32_t)e[7] << 24;
		face_t *f = &face[nface];
		if (at > n || len > n - at || !stbtt_InitFont(&f->f, b + at, 0))
			continue;
		int a, d, g;
		stbtt_GetFontVMetrics(&f->f, &a, &d, &g);
		const float s = stbtt_ScaleForMappingEmToPixels(&f->f, 1);
		f->asc = (float)a * s;
		f->desc = (float)-d * s;
		f->family = e[8];
		f->bold = e[9];
		f->italic = e[10];
		f->order = e[11];
		nface++;
	}
	return nface > 0;
}

static int pick(const struct plot_font_style *s)
{
	const int fam = s->family == PLOT_FONT_FAMILY_MONOSPACE ? 1 : s->family == PLOT_FONT_FAMILY_SERIF ? 2 : 0;
	const bool bold = s->weight >= 600, it = s->flags & (FONTF_ITALIC | FONTF_OBLIQUE);
	int best = 0, most = -1;
	for (int i = 0; i < nface; i++) {
		if (face[i].order)
			continue;
		const int v = (face[i].family == fam ? 8 : face[i].family == 0 ? 4 : 0) + (face[i].bold == bold ? 2 : 0) + (face[i].italic == it ? 1 : 0);
		if (v > most) {
			most = v;
			best = i;
		}
	}
	return best;
}

static int px_of(const struct plot_font_style *s)	// 0: there is nothing to be seen of them
{
	if (s->size == 0)
		return 0;
	const int p = (int)(((int64_t)s->size * browser_get_dpi() / 72 + PLOT_STYLE_SCALE / 2) / PLOT_STYLE_SCALE);
	return p < 5 ? 5 : p > 200 ? 200 : p;
}

static void unlink_(glyph_t *g)
{
	if (g->older)
		g->older->newer = g->newer;
	else
		oldest = g->newer;
	if (g->newer)
		g->newer->older = g->older;
	else
		newest = g->older;
}
static void put_newest(glyph_t *g)
{
	g->older = newest;
	g->newer = NULL;
	if (newest)
		newest->newer = g;
	else
		oldest = g;
	newest = g;
}

static unsigned slot(int f, int px, uint32_t c) { return (c * 31u + (unsigned)px * 131u + (unsigned)f * 977u) % BUCKETS; }

static glyph_t *get(int f, int px, uint32_t c)
{
	const unsigned h = slot(f, px, c);
	for (glyph_t *g = table[h]; g; g = g->next)
		if (g->c == c && g->px == px && g->f == f) {
			if (g != newest) {
				unlink_(g);
				put_newest(g);
			}
			return g;
		}
	int use = f, idx = c == 0xAD ? 0 : stbtt_FindGlyphIndex(&face[f].f, (int)c);
	for (int i = 0; !idx && i < nface; i++)		// one of the others that has it
		if (face[i].order && (idx = stbtt_FindGlyphIndex(&face[i].f, (int)c)) != 0)
			use = i;
	const int mark = c >= LIST_DISC && c <= LIST_SQUARE ? (int)(c - LIST_DISC) + 1 : 0;	// what a list's lines begin with: drawn here
	if (mark)
		idx = 0;
	const float s = stbtt_ScaleForMappingEmToPixels(&face[use].f, (float)px);
	int adv = 0, lsb, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
	const bool none = !idx;
	if (none) {		// a box; nothing at all for the signs that sites' own fonts have in the private places
		const bool hush = (c >= 0xE000 && c <= 0xF8FF) || c >= 0xF0000 || (c >= 0x200B && c <= 0x200F) || (c >= 0xFE00 && c <= 0xFE0F) || c < 0x20 || c == 0xAD || c == 0x2060 || c == 0xFEFF;
		adv = mark ? px * 22 : hush ? 0 : px * 38;
		x1 = mark ? px * 34 / 100 + 1 : hush ? 0 : px / 2;
		y0 = mark ? -(px * 48 / 100) : hush ? 0 : -(px * 2 / 3);
		y1 = mark ? y0 + x1 : 0;
	} else {
		stbtt_GetGlyphHMetrics(&face[use].f, idx, &adv, &lsb);
		adv = (int)lroundf((float)adv * s * 64);
		stbtt_GetGlyphBitmapBox(&face[use].f, idx, s, s, &x0, &y0, &x1, &y1);
	}
	const int w = x1 - x0, hh = y1 - y0;
	const size_t n = sizeof(glyph_t) + (size_t)w * (size_t)hh;
	while (oldest && held + n > HOLD) {
		glyph_t *o = oldest, **p = &table[slot(o->f, o->px, o->c)];
		while (*p != o)
			p = &(*p)->next;
		*p = o->next;
		held -= sizeof(glyph_t) + (size_t)o->w * (size_t)o->h;
		unlink_(o);
		free(o);
	}
	glyph_t *g = malloc(n);
	if (!g)
		return NULL;
	*g = (glyph_t){ .c = c, .px = (uint16_t)px, .f = (uint8_t)f, .adv = (int16_t)adv, .left = (int16_t)x0, .top = (int16_t)-y0, .w = (int16_t)w, .h = (int16_t)hh };
	if (mark) {
		const float r = (float)px * 0.165f > 1.5f ? (float)px * 0.165f : 1.5f, t = (float)px * 0.05f > 1 ? (float)px * 0.05f : 1, mid = (float)w / 2;
		for (int y = 0; y < hh; y++)
			for (int x = 0; x < w; x++) {
				const float dx = fabsf((float)x + 0.5f - mid), dy = fabsf((float)y + 0.5f - mid), d = mark == 3 ? fmaxf(dx, dy) * 1.15f : hypotf(dx, dy);
				const float in = mark == 2 ? fminf(r - d, d - (r - t)) : r - d;
				g->b[y * w + x] = (uint8_t)(255 * (in < -0.5f ? 0 : in > 0.5f ? 1 : in + 0.5f));
			}
	} else if (none) {
		for (int y = 0; y < hh; y++)
			for (int x = 0; x < w; x++)
				g->b[y * w + x] = y == 0 || y == hh - 1 || x == 0 || x == w - 1 ? 150 : 0;
	} else if (n > sizeof(glyph_t)) {
		stbtt_MakeGlyphBitmap(&face[use].f, g->b, w, hh, w, s, s, idx);
	}
	held += n;
	g->next = table[h];
	table[h] = g;
	put_newest(g);
	return g;
}

// ---- What the layout asks --------------------------------------------------------------------------------------------
// How much farther on the next letter is
static int room_after(const struct plot_font_style *s, const glyph_t *g)
{
	return g ? g->adv + s->letter_spacing + (g->c == ' ' || g->c == 0xA0 ? s->word_spacing : 0) : 0;
}

static nserror width(const struct plot_font_style *s, const char *t, size_t n, int *w)
{
	const int f = pick(s), px = px_of(s);
	int x = 0;
	for (size_t i = 0; i < n && px; i = utf8_next(t, n, i)) {
		const glyph_t *g = get(f, px, utf8_to_ucs4(t + i, n - i));
		x += room_after(s, g);
	}
	*w = (x + 32) >> 6;
	return NSERROR_OK;
}

static nserror position(const struct plot_font_style *s, const char *t, size_t n, int want, size_t *at, int *ax)
{
	const int f = pick(s), px = px_of(s);
	int x = 0, last = 0;
	size_t i = px ? 0 : n, was = 0;
	while (i < n) {
		const glyph_t *g = get(f, px, utf8_to_ucs4(t + i, n - i));
		last = x;
		was = i;
		x += room_after(s, g);
		i = utf8_next(t, n, i);
		if (x >> 6 >= want)
			break;
	}
	if (i > 0 && (x >> 6) - want > want - (last >> 6)) {	// the one before is nearer
		*at = was;
		*ax = last >> 6;
	} else {
		*at = i;
		*ax = x >> 6;
	}
	return NSERROR_OK;
}

// Whether a line may end right before the letter at i, in a text where there is no blank. After a hyphen in a word, after a slash
// in an address, where a site says so, and between any two signs of Chinese and Japanese
static bool wide(uint32_t c) { return (c >= 0x2E80 && c < 0xA000) || (c >= 0xAC00 && c < 0xD7B0) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFF00 && c < 0xFFF0) || (c >= 0x20000 && c < 0x30000); }
bool text_may_end(const char *t, size_t n, size_t i)
{
	if (i == 0 || i >= n || ((unsigned char)t[i] & 0xC0) == 0x80 || t[i] == ' ')
		return false;
	size_t was = i - 1;
	while (was > 0 && ((unsigned char)t[was] & 0xC0) == 0x80)
		was--;
	const uint32_t a = utf8_to_ucs4(t + was, i - was), b = utf8_to_ucs4(t + i, n - i);
	const bool letter = (b >= '0' && b <= '9') || (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || b >= 0xC0;
	if (a == '-')			// ("-5" and "--all" stay whole)
		return letter && was > 0 && t[was - 1] != ' ' && t[was - 1] != '-' && !(b >= '0' && b <= '9' && t[was - 1] >= '0' && t[was - 1] <= '9');
	if (a == '/')
		return letter && !(b >= '0' && b <= '9') && was > 0 && t[was - 1] != '/' && t[was - 1] != ' ';
	if (a == 0xAD || a == 0x200B || a == 0x2010 || a == 0x2013 || a == 0x2014)
		return b != ')' && b != '.' && b != ',';
	if (wide(a) || wide(b))		// (but no line begins with a full stop or a bracket that closes)
		return !((b >= 0x3001 && b <= 0x3002) || b == 0xFF0C || b == 0xFF0E || b == 0xFF01 || b == 0xFF1F || b == 0x300D || b == 0x300F || b == 0xFF09 ||
			 b == ')' || b == '.' || b == ',' || a == '(' || a == 0x300C || a == 0x300E || a == 0xFF08);
	return false;
}

static nserror split(const struct plot_font_style *s, const char *t, size_t n, int room, size_t *at, int *ax)
{
	const int f = pick(s), px = px_of(s);
	int x = 0, sx = 0;
	size_t i = px ? 0 : n, sp = 0, over = 0;
	while (i < n) {
		const uint32_t c = utf8_to_ucs4(t + i, n - i);
		const glyph_t *g = get(f, px, c);
		if (c == ' ' || (i > 0 && text_may_end(t, n, i))) {
			sp = i;
			sx = x;
		}
		x += room_after(s, g);
		i = utf8_next(t, n, i);
		if (x >> 6 >= room && sp) {
			*at = sp;
			*ax = sx >> 6;
			return NSERROR_OK;
		}
		if (x >> 6 >= room && !over)
			over = i;
		if (over && i - over > 2000)
			break;		// (a word as long as that is cut anyhow: its end isn't looked for again for each line of it)
	}
	*at = n;
	*ax = (x + 32) >> 6;
	return NSERROR_OK;
}

struct gui_layout_table *text_layout(void)
{
	static struct gui_layout_table t = { .width = width, .position = position, .split = split };
	return &t;
}

// Letters that what is behind them shows through: a says how little, of 255
static void faint(nsfb_t *to, const nsfb_bbox_t *at, const glyph_t *g, unsigned a, nsfb_colour_t c)
{
	uint8_t row[128];
	for (int y = 0; y < g->h; y++)
		for (int x = 0; x < g->w; x += (int)sizeof(row)) {
			const int n = g->w - x < (int)sizeof(row) ? g->w - x : (int)sizeof(row);
			for (int i = 0; i < n; i++)
				row[i] = (uint8_t)((g->b[y * g->w + x + i] * a + 127) / 255);
			nsfb_bbox_t r = { at->x0 + x, at->y0 + y, at->x0 + x + n, at->y0 + y + 1 };
			nsfb_plot_glyph8(to, &r, row, n, c);
		}
}
nserror text_plot(const struct redraw_context *ctx, const struct plot_font_style *s, int x, int y, const char *t, size_t n)
{
	(void)ctx;
	const int f = pick(s), px = px_of(s);
	nsfb_t *to = framebuffer_current_surface();
	nsfb_bbox_t clip;
	int at = x * 64;
	const unsigned a = 255 - (s->foreground >> 24);
	const nsfb_colour_t c = s->foreground & 0xFFFFFF;
	if (!a || !px)
		return NSERROR_OK;
	nsfb_plot_get_clip(to, &clip);
	for (size_t i = 0; i < n; i = utf8_next(t, n, i)) {
		glyph_t *g = get(f, px, utf8_to_ucs4(t + i, n - i));
		if (!g)
			continue;
		nsfb_bbox_t b;
		b.x0 = ((at + 32) >> 6) + g->left;
		b.y0 = y - g->top;
		b.x1 = b.x0 + g->w;
		b.y1 = b.y0 + g->h;
		if (g->w && g->h && b.x0 < clip.x1 && b.x1 > clip.x0 && b.y0 < clip.y1 && b.y1 > clip.y0)
			a < 255 ? faint(to, &b, g, a, c) : (void)nsfb_plot_glyph8(to, &b, g->b, g->w, c);
		at += room_after(s, g);
	}
	return NSERROR_OK;
}

// ---- The letters of drawings (svgdraw.h) -----------------------------------------------------------------------------
float svg_letter(svg_face_t want, uint32_t c, const svg_pen_t *pen, void *p, float x, float y, float wide, float tall)
{
	const struct plot_font_style s = { .family = want.mono ? PLOT_FONT_FAMILY_MONOSPACE : PLOT_FONT_FAMILY_SANS_SERIF, .weight = want.bold ? 700 : 400,
		.flags = want.italic ? FONTF_ITALIC : FONTF_NONE };
	int use = pick(&s), idx = stbtt_FindGlyphIndex(&face[use].f, (int)c), adv, lsb;
	for (int i = 0; !idx && i < nface; i++)
		if (face[i].order && (idx = stbtt_FindGlyphIndex(&face[i].f, (int)c)) != 0)
			use = i;
	if (!idx)
		return c < 0x20 || (c >= 0xE000 && c <= 0xF8FF) ? 0 : 0.6f;
	const float em = stbtt_ScaleForMappingEmToPixels(&face[use].f, 1);
	stbtt_GetGlyphHMetrics(&face[use].f, idx, &adv, &lsb);
	if (pen) {
		stbtt_vertex *v = NULL;
		const int n = stbtt_GetGlyphShape(&face[use].f, idx, &v);
		bool open = false;
		for (int i = 0; i < n; i++) {
			const float vx = x + (float)v[i].x * em * wide, vy = y - (float)v[i].y * em * tall;
			if (v[i].type == STBTT_vmove) {
				if (open)
					pen->end(p);
				pen->move(p, vx, vy);
				open = true;
			} else if (v[i].type == STBTT_vline) {
				pen->line(p, vx, vy);
			} else if (v[i].type == STBTT_vcurve) {
				pen->curve(p, x + (float)v[i].cx * em * wide, y - (float)v[i].cy * em * tall, vx, vy);
			}
		}
		if (open)
			pen->end(p);
		if (v)
			stbtt_FreeShape(&face[use].f, v);
	}
	return (float)adv * em;
}
