// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The Stations tab: who has been heard, and what each one's page can do. And the weather
#include "p4app.h"
#include "../companion.h"
#include "../kestrel.h"
#include "../voice.h"
#include "navigate/nav_geo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void slow_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 1000u) {
		t = hw_ms();
		ui_dirty();
	}
}

// ---- Choosing one, for a message, a memo or a photo ---------------------------------------------------------------
#define CHOICES 12
static char choice[CHOICES][TL_CALL_LEN], choose_title[32];
static int nchoice;
static bool choose_all;			// a message may go to everyone: that is the first of them
static void (*choose_cb)(const char *call);

static void choose_typed(const char *t, void *c)
{
	(void)c;
	char call[TL_CALL_LEN];
	if (!t[0])
		return;
	if (!companion_call(t, call))
		ui_toast("That isn't a callsign");
	else
		choose_cb(call);
}

static void chosen(int i, void *c)
{
	(void)c;
	if (choose_all && i-- == 0)
		choose_cb(MSG_EVERYONE);
	else if (i < nchoice)
		choose_cb(choice[i]);
	else
		ui_edit_text(choose_title, "Their callsign, like ZL1ABC-7", "", 9, ED_CALL, "OK", choose_typed, NULL);
}

void scr_choose_station(const char *title, const char *now, void (*cb)(const char *call))
{
	mitem_t all[CHOICES + 2], *it = all;
	snprintf(choose_title, sizeof(choose_title), "%s", title);
	choose_cb = cb;
	choose_all = cb == scr_compose;		// (a photo or a memo is a file, and that goes to one station)
	nchoice = 0;
	if (choose_all)
		*it++ = (mitem_t){ IC_SEND, "Everyone", "Every Tropo radio in range", 0 };
	app_lock();
	for (int i = 0; i < sta_count() && nchoice < CHOICES; i++, nchoice++) {
		snprintf(choice[nchoice], TL_CALL_LEN, "%s", sta_at(i)->call);
		it[nchoice] = (mitem_t){ IC_STATIONS, choice[nchoice], sta_at(i)->top == TL_L_SHARED ? NULL : "Has the fast levels",
					 now && tl_call_equal(now, choice[nchoice]) ? MI_ON : 0 };
	}
	app_unlock();
	if (!nchoice && !choose_all) {
		chosen(0, NULL);
		return;
	}
	it[nchoice] = (mitem_t){ IC_EDIT, "Type a callsign", NULL, 0 };
	ui_menu(title, NULL, all, (int)(it - all) + nchoice + 1, chosen, NULL);
}

// ---- The list -----------------------------------------------------------------------------------------------------
enum { SL_ROW = 1 };
static char calls[STA_MAX][TL_CALL_LEN];	// as they were drawn: the list moves when one is heard

static void sl_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	here(&v);
	static station_t all[STA_MAX];	// copied: the radio's task isn't kept waiting while they are drawn
	app_lock();
	int n = sta_count();
	for (int i = 0; i < n; i++)
		all[i] = *sta_at(i);
	app_unlock();
	if (!n) {
		ui_space(30);
		ui_para("Nobody heard yet.");
		ui_note("Stations show here when this radio hears a position, a message or weather from them on the channel set "
			"under Radio.");
		return;
	}
	ui_card();
	for (int i = 0; i < n; i++) {
		const station_t *st = &all[i];
		char b[48], ago[24], sub[96];
		snprintf(calls[i], TL_CALL_LEN, "%s", st->call);
		fmt_away(b, sizeof(b), &v, st->lat, st->lon);
		if (!st->pos)
			b[0] = 0;
		app_fmt_ago(st->ms, ago, sizeof(ago));
		snprintf(sub, sizeof(sub), "%s  " T_DOT "  %d dBm%s%s", ago, st->rssi, st->comment[0] ? "  " T_DOT "  " : "",
			 st->comment);
		bool old = hw_ms() - st->ms > 15u * 60000u;
		ui_row(SL_ROW, i, &(row_t){ .icon = st->wx ? IC_WEATHER : st->top == TL_L_SHARED ? IC_RADIO : IC_CHIP,
					   .label = st->call, .sub = sub,
					    .value = b, .color = old ? th.dim : 0 });
	}
	ui_card_end();
}

static void sl_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == SL_ROW)
		scr_station_open(calls[arg]);
	else if (id == UI_ACT0)
		scr_map_open(true);
}

scr_t scr_stas = { .title = "Stations heard", .draw = sl_draw, .tap = sl_tap, .tick = slow_tick, .act = { IC_MAP } };
void scr_stations_open(void) { ui_go(&scr_stas); }

// ---- One station --------------------------------------------------------------------------------------------------
static scr_t page;
static char who[TL_CALL_LEN];
enum { ST_MSG = 1, ST_VOICE, ST_PHOTO, ST_MAP, ST_GO };

static bool station(const char *call, station_t *out)
{
	bool ok = false;
	app_lock();
	for (int i = 0; i < sta_count() && !ok; i++)
		if (tl_call_equal(sta_at(i)->call, call)) {
			*out = *sta_at(i);
			ok = true;
		}
	app_unlock();
	return ok;
}

static void st_draw(scr_t *s)
{
	(void)s;
	station_t st;
	nav_view_t v;
	here(&v);
	bool heard = station(who, &st);
	char b[64], c[64];
	if (heard && st.pos) {
		int y = ui_y(), w = UI_W / 2;
		d_round(UI_SIDE, y, UI_W, 116, 20, th.card);
		snprintf(b, sizeof(b), "-");
		snprintf(c, sizeof(c), "-");
		if (v.fix) {
			fmt_dist(b, sizeof(b), nav_distance_m(v.pos.lat, v.pos.lon, st.lat, st.lon));
			fmt_bearing(c, sizeof(c), nav_bearing(v.pos.lat, v.pos.lon, st.lat, st.lon));
		}
		ui_fact(UI_SIDE + 20, y + 14, w - 26, "Distance", b, th.fg);
		ui_fact(UI_SIDE + 20 + w, y + 14, w - 26, "Bearing", c, th.fg);
		ui_space(116 + 14);
	}
	static const char *const a[3] = { "Message", "Memo", "Photo" }, *const d[2] = { "On the map", "Go to" };
	static const uint8_t ai[3] = { IC_NONE, IC_MIC, IC_CAMERA }, di[2] = { IC_MAP, IC_GOTO };
	ui_buttons(ST_MSG, a, ai, 3, 0);
	if (heard && st.pos)
		ui_buttons(ST_MAP, d, di, 2, -1);
	if (!heard) {
		ui_note("Not heard since the radio was turned on.");
		return;
	}
	ui_card();
	app_fmt_ago(st.ms, b, sizeof(b));
	snprintf(c, sizeof(c), "%d dBm", st.rssi);
	ui_row(0, 0, &(row_t){ .icon = IC_CLOCK, .label = "Heard", .value = b, .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_WSPR, .label = "Signal", .value = c, .flags = R_STILL });
	if (st.pos) {
		fmt_grid(b, sizeof(b), st.lat, st.lon);
		fmt_latlon(c, sizeof(c), st.lat, st.lon);
		ui_row(0, 0, &(row_t){ .icon = IC_LOCATE, .label = b, .sub = c, .flags = R_STILL });
		if (st.speed_kmh) {
			int o = snprintf(c, sizeof(c), "%u km/h", st.speed_kmh);
			if (st.course && st.course <= 360)	// 0 or more: it didn't say. North is 360
				snprintf(c + o, sizeof(c) - (size_t)o, ", heading %03u" DEG, st.course % 360);
			ui_row(0, 0, &(row_t){ .icon = IC_TRIP, .label = "Moving", .value = c, .flags = R_STILL });
		}
	}
	if (st.comment[0])
		ui_row(0, 0, &(row_t){ .icon = IC_INFO, .label = "Says", .sub = st.comment, .flags = R_STILL });
	if (st.wx) {
		int o = 0;
		b[0] = 0;
		if (st.temp_c10 != WEATHER_TEMP_NONE)
			o = snprintf(b, sizeof(b), "%s%d.%d" DEG "C", st.temp_c10 < 0 ? T_MINUS : "", abs(st.temp_c10) / 10,
				     abs(st.temp_c10) % 10);
		if (st.rh10 != WEATHER_U16_NONE && st.rh10)
			o += snprintf(b + o, sizeof(b) - (size_t)o, "%s%u%%", o ? "  " T_DOT "  " : "", st.rh10 / 10);
		if (st.baro_hpa10)
			snprintf(b + o, sizeof(b) - (size_t)o, "%s%u hPa", o ? "  " T_DOT "  " : "", st.baro_hpa10 / 10);
		ui_row(0, 0, &(row_t){ .icon = IC_WEATHER, .label = "Weather", .sub = b, .flags = R_STILL });
	}
	ui_row(0, 0, &(row_t){ .icon = IC_CHIP, .label = "Its radio",
			       .sub = st.top == TL_L_SHARED ? "Shared level only, as a DM-32UV" :
				       "Has the fast levels", .flags = R_STILL });
	ui_card_end();
}

static void st_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	station_t st;
	switch (id) {
	case ST_MSG: scr_thread_open(who); break;
	case ST_VOICE: scr_voice_to(who); break;
	case ST_PHOTO: scr_photo_for(who); break;
	case ST_MAP: scr_map_station(who); break;
	case ST_GO:
		if (!station(who, &st) || !st.pos)
			break;
		app_lock();
		navigate_goto_point(st.lat, st.lon, st.call);
		app_unlock();
		scr_pointer_open();
		break;
	default: break;
	}
}

static bool st_key(scr_t *s, const hw_key_t *k)	// (the key with the microphone)
{
	if (k->key != KB_REC)
		return false;
	if (k->down)
		st_tap(s, ST_VOICE, 0);
	return true;
}

void scr_station_open(const char *call)
{
	char c[TL_CALL_LEN];
	snprintf(c, sizeof(c), "%s", call);
	snprintf(who, sizeof(who), "%s", c);
	page = (scr_t){ .title = who, .draw = st_draw, .tap = st_tap, .tick = slow_tick, .key = st_key };
	ui_push(&page);
}

// ---- Weather ------------------------------------------------------------------------------------------------------
static scr_t wx;
enum { WX_KES = 1, WX_APRS };

static void wx_fact(int i, const char *name, const char *val)
{
	int w = UI_W / 2, y = ui_y() + 14 + i / 2 * 98;
	ui_fact(UI_SIDE + 20 + (i % 2) * w, y, w - (i % 2 ? 26 : 8), name, val, th.fg);
}

static void wx_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	weather_t w;
	here(&v);
	weather_here_t at = { .pos = v.fix, .lat = v.pos.lat, .lon = v.pos.lon,
			      .alt_m = v.fix && v.pos.alt_m != NAV_ALT_NONE ? v.pos.alt_m : WEATHER_ALT_NONE };
	char b[48], c[64], ago[24];
	if (!weather_get(&w, hw_ms(), &at)) {
		ui_space(16);
		ui_para("No reading now.");
		ui_note("The weather comes from a Kestrel DROP over Bluetooth, or from the APRS weather stations this radio hears: "
			"the nearest "
			"within 30 km, under 30 minutes old.");
	} else {
		int y = ui_y();
		d_round(UI_SIDE, y, UI_W, 156, 20, th.card);
		if (w.temp_c10 != WEATHER_TEMP_NONE)
			snprintf(b, sizeof(b), "%s%d.%d" DEG "C", w.temp_c10 < 0 ? T_MINUS : "", abs(w.temp_c10) / 10, abs(w.temp_c10) % 10);
		else
			snprintf(b, sizeof(b), "-");
		d_text(&f72b, UI_SIDE + 20, y + 8, b, th.fg);
		app_fmt_ago(w.ms, ago, sizeof(ago));
		if (w.dist_m != WEATHER_DIST_NONE) {
			char d[16];
			fmt_dist(d, sizeof(d), w.dist_m);
			snprintf(c, sizeof(c), "%s, %s away, %s", w.call[0] ? w.call : "The Kestrel", d, ago);
		} else {
			snprintf(c, sizeof(c), "%s, %s", w.call[0] ? w.call : "The Kestrel", ago);
		}
		d_text_fit(&f24, UI_SIDE + 20, y + 108, UI_W - 40, c, th.dim);
		ui_space(156 + 14);
		int n = 0, rows = ((w.rh10 != WEATHER_U16_NONE) + (w.dew_c10 != WEATHER_TEMP_NONE) + (w.press_hpa10 != 0) +
				   (w.baro_hpa10 != 0) + 2 * (w.wind_dms != WEATHER_U16_NONE) + 1) / 2;
		ui_plate(ui_y(), rows * 98 + 18, th.card);
		ui_cut(ui_y());
		for (int i = 1; i < rows; i++)
			ui_cut(ui_y() + 7 + i * 98);
		if (w.rh10 != WEATHER_U16_NONE) {
			snprintf(b, sizeof(b), "%u%%", (w.rh10 + 5u) / 10u);
			wx_fact(n++, "Humidity", b);
		}
		if (w.dew_c10 != WEATHER_TEMP_NONE) {
			snprintf(b, sizeof(b), "%s%d.%d" DEG "C", w.dew_c10 < 0 ? T_MINUS : "", abs(w.dew_c10) / 10, abs(w.dew_c10) % 10);
			wx_fact(n++, "Dew point", b);
		}
		if (w.press_hpa10) {
			snprintf(b, sizeof(b), "%u.%u hPa", w.press_hpa10 / 10, w.press_hpa10 % 10);
			wx_fact(n++, "Pressure here", b);
		}
		if (w.baro_hpa10) {
			snprintf(b, sizeof(b), "%u.%u hPa", w.baro_hpa10 / 10, w.baro_hpa10 % 10);
			wx_fact(n++, "At sea level", b);
		}
		if (w.wind_dms != WEATHER_U16_NONE) {
			unsigned kmh10 = w.wind_dms * 36u / 10u;
			snprintf(b, sizeof(b), "%u.%u km/h", kmh10 / 10, kmh10 % 10);
			wx_fact(n++, "Wind", b);
			if (w.wind_from != WEATHER_U16_NONE)
				snprintf(b, sizeof(b), "%03u" DEG, w.wind_from);
			else
				snprintf(b, sizeof(b), "-");
			wx_fact(n++, "Wind from", b);
		}
		ui_space(rows * 98 + 18 + 14);
	}
	kes_dev_t kd;
	kes_status_t ks;
	kestrel_dev(&kd);
	kestrel_status(&ks);
	ui_card();
	ui_row(WX_KES, 0, &(row_t){ .icon = IC_KESTREL, .label = "Kestrel DROP", .value = !kd.on ? "off" :
				   ks.failed ? "no Bluetooth" : ks.state == KS_READY ? "connected" : "looking",
				    .flags = R_NEXT });
	static const char *const wh[3] = { "off", "any", "my own" };
	ui_row(WX_APRS, 0, &(row_t){ .icon = IC_STATIONS, .label = "From APRS stations",
				    .value = wh[S.aprs_wx < 3 ? S.aprs_wx : 1], .flags = R_NEXT });
	ui_card_end();
}

static void set_aprs_wx(int i, void *c)
{
	(void)c;
	static const uint8_t m[3] = { 1, 2, 0 };
	S.aprs_wx = m[i];
	settings_save();
	app_wx_sources();
}

static void wx_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == WX_KES) {
		scr_kestrel_open();
	} else if (id == WX_APRS) {
		mitem_t it[3] = { { IC_STATIONS, "Every station's", "The nearest one heard", S.aprs_wx == 1 ? MI_ON : 0 },
				  { IC_HOME, "Only my own stations'", "My callsign with any SSID", S.aprs_wx == 2 ? MI_ON : 0 },
				  { IC_CLOSE, "None", NULL, S.aprs_wx == 0 ? MI_ON : 0 } };
		ui_menu("Weather from APRS", NULL, it, 3, set_aprs_wx, NULL);
	}
}

void scr_weather_open(void)
{
	wx = (scr_t){ .title = "Weather", .draw = wx_draw, .tap = wx_tap, .tick = slow_tick };
	ui_push(&wx);
}
