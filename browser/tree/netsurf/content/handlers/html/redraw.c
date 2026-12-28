/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * Copyright 2004-2008 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2004-2007 John M Bell <jmb202@ecs.soton.ac.uk>
 * Copyright 2004-2007 Richard Wilson <info@tinct.net>
 * Copyright 2005-2006 Adrian Lees <adrianl@users.sourceforge.net>
 * Copyright 2006 Rob Kendrick <rjek@netsurf-browser.org>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
 * Copyright 2009 Paul Blokus <paul_pl@users.sourceforge.net>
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

/**
 * \file
 *
 * Redrawing CONTENT_HTML implementation.
 */

#include "utils/config.h"
#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <dom/dom.h>

#include "utils/log.h"
#include "utils/messages.h"
#include "utils/utils.h"
#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "netsurf/content.h"
#include "netsurf/browser.h"
#include "netsurf/browser_window.h"
#include "netsurf/plotters.h"
#include "netsurf/bitmap.h"
#include "netsurf/layout.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/textsearch.h"
#include "css/hints.h"
#include "css/utils.h"
#include "css/css_fx.h"
#include "html/media.h"
#include "html/canvas.h"
#include "desktop/selection.h"
#include "desktop/print.h"
#include "desktop/scrollbar.h"
#include "desktop/textarea.h"
#include "desktop/gui_internal.h"

#include "html/box.h"
#include "html/box_inspect.h"
#include "html/box_manipulate.h"
#include "html/font.h"
#include "framebuffer/fbfx.h"
#include "html/form_internal.h"
#include "html/private.h"
#include "html/layout.h"


bool html_redraw_debug = false;

/**
 * Are all four borders solid and the same colour?
 */
static bool html_redraw_borders_uniform(const struct box *box)
{
	int i;

	for (i = 0; i < 4; i++) {
		if (box->border[i].width == 0)
			continue;
		if (box->border[i].style != CSS_BORDER_STYLE_SOLID)
			return false;
		if (box->border[i].c != box->border[TOP].c)
			return false;
	}
	return box->border[TOP].width > 0;
}

/* (Added for Tropo) Whether what is behind a box is only to be seen through its letters */
static bool html_redraw_clips_to_text(const css_computed_style *style, const css_computed_style *above)
{
	lwc_string *how = style != NULL ? css_computed_own(style, above, "--t-clip", 8) : NULL;

	return how != NULL && lwc_string_length(how) >= 4 && strncasecmp(lwc_string_data(how), "text", 4) == 0;
}

/**
 * Determine if a box has a background that needs drawing
 *
 * \param box  Box to consider
 * \return True if box has a background, false otherwise.
 */
static const char *html_redraw_box_gradient(const css_computed_style *style)
{
	lwc_string *url = NULL;

	if (style != NULL &&
	    css_computed_background_image(style, &url) ==
			CSS_BACKGROUND_IMAGE_IMAGE && url != NULL &&
	    strncmp(lwc_string_data(url), "gradient:", 9) == 0)
		return lwc_string_data(url) + 9;
	return NULL;
}

static bool html_redraw_box_has_background(struct box *box)
{
	if (box->rare->background != NULL)
		return true;

	if (html_redraw_box_gradient(box->style) != NULL)
		return true;

	if (box->style != NULL) {
		css_color colour;

		css_computed_background_color(box->style, &colour);

		if (nscss_color_is_transparent(colour) == false)
			return true;
	}

	return false;
}

/**
 * Find the background box for a box
 *
 * \param box  Box to find background box for
 * \return Pointer to background box, or NULL if there is none
 */
static struct box *html_redraw_find_bg_box(struct box *box)
{
	/* Thanks to backwards compatibility, CSS defines the following:
	 *
	 * + If the box is for the root element and it has a background,
	 *   use that (and then process the body box with no special case)
	 * + If the box is for the root element and it has no background,
	 *   then use the background (if any) from the body element as if
	 *   it were specified on the root. Then, when the box for the body
	 *   element is processed, ignore the background.
	 * + For any other box, just use its own styling.
	 */
	if (box->parent == NULL) {
		/* Root box */
		if (html_redraw_box_has_background(box))
			return box;

		/* No background on root box: consider body box, if any */
		if (box->children != NULL) {
			if (html_redraw_box_has_background(box->children))
				return box->children;
		}
	} else if (box->parent != NULL && box->parent->parent == NULL) {
		/* Body box: only render background if root has its own */
		if (html_redraw_box_has_background(box) &&
				html_redraw_box_has_background(box->parent))
			return box;
	} else {
		/* Any other box */
		if (html_redraw_box_has_background(box))
			return box;
	}

	return NULL;
}

/**
 * Redraw a short text string, complete with highlighting
 * (for selection/search)
 *
 * \param utf8_text pointer to UTF-8 text string
 * \param utf8_len  length of string, in bytes
 * \param offset    byte offset within textual representation
 * \param space     width of space that follows string (0 = no space)
 * \param fstyle    text style to use (pass text size unscaled)
 * \param x         x ordinate at which to plot text
 * \param y         y ordinate at which to plot text
 * \param clip      pointer to current clip rectangle
 * \param height    height of text string
 * \param scale     current display scale (1.0 = 100%)
 * \param excluded  exclude this text string from the selection
 * \param c         Content being redrawn.
 * \param sel       Selection context
 * \param search    Search context
 * \param ctx	    current redraw context
 * \return true iff successful and redraw should proceed
 */

static bool
text_redraw(const char *utf8_text,
	    size_t utf8_len,
	    size_t offset,
	    int space,
	    const plot_font_style_t *fstyle,
	    int x,
	    int y,
	    const struct rect *clip,
	    int height,
	    int base,
	    float scale,
	    bool excluded,
	    struct content *c,
	    const struct selection *sel,
	    const struct redraw_context *ctx)
{
	bool highlighted = false;
	plot_font_style_t plot_fstyle = *fstyle;
	nserror res;

	/* Need scaled text size to pass to plotters */
	plot_fstyle.size *= scale;

	/* is this box part of a selection? */
	if (!excluded && ctx->interactive == true) {
		unsigned len = utf8_len + (space ? 1 : 0);
		unsigned start_idx;
		unsigned end_idx;

		/* first try the browser window's current selection */
		if (selection_highlighted(sel,
					  offset,
					  offset + len,
					  &start_idx,
					  &end_idx)) {
			highlighted = true;
		}

		/* \todo make search terms visible within selected text */
		if (highlighted) {
			struct rect r;
			unsigned endtxt_idx = end_idx;
			bool clip_changed = false;
			bool text_visible = true;
			int startx, endx;
			plot_style_t pstyle_fill_hback = *plot_style_fill_white;
			plot_font_style_t fstyle_hback = plot_fstyle;

			if (end_idx > utf8_len) {
				/* adjust for trailing space, not present in
				 * utf8_text */
				assert(end_idx == utf8_len + 1);
				endtxt_idx = utf8_len;
			}

			res = guit->layout->width(fstyle,
						  utf8_text, start_idx,
						  &startx);
			if (res != NSERROR_OK) {
				startx = 0;
			}

			res = guit->layout->width(fstyle,
						  utf8_text, endtxt_idx,
						  &endx);
			if (res != NSERROR_OK) {
				endx = 0;
			}

			/* is there a trailing space that should be highlighted
			 * as well? */
			if (end_idx > utf8_len) {
					endx += space;
			}

			if (scale != 1.0) {
				startx *= scale;
				endx *= scale;
			}

			/* draw any text preceding highlighted portion */
			if ((start_idx > 0) &&
			    (ctx->plot->text(ctx,
					     &plot_fstyle,
					     x,
					     y + (int)(base * scale),
					     utf8_text,
					     start_idx) != NSERROR_OK))
				return false;

			pstyle_fill_hback.fill_colour = fstyle->foreground;

			/* highlighted portion */
			r.x0 = x + startx;
			r.y0 = y;
			r.x1 = x + endx;
			r.y1 = y + height * scale;
			res = ctx->plot->rectangle(ctx, &pstyle_fill_hback, &r);
			if (res != NSERROR_OK) {
				return false;
			}

			if (start_idx > 0) {
				int px0 = max(x + startx, clip->x0);
				int px1 = min(x + endx, clip->x1);

				if (px0 < px1) {
					r.x0 = px0;
					r.y0 = clip->y0;
					r.x1 = px1;
					r.y1 = clip->y1;
					res = ctx->plot->clip(ctx, &r);
					if (res != NSERROR_OK) {
						return false;
					}

					clip_changed = true;
				} else {
					text_visible = false;
				}
			}

			fstyle_hback.background =
				pstyle_fill_hback.fill_colour;
			fstyle_hback.foreground = colour_to_bw_furthest(
				pstyle_fill_hback.fill_colour);

			if (text_visible &&
			    (ctx->plot->text(ctx,
					     &fstyle_hback,
					     x,
					     y + (int)(base * scale),
					     utf8_text,
					     endtxt_idx) != NSERROR_OK)) {
				return false;
			}

			/* draw any text succeeding highlighted portion */
			if (endtxt_idx < utf8_len) {
				int px0 = max(x + endx, clip->x0);
				if (px0 < clip->x1) {

					r.x0 = px0;
					r.y0 = clip->y0;
					r.x1 = clip->x1;
					r.y1 = clip->y1;
					res = ctx->plot->clip(ctx, &r);
					if (res != NSERROR_OK) {
						return false;
					}

					clip_changed = true;

					res = ctx->plot->text(ctx,
							      &plot_fstyle,
							      x,
							      y + (int)(base * scale),
							      utf8_text,
							      utf8_len);
					if (res != NSERROR_OK) {
						return false;
					}
				}
			}

			if (clip_changed &&
			    (ctx->plot->clip(ctx, clip) != NSERROR_OK)) {
				return false;
			}
		}
	}

	if (!highlighted) {
		res = ctx->plot->text(ctx,
				      &plot_fstyle,
				      x,
				      y + (int) (base * scale),
				      utf8_text,
				      utf8_len);
		if (res != NSERROR_OK) {
			return false;
		}
	}

	/* what of it was looked for */
	return excluded || content_textsearch_draw(c, ctx, fstyle, x, y, height, base, scale, utf8_text, utf8_len, offset, clip);
}


/**
 * Check boxes and radio buttons, as they are when the page doesn't say how. (Changed for Tropo: they had sunken edges)
 *
 * \param x, y           top left of it
 * \param width, height  how big it is
 * \param round          a radio button
 * \param selected       whether it is chosen
 * \param disabled       whether it can't be changed
 * \return true if successful, false otherwise
 */
static bool html_redraw_choice(int x, int y, int width, int height, bool round, bool selected, bool disabled,
		const struct redraw_context *ctx)
{
	const int line = width >= 16 ? 2 : 1, r = round ? (width < height ? width : height) / 2 : width / 6;
	const struct plot_radii outer = { .h = { r, r, r, r }, .v = { r, r, r, r } };
	const struct plot_radii inner = { .h = { r - line, r - line, r - line, r - line }, .v = { r - line, r - line, r - line, r - line } };
	const struct rect all = { x, y, x + width, y + height };
	const struct rect in = { x + line, y + line, x + width - line, y + height - line };
	const colour edge = disabled ? 0x00c0c0c0 : selected ? 0x00e07010 : 0x00767676;	/* (blue first) */

	if (ctx->plot->rounded_fill == NULL || width < 4 || height < 4)
		return true;
	if (ctx->plot->rounded_fill(ctx, &all, &outer, NULL, NULL, edge) != NSERROR_OK)
		return false;
	if (!selected || round) {
		if (ctx->plot->rounded_fill(ctx, &in, &inner, NULL, NULL, disabled ? 0x00f4f4f4 : 0x00ffffff) != NSERROR_OK)
			return false;
	}
	if (selected && round) {
		const int gap = width * 27 / 100, d = width / 2 - gap;
		const struct plot_radii dot = { .h = { d, d, d, d }, .v = { d, d, d, d } };
		const struct rect mid = { x + gap, y + gap, x + width - gap, y + height - gap };
		return ctx->plot->rounded_fill(ctx, &mid, &dot, NULL, NULL, edge) == NSERROR_OK;
	}
	if (selected) {
		/* the tick, in tenths of its size */
		static const float tick[] = {
			PLOTTER_PATH_MOVE, 1.6f, 5.3f, PLOTTER_PATH_LINE, 2.7f, 4.2f, PLOTTER_PATH_LINE, 4.2f, 5.7f, PLOTTER_PATH_LINE, 7.5f, 2.3f,
			PLOTTER_PATH_LINE, 8.6f, 3.4f, PLOTTER_PATH_LINE, 4.2f, 7.9f, PLOTTER_PATH_CLOSE
		};
		const float to[6] = { width / 10.f, 0, 0, height / 10.f, x, y };
		const plot_style_t white = { .stroke_type = PLOT_OP_TYPE_NONE, .fill_type = PLOT_OP_TYPE_SOLID, .fill_colour = 0x00ffffff };
		return ctx->plot->path(ctx, &white, tick, sizeof(tick) / sizeof(tick[0]), to) == NSERROR_OK;
	}
	return true;
}

/* What a field is for ("placeholder"), as long as nothing is in it */
static void html_redraw_hint(const html_content *html, struct box *box, int x, int y, int width, int height, colour background,
		const struct redraw_context *ctx)
{
	dom_string *name = NULL, *hint = NULL;
	plot_font_style_t style;
	size_t n;
	int line, wide;

	if (box->node == NULL || textarea_get_text(box->rare->gadget->data.text.ta, NULL, 0) > 1)
		return;
	if (dom_string_create((const uint8_t *)"placeholder", 11, &name) != DOM_NO_ERR)
		return;
	if (dom_element_get_attribute(box->node, name, &hint) != DOM_NO_ERR)
		hint = NULL;
	dom_string_unref(name);
	if (hint == NULL)
		return;
	font_plot_style_from_css(&html->unit_len_ctx, box->style, &style);
	style.background = background;
	/* halfway between its letters and what is behind them */
	style.foreground = ((style.foreground & 0xfefefe) >> 1) + ((background & 0xfefefe) >> 1);
	{
		static const char color[] = "var(--t-hint-color)", opacity[] = "var(--t-hint-opacity)";
		char *v = NULL;
		css_color c;
		if (css_select_ctx_fill_in(html->select_ctx, box->style, color, sizeof(color) - 1, &v) == CSS_OK && v != NULL) {
			if (strncasecmp(v, "transparent", 11) == 0) {
				free(v);
				dom_string_unref(hint);
				return;
			}
			if (nscss_parse_colour(v, &c))
				style.foreground = nscss_color_to_ns(c);
			free(v);
		}
		if (css_select_ctx_fill_in(html->select_ctx, box->style, opacity, sizeof(opacity) - 1, &v) == CSS_OK && v != NULL) {
			const bool none = strtof(v, NULL) < 0.1f;
			free(v);
			if (none) {
				dom_string_unref(hint);
				return;
			}
		}
	}
	n = dom_string_byte_length(hint);
	if (guit->layout->width(&style, dom_string_data(hint), n, &wide) == NSERROR_OK && wide > width)
		guit->layout->split(&style, dom_string_data(hint), n, width, &n, &wide);
	line = box->rare->gadget->type == GADGET_TEXTAREA ? (int)((int64_t)style.size * browser_get_dpi() * 4 / 3 / 72 / PLOT_STYLE_SCALE) : height;
	ctx->plot->text(ctx, &style, x, y + line / 2 + (int)((int64_t)style.size * browser_get_dpi() * 35 / 100 / 72 / PLOT_STYLE_SCALE),
			dom_string_data(hint), n);
	dom_string_unref(hint);
}

/* The mark on a field that opens a list */
static void html_redraw_list_mark(int x, int y, int height, colour c, const struct redraw_context *ctx)
{
	const float w = browser_get_dpi() / 96.f * 8;
	const float mark[] = { PLOTTER_PATH_MOVE, 0, 0, PLOTTER_PATH_LINE, 1, 0, PLOTTER_PATH_LINE, 0.5f, 0.6f, PLOTTER_PATH_CLOSE };
	const float to[6] = { w, 0, 0, w, x, y + height / 2 - w * 0.3f };
	const plot_style_t style = { .stroke_type = PLOT_OP_TYPE_NONE, .fill_type = PLOT_OP_TYPE_SOLID, .fill_colour = c };

	ctx->plot->path(ctx, &style, mark, sizeof(mark) / sizeof(mark[0]), to);
}

/* Exported function documented in html/private.h */
bool html_own_look(const html_content *html, const struct box *box)
{
	static const char ask[] = "var(--t-appearance)";
	char *v = NULL;
	bool own;

	if (box->style == NULL || css_select_ctx_fill_in(html->select_ctx, box->style, ask, sizeof(ask) - 1, &v) != CSS_OK || v == NULL)
		return false;
	own = strncasecmp(v, "none", 4) == 0;
	free(v);
	return own;
}



/**
 * Plot a file upload input.
 *
 * \param  x	     left coordinate
 * \param  y	     top coordinate
 * \param  width     dimensions of input
 * \param  height    dimensions of input
 * \param  box	     box of input
 * \param  scale     scale for redraw
 * \param  background_colour  current background colour
 * \param  unit_len_ctx   Length conversion context
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_file(int x, int y, int width, int height,
		struct box *box, float scale, colour background_colour,
		const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	int text_width;
	const char *text;
	size_t length;
	plot_font_style_t fstyle;
	nserror res;

	font_plot_style_from_css(unit_len_ctx, box->style, &fstyle);
	fstyle.background = background_colour;

	if (box->rare->gadget->value) {
		text = box->rare->gadget->value;
	} else {
		text = messages_get("Form_Drop");
	}
	length = strlen(text);

	res = guit->layout->width(&fstyle, text, length, &text_width);
	if (res != NSERROR_OK) {
		return false;
	}
	text_width *= scale;
	if (width < text_width + 8) {
		x = x + width - text_width - 4;
	} else {
		x = x + 4;
	}

	res = ctx->plot->text(ctx, &fstyle, x, y + height * 0.75, text, length);
	if (res != NSERROR_OK) {
		return false;
	}
	return true;
}


/**
 * Plot background images.
 *
 * The reason for the presence of \a background is the backwards compatibility
 * mess that is backgrounds on &lt;body&gt;. The background will be drawn relative
 * to \a box, using the background information contained within \a background.
 *
 * \param  x	  coordinate of box
 * \param  y	  coordinate of box
 * \param  box	  box to draw background image of
 * \param  scale  scale for redraw
 * \param  clip   current clip rectangle
 * \param  background_colour  current background colour
 * \param  background  box containing background details (usually \a box)
 * \param  unit_len_ctx  Length conversion context
 * \param  ctx      current redraw context
 * \return true if successful, false otherwise
 */

/**
 * Apply background-size to an image's intrinsic dimensions.
 *
 * \param style   style with the background-size
 * \param width   background positioning area width
 * \param height  background positioning area height
 * \param img_w   updated with the image width to use
 * \param img_h   updated with the image height to use
 */
static void html_redraw_background_size(const css_computed_style *style,
		const css_unit_ctx *unit_len_ctx, int width, int height,
		int *img_w, int *img_h)
{
	const char *t = cssfx_raw(style, CSS_PROP_BACKGROUND_SIZE);
	float iw = *img_w, ih = *img_h;
	float w = -1, h = -1;

	if (t == NULL || iw <= 0 || ih <= 0)
		return;

	while (*t == ' ')
		t++;
	if (strncasecmp(t, "cover", 5) == 0 ||
			strncasecmp(t, "contain", 7) == 0) {
		float sx = width / iw, sy = height / ih;
		float sc = (t[1] == 'o' && t[2] == 'v') ?
				(sx > sy ? sx : sy) : (sx < sy ? sx : sy);
		*img_w = iw * sc + 0.5f;
		*img_h = ih * sc + 0.5f;
		return;
	}
	if (strncasecmp(t, "auto", 4) != 0) {
		float v;
		if (cssfx_length(&t, style, unit_len_ctx, width, &v))
			w = v;
	} else {
		t += 4;
	}
	while (*t == ' ')
		t++;
	if (*t != '\0' && strncasecmp(t, "auto", 4) != 0) {
		float v;
		if (cssfx_length(&t, style, unit_len_ctx, height, &v))
			h = v;
	}
	if (w >= 0 && h >= 0) {
		*img_w = w;
		*img_h = h;
	} else if (w >= 0) {
		*img_w = w;
		*img_h = ih * w / iw;
	} else if (h >= 0) {
		*img_h = h;
		*img_w = iw * h / ih;
	}
	if (*img_w < 1)
		*img_w = 1;
	if (*img_h < 1)
		*img_h = 1;
}

static bool html_redraw_background(int x, int y, struct box *box, float scale,
		const struct rect *clip, colour *background_colour,
		struct box *background,
		const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	bool repeat_x = false;
	bool repeat_y = false;
	bool plot_colour = true;
	bool plot_content;
	bool clip_to_children = false;
	struct box *clip_box = box;
	struct rect gradient_box = { 0, 0, 0, 0 };
	int ox = x, oy = y;
	int width, height;
	css_fixed hpos = 0, vpos = 0;
	css_unit hunit = CSS_UNIT_PX, vunit = CSS_UNIT_PX;
	struct box *parent;
	struct rect r = *clip;
	css_color bgcol;
	const char *gradient_text;
	int img_w = 0, img_h = 0;
	plot_style_t pstyle_fill_bg = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = *background_colour,
	};
	nserror res;

	if (ctx->background_images == false)
		return true;
	if (html_redraw_clips_to_text(background->style, background->parent != NULL ? background->parent->style : NULL))
		return true;

	plot_content = (background->rare->background != NULL);
	gradient_text = html_redraw_box_gradient(background->style);

	if (plot_content || gradient_text != NULL) {
		if (!box->parent) {
			/* Root element, special case:
			 * background origin calc. is based on margin box */
			x -= box->margin[LEFT] * scale;
			y -= box->margin[TOP] * scale;
			width = box->margin[LEFT] + box->padding[LEFT] +
					box->width + box->padding[RIGHT] +
					box->margin[RIGHT];
			height = box->margin[TOP] + box->padding[TOP] +
					box->height + box->padding[BOTTOM] +
					box->margin[BOTTOM];
		} else {
			width = box->padding[LEFT] + box->width +
					box->padding[RIGHT];
			height = box->padding[TOP] + box->height +
					box->padding[BOTTOM];
		}
		if (!plot_content) {
			/* gradient: only its geometry is needed */
			gradient_box.x0 = x;
			gradient_box.y0 = y;
			gradient_box.x1 = x + width * scale;
			gradient_box.y1 = y + height * scale;
			goto positioned;
		}

		/* handle background-size */
		img_w = content_get_width(background->rare->background);
		img_h = content_get_height(background->rare->background);
		html_redraw_background_size(background->style, unit_len_ctx,
				width, height, &img_w, &img_h);

		/* handle background-repeat */
		switch (css_computed_background_repeat(background->style)) {
		case CSS_BACKGROUND_REPEAT_REPEAT:
			repeat_x = repeat_y = true;
			/* optimisation: only plot the colour if
			 * bitmap is not opaque */
			plot_colour = !content_get_opaque(background->rare->background);
			break;

		case CSS_BACKGROUND_REPEAT_REPEAT_X:
			repeat_x = true;
			break;

		case CSS_BACKGROUND_REPEAT_REPEAT_Y:
			repeat_y = true;
			break;

		case CSS_BACKGROUND_REPEAT_NO_REPEAT:
			break;

		default:
			break;
		}

		/* handle background-position */
		css_computed_background_position(background->style,
				&hpos, &hunit, &vpos, &vunit);
		if (css_unit_is_part(hunit)) {
			x += css_unit_part2device_px(hpos, hunit, width - img_w, unit_len_ctx) * scale;
		} else {
			x += (int) (FIXTOFLT(css_unit_len2device_px(
					background->style, unit_len_ctx,
					hpos, hunit)) * scale);
		}

		if (css_unit_is_part(vunit)) {
			y += css_unit_part2device_px(vpos, vunit, height - img_h, unit_len_ctx) * scale;
		} else {
			y += (int) (FIXTOFLT(css_unit_len2device_px(
					background->style, unit_len_ctx,
					vpos, vunit)) * scale);
		}

		/* (For Tropo) and so far from there: "right .75rem center" */
		{
			const struct box *in = background->parent;
			lwc_string *off;
			const char *t;
			float d;
			while (in != NULL && in->node == NULL && in->parent != NULL)
				in = in->parent;
			off = css_computed_own(background->style, in != NULL ? in->style : NULL, "--t-dx", 6);
			t = off != NULL ? lwc_string_data(off) : NULL;
			if (t != NULL && cssfx_length(&t, background->style, unit_len_ctx, width - img_w, &d))
				x += d;
			off = css_computed_own(background->style, in != NULL ? in->style : NULL, "--t-dy", 6);
			t = off != NULL ? lwc_string_data(off) : NULL;
			if (t != NULL && cssfx_length(&t, background->style, unit_len_ctx, height - img_h, &d))
				y += d;
		}
	}
positioned:

	/* special case for table rows as their background needs
	 * to be clipped to all the cells */
	if (box->type == BOX_TABLE_ROW) {
		css_fixed h = 0, v = 0;
		css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;

		for (parent = box->parent;
			((parent) && (parent->type != BOX_TABLE));
				parent = parent->parent);
		assert(parent && (parent->style));

		css_computed_border_spacing(parent->style, &h, &hu, &v, &vu);

		clip_to_children = (h > 0) || (v > 0);

		if (clip_to_children)
			clip_box = box->children;
	}

	for (; clip_box; clip_box = clip_box->next) {
		/* clip to child boxes if needed */
		if (clip_to_children) {
			assert(clip_box->type == BOX_TABLE_CELL);

			/* update clip.* to the child cell */
			r.x0 = ox + (clip_box->x * scale);
			r.y0 = oy + (clip_box->y * scale);
			r.x1 = r.x0 + (clip_box->padding[LEFT] +
					clip_box->width +
					clip_box->padding[RIGHT]) * scale;
			r.y1 = r.y0 + (clip_box->padding[TOP] +
					clip_box->height +
					clip_box->padding[BOTTOM]) * scale;

			if (r.x0 < clip->x0) r.x0 = clip->x0;
			if (r.y0 < clip->y0) r.y0 = clip->y0;
			if (r.x1 > clip->x1) r.x1 = clip->x1;
			if (r.y1 > clip->y1) r.y1 = clip->y1;

			css_computed_background_color(clip_box->style, &bgcol);

			/* <td> attributes override <tr> */
			/* if the background content is opaque there
			 * is no need to plot underneath it.
			 */
			if ((r.x0 >= r.x1) ||
			    (r.y0 >= r.y1) ||
			    (nscss_color_is_transparent(bgcol) == false) ||
			    ((clip_box->rare->background != NULL) &&
			     content_get_opaque(clip_box->rare->background)))
				continue;
		}

		/* plot the background colour */
		css_computed_background_color(background->style, &bgcol);

		if (nscss_color_is_transparent(bgcol) == false) {
			colour fill = nscss_color_to_ns(bgcol);
			unsigned int a = (bgcol >> 24) & 0xff;
			pstyle_fill_bg.fill_colour = fill;
			if (a == 0xff) {
				*background_colour = fill;
			} else {
				/* text is anti-aliased against the blend */
				colour prev = *background_colour;
				unsigned int k;
				colour mixed = 0;
				for (k = 0; k < 24; k += 8) {
					unsigned int pc = (prev >> k) & 0xff;
					unsigned int fc = (fill >> k) & 0xff;
					mixed |= ((pc * (255 - a) + fc * a) /
							255) << k;
				}
				*background_colour = mixed;
			}
			if (plot_colour) {
				res = ctx->plot->rectangle(ctx, &pstyle_fill_bg, &r);
				if (res != NSERROR_OK) {
					return false;
				}
			}
		}
		/* plot a gradient background image */
		if (gradient_text != NULL && ctx->plot->gradient != NULL) {
			struct plot_gradient g;
			if (cssfx_gradient(gradient_text, background->style,
					unit_len_ctx, &gradient_box, &g)) {
				res = ctx->plot->clip(ctx, &r);
				if (res != NSERROR_OK)
					return false;
				ctx->plot->gradient(ctx, &r, &g);
				/* text anti-aliasing background */
				if (g.nstops > 0 &&
				    ((g.stop_colour[g.nstops / 2] >> 24) & 0xff) < 0x80)
					*background_colour = g.stop_colour[
						g.nstops / 2] & 0xffffff;
			}
		}

		/* and plot the image */
		if (plot_content) {
			width = img_w;
			height = img_h;

			/* ensure clip area only as large as required */
			if (!repeat_x) {
				if (r.x0 < x)
					r.x0 = x;
				if (r.x1 > x + width * scale)
					r.x1 = x + width * scale;
			}
			if (!repeat_y) {
				if (r.y0 < y)
					r.y0 = y;
				if (r.y1 > y + height * scale)
					r.y1 = y + height * scale;
			}
			/* valid clipping rectangles only */
			if ((r.x0 < r.x1) && (r.y0 < r.y1)) {
				struct content_redraw_data bg_data;

				res = ctx->plot->clip(ctx, &r);
				if (res != NSERROR_OK) {
					return false;
				}

				bg_data.x = x;
				bg_data.y = y;
				bg_data.width = ceilf(width * scale);
				bg_data.height = ceilf(height * scale);
				bg_data.background_colour = *background_colour;
				bg_data.scale = scale;
				bg_data.repeat_x = repeat_x;
				bg_data.repeat_y = repeat_y;

				/* We just continue if redraw fails */
				content_redraw(background->rare->background,
						&bg_data, &r, ctx);
			}
		}

		/* only <tr> rows being clipped to child boxes loop */
		if (!clip_to_children)
			return true;
	}
	return true;
}


/**
 * (Added for Tropo) What is behind a piece of an inline box, and its border, with round corners. A piece that goes on in another line is
 * square at that end.
 *
 * \param b            the piece, its border and all
 * \param clip         what may be drawn on
 * \param first, last  whether it is the box's first piece, and its last
 * \return true if that has been drawn: it is only for one color and a border that is the same all round
 */
static bool html_redraw_inline_round(const html_content *html, const struct box *box, const struct rect *b, const struct rect *clip,
		bool first, bool last, float scale, colour *background_colour, const struct redraw_context *ctx)
{
	const bool line = box->border[TOP].width || box->border[RIGHT].width || box->border[BOTTOM].width || box->border[LEFT].width;
	struct plot_radii radii, in;
	struct rect inner = *b;
	css_color c;

	if (ctx->plot->rounded_fill == NULL || box->rare->background != NULL || html_redraw_box_gradient(box->style) != NULL ||
			(line && !html_redraw_borders_uniform(box)) ||
			(box->parent != NULL && box->parent->parent != NULL && html_redraw_clips_to_text(box->style, box->parent->parent->style)) ||
			!cssfx_radii(box->style, &html->unit_len_ctx, b->x1 - b->x0, b->y1 - b->y0, scale, &radii))
		return false;
	if (!first)
		radii.h[0] = radii.v[0] = radii.h[3] = radii.v[3] = 0;
	if (!last)
		radii.h[1] = radii.v[1] = radii.h[2] = radii.v[2] = 0;
	if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
		return false;
	css_computed_background_color(box->style, &c);
	if (!nscss_color_is_transparent(c)) {
		if ((c >> 24) == 255)
			*background_colour = nscss_color_to_ns(c);
		(void)ctx->plot->rounded_fill(ctx, b, &radii, NULL, NULL, nscss_color_to_ns(c));
	}
	if (line) {
		const int side[4] = { box->border[TOP].width * scale, last ? box->border[RIGHT].width * scale : 0, box->border[BOTTOM].width * scale,
				first ? box->border[LEFT].width * scale : 0 };

		inner.y0 += side[0];
		inner.x1 -= side[1];
		inner.y1 -= side[2];
		inner.x0 += side[3];
		for (int i = 0; i < 4; i++) {
			in.h[i] = max(radii.h[i] - (i == 0 || i == 3 ? side[3] : side[1]), 0);
			in.v[i] = max(radii.v[i] - (i == 0 || i == 1 ? side[0] : side[2]), 0);
		}
		(void)ctx->plot->rounded_fill(ctx, b, &radii, &inner, &in, nscss_color_to_ns(box->border[TOP].c));
	}
	return true;
}

/**
 * Plot an inline's background and/or background image.
 *
 * \param  x	  coordinate of box
 * \param  y	  coordinate of box
 * \param  box	  BOX_INLINE which created the background
 * \param  scale  scale for redraw
 * \param  clip	  coordinates of clip rectangle
 * \param  b	  coordinates of border edge rectangle
 * \param  first  true if this is the first rectangle associated with the inline
 * \param  last   true if this is the last rectangle associated with the inline
 * \param  background_colour  updated to current background colour if plotted
 * \param  unit_len_ctx  Length conversion context
 * \param  ctx      current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_inline_background(int x, int y, struct box *box,
		float scale, const struct rect *clip, struct rect b,
		bool first, bool last, colour *background_colour,
		const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	struct rect r = *clip;
	bool repeat_x = false;
	bool repeat_y = false;
	bool plot_colour = true;
	bool plot_content;
	css_fixed hpos = 0, vpos = 0;
	css_unit hunit = CSS_UNIT_PX, vunit = CSS_UNIT_PX;
	css_color bgcol;
	plot_style_t pstyle_fill_bg = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = *background_colour,
	};
	nserror res;

	plot_content = (box->rare->background != NULL);

	if (html_redraw_printing && nsoption_bool(remove_backgrounds))
		return true;
	if (box->parent != NULL && box->parent->parent != NULL && html_redraw_clips_to_text(box->style, box->parent->parent->style))
		return true;

	if (plot_content) {
		/* handle background-repeat */
		switch (css_computed_background_repeat(box->style)) {
		case CSS_BACKGROUND_REPEAT_REPEAT:
			repeat_x = repeat_y = true;
			/* optimisation: only plot the colour if
			 * bitmap is not opaque
			 */
			plot_colour = !content_get_opaque(box->rare->background);
			break;

		case CSS_BACKGROUND_REPEAT_REPEAT_X:
			repeat_x = true;
			break;

		case CSS_BACKGROUND_REPEAT_REPEAT_Y:
			repeat_y = true;
			break;

		case CSS_BACKGROUND_REPEAT_NO_REPEAT:
			break;

		default:
			break;
		}

		/* handle background-position */
		css_computed_background_position(box->style,
				&hpos, &hunit, &vpos, &vunit);
		if (css_unit_is_part(hunit)) {
			x += css_unit_part2device_px(hpos, hunit, b.x1 - b.x0 - (int) (content_get_width(box->rare->background) * scale), unit_len_ctx);

			if (!repeat_x && ((hpos < 2 && !first) ||
					(hpos > 98 && !last))){
				plot_content = false;
			}
		} else {
			x += (int) (FIXTOFLT(css_unit_len2device_px(
					box->style, unit_len_ctx,
					hpos, hunit)) * scale);
		}

		if (css_unit_is_part(vunit)) {
			y += css_unit_part2device_px(vpos, vunit, b.y1 - b.y0 - (int) (content_get_height(box->rare->background) * scale), unit_len_ctx);
		} else {
			y += (int) (FIXTOFLT(css_unit_len2device_px(
					box->style, unit_len_ctx,
					vpos, vunit)) * scale);
		}
	}

	/* plot the background colour */
	css_computed_background_color(box->style, &bgcol);

	if (nscss_color_is_transparent(bgcol) == false) {
		*background_colour = nscss_color_to_ns(bgcol);
		pstyle_fill_bg.fill_colour = *background_colour;

		if (plot_colour) {
			res = ctx->plot->rectangle(ctx, &pstyle_fill_bg, &r);
			if (res != NSERROR_OK) {
				return false;
			}
		}
	}
	/* and plot the image */
	if (plot_content) {
		int width = content_get_width(box->rare->background);
		int height = content_get_height(box->rare->background);

		if (!repeat_x) {
			if (r.x0 < x)
				r.x0 = x;
			if (r.x1 > x + width * scale)
				r.x1 = x + width * scale;
		}
		if (!repeat_y) {
			if (r.y0 < y)
				r.y0 = y;
			if (r.y1 > y + height * scale)
				r.y1 = y + height * scale;
		}
		/* valid clipping rectangles only */
		if ((r.x0 < r.x1) && (r.y0 < r.y1)) {
			struct content_redraw_data bg_data;

			res = ctx->plot->clip(ctx, &r);
			if (res != NSERROR_OK) {
				return false;
			}

			bg_data.x = x;
			bg_data.y = y;
			bg_data.width = ceilf(width * scale);
			bg_data.height = ceilf(height * scale);
			bg_data.background_colour = *background_colour;
			bg_data.scale = scale;
			bg_data.repeat_x = repeat_x;
			bg_data.repeat_y = repeat_y;

			/* We just continue if redraw fails */
			content_redraw(box->rare->background, &bg_data, &r, ctx);
		}
	}

	return true;
}


/* How far down in a box of text a line goes that is drawn under its letters, over them or through them: by where those are, not by how
 * high the line of text is */
static int html_decoration_at(const struct box *c, int how, const css_unit_ctx *units)
{
	int em, base = font_line_base(units, c->style, c->height, &em);

	return base + (how == 0 ? (em * 13 + 50) / 100 : how == 1 ? -(em * 90 + 50) / 100 : -(em * 28 + 50) / 100);
}


/**
 * Plot text decoration for an inline box.
 *
 * \param  box     box to plot decorations for, of type BOX_INLINE
 * \param  x       x coordinate of parent of box
 * \param  y       y coordinate of parent of box
 * \param  scale   scale for redraw
 * \param  colour  colour for decorations
 * \param  how     which of them: 0 under the text, 1 over it, 2 through it
 * \param  units   Length conversion context
 * \param  ctx	   current redraw context
 * \return true if successful, false otherwise
 */

static bool
html_redraw_text_decoration_inline(struct box *box,
				   int x, int y,
				   float scale,
				   colour colour,
				   int how, const css_unit_ctx *units,
				   const struct redraw_context *ctx)
{
	struct box *c;
	plot_style_t plot_style_box = {
		.stroke_type = PLOT_OP_TYPE_SOLID,
		.stroke_colour = colour,
	};
	nserror res;
	struct rect rect;

	for (c = box->next;
	     c && c != box->inline_end;
	     c = c->next) {
		if (c->type != BOX_TEXT) {
			continue;
		}
		rect.x0 = (x + c->x) * scale;
		rect.y0 = (y + c->y + html_decoration_at(c, how, units)) * scale;
		rect.x1 = (x + c->x + c->width) * scale;
		rect.y1 = rect.y0;
		res = ctx->plot->line(ctx, &plot_style_box, &rect);
		if (res != NSERROR_OK) {
			return false;
		}
	}
	return true;
}


/**
 * Plot text decoration for an non-inline box.
 *
 * \param  box     box to plot decorations for, of type other than BOX_INLINE
 * \param  x       x coordinate of box
 * \param  y       y coordinate of box
 * \param  scale   scale for redraw
 * \param  colour  colour for decorations
 * \param  how     which of them: 0 under the text, 1 over it, 2 through it
 * \param  units   Length conversion context
 * \param  ctx	   current redraw context
 * \return true if successful, false otherwise
 */

static bool
html_redraw_text_decoration_block(struct box *box,
				  int x, int y,
				  float scale,
				  colour colour,
				  int how, const css_unit_ctx *units,
				  const struct redraw_context *ctx)
{
	struct box *c;
	plot_style_t plot_style_box = {
		.stroke_type = PLOT_OP_TYPE_SOLID,
		.stroke_colour = colour,
	};
	nserror res;
	struct rect rect;

	/* draw through text descendants */
	for (c = box->children; c; c = c->next) {
		if (c->type == BOX_TEXT) {
			rect.x0 = (x + c->x) * scale;
			rect.y0 = (y + c->y + html_decoration_at(c, how, units)) * scale;
			rect.x1 = (x + c->x + c->width) * scale;
			rect.y1 = rect.y0;
			res = ctx->plot->line(ctx, &plot_style_box, &rect);
			if (res != NSERROR_OK) {
				return false;
			}
		} else if ((c->type == BOX_INLINE_CONTAINER) || (c->type == BOX_BLOCK)) {
			if (!html_redraw_text_decoration_block(c,
					x + c->x, y + c->y,
					scale, colour, how, units, ctx))
				return false;
		}
	}
	return true;
}


/**
 * Plot text decoration for a box.
 *
 * \param  box       box to plot decorations for
 * \param  x_parent  x coordinate of parent of box
 * \param  y_parent  y coordinate of parent of box
 * \param  scale     scale for redraw
 * \param  background_colour  current background colour
 * \param  units     Length conversion context
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_text_decoration(struct box *box,
		int x_parent, int y_parent, float scale,
		colour background_colour, const css_unit_ctx *units, const struct redraw_context *ctx)
{
	static const enum css_text_decoration_e decoration[] = {
		CSS_TEXT_DECORATION_UNDERLINE, CSS_TEXT_DECORATION_OVERLINE,
		CSS_TEXT_DECORATION_LINE_THROUGH };
	colour fgcol;
	unsigned int i;
	css_color col;

	css_computed_color(box->style, &col);
	fgcol = nscss_color_to_ns(col);
	if (fgcol >> 24 == 255)
		return true;		/* (its letters aren't to be seen) */

	/* antialias colour for under/overline */
	if (html_redraw_printing == false)
		fgcol = blend_colour(background_colour, fgcol);

	if (box->type == BOX_INLINE) {
		if (!box->inline_end)
			return true;
		for (i = 0; i != NOF_ELEMENTS(decoration); i++)
			if (css_computed_text_decoration(box->style) &
					decoration[i])
				if (!html_redraw_text_decoration_inline(box,
						x_parent, y_parent, scale,
						fgcol, (int) i, units, ctx))
					return false;
	} else {
		for (i = 0; i != NOF_ELEMENTS(decoration); i++)
			if (css_computed_text_decoration(box->style) &
					decoration[i])
				if (!html_redraw_text_decoration_block(box,
						x_parent + box->x,
						y_parent + box->y,
						scale,
						fgcol, (int) i, units, ctx))
					return false;
	}

	return true;
}


/**
 * (Added for Tropo) Letters that aren't to be seen themselves, but what is behind the box they are in shows through them
 * (background-clip: text): they are drawn a strip at a time, each in the color that has there.
 *
 * \param box     the text
 * \param fstyle  how it is drawn. Its color is set to one it can be seen in when there is no more to it than that
 * \param x, y    top left of it on the screen
 * \return true if they have been drawn
 */
static bool html_redraw_letters(const html_content *html, struct box *box, plot_font_style_t *fstyle, int x, int y,
		const struct rect *clip, float scale, colour behind, const char *text, size_t length, const struct redraw_context *ctx)
{
	const int base = font_line_base(&html->unit_len_ctx, box->style, box->height, NULL), strip = 6;
	struct box *b = box->parent != NULL ? box->parent->parent : NULL, *in = NULL;
	const css_computed_style *of = NULL;
	struct plot_gradient g;
	struct rect r = { x, y, x + (int) (box->width * scale), y + (int) (box->height * scale) };
	const char *grad;
	css_color c;

	if (b != NULL && b->style != box->style && html_redraw_clips_to_text(box->style, b->style)) {
		of = box->style;		/* (an inline element's own) */
	} else {
		for (int up = 0; b != NULL && up < 8 && of == NULL; up++, b = b->parent)
			if (html_redraw_clips_to_text(b->style, b->parent != NULL ? b->parent->style : NULL)) {
				of = b->style;
				in = b;
			}
	}
	if (of == NULL)
		return false;
	if (in != NULL) {
		int bx, by, tx, ty;

		box_coords(in, &bx, &by);
		box_coords(box, &tx, &ty);
		r.x0 = x + (int) ((bx - tx) * scale);
		r.y0 = y + (int) ((by - ty) * scale);
		r.x1 = r.x0 + (int) ((in->padding[LEFT] + in->width + in->padding[RIGHT]) * scale);
		r.y1 = r.y0 + (int) ((in->padding[TOP] + in->height + in->padding[BOTTOM]) * scale);
	}
	grad = html_redraw_box_gradient(of);
	if (grad == NULL || !cssfx_gradient(grad, of, &html->unit_len_ctx, &r, &g)) {
		css_computed_background_color(of, &c);
		fstyle->foreground = nscss_color_is_transparent(c) ? colour_to_bw_furthest(behind) : nscss_color_to_ns(c);
		return false;
	}
	for (int from = x; from < x + (int) (box->width * scale) + strip; from += strip) {
		struct rect part = { max(from, clip->x0), clip->y0, min(from + strip, clip->x1), clip->y1 };

		if (part.x0 >= part.x1)
			continue;
		fstyle->foreground = fbfx_gradient_at(&g, from + strip / 2.0f, y + box->height * scale / 2);
		if (ctx->plot->clip(ctx, &part) != NSERROR_OK ||
		    ctx->plot->text(ctx, fstyle, x, y + (int) (base * scale), text, length) != NSERROR_OK)
			break;
	}
	(void)ctx->plot->clip(ctx, clip);
	return true;
}

/**
 * Redraw the text content of a box, possibly partially highlighted
 * because the text has been selected, or matches a search operation.
 *
 * \param html The html content to redraw text within.
 * \param  box      box with text content
 * \param  x        x co-ord of box
 * \param  y        y co-ord of box
 * \param  clip     current clip rectangle
 * \param  scale    current scale setting (1.0 = 100%)
 * \param  current_background_color
 * \param  ctx	    current redraw context
 * \return true iff successful and redraw should proceed
 */

static bool html_redraw_text_box(const html_content *html, struct box *box,
		int x, int y, const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	bool excluded = (box->rare->object != NULL);
	plot_font_style_t fstyle;
	struct box *blk = (box->parent != NULL) ? box->parent->parent : NULL;
	const char *text = box->text;
	size_t length = box->length;
	char *elided = NULL;

	font_plot_style_from_css(&html->unit_len_ctx, box->style, &fstyle);
	fstyle.background = current_background_color;

	/* text-overflow: ellipsis on the clipping block */
	if (blk != NULL && blk->style != NULL && box->width > 0 &&
	    css_computed_overflow_x(blk->style) != CSS_OVERFLOW_VISIBLE) {
		const char *to = cssfx_raw(blk->style, CSS_PROP_TEXT_OVERFLOW);
		if (to != NULL && strstr(to, "ellipsis") != NULL) {
			int bx, by, tx, ty, limit, ew = 0;
			box_coords(blk, &bx, &by);
			box_coords(box, &tx, &ty);
			limit = bx + blk->padding[LEFT] + blk->width - tx;
			if (limit < box->width) {
				size_t offset = 0;
				int actual = 0;
				guit->layout->width(&fstyle, "\xe2\x80\xa6", 3, &ew);
				if (limit - ew > 0)
					guit->layout->position(&fstyle, box->text,
						box->length, limit - ew,
						&offset, &actual);
				elided = malloc(offset + 4);
				if (elided != NULL) {
					memcpy(elided, box->text, offset);
					memcpy(elided + offset, "\xe2\x80\xa6", 3);
					elided[offset + 3] = '\0';
					text = elided;
					length = offset + 3;
				}
			}
		}
	}

	if (fstyle.foreground >> 24 == 255 && html_redraw_letters(html, box, &fstyle, x, y, clip, scale, current_background_color,
			text, length, ctx)) {
		free(elided);
		return true;
	}

	if (!text_redraw(text,
			 length,
			 box->byte_offset,
			 box->space,
			 &fstyle,
			 x, y,
			 clip,
			 box->height,
			 font_line_base(&html->unit_len_ctx, box->style, box->height, NULL),
			 scale,
			 excluded,
			 (struct content *)html,
			 html->sel,
			 ctx)) {
		free(elided);
		return false;
	}

	free(elided);
	return true;
}

bool html_redraw_box(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx);

/* What is painted over what (CSS 2.1, appendix E, in short). A positioned box isn't painted where it stands among the others but after
 * all that is in the flow of the stacking context it is in: those with a z-index of 0, or none, as they come in the document, then
 * those with one above that, the lowest first; and those with one below 0 before all of it, over the context's own background.
 * A place on the page is in whatever was painted there last (html_layer_at)
 */
#define LATER_MAX 160
typedef struct later {
	struct later *next;
	struct box *box;
	int x, y;		/* of its parent, as html_redraw_box has them */
	struct rect clip;
	float scale;
	colour bg;
	int z;
	bool own;		/* it makes a stacking context of its own */
} later_t;
typedef struct stacking {
	later_t *flat, **flat_end;	/* those with 0, or none */
	later_t *over;			/* those above it */
	struct stacking *context;	/* the stacking context this is in: its own, or one round it */
	const struct box *root;		/* whose it is, when it is one */
} stacking_t;
static later_t later_pool[LATER_MAX];
static later_t *later_free;
static int later_used;
static stacking_t *stacking;	/* what is being painted goes in here; NULL: everything is painted as it comes */
static struct {
	bool on;
	int x, y;
	struct box *layer;	/* the positioned box that is being painted now */
	struct box *top;	/* ... and that the last thing seen at x, y was in */
} probe;

static bool html_redraw_box_now(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx);

/* The part of the page a box and all in it can be seen in, against what is being painted */
static bool html_redraw_reaches(const struct box *box, int x_parent, int y_parent, const struct rect *clip, float scale)
{
	const float x = x_parent + box->x, y = y_parent + box->y;
	const float x0 = box->descendant_x0 < -box->border[LEFT].width ? box->descendant_x0 : -box->border[LEFT].width;
	const float y0 = box->descendant_y0 < -box->border[TOP].width ? box->descendant_y0 : -box->border[TOP].width;

	/* (some dots more all round, for shadows and outlines) */
	return !(clip->y1 < (y + y0) * scale - 60 || (y + box->descendant_y1) * scale + 61 < clip->y0 ||
			clip->x1 < (x + x0) * scale - 60 || (x + box->descendant_x1) * scale + 61 < clip->x0);
}

/* A box that stands out of the flow, for the order of painting: its z-index, 0 when it has none. set: it has one */
static bool html_box_stacks(const struct box *box, int *z, bool *set)
{
	enum css_position_e pos;
	int32_t v = 0;

	if (box->style == NULL)
		return false;
	switch (box->type) {
	case BOX_TEXT: case BOX_INLINE: case BOX_INLINE_END: case BOX_BR: case BOX_NONE: case BOX_INLINE_CONTAINER:
		return false;	/* (what is in an inline box comes after it here, not in it) */
	default:
		break;
	}
	pos = css_computed_position(box->style);
	if (pos == CSS_POSITION_STATIC || pos == CSS_POSITION_INHERIT)
		return false;
	*set = css_computed_z_index(box->style, &v) == CSS_Z_INDEX_SET;
	*z = *set ? FIXTOINT(v) : 0;
	*set = *set || pos == CSS_POSITION_FIXED;
	return true;
}

/* Exported function documented in html/private.h: marks it too */
bool html_box_is_below(struct box *box)
{
	int z = 0;
	bool set = false;

	if (html_box_stacks(box, &z, &set)) {
		if (z < 0) {
			box->flags |= BELOW;
			return true;
		}
		if (set)
			return false;	/* (those in it stay in it) */
	}
	return (box->flags & HAS_BELOW) != 0;
}

static later_t *later_new(void)
{
	later_t *l = later_free;

	if (l != NULL)
		later_free = l->next;
	else if (later_used < LATER_MAX)
		l = &later_pool[later_used++];
	return l;
}

static void later_drop(later_t *l)
{
	l->next = later_free;
	later_free = l;
}

static bool html_redraw_flush(const html_content *html, stacking_t *s, const struct redraw_context *ctx);

/* One of those, with all that is in it */
static bool html_redraw_layer(const html_content *html, const later_t *l, const struct redraw_context *ctx)
{
	stacking_t s = { .flat = NULL, .over = NULL, .root = l->own ? l->box : NULL }, *was = stacking;
	struct box *layer = probe.layer;
	bool ok;

	s.flat_end = &s.flat;
	s.context = l->own || was == NULL ? &s : was->context;
	stacking = &s;
	probe.layer = l->box;
	ok = html_redraw_box_now(html, l->box, l->x, l->y, &l->clip, l->scale, l->bg, ctx);
	ok = html_redraw_flush(html, &s, ctx) && ok;
	stacking = was;
	probe.layer = layer;
	return ok;
}

static bool html_redraw_flush(const html_content *html, stacking_t *s, const struct redraw_context *ctx)
{
	later_t *l;
	bool ok = true;

	while ((l = s->flat) != NULL) {
		s->flat = l->next;
		if (s->flat == NULL)
			s->flat_end = &s->flat;
		ok = html_redraw_layer(html, l, ctx) && ok;
		later_drop(l);
	}
	while ((l = s->over) != NULL) {	/* (only a context of its own has any) */
		s->over = l->next;
		ok = html_redraw_layer(html, l, ctx) && ok;
		later_drop(l);
	}
	return ok;
}

/* Puts one by for later. False: it is to be painted as it comes after all */
static bool html_redraw_later(struct box *box, int x, int y, const struct rect *clip, float scale, colour bg, int z, bool own)
{
	later_t *l = later_new(), **at;

	if (l == NULL)
		return false;
	*l = (later_t){ .box = box, .x = x, .y = y, .clip = *clip, .scale = scale, .bg = bg, .z = z, .own = own };
	if (z > 0) {
		for (at = &stacking->context->over; *at != NULL && (*at)->z <= z; at = &(*at)->next)
			;
		l->next = *at;
		*at = l;
	} else {
		l->next = NULL;
		*stacking->flat_end = l;
		stacking->flat_end = &l->next;
	}
	return true;
}

/* (Added for Tropo) What is placed by a box further out, or by the screen, isn't cut off by a box that it only happens to be in. These are
 * what they are cut off by: the last box round about that something is placed by, and the page, or a box that is transformed */
static struct rect clip_placed, clip_fixed;

static const struct rect *html_redraw_cut(const struct box *box, const struct rect *clip)
{
	switch (css_computed_position(box->style)) {
	case CSS_POSITION_ABSOLUTE: return &clip_placed;
	case CSS_POSITION_FIXED: return &clip_fixed;
	default: return clip;
	}
}

/* Whether it is the page's own box: body's overflow is the window's, and cuts nothing off */
static bool html_is_page(const struct box *box)
{
	dom_html_element_type tag;

	return box->parent == NULL || (box->parent->parent == NULL && box->node != NULL &&
			dom_html_element_get_tag_type(box->node, &tag) == DOM_NO_ERR && tag == DOM_HTML_ELEMENT_TYPE_BODY);
}

/* Those with a z-index below 0 in this box, into the list, the lowest first */
static void html_redraw_gather(struct box *box, int x_parent, int y_parent, const struct rect *clip, float scale, colour bg, later_t **list)
{
	const int x = x_parent + box->x - scrollbar_get_offset(box->rare->scroll_x);
	const int y = y_parent + box->y - scrollbar_get_offset(box->rare->scroll_y);
	later_t *l, **at;
	struct box *c;
	int z;
	bool set, stacks;

	for (int floats = 0; floats < 2; floats++)
		for (c = floats ? box->rare->float_children : box->children; c != NULL; c = floats ? c->rare->next_float : c->next) {
			if (!floats && (c->type == BOX_FLOAT_LEFT || c->type == BOX_FLOAT_RIGHT))
				continue;
			z = 0;
			set = false;
			stacks = html_box_stacks(c, &z, &set);
			if (c->flags & BELOW && !(c->flags & BLOCKED)) {
				const struct rect *const cut = html_redraw_cut(c, clip);

				if (!html_redraw_reaches(c, x, y, cut, scale) || (l = later_new()) == NULL)
					continue;
				*l = (later_t){ .box = c, .x = x, .y = y, .clip = *cut, .scale = scale, .bg = bg, .z = z, .own = true };
				for (at = list; *at != NULL && (*at)->z <= z; at = &(*at)->next)
					;
				l->next = *at;
				*at = l;
			} else if (c->flags & HAS_BELOW && !(stacks && set)) {
				html_redraw_gather(c, x, y, clip, scale, bg, list);
			}
		}
}

/* They are painted, now that the box's own background is */
static bool html_redraw_below(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour bg,
		const struct redraw_context *ctx)
{
	later_t *list = NULL, *l;
	bool ok = true;

	html_redraw_gather(box, x_parent, y_parent, clip, scale, bg, &list);
	while ((l = list) != NULL) {
		list = l->next;
		ok = html_redraw_layer(html, l, ctx) && ok;
		later_drop(l);
	}
	return ok;
}

/**
 * Draw the various children of a box.
 *
 * \param  html	     html content
 * \param  box	     box to draw children of
 * \param  x_parent  coordinate of parent box
 * \param  y_parent  coordinate of parent box
 * \param  clip      clip rectangle
 * \param  scale     scale for redraw
 * \param  current_background_color  background colour under this box
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_box_children(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx);

/* Its children. r: the part of it they are seen in; clip: the part that it is seen in itself; cuts: r is less for what it cuts off */
static bool html_redraw_box_within(const html_content *html, struct box *box,
		int x_parent, int y_parent, const struct rect *r, const struct rect *clip, bool cuts, float scale,
		colour current_background_color, const struct redraw_context *ctx)
{
	const struct rect placed = clip_placed, fixed = clip_fixed;
	const bool out = box->style != NULL && box->type != BOX_TEXT && box->type != BOX_INLINE_END && cssfx_transformed(box->style);
	bool ok;

	if (out || (box->style != NULL && box->type != BOX_TEXT && box->type != BOX_INLINE_END &&
			css_computed_position(box->style) != CSS_POSITION_STATIC)) {
		clip_placed = cuts ? *r : *clip;
		if (out)
			clip_fixed = clip_placed;
	}
	ok = html_redraw_box_children(html, box, x_parent, y_parent, r, scale, current_background_color, ctx);
	clip_placed = placed;
	clip_fixed = fixed;
	return ok;
}

static bool html_redraw_box_children(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	struct box *c;

	if (stacking != NULL && stacking->root == box && box->flags & HAS_BELOW)
		if (!html_redraw_below(html, box, x_parent, y_parent, clip, scale, current_background_color, ctx))
			return false;

	for (c = box->children; c; c = c->next) {

		if (c->type != BOX_FLOAT_LEFT && c->type != BOX_FLOAT_RIGHT)
			if (!html_redraw_box(html, c,
					x_parent + box->x -
					scrollbar_get_offset(box->rare->scroll_x),
					y_parent + box->y -
					scrollbar_get_offset(box->rare->scroll_y),
					clip, scale, current_background_color,
					ctx))
				return false;
	}
	for (c = box->rare->float_children; c; c = c->rare->next_float)
		if (!html_redraw_box(html, c,
				x_parent + box->x -
				scrollbar_get_offset(box->rare->scroll_x),
				y_parent + box->y -
				scrollbar_get_offset(box->rare->scroll_y),
				clip, scale, current_background_color,
				ctx))
			return false;

	return true;
}

/**
 * Draw a box's mask-image filled with its background colour.
 *
 * \return true if the box has a url() mask (whether or not it could
 *         be drawn), in which case the normal background is not drawn
 */
static bool html_redraw_mask(struct box *box, int x, int y,
		int bw, int bh, const struct rect *clip, float scale,
		const html_content *html, const struct redraw_context *ctx)
{
	const char *mi = cssfx_raw(box->style, CSS_PROP_MASK_IMAGE);
	const char *ms = cssfx_raw(box->style, CSS_PROP_MASK);
	struct content_redraw_data data;
	struct cssfx_mask g;
	css_color bgcol;
	int iw, ih, dw, dh;

	if ((mi == NULL || strstr(mi, "url(") == NULL) &&
	    (ms == NULL || strstr(ms, "url(") == NULL))
		return false;
	if (box->rare->mask == NULL || ctx->plot->tint == NULL ||
	    content_get_status(box->rare->mask) != CONTENT_STATUS_DONE ||
	    bw <= 0 || bh <= 0)
		return true;
	css_computed_background_color(box->style, &bgcol);
	if (nscss_color_is_transparent(bgcol))
		return true;

	cssfx_mask_geometry(box->style, &html->unit_len_ctx,
			bw / scale, bh / scale, &g);
	iw = content_get_width(box->rare->mask);
	ih = content_get_height(box->rare->mask);
	if (iw <= 0 || ih <= 0) {
		iw = bw;
		ih = bh;
	}
	switch (g.fit) {
	case CSSFX_MASK_CONTAIN:
	case CSSFX_MASK_COVER: {
		float sx = (float)bw / iw, sy = (float)bh / ih;
		float sc = (g.fit == CSSFX_MASK_CONTAIN) ?
				(sx < sy ? sx : sy) : (sx > sy ? sx : sy);
		dw = iw * sc + 0.5f;
		dh = ih * sc + 0.5f;
		break;
	}
	case CSSFX_MASK_EXPLICIT:
		dw = g.w >= 0 ? g.w * scale : -1;
		dh = g.h >= 0 ? g.h * scale : -1;
		if (dw < 0 && dh < 0) {
			dw = iw * scale;
			dh = ih * scale;
		} else if (dw < 0) {
			dw = (float)iw * dh / ih;
		} else if (dh < 0) {
			dh = (float)ih * dw / iw;
		}
		break;
	default:
		/* auto: intrinsic size, but scalable images fill */
		if (content_get_type(box->rare->mask) == CONTENT_IMAGE &&
				content_get_bitmap(box->rare->mask) == NULL) {
			dw = bw;
			dh = bh;
		} else {
			dw = iw * scale;
			dh = ih * scale;
		}
		break;
	}
	if (dw <= 0 || dh <= 0)
		return true;

	data.x = x + (bw - dw) * g.px;
	data.y = y + (bh - dh) * g.py;
	data.width = dw;
	data.height = dh;
	data.background_colour = 0xffffff;
	data.scale = scale;
	data.repeat_x = false;
	data.repeat_y = false;

	if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
		return true;
	ctx->plot->tint(ctx, true, nscss_color_to_ns(bgcol));
	content_redraw(box->rare->mask, &data, clip, ctx);
	ctx->plot->tint(ctx, false, 0);
	return true;
}


/**
 * (For Tropo) A box's shadows: those outside of it, before it is painted, or those in it (inset), after its background. They are a
 * function of their own, as all that is in a box is drawn while its own frame is on the stack, and so on down.
 *
 * \param around  what is around the box may be drawn on: the last clip of what it is in
 * \param r       what is to be the clip after that
 * \param inside  set to whether there are any of those in it
 */
static bool html_redraw_shadows(const html_content *html, const struct box *box, const struct rect *at, const struct plot_radii *radii,
		bool inset, float scale, const struct rect *around, const struct rect *r, const struct redraw_context *ctx, bool *inside)
{
	struct plot_shadow shadows[CSSFX_MAX_SHADOWS];
	const int n = cssfx_box_shadows(box->style, &html->unit_len_ctx, scale, shadows, CSSFX_MAX_SHADOWS);

	*inside = false;
	if (n == 0)
		return true;
	/* outer shadows paint outside the box, so use the parent's clip; the last shadow is painted first */
	if (!inset && ctx->plot->clip(ctx, around) != NSERROR_OK)
		return false;
	for (int i = n - 1; i >= 0; i--) {
		if (shadows[i].inset)
			*inside = true;
		if (shadows[i].inset == inset)
			ctx->plot->shadow(ctx, at, radii, &shadows[i]);
	}
	return inset || ctx->plot->clip(ctx, r) == NSERROR_OK;
}

/** (For Tropo) A box with round corners is finished: they are cut off */
static void html_redraw_round_end(const struct rect *at, const struct plot_radii *radii, const struct redraw_context *ctx)
{
	struct plot_layer layer;

	memset(&layer, 0, sizeof(layer));
	layer.box = *at;
	layer.radii = *radii;
	layer.opacity = 1.0f;
	layer.brightness = 1.0f;
	ctx->plot->layer_end(ctx, &layer);
}

/**
 * Recursively draw a box.
 *
 * \param  html	     html content
 * \param  box	     box to draw
 * \param  x_parent  coordinate of parent box
 * \param  y_parent  coordinate of parent box
 * \param  clip      clip rectangle
 * \param  scale     scale for redraw
 * \param  current_background_color  background colour under this box
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 *
 * x, y, clip_[xy][01] are in target coordinates.
 */

static bool html_redraw_box_contents(const html_content *html,
		struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, const float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	const struct plotter_table *plot = ctx->plot;
	struct plot_radii radii;
	bool rounded = false;
	struct rect border_box;
	bool inset_shadows = false;
	int x, y;
	int width, height;
	int padding_left, padding_top, padding_width, padding_height;
	int border_left, border_top, border_right, border_bottom;
	struct rect r;
	struct rect rect;
	int x_scrolled, y_scrolled;
	struct box *bg_box = NULL;
	css_computed_clip_rect css_rect;
	enum css_overflow_e overflow_x = CSS_OVERFLOW_VISIBLE;
	enum css_overflow_e overflow_y = CSS_OVERFLOW_VISIBLE;
	bool cuts = false;
	dom_exception exc;
	dom_html_element_type tag_type;


	if (html_redraw_printing && (box->flags & PRINTED))
		return true;

	if (box->style != NULL) {
		overflow_x = css_computed_overflow_x(box->style);
		overflow_y = css_computed_overflow_y(box->style);
	}

	/* avoid trivial FP maths */
	if (scale == 1.0) {
		x = x_parent + box->x;
		y = y_parent + box->y;
		width = box->width;
		height = box->height;
		padding_left = box->padding[LEFT];
		padding_top = box->padding[TOP];
		padding_width = padding_left + box->width + box->padding[RIGHT];
		padding_height = padding_top + box->height +
				box->padding[BOTTOM];
		border_left = box->border[LEFT].width;
		border_top = box->border[TOP].width;
		border_right = box->border[RIGHT].width;
		border_bottom = box->border[BOTTOM].width;
	} else {
		x = (x_parent + box->x) * scale;
		y = (y_parent + box->y) * scale;
		width = box->width * scale;
		height = box->height * scale;
		/* left and top padding values are normally zero,
		 * so avoid trivial FP maths */
		padding_left = box->padding[LEFT] ? box->padding[LEFT] * scale
				: 0;
		padding_top = box->padding[TOP] ? box->padding[TOP] * scale
				: 0;
		padding_width = (box->padding[LEFT] + box->width +
				box->padding[RIGHT]) * scale;
		padding_height = (box->padding[TOP] + box->height +
				box->padding[BOTTOM]) * scale;
		border_left = box->border[LEFT].width * scale;
		border_top = box->border[TOP].width * scale;
		border_right = box->border[RIGHT].width * scale;
		border_bottom = box->border[BOTTOM].width * scale;
	}

	/* calculate rectangle covering this box and descendants */
	if (box->style && overflow_x != CSS_OVERFLOW_VISIBLE &&
			box->parent != NULL) {
		/* box contents clipped to box size */
		r.x0 = x - border_left;
		r.x1 = x + padding_width + border_right;
	} else {
		/* box contents can hang out of the box; use descendant box */
		if (scale == 1.0) {
			r.x0 = x + box->descendant_x0;
			r.x1 = x + box->descendant_x1 + 1;
		} else {
			r.x0 = x + box->descendant_x0 * scale;
			r.x1 = x + box->descendant_x1 * scale + 1;
		}
		if (!box->parent) {
			/* root element */
			int margin_left, margin_right;
			if (scale == 1.0) {
				margin_left = box->margin[LEFT];
				margin_right = box->margin[RIGHT];
			} else {
				margin_left = box->margin[LEFT] * scale;
				margin_right = box->margin[RIGHT] * scale;
			}
			r.x0 = x - border_left - margin_left < r.x0 ?
					x - border_left - margin_left : r.x0;
			r.x1 = x + padding_width + border_right +
					margin_right > r.x1 ?
					x + padding_width + border_right +
					margin_right : r.x1;
		}
	}

	/* calculate rectangle covering this box and descendants */
	if (box->style && overflow_y != CSS_OVERFLOW_VISIBLE &&
			box->parent != NULL) {
		/* box contents clipped to box size */
		r.y0 = y - border_top;
		r.y1 = y + padding_height + border_bottom;
	} else {
		/* box contents can hang out of the box; use descendant box */
		if (scale == 1.0) {
			r.y0 = y + box->descendant_y0;
			r.y1 = y + box->descendant_y1 + 1;
		} else {
			r.y0 = y + box->descendant_y0 * scale;
			r.y1 = y + box->descendant_y1 * scale + 1;
		}
		if (!box->parent) {
			/* root element */
			int margin_top, margin_bottom;
			if (scale == 1.0) {
				margin_top = box->margin[TOP];
				margin_bottom = box->margin[BOTTOM];
			} else {
				margin_top = box->margin[TOP] * scale;
				margin_bottom = box->margin[BOTTOM] * scale;
			}
			r.y0 = y - border_top - margin_top < r.y0 ?
					y - border_top - margin_top : r.y0;
			r.y1 = y + padding_height + border_bottom +
					margin_bottom > r.y1 ?
					y + padding_height + border_bottom +
					margin_bottom : r.y1;
		}
	}

	/* return if the rectangle is completely outside the clip rectangle */
	if (clip->y1 < r.y0 || r.y1 < clip->y0 ||
			clip->x1 < r.x0 || r.x1 < clip->x0)
		return true;

	/*if the rectangle is under the page bottom but it can fit in a page,
	don't print it now*/
	if (html_redraw_printing) {
		if (r.y1 > html_redraw_printing_border) {
			if (r.y1 - r.y0 <= html_redraw_printing_border &&
					(box->type == BOX_TEXT ||
					box->type == BOX_TABLE_CELL
					|| box->rare->object || box->rare->gadget)) {
				/*remember the highest of all points from the
				not printed elements*/
				if (r.y0 < html_redraw_printing_top_cropped)
					html_redraw_printing_top_cropped = r.y0;
				return true;
			}
		}
		else box->flags |= PRINTED; /*it won't be printed anymore*/
	}

	/* if visibility is hidden render children only */
	if (box->style && css_computed_visibility(box->style) ==
			CSS_VISIBILITY_HIDDEN) {
		if ((ctx->plot->group_start) &&
		    (ctx->plot->group_start(ctx, "hidden box") != NSERROR_OK))
			return false;
		if (!html_redraw_box_within(html, box, x_parent, y_parent,
				&r, clip, false, scale, current_background_color, ctx))
			return false;
		return ((!ctx->plot->group_end) || (ctx->plot->group_end(ctx) == NSERROR_OK));
	}

	if ((ctx->plot->group_start) &&
	    (ctx->plot->group_start(ctx,"vis box") != NSERROR_OK)) {
		return false;
	}

	if (box->style != NULL &&
			css_computed_position(box->style) ==
					CSS_POSITION_ABSOLUTE &&
			css_computed_clip(box->style, &css_rect) ==
					CSS_CLIP_RECT) {
		/* We have an absolutly positioned box with a clip rect */
		if (css_rect.left_auto == false)
			r.x0 = x - border_left + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.left, css_rect.lunit));

		if (css_rect.top_auto == false)
			r.y0 = y - border_top + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.top, css_rect.tunit));

		if (css_rect.right_auto == false)
			r.x1 = x - border_left + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.right, css_rect.runit));

		if (css_rect.bottom_auto == false)
			r.y1 = y - border_top + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.bottom, css_rect.bunit));

		/* find intersection of clip rectangle and box */
		if (r.x0 < clip->x0) r.x0 = clip->x0;
		if (r.y0 < clip->y0) r.y0 = clip->y0;
		if (clip->x1 < r.x1) r.x1 = clip->x1;
		if (clip->y1 < r.y1) r.y1 = clip->y1;
		/* Nothing to do for invalid rectangles */
		if (r.x0 >= r.x1 || r.y0 >= r.y1)
			/* not an error */
			return ((!ctx->plot->group_end) ||
				(ctx->plot->group_end(ctx) == NSERROR_OK));
		/* clip to it */
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
		cuts = true;

	} else if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
			box->type == BOX_TABLE_CELL || box->rare->object) {
		/* find intersection of clip rectangle and box */
		if (r.x0 < clip->x0) r.x0 = clip->x0;
		if (r.y0 < clip->y0) r.y0 = clip->y0;
		if (clip->x1 < r.x1) r.x1 = clip->x1;
		if (clip->y1 < r.y1) r.y1 = clip->y1;
		/* no point trying to draw 0-width/height boxes */
		if (r.x0 == r.x1 || r.y0 == r.y1)
			/* not an error */
			return ((!ctx->plot->group_end) ||
				(ctx->plot->group_end(ctx) == NSERROR_OK));
		/* clip to it */
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
	} else {
		/* clip box is fine, clip to it */
		r = *clip;
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
	}

	/* rounded corners and box shadows */
	border_box.x0 = x - border_left;
	border_box.y0 = y - border_top;
	border_box.x1 = x + padding_width + border_right;
	border_box.y1 = y + padding_height + border_bottom;
	if (box->style != NULL && box->type != BOX_TEXT &&
	    box->type != BOX_BR && box->type != BOX_INLINE_END &&
	    (box->type != BOX_INLINE || box->rare->object || box->rare->gadget || box->flags & (REPLACE_DIM | IFRAME)) &&
	    ctx->plot->layer_begin != NULL) {
		rounded = cssfx_radii(box->style, &html->unit_len_ctx,
				border_box.x1 - border_box.x0,
				border_box.y1 - border_box.y0, scale, &radii);

		if (ctx->plot->shadow != NULL && !html_redraw_shadows(html, box, &border_box, rounded ? &radii : NULL, false, scale, clip, &r, ctx,
				&inset_shadows))
			return false;

		if (rounded) {
			struct rect lr = border_box;
			if (lr.x0 < r.x0) lr.x0 = r.x0;
			if (lr.y0 < r.y0) lr.y0 = r.y0;
			if (lr.x1 > r.x1) lr.x1 = r.x1;
			if (lr.y1 > r.y1) lr.y1 = r.y1;
			if (ctx->plot->layer_begin(ctx, &lr) != NSERROR_OK)
				rounded = false;
		}
	}

	/* background colour and image for block level content and replaced
	 * inlines */

	bg_box = html_redraw_find_bg_box(box);

	/* mask-image: the background colour shows through the mask */
	if (bg_box == box && box->style != NULL) {
		struct rect mc;
		mc.x0 = x - border_left < r.x0 ? r.x0 : x - border_left;
		mc.y0 = y - border_top < r.y0 ? r.y0 : y - border_top;
		mc.x1 = x + padding_width + border_right < r.x1 ?
				x + padding_width + border_right : r.x1;
		mc.y1 = y + padding_height + border_bottom < r.y1 ?
				y + padding_height + border_bottom : r.y1;
		if (html_redraw_mask(box, x - border_left, y - border_top,
				padding_width + border_left + border_right,
				padding_height + border_top + border_bottom,
				&mc, scale, html, ctx)) {
			bg_box = NULL;
			if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
				return false;
		}
	}

	/* bg_box == NULL implies that this box should not have
	* its background rendered. Otherwise filter out linebreaks,
	* optimize away non-differing inlines, only plot background
	* for BOX_TEXT it's in an inline */
	if (bg_box && bg_box->type != BOX_BR &&
			bg_box->type != BOX_TEXT &&
			bg_box->type != BOX_INLINE_END &&
			(bg_box->type != BOX_INLINE || bg_box->rare->object ||
			bg_box->flags & IFRAME || box->flags & REPLACE_DIM ||
			(bg_box->rare->gadget != NULL &&
			(bg_box->rare->gadget->type == GADGET_TEXTAREA ||
			bg_box->rare->gadget->type == GADGET_TEXTBOX ||
			bg_box->rare->gadget->type == GADGET_CHECKBOX ||
			bg_box->rare->gadget->type == GADGET_RADIO ||
			bg_box->rare->gadget->type == GADGET_PASSWORD)))) {
		/* find intersection of clip box and border edge */
		struct rect p;
		p.x0 = x - border_left < r.x0 ? r.x0 : x - border_left;
		p.y0 = y - border_top < r.y0 ? r.y0 : y - border_top;
		p.x1 = x + padding_width + border_right < r.x1 ?
				x + padding_width + border_right : r.x1;
		p.y1 = y + padding_height + border_bottom < r.y1 ?
				y + padding_height + border_bottom : r.y1;
		if (!box->parent) {
			/* Root element, special case:
			 * background covers margins too */
			int m_left, m_top, m_right, m_bottom;
			if (scale == 1.0) {
				m_left = box->margin[LEFT];
				m_top = box->margin[TOP];
				m_right = box->margin[RIGHT];
				m_bottom = box->margin[BOTTOM];
			} else {
				m_left = box->margin[LEFT] * scale;
				m_top = box->margin[TOP] * scale;
				m_right = box->margin[RIGHT] * scale;
				m_bottom = box->margin[BOTTOM] * scale;
			}
			p.x0 = p.x0 - m_left < r.x0 ? r.x0 : p.x0 - m_left;
			p.y0 = p.y0 - m_top < r.y0 ? r.y0 : p.y0 - m_top;
			p.x1 = p.x1 + m_right < r.x1 ? p.x1 + m_right : r.x1;
			p.y1 = p.y1 + m_bottom < r.y1 ? p.y1 + m_bottom : r.y1;
		}
		/* valid clipping rectangles only */
		if ((p.x0 < p.x1) && (p.y0 < p.y1)) {
			/* plot background */
			if (!html_redraw_background(x, y, box, scale, &p,
					&current_background_color, bg_box,
					&html->unit_len_ctx, ctx))
				return false;
			/* restore previous graphics window */
			if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
				return false;
		}
	}

	/* borders for block level content and replaced inlines */
	if (box->style &&
	    box->type != BOX_TEXT &&
	    box->type != BOX_INLINE_END &&
	    (box->type != BOX_INLINE || box->rare->object ||
	     box->flags & IFRAME || box->flags & REPLACE_DIM ||
	     (box->rare->gadget != NULL &&
	      (box->rare->gadget->type == GADGET_TEXTAREA ||
	       box->rare->gadget->type == GADGET_TEXTBOX ||
	       box->rare->gadget->type == GADGET_CHECKBOX ||
	       box->rare->gadget->type == GADGET_RADIO ||
	       box->rare->gadget->type == GADGET_PASSWORD))) &&
	    (border_top || border_right || border_bottom || border_left)) {
		if (rounded && ctx->plot->rounded_fill != NULL &&
		    html_redraw_borders_uniform(box)) {
			/* the border is a ring between two rounded shapes */
			struct plot_radii inner_radii;
			struct rect inner;
			int bw[4] = { border_top, border_right,
				      border_bottom, border_left };
			int i;

			inner.x0 = x;
			inner.y0 = y;
			inner.x1 = x + padding_width;
			inner.y1 = y + padding_height;
			for (i = 0; i < 4; i++) {
				/* corner i sits between sides i-1 and i */
				int hs = (i == 0 || i == 3) ? bw[3] : bw[1];
				int vs = (i == 0 || i == 1) ? bw[0] : bw[2];
				inner_radii.h[i] = radii.h[i] - hs;
				inner_radii.v[i] = radii.v[i] - vs;
				if (inner_radii.h[i] < 0) inner_radii.h[i] = 0;
				if (inner_radii.v[i] < 0) inner_radii.v[i] = 0;
			}
			ctx->plot->rounded_fill(ctx, &border_box, &radii,
					&inner, &inner_radii,
					nscss_color_to_ns(box->border[TOP].c));
		} else if (!html_redraw_borders(box, x_parent, y_parent,
				padding_width, padding_height, &r,
				scale, ctx))
			return false;
	}

	if (inset_shadows) {
		struct rect pbox = { x, y, x + padding_width, y + padding_height };

		(void)html_redraw_shadows(html, box, &pbox, rounded ? &radii : NULL, true, scale, clip, &r, ctx, &inset_shadows);
	}

	if (rounded) {
		html_redraw_round_end(&border_box, &radii, ctx);
	}

	/* backgrounds and borders for non-replaced inlines */
	if (box->style && box->type == BOX_INLINE && box->inline_end &&
			(html_redraw_box_has_background(box) ||
			border_top || border_right ||
			border_bottom || border_left)) {
		/* inline backgrounds and borders span other boxes and may
		 * wrap onto separate lines */
		struct box *ib;
		struct rect b; /* border edge rectangle */
		struct rect p; /* clipped rect */
		bool first = true;
		int ib_x;
		int ib_y = y;
		int ib_p_width;
		int ib_b_left, ib_b_right;
		/* (Changed for Tropo: it goes round the letters, not round all of a line that is higher or lower than they are) */
		int em, base = font_line_base(&html->unit_len_ctx, box->style, box->height, &em);
		const int up = (base - (em * 93 + 50) / 100) * scale, down = (base + (em * 24 + 50) / 100) * scale;

		b.x0 = x - border_left;
		b.x1 = x + padding_width + border_right;
		b.y0 = y + up - border_top;
		b.y1 = y + padding_top + down + (int) (box->padding[BOTTOM] * scale) + border_bottom;

		p.x0 = b.x0 < r.x0 ? r.x0 : b.x0;
		p.x1 = b.x1 < r.x1 ? b.x1 : r.x1;
		p.y0 = b.y0 < r.y0 ? r.y0 : b.y0;
		p.y1 = b.y1 < r.y1 ? b.y1 : r.y1;
		for (ib = box; ib; ib = ib->next) {
			/* to get extents of rectangle(s) associated with
			 * inline, cycle though all boxes in inline, skipping
			 * over floats */
			if (ib->type == BOX_FLOAT_LEFT ||
					ib->type == BOX_FLOAT_RIGHT)
				continue;
			if (scale == 1.0) {
				ib_x = x_parent + ib->x;
				ib_y = y_parent + ib->y;
				ib_p_width = ib->padding[LEFT] + ib->width +
						ib->padding[RIGHT];
				ib_b_left = ib->border[LEFT].width;
				ib_b_right = ib->border[RIGHT].width;
			} else {
				ib_x = (x_parent + ib->x) * scale;
				ib_y = (y_parent + ib->y) * scale;
				ib_p_width = (ib->padding[LEFT] + ib->width +
						ib->padding[RIGHT]) * scale;
				ib_b_left = ib->border[LEFT].width * scale;
				ib_b_right = ib->border[RIGHT].width * scale;
			}

			if ((ib->flags & NEW_LINE) && ib != box) {
				/* inline element has wrapped, plot background
				 * and borders */
				if (!html_redraw_inline_round(html, box, &b, &r, first, false, scale, &current_background_color, ctx)) {
				if (!html_redraw_inline_background(
						x, y, box, scale, &p, b,
						first, false,
						&current_background_color,
						&html->unit_len_ctx, ctx))
					return false;
				/* restore previous graphics window */
				if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
					return false;
				if (!html_redraw_inline_borders(box, b, &r,
						scale, first, false, ctx))
					return false;
				}
				/* reset coords */
				b.x0 = ib_x - ib_b_left;
				b.y0 = ib_y + up - border_top - padding_top;
				b.y1 = ib_y + down + (int) (box->padding[BOTTOM] * scale) + border_bottom;

				p.x0 = b.x0 < r.x0 ? r.x0 : b.x0;
				p.y0 = b.y0 < r.y0 ? r.y0 : b.y0;
				p.y1 = b.y1 < r.y1 ? b.y1 : r.y1;

				first = false;
			}

			/* increase width for current box */
			b.x1 = ib_x + ib_p_width + ib_b_right;
			p.x1 = b.x1 < r.x1 ? b.x1 : r.x1;

			if (ib == box->inline_end)
				/* reached end of BOX_INLINE span */
				break;
		}
		/* plot background and borders for last rectangle of
		 * the inline */
		if (!html_redraw_inline_round(html, box, &b, &r, first, true, scale, &current_background_color, ctx)) {
		if (!html_redraw_inline_background(x, ib_y, box, scale, &p, b,
				first, true, &current_background_color,
				&html->unit_len_ctx, ctx))
			return false;
		/* restore previous graphics window */
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
		if (!html_redraw_inline_borders(box, b, &r, scale, first, true,
				ctx))
			return false;
		}

	}

	/* Debug outlines */
	if (html_redraw_debug) {
		int margin_left, margin_right;
		int margin_top, margin_bottom;
		if (scale == 1.0) {
			/* avoid trivial fp maths */
			margin_left = box->margin[LEFT];
			margin_top = box->margin[TOP];
			margin_right = box->margin[RIGHT];
			margin_bottom = box->margin[BOTTOM];
		} else {
			margin_left = box->margin[LEFT] * scale;
			margin_top = box->margin[TOP] * scale;
			margin_right = box->margin[RIGHT] * scale;
			margin_bottom = box->margin[BOTTOM] * scale;
		}
		/* Content edge -- blue */
		rect.x0 = x + padding_left;
		rect.y0 = y + padding_top;
		rect.x1 = x + padding_left + width;
		rect.y1 = y + padding_top + height;
		if (ctx->plot->rectangle(ctx, plot_style_content_edge, &rect) != NSERROR_OK)
			return false;

		/* Padding edge -- red */
		rect.x0 = x;
		rect.y0 = y;
		rect.x1 = x + padding_width;
		rect.y1 = y + padding_height;
		if (ctx->plot->rectangle(ctx, plot_style_padding_edge, &rect) != NSERROR_OK)
			return false;

		/* Margin edge -- yellow */
		rect.x0 = x - border_left - margin_left;
		rect.y0 = y - border_top - margin_top;
		rect.x1 = x + padding_width + border_right + margin_right;
		rect.y1 = y + padding_height + border_bottom + margin_bottom;
		if (ctx->plot->rectangle(ctx, plot_style_margin_edge, &rect) != NSERROR_OK)
			return false;
	}

	/* clip to the padding edge for objects, or boxes with overflow hidden
	 * or scroll, unless it's the root element */
	if (!html_is_page(box)) {
		bool need_clip = false;
		if (box->rare->object || box->flags & IFRAME ||
				(overflow_x != CSS_OVERFLOW_VISIBLE &&
				 overflow_y != CSS_OVERFLOW_VISIBLE)) {
			r.x0 = x;
			r.y0 = y;
			r.x1 = x + padding_width;
			r.y1 = y + padding_height;
			if (r.x0 < clip->x0) r.x0 = clip->x0;
			if (r.y0 < clip->y0) r.y0 = clip->y0;
			if (clip->x1 < r.x1) r.x1 = clip->x1;
			if (clip->y1 < r.y1) r.y1 = clip->y1;
			if (r.x1 <= r.x0 || r.y1 <= r.y0) {
				return (!ctx->plot->group_end ||
					(ctx->plot->group_end(ctx) == NSERROR_OK));
			}
			need_clip = true;

		} else if (overflow_x != CSS_OVERFLOW_VISIBLE) {
			r.x0 = x;
			r.y0 = clip->y0;
			r.x1 = x + padding_width;
			r.y1 = clip->y1;
			if (r.x0 < clip->x0) r.x0 = clip->x0;
			if (clip->x1 < r.x1) r.x1 = clip->x1;
			if (r.x1 <= r.x0) {
				return (!ctx->plot->group_end ||
					(ctx->plot->group_end(ctx) == NSERROR_OK));
			}
			need_clip = true;

		} else if (overflow_y != CSS_OVERFLOW_VISIBLE) {
			r.x0 = clip->x0;
			r.y0 = y;
			r.x1 = clip->x1;
			r.y1 = y + padding_height;
			if (r.y0 < clip->y0) r.y0 = clip->y0;
			if (clip->y1 < r.y1) r.y1 = clip->y1;
			if (r.y1 <= r.y0) {
				return (!ctx->plot->group_end ||
					(ctx->plot->group_end(ctx) == NSERROR_OK));
			}
			need_clip = true;
		}

		cuts = cuts || need_clip;
		if (need_clip &&
		    (box->type == BOX_BLOCK ||
		     box->type == BOX_INLINE_BLOCK ||
		     box->type == BOX_TABLE_CELL || box->rare->object)) {
			if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
				return false;
		}
	}

	/* text decoration */
	if ((box->type != BOX_TEXT) &&
	    box->style &&
	    css_computed_text_decoration(box->style) !=	CSS_TEXT_DECORATION_NONE) {
		if (!html_redraw_text_decoration(box, x_parent, y_parent,
				scale, current_background_color, &html->unit_len_ctx, ctx))
			return false;
	}

	if (box->node != NULL) {
		exc = dom_html_element_get_tag_type(box->node, &tag_type);
		if (exc != DOM_NO_ERR) {
			tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		}
	} else {
		tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	}

	if (box->rare->canvas != NULL && width != 0 && height != 0) {
		if (!html_canvas_redraw(box, x + padding_left, y + padding_top,
				width, height, &r, ctx))
			return false;
	} else if (box->rare->media != NULL && width != 0 && height != 0) {
		if (!html_media_redraw(box, x + padding_left, y + padding_top,
				width, height, &r, scale, ctx))
			return false;
	} else if (box->rare->object && width != 0 && height != 0) {
		struct content_redraw_data obj_data;

		x_scrolled = x - scrollbar_get_offset(box->rare->scroll_x) * scale;
		y_scrolled = y - scrollbar_get_offset(box->rare->scroll_y) * scale;

		obj_data.x = x_scrolled + padding_left;
		obj_data.y = y_scrolled + padding_top;
		obj_data.width = width;
		obj_data.height = height;
		obj_data.background_colour = current_background_color;
		obj_data.scale = scale;
		obj_data.repeat_x = false;
		obj_data.repeat_y = false;

		if (content_get_type(box->rare->object) == CONTENT_HTML) {
			obj_data.x /= scale;
			obj_data.y /= scale;
		} else if (box->style != NULL) {
			/* (Added for Tropo: one that isn't to be stretched) */
			struct rect in;

			if (cssfx_object_fit(box->style, &html->unit_len_ctx, width, height, content_get_width(box->rare->object),
					content_get_height(box->rare->object), &in)) {
				r.x0 = max(r.x0, obj_data.x);
				r.y0 = max(r.y0, obj_data.y);
				r.x1 = min(r.x1, obj_data.x + width);
				r.y1 = min(r.y1, obj_data.y + height);
				if (r.x0 < r.x1 && r.y0 < r.y1 && ctx->plot->clip(ctx, &r) != NSERROR_OK)
					return false;
				obj_data.x += in.x0;
				obj_data.y += in.y0;
				obj_data.width = in.x1 - in.x0;
				obj_data.height = in.y1 - in.y0;
			}
		}

		if (!content_redraw(box->rare->object, &obj_data, &r, ctx)) {
			/* Show image fail */
			/* Unicode (U+FFFC) 'OBJECT REPLACEMENT CHARACTER' */
			static const char obj[] = "\xef\xbf\xbc";
			int obj_width;
			int obj_x = x + padding_left;
			nserror res;

			rect.x0 = x + padding_left;
			rect.y0 = y + padding_top;
			rect.x1 = x + padding_left + width - 1;
			rect.y1 = y + padding_top + height - 1;
			res = ctx->plot->rectangle(ctx, plot_style_broken_object, &rect);
			if (res != NSERROR_OK) {
				return false;
			}

			res = guit->layout->width(plot_fstyle_broken_object,
						  obj,
						  sizeof(obj) - 1,
						  &obj_width);
			if (res != NSERROR_OK) {
				obj_x += 1;
			} else {
				obj_x += width / 2 - obj_width / 2;
			}

			if (ctx->plot->text(ctx,
					    plot_fstyle_broken_object,
					    obj_x, y + padding_top + (int)(height * 0.75),
					    obj, sizeof(obj) - 1) != NSERROR_OK)
				return false;
		}
	} else if (tag_type == DOM_HTML_ELEMENT_TYPE_CANVAS &&
		   box->node != NULL &&
		   box->flags & REPLACE_DIM) {
		/* Canvas to draw */
		struct bitmap *bitmap = NULL;
		exc = dom_node_get_user_data(box->node,
					     corestring_dom___ns_key_canvas_node_data,
					     &bitmap);
		if (exc != DOM_NO_ERR) {
			bitmap = NULL;
		}
		if (bitmap != NULL &&
		    ctx->plot->bitmap(ctx, bitmap, x + padding_left, y + padding_top,
				      width, height, current_background_color,
				      BITMAPF_NONE) != NSERROR_OK)
			return false;
	} else if (box->rare->iframe) {
		/* Offset is passed to browser window redraw unscaled */
		browser_window_redraw(box->rare->iframe,
				x + padding_left,
				y + padding_top, &r, ctx);

	} else if (box->rare->gadget && (box->rare->gadget->type == GADGET_CHECKBOX || box->rare->gadget->type == GADGET_RADIO)) {
		if (box->flags & OWN_TICK && !html_redraw_choice(x + padding_left, y + padding_top, width, height,
				box->rare->gadget->type == GADGET_RADIO, box->rare->gadget->selected, box->rare->gadget->disabled, ctx))
			return false;

	} else if (box->rare->gadget && box->rare->gadget->type == GADGET_FILE) {
		if (!html_redraw_file(x + padding_left, y + padding_top,
				width, height, box, scale,
				current_background_color, &html->unit_len_ctx, ctx))
			return false;

	} else if (box->rare->gadget &&
			(box->rare->gadget->type == GADGET_TEXTAREA ||
			box->rare->gadget->type == GADGET_PASSWORD ||
			box->rare->gadget->type == GADGET_TEXTBOX)) {
		textarea_redraw(box->rare->gadget->data.text.ta, x, y,
				current_background_color, scale, &r, ctx);
		html_redraw_hint(html, box, x + padding_left, y + padding_top, width, height, current_background_color, ctx);

	} else if (box->text) {
		if (!html_redraw_text_box(html, box, x, y, &r, scale,
				current_background_color, ctx))
			return false;

	} else {
		if (!html_redraw_box_within(html, box, x_parent, y_parent, &r, clip, cuts,
				scale, current_background_color, ctx))
			return false;
	}

	if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
			box->type == BOX_TABLE_CELL || box->type == BOX_INLINE)
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;

	if (box->rare->gadget && box->rare->gadget->type == GADGET_SELECT && !html_own_look(html, box)) {
		css_color c = 0;
		css_computed_color(box->style, &c);
		html_redraw_list_mark(x + padding_left + width - browser_get_dpi() * 9 / 96, y + padding_top, height,
				box->rare->gadget->disabled ? 0x00aaaaaa : nscss_color_to_ns(c), ctx);
	}

	/* list marker */
	if (box->rare->list_marker) {
		if (!html_redraw_box(html, box->rare->list_marker,
				x_parent + box->x -
				scrollbar_get_offset(box->rare->scroll_x),
				y_parent + box->y -
				scrollbar_get_offset(box->rare->scroll_y),
				clip, scale, current_background_color, ctx))
			return false;
	}

	/* scrollbars */
	if (((box->style && box->type != BOX_BR &&
	      box->type != BOX_TABLE && box->type != BOX_INLINE &&
	      (box->rare->gadget == NULL || box->rare->gadget->type != GADGET_TEXTAREA) &&
	      (overflow_x == CSS_OVERFLOW_SCROLL ||
	       overflow_x == CSS_OVERFLOW_AUTO ||
	       overflow_y == CSS_OVERFLOW_SCROLL ||
	       overflow_y == CSS_OVERFLOW_AUTO)) ||
	     (box->rare->object && content_get_type(box->rare->object) ==
	      CONTENT_HTML)) && box->parent != NULL) {
		nserror res;
		bool has_x_scroll = (overflow_x == CSS_OVERFLOW_SCROLL);
		bool has_y_scroll = (overflow_y == CSS_OVERFLOW_SCROLL);

		has_x_scroll |= (overflow_x == CSS_OVERFLOW_AUTO) &&
				box_hscrollbar_present(box);
		has_y_scroll |= (overflow_y == CSS_OVERFLOW_AUTO) &&
				box_vscrollbar_present(box);

		res = box_handle_scrollbars((struct content *)html,
					    box, has_x_scroll, has_y_scroll);
		if (res != NSERROR_OK) {
			NSLOG(netsurf, INFO, "%s", messages_get_errorcode(res));
			return false;
		}

		if (box->rare->scroll_x != NULL)
			scrollbar_redraw(box->rare->scroll_x,
					x_parent + box->x,
					y_parent + box->y + box->padding[TOP] +
					box->height + box->padding[BOTTOM] -
					SCROLLBAR_WIDTH, clip, scale, ctx);
		if (box->rare->scroll_y != NULL)
			scrollbar_redraw(box->rare->scroll_y,
					x_parent + box->x + box->padding[LEFT] +
					box->width + box->padding[RIGHT] -
					SCROLLBAR_WIDTH,
					y_parent + box->y, clip, scale, ctx);
	}

	if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
	    box->type == BOX_TABLE_CELL || box->type == BOX_INLINE) {
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;
	}

	return ((!plot->group_end) || (ctx->plot->group_end(ctx) == NSERROR_OK));
}

/* Is there something to be seen, or touched, of the box itself where the probe is? */
static void html_redraw_probe(struct box *box, int x_parent, int y_parent, float scale)
{
	const float x = (x_parent + box->x) * scale, y = (y_parent + box->y) * scale;

	if (probe.x >= x - box->border[LEFT].width * scale && probe.y >= y - box->border[TOP].width * scale &&
			probe.x < x + (box->padding[LEFT] + box->width + box->padding[RIGHT] + box->border[RIGHT].width) * scale &&
			probe.y < y + (box->padding[TOP] + box->height + box->padding[BOTTOM] + box->border[BOTTOM].width) * scale &&
			(box->text != NULL || box->rare->object != NULL || box->rare->gadget != NULL || box->href != NULL || box->rare->iframe != NULL ||
			 html_redraw_box_has_background(box)) && box_visible(box))
		probe.top = probe.layer;
}

/**
 * Recursively draw a box, or put it by until what is under it has been drawn
 */
bool html_redraw_box(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, const float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	int z = 0;
	bool set = false;

	if (box->flags & BLOCKED)
		return true;
	if (stacking != NULL) {
		if (box->flags & BELOW)
			return true;	/* (html_redraw_below has it) */
		if (html_box_stacks(box, &z, &set)) {
			const struct rect *const cut = html_redraw_cut(box, clip);

			if (!html_redraw_reaches(box, x_parent, y_parent, cut, scale))
				return true;
			if (html_redraw_later(box, x_parent, y_parent, cut, scale, current_background_color, z, set))
				return true;
		}
	}
	return html_redraw_box_now(html, box, x_parent, y_parent, clip, scale, current_background_color, ctx);
}

/**
 * (Added for Tropo) A box that is turned or skewed, with nothing in it: its color and its borders. False: it isn't such a one
 */
static bool html_redraw_turned(const html_content *html, struct box *box, int x_parent, int y_parent, const struct rect *clip, float scale,
		const struct cssfx_moved *move, const struct redraw_context *ctx)
{
	/* each border from its outer corners to its inner ones: as they come round, from the top's left */
	const float bt = box->border[TOP].width, br = box->border[RIGHT].width, bb = box->border[BOTTOM].width, bl = box->border[LEFT].width;
	const float w = bl + box->padding[LEFT] + box->width + box->padding[RIGHT] + br, h = bt + box->padding[TOP] + box->height + box->padding[BOTTOM] + bb;
	const float out[4][2] = { { 0, 0 }, { w, 0 }, { w, h }, { 0, h } }, in[4][2] = { { bl, bt }, { w - br, bt }, { w - br, h - bb }, { bl, h - bb } };
	const float x0 = (x_parent + box->x) * scale - bl * scale, y0 = (y_parent + box->y) * scale - bt * scale;
	const float t[6] = { move->m[0] * scale, move->m[1] * scale, move->m[2] * scale, move->m[3] * scale, x0 + move->m[4] * scale, y0 + move->m[5] * scale };
	plot_style_t fill = { .stroke_type = PLOT_OP_TYPE_NONE, .fill_type = PLOT_OP_TYPE_SOLID };
	struct plot_shadow shadow[4];
	css_color c = 0;

	if (box->children != NULL || box->text != NULL || box->rare->object != NULL || box->rare->gadget != NULL || box->rare->iframe != NULL ||
			box->rare->background != NULL || box->flags & REPLACE_DIM || box->type == BOX_INLINE || probe.on || ctx->plot->path == NULL)
		return false;
	if (css_computed_visibility(box->style) != CSS_VISIBILITY_VISIBLE)
		return true;
	if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
		return false;
	/* its shadows, the first said the uppermost: only their plain shape, which is what lines are made with. Then its color */
	for (int k = cssfx_box_shadows(box->style, &html->unit_len_ctx, 1, shadow, 4); k >= 0; k--) {
		const struct plot_shadow *const s = k > 0 ? &shadow[k - 1] : NULL;
		float p[13];
		int n = 0;

		if (s != NULL ? s->inset || s->blur > 3 : css_computed_background_color(box->style, &c) != CSS_BACKGROUND_COLOR_COLOR ||
				nscss_color_is_transparent(c))
			continue;
		for (int i = 0; i < 4; i++) {
			p[n++] = i == 0 ? PLOTTER_PATH_MOVE : PLOTTER_PATH_LINE;
			p[n++] = out[i][0] + (s != NULL ? s->offset_x + (i == 1 || i == 2 ? s->spread : -s->spread) : 0);
			p[n++] = out[i][1] + (s != NULL ? s->offset_y + (i > 1 ? s->spread : -s->spread) : 0);
		}
		p[n++] = PLOTTER_PATH_CLOSE;
		fill.fill_colour = s != NULL ? s->colour : nscss_color_to_ns(c);
		ctx->plot->path(ctx, &fill, p, n, t);
	}
	for (int i = 0; i < 4; i++) {
		const int next = (i + 1) % 4;
		const float p[13] = { PLOTTER_PATH_MOVE, out[i][0], out[i][1], PLOTTER_PATH_LINE, out[next][0], out[next][1],
				PLOTTER_PATH_LINE, in[next][0], in[next][1], PLOTTER_PATH_LINE, in[i][0], in[i][1], PLOTTER_PATH_CLOSE };

		if (box->border[i].width <= 0 || box->border[i].style <= CSS_BORDER_STYLE_HIDDEN || nscss_color_is_transparent(box->border[i].c))
			continue;
		fill.fill_colour = nscss_color_to_ns(box->border[i].c);
		ctx->plot->path(ctx, &fill, p, 13, t);
	}
	return true;
}

/**
 * Recursively draw a box, applying transforms, opacity, filters and
 * rounded overflow clipping.
 */
static bool html_redraw_box_now(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	struct plot_layer layer;
	bool use_layer = false;
	bool clip_round = false;
	struct cssfx_moved move;
	bool ok;
	struct rect area;
	int x, y, bw, bh;
	stacking_t s = { .flat = NULL, .over = NULL, .root = box }, *was = stacking;

	if (probe.on)
		html_redraw_probe(box, x_parent, y_parent, scale);

	if (box->style == NULL || box->type == BOX_TEXT ||
			box->type == BOX_INLINE_END || box->type == BOX_BR) {
		return html_redraw_box_contents(html, box, x_parent, y_parent,
				clip, scale, current_background_color, ctx);
	}

	bw = box->border[LEFT].width + box->padding[LEFT] + box->width +
			box->padding[RIGHT] + box->border[RIGHT].width;
	bh = box->border[TOP].width + box->padding[TOP] + box->height +
			box->padding[BOTTOM] + box->border[BOTTOM].width;

	/* (Changed for Tropo: made bigger or smaller too, by what there is for a page that is seen smaller) */
	if (cssfx_move(box->style, &html->unit_len_ctx, bw, bh, &move)) {
		if (move.gone)
			return true;
		if (move.turned && html_redraw_turned(html, box, x_parent, y_parent, clip, scale, &move, ctx))
			return true;
		x_parent += move.dx;
		y_parent += move.dy;
		if (move.scale != 1) {
			const int cx = box->x - box->border[LEFT].width, cy = box->y - box->border[TOP].width;

			x_parent = (int) floorf((x_parent + cx) / move.scale + 0.5f) - cx;
			y_parent = (int) floorf((y_parent + cy) / move.scale + 0.5f) - cy;
			scale *= move.scale;
		}
	}

	if (ctx->plot->layer_begin == NULL || ctx->plot->layer_end == NULL) {
		return html_redraw_box_contents(html, box, x_parent, y_parent,
				clip, scale, current_background_color, ctx);
	}

	x = (x_parent + box->x - box->border[LEFT].width) * scale;
	y = (y_parent + box->y - box->border[TOP].width) * scale;

	use_layer = cssfx_layer_effects(box->style, &layer);

	/* rounded clipping of replaced content and overflow */
	if (box->rare->object != NULL || box->flags & REPLACE_DIM ||
			css_computed_overflow_x(box->style) !=
					CSS_OVERFLOW_VISIBLE ||
			css_computed_overflow_y(box->style) !=
					CSS_OVERFLOW_VISIBLE) {
		clip_round = cssfx_radii(box->style, &html->unit_len_ctx,
				bw * scale, bh * scale, scale, &layer.radii);
		if (clip_round) {
			if (!use_layer) {
				layer.opacity = 1.0f;
				layer.brightness = 1.0f;
			}
			use_layer = true;
		}
	}

	if (!use_layer) {
		return html_redraw_box_contents(html, box, x_parent, y_parent,
				clip, scale, current_background_color, ctx);
	}

	/* area covering the box and its descendants */
	area.x0 = x + box->border[LEFT].width * scale +
			box->descendant_x0 * scale;
	area.y0 = y + box->border[TOP].width * scale +
			box->descendant_y0 * scale;
	area.x1 = x + box->border[LEFT].width * scale +
			box->descendant_x1 * scale + 1;
	area.y1 = y + box->border[TOP].width * scale +
			box->descendant_y1 * scale + 1;
	if (area.x0 > x) area.x0 = x;
	if (area.y0 > y) area.y0 = y;
	if (area.x1 < x + bw * scale) area.x1 = x + bw * scale;
	if (area.y1 < y + bh * scale) area.y1 = y + bh * scale;
	if (area.x0 < clip->x0) area.x0 = clip->x0;
	if (area.y0 < clip->y0) area.y0 = clip->y0;
	if (area.x1 > clip->x1) area.x1 = clip->x1;
	if (area.y1 > clip->y1) area.y1 = clip->y1;
	if (area.x0 >= area.x1 || area.y0 >= area.y1)
		return true;

	if (clip_round) {
		layer.box.x0 = x;
		layer.box.y0 = y;
		layer.box.x1 = x + bw * scale;
		layer.box.y1 = y + bh * scale;
	} else {
		/* no clipping: the layer shape is the whole area */
		layer.box = area;
		memset(&layer.radii, 0, sizeof(layer.radii));
	}

	if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
		return false;
	if (ctx->plot->layer_begin(ctx, &area) != NSERROR_OK)
		return html_redraw_box_contents(html, box, x_parent, y_parent,
				clip, scale, current_background_color, ctx);

	if (was != NULL) {
		s.flat_end = &s.flat;
		s.context = &s;
		stacking = &s;
	}
	ok = html_redraw_box_contents(html, box, x_parent, y_parent,
			clip, scale, current_background_color, ctx);
	if (was != NULL) {
		ok = html_redraw_flush(html, &s, ctx) && ok;
		stacking = was;
	}

	ctx->plot->clip(ctx, clip);
	ctx->plot->layer_end(ctx, &layer);
	return ok;
}

/**
 * Draw a CONTENT_HTML using the current set of plotters (plot).
 *
 * \param  c	 content of type CONTENT_HTML
 * \param  data	 redraw data for this content redraw
 * \param  clip	 current clip region
 * \param  ctx	 current redraw context
 * \return true if successful, false otherwise
 *
 * x, y, clip_[xy][01] are in target coordinates.
 */

bool html_redraw(struct content *c, struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx)
{
	html_content *html = (html_content *) c;
	struct box *box;
	bool result = true;
	bool select, select_only;
	plot_style_t pstyle_fill_bg = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = data->background_colour,
	};

	box = html->layout;
	assert(box);

	/* The select menu needs special treating because, when opened, it
	 * reaches beyond its layout box.
	 */
	select = false;
	select_only = false;
	if (ctx->interactive && html->visible_select_menu != NULL) {
		struct form_control *control = html->visible_select_menu;
		select = true;
		/* check if the redraw rectangle is completely inside of the
		   select menu */
		select_only = form_clip_inside_select_menu(control,
				data->scale, clip);
	}

	if (!select_only) {
		/* clear to background colour */
		result = (ctx->plot->clip(ctx, clip) == NSERROR_OK);

		if (html->background_colour != NS_TRANSPARENT)
			pstyle_fill_bg.fill_colour = html->background_colour;

		result &= (ctx->plot->rectangle(ctx, &pstyle_fill_bg, clip) == NSERROR_OK);

		/* (a page in a page is painted while the one round it is) */
		stacking_t page = { .flat = NULL, .over = NULL, .root = box }, *was = stacking;
		const struct rect placed = clip_placed, fixed = clip_fixed;
		clip_placed = clip_fixed = *clip;
		page.flat_end = &page.flat;
		page.context = &page;
		stacking = &page;
		result &= html_redraw_box_now(html, box, data->x, data->y, clip,
				data->scale, pstyle_fill_bg.fill_colour, ctx);
		result &= html_redraw_flush(html, &page, ctx);
		stacking = was;
		clip_placed = placed;
		clip_fixed = fixed;
	}

	if (select) {
		int menu_x, menu_y;
		box = html->visible_select_menu->box;
		box_coords(box, &menu_x, &menu_y);

		menu_x -= box->border[LEFT].width;
		menu_y += box->height + box->border[BOTTOM].width +
				box->padding[BOTTOM] + box->padding[TOP];
		result &= form_redraw_select_menu(html->visible_select_menu,
				data->x + menu_x, data->y + menu_y,
				data->scale, clip, ctx);
	}

	return result;

}


/* ---- What is at a place on the page: it is painted once more, one dot of it, onto nothing ---------------------------------- */
static nserror none_clip(const struct redraw_context *ctx, const struct rect *r) { return NSERROR_OK; }
static nserror none_arc(const struct redraw_context *ctx, const plot_style_t *s, int x, int y, int r, int a, int b) { return NSERROR_OK; }
static nserror none_disc(const struct redraw_context *ctx, const plot_style_t *s, int x, int y, int r) { return NSERROR_OK; }
static nserror none_rect(const struct redraw_context *ctx, const plot_style_t *s, const struct rect *r) { return NSERROR_OK; }
static nserror none_poly(const struct redraw_context *ctx, const plot_style_t *s, const int *p, unsigned int n) { return NSERROR_OK; }
static nserror none_path(const struct redraw_context *ctx, const plot_style_t *s, const float *p, unsigned int n, const float t[6]) { return NSERROR_OK; }
static nserror none_bitmap(const struct redraw_context *ctx, struct bitmap *b, int x, int y, int w, int h, colour bg, bitmap_flags_t f) { return NSERROR_OK; }
static nserror none_text(const struct redraw_context *ctx, const plot_font_style_t *s, int x, int y, const char *t, size_t n) { return NSERROR_OK; }

/* Exported function documented in html/private.h */
struct box *html_layer_at(const html_content *html, int x, int y)
{
	static const struct plotter_table none = {
		.clip = none_clip, .arc = none_arc, .disc = none_disc, .line = none_rect, .rectangle = none_rect, .polygon = none_poly,
		.path = none_path, .bitmap = none_bitmap, .text = none_text, .option_knockout = false,
	};
	const struct redraw_context ctx = { .interactive = false, .background_images = false, .plot = &none, .priv = NULL };
	const struct rect clip = { .x0 = x, .y0 = y, .x1 = x + 1, .y1 = y + 1 };
	stacking_t page = { .flat = NULL, .over = NULL, .root = html->layout }, *was = stacking;

	if (html->layout == NULL)
		return NULL;
	probe.on = true;
	probe.x = x;
	probe.y = y;
	probe.layer = probe.top = NULL;
	page.flat_end = &page.flat;
	page.context = &page;
	stacking = &page;
	html_redraw_box_now(html, html->layout, 0, 0, &clip, 1.0, 0, &ctx);
	html_redraw_flush(html, &page, &ctx);
	stacking = was;
	probe.on = false;
	return probe.top;
}
