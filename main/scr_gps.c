// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The GPS page: has it a fix, how far off may that be, and which satellites it has it from. Two faces, and OK goes from the one to the
// other: the satellites where they are in the sky, with how strong each is, and all that the GPS says in lines. With no GPS in the
// T-Deck there is no such page (scr_main.c: home_at)
#include "app.h"
#include "deck.h"
#include "ui/ui.h"
#include "navigate/nav_nz.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static screen_t gpsp;
static bool lines;			// the other face
static sky_t sky;

static uint16_t kind_color(int kind)
{
	static const uint16_t c[SKY_KINDS] = { RGB(0, 88, 200), RGB(208, 72, 16), RGB(0, 136, 104), RGB(176, 112, 0), RGB(190, 48, 120), RGB(0, 112, 16) };	// (the same on every Tropo)
	return th.bg == 0 ? th.fg : c[kind];		// (the night's red stays red)
}

static void off(char *b, size_t n, const gps_words_t *w)
{
	const unsigned dm = w->off_dm;
	if (!dm)
		snprintf(b, n, "unknown");
	else if (dm < 100 && w->off_own)
		snprintf(b, n, "within %u.%u m", dm / 10u, dm % 10u);
	else
		snprintf(b, n, w->off_own ? "within %u m" : "about %u m", (dm + 5u) / 10u < 1u ? 1u : (dm + 5u) / 10u);
}

static void draw_sky(int cx, int cy, int r)
{
	for (int i = 1; i <= 3; i++)
		g_circle(cx, cy, r * i / 3, i == 3 ? th.dim : th.line);
	g_hline(cx - r, cy, 2 * r + 1, th.line);
	g_vline(cx, cy - r, 2 * r + 1, th.line);
	g_text_c(&F6, cx, cy - r - 11, "N", th.fg);
	// what isn't heard first, and what the fix goes by last: over the others
	for (int pass = 0; pass < 3; pass++)
		for (int i = 0; i < sky.n; i++) {
			const sky_sat_t *s = &sky.sat[i];
			int dx, dy;
			if ((s->used ? 2 : s->snr ? 1 : 0) != pass || !sky_at(s, r - 3, &dx, &dy))
				continue;
			const uint16_t c = kind_color(s->kind);
			if (!pass) {
				g_fcircle(cx + dx, cy + dy, 1, th.dim);
				continue;
			}
			g_fcircle(cx + dx, cy + dy, 4, th.bg);
			g_fcircle(cx + dx, cy + dy, 3, c);
			if (pass == 1)
				g_fcircle(cx + dx, cy + dy, 1, th.bg);
		}
}

// A bar for each that is heard, in the order of their kinds, with its number under it where there is room
static void draw_bars(int y0, int h)
{
	int n = 0, kinds = 0, last = -1;
	for (int i = 0; i < sky.n; i++)
		if (sky.sat[i].snr) {
			n++;
			kinds += sky.sat[i].kind != last;
			last = sky.sat[i].kind;
		}
	if (!n)
		return;
	int w = (LCD_W - 16 - 4 * (kinds - 1)) / n;
	w = w > 16 ? 16 : w < 3 ? 3 : w;
	const bool numbers = w >= 11;
	const int tall = h - 10;
	int x = 8;
	last = -1;
	g_hline(8, y0 + tall, LCD_W - 16, th.line);
	for (int i = 0; i < sky.n && x + w <= LCD_W; i++) {
		const sky_sat_t *s = &sky.sat[i];
		if (!s->snr)
			continue;
		if (s->kind != last && last >= 0)
			x += 4;
		const uint16_t c = kind_color(s->kind);
		int b = s->snr * tall / 52;
		b = b > tall ? tall : b < 2 ? 2 : b;
		if (s->used)
			g_fill(x, y0 + tall - b, w - 1, b, c);
		else
			g_rect(x, y0 + tall - b, w - 1, b, c);
		char t[6];
		if (numbers) {
			snprintf(t, sizeof(t), "%u", s->num);
			g_text_c(&F5, x + (w - 1) / 2, y0 + tall + 2, t, th.dim);
		} else if (s->kind != last) {
			snprintf(t, sizeof(t), "%c", sky_letters[s->kind]);
			g_text(&F5, x, y0 + tall + 2, t, c);
		}
		last = s->kind;
		x += w;
	}
}

static void draw_stars(const gps_words_t *w)
{
	char b[64];
	int y = UI_BAR + 3;
	g_text(&F12, 6, y, w->word, G.fix ? th.acc : th.warn);
	if (G.fix) {
		off(b, sizeof(b), w);
		g_text_r(&F9, LCD_W - 6, y + 4, b, th.fg);
	}
	y += 26;
	if (G.fix) {
		const uint16_t h = sky.hdop10 ? sky.hdop10 : G.hdop10;
		int n = snprintf(b, sizeof(b), "%d of %d satellites", w->used, w->heard > w->used ? w->heard : w->used);
		if (h)
			snprintf(b + n, sizeof(b) - (size_t)n, ", HDOP %u.%u: %s", h / 10u, h % 10u, w->good);
		g_text(&F6, 6, y, b, th.dim);
		y += 14;
	} else {
		y += 12 * g_wrap(&F6, 6, y, LCD_W - 12, 2, w->why, th.fg) + 2;
	}
	const int bars = 46, r = (UI_END - bars - y - 16) / 2, cy = y + 12 + r;
	if (!sky.n) {
		g_wrap(&F8, 6, y + 20, LCD_W - 12, 4, G.fix ? "This GPS doesn't say which satellites it has the fix from." : "No satellites yet.", th.dim);
		return;
	}
	draw_sky(6 + r + 2, cy, r);
	int ty = y + 4;
	for (int k = 0; k < SKY_KINDS; k++) {
		int used, seen = sky_count(&sky, k, &used), x = 2 * r + 24;
		bool any = false;
		for (int i = 0; i < sky.n; i++)
			any |= sky.sat[i].kind == k;
		if (!any)
			continue;
		g_fcircle(x, ty + 8, 4, kind_color(k));
		g_text(&F8, x + 9, ty, sky_names[k], th.fg);
		if (k == SKY_SBAS)
			snprintf(b, sizeof(b), "%s", sky.quality == 2 ? "in use" : seen ? "heard" : "-");
		else
			snprintf(b, sizeof(b), "%d of %d", used, seen > used ? seen : used);
		g_text_r(&F8, LCD_W - 8, ty, b, used || (k == SKY_SBAS && sky.quality == 2) ? th.fg : th.dim);
		ty += 17;
	}
	draw_bars(UI_END - bars, bars);
}

static int ly;
static void line(const char *name, const char *v, uint16_t c)
{
	g_text(&F6, 6, ly + 3, name, th.dim);
	g_text(&F8, 84, ly, v, c);
	ly += 17;
}
static void span(char *b, size_t n, uint32_t s)
{
	if (s < 100)
		snprintf(b, n, "%lu s", (unsigned long)s);
	else if (s < 6000)
		snprintf(b, n, "%lu min", (unsigned long)(s / 60));
	else
		snprintf(b, n, "%lu h %lu min", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60));
}

static void draw_lines(const gps_words_t *w)
{
	char b[80], c[32];
	nav_view_t v;
	int32_t e, n;
	app_lock();
	navigate_view(&v);
	app_unlock();
	ly = UI_BAR + 2;
	snprintf(b, sizeof(b), "%s%s", w->word, G.fix && G.still ? ", it sits still" : "");
	line("Fix", b, G.fix ? th.acc : th.warn);
	if (v.fix) {
		fmt_latlon(b, sizeof(b), v.pos.lat, v.pos.lon);
		line("Position", b, th.fg);
		if (nav_nztm(v.pos.lat, v.pos.lon, &e, &n)) {
			snprintf(b, sizeof(b), "%ld %ld", (long)e, (long)n);
			line("NZTM", b, th.fg);
		}
		off(c, sizeof(c), w);
		snprintf(b, sizeof(b), "%s", c);
		line("Accuracy", b, th.fg);
		if (v.pos.alt_m != NAV_ALT_NONE)
			snprintf(b, sizeof(b), "%d m", v.pos.alt_m);
		else
			snprintf(b, sizeof(b), "needs one satellite more");
		line("Height", b, th.fg);
		c[0] = 0;
		if (v.pos.course != NAV_COURSE_NONE)
			fmt_bearing(c, sizeof(c), v.pos.course);
		snprintf(b, sizeof(b), "%u km/h %s", v.pos.speed_kmh == NAV_SPEED_NONE ? 0u : (unsigned)v.pos.speed_kmh, c);
		line("Speed", b, th.fg);
	}
	const uint16_t h = sky.hdop10 ? sky.hdop10 : G.hdop10;
	if (G.fix && h) {
		int k = snprintf(b, sizeof(b), "H %u.%u", h / 10u, h % 10u);
		if (sky.vdop10)
			k += snprintf(b + k, sizeof(b) - (size_t)k, "  V %u.%u", sky.vdop10 / 10u, sky.vdop10 % 10u);
		snprintf(b + k, sizeof(b) - (size_t)k, "  %s", w->good);
		line("Dilution", b, th.fg);
	}
	int best = 0;
	for (int i = 0; i < sky.n; i++)
		best = sky.sat[i].snr > best ? sky.sat[i].snr : best;
	snprintf(b, sizeof(b), "%d heard, %d used", w->heard > w->used ? w->heard : w->used, w->used);
	line("Satellites", b, th.fg);
	if (best) {
		snprintf(b, sizeof(b), "%s, %d dB-Hz at best", best >= 42 ? "Strong" : best >= 33 ? "Fair" : "Weak", best);
		line("Signal", b, best >= 33 ? th.fg : th.warn);
	}
	if (G.fix)
		line("SouthPAN", sky.quality == 2 ? "Its corrections are in use" : "Not in use", th.fg);
	if (G.first_ms) {
		span(c, sizeof(c), G.first_ms / 1000u);
		int k = snprintf(b, sizeof(b), "took %s", c);
		if (G.fix) {
			span(c, sizeof(c), (hw_ms() - G.held_ms) / 1000u);
			snprintf(b + k, sizeof(b) - (size_t)k, ", kept %s", c);
		}
		line("First fix", b, th.fg);
	} else {
		span(c, sizeof(c), (hw_ms() - G.began_ms) / 1000u);
		snprintf(b, sizeof(b), "none yet, in %s", c);
		line("First fix", b, th.fg);
	}
	const char *name = hw_gps_name();
	if (name[0] && ly + 16 <= UI_END)
		line("Receiver", name, th.fg);
}

static void gps_draw(screen_t *s)
{
	(void)s;
	gps_words_t w;
	gps_sky(&sky);
	gps_words(&sky, &w);
	if (lines)
		draw_lines(&w);
	else
		draw_stars(&w);
}

static bool gps_key(screen_t *s, int k)
{
	(void)s;
	switch (k) {
	case K_OK: case K_LEFT: case K_RIGHT:
		lines = !lines;
		ui_dirty();
		return true;
	case 'm': case 'M': scr_map_open(false); return true;
	default: return false;
	}
}

static int gps_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	a[0] = (ui_act_t){ K_OK, lines ? "Satellites" : "Details", lines ? "The satellites in the sky" : "All that the GPS says, in lines" };
	a[1] = (ui_act_t){ 'm', "Map", "See it on the map" };
	return 2;
}

static void gps_tick(screen_t *s)
{
	(void)s;
	static uint32_t at;
	if (hw_ms() - at >= 1000u) {
		at = hw_ms();
		ui_dirty();
	}
}

void scr_gps_open(void)
{
	memset(&gpsp, 0, sizeof(gpsp));
	gpsp.title = "GPS";
	gpsp.draw = gps_draw;
	gpsp.key = gps_key;
	gpsp.acts = gps_acts;
	gpsp.tick = gps_tick;
	lines = false;
	ui_push(&gpsp);
}
