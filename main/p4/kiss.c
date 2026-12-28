// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "kiss.h"
#include "../hw.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
static SemaphoreHandle_t mx;
#define LOCK() (void)xSemaphoreTake(mx, portMAX_DELAY)
#define UNLOCK() (void)xSemaphoreGive(mx)
static void nap(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
#define SO_GO_ON 0			// (there are no signals here)
#else
#include <pthread.h>
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
#define LOCK() (void)pthread_mutex_lock(&mx)
#define UNLOCK() (void)pthread_mutex_unlock(&mx)
static void nap(uint32_t ms) { usleep(ms * 1000u); }
#define SO_GO_ON MSG_NOSIGNAL
#endif

enum { FEND = 0xC0, FESC = 0xDB, TFEND = 0xDC, TFESC = 0xDD };
#define RING		8192u		// what has been heard and hasn't gone to them: some twenty of the longest

uint16_t kiss_port = KISS_PORT;
static _Atomic bool want, runs, up;
static _Atomic int apps;
static bool (*give)(const uint8_t *f, int n);
static EXT_BSS uint8_t ring[RING];	// frames, each behind its length: under the lock
static uint32_t in, out;
typedef struct {
	int s;
	int have;
	bool open, esc, over;		// a frame has begun; the next byte stands for another; it is longer than one can be
	uint8_t b[1 + KISS_FRAME];
} app_t;
static EXT_BSS app_t a[KISS_APPS];

static void put(uint8_t c) { ring[in++ % RING] = c; }
static uint8_t get(void) { return ring[out++ % RING]; }
void kiss_heard(const uint8_t *f, int n)
{
	if (!apps || n < 1 || n > KISS_FRAME)
		return;
	LOCK();
	if (RING - (in - out) >= (uint32_t)n + 2u) {	// (else they are behind by all of that already)
		put((uint8_t)n);
		put((uint8_t)(n >> 8));
		for (int i = 0; i < n; i++)
			put(f[i]);
	}
	UNLOCK();
}

static void leave(app_t *p)
{
	close(p->s);
	p->s = -1;
	apps--;
}
static bool near(const struct sockaddr_in *w)	// it is on a network of somebody's own, or this very device: nobody else has any business here
{
	const uint32_t i = ntohl(w->sin_addr.s_addr);
	return i >> 24 == 10 || i >> 20 == 0xAC1 || i >> 16 == 0xC0A8 || i >> 16 == 0xA9FE || i >> 24 == 127;
}
static int listens(void)
{
	const struct sockaddr_in at = { .sin_family = AF_INET, .sin_port = htons(kiss_port), .sin_addr.s_addr = htonl(INADDR_ANY) };
	const int one = 1, s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s < 0)
		return -1;
	(void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (bind(s, (const struct sockaddr *)&at, sizeof(at)) || listen(s, 2) || fcntl(s, F_SETFL, O_NONBLOCK) < 0) {
		close(s);
		return -1;
	}
	return s;
}
static void comes(int l)
{
	struct sockaddr_in who;
	socklen_t n = sizeof(who);
	const int s = accept(l, (struct sockaddr *)&who, &n);
	const int one = 1, idle = 30, every = 10, times = 3, room = 16384;
	app_t *p = NULL;
	if (s < 0)
		return;
	for (int i = 0; i < KISS_APPS && !p; i++)
		p = a[i].s < 0 ? &a[i] : NULL;
	if (!p || !near(&who) || fcntl(s, F_SETFL, O_NONBLOCK) < 0) {
		close(s);
		return;
	}
	(void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	(void)setsockopt(s, SOL_SOCKET, SO_SNDBUF, &room, sizeof(room));	// (one that reads nothing is to be found out some day)
	// a phone that walked away doesn't say so: it is asked, or packet would stay on for it for ever
	(void)setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
	(void)setsockopt(s, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
	(void)setsockopt(s, IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof(every));
	(void)setsockopt(s, IPPROTO_TCP, TCP_KEEPCNT, &times, sizeof(times));
	memset(p, 0, sizeof(*p));
	p->s = s;
	apps++;
}
static void byte(app_t *p, uint8_t c)
{
	if (c == FEND) {			// the end of one, and the beginning of the next. (Command 0 is a frame; the rest is for a modem that has knobs)
		if (p->open && !p->over && p->have > KISS_LEAST && !(p->b[0] & 0x0F) && give)
			(void)give(p->b + 1, p->have - 1);
		p->open = true;
		p->have = 0;
		p->esc = p->over = false;
		return;
	}
	if (!p->open)
		return;
	if (p->esc) {
		c = c == TFEND ? FEND : c == TFESC ? FESC : c;
		p->esc = false;
	} else if (c == FESC) {
		p->esc = true;
		return;
	}
	if (p->have < (int)sizeof(p->b))
		p->b[p->have++] = c;
	else
		p->over = true;
}
static void hears(app_t *p)
{
	uint8_t b[512];
	const int n = (int)recv(p->s, b, sizeof(b), 0);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
		leave(p);
		return;
	}
	for (int i = 0; i < n; i++)
		byte(p, b[i]);
}
static void tell(void)				// what has been heard goes to all of them
{
	static EXT_BSS uint8_t f[KISS_FRAME], k[2 * KISS_FRAME + 3];
	for (;;) {
		LOCK();
		int n = 0;
		if (in != out) {
			n = get();
			n |= get() << 8;
		}
		for (int i = 0; i < n; i++)
			f[i] = get();
		UNLOCK();
		if (!n)
			return;
		int m = 0;
		k[m++] = FEND;
		k[m++] = 0;
		for (int i = 0; i < n; i++) {
			if (f[i] == FEND || f[i] == FESC)
				k[m++] = FESC;
			k[m++] = f[i] == FEND ? TFEND : f[i] == FESC ? TFESC : f[i];
		}
		k[m++] = FEND;
		for (int i = 0; i < KISS_APPS; i++)	// (one that doesn't read what it is sent goes)
			if (a[i].s >= 0 && send(a[i].s, k, (size_t)m, SO_GO_ON) != m)
				leave(&a[i]);
	}
}
static void run(void)
{
	int l = -1;
	for (int i = 0; i < KISS_APPS; i++)
		a[i].s = -1;
	apps = 0;
	while (want) {
		if (l < 0) {
			l = listens();
			if (l < 0) {
				nap(500);
				continue;
			}
			up = true;
		}
		fd_set r;
		int most = l;
		FD_ZERO(&r);
		FD_SET(l, &r);
		for (int i = 0; i < KISS_APPS; i++)
			if (a[i].s >= 0) {
				FD_SET(a[i].s, &r);
				most = a[i].s > most ? a[i].s : most;
			}
		struct timeval t = { .tv_usec = apps ? 50000 : 250000 };	// (what was heard waits so long)
		if (select(most + 1, &r, NULL, NULL, &t) < 0) {
			nap(100);
			FD_ZERO(&r);
		}
		for (int i = 0; i < KISS_APPS; i++)
			if (a[i].s >= 0 && FD_ISSET(a[i].s, &r))
				hears(&a[i]);
		if (FD_ISSET(l, &r))
			comes(l);
		tell();
	}
	for (int i = 0; i < KISS_APPS; i++)
		if (a[i].s >= 0)
			leave(&a[i]);
	if (l >= 0)
		close(l);
	LOCK();
	in = out = 0;
	UNLOCK();
	up = false;
	runs = false;
}
#ifdef ESP_PLATFORM
static void task(void *c)
{
	(void)c;
	run();
	vTaskDeleteWithCaps(NULL);
}
static bool begins(void)
{
	mx = mx ? mx : xSemaphoreCreateMutex();
	return mx && xTaskCreatePinnedToCoreWithCaps(task, "kiss", 6144, NULL, 3, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
}
#else
static void *task(void *c)
{
	(void)c;
	run();
	return NULL;
}
static bool begins(void)
{
	pthread_t t;
	return pthread_create(&t, NULL, task, NULL) == 0 && pthread_detach(t) == 0;
}
#endif

void kiss_want(bool on, bool (*o)(const uint8_t *f, int n))
{
	want = on;
	if (on && !runs) {
		give = o;
		runs = true;
		if (!begins())
			runs = false;
	}
}
bool kiss_up(void) { return up; }
int kiss_count(void) { return apps; }
