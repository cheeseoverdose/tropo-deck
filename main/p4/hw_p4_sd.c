// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Display P4's microSD slot: SDMMC slot 0 (CLK 43, CMD 44, D0-3 39-42), four lines at 40 MHz and 3.3 V. What is
// done with the card in it, and why, is in sdcard.h; this is the slot's supply and pins, the card started with
// ESP-IDF's SD driver, the drive handed to the file system, and the task that keeps an eye on it.
//
// The card's format may be FAT32 or exFAT, which the cards of 64 GB and up (SDXC) are sold with: this build's FatFs is
// a copy with exFAT turned on, and made to get over a write that was cut short (tools/fatfs_exfat.cmake).
//
// Turning a card off, on LilyGO's board (T-Display-P4 V1.0, the sheet with the TF card): its supply goes through a
// transistor on the I/O expander (XL_SD_N), with 10 uF behind it and nothing to empty that, and each of its six lines
// has a 10 k resistor up to the pins' own supply, the chip's regulator 4, which stays on. With only the transistor off
// a card is still fed through those resistors, and forgets nothing: one left in the middle of something by a restart of
// this chip would stay there. So the lines are held low first, and then it is given time.
#include "hw_p4_priv.h"
#include "sdcard.h"
#include "../hw.h"
#include "diskio_impl.h"
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sd_pwr_ctrl.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sd_protocol_defs.h"
#include "sdmmc_cmd.h"
#include <string.h>

#define OFF_MS 400u		// its supply off, lines low: longer than 10 uF lasts a card that is doing nothing
#define FILES 18		// open at once: the map's packs, a photo, a memo, the phone app's
#define VIA 16u			// sectors at a time through this file's own buffer (as many as the driver takes through its)

static const char *TAG = "card";
static const gpio_num_t pins[6] = { 43, 44, 39, 40, 41, 42 };
static sd_pwr_ctrl_handle_t pwr;
static sdmmc_host_t host;
static sdmmc_slot_config_t slot;
static sdmmc_card_t card;
static bool slot_up, off;
static uint32_t off_at;
static SemaphoreHandle_t mx;
static TaskHandle_t task;
static bool look_now;
static uint8_t *via;		// VIA sectors where the SD driver wants its memory: for buffers that aren't (card_read)

static void lines_low(void)
{
	uint64_t mask = 0;
	for (int i = 0; i < 6; i++) {
		gpio_set_level(pins[i], 0);
		mask |= 1ULL << pins[i];
	}
	gpio_config_t out = { .pin_bit_mask = mask, .mode = GPIO_MODE_OUTPUT };
	gpio_config(&out);
}

// As soon as the expander has the card's supply off, when the radio starts: from here to the moment the card is
// started counts as time off
void p4_sd_off(void)
{
	lines_low();
	off = true;
	off_at = hw_ms();
}

static void supply_off(void)	// (with the SDMMC host's lock: the C6's slot is on the same host)
{
	if (off)
		return;			// (as it is when the radio starts: p4_sd_off)
	if (slot_up) {
		sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_0);
		slot_up = false;
	}
	lines_low();
	xl_set(XL_SD_N, true);
	off = true;
	off_at = hw_ms();
}

static bool supply_on(void)	// (likewise)
{
	if (off) {
		uint32_t been = hw_ms() - off_at;
		if (been < OFF_MS)
			vTaskDelay(pdMS_TO_TICKS(OFF_MS - been));
		if (!xl_set(XL_SD_N, false))
			return false;
		vTaskDelay(pdMS_TO_TICKS(10));	// its supply is up before anything pulls at its lines
		for (int i = 0; i < 6; i++)
			gpio_reset_pin(pins[i]);	// let go of: the board's resistors take them up
		vTaskDelay(pdMS_TO_TICKS(40));
		off = false;
	}
	if (!slot_up) {
		if (sdmmc_host_init() != ESP_OK || sdmmc_host_init_slot(SDMMC_HOST_SLOT_0, &slot) != ESP_OK)
			return false;
		slot_up = true;
	}
	return true;
}

// ESP-IDF's driver says on the console what it didn't get from a card, a line or two each time: an empty slot is
// looked into every few seconds, so not while that is done. What came of it is said here, once
static void quiet(bool on)
{
	static const char *const tags[] = { "sdmmc_common", "sdmmc_init", "sdmmc_sd", "sdmmc_cmd", "sdmmc_io", "sdmmc_mmc",
					    "sdmmc_req", "sdmmc_periph" };
	for (unsigned i = 0; i < sizeof(tags) / sizeof(tags[0]); i++)
		esp_log_level_set(tags[i], on ? ESP_LOG_NONE : ESP_LOG_ERROR);
}

static bool card_start(void *ctx, bool hard, bool slow, uint32_t *sectors, int *khz)
{
	(void)ctx;
	static esp_err_t said = ESP_ERR_NOT_FINISHED;
	p4_sdmmc_lock();
	if (hard)
		supply_off();
	bool up = supply_on();
	p4_sdmmc_unlock();
	if (!up) {
		ESP_LOGE(TAG, "the slot didn't start");
		return false;
	}
	esp_err_t e = ESP_FAIL;
	bool there = false;
	quiet(true);
	for (int i = slow ? 1 : 0; i < 2 && e != ESP_OK; i++) {
		host.max_freq_khz = i ? SDMMC_FREQ_DEFAULT : SDMMC_FREQ_HIGHSPEED;
		// (the driver leaves the slot as the card before had it: back to how every card begins)
		sdmmc_host_set_card_clk(SDMMC_HOST_SLOT_0, SDMMC_FREQ_PROBING);
		sdmmc_host_set_bus_width(SDMMC_HOST_SLOT_0, 1);
		e = sdmmc_card_init(&host, &card);
		// (the driver leaves these two bits of card.ocr clear until a card has answered: the first, what cards since
		// 2006 are first asked; the second, that it is ready)
		there = there || e == ESP_OK || (card.ocr & (SD_OCR_SDHC_CAP | MMC_OCR_MEM_READY)) != 0;
		if (!there)
			break;		// nothing answered at all: no use asking more slowly
	}
	quiet(false);
	// (the driver keeps a card's size in a signed number, which a card over 1 TB makes negative. The bits are right,
	// and its own reads and writes take them as they are meant)
	uint32_t n = (uint32_t)card.csd.capacity;
	bool ok = e == ESP_OK && card.is_mem && card.csd.sector_size == 512 && n != 0;
	if (ok) {
		*sectors = n;
		*khz = card.real_freq_khz;
		ESP_LOGI(TAG, "%.1f GB at %d MHz%s", (double)n * 512 / 1e9, card.real_freq_khz / 1000,
			 hard ? ", from nothing" : "");
	} else {
		*sectors = 0;		// (there, and no use: sdcard.c starts it again in a while)
		if (e != said)
			ESP_LOGI(TAG, "%s", e == ESP_OK ? "not a memory card" : there ? esp_err_to_name(e) : "none in the slot");
	}
	said = ok ? ESP_ERR_NOT_FINISHED : e;
	return there;
}

// The SD driver reads straight into memory that sits where its hardware needs it, and for any other it borrows some
// for the length of the call: a read of the card would fail because memory was short for a moment, and be taken here
// for the card failing. Most of the file system's own buffers are of the other kind. So those go through a buffer
// kept for it, the same few sectors at a time as the driver would have done
static bool straight(const void *b, uint32_t n)
{
	return !via || sdmmc_host_check_buffer_alignment(SDMMC_HOST_SLOT_0, b, (size_t)n * 512);
}

static bool card_read(void *ctx, uint32_t sector, uint32_t n, void *to)
{
	(void)ctx;
	if (straight(to, n))
		return sdmmc_read_sectors(&card, to, sector, n) == ESP_OK;
	for (uint32_t i = 0; i < n;) {
		uint32_t c = n - i < VIA ? n - i : VIA;
		if (sdmmc_read_sectors(&card, via, sector + i, c) != ESP_OK)
			return false;
		memcpy((uint8_t *)to + (size_t)i * 512, via, (size_t)c * 512);
		i += c;
	}
	return true;
}

static bool card_write(void *ctx, uint32_t sector, uint32_t n, const void *from)
{
	(void)ctx;
	if (straight(from, n))
		return sdmmc_write_sectors(&card, from, sector, n) == ESP_OK;
	for (uint32_t i = 0; i < n;) {
		uint32_t c = n - i < VIA ? n - i : VIA;
		memcpy(via, (const uint8_t *)from + (size_t)i * 512, (size_t)c * 512);
		if (sdmmc_write_sectors(&card, via, sector + i, c) != ESP_OK)
			return false;
		i += c;
	}
	return true;
}

static bool card_alive(void *ctx)	// (asked twice: a card that is there isn't lost to one answer gone wrong)
{
	(void)ctx;
	return sdmmc_get_status(&card) == ESP_OK || sdmmc_get_status(&card) == ESP_OK;
}

static void card_lock(void *ctx)
{
	(void)ctx;
	xSemaphoreTake(mx, portMAX_DELAY);
}

static void card_unlock(void *ctx)
{
	(void)ctx;
	xSemaphoreGive(mx);
}

static void card_guard(void *ctx, bool on)
{
	static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
	(void)ctx;
	if (on)
		taskENTER_CRITICAL(&mux);
	else
		taskEXIT_CRITICAL(&mux);
}

static uintptr_t card_task_is(void) { return (uintptr_t)xTaskGetCurrentTaskHandle(); }

static void card_rest(void *ctx)
{
	(void)ctx;
	vTaskDelay(1);
}

static const sd_hw_t card_hw = { .start = card_start, .read = card_read, .write = card_write, .alive = card_alive,
				 .ms = hw_ms, .lock = card_lock, .unlock = card_unlock, .guard = card_guard,
				 .task = card_task_is, .rest = card_rest };

// ---- The file system's drive ---------------------------------------------------------------------------------------
static DSTATUS d_init(unsigned char pdrv)
{
	(void)pdrv;
	return (DSTATUS)sd_disk_init();
}

static DSTATUS d_status(unsigned char pdrv)
{
	(void)pdrv;
	return (DSTATUS)sd_disk_status();
}

static DRESULT d_read(unsigned char pdrv, unsigned char *b, uint32_t sector, unsigned n)
{
	(void)pdrv;
	return (DRESULT)sd_disk_read(b, sector, n);
}

static uint32_t wrote_at;		// when something was last written to it
static DRESULT d_write(unsigned char pdrv, const unsigned char *b, uint32_t sector, unsigned n)
{
	(void)pdrv;
	DRESULT r = (DRESULT)sd_disk_write(b, sector, n);
	__atomic_store_n(&wrote_at, hw_ms(), __ATOMIC_RELAXED);
	return r;
}

static DRESULT d_ioctl(unsigned char pdrv, unsigned char cmd, void *arg)
{
	(void)pdrv;
	return (DRESULT)sd_disk_ioctl(cmd, arg);
}

static void card_task(void *arg)
{
	(void)arg;
	for (;;) {
		ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
		sd_poll(__atomic_exchange_n(&look_now, false, __ATOMIC_RELAXED));
	}
}

void p4_sd_init(void)
{
	mx = xSemaphoreCreateMutex();
	via = heap_caps_malloc(VIA * 512, MALLOC_CAP_DMA);	// (as the driver asks for its own. Without: as the driver does)
	sd_pwr_ctrl_ldo_config_t lc = { .ldo_chan_id = 4 };	// the card's lines run off the chip's regulator 4
	if (sd_pwr_ctrl_new_on_chip_ldo(&lc, &pwr) != ESP_OK)
		pwr = NULL;
	sdmmc_host_t h = SDMMC_HOST_DEFAULT();
	host = h;
	host.slot = SDMMC_HOST_SLOT_0;
	host.pwr_ctrl_handle = pwr;
	sdmmc_slot_config_t s = SDMMC_SLOT_CONFIG_DEFAULT();
	slot = s;
	slot.width = 4;
	slot.clk = 43;
	slot.cmd = 44;
	slot.d0 = 39;
	slot.d1 = 40;
	slot.d2 = 41;
	slot.d3 = 42;
	slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
	// The drive is the file system's from here on, card or no card (sdcard.h)
	static const ff_diskio_impl_t impl = { .init = d_init, .status = d_status, .read = d_read, .write = d_write,
					       .ioctl = d_ioctl };
	BYTE pdrv = FF_DRV_NOT_USED;
	FATFS *fs = NULL;
	if (ff_diskio_get_drive(&pdrv) != ESP_OK || pdrv == FF_DRV_NOT_USED) {
		ESP_LOGE(TAG, "no drive left for the card");
		return;
	}
	ff_diskio_register(pdrv, &impl);
	char drv[3] = { (char)('0' + pdrv), ':', 0 };
	esp_vfs_fat_conf_t conf = { .base_path = "/sd", .fat_drive = drv, .max_files = FILES };
	if (esp_vfs_fat_register_cfg(&conf, &fs) != ESP_OK || f_mount(fs, drv, 0) != FR_OK) {
		ESP_LOGE(TAG, "the file system didn't take the card's drive");
		ff_diskio_unregister(pdrv);
		return;
	}
	sd_begin(&card_hw, NULL, fs, drv);
	sd_poll(true);			// now, before anything else starts: the map and the photos are on it
	xTaskCreatePinnedToCore(card_task, "card", 8192, NULL, 2, &task, 1);
}

// Before the whole radio is switched off: once nothing has been written to it for a moment, so what was being written is
// there whole, its supply off too, and that of its lines. Nothing reaches it after that
void p4_sd_stop(void)
{
	if (!mx)
		return;
	for (int i = 0; i < 200 && hw_ms() - __atomic_load_n(&wrote_at, __ATOMIC_RELAXED) < 300u; i++)
		vTaskDelay(pdMS_TO_TICKS(10));
	if (xSemaphoreTake(mx, pdMS_TO_TICKS(2000)) != pdTRUE)
		return;
	p4_sdmmc_lock();
	supply_off();
	p4_sdmmc_unlock();
	if (pwr)
		sd_pwr_ctrl_del_on_chip_ldo(pwr);
}

// ---- For the rest of the radio -------------------------------------------------------------------------------------
bool hw_sd_ok(void) { return sd_ok(); }
const char *hw_sd_root(void) { return "/sd"; }

static void wake(void)
{
	if (task)
		xTaskNotifyGive(task);
}

void hw_sd_info(sd_info_t *i, bool space)
{
	sd_info(i);
	if (space && i->state == SD_OK) {
		sd_want_free();
		if (!i->free_known)
			wake();
	}
}

uint64_t hw_sd_free(void)
{
	sd_info_t i;
	hw_sd_info(&i, true);
	return i.state == SD_OK && i.free_known ? i.free : 0;
}

void hw_sd_retry(void)
{
	__atomic_store_n(&look_now, true, __ATOMIC_RELAXED);
	wake();
}
