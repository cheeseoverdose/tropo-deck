// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Deck's screens beyond maps, messages and the radio's settings: the phone app's Wi-Fi.
#include "app.h"
#include "web.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>

// ---- Phone app: the radio's own Wi-Fi and the page on it (docs/companion.md) ---------------------------------------
// On only while this screen is open: closing it turns the Wi-Fi off, and so does WEB_MIN minutes with no request.
// The password is eight digits made up the first time and kept under its own key, apart from the settings.
static list_t wifi;
static char wifi_pw[9];
enum { W_NET, W_PW, W_PAGE, W_PHONES, W_LEFT, W_N };

static void wifi_pw_load(void)
{
	bool ok = hw_kv_get("wifipw", wifi_pw, sizeof(wifi_pw)) && strlen(wifi_pw) == 8;
	for (int i = 0; ok && i < 8; i++)
		ok = wifi_pw[i] >= '0' && wifi_pw[i] <= '9';
	if (ok)
		return;
	uint32_t r = hw_rand() ^ (hw_rand() << 11) ^ hw_ms();
	snprintf(wifi_pw, sizeof(wifi_pw), "%08lu", (unsigned long)(r % 100000000u));
	hw_kv_set("wifipw", wifi_pw, sizeof(wifi_pw));
}

static int wifi_count(void *c) { (void)c; return W_N; }
static void wifi_row(void *c, int i, row_t *r)
{
	(void)c;
	static const char *const names[W_N] = { "Wi-Fi network", "Password", "Page", "Joined", "Turns off in" };
	snprintf(r->label, sizeof(r->label), "%s", names[i]);
	r->flags = ROW_DIM;
	if (!web_on()) {
		if (i == W_NET) {
			snprintf(r->value, sizeof(r->value), "didn't start");
			r->flags = ROW_WARN;
		}
		return;
	}
	uint32_t left = web_left_s();
	switch (i) {
	case W_NET: snprintf(r->value, sizeof(r->value), "%s", web_ssid()); break;
	case W_PW: snprintf(r->value, sizeof(r->value), "%s", wifi_pw); break;
	case W_PAGE: snprintf(r->value, sizeof(r->value), "http://" WEB_IP); break;
	case W_PHONES: snprintf(r->value, sizeof(r->value), "%s", web_clients() ? "a phone or computer" : "nothing yet"); break;
	default: snprintf(r->value, sizeof(r->value), "%lu:%02lu", (unsigned long)(left / 60), (unsigned long)(left % 60)); break;
	}
}
static void wifi_header(void *c, int *y)
{
	(void)c;
	g_text(&F6, 8, *y, "Join this Wi-Fi with a phone, tablet or computer.", th.fg);
	g_text(&F6, 8, *y + 13, "The page opens by itself: files and messages to", th.dim);
	g_text(&F6, 8, *y + 26, "stations on the link. Backspace: Wi-Fi off.", th.dim);
	*y += 42;
}
static void wifi_tick(screen_t *s)
{
	(void)s;
	ui_dirty();
	if (web_on() && web_left_s() == 0) {
		web_stop();
		ui_pop();
		ui_toast("Wi-Fi off");
	}
}
void scr_phone_open(void)
{
	wifi_pw_load();
	list_init(&wifi, "Phone app", wifi_count, wifi_row, NULL, NULL);
	wifi.header = wifi_header;
	wifi.s.tick = wifi_tick;
	web_start(wifi_pw);
	list_open(&wifi);
}

// From the main loop: whatever closed the screen, the Wi-Fi goes off with it
void scr_extra_poll(void)
{
	if (web_on() && ui_top() != &wifi.s)
		web_stop();
}
