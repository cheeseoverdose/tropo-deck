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
bool cable_turns(void)			// (both begin on one task, so it is made once)
{
	if (!turn)
		turn = xSemaphoreCreateMutex();
	return turn != NULL;
}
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

// What it takes of the memory inside the chip: for a T-Beam Supreme, a tablet's radio first of all, enough of everything. A T-Deck has other
// uses for that memory, a screen and a Kestrel's Bluetooth beside the Wi-Fi, so there it has what one request and its answer take (a frame is
// 1032 bytes at most), its settings are read and changed by the screens' task, and all of it only from the first time that a computer is there
#if KD_SUPREME
#define STACK 8192
#define TO_HOST 6144
#define FROM_HOST 4096
#else
#define STACK 6144
#define TO_HOST 2048
#define FROM_HOST 2048
#endif

static bool up;
#if CONFIG_KD_EMULATOR
// The emulator has no USB socket: the cable is on its second serial port there, where a board has its GPS, with somebody always on the
// other end (host/emulator.py)
#define PORT UART_NUM_1
#include "driver/uart.h"
#include "esp_heap_caps.h"
static void usb_write(const uint8_t *p, size_t n) { uart_write_bytes(PORT, p, n); }
static void uart_task(void *arg)
{
	(void)arg;
	static uint8_t b[1024];
	for (;;) {
		int n = uart_read_bytes(PORT, b, sizeof(b), pdMS_TO_TICKS(2));
		if (n > 0)
			cable_in(CABLE_USB, b, (size_t)n);
		static uint32_t told;
		if (hw_ms() - told > 10000u) {
			told = hw_ms();
			TaskHandle_t ui = xTaskGetHandle("main");
			ESP_LOGI("cable", "never used of the stacks: %u bytes of its own, %u of the screens'; free inside the chip: %u KB, %u at the least",
				 (unsigned)uxTaskGetStackHighWaterMark(NULL), ui ? (unsigned)uxTaskGetStackHighWaterMark(ui) : 0u,
				 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024u),
				 (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024u));
		}
	}
}
void cable_usb_start(void)
{
	uart_config_t c = { .baud_rate = 921600, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
			    .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT };
	(void)cable_turns();
	cable_init(CABLE_USB, usb_write);
	uart_driver_install(PORT, FROM_HOST, TO_HOST, 0, NULL, 0);
	uart_param_config(PORT, &c);
	up = true;
	xTaskCreatePinnedToCore(uart_task, "cable", STACK, NULL, 5, NULL, 0);
}
void cable_usb_poll(void)
{
	if (!up)
		cable_usb_start();
}
#else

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
	usb_serial_jtag_driver_config_t c = { .tx_buffer_size = TO_HOST, .rx_buffer_size = FROM_HOST };
	cable_init(CABLE_USB, usb_write);
	if (!cable_turns() || usb_serial_jtag_driver_install(&c) != ESP_OK)
		return;
	if (xTaskCreatePinnedToCore(usb_task, "cable", STACK, NULL, 5, NULL, 0) != pdPASS) {
		usb_serial_jtag_driver_uninstall();
		return;
	}
	up = true;
	esp_log_set_vprintf(log_line);
}

void cable_usb_poll(void)
{
	static uint32_t since, tried;
	const uint32_t now = hw_ms() ? hw_ms() : 1;
	if (up)
		return;
	if (!usb_serial_jtag_is_connected())
		since = 0;		// (a charger is none: it sends no frames)
	else if (!since)
		since = now;
	else if (now - since > 1000u && (!tried || now - tried > 10000u)) {
		tried = now;		// (with no memory for it now: once more in a while)
		cable_usb_start();
	}
}
#endif
