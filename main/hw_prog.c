// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The flash's room for a second program (renew.h), on the ESP32-S3: ESP-IDF's two app partitions, its note of which of them starts (otadata), and its
// bootloader's trial of a new one (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
#include "hw.h"
#include "sdkconfig.h"
#include "esp_app_desc.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdlib.h>
#include <string.h>

static const esp_partition_t *other(void)	// the one that doesn't run; NULL on a flash that was laid out for one alone
{
	static const esp_partition_t *p;
	static bool looked;
	if (!looked) {
		looked = true;
		const esp_partition_t *run = esp_ota_get_running_partition(), *next = esp_ota_get_next_update_partition(NULL);
		if (next && run && next != run && next->address != run->address)
			p = next;
	}
	return p;
}

uint32_t hw_prog_room(void) { return other() ? other()->size : 0; }
bool hw_prog_erase(uint32_t at, uint32_t n) { return other() && esp_partition_erase_range(other(), at, n) == ESP_OK; }
bool hw_prog_write(uint32_t at, const void *p, uint32_t n) { return other() && esp_partition_write(other(), at, p, n) == ESP_OK; }

// The chip's own look at it first: every part of it where it says, and its SHA-256 at the end
bool hw_prog_next(void)
{
	const esp_err_t e = other() ? esp_ota_set_boot_partition(other()) : ESP_ERR_NOT_FOUND;
	if (e != ESP_OK)
		ESP_LOGE("prog", "the new firmware isn't whole: %s", esp_err_to_name(e));
	else
		ESP_LOGI("prog", "the new firmware is whole, and starts next (%u bytes of this stack never used)", (unsigned)uxTaskGetStackHighWaterMark(NULL));
	return e == ESP_OK;
}

bool hw_prog_trial(void)
{
#if CONFIG_KD_EMULATOR		// (firmware that doesn't run, for the test of what comes then: host/emulator.py)
	if (!strcmp(esp_app_get_description()->version, "it crashes"))
		abort();
#endif
	esp_ota_img_states_t s;
	return esp_ota_get_state_partition(esp_ota_get_running_partition(), &s) == ESP_OK && s == ESP_OTA_IMG_PENDING_VERIFY;
}

void hw_prog_good(void)
{
	const esp_err_t e = esp_ota_mark_app_valid_cancel_rollback();
	ESP_LOGI("prog", "this firmware is good%s%s", e == ESP_OK ? "" : ": ", e == ESP_OK ? "" : esp_err_to_name(e));
}

// The CRC-32 (as zip has it) of the sector with the flash's table
uint32_t hw_prog_layout(void)
{
	uint32_t crc = 0xFFFFFFFFu, b[64];
	for (uint32_t at = 0x8000; at < 0x9000; at += sizeof(b)) {
		if (esp_flash_read(NULL, b, at, sizeof(b)) != ESP_OK)
			return 0;
		const uint8_t *p = (const uint8_t *)b;
		for (unsigned i = 0; i < sizeof(b); i++) {
			crc ^= p[i];
			for (int k = 0; k < 8; k++)
				crc = crc >> 1 ^ (crc & 1u ? 0xEDB88320u : 0u);
		}
	}
	return ~crc;
}

void hw_restart(void) { esp_restart(); }
