// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The GPS status page: has it a fix, how far off may that be, and the satellites it has it from: where each stands in the sky, and how
// strong it is. gps.c has them from the GPS's own sentences (sky.h), and the words for how it stands
#include "p4app.h"
#include "../sky.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static scr_t gpsp;
static sky_t sky;

static uint16_t kind_color(int kind)
{
	static const uint16_t c[SKY_KINDS] = { RGB(37, 125, 224), RGB(226, 94, 28), RGB(0, 158, 126), RGB(204, 138, 0), RGB(214, 80, 140), RGB(0, 138, 23) };
	return th_night ? th.fg : c[kind];		// (the night's red stays red)
}

static void off_text(char *b, size_t n, const gps_words_t *w)
{
	const unsigned dm = w->off_dm;
	if (!dm)
		b[0] = 0;
	else if (dm < 100 && w->off_own)
		snprintf(b, n, "within %u.%u m", dm / 10u, dm % 10u);
	else
		snprintf(b, n, w->off_own ? "within %u m" : "about %u m", (dm + 5u) / 10u < 1u ? 1u : (dm + 5u) / 10u);
}

void gps_line(char *b, size_t n)
{
	gps_words_t w;
	sky_t k;
	gps_sky(&k);
	gps_words(&k, &w);
	if (G.fix)
		snprintf(b, n, "%s, %d satellites", w.word, w.used);
	else if (w.heard)
		snprintf(b, n, "%s, hears %d", w.word, w.heard);
	else
		snprintf(b, n, "%s", w.word);
}

// The sky from below as a map has it: north up, the horizon its rim and straight up its middle
static void draw_sky(float cx, float cy, float r)
{
	const uint16_t c = d_mix(th.card, th.dim, 12);
	for (int i = 0; i < 3; i++)
		d_ring(cx, cy, r * (float)(3 - i) / 3 + 1, i ? 1.5f : 2.5f, c);
	d_line(cx - r, cy, cx + r, cy, 1.5f, c);
	d_line(cx, cy - r, cx, cy + r, 1.5f, c);
	d_text_c(&f24, (int)cx, (int)(cy - r) - 30, "N", th.dim);
	d_text_c(&f24, (int)cx, (int)(cy + r) + 4, "S", th.dim);
	d_text_c(&f24, (int)(cx + r) + 14, (int)cy - 14, "E", th.dim);
	d_text_c(&f24, (int)(cx - r) - 14, (int)cy - 14, "W", th.dim);
	// what isn't heard first, and what the fix comes from last: over the others
	for (int pass = 0; pass < 3; pass++)
		for (int i = 0; i < sky.n; i++) {
			const sky_sat_t *s = &sky.sat[i];
			int dx, dy;
			char t[6];
			if ((s->used ? 2 : s->snr ? 1 : 0) != pass || !sky_at(s, (int)r - 4, &dx, &dy))
				continue;
			const float x = cx + (float)dx, y = cy + (float)dy;
			if (!pass) {
				d_disc(x, y, 4, th.dim);
				continue;
			}
			const uint16_t k = kind_color(s->kind);
			d_disc(x, y, 15, th.card);
			if (pass == 2)
				d_disc(x, y, 14, k);
			else
				d_ring(x, y, 14, 2.5f, k);
			snprintf(t, sizeof(t), s->kind == SKY_SBAS ? "S" : "%u", s->num);
			d_text_c(&f19m, (int)x, (int)y - f19m.line / 2, t, pass == 2 ? (th_night ? th.bg : RGB(255, 255, 255)) : th.fg);
		}
}

// A bar for each that is heard, kind by kind, with its number under it where there is room, or else its kind's name
static void draw_bars(int x, int y, int w, int h)
{
	static const char *const nick[SKY_KINDS] = { "GPS", "GLO", "GAL", "BEI", "QZ", "SP" };
	int n = 0, kinds = 0, last = -1;
	for (int i = 0; i < sky.n; i++)
		if (sky.sat[i].snr) {
			n++;
			kinds += sky.sat[i].kind != last;
			last = sky.sat[i].kind;
		}
	if (!n)
		return;
	const int gap = 10, tall = h - 30;
	int each = (w - gap * (kinds - 1)) / n;
	each = each > 40 ? 40 : each < 4 ? 4 : each;
	last = -1;
	d_fill(x, y + tall, w, 2, d_mix(th.card, th.dim, 12));
	int begun = x;
	for (int i = 0, at = x; i <= sky.n; i++) {
		const sky_sat_t *s = i < sky.n ? &sky.sat[i] : NULL;
		if (s && !s->snr)
			continue;
		if (last >= 0 && (!s || s->kind != last)) {
			if (each < 26 && at - begun + gap >= d_textw(&f24, nick[last]))
				d_text_c(&f24, (begun + at) / 2, y + tall + 4, nick[last], th.dim);
			at += gap;
			begun = at;
		}
		if (!s || at + each > x + w + 1)
			break;
		const uint16_t c = kind_color(s->kind);
		int b = s->snr * tall / 52;
		b = b > tall ? tall : b < 3 ? 3 : b;
		if (s->used)
			d_fill(at, y + tall - b, each - 2, b, c);
		else
			d_frame(at, y + tall - b, each - 2, b, 0, 2, c);
		if (each >= 26) {
			char t[6];
			snprintf(t, sizeof(t), "%u", s->num);
			d_text_c(&f19m, at + each / 2 - 1, y + tall + 6, t, th.dim);
		}
		last = s->kind;
		at += each;
	}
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

static void gps_draw(scr_t *s)
{
	(void)s;
	gps_words_t w;
	nav_view_t v;
	char b[96], c[48];
	gps_sky(&sky);
	gps_words(&sky, &w);
	const bool fix = here(&v) && G.fix;
	const uint16_t hd = sky.hdop10 ? sky.hdop10 : G.hdop10;
	const int heard = w.heard > w.used ? w.heard : w.used, tx = UI_SIDE + 22, tw = UI_W - 44;
	// how it stands
	int y = ui_y(), h = G.fix ? 112 : 78 + d_wrap(&f28, 0, 0, tw, w.why, 0, 0, false, false) + 16;
	d_round(UI_SIDE, y, UI_W, h, 20, th.card);
	d_text(&f44b, tx, y + 12, w.word, G.fix ? (th_night ? th.fg : th.ok) : th.warn);
	if (G.fix) {
		off_text(b, sizeof(b), &w);
		d_text_r(&f34b, tx + tw, y + 20, b, th.fg);
		int k = snprintf(b, sizeof(b), "from %d satellites", w.used);
		if (hd)
			snprintf(b + k, sizeof(b) - (size_t)k, ", HDOP %u.%u: %s", hd / 10u, hd % 10u, w.good);
		ui_text(&f24, tx, y + 68, tw, b, th.dim);
	} else {
		d_wrap(&f28, tx, y + 72, tw, w.why, th.fg, 0, false, true);
	}
	ui_space(h + 14);
	// its sky, and how many of each kind
	if (sky.n) {
		const int size = UI_W - 168, lx = UI_SIDE + size + 10;
		y = ui_y();
		h = size + 8;
		d_round(UI_SIDE, y, UI_W, h, 20, th.card);
		draw_sky((float)(UI_SIDE + 4 + size / 2), (float)(y + 4 + size / 2), (float)size / 2 - 36);
		int ly = y + 26;
		for (int k = 0; k < SKY_KINDS; k++) {
			int used, got = sky_count(&sky, k, &used);
			bool any = false;
			for (int i = 0; i < sky.n; i++)
				any |= sky.sat[i].kind == k;
			if (!any)
				continue;
			d_disc((float)lx + 8, (float)ly + 14, 8, kind_color(k));
			d_text(&f24, lx + 24, ly, sky_names[k], th.fg);
			if (k == SKY_SBAS)
				snprintf(b, sizeof(b), "%s", sky.quality == 2 ? "in use" : got ? "heard" : "not heard");
			else if (got || used)
				snprintf(b, sizeof(b), "%d of %d", used, got > used ? got : used);
			else
				snprintf(b, sizeof(b), "not heard");
			d_text(&f19m, lx + 24, ly + 27, b, th.dim);
			ly += 50;
		}
		ui_space(h + 14);
		y = ui_y();
		h = 196;
		d_round(UI_SIDE, y, UI_W, h, 20, th.card);
		int best = 0;
		for (int i = 0; i < sky.n; i++)
			best = sky.sat[i].snr > best ? sky.sat[i].snr : best;
		d_text(&f24, tx, y + 12, "How strong they are", th.dim);
		if (best) {
			snprintf(b, sizeof(b), "%s, %d at best", best >= 42 ? "Strong" : best >= 33 ? "Fair" : "Weak", best);
			d_text_r(&f24, tx + tw, y + 12, b, best >= 33 ? th.fg : th.warn);
		}
		draw_bars(tx, y + 50, tw, h - 62);
		ui_space(h + 14);
	}
	// all that it says, in lines
	ui_card();
	if (fix) {
		if (fmt_grid_bare(b, sizeof(b), v.pos.lat, v.pos.lon))
			ui_row(0, 0, &(row_t){ .label = "NZTM", .value = b, .flags = R_STILL });
		fmt_latlon(b, sizeof(b), v.pos.lat, v.pos.lon);
		ui_row(0, 0, &(row_t){ .label = "Position", .sub = b, .flags = R_STILL });
		if (v.pos.alt_m != NAV_ALT_NONE)
			snprintf(b, sizeof(b), "%d m", v.pos.alt_m);
		else
			snprintf(b, sizeof(b), "needs one more satellite");
		ui_row(0, 0, &(row_t){ .label = "Height", .value = b, .flags = R_STILL });
		snprintf(b, sizeof(b), "%u km/h", v.pos.speed_kmh == NAV_SPEED_NONE ? 0u : (unsigned)v.pos.speed_kmh);
		ui_row(0, 0, &(row_t){ .label = "Speed", .value = b, .flags = R_STILL });
	}
	snprintf(b, sizeof(b), "%d heard, %d used", heard, w.used);
	ui_row(0, 0, &(row_t){ .label = "Satellites", .value = b, .flags = R_STILL });
	if (G.fix && hd) {
		int k = snprintf(b, sizeof(b), "H %u.%u", hd / 10u, hd % 10u);
		if (sky.vdop10)
			snprintf(b + k, sizeof(b) - (size_t)k, "  V %u.%u", sky.vdop10 / 10u, sky.vdop10 % 10u);
		ui_row(0, 0, &(row_t){ .label = "Dilution", .value = b, .flags = R_STILL });
	}
	if (G.fix)
		ui_row(0, 0, &(row_t){ .label = "SouthPAN", .value = sky.quality == 2 ? "in use" : "not in use", .flags = R_STILL });
	if (G.first_ms) {
		span(b, sizeof(b), G.first_ms / 1000u);
		snprintf(c, sizeof(c), "took %s", b);
		ui_row(0, 0, &(row_t){ .label = "First fix", .value = c, .flags = R_STILL });
		if (G.fix) {
			span(b, sizeof(b), (hw_ms() - G.held_ms) / 1000u);
			ui_row(0, 0, &(row_t){ .label = "Kept for", .value = b, .flags = R_STILL });
		}
	} else if (!hw_gps_resting()) {
		span(b, sizeof(b), (hw_ms() - G.began_ms) / 1000u);
		snprintf(c, sizeof(c), "none yet, in %s", b);
		ui_row(0, 0, &(row_t){ .label = "First fix", .value = c, .flags = R_STILL });
	}
	if (hw_gps_name()[0])
		ui_row(0, 0, &(row_t){ .label = "Receiver", .value = hw_gps_name(), .flags = R_STILL });
	ui_card_end();
	if (sky.n) {
		ui_space(6);
		ui_note("Filled: your position comes from it. A ring: heard, not used. A dot: up there, not heard. The middle is straight overhead, the rim is the horizon.");
	}
}

static void gps_tick(scr_t *s)
{
	(void)s;
	static uint32_t at;
	if (hw_ms() - at >= 1000u) {
		at = hw_ms();
		ui_dirty_page();
	}
}

void scr_gps_open(void)
{
	gpsp = (scr_t){ .title = "GPS status", .draw = gps_draw, .tick = gps_tick, .flags = SCR_LINGERS };
	ui_push(&gpsp);
}
