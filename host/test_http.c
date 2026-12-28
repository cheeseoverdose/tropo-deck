// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The web browser's HTTP (../main/p4/httpc.c): what it asks, and answers that come whole, in bits, cut short and spoilt
#include "../main/p4/httpc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static int fails, checks;
#define S(r) ((r) ? (r) : "")
#define OK(c, ...) do { checks++; if (!(c)) { fails++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static bool begins(const char *s, const char *with) { return !strncmp(s, with, strlen(with)); }

static uint32_t seed = 1;
static uint32_t rnd(uint32_t of)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed % of;
}

// ---- Addresses -----------------------------------------------------------------------------------------------------
static void addresses(void)
{
	static const struct { const char *s; bool good, https; const char *host; int port; const char *path; } t[] = {
		{ "http://a.test", true, false, "a.test", 80, "" },
		{ "https://A.Test/x?y=1#z", true, true, "a.test", 443, "/x?y=1#z" },
		{ "HTTPS://a.test:8443?q", true, true, "a.test", 8443, "?q" },
		{ "http://a.test#top", true, false, "a.test", 80, "" },
		{ "http://user:pa@ss@b.test/", true, false, "b.test", 80, "/" },
		{ "http://good.test@evil.test/", true, false, "evil.test", 80, "/" },
		{ "http://good.test/@evil.test", true, false, "good.test", 80, "/@evil.test" },
		{ "http://192.168.1.1:80/", true, false, "192.168.1.1", 80, "/" },
		{ "http://[fe80::1]:81/a", true, false, "fe80::1", 81, "/a" },
		{ "http://[::1]", true, false, "::1", 80, "" },
		{ "http://a.test:", true, false, "a.test", 80, "" },
		{ "ftp://a.test/", false, 0, 0, 0, 0 }, { "a.test", false, 0, 0, 0, 0 }, { "", false, 0, 0, 0, 0 }, { "http://", false, 0, 0, 0, 0 },
		{ "http:///x", false, 0, 0, 0, 0 }, { "http://a.test:0/", false, 0, 0, 0, 0 }, { "http://a.test:65536/", false, 0, 0, 0, 0 },
		{ "http://a.test:80x/", false, 0, 0, 0, 0 }, { "http://a.test:-1/", false, 0, 0, 0, 0 }, { "http://a b.test/", false, 0, 0, 0, 0 },
		{ "http://a.test\r\nX: y/", false, 0, 0, 0, 0 }, { "http://[::1/", false, 0, 0, 0, 0 }, { "http://[::1]x/", false, 0, 0, 0, 0 },
		{ "http://a.test:99999999999999/", false, 0, 0, 0, 0 }, { "http://a%2etest/", false, 0, 0, 0, 0 },
	};
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		httpc_url_t u;
		const bool g = httpc_url(t[i].s, &u);
		OK(g == t[i].good, "%s is %staken", t[i].s, g ? "" : "not ");
		if (g && t[i].good)
			OK(u.https == t[i].https && !strcmp(u.host, t[i].host) && u.port == t[i].port && !strcmp(u.path, t[i].path), "%s: %d %s %d %s", t[i].s, u.https,
			   u.host, u.port, u.path);
	}
	char far[600] = "http://";
	memset(far + 7, 'a', 300);
	httpc_url_t u;
	OK(!httpc_url(far, &u), "a name of 300 letters");
}

// ---- What is asked -------------------------------------------------------------------------------------------------
static void asks(void)
{
	httpc_url_t u;
	size_t n;
	(void)httpc_url("https://a.test:8443/a b?x=\r\nEvil: 1#frag", &u);
	const httpc_ask_t a = { .agent = "Test", .head = "Referer: https://b.test/\r\nHost: evil.test\r\nX-One: 1\r\nCONNECTION: close\r\nno colon\r\n\r\nX-Two: 2\r\nCookie: a=b" };
	char *r = httpc_request(&u, &a, &n);
	OK(r && strlen(r) == n, "its length");
	OK(r && begins(r, "GET /a%20b?x=%0D%0AEvil:%201 HTTP/1.1\r\nHost: a.test:8443\r\nUser-Agent: Test\r\n"), "it begins: %.90s", S(r));
	OK(r && strstr(r, "\r\nReferer: https://b.test/\r\n") && strstr(r, "\r\nX-One: 1\r\n") && strstr(r, "\r\nX-Two: 2\r\n") && strstr(r, "\r\nCookie: a=b\r\n"), "its lines");
	OK(r && !strstr(r, "evil.test") && !strstr(r, "close") && !strstr(r, "no colon"), "those it isn't to have");
	OK(r && !strcmp(r + n - 4, "\r\n\r\n") && strstr(r, "\r\n\r\n") == r + n - 4, "it ends once");
	free(r);
	(void)httpc_url("http://[::1]?q", &u);
	const httpc_ask_t p = { .agent = "Test", .head = "Accept: text/css\r\n", .post = true, .type = "text/plain", .body_n = 12 };
	r = httpc_request(&u, &p, &n);
	OK(r && begins(r, "POST /?q HTTP/1.1\r\nHost: [::1]\r\n"), "a post: %.60s", S(r));
	OK(r && strstr(r, "\r\nContent-Type: text/plain\r\nContent-Length: 12\r\n") && strstr(r, "\r\nAccept: text/css\r\n") && !strstr(r, "text/html"), "its lines: %s", S(r));
	free(r);
}

// ---- What comes back -----------------------------------------------------------------------------------------------
typedef struct {
	int end, status;		// HC_END or HC_BAD
	bool keep;
	uint8_t *b;
	size_t n, left;
	char *head;
	size_t head_n;
	const char *why;
} got_t;
static got_t take(const uint8_t *in, size_t n, size_t piece, bool closes)	// piece 0: of any size
{
	got_t g = { .end = HC_MORE };
	httpc_t h;
	httpc_begin(&h);
	size_t at = 0, room = 0;
	while (g.end == HC_MORE) {
		size_t k = piece ? piece : 1 + rnd(rnd(4) ? 40 : 4000);
		if (k > n - at)
			k = n - at;
		if (!k) {
			g.end = closes ? httpc_closed(&h) : HC_BAD;
			g.why = h.why;
			break;
		}
		uint8_t *c = malloc(k);		// (its own, so that a step too far is seen)
		memcpy(c, in + at, k);
		const uint8_t *p = c;
		size_t left = k;
		for (;;) {
			const int r = httpc_next(&h, &p, &left);
			if (r == HC_MORE) {
				OK(!left, "%zu of %zu left behind", left, k);
				break;
			}
			if (r == HC_HEAD) {
				g.status = h.status;
				free(g.head);
				g.head_n = h.head_n + 1;
				g.head = malloc(g.head_n + 1);
				if (h.head)
					memcpy(g.head, h.head, g.head_n);
				else
					g.head[0] = 0;
			} else if (r == HC_BODY) {
				if (g.n + h.n > room) {
					room = (g.n + h.n) * 2;
					g.b = realloc(g.b, room);
				}
				memcpy(g.b + g.n, h.b, h.n);
				g.n += h.n;
				if (g.n > 64u << 20) {
					g.end = HC_BAD;
					break;
				}
			} else {
				g.end = r;
				g.keep = h.keep;
				g.why = h.why;
				g.left = n - at - (k - left);
				break;
			}
		}
		free(c);
		at += k;
	}
	httpc_end(&h);
	return g;
}
static void done(got_t *g) { free(g->b); free(g->head); }
static const char *said(const got_t *g, const char *name)
{
	const size_t k = strlen(name);
	for (const char *l = g->head; l && *l; l += strlen(l) + 1)
		if (!strncmp(l, name, k) && l[k] == ':')
			return l + k + 1;
	return NULL;
}

static size_t pack(const uint8_t *in, size_t n, uint8_t *out, size_t room, int how)	// how: 31 gzip, 15 zlib, -15 neither
{
	z_stream z = { 0 };
	deflateInit2(&z, 9, Z_DEFLATED, how, 8, Z_DEFAULT_STRATEGY);
	z.next_in = (Bytef *)(uintptr_t)in;
	z.avail_in = (uInt)n;
	z.next_out = out;
	z.avail_out = (uInt)room;
	deflate(&z, Z_FINISH);
	const size_t k = z.total_out;
	deflateEnd(&z);
	return k;
}
static size_t chunks(const uint8_t *in, size_t n, uint8_t *out, size_t most, const char *tail)
{
	size_t o = 0;
	for (size_t i = 0; i < n;) {
		size_t k = 1 + rnd((uint32_t)most);
		if (k > n - i)
			k = n - i;
		o += (size_t)sprintf((char *)out + o, rnd(3) ? "%zx\r\n" : "%zX;name=\"value\"\r\n", k);
		memcpy(out + o, in + i, k);
		o += k;
		out[o++] = '\r';
		out[o++] = '\n';
		i += k;
	}
	return o + (size_t)sprintf((char *)out + o, "0\r\n%s\r\n", tail);
}

#define BODY 200000
static uint8_t body[BODY], packed[BODY * 2], wire[BODY * 6];
static size_t answer(int kind, size_t n, bool *closes)		// one with all of body's first n bytes in it, each kind in a way of its own
{
	size_t k, o;
	*closes = false;
	switch (kind) {
	case 0:
		o = (size_t)sprintf((char *)wire, "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %zu\r\n\r\n", n);
		memcpy(wire + o, body, n);
		return o + n;
	case 1:
		o = (size_t)sprintf((char *)wire, "HTTP/1.0 200 OK\nContent-Type: text/html\n\n");
		memcpy(wire + o, body, n);
		*closes = true;
		return o + n;
	case 2:
		o = (size_t)sprintf((char *)wire, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Type: text/html\r\n\r\n");
		return o + chunks(body, n, wire + o, 5000, "");
	case 3:
		k = pack(body, n, packed, sizeof(packed), 31);
		o = (size_t)sprintf((char *)wire, "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Encoding: gzip\r\nContent-Length: %zu\r\n\r\n", k);
		memcpy(wire + o, packed, k);
		return o + k;
	case 4:
		k = pack(body, n, packed, sizeof(packed), 31);
		o = (size_t)sprintf((char *)wire, "HTTP/1.1 200 OK\r\nContent-Encoding: GZIP\r\nContent-Type: text/html\r\nTransfer-Encoding: Chunked\r\n\r\n");
		return o + chunks(packed, k, wire + o, 7, "Trailer: x\r\n");
	case 5:
		k = pack(body, n, packed, sizeof(packed), 15);
		o = (size_t)sprintf((char *)wire, "HTTP/1.1 200 OK\r\nContent-Encoding: deflate\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n");
		memcpy(wire + o, packed, k);
		*closes = true;
		return o + k;
	case 6:
		k = pack(body, n, packed, sizeof(packed), -15);
		o = (size_t)sprintf((char *)wire, "HTTP/1.1 200 OK\r\nContent-Encoding: deflate\r\nContent-Type: text/html\r\nContent-Length: %zu\r\n\r\n", k);
		memcpy(wire + o, packed, k);
		return o + k;
	default: {			// gzip with all that its header may have
		static const uint8_t g[] = { 0x1F, 0x8B, 8, 2 | 4 | 8 | 16, 0, 0, 0, 0, 0, 3, 5, 0, 'e', 'x', 't', 'r', 'a', 'n', 'a', 'm', 'e', 0, 's', 'a', 'y', 0, 1, 2 };
		o = (size_t)sprintf((char *)wire, "HTTP/1.1 200 OK\r\nContent-Encoding: x-gzip\r\nContent-Type: text/html\r\nTransfer-Encoding: chunked\r\n\r\n");
		memcpy(packed, g, sizeof(g));
		k = sizeof(g) + pack(body, n, packed + sizeof(g), sizeof(packed) - sizeof(g) - 8, -15);
		memset(packed + k, 0, 8);
		return o + chunks(packed, k + 8, wire + o, 3, "");
	}
	}
}

static void answers(void)
{
	for (size_t i = 0; i < BODY; i++)
		body[i] = rnd(8) ? (uint8_t)"abcdefgh <p>"[rnd(12)] : (uint8_t)rnd(256);
	static const size_t sizes[] = { 1, 2, 100, 32767, 32768, 32769, 65536, 70000, BODY };
	for (int kind = 0; kind < 8; kind++)
		for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++)
			for (int piece = 0; piece < 4; piece++) {
				bool closes;
				const size_t n = sizes[s], k = answer(kind, n, &closes);
				static const size_t of[4] = { 0, 1, 1460, 1u << 30 };
				if (piece == 1 && n > 40000)
					continue;
				got_t g = take(wire, k, of[piece], closes);
				OK(g.end == HC_END && g.status == 200 && g.n == n && !memcmp(g.b, body, n), "kind %d, %zu bytes, pieces of %zu: end %d, %zu bytes, %s", kind, n,
				   of[piece], g.end, g.n, g.why ? g.why : "");
				OK(g.keep == !closes, "kind %d: keep %d", kind, g.keep);
				const char *t = said(&g, "Content-Type");
				OK(t && !strcmp(t, " text/html"), "kind %d: its type", kind);
				OK(!said(&g, "Content-Encoding") && !said(&g, "Transfer-Encoding") && (kind == 0 || !said(&g, "Content-Length")), "kind %d: what isn't so any more is told", kind);
				done(&g);
				// ... and cut short: never taken for all of it, but where only its end says how long it is
				if (n > 100) {
					const size_t less = k - 1 - rnd((uint32_t)(n < 3000 ? 20 : 2000));
					g = take(wire, less, 0, true);
					OK(kind == 1 ? g.end == HC_END : g.end == HC_BAD || g.n == n, "kind %d, %zu bytes: %zu of %zu, and it ends well", kind, n, less, k);
					done(&g);
				}
			}

	static const struct { const char *s; int end, status; const char *body; bool closes, keep; } t[] = {
		{ "HTTP/1.1 204 No Content\r\n\r\nHTTP/1.1", HC_END, 204, "", false, false },
		{ "HTTP/1.1 304 Not Modified\r\nContent-Length: 500\r\n\r\n", HC_END, 304, "", false, true },
		{ "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n", HC_END, 200, "", false, true },
		{ "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: 0\r\n\r\n", HC_END, 200, "", false, true },
		{ "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\nLink: x\r\n\r\nHTTP/1.1 200\r\nContent-Length: 2\r\n\r\nhi", HC_END, 200, "hi", false, true },
		{ "\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nhi", HC_END, 200, "hi", false, true },
		{ "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: Keep-Alive, Close\r\n\r\nhi", HC_END, 200, "hi", false, false },
		{ "HTTP/1.0 200 OK\r\nContent-Length: 2\r\nConnection: keep-alive\r\n\r\nhi", HC_END, 200, "hi", false, true },
		{ "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n", HC_END, 200, "abc", false, true },
		{ "HTTP/1.1 200 OK\r\nContent-Length: 2, 2\r\n\r\nhi", HC_END, 200, "hi", false, true },
		{ "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhi", HC_BAD, 200, "hi", true, false },
		{ "HTTP/1.1 200 OK\r\nContent-Length: -5\r\n\r\nhi", HC_BAD, 0, NULL, true, false },
		{ "HTTP/1.1 200 OK\r\nContent-Length: 5x\r\n\r\nhi", HC_BAD, 0, NULL, true, false },
		{ "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", HC_BAD, 200, NULL, true, false },
		{ "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n-1\r\n", HC_BAD, 200, NULL, true, false },
		{ "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nffffffffffffffffffff\r\n", HC_BAD, 200, NULL, true, false },
		{ "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nabc\r\n0\r\n\r\n", HC_BAD, 200, NULL, true, false },
		{ "HTTP/1.1 200 OK\r\nContent-Encoding: br\r\n\r\nxx", HC_BAD, 0, NULL, true, false },
		{ "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\n\r\nplain text", HC_BAD, 200, NULL, true, false },
		{ "HTTP/1.1 101 Switching\r\n\r\n", HC_BAD, 0, NULL, true, false },
		{ "SSH-2.0-OpenSSH\r\n", HC_BAD, 0, NULL, true, false },
		{ "HTTP/2 200\r\n\r\n", HC_BAD, 0, NULL, true, false },
		{ "HTTP/1.1 999999\r\n\r\n", HC_END, 999, "", true, false },
		{ "HTTP/1.1 20\r\n\r\n", HC_BAD, 0, NULL, true, false },
		{ "", HC_BAD, 0, NULL, true, false },
		{ "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n", HC_BAD, 0, NULL, true, false },
		{ "HTTP/1.1 200 OK\r\n: x\r\nBad\r\n folded\r\nGood: 1\r\nContent-Length: 0\r\n\r\n", HC_END, 200, "", false, true },
	};
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		for (int piece = 0; piece < 3; piece++) {
			got_t g = take((const uint8_t *)t[i].s, strlen(t[i].s), piece == 0 ? 1 : piece == 1 ? 0 : 1u << 30, t[i].closes);
			OK(g.end == t[i].end && g.status == t[i].status, "%.60s: end %d, status %d, %s", t[i].s, g.end, g.status, g.why ? g.why : "");
			if (t[i].body && t[i].end == HC_END)
				OK(g.n == strlen(t[i].body) && !memcmp(g.n ? (char *)g.b : "", t[i].body, g.n), "%.60s: its body", t[i].s);
			if (t[i].end == HC_END && t[i].status != 204)
				OK(g.keep == t[i].keep, "%.60s: keep %d", t[i].s, g.keep);
			OK(g.end == HC_END || g.why, "%.60s: it doesn't say why", t[i].s);
			done(&g);
		}

	// more of a header than is taken
	size_t o = (size_t)sprintf((char *)wire, "HTTP/1.1 200 OK\r\n");
	for (int i = 0; i < 400; i++)
		o += (size_t)sprintf((char *)wire + o, "X-%d: y\r\n", i);
	got_t g = take(wire, o, 0, true);
	OK(g.end == HC_BAD, "400 lines");
	done(&g);
	o = (size_t)sprintf((char *)wire, "HTTP/1.1 200 OK\r\nX: ");
	memset(wire + o, 'x', 20000);
	g = take(wire, o + 20000, 0, true);
	OK(g.end == HC_BAD, "a line of 20,000 letters");
	done(&g);
}

// ---- Spoilt --------------------------------------------------------------------------------------------------------
static void spoilt(int rounds)
{
	int well = 0;
	for (int i = 0; i < rounds; i++) {
		bool closes;
		const size_t n = 1 + rnd(3000);
		size_t k = answer((int)rnd(8), n, &closes);
		const int hits = 1 + (int)rnd(6);
		for (int j = 0; j < hits; j++) {
			const size_t at = rnd(rnd(2) ? (uint32_t)k : k < 200 ? (uint32_t)k : 200);
			if (rnd(3))
				wire[at] = (uint8_t)rnd(256);
			else if (rnd(2))
				wire[at] ^= (uint8_t)(1u << rnd(8));
			else if (k > 10) {
				memmove(wire + at, wire + at + 1, k - at - 1);
				k--;
			}
		}
		got_t g = take(wire, k, 0, rnd(4) != 0);
		well += g.end == HC_END;
		OK(g.end == HC_END || g.end == HC_BAD, "round %d: end %d", i, g.end);
		done(&g);
	}
	printf("http: %d spoilt answers, %d of them good enough all the same\n", rounds, well);
}

int main(int argc, char **argv)
{
	addresses();
	asks();
	answers();
	spoilt(argc > 1 ? atoi(argv[1]) : 20000);
	printf("http: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
