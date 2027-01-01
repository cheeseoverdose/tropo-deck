// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A tablet with Tropo Tab on it, or a Pi or a computer with Tropo Pi, on the socket the board is flashed by, with this radio
// as its own (../cable.h, docs/cable.md): what the cable asks of this board, and the page in Settings. The settings belong to
// the screens' task, so whatever reads or changes them for the cable is run there (p4_on_ui).
//
// What the T-Beam has under a name has the same one here. What only this board has goes as groups that say themselves what
// they are ("own": a heading, and rows that are a switch, a slider or a choice), so the tablet needs no page made for it
#include "p4app.h"
#include "json.h"
#include "../cable.h"
#include "../kestrel.h"
#include "../voice.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JSON_MAX 10240u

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
static void w_mhz(jw_t *w, const char *name, uint32_t hz)
{
	w_name(w, name);
	jw_put(w, "%lu.%04lu", (unsigned long)(hz / 1000000u), (unsigned long)(hz % 1000000u / 100u));
}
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
	jw_t w = { malloc(JSON_MAX), 0, JSON_MAX, false };
	w.full = !w.b;
	return w;
}

// One of the groups that say themselves what they are
static void w_group(jw_t *w, const char *head)
{
	w_sep(w);
	jw_put(w, "{");
	w_text(w, "head", head);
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
// option(i): what the i-th choice is called, and its number; NULL: there are no more
static void w_choice(jw_t *w, const char *id, const char *name, const char *note, const char *(*option)(int i, int *v), int v)
{
	const char *t;
	int k;
	w_row(w, id, name, note, "choice");
	w_name(w, "options");
	jw_put(w, "[");
	for (int i = 0; (t = option(i, &k)); i++) {
		w_sep(w);
		jw_put(w, "[%d,", k);
		jw_text(w, t);
		jw_put(w, "]");
	}
	jw_put(w, "]");
	w_num(w, "value", v);
	jw_put(w, "}");
}

static void settings(void *arg)
{
	char b[40];
	jw_t w = w_begin();
	jw_put(&w, "{");
	w_text(&w, "board", "LilyGO T-Display P4");
	w_text(&w, "app", APP_NAME);
	w_text(&w, "version", APP_VERSION);
	w_text(&w, "call", S.call);
	w_num(&w, "ssid", S.ssid);
	fmt_freq_mhz(b, sizeof(b), S.freq_hz);
	w_text(&w, "freq_mhz", b);
	w_mhz(&w, "freq_min", FREQ_MIN);
	w_mhz(&w, "freq_max", FREQ_MAX);
	w_text(&w, "freq_range", FREQ_RANGE_TEXT);
	w_name(&w, "freq_ranges");
	jw_put(&w, "[[%lu,%lu]]", (unsigned long)(FREQ_MIN / 1000000u), (unsigned long)(FREQ_MAX / 1000000u));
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
		w_bool(&w, "dm32", calling_levels[i] == TL_L_SHARED);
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
	here(&v);
	w_num(&w, "track_m", v.set.log_m);

	w_name(&w, "own");
	jw_put(&w, "[");
	w_group(&w, "Its screen");
	w_range(&w, "brightness", "Brightness", 1, 16, S.brightness);
	w_switch(&w, "night", "Night colors", "Red on black", S.night);
	w_choice(&w, "sleep_s", "Turn off after", NULL, p4_sleep_option, P4.sleep_s);
	w_choice(&w, "turns", "The screen turns", NULL, p4_turns_option, P4.turns);
	jw_put(&w, "]}");
	w_group(&w, "When a message comes");
	w_switch(&w, "beep", "Beep", NULL, S.beep_msg);
	w_switch(&w, "buzz", "Buzz", NULL, P4.buzz);
	w_range(&w, "volume", "Volume", 1, VOICE_VOL_MAX, VOICE.volume);
	w_switch(&w, "keep", "Keep what comes for here", "Up to 40 messages and files, while nothing is on its cable", board_keeps());
	jw_put(&w, "]}");
	w_group(&w, "Its battery");
	w_choice(&w, "saver", "Battery saver", "Half the light, and the screen off after 30 seconds", p4_saver_option, P4.saver);
	w_switch(&w, "gps_stays", "GPS on with the screen off", "Even when nothing needs it", P4.gps_stays);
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
	static uint32_t counted;
	sd_info_t card;
	char b[80];
	jw_t w = w_begin();
	jw_put(&w, "{");
	if (hw_battery_pct() >= 0) {
		w_num(&w, "battery_mv", hw_battery_mv());
		w_num(&w, "battery_pct", hw_battery_pct());
		w_bool(&w, "charging", hw_battery_ma() > 20);
	}
	w_text(&w, "gps", !G.present ? "none" : G.fix ? "fix" : "looking");
	w_num(&w, "sats", G.sats);
	w_text(&w, "radio", !R.present ? "no radio" : !S.radio_on ? "off" : radio_parked() ? "held off for the DM-32UV on its other socket" :
	       R.state == RADIO_TX ? "sending" : R.state == RADIO_RX ? "receiving" : "listening");
	w_num(&w, "unread", msg_unread());
	w_num(&w, "heard", sta_count());
	w_name(&w, "own");
	jw_put(&w, "[");
	w_now(&w, "Antenna", P4.ext_antenna ? "On its MMCX1 socket" : "The one inside the case");
	// (what is free on it is counted by reading a whole table off the card: every ten minutes, not each time this is asked for)
	const bool count = !counted || hw_ms() - counted > 600000u;
	hw_sd_info(&card, count);
	if (count)
		counted = ms_mark(hw_ms());
	card_line(b, sizeof(b), &card);
	w_now(&w, "Its card", b);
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
	bool any, common, radio, own, voice;	// something was changed; and where: what has to be saved and told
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

// One of the choices of a setting that has them
static bool r_choice(chg_t *c, const char *name, const char *(*option)(int i, int *v), int now, int *v)
{
	int64_t x;
	int k;
	const js_t j = js_get(c->j, name);
	if (!j.n)
		return false;
	if (js_whole(j, INT32_MIN, INT32_MAX, &x))
		for (int i = 0; option(i, &k); i++)
			if (k == (int)x) {
				*v = k;
				return k != now;
			}
	refuse(c, name, "Not one of the choices there are");
	return false;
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
	char b[64], t[64];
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
	if (j.n) {			// "432.65", or the number
		d = 0;
		if (js_text(j, b, sizeof(b)))
			d = strtod(b, NULL);
		else
			js_number(j, &d);
		const uint32_t hz = d > 0 && d < 4000 ? (uint32_t)lround(d * 1e6) : 0;
		if (!freq_ok(hz)) {
			refuse(c, "freq_mhz", "The frequency has to be " FREQ_RANGE_TEXT);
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
		hw_backlight(p4_backlight_level());
		c->common = true;
	}
	if (r_bool(c, "night", S.night, &on)) {
		S.night = on;
		d_theme(S.night);
		c->common = true;
	}
	if (r_choice(c, "sleep_s", p4_sleep_option, P4.sleep_s, &v)) {
		P4.sleep_s = (uint16_t)v;
		ui_sleep_after(p4_sleep_s());
		c->own = true;
	}
	if (r_choice(c, "turns", p4_turns_option, P4.turns, &v)) {
		P4.turns = (uint8_t)v;
		c->own = true;
	}
	if (r_bool(c, "beep", S.beep_msg, &on)) {
		S.beep_msg = on;
		c->common = true;
	}
	if (r_bool(c, "buzz", P4.buzz, &on)) {
		P4.buzz = on;
		c->own = true;
	}
	if (r_num(c, "volume", 1, VOICE_VOL_MAX, VOICE.volume, &v)) {
		VOICE.volume = (uint8_t)v;
		c->voice = true;
	}
	if (r_bool(c, "keep", board_keeps(), &on)) {
		P4.tablet = on ? TABLET_KEEP : TABLET_DONT;
		c->own = true;
	}
	if (r_choice(c, "saver", p4_saver_option, P4.saver, &v)) {
		P4.saver = (uint8_t)v;
		c->own = true;
	}
	if (r_bool(c, "gps_stays", P4.gps_stays, &on)) {
		P4.gps_stays = on;
		c->own = true;
	}
}

static void put(void *arg)
{
	put_t *p = arg;
	chg_t c = { .j = js_open(p->in, strlen(p->in)) };
	int v;
	bool on, more = false;
	if (!c.j.n || *c.j.p != '{')
		return;
	c.no = w_begin();
	jw_put(&c.no, "{\"refused\":[");
	app_lock();
	change_radio(&c);
	app_unlock();
	change_own(&c);
	if (r_bool(&c, "beacon_wx", kestrel_send_wx(), &on)) {
		kestrel_set_send_wx(on);
		more = true;
	}
	nav_view_t view;
	here(&view);
	if (r_num(&c, "track_m", NAV_LOG_M_MIN, NAV_LOG_M_MAX, view.set.log_m, &v)) {
		view.set.log_m = (uint8_t)(v / (int)NAV_LOG_M_STEP * (int)NAV_LOG_M_STEP);
		app_lock();
		navigate_set_settings(&view.set);
		app_unlock();
		more = true;
	}
	if (c.common)
		settings_save();
	if (c.radio) {
		radio_reconfigure();
		app_wx_sources();	// (the weather of "your own stations" goes by the callsign)
	}
	if (c.own)
		p4_save();
	if (c.voice)
		voice_save();
	if (c.common || c.own || c.voice || more) {
		ui_dirty();
		if (!ui_asleep())
			ui_toast(tablet ? "Set from the tablet" : "Set over USB");
	}
	jw_put(&c.no, "]}");
	p->out = w_done(&c.no);
}

// ---- What the cable asks (../cable.h), on its own task -----------------------------------------------------------------
const char *board_name(void) { return "T-DISPLAY-P4"; }
const char *board_radio(void) { return "SX1262, 433 MHz"; }
const char *board_off(void)
{
	radio_sleep();			// (its own task has a second for it)
	app_off_soon();
	return "Press Reset, the lowest of the four buttons on its side, to switch it on again.";	// (hw_power_off)
}
void board_id(uint8_t id[BOARD_ID_LEN])
{
	const uint64_t n = hw_chip_id();
	memcpy(id, "TDISP4", 6);
	for (int i = 0; i < 6; i++)
		id[6 + i] = (uint8_t)(n >> (40 - 8 * i));
}
char *board_settings(void)
{
	char *t = NULL;
	p4_on_ui(settings, &t);
	return t;
}
char *board_status(void)
{
	char *t = NULL;
	p4_on_ui(state, &t);
	return t;
}
char *board_settings_put(const char *json)
{
	put_t p = { json, NULL };
	p4_on_ui(put, &p);
	return p.out;
}
void board_host(bool on_battery) { tablet = on_battery; }	// (the charger has no line that would stop it: it charges from a tablet too)
bool board_set_ssid(int ssid)
{
	char b[24], *t;
	snprintf(b, sizeof(b), "{\"ssid\":%d}", ssid);
	t = board_settings_put(b);
	free(t);
	return t != NULL;
}
bool board_set_freq(uint32_t hz)
{
	char b[40];
	if (!freq_ok(hz))
		return false;
	snprintf(b, sizeof(b), "{\"freq_mhz\":%lu.%06lu}", (unsigned long)(hz / 1000000u), (unsigned long)(hz % 1000000u));
	char *t = board_settings_put(b);
	free(t);
	return t != NULL;
}
bool board_beacon_wx(void) { return kestrel_send_wx(); }
void board_set_beacon_wx(bool on) { free(board_settings_put(on ? "{\"beacon_wx\":true}" : "{\"beacon_wx\":false}")); }
bool board_keeps(void) { return P4.tablet == TABLET_KEEP; }

// ---- Behind the screens, and the page ------------------------------------------------------------------------------------
void tablet_poll(void)
{
	static bool was;
	const bool on = cable_there();
	if (on == was)
		return;
	was = on;
	app_wx_sources();		// its Kestrel's readings come down the cable
	if (on) {
		ui_toast("Connected over USB");
		if (P4.tablet == TABLET_NONE) {		// the first: from now on what comes is kept for it
			P4.tablet = TABLET_KEEP;
			p4_save();
		}
	}
	ui_dirty();
}

void tablet_line(char *b, size_t n)
{
	const int k = cable_held();
	if (cable_there())
		snprintf(b, n, tablet ? "A tablet is on it" : "A Pi or a computer is on it");
	else if (k)
		snprintf(b, n, k == 1 ? "%d message waits for it" : "%d messages wait for it", k);
	else
		snprintf(b, n, P4.tablet == TABLET_NONE ? "For Tropo Tab, or Tropo Pi" : "Nothing is on it");
}

static scr_t tab;
enum { T_KEEP = 1 };

static void tab_draw(scr_t *s)
{
	(void)s;
	char b[48];
	const bool on = cable_there();
	const int k = cable_held();
	tablet_line(b, sizeof(b));
	ui_card();
	ui_row(0, 0, &(row_t){ .icon = IC_USB, .color = on ? 0 : th.dim, .label = on ? "Connected" : "Not connected",
			       .sub = on || k ? b : "To a tablet with Tropo Tab, or a Pi", .flags = R_STILL });
	ui_row(T_KEEP, 0, &(row_t){ .icon = IC_MESSAGE, .label = "Keep what comes for it", .sub = "Up to 40, while it's away",
				    .flags = (uint16_t)(R_SWITCH | (board_keeps() ? R_ON : 0)) });
	ui_card_end();
	ui_note("With this P4 on its cable, Tropo Tab has it as its radio: messages and files, APRS, the GPS and the track, and these "
		"settings. All of it goes on working here too.");
	ui_head("How to plug it in");
	ui_note("Into the USB-C socket farther from the headphone socket, which is the one the P4 is flashed by. The cable has to be one for "
		"data, not only for charging.");
	ui_note("The P4 charges from the tablet, and there is no way to stop that from here. With its battery switch off it doesn't charge: it "
		"runs from the tablet alone, and stops when the cable comes out.");
}

static void tab_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == T_KEEP) {
		P4.tablet = board_keeps() ? TABLET_DONT : TABLET_KEEP;
		p4_save();
	}
}

static void tab_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 1000u) {
		t = hw_ms();
		ui_dirty();
	}
}

void scr_tablet_open(void)
{
	tab = (scr_t){ .title = "Tablet", .draw = tab_draw, .tap = tab_tap, .tick = tab_tick };
	ui_push(&tab);
}
