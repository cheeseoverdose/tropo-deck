// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The tides: high and low water at the port nearest to you, or at one you pick, today and on any other day. They are worked
// out here (tidecalc.c): it takes no network and nothing on the card, only the time and a place. An app of its own on the
// start screen, and a page of GPS and maps
#include "dmapp.h"
#include "dmtrk.h"
#include "tidecalc.h"
#include "navigate/nav_nz.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CFG_VERSION 1
static struct {
	uint8_t version;
	uint8_t picked;			// one was: else the nearest
	char name[62];			// ... that one; or the nearest there was, for when nobody knows where this is
} cfg;
static void cfg_save(void) { cfg.version = CFG_VERSION; hw_kv_set("tides", &cfg, sizeof(cfg)); }
static void cfg_load(void)
{
	static bool done;
	if (done)
		return;
	done = true;
	if (!hw_kv_get("tides", &cfg, sizeof(cfg)) || cfg.version != CFG_VERSION)
		memset(&cfg, 0, sizeof(cfg));
	cfg.name[sizeof(cfg.name) - 1] = 0;
}

static const char *const week[7] = { "Saturday", "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday" };	// (2000-01-01 was a Saturday)
static const char *const month[12] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October",
				       "November", "December" };

// ---- Whose tides ----------------------------------------------------------------------------------------------------
enum { BY_NOTHING, BY_P4, BY_RADIO, BY_LAST };	// what says where this is: its own GPS, the DM-32's; the last time either did
static struct {
	int place;			// whose they are, -1: nobody's
	uint8_t by;			// BY_*
	bool known;			// lat and lon are where you are, or were
	int32_t lat, lon;
	int closest;			// the nearest from there; -1: that is too far for any
} at = { .place = -1, .closest = -1 };

static void place_poll(void)
{
	nav_view_t v;
	const dm_nav_t *n = &dm_now()->nav;
	int32_t lat = at.lat, lon = at.lon;
	cfg_load();
	if (here(&v)) {
		at.by = BY_P4;
		lat = v.pos.lat;
		lon = v.pos.lon;
	} else if (dm_now()->state == DM_READY && n->known && (n->flags & DMN_FIX)) {
		at.by = BY_RADIO;
		lat = n->lat;
		lon = n->lon;
	} else {
		if (!at.known) {	// just switched on: whose tides they were last, or where the map was
			const tide_place_t *was = cfg.picked ? NULL : tide_place(tide_find(cfg.name));
			lat = was ? was->lat : P4.lat;
			lon = was ? was->lon : P4.lon;
		}
		at.by = lat || lon ? BY_LAST : BY_NOTHING;
	}
	// (going over all of them is for when it has moved: some 200 m)
	if (lat || lon) {
		if (!at.known || llabs((int64_t)lat - at.lat) > 20000 || llabs((int64_t)lon - at.lon) > 20000) {
			at.known = true;
			at.lat = lat;
			at.lon = lon;
			at.closest = tide_nearest(lat, lon);
		}
	}
	if (cfg.picked) {
		at.place = tide_find(cfg.name);
		if (at.place >= 0)
			return;
		cfg.picked = 0;		// (it is called something else by now)
	}
	at.place = at.closest;
	if (at.by != BY_LAST && at.place >= 0 && strcmp(cfg.name, tide_place(at.place)->name)) {
		snprintf(cfg.name, sizeof(cfg.name), "%s", tide_place(at.place)->name);
		cfg_save();
	}
}

static void pick(int place)		// -1: the nearest from now on
{
	cfg.picked = place >= 0;
	if (place >= 0)
		snprintf(cfg.name, sizeof(cfg.name), "%s", tide_place(place)->name);
	else if (at.closest >= 0)
		snprintf(cfg.name, sizeof(cfg.name), "%s", tide_place(at.closest)->name);
	cfg_save();
	place_poll();
}

static void name_of(int place, char *b, size_t n)	// in the letters the screens have
{
	const char *s = place >= 0 ? tide_place(place)->name : "";
	d_from_utf8(b, n, (const uint8_t *)s, (int)strlen(s));
}
static const char *two_names(char *b)	// "Waitangi - Chatham Island": cut in two, what is after it is had back, or ""
{
	char *at = strstr(b, " - ");
	if (!at)
		return "";
	*at = 0;
	return at + 3;
}

static void where_text(char *b, size_t n)	// how that place was come by
{
	char d[16] = "";
	if (at.known && at.place >= 0)
		fmt_dist(d, sizeof(d), (uint32_t)(tide_km(at.place, at.lat, at.lon) * 1000));
	if (cfg.picked && at.known && at.by != BY_LAST)
		snprintf(b, n, "Picked by you, %s away", d);
	else if (cfg.picked)
		snprintf(b, n, "Picked by you");
	else if (at.by == BY_LAST)
		snprintf(b, n, "Nearest to where you last were");
	else
		snprintf(b, n, "Nearest to %s, %s away", at.by == BY_RADIO ? "the DM-32" : "you", d);
}

// ---- Times ----------------------------------------------------------------------------------------------------------
static uint32_t local(uint32_t t) { return t + (uint32_t)(nav_nz_utc_q(t) * 900); }	// seconds since 2000 by the clock there
static uint32_t midnight(uint32_t day)	// when a day there begins. (The clocks are never changed between 11 at night and then)
{
	const uint32_t t = day * 86400u - 43200u;
	return day * 86400u - (uint32_t)(nav_nz_utc_q(t) * 900);
}
static uint32_t today(void)
{
	uint32_t t;
	return local_now(&t) ? t / 86400u : 0;
}
static void clock_text(char *b, size_t n, uint32_t t) { app_fmt_time(t + 30, b, (int)n); }	// (to the nearest minute, as they are printed)

static void tall(char *b, size_t n, float m)	// "1.9 m", and no "-0.0 m"
{
	const int d = (int)lrintf(m * 10);
	snprintf(b, n, "%s%d.%d m", d < 0 ? T_MINUS : "", abs(d) / 10, abs(d) % 10);
}

static void in_text(char *b, size_t n, uint32_t s)	// "in 2 h 14 min"
{
	const unsigned m = (unsigned)((s + 30) / 60);
	if (!m)
		snprintf(b, n, "now");
	else if (m < 60)
		snprintf(b, n, "in %u min", m);
	else
		snprintf(b, n, "in %u h %u min", m / 60, m % 60);
}

static void day_text(char *b, size_t n, uint32_t day)	// "Tuesday 29 December", and its year when it isn't this one
{
	int y, m, d, ty = 0, tm, td;
	trk_ymd(day, &y, &m, &d);
	if (today())
		trk_ymd(today(), &ty, &tm, &td);
	if (y == ty)
		snprintf(b, n, "%s %d %s", week[day % 7], d, month[m - 1]);
	else
		snprintf(b, n, "%.3s %d %s %d", week[day % 7], d, month[m - 1], y);
}

// ---- The highs and lows round now, worked out again only when they have to be ----------------------------------------
#define RUN 40
static tide_turn_t run[RUN];
static int nrun, run_place = -1;
static uint32_t run_from;

static int next_turn(uint32_t t)	// its place among them: the first that is still to come. -1: none
{
	if (at.place < 0 || t < 2 * 86400u)
		return -1;
	if (run_place != at.place || t < run_from + 86400u || t > run_from + 2 * 86400u) {
		run_place = at.place;
		run_from = t - 86400u - 3600u;
		nrun = tide_turns(at.place, run_from, run_from + 6 * 86400u, run, RUN);
	}
	for (int i = 1; i < nrun; i++)
		if (run[i].t > t)
			return i;
	return -1;
}

void tides_line(char *b, size_t n, bool brief, char *where, size_t nw)	// for its button: what comes next
{
	char c[8], name[64];
	const uint32_t t = app_time();
	place_poll();
	const int i = next_turn(t);
	if (where)
		where[0] = 0;
	if (i < 0) {
		snprintf(b, n, "%s", brief ? "" : at.by == BY_NOTHING ? "Waiting for a fix" : !t ? "Waiting for the time" : "None near here");
		return;
	}
	clock_text(c, sizeof(c), run[i].t);
	name_of(at.place, name, sizeof(name));
	if (brief)
		snprintf(b, n, "%s %s", run[i].high ? "High" : "Low", c);
	else if (where)
		snprintf(b, n, "%s at %s", run[i].high ? "High" : "Low", c), snprintf(where, nw, "%s", name);
	else
		snprintf(b, n, "%s at %s, %s", run[i].high ? "High" : "Low", c, name);
}

// ---- The sea as a line ------------------------------------------------------------------------------------------------
static uint16_t ink(void) { return th_night ? th.fg : th.acc; }

#define ACROSS 520
// From one time to another, with each high and low written at it. q: those, and one more before and after; now 0: it isn't in it
static void curve(int x, int y, int w, int h, uint32_t from, uint32_t to, const tide_turn_t *q, int n, uint32_t now)
{
	char b[16];
	float lo = 0, hi = 0.5f, low = 0.1f;	// (low: the highest of the lows, which wants room over it for what is written there)
	for (int i = 0; i < n; i++) {
		lo = fminf(lo, q[i].m);
		hi = fmaxf(hi, q[i].m);
		if (!q[i].high)
			low = fmaxf(low, q[i].m);
	}
	const int foot = y + h - 34;
	const float by = fminf((float)(h - 34 - 12) / (hi - lo), (float)(h - 34 - 92) / (low - lo)), dx = (float)w / (float)(to - from);
	static int16_t top[ACROSS + 1];	// where the water's edge is, a dot at a time; 0: it isn't known there
	const uint16_t water = d_mix(th.card, ink(), th_night ? 5 : 7);
	w = w > ACROSS ? ACROSS : w;
	for (int i = 0, k = 0; i <= w; i++) {
		const uint32_t t = from + (uint32_t)((float)i / dx);
		while (k + 2 < n && q[k + 1].t < t)
			k++;
		top[i] = (int16_t)(k + 1 < n && q[k].t <= t ? (float)foot - (tide_between(&q[k], &q[k + 1], t) - lo) * by + 0.5f : 0);
	}
	// the water, along whichever way lies together in the frame; the hours over it; and its edge
	if (ui_wide()) {
		for (int i = 0; i < w; i++)
			if (top[i])
				d_fill(x + i, top[i], 1, foot - top[i], water);
	} else {
		for (int yy = y; yy < foot; yy++)
			for (int i = 0, a = -1; i <= w; i++) {
				const bool in = i < w && top[i] && top[i] <= yy;
				if (in && a < 0)
					a = i;
				if (!in && a >= 0) {
					d_fill(x + a, yy, i - a, 1, water);
					a = -1;
				}
			}
	}
	for (uint32_t t = from + (3600 - from % 3600) % 3600; t < to; t += 3600) {
		int hh, mm;
		app_local(t, &hh, &mm);
		if (hh % 6)
			continue;
		const int cx = x + (int)((float)(t - from) * dx);
		if (hh)
			snprintf(b, sizeof(b), "%d:00", hh);
		else
			snprintf(b, sizeof(b), "%.3s", week[local(t) / 86400u % 7]);
		const int tw = d_textw(&f24, b);
		d_fill(cx - 1, y + 4, 2, foot - y - 4, hh ? d_mix(th.card, th.line, 24) : th.dim);
		if (cx - tw / 2 >= x - 8 && cx + tw / 2 <= x + w + 8)
			d_text_c(&f24, cx, foot + 5, b, th.dim);
	}
	for (int i = 5; i <= w; i += 5)
		if (top[i - 5] && top[i])
			d_line((float)(x + i - 5), top[i - 5], (float)(x + i), top[i], 4, ink());
	d_fill(x, foot, w, 2, th.line);
	// a high is written in the water under it, a low in the air over it: and the line for now keeps to the other side
	bool over = true, under_ = true;
	const float nx = (float)x + (float)(now - from) * dx;
	for (int i = 0; i < n; i++) {
		if (q[i].t < from || q[i].t >= to)
			continue;
		const int cx = x + (int)((float)(q[i].t - from) * dx), cy = foot - (int)((q[i].m - lo) * by), ty = q[i].high ? cy + 22 : cy - 88;
		const uint16_t under = q[i].high ? water : th.card;
		clock_text(b, sizeof(b), q[i].t);
		int tw = d_textw(&f28, b) / 2;
		tw = cx - tw < x + 2 ? x + 2 + tw : cx + tw > x + w - 2 ? x + w - 2 - tw : cx;
		if (fabsf(nx - (float)tw) < 46)
			*(q[i].high ? &under_ : &over) = false;
		d_glow(&f28, tw - d_textw(&f28, b) / 2, ty, b, under);
		d_text_c(&f28, tw, ty, b, th.fg);
		tall(b, sizeof(b), q[i].m);
		d_glow(&f24, tw - d_textw(&f24, b) / 2, ty + 32, b, under);
		d_text_c(&f24, tw, ty + 32, b, th.fg);
	}
	if (now >= from && now < to)
		for (int i = 0; i + 1 < n; i++)
			if (q[i].t <= now && q[i + 1].t > now) {
				const float cy = (float)foot - (tide_between(&q[i], &q[i + 1], now) - lo) * by;
				d_dash(nx, over ? (float)(y + 4) : cy, nx, under_ ? (float)foot : cy, 3, 8, 7, th.fg);
				d_disc(nx, cy, 12, th.card);
				d_disc(nx, cy, 9, th.fg);
			}
}

// The highs and lows one under the other, on one card. days: each with its day
#define LINE 54
static void turns_card(const tide_turn_t *q, int n, bool days)
{
	char b[24], c[16];
	int y = ui_y();
	ui_plate(y, n * LINE + 16, th.card);
	for (int i = 0; i < n; i++, y += LINE) {
		if (i)
			ui_cut(y + 8);
		if (!ui_visible(y + 8, LINE))
			continue;
		const int x = UI_SIDE, ty = y + 8 + (LINE - f28.line) / 2;
		if (i)
			d_fill(x + 22, y + 8, UI_W - 44, 2, th.line);
		d_icon(q[i].high ? IC_RISE : IC_FALL, 32, x + 18, y + 8 + (LINE - 32) / 2, q[i].high ? ink() : th.dim);
		d_text(&f28, x + 62, ty, q[i].high ? "High" : "Low", th.fg);
		clock_text(b, sizeof(b), q[i].t);
		d_text_r(&f28, x + UI_W - 126, ty, b, th.fg);
		if (days) {
			const uint32_t d = local(q[i].t + 30) / 86400u;
			int yy, m, dd;
			trk_ymd(d, &yy, &m, &dd);
			snprintf(c, sizeof(c), "%.3s %d", week[d % 7], dd);
			ui_text(&f28, x + 134, ty, UI_W - 134 - 126 - d_textw(&f28, b) - 8, d == today() ? "Today" : d == today() + 1 ? "Tomorrow" : c, th.dim);
		}
		tall(b, sizeof(b), q[i].m);
		d_text_r(&f28, x + UI_W - 22, ty, b, th.fg);
	}
	ui_space(n * LINE + 16 + 12);
}

static void small_print(void)
{
	char b[420], name[64] = "";
	const tide_place_t *p = tide_place(at.place);
	name_of(p->ref, name, sizeof(name));
	snprintf(b, sizeof(b), "%s%s%s%sWorked out on the P4 itself from the tide tables of Toit\x84 Te Whenua LINZ (CC BY 4.0), and mostly within a few minutes of "
		 "them. Heights are over chart datum, about the lowest the tide gets. Wind and air pressure move the sea too: don't navigate by these.",
		 p->ref >= 0 ? "LINZ has this place go by the tide at " : "", name, p->ref < 0 ? "" : p->about ? ", roughly. " : ". ",
		 p->lon < 0 && p->lat < -430000000 ? "Times are New Zealand's: the Chathams' own are 45 minutes on. " : "");
	ui_note(b);
}

// ---- Now ------------------------------------------------------------------------------------------------------------
enum { T_PLACE = 1, T_DAYS, T_CURVE, T_PICK = 100 };	// (T_PICK is on other pages too)
static void days_open(void);
static void one_open(uint32_t day);

static void next_plate(int x, int y, int w, int h, const tide_turn_t *q, uint32_t now)
{
	char b[24];
	d_round(x, y, w, h, 20, th.card);
	d_icon(q->high ? IC_RISE : IC_FALL, 32, x + 12, y + 14, ink());
	d_text(&f28, x + 52, y + 11, q->high ? "High tide" : "Low tide", th.fg);
	tall(b, sizeof(b), q->m);
	d_text_r(&f28, x + w - 14, y + 62, b, th.fg);
	const int left = w - 28 - 8 - d_textw(&f28, b);
	clock_text(b, sizeof(b), q->t);
	const bool big = d_textw(&f44b, b) <= left;	// (sideways it is narrower)
	d_text(big ? &f44b : &f34b, x + 14, y + (big ? 46 : 55), b, th.fg);
	in_text(b, sizeof(b), q->t - now);
	d_text_fit(&f24, x + 14, y + 104, w - 28, b, th.dim);
}

static void no_place(void)
{
	if (at.known) {
		ui_para("There is no place it knows the tides of near here. It has New Zealand's coast and the islands round it, no other.");
	} else {
		ui_para("Whose tides? Once the GPS has a fix it is the port nearest to you. Or pick a place.");
	}
	static const char *const one_[1] = { "Pick a place" };
	static const uint8_t ic[1] = { IC_PIN };
	ui_space(8);
	ui_buttons(T_PICK, one_, ic, 1, 0);
}

static void now_draw(scr_t *s)
{
	(void)s;
	char b[72], name[64];
	const uint32_t t = app_time();
	place_poll();
	if (at.place < 0) {
		no_place();
		return;
	}
	name_of(at.place, name, sizeof(name));
	const char *more = two_names(name);
	const int o = snprintf(b, sizeof(b), "%s%s", more, more[0] ? ". " : "");
	where_text(b + o, sizeof(b) - (size_t)o);
	ui_row(T_PLACE, 0, &(row_t){ .icon = IC_WAVES, .label = name, .sub = b, .flags = R_NEXT | R_STRONG });
	const int i = next_turn(t);
	if (i < 0) {
		ui_para("The time isn't known yet. The GPS gives it, once it sees the sky.");
		return;
	}
	// what comes next, and what after that
	const int gap = 12, w = (UI_W - gap) / 2, h = 142, y = ui_y();
	if (i + 1 < nrun) {
		next_plate(UI_SIDE, y, w, h, &run[i], t);
		next_plate(UI_SIDE + w + gap, y, w, h, &run[i + 1], t);
		ui_space(h + gap);
	}
	// how it is now, on a day from a quarter of one ago
	ui_cut(ui_y());
	const int cy = ui_y(), ch = 340;
	if (ui_visible(cy, ch)) {
		d_round(UI_SIDE, cy, UI_W, ch, 20, ui_down(T_CURVE, 0) ? th.press : th.card);
		const float m = tide_between(&run[i - 1], &run[i], t);
		tall(b, sizeof(b) - 4, m);
		strcat(b, " now");
		const int to = d_text(&f34b, UI_SIDE + 22, cy + 14, b, th.fg);
		const bool turning = run[i].t - t < 600 || t - run[i - 1].t < 600;
		d_text_fit(&f28, to + 14, cy + 20, UI_SIDE + UI_W - 20 - to - 14, turning ? "and turning" : run[i].high ? "and rising" : "and falling", th.dim);
		const uint32_t from = t - 6 * 3600u;
		int a = i - 1;
		while (a > 0 && run[a].t > from)
			a--;
		int z = i;
		while (z + 1 < nrun && run[z].t < from + 86400u)
			z++;
		curve(UI_SIDE + 14, cy + 66, UI_W - 28, ch - 78, from, from + 86400u, &run[a], z - a + 1, t);
		ui_zone(T_CURVE, 0, UI_SIDE, cy, UI_W, ch, 0);
	}
	ui_space(ch + gap);
	turns_card(&run[i], nrun - i < 8 ? nrun - i : 8, true);
	if (ui_app_now() != &app_tides)
		ui_row(T_DAYS, 0, &(row_t){ .icon = IC_CALENDAR, .label = "The days ahead", .flags = R_NEXT });
	small_print();
}

static void now_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id) {
	case T_PLACE:
	case T_PICK: ui_go(&scr_tide_places); break;
	case T_CURVE: one_open(today()); break;
	case T_DAYS: days_open(); break;
	default: break;
	}
}

static void often(scr_t *s)		// it is drawn again when the minute has changed, or the place
{
	(void)s;
	static uint32_t ms, minute;
	static int place = -2, by;
	if (hw_ms() - ms < 1000u)
		return;
	ms = hw_ms();
	place_poll();
	const uint32_t m = app_time() / 60u;
	if (m != minute || at.place != place || at.by != by) {
		minute = m;
		place = at.place;
		by = at.by;
		ui_dirty();
	}
}

scr_t scr_tides = { .title = "Tides", .draw = now_draw, .tap = now_tap, .tick = often };
void scr_tides_open(void) { ui_go(&scr_tides); }

// ---- Day by day -------------------------------------------------------------------------------------------------------
enum { D_DAY = 1, D_BACK, D_TODAY, D_ON };
#define SHOWN 7
#define DAY_H 92
static uint32_t first;			// the day at the top; 0: today
static tide_turn_t week_run[RUN];
static int nweek, week_place = -1;
static uint32_t week_first;

static uint32_t top_day(void) { return first ? first : today(); }

static void days_draw(scr_t *s)
{
	(void)s;
	char b[72], name[64];
	place_poll();
	if (at.place < 0) {
		no_place();
		return;
	}
	const uint32_t d0 = top_day();
	if (!d0) {
		ui_para("The time isn't known yet. The GPS gives it, once it sees the sky.");
		return;
	}
	if (week_place != at.place || week_first != d0) {
		week_place = at.place;
		week_first = d0;
		nweek = tide_turns(at.place, midnight(d0), midnight(d0 + SHOWN), week_run, RUN);
	}
	name_of(at.place, name, sizeof(name));
	ui_head(name);
	int k = 0;
	for (uint32_t d = d0; d < d0 + SHOWN; d++) {
		const uint32_t end = midnight(d + 1);
		const int y = ui_y(), a = k;
		while (k < nweek && week_run[k].t < end)
			k++;
		ui_cut(y);
		if (ui_visible(y, DAY_H)) {
			const bool now = d == today();
			d_round(UI_SIDE, y, UI_W, DAY_H, 18, ui_down(D_DAY, (int)d) ? th.press : now ? d_mix(th.card, ink(), 4) : th.card);
			int yy, m, dd;
			trk_ymd(d, &yy, &m, &dd);
			snprintf(b, sizeof(b), "%.3s", now ? "Today" : week[d % 7]);
			d_text(&f28, UI_SIDE + 16, y + 12, now ? "Today" : b, th.fg);
			snprintf(b, sizeof(b), "%d %.3s", dd, month[m - 1]);
			d_text(&f24, UI_SIDE + 16, y + 50, b, th.dim);
			const int x0 = UI_SIDE + 108, each = (UI_W - 108 - 8) / 4;
			for (int i = a; i < k && i < a + 4; i++) {
				const tide_turn_t *q = &week_run[i];
				const int x = x0 + (i - a) * each;
				clock_text(b, sizeof(b), q->t);
				d_text(&f28, x + 6, y + 12, b, q->high ? th.fg : th.dim);
				const float ax = (float)(x + 13), ay = (float)(y + 66), by = q->high ? -6 : 6;	// (a tip that points up, or down)
				d_tri(ax - 7, ay - by, ax + 7, ay - by, ax, ay + by, q->high ? ink() : th.dim);
				tall(b, sizeof(b), q->m);
				d_text(&f24, x + 26, y + 50, b, q->high ? th.fg : th.dim);
			}
			ui_zone(D_DAY, (int)d, UI_SIDE, y, UI_W, DAY_H, 0);
		}
		ui_space(DAY_H + 10);
	}
	small_print();
}

static void days_foot(scr_t *s, int y)
{
	(void)s;
	const int gap = 12, w = (UI_W - 2 * gap) / 3;
	const bool any = at.place >= 0 && top_day();
	ui_button(D_BACK, 0, UI_SIDE, y + 8, w, 76, IC_BACK, "Week", B_PLAIN, !any);
	ui_button(D_TODAY, 0, UI_SIDE + w + gap, y + 8, w, 76, IC_NONE, "Today", B_PLAIN, !any || !first);
	ui_button(D_ON, 0, UI_SIDE + 2 * (w + gap), y + 8, w, 76, IC_NEXT, "Week", B_PLAIN, !any);
}

static void days_tap(scr_t *s, int id, int arg)
{
	const uint32_t d = top_day();
	switch (id) {
	case T_PICK: ui_go(&scr_tide_places); return;
	case D_DAY: one_open((uint32_t)arg); return;
	case D_BACK: first = d > 400 + SHOWN ? d - SHOWN : d; break;
	case D_ON: first = d < 36000 ? d + SHOWN : d; break;
	case D_TODAY: first = 0; break;
	default: break;
	}
	if (first == today())
		first = 0;
	s->scroll = 0;
	ui_dirty();
}

scr_t scr_tide_days = { .title = "Tides by the day", .draw = days_draw, .tap = days_tap, .tick = often, .foot = days_foot, .foot_h = 92 };
static void days_open(void) { ui_go(&scr_tide_days); }

// ---- One day ------------------------------------------------------------------------------------------------------------
enum { O_BACK = 1, O_ON };
static scr_t one;
static uint32_t one_day;

static void one_draw(scr_t *s)
{
	(void)s;
	char b[72], name[64];
	place_poll();
	if (at.place < 0)
		return;
	const uint32_t a = midnight(one_day), z = midnight(one_day + 1), t = app_time();
	tide_turn_t q[16];
	const int n = tide_turns(at.place, a - 43200u, z + 43200u, q, 16);
	int i = 0, k;
	while (i + 1 < n && q[i + 1].t < a)	// the last one before it; those of the day; and the first after it
		i++;
	for (k = i + 1; k < n && q[k].t < z; k++)
		;
	day_text(b, sizeof(b), one_day);
	name_of(at.place, name, sizeof(name));
	const int y = ui_y(), h = 372;
	d_round(UI_SIDE, y, UI_W, h, 20, th.card);
	ui_text(&f34b, UI_SIDE + 22, y + 12, UI_W - 44, b, th.fg);
	d_text_fit(&f24, UI_SIDE + 22, y + 56, UI_W - 44, name, th.dim);
	curve(UI_SIDE + 14, y + 98, UI_W - 28, h - 110, a, z, &q[i], (k < n ? k + 1 : n) - i, one_day == today() ? t : 0);
	ui_space(h + 12);
	turns_card(&q[i + 1], k - i - 1, false);
	small_print();
}

static void one_foot(scr_t *s, int y)
{
	(void)s;
	const int gap = 12, w = (UI_W - gap) / 2;
	ui_button(O_BACK, 0, UI_SIDE, y + 8, w, 76, IC_BACK, "Day before", B_PLAIN, false);
	ui_button(O_ON, 0, UI_SIDE + w + gap, y + 8, w, 76, IC_NEXT, "Day after", B_PLAIN, false);
}

static void one_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == O_BACK && one_day > 400)
		one_day--;
	else if (id == O_ON && one_day < 36500)
		one_day++;
	ui_dirty();
}

static void one_open(uint32_t day)
{
	if (!day)
		return;
	one_day = day;
	one = (scr_t){ .title = "Tides", .draw = one_draw, .tap = one_tap, .tick = often, .foot = one_foot, .foot_h = 92 };
	ui_push(&one);
}

// ---- Places ---------------------------------------------------------------------------------------------------------------
enum { P_NEAR = 1, P_ONE, P_FIND };
#define PLACES_MAX 256
static EXT_BSS uint8_t order[PLACES_MAX];
static EXT_BSS float away[PLACES_MAX];
static int nplaces;
static char want[24];			// only those with this in their names

static void plain(char *o, size_t max, const char *s)	// small letters of A to Z, whatever is over them
{
	static const char long_[] = "aeiouaeiou";
	size_t n = 0;
	for (; *s && n + 1 < max; s++) {
		const uint8_t c = (uint8_t)*s;
		o[n++] = c >= 0x80 && c <= 0x89 ? long_[c - 0x80] : c >= 'A' && c <= 'Z' ? (char)(c + 32) : (char)c;
	}
	o[n] = 0;
}

static int by_away(const void *a, const void *b)
{
	const uint8_t p = *(const uint8_t *)a, q = *(const uint8_t *)b;
	if (away[p] != away[q])
		return away[p] < away[q] ? -1 : 1;
	char x[64], y[64], s[64];
	name_of(p, s, sizeof(s));
	plain(x, sizeof(x), s);
	name_of(q, s, sizeof(s));
	plain(y, sizeof(y), s);
	return strcmp(x, y);
}

static void put_in_order(void)		// the nearest first; by name when nobody knows where this is
{
	char s[64], p[64], w[24];
	plain(w, sizeof(w), want);
	nplaces = 0;
	for (int i = 0; i < tide_places() && i < PLACES_MAX; i++) {
		away[i] = at.known ? tide_km(i, at.lat, at.lon) : 0;
		name_of(i, s, sizeof(s));
		plain(p, sizeof(p), s);
		if (!w[0] || strstr(p, w))
			order[nplaces++] = (uint8_t)i;
	}
	qsort(order, (size_t)nplaces, 1, by_away);
}

static void places_draw(scr_t *s)
{
	(void)s;
	char b[64], name[64], d[16];
	static int32_t lat, lon;
	static bool known;
	place_poll();
	if (!nplaces || known != at.known || lat != at.lat || lon != at.lon) {
		put_in_order();
		known = at.known;
		lat = at.lat;
		lon = at.lon;
	}
	if (!want[0]) {
		name_of(at.closest, name, sizeof(name));
		ui_row(P_NEAR, 0, &(row_t){ .icon = IC_LOCATE, .label = "Whichever is nearest", .sub = at.closest >= 0 ? name : at.known ? "None is near here" :
					    "Once the GPS has a fix", .flags = (uint16_t)(cfg.picked ? 0 : R_CHECK) });
		ui_row(P_FIND, 0, &(row_t){ .icon = IC_SEARCH, .label = "Find a place", .flags = R_NEXT });
	} else {
		snprintf(b, sizeof(b), "%d with \"%s\" in %s", nplaces, want, nplaces == 1 ? "its name" : "their names");
		ui_head(b);
		if (!nplaces) {
			ui_space(20);
			ui_para("None is called that.");
			return;
		}
	}
	ui_card();
	for (int i = 0; i < nplaces; i++) {
		const int p = order[i];
		name_of(p, name, sizeof(name));
		const char *more = two_names(name);
		if (!ui_visible(ui_y(), 108)) {
			ui_row(P_ONE, p, &(row_t){ .label = "", .sub = more });
			continue;
		}
		fmt_dist(d, sizeof(d), (uint32_t)(away[p] * 1000));
		const bool on = cfg.picked && p == at.place;
		ui_row(P_ONE, p, &(row_t){ .label = name, .sub = more, .value = at.known && !on ? d : "", .flags = (uint16_t)(on ? R_CHECK : 0) });
	}
	ui_card_end();
}

static void find(const char *t, void *c)
{
	(void)c;
	snprintf(want, sizeof(want), "%s", t);
	nplaces = 0;
	scr_tide_places.act[0] = want[0] ? IC_CLOSE : IC_SEARCH;
	scr_tide_places.scroll = 0;
	ui_dirty();
}
static void ask(const char *begun) { ui_edit_text("Find a place", "A part of its name", begun, 20, ED_TEXT, "Find", find, NULL); }

static void places_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case UI_ACT0:
		if (!want[0])
			ask("");
		else
			find("", NULL);
		break;
	case P_FIND: ask(""); break;
	case P_NEAR:
	case P_ONE:
		pick(id == P_ONE ? arg : -1);
		find("", NULL);
		if (ui_app_now() == &app_tides)
			ui_go(&scr_tides);
		else
			ui_pop_to(&scr_tides);
		break;
	default: break;
	}
}

static bool places_key(scr_t *s, const hw_key_t *k)	// typing begins a search
{
	(void)s;
	const char *t = ui_types(k);
	if (t)
		ask(t);
	return t != NULL;
}

static bool places_back(scr_t *s)
{
	(void)s;
	const bool was = want[0] != 0;
	if (was)
		find("", NULL);
	return was;
}

scr_t scr_tide_places = { .title = "Tides of which place", .draw = places_draw, .tap = places_tap, .tick = often, .key = places_key, .back = places_back,
			  .act = { IC_SEARCH } };

static const ui_tabdef_t tide_tabs[3] = {
	{ "Tides", IC_WAVES, &scr_tides },
	{ "Days", IC_CALENDAR, &scr_tide_days },
	{ "Places", IC_PIN, &scr_tide_places },
};
const ui_app_t app_tides = { .name = "Tides", .tabs = tide_tabs, .n = 3, .apps = true };
