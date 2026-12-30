// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The battery: what is being taken from it, how long it will last at that, what is on, and what is turned off when
// nothing needs it. The saving itself:
//   the screen off    its electronics are off too, and the touch panel; the processor waits at a quarter of its speed;
//                     the GPS rests, unless a target, a beacon, WSPR, the phone app or a tablet needs it. A track needs it as
//                     well, but not while the radio lies still
//   nobody asks       the Wi-Fi and Bluetooth chip, the sound chip and its amplifier, the compass and the camera are off
//   the saver         half the light and a screen that is off after 30 seconds, when the battery is low (or always)
// The figures are what the battery's own gauge measures, so whether any of it helps can be seen here.
#include "p4app.h"
#include "wifi.h"
#include "../cable.h"
#include "../kestrel.h"
#include "../web.h"
#include "../wspr_svc.h"
#include "navigate/nav_geo.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BAT_MAH		1000		// LilyGO's own battery for it
#define SAVER_PCT	20
#define SAVER_SLEEP_S	30
#define GPS_AFTER_MS	10000u		// the screen may be back on in a moment
#define MEASURED_S	45u		// an average means something after this long
#define SPAN_S		600.0f		// ... and is of about the last ten minutes

static bool low, saver;
bool saver_on(void) { return saver; }

// ---- How full it is -----------------------------------------------------------------------------------------------
// A lithium cell by its voltage at rest
static int by_volts(int mv)
{
	static const struct { int mv, pct; } t[] = { { 4170, 100 }, { 4060, 90 }, { 3980, 80 }, { 3910, 70 }, { 3850, 60 }, { 3800, 50 },
						     { 3765, 40 }, { 3735, 30 }, { 3690, 20 }, { 3610, 10 }, { 3480, 4 }, { 3300, 0 } };
	if (mv >= t[0].mv)
		return 100;
	for (unsigned i = 1; i < sizeof(t) / sizeof(t[0]); i++)
		if (mv >= t[i].mv)
			return t[i].pct + (mv - t[i].mv) * (t[i - 1].pct - t[i].pct) / (t[i - 1].mv - t[i].mv);
	return 0;
}

// Out of what the gauge says, every three seconds (hw_p4.c): its voltage, the current into it (or out: below 0), how full
// it takes it to be, and the size it was set for. It counts what goes in and out against that size. Set for the 1000 mAh
// LilyGO puts in, its count is right; at the 3000 it comes with (after the battery has been off), the voltage is the better
// guide. And so it is when the two are far apart: then this isn't the battery it was counting, but the cell in the keyboard
// board, or the P4's own again after that one
int battery_percent(int mv, int ma, int soc, int full)
{
	static int fine = -1;		// as it is smoothed: 64ths
	static bool other;
	const int rest = by_volts(mv - ma * 15 / 100);
	const bool counts = soc >= 0 && soc <= 100 && full >= 800 && full <= 1200;
	if (counts)
		other = abs(soc - rest) > (other ? 10 : 25);
	if (counts && !other)
		fine = soc * 64;
	else
		fine = fine < 0 ? rest * 64 : fine + (rest * 64 - fine) / 8;	// a load comes and goes: not the figure with it
	return (fine + 32) / 64;
}
int p4_sleep_s(void) { return saver && (!P4.sleep_s || P4.sleep_s > SAVER_SLEEP_S) ? SAVER_SLEEP_S : P4.sleep_s; }

// What the battery gives, averaged: [0] with the screen off, [1] with it on. For how long that has been measured
static struct { float ma; uint32_t s; } use[2];

static void measure(uint32_t now, bool on)
{
	static uint32_t at;
	static bool was;
	uint32_t dt = (now - at) / 1000u;
	if (dt < 3)
		return;
	int ma = -hw_battery_ma();
	bool same = was == on && at && dt < 10;
	at = ms_mark(now);
	was = on;
	if (!same || ma < 5)		// the screen has just changed, or it is on the charger
		return;
	float span = use[on].s < (uint32_t)SPAN_S ? (float)(use[on].s + dt) : SPAN_S;
	use[on].ma += ((float)ma - use[on].ma) * (float)dt / span;
	use[on].s += dt;
}

// ---- The GPS ------------------------------------------------------------------------------------------------------
// With a track being recorded it can rest only while the radio lies still, and tracks are recorded unless that is turned
// off; a night in a hut is most of a battery. Still is five minutes in one place by the GPS, and untouched by the motion
// sensor. It wakes when the radio is moved, and every ten minutes for a look: a boat or a train can move without its
// being felt
#define STILL_MS	300000u
#define LOOK_MS		600000u
#define LOOK_FOR_MS	90000u
#define STILL_M		25
#define STILL_G		0.06f
static struct {
	bool on;			// it has to be felt whether the radio moves
	bool placed, felt;		// where it lay, and how
	int32_t lat, lon;
	float a[3];
	uint32_t since, rest_ms, look_ms;	// it lies still since then; the GPS rests since then; it has woken for a look
} calm;
bool power_feels(void) { return calm.on; }

static bool lies_still(uint32_t now, const nav_view_t *v)	// once a second. True: the GPS may rest
{
	hw_motion_t m;
	bool moved = !calm.on;
	if (!hw_motion_present())
		return false;
	if (!calm.on)
		memset(&calm, 0, sizeof(calm));
	calm.on = true;
	if (hw_motion(&m)) {
		for (int i = 0; i < 3 && calm.felt; i++)
			moved |= fabsf(m.a[i] - calm.a[i]) > STILL_G;
		if (moved || !calm.felt)
			memcpy(calm.a, m.a, sizeof(calm.a));
		calm.felt = true;
	}
	if (G.fix && v->fix && (!calm.placed || nav_distance_m(v->pos.lat, v->pos.lon, calm.lat, calm.lon) > STILL_M)) {
		calm.placed = moved = true;
		calm.lat = v->pos.lat;
		calm.lon = v->pos.lon;
	}
	if (moved) {
		calm.since = now;
		calm.rest_ms = calm.look_ms = 0;
	} else if (calm.look_ms) {
		if (!G.fix && now - calm.look_ms < LOOK_FOR_MS)
			return false;
		calm.look_ms = 0;		// still there, or no sky here to see it by
		calm.rest_ms = ms_mark(now);
	} else if (calm.rest_ms) {
		if (now - calm.rest_ms > LOOK_MS)
			calm.look_ms = ms_mark(now);
	} else if (now - calm.since > STILL_MS && calm.felt) {
		calm.rest_ms = ms_mark(now);
	}
	return calm.rest_ms && !calm.look_ms;
}

static void gps_poll_rest(uint32_t now)
{
	static uint32_t off_ms, looked;
	bool rest = false, track = false;
	if (!ui_asleep()) {
		off_ms = 0;
	} else {
		nav_view_t v;
		if (!off_ms)
			off_ms = ms_mark(now);
		if (now - looked < 1000u)
			return;
		looked = now;
		here(&v);
		// something goes on that has to know where it is, or what time it is to the second
		bool must = P4.gps_stays || v.target.kind != NAV_TARGET_NONE || web_on() || cable_there() || !app_time() ||
			((S.beacon_min || W.every_min || WS.state != WSPR_ST_OFF) && p4_radio_on() && R.present);
		track = !must && v.log_on;
		rest = now - off_ms > GPS_AFTER_MS && !must && (!track || lies_still(now, &v));
	}
	if (!track)
		calm.on = false;
	if (rest != hw_gps_resting())
		hw_gps_rest(rest);
}

static void open_page(void) { scr_battery_open(); }

static void saver_poll(void)
{
	static const uint8_t marks[3] = { SAVER_PCT, 10, 5 };
	static int past;			// how many of them it has gone down past
	static bool tell;
	int pct = hw_battery_pct();
	bool charging = hw_battery_ma() > 20;
	if (pct >= 0) {
		if (charging || pct > SAVER_PCT + 4)
			low = false;
		else if (pct <= SAVER_PCT)
			low = true;
		while (past && (charging || pct > marks[past - 1] + 4))
			past--;
		while (!charging && past < 3 && pct <= marks[past]) {
			past++;
			tell = true;
			if (P4.buzz && past > 1)
				hw_buzz(300);
		}
	}
	bool on = P4.saver == SAVER_ALWAYS || (P4.saver == SAVER_LOW && low);
	if (on != saver) {
		saver = on;
		ui_sleep_after(p4_sleep_s());
		hw_backlight(p4_backlight_level());	// (with the screen off: for when it is on)
		ui_dirty();
	}
	if (tell && !ui_asleep()) {
		char t[32];
		tell = false;
		snprintf(t, sizeof(t), "Battery at %d%%", pct);
		if (past)
			ui_banner(IC_BATTERY, t, saver ? "The saver is on. Tap for more" : "Charge it soon", open_page);
	}
}

void power_poll(void)
{
	uint32_t now = hw_ms();
	hw_slow(ui_asleep());
	gps_poll_rest(now);
	measure(now, !ui_asleep());
	saver_poll();
	kestrel_rest();
}

// ---- The page -----------------------------------------------------------------------------------------------------
static scr_t bat;
enum { B_SAVER = 1, B_SLEEP, B_GPS, B_SIZE, B_AGAIN };
static const char *const saver_names[SAVER_N] = { "Below 20%", "Always", "Never" };
const char *p4_saver_option(int i, int *v) { *v = i; return i < SAVER_N ? saver_names[i] : NULL; }

static void fmt_left(char *b, size_t n, float ma)	// how long what is in it lasts at that
{
	int pct = hw_battery_pct();
	float mah = (float)(P4.bat_mah ? P4.bat_mah : BAT_MAH) * (float)pct / 100.0f;
	int min = (int)(mah * 60.0f / ma);
	if (min >= 600)
		snprintf(b, n, "%d hours", (min + 30) / 60);
	else if (min >= 60)
		snprintf(b, n, "%d h %02d min", min / 60, min % 60 / 10 * 10);
	else
		snprintf(b, n, "%d min", min);
}

static void bat_draw(scr_t *s)
{
	(void)s;
	char b[64], c[64];
	int pct = hw_battery_pct(), ma = hw_battery_ma(), mv = hw_battery_mv();
	bool charging = ma > 20;
	int y = ui_y(), h = 176;
	uint16_t tint = pct >= 0 && pct <= SAVER_PCT && !charging ? th.warn : th_night ? th.fg : th.acc;
	d_round(UI_SIDE, y, UI_W, h, 20, th.card);
	if (pct < 0) {
		d_text_fit(&f34b, UI_SIDE + 24, y + 36, UI_W - 48, "The battery's gauge", th.fg);
		d_text_fit(&f34b, UI_SIDE + 24, y + 80, UI_W - 48, "doesn't answer", th.fg);
	} else {
		snprintf(b, sizeof(b), "%d%%", pct);
		d_text(&f72b, UI_SIDE + 24, y + 14, b, th.fg);
		int x = UI_SIDE + 224, w = UI_W - 244;
		if (charging)
			snprintf(b, sizeof(b), "%d mA in", ma);
		else
			snprintf(b, sizeof(b), "%d mA out", ma < 0 ? -ma : 0);
		d_text_fit(&f34b, x, y + 22, w, b, th.fg);
		snprintf(b, sizeof(b), "%s, %d.%02d V", charging ? "charging" : ma > -5 ? "on the charger" : "now", mv / 1000,
			 mv % 1000 / 10);
		d_text_fit(&f24, x, y + 68, w, b, th.dim);
		ui_bar(UI_SIDE + 24, y + 124, UI_W - 48, 24, pct, tint);
	}
	ui_space(h);
	if (pct >= 0) {
		ui_head("How long it lasts");
		ui_card();
		for (int on = 1; on >= 0; on--) {
			bool known = use[on].s >= MEASURED_S;
			if (known) {
				fmt_left(b, sizeof(b), use[on].ma);
				snprintf(c, sizeof(c), "%.0f mA on average", (double)use[on].ma);
			}
			ui_row(0, 0, &(row_t){ .icon = on ? IC_SUN : IC_SLEEP, .label = on ? "Screen on" : "Screen off",
					      .sub = known ? c : on ? "Measured while the screen is on" : "Measured while the screen is off",
					      .value = known ? b : T_DASH, .flags = R_STILL });
		}
		ui_card_end();
	}

	ui_head("Saving");
	ui_card();
	ui_row(B_SAVER, 0, &(row_t){ .icon = IC_BATTERY, .label = "Saver", .sub = saver ? "On: half the light, off after 30 s" :
				    "Half the light, off after 30 s",
				    .value = saver_names[P4.saver < SAVER_N ? P4.saver : 0], .flags = R_NEXT });
	if (P4.sleep_s >= 60)
		snprintf(b, sizeof(b), "%d min", P4.sleep_s / 60);
	else
		snprintf(b, sizeof(b), P4.sleep_s ? "%d s" : "Never", P4.sleep_s);
	ui_row(B_SLEEP, 0, &(row_t){ .icon = IC_CLOCK, .label = "Screen off after", .value = b, .flags = R_NEXT });
	ui_row(B_GPS, 0, &(row_t){ .icon = IC_SATELLITE, .label = "GPS rests with it", .sub = "When nothing needs it",
				  .flags = (uint16_t)(R_SWITCH | (P4.gps_stays ? 0 : R_ON)) });
	static const char *const what[SAVE_N] = { "Turning the screen's chip off", "Slowing the processor", "Turning the Wi-Fi chip off", "Feeling for the DM-32's cable" };
	for (int i = 0; i < SAVE_N; i++)
		if (!hw_save_ok(i))
			ui_row(B_AGAIN, i, &(row_t){ .icon = IC_WARN, .label = what[i], .sub = "Not done: it stopped the radio",
						    .flags = R_WARN });
	ui_card_end();

	ui_head("On now");
	ui_card();
	snprintf(b, sizeof(b), "%d of 16", p4_backlight_level());
	ui_row(0, 0, &(row_t){ .icon = IC_SUN, .label = "Light", .value = b, .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_RADIO, .label = "Radio", .value = !R.present ? "not found" : radio_parked() ? "held off" : !S.radio_on ? "off" :
			      R.state == RADIO_TX ? "sending" : "listening", .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_SATELLITE, .label = "GPS", .value = hw_gps_resting() ? "resting" : "on", .flags = R_STILL });
	kes_dev_t d;
	kestrel_dev(&d);
	bool c6 = hw_c6_state() == C6_ON;
	net_view_t net;
	net_view(&net);
	const bool sta = net.mode == NET_WIFI && net.state != NS_OFF;
	ui_row(0, 0, &(row_t){ .icon = IC_WIFI, .label = "Wi-Fi chip", .sub = !c6 ? NULL : web_on() && d.on ?
			      "For the phone app and the Kestrel" : web_on() ? "For the phone app" : sta && d.on ? "For the Wi-Fi and the Kestrel" :
			      sta ? "For the Wi-Fi" : d.on ? "For the Kestrel" :
			      "Off in a moment", .value = c6 ? "on" : "off", .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_VOLUME, .label = "Sound", .value = hw_sound_on() ? "on" : "off", .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_CAMERA, .label = "Camera", .value = hw_cam_state(NULL, 0) == CAM_OFF ? "off" : "on",
			      .flags = R_STILL });
	ui_card_end();

	ui_head("This battery");
	snprintf(b, sizeof(b), "%u mAh", P4.bat_mah ? P4.bat_mah : BAT_MAH);
	ui_row(B_SIZE, 0, &(row_t){ .label = "Size", .sub = "For working out how long it lasts", .value = b, .flags = R_NEXT });
	ui_note("Whatever nothing is using turns itself off. The switch on the case turns off all of it.");
}

static void set_size(int32_t v, void *c) { (void)c; P4.bat_mah = (uint16_t)v; p4_save(); }
static void pick_saver(int i, void *c)
{
	(void)c;
	P4.saver = (uint8_t)i;
	p4_save();
}
static void again(void *c)
{
	hw_save_again((int)(intptr_t)c);
	ui_toast("It will be tried again");
}

static void bat_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case B_SAVER: {
		mitem_t it[SAVER_N];
		for (int i = 0; i < SAVER_N; i++)
			it[i] = (mitem_t){ IC_NONE, saver_names[i], NULL, P4.saver == i ? MI_ON : 0 };
		ui_menu("Battery saver", "Half the light, and the screen off 30 seconds after the last touch.", it, SAVER_N, pick_saver,
			NULL);
		break;
	}
	case B_SLEEP: p4_sleep_menu(); break;
	case B_GPS:
		P4.gps_stays = !P4.gps_stays;
		p4_save();
		break;
	case B_SIZE: ui_edit_num("The battery's size", P4.bat_mah ? P4.bat_mah : BAT_MAH, 100, 20000, 50, 0, "mAh", set_size, NULL);
		break;
	case B_AGAIN:
		ui_confirm("The radio stopped, or started afresh, in the middle of this, so it isn't done any more.\n\nIf that was "
			   "only the battery switch, it can be tried again.", "Try again", false, again, (void *)(intptr_t)arg);
		break;
	default: break;
	}
}

static void bat_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 1000u) {
		t = hw_ms();
		ui_dirty();
	}
}

void scr_battery_open(void)
{
	bat = (scr_t){ .title = "Battery", .draw = bat_draw, .tap = bat_tap, .tick = bat_tick };
	ui_push(&bat);
}
