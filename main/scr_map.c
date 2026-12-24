// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The map: LINZ Topo50 (zoomed in) and Topo250 (zoomed out) tiles from the card, or the aerial photos, or the sea
// floor (depth contours, spot depths and names on the water of a bare map: no contour lines or bush on its land), with
// the track, waypoints, the way to the target, where you are, and on the APRS map the stations heard. The trackball
// pans (a crosshair then marks the middle); i and o zoom; c or Space comes back to you; Enter marks a waypoint (at the
// crosshair when panned). On the APRS map n and p step through the stations heard that sent a position: the one picked
// is ringed, the map goes to it, and the top line says who it is, how far, which way and how long ago.
#include "app.h"
#include "ui/ui.h"
#include "tiles.h"
#include "names.h"
#include "navigate/nav_geo.h"
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define MAP_Y UI_BAR
#define MAP_H (LCD_H - UI_BAR)
#define ZMIN 5
#define ZMAX_DIGITAL 18	// a zoom past the closest the sea floor has: that one magnified

static screen_t scr;
static bool heard_mode;
static char sel_call[TL_CALL_LEN];	// the station picked on the APRS map, "" none
static bool panned;
static double cx, cy;		// the middle, world pixels at zoom zv
static int zv = 14;		// the view's zoom (above the pack's top it magnifies)
static int32_t clat, clon;	// the middle as lat/lon (1e-7)
static const uint16_t PALE_SEA = RGB(206, 228, 242), PALE_LAND = RGB(238, 236, 226);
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
	if (z < ZMIN)
		z = ZMIN;
	if (z > ZMAX_DIGITAL)
		z = ZMAX_DIGITAL;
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
// A color with room between its red, green and blue for all three to be mixed at once
static inline uint32_t wide(uint16_t c) { return (c | (uint32_t)c << 16) & 0x07E0F81Fu; }
static inline uint32_t mix(uint32_t a, uint32_t b, uint32_t n) { return (a + ((b - a) * n >> 5)) & 0x07E0F81Fu; }

// Pixel i of f to each of the tile's, as 32nds of one of the tile's pixels from the middle of its first
static inline int tile_at(int i, int f, int first)
{
	int v = first * 32 + (2 * i + 1) * 16 / f - 16;
	return v < 0 ? 0 : v > 255 * 32 ? 255 * 32 : v;
}

// Part of tile t from (ox, oy), w x h of its pixels, magnified f times to the screen at (sx, sy), smoothly: its names
// and lines have no steps. Each row of the screen is mixed from two of the tile's, stretched along once and kept
static void draw_scaled(const uint16_t *t, int sx, int sy, int f, int ox, int oy, int w, int h)
{
	static uint32_t line[2][LCD_W];
	int have[2] = { -1, -1 };
	int x0 = sx > 0 ? sx : 0, x1 = sx + w * f < LCD_W ? sx + w * f : LCD_W;
	int y0 = sy > MAP_Y ? sy : MAP_Y, y1 = sy + h * f < LCD_H ? sy + h * f : LCD_H;
	for (int y = y0; y < y1; y++) {
		int v = tile_at(y - sy, f, oy), r[2] = { v >> 5, v >> 5 < 255 ? (v >> 5) + 1 : 255 };
		for (int k = 0; k < 2; k++) {
			uint32_t *l = line[r[k] & 1];
			if (have[r[k] & 1] == r[k])
				continue;
			have[r[k] & 1] = r[k];
			const uint16_t *row = t + r[k] * 256;
			for (int x = x0; x < x1; x++) {
				int u = tile_at(x - sx, f, ox), c = u >> 5;
				l[x] = mix(wide(row[c]), wide(row[c < 255 ? c + 1 : 255]), (uint32_t)u & 31);
			}
		}
		const uint32_t *a = line[r[0] & 1], *b = line[r[1] & 1];
		uint16_t *d = hw_fb() + y * LCD_W;
		for (int x = x0; x < x1; x++) {
			uint32_t c = mix(a[x], b[x], (uint32_t)v & 31);
			d[x] = (uint16_t)(c | c >> 16);
		}
	}
}

// A square of tile t (part x part, from (px0, py0)) magnified f times, its top left at (sx, sy): what's on the screen
static void draw_part(const uint16_t *t, int sx, int sy, int f, int px0, int py0, int part)
{
	int ox = sx < 0 ? (-sx) / f : 0, oy = sy < MAP_Y ? (MAP_Y - sy) / f : 0;
	int w = part - ox, h = part - oy;
	if (w > LCD_W / f + 2)
		w = LCD_W / f + 2;
	if (h > MAP_H / f + 2)
		h = MAP_H / f + 2;
	if (w > 0 && h > 0)
		draw_scaled(t, sx + ox * f, sy + oy * f, f, px0 + ox, py0 + oy, w, h);
}

// From this zoom in (a metre a pixel) the sea floor has tiles only where a survey is that fine (tools/mappack/sea.py)
#define SEA_DETAIL_Z 17

static void draw_tiles(void)
{
	if (!tiles_ready()) {
		g_fill(0, MAP_Y, LCD_W, MAP_H, PALE_LAND);
		return;
	}
	bool aerial = tiles_layer() == TILES_AERIAL, sea = tiles_layer() == TILES_SEA;
	// The topo map is under the photos and under the sea floor: where they have no tile, it shows. Under the sea floor
	// it is the bare one, as the land in the sea floor's own tiles is
	const int under = sea ? TILES_BARE : TILES_TOPO;
	bool topo = (aerial || sea) && tiles_has(under);
	int tlo = topo ? tiles_layer_zmin(under) : 0, thi = topo ? tiles_layer_zmax(under) : 0;
	// where no pack has a tile the screen is filled: under the dark sea floor with its sea and its land, not the pale ones
	const uint16_t *other = sea ? tiles_dark_names() : NULL;
	const uint16_t SEA = other ? other[DARK_SEA] : PALE_SEA, LAND = other ? other[DARK_PAPER] : PALE_LAND;
	int zlo = tiles_zmin(), zhi = tiles_zmax();
	if (sea && topo) {	// zoomed out past the sea floor's pack, the topo maps are the map
		if (tlo < zlo)
			zlo = tlo;
		if (thi > zhi)
			zhi = thi;
	}
	int zt = zv > zhi ? zhi : zv;
	if (zt < zlo)
		zt = zlo;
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
			bool empty = false;
			const uint16_t *t = NULL;
			if (zt >= tiles_zmin() && zt <= tiles_zmax())
				t = tiles_get((uint8_t)zt, (uint32_t)tx, (uint32_t)ty, &empty);
			if (!t && sea && zt >= SEA_DETAIL_Z) {
				// no survey that fine here: the zoom before it, magnified
				bool done = false;
				for (int k = 1; k <= zt - SEA_DETAIL_Z + 1 && zt - k >= tiles_zmin() && !done; k++) {
					bool e3 = false;
					int part = 256 >> k;
					const uint16_t *up = tiles_get((uint8_t)(zt - k), (uint32_t)(tx >> k), (uint32_t)(ty >> k), &e3);
					if (up) {
						draw_part(up, sx, sy, f << k, (int)(tx & ((1 << k) - 1)) * part,
							  (int)(ty & ((1 << k) - 1)) * part, part);
						done = true;
					}
				}
				if (done)
					continue;
			}
			if (!t && topo) {
				// no photo or no depths here: the topo map, where there is one
				bool e2 = false;
				if (zt >= tlo && zt <= thi) {
					t = tiles_get_from(under, (uint8_t)zt, (uint32_t)tx, (uint32_t)ty, &e2);
				} else if (sea && zt > thi && zt - thi <= 4) {
					// closer in than the topo maps go: the part of their closest tile, magnified
					int k = zt - thi, part = 256 >> k;
					const uint16_t *up = tiles_get_from(under, (uint8_t)thi, (uint32_t)(tx >> k),
									    (uint32_t)(ty >> k), &e2);
					if (up) {
						draw_part(up, sx, sy, f << k, (int)(tx & ((1 << k) - 1)) * part,
							  (int)(ty & ((1 << k) - 1)) * part, part);
						continue;
					}
				}
				if (sea)
					empty = e2;	// the topo map's own sea, or nothing at all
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
				draw_part(t, sx, sy, f, 0, 0, 256);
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
	if (x < -40 || x > LCD_W + 40 || y < MAP_Y - 20 || y > LCD_H + 20)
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

// ---- The sea floor's names (names.c) --------------------------------------------------------------------------------
static const font_t *name_font(const name_t *n, bool small)
{
	int from = n->kind == 'x' ? 13 : n->rank <= 1 ? 0 : 16;	// the zoom it is in the bigger letters from
	return !small && zv >= from ? &F8 : &F6;
}

static int name_size(const name_t *n, bool small, int *h)
{
	const font_t *f = name_font(n, small);
	int w = 0, lines = 0;
	for (const char *s = n->text; s; s = strchr(s, '\n') ? strchr(s, '\n') + 1 : NULL) {
		int l = (int)strcspn(s, "\n") * f->w;
		w = l > w ? l : w;
		lines++;
	}
	*h = lines * f->h;
	return w;
}

// Its lettering, dx and dy off where it goes. These fonts have no macrons: the letter, and a bar over it
static void name_text(const nput_t *p, int dx, int dy, uint16_t c)
{
	const font_t *f = name_font(p->n, p->small);
	int y = p->ty + dy;
	for (const char *s = p->n->text; s; y += f->h) {
		int l = (int)strcspn(s, "\n"), room = p->w - l * f->w;
		int x = p->tx + dx + (p->side < 0 ? 0 : p->side > 0 ? room : room / 2);
		for (int i = 0; i < l; i++, x += f->w) {
			uint8_t b = (uint8_t)s[i];
			bool bar = b >= 0x80 && b <= 0x89;
			char one[2] = { bar ? "aeiouAEIOU"[b - 0x80] : (char)b, 0 };
			g_text(f, x, y, one, c);
			if (bar)
				g_hline(x + 1, y + (b < 0x85 ? f->ascent * 3 / 10 : 0), f->w - 2, c);
		}
		s = s[l] ? s + l + 1 : NULL;
	}
}

static void draw_names(void)
{
	static EXT_BSS nput_t put[NAMES_SHOWN];
	// clear of the lines at the top, the north arrow, the scale and the credit
	const nbox_t taken[] = { { 0, MAP_Y, LCD_W, MAP_Y + 15 }, { LCD_W - 22, MAP_Y, LCD_W, MAP_Y + 46 },
				 { 0, LCD_H - 24, 170, LCD_H }, { LCD_W - 132, LCD_H - 21, LCD_W, LCD_H } };
	const nview_t v = { .zoom = zv, .view = { 0, MAP_Y, LCD_W, LCD_H }, .taken = taken,
			    .ntaken = sizeof(taken) / sizeof(taken[0]), .at = to_screen, .size = name_size, .gap = 6 };
	int n = names_place(&v, put);
	const uint16_t *other = tiles_dark_names();	// on the dark sea floor: light letters, dark round them
	const uint16_t white = other ? other[DARK_HALO] : RGB(255, 255, 255), black = other ? other[DARK_INK] : RGB(0, 0, 0);
	const uint16_t water = other ? other[DARK_WATER] : RGB(0, 56, 150), shut = other ? other[DARK_CLOSED] : RGB(190, 16, 16);
	for (int i = n - 1; i >= 0; i--) {	// the most important last, on top
		const nput_t *p = &put[i];
		if (p->cross) {
			g_fill(p->x - 4, p->y - 2, 9, 5, white);
			g_fill(p->x - 2, p->y - 4, 5, 9, white);
			g_fill(p->x - 3, p->y - 1, 7, 3, black);
			g_fill(p->x - 1, p->y - 3, 3, 7, black);
		}
		if (!p->w)
			continue;
		for (int k = 0; k < 9; k++)	// white all round, so it reads on any depth
			if (k != 4)
				name_text(p, k % 3 - 1, k / 3 - 1, white);
		name_text(p, 0, 0, p->n->kind == 'w' ? water : p->n->kind == 'x' ? shut : black);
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
	int x = 8, y = LCD_H - 10;
	g_fill(x - 2, y - 13, w + 50, 18, RGB(255, 255, 255));
	g_fill(x, y, w, 3, RGB(0, 0, 0));
	g_vline(x, y - 4, 7, RGB(0, 0, 0));
	g_vline(x + w - 1, y - 4, 7, RGB(0, 0, 0));
	char b[16];
	fmt_dist(b, sizeof(b), m);
	g_text(&F6, x + w + 4, y - 9, b, RGB(0, 0, 0));
}

static void draw_info(const nav_view_t *v)
{
	char b[64], d[16], br[16];
	g_fill(0, MAP_Y, LCD_W, 14, RGB(255, 255, 255));
	station_t pick = { 0 };
	bool picked = false;
	if (heard_mode) {
		app_lock();
		const station_t *s = sel_station();
		if (s) {
			pick = *s;
			picked = true;
		}
		app_unlock();
	}
	if (picked) {
		// the station picked: who, how far and which way from here, and when it was heard
		char ago[24];
		app_fmt_ago(pick.ms, ago, sizeof(ago));
		if (v->fix) {
			fmt_dist(d, sizeof(d), nav_distance_m(v->pos.lat, v->pos.lon, pick.lat, pick.lon));
			fmt_bearing(br, sizeof(br), nav_bearing(v->pos.lat, v->pos.lon, pick.lat, pick.lon));
			snprintf(b, sizeof(b), "%s  %s %s  %s", pick.call, d, br, ago);
		} else {
			snprintf(b, sizeof(b), "%s  %s", pick.call, ago);
		}
		g_text(&F6, 4, MAP_Y + 1, b, RGB(0, 0, 0));
	} else if (panned) {
		int32_t lat, lon;
		world_to_ll(cx, cy, zv, &lat, &lon);
		if (v->fix) {
			fmt_dist(d, sizeof(d), nav_distance_m(v->pos.lat, v->pos.lon, lat, lon));
			fmt_bearing(br, sizeof(br), nav_bearing(v->pos.lat, v->pos.lon, lat, lon));
			snprintf(b, sizeof(b), "%s %s  ", d, br);
		} else {
			b[0] = 0;
		}
		char ll[32];
		fmt_latlon(ll, sizeof(ll), lat, lon);
		strncat(b, ll, sizeof(b) - strlen(b) - 1);
		g_text(&F6, 4, MAP_Y + 1, b, RGB(0, 0, 0));
		// crosshair
		int x = LCD_W / 2, y = MAP_Y + MAP_H / 2;
		g_hline(x - 12, y, 9, RGB(0, 0, 0));
		g_hline(x + 4, y, 9, RGB(0, 0, 0));
		g_vline(x, y - 12, 9, RGB(0, 0, 0));
		g_vline(x, y + 4, 9, RGB(0, 0, 0));
	} else if (heard_mode) {
		// the APRS map with no station picked: how to pick one
		int npos = 0;
		app_lock();
		for (int i = 0; i < sta_count(); i++)
			npos += sta_at(i)->pos ? 1 : 0;
		app_unlock();
		if (npos)
			snprintf(b, sizeof(b), "%d station%s: n the next, p the one before", npos, npos == 1 ? "" : "s");
		else
			snprintf(b, sizeof(b), "No station has sent a position yet");
		g_text(&F6, 4, MAP_Y + 1, b, RGB(0, 0, 0));
	} else if (!v->fix) {
		g_text(&F6, 4, MAP_Y + 1, G.present ? "Waiting for GPS fix" : "No GPS: pan with the trackball", RGB(0, 0, 0));
	} else if (v->target.kind != NAV_TARGET_NONE) {
		fmt_dist(d, sizeof(d), nav_distance_m(v->pos.lat, v->pos.lon, v->target.lat, v->target.lon));
		fmt_bearing(br, sizeof(br), nav_bearing(v->pos.lat, v->pos.lon, v->target.lat, v->target.lon));
		snprintf(b, sizeof(b), "To %s: %s %s", v->target.name, d, br);
		g_text(&F6, 4, MAP_Y + 1, b, RGB(0, 0, 0));
	} else {
		fmt_latlon(b, sizeof(b), v->pos.lat, v->pos.lon);
		g_text(&F6, 4, MAP_Y + 1, b, RGB(0, 0, 0));
	}
	snprintf(b, sizeof(b), "z%d", zv);
	g_text_r(&F6, LCD_W - 4, MAP_Y + 1, b, RGB(90, 90, 90));
	// north
	g_ftri(LCD_W - 14, MAP_Y + 20, LCD_W - 19, MAP_Y + 32, LCD_W - 9, MAP_Y + 32, RGB(200, 20, 20));
	g_text(&F6, LCD_W - 17, MAP_Y + 33, "N", RGB(0, 0, 0));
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
	if (tiles_layer() == TILES_SEA)
		draw_names();
	app_lock();
	if (heard_mode) {
		navigate_aprs_each(app_time(), NAV_APRS_SHOW_S, aprs_pt, NULL);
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
	if (tiles_layer() == TILES_AERIAL) {	// LINZ's credit for its imagery, on a plate: grey on the photos is lost
		g_text_plate(&F5, LCD_W - 3 - g_textw(&F5, "Sourced from LINZ. CC BY 4.0"), LCD_H - 9,
			     "Sourced from LINZ. CC BY 4.0", RGB(240, 240, 240), RGB(40, 40, 40));
	} else if (tiles_layer() == TILES_SEA) {	// whose depths they are; and a chart it is not
		g_text_plate(&F5, LCD_W - 3 - g_textw(&F5, "Not for navigation"), LCD_H - 19, "Not for navigation",
			     RGB(255, 255, 255), RGB(170, 30, 30));
		g_text_plate(&F5, LCD_W - 3 - g_textw(&F5, "LINZ, DOC CC BY 4.0; NIWA"), LCD_H - 9, "LINZ, DOC CC BY 4.0; NIWA",
			     RGB(240, 240, 240), RGB(40, 40, 40));
	} else
		g_text_r(&F5, LCD_W - 3, LCD_H - 9, "LINZ CC BY 4.0", RGB(60, 60, 60));
	g_noclip();
	if (heard_mode)
		g_text_plate(&F8, LCD_W / 2 - 20, MAP_Y + 16, "APRS", RGB(255, 255, 255), RGB(200, 100, 0));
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

// The topo maps, the aerial photos or the sea floor, remembered across restarts
static bool layer_loaded;

static void layer_load(void)
{
	uint8_t l;
	layer_loaded = true;
	if (hw_kv_get("maplayer", &l, 1))
		tiles_use(l);
	if (hw_kv_get("mapdark", &l, 1))
		tiles_set_dark(l == 1);
}

static void dark_keep(bool on)
{
	uint8_t l = on;
	if (tiles_set_dark(on) || !on)
		hw_kv_set("mapdark", &l, 1);
}

// The next pack that's on the card: topo, aerial photos, sea floor, the sea floor in its other colours if it has any,
// and round again
bool map_toggle_layer(void)
{
	static const char *const said[TILES_LAYERS] = { "Topo map", "Aerial photos", "Sea floor" };
	if (!layer_loaded)
		layer_load();
	int was = tiles_layer();
	if (was == TILES_SEA && !tiles_dark() && tiles_dark_has()) {
		dark_keep(true);
		ui_toast("Sea floor: %s", tiles_dark_name());
		ui_dirty();
		return true;
	}
	if (was == TILES_SEA && tiles_dark()) {	// and on from there; with no other pack, back to its own colours
		dark_keep(false);
		ui_dirty();
		if (!tiles_has(TILES_TOPO) && !tiles_has(TILES_AERIAL)) {
			ui_toast("%s", said[TILES_SEA]);
			return true;
		}
	}
	for (int k = 1; k < TILES_LAYERS; k++) {
		int want = (was + k) % TILES_LAYERS;
		if (!tiles_use(want))
			continue;
		uint8_t l = (uint8_t)want;
		hw_kv_set("maplayer", &l, 1);
		ui_toast("%s", said[want]);
		ui_dirty();
		return true;
	}
	ui_toast(tiles_has(was) ? "No other map on the card" : "No map on the card");
	return false;
}

const char *map_layer_name(void)
{
	if (!layer_loaded)
		layer_load();
	return tiles_layer() == TILES_AERIAL ? "Aerial photos" :
	       (tiles_layer() == TILES_SEA ? (tiles_dark() ? "Sea floor, dark" : "Sea floor") : "Topo");
}

static bool map_key(screen_t *s, int k)
{
	(void)s;
	int step = 24;
	switch (k) {
	case K_UP: cy -= step; panned = true; return true;
	case K_DOWN: cy += step; panned = true; return true;
	case K_LEFT: cx -= step; panned = true; return true;
	case K_RIGHT: cx += step; panned = true; return true;
	case 'i': case 'I': set_zoom(zv + 1); return true;
	case 'o': case 'O': set_zoom(zv - 1); return true;
	case 'c': case 'C': case ' ': sel_call[0] = 0; center_on_me(); return true;
	case 'n': case 'N':
	case 'p': case 'P':
		// the APRS map: the next station heard, or the one before, picked and the map put on it
		heard_mode = true;
		step_station(k == 'n' || k == 'N' ? 1 : -1);
		return true;
	case K_OK: mark_here(); return true;
	case 'g': case 'G':
		if (panned) {
			int32_t lat, lon;
			world_to_ll(cx, cy, zv, &lat, &lon);
			app_lock();
			navigate_goto_point(lat, lon, "MAP");
			app_unlock();
			ui_toast("Going there");
		}
		return true;
	case 'h': case 'H':
		heard_mode = !heard_mode;
		if (!heard_mode)
			sel_call[0] = 0;
		return true;
	case 'a': case 'A':
		map_toggle_layer();
		return true;
	case K_MENU:
		scr_nav_menu();
		return true;
	default:
		return false;
	}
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
	heard_mode = heard;
	if (!layer_loaded)
		layer_load();
	if (!panned)
		center_on_me();
	ui_push(&scr);
}

bool map_ready(void) { return tiles_any(); }
const char *map_info(void) { return tiles_layer_info(TILES_TOPO); }
const char *map_aerial_info(void) { return tiles_layer_info(TILES_AERIAL); }
const char *map_sea_info(void) { return tiles_layer_info(TILES_SEA); }
