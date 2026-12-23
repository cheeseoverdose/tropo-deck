// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The Bluetooth stack's side of the Kestrel on the T-Deck and the T-Display P4 (kestrel.h): NimBLE as a central and
// observer. Everything here runs on NimBLE's host task: its events, the GATT procedures' callbacks, and a tick every
// 100 ms that compares what the user wants (kesc_wants) with what is connected, scans while something is to be found,
// and connects. The Kestrel DROP is connected while it is on; its measurement characteristics are read every 15 s.
// Nothing is ever written to it, and nothing is paired.
#include "kestrel.h"
#include "hw.h"
#if KD_TDP4
#include "p4/p4.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#endif
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "esp_log.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"

static const char *TAG = "kestrel";
#define NONE BLE_HS_CONN_HANDLE_NONE
#define TICK_MS 100u
#define KESTREL_EVERY_MS 15000u	// one reading this often, as Tropo Pi's bridge
#define HEARD_MS 3000u		// a device is about if heard this recently
#define SETUP_MS 20000u		// connecting and looking it over: given up after this

enum { P_IDLE, P_CONNECTING, P_MTU, P_DISC, P_RUN };

typedef struct {
	uint16_t conn;
	uint8_t phase;
	ble_addr_t addr;
	uint32_t next_try, heard, phase_ms;
	bool failed;
	uint16_t svc_start, svc_end;
	bool have_svc;
	uint16_t kh[KD_N];	// the Kestrel's value handles
	int kread;		// the field being read, -1 none
	uint32_t next_read;
	bl_kestrel_t kv;
	uint8_t said_state;
	char said[48];
} conn_t;

static conn_t C;
static uint8_t own_type;
static bool synced, connecting;
static struct ble_npl_callout tick_co;
static kesc_wants_t want;
static bl_uuid_t u_kes_svc, u_kes[KD_N];

static uint32_t now(void) { return hw_ms(); }

// What the connection is doing, told the core only when it changes
static void say(uint8_t state, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(uint8_t state, const char *fmt, ...)
{
	char t[48];
	va_list a;
	va_start(a, fmt);
	vsnprintf(t, sizeof(t), fmt, a);
	va_end(a);
	if (C.said_state == state && strcmp(C.said, t) == 0)
		return;
	C.said_state = state;
	snprintf(C.said, sizeof(C.said), "%s", t);
	kesc_state(state, t);
}

static void to_bl(const ble_uuid_any_t *u, bl_uuid_t *out)
{
	switch (u->u.type) {
	case BLE_UUID_TYPE_16:
		bl_uuid16(u->u16.value, out);
		break;
	case BLE_UUID_TYPE_32:
		bl_uuid16(0, out);
		for (int i = 0; i < 4; i++)
			out->b[12 + i] = (uint8_t)(u->u32.value >> (8 * i));
		break;
	default:
		memcpy(out->b, u->u128.value, 16);
		break;
	}
}

static void to_ble(const bl_uuid_t *b, ble_uuid128_t *u)
{
	u->u.type = BLE_UUID_TYPE_128;
	memcpy(u->value, b->b, 16);
}

static size_t flat(const struct os_mbuf *om, uint8_t *buf, size_t max)
{
	size_t n = OS_MBUF_PKTLEN(om);
	if (n > max)
		n = max;
	if (os_mbuf_copydata(om, 0, (int)n, buf) != 0)
		return 0;
	return n;
}

static void phase(uint8_t p)
{
	C.phase = p;
	C.phase_ms = now();
}

// Given up on this connection: say why, drop it, try again in a while
static void fail(const char *why)
{
	C.failed = true;
	say(KS_LOOKING, "%s", why);
	C.next_try = now() + 10000;
	if (C.conn != NONE)
		ble_gap_terminate(C.conn, BLE_ERR_REM_USER_CONN_TERM);
}

// ---- Reading it ---------------------------------------------------------------------------------------------------
static void kes_read_next(void);

static int kes_read_cb(uint16_t conn, const struct ble_gatt_error *e, struct ble_gatt_attr *attr, void *arg)
{
	(void)arg;
	if (C.conn != conn || C.kread < 0)
		return 0;
	if (e->status == 0 && attr) {
		uint8_t b[16];
		size_t n = flat(attr->om, b, sizeof(b));
		int32_t v;
		if (bl_kestrel_value(b, n, C.kread, &v)) {
			C.kv.have[C.kread] = true;
			C.kv.v[C.kread] = v;
		}
	} else if (e->status == BLE_HS_ENOTCONN) {
		C.kread = -1;
		return 0;
	}
	C.kread++;
	kes_read_next();
	return 0;
}

static void kes_read_next(void)
{
	while (C.kread < KD_N && !C.kh[C.kread])
		C.kread++;
	if (C.kread >= KD_N) {
		C.kread = -1;
		C.next_read = now() + KESTREL_EVERY_MS;
		if (C.kv.have[KD_TEMP] || C.kv.have[KD_PRESS]) {
			kesc_reading(&C.kv);
			say(KS_READY, "Reading it every 15 s");
		} else {
			say(KS_READY, "Connected: no reading yet");
		}
		return;
	}
	if (ble_gattc_read(C.conn, C.kh[C.kread], kes_read_cb, NULL) != 0) {
		C.kread++;	// that one later
		kes_read_next();
	}
}

static int kes_chr_cb(uint16_t conn, const struct ble_gatt_error *e, const struct ble_gatt_chr *ch, void *arg)
{
	(void)arg;
	if (C.conn != conn)
		return 0;
	if (e->status == 0) {
		bl_uuid_t u;
		to_bl(&ch->uuid, &u);
		for (int f = 0; f < KD_N; f++)
			if (bl_uuid_eq(&u, &u_kes[f]))
				C.kh[f] = ch->val_handle;
		return 0;
	}
	if (e->status == BLE_HS_EDONE) {
		phase(P_RUN);
		C.kread = -1;
		C.next_read = now();
		say(KS_READY, "Connected");
		return 0;
	}
	fail("Couldn't look it over");
	return 0;
}

static int kes_svc_cb(uint16_t conn, const struct ble_gatt_error *e, const struct ble_gatt_svc *s, void *arg)
{
	if (C.conn != conn)
		return 0;
	if (e->status == 0) {
		C.svc_start = s->start_handle;
		C.svc_end = s->end_handle;
		C.have_svc = true;
		return 0;
	}
	if (e->status == BLE_HS_EDONE) {
		if (!C.have_svc) {
			fail("It has no weather service");
			return 0;
		}
		memset(C.kh, 0, sizeof(C.kh));
		if (ble_gattc_disc_all_chrs(conn, C.svc_start, C.svc_end, kes_chr_cb, arg) != 0)
			fail("Couldn't look it over");
		return 0;
	}
	fail("Couldn't look it over");
	return 0;
}

static void discover(void)
{
	static ble_uuid128_t u;
	phase(P_DISC);
	say(KS_SETUP, "Looking it over");
	C.have_svc = false;
	to_ble(&u_kes_svc, &u);
	if (ble_gattc_disc_svc_by_uuid(C.conn, &u.u, kes_svc_cb, NULL) != 0)
		fail("Couldn't look it over");
}

static int mtu_cb(uint16_t conn, const struct ble_gatt_error *e, uint16_t mtu, void *arg)
{
	(void)e;
	(void)mtu;
	(void)arg;
	if (C.conn == conn && C.phase == P_MTU)
		discover();
	return 0;
}

// ---- Events -------------------------------------------------------------------------------------------------------
static int conn_cb(struct ble_gap_event *ev, void *arg)
{
	switch (ev->type) {
	case BLE_GAP_EVENT_CONNECT:
		connecting = false;
		if (ev->connect.status != 0) {
			phase(P_IDLE);
			C.next_try = now() + 5000;
			say(KS_LOOKING, "Couldn't connect: trying again");
			return 0;
		}
		C.conn = ev->connect.conn_handle;
		C.failed = false;
		C.kread = -1;
		phase(P_MTU);
		say(KS_SETUP, "Connected");
		if (ble_gattc_exchange_mtu(C.conn, mtu_cb, arg) != 0)
			discover();
		return 0;
	case BLE_GAP_EVENT_DISCONNECT:
		if (C.conn != ev->disconnect.conn.conn_handle)
			return 0;
		C.conn = NONE;
		C.kread = -1;
		phase(P_IDLE);
		if (!want.dev.on || !want.dev.known) {
			C.said[0] = 0;	// let go of on purpose: the core's words stand
		} else if (!C.failed) {
			C.next_try = now() + 2000;
			say(KS_LOOKING, "Lost it: looking again");
		}
		return 0;
	default:
		return 0;
	}
}

static int scan_cb(struct ble_gap_event *ev, void *arg)
{
	(void)arg;
	if (ev->type != BLE_GAP_EVENT_DISC)
		return 0;
	const struct ble_gap_disc_desc *d = &ev->disc;
	bl_adv_t a;
	memset(&a, 0, sizeof(a));
	bl_adv_parse(d->data, d->length_data, &a);
	if (want.dev.known && memcmp(want.dev.addr, d->addr.val, 6) == 0)
		C.heard = now();
	kesc_heard(d->addr.val, d->addr.type, d->rssi, &a);
	return 0;
}

// ---- The tick -----------------------------------------------------------------------------------------------------
static void connect(void)
{
	if (ble_gap_disc_active())
		ble_gap_disc_cancel();
	memset(&C.addr, 0, sizeof(C.addr));
	C.addr.type = want.dev.addr_type;
	memcpy(C.addr.val, want.dev.addr, 6);
	int rc = ble_gap_connect(own_type, &C.addr, 10000, NULL, conn_cb, NULL);
	if (rc == 0) {
		connecting = true;
		C.failed = false;
		phase(P_CONNECTING);
		say(KS_CONNECTING, "Connecting");
	} else {
		C.next_try = now() + 5000;
		say(KS_LOOKING, "Couldn't connect (%d)", rc);
	}
}

static void step(void)
{
	kesc_wants(&want);
	uint32_t t = now();
	const kes_dev_t *d = &want.dev;
	bool scan = want.find;
	bool active = d->on && d->known;
	if (d->on && !d->known)
		scan = true;	// the first Kestrel heard is taken
	if (C.conn != NONE && (!active || memcmp(C.addr.val, d->addr, 6) != 0 || want.forget)) {
		ble_gap_terminate(C.conn, BLE_ERR_REM_USER_CONN_TERM);
	} else if (active && C.conn == NONE) {
		if (C.phase != P_CONNECTING) {
			scan = true;
			if (!connecting && (int32_t)(t - C.next_try) >= 0 && C.heard && t - C.heard < HEARD_MS)
				connect();
			else if (!C.failed && (!C.heard || t - C.heard >= HEARD_MS))
				say(KS_LOOKING, "Looking for it (LiNK app off?)");
		}
	} else if (active && C.phase == P_RUN) {
		if (C.kread < 0 && (int32_t)(t - C.next_read) >= 0) {
			memset(&C.kv, 0, sizeof(C.kv));
			C.kread = 0;
			kes_read_next();
		}
	} else if (active && t - C.phase_ms > SETUP_MS) {
		fail("It didn't answer");
	}
	if (connecting)
		scan = false;	// one thing at a time
	if (scan && !ble_gap_disc_active()) {
		struct ble_gap_disc_params p;
		memset(&p, 0, sizeof(p));
		p.itvl = 0x60;	// 60 ms, listening half of it: room for the connection
		p.window = 0x30;
		p.passive = 0;	// names come in the scan responses
		p.filter_duplicates = 0;
		int rc = ble_gap_disc(own_type, BLE_HS_FOREVER, &p, scan_cb, NULL);
		if (rc != 0 && rc != BLE_HS_EALREADY && rc != BLE_HS_EBUSY)
			ESP_LOGW(TAG, "scan: %d", rc);
	} else if (!scan && ble_gap_disc_active()) {
		ble_gap_disc_cancel();
	}
}

static void tick(struct ble_npl_event *ev)
{
	(void)ev;
	if (synced)
		step();
	ble_npl_callout_reset(&tick_co, ble_npl_time_ms_to_ticks32(TICK_MS));
}

static void on_sync(void)
{
	ble_hs_util_ensure_addr(0);
	ble_hs_id_infer_auto(0, &own_type);
	synced = true;
	ble_npl_callout_reset(&tick_co, ble_npl_time_ms_to_ticks32(TICK_MS));
	ESP_LOGI(TAG, "ready");
}

static void on_reset(int reason)
{
	synced = false;
	connecting = false;
	C.conn = NONE;
	C.phase = P_IDLE;
	ESP_LOGW(TAG, "reset: %d", reason);
}

#if KD_TDP4
static SemaphoreHandle_t host_over;	// its task has let go of everything
#endif
static void host_task(void *arg)
{
	(void)arg;
	nimble_port_run();
#if KD_TDP4
	xSemaphoreGive(host_over);
#endif
	nimble_port_freertos_deinit();
}

static bool stack_start(void)
{
	bl_kestrel_uuid(-1, &u_kes_svc);
	for (int f = 0; f < KD_N; f++)
		bl_kestrel_uuid(f, &u_kes[f]);
	C.conn = NONE;
	C.kread = -1;
	esp_err_t e = nimble_port_init();
	if (e != ESP_OK) {
		ESP_LOGE(TAG, "nimble_port_init: %d", e);
		return false;
	}
	ble_hs_cfg.reset_cb = on_reset;
	ble_hs_cfg.sync_cb = on_sync;
	ble_npl_callout_init(&tick_co, nimble_port_get_dflt_eventq(), tick, NULL);
	nimble_port_freertos_init(host_task);
	return true;
}

#if KD_TDP4
// On the T-Display P4 the controller is in the ESP32-C6 beside this chip, which takes a few seconds to start and may
// not answer at all: a task of its own waits for it, and says how it went in the status. When Bluetooth isn't wanted
// any more it takes it all down again, in the order LilyGO's firmware does: the host, the controller, the host's memory
static volatile bool bt_want;
static TaskHandle_t bt_h;

static bool stack_stop(void)
{
	if (nimble_port_stop() != 0)
		return false;
	xSemaphoreTake(host_over, pdMS_TO_TICKS(2000));
	ble_npl_callout_stop(&tick_co);
	ble_npl_callout_deinit(&tick_co);
	hw_c6_bt_off();
	(void)nimble_port_deinit();
	synced = connecting = false;
	memset(&C, 0, sizeof(C));
	return true;
}

static void bt_task(void *arg)
{
	(void)arg;
	bool up = false;
	for (;;) {
		if (bt_want && !up) {
			char why[56] = "";
			up = hw_c6_bt(why, sizeof(why)) && stack_start();
			if (!up) {
				bt_want = false;
				hw_c6_bt_off();
				hw_c6_rest();
				kesc_failed(why[0] ? why : "Bluetooth didn't start");
			}
		} else if (!bt_want && up) {
			if (stack_stop()) {
				up = false;
				hw_c6_rest();
			} else {
				ESP_LOGW(TAG, "NimBLE didn't stop: it stays on");
				bt_want = true;
			}
		}
		if (bt_want == up)
			ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
	}
}

bool kestrel_stack_start(void)
{
	if (!host_over)
		host_over = xSemaphoreCreateBinary();
	bt_want = true;
	if (!bt_h && xTaskCreate(bt_task, "bt start", 6144, NULL, 4, &bt_h) != pdPASS) {
		bt_h = NULL;
		return false;
	}
	xTaskNotifyGive(bt_h);
	return true;
}

void kestrel_stack_stop(void)
{
	bt_want = false;
	if (bt_h)
		xTaskNotifyGive(bt_h);
}
#else
bool kestrel_stack_start(void) { return stack_start(); }
#endif
