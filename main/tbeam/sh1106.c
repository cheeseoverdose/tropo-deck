// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
#include "sh1106.h"
#include "hw.h"
#include <string.h>
#include "esp_log.h"

static const char *TAG = "oled";
static i2c_master_dev_handle_t oled;
static bool oled_ok, oled_awake = true;
static uint8_t fb[OLED_W * OLED_H];

static void oled_cmd(const uint8_t *c, int n)
{
	uint8_t b[32];
	b[0] = 0x00;	// commands follow
	memcpy(b + 1, c, (size_t)n);
	i2c_master_transmit(oled, b, (size_t)n + 1, 50);
}

bool sh1106_start(i2c_master_bus_handle_t bus, uint8_t addr)
{
	i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 400000 };
	oled_ok = i2c_master_probe(bus, addr, 50) == ESP_OK && i2c_master_bus_add_device(bus, &dc, &oled) == ESP_OK;
	ESP_LOGI(TAG, "%s at 0x%02x", oled_ok ? "found" : "none", addr);
	if (!oled_ok)
		return false;
#if KD_RELAY	// the SSD1306
	// display off; clock; 64 rows; no offset; start line 0; its charge pump on; a page of the RAM at a time; segments and rows the
	// panel's way round; the row wiring; contrast; precharge; VCOM; show the RAM; not inverted; no scrolling
	static const uint8_t init[] = { 0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0x8D, 0x14, 0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12,
					0x81, 0x60, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0x2E };
#else
	// display off; clock; 64 rows; no offset; start line 0; its DC-DC on; segments and rows the panel's way round;
	// the row wiring; contrast; precharge; VCOM; show the RAM; not inverted
	static const uint8_t init[] = { 0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0xAD, 0x8B, 0xA1, 0xC8, 0xDA, 0x12,
					0x81, 0x60, 0xD9, 0x22, 0xDB, 0x35, 0xA4, 0xA6 };
#endif
	oled_cmd(init, sizeof(init));
	memset(fb, 0, sizeof(fb));
	hw_oled_flush();
	static const uint8_t disp_on[] = { 0xAF };
	oled_cmd(disp_on, 1);
	return true;
}

uint8_t *hw_oled_fb(void) { return fb; }
bool hw_oled_is_on(void) { return oled_awake; }

void hw_oled_flush(void)
{
	if (!oled_ok || !oled_awake)
		return;
	uint8_t buf[1 + OLED_W];
	for (int p = 0; p < OLED_H / 8; p++) {
		const uint8_t c[3] = { (uint8_t)(0xB0 | p), KD_RELAY ? 0x00 : 0x02, 0x10 };	// page p, the panel's first column
		oled_cmd(c, 3);
		buf[0] = 0x40;	// data follows
		const uint8_t *row = fb + p * 8 * OLED_W;
		for (int x = 0; x < OLED_W; x++) {
			uint8_t v = 0;
			for (int b = 0; b < 8; b++)
				if (row[b * OLED_W + x])
					v |= (uint8_t)(1u << b);
			buf[1 + x] = v;
		}
		i2c_master_transmit(oled, buf, sizeof(buf), 50);
	}
}

void hw_oled_on(bool on)
{
	if (!oled_ok)
		return;
	oled_awake = on;
	const uint8_t c[1] = { (uint8_t)(on ? 0xAF : 0xAE) };
	if (on)
		hw_oled_flush();	// what was drawn while it slept
	oled_cmd(c, 1);
}

void hw_oled_contrast(uint8_t level)
{
	if (!oled_ok)
		return;
	const uint8_t c[2] = { 0x81, level };
	oled_cmd(c, 2);
}

void hw_oled_flip(bool flip)
{
	if (!oled_ok)
		return;
	const uint8_t c[2] = { (uint8_t)(flip ? 0xA0 : 0xA1), (uint8_t)(flip ? 0xC0 : 0xC8) };
	oled_cmd(c, 2);
	hw_oled_flush();
}
