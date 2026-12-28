/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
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

#ifndef NETSURF_CSS_SELECT_H_
#define NETSURF_CSS_SELECT_H_

#include <stdint.h>

#include <dom/dom.h>

#include <libcss/libcss.h>

struct content;
struct nsurl;

/**
 * Selection context
 */
typedef struct nscss_select_ctx
{
	css_select_ctx *ctx;
	bool quirks;
	struct nsurl *base_url;
	lwc_string *universal;
	const css_computed_style *root_style;
	const css_computed_style *parent_style;
} nscss_select_ctx;

css_stylesheet *nscss_create_inline_style(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks);

css_select_results *nscss_get_style(nscss_select_ctx *ctx, dom_node *n,
		const css_media *media,
		const css_unit_ctx *unit_len_ctx,
		const css_stylesheet *inline_style);

css_computed_style *nscss_get_blank_style(nscss_select_ctx *ctx,
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *parent);


css_error named_ancestor_node(void *pw, void *node,
		const css_qname *qname, void **ancestor);

css_error node_is_visited(void *pw, void *node, bool *match);

/**
 * Discard LibCSS's cached selection data for a subtree, after the
 * document has been modified.
 */
void nscss_invalidate_node_data(dom_node *root);

/**
 * Give up what was kept on the elements while their styles were picked: it only helps to pick the next ones (added for Tropo)
 *
 * \param root  the root of the subtree
 */
void nscss_forget_node_data(dom_node *root);

/**
 * (For Tropo) What was tapped last, for rules that wait for a pointer to hover: it and all that it is in are as if one did.
 *
 * \param n  the node, or NULL: nothing is
 */
void nscss_touch(dom_node *n);

/**
 * Whether some rule waits for a tap on this node, or on something that it is in, that isn't as good as tapped yet.
 */
bool nscss_touch_waits(dom_node *n);

/**
 * Whether something is as good as tapped now.
 */
bool nscss_touch_any(void);

/**
 * Whether a node is in something that a rule would have hovered over and that is as good as tapped.
 */
bool nscss_touch_inside(dom_node *n);

/**
 * The part of the page that its address goes on to ("#menu"), or NULL.
 */
void nscss_target(lwc_string *id);

#endif
