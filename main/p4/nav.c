// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The Navigate tab: going somewhere (the pointer), waypoints, courses, the track, the trip computer, the compass
#include "p4app.h"
#include "compass.h"
#include "navigate/nav_geo.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEG2RAD 0.017453293f

static void every_second(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 500u) {
		t = hw_ms();
		ui_dirty();
	}
}

// ---- The tab ------------------------------------------------------------------------------------------------------
enum { N_GOING = 1, N_STOP, N_WPTS, N_COURSES, N_MARK, N_START, N_TRAC, N_REC, N_TRIP, N_CLEAR, N_SPACING, N_NORTH,
      N_VAR,
       N_COMPASS, N_POINTER, N_STARS, N_GPS };

static void nav_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	here(&v);
	char b[64], c[64];
	if (v.target.kind != NAV_TARGET_NONE) {
		snprintf(b, sizeof(b), "Going to %s", v.target.name);
		fmt_away(c, sizeof(c), &v, v.target.lat, v.target.lon);
		ui_card();
		ui_row(N_GOING, 0, &(row_t){ .icon = IC_GOTO, .label = b, .sub = c[0] ? c : "Waiting for a GPS fix",
					    .flags = R_NEXT });
		ui_row(N_STOP, 0, &(row_t){ .icon = IC_STOP, .label = "Stop going there" });
		ui_card_end();
		ui_space(14);
	}
	ui_card();
	snprintf(b, sizeof(b), "%u", v.wpt_count);
	ui_row(N_WPTS, 0, &(row_t){ .icon = IC_PIN, .label = "Waypoints", .value = b, .flags = R_NEXT });
	snprintf(c, sizeof(c), "%u", v.course_count);
	ui_row(N_COURSES, 0, &(row_t){ .icon = IC_ROUTE, .label = "Courses", .value = c, .flags = R_NEXT });
	ui_row(N_MARK, 0, &(row_t){ .icon = IC_PIN_ADD, .label = "Mark a waypoint here" });
	char g[40];
	gps_line(g, sizeof(g));
	ui_row(N_GPS, 0, &(row_t){ .icon = IC_SATELLITE, .label = "GPS status", .sub = g, .flags = R_NEXT });
	ui_row(N_STARS, 0, &(row_t){ .icon = IC_STAR, .label = "Star fix", .sub = "Where you are, by the stars", .flags = R_NEXT });
	ui_card_end();
	ui_head("On the way back");
	ui_card();
	ui_row(N_START, 0, &(row_t){ .icon = IC_FLAG, .label = "Back to the start",
				    .sub = "Straight to where the track began", .flags = R_NEXT });
	ui_row(N_TRAC, 0, &(row_t){ .icon = IC_UNDO, .label = "TracBack", .sub = "Back along the way you came",
				   .flags = R_NEXT });
	ui_card_end();
	ui_head("Track");
	ui_card();
	ui_row(N_REC, 0, &(row_t){ .icon = IC_RECORD, .label = "Record the track",
				   .sub = !v.log_on ? "Off until the radio restarts" : v.gps_lock ? "Recording" :
					   "Waiting for a good GPS fix",
				   .flags = (uint16_t)(R_SWITCH | (v.log_on ? R_ON : 0)) });
	ui_row(N_TRIP, 0, &(row_t){ .icon = IC_TRIP, .label = "Trip computer", .flags = R_NEXT });
	snprintf(b, sizeof(b), "%lu points", (unsigned long)v.points);
	ui_row(N_CLEAR, 0, &(row_t){ .icon = IC_TRASH, .label = "Clear the track", .value = b });
	ui_card_end();
	ui_head("Settings");
	ui_card();
	snprintf(b, sizeof(b), "%u m", v.set.log_m);
	ui_row(N_SPACING, 0, &(row_t){ .label = "A track point every", .value = b, .flags = R_NEXT });
	ui_row(N_NORTH, 0, &(row_t){ .label = "Magnetic bearings",
				    .flags = (uint16_t)(R_SWITCH | (v.set.magnetic ? R_ON : 0)) });
	snprintf(c, sizeof(c), "%d" DEG "%s", abs(v.set.variation), v.set.variation >= 0 ? "E" : "W");
	ui_row(N_VAR, 0, &(row_t){ .label = "Magnetic variation", .value = c, .flags = R_NEXT });
	ui_row(N_COMPASS, 0, &(row_t){ .label = "Compass", .value = !hw_motion_present() ? "none found" : P4.calibrated ?
				      "calibrated" : "calibrate it",
				       .flags = R_NEXT });
	ui_card_end();
}

static void clear_track(void *c)
{
	(void)c;
	app_lock();
	navigate_track_clear();
	app_unlock();
	ui_toast("Track cleared");
}
static void reset_trip(void *c) { (void)c; app_lock(); navigate_trip_reset(); app_unlock(); ui_toast("Trip reset"); }

static void set_spacing(int32_t n, void *c)
{
	(void)c;
	nav_view_t v;
	here(&v);
	v.set.log_m = (uint8_t)n;
	app_lock();
	navigate_set_settings(&v.set);
	app_unlock();
}

static void set_var(int32_t n, void *c)
{
	(void)c;
	nav_view_t v;
	here(&v);
	v.set.variation = (int8_t)n;
	app_lock();
	navigate_set_settings(&v.set);
	app_unlock();
}

static void var_menu(int i, void *c)
{
	(void)c;
	nav_view_t v;
	if (i == 1) {
		here(&v);
		ui_edit_num("Variation, east is +", v.set.variation, -60, 60, 1, 0, "degrees", set_var, NULL);
		return;
	}
	here(&v);
	int32_t lat = v.pos.lat ? v.pos.lat : P4.lat, lon = v.pos.lat ? v.pos.lon : P4.lon;
	if (!lat) {
		ui_toast("Needs a GPS fix first");
		return;
	}
	int d = (int)lroundf(wmm_declination(lat, lon, app_time()));
	set_var(d, NULL);
	ui_toast("%d" DEG " %s here", abs(d), d >= 0 ? "east" : "west");
}

static void nav_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	nav_view_t v;
	bool fix = here(&v);
	switch (id) {
	case N_GOING: scr_pointer_open(); break;
	case N_STOP:
		app_lock();
		navigate_stop();
		app_unlock();
		break;
	case N_WPTS: scr_waypoints_open(); break;
	case N_COURSES: scr_courses_open(); break;
	case N_MARK: {
		app_lock();
		uint16_t n = navigate_mark("");
		app_unlock();
		if (n)
			ui_toast("Waypoint %03u marked", n);
		else
			ui_toast("Needs a GPS fix");
		break;
	}
	case N_START: {
		nav_point_t p;
		app_lock();
		bool ok = navigate_track_oldest(&p);
		if (ok)
			navigate_goto_point(p.lat, p.lon, "START");
		app_unlock();
		if (ok)
			scr_pointer_open();
		else
			ui_toast("No track yet");
		break;
	}
	case N_TRAC: {
		app_lock();
		bool ok = fix && navigate_tracback();
		app_unlock();
		if (ok)
			scr_pointer_open();
		else
			ui_toast("Needs a GPS fix and a track");
		break;
	}
	case N_REC:
		app_lock();
		navigate_set_log(!v.log_on);
		app_unlock();
		break;
	case N_TRIP: scr_trip_open(); break;
	case N_CLEAR: ui_confirm("Delete the whole track? Waypoints and courses stay.", "Delete it", true, clear_track,
				 NULL); break;
	case N_SPACING:
		ui_edit_num("Track spacing", v.set.log_m, NAV_LOG_M_MIN, NAV_LOG_M_MAX, NAV_LOG_M_STEP, 0, "meters", set_spacing,
			    NULL);
		break;
	case N_NORTH:
		v.set.magnetic = !v.set.magnetic;
		app_lock();
		navigate_set_settings(&v.set);
		app_unlock();
		break;
	case N_VAR: {
		static const mitem_t it[2] = { { IC_LOCATE, "Work it out for where I am", "World Magnetic Model 2025", 0 },
					       { IC_EDIT, "Type it", "As the map's margin gives it", 0 } };
		ui_menu("Magnetic variation", NULL, it, 2, var_menu, NULL);
		break;
	}
	case N_GPS: scr_gps_open(); break;
	case N_STARS: scr_star_open(); break;
	case N_COMPASS: scr_compass_open(); break;
	default: break;
	}
}

scr_t scr_nav = { .title = "Navigate", .draw = nav_draw, .tap = nav_tap, .tick = every_second };
void scr_nav_menu(void) { ui_go(&scr_nav); }

// ---- The pointer --------------------------------------------------------------------------------------------------
static scr_t ptr;
enum { P_PICK = 1 };

static void letter(float cx, float cy, float r, float deg, const char *s, uint16_t c)
{
	float a = deg * DEG2RAD;
	d_text_c(&f34b, (int)(cx + r * sinf(a)), (int)(cy - r * cosf(a)) - f34b.line / 2 + 2, s, c);
}

static void ptr_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	bool fix = here(&v);
	char b[48], c[48];
	if (v.target.kind == NAV_TARGET_NONE) {
		int bx, by, bw, bh;
		ui_body(&bx, &by, &bw, &bh);
		const int mid = bx + bw / 2, at = ui_wide() ? by + 40 : 420;
		d_icon(IC_COMPASS, 64, mid - 32, at, th.dim);
		d_text_c(&f34b, mid, at + 90, "Not going anywhere", th.fg);
		d_wrap(&f28, mid - 210, at + 146, 420, "Pick a waypoint, a course or a spot on the map to go to", th.dim, 0, true, true);
		ui_button(P_PICK, 0, mid - 180, at + (ui_wide() ? 240 : 270), 360, 88, IC_PIN, "Waypoints", B_MAIN, false);
		return;
	}
	uint32_t d = fix ? nav_distance_m(v.pos.lat, v.pos.lon, v.target.lat, v.target.lon) : 0;
	uint16_t brg = fix ? nav_bearing(v.pos.lat, v.pos.lon, v.target.lat, v.target.lon) : 0;
	int y = UI_BODY_Y + 6;
	// (held sideways the rose is at the left, and all that is said at the right)
	const bool side = ui_wide();
	ui_pane(1);
	if (!fix) {
		d_text_c(&f44b, UI_MID, y + 60, "Waiting for GPS", th.warn);
	} else if (d < 20) {
		d_text_c(&f72b, UI_MID, y + 30, "You're there", th.ok);
	} else {
		fmt_dist(b, sizeof(b), d);		// the number as big as it goes, its unit after it
		char *sp = strchr(b, ' ');
		if (sp)
			*sp++ = 0;
		int w = d_textw(&f128b, b), u = d_textw(&f44b, sp ? sp : "");
		int x = (2 * UI_MID - w - 12 - u) / 2;
		d_text(&f128b, x, y - 18, b, th.fg);
		d_text(&f44b, x + w + 12, y + 64, sp ? sp : "", th.dim);
	}
	// the rose: turned so that ahead is up when the radio knows which way that is
	ui_pane(0);
	float head = 0, cx = (float)UI_MID, r = side ? 184 : 214, cy = side ? (float)(y + ui_low() - 6) / 2 + 8 : (float)y + 372;
	const char *by = "North is up: walk, or calibrate the compass";
	bool rel = v.moving && v.pos.course != NAV_COURSE_NONE;
	if (rel) {
		head = v.pos.course;
		by = "Up is the way you're going";
	} else if (p4_heading(&head)) {
		rel = true;
		by = "Up is the way you hold the radio";
	}
	if (!rel)
		head = 0;
	d_disc(cx, cy, r, th.card);
	d_ring(cx, cy, r, 4, th.line);
	for (int a = 0; a < 360; a += 10) {
		float t = ((float)a - head) * DEG2RAD, sn = sinf(t), cs = cosf(t), in = a % 30 ? r - 16 : r - 28;
		d_line(cx + in * sn, cy - in * cs, cx + (r - 7) * sn, cy - (r - 7) * cs, a % 30 ? 2.0f : 4.0f, th.dim);
	}
	static const char *const nesw[4] = { "N", "E", "S", "W" };
	for (int i = 0; i < 4; i++)
		letter(cx, cy, r - (side ? 48 : 54), (float)(i * 90) - head, nesw[i], i ? th.dim : th.warn);
	if (rel)
		d_tri(cx, cy - r - 2, cx - 14, cy - r - 24, cx + 14, cy - r - 24, th.fg);
	if (fix) {
		float t = ((float)brg - head) * DEG2RAD, sn = sinf(t), cs = cosf(t), k = side ? 128 : 150;
		uint16_t col = d < 20 ? th.ok : th_night ? th.fg : th.acc;
		float tx = cx + k * sn, ty = cy - k * cs, nx = cx - 34 * sn, ny = cy + 34 * cs;
		float lx = cx - 100 * sn - 74 * cs, ly = cy + 100 * cs - 74 * sn, qx = cx - 100 * sn + 74 * cs,
		      qy = cy + 100 * cs + 74 * sn;
		d_tri(tx, ty, lx, ly, nx, ny, col);
		d_tri(tx, ty, qx, qy, nx, ny, d_mix(col, th.card, 6));
	}
	ui_pane(1);
	y = side ? y + 156 : (int)cy + (int)r + 14;
	d_text_c(&f24, UI_MID, y, by, th.dim);
	y += side ? 52 : 42;
	// four facts under it
	int w = UI_W / 2;
	if (fix)
		fmt_bearing(b, sizeof(b), brg);
	else
		snprintf(b, sizeof(b), "-");
	ui_fact(UI_SIDE + 14, y, w - 20, "Bearing", b, th.fg);
	bool going = v.moving && v.pos.speed_kmh != NAV_SPEED_NONE && v.pos.speed_kmh > 0;
	uint32_t all = d + (v.target.rest_m != NAV_REST_UNKNOWN ? v.target.rest_m : 0);
	if (fix && going) {
		uint32_t min = all * 60u / (v.pos.speed_kmh * 1000u);
		if (min < 60)
			snprintf(c, sizeof(c), "%lu min", (unsigned long)min);
		else
			snprintf(c, sizeof(c), "%lu h %lu", (unsigned long)(min / 60), (unsigned long)(min % 60));
	} else {
		snprintf(c, sizeof(c), "-");
	}
	ui_fact(UI_SIDE + w + 14, y, w - 20, "Time at this speed", c, th.fg);
	y += 92;
	if (v.pos.speed_kmh != NAV_SPEED_NONE && fix)
		snprintf(b, sizeof(b), "%u km/h", v.pos.speed_kmh);
	else
		snprintf(b, sizeof(b), "-");
	ui_fact(UI_SIDE + 14, y, w - 20, "Speed", b, th.fg);
	if (v.target.kind == NAV_TARGET_COURSE || v.target.kind == NAV_TARGET_TRACBACK) {
		char n[40];
		if (v.target.kind == NAV_TARGET_COURSE)
			snprintf(n, sizeof(n), "%s, %u of %u; then", v.target.course, v.target.leg + 1, v.target.legs);
		else
			snprintf(n, sizeof(n), "Then along the track");
		if (v.target.rest_m == NAV_REST_UNKNOWN)
			snprintf(b, sizeof(b), "...");
		else
			fmt_dist(b, sizeof(b), v.target.rest_m);
		ui_fact(UI_SIDE + w + 14, y, w - 20, n, b, th.fg);
	} else if (v.target.alt_m != NAV_ALT_NONE && v.pos.alt_m != NAV_ALT_NONE && fix) {
		int up = v.target.alt_m - v.pos.alt_m;
		snprintf(b, sizeof(b), "%d m %s", abs(up), up >= 0 ? "up" : "down");
		ui_fact(UI_SIDE + w + 14, y, w - 20, "Height from here", b, th.fg);
	}
}

static void ptr_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == UI_ACT0) {
		scr_map_open(false);
	} else if (id == UI_ACT1) {
		app_lock();
		navigate_stop();
		app_unlock();
		ui_pop();
		ui_toast("Stopped");
	} else if (id == P_PICK) {
		scr_waypoints_open();
	}
}

static void ptr_tick(scr_t *s)
{
	static char title[32];
	static uint32_t t;
	static float was;
	nav_view_t v;
	navigate_view(&v);
	snprintf(title, sizeof(title), "%s", v.target.kind == NAV_TARGET_NONE ? "Pointer" : v.target.name);
	s->title = title;
	s->act[0] = v.target.kind == NAV_TARGET_NONE ? 0 : IC_MAP;
	s->act[1] = v.target.kind == NAV_TARGET_NONE ? 0 : IC_CLOSE;
	p4_heading_want();
	float h;
	bool turned = !v.moving && p4_heading(&h) && fabsf(h - was) > 0.7f;
	if (turned)
		was = h;
	if (turned || hw_ms() - t > 400u) {
		t = hw_ms();
		ui_dirty();
	}
}

void scr_pointer_open(void)
{
	ptr = (scr_t){ .title = "Pointer", .draw = ptr_draw, .tap = ptr_tap, .tick = ptr_tick, .flags = SCR_PLAIN };
	ptr_tick(&ptr);
	ui_push(&ptr);
}

// ---- The trip computer --------------------------------------------------------------------------------------------
static scr_t trip;

static void hm(char *b, size_t n, uint32_t s)
{
	snprintf(b, n, "%lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60));
}

static void facts(const char *const *name, char val[][24], int n)
{
	int y = ui_y(), h = (n + 1) / 2 * 98 + 18, w = UI_W / 2;
	ui_plate(y, h, th.card);
	ui_cut(y);
	for (int i = 2; i < n; i += 2)
		ui_cut(y + 7 + i / 2 * 98);
	for (int i = 0; i < n; i++)
		ui_fact(UI_SIDE + 20 + (i % 2) * w, y + 14 + i / 2 * 98, w - (i % 2 ? 26 : 8), name[i], val[i], th.fg);
	ui_space(h + 14);
}

static void trip_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	bool fix = here(&v);
	char val[8][24];
	uint32_t mv = v.trip.moving_s ? (uint32_t)((uint64_t)v.trip.odo_m * 36 / 10 / v.trip.moving_s) : 0;
	uint32_t all = v.trip.moving_s + v.trip.stopped_s, ov = all ? (uint32_t)((uint64_t)v.trip.odo_m * 36 / 10 / all) : 0;
	// the GPS gives whole km/h and the averages come from the distance: the fastest was at least the moving average
	uint32_t mx = v.trip.max_kmh * 10u > mv ? v.trip.max_kmh * 10u : mv;
	fmt_dist(val[0], sizeof(val[0]), v.trip.odo_m);
	snprintf(val[1], sizeof(val[1]), "%u km/h", fix && v.pos.speed_kmh != NAV_SPEED_NONE ? v.pos.speed_kmh : 0);
	hm(val[2], sizeof(val[2]), v.trip.moving_s);
	hm(val[3], sizeof(val[3]), v.trip.stopped_s);
	snprintf(val[4], sizeof(val[4]), "%lu.%lu km/h", (unsigned long)(mv / 10), (unsigned long)(mv % 10));
	snprintf(val[5], sizeof(val[5]), "%lu.%lu km/h", (unsigned long)(ov / 10), (unsigned long)(ov % 10));
	snprintf(val[6], sizeof(val[6]), "%lu.%lu km/h", (unsigned long)(mx / 10), (unsigned long)(mx % 10));
	static const char *const n1[7] = { "Distance", "Speed now", "Moving", "Stopped", "Average, moving",
					  "Average, all of it", "Fastest" };
	facts(n1, val, 7);
	snprintf(val[0], sizeof(val[0]), "%lu m", (unsigned long)v.trip.ascent_m);
	snprintf(val[1], sizeof(val[1]), "%lu m", (unsigned long)v.trip.descent_m);
	snprintf(val[2], sizeof(val[2]), "-");
	snprintf(val[3], sizeof(val[3]), "-");
	if (v.trip.alt_max != NAV_ALT_NONE)
		snprintf(val[2], sizeof(val[2]), "%d m", v.trip.alt_max);
	if (v.trip.alt_min != NAV_ALT_NONE)
		snprintf(val[3], sizeof(val[3]), "%d m", v.trip.alt_min);
	static const char *const n2[4] = { "Climbed", "Come down", "Highest", "Lowest" };
	facts(n2, val, 4);
	uint32_t rise, set, now = app_time();
	if (v.pos.lat && now && nav_sun_times(now, v.pos.lat, v.pos.lon, &rise, &set) == NAV_SUN_OK) {
		app_fmt_time(rise, val[0], sizeof(val[0]));
		app_fmt_time(set, val[1], sizeof(val[1]));
		static const char *const n3[3] = { "Sunrise", "Sunset", "Daylight left" };
		if (set > now && now > rise)
			hm(val[2], sizeof(val[2]), set - now);
		facts(n3, val, set > now && now > rise ? 3 : 2);
	} else {
		ui_note("Sunrise and sunset need a GPS fix.");
	}
	static const char *const one[1] = { "Set the trip to zero" };
	ui_buttons(1, one, NULL, 1, -1);
}

static void trip_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == 1)
		ui_confirm("Set the trip computer to zero?", "Reset", false, reset_trip, NULL);
}

void scr_trip_open(void)
{
	trip = (scr_t){ .title = "Trip computer", .draw = trip_draw, .tap = trip_tap, .tick = every_second };
	ui_push(&trip);
}

// ---- Waypoints ----------------------------------------------------------------------------------------------------
#define WMAX NAV_WPT_MAX
typedef struct { uint16_t num; uint32_t dist; int32_t lat, lon; char name[NAV_NAME_LEN + 1]; } wrow_t;
static EXT_BSS wrow_t wl[WMAX];
static int wn;
static nav_view_t wv;
static char find[NAV_NAME_LEN + 1];

static bool has(const char *name, const char *part)
{
	size_t n = strlen(part);
	for (; *name; name++) {
		size_t i = 0;
		while (i < n && name[i] && toupper((unsigned char)name[i]) == toupper((unsigned char)part[i]))
			i++;
		if (i == n)
			return true;
	}
	return n == 0;
}

static bool wpt_take(const nav_wpt_t *w, void *c)
{
	(void)c;
	if (wn >= WMAX)
		return false;
	if (!has(w->name, find))
		return true;
	wl[wn].num = w->number;
	wl[wn].lat = w->lat;
	wl[wn].lon = w->lon;
	snprintf(wl[wn].name, sizeof(wl[wn].name), "%s", w->name);
	wl[wn].dist = wv.fix ? nav_distance_m(wv.pos.lat, wv.pos.lon, w->lat, w->lon) : 0;
	wn++;
	return true;
}

static int by_dist(const void *a, const void *b)
{
	uint32_t x = ((const wrow_t *)a)->dist, y = ((const wrow_t *)b)->dist;
	return x < y ? -1 : x > y;
}
static int by_name(const void *a, const void *b)
{
	return strcmp(((const wrow_t *)a)->name, ((const wrow_t *)b)->name);
}

static void list_wpts(void)		// the nearest first, or by name when there is no fix to measure from
{
	app_lock();
	navigate_view(&wv);
	wn = 0;
	navigate_wpt_each(wpt_take, NULL);
	app_unlock();
	qsort(wl, (size_t)wn, sizeof(wl[0]), wv.fix ? by_dist : by_name);
}

static scr_t wlist;
enum { WL_ROW = 1, WL_ALL, WL_MARK };

static void wl_draw(scr_t *s)
{
	(void)s;
	char b[64];
	if (find[0]) {
		snprintf(b, sizeof(b), "With \"%s\" in the name: %d", find, wn);
		ui_row(WL_ALL, 0, &(row_t){ .icon = IC_CLOSE, .label = b, .sub = "Show them all" });
	}
	if (!wn) {
		ui_space(30);
		ui_para(find[0] ? "No waypoint has that in its name." :
			"No waypoints yet. Mark one where you are, or hold a finger on the map.");
		if (!find[0]) {
			static const char *const one[1] = { "Mark a waypoint here" };
			static const uint8_t ic[1] = { IC_PIN_ADD };
			ui_buttons(WL_MARK, one, ic, 1, 0);
		}
		return;
	}
	ui_card();
	for (int i = 0; i < wn; i++) {
		if (!ui_visible(ui_y(), 88)) {
			ui_space(88);
			continue;
		}
		fmt_away(b, sizeof(b), &wv, wl[i].lat, wl[i].lon);
		ui_row(WL_ROW, i, &(row_t){ .icon = IC_PIN, .label = wl[i].name, .value = b, .flags = R_NEXT });
	}
	ui_card_end();
}

static void found(const char *t, void *c)
{
	(void)c;
	snprintf(find, sizeof(find), "%s", t);
	list_wpts();
	wlist.scroll = 0;
}

static void wl_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case WL_ROW: scr_wpt_open(wl[arg].num); break;
	case WL_ALL: found("", NULL); break;
	case UI_ACT0: ui_edit_text("Find a waypoint", "Part of its name", find, NAV_NAME_LEN, ED_NAME, "Find", found,
				   NULL); break;
	case UI_ACT1:
	case WL_MARK: {
		app_lock();
		uint16_t n = navigate_mark("");
		app_unlock();
		if (n)
			ui_toast("Waypoint %03u marked", n);
		else
			ui_toast("Needs a GPS fix");
		break;
	}
	default: break;
	}
}

static void wl_show(scr_t *s) { (void)s; list_wpts(); }

static void wl_tick(scr_t *s)		// a mark is written by another task a moment later: the list follows the count
{
	(void)s;
	static uint32_t t;
	nav_view_t v;
	navigate_view(&v);
	if (hw_ms() - t > 2500u || v.wpt_count != wv.wpt_count) {
		t = hw_ms();
		list_wpts();
		ui_dirty();
	}
}

void scr_waypoints_open(void)
{
	find[0] = 0;
	wlist = (scr_t){ .title = "Waypoints", .draw = wl_draw, .tap = wl_tap, .show = wl_show, .tick = wl_tick,
			 .act = { IC_SEARCH, IC_PIN_ADD } };
	ui_push(&wlist);
}

// One waypoint
static scr_t wpage;
static nav_wpt_t wcur;
enum { W_GO = 1, W_MAP, W_RENAME, W_DELETE };

static void wp_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	bool fix = here(&v);
	char val[4][24], g[48], ll[48];
	if (fix) {
		fmt_dist(val[0], sizeof(val[0]), nav_distance_m(v.pos.lat, v.pos.lon, wcur.lat, wcur.lon));
		fmt_bearing(val[1], sizeof(val[1]), nav_bearing(v.pos.lat, v.pos.lon, wcur.lat, wcur.lon));
	} else {
		snprintf(val[0], sizeof(val[0]), "-");
		snprintf(val[1], sizeof(val[1]), "-");
	}
	if (wcur.alt_m != NAV_ALT_NONE)
		snprintf(val[2], sizeof(val[2]), "%d m", wcur.alt_m);
	else
		snprintf(val[2], sizeof(val[2]), "not known");
	app_fmt_time(wcur.time, val[3], sizeof(val[3]));
	static const char *const nm[4] = { "Distance", "Bearing", "Height", "Marked at" };
	facts(nm, val, wcur.time ? 4 : 3);
	fmt_grid(g, sizeof(g), wcur.lat, wcur.lon);
	fmt_latlon(ll, sizeof(ll), wcur.lat, wcur.lon);
	ui_row(0, 0, &(row_t){ .icon = IC_LOCATE, .label = g, .sub = ll, .flags = R_STILL });
	ui_space(6);
	static const char *const two[2] = { "Go to", "On the map" };
	static const uint8_t ic[2] = { IC_GOTO, IC_MAP };
	ui_buttons(W_GO, two, ic, 2, 0);
	ui_card();
	ui_row(W_RENAME, 0, &(row_t){ .icon = IC_EDIT, .label = "Rename", .flags = R_NEXT });
	ui_row(W_DELETE, 0, &(row_t){ .icon = IC_TRASH, .label = "Delete", .flags = R_WARN, .color = th.warn });
	ui_card_end();
}

static void w_renamed(const char *t, void *c)
{
	(void)c;
	if (!t[0])
		return;
	app_lock();
	navigate_wpt_rename(wcur.number, t);
	app_unlock();
	snprintf(wcur.name, sizeof(wcur.name), "%s", t);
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

static void wp_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id) {
	case W_GO:
		app_lock();
		navigate_goto_wpt(wcur.number);
		app_unlock();
		scr_pointer_open();
		break;
	case W_MAP: scr_map_wpt(wcur.number); break;
	case W_RENAME: ui_edit_text("Rename it", "Ten letters and figures at most", wcur.name, NAV_NAME_LEN, ED_NAME, "Save",
				    w_renamed, NULL); break;
	case W_DELETE: ui_confirm("Delete this waypoint? It leaves every course too.", "Delete", true, w_delete, NULL); break;
	default: break;
	}
}

void scr_wpt_open(uint16_t number)
{
	app_lock();
	bool ok = navigate_wpt_find(number, &wcur);
	app_unlock();
	if (!ok)
		return;
	wpage = (scr_t){ .title = wcur.name, .draw = wp_draw, .tap = wp_tap, .tick = every_second };
	ui_push(&wpage);
}

// ---- Courses ------------------------------------------------------------------------------------------------------
static scr_t clist, cedit;
static nav_course_brief_t cl[NAV_COURSE_MAX];
static int cn, csel;
static nav_course_t cnew;
enum { C_NEW = 1, C_ROW };

static bool course_take(const nav_course_brief_t *b, void *c)
{
	(void)c;
	if (cn < NAV_COURSE_MAX)
		cl[cn++] = *b;
	return true;
}

static void list_courses(void)
{
	cn = 0;
	app_lock();
	navigate_course_each(course_take, NULL);
	app_unlock();
}

static void cl_draw(scr_t *s)
{
	(void)s;
	ui_row(C_NEW, 0, &(row_t){ .icon = IC_ADD, .label = "New course", .sub = "Waypoints gone to in turn",
				  .flags = R_NEXT });
	ui_space(6);
	if (!cn)
		return;
	ui_card();
	for (int i = 0; i < cn; i++) {
		char b[24];
		snprintf(b, sizeof(b), "%u points", cl[i].count);
		ui_row(C_ROW, i, &(row_t){ .icon = IC_ROUTE, .label = cl[i].name, .value = b, .flags = R_NEXT });
	}
	ui_card_end();
}

static void course_do(int a, void *c)
{
	(void)c;
	app_lock();
	bool ok = true;
	if (a < 2)
		ok = navigate_goto_course(cl[csel].number, a == 1);
	else
		navigate_course_delete(cl[csel].number);
	app_unlock();
	if (a < 2 && ok)
		scr_pointer_open();
	else if (a < 2)
		ui_toast("Its waypoints are gone");
	else
		ui_toast("Deleted");
}

// A course made: the waypoints tapped in the order they are gone to
enum { CE_ROW = 1 };
static void ce_draw(scr_t *s)
{
	(void)s;
	char b[48];
	if (cnew.count)
		snprintf(b, sizeof(b), "%u point%s so far. Tap the next one.", cnew.count, cnew.count == 1 ? "" : "s");
	else
		snprintf(b, sizeof(b), "Tap where it starts, then each point in turn.");
	ui_note(b);
	ui_card();
	for (int i = 0; i < wn; i++) {
		if (!ui_visible(ui_y(), 88)) {
			ui_space(88);
			continue;
		}
		b[0] = 0;
		int o = 0;
		for (int k = 0; k < cnew.count && o < 20; k++)	// its places in the course so far
			if (cnew.points[k] == wl[i].num)
				o += snprintf(b + o, sizeof(b) - (size_t)o, "%s%d", o ? ", " : "", k + 1);
		if (!o)
			fmt_away(b, sizeof(b), &wv, wl[i].lat, wl[i].lon);
		ui_row(CE_ROW, i, &(row_t){ .icon = IC_PIN, .label = wl[i].name, .value = b, .flags = (uint16_t)(o ? R_BADGE : 0) });
	}
	ui_card_end();
}

static void ce_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == CE_ROW) {
		if (cnew.count && cnew.points[cnew.count - 1] == wl[arg].num)
			cnew.count--;	// the last one again: taken back
		else if (cnew.count < NAV_COURSE_POINTS)
			cnew.points[cnew.count++] = wl[arg].num;
		else
			ui_toast("%d points at most", NAV_COURSE_POINTS);
	} else if (id == UI_ACT0) {
		if (cnew.count)
			cnew.count--;
	} else if (id == UI_ACT1) {
		if (cnew.count < 2) {
			ui_toast("A course has two points or more");
			return;
		}
		app_lock();
		uint16_t n = navigate_course_save(&cnew);
		app_unlock();
		ui_pop();
		ui_toast(n ? "Course saved" : "Couldn't save it");
	}
}

static void course_named(const char *t, void *c)
{
	(void)c;
	if (!t[0])
		return;
	memset(&cnew, 0, sizeof(cnew));
	snprintf(cnew.name, sizeof(cnew.name), "%s", t);
	find[0] = 0;
	list_wpts();
	if (wn < 2) {
		ui_toast("Mark some waypoints first");
		return;
	}
	cedit = (scr_t){ .title = cnew.name, .draw = ce_draw, .tap = ce_tap, .act = { IC_UNDO, IC_CHECK } };
	ui_push(&cedit);
}

static void cl_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == C_NEW) {
		ui_edit_text("Name the course", "Ten letters and figures at most", "", NAV_NAME_LEN, ED_NAME, "Next", course_named,
			     NULL);
	} else if (id == C_ROW) {
		static const mitem_t it[3] = { { IC_GOTO, "Follow it", NULL, 0 }, { IC_UNDO, "Follow it backwards", NULL, 0 },
					       { IC_TRASH, "Delete it", "Its waypoints stay", MI_WARN } };
		csel = arg;
		ui_menu(cl[arg].name, NULL, it, 3, course_do, NULL);
	}
}

static void cl_show(scr_t *s) { (void)s; list_courses(); }
static void cl_tick(scr_t *s)
{
	(void)s;
	nav_view_t v;
	navigate_view(&v);
	if (v.course_count != cn) {
		list_courses();
		ui_dirty();
	}
}

void scr_courses_open(void)
{
	clist = (scr_t){ .title = "Courses", .draw = cl_draw, .tap = cl_tap, .show = cl_show, .tick = cl_tick };
	ui_push(&clist);
}

// ---- The compass --------------------------------------------------------------------------------------------------
static scr_t cmp;
static compass_cal_t cal;
static bool calling;			// a calibration is going
static uint32_t cal_seen;
enum { Q_START = 1, Q_TURN };

static void cmp_draw(scr_t *s)
{
	(void)s;
	if (!hw_motion_present()) {
		ui_space(20);
		ui_para("No motion sensor answered when the radio started, so there is no compass. The pointer still works while "
			"you walk: the GPS says which way you go.");
		return;
	}
	int y = ui_y(), h = 400;
	d_round(UI_SIDE, y, UI_W, h, 24, th.card);
	float cx = (float)UI_MID, cy = (float)y + h / 2, r = 170, head;
	if (calling) {
		int pct = compass_cal_pct(&cal);
		d_ring(cx, cy, r, 22, th.line);
		for (int i = 0; i < pct * 60 / 100; i++) {
			float a = (float)i * 6 * DEG2RAD;
			d_disc(cx + (r - 11) * sinf(a), cy - (r - 11) * cosf(a), 10, th_night ? th.fg : th.acc);
		}
		char b[16];
		snprintf(b, sizeof(b), "%d%%", pct);
		d_text_c(&f72b, UI_MID, (int)cy - 60, b, th.fg);
	} else if (p4_heading(&head)) {
		d_ring(cx, cy, r, 4, th.line);
		static const char *const nesw[4] = { "N", "E", "S", "W" };
		for (int i = 0; i < 4; i++)
			letter(cx, cy, r - 34, (float)(i * 90) - head, nesw[i], i ? th.dim : th.warn);
		d_tri(cx, cy - r - 2, cx - 12, cy - r - 20, cx + 12, cy - r - 20, th.fg);
		char b[16];
		snprintf(b, sizeof(b), "%03d" DEG, (int)(head + 0.5f) % 360);
		d_text_c(&f72b, UI_MID, (int)cy - 58, b, th.fg);
	} else {
		d_icon(IC_COMPASS, 64, UI_MID - 32, (int)cy - 70, th.dim);
		d_text_c(&f28, UI_MID, (int)cy + 14, P4.calibrated ? "Reading it" : "Not calibrated yet", th.dim);
	}
	ui_space(h + 14);
	if (calling) {
		ui_para("Turn the radio slowly every way it goes: flat round once, then on its side, then end over end. Keep it "
			"away from steel, magnets and speakers.");
		static const char *const one[1] = { "Stop" };
		ui_buttons(Q_START, one, NULL, 1, -1);
		return;
	}
	static const char *const a1[1] = { "Calibrate it" };
	ui_buttons(Q_START, a1, NULL, 1, 0);
	if (P4.calibrated) {
		char b[16];
		snprintf(b, sizeof(b), "%d" DEG, P4.turn);
		ui_row(Q_TURN, 0, &(row_t){ .label = "Turned by", .sub = "Only if north is a quarter turn or two out", .value = b,
					   .flags = R_NEXT });
	}
	ui_note("Degrees from true north. A case with a magnet in it, or a car, turns the compass away: check it against the "
		"map.");
}

static void cal_stop(void) { calling = false; }

static void cmp_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == Q_START) {
		if (calling) {
			cal_stop();
		} else {
			compass_cal_start(&cal);
			calling = true;
			cal_seen = 0;
		}
	} else if (id == Q_TURN) {
		P4.turn = (int16_t)((P4.turn + 90) % 360);
		p4_save();
	}
}

static void cmp_tick(scr_t *s)
{
	p4_heading_want();
	s->flags = calling ? SCR_AWAKE | SCR_STAYS : 0;	// (it is turned every way there is: the screen isn't)
	hw_motion_t m;
	if (calling && hw_motion(&m) && m.ms != cal_seen) {
		cal_seen = m.ms;
		compass_cal_add(&cal, m.m);
		float off[3];
		if (compass_cal_done(&cal, off)) {
			for (int i = 0; i < 3; i++)
				P4.off[i] = (int16_t)lroundf(off[i] * 10.0f);
			P4.calibrated = 1;
			p4_save();
			cal_stop();
			hw_buzz(60);
			ui_toast("The compass is calibrated");
		} else if (compass_cal_pct(&cal) == 100 && cal.n > 1200) {
			cal_stop();
			ui_toast("That didn't fit: try again away from metal");
		}
	}
	static uint32_t t;
	if (hw_ms() - t > 80u) {
		t = hw_ms();
		ui_dirty();
	}
}

static void cmp_close(scr_t *s) { (void)s; cal_stop(); }

void scr_compass_open(void)
{
	cmp = (scr_t){ .title = "Compass", .draw = cmp_draw, .tap = cmp_tap, .tick = cmp_tick, .close = cmp_close };
	ui_push(&cmp);
}
