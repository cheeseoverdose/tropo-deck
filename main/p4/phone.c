// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The phone app's page (docs/companion.md): the radio's own Wi-Fi, a code for the phone's camera to join it with, and
// whether anything has. The T-Display P4's Wi-Fi is in a chip of its own, which takes a few seconds to start and may
// not answer at all, so it is turned on and off by a task of its own. It stays on when the page is left (the bar at
// the top shows it), until it is turned off here or nothing has asked for anything for ten minutes
#include "p4app.h"
#include "qr.h"
#include "../web.h"
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

static scr_t ph;
static char pw[9];
enum { PH_OFF, PH_STARTING, PH_ON, PH_STOPPING, PH_FAILED };
static volatile uint8_t state;
static volatile bool want;
static char why[64];
enum { P_AGAIN = 1, P_OFF };

static void pw_load(void)		// eight figures, made up the first time and kept
{
	bool ok = hw_kv_get("wifipw", pw, sizeof(pw)) && strlen(pw) == 8;
	for (int i = 0; ok && i < 8; i++)
		ok = pw[i] >= '0' && pw[i] <= '9';
	if (ok)
		return;
	uint32_t r = hw_rand() ^ (hw_rand() << 11) ^ hw_ms();
	snprintf(pw, sizeof(pw), "%08lu", (unsigned long)(r % 100000000u));
	hw_kv_set("wifipw", pw, sizeof(pw));
}

// Makes what is what was asked for: called over and over by the task (on a computer, by the loop)
static void work(void)
{
	if (want && state == PH_OFF) {
		state = PH_STARTING;
		ui_dirty_from_task();
	} else if (want && state == PH_STARTING) {
		char w[64] = "";
		if (hw_c6_start(w, sizeof(w)) && web_start(pw)) {
			state = PH_ON;
		} else {
			hw_c6_stop();
			snprintf(why, sizeof(why), "%s", w[0] ? w : "The Wi-Fi didn't start");
			want = false;
			state = PH_FAILED;
		}
		ui_dirty_from_task();
	} else if (!want && state == PH_STARTING) {
		state = PH_OFF;
	} else if (!want && state == PH_ON) {
		state = PH_STOPPING;
		web_stop();
		hw_c6_stop();		// (not while the Kestrel's Bluetooth is in it)
		state = PH_OFF;
		ui_dirty_from_task();
	}
}

#ifdef ESP_PLATFORM
static void net_task(void *arg)
{
	(void)arg;
	for (;;) {
		work();
		vTaskDelay(pdMS_TO_TICKS(100));
	}
}
#endif

static void turn_on(void)
{
#ifdef ESP_PLATFORM
	static TaskHandle_t t;
	if (!t && xTaskCreatePinnedToCore(net_task, "net", 8192, NULL, 4, &t, 0) != pdPASS)
		t = NULL;
#endif
	if (state == PH_FAILED)
		state = PH_OFF;
	want = true;
}

// How long it stays on without being asked for anything: ten minutes, or three with the battery saver at work
static uint32_t left_s(void)
{
	const uint32_t less = saver_on() ? (WEB_MIN - 3) * 60u : 0;
	uint32_t l = web_left_s();
	return l > less ? l - less : 0;
}

static void ph_draw(scr_t *s)
{
	(void)s;
	char b[96], left[24];
	if (state == PH_FAILED) {
		ui_space(20);
		d_icon(IC_WARN, 64, LCD_W / 2 - 32, ui_y(), th.warn);
		ui_space(80);
		ui_para(why);
		ui_note("The T-Display P4's Wi-Fi and Bluetooth are in a second chip, an ESP32-C6, which needs LilyGO's network "
			"adapter firmware in it. Some boards were sent out with another in it. docs/t-display-p4.md says how to "
			"put the right one on.");
		ui_space(12);
		static const char *const one[1] = { "Try again" };
		ui_buttons(P_AGAIN, one, NULL, 1, 0);
		return;
	}
	if (state != PH_ON) {
		ui_space(120);
		d_icon(IC_WIFI, 64, LCD_W / 2 - 32, ui_y(), th.dim);
		ui_space(84);
		d_text_c(&f34b, LCD_W / 2, ui_y(), state == PH_STARTING || want ? "Starting the Wi-Fi" : "The Wi-Fi is off", th.fg);
		ui_space(60);
		if (!want) {
			static const char *const on[1] = { "Turn it on" };
			ui_buttons(P_AGAIN, on, NULL, 1, 0);
		}
		return;
	}
	static uint8_t m[QR_N][QR_N];
	static char made[96];
	snprintf(b, sizeof(b), "WIFI:T:WPA;S:%s;P:%s;;", web_ssid(), pw);
	if (strcmp(b, made) != 0) {
		snprintf(made, sizeof(made), "%s", b);
		if (!qr_make(b, m))
			memset(m, 0, sizeof(m));
	}
	int px = 9, w = (QR_N + 8) * px, x = (LCD_W - w) / 2, y = ui_y();
	d_round(x, y, w, w, 20, RGB(255, 255, 255));		// white on both sides of the day: a camera reads it
	for (int j = 0; j < QR_N; j++)
		for (int i = 0; i < QR_N; i++)
			if (m[j][i])
				d_fill(x + (i + 4) * px, y + (j + 4) * px, px, px, RGB(0, 0, 0));
	ui_space(w + 12);
	d_wrap(&f28, UI_SIDE + 20, ui_y(), UI_W - 40, "Point the phone's camera at this to join. The page opens by itself.",
	       th.fg, 0, true, true);
	ui_space(2 * f28.line + 14);
	ui_card();
	ui_row(0, 0, &(row_t){ .icon = IC_WIFI, .label = "Network", .value = web_ssid(), .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_LOCK, .label = "Password", .value = pw, .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_PHONE, .label = "Page", .value = "http://" WEB_IP, .flags = R_STILL });
	int n = web_clients();
	uint32_t l = left_s();
	snprintf(b, sizeof(b), n == 1 ? "%d phone or computer" : "%d of them", n);
	snprintf(left, sizeof(left), "off in %lu:%02lu", (unsigned long)(l / 60u), (unsigned long)(l % 60u));
	ui_row(0, 0, &(row_t){ .icon = IC_CHECK, .label = n ? "Joined" : "Nothing yet", .sub = n ? b : NULL, .value = left,
			       .flags = R_STILL, .color = n ? 0 : th.dim });
	ui_card_end();
	ui_space(14);
	static const char *const off[1] = { "Turn the Wi-Fi off" };
	ui_buttons(P_OFF, off, NULL, 1, -1);
	ui_note("Files, messages, CW and the WSPR beacon from the phone. It stays on when you leave this page.");
}

static void ph_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == P_AGAIN)
		turn_on();
	else if (id == P_OFF)
		want = false;
}

static void ph_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 500u) {
		t = hw_ms();
		ui_dirty();
	}
}

void scr_phone_open(void)
{
	pw_load();
	ph = (scr_t){ .title = "Phone app", .draw = ph_draw, .tap = ph_tap, .tick = ph_tick };
	if (state == PH_OFF || state == PH_FAILED)
		turn_on();
	ui_push(&ph);
}

void phone_poll(void)
{
#ifndef ESP_PLATFORM
	work();
#endif
	if (state == PH_ON && want && left_s() == 0) {
		want = false;
		ui_toast("Wi-Fi off: nothing used it for a while");
	}
}
