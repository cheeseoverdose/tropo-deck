// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The map on the T-Display P4: LINZ's topo maps, the aerial photos or the sea floor off the card (docs/maps.md), moved
// with a finger, zoomed with two, with everything the radio knows on top of it: the track, the waypoints, the way to
// the target, the stations heard, and you. A tap on a station or a waypoint says what it is and what can be done with
// it; a finger held on the map does the same for that spot. While it moves it is drawn quickly, and when it comes to
// rest once more, smoothly.
#include "p4app.h"
#include "tcache.h"
#include "../tiles.h"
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
#define MAP_Y UI_STATUS
#define MAP_H (LCD_H - UI_STATUS - UI_TABS)
#define ZMIN 5.0f
#define ZMAX 18.0f
#define ZSTART 15.0f		// one map pixel to one of the screen's: close to the paper map's 1:50,000 at this pitch
#define SLOP 14
#define TAP_R 44		// a tap this near a mark is on it

static const uint16_t PALE_SEA = RGB(206, 228, 242), PALE_LAND = RGB(238, 236, 226), AERIAL_SEA = RGB(36, 60, 84);

// What a square is filled with where there is no tile, or none yet: under the dark sea floor its own sea and land, or
// every tile on its way was a pale square first
static uint16_t sea_fill(void)
{
	const uint16_t *other = tiles_dark_names();
	return other ? other[DARK_SEA] : PALE_SEA;
}

static uint16_t land_fill(void)
{
	const uint16_t *other = tiles_dark_names();
	return other ? other[DARK_PAPER] : PALE_LAND;
}
static const uint16_t C_TRACK = RGB(200, 30, 140), C_WPT = RGB(20, 40, 160), C_STA = RGB(214, 104, 0),
	C_ME = RGB(224, 26, 26), C_PHOTO = RGB(112, 48, 160);

// ---- The view -----------------------------------------------------------------------------------------------------
static double cx = -1, cy;		// the middle, as a part of the whole world: 0 .. 1 each way (Web Mercator)
static float zoom = ZSTART;
static bool follow = true;		// it stays on you
static int32_t clat, clon;		// the middle, 1e-7 degree
static bool layer_loaded;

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

static void to_screen(int32_t lat, int32_t lon, float *x, float *y)
{
	float d = (float)(lat - clat);
	int64_t e = (int64_t)lon - clon;	// the short way round: the Chathams are across the date line
	e = e > 1800000000 ? e - 3600000000 : e < -1800000000 ? e + 3600000000 : e;
	*x = LCD_W / 2 + (float)e * kx;
	if (fabsf(d) < 3e7f) {
		*y = MAP_Y + MAP_H / 2 - d * (k1 + d * (k2 + d * k3));
	} else {
		float la = (float)lat * (float)(M_PI / 180.0 / 1e7);
		la = la > 1.484f ? 1.484f : la < -1.484f ? -1.484f : la;	// 85 degrees: the map ends there
		*y = MAP_Y + MAP_H / 2 - kr * (asinhf(tanf(la)) - kc);
	}
}

static void from_screen(float x, float y, int32_t *lat, int32_t *lon)
{
	double n = world_px();
	world_to_ll(cx + (x - LCD_W / 2) / n, cy + (y - (MAP_Y + MAP_H / 2)) / n, lat, lon);
}

static float m_per_px(void) { return (float)(156543.03 * cos(clat / 1e7 * M_PI / 180.0) / pow(2.0, zoom)); }

static void clamp_view(void)
{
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

// ---- Tiles --------------------------------------------------------------------------------------------------------
static uint16_t *canvas;		// the map as last drawn at rest, without what goes over it
static struct { double x, y; float z; int layer; uint32_t serial; bool ok; } drawn;

static inline uint32_t wide(uint16_t c) { return (c | (uint32_t)c << 16) & 0x07E0F81Fu; }

// The square part x part of tile t at (ox, oy) onto the box x0, y0 to x1, y1 of dst (LCD_W x MAP_H)
static void blit(uint16_t *dst, const uint16_t *t, int ox, int oy, int part, int x0, int y0, int x1, int y1, bool fine)
{
	if (x1 <= x0 || y1 <= y0)
		return;
	int32_t sx = (int32_t)(((int64_t)part << 16) / (x1 - x0)), sy = (int32_t)(((int64_t)part << 16) / (y1 - y0));
	int ax = x0 < 0 ? 0 : x0, bx = x1 > LCD_W ? LCD_W : x1, ay = y0 < 0 ? 0 : y0, by = y1 > MAP_H ? MAP_H : y1;
	int n = bx - ax;
	if (n <= 0)
		return;
	if (!fine || (sx == 65536 && sy == 65536)) {
		int32_t u0 = (ox << 16) + (ax - x0) * sx + sx / 2;
		for (int y = ay; y < by; y++) {
			const uint16_t *row = t + (oy + (int)(((int64_t)(y - y0) * sy + sy / 2) >> 16)) * 256;
			uint16_t *d = dst + y * LCD_W + ax;
			int32_t u = u0;
			int i = 0;
			for (; i + 4 <= n; i += 4, u += 4 * sx) {
				d[i] = row[u >> 16];
				d[i + 1] = row[(u + sx) >> 16];
				d[i + 2] = row[(u + 2 * sx) >> 16];
				d[i + 3] = row[(u + 3 * sx) >> 16];
			}
			for (; i < n; i++, u += sx)
				d[i] = row[u >> 16];
		}
		return;
	}
	// smoothly: each row of the tile stretched along once and kept, and the rows of the screen mixed from two of them
	static uint32_t line[2][LCD_W];
	int have[2] = { -1, -1 };
	int xmin = ox << 16, xmax = ((ox + part) << 16) - 1, ymax = oy + part - 1;
	for (int y = ay; y < by; y++) {
		int32_t v = (oy << 16) + (int32_t)((int64_t)(y - y0) * sy) + sy / 2 - 32768;
		if (v < oy << 16)
			v = oy << 16;
		int r0 = v >> 16, r1 = r0 < ymax ? r0 + 1 : ymax;
		uint32_t wv = (uint32_t)(v >> 11) & 31u;
		for (int k = 0; k < 2; k++) {
			int r = k ? r1 : r0, slot = r & 1;
			if (have[slot] == r)
				continue;
			have[slot] = r;
			const uint16_t *row = t + r * 256;
			int32_t u = xmin + (ax - x0) * sx + sx / 2 - 32768;
			uint32_t *l = line[slot];
			for (int i = 0; i < n; i++, u += sx) {
				int32_t w = u < xmin ? xmin : u;
				uint32_t a = wide(row[w >> 16]), b = wide(row[w + 65536 > xmax ? w >> 16 : (w >> 16) + 1]);
				l[i] = (a + ((b - a) * ((uint32_t)(w >> 11) & 31u) >> 5)) & 0x07E0F81Fu;
			}
		}
		const uint32_t *a = line[r0 & 1], *b = line[r1 & 1];
		uint16_t *d = dst + y * LCD_W + ax;
		for (int i = 0; i < n; i++) {
			uint32_t c = (a[i] + ((b[i] - a[i]) * wv >> 5)) & 0x07E0F81Fu;
			d[i] = (uint16_t)(c | c >> 16);
		}
	}
}

static void fill(uint16_t *dst, int x0, int y0, int x1, int y1, uint16_t c)
{
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > LCD_W)
		x1 = LCD_W;
	if (y1 > MAP_H)
		y1 = MAP_H;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			dst[y * LCD_W + x] = c;
}

// One square of the map from a layer: its own tile, a part of a closer one than the pack goes, or for now, while it
// is read, a part of one that is here already. TC_EMPTY: the layer has nothing there, and nothing was drawn
// back: from that many zooms further out at the least
static int square(uint16_t *dst, int layer, int z, uint32_t tx, uint32_t ty, int x0, int y0, int x1, int y1,
		  uint32_t far, bool fine, int back)
{
	if (!tiles_has(layer) || z - back < tiles_layer_zmin(layer))
		return TC_EMPTY;
	int k = z > tiles_layer_zmax(layer) ? z - tiles_layer_zmax(layer) : 0, st;
	if (k < back)
		k = back;
	if (k > 5)
		return TC_EMPTY;
	const uint16_t *t = tc_get(layer, (uint8_t)(z - k), tx >> k, ty >> k, far, &st);
	if (!t && st == TC_LOADING)
		for (int j = k + 1; j <= k + 4 && z - j >= tiles_layer_zmin(layer) && !t; j++) {
			t = tc_peek(layer, (uint8_t)(z - j), tx >> j, ty >> j);
			if (t)
				k = j;
		}
	if (t) {
		int part = 256 >> k;
		blit(dst, t, (int)(tx & ((1u << k) - 1)) * part, (int)(ty & ((1u << k) - 1)) * part, part, x0, y0, x1, y1, fine);
	} else if (st == TC_LOADING) {
		fill(dst, x0, y0, x1, y1, layer == TILES_AERIAL ? RGB(92, 104, 92) : land_fill());
	}
	return st;
}

#define SEA_DETAIL_Z 17	// a metre a pixel (tools/mappack/sea.py)

static void draw_tiles(uint16_t *dst, bool fine)
{
	tc_frame();
	int layer = tiles_layer();
	if (!tiles_has(layer)) {
		fill(dst, 0, 0, LCD_W, MAP_H, PALE_LAND);
		return;
	}
	// The topo map is under the photos and under the sea floor: where they have no tile, it shows
	bool aerial = layer == TILES_AERIAL, topo = layer != TILES_TOPO && tiles_has(TILES_TOPO);
	int zlo = tiles_layer_zmin(layer), zhi = tiles_layer_zmax(layer);
	if (topo && tiles_layer_zmin(TILES_TOPO) < zlo)
		zlo = tiles_layer_zmin(TILES_TOPO);
	if (topo && tiles_layer_zmax(TILES_TOPO) > zhi)
		zhi = tiles_layer_zmax(TILES_TOPO);
	int z = (int)floorf(zoom + 0.5f);	// the nearest whole zoom: tiles from 0.71 to 1.41 times their size
	if (z > zhi)
		z = zhi;
	if (z < zlo)
		z = zlo;
	double n = ldexp(1.0, z), size = world_px() / n;
	double wx = cx * n - LCD_W / 2 / size, wy = cy * n - MAP_H / 2 / size;	// the top left corner, in tiles
	if (size < 60) {		// zoomed out past everything the packs have
		fill(dst, 0, 0, LCD_W, MAP_H, land_fill());
		return;
	}
	int64_t tx0 = (int64_t)floor(wx), ty0 = (int64_t)floor(wy);
	for (int64_t ty = ty0; (ty - wy) * size < MAP_H; ty++) {
		int y0 = (int)lround((ty - wy) * size), y1 = (int)lround((ty + 1 - wy) * size);
		for (int64_t tx = tx0; (tx - wx) * size < LCD_W; tx++) {
			int x0 = (int)lround((tx - wx) * size), x1 = (int)lround((tx + 1 - wx) * size);
			if (tx < 0 || ty < 0 || tx >= (int64_t)n || ty >= (int64_t)n) {
				fill(dst, x0, y0, x1, y1, sea_fill());
				continue;
			}
			int dx = (x0 + x1) / 2 - LCD_W / 2, dy = (y0 + y1) / 2 - MAP_H / 2;
			uint32_t far = (uint32_t)(dx * dx + dy * dy);
			int st = square(dst, layer, z, (uint32_t)tx, (uint32_t)ty, x0, y0, x1, y1, far, fine, 0);
			// The sea floor has tiles from SEA_DETAIL_Z in only where a survey is that fine: elsewhere the zoom
			// before it, magnified
			for (int back = 1; st == TC_EMPTY && layer == TILES_SEA && back <= z - SEA_DETAIL_Z + 1; back++)
				st = square(dst, layer, z, (uint32_t)tx, (uint32_t)ty, x0, y0, x1, y1, far, fine, back);
			if (st == TC_EMPTY && topo)
				st = square(dst, TILES_TOPO, z, (uint32_t)tx, (uint32_t)ty, x0, y0, x1, y1, far, fine, 0);
			if (st == TC_EMPTY)
				fill(dst, x0, y0, x1, y1, aerial ? AERIAL_SEA : sea_fill());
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
		navigate_aprs_each(app_time(), NAV_APRS_SHOW_S, take_dot, NULL);
	app_unlock();
	over_serial = serial;
	over_ms = hw_ms();
	over_ok = true;
}

static bool photos_shown(void) { return !(P4.map_show & MAPS_NO_PHOTOS); }
static void refresh_pins(void)
{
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
enum { SEL_NONE, SEL_STA, SEL_WPT, SEL_SPOT, SEL_PHOTO };
static struct { uint8_t kind; char call[TL_CALL_LEN]; uint16_t num; int32_t lat, lon; photo_id_t photo; } sel;

static bool on_map(float x, float y, float m)
{
	return x > -m && x < LCD_W + m && y > MAP_Y - m && y < MAP_Y + MAP_H + m;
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

// up: how much of the map the card at the bottom covers; guided: the way to go is along the top
static void draw_names(int up, bool guided)
{
	static EXT_BSS nput_t put[NAMES_SHOWN];
	const uint16_t *other = tiles_dark_names();	// on the dark sea floor: light letters, dark round them
	const uint16_t white = other ? other[DARK_HALO] : RGB(255, 255, 255), black = other ? other[DARK_INK] : RGB(0, 0, 0);
	const uint16_t water = other ? other[DARK_WATER] : RGB(0, 56, 150), shut = other ? other[DARK_CLOSED] : RGB(190, 16, 16);
	int bottom = MAP_Y + MAP_H - up;
	const nbox_t taken[] = { { LCD_W - 100, MAP_Y, LCD_W, MAP_Y + 100 }, { LCD_W - 100, bottom - 292, LCD_W, bottom },
				 { 0, bottom - 134, 340, bottom }, { 0, MAP_Y, guided ? LCD_W : 0, guided ? MAP_Y + 112 : MAP_Y } };
	const nview_t v = { .zoom = names_zoom(), .fine = true, .view = { 0, MAP_Y, LCD_W, bottom }, .taken = taken,
			    .ntaken = sizeof(taken) / sizeof(taken[0]), .at = name_at, .size = name_size, .gap = 12 };
	int n = names_place(&v, put);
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
			if ((x > -20 || px > -20) && (x < LCD_W + 20 || px < LCD_W + 20) && (y > MAP_Y - 20 || py > MAP_Y - 20) &&
			    (y < LCD_H || py < LCD_H)) {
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

static void draw_waypoints(void)
{
	int shown = 0;
	for (int i = 0; i < nwpt; i++) {
		float x, y;
		to_screen(wpts[i].lat, wpts[i].lon, &x, &y);
		shown += on_map(x, y, 0);
	}
	bool names = shown <= 30 || zoom >= 13.5f;	// a country full of names hides the country
	for (int i = 0; i < nwpt; i++) {
		float x, y;
		to_screen(wpts[i].lat, wpts[i].lon, &x, &y);
		if (!on_map(x, y, 90))
			continue;
		bool on = sel.kind == SEL_WPT && sel.num == wpts[i].num;
		int r = on ? 13 : 9;
		d_round((int)x - r - 3, (int)y - r - 3, 2 * r + 6, 2 * r + 6, 6, RGB(255, 255, 255));
		d_round((int)x - r, (int)y - r, 2 * r, 2 * r, 4, C_WPT);
		if (names || on)
			d_plate(&f24, (int)x + r + 7, (int)y, wpts[i].name, on ? RGB(255, 255, 255) : RGB(20, 20, 20), on ? C_WPT :
				RGB(255, 255, 238));
	}
}

static void draw_stations(void)
{
	for (int i = 0; i < ndots; i++) {	// where they have been
		float x, y;
		to_screen(dots[i].lat, dots[i].lon, &x, &y);
		if (on_map(x, y, 8))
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
		if (!on_map(x, y, 160))
			continue;
		bool on = sel.kind == SEL_STA && tl_call_equal(st[i].call, sel.call);
		d_disc(x, y, on ? 19 : 14, RGB(255, 255, 255));
		d_disc(x, y, on ? 16 : 11, C_STA);
		d_plate(&f24, (int)x + (on ? 22 : 17), (int)y, st[i].call, on ? RGB(255, 255, 255) : RGB(20, 20, 20), on ? C_STA :
			RGB(255, 238, 206));
	}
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
	int at[2] = { (int)x - PIN_W / 2, (int)y - PIN_UP - PIN_H - 3 }, b = on ? 6 : 3;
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
		if (on || !on_map(x, y, 80))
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
	for (int i = 0; i + 1 < nroute; i++) {
		to_screen(route[i].lat, route[i].lon, &x0, &y0);
		to_screen(route[i + 1].lat, route[i + 1].lon, &x1, &y1);
		d_line(x0, y0, x1, y1, 4, d_mix(C_WPT, RGB(255, 255, 255), 10));
	}
	to_screen(v->target.lat, v->target.lon, &x1, &y1);
	if (v->fix) {
		to_screen(v->pos.lat, v->pos.lon, &x0, &y0);
		d_dash(x0, y0, x1, y1, 5, 16, 12, C_WPT);
	}
	if (on_map(x1, y1, 30)) {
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

static void draw_scale(int x, int y)
{
	static const uint32_t steps[] = { 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000, 200000 };
	float mpp = m_per_px();
	uint32_t m = steps[0];
	for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
		if ((float)steps[i] / mpp <= 190)
			m = steps[i];
	int w = (int)((float)m / mpp);
	char b[16];
	fmt_dist(b, sizeof(b), m);
	int tw = d_textw(&f24, b);
	d_round_tint(x, y - 30, w + tw + 30, 38, 8, RGB(255, 255, 255), 25);
	d_fill(x + 10, y - 9, w, 4, 0);
	d_fill(x + 10, y - 18, 4, 13, 0);
	d_fill(x + 10 + w - 4, y - 18, 4, 13, 0);
	d_text(&f24, x + w + 20, y - 27, b, 0);
}

static void draw_credit(int x, int y)
{
	const char *s = "LINZ CC BY 4.0";
	uint16_t c = RGB(40, 40, 40), plate = RGB(255, 255, 255);
	if (!tiles_has(tiles_layer()))
		return;
	if (tiles_layer() == TILES_AERIAL)
		s = "Sourced from LINZ. CC BY 4.0";
	if (tiles_layer() == TILES_SEA) {	// whose depths they are; and a chart it is not
		s = "LINZ, DOC CC BY 4.0; NIWA";
		d_plate(&f24, x, y - 44, "Not for navigation", RGB(255, 255, 255), RGB(170, 30, 30));
	}
	d_plate(&f24, x, y - 10, s, c, plate);
}

// ---- The card at the bottom: what is picked, or the middle when the map has been moved ----------------------------
enum { M_LAYERS = 1, M_IN, M_OUT, M_ME, M_GUIDE, M_CLOSE, M_MSG, M_GO, M_MORE, M_MARK, M_PANEL, M_OPEN, M_SEND };
#define PANEL_H 206

// Is there anything to say in it? (What was picked may have gone meanwhile)
static bool card_up(const nav_view_t *v)
{
	(void)v;
	bool there = false;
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
	} else {
		there = sel.kind == SEL_SPOT;
	}
	if (!there)
		sel.kind = SEL_NONE;
	return there || !follow;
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
		lab[n] = "More"; ids[n++] = M_MORE;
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
			from_screen(LCD_W / 2, MAP_Y + MAP_H / 2, &lat, &lon);
			sel.lat = lat;
			sel.lon = lon;
		}
		fmt_away(name, sizeof(name), v, lat, lon);
		if (!name[0])
			snprintf(name, sizeof(name), "%s", sel.kind == SEL_SPOT ? "This spot" : "The middle");
		fmt_grid(line, sizeof(line), lat, lon);
		fmt_latlon(more, sizeof(more), lat, lon);
		lab[n] = "Go here"; ids[n++] = M_GO;
		lab[n] = "Mark it"; ids[n++] = M_MARK;
	}
	int x = 12, w = LCD_W - 24, y = MAP_Y + MAP_H - PANEL_H - 12;
	d_round_tint(x - 2, y - 2, w + 4, PANEL_H + 6, 26, 0, 8);
	d_round(x, y, w, PANEL_H, 24, th.card);
	ui_zone(M_PANEL, 0, x, y, w, PANEL_H, 0);
	d_disc(x + 34, y + 36, 11, color);
	d_text_fit(&f34b, x + 58, y + 14, w - 130, name, th.fg);
	d_icon(IC_CLOSE, 48, x + w - 64, y + 12, th.dim);
	ui_zone(M_CLOSE, 0, x + w - 84, y, 84, 76, 0);
	d_text_fit(&f24, x + 24, y + 60, w - 48, line, th.fg);
	d_text_fit(&f24, x + 24, y + 90, w - 48, more, th.dim);
	int bw = (w - 32 - 12 * (n - 1)) / n;
	for (int i = 0; i < n; i++)
		ui_button(ids[i], 0, x + 16 + i * (bw + 12), y + 130, bw, 64, IC_NONE, lab[i], i == 0 ? B_MAIN : B_PLAIN, false);
}

// Going somewhere: how far, which way and how long, along the top
static bool guide(const nav_view_t *v)
{
	if (v->target.kind == NAV_TARGET_NONE)
		return false;
	int x = 12, y = MAP_Y + 12, w = LCD_W - 24 - 96, h = 92;
	d_round_tint(x - 2, y - 2, w + 4, h + 6, 24, 0, 8);
	d_round(x, y, w, h, 22, ui_down(M_GUIDE, 0) ? th.press : th.card);
	ui_zone(M_GUIDE, 0, x, y, w, h, 0);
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
	arrow((float)x + 46, (float)y + 46, 34, (float)brg - (rel ? head : 0), th_night ? th.fg : C_WPT);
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
	zoom = z < ZMIN ? ZMIN : z > ZMAX ? ZMAX : z;
}

static void world_at(float x, float y, double *wx, double *wy)
{
	double n = world_px();
	*wx = cx + (x - LCD_W / 2) / n;
	*wy = cy + (y - (MAP_Y + MAP_H / 2)) / n;
}

static void put_at(double wx, double wy, float x, float y)	// that spot of the world goes to (x, y)
{
	double n = world_px();
	cx = wx - (x - LCD_W / 2) / n;
	cy = wy - (y - (MAP_Y + MAP_H / 2)) / n;
	clamp_view();
}

static void zoom_by(float dz, float x, float y)
{
	if (!zooming)
		zoom_to = zoom;
	zoom_to = floorf((zoom_to + dz) * 2.0f + 0.5f) / 2.0f;
	zoom_to = zoom_to < ZMIN ? ZMIN : zoom_to > ZMAX ? ZMAX : zoom_to;
	if (follow) {			// about you, wherever the finger was
		x = LCD_W / 2;
		y = MAP_Y + MAP_H / 2;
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
		if (photo < 0 && fabsf(px - x) < PIN_W / 2 + 6 && y < py + 6 && y > py - PIN_UP - PIN_H - 10)
			photo = i;
	}
	if (P4.map_show & MAPS_WAYPOINTS)
		for (int i = 0; i < nwpt; i++) {
			float px, py;
			to_screen(wpts[i].lat, wpts[i].lon, &px, &py);
			float d = (px - x) * (px - x) + (py - y) * (py - y);
			if (d < best) {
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
			if (d < best) {
				best = d;
				kind = SEL_STA;
				snprintf(call, sizeof(call), "%s", s->call);
			}
		}
		app_unlock();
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
		if (iy < MAP_Y || iy >= MAP_Y + MAP_H)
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
			zoom_by(-1, LCD_W / 2, MAP_Y + MAP_H / 2);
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

// ---- The screen ---------------------------------------------------------------------------------------------------
static const char *const names[TILES_LAYERS] = { "Topo map", "Aerial photos", "Sea floor" };

static void layer_load(void)
{
	uint8_t l;
	layer_loaded = true;
	if (hw_kv_get("maplayer", &l, 1))
		tiles_use(l);
	if (hw_kv_get("mapdark", &l, 1) && tiles_set_dark(l == 1))
		tc_again();
}

static void show_layer(int l)
{
	bool dark = tiles_dark();
	if (!tiles_use(l))
		return;
	if (dark)
		tc_again();	// under the dark sea floor the topo map's tiles are dark too: by itself it has its own colours
	uint8_t b = (uint8_t)l;
	hw_kv_set("maplayer", &b, 1);
	drawn.ok = false;
	ui_dirty();
}

// The sea floor in its other colours (maps/sea/colours.txt), or in its own
static void show_dark(bool on)
{
	if (on == tiles_dark() || !tiles_set_dark(on))
		return;
	uint8_t b = on;
	hw_kv_set("mapdark", &b, 1);
	tc_again();
	drawn.ok = false;
	ui_dirty();
}

static int dark_row;	// 1 while the menu has the sea floor's other colours in it

static void layers_done(int i, void *c)
{
	(void)c;
	if (i < TILES_LAYERS) {
		if (i == TILES_SEA)
			show_dark(false);
		show_layer(i);
		return;
	}
	if (dark_row && i == TILES_LAYERS) {
		show_layer(TILES_SEA);
		show_dark(true);
		return;
	}
	i -= dark_row;
	P4.map_show ^= i == 3 ? MAPS_STATIONS : i == 4 ? MAPS_WAYPOINTS : i == 5 ? MAPS_TRACK : MAPS_NO_PHOTOS;
	p4_save();
	over_ok = pins_ok = false;
	if (photos_shown())
		photo_look();
	ui_dirty();
}

void map_layers_menu(void)
{
	mitem_t it[TILES_LAYERS + 5];
	if (!layer_loaded)
		layer_load();
	static const uint8_t ic[TILES_LAYERS] = { IC_MOUNTAIN, IC_SATELLITE, IC_ANCHOR };
	bool dark = tiles_layer() == TILES_SEA && tiles_dark();
	for (int i = 0; i < TILES_LAYERS; i++)
		it[i] = (mitem_t){ ic[i], names[i], tiles_layer_info(i), (uint8_t)(!tiles_has(i) ? MI_OFF :
			tiles_layer() == i && !dark ? MI_ON : 0) };
	int n = TILES_LAYERS;
	dark_row = tiles_dark_has();
	if (dark_row)	// the same map with black water and bright lines
		it[n++] = (mitem_t){ IC_ANCHOR, "Sea floor, dark", "Black water, bright lines", dark ? MI_ON : 0 };
	it[n++] = (mitem_t){ IC_STATIONS, "Stations heard", NULL, P4.map_show & MAPS_STATIONS ? MI_ON : 0 };
	it[n++] = (mitem_t){ IC_PIN, "Waypoints", NULL, P4.map_show & MAPS_WAYPOINTS ? MI_ON : 0 };
	it[n++] = (mitem_t){ IC_ROUTE, "Track", NULL, P4.map_show & MAPS_TRACK ? MI_ON : 0 };
	it[n++] = (mitem_t){ IC_PHOTO, "Photos", NULL, photos_shown() ? MI_ON : 0 };
	ui_menu("What the map shows", NULL, it, n, layers_done, NULL);
}

static void map_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	bool fix = here(&v);
	if (cx < 0)
		center_me();
	if (follow && fix)
		ll_to_world(v.pos.lat, v.pos.lon, &cx, &cy);
	prep();
	if (!canvas) {
#ifdef ESP_PLATFORM
		canvas = heap_caps_aligned_alloc(128, LCD_W * MAP_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
#else
		canvas = malloc(LCD_W * MAP_H * sizeof(uint16_t));
#endif
	}
	uint16_t *fb = hw_fb() + MAP_Y * LCD_W;
	if (moving() || tc_busy() || !canvas) {		// (tiles still coming: smoothly once the last of them is here)
		draw_tiles(fb, false);
		drawn.ok = false;
	} else {
		uint32_t ser = tc_serial();
		if (!drawn.ok || drawn.x != cx || drawn.y != cy || drawn.z != zoom || drawn.layer != tiles_layer() ||
		    drawn.serial != ser) {
			draw_tiles(canvas, true);
			drawn.x = cx;
			drawn.y = cy;
			drawn.z = zoom;
			drawn.layer = tiles_layer();
			drawn.serial = ser;
			drawn.ok = true;
		}
		memcpy(fb, canvas, LCD_W * MAP_H * sizeof(uint16_t));
	}
	if (!over_ok)
		refresh_over(v.serial);
	int up = card_up(&v) ? PANEL_H + 26 : 0;
	if (tiles_layer() == TILES_SEA && tiles_has(TILES_SEA))
		draw_names(up, v.target.kind != NAV_TARGET_NONE);
	draw_track();
	draw_target(&v);
	if (!pins_ok || pins_serial != photo_serial())
		refresh_pins();
	draw_photos();
	if (P4.map_show & MAPS_WAYPOINTS)
		draw_waypoints();
	if (P4.map_show & MAPS_STATIONS)
		draw_stations();
	draw_me(&v);
	if (sel.kind == SEL_SPOT) {
		float x, y;
		to_screen(sel.lat, sel.lon, &x, &y);
		d_disc(x, y, 15, RGB(255, 255, 255));
		d_disc(x, y, 11, C_WPT);
	} else if (!follow && sel.kind == SEL_NONE) {	// moved: a cross marks the middle
		float x = LCD_W / 2, y = MAP_Y + MAP_H / 2;
		for (int k = 0; k < 2; k++) {
			uint16_t c = k ? RGB(20, 20, 20) : RGB(255, 255, 255);
			float w = k ? 3 : 7, a = k ? 26 : 28, b = k ? 8 : 6;
			d_line(x - a, y, x - b, y, w, c);
			d_line(x + b, y, x + a, y, w, c);
			d_line(x, y - a, x, y - b, w, c);
			d_line(x, y + b, x, y + a, w, c);
		}
	}
	int bottom = MAP_Y + MAP_H - 14;
	draw_credit(14, bottom - up - 6);
	draw_scale(14, bottom - up - (tiles_layer() == TILES_SEA ? 84 : 48));
	if (th_night)			// the maps are drawn for daylight: in shades of red for the night, and all that is on them
		d_redden(0, MAP_Y, LCD_W, MAP_H, tiles_layer() != TILES_AERIAL || !tiles_has(TILES_AERIAL));
	bool guided = guide(&v);
	if (up)
		panel(&v);
	bottom -= up;
	ui_icon_button(M_LAYERS, LCD_W - 96, MAP_Y + 14, 82, IC_LAYERS, false);
	ui_icon_button(M_ME, LCD_W - 96, bottom - 82, 82, IC_LOCATE, follow && fix);
	ui_icon_button(M_OUT, LCD_W - 96, bottom - 82 * 2 - 14, 82, IC_MINUS, false);
	ui_icon_button(M_IN, LCD_W - 96, bottom - 82 * 3 - 28, 82, IC_PLUS, false);
	if (!tiles_any())
		d_plate(&f24, 14, MAP_Y + (guided ? 128 : 34), hw_sd_ok() ? "No map pack on the card" : "No microSD card: no map",
			th.fg, th.card);
	else if (!fix && !guided)
		d_plate(&f24, 14, MAP_Y + 34, "Waiting for a GPS fix", th.fg, th.card);
}

static void go_to(void)
{
	char name[NAV_NAME_LEN + 1] = "MAP";
	if (sel.kind == SEL_PHOTO)
		snprintf(name, sizeof(name), "PHOTO");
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

static void map_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	float mx = LCD_W / 2, my = MAP_Y + MAP_H / 2;
	switch (id) {
	case M_LAYERS: map_layers_menu(); break;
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
	case M_MSG: scr_compose(sel.call); break;
	case M_OPEN: scr_photo_open(&sel.photo); break;
	case M_SEND: scr_photo_send(&sel.photo, NULL); break;
	case M_GO: go_to(); break;
	case M_MORE:
		if (sel.kind == SEL_WPT)
			scr_wpt_open(sel.num);
		else
			scr_station_open(sel.call);
		break;
	case M_MARK: {
		char name[NAV_NAME_LEN + 1] = "";
		app_lock();
		uint16_t n = navigate_mark_at(sel.lat, sel.lon, name);
		app_unlock();
		if (n) {
			ui_toast("Waypoint %03u marked", n);
			sel.kind = SEL_NONE;
			over_ok = false;
		} else {
			ui_toast("Couldn't mark it");
		}
		break;
	}
	default: break;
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
	if (mode == F_TAP && now - down_ms > 480u) {	// a finger held: that spot
		mode = F_HELD;
		hw_buzz(20);
		from_screen(down_x, down_y, &sel.lat, &sel.lon);
		sel.kind = SEL_SPOT;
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
	was = m;
	if (tc_serial() != seen) {
		seen = tc_serial();
		ui_dirty();
	}
	static uint32_t photos;
	if (photos_shown() && photo_serial() != photos && !m) {
		photos = photo_serial();
		ui_dirty();
	}
	nav_view_t v;
	navigate_view(&v);
	if (v.serial != over_serial && !m && now - over_ms > 900u) {
		over_ok = false;
		ui_dirty();
	}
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
	if (!layer_loaded)
		layer_load();
	mode = F_NONE;
	fg[0].on = fg[1].on = false;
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

scr_t scr_map = { .title = "Map", .draw = map_draw, .tap = map_tap, .touch = map_touch, .tick = map_tick,
		 .show = map_show,
		  .back = map_back, .flags = SCR_PLAIN | SCR_FULL };

static void look_at(int32_t lat, int32_t lon)
{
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
	ui_tab(TAB_MAP);
	look_at(lat, lon);
	sel.kind = SEL_STA;
	snprintf(sel.call, sizeof(sel.call), "%s", call);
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
	ui_tab(TAB_MAP);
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
	ui_tab(TAB_MAP);
	look_at(p.i.lat, p.i.lon);
	sel.kind = SEL_PHOTO;
	sel.photo = me;
}

void scr_map_open(bool heard)
{
	if (heard)
		P4.map_show |= MAPS_STATIONS;
	ui_tab(TAB_MAP);
}

void scr_map_show_station(const char *call) { scr_map_station(call); }

// The next pack on the card, for whoever asks without a sheet
bool map_toggle_layer(void)
{
	if (!layer_loaded)
		layer_load();
	int was = tiles_layer();
	if (was == TILES_SEA && !tiles_dark() && tiles_dark_has()) {	// the sea floor, then the same in its other colours
		show_dark(true);
		return true;
	}
	bool dark = was == TILES_SEA && tiles_dark();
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
	if (!layer_loaded)
		layer_load();
	return tiles_layer() == TILES_SEA && tiles_dark() ? "Sea floor, dark" : names[tiles_layer()];
}

bool map_ready(void) { return tiles_any(); }
const char *map_info(void) { return tiles_layer_info(TILES_TOPO); }
const char *map_aerial_info(void) { return tiles_layer_info(TILES_AERIAL); }
const char *map_sea_info(void) { return tiles_layer_info(TILES_SEA); }
