// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// (warnings and errors; everything with BLE_LOG set)
#pragma once
#include <stdio.h>
int ble_log_most(void);		// (port.c)
#define ESP_LOG_ERROR 1
#define ESP_LOG_WARN 2
#define ESP_LOG_INFO 3
#define ESP_LOG_DEBUG 4
#define LOG_LOCAL_LEVEL 4
#define ESP_LOG_LEVEL_LOCAL(l, t, f, ...) do { if ((l) <= ble_log_most()) fprintf(stderr, "%s: " f "\n", t, ##__VA_ARGS__); } while (0)
#define ESP_LOGE(t, f, ...) ESP_LOG_LEVEL_LOCAL(1, t, f, ##__VA_ARGS__)
#define ESP_LOGW(t, f, ...) ESP_LOG_LEVEL_LOCAL(2, t, f, ##__VA_ARGS__)
#define ESP_LOGI(t, f, ...) ESP_LOG_LEVEL_LOCAL(3, t, f, ##__VA_ARGS__)
#define ESP_LOGD(t, f, ...) ESP_LOG_LEVEL_LOCAL(4, t, f, ##__VA_ARGS__)
#define ESP_EARLY_LOGE ESP_LOGE
#define ESP_EARLY_LOGW ESP_LOGW
#define ESP_EARLY_LOGI ESP_LOGI
#define ESP_LOG_BUFFER_HEX(...) do { } while (0)
