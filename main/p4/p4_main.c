// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Start-up on the T-Display P4: the hardware, what was stored, the services, then the screens' loop on this task
#include "p4app.h"
#include "deep.h"
#include "photo.h"
#include "tcache.h"
#include "../cable.h"
#include "../kestrel.h"
#include "../voice.h"
#include "../wspr_svc.h"
#include "../cw.h"
#include "../dm32.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

bool tnb_glue_init(void);

static TaskHandle_t tiles_task_h;

static void gps_task(void *arg)
{
	(void)arg;
	for (;;) {
		gps_poll();
		app_lock();
		navigate_poll(hw_ms());
		app_unlock();
		vTaskDelay(pdMS_TO_TICKS(hw_gps_resting() ? 250 : 50));
	}
}

// Voice memos: the microphone, the codec and the speaker, a step at a time (voice.h)
static void voice_task(void *arg)
{
	(void)arg;
	for (;;)
		vTaskDelay(voice_step() ? 1 : pdMS_TO_TICKS(25));
}

// The map's tiles off the card, one after another while any is wanted (tcache.h). A tick's rest after each lets
// whatever is under it run. The unpacker in the chip's ROM keeps its 11 KB of tables on the stack
static void tiles_task(void *arg)
{
	(void)arg;
	sd_info_t i;
	hw_sd_info(&i, false);
	uint32_t card = i.gen;		// (the packs of the card that was in at the start are open: app_main)
	for (;;) {
		hw_sd_info(&i, false);
		if (i.gen != card) {	// another card, or the same one back in: its packs are looked for, here and not by
			card = i.gen;	// the screens' task, which a card mustn't keep waiting
			if (hw_sd_ok())
				tc_open(hw_sd_root());
			deep_look(hw_sd_ok() ? hw_sd_root() : NULL);
		}
		if (tc_work())
			vTaskDelay(1);
		else
			ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
	}
}
static void tiles_wake(void)
{
	if (tiles_task_h)
		xTaskNotifyGive(tiles_task_h);
}

// The photos (photo.h): saving one, reading the card, unpacking them for the screens and packing them to send. None of
// it is in a hurry, so it runs under everything else
static TaskHandle_t photo_task_h;
static void photo_task(void *arg)
{
	(void)arg;
	for (;;) {
		if (photo_work())
			vTaskDelay(1);
		else
			ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
	}
}
static void photo_wake(void)
{
	if (photo_task_h)
		xTaskNotifyGive(photo_task_h);
}

// The DM-32UV's programming cable (../dm32.h): each step is a question and its answer, or a wait for the next one due.
// Started when the link is first wanted (p4/dmscr.c); while it isn't, a step does nothing
static void dm32_task(void *arg)
{
	(void)arg;
	for (;;)
		vTaskDelay(pdMS_TO_TICKS(dm32_step()));
}

void dm32_task_start(void)
{
	if (xTaskCreatePinnedToCore(dm32_task, "dm32", 8192, NULL, 4, NULL, 0) != pdPASS)
		ESP_LOGE("app", "no memory for the cable's task");
}

// What another task wants done by this one (p4app.h): one thing at a time
typedef struct {
	void (*fn)(void *arg);
	void *arg;
} job_t;
static QueueHandle_t jobs;
static SemaphoreHandle_t one_job, job_done;
static TaskHandle_t screens_h;

void p4_on_ui(void (*fn)(void *arg), void *arg)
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
	hw_frame();
	d_noclip();
	d_fill(0, 0, LCD_W, LCD_H, th.bar);
	d_icon(IC_STATIONS, 64, LCD_W / 2 - 32, 400, th.barfg);
	d_text_c(&f72b, LCD_W / 2, 480, APP_NAME, th.barfg);
	d_text_c(&f28, LCD_W / 2, 590, line, th.bardim);
	d_text_c(&f24, LCD_W / 2, LCD_H - 80, "v" APP_VERSION " for the LilyGO T-Display P4", th.bardim);
	hw_flush();
}

void p4_first_light(void)
{
	d_theme(false);
	splash("Starting");
	hw_screen_on(true);
	hw_backlight(8);		// the settings, brightness and night colors among them, aren't read yet
}

void app_main(void)
{
	hw_init();
	settings_load();
	p4_load();
	d_theme(S.night);
	hw_backlight(p4_backlight_level());
	p4_antenna();
	uint32_t t;
	if (hw_clock_get(&t))
		app_set_time_rough(t);
	tnb_glue_init();
	navigate_set_lock(app_lock, app_unlock);
	app_navigate_init();
	weather_set_lock(app_lock, app_unlock);
	weather_init();
	app_wx_sources();
	if (hw_sd_ok()) {
		splash("Opening the map");
		tc_open(hw_sd_root());
		deep_look(hw_sd_root());
	}
	gps_start();
	aprs_start();
	radio_start();
	wspr_start();
	cw_start();
	kestrel_init();	// the Kestrel DROP over Bluetooth: its settings; the Bluetooth chip only if the Kestrel is on
	voice_start();
	hw_tone_set(P4.tone_hz, P4.tone_vol);
	xTaskCreatePinnedToCore(gps_task, "gps", 6144, NULL, 5, NULL, 0);
	// Big stacks are in the PSRAM: the chip's own memory is short, and Wi-Fi, USB and the card can use nothing else. (Those
	// tasks may write to the flash all the same: the program itself runs out of the PSRAM, so the caches needn't stand
	// still for it.) The voice's has its codec's working arrays on it, the tiles' the unpacker's tables
	if (xTaskCreatePinnedToCoreWithCaps(voice_task, "voice", VOICE_STACK, NULL, 4, NULL, 1, MALLOC_CAP_SPIRAM |
					    MALLOC_CAP_8BIT) != pdPASS)
		ESP_LOGE("app", "no memory for the voice task");
	tc_wake(tiles_wake);
	if (xTaskCreatePinnedToCoreWithCaps(tiles_task, "tiles", 20480, NULL, 3, &tiles_task_h, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
		ESP_LOGE("app", "no memory for the tiles' task");
	photo_start(photo_wake);
	photo_short(web_make_room);
	if (xTaskCreatePinnedToCoreWithCaps(photo_task, "photos", 16384, NULL, 2, &photo_task_h, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
		ESP_LOGE("app", "no memory for the photos' task");
	chat_boot();			// Tropo Chat: its board is there at once, the network when there is one
	ui_sleep_after(p4_sleep_s());
	scr_t *const tabs[TAB_N] = { &scr_home, &scr_map, &scr_nav, &scr_msgs, &scr_stas };
	ui_start(tabs);			// Tropo complete's five tabs ..
	apps_start();			// .. and the start screen that picks it, or one of the three apps beside it
	screens_h = xTaskGetCurrentTaskHandle();
	jobs = xQueueCreate(1, sizeof(job_t));
	one_job = xSemaphoreCreateMutex();
	job_done = xSemaphoreCreateBinary();
	if (jobs && one_job && job_done)
		cable_usb_start();	// a tablet or a computer on the socket it is flashed by
	uint32_t last = 0;
	for (;;) {
		bool busy = ui_loop();
		p4_poll();
		do_jobs();
		app_off_poll();
		if (hw_ms() - last > 500) {
			last = hw_ms();
			aprs_poll();
		}
		vTaskDelay(busy ? 1 : pdMS_TO_TICKS(ui_asleep() ? 40 : 8));
	}
}
