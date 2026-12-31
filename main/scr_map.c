// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The map: LINZ Topo50 (zoomed in) and Topo250 (zoomed out) tiles from the card, with the track, waypoints, the way
// to the target, where you are, and on the APRS map the stations heard. The ball moves the map (a crosshair then marks
// the middle: slowly for a spot, in strides when it is rolled fast); i and o zoom; c or Space comes back to you; its
// press opens the menu of what can be done there, to mark a waypoint before all. On the APRS map n and p step through
// the stations heard that sent a position: the one picked is ringed, the map goes to it, the top line says who it is,
// how far, which way and how long ago, and the press is for that station. With a touch screen a finger drags the map,
// a tap puts the crosshair where it is (or picks a station), and there are two buttons to zoom.
#include "app.h"
#include "ui/ui.h"
#include "tiles.h"
#include "navigate/nav_geo.h"
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define MAP_Y UI_BAR
#define MAP_H (UI_END - UI_BAR)
#define ZB_X (LCD_W - 40)	// the buttons to zoom, for fingers: their left, the first one's top, their side
#define ZB_Y (MAP_Y + 58)
#define ZB_W 34
#define ZMIN 5
#define ZMAX_DIGITAL 17

static screen_t scr;
static bool heard_mode;
static char sel_call[TL_CALL_LEN];	// the station picked on the APRS map, "" none
static bool panned;
static double cx, cy;		// the middle, world pixels at zoom zv
static int zv = 14;		// the view's zoom (above the pack's top it magnifies)
static int32_t clat, clon;	// the middle as lat/lon (1e-7)
static const uint16_t SEA = RGB(206, 228, 242), LAND = RGB(238, 236, 226);
static const uint16_t AERIAL_SEA = RGB(36, 60, 84);	// the sea beside the aerial photos

static double world_n(int z) { return 256.0 * (double)(1u << z); }

static void ll_to_world(int32_t lat, int32_t lon, int z, double *x, double *y)
{
	double n = world_n(z), la = lat / 1e7 * M_PI / 180.0;
	*x = (lon / 1e7 + 180.0) / 360.0 * n;
	*y = (1.0 - log(tan(la) + 1.0 / cos(la)) / M_PI) / 2.0 * n;
}

static void world_to_ll(double x, double y, int z, int32_t *lat, int32_t *lon)
{
	double n = world_n(z);
	*lon = (int32_t)((x / n * 360.0 - 180.0) * 1e7);
	double t = M_PI * (1.0 - 2.0 * y / n);
	*lat = (int32_t)(atan(sinh(t)) * 180.0 / M_PI * 1e7);
}

// Overlays: lat/lon to the screen, linear about the middle (exact enough across one screen)
static float kx, ky;
static void prep_proj(void)
{
	world_to_ll(cx, cy, zv, &clat, &clon);
	float n = (float)world_n(zv);
	kx = n / 360.0f / 1e7f;
	ky = kx / cosf((float)clat / 1e7f * (float)M_PI / 180.0f);
}

static void to_screen(int32_t lat, int32_t lon, int *x, int *y)
{
	*x = LCD_W / 2 + (int)lroundf((float)(lon - clon) * kx);
	*y = MAP_Y + MAP_H / 2 - (int)lroundf((float)(lat - clat) * ky);
}

static void center_on_me(void)
{
	nav_view_t v;
	navigate_view(&v);
	int32_t lat = -386860000, lon = 1760700000;	// Taupo until the GPS has a fix
	if (v.fix || v.pos.lat) {
		lat = v.pos.lat;
		lon = v.pos.lon;
	}
	ll_to_world(lat, lon, zv, &cx, &cy);
	panned = false;
}

// ---- The APRS map's stations: one picked, the map put on it -------------------------------------------------------
static const station_t *sel_station(void)	// under the app's lock
{
	for (int i = 0; sel_call[0] && i < sta_count(); i++)
		if (tl_call_equal(sta_at(i)->call, sel_call))
			return sta_at(i)->pos ? sta_at(i) : NULL;
	return NULL;
}

static void center_on(int32_t lat, int32_t lon)
{
	ll_to_world(lat, lon, zv, &cx, &cy);
	panned = true;
}

// The next station that sent a position (dir 1: heard before the one picked; -1: after it), round and round
static void step_station(int dir)
{
	char call[TL_CALL_LEN] = "";
	int32_t lat = 0, lon = 0;
	app_lock();
	int n = sta_count(), at = -1, found = -1;
	for (int i = 0; i < n; i++)
		if (sel_call[0] && tl_call_equal(sta_at(i)->call, sel_call))
			at = i;
	for (int k = 1; k <= n && found < 0; k++) {
		int i = at < 0 ? (dir > 0 ? k - 1 : n - k) : ((at + dir * k) % n + n) % n;
		if (sta_at(i)->pos)
			found = i;
	}
	if (found >= 0) {
		const station_t *s = sta_at(found);
		snprintf(call, sizeof(call), "%s", s->call);
		lat = s->lat;
		lon = s->lon;
	}
	app_unlock();
	if (!call[0]) {
		ui_toast("No station has sent a position yet");
		return;
	}
	snprintf(sel_call, sizeof(sel_call), "%s", call);
	center_on(lat, lon);
}

static void set_zoom(int z)
{
	const int out = tiles_ready() && tiles_zmin() > ZMIN ? tiles_zmin() : ZMIN;	// (further out the card has nothing)
	if (z < out || z > ZMAX_DIGITAL) {
		ui_toast(z < out ? "As far out as it goes" : "As close as it goes");
		z = z < out ? out : ZMAX_DIGITAL;
	}
	double f = ldexp(1.0, z - zv);
	cx *= f;
	cy *= f;
	zv = z;
}

static uint32_t m_per_px10(void)
{
	return (uint32_t)(156543.03 * 10.0 * cos(clat / 1e7 * M_PI / 180.0) / (double)(1u << zv));
}

// ---- Tiles --------------------------------------------------------------------------------------------------------
static void draw_scaled(const uint16_t *t, int sx, int sy, int f, int ox, int oy, int w, int h)
{
	// part of tile t from (ox, oy), w x h source pixels, magnified f times to the screen at (sx, sy)
	uint16_t *fb = hw_fb();
	for (int j = 0; j < h * f; j++) {
		int yy = sy + j;
		if (yy < MAP_Y || yy >= UI_END)
			continue;
		const uint16_t *row = t + (oy + j / f) * 256 + ox;
		for (int i = 0; i < w * f; i++) {
			int xx = sx + i;
			if (xx >= 0 && xx < LCD_W)
				fb[yy * LCD_W + xx] = row[i / f];
		}
	}
}

static void draw_tiles(void)
{
	if (!tiles_ready()) {
		g_fill(0, MAP_Y, LCD_W, MAP_H, LAND);
		return;
	}
	int zt = zv > tiles_zmax() ? tiles_zmax() : zv;
	if (zt < tiles_zmin())
		zt = tiles_zmin();
	int f = 1 << (zv - zt > 0 ? zv - zt : 0);
	double scale = ldexp(1.0, zt - zv);		// tile-zoom pixels per view pixel
	double wx0 = cx * scale - (LCD_W / 2) * scale, wy0 = cy * scale - (MAP_H / 2) * scale;
	double wx1 = wx0 + LCD_W * scale, wy1 = wy0 + MAP_H * scale;
	if (zv < zt) {	// zoomed out past the pack: show what there is of the top level, shrunk is too slow; fill
		g_fill(0, MAP_Y, LCD_W, MAP_H, LAND);
		return;
	}
	uint32_t ntile = 1u << zt;
	for (int64_t ty = (int64_t)floor(wy0 / 256); ty <= (int64_t)floor(wy1 / 256); ty++) {
		for (int64_t tx = (int64_t)floor(wx0 / 256); tx <= (int64_t)floor(wx1 / 256); tx++) {
			int sx = (int)lround((tx * 256 - wx0) / scale), sy = MAP_Y + (int)lround((ty * 256 - wy0) / scale);
			int size = 256 * f;
			if (ty < 0 || ty >= ntile || tx < 0 || tx >= ntile) {
				g_fill(sx, sy, size, size, SEA);
				continue;
			}
			bool empty;
			const uint16_t *t = tiles_get((uint8_t)zt, (uint32_t)tx, (uint32_t)ty, &empty);
			bool aerial = tiles_layer() == TILES_AERIAL;
			if (!t && aerial && zt >= tiles_layer_zmin(TILES_TOPO) && zt <= tiles_layer_zmax(TILES_TOPO)) {
				// no photo here: the topo map, where there is one
				bool e2;
				t = tiles_get_from(TILES_TOPO, (uint8_t)zt, (uint32_t)tx, (uint32_t)ty, &e2);
			}
			if (!t) {
				g_fill(sx, sy, size, size, empty ? (aerial ? AERIAL_SEA : SEA) : LAND);
				continue;
			}
			if (f == 1) {
				g_clip(0, MAP_Y, LCD_W, MAP_H);
				g_blit(sx, sy, 256, 256, t, 256);
				g_noclip();
			} else {
				// only the part on the screen
				int ox = sx < 0 ? (-sx) / f : 0, oy = sy < MAP_Y ? (MAP_Y - sy) / f : 0;
				int w = 256 - ox, h = 256 - oy;
				if (w > LCD_W / f + 2)
					w = LCD_W / f + 2;
				if (h > MAP_H / f + 2)
					h = MAP_H / f + 2;
				draw_scaled(t, sx + ox * f, sy + oy * f, f, ox, oy, w, h);
			}
		}
	}
}

// ---- Overlays -----------------------------------------------------------------------------------------------------
typedef struct {
	int px, py;
	bool have;
	int n;
} track_ctx_t;

static bool track_pt(const nav_point_t *p, void *c)
{
	track_ctx_t *t = c;
	int x, y;
	to_screen(p->lat, p->lon, &x, &y);
	if (t->have && !p->seg_start && (abs(x - t->px) < 2000 && abs(y - t->py) < 2000))
		g_line_w(t->px, t->py, x, y, 3, RGB(200, 30, 140));
	t->px = x;
	t->py = y;
	t->have = true;
	t->n++;
	return true;
}

static bool wpt_pt(const nav_wpt_t *w, void *c)
{
	(void)c;
	int x, y;
	to_screen(w->lat, w->lon, &x, &y);
	if (x < -40 || x > LCD_W + 40 || y < MAP_Y - 20 || y > UI_END + 20)
		return true;
	g_fill(x - 3, y - 3, 7, 7, RGB(20, 40, 160));
	g_rect(x - 4, y - 4, 9, 9, RGB(255, 255, 255));
	g_text_plate(&F6, x + 6, y - 6, w->name, RGB(20, 20, 20), RGB(255, 255, 235));
	return true;
}

static bool aprs_pt(const nav_aprs_pt_t *p, void *c)
{
	(void)c;
	int x, y;
	to_screen(p->lat, p->lon, &x, &y);
	g_fcircle(x, y, 3, RGB(230, 120, 0));
	return true;
}

static void draw_me(const nav_view_t *v)
{
	if (!v->fix)
		return;
	int x, y;
	to_screen(v->pos.lat, v->pos.lon, &x, &y);
	uint16_t c = RGB(230, 30, 30);
	if (v->moving && v->pos.course != NAV_COURSE_NONE) {
		int a = v->pos.course;
		int s = nav_sin_q14(a), co = nav_cos_q14(a);
		int tx = x + 12 * s / 16384, ty = y - 12 * co / 16384;
		int lx = x + (-7 * co - 6 * s) / 16384, ly = y + (-7 * s + 6 * co) / 16384;
		int rx = x + (7 * co - 6 * s) / 16384, ry = y + (7 * s + 6 * co) / 16384;
		g_ftri(tx, ty, lx, ly, rx, ry, c);
	} else {
		g_circle(x, y, 7, c);
		g_circle(x, y, 8, RGB(255, 255, 255));
		g_fcircle(x, y, 3, c);
	}
}

static void draw_scale(void)
{
	uint32_t mpp10 = m_per_px10();
	static const uint32_t steps[] = { 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000 };
	uint32_t m = steps[0];
	for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
		if (steps[i] * 10 / (mpp10 ? mpp10 : 1) <= 110)
			m = steps[i];
	int w = (int)(m * 10 / (mpp10 ? mpp10 : 1));
	int x = 8, y = UI_END - 8;
	g_fill(x - 2, y - 13, w + 50, 18, RGB(255, 255, 255));
	g_fill(x, y, w, 3, RGB(0, 0, 0));
	g_vline(x, y - 4, 7, RGB(0, 0, 0));
	g_vline(x + w - 1, y - 4, 7, RGB(0, 0, 0));
	char b[16];
	fmt_dist(b, sizeof(b), m);
	g_text(&F6, x + w + 4, y - 9, b, RGB(0, 0, 0));
}

// Black with white round it: to be seen on a map and on a photo
static void crosshair(int x, int y)
{
	for (int t = 0; t < 2; t++) {
		const uint16_t c = t ? RGB(0, 0, 0) : RGB(255, 255, 255);
		const int g = !t;		// (how much wider)
		g_fill(x - 14 - g, y - g, 10 + 2 * g, 1 + 2 * g, c);
		g_fill(x + 5 - g, y - g, 10 + 2 * g, 1 + 2 * g, c);
		g_fill(x - g, y - 14 - g, 1 + 2 * g, 10 + 2 * g, c);
		g_fill(x - g, y + 5 - g, 1 + 2 * g, 10 + 2 * g, c);
	}
}

// How far and which way it is from here to there: "320 m 034°", or nothing without a fix
static void from_me(const nav_view_t *v, int32_t lat, int32_t lon, char *b, size_t n)
{
	char d[16], br[16];
	b[0] = 0;
	if (!v->fix)
		return;
	fmt_dist(d, sizeof(d), nav_distance_m(v->pos.lat, v->pos.lon, lat, lon));
	fmt_bearing(br, sizeof(br), nav_bearing(v->pos.lat, v->pos.lon, lat, lon));
	snprintf(b, n, "%s %s", d, br);
}

static bool picked_station(station_t *pick)
{
	bool is = false;
	app_lock();
	const station_t *s = heard_mode ? sel_station() : NULL;
	if (s) {
		*pick = *s;
		is = true;
	}
	app_unlock();
	return is;
}

static void draw_info(const nav_view_t *v)
{
	char b[80], d[40], ll[32];
	station_t pick = { 0 };
	const uint16_t ink = th.fg;
	int32_t lat, lon;
	g_fill(0, MAP_Y, LCD_W, 14, th.bg);
	g_hline(0, MAP_Y + 14, LCD_W, th.line);
	if (picked_station(&pick)) {
		// the station picked: who, how far and which way from here, and when it was heard
		char ago[24];
		app_fmt_ago(pick.ms, ago, sizeof(ago));
		from_me(v, pick.lat, pick.lon, d, sizeof(d));
		snprintf(b, sizeof(b), "%s  %s%s%s", pick.call, d, d[0] ? "  " : "", ago);
	} else if (panned) {
		world_to_ll(cx, cy, zv, &lat, &lon);
		from_me(v, lat, lon, d, sizeof(d));
		fmt_latlon(ll, sizeof(ll), lat, lon);
		snprintf(b, sizeof(b), "Crosshair: %s%s%s", d, d[0] ? "  " : "", ll);
	} else if (heard_mode) {
		// the APRS map with no station picked
		int npos = 0;
		app_lock();
		for (int i = 0; i < sta_count(); i++)
			npos += sta_at(i)->pos ? 1 : 0;
		app_unlock();
		if (npos)
			snprintf(b, sizeof(b), "%d station%s heard with a position", npos, npos == 1 ? "" : "s");
		else
			snprintf(b, sizeof(b), "No station has sent a position yet");
	} else if (!v->fix) {
		snprintf(b, sizeof(b), G.present ? "Waiting for a GPS fix. Roll the ball to look round" : "No GPS. Roll the ball to move the map");
	} else if (v->target.kind != NAV_TARGET_NONE) {
		from_me(v, v->target.lat, v->target.lon, d, sizeof(d));
		snprintf(b, sizeof(b), "Going to %s: %s", v->target.name, d);
	} else {
		fmt_latlon(ll, sizeof(ll), v->pos.lat, v->pos.lon);
		snprintf(b, sizeof(b), "You: %s", ll);
	}
	g_text(&F6, 4, MAP_Y + 1, b, ink);
	if (panned && !pick.pos)
		crosshair(LCD_W / 2, MAP_Y + MAP_H / 2);
	// north
	g_ftri(LCD_W - 14, MAP_Y + 20, LCD_W - 19, MAP_Y + 32, LCD_W - 9, MAP_Y + 32, RGB(200, 20, 20));
	g_text(&F6, LCD_W - 17, MAP_Y + 33, "N", RGB(0, 0, 0));
	if (!tiles_any()) {
		char why[60];
		snprintf(why, sizeof(why), "%s", map_missing());
		g_text_plate(&F6, (LCD_W - g_textw(&F6, why)) / 2, MAP_Y + 50, why, RGB(20, 20, 20), RGB(255, 255, 255));
	}
	if (ui_fingers())
		for (int i = 0; i < 2; i++) {
			const int x = ZB_X, y = ZB_Y + i * (ZB_W + 8), m = ZB_W / 2;
			g_fill(x, y, ZB_W, ZB_W, th.bar);
			g_rect(x, y, ZB_W, ZB_W, th.barfg);
			g_fill(x + m - 8, y + m - 1, 17, 3, th.barfg);
			if (!i)
				g_fill(x + m - 1, y + m - 8, 3, 17, th.barfg);
		}
}

static void map_draw(screen_t *s)
{
	(void)s;
	nav_view_t v;
	app_lock();
	navigate_view(&v);
	app_unlock();
	if (!panned && v.fix)
		ll_to_world(v.pos.lat, v.pos.lon, zv, &cx, &cy);
	prep_proj();
	g_clip(0, MAP_Y, LCD_W, MAP_H);
	draw_tiles();
	g_clip(0, MAP_Y, LCD_W, MAP_H);
	app_lock();
	if (heard_mode) {
		navigate_aprs_each(hw_ms(), NAV_APRS_SHOW_S, aprs_pt, NULL);
		for (int i = 0; i < sta_count(); i++) {
			const station_t *st = sta_at(i);
			if (!st->pos)
				continue;
			int x, y;
			bool sel = sel_call[0] && tl_call_equal(st->call, sel_call);
			to_screen(st->lat, st->lon, &x, &y);
			g_fcircle(x, y, 5, RGB(230, 120, 0));
			if (sel) {	// the one picked: ringed, its name white on orange
				g_circle(x, y, 8, RGB(0, 0, 0));
				g_circle(x, y, 9, RGB(0, 0, 0));
			}
			g_text_plate(&F6, x + (sel ? 12 : 7), y - 6, st->call, sel ? RGB(255, 255, 255) : RGB(0, 0, 0),
				     sel ? RGB(200, 100, 0) : RGB(255, 236, 200));
		}
	} else {
		track_ctx_t tc = { 0, 0, false, 0 };
		navigate_track_each(20000, track_pt, &tc);
		navigate_wpt_each(wpt_pt, NULL);
		if (v.fix && v.target.kind != NAV_TARGET_NONE) {
			int x0, y0, x1, y1;
			to_screen(v.pos.lat, v.pos.lon, &x0, &y0);
			to_screen(v.target.lat, v.target.lon, &x1, &y1);
			g_dashed(x0, y0, x1, y1, 6, 4, RGB(20, 40, 160));
		}
	}
	app_unlock();
	draw_me(&v);
	draw_info(&v);
	draw_scale();
	if (tiles_layer() == TILES_AERIAL)	// LINZ's credit for its imagery, on a plate: grey on the photos is lost
		g_text_plate(&F5, LCD_W - 3 - g_textw(&F5, "Sourced from LINZ. CC BY 4.0"), UI_END - 9,
			     "Sourced from LINZ. CC BY 4.0", RGB(240, 240, 240), RGB(40, 40, 40));
	else
		g_text_r(&F5, LCD_W - 3, UI_END - 9, "LINZ CC BY 4.0", RGB(60, 60, 60));
	g_noclip();
}

static void mark_here(void)
{
	char name[NAV_NAME_LEN + 1] = "";
	uint16_t n;
	app_lock();
	if (panned) {
		int32_t lat, lon;
		world_to_ll(cx, cy, zv, &lat, &lon);
		n = navigate_mark_at(lat, lon, name);
	} else {
		n = navigate_mark(name);
	}
	app_unlock();
	if (n)
		ui_toast("Waypoint %03u marked", n);
	else
		ui_toast(panned ? "Couldn't mark it" : "Needs a GPS fix");
}

// The topo maps or the aerial photos, remembered across restarts
static bool layer_loaded;

static void layer_load(void)
{
	uint8_t l;
	layer_loaded = true;
	if (hw_kv_get("maplayer", &l, 1))
		tiles_use(l);
}

bool map_toggle_layer(void)
{
	if (!layer_loaded)
		layer_load();
	int want = tiles_layer() == TILES_AERIAL ? TILES_TOPO : TILES_AERIAL;
	if (!tiles_use(want)) {
		ui_toast(want == TILES_AERIAL ? "No aerial photos on the card" : "No topo maps on the card");
		return false;
	}
	uint8_t l = (uint8_t)want;
	hw_kv_set("maplayer", &l, 1);
	ui_toast(want == TILES_AERIAL ? "Aerial photos" : "Topo map");
	ui_dirty();
	return true;
}

const char *map_layer_name(void)
{
	if (!layer_loaded)
		layer_load();
	return tiles_layer() == TILES_AERIAL ? "Aerial photos" : "Topo";
}

// How far one step of the ball moves the map: a little for the first ones, to put the crosshair on a spot, and more as
// they come one after another
static int pan_step(int k)
{
	static uint32_t last;
	static int run, was;
	const uint32_t now = hw_ms();
	const bool turned = (was ^ 1) == k;	// (back the way it came: K_UP and K_DOWN are a pair, and K_LEFT and K_RIGHT)
	run = now - last < 150 && !turned ? run + 1 : 0;
	last = now;
	was = k;
	return run < 2 ? 8 : run < 5 ? 20 : 40;
}

static void going_there(int32_t lat, int32_t lon, const char *name)
{
	app_lock();
	navigate_goto_point(lat, lon, name);
	app_unlock();
	ui_toast("Going there: the dashed line");
}

static bool map_key(screen_t *s, int k)
{
	(void)s;
	station_t pick = { 0 };
	nav_view_t v;
	int32_t lat, lon;
	if (k >= K_UP && k <= K_RIGHT) {
		const int step = pan_step(k);
		cx += k == K_LEFT ? -step : k == K_RIGHT ? step : 0;
		cy += k == K_UP ? -step : k == K_DOWN ? step : 0;
		panned = true;
		sel_call[0] = 0;
		return true;
	}
	switch (k >= 'A' && k <= 'Z' ? k + 32 : k) {
	case 'i': case '+': set_zoom(zv + 1); return true;
	case 'o': case '-': set_zoom(zv - 1); return true;
	case 'c': case ' ':
		navigate_view(&v);
		if (!v.fix)
			ui_toast(G.present ? "No GPS fix yet" : "No GPS fitted");
		else if (!panned)
			ui_toast("You are in the middle");
		sel_call[0] = 0;
		center_on_me();
		return true;
	case 'n':
	case 'p':		// the APRS map: the next station heard, or the one before, picked and the map put on it
		if (heard_mode)
			step_station(k == 'n' || k == 'N' ? 1 : -1);
		return heard_mode;
	case K_OK:
		if (picked_station(&pick))
			scr_station_open(pick.call);
		else
			ui_menu();
		return true;
	case 'w': mark_here(); return true;
	case 'g':
		if (picked_station(&pick)) {
			going_there(pick.lat, pick.lon, pick.call);
		} else if (panned) {
			world_to_ll(cx, cy, zv, &lat, &lon);
			going_there(lat, lon, "MAP");
		} else {
			ui_toast("Roll the ball to the place first");
		}
		return true;
	case 's':
		navigate_view(&v);
		if (v.target.kind == NAV_TARGET_NONE)
			return false;
		app_lock();
		navigate_stop();
		app_unlock();
		ui_toast("Stopped");
		return true;
	case 'h':
		heard_mode = !heard_mode;
		scr.title = heard_mode ? "APRS map" : "Map";
		if (!heard_mode)
			sel_call[0] = 0;
		return true;
	case 'a':
		map_toggle_layer();
		return true;
	case 'l': scr_waypoints_open(); return true;
	case 't': scr_nav_menu(); return true;
	default:
		return false;
	}
}

// The bar: what is used all the time, in the same places. The rest is in the menu, what is done at a place first
static int map_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	static char at[48], stop[40], who[48];
	int n = 0;
	nav_view_t v;
	station_t pick = { 0 };
	navigate_view(&v);
	const bool sta = picked_station(&pick), aerial = tiles_layer() == TILES_AERIAL;
	snprintf(who, sizeof(who), "%s: message, voice, details", pick.call);
	a[n++] = (ui_act_t){ K_OK, sta ? UI_OPEN : UI_MENU, sta ? who : "" };
	if (!sta) {
		a[n++] = (ui_act_t){ 'w', NULL, panned ? "Mark a waypoint at the crosshair" : "Mark a waypoint where I am" };
		if (panned)
			a[n++] = (ui_act_t){ 'g', NULL, "Go to the crosshair" };
	} else {
		snprintf(at, sizeof(at), "Go to %s", pick.call);
		a[n++] = (ui_act_t){ 'g', NULL, at };
		a[n++] = (ui_act_t){ 'w', NULL, "Mark a waypoint there" };
	}
	if (v.target.kind != NAV_TARGET_NONE) {
		snprintf(stop, sizeof(stop), "Stop going to %s", v.target.name);
		a[n++] = (ui_act_t){ 's', NULL, stop };
	}
	a[n++] = (ui_act_t){ 'c', heard_mode ? "Me" : "Find me", "Back to where I am" };
	if (heard_mode) {
		a[n++] = (ui_act_t){ 'n', "Next", "The next station heard" };
		a[n++] = (ui_act_t){ 'p', NULL, "The station before" };
	}
	a[n++] = (ui_act_t){ 'i', heard_mode ? "In" : "Zoom in", "Zoom in" };
	a[n++] = (ui_act_t){ 'o', heard_mode ? "Out" : "Zoom out", "Zoom out" };
	a[n++] = (ui_act_t){ 'a', NULL, aerial ? "Show the topo map" : "Show the aerial photos" };
	a[n++] = (ui_act_t){ 'h', NULL, heard_mode ? "Show my track and waypoints" : "Show the stations heard" };
	a[n++] = (ui_act_t){ 'l', NULL, "List of waypoints" };
	a[n++] = (ui_act_t){ 't', NULL, "Tracks, trip and courses" };
	return n;
}

static void map_about(screen_t *s, char *b, size_t n)
{
	(void)s;
	nav_view_t v;
	int32_t lat, lon;
	char ll[32], d[40];
	navigate_view(&v);
	if (panned) {
		world_to_ll(cx, cy, zv, &lat, &lon);
		fmt_latlon(ll, sizeof(ll), lat, lon);
		from_me(&v, lat, lon, d, sizeof(d));
		snprintf(b, n, "At the crosshair: %s%s%s%s", ll, d[0] ? ", " : "", d, d[0] ? " from you" : "");
	} else if (v.fix) {
		fmt_latlon(ll, sizeof(ll), v.pos.lat, v.pos.lon);
		snprintf(b, n, "Where you are: %s. Roll the ball first for another place.", ll);
	} else {
		snprintf(b, n, "No GPS fix yet. Roll the ball first, to put the crosshair on a place.");
	}
}

static bool map_touch(screen_t *s, int how, int x, int y)
{
	(void)s;
	if (how == UI_DRAG) {
		cx -= x;
		cy -= y;
		panned = true;
		sel_call[0] = 0;
		return true;
	}
	if (how == UI_TAP && x >= ZB_X - 4 && y >= ZB_Y - 4 && y < ZB_Y + 2 * ZB_W + 12) {
		set_zoom(zv + (y < ZB_Y + ZB_W + 4 ? 1 : -1));
		return true;
	}
	if (y < MAP_Y + 15)
		return true;
	if (heard_mode && how == UI_TAP) {		// a station under the finger
		char call[TL_CALL_LEN] = "";
		int best = 18 * 18, sx, sy;
		int32_t lat = 0, lon = 0;
		app_lock();
		for (int i = 0; i < sta_count(); i++) {
			const station_t *st = sta_at(i);
			if (!st->pos)
				continue;
			to_screen(st->lat, st->lon, &sx, &sy);
			const int d = (sx - x) * (sx - x) + (sy - y) * (sy - y);
			if (d < best) {
				best = d;
				snprintf(call, sizeof(call), "%s", st->call);
				lat = st->lat;
				lon = st->lon;
			}
		}
		app_unlock();
		if (call[0]) {
			snprintf(sel_call, sizeof(sel_call), "%s", call);
			center_on(lat, lon);
			return true;
		}
	}
	cx += x - LCD_W / 2;			// the crosshair to where the finger is
	cy += y - (MAP_Y + MAP_H / 2);
	panned = true;
	sel_call[0] = 0;
	return how == UI_TAP;			// (held there: its menu)
}

static void map_tick(screen_t *s)
{
	(void)s;
	static uint32_t serial;
	nav_view_t v;
	navigate_view(&v);
	if (v.serial != serial) {
		serial = v.serial;
		ui_dirty();
	}
}

// The APRS map with a station heard picked and the map on where it was (Stations heard > Show on the APRS map)
void scr_map_show_station(const char *call)
{
	int32_t lat = 0, lon = 0;
	bool pos = false;
	app_lock();
	for (int i = 0; i < sta_count(); i++)
		if (tl_call_equal(sta_at(i)->call, call) && sta_at(i)->pos) {
			lat = sta_at(i)->lat;
			lon = sta_at(i)->lon;
			pos = true;
		}
	app_unlock();
	if (!pos) {
		ui_toast("%s hasn't sent a position", call);
		return;
	}
	snprintf(sel_call, sizeof(sel_call), "%s", call);
	center_on(lat, lon);
	scr_map_open(true);
}

void scr_map_open(bool heard)
{
	memset(&scr, 0, sizeof(scr));
	scr.title = heard ? "APRS map" : "Map";
	scr.draw = map_draw;
	scr.key = map_key;
	scr.tick = map_tick;
	scr.acts = map_acts;
	scr.about = map_about;
	scr.touch = map_touch;
	heard_mode = heard;
	if (!layer_loaded)
		layer_load();
	if (!panned)
		center_on_me();
	ui_push(&scr);
}

bool map_ready(void) { return tiles_any(); }
const char *map_missing(void)
{
	static char b[60];
	if (hw_sd_there())
		return "No maps on the card: it needs a maps folder";
	if (!strcmp(hw_sd_why(), "none in it"))
		return "No map: there is no card in the T-Deck";
	snprintf(b, sizeof(b), "The card can't be used: %s", hw_sd_why());
	return b;
}
const char *map_info(void) { return tiles_layer_info(TILES_TOPO); }
const char *map_aerial_info(void) { return tiles_layer_info(TILES_AERIAL); }
