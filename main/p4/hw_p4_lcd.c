// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Display P4's screen: a 540 x 1168 TFT (LilyGO's H0405S002T002-V0) on two MIPI DSI lanes, its controller a
// Himax HI8561. The panel has no picture memory: the ESP32-P4 sends it the whole frame some 70 times a second out of
// one of three frames in PSRAM: one is on the glass, one may be waiting to go there next, and one is drawn in
// (hw_frame, hw_flush). With two, a picture that is done has to wait for the glass before the next can be begun. Pins,
// clocks and timings are the board's, as LilyGO's own firmware has them; the start-up values are in hi8561_init.inc.
#include "hw_p4_priv.h"
#include "p4app.h"
#include "photo.h"
#include "tcache.h"
#include "driver/ledc.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "lcd";
#define PIN_BACKLIGHT	51
#define LANE_MBPS	1000
#define PIXEL_MHZ	60

static const uint8_t init_table[] = {
#include "hi8561_init.inc"
};

static esp_lcd_dsi_bus_handle_t bus;
static esp_lcd_panel_io_handle_t io;
static esp_lcd_panel_handle_t panel;
#define FRAMES 3
#define FRAME_BYTES (LCD_W * LCD_H * sizeof(uint16_t))	// (whole lines of the cache)
static uint8_t *room;			// the frames' memory, one after another: theirs for good
static uint16_t *fbs[FRAMES];
static int back;			// the frame that is drawn in: neither of the next two
static volatile int sent, showing;	// the one that goes out next, or goes out again; and the one going out now
static SemaphoreHandle_t frame_done;
static bool waiting;			// the last one sent may not have begun to go out
static bool on;
static bool fitted;			// it has started once: there is a screen to bring back

// ESP-IDF's driver takes memory for its frames each time it starts and gives it back when it is taken down. Out of the
// heap that was a new place each time: a piece just given back is a little too small for the same request, as the heap
// looks for one. So the frames wandered into the middle of what was free, until the browser found no piece big enough
// for it, or the third frame none, and the screen stayed dark. The driver asks here instead (main/CMakeLists.txt), and
// has the same place every time. What is in it stays: a picture drawn while the screen was off is there when it comes on
static uint32_t lent;			// a bit for each
void *p4_lcd_calloc(size_t n, size_t size, uint32_t caps)
{
	if (room && n * size == FRAME_BYTES)
		for (int i = 0; i < FRAMES; i++)
			if (!(lent >> i & 1)) {
				lent |= 1u << i;
				return room + i * FRAME_BYTES;
			}
	return heap_caps_calloc(n, size, caps);
}

void p4_lcd_free(void *p)
{
	const uintptr_t at = (uintptr_t)p - (uintptr_t)room;	// (under it: a very big number)
	if (room && at < FRAMES * FRAME_BYTES)
		lent &= ~(1u << at / FRAME_BYTES);
	else
		free(p);
}

static void own_frames(void)
{
	for (int i = 0; i < FRAMES; i++)
		fbs[i] = (uint16_t *)(void *)(room + i * FRAME_BYTES);
}

static bool IRAM_ATTR done_cb(esp_lcd_panel_handle_t p, esp_lcd_dpi_panel_event_data_t *e, void *ctx)
{
	(void)p;
	(void)e;
	(void)ctx;
	BaseType_t hp = pdFALSE;
	showing = sent;			// (the driver has just begun with it. If it was sent this instant and isn't said to be yet, the
	xSemaphoreGiveFromISR(frame_done, &hp);	// one before it counts as on the glass for a frame longer: there is a third)
	return hp == pdTRUE;
}

static void cmd(uint8_t c, const uint8_t *d, size_t n)
{
	esp_err_t e = esp_lcd_panel_io_tx_param(io, c, d, n);
	if (e != ESP_OK)
		ESP_LOGW(TAG, "command %02x: %s", c, esp_err_to_name(e));
}

static void backlight_init(void)
{
	// The light's driver dims by how long its enable pin is high, and wants that no faster than 1 kHz
	ledc_timer_config_t t = { .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT,
				 .timer_num = LEDC_TIMER_0,
				  .freq_hz = 1000, .clk_cfg = LEDC_AUTO_CLK };
	ledc_channel_config_t c = { .gpio_num = PIN_BACKLIGHT, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_0,
				    .timer_sel = LEDC_TIMER_0, .duty = 0, .hpoint = 0 };
	ledc_timer_config(&t);
	ledc_channel_config(&c);
}

static uint8_t level;
static void light(uint8_t l)
{
	// 16 steps, the low ones closer together: an eye in the dark tells them apart
	uint32_t duty = l ? (uint32_t)(l * l) * 1000u / 256u + 6u : 0;
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty > 1023 ? 1023 : duty);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void hw_backlight(uint8_t l)
{
	level = l > 16 ? 16 : l;
	if (on)
		light(level);
}

// The controller out of its reset, the DSI, the start-up values, and the frames going out
static bool start(void)
{
	xl_set(XL_LCD_RST_N, false);
	vTaskDelay(pdMS_TO_TICKS(10));
	xl_set(XL_LCD_RST_N, true);
	vTaskDelay(pdMS_TO_TICKS(120));

	esp_lcd_dsi_bus_config_t bc = { .bus_id = 0, .num_data_lanes = 2, .phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
				       .lane_bit_rate_mbps = LANE_MBPS };
	esp_err_t e = esp_lcd_new_dsi_bus(&bc, &bus);
	esp_lcd_dbi_io_config_t ic = { .virtual_channel = 0, .lcd_cmd_bits = 8, .lcd_param_bits = 8 };
	if (e == ESP_OK)
		e = esp_lcd_new_panel_io_dbi(bus, &ic, &io);
	esp_lcd_dpi_panel_config_t pc = {
		.virtual_channel = 0,
		.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
		.dpi_clock_freq_mhz = PIXEL_MHZ,
		.in_color_format = LCD_COLOR_FMT_RGB565,
		.out_color_format = LCD_COLOR_FMT_RGB565,
		.num_fbs = FRAMES,
		.video_timing = { .h_size = LCD_W, .v_size = LCD_H, .hsync_pulse_width = 28, .hsync_back_porch = 26,
				 .hsync_front_porch = 20,
				  .vsync_pulse_width = 2, .vsync_back_porch = 22, .vsync_front_porch = 200 },
	};
	if (e == ESP_OK)
		e = esp_lcd_new_panel_dpi(bus, &pc, &panel);
	if (e != ESP_OK) {
		ESP_LOGE(TAG, "the DSI didn't start: %s", esp_err_to_name(e));
		return false;
	}
	for (size_t i = 0; i + 1 < sizeof(init_table); i += 2u + init_table[i + 1])
		cmd(init_table[i], init_table + i + 2, init_table[i + 1]);
	static const uint8_t te[1] = { 0 };
	cmd(0x35, te, 1);
	vTaskDelay(pdMS_TO_TICKS(30));
	cmd(0x11, NULL, 0);		// out of sleep
	vTaskDelay(pdMS_TO_TICKS(120));
	cmd(0x29, NULL, 0);		// display on
	vTaskDelay(pdMS_TO_TICKS(20));
	void *a = NULL, *b = NULL, *c = NULL;
	sent = showing = 0;
	e = esp_lcd_dpi_panel_get_frame_buffer(panel, FRAMES, &a, &b, &c);
	if (e == ESP_OK) {
		esp_lcd_dpi_panel_event_callbacks_t cbs = { .on_frame_buf_complete = done_cb };
		e = esp_lcd_dpi_panel_register_event_callbacks(panel, &cbs, NULL);
	}
	if (e == ESP_OK)
		e = esp_lcd_panel_init(panel);	// the frames start to go out
	if (e != ESP_OK) {
		ESP_LOGE(TAG, "the panel didn't start: %s", esp_err_to_name(e));
		return false;
	}
	if (a != room)
		ESP_LOGE(TAG, "the frames aren't where they should be");	// (main/CMakeLists.txt)
	fbs[0] = a;
	fbs[1] = b;
	fbs[2] = c;
	waiting = false;
	return true;
}

// All of it taken down again: the DSI, and the controller back into reset. What is drawn meanwhile goes into the frame
// that was drawn in last
static void stop(void)
{
	own_frames();
	waiting = false;
	if (panel)
		esp_lcd_panel_del(panel);
	if (io)
		esp_lcd_panel_io_del(io);
	if (bus)
		esp_lcd_del_dsi_bus(bus);
	panel = NULL;
	io = NULL;
	bus = NULL;
	xl_set(XL_LCD_RST_N, false);
}

static bool start_again(void)
{
	for (int i = 0; i < 3; i++) {
		if (start())
			return true;
		stop();
		if (i == 2)
			break;		// (tried again the next time the screen is wanted)
		tc_trim();		// more room, if that was it
		photo_trim();
		(void)web_make_room();
		vTaskDelay(pdMS_TO_TICKS(100));
	}
	return false;
}

bool p4_lcd_init(void)
{
	backlight_init();
	room = heap_caps_aligned_calloc(128, FRAMES, FRAME_BYTES, MALLOC_CAP_SPIRAM);
	own_frames();			// whether the screen starts or not: so that nothing draws into nothing
	frame_done = xSemaphoreCreateBinary();
	// the DSI's own 2.5 V supply comes from the chip's regulator 3
	esp_ldo_channel_handle_t ldo;
	esp_ldo_channel_config_t lc = { .chan_id = 3, .voltage_mv = 2500 };
	if (esp_ldo_acquire_channel(&lc, &ldo) != ESP_OK) {
		ESP_LOGE(TAG, "no supply for the DSI");
		return false;
	}
	back = 1;
	fitted = start();
	if (fitted)
		ESP_LOGI(TAG, "ready");
	else
		stop();
	return fitted;
}

uint16_t *hw_fb(void) { return fbs[back]; }
uint16_t *hw_frame(void) { return fbs[back]; }
bool hw_frame_keeps(void) { return panel != NULL; }

// Waits until the last one sent has begun to go out
static void begun(void)
{
	if (waiting && panel)
		xSemaphoreTake(frame_done, pdMS_TO_TICKS(60));
	waiting = false;
}

void hw_flush(void)
{
	if (!hw_frame_keeps())
		return;
	begun();			// (each one drawn is seen, and no more are drawn than can be)
	esp_lcd_panel_draw_bitmap(panel, 0, 0, LCD_W, LCD_H, fbs[back]);	// written out of the cache, and next to be sent
	xSemaphoreTake(frame_done, 0);	// a frame that ended before that doesn't count
	sent = back;
	waiting = true;
	const int out = showing;
	for (back = 0; back == sent || back == out; back++)
		;
}

// Off, the panel sleeps and its light is out. Then, if that works here, all that feeds it goes off as well: it takes some
// 90 MB a second out of the PSRAM, and keeps the processor at full speed, for a picture nobody sees. It takes a third of
// a second to come back then, and half that without
bool hw_screen_on(bool want)
{
	static uint32_t slept_ms;	// 0: it hasn't been, since it was started
	if (want == on || (!panel && !(want && fitted))) {	// (there was one: it was taken down here)
		on = want;
		return true;
	}
	if (!want) {
		on = false;
		light(0);
		cmd(0x28, NULL, 0);
		vTaskDelay(pdMS_TO_TICKS(20));
		cmd(0x10, NULL, 0);
		slept_ms = ms_mark(hw_ms());
		if (hw_save_ok(SAVE_SCREEN)) {
			hw_save_try(SAVE_SCREEN, TRY_ON);
			vTaskDelay(pdMS_TO_TICKS(20));
			stop();
			p4_touch_sleep(true);
			hw_save_try(SAVE_SCREEN, TRY_OFF);
		}
		return true;
	}
	if (!panel) {
		hw_save_try(SAVE_SCREEN, TRY_ON);
		if (!start_again()) {
			ESP_LOGE(TAG, "the screen didn't come back");
			return false;	// the mark stays: after the next start it isn't done this way
		}
		hw_flush();		// the picture drawn while it was off
		begun();
		vTaskDelay(pdMS_TO_TICKS(20));
		p4_touch_sleep(false);
		on = true;
		light(level);
		hw_save_try(SAVE_SCREEN, TRY_OFF);
		return true;
	}
	on = true;
	uint32_t gone = hw_ms() - slept_ms;
	if (slept_ms && gone < 120u)	// its supplies take that long to run down
		vTaskDelay(pdMS_TO_TICKS(120u - gone));
	cmd(0x11, NULL, 0);
	vTaskDelay(pdMS_TO_TICKS(120));
	cmd(0x29, NULL, 0);
	vTaskDelay(pdMS_TO_TICKS(20));
	light(level);
	return true;
}
