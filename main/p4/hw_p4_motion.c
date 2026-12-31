// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The motion sensor and the compass in it, on the second I2C bus. T-Display P4s come with one of two sets: TDK's
// ICM-20948, which has an AK09916 compass inside (reached here directly, through the chip's bypass), or QST's QMI8658
// with a QMC6309 beside it. Only what is needed is on: for a screen that shows a direction the accelerometer and the
// magnetometer, some 25 times a second; for which way up it is held the accelerometer, eight times a second; to feel
// whether the radio lies still, the same twice a second; and for which way is down by the stars, the same 25 times a second and
// smoothed over a tenth of a second by the sensor itself, so that nothing it feels between two readings is lost.
#include "hw_p4_priv.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "motion";
enum { NONE, ICM, QMI };
static uint8_t kind;
static i2c_master_dev_handle_t acc, mag;
static volatile uint8_t want, on;		// MOTION_*
static hw_motion_t got;
static volatile uint32_t have_ms;

static int16_t le16(const uint8_t *b) { return (int16_t)(b[0] | b[1] << 8); }
static int16_t be16(const uint8_t *b) { return (int16_t)(b[0] << 8 | b[1]); }

const char *p4_motion_name(void)
{
	return kind == ICM ? "ICM-20948" : kind == QMI ? "QMI8658 and QMC6309" : "none answered";
}
bool hw_motion_present(void) { return kind != NONE; }

bool p4_motion_init(void)
{
	uint8_t id = 0;
	acc = p4_i2c_add(p4_i2c2, 0x68, 400000);
	if (acc) {
		p4_reg_write(acc, 0x7F, 0x00);		// its first bank of registers
		if (p4_reg_read(acc, 0x00, &id, 1) && id == 0xEA) {
			p4_reg_write(acc, 0x06, 0x80);	// reset
			vTaskDelay(pdMS_TO_TICKS(50));
			static const p4_regval_t up[] = {
				{ 0x06, 0x01 },		// awake, on its own best clock
				{ 0x07, 0x07 },		// the gyroscope off
				{ 0x03, 0x00 },		// its own I2C master off, and the compass's lines joined to ours
				{ 0x0F, 0x02 },
			};
			p4_regs(acc, up, 4);
			vTaskDelay(pdMS_TO_TICKS(30));
			mag = p4_i2c_add(p4_i2c2, 0x0C, 400000);
			if (mag && p4_reg_read(mag, 0x01, &id, 1) && id == 0x09) {
				kind = ICM;
				p4_reg_write(mag, 0x31, 0x00);
				p4_reg_write(acc, 0x06, 0x41);	// asleep until it is wanted
			}
		}
	}
	if (kind == NONE) {
		acc = p4_i2c_add(p4_i2c2, 0x6A, 400000);
		mag = p4_i2c_add(p4_i2c2, 0x7C, 400000);
		uint8_t a = 0, m = 0;
		if (acc && mag && p4_reg_read(acc, 0x00, &a, 1) && a == 0x05 && p4_reg_read(mag, 0x00, &m, 1) && m == 0x90) {
			kind = QMI;
			p4_reg_write(acc, 0x08, 0x00);
			p4_reg_write(mag, 0x0A, 0x00);
		}
	}
	ESP_LOGI(TAG, "%s", p4_motion_name());
	return kind != NONE;
}

static void turn(uint8_t how)
{
	bool up = how != MOTION_OFF, all = how == MOTION_ALL;
	if (kind == ICM) {
		p4_reg_write(acc, 0x06, up ? 0x01 : 0x41);
		if (up) {
			vTaskDelay(pdMS_TO_TICKS(10));
			// +-2 g, and nothing faster than 5.7 Hz let through, or 246: in its third bank
			const p4_regval_t a[] = { { 0x7F, 0x20 }, { 0x14, how == MOTION_STILL ? 0x31 : 0x01 }, { 0x7F, 0x00 } };
			p4_regs(acc, a, 3);
		}
		p4_reg_write(mag, 0x31, all ? 0x06 : 0x00);	// 50 readings a second, or off
	} else {
		if (up) {
			// +-2 g, 125 Hz, smoothed
			static const p4_regval_t a[] = { { 0x02, 0x40 }, { 0x03, 0x06 }, { 0x06, 0x01 }, { 0x08, 0x01 } };
			p4_regs(acc, a, 4);
		} else {
			p4_reg_write(acc, 0x08, 0x00);
		}
		if (all)
			p4_reg_write(mag, 0x0B, 0x28);	// +-8 gauss, 50 Hz, its coil set and reset by itself
		p4_reg_write(mag, 0x0A, all ? 0x41 : 0x00);	// on, averaging, or off
	}
	on = how;
}

void hw_motion_on(int how) { want = (uint8_t)how; }

bool hw_motion(hw_motion_t *m)
{
	for (int i = 0; i < 3 && want != MOTION_OFF; i++) {	// the input task writes it: once more if that was in the middle
		uint32_t ms = have_ms;
		*m = got;
		if (ms && m->ms == ms && have_ms == ms)
			return true;
	}
	return false;
}

// From the input task, every 40 ms
void p4_motion_poll(void)
{
	if (kind == NONE)
		return;
	if (want != on) {
		turn(want);
		have_ms = 0;
		return;
	}
	if (on == MOTION_OFF)
		return;
	uint8_t a[6], b[9] = { 0 };
	hw_motion_t m;
	if (on == MOTION_FEEL || on == MOTION_WAY) {
		static uint32_t t;
		if (hw_ms() - t < (on == MOTION_FEEL ? 500u : 120u))
			return;
		t = hw_ms();
	}
	if (kind == ICM) {
		if (!p4_reg_read(acc, 0x2D, a, 6) || (on == MOTION_ALL && (!p4_reg_read(mag, 0x10, b, 9) || !(b[0] & 1))))
			return;		// the last byte has to be read too: it lets the next reading in
		for (int i = 0; i < 3; i++)
			m.a[i] = (float)be16(a + 2 * i) / 16384.0f;
		m.m[0] = (float)le16(b + 1) * 0.15f;	// the compass inside has Y and Z the other way up
		m.m[1] = (float)le16(b + 3) * -0.15f;
		m.m[2] = (float)le16(b + 5) * -0.15f;
	} else {
		if (!p4_reg_read(acc, 0x35, a, 6) || (on == MOTION_ALL && !p4_reg_read(mag, 0x01, b, 6)))
			return;
		for (int i = 0; i < 3; i++) {
			m.a[i] = (float)le16(a + 2 * i) / 16384.0f;
			m.m[i] = (float)le16(b + 2 * i) * 0.025f;
		}
	}
	m.ms = ms_mark(hw_ms());
	have_ms = 0;
	got = m;
	have_ms = m.ms;
}
