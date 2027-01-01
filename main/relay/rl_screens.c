// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The relay's screen, 128 x 64, and its one button: a press is the next page, and holding it does what the page's last line says. It goes
// dark by itself, and the first press puts it on again and does nothing else. All there is to set is on its page and on the tablet
#include "relay.h"
#include "letters.h"
#include "net.h"
#include "oled.h"
#include "tb_settings.h"
#include <stdio.h>
#include <string.h>

enum { PG_RELAY, PG_HEARD, PG_WIFI, PG_HOME, PG_ABOUT, PG_N };
static int page;
static volatile bool dirty = true;
static uint32_t drawn, key_ms;
static char said[26];			// what a held button did, for a moment
static uint32_t said_ms;

void ui_dirty_from_task(void) { dirty = true; }

static bool there(int p)		// (the page of a Wi-Fi that isn't looked for says nothing)
{
	net_view_t v;
	if (p != PG_HOME)
		return true;
	net_view(&v);
	return v.on;
}

static void top(const char *title)
{
	char b[10] = "USB";		// (none in it: it runs from there)
	const int pct = hw_battery_pct();
	if (pct >= 0)
		snprintf(b, sizeof(b), "%d%%", pct);
	o_noclip();
	o_clear();
	o_fill(0, 0, OLED_W, 11, C_ON);
	o_text(&O5, 3, 2, title, C_OFF);
	o_text_r(&O5, OLED_W - 3, 2, b, C_OFF);
}

// The last line: what holding the button does here, and which page of how many this is
static void foot(const char *hold)
{
	int n = 0, at = 0;
	for (int i = 0; i < PG_N; i++) {
		at = i == page ? n : at;
		n += there(i);
	}
	if (said[0] && hw_ms() - said_ms < 2500u)
		o_text(&O5, 0, 56, said, C_ON);
	else if (hold)
		o_printf(&O5, 0, 56, C_ON, "Hold: %s", hold);
	for (int i = 0; i < n; i++) {
		const int x = OLED_W - 6 * (n - i);
		o_rect(x, 57, 5, 5, C_ON);
		if (i == at)
			o_fill(x, 57, 5, 5, C_ON);
	}
}

static void ago(char *b, size_t n, uint32_t ms)
{
	const uint32_t s = (hw_ms() - ms) / 1000u;
	if (s < 60)
		snprintf(b, n, "%lu s", (unsigned long)s);
	else if (s < 3600)
		snprintf(b, n, "%lu min", (unsigned long)(s / 60));
	else
		snprintf(b, n, "%lu h", (unsigned long)(s / 3600));
}

static void big(const char *a, const char *b)	// what is wrong, or off, and what to do about it
{
	o_text_c(&O8, OLED_W / 2, 24, a, C_ON);
	o_text_c(&O5, OLED_W / 2, 43, b, C_ON);
}

// ---- The pages --------------------------------------------------------------------------------------------------------------------------------
static void pg_relay(void)
{
	relay_view_t v;
	char me[TL_CALL_LEN], b[24], f[16];
	app_mycall(me);
	relay_view(&v);
	top(me[0] ? me : "No name");
	fmt_freq_mhz(f, sizeof(f), S.freq_hz);
	o_printf(&O5, 0, 13, C_ON, "%s MHz", f);
	snprintf(b, sizeof(b), "%s", calling_short(S.calling));
	char *const more = strstr(b, " (");	// ("LoRa 7 (usual)": there is room for the level alone)
	if (more)
		*more = 0;
	o_text_r(&O5, OLED_W, 13, b, C_ON);
	if (!R.present) {
		big("No radio chip", R.err[0] ? R.err : "It doesn't answer");
	} else if (!S.radio_on) {
		big("The radio is off", "On again: its page");
	} else if (!P.passes) {
		big("Not relaying", "On again: its page");
	} else {
		const uint32_t n = v.all + v.one + v.back;
		snprintf(b, sizeof(b), "%lu", (unsigned long)n);
		const int w = o_text(n < 100000u ? &O12 : &O8, 0, 24, b, C_ON) + 6;
		o_text(&O5, w, 25, "passed on", C_ON);
		if (v.last.ms) {
			ago(b, sizeof(b), v.last.ms);
			o_printf(&O5, w, 34, C_ON, "last %s ago", b);
			o_text(&O5, w, 43, v.last.src, C_ON);
		} else {
			o_text(&O5, w, 34, "nothing yet", C_ON);
		}
		if (v.clash) {
			o_fill(0, 22, OLED_W, 32, C_OFF);
			big("Name in use", "Another radio has it too");
		}
	}
	foot("send beacon");
}

static void pg_heard(void)
{
	tl_peer_t p[5];
	char b[16];
	const int n = relay_heard(p, 5);
	top("It hears");
	for (int i = 0; i < n && i < 4; i++) {
		const int y = 14 + 10 * i;
		o_text(&O5, 0, y, p[i].call, C_ON);
		o_printf(&O5, 52, y, C_ON, "%4d dBm", p[i].rssi);
		ago(b, sizeof(b), p[i].direct_ms);
		o_text_r(&O5, OLED_W, y, b, C_ON);
	}
	if (!n)
		big("Nobody yet", "Since it was turned on");
	foot(NULL);
	if (n > 4)
		o_text(&O5, 0, 56, "and others", C_ON);
}

static void pg_wifi(void)
{
	top("Its own Wi-Fi");
	if (!relay_ap_up()) {
		big(P.ap ? "Not started" : "Off", P.ap ? "It tries again" : "Tropo Chat needs it");
		foot(P.ap ? NULL : "turn it on");
		return;
	}
	const int n = relay_clients();
	o_text(&O6, 0, 13, relay_ssid(), C_ON);
	if (n)
		o_printf(&O5, OLED_W - 5 * (n > 9 ? 5 : 4), 15, C_ON, "%d on", n);
	if (strlen(P.ap_pw) <= OLED_W / 8)
		o_text(&O8, 0, 26, P.ap_pw, C_ON);
	else
		o_wrap(&O5, 0, 26, OLED_W, 0, 2, P.ap_pw, C_ON);
	o_text(&O5, 0, 45, "http://" RELAY_IP, C_ON);
	foot("turn it off");
}

static void pg_home(void)
{
	net_view_t v;
	char b[26];
	net_view(&v);
	net_line(b, sizeof(b));
	top("Your Wi-Fi");
	o_text(&O5, 0, 14, b, C_ON);
	if (v.state == NS_ON) {
		o_printf(&O6, 0, 25, C_ON, "%s", v.ip);
		if (v.rssi)
			o_printf(&O5, 0, 40, C_ON, "%d dBm", v.rssi);
	} else if (v.why[0]) {
		o_wrap(&O5, 0, 26, OLED_W, 0, 3, v.why, C_ON);
	}
	foot("turn it off");
}

static void pg_about(void)
{
	char b[40];
	const uint32_t s = hw_ms() / 1000u;
	top(APP_NAME " v" APP_VERSION);
	o_text(&O5, 0, 14, TB_BOARD_SHORT ", " TB_RADIO, C_ON);
	if (s < 86400u)
		o_printf(&O5, 0, 24, C_ON, "On for %lu h %lu min", (unsigned long)(s / 3600u), (unsigned long)(s / 60u % 60u));
	else
		o_printf(&O5, 0, 24, C_ON, "On for %lu days %lu h", (unsigned long)(s / 86400u), (unsigned long)(s / 3600u % 24u));
	const int mv = hw_battery_mv();
	o_printf(&O5, 0, 34, C_ON, mv ? "Battery %d.%02d V" : "No battery", mv / 1000, mv % 1000 / 10);
	relay_place_text(b, sizeof(b));
	o_text(&O5, 0, 44, b[0] ? b : "No place set: its page", C_ON);
	foot("turn it over");
}

// ---- The button ---------------------------------------------------------------------------------------------------------------------------------
static void say(const char *s)
{
	snprintf(said, sizeof(said), "%s", s);
	said_ms = hw_ms();
}

static void held(void)
{
	switch (page) {
	case PG_RELAY:
		if (aprs_waits()) {
			say(aprs_waits());
		} else {
			aprs_beacon_now();
			say("Beacon sent");
		}
		break;
	case PG_WIFI: relay_set_ap(!P.ap); break;
	case PG_HOME: net_set(false); page = PG_WIFI; break;
	case PG_ABOUT:
		T.flip = !T.flip;
		tb_settings_save();
		tb_settings_apply();
		break;
	default: break;
	}
}

void rl_splash(const char *line)
{
	o_noclip();
	o_clear();
	o_text_c(&O8, OLED_W / 2, 6, APP_NAME, C_ON);
	o_text_c(&O5, OLED_W / 2, 26, "for the " TB_BOARD_SHORT, C_ON);
	o_text_c(&O5, OLED_W / 2, 40, line, C_ON);
	o_text_c(&O5, OLED_W / 2, 55, "v" APP_VERSION, C_ON);
	hw_oled_flush();
}

void rl_screens_poll(void)
{
	static void (*const draw[PG_N])(void) = { pg_relay, pg_heard, pg_wifi, pg_home, pg_about };
	const uint32_t now = hw_ms();
	int k;
	while ((k = hw_key()) != K_NONE) {
		key_ms = now;
		dirty = true;
		if (!hw_oled_is_on()) {
			hw_oled_on(true);
		} else if (k == K_NEXT) {
			said[0] = 0;
			do
				page = (page + 1) % PG_N;
			while (!there(page));
		} else {
			held();
		}
	}
	hw_led(T.blink && relay_light());
	const uint32_t off = tb_screen_off_ms();
	if (off && now - key_ms > off && hw_oled_is_on())
		hw_oled_on(false);
	if (!hw_oled_is_on() || (!dirty && now - drawn < 1000u) || (dirty && now - drawn < 60u))
		return;
	dirty = false;
	drawn = now;
	if (!there(page))
		page = PG_WIFI;
	draw[page]();
	hw_oled_flush();
}
