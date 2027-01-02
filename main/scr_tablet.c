// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A tablet with Tropo Tab on it, or a Pi or a computer with Tropo Pi, on the T-Deck's USB-C socket, with this radio as its own (cable.h,
// docs/cable.md); or a tablet by Bluetooth, with no cable in (cable_ble.h): what they ask of this board, and the pages in Settings. The
// settings belong to the screens' task, so whatever reads or changes them for the cable is run there (deck_on_ui).
//
// What a T-Beam has under a name has the same one here. What only this board has goes as groups that say themselves what they are
// ("own": a heading, and rows that are a switch, a slider or a choice), so the tablet needs no page made for it
#include "app.h"
#include "cable.h"
#include "cable_ble.h"
#include "deck.h"
#include "json.h"
#include "kestrel.h"
#include "voice.h"
#include "ui/ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define JSON_NEW(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#else
#define JSON_NEW(n) malloc(n)
#endif

#define JSON_MAX 8192u

static bool tablet;			// the other end runs on a battery of its own: a tablet, not a Pi or a computer

// ---- Written -------------------------------------------------------------------------------------------------------
static void w_name(jw_t *w, const char *name) { jw_put(w, "%s\"%s\":", w->n && strchr("{[", w->b[w->n - 1]) ? "" : ",", name); }
static void w_text(jw_t *w, const char *name, const char *t)
{
	w_name(w, name);
	jw_text(w, t);
}
static void w_num(jw_t *w, const char *name, int v)
{
	w_name(w, name);
	jw_put(w, "%d", v);
}
static void w_bool(jw_t *w, const char *name, bool v)
{
	w_name(w, name);
	jw_put(w, "%s", v ? "true" : "false");
}
static void w_hz(jw_t *w, uint32_t hz) { jw_put(w, "%lu.%04lu", (unsigned long)(hz / 1000000u), (unsigned long)(hz % 1000000u / 100u)); }
static void w_sep(jw_t *w)		// before the next thing of a list
{
	if (w->n && w->b[w->n - 1] != '[')
		jw_put(w, ",");
}
static char *w_done(jw_t *w)
{
	if (!w->full)
		return w->b;
	free(w->b);
	return NULL;
}
static jw_t w_begin(void)
{
	jw_t w = { JSON_NEW(JSON_MAX), 0, JSON_MAX, false };
	w.full = !w.b;
	return w;
}

// One of the groups that say themselves what they are. first: it is to be answered before anything else, so it goes at the top of the page
static void w_group(jw_t *w, const char *head, bool first)
{
	w_sep(w);
	jw_put(w, "{");
	w_text(w, "head", head);
	if (first)
		w_bool(w, "first", true);
	w_name(w, "rows");
	jw_put(w, "[");
}
static void w_row(jw_t *w, const char *id, const char *name, const char *note, const char *kind)
{
	w_sep(w);
	jw_put(w, "{");
	w_text(w, "id", id);
	w_text(w, "name", name);
	if (note)
		w_text(w, "note", note);
	w_text(w, "kind", kind);
}
static void w_switch(jw_t *w, const char *id, const char *name, const char *note, bool v)
{
	w_row(w, id, name, note, "switch");
	w_bool(w, "value", v);
	jw_put(w, "}");
}
static void w_range(jw_t *w, const char *id, const char *name, int lo, int hi, int v)
{
	w_row(w, id, name, NULL, "range");
	w_num(w, "min", lo);
	w_num(w, "max", hi);
	w_num(w, "value", v);
	jw_put(w, "}");
}

static void w_choice(jw_t *w, const char *id, const char *name, const char *note, const char *const *names, int n, int v)
{
	w_row(w, id, name, note, "choice");
	w_name(w, "options");
	jw_put(w, "[");
	for (int i = 0; i < n; i++) {
		w_sep(w);
		jw_put(w, "[%d,", i);
		jw_text(w, names[i]);
		jw_put(w, "]");
	}
	jw_put(w, "]");
	w_num(w, "value", v);
	jw_put(w, "}");
}

static bool keeps(void) { return D.tablet == TABLET_KEEP; }

static void settings(void *arg)
{
	char b[40];
	jw_t w = w_begin();
	jw_put(&w, "{");
	w_text(&w, "board", "LilyGO T-Deck");
	w_text(&w, "radio", board_radio());
	w_text(&w, "app", APP_NAME);
	w_text(&w, "version", APP_VERSION);
	w_text(&w, "call", S.call);
	w_num(&w, "ssid", S.ssid);
	fmt_freq_mhz(b, sizeof(b), S.freq_hz);
	w_text(&w, "freq_mhz", b);
	w_name(&w, "freq_min");
	w_hz(&w, FREQ_MIN);
	w_name(&w, "freq_max");
	w_hz(&w, FREQ_MAX);
	w_text(&w, "freq_range", FREQ_RANGE_TEXT);
	w_name(&w, "freq_ranges");		// each stretch it may be set in
	jw_put(&w, "[[");
	w_hz(&w, FREQ_MIN);
	jw_put(&w, ",");
	w_hz(&w, FREQ_GAP_FROM);
	if (FREQ_GAP_TO < FREQ_MAX) {
		jw_put(&w, "],[");
		w_hz(&w, FREQ_GAP_TO);
		jw_put(&w, ",");
		w_hz(&w, FREQ_MAX);
	}
	jw_put(&w, "]]");
	w_bool(&w, "dm32", BAND_HAS_DM32);
	w_num(&w, "power_dbm", S.power_dbm);
	w_num(&w, "power_min", hw_rf_min_dbm());
	w_num(&w, "power_max", hw_rf_max_dbm());
	w_bool(&w, "radio_on", S.radio_on);
	w_num(&w, "calling", S.calling);
	w_name(&w, "callings");
	jw_put(&w, "[");
	for (int i = 0; i < CALLING_N; i++) {
		w_sep(&w);
		jw_put(&w, "{");
		w_num(&w, "id", calling_levels[i]);
		w_text(&w, "name", calling_name(calling_levels[i]));
		w_bool(&w, "dm32", BAND_HAS_DM32 && calling_levels[i] == TL_L_SHARED);
		jw_put(&w, "}");
	}
	jw_put(&w, "]");
	w_name(&w, "freq_spots");
	jw_put(&w, "[");
	for (int i = 0; i < FREQ_SPOTS; i++) {
		w_sep(&w);
		jw_put(&w, "{");
		fmt_freq_mhz(b, sizeof(b), freq_spots[i].hz);
		w_text(&w, "mhz", b);
		w_text(&w, "what", freq_spots[i].what);
		jw_put(&w, "}");
	}
	jw_put(&w, "]");
	w_num(&w, "top", S.top);
	w_name(&w, "levels");
	jw_put(&w, "[");
	for (int i = TL_LADDER_FAST; i < TL_LADDER_LEN; i++) {
		const uint8_t l = tl_ladder[i];
		w_sep(&w);
		jw_put(&w, "{");
		w_num(&w, "id", l);
		w_text(&w, "name", tl_levels[l].name);
		if (top_note(l))
			w_text(&w, "note", top_note(l));
		jw_put(&w, "}");
	}
	jw_put(&w, "]");
	w_num(&w, "beacon_min", S.beacon_min);
	w_text(&w, "beacon_text", S.beacon_text);
	w_bool(&w, "beacon_wx", kestrel_send_wx());
	w_name(&w, "trim_ppm");
	jw_put(&w, "%.2f", S.trim_cppm / 100.0);
	nav_view_t v;
	navigate_view(&v);
	w_num(&w, "track_m", v.set.log_m);
	// Its Bluetooth (cable_ble.h): what a tablet needs to pair with it, the code only while one may
	ble_view_t bt;
	cable_ble_view(&bt);
	w_name(&w, "bt");
	jw_put(&w, "{");
	w_bool(&w, "on", bt.on);
	w_bool(&w, "up", bt.up);
	w_bool(&w, "crashed", bt.crashed);
	w_bool(&w, "there", bt.there);
	w_num(&w, "paired", bt.paired);
	w_text(&w, "name", bt.name);
	w_text(&w, "addr", bt.addr);
	if (bt.code[0])
		w_text(&w, "code", bt.code);
	jw_put(&w, "}");

	w_name(&w, "own");
	jw_put(&w, "[");
	w_group(&w, "Which T-Deck it is", !D.asked);
	w_choice(&w, "deck", "Radio inside", "Its frequency starts again on that band", deck_names, DECK_N, app_deck());
	jw_put(&w, "]}");
	w_group(&w, "Its screen", false);
	w_range(&w, "brightness", "Brightness", 1, 16, S.brightness);
	w_choice(&w, "screen_off", "Screen off after", "Any key turns it on again, and so does a new message", ui_off_names, UI_OFF_N, ui_off());
	w_switch(&w, "night", "Night colors", "Red on black, and dark maps", S.night);
	w_switch(&w, "kb_light", "Keyboard light", NULL, S.kb_light != 0);
	jw_put(&w, "]}");
	w_group(&w, "When a message comes", false);
	w_switch(&w, "beep", "Beep", NULL, S.beep_msg);
	w_range(&w, "volume", "Volume of voice memos", 1, VOICE_VOL_MAX, VOICE.volume);
	w_switch(&w, "keep", "Keep what comes for here", "Up to 40 messages and files, while no tablet is connected", keeps());
	jw_put(&w, "]}");
	w_group(&w, "Bluetooth", false);
	w_switch(&w, "bt_on", "Bluetooth for a tablet", "It connects without the cable, once the two are paired", bt.on);
	jw_put(&w, "]}]}");
	*(char **)arg = w_done(&w);
}

static void w_now(jw_t *w, const char *name, const char *t)	// a line for the tablet's page as it is: what, and how it is
{
	w_sep(w);
	jw_put(w, "[");
	jw_text(w, name);
	jw_put(w, ",");
	jw_text(w, t);
	jw_put(w, "]");
}

static void state(void *arg)
{
	jw_t w = w_begin();
	jw_put(&w, "{");
	if (hw_battery_pct() >= 0) {		// (with its battery switched off there is nothing to say of it)
		w_num(&w, "battery_mv", hw_battery_mv());
		w_num(&w, "battery_pct", hw_battery_pct());
	}
	w_text(&w, "gps", !G.present ? "none" : G.fix ? "fix" : "looking");
	w_num(&w, "sats", G.sats);
	w_text(&w, "radio", !R.present ? "no radio" : !S.radio_on ? "off" : R.state == RADIO_TX ? "sending" : R.state == RADIO_RX ? "receiving" : "listening");
	w_num(&w, "unread", msg_unread());
	w_num(&w, "heard", sta_count());
	w_name(&w, "own");
	jw_put(&w, "[");
	if (!D.asked)
		w_now(&w, "Which T-Deck", "Not chosen yet");
	else if (app_bench())
		w_now(&w, "On 70 cm", "To be tried there only, at -9 dBm");
	w_now(&w, "Its map", map_ready() ? map_info() : map_missing());
	jw_put(&w, "]}");
	*(char **)arg = w_done(&w);
}

// ---- Read ----------------------------------------------------------------------------------------------------------
typedef struct {
	const char *in;
	char *out;			// what was refused, as JSON
} put_t;
typedef struct {
	js_t j;
	jw_t no;
	bool common, radio, other;	// something was changed; and where: what has to be saved and told
} chg_t;

static void refuse(chg_t *c, const char *field, const char *why)
{
	w_sep(&c->no);
	jw_put(&c->no, "{");
	w_text(&c->no, "field", field);
	w_text(&c->no, "why", why);
	jw_put(&c->no, "}");
}

// A whole number that is there, isn't what it is now and is one it can be: true, and in v. One that it can't be is refused
static bool r_num(chg_t *c, const char *name, int lo, int hi, int now, int *v)
{
	int64_t x;
	const js_t j = js_get(c->j, name);
	if (!j.n)
		return false;
	if (!js_whole(j, lo, hi, &x)) {
		char b[64];
		snprintf(b, sizeof(b), "%s has to be %d to %d", name, lo, hi);
		refuse(c, name, b);
		return false;
	}
	*v = (int)x;
	return *v != now;
}

static bool r_bool(chg_t *c, const char *name, bool now, bool *v)
{
	const js_t j = js_get(c->j, name);
	if (!j.n || (*j.p != 't' && *j.p != 'f'))
		return false;
	*v = js_true(j);
	return *v != now;
}

static bool clean_call(const char *t, char call[8])	// a callsign as it is kept; what comes after a - is the SSID, which is a setting of its own
{
	int n = 0;
	for (; *t && *t != '-'; t++) {
		const char k = *t >= 'a' && *t <= 'z' ? (char)(*t - 32) : *t;
		if (k == ' ')
			continue;
		if (n == 6 || !((k >= 'A' && k <= 'Z') || (k >= '0' && k <= '9')))
			return false;
		call[n++] = k;
	}
	call[n] = 0;
	return n >= 3;
}

static void clean_words(const char *t, char *o, int max)	// for the air: what APRS has for itself, and what isn't a plain letter, left out
{
	int n = 0;
	for (; *t && n < max; t++)
		if (*t >= 0x20 && *t < 0x7F && *t != '|' && *t != '~' && *t != '{' && (n || *t != ' '))
			o[n++] = *t;
	while (n && o[n - 1] == ' ')
		n--;
	o[n] = 0;
}

static void change_radio(chg_t *c)
{
	char b[96], t[96];
	int v;
	bool on;
	double d;
	js_t j = js_get(c->j, "call");
	if (j.n) {
		if (!js_text(j, b, sizeof(b)) || !clean_call(b, t)) {
			refuse(c, "call", "A callsign is 3 to 6 letters and digits");
		} else if (strcmp(t, S.call) != 0) {
			snprintf(S.call, sizeof(S.call), "%.7s", t);
			c->common = c->radio = true;
		}
	}
	if (r_num(c, "ssid", 0, 15, S.ssid, &v)) {
		S.ssid = (uint8_t)v;
		c->common = c->radio = true;
	}
	j = js_get(c->j, "freq_mhz");
	if (j.n) {			// "865.000", or the number
		d = 0;
		if (js_text(j, b, sizeof(b)))
			d = strtod(b, NULL);
		else
			js_number(j, &d);
		const uint32_t hz = d > 0 && d < 4000 ? (uint32_t)lround(d * 1e6) : 0;
		if (!freq_ok(hz)) {
			snprintf(b, sizeof(b), "The frequency has to be %s", FREQ_RANGE_TEXT);
			refuse(c, "freq_mhz", b);
		} else if (hz != S.freq_hz) {
			S.freq_hz = hz;
			c->common = c->radio = true;
		}
	}
	if (r_num(c, "power_dbm", hw_rf_min_dbm(), hw_rf_max_dbm(), S.power_dbm, &v)) {
		S.power_dbm = (int8_t)v;
		c->common = c->radio = true;
	}
	if (r_bool(c, "radio_on", S.radio_on, &on)) {
		S.radio_on = on;
		c->common = true;
	}
	if (r_num(c, "calling", 0, 255, S.calling, &v)) {
		if (calling_levels[calling_index((uint8_t)v)] != v) {
			refuse(c, "calling", "Not a calling level");
		} else {
			S.calling = (uint8_t)v;
			c->common = c->radio = true;
		}
	}
	if (r_num(c, "top", 0, 255, S.top, &v)) {
		bool one = false;
		for (int i = TL_LADDER_FAST; i < TL_LADDER_LEN; i++)
			one |= tl_ladder[i] == v;
		if (!one) {
			refuse(c, "top", "Not a level");
		} else {
			S.top = (uint8_t)v;
			c->common = c->radio = true;
		}
	}
	if (r_num(c, "beacon_min", 0, 255, S.beacon_min, &v)) {
		if (v != 2 && v != 5 && v != 10 && v != 30 && v != 0) {
			refuse(c, "beacon_min", "The beacon is off, or every 2, 5, 10 or 30 minutes");
		} else {
			S.beacon_min = (uint8_t)v;
			c->common = true;
		}
	}
	if (js_text(js_get(c->j, "beacon_text"), b, sizeof(b))) {
		clean_words(b, t, (int)sizeof(S.beacon_text) - 1);
		if (strcmp(t, S.beacon_text) != 0) {
			snprintf(S.beacon_text, sizeof(S.beacon_text), "%.35s", t);
			c->common = true;
		}
	}
	if (js_number(js_get(c->j, "trim_ppm"), &d)) {
		v = d < -20 ? -2000 : d > 20 ? 2000 : (int)lround(d * 100.0);
		if (v != S.trim_cppm) {
			S.trim_cppm = (int16_t)v;
			c->common = c->radio = true;
		}
	}
}

static void change_own(chg_t *c)
{
	int v;
	bool on;
	if (r_num(c, "brightness", 1, 16, S.brightness, &v)) {
		S.brightness = (uint8_t)v;
		hw_backlight(S.brightness);
		ui_wake();			// (they are for the eye: it is on to show them)
		c->common = true;
	}
	if (r_num(c, "screen_off", 0, UI_OFF_N - 1, ui_off(), &v)) {
		ui_set_off(v);
		ui_wake();
		c->other = true;
	}
	if (r_bool(c, "night", S.night, &on)) {
		S.night = on;
		gfx_theme(S.night);
		ui_wake();
		c->common = true;
	}
	if (r_bool(c, "kb_light", S.kb_light != 0, &on)) {
		S.kb_light = on ? 127 : 0;
		hw_kb_light(S.kb_light);
		ui_wake();
		c->common = true;
	}
	if (r_bool(c, "beep", S.beep_msg, &on)) {
		S.beep_msg = on;
		c->common = true;
	}
	if (r_num(c, "volume", 1, VOICE_VOL_MAX, VOICE.volume, &v)) {
		VOICE.volume = (uint8_t)v;
		voice_save();
		c->other = true;
	}
	if (r_bool(c, "keep", keeps(), &on)) {
		D.tablet = on ? TABLET_KEEP : TABLET_DONT;
		deck_save();
		c->other = true;
	}
	if (r_bool(c, "beacon_wx", kestrel_send_wx(), &on)) {
		kestrel_set_send_wx(on);
		c->other = true;
	}
	nav_view_t view;
	navigate_view(&view);
	if (r_num(c, "track_m", NAV_LOG_M_MIN, NAV_LOG_M_MAX, view.set.log_m, &v)) {
		view.set.log_m = (uint8_t)(v / (int)NAV_LOG_M_STEP * (int)NAV_LOG_M_STEP);
		app_lock();
		navigate_set_settings(&view.set);
		app_unlock();
		c->other = true;
	}
}

// Its Bluetooth isn't one of the settings that are saved here: it keeps that itself, and turning it on takes a moment
static void change_bt(chg_t *c)
{
	ble_view_t v;
	const js_t on = js_get(c->j, "bt_on"), pair = js_get(c->j, "bt_pair");
	cable_ble_view(&v);
	if (on.n && (*on.p == 't' || *on.p == 'f') && (js_true(on) != v.on || (js_true(on) && v.crashed))) {
		cable_ble_set(js_true(on));
		c->other = true;
	}
	if (pair.n && (*pair.p == 't' || *pair.p == 'f')) {	// a tablet may pair: the code is in "bt" then
		if (js_true(pair))
			cable_ble_set(true);
		cable_ble_open(js_true(pair));
	}
}

static void put(void *arg)
{
	put_t *p = arg;
	chg_t c = { .j = js_open(p->in, strlen(p->in)) };
	int v;
	if (!c.j.n || *c.j.p != '{')
		return;
	c.no = w_begin();
	jw_put(&c.no, "{\"refused\":[");
	// Which T-Deck it is goes first: it takes the frequency to its own band, and one that comes with it is of that band then. (Saying
	// what it is already counts too: it has been said then)
	if (r_num(&c, "deck", 0, DECK_N - 1, -1, &v)) {
		c.other = v != app_deck() || !D.asked;
		app_set_deck(v);
	}
	app_lock();
	change_radio(&c);
	app_unlock();
	change_own(&c);
	change_bt(&c);
	if (c.common)
		settings_save();
	if (c.radio) {
		radio_reconfigure();
		app_wx_sources();	// (the weather of "your own stations" goes by the callsign)
	}
	if (c.common || c.other) {
		ui_dirty();
		ui_toast(tablet || !cable_there_by(CABLE_USB) ? "Set from the tablet" : "Set over USB");
	}
	jw_put(&c.no, "]}");
	p->out = w_done(&c.no);
}

// ---- What the cable asks (cable.h), on its own task --------------------------------------------------------------------
const char *board_name(void) { return "T-DECK"; }
const char *board_radio(void) { return S.band == BAND_433 ? "SX1262, 433 MHz" : "SX1262, 865 MHz"; }
void board_id(uint8_t id[BOARD_ID_LEN])
{
	const uint64_t n = hw_chip_id();
	memcpy(id, "T-DECK", 6);
	for (int i = 0; i < 6; i++)
		id[6 + i] = (uint8_t)(n >> (40 - 8 * i));
}
char *board_settings(void)
{
	char *t = NULL;
	deck_on_ui(settings, &t);
	return t;
}
char *board_status(void)
{
	char *t = NULL;
	deck_on_ui(state, &t);
	return t;
}
char *board_settings_put(const char *json)
{
	put_t p = { json, NULL };
	deck_on_ui(put, &p);
	return p.out;
}
void board_host(bool on_battery) { tablet = on_battery; }	// (nothing here can stop the charger: it charges from a tablet too)
void board_say(const char *s) { ui_toast("%s", s); }
const char *board_off(void)
{
	app_off_soon();
	return "Press the trackball to switch it on again.";
}
static bool put_one(const char *json)
{
	char *t = board_settings_put(json);
	const bool done = t != NULL;
	free(t);
	return done;
}
bool board_set_ssid(int ssid)
{
	char b[24];
	snprintf(b, sizeof(b), "{\"ssid\":%d}", ssid);
	return put_one(b);
}
bool board_set_freq(uint32_t hz)
{
	char b[40];
	if (!freq_ok(hz))
		return false;
	snprintf(b, sizeof(b), "{\"freq_mhz\":%lu.%06lu}", (unsigned long)(hz / 1000000u), (unsigned long)(hz % 1000000u));
	return put_one(b);
}
bool board_beacon_wx(void) { return kestrel_send_wx(); }
void board_set_beacon_wx(bool on) { (void)put_one(on ? "{\"beacon_wx\":true}" : "{\"beacon_wx\":false}"); }
bool board_keeps(void) { return keeps(); }

// ---- Behind the screens, and the pages -----------------------------------------------------------------------------------
static screen_t pair;			// the page with the code
static bool pairing;			// ... has let a tablet pair: that ends with it

void tablet_poll(void)
{
	static int was;
	const int now = (cable_there_by(CABLE_USB) ? 1 : 0) | (cable_there_by(CABLE_BLE) ? 2 : 0), came = now & ~was;
	if (pairing && !ui_is_open(&pair)) {
		pairing = false;
		cable_ble_open(false);
	}
	if (pairing) {
		ble_view_t v;
		cable_ble_view(&v);
		if (v.open)
			ui_hold();	// the code has to be read from the screen
	}
	if (now == was)
		return;
	was = now;
	app_wx_sources();		// its Kestrel's readings come with what it asks
	if (came) {
		ui_toast(came & 2 ? "Tablet connected by Bluetooth" : "Connected over USB");
		if (D.tablet == TABLET_NONE) {		// the first: from now on what comes is kept for it
			D.tablet = TABLET_KEEP;
			deck_save();
		}
	}
	ui_dirty();
}

void tablet_line(char *b, size_t n)
{
	const int k = cable_held();
	if (cable_there())
		snprintf(b, n, "%s", cable_there_by(CABLE_USB) ? "on USB" : "by Bluetooth");
	else if (k)
		snprintf(b, n, k == 1 ? "%d waits for it" : "%d wait for it", k);
	else
		snprintf(b, n, "not connected");
}

// ---- To pair a tablet: the code, for two minutes, and again for a press
static void pair_draw(screen_t *s)
{
	(void)s;
	ble_view_t v;
	const int m = LCD_W / 2;
	int y = UI_BAR + 10;
	cable_ble_view(&v);
	if (v.there) {
		g_text_c(&F12, m, y + 40, "Connected", th.ok);
		g_text_c(&F8, m, y + 76, "From now on it connects by itself.", th.fg);
	} else if (!v.on || v.crashed || v.failed) {
		g_wrap(&F8, 10, y, LCD_W - 20, 5, !v.on ? "Bluetooth is off." : v.crashed ? "Bluetooth is left off: the T-Deck crashed twice in a row with it on." :
		       "Bluetooth didn't start. Switch the T-Deck off and on, then try again.", th.fg);
	} else if (!v.up) {
		g_text_c(&F8, m, y + 50, "Bluetooth is starting", th.dim);
	} else if (!v.open) {
		g_text_c(&F8, m, y + 50, "The code has run out", th.fg);
	} else {
		y += 16 * g_wrap(&F8, 10, y, LCD_W - 20, 4, "On the tablet: More > Radio by Bluetooth. Tap Search, then type this code:", th.fg);
		char b[16];
		snprintf(b, sizeof(b), "%.3s %.3s", v.code, v.code + 3);
		g_text_c(&F16, m, y + 18, b, th.acc);
		g_text_c(&F8, m, y + 62, v.name, th.fg);
		g_printf(&F6, 10, UI_END - 18, th.dim, "%u:%02u left", v.left_s / 60u, v.left_s % 60u);
	}
}
static void pair_begin(void)
{
	pairing = true;
	cable_ble_set(true);
	cable_ble_open(true);
	ui_dirty();
}
// What OK does on it, or NULL: nothing, while there is a code on it or about to be one
static const char *pair_ok(void)
{
	ble_view_t v;
	cable_ble_view(&v);
	return v.there ? "Done" : !v.on ? "Turn on" : v.crashed ? "Try it again" : v.up && !v.open ? "New code" : NULL;
}
static bool pair_key(screen_t *s, int k)
{
	(void)s;
	const char *what = pair_ok();
	if (k != K_OK || !what)
		return k == K_OK;
	if (!strcmp(what, "Done"))
		ui_pop();
	else
		pair_begin();
	return true;
}
static int pair_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	a[0] = (ui_act_t){ K_OK, pair_ok(), NULL };
	return a[0].label ? 1 : 0;
}
static void pair_tick(screen_t *s) { (void)s; ui_dirty(); }
static void pair_open(void)
{
	memset(&pair, 0, sizeof(pair));
	pair.title = "Pair a tablet";
	pair.draw = pair_draw;
	pair.key = pair_key;
	pair.acts = pair_acts;
	pair.tick = pair_tick;
	ui_push(&pair);
	pair_begin();
}

// ---- How things stand with it
static list_t tabl;
enum { TB_USB, TB_BT, TB_PAIR, TB_FORGET, TB_KEEP, TB_WAIT, TB_HOW, TB_N };
static int tb_count(void *c) { (void)c; return TB_N; }
static void tb_row(void *c, int i, row_t *r)
{
	(void)c;
	static const char *const n[TB_N] = { "USB cable", "Bluetooth", "Pair a tablet", "Forget the tablets", "Keep what comes for it", "Waiting for it",
					     "How it works" };
	ble_view_t v;
	cable_ble_view(&v);
	snprintf(r->label, sizeof(r->label), "%s", n[i]);
	switch (i) {
	case TB_USB:
		snprintf(r->value, sizeof(r->value), "%s", !cable_there_by(CABLE_USB) ? "nothing on it" : tablet ? "a tablet is on it" : "a Pi is on it");
		r->flags = ROW_DIM;
		break;
	case TB_BT:
		snprintf(r->value, sizeof(r->value), "%s", !v.on ? "Off" : v.there ? "connected" : v.crashed ? "left off: crashed" : v.failed ? "didn't start" :
			 !v.up ? "starting" : "On");
		break;
	case TB_FORGET:
		if (v.paired)
			snprintf(r->value, sizeof(r->value), "%u", v.paired);
		else
			r->flags = ROW_DIM;
		break;
	case TB_KEEP: snprintf(r->value, sizeof(r->value), "%s", keeps() ? "On" : "Off"); break;
	case TB_WAIT:
		snprintf(r->value, sizeof(r->value), "%d", cable_held());
		r->flags = ROW_DIM;
		break;
	default: break;
	}
}
static void forget(void *c)
{
	(void)c;
	cable_ble_forget();
	ui_toast("Each has to pair again");
}
static void tb_act(void *c, int i)
{
	(void)c;
	ble_view_t v;
	cable_ble_view(&v);
	if (i == TB_BT) {
		const bool on = !v.on || v.crashed;
		cable_ble_set(on);
		if (on && !v.paired)
			ui_toast("On. Now pair the tablet, once");
	} else if (i == TB_PAIR) {
		pair_open();
	} else if (i == TB_FORGET && v.paired) {
		ui_confirm("Forget every tablet? Each has to pair again to connect by Bluetooth.", "Forget", forget, NULL);
	} else if (i == TB_KEEP) {
		D.tablet = keeps() ? TABLET_DONT : TABLET_KEEP;
		deck_save();
		ui_toast(keeps() ? "Up to 40 are kept while it's away" : "Nothing is kept while it's away");
	} else if (i == TB_HOW) {
		ui_info("Tablet or Pi", "A tablet with Tropo Tab can have this T-Deck as its radio, on a cable or by Bluetooth: messages and files, APRS, mail, packet "
			"radio, the GPS and the track, and these settings. A Pi with Tropo Pi can too, on a cable. All of it goes on working here as well.\n\n"
			"By Bluetooth: Pair a tablet shows a code. Type it on the tablet, under More > Radio by Bluetooth. That is done once: from then on it "
			"connects by itself when it is near, up to about ten metres.\n\n"
			"On a cable: from the T-Deck's USB-C socket to the tablet. It has to be a cable for data, not only for charging. The T-Deck's battery "
			"charges from the tablet then, and nothing here can stop that. To spare the tablet, charge the T-Deck first.\n\n"
			"What comes for it while it is away waits here, up to 40 messages and files, until it is back or the T-Deck is switched off.");
	}
}
static void tb_tick(screen_t *s) { (void)s; ui_dirty(); }
static const char *tb_verb(void *c, int i)
{
	(void)c;
	ble_view_t v;
	cable_ble_view(&v);
	switch (i) {
	case TB_BT: return v.on && !v.crashed ? UI_TURN_OFF : UI_TURN_ON;
	case TB_FORGET: return v.paired ? "Forget" : NULL;
	case TB_KEEP: return keeps() ? UI_TURN_OFF : UI_TURN_ON;
	case TB_PAIR: case TB_HOW: return UI_OPEN;
	default: return NULL;
	}
}
void scr_tablet_open(void)
{
	list_init(&tabl, "Tablet or Pi", tb_count, tb_row, tb_act, NULL);
	tabl.verb = tb_verb;
	tabl.s.tick = tb_tick;
	list_open(&tabl);
}
