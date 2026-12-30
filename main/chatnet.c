// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "chatnet.h"
#include "hw.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#define PORT CHAT_PORT
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
const char *chatnet_at = "127.0.0.1", *chatnet_all = "127.0.0.1";
uint16_t chatnet_port = CHAT_PORT;
#define PORT chatnet_port
#endif

#define SLOW_MS		10000u		// one that doesn't go on for so long is let go
#define CALL_MS		4000u		// ... or doesn't answer at all

static bool (*is_up)(void);
static int udp = -1, tcp = -1;
static uint32_t opened;			// when it was last tried
static uint32_t used;

// Those that fetch a photo here
#define GIVES 2
typedef struct { int s; uint8_t q[13], nq; FILE *f; uint32_t left, ms; uint16_t n, at; uint8_t b[1460]; } give_t;
static EXT_BSS give_t G_[GIVES];
// ... and the one that is fetched
static struct { int s, k; bool on, called; uint8_t len[4]; uint32_t have, ms; uint8_t *b; chat_ask_t a; } F = { .s = -1 };

static void shut(int *s)
{
	if (*s >= 0)
		close(*s);
	*s = -1;
}

static bool quick(int s)		// it is never waited for
{
	const int f = fcntl(s, F_GETFL, 0);
	return f >= 0 && fcntl(s, F_SETFL, f | O_NONBLOCK) == 0;
}

static struct sockaddr_in place(uint32_t ip, uint16_t port)
{
	struct sockaddr_in a = { 0 };
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = ip;
	a.sin_port = htons(port);
	return a;
}

static uint32_t here(void)
{
#ifdef ESP_PLATFORM
	return htonl(INADDR_ANY);
#else
	return inet_addr(chatnet_at);
#endif
}

static void send_to(const uint8_t *d, size_t n, uint32_t ip, uint16_t port)
{
#ifdef ESP_PLATFORM
	const uint32_t all = htonl(INADDR_BROADCAST);
#else
	const uint32_t all = inet_addr(chatnet_all);
#endif
	const struct sockaddr_in a = place(ip ? ip : all, ip ? port : PORT);
	if (udp >= 0)
		(void)sendto(udp, d, n, 0, (const struct sockaddr *)&a, sizeof(a));	// (what is lost now is made up for later)
}

static void let_go(give_t *g)
{
	shut(&g->s);
	if (g->f)
		fclose(g->f);
	g->f = NULL;
}

static void fetched(bool ok)		// the one that is fetched is over, or the next of those who may have it is asked
{
	shut(&F.s);
	if (!ok && ++F.k < F.a.n) {
		F.called = false;
		F.have = 0;
		return;
	}
	(void)chat_got(F.a.id, ok ? F.b : NULL, F.a.bytes);
	free(F.b);
	F.b = NULL;
	F.on = false;
}

static void all_shut(void)
{
	shut(&udp);
	shut(&tcp);
	for (int i = 0; i < GIVES; i++)
		let_go(&G_[i]);
	if (F.on) {
		F.k = F.a.n;
		fetched(false);
	}
}

static bool all_open(void)
{
	if (udp >= 0 && tcp >= 0)
		return true;
	if (opened && hw_ms() - opened < 3000u)
		return false;
	opened = hw_ms() | 1u;
	const int yes = 1;
	const struct sockaddr_in a = place(here(), PORT);
	udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	tcp = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (udp < 0 || tcp < 0 || setsockopt(udp, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes)) != 0 ||
	    setsockopt(tcp, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) != 0 || !quick(udp) || !quick(tcp) ||
	    bind(udp, (const struct sockaddr *)&a, sizeof(a)) != 0 || bind(tcp, (const struct sockaddr *)&a, sizeof(a)) != 0 || listen(tcp, 2) != 0) {
		shut(&udp);
		shut(&tcp);
		return false;
	}
	return true;
}

// ---- One that asks for a photo: "TCh1", 5, the message's number. Back go how many bytes it has, and those -----------------
static void give_new(void)
{
	const int s = accept(tcp, NULL, NULL);
	if (s < 0)
		return;
	for (int i = 0; i < GIVES; i++)
		if (G_[i].s < 0) {
			if (!quick(s))
				break;
			memset(&G_[i], 0, sizeof(G_[i]));
			G_[i].s = s;
			G_[i].ms = hw_ms();
			return;
		}
	close(s);				// (it asks again)
}

static void give(give_t *g, bool reads)
{
	if (g->nq < sizeof(g->q)) {
		if (!reads)
			return;
		const int n = (int)recv(g->s, g->q + g->nq, sizeof(g->q) - g->nq, 0);
		if (n <= 0) {
			if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
				let_go(g);
			return;
		}
		g->nq = (uint8_t)(g->nq + n);
		g->ms = hw_ms();
		if (g->nq < sizeof(g->q))
			return;
		uint64_t id = 0;
		for (int i = 0; i < 8; i++)
			id |= (uint64_t)g->q[5 + i] << 8 * i;
		char p[200];
		if (memcmp(g->q, "TCh1\5", 5)) {
			let_go(g);
			return;
		}
		g->f = chat_photo_path(id, p, sizeof(p)) ? fopen(p, "rb") : NULL;
		long k = g->f && fseek(g->f, 0, SEEK_END) == 0 ? ftell(g->f) : 0;
		if (k < 0 || !g->f || fseek(g->f, 0, SEEK_SET) != 0)
			k = 0;
		g->left = (uint32_t)k;
		for (int i = 0; i < 4; i++)
			g->b[i] = (uint8_t)(g->left >> 8 * i);
		g->n = 4;
		g->at = 0;
	}
	while (g->at < g->n || g->left) {
		if (g->at == g->n) {
			const size_t want = g->left < sizeof(g->b) ? g->left : sizeof(g->b);
			if (fread(g->b, 1, want, g->f) != want)
				break;
			g->n = (uint16_t)want;
			g->at = 0;
			g->left -= (uint32_t)want;
		}
		const int n = (int)send(g->s, g->b + g->at, (size_t)(g->n - g->at), 0);
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOMEM))
			return;			// it has enough for now
		if (n <= 0)
			break;
		g->at = (uint16_t)(g->at + n);
		g->ms = used = hw_ms();
	}
	let_go(g);
}

// ---- The one that is fetched, from one after another of those who may have it ------------------------------------------------
static void fetch_call(void)
{
	const struct sockaddr_in a = place(F.a.ip[F.k], PORT);
	F.called = true;
	F.have = 0;
	F.ms = hw_ms();
	F.s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (F.s < 0 || !quick(F.s) || (connect(F.s, (const struct sockaddr *)&a, sizeof(a)) != 0 && errno != EINPROGRESS))
		fetched(false);
}

static void fetch(bool reads, bool writes)
{
	if (!F.have && writes) {		// it is through: asked
		int e = 0;
		socklen_t k = sizeof(e);
		uint8_t q[13] = "TCh1\5";
		for (int i = 0; i < 8; i++)
			q[5 + i] = (uint8_t)(F.a.id >> 8 * i);
		if (getsockopt(F.s, SOL_SOCKET, SO_ERROR, &e, &k) != 0 || e || send(F.s, q, sizeof(q), 0) != (int)sizeof(q)) {
			fetched(false);
			return;
		}
		F.have = 1;			// (from here on: how many bytes have come, and one)
		F.ms = hw_ms();
	}
	while (F.have && reads) {
		const uint32_t got = F.have - 1;
		uint8_t *to = got < 4 ? F.len + got : F.b + got - 4;
		const uint32_t want = got < 4 ? 4 - got : F.a.bytes + 4 - got;
		const int n = (int)recv(F.s, to, want > 4096 ? 4096 : want, 0);
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		if (n <= 0) {
			fetched(false);
			return;
		}
		F.have += (uint32_t)n;
		F.ms = used = hw_ms();
		if (F.have - 1 == 4 && ((uint32_t)F.len[0] | (uint32_t)F.len[1] << 8 | (uint32_t)F.len[2] << 16 | (uint32_t)F.len[3] << 24) != F.a.bytes) {
			fetched(false);		// it hasn't got it (yet)
			return;
		}
		if (F.have - 1 == F.a.bytes + 4) {
			fetched(true);
			return;
		}
	}
}

static void fetch_next(void)
{
	static uint32_t looked;
	if (F.on || hw_ms() - looked < 300u)
		return;
	looked = hw_ms();
	if (!chat_ask(&F.a) || F.a.bytes > CHAT_PHOTO)
		return;
#ifdef ESP_PLATFORM
	F.b = heap_caps_malloc(F.a.bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
	F.b = malloc(F.a.bytes);
#endif
	F.on = true;
	F.called = false;
	F.k = 0;
	if (!F.b) {				// (no memory for it just now)
		F.k = F.a.n;
		fetched(false);
	}
}

void chatnet_step(uint32_t most)
{
	const bool now = is_up && is_up() && all_open();
	if (!now)
		all_shut();
	chat_net(now);
	uint32_t wait = chat_step();		// (what has changed here is written down without a network too)
	if (!now) {
		hw_delay_ms(most < 250 ? most : 250);
		return;
	}
	fetch_next();
	if (F.on && !F.called)
		fetch_call();
	fd_set r, w;
	FD_ZERO(&r);
	FD_ZERO(&w);
	FD_SET(udp, &r);
	FD_SET(tcp, &r);
	int top = udp > tcp ? udp : tcp;
	for (int i = 0; i < GIVES; i++) {
		if (G_[i].s < 0)
			continue;
		FD_SET(G_[i].s, G_[i].nq < sizeof(G_[i].q) ? &r : &w);
		top = G_[i].s > top ? G_[i].s : top;
	}
	if (F.on && F.s >= 0) {
		FD_SET(F.s, F.have ? &r : &w);
		top = F.s > top ? F.s : top;
	}
	if (wait > most)
		wait = most;
	struct timeval tv = { .tv_sec = wait / 1000, .tv_usec = (wait % 1000) * 1000 };
	const int k = select(top + 1, &r, &w, NULL, &tv);
	const uint32_t t = hw_ms();
	if (k > 0) {
		static uint8_t d[CHAT_PACKET + 1];
		for (int i = 0; i < 16 && FD_ISSET(udp, &r); i++) {
			struct sockaddr_in a = { 0 };
			socklen_t n = sizeof(a);
			const int got = (int)recvfrom(udp, d, sizeof(d), 0, (struct sockaddr *)&a, &n);
			if (got <= 0)
				break;
			chat_heard(d, (size_t)got, a.sin_addr.s_addr, ntohs(a.sin_port));
		}
		if (FD_ISSET(tcp, &r))
			give_new();
	}
	for (int i = 0; i < GIVES; i++) {
		give_t *g = &G_[i];
		if (g->s >= 0 && k > 0 && (FD_ISSET(g->s, &r) || FD_ISSET(g->s, &w)))
			give(g, FD_ISSET(g->s, &r));
		if (g->s >= 0 && t - g->ms > SLOW_MS && (int32_t)(t - g->ms) > 0)
			let_go(g);
	}
	if (F.on && F.s >= 0) {
		if (k > 0 && (FD_ISSET(F.s, &r) || FD_ISSET(F.s, &w)))
			fetch(FD_ISSET(F.s, &r), FD_ISSET(F.s, &w));
		else if (t - F.ms > (F.have ? SLOW_MS : CALL_MS))
			fetched(false);
	}
}

bool chatnet_busy(void) { return F.on || (used && hw_ms() - used < 5000u); }

#ifdef ESP_PLATFORM
static void chat_task(void *arg)
{
	(void)arg;
	for (;;)
		chatnet_step(500);
}
#endif

void chatnet_start(const chat_cfg_t *c, bool (*up)(void))
{
	chat_cfg_t mine = *c;
	mine.send = send_to;
	is_up = up;
	for (int i = 0; i < GIVES; i++)
		G_[i].s = -1;
	chat_start(&mine);
#ifdef ESP_PLATFORM
#if KD_TDP4	// its program runs out of the PSRAM, so a task whose stack is there may write to the flash. On the other boards it can't
	if (xTaskCreatePinnedToCoreWithCaps(chat_task, "chat", 8192, NULL, 3, NULL, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
#else
	if (xTaskCreatePinnedToCore(chat_task, "chat", 8192, NULL, 3, NULL, 0) != pdPASS)
#endif
		is_up = NULL;
#endif
}
