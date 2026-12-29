// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The socket the board is flashed by (LilyGO's Basic USB) for ../cable.c. Behind it is a USB serial chip, a CH343P, on the
// processor's UART 0: a tablet or a computer sees a serial port (1A86:55D3) there whether this firmware runs or not. The
// firmware's log comes out of it too, as text at 115200 for a person at a serial monitor, until a program speaks to the
// radio; from then on only its answers do, and the log is kept for it, until nobody has asked for anything for a minute.
//
// The chip's two control lines go straight to the processor, with nothing between: RTS to its reset, DTR to BOOT, the
// button on the side. A program that holds RTS keeps the radio in reset, and one that holds DTR has the button pressed. So
// Tropo Tab holds neither (docs/cable.md).
//
// Nothing tells this end that the plug has come out. What does is that nobody asks any more (cable.h).
#include "p4app.h"
#include "../cable.h"
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_rom_uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define CABLE_UART	UART_NUM_0
#define PIN_TX		37
#define PIN_RX		38
#define FASTEST		921600u		// (the chip itself does more:) a file of 250 KB in three seconds
#define GONE_MS		60000u		// nobody has asked for anything for so long: whoever it was has gone

static QueueHandle_t events;
static bool up;

const char *board_build(void) { return esp_app_get_description()->version; }
uint32_t board_baud(void) { return up ? FASTEST : 0; }

uint64_t hw_chip_id(void)
{
	uint8_t m[8] = { 0 };
	esp_efuse_mac_get_default(m);
	uint64_t v = 0;
	for (int i = 0; i < 6; i++)
		v = v << 8 | m[i];
	return v;
}

static void out(const uint8_t *p, size_t n) { uart_write_bytes(CABLE_UART, p, n); }	// (whole: no other task's comes into it)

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
	if (!cable_spoke())
		uart_write_bytes(CABLE_UART, b, (size_t)n);
	return n;
}

static void cable_task(void *arg)
{
	(void)arg;
	static uint8_t b[1024];
	uint32_t is = CABLE_BAUD;
	uart_event_t e;
	for (;;) {
		// (a tenth of a second at most: the speed goes back by itself)
		if (xQueueReceive(events, &e, pdMS_TO_TICKS(100)) == pdTRUE && (e.type == UART_FRAME_ERR || e.type == UART_BREAK))
			cable_garbled();
		int n;
		do {
			n = uart_read_bytes(CABLE_UART, b, sizeof(b), 0);
			if (n > 0)
				cable_feed(b, (size_t)n);
			else if (cable_spoke() && cable_quiet_ms() > GONE_MS)
				cable_unplugged();
			const uint32_t want = cable_baud();
			if (want && want != is) {	// at once, as the next request comes at the new one; but the answer to this one goes at the old
				uart_wait_tx_done(CABLE_UART, pdMS_TO_TICKS(1000));
				uart_set_baudrate(CABLE_UART, want);
				is = want;
			}
		} while (n > 0);
	}
}

void cable_usb_start(void)
{
	// Its clock is the crystal's: that is the same whatever speed the processor runs at (hw_p4_power.c)
	const uart_config_t c = { .baud_rate = (int)CABLE_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
				  .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_XTAL };
	cable_init(out);
	fflush(stdout);
	esp_rom_output_tx_wait_idle(CABLE_UART);
	if (uart_driver_install(CABLE_UART, 4096, 8192, 16, &events, 0) != ESP_OK)
		return;
	if (uart_param_config(CABLE_UART, &c) != ESP_OK ||
	    uart_set_pin(CABLE_UART, PIN_TX, PIN_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
		uart_driver_delete(CABLE_UART);
		return;
	}
	gpio_pullup_en(PIN_RX);			// with nothing in the socket the chip may have no power: a quiet line, not a low one
	uart_set_rx_full_threshold(CABLE_UART, 48);	// room for what comes while an interrupt waits: 0.8 ms of it at the fastest
	uart_set_rx_timeout(CABLE_UART, 4);
	uart_vfs_dev_use_driver(CABLE_UART);	// what is printed otherwise goes the same way, and not into the middle of an answer
	up = true;
	esp_log_set_vprintf(log_line);
	if (xTaskCreatePinnedToCore(cable_task, "cable", 8192, NULL, 5, NULL, 0) != pdPASS)
		ESP_LOGE("cable", "no memory for its task");
}
