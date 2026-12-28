/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * Copyright 2026 NetSurf Switch port contributors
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
 */

/**
 * \file
 * Inline <svg> elements in HTML documents.
 *
 * The element's subtree is serialised to a standalone SVG document and
 * rendered as a replaced element through the normal SVG image handler,
 * fetched from a data: URL (identical icons share one content).
 *
 * While serialising, currentColor is replaced by the element's computed
 * CSS colour, and <use href="#id"> references to elements elsewhere in
 * the page (icon sprite sheets) are copied into the document's <defs>.
 *
 * Changed for Tropo in 2026: what the page's style sheets say of how it is painted ("fill", "stroke" ..), and of its parts, goes
 * with it, and so does what a var() in it is.
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <dom/dom.h>

#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/content_type.h"
#include "css/utils.h"

#include "html/private.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/object.h"
#include "html/inline_svg.h"

#define SVG_MAX_BYTES (512 * 1024)
#define SVG_MAX_REFS 32

struct svgbuf {
	char *d;
	size_t len, cap;
	bool fail;
};

struct svgser {
	struct svgbuf b;
	dom_document *doc;
	html_content *content;
	const css_computed_style *root;	/* the style of the whole drawing */
	char colour[8];
	char *refs[SVG_MAX_REFS];
	int nrefs;
	int styled;			/* so many of its parts have been looked up in the style sheets */
};

#define SVG_MOST_STYLED 400

static void sb_add(struct svgbuf *b, const char *s, size_t n)
{
	if (b->fail)
		return;
	if (b->len + n + 1 > SVG_MAX_BYTES) {
		b->fail = true;
		return;
	}
	if (b->len + n + 1 > b->cap) {
		size_t cap = b->cap ? b->cap * 2 : 4096;
		char *d;
		while (cap < b->len + n + 1)
			cap *= 2;
		d = realloc(b->d, cap);
		if (d == NULL) {
			b->fail = true;
			return;
		}
		b->d = d;
		b->cap = cap;
	}
	memcpy(b->d + b->len, s, n);
	b->len += n;
	b->d[b->len] = '\0';
}

static void sb_str(struct svgbuf *b, const char *s)
{
	sb_add(b, s, strlen(s));
}

/* A text with what each var() in it is there. To be freed. NULL: there is none, or one is nothing */
static char *fill_in(struct svgser *z, const css_computed_style *style, const char *s, size_t n)
{
	char *out = NULL;

	for (size_t i = 0; i + 4 < n; i++) {
		if (s[i] == 'v' && strncmp(s + i, "var(", 4) == 0) {
			if (css_select_ctx_fill_in(z->content->select_ctx, style, s, n, &out) != CSS_OK)
				return NULL;
			return out;
		}
	}
	return NULL;
}

/** append text with XML escaping and currentColor substitution */
static void sb_escaped(struct svgser *z, const char *s, size_t n, bool attr)
{
	size_t i, start = 0;

	for (i = 0; i < n; i++) {
		const char *rep = NULL;
		size_t skip = 1;

		switch (s[i]) {
		case '&': rep = "&amp;"; break;
		case '<': rep = "&lt;"; break;
		case '>': rep = "&gt;"; break;
		case '"': rep = attr ? "&quot;" : NULL; break;
		case 'c':
		case 'C':
			if (attr && i + 12 <= n &&
			    strncasecmp(s + i, "currentcolor", 12) == 0) {
				rep = z->colour;
				skip = 12;
			}
			break;
		default:
			break;
		}
		if (rep != NULL) {
			sb_add(&z->b, s + start, i - start);
			sb_str(&z->b, rep);
			i += skip - 1;
			start = i + 1;
		}
	}
	sb_add(&z->b, s + start, n - start);
}

/** SVG names are case sensitive; the HTML DOM folds them */
static const char *const svg_case_names[] = {
	/* elements */
	"altGlyph", "altGlyphDef", "altGlyphItem", "animateColor",
	"animateMotion", "animateTransform", "clipPath", "feBlend",
	"feColorMatrix", "feComponentTransfer", "feComposite",
	"feConvolveMatrix", "feDiffuseLighting", "feDisplacementMap",
	"feDistantLight", "feDropShadow", "feFlood", "feFuncA", "feFuncB",
	"feFuncG", "feFuncR", "feGaussianBlur", "feImage", "feMerge",
	"feMergeNode", "feMorphology", "feOffset", "fePointLight",
	"feSpecularLighting", "feSpotLight", "feTile", "feTurbulence",
	"foreignObject", "glyphRef", "linearGradient", "radialGradient",
	"textPath",
	/* attributes */
	"attributeName", "attributeType", "baseFrequency", "baseProfile",
	"calcMode", "clipPathUnits", "diffuseConstant", "edgeMode",
	"filterUnits", "glyphRef", "gradientTransform", "gradientUnits",
	"kernelMatrix", "kernelUnitLength", "keyPoints", "keySplines",
	"keyTimes", "lengthAdjust", "limitingConeAngle", "markerHeight",
	"markerUnits", "markerWidth", "maskContentUnits", "maskUnits",
	"numOctaves", "pathLength", "patternContentUnits",
	"patternTransform", "patternUnits", "pointsAtX", "pointsAtY",
	"pointsAtZ", "preserveAlpha", "preserveAspectRatio",
	"primitiveUnits", "refX", "refY", "repeatCount", "repeatDur",
	"requiredExtensions", "requiredFeatures", "specularConstant",
	"specularExponent", "spreadMethod", "startOffset", "stdDeviation",
	"stitchTiles", "surfaceScale", "systemLanguage", "tableValues",
	"targetX", "targetY", "textLength", "viewBox", "viewTarget",
	"xChannelSelector", "yChannelSelector", "zoomAndPan",
	NULL
};

/**
 * Write a name in its proper SVG case.
 */
static void sb_name(struct svgbuf *b, const char *s, size_t n)
{
	char low[64];
	size_t i;
	int k;

	if (n >= sizeof(low)) {
		sb_add(b, s, n);
		return;
	}
	for (i = 0; i < n; i++)
		low[i] = tolower((unsigned char)s[i]);
	low[n] = '\0';
	for (k = 0; svg_case_names[k] != NULL; k++) {
		if (strlen(svg_case_names[k]) == n &&
		    strcasecmp(svg_case_names[k], low) == 0) {
			sb_str(b, svg_case_names[k]);
			return;
		}
	}
	sb_add(b, low, n);
}

static void note_ref(struct svgser *z, const char *href, size_t n)
{
	int i;

	if (n < 2 || href[0] != '#' || z->nrefs >= SVG_MAX_REFS)
		return;
	for (i = 0; i < z->nrefs; i++) {
		if (strlen(z->refs[i]) == n - 1 &&
				strncmp(z->refs[i], href + 1, n - 1) == 0)
			return;
	}
	z->refs[z->nrefs] = strndup(href + 1, n - 1);
	if (z->refs[z->nrefs] != NULL)
		z->nrefs++;
}

static void ser_node(struct svgser *z, dom_node *n, const css_computed_style *over, bool root, int depth);

static void ser_children(struct svgser *z, dom_node *n, const css_computed_style *style, int depth)
{
	dom_node *c = NULL, *next;

	if (dom_node_get_first_child(n, &c) != DOM_NO_ERR)
		return;
	while (c != NULL && !z->b.fail) {
		ser_node(z, c, style, false, depth + 1);
		if (dom_node_get_next_sibling(c, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(c);
		c = next;
	}
	if (c != NULL)
		dom_node_unref(c);
}

/**
 * How big the drawing is to itself.
 *
 * The box it is drawn in has its size from its style, where its width and height count too (css/hints.c). To itself it is as big as
 * its viewBox, or as that box when it has none. (Changed for Tropo: it was what its width and height say, "1em" and "100%" too.)
 */
static void ser_size(struct svgser *z, dom_node *n)
{
	dom_string *name = NULL, *v = NULL;
	char b[80];
	float w = 0, h = 0;

	if (dom_string_create((const uint8_t *)"viewbox", 7, &name) == DOM_NO_ERR) {
		if (dom_element_get_attribute((dom_element *)n, name, &v) != DOM_NO_ERR || v == NULL) {
			dom_string *exact = NULL;
			if (dom_string_create((const uint8_t *)"viewBox", 7, &exact) == DOM_NO_ERR) {
				if (dom_element_get_attribute((dom_element *)n, exact, &v) != DOM_NO_ERR)
					v = NULL;
				dom_string_unref(exact);
			}
		}
		dom_string_unref(name);
	}
	if (v != NULL) {
		const char *p = dom_string_data(v);
		char *e;
		float q[4] = { 0 };
		for (int k = 0; k < 4; k++) {
			q[k] = strtof(p, &e);
			if (e == p)
				break;
			for (p = e; *p == ' ' || *p == ',' || *p == '\n' || *p == '\t'; p++)
				;
		}
		w = q[2];
		h = q[3];
		dom_string_unref(v);
	}
	if (w > 0 && h > 0)
		snprintf(b, sizeof(b), " width=\"%.3f\" height=\"%.3f\"", (double)w, (double)h);
	else
		snprintf(b, sizeof(b), " width=\"100%%\" height=\"100%%\"");
	sb_str(&z->b, b);
}

/* How the style sheets have a part of it painted: what is new since what it is in */
static void ser_paint(struct svgser *z, const css_computed_style *style, const css_computed_style *over)
{
	static const char *const names[] = { "fill", "stroke", "stroke-width", "stroke-linecap", "stroke-linejoin", "stroke-dasharray",
		"stroke-dashoffset", "stroke-miterlimit", "stroke-opacity", "fill-opacity", "fill-rule", "clip-rule", "stop-color",
		"stop-opacity", "text-anchor" };
	css_select_ctx *const ctx = z->content->select_ctx;

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && css_paints_drawings; i++) {
		char ask[48], *v = NULL, *was = NULL;
		const int n = snprintf(ask, sizeof(ask), "var(--svg-%s)", names[i]);
		if (css_select_ctx_fill_in(ctx, style, ask, n, &v) != CSS_OK || v == NULL)
			continue;
		if (over != NULL)
			css_select_ctx_fill_in(ctx, over, ask, n, &was);
		if (was == NULL || strcmp(was, v) != 0) {
			sb_str(&z->b, names[i]);
			sb_str(&z->b, ":");
			sb_escaped(z, v, strlen(v), true);
			sb_str(&z->b, ";");
		}
		free(v);
		free(was);
	}
	if (over != NULL) {
		css_fixed f = 0;
		char b[32];
		if (css_computed_opacity(style, &f) == CSS_OPACITY_SET && f != INTTOFIX(1)) {
			snprintf(b, sizeof(b), "opacity:%.3f;", (double)FIXTOFLT(f));
			sb_str(&z->b, b);
		}
		if (css_computed_visibility(style) == CSS_VISIBILITY_HIDDEN)
			sb_str(&z->b, "visibility:hidden;");
	}
}

/* What its own style="" says */
static void ser_style(struct svgser *z, dom_node *n, const css_computed_style *style)
{
	dom_string *own = NULL;
	char *v;

	if (dom_element_get_attribute((dom_element *)n, corestring_dom_style, &own) != DOM_NO_ERR || own == NULL)
		return;
	v = fill_in(z, style, dom_string_data(own), dom_string_byte_length(own));
	sb_escaped(z, v ? v : dom_string_data(own), v ? strlen(v) : dom_string_byte_length(own), true);
	free(v);
	dom_string_unref(own);
}

static bool has_attribute(dom_node *n, dom_string *name)
{
	bool yes = false;

	return dom_element_has_attribute((dom_element *)n, name, &yes) == DOM_NO_ERR && yes;
}

static void ser_element(struct svgser *z, dom_node *n, const css_computed_style *over, bool root,
		const char *rename, int depth)
{
	css_select_results *styles = NULL;
	const css_computed_style *style = root ? z->root : over;
	dom_string *name = NULL;
	dom_namednodemap *attrs = NULL;
	uint32_t na = 0, i;
	bool has_xmlns = false;
	const char *tag;
	size_t taglen;

	if (depth > 64 || dom_node_get_node_name(n, &name) != DOM_NO_ERR ||
			name == NULL)
		return;
	tag = rename ? rename : dom_string_data(name);
	taglen = rename ? strlen(rename) : dom_string_byte_length(name);

	/* scripts and foreign content are of no use to the renderer */
	if (strncasecmp(tag, "script", taglen) == 0 && taglen == 6) {
		dom_string_unref(name);
		return;
	}

	/* what the style sheets say of this part */
	if (!root && over != NULL && z->styled < SVG_MOST_STYLED && (css_paints_drawings || has_attribute(n, corestring_dom_class) ||
			has_attribute(n, corestring_dom_style))) {
		z->styled++;
		styles = box_get_style(z->content, over, z->root, n);
		if (styles != NULL && styles->styles[CSS_PSEUDO_ELEMENT_NONE] != NULL) {
			style = styles->styles[CSS_PSEUDO_ELEMENT_NONE];
			if (css_computed_display(style, false) == CSS_DISPLAY_NONE) {
				css_select_results_destroy(styles);
				dom_string_unref(name);
				return;
			}
		}
	}

	sb_str(&z->b, "<");
	sb_name(&z->b, tag, taglen);
	if (root) {
		sb_str(&z->b, " color=\"");
		sb_str(&z->b, z->colour);
		sb_str(&z->b, "\"");
	}
	if (style != NULL && (root || styles != NULL)) {
		sb_str(&z->b, " style=\"");
		ser_paint(z, style, root ? NULL : over);
		ser_style(z, n, style);
		sb_str(&z->b, "\"");
	}

	if (dom_node_get_attributes(n, &attrs) == DOM_NO_ERR && attrs != NULL)
		dom_namednodemap_get_length(attrs, &na);
	if (root)
		ser_size(z, n);
	for (i = 0; i < na; i++) {
		dom_attr *a = NULL;
		dom_string *an = NULL, *av = NULL;

		if (dom_namednodemap_item(attrs, i, (void *)&a) != DOM_NO_ERR ||
				a == NULL)
			continue;
		dom_attr_get_name(a, &an);
		dom_attr_get_value(a, &av);
		if (an != NULL) {
			const char *ad = dom_string_data(an);
			size_t al = dom_string_byte_length(an);

			if (al == 5 && strncmp(ad, "xmlns", 5) == 0)
				has_xmlns = true;
			if (al == 5 && strncasecmp(ad, "style", 5) == 0 && style != NULL && (root || styles != NULL)) {
				/* (ser_style has written it) */
				dom_string_unref(an);
				if (av != NULL)
					dom_string_unref(av);
				dom_node_unref(a);
				continue;
			}
			if (root && ((al == 5 && strncasecmp(ad, "width", 5) == 0) || (al == 6 && strncasecmp(ad, "height", 6) == 0))) {
				/* (ser_size has said how big it is) */
				dom_string_unref(an);
				if (av != NULL)
					dom_string_unref(av);
				dom_node_unref(a);
				continue;
			}
			if (strncasecmp(tag, "use", taglen) == 0 &&
			    taglen == 3 && av != NULL &&
			    ((al == 4 && strncmp(ad, "href", 4) == 0) ||
			     (al == 10 && strncmp(ad, "xlink:href", 10) == 0))) {
				note_ref(z, dom_string_data(av),
						dom_string_byte_length(av));
				/* libsvgtiny reads xlink:href */
				ad = "xlink:href";
				al = 10;
			}
			/* event handlers are dropped */
			if (!(al > 2 && ad[0] == 'o' && ad[1] == 'n')) {
				sb_str(&z->b, " ");
				sb_name(&z->b, ad, al);
				sb_str(&z->b, "=\"");
				if (av != NULL) {
					char *v = style != NULL ? fill_in(z, style, dom_string_data(av), dom_string_byte_length(av)) : NULL;
					sb_escaped(z, v ? v : dom_string_data(av), v ? strlen(v) : dom_string_byte_length(av), true);
					free(v);
				}
				sb_str(&z->b, "\"");
			}
		}
		if (an != NULL)
			dom_string_unref(an);
		if (av != NULL)
			dom_string_unref(av);
		dom_node_unref(a);
	}
	if (attrs != NULL)
		dom_namednodemap_unref(attrs);

	if (root) {
		if (!has_xmlns)
			sb_str(&z->b, " xmlns=\"http://www.w3.org/2000/svg\"");
		sb_str(&z->b, " xmlns:xlink=\"http://www.w3.org/1999/xlink\"");
	}
	sb_str(&z->b, ">");

	ser_children(z, n, style, depth);

	if (root && z->nrefs > 0) {
		/* copy referenced sprites into <defs> */
		int r;
		sb_str(&z->b, "<defs>");
		for (r = 0; r < z->nrefs && !z->b.fail; r++) {
			dom_string *id = NULL;
			dom_element *ref = NULL;
			if (dom_string_create((const uint8_t *)z->refs[r],
					strlen(z->refs[r]), &id) != DOM_NO_ERR)
				continue;
			if (dom_document_get_element_by_id(z->doc, id,
					&ref) == DOM_NO_ERR && ref != NULL) {
				/* only if not already inside this svg */
				dom_node *p = NULL, *cur = dom_node_ref(ref);
				bool inside = false;
				while (cur != NULL) {
					if (cur == n) {
						inside = true;
						dom_node_unref(cur);
						break;
					}
					if (dom_node_get_parent_node(cur, &p) !=
							DOM_NO_ERR)
						p = NULL;
					dom_node_unref(cur);
					cur = p;
				}
				if (!inside)
					ser_node(z, (dom_node *)ref, style, false, 1);
				dom_node_unref(ref);
			}
			dom_string_unref(id);
		}
		sb_str(&z->b, "</defs>");
	}

	sb_str(&z->b, "</");
	sb_name(&z->b, tag, taglen);
	sb_str(&z->b, ">");
	dom_string_unref(name);
	if (styles != NULL)
		css_select_results_destroy(styles);
}

static void ser_node(struct svgser *z, dom_node *n, const css_computed_style *over, bool root, int depth)
{
	dom_node_type type;

	if (dom_node_get_node_type(n, &type) != DOM_NO_ERR)
		return;

	if (type == DOM_ELEMENT_NODE) {
		dom_string *name = NULL;
		const char *rename = NULL;

		/* <symbol> is rendered through <use> as a nested <svg> */
		if (dom_node_get_node_name(n, &name) == DOM_NO_ERR &&
				name != NULL) {
			if (dom_string_byte_length(name) == 6 &&
			    strncasecmp(dom_string_data(name), "symbol",
					6) == 0)
				rename = "svg";
			dom_string_unref(name);
		}
		ser_element(z, n, over, root, rename, depth);
	} else if (type == DOM_TEXT_NODE || type == DOM_CDATA_SECTION_NODE) {
		dom_string *t = NULL;
		if (dom_characterdata_get_data(n, &t) == DOM_NO_ERR &&
				t != NULL) {
			sb_escaped(z, dom_string_data(t),
					dom_string_byte_length(t), false);
			dom_string_unref(t);
		}
	}
}

/* exported interface documented in html/inline_svg.h */
bool html_inline_svg_is_svg(dom_node *n)
{
	dom_string *name = NULL, *ns = NULL;
	bool r = false;

	if (dom_node_get_node_name(n, &name) != DOM_NO_ERR || name == NULL)
		return false;
	if (dom_string_byte_length(name) == 3 &&
			strncasecmp(dom_string_data(name), "svg", 3) == 0) {
		/* must be in the SVG namespace (not an HTML element) */
		if (dom_node_get_namespace(n, &ns) == DOM_NO_ERR &&
				ns != NULL) {
			r = strstr(dom_string_data(ns), "svg") != NULL;
			dom_string_unref(ns);
		}
	}
	dom_string_unref(name);
	return r;
}

static const char b64[] =
	"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* exported interface documented in html/inline_svg.h */
bool html_inline_svg_box(dom_node *n, html_content *content,
		struct box *box, bool *convert_children)
{
	struct svgser z;
	char *url_s, *o;
	size_t i, prefix;
	nsurl *url = NULL;
	css_color colour = 0xff000000;
	bool ok;
	int r;

	*convert_children = false;

	if (box->style != NULL) {
		if (ns_computed_display(box->style, false) == CSS_DISPLAY_NONE)
			return true;
		css_computed_color(box->style, &colour);
	}

	memset(&z, 0, sizeof(z));
	z.doc = content->document;
	z.content = content;
	z.root = box->style;
	snprintf(z.colour, sizeof(z.colour), "#%02x%02x%02x",
			(unsigned)((colour >> 16) & 0xff),
			(unsigned)((colour >> 8) & 0xff),
			(unsigned)(colour & 0xff));

	ser_node(&z, n, NULL, true, 0);
	for (r = 0; r < z.nrefs; r++)
		free(z.refs[r]);
	if (z.b.fail || z.b.d == NULL) {
		free(z.b.d);
		return true;
	}

	/* base64 data: URL */
	prefix = strlen("data:image/svg+xml;base64,");
	url_s = malloc(prefix + ((z.b.len + 2) / 3) * 4 + 1);
	if (url_s == NULL) {
		free(z.b.d);
		return false;
	}
	memcpy(url_s, "data:image/svg+xml;base64,", prefix);
	o = url_s + prefix;
	for (i = 0; i < z.b.len; i += 3) {
		uint32_t v = (uint8_t)z.b.d[i] << 16;
		size_t rem = z.b.len - i;
		if (rem > 1)
			v |= (uint8_t)z.b.d[i + 1] << 8;
		if (rem > 2)
			v |= (uint8_t)z.b.d[i + 2];
		*o++ = b64[(v >> 18) & 63];
		*o++ = b64[(v >> 12) & 63];
		*o++ = rem > 1 ? b64[(v >> 6) & 63] : '=';
		*o++ = rem > 2 ? b64[v & 63] : '=';
	}
	*o = '\0';
	free(z.b.d);

	if (nsurl_create(url_s, &url) != NSERROR_OK) {
		free(url_s);
		return true;
	}
	free(url_s);

	box->flags |= IS_REPLACED;
	ok = html_fetch_object(content, url, box, CONTENT_IMAGE, false);
	nsurl_unref(url);
	return ok;
}
