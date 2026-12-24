// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The LilyGO T-Display P4 (V1.0; TFT screen, SX1262 radio): an ESP32-P4 with 16 MB of flash and 32 MB of PSRAM.
// Pins, addresses and the order things are turned on in are the board's, as LilyGO publishes them (T-Display-P4 and
// its drivers on GitHub); the code is this project's own. This file has the I/O expander everything hangs off, the
// two I2C buses, the storage, the GPS, the battery, the clock, the motor, the radio's bus and the task that looks at
// the fingers; the rest is in hw_p4_lcd.c, _touch.c, _audio.c, _motion.c, _cam.c, _c6.c and _power.c.
//
//   I2C 1 (SDA 7, SCL 8): the expander 0x20, the touch panel 0x68, the battery gauge 0x55, the clock 0x51
//   I2C 2 (SDA 20, SCL 21): the sound chip 0x18, the motor's 0x58, the motion sensor and compass, the camera 0x36 and
//     its supplies 0x28
//   SPI 2 (SCK 2, MOSI 3, MISO 4): the radio alone (CS 24, BUSY 6; its reset and DIO1 are on the expander)
//   SDMMC slot 0 (CLK 43, CMD 44, D0-3 39-42): the microSD card. Slot 1 (18, 19, 14-17): the ESP32-C6
//   UART 1 (22, 23): the GPS, an L76K
#include "hw_p4_priv.h"
#include "../hw_bus.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

static const char *TAG = "hw";
#define PIN_BUTTON	35		// BOOT, on the side of the case: low when it is pressed
#define PIN_DOT		25		// the expansion header's pin 10, beside a ground: a hand key, or the dot paddle
#define PIN_DASH	32		// ... its pin 8, beside a ground: the dash paddle

spi_host_device_t hw_spi_host = SPI2_HOST;
i2c_master_bus_handle_t p4_i2c1, p4_i2c2;
void p4_motion_poll(void);

static SemaphoreHandle_t app_mutex;
uint32_t hw_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
uint32_t hw_rand(void) { return esp_random(); }
void hw_delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1)); }
void app_lock(void) { xSemaphoreTakeRecursive(app_mutex, portMAX_DELAY); }
void app_unlock(void) { xSemaphoreGiveRecursive(app_mutex); }

// ---- I2C ----------------------------------------------------------------------------------------------------------
i2c_master_dev_handle_t p4_i2c_add(i2c_master_bus_handle_t bus, uint8_t addr, uint32_t hz)
{
	if (!bus || i2c_master_probe(bus, addr, 50) != ESP_OK)
		return NULL;
	i2c_device_config_t c = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = hz };
	i2c_master_dev_handle_t d = NULL;
	return i2c_master_bus_add_device(bus, &c, &d) == ESP_OK ? d : NULL;
}

bool p4_reg_write(i2c_master_dev_handle_t d, uint8_t reg, uint8_t v)
{
	uint8_t b[2] = { reg, v };
	return d && i2c_master_transmit(d, b, 2, 50) == ESP_OK;
}

bool p4_reg_read(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *out, size_t n)
{
	return d && i2c_master_transmit_receive(d, &reg, 1, out, n, 50) == ESP_OK;
}

bool p4_regs(i2c_master_dev_handle_t d, const p4_regval_t *t, int n)
{
	for (int i = 0; i < n; i++)
		if (!p4_reg_write(d, t[i].reg, t[i].val))
			return false;
	return true;
}

static i2c_master_bus_handle_t bus_new(i2c_port_num_t port, int sda, int scl)
{
	i2c_master_bus_config_t c = { .i2c_port = port, .sda_io_num = sda, .scl_io_num = scl,
				     .clk_source = I2C_CLK_SRC_DEFAULT,
				      .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true };
	i2c_master_bus_handle_t b = NULL;
	if (i2c_new_master_bus(&c, &b) != ESP_OK)
		ESP_LOGE(TAG, "I2C %d didn't start", port);
	return b;
}

// ---- The I/O expander: an XL9535, two ports of eight ---------------------------------------------------------------
// Registers: 2 and 3 what the outputs are, 6 and 7 which pins are inputs (1). What the outputs are is kept here too, so
// one pin can be changed without reading the rest back
static i2c_master_dev_handle_t xl;
static uint8_t xl_out[2];
static SemaphoreHandle_t xl_mutex;

bool xl_set(int pin, bool high)
{
	int port = pin / 10, bit = pin % 10;
	if (!xl)
		return false;
	xSemaphoreTake(xl_mutex, portMAX_DELAY);
	xl_out[port] = (uint8_t)(high ? xl_out[port] | 1u << bit : xl_out[port] & ~(1u << bit));
	bool ok = p4_reg_write(xl, (uint8_t)(2 + port), xl_out[port]);
	xSemaphoreGive(xl_mutex);
	return ok;
}

static bool xl_init(void)
{
	xl_mutex = xSemaphoreCreateMutex();
	for (int i = 0; i < 5 && !xl; i++) {
		xl = p4_i2c_add(p4_i2c1, 0x20, 400000);
		if (!xl)
			vTaskDelay(pdMS_TO_TICKS(20));
	}
	if (!xl)
		return false;
	// Everything's first level is set before any pin becomes an output, so nothing twitches: the 3.3 V supply on (low),
	// the inside antenna, the USB's supply on, the GPS awake, the card's supply off for now (high), and every chip that
	// has a reset held in it
	xl_out[0] = 1u << XL_ANTENNA;
	xl_out[1] = 1u << (XL_USB_PHY - 10) | 1u << (XL_GPS_WAKE - 10) | 1u << (XL_SD_N - 10);
	const uint8_t in0 = 1u << XL_TOUCH_INT | 1u << XL_MOTION_INT;
	const uint8_t in1 = 1u << (XL_CLOCK_INT - 10) | 1u << (XL_C6_WAKE - 10) | 1u << (XL_RADIO_DIO1 - 10);
	return p4_reg_write(xl, 2, xl_out[0]) && p4_reg_write(xl, 3, xl_out[1]) && p4_reg_write(xl, 6, in0) &&
		p4_reg_write(xl, 7, in1);
}

void hw_antenna(bool external) { xl_set(XL_ANTENNA, !external); }
void hw_radio_reset(bool released) { xl_set(XL_RADIO_RST_N, released); }

// ---- The battery gauge: a BQ27220 ---------------------------------------------------------------------------------
static i2c_master_dev_handle_t gauge;
static volatile int bat_mv, bat_ma, bat_pct = -1, bat_full;
static int bat_fine;			// bat_pct as it is smoothed: 64ths

// How full a lithium cell is by its voltage at rest, for a gauge that was never told how big the battery is
static int pct_of(int mv)
{
	static const struct { int mv, pct; } t[] = { { 4170, 100 }, { 4060, 90 }, { 3980, 80 }, { 3910, 70 }, { 3850, 60 },
						    { 3800, 50 },
						     { 3765, 40 }, { 3735, 30 }, { 3690, 20 }, { 3610, 10 }, { 3480, 4 }, { 3300, 0 } };
	if (mv >= t[0].mv)
		return 100;
	for (unsigned i = 1; i < sizeof(t) / sizeof(t[0]); i++)
		if (mv >= t[i].mv)
			return t[i].pct + (mv - t[i].mv) * (t[i - 1].pct - t[i].pct) / (t[i - 1].mv - t[i].mv);
	return 0;
}

static int u16_at(uint8_t reg)
{
	uint8_t b[2];
	return p4_reg_read(gauge, reg, b, 2) ? b[0] | b[1] << 8 : -1;
}

static void battery_poll(void)
{
	int mv = u16_at(0x08), ma = u16_at(0x0C), soc = u16_at(0x2C);
	if (mv < 0 || ma < 0)
		return;
	ma = (int16_t)ma;
	bat_mv = mv;
	bat_ma = ma;
	// The chip counts what goes in and out against the size it was set for. Set for the 1000 mAh LilyGO puts in, its
	// count is right; at the 3000 it comes with (after the battery has been off), its voltage is the better guide
	if (soc >= 0 && soc <= 100 && bat_full >= 800 && bat_full <= 1200) {
		bat_fine = soc * 64;
	} else {
		int p = pct_of(mv - ma * 15 / 100) * 64;
		bat_fine = bat_pct < 0 ? p : bat_fine + (p - bat_fine) / 8;	// a load comes and goes: not the figure with it
	}
	bat_pct = (bat_fine + 32) / 64;
}
int hw_battery_mv(void) { return bat_mv; }
int hw_battery_pct(void) { return bat_pct; }
int hw_battery_ma(void) { return bat_ma; }

// ---- The clock chip: a PCF8563 ------------------------------------------------------------------------------------
static i2c_master_dev_handle_t rtc;
static bool rtc_set;

static int bcd(uint8_t b) { return (b >> 4) * 10 + (b & 15); }
static uint8_t to_bcd(int v) { return (uint8_t)(v / 10 << 4 | v % 10); }
static int days_2000(int y, int m, int d)	// from 2000-01-01, y from 2000
{
	static const uint16_t before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
	return y * 365 + (y + 3) / 4 + before[m - 1] + (m > 2 && y % 4 == 0) + d - 1;	// (2000 to 2099)
}

// The time files on the card are dated by: the card's own clock is New Zealand's
static void files_clock(uint32_t t)
{
	const struct timeval tv = { .tv_sec = (time_t)t + 946684800 };
	settimeofday(&tv, NULL);
}

bool hw_clock_get(uint32_t *t)
{
	uint8_t b[7];
	if (!p4_reg_read(rtc, 0x02, b, 7) || (b[0] & 0x80))	// it has been without power: its time means nothing
		return false;
	int s = bcd(b[0] & 0x7F), mi = bcd(b[1] & 0x7F), h = bcd(b[2] & 0x3F), d = bcd(b[3] & 0x3F), mo = bcd(b[5] & 0x1F),
		y = bcd(b[6]);
	if (s > 59 || mi > 59 || h > 23 || d < 1 || d > 31 || mo < 1 || mo > 12 || y < 26)
		return false;
	*t = (uint32_t)days_2000(y, mo, d) * 86400u + (uint32_t)(h * 3600 + mi * 60 + s);
	rtc_set = true;
	files_clock(*t);
	return true;
}

void hw_clock_set(uint32_t t)
{
	int days = (int)(t / 86400u), s = (int)(t % 86400u), y = 0, m = 1;
	while (days_2000(y + 1, 1, 1) <= days)
		y++;
	while (m < 12 && days_2000(y, m + 1, 1) <= days)
		m++;
	int d = days - days_2000(y, m, 1) + 1;
	uint8_t b[8] = { 0x02, to_bcd(s % 60), to_bcd(s / 60 % 60), to_bcd(s / 3600), to_bcd(d), (uint8_t)((days + 6) % 7),
			to_bcd(m), to_bcd(y) };
	files_clock(t);
	if (!rtc)
		return;
	p4_reg_write(rtc, 0x00, 0x00);		// running
	rtc_set = i2c_master_transmit(rtc, b, sizeof(b), 50) == ESP_OK;
}

// ---- The vibration motor: an AW86224 ------------------------------------------------------------------------------
static i2c_master_dev_handle_t motor;
static int buzz_ms;			// asked for; the input task does it, so nobody waits for the I2C

static bool motor_init(void)
{
	motor = p4_i2c_add(p4_i2c2, 0x58, 400000);
	// driven at the 235 Hz LilyGO's motor resonates at: hard for the first two waves, then at 1 V
	static const p4_regval_t t[] = { { 0x19, 0x66 }, { 0x1A, 0x47 }, { 0x1E, 0x1D } };
	return motor && p4_regs(motor, t, 3);
}

static void motor_run(int ms)
{
	int half = ms * 470 / 1000 - 4;		// half waves after those first ones
	if (!motor)
		return;
	const p4_regval_t t[] = { { 0x20, (uint8_t)(half < 1 ? 1 : half > 255 ? 255 : half) }, { 0x08, 0x06 },
				 { 0x09, 0x01 } };
	p4_regs(motor, t, 3);
}
void hw_buzz(int ms) { __atomic_store_n(&buzz_ms, ms, __ATOMIC_RELAXED); }

// ---- Storage ------------------------------------------------------------------------------------------------------
static sdmmc_card_t *card;
static bool sd_ok, flash_ok;
static int sd_khz;
static nvs_handle_t nvs;

bool hw_sd_ok(void) { return sd_ok; }
const char *hw_sd_root(void) { return "/sd"; }
const char *hw_flash_root(void) { return flash_ok ? "/data" : NULL; }

uint64_t hw_sd_free(void)		// counted once in a while: on a big card it takes a moment
{
	static uint64_t free_b;
	static uint32_t at;
	uint64_t total = 0;
	if (!sd_ok)
		return 0;
	if (!at || hw_ms() - at > 60000u) {
		at = ms_mark(hw_ms());
		if (esp_vfs_fat_info("/sd", &total, &free_b) != ESP_OK)
			free_b = 0;
	}
	return free_b;
}

static void sd_mount(void)
{
	static sd_pwr_ctrl_handle_t pwr;
	if (!pwr) {			// the card's lines run off the chip's regulator 4
		sd_pwr_ctrl_ldo_config_t lc = { .ldo_chan_id = 4 };
		if (sd_pwr_ctrl_new_on_chip_ldo(&lc, &pwr) != ESP_OK)
			pwr = NULL;
	}
	xl_set(XL_SD_N, true);		// off and on: a card left in the middle of something starts afresh
	vTaskDelay(pdMS_TO_TICKS(60));
	xl_set(XL_SD_N, false);
	vTaskDelay(pdMS_TO_TICKS(60));
	static const int khz[2] = { SDMMC_FREQ_HIGHSPEED, SDMMC_FREQ_DEFAULT };
	esp_err_t e = ESP_FAIL;
	for (int i = 0; i < 2 && e != ESP_OK; i++) {
		sdmmc_host_t host = SDMMC_HOST_DEFAULT();
		host.slot = SDMMC_HOST_SLOT_0;
		host.max_freq_khz = khz[i];
		host.pwr_ctrl_handle = pwr;
		sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
		slot.width = 4;
		slot.clk = 43;
		slot.cmd = 44;
		slot.d0 = 39;
		slot.d1 = 40;
		slot.d2 = 41;
		slot.d3 = 42;
		slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
		esp_vfs_fat_sdmmc_mount_config_t mc = { .format_if_mount_failed = false, .max_files = 18,
						       .allocation_unit_size = 16 * 1024 };
		e = esp_vfs_fat_sdmmc_mount("/sd", &host, &slot, &mc, &card);
		sd_khz = khz[i];
		if (e == ESP_ERR_NOT_FOUND || e == ESP_ERR_TIMEOUT)
			break;		// nothing in the slot: no use asking more slowly
	}
	sd_ok = e == ESP_OK;
	ESP_LOGI(TAG, "microSD: %s", sd_ok ? "mounted" : esp_err_to_name(e));
}

bool hw_sd_retry(void)
{
	if (!sd_ok)
		sd_mount();
	return sd_ok;
}

static void storage_init(void)
{
	esp_err_t e = nvs_flash_init();
	if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		nvs_flash_erase();
		nvs_flash_init();
	}
	nvs_open("tdp4", NVS_READWRITE, &nvs);
	static wl_handle_t wl;
	esp_vfs_fat_mount_config_t mc = { .format_if_mount_failed = true, .max_files = 6, .allocation_unit_size = 4096 };
	flash_ok = esp_vfs_fat_spiflash_mount_rw_wl("/data", "store", &mc, &wl) == ESP_OK;
	sd_mount();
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

// ---- The GPS: an L76K ---------------------------------------------------------------------------------------------
// It comes at 9600 baud with a fix a second, and LilyGO's own firmware can have left it at 115200 with five; and which
// of its two lines is which is only told by listening. So each way is listened to for its sentences, two and a half
// seconds a time, until one makes sense; only then is anything sent to it. The GPS task does this as it reads
#define GPS_UART UART_NUM_1
static const struct { int rx, tx, baud; } gps_ways[] = { { 23, 22, 9600 }, { 22, 23, 9600 }, { 23, 22, 115200 },
							{ 22, 23, 115200 },
							  { 23, 22, 38400 }, { 22, 23, 38400 } };
static int gps_way = -1, gps_tries;
static volatile bool gps_ok;
static uint32_t gps_since;
static char gps_line[96];
static unsigned gps_n;

static bool sentence(const char *s)	// "$GNRMC,...*5C" with its checksum right
{
	const char *star = strchr(s, '*');
	unsigned cs = 0, want = 0;
	if (s[0] != '$' || !star || sscanf(star + 1, "%2x", &want) != 1)
		return false;
	for (const char *p = s + 1; p < star; p++)
		cs ^= (uint8_t)*p;
	return cs == want && star - s > 6;
}

static void gps_try(int way)
{
	gps_way = way;
	gps_since = hw_ms();
	gps_n = 0;
	uart_set_baudrate(GPS_UART, (uint32_t)gps_ways[way].baud);
	uart_set_pin(GPS_UART, UART_PIN_NO_CHANGE, gps_ways[way].rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
	uart_flush_input(GPS_UART);
}

static void gps_init(void)
{
	uart_config_t c = { .baud_rate = 9600, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
			   .stop_bits = UART_STOP_BITS_1,
			    .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT };
	uart_driver_install(GPS_UART, 4096, 0, 0, NULL, 0);
	uart_param_config(GPS_UART, &c);
	gps_try(0);
}

bool hw_gps_present(void) { return true; }	// every one of these boards has it; the Hardware page says if it is heard

// Its WAKE_UP line low, the L76K sleeps and keeps its clock and what it knows of the satellites. One that hasn't been
// heard yet is left alone: it is still being listened for
static volatile bool gps_rests;
void hw_gps_rest(bool on)
{
	if (on == gps_rests || (on && !gps_ok))
		return;
	if (xl_set(XL_GPS_WAKE, !on))
		gps_rests = on;
}
bool hw_gps_resting(void) { return gps_rests; }

int hw_gps_read(char *buf, int max)
{
	int n = uart_read_bytes(GPS_UART, buf, (uint32_t)max, 0);
	if (n < 0)
		n = 0;
	if (gps_ok)
		return n;
	for (int i = 0; i < n; i++) {
		char ch = buf[i];
		if (ch == '$')
			gps_n = 0;
		if (ch == '\r' || ch == '\n') {
			gps_line[gps_n] = 0;
			if (gps_n > 6 && sentence(gps_line)) {
				gps_ok = true;
				uart_set_pin(GPS_UART, gps_ways[gps_way].tx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
				hw_gps_write("$PCAS02,1000*2E\r\n");	// a fix a second
				ESP_LOGI(TAG, "GPS: %d baud, heard on GPIO %d", gps_ways[gps_way].baud, gps_ways[gps_way].rx);
				return n;
			}
			gps_n = 0;
		} else if (gps_n < sizeof(gps_line) - 1) {
			gps_line[gps_n++] = ch;
		}
	}
	if (hw_ms() - gps_since > 2500u) {
		gps_tries++;
		gps_try((gps_way + 1) % (int)(sizeof(gps_ways) / sizeof(gps_ways[0])));
	}
	return 0;
}

void hw_gps_write(const char *s)
{
	if (gps_ok)
		uart_write_bytes(GPS_UART, s, strlen(s));
}

// ---- The radio's front end: the SX1262's own, and nothing after it --------------------------------------------------
void hw_rf_mode(int mode) { (void)mode; }
int8_t hw_rf_drive_dbm(int8_t out_dbm) { return out_dbm; }
int8_t hw_rf_min_dbm(void) { return -9; }
int8_t hw_rf_max_dbm(void) { return 22; }
bool hw_rf_tx_ok(void) { return true; }

void hw_paddles(bool *dot, bool *dash)
{
	*dot = gpio_get_level(PIN_DOT) == 0;
	*dash = gpio_get_level(PIN_DASH) == 0;
}

// ---- Fingers, the button, and what is looked at now and then ------------------------------------------------------
static int button;			// written there, taken here: each in one go
int hw_button(void) { return __atomic_exchange_n(&button, HW_BTN_NONE, __ATOMIC_RELAXED); }
int hw_key(void) { return K_NONE; }	// no keys: fingers (hw_touch_next)

static void input_task(void *arg)
{
	(void)arg;
	uint32_t down_ms = 0, motion_ms = 0, bat_at = 0, change_ms = 0, finger_ms = 0;
	bool held = false, was = false, settled = true;
	for (;;) {
		uint32_t now = hw_ms();
		p4_touch_poll();
		if (p4_touch_held())
			finger_ms = now;
		if (now - motion_ms >= 40u) {
			motion_ms = now;
			p4_motion_poll();
		}
		int buzz = __atomic_exchange_n(&buzz_ms, 0, __ATOMIC_RELAXED);
		if (buzz)
			motor_run(buzz);
		if (gauge && now - bat_at >= 3000u) {
			bat_at = now;
			battery_poll();
		}
		bool d = gpio_get_level(PIN_BUTTON) == 0;
		if (d != was) {
			was = d;
			change_ms = now;
			settled = false;
		} else if (!settled && now - change_ms >= 14u) {	// the same for that long: not a bounce
			settled = true;
			if (d && !down_ms) {
				down_ms = ms_mark(now);
				held = false;
			} else if (!d && down_ms) {
				if (!held)
					__atomic_store_n(&button, HW_BTN_PRESS, __ATOMIC_RELAXED);
				down_ms = 0;
			}
		}
		if (down_ms && !held && now - down_ms > 700u) {
			held = true;
			__atomic_store_n(&button, HW_BTN_LONG, __ATOMIC_RELAXED);
		}
		// often while a finger moves; without one half as often, which nobody can feel; less still with the screen off
		vTaskDelay(pdMS_TO_TICKS(p4_touch_asleep() ? 20 : now - finger_ms < 1000u ? 8 : 16));
	}
}

// ---- Starting it all up -------------------------------------------------------------------------------------------
// (Turning it off is the battery switch on the case: LilyGO warns that this board can wake from deep sleep into its
// download mode and stay there.)
static bool lcd_ok, touch_ok, audio_ok, motion_ok, motor_ok;

void hw_init(void)
{
	app_mutex = xSemaphoreCreateRecursiveMutex();
	setenv("TZ", "NZST-12NZDT,M9.5.0,M4.1.0/3", 1);
	tzset();
	gpio_config_t in = { .pin_bit_mask = 1ULL << PIN_BUTTON | 1ULL << PIN_DOT | 1ULL << PIN_DASH,
			    .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
	gpio_config(&in);
	p4_i2c1 = bus_new(I2C_NUM_0, 7, 8);
	p4_i2c2 = bus_new(I2C_NUM_1, 20, 21);
	if (!xl_init())
		ESP_LOGE(TAG, "the I/O expander doesn't answer: the screen and the radio stay in reset");
	vTaskDelay(pdMS_TO_TICKS(100));	// the 3.3 V supply is up
	(void)p4_cam_init();		// off, until it is wanted
	lcd_ok = p4_lcd_init();
	if (lcd_ok)
		p4_first_light();
	touch_ok = p4_touch_init();
	gauge = p4_i2c_add(p4_i2c1, 0x55, 100000);
	if (gauge) {
		bat_full = u16_at(0x3C);
		battery_poll();
	}
	rtc = p4_i2c_add(p4_i2c1, 0x51, 400000);
	storage_init();
	p4_power_init();
	audio_ok = p4_audio_init();
	motion_ok = p4_motion_init();
	motor_ok = motor_init();
	gps_init();
	spi_bus_config_t bus = { .sclk_io_num = 2, .mosi_io_num = 3, .miso_io_num = 4, .quadwp_io_num = -1,
				.quadhd_io_num = -1, .max_transfer_sz = 512 };
	if (spi_bus_initialize(hw_spi_host, &bus, SPI_DMA_CH_AUTO) != ESP_OK)
		ESP_LOGE(TAG, "the radio's SPI didn't start");
	xTaskCreatePinnedToCore(input_task, "input", 4096, NULL, 8, NULL, 0);
}

// ---- The Hardware page --------------------------------------------------------------------------------------------
extern bool radio_chip_ok(char *err, size_t n);	// radio.c
bool hw_report(int i, const char **name, char *t, size_t n, bool *ok)
{
	static const char *const names[HW_REPORT_N] = { "I/O expander", "Screen", "Touch", "Radio", "GPS", "Compass",
						       "Battery gauge", "Clock", "Sound", "Vibration", "Camera", "microSD card",
						       "Wi-Fi and Bluetooth", "Chip and memory" };
	if (i < 0 || i >= HW_REPORT_N)
		return false;
	*name = names[i];
	*ok = true;
	switch (i) {
	case 0:
		*ok = xl != NULL;
		snprintf(t, n, "%s", xl ? "XL9535" : "Doesn't answer: nothing else will work");
		break;
	case 1:
		*ok = lcd_ok;
		snprintf(t, n, "%s", lcd_ok ? "HI8561 TFT, 540 x 1168" : "Didn't start");
		break;
	case 2:
		*ok = touch_ok;
		snprintf(t, n, "%s", touch_ok ? "HI8561" : "Doesn't answer: an AMOLED board?");
		break;
	case 3: *ok = radio_chip_ok(t, n); break;
	case 4:
		*ok = gps_ok;
		if (gps_ok)
			snprintf(t, n, "L76K, %d baud, GPIO %d", gps_ways[gps_way].baud, gps_ways[gps_way].rx);
		else
			snprintf(t, n, "%s", gps_tries < 6 ? "Listening for it" : "Nothing heard from it");
		break;
	case 5:
		*ok = motion_ok;
		snprintf(t, n, "%s", p4_motion_name());
		break;
	case 6:
		*ok = gauge != NULL;
		if (gauge)
			snprintf(t, n, "%d.%02d V, %d mA, set for %d mAh", bat_mv / 1000, bat_mv % 1000 / 10, bat_ma, bat_full);
		else
			snprintf(t, n, "BQ27220 doesn't answer");
		break;
	case 7:
		*ok = rtc != NULL;
		snprintf(t, n, "%s", !rtc ? "PCF8563 doesn't answer" : rtc_set ? "PCF8563" :
			 "PCF8563, waiting for the GPS to set it");
		break;
	case 8:
		*ok = audio_ok;
		snprintf(t, n, "%s", audio_ok ? "ES8311" : "ES8311 doesn't answer");
		break;
	case 9:
		*ok = motor_ok;
		snprintf(t, n, "%s", motor_ok ? "AW86224" : "AW86224 doesn't answer");
		break;
	case 10: p4_cam_report(t, n, ok); break;
	case 11:
		*ok = sd_ok;
		if (sd_ok)
			snprintf(t, n, "%.1f GB at %d MHz", (double)card->csd.capacity * card->csd.sector_size / 1e9, sd_khz / 1000);
		else
			snprintf(t, n, "None found");
		break;
	case 12: {
		const char *v = hw_c6_version();
		snprintf(t, n, v[0] ? "ESP32-C6, version %s, %s" : "ESP32-C6, not started yet", v, hw_c6_state() == C6_ON ? "on" : "off");
		break;
	}
	default: {
		esp_chip_info_t c;
		esp_chip_info(&c);
		snprintf(t, n, "ESP32-P4 v%d.%d, %u of %u MB free", c.revision / 100, c.revision % 100,
			 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 20), (unsigned)(esp_psram_get_size() >> 20));
		break;
	}
	}
	return true;
}
