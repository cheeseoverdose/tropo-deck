// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Display P4's camera: an OmniVision OV2710 on one MIPI CSI lane, 1280 x 720 pictures 25 times a second. The
// ESP32-P4's image processor makes red, green and blue of what the sensor sends, straight into one of three buffers in
// PSRAM; every second one goes through its picture scaler for the screen. All of it, the sensor's supplies included, is
// there only between hw_cam(true) and hw_cam(false).
//
// For the stars (hw_sky) it is all of the sensor, 1920 x 1080, for up to two seconds at a time, and nothing is done to
// what it sends: some of those pictures are only added up.
//
// The wiring, the order of the supplies and how the picture lies are the board's, as LilyGO's drivers have them; the
// sensor's tables are Espressif's (ov2710_init.inc, ov2710_full.inc), and so are the figures its colors are tuned with
// (camtune.c).
//   I2C 2: the sensor 0x36 (16-bit registers), its power chip, an SGM38121, 0x28
#include "hw_p4_priv.h"
#include "camtune.h"
#include "photo.h"
#include "driver/isp.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_cam_ctlr.h"
#include "esp_cam_ctlr_csi.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "camera";
#define FRAME_BYTES	(CAM_W * CAM_H * 3)
#define BUFS		3
#define VIEW_STRIDE	540			// a pixel more than there is of it: the scaler likes even rows
#define VIEW_BYTES	((VIEW_STRIDE * CAM_VIEW_H * 2 + 127) / 128 * 128)
#define SCALE		0.4375f			// 7/16: the scaler works in sixteenths
#define VIEW_X		((CAM_W - CAM_VIEW_W * 16 / 7) / 2)	// 24 columns of the photo at each side aren't in the view
#define SIDE_SCALE	0.375f			// 6/16: the smaller one, with all of them

enum { NO, VIEW, SKY };				// what it is on for: the screen and photos, or the stars
static volatile uint8_t want;			// what was asked for
static volatile bool failed, running;		// how that went; pictures are coming
static volatile uint32_t serial;
static char why[80];				// for a failure: written before failed is set
static TaskHandle_t task;
static bool seen_it;				// it has answered since the start

// ---- The supplies --------------------------------------------------------------------------------------------------
// Its core (DVDD1, 1.5 V), its lines (AVDD1, 1.8 V) and its light-sensitive part (AVDD2, 3 V) go on in that order and off
// in the other: with its lines on and its core off the sensor holds the I2C bus down, and the sound chip with it
static i2c_master_dev_handle_t pmic, sensor;
static bool supply(bool on)
{
	static const p4_regval_t up[] = { { 0x03, 0x7C }, { 0x05, 0x34 }, { 0x06, 0xCA }, { 0x0E, 0x01 }, { 0x0E, 0x05 },
					  { 0x0E, 0x0D } };
	static const p4_regval_t down[] = { { 0x0E, 0x05 }, { 0x0E, 0x01 }, { 0x0E, 0x00 } };
	const p4_regval_t *t = on ? up : down;
	bool ok = pmic != NULL;
	for (int i = 0; ok && i < (on ? 6 : 3); i++) {
		ok = p4_reg_write(pmic, t[i].reg, t[i].val);
		if (t[i].reg == 0x0E)
			vTaskDelay(pdMS_TO_TICKS(3));
	}
	return ok;
}

bool p4_cam_init(void)
{
	uint8_t id = 0;
	pmic = p4_i2c_add(p4_i2c2, 0x28, 400000);
	if (!pmic || !p4_reg_read(pmic, 0x00, &id, 1)) {
		ESP_LOGW(TAG, "its power chip doesn't answer");
		pmic = NULL;
		return false;
	}
	ESP_LOGI(TAG, "power chip %02x", id);
	return supply(false);			// it keeps what it was set to over a restart, and whatever ran here before may have left it on
}

void p4_cam_report(char *t, size_t n, bool *ok)
{
	*ok = pmic && !(want && failed);
	if (!pmic)
		snprintf(t, n, "Its power chip doesn't answer");
	else if (want && failed)
		snprintf(t, n, "%s", why);
	else if (seen_it)
		snprintf(t, n, "OV2710, %s", want ? "on" : "off");
	else
		snprintf(t, n, "Off, not tried yet");
}

// ---- The sensor ----------------------------------------------------------------------------------------------------
static bool sw(uint16_t reg, uint8_t v)
{
	uint8_t b[3] = { (uint8_t)(reg >> 8), (uint8_t)reg, v };
	return i2c_master_transmit(sensor, b, 3, 50) == ESP_OK;
}

static bool sr(uint16_t reg, uint8_t *out, size_t n)
{
	uint8_t b[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
	return i2c_master_transmit_receive(sensor, b, 2, out, n, 50) == ESP_OK;
}

static bool sensor_stream(bool on)
{
	if (on)
		return sw(0x4201, 0x00) && sw(0x4202, 0x00) && sw(0x3008, 0x02);
	return sw(0x3008, 0x42) && sw(0x4201, 0x00) && sw(0x4202, 0x0F);
}

static bool sensor_start(bool sky)
{
	static const uint16_t part[][2] = {
#include "ov2710_init.inc"
	}, whole[][2] = {
#include "ov2710_full.inc"
	};
	const uint16_t (*table)[2] = sky ? whole : part;
	const size_t rows = sky ? sizeof(whole) / sizeof(whole[0]) : sizeof(part) / sizeof(part[0]);
	uint8_t id[2] = { 0, 0 };
	(void)supply(false);
	vTaskDelay(pdMS_TO_TICKS(100));
	if (!supply(true)) {
		snprintf(why, sizeof(why), "The camera's power chip doesn't answer");
		return false;
	}
	vTaskDelay(pdMS_TO_TICKS(30));
	for (int i = 0; i < 25; i++) {
		if (!sensor)
			sensor = p4_i2c_add(p4_i2c2, 0x36, 100000);
		if (sensor && sr(0x300A, id, 2))
			break;
		vTaskDelay(pdMS_TO_TICKS(20));
	}
	if (id[0] != 0x27 || id[1] != 0x10) {
		ESP_LOGE(TAG, "id %02x%02x", id[0], id[1]);
		if (id[0] || id[1])
			snprintf(why, sizeof(why), "The camera is another kind: %02X%02X", id[0], id[1]);
		else
			snprintf(why, sizeof(why), "The camera doesn't answer");
		return false;
	}
	seen_it = true;
	bool ok = true;
	for (size_t i = 0; ok && i < rows; i++) {
		if (table[i][0] == 0xFFFE)
			vTaskDelay(pdMS_TO_TICKS(table[i][1]) + 1);
		else
			ok = sw(table[i][0], (uint8_t)table[i][1]);
	}
	if (sky) {
		// how long, how much amplified and how many lines a picture: by hand. And nothing is mended: a star looks like a fault to what does
		// that (0x5000: bright dots, dark dots, the lens's dim corners), and no color is made stronger (0x5001)
		uint8_t v = 0;
		ok = ok && sw(0x3503, 0x07) && sr(0x5000, &v, 1) && sw(0x5000, (uint8_t)(v & ~0x86)) && sw(0x5001, 0x4E);
	} else {
		// how bright a picture its own exposure aims for, and how far off that it lets it wander
		const int target = 0x30, low = target * 23 / 25, high = target * 27 / 25;
		ok = ok && sw(0x3A0F, (uint8_t)high) && sw(0x3A10, (uint8_t)low) && sw(0x3A1B, (uint8_t)(high + 1)) &&
			sw(0x3A1E, (uint8_t)(low - 1)) && sw(0x3A11, (uint8_t)(2 * high)) && sw(0x3A1F, (uint8_t)(low / 2));
	}
	if (!ok)
		snprintf(why, sizeof(why), "The camera stopped answering");
	return ok;
}

// ---- The pictures --------------------------------------------------------------------------------------------------
// One buffer is being filled, one was filled last. A photo being saved can hold a third, or the scaler. With no other free
// the next picture goes into the one just filled, and what was in that is lost: the screen stops for a moment, no more
static uint8_t *buf[BUFS];
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static volatile int filling = -1, next = -1, newest = -1, held = -1, scaling = -1;
static volatile uint32_t frames;
static volatile int64_t came_us;		// when the newest one was all there

static bool IRAM_ATTR get_cb(esp_cam_ctlr_handle_t h, esp_cam_ctlr_trans_t *t, void *ctx)
{
	(void)h;
	(void)ctx;
	portENTER_CRITICAL_SAFE(&mux);		// (the first time it isn't an interrupt that asks)
	int k = -1;
	for (int i = 0; i < BUFS; i++)
		if (i != filling && i != held && i != scaling && (k < 0 || k == newest))
			k = i;
	if (k < 0)
		k = filling;
	if (filling < 0)
		filling = k;			// the first of all: nothing was being filled
	next = k;
	portEXIT_CRITICAL_SAFE(&mux);
	t->buffer = buf[k];
	t->buflen = FRAME_BYTES;
	return false;
}

static bool IRAM_ATTR done_cb(esp_cam_ctlr_handle_t h, esp_cam_ctlr_trans_t *t, void *ctx)
{
	(void)h;
	(void)t;
	(void)ctx;
	BaseType_t hp = pdFALSE;
	portENTER_CRITICAL_ISR(&mux);
	if (next != filling) {
		newest = filling;
		filling = next;
		came_us = esp_timer_get_time();
		frames++;
	}
	portEXIT_CRITICAL_ISR(&mux);
	vTaskNotifyGiveFromISR(task, &hp);
	return hp == pdTRUE;
}

static void buffers_free(void)			// but one that a photo is being made of
{
	for (int i = 0; i < BUFS; i++) {
		portENTER_CRITICAL(&mux);
		uint8_t *b = i == held ? NULL : buf[i];
		if (b)
			buf[i] = NULL;
		portEXIT_CRITICAL(&mux);
		free(b);
	}
}

// (The map's tiles can be asked to make room by the screens' task only: photos_poll sees to that before it asks for the
// camera)
bool hw_cam_room(void)
{
	return heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > BUFS * FRAME_BYTES + (2u << 20) &&
		heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) > BUFS * FRAME_BYTES + 4096u;
}

static bool buffers_get(void)
{
	for (int again = 0; again < 2; again++) {
		bool all = true;
		for (int i = 0; i < BUFS; i++) {
			if (!buf[i])
				buf[i] = heap_caps_aligned_alloc(128, FRAME_BYTES, MALLOC_CAP_SPIRAM);
			all &= buf[i] != NULL;
		}
		if (all)
			return true;
		photo_trim();			// small photos: they are read again when they are wanted
	}
	snprintf(why, sizeof(why), "There isn't the memory for it");
	return false;
}

// ---- For the screen ------------------------------------------------------------------------------------------------
static ppa_client_handle_t ppa;
static uint16_t *view;
static SemaphoreHandle_t view_mx;
static bool view_there, view_side;		// there is a picture in it, and it is the smaller one
static volatile bool side_wanted;
static bool flips_known, blue_first, flip_x, flip_y;

static bool scale(const uint8_t *in, int w, int h, int x, int bw, uint16_t *out, size_t bytes, int ow, int oh, float by)
{
	ppa_srm_oper_config_t c = {
		.in = { .buffer = in, .pic_w = (uint32_t)w, .pic_h = (uint32_t)h, .block_w = (uint32_t)bw, .block_h = (uint32_t)h,
			.block_offset_x = (uint32_t)x, .srm_cm = PPA_SRM_COLOR_MODE_RGB888 },
		.out = { .buffer = out, .buffer_size = bytes, .pic_w = (uint32_t)ow, .pic_h = (uint32_t)oh,
			 .srm_cm = PPA_SRM_COLOR_MODE_RGB565 },
		.rotation_angle = PPA_SRM_ROTATION_ANGLE_0,
		.scale_x = by,
		.scale_y = by,
		.mirror_y = true,		// as LilyGO's camera page has it: upright then, and as in a mirror
		.mode = PPA_TRANS_MODE_BLOCKING,
	};
	return ppa_do_scale_rotate_mirror(ppa, &c) == ESP_OK;
}

// What the scaler did to make that of it says how the picture lies in the buffers, for the photo: a small one with a
// different color in each corner is put through it first. That also tells which of a pixel's bytes it takes for blue
#define T 32
static bool find_flips(void)
{
	uint8_t *in = heap_caps_aligned_calloc(128, 1, T * T * 3, MALLOC_CAP_SPIRAM);
	uint16_t *out = heap_caps_aligned_calloc(128, 1, T * T * 2, MALLOC_CAP_SPIRAM);
	bool ok = in && out;
	for (int y = 0; ok && y < T; y++)
		for (int x = 0; x < T; x++) {
			int corner = (y >= T / 2) * 2 + (x >= T / 2);	// the first byte, the last, the middle one, none
			if (corner < 3)
				in[(y * T + x) * 3 + (corner == 0 ? 0 : corner == 1 ? 2 : 1)] = 255;
		}
	ok = ok && scale(in, T, T, 0, T, out, T * T * 2, T, T, 1.0f);
	int green = -1, first = 0;
	if (ok) {
		uint16_t at[4] = { out[8 * T + 8], out[8 * T + 24], out[24 * T + 8], out[24 * T + 24] };
		for (int i = 0; i < 4; i++)
			if ((at[i] >> 5 & 63) > 40 && (at[i] >> 11) < 16 && (at[i] & 31) < 16)
				green = i;
		ok = green >= 0;
		if (ok) {			// it went in at the bottom left: 2. Its place says what turned over, and the first byte's with it
			bool over = green < 2, across = green & 1;
			first = (over ? 2 : 0) + (across ? 1 : 0);
			blue_first = (at[first] & 31) > 16 && (at[first] >> 11) < 16;
			// what the screen shows is upright and as in a mirror: turned over once more across, it is as others see it
			flip_x = !across;
			flip_y = over;
		}
		ESP_LOGI(TAG, "scaler: %04x %04x %04x %04x", at[0], at[1], at[2], at[3]);
	}
	free(in);
	free(out);
	return ok;
}
#undef T

static bool preview(void)
{
	portENTER_CRITICAL(&mux);
	int k = scaling = newest;
	portEXIT_CRITICAL(&mux);
	if (k < 0)
		return true;
	const bool side = side_wanted;
	xSemaphoreTake(view_mx, portMAX_DELAY);
	bool ok = side ? scale(buf[k], CAM_W, CAM_H, 0, CAM_W, view, VIEW_BYTES, VIEW_STRIDE, CAM_SIDE_H, SIDE_SCALE) :
		scale(buf[k], CAM_W, CAM_H, VIEW_X, CAM_VIEW_W * 16 / 7, view, VIEW_BYTES, VIEW_STRIDE, CAM_VIEW_H, SCALE);
	view_there = ok;
	view_side = side;
	xSemaphoreGive(view_mx);
	portENTER_CRITICAL(&mux);
	scaling = -1;
	portEXIT_CRITICAL(&mux);
	if (ok) {
		serial++;
		running = want == VIEW;
	}
	return ok;
}

bool hw_cam_view(uint16_t *dst, int stride, bool side)
{
	side_wanted = side;
	if (!running || !view_mx)
		return false;
	xSemaphoreTake(view_mx, portMAX_DELAY);
	bool ok = view_there && view && view_side == side;
	const int w = side ? CAM_SIDE_W : CAM_VIEW_W, h = side ? CAM_SIDE_H : CAM_VIEW_H;
	for (int y = 0; ok && y < h; y++)
		memcpy(dst + y * stride, view + y * VIEW_STRIDE, (size_t)w * sizeof(uint16_t));
	xSemaphoreGive(view_mx);
	return ok;
}

bool hw_cam_hold(cam_frame_t *f)
{
	portENTER_CRITICAL(&mux);
	bool ok = running && want == VIEW && held < 0 && newest >= 0;
	if (ok)
		held = newest;
	int k = held;
	portEXIT_CRITICAL(&mux);
	if (!ok)
		return false;
	// what the processor may have in its cache of it from before isn't what is there now
	esp_cache_msync(buf[k], FRAME_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
	*f = (cam_frame_t){ .px = buf[k], .blue_first = blue_first, .flip_x = flip_x, .flip_y = flip_y };
	return true;
}

void hw_cam_release(void)
{
	uint8_t *b = NULL;
	portENTER_CRITICAL(&mux);
	if (held >= 0 && !want && filling < 0) {	// the camera has been turned off since: nobody else gives it back
		b = buf[held];
		buf[held] = NULL;
	}
	held = -1;
	portEXIT_CRITICAL(&mux);
	free(b);
}

// ---- The image processor -------------------------------------------------------------------------------------------
static esp_cam_ctlr_handle_t csi;
static isp_proc_handle_t isp;
static bool csi_on, csi_started, isp_on;
static float kelvin;				// of the light, smoothed
static int kelvin_set, gain_set, luma_set;

static void colors(int k, int luma)
{
	esp_isp_ccm_config_t c = { .saturation = true, .flags.update_once_configured = 1 };
	cam_matrix(k, luma, c.matrix);
	esp_isp_ccm_configure(isp, &c);
	uint8_t x[16], y[16];
	isp_gamma_curve_points_t p;
	cam_curve(luma, x, y);
	for (int i = 0; i < 16; i++) {
		p.pt[i].x = x[i];
		p.pt[i].y = y[i];
	}
	esp_isp_gamma_configure(isp, COLOR_COMPONENT_R, &p);
	esp_isp_gamma_configure(isp, COLOR_COMPONENT_G, &p);
	esp_isp_gamma_configure(isp, COLOR_COMPONENT_B, &p);
}

static void detail(const cam_detail_t *d)
{
	esp_isp_bf_config_t b = { .denoising_level = d->noise, .flags.update_once_configured = 1 };
	memcpy(b.bf_template, d->noise_w, 9);
	esp_isp_bf_configure(isp, &b);
	esp_isp_sharpen_config_t s = { .h_thresh = d->hi, .l_thresh = d->lo, .flags.update_once_configured = 1 };
	s.h_freq_coeff.integer = d->strong32 >> 5;
	s.h_freq_coeff.decimal = d->strong32 & 31;
	s.m_freq_coeff.integer = d->weak32 >> 5;
	s.m_freq_coeff.decimal = d->weak32 & 31;
	memcpy(s.sharpen_template, d->edge_w, 9);
	esp_isp_sharpen_configure(isp, &s);
}

// By what the sensor says of the light, a few times a second
static void tune(void)
{
	uint8_t avg[3], g[2];
	if (!sr(0x5196, avg, 3) || !sr(0x350A, g, 2))
		return;
	int gain = 16 + (g[1] & 15), luma = avg[1], k = cam_kelvin(avg[0], avg[1], avg[2]);
	for (int b = (g[0] & 1) << 4 | g[1] >> 4; b; b >>= 1)	// each of these five bits doubles it
		if (b & 1)
			gain *= 2;
	gain /= 16;
	if (k)
		kelvin = kelvin > 0 ? kelvin + ((float)k - kelvin) * 0.3f : (float)k;
	if (abs((int)kelvin - kelvin_set) > 200 || abs(luma - luma_set) > 12) {
		kelvin_set = (int)kelvin;
		luma_set = luma;
		colors(kelvin_set, luma);
	}
	if (cam_detail(gain) != cam_detail(gain_set)) {
		gain_set = gain;
		detail(cam_detail(gain));
	}
}

static bool isp_start(void)
{
	esp_isp_processor_cfg_t c = {
		.clk_hz = 240 * 1000 * 1000,
		.input_data_source = ISP_INPUT_DATA_SOURCE_CSI,
		.input_data_color_type = ISP_COLOR_RAW10,
		.output_data_color_type = ISP_COLOR_RGB888,
		.h_res = CAM_W,
		.v_res = CAM_H,
		.bayer_order = COLOR_RAW_ELEMENT_ORDER_BGGR,
	};
	if (esp_isp_new_processor(&c, &isp) != ESP_OK)
		return false;
	esp_isp_demosaic_config_t d = { .grad_ratio = { .integer = 1, .decimal = 0 } };
	esp_isp_demosaic_configure(isp, &d);
	esp_isp_demosaic_enable(isp);
	kelvin = 0;
	kelvin_set = 5500;
	luma_set = 80;
	gain_set = 1;
	colors(kelvin_set, luma_set);
	detail(cam_detail(gain_set));
	esp_isp_bf_enable(isp);
	esp_isp_ccm_enable(isp);
	esp_isp_gamma_enable(isp);
	esp_isp_sharpen_enable(isp);
	isp_on = esp_isp_enable(isp) == ESP_OK;
	return isp_on;
}

// ---- For the stars -------------------------------------------------------------------------------------------------
// The chip looks for as long as it is told, and a picture lasts a few lines longer: 65,535 of 30.25 us at the most. What is changed
// while it looks is so from the next picture on, or the one after
#define SKY_BYTES	(SKY_W * SKY_H * 10 / 8)	// four dots in five bytes: the top eight bits of each, then the last two of all four
#define SKY_ROWS_US	(int64_t)(SKY_H * SKY_LINE_US)	// from the first row's end to the last one's
#define SKY_SHORTEST	1322				// lines of a picture: 40 ms
static struct {
	volatile uint8_t state;		// SKY_*
	uint16_t *sum;
	int looks, lines, gain;		// what was asked for
	bool begun;			// ... has been told to the chip
	int skip;			// so many pictures aren't for it yet: what is changed is so from the second one on
	int set_lines, set_gain, high;	// what the chip has been told: also how many lines a picture is
	bool alone;			// how long a picture is, is said in one place only: in both, this chip adds them up
	volatile int n;
	int64_t first_us, last_us;
	uint32_t last_nth;		// ... and which picture of all that was
	double mids;
	hw_sky_t is;
} sky;
static bool sky_set(int lines, int gain)
{
	const int high = lines + 24 > SKY_SHORTEST ? lines + 24 : SKY_SHORTEST, bits = gain >= 16 ? 0xF0 : gain >= 8 ? 0x70 : gain >= 4 ? 0x30 : gain >= 2 ? 0x10 : 0;
	const int more = sky.alone ? 0 : high;
	const uint32_t e = (uint32_t)lines << 4;	// in sixteenths of a line
	return sw(0x380E, (uint8_t)(high >> 8)) && sw(0x380F, (uint8_t)high) && sw(0x350C, (uint8_t)(more >> 8)) && sw(0x350D, (uint8_t)more) &&
		sw(0x3500, (uint8_t)(e >> 16 & 15)) && sw(0x3501, (uint8_t)(e >> 8)) && sw(0x3502, (uint8_t)e) && sw(0x350A, 0) && sw(0x350B, (uint8_t)bits) &&
		(sky.high = high, true);
}

static void sky_add(const uint8_t *p, uint16_t *s)
{
	for (int i = 0; i < SKY_W * SKY_H; i += 4, p += 5, s += 4) {
		const uint32_t low = p[4];
		s[0] = (uint16_t)(s[0] + ((uint32_t)p[0] << 2 | (low & 3)));
		s[1] = (uint16_t)(s[1] + ((uint32_t)p[1] << 2 | (low >> 2 & 3)));
		s[2] = (uint16_t)(s[2] + ((uint32_t)p[2] << 2 | (low >> 4 & 3)));
		s[3] = (uint16_t)(s[3] + ((uint32_t)p[3] << 2 | low >> 6));
	}
}

static bool sky_isp(void)			// it only hands on what comes
{
	esp_isp_processor_cfg_t c = {
		.clk_hz = 240 * 1000 * 1000,
		.input_data_source = ISP_INPUT_DATA_SOURCE_CSI,
		.input_data_color_type = ISP_COLOR_RAW10,
		.output_data_color_type = ISP_COLOR_RAW10,
		.h_res = SKY_W,
		.v_res = SKY_H,
		.bayer_order = COLOR_RAW_ELEMENT_ORDER_BGGR,
		.flags.bypass_isp = 1,
	};
	return esp_isp_new_processor(&c, &isp) == ESP_OK;
}

static bool sky_asked(void)			// what was asked for is told to the chip. False: it doesn't answer
{
	const bool other = sky.lines != sky.set_lines || sky.gain != sky.set_gain;
	if (other && !sky_set(sky.lines, sky.gain))
		return false;
	sky.set_lines = sky.lines;
	sky.set_gain = sky.gain;
	sky.skip = other ? 2 : 0;
	return sky.begun = true;
}

static bool sky_frame(void)			// a picture has come, and the next one is begun. False: the chip doesn't answer
{
	portENTER_CRITICAL(&mux);
	const int k = scaling = newest;
	const int64_t us = came_us, mid = us - SKY_ROWS_US / 2;	// (its last row is read that much later than the one in the middle)
	const uint32_t nth = frames;
	const uint8_t state = sky.state;
	portEXIT_CRITICAL(&mux);
	bool ok = true;
	if (state == SKY_WAITS) {
		if (sky.begun)
			sky.skip--;
		else
			ok = sky_asked();
		if (ok && sky.skip == 0) {		// the next one is the first
			sky.n = 0;
			sky.mids = 0;
			sky.last_us = us;
			sky.last_nth = nth;
			sky.first_us = mid;
			sky.is.from = (uint32_t)(mid / 1000);
			portENTER_CRITICAL(&mux);
			if (sky.state == SKY_WAITS)
				sky.state = SKY_LOOKS;
			portEXIT_CRITICAL(&mux);
		}
	} else if (state == SKY_LOOKS && k >= 0) {
		const uint32_t apart = (uint32_t)(us - sky.last_us), all = (uint32_t)((float)sky.high * SKY_LINE_US), each = (uint32_t)((float)sky.lines * SKY_LINE_US);
		if (sky.n == 0)
			memset(sky.sum, 0, SKY_W * SKY_H * sizeof(uint16_t));
		esp_cache_msync(buf[k], SKY_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
		sky_add(buf[k], sky.sum);
		sky.is.each_us = each < apart ? each : apart;	// (a look can't be longer than its picture is)
		sky.is.apart_us = apart;
		sky.is.to = (uint32_t)(mid / 1000);
		sky.mids += (double)(mid - sky.is.each_us / 2 - sky.first_us) / 1000.0;
		const bool next_to = nth == sky.last_nth + 1;	// (of short ones some go by while one is added up)
		sky.last_us = us;
		sky.last_nth = nth;
		sky.n = sky.n + 1;
		sky.is.mid = sky.mids / sky.n;
		if (!sky.alone && next_to && apart > all + all / 2) {	// two pictures' time from one to the next: from the next look on without that
			ESP_LOGW(TAG, "a picture of %d lines takes %lu ms", sky.high, (unsigned long)(apart / 1000));
			sky.alone = true;
			sky.set_lines = 0;
		}
		if (sky.n >= sky.looks) {
			portENTER_CRITICAL(&mux);
			if (sky.state == SKY_LOOKS)
				sky.state = SKY_DONE;
			portEXIT_CRITICAL(&mux);
		}
	}
	portENTER_CRITICAL(&mux);
	scaling = -1;
	portEXIT_CRITICAL(&mux);
	running = want == SKY;
	return ok;
}

bool hw_sky_flips(void) { return flip_x && flip_y; }
bool hw_sky_look(uint16_t *sum, int looks, int lines, int gain)
{
	if (want != SKY || !running || sky.state == SKY_WAITS || sky.state == SKY_LOOKS)
		return false;
	portENTER_CRITICAL(&mux);
	sky.sum = sum;
	sky.looks = looks < 1 ? 1 : looks > 60 ? 60 : looks;	// (more than 64 don't go into sixteen bits)
	sky.lines = lines < 1 ? 1 : lines > SKY_LONGEST ? SKY_LONGEST : lines;
	sky.gain = gain;
	sky.begun = false;
	sky.n = 0;
	sky.is = (hw_sky_t){ 0 };
	sky.state = SKY_WAITS;
	portEXIT_CRITICAL(&mux);
	return true;
}
void hw_sky_state(hw_sky_t *k)
{
	portENTER_CRITICAL(&mux);
	*k = sky.is;
	k->state = sky.state;
	k->looks = (uint8_t)sky.n;
	portEXIT_CRITICAL(&mux);
}
void hw_sky_stop(void)
{
	portENTER_CRITICAL(&mux);
	sky.state = SKY_NONE;
	portEXIT_CRITICAL(&mux);
	while (scaling >= 0)			// (it may be adding one up just now)
		vTaskDelay(1);
}

// ---- All of it, on and off ------------------------------------------------------------------------------------------
static bool sky_start(void)
{
	// how the scaler turns a picture over says how it lies (find_flips): asked once
	ppa_client_config_t pc = { .oper_type = PPA_OPERATION_SRM };
	if (!flips_known && ppa_register_client(&pc, &ppa) == ESP_OK) {
		flips_known = find_flips();
		ppa_unregister_client(ppa);
	}
	ppa = NULL;
	sky.set_lines = sky.set_gain = 0;
	sky.state = SKY_NONE;
	esp_cam_ctlr_csi_config_t cc = {
		.ctlr_id = 0,
		.h_res = SKY_W,
		.v_res = SKY_H,
		.data_lane_num = 1,
		.lane_bit_rate_mbps = 800,
		.input_data_color_type = CAM_CTLR_COLOR_RAW10,
		.output_data_color_type = CAM_CTLR_COLOR_RAW10,
		.queue_items = 1,
		.bk_buffer_dis = true,
	};
	const esp_cam_ctlr_evt_cbs_t cbs = { .on_get_new_trans = get_cb, .on_trans_finished = done_cb };
	bool ok = esp_cam_new_csi_ctlr(&cc, &csi) == ESP_OK;
	ok = ok && sky_isp();
	ok = ok && esp_cam_ctlr_register_event_callbacks(csi, &cbs, NULL) == ESP_OK;
	ok = ok && (csi_on = esp_cam_ctlr_enable(csi) == ESP_OK);
	ok = ok && (csi_started = esp_cam_ctlr_start(csi) == ESP_OK);
	if (!ok)
		snprintf(why, sizeof(why), "The camera's receiver didn't start");
	return ok;
}

static bool start(int what)
{
	why[0] = 0;
	serial = 0;
	view_there = false;
	if (!sensor_start(what == SKY))
		return false;
	if (!view_mx)
		view_mx = xSemaphoreCreateMutex();
	if (!buffers_get())
		return false;
	filling = next = newest = scaling = -1;
	if (what == SKY) {
		if (!sky_start())
			return false;
		if (!sensor_stream(true)) {
			snprintf(why, sizeof(why), "The camera stopped answering");
			return false;
		}
		ESP_LOGI(TAG, "on, for the stars");
		return true;
	}
	if (!view)
		view = heap_caps_aligned_calloc(128, 1, VIEW_BYTES, MALLOC_CAP_SPIRAM);
	ppa_client_config_t pc = { .oper_type = PPA_OPERATION_SRM };
	if (!view || (!ppa && ppa_register_client(&pc, &ppa) != ESP_OK)) {
		ppa = NULL;
		snprintf(why, sizeof(why), "The picture scaler didn't start");
		return false;
	}
	if (!flips_known && !(flips_known = find_flips())) {
		snprintf(why, sizeof(why), "The picture scaler doesn't work");
		return false;
	}
	esp_cam_ctlr_csi_config_t cc = {
		.ctlr_id = 0,
		.h_res = CAM_W,
		.v_res = CAM_H,
		.data_lane_num = 1,
		.lane_bit_rate_mbps = 800,
		.input_data_color_type = CAM_CTLR_COLOR_RGB888,		// what the image processor hands on
		.output_data_color_type = CAM_CTLR_COLOR_RGB888,
		.queue_items = 1,
		.bk_buffer_dis = true,
	};
	const esp_cam_ctlr_evt_cbs_t cbs = { .on_get_new_trans = get_cb, .on_trans_finished = done_cb };
	bool ok = esp_cam_new_csi_ctlr(&cc, &csi) == ESP_OK;
	ok = ok && isp_start();
	ok = ok && esp_cam_ctlr_register_event_callbacks(csi, &cbs, NULL) == ESP_OK;
	ok = ok && (csi_on = esp_cam_ctlr_enable(csi) == ESP_OK);
	ok = ok && (csi_started = esp_cam_ctlr_start(csi) == ESP_OK);
	if (!ok) {
		snprintf(why, sizeof(why), "The camera's receiver didn't start");
		return false;
	}
	if (!sensor_stream(true)) {
		snprintf(why, sizeof(why), "The camera stopped answering");
		return false;
	}
	ESP_LOGI(TAG, "on");
	return true;
}

static void stop(void)				// from wherever start got to
{
	running = false;
	if (sensor)
		(void)sensor_stream(false);
	if (csi_started) {
		esp_cam_ctlr_stop(csi);
		vTaskDelay(pdMS_TO_TICKS(50));	// a picture's time: whatever was still on its way is over
	}
	if (isp) {
		if (isp_on)
			esp_isp_disable(isp);
		esp_isp_del_processor(isp);
	}
	if (csi) {
		if (csi_on)
			esp_cam_ctlr_disable(csi);
		esp_cam_ctlr_del(csi);
	}
	csi = NULL;
	isp = NULL;
	csi_on = csi_started = isp_on = false;
	(void)supply(false);
	if (ppa)
		ppa_unregister_client(ppa);
	ppa = NULL;
	portENTER_CRITICAL(&mux);
	filling = next = newest = scaling = -1;
	portEXIT_CRITICAL(&mux);
	buffers_free();
	if (view_mx) {
		xSemaphoreTake(view_mx, portMAX_DELAY);
		free(view);
		view = NULL;
		view_there = false;
		xSemaphoreGive(view_mx);
	}
	ESP_LOGI(TAG, "off");
}

static void cam_task(void *arg)
{
	(void)arg;
	int up = NO;
	uint32_t seen = 0, n = 0, last_ms = 0;
	for (;;) {
		if (up != NO && want != up) {
			stop();
			up = NO;
		} else if (want != NO && up == NO && !failed) {
			const int what = want;
			up = start(what) ? what : NO;
			if (up == NO) {
				stop();
				failed = want != NO;
			}
			seen = frames;
			n = 0;
			last_ms = hw_ms();
		}
		if (up == NO) {
			if (want == NO || failed)
				ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
			continue;
		}
		ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
		const char *wrong = NULL;
		uint32_t f = frames;
		if (f == seen) {
			// (a picture of the stars takes two seconds, and two of those if the chip counts another way)
			if (hw_ms() - last_ms > (up == SKY ? 7000u : 1500u) && want == up) {
				ESP_LOGE(TAG, "no pictures come");
				wrong = "The camera sends no picture";
			}
		} else {
			seen = f;
			last_ms = hw_ms();
			if (up == SKY)
				wrong = sky_frame() ? NULL : "The camera stopped answering";
			else if (++n % 2 == 0 && !preview())
				wrong = "The picture scaler stopped";
			else if (n % 10 == 5)
				tune();
		}
		if (wrong) {
			snprintf(why, sizeof(why), "%s", wrong);
			stop();
			up = NO;
			failed = want != NO;
		}
	}
}

static void turn_on(int what)
{
	if (what == want)
		return;
	if (!task && xTaskCreatePinnedToCore(cam_task, "camera", 6144, NULL, 4, &task, 0) != pdPASS) {
		task = NULL;
		return;
	}
	failed = false;
	running = false;
	want = (uint8_t)what;
	xTaskNotifyGive(task);
}
void hw_cam(bool on) { turn_on(on ? VIEW : NO); }
void hw_sky(void) { turn_on(SKY); }

int hw_cam_state(char *text, size_t n)
{
	bool bad = want && failed;
	if (text && n)
		snprintf(text, n, "%s", bad ? why : "");
	return !want ? CAM_OFF : bad ? CAM_FAILED : running ? CAM_RUNNING : CAM_STARTING;
}
uint32_t hw_cam_serial(void) { return running ? serial : 0; }
