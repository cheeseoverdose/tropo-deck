// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Beams' GPS page, the last in the row (so the one before Home): holding BTN_A goes through its three faces, the satellites
// where they are in the sky, how strong each of them is, and all that the GPS says in lines
#include "tb_ui.h"
#include "app.h"
#include "navigate/nav_nz.h"
#include <stdio.h>
#include <string.h>

static uint8_t face;
static sky_t sky;

static void span(char *b, size_t n, uint32_t s)
{
	if (s < 100)
		snprintf(b, n, "%lu s", (unsigned long)s);
	else if (s < 6000)
		snprintf(b, n, "%lu min", (unsigned long)(s / 60));
	else
		snprintf(b, n, "%lu h %lu min", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60));
}

static void off(char *b, size_t n, const gps_words_t *w)
{
	const unsigned dm = w->off_dm;
	if (!dm)
		snprintf(b, n, "how far off?");
	else if (dm < 100 && w->off_own)
		snprintf(b, n, "within %u.%u m", dm / 10u, dm % 10u);
	else
		snprintf(b, n, w->off_own ? "within %u m" : "about %u m", (dm + 5u) / 10u < 1u ? 1u : (dm + 5u) / 10u);
}

// Filled: the fix goes by it. A ring: heard. A dot: only known to be up there
static void draw_sky(const gps_words_t *w)
{
	const int cx = 26, cy = 37, r = 26;
	char b[32];
	o_circle(cx, cy, r, C_ON);
	o_dotted(cx - r, cy, cx + r, cy, C_ON);
	o_dotted(cx, cy - r, cx, cy + r, C_ON);
	for (int i = 0; i < sky.n; i++) {
		const sky_sat_t *s = &sky.sat[i];
		int dx, dy;
		if (!sky_at(s, r - 2, &dx, &dy))
			continue;
		const int x = cx + dx, y = cy + dy;
		if (!s->snr) {
			o_px(x, y, C_ON);
			continue;
		}
		o_fill(x - 2, y - 2, 5, 5, C_OFF);
		if (s->used)
			o_fill(x - 1, y - 1, 3, 3, C_ON);
		else
			o_rect(x - 1, y - 1, 3, 3, C_ON);
	}
	o_text(&O8, 57, TB_BODY_Y, w->word, C_ON);
	if (G.fix) {
		off(b, sizeof(b), w);
		o_text(&O5, 57, 28, b, C_ON);
		snprintf(b, sizeof(b), "%d of %d sats", w->used, w->heard > w->used ? w->heard : w->used);
		o_text(&O5, 57, 37, b, C_ON);
		const uint16_t h = sky.hdop10 ? sky.hdop10 : G.hdop10;
		if (h)
			o_printf(&O5, 57, 46, C_ON, "%s (%u.%u)", w->good, h / 10u, h % 10u);
	} else {
		o_printf(&O5, 57, 28, C_ON, "%d heard", w->heard);
		o_text(&O5, 57, 37, w->heard < 4 ? "it takes 4" : "hold it still", C_ON);
		span(b, sizeof(b), (hw_ms() - G.began_ms) / 1000u);
		o_printf(&O5, 57, 46, C_ON, "for %s", b);
	}
	o_text(&O5, 57, 56, BTN_A ": more", C_ON);
}

static void draw_bars(void)
{
	int n = 0, kinds = 0, last = -1, x = 0;
	for (int i = 0; i < sky.n; i++)
		if (sky.sat[i].snr) {
			n++;
			kinds += sky.sat[i].kind != last;
			last = sky.sat[i].kind;
		}
	if (!n) {
		o_wrap(&O5, 0, 24, OLED_W, 0, 3, "No satellites heard yet. It needs open sky above it.", C_ON);
		return;
	}
	int w = (OLED_W - 2 * (kinds - 1)) / n;
	w = w > 8 ? 8 : w < 2 ? 2 : w;
	const int base = 53, tall = base - TB_BODY_Y - 1;
	last = -1;
	for (int i = 0; i < sky.n && x + w <= OLED_W + 1; i++) {
		const sky_sat_t *s = &sky.sat[i];
		if (!s->snr)
			continue;
		if (s->kind != last) {
			const char t[2] = { sky_letters[s->kind], 0 };
			x += last >= 0 ? 2 : 0;
			o_text(&O5, x, base + 3, t, C_ON);
		}
		last = s->kind;
		int b = s->snr * tall / 50;
		b = b > tall ? tall : b < 2 ? 2 : b;
		const int wide = w > 2 ? w - 1 : w;
		if (s->used)
			o_fill(x, base - b, wide, b, C_ON);
		else if (wide > 2)
			o_rect(x, base - b, wide, b, C_ON);
		else
			o_dotted(x, base - b, x, base - 1, C_ON);
		x += w;
	}
	o_hline(0, base, OLED_W, C_ON);
}

static void draw_lines(const gps_words_t *w)
{
	char b[48], c[24];
	nav_view_t v;
	int32_t e, n;
	int y = TB_BODY_Y;
	app_lock();
	navigate_view(&v);
	app_unlock();
	if (!G.fix) {
		y += 9 * o_wrap(&O5, 0, y, OLED_W, 0, 4, w->why, C_ON);
		span(c, sizeof(c), (hw_ms() - G.began_ms) / 1000u);
		o_printf(&O5, 0, y, C_ON, "Looking for %s", c);
		if (y < 46)
			o_text(&O5, 0, 55, hw_gps_name(), C_ON);
		return;
	}
	fmt_latlon(b, sizeof(b), v.pos.lat, v.pos.lon);
	o_text(&O5, 0, y, b, C_ON);
	y += 9;
	if (nav_nztm(v.pos.lat, v.pos.lon, &e, &n)) {
		o_printf(&O5, 0, y, C_ON, "NZTM %ld %ld", (long)e, (long)n);
		y += 9;
	}
	int k = v.pos.alt_m != NAV_ALT_NONE ? snprintf(b, sizeof(b), "%d m  ", v.pos.alt_m) : 0;
	if (G.still)
		snprintf(b + k, sizeof(b) - (size_t)k, "sits still");
	else {
		c[0] = 0;
		if (v.pos.course != NAV_COURSE_NONE)
			fmt_bearing(c, sizeof(c), v.pos.course);
		snprintf(b + k, sizeof(b) - (size_t)k, "%u km/h %s", v.pos.speed_kmh == NAV_SPEED_NONE ? 0u : (unsigned)v.pos.speed_kmh, c);
	}
	o_text(&O5, 0, y, b, C_ON);
	y += 9;
	span(c, sizeof(c), G.first_ms / 1000u);
	o_printf(&O5, 0, y, C_ON, "First fix took %s", c);
	y += 9;
	if (y <= 46) {
		o_printf(&O5, 0, y, C_ON, "SouthPAN %s", sky.quality == 2 ? "in use" : "not in use");
		y += 9;
	}
	if (y <= 55)
		o_text(&O5, 0, y, hw_gps_name(), C_ON);
}

static void draw(tscreen_t *s)
{
	(void)s;
	gps_words_t w;
	if (!G.present) {
		o_text_c(&O5, OLED_W / 2, 32, "No GPS heard", C_ON);
		return;
	}
	gps_sky(&sky);
	gps_words(&sky, &w);
	if (face == 0)
		draw_sky(&w);
	else if (face == 1)
		draw_bars();
	else
		draw_lines(&w);
}

static bool key(tscreen_t *s, int k)
{
	(void)s;
	if (k != K_OK)
		return false;
	face = (uint8_t)((face + 1) % 3);
	tb_dirty();
	return true;
}

static void tick(tscreen_t *s)
{
	(void)s;
	static uint32_t at;
	if (hw_ms() - at >= 1000u) {
		at = hw_ms();
		tb_dirty();
	}
}

tscreen_t pg_gps = { .title = "GPS", .draw = draw, .key = key, .tick = tick };
