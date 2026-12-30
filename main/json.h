// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The little of JSON (RFC 8259) that the settings over the cable need (scr_tablet.c). A text is looked over once, all of it; what is in it
// is then read where it stands, and nothing is copied but what is asked for. And one is written, a piece at a time
#ifndef JSON_H
#define JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { const char *p; int n; } js_t;	// a value, where it stands. n 0: there is none, and nothing can be read of it
js_t js_open(const char *t, size_t n);		// the one that the whole text is; none when it isn't right somewhere
js_t js_get(js_t object, const char *name);
// The values of a list, one after another: js_list to begin with, and then js_next until there are no more. Anything else is empty
js_t js_list(js_t v);
bool js_next(js_t *list, js_t *v);
bool js_whole(js_t v, int64_t lo, int64_t hi, int64_t *x);	// a whole number between those two
bool js_number(js_t v, double *x);
bool js_true(js_t v);
bool js_text(js_t v, char *out, size_t max);	// a text, as UTF-8 and cut between letters where it is longer than there is room for;
						// what isn't to be shown in it (a new line ..) is a space. False: it isn't one

typedef struct { char *b; size_t n, max; bool full; } jw_t;	// full: it didn't fit, and what is there is no good
void jw_put(jw_t *w, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void jw_text(jw_t *w, const char *t);		// in its quotes

#endif
