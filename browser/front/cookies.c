// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Cookies, by RFC 6265 and what browsers have come to since (its "bis" draft): what one is for (SameSite), names that say what they have
// to be ("__Host-"), and that a page that came in the open neither gets nor changes one that is only for HTTPS. NetSurf's own are by
// older rules, that many sites can't be signed in to with.
// A part of a page that comes from another site is given none, and leaves none: net.c doesn't ask here for it at all
#include "front.h"
#include "cookies.h"
#include <nspsl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "utils/time.h"

#define MOST_ONE	4096			// bytes of a name and a value
#define MOST_SITE	60			// ... cookies for one name of a site
#define MOST_ALL	600
#define MOST_BYTES	(256u << 10)
#define MOST_DAYS	400

enum { SITE_ANY = 1, SITE_LAX, SITE_STRICT };	// SameSite; 0: it doesn't say
typedef struct cookie {
	struct cookie *next;
	char *name, *value, *domain, *path;	// one block, name first
	int64_t until;				// 0: till the P4 is off
	int64_t made, used;
	uint32_t bytes;
	bool host_only, secure, http_only;
	uint8_t site;
} cookie_t;
static cookie_t *all;
static int count;
static uint32_t bytes;
static bool changed;
static uint32_t kept_at;

static void drop(cookie_t **c)
{
	cookie_t *d = *c;
	*c = d->next;
	bytes -= d->bytes;
	count--;
	changed = true;
	free(d->name);
	free(d);
}

static cookie_t *make(const char *name, size_t nn, const char *value, size_t nv, const char *domain, const char *path, size_t np)
{
	const size_t nd = strlen(domain);
	cookie_t *c = calloc(1, sizeof(*c));
	char *b = c ? malloc(nn + nv + nd + np + 4) : NULL;
	if (!b) {
		free(c);
		return NULL;
	}
	c->name = b;
	c->value = b + nn + 1;
	c->domain = c->value + nv + 1;
	c->path = c->domain + nd + 1;
	memcpy(c->name, name, nn);
	memcpy(c->value, value, nv);
	memcpy(c->domain, domain, nd);
	memcpy(c->path, path, np);
	c->name[nn] = c->value[nv] = c->domain[nd] = c->path[np] = 0;
	c->bytes = (uint32_t)(sizeof(*c) + nn + nv + nd + np + 4);
	return c;
}

static bool figures(const char *host)		// an address in figures: no part of it is another's name
{
	const size_t n = strlen(host);
	return host[0] == '[' || strchr(host, ':') || (n && strspn(host, "0123456789.") == n);
}

// Whether host is domain, or a name under it
static bool under(const char *host, const char *domain)
{
	const size_t h = strlen(host), d = strlen(domain);
	if (h == d)
		return !strcmp(host, domain);
	return h > d && d && !strcmp(host + h - d, domain) && host[h - d - 1] == '.' && !figures(host);
}
static bool path_in(const char *path, const char *of)
{
	const size_t n = strlen(of);
	return !strncmp(path, of, n) && (!path[n] || path[n] == '/' || path[n] == '?' || (n && of[n - 1] == '/'));
}

static void trim(const char **a, const char **b)
{
	while (*a < *b && (**a == ' ' || **a == '\t'))
		++*a;
	while (*b > *a && ((*b)[-1] == ' ' || (*b)[-1] == '\t'))
		--*b;
}
static bool is(const char *a, const char *b, const char *word)
{
	const size_t n = strlen(word);
	return (size_t)(b - a) == n && !strncasecmp(a, word, n);
}

void cookies_take(const char *line, bool https, const char *host, const char *path)
{
	const int64_t now = H->utc();
	const char *e = line + strcspn(line, ";\r\n"), *eq = memchr(line, '=', (size_t)(e - line));
	if (!eq)
		return;
	const char *n0 = line, *n1 = eq, *v0 = eq + 1, *v1 = e;
	trim(&n0, &n1);
	trim(&v0, &v1);
	if (n0 == n1 || (size_t)((n1 - n0) + (v1 - v0)) > MOST_ONE)
		return;
	for (const char *p = line; p < e; p++)
		if (((unsigned char)*p < 32 && *p != '\t') || *p == 127)
			return;

	// what is said about it
	char domain[256] = "";
	const char *p0 = NULL, *p1 = NULL;
	int64_t until = 0;
	bool aged = false, secure = false, http_only = false, host_only = true;
	int site = 0;
	while (*e == ';') {
		const char *a = e + 1, *b;
		e = a + strcspn(a, ";\r\n");
		eq = memchr(a, '=', (size_t)(e - a));
		b = eq ? eq : e;
		const char *x = eq ? eq + 1 : e, *y = e;
		trim(&a, &b);
		trim(&x, &y);
		if (y - x > 1024)
			continue;
		if (is(a, b, "Secure")) {
			secure = true;
		} else if (is(a, b, "HttpOnly")) {
			http_only = true;
		} else if (is(a, b, "SameSite")) {
			site = is(x, y, "None") ? SITE_ANY : is(x, y, "Strict") ? SITE_STRICT : is(x, y, "Lax") ? SITE_LAX : 0;
		} else if (is(a, b, "Domain")) {
			if (x < y && *x == '.')
				x++;
			if ((size_t)(y - x) >= sizeof(domain))
				return;
			for (size_t i = 0; i <= (size_t)(y - x); i++)
				domain[i] = i == (size_t)(y - x) ? 0 : (char)(x[i] >= 'A' && x[i] <= 'Z' ? x[i] + 32 : x[i]);
		} else if (is(a, b, "Path")) {
			p0 = x < y && *x == '/' ? x : NULL;
			p1 = y;
		} else if (is(a, b, "Max-Age")) {
			if (x < y && (*x == '-' || (*x >= '0' && *x <= '9'))) {
				const long long s = *x == '-' ? 0 : strtoll(x, NULL, 10);
				until = s <= 0 ? 1 : now + (s > MOST_DAYS * 86400ll ? MOST_DAYS * 86400ll : s);
				aged = true;
			}
		} else if (is(a, b, "Expires") && !aged) {
			time_t t = 0;
			while (x < y && !(*x >= '0' && *x <= '9'))	// (without the day of the week)
				x++;
			if (nsc_strntimet(x, (size_t)(y - x), &t) == NSERROR_OK)
				until = t <= 0 ? 1 : (int64_t)t > now + MOST_DAYS * 86400ll && now ? now + MOST_DAYS * 86400ll : (int64_t)t;
		}
	}

	// whose it is
	if (domain[0]) {
		if (strcmp(domain, host) && !under(host, domain))
			return;
		if (!nspsl_getpublicsuffix(domain) || figures(host)) {	// ("co.nz" is no one's)
			if (strcmp(domain, host))
				return;
		} else {
			host_only = false;
		}
	}
	if (secure && !https)
		return;
	if (site == SITE_ANY && !secure)
		site = 0;
	if ((size_t)(n1 - n0) > 9 && !strncasecmp(n0, "__Secure-", 9) && !secure)
		return;
	if ((size_t)(n1 - n0) > 7 && !strncasecmp(n0, "__Host-", 7) && (!secure || domain[0] || !p0 || p1 - p0 != 1))
		return;
	if (!p0) {			// up to the last stroke in the page's own
		const char *q = path + strcspn(path, "?#");
		while (q > path && *q != '/')
			q--;
		p0 = q > path ? path : "/";
		p1 = q > path ? q : p0 + 1;
	}

	cookie_t *c = make(n0, (size_t)(n1 - n0), v0, (size_t)(v1 - v0), host_only ? host : domain, p0, (size_t)(p1 - p0));
	if (!c)
		return;
	c->until = until;
	c->made = c->used = now;
	c->host_only = host_only;
	c->secure = secure;
	c->http_only = http_only;
	c->site = (uint8_t)site;
	bool gone = until && now && until <= now;
	for (cookie_t **q = &all; *q;) {
		cookie_t *d = *q;
		if (!strcmp(d->name, c->name) && !https && d->secure && (under(d->domain, c->domain) || under(c->domain, d->domain)) && path_in(c->path, d->path)) {
			gone = true;		// (what came in the open doesn't take the place of what didn't)
			q = &d->next;
		} else if (!strcmp(d->name, c->name) && !strcmp(d->domain, c->domain) && !strcmp(d->path, c->path) && d->host_only == c->host_only) {
			c->made = d->made;
			drop(q);
		} else {
			q = &d->next;
		}
	}
	if (gone) {
		free(c->name);
		free(c);
		return;
	}
	c->next = all;
	all = c;
	count++;
	bytes += c->bytes;
	changed = true;

	// room for it: what is over, then what wasn't used for the longest time, of its own first
	for (cookie_t **q = &all; *q;)
		if ((*q)->until && now && (*q)->until <= now)
			drop(q);
		else
			q = &(*q)->next;
	for (;;) {
		cookie_t **old = NULL;
		int own = 0;
		for (cookie_t *d = all; d; d = d->next)
			own += !strcmp(d->domain, c->domain);
		if (own <= MOST_SITE && count <= MOST_ALL && bytes <= MOST_BYTES)
			break;
		for (cookie_t **q = &all; *q; q = &(*q)->next)
			if (*q != c && (own <= MOST_SITE || !strcmp((*q)->domain, c->domain)) && (!old || (*q)->used < (*old)->used))
				old = q;
		if (!old)
			break;
		drop(old);
	}
}

static bool fits(const cookie_t *c, const char *host) { return c->host_only ? !strcmp(c->domain, host) : under(host, c->domain); }

char *cookies_give(bool https, const char *host, const char *path, bool same, bool safe)
{
	const int64_t now = H->utc();
	cookie_t **list = malloc(sizeof(*list) * (size_t)(count + 1));
	size_t room = 1;
	int n = 0;
	if (!list)
		return NULL;
	for (cookie_t *c = all; c; c = c->next) {
		if (!fits(c, host) || !path_in(path, c->path) || (c->secure && !https) || (c->until && now && c->until <= now))
			continue;
		if (!same && (c->site == SITE_STRICT || (!safe && c->site != SITE_ANY)))
			continue;
		// the longest path first, then the oldest
		int k = n++;
		for (; k > 0 && (strlen(list[k - 1]->path) < strlen(c->path) || (strlen(list[k - 1]->path) == strlen(c->path) && list[k - 1]->made >= c->made)); k--)
			list[k] = list[k - 1];
		list[k] = c;
		c->used = now;
		room += strlen(c->name) + strlen(c->value) + 3;
	}
	char *s = n ? malloc(room) : NULL, *o = s;
	for (int i = 0; s && i < n; i++) {
		o = stpcpy(o, i ? "; " : "");
		o = stpcpy(o, list[i]->name);
		*o++ = '=';
		o = stpcpy(o, list[i]->value);
	}
	free(list);
	return s;
}

void cookies_forget(const char *host)
{
	for (cookie_t **q = &all; *q;)
		if (!host || fits(*q, host))
			drop(q);
		else
			q = &(*q)->next;
}

// ---- Kept by the P4 -----------------------------------------------------------------------------------------------------
// "session": those that are to go when the P4 is switched off; "cookies": those that have a day of their own. Each: three numbers of
// eight bytes (until, made, used), what it is, a byte each, and its four texts, ended by a 0
static const char mark[4] = "TCK1";

static uint8_t *put64(uint8_t *p, int64_t v)
{
	memcpy(p, &v, 8);
	return p + 8;
}
static void write_one(bool session)
{
	size_t n = sizeof(mark);
	for (cookie_t *c = all; c; c = c->next)
		if (!c->until == session)
			n += 28 + strlen(c->name) + strlen(c->value) + strlen(c->domain) + strlen(c->path) + 4;
	uint8_t *b = malloc(n), *p = b;
	if (!b)
		return;
	memcpy(p, mark, sizeof(mark));
	p += sizeof(mark);
	for (cookie_t *c = all; c; c = c->next) {
		if (!c->until != session)
			continue;
		p = put64(put64(put64(p, c->until), c->made), c->used);
		*p++ = c->host_only;
		*p++ = c->secure;
		*p++ = c->http_only;
		*p++ = c->site;
		p = (uint8_t *)stpcpy((char *)p, c->name) + 1;
		p = (uint8_t *)stpcpy((char *)p, c->value) + 1;
		p = (uint8_t *)stpcpy((char *)p, c->domain) + 1;
		p = (uint8_t *)stpcpy((char *)p, c->path) + 1;
	}
	(void)H->keep(session ? "session" : "cookies", b, (int)n);
	memset(b, 0, n);
	free(b);
}

static void read_one(const char *name)
{
	const int n = H->load(name, NULL, 0);
	if (n < (int)sizeof(mark) || n > (int)MOST_BYTES * 2)
		return;
	char *b = malloc((size_t)n + 1);
	if (!b)
		return;
	if (H->load(name, b, n) == n && !memcmp(b, mark, sizeof(mark))) {
		const char *p = b + sizeof(mark), *const e = b + n;
		b[n] = 0;
		while (e - p > 28 && count < MOST_ALL) {
			const char *t[4], *q = p + 28;
			int64_t v[3];
			memcpy(v, p, sizeof(v));
			int i = 0;
			for (; i < 4 && q < e; i++) {
				t[i] = q;
				q += strlen(q) + 1;
			}
			if (i < 4 || q > e || !*t[0] || !*t[2] || *t[3] != '/')
				break;
			cookie_t *c = make(t[0], strlen(t[0]), t[1], strlen(t[1]), t[2], t[3], strlen(t[3]));
			if (!c)
				break;
			c->until = v[0];
			c->made = v[1];
			c->used = v[2];
			c->host_only = p[24] != 0;
			c->secure = p[25] != 0;
			c->http_only = p[26] != 0;
			c->site = (uint8_t)p[27] <= SITE_STRICT ? (uint8_t)p[27] : SITE_STRICT;
			c->next = all;
			all = c;
			count++;
			bytes += c->bytes;
			p = q;
		}
	}
	memset(b, 0, (size_t)n);
	free(b);
}

void cookies_start(void)
{
	cookies_forget(NULL);
	read_one("session");
	read_one("cookies");
	changed = false;
	kept_at = H->ms();
}
void cookies_keep(bool now)
{
	if (!changed || (!now && H->ms() - kept_at < 5000))
		return;
	changed = false;
	kept_at = H->ms();
	write_one(true);
	write_one(false);
}
void cookies_end(void)
{
	cookies_keep(true);
	cookies_forget(NULL);
	changed = false;
}
