/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "utils/talloc.h"

#define TALLOC_DESTRUCTORS 16		// (0: none)

// Pointers are to multiples of 4: the two lowest bits of each are used for something else
typedef struct {
	uintptr_t next;			// the next that belongs to the same; lowest bits: the lower half of its destructor's number
	uintptr_t prev;			// the one before it; with FIRST: there is none, it is the one that it belongs to
	uintptr_t child;		// the first that belongs to it; lowest bits: the upper half of its destructor's number
} chunk_t;
#define FIRST 1u
#define BITS 3u
#define OF(p) ((chunk_t *)(p) - 1)
#define AT(c) ((void *)((c) + 1))
#define PTR(v) ((chunk_t *)((v) & ~(uintptr_t)BITS))

static int (*fns[TALLOC_DESTRUCTORS])(void *);

static void link_(chunk_t *c, const void *ctx)
{
	c->next = c->next & BITS;
	c->prev = 0;
	if (!ctx)
		return;
	chunk_t *const up = OF(ctx), *const first = PTR(up->child);
	c->next |= (uintptr_t)first;
	c->prev = (uintptr_t)up | FIRST;
	if (first)
		first->prev = (uintptr_t)c;
	up->child = (uintptr_t)c | (up->child & BITS);
}

static void unlink_(chunk_t *c)
{
	chunk_t *const next = PTR(c->next), *const prev = PTR(c->prev);
	if (c->prev & FIRST)
		prev->child = (uintptr_t)next | (prev->child & BITS);
	else if (prev)
		prev->next = (uintptr_t)next | (prev->next & BITS);
	if (next)
		next->prev = c->prev;
}

void *talloc_get(const void *ctx, size_t size, bool zero)
{
	if (size > SIZE_MAX / 2)
		return NULL;
	chunk_t *const c = zero ? calloc(1, sizeof(*c) + size) : malloc(sizeof(*c) + size);
	if (!c)
		return NULL;
	*c = (chunk_t){ 0 };
	link_(c, ctx);
	return AT(c);
}

void *talloc_many(const void *ctx, size_t size, size_t n) { return size && n > SIZE_MAX / 2 / size ? NULL : talloc_get(ctx, size * n, false); }

void *talloc_again(const void *ctx, void *p, size_t size, size_t n)
{
	if (!p)
		return talloc_many(ctx, size, n);
	if (size && n > SIZE_MAX / 2 / size)
		return NULL;
	chunk_t *const c = realloc(OF(p), sizeof(*c) + size * n);
	if (!c)
		return NULL;
	// (whoever pointed to it is to know where it is now)
	if (c->prev & FIRST)
		PTR(c->prev)->child = (uintptr_t)c | (PTR(c->prev)->child & BITS);
	else if (PTR(c->prev))
		PTR(c->prev)->next = (uintptr_t)c | (PTR(c->prev)->next & BITS);
	if (PTR(c->next))
		PTR(c->next)->prev = (uintptr_t)c;
	if (PTR(c->child))
		PTR(c->child)->prev = (uintptr_t)c | FIRST;
	return AT(c);
}

void *talloc_memdup(const void *ctx, const void *p, size_t n)
{
	void *const q = talloc_get(ctx, n, false);
	if (q)
		memcpy(q, p, n);
	return q;
}

char *talloc_strndup(const void *ctx, const char *s, size_t n)
{
	if (!s)
		return NULL;
	const size_t k = strnlen(s, n);
	char *const q = talloc_get(ctx, k + 1, false);
	if (q) {
		memcpy(q, s, k);
		q[k] = 0;
	}
	return q;
}
char *talloc_strdup(const void *ctx, const char *s) { return s ? talloc_strndup(ctx, s, strlen(s)) : NULL; }

void talloc_destructor(void *p, int (*fn)(void *))
{
	unsigned i = 0;
	if (fn)
		for (i = 1; i < TALLOC_DESTRUCTORS && fns[i] && fns[i] != fn; i++)
			;
	assert(i < TALLOC_DESTRUCTORS);
	if (i)
		fns[i] = fn;
	chunk_t *const c = OF(p);
	c->next = (c->next & ~(uintptr_t)BITS) | (i & BITS);
	c->child = (c->child & ~(uintptr_t)BITS) | (i >> 2 & BITS);
}

// Its destructor, then what belongs to it, then itself
int talloc_free(void *p)
{
	if (!p)
		return -1;
	chunk_t *const c = OF(p);
	const unsigned i = (unsigned)(c->next & BITS) | (unsigned)(c->child & BITS) << 2;
	if (i) {
		c->next &= ~(uintptr_t)BITS;
		c->child &= ~(uintptr_t)BITS;
		if (fns[i](p) == -1) {
			talloc_destructor(p, fns[i]);
			return -1;
		}
	}
	for (chunk_t *k; (k = PTR(c->child)) != NULL;) {
		if (talloc_free(AT(k)) == -1) {		// (it won't: it is let go of)
			unlink_(k);
			link_(k, NULL);
		}
	}
	unlink_(c);
	free(c);
	return 0;
}
