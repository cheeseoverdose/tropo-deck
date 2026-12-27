// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The apps. Tropo complete is the five tabs with everything in them, as it always was, and it is left as it is. The
// other three each do one of its jobs, with the same screens under tabs of their own:
//
//   433 radio      the radio inside: its home (home.c), the messages, the stations heard
//   DM-32          the DM-32UV on the USB socket, as Tropo Pi has it (dmscr.c)
//   GPS and maps   where you are: its home (home.c), the map, navigation
//
// The start screen here picks one. An app's own tabs have an Apps button at their left that comes back to it, and so
// does a finger held on the bar at the very top, in any of them: Tropo complete has no button, so that it is unchanged.
#include "p4app.h"
#include "wifi.h"
#include "../dm32.h"
#include <stdio.h>
#include <string.h>

static void radio_badges(int n[TAB_N]) { n[1] = msg_unread(); }

static const ui_tabdef_t radio_tabs[3] = {
	{ "Radio", IC_STATIONS, &scr_radio_home },
	{ "Messages", IC_MESSAGE, &scr_msgs },
	{ "Stations", IC_LIST, &scr_stas },
};
const ui_app_t app_radio = { .name = "433 radio", .tabs = radio_tabs, .n = 3, .apps = true, .badges = radio_badges };

static const ui_tabdef_t maps_tabs[3] = {
	{ "GPS", IC_LOCATE, &scr_gps_home },
	{ "Map", IC_MAP, &scr_map },
	{ "Navigate", IC_COMPASS, &scr_nav },
};
const ui_app_t app_maps = { .name = "GPS and maps", .tabs = maps_tabs, .n = 3, .apps = true };

// ---- The start screen ---------------------------------------------------------------------------------------------
enum { APP_RADIO, APP_DM32, APP_MAPS, APP_ALL, APP_N };
enum { L_APP = 1 };

// What an app has to say for itself before it is opened, in a line. hot: it is worth a look
static void app_line(int i, char *b, size_t n, bool *hot)
{
	b[0] = 0;
	*hot = false;
	switch (i) {
	case APP_RADIO:
		if (!R.present) {
			snprintf(b, n, "No radio chip found");
			*hot = true;
		} else if (!p4_radio_on()) {
			snprintf(b, n, "%s", radio_parked() ? "Held off for the DM-32" : "Off");
		} else {
			char f[16];
			fmt_freq_mhz(f, sizeof(f), S.freq_hz);
			int unread = msg_unread();
			if (unread)
				snprintf(b, n, "%d new message%s", unread, unread == 1 ? "" : "s");
			else
				snprintf(b, n, "%s MHz", f);
			*hot = unread > 0;
		}
		break;
	case APP_DM32:
		dm32_app_line(b, n, hot);
		break;
	case APP_MAPS:
		if (!G.present) {
			snprintf(b, n, "No GPS found");
			*hot = true;
		} else if (G.fix) {
			snprintf(b, n, "%u satellites", G.sats);
		} else {
			snprintf(b, n, "Waiting for a fix");
		}
		break;
	default: break;
	}
}

static void pick_draw(scr_t *s)
{
	(void)s;
	static const char *const name[APP_N] = { "433 radio", "DM-32", "GPS and maps", "Tropo complete" };
	static const char *const what[APP_N] = {
		"The radio inside: messages, stations, voice, CW, WSPR",
		"The DM-32UV on its programming cable",
		"Where you are, the map, waypoints, courses, tracks",
		"Everything in one, as it was",
	};
	static const uint8_t icon[APP_N] = { IC_STATIONS, IC_HANDHELD, IC_MAP, IC_HOME };
	// (one under the other, or two and two)
	const bool side = ui_wide();
	int gap = 14, h = side ? 158 : 192, y0 = UI_BODY_Y + (side ? 14 : 18), tx = UI_SIDE + 108, tw = UI_W - 108 - 56;
	char b[48];
	for (int i = 0; i < APP_N; i++) {
		if (side)
			ui_pane(i % 2);
		int x = UI_SIDE, y = y0 + (side ? i / 2 : i) * (h + gap), ty = y + (side ? 50 : 68);
		bool hot;
		app_line(i, b, sizeof(b), &hot);
		d_round(x, y, UI_W, h, 24, ui_down(L_APP, i) ? th.press : th.card);
		d_icon(icon[i], 64, x + 24, y + 28, th_night ? th.fg : th.acc);
		d_text_fit(&f34b, tx, y + (side ? 6 : 18), tw, name[i], th.fg);
		if (b[0]) {		// what it has to say for itself now
			d_text_fit(&f24, tx, ty, tw, b, hot ? th.warn : th_night ? th.fg : th.acc);
			ty += side ? 32 : 34;
		}
		d_wrap(&f24, tx, ty, tw, what[i], th.dim, b[0] ? 2 : 3, false, true);
		d_icon(IC_NEXT, 32, x + UI_W - 46, y + h / 2 - 16, th.dim);
		ui_zone(L_APP, i, x, y, UI_W, h, 0);
	}
	if (side) {
		ui_pane(-1);
		d_wrap(&f24, 72, y0 + APP_N / 2 * (h + gap) - 2, D_W - 144, "To come back here: the Apps button at the head of an app's tabs. From Tropo "
		       "complete, hold a finger on the bar at the very top. " APP_NAME " " APP_VERSION " for the LilyGO T-Display P4.",
		       th.dim, 2, true, true);
		return;
	}
	int y = y0 + APP_N * (h + gap) + 4;
	d_wrap(&f24, UI_SIDE + 14, y, UI_W - 28, "To come back here: the Apps button at the left of an app's tabs. From Tropo "
	       "complete, hold a finger on the bar at the very top.", th.dim, 4, true, true);
	d_text_c(&f24, LCD_W / 2, LCD_H - 60, APP_NAME " " APP_VERSION " for the LilyGO T-Display P4", th.dim);
}

static void pick_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == UI_ACT1)
		scr_wifi_open();
	if (id != L_APP)
		return;
	switch (arg) {
	case APP_RADIO: ui_app(&app_radio); break;
	case APP_DM32: ui_app(&app_dm32); break;
	case APP_MAPS: ui_app(&app_maps); break;
	default: ui_app(ui_app_complete()); break;
	}
}

static void pick_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 1000u) {
		t = hw_ms();
		ui_dirty();
	}
}

static scr_t scr_pick = { .title = APP_NAME, .draw = pick_draw, .tap = pick_tap, .tick = pick_tick,
			  .act = { 0, IC_WIFI }, .flags = SCR_PLAIN | SCR_NOTABS };
static const ui_tabdef_t pick_tabs[1] = { { "Apps", IC_APPS, &scr_pick } };
const ui_app_t app_picker = { .name = "Apps", .tabs = pick_tabs, .n = 1 };

void apps_open(void) { ui_app(&app_picker); }

void apps_start(void)
{
	ui_apps_hook(apps_open);
	apps_open();
	dm32_app_boot();
	net_boot();
}
