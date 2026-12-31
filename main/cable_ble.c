// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Bluetooth for cable.c (cable_ble.h): NimBLE as a peripheral with one service of its own, which carries the cable's bytes:
// what is written to one characteristic came from the tablet, what the other one notifies goes to it. The answers are this
// radio's track, its messages and its callsign on the air, so neither works before the two are paired (LE Secure Connections,
// with a code that only somebody at this radio can read), and all of it is encrypted.
//
// Its events come on NimBLE's own task. An answer can take a while, so what a tablet writes is passed on to a task of this
// file's, which also hangs up on who connects and isn't let in, and has it heard often at first and seldom later. That task and its buffer
// are there from the first time that it is turned on: on a T-Deck the stack may be up for a Kestrel alone (bt.h).
#include "cable_ble.h"
#include "bt.h"
#include "cable.h"
#include "hw.h"
#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

void ble_store_config_init(void);	// (NimBLE's, in no header of its own)

static const char *TAG = "ble";
#define NONE BLE_HS_CONN_HANDLE_NONE
#define OPEN_MS 120000u		// a tablet may pair for so long
#define LET_IN_MS 45000u	// one that is connected, and not let in by then, is hung up on
#define OFTEN_MS 60000u		// it says that it is here ten times a second for so long after the start or a tablet's going...
#define OFTEN BLE_GAP_ADV_ITVL_MS(100)
#define SELDOM BLE_GAP_ADV_ITVL_MS(700)	// ... and then as often as this: it is found in some seconds, and hardly takes power
#define PIECE 495u		// two of the air's longest packets; the most that one value may have is 512
// (A request is 1 KB at most, and the tablet waits for its answer. A T-Deck has other uses for the memory inside the chip, and its settings
// are read and changed by the screens' task: as in cable_usb.c)
#if KD_TBEAM1W
#define IN_MAX 4096u
#define TASK_STACK 8192
#else
#define IN_MAX 2048u
#define TASK_STACK 6144
#endif

// 383d0001-7ca6-4489-9efd-34e225a795d0: the service; ...0002 is written by the tablet, ...0003 notified to it
#define UUID(n) BLE_UUID128_INIT(0xd0, 0x95, 0xa7, 0x25, 0xe2, 0x34, 0xfd, 0x9e, 0x89, 0x44, 0xa6, 0x7c, n, 0x00, 0x3d, 0x38)
static const ble_uuid128_t u_svc = UUID(1), u_in = UUID(2), u_out = UUID(3);

#if KD_TBEAM1W
#define CALLED "T-Beam"
#else
#define CALLED "T-Deck"
#endif
static volatile uint8_t want_on = KD_TBEAM1W;	// (kept as "bt")
static bool up, synced, failed;
static volatile bool open_, often, went;
static volatile uint32_t open_ms, often_ms, since_ms, code;
static volatile uint16_t conn = NONE, mtu = 23;
static volatile bool let_in, hears;	// paired and encrypted; it wants the answers
static uint16_t h_out;
static uint8_t own_type;
static char name[24], addr[18];
static StreamBufferHandle_t in;

// Twice in a row that the radio crashed with this running, and it starts without it, until somebody turns it on again or the
// power has been off: one with no Bluetooth is better than one that starts over and over. (This memory outlives a crash)
#define RUNS 0xB1E50A11u
#define WELL_MS 600000u		// ... in a row: with less than this between them
static RTC_NOINIT_ATTR uint32_t ran, crashes;
static bool left_off;
static uint32_t up_ms;

static bool crashed_twice(void)
{
	const esp_reset_reason_t r = esp_reset_reason();
	const bool crash = r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT;
	if (!crash || crashes > 100u)
		crashes = 0;
	else if (ran == RUNS)
		crashes++;
	ran = 0;
	return crashes >= 2;
}

static void new_code(void) { code = hw_rand() % 1000000u; }

// ---- The service ------------------------------------------------------------------------------------------------------
static int on_access(uint16_t c, uint16_t attr, struct ble_gatt_access_ctxt *x, void *arg)
{
	(void)attr;
	(void)arg;
	if (x->op != BLE_GATT_ACCESS_OP_WRITE_CHR || c != conn)
		return BLE_ATT_ERR_UNLIKELY;
	if (!in || OS_MBUF_PKTLEN(x->om) > xStreamBufferSpacesAvailable(in))
		return BLE_ATT_ERR_INSUFFICIENT_RES;	// (half of a request would be worse than none: it asks again)
	for (const struct os_mbuf *m = x->om; m; m = SLIST_NEXT(m, om_next))
		xStreamBufferSend(in, m->om_data, m->om_len, 0);
	return 0;
}

static const struct ble_gatt_svc_def svcs[] = {
	{
		.type = BLE_GATT_SVC_TYPE_PRIMARY,
		.uuid = &u_svc.u,
		.characteristics = (struct ble_gatt_chr_def[]) {
			{
				.uuid = &u_in.u,
				.access_cb = on_access,
				.flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN,
			},
			{
				.uuid = &u_out.u,
				.access_cb = on_access,
				.val_handle = &h_out,
				.flags = BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC | BLE_GATT_CHR_F_NOTIFY_INDICATE_AUTHEN,
			},
			{ 0 },
		},
	},
	{ 0 },
};

// An answer, in as many notifications as it takes. With the air full it waits its turn; the tablet asks again for one that never came
static void ble_write(const uint8_t *p, size_t n)
{
	const uint32_t from = hw_ms();
	while (n) {
		const uint16_t c = conn;
		if (c == NONE || !let_in || !hears)
			return;
		size_t k = mtu - 3u < PIECE ? mtu - 3u : PIECE;
		if (k > n)
			k = n;
		struct os_mbuf *m = ble_hs_mbuf_from_flat(p, (uint16_t)k);
		const int rc = m ? ble_gatts_notify_custom(c, h_out, m) : BLE_HS_ENOMEM;
		if (rc == 0) {
			p += k;
			n -= k;
		} else if (hw_ms() - from > 1500u || rc == BLE_HS_ENOTCONN) {
			ESP_LOGW(TAG, "an answer didn't go: %d", rc);
			return;
		} else {
			vTaskDelay(pdMS_TO_TICKS(5));
		}
	}
}

// ---- Who comes and goes --------------------------------------------------------------------------------------------------
static int on_gap(struct ble_gap_event *ev, void *arg);

static void advertise(void)
{
	if (!up || !synced || !want_on || conn != NONE || ble_gap_adv_active())
		return;
	struct ble_hs_adv_fields f, r;
	struct ble_gap_adv_params p;
	memset(&f, 0, sizeof(f));
	memset(&r, 0, sizeof(r));
	memset(&p, 0, sizeof(p));
	f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
	f.uuids128 = &u_svc;
	f.num_uuids128 = 1;
	f.uuids128_is_complete = 1;
	r.name = (const uint8_t *)name;
	r.name_len = (uint8_t)strlen(name);
	r.name_is_complete = 1;
	p.conn_mode = BLE_GAP_CONN_MODE_UND;
	p.disc_mode = BLE_GAP_DISC_MODE_GEN;
	p.itvl_min = often ? OFTEN : SELDOM;
	p.itvl_max = p.itvl_min + p.itvl_min / 8;
	int rc = ble_gap_adv_set_fields(&f);
	if (!rc)
		rc = ble_gap_adv_rsp_set_fields(&r);
	if (!rc)
		rc = ble_gap_adv_start(own_type, NULL, BLE_HS_FOREVER, &p, on_gap, NULL);
	if (rc && rc != BLE_HS_EALREADY && rc != BLE_HS_ENOMEM)	// (that: one has just connected, and word of it is on its way)
		ESP_LOGW(TAG, "it can't say that it is here: %d", rc);
}

// Heard often from now on, for a while: somebody is about to connect
static void be_found(void)
{
	often_ms = hw_ms();
	if (!often) {
		often = true;
		if (up && ble_gap_adv_active())
			ble_gap_adv_stop();
	}
	advertise();
}

static bool known(const ble_addr_t *a)
{
	ble_addr_t p[BLE_TABLETS];
	int n = 0;
	if (ble_store_util_bonded_peers(p, &n, BLE_TABLETS))
		return false;
	while (n-- > 0)
		if (ble_addr_cmp(&p[n], a) == 0)
			return true;
	return false;
}

static int on_gap(struct ble_gap_event *ev, void *arg)
{
	(void)arg;
	struct ble_gap_conn_desc d;
	switch (ev->type) {
	case BLE_GAP_EVENT_CONNECT:
		if (ev->connect.status != 0) {
			advertise();
			return 0;
		}
		mtu = 23;
		let_in = hears = false;
		since_ms = hw_ms();
		conn = ev->connect.conn_handle;
		ble_gap_set_data_len(conn, 251, 2120);	// (longer packets, where the tablet has them too)
		// One that was here before: the two go on from the keys they have. (Another has to pair, and asks for that itself)
		if (ble_gap_conn_find(conn, &d) == 0 && known(&d.peer_id_addr))
			ble_gap_security_initiate(conn);
		return 0;
	case BLE_GAP_EVENT_DISCONNECT:
		conn = NONE;
		let_in = hears = false;
		went = true;
		often = true;
		often_ms = hw_ms();
		advertise();
		return 0;
	case BLE_GAP_EVENT_ENC_CHANGE:
		if (ev->enc_change.status == 0 && ble_gap_conn_find(ev->enc_change.conn_handle, &d) == 0 && d.sec_state.encrypted &&
		    d.sec_state.authenticated) {
			let_in = true;
			open_ = false;
			ESP_LOGI(TAG, "a tablet is connected");
		}
		new_code();		// (each is good for one try)
		return 0;
	case BLE_GAP_EVENT_PASSKEY_ACTION: {
		struct ble_sm_io io = { .action = ev->passkey.params.action };
		if (!open_ || io.action != BLE_SM_IOACT_DISP) {
			ble_gap_terminate(ev->passkey.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
			return 0;
		}
		io.passkey = code;
		ble_sm_inject_io(ev->passkey.conn_handle, &io);
		return 0;
	}
	case BLE_GAP_EVENT_REPEAT_PAIRING:	// it was let in once and doesn't know any more: only while one may pair
		if (!open_ || ble_gap_conn_find(ev->repeat_pairing.conn_handle, &d) != 0)
			return BLE_GAP_REPEAT_PAIRING_IGNORE;
		ble_store_util_delete_peer(&d.peer_id_addr);
		return BLE_GAP_REPEAT_PAIRING_RETRY;
	case BLE_GAP_EVENT_MTU:
		if (ev->mtu.conn_handle == conn)
			mtu = ev->mtu.value;
		return 0;
	case BLE_GAP_EVENT_SUBSCRIBE:
		if (ev->subscribe.attr_handle == h_out)
			hears = ev->subscribe.cur_notify;
		return 0;
	case BLE_GAP_EVENT_ADV_COMPLETE:
		advertise();
		return 0;
	default:
		return 0;
	}
}

// ---- The tasks ----------------------------------------------------------------------------------------------------------
static void on_sync(uint8_t type)
{
	uint8_t a[6];
	if (ble_hs_id_copy_addr(BLE_ADDR_PUBLIC, a, NULL)) {
		ESP_LOGE(TAG, "it has no address of its own");
		return;
	}
	own_type = type;
	snprintf(addr, sizeof(addr), "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
	synced = true;
	often = true;
	often_ms = hw_ms();
	advertise();
	ESP_LOGI(TAG, "%s, %s", name, addr);
}

static void on_reset(void)
{
	synced = false;
	conn = NONE;
	let_in = hears = false;
	went = true;
}

static void ble_task(void *arg)
{
	(void)arg;
	static uint8_t b[512];
	for (;;) {
		size_t n = xStreamBufferReceive(in, b, sizeof(b), pdMS_TO_TICKS(250));
		if (went) {		// what it had begun to ask goes with it
			went = false;
			while (conn == NONE && xStreamBufferReceive(in, b, sizeof(b), 0))
				;
			cable_gone(CABLE_BLE);
			n = conn == NONE ? 0 : n;
		}
		if (n)
			cable_in(CABLE_BLE, b, n);
		const uint32_t t = hw_ms();
		if (crashes && t - up_ms > WELL_MS)
			crashes = 0;
		if (open_ && t - open_ms > OPEN_MS)
			cable_ble_open(false);
		if (conn != NONE && !let_in && t - since_ms > LET_IN_MS)
			ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
		if (often && !open_ && t - often_ms > OFTEN_MS) {
			often = false;
			if (ble_gap_adv_active())
				ble_gap_adv_stop();
		}
		// (whatever came between: on the air while it is on and nobody is connected, and else not)
		if (want_on)
			advertise();
		else if (ble_gap_adv_active())
			ble_gap_adv_stop();
	}
}

// Before the stack runs: the service, and how one pairs with it
static bool before(void)
{
	const uint64_t id = hw_chip_id();
	snprintf(name, sizeof(name), "Tropo " CALLED " %02X%02X", (unsigned)(id >> 8 & 0xFF), (unsigned)(id & 0xFF));
	ble_hs_cfg.store_status_cb = ble_store_util_status_rr;	// (the oldest one makes room)
	ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
	ble_hs_cfg.sm_bonding = 1;
	ble_hs_cfg.sm_mitm = 1;
	ble_hs_cfg.sm_sc = 1;
	ble_hs_cfg.sm_sc_only = 1;
	ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
	ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
	ble_svc_gap_init();
	ble_svc_gatt_init();
	int rc = ble_gatts_count_cfg(svcs);
	if (!rc)
		rc = ble_gatts_add_svcs(svcs);
	if (!rc)
		rc = ble_svc_gap_device_name_set(name);
	if (!rc)
		rc = ble_att_set_preferred_mtu(PIECE + 3u + 19u);	// 517, what a tablet asks for
	ble_store_config_init();
	if (rc)
		ESP_LOGE(TAG, "its service: %d", rc);
	return rc == 0;
}
const bt_use_t cable_ble_use = { before, on_sync, on_reset };

static bool begin(void)			// it is wanted, for the first time or once more
{
	if (up)
		return true;
#if CONFIG_KD_EMULATOR
	return false;
#endif
	ran = RUNS;
	left_off = false;
	up_ms = hw_ms();
	if (!in)
		in = xStreamBufferCreate(IN_MAX, 1);
	if (in && cable_turns() && bt_start()) {
		new_code();
		cable_init(CABLE_BLE, ble_write);
		up = xTaskCreatePinnedToCore(ble_task, "ble", TASK_STACK, NULL, 5, NULL, 0) == pdPASS;
	}
	failed = !up;
	if (failed)
		ESP_LOGE(TAG, "Bluetooth didn't start");
	return up;
}

// ---- What the radio's own page and its settings do -------------------------------------------------------------------------
void cable_ble_start(void)
{
	uint8_t on = KD_TBEAM1W;
	(void)hw_kv_get("bt", &on, sizeof(on));
	want_on = on;
	left_off = crashed_twice();
	if (left_off)
		ESP_LOGW(TAG, "left off: two crashes with it on");
	else if (on)
		(void)begin();
}

void cable_ble_set(bool on)
{
	if (on != !!want_on) {
		const uint8_t v = on;
		want_on = v;
		(void)hw_kv_set("bt", &v, sizeof(v));
	}
	if (on) {
		if (begin())
			be_found();
		return;
	}
	open_ = false;
	if (!up)
		return;
	if (ble_gap_adv_active())
		ble_gap_adv_stop();
	if (conn != NONE)
		ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
}

void cable_ble_open(bool open)
{
	if (open == open_ && !open)
		return;
	if (!open_)
		new_code();
	open_ms = hw_ms();
	open_ = open && want_on && up;
	if (open_)
		be_found();
}

void cable_ble_forget(void)
{
	if (!up)
		return;
	ble_store_clear();
	if (conn != NONE)
		ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
}

void cable_ble_view(ble_view_t *v)
{
	memset(v, 0, sizeof(*v));
	v->on = want_on;
	v->up = up && synced;
	v->crashed = left_off;
	v->failed = failed;
	v->there = conn != NONE && let_in;
	v->open = open_;
	snprintf(v->name, sizeof(v->name), "%s", name);
	snprintf(v->addr, sizeof(v->addr), "%s", addr);
	if (v->open) {
		const uint32_t gone = hw_ms() - open_ms;
		snprintf(v->code, sizeof(v->code), "%06lu", (unsigned long)code);
		v->left_s = gone < OPEN_MS ? (uint8_t)((OPEN_MS - gone + 999u) / 1000u) : 0;
	}
	if (v->up) {
		ble_addr_t p[BLE_TABLETS];
		int n = 0;
		if (ble_store_util_bonded_peers(p, &n, BLE_TABLETS) == 0)
			v->paired = (uint8_t)n;
	}
}
