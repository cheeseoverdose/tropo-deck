// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Sound on the T-Display P4: one chip, an Everest ES8311 (I2C 0x18 on the second bus), is the microphone's converter
// and the speaker's, on one I2S both ways: this end makes the clocks (4.096 MHz, 16 kHz, 16 bits, two channels) and
// keeps them running, sending silence when there is nothing else. Its register values are the ones Espressif's driver
// for the chip writes for these clocks (esp-bsp, es8311.c); the gains start from LilyGO's own.
//
// The chip, the speaker's amplifier and the clocks take power for silence as much as for sound, so all of it is off but
// for a few seconds round each use. It takes some 50 ms to come on. The I2S's buffers go with it: they take some 35 KB of
// the chip's own memory, which is short, and Wi-Fi and USB can use no other.
//
// The speaker has one user at a time: a beep, a memo being played, or CW's tone.
#include "hw_p4_priv.h"
#include "../voice.h"
#include "driver/i2s_std.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <math.h>
#include <string.h>

static const char *TAG = "sound";
#define PIN_MCLK	13
#define PIN_BCLK	12
#define PIN_WS		9
#define PIN_DOUT	10
#define PIN_DIN		11
#define RATE		16000
#define BUFS		48
#define BUF_FRAMES	60		// 3.75 ms each, so a tone can start soon after it is asked for: 180 ms in all
#define RING_MS		(BUFS * BUF_FRAMES * 1000 / RATE)
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static i2c_master_dev_handle_t codec;
static i2s_chan_handle_t tx, rx;
static SemaphoreHandle_t spk;
static QueueHandle_t beeps;
static bool ok, mic_on;
static int fill;			// how much of one of the driver's buffers was written last (put)
typedef struct { int hz, ms; } beep_t;	// ms 0: only to have it all on

static bool mute(bool m) { return p4_reg_write(codec, 0x31, m ? 0x60 : 0x00); }

static bool codec_setup(void)
{
	if (!p4_reg_write(codec, 0x00, 0x1F))	// back to how it starts
		return false;
	vTaskDelay(pdMS_TO_TICKS(20));
	static const p4_regval_t t[] = {
		{ 0x00, 0x00 }, { 0x00, 0x80 },	// out of reset, powered, following our clocks
		{ 0x01, 0x3F },			// all its clocks on, from the MCLK pin
		{ 0x02, 0x00 }, { 0x03, 0x10 }, { 0x04, 0x10 }, { 0x05, 0x00 },	// 4.096 MHz in, 16 kHz: no division
		{ 0x06, 0x03 }, { 0x07, 0x00 }, { 0x08, 0xFF },
		{ 0x09, 0x0C }, { 0x0A, 0x0C },	// I2S, 16 bits, in and out
		{ 0x0D, 0x01 }, { 0x0E, 0x02 }, { 0x12, 0x00 }, { 0x13, 0x10 },	// the analog side, the two converters, the output
		{ 0x1C, 0x6A }, { 0x37, 0x08 },	// the microphone's own offset taken out; no equalizer on the speaker
		{ 0x14, 0x1A }, { 0x16, 0x05 }, { 0x17, 0xBF },	// the microphone: 30 dB of amplifier, 30 dB more after it
		{ 0x32, 0xBF },			// the speaker at 0 dB: voice.c and the beeps set how loud
	};
	return p4_regs(codec, t, (int)(sizeof(t) / sizeof(t[0]))) && mute(true);
}

// ---- On and off ---------------------------------------------------------------------------------------------------
#define REST_MS 4000u			// off so long after the last use
static void channels_off(void)
{
	if (tx)
		i2s_del_channel(tx);
	if (rx)
		i2s_del_channel(rx);
	tx = rx = NULL;
}
static bool channels(void)		// the I2S, both ways, stopped. False: it, or the memory for it, isn't to be had
{
	i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
	cc.dma_desc_num = BUFS;
	cc.dma_frame_num = BUF_FRAMES;
	cc.auto_clear_after_cb = true;	// silence when nothing new was written
	const i2s_std_config_t sc = {
		.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
		.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
		.gpio_cfg = { .mclk = PIN_MCLK, .bclk = PIN_BCLK, .ws = PIN_WS, .dout = PIN_DOUT, .din = PIN_DIN },
	};
	esp_err_t e = i2s_new_channel(&cc, &tx, &rx);
	if (e != ESP_OK)
		tx = rx = NULL;
	if (e == ESP_OK)
		e = i2s_channel_init_std_mode(tx, &sc);
	if (e == ESP_OK)
		e = i2s_channel_init_std_mode(rx, &sc);
	if (e != ESP_OK) {
		ESP_LOGW(TAG, "no I2S: %s", esp_err_to_name(e));
		channels_off();
	}
	return e == ESP_OK;
}

static SemaphoreHandle_t pw;
static bool live;
static int users;
static uint32_t used_ms;
bool hw_sound_on(void) { return live; }

static bool begin(void)			// on, and it stays on until end()
{
	xSemaphoreTake(pw, portMAX_DELAY);
	if (!live) {
		xl_set(XL_AUDIO, true);		// the amplifier and the chip's analog side
		vTaskDelay(pdMS_TO_TICKS(20));
		fill = 0;
		live = channels() && i2s_channel_enable(tx) == ESP_OK;
		if (live && !codec_setup()) {
			i2s_channel_disable(tx);
			live = false;
		}
		if (!live) {
			channels_off();
			xl_set(XL_AUDIO, false);
		}
	}
	bool up = live;
	if (up)
		users++;
	xSemaphoreGive(pw);
	return up;
}

static void end(void)
{
	xSemaphoreTake(pw, portMAX_DELAY);
	users--;
	used_ms = hw_ms();
	xSemaphoreGive(pw);
}

static void rest(void)			// now and then, from the beeps' task: off, if nobody has used it for a while
{
	static const p4_regval_t t[] = {	// each part of the chip off, then its clocks
		{ 0x32, 0x00 }, { 0x17, 0x00 }, { 0x0E, 0xFF }, { 0x12, 0x02 }, { 0x14, 0x00 }, { 0x0D, 0xFA }, { 0x15, 0x00 },
		{ 0x02, 0x10 }, { 0x00, 0x00 }, { 0x00, 0x1F }, { 0x01, 0x30 }, { 0x01, 0x00 }, { 0x45, 0x00 }, { 0x0D, 0xFC },
		{ 0x02, 0x00 },
	};
	xSemaphoreTake(pw, portMAX_DELAY);
	if (live && !users && hw_ms() - used_ms > REST_MS) {
		p4_regs(codec, t, (int)(sizeof(t) / sizeof(t[0])));
		i2s_channel_disable(tx);
		channels_off();
		xl_set(XL_AUDIO, false);
		live = false;
	}
	xSemaphoreGive(pw);
}

void p4_audio_stop(void)		// before the whole radio is switched off: whoever is using it
{
	if (pw) {
		xSemaphoreTake(pw, portMAX_DELAY);
		users = 0;
		used_ms = hw_ms() - REST_MS - 1u;
		xSemaphoreGive(pw);
		rest();
	}
	xl_set(XL_AUDIO, false);
}

// ---- The speaker --------------------------------------------------------------------------------------------------
// One channel onto both. What is written always ends on a whole buffer (quiet): the rest of a part-filled one would go
// out when its turn came round again, out of its place
static int put(const int16_t *pcm, int n, uint32_t timeout_ms)
{
	int16_t two[2 * 160];
	int done = 0;
	while (done < n) {
		int k = n - done < 160 ? n - done : 160;
		for (int i = 0; i < k; i++)
			two[2 * i] = two[2 * i + 1] = pcm[done + i];
		size_t w = 0;
		esp_err_t e = i2s_channel_write(tx, two, (size_t)k * 4, &w, timeout_ms);
		done += (int)(w / 4);
		if (e != ESP_OK || w < (size_t)k * 4)
			break;
	}
	fill = (fill + done) % BUF_FRAMES;
	return done;
}

static void quiet(void)			// what was written plays out, then nothing
{
	static const int16_t none[BUF_FRAMES];
	if (fill)
		put(none, BUF_FRAMES - fill, 200);
	vTaskDelay(pdMS_TO_TICKS(RING_MS + 20));
	mute(true);
	xSemaphoreGive(spk);
}

static void beep_task(void *arg)
{
	(void)arg;
	beep_t b;
	int16_t buf[160];
	for (;;) {
		if (xQueueReceive(beeps, &b, pdMS_TO_TICKS(1000)) != pdTRUE) {
			rest();
			continue;
		}
		if (!b.ms) {
			if (begin())
				end();
			continue;
		}
		if (xSemaphoreTake(spk, 0) != pdTRUE)
			continue;	// speech or CW is going: no beep over it
		if (!begin()) {
			xSemaphoreGive(spk);
			continue;
		}
		mute(false);
		int total = RATE * b.ms / 1000;
		float loud = 700.0f * powf(1.35f, (float)VOICE.volume), ph = 0, step = 2 * (float)M_PI * (float)b.hz / RATE;
		for (int done = 0; done < total; done += 160) {
			for (int i = 0; i < 160; i++) {
				int at = done + i, left = total - at;
				float env = left <= 0 ? 0 : at < 160 ? (float)at / 160.0f : left < 160 ? (float)left / 160.0f : 1.0f;
				buf[i] = (int16_t)(sinf(ph) * loud * env);
				ph += step;
			}
			put(buf, 160, 200);
		}
		quiet();
		end();
	}
}

void hw_beep(int hz, int ms)
{
	if (!beeps || ms <= 0)
		return;
	beep_t b = { hz, ms };
	xQueueSend(beeps, &b, 0);
}

void hw_sound_ready(void)
{
	const beep_t b = { 0, 0 };
	if (beeps && uxQueueMessagesWaiting(beeps) == 0)
		xQueueSend(beeps, &b, 0);
}

bool hw_spk_begin(void)
{
	if (!ok || xSemaphoreTake(spk, pdMS_TO_TICKS(600)) != pdTRUE)	// a beep that is sounding ends first
		return false;
	if (!begin()) {
		xSemaphoreGive(spk);
		return false;
	}
	mute(false);
	return true;
}
int hw_spk_write(const int16_t *pcm, int n, uint32_t timeout_ms) { return put(pcm, n, timeout_ms); }
void hw_spk_end(void)
{
	quiet();
	end();
}

// ---- CW's tone ----------------------------------------------------------------------------------------------------
// Written a few milliseconds ahead only, so it follows the key; its edges are rounded over 5 ms, so it doesn't click
static volatile int tone_state = HW_TONE_OFF, tone_hz = 650, tone_vol = 6;
static TaskHandle_t tone_h;

static void tone_task(void *arg)
{
	(void)arg;
	int16_t buf[BUF_FRAMES];
	for (;;) {
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
		bool mine = false;		// a memo being played has the speaker until it ends
		while (tone_state != HW_TONE_OFF && !(mine = hw_spk_begin()))
			vTaskDelay(pdMS_TO_TICKS(50));
		if (!mine)
			continue;
		float ph = 0, env = 0;
		int64_t sent = 0, t0 = 0;
		while (tone_state != HW_TONE_OFF) {
			bool down = tone_state == HW_TONE_DOWN && tone_vol > 0;
			float loud = 500.0f * powf(1.42f, (float)tone_vol), step = 2 * (float)M_PI * (float)tone_hz / RATE;
			if (!down && env <= 0) {	// nothing sounding: the driver sends silence by itself
				t0 = 0;
				vTaskDelay(1);
				continue;
			}
			int64_t now = (int64_t)hw_ms() * RATE / 1000;
			if (!t0 || now - t0 > sent) {
				t0 = now;
				sent = 0;
			}
			if (sent - (now - t0) > 2 * BUF_FRAMES + 32) {	// far enough ahead: 10 ms
				vTaskDelay(1);
				continue;
			}
			for (int i = 0; i < BUF_FRAMES; i++) {
				env += down ? 0.0125f : -0.0125f;
				env = env > 1 ? 1 : env < 0 ? 0 : env;
				buf[i] = (int16_t)(sinf(ph) * loud * env * env * (3 - 2 * env));
				ph += step;
				if (ph > 2 * (float)M_PI)
					ph -= 2 * (float)M_PI;
			}
			sent += put(buf, BUF_FRAMES, 100);
		}
		hw_spk_end();
	}
}

void hw_cw_tone(int state)
{
	if (state == tone_state)
		return;
	bool start = tone_state == HW_TONE_OFF;
	tone_state = state;
	if (start && tone_h)
		xTaskNotifyGive(tone_h);
}

void hw_tone_set(int hz, int vol)
{
	tone_hz = hz;
	tone_vol = vol;
}

// ---- The microphone -----------------------------------------------------------------------------------------------
bool hw_mic_present(void) { return ok; }

bool hw_mic_start(uint8_t gain)
{
	if (!ok || mic_on || !begin())
		return false;
	if (gain > VOICE_GAIN_MAX)
		gain = VOICE_GAIN_MAX;
	// steps of 3 dB up to 30 in its amplifier, and the rest, in half decibels, after its converter
	int over = gain > 10 ? (voice_gain_db10(gain) - 300) / 5 : 0;
	const p4_regval_t g[] = { { 0x14, (uint8_t)(0x10 | (gain > 10 ? 10 : gain)) }, { 0x17, (uint8_t)(0xBF + over) } };
	if (!p4_regs(codec, g, 2) || i2s_channel_enable(rx) != ESP_OK) {
		end();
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
	(void)i2s_channel_read(rx, pairs, (size_t)max * 4, &got, timeout_ms);
	int n = (int)(got / 4);
	for (int i = 0; i < n; i++)	// one microphone: whichever side the chip sends it on, it is on the first
		if (pairs[2 * i] == 0)
			pairs[2 * i] = pairs[2 * i + 1];
	return n;
}

void hw_mic_stop(void)
{
	if (!mic_on)
		return;
	mic_on = false;
	i2s_channel_disable(rx);
	end();
}

bool p4_audio_init(void)
{
	spk = xSemaphoreCreateMutex();
	pw = xSemaphoreCreateMutex();
	codec = p4_i2c_add(p4_i2c2, 0x18, 400000);
	ok = codec && begin();		// once, to see that it is there and does as it is told
	ESP_LOGI(TAG, "ES8311: %s", ok ? "ready" : "not found");
	if (!ok)
		return false;
	end();
	beeps = xQueueCreate(8, sizeof(beep_t));
	xTaskCreate(beep_task, "beep", 4096, NULL, 3, NULL);
	xTaskCreate(tone_task, "tone", 4096, NULL, 7, &tone_h);
	return true;
}
