// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The map: LINZ Topo50 (zoomed in) and Topo250 (zoomed out) tiles from the card, and round them and from further out the whole world
// where that is on it too, by day or in the night's colors (d), with the track, waypoints, the way
// to the target, where you are, and on the APRS map the stations heard. The ball moves the map (a crosshair then marks
// the middle: a little for a slow step, a screen for a flick, and it glides there); i and o zoom; c or Space comes back to you; its
// press opens the menu of what can be done there, to mark a waypoint before all. On the APRS map n and p step through
// the stations heard that sent a position: the one picked is ringed, the map goes to it, the top line says who it is,
// how far, which way and how long ago, and the press is for that station. With a touch screen a finger drags the map,
// a tap puts the crosshair where it is (or picks a station), and there are two buttons to zoom.
#include "app.h"
#include "ui/ui.h"
#include "tiles.h"
#include "labels.h"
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
#define ZMAX_DIGITAL 16		// (a hundred meters in the scale: closer in there is nothing more to see on this screen, but on the
				// aerial photos, where the card has them sharper still: fifty meters, and twenty)
#define ZALL 15			// so far in a pack has all there is; past that photos can be of some places only
#define ZMAX_WORLD 13		// (with nothing but the world on the card)
#define WORLD_UP 3		// so many zooms past its last one the world is magnified; closer in it has nothing to say

static screen_t scr;
static bool heard_mode;
static char sel_call[TL_CALL_LEN];	// the station picked on the APRS map, "" none
static bool panned;
static double cx, cy;		// the middle, world pixels at zoom zv
static int zv = 14;		// the view's zoom (above the pack's top it magnifies)
static int32_t clat, clon;	// the middle as lat/lon (1e-7)
// By night (S.night: the same switch as for all else here) the map is dark and what is on it light: dn() is the one or the other
static uint16_t dn(uint16_t day, uint16_t night) { return S.night ? night : day; }
#define SEA tiles_sea(false)
#define LAND dn(RGB(238, 236, 226), RGB(16, 16, 10))
#define AERIAL_SEA tiles_sea(true)					// the sea beside the aerial photos; ..
#define AERIAL_LAND dn(RGB(70, 80, 62), RGB(44, 50, 34))		// .. and where one is to come
#define PAPER dn(RGB(255, 255, 255), RGB(20, 18, 14))			// what is written on, over the map; ..
#define INK dn(RGB(0, 0, 0), RGB(214, 200, 176))			// .. and with
#define AHEAD 96		// so far outside of the picture the map is read too, so that it is there when it has been rolled there

// ---- The ball -----------------------------------------------------------------------------------------------------
// It gives coarse steps, one for each millimetre or so that it is rolled, so they only say where the map is to go: it glides there, picture
// by picture. A step by itself is a little way, to put the crosshair on a spot; the faster they come the further each goes, and a
// flick of the thumb is about a screen
#define STEP_LEAST 6.0f		// dots, for a step a good while after the last one
#define STEP_MOST 40.0f		// ... and for one of a flick
#define SLOW_MS 140.0f		// from one step to the next: this and more is slow
#define FAST_MS 25.0f
#define GLIDE_MS 70.0f		// in that time it goes two thirds of the way that is left
static float togo_x, togo_y;	// dots it has still to go
static float pace = SLOW_MS;	// ms from one step to the next, of late
static uint32_t rolled_ms, moved_ms;
static int8_t was_dx, was_dy;

static void stay(void) { togo_x = togo_y = 0; }	// where it is seen now is where it is

static void map_roll(screen_t *s, int dx, int dy, uint32_t ms)
{
	(void)s;
	const int n = abs(dx) + abs(dy);
	const uint32_t since = ms - rolled_ms;
	const bool back_x = dx * was_dx < 0, back_y = dy * was_dy < 0;
	if (!n)
		return;
	if (since > 400 || back_x || back_y)	// another roll of it, or back the way it came: a little at first
		pace = SLOW_MS;
	else
		for (int i = 0; i < n; i++)
			pace += ((float)since / (float)n - pace) * 0.6f;
	const float slow = pace >= SLOW_MS ? 1.0f : pace <= FAST_MS ? 0.0f : (pace - FAST_MS) / (SLOW_MS - FAST_MS);
	const float step = STEP_MOST + (STEP_LEAST - STEP_MOST) * slow;
	if (togo_x == 0 && togo_y == 0)
		moved_ms = hw_ms() - 20u;	// (it has been at rest: it sets off from here)
	togo_x = (back_x ? 0 : togo_x) + step * (float)dx;
	togo_y = (back_y ? 0 : togo_y) + step * (float)dy;
	if (dx)
		was_dx = dx < 0 ? -1 : 1;
	if (dy)
		was_dy = dy < 0 ? -1 : 1;
	rolled_ms = ms;
	panned = true;
	sel_call[0] = 0;
	ui_dirty();
}

static void glide(void)			// as far as it has got by this picture
{
	const uint32_t now = hw_ms(), dt = now - moved_ms;
	moved_ms = now;
	if (togo_x == 0 && togo_y == 0)
		return;
	float part = 1.0f - expf(-(float)(dt > 150 ? 150 : dt < 10 ? 10 : dt) / GLIDE_MS);
	if (fabsf(togo_x) + fabsf(togo_y) < 1.5f)
		part = 1.0f;
	cx += (double)(togo_x * part);
	cy += (double)(togo_y * part);
	togo_x -= togo_x * part;
	togo_y -= togo_y * part;
	if (togo_x != 0 || togo_y != 0)
		ui_dirty();		// the next one at once
}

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

// Overlays: lat/lon to the screen, linear about the middle (exact enough across one screen, but from far out: there each by itself)
#define ZFAR 9
static float kx, ky, kn, kc;
static void prep_proj(void)
{
	const double n = world_n(zv);
	cx -= floor(cx / n) * n;			// round the world as often as one likes, and up and down to its ends
	cy = cy < 0 ? 0 : cy > n - 1 ? n - 1 : cy;
	world_to_ll(cx, cy, zv, &clat, &clon);
	kx = (float)n / 360.0f / 1e7f;
	ky = kx / cosf((float)clat / 1e7f * (float)M_PI / 180.0f);
	kn = (float)(n / 2.0 / M_PI);
	kc = (float)(n / 2.0 - cy);
}

static void place(int32_t lat, int32_t lon, float *x, float *y)	// in dots from the middle of the map
{
	int64_t d = (int64_t)lon - clon;
	d += d > 1800000000 ? -3600000000LL : d < -1800000000 ? 3600000000LL : 0;	// (the nearer way round the world)
	*x = (float)d * kx;
	*y = zv < ZFAR ? kc - kn * asinhf(tanf((float)lat * (float)(M_PI / 180.0 / 1e7))) : -(float)((int64_t)lat - clat) * ky;
}

static void to_screen(int32_t lat, int32_t lon, int *x, int *y)
{
	float a, b;
	place(lat, lon, &a, &b);
	*x = LCD_W / 2 + (int)lroundf(a);
	*y = MAP_Y + MAP_H / 2 + (int)lroundf(b);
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
	stay();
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
	stay();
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

// The world under the map that is picked, with the same sea; -1: it isn't on the card
static int world(void)
{
	return !tiles_has(TILES_WORLD_PALE) ? -1 : tiles_layer() == TILES_AERIAL && tiles_ready() ? TILES_WORLD_DEEP : TILES_WORLD_PALE;
}

static bool photos(void) { return tiles_ready() && tiles_layer() == TILES_AERIAL; }

static void set_zoom(int z)
{
	const int out = world() >= 0 ? 0 : tiles_ready() && tiles_zmin() > ZMIN ? tiles_zmin() : ZMIN;	// (further out the card has nothing)
	int in = world() >= 0 && !tiles_ready() ? ZMAX_WORLD : ZMAX_DIGITAL;
	const int top = photos() ? tiles_zmax() : in;	// (the photos' closest, that is in a town or two: is there one at this spot?)
	for (; in < z && in < top; in++) {
		const double f = ldexp(1.0, in + 1 - zv) / 256;
		if (zv <= in && !tiles_there(TILES_AERIAL, (uint8_t)(in + 1), (uint32_t)(cx * f), (uint32_t)(cy * f)))
			break;
	}
	if (z < out || z > in) {
		ui_toast(z < out ? "As far out as it goes" : in < top ? "No closer photos here" : "As close as it goes");
		z = z < out ? out : in;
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
// Part of tile t, w x h dots of it from (ox, oy), magnified f times to the screen at (sx, sy)
static void blow_up(const uint16_t *t, int sx, int sy, int f, int ox, int oy, int w, int h)
{
	uint16_t *fb = hw_fb();
	const int x0 = sx < 0 ? 0 : sx, x1 = sx + w * f > LCD_W ? LCD_W : sx + w * f;
	const int y0 = sy < MAP_Y ? MAP_Y : sy, y1 = sy + h * f > UI_END ? UI_END : sy + h * f;
	if (x0 >= x1)
		return;
	for (int y = y0; y < y1; y++) {
		uint16_t *to = fb + y * LCD_W;
		if (y > y0 && (y - sy) % f) {		// the row of the tile that the last one was, once more
			memcpy(to + x0, to + x0 - LCD_W, (size_t)(x1 - x0) * 2);
			continue;
		}
		const uint16_t *from = t + (oy + (y - sy) / f) * 256 + ox + (x0 - sx) / f;
		int left = f - (x0 - sx) % f;
		for (int x = x0; x < x1; x++) {
			to[x] = *from;
			if (!--left) {
				left = f;
				from++;
			}
		}
	}
}

static void shrink(const uint16_t *t, int sx, int sy)	// to half its size: every other dot of it
{
	uint16_t *fb = hw_fb();
	const int x0 = sx < 0 ? 0 : sx, x1 = sx + 128 > LCD_W ? LCD_W : sx + 128;
	for (int y = sy < MAP_Y ? MAP_Y : sy; y < sy + 128 && y < UI_END; y++)
		for (int x = x0; x < x1; x++)
			fb[y * LCD_W + x] = t[(y - sy) * 512 + (x - sx) * 2];
}

// One that is still to come from the card: what is here of the same place on the map further out, or further in, until it has
static void meanwhile(int layer, int zt, uint32_t tx, uint32_t ty, int sx, int sy, int f)
{
	for (int up = 1; up <= 4 && zt - up >= tiles_layer_zmin(layer); up++) {
		const uint16_t *t = tiles_peek(layer, (uint8_t)(zt - up), tx >> up, ty >> up);
		const uint32_t m = (1u << up) - 1u;
		const int n = 256 >> up;
		if (t) {
			blow_up(t, sx, sy, f << up, (int)(tx & m) * n, (int)(ty & m) * n, n, n);
			return;
		}
	}
	g_fill(sx, sy, 256 * f, 256 * f, layer == TILES_AERIAL ? AERIAL_LAND : LAND);
	for (uint32_t i = 0; i < 4 && f == 1 && zt < tiles_layer_zmax(layer); i++) {
		const uint16_t *t = tiles_peek(layer, (uint8_t)(zt + 1), tx * 2 + (i & 1), ty * 2 + (i >> 1));
		if (t)
			shrink(t, sx + (int)(i & 1) * 128, sy + (int)(i >> 1) * 128);
	}
}

// What the world has of the square at (sx, sy), which is tile (tx, ty) of zoom zt, magnified f times. False: nothing, or it is still to come
static bool from_world(int layer, int zt, uint32_t tx, uint32_t ty, int sx, int sy, int f, int far, bool seen)
{
	int z = zt < TILES_WORLD_HOME ? zt : TILES_WORLD_HOME;
	const int s = TILES_WORLD_HOME - z;
	const uint32_t hx = tx >> (zt - z), hy = ty >> (zt - z);
	if (z > TILES_WORLD_ALL && (((hx + 1) << s) <= TILES_HOME_X0 || hx << s > TILES_HOME_X1 || ((hy + 1) << s) <= TILES_HOME_Y0 || hy << s > TILES_HOME_Y1))
		z = TILES_WORLD_ALL;
	if (z == TILES_WORLD_ALL && (ty >> (zt - z) < TILES_WORLD_Y0 || ty >> (zt - z) > TILES_WORLD_Y1))
		z--;
	if (z > tiles_layer_zmax(layer))
		z = tiles_layer_zmax(layer);
	const int up = zt - z, n = 256 >> up;
	if (zv - z > WORLD_UP)
		return false;
	int how;
	const uint16_t *t = tiles_look(layer, (uint8_t)z, tx >> up, ty >> up, far, &how);
	const uint32_t m = (1u << up) - 1u;
	if (!t || !seen)
		return false;
	if (f << up == 1)
		g_blit(sx, sy, 256, 256, t, 256);
	else
		blow_up(t, sx, sy, f << up, (int)(tx & m) * n, (int)(ty & m) * n, n, n);
	return true;
}

// The square of that map, or, where it has none so close in, the same place from *up zooms further out
static const uint16_t *nearest(int layer, int zt, uint32_t tx, uint32_t ty, int far, int *how, int *up)
{
	*up = zt > tiles_layer_zmax(layer) ? zt - tiles_layer_zmax(layer) : 0;
	for (;; ++*up) {
		const int z = zt - *up;
		const uint16_t *t = tiles_look(layer, (uint8_t)z, tx >> *up, ty >> *up, far, how);
		if (t || *how != TILE_NONE || z <= ZALL || z <= tiles_layer_zmin(layer))
			return t;
	}
}

static void draw_tiles(void)
{
	const int w = world();
	const bool mine = tiles_ready() && (zv >= tiles_zmin() || w < 0);	// (else there is only the world)
	if (!mine && w < 0) {
		g_fill(0, MAP_Y, LCD_W, MAP_H, LAND);
		return;
	}
	const int most = mine ? tiles_zmax() : TILES_WORLD_HOME;
	int zt = zv > most ? most : zv;
	if (mine && zt < tiles_zmin())
		zt = tiles_zmin();
	int f = 1 << (zv - zt > 0 ? zv - zt : 0);
	double scale = ldexp(1.0, zt - zv);		// tile-zoom pixels per view pixel
	double wx0 = cx * scale - (LCD_W / 2) * scale, wy0 = cy * scale - (MAP_H / 2) * scale;
	double wx1 = wx0 + LCD_W * scale, wy1 = wy0 + MAP_H * scale;
	if (zv < zt) {	// zoomed out past the pack: show what there is of the top level, shrunk is too slow; fill
		g_fill(0, MAP_Y, LCD_W, MAP_H, LAND);
		return;
	}
	const int64_t ntile = (int64_t)1 << zt;
	const bool aerial = tiles_layer() == TILES_AERIAL;
	const bool under = aerial && tiles_has(TILES_TOPO) && zt >= tiles_layer_zmin(TILES_TOPO) && zt - tiles_layer_zmax(TILES_TOPO) <= 2;
	const double more = AHEAD * scale;
	const int size = 256 * f;
	tiles_begin();
	g_clip(0, MAP_Y, LCD_W, MAP_H);
	for (int64_t ty = (int64_t)floor((wy0 - more) / 256); ty <= (int64_t)floor((wy1 + more) / 256); ty++) {
		for (int64_t tx = (int64_t)floor((wx0 - more) / 256); tx <= (int64_t)floor((wx1 + more) / 256); tx++) {
			const int sx = (int)lround((tx * 256 - wx0) / scale), sy = MAP_Y + (int)lround((ty * 256 - wy0) / scale);
			const bool seen = sx < LCD_W && sx + size > 0 && sy < UI_END && sy + size > MAP_Y;
			if (ty < 0 || ty >= ntile) {
				if (seen)
					g_fill(sx, sy, size, size, aerial ? AERIAL_SEA : SEA);
				continue;
			}
			const uint32_t tx_ = (uint32_t)(((tx % ntile) + ntile) % ntile);	// (round the world: east of 180 degrees is west)
			// (what is in the middle comes first, and what isn't in the picture yet last)
			const int far = abs(sx + size / 2 - LCD_W / 2) + abs(sy + size / 2 - (MAP_Y + MAP_H / 2)) + (seen ? 0 : TILE_NEAR);
			int layer = tiles_layer(), how, up = 0;
			const uint16_t *t = NULL;
			if (!mine) {
				if (!from_world(w, zt, tx_, (uint32_t)ty, sx, sy, f, far, seen) && seen)
					g_fill(sx, sy, size, size, aerial ? AERIAL_SEA : SEA);
				continue;
			}
			t = nearest(layer, zt, tx_, (uint32_t)ty, far, &how, &up);
			if (how == TILE_NONE && under) {	// no photo here: the topo map, where there is one
				int also, more_up;
				t = nearest(TILES_TOPO, zt, tx_, (uint32_t)ty, far, &also, &more_up);
				if (also != TILE_NONE) {
					layer = TILES_TOPO;
					how = also;
					up = more_up;
				}
			}
			if (!t && how == TILE_NONE && w >= 0 && from_world(w, zt, tx_, (uint32_t)ty, sx, sy, f, far, seen))
				continue;	// (nothing here on the map that is picked: the world)
			if (!seen)
				continue;
			if (!t && how == TILE_NONE)
				g_fill(sx, sy, size, size, aerial ? AERIAL_SEA : SEA);
			else if (!t)
				meanwhile(layer, zt, tx_, (uint32_t)ty, sx, sy, f);
			else if (f << up == 1)
				g_blit(sx, sy, 256, 256, t, 256);
			else
				blow_up(t, sx, sy, f << up, (int)(tx_ & ((1u << up) - 1u)) * (256 >> up), (int)((uint32_t)ty & ((1u << up) - 1u)) * (256 >> up),
					256 >> up, 256 >> up);
		}
	}
	g_noclip();
	// ... and last of all the same places from further out, round about: something to show where the ball has been faster than the card
	const int up = zt - 2;
	if (mine && up >= tiles_layer_zmin(tiles_layer())) {
		const double wide = LCD_W * scale;
		for (int64_t ty = (int64_t)floor((wy0 - wide) / 1024); ty <= (int64_t)floor((wy1 + wide) / 1024); ty++)
			for (int64_t tx = (int64_t)floor((wx0 - wide) / 1024); tx <= (int64_t)floor((wx1 + wide) / 1024); tx++) {
				int how;
				if (ty >= 0 && ty < ntile >> 2 && tx >= 0 && tx < ntile >> 2)
					(void)tiles_look(tiles_layer(), (uint8_t)up, (uint32_t)tx, (uint32_t)ty, 2 * TILE_NEAR, &how);
			}
	}
}

// ---- Overlays -----------------------------------------------------------------------------------------------------
// The track is in the flash, and to read all of a long one from there for each picture would take longer than all the rest. So there is a
// copy of it, the newest TRACK_MOST points, which is kept up with (navigate_track_after)
#define TRACK_MOST 20000
typedef struct {
	int32_t lat, lon;		// the lowest bit of lon: a segment begins with it (a hundredth of a meter either way is nothing)
} tpt_t;
static EXT_BSS tpt_t tk[TRACK_MOST];
static int ntk;
static nav_track_at_t tk_end;
static bool tk_any;			// tk_end is a place
static uint32_t tk_points;		// how many the track had then
static uint16_t tk_gone;		// ... and how many times some of it had been deleted (a tablet that keeps a copy asks for that)

static bool tk_add(const nav_point_t *p, const nav_track_at_t *at, void *from_oldest)
{
	(void)at;
	if (*(bool *)from_oldest) {	// (it isn't the track that this is a copy of any more)
		ntk = 0;
		*(bool *)from_oldest = false;
	}
	if (ntk == TRACK_MOST) {
		ntk -= TRACK_MOST / 4;
		memmove(tk, tk + TRACK_MOST / 4, (size_t)ntk * sizeof(tk[0]));
	}
	tk[ntk].lat = p->lat;
	tk[ntk++].lon = (p->lon & ~1) | (p->seg_start ? 1 : 0);
	return true;
}

static void track_sync(const nav_view_t *v)
{
	uint8_t waiting;
	uint16_t gone;
	navigate_track_forgets(&waiting, &gone);
	if (v->points == tk_points && gone == tk_gone)
		return;
	if (v->points < tk_points || gone != tk_gone)	// some of it isn't there any more: all of it again
		tk_any = false;
	tk_gone = gone;
	bool oldest = false;
	nav_track_at_t end = tk_end;
	(void)navigate_track_after(tk_any ? &tk_end : NULL, 0x7FFFFFFFu, &oldest, &end, tk_add, &oldest);
	if (oldest)			// (nothing came: there is none)
		ntk = 0;
	tk_any = v->points > 0;
	tk_end = end;
	tk_points = v->points;
}

static void draw_track(void)
{
	const uint16_t c = dn(RGB(200, 30, 140), RGB(232, 60, 160));
	int px = 0, py = 0;
	bool have = false;
	for (int i = 0; i < ntk; i++) {
		float fx, fy;
		place(tk[i].lat, tk[i].lon, &fx, &fy);
		const int x = LCD_W / 2 + (int)fx, y = MAP_Y + MAP_H / 2 + (int)fy;
		if (tk[i].lon & 1)
			have = false;
		if (have && abs(x - px) + abs(y - py) < 3 && i + 1 < ntk && !(tk[i + 1].lon & 1))
			continue;		// too near the last one to be seen apart from it
		if (have && !((x < 0 && px < 0) || (x >= LCD_W && px >= LCD_W) || (y < MAP_Y && py < MAP_Y) || (y >= UI_END && py >= UI_END)) &&
		    abs(x - px) < 2000 && abs(y - py) < 2000)
			g_line_w(px, py, x, y, 3, c);
		px = x;
		py = y;
		have = true;
	}
}

static bool wpt_pt(const nav_wpt_t *w, void *c)
{
	(void)c;
	int x, y;
	to_screen(w->lat, w->lon, &x, &y);
	if (x < -40 || x > LCD_W + 40 || y < MAP_Y - 20 || y > UI_END + 20)
		return true;
	g_fill(x - 3, y - 3, 7, 7, dn(RGB(20, 40, 160), RGB(110, 150, 255)));
	g_rect(x - 4, y - 4, 9, 9, PAPER);
	g_text_plate(&F6, x + 6, y - 6, w->name, dn(RGB(20, 20, 20), RGB(160, 184, 255)), dn(RGB(255, 255, 235), RGB(20, 18, 14)));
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
	uint16_t c = dn(RGB(230, 30, 30), RGB(255, 70, 50));
	if (v->moving && v->pos.course != NAV_COURSE_NONE) {
		int a = v->pos.course;
		int s = nav_sin_q14(a), co = nav_cos_q14(a);
		int tx = x + 12 * s / 16384, ty = y - 12 * co / 16384;
		int lx = x + (-7 * co - 6 * s) / 16384, ly = y + (-7 * s + 6 * co) / 16384;
		int rx = x + (7 * co - 6 * s) / 16384, ry = y + (7 * s + 6 * co) / 16384;
		g_ftri(tx, ty, lx, ly, rx, ry, c);
	} else {
		g_circle(x, y, 7, c);
		g_circle(x, y, 8, PAPER);
		g_fcircle(x, y, 3, c);
	}
}

static void draw_scale(void)
{
	uint32_t mpp10 = m_per_px10();
	static const uint32_t steps[] = { 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000,
					  200000, 500000, 1000000, 2000000, 5000000 };
	uint32_t m = steps[0];
	for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
		if (steps[i] * 10 / (mpp10 ? mpp10 : 1) <= 110)
			m = steps[i];
	int w = (int)lround(m / (156543.03 * cos(clat / 1e7 * M_PI / 180.0) / (double)(1u << zv)));	// (close in a tenth of a meter a dot is too coarse for it)
	int x = 8, y = UI_END - 8;
	g_fill(x - 2, y - 13, w + 50, 18, PAPER);
	g_fill(x, y, w, 3, INK);
	g_vline(x, y - 4, 7, INK);
	g_vline(x + w - 1, y - 4, 7, INK);
	char b[16];
	fmt_dist(b, sizeof(b), m);
	g_text(&F6, x + w + 4, y - 9, b, INK);
}

// ---- Names --------------------------------------------------------------------------------------------------------
// Over the photos, which have none, and over the topo maps at the zooms where their own are too small to be read: zoom 13 is Topo50 at half
// its size, and 11 and further out Topo250 at half of its and less. At 12, and from 14 on, the map's own are large enough
static bool names_on = true;
#define NAMES_MOST 18
typedef struct { int x0, y0, x1, y1; } box_t;
static struct {
	box_t box[NAMES_MOST + 8];
	int n;				// boxes that are taken
	struct { const char *text; uint8_t len; int x, y; } put[NAMES_MOST];
	int nput;
	double ox, oy;			// the world pixel at the map's top left
	bool photos, dark;		// over photos; over them, or by night
} nm;

static bool taken(const box_t *b)
{
	for (int i = 0; i < nm.n; i++)
		if (b->x0 < nm.box[i].x1 && b->x1 > nm.box[i].x0 && b->y0 < nm.box[i].y1 && b->y1 > nm.box[i].y0)
			return true;
	return false;
}

// What is under it made paper, or dusk, by three parts of four; then the letters, and the macrons over theirs
static void write_name(const font_t *f, int x, int y, const char *s, int len, uint16_t ink)
{
	char t[64];
	len = len > (int)sizeof(t) - 1 ? (int)sizeof(t) - 1 : len;
	for (int i = 0; i < len; i++) {
		const uint8_t c = (uint8_t)s[i];
		t[i] = c >= 0x80 && c <= 0x89 ? "aeiouAEIOU"[c - 0x80] : (char)c;
	}
	t[len] = 0;
	uint16_t *fb = hw_fb();
	const uint16_t wash = nm.dark ? RGB(0, 0, 0) : RGB(255, 255, 250);
	for (int v = y + 1; v < y + f->h - 1; v++)
		for (int u = x - 2; u < x + len * f->w + 2; u++)
			if (u >= 0 && u < LCD_W && v >= MAP_Y && v < UI_END)
				fb[v * LCD_W + u] = g_mix(wash, fb[v * LCD_W + u], nm.dark ? 140 : 176);
	g_text(f, x, y, t, ink);
	for (int i = 0; i < len; i++) {
		const uint8_t c = (uint8_t)s[i];
		if (c >= 0x80 && c <= 0x89)
			g_hline(x + i * f->w + 1, y + (c < 0x85 ? f->h * 3 / 16 : f->h / 12), f->w - 3, ink);
	}
}

static void mark(const label_t *l, int x, int y)		// a hilltop on a photo; a hut on either
{
	const uint16_t edge = nm.dark ? RGB(0, 0, 0) : RGB(255, 255, 255);
	if (l->kind == LB_HUT) {
		g_fill(x - 4, y - 2, 9, 7, edge);
		g_ftri(x, y - 7, x - 6, y - 1, x + 6, y - 1, edge);
		const uint16_t c = S.night ? RGB(240, 150, 70) : nm.dark ? RGB(255, 190, 60) : RGB(150, 20, 0);
		g_fill(x - 3, y - 1, 7, 5, c);
		g_ftri(x, y - 5, x - 4, y - 1, x + 4, y - 1, c);
	} else {
		g_ftri(x, y - 5, x - 5, y + 4, x + 5, y + 4, edge);
		g_ftri(x, y - 3, x - 3, y + 2, x + 3, y + 2, dn(RGB(255, 255, 255), RGB(226, 214, 190)));
	}
}

static bool put_name(const label_t *l, void *ctx)
{
	(void)ctx;
	const int px = (int)lround(l->x - nm.ox), py = MAP_Y + (int)lround(l->y - nm.oy);	// (in the picture: it is asked for no others)
	for (int i = 0; i < nm.nput; i++)	// a stream has its name again and again: once in a picture
		if (nm.put[i].len == l->len && !memcmp(nm.put[i].text, l->text, l->len) && abs(nm.put[i].x - px) < 220 && abs(nm.put[i].y - py) < 160)
			return true;
	const font_t *f = l->from <= 13 ? &F8 : &F6;
	const int w = l->len * f->w, h = f->h;
	const bool marked = l->kind == LB_HUT || (l->kind == LB_HILL && nm.photos && l->from >= 12), middle = !marked && l->kind != LB_HILL;
	const int at[5][2] = { { px - w / 2, py - h / 2 }, { px + 8, py - h / 2 }, { px - w - 8, py - h / 2 }, { px - w / 2, py - h - 6 }, { px - w / 2, py + 6 } };
	for (int i = middle ? 0 : 1; i < 5; i++) {
		const box_t b = { at[i][0] - 3, at[i][1] + 1, at[i][0] + w + 3, at[i][1] + h - 1 }, m = { px - 7, py - 7, px + 7, py + 6 };
		if (b.x0 < 2 || b.x1 > LCD_W - 2 || b.y0 < MAP_Y + 16 || b.y1 > UI_END - 2 || taken(&b) || (marked && taken(&m)))
			continue;
		static const uint16_t ink[3][LB_KINDS] = {
			{ RGB(0, 0, 0), RGB(70, 36, 0), RGB(0, 60, 170), RGB(20, 20, 20), RGB(140, 10, 0), RGB(0, 90, 30) },
			{ RGB(255, 255, 255), RGB(255, 236, 200), RGB(150, 220, 255), RGB(255, 255, 255), RGB(255, 200, 90), RGB(170, 240, 170) },
			{ RGB(226, 214, 190), RGB(222, 184, 132), RGB(116, 176, 236), RGB(226, 214, 190), RGB(240, 150, 70), RGB(128, 190, 124) } };
		if (marked) {
			mark(l, px, py);
			nm.box[nm.n++] = m;
		}
		write_name(f, at[i][0], at[i][1], l->text, l->len, ink[S.night ? 2 : nm.dark][l->kind]);
		nm.box[nm.n++] = b;
		nm.put[nm.nput].text = l->text;
		nm.put[nm.nput].len = l->len;
		nm.put[nm.nput].x = px;
		nm.put[nm.nput++].y = py;
		break;
	}
	return nm.nput < NAMES_MOST && nm.n + 2 < (int)(sizeof(nm.box) / sizeof(nm.box[0]));
}

static void draw_names(const nav_view_t *v)
{
	nm.photos = tiles_layer() == TILES_AERIAL && tiles_ready();
	nm.dark = nm.photos || S.night;
	if (!names_on || !labels_there() || (!nm.photos && tiles_ready() && zv >= tiles_zmin() && (zv == 12 || zv >= 14)) || zv < 6)
		return;
	nm.n = nm.nput = 0;
	nm.ox = cx - LCD_W / 2;
	nm.oy = cy - MAP_H / 2;
	nm.box[nm.n++] = (box_t){ 0, UI_END - 22, 126, UI_END };			// the scale
	nm.box[nm.n++] = (box_t){ LCD_W - 24, MAP_Y + 15, LCD_W, MAP_Y + 48 };		// north
	nm.box[nm.n++] = (box_t){ LCD_W - 150, UI_END - 10, LCD_W, UI_END };		// whose map it is
	if (ui_fingers())
		nm.box[nm.n++] = (box_t){ ZB_X - 2, ZB_Y - 2, LCD_W, ZB_Y + 2 * ZB_W + 12 };
	if (v->fix) {
		int x, y;
		to_screen(v->pos.lat, v->pos.lon, &x, &y);
		nm.box[nm.n++] = (box_t){ x - 12, y - 12, x + 12, y + 12 };
	}
	labels_each(zv, nm.ox + 4, nm.oy + 4, nm.ox + LCD_W - 4, nm.oy + MAP_H - 4, put_name, NULL);
}

// Black with white round it, and by night the other way about: to be seen on a map and on a photo
static void crosshair(int x, int y)
{
	for (int t = 0; t < 2; t++) {
		const uint16_t c = t ? dn(RGB(0, 0, 0), RGB(255, 240, 210)) : dn(RGB(255, 255, 255), RGB(0, 0, 0));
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
	uint16_t deg;
	fmt_dist(d, sizeof(d), app_way(v->pos.lat, v->pos.lon, lat, lon, &deg));
	fmt_bearing(br, sizeof(br), deg);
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
	g_ftri(LCD_W - 14, MAP_Y + 20, LCD_W - 19, MAP_Y + 32, LCD_W - 9, MAP_Y + 32, dn(RGB(200, 20, 20), RGB(230, 60, 40)));
	g_text(&F6, LCD_W - 17, MAP_Y + 33, "N", INK);
	if (!map_ready()) {
		char why[60];
		snprintf(why, sizeof(why), "%s", map_missing());
		g_text_plate(&F6, (LCD_W - g_textw(&F6, why)) / 2, MAP_Y + 50, why, INK, PAPER);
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
	if (zv > ZMAX_DIGITAL && !photos())	// (the topo map was picked, or the card is out: the closest steps are the photos' alone)
		set_zoom(ZMAX_DIGITAL);
	if (!panned && v.fix)
		ll_to_world(v.pos.lat, v.pos.lon, zv, &cx, &cy);
	else
		glide();
	prep_proj();
	tiles_night(S.night);
	draw_tiles();
	g_clip(0, MAP_Y, LCD_W, MAP_H);
	draw_names(&v);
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
				g_circle(x, y, 8, INK);
				g_circle(x, y, 9, INK);
			}
			g_text_plate(&F6, x + (sel ? 12 : 7), y - 6, st->call, sel ? RGB(255, 255, 255) : dn(RGB(0, 0, 0), RGB(255, 190, 110)),
				     sel ? dn(RGB(200, 100, 0), RGB(150, 74, 0)) : dn(RGB(255, 236, 200), RGB(30, 20, 8)));
		}
	} else {
		track_sync(&v);
		draw_track();
		navigate_wpt_each(wpt_pt, NULL);
		if (v.fix && v.target.kind != NAV_TARGET_NONE) {
			int x0, y0, x1, y1;
			to_screen(v.pos.lat, v.pos.lon, &x0, &y0);
			to_screen(v.target.lat, v.target.lon, &x1, &y1);
			g_dashed(x0, y0, x1, y1, 6, 4, dn(RGB(20, 40, 160), RGB(110, 150, 255)));
		}
	}
	app_unlock();
	draw_me(&v);
	draw_info(&v);
	draw_scale();
	if (world() >= 0 && (!tiles_ready() || zv < tiles_zmin()))
		g_text_plate(&F5, LCD_W - 3 - g_textw(&F5, "Natural Earth, LINZ, NASA"), UI_END - 9, "Natural Earth, LINZ, NASA",
			     dn(RGB(240, 240, 240), RGB(150, 140, 124)), dn(RGB(40, 40, 40), RGB(14, 12, 10)));
	else if (tiles_layer() == TILES_AERIAL)	// LINZ's credit for its imagery, on a plate: grey on the photos is lost
		g_text_plate(&F5, LCD_W - 3 - g_textw(&F5, "Sourced from LINZ. CC BY 4.0"), UI_END - 9,
			     "Sourced from LINZ. CC BY 4.0", dn(RGB(240, 240, 240), RGB(150, 140, 124)), dn(RGB(40, 40, 40), RGB(14, 12, 10)));
	else
		g_text_r(&F5, LCD_W - 3, UI_END - 9, "LINZ CC BY 4.0", dn(RGB(60, 60, 60), RGB(150, 140, 124)));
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
	if (hw_kv_get("mapnames", &l, 1))
		names_on = l != 0;
}

int map_names(void)
{
	if (!layer_loaded)
		layer_load();
	return labels_there() ? names_on : -1;
}

void map_names_toggle(void)
{
	if (map_names() < 0)
		return;
	names_on = !names_on;
	const uint8_t l = names_on;
	hw_kv_set("mapnames", &l, 1);
	ui_toast(names_on ? "Names over the map" : "No names over the map");
	ui_dirty();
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

void map_night_toggle(void)		// all of the T-Deck, not only the map
{
	S.night = !S.night;
	gfx_theme(S.night);
	settings_save();
	ui_toast(S.night ? "Night colors. D: day again" : "Day colors");
	ui_dirty();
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
		map_roll(s, k == K_LEFT ? -1 : k == K_RIGHT ? 1 : 0, k == K_UP ? -1 : k == K_DOWN ? 1 : 0, hw_ms());
		return true;
	}
	stay();				// (what is done now is done where the crosshair is seen)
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
	case 'e':
		map_names_toggle();
		return map_names() >= 0;
	case 'd':
		map_night_toggle();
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
	a[n++] = (ui_act_t){ 'c', "Me", "Back to where I am" };
	const ui_act_t other = { 'a', aerial ? "Topo" : "Aerial", aerial ? "Show the topo map" : "Show the aerial photos" };	// (what it will be)
	const ui_act_t dark = { 'd', NULL, S.night ? "Day colors again" : "Dark, for the night" };
	if (!heard_mode) {
		a[n++] = other;
		a[n++] = dark;
	}
	if (heard_mode) {
		a[n++] = (ui_act_t){ 'n', "Next", "The next station heard" };
		a[n++] = (ui_act_t){ 'p', NULL, "The station before" };
	}
	a[n++] = (ui_act_t){ 'i', "In", "Zoom in" };
	a[n++] = (ui_act_t){ 'o', "Out", "Zoom out" };
	if (heard_mode) {
		a[n++] = other;
		a[n++] = dark;
	}
	if (map_names() >= 0)
		a[n++] = (ui_act_t){ 'e', NULL, names_on ? "Hide the place names" : "Show the place names" };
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
	stay();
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
	scr.roll = map_roll;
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

bool map_card(const char *root)		// a card has come
{
	labels_open(root);
	return tiles_open(root);
}
bool map_ready(void) { return tiles_any() || tiles_has(TILES_WORLD_PALE); }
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
const char *map_world_info(void) { return tiles_layer_info(TILES_WORLD_PALE); }
