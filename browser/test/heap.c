// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
// As little memory as on the P4, for the tests: MEMORY=<MB> in the environment. (A page takes some 1.8 times as much on this computer)
#include <malloc.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *__real_malloc(size_t n);
void *__real_calloc(size_t a, size_t b);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);
size_t web_size, web_held, web_most;
bool web_short;
static bool kept;
#define KEPT_BACK (1u << 20)

void web_keep_back(void)
{
	if (!kept && web_held + KEPT_BACK * 2 < web_size)
		kept = true;
	web_short = !kept;
}
void heap_limit(size_t n)
{
	web_size = n;
	kept = true;
}
// Whether there is room for so many more
static bool room(size_t n)
{
	while (web_size && web_held + n + (kept ? KEPT_BACK : 0) > web_size) {
		if (n >= 64u << 10)
			return false;
		if (!kept) {
			fprintf(stderr, "STOPPED: memory\n");
			exit(4);
		}
		kept = false;
		web_short = true;
	}
	return true;
}
static void *took(void *p)
{
	if (p && (web_held += malloc_usable_size(p)) > web_most)
		web_most = web_held;
	return p;
}
void *__wrap_malloc(size_t n) { return room(n) ? took(__real_malloc(n)) : NULL; }
void *__wrap_calloc(size_t a, size_t b) { return room(a * b) ? took(__real_calloc(a, b)) : NULL; }
void __wrap_free(void *p)
{
	if (p)
		web_held -= malloc_usable_size(p);
	__real_free(p);
}
void *__wrap_realloc(void *p, size_t n)
{
	const size_t was = p ? malloc_usable_size(p) : 0;
	if (!room(n > was ? n - was : 0))
		return NULL;
	void *q = __real_realloc(p, n);
	if (q || !n)
		web_held -= was;
	return took(q);
}
char *__wrap_strdup(const char *s) { const size_t n = strlen(s) + 1; char *p = __wrap_malloc(n); return p ? memcpy(p, s, n) : NULL; }
char *__wrap_strndup(const char *s, size_t m)
{
	const size_t n = strnlen(s, m);
	char *p = __wrap_malloc(n + 1);
	if (p) {
		memcpy(p, s, n);
		p[n] = 0;
	}
	return p;
}
