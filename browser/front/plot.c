/*
 * Copyright 2008, 2010 Vincent Sanders <vince@simtec.co.uk>
 * Copyright 2026 The Tropo Deck Authors
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

// What a page is drawn with. From NetSurf's own frontends/framebuffer/framebuffer.c, without its windows and typefaces
#include "front.h"
#include "utils/utils.h"
#include "netsurf/bitmap.h"
#include "netsurf/plotters.h"
#include "framebuffer/fbfx.h"
#include <libnsfb_plot.h>
#include <libnsfb_plot_util.h>
#include <string.h>

static nsfb_t *to;		// what is drawn on now

nsfb_t *framebuffer_current_surface(void) { return to; }
nsfb_t *framebuffer_set_surface(nsfb_t *s)
{
	nsfb_t *was = to;
	to = s;
	return was;
}

static nserror p_clip(const struct redraw_context *ctx, const struct rect *clip)
{
	(void)ctx;
	nsfb_bbox_t c = { clip->x0, clip->y0, clip->x1, clip->y1 };
	return nsfb_plot_set_clip(to, &c) ? NSERROR_OK : NSERROR_INVALID;
}

static nserror p_arc(const struct redraw_context *ctx, const plot_style_t *s, int x, int y, int r, int a, int b)
{
	(void)ctx;
	return nsfb_plot_arc(to, x, y, r, a, b, s->fill_colour) ? NSERROR_OK : NSERROR_INVALID;
}

static nserror p_disc(const struct redraw_context *ctx, const plot_style_t *s, int x, int y, int r)
{
	(void)ctx;
	nsfb_bbox_t e = { x - r, y - r, x + r, y + r };
	if (s->fill_type != PLOT_OP_TYPE_NONE)
		nsfb_plot_ellipse_fill(to, &e, s->fill_colour);
	if (s->stroke_type != PLOT_OP_TYPE_NONE)
		nsfb_plot_ellipse(to, &e, s->stroke_colour);
	return NSERROR_OK;
}

static nserror p_line(const struct redraw_context *ctx, const plot_style_t *s, const struct rect *l)
{
	(void)ctx;
	nsfb_bbox_t r = { l->x0, l->y0, l->x1, l->y1 };
	nsfb_plot_pen_t pen;
	if (s->stroke_type == PLOT_OP_TYPE_NONE)
		return NSERROR_OK;
	memset(&pen, 0, sizeof(pen));
	pen.stroke_type = s->stroke_type == PLOT_OP_TYPE_DOT || s->stroke_type == PLOT_OP_TYPE_DASH ? NFSB_PLOT_OPTYPE_PATTERN : NFSB_PLOT_OPTYPE_SOLID;
	pen.stroke_pattern = s->stroke_type == PLOT_OP_TYPE_DOT ? 0xAAAAAAAA : 0xF0F0F0F0;
	pen.stroke_colour = s->stroke_colour;
	pen.stroke_width = plot_style_fixed_to_int(s->stroke_width);
	nsfb_plot_line(to, &r, &pen);
	return NSERROR_OK;
}

static nserror p_rectangle(const struct redraw_context *ctx, const plot_style_t *s, const struct rect *q)
{
	nsfb_bbox_t r = { q->x0, q->y0, q->x1, q->y1 };
	if (s->fill_type != PLOT_OP_TYPE_NONE) {
		const unsigned a = 255 - ((s->fill_colour >> 24) & 0xff);
		if (a == 255) {
			nsfb_plot_rectangle_fill(to, &r, s->fill_colour);
		} else if (a) {			// some of what is under it shows through
			struct plot_radii none;
			memset(&none, 0, sizeof(none));
			fbfx_rounded_fill(ctx, q, &none, NULL, NULL, s->fill_colour);
		}
	}
	if (s->stroke_type != PLOT_OP_TYPE_NONE)
		nsfb_plot_rectangle(to, &r, plot_style_fixed_to_int(s->stroke_width), s->stroke_colour, s->stroke_type == PLOT_OP_TYPE_DOT,
				    s->stroke_type == PLOT_OP_TYPE_DASH);
	return NSERROR_OK;
}

static nserror p_polygon(const struct redraw_context *ctx, const plot_style_t *s, const int *p, unsigned int n)
{
	(void)ctx;
	return nsfb_plot_polygon(to, p, n, s->fill_colour) ? NSERROR_OK : NSERROR_INVALID;
}

static nserror p_bitmap(const struct redraw_context *ctx, struct bitmap *bitmap, int x, int y, int width, int height, colour bg, bitmap_flags_t flags)
{
	(void)ctx;
	(void)bg;
	nsfb_t *bm = (nsfb_t *)bitmap;
	const bool rx = flags & BITMAPF_REPEAT_X, ry = flags & BITMAPF_REPEAT_Y;
	if (width <= 0 || height <= 0)
		return NSERROR_OK;
	if (fbfx_tint_bitmap(bm, x, y, width, height))
		return NSERROR_OK;
	nsfb_bbox_t at = { x, y, x + width, y + height }, clip;
	if (!rx && !ry)
		return nsfb_plot_copy(bm, NULL, to, &at) ? NSERROR_OK : NSERROR_INVALID;

	int bw, bh, stride;
	enum nsfb_format_e f;
	unsigned char *b;
	nsfb_plot_get_clip(to, &clip);
	nsfb_get_geometry(bm, &bw, &bh, &f);
	nsfb_get_buffer(bm, &b, &stride);
	if ((bw == 1 && bh == 1 && (*(nsfb_colour_t *)b & 0xff000000) != 0) || (width == 1 && height == 1 && framebuffer_bitmap_get_opaque(bm)))
		return nsfb_plot_rectangle_fill(to, &clip, *(nsfb_colour_t *)b) ? NSERROR_OK : NSERROR_INVALID;
	if (rx && x > clip.x0)
		x -= ((x - clip.x0 + width - 1) / width) * width;
	else if (rx)
		x += ((clip.x0 - x) / width) * width;
	if (ry && y > clip.y0)
		y -= ((y - clip.y0 + height - 1) / height) * height;
	else if (ry)
		y += ((clip.y0 - y) / height) * height;
	at = (nsfb_bbox_t){ x, y, x + width, y + height };
	nsfb_plot_bitmap_tiles(to, &at, rx ? (clip.x1 - x + width - 1) / width : 1, ry ? (clip.y1 - y + height - 1) / height : 1, (nsfb_colour_t *)b, bw, bh,
			       stride / 4, f == NSFB_FMT_ABGR8888);
	return NSERROR_OK;
}

const struct plotter_table fb_plotters = {
	.clip = p_clip,
	.arc = p_arc,
	.disc = p_disc,
	.line = p_line,
	.rectangle = p_rectangle,
	.polygon = p_polygon,
	.path = fbfx_path,
	.bitmap = p_bitmap,
	.text = text_plot,
	.rounded_fill = fbfx_rounded_fill,
	.gradient = fbfx_gradient,
	.shadow = fbfx_shadow,
	.layer_begin = fbfx_layer_begin,
	.layer_end = fbfx_layer_end,
	.tint = fbfx_tint,
	.option_knockout = false,	// (it would change the order of things that are laid over each other)
};
