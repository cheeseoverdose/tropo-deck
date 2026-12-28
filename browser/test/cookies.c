// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The cookies' rules, one by one (front/cookies.c)
#include "front.h"
#include "cookies.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int64_t now_ = 1798400000;	// 28 Dec 2026
static uint32_t ms_;
static uint32_t ms(void) { return ms_ += 10; }
static int64_t utc(void) { return now_; }
static struct { char name[16]; uint8_t *b; int n; } files[4];
static int load(const char *name, void *b, int max)
{
	for (int i = 0; i < 4; i++)
		if (files[i].b && !strcmp(files[i].name, name)) {
			memcpy(b ? b : files[i].b, files[i].b, (size_t)(b ? (max < files[i].n ? max : files[i].n) : 0));
			return files[i].n;
		}
	return -1;
}
static bool keep(const char *name, const void *b, int n)
{
	int i = 0;
	while (i < 4 && files[i].b && strcmp(files[i].name, name))
		i++;
	free(files[i].b);
	strcpy(files[i].name, name);
	files[i].b = malloc((size_t)n);
	memcpy(files[i].b, b, (size_t)n);
	files[i].n = n;
	return true;
}
static const web_host_t host = { .version = WEB_API, .ms = ms, .utc = utc, .load = load, .keep = keep };
const web_host_t *H = &host;
web_setup_t W;

static int bad, done;
static void is_(int line, bool https, const char *h, const char *path, bool same, bool safe, const char *want)
{
	char *s = cookies_give(https, h, path, same, safe);
	done++;
	if ((!s) != (!want) || (s && strcmp(s, want))) {
		printf("line %d: \"%s\", not \"%s\"\n", line, s ? s : "(none)", want ? want : "(none)");
		bad++;
	}
	free(s);
}
#define IS(https, h, path, same, safe, want) is_(__LINE__, https, h, path, same, safe, want)
#define NEW() cookies_forget(NULL)

int main(void)
{
	// where it goes when it doesn't say
	cookies_take("a=1", true, "www.example.com", "/x/y?z=/q/");
	IS(true, "www.example.com", "/x/other", true, true, "a=1");
	IS(true, "www.example.com", "/x", true, true, "a=1");
	IS(true, "www.example.com", "/xy", true, true, NULL);
	IS(true, "www.example.com", "/", true, true, NULL);
	IS(true, "example.com", "/x/", true, true, NULL);
	IS(true, "a.www.example.com", "/x/", true, true, NULL);
	// a name with all that is under it, with a dot and without
	NEW();
	cookies_take("a=1; Domain=example.com; Path=/", true, "www.example.com", "/");
	cookies_take("b=2; domain=.Example.COM; path=/", true, "www.example.com", "/");
	IS(true, "example.com", "/", true, true, "a=1; b=2");
	IS(true, "shop.example.com", "/q", true, true, "a=1; b=2");
	IS(true, "badexample.com", "/", true, true, NULL);
	cookies_take("c=3; Domain=other.com", true, "www.example.com", "/");
	cookies_take("c=3; Domain=deep.www.example.com", true, "www.example.com", "/");
	IS(true, "www.example.com", "/", true, true, "a=1; b=2");
	// what is no one's
	NEW();
	cookies_take("a=1; Domain=co.nz; Path=/", true, "shop.co.nz", "/");
	cookies_take("a=1; Domain=com; Path=/", true, "shop.com", "/");
	cookies_take("a=1; Domain=github.io; Path=/", true, "me.github.io", "/");
	IS(true, "shop.co.nz", "/", true, true, NULL);
	IS(true, "me.github.io", "/", true, true, NULL);
	cookies_take("a=1; Domain=github.io; Path=/", true, "github.io", "/");
	IS(true, "github.io", "/", true, true, "a=1");
	IS(true, "me.github.io", "/", true, true, NULL);
	// at home: a name without a dot, an address in figures
	NEW();
	cookies_take("s=1; Path=/", false, "router", "/login");
	cookies_take("s=2; Path=/", false, "192.168.1.1", "/login");
	cookies_take("s=3; Domain=1.1; Path=/", false, "192.168.1.1", "/login");
	IS(false, "router", "/", true, true, "s=1");
	IS(false, "192.168.1.1", "/", true, true, "s=2");
	IS(false, "9.168.1.1", "/", true, true, NULL);
	// only for HTTPS
	NEW();
	cookies_take("s=1; Secure; Path=/", true, "a.com", "/");
	IS(true, "a.com", "/", true, true, "s=1");
	IS(false, "a.com", "/", true, true, NULL);
	cookies_take("s=stolen; Path=/", false, "a.com", "/");
	cookies_take("s=stolen; Path=/; Secure", false, "a.com", "/");
	cookies_take("s=stolen; Path=/; Domain=a.com", false, "evil.a.com", "/");
	IS(true, "a.com", "/", true, true, "s=1");
	IS(false, "a.com", "/", true, true, NULL);
	// SameSite
	NEW();
	cookies_take("n=0; Path=/", true, "a.com", "/");
	cookies_take("l=1; Path=/; SameSite=Lax", true, "a.com", "/");
	now_++;
	cookies_take("s=2; Path=/; SameSite=Strict", true, "a.com", "/");
	now_++;
	cookies_take("o=3; Path=/; SameSite=None; Secure", true, "a.com", "/");
	now_++;
	cookies_take("p=4; Path=/; SameSite=None", true, "a.com", "/");
	IS(true, "a.com", "/", false, false, "o=3");
	IS(true, "a.com", "/", true, false, "n=0; l=1; s=2; o=3; p=4");
	IS(true, "a.com", "/", false, true, "n=0; l=1; o=3; p=4");
	// names that say what they have to be
	NEW();
	cookies_take("__Host-a=1; Secure; Path=/", true, "a.com", "/");
	cookies_take("__Host-b=1; Secure; Path=/; Domain=a.com", true, "a.com", "/");
	cookies_take("__Host-c=1; Secure", true, "a.com", "/");
	cookies_take("__Host-d=1; Path=/", true, "a.com", "/");
	cookies_take("__Secure-e=1; Path=/", true, "a.com", "/");
	IS(true, "a.com", "/", true, true, "__Host-a=1");
	// how long
	NEW();
	cookies_take("a=1; Path=/; Max-Age=60", true, "a.com", "/");
	cookies_take("b=1; Path=/; Expires=Wed, 30 Dec 2026 00:00:00 GMT", true, "a.com", "/");
	cookies_take("c=1; Path=/; Expires=Wed, 01 Jan 2020 00:00:00 GMT", true, "a.com", "/");
	cookies_take("d=1; Path=/; Max-Age=0; Expires=Wed, 30 Dec 2026 00:00:00 GMT", true, "a.com", "/");
	IS(true, "a.com", "/", true, true, "a=1; b=1");
	now_ += 61;
	IS(true, "a.com", "/", true, true, "b=1");
	cookies_take("b=; Path=/; Max-Age=-1", true, "a.com", "/");
	IS(true, "a.com", "/", true, true, NULL);
	// what is in it
	NEW();
	cookies_take(" q = a,b=c \"x\" ; Path=/", true, "a.com", "/");
	IS(true, "a.com", "/", true, true, "q=a,b=c \"x\"");
	cookies_take("nothing", true, "a.com", "/");
	cookies_take("=x", true, "a.com", "/");
	cookies_take("bad=a\001b; Path=/", true, "a.com", "/");
	cookies_take("in=1; Path=/\r\nSet-Cookie: x=2", true, "a.com", "/");
	IS(true, "a.com", "/", true, true, "q=a,b=c \"x\"; in=1");
	// the longest path first
	NEW();
	cookies_take("a=root; Path=/", true, "a.com", "/");
	cookies_take("a=deep; Path=/x/y", true, "a.com", "/");
	cookies_take("a=mid; Path=/x", true, "a.com", "/");
	IS(true, "a.com", "/x/y/z", true, true, "a=deep; a=mid; a=root");
	IS(true, "a.com", "/x/yy", true, true, "a=mid; a=root");
	// not too many, nor too long
	NEW();
	for (int i = 0; i < 300; i++) {
		char t[64];
		snprintf(t, sizeof(t), "n%d=1; Path=/", i);
		now_++;
		cookies_take(t, true, "a.com", "/");
	}
	char *s = cookies_give(true, "a.com", "/", true, true);
	int n = 1;
	for (const char *p = s; p && *p; p++)
		n += *p == ';';
	done++;
	if (n > 60 || !strstr(s, "n299=1"))
		printf("%d of one site's\n", n), bad++;
	free(s);
	char *long_ = malloc(6000);
	memset(long_, 'x', 5999);
	long_[5999] = 0;
	memcpy(long_, "long=", 5);
	cookies_take(long_, true, "b.com", "/");
	IS(true, "b.com", "/", true, true, NULL);
	free(long_);
	for (int i = 0; i < 3000; i++) {
		char t[64], h[64];
		snprintf(t, sizeof(t), "n%d=1; Path=/", i);
		snprintf(h, sizeof(h), "s%d.com", i % 200);
		now_++;
		cookies_take(t, true, h, "/");
	}
	IS(true, "s199.com", "/", true, true, "n2599=1; n2799=1; n2999=1");
	// kept, and come back
	NEW();
	cookies_take("s=1; Path=/; Secure; SameSite=Strict", true, "a.com", "/");
	cookies_take("k=2; Path=/; Max-Age=600; Domain=a.com", true, "www.a.com", "/");
	cookies_end();
	IS(true, "a.com", "/", true, true, NULL);
	cookies_start();
	IS(true, "a.com", "/", true, true, "s=1; k=2");
	IS(true, "a.com", "/", false, true, "k=2");
	IS(true, "www.a.com", "/", true, true, "k=2");
	IS(false, "a.com", "/", true, true, "k=2");
	cookies_forget("www.a.com");
	IS(true, "a.com", "/", true, true, "s=1");
	// a file that isn't one, or is hurt
	for (int i = 0; i < 200000; i++) {
		cookies_end();
		for (int k = 0; k < 2; k++)
			if (files[k].b && files[k].n > 4 && rand() % 2) {
				files[k].b[4 + rand() % (files[k].n - 4)] = (uint8_t)rand();
				if (rand() % 4 == 0)
					files[k].n -= rand() % (files[k].n - 3);
			}
		cookies_start();
		cookies_take("k=2; Path=/; Max-Age=600; Domain=a.com", true, "www.a.com", "/");
		cookies_take("s=1; Path=/; Secure; SameSite=Strict", true, "a.com", "/");
		free(cookies_give(true, "a.com", "/", true, true));
	}
	cookies_end();
	for (int k = 0; k < 4; k++)
		free(files[k].b);
	printf("cookies: %d checks, %d wrong\n", done, bad);
	return bad != 0;
}
