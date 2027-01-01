// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
//
// LilyGO T-Deck / T-Deck Plus (ESP32-S3, 16 MB flash, 8 MB PSRAM). Pins from LilyGO's published board definition:
// one SPI bus (SCK 40, MOSI 41, MISO 38) for the ST7789 (CS 12, DC 11), the microSD (CS 39) and the SX1262 (CS 9);
// I2C (SDA 18, SCL 8) for the keyboard's ESP32-C3 (0x55) and the touch panel; the trackball on 3 (up), 15 (down),
// 1 (left), 2 (right), 0 (press); peripheral power on 10; backlight on 42 (16-step pulse dimming); battery on 4
// through a halving divider; the speaker's MAX98357A on I2S (BCLK 7, WS 5, DATA 6); the microphone's ES7210 on the
// same I2C (0x40) and an I2S of its own (MCLK 48, LRCK 21, SCK 47, DATA 14); the Plus's GPS on UART (RX 44, TX 43).
// The console is on USB, so 43/44 are free.
#include "hw.h"
#include "hw_bus.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/spi_master.h"
#include "driver/i2c_master.h"
#include "driver/uart.h"
#include "driver/i2s_std.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdspi_host.h"
#include "cardkind.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_sleep.h"
#include "rom/ets_sys.h"

static const char *TAG = "hw";

#define PIN_POWER	10
#define PIN_SCK		40
#define PIN_MOSI	41
#define PIN_MISO	38
#define PIN_LCD_CS	12
#define PIN_LCD_DC	11
#define PIN_LCD_BL	42
#define PIN_SD_CS	39
#define PIN_SDA		18
#define PIN_SCL		8
#define PIN_TB_UP	3
#define PIN_TB_DOWN	15
#define PIN_TB_LEFT	1
#define PIN_TB_RIGHT	2
#define PIN_TB_PRESS	0
#define PIN_BAT		4	// ADC1 channel 3
#define PIN_I2S_BCK	7
#define PIN_I2S_WS	5
#define PIN_I2S_DOUT	6
#define PIN_GPS_RX	44
#define PIN_GPS_TX	43
#define PIN_MIC_MCLK	48
#define PIN_MIC_WS	21
#define PIN_MIC_BCK	47
#define PIN_MIC_DIN	14
#define KB_ADDR		0x55
#define PIN_TOUCH_INT	16

spi_host_device_t hw_spi_host = SPI2_HOST;
static spi_device_handle_t lcd;
static uint16_t *fb;
static uint16_t *dma_buf;
#define DMA_LINES 20
static i2c_master_bus_handle_t i2c_bus;
static i2c_master_dev_handle_t kb_dev;
static bool kb_ok;
static i2c_master_dev_handle_t touch_dev;
static bool touch_ok;
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t adc_cal;
static i2s_chan_handle_t i2s_tx, i2s_rx;
static i2c_master_dev_handle_t mic_dev;
static bool mic_ok, mic_on;
static bool sd_ok, flash_ok;
static volatile bool sd_late;		// a card was put in since the start
static const char *volatile sd_why = "none in it";
static sdmmc_card_t *sd_card;
static bool gps_ok;
static const char *gps_name = "";
static SemaphoreHandle_t app_mutex;
static QueueHandle_t keyq;
static nvs_handle_t nvs;

uint32_t hw_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
uint32_t hw_rand(void) { return esp_random(); }
uint64_t hw_chip_id(void)
{
	uint8_t m[8] = { 0 };
	esp_efuse_mac_get_default(m);
	uint64_t v = 0;
	for (int i = 0; i < 6; i++)
		v = v << 8 | m[i];
	return v;
}
void hw_delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1)); }
void app_lock(void) { xSemaphoreTakeRecursive(app_mutex, portMAX_DELAY); }
void app_unlock(void) { xSemaphoreGiveRecursive(app_mutex); }

// ---- Display ------------------------------------------------------------------------------------------------------
static void IRAM_ATTR lcd_pre(spi_transaction_t *t)
{
	gpio_set_level(PIN_LCD_DC, (int)(intptr_t)t->user);
}

static void lcd_cmd(uint8_t c, const uint8_t *d, int n)
{
#if CONFIG_KD_EMULATOR		// (nothing is on its wires there, and what is sent on them never ends: host/emulator.py)
	return;
#endif
	spi_transaction_t t = { .length = 8, .tx_buffer = &c, .user = (void *)0 };
	spi_device_polling_transmit(lcd, &t);
	if (n) {
		spi_transaction_t u = { .length = 8 * n, .tx_buffer = d, .user = (void *)1 };
		spi_device_polling_transmit(lcd, &u);
	}
}

static void lcd_init(void)
{
	spi_device_interface_config_t dev = {
		.clock_speed_hz = 40 * 1000 * 1000, .mode = 0, .spics_io_num = PIN_LCD_CS, .queue_size = 4,
		.pre_cb = lcd_pre,
	};
	ESP_ERROR_CHECK(spi_bus_add_device(hw_spi_host, &dev, &lcd));
	gpio_set_direction(PIN_LCD_DC, GPIO_MODE_OUTPUT);
	lcd_cmd(0x01, NULL, 0);		// software reset
	hw_delay_ms(120);
	lcd_cmd(0x11, NULL, 0);		// sleep out
	hw_delay_ms(120);
	static const uint8_t colmod[] = { 0x55 }, madctl[] = { 0x60 };	// 16 bit; landscape (MX | MV), RGB
	lcd_cmd(0x3A, colmod, 1);
	lcd_cmd(0x36, madctl, 1);
	static const uint8_t b2[] = { 0x0C, 0x0C, 0x00, 0x33, 0x33 }, b7[] = { 0x75 }, bb[] = { 0x1A }, c0[] = { 0x2C },
			     c2[] = { 0x01 }, c3[] = { 0x13 }, c4[] = { 0x20 }, c6[] = { 0x0F }, d0[] = { 0xA4, 0xA1 },
			     e0[] = { 0xD0, 0x0D, 0x14, 0x0D, 0x0D, 0x09, 0x38, 0x44, 0x4E, 0x3A, 0x17, 0x18, 0x2F, 0x30 },
			     e1[] = { 0xD0, 0x09, 0x0F, 0x08, 0x07, 0x14, 0x37, 0x44, 0x4D, 0x38, 0x15, 0x16, 0x2C, 0x3E };
	lcd_cmd(0xB2, b2, 5);
	lcd_cmd(0xB7, b7, 1);
	lcd_cmd(0xBB, bb, 1);
	lcd_cmd(0xC0, c0, 1);
	lcd_cmd(0xC2, c2, 1);
	lcd_cmd(0xC3, c3, 1);
	lcd_cmd(0xC4, c4, 1);
	lcd_cmd(0xC6, c6, 1);
	lcd_cmd(0xD0, d0, 2);
	lcd_cmd(0xE0, e0, 14);
	lcd_cmd(0xE1, e1, 14);
	lcd_cmd(0x21, NULL, 0);		// inversion on (this panel's colors need it)
	lcd_cmd(0x29, NULL, 0);		// display on
	fb = heap_caps_malloc(LCD_W * LCD_H * 2, MALLOC_CAP_SPIRAM);
	dma_buf = heap_caps_malloc(LCD_W * DMA_LINES * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
	memset(fb, 0, LCD_W * LCD_H * 2);
}

uint16_t *hw_fb(void) { return fb; }

// ---- Its light, the keyboard's, and both of them out ----
static uint8_t light, keys_light;	// as they were set last
static volatile bool screen_on = true;
static bool screen_new;			// it is on again, and dark until there is a picture on it

static void set_light(uint8_t value)
{
	// The backlight driver counts pulses: 16 steps, each falling edge one step dimmer (LilyGO's sequence)
	static uint8_t level;
	const uint8_t steps = 16;
	if (value > steps)
		value = steps;
	if (value == 0) {
		gpio_set_level(PIN_LCD_BL, 0);
		hw_delay_ms(3);
		level = 0;
		return;
	}
	if (level == 0) {
		gpio_set_level(PIN_LCD_BL, 1);
		level = steps;
		ets_delay_us(30);
	}
	int from = steps - level, to = steps - value;
	int num = (steps + to - from) % steps;
	for (int i = 0; i < num; i++) {
		gpio_set_level(PIN_LCD_BL, 0);
		gpio_set_level(PIN_LCD_BL, 1);
	}
	level = value;
}

static void set_keys_light(uint8_t level)
{
	if (!kb_ok)
		return;
	uint8_t c[2] = { 0x01, level };
	i2c_master_transmit(kb_dev, c, 2, 20);
}

void hw_backlight(uint8_t value)
{
	light = value;
	if (screen_on && !screen_new)
		set_light(light);
}

void hw_kb_light(uint8_t level)
{
	keys_light = level;
	if (screen_on && !screen_new)
		set_keys_light(keys_light);
}

void hw_screen_on(bool on)
{
	static uint32_t slept;
	if (on == screen_on)
		return;
	screen_on = on;
	if (!on) {
		set_light(0);
		if (keys_light)
			set_keys_light(0);
		lcd_cmd(0x28, NULL, 0);		// display off
		lcd_cmd(0x10, NULL, 0);		// sleep in: it keeps its picture and its settings
		slept = hw_ms();
	} else {
		const uint32_t ago = hw_ms() - slept;
		if (ago < 120)			// (the panel wants that long between the one and the other)
			hw_delay_ms(120 - ago);
		lcd_cmd(0x11, NULL, 0);		// sleep out
		hw_delay_ms(20);		// (5 ms before it takes anything else)
		screen_new = true;
	}
}

void hw_flush(void)
{
	static const uint8_t ca[] = { 0, 0, (LCD_W - 1) >> 8, (LCD_W - 1) & 0xFF };
	static const uint8_t ra[] = { 0, 0, (LCD_H - 1) >> 8, (LCD_H - 1) & 0xFF };
	lcd_cmd(0x2A, ca, 4);
	lcd_cmd(0x2B, ra, 4);
	lcd_cmd(0x2C, NULL, 0);
	for (int y = 0; !CONFIG_KD_EMULATOR && y < LCD_H; y += DMA_LINES) {
		int lines = LCD_H - y < DMA_LINES ? LCD_H - y : DMA_LINES;
		const uint16_t *s = fb + y * LCD_W;
		for (int i = 0; i < lines * LCD_W; i++)
			dma_buf[i] = (uint16_t)((s[i] >> 8) | (s[i] << 8));	// the panel takes big-endian
		spi_transaction_t t = { .length = (size_t)lines * LCD_W * 16, .tx_buffer = dma_buf, .user = (void *)1 };
		spi_device_polling_transmit(lcd, &t);	// a chunk at a time: the radio and SD card get the bus between
	}
	if (screen_new && screen_on) {
		screen_new = false;
		lcd_cmd(0x29, NULL, 0);		// display on
		set_light(light);
		if (keys_light)
			set_keys_light(keys_light);
	}
}

// ---- Keyboard and trackball ---------------------------------------------------------------------------------------
static volatile int tb_count[4];
static volatile bool tb_spent;		// the ball is held down since the screen was out: that puts it on, and is no Morse and no talking
static void IRAM_ATTR tb_isr(void *arg)
{
	tb_count[(int)(intptr_t)arg]++;
}

// ---- Touch screen --------------------------------------------------------------------------------------------------
// A GT911 on the keyboard's two wires, on those T-Decks that have one. Its axes are the panel's own, which lies on its side here:
// x is its y, and y counts down its x from 240 (as LilyGO's examples/Touchpad has it). It is looked at every 15 ms, and says
// whether there is anything new; what has been read it is told
static QueueHandle_t touchq;		// what the finger did, for the screens
static bool touch_on;			// there is one

static void touch_say(bool on, int x, int y, uint32_t now)
{
	const hw_touch_t t = { .ms = now, .x = (int16_t)x, .y = (int16_t)y, .on = on };
	if (on != touch_on || uxQueueSpacesAvailable(touchq) > 4)	// (room is kept for one that comes or goes: moves can be left out)
		xQueueSend(touchq, &t, 0);
	touch_on = on;
}

static bool touch_reg(uint16_t reg, uint8_t *b, size_t n)
{
	const uint8_t r[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
	return i2c_master_transmit_receive(touch_dev, r, 2, b, n, 20) == ESP_OK;
}

static void touch_init(void)
{
	static const uint8_t at[] = { 0x5D, 0x14 };	// one or the other, by how its interrupt line stood as it got its power
	gpio_config_t in = { .pin_bit_mask = 1ULL << PIN_TOUCH_INT, .mode = GPIO_MODE_INPUT };
	gpio_config(&in);
	for (unsigned i = 0; i < sizeof(at) && !touch_ok; i++) {
		uint8_t id[4] = { 0 };
		i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = at[i], .scl_speed_hz = 100000 };
		if (i2c_master_probe(i2c_bus, at[i], 50) != ESP_OK || i2c_master_bus_add_device(i2c_bus, &dc, &touch_dev) != ESP_OK)
			continue;
		touch_ok = touch_reg(0x8140, id, 4) && id[0] == '9';	// "911"
		if (!touch_ok)
			i2c_master_bus_rm_device(touch_dev);
	}
	touchq = xQueueCreate(24, sizeof(hw_touch_t));
	touch_ok = touch_ok && touchq;
	ESP_LOGI(TAG, "touch screen: %s", touch_ok ? "found" : "none");
}

static void touch_look(uint32_t now)
{
	static uint32_t last;
	static const uint8_t done[3] = { 0x81, 0x4E, 0 };
	uint8_t st = 0, p[5];		// (a finger: its number, then x and y, the low byte first)
	if (!touch_ok || !touch_reg(0x814E, &st, 1))
		return;
	if (!(st & 0x80)) {		// nothing new. While there is a finger it says so many times a second
		if (touch_on && now - last > 1500)	// (that it went was missed)
			touch_say(false, 0, 0, now);
		return;
	}
	if ((st & 15) && (st & 15) <= 5 && touch_reg(0x814F, p, sizeof(p))) {
		int x = p[3] | p[4] << 8, y = LCD_H - (p[1] | p[2] << 8);
		x = x >= LCD_W ? LCD_W - 1 : x;
		y = y < 0 ? 0 : y >= LCD_H ? LCD_H - 1 : y;
		touch_say(true, x, y, now);
	} else if (touch_on) {
		touch_say(false, 0, 0, now);
	}
	last = now;
	i2c_master_transmit(touch_dev, done, sizeof(done), 20);
}

bool hw_touch_there(void) { return touch_ok; }
bool hw_touch(hw_touch_t *t) { return touch_ok && xQueueReceive(touchq, t, 0) == pdTRUE; }

// ---- The ball ----
// Each of its four ways has a pin of its own, which changes with every step that it is rolled that way: some ten for a stroke of the
// thumb. A screen that moves with it gets the steps as they are (hw_roll); for the rest two of them are one K_UP and so on. While it
// is pressed it is no roll: a press moves it a little
#define HALF_MS 1500			// one step by itself is forgotten after that: it was a press's, or a bump
static QueueHandle_t rollq;
static volatile bool roll_on;

static void ball(bool pressed, uint32_t now)
{
	static const int way[4] = { K_UP, K_DOWN, K_LEFT, K_RIGHT };
	static int last[4], half[4];
	static uint32_t half_ms[4];
	hw_roll_t r = { .ms = now };
	for (int i = 0; i < 4; i++) {
		const int c = tb_count[i], n = c - last[i];
		last[i] = c;
		if (half[i] && (pressed || roll_on || now - half_ms[i] > HALF_MS))
			half[i] = 0;
		if (!n || pressed)
			continue;
		if (roll_on) {
			*(i < 2 ? &r.dy : &r.dx) += (int8_t)(i & 1 ? n : -n);
			continue;
		}
		half_ms[i] = now;
		half[i ^ 1] = 0;
		for (half[i] += n; half[i] >= 2; half[i] -= 2)
			xQueueSend(keyq, &way[i], 0);
	}
	if (r.dx || r.dy)
		xQueueSend(rollq, &r, 0);
}

void hw_roll_on(bool on)
{
	if (on == roll_on)
		return;
	xQueueReset(rollq);
	roll_on = on;
}
bool hw_roll(hw_roll_t *r) { return xQueueReceive(rollq, r, 0) == pdTRUE; }

static void input_task(void *arg)
{
	(void)arg;
	uint32_t press_t = 0;
	bool pressed = false, long_sent = false;
	for (;;) {
		bool p = !CONFIG_KD_EMULATOR && gpio_get_level(PIN_TB_PRESS) == 0;
		uint32_t now = hw_ms();
		ball(p || pressed, now);
#if CONFIG_KD_EMULATOR		// its keys are what is typed at its log
		int t = getchar();
		if (t != EOF) {
			t = t == '^' ? K_UP : t == '_' ? K_DOWN : t == '\n' ? K_OK : t;
			xQueueSend(keyq, &t, 0);
		}
#endif
		if (p && !pressed) {
			tb_spent = !screen_on;
			pressed = true;
			press_t = now;
			long_sent = false;
		} else if (p && pressed && !long_sent && now - press_t > 600) {
			int k = K_MENU;
			xQueueSend(keyq, &k, 0);
			long_sent = true;
		} else if (!p && pressed) {
			tb_spent = pressed = false;
			if (!long_sent && now - press_t > 20) {
				int k = K_OK;
				xQueueSend(keyq, &k, 0);
			}
		}
		if (kb_ok) {
			uint8_t ch = 0;
			if (i2c_master_receive(kb_dev, &ch, 1, 20) == ESP_OK && ch) {
				int k = ch;
				if (ch == '$')
					k = K_MENU;
				xQueueSend(keyq, &k, 0);
			}
		}
		touch_look(now);
		vTaskDelay(pdMS_TO_TICKS(15));
	}
}

int hw_key(void)
{
	int k;
	if (xQueueReceive(keyq, &k, 0) == pdTRUE)
		return k;
	return K_NONE;
}

// ---- Battery ------------------------------------------------------------------------------------------------------
int hw_battery_mv(void)
{
	int raw = 0, mv = 0, sum = 0;
	if (CONFIG_KD_EMULATOR)
		return 3910;
	for (int i = 0; i < 8; i++) {
		adc_oneshot_read(adc, ADC_CHANNEL_3, &raw);
		if (adc_cal)
			adc_cali_raw_to_voltage(adc_cal, raw, &mv);
		else
			mv = raw * 3300 / 4095;
		sum += mv;
	}
	return sum / 8 * 2;
}

int hw_battery_pct(void)
{
	int mv = hw_battery_mv();
	if (mv < 2500)
		return -1;	// no battery: running on USB
	// a LiPo's rest curve, roughly
	static const int pts[][2] = { { 3300, 0 }, { 3500, 5 }, { 3600, 10 }, { 3700, 30 }, { 3800, 50 }, { 3900, 65 },
				      { 4000, 80 }, { 4100, 92 }, { 4200, 100 } };
	if (mv <= pts[0][0])
		return 0;
	for (int i = 1; i < 9; i++)
		if (mv <= pts[i][0])
			return pts[i - 1][1] + (mv - pts[i - 1][0]) * (pts[i][1] - pts[i - 1][1]) / (pts[i][0] - pts[i - 1][0]);
	return 100;
}

// There is no switching its own supply off: everything beside the processor has no power then, and that sleeps, at some hundredths of a milliamp, until the ball is
// pressed. (The slide switch on the side takes the battery off it.) The two pins stay as they are set meanwhile
void hw_power_off(void)
{
	set_light(0);
	gpio_set_level(PIN_LCD_BL, 0);
	gpio_set_level(PIN_POWER, 0);
	gpio_hold_en(PIN_LCD_BL);
	gpio_hold_en(PIN_POWER);
	gpio_deep_sleep_hold_en();
	rtc_gpio_pullup_en(PIN_TB_PRESS);
	rtc_gpio_pulldown_dis(PIN_TB_PRESS);
	while (gpio_get_level(PIN_TB_PRESS) == 0)	// (it is being pressed: that isn't to wake it at once)
		hw_delay_ms(20);
	esp_sleep_enable_ext0_wakeup(PIN_TB_PRESS, 0);
	esp_deep_sleep_start();
}

// ---- Storage ------------------------------------------------------------------------------------------------------
bool hw_sd_ok(void) { return sd_ok; }
bool hw_sd_there(void) { return sd_ok || sd_late; }
const char *hw_sd_why(void) { return sd_why; }
const char *hw_sd_root(void) { return "/sd"; }
const char *hw_flash_root(void) { return flash_ok ? "/data" : NULL; }

uint64_t hw_sd_free(void)
{
	uint64_t total = 0, free_b = 0;
	if (!hw_sd_there() || esp_vfs_fat_info("/sd", &total, &free_b) != ESP_OK)
		return 0;
	return free_b;
}

// The card shares its wires with the screen and the radio, and nothing but the chip's own pull-up holds its data line while no card
// drives it (hw_init). Tried at the full speed first; one that doesn't take that is tried slower, down to the 0.8 MHz that LilyGO's own
// program runs it at
static const int sd_khz[] = { 20000, 10000, 4000, 800 };

static sdmmc_host_t sd_host(int khz, sdspi_device_config_t *slot)
{
	sdmmc_host_t host = SDSPI_HOST_DEFAULT();
	const sdspi_device_config_t s = SDSPI_DEVICE_CONFIG_DEFAULT();
	*slot = s;
	slot->gpio_cs = PIN_SD_CS;
	slot->host_id = hw_spi_host;
	host.slot = hw_spi_host;
	host.max_freq_khz = khz;
	return host;
}

static bool sd_reads(void)		// some of it, from one end to the other, at the speed that it was started at
{
	uint8_t *b = heap_caps_malloc(8 * 512, MALLOC_CAP_DMA);
	bool ok = b != NULL;
	for (uint32_t i = 0; ok && i < 8; i++)
		ok = sdmmc_read_sectors(sd_card, b, (uint32_t)sd_card->csd.capacity / 8 * i, 8) == ESP_OK;
	free(b);
	return ok;
}

static bool sd_sector(void *card, uint32_t sector, uint8_t *b)
{
	uint8_t *d = heap_caps_malloc(512, MALLOC_CAP_DMA);
	const bool ok = d && sdmmc_read_sectors(card, d, sector, 1) == ESP_OK;
	if (ok)
		memcpy(b, d, 512);
	free(d);
	return ok;
}

// One that answers and isn't taken as a card with files on it: what is it?
static const char *sd_look(void)
{
	sdspi_device_config_t slot;
	sdspi_dev_handle_t at;
	sdmmc_host_t host = sd_host(800, &slot);
	sdmmc_card_t *card = calloc(1, sizeof(*card));
	const char *what = "it can't be read";
	if (card && sdspi_host_init_device(&slot, &at) == ESP_OK) {
		host.slot = at;
		if (sdmmc_card_init(&host, card) == ESP_OK)
			what = card_kind(sd_sector, card, (uint32_t)card->csd.capacity);
		sdspi_host_remove_device(at);
	}
	free(card);
	return what;
}

static bool sd_mount(void)
{
	esp_err_t e = ESP_FAIL;
	for (unsigned i = 0; i < sizeof(sd_khz) / sizeof(sd_khz[0]); i++) {
		sdspi_device_config_t slot;
		const sdmmc_host_t host = sd_host(sd_khz[i], &slot);
		const esp_vfs_fat_sdmmc_mount_config_t mc = { .format_if_mount_failed = false, .max_files = 9, .allocation_unit_size = 16 * 1024 };
		e = esp_vfs_fat_sdspi_mount("/sd", &host, &slot, &mc, &sd_card);
		if (e == ESP_OK && !sd_reads()) {
			esp_vfs_fat_sdcard_unmount("/sd", sd_card);
			e = ESP_ERR_INVALID_CRC;
		}
		ESP_LOGI(TAG, "microSD at %d kHz: %s", sd_khz[i], e == ESP_OK ? "mounted" : esp_err_to_name(e));
		if (e == ESP_OK) {
			sd_why = "";
			return true;
		}
		if (i && e == ESP_ERR_TIMEOUT)	// nothing answers: there is no card (asked twice, as one may not be awake yet)
			break;
		hw_delay_ms(30);
	}
	sd_why = e == ESP_ERR_TIMEOUT ? "none in it" : sd_look();
	return false;
}

// None at the start: one that is put in is found within a few seconds, and its maps opened (app_main.c)
static void sd_task(void *arg)
{
	(void)arg;
	do
		hw_delay_ms(3000);
	while (!sd_mount());
	ESP_LOGI(TAG, "a card was put in (%u bytes of this stack never used)", (unsigned)uxTaskGetStackHighWaterMark(NULL));
	sd_late = true;
	vTaskDelete(NULL);
}

static void flash_mount(void)
{
	static wl_handle_t wl;
	esp_vfs_fat_mount_config_t mc = { .format_if_mount_failed = true, .max_files = 6,
					  .allocation_unit_size = 4096 };
	flash_ok = esp_vfs_fat_spiflash_mount_rw_wl("/data", "store", &mc, &wl) == ESP_OK;
}

bool hw_kv_get(const char *key, void *buf, size_t len)
{
	size_t n = len;
	return nvs_get_blob(nvs, key, buf, &n) == ESP_OK && n == len;
}

bool hw_kv_set(const char *key, const void *buf, size_t len)
{
	return nvs_set_blob(nvs, key, buf, len) == ESP_OK && nvs_commit(nvs) == ESP_OK;
}

// ---- GPS ----------------------------------------------------------------------------------------------------------
#define GPS_UART (CONFIG_KD_EMULATOR ? UART_NUM_2 : UART_NUM_1)	// (the emulator has its cable on the first of them: cable_usb.c)
bool hw_gps_present(void) { return gps_ok; }
const char *hw_gps_name(void) { return gps_name; }

int hw_gps_read(char *buf, int max)
{
	int n = uart_read_bytes(GPS_UART, buf, (uint32_t)max, 0);
	return n < 0 ? 0 : n;
}

void hw_gps_write(const char *s) { uart_write_bytes(GPS_UART, s, strlen(s)); }

static bool gps_sees_nmea(int baud)
{
	uart_set_baudrate(GPS_UART, (uint32_t)baud);
	uart_flush_input(GPS_UART);
	char b[256];
	uint32_t t0 = hw_ms();
	int dollars = 0;
	while (hw_ms() - t0 < 1500) {
		int n = uart_read_bytes(GPS_UART, b, sizeof(b), pdMS_TO_TICKS(100));
		for (int i = 0; i < n; i++)
			if (b[i] == '$' && i + 2 < n && b[i + 1] == 'G')
				dollars++;
		if (dollars >= 2)
			return true;
	}
	return false;
}

static void gps_init(void)
{
	uart_config_t c = { .baud_rate = 38400, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
			    .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT };
	uart_driver_install(GPS_UART, 4096, 0, 0, NULL, 0);
	uart_param_config(GPS_UART, &c);
	uart_set_pin(GPS_UART, PIN_GPS_TX, PIN_GPS_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
	// The Plus has shipped with a u-blox M10 (38400) and a Quectel L76K (9600)
	static const int bauds[] = { 38400, 9600, 115200 };
	static const char *const names[] = { "u-blox M10, 38400 baud", "L76K, 9600 baud", "115200 baud" };
	for (unsigned i = 0; i < 3 && !gps_ok; i++) {
		gps_ok = gps_sees_nmea(bauds[i]);
		gps_name = gps_ok ? names[i] : "";
	}
	ESP_LOGI(TAG, "GPS: %s", gps_ok ? "found" : "none");
}

// ---- Speaker ------------------------------------------------------------------------------------------------------
// One I2S channel for the beeps and for speech (voice.c), 16 kHz. Whoever sounds has spk_mutex; a beep that finds it
// taken isn't sounded. The driver sends the buffers of a ring round and round, and zeros where nothing new was
// written: what is written last is on its way out for up to one turn of the ring, so the channel is left on that
// long before it is turned off.
#define SPK_RATE	16000
#define SPK_BUF_FRAMES	480
#define SPK_BUFS	6
#define SPK_RING_MS	(SPK_BUF_FRAMES * SPK_BUFS * 1000 / SPK_RATE)
static QueueHandle_t beepq;
static SemaphoreHandle_t spk_mutex;
typedef struct {
	int hz, ms;
} beep_t;

static void spk_off(void)
{
	vTaskDelay(pdMS_TO_TICKS(SPK_RING_MS + 20));
	i2s_channel_disable(i2s_tx);
	xSemaphoreGive(spk_mutex);
}

static void beep_task(void *arg)
{
	(void)arg;
	static int16_t buf[2 * 256];
	beep_t b;
	for (;;) {
		if (xQueueReceive(beepq, &b, portMAX_DELAY) != pdTRUE)
			continue;
		if (xSemaphoreTake(spk_mutex, 0) != pdTRUE)
			continue;	// speech is playing: no beep over it
		i2s_channel_enable(i2s_tx);
		int total = SPK_RATE * b.ms / 1000;
		float ph = 0, step = 2 * (float)M_PI * (float)b.hz / (float)SPK_RATE;
		for (int done = 0; done < total;) {
			int n = total - done < 256 ? total - done : 256;
			for (int i = 0; i < n; i++) {
				int env = done + i < 160 ? (done + i) * 100 / 160 : (total - done - i < 160 ? (total - done - i) * 100 / 160 : 100);
				int16_t v = (int16_t)(sinf(ph) * 6000.0f * (float)env / 100.0f);
				ph += step;
				buf[2 * i] = v;
				buf[2 * i + 1] = v;
			}
			size_t w;
			i2s_channel_write(i2s_tx, buf, (size_t)n * 4, &w, portMAX_DELAY);
			done += n;
		}
		spk_off();
	}
}

bool hw_cw_key(void) { return gpio_get_level(PIN_TB_PRESS) == 0 && screen_on && !tb_spent; }

void hw_beep(int hz, int ms)
{
	if (!beepq)
		return;
	beep_t b = { hz, ms };
	xQueueSend(beepq, &b, 0);
}

bool hw_spk_begin(void)
{
	// a beep that is sounding ends first
	if (!beepq || xSemaphoreTake(spk_mutex, pdMS_TO_TICKS(600)) != pdTRUE)
		return false;
	if (i2s_channel_enable(i2s_tx) != ESP_OK) {
		xSemaphoreGive(spk_mutex);
		return false;
	}
	return true;
}

int hw_spk_write(const int16_t *pcm, int n, uint32_t timeout_ms)
{
	// the one channel of speech on both of the amplifier's; a write that the ring has no room for ends early
	int16_t two[2 * 160];
	int done = 0;
	while (done < n) {
		int k = n - done < 160 ? n - done : 160;
		for (int i = 0; i < k; i++)
			two[2 * i] = two[2 * i + 1] = pcm[done + i];
		size_t w = 0;
		esp_err_t e = i2s_channel_write(i2s_tx, two, (size_t)k * 4, &w, timeout_ms);
		done += (int)(w / 4);
		if (e != ESP_OK || w < (size_t)k * 4)
			break;
	}
	return done;
}

void hw_spk_end(void) { spk_off(); }

static void speaker_init(void)
{
	i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
	cc.dma_desc_num = SPK_BUFS;
	cc.dma_frame_num = SPK_BUF_FRAMES;
	cc.auto_clear_after_cb = true;	// silence, not the last buffers again, when nothing new was written
	if (i2s_new_channel(&cc, &i2s_tx, NULL) != ESP_OK)
		return;
	i2s_std_config_t sc = {
		.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SPK_RATE),
		.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
		.gpio_cfg = { .mclk = I2S_GPIO_UNUSED, .bclk = PIN_I2S_BCK, .ws = PIN_I2S_WS, .dout = PIN_I2S_DOUT,
			      .din = I2S_GPIO_UNUSED },
	};
	if (i2s_channel_init_std_mode(i2s_tx, &sc) != ESP_OK)
		return;
	spk_mutex = xSemaphoreCreateMutex();
	beepq = xQueueCreate(4, sizeof(beep_t));
	xTaskCreate(beep_task, "beep", 3072, NULL, 3, NULL);
}

// ---- Microphone ---------------------------------------------------------------------------------------------------
// Everest's ES7210 converter (I2C 0x40), clocked by an I2S of its own: this end makes the clocks (MCLK 4.096 MHz,
// 16 kHz, 16 bits) and the converter follows. It is set up each time it is turned on and powered down in between.
// The register values are the ones Espressif's drivers for this chip write for these clocks, and the ones LilyGO's
// own test of the board leaves in it.
//
// The converter has four inputs and two data lines out: inputs 1 and 2 as the left and right of one I2S stream,
// 3 and 4 of the other. LilyGO's schematic has a microphone on every input and joins both lines to the one pin
// here through a resistor each, and doesn't say which resistor a board has. So all four inputs are turned on, at
// one gain, as LilyGO's own code does: whichever line is wired, its two inputs are what comes, and voice.c takes
// the louder. (With only inputs 1 and 2 on, boards are reported to give silence.)
//
// The master clock runs from start-up on, into a converter that is powered down: Espressif's own example sets the
// chip up with the clock already there, and it is the same order here. Its harmonics nearest the radio's band are
// at 430.080 and 434.176 MHz, 1.5 MHz or more from anything this radio listens to.
#define MIC_ADDR	0x40
#define MIC_RATE	16000

static bool mic_reg(uint8_t reg, uint8_t value)
{
	uint8_t c[2] = { reg, value };
	return i2c_master_transmit(mic_dev, c, 2, 50) == ESP_OK;
}

static bool mic_regs(const uint8_t (*t)[2], int n)
{
	bool ok = true;
	for (int i = 0; i < n; i++)
		ok = mic_reg(t[i][0], t[i][1]) && ok;
	return ok;
}

static bool mic_power_down(void)
{
	static const uint8_t down[][2] = {
		{ 0x47, 0xFF }, { 0x48, 0xFF }, { 0x49, 0xFF }, { 0x4A, 0xFF },	// each input's amplifier and converter off
		{ 0x4B, 0xFF }, { 0x4C, 0xFF },					// the microphones' bias and the two pairs off
		{ 0x01, 0x7F },							// every clock off
		{ 0x06, 0x07 },							// the chip powered down
	};
	return mic_regs(down, (int)(sizeof(down) / sizeof(down[0])));
}

bool hw_mic_present(void) { return mic_ok; }

bool hw_mic_start(uint8_t gain)
{
	if (!mic_ok || mic_on)
		return false;
	if (gain > 14)
		gain = 14;
	if (!mic_reg(0x00, 0xFF))	// everything back to how the chip starts
		return false;
	vTaskDelay(pdMS_TO_TICKS(2));
	const uint8_t g = (uint8_t)(0x10 | gain);	// an input's amplifier on, and its gain
	const uint8_t up[][2] = {
		{ 0x00, 0x41 },			// out of reset
		{ 0x01, 0x1F },			// the converters' clocks held off while it is set up
		{ 0x09, 0x30 }, { 0x0A, 0x30 },	// how long its start-up states last
		// its high-pass filters, as Espressif's driver sets them: at this gain an input's own offset would
		// otherwise take up most of the range (as real boards are reported to show)
		{ 0x23, 0x2A }, { 0x22, 0x0A }, { 0x21, 0x2A }, { 0x20, 0x0A },
		{ 0x40, 0xC3 },			// the analog side for a 3.3 V supply
		{ 0x41, 0x70 }, { 0x42, 0x70 },	// the microphones' bias, 2.87 V
		{ 0x07, 0x20 },			// oversampling
		{ 0x02, 0xC1 },			// 4.096 MHz in, 16 kHz out: its clock doubler and DLL on, no division
		{ 0x04, 0x01 }, { 0x05, 0x00 },	// 256 clocks to a sample
		{ 0x11, 0x60 },			// 16 bits, I2S
		{ 0x12, 0x00 },			// inputs 1 and 2 on the first data line, 3 and 4 on the second: no TDM
		{ 0x43, g }, { 0x44, g }, { 0x45, g }, { 0x46, g },	// all four inputs alike
		{ 0x4B, 0x00 }, { 0x4C, 0x00 },	// bias and power for both pairs
		{ 0x01, 0x00 },			// every converter's clock on
		{ 0x06, 0x00 },			// power up
		{ 0x47, 0x00 }, { 0x48, 0x00 }, { 0x49, 0x00 }, { 0x4A, 0x00 },	// the four inputs on
	};
	if (!mic_regs(up, (int)(sizeof(up) / sizeof(up[0]))) || i2s_channel_enable(i2s_rx) != ESP_OK) {
		(void)mic_power_down();
		return false;
	}
	mic_on = true;
	return true;
}

int hw_mic_read(int16_t *pairs, int max, uint32_t timeout_ms)
{
	size_t got = 0;
	if (!mic_on || max <= 0)
		return 0;
	(void)i2s_channel_read(i2s_rx, pairs, (size_t)max * 4, &got, timeout_ms);	// what came in time is told in got
	return (int)(got / 4);
}

void hw_mic_stop(void)
{
	if (!mic_on)
		return;
	mic_on = false;
	i2s_channel_disable(i2s_rx);
	(void)mic_power_down();
}

static void mic_init(void)
{
	i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = MIC_ADDR, .scl_speed_hz = 100000 };
	if (i2c_bus == NULL || i2c_master_probe(i2c_bus, MIC_ADDR, 50) != ESP_OK ||
	    i2c_master_bus_add_device(i2c_bus, &dc, &mic_dev) != ESP_OK) {
		ESP_LOGI(TAG, "microphone: none");
		return;
	}
	i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
	cc.dma_frame_num = 480;	// 180 ms kept for a reader that is late
	i2s_std_config_t sc = {
		.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(MIC_RATE),	// MCLK is 256 times the sample rate
		.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
		.gpio_cfg = { .mclk = PIN_MIC_MCLK, .bclk = PIN_MIC_BCK, .ws = PIN_MIC_WS, .dout = I2S_GPIO_UNUSED,
			      .din = PIN_MIC_DIN },
	};
	// No pin is given for data out. (LilyGO's note that the trackball's press on pin 0 can't be used with the
	// microphone comes from an example of theirs that leaves that field at 0, which makes pin 0 the data out.)
	mic_ok = i2s_new_channel(&cc, NULL, &i2s_rx) == ESP_OK && i2s_channel_init_std_mode(i2s_rx, &sc) == ESP_OK &&
		 mic_power_down();
	ESP_LOGI(TAG, "microphone: %s", mic_ok ? "found" : "its converter answered, but it didn't set up");
}

// ---- Radio front end ----------------------------------------------------------------------------------------------
// The T-Deck's SX1262 module switches its own antenna on DIO2 and has no amplifier after it
void hw_rf_mode(int mode) { (void)mode; }
int8_t hw_rf_drive_dbm(int8_t out_dbm) { return out_dbm; }
int8_t hw_rf_min_dbm(void) { return -9; }
int8_t hw_rf_max_dbm(void) { return 22; }
bool hw_rf_tx_ok(void) { return true; }

// ---- Bring-up -----------------------------------------------------------------------------------------------------
void hw_init(void)
{
	app_mutex = xSemaphoreCreateRecursiveMutex();
	keyq = xQueueCreate(32, sizeof(int));
	rollq = xQueueCreate(32, sizeof(hw_roll_t));
	gpio_config_t out = { .pin_bit_mask = (1ULL << PIN_POWER) | (1ULL << PIN_LCD_BL), .mode = GPIO_MODE_OUTPUT };
	gpio_deep_sleep_hold_dis();	// (held since it was switched off: hw_power_off)
	gpio_hold_dis(PIN_LCD_BL);
	gpio_hold_dis(PIN_POWER);
	rtc_gpio_deinit(PIN_TB_PRESS);	// (the ball's press is an ordinary pin again)
	gpio_config(&out);
	gpio_set_level(PIN_POWER, 1);	// the display, radio, keyboard and SD card
	hw_delay_ms(100);
	// every chip select high before the bus starts
	gpio_config_t cs = { .pin_bit_mask = (1ULL << PIN_LCD_CS) | (1ULL << PIN_SD_CS) | (1ULL << 9), .mode = GPIO_MODE_OUTPUT };
	gpio_config(&cs);
	gpio_set_level(PIN_LCD_CS, 1);
	gpio_set_level(PIN_SD_CS, 1);
	gpio_set_level(9, 1);
	spi_bus_config_t bus = { .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCK,
				 .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LCD_W * DMA_LINES * 2 + 64 };
	ESP_ERROR_CHECK(spi_bus_initialize(hw_spi_host, &bus, SPI_DMA_CH_AUTO));
	gpio_set_pull_mode(PIN_MISO, GPIO_PULLUP_ONLY);	// (nothing on the board holds it: a card's first answers would be lost in what it picks up)
	lcd_init();
	hw_flush();
	hw_backlight(12);

	esp_err_t e = nvs_flash_init();
	if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		nvs_flash_erase();
		nvs_flash_init();
	}
	nvs_open("tdeck", NVS_READWRITE, &nvs);

	i2c_master_bus_config_t ic = { .i2c_port = I2C_NUM_0, .sda_io_num = PIN_SDA, .scl_io_num = PIN_SCL,
				       .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
				       .flags.enable_internal_pullup = true };
	if (i2c_new_master_bus(&ic, &i2c_bus) == ESP_OK) {
		i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = KB_ADDR,
					   .scl_speed_hz = 100000 };
		kb_ok = i2c_master_probe(i2c_bus, KB_ADDR, 50) == ESP_OK &&
			i2c_master_bus_add_device(i2c_bus, &dc, &kb_dev) == ESP_OK;
		if (!CONFIG_KD_EMULATOR)
			touch_init();
	}
	ESP_LOGI(TAG, "keyboard: %s", kb_ok ? "found" : "none");

	gpio_config_t tb = { .pin_bit_mask = (1ULL << PIN_TB_UP) | (1ULL << PIN_TB_DOWN) | (1ULL << PIN_TB_LEFT) |
					     (1ULL << PIN_TB_RIGHT),
			     .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE, .intr_type = GPIO_INTR_ANYEDGE };
	gpio_config(&tb);
	gpio_config_t pr = { .pin_bit_mask = 1ULL << PIN_TB_PRESS, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
	gpio_config(&pr);
	gpio_install_isr_service(0);
	gpio_isr_handler_add(PIN_TB_UP, tb_isr, (void *)0);
	gpio_isr_handler_add(PIN_TB_DOWN, tb_isr, (void *)1);
	gpio_isr_handler_add(PIN_TB_LEFT, tb_isr, (void *)2);
	gpio_isr_handler_add(PIN_TB_RIGHT, tb_isr, (void *)3);
	xTaskCreatePinnedToCore(input_task, "input", 3072, NULL, 6, NULL, 0);

#if !CONFIG_KD_EMULATOR
	adc_oneshot_unit_init_cfg_t ac = { .unit_id = ADC_UNIT_1 };
	adc_oneshot_new_unit(&ac, &adc);
	adc_oneshot_chan_cfg_t ch = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
	adc_oneshot_config_channel(adc, ADC_CHANNEL_3, &ch);
	adc_cali_curve_fitting_config_t cf = { .unit_id = ADC_UNIT_1, .chan = ADC_CHANNEL_3, .atten = ADC_ATTEN_DB_12,
					      .bitwidth = ADC_BITWIDTH_DEFAULT };
	if (adc_cali_create_scheme_curve_fitting(&cf, &adc_cal) != ESP_OK)
		adc_cal = NULL;
#endif

	if (!CONFIG_KD_EMULATOR) {
		sd_ok = sd_mount();
		if (!sd_ok)
			xTaskCreatePinnedToCore(sd_task, "card", 6144, NULL, 2, NULL, 0);
	}
	flash_mount();
	speaker_init();
	mic_init();
	gps_init();
}
