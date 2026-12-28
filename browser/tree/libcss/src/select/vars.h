/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright (c) 2026 The Tropo Deck Authors
 *
 * Custom properties (CSS variables), as the cascade has them.
 *
 * What a rule sets of them, and those of its declarations that have a var() in them, are kept as they were written
 * (css_vars_block, made by the preprocessor). When a style is selected they are noted with the rank of the rule they stand in.
 * Once every rule has been gone through it is known what each custom property is for this element: its own, and what comes down
 * from its parent (css_env). Then the declarations are filled in with that, parsed, and put in at the rank they were noted with.
 */
#ifndef css_select_vars_h_
#define css_select_vars_h_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <libwapcaplet/libwapcaplet.h>
#include <libcss/errors.h>
#include <libcss/types.h>

struct css_select_state;
struct css_stylesheet;

/* What one rule has to do with them */
typedef struct css_vars_block {
	struct {
		lwc_string *name, *value;
		bool important;
	} *set;				/**< the custom properties it sets */
	struct {
		char *text;		/**< "color:var(--a)" */
		uint32_t name_n, n;	/**< how long the name is, and all of it without !important */
		bool important;
	} *with;			/**< its declarations with a var() in them */
	uint32_t n_set, n_with;
	bool passing;			/**< of a style="", which is gone once it has been used */
} css_vars_block;

/* Those of a sheet; and what it says of one with \@property */
typedef struct css_vars_list {
	css_vars_block *blocks;
	uint32_t n, room;
	struct css_vars_known {
		lwc_string *name, *initial;	/**< initial: NULL when it has none */
		bool inherits;
	} *known;
	uint32_t n_known;
} css_vars_list;

css_vars_block *css__vars_block_new(css_vars_list *l);
bool css__vars_block_set(css_vars_block *b, const char *name, size_t name_n, const char *value, size_t n, bool important);
bool css__vars_block_with(css_vars_block *b, const char *name, size_t name_n, const char *value, size_t n, bool important);
bool css__vars_know(css_vars_list *l, const char *name, size_t name_n, const char *initial, size_t n, bool inherits);
void css__vars_list_destroy(css_vars_list *l);

/* What the custom properties are for an element */
typedef struct css_env css_env;
css_env *css__env_ref(css_env *e);
void css__env_unref(css_env *e);

/* A rule that applies has some: noted, with what the state says of its rank */
css_error css__vars_note(struct css_select_state *state, const struct css_stylesheet *sheet, uint32_t block);

/* Kept by a selection context, from one element to the next */
typedef struct css_vars_cache css_vars_cache;
void css__vars_cache_flush(css_vars_cache *c);
void css__vars_cache_destroy(css_vars_cache *c);
/* From a sheet that is now one of its, and those it imports */
css_error css__vars_cache_learn(css_vars_cache **c, const struct css_stylesheet *sheet);

/* All of its rules have been gone through: what was noted is put in. parent: its parent's, or NULL */
/* Whether something that is set through a custom property is to come for a part of it (::before, ::after) */
bool css__vars_in_part(const struct css_select_state *state, uint8_t part);
css_error css__vars_apply(css_vars_cache **c, struct css_select_state *state, css_env *parent);

css_error css__vars_fill_in(css_vars_cache **c, const css_computed_style *style, const char *s, size_t n, char **out);

#endif
