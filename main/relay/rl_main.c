// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The relay's start-up (relay.h): the hardware, the settings, the services that every Tropo radio has, its Wi-Fi with Tropo Chat, and its
// screen on this task. Nobody is near to press RST: whatever hangs, the board starts again by itself
#include "relay.h"
#include "cable.h"
#include "net.h"
#include "tb_settings.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"

#define HANGS_MS 300000u	// the radio's task has done nothing for so long (its longest transmission is 2 min 30 s)
#define NO_CHIP_MS 1800000u	// ... or there was no radio chip when it started: it is looked for again after this

bool tnb_glue_init(void);

// The watchdog has whatever keeps the processor to itself (sdkconfig.defaults.relay), and this task, which has an eye on the radio's
static void still_alive(uint32_t now)
{
	static uint32_t beat, since;
	esp_task_wdt_reset();
	if (beat != R.beat || !since) {
		beat = R.beat;
		since = now ? now : 1;
	}
	if (now - since > (R.present ? HANGS_MS : NO_CHIP_MS)) {
		ESP_LOGE("tropo", "%s: starting again", R.present ? "the radio's task hangs" : "no radio chip");
		esp_restart();
	}
}

void app_main(void)
{
	hw_init();
	settings_load();
	tb_settings_load();
	relay_load();
	tb_settings_apply();
	rl_splash("Starting");
	(void)tnb_glue_init();		// (it has nowhere to keep tracks: the navigation knows)
	navigate_set_lock(app_lock, app_unlock);
	navigate_init(hw_ms());
	weather_set_lock(app_lock, app_unlock);
	weather_init();
	app_wx_sources();
	gps_start();
	aprs_start();
	radio_start();
	cable_usb_start();
	relay_wifi_start();
	relay_chat_start();
	net_boot();
	ESP_LOGI("tropo", "running: %u KB free inside the chip, %u KB outside", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
		 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
	// It says that it is there soon after the start, at a time that is different for each: several may have their power back at once
	const uint32_t hello = 8000u + hw_rand() % 12000u;
	bool said = false;
	uint32_t last = 0;
	if (esp_task_wdt_add(NULL) != ESP_OK)
		ESP_LOGW("tropo", "the watchdog doesn't have this task");
	for (;;) {
		const uint32_t now = hw_ms();
		still_alive(now);
		rl_screens_poll();
		if (now - last > 500u) {
			last = now;
			aprs_poll();
			net_poll();
			relay_wifi_poll();
			if (!said && now > hello) {
				said = true;
				if (S.beacon_min && !aprs_waits())
					aprs_beacon_now();
			}
		}
		vTaskDelay(pdMS_TO_TICKS(15));
	}
}
