// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// LilyGO's keyboard board (T-Display-P4-Keyboard V1.x) on the T-Display P4: its wires, its light and its other radios. What
// it says and what that means is kbd.c's. It is looked for at the start and whenever it is pushed on.
//   SDA 46, SCL 45: an I/O expander at 0x20, the key chip at 0x34. Both of the P4's own I2C ports are taken, so these two
//     are worked by hand from the input task: a millisecond or two when a key is pressed, nothing while none is
//   48: the key chip's line. The board pulls it up, and the P4 down when there is no board
//   47: the keys' light
//   On the header beside them: a CC1101, an nRF24L01 and an ST25R3916 (their supply is on the expander), whose other
//     wires are the P4's own radio's: SCK 2, MOSI 3, MISO 4. Nothing here uses them
#include "hw_p4_priv.h"
#include "kbd.h"
#include "../hw_bus.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>

static const char *TAG = "keyboard";
#define PIN_SDA		46
#define PIN_SCL		45
#define PIN_LINE	48
#define PIN_LIGHT	47
#define PIN_CC1101	36		// that one is spoken to when this is low

static kb_board_t board;
static kbd_t keys;
static volatile bool there, quick;
static _Atomic int want_light, want_lamps;
static int light_is = -1, lamps_are = -1;

static void sda(bool up) { gpio_set_level(PIN_SDA, up); }
static void scl(bool up) { gpio_set_level(PIN_SCL, up); }
static bool sda_up(void) { return gpio_get_level(PIN_SDA) != 0; }
static bool scl_up(void) { return gpio_get_level(PIN_SCL) != 0; }
static bool line_up(void) { return gpio_get_level(PIN_LINE) != 0; }
static void wait_us(int us) { esp_rom_delay_us((uint32_t)us); }
static void wait_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
static const kb_wires_t wires = { sda, scl, sda_up, scl_up, line_up, wait_us, wait_ms };

// The CC1101 starts up awake: its 26 MHz crystal runs, and it puts a clock made of that on a pin that goes to the header,
// a hand's breadth from the P4's own receiver. So it lets go of that pin and goes to sleep, and sleeps for as long as
// nobody speaks to it. The other two start up asleep. (Slowly, so that it has time to wake up first when it was asleep
// already: a quarter of a millisecond before the first bit.)
static void others_sleep(void)
{
	static const uint8_t say[4][2] = { { 0x36 }, { 0x00, 0x2E }, { 0x02, 0x2E }, { 0x39 } };	// idle; two pins let go of; sleep
	static const uint8_t bits[4] = { 8, 16, 16, 8 };
	const spi_device_interface_config_t c = { .clock_speed_hz = 80000, .mode = 0, .spics_io_num = PIN_CC1101, .queue_size = 1,
						  .cs_ena_pretrans = 16, .flags = SPI_DEVICE_HALFDUPLEX };
	spi_device_handle_t d;
	if (spi_bus_add_device(hw_spi_host, &c, &d) != ESP_OK)
		return;
	for (int i = 0; i < 4; i++) {
		spi_transaction_t t = { .flags = SPI_TRANS_USE_TXDATA, .length = bits[i], .tx_data = { say[i][0], say[i][1] } };
		spi_device_polling_transmit(d, &t);
	}
	spi_bus_remove_device(d);	// (its pin is let go of: the board pulls it up)
}

static void light_init(void)
{
	static bool done;
	if (done)
		return;
	done = true;
	// (its driver wants 20 kHz or more)
	const ledc_timer_config_t t = { .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT, .timer_num = LEDC_TIMER_1,
					.freq_hz = 20000, .clk_cfg = LEDC_AUTO_CLK };
	const ledc_channel_config_t c = { .gpio_num = PIN_LIGHT, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_1,
					  .timer_sel = LEDC_TIMER_1, .duty = 0, .hpoint = 0 };
	if (ledc_timer_config(&t) != ESP_OK || ledc_channel_config(&c) != ESP_OK)
		ESP_LOGW(TAG, "its light has no timer");
}
static void light(int l)
{
	// half the time at the most, as LilyGO has it: 35 lights at all they can do are too much for the supply
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, (uint32_t)l * 512u / 255u);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
	light_is = l;
}

void p4_kb_poll(void)
{
	const uint32_t ms = hw_ms();
	switch (kb_poll(&board, &keys, ms)) {
	case KB_CAME:
		others_sleep();
		light_init();
		light_is = lamps_are = -1;
		there = true;
		ESP_LOGI(TAG, "on");
		break;
	case KB_WENT:
		there = false;
		light(0);
		ESP_LOGI(TAG, "off");
		break;
	default: break;
	}
	if (!there)
		return;
	kbd_held(&keys, ms);
	const int l = want_light, lamps = want_lamps | (keys.mods & KB_CAPS ? KB_LED_CAPS : 0);
	if (lamps != lamps_are && kb_leds(&board, lamps))
		lamps_are = lamps;
	if (l != light_is)
		light(l);
}

// Before the radio is started: its wires go to the board too, and the chips on that have no supply until it is found
void p4_kb_init(void)
{
	const gpio_config_t line = { .pin_bit_mask = 1ULL << PIN_LINE, .mode = GPIO_MODE_INPUT, .pull_down_en = GPIO_PULLDOWN_ENABLE };
	const gpio_config_t two = { .pin_bit_mask = 1ULL << PIN_SDA | 1ULL << PIN_SCL, .mode = GPIO_MODE_INPUT_OUTPUT_OD,
				    .pull_up_en = GPIO_PULLUP_ENABLE };
	gpio_set_level(PIN_SDA, 1);
	gpio_set_level(PIN_SCL, 1);
	gpio_config(&two);
	gpio_config(&line);
	kb_start(&board, &wires);
	p4_kb_poll();
}

bool p4_kb_quick(void) { return quick && there; }
bool p4_kb_on_header(void) { return there || line_up(); }
void p4_kb_report(char *t, size_t n, bool *ok)
{
	*ok = !board.odd;
	snprintf(t, n, "%s", there ? "TCA8418, LilyGO's keyboard board" : board.odd ? "A board is on, but its keys don't answer" :
		 "Not on");
}

bool hw_kb_there(void) { return there; }
bool hw_key_next(hw_key_t *k) { return kbd_next(&keys, k); }
int hw_kb_contacts(void) { return atomic_load_explicit(&keys.contacts, memory_order_relaxed); }
void hw_kb_quick(bool on) { quick = on; }
void hw_kb_light(uint8_t level) { want_light = level; }
void hw_kb_lamps(bool sending, bool news) { want_lamps = (sending ? KB_LED_TX : 0) | (news ? KB_LED_NEWS : 0); }
