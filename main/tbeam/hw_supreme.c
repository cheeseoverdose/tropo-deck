// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// LilyGO T-Beam Supreme with the SX1262 for 868/915 MHz (ESP32-S3FN8: 8 MB of flash, 8 MB of quad PSRAM). Pins, supplies
// and addresses from LilyGO's own files for it (LilyGo-LoRa-Series: utilities.h, T_BEAM_S3_SUPREME_SX1262, LoRaBoards.cpp
// and t_beam_supreme_hw.md), as Meshtastic's tbeam-s3-core has them too:
//   SPI (SCK 12, MOSI 11, MISO 13): the SX1262 module alone (CS 10, radio.c)
//   the second SPI (SCK 36, MOSI 35, MISO 37): the motion sensor (a QMI8658, CS 34), and the microSD (CS 47), held high: unused
//   I2C 0 (SDA 17, SCL 18): the SH1106 OLED, with the magnetometer and the BME280, which nothing here uses yet. The OLED
//   is at 0x3C, or at 0x3D on the boards whose magnetometer (a QMC6310N) has 0x3C
//   I2C 1 (SDA 42, SCL 41): the AXP2101, which makes every supply from the USB socket and the 18650, charges it and has
//   the PWR button; it pulls 40 low when it has something to say
//   the AXP2101's outputs, all at 3.3 V: ALDO1 the OLED and the sensors on its bus, ALDO2 the motion sensor, ALDO3 the
//   radio, ALDO4 the GPS, BLDO1 the microSD. DCDC1 is the ESP32's own and never touched. The rest go to the empty M.2
//   sockets and the pin header: off
//   the GPS on UART1 (TX 8, RX 9), a u-blox MAX-M10S or an L76K; 7 held high (the L76K's wake); its PPS on 6 left alone.
//   It is backed up from the 18650, so it finds itself quickly only while one is in
//   buttons: BOOT to ground on 0, PWR on the AXP2101 (held 6 s it cuts the power, whatever the firmware does), RST
//   the light is the AXP2101's charge light: ours while something blinks it, the charger's otherwise
#include "hw.h"
#include "hw_bus.h"
#include "sh1106.h"
#include "still.h"
#include "ublox.h"
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/i2c_master.h"
#include "driver/uart.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "esp_sleep.h"
#include "nvs_flash.h"
#include "nvs.h"

static const char *TAG = "hw";

#define PIN_SCK		12
#define PIN_MOSI	11
#define PIN_MISO	13
#define PIN_LORA_CS	10
#define PIN_SD_CS	47
#define PIN_IMU_CS	34
#define PIN_IMU_SCK	36
#define PIN_IMU_MOSI	35
#define PIN_IMU_MISO	37
#define PIN_SDA		17
#define PIN_SCL		18
#define PIN_PMU_SDA	42
#define PIN_PMU_SCL	41
#define PIN_PMU_IRQ	40
#define PIN_GPS_TX	8	// the ESP32's TX, into the GPS
#define PIN_GPS_RX	9
#define PIN_GPS_WAKE	7
#define PIN_BTN_A	0	// BOOT: next, held OK; the PWR button is previous, held back
#define PMU_ADDR	0x34
#define LONG_MS		600	// a press this long is a hold

// The AXP2101's registers
enum { P_STATUS1 = 0x00, P_STATUS2 = 0x01, P_COMMON = 0x10, P_USB_LIMIT = 0x16, P_CHARGER = 0x18, P_KEY_TIMES = 0x27,
       P_ADC = 0x30, P_VBAT = 0x34, P_IRQ_EN = 0x40, P_IRQ = 0x48, P_THERMISTOR = 0x50, P_CHARGE_MA = 0x62,
       P_CHARGE_V = 0x64, P_LIGHT = 0x69, P_DCDC = 0x80, P_LDO = 0x90, P_LDO2 = 0x91, P_ALDO1_V = 0x92, P_PERCENT = 0xA4 };
#define LDO_ALDO1	0x01
#define LDO_ALDO2	0x02
#define LDO_ALDO3	0x04
#define LDO_ALDO4	0x08
#define LDO_BLDO1	0x10
#define KEY_UP		0x01	// the PWR button's bits in the second byte of interrupts
#define KEY_DOWN	0x02

spi_host_device_t hw_spi_host = SPI2_HOST;
static i2c_master_bus_handle_t bus0, bus1;
static i2c_master_dev_handle_t pmu;
static SemaphoreHandle_t app_mutex, pmu_mutex;
static QueueHandle_t keyq;
static nvs_handle_t nvs;
static esp_timer_handle_t led_timer;
static bool flash_ok;
static volatile bool bat_in, usb_in, charging, spare;
static volatile int bat_mv = -1, bat_pct = -1;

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

// ---- The AXP2101 ----------------------------------------------------------------------------------------------------
static int pmu_get(uint8_t reg)
{
	uint8_t v = 0;
	return pmu && i2c_master_transmit_receive(pmu, &reg, 1, &v, 1, 50) == ESP_OK ? v : -1;
}

static bool pmu_put(uint8_t reg, uint8_t v)
{
	const uint8_t b[2] = { reg, v };
	return pmu && i2c_master_transmit(pmu, b, 2, 50) == ESP_OK;
}

// The bits of mask in reg made those of v, the others left. Several tasks do this: one at a time
static bool pmu_bits(uint8_t reg, uint8_t mask, uint8_t v)
{
	xSemaphoreTake(pmu_mutex, portMAX_DELAY);
	int was = pmu_get(reg);
	bool ok = was >= 0 && pmu_put(reg, (uint8_t)((was & ~mask) | (v & mask)));
	xSemaphoreGive(pmu_mutex);
	return ok;
}

static void power_up(void)
{
	i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = PMU_ADDR, .scl_speed_hz = 100000 };
	if (i2c_master_probe(bus1, PMU_ADDR, 50) != ESP_OK || i2c_master_bus_add_device(bus1, &dc, &pmu) != ESP_OK) {
		pmu = NULL;
		ESP_LOGE(TAG, "no AXP2101: the supplies are as they were");
		return;
	}
	for (uint8_t i = 0; i < 5; i++)		// ALDO1 to ALDO4 and BLDO1: 0.5 V and 28 steps of 0.1 V
		pmu_bits((uint8_t)(P_ALDO1_V + i), 0x1F, 28);
	// The screen, the sensors and the card off for a moment first, as LilyGO's firmware does: one that a reset caught in
	// the middle of an answer would hold its bus. The GPS keeps its supply, and with it where the satellites were
	pmu_bits(P_LDO, LDO_ALDO1 | LDO_ALDO2 | LDO_BLDO1, 0);
	hw_delay_ms(250);
	pmu_bits(P_LDO, 0xFF, LDO_ALDO1 | LDO_ALDO2 | LDO_ALDO3 | LDO_ALDO4 | LDO_BLDO1);
	pmu_bits(P_LDO2, 0x01, 0);
	pmu_bits(P_DCDC, 0x1E, 0);		// DCDC2 to 5
	pmu_bits(P_CHARGE_MA, 0x1F, 11);	// 500 mA
	pmu_bits(P_CHARGE_V, 0x07, 3);		// 4.2 V
	pmu_bits(P_ADC, 0x0F, 0x0D);		// the battery, USB and the system measured
	pmu_bits(P_THERMISTOR, 0x1F, 0x10);	// there is no battery thermistor: the charger isn't to go by one
	pmu_bits(P_CHARGER, 0x02, 0x02);
	pmu_bits(P_KEY_TIMES, 0x0F, 0x05);	// PWR held 6 s: off; half a second: on
	pmu_bits(P_USB_LIMIT, 0x07, 1);		// 500 mA from the USB socket at most, all told: what a tablet's can give
	for (uint8_t i = 0; i < 3; i++) {
		pmu_put((uint8_t)(P_IRQ_EN + i), 0);
		pmu_put((uint8_t)(P_IRQ + i), 0xFF);
	}
	pmu_put(P_IRQ_EN + 1, KEY_UP | KEY_DOWN);
	pmu_bits(P_LIGHT, 0x07, 0x01);		// the light is the charger's
}

static void power_look(void)
{
	int s1 = pmu_get(P_STATUS1), s2 = pmu_get(P_STATUS2);
	if (s1 < 0 || s2 < 0)
		return;
	usb_in = (s1 & 0x20) != 0;
	bat_in = (s1 & 0x08) != 0;
	charging = usb_in && (s2 >> 5 & 3) == 1;
	int h = pmu_get(P_VBAT), l = pmu_get(P_VBAT + 1), pct = pmu_get(P_PERCENT);
	bat_mv = !bat_in ? 0 : h < 0 || l < 0 ? bat_mv : (h & 0x1F) << 8 | l;
	bat_pct = !bat_in ? -1 : pct >= 0 && pct <= 100 ? pct : bat_pct;
}

// Once a second: the battery and the USB socket, and how much is taken from it
static void monitor_task(void *arg)
{
	(void)arg;
	int done = -1;			// what was last asked of the AXP2101: 1 to charge, 0 not to
	for (;;) {
		power_look();
		if (!usb_in)
			spare = false;	// the plug is out: whatever goes in next is a charger until it says otherwise
		int want = !spare;
		if (want != done && pmu_bits(P_CHARGER, 0x02, want ? 0x02 : 0))
			done = want;
		vTaskDelay(pdMS_TO_TICKS(1000));
	}
}

int hw_battery_mv(void) { return bat_mv; }
bool hw_usb_power(void) { return usb_in; }
bool hw_charging(void) { return charging; }
void hw_spare_usb(bool on) { spare = on; }

int hw_battery_pct(void)
{
	if (!bat_in)
		return -1;	// none fitted: on USB
	if (bat_pct > 0)
		return bat_pct;
	// the AXP2101's gauge hasn't counted yet: by the voltage, one Li-ion cell at rest, roughly
	static const int pts[][2] = { { 3300, 0 }, { 3500, 5 }, { 3600, 10 }, { 3700, 30 }, { 3800, 50 }, { 3900, 65 },
				      { 4000, 80 }, { 4100, 92 }, { 4180, 100 } };
	int mv = bat_mv;
	if (mv <= pts[0][0])
		return 0;
	for (int i = 1; i < 9; i++)
		if (mv <= pts[i][0])
			return pts[i - 1][1] + (mv - pts[i - 1][0]) * (pts[i][1] - pts[i - 1][1]) / (pts[i][0] - pts[i - 1][0]);
	return 100;
}

int hw_pa_temp_c10(void) { return INT16_MIN; }	// the SX1262 by itself: no amplifier, no fan
bool hw_fan_on(void) { return false; }

void hw_power_off(void)
{
	hw_oled_on(false);
	hw_led(false);
	power_look();
	if (!usb_in) {
		pmu_bits(P_COMMON, 0x01, 0x01);		// everything off, this included. PWR turns it on again
		hw_delay_ms(1500);
	}
	// A USB plug that is in could keep it up, or start it again: then (and when it is still here for another reason) the rest off, and
	// asleep until BOOT is pressed. (PWR held for six seconds and pressed again does it too)
	pmu_bits(P_LDO, LDO_ALDO1 | LDO_ALDO2 | LDO_ALDO3 | LDO_ALDO4 | LDO_BLDO1, 0);
	esp_sleep_enable_ext0_wakeup(PIN_BTN_A, 0);
	esp_deep_sleep_start();
}

// ---- The screen -----------------------------------------------------------------------------------------------------
static uint8_t oled_addr(void)
{
	static const uint8_t at[2] = { 0x3C, 0x3D };
	for (int i = 0; i < 2; i++) {
		if (i2c_master_probe(bus0, at[i], 50) != ESP_OK)
			continue;
		// a QMC6310N magnetometer answers at 0x3C too: its first register says 0x80
		i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = at[i], .scl_speed_hz = 100000 };
		i2c_master_dev_handle_t d;
		uint8_t reg = 0, id = 0;
		if (i2c_master_bus_add_device(bus0, &dc, &d) != ESP_OK)
			continue;
		bool mag = i2c_master_transmit_receive(d, &reg, 1, &id, 1, 50) == ESP_OK && id == 0x80;
		i2c_master_bus_rm_device(d);
		if (!mag)
			return at[i];
	}
	return 0x3C;
}

// ---- Buttons --------------------------------------------------------------------------------------------------------
static void input_task(void *arg)
{
	(void)arg;
	static const int short_k[2] = { K_NEXT, K_PREV }, long_k[2] = { K_OK, K_BACK };
	bool down[2] = { false, false }, long_sent[2] = { false, false };
	int same = 0;
	uint32_t t0[2] = { 0, 0 };
	for (;;) {
		uint32_t now = hw_ms();
		bool is[2] = { down[0], down[1] };
		// BOOT: three readings 10 ms apart that agree change its state, so its bounce stays out
		bool p = gpio_get_level(PIN_BTN_A) == 0;
		same = p != down[0] ? same + 1 : 0;
		if (same >= 3) {
			same = 0;
			is[0] = p;
		}
		// PWR: the AXP2101 says when it goes down and up, its bounce already out
		bool tap = false;
		if (gpio_get_level(PIN_PMU_IRQ) == 0) {
			int st = pmu_get(P_IRQ + 1);
			if (st > 0) {
				if ((st & (KEY_DOWN | KEY_UP)) == (KEY_DOWN | KEY_UP) && !down[1])
					tap = true;	// both since the last look
				else if (st & KEY_UP)
					is[1] = false;
				else if (st & KEY_DOWN)
					is[1] = true;
			}
			for (uint8_t i = 0; i < 3; i++)
				pmu_put((uint8_t)(P_IRQ + i), 0xFF);
		}
		if (tap)
			xQueueSend(keyq, &short_k[1], 0);
		for (int i = 0; i < 2; i++) {
			if (is[i] != down[i]) {
				down[i] = is[i];
				if (is[i]) {
					t0[i] = now;
					long_sent[i] = false;
				} else if (!long_sent[i]) {
					xQueueSend(keyq, &short_k[i], 0);
				}
			}
			if (down[i] && !long_sent[i] && now - t0[i] >= LONG_MS) {
				long_sent[i] = true;
				xQueueSend(keyq, &long_k[i], 0);
			}
		}
		vTaskDelay(pdMS_TO_TICKS(10));
	}
}

int hw_key(void)
{
	int k;
	return xQueueReceive(keyq, &k, 0) == pdTRUE ? k : K_NONE;
}

// ---- The light (the T-Beam's stand-in for a speaker) ------------------------------------------------------------------
void hw_led(bool on)
{
	static volatile bool lit;
	if (on == lit)
		return;
	lit = on;
	// ours and on; or the charger's again (lit while it charges)
	pmu_bits(P_LIGHT, 0x37, on ? 0x35 : 0x01);
}
bool hw_cw_key(void) { return gpio_get_level(PIN_BTN_A) == 0; }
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

// ---- The radio's front end: the SX1262's own output, and its module's switch follows DIO2 by itself --------------------
void hw_rf_mode(int mode) { (void)mode; }
int8_t hw_rf_drive_dbm(int8_t out_dbm) { return out_dbm; }
int8_t hw_rf_min_dbm(void) { return -9; }
int8_t hw_rf_max_dbm(void) { return 22; }
bool hw_rf_tx_ok(void) { return true; }

// ---- Storage --------------------------------------------------------------------------------------------------------
bool hw_sd_ok(void) { return false; }	// the slot is there, but nothing needs a card
const char *hw_sd_root(void) { return "/sd"; }
const char *hw_flash_root(void) { return flash_ok ? "/data" : NULL; }
uint64_t hw_sd_free(void) { return 0; }

static void flash_mount(void)
{
	static wl_handle_t wl;
	esp_vfs_fat_mount_config_t mc = { .format_if_mount_failed = true, .max_files = 6, .allocation_unit_size = 4096 };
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

// ---- GPS ------------------------------------------------------------------------------------------------------------
// Which one it is, and at what speed it talks, is found out at the start by a task of its own: a u-blox is asked for its
// version at each speed it may have been left at, and then told what to send (ublox.h); an L76K just talks
#define GPS_UART (CONFIG_KD_EMULATOR ? UART_NUM_2 : UART_NUM_1)	// (the emulator has its cable on the first of them: cable_usb.c)
enum { GPS_LOOKING, GPS_NONE, GPS_THERE };
static volatile uint8_t gps_state;
static volatile bool gps_southpan;
static char gps_name[40];

bool hw_gps_present(void) { return gps_state != GPS_NONE; }
const char *hw_gps_name(void) { return gps_state == GPS_THERE ? gps_name : ""; }
bool hw_gps_southpan(void) { return gps_southpan; }

static ubx_rx_t ubx;
static uint8_t ubx_out[220];
static ubx_pvt_t pvt;		// what it said last beside its sentences, and when (0: never)
static uint32_t pvt_ms;

int hw_gps_read(char *buf, int max)
{
	if (gps_state != GPS_THERE)
		return 0;
	int n = uart_read_bytes(GPS_UART, buf, (uint32_t)max, 0);
	return n < 0 ? 0 : n;
}

void hw_gps_write(const char *s) { uart_write_bytes(GPS_UART, s, strlen(s)); }

static uint16_t u16_of(uint32_t v) { return (uint16_t)(v < 1 ? 1 : v > 0xFFFFu ? 0xFFFFu : v); }
static int16_t cm_of(int32_t mm) { return (int16_t)(mm < -320000 ? -32000 : mm > 320000 ? 32000 : mm / 10); }
bool hw_gps_sure(hw_gps_sure_t *s)
{
	if (!pvt_ms || hw_ms() - pvt_ms > 2500u)
		return false;
	*s = (hw_gps_sure_t){ .acc_dm = u16_of(pvt.acc_mm / 100u), .vn = cm_of(pvt.vn), .ve = cm_of(pvt.ve), .v_acc = u16_of(pvt.v_acc / 10u) };
	return true;
}

// Bytes from the GPS for up to ms, until a message of cls and id has come (True). *talks: it is talking NMEA at this speed
static bool gps_hear(uint8_t cls, uint8_t id, uint32_t ms, bool *talks)
{
	uint8_t b[64], last[3] = { 0 };
	uint32_t t0 = hw_ms();
	while (hw_ms() - t0 < ms) {
		int n = uart_read_bytes(GPS_UART, b, sizeof(b), pdMS_TO_TICKS(20));
		for (int i = 0; i < n; i++) {
			last[0] = last[1];
			last[1] = last[2];
			last[2] = b[i];
			if (talks && last[0] == '$' && last[1] == 'G' && last[2] >= 'A' && last[2] <= 'Z')
				*talks = true;
			if (ubx_feed(&ubx, b[i]) && ubx.cls == cls && (ubx.id == id || cls == UBX_ACK))
				return true;
		}
	}
	return false;
}

static bool gps_ask_version(uint32_t ms, bool *talks)
{
	size_t n = ubx_frame(ubx_out, sizeof(ubx_out), UBX_MON, UBX_MON_VER, NULL, 0);
	memset(&ubx, 0, sizeof(ubx));
	uart_write_bytes(GPS_UART, ubx_out, n);
	return gps_hear(UBX_MON, UBX_MON_VER, ms, talks) && ubx_version(&ubx, gps_name, sizeof(gps_name));
}

static bool gps_set(const ubx_kv_t *kv, size_t n)
{
	size_t len = ubx_valset(ubx_out, sizeof(ubx_out), kv, n);
	uart_write_bytes(GPS_UART, ubx_out, len);
	return gps_hear(UBX_ACK, UBX_ACK_ACK, 1200, NULL) && ubx.id == UBX_ACK_ACK;
}

static void gps_task(void *arg)
{
	(void)arg;
	static const uint32_t speeds[] = { 38400, 9600, 115200, 57600, 19200, 230400 };	// where we leave it, where it starts
	uint32_t talking = 0;
	bool ublox = false;
	uint32_t at = 0;
	for (int round = 0; round < 3 && !ublox && !talking; round++) {
		for (unsigned i = 0; i < sizeof(speeds) / sizeof(speeds[0]) && !ublox; i++) {
			at = speeds[i];
			bool talks = false;
			uart_set_baudrate(GPS_UART, at);
			uart_flush_input(GPS_UART);
			ublox = gps_ask_version(at < 20000u ? 1300 : 700, &talks);
			if (talks && !ublox) {
				talking = at;	// at this speed something talks, and it isn't a u-blox, or hasn't answered: once more
				ublox = gps_ask_version(1500, NULL);
				break;
			}
		}
	}
	if (!ublox && !talking) {
		ESP_LOGW(TAG, "GPS: none heard");
		gps_state = GPS_NONE;
		vTaskDelete(NULL);
	}
	if (ublox) {
		bool said = gps_set(ubx_say, ubx_say_n), sure = gps_set(ubx_sure, ubx_sure_n);
		gps_southpan = gps_set(ubx_southpan, ubx_southpan_n);
		bool orbits = gps_set(ubx_orbits, ubx_orbits_n);
		if (at != 38400u) {	// faster, and heard there before it is believed
			const ubx_kv_t baud = { UBX_KEY_BAUD, 38400 };
			size_t n = ubx_valset(ubx_out, sizeof(ubx_out), &baud, 1);
			uart_write_bytes(GPS_UART, ubx_out, n);
			uart_wait_tx_done(GPS_UART, pdMS_TO_TICKS(200));
			hw_delay_ms(120);
			char keep[sizeof(gps_name)];
			memcpy(keep, gps_name, sizeof(keep));
			uart_set_baudrate(GPS_UART, 38400);
			uart_flush_input(GPS_UART);
			if (!gps_ask_version(900, NULL)) {
				memcpy(gps_name, keep, sizeof(gps_name));
				uart_set_baudrate(GPS_UART, at);
			} else {
				at = 38400u;
			}
		}
		// Its satellites, a thousand bytes of them: each second, or now and then where it talks slowly
		const ubx_kv_t stars[] = { { UBX_KEY_GSA, at >= 38400u ? 1 : 4 }, { UBX_KEY_GSV, at >= 38400u ? 1 : 4 } };
		if (!gps_set(stars, 2))
			ESP_LOGW(TAG, "GPS: it won't say which satellites it hears");
		ESP_LOGI(TAG, "GPS: %s (sentences %s, how sure it is %s, SouthPAN %s, orbits %s)", gps_name, said ? "set" : "as they were",
			 sure ? "on" : "refused", gps_southpan ? "on" : "refused", orbits ? "on" : "refused");
	} else {
		uart_set_baudrate(GPS_UART, talking);
		snprintf(gps_name, sizeof(gps_name), "L76K");
		ESP_LOGI(TAG, "GPS: one that talks NMEA at %lu", (unsigned long)talking);
	}
	memset(&ubx, 0, sizeof(ubx));
	gps_state = GPS_THERE;
	vTaskDelete(NULL);
}

static void gps_init(void)
{
	uart_config_t c = { .baud_rate = 38400, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
			    .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT };
	uart_driver_install(GPS_UART, 4096, 0, 0, NULL, 0);
	uart_param_config(GPS_UART, &c);
	uart_set_pin(GPS_UART, PIN_GPS_TX, PIN_GPS_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
	xTaskCreatePinnedToCore(gps_task, "gps-find", 4096, NULL, 4, NULL, 0);
}

// ---- The motion sensor -------------------------------------------------------------------------------------------------
// Its accelerometer alone, for whether the radio lies still (still.h). The registers are those of QST's data sheet for the QMI8658, as
// LilyGO's SensorLib uses them on this board. Which of a number's two bytes comes first is found out: the right way round it weighs 1 g
enum { M_WHO = 0x00, M_CTRL1 = 0x02, M_CTRL2 = 0x03, M_CTRL7 = 0x08, M_AX = 0x35, M_RESET = 0x60 };
#define M_IT_IS 0x05		// what M_WHO says
static volatile bool imu_there;
bool hw_motion_there(void) { return imu_there; }

#if !CONFIG_KD_EMULATOR
static spi_device_handle_t imu;
static bool imu_put(uint8_t reg, uint8_t v)
{
	spi_transaction_t t = { .flags = SPI_TRANS_USE_TXDATA, .length = 16, .tx_data = { reg, v } };
	return spi_device_polling_transmit(imu, &t) == ESP_OK;
}

static bool imu_get(uint8_t reg, uint8_t *b, size_t n)
{
	uint8_t tx[8] = { (uint8_t)(reg | 0x80u) }, rx[8] = { 0 };
	spi_transaction_t t = { .length = 8u * (n + 1u), .tx_buffer = tx, .rx_buffer = rx };
	if (n > 7u || spi_device_polling_transmit(imu, &t) != ESP_OK)
		return false;
	memcpy(b, rx + 1, n);
	return true;
}

static void imu_task(void *arg)
{
	(void)arg;
	const spi_bus_config_t bus = { .mosi_io_num = PIN_IMU_MOSI, .miso_io_num = PIN_IMU_MISO, .sclk_io_num = PIN_IMU_SCK, .quadwp_io_num = -1,
				       .quadhd_io_num = -1, .max_transfer_sz = 32 };
	const spi_device_interface_config_t dc = { .clock_speed_hz = 1000000, .mode = 0, .spics_io_num = PIN_IMU_CS, .queue_size = 1 };
	uint8_t who = 0, b[6];
	if (spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_DISABLED) == ESP_OK && spi_bus_add_device(SPI3_HOST, &dc, &imu) == ESP_OK)
		for (int i = 0; i < 10 && who != M_IT_IS; i++) {
			imu_put(M_RESET, 0xB0);
			hw_delay_ms(50);
			imu_get(M_WHO, &who, 1);
		}
	if (who != M_IT_IS) {
		ESP_LOGW(TAG, "no motion sensor (%02x)", who);
		vTaskDelete(NULL);
	}
	imu_put(M_CTRL7, 0);
	imu_put(M_CTRL1, 0x60);		// a reading's numbers one after another
	imu_put(M_CTRL2, 0x08);		// 2 g at most, 28 times a second
	imu_put(M_CTRL7, 0x01);		// the accelerometer on, and the gyroscope not
	hw_delay_ms(200);
	ESP_LOGI(TAG, "the motion sensor answers");
	int one_g[2] = { 0, 0 }, tried = 0;
	TickType_t last = xTaskGetTickCount();
	for (;;) {
		vTaskDelayUntil(&last, pdMS_TO_TICKS(1000 / STILL_HZ));
		if (!imu_get(M_AX, b, sizeof(b)))
			continue;
		float a[2][3];
		for (int way = 0; way < 2; way++) {
			float g2 = 0;
			for (int k = 0; k < 3; k++) {
				a[way][k] = (float)(int16_t)(way ? b[2 * k] << 8 | b[2 * k + 1] : b[2 * k + 1] << 8 | b[2 * k]) / 16.384f;
				g2 += a[way][k] * a[way][k];
			}
			if (tried < 100)
				one_g[way] += g2 > 700.0f * 700.0f && g2 < 1300.0f * 1300.0f;
		}
		tried += tried < 100;
		const float *g = a[one_g[1] > one_g[0]];
		imu_there = one_g[0] >= 10 || one_g[1] >= 10;
		if (imu_there)
			still_shake(g[0], g[1], g[2], hw_ms());
	}
}
#endif

// ---- Bring-up -------------------------------------------------------------------------------------------------------
static i2c_master_bus_handle_t i2c_start(int port, int sda, int scl)
{
	i2c_master_bus_config_t c = { .i2c_port = port, .sda_io_num = sda, .scl_io_num = scl, .clk_source = I2C_CLK_SRC_DEFAULT,
				      .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true };
	i2c_master_bus_handle_t b = NULL;
	return i2c_new_master_bus(&c, &b) == ESP_OK ? b : NULL;
}

void hw_init(void)
{
	app_mutex = xSemaphoreCreateRecursiveMutex();
	pmu_mutex = xSemaphoreCreateMutex();
	keyq = xQueueCreate(16, sizeof(int));
	gpio_config_t out = { .pin_bit_mask = (1ULL << PIN_LORA_CS) | (1ULL << PIN_SD_CS) | (1ULL << PIN_IMU_CS) | (1ULL << PIN_GPS_WAKE),
			      .mode = GPIO_MODE_OUTPUT };
	gpio_config(&out);
	gpio_set_level(PIN_LORA_CS, 1);
	gpio_set_level(PIN_SD_CS, 1);
	gpio_set_level(PIN_IMU_CS, 1);
	gpio_set_level(PIN_GPS_WAKE, 1);
	gpio_config_t in = { .pin_bit_mask = (1ULL << PIN_BTN_A) | (1ULL << PIN_PMU_IRQ), .mode = GPIO_MODE_INPUT,
			     .pull_up_en = GPIO_PULLUP_ENABLE };
	gpio_config(&in);
	gpio_install_isr_service(0);	// radio.c adds DIO1's

	bus1 = i2c_start(1, PIN_PMU_SDA, PIN_PMU_SCL);
	if (bus1)
		power_up();
	hw_delay_ms(120);		// the screen's supply up, and its own reset over
	bus0 = i2c_start(0, PIN_SDA, PIN_SCL);
	if (bus0)
		sh1106_start(bus0, oled_addr());
	power_look();

	spi_bus_config_t bus = { .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCK,
				 .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 512 };
	ESP_ERROR_CHECK(spi_bus_initialize(hw_spi_host, &bus, SPI_DMA_CH_AUTO));

	if (nvs_flash_init() != ESP_OK) {	// full, a newer version's, or whatever another firmware left there
		nvs_flash_erase();
		nvs_flash_init();
	}
	nvs_open("supreme", NVS_READWRITE, &nvs);

	esp_timer_create_args_t ta = { .callback = led_off, .name = "led" };
	esp_timer_create(&ta, &led_timer);
	flash_mount();
	xTaskCreatePinnedToCore(input_task, "input", 3072, NULL, 6, NULL, 0);
	xTaskCreatePinnedToCore(monitor_task, "monitor", 3072, NULL, 3, NULL, 0);
	gps_init();
#if !CONFIG_KD_EMULATOR
	xTaskCreatePinnedToCore(imu_task, "motion", 3072, NULL, 2, NULL, 0);
#endif
}
