// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The map on the T-Display P4: LINZ's topo maps, the aerial photos or the sea floor off the card (docs/maps.md), moved
// with a finger, zoomed with two, with everything the radio knows on top of it: the track, the waypoints, the way to
// the target, the stations heard, and you. A tap on a station or a waypoint says what it is and what can be done with
// it; a finger held on the map does the same for that spot. While it moves it is drawn quickly, and when it comes to
// rest once more, smoothly.
#include "p4app.h"
#include "deep.h"
#include "sea3d.h"
#include "tcache.h"
#include "../names.h"
#include "navigate/nav_geo.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define ZMIN 5.0f		// (without the world on the card: with it, until that is as wide as the map)
#define ZMAX 18.0f
#define ZSTART 15.0f		// one map pixel to one of the screen's: close to the paper map's 1:50,000 at this pitch
#define SLOP 14
#define TAP_R 44		// a tap this near a mark is on it

static const uint16_t PALE_SEA = TILES_PALE_SEA, PALE_LAND = RGB(238, 236, 226), AERIAL_SEA = TILES_AERIAL_SEA;

static const uint16_t C_TRACK = RGB(200, 30, 140), C_WPT = RGB(20, 40, 160), C_STA = RGB(214, 104, 0),
	C_ME = RGB(224, 26, 26), C_PHOTO = RGB(112, 48, 160);

// ---- The view -----------------------------------------------------------------------------------------------------
// Where the map is on the screen: all there is between the bars, whichever way the radio is held (map_box)
static struct { int x, y, w, h; } area = { 0, UI_STATUS, LCD_W, LCD_H - UI_STATUS - UI_TABS };
#define MID_X (area.x + area.w / 2)
#define MID_Y (area.y + area.h / 2)
static double cx = -1, cy;		// the middle, as a part of the whole world: 0 .. 1 each way (Web Mercator)
static float zoom = ZSTART;
static bool follow = true;		// it stays on you
static int32_t clat, clon;		// the middle, 1e-7 degree

static void ll_to_world(int32_t lat, int32_t lon, double *x, double *y)
{
	double la = lat / 1e7 * M_PI / 180.0;
	*x = (lon / 1e7 + 180.0) / 360.0;
	*y = (1.0 - log(tan(la) + 1.0 / cos(la)) / M_PI) / 2.0;
}

static void world_to_ll(double x, double y, int32_t *lat, int32_t *lon)
{
	*lon = (int32_t)((x * 360.0 - 180.0) * 1e7);
	*lat = (int32_t)(atan(sinh(M_PI * (1.0 - 2.0 * y))) * 180.0 / M_PI * 1e7);
}

static double world_px(void) { return 256.0 * pow(2.0, zoom); }	// the whole world's width at this zoom, pixels

// Points to the screen: a cubic about the middle, right to a pixel or two over the whole screen at every zoom, and
// cheap enough for a track of thousands. Farther than 3 degrees from the middle, where only the way there matters, the
// real thing in floats (a cubic's far ends go their own way)
static float kx, k1, k2, k3, kr, kc;
static void prep(void)
{
	world_to_ll(cx, cy, &clat, &clon);
	double n = world_px(), la = clat / 1e7 * M_PI / 180.0, sec = 1.0 / cos(la), t = tan(la), r = n / (2.0 * M_PI);
	kx = (float)(n / 360.0 / 1e7);
	double u = M_PI / 180.0 / 1e7;		// radians in a unit
	k1 = (float)(r * sec * u);
	k2 = (float)(r * sec * t * u * u / 2.0);
	k3 = (float)(r * sec * (1.0 + 2.0 * t * t) * u * u * u / 6.0);
	kr = (float)r;
	kc = asinhf((float)t);
}

// The 3D page has the same waypoints, stations and photos on it, the way to go, their cards and their buttons, all drawn by what is here
// (map_over3d). Where a place is on the glass its picture says then (deep.h), and that nothing of it is to be seen
static bool in3d, still3d;		// that is being done; and its picture is at rest
static bool behind;			// there is ground in front of the place that was asked for last
#define IN3D	40			// what is tapped there is these numbers and so many more: the page has buttons of its own

static void to_screen(int32_t lat, int32_t lon, float *x, float *y)
{
	behind = false;
	if (in3d) {
		if (!deep_glass(lat, lon, x, y, &behind))
			*x = *y = -1e6f;
		return;
	}
	float d = (float)(lat - clat);
	int64_t e = (int64_t)lon - clon;	// the short way round: the Chathams are across the date line
	e = e > 1800000000 ? e - 3600000000 : e < -1800000000 ? e + 3600000000 : e;
	*x = (float)MID_X + (float)e * kx;
	if (fabsf(d) < 3e7f) {
		*y = (float)MID_Y - d * (k1 + d * (k2 + d * k3));
	} else {
		float la = (float)lat * (float)(M_PI / 180.0 / 1e7);
		la = la > 1.484f ? 1.484f : la < -1.484f ? -1.484f : la;	// 85 degrees: the map ends there
		*y = (float)MID_Y - kr * (asinhf(tanf(la)) - kc);
	}
}

static void from_screen(float x, float y, int32_t *lat, int32_t *lon)
{
	double n = world_px();
	world_to_ll(cx + (x - (float)MID_X) / n, cy + (y - (float)MID_Y) / n, lat, lon);
}

static float m_per_px(void) { return (float)(156543.03 * cos(clat / 1e7 * M_PI / 180.0) / pow(2.0, zoom)); }

static float zleast(void) { return tiles_has(TILES_WORLD) ? log2f((float)area.w / 256.0f) : ZMIN; }

static void clamp_view(void)
{
	if (tiles_has(TILES_WORLD))	// round the world as often as one likes
		cx -= floor(cx);
	if (cx < 0)
		cx = 0;
	if (cx > 1)
		cx = 1;
	if (cy < 0.05)
		cy = 0.05;
	if (cy > 0.95)
		cy = 0.95;
}

static void center_me(void)
{
	nav_view_t v;
	int32_t lat = P4.lat, lon = P4.lon;
	if (here(&v) || v.pos.lat) {
		lat = v.pos.lat;
		lon = v.pos.lon;
	}
	if (!lat && !lon) {		// Taupo until there has been a fix
		lat = -386860000;
		lon = 1760700000;
	}
	ll_to_world(lat, lon, &cx, &cy);
	follow = true;
}

// ---- What it is made of -------------------------------------------------------------------------------------------
// One map at a time. The topo maps or the photos, whichever was picked, or what there is of them on the card; or the
// sea floor while it is on (P4.map_show), in a bare map: no contour lines and no photo, however close in or far out.
// With no other pack on the card it is always on
static int picked = -1;			// the topo maps or the photos. -1: not read yet

static bool sea_only(void) { return !tiles_has(TILES_TOPO) && !tiles_has(TILES_AERIAL); }
static bool sea_on(void) { return tiles_has(TILES_SEA) && ((P4.map_show & MAPS_SEA) || sea_only()); }

static int layer_now(void)
{
	if (picked < 0) {
		uint8_t l;
		picked = hw_kv_get("maplayer", &l, 1) && l == TILES_AERIAL ? TILES_AERIAL : TILES_TOPO;
		if (hw_kv_get("mapdark", &l, 1) && tiles_set_dark(l == 1))
			tc_again();
	}
	int other = picked == TILES_TOPO ? TILES_AERIAL : TILES_TOPO;
	return sea_on() ? TILES_SEA : tiles_has(other) && !tiles_has(picked) ? other : picked;
}

// ---- Tiles --------------------------------------------------------------------------------------------------------
static uint16_t *canvas;		// the map as last drawn at rest, without what goes over it
#define CANVAS (LCD_W * (LCD_H - UI_STATUS - UI_TABS))
static struct { double x, y; float z; int layer, up, way; bool night, guided; uint32_t serial; bool ok; } drawn;

static inline uint32_t wide(uint16_t c) { return (c | (uint32_t)c << 16) & 0x07E0F81Fu; }

// What the tiles are drawn in, the frame or the canvas: as the glass has it, whichever way the radio is held. Held sideways
// a row of it goes down the map, or up, and the next one is beside it: so a tile is read a column at a time, not a row
typedef struct { uint16_t *px; int row, along, down; } sheet_t;	// where the map's part of it begins; row: from one row to the next

// A box of the map, from its top left corner, as it lies there
static inline void lay(int *x0, int *y0, int *x1, int *y1)
{
	const int a = *x0, b = *y0, c = *x1, d = *y1;
	if (d_way == D_LEFT) {
		*x0 = area.h - d;
		*x1 = area.h - b;
		*y0 = a;
		*y1 = c;
	} else if (d_way == D_RIGHT) {
		*x0 = b;
		*x1 = d;
		*y0 = area.w - c;
		*y1 = area.w - a;
	}
}

// The square part x part of tile t at (ox, oy) onto the box x0, y0 to x1, y1 of dst, both as they lie: right, from one of the
// tile's dots to the one that goes at its right in dst, and under, to the one under that; back: taken from the far end
static inline __attribute__((always_inline)) void blit_as(const sheet_t *dst, const uint16_t *t, int ox, int oy, int part, int x0, int y0,
							  int x1, int y1, bool fine, const int right, const int under, bool backx, bool backy)
{
	if (x1 <= x0 || y1 <= y0)
		return;
	int32_t sx = (int32_t)(((int64_t)part << 16) / (x1 - x0)), sy = (int32_t)(((int64_t)part << 16) / (y1 - y0));
	int ax = x0 < 0 ? 0 : x0, bx = x1 > dst->along ? dst->along : x1, ay = y0 < 0 ? 0 : y0, by = y1 > dst->down ? dst->down : y1;
	int n = bx - ax;
	if (n <= 0)
		return;
	// where the first dot's middle is in the tile, and from one to the next
	const int32_t bu = backx ? ((ox + part) << 16) - sx / 2 : (ox << 16) + sx / 2, bv = backy ? ((oy + part) << 16) - sy / 2 : (oy << 16) + sy / 2;
	sx = backx ? -sx : sx;
	sy = backy ? -sy : sy;
	if (!fine || (abs(sx) == 65536 && abs(sy) == 65536)) {
		const int32_t u0 = bu + (ax - x0) * sx;
		for (int y = ay; y < by; y++) {
			const uint16_t *row = t + (int)((bv + (int64_t)(y - y0) * sy) >> 16) * under;
			uint16_t *d = dst->px + y * dst->row + ax;
			int32_t u = u0;
			int i = 0;
			for (; i + 4 <= n; i += 4, u += 4 * sx) {
				d[i] = row[(u >> 16) * right];
				d[i + 1] = row[((u + sx) >> 16) * right];
				d[i + 2] = row[((u + 2 * sx) >> 16) * right];
				d[i + 3] = row[((u + 3 * sx) >> 16) * right];
			}
			for (; i < n; i++, u += sx)
				d[i] = row[(u >> 16) * right];
		}
		return;
	}
	// smoothly: each row of the tile stretched along once and kept, and the rows of the screen mixed from two of them
	static uint32_t line[2][LCD_W];
	// (mixed to the tile's own edge, not the part's: between two parts of one tile there is no line)
	int have[2] = { -1, -1 };
	const int32_t xmin = 0, xmax = (256 << 16) - 1;
	for (int y = ay; y < by; y++) {
		int32_t v = bv + (int32_t)((int64_t)(y - y0) * sy) - 32768;
		if (v < 0)
			v = 0;
		int r0 = v >> 16, r1 = r0 < 255 ? r0 + 1 : 255;
		uint32_t wv = (uint32_t)(v >> 11) & 31u;
		for (int k = 0; k < 2; k++) {
			int r = k ? r1 : r0, slot = r & 1;
			if (have[slot] == r)
				continue;
			have[slot] = r;
			const uint16_t *row = t + r * under;
			int32_t u = bu + (ax - x0) * sx - 32768;
			uint32_t *l = line[slot];
			for (int i = 0; i < n; i++, u += sx) {
				int32_t w = u < xmin ? xmin : u;
				uint32_t a = wide(row[(w >> 16) * right]), b = wide(row[(w + 65536 > xmax ? w >> 16 : (w >> 16) + 1) * right]);
				l[i] = (a + ((b - a) * ((uint32_t)(w >> 11) & 31u) >> 5)) & 0x07E0F81Fu;
			}
		}
		const uint32_t *a = line[r0 & 1], *b = line[r1 & 1];
		uint16_t *d = dst->px + y * dst->row + ax;
		for (int i = 0; i < n; i++) {
			uint32_t c = (a[i] + ((b[i] - a[i]) * wv >> 5)) & 0x07E0F81Fu;
			d[i] = (uint16_t)(c | c >> 16);
		}
	}
}
// ... onto that box of the map
static void blit(const sheet_t *dst, const uint16_t *t, int ox, int oy, int part, int x0, int y0, int x1, int y1, bool fine)
{
	lay(&x0, &y0, &x1, &y1);
	if (d_way == D_UP)
		blit_as(dst, t, ox, oy, part, x0, y0, x1, y1, fine, 1, 256, false, false);
	else
		blit_as(dst, t, oy, ox, part, x0, y0, x1, y1, fine, 256, 1, d_way == D_LEFT, d_way == D_RIGHT);
}

static void fill(const sheet_t *dst, int x0, int y0, int x1, int y1, uint16_t c)
{
	lay(&x0, &y0, &x1, &y1);
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > dst->along)
		x1 = dst->along;
	if (y1 > dst->down)
		y1 = dst->down;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			dst->px[y * dst->row + x] = c;
}

// The night colors (d_redden) turn a map's light paper dark, and leave a photo as it is. A map's color that will be
// among a photo's: its negative, in gray, and as bright as d_redden would have made it on a map
static inline uint16_t night_paper(uint16_t c)
{
	uint32_t l = ((c >> 11) * 10u + (c >> 5 & 63u) * 9u + (c & 31u) * 4u) >> 4;
	l = (l > 63 ? 0 : 63 - l) * 29 >> 4;
	l = l > 63 ? 63 : l;
	return (uint16_t)((l >> 1) << 11 | l << 5 | l >> 1);
}

// A square of the topo map among photos, for the night colors
static void at_night(const sheet_t *dst, int x0, int y0, int x1, int y1)
{
	lay(&x0, &y0, &x1, &y1);
	x0 = x0 < 0 ? 0 : x0;
	y0 = y0 < 0 ? 0 : y0;
	x1 = x1 > dst->along ? dst->along : x1;
	y1 = y1 > dst->down ? dst->down : y1;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			dst->px[y * dst->row + x] = night_paper(dst->px[y * dst->row + x]);
}

// One square of the map from a layer: its own tile, a part of a closer one than the pack goes, or for now, while it is
// read, a part of one that is here already. TC_READY: drawn. TC_LOADING: nothing is here yet, TC_EMPTY: the layer has
// nothing there; and nothing was drawn. Not asked: only what is here already. back: from that many zooms further out at
// the least
static int square(const sheet_t *dst, int layer, int z, uint32_t tx, uint32_t ty, int x0, int y0, int x1, int y1,
		  uint32_t far, bool fine, bool ask, int back)
{
	if (!tiles_has(layer) || z - back < tiles_layer_zmin(layer))
		return TC_EMPTY;
	int k = z > tiles_layer_zmax(layer) ? z - tiles_layer_zmax(layer) : 0, st = TC_LOADING;
	if (k < back)
		k = back;
	if (k > 5)
		return TC_EMPTY;
	const uint16_t *t = ask ? tc_get(layer, (uint8_t)(z - k), tx >> k, ty >> k, far, &st) :
		tc_peek(layer, (uint8_t)(z - k), tx >> k, ty >> k);
	if (!t && st == TC_LOADING)
		for (int j = k + 1; j <= k + 4 && z - j >= tiles_layer_zmin(layer) && !t; j++) {
			t = tc_peek(layer, (uint8_t)(z - j), tx >> j, ty >> j);
			if (t)
				k = j;
		}
	if (!t)
		return st;
	int part = 256 >> k;
	blit(dst, t, (int)(tx & ((1u << k) - 1)) * part, (int)(ty & ((1u << k) - 1)) * part, part, x0, y0, x1, y1, fine);
	return TC_READY;
}

#define SEA_DETAIL_Z 17	// a metre a pixel (tools/mappack/sea.py)

// The same from the world, which has something everywhere on land: from its closest zoom there, magnified up to three times over. Closer in it has
// nothing to say
#define WORLD_UP 3
static int from_world(const sheet_t *dst, int world, int z, uint32_t tx, uint32_t ty, int x0, int y0, int x1, int y1, uint32_t far, bool fine)
{
	int zw = z < TILES_WORLD_HOME ? z : TILES_WORLD_HOME;
	const int s = TILES_WORLD_HOME - zw;
	const uint32_t hx = tx >> (z - zw), hy = ty >> (z - zw);
	if (zw > TILES_WORLD_ALL && (((hx + 1) << s) <= TILES_HOME_X0 || hx << s > TILES_HOME_X1 || ((hy + 1) << s) <= TILES_HOME_Y0 || hy << s > TILES_HOME_Y1))
		zw = TILES_WORLD_ALL;
	if (zw == TILES_WORLD_ALL && (ty >> (z - zw) < TILES_WORLD_Y0 || ty >> (z - zw) > TILES_WORLD_Y1))
		zw--;
	return z - zw > WORLD_UP ? TC_EMPTY : square(dst, world, z, tx, ty, x0, y0, x1, y1, far, fine, true, z - zw);
}

// The night colors will take it for paper, and turn it: turned before, it comes out as it was. But for its sea, which is paper's
static void turned(const sheet_t *dst, int x0, int y0, int x1, int y1, uint16_t sea)
{
	lay(&x0, &y0, &x1, &y1);
	x0 = x0 < 0 ? 0 : x0;
	y0 = y0 < 0 ? 0 : y0;
	x1 = x1 > dst->along ? dst->along : x1;
	y1 = y1 > dst->down ? dst->down : y1;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			if (dst->px[y * dst->row + x] != sea)
				dst->px[y * dst->row + x] = (uint16_t)~dst->px[y * dst->row + x];
}

static void draw_tiles(const sheet_t *dst, bool fine)
{
	tc_frame();
	int layer = layer_now();
	// What a square is filled with where there is no tile, or none yet: under the dark sea floor its own sea and land,
	// or every tile on its way was a pale square first
	const uint16_t *other = layer == TILES_SEA ? tiles_dark_names() : NULL;
	const uint16_t sea = other ? other[DARK_SEA] : PALE_SEA, land = other ? other[DARK_PAPER] : PALE_LAND;
	bool aerial = layer == TILES_AERIAL && tiles_has(layer), mine = tiles_has(layer);
	const int world = !tiles_has(TILES_WORLD) ? -1 : aerial ? TILES_WORLD_DEEP : TILES_WORLD;
	if (!mine && world < 0) {
		fill(dst, 0, 0, area.w, area.h, land);
		return;
	}
	// The topo map is under the photos, and the bare one under the sea floor: where those have no tile, it shows. And under all of them the world
	int under = aerial ? TILES_TOPO : TILES_BARE, zlo = tiles_layer_zmin(layer), zhi = tiles_layer_zmax(layer);
	bool two = layer != TILES_TOPO && tiles_has(under);
	if (two && tiles_layer_zmin(under) < zlo)
		zlo = tiles_layer_zmin(under);
	if (two && tiles_layer_zmax(under) > zhi)
		zhi = tiles_layer_zmax(under);
	int z = (int)floorf(zoom + 0.5f);	// the nearest whole zoom: tiles from 0.71 to 1.41 times their size
	if (world >= 0 && (!mine || z < zlo)) {	// further out than the packs go, or there are none: the world by itself
		mine = two = false;
		zlo = 0;
		zhi = TILES_WORLD_HOME + WORLD_UP;	// (closer in than that what is there stays, however coarse)
	}
	if (z > zhi)
		z = zhi;
	if (z < zlo)
		z = zlo;
	double n = ldexp(1.0, z), size = world_px() / n;
	double wx = cx * n - area.w / 2 / size, wy = cy * n - area.h / 2 / size;	// the top left corner, in tiles
	if (size < 60) {		// zoomed out past everything the packs have
		fill(dst, 0, 0, area.w, area.h, land);
		return;
	}
	int64_t tx0 = (int64_t)floor(wx), ty0 = (int64_t)floor(wy);
	for (int64_t ty = ty0; (ty - wy) * size < area.h; ty++) {
		int y0 = (int)lround((ty - wy) * size), y1 = (int)lround((ty + 1 - wy) * size);
		for (int64_t tx = tx0; (tx - wx) * size < area.w; tx++) {
			int x0 = (int)lround((tx - wx) * size), x1 = (int)lround((tx + 1 - wx) * size);
			if (ty < 0 || ty >= (int64_t)n || (world < 0 && (tx < 0 || tx >= (int64_t)n))) {
				fill(dst, x0, y0, x1, y1, sea);
				continue;
			}
			int dx = (x0 + x1) / 2 - area.w / 2, dy = (y0 + y1) / 2 - area.h / 2;
			const int64_t n_ = (int64_t)n;
			uint32_t far = (uint32_t)(dx * dx + dy * dy), x = (uint32_t)(((tx % n_) + n_) % n_), y = (uint32_t)ty;	// (round the world)
			int st = mine ? square(dst, layer, z, x, y, x0, y0, x1, y1, far, fine, true, 0) : TC_EMPTY;
			// The sea floor has tiles from SEA_DETAIL_Z in only where a survey is that fine: elsewhere the zoom
			// before it, magnified
			for (int back = 1; st == TC_EMPTY && mine && layer == TILES_SEA && back <= z - SEA_DETAIL_Z + 1; back++)
				st = square(dst, layer, z, x, y, x0, y0, x1, y1, far, fine, true, back);
			if (st == TC_READY)
				continue;
			if (two) {
				// While it isn't known whether the layer has anything here, what is here already of the map under it does: most
				// of that wouldn't be seen in a moment, and isn't worth reading before
				bool ask = st == TC_EMPTY;
				st = square(dst, under, z, x, y, x0, y0, x1, y1, far, fine, ask, 0);
				if (st == TC_READY && aerial && th_night)	// the night colors take photos as they are, and paper turned
					at_night(dst, x0, y0, x1, y1);
				if (st == TC_READY)
					continue;
				st = ask ? st : TC_LOADING;
			}
			if (st == TC_EMPTY && world >= 0) {
				st = from_world(dst, world, z, x, y, x0, y0, x1, y1, far, fine);
				if (st == TC_READY && th_night && !aerial)
					turned(dst, x0, y0, x1, y1, sea);
				if (st == TC_READY)
					continue;
				st = TC_EMPTY;		// (the sea, until it is known)
			}
			fill(dst, x0, y0, x1, y1, st == TC_LOADING ? (aerial ? RGB(92, 104, 92) : land) : aerial ? AERIAL_SEA : sea);
		}
	}
}

// ---- What goes over it --------------------------------------------------------------------------------------------
// Copies in PSRAM: a track of thousands of points is read out of the flash when it changes, not for every picture
#define TRACK_MAX 20000
static EXT_BSS struct { int32_t lat, lon; bool start; } track[TRACK_MAX];
#define WPT_MAX NAV_WPT_MAX
static EXT_BSS struct { int32_t lat, lon; uint16_t num; char name[NAV_NAME_LEN + 1]; } wpts[WPT_MAX];
#define DOTS_MAX 2000
static EXT_BSS struct { int32_t lat, lon; } dots[DOTS_MAX];
static EXT_BSS struct { int32_t lat, lon; } route[NAV_COURSE_POINTS + 1];
static EXT_BSS struct { int32_t lat, lon; photo_id_t id; } pins[PHOTOS_MAX];	// photos that say where, newest first
static int ntrack, nwpt, ndots, nroute, npins;
static uint32_t pins_serial;
static bool pins_ok;
static uint32_t over_serial, over_ms;
static bool over_ok;

static bool take_track(const nav_point_t *p, void *c)
{
	(void)c;
	if (ntrack >= TRACK_MAX)
		return false;
	track[ntrack].lat = p->lat;
	track[ntrack].lon = p->lon;
	track[ntrack++].start = p->seg_start;
	return true;
}

static bool take_wpt(const nav_wpt_t *w, void *c)
{
	(void)c;
	if (nwpt >= WPT_MAX)
		return false;
	wpts[nwpt].lat = w->lat;
	wpts[nwpt].lon = w->lon;
	wpts[nwpt].num = w->number;
	snprintf(wpts[nwpt++].name, sizeof(wpts[0].name), "%s", w->name);
	return true;
}

static bool take_dot(const nav_aprs_pt_t *p, void *c)
{
	(void)c;
	if (ndots >= DOTS_MAX)
		return false;
	dots[ndots].lat = p->lat;
	dots[ndots++].lon = p->lon;
	return true;
}

static bool take_leg(int32_t lat, int32_t lon, int16_t alt, void *c)
{
	(void)alt;
	(void)c;
	if (nroute > NAV_COURSE_POINTS)
		return false;
	route[nroute].lat = lat;
	route[nroute++].lon = lon;
	return true;
}

static void refresh_over(uint32_t serial)
{
	ntrack = nwpt = ndots = nroute = 0;
	app_lock();
	if (P4.map_show & MAPS_TRACK)
		navigate_track_each(TRACK_MAX, take_track, NULL);
	navigate_wpt_each(take_wpt, NULL);
	navigate_route_each(take_leg, NULL);
	if (P4.map_show & MAPS_STATIONS)
		navigate_aprs_each(hw_ms(), NAV_APRS_SHOW_S, take_dot, NULL);
	app_unlock();
	over_serial = serial;
	over_ms = hw_ms();
	over_ok = true;
}

static void fresh_over(void)
{
	nav_view_t v;
	if (over_ok)
		return;
	navigate_view(&v);
	refresh_over(v.serial);
}

static bool photos_shown(void) { return !(P4.map_show & MAPS_NO_PHOTOS); }
static void refresh_pins(void)
{
	if (pins_ok && pins_serial == photo_serial())
		return;
	photo_t p;
	npins = 0;
	pins_serial = photo_serial();
	pins_ok = true;
	for (int i = 0; photos_shown() && i < PHOTOS_MAX && photo_get(i, &p); i++)
		if (p.known && p.ok && p.i.pos) {
			pins[npins].lat = p.i.lat;
			pins[npins].lon = p.i.lon;
			pins[npins++].id = p.id;
		}
}

// ---- What is picked -----------------------------------------------------------------------------------------------
enum { SEL_NONE, SEL_STA, SEL_WPT, SEL_SPOT, SEL_PHOTO, SEL_HEARD };
static struct { uint8_t kind; char call[TL_CALL_LEN]; uint16_t num; int32_t lat, lon; photo_id_t photo; } sel;
static char spot_name[NAV_NAME_LEN + 1];	// what a spot shown from elsewhere is called (scr_map_spot); "" one held here
static float spot_m;				// ... and within how many metres of it that is, for a ring round it (scr_map_within)

static bool on_map(float x, float y, float by)
{
	return x > (float)area.x - by && x < (float)(area.x + area.w) + by && y > (float)area.y - by && y < (float)(area.y + area.h) + by;
}
// In 3D the names of bays and rocks keep clear of a mark, and of the plate beside it
static void keep_clear(float x, float y, float r, const char *plate)
{
	if (in3d)
		sea3d_keep((int)(x - r), (int)(y - r), (int)(x + r) + (plate ? d_textw(&f24, plate) + 24 : 0), (int)(y + r));
}

// ---- The sea floor's names (../names.c) -----------------------------------------------------------------------------
static int names_zoom(void) { return (int)floorf(zoom + 0.5f); }	// of the tiles under them
static const font_t *name_font(const name_t *n, bool small)
{
	return !small && (n->kind == 'x' ? names_zoom() >= 13 : n->rank <= 1 || names_zoom() >= 16) ? &f28 : &f24;
}

// A line of a name, and where the next one starts (NULL: that was the last)
static const char *name_line(const char *s, char line[64])
{
	size_t n = strcspn(s, "\n"), k = n < 63 ? n : 63;
	memcpy(line, s, k);
	line[k] = 0;
	return s[n] ? s + n + 1 : NULL;
}

static int name_size(const name_t *n, bool small, int *h)
{
	const font_t *f = name_font(n, small);
	char line[64];
	int w = 0, lines = 0;
	for (const char *s = n->text; s; lines++) {
		s = name_line(s, line);
		int l = d_textw(f, line);
		w = l > w ? l : w;
	}
	*h = lines * f->line;
	return w + 4;			// and the light round it
}

static void name_at(int32_t lat, int32_t lon, int *x, int *y)
{
	float fx, fy;
	to_screen(lat, lon, &fx, &fy);
	fx = fx < -1e6f ? -1e6f : fx > 1e6f ? 1e6f : fx;
	fy = fy < -1e6f ? -1e6f : fy > 1e6f ? 1e6f : fy;
	*x = (int)lroundf(fx);
	*y = (int)lroundf(fy);
}

// What is over the map along its edges: the buttons at its right, and at its left the way to go, the card with what is picked, the
// scale. Held sideways the right ones are clear of the camera's hole, or the left ones are; there is room for the layers' buttons
// beside each other then, and there isn't under each other
static int edge_left(void) { return area.x + (d_way == D_LEFT ? UI_HOLE_END : 0) + 14; }
static int edge_right(void) { return area.x + area.w - (d_way == D_RIGHT ? UI_HOLE_END : 0) - 14 - 82; }
static int layer_x(int i) { return edge_right() - (ui_wide() ? i * 96 : 0); }
static int layer_y(int i) { return area.y + 14 + (ui_wide() ? 0 : i * 96); }

// up: how much of the map the card at the bottom covers; guided: the way to go is along the top
static void draw_names(int up, bool guided)
{
	static EXT_BSS nput_t put[NAMES_SHOWN];
	const uint16_t *other = tiles_dark_names();	// on the dark sea floor: light letters, dark round them
	const uint16_t white = other ? other[DARK_HALO] : RGB(255, 255, 255), black = other ? other[DARK_INK] : RGB(0, 0, 0);
	const uint16_t water = other ? other[DARK_WATER] : RGB(0, 56, 150), shut = other ? other[DARK_CLOSED] : RGB(190, 16, 16);
	const int low = area.y + area.h, bottom = low - up, l = edge_left() - 14, r = edge_right() - 4;
	const nbox_t taken_up[] = { { LCD_W - 100, area.y, LCD_W, area.y + 200 }, { LCD_W - 100, bottom - 292, LCD_W, bottom },
				    { 0, bottom - 134, 350, bottom }, { 0, area.y, guided ? LCD_W : 0, guided ? area.y + 112 : area.y } };
	const nbox_t taken_side[] = { { layer_x(2) - 4, area.y, area.x + area.w, area.y + 104 }, { r, low - 292, area.x + area.w, low },
				      { l, bottom - 134, l + 350, bottom }, { l, area.y, guided ? l + 440 : l, guided ? area.y + 112 : area.y },
				      { l, bottom, up ? l + 540 : l, low } };
	const bool side = ui_wide();
	const nview_t v = { .zoom = names_zoom(), .fine = true, .view = { area.x, area.y, area.x + area.w, side ? low : bottom },
			    .taken = side ? taken_side : taken_up, .ntaken = side ? 5 : 4, .at = name_at, .size = name_size, .gap = 12 };
	int n = names_place(&v, put);
	d_clip(area.x, area.y, area.w, area.h);
	for (int i = n - 1; i >= 0; i--) {	// the most important last, on top
		const nput_t *p = &put[i];
		if (p->cross) {
			d_round(p->x - 11, p->y - 5, 22, 10, 3, white);
			d_round(p->x - 5, p->y - 11, 10, 22, 3, white);
			d_fill(p->x - 8, p->y - 2, 16, 4, black);
			d_fill(p->x - 2, p->y - 8, 4, 16, black);
		}
		if (!p->w)
			continue;
		const font_t *f = name_font(p->n, p->small);
		uint16_t c = p->n->kind == 'w' ? water : p->n->kind == 'x' ? shut : black;
		for (int k = 0; k < 2; k++) {	// the light round all its lines, then the letters
			char line[64];
			int y = p->ty;
			for (const char *s = p->n->text; s; y += f->line) {
				s = name_line(s, line);
				int room = p->w - 4 - d_textw(f, line);
				int x = p->tx + 2 + (p->side < 0 ? 0 : p->side > 0 ? room : room / 2);
				if (k)
					d_text(f, x, y, line, c);
				else
					d_glow(f, x, y, line, white);
			}
		}
	}
}

static void draw_track(void)
{
	float px = 0, py = 0;
	bool have = false;		// (px, py) is joined to the next, older, point: they come newest first
	for (int i = 0; i < ntrack; i++) {
		float x, y;
		to_screen(track[i].lat, track[i].lon, &x, &y);
		if (have) {
			float dx = x - px, dy = y - py;
			if (dx * dx + dy * dy < 9.0f && !track[i].start && i < ntrack - 1)
				continue;	// closer than the line is wide: on to the next one
			const float l = (float)area.x - 20, r = (float)(area.x + area.w) + 20, t = (float)area.y - 20, b = (float)D_H;
			if ((x > l || px > l) && (x < r || px < r) && (y > t || py > t) && (y < b || py < b)) {
				d_line(px, py, x, y, 6, C_TRACK);
				if (on_map(x, y, 4))
					d_disc(x, y, 3, C_TRACK);
			}
		}
		px = x;
		py = y;
		have = !track[i].start;
	}
}

// A day of a DM-32UV's track (dmtrk.c), kept on whatever map is up until it is taken off: yellow on a dark edge, which shows on
// paper, bush and sea alike, and isn't this radio's own line
static dm_pt_t *day;			// the oldest first
static int nday;
static char day_whose[24], day_name[24];
static void draw_day(void)
{
	for (int pass = 0; pass < 2; pass++) {
		const uint16_t c = pass ? RGB(255, 214, 40) : RGB(40, 30, 10);
		const float wide = pass ? 5 : 9, l = (float)area.x - 20, r = (float)(area.x + area.w) + 20, t = (float)area.y - 20, b = (float)D_H;
		float px = 0, py = 0, x = 0, y = 0;
		bool have = false;
		for (int i = 0; i < nday; i++) {
			to_screen(day[i].lat, day[i].lon, &x, &y);
			if (have && !day[i].seg) {
				const float dx = x - px, dy = y - py;
				if (dx * dx + dy * dy < 9.0f && i < nday - 1 && !day[i + 1].seg)
					continue;	// closer than the line is wide
				if ((x > l || px > l) && (x < r || px < r) && (y > t || py > t) && (y < b || py < b)) {
					d_line(px, py, x, y, wide, c);
					if (on_map(x, y, 4))
						d_disc(x, y, wide / 2, c);
				}
			}
			px = x;
			py = y;
			have = true;
		}
	}
	if (nday) {				// where it began, and where it ended
		for (int k = 0; k < 2; k++) {
			float x, y;
			to_screen(day[k ? nday - 1 : 0].lat, day[k ? nday - 1 : 0].lon, &x, &y);
			if (on_map(x, y, 12)) {
				d_disc(x, y, 11, RGB(40, 30, 10));
				d_disc(x, y, 8, k ? RGB(220, 40, 30) : RGB(40, 170, 70));
			}
		}
	}
}

static void draw_waypoints(void)
{
	int shown = 0;
	for (int i = 0; i < nwpt; i++) {
		float x, y;
		to_screen(wpts[i].lat, wpts[i].lon, &x, &y);
		shown += on_map(x, y, 0);
	}
	bool names = shown <= 30 || (!in3d && zoom >= 13.5f);	// a country full of names hides the country
	for (int i = 0; i < nwpt; i++) {
		float x, y;
		to_screen(wpts[i].lat, wpts[i].lon, &x, &y);
		bool on = sel.kind == SEL_WPT && sel.num == wpts[i].num;
		if (!on_map(x, y, 90) || (behind && !on))
			continue;
		int r = on ? 13 : 9;
		if (in3d)			// (it stands on the water, and on what is under it)
			deep_stalk(wpts[i].lat, wpts[i].lon, C_WPT);
		keep_clear(x, y, (float)r + 3, names || on ? wpts[i].name : NULL);
		d_round((int)x - r - 3, (int)y - r - 3, 2 * r + 6, 2 * r + 6, 6, RGB(255, 255, 255));
		d_round((int)x - r, (int)y - r, 2 * r, 2 * r, 4, C_WPT);
		if (names || on)
			d_plate(&f24, (int)x + r + 7, (int)y, wpts[i].name, on ? RGB(255, 255, 255) : RGB(20, 20, 20), on ? C_WPT :
				RGB(255, 255, 238));
	}
}

static void draw_stations(void)
{
	for (int i = 0; i < ndots && (!in3d || still3d); i++) {	// where they have been
		float x, y;
		to_screen(dots[i].lat, dots[i].lon, &x, &y);
		if (on_map(x, y, 8) && !behind)
			d_disc(x, y, 5, C_STA);
	}
	static struct { char call[TL_CALL_LEN]; int32_t lat, lon; } st[STA_MAX];
	int n = 0;
	app_lock();			// copied: the radio's task isn't kept waiting while they are drawn
	for (int i = sta_count() - 1; i >= 0; i--) {
		const station_t *a = sta_at(i);
		if (!a->pos)
			continue;
		snprintf(st[n].call, sizeof(st[n].call), "%s", a->call);
		st[n].lat = a->lat;
		st[n++].lon = a->lon;
	}
	app_unlock();
	for (int i = 0; i < n; i++) {
		float x, y;
		to_screen(st[i].lat, st[i].lon, &x, &y);
		bool on = sel.kind == SEL_STA && tl_call_equal(st[i].call, sel.call);
		if (!on_map(x, y, 160) || (behind && !on))
			continue;
		keep_clear(x, y, on ? 19 : 14, st[i].call);
		d_disc(x, y, on ? 19 : 14, RGB(255, 255, 255));
		d_disc(x, y, on ? 16 : 11, C_STA);
		d_plate(&f24, (int)x + (on ? 22 : 17), (int)y, st[i].call, on ? RGB(255, 255, 255) : RGB(20, 20, 20), on ? C_STA :
			RGB(255, 238, 206));
	}
}

// The stations a DM-32UV on the cable hears by packet: what each is, on a plate whose edge says how it was heard, green for direct,
// blue for one through a digipeater, purple for one from the internet. There are none until packet is turned on in the DM-32's app
static EXT_BSS dm_mark_t hm[DM_MARKS_MAX];
static int nhm;
#define C_HEARD RGB(20, 120, 60)
static void draw_heard(void)
{
	static const uint16_t how[3] = { C_HEARD, RGB(30, 100, 220), RGB(140, 60, 190) };
	nhm = dm_heard_marks(hm, DM_MARKS_MAX);
	if (sel.kind == SEL_HEARD) {		// where the one that is picked has been
		int32_t way[32][2];
		const int n = dm_heard_way(sel.call, sel.num, way, 32);
		float px = 0, py = 0;
		for (int i = 0; i < n; i++) {
			float x, y;
			to_screen(way[i][0], way[i][1], &x, &y);
			if (i && in3d)
				deep_leg(way[i - 1], way[i], true, RGB(70, 210, 120));	// (green that shows on dark water)
			else if (i && (on_map(x, y, 40) || on_map(px, py, 40)))
				d_dash(px, py, x, y, 5, 12, 8, C_HEARD);
			if (on_map(x, y, 8))
				d_disc(x, y, 5, C_HEARD);
			px = x;
			py = y;
		}
	}
	for (int i = 0; i < nhm; i++) {
		const dm_mark_t *m = &hm[i];
		float x, y;
		to_screen(m->lat, m->lon, &x, &y);
		const bool on = sel.kind == SEL_HEARD && sel.num == m->kind && !strcmp(sel.call, m->call);
		if (!on_map(x, y, 160) || (behind && !on))
			continue;
		keep_clear(x, y, on ? 25 : 21, m->call);
		const uint16_t edge = m->old ? d_mix(RGB(255, 255, 255), how[m->how < 3 ? m->how : 0], 14) : how[m->how < 3 ? m->how : 0];
		const float r = on ? 25 : 21;
		if (m->course != DM_NO_COURSE && !in3d) {	// it moves, that way (up isn't north there)
			const float a = (float)m->course * 0.01745329f, s = sinf(a), c = cosf(a);
			d_tri(x + s * (r + 13), y - c * (r + 13), x + s * (r - 3) + c * 11, y - c * (r - 3) + s * 11, x + s * (r - 3) - c * 11, y - c * (r - 3) - s * 11, edge);
		}
		d_disc(x, y, r, edge);
		d_disc(x, y, r - 4, RGB(255, 255, 255));
		d_icon(m->icon, 32, (int)x - 16, (int)y - 16, m->old ? RGB(140, 146, 144) : RGB(20, 26, 24));
		d_plate(&f24, (int)(x + r) + 6, (int)y, m->call, on ? RGB(255, 255, 255) : m->old ? RGB(110, 116, 114) : RGB(20, 20, 20), on ? edge : RGB(232, 246, 238));
	}
}
static const dm_mark_t *heard_at(const char *call, int kind)
{
	for (int i = 0; i < nhm; i++)
		if (hm[i].kind == kind && !strcmp(hm[i].call, call))
			return &hm[i];
	return NULL;
}

// A photo is a small copy of itself over the place, with a point down to it. The newest are on top, and of a great many
// only they are pictures: the rest are dots
#define PIN_W 72
#define PIN_H 54
#define PIN_UP 14
#define PIN_PICS 20
static void pin_put(void *ctx, const uint16_t *px, int w, int h)
{
	const int *at = ctx;
	d_image(at[0], at[1], w, h, px, w);
}
static void draw_pin(int i, float x, float y, bool on)
{
	if (!on_map(x, y, 200))
		return;
	int at[2] = { (int)x - PIN_W / 2, (int)y - PIN_UP - PIN_H - 3 }, b = on ? 6 : 3;
	if (in3d)
		sea3d_keep(at[0] - b, at[1] - b, at[0] + PIN_W + b, (int)y);
	uint16_t edge = on ? C_PHOTO : RGB(255, 255, 255);
	d_tri(x - 12, (float)at[1] + PIN_H, x + 12, (float)at[1] + PIN_H, x, y, edge);
	d_round(at[0] - b, at[1] - b, PIN_W + 2 * b, PIN_H + 2 * b, 6, edge);
	if (photo_thumb(&pins[i].id, PIN_W, PIN_H, true, pin_put, at) != PIC_HERE) {
		d_fill(at[0], at[1], PIN_W, PIN_H, RGB(206, 210, 212));
		d_icon(IC_PHOTO, 32, (int)x - 16, at[1] + PIN_H / 2 - 16, C_PHOTO);
	}
	d_disc(x, y, 4, C_PHOTO);
}

static void draw_photos(void)
{
	static int seen[PIN_PICS];
	int n = 0;
	for (int i = 0; i < npins; i++) {
		float x, y;
		bool on = sel.kind == SEL_PHOTO && photo_same(&sel.photo, &pins[i].id);
		to_screen(pins[i].lat, pins[i].lon, &x, &y);
		if (on || !on_map(x, y, 80) || behind)
			continue;
		if (n < PIN_PICS) {
			seen[n++] = i;
		} else {
			d_disc(x, y, 8, RGB(255, 255, 255));
			d_disc(x, y, 6, C_PHOTO);
		}
	}
	while (n-- > 0) {
		float x, y;
		to_screen(pins[seen[n]].lat, pins[seen[n]].lon, &x, &y);
		draw_pin(seen[n], x, y, false);
	}
	for (int i = 0; i < npins && sel.kind == SEL_PHOTO; i++)
		if (photo_same(&sel.photo, &pins[i].id)) {
			float x, y;
			to_screen(pins[i].lat, pins[i].lon, &x, &y);
			draw_pin(i, x, y, true);
		}
}

static void draw_target(const nav_view_t *v)
{
	if (v->target.kind == NAV_TARGET_NONE)
		return;
	float x0, y0, x1, y1;
	const int32_t to[2] = { v->target.lat, v->target.lon };
	for (int i = 0; i + 1 < nroute; i++) {
		if (in3d) {
			deep_leg((const int32_t[]){ route[i].lat, route[i].lon }, (const int32_t[]){ route[i + 1].lat, route[i + 1].lon }, false, 0);
			continue;
		}
		to_screen(route[i].lat, route[i].lon, &x0, &y0);
		to_screen(route[i + 1].lat, route[i + 1].lon, &x1, &y1);
		d_line(x0, y0, x1, y1, 4, d_mix(C_WPT, RGB(255, 255, 255), 10));
	}
	to_screen(v->target.lat, v->target.lon, &x1, &y1);
	if (in3d) {
		deep_leg(NULL, to, true, 0);
	} else if (v->fix) {
		to_screen(v->pos.lat, v->pos.lon, &x0, &y0);
		d_dash(x0, y0, x1, y1, 5, 16, 12, C_WPT);
	}
	if (on_map(x1, y1, 30)) {
		if (in3d)
			deep_stalk(to[0], to[1], C_WPT);
		keep_clear(x1, y1, 24, NULL);
		d_ring(x1, y1, 22, 4, RGB(255, 255, 255));
		d_ring(x1, y1, 20, 5, C_WPT);
	}
}

// An arrow head pointing deg degrees from north, its middle at (x, y)
static void arrow(float x, float y, float r, float deg, uint16_t c)
{
	float a = deg * (float)M_PI / 180.0f, s = sinf(a), k = cosf(a);
	float tx = x + r * s, ty = y - r * k, nx = x - r * 0.36f * s, ny = y + r * 0.36f * k;	// the tip and the notch
	float lx = x + (-0.72f * k - 0.72f * s) * r, ly = y + (-0.72f * s + 0.72f * k) * r;
	float qx = x + (0.72f * k - 0.72f * s) * r, qy = y + (0.72f * s + 0.72f * k) * r;
	d_tri(tx, ty, lx, ly, nx, ny, c);
	d_tri(tx, ty, qx, qy, nx, ny, c);
}

static void draw_me(const nav_view_t *v)
{
	if (!v->fix)
		return;
	float x, y, deg = 0;
	to_screen(v->pos.lat, v->pos.lon, &x, &y);
	if (!on_map(x, y, 40))
		return;
	bool way = false;
	if (v->moving && v->pos.course != NAV_COURSE_NONE) {
		deg = v->pos.course;
		way = true;
	} else {
		way = p4_heading(&deg);
	}
	if (way) {
		arrow(x, y, 34, deg, RGB(255, 255, 255));
		arrow(x, y, 26, deg, C_ME);
	} else {
		d_disc(x, y, 17, RGB(255, 255, 255));
		d_disc(x, y, 13, C_ME);
		d_disc(x, y, 5, RGB(255, 255, 255));
	}
}

static bool on_dark(void) { return layer_now() == TILES_SEA && tiles_dark(); }	// the map is light on dark

static void draw_scale(int x, int y)
{
	const bool dark = on_dark();
	const uint16_t c = dark ? RGB(255, 255, 255) : 0, plate = dark ? 0 : RGB(255, 255, 255);
	static const uint32_t steps[] = { 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000, 200000,
					  500000, 1000000, 2000000, 5000000 };
	float mpp = m_per_px();
	uint32_t m = steps[0];
	for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
		if ((float)steps[i] / mpp <= 190)
			m = steps[i];
	int w = (int)((float)m / mpp);
	char b[16];
	fmt_dist(b, sizeof(b), m);
	int tw = d_textw(&f24, b);
	d_round_tint(x, y - 30, w + tw + 30, 38, 8, plate, 25);
	d_fill(x + 10, y - 9, w, 4, c);
	d_fill(x + 10, y - 18, 4, 13, c);
	d_fill(x + 10 + w - 4, y - 18, 4, 13, c);
	d_text(&f24, x + w + 20, y - 27, b, c);
}

static void draw_credit(int x, int y)
{
	const char *s = "LINZ CC BY 4.0";
	const bool dark = on_dark();
	const uint16_t c = dark ? RGB(215, 215, 215) : RGB(40, 40, 40), plate = dark ? 0 : RGB(255, 255, 255);
	int layer = layer_now();
	if (tiles_has(TILES_WORLD) && (!tiles_has(layer) || zoom < (float)tiles_layer_zmin(layer) - 0.5f)) {
		d_plate(&f24, x, y - 10, "Natural Earth, LINZ, NASA", c, plate);
		return;
	}
	if (!tiles_has(layer))
		return;
	if (layer == TILES_AERIAL)
		s = "Sourced from LINZ. CC BY 4.0";
	if (layer == TILES_SEA) {	// whose depths they are; and a chart it is not
		s = "LINZ, DOC CC BY 4.0; NIWA";
		d_plate(&f24, x, y - 44, "Not for navigation", RGB(255, 255, 255), RGB(170, 30, 30));
	}
	d_plate(&f24, x, y - 10, s, c, plate);
}

// ---- The card at the bottom: what is picked, or the middle when the map has been moved ----------------------------
enum { M_LAYERS = 1, M_IN, M_OUT, M_ME, M_GUIDE, M_CLOSE, M_MSG, M_GO, M_MORE, M_MARK, M_PANEL, M_OPEN, M_SEND, M_SEA,
       M_BACK, M_DEEP, M_DAY, M_DAY_OFF, M_NEARER };
#define PANEL_H 206

// Is there anything to say in it? (What was picked may have gone meanwhile)
static bool card_up(void)
{
	bool there = false;
	fresh_over();
	if (sel.kind == SEL_STA) {
		app_lock();
		for (int i = 0; i < sta_count(); i++)
			there |= sta_at(i)->pos && tl_call_equal(sta_at(i)->call, sel.call);
		app_unlock();
	} else if (sel.kind == SEL_WPT) {
		for (int i = 0; i < nwpt; i++)
			there |= wpts[i].num == sel.num;
	} else if (sel.kind == SEL_PHOTO) {
		there = photo_find(&sel.photo) >= 0;
	} else if (sel.kind == SEL_HEARD) {
		nhm = dm_heard_marks(hm, DM_MARKS_MAX);
		there = heard_at(sel.call, sel.num) != NULL;
	} else {
		there = sel.kind == SEL_SPOT;
	}
	if (!there)
		sel.kind = SEL_NONE;
	return there || (!follow && !in3d);
}

// What its first button does, for the keyboard
static int first_button(void)
{
	return sel.kind == SEL_STA || (sel.kind == SEL_HEARD && !sel.num) ? M_MSG : sel.kind == SEL_PHOTO ? M_OPEN : M_GO;
}

static void panel(const nav_view_t *v)
{
	char name[64] = "", line[96] = "", more[96] = "", d[40];
	const char *lab[3] = { NULL, NULL, NULL };
	int ids[3] = { 0 }, n = 0;
	uint16_t color = C_WPT;
	int32_t lat, lon;
	if (sel.kind == SEL_STA) {
		station_t s = { 0 };
		app_lock();
		for (int i = 0; i < sta_count(); i++)
			if (tl_call_equal(sta_at(i)->call, sel.call))
				s = *sta_at(i);
		app_unlock();
		if (!s.call[0])
			return;
		char ago[24];
		app_fmt_ago(s.ms, ago, sizeof(ago));
		fmt_away(d, sizeof(d), v, s.lat, s.lon);
		sel.lat = s.lat;
		sel.lon = s.lon;
		snprintf(name, sizeof(name), "%s", s.call);
		snprintf(line, sizeof(line), "%s%s%s, %d dBm", d, d[0] ? " " T_DOT " " : "", ago, s.rssi);
		snprintf(more, sizeof(more), "%s", s.comment);
		lab[n] = "Message"; ids[n++] = M_MSG;
		lab[n] = "Go to"; ids[n++] = M_GO;
		lab[n] = "More"; ids[n++] = M_MORE;
		color = C_STA;
	} else if (sel.kind == SEL_WPT) {
		int i = 0;
		while (i < nwpt && wpts[i].num != sel.num)
			i++;
		if (i == nwpt)
			return;
		sel.lat = wpts[i].lat;
		sel.lon = wpts[i].lon;
		snprintf(name, sizeof(name), "%s", wpts[i].name);
		fmt_away(line, sizeof(line), v, sel.lat, sel.lon);
		fmt_grid(more, sizeof(more), sel.lat, sel.lon);
		lab[n] = "Go to"; ids[n++] = M_GO;
		if (in3d) {
			lab[n] = "Closer"; ids[n++] = M_NEARER;
		}
		lab[n] = "More"; ids[n++] = M_MORE;
	} else if (sel.kind == SEL_HEARD) {
		const dm_mark_t *m = heard_at(sel.call, sel.num);
		if (!m || !dm_heard_lines(sel.call, sel.num, v, line, sizeof(line), more, sizeof(more)))
			return;
		sel.lat = m->lat;
		sel.lon = m->lon;
		snprintf(name, sizeof(name), "%s", m->call);
		if (!m->kind) {
			lab[n] = "Message";
			ids[n++] = M_MSG;
		}
		lab[n] = "Go to"; ids[n++] = M_GO;
		lab[n] = "More"; ids[n++] = M_MORE;
		color = C_HEARD;
	} else if (sel.kind == SEL_PHOTO) {
		photo_t p;
		if (!photo_get(photo_find(&sel.photo), &p))
			return;
		sel.lat = p.i.lat;
		sel.lon = p.i.lon;
		fmt_when(name, sizeof(name), p.when);
		if (!p.when)
			snprintf(name, sizeof(name), "Photo");
		fmt_away(d, sizeof(d), v, sel.lat, sel.lon);
		snprintf(line, sizeof(line), "%s%s%s", p.id.came ? p.i.who[0] ? "From " : "Received" : "Taken here",
			 p.id.came ? p.i.who : "", d[0] ? "  " T_DOT "  " : "");
		snprintf(line + strlen(line), sizeof(line) - strlen(line), "%s", d);
		fmt_grid(more, sizeof(more), sel.lat, sel.lon);
		lab[n] = "Open"; ids[n++] = M_OPEN;
		lab[n] = "Go to"; ids[n++] = M_GO;
		lab[n] = "Send"; ids[n++] = M_SEND;
		color = C_PHOTO;
	} else {
		if (sel.kind == SEL_SPOT) {
			lat = sel.lat;
			lon = sel.lon;
		} else {
			from_screen((float)MID_X, (float)MID_Y, &lat, &lon);
			sel.lat = lat;
			sel.lon = lon;
		}
		fmt_away(name, sizeof(name), v, lat, lon);
		if (sel.kind == SEL_SPOT && spot_name[0]) {	// one with a name: the name first, then how far it is
			char away[sizeof(name)];
			memcpy(away, name, sizeof(away));
			snprintf(name, sizeof(name), "%s%s%s", spot_name, away[0] ? "  " : "", away);
		}
		if (!name[0])
			snprintf(name, sizeof(name), "%s", sel.kind == SEL_SPOT ? "This spot" : "The middle");
		fmt_grid(line, sizeof(line), lat, lon);
		fmt_latlon(more, sizeof(more), lat, lon);
		lab[n] = "Go here"; ids[n++] = M_GO;
		lab[n] = "Mark it"; ids[n++] = M_MARK;
	}
	if (in3d && (sel.kind == SEL_WPT || sel.kind == SEL_PHOTO || !more[0]))	// (how deep it is there says more than its grid reference)
		deep_depth(sel.lat, sel.lon, more, sizeof(more));
	const int on = in3d ? IN3D : 0;
	int x = edge_left() - 2, w = LCD_W - 24, y = area.y + area.h - PANEL_H - 12;
	d_round_tint(x - 2, y - 2, w + 4, PANEL_H + 6, 26, 0, 8);
	d_round(x, y, w, PANEL_H, 24, th.card);
	ui_zone(on + M_PANEL, 0, x, y, w, PANEL_H, Z_DEAD);
	d_disc(x + 34, y + 36, 11, in3d && color == C_WPT ? RGB(96, 184, 255) : in3d && color == C_PHOTO ? RGB(190, 130, 240) : color);	// (its card is dark)
	d_text_fit(&f34b, x + 58, y + 14, w - 130, name, th.fg);
	d_icon(IC_CLOSE, 48, x + w - 64, y + 12, th.dim);
	ui_zone(on + M_CLOSE, 0, x + w - 84, y, 84, 76, 0);
	d_text_fit(&f24, x + 24, y + 60, w - 48, line, th.fg);
	d_text_fit(&f24, x + 24, y + 90, w - 48, more, th.dim);
	int bw = (w - 32 - 12 * (n - 1)) / n;
	for (int i = 0; i < n; i++)
		ui_button(on + ids[i], 0, x + 16 + i * (bw + 12), y + 130, bw, 64, IC_NONE, lab[i], i == 0 ? B_MAIN : B_PLAIN, false);
}

// Going somewhere: how far, which way and how long, along the top
static bool guide(const nav_view_t *v)
{
	if (v->target.kind == NAV_TARGET_NONE)
		return false;
	int x = edge_left() - 2, y = area.y + 12, w = LCD_W - 24 - 96, h = 92;
	d_round_tint(x - 2, y - 2, w + 4, h + 6, 24, 0, 8);
	const int on = in3d ? IN3D : 0;
	d_round(x, y, w, h, 22, ui_down(on + M_GUIDE, 0) ? th.press : th.card);
	ui_zone(on + M_GUIDE, 0, x, y, w, h, 0);
	char b[64], d[16];
	d_text_fit(&f28, x + 92, y + 8, w - 104, v->target.name, th.fg);
	if (!v->fix) {
		d_text_fit(&f24, x + 92, y + 48, w - 104, "Waiting for a GPS fix", th.warn);
		d_icon(IC_GOTO, 48, x + 22, y + 22, th.dim);
		return true;
	}
	uint32_t m = nav_distance_m(v->pos.lat, v->pos.lon, v->target.lat, v->target.lon);
	uint16_t brg = nav_bearing(v->pos.lat, v->pos.lon, v->target.lat, v->target.lon);
	float head = 0;
	bool rel = v->moving && v->pos.course != NAV_COURSE_NONE;
	if (rel)
		head = v->pos.course;
	else
		rel = p4_heading(&head);
	arrow((float)x + 46, (float)y + 46, 34, (float)brg - (rel ? head : 0), th_night || in3d ? th.fg : C_WPT);
	fmt_dist(d, sizeof(d), m);
	int o = snprintf(b, sizeof(b), "%s ", d);
	fmt_bearing(b + o, (int)sizeof(b) - o, brg);
	if (v->moving && v->pos.speed_kmh != NAV_SPEED_NONE && v->pos.speed_kmh > 0) {
		uint32_t min = m * 60u / (v->pos.speed_kmh * 1000u);
		o = (int)strlen(b);
		if (min < 600)
			snprintf(b + o, sizeof(b) - (size_t)o, min >= 60 ? " " T_DOT " %lu h %lu min" : " " T_DOT " %lu min",
				 (unsigned long)(min >= 60 ? min / 60 : min), (unsigned long)(min % 60));
	}
	bool wide = d_textw(&f28, b) > w - 104;
	d_text_fit(wide ? &f24 : &f28, x + 92, wide ? y + 49 : y + 46, w - 104, b, th.dim);
	return true;
}

// Whose day's line is on the map (scr_map_day), under the way to go: a tap shows all of it again, the cross takes it off. How wide it is
static int day_plate(int x, bool guided, bool draw)
{
	const int on = in3d ? IN3D : 0, tw = d_textw(&f28, day_name), sw = d_textw(&f24, day_whose), y = area.y + (guided ? 126 : 14);
	const int most = in3d ? LCD_W - 24 - 96 : layer_x(0) - 14 - x, want = (tw > sw ? tw : sw) + 20 + 76, w = want < most ? want : most;
	if (!nday || !draw)
		return nday ? w : 0;
	d_round(x, y, w, 82, 22, ui_down(on + M_DAY, 0) || ui_down(on + M_DAY_OFF, 0) ? th.press : th.card);
	d_text_fit(&f24, x + 20, y + 8, w - 20 - 72, day_whose, th.dim);
	d_text_fit(&f28, x + 20, y + 40, w - 20 - 72, day_name, th.fg);
	d_icon(IC_CLOSE, 32, x + w - 54, y + 25, th.dim);
	ui_zone(on + M_DAY, 0, x, y, w - 72, 82, 0);
	ui_zone(on + M_DAY_OFF, 0, x + w - 72, y, 72, 82, 0);
	return w;
}

// ---- Fingers ------------------------------------------------------------------------------------------------------
enum { F_NONE, F_TAP, F_PAN, F_PINCH, F_HELD };
static int mode;
static struct { bool on; float x, y; } fg[HW_FINGERS];
static float down_x, down_y, pinch_d, pinch_z;
static double pin_x, pin_y;		// the spot of the world held between two fingers, or zoomed about
static uint32_t down_ms, tap_ms, still_ms, last_ms;
static float tap_x, tap_y, vx, vy;	// the last tap; how fast the map goes on by itself, pixels a millisecond
static struct { float x, y; uint32_t ms; } trail[6];
static int ntrail;
static bool zooming;			// a zoom going by itself: to zoom_to, about pin at (zoom_x, zoom_y)
static float zoom_to, zoom_x, zoom_y;

static void touched(void) { still_ms = hw_ms(); ui_dirty(); }
static bool moving(void)
{
	return mode == F_PAN || mode == F_PINCH || zooming || vx != 0 || vy != 0 || hw_ms() - still_ms < 90u;
}

static void set_zoom(float z)
{
	zoom = z < zleast() ? zleast() : z > ZMAX ? ZMAX : z;
}

static void world_at(float x, float y, double *wx, double *wy)
{
	double n = world_px();
	*wx = cx + (x - (float)MID_X) / n;
	*wy = cy + (y - (float)MID_Y) / n;
}

static void put_at(double wx, double wy, float x, float y)	// that spot of the world goes to (x, y)
{
	double n = world_px();
	cx = wx - (x - (float)MID_X) / n;
	cy = wy - (y - (float)MID_Y) / n;
	clamp_view();
}

static void zoom_by(float dz, float x, float y)
{
	if (!zooming)
		zoom_to = zoom;
	zoom_to = floorf((zoom_to + dz) * 2.0f + 0.5f) / 2.0f;
	zoom_to = zoom_to < zleast() ? zleast() : zoom_to > ZMAX ? ZMAX : zoom_to;
	if (follow) {			// about you, wherever the finger was
		x = (float)MID_X;
		y = (float)MID_Y;
	}
	world_at(x, y, &pin_x, &pin_y);
	zoom_x = x;
	zoom_y = y;
	zooming = true;
	touched();
}

static void pick(float x, float y)
{
	float best = TAP_R * TAP_R;
	int kind = SEL_NONE;
	char call[TL_CALL_LEN] = "";
	uint16_t num = 0;
	int photo = -1;
	for (int i = 0; i < npins; i++) {	// on the picture itself: the newest there is on top
		float px, py;
		to_screen(pins[i].lat, pins[i].lon, &px, &py);
		if (photo < 0 && !behind && fabsf(px - x) < PIN_W / 2 + 6 && y < py + 6 && y > py - PIN_UP - PIN_H - 10)
			photo = i;
	}
	if (P4.map_show & MAPS_WAYPOINTS)
		for (int i = 0; i < nwpt; i++) {
			float px, py;
			to_screen(wpts[i].lat, wpts[i].lon, &px, &py);
			float d = (px - x) * (px - x) + (py - y) * (py - y);
			if (d < best && !behind) {
				best = d;
				kind = SEL_WPT;
				num = wpts[i].num;
			}
		}
	if (P4.map_show & MAPS_STATIONS) {
		app_lock();
		for (int i = 0; i < sta_count(); i++) {
			const station_t *s = sta_at(i);
			float px, py;
			if (!s->pos)
				continue;
			to_screen(s->lat, s->lon, &px, &py);
			float d = (px - x) * (px - x) + (py - y) * (py - y);
			if (d < best && !behind) {
				best = d;
				kind = SEL_STA;
				snprintf(call, sizeof(call), "%s", s->call);
			}
		}
		app_unlock();
	}
	if (P4.map_show & MAPS_STATIONS)
		for (int i = 0; i < nhm; i++) {
			float px, py;
			to_screen(hm[i].lat, hm[i].lon, &px, &py);
			float d = (px - x) * (px - x) + (py - y) * (py - y);
			if (d < best && !behind) {
				best = d;
				kind = SEL_HEARD;
				num = hm[i].kind;
				snprintf(call, sizeof(call), "%s", hm[i].call);
			}
		}
	// a waypoint or a station under the point of a photo is nearer to the finger than the photo's middle
	if (photo >= 0 && best > 20 * 20) {
		kind = SEL_PHOTO;
		sel.photo = pins[photo].id;
	}
	sel.kind = (uint8_t)kind;
	snprintf(sel.call, sizeof(sel.call), "%s", call);
	sel.num = num;
	ui_dirty();
}

static void start_pan(float x, float y)
{
	mode = F_PAN;
	down_x = x;
	down_y = y;
	ntrail = 0;
}

static void start_pinch(uint32_t ms)
{
	float dx = fg[1].x - fg[0].x, dy = fg[1].y - fg[0].y;
	mode = F_PINCH;
	pinch_d = sqrtf(dx * dx + dy * dy);
	if (pinch_d < 40)
		pinch_d = 40;
	pinch_z = zoom;
	down_ms = ms;
	world_at((fg[0].x + fg[1].x) / 2, (fg[0].y + fg[1].y) / 2, &pin_x, &pin_y);
}

static bool map_touch(scr_t *s, int f, int ev, int ix, int iy, uint32_t ms)
{
	(void)s;
	float x = (float)ix, y = (float)iy;
	if (ev == TOUCH_DOWN) {
		if (ix < area.x || ix >= area.x + area.w || iy < area.y || iy >= area.y + area.h)
			return false;
		fg[f].on = true;
		fg[f].x = x;
		fg[f].y = y;
		vx = vy = 0;
		zooming = false;
		if (fg[0].on && fg[1].on) {
			start_pinch(ms);
		} else {
			mode = F_TAP;
			down_x = x;
			down_y = y;
			down_ms = ms;
		}
		touched();
		return true;
	}
	fg[f].x = x;
	fg[f].y = y;
	if (ev == TOUCH_MOVE) {
		if (mode == F_TAP && (fabsf(x - down_x) > SLOP || fabsf(y - down_y) > SLOP))
			start_pan(x, y);
		if (mode == F_PAN) {
			double n = world_px();
			if (x != down_x || y != down_y)
				follow = false;
			cx -= (x - down_x) / n;
			cy -= (y - down_y) / n;
			clamp_view();
			down_x = x;
			down_y = y;
			for (int i = 5; i > 0; i--)
				trail[i] = trail[i - 1];
			trail[0].x = x;
			trail[0].y = y;
			trail[0].ms = ms;
			if (ntrail < 6)
				ntrail++;
			touched();
		} else if (mode == F_PINCH) {
			float dx = fg[1].x - fg[0].x, dy = fg[1].y - fg[0].y, d = sqrtf(dx * dx + dy * dy);
			set_zoom(pinch_z + log2f((d < 40 ? 40 : d) / pinch_d));
			if (follow) {
				nav_view_t v;	// zoomed about you while the map is on you
				if (here(&v))
					ll_to_world(v.pos.lat, v.pos.lon, &cx, &cy);
			} else {
				put_at(pin_x, pin_y, (fg[0].x + fg[1].x) / 2, (fg[0].y + fg[1].y) / 2);
			}
			touched();
		}
		return true;
	}
	fg[f].on = false;
	if (mode == F_PINCH) {
		bool tap2 = ms - down_ms < 260u && fabsf(zoom - pinch_z) < 0.12f;
		if (fg[!f].on && !tap2)
			start_pan(fg[!f].x, fg[!f].y);
		else if (fg[!f].on)
			mode = F_HELD;
		else
			mode = F_NONE;
		if (tap2)		// a tap with two fingers: out
			zoom_by(-1, (float)MID_X, (float)MID_Y);
		touched();
		return true;
	}
	if (mode == F_PAN) {
		int i = ntrail - 1;
		while (i > 0 && ms - trail[i].ms > 100)
			i--;
		if (i > 0 && trail[0].ms > trail[i].ms && ms - trail[0].ms < 60) {
			float dt = (float)(trail[0].ms - trail[i].ms);
			vx = (trail[0].x - trail[i].x) / dt;
			vy = (trail[0].y - trail[i].y) / dt;
			if (vx * vx + vy * vy < 0.04f)
				vx = vy = 0;
		}
	} else if (mode == F_TAP) {
		if (ms - tap_ms < 320u && fabsf(x - tap_x) < 50 && fabsf(y - tap_y) < 50) {
			tap_ms = 0;
			zoom_by(1, x, y);	// twice in one place: in
		} else {
			tap_ms = ms;
			tap_x = x;
			tap_y = y;
			pick(x, y);
		}
	}
	mode = F_NONE;
	touched();
	return true;
}

// ---- The sea floor, on and off ------------------------------------------------------------------------------------
// It is there for a stretch of coast, not for the country: with none of it in view, turning it on goes to it
typedef struct {
	double x, y, w, h;		// the view's middle and its size, in tiles
	bool in_view;
	int n;
	uint32_t x0, y0, x1, y1;	// what it covers, from the first tile to the last
	double best, bx, by;		// how far the nearest one is, squared, and its middle
} cover_t;

static bool cover_view(uint32_t x, uint32_t y, void *ctx)
{
	cover_t *c = ctx;
	c->in_view = fabs(x + 0.5 - c->x) * 2 < c->w + 1 && fabs(y + 0.5 - c->y) * 2 < c->h + 1;
	return !c->in_view;
}

static bool cover_all(uint32_t x, uint32_t y, void *ctx)
{
	cover_t *c = ctx;
	double dx = x + 0.5 - c->x, dy = y + 0.5 - c->y, d = dx * dx + dy * dy;
	if (!c->n || x < c->x0)
		c->x0 = x;
	if (!c->n || x > c->x1)
		c->x1 = x;
	if (!c->n || y < c->y0)
		c->y0 = y;
	if (!c->n || y > c->y1)
		c->y1 = y;
	if (!c->n || d < c->best) {
		c->best = d;
		c->bx = x + 0.5;
		c->by = y + 0.5;
	}
	c->n++;
	return true;
}

// The whole of what it covers, or the nearest of it, looked up at zoom z
static cover_t cover(int z, bool (*each)(uint32_t, uint32_t, void *))
{
	double n = ldexp(1.0, z), px = world_px() / n;
	cover_t c = { .x = cx * n, .y = cy * n, .w = area.w / px, .h = area.h / px };
	tc_walk(TILES_SEA, (uint8_t)z, each, &c);
	return c;
}

// Some of it would show, as close in as the map is
static bool sea_in_view(void)
{
	int lo = tiles_layer_zmin(TILES_SEA), hi = tiles_layer_zmax(TILES_SEA), z = (int)floorf(zoom + 0.5f);
	if (z >= SEA_DETAIL_Z && lo < SEA_DETAIL_Z)	// the last zoom it has all of its tiles at
		z = SEA_DETAIL_Z - 1;
	return z >= lo && cover(z > hi ? hi : z, cover_view).in_view;
}

#define NEAR_M 20000.0			// farther from the nearest of it than this, the map shows all of what it covers
static void sea_go(void)
{
	int lo = tiles_layer_zmin(TILES_SEA), hi = tiles_layer_zmax(TILES_SEA), z = hi < 13 ? hi : lo > 13 ? lo : 13;
	cover_t c = cover(z, cover_all);
	if (!c.n)
		return;
	double n = ldexp(1.0, z), away = sqrt(c.best) * world_px() / n * m_per_px();
	double w = area.w / 256.0 / (c.x1 - c.x0 + 1), h = area.h / 256.0 / (c.y1 - c.y0 + 1);
	float all = (float)(z + log2(w < h ? w : h)), most = (float)(z + 1);	// all of it on the screen; one tile of it
	if (away > NEAR_M && all > (float)lo - 0.45f) {
		cx = (c.x0 + c.x1 + 1) / 2.0 / n;
		cy = (c.y0 + c.y1 + 1) / 2.0 / n;
		zoom = all < most ? all : most;
		ui_toast("All of the sea floor map");
	} else {
		cx = c.bx / n;
		cy = c.by / n;
		zoom = zoom < (float)lo + 0.5f ? (float)lo + 0.5f : zoom > most ? most : zoom;
		ui_toast("The nearest sea floor");
	}
	follow = false;
	sel.kind = SEL_NONE;
	vx = vy = 0;
	zooming = false;
	ui_dirty();
}

static void sea_show(bool on)
{
	P4.map_show = (uint8_t)(on ? P4.map_show | MAPS_SEA : P4.map_show & ~MAPS_SEA);
	p4_save();
	ui_dirty();
	if (on && ui_top() == &scr_map && !sea_in_view())	// (from Settings the map stays where it is)
		sea_go();
}

// ---- The screen ---------------------------------------------------------------------------------------------------
// What there can be on the sheet, the maps first; and what is in each of its rows, for not every pack has other colors
enum { L_TOPO, L_AERIAL, L_SEA, L_DARK, L_DEEP, L_STATIONS, L_WAYPOINTS, L_TRACK, L_PHOTOS, L_N };
static uint8_t rows[L_N];

// The sea floor in 3D is one more of them, in the GPS and maps app; Tropo complete's map stays as it was. It is another page (sea3d.c)
// in this one's place: whatever opens the map opens it. A waypoint, a station or a photo that is picked from its list and isn't on it is
// shown on the flat map, until a map is picked again
static bool flat;
static bool deep_app(void) { return ui_app_now() == &app_maps; }
static bool deep_on(void) { return (P4.map_show & MAPS_DEEP) && !flat && deep_app(); }
// Where the 3D map is to go when it is open: to where the flat one was; or to one mark, from close by, or all of a day's line. If there is
// nothing of the map there, a mark or a line is shown on the flat one after all
enum { TO_NOTHING, TO_PLACE, TO_MARK, TO_DAY };
static struct { uint8_t what; bool follow; int32_t lat, lon; float m; } to_deep;
static void deep_pick(void)
{
	to_deep.what = TO_PLACE;
	to_deep.follow = follow;
	world_to_ll(cx, cy, &to_deep.lat, &to_deep.lon);
	clat = to_deep.lat;
	to_deep.m = m_per_px();
	flat = false;
	if (sel.kind == SEL_SPOT)
		sel.kind = SEL_NONE;
	P4.map_show |= MAPS_DEEP;
	p4_save();
	if (deep_state() == DEEP_FAILED)	// (asked for again: tried again)
		deep_close();
	ui_dirty();
}
static void deep_leave(void)			// the flat map is wanted: at the same place, as close
{
	int32_t lat, lon;
	float dot_m;
	bool on;
	if (deep_on() && deep_at(&lat, &lon, &dot_m, &on)) {
		ll_to_world(lat, lon, &cx, &cy);
		follow = on;
		zoom = fminf(ZMAX, fmaxf(ZMIN, log2f(156543.03f * cosf((float)lat * 1.7453293e-9f) / fmaxf(dot_m, 0.05f))));
		vx = vy = 0;
		zooming = false;
	}
	deep_close();
}

static void show_layer(int l)
{
	if (!tiles_has(l))
		return;
	if (l != TILES_SEA) {
		uint8_t b = (uint8_t)l;
		picked = l;
		hw_kv_set("maplayer", &b, 1);
	}
	sea_show(l == TILES_SEA);
}

// The sea floor in its other colours (maps/sea/colours.txt), or in its own
static void show_dark(bool on)
{
	if (on == tiles_dark() || !tiles_set_dark(on))
		return;
	uint8_t b = on;
	hw_kv_set("mapdark", &b, 1);
	tc_again();
	ui_dirty();
}

static void toggle(uint8_t what)		// one of the things on the map: MAPS_*
{
	P4.map_show ^= what;
	p4_save();
	over_ok = pins_ok = false;
	if (photos_shown())
		photo_look();
	ui_dirty();
}
static void layers_done(int i, void *c)
{
	(void)c;
	uint8_t what = rows[i];
	if (what == L_DEEP) {
		if (!deep_on() || deep_state() == DEEP_FAILED)
			deep_pick();
		return;
	}
	if (what <= L_DARK) {
		if (deep_app()) {
			deep_leave();
			flat = false;
			P4.map_show &= (uint8_t)~MAPS_DEEP;
		}
		if (what >= L_SEA)
			show_dark(what == L_DARK);
		show_layer(what == L_TOPO ? TILES_TOPO : what == L_AERIAL ? TILES_AERIAL : TILES_SEA);
		return;
	}
	toggle(what == L_STATIONS ? MAPS_STATIONS : what == L_WAYPOINTS ? MAPS_WAYPOINTS : what == L_TRACK ? MAPS_TRACK : MAPS_NO_PHOTOS);
}

static int base_rows(mitem_t *it)
{
	int l = deep_on() ? -1 : layer_now(), n = 0;
	bool dark = tiles_dark();
	it[n] = (mitem_t){ IC_MOUNTAIN, "Topo map", map_info(),
			   (uint8_t)(!tiles_has(TILES_TOPO) ? MI_OFF : l == TILES_TOPO ? MI_ON : 0) };
	rows[n++] = L_TOPO;
	it[n] = (mitem_t){ IC_SATELLITE, "Aerial photos", map_aerial_info(),
			   (uint8_t)(!tiles_has(TILES_AERIAL) ? MI_OFF : l == TILES_AERIAL ? MI_ON : 0) };
	rows[n++] = L_AERIAL;
	it[n] = (mitem_t){ IC_WAVES, "Sea floor", tiles_has(TILES_SEA) ? map_sea_info() :
			   "Not on the card: it goes in maps/sea",
			   (uint8_t)(!tiles_has(TILES_SEA) ? MI_OFF : l == TILES_SEA && !dark ? MI_ON : 0) };
	rows[n++] = L_SEA;
	if (tiles_dark_has()) {	// the same map with black water and bright lines
		it[n] = (mitem_t){ IC_WAVES, "Sea floor, dark", "Black water, bright lines",
				   l == TILES_SEA && dark ? MI_ON : 0 };
		rows[n++] = L_DARK;
	}
	if (deep_app()) {
		it[n] = (mitem_t){ IC_WAVES, "Sea floor in 3D", deep_there() ? deep_info() :
				   "Not on the card: maps/sea3d",
				   (uint8_t)(!deep_there() ? MI_OFF : deep_on() ? MI_ON : 0) };
		rows[n++] = L_DEEP;
	}
	return n;
}
void map_other(void)				// the maps alone: for the 3D page, which has a sheet of its own for the rest
{
	mitem_t it[L_N];
	int n = base_rows(it);
	ui_menu("Map", NULL, it, n, layers_done, NULL);
}
void map_layers_menu(void)
{
	mitem_t it[L_N];
	int n = base_rows(it);
	it[n] = (mitem_t){ IC_STATIONS, "Stations heard", NULL,
			   (uint8_t)(MI_LINE | (P4.map_show & MAPS_STATIONS ? MI_ON : 0)) };
	rows[n++] = L_STATIONS;
	it[n] = (mitem_t){ IC_PIN, "Waypoints", NULL, P4.map_show & MAPS_WAYPOINTS ? MI_ON : 0 };
	rows[n++] = L_WAYPOINTS;
	it[n] = (mitem_t){ IC_ROUTE, "Track", NULL, P4.map_show & MAPS_TRACK ? MI_ON : 0 };
	rows[n++] = L_TRACK;
	it[n] = (mitem_t){ IC_PHOTO, "Photos", NULL, photos_shown() ? MI_ON : 0 };
	rows[n++] = L_PHOTOS;
	ui_menu("What the map shows", NULL, it, n, layers_done, NULL);
}

// From the one to the other: a map of ours as the glass has it
static void copy(const sheet_t *to, const sheet_t *from)
{
	if (to->row == from->row && to->along == to->row) {
		memcpy(to->px, from->px, (size_t)to->row * (size_t)to->down * sizeof(uint16_t));
		return;
	}
	for (int y = 0; y < to->down; y++)
		memcpy(to->px + y * to->row, from->px + y * from->row, (size_t)to->along * sizeof(uint16_t));
}

static void map_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	bool fix = here(&v);
	ui_body(&area.x, &area.y, &area.w, &area.h);
	if (cx < 0)
		center_me();
	if (follow && fix)
		ll_to_world(v.pos.lat, v.pos.lon, &cx, &cy);
	prep();
	sheet_t fb = { .row = LCD_W }, keep;
	fb.px = d_lies(area.x, area.y, area.w, area.h, &fb.along, &fb.down);
	if (!canvas) {			// (upright there is the most of it: sideways it is as large as that, less the tabs)
#ifdef ESP_PLATFORM
		canvas = heap_caps_aligned_alloc(128, CANVAS * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
#else
		canvas = malloc(CANVAS * sizeof(uint16_t));
#endif
	}
	keep = (sheet_t){ .px = canvas, .row = fb.along, .along = fb.along, .down = fb.down };
	int layer = layer_now(), up = card_up() ? PANEL_H + 26 : 0;
	bool guided = v.target.kind != NAV_TARGET_NONE;
	if (moving() || tc_busy() || !canvas) {		// (tiles still coming: smoothly once the last of them is here)
		draw_tiles(&fb, false);
		if (layer == TILES_SEA)
			draw_names(up, guided);
		drawn.ok = false;
	} else {
		uint32_t ser = tc_serial();
		bool same = drawn.ok && drawn.x == cx && drawn.y == cy && drawn.z == zoom && drawn.layer == layer && drawn.way == d_way &&
			    drawn.night == th_night && drawn.serial == ser && drawn.up == up && drawn.guided == guided;
		if (!same) {
			draw_tiles(&keep, true);
			drawn.way = d_way;
			drawn.x = cx;
			drawn.y = cy;
			drawn.z = zoom;
			drawn.layer = layer;
			drawn.up = up;
			drawn.guided = guided;
			drawn.night = th_night;
			drawn.serial = ser;
			drawn.ok = true;
		}
		copy(&fb, &keep);
		if (!same && layer == TILES_SEA) {	// its names are kept with it: letters go into the screen's frame only
			draw_names(up, guided);
			copy(&keep, &fb);
		}
	}
	fresh_over();
	draw_track();
	draw_day();
	draw_target(&v);
	refresh_pins();
	draw_photos();
	if (P4.map_show & MAPS_WAYPOINTS)
		draw_waypoints();
	if (P4.map_show & MAPS_STATIONS) {
		draw_heard();
		draw_stations();
	}
	draw_me(&v);
	if (sel.kind == SEL_SPOT) {
		float x, y;
		to_screen(sel.lat, sel.lon, &x, &y);
		const float r = spot_name[0] ? spot_m / m_per_px() : 0;
		if (r > 20 && r < 3000) {
			d_ring(x, y, r + 1, 6, RGB(255, 255, 255));
			d_ring(x, y, r - 1, 3, C_WPT);
		}
		d_disc(x, y, 15, RGB(255, 255, 255));
		d_disc(x, y, 11, C_WPT);
	} else if (!follow && sel.kind == SEL_NONE) {	// moved: a cross marks the middle
		float x = (float)MID_X, y = (float)MID_Y;
		for (int k = 0; k < 2; k++) {
			uint16_t c = k ? RGB(20, 20, 20) : RGB(255, 255, 255);
			float w = k ? 3 : 7, a = k ? 26 : 28, b = k ? 8 : 6;
			d_line(x - a, y, x - b, y, w, c);
			d_line(x + b, y, x + a, y, w, c);
			d_line(x, y - a, x, y - b, w, c);
			d_line(x, y + b, x, y + a, w, c);
		}
	}
	const int l = edge_left(), r = edge_right();
	int bottom = area.y + area.h - 14;
	draw_credit(l, bottom - up - 6);
	draw_scale(l, bottom - up - (layer == TILES_SEA ? 84 : 48));
	if (th_night)			// the maps are drawn for daylight: in shades of red for the night, and all that is on them
		d_redden(area.x, area.y, area.w, area.h, layer == TILES_AERIAL ? RED_PHOTO : on_dark() ? RED_DARK : RED_PAPER);
	guide(&v);
	if (up)
		panel(&v);
	bottom -= ui_wide() ? 0 : up;	// (sideways the card is beside them)
	int note_x = l;
	if (ui_depth() > 1) {		// over another app's screen, not a tab of its own: the way back, under the guide
		ui_icon_button(M_BACK, l, area.y + (guided ? 126 : 14), 82, IC_BACK, false);
		note_x = l + 96;
	}
	int note_y = area.y;
	if (day_plate(note_x, guided, true))
		note_y += 96;
	ui_icon_button(M_LAYERS, layer_x(0), layer_y(0), 82, IC_LAYERS, false);
	const bool waves = tiles_has(TILES_SEA) && !sea_only();
	if (waves)
		ui_icon_button(M_SEA, layer_x(1), layer_y(1), 82, IC_WAVES, sea_on());
	if (deep_app() && deep_there()) {
		const int i = waves ? 2 : 1;
		ui_icon_button(M_DEEP, layer_x(i), layer_y(i), 82, IC_NONE, false);
		d_text_c(&f34b, layer_x(i) + 41, layer_y(i) + 41 - f34b.line / 2, "3D", th.fg);
	}
	ui_icon_button(M_ME, r, bottom - 82, 82, IC_LOCATE, follow && fix);
	ui_icon_button(M_OUT, r, bottom - 82 * 2 - 14, 82, IC_MINUS, false);
	ui_icon_button(M_IN, r, bottom - 82 * 3 - 28, 82, IC_PLUS, false);
	if (!map_ready())
		d_plate(&f24, note_x, note_y + (guided ? 128 : 34), hw_sd_ok() ? "No map pack on the card" : "No microSD card: no map",
			th.fg, th.card);
	else if (!fix && !guided)
		d_plate(&f24, note_x, note_y + 34, "Waiting for a GPS fix", th.fg, th.card);
}

static void go_to(void)
{
	char name[NAV_NAME_LEN + 1] = "MAP";
	if (sel.kind == SEL_PHOTO)
		snprintf(name, sizeof(name), "PHOTO");
	else if (sel.kind == SEL_SPOT && spot_name[0])
		snprintf(name, sizeof(name), "%s", spot_name);
	else if (sel.kind == SEL_HEARD)
		snprintf(name, sizeof(name), "%s", sel.call);
	app_lock();
	if (sel.kind == SEL_WPT) {
		navigate_goto_wpt(sel.num);
	} else {
		if (sel.kind == SEL_STA)
			for (int i = 0; i < sta_count(); i++)
				if (tl_call_equal(sta_at(i)->call, sel.call)) {
					sel.lat = sta_at(i)->lat;
					sel.lon = sta_at(i)->lon;
					snprintf(name, sizeof(name), "%s", sel.call);
				}
		navigate_goto_point(sel.lat, sel.lon, name);
	}
	app_unlock();
	sel.kind = SEL_NONE;
	center_me();
	over_ok = false;
}

static void fit(double x0, double x1, double y0, double y1)	// all of that on the screen, where there is nothing over the map
{
	ui_body(&area.x, &area.y, &area.w, &area.h);
	// (the card is at the foot of it, or sideways at its left; the buttons are at its right, and the day's name over it)
	const bool wide = ui_wide();
	const int l = wide ? edge_left() + LCD_W - 24 + 30 : area.x + 30, r = edge_right() - 30, t = area.y + 120,
		  b = area.y + area.h - (wide ? 30 : PANEL_H + 26 + 100);
	const double w = (r - l) / 256.0 / fmax(x1 - x0, 1e-9), h = (b - t) / 256.0 / fmax(y1 - y0, 1e-9);
	const float z = (float)log2(w < h ? w : h);
	zoom = z < ZMIN ? ZMIN : z > 16 ? 16 : z;
	cx = (x0 + x1) / 2 - ((l + r) / 2 - MID_X) / world_px();
	cy = (y0 + y1) / 2 - ((t + b) / 2 - MID_Y) / world_px();
	follow = false;
	vx = vy = 0;
	zooming = false;
	sel.kind = SEL_NONE;
	ui_dirty();
}
static void day_fit(void)
{
	double x0 = 2, x1 = -1, y0 = 2, y1 = -1;
	for (int i = 0; i < nday; i++) {
		double x, y;
		ll_to_world(day[i].lat, day[i].lon, &x, &y);
		x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1;
		y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
	}
	fit(x0, x1, y0, y1);
}

static void day_ends(int32_t a[2], int32_t b[2])	// the south-west and north-east corners of all of it
{
	for (int i = 0; i < nday; i++) {
		a[0] = !i || day[i].lat < a[0] ? day[i].lat : a[0];
		a[1] = !i || day[i].lon < a[1] ? day[i].lon : a[1];
		b[0] = !i || day[i].lat > b[0] ? day[i].lat : b[0];
		b[1] = !i || day[i].lon > b[1] ? day[i].lon : b[1];
	}
}
void scr_map_day(dm_pt_t *p, int n, const char *whose, const char *name)
{
	free(day);
	day = n > 0 ? p : NULL;
	nday = day ? n : 0;
	if (!day)
		free(p);
	snprintf(day_whose, sizeof(day_whose), "%s", whose ? whose : "");
	snprintf(day_name, sizeof(day_name), "%s", name ? name : "");
	if (day) {
		int32_t a[2] = { 0 }, b[2] = { 0 };
		day_ends(a, b);
		flat = deep_app() && !((P4.map_show & MAPS_DEEP) && deep_covers(a[0], a[1]) && deep_covers(b[0], b[1]));
		to_deep.what = flat ? TO_NOTHING : TO_DAY;
		ui_go(&scr_map);
		day_fit();
	}
	deep_show();				// (the 3D map has it too, when that is open)
	ui_dirty();
}

const dm_pt_t *map_day(int *n)
{
	*n = nday;
	return day;
}

static void map_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	float mx = (float)MID_X, my = (float)MID_Y;
	switch (id) {
	case M_LAYERS: map_layers_menu(); break;
	case M_SEA: sea_show(!sea_on()); break;
	case M_DEEP: deep_pick(); break;
	case M_IN: zoom_by(0.5f, mx, my); break;
	case M_OUT: zoom_by(-0.5f, mx, my); break;
	case M_ME: {
		nav_view_t v;
		if (!here(&v))
			ui_toast(G.present ? "Waiting for a GPS fix" : "No GPS found");
		sel.kind = SEL_NONE;
		vx = vy = 0;
		zooming = false;
		center_me();
		touched();
		break;
	}
	case M_GUIDE: scr_pointer_open(); break;
	case M_CLOSE:
		if (sel.kind == SEL_NONE)
			center_me();
		sel.kind = SEL_NONE;
		touched();
		break;
	case M_MSG:
		if (sel.kind == SEL_HEARD)
			dm_thread_open(sel.call);	// (by the radio that heard it)
		else
			scr_compose(sel.call);
		break;
	case M_OPEN: scr_photo_open(&sel.photo); break;
	case M_SEND: scr_photo_send(&sel.photo, NULL); break;
	case M_GO: go_to(); break;
	case M_MORE:
		if (sel.kind == SEL_WPT)
			scr_wpt_open(sel.num);
		else if (sel.kind == SEL_HEARD)
			dm_heard_page(sel.call, sel.num);
		else
			scr_station_open(sel.call);
		break;
	case M_BACK: ui_pop(); break;
	case M_DAY: day_fit(); break;
	case M_DAY_OFF: scr_map_day(NULL, 0, NULL, NULL); break;
	case M_MARK: {
		char name[NAV_NAME_LEN + 1] = "";
		if (sel.kind == SEL_SPOT)
			snprintf(name, sizeof(name), "%s", spot_name);
		app_lock();
		uint16_t n = navigate_mark_at(sel.lat, sel.lon, name);
		app_unlock();
		if (n) {
			ui_toast("Waypoint %03u marked", n);
			sel.kind = SEL_NONE;
			over_ok = false;
			ui_unmark();	// (the arrows move the map again)
		} else {
			ui_toast("Couldn't mark it");
		}
		break;
	}
	default: break;
	}
}

// ---- With LilyGO's keyboard on ----
// For as long as they are down the arrows move the map; I and O (or + and -) zoom, C or the space bar puts you in the middle,
// A is the next map there is on the card and L the sheet of them all. Enter picks what is in the middle, or that spot, and
// marks what can be done with it; G goes there and M marks a waypoint. With Shift the arrows go to the buttons
static uint8_t down_arrows;
static uint32_t arrow_ms;
static bool map_key(scr_t *s, const hw_key_t *k)
{
	const int c = k->key, bit = c == K_LEFT ? 1 : c == K_RIGHT ? 2 : c == K_UP ? 4 : c == K_DOWN ? 8 : 0;
	if (bit && !k->down) {
		down_arrows &= (uint8_t)~bit;
		return false;
	}
	if (bit) {
		if (ui_marked() || k->mods & KB_SHIFT)
			return false;
		if (!down_arrows)
			arrow_ms = hw_ms();
		down_arrows |= (uint8_t)bit;
		vx = vy = 0;
		zooming = false;
		return true;
	}
	if (!k->down || (ui_marked() && (c == K_ENTER || c == ' ')))
		return false;
	switch (c) {
	case 'i': case 'I': case '+': case '=': map_tap(s, M_IN, 0); return true;
	case 'o': case 'O': case '-': map_tap(s, M_OUT, 0); return true;
	case 'c': case 'C': case ' ': map_tap(s, M_ME, 0); return true;
	case 'l': case 'L': map_layers_menu(); return true;
	case 'a': case 'A':
		if (map_toggle_layer())
			ui_toast("%s", map_layer_name());
		return true;
	case K_ENTER:
	case 'g': case 'G':
	case 'm': case 'M':
		if (k->again)
			return true;
		if (sel.kind == SEL_NONE) {
			pick((float)MID_X, (float)MID_Y);
			if (sel.kind == SEL_NONE) {
				from_screen((float)MID_X, (float)MID_Y, &sel.lat, &sel.lon);
				sel.kind = SEL_SPOT;
				spot_name[0] = 0;
			}
			ui_redraw();		// (the card finds out where that is)
		}
		if (c == 'g' || c == 'G')
			map_tap(s, M_GO, 0);
		else if (c != K_ENTER && sel.kind == SEL_SPOT)
			map_tap(s, M_MARK, 0);
		else
			ui_mark(first_button(), 0);
		return true;
	case KB_ESC:
		if (sel.kind == SEL_NONE && !ui_marked())
			return false;
		ui_unmark();
		sel.kind = SEL_NONE;
		return true;
	default: return false;
	}
}
static void by_arrows(uint32_t now, uint32_t dt)
{
	if (!down_arrows)
		return;
	const float held = (float)(now - arrow_ms), v = 0.35f + (held > 700 ? 0.7f : held / 1000.0f);	// pixels a millisecond: gently at first
	const double n = world_px();
	cx += (double)((!!(down_arrows & 2) - !!(down_arrows & 1)) * v * (float)dt) / n;
	cy += (double)((!!(down_arrows & 8) - !!(down_arrows & 4)) * v * (float)dt) / n;
	follow = false;
	clamp_view();
	touched();
}

static void marks_tick(uint32_t now, bool m)	// something on the map isn't as it was. m: it moves, and is drawn again anyway
{
	static uint32_t photos, heard, heard_ms;
	nav_view_t v;
	if (photos_shown() && photo_serial() != photos && !m) {
		photos = photo_serial();
		ui_dirty();
	}
	if (dm_heard_serial() != heard && !m && now - heard_ms > 900u) {	// (a DM-32UV's stations)
		heard = dm_heard_serial();
		heard_ms = now;
		ui_dirty();
	}
	navigate_view(&v);
	if (v.serial != over_serial && !m && now - over_ms > 900u) {
		over_ok = false;
		ui_dirty();
	}
}

static void map_tick(scr_t *s)
{
	(void)s;
	uint32_t now = hw_ms(), dt = now - last_ms;
	static bool was;
	static uint32_t seen;
	last_ms = now;
	if (dt > 60)
		dt = 60;
	by_arrows(now, dt);
	if (mode == F_TAP && now - down_ms > 480u) {	// a finger held: that spot
		mode = F_HELD;
		hw_buzz(20);
		from_screen(down_x, down_y, &sel.lat, &sel.lon);
		sel.kind = SEL_SPOT;
		spot_name[0] = 0;
		ui_dirty();
	}
	if (zooming) {
		float k = 1.0f - expf(-(float)dt / 70.0f), left = zoom_to - zoom;
		if (fabsf(left) < 0.01f) {
			set_zoom(zoom_to);
			zooming = false;
		} else {
			set_zoom(zoom + left * k);
		}
		put_at(pin_x, pin_y, zoom_x, zoom_y);
		touched();
	}
	if (vx != 0 || vy != 0) {
		double n = world_px();
		cx -= vx * (float)dt / n;
		cy -= vy * (float)dt / n;
		clamp_view();
		float k = expf(-(float)dt / 280.0f);
		vx *= k;
		vy *= k;
		if (vx * vx + vy * vy < 0.0016f)
			vx = vy = 0;
		touched();
	}
	bool m = moving();
	if (was && !m)
		ui_dirty();		// at rest: once more, smoothly
	else if (!m && canvas && !drawn.ok && !tc_busy())
		ui_dirty();		// (that picture still waited for squares, and then none of them was needed any more: nothing says so)
	was = m;
	if (tc_serial() != seen) {
		seen = tc_serial();
		ui_dirty();
	}
	marks_tick(now, m);
	nav_view_t v;
	navigate_view(&v);
	float h;
	static float h_seen;
	if (!m && !v.moving && p4_heading(&h) && fabsf(h - h_seen) > 3.0f) {
		h_seen = h;
		ui_dirty();
	}
	p4_heading_want();
	if (v.fix && (llabs((int64_t)v.pos.lat - P4.lat) > 200000 || llabs((int64_t)v.pos.lon - P4.lon) > 200000)) {
		// some 2 km from where it was
		P4.lat = v.pos.lat;
		P4.lon = v.pos.lon;
		p4_save();
	}
}

static void map_show(scr_t *s)
{
	(void)s;
	web_make_room();		// (its squares take up to 12 MB)
	mode = F_NONE;
	fg[0].on = fg[1].on = false;
	down_arrows = 0;
	over_ok = false;
	last_ms = hw_ms();
	if (photos_shown())
		photo_look();
}

static bool map_back(scr_t *s)
{
	(void)s;
	if (sel.kind == SEL_NONE)
		return false;
	sel.kind = SEL_NONE;
	return true;
}

// ---- On the 3D page: what its s3_radio has of this (deep.c) ---------------------------------------------------------------
void map_over3d(bool still)
{
	nav_view_t v;
	here(&v);
	ui_body(&area.x, &area.y, &area.w, &area.h);
	fresh_over();
	refresh_pins();
	in3d = true;
	still3d = still;
	draw_target(&v);
	draw_photos();
	if (P4.map_show & MAPS_WAYPOINTS)
		draw_waypoints();
	if (P4.map_show & MAPS_STATIONS) {
		draw_heard();
		draw_stations();
	}
	in3d = false;
}
bool map_tapped3d(float x, float y)
{
	in3d = true;
	pick(x, y);
	in3d = false;
	return sel.kind != SEL_NONE;
}
int map_card3d(void)
{
	if (sel.kind == SEL_NONE || sel.kind == SEL_SPOT)	// (a spot has the page's own card, with how deep it is)
		return 0;
	in3d = true;
	const bool up = card_up();
	in3d = false;
	return up ? PANEL_H : 0;
}
void map_draw_card3d(bool close)
{
	nav_view_t v;
	if (close) {
		sel.kind = SEL_NONE;
		return;
	}
	here(&v);
	in3d = true;
	panel(&v);
	in3d = false;
}
int map_top3d(bool draw, int *wide)
{
	nav_view_t v;
	here(&v);
	ui_body(&area.x, &area.y, &area.w, &area.h);
	const bool guided = v.target.kind != NAV_TARGET_NONE;
	in3d = true;
	if (guided && draw)
		guide(&v);
	const int w = day_plate(edge_left() - 2, guided, draw);
	in3d = false;
	*wide = guided ? LCD_W - 24 - 96 : w;
	return (guided ? 112 : 0) + (w ? 96 : 0);
}
static const uint8_t switches[3] = { MAPS_STATIONS, MAPS_WAYPOINTS, MAPS_NO_PHOTOS };
int map_rows3d(mitem_t *it)
{
	it[0] = (mitem_t){ IC_STATIONS, "Stations heard", NULL, P4.map_show & MAPS_STATIONS ? MI_ON : 0 };
	it[1] = (mitem_t){ IC_PIN, "Waypoints", NULL, P4.map_show & MAPS_WAYPOINTS ? MI_ON : 0 };
	it[2] = (mitem_t){ IC_PHOTO, "Photos", NULL, photos_shown() ? MI_ON : 0 };
	return 3;
}
void map_row3d(int i)
{
	if (i >= 0 && i < 3)
		toggle(switches[i]);
}
// A name of the map's as a waypoint can have it: ten plain letters and figures, whole words of it as long as they fit. (Its long vowels are
// letters of the screen's own, 0x80 to 0x89)
static void short_name(char *to, const char *s)
{
	int n = 0;
	for (; *s && n < NAV_NAME_LEN; s++) {
		const uint8_t c = (uint8_t)*s;
		const char q = c >= 0x80 && c <= 0x89 ? "aeiouAEIOU"[c - 0x80] : (char)c;
		if ((q >= '0' && q <= '9') || (q >= 'A' && q <= 'Z') || (q >= 'a' && q <= 'z') || q == '-' || q == '.' || (q == ' ' && n))
			to[n++] = q;
	}
	if (*s && *s != ' ')			// (cut off in a word)
		for (int k = n - 1; k > 2; k--)
			if (to[k] == ' ') {
				n = k;
				break;
			}
	while (n && to[n - 1] == ' ')
		n--;
	to[n] = 0;
}
void map_place3d(int32_t lat, int32_t lon, const char *name, bool go)
{
	short_name(spot_name, name);
	sel.kind = SEL_SPOT;
	sel.lat = lat;
	sel.lon = lon;
	if (go)
		go_to();
	else
		map_tap(&scr_map, M_MARK, 0);
	sel.kind = SEL_NONE;
	over_ok = false;
}
static void tap3d(scr_t *s, int id, int arg)
{
	int32_t a[2] = { 0 }, b[2] = { 0 };
	if (id == M_NEARER) {
		deep_near(sel.lat, sel.lon);
	} else if (id == M_DAY) {
		day_ends(a, b);
		if (nday)
			deep_see(a, b);
	} else {
		map_tap(s, id, arg);
		if (id == M_GO)
			deep_follow();
	}
	ui_dirty();
}
// The keys while one of these has its card up: G goes there, Enter marks what can be done with it, Esc puts it away
static bool key3d(scr_t *s, const hw_key_t *k)
{
	const int c = k->key;
	const bool was = map_card3d() > 0, go = c == 'g' || c == 'G';
	if (was && !ui_marked() && !k->again) {
		if (go) {
			tap3d(s, M_GO, 0);
			return true;
		}
		if (c == K_ENTER) {
			ui_mark(IN3D + first_button(), 0);
			return true;
		}
	}
	if (was && c == KB_ESC) {
		ui_unmark();
		sel.kind = SEL_NONE;
		ui_dirty();
		return true;
	}
	const bool took = scr_sea3d.key(s, k);
	if (took && !was && map_card3d()) {		// (Enter or G found one in the middle)
		if (go)
			tap3d(s, M_GO, 0);
		else if (c == K_ENTER)
			ui_mark(IN3D + first_button(), 0);
	}
	return took;
}

// ---- The one or the other ------------------------------------------------------------------------------------------
static bool deep_up;				// the 3D page is in this one's place
static bool deep_ready(void) { return deep_state() == DEEP_ON; }
static void wait_draw(void)			// ... but isn't open yet, or can't be
{
	const int s = deep_state();
	ui_body(&area.x, &area.y, &area.w, &area.h);
	d_fill(area.x, area.y, area.w, area.h, th.bg);
	const int mid = MID_X, t = MID_Y - 90;
	d_icon(IC_WAVES, 64, mid - 32, t - 84, s == DEEP_FAILED ? th.dim : th_night ? th.fg : th.acc);
	d_text_c(&f34b, mid, t, "Sea floor in 3D", th.fg);
	d_wrap(&f28, area.x + 60, t + 58, area.w - 120, s == DEEP_FAILED ? deep_why() : "Opening it. This takes a few seconds.", th.dim, 5, true,
	       true);
	ui_icon_button(M_LAYERS, layer_x(0), layer_y(0), 82, IC_LAYERS, false);
}
static bool which(void)				// it has been changed for the other since the last time round
{
	if (deep_on() == deep_up)
		return false;
	deep_up = !deep_up;
	if (deep_up && deep_ready()) {
		deep_show();
		scr_sea3d.show(&scr_map);
	} else if (!deep_up) {
		map_show(&scr_map);
	}
	ui_dirty();
	return true;
}
static void any_ready(scr_t *s)
{
	if (deep_up && deep_ready())
		scr_sea3d.ready(s);
}
static void any_draw(scr_t *s)
{
	if (!deep_up)
		map_draw(s);
	else if (deep_ready())
		scr_sea3d.draw(s);
	else
		wait_draw();
}
static void any_tap(scr_t *s, int id, int arg)
{
	if (!deep_up)
		map_tap(s, id, arg);
	else if (deep_ready() && id >= IN3D && id <= IN3D + M_NEARER)
		tap3d(s, id - IN3D, arg);
	else if (deep_ready())
		scr_sea3d.tap(s, id, arg);
	else if (id == M_LAYERS)
		map_other();
}
static bool any_touch(scr_t *s, int f, int ev, int x, int y, uint32_t ms)
{
	return !deep_up ? map_touch(s, f, ev, x, y, ms) : deep_ready() && scr_sea3d.touch(s, f, ev, x, y, ms);
}
static void any_tick(scr_t *s)
{
	which();
	if (!deep_up) {
		map_tick(s);
		return;
	}
	p4_heading_want();		// (the motion sensor stays on: for the way you face, and for how the radio is held)
	deep_tick();
	const bool mark = to_deep.what == TO_MARK || to_deep.what == TO_DAY;
	if (!deep_ready()) {
		if (mark && deep_state() == DEEP_FAILED) {
			to_deep.what = TO_NOTHING;
			flat = true;
		}
		return;
	}
	if (to_deep.what != TO_NOTHING) {	// it goes there; if there is nothing of it, it stays where it was, or is at its first place
		int32_t a[2] = { 0 }, b[2] = { 0 };
		const int what = to_deep.what;
		to_deep.what = TO_NOTHING;
		if (what == TO_DAY) {
			day_ends(a, b);
			deep_see(a, b);
		} else if (!deep_go(to_deep.lat, to_deep.lon, to_deep.m, to_deep.follow)) {
			if (mark) {
				flat = true;
				return;
			}
			ui_toast("There's none of it where the map was");
		} else if (sel.kind == SEL_SPOT) {
			deep_spot_card(sel.lat, sel.lon, spot_name);
			sel.kind = SEL_NONE;
		}
	}
	scr_sea3d.tick(s);
	marks_tick(hw_ms(), sea3d_moving());
}
static void any_show(scr_t *s)
{
	if (which())
		return;
	if (!deep_up) {
		map_show(s);
	} else if (deep_ready()) {
		deep_show();
		scr_sea3d.show(s);
	}
}
static bool any_back(scr_t *s) { return (!deep_up || (deep_ready() && map_card3d())) && map_back(s); }
static bool any_key(scr_t *s, const hw_key_t *k)
{
	if (!k->down) {			// (both are told: it may have gone down on the other)
		map_key(s, k);
		scr_sea3d.key(s, k);
		return false;
	}
	return !deep_up ? map_key(s, k) : deep_ready() && key3d(s, k);
}

scr_t scr_map = { .title = "Map", .ready = any_ready, .draw = any_draw, .tap = any_tap, .touch = any_touch, .tick = any_tick,
		  .show = any_show, .back = any_back, .key = any_key, .flags = SCR_PLAIN | SCR_FULL | SCR_ARROWS };

static void look_at(int32_t lat, int32_t lon)	// (it is picked too: its card comes up)
{
	flat = deep_app();
	if (flat && (P4.map_show & MAPS_DEEP) && deep_covers(lat, lon)) {	// the 3D map is the one that was chosen, and it is on that
		flat = false;
		to_deep.what = TO_MARK;
		to_deep.follow = false;
		to_deep.lat = lat;
		to_deep.lon = lon;
		to_deep.m = 1.2f;
	}
	ll_to_world(lat, lon, &cx, &cy);
	follow = false;
	vx = vy = 0;
	zooming = false;
	if (zoom < 11)
		zoom = 13;
}

void scr_map_station(const char *call)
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
	P4.map_show |= MAPS_STATIONS;
	ui_go(&scr_map);
	look_at(lat, lon);
	sel.kind = SEL_STA;
	snprintf(sel.call, sizeof(sel.call), "%s", call);
}

void scr_map_heard(const char *call, int kind)
{
	nhm = dm_heard_marks(hm, DM_MARKS_MAX);
	const dm_mark_t *m = call ? heard_at(call, kind) : NULL;
	if (call ? !m : !nhm) {
		ui_toast(call ? "%s hasn't said where it is" : "None of them has said where it is", call);
		return;
	}
	P4.map_show |= MAPS_STATIONS;
	flat = deep_app();
	if (m) {
		const int32_t lat = m->lat, lon = m->lon;
		char c[sizeof(m->call)];
		memcpy(c, call == m->call ? m->call : call, strlen(call) + 1);
		ui_go(&scr_map);
		look_at(lat, lon);
		sel.kind = SEL_HEARD;
		sel.num = (uint16_t)kind;
		snprintf(sel.call, sizeof(sel.call), "%s", c);
		return;
	}
	double x0 = 2, x1 = -1, y0 = 2, y1 = -1;	// all of them, and you among them
	nav_view_t v;
	const bool me = here(&v);
	for (int i = -1; i < nhm; i++) {
		double x, y;
		if (i < 0 && !me)
			continue;
		ll_to_world(i < 0 ? v.pos.lat : hm[i].lat, i < 0 ? v.pos.lon : hm[i].lon, &x, &y);
		x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1;
		y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
	}
	ui_go(&scr_map);
	fit(x0, x1, y0, y1);
}

void scr_map_wpt(uint16_t number)
{
	nav_wpt_t w;
	app_lock();
	bool ok = navigate_wpt_find(number, &w);
	app_unlock();
	if (!ok)
		return;
	P4.map_show |= MAPS_WAYPOINTS;
	ui_go(&scr_map);
	look_at(w.lat, w.lon);
	sel.kind = SEL_WPT;
	sel.num = number;
}

void scr_map_photo(const photo_id_t *id)
{
	photo_t p;
	photo_id_t me = *id;
	if (!photo_get(photo_find(&me), &p) || !p.i.pos)
		return;
	P4.map_show &= (uint8_t)~MAPS_NO_PHOTOS;
	pins_ok = false;
	ui_go(&scr_map);
	look_at(p.i.lat, p.i.lon);
	sel.kind = SEL_PHOTO;
	sel.photo = me;
}

void scr_map_open(bool heard)
{
	if (heard)
		P4.map_show |= MAPS_STATIONS;
	ui_go(&scr_map);
}

// A place that is none of this radio's own (the DM-32UV's position, one of its waypoints): shown as a spot held on the
// map is, with its name, to go to or to mark
void scr_map_spot(int32_t lat, int32_t lon, const char *name)
{
	ui_go(&scr_map);
	look_at(lat, lon);
	sel.kind = SEL_SPOT;
	sel.lat = lat;
	sel.lon = lon;
	snprintf(spot_name, sizeof(spot_name), "%s", name ? name : "");
	spot_m = 0;
}
// ... that is only known to be within so many metres of there: a ring says so, and all of it is on the screen
void scr_map_within(int32_t lat, int32_t lon, float m, const char *name)
{
	scr_map_spot(lat, lon, name);
	spot_m = m;
	const float room = (float)(LCD_W < 600 ? LCD_W : 600), dot = fmaxf(m, 60) * 3.2f / room;
	set_zoom(log2f(156543.03f * cosf((float)lat * (float)(M_PI / 180.0 / 1e7)) / dot));
}

void scr_map_show_station(const char *call) { scr_map_station(call); }

// The next map that is on the card, for whoever asks without a sheet
bool map_toggle_layer(void)
{
	int was = layer_now();
	bool dark = was == TILES_SEA && tiles_dark();
	if (was == TILES_SEA && !dark && tiles_dark_has()) {	// the sea floor, then the same in its other colors
		show_dark(true);
		return true;
	}
	if (dark)
		show_dark(false);
	for (int k = 1; k < TILES_LAYERS; k++)
		if (tiles_has((was + k) % TILES_LAYERS)) {
			show_layer((was + k) % TILES_LAYERS);
			return true;
		}
	return dark;
}

const char *map_layer_name(void)
{
	static const char *const names[TILES_LAYERS] = { "Topo map", "Aerial photos", "Sea floor" };
	int l = layer_now();
	if (deep_on())
		return "Sea floor in 3D";
	return l == TILES_SEA && tiles_dark() ? "Sea floor, dark" : names[l];
}

bool map_ready(void) { return tiles_any() || tiles_has(TILES_WORLD); }
const char *map_info(void) { return tiles_layer_info(TILES_TOPO); }
const char *map_aerial_info(void) { return tiles_layer_info(TILES_AERIAL); }
const char *map_sea_info(void) { return tiles_layer_info(TILES_SEA); }
const char *map_world_info(void) { return tiles_layer_info(TILES_WORLD); }
#ifndef ESP_PLATFORM
int map_middle(int32_t *lat, int32_t *lon)	// for the tests: where the middle of the flat map is, and how close it is (hundredths of a zoom)
{
	world_to_ll(cx, cy, lat, lon);
	return (int)(zoom * 100.0f);
}
bool map_smooth(void) { return drawn.ok; }	// ... whether what the glass has is the picture at rest, not the quick one
int map_dots(int *legs)			// ... how many of the stations' earlier places are on it, and points of the course that is followed
{
	*legs = nroute;
	return ndots;
}
#endif
