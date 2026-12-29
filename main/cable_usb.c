// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The USB socket for cable.c: the ESP32-S3's own USB serial port (a tablet or a computer sees a CDC serial port,
// 303A:1001, whatever board it is). The firmware's log goes out here too, as text for a person at a serial monitor, until
// a program speaks to the radio; from then on until the plug comes out only its answers do, and the log is kept for it.
#include "cable.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"
#include "esp_app_desc.h"
#include "esp_log.h"

const char *board_build(void) { return esp_app_get_description()->version; }

// The two ways in answer from tasks of their own (cable_ble.c has the other)
static SemaphoreHandle_t turn;
void cable_in(int way, const uint8_t *p, size_t n)
{
	xSemaphoreTake(turn, portMAX_DELAY);
	cable_feed(way, p, n);
	xSemaphoreGive(turn);
}
void cable_gone(int way)
{
	xSemaphoreTake(turn, portMAX_DELAY);
	cable_unplugged(way);
	xSemaphoreGive(turn);
}

#if CONFIG_KD_EMULATOR
static void nowhere(const uint8_t *p, size_t n) { (void)p; (void)n; }
void cable_usb_start(void)
{
	turn = xSemaphoreCreateMutex();
	cable_init(CABLE_USB, nowhere);
}
#else
static bool up;

static void usb_write(const uint8_t *p, size_t n)
{
	// A frame goes whole into the driver's buffer, or, with nobody reading at the other end, not at all
	usb_serial_jtag_write_bytes(p, n, pdMS_TO_TICKS(300));
}

static int log_line(const char *fmt, va_list ap)
{
	char b[200];
	int n = vsnprintf(b, sizeof(b), fmt, ap);
	if (n <= 0)
		return n;
	if (n >= (int)sizeof(b)) {
		n = sizeof(b) - 1;
		b[n - 1] = '\n';
	}
	cable_log(b);
	if (up && !cable_spoke(CABLE_USB))
		usb_serial_jtag_write_bytes(b, (size_t)n, 0);
	return n;
}

static void usb_task(void *arg)
{
	(void)arg;
	static uint8_t b[1024];
	bool in = false;
	uint32_t out_ms = 0;
	for (;;) {
		int n = usb_serial_jtag_read_bytes(b, sizeof(b), pdMS_TO_TICKS(100));
		if (n > 0)
			cable_in(CABLE_USB, b, (size_t)n);
		// The other end's frames stop when the plug comes out (or it sleeps): a second and a half without them
		if (usb_serial_jtag_is_connected()) {
			in = true;
			out_ms = 0;
		} else if (in) {
			if (!out_ms)
				out_ms = hw_ms() ? hw_ms() : 1;
			else if (hw_ms() - out_ms > 1500u) {
				in = false;
				cable_gone(CABLE_USB);
			}
		}
	}
}

void cable_usb_start(void)
{
	usb_serial_jtag_driver_config_t c = { .tx_buffer_size = 6144, .rx_buffer_size = 4096 };
	turn = xSemaphoreCreateMutex();
	cable_init(CABLE_USB, usb_write);
	if (usb_serial_jtag_driver_install(&c) != ESP_OK)
		return;
	up = true;
	esp_log_set_vprintf(log_line);
	xTaskCreatePinnedToCore(usb_task, "cable", 8192, NULL, 5, NULL, 0);
}
#endif
