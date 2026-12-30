// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The little of JSON that the settings over the cable need (json.h)
#include "json.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEEPEST 8

static bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static bool digit(char c) { return c >= '0' && c <= '9'; }
static int hex(char c) { return digit(c) ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static const char *blank(const char *p, const char *e)
{
	while (p < e && space(*p))
		p++;
	return p;
}

static const char *string(const char *p, const char *e)	// past the one that begins at p, or NULL
{
	if (p >= e || *p++ != '"')
		return NULL;
	while (p < e && *p != '"') {
		if ((uint8_t)*p < 0x20)
			return NULL;
		if (*p++ != '\\')
			continue;
		if (p >= e)
			return NULL;
		if (*p == 'u') {
			for (int i = 1; i <= 4; i++)
				if (p + i >= e || hex(p[i]) < 0)
					return NULL;
			p += 5;
		} else if (strchr("\"\\/bfnrt", *p) && *p) {
			p++;
		} else {
			return NULL;
		}
	}
	return p < e ? p + 1 : NULL;
}

static const char *number(const char *p, const char *e)
{
	if (p < e && *p == '-')
		p++;
	if (p >= e || !digit(*p))
		return NULL;
	if (*p == '0')
		p++;
	else
		while (p < e && digit(*p))
			p++;
	if (p < e && *p == '.') {
		if (++p >= e || !digit(*p))
			return NULL;
		while (p < e && digit(*p))
			p++;
	}
	if (p < e && (*p == 'e' || *p == 'E')) {
		p++;
		if (p < e && (*p == '+' || *p == '-'))
			p++;
		if (p >= e || !digit(*p))
			return NULL;
		while (p < e && digit(*p))
			p++;
	}
	return p;
}

static const char *value(const char *p, const char *e, int deep)	// past the value that begins at p, or NULL: it isn't right
{
	if (p >= e || deep > DEEPEST)
		return NULL;
	if (*p == '"')
		return string(p, e);
	if (*p == '-' || digit(*p))
		return number(p, e);
	if (*p == '{' || *p == '[') {
		const bool object = *p == '{';
		const char close = object ? '}' : ']';
		p = blank(p + 1, e);
		if (p < e && *p == close)
			return p + 1;
		for (;;) {
			if (object) {
				p = string(p, e);
				p = p ? blank(p, e) : NULL;
				if (!p || p >= e || *p != ':')
					return NULL;
				p = blank(p + 1, e);
			}
			p = value(p, e, deep + 1);
			p = p ? blank(p, e) : NULL;
			if (!p || p >= e || (*p != ',' && *p != close))
				return NULL;
			if (*p++ == close)
				return p;
			p = blank(p, e);
		}
	}
	static const char *const word[] = { "true", "false", "null" };
	for (int i = 0; i < 3; i++) {
		const size_t k = strlen(word[i]);
		if ((size_t)(e - p) >= k && !memcmp(p, word[i], k))
			return p + k;
	}
	return NULL;
}

js_t js_open(const char *t, size_t n)
{
	const char *e = t + n, *p = blank(t, e), *q = value(p, e, 0);
	if (!q || blank(q, e) != e)
		return (js_t){ NULL, 0 };
	return (js_t){ p, (int)(q - p) };
}

js_t js_get(js_t v, const char *name)
{
	const js_t none = { NULL, 0 };
	if (v.n < 2 || *v.p != '{')
		return none;
	const char *e = v.p + v.n, *p = blank(v.p + 1, e);
	const size_t k = strlen(name);
	js_t got = none;
	while (*p == '"') {
		const char *q = string(p, e), *at = blank(blank(q, e) + 1, e), *end = value(at, e, 1);
		if (!end)			// (it was looked over: this doesn't happen)
			return none;
		if ((size_t)(q - p) == k + 2 && !memcmp(p + 1, name, k))
			got = (js_t){ at, (int)(end - at) };	// (of two of the same name the last counts, as in Python)
		p = blank(end, e);
		if (*p != ',')
			break;
		p = blank(p + 1, e);
	}
	return got;
}

js_t js_list(js_t v)
{
	return v.n >= 2 && *v.p == '[' ? (js_t){ v.p + 1, v.n - 2 } : (js_t){ NULL, 0 };
}
bool js_next(js_t *l, js_t *v)
{
	if (l->n < 1)
		return false;
	const char *e = l->p + l->n, *p = blank(l->p, e), *q = value(p, e, 1);
	l->n = 0;
	if (!q)
		return false;
	*v = (js_t){ p, (int)(q - p) };
	q = blank(q, e);
	if (q < e && *q == ',') {
		l->p = q + 1;
		l->n = (int)(e - l->p);
	}
	return true;
}

bool js_whole(js_t v, int64_t lo, int64_t hi, int64_t *x)
{
	int i = v.n > 0 && *v.p == '-';
	int64_t r = 0;
	if (v.n < 1 || v.n - i > 15 || i == v.n)
		return false;
	for (int k = i; k < v.n; k++) {
		if (!digit(v.p[k]))
			return false;
		r = r * 10 + (v.p[k] - '0');
	}
	*x = i ? -r : r;
	return *x >= lo && *x <= hi;
}
bool js_number(js_t v, double *x)
{
	char b[32];
	if (v.n < 1 || v.n >= (int)sizeof(b) || (*v.p != '-' && !digit(*v.p)))
		return false;
	memcpy(b, v.p, (size_t)v.n);
	b[v.n] = 0;
	*x = strtod(b, NULL);
	return true;
}
bool js_true(js_t v) { return v.n == 4 && *v.p == 't'; }

static int utf8(uint32_t c, char *o)
{
	if (c < 0x80) {
		o[0] = (char)c;
		return 1;
	}
	const int more = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
	o[0] = (char)((more == 1 ? 0xC0 : more == 2 ? 0xE0 : 0xF0) | c >> (6 * more));
	for (int i = 1; i <= more; i++)
		o[i] = (char)(0x80 | (c >> (6 * (more - i)) & 0x3F));
	return more + 1;
}
static uint32_t four(const char *p) { return (uint32_t)(hex(p[0]) << 12 | hex(p[1]) << 8 | hex(p[2]) << 4 | hex(p[3])); }

bool js_text(js_t v, char *out, size_t max)
{
	size_t k = 0;
	if (max)
		out[0] = 0;
	if (v.n < 2 || *v.p != '"' || !max)
		return false;
	for (const char *p = v.p + 1, *e = v.p + v.n - 1; p < e;) {
		char b[4];
		int n = 1;
		if (*p != '\\') {		// a letter as it is, with what belongs to it
			b[0] = *p++;
			while (n < 4 && p < e && ((uint8_t)*p & 0xC0) == 0x80)
				b[n++] = *p++;
		} else if (p[1] != 'u') {
			static const char is[] = "\"\\/";
			b[0] = strchr(is, p[1]) ? p[1] : ' ';
			p += 2;
		} else {
			uint32_t c = four(p + 2);
			p += 6;
			if (c >= 0xD800 && c < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u' && four(p + 2) >= 0xDC00 && four(p + 2) < 0xE000) {
				c = 0x10000 + ((c & 0x3FF) << 10) + (four(p + 2) & 0x3FF);
				p += 6;
			}
			n = utf8(c < 0x20 || c == 0x7F ? ' ' : c >= 0xD800 && c < 0xE000 ? 0xFFFD : c, b);
		}
		if (k + (size_t)n >= max)
			break;
		memcpy(out + k, b, (size_t)n);
		k += (size_t)n;
	}
	out[k] = 0;
	return true;
}

void jw_put(jw_t *w, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	const int k = w->full ? -1 : vsnprintf(w->b + w->n, w->max - w->n, fmt, ap);
	va_end(ap);
	if (k < 0 || w->n + (size_t)k >= w->max)
		w->full = true;
	else
		w->n += (size_t)k;
}
void jw_text(jw_t *w, const char *t)
{
	jw_put(w, "\"");
	for (; *t && !w->full; t++) {
		if (*t == '"' || *t == '\\')
			jw_put(w, "\\%c", *t);
		else if ((uint8_t)*t < 0x20)
			jw_put(w, "\\u%04x", (unsigned)(uint8_t)*t);
		else
			jw_put(w, "%c", *t);
	}
	jw_put(w, "\"");
}
