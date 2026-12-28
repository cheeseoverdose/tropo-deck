// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
//
// Drawings (SVG): read by PlutoSVG and drawn by PlutoVG (dec/), straight into the part of the page that is being drawn, at the
// size it has there. All the memory that one takes is kept together, and there is only so much of it: a drawing that wants more
// isn't drawn, wherever in it that happens
#include "svgdraw.h"
#include "front.h"
#include <libnsfb_plot.h>
#include <math.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include "plutosvg.h"
#include "plutovg-private.h"

void svg_document_size(plutosvg_document_t *d, float w, float h);
void svg_document_path(plutosvg_document_t *d, bool new_one);
void svg_document_says(const plutosvg_document_t *d, bool *w, bool *h, bool *box);

// ---- Memory ----------------------------------------------------------------------------------------------------------
typedef struct block {
	struct block *next, *before;
	size_t n;
	size_t even;		// (what follows begins at a multiple of 16)
} block_t;
typedef struct {
	block_t *first;
	size_t held, most;
} pool_t;
static pool_t *pool;		// whose it is that is taken now
static jmp_buf out;

void *svg_malloc(size_t n)
{
	block_t *b = NULL;
	if (n <= pool->most && pool->held + n <= pool->most)
		b = malloc(sizeof(block_t) + n);
	if (!b)
		longjmp(out, 1);
	*b = (block_t){ .next = pool->first, .n = n };
	if (pool->first)
		pool->first->before = b;
	pool->first = b;
	pool->held += n;
	return b + 1;
}
void *svg_calloc(size_t n, size_t each)
{
	if (each && n > (size_t)-1 / each)
		longjmp(out, 1);
	return memset(svg_malloc(n * each), 0, n * each);
}
static void drop(pool_t *p, block_t *b)
{
	if (b->before)
		b->before->next = b->next;
	else
		p->first = b->next;
	if (b->next)
		b->next->before = b->before;
	p->held -= b->n;
	free(b);
}
void svg_free(void *p)
{
	if (p)
		drop(pool, (block_t *)p - 1);
}
void *svg_realloc(void *p, size_t n)
{
	block_t *b = p ? (block_t *)p - 1 : NULL;
	void *q = svg_malloc(n);
	if (b) {
		memcpy(q, p, b->n < n ? b->n : n);
		drop(pool, b);
	}
	return q;
}
static void empty(pool_t *p)
{
	while (p->first)
		drop(p, p->first);
}

// ---- What PlutoVG has in files that are left out ---------------------------------------------------------------------
plutovg_surface_t *plutovg_surface_create_for_data(unsigned char *data, int width, int height, int stride)
{
	plutovg_surface_t *s = svg_malloc(sizeof(*s));
	plutovg_init_reference(s);
	s->width = width;
	s->height = height;
	s->stride = stride;
	s->data = data;
	return s;
}
plutovg_surface_t *plutovg_surface_create(int width, int height) { (void)width; (void)height; return NULL; }
plutovg_surface_t *plutovg_surface_reference(plutovg_surface_t *s) { plutovg_increment_reference(s); return s; }
void plutovg_surface_destroy(plutovg_surface_t *s)
{
	if (plutovg_destroy_reference(s))
		svg_free(s);
}
int plutovg_surface_get_width(const plutovg_surface_t *s) { return s->width; }
int plutovg_surface_get_height(const plutovg_surface_t *s) { return s->height; }
plutovg_font_face_t *plutovg_font_face_reference(plutovg_font_face_t *f) { return f; }
void plutovg_font_face_destroy(plutovg_font_face_t *f) { (void)f; }
void plutovg_font_face_cache_destroy(plutovg_font_face_cache_t *c) { (void)c; }

// ---- One drawing -----------------------------------------------------------------------------------------------------
struct svg_doc {
	pool_t mem;
	plutosvg_document_t *d;
	float w, h;
	bool fit;		// it is fitted in by its viewBox, or by nothing at all. If not it is stretched
	bool broken;
};
#define MOST_DOC (4u << 20)
#define MOST_DRAW (4u << 20)

svg_doc_t *svg_open(const char *s, size_t n)
{
	svg_doc_t *volatile d = calloc(1, sizeof(*d));
	bool w = false, h = false, box = false;
	if (!d || n > MOST_DOC) {
		free(d);
		return NULL;
	}
	d->mem.most = MOST_DOC;
	pool = &d->mem;
	if (setjmp(out) == 0)
		d->d = plutosvg_document_load_from_data(s, (int)n, -1, -1, NULL, NULL);
	else
		d->d = NULL;
	if (!d->d) {
		empty(&d->mem);
		free(d);
		return NULL;
	}
	d->w = plutosvg_document_get_width(d->d);
	d->h = plutosvg_document_get_height(d->d);
	svg_document_says(d->d, &w, &h, &box);
	d->fit = box || !w || !h;
	return d;
}

void svg_close(svg_doc_t *d)
{
	if (!d)
		return;
	empty(&d->mem);
	free(d);
}

void svg_size(const svg_doc_t *d, float *w, float *h)
{
	*w = d->w;
	*h = d->h;
}

uint32_t *svg_pixels(svg_doc_t *d, int x, int y, int w, int h, float scale, int x0, int y0, int cw, int ch)
{
	static pool_t draw = { .most = MOST_DRAW };
	uint32_t *volatile px;
	if (w <= 0 || h <= 0 || cw <= 0 || ch <= 0 || d->broken)
		return NULL;
	px = calloc((size_t)cw * (size_t)ch, 4);
	if (!px)
		return NULL;

	pool = &draw;
	if (setjmp(out) == 0) {
		plutovg_surface_t *s = plutovg_surface_create_for_data((unsigned char *)px, cw, ch, cw * 4);
		plutovg_canvas_t *v = plutovg_canvas_create(s);
		plutovg_matrix_t m;
		plutovg_matrix_init_translate(&m, (float)(x - x0), (float)(y - y0));
		if (d->fit) {
			plutovg_matrix_scale(&m, scale, scale);
			svg_document_size(d->d, (float)w / scale, (float)h / scale);
		} else {
			plutovg_matrix_scale(&m, (float)w / d->w, (float)h / d->h);
			svg_document_size(d->d, d->w, d->h);
		}
		plutovg_canvas_set_matrix(v, &m);
		svg_document_path(d->d, true);
		// (one with no end of parts, or that is made of itself over and over, isn't drawn at all: it would take as long for each row of it)
		if (!plutosvg_document_render(d->d, NULL, v, NULL, NULL, NULL))
			d->broken = true;
	} else {
		d->broken = true;	// (it is as it was when it stopped, and that may be in the middle of something)
	}
	svg_document_path(d->d, false);
	empty(&draw);
	if (d->broken) {
		free(px);
		return NULL;
	}

	// from a color that is taken times how much there is of it, in the order b g r a, to one that isn't, r g b a
	for (int i = 0; i < cw * ch; i++) {
		const uint32_t p = px[i], a = p >> 24;
		uint32_t r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
		if (!a) {
			px[i] = 0;
			continue;
		}
		if (a != 255) {
			r = (r * 255 + a / 2) / a;
			g = (g * 255 + a / 2) / a;
			b = (b * 255 + a / 2) / a;
			r = r > 255 ? 255 : r;
			g = g > 255 ? 255 : g;
			b = b > 255 ? 255 : b;
		}
		px[i] = a << 24 | b << 16 | g << 8 | r;
	}
	return px;
}

bool svg_draw(svg_doc_t *d, int x, int y, int w, int h, float scale)
{
	nsfb_t *to = framebuffer_current_surface();
	nsfb_bbox_t c;
	if (!to)
		return true;		// (it is only being asked what is where)
	nsfb_plot_get_clip(to, &c);
	if (c.x0 < x)
		c.x0 = x;
	if (c.y0 < y)
		c.y0 = y;
	if (c.x1 > x + w)
		c.x1 = x + w;
	if (c.y1 > y + h)
		c.y1 = y + h;
	if (c.x1 <= c.x0 || c.y1 <= c.y0)
		return true;
	uint32_t *px = svg_pixels(d, x, y, w, h, scale, c.x0, c.y0, c.x1 - c.x0, c.y1 - c.y0);
	if (!px)
		return false;
	nsfb_plot_bitmap(to, &c, px, c.x1 - c.x0, c.y1 - c.y0, c.x1 - c.x0, true);
	free(px);
	return true;
}
