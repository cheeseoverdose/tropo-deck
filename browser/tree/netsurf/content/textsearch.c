/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * Copyright 2004 John M Bell <jmb202@ecs.soton.ac.uk>
 * Copyright 2020 Vincent Sanders <vince@netsurf-browser.org>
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
 * Free text search
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "utils/errors.h"
#include "utils/utils.h"
#include "utils/ascii.h"
#include "netsurf/types.h"
#include "netsurf/layout.h"
#include "netsurf/plotters.h"
#include "netsurf/plot_style.h"
#include "desktop/gui_internal.h"
#include "desktop/selection.h"

#include "content/content.h"
#include "content/content_protected.h"
#include "content/hlcache.h"
#include "content/textsearch.h"

/**
 * search match
 */
struct list_entry {
	/**
	 * previous match
	 */
	struct list_entry *prev;

	/**
	 * next match
	 */
	struct list_entry *next;

	/**
	 * start position of match
	 */
	unsigned start_idx;

	/**
	 * end of match
	 */
	unsigned end_idx;

	/**
	 * content opaque start pointer
	 */
	struct box *start_box;

	/**
	 * content opaque end pointer
	 */
	struct box *end_box;
};

/**
 * The context for a free text search
 */
struct textsearch_context {

	/**
	 * content search was performed upon
	 */
	struct content *c;

	/**
	 * opaque pointer passed to constructor.
	 */
	void *gui_p;

	/**
	 * List of matches
	 */
	struct list_entry *found;

	/**
	 * current selected match
	 */
	struct list_entry *current; /* first for select all */

	/**
	 * query string search results are for
	 */
	char *string;
	bool prev_case_sens;
	bool newsearch;
	unsigned many;			/* matches so far */
};

/* (For Tropo) A letter on a long page is there tens of thousands of times: that many are enough */
#define TEXTSEARCH_MOST 2000


/**
 * broadcast textsearch message
 */
static inline void
textsearch_broadcast(struct textsearch_context *textsearch,
		     int type,
		     bool state,
		     const char *string)
{
	union content_msg_data msg_data;
	msg_data.textsearch.type = type;
	msg_data.textsearch.ctx = textsearch->gui_p;
	msg_data.textsearch.state = state;
	msg_data.textsearch.string = string;
	content_broadcast(textsearch->c, CONTENT_MSG_TEXTSEARCH, &msg_data);
}


/**
 * Release the memory used by the list of matches,
 * deleting selection objects too
 */
static void free_matches(struct textsearch_context *textsearch)
{
	struct list_entry *cur;
	struct list_entry *nxt;

	cur = textsearch->found->next;

	/*
	 * empty the list before clearing and deleting the selections
	 * because the the clearing may update the toolkit immediately,
	 * causing nested accesses to the list
	 */

	textsearch->found->prev = NULL;
	textsearch->found->next = NULL;

	for (; cur; cur = nxt) {
		nxt = cur->next;
		free(cur);
	}
	textsearch->many = 0;
}


/**
 * Search for a string in a content.
 *
 * \param context The search context.
 * \param string the string to search for
 * \param string_len length of search string
 * \param flags flags to control the search.
 */
static nserror
search_text(struct textsearch_context *context,
	    const char *string,
	    int string_len,
	    search_flags_t flags)
{
	struct rect bounds;
	union content_msg_data msg_data;
	bool case_sensitive, forwards;
	nserror res = NSERROR_OK;

	case_sensitive = ((flags & SEARCH_FLAG_CASE_SENSITIVE) != 0) ?
			true : false;
	forwards = ((flags & SEARCH_FLAG_FORWARDS) != 0) ? true : false;

	if (context->c == NULL) {
		return res;
	}

	/* check if we need to start a new search or continue an old one */
	if ((context->newsearch) ||
	    (context->prev_case_sens != case_sensitive)) {

		if (context->string != NULL) {
			free(context->string);
		}

		context->current = NULL;
		free_matches(context);

		context->string = malloc(string_len + 1);
		if (context->string != NULL) {
			memcpy(context->string, string, string_len);
			context->string[string_len] = '\0';
		}

		/* indicate find operation starting */
		textsearch_broadcast(context, CONTENT_TEXTSEARCH_FIND, true, NULL);


		/* call content find handler */
		res = context->c->handler->textsearch_find(context->c,
							   context,
							   string,
							   string_len,
							   case_sensitive);

		/* indicate find operation finished */
		textsearch_broadcast(context, CONTENT_TEXTSEARCH_FIND, false, NULL);

		if (res != NSERROR_OK) {
			free_matches(context);
			return res;
		}

		context->prev_case_sens = case_sensitive;

		/* new search, beginning at the top of the page */
		context->current = context->found->next;
		context->newsearch = false;

	} else if (context->current != NULL) {
		/* continued search in the direction specified */
		/* (Changed for Tropo: it goes round, from the last to the first and from the first to the last) */
		if (forwards) {
			context->current = context->current->next != NULL ? context->current->next : context->found->next;
		} else if (context->current->prev != NULL) {
			context->current = context->current->prev;
		} else {
			while (context->current->next != NULL)
				context->current = context->current->next;
		}
	}

	/* update match state */
	textsearch_broadcast(context,
			     CONTENT_TEXTSEARCH_MATCH,
			     (context->current != NULL),
			     NULL);

	content__request_redraw(context->c, 0, 0, context->c->width, context->c->height);

	/* update back state */
	textsearch_broadcast(context,
			     CONTENT_TEXTSEARCH_BACK,
			     ((context->current != NULL) &&
			      (context->current->prev != NULL)),
			     NULL);

	/* update forward state */
	textsearch_broadcast(context,
			     CONTENT_TEXTSEARCH_FORWARD,
			     ((context->current != NULL) &&
			      (context->current->next != NULL)),
			     NULL);


	if (context->current == NULL) {
		/* no current match */
		return res;
	}

	/* call content match bounds handler */
	res = context->c->handler->textsearch_bounds(context->c,
					context->current->start_idx,
					context->current->end_idx,
					context->current->start_box,
					context->current->end_box,
					&bounds);
	if (res == NSERROR_OK) {
		msg_data.scroll.area = true;
		msg_data.scroll.x0 = bounds.x0;
		msg_data.scroll.y0 = bounds.y0;
		msg_data.scroll.x1 = bounds.x1;
		msg_data.scroll.y1 = bounds.y1;
		content_broadcast(context->c, CONTENT_MSG_SCROLL, &msg_data);
	}

	return res;
}


/**
 * Begins/continues the search process
 *
 * \note that this may be called many times for a single search.
 *
 * \param context The search context in use.
 * \param flags   The flags forward/back etc
 * \param string  The string to match
 */
static nserror
content_textsearch_step(struct textsearch_context *textsearch,
			search_flags_t flags,
			const char *string)
{
	int string_len;
	int i = 0;
	nserror res = NSERROR_OK;

	assert(textsearch != NULL);

	/* broadcast recent query string */
	textsearch_broadcast(textsearch,
			     CONTENT_TEXTSEARCH_RECENT,
			     false,
			     string);

	string_len = strlen(string);
	i = 0;

	if (i < string_len) {
		res = search_text(textsearch, string, string_len, flags);
	} else {
		union content_msg_data msg_data;

		free_matches(textsearch);

		/* update match state */
		textsearch_broadcast(textsearch,
				     CONTENT_TEXTSEARCH_MATCH,
				     true,
				     NULL);

		/* update back state */
		textsearch_broadcast(textsearch,
				     CONTENT_TEXTSEARCH_BACK,
				     false,
				     NULL);

		/* update forward state */
		textsearch_broadcast(textsearch,
				     CONTENT_TEXTSEARCH_FORWARD,
				     false,
				     NULL);

		/* clear scroll */
		msg_data.scroll.area = false;
		msg_data.scroll.x0 = 0;
		msg_data.scroll.y0 = 0;
		content_broadcast(textsearch->c,
				  CONTENT_MSG_SCROLL,
				  &msg_data);
	}

	return res;
}


/**
 * Terminate a search.
 *
 * \param c content to clear
 */
static nserror content_textsearch__clear(struct content *c)
{
	free(c->textsearch.string);
	c->textsearch.string = NULL;

	if (c->textsearch.context != NULL) {
		content_textsearch_destroy(c->textsearch.context);
		c->textsearch.context = NULL;
	}
	return NSERROR_OK;
}


/**
 * create a search_context
 *
 * \param c The content the search_context is connected to
 * \param context A context pointer passed to the provider routines.
 * \param search_out A pointer to recive the new text search context
 * \return NSERROR_OK on success and \a search_out updated else error code
 */
static nserror
content_textsearch_create(struct content *c,
			  void *gui_data,
			  struct textsearch_context **textsearch_out)
{
	struct textsearch_context *context;
	struct list_entry *search_head;
	content_type type;

	if ((c->handler->textsearch_find == NULL) ||
	    (c->handler->textsearch_bounds == NULL)) {
		/*
		 * content has no free text find handler so searching
		 *   is unsupported.
		 */
		return NSERROR_NOT_IMPLEMENTED;
	}

	type = c->handler->type();

	context = malloc(sizeof(struct textsearch_context));
	if (context == NULL) {
		return NSERROR_NOMEM;
	}

	search_head = malloc(sizeof(struct list_entry));
	if (search_head == NULL) {
		free(context);
		return NSERROR_NOMEM;
	}

	search_head->start_idx = 0;
	search_head->end_idx = 0;
	search_head->start_box = NULL;
	search_head->end_box = NULL;
	search_head->prev = NULL;
	search_head->next = NULL;

	context->found = search_head;
	context->current = NULL;
	context->string = NULL;
	context->prev_case_sens = false;
	context->newsearch = true;
	context->many = 0;
	context->c = c;
	context->gui_p = gui_data;

	*textsearch_out = context;

	return NSERROR_OK;
}


/*
 * (Changed for Tropo: what is typed is what is looked for: * and # stand for themselves. A letter is found with its marks and
 * without: "Whangarei" finds Whangārei)
 *
 * The next letter of a text, as it is compared, and how long it is. 0: it doesn't count (a hyphen that isn't seen)
 */
static uint32_t textsearch_letter(const char *s, const char *end, bool case_sens, int *n)
{
	static const char plain[] =	/* the letters from U+00C0 to U+017F without their marks */
		"aaaaaa.ceeeeiiiidnooooo.ouuuuy..aaaaaa.ceeeeiiiidnooooo.ouuuuy.y"
		"aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiii..jjkkklllllll"
		"lllnnnnnn...oooooo..rrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
	const unsigned char *u = (const unsigned char *) s;
	uint32_t c = u[0];

	*n = 1;
	if (c >= 0xf0 && end - s > 3) {
		c = (c & 7) << 18 | (u[1] & 63) << 12 | (u[2] & 63) << 6 | (u[3] & 63);
		*n = 4;
	} else if (c >= 0xe0 && end - s > 2) {
		c = (c & 15) << 12 | (u[1] & 63) << 6 | (u[2] & 63);
		*n = 3;
	} else if (c >= 0xc0 && end - s > 1) {
		c = (c & 31) << 6 | (u[1] & 63);
		*n = 2;
	}
	if (c == 0xad || c == 0x200b)
		return 0;
	if (c == 0xa0 || (c >= 0x2000 && c <= 0x200a) || c == 0x202f || c == '\n' || c == '\t')
		return ' ';
	if (c == 0x2018 || c == 0x2019)
		return '\'';
	if (c == 0x201c || c == 0x201d)
		return '"';
	if (c >= 0x2010 && c <= 0x2015)
		return '-';
	if (case_sens)
		return c;
	if (c >= 'A' && c <= 'Z')
		return c + 32;
	if (c >= 0xc0 && c < 0x180 && plain[c - 0xc0] != '.')
		return (unsigned char) plain[c - 0xc0];
	return c;
}

/* exported interface, documented in content/textsearch.h */
const char *
content_textsearch_find_pattern(const char *string,
				int s_len,
				const char *pattern,
				int p_len,
				bool case_sens,
				unsigned int *m_len)
{
	const char *const es = string + s_len, *const ep = pattern + p_len;
	uint32_t first = 0;
	int n;

	while (pattern < ep && (first = textsearch_letter(pattern, ep, case_sens, &n)) == 0)
		pattern += n;
	if (pattern >= ep)
		return NULL;
	for (; string < es; string += n) {
		const char *s = string, *p = pattern;

		if (textsearch_letter(string, es, case_sens, &n) != first)
			continue;
		while (p < ep) {
			int ns = 0, np;
			const uint32_t want = textsearch_letter(p, ep, case_sens, &np);
			uint32_t is = 0;

			if (want == 0) {
				p += np;
				continue;
			}
			while (s < es && (is = textsearch_letter(s, es, case_sens, &ns)) == 0)
				s += ns;
			if (s >= es || is != want)
				break;
			s += ns;
			p += np;
		}
		if (p >= ep) {
			*m_len = s - string;
			return string;
		}
	}
	return NULL;
}


/* exported interface, documented in content/textsearch.h */
void content_textsearch_renew(struct content *c)
{
	struct textsearch_context *const t = c->textsearch.context;
	struct list_entry *e;
	bool had;
	int at = 0;

	if (t == NULL || t->string == NULL)
		return;
	had = t->current != NULL;
	for (e = t->found->next; had && e != NULL && e != t->current; e = e->next)
		at++;
	t->current = NULL;
	free_matches(t);
	if (c->handler->textsearch_find(c, t, t->string, strlen(t->string), t->prev_case_sens) != NSERROR_OK) {
		free_matches(t);
		return;
	}
	for (e = had ? t->found->next : NULL; e != NULL && at > 0 && e->next != NULL; e = e->next)
		at--;
	t->current = e;
}


/* exported interface, documented in content/textsearch.h */
void content_textsearch_where(struct hlcache_handle *h, int *at, int *of)
{
	const struct content *const c = hlcache_handle_get_content(h);
	const struct textsearch_context *const t = c != NULL ? c->textsearch.context : NULL;

	*at = *of = 0;
	for (const struct list_entry *e = t != NULL ? t->found->next : NULL; e != NULL; e = e->next) {
		++*of;
		if (e == t->current)
			*at = *of;
	}
}


/* exported interface, documented in content/textsearch.h */
nserror
content_textsearch_add_match(struct textsearch_context *context,
			     unsigned start_idx,
			     unsigned end_idx,
			     struct box *start_box,
			     struct box *end_box)
{
	struct list_entry *entry;

	if (context->many >= TEXTSEARCH_MOST)
		return NSERROR_OK;
	context->many++;

	/* found string in box => add to list */
	entry = calloc(1, sizeof(*entry));
	if (entry == NULL) {
		return NSERROR_NOMEM;
	}

	entry->start_idx = start_idx;
	entry->end_idx = end_idx;
	entry->start_box = start_box;
	entry->end_box = end_box;
	entry->next = NULL;
	entry->prev = context->found->prev;

	if (context->found->prev == NULL) {
		context->found->next = entry;
	} else {
		context->found->prev->next = entry;
	}

	context->found->prev = entry;

	return NSERROR_OK;
}


/* exported interface, documented in content/textsearch.h */
bool
content_textsearch_draw(struct content *c, const struct redraw_context *ctx, const plot_font_style_t *fstyle, int x, int y, int height, int base, float scale,
			const char *text, size_t len, unsigned offset, const struct rect *clip)
{
	struct textsearch_context *const t = c->textsearch.context;
	const struct list_entry *e;
	bool any = false;

	for (e = t != NULL && ctx->interactive ? t->found->next : NULL; e != NULL; e = e->next) {
		plot_style_t mark = *plot_style_fill_white;
		plot_font_style_t in = *fstyle;
		int startx = 0, endx = 0;
		struct rect r;

		if (e->end_idx <= offset || e->start_idx >= offset + len)
			continue;
		(void)guit->layout->width(fstyle, text, e->start_idx > offset ? e->start_idx - offset : 0, &startx);
		(void)guit->layout->width(fstyle, text, e->end_idx < offset + len ? e->end_idx - offset : len, &endx);
		r.x0 = max(x + (int) (startx * scale), clip->x0);
		r.y0 = max(y, clip->y0);
		r.x1 = min(x + (int) (endx * scale), clip->x1);
		r.y1 = min(y + (int) (height * scale), clip->y1);
		if (r.x0 >= r.x1 || r.y0 >= r.y1)
			continue;
		any = true;
		in.size *= scale;
		in.background = mark.fill_colour = e == t->current ? 0x003296ff : 0x005ce4ff;	/* blue, green, red */
		in.foreground = 0x00000000;
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK || ctx->plot->rectangle(ctx, &mark, &r) != NSERROR_OK ||
		    ctx->plot->text(ctx, &in, x, y + (int) (base * scale), text, len) != NSERROR_OK)
			return false;
	}
	return !any || ctx->plot->clip(ctx, clip) == NSERROR_OK;
}


/* exported interface, documented in content/textsearch.h */
nserror content_textsearch_destroy(struct textsearch_context *textsearch)
{
	assert(textsearch != NULL);

	if (textsearch->string != NULL) {
		/* broadcast recent query string */
		textsearch_broadcast(textsearch,
				     CONTENT_TEXTSEARCH_RECENT,
				     false,
				     textsearch->string);

		free(textsearch->string);
	}

	/* update back state */
	textsearch_broadcast(textsearch,
			     CONTENT_TEXTSEARCH_BACK,
			     true,
			     NULL);

	/* update forward state */
	textsearch_broadcast(textsearch,
			     CONTENT_TEXTSEARCH_FORWARD,
			     true,
			     NULL);

	content__request_redraw(textsearch->c, 0, 0, textsearch->c->width, textsearch->c->height);
	free_matches(textsearch);
	free(textsearch);

	return NSERROR_OK;
}


/* exported interface, documented in content/content.h */
nserror
content_textsearch(struct hlcache_handle *h,
		   void *context,
		   search_flags_t flags,
		   const char *string)
{
	struct content *c = hlcache_handle_get_content(h);
	nserror res;

	assert(c != NULL);

	if (string != NULL &&
	    c->textsearch.string != NULL &&
	    c->textsearch.context != NULL &&
	    strcmp(string, c->textsearch.string) == 0) {
		/* Continue prev. search */
		content_textsearch_step(c->textsearch.context, flags, string);

	} else if (string != NULL) {
		/* New search */
		free(c->textsearch.string);
		c->textsearch.string = strdup(string);
		if (c->textsearch.string == NULL) {
			return NSERROR_NOMEM;
		}

		if (c->textsearch.context != NULL) {
			content_textsearch_destroy(c->textsearch.context);
			c->textsearch.context = NULL;
		}

		res = content_textsearch_create(c,
						context,
						&c->textsearch.context);
		if (res != NSERROR_OK) {
			return res;
		}

		content_textsearch_step(c->textsearch.context, flags, string);

	} else {
		/* Clear search */
		content_textsearch__clear(c);

		free(c->textsearch.string);
		c->textsearch.string = NULL;
	}

	return NSERROR_OK;
}


/* exported interface, documented in content/content.h */
nserror content_textsearch_clear(struct hlcache_handle *h)
{
	struct content *c = hlcache_handle_get_content(h);
	assert(c != 0);

	return(content_textsearch__clear(c));
}
