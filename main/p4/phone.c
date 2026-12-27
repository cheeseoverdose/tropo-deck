// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The phone app's page (docs/companion.md): the P4's own hotspot (wifi.h), a code for the phone's camera to join it with,
// and whether anything has. It stays on when the page is left (the bar at the top shows it), until it is turned off here or
// nothing has asked for anything for ten minutes
#include "p4app.h"
#include "wifi.h"
#include "qr.h"
#include "../web.h"
#include <stdio.h>
#include <string.h>

static scr_t ph;
enum { P_AGAIN = 1, P_OFF };

void phone_failed(const char *why, int again)
{
	ui_space(20);
	d_icon(IC_WARN, 64, UI_MID - 32, ui_y(), th.warn);
	ui_space(80);
	ui_para(why);
	ui_note("The T-Display P4's Wi-Fi and Bluetooth are in a second chip, an ESP32-C6, which needs LilyGO's network "
		"adapter firmware in it. Some boards were sent out with another in it. docs/t-display-p4.md says how to "
		"put the right one on.");
	ui_space(12);
	static const char *const one[1] = { "Try again" };
	ui_buttons(again, one, NULL, 1, 0);
}

static void waiting(const net_view_t *v, bool wanted)	// the hotspot isn't up (yet)
{
	ui_space(120);
	d_icon(IC_WIFI, 64, UI_MID - 32, ui_y(), th.dim);
	ui_space(84);
	d_text_c(&f34b, UI_MID, ui_y(), wanted ? "Starting the Wi-Fi" : v->mode == NET_WIFI ? "The hotspot is off" : "The Wi-Fi is off", th.fg);
	ui_space(60);
}

void phone_hotspot(const net_view_t *v)
{
	char b[96], left[24];
	if (v->state != NS_ON) {
		waiting(v, true);
		return;
	}
	static uint8_t m[QR_N][QR_N];
	static char made[96];
	const char *pw = net_hotspot_pw();
	snprintf(b, sizeof(b), "WIFI:T:WPA;S:%s;P:%s;;", web_ssid(), pw);
	if (strcmp(b, made) != 0) {
		snprintf(made, sizeof(made), "%s", b);
		if (!qr_make(b, m))
			memset(m, 0, sizeof(m));
	}
	int px = 9, w = (QR_N + 8) * px, x = (2 * UI_MID - w) / 2, y = ui_y();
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
	uint32_t l = net_hotspot_left();
	snprintf(b, sizeof(b), n == 1 ? "%d phone or computer" : "%d of them", n);
	snprintf(left, sizeof(left), "off in %lu:%02lu", (unsigned long)(l / 60u), (unsigned long)(l % 60u));
	ui_row(0, 0, &(row_t){ .icon = IC_CHECK, .label = n ? "Joined" : "Nothing yet", .sub = n ? b : NULL, .value = left,
			       .flags = R_STILL, .color = n ? 0 : th.dim });
	ui_card_end();
}

static void ph_draw(scr_t *s)
{
	(void)s;
	net_view_t v;
	net_view(&v);
	if (v.state == NS_FAILED && v.mode == NET_HOTSPOT) {
		phone_failed(v.why, P_AGAIN);
		return;
	}
	if (v.mode != NET_HOTSPOT) {
		waiting(&v, false);
		if (v.mode == NET_WIFI) {
			char b[160], name[34];
			d_from_utf8(name, sizeof(name), (const uint8_t *)v.ssid, (int)strlen(v.ssid));
			snprintf(b, sizeof(b), "The phone app needs the P4's own hotspot. %s%s%s until it is turned off again.", name[0] ? "The P4 leaves " :
				 "It takes the place of the Wi-Fi", name, name[0] ? " for it," : "");
			ui_para(b);
			ui_space(16);
		}
		static const char *const on[1] = { "Turn it on" };
		ui_buttons(P_AGAIN, on, NULL, 1, 0);
		return;
	}
	phone_hotspot(&v);
	if (v.state != NS_ON)
		return;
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
		net_hotspot(true);
	else if (id == P_OFF)
		net_hotspot(false);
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

static void ph_close(scr_t *s)
{
	(void)s;
	net_page_left();
}

void scr_phone_open(void)
{
	net_view_t v;
	(void)net_hotspot_pw();
	net_view(&v);
	ph = (scr_t){ .title = "Phone app", .draw = ph_draw, .tap = ph_tap, .tick = ph_tick, .close = ph_close };
	if (v.mode == NET_OFF || (v.mode == NET_HOTSPOT && v.state == NS_FAILED))
		net_hotspot(true);
	ui_push(&ph);
}
