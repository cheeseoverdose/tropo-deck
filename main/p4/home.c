// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The Home tab, the bar at the top, this board's own settings, and what goes on behind whatever screen is up: a
// message that comes, the clock chip, the compass
#include "p4app.h"
#include "../chat.h"
#include "deep.h"
#include "held.h"
#include "wifi.h"
#include "compass.h"
#include "../cable.h"
#include "../companion.h"
#include "../kestrel.h"
#include "../voice.h"
#include "../wspr_svc.h"
#include "../cw.h"
#include "../web.h"
#include "../dm32.h"
#include "navigate/nav_geo.h"
#include "navigate/nav_nz.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- This board's settings ----------------------------------------------------------------------------------------
p4_cfg_t P4;
#define P4_VERSION 4

void p4_load(void)
{
	memset(&P4, 0, sizeof(P4));
	if (hw_kv_get("p4", &P4, sizeof(P4)) && P4.version == P4_VERSION)
		return;
	static const size_t was[3] = { offsetof(p4_cfg_t, saver), offsetof(p4_cfg_t, turns), offsetof(p4_cfg_t, tablet) };
	for (unsigned v = 3; v >= 1; v--) {	// saved before there was more of it
		memset(&P4, 0, sizeof(P4));
		if (hw_kv_get("p4", &P4, was[v - 1]) && P4.version == v) {
			P4.version = P4_VERSION;
			return;
		}
	}
	memset(&P4, 0, sizeof(P4));
	P4.version = P4_VERSION;
	P4.sleep_s = 120;
	P4.buzz = 1;
	P4.tone_hz = 650;
	P4.tone_vol = 6;
	P4.map_show = MAPS_STATIONS | MAPS_WAYPOINTS | MAPS_TRACK;
}

void p4_save(void) { hw_kv_set("p4", &P4, sizeof(P4)); }
uint8_t p4_backlight_level(void)
{
	int l = S.brightness ? S.brightness : 1;
	return (uint8_t)(saver_on() && l > 1 ? (l * 7 + 5) / 10 : l);	// (the steps are squared: that is half the light)
}

void p4_antenna(void) { hw_antenna(P4.ext_antenna != 0); }

static void to_socket(void *c)
{
	(void)c;
	P4.ext_antenna = 1;
	p4_save();
	p4_antenna();
	ui_toast("The radio is on the MMCX1 socket");
}

void p4_antenna_ask(void)
{
	if (P4.ext_antenna) {
		P4.ext_antenna = 0;
		p4_save();
		p4_antenna();
		ui_toast("The radio is on the antenna inside");
		return;
	}
	ui_confirm("Is a 70 cm antenna on the MMCX1 socket?\n\nSending into an empty socket can burn out the transmitter.",
		   "It's on", true, to_socket, NULL);
}

// ---- What several screens say -------------------------------------------------------------------------------------
bool here(nav_view_t *v)
{
	app_lock();
	navigate_view(v);
	app_unlock();
	return v->fix;
}

void fmt_away(char *b, int n, const nav_view_t *v, int32_t lat, int32_t lon)
{
	b[0] = 0;
	if (!v->fix)
		return;
	char d[16], br[16];
	uint16_t deg;
	fmt_dist(d, sizeof(d), app_way(v->pos.lat, v->pos.lon, lat, lon, &deg));
	fmt_bearing(br, sizeof(br), deg);
	snprintf(b, (size_t)n, "%s %s", d, br);
}

bool fmt_grid_bare(char *b, int n, int32_t lat, int32_t lon)
{
	int32_t e, nn;
	if (!nav_nztm(lat, lon, &e, &nn))
		return false;
	snprintf(b, (size_t)n, "%ld %ld", (long)e, (long)nn);
	return true;
}

void fmt_grid(char *b, int n, int32_t lat, int32_t lon)
{
	char g[32];
	if (fmt_grid_bare(g, sizeof(g), lat, lon))
		snprintf(b, (size_t)n, "NZTM %s", g);
	else
		fmt_latlon(b, n, lat, lon);
}

bool local_now(uint32_t *when)
{
	uint32_t t = app_time();
	*when = t + (uint32_t)(nav_nz_utc_q(t) * 900);
	return t != 0;
}

void fmt_when(char *b, int n, uint32_t when)
{
	static const char *const mon[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
	static const uint8_t len[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	uint32_t now, day = when / 86400u, today = local_now(&now) ? now / 86400u : 0;
	unsigned h = when % 86400u / 3600u, m = when / 60u % 60u;
	if (today && day == today) {
		snprintf(b, (size_t)n, "Today %02u:%02u", h, m);
		return;
	}
	if (today && day + 1 == today) {
		snprintf(b, (size_t)n, "Yesterday %02u:%02u", h, m);
		return;
	}
	int y = 0, mo = 0, left[2] = { (int)day, (int)today }, year[2];
	for (int k = 1; k >= 0; k--) {		// this year, then its own
		for (y = 0; left[k] >= 365 + (y % 4 == 0); y++)
			left[k] -= 365 + (y % 4 == 0);
		year[k] = y;
	}
	while (left[0] >= len[mo] + (mo == 1 && y % 4 == 0))
		left[0] -= len[mo] + (mo == 1 && y % 4 == 0), mo++;
	if (today && year[0] == year[1])
		snprintf(b, (size_t)n, "%d %s %02u:%02u", left[0] + 1, mon[mo], h, m);
	else
		snprintf(b, (size_t)n, "%d %s %d %02u:%02u", left[0] + 1, mon[mo], 2000 + y, h, m);
}

bool fmt_send(char *b, size_t n, int job, const char *to, int *pct, bool *going, bool *bad)
{
	uint8_t state;
	uint32_t done, total;
	bool stopped;
	if (!job || !companion_progress(job, &state, &done, &total, &stopped))
		return false;
	*pct = (int)(total ? (uint64_t)done * 100u / total : 0);
	*going = state == TL_ST_QUEUED || state == TL_ST_SENDING;
	*bad = !*going && state != TL_ST_DELIVERED && !stopped;
	switch (state) {
	case TL_ST_QUEUED: snprintf(b, n, "Waiting for the channel"); break;
	case TL_ST_SENDING:
		if (stopped)
			snprintf(b, n, "Stopping after this burst");
		else
			snprintf(b, n, "Going to %s: %d%%", to, *pct);
		break;
	case TL_ST_DELIVERED: snprintf(b, n, "%s has it", to); break;
	case TL_ST_NO_AIR: snprintf(b, n, "Stopped: over " APP_AIR_MAX_TEXT " on the air"); break;
	default:
		if (stopped)
			snprintf(b, n, "Stopped");
		else
			snprintf(b, n, "No answer from %s", to);
		break;
	}
	return true;
}

void p4_beacon(void)
{
	nav_view_t v;
	if (!S.call[0])
		ui_toast("Set your callsign first");
	else if (!p4_radio_on() || !R.present)
		ui_toast("%s", p4_radio_off());
	else if (!here(&v))
		ui_toast("Needs a GPS fix");
	else {
		aprs_beacon_now();
		ui_toast("Position on its way");
	}
}

// ---- The compass --------------------------------------------------------------------------------------------------
static uint32_t cmp_want_ms, cmp_seen_ms, still_want_ms;
static bool way_wanted;			// which way up the radio is held has to be known (held_poll)
static bool cmp_on, cmp_ok;
static float cmp_deg;

void p4_heading_want(void) { cmp_want_ms = hw_ms(); }
void p4_still_want(void) { still_want_ms = ms_mark(hw_ms()); }

bool p4_heading(float *deg)
{
	if (!cmp_ok || hw_ms() - cmp_seen_ms > 1000u)
		return false;
	*deg = cmp_deg;
	return true;
}

static void compass_poll(void)
{
	static int how;
	bool want = hw_motion_present() && !ui_asleep() && hw_ms() - cmp_want_ms < 1500u;
	if (want != cmp_on)
		cmp_ok = false;
	cmp_on = want;
	const bool still = still_want_ms && hw_ms() - still_want_ms < 1500u;
	int now = still ? MOTION_STILL : want ? MOTION_ALL : way_wanted ? MOTION_WAY : power_feels() ? MOTION_FEEL : MOTION_OFF;
	if (now != how) {
		how = now;
		hw_motion_on(how);
	}
	hw_motion_t m;
	if (!cmp_on || still || !P4.calibrated || !hw_motion(&m) || m.ms == cmp_seen_ms)
		return;
	float off[3], d;
	for (int i = 0; i < 3; i++)
		off[i] = P4.off[i] / 10.0f;
	if (d_way != D_UP) {		// ahead is what is up on the screen: all three as if that were the radio's top
		const float k = d_way == D_RIGHT ? 1.0f : -1.0f;
		float *const v[3] = { m.a, m.m, off };
		for (int i = 0; i < 3; i++) {
			const float x = v[i][0];
			v[i][0] = k * v[i][1];
			v[i][1] = -k * x;
		}
	}
	static int face;
	if (!compass_deg(m.a, m.m, off, &face, &d))
		return;
	nav_view_t v;
	navigate_view(&v);
	int32_t lat = v.pos.lat ? v.pos.lat : P4.lat, lon = v.pos.lat ? v.pos.lon : P4.lon;
	static float east;		// the model again only when this is some 10 km from where it was asked for
	static int32_t for_lat, for_lon;
	static bool asked;
	if (!asked || llabs((int64_t)lat - for_lat) > 1000000 || llabs((int64_t)lon - for_lon) > 1000000) {
		asked = true;
		for_lat = lat;
		for_lon = lon;
		east = wmm_declination(lat ? lat : -386860000, lat ? lon : 1760700000, app_time());
	}
	d = fmodf(d + east + (float)P4.turn + 720.0f, 360.0f);
	if (!cmp_ok || m.ms - cmp_seen_ms > 1000u) {
		cmp_deg = d;
	} else {			// smoothed the short way round
		float e = d - cmp_deg;
		if (e > 180)
			e -= 360;
		if (e < -180)
			e += 360;
		cmp_deg = fmodf(cmp_deg + e * 0.25f + 360.0f, 360.0f);
	}
	cmp_ok = true;
	cmp_seen_ms = m.ms;
}

// ---- The bar at the top -------------------------------------------------------------------------------------------
void app_status_bar(void)
{
	d_fill(0, 0, D_W, UI_STATUS, th.bar);
	char b[24];
	int y = 13;
	// the left of the camera's hole (UI_HOLE_X0): the time, the radio, the Wi-Fi
	app_fmt_time(app_time(), b, sizeof(b));
	int x = d_text(&f28, 36, y - 3, b, th.barfg) + 14;
	if (R.present && S.radio_on && !radio_parked()) {
		bool tx = R.state == RADIO_TX, rx = R.state == RADIO_RX || cw_carrier();
		if (tx || rx) {
			const char *t = tx ? "TX" : "RX";
			int w = d_textw(&f24, t) + 16;
			d_round(x, y - 1, w, 32, 8, tx ? RGB(214, 40, 24) : th_night ? th.acc : RGB(0, 128, 84));
			d_text(&f24, x + 8, y - 1, t, th.accfg);
		} else {
			d_icon(P4.ext_antenna ? IC_ANTENNA : IC_STATIONS, 32, x + 6, y, th.barfg);
		}
		x += 54;
	}
	if (dm32_app_cable()) {		// the DM-32's cable is in: the handheld, bright once the radio answers
		d_icon(IC_HANDHELD, 32, x + 6, y, dm32_app_ready() ? th.barfg : th.bardim);
		x += 54;
	}
	net_view_t net;
	net_view(&net);
	if (web_on() || net.mode == NET_WIFI)	// (dim until it is on a network)
		d_icon(IC_WIFI, 32, x, y, web_on() || net.state == NS_ON ? th.barfg : th.bardim);
	// ... and its right: the battery, the GPS
	int right = D_W - 36, pct = hw_battery_pct();
	if (pct >= 0) {
		uint16_t c = pct < 15 ? RGB(255, 120, 100) : th.barfg;
		snprintf(b, sizeof(b), "%d%%", pct);
		right -= d_textw(&f24, b);
		d_text(&f24, right, y - 1, b, c);
		right -= 40;
		if (cable_there() || hw_battery_ma() > 20) {	// a tablet on the USB cable, which it charges from; or on a charger
			d_icon(cable_there() ? IC_USB : IC_BOLT, 32, right + 4, y, c);
		} else {			// a battery, as full as that
			d_frame(right, y + 7, 30, 18, 4, 2, c);
			d_round(right + 31, y + 12, 3, 8, 1, c);
			d_fill(right + 4, y + 11, 1 + pct * 21 / 100, 10, c);
		}
		right -= 16;
	}
	if (G.present) {
		if (G.fix) {
			snprintf(b, sizeof(b), "%u", G.sats);
			right -= d_textw(&f24, b);
			d_text(&f24, right, y - 1, b, th.barfg);
			right -= 4;
		}
		d_icon(IC_SATELLITE, 32, right - 32, y, G.fix ? th.barfg : RGB(255, 170, 60));
	}
}

void app_tab_badges(int n[TAB_N])
{
	n[TAB_MSG] = msg_unread() + chat_unread();
}

// ---- Home ---------------------------------------------------------------------------------------------------------
// Three of them: Tropo complete's, with everything on it, and the homes of the two apps that each have a part of it,
// the radio inside (433 radio) and where you are (GPS and maps). What they share is drawn and pressed by the same code
enum { H_WHERE = 1, H_GOING, H_WX, H_CALL, H_MARK, H_SEND, H_APP, H_RADIO, H_RSEND, H_RMSG, H_GMARK, H_GMAP, H_ROW };
enum { A_VOICE, A_CAM, A_PHOTOS, A_CW, A_WSPR, A_WX, A_KES, A_PHONE, A_RADIO, A_POWER, A_SET, A_ABOUT, A_TIDES, A_STARS, A_N };
enum { HOME_ALL, HOME_RADIO, HOME_MAPS };
enum { G_WPTS, G_COURSES, G_TRIP, G_LAYERS, G_GPS };
static int home_kind(const scr_t *s) { return s == &scr_radio_home ? HOME_RADIO : s == &scr_gps_home ? HOME_MAPS : HOME_ALL; }

static bool weather_now(weather_t *w, const nav_view_t *v)
{
	weather_here_t at = { .pos = v->fix, .lat = v->pos.lat, .lon = v->pos.lon,
			      .alt_m = v->fix && v->pos.alt_m != NAV_ALT_NONE ? v->pos.alt_m : WEATHER_ALT_NONE };
	return weather_get(w, hw_ms(), &at) && w->temp_c10 != WEATHER_TEMP_NONE;
}

static void app_note(int i, char *b, size_t n, bool *hot)
{
	b[0] = 0;
	*hot = false;
	switch (i) {
	case A_VOICE: {
		int f = voice_fresh();
		if (f)
			snprintf(b, n, "%d new", f);
		*hot = f > 0;
		break;
	}
	case A_WSPR: {
		char l[8];
		if (W.every_min || WS.state != WSPR_ST_OFF)
			wspr_row(WSPR_ROW_STATUS, l, sizeof(l), b, n);
		*hot = WS.state == WSPR_ST_SENDING;
		break;
	}
	case A_KES: {
		kes_dev_t d;
		kes_status_t st;
		kestrel_dev(&d);
		kestrel_status(&st);
		if (d.on)
			snprintf(b, n, "%s", st.failed ? "no Bluetooth" : st.state == KS_READY ? "connected" : "looking");
		*hot = d.on && st.failed;
		break;
	}
	case A_RADIO:
		if (!R.present) {
			snprintf(b, n, "not found");
			*hot = true;
		} else if (!p4_radio_on()) {
			snprintf(b, n, "%s", radio_parked() ? "held off" : "off");
		} else {
			fmt_freq_mhz(b, (int)n, S.freq_hz);
		}
		break;
	case A_TIDES: tides_line(b, n, true, NULL, 0); break;
	default: break;
	}
}

// The radio inside, as it is now: its channel, what it is doing, and the last station heard on it
static void radio_card(void)
{
	char b[64], c[64], ago[24];
	int y = ui_y(), h = 244, tx = UI_SIDE + 84, tw = UI_W - 104;
	bool on = R.present && S.radio_on && !radio_parked();
	d_round(UI_SIDE, y, UI_W, h, 20, ui_down(H_RADIO, 0) ? th.press : th.card);
	ui_zone(H_RADIO, 0, UI_SIDE, y, UI_W, h, 0);
	d_icon(P4.ext_antenna ? IC_ANTENNA : IC_STATIONS, 48, UI_SIDE + 18, y + 22, on ? (th_night ? th.fg : th.acc) : th.dim);
	fmt_freq_mhz(b, sizeof(b), S.freq_hz);
	snprintf(c, sizeof(c), "%s MHz", b);
	d_text_fit(&f44b, tx, y + 14, tw, c, th.fg);
	const char *st = !R.present ? "No radio chip found" : radio_parked() ? "Held off for the DM-32" : !S.radio_on ? "Off" :
		R.err[0] ? R.err : R.state == RADIO_TX ? "Sending" : R.state == RADIO_RX ? "Receiving" : "Listening";
	d_text_fit(&f28, tx, y + 74, tw, st, !R.present || (on && R.err[0]) ? th.warn : th.fg);
	char call[TL_CALL_LEN];
	app_mycall(call);
	snprintf(b, sizeof(b), "%s  " T_DOT "  %d dBm", call[0] ? call : "No callsign", S.power_dbm);
	d_text_fit(&f24, tx, y + 116, tw, b, th.dim);
	d_text_fit(&f24, tx, y + 148, tw, P4.ext_antenna ? "Antenna on the MMCX1 socket" : "Antenna inside the case", th.dim);
	station_t last;
	app_lock();
	bool heard = sta_count() > 0;
	if (heard)
		last = *sta_at(0);
	app_unlock();
	if (!on && R.present)
		snprintf(b, sizeof(b), "%s", radio_guarded() ? "Its receiver is off the antenna" : "Not listening");
	else if (heard) {
		app_fmt_ago(last.ms, ago, sizeof(ago));
		snprintf(b, sizeof(b), "Heard %s %s", last.call, ago);
	} else {
		snprintf(b, sizeof(b), "Nothing heard yet");
	}
	d_text_fit(&f24, tx, y + 180, tw, b, th.dim);
	d_icon(IC_NEXT, 32, UI_SIDE + UI_W - 44, y + 26, th.dim);
	ui_space(h + 14);
}

static void home_draw(scr_t *s)
{
	int kind = home_kind(s);
	nav_view_t v;
	bool fix = here(&v);
	char b[64], c[64];
	if (!S.call[0] && kind != HOME_MAPS) {
		ui_row(H_CALL, 0, &(row_t){ .icon = IC_WARN, .label = "Set your callsign",
					   .sub = "It can't send without one",
					    .flags = R_NEXT | R_WARN });
	}
	if (kind == HOME_RADIO) {
		radio_card();
		static const char *const two[2] = { "Send position", "New message" };
		static const uint8_t two_i[2] = { IC_SEND, IC_EDIT };
		ui_buttons(H_RSEND, two, two_i, 2, -1);
		goto tiles;
	}
	// where this is
	int y = ui_y(), h = fix ? 172 : 104;
	d_round(UI_SIDE, y, UI_W, h, 20, ui_down(H_WHERE, 0) ? th.press : th.card);
	ui_zone(H_WHERE, 0, UI_SIDE, y, UI_W, h, 0);
	d_icon(IC_LOCATE, 48, UI_SIDE + 18, y + 20, fix ? (th_night ? th.fg : th.acc) : th.dim);
	int tx = UI_SIDE + 84, tw = UI_W - 104;
	if (fix) {
		char ll[40];
		fmt_latlon(ll, sizeof(ll), v.pos.lat, v.pos.lon);
		bool grid = fmt_grid_bare(b, sizeof(b), v.pos.lat, v.pos.lon);
		d_text_fit(&f34b, tx, y + 18, tw, grid ? b : ll, th.fg);
		snprintf(c, sizeof(c), ui_wide() ? "NZTM %s" : "NZTM  " T_DOT "  %s", ll);
		d_text_fit(&f24, tx, y + 66, tw, grid ? c : "Off New Zealand's grid", th.dim);
		int o = 0;
		if (v.pos.alt_m != NAV_ALT_NONE)
			o += snprintf(b + o, sizeof(b) - (size_t)o, "%d m up", v.pos.alt_m);
		if (v.pos.speed_kmh != NAV_SPEED_NONE)
			o += snprintf(b + o, sizeof(b) - (size_t)o, "%s%u km/h", o ? "  " T_DOT "  " : "", v.pos.speed_kmh);
		o += snprintf(b + o, sizeof(b) - (size_t)o, "%s%u sats", o ? "  " T_DOT "  " : "", G.sats);
		d_text_fit(&f24, tx, y + 98, tw, b, th.dim);
		snprintf(b, sizeof(b), "Track: %s", !v.log_on ? "not recording" : v.gps_lock ? "recording" :
			 "waiting for a good fix");
		d_text_fit(&f24, tx, y + 130, tw, b, th.dim);
	} else {
		d_text_fit(&f28, tx, y + 18, tw, G.present ? "Waiting for a GPS fix" : "No GPS found", th.fg);
		d_text_fit(&f24, tx, y + 58, tw, G.present ? "It needs a clear view of the sky" : "See Settings, Hardware", th.dim);
	}
	ui_space(h + 14);
	if (v.target.kind != NAV_TARGET_NONE) {
		snprintf(b, sizeof(b), "Going to %s", v.target.name);
		fmt_away(c, sizeof(c), &v, v.target.lat, v.target.lon);
		ui_row(H_GOING, 0, &(row_t){ .icon = IC_GOTO, .label = b, .sub = c[0] ? c : "Waiting for a GPS fix",
					    .flags = R_NEXT });
		ui_space(4);
	}
	if (kind == HOME_MAPS) {
		static const char *const two[2] = { "Mark here", "Open the map" };
		static const uint8_t two_i[2] = { IC_PIN_ADD, IC_MAP };
		ui_buttons(H_GMARK, two, two_i, 2, -1);
	} else {
		static const char *const two[2] = { "Mark here", "Send position" };
		static const uint8_t two_i[2] = { IC_PIN_ADD, IC_SEND };
		ui_buttons(H_MARK, two, two_i, 2, -1);
	}
	weather_t w;
	if (weather_now(&w, &v)) {
		int o = snprintf(b, sizeof(b), "%s%d.%d" DEG "C", w.temp_c10 < 0 ? T_MINUS : "", abs(w.temp_c10) / 10,
				 abs(w.temp_c10) % 10);
		if (w.rh10 != WEATHER_U16_NONE)
			o += snprintf(b + o, sizeof(b) - (size_t)o, "  " T_DOT "  %u%%", w.rh10 / 10);
		if (w.baro_hpa10 || w.press_hpa10)
			o += snprintf(b + o, sizeof(b) - (size_t)o, "  " T_DOT "  %u hPa", (w.baro_hpa10 ? w.baro_hpa10 : w.press_hpa10) /
				      10);
		snprintf(c, sizeof(c), "from %s", w.call[0] ? w.call : "the Kestrel");
		ui_row(H_WX, 0, &(row_t){ .icon = IC_WEATHER, .label = b, .sub = c, .flags = R_NEXT });
		ui_space(4);
	}
	if (kind == HOME_MAPS) {	// what the Nav tab has more of, a touch away
		char n[24], g[40];
		ui_card();
		gps_line(g, sizeof(g));
		ui_row(H_ROW, G_GPS, &(row_t){ .icon = IC_SATELLITE, .label = "GPS status", .sub = g, .flags = R_NEXT });
		snprintf(n, sizeof(n), "%u", v.wpt_count);
		ui_row(H_ROW, G_WPTS, &(row_t){ .icon = IC_PIN, .label = "Waypoints", .value = n, .flags = R_NEXT });
		snprintf(n, sizeof(n), "%u", v.course_count);
		ui_row(H_ROW, G_COURSES, &(row_t){ .icon = IC_ROUTE, .label = "Courses", .value = n, .flags = R_NEXT });
		ui_row(H_ROW, G_TRIP, &(row_t){ .icon = IC_TRIP, .label = "Trip", .flags = R_NEXT });
		ui_row(H_ROW, G_LAYERS, &(row_t){ .icon = IC_LAYERS, .label = "Map layers", .value = map_layer_name(),
						  .flags = R_NEXT });
		ui_card_end();
		ui_space(4);
	}
tiles:;
	// everything else, three to a line: all of it on Tropo complete's, on an app's what goes with it
	static const char *const nm[A_N] = { "Voice", "Camera", "Photos", "CW", "WSPR", "Weather", "Kestrel", "Phone app",
					    "Radio", "Battery", "Settings", "About", "Tides", "Star fix" };
	static const uint8_t ic[A_N] = { IC_MIC, IC_CAMERA, IC_PHOTO, IC_CW, IC_WSPR, IC_WEATHER, IC_KESTREL, IC_PHONE,
					IC_RADIO, IC_BATTERY, IC_SETTINGS, IC_INFO, IC_WAVES, IC_STAR };
	static const uint8_t all[12] = { A_VOICE, A_CAM, A_PHOTOS, A_CW, A_WSPR, A_WX, A_KES, A_PHONE, A_RADIO, A_POWER, A_SET,
					 A_ABOUT };
	static const uint8_t radio[9] = { A_VOICE, A_CW, A_WSPR, A_CAM, A_PHOTOS, A_PHONE, A_RADIO, A_SET, A_ABOUT };
	static const uint8_t maps[9] = { A_TIDES, A_CAM, A_PHOTOS, A_STARS, A_WX, A_KES, A_POWER, A_SET, A_ABOUT };
	const uint8_t *list = kind == HOME_RADIO ? radio : kind == HOME_MAPS ? maps : all;
	int count = kind == HOME_RADIO ? 9 : kind == HOME_MAPS ? 9 : 12;
	int gap = 12, gw = (UI_W - 2 * gap) / 3, gh = 152;
	for (int k = 0; k < count; k++) {
		int i = list[k];
		int gx = UI_SIDE + (k % 3) * (gw + gap), gy = ui_y() + (k / 3) * (gh + gap);
		if (k % 3 == 0)
			ui_cut(gy);
		if (!ui_visible(gy, gh))
			continue;
		bool hot;
		app_note(i, b, sizeof(b), &hot);
		d_round(gx, gy, gw, gh, 20, ui_down(H_APP, i) ? th.press : th.card);
		d_icon(ic[i], 64, gx + (gw - 64) / 2, gy + (b[0] ? 10 : 22), th_night ? th.fg : th.acc);
		d_text_c(&f28, gx + gw / 2, gy + (b[0] ? 76 : 94), nm[i], th.fg);
		if (b[0]) {
			int nw = d_textw(&f24, b);
			if (nw > gw - 12)
				d_text_fit(&f24, gx + 6, gy + 112, gw - 12, b, hot ? th.warn : th.dim);
			else
				d_text_c(&f24, gx + gw / 2, gy + 112, b, hot ? th.warn : th.dim);
		}
		ui_zone(H_APP, i, gx, gy, gw, gh, 0);
	}
	ui_space((count + 2) / 3 * (gh + gap));
}

static void home_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case H_CALL: scr_radio_open(); break;
	case H_WHERE: scr_map_open(false); break;
	case H_GOING: scr_pointer_open(); break;
	case H_WX: scr_weather_open(); break;
	case H_RADIO: scr_radio_open(); break;
	case H_RMSG: scr_choose_station("Who is it to?", NULL, scr_compose); break;
	case H_GMAP: scr_map_open(false); break;
	case H_ROW:
		switch (arg) {
		case G_GPS: scr_gps_open(); break;
		case G_WPTS: scr_waypoints_open(); break;
		case G_COURSES: scr_courses_open(); break;
		case G_TRIP: scr_trip_open(); break;
		default: map_layers_menu(); break;
		}
		break;
	case H_GMARK:
	case H_MARK: {
		app_lock();
		uint16_t n = navigate_mark("");
		app_unlock();
		if (n)
			ui_toast("Waypoint %03u marked", n);
		else
			ui_toast("Needs a GPS fix");
		break;
	}
	case H_RSEND:
	case H_SEND: p4_beacon(); break;
	case H_APP:
		switch (arg) {
		case A_VOICE: scr_voice_open(); break;
		case A_CAM: scr_camera_open(NULL); break;
		case A_PHOTOS: scr_photos_open(NULL); break;
		case A_POWER: scr_battery_open(); break;
		case A_CW: scr_cw_open(); break;
		case A_WSPR: scr_wspr_open(); break;
		case A_WX: scr_weather_open(); break;
		case A_KES: scr_kestrel_open(); break;
		case A_PHONE: scr_phone_open(); break;
		case A_RADIO: scr_radio_open(); break;
		case A_SET: scr_settings_open(); break;
		case A_TIDES: scr_tides_open(); break;
		case A_STARS: scr_star_open(); break;
		default: scr_about_open(); break;
		}
		break;
	default: break;
	}
}

static void home_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 1000u) {
		t = hw_ms();
		ui_dirty();
	}
}

scr_t scr_home = { .title = APP_NAME, .draw = home_draw, .tap = home_tap, .tick = home_tick };
scr_t scr_radio_home = { .title = "433 radio", .draw = home_draw, .tap = home_tap, .tick = home_tick };
scr_t scr_gps_home = { .title = "GPS and maps", .draw = home_draw, .tap = home_tap, .tick = home_tick };

// ---- Behind every screen ------------------------------------------------------------------------------------------
static void bar_poll(void)		// something the bar shows has changed
{
	static uint32_t was;
	uint32_t now = (uint32_t)R.state | (uint32_t)G.fix << 3 | (uint32_t)(G.sats & 63) << 4 |
		(uint32_t)(hw_battery_pct() & 127) << 10 |
		       (app_time() / 60u & 0x3FFu) << 17 | (uint32_t)web_on() << 27 | (uint32_t)((msg_unread() + chat_unread()) & 15) << 28;
	if (now != was) {
		was = now;
		ui_dirty();
	}
}

static void clock_poll(void)		// the clock chip keeps the time the GPS gave, for the next start
{
	static uint32_t set_ms;
	uint32_t t, ms;
	if (app_time_ms(&t, &ms) && (!set_ms || hw_ms() - set_ms > 3600000u)) {
		set_ms = ms_mark(hw_ms());
		hw_clock_set(t);
	}
}

static void declination_poll(void)	// the variation the bearings use, once there is somewhere to work it out for
{
	static bool done;
	nav_view_t v;
	if (done || !here(&v))
		return;
	done = true;
	if (v.set.variation == 0) {
		v.set.variation = (int8_t)lroundf(wmm_declination(v.pos.lat, v.pos.lon, app_time()));
		app_lock();
		navigate_set_settings(&v.set);
		app_unlock();
	}
}

// Which way up the radio is held: the screens are drawn that way, unless it was asked for that they stay one way. On
// LilyGO's keyboard it lies on its side over the keys, and is drawn so whatever it feels: its top to your right, as the board
// is made, unless it is held clearly the other way for a second: then that is how it lies there, and it is kept
static void held_poll(void)
{
	static held_t held;
	static uint32_t seen, other_ms;
	static bool sure;		// it has been felt since the screen came on
	static int on_keys;		// the way it is drawn on the keyboard, 0: it isn't on
	hw_motion_t m;
	const bool kb = hw_kb_there();
	way_wanted = (kb || P4.turns != TURNS_UP) && hw_motion_present() && !ui_asleep();
	if (ui_asleep()) {
		sure = false;
		return;
	}
	if (kb != (on_keys != 0)) {
		on_keys = !kb ? 0 : P4.kb_side == D_LEFT ? D_LEFT : D_RIGHT;
		other_ms = 0;
	}
	if (way_wanted && hw_motion(&m) && m.ms != seen) {
		seen = m.ms;
		if (!sure)		// the first time there is nothing to wait for
			held_feel(&held, m.a, m.ms - 1000u);
		sure = true;
		held_feel(&held, m.a, m.ms);
	}
	if (kb) {
		if (!sure || held.felt != (on_keys == D_LEFT ? D_RIGHT : D_LEFT)) {
			other_ms = 0;
		} else if (!other_ms) {
			other_ms = ms_mark(hw_ms());
		} else if (hw_ms() - other_ms > 1000u) {
			other_ms = 0;
			on_keys = P4.kb_side = held.felt;
			p4_save();
		}
		ui_held(on_keys);
		return;
	}
	if (held.way != D_UP && held.way != P4.side) {
		P4.side = held.way;	// (kept with the next thing that is saved: it isn't worth the flash by itself)
	}
	ui_held(P4.turns == TURNS_UP ? D_UP : P4.turns == TURNS_SIDE && held.way == D_UP ? (P4.side ? P4.side : D_RIGHT) : held.way);
}

// LilyGO's keyboard board: put on or pulled off, its light, and the small ones
int kb_light_set(void) { return P4.kb_light ? P4.kb_light - 1 : 4; }
static void kb_poll(void)
{
	static bool was, news;
	static uint32_t news_ms;
	const bool on = hw_kb_there();
	if (on != was) {
		was = on;
		ui_toast(on ? "Keyboard on" : "Keyboard off");
	}
	if (!on)
		return;
	if (hw_ms() - news_ms > 250u) {
		news_ms = hw_ms();
		news = msg_unread() + (dm32_shows() ? dm32_unread() : 0) + chat_unread() > 0;
	}
	// The keys are lit for half a minute after the last of them, or a touch. At night a glimmer: they are white
	const bool dark = star_dark();		// (nothing is to shine while the camera looks at the stars)
	int l = ui_asleep() || ui_idle_ms() > 30000u || dark ? 0 : kb_light_set();
	l = th_night && l > 1 ? 1 : l;
	hw_kb_light((uint8_t)(l == 1 ? 5 : l * l * 255 / 100));	// (the squares: each step looks as large as the last)
	// red while it sends; yellow for a message that hasn't been read: with the screen off a blink every four seconds
	hw_kb_lamps(R.state == RADIO_TX && !dark, news && !dark && (!ui_asleep() || hw_ms() % 4096u < 100u));
}

void p4_poll(void)
{
	kb_poll();
	dm32_app_poll();
	compass_poll();
	held_poll();
	deep_poll();
	bar_poll();
	clock_poll();
	declination_poll();
	msgs_poll();
	tablet_poll();
	chat_poll();
	voice_poll();
	photos_poll();
	star_poll();
	card_poll();
	net_poll();
	web_poll();
	cw_poll();
	kestrel_poll();
	voice_ui_poll();
	wspr_poll();
	power_poll();
}
