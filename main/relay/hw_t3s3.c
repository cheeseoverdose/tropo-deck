// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// LilyGO T3-S3 with the SX1262 for 868/915 MHz (ESP32-S3FH4R2: 4 MB of flash and 2 MB of quad PSRAM inside the chip). Pins from LilyGO's own
// files for it (LilyGo-LoRa-Series: utilities.h, T3_S3_V1_2_SX1262), as Meshtastic's tlora_t3s3_v1 has them too; the same on V1.2 and V1.3:
//   SPI (SCK 5, MOSI 6, MISO 3): the SX1262 module alone (CS 7, radio.c)
//   the microSD on pins of its own (CS 13, SCK 14, MOSI 11, MISO 2): not used, and held high
//   I2C (SDA 18, SCL 17): the SSD1306 OLED at 0x3C
//   the battery on 1, through two resistors that halve it. There is no telling whether one is in, or whether it is charging: on USB with none
//   in, that reads what the charger puts out
//   BOOT to ground on 0, its one button beside RST; the green light on 37
// There is no GPS, and nothing on the board switches its supplies: it is off when its battery is out, or with the switch on that. So a tablet
// isn't offered to switch it off (cable.c)
#include "hw.h"
#include "hw_bus.h"
#include "sh1106.h"
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "nvs_flash.h"
#include "nvs.h"

static const char *TAG = "hw";

#define PIN_SCK		5
#define PIN_MOSI	6
#define PIN_MISO	3
#define PIN_LORA_CS	7
#define PIN_SD_CS	13
#define PIN_SDA		18
#define PIN_SCL		17
#define PIN_BTN		0
#define PIN_LED		37
#define BAT_CHANNEL	ADC_CHANNEL_0	// GPIO 1, on the first converter: the Wi-Fi has the second
#define BAT_TIMES_100	211		// its divider is 100 kohm and 100 kohm; Meshtastic found that it reads a little low, and so how much
#define LONG_MS		600		// a press this long is a hold

spi_host_device_t hw_spi_host = SPI2_HOST;
static SemaphoreHandle_t app_mutex;
static QueueHandle_t keyq;
static nvs_handle_t nvs;
static esp_timer_handle_t led_timer;
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t cali;
static bool flash_ok;
static volatile int bat_mv = -1;

uint32_t hw_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
uint32_t hw_rand(void) { return esp_random(); }
void hw_delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1)); }
void app_lock(void) { xSemaphoreTakeRecursive(app_mutex, portMAX_DELAY); }
void app_unlock(void) { xSemaphoreGiveRecursive(app_mutex); }

uint64_t hw_chip_id(void)
{
	uint8_t m[8] = { 0 };
	esp_efuse_mac_get_default(m);
	uint64_t v = 0;
	for (int i = 0; i < 6; i++)
		v = v << 8 | m[i];
	return v;
}

// ---- The battery ------------------------------------------------------------------------------------------------------------------------
static void battery_start(void)
{
	if (CONFIG_KD_EMULATOR)		// (it has no converter, and this would wait for one)
		return;
	const adc_oneshot_unit_init_cfg_t u = { .unit_id = ADC_UNIT_1 };
	const adc_oneshot_chan_cfg_t c = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
	const adc_cali_curve_fitting_config_t k = { .unit_id = ADC_UNIT_1, .chan = BAT_CHANNEL, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
	if (adc_oneshot_new_unit(&u, &adc) != ESP_OK || adc_oneshot_config_channel(adc, BAT_CHANNEL, &c) != ESP_OK)
		adc = NULL;
	if (adc_cali_create_scheme_curve_fitting(&k, &cali) != ESP_OK)
		cali = NULL;
}

static void battery_look(void)
{
	int sum = 0, n = 0;
	for (int i = 0; adc && i < 16; i++) {
		int raw, mv;
		if (adc_oneshot_read(adc, BAT_CHANNEL, &raw) != ESP_OK)
			continue;
		if (!cali || adc_cali_raw_to_voltage(cali, raw, &mv) != ESP_OK)
			mv = raw * 3100 / 4095;
		sum += mv;
		n++;
	}
	if (!n)
		return;
	const int mv = sum / n * BAT_TIMES_100 / 100;
	bat_mv = bat_mv < 0 ? mv : (bat_mv * 3 + mv) / 4;
}

int hw_battery_mv(void) { return bat_mv < 1000 ? 0 : bat_mv; }	// (none in it, and no USB either, on a bench: the pin floats)

int hw_battery_pct(void)		// by the voltage, one Li-ion cell under a light load, roughly
{
	static const int pts[][2] = { { 3300, 0 }, { 3500, 5 }, { 3600, 10 }, { 3700, 30 }, { 3800, 50 }, { 3900, 65 }, { 4000, 80 }, { 4100, 92 },
				      { 4180, 100 } };
	const int mv = hw_battery_mv();
	if (!mv)
		return -1;
	if (mv <= pts[0][0])
		return 0;
	for (int i = 1; i < 9; i++)
		if (mv <= pts[i][0])
			return pts[i - 1][1] + (mv - pts[i - 1][0]) * (pts[i][1] - pts[i - 1][1]) / (pts[i][0] - pts[i - 1][0]);
	return 100;
}

// ---- The button, and the battery every few seconds ------------------------------------------------------------------------------------------
static void input_task(void *arg)
{
	(void)arg;
	static const int next = K_NEXT, ok = K_OK;
	bool down = false, held = false;
	int same = 0;
	uint32_t t0 = 0, looked = hw_ms();
	for (;;) {
		const uint32_t now = hw_ms();
		// three readings 10 ms apart that agree change its state, so its bounce stays out
		const bool p = gpio_get_level(PIN_BTN) == 0;
		same = p != down ? same + 1 : 0;
		if (same >= 3) {
			same = 0;
			down = p;
			if (down) {
				t0 = now;
				held = false;
			} else if (!held) {
				xQueueSend(keyq, &next, 0);
			}
		}
		if (down && !held && now - t0 >= LONG_MS) {
			held = true;
			xQueueSend(keyq, &ok, 0);
		}
		if (now - looked >= 4000u) {
			looked = now;
			battery_look();
		}
		vTaskDelay(pdMS_TO_TICKS(10));
	}
}

int hw_key(void)
{
	int k;
	return xQueueReceive(keyq, &k, 0) == pdTRUE ? k : K_NONE;
}
bool hw_cw_key(void) { return false; }	// (it has no CW)

// ---- The light ----------------------------------------------------------------------------------------------------------------------------
void hw_led(bool on) { gpio_set_level(PIN_LED, on); }
static void led_off(void *arg) { (void)arg; hw_led(false); }

void hw_beep(int hz, int ms)
{
	(void)hz;
	if (!led_timer)
		return;
	hw_led(true);
	esp_timer_stop(led_timer);
	esp_timer_start_once(led_timer, (uint64_t)(ms > 0 ? ms : 60) * 1000u);
}

// ---- The radio's front end: the SX1262's own output, and its module's switch follows DIO2 by itself ---------------------------------------------
void hw_rf_mode(int mode) { (void)mode; }
int8_t hw_rf_drive_dbm(int8_t out_dbm) { return out_dbm; }
int8_t hw_rf_min_dbm(void) { return -9; }
int8_t hw_rf_max_dbm(void) { return 22; }
bool hw_rf_tx_ok(void) { return true; }
void hw_power_off(void) { hw_restart(); }

// ---- Storage ------------------------------------------------------------------------------------------------------------------------------
bool hw_sd_ok(void) { return false; }	// the slot is there, but nothing needs a card
const char *hw_sd_root(void) { return "/sd"; }
const char *hw_flash_root(void) { return flash_ok ? "/data" : NULL; }
uint64_t hw_sd_free(void) { return 0; }

static void flash_mount(void)
{
	static wl_handle_t wl;
	const esp_vfs_fat_mount_config_t mc = { .format_if_mount_failed = true, .max_files = 6, .allocation_unit_size = 4096 };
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

// ---- It has no GPS -----------------------------------------------------------------------------------------------------------------------------
bool hw_gps_present(void) { return false; }
int hw_gps_read(char *buf, int max) { (void)buf; (void)max; return 0; }
void hw_gps_write(const char *s) { (void)s; }
const char *hw_gps_name(void) { return ""; }

// ---- Bring-up -----------------------------------------------------------------------------------------------------------------------------------
void hw_init(void)
{
	app_mutex = xSemaphoreCreateRecursiveMutex();
	keyq = xQueueCreate(8, sizeof(int));
	const gpio_config_t out = { .pin_bit_mask = (1ULL << PIN_LORA_CS) | (1ULL << PIN_SD_CS) | (1ULL << PIN_LED), .mode = GPIO_MODE_OUTPUT };
	gpio_config(&out);
	gpio_set_level(PIN_LORA_CS, 1);
	gpio_set_level(PIN_SD_CS, 1);
	gpio_set_level(PIN_LED, 0);
	const gpio_config_t in = { .pin_bit_mask = 1ULL << PIN_BTN, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
	gpio_config(&in);
	gpio_install_isr_service(0);	// radio.c adds DIO1's

	const i2c_master_bus_config_t c = { .i2c_port = 0, .sda_io_num = PIN_SDA, .scl_io_num = PIN_SCL, .clk_source = I2C_CLK_SRC_DEFAULT,
					    .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true };
	i2c_master_bus_handle_t bus = NULL;
	if (i2c_new_master_bus(&c, &bus) == ESP_OK)
		sh1106_start(bus, 0x3C);

	const spi_bus_config_t b = { .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCK, .quadwp_io_num = -1, .quadhd_io_num = -1,
				     .max_transfer_sz = 512 };
	ESP_ERROR_CHECK(spi_bus_initialize(hw_spi_host, &b, SPI_DMA_CH_AUTO));

	if (nvs_flash_init() != ESP_OK) {	// full, a newer version's, or whatever another firmware left there
		nvs_flash_erase();
		nvs_flash_init();
	}
	nvs_open("relay", NVS_READWRITE, &nvs);
	flash_mount();
	battery_start();
	battery_look();
	const esp_timer_create_args_t la = { .callback = led_off, .name = "led" };
	esp_timer_create(&la, &led_timer);
	xTaskCreatePinnedToCore(input_task, "input", 3072, NULL, 6, NULL, 0);
	ESP_LOGI(TAG, "T3-S3: %d mV", hw_battery_mv());
}
