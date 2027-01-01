// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// The T-Beam's settings as the Wi-Fi page sees them (tb_web.c): every setting as JSON, and the changes the page sends
// through the same checks the buttons use (tb_set_*). Plain C on cJSON, so it runs on a computer too.
#include "tb_json.h"
#include "tb_ui.h"
#include "tb_settings.h"
#include "app.h"
#include "cable.h"
#include "cable_ble.h"
#include "chat.h"
#include "net.h"
#include "still.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>


cJSON *tb_json_settings(void)
{
	cJSON *j = cJSON_CreateObject();
	char b[24];
	app_lock();
	cJSON_AddStringToObject(j, "board", TB_BOARD);
	cJSON_AddStringToObject(j, "version", APP_VERSION);
	cJSON_AddStringToObject(j, "call", S.call);
	cJSON_AddNumberToObject(j, "ssid", S.ssid);
	snprintf(b, sizeof(b), "%lu.%04lu", (unsigned long)(S.freq_hz / 1000000), (unsigned long)(S.freq_hz % 1000000 / 100));
	cJSON_AddStringToObject(j, "freq_mhz", b);
	cJSON_AddNumberToObject(j, "freq_min", FREQ_MIN / 1e6);
	cJSON_AddNumberToObject(j, "freq_max", FREQ_MAX / 1e6);
	cJSON_AddStringToObject(j, "freq_range", FREQ_RANGE_TEXT);
	// ... the same as numbers: each stretch it may be set in
	const double from_to[2][2] = { { FREQ_MIN / 1e6, FREQ_GAP_FROM / 1e6 }, { FREQ_GAP_TO / 1e6, FREQ_MAX / 1e6 } };
	cJSON *fr = cJSON_AddArrayToObject(j, "freq_ranges");
	for (int i = 0; i < 2; i++)
		if (from_to[i][0] < from_to[i][1])
			cJSON_AddItemToArray(fr, cJSON_CreateDoubleArray(from_to[i], 2));
	cJSON_AddBoolToObject(j, "dm32", BAND_HAS_DM32);	// may a DM-32UV be on the channel at all
	cJSON_AddNumberToObject(j, "power_dbm", S.power_dbm);
	cJSON_AddNumberToObject(j, "power_min", hw_rf_min_dbm());
	cJSON_AddNumberToObject(j, "power_max", hw_rf_max_dbm());
	cJSON_AddBoolToObject(j, "radio_on", S.radio_on);
	// The calling level by its number, with the choices and which of them a DM-32UV hears; the band plan's channels
	cJSON_AddNumberToObject(j, "calling", S.calling);
	cJSON *cl = cJSON_AddArrayToObject(j, "callings");
	for (int i = 0; i < CALLING_N; i++) {
		cJSON *o = cJSON_CreateObject();
		cJSON_AddNumberToObject(o, "id", calling_levels[i]);
		cJSON_AddStringToObject(o, "name", calling_name(calling_levels[i]));
		cJSON_AddBoolToObject(o, "dm32", BAND_HAS_DM32 && calling_levels[i] == TL_L_SHARED);
		cJSON_AddItemToArray(cl, o);
	}
	cJSON *sp = cJSON_AddArrayToObject(j, "freq_spots");
	for (int i = 0; i < FREQ_SPOTS; i++) {
		cJSON *o = cJSON_CreateObject();
		char f[16];
		fmt_freq_mhz(f, sizeof(f), freq_spots[i].hz);
		cJSON_AddStringToObject(o, "mhz", f);
		cJSON_AddStringToObject(o, "what", freq_spots[i].what);
		cJSON_AddItemToArray(sp, o);
	}
	cJSON_AddNumberToObject(j, "top", S.top);
	cJSON *lv = cJSON_AddArrayToObject(j, "levels");
	for (int i = TL_LADDER_FAST; i < TL_LADDER_LEN; i++) {
		cJSON *o = cJSON_CreateObject();
		cJSON_AddNumberToObject(o, "id", tl_ladder[i]);
		cJSON_AddStringToObject(o, "name", tl_levels[tl_ladder[i]].name);
		if (top_note(tl_ladder[i]))
			cJSON_AddStringToObject(o, "note", top_note(tl_ladder[i]));
		cJSON_AddItemToArray(lv, o);
	}
	cJSON_AddNumberToObject(j, "beacon_min", S.beacon_min);
	cJSON_AddStringToObject(j, "beacon_text", S.beacon_text);
	cJSON_AddNumberToObject(j, "trim_ppm", S.trim_cppm / 100.0);
	cJSON_AddNumberToObject(j, "screen_off", T.screen_off);
	cJSON_AddNumberToObject(j, "contrast", T.contrast);
	cJSON_AddBoolToObject(j, "flip", T.flip);
	cJSON_AddBoolToObject(j, "blink", T.blink);
#if KD_SUPREME
	cJSON_AddBoolToObject(j, "usb_charge", T.usb_charge);
	cJSON_AddBoolToObject(j, "beacon_wx", T.beacon_wx);
#endif
	cJSON *rp = cJSON_AddArrayToObject(j, "replies");
	for (int i = 0; i < TB_REPLIES; i++)
		cJSON_AddItemToArray(rp, cJSON_CreateString(T.replies[i]));
	cJSON_AddNumberToObject(j, "reply_len", TB_REPLY_LEN);
	app_unlock();
	cJSON_AddNumberToObject(j, "track_m", tb_track_m());
	// Tropo Chat's: the name on it, and the Wi-Fi it needs. Those heard at the last look and those kept; no password goes out
	char name[CHAT_NAME + 1];
	net_view_t v;
	net_view(&v);
	chat_name(name, sizeof(name));
	cJSON_AddStringToObject(j, "chat_name", name);
	cJSON_AddBoolToObject(j, "wifi_on", v.on);
	cJSON *nw = cJSON_AddArrayToObject(j, "wifi_nets");
	net_seen_t *n = malloc(sizeof(*n) * NET_LIST);
	const int k = n ? net_list(n, NET_LIST) : 0;
	for (int i = 0; i < k; i++) {
		if (n[i].auth == WA_OLD || n[i].auth == WA_COMPANY)	// (it can't join those)
			continue;
		cJSON *o = cJSON_CreateObject();
		cJSON_AddStringToObject(o, "ssid", n[i].ssid);
		cJSON_AddNumberToObject(o, "rssi", n[i].rssi);
		cJSON_AddBoolToObject(o, "kept", n[i].kept);
		cJSON_AddBoolToObject(o, "open", n[i].auth == WA_OPEN || n[i].auth == WA_OPEN_SAFE);
		cJSON_AddItemToArray(nw, o);
	}
	free(n);
#if KD_SUPREME
	// Its Bluetooth (../cable_ble.h): what a tablet needs to pair with it, the code only while one may; and its switch, as a row of its own
	// that says itself what it is ("own": a heading, and rows), so the tablet needs no page made for it
	ble_view_t bv;
	cable_ble_view(&bv);
	cJSON *bt = cJSON_AddObjectToObject(j, "bt");
	cJSON_AddBoolToObject(bt, "on", bv.on);
	cJSON_AddBoolToObject(bt, "up", bv.up);
	cJSON_AddBoolToObject(bt, "crashed", bv.crashed);
	cJSON_AddBoolToObject(bt, "there", bv.there);
	cJSON_AddNumberToObject(bt, "paired", bv.paired);
	cJSON_AddStringToObject(bt, "name", bv.name);
	cJSON_AddStringToObject(bt, "addr", bv.addr);
	if (bv.code[0])
		cJSON_AddStringToObject(bt, "code", bv.code);
	cJSON *g = cJSON_CreateObject(), *row = cJSON_CreateObject();
	cJSON_AddStringToObject(g, "head", "Bluetooth");
	cJSON_AddItemToArray(cJSON_AddArrayToObject(g, "rows"), row);
	cJSON_AddStringToObject(row, "id", "bt_on");
	cJSON_AddStringToObject(row, "name", "Bluetooth for a tablet");
	cJSON_AddStringToObject(row, "note", "It connects without the cable, once the two are paired");
	cJSON_AddStringToObject(row, "kind", "switch");
	cJSON_AddBoolToObject(row, "value", bv.on);
	cJSON_AddItemToArray(cJSON_AddArrayToObject(j, "own"), g);
#endif
	return j;
}

// "432.65" -> 432650000; 0 when it isn't a frequency
uint32_t tb_parse_mhz(const char *s)
{
	uint64_t hz = 0;
	int frac = -1;
	for (; *s; s++) {
		if (*s == '.' && frac < 0) {
			frac = 0;
		} else if (*s >= '0' && *s <= '9') {
			if (frac >= 6)
				continue;	// past 1 Hz
			hz = hz * 10 + (uint64_t)(*s - '0');
			if (frac >= 0)
				frac++;
			if (hz > 100000000000ull)
				return 0;
		} else if (*s != ' ') {
			return 0;
		}
	}
	for (int i = frac < 0 ? 0 : frac; i < 6; i++)
		hz *= 10;
	return hz > UINT32_MAX ? 0 : (uint32_t)hz;
}

static void refused(cJSON *errs, const char *field, const char *why)
{
	cJSON *o = cJSON_CreateObject();
	cJSON_AddStringToObject(o, "field", field);
	cJSON_AddStringToObject(o, "why", why);
	cJSON_AddItemToArray(errs, o);
}

void tb_json_apply(const cJSON *j, cJSON *errs)
{
	const cJSON *v;
	if ((v = cJSON_GetObjectItem(j, "call")) && cJSON_IsString(v) && strcmp(v->valuestring, S.call) != 0)
		if (!tb_set_call(v->valuestring))
			refused(errs, "call", "A callsign is 3 to 6 letters and digits");
	if ((v = cJSON_GetObjectItem(j, "ssid")) && cJSON_IsNumber(v) && v->valueint != S.ssid)
		tb_set_ssid(v->valueint);
	if ((v = cJSON_GetObjectItem(j, "freq_mhz")) && (cJSON_IsString(v) || cJSON_IsNumber(v))) {
		char b[24];
		if (cJSON_IsString(v))
			snprintf(b, sizeof(b), "%s", v->valuestring);
		else
			snprintf(b, sizeof(b), "%.6f", v->valuedouble);
		uint32_t hz = tb_parse_mhz(b);
		if (hz != S.freq_hz && !tb_set_freq(hz)) {
			char why[80];
			snprintf(why, sizeof(why), "The frequency has to be %s", FREQ_RANGE_TEXT);
			refused(errs, "freq_mhz", why);
		}
	}
	if ((v = cJSON_GetObjectItem(j, "power_dbm")) && cJSON_IsNumber(v) && v->valueint != S.power_dbm)
		tb_set_power(v->valueint);
	if ((v = cJSON_GetObjectItem(j, "radio_on")) && cJSON_IsBool(v) && cJSON_IsTrue(v) != S.radio_on)
		tb_set_radio(cJSON_IsTrue(v));
	if ((v = cJSON_GetObjectItem(j, "calling")) && cJSON_IsNumber(v) && v->valueint != S.calling)
		if (v->valueint < 0 || v->valueint > 255 || !tb_set_calling((uint8_t)v->valueint))
			refused(errs, "calling", "Not a calling level");
	if ((v = cJSON_GetObjectItem(j, "top")) && cJSON_IsNumber(v) && v->valueint != S.top)
		if (!tb_set_top(v->valueint))
			refused(errs, "top", "Not a level");
	if ((v = cJSON_GetObjectItem(j, "beacon_min")) && cJSON_IsNumber(v) && v->valueint != S.beacon_min)
		tb_set_beacon(v->valueint);
	if ((v = cJSON_GetObjectItem(j, "beacon_text")) && cJSON_IsString(v) && strcmp(v->valuestring, S.beacon_text) != 0)
		tb_set_beacon_text(v->valuestring);
	if ((v = cJSON_GetObjectItem(j, "trim_ppm")) && cJSON_IsNumber(v)) {
		int c = (int)lround(v->valuedouble * 100.0);
		if (c != S.trim_cppm)
			tb_set_trim(c);
	}
	if ((v = cJSON_GetObjectItem(j, "track_m")) && cJSON_IsNumber(v) && v->valueint != tb_track_m())
		tb_set_track_m(v->valueint);
	if ((v = cJSON_GetObjectItem(j, "chat_name")) && cJSON_IsString(v))
		chat_set_name(v->valuestring);
	// a network to be known from now on: its name, and its password ("" where it has none)
	const cJSON *pw = cJSON_GetObjectItem(j, "wifi_pw");
	if ((v = cJSON_GetObjectItem(j, "wifi_ssid")) && cJSON_IsString(v) && v->valuestring[0] && cJSON_IsString(pw)) {
		if (strlen(v->valuestring) > 32)
			refused(errs, "wifi_ssid", "A Wi-Fi's name has 32 letters at most");
		else if (pw->valuestring[0] && !net_pw_ok(pw->valuestring))
			refused(errs, "wifi_pw", "A Wi-Fi password has 8 to 63 letters");
		else
			net_keep(v->valuestring, pw->valuestring);
	}
	if ((v = cJSON_GetObjectItem(j, "wifi_on")) && cJSON_IsBool(v))
		net_set(cJSON_IsTrue(v));
	bool tb_changed = false;
	if ((v = cJSON_GetObjectItem(j, "screen_off")) && cJSON_IsNumber(v) && v->valueint >= 0 && v->valueint < TB_OFF_N) {
		T.screen_off = (uint8_t)v->valueint;
		tb_changed = true;
	}
	if ((v = cJSON_GetObjectItem(j, "contrast")) && cJSON_IsNumber(v) && v->valueint >= 0 && v->valueint < TB_CONTRAST_N) {
		T.contrast = (uint8_t)v->valueint;
		tb_changed = true;
	}
	if ((v = cJSON_GetObjectItem(j, "flip")) && cJSON_IsBool(v)) {
		T.flip = cJSON_IsTrue(v);
		tb_changed = true;
	}
	if ((v = cJSON_GetObjectItem(j, "blink")) && cJSON_IsBool(v)) {
		T.blink = cJSON_IsTrue(v);
		tb_changed = true;
	}
#if KD_SUPREME
	if ((v = cJSON_GetObjectItem(j, "usb_charge")) && cJSON_IsBool(v)) {
		T.usb_charge = cJSON_IsTrue(v);
		tb_changed = true;
	}
	if ((v = cJSON_GetObjectItem(j, "beacon_wx")) && cJSON_IsBool(v)) {
		T.beacon_wx = cJSON_IsTrue(v);
		tb_changed = true;
	}
	if ((v = cJSON_GetObjectItem(j, "bt_on")) && cJSON_IsBool(v))
		cable_ble_set(cJSON_IsTrue(v));
	if ((v = cJSON_GetObjectItem(j, "bt_pair")) && cJSON_IsBool(v)) {	// a tablet may pair: the code is in "bt" then
		if (cJSON_IsTrue(v))
			cable_ble_set(true);
		cable_ble_open(cJSON_IsTrue(v));
	}
#endif
	if (tb_changed) {
		tb_settings_save();
		tb_settings_apply();
	}
	if ((v = cJSON_GetObjectItem(j, "replies")) && cJSON_IsArray(v)) {
		const char *want[TB_REPLIES];
		int n = 0;
		const cJSON *it;
		cJSON_ArrayForEach(it, v) {
			if (n < TB_REPLIES)
				want[n++] = cJSON_IsString(it) ? it->valuestring : "";
		}
		bool same = true;
		for (int i = 0; i < TB_REPLIES; i++)
			same &= strncmp(i < n ? want[i] : "", T.replies[i], TB_REPLY_LEN) == 0;
		if (!same)
			tb_set_replies(want, n);
	}
}

cJSON *tb_json_status(void)
{
	cJSON *j = cJSON_CreateObject();
	int mv = hw_battery_mv(), pct = hw_battery_pct(), t = hw_pa_temp_c10();
	cJSON_AddNumberToObject(j, "battery_mv", mv);
	cJSON_AddNumberToObject(j, "battery_pct", pct);
	cJSON_AddStringToObject(j, "gps", G.present ? (G.fix ? "fix" : "looking") : "none");
	cJSON_AddNumberToObject(j, "sats", G.sats);
#if KD_SUPREME
	cJSON_AddStringToObject(j, "gps_name", hw_gps_name());
	cJSON_AddBoolToObject(j, "southpan", hw_gps_southpan());
	// How far off its place may be, whether the radio sits still (and so gives one place), and what the motion sensor says of it (still.h)
	hw_gps_sure_t sure;
	if (G.fix && hw_gps_sure(&sure))
		cJSON_AddNumberToObject(j, "acc_m", sure.acc_dm / 10.0);
	cJSON_AddBoolToObject(j, "still", G.fix && G.still);
	static const char *const body[] = { [BODY_UNKNOWN] = "none", [BODY_STILL] = "lies still", [BODY_STIRS] = "stirs", [BODY_WALKS] = "is carried" };
	cJSON_AddStringToObject(j, "motion", body[still_body(hw_ms())]);
	cJSON_AddBoolToObject(j, "charging", hw_charging());
#endif
	if (t != INT16_MIN)
		cJSON_AddNumberToObject(j, "pa_c", t / 10.0);
	cJSON_AddBoolToObject(j, "fan", hw_fan_on());
	cJSON_AddStringToObject(j, "radio", !R.present ? "no radio" : (!S.radio_on ? "off" : (R.state == RADIO_TX ? "sending" : "listening")));
	cJSON_AddNumberToObject(j, "unread", msg_unread());
	cJSON_AddNumberToObject(j, "heard", sta_count());
	return j;
}

static char *text_of(cJSON *j)
{
	char *s = cJSON_PrintUnformatted(j);
	cJSON_Delete(j);
	return s;
}

char *tb_json_settings_text(void) { return text_of(tb_json_settings()); }

char *tb_json_put_text(const char *json)
{
	cJSON *j = cJSON_Parse(json);
	if (!j)
		return NULL;
	cJSON *errs = cJSON_CreateArray(), *out = cJSON_CreateObject();
	tb_json_apply(j, errs);
	cJSON_Delete(j);
	cJSON_AddItemToObject(out, "refused", errs);
	return text_of(out);
}

#if KD_SUPREME
// ---- What the cable asks of this board (cable.h) -----------------------------------------------------------------------
static bool host_battery;	// the tablet on the cable runs on its own battery
static void spare(void) { hw_spare_usb(host_battery && !T.usb_charge); }

const char *board_name(void) { return "T-BEAM-SUPREME"; }
const char *board_radio(void) { return TB_RADIO; }
void board_id(uint8_t out[BOARD_ID_LEN])
{
	uint64_t id = hw_chip_id();
	memcpy(out, "TBSUPR", 6);
	for (int i = 0; i < 6; i++)
		out[6 + i] = (uint8_t)(id >> (40 - 8 * i));
}
char *board_settings(void) { return tb_json_settings_text(); }
char *board_status(void) { return text_of(tb_json_status()); }
char *board_settings_put(const char *json)
{
	char *s = tb_json_put_text(json);
	spare();
	return s;
}
void board_host(bool on_battery)
{
	host_battery = on_battery;
	spare();
}
void board_say(const char *s) { tb_toast("%s", s); }
const char *board_off(void)
{
	app_off_soon();
	return hw_usb_power() ? "Press BOOT to switch it on again." : "Press PWR to switch it on again.";	// (hw_power_off)
}
bool board_set_ssid(int ssid) { tb_set_ssid(ssid); return true; }
bool board_set_freq(uint32_t hz) { return tb_set_freq(hz); }
bool board_keeps(void) { return true; }		// (this one is a tablet's radio first of all)
bool board_beacon_wx(void) { return T.beacon_wx; }
void board_set_beacon_wx(bool on)
{
	T.beacon_wx = on;
	tb_settings_save();
}
#endif
