// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
//
// The bitmaps that pictures are unpacked into: a libnsfb surface each, as NetSurf's own framebuffer front end has them. None is
// made that is too big for the memory there is, whatever a picture says its size is
#include "front.h"
#include "netsurf/bitmap.h"
#include "netsurf/content.h"
#include "netsurf/plotters.h"
#include <libnsfb_plot.h>

#define MOST (1536 * 1024)		// pixels

static void *b_create(int w, int h, enum gui_bitmap_flags flags)
{
	if (w <= 0 || h <= 0 || w > 32767 || h > 32767 || (int64_t)w * h > MOST)
		return NULL;
	nsfb_t *b = nsfb_new(NSFB_SURFACE_RAM);
	if (!b)
		return NULL;
	if (nsfb_set_geometry(b, w, h, flags & BITMAP_OPAQUE ? NSFB_FMT_XBGR8888 : NSFB_FMT_ABGR8888) == -1 || nsfb_init(b) == -1) {
		nsfb_free(b);
		return NULL;
	}
	return b;
}
static void b_destroy(void *b) { nsfb_free(b); }
static unsigned char *b_buffer(void *b)
{
	unsigned char *p = NULL;
	nsfb_get_buffer(b, &p, NULL);
	return p;
}
static size_t b_line(void *b)
{
	int n = 0;
	nsfb_get_buffer(b, NULL, &n);
	return (size_t)n;
}
static void b_set_opaque(void *b, bool y) { nsfb_set_geometry(b, 0, 0, y ? NSFB_FMT_XBGR8888 : NSFB_FMT_ABGR8888); }
bool framebuffer_bitmap_get_opaque(void *b)
{
	enum nsfb_format_e f;
	nsfb_get_geometry(b, NULL, NULL, &f);
	return f != NSFB_FMT_ABGR8888;
}
static int b_width(void *b) { int w = 0; nsfb_get_geometry(b, &w, NULL, NULL); return w; }
static int b_height(void *b) { int h = 0; nsfb_get_geometry(b, NULL, &h, NULL); return h; }
static void b_modified(void *b) { (void)b; }

// (a small picture of a page, for a list of them: the P4 makes its own)
static nserror b_render(struct bitmap *b, struct hlcache_handle *c) { (void)b; (void)c; return NSERROR_NOT_IMPLEMENTED; }

static struct gui_bitmap_table table = {
	.create = b_create, .destroy = b_destroy, .set_opaque = b_set_opaque, .get_opaque = framebuffer_bitmap_get_opaque, .get_buffer = b_buffer,
	.get_rowstride = b_line, .get_width = b_width, .get_height = b_height, .modified = b_modified, .render = b_render,
};
struct gui_bitmap_table *framebuffer_bitmap_table = &table;
