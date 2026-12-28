/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * Stylesheet preprocessor.
 *
 * LibCSS implements CSS 2.1 plus a subset of CSS 3. Modern stylesheets
 * rely on features whose absence makes whole rules (or whole sheets)
 * disappear. Before parsing, stylesheet text is rewritten into an
 * equivalent the parser understands:
 *
 *  - custom properties, and declarations with a var() in them, are
 *    taken out and put by for the cascade (select/vars.c);
 *  - @layer blocks are unwrapped and @layer statements dropped;
 *  - @supports and @container conditions are evaluated and their
 *    contents kept or discarded;
 *  - CSS nesting is flattened;
 *  - selector lists are filtered so one unsupported selector does not
 *    invalidate the rest; :is()/:where() are expanded and
 *    :not(a, b) split;
 *  - modern colour syntax (space separated rgb/hsl, hwb, lab, lch,
 *    oklab, oklch, color(), color-mix()) is converted to rgba();
 *  - calc(), min(), max() and clamp() are folded where possible;
 *  - @keyframes and other unsupported blocks are removed.
 */

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <libcss/select.h>
#include <libcss/libcss.h>

#include "parse/preprocess.h"

/* Limits guarding against pathological input */
#define PP_MAX_DEPTH 24
#define PP_MAX_VAR_DEPTH 16
#define PP_MAX_SELECTORS 256
#define PP_MAX_GLOBAL_VARS 16384

static int pp_vw = 1280;
static int pp_vh = 720;

static float pp_dots = 1;		/* the screen's pixels to one of the web's */
static bool pp_dark, pp_scripts;

/* exported interface documented in libcss/stylesheet.h */
void css_preprocess_set_device(int hundredths, bool dark, bool scripts)
{
	pp_dots = hundredths / 100.0f;
	pp_dark = dark;
	pp_scripts = scripts;
}

/* exported interface documented in libcss/stylesheet.h */
void css_preprocess_set_viewport(int width, int height)
{
	if (width > 0)
		pp_vw = width;
	if (height > 0)
		pp_vh = height;
}

/* ------------------------------------------------------------------ */
/* Growable buffer */

typedef struct buf {
	char *d;
	size_t len;
	size_t cap;
	bool oom;
} buf;

static void buf_add(buf *b, const char *s, size_t n)
{
	if (b->oom || n == 0)
		return;
	if (b->len + n + 1 > b->cap) {
		size_t cap = b->cap ? b->cap : 256;
		char *d;
		while (cap < b->len + n + 1)
			cap *= 2;
		d = realloc(b->d, cap);
		if (d == NULL) {
			b->oom = true;
			return;
		}
		b->d = d;
		b->cap = cap;
	}
	memcpy(b->d + b->len, s, n);
	b->len += n;
	b->d[b->len] = '\0';
}

static void buf_str(buf *b, const char *s)
{
	buf_add(b, s, strlen(s));
}

static void buf_chr(buf *b, char c)
{
	buf_add(b, &c, 1);
}

static void buf_free(buf *b)
{
	free(b->d);
	b->d = NULL;
	b->len = b->cap = 0;
}

/* ------------------------------------------------------------------ */
/* Text slices and scanning */

typedef struct slice {
	const char *s;
	size_t n;
} slice;

static inline bool pp_space(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static slice sl_trim(slice x)
{
	while (x.n > 0 && pp_space(x.s[0])) {
		x.s++;
		x.n--;
	}
	while (x.n > 0 && pp_space(x.s[x.n - 1]))
		x.n--;
	return x;
}

static bool sl_eq(slice x, const char *lit)
{
	size_t n = strlen(lit);
	return x.n == n && strncasecmp(x.s, lit, n) == 0;
}

static bool sl_prefix(slice x, const char *lit)
{
	size_t n = strlen(lit);
	return x.n >= n && strncasecmp(x.s, lit, n) == 0;
}

/**
 * Skip one lexical unit starting at i: a string, comment, escape,
 * bracketed group (recursively) or a single character.
 */
static size_t pp_skip_unit(const char *s, size_t len, size_t i)
{
	/* (Changed for Tropo: it called itself for each bracket within a bracket, and a page can have as many of those as it likes) */
	char want[64];
	int n = 0;

	do {
		const char c = s[i];

		if (n > 0 && c == want[n - 1]) {
			n--;
			i++;
		} else if (c == '"' || c == '\'') {
			i++;
			while (i < len && s[i] != c && s[i] != '\n') {
				if (s[i] == '\\' && i + 1 < len)
					i++;
				i++;
			}
			i = i < len ? i + 1 : len;
		} else if (c == '/' && i + 1 < len && s[i + 1] == '*') {
			i += 2;
			while (i + 1 < len && !(s[i] == '*' && s[i + 1] == '/'))
				i++;
			i = i + 1 < len ? i + 2 : len;
		} else if (c == '\\') {
			i = i + 2 <= len ? i + 2 : len;
		} else if (c == '(' || c == '[' || c == '{') {
			if (n == (int)sizeof(want))
				return len;
			want[n++] = c == '(' ? ')' : c == '[' ? ']' : '}';
			i++;
		} else {
			i++;
		}
	} while (n > 0 && i < len);
	return i < len ? i : len;
}

/**
 * Find the first of the characters in stop at bracket depth 0.
 */
static size_t pp_scan_to(const char *s, size_t len, size_t i,
		const char *stop)
{
	while (i < len) {
		if (s[i] != '\0' && strchr(stop, s[i]) != NULL)	/* (strchr finds the end of stop too) */
			return i;
		i = pp_skip_unit(s, len, i);
	}
	return len;
}

/** skip whitespace, comments and HTML comment tokens */
static size_t pp_skip_ws(const char *s, size_t len, size_t i)
{
	for (;;) {
		while (i < len && pp_space(s[i]))
			i++;
		if (i + 1 < len && s[i] == '/' && s[i + 1] == '*') {
			i = pp_skip_unit(s, len, i);
			continue;
		}
		if (i + 3 < len && strncmp(s + i, "<!--", 4) == 0) {
			i += 4;
			continue;
		}
		if (i + 2 < len && strncmp(s + i, "-->", 3) == 0) {
			i += 3;
			continue;
		}
		return i;
	}
}

/** split a slice at top-level occurrences of sep */
static int pp_split(slice x, char sep, slice *out, int max)
{
	size_t i = 0, start = 0;
	int n = 0;
	char stop[2] = { sep, 0 };

	while (n < max) {
		i = pp_scan_to(x.s, x.n, i, stop);
		out[n].s = x.s + start;
		out[n].n = i - start;
		out[n] = sl_trim(out[n]);
		n++;
		if (i >= x.n)
			break;
		i++;
		start = i;
	}
	return n;
}

/* ------------------------------------------------------------------ */
/* Custom property storage */

typedef struct var_entry {
	char *name;
	char *value;
} var_entry;

/** a scope of custom properties declared in one rule */
typedef struct var_frame {
	var_entry *v;
	int n, cap;
	struct var_frame *parent;
} var_frame;

/** process-wide variables: root-like first, then any other rule */
static var_entry *global_root;
static int global_root_n, global_root_cap;
static var_entry *global_any;
static int global_any_n, global_any_cap;

static char *pp_strndup(const char *s, size_t n)
{
	char *d = malloc(n + 1);
	if (d != NULL) {
		memcpy(d, s, n);
		d[n] = '\0';
	}
	return d;
}

static var_entry *var_find(var_entry *v, int n, slice name)
{
	int i;
	/* latest definition wins */
	for (i = n - 1; i >= 0; i--) {
		if (strlen(v[i].name) == name.n &&
				memcmp(v[i].name, name.s, name.n) == 0)
			return &v[i];
	}
	return NULL;
}

static void var_set(var_entry **v, int *n, int *cap, slice name,
		slice value, bool replace)
{
	var_entry *e = var_find(*v, *n, name);
	char *val;

	if (e != NULL) {
		if (!replace)
			return;
		val = pp_strndup(value.s, value.n);
		if (val == NULL)
			return;
		free(e->value);
		e->value = val;
		return;
	}
	if (*n >= *cap) {
		int ncap = *cap ? *cap * 2 : 16;
		var_entry *nv;
		if (ncap > PP_MAX_GLOBAL_VARS)
			return;
		nv = realloc(*v, ncap * sizeof(var_entry));
		if (nv == NULL)
			return;
		*v = nv;
		*cap = ncap;
	}
	(*v)[*n].name = pp_strndup(name.s, name.n);
	(*v)[*n].value = pp_strndup(value.s, value.n);
	if ((*v)[*n].name == NULL || (*v)[*n].value == NULL) {
		free((*v)[*n].name);
		free((*v)[*n].value);
		return;
	}
	(*n)++;
}

static void frame_free(var_frame *f)
{
	int i;
	for (i = 0; i < f->n; i++) {
		free(f->v[i].name);
		free(f->v[i].value);
	}
	free(f->v);
}

static const char *var_lookup(const var_frame *f, slice name)
{
	var_entry *e;

	for (; f != NULL; f = f->parent) {
		e = var_find(f->v, f->n, name);
		if (e != NULL)
			return e->value;
	}
	e = var_find(global_root, global_root_n, name);
	if (e != NULL)
		return e->value;
	e = var_find(global_any, global_any_n, name);
	if (e != NULL)
		return e->value;
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Preprocessor state */

typedef struct pp_ctx {
	const char *src;
	buf out;
	int depth;
	bool media_ok; /**< current media conditions match the device */
	bool inline_style;
	css_vars_list *vars;
	uint32_t block; /**< of the rule being written, counted from 1; 0: it has none yet */
} pp_ctx;

/** What the rule being written has to do with custom properties */
static css_vars_block *pp_block(pp_ctx *pp)
{
	if (pp->block == 0) {
		css_vars_block *b = css__vars_block_new(pp->vars);
		if (b == NULL)
			return NULL;
		b->passing = pp->inline_style;
		pp->block = pp->vars->n;
	}
	return &pp->vars->blocks[pp->block - 1];
}

/** Is there a var() in it? */
static bool pp_has_var(slice v)
{
	size_t i;

	for (i = 0; i + 5 < v.n; i++)
		if ((v.s[i] == 'v' || v.s[i] == 'V') && v.s[i + 3] == '(' && strncasecmp(v.s + i, "var(", 4) == 0)
			return true;
	return false;
}

static void pp_rules(pp_ctx *pp, slice text, slice *parent, int nparent,
		var_frame *frame);
static void pp_style_block(pp_ctx *pp, slice *sel, int nsel, slice block,
		var_frame *frame, bool emit_selectors);

/* ------------------------------------------------------------------ */
/* Conditions: media, container, supports */

/** convert a length in a media feature to px */
static bool pp_media_length(slice v, float *px)
{
	char tmp[64];
	char *end;
	float f;

	v = sl_trim(v);
	if (v.n == 0 || v.n >= sizeof(tmp))
		return false;
	memcpy(tmp, v.s, v.n);
	tmp[v.n] = '\0';
	f = strtof(tmp, &end);
	if (end == tmp)
		return false;
	if (strncasecmp(end, "em", 2) == 0 || strncasecmp(end, "rem", 3) == 0)
		f *= 16;
	else if (strncasecmp(end, "vw", 2) == 0)
		f *= pp_vw / 100.0f;
	else if (strncasecmp(end, "vh", 2) == 0)
		f *= pp_vh / 100.0f;
	else if (strncasecmp(end, "pt", 2) == 0)
		f *= 96.0f / 72.0f;
	else if (strncasecmp(end, "dppx", 4) == 0 || *end == 'x')
		f *= 96.0f;
	else if (strncasecmp(end, "dpi", 3) == 0)
		f *= 1.0f;
	*px = f;
	return true;
}

/** evaluate one media feature "(name: value)" or range form */
static bool pp_media_feature(slice f)
{
	slice parts[2];
	slice name, value;
	float v, cmp;
	size_t i;

	f = sl_trim(f);
	/* range syntax: (width >= 600px), (400px <= width < 700px) */
	for (i = 0; i < f.n; i++) {
		if (f.s[i] == '<' || f.s[i] == '>') {
			const char *s = f.s;
			size_t n = f.n;
			bool width;
			char buf2[128];
			char a[64], op1[3] = "", b2[64], op2[3] = "", c[64];
			int k;
			if (n >= sizeof(buf2))
				return true;
			memcpy(buf2, s, n);
			buf2[n] = '\0';
			k = sscanf(buf2, " %63[^<>=] %2[<>=] %63[^<>=] %2[<>=] %63s",
					a, op1, b2, op2, c);
			if (k == 3) {
				slice sa = sl_trim((slice){ a, strlen(a) });
				slice sb = sl_trim((slice){ b2, strlen(b2) });
				bool name_first = isalpha((unsigned char)sa.s[0]);
				slice nm = name_first ? sa : sb;
				slice val = name_first ? sb : sa;
				float dim;
				width = sl_prefix(nm, "width") ||
						sl_prefix(nm, "inline-size");
				if (!width && !sl_prefix(nm, "height") &&
						!sl_prefix(nm, "block-size"))
					return true;
				dim = width ? pp_vw : pp_vh;
				if (!pp_media_length(val, &v))
					return true;
				if (!name_first) {
					/* "600px < width" */
					if (op1[0] == '<')
						return op1[1] == '=' ? v <= dim : v < dim;
					return op1[1] == '=' ? v >= dim : v > dim;
				}
				if (op1[0] == '<')
					return op1[1] == '=' ? dim <= v : dim < v;
				if (op1[0] == '>')
					return op1[1] == '=' ? dim >= v : dim > v;
				return fabsf(dim - v) < 0.5f;
			}
			if (k == 5) {
				slice sb = sl_trim((slice){ b2, strlen(b2) });
				float lo, hi, dim;
				if (!pp_media_length((slice){ a, strlen(a) }, &lo) ||
				    !pp_media_length((slice){ c, strlen(c) }, &hi))
					return true;
				dim = sl_prefix(sb, "height") ? pp_vh : pp_vw;
				return (op1[1] == '=' ? lo <= dim : lo < dim) &&
					(op2[1] == '=' ? dim <= hi : dim < hi);
			}
			return true;
		}
	}

	if (pp_split(f, ':', parts, 2) < 2) {
		/* boolean feature */
		/* (it is worked with a finger, which can't hover; and nothing on a page moves by itself) */
		if (sl_eq(f, "color") || sl_eq(f, "pointer") || sl_eq(f, "any-pointer") || sl_eq(f, "prefers-reduced-motion"))
			return true;
		if (sl_eq(f, "scripting"))
			return pp_scripts;
		if (sl_eq(f, "grid") || sl_eq(f, "hover") || sl_eq(f, "any-hover") ||
				sl_eq(f, "prefers-contrast") ||
				sl_eq(f, "forced-colors") ||
				sl_eq(f, "inverted-colors"))
			return false;
		return true;
	}
	name = parts[0];
	value = parts[1];

	if (sl_eq(name, "prefers-color-scheme"))
		return sl_eq(value, pp_dark ? "dark" : "light");
	if (sl_eq(name, "prefers-reduced-motion"))
		return sl_eq(value, "reduce");
	if (sl_eq(name, "prefers-contrast") || sl_eq(name, "forced-colors") ||
			sl_eq(name, "prefers-reduced-transparency") ||
			sl_eq(name, "prefers-reduced-data"))
		return sl_eq(value, "no-preference") || sl_eq(value, "none");
	if (sl_eq(name, "orientation"))
		return sl_eq(value, pp_vw >= pp_vh ? "landscape" : "portrait");
	if (sl_eq(name, "hover") || sl_eq(name, "any-hover"))
		return sl_eq(value, "none");
	if (sl_eq(name, "pointer") || sl_eq(name, "any-pointer"))
		return sl_eq(value, "coarse");
	if (sl_eq(name, "display-mode"))
		return sl_eq(value, "browser");
	if (sl_eq(name, "scripting"))
		return sl_eq(value, pp_scripts ? "enabled" : "none");

	if (!pp_media_length(value, &v))
		return true;
	if (sl_eq(name, "min-width") || sl_eq(name, "min-device-width") ||
			sl_eq(name, "min-inline-size"))
		return pp_vw >= v;
	if (sl_eq(name, "max-width") || sl_eq(name, "max-device-width") ||
			sl_eq(name, "max-inline-size"))
		return pp_vw <= v;
	if (sl_eq(name, "min-height") || sl_eq(name, "min-device-height"))
		return pp_vh >= v;
	if (sl_eq(name, "max-height") || sl_eq(name, "max-device-height"))
		return pp_vh <= v;
	if (sl_eq(name, "width"))
		return fabsf(pp_vw - v) < 0.5f;
	if (sl_eq(name, "height"))
		return fabsf(pp_vh - v) < 0.5f;
	cmp = 96.0f * pp_dots;
	if (sl_eq(name, "min-resolution") ||
			sl_eq(name, "-webkit-min-device-pixel-ratio") ||
			sl_eq(name, "min-device-pixel-ratio")) {
		if (!sl_eq(name, "min-resolution"))
			v *= 96.0f;
		return cmp >= v;
	}
	if (sl_eq(name, "max-resolution") ||
			sl_eq(name, "-webkit-max-device-pixel-ratio")) {
		if (!sl_eq(name, "max-resolution"))
			v *= 96.0f;
		return cmp <= v;
	}
	return true;
}

/** evaluate a media query list against the device */
/**
 * Rewrite media query range syntax, which libcss does not parse, into
 * min-/max- features: (width > 600px) -> (min-width: 600.01px).
 */
static void pp_media_prelude_out(buf *out, slice q)
{
	size_t i = 0;

	while (i < q.n) {
		if (q.s[i] == '(') {
			size_t j = i + 1;
			int depth = 1;
			bool range = false;
			while (j < q.n && depth > 0) {
				if (q.s[j] == '(')
					depth++;
				else if (q.s[j] == ')')
					depth--;
				else if (depth == 1 && (q.s[j] == '<' ||
						q.s[j] == '>'))
					range = true;
				j++;
			}
			if (range && depth == 0) {
				char tmp[128], a[64], op1[3] = "", b[64],
					op2[3] = "", c[64], res[160];
				size_t n = j - i - 2;
				int k;
				res[0] = '\0';
				if (n < sizeof(tmp)) {
					memcpy(tmp, q.s + i + 1, n);
					tmp[n] = '\0';
					k = sscanf(tmp, " %63[^<>=] %2[<>=] %63[^<>=]"
						" %2[<>=] %63s", a, op1, b, op2, c);
					if (k == 3) {
						slice sa = sl_trim((slice){ a, strlen(a) });
						slice sb = sl_trim((slice){ b, strlen(b) });
						bool nf = isalpha((unsigned char)sa.s[0]);
						slice nm = nf ? sa : sb;
						slice val = nf ? sb : sa;
						float v;
						char o = op1[0];
						bool eq = op1[1] == '=';
						const char *dim = sl_prefix(nm, "height") ||
							sl_prefix(nm, "block-size") ?
							"height" : "width";
						if (!nf)
							o = (o == '<') ? '>' : (o == '>' ? '<' : o);
						if (pp_media_length(val, &v)) {
							if (o == '<')
								snprintf(res, sizeof(res),
									"(max-%s: %.2fpx)", dim,
									eq ? v : v - 0.01f);
							else if (o == '>')
								snprintf(res, sizeof(res),
									"(min-%s: %.2fpx)", dim,
									eq ? v : v + 0.01f);
							else
								snprintf(res, sizeof(res),
									"(%s: %.2fpx)", dim, v);
						}
					} else if (k == 5) {
						slice sb = sl_trim((slice){ b, strlen(b) });
						float lo, hi;
						const char *dim = sl_prefix(sb, "height") ?
							"height" : "width";
						if (op1[0] == '<' && op2[0] == '<' &&
						    pp_media_length((slice){ a, strlen(a) }, &lo) &&
						    pp_media_length((slice){ c, strlen(c) }, &hi))
							snprintf(res, sizeof(res),
								"(min-%s: %.2fpx) and "
								"(max-%s: %.2fpx)", dim,
								op1[1] == '=' ? lo : lo + 0.01f,
								dim,
								op2[1] == '=' ? hi : hi - 0.01f);
					}
				}
				if (res[0] != '\0')
					buf_str(out, res);
				else
					buf_add(out, q.s + i, j - i);
				i = j;
				continue;
			}
		}
		buf_chr(out, q.s[i]);
		i++;
	}
}

static bool pp_media_eval(slice q)
{
	slice list[32];
	int n = pp_split(q, ',', list, 32), i;

	if (n == 1 && list[0].n == 0)
		return true;

	for (i = 0; i < n; i++) {
		slice m = list[i];
		size_t p = 0;
		bool neg = false, ok = true;

		p = pp_skip_ws(m.s, m.n, p);
		if (m.n - p >= 4 && strncasecmp(m.s + p, "not ", 4) == 0) {
			neg = true;
			p += 4;
		} else if (m.n - p >= 5 &&
				strncasecmp(m.s + p, "only ", 5) == 0) {
			p += 5;
		}
		while (p < m.n) {
			p = pp_skip_ws(m.s, m.n, p);
			if (p >= m.n)
				break;
			if (m.s[p] == '(') {
				size_t e = pp_skip_unit(m.s, m.n, p);
				slice f = { m.s + p + 1, e - p - 2 };
				if (e - p < 2)
					break;
				f = sl_trim(f);
				if (f.n > 0 && f.s[0] == '(') {
					/* nested condition */
					ok = ok && pp_media_eval(f);
				} else if (sl_prefix(f, "not ")) {
					slice g = { f.s + 4, f.n - 4 };
					g = sl_trim(g);
					if (g.n > 1 && g.s[0] == '(')
						g = (slice){ g.s + 1, g.n - 2 };
					ok = ok && !pp_media_feature(g);
				} else {
					ok = ok && pp_media_feature(f);
				}
				p = e;
			} else {
				size_t e = p;
				slice w;
				while (e < m.n && !pp_space(m.s[e]) &&
						m.s[e] != '(')
					e++;
				w = (slice){ m.s + p, e - p };
				if (sl_eq(w, "and")) {
					/* conjunction */
				} else if (sl_eq(w, "or")) {
					if (ok && !neg)
						return true;
					ok = true;
				} else if (sl_eq(w, "all") || sl_eq(w, "screen")) {
					/* matches */
				} else {
					/* print, speech, tv, ... */
					ok = false;
				}
				p = e;
			}
		}
		if (ok != neg)
			return true;
	}
	return false;
}

/* exported interface documented in libcss/stylesheet.h */
bool css_media_query_matches(const char *query)
{
	slice q;
	if (query == NULL)
		return false;
	q.s = query;
	q.n = strlen(query);
	return pp_media_eval(sl_trim(q));
}

/** is a property name one LibCSS knows? */
static bool pp_known_property(slice name)
{
	static const char *const known[] = {
		"align-content", "align-items", "align-self", "background",
		"background-attachment", "background-color",
		"background-image", "background-position",
		"background-repeat", "background-size", "border",
		"border-bottom", "border-collapse", "border-color",
		"border-left", "border-radius", "border-right",
		"border-spacing", "border-style", "border-top",
		"border-width", "bottom", "box-shadow", "box-sizing",
		"clear", "clip", "color", "column-count", "column-gap",
		"columns", "content", "cursor", "direction", "display",
		"filter", "flex", "flex-basis", "flex-direction",
		"flex-flow", "flex-grow", "flex-shrink", "flex-wrap",
		"float", "font", "font-family", "font-size", "font-style",
		"font-variant", "font-weight", "gap", "grid",
		"grid-area", "grid-column", "grid-row",
		"grid-template-columns", "grid-template-rows",
		"grid-template-areas", "height", "inset",
		"justify-content", "justify-items", "left",
		"letter-spacing", "line-height", "list-style", "margin",
		"max-height", "max-width", "min-height", "min-width",
		"object-fit", "opacity", "order", "outline", "overflow",
		"overflow-x", "overflow-y", "overflow-wrap", "padding",
		"place-items", "place-content", "position", "right",
		"row-gap", "text-align", "text-decoration", "text-indent",
		"text-overflow", "text-shadow", "text-transform", "top",
		"transform", "aspect-ratio", "vertical-align",
		"visibility", "white-space", "width", "word-break",
		"word-spacing", "z-index", "border-top-left-radius",
		"border-top-right-radius", "border-bottom-left-radius",
		"border-bottom-right-radius", "pointer-events",
		"line-clamp", "-webkit-line-clamp", "object-position",
		"mask", "mask-image", "mask-size", "mask-position", "mask-repeat",
		"-webkit-mask", "-webkit-mask-image", "-webkit-mask-size",
		"transform-origin", "justify-self", "grid-auto-flow",
		"grid-auto-columns", "grid-auto-rows", "word-wrap",
		NULL
	};
	int i;

	for (i = 0; known[i] != NULL; i++) {
		if (sl_eq(name, known[i]))
			return true;
	}
	return false;
}

static bool pp_selector_supported(slice sel);

/** evaluate an @supports condition */
static bool pp_supports_eval(slice c)
{
	size_t p = 0;
	bool result = true, have = false, neg = false;
	int op = 0; /* 0 none, 1 and, 2 or */

	while (p < c.n) {
		bool v;
		slice w;
		size_t e;

		p = pp_skip_ws(c.s, c.n, p);
		if (p >= c.n)
			break;

		if (c.s[p] == '(') {
			slice inner;
			e = pp_skip_unit(c.s, c.n, p);
			if (e - p < 2)
				break;
			inner = sl_trim((slice){ c.s + p + 1, e - p - 2 });
			if (inner.n > 0 && (inner.s[0] == '(' ||
					sl_prefix(inner, "not ") ||
					sl_prefix(inner, "selector("))) {
				v = pp_supports_eval(inner);
			} else {
				slice parts[2];
				if (pp_split(inner, ':', parts, 2) == 2) {
					v = pp_known_property(parts[0]);
					/* values we cannot render */
					if (v && sl_eq(parts[0], "display") &&
					    (sl_prefix(parts[1], "subgrid") ||
					     sl_prefix(parts[1], "ruby")))
						v = false;
					if (v && sl_prefix(parts[1], "subgrid"))
						v = false;
				} else {
					v = false;
				}
			}
			p = e;
		} else {
			e = p;
			while (e < c.n && !pp_space(c.s[e]) && c.s[e] != '(')
				e++;
			w = (slice){ c.s + p, e - p };
			if (sl_eq(w, "not")) {
				neg = !neg;
				p = e;
				continue;
			}
			if (sl_eq(w, "and")) {
				op = 1;
				p = e;
				continue;
			}
			if (sl_eq(w, "or")) {
				op = 2;
				p = e;
				continue;
			}
			if (e < c.n && c.s[e] == '(') {
				size_t fe = pp_skip_unit(c.s, c.n, e);
				slice arg = sl_trim((slice){ c.s + e + 1,
						fe - e - 2 });
				if (sl_eq(w, "selector"))
					v = pp_selector_supported(arg);
				else
					v = false; /* font-tech() etc */
				p = fe;
			} else {
				v = false;
				p = e;
			}
		}

		if (neg) {
			v = !v;
			neg = false;
		}
		if (!have) {
			result = v;
			have = true;
		} else if (op == 2) {
			result = result || v;
		} else {
			result = result && v;
		}
	}
	return result;
}

/* ------------------------------------------------------------------ */
/* Selectors */

/** pseudo-classes and elements LibCSS understands */
static bool pp_pseudo_supported(slice name, bool element)
{
	static const char *const classes[] = {
		"first-child", "link", "visited", "hover", "active", "focus",
		"lang", "root", "nth-child", "nth-last-child", "nth-of-type",
		"nth-last-of-type", "last-child", "first-of-type",
		"last-of-type", "only-child", "only-of-type", "empty",
		"target", "enabled", "disabled", "checked", "not",
		"first-line", "first-letter", "before", "after", NULL
	};
	static const char *const elements[] = {
		"first-line", "first-letter", "before", "after", NULL
	};
	const char *const *list = element ? elements : classes;
	int i;

	for (i = 0; list[i] != NULL; i++) {
		if (sl_eq(name, list[i]))
			return true;
	}
	return false;
}

/**
 * Rewrite a single complex selector (no top-level commas) so LibCSS can
 * parse it, appending the result(s) to out as a comma separated list.
 *
 * \return number of selectors written (0 if unsupported)
 */
static int pp_selector_rewrite(slice sel, buf *out, int budget);

/**
 * Expand the first :is()/:where()/:matches()/:any() in sel.
 */
static int pp_selector_expand(slice sel, size_t at, size_t name_len,
		size_t close, buf *out, int budget)
{
	slice args[64];
	slice inner = { sel.s + at + name_len + 1,
			close - (at + name_len + 1) - 1 };
	int n = pp_split(inner, ',', args, 64);
	int i, written = 0;

	for (i = 0; i < n && written < budget; i++) {
		buf tmp = { 0 };
		slice arg = args[i];
		int w;
		/* forgiving list: skip empties */
		if (arg.n == 0)
			continue;
		buf_add(&tmp, sel.s, at);
		/* complex arguments are only exact at the start of the
		 * selector or after a combinator */
		buf_add(&tmp, arg.s, arg.n);
		buf_add(&tmp, sel.s + close, sel.n - close);
		if (tmp.oom) {
			buf_free(&tmp);
			return written;
		}
		w = pp_selector_rewrite((slice){ tmp.d, tmp.len }, out,
				budget - written);
		written += w;
		buf_free(&tmp);
	}
	return written;
}

static int pp_selector_rewrite(slice sel, buf *out, int budget)
{
	size_t i = 0;
	buf res = { 0 };

	sel = sl_trim(sel);
	if (sel.n == 0 || budget <= 0)
		return 0;

	while (i < sel.n) {
		char c = sel.s[i];

		if (c == '[') {
			/* attribute selector: strip case-sensitivity flags */
			size_t e = pp_skip_unit(sel.s, sel.n, i);
			size_t k = e - 1;
			size_t start = i;
			if (e - i >= 2) {
				size_t j = k;
				while (j > start && pp_space(sel.s[j - 1]))
					j--;
				if (j > start + 2 &&
				    (sel.s[j - 1] == 'i' || sel.s[j - 1] == 's' ||
				     sel.s[j - 1] == 'I' || sel.s[j - 1] == 'S') &&
				    pp_space(sel.s[j - 2])) {
					buf_add(&res, sel.s + i, j - 2 - i);
					buf_chr(&res, ']');
					i = e;
					continue;
				}
			}
			buf_add(&res, sel.s + i, e - i);
			i = e;
			continue;
		}

		if (c == '"' || c == '\'' || c == '\\') {
			size_t e = pp_skip_unit(sel.s, sel.n, i);
			buf_add(&res, sel.s + i, e - i);
			i = e;
			continue;
		}

		if (c == ':') {
			bool element = (i + 1 < sel.n && sel.s[i + 1] == ':');
			size_t ns = i + (element ? 2 : 1), ne = ns;
			slice name;

			while (ne < sel.n && (isalnum((unsigned char)sel.s[ne]) ||
					sel.s[ne] == '-' || sel.s[ne] == '_'))
				ne++;
			name = (slice){ sel.s + ns, ne - ns };

			if (!element && ne < sel.n && sel.s[ne] == '(' &&
			    (sl_eq(name, "is") || sl_eq(name, "where") ||
			     sl_eq(name, "matches") || sl_eq(name, "-webkit-any") ||
			     sl_eq(name, "-moz-any"))) {
				size_t close = pp_skip_unit(sel.s, sel.n, ne);
				/* rebuild the selector with what we have so
				 * far and expand the function */
				buf whole = { 0 };
				int w;
				buf_add(&whole, res.d ? res.d : "", res.len);
				buf_add(&whole, sel.s + i, sel.n - i);
				if (whole.oom) {
					buf_free(&whole);
					buf_free(&res);
					return 0;
				}
				w = pp_selector_expand(
					(slice){ whole.d, whole.len }, res.len,
					(ne - i), res.len + (close - i), out,
					budget);
				buf_free(&whole);
				buf_free(&res);
				return w;
			}

			if (!element && ne < sel.n && sel.s[ne] == '(' &&
					sl_eq(name, "not")) {
				size_t close = pp_skip_unit(sel.s, sel.n, ne);
				slice args[16];
				slice inner = { sel.s + ne + 1, close - ne - 2 };
				int n = pp_split(inner, ',', args, 16), k;
				for (k = 0; k < n; k++) {
					size_t j;
					bool simple = true;
					/* :not() only takes simple selectors */
					for (j = 0; j < args[k].n; j++) {
						char ch = args[k].s[j];
						if (pp_space(ch) || ch == '>' ||
						    ch == '+' || ch == '~' ||
						    ch == ':' || ch == '(') {
							simple = ch == ':' &&
								j == 0;
							if (!simple)
								break;
						}
					}
					if (!simple || args[k].n == 0) {
						buf_free(&res);
						return 0;
					}
					/* (whoever has the document marks a field that something is in) */
					if (sl_eq(args[k], ":placeholder-shown")) {
						buf_str(&res, "[tropo-typed]");
						continue;
					}
					buf_str(&res, ":not(");
					if (sl_eq(args[k], ":focus-within") ||
					    sl_eq(args[k], ":focus-visible"))
						buf_str(&res, ":focus");
					else
						buf_add(&res, args[k].s,
								args[k].n);
					buf_chr(&res, ')');
				}
				i = close;
				continue;
			}

			/* map near-equivalents */
			if (!element && (sl_eq(name, "focus-visible") ||
					sl_eq(name, "focus-within"))) {
				buf_str(&res, ":focus");
				i = ne;
				continue;
			}
			if (!element && sl_eq(name, "placeholder-shown")) {
				buf_str(&res, "[placeholder]:not([tropo-typed])");
				i = ne;
				continue;
			}
			if (!element && sl_eq(name, "any-link")) {
				buf_str(&res, ":link");
				i = ne;
				continue;
			}
			if (!element && (sl_eq(name, "hover") ||
					sl_eq(name, "active"))) {
				buf_add(&res, sel.s + i, ne - i);
				i = ne;
				continue;
			}

			if (!pp_pseudo_supported(name, element)) {
				buf_free(&res);
				return 0;
			}
			if (ne < sel.n && sel.s[ne] == '(') {
				size_t close = pp_skip_unit(sel.s, sel.n, ne);
				slice arg = { sel.s + ne + 1, close - ne - 2 };
				/* nth-child(An+B of S) is unsupported */
				if (arg.n > 3) {
					size_t j;
					for (j = 0; j + 3 < arg.n; j++) {
						if (strncasecmp(arg.s + j,
							" of ", 4) == 0) {
							buf_free(&res);
							return 0;
						}
					}
				}
				buf_add(&res, sel.s + i, close - i);
				i = close;
			} else {
				buf_add(&res, sel.s + i, ne - i);
				i = ne;
			}
			continue;
		}

		if (c == '&') {
			/* stray nesting selector with no parent */
			buf_free(&res);
			return 0;
		}

		buf_chr(&res, c);
		i++;
	}

	if (res.oom || res.len == 0) {
		buf_free(&res);
		return 0;
	}
	if (out->len > 0 && out->d[out->len - 1] != ',')
		buf_chr(out, ',');
	buf_add(out, res.d, res.len);
	buf_free(&res);
	return 1;
}

static bool pp_selector_supported(slice sel)
{
	buf tmp = { 0 };
	int n = pp_selector_rewrite(sel, &tmp, 1);
	buf_free(&tmp);
	return n > 0;
}

/**
 * Combine a parent selector list with a nested rule's selector list.
 */
static int pp_selectors_nest(slice *parent, int nparent, slice nested,
		buf *store, slice *out, int max)
{
	slice kids[PP_MAX_SELECTORS];
	int nk = pp_split(nested, ',', kids, PP_MAX_SELECTORS);
	int p, k, n = 0;
	size_t *offsets = malloc(sizeof(size_t) * (max + 1));
	size_t *lens = malloc(sizeof(size_t) * (max + 1));

	if (offsets == NULL || lens == NULL) {
		free(offsets);
		free(lens);
		return 0;
	}

	for (p = 0; p < nparent; p++) {
		for (k = 0; k < nk && n < max; k++) {
			slice kid = kids[k];
			size_t start = store->len, j;
			bool amp = false;

			for (j = 0; j < kid.n; j++) {
				if (kid.s[j] == '&') {
					amp = true;
					break;
				}
			}
			if (amp) {
				for (j = 0; j < kid.n; j++) {
					if (kid.s[j] == '&')
						buf_add(store, parent[p].s,
								parent[p].n);
					else
						buf_chr(store, kid.s[j]);
				}
			} else {
				buf_add(store, parent[p].s, parent[p].n);
				buf_chr(store, ' ');
				buf_add(store, kid.s, kid.n);
			}
			offsets[n] = start;
			lens[n] = store->len - start;
			n++;
		}
	}
	/* store may have moved; resolve slices at the end */
	for (k = 0; k < n; k++) {
		out[k].s = store->d + offsets[k];
		out[k].n = lens[k];
	}
	free(offsets);
	free(lens);
	return store->oom ? 0 : n;
}

/** The states that a selector goes by. (Those in a :not() are as good as false, all but "checked") */
static unsigned pp_states(slice sel, bool *active)
{
	unsigned r = 0;
	int in = 0;

	*active = false;
	for (size_t i = 0; i < sel.n; i++) {
		const char c = sel.s[i];
		const size_t left = sel.n - i;
		if (c == '\\') {
			i++;
			continue;
		}
		if (c == '(')
			in += in > 0 || (i >= 4 && strncasecmp(sel.s + i - 4, ":not", 4) == 0);
		else if (c == ')' && in > 0)
			in--;
		if (c != ':')
			continue;
#define IS(w) (left > sizeof(w) - 1 && strncasecmp(sel.s + i + 1, w, sizeof(w) - 1) == 0)
		if (IS("checked"))
			r |= CSS_MINDS_CHECKED;
		else if (IS("target"))
			r |= CSS_MINDS_TARGET;
		else if (IS("placeholder-shown"))
			r |= CSS_MINDS_TYPED;
		else if (in == 0 && (IS("hover") || IS("focus")))
			r |= CSS_MINDS_TOUCH;
		else if (in == 0 && IS("active"))
			*active = true;
#undef IS
	}
	return r;
}

/** write a selector list to the output, filtering unsupported ones */
static bool pp_emit_selectors(pp_ctx *pp, slice *sel, int nsel, bool reveals)
{
	buf list = { 0 };
	int i, total = 0;

	for (i = 0; i < nsel; i++) {
		bool active;
		const unsigned states = pp_states(sel[i], &active);
		if (active || ((states & CSS_MINDS_TOUCH) && !reveals))
			continue;
		css_minds |= states;
		total += pp_selector_rewrite(sel[i], &list,
				PP_MAX_SELECTORS - total);
		if (total >= PP_MAX_SELECTORS)
			break;
	}
	if (total == 0 || list.oom) {
		buf_free(&list);
		return false;
	}
	buf_add(&pp->out, list.d, list.len);
	buf_free(&list);
	return true;
}

/** is a selector list "root-like" for custom property purposes? */
static bool pp_selectors_rootish(slice *sel, int nsel)
{
	int i;

	for (i = 0; i < nsel; i++) {
		if (sl_eq(sel[i], ":root") || sl_eq(sel[i], "html") ||
				sl_eq(sel[i], "*") || sl_eq(sel[i], ":host") ||
				sl_eq(sel[i], "body") ||
				sl_eq(sel[i], "::backdrop") ||
				sl_eq(sel[i], ":where(:root)") ||
				sl_eq(sel[i], ":root, :host"))
			return true;
	}
	return false;
}

/* ------------------------------------------------------------------ */
/* Values */

static bool pp_subst_vars(slice v, const var_frame *frame, buf *out,
		int depth);

/**
 * Substitute var() and env() references in a value.
 *
 * \return false if a reference could not be resolved
 */
static bool pp_subst_vars(slice v, const var_frame *frame, buf *out,
		int depth)
{
	size_t i = 0, last = 0;

	if (depth > PP_MAX_VAR_DEPTH)
		return false;

	while (i < v.n) {
		char c = v.s[i];
		bool is_var = false, is_env = false;

		if (c == '"' || c == '\'' || (c == '/' && i + 1 < v.n &&
				v.s[i + 1] == '*')) {
			i = pp_skip_unit(v.s, v.n, i);
			continue;
		}
		if ((c == 'v' || c == 'V') && i + 4 <= v.n &&
				strncasecmp(v.s + i, "var(", 4) == 0 &&
				(i == 0 || !(isalnum((unsigned char)v.s[i - 1]) ||
					v.s[i - 1] == '-')))
			is_var = true;
		if ((c == 'e' || c == 'E') && i + 4 <= v.n &&
				strncasecmp(v.s + i, "env(", 4) == 0 &&
				(i == 0 || !(isalnum((unsigned char)v.s[i - 1]) ||
					v.s[i - 1] == '-')))
			is_env = true;

		if (is_var || is_env) {
			size_t open = i + 3;
			size_t close = pp_skip_unit(v.s, v.n, open);
			slice inner = { v.s + open + 1,
					close > open + 1 ? close - open - 2 : 0 };
			size_t comma = pp_scan_to(inner.s, inner.n, 0, ",");
			slice name = sl_trim((slice){ inner.s, comma });
			const char *val = NULL;

			buf_add(out, v.s + last, i - last);

			if (is_var)
				val = var_lookup(frame, name);
			if (val != NULL) {
				slice sv = sl_trim((slice){ val, strlen(val) });
				if (!pp_subst_vars(sv, frame, out, depth + 1))
					return false;
			} else if (comma < inner.n) {
				slice fb = sl_trim((slice){ inner.s + comma + 1,
						inner.n - comma - 1 });
				if (!pp_subst_vars(fb, frame, out, depth + 1))
					return false;
			} else if (is_env) {
				buf_str(out, "0px");
			} else {
				return false;
			}
			i = close;
			last = i;
			continue;
		}
		i++;
	}
	buf_add(out, v.s + last, v.n - last);
	return true;
}

/*
 * calc() evaluation. (Changed for Tropo: what is part of something and what isn't can be added up, "calc(100% - 2rem)", and compared,
 * "min(100%, 40em)"; and rem is what the page has made it.)
 *
 * A value is a number, or a length: so much of a unit and, if part, so many percent.
 */
typedef struct pp_num {
	float v;
	float pct;
	bool part;
	char unit[8]; /* "" for plain numbers and for percentages by themselves */
} pp_num;

/* How big the page's own letters are ("html { font-size: 62.5% }"), in its pixels: rem */
static float pp_rem = 16;

/* exported interface documented in libcss/stylesheet.h */
void css_preprocess_site(const char *host)
{
	static char last[80];

	if (strncmp(last, host, sizeof(last) - 1) == 0)
		return;
	snprintf(last, sizeof(last), "%s", host);
	pp_rem = 16;
}

static bool pp_calc_sum(const char **p, const char *end, pp_num *out, int depth);
static bool pp_calc_minmax(const char **p, const char *end, int kind, pp_num *out, int depth);

static void pp_calc_ws(const char **p, const char *end)
{
	while (*p < end && pp_space(**p))
		(*p)++;
}

/** convert a unit to px if possible (what goes by the letters around it assumes 16px) */
static bool pp_unit_to_px(pp_num *n)
{
	const char *u = n->unit;
	float f;

	if (u[0] == '\0' || strcmp(u, "px") == 0)
		f = 1;
	else if (strcasecmp(u, "rem") == 0)
		f = pp_rem;
	else if (strcasecmp(u, "em") == 0)
		f = 16;
	else if (strcasecmp(u, "vw") == 0 || strcasecmp(u, "svw") == 0 ||
			strcasecmp(u, "dvw") == 0 || strcasecmp(u, "lvw") == 0 || strcasecmp(u, "vi") == 0)
		f = pp_vw / 100.0f;
	else if (strcasecmp(u, "vh") == 0 || strcasecmp(u, "svh") == 0 ||
			strcasecmp(u, "dvh") == 0 || strcasecmp(u, "lvh") == 0 || strcasecmp(u, "vb") == 0)
		f = pp_vh / 100.0f;
	else if (strcasecmp(u, "vmin") == 0)
		f = (pp_vw < pp_vh ? pp_vw : pp_vh) / 100.0f;
	else if (strcasecmp(u, "vmax") == 0)
		f = (pp_vw > pp_vh ? pp_vw : pp_vh) / 100.0f;
	else if (strcasecmp(u, "pt") == 0)
		f = 96.0f / 72.0f;
	else if (strcasecmp(u, "pc") == 0)
		f = 16;
	else if (strcasecmp(u, "in") == 0)
		f = 96;
	else if (strcasecmp(u, "cm") == 0)
		f = 96.0f / 2.54f;
	else if (strcasecmp(u, "mm") == 0)
		f = 96.0f / 25.4f;
	else if (strcasecmp(u, "q") == 0)
		f = 96.0f / 101.6f;
	else if (strcasecmp(u, "ch") == 0 || strcasecmp(u, "ex") == 0)
		f = 8;
	else if (strcasecmp(u, "lh") == 0 || strcasecmp(u, "rlh") == 0)
		f = 24;
	else
		return false;
	if (u[0] != '\0') {
		n->v *= f;
		strcpy(n->unit, "px");
	}
	return true;
}

/** Is it a number and nothing else? */
static bool pp_num_plain(const pp_num *n)
{
	return n->unit[0] == '\0' && !n->part;
}

static bool pp_calc_value(const char **p, const char *end, pp_num *out, int depth)
{
	static const struct { const char *name; int kind; } fns[] = { { "calc(", 3 }, { "-webkit-calc(", 3 }, { "min(", 0 }, { "max(", 1 }, { "clamp(", 2 } };
	char num[40], *e;
	size_t k = 0;

	pp_calc_ws(p, end);
	if (*p >= end || depth > 24)
		return false;
	for (size_t i = 0; i <= sizeof(fns) / sizeof(fns[0]); i++) {
		const char *const name = i == 0 ? "(" : fns[i - 1].name;
		const size_t n = strlen(name);

		if ((size_t)(end - *p) <= n || strncasecmp(*p, name, n) != 0)
			continue;
		*p += n;
		if (i > 0 && fns[i - 1].kind < 3)
			return pp_calc_minmax(p, end, fns[i - 1].kind, out, depth + 1);
		if (!pp_calc_sum(p, end, out, depth + 1))
			return false;
		pp_calc_ws(p, end);
		if (*p >= end || **p != ')')
			return false;
		(*p)++;
		return true;
	}
	/* (its text isn't ended: only as much of it is looked at as there is) */
	while (k < sizeof(num) - 1 && *p + k < end && (isdigit((unsigned char)(*p)[k]) || (*p)[k] == '.' ||
			((*p)[k] == '-' || (*p)[k] == '+' ? k == 0 || (k > 1 && ((*p)[k - 1] | 32) == 'e') :
			((*p)[k] | 32) == 'e' && k > 0 && *p + k + 1 < end && (isdigit((unsigned char)(*p)[k + 1]) ||
					(((*p)[k + 1] == '-' || (*p)[k + 1] == '+') && *p + k + 2 < end && isdigit((unsigned char)(*p)[k + 2]))))))
		k++;
	memcpy(num, *p, k);
	num[k] = '\0';
	*out = (pp_num){ .v = strtof(num, &e) };
	if (e == num || !(fabsf(out->v) < 1e7f))
		return false;
	*p += e - num;
	if (*p < end && **p == '%') {
		out->pct = out->v;
		out->part = true;
		out->v = 0;
		(*p)++;
		return true;
	}
	k = 0;
	while (*p < end && isalpha((unsigned char)**p) && k < 7)
		out->unit[k++] = *(*p)++;
	out->unit[k] = '\0';
	return *p >= end || !isalnum((unsigned char)**p);
}

/** make a and b compatible for addition */
static bool pp_calc_unify(pp_num *a, pp_num *b)
{
	/* adding 0 of anything */
	if (pp_num_plain(a) && a->v == 0.0f && !pp_num_plain(b)) {
		strcpy(a->unit, b->unit);
		return true;
	}
	if (pp_num_plain(b) && b->v == 0.0f && !pp_num_plain(a)) {
		strcpy(b->unit, a->unit);
		return true;
	}
	if (pp_num_plain(a) != pp_num_plain(b))
		return false;
	if (strcasecmp(a->unit, b->unit) == 0)
		return true;
	/* (a percentage by itself takes on any) */
	if (a->unit[0] == '\0') {
		strcpy(a->unit, b->unit);
		return true;
	}
	if (b->unit[0] == '\0') {
		strcpy(b->unit, a->unit);
		return true;
	}
	return pp_unit_to_px(a) && pp_unit_to_px(b);
}

static bool pp_calc_product(const char **p, const char *end, pp_num *out, int depth)
{
	pp_num r;

	if (!pp_calc_value(p, end, out, depth))
		return false;
	for (;;) {
		const char *save = *p;
		char op;
		float by;

		pp_calc_ws(p, end);
		if (*p >= end || (**p != '*' && **p != '/')) {
			*p = save;
			return true;
		}
		op = *(*p)++;
		if (!pp_calc_value(p, end, &r, depth))
			return false;
		if (op == '*' && pp_num_plain(out)) {
			by = out->v;
			*out = r;
		} else if (!pp_num_plain(&r)) {
			return false;
		} else if (op == '/') {
			if (r.v == 0.0f)
				return false;
			by = 1 / r.v;
		} else {
			by = r.v;
		}
		out->v *= by;
		out->pct *= by;
	}
}

static bool pp_calc_sum(const char **p, const char *end, pp_num *out, int depth)
{
	pp_num r;

	if (!pp_calc_product(p, end, out, depth))
		return false;
	for (;;) {
		const char *save = *p;
		char op;

		pp_calc_ws(p, end);
		if (*p >= end || (**p != '+' && **p != '-')) {
			*p = save;
			return true;
		}
		op = *(*p)++;
		if (!pp_calc_product(p, end, &r, depth))
			return false;
		if (!pp_calc_unify(out, &r))
			return false;
		out->v = op == '+' ? out->v + r.v : out->v - r.v;
		out->pct = op == '+' ? out->pct + r.pct : out->pct - r.pct;
		out->part |= r.part;
	}
}

/** What a value comes to, for being compared: what is part of something is taken to be part of the screen's width */
static bool pp_num_worth(pp_num n, float *worth)
{
	if (n.unit[0] != '\0' && !pp_unit_to_px(&n))
		return false;
	*worth = n.v + (n.part ? n.pct * pp_vw / 100.0f : 0);
	return true;
}

/** evaluate min()/max()/clamp() argument lists: the outcome is one of them, as it is */
static bool pp_calc_minmax(const char **p, const char *end, int kind, pp_num *out, int depth)
{
	pp_num vals[8];
	float worth[8];
	int n = 0, i, best = 0;

	for (;;) {
		if (n >= 8 || !pp_calc_sum(p, end, &vals[n], depth) || !pp_num_worth(vals[n], &worth[n]))
			return false;
		n++;
		pp_calc_ws(p, end);
		if (*p < end && **p == ',') {
			(*p)++;
			continue;
		}
		if (*p < end && **p == ')') {
			(*p)++;
			break;
		}
		return false;
	}
	for (i = 1; i < n; i++) {
		if (pp_num_plain(&vals[0]) != pp_num_plain(&vals[i]) && worth[0] != 0 && worth[i] != 0)
			return false;
	}
	if (kind == 2) {
		if (n != 3)
			return false;
		best = worth[1] > worth[2] ? 2 : 1;
		if (worth[best] < worth[0])
			best = 0;
	} else {
		for (i = 1; i < n; i++)
			if (kind == 0 ? worth[i] < worth[best] : worth[i] > worth[best])
				best = i;
	}
	*out = vals[best];
	return true;
}

/** Properties whose lengths the parser makes, and not only takes as they are written: they can be so many percent and pixels in one */
static bool pp_mixes(slice name)
{
	static const char *const names[] = { "width", "min-width", "max-width", "height", "min-height", "max-height", "margin", "margin-top",
		"margin-right", "margin-bottom", "margin-left", "padding", "padding-top", "padding-right", "padding-bottom", "padding-left", "top",
		"right", "bottom", "left", "flex", "flex-basis", "text-indent", "font-size", "background-position", "vertical-align" };

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (sl_eq(name, names[i]))
			return true;
	return false;
}

/** write a number compactly */
static bool pp_emit_num(buf *out, pp_num n, bool mixes)
{
	char tmp[64];
	const char *unit = n.unit;
	float v = n.v;

	if (n.part && fabsf(v) >= 0.0005f) {
		if (!pp_unit_to_px(&n))
			return false;
		if (mixes)
			snprintf(tmp, sizeof(tmp), "0mix%08x", (unsigned)css_mix(n.pct, n.v));
		else
			snprintf(tmp, sizeof(tmp), "calc(%.3f%% %c %.3fpx)", n.pct, n.v < 0 ? '-' : '+', fabsf(n.v));
		buf_str(out, tmp);
		return true;
	}
	if (n.part) {
		v = n.pct;
		unit = "%";
	}
	if (fabsf(v - roundf(v)) < 0.0005f)
		snprintf(tmp, sizeof(tmp), "%d%s", (int)roundf(v), unit);
	else
		snprintf(tmp, sizeof(tmp), "%.3f%s", v, unit);
	buf_str(out, tmp);
	return true;
}

/**
 * Rewrite a (var-substituted) value: fold math functions and convert
 * modern colour syntax.
 */
static void pp_rewrite_value(slice v, buf *out, bool mixes)
{
	size_t i = 0, last = 0;

	while (i < v.n) {
		char c = v.s[i];
		size_t ne;
		slice fname;

		if (c == '"' || c == '\'') {
			i = pp_skip_unit(v.s, v.n, i);
			continue;
		}
		if (!isalpha((unsigned char)c) && c != '-') {
			i++;
			continue;
		}
		if (i > 0 && (isalnum((unsigned char)v.s[i - 1]) ||
				v.s[i - 1] == '-' || v.s[i - 1] == '#')) {
			i++;
			continue;
		}
		ne = i;
		while (ne < v.n && (isalnum((unsigned char)v.s[ne]) ||
				v.s[ne] == '-'))
			ne++;
		fname = (slice){ v.s + i, ne - i };
		if (ne >= v.n || v.s[ne] != '(') {
			i = ne;
			continue;
		}

		if (sl_eq(fname, "url")) {
			i = pp_skip_unit(v.s, v.n, ne);
			continue;
		}

		if (sl_eq(fname, "calc") || sl_eq(fname, "-webkit-calc") ||
				sl_eq(fname, "min") || sl_eq(fname, "max") ||
				sl_eq(fname, "clamp")) {
			size_t close = pp_skip_unit(v.s, v.n, ne);
			const char *p = v.s + ne + 1;
			const char *end = v.s + close;
			pp_num n;
			bool ok;

			if (sl_eq(fname, "calc") || sl_eq(fname, "-webkit-calc")) {
				ok = pp_calc_sum(&p, end, &n, 0);
				pp_calc_ws(&p, end);
				ok = ok && p == end - 1 && *p == ')';
			} else {
				int kind = sl_eq(fname, "min") ? 0 :
						(sl_eq(fname, "max") ? 1 : 2);
				ok = pp_calc_minmax(&p, end, kind, &n, 0) &&
						p == end;
			}
			if (ok) {
				buf_add(out, v.s + last, i - last);
				if (!pp_emit_num(out, n, mixes))
					buf_add(out, v.s + i, close - i);
				last = i = close;
			} else {
				i = close;
			}
			continue;
		}

		if (sl_eq(fname, "rgb") || sl_eq(fname, "rgba") ||
				sl_eq(fname, "hsl") || sl_eq(fname, "hsla") ||
				sl_eq(fname, "hwb") || sl_eq(fname, "lab") ||
				sl_eq(fname, "lch") || sl_eq(fname, "oklab") ||
				sl_eq(fname, "oklch") || sl_eq(fname, "color") ||
				sl_eq(fname, "color-mix")) {
			const char *p = v.s + i;
			css_color col;
			size_t close = pp_skip_unit(v.s, v.n, ne);

			/* currentColor inside color-mix() cannot be
			 * resolved here; leave such values alone */
			if (css_parse_color_text(&p, 0xff000000, &col) &&
					p == v.s + close) {
				char tmp[64];
				unsigned a = (col >> 24) & 0xff;
				buf_add(out, v.s + last, i - last);
				if (a == 255)
					snprintf(tmp, sizeof(tmp), "#%06x",
						(unsigned)(col & 0xffffff));
				else
					snprintf(tmp, sizeof(tmp),
						"rgba(%u,%u,%u,%.3f)",
						(unsigned)((col >> 16) & 0xff),
						(unsigned)((col >> 8) & 0xff),
						(unsigned)(col & 0xff),
						a / 255.0);
				buf_str(out, tmp);
				last = i = close;
			} else {
				i = close;
			}
			continue;
		}

		i = ne;
	}
	buf_add(out, v.s + last, v.n - last);
}

/** Whether a property says how a drawing (SVG) is painted */
static bool pp_paints(slice name)
{
	static const char *const names[] = { "fill", "stroke", "stroke-width", "stroke-linecap", "stroke-linejoin", "stroke-dasharray",
		"stroke-dashoffset", "stroke-miterlimit", "stroke-opacity", "fill-opacity", "fill-rule", "clip-rule", "stop-color",
		"stop-opacity", "text-anchor" };

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (strlen(names[i]) == name.n && strncasecmp(names[i], name.s, name.n) == 0)
			return true;
	return false;
}

/** Which way a word of a background's place goes: 'x', 'y', 'c' (center), 'n' a length, 0: it is none */
static char pp_place_word(slice w)
{
	if (sl_eq(w, "left") || sl_eq(w, "right"))
		return 'x';
	if (sl_eq(w, "top") || sl_eq(w, "bottom"))
		return 'y';
	if (sl_eq(w, "center"))
		return 'c';
	if (w.n > 0 && (isdigit((unsigned char)w.s[0]) || ((w.s[0] == '.' || w.s[0] == '-' || w.s[0] == '+') && w.n > 1) || sl_prefix(w, "calc(")))
		return 'n';
	return 0;
}

/**
 * "right .75rem center": a place that is so far from an edge. The parser knows only "right center": the rest is put by as custom
 * properties, --t-dx and --t-dy, that are added when it is drawn.
 *
 * \return true if it was one, with what is left of it in out
 */
static bool pp_place(slice v, buf *out, buf *dx, buf *dy)
{
	slice w[24];
	int n = 0, from = -1, to = -1;
	const char *h = NULL, *d = NULL;
	bool center = false;

	for (size_t i = 0; i < v.n;) {
		size_t j = i;
		if (pp_space(v.s[i])) {
			i++;
			continue;
		}
		if (v.s[i] == ',' || n == 24)
			return false;		/* (several pictures: only the first is drawn anyhow) */
		if (v.s[i] == '/') {
			j++;
		} else {
			while (j < v.n && !pp_space(v.s[j]) && v.s[j] != '/' && v.s[j] != ',')
				j = v.s[j] == '(' || v.s[j] == '"' || v.s[j] == '\'' ? pp_skip_unit(v.s, v.n, j) : j + 1;
		}
		w[n++] = (slice){ v.s + i, j - i };
		i = j;
	}
	for (int i = 0; i < n && to < 0; i++) {
		const bool part = pp_place_word(w[i]) != 0;
		if (part && from < 0)
			from = i;
		else if (!part && from >= 0)
			to = i;
	}
	if (from >= 0 && to < 0)
		to = n;
	if (from < 0 || to - from < 3 || to - from > 4)
		return false;
	for (int i = from; i < to; i++) {
		const char k = pp_place_word(w[i]);
		if (k == 'c') {
			center = true;
		} else if (k == 'x' || k == 'y') {
			const bool far = sl_eq(w[i], "right") || sl_eq(w[i], "bottom");
			buf *const o = k == 'x' ? dx : dy;
			if (k == 'x')
				h = far ? "right" : "left";
			else
				d = far ? "bottom" : "top";
			if (i + 1 < to && pp_place_word(w[i + 1]) == 'n') {
				i++;
				if (far)
					buf_str(o, "calc(0px - ");
				buf_add(o, w[i].s, w[i].n);
				if (far)
					buf_chr(o, ')');
			}
		} else {
			return false;
		}
	}
	(void)center;
	for (int i = 0; i < from; i++) {
		buf_add(out, w[i].s, w[i].n);
		buf_chr(out, ' ');
	}
	buf_str(out, h ? h : "center");
	buf_chr(out, ' ');
	buf_str(out, d ? d : "center");
	for (int i = to; i < n; i++) {
		buf_chr(out, ' ');
		buf_add(out, w[i].s, w[i].n);
	}
	return !out->oom;
}

/**
 * Process one declaration and write it to the output.
 */
static void pp_declaration(pp_ctx *pp, slice decl, const var_frame *frame,
		bool *first)
{
	size_t colon = pp_scan_to(decl.s, decl.n, 0, ":");
	slice name, value;
	buf fin = { 0 };
	bool important = false;

	(void)frame;
	if (colon >= decl.n)
		return;
	name = sl_trim((slice){ decl.s, colon });
	value = sl_trim((slice){ decl.s + colon + 1, decl.n - colon - 1 });
	if (name.n == 0 || (name.n >= 2 && name.s[0] == '-' &&
			name.s[1] == '-'))
		return;

	/* separate !important */
	if (value.n >= 10) {
		size_t k = value.n;
		while (k > 0 && pp_space(value.s[k - 1]))
			k--;
		if (k >= 9 && strncasecmp(value.s + k - 9, "important", 9) == 0) {
			size_t j = k - 9;
			while (j > 0 && pp_space(value.s[j - 1]))
				j--;
			if (j > 0 && value.s[j - 1] == '!') {
				important = true;
				value = sl_trim((slice){ value.s, j - 1 });
			}
		}
	}

	if (pp_paints(name)) {
		/* how a drawing is painted: kept as a custom property, which comes down to what is in it just so */
		css_vars_block *b = pp_block(pp);
		char as[48];
		const int n = snprintf(as, sizeof(as), "--svg-%.*s", (int)name.n, name.s);
		for (int i = 0; i < n; i++)
			as[i] = (char)tolower((unsigned char)as[i]);
		if (b != NULL && css__vars_block_set(b, as, n, value.s, value.n, important))
			css_paints_drawings = true;
		return;
	}
	if (sl_eq(name, "appearance") || sl_eq(name, "-webkit-appearance") || sl_eq(name, "-moz-appearance")) {
		/* (who draws a control of a form: asked for when it is drawn) */
		css_vars_block *b = pp_block(pp);
		if (b != NULL)
			css__vars_block_set(b, "--t-appearance", 14, value.s, value.n, important);
		return;
	}
	if (sl_eq(name, "background-clip") || sl_eq(name, "-webkit-background-clip")) {
		/* (only what paints its letters with it is of any interest: html_redraw_letters) */
		css_vars_block *b = pp_block(pp);
		if (b != NULL)
			css__vars_block_set(b, "--t-clip", 8, value.s, value.n, important);
		return;
	}
	if (sl_eq(name, "-webkit-text-fill-color"))
		name = (slice){ "color", 5 };
	if (sl_eq(name, "tab-size") || sl_eq(name, "-moz-tab-size")) {
		css_vars_block *b = pp_block(pp);
		if (b != NULL)
			css__vars_block_set(b, "--t-tab", 7, value.s, value.n, important);
		return;
	}
	if (sl_eq(name, "text-decoration-line") || sl_eq(name, "-webkit-text-decoration"))
		name = (slice){ "text-decoration", 15 };
	if (sl_eq(name, "text-decoration") && !pp_has_var(value)) {
		/* (where a line goes is all that is known of it: not how thick it is, or whether it is dotted) */
		slice w[6];
		const int n = pp_split(value, ' ', w, 6);
		for (int i = 0; i < n && n > 1; i++) {
			w[i] = sl_trim(w[i]);
			if (sl_eq(w[i], "none") || sl_eq(w[i], "underline") || sl_eq(w[i], "line-through") || sl_eq(w[i], "overline")) {
				value = w[i];
				break;
			}
		}
	}
	if (sl_eq(name, "background-position") || sl_eq(name, "background")) {
		buf out = { 0 }, dx = { 0 }, dy = { 0 };
		if (pp_place(value, &out, &dx, &dy)) {
			css_vars_block *b = pp_block(pp);
			char *whole = malloc(name.n + out.len + 2);
			if (b != NULL && dx.len > 0)
				css__vars_block_set(b, "--t-dx", 6, dx.d, dx.len, important);
			if (b != NULL && dy.len > 0)
				css__vars_block_set(b, "--t-dy", 6, dy.d, dy.len, important);
			if (whole != NULL) {
				const size_t k = name.n + 1 + out.len;
				memcpy(whole, name.s, name.n);
				whole[name.n] = ':';
				memcpy(whole + name.n + 1, out.d, out.len);
				buf_free(&out);
				buf_free(&dx);
				buf_free(&dy);
				if (important) {
					char *more = realloc(whole, k + 12);
					if (more != NULL) {
						memcpy(more + k, " !important", 11);
						pp_declaration(pp, (slice){ more, k + 11 }, NULL, first);
						free(more);
						return;
					}
				}
				pp_declaration(pp, (slice){ whole, k }, NULL, first);
				free(whole);
				return;
			}
		}
		buf_free(&out);
		buf_free(&dx);
		buf_free(&dy);
	}
	if (pp_has_var(value)) {
		css_vars_block *b = pp_block(pp);
		if (b != NULL)
			css__vars_block_with(b, name.s, name.n, value.s, value.n, important);
		return;
	}
	pp_rewrite_value(value, &fin, pp_mixes(name));

	if (!*first)
		buf_chr(&pp->out, ';');
	*first = false;
	buf_add(&pp->out, name.s, name.n);
	buf_chr(&pp->out, ':');
	buf_add(&pp->out, fin.d ? fin.d : "", fin.len);
	if (important)
		buf_str(&pp->out, " !important");

	buf_free(&fin);
}

/** A declaration that sets a custom property is put by. False: it is another */
static bool pp_custom(pp_ctx *pp, slice decl)
{
	size_t colon = pp_scan_to(decl.s, decl.n, 0, ":");
	bool important = false;
	css_vars_block *b;
	slice nm, val;

	if (colon >= decl.n)
		return false;
	nm = sl_trim((slice){ decl.s, colon });
	if (nm.n < 3 || nm.s[0] != '-' || nm.s[1] != '-')
		return false;
	val = sl_trim((slice){ decl.s + colon + 1, decl.n - colon - 1 });
	if (val.n >= 10 && strncasecmp(val.s + val.n - 9, "important", 9) == 0) {
		size_t j = val.n - 9;
		while (j > 0 && pp_space(val.s[j - 1]))
			j--;
		if (j > 0 && val.s[j - 1] == '!') {
			val = sl_trim((slice){ val.s, j - 1 });
			important = true;
		}
	}
	b = pp_block(pp);
	if (b != NULL)
		css__vars_block_set(b, nm.s, nm.n, val.s, val.n, important);
	return true;
}

/* ------------------------------------------------------------------ */
/* Rules */

/**
 * An item inside a declaration block: a declaration or a nested rule.
 */
typedef struct pp_item {
	slice prelude; /**< declaration text, or nested rule prelude */
	slice block;   /**< nested rule block contents (n == 0: decl) */
	bool nested;
} pp_item;

/* ------------------------------------------------------------------ */
/* Animations: the end state of fill-mode forwards/both animations is  */
/* applied statically, so content revealed by an entry animation (for  */
/* example fading in from opacity: 0) is shown.                        */

#define PP_MAX_KEYFRAMES 512

static int pp_block_items(slice block, pp_item **items);

typedef struct pp_keyframes {
	char *name;
	char *final;   /**< declarations of the to / 100% keyframe */
} pp_keyframes;

static pp_keyframes kf_table[PP_MAX_KEYFRAMES];
static int kf_count;

static const char *kf_lookup(slice name)
{
	int i;

	for (i = kf_count - 1; i >= 0; i--) {
		if (strlen(kf_table[i].name) == name.n &&
		    strncmp(kf_table[i].name, name.s, name.n) == 0)
			return kf_table[i].final;
	}
	return NULL;
}

static void kf_store(slice name, slice final)
{
	int i;
	char *n, *f;

	for (i = 0; i < kf_count; i++) {
		if (strlen(kf_table[i].name) == name.n &&
		    strncmp(kf_table[i].name, name.s, name.n) == 0) {
			f = pp_strndup(final.s, final.n);
			if (f != NULL) {
				free(kf_table[i].final);
				kf_table[i].final = f;
			}
			return;
		}
	}
	if (kf_count >= PP_MAX_KEYFRAMES)
		return;
	n = pp_strndup(name.s, name.n);
	f = pp_strndup(final.s, final.n);
	if (n == NULL || f == NULL) {
		free(n);
		free(f);
		return;
	}
	kf_table[kf_count].name = n;
	kf_table[kf_count].final = f;
	kf_count++;
}


/** record the final keyframe of every @keyframes rule in text */
static void kf_scan(slice text)
{
	size_t i = 0;

	while (i < text.n) {
		const char *at = memchr(text.s + i, '@', text.n - i);
		size_t p, ne, open, close;
		slice name, block;

		if (at == NULL)
			break;
		p = at - text.s + 1;
		i = p;
		if (text.n - p > 10 && strncasecmp(text.s + p, "-webkit-", 8) == 0)
			p += 8;
		if (text.n - p < 10 || strncasecmp(text.s + p, "keyframes", 9) != 0)
			continue;
		p += 9;
		while (p < text.n && pp_space(text.s[p]))
			p++;
		ne = p;
		while (ne < text.n && !pp_space(text.s[ne]) && text.s[ne] != '{')
			ne++;
		name = (slice){ text.s + p, ne - p };
		if (name.n > 1 && (name.s[0] == '"' || name.s[0] == '\'')) {
			name.s++;
			name.n -= 2;
		}
		open = pp_scan_to(text.s, text.n, ne, "{");
		if (open >= text.n)
			break;
		close = pp_skip_unit(text.s, text.n, open);
		block = (slice){ text.s + open + 1,
				close > open + 1 ? close - open - 2 : 0 };
		i = close;
		{
			pp_item *items = NULL;
			int n = pp_block_items(block, &items), k;
			slice final = { NULL, 0 };
			for (k = 0; k < n; k++) {
				slice sels[8];
				int ns, j;
				if (!items[k].nested)
					continue;
				ns = pp_split(items[k].prelude, ',', sels, 8);
				for (j = 0; j < ns; j++) {
					slice t = sl_trim(sels[j]);
					if (sl_eq(t, "to") || sl_eq(t, "100%"))
						final = items[k].block;
				}
			}
			if (final.s != NULL && name.n > 0)
				kf_store(name, final);
			free(items);
		}
	}
}

/**
 * Find the keyframes of a rule's forwards/both animations.
 *
 * 
eturn number of keyframe declaration blocks written to out
 */
static int kf_rule_finals(const pp_item *items, int n,
		const char **out, int max)
{
	slice names[8];
	int nnames = 0, k, count = 0;
	bool fill = false, infinite = false;

	for (k = 0; k < n; k++) {
		size_t colon;
		slice nm, val;
		if (items[k].nested)
			continue;
		colon = pp_scan_to(items[k].prelude.s, items[k].prelude.n, 0,
				":");
		if (colon >= items[k].prelude.n)
			continue;
		nm = sl_trim((slice){ items[k].prelude.s, colon });
		val = sl_trim((slice){ items[k].prelude.s + colon + 1,
				items[k].prelude.n - colon - 1 });
		if (sl_eq(nm, "animation") || sl_eq(nm, "-webkit-animation") ||
		    sl_eq(nm, "animation-name") ||
		    sl_eq(nm, "-webkit-animation-name")) {
			slice parts[8];
			int np = pp_split(val, ',', parts, 8), j;
			nnames = 0;
			for (j = 0; j < np; j++) {
				/* each word may be the animation's name */
				const char *w = parts[j].s;
				const char *e = parts[j].s + parts[j].n;
				while (w < e) {
					const char *we;
					while (w < e && pp_space(*w))
						w++;
					we = w;
					while (we < e && !pp_space(*we))
						we++;
					if (we > w) {
						slice word = { w, we - w };
						if (sl_eq(word, "forwards") ||
						    sl_eq(word, "both"))
							fill = true;
						else if (sl_eq(word, "infinite"))
							infinite = true;
						else if (kf_lookup(word) &&
								nnames < 8)
							names[nnames++] = word;
					}
					w = we;
				}
			}
		} else if (sl_eq(nm, "animation-fill-mode") ||
			   sl_eq(nm, "-webkit-animation-fill-mode")) {
			if (strncasecmp(val.s, "forwards", 8) == 0 ||
			    strncasecmp(val.s, "both", 4) == 0)
				fill = true;
		} else if (sl_eq(nm, "animation-iteration-count")) {
			if (strncasecmp(val.s, "infinite", 8) == 0)
				infinite = true;
		}
	}
	if (!fill || infinite)
		return 0;
	for (k = 0; k < nnames && count < max; k++) {
		const char *f = kf_lookup(names[k]);
		if (f != NULL)
			out[count++] = f;
	}
	return count;
}

/** split a block into items */
static int pp_block_items(slice block, pp_item **items)
{
	size_t i = 0;
	int n = 0, cap = 0;
	pp_item *v = NULL;

	for (;;) {
		size_t e;
		pp_item it;

		i = pp_skip_ws(block.s, block.n, i);
		if (i >= block.n)
			break;
		if (block.s[i] == ';') {
			i++;
			continue;
		}
		e = pp_scan_to(block.s, block.n, i, ";{");
		it.prelude = sl_trim((slice){ block.s + i, e - i });
		it.nested = false;
		it.block = (slice){ NULL, 0 };
		if (e < block.n && block.s[e] == '{') {
			size_t close = pp_skip_unit(block.s, block.n, e);
			/* custom property values may contain blocks */
			if (it.prelude.n >= 2 && it.prelude.s[0] == '-' &&
					it.prelude.s[1] == '-' &&
					memchr(it.prelude.s, ':',
						it.prelude.n) != NULL) {
				e = pp_scan_to(block.s, block.n, close, ";");
				it.prelude = sl_trim((slice){ block.s + i,
						e - i });
				i = e;
			} else {
				it.nested = true;
				it.block = (slice){ block.s + e + 1,
					close > e + 1 ? close - e - 2 : 0 };
				i = close;
			}
		} else {
			i = e;
		}
		if (n >= cap) {
			int ncap = cap ? cap * 2 : 16;
			pp_item *nv = realloc(v, ncap * sizeof(pp_item));
			if (nv == NULL)
				break;
			v = nv;
			cap = ncap;
		}
		v[n++] = it;
	}
	*items = v;
	return n;
}

/**
 * Handle an at-rule. parent is NULL at the top level.
 */
static void pp_at_rule(pp_ctx *pp, slice name, slice prelude, slice block,
		bool has_block, slice *parent, int nparent, var_frame *frame,
		slice whole)
{
	bool saved_ok = pp->media_ok;

	if (sl_eq(name, "layer")) {
		if (has_block)
			pp_rules(pp, block, parent, nparent, frame);
		return;
	}

	if (sl_eq(name, "supports")) {
		if (has_block && pp_supports_eval(prelude))
			pp_rules(pp, block, parent, nparent, frame);
		return;
	}

	if (sl_eq(name, "container")) {
		/* drop the container name, evaluate against the viewport */
		size_t p = 0;
		while (p < prelude.n && prelude.s[p] != '(' &&
				!sl_prefix((slice){ prelude.s + p,
						prelude.n - p }, "not "))
			p++;
		if (has_block && pp_media_eval((slice){ prelude.s + p,
				prelude.n - p }))
			pp_rules(pp, block, parent, nparent, frame);
		return;
	}

	if (sl_eq(name, "media")) {
		if (!has_block)
			return;
		pp->media_ok = pp->media_ok && pp_media_eval(prelude);
		buf_str(&pp->out, "@media ");
		pp_media_prelude_out(&pp->out, prelude);
		buf_chr(&pp->out, '{');
		pp_rules(pp, block, parent, nparent, frame);
		buf_chr(&pp->out, '}');
		pp->media_ok = saved_ok;
		return;
	}

	if (sl_eq(name, "property")) {
		/* registered custom property: its initial value */
		pp_item *items = NULL;
		int n = pp_block_items(block, &items), i;
		slice pname = sl_trim(prelude), initial = { NULL, 0 };
		bool inherits = true;
		for (i = 0; i < n; i++) {
			slice parts[2];
			if (items[i].nested || pp_split(items[i].prelude, ':', parts, 2) != 2)
				continue;
			if (sl_eq(parts[0], "initial-value"))
				initial = parts[1];
			else if (sl_eq(parts[0], "inherits"))
				inherits = !sl_eq(parts[1], "false");
		}
		if (pname.n > 2)
			css__vars_know(pp->vars, pname.s, pname.n, initial.s, initial.n, inherits);
		free(items);
		return;
	}

	if (sl_eq(name, "keyframes") || sl_eq(name, "-webkit-keyframes") ||
			sl_eq(name, "-moz-keyframes") ||
			sl_eq(name, "-o-keyframes") ||
			sl_eq(name, "starting-style") ||
			sl_eq(name, "scope") || sl_eq(name, "view-transition") ||
			sl_eq(name, "counter-style") ||
			sl_eq(name, "font-feature-values") ||
			sl_eq(name, "font-palette-values") ||
			sl_eq(name, "position-try")) {
		return;
	}

	if (sl_eq(name, "import") && parent == NULL) {
		/* strip layer() and supports() import conditions */
		size_t p = 0;
		buf_str(&pp->out, "@import ");
		while (p < prelude.n) {
			size_t e;
			slice w;
			p = pp_skip_ws(prelude.s, prelude.n, p);
			if (p >= prelude.n)
				break;
			e = pp_skip_unit(prelude.s, prelude.n, p);
			while (e < prelude.n && !pp_space(prelude.s[e]) &&
					prelude.s[e] != ',')
				e = pp_skip_unit(prelude.s, prelude.n, e);
			w = (slice){ prelude.s + p, e - p };
			if (!sl_eq(w, "layer") && !sl_prefix(w, "layer(") &&
					!sl_prefix(w, "supports(")) {
				buf_add(&pp->out, w.s, w.n);
				buf_chr(&pp->out, ' ');
			}
			p = e;
		}
		buf_str(&pp->out, ";");
		return;
	}

	if (parent != NULL)
		return; /* other at-rules cannot be nested */

	/* anything else (@font-face, @page, @charset, @namespace): copy */
	buf_add(&pp->out, whole.s, whole.n);
	if (!has_block && (whole.n == 0 || whole.s[whole.n - 1] != ';'))
		buf_chr(&pp->out, ';');
}

/**
 * Process a list of rules. With a parent selector list, the rules are
 * nested inside a style rule.
 */
static void pp_rules(pp_ctx *pp, slice text, slice *parent, int nparent,
		var_frame *frame)
{
	size_t i = 0;

	if (++pp->depth > PP_MAX_DEPTH) {
		pp->depth--;
		return;
	}

	if (parent != NULL) {
		/* inside a style rule: the text is a declaration block */
		pp_style_block(pp, parent, nparent, text, frame, true);
		pp->depth--;
		return;
	}

	while (i < text.n) {
		size_t e, start;

		i = pp_skip_ws(text.s, text.n, i);
		if (i >= text.n)
			break;
		start = i;

		if (text.s[i] == '@') {
			size_t ne = i + 1;
			slice name, prelude, block = { NULL, 0 };
			bool has_block = false;

			while (ne < text.n && (isalnum((unsigned char)text.s[ne]) ||
					text.s[ne] == '-' || text.s[ne] == '_'))
				ne++;
			name = (slice){ text.s + i + 1, ne - i - 1 };
			e = pp_scan_to(text.s, text.n, ne, ";{");
			prelude = sl_trim((slice){ text.s + ne, e - ne });
			if (e < text.n && text.s[e] == '{') {
				size_t close = pp_skip_unit(text.s, text.n, e);
				has_block = true;
				block = (slice){ text.s + e + 1,
					close > e + 1 ? close - e - 2 : 0 };
				i = close;
			} else {
				i = e < text.n ? e + 1 : e;
			}
			pp_at_rule(pp, name, prelude, block, has_block, NULL, 0,
					frame, (slice){ text.s + start,
							i - start });
			continue;
		}

		e = pp_scan_to(text.s, text.n, i, "{;}");
		if (e >= text.n)
			break;
		if (text.s[e] != '{') {
			/* stray text: skip past it */
			i = e + 1;
			continue;
		}
		{
			size_t close = pp_skip_unit(text.s, text.n, e);
			slice prelude = sl_trim((slice){ text.s + i, e - i });
			slice block = { text.s + e + 1,
				close > e + 1 ? close - e - 2 : 0 };
			slice sel[PP_MAX_SELECTORS];
			int nsel = pp_split(prelude, ',', sel,
					PP_MAX_SELECTORS);

			pp_style_block(pp, sel, nsel, block, frame, true);
			i = close;
		}
	}
	pp->depth--;
}

/** Whether a rule brings something out that wasn't to be seen */
static bool pp_reveals(const pp_item *items, int n)
{
	for (int i = 0; i < n; i++) {
		const slice d = items[i].prelude;
		const size_t colon = items[i].nested ? d.n : pp_scan_to(d.s, d.n, 0, ":");
		slice name, v;

		if (colon >= d.n)
			continue;
		name = sl_trim((slice){ d.s, colon });
		v = sl_trim((slice){ d.s + colon + 1, d.n - colon - 1 });
		if (v.n == 0)
			continue;
		if (sl_eq(name, "display"))
			return !(v.n >= 4 && strncasecmp(v.s, "none", 4) == 0);
		if (sl_eq(name, "visibility") && v.n >= 7 && strncasecmp(v.s, "visible", 7) == 0)
			return true;
		if (sl_eq(name, "opacity") && v.s[0] == '1' && (v.n == 1 || !isdigit((unsigned char)v.s[1])))
			return true;
		if ((sl_eq(name, "max-height") || sl_eq(name, "height")) && v.s[0] != '0')
			return true;
		if ((sl_eq(name, "left") || sl_eq(name, "right") || sl_eq(name, "clip")) && (v.s[0] == '0' || strncasecmp(v.s, "auto", v.n < 4 ? v.n : 4) == 0))
			return true;
	}
	return false;
}

/** "html { font-size: 62.5% }": what a rem is from here on */
static void pp_root_letters(const pp_ctx *pp, const slice *sel, int nsel, const pp_item *items, int n)
{
	bool root = false;

	for (int i = 0; i < nsel; i++)
		root |= sl_eq(sel[i], "html") || sl_eq(sel[i], ":root");
	if (!root || !pp->media_ok)
		return;
	for (int i = 0; i < n; i++) {
		const slice d = items[i].prelude;
		const size_t colon = items[i].nested ? d.n : pp_scan_to(d.s, d.n, 0, ":");
		const char *p, *end;
		pp_num v;

		if (colon >= d.n || !sl_eq(sl_trim((slice){ d.s, colon }), "font-size"))
			continue;
		p = d.s + colon + 1;
		end = d.s + d.n;
		if (!pp_calc_value(&p, end, &v, 0) || pp_num_plain(&v))
			continue;
		if (strcasecmp(v.unit, "rem") == 0 || strcasecmp(v.unit, "em") == 0) {
			v.v *= 16;
			strcpy(v.unit, "px");
		}
		if (!pp_unit_to_px(&v))
			continue;
		v.v += v.part ? v.pct * 16 / 100 : 0;
		if (v.v >= 1 && v.v <= 200)
			pp_rem = v.v;
	}
}

/** How the hint in an empty field looks ("::placeholder"): kept as custom properties of the field. False: it is another rule */
static bool pp_hint_rule(pp_ctx *pp, slice sel, const pp_item *items, int n)
{
	static const char *const names[] = { "::placeholder", "::-webkit-input-placeholder", "::-moz-placeholder", ":-ms-input-placeholder",
		":-moz-placeholder" };
	slice base = { NULL, 0 };
	buf text = { 0 };

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && base.s == NULL; i++) {
		const size_t k = strlen(names[i]);
		if (sel.n >= k && strncasecmp(sel.s + sel.n - k, names[i], k) == 0)
			base = (slice){ sel.s, sel.n - k };
	}
	if (base.s == NULL)
		return false;
	for (int i = 0; i < n; i++) {
		const slice d = items[i].prelude;
		const size_t colon = items[i].nested ? d.n : pp_scan_to(d.s, d.n, 0, ":");
		slice name;
		if (colon >= d.n)
			continue;
		name = sl_trim((slice){ d.s, colon });
		if (!sl_eq(name, "color") && !sl_eq(name, "opacity"))
			continue;
		buf_str(&text, sl_eq(name, "color") ? "--t-hint-color" : "--t-hint-opacity");
		buf_add(&text, d.s + colon, d.n - colon);
		buf_chr(&text, ';');
	}
	if (text.len > 0 && !text.oom) {
		slice on[2] = { { "input", 5 }, { "textarea", 8 } };
		if (base.n > 0)
			on[0] = base;
		pp_style_block(pp, on, base.n > 0 ? 1 : 2, (slice){ text.d, text.len }, NULL, true);
	}
	buf_free(&text);
	return true;
}

/**
 * Process a style rule's declaration block (which may contain nested
 * rules), writing the rule and any flattened nested rules.
 */
static void pp_style_block(pp_ctx *pp, slice *sel, int nsel, slice block,
		var_frame *parent_frame, bool emit_selectors)
{
	pp_item *items = NULL;
	int n = pp_block_items(block, &items), i;
	bool has_decls = false;

	if (++pp->depth > PP_MAX_DEPTH) {
		pp->depth--;
		free(items);
		return;
	}
	for (i = 0; i < n && !has_decls; i++)
		has_decls = !items[i].nested;
	if (has_decls && emit_selectors && sel != NULL) {
		int kept = 0;
		for (i = 0; i < nsel; i++)
			if (!pp_hint_rule(pp, sel[i], items, n))
				sel[kept++] = sel[i];
		nsel = kept;
	}

	/* the rule itself */
	if (has_decls && sel != NULL)
		pp_root_letters(pp, sel, nsel, items, n);
	if (has_decls) {
		size_t mark = pp->out.len;
		bool first = true;
		bool ok = true;

		if (emit_selectors && sel != NULL) {
			ok = pp_emit_selectors(pp, sel, nsel, pp_reveals(items, n));
			if (ok)
				buf_chr(&pp->out, '{');
		}
		if (ok) {
			const char *finals[4];
			int nf = kf_rule_finals(items, n, finals, 4), f;
			pp->block = 0;
			for (i = 0; i < n; i++) {
				if (!items[i].nested && !pp_custom(pp, items[i].prelude))
					pp_declaration(pp, items[i].prelude,
							NULL, &first);
			}
			/* end state of forwards/both animations */
			for (f = 0; f < nf; f++) {
				pp_item *kitems = NULL;
				int kn = pp_block_items((slice){ finals[f],
						strlen(finals[f]) }, &kitems), k;
				for (k = 0; k < kn; k++) {
					if (!kitems[k].nested)
						pp_declaration(pp,
							kitems[k].prelude,
							NULL, &first);
				}
				free(kitems);
			}
			if (pp->block != 0) {
				char b[40];
				snprintf(b, sizeof(b), "%s-t-vars:%u", first ? "" : ";", (unsigned)pp->block);
				buf_str(&pp->out, b);
				first = false;
				pp->block = 0;
			}
			if (emit_selectors && sel != NULL)
				buf_chr(&pp->out, '}');
		}
		if (first && emit_selectors && sel != NULL) {
			/* nothing survived: remove the empty rule */
			pp->out.len = mark;
			if (pp->out.d != NULL)
				pp->out.d[mark] = '\0';
		}
	}

	/* nested rules */
	for (i = 0; i < n; i++) {
		slice pre;
		if (!items[i].nested || sel == NULL)
			continue;
		pre = items[i].prelude;
		if (pre.n > 0 && pre.s[0] == '@') {
			size_t ne = 1;
			slice name, prelude;
			while (ne < pre.n && (isalnum((unsigned char)pre.s[ne]) ||
					pre.s[ne] == '-'))
				ne++;
			name = (slice){ pre.s + 1, ne - 1 };
			prelude = sl_trim((slice){ pre.s + ne, pre.n - ne });
			pp_at_rule(pp, name, prelude, items[i].block, true,
					sel, nsel, NULL, pre);
		} else {
			buf store = { 0 };
			slice *kids = malloc(sizeof(slice) * PP_MAX_SELECTORS);
			int nk;
			if (kids == NULL)
				continue;
			nk = pp_selectors_nest(sel, nsel, pre, &store, kids,
					PP_MAX_SELECTORS);
			if (nk > 0)
				pp_style_block(pp, kids, nk, items[i].block,
						NULL, true);
			free(kids);
			buf_free(&store);
		}
	}

	free(items);
	pp->depth--;
}

/* exported interface documented in parse/preprocess.h */
css_error css__preprocess(const uint8_t *data, size_t len, bool inline_style,
		css_vars_list *vars, uint8_t **out, size_t *out_len)
{
	pp_ctx pp;
	slice text = { (const char *) data, len };

	*out = NULL;
	*out_len = 0;

	/* UTF-16/32 stylesheets are passed through untouched */
	if (len >= 2 && ((data[0] == 0xfe && data[1] == 0xff) ||
			(data[0] == 0xff && data[1] == 0xfe) ||
			data[0] == 0 || data[1] == 0))
		return CSS_INVALID;

	memset(&pp, 0, sizeof(pp));
	pp.src = (const char *) data;
	pp.media_ok = true;
	pp.inline_style = inline_style;
	pp.vars = vars;

	/* keep a leading @charset rule verbatim for charset detection */
	if (!inline_style && len > 10 && strncmp(text.s, "@charset \"", 10) == 0) {
		size_t e = pp_scan_to(text.s, text.n, 0, ";");
		if (e < text.n) {
			buf_add(&pp.out, text.s, e + 1);
			text.s += e + 1;
			text.n -= e + 1;
		}
	}

	if (inline_style) {
		pp_style_block(&pp, NULL, 0, text, NULL, false);
	} else {
		kf_scan(text);
		pp_rules(&pp, text, NULL, 0, NULL);
	}

	if (pp.out.oom) {
		buf_free(&pp.out);
		return CSS_NOMEM;
	}
	if (pp.out.d == NULL)
		buf_add(&pp.out, " ", 1);

	*out = (uint8_t *) pp.out.d;
	*out_len = pp.out.len;
	return CSS_OK;
}
