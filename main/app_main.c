// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
// Start-up: the hardware, the stored settings and data, the services, then the UI loop on this task
#include "app.h"
#include "wspr_svc.h"
#include "cable.h"
#include "cable_ble.h"
#include "cw.h"
#include "deck.h"
#include "kestrel.h"
#include "renew.h"
#include "voice.h"
#include "chatting.h"
#include "net.h"
#include "ui/ui.h"
#include "tiles.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

bool tnb_glue_init(void);

static void gps_task(void *arg)
{
	(void)arg;
	for (;;) {
		gps_poll();
		app_lock();
		navigate_poll(hw_ms());
		app_unlock();
		vTaskDelay(pdMS_TO_TICKS(50));
	}
}

// Voice memos: the microphone, the codec and the speaker, a step at a time (voice.h). A tick's rest after every
// step lets the tasks below it run however long the packing takes
static void voice_task(void *arg)
{
	(void)arg;
	for (;;)
		vTaskDelay(voice_step() ? 1 : pdMS_TO_TICKS(25));
}

// What another task wants done by this one (deck.h): one thing at a time
typedef struct {
	void (*fn)(void *arg);
	void *arg;
} job_t;
static QueueHandle_t jobs;
static SemaphoreHandle_t one_job, job_done;
static TaskHandle_t screens_h;

void deck_on_ui(void (*fn)(void *arg), void *arg)
{
	const job_t j = { fn, arg };
	if (xTaskGetCurrentTaskHandle() == screens_h) {
		fn(arg);
		return;
	}
	xSemaphoreTake(one_job, portMAX_DELAY);
	xQueueSend(jobs, &j, portMAX_DELAY);
	xSemaphoreTake(job_done, portMAX_DELAY);
	xSemaphoreGive(one_job);
}

static void do_jobs(void)
{
	job_t j;
	if (xQueueReceive(jobs, &j, 0) == pdTRUE) {
		j.fn(j.arg);
		xSemaphoreGive(job_done);
	}
}

static void splash(const char *line)
{
	g_noclip();
	g_fill(0, 0, LCD_W, LCD_H, th.bar);
	g_text_c(&F16, LCD_W / 2, 70, APP_NAME, th.barfg);
	g_text_c(&F8, LCD_W / 2, 110, "for the LilyGO T-Deck", th.barfg);
	g_text_c(&F6, LCD_W / 2, 150, line, th.barfg);
	g_text_c(&F6, LCD_W / 2, LCD_H - 20, "v" APP_VERSION, th.barfg);
	hw_flush();
}

void app_main(void)
{
	hw_init();
	settings_load();
	gfx_theme(S.night);
	hw_backlight(S.brightness);
	hw_kb_light(S.kb_light);
	splash("Starting");
	tnb_glue_init();
	navigate_set_lock(app_lock, app_unlock);
	app_navigate_init();
	renew_init();
	weather_set_lock(app_lock, app_unlock);
	weather_init();
	app_wx_sources();
	if (hw_sd_ok()) {
		splash("Opening the map");
		tiles_open(hw_sd_root());
	}
	if (!tiles_start(ui_dirty_from_task))	// what the map lacks is read by a task of its own
		ESP_LOGW("app", "no memory to read the map beside the rest: it waits for the card");
	gps_start();
	aprs_start();
	radio_start();
	wspr_start();
	cw_start();
	kestrel_init();	// the Kestrel DROP over Bluetooth: its settings; the stack only if the Kestrel is on (or a tablet's Bluetooth: below)
	voice_start();
	chatting_start();	// Tropo Chat's board, and the Wi-Fi for it if that was left on
	net_boot();
	xTaskCreatePinnedToCore(gps_task, "gps", 6144, NULL, 5, NULL, 0);
	// Codec2 keeps its working arrays on the stack, so the voice task's is big and in the PSRAM: nothing it calls
	// may write flash (voice.c)
	if (xTaskCreatePinnedToCoreWithCaps(voice_task, "voice", VOICE_STACK, NULL, 4, NULL, 1,
					    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
		ESP_LOGE("app", "no memory for the voice task");
	ui_init();
	screens_start();
	if (!D.asked)
		scr_deck_ask();
	scr_controls_first();		// (over that question: how to answer it)
	screens_h = xTaskGetCurrentTaskHandle();
	jobs = xQueueCreate(1, sizeof(job_t));
	one_job = xSemaphoreCreateMutex();
	job_done = xSemaphoreCreateBinary();
	cable_ble_start();		// a tablet with no cable in, if that was turned on: it asks from a task of its own, and that waits for this one
	ESP_LOGI("tropo", "running: %u KB free inside the chip, %u KB outside", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
		 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
	uint32_t last = 0;
	bool card = hw_sd_there();
	for (;;) {
		if (!card && hw_sd_there()) {	// it was put in now
			card = true;
			ui_toast(tiles_open(hw_sd_root()) ? "A card with maps: they are on the map now" : "A card, with no maps folder on it");
		}
		ui_run_once();
		scr_extra_poll();
		scr_chat_poll();
		do_jobs();
		cable_usb_poll();	// (what a tablet asks for comes from a task of its own, which this starts, and is done here: do_jobs)
		tablet_poll();
		app_off_poll();
		renew_poll();
		if (hw_ms() - last > 500) {
			last = hw_ms();
			aprs_poll();
			scr_messages_poll();
		}
		vTaskDelay(pdMS_TO_TICKS(ui_again() ? 2 : 15));	// (the map glides: its next picture)
	}
}
