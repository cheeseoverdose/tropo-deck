// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// ESP-IDF's NimBLE on a computer, for host/test_ble.py: what it has under it on the radio, stood in for. A chip that speaks HCI at a
// TCP port (in place of the ESP32-S3's own), the events, locks and timers that it asks an operating system for, NVS as files
// ($NVS_FILES), and the few calls of FreeRTOS that main/cable_ble.c makes. With $CRASHED set it starts as after a crash.
#include <arpa/inet.h>
#include <assert.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "nimble/nimble_npl.h"
#include "nimble/nimble_port.h"
#include "nimble/transport.h"
#include "nimble/hci_common.h"
#include "host/ble_hs.h"
#include "esp_nimble_mem.h"
#include "esp_system.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"
#include "nvs.h"

int hci_port;		// where the chip is
static int fd = -1;
static struct ble_npl_eventq q;

int ble_log_most(void) { return getenv("BLE_LOG") ? 4 : 2; }
void ble_hs_init(void);
void os_mempool_module_init(void);
void os_msys_init(void);

// ---- The chip: packets with their kind in front (H4) ----------------------------------------------------------------------------
static bool get(uint8_t *p, size_t n)
{
	while (n) {
		ssize_t k = read(fd, p, n);
		if (k <= 0)
			return false;
		p += k;
		n -= (size_t)k;
	}
	return true;
}

static void put(const uint8_t *p, size_t n)
{
	if (ble_log_most() > 2) {
		fprintf(stderr, "to the chip %zu:", n);
		for (size_t i = 0; i < n && i < 24; i++)
			fprintf(stderr, " %02x", p[i]);
		fprintf(stderr, "\n");
	}
	while (n) {
		ssize_t k = write(fd, p, n);
		if (k <= 0)
			return;
		p += k;
		n -= (size_t)k;
	}
}

static void *hears(void *arg)
{
	static uint8_t b[2048];
	uint8_t kind, h[4];
	(void)arg;
	while (get(&kind, 1)) {
		if (kind == 4) {	// an event
			if (!get(h, 2) || !get(b, h[1]))
				break;
			assert(h[1] + 2u <= MYNEWT_VAL(BLE_TRANSPORT_EVT_SIZE) || h[0] != BLE_HCI_EVCODE_LE_META);
			if (h[1] + 2u > MYNEWT_VAL(BLE_TRANSPORT_EVT_SIZE))
				continue;
			uint8_t *ev;
			while (!(ev = ble_transport_alloc_evt(0)))
				usleep(1000);
			memcpy(ev, h, 2);
			memcpy(ev + 2, b, h[1]);
			ble_transport_to_hs_evt(ev);
		} else if (kind == 2) {	// data
			if (!get(h, 4))
				break;
			const size_t n = h[2] | h[3] << 8;
			if (n > sizeof(b) || !get(b, n))
				break;
			struct os_mbuf *m;
			while (!(m = ble_transport_alloc_acl_from_ll()))
				usleep(1000);
			assert(os_mbuf_append(m, h, 4) == 0 && os_mbuf_append(m, b, (uint16_t)n) == 0);
			ble_transport_to_hs_acl(m);
		} else {
			break;
		}
	}
	fprintf(stderr, "the chip went\n");
	exit(3);
}

int ble_transport_to_ll_cmd_impl(void *buf)
{
	uint8_t *c = buf, b[260];
	c[0] = 1;		// (the ESP32-S3's version leaves a byte in front for it)
	const size_t n = 4u + c[3];
	memcpy(b, c, n);
	ble_transport_free(buf);
	put(b, n);
	return 0;
}

int ble_transport_to_ll_acl_impl(struct os_mbuf *m)
{
	uint8_t b[2048];
	const uint16_t n = OS_MBUF_PKTLEN(m);
	b[0] = 2;
	os_mbuf_copydata(m, 0, n, b + 1);
	os_mbuf_free_chain(m);
	put(b, n + 1u);
	return 0;
}
void ble_transport_ll_init(void) {}
void ble_transport_ll_deinit(void) {}
void ble_svc_sps_reset(void) {}

esp_err_t nimble_port_init(void)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)hci_port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (connect(fd, (struct sockaddr *)&a, sizeof(a))) {
		perror("the chip");
		return ESP_FAIL;
	}
	os_mempool_module_init();
	if (ble_buf_alloc())
		return ESP_ERR_NO_MEM;
	ble_transport_init();
	ble_npl_eventq_init(&q);
	os_msys_init();
	ble_hs_init();
	pthread_t t;
	return pthread_create(&t, NULL, hears, NULL) ? ESP_FAIL : ESP_OK;
}
struct ble_npl_eventq *nimble_port_get_dflt_eventq(void) { return &q; }
void nimble_port_run(void)
{
	for (;;)
		ble_npl_event_run(ble_npl_eventq_get(&q, BLE_NPL_TIME_FOREVER));
}

// ---- Events, locks, timers: one lock for all of their lists ----------------------------------------------------------------------------
static pthread_mutex_t all = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static struct ble_npl_callout *callouts;

ble_npl_time_t ble_npl_time_get(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (ble_npl_time_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}

static void until(uint32_t ms)		// (all held) something changed, or so long has gone by
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	t.tv_sec += ms / 1000u;
	t.tv_nsec += (long)(ms % 1000u) * 1000000L;
	if (t.tv_nsec >= 1000000000L) {
		t.tv_sec++;
		t.tv_nsec -= 1000000000L;
	}
	pthread_cond_timedwait(&changed, &all, &t);
}

static void push(struct ble_npl_eventq *e, struct ble_npl_event *ev)	// (all held)
{
	if (ev->queued)
		return;
	ev->queued = true;
	ev->next = NULL;
	if (e->last)
		e->last->next = ev;
	else
		e->first = ev;
	e->last = ev;
	pthread_cond_broadcast(&changed);
}

static void *timers(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&all);
	for (;;) {
		uint32_t wait = 1000;
		const ble_npl_time_t now = ble_npl_time_get();
		for (struct ble_npl_callout *c = callouts; c; c = c->next) {
			if (!c->active)
				continue;
			const int32_t left = (int32_t)(c->at - now);
			if (left <= 0) {
				c->active = false;
				push(c->q, &c->ev);
			} else if ((uint32_t)left < wait) {
				wait = (uint32_t)left;
			}
		}
		until(wait);
	}
	return NULL;
}

static void begin(void)
{
	pthread_condattr_t a;
	pthread_t t;
	pthread_condattr_init(&a);
	pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
	pthread_cond_init(&changed, &a);
	pthread_create(&t, NULL, timers, NULL);
	pthread_detach(t);
}

void ble_npl_eventq_init(struct ble_npl_eventq *e)
{
	pthread_once(&once, begin);
	memset(e, 0, sizeof(*e));
}
void ble_npl_eventq_deinit(struct ble_npl_eventq *e) { (void)e; }
bool ble_npl_eventq_is_empty(struct ble_npl_eventq *e) { return e->first == NULL; }
void ble_npl_eventq_put(struct ble_npl_eventq *e, struct ble_npl_event *ev)
{
	pthread_mutex_lock(&all);
	push(e, ev);
	pthread_mutex_unlock(&all);
}
void ble_npl_eventq_remove(struct ble_npl_eventq *e, struct ble_npl_event *ev)
{
	pthread_mutex_lock(&all);
	struct ble_npl_event *was = NULL;
	for (struct ble_npl_event *i = e->first; i; was = i, i = i->next) {
		if (i != ev)
			continue;
		if (was)
			was->next = i->next;
		else
			e->first = i->next;
		if (e->last == i)
			e->last = was;
		break;
	}
	ev->queued = false;
	pthread_mutex_unlock(&all);
}
struct ble_npl_event *ble_npl_eventq_get(struct ble_npl_eventq *e, ble_npl_time_t wait)
{
	const ble_npl_time_t from = ble_npl_time_get();
	pthread_mutex_lock(&all);
	while (!e->first && (wait == BLE_NPL_TIME_FOREVER || ble_npl_time_get() - from < wait))
		until(wait == BLE_NPL_TIME_FOREVER ? 1000 : wait - (ble_npl_time_get() - from) + 1);
	struct ble_npl_event *ev = e->first;
	if (ev) {
		e->first = ev->next;
		if (!e->first)
			e->last = NULL;
		ev->queued = false;
	}
	pthread_mutex_unlock(&all);
	return ev;
}
void ble_npl_event_init(struct ble_npl_event *ev, ble_npl_event_fn *fn, void *arg) { *ev = (struct ble_npl_event){ .fn = fn, .arg = arg }; }
void ble_npl_event_deinit(struct ble_npl_event *ev) { (void)ev; }
bool ble_npl_event_is_queued(struct ble_npl_event *ev) { return ev->queued; }
void *ble_npl_event_get_arg(struct ble_npl_event *ev) { return ev->arg; }
void ble_npl_event_set_arg(struct ble_npl_event *ev, void *arg) { ev->arg = arg; }
void ble_npl_event_run(struct ble_npl_event *ev) { ev->fn(ev); }

bool ble_npl_os_started(void) { return true; }
void *ble_npl_get_current_task_id(void) { return (void *)pthread_self(); }

ble_npl_error_t ble_npl_mutex_init(struct ble_npl_mutex *m)
{
	pthread_mutexattr_t a;
	memset(m, 0, sizeof(*m));
	pthread_mutexattr_init(&a);
	pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
	return pthread_mutex_init(&m->m, &a) ? BLE_NPL_ERROR : BLE_NPL_OK;
}
ble_npl_error_t ble_npl_mutex_deinit(struct ble_npl_mutex *m) { return pthread_mutex_destroy(&m->m) ? BLE_NPL_ERROR : BLE_NPL_OK; }
ble_npl_error_t ble_npl_mutex_pend(struct ble_npl_mutex *m, ble_npl_time_t wait)
{
	assert(wait == BLE_NPL_TIME_FOREVER);
	pthread_mutex_lock(&m->m);
	m->by = pthread_self();
	m->depth++;
	return BLE_NPL_OK;
}
ble_npl_error_t ble_npl_mutex_release(struct ble_npl_mutex *m)
{
	m->depth--;
	pthread_mutex_unlock(&m->m);
	return BLE_NPL_OK;
}
int ble_npl_mutex_locked_by_cur_task(struct ble_npl_mutex *m) { return m->depth > 0 && pthread_equal(m->by, pthread_self()); }

ble_npl_error_t ble_npl_sem_init(struct ble_npl_sem *s, uint16_t n) { return sem_init(&s->s, 0, n) ? BLE_NPL_ERROR : BLE_NPL_OK; }
ble_npl_error_t ble_npl_sem_deinit(struct ble_npl_sem *s) { return sem_destroy(&s->s) ? BLE_NPL_ERROR : BLE_NPL_OK; }
ble_npl_error_t ble_npl_sem_pend(struct ble_npl_sem *s, ble_npl_time_t wait)
{
	const ble_npl_time_t from = ble_npl_time_get();
	while (sem_trywait(&s->s)) {
		if (wait != BLE_NPL_TIME_FOREVER && ble_npl_time_get() - from >= wait)
			return BLE_NPL_TIMEOUT;
		usleep(200);
	}
	return BLE_NPL_OK;
}
ble_npl_error_t ble_npl_sem_release(struct ble_npl_sem *s) { return sem_post(&s->s) ? BLE_NPL_ERROR : BLE_NPL_OK; }
uint16_t ble_npl_sem_get_count(struct ble_npl_sem *s)
{
	int n = 0;
	sem_getvalue(&s->s, &n);
	return (uint16_t)n;
}

int ble_npl_callout_init(struct ble_npl_callout *c, struct ble_npl_eventq *e, ble_npl_event_fn *fn, void *arg)
{
	pthread_once(&once, begin);
	pthread_mutex_lock(&all);
	bool listed = false;		// (one that is set up again)
	for (struct ble_npl_callout *i = callouts; i; i = i->next)
		listed |= i == c;
	c->ev = (struct ble_npl_event){ .fn = fn, .arg = arg };
	c->q = e;
	c->active = false;
	if (!listed) {
		c->next = callouts;
		callouts = c;
	}
	pthread_mutex_unlock(&all);
	return 0;
}
void ble_npl_callout_deinit(struct ble_npl_callout *c) { ble_npl_callout_stop(c); }
ble_npl_error_t ble_npl_callout_reset(struct ble_npl_callout *c, ble_npl_time_t ticks)
{
	pthread_mutex_lock(&all);
	c->at = ble_npl_time_get() + ticks;
	c->active = true;
	pthread_cond_broadcast(&changed);
	pthread_mutex_unlock(&all);
	return BLE_NPL_OK;
}
void ble_npl_callout_stop(struct ble_npl_callout *c)
{
	pthread_mutex_lock(&all);
	c->active = false;
	pthread_mutex_unlock(&all);
	if (c->q && c->ev.queued)
		ble_npl_eventq_remove(c->q, &c->ev);
}
bool ble_npl_callout_is_active(struct ble_npl_callout *c) { return c->active; }
ble_npl_time_t ble_npl_callout_get_ticks(struct ble_npl_callout *c) { return c->at; }
ble_npl_time_t ble_npl_callout_remaining_ticks(struct ble_npl_callout *c, ble_npl_time_t now)
{
	const int32_t left = (int32_t)(c->at - now);
	return left > 0 ? (ble_npl_time_t)left : 0;
}
void ble_npl_callout_set_arg(struct ble_npl_callout *c, void *arg) { c->ev.arg = arg; }

ble_npl_error_t ble_npl_time_ms_to_ticks(uint32_t ms, ble_npl_time_t *t) { *t = ms; return BLE_NPL_OK; }
ble_npl_error_t ble_npl_time_ticks_to_ms(ble_npl_time_t t, uint32_t *ms) { *ms = t; return BLE_NPL_OK; }
ble_npl_time_t ble_npl_time_ms_to_ticks32(uint32_t ms) { return ms; }
uint32_t ble_npl_time_ticks_to_ms32(ble_npl_time_t t) { return t; }
void ble_npl_time_delay(ble_npl_time_t t) { usleep(t * 1000u); }

static struct ble_npl_mutex critical = { .m = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP };
uint32_t ble_npl_hw_enter_critical(void) { ble_npl_mutex_pend(&critical, BLE_NPL_TIME_FOREVER); return 0; }
void ble_npl_hw_exit_critical(uint32_t c) { (void)c; ble_npl_mutex_release(&critical); }
bool ble_npl_hw_is_in_critical(void) { return critical.depth > 0; }

// ---- NVS: a file for each thing kept -------------------------------------------------------------------------------------------
static const char *file(const char *k)
{
	static __thread char b[300];		// (the stack's own threads and rtc() below write at once)
	const char *d = getenv("NVS_FILES");
	snprintf(b, sizeof(b), "%s/%s", d ? d : "/tmp", k);
	return b;
}
esp_err_t nvs_open(const char *ns, nvs_open_mode_t m, nvs_handle_t *h) { (void)ns; (void)m; *h = 1; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_erase_all(nvs_handle_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_erase_key(nvs_handle_t h, const char *k) { (void)h; return unlink(file(k)) ? ESP_ERR_NVS_NOT_FOUND : ESP_OK; }
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t n)
{
	(void)h;
	char part[330], all[300];		// (whole or not at all, as it is on the chip: the power may go in the middle)
	snprintf(all, sizeof(all), "%s", file(k));
	snprintf(part, sizeof(part), "%s.%lx", all, (unsigned long)pthread_self());
	FILE *f = fopen(part, "wb");
	if (!f)
		return ESP_FAIL;
	const bool ok = fwrite(v, 1, n, f) == n;
	return fclose(f) == 0 && ok && rename(part, all) == 0 ? ESP_OK : ESP_FAIL;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *v, size_t *n)
{
	(void)h;
	FILE *f = fopen(file(k), "rb");
	if (!f)
		return ESP_ERR_NVS_NOT_FOUND;
	fseek(f, 0, SEEK_END);
	const size_t len = (size_t)ftell(f);
	rewind(f);
	esp_err_t e = ESP_OK;
	if (v && *n < len)
		e = ESP_ERR_NVS_INVALID_LENGTH;
	else if (v && fread(v, 1, len, f) != len)
		e = ESP_FAIL;
	*n = len;
	fclose(f);
	return e;
}

// ---- The memory that outlives a crash: in a file too, a few milliseconds after each change ----------------------------------------------
extern char __start_rtc_noinit[], __stop_rtc_noinit[];
#define RTC_LEN ((size_t)(__stop_rtc_noinit - __start_rtc_noinit))
static char was[64];
static void *rtc(void *arg)
{
	(void)arg;
	for (;;) {
		usleep(5000);
		if (memcmp(was, __start_rtc_noinit, RTC_LEN)) {
			memcpy(was, __start_rtc_noinit, RTC_LEN);
			nvs_set_blob(1, "rtc", was, RTC_LEN);
		}
	}
	return NULL;
}
esp_reset_reason_t esp_reset_reason(void)
{
	static pthread_t t;
	size_t n = RTC_LEN;
	if (!t) {
		(void)nvs_get_blob(1, "rtc", __start_rtc_noinit, &n);
		assert(RTC_LEN <= sizeof(was));
		memcpy(was, __start_rtc_noinit, RTC_LEN);
		pthread_create(&t, NULL, rtc, NULL);
		pthread_detach(t);
	}
	return getenv("CRASHED") ? ESP_RST_PANIC : ESP_RST_POWERON;
}

// ---- FreeRTOS's -----------------------------------------------------------------------------------------------------------------
typedef struct {
	TaskFunction_t f;
	void *arg;
} go_t;
static void *task(void *p)
{
	const go_t g = *(go_t *)p;
	free(p);
	g.f(g.arg);
	return NULL;
}
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t f, const char *name, uint32_t stack, void *arg, UBaseType_t prio, TaskHandle_t *h, BaseType_t core)
{
	(void)name, (void)stack, (void)prio, (void)h, (void)core;
	go_t *g = malloc(sizeof(*g));
	pthread_t t;
	*g = (go_t){ f, arg };
	pthread_create(&t, NULL, task, g);
	pthread_detach(t);
	return pdPASS;
}
void vTaskDelay(TickType_t t) { usleep(t * 1000u); }
void nimble_port_freertos_init(TaskFunction_t f) { xTaskCreatePinnedToCore(f, "nimble", 0, NULL, 0, NULL, 0); }
void nimble_port_freertos_deinit(void) {}

struct sbuf {
	pthread_mutex_t m;
	size_t max, n;
	uint8_t b[];
};
StreamBufferHandle_t xStreamBufferCreate(size_t n, size_t trigger)
{
	(void)trigger;
	StreamBufferHandle_t s = calloc(1, sizeof(*s) + n);
	s->max = n;
	pthread_mutex_init(&s->m, NULL);
	return s;
}
size_t xStreamBufferSend(StreamBufferHandle_t s, const void *p, size_t n, TickType_t t)
{
	(void)t;
	pthread_mutex_lock(&s->m);
	if (n > s->max - s->n)
		n = s->max - s->n;
	memcpy(s->b + s->n, p, n);
	s->n += n;
	pthread_mutex_unlock(&s->m);
	return n;
}
size_t xStreamBufferReceive(StreamBufferHandle_t s, void *p, size_t n, TickType_t t)
{
	const ble_npl_time_t from = ble_npl_time_get();
	while (!s->n && ble_npl_time_get() - from < t)
		usleep(200);
	pthread_mutex_lock(&s->m);
	if (n > s->n)
		n = s->n;
	memcpy(p, s->b, n);
	memmove(s->b, s->b + n, s->n - n);
	s->n -= n;
	pthread_mutex_unlock(&s->m);
	return n;
}
size_t xStreamBufferSpacesAvailable(StreamBufferHandle_t s) { return s->max - s->n; }
