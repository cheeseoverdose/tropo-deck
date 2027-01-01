// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
// The T-Beams' start-up: the hardware, the stored settings and data, the services, then the screens on this task.
// The same services as the T-Deck (the link, APRS messages and stations, texts and files from the link, navigation),
// without the topo maps.
#include "app.h"
#include "wspr_svc.h"
#include "cw.h"
#include "tb_ui.h"
#include "tb_settings.h"
#include "tb_web.h"
#include "chatting.h"
#include "net.h"
#if HAS_CABLE
#include "cable.h"
#include "cable_ble.h"
#include "renew.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

bool tnb_glue_init(void);

static void gps_task(void *arg)
{
	(void)arg;
	for (;;) {
		gps_poll();
		app_lock();
		navigate_poll(hw_ms());
		app_unlock();
		vTaskDelay(pdMS_TO_TICKS(50));
	}
}

static void splash(const char *line)
{
	o_noclip();
	o_clear();
	o_text_c(&O8, OLED_W / 2, 6, "Tropo Beam", C_ON);
	o_text_c(&O5, OLED_W / 2, 26, "for the " TB_BOARD_SHORT, C_ON);
	o_text_c(&O5, OLED_W / 2, 40, line, C_ON);
	o_text_c(&O5, OLED_W / 2, 55, "v" APP_VERSION, C_ON);
	hw_oled_flush();
}

void app_main(void)
{
	hw_init();
	settings_load();
	tb_settings_load();
	tb_settings_apply();
	splash("Starting");
	tnb_glue_init();
	navigate_set_lock(app_lock, app_unlock);
	navigate_init(hw_ms());
	weather_set_lock(app_lock, app_unlock);
	weather_init();
	app_wx_sources();
	gps_start();
	aprs_start();
	radio_start();
#if HAS_WSPR
	wspr_start();
#endif
	cw_start();
#if HAS_CABLE
	renew_init();
	cable_usb_start();
	cable_ble_start();
#endif
	chatting_start();	// Tropo Chat's board, and the Wi-Fi for it if that was left on
	net_boot();
	xTaskCreatePinnedToCore(gps_task, "gps", 6144, NULL, 5, NULL, 0);
	tb_screens_start();
	ESP_LOGI("tropo", "running: %u KB free inside the chip, %u KB outside", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
		 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
	uint32_t last = 0;
	for (;;) {
		tb_ui_run_once();
		tb_screens_poll();
		app_off_poll();
#if HAS_CABLE
		renew_poll();
#endif
#if HAS_WSPR
		wspr_poll();
#endif
		if (hw_ms() - last > 500) {
			last = hw_ms();
			aprs_poll();
		}
		vTaskDelay(pdMS_TO_TICKS(15));
	}
}
