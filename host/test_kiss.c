// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The radio as a KISS TNC for apps on the Wi-Fi (p4/kiss.c), over this computer's own network: frames both ways with every byte there is in
// them, in pieces of any size; what isn't a frame; more apps than there is room for; one that doesn't read what it is sent, and one that
// goes away; switched off and on
#include "../main/p4/kiss.h"
#include "../main/hw.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 40) printf("FAILED test_kiss.c:%d: %s\n", __LINE__, #x); } } while (0)
static uint32_t seed = 4711;
static uint32_t rnd(uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static struct { int n; uint8_t b[KISS_FRAME]; } got[4000];	// what has come out of it for the air
static int ngot;
static bool full;
static bool out(const uint8_t *f, int n)
{
	pthread_mutex_lock(&mx);
	const bool ok = !full && ngot < 4000;
	if (ok) {
		got[ngot].n = n;
		memcpy(got[ngot++].b, f, (size_t)n);
	}
	pthread_mutex_unlock(&mx);
	return ok;
}
static int come(void) { pthread_mutex_lock(&mx); const int n = ngot; pthread_mutex_unlock(&mx); return n; }
static bool until(bool (*so)(int), int what, int ms)
{
	for (; ms > 0; ms -= 5) {
		if (so(what))
			return true;
		usleep(5000);
	}
	return so(what);
}
static bool so_many(int n) { return come() >= n; }
static bool apps(int n) { return kiss_count() == n; }
static bool is_up(int y) { return kiss_up() == (y != 0); }

static int app(int rcvbuf)			// an app that connects. Below 0: it can't
{
	const struct sockaddr_in at = { .sin_family = AF_INET, .sin_port = htons(kiss_port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	const int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
	if (rcvbuf)
		setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	if (connect(s, (const struct sockaddr *)&at, sizeof(at))) {
		close(s);
		return -1;
	}
	return s;
}
static int in_kiss(uint8_t *k, const uint8_t *f, int n, uint8_t type)
{
	int m = 0;
	k[m++] = 0xC0;
	k[m++] = type;
	for (int i = 0; i < n; i++) {
		if (f[i] == 0xC0 || f[i] == 0xDB) {
			k[m++] = 0xDB;
			k[m++] = f[i] == 0xC0 ? 0xDC : 0xDD;
		} else {
			k[m++] = f[i];
		}
	}
	k[m++] = 0xC0;
	return m;
}
static void a_frame(uint8_t *f, int n)		// with many of the two that have to be written otherwise
{
	for (int i = 0; i < n; i++)
		f[i] = rnd(4) ? (uint8_t)rnd(256) : rnd(2) ? 0xC0 : 0xDB;
}
static int hear(int s, uint8_t *b, int max, int ms)	// what has come within that time
{
	int n = 0;
	struct pollfd p = { .fd = s, .events = POLLIN };
	while (n < max && poll(&p, 1, ms) > 0) {
		const int k = (int)recv(s, b + n, (size_t)(max - n), 0);
		if (k <= 0)
			return n ? n : k ? n : -1;
		n += k;
		ms = ms ? 120 : 0;
	}
	return n;
}

int main(void)
{
	static uint8_t f[40][KISS_FRAME], k[200000], b[200000];
	int len[40];
	signal(SIGPIPE, SIG_IGN);
	kiss_port = (uint16_t)(20000 + (time(NULL) * 7 + getpid()) % 20000);
	CHECK(!kiss_up() && !kiss_count() && app(0) < 0);
	kiss_want(true, out);
	CHECK(until(is_up, 1, 3000));
	int s = app(0);
	CHECK(s >= 0 && until(apps, 1, 3000));

	// ---- from the app to the air: many of them, in pieces of any size ----
	int m = 0, n0 = 0;
	for (int i = 0; i < 40; i++) {
		len[i] = i < 2 ? (i ? KISS_FRAME : KISS_LEAST) : KISS_LEAST + (int)rnd(KISS_FRAME - KISS_LEAST + 1);
		a_frame(f[i], len[i]);
		m += in_kiss(k + m, f[i], len[i], (uint8_t)(rnd(3) ? 0 : rnd(12) << 4));	// (whichever of its ports it takes the radio for; the twelfth can't be written)
		if (rnd(3) == 0)
			k[m++] = 0xC0;				// (some put two between them)
	}
	for (int at = 0; at < m;) {
		int w = 1 + (int)rnd(rnd(3) ? 40 : 900);
		w = w < m - at ? w : m - at;
		CHECK(send(s, k + at, (size_t)w, 0) == w);
		at += w;
		if (rnd(4) == 0)
			usleep(1000 * rnd(8));
	}
	CHECK(until(so_many, 40, 5000));
	for (int i = 0; i < 40; i++)
		CHECK(got[i].n == len[i] && !memcmp(got[i].b, f[i], (size_t)len[i]));
	n0 = come();

	// ---- what isn't one: its knobs, one that is too short, one that is too long, bytes before the first, a half one, nonsense ----
	uint8_t one[KISS_FRAME + 200];
	a_frame(one, sizeof(one));
	m = 0;
	memset(k, 0x55, 30);
	m = 30;
	for (int c = 1; c < 16; c++)
		m += in_kiss(k + m, one, 20, (uint8_t)c);
	m += in_kiss(k + m, one, 1, 0);
	m += in_kiss(k + m, one, KISS_LEAST - 1, 0);
	m += in_kiss(k + m, one, KISS_FRAME + 1, 0);
	m += in_kiss(k + m, one, KISS_FRAME + 200, 0);
	m += in_kiss(k + m, one, 0, 0);
	CHECK(send(s, k, (size_t)m, 0) == m);
	usleep(400000);
	CHECK(come() == n0 && kiss_count() == 1);
	m = in_kiss(k, one, 100, 0);			// (and it takes a right one after all that)
	CHECK(send(s, k, (size_t)m, 0) == m && until(so_many, n0 + 1, 3000) && got[n0].n == 100 && !memcmp(got[n0].b, one, 100));
	for (int i = 0; i < 20000; i++)
		k[i] = (uint8_t)rnd(256);
	CHECK(send(s, k, 20000, 0) == 20000);
	usleep(500000);
	CHECK(kiss_count() == 1);
	for (int i = n0; i < come(); i++)
		CHECK(got[i].n >= KISS_LEAST && got[i].n <= KISS_FRAME);

	// ---- from the air to all of them; more than there is room for are turned away ----
	int t[KISS_APPS + 1] = { s };
	for (int i = 1; i <= KISS_APPS; i++)
		t[i] = app(0);
	CHECK(until(apps, KISS_APPS, 3000));
	CHECK(hear(t[KISS_APPS], b, 10, 2000) == -1);
	close(t[KISS_APPS]);
	m = 0;
	for (int i = 0; i < 20; i++) {
		kiss_heard(f[i], len[i]);
		m += in_kiss(k + m, f[i], len[i], 0);
	}
	kiss_heard(one, 0);
	kiss_heard(one, KISS_FRAME + 1);
	for (int i = 0; i < KISS_APPS; i++) {
		const int n = hear(t[i], b, sizeof(b), 3000);
		CHECK(n == m && !memcmp(b, k, (size_t)n));
	}

	// ---- one goes away, one closes the door behind it, one doesn't read: that one is let go, the others go on ----
	close(t[1]);
	CHECK(until(apps, KISS_APPS - 1, 3000));
	struct linger hard = { 1, 0 };
	setsockopt(t[2], SOL_SOCKET, SO_LINGER, &hard, sizeof(hard));
	close(t[2]);
	CHECK(until(apps, KISS_APPS - 2, 3000));
	const int deaf = app(2048);
	CHECK(deaf >= 0 && until(apps, KISS_APPS - 1, 3000));
	long all = 0, right = 0;
	for (int i = 0; i < 60000 && kiss_count() == KISS_APPS - 1; i++) {
		kiss_heard(f[1], len[1]);
		if (i % 20 == 19) {
			all += hear(t[0], b, sizeof(b), 0);
			right += hear(t[3], b, sizeof(b), 0);
			usleep(1000);
		}
	}
	CHECK(kiss_count() == KISS_APPS - 2 && all > 10000 && right > 10000);
	close(deaf);
	usleep(200000);
	(void)hear(t[0], b, sizeof(b), 100);
	kiss_heard(f[5], len[5]);
	m = in_kiss(k, f[5], len[5], 0);
	const int n = hear(t[0], b, sizeof(b), 2000);
	CHECK(n >= m && !memcmp(b + n - m, k, (size_t)m));

	// ---- the radio's queue is full: what comes then is let go, and the app stays ----
	full = true;
	n0 = come();
	m = in_kiss(k, one, 50, 0);
	CHECK(send(t[0], k, (size_t)m, 0) == m);
	usleep(300000);
	CHECK(come() == n0 && kiss_count() == KISS_APPS - 2);
	full = false;

	// ---- off, and on again ----
	kiss_want(false, NULL);
	CHECK(until(is_up, 0, 3000) && kiss_count() == 0 && app(0) < 0 && hear(t[0], b, 10, 2000) == -1);
	kiss_heard(f[0], len[0]);
	close(t[0]);
	close(t[3]);
	for (int i = 0; i < 6; i++) {
		for (int w = 0; w < 100; w++) {	// (it is asked for again and again, as the screens do: it may only just be going)
			kiss_want(true, out);
			usleep(5000);
		}
		CHECK(kiss_up());
		s = app(0);
		CHECK(s >= 0 && until(apps, 1, 3000) && hear(s, b, 10, 100) == 0);	// (nothing from before)
		n0 = come();
		m = in_kiss(k, one, 60, 0);
		CHECK(send(s, k, (size_t)m, 0) == m && until(so_many, n0 + 1, 3000));
		if (i % 2)
			close(s);
		kiss_want(false, NULL);
		if (i % 3)
			CHECK(until(is_up, 0, 3000));
		if (!(i % 2))
			close(s);
	}
	CHECK(until(is_up, 0, 3000));
	printf("KISS for apps: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
