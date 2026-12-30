// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The ESP32-C6 beside the ESP32-P4, which has the board's Wi-Fi and Bluetooth: it runs ESP-Hosted's own firmware
// (LilyGO's "network adapter"), and Espressif's ESP-Hosted here (components_p4) makes its Wi-Fi and Bluetooth look like
// this chip's own. The two talk over SDIO; its reset is on the I/O expander. It is held in reset, and takes nothing,
// until something wants it, the phone app or the Kestrel, and again when neither does any more. Taking it down and up
// again goes the way LilyGO's own firmware does it when its Wi-Fi is switched off.
#include "hw_p4_priv.h"
#include "esp_event.h"
#include "esp_hosted.h"
#include "esp_hosted_transport_config.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdio.h>

static const char *TAG = "c6";
static SemaphoreHandle_t mx;
static bool begun, wifi, bt;	// ESP-Hosted is up on this side; who wants the chip
static volatile bool up;
static char version[16];
int hw_c6_state(void) { return up ? C6_ON : C6_OFF; }

static esp_err_t reset_line(void *arg, bool level)
{
	(void)arg;
	return xl_set(XL_C6_EN, level) ? ESP_OK : ESP_FAIL;
}

const char *hw_c6_version(void) { return version; }

// It has stopped answering in the middle of things. ESP-Hosted would restart the whole radio (sdkconfig.defaults.tdp4
// says not to): the track and the link are worth more than the Wi-Fi
static volatile bool lost;
static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	(void)arg;
	(void)base;
	(void)data;
	if (id == ESP_HOSTED_EVENT_TRANSPORT_FAILURE && up && !lost) {
		lost = true;
		ESP_LOGE(TAG, "stopped answering");
	}
}

static void lock(void)
{
	static portMUX_TYPE once = portMUX_INITIALIZER_UNLOCKED;
	SemaphoreHandle_t m = mx ? NULL : xSemaphoreCreateMutex();
	taskENTER_CRITICAL(&once);
	if (!mx) {
		mx = m;
		m = NULL;
	}
	taskEXIT_CRITICAL(&once);
	if (m)
		vSemaphoreDelete(m);
	xSemaphoreTake(mx, portMAX_DELAY);
}

static void take_down(void)	// (locked) with neither Wi-Fi nor Bluetooth going on this side
{
	if (!begun || wifi || bt || !hw_save_ok(SAVE_WIFI))
		return;
	hw_save_try(SAVE_WIFI, TRY_ON);
	up = false;		// first: that it goes quiet now is no fault
	esp_hosted_deinit();
	begun = lost = false;
	xl_set(XL_C6_EN, false);
	hw_save_try(SAVE_WIFI, TRY_OFF);
	ESP_LOGI(TAG, "off");
}

static bool start(char *why, size_t n)	// (locked)
{
	static bool once;
	if (lost)
		take_down();	// it stopped answering: from the beginning, instead of turning the whole radio off and on
	if (!up) {
		if (!once) {
			once = true;
			(void)esp_event_loop_create_default();	// (there already, if something else came first)
			(void)esp_event_handler_register(ESP_HOSTED_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
		}
		if (!begun) {
			(void)esp_hosted_sdio_set_reset_callback(reset_line, NULL);
			begun = esp_hosted_init() == ESP_OK;
		}
		if (begun && esp_hosted_connect_to_slave() == ESP_OK) {
			esp_hosted_coprocessor_fwver_t v = { 0 };
			if (esp_hosted_get_coprocessor_fwversion(&v) == ESP_OK) {
				snprintf(version, sizeof(version), "%u.%u.%u", (unsigned)v.major1, (unsigned)v.minor1, (unsigned)v.patch1);
				up = true;
			}
		}
		ESP_LOGI(TAG, "%s %s", up ? "ready, version" : "doesn't answer", version);
	}
	bool ok = up && !lost;
	if (!ok)
		snprintf(why, n, "%s", lost ? "The Wi-Fi chip stopped: turn the radio off and on" :
			 "The Wi-Fi and Bluetooth chip doesn't answer");
	return ok;
}

void p4_sdmmc_lock(void) { lock(); }
void p4_sdmmc_unlock(void) { xSemaphoreGive(mx); }

bool hw_c6_start(char *why, size_t n)
{
	lock();
	bool ok = wifi = start(why, n);
	xSemaphoreGive(mx);
	return ok;
}

void hw_c6_stop(void)
{
	lock();
	wifi = false;
	take_down();
	xSemaphoreGive(mx);
}

bool hw_c6_bt(char *why, size_t n)
{
	lock();
	bool ok = start(why, n);
	if (ok && !bt) {
		bt = esp_hosted_bt_controller_init() == ESP_OK && esp_hosted_bt_controller_enable() == ESP_OK;
		if (!bt) {
			snprintf(why, n, "Its Bluetooth didn't start");
			ok = false;
		}
	}
	xSemaphoreGive(mx);
	return ok;
}

void hw_c6_bt_off(void)
{
	lock();
	if (bt) {
		(void)esp_hosted_bt_controller_disable();
		(void)esp_hosted_bt_controller_deinit(false);
		bt = false;
	}
	xSemaphoreGive(mx);
}

void hw_c6_rest(void)
{
	lock();
	take_down();
	xSemaphoreGive(mx);
}
