// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The web browser's network side (../main/p4/webnet.c, webwire.c, httpc.c) against web sites on this computer (web_server.py), over real
// connections and with the mbedTLS that ESP-IDF comes with: what is fetched, what is turned down, and what is made of sites that do badly
#include "../main/p4/webnet.h"
#include "../main/p4/wifi.h"
#include "../main/hw.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int fails, checks;
#define OK(c, ...) do { checks++; if (!(c)) { fails++; printf("  FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

uint32_t hw_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
static bool there = true;
bool net_up(void) { return there; }
static int64_t late;
int64_t webnet_utc(void) { return late < 0 ? 0 : time(NULL) + late; }

static int port[3];			// http, https, and one where nobody is
static const char *moved;		// a name that is somewhere else now
static int find(const char *host, uint32_t *ip, int max)
{
	int a, b, c, d;
	char e;
	(void)max;
	if (sscanf(host, "%d.%d.%d.%d%c", &a, &b, &c, &d, &e) == 4) {
		ip[0] = (uint32_t)a << 24 | (uint32_t)b << 16 | (uint32_t)c << 8 | (uint32_t)d;
		return 1;
	}
	if (strstr(host, "nowhere"))
		return 0;
	if (!strcmp(host, "near.test") || !strcmp(host, "router") || !strcmp(host, "self.test") || (moved && !strcmp(host, moved))) {
		ip[0] = 0xC0A80101;		// 192.168.1.1
		return 1;
	}
	if (!strcmp(host, "loop.test")) {
		ip[0] = 0x7F000001;
		return 1;
	}
	ip[0] = 0xCB007105;			// 203.0.113.5
	if (strstr(host, "two.") == host) {	// the first of its addresses is dead
		ip[1] = ip[0];
		ip[0] = 0xCB007106;
		return 2;
	}
	return 1;
}
static _Atomic int dialled[2];
static void dial(uint32_t *ip, uint16_t *p)
{
	const bool dead = *ip == 0xCB007106 || (*p == 443 && *ip == 0xCB007107) || (*p != 80 && *p != 443 && *p != 8443 && *p != 8080);
	dialled[*p == 443 || *p == 8443]++;
	*ip = 0x7F000001;
	*p = (uint16_t)port[dead ? 2 : *p == 443 || *p == 8443];
}
static int plain_find(const char *host, uint32_t *ip, int max)	// those that have only HTTP are at an address of their own
{
	const int n = find(host, ip, max);
	if (!strncmp(host, "plain", 5) && strcmp(host, "plainback.test"))
		ip[0] = 0xCB007107;
	return n;
}

typedef struct {
	int end, status, hops, fault;
	char url[600], why[200], *head;
	uint8_t *b;
	size_t n;
	uint32_t took;
} got_t;
static const char *said(const got_t *g, const char *name)
{
	const size_t k = strlen(name);
	for (const char *l = g->head; l && *l; l += strlen(l) + 1)
		if (!strncasecmp(l, name, k) && l[k] == ':')
			return l + k + 1 + (l[k + 1] == ' ');
	return NULL;
}
static void done(got_t *g) { free(g->b); free(g->head); memset(g, 0, sizeof(*g)); }
// Fetched as the engine does: sent on where it is sent on to
static got_t fetch(const char *url, const char *site, const char *head, const char *post, int slow_ms)
{
	got_t g = { 0 };
	const uint32_t t0 = hw_ms();
	snprintf(g.url, sizeof(g.url), "%s", url);
	for (;;) {
		const web_ask_t a = { .url = g.url, .head = head ? head : "", .site = site, .body = (const uint8_t *)post, .body_n = post ? (uint32_t)strlen(post) : 0,
				      .body_type = post ? "text/plain" : NULL, .what = site ? WEB_FOR_PART : WEB_FOR_PAGE };
		const int id = webnet_ask(&a);
		web_got_t w;
		if (!id) {
			g.end = -1;
			return g;
		}
		for (;;) {
			const int k = webnet_got(id, &w);
			if (k == WEB_WAIT) {
				usleep(500);
				if (hw_ms() - t0 > 60000) {
					g.end = -2;
					webnet_drop(id);
					return g;
				}
				continue;
			}
			if (k == WEB_HEAD) {
				size_t n = 0;
				while (w.head[n])
					n += strlen(w.head + n) + 1;
				free(g.head);
				g.head = malloc(n + 1);
				memcpy(g.head, w.head, n + 1);
				g.status = w.status;
				if (w.status >= 300 && w.status < 400 && said(&g, "Location"))
					break;
			} else if (k == WEB_BODY) {
				g.b = realloc(g.b, g.n + w.n + 1);
				memcpy(g.b + g.n, w.b, w.n);
				g.n += w.n;
				g.b[g.n] = 0;
				if (slow_ms)
					usleep((unsigned)slow_ms * 1000);
			} else {
				g.end = k;
				g.fault = w.fault;
				snprintf(g.why, sizeof(g.why), "%s", w.why ? w.why : "");
				break;
			}
		}
		webnet_drop(id);
		if (g.end || ++g.hops > 12)
			break;
		snprintf(g.url, sizeof(g.url), "%s", said(&g, "Location"));
		post = NULL;
	}
	g.took = hw_ms() - t0;
	return g;
}
static bool pattern(const got_t *g, size_t n)
{
	if (g->n != n)
		return false;
	for (size_t i = 0; i < n; i++)
		if (g->b[i] != (uint8_t)(i * 7))
			return false;
	return true;
}
#define GET(u) fetch(u, NULL, NULL, NULL, 0)
#define WELL(g, u, s) OK((g).end == WEB_END && (g).status == 200 && !strcmp((g).url, u) && (g).b && !strncmp((char *)(g).b, s, strlen(s)), \
	"%s: end %d, %d, fault %d (%s), %zu bytes: %.40s", (g).url, (g).end, (g).status, (g).fault, (g).why, (g).n, (g).b ? (char *)(g).b : "")
#define BAD(g, f) OK((g).end == WEB_FAILED && (g).fault == (f) && (g).why[0], "%s: end %d, %d, fault %d (%s)", (g).url, (g).end, (g).status, (g).fault, (g).why)
static void again(void)			// as if the browser had been closed and opened
{
	webnet_stop();
	usleep(100000);
	webnet_start("Mozilla/5.0 (test)");
	dialled[0] = dialled[1] = 0;
}

static void fetching(void)
{
	got_t g = GET("https://good.test/hello");
	WELL(g, "https://good.test/hello", "Hello");
	done(&g);
	const int was = dialled[1];
	g = GET("https://good.test/hello");
	OK(dialled[1] == was, "a second call to the same site");
	done(&g);
	for (int n = 0; n < 2; n++) {
		static const size_t sizes[] = { 1, 8192, 49152, 200000, 3000000 };
		for (size_t i = 0; i < 5; i++) {
			char u[100];
			snprintf(u, sizeof(u), "https://good.test/%s?n=%zu", n ? "gz" : "big", sizes[i]);
			g = fetch(u, NULL, NULL, NULL, sizes[i] == 200000 ? 3 : 0);
			OK(g.end == WEB_END && pattern(&g, sizes[i]), "%s: %zu bytes, end %d, %s", u, g.n, g.end, g.why);
			OK(!said(&g, "Content-Encoding"), "%s", u);
			done(&g);
		}
	}
	g = GET("https://good.test/slow");
	OK(g.end == WEB_END && pattern(&g, 1000), "slow: %zu", g.n);
	done(&g);
	g = GET("https://good.test/end");
	OK(g.end == WEB_END && pattern(&g, 5000), "until it hangs up: %zu", g.n);
	done(&g);
	g = GET("https://good.test/cut");
	OK(g.end == WEB_FAILED && g.fault == WEB_BROKEN && pattern(&g, 5000), "cut short: %zu, end %d", g.n, g.end);
	done(&g);
	g = GET("https://good.test/drop");
	BAD(g, WEB_NO_ANSWER);
	done(&g);
	g = GET("https://good.test/once");
	WELL(g, "https://good.test/once", "once");
	done(&g);
	usleep(30000);
	g = GET("https://good.test/hello");	// (on a line that was hung up without a word)
	WELL(g, "https://good.test/hello", "Hello");
	done(&g);
	g = GET("https://good.test/no");
	OK(g.end == WEB_END && g.status == 404 && g.n == 2, "404: %d", g.status);
	done(&g);
	g = GET("https://good.test/junk");
	BAD(g, WEB_NO_ANSWER);
	done(&g);
	g = fetch("https://good.test/echo?a=1#frag", NULL, "X-One: 1\r\nHost: evil.test\r\nCookie: c=d\r\n", "what is posted", 0);
	WELL(g, "https://good.test/echo?a=1#frag", "POST /echo?a=1 HTTP/1.1\r\nHost: good.test\r\nUser-Agent: Mozilla/5.0 (test)\r\n");
	OK(g.b && strstr((char *)g.b, "\r\nX-One: 1\r\n") && strstr((char *)g.b, "\r\nCookie: c=d\r\n") && !strstr((char *)g.b, "evil") &&
	   strstr((char *)g.b, "\r\n\r\nwhat is posted"), "what came there: %s", (char *)g.b);
	done(&g);
	g = GET("https://twelve.good.test/hello");
	WELL(g, "https://twelve.good.test/hello", "Hello");
	done(&g);
	g = GET("https://thirteen.good.test/hello");
	WELL(g, "https://thirteen.good.test/hello", "Hello");
	done(&g);
	g = GET("https://more.good.test/hello");	// more certificates than are needed, one of them run out
	WELL(g, "https://more.good.test/hello", "Hello");
	done(&g);
	g = GET("https://two.good.test/hello");		// the first of its addresses is dead
	WELL(g, "https://two.good.test/hello", "Hello");
	done(&g);
	web_safe_t s;
	webnet_safe("https://good.test/x", &s);
	OK(s.how == SAFE_YES && !strcmp(s.owner, "Site of the test") && !strcmp(s.by, "Middle of the test") && s.until == 2208988800ll, "how safe: %d %s %s %lld", s.how,
	   s.owner, s.by, (long long)s.until);
	webnet_safe("http://good.test/x", &s);
	OK(s.how == SAFE_NOT, "HTTP isn't");

	// six at once, and some of them not wanted any more
	int id[10];
	for (int round = 0; round < 6; round++) {
		size_t have[10] = { 0 };
		int open = 0;
		for (int i = 0; i < 10; i++) {
			const web_ask_t a = { .url = i & 1 ? "https://good.test/gz?n=300000" : "https://www.good.test/big?n=300000", .head = "", .what = WEB_FOR_PAGE };
			id[i] = webnet_ask(&a);
			OK(id[i] != 0, "one of ten");
			open++;
		}
		const uint32_t t0 = hw_ms();
		while (open && hw_ms() - t0 < 20000)
			for (int i = 0; i < 10; i++) {
				web_got_t w;
				if (!id[i])
					continue;
				const int k = webnet_got(id[i], &w);
				if (k == WEB_BODY) {
					for (uint32_t j = 0; j < w.n; j += 997)
						OK(w.b[j] == (uint8_t)((have[i] + j) * 7), "its bytes");
					have[i] += w.n;
				}
				if (k == WEB_END || k == WEB_FAILED || (i % 3 == 0 && have[i] > 40000u * (unsigned)(round + 1))) {
					OK(k != WEB_FAILED && (k != WEB_END || have[i] == 300000), "%d: %zu bytes, end %d", i, have[i], k);
					webnet_drop(id[i]);
					id[i] = 0;
					open--;
				}
			}
		OK(!open, "%d are still at it", open);
	}
	web_got_t w;
	OK(webnet_got(12345, &w) == WEB_FAILED, "one that was never asked for");
	webnet_drop(12345);
}

static void privacy(void)
{
	char why[300];
	again();
	got_t g = GET("http://good.test/hello");		// HTTPS first
	WELL(g, "https://good.test/hello", "Hello");
	OK(dialled[0] == 0, "it was called by HTTP too");
	done(&g);
	g = GET("http://plain.test/hello");			// there is none: HTTP it is
	WELL(g, "http://plain.test/hello", "Hello");
	OK(g.hops == 2, "%d hops", g.hops);
	done(&g);
	const int was = dialled[1];
	g = GET("http://plain.test/hello");			// ... and it isn't tried again each time
	WELL(g, "http://plain.test/hello", "Hello");
	OK(dialled[1] == was && !g.hops, "HTTPS was tried again");
	done(&g);
	g = GET("https://plain.test/hello");			// asked for by HTTPS it isn't had by HTTP
	BAD(g, WEB_NO_ANSWER);
	done(&g);
	g = GET("http://plainback.test/to?u=http://plainback.test/hello");	// it sends one back to HTTP
	WELL(g, "http://plainback.test/hello", "Hello");
	done(&g);
	g = GET("http://stray.test/hello");			// its certificate is no good: HTTP was asked for
	WELL(g, "http://stray.test/hello", "Hello");
	done(&g);
	again();
	g = GET("http://good.test:8080/hello");			// a port of its own stays as it is
	WELL(g, "http://good.test:8080/hello", "Hello");
	done(&g);
	g = fetch("http://good.test/hello", "https://page.test/", NULL, NULL, 0);	// a part of a private page
	WELL(g, "https://good.test/hello", "Hello");
	done(&g);
	g = fetch("http://plain2.test/hello", "https://page.test/", NULL, NULL, 0);
	BAD(g, WEB_NO_ANSWER);
	done(&g);
	g = fetch("http://good.test:8080/hello", "https://page.test/", NULL, NULL, 0);
	BAD(g, WEB_BLOCKED);
	done(&g);
	g = fetch("http://good.test/hello", "http://page.test/", NULL, NULL, 0);	// ... of one that isn't
	WELL(g, "http://good.test/hello", "Hello");
	done(&g);

	// those that are only to be had by HTTPS
	again();
	g = GET("https://strict.test/strict");
	WELL(g, "https://strict.test/strict", "ok");
	done(&g);
	uint8_t kept[400];
	const int n = webnet_strict(kept, sizeof(kept));
	OK(n == 4 + 16, "what is kept of them: %d bytes", n);
	webnet_strict_forget();
	OK(webnet_strict(NULL, 0) == 4, "forgotten");
	webnet_strict_load(kept, n - 1);
	OK(webnet_strict(NULL, 0) == 4, "a spoilt one isn't taken");
	webnet_strict_load(kept, n);
	again();
	g = fetch("http://sub.strict.test/hello", "http://page.test/", NULL, NULL, 0);
	OK(!strncmp(g.url, "https:", 6), "one under it: %s", g.url);
	done(&g);
	g = fetch("http://strict.test/echo", NULL, NULL, "posted", 0);
	WELL(g, "http://strict.test/echo", "POST /echo");
	OK(dialled[0] == 0, "it was posted by HTTP");
	done(&g);
	g = GET("http://notstrict.test/hello");
	OK(g.end == WEB_END && !strcmp(g.url, "http://notstrict.test/hello"), "another whose name ends the same: %s", g.url);
	done(&g);
	late = 2000;						// (it was for 1000 seconds)
	g = fetch("http://strict.test/hello", "http://page.test/", NULL, NULL, 0);
	OK(!strcmp(g.url, "http://strict.test/hello"), "after its time: %s", g.url);
	done(&g);
	late = 0;
	g = GET("https://strict.test/loose");
	OK(webnet_strict(NULL, 0) == 4, "it has taken it back");
	done(&g);

	// certificates
	again();
	static const struct { const char *url, *word; } bad[] = {
		{ "https://old.test/hello", "ran out on 1 June 2025" }, { "https://early.test/hello", "isn't good yet" }, { "https://stray.test/hello", "Nobody" },
		{ "https://wrong.test/hello", "isn't its own but one of Site of the test" }, { "https://less.good.test/hello", "Nobody" },
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		g = GET(bad[i].url);
		BAD(g, WEB_BAD_CERT);
		OK(strstr(g.why, bad[i].word), "%s: %s", bad[i].url, g.why);
		OK(webnet_bad(bad[i].url, why, sizeof(why)) && strstr(why, bad[i].word), "it isn't known for it");
		done(&g);
	}
	webnet_excuse("https://old.test/");			// taken all the same
	g = GET("https://old.test/hello");
	WELL(g, "https://old.test/hello", "Hello");
	done(&g);
	web_safe_t s;
	webnet_safe("https://old.test/", &s);
	OK(s.how == SAFE_EXCUSED && !webnet_bad("https://old.test/", why, sizeof(why)), "excused: %d", s.how);
	g = GET("https://stray.test/hello");			// ... and no other
	BAD(g, WEB_BAD_CERT);
	done(&g);
	again();
	g = GET("https://old.test/hello");			// ... nor for ever
	BAD(g, WEB_BAD_CERT);
	done(&g);
	late = -1;
	webnet_start("x");
	const uint32_t t0 = hw_ms();
	g = GET("https://thirteen.good.test/hello");
	BAD(g, WEB_BAD_CERT);
	OK(hw_ms() - t0 > 6000 && strstr(g.why, "what day it is"), "without a clock: %s", g.why);
	done(&g);
	late = 0;
}

static void near(void)
{
	char why[300];
	again();
	// a page from outside gets nothing from the network the P4 is on
	got_t g = fetch("http://192.168.1.1/hello", "http://page.test/", NULL, NULL, 0);
	BAD(g, WEB_BLOCKED);
	done(&g);
	g = fetch("http://near.test/hello", "http://page.test/", NULL, NULL, 0);
	BAD(g, WEB_BLOCKED);
	done(&g);
	webnet_shown("http://good.test/");
	g = GET("http://good.test/to?u=http://192.168.1.1/hello");
	BAD(g, WEB_BLOCKED);
	OK(webnet_bad("http://192.168.1.1/hello", why, sizeof(why)) && strstr(why, "192.168.1.1"), "why: %s", why);
	done(&g);
	webnet_excuse("http://192.168.1.1/hello");		// (as a hotel's Wi-Fi does)
	g = GET("http://192.168.1.1/hello");
	WELL(g, "http://192.168.1.1/hello", "Hello");
	done(&g);
	again();
	webnet_by_hand("http://192.168.1.1/hello");		// whoever holds it may
	g = GET("http://192.168.1.1/hello");
	WELL(g, "http://192.168.1.1/hello", "Hello");
	OK(g.hops == 0 && dialled[1] == 0, "HTTPS was tried there");
	done(&g);
	webnet_shown("http://192.168.1.1/hello");
	webnet_by_hand("http://good.test/");
	g = fetch("http://192.168.1.1/hello", "http://192.168.1.1/hello", NULL, NULL, 0);	// its own parts,
	WELL(g, "http://192.168.1.1/hello", "Hello");
	done(&g);
	g = GET("http://router/hello");							// and a link there to another one
	WELL(g, "http://router/hello", "Hello");
	done(&g);
	g = GET("http://loop.test/hello");
	BAD(g, WEB_BLOCKED);
	done(&g);
	static const char *const no[] = { "http://127.0.0.1/", "http://0.0.0.0/", "http://224.0.0.1/", "http://255.255.255.255/", "http://good.test:25/", "http://good.test:6667/" };
	for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++) {
		webnet_by_hand(no[i]);
		g = GET(no[i]);
		BAD(g, WEB_BLOCKED);
		done(&g);
	}
	// a site that is outside, and then says that it is in here
	again();
	g = GET("http://mover.test/hello");
	OK(g.end == WEB_END, "outside");
	done(&g);
	webnet_shown("http://mover.test/hello");
	moved = "mover.test";
	usleep(10000);
	g = fetch("http://mover.test/drop", NULL, NULL, NULL, 0);	// (it hangs up, so that it has to be called anew)
	done(&g);
	g = GET("http://mover.test/hello");
	BAD(g, WEB_BLOCKED);
	done(&g);
	moved = NULL;
	// the router's own certificate
	webnet_by_hand("https://self.test/hello");
	g = GET("https://self.test/hello");
	BAD(g, WEB_BAD_CERT);
	OK(strstr(g.why, "isn't its own") || strstr(g.why, "usual"), "%s", g.why);
	done(&g);
	webnet_excuse("https://self.test/hello");
	g = GET("https://self.test/hello");
	WELL(g, "https://self.test/hello", "Hello");
	done(&g);
}

static void faults(void)
{
	again();
	got_t g = GET("http://nowhere.test/");
	BAD(g, WEB_NO_HOST);
	done(&g);
	g = GET("https://good.test:444/");
	BAD(g, WEB_NO_ANSWER);
	done(&g);
	there = false;
	g = GET("https://good.test/");
	BAD(g, WEB_NO_NET);
	done(&g);
	g = GET("http://good.test/");
	BAD(g, WEB_NO_NET);
	done(&g);
	there = true;
	// dropped in the middle of a wait, and closed in the middle of everything
	const web_ask_t a = { .url = "https://good.test/hang", .head = "", .what = WEB_FOR_PAGE };
	int id[8];
	for (int i = 0; i < 8; i++)
		id[i] = webnet_ask(&a);
	usleep(300000);
	for (int i = 0; i < 8; i++)
		webnet_drop(id[i]);
	uint32_t t0 = hw_ms();
	g = GET("https://good.test/hello");
	WELL(g, "https://good.test/hello", "Hello");
	OK(hw_ms() - t0 < 1500, "the ones that weren't wanted held it up for %u ms", hw_ms() - t0);
	done(&g);
	for (int i = 0; i < 8; i++)
		id[i] = webnet_ask(&a);
	usleep(200000);
	webnet_stop();
	OK(!webnet_ask(&a), "it is asked although it is closed");
	usleep(200000);
	webnet_start("Mozilla/5.0 (test)");
	t0 = hw_ms();
	g = GET("https://good.test/hello");
	WELL(g, "https://good.test/hello", "Hello");
	OK(hw_ms() - t0 < 1500, "%u ms after it was closed", hw_ms() - t0);
	done(&g);
}

static web_save_t saved(void)
{
	web_save_t s;
	const uint32_t t0 = hw_ms();
	do {
		usleep(1000);
		webnet_saving(&s);
	} while (s.state == SAVE_GOING && hw_ms() - t0 < 20000);
	return s;
}
static void files(const char *dir)
{
	char p[300], q[320];
	again();
	snprintf(p, sizeof(p), "%s/a file.bin", dir);
	snprintf(q, sizeof(q), "%s.part", p);
	OK(webnet_save("http://good.test:8080/to?u=/big%3Fn=700000", "Cookie: a=b\r\n", p, "a file.bin"), "begun");
	OK(!webnet_save("https://good.test/hello", "", p, "x"), "a second one");
	web_save_t s = saved();
	OK(s.state == SAVE_DONE && s.have == 700000 && s.all == 700000 && !strcmp(s.name, "a file.bin"), "saved: %d, %u of %u, %s", s.state, s.have, s.all, s.why);
	FILE *f = fopen(p, "rb");
	size_t n = 0;
	bool same = f != NULL;
	for (int c; f && (c = fgetc(f)) != EOF; n++)
		same = same && (uint8_t)c == (uint8_t)(n * 7);
	OK(same && n == 700000 && access(q, F_OK) != 0, "what is in it: %zu", n);
	if (f)
		fclose(f);
	// again: it takes the old one's place, and one that doesn't come leaves that as it is (the rename here is a FAT card's: fat_name.c)
	struct stat st;
	webnet_save_stop();
	OK(webnet_save("http://good.test:8080/big?n=300000", "", p, "a file.bin"), "begun again");
	s = saved();
	OK(s.state == SAVE_DONE && !stat(p, &st) && st.st_size == 300000 && access(q, F_OK) != 0, "again: %d, %s, %ld", s.state, s.why, (long)st.st_size);
	webnet_save_stop();
	OK(webnet_save("https://good.test/cut", "", p, "a file.bin"), "begun once more");
	s = saved();
	OK(s.state == SAVE_BROKE && !stat(p, &st) && st.st_size == 300000 && access(q, F_OK) != 0, "the old one is gone: %d, %s", s.state, s.why);
	unlink(p);
	static const struct { const char *url, *word; } bad[] = {
		{ "https://good.test/no", "says no (404)" }, { "https://good.test/cut", "came" }, { "https://old.test/hello", "ran out" }, { "http://192.168.1.1/hello", "network" },
		{ "https://good.test/to?u=http://good.test/hello", "private" }, { "https://good.test/to?u=http://192.168.1.1/hello", "private" }, { "https://nowhere.test/", "found" },
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		webnet_save_stop();
		OK(webnet_save(bad[i].url, "", p, "x"), "%s begun", bad[i].url);
		s = saved();
		OK(s.state == SAVE_BROKE && strstr(s.why, bad[i].word), "%s: %d, %s", bad[i].url, s.state, s.why);
		OK(access(p, F_OK) != 0 && access(q, F_OK) != 0, "%s: something is left of it", bad[i].url);
	}
	webnet_save_stop();
	// one that comes for somebody else (webtask_lend): the browser is closed meanwhile, which ends what its page asked for and not that, and is opened again
	const web_ask_t a = { .url = "https://good.test/hang", .head = "", .what = WEB_FOR_PAGE };
	web_got_t w;
	const int page = webnet_ask(&a);
	OK(page && webnet_save("http://good.test:8080/big?n=900000", "", p, "a file.bin"), "begun beside a page");
	webnet_leave();
	OK(webnet_got(page, &w) == WEB_FAILED, "the page is still waited for");
	webnet_start("Mozilla/5.0 (test)");
	s = saved();
	OK(s.state == SAVE_DONE && !stat(p, &st) && st.st_size == 900000, "with the browser closed on the way: %d, %s, %ld", s.state, s.why, (long)st.st_size);
	webnet_save_stop();
	// stopped in the middle, while it waits for more: what there was of that name stays, and nothing else of it is left. By the browser's
	// closing (0), or by hand (1), after which it is asked for once more at once, and comes whole
	for (int how = 0; how < 2; how++) {
		const uint32_t t0 = hw_ms();
		OK(webnet_save("https://good.test/stuck", "", p, "x"), "begun");
		do {
			usleep(1000);
			webnet_saving(&s);
		} while (s.have < 5000 && hw_ms() - t0 < 10000);
		OK(s.state == SAVE_GOING && s.have == 5000 && s.all == 90000 && !access(q, F_OK), "on its way: %d, %u of %u", s.state, s.have, s.all);
		if (how) {
			webnet_save_stop();
			OK(webnet_save("http://good.test:8080/big?n=600000", "", p, "x"), "begun again at once");
			s = saved();
			OK(s.state == SAVE_DONE && s.have == 600000, "again: %d, %u, %s", s.state, s.have, s.why);
			usleep(300000);
		} else {
			webnet_stop();
			webnet_saving(&s);
			OK(s.state == SAVE_BROKE && strstr(s.why, "closed"), "all of it ended: %d, %s", s.state, s.why);
			for (int i = 0; i < 100 && !access(q, F_OK); i++)
				usleep(20000);
		}
		const bool there = !stat(p, &st);
		OK(there && st.st_size == (how ? 600000 : 900000) && access(q, F_OK) != 0, "what there is of it: %d, %ld, %d", there, (long)st.st_size, access(q, F_OK));
		again();
	}
	// ... before it has even begun
	OK(webnet_save("https://good.test/stuck", "", p, "x"), "begun");
	webnet_save_stop();
	usleep(300000);
	OK(!stat(p, &st) && st.st_size == 600000 && access(q, F_OK) != 0, "stopped at once");
	again();
	unlink(p);
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : "build/webnet";
	char cmd[600], roots[300];
	snprintf(cmd, sizeof(cmd), "rm -rf %s && mkdir -p %s", dir, dir);
	if (system(cmd) != 0)
		return 1;
	int in[2], out[2], fd;
	while ((fd = open("/dev/null", O_RDWR)) >= 0 && fd < 3)
		;			// (where it is run with nothing to read from, the pipes would take the places of that)
	close(fd);
	if (pipe(in) || pipe(out))
		return 1;
	const pid_t child = fork();
	if (!child) {
		dup2(in[0], 0);
		dup2(out[1], 1);
		close(in[1]);
		close(out[0]);
		execlp("python3", "python3", "web_server.py", dir, (char *)NULL);
		_exit(1);
	}
	close(in[0]);
	close(out[1]);
	char line[100] = "";
	size_t n = 0;
	while (n < sizeof(line) - 1 && !strchr(line, '\n') && read(out[0], line + n, 1) == 1)	// (it can come a bit at a time)
		n++;
	if (sscanf(line, "%d %d %d", &port[0], &port[1], &port[2]) != 3) {
		printf("webnet: the pretend sites didn't start\n");
		return 1;
	}
	snprintf(roots, sizeof(roots), "%s/root.crt", dir);
	wire_roots = roots;
	wire_try_find = plain_find;
	wire_try_dial = dial;
	webnet_start("Mozilla/5.0 (test)");
	fetching();
	privacy();
	near();
	faults();
	files(dir);
	webnet_stop();
	close(in[1]);
	kill(child, 15);
	waitpid(child, NULL, 0);
	printf("webnet: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
