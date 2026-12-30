// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Asked for no memory at all, ESP-IDF answers with NULL, and a computer with a piece of it: what takes that NULL for "there isn't
// the memory" goes wrong on the radio alone. Linked with the P4's tests (Makefile: ZERO), this answers as ESP-IDF does.
#include <stdlib.h>

void *__real_malloc(size_t n);
void *__real_calloc(size_t a, size_t b);
void *__real_realloc(void *p, size_t n);
void *__wrap_malloc(size_t n) { return n ? __real_malloc(n) : NULL; }
void *__wrap_calloc(size_t a, size_t b) { return a && b ? __real_calloc(a, b) : NULL; }
void *__wrap_realloc(void *p, size_t n)
{
	if (n)
		return __real_realloc(p, n);
	free(p);
	return NULL;
}
