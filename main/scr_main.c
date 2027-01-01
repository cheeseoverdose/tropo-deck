// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
// Home, navigation, messages, stations, weather, radio and settings screens
#include "app.h"
#include "wspr_svc.h"
#include "kestrel.h"
#include "voice.h"
#include "chatting.h"
#include "cable.h"
#include "deck.h"
#include "net.h"
#include "ui/ui.h"
#include "navigate/nav_geo.h"
#include "aprs/aprs_fmt.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define LIST(name) static list_t name
static char peer_sel[TL_CALL_LEN];

// ---- Status bar ---------------------------------------------------------------------------------------------------
void app_status_bar(const char *title)
{
	g_fill(0, 0, LCD_W, UI_BAR, th.bar);
	char b[16];
	int x = LCD_W - 4;
	app_fmt_time(app_time(), b, sizeof(b));
	x -= g_text_r(&F6, x, 2, b, th.barfg) + 6;
	int pct = hw_battery_pct();
	if (pct >= 0) {
		snprintf(b, sizeof(b), "%d%%", pct);
		x -= g_text_r(&F6, x, 2, b, pct < 15 ? th.warn : th.barfg) + 6;
	} else {
		x -= g_text_r(&F6, x, 2, "USB", th.barfg) + 6;
	}
	if (G.present) {
		snprintf(b, sizeof(b), G.fix ? "GPS%u" : "GPS-", G.sats);
		x -= g_text_r(&F6, x, 2, b, G.fix ? th.barfg : th.warn) + 6;
	}
	if (R.present && S.radio_on) {
		const char *st = R.state == RADIO_TX ? "TX" : (R.state == RADIO_RX ? "RX" : tl_levels[R.last_level].name);
		x -= g_text_r(&F6, x, 2, st, R.state == RADIO_TX ? RGB(255, 120, 100) : th.barfg) + 6;
	}
	if (net_up())
		x -= g_text_r(&F6, x, 2, "WiFi", th.barfg) + 6;
	int un = msg_unread() + chat_unread();
	if (un) {
		snprintf(b, sizeof(b), "MSG %d", un);
		x -= g_text_r(&F6, x, 2, b, RGB(255, 220, 90)) + 6;
	}
	if (app_bench())
		x -= g_text_r(&F6, x, 2, "BENCH", th.warn) + 6;
	// the title, in the room the status leaves: one that is longer is cut at a letter and ends in two dots
	char t[40];
	int room = (x - 8) / F8.w;
	if (room > (int)sizeof(t) - 1)
		room = (int)sizeof(t) - 1;
	if (!title || room < 3)
		return;
	if ((int)strlen(title) > room)
		snprintf(t, sizeof(t), "%.*s..", room - 2, title);
	else
		snprintf(t, sizeof(t), "%s", title);
	g_text(&F8, 4, 0, t, th.barfg);
}

// ---- Home ---------------------------------------------------------------------------------------------------------
LIST(home);
enum { H_MAP, H_APRS, H_NAV, H_MSG, H_VOICE, H_STA, H_WX, H_KES, H_PHONE, H_WSPR, H_CW, H_RADIO, H_GPS, H_SET, H_ABOUT, H_N };

// (with the 868/915 MHz radio there is no WSPR: it is on 70 cm)
// (and with no GPS in it there is no page of one)
static bool home_has(int h) { return h == H_WSPR ? BAND_HAS_WSPR : h != H_GPS || G.present; }
static int home_at(int i)		// the i-th of those that there are
{
	int h = 0;
	for (; h < H_N - 1; h++)
		if (home_has(h) && i-- == 0)
			break;
	return h;
}
static int home_count(void *c)
{
	int n = 0;
	(void)c;
	for (int h = 0; h < H_N; h++)
		n += home_has(h);
	return n;
}
static void home_row(void *c, int i, row_t *r)
{
	(void)c;
	i = home_at(i);
	static const char *const names[H_N] = { "Map", "APRS map", "Navigate", "Messages", "Voice", "Stations heard",
						 "Weather", "Kestrel", "Phone app", "WSPR beacon", "CW", "Radio", "GPS", "Settings",
						 "About" };
	snprintf(r->label, sizeof(r->label), "%s", names[i]);
	if (i == H_APRS) {	// how many of the stations heard the APRS map can show
		int n = 0;
		for (int k = 0; k < sta_count(); k++)
			n += sta_at(k)->pos ? 1 : 0;
		if (n)
			snprintf(r->value, sizeof(r->value), "%d station%s", n, n == 1 ? "" : "s");
	}
	if (i == H_MSG && msg_unread() + chat_unread())
		snprintf(r->value, sizeof(r->value), "%d new", msg_unread() + chat_unread());
	if (i == H_VOICE) {
		int fresh = voice_fresh();
		if (fresh)
			snprintf(r->value, sizeof(r->value), "%d new", fresh);
		else
			snprintf(r->value, sizeof(r->value), "memos over the link");
	}
	if (i == H_STA)
		snprintf(r->value, sizeof(r->value), "%d", sta_count());
	if (i == H_MAP && !map_ready())
		snprintf(r->value, sizeof(r->value), "no map pack");
	if (i == H_KES) {
		kes_dev_t kd;
		kes_status_t ks;
		kestrel_dev(&kd);
		kestrel_status(&ks);
		snprintf(r->value, sizeof(r->value), "%s", !kd.on ? "off" : ks.state == KS_READY ? "connected" : "looking");
	}
	if (i == H_PHONE)
		snprintf(r->value, sizeof(r->value), "files over Wi-Fi");
	if (i == H_WSPR) {
		char l[8];
		wspr_row(WSPR_ROW_STATUS, l, sizeof(l), r->value, sizeof(r->value));
	}
	if (i == H_RADIO && !R.present)
		snprintf(r->value, sizeof(r->value), "not found");
	if (i == H_RADIO && R.present && !S.call[0])
		snprintf(r->value, sizeof(r->value), "set callsign");
}
static void home_act(void *c, int i)
{
	(void)c;
	switch (home_at(i)) {
	case H_MAP: scr_map_open(false); break;
	case H_APRS: scr_map_open(true); break;
	case H_NAV: scr_nav_menu(); break;
	case H_MSG: scr_messages_open(); break;
	case H_VOICE: scr_voice_open(); break;
	case H_STA: scr_stations_open(); break;
	case H_WX: scr_weather_open(); break;
	case H_KES: scr_kestrel_open(); break;
	case H_PHONE: scr_phone_open(); break;
	case H_WSPR: scr_wspr_open(); break;
	case H_CW: scr_cw_open(); break;
	case H_RADIO: scr_radio_open(); break;
	case H_GPS: scr_gps_open(); break;
	case H_SET: scr_settings_open(); break;
	default: scr_about_open(); break;
	}
}
static void home_header(void *c, int *y)
{
	(void)c;
	nav_view_t v;
	app_lock();
	navigate_view(&v);
	app_unlock();
	char b[48], t[16];
	app_fmt_time(app_time(), t, sizeof(t));
	g_text(&F16, 8, *y, t, th.fg);
	if (v.fix) {
		fmt_latlon(b, sizeof(b), v.pos.lat, v.pos.lon);
		g_text(&F6, 110, *y + 2, b, th.fg);
		int32_t e, n;
		if (nav_nztm(v.pos.lat, v.pos.lon, &e, &n)) {
			snprintf(b, sizeof(b), "NZTM %ld %ld", (long)e, (long)n);
			g_text(&F6, 110, *y + 14, b, th.dim);
		}
		snprintf(b, sizeof(b), "%dm  %u km/h", v.pos.alt_m == NAV_ALT_NONE ? 0 : v.pos.alt_m,
			 v.pos.speed_kmh == NAV_SPEED_NONE ? 0u : (unsigned)v.pos.speed_kmh);
		g_text(&F6, 110, *y + 26, b, th.dim);
	} else {
		g_text(&F6, 110, *y + 8, G.present ? "Waiting for a GPS fix" : "No GPS fitted", th.dim);
	}
	*y += 40;
	if (v.target.kind != NAV_TARGET_NONE && v.fix) {
		char d[16], br[16];
		fmt_dist(d, sizeof(d), nav_distance_m(v.pos.lat, v.pos.lon, v.target.lat, v.target.lon));
		fmt_bearing(br, sizeof(br), nav_bearing(v.pos.lat, v.pos.lon, v.target.lat, v.target.lon));
		g_printf(&F6, 8, *y, th.acc, "Going to %s: %s %s", v.target.name, d, br);
		*y += 13;
	}
	weather_t w;
	weather_here_t here = { .pos = v.fix, .lat = v.pos.lat, .lon = v.pos.lon,
				.alt_m = v.fix && v.pos.alt_m != NAV_ALT_NONE ? v.pos.alt_m : WEATHER_ALT_NONE };
	if (weather_get(&w, hw_ms(), &here) && w.temp_c10 != WEATHER_TEMP_NONE) {
		g_printf(&F6, 8, *y, th.dim, "%d.%d" DEG "C %u%% %u hPa  from %s", w.temp_c10 / 10, abs(w.temp_c10 % 10),
			 w.rh10 == WEATHER_U16_NONE ? 0 : w.rh10 / 10, (w.baro_hpa10 ? w.baro_hpa10 : w.press_hpa10) / 10,
			 w.call[0] ? w.call : "the Kestrel");
		*y += 13;
	}
	g_hline(6, *y + 2, LCD_W - 12, th.line);
	*y += 6;
}
// All of it at once, as tiles: the ball goes between them, and the letter on each opens it from anywhere here
#define HOME_COLS 4
static const struct { char letter; const char *name; } tile[H_N] = {
	[H_MAP] = { 'm', "Map" }, [H_APRS] = { 'a', "APRS map" }, [H_NAV] = { 'n', "Navigate" }, [H_MSG] = { 't', "Messages" },
	[H_VOICE] = { 'v', "Voice" }, [H_STA] = { 'h', "Stations" }, [H_WX] = { 'w', "Weather" }, [H_KES] = { 'k', "Kestrel" },
	[H_PHONE] = { 'p', "Phone app" }, [H_WSPR] = { 'b', "WSPR" }, [H_CW] = { 'c', "CW" }, [H_RADIO] = { 'r', "Radio" },
	[H_GPS] = { 'g', "GPS" },
	[H_SET] = { 's', "Settings" }, [H_ABOUT] = { 'i', "About" },
};
static int home_y, home_h;		// where the first ones are, and how far one is under another

// A word or two in a tile's corner: what is new there, or wants doing
static const char *home_tag(int h, char *b, size_t n, bool *loud)
{
	kes_dev_t kd;
	kes_status_t ks;
	int k = 0;
	b[0] = 0;
	*loud = false;
	switch (h) {
	case H_MAP: snprintf(b, n, "%s", map_ready() ? "" : hw_sd_there() ? "no maps" : "no card"); break;
	case H_APRS:
		for (int i = 0; i < sta_count(); i++)
			k += sta_at(i)->pos ? 1 : 0;
		if (k)
			snprintf(b, n, "%d", k);
		break;
	case H_MSG: case H_VOICE:
		k = h == H_MSG ? msg_unread() + chat_unread() : voice_fresh();
		if (k)
			snprintf(b, n, "%d new", k);
		*loud = k > 0;
		break;
	case H_STA:
		if (sta_count())
			snprintf(b, n, "%d", sta_count());
		break;
	case H_KES:
		kestrel_dev(&kd);
		kestrel_status(&ks);
		snprintf(b, n, "%s", !kd.on ? "off" : ks.state == KS_READY ? "on" : "looking");
		break;
	case H_WSPR: snprintf(b, n, "%s", W.every_min ? "on" : "off"); break;
	case H_RADIO:
		snprintf(b, n, "%s", !R.present ? "none" : !S.call[0] ? "set up" : "");
		*loud = b[0] != 0;
		break;
	case H_GPS:
		snprintf(b, n, G.fix ? "fix" : "looking");
		break;
	case H_SET: snprintf(b, n, "%s", cable_there() ? "tablet" : ""); break;		// (it, or a Pi, is connected: Settings > Tablet or Pi)
	default: break;
	}
	return b;
}
static void home_draw(screen_t *s)
{
	const int n = home_count(NULL), rows = (n + HOME_COLS - 1) / HOME_COLS, w = LCD_W / HOME_COLS;
	int y = UI_BAR + 2;
	home_header(NULL, &y);
	home_y = y;
	home_h = (UI_END - y) / rows;
	if (s->sel >= n)
		s->sel = n - 1;
	for (int i = 0; i < n; i++) {
		const int h = home_at(i), x = i % HOME_COLS * w + 2, ty = y + i / HOME_COLS * home_h;
		const bool sel = i == s->sel;
		const uint16_t bg = sel ? th.sel : th.panel;
		char b[16];
		bool loud;
		const int gap = home_h > 36 ? 3 : 1;	// (lower ones, when there is more over them)
		g_fill(x, ty, w - 4, home_h - 3, bg);
		ui_cap(x + 3, ty + gap, tile[h].letter, sel ? th.selfg : th.dim, bg);
		home_tag(h, b, sizeof(b), &loud);
		g_text_r(&F6, x + w - 7, ty + gap + 1, b, sel ? th.selfg : loud ? th.warn : th.acc);
		g_text(&F8, x + 3, ty + home_h - 18 - gap / 2, tile[h].name, sel ? th.selfg : th.fg);
	}
}
static bool home_key(screen_t *s, int k)
{
	const int n = home_count(NULL), rows = (n + HOME_COLS - 1) / HOME_COLS;
	const int low = k >= 'A' && k <= 'Z' ? k + 32 : k;
	if (s->sel >= n)		// (one fewer than there were: it isn't the T-Deck that it was)
		s->sel = n - 1;
	switch (k) {
	case K_LEFT: s->sel = (s->sel + n - 1) % n; return true;
	case K_RIGHT: s->sel = (s->sel + 1) % n; return true;
	case K_UP: case K_DOWN: {
		int row = s->sel / HOME_COLS, col = s->sel % HOME_COLS;
		do
			row = (row + (k == K_UP ? rows - 1 : 1)) % rows;
		while (row * HOME_COLS + col >= n);	// (the last row can be a short one)
		s->sel = row * HOME_COLS + col;
		return true;
	}
	case K_OK: home_act(NULL, s->sel); return true;
	case '?': scr_controls_open(); return true;
	case K_BKSP: case K_BACK: return true;		// nowhere further back
	default: break;
	}
	for (int i = 0; i < n; i++)
		if (tile[home_at(i)].letter == low) {
			s->sel = i;
			home_act(NULL, i);
			return true;
		}
	return false;
}
static int home_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	a[0] = (ui_act_t){ K_OK, "Open", NULL };
	a[1] = (ui_act_t){ '?', NULL, "How the controls work" };
	return 2;
}
static bool home_touch(screen_t *s, int how, int x, int y)
{
	const int i = y < home_y ? -1 : (y - home_y) / home_h * HOME_COLS + x / (LCD_W / HOME_COLS);
	if (how != UI_TAP || i < 0 || i >= home_count(NULL))
		return false;
	s->sel = i;
	home_act(NULL, i);
	return true;
}

void screens_start(void)
{
	list_init(&home, APP_NAME, home_count, home_row, home_act, NULL);
	home.s.draw = home_draw;
	home.s.key = home_key;
	home.s.acts = home_acts;
	home.s.touch = home_touch;
	home.s.back = "";
	ui_push(&home.s);
}

// ---- How the controls work: once before anything else, and from Settings after that ---------------------------------
static screen_t ctl;
static void ctl_draw(screen_t *s)
{
	(void)s;
	static const struct { int key; const char *what, *more; } is[] = {
		{ UI_UD, "Roll the ball", "to move: the row, or the map" },
		{ K_OK, "Press it, or Enter", "is OK: open or choose" },
		{ K_BKSP, "Backspace", "goes back" },
		{ K_MENU, "$, or hold the ball", "shows everything you can do there" },
	};
	int y = UI_BAR + 10;
	for (unsigned i = 0; i < sizeof(is) / sizeof(is[0]); i++) {
		ui_cap(10, y + 5, is[i].key, th.acc, th.bg);
		g_text(&F8, 38, y, is[i].what, th.fg);
		g_text(&F6, 38, y + 16, is[i].more, th.dim);
		y += 36;
	}
	g_hline(6, y, LCD_W - 12, th.line);
	g_wrap(&F8, 10, y + 6, LCD_W - 20, 2, ui_fingers() ? "What the keys do is always along the bottom. You can tap it, too." :
	       "What the keys do is always along the bottom of the screen.", th.fg);
}
static bool ctl_key(screen_t *s, int k)
{
	(void)s;
	if (k == K_OK)
		ui_pop();
	return k == K_OK;		// ($ has its menu here too, for one who tries what it says)
}
static int ctl_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	a[0] = (ui_act_t){ K_OK, "Got it", NULL };
	return 1;
}
void scr_controls_open(void)
{
	const uint8_t v = 1;
	memset(&ctl, 0, sizeof(ctl));
	ctl.title = "Controls";
	ctl.draw = ctl_draw;
	ctl.key = ctl_key;
	ctl.acts = ctl_acts;
	hw_kv_set("controls", &v, 1);
	ui_push(&ctl);
}
void scr_controls_first(void)
{
	uint8_t v = 0;
	if (!hw_kv_get("controls", &v, 1) || !v)
		scr_controls_open();
}

// ---- Navigation menu ----------------------------------------------------------------------------------------------
LIST(navm);
enum { N_REC, N_POINTER, N_WPT, N_MARK, N_COURSES, N_BACK, N_TB, N_STOP, N_TRIP, N_HEARD, N_HEAD, N_SPACING, N_NORTH,
       N_VAR, N_CLEAR, N_RESET, N_N };
static int navm_count(void *c) { (void)c; return N_N; }
static void navm_row(void *c, int i, row_t *r)
{
	(void)c;
	nav_view_t v;
	navigate_view(&v);
	static const char *const names[N_N] = { "Record tracks", "Pointer", "Waypoints", "Mark waypoint", "Courses",
						"Back to start", "TracBack", "Stop navigation", "Trip computer",
						"APRS map", "Settings", "Track spacing", "North", "Magnetic variation",
						"Clear track", "Reset trip" };
	snprintf(r->label, sizeof(r->label), "%s", names[i]);
	switch (i) {
	case N_REC: snprintf(r->value, sizeof(r->value), "%s", v.log_on ? (v.gps_lock ? "On" : "waiting for GPS") : "Off"); break;
	case N_WPT: snprintf(r->value, sizeof(r->value), "%u", v.wpt_count); break;
	case N_COURSES: snprintf(r->value, sizeof(r->value), "%u", v.course_count); break;
	case N_STOP: if (v.target.kind == NAV_TARGET_NONE) r->flags = ROW_DIM; break;
	case N_HEAD: r->flags = ROW_HEAD; break;
	case N_SPACING: snprintf(r->value, sizeof(r->value), "%u m", v.set.log_m); break;
	case N_NORTH: snprintf(r->value, sizeof(r->value), "%s", v.set.magnetic ? "Magnetic" : "True"); break;
	case N_VAR: snprintf(r->value, sizeof(r->value), "%d" DEG "%s", abs(v.set.variation), v.set.variation >= 0 ? "E" : "W"); break;
	case N_CLEAR: snprintf(r->value, sizeof(r->value), "%lu pts", (unsigned long)v.points); break;
	default: break;
	}
}
static void clear_track(void *c) { (void)c; app_lock(); navigate_track_clear(); app_unlock(); ui_toast("Track cleared"); }
static void reset_trip(void *c) { (void)c; app_lock(); navigate_trip_reset(); app_unlock(); ui_toast("Trip reset"); }
static void set_spacing(int32_t v, void *c)
{
	(void)c;
	nav_view_t nv;
	navigate_view(&nv);
	nv.set.log_m = (uint8_t)v;
	app_lock();
	navigate_set_settings(&nv.set);
	app_unlock();
}
static void set_var(int32_t v, void *c)
{
	(void)c;
	nav_view_t nv;
	navigate_view(&nv);
	nv.set.variation = (int8_t)v;
	app_lock();
	navigate_set_settings(&nv.set);
	app_unlock();
}
static void scr_trip_open(void);
static void scr_courses_open(void);
static void navm_act(void *c, int i)
{
	(void)c;
	nav_view_t v;
	navigate_view(&v);
	app_lock();
	switch (i) {
	case N_REC: navigate_set_log(!v.log_on); break;
	case N_POINTER: app_unlock(); scr_pointer_open(); return;
	case N_WPT: app_unlock(); scr_waypoints_open(); return;
	case N_MARK: {
		uint16_t n = navigate_mark("");
		app_unlock();
		if (n)
			ui_toast("Waypoint %03u marked", n);
		else
			ui_toast("Needs a GPS fix");
		return;
	}
	case N_COURSES: app_unlock(); scr_courses_open(); return;
	case N_BACK: {
		nav_point_t p;
		if (navigate_track_oldest(&p)) {
			navigate_goto_point(p.lat, p.lon, "START");
			app_unlock();
			scr_pointer_open();
			return;
		}
		app_unlock();
		ui_toast("No track yet");
		return;
	}
	case N_TB:
		if (navigate_tracback()) {
			app_unlock();
			scr_pointer_open();
			return;
		}
		app_unlock();
		ui_toast("Needs a fix and a track");
		return;
	case N_STOP: navigate_stop(); break;
	case N_TRIP: app_unlock(); scr_trip_open(); return;
	case N_HEARD: app_unlock(); scr_map_open(true); return;
	case N_SPACING: app_unlock(); ui_edit_num("Track spacing", v.set.log_m, NAV_LOG_M_MIN, NAV_LOG_M_MAX, NAV_LOG_M_STEP, 0, "meters", set_spacing, NULL); return;
	case N_NORTH: v.set.magnetic = !v.set.magnetic; navigate_set_settings(&v.set); break;
	case N_VAR: app_unlock(); ui_edit_num("Variation (east +)", v.set.variation, -60, 60, 1, 0, "degrees", set_var, NULL); return;
	case N_CLEAR: app_unlock(); ui_confirm("Delete the whole track? Waypoints and courses stay.", "Delete track", clear_track, NULL); return;
	case N_RESET: app_unlock(); ui_confirm("Set the trip computer to zero?", "Reset trip", reset_trip, NULL); return;
	default: break;
	}
	app_unlock();
}
static const char *navm_verb(void *c, int i)
{
	(void)c;
	nav_view_t v;
	navigate_view(&v);
	switch (i) {
	case N_REC: return v.log_on ? UI_TURN_OFF : UI_TURN_ON;
	case N_MARK: return "Mark it";
	case N_BACK: case N_TB: return "Go";
	case N_STOP: return v.target.kind == NAV_TARGET_NONE ? NULL : "Stop";
	case N_SPACING: case N_NORTH: case N_VAR: return "Change";
	case N_CLEAR: return "Delete";
	case N_RESET: return "Reset";
	default: return UI_OPEN;
	}
}
void scr_nav_menu(void)
{
	list_init(&navm, "Navigate", navm_count, navm_row, navm_act, NULL);
	navm.verb = navm_verb;
	list_open(&navm);
}

// ---- Pointer ------------------------------------------------------------------------------------------------------
static screen_t ptr;
static void ptr_draw(screen_t *s)
{
	(void)s;
	nav_view_t v;
	app_lock();
	navigate_view(&v);
	app_unlock();
	if (v.target.kind == NAV_TARGET_NONE) {
		g_text_c(&F8, LCD_W / 2, 100, "Not going anywhere", th.dim);
		g_text_c(&F6, LCD_W / 2, 124, "Pick a waypoint or a course to go to", th.dim);
		return;
	}
	g_text_c(&F12, LCD_W / 2, UI_BAR + 4, v.target.name, th.fg);
	if (v.target.kind == NAV_TARGET_COURSE)
		g_printf(&F6, 8, UI_BAR + 8, th.dim, "%s %u/%u", v.target.course, v.target.leg + 1, v.target.legs);
	if (!v.fix) {
		g_text_c(&F8, LCD_W / 2, 110, "Waiting for GPS", th.warn);
		return;
	}
	uint32_t d = nav_distance_m(v.pos.lat, v.pos.lon, v.target.lat, v.target.lon);
	uint16_t brg = nav_bearing(v.pos.lat, v.pos.lon, v.target.lat, v.target.lon);
	int cxp = 90, cyp = 130, r = 70;
	g_circle(cxp, cyp, r, th.line);
	g_circle(cxp, cyp, r - 1, th.line);
	int rel = brg;
	bool relative = v.moving && v.pos.course != NAV_COURSE_NONE;
	if (relative)
		rel = (brg - v.pos.course + 360) % 360;
	int sn = nav_sin_q14(rel), cs = nav_cos_q14(rel);
	int tx = cxp + (r - 8) * sn / 16384, ty = cyp - (r - 8) * cs / 16384;
	int bx = cxp - (r - 30) * sn / 16384, by = cyp + (r - 30) * cs / 16384;
	int px = 14 * cs / 16384, py = 14 * sn / 16384;
	g_ftri(tx, ty, bx + px, by + py, bx - px, by - py, d < 20 ? th.ok : th.acc);
	if (!relative)
		g_text_c(&F6, cxp, cyp - r - 2 + 4, "N", th.dim);
	char b[32];
	fmt_dist(b, sizeof(b), d);
	g_text(&F16, 178, 70, b, th.fg);
	fmt_bearing(b, sizeof(b), brg);
	g_text(&F12, 178, 108, b, th.fg);
	g_text(&F6, 178, 136, relative ? "from the way you walk" : "from north (standing)", th.dim);	// 23 characters fit
	if (v.pos.speed_kmh != NAV_SPEED_NONE && v.pos.speed_kmh > 0 && v.moving) {
		uint32_t eta = d * 60 / (v.pos.speed_kmh * 1000u / 60u + 1);
		g_printf(&F8, 178, 160, th.dim, "%u km/h, %lu min", v.pos.speed_kmh, (unsigned long)(eta / 60));
	}
	if (v.target.rest_m && v.target.rest_m != NAV_REST_UNKNOWN) {
		fmt_dist(b, sizeof(b), v.target.rest_m);
		g_printf(&F8, 178, 184, th.dim, "Then %s more", b);
	}
	if (d < 20)
		g_text(&F12, 178, 200, "Arrived", th.ok);
}
static void ptr_tick(screen_t *s) { (void)s; ui_dirty(); }
static bool ptr_going(void)
{
	nav_view_t v;
	navigate_view(&v);
	return v.target.kind != NAV_TARGET_NONE;
}
static bool ptr_key(screen_t *s, int k)
{
	(void)s;
	const bool going = ptr_going();
	if (k == 'm' || k == 'M' || (k == K_OK && going)) {
		scr_map_open(false);
	} else if (k == K_OK || ((k == 'l' || k == 'L') && going)) {
		scr_waypoints_open();
	} else if ((k == 's' || k == 'S') && going) {
		app_lock();
		navigate_stop();
		app_unlock();
		ui_toast("Stopped");
	} else {
		return false;
	}
	return true;
}
static int ptr_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	int n = 0;
	if (ptr_going()) {
		a[n++] = (ui_act_t){ K_OK, "Map", "See it on the map" };
		a[n++] = (ui_act_t){ 's', "Stop", "Stop going there" };
		a[n++] = (ui_act_t){ 'l', "Waypoints", "Go to another waypoint" };
	} else {
		a[n++] = (ui_act_t){ K_OK, "Waypoints", "Pick a waypoint to go to" };
		a[n++] = (ui_act_t){ 'm', "Map", "See the map" };
	}
	return n;
}
void scr_pointer_open(void)
{
	memset(&ptr, 0, sizeof(ptr));
	ptr.title = "Pointer";
	ptr.draw = ptr_draw;
	ptr.key = ptr_key;
	ptr.acts = ptr_acts;
	ptr.tick = ptr_tick;
	ui_push(&ptr);
}

// ---- Trip computer ------------------------------------------------------------------------------------------------
static screen_t trip;
static void hm(char *b, size_t n, uint32_t s) { snprintf(b, n, "%lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60)); }
static void trip_draw(screen_t *s)
{
	(void)s;
	nav_view_t v;
	app_lock();
	navigate_view(&v);
	app_unlock();
	char a[24], b[24];
	int y = UI_BAR + 6;
	g_printf(&F12, 8, y, th.fg, "%u km/h", v.fix && v.pos.speed_kmh != NAV_SPEED_NONE ? v.pos.speed_kmh : 0);
	fmt_dist(a, sizeof(a), v.trip.odo_m);
	g_text_r(&F12, LCD_W - 8, y, a, th.fg);
	y += 32;
	hm(a, sizeof(a), v.trip.moving_s);
	hm(b, sizeof(b), v.trip.stopped_s);
	g_printf(&F8, 8, y, th.fg, "Moving %s   Stopped %s", a, b);
	y += 20;
	uint32_t mv = v.trip.moving_s ? v.trip.odo_m * 36 / 10 / v.trip.moving_s : 0;
	uint32_t all_s = v.trip.moving_s + v.trip.stopped_s;
	uint32_t ov = all_s ? v.trip.odo_m * 36 / 10 / all_s : 0;
	g_printf(&F8, 8, y, th.fg, "Average %lu.%lu (moving %lu.%lu) km/h", (unsigned long)(ov / 10), (unsigned long)(ov % 10),
		 (unsigned long)(mv / 10), (unsigned long)(mv % 10));
	y += 20;
	// the GPS gives speed in whole km/h and the averages come from the distance: the fastest was at least the
	// moving average, so it is never shown as less
	uint32_t mx = v.trip.max_kmh * 10u > mv ? v.trip.max_kmh * 10u : mv;
	g_printf(&F8, 8, y, th.fg, "Max %lu.%lu km/h", (unsigned long)(mx / 10), (unsigned long)(mx % 10));
	y += 20;
	g_printf(&F8, 8, y, th.fg, "Up %lu m  Down %lu m", (unsigned long)v.trip.ascent_m, (unsigned long)v.trip.descent_m);
	y += 20;
	if (v.trip.alt_max != NAV_ALT_NONE)
		g_printf(&F8, 8, y, th.fg, "Highest %d m", v.trip.alt_max);
	y += 24;
	uint32_t rise, set, now = app_time();
	if (v.fix && now && nav_sun_times(now, v.pos.lat, v.pos.lon, &rise, &set) == 0) {
		app_fmt_time(rise, a, sizeof(a));
		app_fmt_time(set, b, sizeof(b));
		g_printf(&F8, 8, y, th.acc, "Sunrise %s   Sunset %s", a, b);
		y += 20;
		if (set > now) {
			hm(a, sizeof(a), set - now);
			g_printf(&F8, 8, y, th.acc, "Daylight left %s", a);
		}
	} else {
		g_text(&F8, 8, y, "Sunrise and sunset need a GPS fix", th.dim);
	}
}
static bool trip_key(screen_t *s, int k)
{
	(void)s;
	if (k != 'r' && k != 'R')
		return false;
	ui_confirm("Set the trip computer to zero?", "Reset trip", reset_trip, NULL);
	return true;
}
static int trip_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	a[0] = (ui_act_t){ 'r', "Reset", "Set it to zero" };
	return 1;
}
static void scr_trip_open(void)
{
	memset(&trip, 0, sizeof(trip));
	trip.title = "Trip";
	trip.draw = trip_draw;
	trip.key = trip_key;
	trip.acts = trip_acts;
	trip.tick = ptr_tick;
	ui_push(&trip);
}

// ---- Waypoints ----------------------------------------------------------------------------------------------------
#define WMAX 500
static EXT_BSS struct {
	uint16_t num;
	uint32_t dist;
	char name[NAV_NAME_LEN + 1];
} wl[WMAX];
static int wn;
static nav_view_t wv;

static bool wpt_collect(const nav_wpt_t *w, void *c)
{
	(void)c;
	if (wn >= WMAX)
		return false;
	wl[wn].num = w->number;
	snprintf(wl[wn].name, sizeof(wl[wn].name), "%s", w->name);
	wl[wn].dist = wv.fix ? nav_distance_m(wv.pos.lat, wv.pos.lon, w->lat, w->lon) : 0;
	wn++;
	return true;
}
static int wcmp(const void *a, const void *b)
{
	const uint32_t da = ((const typeof(wl[0]) *)a)->dist, db = ((const typeof(wl[0]) *)b)->dist;
	return da < db ? -1 : da > db;
}
LIST(wlist);
static int wl_count(void *c) { (void)c; return wn; }
static void wl_row(void *c, int i, row_t *r)
{
	(void)c;
	snprintf(r->label, sizeof(r->label), "%s", wl[i].name);
	if (wv.fix)
		fmt_dist(r->value, sizeof(r->value), wl[i].dist);
}
static uint16_t wsel;
LIST(wpage);
static nav_wpt_t wcur;
static int wp_count(void *c) { (void)c; return 6; }
static void wp_row(void *c, int i, row_t *r)
{
	(void)c;
	static const char *const n[] = { "Go to", "Rename", "Delete", "Position", "Height", "Distance" };
	snprintf(r->label, sizeof(r->label), "%s", n[i]);
	if (i == 3)
		fmt_latlon(r->value, sizeof(r->value), wcur.lat, wcur.lon);
	if (i == 4 && wcur.alt_m != NAV_ALT_NONE)
		snprintf(r->value, sizeof(r->value), "%d m", wcur.alt_m);
	else if (i == 4)
		snprintf(r->value, sizeof(r->value), "not known");
	if (i == 5 && wv.fix) {
		char d[16], b[16];
		fmt_dist(d, sizeof(d), nav_distance_m(wv.pos.lat, wv.pos.lon, wcur.lat, wcur.lon));
		fmt_bearing(b, sizeof(b), nav_bearing(wv.pos.lat, wv.pos.lon, wcur.lat, wcur.lon));
		snprintf(r->value, sizeof(r->value), "%s %s", d, b);
	}
	if (i >= 3)
		r->flags = ROW_DIM;
}
static void w_rename(const char *t, void *c)
{
	(void)c;
	app_lock();
	navigate_wpt_rename(wcur.number, t);
	navigate_wpt_find(wcur.number, &wcur);
	app_unlock();
}
static void w_delete(void *c)
{
	(void)c;
	app_lock();
	navigate_wpt_delete(wcur.number);
	app_unlock();
	ui_pop();
	ui_toast("Deleted");
}
static void wp_act(void *c, int i)
{
	(void)c;
	if (i == 0) {
		app_lock();
		navigate_goto_wpt(wcur.number);
		app_unlock();
		ui_pop();
		ui_pop();
		scr_pointer_open();
	} else if (i == 1) {
		ui_edit_text("Rename", wcur.name, NAV_NAME_LEN, ED_UPPER, w_rename, NULL);
	} else if (i == 2) {
		ui_confirm("Delete this waypoint? It leaves every course too.", "Delete", w_delete, NULL);
	}
}
static const char *wp_verb(void *c, int i)
{
	static const char *const v[] = { "Go there", "Rename", "Delete" };
	(void)c;
	return i < 3 ? v[i] : NULL;
}
static const char *opens(void *c, int i) { (void)c; (void)i; return UI_OPEN; }
static void wl_act(void *c, int i)
{
	(void)c;
	wsel = wl[i].num;
	app_lock();
	bool ok = navigate_wpt_find(wsel, &wcur);
	app_unlock();
	if (!ok)
		return;
	list_init(&wpage, wcur.name, wp_count, wp_row, wp_act, NULL);
	wpage.verb = wp_verb;
	list_open(&wpage);
}
static void wl_enter(screen_t *s)
{
	(void)s;
	app_lock();
	navigate_view(&wv);
	wn = 0;
	navigate_wpt_each(wpt_collect, NULL);
	app_unlock();
	if (wv.fix)
		qsort(wl, (size_t)wn, sizeof(wl[0]), wcmp);
}
static void wl_header(void *c, int *y)
{
	(void)c;
	if (!wn)
		*y += 12 * g_wrap(&F6, 8, *y + 2, LCD_W - 16, 3, "To mark one: on the map, press the ball and choose Mark a waypoint.", th.dim) + 8;
}
void scr_waypoints_open(void)
{
	list_init(&wlist, "Waypoints", wl_count, wl_row, wl_act, NULL);
	wlist.verb = opens;
	wlist.header = wl_header;
	wlist.s.enter = wl_enter;
	list_open(&wlist);
}

// ---- Courses ------------------------------------------------------------------------------------------------------
static nav_course_brief_t cl[NAV_COURSE_MAX];
static int cn;
static bool course_collect(const nav_course_brief_t *b, void *c)
{
	(void)c;
	if (cn < NAV_COURSE_MAX)
		cl[cn++] = *b;
	return true;
}
LIST(clist);
static int cl_count(void *c) { (void)c; return cn + 1; }
static void cl_row(void *c, int i, row_t *r)
{
	(void)c;
	if (i == 0) {
		snprintf(r->label, sizeof(r->label), "New course");
		return;
	}
	snprintf(r->label, sizeof(r->label), "%s", cl[i - 1].name);
	snprintf(r->value, sizeof(r->value), "%u points", cl[i - 1].count);
}
static nav_course_t cnew;
static const char *pick_names[WMAX];
static void course_add_pt(int i, void *c);
static void course_pick_next(void)
{
	app_lock();
	navigate_view(&wv);
	wn = 0;
	navigate_wpt_each(wpt_collect, NULL);
	app_unlock();
	if (wn == 0) {
		ui_toast("Mark some waypoints first");
		return;
	}
	for (int i = 0; i < wn; i++)
		pick_names[i] = wl[i].name;
	static char title[32];
	snprintf(title, sizeof(title), "Point %u", (unsigned)cnew.count + 1u);
	ui_pick(title, pick_names, wn, 0, course_add_pt, NULL);
	ui_top()->back = cnew.count >= 2 ? "Done" : "Cancel";
}
static void course_add_pt(int i, void *c)
{
	(void)c;
	if (cnew.count < NAV_COURSE_POINTS)
		cnew.points[cnew.count++] = wl[i].num;
	if (cnew.count >= 2) {
		app_lock();
		uint16_t n = navigate_course_save(&cnew);
		app_unlock();
		if (n)
			cnew.number = n;
	}
	course_pick_next();
}
static void course_named(const char *t, void *c)
{
	(void)c;
	memset(&cnew, 0, sizeof(cnew));
	snprintf(cnew.name, sizeof(cnew.name), "%s", t);
	course_pick_next();
}
static int csel;
static const char *const cacts[] = { "Follow", "Follow in reverse", "Delete" };
static void course_do(int a, void *c)
{
	(void)c;
	app_lock();
	bool ok = true;
	if (a == 0 || a == 1)
		ok = navigate_goto_course(cl[csel].number, a == 1);
	else
		navigate_course_delete(cl[csel].number);
	app_unlock();
	if (a < 2 && ok)
		scr_pointer_open();
	else if (a < 2)
		ui_toast("Needs a fix and its waypoints");
}
static void cl_act(void *c, int i)
{
	(void)c;
	if (i == 0) {
		ui_edit_text("Course name", "", NAV_NAME_LEN, ED_UPPER, course_named, NULL);
		return;
	}
	csel = i - 1;
	ui_pick(cl[csel].name, cacts, 3, 0, course_do, NULL);
}
static void cl_enter(screen_t *s)
{
	(void)s;
	cn = 0;
	app_lock();
	navigate_course_each(course_collect, NULL);
	app_unlock();
}
static const char *cl_verb(void *c, int i) { (void)c; return i ? UI_OPEN : "Make one"; }
static void scr_courses_open(void)
{
	list_init(&clist, "Courses", cl_count, cl_row, cl_act, NULL);
	clist.verb = cl_verb;
	clist.s.enter = cl_enter;
	list_open(&clist);
}

// ---- Messages -----------------------------------------------------------------------------------------------------
static char peers[40][TL_CALL_LEN];
static int npeers;
LIST(mlist);
static void ml_enter(screen_t *s)
{
	(void)s;
	npeers = 0;
	app_lock();
	for (int i = 0; i < msg_count() && npeers < 40; i++) {
		const msg_t *m = msg_at(i);
		const char *who = m->flags & MSG_ALL ? MSG_EVERYONE : m->peer;
		bool seen = false;
		for (int j = 0; j < npeers; j++)
			if (tl_call_equal(peers[j], who))
				seen = true;
		if (!seen)
			snprintf(peers[npeers++], TL_CALL_LEN, "%s", who);
	}
	app_unlock();
}
// Tropo Chat, with the radio or without; a message to everyone in range; a new one to somebody; then those there are, by station
enum { ML_CHAT, ML_ALL, ML_NEW, ML_PEERS };
static int ml_count(void *c) { (void)c; return npeers + ML_PEERS; }
static void ml_row(void *c, int i, row_t *r)
{
	(void)c;
	if (i == ML_CHAT) {
		const int un = chat_unread();
		snprintf(r->label, sizeof(r->label), "Tropo Chat%s", un ? " *" : "");
		if (un) {
			snprintf(r->value, sizeof(r->value), "%d new", un);
			r->flags = ROW_WARN;
		} else {
			snprintf(r->value, sizeof(r->value), "all on this Wi-Fi");
		}
		return;
	}
	if (i == ML_ALL || i == ML_NEW) {
		snprintf(r->label, sizeof(r->label), i == ML_ALL ? "Send to everyone" : "Send to a callsign");
		snprintf(r->value, sizeof(r->value), "%s", i == ML_ALL ? "all in range by radio" : "");
		return;
	}
	const char *p = peers[i - ML_PEERS];
	int unread = 0;
	const msg_t *last = NULL;
	for (int k = 0; k < msg_count(); k++) {
		const msg_t *m = msg_at(k);
		if (!msg_in_thread(m, p))
			continue;
		if (!last)
			last = m;
		unread += (m->flags & MSG_IN) && !(m->flags & MSG_READ);
	}
	snprintf(r->label, sizeof(r->label), "%s%s", msg_to_all(p) ? "Everyone" : p, unread ? " *" : "");
	if (last)
		snprintf(r->value, sizeof(r->value), strlen(last->text) > 18 ? "%.16s.." : "%s", last->text);
	if (unread)
		r->flags = ROW_WARN;
}
static screen_t thread;
static int th_back;			// how many of the newest are below the screen: the ball rolled up goes back through them
static bool th_older;			// there are more above
static void thread_draw(screen_t *s)
{
	(void)s;
	int y = UI_END - 2, skip = th_back;
	th_older = false;
	app_lock();
	for (int k = 0; k < msg_count(); k++) {
		const msg_t *m = msg_at(k);
		if (!msg_in_thread(m, peer_sel) || skip-- > 0)
			continue;
		if (y <= UI_BAR + 10) {
			th_older = true;
			break;
		}
		bool in = m->flags & MSG_IN, all = m->flags & MSG_ALL;
		char st[24] = "";
		if (all)
			snprintf(st, sizeof(st), "%s", in ? m->peer : !m->next_ms ? "sent to everyone" : aprs_waits() ? "waits" : "sending");
		else if (!in)
			snprintf(st, sizeof(st), "%s", m->flags & MSG_ACKED ? "delivered" : m->flags & MSG_FAILED ? "not delivered" : aprs_waits() ? "waits" : "sending");
		int lines = (int)strlen(m->text) / 34 + 1;
		int h = lines * 12 + 16;
		y -= h + 4;
		int x = in ? 6 : 60;
		g_fill(x, y, 254, h, in ? th.panel : th.sel);
		g_wrap(&F6, x + 4, y + 3, 246, lines, m->text, in ? th.fg : th.selfg);
		char t[16];
		app_fmt_time(m->time, t, sizeof(t));
		g_printf(&F5, x + 4, y + h - 10, in ? th.dim : th.selfg, "%s %s", t, st);
	}
	app_unlock();
}
static void reply_done(const char *t, void *c)
{
	(void)c;
	if (t[0] && !msg_send(peer_sel, t))
		ui_toast("Set your callsign under Radio");
}
static bool th_all(void) { return msg_to_all(peer_sel); }
static const char *th_title(void) { return th_all() ? "To everyone" : peer_sel; }
static void write_to_peer(void)
{
	th_back = 0;
	ui_edit_hint(th_all() ? "Everyone in range on the link gets it" : "Type the message");
	ui_edit_verb(th_all() ? "Send to all" : "Send");
	ui_edit_text(th_title(), "", MSG_TEXT, ED_TEXT, reply_done, NULL);	// (its title stays: to can be what was just typed, and is gone by then)
}
static bool thread_key(screen_t *s, int k)
{
	(void)s;
	if (k == K_OK) {
		write_to_peer();
		return true;
	}
	if (k == K_UP || k == K_DOWN) {
		if (k == K_UP ? th_older : th_back > 0)
			th_back += k == K_UP ? 1 : -1;
		return true;
	}
	return false;
}
static int thread_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	a[0] = th_all() ? (ui_act_t){ K_OK, "Write to all", "Write to everyone" } : (ui_act_t){ K_OK, "Write", "Write to them" };
	a[1] = (ui_act_t){ UI_UD, "Older", "Older and newer ones" };
	return th_older || th_back ? 2 : 1;
}
static bool thread_touch(screen_t *s, int how, int x, int y)
{
	static int rest;
	(void)x;
	if (how != UI_DRAG)
		return false;
	for (rest += y; rest >= 30; rest -= 30)
		(void)thread_key(s, K_UP);
	for (; rest <= -30; rest += 30)
		(void)thread_key(s, K_DOWN);
	return true;
}
static void thread_open(const char *peer)
{
	snprintf(peer_sel, sizeof(peer_sel), "%s", msg_to_all(peer) ? MSG_EVERYONE : peer);
	msg_mark_read(peer_sel);
	memset(&thread, 0, sizeof(thread));
	thread.title = th_title();
	thread.draw = thread_draw;
	thread.key = thread_key;
	thread.acts = thread_acts;
	thread.touch = thread_touch;
	thread.tick = ptr_tick;
	th_back = 0;
	ui_push(&thread);
}
static void to_done(const char *t, void *c)
{
	(void)c;
	if (t[0])
		scr_compose(t);
}
static void ml_act(void *c, int i)
{
	(void)c;
	if (i == ML_CHAT) {
		scr_chat_open();
	} else if (i == ML_ALL) {
		scr_compose(MSG_EVERYONE);
	} else if (i == ML_NEW) {
		ui_edit_hint("Their callsign, like ZL1ABC-7");
		ui_edit_verb("Next");
		ui_edit_text("To (callsign)", "", 9, ED_UPPER, to_done, NULL);
	} else {
		thread_open(peers[i - ML_PEERS]);
	}
}
static const char *ml_verb(void *c, int i) { (void)c; return i == ML_NEW || i == ML_ALL ? "Write" : UI_OPEN; }
void scr_messages_open(void)
{
	list_init(&mlist, "Messages", ml_count, ml_row, ml_act, NULL);
	mlist.verb = ml_verb;
	mlist.s.enter = ml_enter;
	mlist.s.tick = ptr_tick;
	list_open(&mlist);
}
void scr_compose(const char *to)
{
	thread_open(to);
	write_to_peer();
}

// From the main loop: a message that has just come puts the screen on, and says who it is from
void scr_messages_poll(void)
{
	static int was = -1;
	const int now = msg_unread();
	char from[TL_CALL_LEN] = "";
	bool all = false;
	if (was >= 0 && now > was) {
		app_lock();
		for (int i = 0; i < msg_count() && !from[0]; i++)
			if ((msg_at(i)->flags & (MSG_IN | MSG_READ)) == MSG_IN) {
				snprintf(from, sizeof(from), "%s", msg_at(i)->peer);
				all = msg_at(i)->flags & MSG_ALL;
			}
		app_unlock();
		ui_wake();
		if (from[0] && (ui_top() != &thread || !tl_call_equal(all ? MSG_EVERYONE : from, peer_sel)))
			ui_toast(all ? "%s to everyone" : "Message from %s", from);
	}
	was = now;
}

// ---- Stations heard -----------------------------------------------------------------------------------------------
LIST(slist);
static int sl_count(void *c) { (void)c; return sta_count(); }
static void sl_row(void *c, int i, row_t *r)
{
	(void)c;
	const station_t *s = sta_at(i);
	nav_view_t v;
	navigate_view(&v);
	snprintf(r->label, sizeof(r->label), "%s%s", s->call, s->top == TL_L_SHARED ? "" : " (fast)");
	if (s->pos && v.fix) {
		char d[16], b[16];
		fmt_dist(d, sizeof(d), nav_distance_m(v.pos.lat, v.pos.lon, s->lat, s->lon));
		fmt_bearing(b, sizeof(b), nav_bearing(v.pos.lat, v.pos.lon, s->lat, s->lon));
		snprintf(r->value, sizeof(r->value), "%s %s", d, b);
	} else {
		app_fmt_ago(s->ms, r->value, sizeof(r->value));
	}
	if (hw_ms() - s->ms > 15 * 60000u)
		r->flags = ROW_DIM;
}
static station_t scur;		// the one whose menu is open, as it was then: the list moves each time that another is heard
static void st_do(int a, void *c)
{
	(void)c;
	const station_t *s = &scur;
	if (a == 0) {
		scr_compose(s->call);
	} else if (a == 1) {
		scr_voice_to(s->call);
	} else if (a == 2) {
		char call[TL_CALL_LEN];
		snprintf(call, sizeof(call), "%s", s->call);
		scr_map_show_station(call);	// the APRS map on it, picked
	} else if (a == 3 && s->pos) {
		app_lock();
		navigate_goto_point(s->lat, s->lon, s->call);
		app_unlock();
		scr_pointer_open();
	} else if (a == 4) {
		static char txt[400];
		char ll[32] = "no position", ago[24];
		if (s->pos)
			fmt_latlon(ll, sizeof(ll), s->lat, s->lon);
		app_fmt_ago(s->ms, ago, sizeof(ago));
		snprintf(txt, sizeof(txt), "%s\nHeard %s at %d dBm\n%s\n%s\nRadio: %s\n%s", s->call, ago, s->rssi, ll,
			 s->comment, s->top != TL_L_SHARED ? "has the fast levels" : BAND_HAS_DM32 ?
			 "shared level only (a DM-32UV, or a T-Deck not heard fast yet)" : "not heard fast yet",
			 s->wx ? "Sends weather" : "");
		ui_info(s->call, txt);
	}
}
static const char *const sacts[] = { "Message", "Voice memo", "Show on the APRS map", "Go to", "Details" };
static void sl_act(void *c, int i)
{
	(void)c;
	app_lock();
	const station_t *s = sta_at(i);
	if (s)
		scur = *s;
	app_unlock();
	if (s)
		ui_pick(scur.call, sacts, 5, 0, st_do, NULL);
}
void scr_station_open(const char *call)	// what can be done with one of them (from the map)
{
	int at = -1;
	app_lock();
	for (int i = 0; i < sta_count() && at < 0; i++)
		if (tl_call_equal(sta_at(i)->call, call))
			at = i;
	app_unlock();
	if (at >= 0)
		sl_act(NULL, at);
}
void scr_stations_open(void)
{
	list_init(&slist, "Stations heard", sl_count, sl_row, sl_act, NULL);
	slist.verb = opens;
	slist.s.tick = ptr_tick;
	list_open(&slist);
}

// ---- Weather ------------------------------------------------------------------------------------------------------
static screen_t wxs;
static void wx_draw(screen_t *s)
{
	(void)s;
	nav_view_t v;
	navigate_view(&v);
	weather_t w;
	weather_here_t here = { .pos = v.fix, .lat = v.pos.lat, .lon = v.pos.lon,
				.alt_m = v.fix && v.pos.alt_m != NAV_ALT_NONE ? v.pos.alt_m : WEATHER_ALT_NONE };
	int y = UI_BAR + 8;
	if (!weather_get(&w, hw_ms(), &here)) {
		g_wrap(&F8, 8, y, LCD_W - 16, 6,
		       "No reading. The T-Deck takes the weather from APRS weather stations it hears on the channel "
		       "(the nearest within 30 km, under 30 minutes old), and from a Kestrel DROP: its own, or a tablet's.", th.dim);
		return;
	}
	if (w.temp_c10 != WEATHER_TEMP_NONE)
		g_printf(&F16, 8, y, th.fg, "%d.%d" DEG "C", w.temp_c10 / 10, abs(w.temp_c10 % 10));
	y += 40;
	if (w.rh10 != WEATHER_U16_NONE)
		g_printf(&F8, 8, y, th.fg, "Humidity %u%%", w.rh10 / 10);
	y += 20;
	if (w.press_hpa10)
		g_printf(&F8, 8, y, th.fg, "Pressure here %u.%u hPa", w.press_hpa10 / 10, w.press_hpa10 % 10);
	y += 20;
	if (w.baro_hpa10)
		g_printf(&F8, 8, y, th.fg, "Baro (sea level) %u.%u hPa", w.baro_hpa10 / 10, w.baro_hpa10 % 10);
	y += 20;
	if (w.wind_dms != WEATHER_U16_NONE)
		g_printf(&F8, 8, y, th.fg, "Wind %u.%u m/s from %03u" DEG, w.wind_dms / 10, w.wind_dms % 10,
			 w.wind_from == WEATHER_U16_NONE ? 0 : w.wind_from);
	y += 24;
	char ago[24], d[16];
	app_fmt_ago(w.ms, ago, sizeof(ago));
	if (w.dist_m != WEATHER_DIST_NONE) {
		fmt_dist(d, sizeof(d), w.dist_m);
		g_printf(&F8, 8, y, th.acc, "%s, %s, %s", w.call[0] ? w.call : "Sensor", d, ago);
	} else {
		g_printf(&F8, 8, y, th.acc, "%s, %s", w.call[0] ? w.call : "Sensor", ago);
	}
}
void scr_weather_open(void)
{
	memset(&wxs, 0, sizeof(wxs));
	wxs.title = "Weather";
	wxs.draw = wx_draw;
	wxs.tick = ptr_tick;
	ui_push(&wxs);
}

// ---- Radio --------------------------------------------------------------------------------------------------------
LIST(rlist);
enum { R_ON, R_CALL, R_SSID, R_FREQ, R_POWER, R_CALLING, R_TOP, R_BEACON, R_BTEXT, R_BNOW, R_HEAD2, R_BAND, R_TRIM,
       R_HEAD3, R_STATE, R_NOISE, R_LAST, R_COUNT, R_PEERS, R_N };
static int rl_count(void *c) { (void)c; return R_N; }
static void rl_row(void *c, int i, row_t *r)
{
	(void)c;
	static const char *const n[R_N] = { "Radio", "Callsign", "SSID", "Frequency", "Power", "Calling level",
					    "Fastest level", "Position beacon", "Beacon text", "Send position now",
					    "Hardware", "Radio inside", "Frequency trim", "Now", "State", "Noise", "Last heard",
					    "Packets", "Stations and levels" };
	snprintf(r->label, sizeof(r->label), "%s", n[i]);
	switch (i) {
	case R_ON: snprintf(r->value, sizeof(r->value), "%s", S.radio_on ? "On" : "Off"); break;
	case R_CALL: snprintf(r->value, sizeof(r->value), "%s", S.call[0] ? S.call : "not set"); if (!S.call[0]) r->flags = ROW_WARN; break;
	case R_SSID: snprintf(r->value, sizeof(r->value), "%u", S.ssid); break;
	case R_FREQ: {
		// the channel, and whether it is the band plan's default for the link
		char f[16], d[16];
		fmt_freq_mhz(f, sizeof(f), S.freq_hz);
		fmt_freq_mhz(d, sizeof(d), FREQ_DEFAULT_HZ);
		if (S.freq_hz == FREQ_DEFAULT_HZ)
			snprintf(r->value, sizeof(r->value), "%s MHz (default)", f);
		else
			snprintf(r->value, sizeof(r->value), "%s MHz (not %s)", f, d);
		break;
	}
	case R_POWER: snprintf(r->value, sizeof(r->value), app_bench() ? "-9 dBm (bench)" : "%d dBm", S.power_dbm); break;
	case R_CALLING: snprintf(r->value, sizeof(r->value), "%s", calling_short(S.calling)); break;
	case R_TOP: snprintf(r->value, sizeof(r->value), "%s", tl_levels[S.top].name); break;
	case R_BEACON: if (S.beacon_min) snprintf(r->value, sizeof(r->value), "every %u min", S.beacon_min); else snprintf(r->value, sizeof(r->value), "Off"); break;
	case R_BTEXT: snprintf(r->value, sizeof(r->value), "%.16s", S.beacon_text); break;
	case R_HEAD2: case R_HEAD3: r->flags = ROW_HEAD; break;
	case R_BAND: snprintf(r->value, sizeof(r->value), "%s", deck_names[app_deck()]); break;
	case R_TRIM: snprintf(r->value, sizeof(r->value), "%+d.%02d ppm", S.trim_cppm / 100, abs(S.trim_cppm % 100)); break;
	case R_STATE: snprintf(r->value, sizeof(r->value), "%s", !R.present ? "no radio" : (R.err[0] ? R.err : (S.radio_on ? "listening" : "off"))); r->flags = ROW_DIM; break;
	case R_NOISE: snprintf(r->value, sizeof(r->value), "%d dBm", R.noise); r->flags = ROW_DIM; break;
	case R_LAST:
		if (R.rx_count)
			snprintf(r->value, sizeof(r->value), "%d dBm, %s", R.last_rssi, tl_levels[R.last_level].name);
		else
			snprintf(r->value, sizeof(r->value), "nothing yet");
		r->flags = ROW_DIM;
		break;
	case R_COUNT: snprintf(r->value, sizeof(r->value), "%lu out, %lu in", (unsigned long)R.tx_count, (unsigned long)R.rx_count); r->flags = ROW_DIM; break;
	default: break;
	}
}
static void set_call(const char *t, void *c)
{
	(void)c;
	char base[8] = "";
	int n = 0;
	for (const char *p = t; *p && *p != '-' && n < 6; p++)
		if ((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9'))
			base[n++] = *p;
	base[n] = 0;
	snprintf(S.call, sizeof(S.call), "%s", base);
	const char *d = strchr(t, '-');
	if (d)
		S.ssid = (uint8_t)(atoi(d + 1) & 15);
	settings_save();
	radio_reconfigure();
}
static void set_ssid(int32_t v, void *c) { (void)c; S.ssid = (uint8_t)v; settings_save(); radio_reconfigure(); }
static void set_freq(int32_t v, void *c)
{
	(void)c;
	uint32_t hz = (uint32_t)v * 100u;
	if (!freq_ok(hz)) {
		ui_toast("It has to be %s", FREQ_RANGE_TEXT);
		return;
	}
	S.freq_hz = hz;
	settings_save();
	radio_reconfigure();
}
static void set_power(int32_t v, void *c) { (void)c; S.power_dbm = (int8_t)v; settings_save(); radio_reconfigure(); }
static void set_trim(int32_t v, void *c) { (void)c; S.trim_cppm = (int16_t)v; settings_save(); radio_reconfigure(); }
static void set_btext(const char *t, void *c) { (void)c; snprintf(S.beacon_text, sizeof(S.beacon_text), "%s", t); settings_save(); }
// The channel: the band plan's frequencies first, then tuning in 12.5 kHz steps with the trackball, or typing
static char freq_items[FREQ_SPOTS + 1][48];
static const char *freq_names[FREQ_SPOTS + 1];
static void pick_freq(int i, void *c)
{
	(void)c;
	if (i >= 0 && i < FREQ_SPOTS)
		set_freq((int32_t)(freq_spots[i].hz / 100u), NULL);
	else if (i == FREQ_SPOTS)
		ui_edit_num("Frequency", (int32_t)(S.freq_hz / 100), (int32_t)(FREQ_MIN / 100), (int32_t)(FREQ_MAX / 100), 125, 4, "MHz",
			    set_freq, NULL);
}
static void open_freq(void)
{
	int sel = FREQ_SPOTS;
	for (int i = 0; i < FREQ_SPOTS; i++) {
		char f[16];
		fmt_freq_mhz(f, sizeof(f), freq_spots[i].hz);
		snprintf(freq_items[i], sizeof(freq_items[i]), "%s MHz: %s", f, freq_spots[i].what);
		freq_names[i] = freq_items[i];
		if (freq_spots[i].hz == S.freq_hz)
			sel = i;
	}
	snprintf(freq_items[FREQ_SPOTS], sizeof(freq_items[FREQ_SPOTS]), "Tune or type another");
	freq_names[FREQ_SPOTS] = freq_items[FREQ_SPOTS];
	ui_pick("Frequency", freq_names, FREQ_SPOTS + 1, sel, pick_freq, NULL);	// New Zealand's band plan's, then any
}
static const char *calling_names[CALLING_MAX];
static void set_calling(int i, void *c)
{
	(void)c;
	if (i < 0 || i >= CALLING_N)
		return;
	S.calling = calling_levels[i];
	settings_save();
	radio_reconfigure();
	// a reminder each time one of them is chosen
	if (tl_wide(S.calling))
		ui_toast(BAND_HAS_DM32 ? "No DM-32UV hears this; about 150 kHz wide" : "About 150 kHz wide, and close range");
	else if (BAND_HAS_DM32 && S.calling != TL_L_SHARED)
		ui_toast(CALLING_NO_DM32 ": LilyGO radios only");
}
static const char *top_names[TL_LADDER_FAST_LEN];
static void set_top(int i, void *c)
{
	(void)c;
	if (i < 0 || i >= TL_LADDER_FAST_LEN)
		return;
	S.top = tl_ladder[TL_LADDER_FAST + i];
	settings_save();
	radio_reconfigure();
	if (top_note(S.top))	// a wide level: more than a 25 kHz channel
		ui_toast("%s", top_note(S.top));
}
// Which T-Deck it is: its radio is for one band or for the other, and nothing on the board tells which
static void set_deck(int i, void *c)
{
	(void)c;
	const int was = app_deck();
	app_set_deck(i);
	if (i != was) {
		char f[16];
		fmt_freq_mhz(f, sizeof(f), S.freq_hz);
		ui_toast(i == DECK_BENCH ? "On %s MHz, at -9 dBm: for tests only" : "On %s MHz now", f);
	}
}
static const char *const beacon_names[] = { "Off", "Every 2 minutes", "Every 5 minutes", "Every 10 minutes", "Every 30 minutes" };
static const uint8_t beacon_min[] = { 0, 2, 5, 10, 30 };
static void set_beacon(int i, void *c) { (void)c; S.beacon_min = beacon_min[i]; settings_save(); }
static void peers_info(void)
{
	static char txt[900];
	int o = 0;
	o += snprintf(txt + o, sizeof(txt) - (size_t)o, "The level each station last asked for:\n");
	app_lock();
	for (unsigned i = 0; i < TL_MAX_PEERS && o < 825; i++) {
		const tl_peer_t *p = &LINK.peers[i];
		if (!p->used || !p->heard_ms)
			continue;
		o += snprintf(txt + o, sizeof(txt) - (size_t)o, "%s: %s, top %s, %d dBm%s\n", p->call, tl_levels[p->level].name,
			      tl_levels[p->top].name, p->rssi, tl_peer_way(p));
	}
	app_unlock();
	ui_info("Levels", txt);
}
static void rl_act(void *c, int i)
{
	(void)c;
	switch (i) {
	case R_ON: S.radio_on = !S.radio_on; settings_save(); break;
	case R_CALL: ui_edit_text("Your callsign", S.call, 6, ED_UPPER, set_call, NULL); break;
	case R_SSID: ui_edit_num("SSID", S.ssid, 0, 15, 1, 0, "", set_ssid, NULL); break;
	case R_FREQ: open_freq(); break;
	case R_POWER: ui_edit_num("Power", S.power_dbm, -9, 22, 1, 0, "dBm (22 = 160 mW)", set_power, NULL); break;
	case R_CALLING:
		for (int k = 0; k < CALLING_N; k++)
			calling_names[k] = calling_name(calling_levels[k]);
		ui_pick("Calling level", calling_names, CALLING_N, calling_index(S.calling), set_calling, NULL);
		break;
	case R_TOP: {
		for (int k = 0; k < TL_LADDER_FAST_LEN; k++)
			top_names[k] = tl_levels[tl_ladder[TL_LADDER_FAST + k]].name;
		int at = tl_rung(S.top) - TL_LADDER_FAST;
		ui_pick("Fastest level", top_names, TL_LADDER_FAST_LEN, at < 0 ? 0 : at, set_top, NULL);
		break;
	}
	case R_BEACON: ui_pick("Position beacon", beacon_names, 5, 0, set_beacon, NULL); break;
	case R_BTEXT: ui_edit_text("Beacon text", S.beacon_text, 35, ED_TEXT, set_btext, NULL); break;
	case R_BNOW: {
		nav_view_t v;
		app_lock();
		navigate_view(&v);
		app_unlock();
		const char *const no = !S.call[0] ? "Set your callsign first" : aprs_waits() ? aprs_waits() : v.fix ? NULL : "No GPS fix to send";
		if (!no)
			aprs_beacon_now();
		ui_toast("%s", no ? no : "Position sent");
		break;
	}
	case R_BAND: ui_pick("Which T-Deck", deck_names, DECK_N, app_deck(), set_deck, NULL); break;
	case R_TRIM: ui_edit_num("Trim (+ runs high)", S.trim_cppm, -2000, 2000, 5, 2, "ppm", set_trim, NULL); break;
	case R_PEERS: peers_info(); break;
	default: break;
	}
}
// The same, asked at the first start: the two kinds are sold under one name and look alike, and either would send on the other's band
static const char *rl_verb(void *c, int i)
{
	(void)c;
	switch (i) {
	case R_ON: return S.radio_on ? UI_TURN_OFF : UI_TURN_ON;
	case R_BNOW: return "Send";
	case R_PEERS: return UI_OPEN;
	case R_STATE: case R_NOISE: case R_LAST: case R_COUNT: return NULL;
	default: return "Change";
	}
}
LIST(dkl);
static int dk_count(void *c) { (void)c; return 2; }
static void dk_row(void *c, int i, row_t *r)
{
	(void)c;
	snprintf(r->label, sizeof(r->label), "%s", deck_names[i]);
	snprintf(r->value, sizeof(r->value), "%s", i == DECK_433 ? "with DM-32UVs" : "865 MHz link");
}
static void dk_act(void *c, int i)
{
	ui_pop();
	set_deck(i, c);
}
static void dk_header(void *c, int *y)
{
	(void)c;
	*y += 4 + 16 * g_wrap(&F8, 8, *y + 4, LCD_W - 16, 4, "Which radio is in this T-Deck? It was sold as one of these.", th.fg);
	*y += 10 + 12 * g_wrap(&F6, 8, *y + 4, LCD_W - 16, 5, "Radios on different bands can't hear each other, and one that is set to the wrong one hardly gets out. It can be changed "
			       "later: Radio > Radio inside.", th.dim);
}
static void dk_tick(screen_t *s)
{
	(void)s;
	if (D.asked)			// a tablet on the cable said it meanwhile
		ui_pop();
}
void scr_deck_ask(void)
{
	list_init(&dkl, "Before you start", dk_count, dk_row, dk_act, NULL);
	dkl.header = dk_header;
	dkl.s.tick = dk_tick;
	dkl.s.back = "Later";
	list_open(&dkl);
	dkl.s.sel = app_deck() == DECK_433 ? 0 : 1;
}
void scr_radio_open(void)
{
	list_init(&rlist, "Radio", rl_count, rl_row, rl_act, NULL);
	rlist.verb = rl_verb;
	rlist.s.tick = ptr_tick;
	list_open(&rlist);
}

// ---- Settings -----------------------------------------------------------------------------------------------------
LIST(setl);
enum { S_KEYS, S_BRIGHT, S_OFF, S_KB, S_NIGHT, S_BEEP, S_TOUCH, S_WIFI, S_TABLET, S_WX, S_LAYER, S_HEAD, S_SD, S_MAP, S_AERIAL, S_WORLD, S_NAMES, S_DELMSG, S_ABOUT, S_N };
static int set_count(void *c) { (void)c; return S_N; }
static void set_row(void *c, int i, row_t *r)
{
	(void)c;
	static const char *const n[S_N] = { "How the controls work", "Brightness", "Screen off after", "Keyboard light", "Night colors", "Beep for messages", "Touch screen", "Wi-Fi",
					    "Tablet or Pi", "APRS weather", "Map shows", "Storage", "microSD card", "Map pack",
					    "Aerial photos", "World map", "Place names", "Delete all messages", "About" };
	snprintf(r->label, sizeof(r->label), "%s", n[i]);
	switch (i) {
	case S_BRIGHT: snprintf(r->value, sizeof(r->value), "%u", S.brightness); break;
	case S_OFF: snprintf(r->value, sizeof(r->value), "%s", ui_off_names[ui_off()]); break;
	case S_KB: snprintf(r->value, sizeof(r->value), "%s", S.kb_light ? "On" : "Off"); break;
	case S_NIGHT: snprintf(r->value, sizeof(r->value), "%s", S.night ? "On" : "Off"); break;
	case S_BEEP: snprintf(r->value, sizeof(r->value), "%s", S.beep_msg ? "On" : "Off"); break;
	case S_TOUCH:
		snprintf(r->value, sizeof(r->value), "%s", !hw_touch_there() ? "none found" : ui_fingers() ? "On" : "Off");
		r->flags = hw_touch_there() ? 0 : ROW_DIM;
		break;
	case S_WIFI: net_line(r->value, sizeof(r->value)); break;
	case S_TABLET: tablet_line(r->value, sizeof(r->value)); break;
	case S_WX: snprintf(r->value, sizeof(r->value), "%s", S.aprs_wx == 0 ? "Off" : (S.aprs_wx == 1 ? "All" : "Own call")); break;
	case S_HEAD: r->flags = ROW_HEAD; break;
	case S_SD:
		if (hw_sd_there())
			snprintf(r->value, sizeof(r->value), "%lu MB free", (unsigned long)(hw_sd_free() / 1000000));
		else
			snprintf(r->value, sizeof(r->value), "%s", hw_sd_why());
		r->flags = ROW_DIM;
		break;
	case S_LAYER: snprintf(r->value, sizeof(r->value), "%s", map_layer_name()); break;
	case S_MAP: snprintf(r->value, sizeof(r->value), "%.24s", hw_sd_there() ? map_info() : "no card"); r->flags = ROW_DIM; break;
	case S_AERIAL: snprintf(r->value, sizeof(r->value), "%.24s", hw_sd_there() ? map_aerial_info() : "no card"); r->flags = ROW_DIM; break;
	case S_WORLD: snprintf(r->value, sizeof(r->value), "%.24s", hw_sd_there() ? map_world_info() : "no card"); r->flags = ROW_DIM; break;
	case S_NAMES:
		snprintf(r->value, sizeof(r->value), "%s", map_names() > 0 ? "On" : !map_names() ? "Off" : hw_sd_there() ? "no maps/names.tnm" : "no card");
		r->flags = map_names() < 0 ? ROW_DIM : 0;
		break;
	default: break;
	}
}
static void set_bright(int32_t v, void *c) { (void)c; S.brightness = (uint8_t)v; hw_backlight(S.brightness); settings_save(); }
static void set_off(int i, void *c) { (void)c; ui_set_off(i); }
static void del_msgs(void *c) { (void)c; msg_delete_all(); ui_toast("Messages deleted"); }
static void set_act(void *c, int i)
{
	(void)c;
	switch (i) {
	case S_KEYS: scr_controls_open(); return;
	case S_TOUCH:
		if (hw_touch_there())
			ui_set_fingers(!ui_fingers());
		return;
	case S_BRIGHT: ui_edit_num("Brightness", S.brightness, 1, 16, 1, 0, "", set_bright, NULL); return;
	case S_OFF: ui_pick("Screen off after", ui_off_names, UI_OFF_N, ui_off(), set_off, NULL); return;
	case S_KB: S.kb_light = S.kb_light ? 0 : 127; hw_kb_light(S.kb_light); break;
	case S_NIGHT: S.night = !S.night; gfx_theme(S.night); break;
	case S_BEEP: S.beep_msg = !S.beep_msg; break;
	case S_WIFI: scr_wifi_open(); return;
	case S_TABLET: scr_tablet_open(); return;
	case S_WX: S.aprs_wx = (uint8_t)((S.aprs_wx + 1) % 3); app_wx_sources(); break;
	case S_LAYER: map_toggle_layer(); return;
	case S_NAMES: map_names_toggle(); return;
	case S_DELMSG: ui_confirm("Delete every message?", "Delete", del_msgs, NULL); return;
	case S_ABOUT: scr_about_open(); return;
	default: return;
	}
	settings_save();
}
static const char *set_verb(void *c, int i)
{
	(void)c;
	switch (i) {
	case S_KB: return S.kb_light ? UI_TURN_OFF : UI_TURN_ON;
	case S_NIGHT: return S.night ? UI_TURN_OFF : UI_TURN_ON;
	case S_BEEP: return S.beep_msg ? UI_TURN_OFF : UI_TURN_ON;
	case S_TOUCH: return !hw_touch_there() ? NULL : ui_fingers() ? UI_TURN_OFF : UI_TURN_ON;
	case S_NAMES: return map_names() < 0 ? NULL : map_names() ? UI_TURN_OFF : UI_TURN_ON;
	case S_KEYS: case S_WIFI: case S_TABLET: case S_ABOUT: return UI_OPEN;
	case S_SD: case S_MAP: case S_AERIAL: case S_WORLD: return NULL;
	case S_DELMSG: return "Delete";
	default: return "Change";
	}
}
void scr_settings_open(void)
{
	list_init(&setl, "Settings", set_count, set_row, set_act, NULL);
	setl.verb = set_verb;
	list_open(&setl);
}

// ---- About --------------------------------------------------------------------------------------------------------
void scr_about_open(void)
{
	static char txt[1400];
	snprintf(txt, sizeof(txt),
		 APP_NAME " " APP_VERSION " for the LilyGO T-Deck and T-Deck Plus.\n"
		 "%s The speed header of each burst and the receiver's choice of level set the speed of the next.\n\n"
		 "Maps: Topo50 and Topo250, sourced from Toitu Te Whenua LINZ, CC BY 4.0. The names over them: LINZ's, and the huts Department of Conservation's, CC BY 4.0.\n"
		 "Navigation, APRS formats and weather: Tropo, Tramper Nav Basic and RadioFoundry, MIT.\n"
		 "Fonts: Spleen by Frederic Cambus (BSD-2-Clause); JetBrains Mono (OFL-1.1).\n"
		 "This firmware: MIT.\n\n"
		 "How the controls work: Settings has a page on it.\n\n"
		 "Carry a map and compass in the hills.",
		 BAND_HAS_DM32 ? "Talks to DM-32UVs running Tropo on the shared level, and faster to other LilyGO radios." :
		 "Talks to LilyGO radios with an 868/915 MHz radio in them and Tropo on it.");
	ui_info("About", txt);
}
