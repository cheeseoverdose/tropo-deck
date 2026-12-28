/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright (c) 2026 The Tropo Deck Authors
 */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <libcss/libcss.h>

#include "stylesheet.h"
#include "select/computed.h"
#include "select/propset.h"
#include "select/select.h"
#include "select/vars.h"

#define LONGEST 32768u		/* of a declaration once it is filled in: what is longer is somebody's joke */
#define DEEPEST 24		/* so many var()s in one another */
#define BINS 256u		/* a power of two */
#define KEEP_MOST 3000u		/* declarations kept as they were parsed */

/* ---- What a sheet has of them ------------------------------------------------------------------------------------------ */
css_vars_block *css__vars_block_new(css_vars_list *l)
{
	if (l->n == l->room) {
		const uint32_t room = l->room ? l->room * 2 : 8;
		css_vars_block *b = realloc(l->blocks, room * sizeof(*b));
		if (b == NULL)
			return NULL;
		l->blocks = b;
		l->room = room;
	}
	memset(&l->blocks[l->n], 0, sizeof(l->blocks[0]));
	return &l->blocks[l->n++];
}

static bool more(void **p, uint32_t n, size_t each)	/* room for one more: it doubles whenever it is full */
{
	void *q;

	if (n & (n - 1) || (n && n < 4))
		return true;
	q = realloc(*p, (n ? (size_t)n * 2 : 4) * each);
	if (q == NULL)
		return false;
	*p = q;
	return true;
}

bool css__vars_block_set(css_vars_block *b, const char *name, size_t name_n, const char *value, size_t n, bool important)
{
	if (!more((void **)(void *)&b->set, b->n_set, sizeof(*b->set)))
		return false;
	if (lwc_intern_string(name, name_n, &b->set[b->n_set].name) != lwc_error_ok)
		return false;
	if (lwc_intern_string(value, n, &b->set[b->n_set].value) != lwc_error_ok) {
		lwc_string_unref(b->set[b->n_set].name);
		return false;
	}
	b->set[b->n_set++].important = important;
	return true;
}

bool css__vars_block_with(css_vars_block *b, const char *name, size_t name_n, const char *value, size_t n, bool important)
{
	char *t;

	if (name_n + n + 2 > LONGEST || !more((void **)(void *)&b->with, b->n_with, sizeof(*b->with)))
		return false;
	t = malloc(name_n + n + 2);
	if (t == NULL)
		return false;
	memcpy(t, name, name_n);
	t[name_n] = ':';
	memcpy(t + name_n + 1, value, n);
	t[name_n + 1 + n] = 0;
	b->with[b->n_with].text = t;
	b->with[b->n_with].name_n = (uint32_t)name_n;
	b->with[b->n_with].n = (uint32_t)(name_n + 1 + n);
	b->with[b->n_with++].important = important;
	return true;
}

bool css__vars_know(css_vars_list *l, const char *name, size_t name_n, const char *initial, size_t n, bool inherits)
{
	struct css_vars_known k = { .inherits = inherits };

	if (!more((void **)(void *)&l->known, l->n_known, sizeof(*l->known)))
		return false;
	if (lwc_intern_string(name, name_n, &k.name) != lwc_error_ok)
		return false;
	if (initial != NULL && lwc_intern_string(initial, n, &k.initial) != lwc_error_ok) {
		lwc_string_unref(k.name);
		return false;
	}
	l->known[l->n_known++] = k;
	return true;
}

void css__vars_list_destroy(css_vars_list *l)
{
	for (uint32_t i = 0; i < l->n; i++) {
		css_vars_block *b = &l->blocks[i];
		for (uint32_t k = 0; k < b->n_set; k++) {
			lwc_string_unref(b->set[k].name);
			lwc_string_unref(b->set[k].value);
		}
		for (uint32_t k = 0; k < b->n_with; k++)
			free(b->with[k].text);
		free(b->set);
		free(b->with);
	}
	for (uint32_t i = 0; i < l->n_known; i++) {
		lwc_string_unref(l->known[i].name);
		if (l->known[i].initial != NULL)
			lwc_string_unref(l->known[i].initial);
	}
	free(l->blocks);
	free(l->known);
	memset(l, 0, sizeof(*l));
}

/* ---- What they are for an element ---------------------------------------------------------------------------------------- */
typedef struct {
	lwc_string *name, *value;
} env_one;
typedef struct env_set {		/* some of them, by the addresses of their names */
	uint32_t refs, n;
	env_one one[];
} env_set;
struct css_env {
	uint32_t refs, bin;
	struct css_env *next, *parent;	/* parent: what isn't here is what it is there */
	env_set *set;
};
static css_env *envs[BINS];		/* each is there once: the same one is the same address */

static void set_unref(env_set *s)
{
	if (s == NULL || --s->refs)
		return;
	for (uint32_t i = 0; i < s->n; i++) {
		lwc_string_unref(s->one[i].name);
		if (s->one[i].value != NULL)
			lwc_string_unref(s->one[i].value);
	}
	free(s);
}

css_env *css__env_ref(css_env *e)
{
	if (e != NULL)
		e->refs++;
	return e;
}

void css__env_unref(css_env *e)
{
	while (e != NULL && --e->refs == 0) {
		css_env *const parent = e->parent, **at = &envs[e->bin];
		while (*at != e)
			at = &(*at)->next;
		*at = e->next;
		set_unref(e->set);
		free(e);
		e = parent;
	}
}

static uint32_t mix(uint32_t h, uint32_t v)
{
	h ^= v;
	h *= 0x9E3779B1u;
	return h ^ h >> 15;
}
static uint32_t of(const void *p) { return (uint32_t)((uintptr_t)p >> 3); }

/* That one, with a set of its own on top; takes the set */
static css_env *env_get(css_env *parent, env_set *set)
{
	const uint32_t bin = mix(mix(1, of(parent)), of(set)) & (BINS - 1);
	css_env *e;

	if (parent != NULL && parent->set == set) {	/* it sets what its parent did already: it is all the same */
		set_unref(set);
		return css__env_ref(parent);
	}
	for (e = envs[bin]; e != NULL; e = e->next)
		if (e->parent == parent && e->set == set) {
			set_unref(set);
			return css__env_ref(e);
		}
	e = malloc(sizeof(*e));
	if (e == NULL) {
		set_unref(set);
		return NULL;
	}
	*e = (css_env){ .refs = 1, .bin = bin, .next = envs[bin], .parent = css__env_ref(parent), .set = set };
	envs[bin] = e;
	return e;
}

static int by_name(const void *a, const void *b)
{
	const uintptr_t p = (uintptr_t)((const env_one *)a)->name, q = (uintptr_t)((const env_one *)b)->name;
	return p < q ? -1 : p > q;
}

/* ---- Kept from one element to the next ------------------------------------------------------------------------------------ */
typedef struct kept_set {		/* what a row of rules comes to */
	struct kept_set *next;
	env_set *set;
	uint32_t n;
	struct {
		const css_vars_block *b;
		uint32_t specificity;
		uint8_t origin;
	} of[];
} kept_set;
typedef struct kept_style {		/* a rule's declarations, filled in, as they were parsed */
	struct kept_style *next;
	css_stylesheet *sheet;
	uint32_t n, hash;
	char text[];			/* the address of the sheet they are from, a 0, and they themselves */
} kept_style;
typedef struct kept_known {
	struct kept_known *next;
	lwc_string *name, *initial;
	bool inherits;
} kept_known;
struct css_vars_cache {
	kept_set *sets[BINS];
	kept_style *styles[BINS];
	kept_known *known[BINS];
	uint32_t n_styles;
	char *text;			/* where a declaration is filled in */
	uint32_t text_n, text_room;
};

static css_vars_cache *cache(css_vars_cache **c)
{
	if (*c == NULL)
		*c = calloc(1, sizeof(**c));
	return *c;
}

static void drop_styles(css_vars_cache *c)
{
	for (uint32_t i = 0; i < BINS; i++) {
		kept_style *s = c->styles[i], *next;
		for (; s != NULL; s = next) {
			next = s->next;
			css_stylesheet_destroy(s->sheet);
			free(s);
		}
		c->styles[i] = NULL;
	}
	c->n_styles = 0;
}

void css__vars_cache_flush(css_vars_cache *c)
{
	if (c == NULL)
		return;
	drop_styles(c);
	for (uint32_t i = 0; i < BINS; i++) {
		kept_set *s = c->sets[i], *next;
		for (; s != NULL; s = next) {
			next = s->next;
			set_unref(s->set);
			free(s);
		}
		c->sets[i] = NULL;
	}
}

void css__vars_cache_destroy(css_vars_cache *c)
{
	if (c == NULL)
		return;
	css__vars_cache_flush(c);
	for (uint32_t i = 0; i < BINS; i++) {
		kept_known *k = c->known[i], *next;
		for (; k != NULL; k = next) {
			next = k->next;
			lwc_string_unref(k->name);
			if (k->initial != NULL)
				lwc_string_unref(k->initial);
			free(k);
		}
	}
	free(c->text);
	free(c);
}

static void learn(css_vars_cache *c, const css_stylesheet *sheet, int depth)
{
	const css_rule *r;

	for (uint32_t i = 0; i < sheet->vars.n_known; i++) {
		const struct css_vars_known *v = &sheet->vars.known[i];
		kept_known **at = &c->known[mix(1, of(v->name)) & (BINS - 1)], *k = malloc(sizeof(*k));
		if (k == NULL)
			return;
		*k = (kept_known){ .next = *at, .name = lwc_string_ref(v->name), .initial = v->initial ? lwc_string_ref(v->initial) : NULL,
				   .inherits = v->inherits };
		*at = k;		/* (the last of the same name is found first) */
	}
	for (r = sheet->rule_list; r != NULL && depth < 8; r = r->next) {
		if (r->type != CSS_RULE_IMPORT && r->type != CSS_RULE_CHARSET && r->type != CSS_RULE_UNKNOWN)
			break;
		if (r->type == CSS_RULE_IMPORT && ((const css_rule_import *)r)->sheet != NULL)
			learn(c, ((const css_rule_import *)r)->sheet, depth + 1);
	}
}

css_error css__vars_cache_learn(css_vars_cache **c, const css_stylesheet *sheet)
{
	if (cache(c) == NULL)
		return CSS_NOMEM;
	css__vars_cache_flush(*c);
	learn(*c, sheet, 0);
	return CSS_OK;
}

/* ---- Filling in ---------------------------------------------------------------------------------------------------------- */
typedef struct {
	css_vars_cache *c;
	const css_env *own;		/* set on the element itself, and no higher; NULL: nothing is */
	const css_env *env;
	bool bad;			/* too long, or no memory */
	uint32_t looked;		/* so many var()s so far: they can double at each step down */
} fill_t;

static void put(fill_t *f, const char *s, size_t n)
{
	css_vars_cache *c = f->c;

	if (f->bad || n > LONGEST || c->text_n + n + 1 > 4 * LONGEST) {
		f->bad = true;
		return;
	}
	if (c->text_n + n + 1 > c->text_room) {
		uint32_t room = c->text_room ? c->text_room : 1024;
		char *t;
		while (room < c->text_n + n + 1)
			room *= 2;
		t = realloc(c->text, room);
		if (t == NULL) {
			f->bad = true;
			return;
		}
		c->text = t;
		c->text_room = room;
	}
	memcpy(c->text + c->text_n, s, n);
	c->text_n += (uint32_t)n;
}

static bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static bool letter(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || (unsigned char)c >= 0x80 || c == '\\';
}

/* What a custom property is, seen from there. at: where it was set, which is where a var() in it is to be looked up from.
 * NULL: it is nothing */
static lwc_string *look(const fill_t *f, const char *name, size_t n, const css_env **at)
{
	const kept_known *k = NULL;
	lwc_string *w, *v = NULL;
	const css_env *e;

	if (lwc_intern_string(name, n, &w) != lwc_error_ok)
		return NULL;
	for (k = f->c->known[mix(1, of(w)) & (BINS - 1)]; k != NULL && k->name != w; k = k->next)
		;
	for (e = *at; e != NULL; e = e->parent) {
		uint32_t lo = 0, hi = e->set->n;
		if (k != NULL && !k->inherits && e != f->own)
			break;
		while (lo < hi) {
			const uint32_t m = (lo + hi) / 2;
			if ((uintptr_t)e->set->one[m].name < (uintptr_t)w)
				lo = m + 1;
			else
				hi = m;
		}
		if (lo < e->set->n && e->set->one[lo].name == w) {
			v = e->set->one[lo].value;	/* (NULL: "initial") */
			*at = e;
			break;
		}
	}
	lwc_string_unref(w);
	return v != NULL ? v : k != NULL ? k->initial : NULL;
}

/* s, with each var() in it as what that is. False: one is nothing, and doesn't say what to put instead */
static bool fill(fill_t *f, const char *s, size_t n, const css_env *env, int depth)
{
	size_t i = 0, from = 0;

	if (depth > DEEPEST)
		return false;
	while (i < n && !f->bad) {
		const char c = s[i];
		size_t j, a, name_n;
		const css_env *at = env;
		lwc_string *v;
		uint32_t mark;
		int in;

		if (c == '"' || c == '\'') {		/* nothing is filled in in a string */
			for (i++; i < n && s[i] != c; i++)
				i += s[i] == '\\';
			i++;
			continue;
		}
		if (c == '/' && i + 1 < n && s[i + 1] == '*') {
			for (i += 2; i + 1 < n && !(s[i] == '*' && s[i + 1] == '/'); i++)
				;
			i += 2;
			continue;
		}
		if ((c != 'v' && c != 'V') || n - i < 6 || strncasecmp(s + i, "var(", 4) != 0 || (i > 0 && letter(s[i - 1]))) {
			i++;
			continue;
		}
		if (++f->looked > 4000) {
			f->bad = true;
			return false;
		}
		put(f, s + from, i - from);
		for (a = i + 4; a < n && space(s[a]); a++)
			;
		for (j = a; j < n && letter(s[j]); j++)
			;
		name_n = j - a;
		while (j < n && space(s[j]))
			j++;
		if (name_n < 3 || j >= n || (s[j] != ',' && s[j] != ')'))
			return false;
		v = look(f, s + a, name_n, &at);
		mark = f->c->text_n;
		a = s[j] == ',' ? j + 1 : 0;		/* what to put instead */
		for (in = 1; j < n; j++) {		/* its end */
			if (s[j] == '"' || s[j] == '\'') {
				const char q = s[j];
				for (j++; j < n && s[j] != q; j++)
					j += s[j] == '\\';
			} else if (s[j] == '(') {
				in++;
			} else if (s[j] == ')' && --in == 0) {
				break;
			}
		}
		if (j > n)
			j = n;
		if (v == NULL || !fill(f, lwc_string_data(v), lwc_string_length(v), at, depth + 1)) {
			f->c->text_n = mark;
			if (a == 0 || !fill(f, s + a, j - a, env, depth + 1))
				return false;
		}
		/* (what it is and what follows are two words) */
		i = from = j + 1;
		if (i < n && letter(s[i]))
			put(f, " ", 1);
	}
	if (from < n)
		put(f, s + from, n - from);
	return !f->bad;
}

/* ---- An element ------------------------------------------------------------------------------------------------------------ */
typedef struct {
	const css_vars_block *b;
	const css_stylesheet *sheet;
	uint32_t specificity, seq;
	uint8_t origin, pseudo;
} noted_t;

css_error css__vars_note(css_select_state *state, const css_stylesheet *sheet, uint32_t block)
{
	noted_t *n = state->noted;

	if (block == 0 || block > sheet->vars.n)
		return CSS_OK;
	if (state->n_noted == state->noted_room) {
		const uint32_t room = state->noted_room ? state->noted_room * 2 : 16;
		n = realloc(n, room * sizeof(*n));
		if (n == NULL)
			return CSS_NOMEM;
		state->noted = n;
		state->noted_room = room;
	}
	n[state->n_noted++] = (noted_t){ .b = &sheet->vars.blocks[block - 1], .sheet = sheet, .specificity = state->current_specificity,
					 .seq = state->seq, .origin = (uint8_t)state->current_origin, .pseudo = (uint8_t)state->current_pseudo };
	return CSS_OK;
}

/* What those noted for this pseudo element set, one of each name: the one that ranks highest */
static env_set *set_of(css_vars_cache *c, const css_select_state *state, uint8_t pseudo)
{
	const noted_t *n = state->noted;
	uint32_t all = 0, rows = 0, h = pseudo, k = 0;
	bool passing = false;
	kept_set *s;
	env_set *e;
	struct {
		uint32_t specificity, seq;
		uint8_t rank;
	} *rank;

	for (uint32_t i = 0; i < state->n_noted; i++)
		if (n[i].pseudo == pseudo && n[i].b->n_set) {
			all += n[i].b->n_set;
			rows++;
			passing |= n[i].b->passing;
			h = mix(mix(mix(h, of(n[i].b)), n[i].specificity), n[i].origin);
		}
	if (all == 0)
		return NULL;
	for (s = passing ? NULL : c->sets[h & (BINS - 1)]; s != NULL; s = s->next) {
		uint32_t at = 0;
		if (s->n != rows)
			continue;
		for (uint32_t i = 0; i < state->n_noted; i++)
			if (n[i].pseudo == pseudo && n[i].b->n_set) {
				if (s->of[at].b != n[i].b || s->of[at].specificity != n[i].specificity || s->of[at].origin != n[i].origin)
					break;
				at++;
			}
		if (at == rows) {
			s->set->refs++;
			return s->set;
		}
	}
	e = malloc(sizeof(*e) + all * sizeof(e->one[0]));
	rank = malloc(all * sizeof(*rank));
	if (e == NULL || rank == NULL) {
		free(e);
		free(rank);
		return NULL;
	}
	/* they come in the order of the sheets, and in a sheet of their rank: put each where its name is, or at the end */
	e->refs = 1;
	e->n = 0;
	{
		uint32_t room = 16, *hash;
		while (room < all * 2)
			room *= 2;
		hash = calloc(room, sizeof(*hash));
		if (hash == NULL) {
			free(e);
			free(rank);
			return NULL;
		}
		for (uint32_t i = 0; i < state->n_noted; i++) {
			if (n[i].pseudo != pseudo)
				continue;
			for (uint32_t j = 0; j < n[i].b->n_set; j++) {
				lwc_string *name = n[i].b->set[j].name, *value = n[i].b->set[j].value;
				const uint8_t r = (uint8_t)(n[i].b->set[j].important ? 8 - n[i].origin : n[i].origin);
				uint32_t at = mix(1, of(name)) & (room - 1);
				while (hash[at] && e->one[hash[at] - 1].name != name)
					at = (at + 1) & (room - 1);
				k = hash[at];
				if (k && (rank[k - 1].rank > r || (rank[k - 1].rank == r && rank[k - 1].specificity > n[i].specificity)))
					continue;
				if (!k) {
					k = hash[at] = ++e->n;
					e->one[k - 1].name = name;
				}
				e->one[k - 1].value = value;
				rank[k - 1].rank = r;
				rank[k - 1].specificity = n[i].specificity;
			}
		}
		free(hash);
	}
	free(rank);
	/* "inherit" and its like: as if it weren't set here. "initial": as if it were set nowhere */
	k = 0;
	for (uint32_t i = 0; i < e->n; i++) {
		const char *v = lwc_string_data(e->one[i].value);
		const size_t len = lwc_string_length(e->one[i].value);
		if ((len == 7 && strncasecmp(v, "inherit", 7) == 0) || (len == 5 && strncasecmp(v, "unset", 5) == 0) ||
				(len == 6 && strncasecmp(v, "revert", 6) == 0))
			continue;
		e->one[k] = e->one[i];
		if (len == 7 && strncasecmp(v, "initial", 7) == 0)
			e->one[k].value = NULL;
		k++;
	}
	e->n = k;
	for (uint32_t i = 0; i < e->n; i++) {
		lwc_string_ref(e->one[i].name);
		if (e->one[i].value != NULL)
			lwc_string_ref(e->one[i].value);
	}
	qsort(e->one, e->n, sizeof(e->one[0]), by_name);
	if (!passing && (s = malloc(sizeof(*s) + rows * sizeof(s->of[0]))) != NULL) {
		k = 0;
		for (uint32_t i = 0; i < state->n_noted; i++)
			if (n[i].pseudo == pseudo && n[i].b->n_set) {
				s->of[k].b = n[i].b;
				s->of[k].specificity = n[i].specificity;
				s->of[k++].origin = n[i].origin;
			}
		s->n = rows;
		s->set = e;
		e->refs++;
		s->next = c->sets[h & (BINS - 1)];
		c->sets[h & (BINS - 1)] = s;
	}
	return e;
}

/* A rule's declarations, filled in: parsed, or as they were the last time. NULL: there are none */
static const css_style *parsed(css_vars_cache *c, const noted_t *n, const css_env *own, const css_env *env)
{
	fill_t f = { .c = c, .own = own, .env = env };
	const css_stylesheet *const from = n->sheet;
	css_stylesheet_params p;
	css_stylesheet *sheet = NULL;
	const css_rule *r;
	uint32_t h = 2166136261u, start;
	kept_style *s;

	c->text_n = 0;
	put(&f, from->url, strlen(from->url) + 1);
	start = c->text_n;
	for (uint32_t i = 0; i < n->b->n_with && !f.bad; i++) {
		const uint32_t mark = c->text_n;
		put(&f, n->b->with[i].text, n->b->with[i].name_n + 1);
		if (!fill(&f, n->b->with[i].text + n->b->with[i].name_n + 1, n->b->with[i].n - n->b->with[i].name_n - 1, env, 0)) {
			c->text_n = mark;	/* it is as if it weren't there */
			continue;
		}
		if (n->b->with[i].important)
			put(&f, "!important", 10);
		put(&f, ";", 1);
	}
	if (f.bad || c->text_n == start)
		return NULL;
	for (uint32_t i = 0; i < c->text_n; i++)
		h = (h ^ (uint8_t)c->text[i]) * 16777619u;
	h = mix(h, (uint32_t)from->level);
	for (s = c->styles[h & (BINS - 1)]; s != NULL; s = s->next)
		if (s->hash == h && s->n == c->text_n && memcmp(s->text, c->text, s->n) == 0)
			break;
	if (s == NULL) {
		if (c->n_styles >= KEEP_MOST)
			drop_styles(c);
		memset(&p, 0, sizeof(p));
		p.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
		p.level = from->level;
		p.charset = "UTF-8";
		p.url = from->url;
		p.title = NULL;
		p.allow_quirks = from->quirks_allowed;
		p.inline_style = true;
		p.resolve = from->resolve;
		p.resolve_pw = from->resolve_pw;
		p.color = from->color;
		p.color_pw = from->color_pw;
		p.font = from->font;
		p.font_pw = from->font_pw;
		if (css_stylesheet_create(&p, &sheet) != CSS_OK)
			return NULL;
		s = malloc(sizeof(*s) + c->text_n);
		if (s == NULL || css_stylesheet_append_data(sheet, (const uint8_t *)c->text + start, c->text_n - start) != CSS_OK ||
				css_stylesheet_data_done(sheet) != CSS_OK) {
			free(s);
			css_stylesheet_destroy(sheet);
			return NULL;
		}
		memcpy(s->text, c->text, c->text_n);
		s->n = c->text_n;
		s->hash = h;
		s->sheet = sheet;
		s->next = c->styles[h & (BINS - 1)];
		c->styles[h & (BINS - 1)] = s;
		c->n_styles++;
	}
	r = s->sheet->rule_list;
	return r != NULL && r->type == CSS_RULE_SELECTOR ? ((const css_rule_selector *)r)->style : NULL;
}

bool css__vars_in_part(const css_select_state *state, uint8_t part)
{
	const noted_t *const n = state->noted;

	for (uint32_t i = 0; i < state->n_noted; i++)
		if (n[i].pseudo == part && n[i].b->n_with > 0)
			return true;
	return false;
}

css_error css__vars_apply(css_vars_cache **cp, css_select_state *state, css_env *parent)
{
	css_vars_cache *c;
	const noted_t *n = state->noted;
	css_error error = CSS_OK;

	if (state->n_noted == 0) {
		state->results->styles[CSS_PSEUDO_ELEMENT_NONE]->env = css__env_ref(parent);
		return CSS_OK;
	}
	c = cache(cp);
	if (c == NULL)
		return CSS_NOMEM;
	for (uint8_t j = CSS_PSEUDO_ELEMENT_NONE; j < CSS_PSEUDO_ELEMENT_COUNT; j++) {
		css_computed_style *const style = state->results->styles[j];
		css_env *const over = j == CSS_PSEUDO_ELEMENT_NONE ? parent : state->results->styles[CSS_PSEUDO_ELEMENT_NONE]->env;
		env_set *set;

		if (style == NULL)
			continue;
		set = set_of(c, state, j);
		style->env = set != NULL ? env_get(over, set) : css__env_ref(over);
		for (uint32_t i = 0; i < state->n_noted; i++) {
			const css_style *with;
			if (n[i].pseudo != j || n[i].b->n_with == 0)
				continue;
			with = parsed(c, &n[i], set != NULL && style->env != over ? style->env : NULL, style->env);
			if (with == NULL)
				continue;
			state->current_pseudo = j;
			state->computed = style;
			state->current_origin = n[i].origin;
			state->current_specificity = n[i].specificity;
			state->seq = n[i].seq;
			error = css__cascade_style(with, state);
			if (error != CSS_OK)
				return error;
			n = state->noted;
		}
	}
	return CSS_OK;
}

/* ---- A text of someone else's ------------------------------------------------------------------------------------------------ */
bool css_paints_drawings;
unsigned css_minds;
bool css_only_looking;

css_error css__vars_fill_in(css_vars_cache **cp, const css_computed_style *style, const char *s, size_t n, char **out)
{
	css_vars_cache *c = cache(cp);
	fill_t f = { .c = c, .own = NULL, .env = style->env };

	*out = NULL;
	if (c == NULL)
		return CSS_NOMEM;
	c->text_n = 0;
	if (!fill(&f, s, n, style->env, 0) || f.bad)
		return CSS_OK;
	*out = malloc(c->text_n + 1);
	if (*out == NULL)
		return CSS_NOMEM;
	memcpy(*out, c->text, c->text_n);
	(*out)[c->text_n] = '\0';
	return CSS_OK;
}

/* Documented in libcss/select.h */
lwc_string *css_computed_own(const css_computed_style *style, const css_computed_style *above, const char *name, size_t n)
{
	lwc_string *w, *v = NULL;
	const css_env *const e = style != NULL ? style->env : NULL;
	uint32_t lo = 0, hi;

	if (e == NULL || (above != NULL && above->env == e) || lwc_intern_string(name, n, &w) != lwc_error_ok)
		return NULL;
	for (hi = e->set->n; lo < hi;) {
		const uint32_t m = (lo + hi) / 2;
		if ((uintptr_t)e->set->one[m].name < (uintptr_t)w)
			lo = m + 1;
		else
			hi = m;
	}
	if (lo < e->set->n && e->set->one[lo].name == w)
		v = e->set->one[lo].value;
	lwc_string_unref(w);
	return v;
}
