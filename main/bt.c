// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The Bluetooth stack's start (bt.h)
#include "bt.h"
#include "hw.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"

static const char *TAG = "bt";
static const bt_use_t *const use[] = {
	&cable_ble_use,
#if !KD_TBEAM1W
	&kestrel_use,
#endif
};
#define USES (sizeof(use) / sizeof(use[0]))

static void on_sync(void)
{
	uint8_t own_type;
	if (ble_hs_util_ensure_addr(0) || ble_hs_id_infer_auto(0, &own_type)) {
		ESP_LOGE(TAG, "it has no address");
		return;
	}
	for (unsigned i = 0; i < USES; i++)
		use[i]->synced(own_type);
}

static void on_reset(int why)
{
	ESP_LOGW(TAG, "reset: %d", why);
	for (unsigned i = 0; i < USES; i++)
		use[i]->reset();
}

static void host_task(void *arg)
{
	(void)arg;
	nimble_port_run();
	nimble_port_freertos_deinit();
}

bool bt_start(void)
{
	static bool tried, runs;
	if (tried)
		return runs;
#if CONFIG_KD_EMULATOR
	return false;		// (it has no radio for it, and the chip's code would wait for one for ever)
#endif
	tried = true;
	const esp_err_t e = nimble_port_init();
	if (e != ESP_OK) {
		ESP_LOGE(TAG, "it didn't start: %d", e);
		return false;
	}
	ble_hs_cfg.reset_cb = on_reset;
	ble_hs_cfg.sync_cb = on_sync;
	runs = true;
	for (unsigned i = 0; i < USES; i++)
		if (use[i]->before && !use[i]->before())
			ESP_LOGE(TAG, "not all of it is there: %u", i);
	nimble_port_freertos_init(host_task);
	return true;
}
