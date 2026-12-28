/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * Copyright 2007-2008 James Bursa <bursa@users.sourceforge.net>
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
 *
 * Changed for Tropo in 2026: drawings are read and drawn by PlutoSVG, through front/svgdraw.c. It was libsvgtiny, which knows no
 * opacity, no rounded line ends, no style sheets and few gradients.
 */

/**
 * \file
 * Content for image/svg implementation.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "utils/errors.h"
#include "utils/utils.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/content_factory.h"
#include "desktop/bitmap.h"
#include "desktop/gui_internal.h"
#include "netsurf/bitmap.h"
#include "netsurf/browser.h"
#include "netsurf/content.h"
#include "netsurf/plotters.h"

#include "image/svg.h"
#include "svgdraw.h"

typedef struct svg_content {
	struct content base;

	svg_doc_t *doc;
} svg_content;

static float svg_scale(void)
{
	return browser_get_dpi() / 96.f;
}

static nserror svg_create(const content_handler *handler,
		lwc_string *imime_type, const struct http_parameter *params,
		struct llcache_handle *llcache, const char *fallback_charset,
		bool quirks, struct content **c)
{
	svg_content *svg = calloc(1, sizeof(svg_content));
	nserror error;

	if (svg == NULL)
		return NSERROR_NOMEM;
	error = content__init(&svg->base, handler, imime_type, params, llcache, fallback_charset, quirks);
	if (error != NSERROR_OK) {
		free(svg);
		return error;
	}
	*c = (struct content *) svg;
	return NSERROR_OK;
}

static bool svg_convert(struct content *c)
{
	svg_content *svg = (svg_content *) c;
	size_t n;
	const uint8_t *s = content__get_source_data(c, &n);
	float w = 0, h = 0;

	svg->doc = svg_open((const char *) s, n);
	if (svg->doc == NULL) {
		content_broadcast_error(c, NSERROR_SVG_ERROR, NULL);
		return false;
	}
	svg_size(svg->doc, &w, &h);
	c->width = w * svg_scale() + 0.5f;
	c->height = h * svg_scale() + 0.5f;
	if (c->width < 1)
		c->width = 1;
	if (c->height < 1)
		c->height = 1;
	content_set_ready(c);
	content_set_done(c);
	content_set_status(c, "");
	return true;
}

static bool svg_redraw(struct content *c, struct content_redraw_data *data, const struct rect *clip, const struct redraw_context *ctx)
{
	svg_content *svg = (svg_content *) c;
	void *tile;
	uint32_t *px;
	bitmap_flags_t flags = BITMAPF_NONE;

	if (svg->doc == NULL || data->width <= 0 || data->height <= 0)
		return true;
	if (!data->repeat_x && !data->repeat_y) {
		svg_draw(svg->doc, data->x, data->y, data->width, data->height, svg_scale());
		return true;
	}

	/* one that is repeated is drawn once, and then copied */
	px = svg_pixels(svg->doc, 0, 0, data->width, data->height, svg_scale(), 0, 0, data->width, data->height);
	tile = px != NULL ? guit->bitmap->create(data->width, data->height, BITMAP_CLEAR) : NULL;
	if (tile == NULL) {
		free(px);
		return true;
	}
	for (int y = 0; y < data->height; y++)
		memcpy(guit->bitmap->get_buffer(tile) + guit->bitmap->get_rowstride(tile) * y, px + data->width * y, data->width * 4);
	free(px);
	if (data->repeat_x)
		flags |= BITMAPF_REPEAT_X;
	if (data->repeat_y)
		flags |= BITMAPF_REPEAT_Y;
	ctx->plot->bitmap(ctx, tile, data->x, data->y, data->width, data->height, data->background_colour, flags);
	guit->bitmap->destroy(tile);
	return true;
}

static void svg_destroy(struct content *c)
{
	svg_content *svg = (svg_content *) c;

	svg_close(svg->doc);
	svg->doc = NULL;
}

static nserror svg_clone(const struct content *old, struct content **newc)
{
	svg_content *svg = calloc(1, sizeof(svg_content));
	nserror error;

	if (svg == NULL)
		return NSERROR_NOMEM;
	error = content__clone(old, &svg->base);
	if (error != NSERROR_OK) {
		content_destroy(&svg->base);
		return error;
	}
	if ((old->status == CONTENT_STATUS_READY || old->status == CONTENT_STATUS_DONE) && !svg_convert(&svg->base)) {
		content_destroy(&svg->base);
		return NSERROR_CLONE_FAILED;
	}
	*newc = (struct content *) svg;
	return NSERROR_OK;
}

static content_type svg_content_type(void)
{
	return CONTENT_IMAGE;
}

static const content_handler svg_content_handler = {
	.create = svg_create,
	.data_complete = svg_convert,
	.destroy = svg_destroy,
	.redraw = svg_redraw,
	.clone = svg_clone,
	.type = svg_content_type,
	.no_share = false,
};

static const char *svg_types[] = {
	"image/svg",
	"image/svg+xml"
};

CONTENT_FACTORY_REGISTER_TYPES(svg, svg_types, svg_content_handler);
