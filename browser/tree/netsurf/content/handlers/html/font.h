/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * Copyright 2014 Vincent Sanders <vince@netsurf-browser.org>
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
 * Internal font handling interfaces.
 *
 * These functions provide font related services. They all work on
 * UTF-8 strings with lengths given.
 */

#ifndef NETSURF_HTML_FONT_H
#define NETSURF_HTML_FONT_H

struct plot_font_style;

/**
 * Populate a font style using data from a computed CSS style
 *
 * \param unit_len_ctx  Length conversion context
 * \param css      Computed style to consider
 * \param fstyle   Font style to populate
 */
void font_plot_style_from_css(const css_unit_ctx *unit_len_ctx,
			      const css_computed_style *css,
			      struct plot_font_style *fstyle);

/**
 * How far down in a line of some height the baseline of its text is: letters stand in the middle of their line, however high
 * that is. (Changed for Tropo: they stood three quarters of the way down)
 *
 * \param unit_len_ctx  Length conversion context
 * \param css           the text's style
 * \param height        the line's height, or as much of it as is this text's
 * \param em            updated to the size of the text, or NULL
 */
int font_line_base(const css_unit_ctx *unit_len_ctx,
		   const css_computed_style *css,
		   int height, int *em);

#endif
