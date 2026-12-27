// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Fingers on the T-Display P4: the HI8561 is the touch controller too, at 0x68 on the first I2C bus. It has no
// registers for them. Its memory is read by address (0xF3, the address, 0x03), and a table at the start of its RAM says
// where the report is kept, which is looked up each time the chip has been reset. How it is laid out was worked out
// from what LilyGO's own driver reads.
#include "hw_p4_priv.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "touch";
#define TOUCH_ADDR	0x68
#define ERAM		0x20011000u	// the chip's RAM as it sees it, 4 KB of it of interest here
#define FINGERS_MAX	10

static i2c_master_dev_handle_t dev;
static uint32_t report;			// where the fingers are told of
static size_t report_n;			// ... and how much of it is read: 3 bytes, and 5 for each of its places
static QueueHandle_t q;
static hw_touch_t last;
static uint8_t slot_of[HW_FINGERS];	// which of the chip's ten places each finger is in
static uint32_t bad_ms, lost_ms;
static volatile bool rest;		// the screen is off: held in reset
static bool resting;

static bool mem_read(uint32_t at, uint8_t *out, size_t n)
{
	uint8_t b[6] = { 0xF3, (uint8_t)(at >> 24), (uint8_t)(at >> 16), (uint8_t)(at >> 8), (uint8_t)at, 0x03 };
	return i2c_master_transmit_receive(dev, b, sizeof(b), out, n, 30) == ESP_OK;
}

static uint32_t le32(const uint8_t *b)
{
	return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static void reset(void)
{
	xl_set(XL_TOUCH_RST_N, false);
	vTaskDelay(pdMS_TO_TICKS(20));
	xl_set(XL_TOUCH_RST_N, true);
	vTaskDelay(pdMS_TO_TICKS(100));
}

static bool find_report(void)
{
	uint8_t b[16];
	bool ok = false;
	for (int i = 0; i < 40 && !ok; i++) {	// its firmware has started when this mark is there
		ok = mem_read(ERAM, b, 2) && b[0] == 0x5A && b[1] == 0xA5;
		if (!ok)
			vTaskDelay(pdMS_TO_TICKS(5));
	}
	if (!ok)
		return false;
	// after 25 entries of one table (8 bytes each) comes how many the next has, then those: the second is the report
	if (!mem_read(ERAM + 204, b, 4) || b[1] || b[0] < 2 || b[0] > 10 || !mem_read(ERAM + 208 + 8, b, 8))
		return false;
	report = le32(b);
	uint32_t len = le32(b + 4);
	int places = len >= 3 + 5 * FINGERS_MAX ? FINGERS_MAX : len >= 8 ? (int)(len - 3) / 5 : 0;
	report_n = (size_t)(3 + 5 * places);
	return places > 0 && report >= ERAM && report + report_n <= ERAM + 4096;
}

bool p4_touch_init(void)
{
	q = xQueueCreate(64, sizeof(hw_touch_t));
	reset();
	dev = p4_i2c_add(p4_i2c1, TOUCH_ADDR, 400000);
	if (!dev)
		return false;
	bool ok = find_report();
	ESP_LOGI(TAG, "%s", ok ? "ready" : "answers, but its report wasn't found");
	if (!ok)
		lost_ms = 1;		// tried again from the input task
	return ok;
}

// On to the screens, if anything changed. With no room for it (they are busy with something) it counts as not seen, and
// is told of the next time round: a finger that lifts then isn't left pressing
static void tell(const hw_touch_t *t)
{
	bool same = true;
	for (int f = 0; f < HW_FINGERS; f++)
		same &= t->on[f] == last.on[f] && (!t->on[f] || (t->x[f] == last.x[f] && t->y[f] == last.y[f]));
	if (!same && xQueueSend(q, t, 0) == pdTRUE)
		last = *t;
}

void p4_touch_sleep(bool on) { rest = on; }
bool p4_touch_asleep(void) { return resting; }
bool p4_touch_held(void)
{
	bool any = false;
	for (int f = 0; f < HW_FINGERS; f++)
		any |= last.on[f];
	return any;
}

// The chip's report: how many fingers, a counter, a gesture, then five bytes a place: x, y (high byte first), pressure
void p4_touch_poll(void)
{
	if (!dev)
		return;
	uint32_t now = hw_ms();
	if (rest != resting) {
		resting = rest;
		if (resting) {
			hw_touch_t none = last;
			none.ms = now;
			for (int f = 0; f < HW_FINGERS; f++)
				none.on[f] = false;
			tell(&none);
			xl_set(XL_TOUCH_RST_N, false);
			return;
		}
		lost_ms = ms_mark(now - 1000u);		// from its reset on, now
	}
	if (resting)
		return;
	if (lost_ms) {
		if (now - lost_ms < 1000u)
			return;
		lost_ms = 0;
		reset();
		if (!find_report()) {
			lost_ms = ms_mark(hw_ms());
			return;
		}
	}
	uint8_t b[3 + 5 * FINGERS_MAX];
	hw_touch_t t = last;
	t.ms = now;
	if (!mem_read(report, b, report_n) || b[0] > FINGERS_MAX) {
		if (!bad_ms)
			bad_ms = ms_mark(now);
		if (now - bad_ms > 500u) {	// it has stopped answering (a jolt of static): started again
			for (int f = 0; f < HW_FINGERS; f++)	// and nothing goes on being pressed meanwhile
				t.on[f] = false;
			tell(&t);
			lost_ms = ms_mark(now);
			bad_ms = 0;
		}
		return;
	}
	bad_ms = 0;
	int n = b[0];
	uint16_t x[FINGERS_MAX], y[FINGERS_MAX];
	bool there[FINGERS_MAX] = { false };
	// n of its places are filled, wherever they are among the ten; after the nth there may be old ones. All ones is an
	// empty place, or with a pressure of 0 a finger on the very edge, which counts as one but is nowhere
	for (int i = 0, seen = 0; i < ((int)report_n - 3) / 5 && seen < n; i++) {
		const uint8_t *p = b + 3 + 5 * i;
		x[i] = (uint16_t)(p[0] << 8 | p[1]);
		y[i] = (uint16_t)(p[2] << 8 | p[3]);
		if (x[i] == 0xFFFF && y[i] == 0xFFFF) {
			seen += p[4] == 0;
			continue;
		}
		seen++;
		there[i] = x[i] < LCD_W + 40 && y[i] < LCD_H + 40;
	}
	// those already followed stay in their places in the list; a new one takes a free place
	bool used[FINGERS_MAX] = { false };
	for (int f = 0; f < HW_FINGERS; f++) {
		if (!last.on[f])
			continue;
		int s = slot_of[f];
		t.on[f] = there[s];
		if (there[s]) {
			t.x[f] = (int16_t)(x[s] >= LCD_W ? LCD_W - 1 : x[s]);
			t.y[f] = (int16_t)(y[s] >= LCD_H ? LCD_H - 1 : y[s]);
			used[s] = true;
		}
	}
	for (int s = 0; s < FINGERS_MAX; s++) {
		if (!there[s] || used[s])
			continue;
		for (int f = 0; f < HW_FINGERS; f++)
			if (!last.on[f] && !t.on[f]) {
				slot_of[f] = (uint8_t)s;
				t.on[f] = true;
				t.x[f] = (int16_t)(x[s] >= LCD_W ? LCD_W - 1 : x[s]);
				t.y[f] = (int16_t)(y[s] >= LCD_H ? LCD_H - 1 : y[s]);
				break;
			}
	}
	tell(&t);
}

bool hw_touch_next(hw_touch_t *t) { return q && xQueueReceive(q, t, 0) == pdTRUE; }
bool hw_touch_waiting(void) { return q && uxQueueMessagesWaiting(q) > 0; }
