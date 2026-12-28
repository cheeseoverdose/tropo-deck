/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * Copyright 2003 James Bursa <bursa@users.sourceforge.net>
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
 * HTML layout private interface.
 */

#ifndef NETSURF_HTML_LAYOUT_INTERNAL_H
#define NETSURF_HTML_LAYOUT_INTERNAL_H

#define AUTO INT_MIN

/**
 * Layout a block formatting context.
 *
 * \param  block            BLOCK, INLINE_BLOCK, or TABLE_CELL to layout
 * \param  viewport_height  Height of viewport in pixels or -ve if unknown
 * \param  content          Memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 *
 * This function carries out layout of a block and its children, as described
 * in CSS 2.1 9.4.1.
 */
bool layout_block_context(
		struct box *block,
		int viewport_height,
		html_content *content);

/**
 * Layout a table.
 *
 * \param  table            table to layout
 * \param  available_width  width of containing block
 * \param  content          memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
bool layout_table(
		struct box *table,
		int available_width,
		html_content *content);

/**
 * Layout a flex container.
 *
 * \param[in] flex             table to layout
 * \param[in] available_width  width of containing block
 * \param[in] content          memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
bool layout_flex(
		struct box *flex,
		int available_width,
		html_content *content);

/**
 * The height that the content of an item of a flex or grid box gives it at a width.
 *
 * Its margins, borders and padding have to be known.
 *
 * \param[in]  content  the page
 * \param[in]  b        the item
 * \param[in]  width    the width inside its padding
 * \param[out] height   the height inside its padding
 * \return true on success
 */
bool layout_item_measure(html_content *content, struct box *b, int width, int *height);

/**
 * Lay an item of a flex or grid box out for good, unless it is already so.
 *
 * \param[in] height  its height inside its padding, or AUTO: as its content has it
 */
bool layout_item_final(html_content *content, struct box *b, int width, int height);

/**
 * How wide an item of a flex or grid box makes that, with its margins.
 *
 * Its own min_width and max_width are what its content needs. Here a width that it is given counts too.
 */
void layout_minmax_item(struct box *b, const html_content *content, int *min, int *max);

/**
 * The gaps between what is in a flex or grid box.
 *
 * \param[in] height  its height, or AUTO
 */
void layout_gaps(const struct box *b, const css_unit_ctx *unit_len_ctx, int width, int height, int *column, int *row);

/**
 * How far down in a box its first baseline is, or its last, from the edge of its padding.
 *
 * \return false if it has none
 */
bool layout_box_baseline(const css_unit_ctx *unit_len_ctx, const struct box *b, bool last, int *y);

/**
 * The size of a picture, from what is given of it (AUTO: nothing) and its own.
 */
void layout_get_object_dimensions(struct box *box, int *width, int *height, int min_width, int max_width, int min_height,
		int max_height);

/**
 * Is a (flex container type) box actually a grid container?
 */
bool layout_grid_is_grid(const struct box *b);

/**
 * Lay out a grid container.
 */
bool layout_grid(struct box *grid, int available_width,
		html_content *content);

/**
 * Compute a grid container's intrinsic widths from its items'.
 */
void layout_grid_minmax(struct box *grid, const html_content *content,
		int *min, int *max);

typedef uint8_t (*css_len_func)(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);
typedef uint8_t (*css_border_style_func)(
		const css_computed_style *style);
typedef uint8_t (*css_border_color_func)(
		const css_computed_style *style,
		css_color *color);

/** Array of per-side access functions for computed style margins. */
extern const css_len_func margin_funcs[4];

/** Array of per-side access functions for computed style paddings. */
extern const css_len_func padding_funcs[4];

/** Array of per-side access functions for computed style border_widths. */
extern const css_len_func border_width_funcs[4];

/** Array of per-side access functions for computed style border styles. */
extern const css_border_style_func border_style_funcs[4];

/** Array of per-side access functions for computed style border colors. */
extern const css_border_color_func border_color_funcs[4];

/** Layout helper: Check whether box is a float. */
static inline bool lh__box_is_float_box(const struct box *b)
{
	return b->type == BOX_FLOAT_LEFT ||
	       b->type == BOX_FLOAT_RIGHT;
}

/** Layout helper: Check whether box takes part in inline flow. */
static inline bool lh__box_is_inline_flow(const struct box *b)
{
	return b->type == BOX_INLINE ||
	       b->type == BOX_INLINE_FLEX ||
	       b->type == BOX_INLINE_BLOCK ||
	       b->type == BOX_TEXT ||
	       b->type == BOX_INLINE_END;
}

/** Layout helper: Check whether box takes part in inline flow. */
static inline bool lh__box_is_flex_container(const struct box *b)
{
	return b->type == BOX_FLEX ||
	       b->type == BOX_INLINE_FLEX;
}

/** Layout helper: Check whether box takes part in inline flow. */
static inline bool lh__box_is_flex_item(const struct box *b)
{
	return (b->parent != NULL) && lh__box_is_flex_container(b->parent);
}

/** Layout helper: Check whether box is inline level. (Includes BR.) */
static inline bool lh__box_is_inline_level(const struct box *b)
{
	return lh__box_is_inline_flow(b) ||
	       b->type == BOX_BR;
}

/** Layout helper: Check whether box is inline level. (Includes BR, floats.) */
static inline bool lh__box_is_inline_content(const struct box *b)
{
	return lh__box_is_float_box(b) ||
	       lh__box_is_inline_level(b);
}

/** Layout helper: Check whether box is an object. */
static inline bool lh__box_is_object(const struct box *b)
{
	return b->rare->object || box_has_intrinsic(b) ||
	       (b->flags & (IFRAME | REPLACE_DIM));
}

/** Layout helper: Check whether box is replaced. */
static inline bool lh__box_is_replace(const struct box *b)
{
	return b->rare->gadget ||
	       lh__box_is_object(b);
}

/** Layout helper: Check for CSS border on given side. */
static inline bool lh__have_border(
		enum box_side side,
		const css_computed_style *style)
{
	return border_style_funcs[side](style) != CSS_BORDER_STYLE_NONE;
}

static inline bool lh__box_is_absolute(const struct box *b)
{
	return css_computed_position(b->style) == CSS_POSITION_ABSOLUTE ||
	       css_computed_position(b->style) == CSS_POSITION_FIXED;
}

static inline bool lh__flex_main_is_horizontal(const struct box *flex)
{
	const css_computed_style *style = flex->style;

	assert(style != NULL);

	switch (css_computed_flex_direction(style)) {
	default:                        /* Fallthrough. */
	case CSS_FLEX_DIRECTION_ROW:    /* Fallthrough. */
	case CSS_FLEX_DIRECTION_ROW_REVERSE:
		return true;
	case CSS_FLEX_DIRECTION_COLUMN: /* Fallthrough. */
	case CSS_FLEX_DIRECTION_COLUMN_REVERSE:
		return false;
	}
}

static inline bool lh__flex_direction_reversed(const struct box *flex)
{
	switch (css_computed_flex_direction(flex->style)) {
	default:                             /* Fallthrough. */
	case CSS_FLEX_DIRECTION_ROW_REVERSE: /* Fallthrough. */
	case CSS_FLEX_DIRECTION_COLUMN_REVERSE:
		return true;
	case CSS_FLEX_DIRECTION_ROW: /* Fallthrough. */
	case CSS_FLEX_DIRECTION_COLUMN:
		return false;
	}
}

static inline int lh__non_auto_margin(const struct box *b, enum box_side side)
{
	return (b->margin[side] == AUTO) ? 0 : b->margin[side];
}

static inline int lh__delta_outer_height(const struct box *b)
{
	return b->padding[TOP] +
	       b->padding[BOTTOM] +
	       b->border[TOP].width +
	       b->border[BOTTOM].width +
	       lh__non_auto_margin(b, TOP) +
	       lh__non_auto_margin(b, BOTTOM);
}

static inline int lh__delta_outer_width(const struct box *b)
{
	return b->padding[LEFT] +
	       b->padding[RIGHT] +
	       b->border[LEFT].width +
	       b->border[RIGHT].width +
	       lh__non_auto_margin(b, LEFT) +
	       lh__non_auto_margin(b, RIGHT);
}

static inline int lh__delta_outer_main(
		const struct box *flex,
		const struct box *b)
{
	if (lh__flex_main_is_horizontal(flex)) {
		return lh__delta_outer_width(b);
	} else {
		return lh__delta_outer_height(b);
	}
}

static inline int lh__delta_outer_cross(
		const struct box *flex,
		const struct box *b)
{
	if (lh__flex_main_is_horizontal(flex) == false) {
		return lh__delta_outer_width(b);
	} else {
		return lh__delta_outer_height(b);
	}
}

static inline int *lh__box_size_main_ptr(
		bool horizontal,
		struct box *b)
{
	return horizontal ? &b->width : &b->height;
}

static inline int *lh__box_size_cross_ptr(
		bool horizontal,
		struct box *b)
{
	return horizontal ? &b->height : &b->width;
}

static inline int lh__box_size_main(
		bool horizontal,
		const struct box *b)
{
	return horizontal ? b->width : b->height;
}

static inline int lh__box_size_cross(
		bool horizontal,
		const struct box *b)
{
	return horizontal ? b->height : b->width;
}

static inline bool lh__box_size_cross_is_auto(
		bool horizontal,
		struct box *b)
{
	css_fixed length;
	css_unit unit;

	if (horizontal) {
		return css_computed_height(b->style,
				&length, &unit) == CSS_HEIGHT_AUTO;
	} else {
		return css_computed_width(b->style,
				&length, &unit) == CSS_WIDTH_AUTO;
	}
}

static inline enum css_align_self_e lh__box_align_self(
		const struct box *flex,
		const struct box *item)
{
	enum css_align_self_e align_self = css_computed_align_self(item->style);

	if (align_self == CSS_ALIGN_SELF_AUTO) {
		align_self = css_computed_align_items(flex->style);
	}

	return align_self;
}

/**
 * Determine width of margin, borders, and padding on one side of a box.
 *
 * \param unit_len_ctx  CSS length conversion context for document
 * \param style    style to measure
 * \param side     side of box to measure
 * \param margin   whether margin width is required
 * \param border   whether border width is required
 * \param padding  whether padding width is required
 * \param fixed    increased by sum of fixed margin, border, and padding
 * \param frac     increased by sum of fractional margin and padding
 */
static inline void calculate_mbp_width(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style,
		unsigned int side,
		bool margin,
		bool border,
		bool padding,
		int *fixed,
		float *frac)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	assert(style);

	/* margin */
	if (margin) {
		enum css_margin_e type;

		type = margin_funcs[side](style, &value, &unit);
		if (type == CSS_MARGIN_SET) {
			if (css_unit_is_part(unit)) {
				*frac += FIXTOFLT(FDIV(unit == CSS_UNIT_MIX ? css_mix_percent(value) : value, F_100));
				*fixed += css_unit_part2device_px(value, unit, 0, unit_len_ctx);
			} else {
				*fixed += FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		}
	}

	/* border */
	if (border) {
		if (lh__have_border(side, style)) {
			border_width_funcs[side](style, &value, &unit);

			*fixed += FIXTOINT(css_unit_len2device_px(
					style, unit_len_ctx,
					value, unit));
		}
	}

	/* padding */
	if (padding) {
		padding_funcs[side](style, &value, &unit);
		if (css_unit_is_part(unit)) {
			*frac += FIXTOFLT(FDIV(unit == CSS_UNIT_MIX ? css_mix_percent(value) : value, F_100));
			*fixed += css_unit_part2device_px(value, unit, 0, unit_len_ctx);
		} else {
			*fixed += FIXTOINT(css_unit_len2device_px(
					style, unit_len_ctx,
					value, unit));
		}
	}
}

/**
 * Adjust a specified width or height for the box-sizing property.
 *
 * This turns the specified dimension into a content-box dimension.
 *
 * \param  unit_len_ctx          Length conversion context
 * \param  box		    gadget to adjust dimensions of
 * \param  available_width  width of containing block
 * \param  setwidth	    set true if the dimension to be tweaked is a width,
 *				else set false for a height
 * \param  dimension	    current value for given width/height dimension.
 *				updated to new value after consideration of
 *				gadget properties.
 */
static inline void layout_handle_box_sizing(
		const css_unit_ctx *unit_len_ctx,
		const struct box *box,
		int available_width,
		bool setwidth,
		int *dimension)
{
	enum css_box_sizing_e bs;

	assert(box && box->style);

	bs = css_computed_box_sizing(box->style);

	if (bs == CSS_BOX_SIZING_BORDER_BOX && !(box->flags & OWN_TICK)) {
		int orig = *dimension;
		int fixed = 0;
		float frac = 0;

		calculate_mbp_width(unit_len_ctx, box->style,
				setwidth ? LEFT : TOP,
				false, true, true, &fixed, &frac);
		calculate_mbp_width(unit_len_ctx, box->style,
				setwidth ? RIGHT : BOTTOM,
				false, true, true, &fixed, &frac);
		orig -= frac * available_width + fixed;
		*dimension = orig > 0 ? orig : 0;
	}
}

/**
 * The height that a percentage of a box's height, or of its least or most, is of. AUTO: none that is known.
 *
 * (Changed for Tropo: once for all three; and a height that a flex or grid box has settled counts as much as one in the style.)
 */
static inline int lh__height_against(const struct box *box, const css_computed_style *style, int viewport_height)
{
	struct box *around = NULL;
	css_fixed f = 0;
	css_unit u = CSS_UNIT_PX;

	if ((css_computed_position(style) == CSS_POSITION_ABSOLUTE || css_computed_position(style) == CSS_POSITION_FIXED) && box->parent) {
		/* Box is absolutely positioned */
		around = box->rare->float_container;
		if (around != NULL && around->height != AUTO)
			return around->height;
		return AUTO;
	} else if (box->rare->float_container && (css_computed_float(style) == CSS_FLOAT_LEFT ||
			css_computed_float(style) == CSS_FLOAT_RIGHT) && box->parent && box->parent->parent) {
		/* Box is a float */
		around = box->parent->parent->parent;
	} else if (box->parent && box->parent->type != BOX_INLINE_CONTAINER) {
		/* Box is a block level element */
		around = box->parent;
	} else if (box->parent && box->parent->type == BOX_INLINE_CONTAINER) {
		/* Box is an inline block */
		around = box->parent->parent;
	}
	if (around != NULL)
		around->flags |= ASKED_HEIGHT;
	if (around != NULL && around->height != AUTO && ((around->flags & GIVEN_HEIGHT) || (around->style != NULL &&
			css_computed_height(around->style, &f, &u) == CSS_HEIGHT_SET)))
		return around->height;
	if ((!box->parent || !box->parent->parent) && viewport_height >= 0)
		return viewport_height;		/* the root, or what is right in it (HTML or BODY) */
	return AUTO;
}

/**
 * (Added for Tropo) Whole dots for something that is up and down the page: the nearest. What is across it is cut off instead, so that things
 * that are to be beside each other never come out a dot too wide for their line.
 */
static inline int lh__round(css_fixed dots)
{
	return FIXTOINT(dots + (1 << (CSS_RADIX_POINT - 1)));
}

/** (Added for Tropo) The same for one side of a box, across it cut off: with half a dot over and half a dot under a box, one of them has it */
static inline int lh__round_side(css_fixed dots, unsigned int side)
{
	return side == TOP ? lh__round(dots) : side == BOTTOM ? lh__round(dots - 1) : FIXTOINT(dots);
}

/** A height in a box's style, in pixels inside its padding. AUTO: a percentage of something that isn't known */
static inline int lh__height(
		const css_unit_ctx *unit_len_ctx,
		int available_width,
		int viewport_height,
		const struct box *box,
		const css_computed_style *style,
		css_fixed value,
		css_unit unit)
{
	int height;

	if (css_unit_is_part(unit)) {
		height = lh__height_against(box, style, viewport_height);
		if (height == AUTO)
			return AUTO;
		height = css_unit_part2device_px(value, unit, height, unit_len_ctx);
	} else {
		height = lh__round(css_unit_len2device_px(style, unit_len_ctx, value, unit));
	}
	if (box->style != NULL)
		layout_handle_box_sizing(unit_len_ctx, box, available_width, false, &height);
	return height;
}

/**
 * Calculate width, height, and thickness of margins, paddings, and borders.
 *
 * \param  unit_len_ctx     Length conversion context
 * \param  available_width  width of containing block
 * \param  viewport_height  height of viewport in pixels or -ve if unknown
 * \param  box              current box
 * \param  style            style giving width, height, margins, paddings,
 *                          and borders
 * \param  width            updated to width, may be NULL
 * \param  height           updated to height, may be NULL
 * \param  max_width        updated to max-width, may be NULL
 * \param  min_width        updated to min-width, may be NULL
 * \param  max_height       updated to max-height, may be NULL
 * \param  min_height       updated to min-height, may be NULL
 * \param  margin           filled with margins, may be NULL
 * \param  padding          filled with paddings, may be NULL
 * \param  bordered         the box again when its borders are to be filled in, or NULL
 */
static inline void layout_find_dimensions(
		const css_unit_ctx *unit_len_ctx,
		int available_width,
		int viewport_height,
		const struct box *box,
		const css_computed_style *style,
		int *width,
		int *height,
		int *max_width,
		int *min_width,
		int *max_height,
		int *min_height,
		int margin[4],
		int padding[4],
		struct box *bordered)
{
	unsigned int i;

	if (width) {
		if (css_computed_width_px(style, unit_len_ctx,
				available_width, width) == CSS_WIDTH_SET) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, true, width);
		} else {
			*width = AUTO;
		}
	}

	if (height) {
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		*height = AUTO;
		if (css_computed_height(style, &value, &unit) == CSS_HEIGHT_SET)
			*height = lh__height(unit_len_ctx, available_width, viewport_height, box, style, value, unit);
	}

	if (max_width) {
		enum css_max_width_e type;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		type = css_computed_max_width(style, &value, &unit);

		if (type == CSS_MAX_WIDTH_SET) {
			if (css_unit_is_part(unit)) {
				*max_width = css_unit_part2device_px(value, unit, available_width, unit_len_ctx);
			} else {
				*max_width = FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		} else {
			/* Inadmissible */
			*max_width = -1;
		}

		if (*max_width != -1) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, true, max_width);
		}
	}

	if (min_width) {
		enum css_min_width_e type;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		type = ns_computed_min_width(style, &value, &unit);

		if (type == CSS_MIN_WIDTH_SET) {
			if (css_unit_is_part(unit)) {
				*min_width = css_unit_part2device_px(value, unit, available_width, unit_len_ctx);
			} else {
				*min_width = FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		} else {
			/* Inadmissible */
			*min_width = 0;
		}

		if (*min_width != 0) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, true, min_width);
		}
	}

	if (max_height) {
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		*max_height = -1;
		if (css_computed_max_height(style, &value, &unit) == CSS_MAX_HEIGHT_SET) {
			*max_height = lh__height(unit_len_ctx, available_width, viewport_height, box, style, value, unit);
			if (*max_height == AUTO)
				*max_height = -1;
		}
	}

	if (min_height) {
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		*min_height = 0;
		if (ns_computed_min_height(style, &value, &unit) == CSS_MIN_HEIGHT_SET && value != 0) {
			*min_height = lh__height(unit_len_ctx, available_width, viewport_height, box, style, value, unit);
			if (*min_height == AUTO)
				*min_height = 0;
		}
	}

	for (i = 0; i != 4; i++) {
		if (margin) {
			enum css_margin_e type = CSS_MARGIN_AUTO;
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			type = margin_funcs[i](style, &value, &unit);

			if (type == CSS_MARGIN_SET) {
				if (css_unit_is_part(unit)) {
					margin[i] = css_unit_part2device_px(value, unit, available_width, unit_len_ctx);
				} else {
					margin[i] = lh__round_side(css_unit_len2device_px(style, unit_len_ctx, value, unit), i);
				}
			} else {
				margin[i] = AUTO;
			}
		}

		if (padding) {
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			padding_funcs[i](style, &value, &unit);

			if (css_unit_is_part(unit)) {
				padding[i] = css_unit_part2device_px(value, unit, available_width, unit_len_ctx);
			} else {
				padding[i] = lh__round_side(css_unit_len2device_px(style, unit_len_ctx, value, unit), i);
			}
			if (box->flags & OWN_TICK)
				padding[i] = 0;
		}

		/* Table cell borders are populated in table.c */
		if (bordered && box->type != BOX_TABLE_CELL) {
			enum css_border_style_e bstyle = CSS_BORDER_STYLE_NONE;
			css_color color = 0;
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			border_width_funcs[i](style, &value, &unit);
			bstyle = border_style_funcs[i](style);
			border_color_funcs[i](style, &color);

			/* Special case for border-collapse: make all borders
			 * on table/table-row-group/table-row zero width. */
			box_set_border(bordered, i, bstyle, color,
					(css_computed_border_collapse(style) ==
					CSS_BORDER_COLLAPSE_COLLAPSE &&
					(box->type == BOX_TABLE ||
					 box->type == BOX_TABLE_ROW_GROUP ||
					 box->type == BOX_TABLE_ROW)) ||
					box->flags & OWN_TICK ? 0 :
					FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit)));
		}
	}
}

#endif
