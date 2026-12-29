// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The few things of an operating system that NimBLE asks for, on a computer (port.c)
#pragma once
#include <pthread.h>
#include <semaphore.h>
#include <stdbool.h>
#include <stdint.h>

#define BLE_NPL_OS_ALIGNMENT 4
#define BLE_NPL_TIME_FOREVER UINT32_MAX
#define BLE_NPL_MUTEX_LOCKED_BY_CUR_TASK 1
typedef uint32_t ble_npl_time_t;	// milliseconds
typedef int32_t ble_npl_stime_t;

struct ble_npl_event {
	ble_npl_event_fn *fn;
	void *arg;
	bool queued;
	struct ble_npl_event *next;
};
struct ble_npl_eventq {
	struct ble_npl_event *first, *last;
};
struct ble_npl_mutex {
	pthread_mutex_t m;
	pthread_t by;
	int depth;
};
struct ble_npl_sem {
	sem_t s;
};
struct ble_npl_callout {
	struct ble_npl_event ev;
	struct ble_npl_eventq *q;
	ble_npl_time_t at;
	bool active, listed;
	struct ble_npl_callout *next;
};
int ble_npl_mutex_locked_by_cur_task(struct ble_npl_mutex *m);

typedef int32_t ble_npl_atomic_t;
typedef int32_t ble_npl_atomic_val_t;
static inline int32_t ble_npl_atomic_get(const ble_npl_atomic_t *p) { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }
static inline int32_t ble_npl_atomic_set(ble_npl_atomic_t *p, int32_t v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
static inline int32_t ble_npl_atomic_add(ble_npl_atomic_t *p, int32_t v) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
static inline int32_t ble_npl_atomic_sub(ble_npl_atomic_t *p, int32_t v) { return __atomic_fetch_sub(p, v, __ATOMIC_SEQ_CST); }
static inline int32_t ble_npl_atomic_or(ble_npl_atomic_t *p, int32_t v) { return __atomic_fetch_or(p, v, __ATOMIC_SEQ_CST); }
static inline int32_t ble_npl_atomic_and(ble_npl_atomic_t *p, int32_t v) { return __atomic_fetch_and(p, v, __ATOMIC_SEQ_CST); }
