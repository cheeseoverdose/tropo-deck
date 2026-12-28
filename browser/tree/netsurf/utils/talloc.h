/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Memory that is given up together with what it belongs to: what NetSurf uses of Samba's talloc, written anew for Tropo. There is a box
// for every word or two of a page, and a header of 48 bytes for each of them is a lot on a machine with 20 MB for a page: this one has 12.
// A destructor is one of a few (TALLOC_DESTRUCTORS), told apart by four bits.
#ifndef NETSURF_UTILS_TALLOC_H
#define NETSURF_UTILS_TALLOC_H

#include <stddef.h>

#define talloc(ctx, type) ((type *)talloc_get(ctx, sizeof(type), false))
#define talloc_zero(ctx, type) ((type *)talloc_get(ctx, sizeof(type), true))
#define talloc_array(ctx, type, n) ((type *)talloc_many(ctx, sizeof(type), n))
#define talloc_realloc(ctx, p, type, n) ((type *)talloc_again(ctx, p, sizeof(type), n))
#define talloc_set_destructor(p, fn) do { int (*_fn)(__typeof__(p)) = (fn); talloc_destructor(p, (int (*)(void *))_fn); } while (0)

#include <stdbool.h>

void *talloc_get(const void *ctx, size_t size, bool zero);
void *talloc_many(const void *ctx, size_t size, size_t n);
void *talloc_again(const void *ctx, void *p, size_t size, size_t n);
void *talloc_memdup(const void *ctx, const void *p, size_t n);
char *talloc_strdup(const void *ctx, const char *s);
char *talloc_strndup(const void *ctx, const char *s, size_t n);
void talloc_destructor(void *p, int (*fn)(void *));
int talloc_free(void *p);

#endif
