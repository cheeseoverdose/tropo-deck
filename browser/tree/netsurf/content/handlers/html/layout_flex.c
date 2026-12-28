/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * Copyright 2022 Michael Drake <tlsa@netsurf-browser.org>
 * Changed for Tropo in 2026: written again, step by step after chapter 9 of the standard ("CSS Flexible Box Layout Module Level 1").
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
 * HTML layout implementation: display: flex.
 *
 * A flex box puts what is in it side by side, or one under the other, in one line or more, and shares out the room that is left.
 * Along a line is "main" here, and across it "cross": in a row main is the width, in a column the height.
 */

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "utils/log.h"
#include "utils/talloc.h"
#include "utils/utils.h"
#include "netsurf/inttypes.h"
#include "netsurf/content.h"
#include "content/content_protected.h"
#include "content/handlers/css/utils.h"
#include "content/handlers/css/css_fx.h"

#include "html/html.h"
#include "html/private.h"
#include "html/box.h"
#include "html/box_inspect.h"
#include "html/form_internal.h"
#include "html/layout_internal.h"

/* ---- One item of a flex or grid box ------------------------------------------------------------------------------------------
 *
 * Every item is laid out for its height at some width, and then again for good, often stretched to the height of its neighbors.
 * Boxes like these are often ten and more deep in one another, and twice at every depth would soon be thousands of times. So what
 * is known of an item is kept, and it is laid out again only when that would change something.
 */
struct box_laid {
	unsigned int pass;		/* the layout of the page that all this belongs to */
	int width, height;		/* how it was laid out last (height AUTO: as its content has it). -1: it wasn't yet */
	int came;			/* the height that it got then */
	int free_width, free_height;	/* the height that its content gives it at that width. -1: not known */
};

static struct box_laid *laid_of(const html_content *content, struct box *b)
{
	if (b->rare->laid == NULL)
		BOX_SET(b, laid, talloc_zero(b, struct box_laid));
	if (b->rare->laid != NULL && b->rare->laid->pass != content->layout_pass) {
		b->rare->laid->pass = content->layout_pass;
		b->rare->laid->width = -1;
		b->rare->laid->free_width = -1;
	}
	return b->rare->laid;
}

static bool item_run(html_content *content, struct box *b, int width, int height)
{
	struct box_laid *l;
	bool ok;

	b->width = width;
	b->height = height;
	b->flags &= ~(GIVEN_HEIGHT | ASKED_HEIGHT);
	if (height != AUTO)
		b->flags |= GIVEN_HEIGHT;
	switch (b->type) {
	case BOX_TABLE:
		b->height = AUTO;
		BOX_SET(b, float_container, b->parent);
		ok = layout_table(b, width + lh__delta_outer_width(b), content);
		BOX_SET(b, float_container, NULL);
		break;
	case BOX_FLEX:
		ok = layout_flex(b, width, content);
		break;
	default:
		ok = layout_block_context(b, -1, content);
		break;
	}
	b->flags &= ~GIVEN_HEIGHT;
	if (b->height == AUTO)
		b->height = 0;
	l = laid_of(content, b);
	if (l != NULL) {
		l->width = ok ? width : -1;
		l->height = height;
		l->came = b->height;
		if (ok && height == AUTO) {
			l->free_width = width;
			l->free_height = b->height;
		}
	}
	return ok;
}

/* Documented in layout_internal.h */
bool layout_item_measure(html_content *content, struct box *b, int width, int *height)
{
	const struct box_laid *l = laid_of(content, b);

	if (width < 0)
		width = 0;
	if (l != NULL && l->free_width == width) {
		*height = l->free_height;
		return true;
	}
	if (!item_run(content, b, width, AUTO))
		return false;
	*height = b->height;
	return true;
}

/* Documented in layout_internal.h */
bool layout_item_final(html_content *content, struct box *b, int width, int height)
{
	struct box_laid *l = laid_of(content, b);

	if (width < 0)
		width = 0;
	if (height < 0 && height != AUTO)
		height = 0;
	if (b->type == BOX_TABLE)
		height = AUTO;
	if (l == NULL || l->width != width)
		return item_run(content, b, width, height);
	if (l->height != height) {
		if (b->flags & ASKED_HEIGHT)
			return item_run(content, b, width, height);
		if (height == AUTO ? l->free_width != width || l->free_height != l->came : l->came != height) {
			/* (where things are in a plain block has nothing to do with how tall it is) */
			if (b->type != BOX_BLOCK || height == AUTO || b->rare->gadget != NULL || b->rare->object != NULL || b->rare->iframe != NULL ||
					box_has_intrinsic(b))
				return item_run(content, b, width, height);
			l->came = height;
		}
		l->height = height;
	}
	b->width = width;
	b->height = l->came;
	return true;
}

/* Documented in layout_internal.h */
void layout_gaps(const struct box *b, const css_unit_ctx *u, int width, int height, int *column, int *row)
{
	css_fixed v = 0;
	css_unit unit = CSS_UNIT_PX;
	const char *t;
	float f = 0;

	if (column != NULL) {
		*column = 0;
		if (css_computed_column_gap(b->style, &v, &unit) == CSS_COLUMN_GAP_SET)
			*column = css_unit_is_part(unit) ? css_unit_part2device_px(v, unit, width, u) :
					FIXTOINT(css_unit_len2device_px(b->style, u, v, unit));
		if (*column < 0)
			*column = 0;
	}
	if (row != NULL) {
		*row = 0;
		t = cssfx_raw(b->style, CSS_PROP_ROW_GAP);
		if (t != NULL && strncasecmp(t, "normal", 6) != 0 && cssfx_length(&t, b->style, u, height == AUTO ? 0 : height, &f) && f > 0)
			*row = (int) f;
	}
}

/* ---- The box and its lines ---------------------------------------------------------------------------------------------------- */

struct flex_item {
	struct box *box;
	int order;
	bool out;			/* placed on its own (position: absolute): the others don't see it */
	bool picture;			/* it has a size and a shape of its own */
	bool least_open;		/* its least main size is its content's, and not worked out yet */
	bool frozen;
	signed char off;		/* 1: held up to its least size, -1: held down to its most */
	enum css_align_self_e align;
	float grow, shrink;
	int around_main, around_cross;	/* its margins, borders and padding */
	int given_main, given_cross;	/* the sizes that its style gives it, or AUTO */
	int base;			/* the size that it starts from */
	int main, cross;
	int least_main, most_main, least_cross, most_cross;	/* (most -1: as much as you like) */
	int up;				/* how far its baseline is from its top, with its margin */
	float share;
};

struct flex_line {
	int first, n;			/* its items */
	int in;				/* so many of them take room */
	int main, cross;
	int pos;
	int up;				/* how far its baseline is from its top */
};

struct flex_ctx {
	html_content *content;
	const css_unit_ctx *u;
	struct box *flex;
	bool row, wrap;
	bool back;			/* the items go from the end to the beginning */
	bool up;			/* ... and so do the lines */
	int main, cross;		/* the room in it. AUTO: as much as they need */
	int gap_main, gap_cross;
	struct flex_item *item;
	int items;
	struct flex_line *line;
	int lines;
};

static inline int within(int v, int least, int most)
{
	if (most >= 0 && v > most)
		v = most;
	return v < least ? least : v;
}

static inline enum box_side side(bool x, bool end)
{
	return x ? (end ? RIGHT : LEFT) : (end ? BOTTOM : TOP);
}

/* How big a style's length is. AUTO: so much of something that isn't known */
static int length(const struct flex_ctx *c, const struct box *b, css_fixed value, css_unit unit, int of)
{
	if (!css_unit_is_part(unit))
		return FIXTOINT(css_unit_len2device_px(b->style, c->u, value, unit));
	return of == AUTO ? AUTO : css_unit_part2device_px(value, unit, of, c->u);
}

/* 9.2: what each item starts from, and between which sizes it has to stay */
static bool item_start(const struct flex_ctx *c, struct flex_item *it)
{
	struct box *b = it->box;
	const int inner = c->flex->width;
	int w, h, least_w, most_w, least_h, most_h, own_least, own_most, basis = AUTO;
	css_fixed v = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type;
	bool least_auto, seen;

	layout_find_dimensions(c->u, inner, -1, b, b->style, &w, &h, &most_w, &least_w, &most_h, &least_h, b->margin, b->padding,
			b);
	it->picture = ((b->rare->object != NULL && content_get_type(b->rare->object) != CONTENT_HTML) || box_has_intrinsic(b)) &&
			!(b->flags & REPLACE_DIM);
	it->align = lh__box_align_self(c->flex, b);
	if (it->align == CSS_ALIGN_SELF_AUTO)
		it->align = CSS_ALIGN_SELF_STRETCH;
	it->around_main = c->row ? lh__delta_outer_width(b) : lh__delta_outer_height(b);
	it->around_cross = c->row ? lh__delta_outer_height(b) : lh__delta_outer_width(b);

	/* a column's items are as wide as it is, or as they need */
	if (!c->row && w == AUTO && it->align == CSS_ALIGN_SELF_STRETCH && b->margin[LEFT] != AUTO && b->margin[RIGHT] != AUTO)
		w = within(max(inner - it->around_cross, 0), least_w, most_w);
	if (it->picture) {
		const int style_h = h;
		layout_get_object_dimensions(b, &w, &h, least_w, most_w, least_h, most_h);
		own_least = own_most = w;
		if (!c->row)
			it->given_main = style_h;
	} else {
		own_least = max(b->min_width - lh__delta_outer_width(b), 0);
		own_most = max(b->max_width - lh__delta_outer_width(b), 0);
		if (b->min_width == UNKNOWN_MAX_WIDTH || b->max_width == UNKNOWN_MAX_WIDTH)
			own_least = 0, own_most = inner;
	}
	if (!c->row && w == AUTO)
		w = min(max(own_least, inner - it->around_cross), own_most);
	if (!c->row)
		w = within(w, least_w, most_w);

	it->given_main = c->row ? w : h;
	it->given_cross = c->row ? h : w;
	it->least_main = c->row ? least_w : least_h;
	it->most_main = c->row ? most_w : most_h;
	it->least_cross = c->row ? least_h : least_w;
	it->most_cross = c->row ? most_h : most_w;

	/* the size that it starts from: flex-basis, or its width or height, or what its content takes */
	type = css_computed_flex_basis(b->style, &v, &unit);
	if (type == CSS_FLEX_BASIS_SET) {
		basis = length(c, b, v, unit, c->main);
		if (basis != AUTO)
			layout_handle_box_sizing(c->u, b, inner, c->row, &basis);
	} else if (type == CSS_FLEX_BASIS_AUTO) {
		basis = it->given_main;
	}
	if (basis == AUTO) {
		if (c->row)
			basis = own_most;
		else if (it->picture)
			basis = h;
		else if (!layout_item_measure(c->content, b, w, &basis))
			return false;
	}
	it->base = max(basis, 0);

	/* and its least: when nothing is said of it, what its content needs, but no more than it is told to be */
	type = c->row ? css_computed_min_width(b->style, &v, &unit) : css_computed_min_height(b->style, &v, &unit);
	least_auto = c->row ? type != CSS_MIN_WIDTH_SET : type != CSS_MIN_HEIGHT_SET;
	/* (a button is never less than its text; it is our own style sheet that cuts off what is over it) */
	seen = (css_computed_overflow_x(b->style) == CSS_OVERFLOW_VISIBLE && css_computed_overflow_y(b->style) == CSS_OVERFLOW_VISIBLE) ||
			b->rare->gadget != NULL;
	if (least_auto && seen) {
		if (c->row || it->picture) {
			int least = c->row ? own_least : h;
			if (it->given_main != AUTO)
				least = min(least, it->given_main);
			if (it->most_main >= 0)
				least = min(least, it->most_main);
			it->least_main = max(least, 0);
		} else {
			it->least_open = true;
			if (it->base < 1 || it->shrink <= 0) {
				/* (it has to be known now) */
				int least;
				if (it->shrink <= 0 && it->given_main != AUTO && it->base >= it->given_main) {
					least = 0;
				} else if (!layout_item_measure(c->content, b, w, &least)) {
					return false;
				}
				if (it->given_main != AUTO)
					least = min(least, it->given_main);
				if (it->most_main >= 0)
					least = min(least, it->most_main);
				it->least_main = max(least, 0);
				it->least_open = false;
			}
		}
	}
	it->main = within(it->base, it->least_main, it->most_main);
	return true;
}

/* The least size of an item of a column, when it is asked to be smaller than it would like */
static bool item_least(const struct flex_ctx *c, struct flex_item *it)
{
	int least;

	if (!it->least_open)
		return true;
	it->least_open = false;
	if (!layout_item_measure(c->content, it->box, it->given_cross, &least))
		return false;
	if (it->given_main != AUTO)
		least = min(least, it->given_main);
	if (it->most_main >= 0)
		least = min(least, it->most_main);
	it->least_main = max(least, 0);
	return true;
}

/* 9.3: which items go in which line */
static bool lines_make(struct flex_ctx *c, int room)
{
	struct flex_line *l = NULL;
	int used = 0;

	c->line = calloc(c->wrap ? c->items : 1, sizeof(*c->line));
	if (c->line == NULL)
		return false;
	for (int i = 0; i < c->items; i++) {
		struct flex_item *it = &c->item[i];
		const int outer = it->out ? 0 : max(it->main + it->around_main, 0);
		if (l == NULL || (c->wrap && !it->out && l->in > 0 && room != AUTO && used + c->gap_main + outer > room)) {
			l = &c->line[c->lines++];
			l->first = i;
			used = 0;
		}
		l->n++;
		if (it->out)
			continue;
		used += outer + (l->in > 0 ? c->gap_main : 0);
		l->in++;
		l->main = used;
	}
	return true;
}

/* 9.7: the room of a line shared out among its items */
static bool line_share(const struct flex_ctx *c, struct flex_line *l, int room)
{
	struct flex_item *const first = &c->item[l->first], *const end = first + l->n;
	const bool grow = l->main < room;
	const int gaps = l->in > 1 ? (l->in - 1) * c->gap_main : 0;
	int open = 0, left = room - gaps, start;

	if (l->main == room)
		return true;
	for (struct flex_item *it = first; it != end; it++) {
		it->frozen = it->out || (grow ? it->grow <= 0 || it->base > it->main : it->shrink <= 0 || it->base < it->main);
		if (it->out)
			continue;
		left -= it->around_main + (it->frozen ? it->main : it->base);
		if (!it->frozen)
			open++;
	}
	start = left;
	while (open > 0) {
		float sum = 0, scaled = 0, give, off = 0;
		left = room - gaps;
		for (struct flex_item *it = first; it != end; it++) {
			if (it->out)
				continue;
			left -= it->around_main + (it->frozen ? it->main : it->base);
			if (it->frozen)
				continue;
			sum += grow ? it->grow : it->shrink;
			scaled += it->shrink * it->base;
		}
		give = left;
		if (sum < 1 && (grow ? start * sum < give : start * sum > give))
			give = start * sum;
		for (struct flex_item *it = first; it != end; it++) {
			float want;
			if (it->frozen)
				continue;
			if (grow)
				want = it->base + (give > 0 ? give * it->grow / sum : 0);
			else
				want = it->base + (give < 0 && scaled > 0 ? give * (it->shrink * it->base) / scaled : 0);
			it->off = 0;
			it->share = want;
			if (!grow && !item_least(c, it))
				return false;
			if (it->most_main >= 0 && it->share > it->most_main) {
				it->share = it->most_main;
				it->off = -1;
			}
			if (it->share < it->least_main) {
				it->share = it->least_main;
				it->off = 1;
			}
			off += it->share - want;
		}
		for (struct flex_item *it = first; it != end; it++) {
			if (it->frozen || (off > 0.01f && it->off != 1) || (off < -0.01f && it->off != -1))
				continue;
			it->frozen = true;
			it->main = (int) it->share;
			open--;
		}
	}
	/* (what the halves of a pixel come to goes to those that share, one each) */
	left = room - gaps;
	for (struct flex_item *it = first; it != end; it++)
		if (!it->out)
			left -= it->around_main + it->main;
	for (struct flex_item *it = first; it != end && left > 0 && left < l->n; it++) {
		if (!it->out && it->share > it->main && it->share < it->main + 1) {
			it->main++;
			left--;
		}
	}
	return true;
}

/* 9.4: how big each item is across, and with them the line */
static bool line_cross(const struct flex_ctx *c, struct flex_line *l)
{
	struct flex_item *const first = &c->item[l->first], *const end = first + l->n;
	int down = 0;

	for (struct flex_item *it = first; it != end; it++) {
		struct box *b = it->box;
		int outer;
		if (it->out)
			continue;
		if (!c->row) {
			it->cross = it->given_cross;
		} else if (it->picture) {
			int w = it->main, h = AUTO;
			css_fixed v = 0;
			css_unit unit = CSS_UNIT_PX;
			if (css_computed_height(b->style, &v, &unit) == CSS_HEIGHT_SET)
				h = it->given_cross;
			layout_get_object_dimensions(b, &w, &h, -1, -1, -1, -1);
			it->cross = within(h, it->least_cross, it->most_cross);
		} else if (it->given_cross != AUTO) {
			it->cross = within(it->given_cross, it->least_cross, it->most_cross);
		} else {
			if (!layout_item_measure(c->content, b, it->main, &it->cross))
				return false;
			it->cross = within(it->cross, it->least_cross, it->most_cross);
		}
		outer = it->cross + it->around_cross;
		if (c->row && it->align == CSS_ALIGN_SELF_BASELINE && b->margin[TOP] != AUTO && b->margin[BOTTOM] != AUTO) {
			int y;
			if (it->given_cross != AUTO && !it->picture && !layout_item_final(c->content, b, it->main, it->cross))
				return false;
			it->up = layout_box_baseline(c->u, b, false, &y) ? b->margin[TOP] + b->border[TOP].width + y : outer - b->margin[BOTTOM];
			l->up = max(l->up, it->up);
			down = max(down, outer - it->up);
		} else {
			l->cross = max(l->cross, outer);
		}
	}
	l->cross = max(l->cross, l->up + down);
	return true;
}

/* Every item to its place along the line (9.5), and across it (9.6) */
static bool line_place(const struct flex_ctx *c, const struct flex_line *l)
{
	struct flex_item *const first = &c->item[l->first], *const end = first + l->n;
	const int pad_main = c->flex->padding[side(c->row, false)], pad_cross = c->flex->padding[side(!c->row, false)];
	const enum box_side before = side(c->row, false), after = side(c->row, true), over = side(!c->row, false), under = side(!c->row, true);
	int left = c->main - (l->in > 1 ? (l->in - 1) * c->gap_main : 0), autos = 0, pos = 0, extra = 0, nth = 0;

	for (const struct flex_item *it = first; it != end; it++) {
		if (it->out)
			continue;
		left -= it->main + it->around_main;
		autos += (it->box->margin[before] == AUTO) + (it->box->margin[after] == AUTO);
	}
	if (autos == 0 || left <= 0) {
		switch (css_computed_justify_content(c->flex->style)) {
		case CSS_JUSTIFY_CONTENT_FLEX_END:
			pos = left;
			break;
		case CSS_JUSTIFY_CONTENT_CENTER:
			pos = left / 2;
			break;
		case CSS_JUSTIFY_CONTENT_SPACE_BETWEEN:
			if (left > 0 && l->in > 1)
				extra = left / (l->in - 1);
			break;
		case CSS_JUSTIFY_CONTENT_SPACE_AROUND:
			if (left > 0 && l->in > 0) {
				extra = left / l->in;
				pos = extra / 2;
			}
			break;
		case CSS_JUSTIFY_CONTENT_SPACE_EVENLY:
			if (left > 0)
				pos = extra = left / (l->in + 1);
			break;
		default:
			break;
		}
		autos = 0;
	}

	for (struct flex_item *it = first; it != end; it++) {
		struct box *b = it->box;
		enum css_align_self_e align = it->align;
		const bool free_over = !it->out && b->margin[over] == AUTO, free_under = !it->out && b->margin[under] == AUTO;
		int room, at, x;

		if (it->out)
			continue;

		/* its size across, now that the line's is known, and what is in it for good */
		if (align == CSS_ALIGN_SELF_STRETCH && !free_over && !free_under) {
			css_fixed v = 0;
			css_unit unit = CSS_UNIT_PX;
			if (c->row ? css_computed_height(b->style, &v, &unit) == CSS_HEIGHT_AUTO || it->given_cross == AUTO :
					css_computed_width(b->style, &v, &unit) == CSS_WIDTH_AUTO)
				it->cross = within(max(l->cross - it->around_cross, 0), it->least_cross, it->most_cross);
		}
		if (!layout_item_final(c->content, b, c->row ? it->main : it->cross, c->row ? it->cross : it->main))
			return false;

		/* along the line */
		if (autos > 0 && b->margin[before] == AUTO)
			pos += left / autos;
		x = pos + lh__non_auto_margin(b, before) + b->border[before].width;
		if (c->back)
			x = c->main - (pos + it->main + it->around_main) + lh__non_auto_margin(b, before) + b->border[before].width;
		*(c->row ? &b->x : &b->y) = pad_main + x;
		pos += it->main + it->around_main;
		if (autos > 0 && b->margin[after] == AUTO)
			pos += left / autos;
		pos += c->gap_main + extra;
		if (++nth == l->in - 1 && extra > 0 && css_computed_justify_content(c->flex->style) == CSS_JUSTIFY_CONTENT_SPACE_BETWEEN)
			pos += left - extra * (l->in - 1);	/* (the last one is right at the end) */

		/* and across it */
		room = l->cross - it->cross - it->around_cross;
		at = 0;
		if (free_over || free_under) {
			if (room > 0)
				at = free_over && free_under ? room / 2 : free_over ? room : 0;
		} else if (align == CSS_ALIGN_SELF_CENTER) {
			at = room / 2;
		} else if (align == CSS_ALIGN_SELF_BASELINE && c->row) {
			at = l->up - it->up;
		} else if ((align == CSS_ALIGN_SELF_FLEX_END) != c->up) {
			at = room;
		}
		*(c->row ? &b->y : &b->x) = pad_cross + l->pos + at + lh__non_auto_margin(b, over) + b->border[over].width;
	}
	return true;
}

/* One that is placed on its own: where it would be if it were the only one here. It has its size only later */
static bool item_out(const struct flex_ctx *c, struct box *b)
{
	const enum css_justify_content_e justify = css_computed_justify_content(c->flex->style);
	const enum css_align_self_e align = lh__box_align_self(c->flex, b);
	const int pad_main = c->flex->padding[side(c->row, false)], pad_cross = c->flex->padding[side(!c->row, false)];
	bool center_main = justify == CSS_JUSTIFY_CONTENT_CENTER || justify == CSS_JUSTIFY_CONTENT_SPACE_AROUND ||
			justify == CSS_JUSTIFY_CONTENT_SPACE_EVENLY;
	bool end_main = (justify == CSS_JUSTIFY_CONTENT_FLEX_END) != c->back;
	bool center_cross = align == CSS_ALIGN_SELF_CENTER, end_cross = (align == CSS_ALIGN_SELF_FLEX_END) != c->up;
	int w, h, least_w, most_w, least_h, most_h, main = 0, cross = 0, at_main = 0, at_cross = 0;

	if (center_main || end_main || center_cross || end_cross) {
		BOX_SET(b, float_container, c->flex);
		layout_find_dimensions(c->u, c->flex->width, -1, b, b->style, &w, &h, &most_w, &least_w, &most_h, &least_h, b->margin,
				b->padding, b);
		BOX_SET(b, float_container, NULL);
		if (((b->rare->object != NULL && content_get_type(b->rare->object) != CONTENT_HTML) || box_has_intrinsic(b)) && !(b->flags & REPLACE_DIM))
			layout_get_object_dimensions(b, &w, &h, least_w, most_w, least_h, most_h);
		if (w == AUTO)
			w = min(max(b->min_width, c->flex->width), b->max_width) - lh__delta_outer_width(b);
		w = within(max(w, 0), least_w, most_w);
		if (h == AUTO && !layout_item_measure(c->content, b, w, &h))
			return false;
		h = within(h, least_h, most_h);
		main = c->row ? w + lh__delta_outer_width(b) : h + lh__delta_outer_height(b);
		cross = c->row ? h + lh__delta_outer_height(b) : w + lh__delta_outer_width(b);
		if (center_main)
			at_main = (c->main - main) / 2;
		else if (end_main)
			at_main = c->main - main;
		if (center_cross)
			at_cross = (c->cross - cross) / 2;
		else if (end_cross)
			at_cross = c->cross - cross;
	}
	*(c->row ? &b->x : &b->y) = pad_main + at_main;
	*(c->row ? &b->y : &b->x) = pad_cross + at_cross;
	return true;
}

/* Documented in layout_internal.h */
bool layout_flex(struct box *flex, int available_width, html_content *content)
{
	struct flex_ctx c = { .content = content, .u = &content->unit_len_ctx, .flex = flex };
	int least_h, most_h, need, free_cross, at = 0, between = 0, i;
	const css_computed_style *style = flex->style;
	bool ok = false;

	if (layout_grid_is_grid(flex))
		return layout_grid(flex, available_width, content);

	layout_find_dimensions(c.u, flex->width, -1, flex, style, NULL, NULL, NULL, NULL, &most_h, &least_h, NULL, NULL, NULL);
	if (flex->height != AUTO)
		flex->height = within(flex->height, least_h, most_h);
	c.row = lh__flex_main_is_horizontal(flex);
	c.back = lh__flex_direction_reversed(flex);
	if (c.row && css_computed_direction(style) == CSS_DIRECTION_RTL)
		c.back = !c.back;
	c.wrap = css_computed_flex_wrap(style) != CSS_FLEX_WRAP_NOWRAP;
	c.up = css_computed_flex_wrap(style) == CSS_FLEX_WRAP_WRAP_REVERSE;
	c.main = c.row ? flex->width : flex->height;
	c.cross = c.row ? flex->height : flex->width;
	layout_gaps(flex, c.u, flex->width, flex->height, c.row ? &c.gap_main : &c.gap_cross, c.row ? &c.gap_cross : &c.gap_main);

	for (struct box *b = flex->children; b != NULL; b = b->next)
		c.items++;
	if (c.items == 0) {
		if (flex->height == AUTO)
			flex->height = within(0, least_h, most_h);
		return true;
	}
	c.item = calloc(c.items, sizeof(*c.item));
	if (c.item == NULL)
		return false;

	i = 0;
	for (struct box *b = flex->children; b != NULL; b = b->next) {
		struct flex_item it = { .box = b, .out = lh__box_is_absolute(b) };
		int32_t order = 0;
		css_fixed f = 0;
		int k;
		if (css_computed_order(b->style, &order) == CSS_ORDER_SET)
			it.order = order;
		css_computed_flex_grow(b->style, &f);
		it.grow = FIXTOFLT(f);
		f = 0;
		css_computed_flex_shrink(b->style, &f);
		it.shrink = FIXTOFLT(f);
		BOX_SET(b, float_container, NULL);
		for (k = i++; k > 0 && c.item[k - 1].order > it.order; k--)
			c.item[k] = c.item[k - 1];
		c.item[k] = it;
	}
	for (i = 0; i < c.items; i++)
		if (!c.item[i].out && !item_start(&c, &c.item[i]))
			goto done;

	/* along: as much as there is, or what they need when nothing is said */
	if (!lines_make(&c, c.main != AUTO ? c.main : most_h >= 0 ? most_h : AUTO))
		goto done;
	if (c.main == AUTO) {
		for (i = 0, need = 0; i < c.lines; i++)
			need = max(need, c.line[i].main);
		c.main = within(need, least_h, most_h);
	}
	for (i = 0, need = 0; i < c.lines; i++) {
		if (!line_share(&c, &c.line[i], c.main) || !line_cross(&c, &c.line[i]))
			goto done;
		need += c.line[i].cross + (i > 0 ? c.gap_cross : 0);
	}

	/* across: the same, and a single line takes all of it */
	if (c.cross == AUTO)
		c.cross = within(need, least_h, most_h);
	free_cross = c.cross - need;
	if (!c.wrap) {
		c.line[0].cross = c.cross;
		free_cross = 0;
	}
	if (free_cross != 0) {
		switch (css_computed_align_content(style)) {
		case CSS_ALIGN_CONTENT_FLEX_START:
			break;
		case CSS_ALIGN_CONTENT_FLEX_END:
			at = free_cross;
			break;
		case CSS_ALIGN_CONTENT_CENTER:
			at = free_cross / 2;
			break;
		case CSS_ALIGN_CONTENT_SPACE_BETWEEN:
			if (free_cross > 0 && c.lines > 1)
				between = free_cross / (c.lines - 1);
			break;
		case CSS_ALIGN_CONTENT_SPACE_AROUND:
			if (free_cross > 0) {
				between = free_cross / c.lines;
				at = between / 2;
			}
			break;
		case CSS_ALIGN_CONTENT_SPACE_EVENLY:
			if (free_cross > 0)
				at = between = free_cross / (c.lines + 1);
			break;
		default:
			for (i = 0; i < c.lines && free_cross > 0; i++)
				c.line[i].cross += free_cross / c.lines;
			break;
		}
	}
	for (i = 0; i < c.lines; i++) {
		struct flex_line *l = &c.line[i];
		l->pos = c.up ? c.cross - at - l->cross : at;
		at += l->cross + c.gap_cross + between;
		if (!line_place(&c, l))
			goto done;
	}
	flex->height = c.row ? c.cross : c.main;
	for (i = 0; i < c.items; i++)
		if (c.item[i].out && !item_out(&c, c.item[i].box))
			goto done;
	ok = true;
done:
	free(c.line);
	free(c.item);
	return ok;
}
