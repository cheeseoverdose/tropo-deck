// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// On the P4 the engine's memory is one piece, and all of it goes when the engine is closed, whatever it still had. This is that for
// libweb.so, which the simulator loads and closes on a computer: what it takes is on a list, and what is left on that is given back
#include <iconv.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

void *__real_malloc(size_t n);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);
typedef struct piece { struct piece *next, *before; size_t spare[2]; } piece_t;	// before each of them: as many bytes as keep it aligned
static piece_t all = { &all, &all, { 0 } };

static void *put(piece_t *p)
{
	if (!p)
		return NULL;
	p->next = all.next;
	p->before = &all;
	p->next->before = p->before->next = p;
	return p + 1;
}
static piece_t *take(void *b)
{
	piece_t *const p = (piece_t *)b - 1;
	p->next->before = p->before;
	p->before->next = p->next;
	return p;
}
void *__wrap_malloc(size_t n) { return n > SIZE_MAX / 2 ? NULL : put(__real_malloc(n + sizeof(piece_t))); }
void *__wrap_calloc(size_t a, size_t b)
{
	void *const p = b && a > SIZE_MAX / 2 / b ? NULL : __wrap_malloc(a * b);
	return p ? memset(p, 0, a * b) : NULL;
}
void __wrap_free(void *b)
{
	if (b)
		__real_free(take(b));
}
void *__wrap_realloc(void *b, size_t n)
{
	if (!b)
		return __wrap_malloc(n);
	if (n > SIZE_MAX / 2)
		return NULL;
	piece_t *const p = take(b), *const q = __real_realloc(p, n + sizeof(piece_t));
	return q ? put(q) : (put(p), NULL);
}
char *__wrap_strndup(const char *s, size_t most)
{
	const size_t n = strnlen(s, most);
	char *const p = __wrap_malloc(n + 1);
	if (p) {
		memcpy(p, s, n);
		p[n] = 0;
	}
	return p;
}
char *__wrap_strdup(const char *s) { return __wrap_strndup(s, strlen(s)); }

// What letters are turned into others with, which is the system's and not the engine's here
iconv_t __real_iconv_open(const char *to, const char *from);
int __real_iconv_close(iconv_t c);
static iconv_t open_[16];
iconv_t __wrap_iconv_open(const char *to, const char *from)
{
	const iconv_t c = __real_iconv_open(to, from);
	for (int i = 0; i < 16 && c != (iconv_t)-1; i++)
		if (!open_[i]) {
			open_[i] = c;
			break;
		}
	return c;
}
int __wrap_iconv_close(iconv_t c)
{
	for (int i = 0; i < 16; i++)
		if (open_[i] == c)
			open_[i] = 0;
	return __real_iconv_close(c);
}

__attribute__((destructor)) static void closed(void)
{
	for (int i = 0; i < 16; i++)
		if (open_[i])
			__real_iconv_close(open_[i]);
	while (all.next != &all)
		__wrap_free(all.next + 1);
}
