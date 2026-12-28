// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
//
// What the engine stands on when it is a program of its own on the P4: memory, which is one piece that the P4 hands over and
// takes back whole, and the few things the C library asks of a system. It has no files and no network but what webapi.h gives it
#include "webapi.h"
#include "tlsf.h"
#include <errno.h>
#include <reent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/utsname.h>
#include <malloc.h>

extern const web_host_t *H;
static tlsf_t pool;
size_t web_size, web_held, web_most;	// how much there is, how much of it is out, and the most there has been
bool web_short;			// it had to do with what was kept back

// Some is kept back. When there is no more, that is given out, and the next turn of the engine's loop makes room (front.c). When that is
// gone too, the engine stops: it is loaded anew faster than all of its libraries could get out of it, each in its own way
#define KEPT_BACK	(512u << 10)
#define A_LOT		(64u << 10)	// (who asks for this much can do without: a picture, a file)
static void *kept;

void web_keep_back(void)
{
	if (!kept && web_size > KEPT_BACK * 8)
		kept = tlsf_malloc(pool, KEPT_BACK);
	web_short = !kept && web_size > KEPT_BACK * 8;
}
void web_memory(void *mem, size_t n)
{
	pool = tlsf_create_with_pool(mem, n);
	web_size = n;
	web_held = web_most = 0;
	kept = NULL;
	web_keep_back();
}
static bool give_kept(size_t n)
{
	if (n >= A_LOT)
		return false;
	if (!kept)
		H->stop("memory");
	tlsf_free(pool, kept);
	kept = NULL;
	web_short = true;
	return true;
}

static void *took(void *p)
{
	if (p) {
		web_held += tlsf_block_size(p) + tlsf_alloc_overhead();
		if (web_held > web_most)
			web_most = web_held;
	} else {
		errno = ENOMEM;
	}
	return p;
}
void *malloc(size_t n)
{
	void *p;
	while (!(p = tlsf_malloc(pool, n ? n : 1)) && give_kept(n))
		;
	return took(p);
}
void free(void *p)
{
	if (!p)
		return;
	web_held -= tlsf_block_size(p) + tlsf_alloc_overhead();
	tlsf_free(pool, p);
}
void *calloc(size_t a, size_t b)
{
	size_t n;
	if (__builtin_mul_overflow(a, b, &n))
		return NULL;
	void *p = malloc(n);
	if (p)
		memset(p, 0, n);
	return p;
}
void *realloc(void *p, size_t n)
{
	if (!p)
		return malloc(n);
	if (!n) {
		free(p);
		return NULL;
	}
	const size_t was = tlsf_block_size(p) + tlsf_alloc_overhead();
	void *q;
	while (!(q = tlsf_realloc(pool, p, n)) && give_kept(n))
		;
	if (q)
		web_held -= was;
	return took(q);
}
void *_malloc_r(struct _reent *r, size_t n) { (void)r; return malloc(n); }
void _free_r(struct _reent *r, void *p) { (void)r; free(p); }
void *_calloc_r(struct _reent *r, size_t a, size_t b) { (void)r; return calloc(a, b); }
void *_realloc_r(struct _reent *r, void *p, size_t n) { (void)r; return realloc(p, n); }

static struct _reent own;
struct _reent *__getreent(void)
{
	static bool ready;
	if (!ready) {
		ready = true;
		_REENT_INIT_PTR(&own);
	}
	return &own;
}

void abort(void) { H->stop("abort"); __builtin_unreachable(); }
void _exit(int c) { (void)c; H->stop("exit"); __builtin_unreachable(); }
int _write(int f, const void *b, size_t n) { (void)f; (void)b; return (int)n; }
int _read(int f, void *b, size_t n) { (void)f; (void)b; (void)n; return -1; }
int _open(const char *p, int f, int m) { (void)p; (void)f; (void)m; return -1; }
int _close(int f) { (void)f; return -1; }
off_t _lseek(int f, off_t o, int w) { (void)f; (void)o; (void)w; return -1; }
int _fstat(int f, struct stat *s) { (void)f; (void)s; return -1; }
int _isatty(int f) { (void)f; return 0; }
int _kill(int p, int s) { (void)p; (void)s; return -1; }
int _getpid(void) { return 1; }
int _unlink(const char *p) { (void)p; return -1; }
int _stat(const char *p, struct stat *s) { (void)p; (void)s; errno = ENOENT; return -1; }
void (*signal(int s, void (*f)(int)))(int) { (void)s; (void)f; return NULL; }
void *_sbrk(ptrdiff_t n) { (void)n; return (void *)-1; }
int _gettimeofday(struct timeval *t, void *z)
{
	(void)z;
	t->tv_sec = (time_t)H->utc();
	t->tv_usec = (suseconds_t)(H->ms() % 1000) * 1000;
	return 0;
}
int clock_gettime(clockid_t c, struct timespec *t)
{
	(void)c;
	const uint32_t m = H->ms();
	t->tv_sec = m / 1000;
	t->tv_nsec = (long)(m % 1000) * 1000000;
	return 0;
}
void arc4random_buf(void *b, size_t n)
{
	for (uint8_t *p = b; n--; p++)
		*p = (uint8_t)H->random();
}
int uname(struct utsname *u) { memset(u, 0, sizeof(*u)); return 0; }

// An address in figures: "192.168.1.5". Nothing else is taken for one
int inet_aton(const char *s, struct in_addr *a)
{
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		unsigned n = 0, k = 0;
		while (*s >= '0' && *s <= '9' && k < 3)
			n = n * 10 + (unsigned)(*s++ - '0'), k++;
		if (!k || n > 255 || (i < 3 ? *s++ != '.' : *s != 0))
			return 0;
		v = v << 8 | n;
	}
	a->s_addr = __builtin_bswap32(v);
	return 1;
}
int inet_pton(int af, const char *s, void *d)
{
	if (af == AF_INET)
		return inet_aton(s, d);
	uint16_t w[8];
	int n = 0, gap = -1;
	if (s[0] == ':' && s[1] == ':')
		gap = 0, s += 2;
	while (*s && n < 8) {
		unsigned v = 0, k = 0;
		for (; k < 4; k++, s++) {
			const int c = *s | 0x20, x = *s >= '0' && *s <= '9' ? *s - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
			if (x < 0)
				break;
			v = v << 4 | (unsigned)x;
		}
		if (!k)
			return 0;
		w[n++] = (uint16_t)v;
		if (!*s)
			break;
		if (*s++ != ':')
			return 0;
		if (*s == ':') {
			if (gap >= 0)
				return 0;
			gap = n;
			s++;
		} else if (!*s) {
			return 0;
		}
	}
	if (*s || (gap < 0 && n != 8) || (gap >= 0 && n > 7))
		return 0;
	uint8_t *o = d;
	memset(o, 0, 16);
	for (int i = 0; i < n; i++) {
		const int at = gap >= 0 && i >= gap ? 8 - n + i : i;
		o[at * 2] = (uint8_t)(w[i] >> 8);
		o[at * 2 + 1] = (uint8_t)w[i];
	}
	return 1;
}

// (one task is all there is in here)
struct __lock { int none; };
struct __lock __lock___libc_recursive_mutex, __lock___sfp_recursive_mutex, __lock___atexit_recursive_mutex, __lock___at_quick_exit_mutex,
	__lock___malloc_recursive_mutex, __lock___env_recursive_mutex, __lock___tz_mutex, __lock___dd_hash_mutex, __lock___arc4random_mutex;
static struct __lock lock_;
void __retarget_lock_init(_LOCK_T *l) { *l = &lock_; }
void __retarget_lock_init_recursive(_LOCK_T *l) { *l = &lock_; }
void __retarget_lock_close(_LOCK_T l) { (void)l; }
void __retarget_lock_close_recursive(_LOCK_T l) { (void)l; }
void __retarget_lock_acquire(_LOCK_T l) { (void)l; }
void __retarget_lock_acquire_recursive(_LOCK_T l) { (void)l; }
int __retarget_lock_try_acquire(_LOCK_T l) { (void)l; return 1; }
int __retarget_lock_try_acquire_recursive(_LOCK_T l) { (void)l; return 1; }
void __retarget_lock_release(_LOCK_T l) { (void)l; }
void __retarget_lock_release_recursive(_LOCK_T l) { (void)l; }
