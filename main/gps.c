// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// NMEA from the GPS into the navigation engine (the same nmea_parse and navigate_fix the DM-32UV uses), by way of still.c: a
// radio that sits still goes nowhere, whatever its GPS says
#include "app.h"
#include "position/nmea.h"
#include "still.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

gps_state_t G;
static sky_t sky;			// (under the app's lock)
static char line[NMEA_LINE_MAX + 2];
static int len;
static nmea_fix_t rmc, gga;
static bool have_rmc, have_gga;

static uint32_t days_from_2000(int y, int m, int d)
{
	// days since 2000-01-01 (civil calendar)
	y -= m <= 2;
	int era = y / 400;
	int yoe = y - era * 400;
	int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return (uint32_t)(era * 146097 + doe - 730425);
}

static void push_fix(void)
{
	nav_fix_t f;
	memset(&f, 0, sizeof(f));
	bool fix = (have_rmc && rmc.fix) || (have_gga && gga.fix);
	if (fix && !G.fix)
		G.held_ms = hw_ms();
	G.fix = fix;
	if (fix && !G.first_ms) {
		G.first_ms = hw_ms() - G.began_ms;
		G.first_ms += !G.first_ms;
	}
	if (have_gga) {
		G.sats = gga.sats;
		G.hdop10 = gga.hdop10 == 0xFFFF ? 0 : gga.hdop10;
	}
	if (!fix)
		return;
	const nmea_fix_t *p = have_rmc && rmc.fix ? &rmc : &gga;
	f.lat = p->lat;
	f.lon = p->lon;
	f.alt_m = have_gga && gga.alt_dm != INT32_MIN ? (int16_t)(gga.alt_dm / 10) : NAV_ALT_NONE;
	f.speed_kmh = have_rmc && rmc.speed_kn10 != 0xFFFF ? (uint16_t)(rmc.speed_kn10 * 1852u / 10000u) : NAV_SPEED_NONE;
	f.course = have_rmc && rmc.course10 != 0xFFFF ? (uint16_t)(rmc.course10 / 10) : NAV_COURSE_NONE;
	if (have_rmc && rmc.date_valid && rmc.utc_valid) {
		int d = (int)(rmc.date / 10000), mo = (int)(rmc.date / 100 % 100), y = 2000 + (int)(rmc.date % 100);
		uint32_t hms = rmc.utc_hms;
		f.time = days_from_2000(y, mo, d) * 86400u + hms / 10000 * 3600u + hms / 100 % 100 * 60u + hms % 100;
		app_set_time(f.time);
	}
	f.hdop10 = G.hdop10;
	f.sats = G.sats;
	f.mode = f.alt_m != NAV_ALT_NONE ? 3 : 2;
	still_fix_t w = { .ms = hw_ms(), .lat = f.lat, .lon = f.lon, .alt_m = f.alt_m != NAV_ALT_NONE ? f.alt_m : STILL_NO_ALT, .hdop10 = G.hdop10, .sats = G.sats };
	hw_gps_sure_t sure;
	if (hw_gps_sure(&sure)) {
		w.acc_dm = sure.acc_dm;
		w.has_v = true;
		w.vn = sure.vn;
		w.ve = sure.ve;
		w.v_acc = sure.v_acc;
	} else if (have_rmc && rmc.speed_kn10 != 0xFFFF) {
		const float v = (float)rmc.speed_kn10 * 5.14444f, at = (float)rmc.course10 * 0.001745329f;	// cm/s; radians
		w.has_v = rmc.course10 != 0xFFFF || v < 50.0f;	// (it gives no course once it hardly has a speed)
		if (rmc.course10 != 0xFFFF && v < 30000.0f) {
			w.vn = (int16_t)(v * cosf(at));
			w.ve = (int16_t)(v * sinf(at));
		}
	}
	still_place_t at;
	still_fix(&w, &at);
	G.still = at.still;
	f.lat = at.lat;
	f.lon = at.lon;
	f.alt_m = at.alt_m != STILL_NO_ALT ? at.alt_m : NAV_ALT_NONE;
	if (at.still) {
		f.speed_kmh = 0;
		f.course = NAV_COURSE_NONE;
	}
	app_lock();
	navigate_fix(&f, hw_ms());
	app_unlock();
}

// ---- For a tablet -------------------------------------------------------------------------------------------------
typedef struct {
	char *b;
	size_t n, most;
} out_t;
static void put(out_t *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(out_t *o, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	const int n = o->n < o->most ? vsnprintf(o->b + o->n, o->most - o->n, fmt, ap) : 0;
	va_end(ap);
	o->n += n > 0 ? (size_t)n : 0;
}

char *gps_json(void)
{
	static sky_t k;			// (the cable and Bluetooth take turns)
	gps_words_t w;
	gps_sky(&k);
	gps_words(&k, &w);
	out_t o = { .most = 560u + 32u * k.n };
	o.b = malloc(o.most);
	if (!o.b)
		return NULL;
	const uint32_t now = hw_ms();
	const uint16_t h = k.hdop10 ? k.hdop10 : G.hdop10;
	put(&o, "{\"has\":%s,\"fix\":%s,\"word\":\"%s\",\"why\":\"%s\",\"mode\":%u,\"used\":%d,\"heard\":%d", G.present ? "true" : "false", G.fix ? "true" : "false",
	    w.word, w.why, k.mode, w.used, w.heard > w.used ? w.heard : w.used);
	if (w.off_dm)
		put(&o, ",\"off_m\":%u.%u,\"off_own\":%s", w.off_dm / 10u, w.off_dm % 10u, w.off_own ? "true" : "false");
	if (G.fix && h)
		put(&o, ",\"hdop\":%u.%u", h / 10u, h % 10u);
	if (G.fix && k.vdop10)
		put(&o, ",\"vdop\":%u.%u,\"pdop\":%u.%u", k.vdop10 / 10u, k.vdop10 % 10u, k.pdop10 / 10u, k.pdop10 % 10u);
	put(&o, ",\"corrected\":%s,\"still\":%s,\"ran_s\":%lu", G.fix && k.quality == 2 ? "true" : "false", G.fix && G.still ? "true" : "false",
	    (unsigned long)((now - G.began_ms) / 1000u));
	if (G.first_ms)
		put(&o, ",\"first_s\":%lu", (unsigned long)((G.first_ms + 500u) / 1000u));
	if (G.fix)
		put(&o, ",\"held_s\":%lu", (unsigned long)((now - G.held_ms) / 1000u));
	put(&o, ",\"name\":\"%s\",\"sky\":[", hw_gps_name());
	for (int i = 0; i < k.n; i++) {		// what it is, its number, its height over the horizon and its bearing (-1: not known yet), how strong, in the fix
		const sky_sat_t *s = &k.sat[i];
		put(&o, "%s[\"%c\",%u,%d,%d,%u,%d]", i ? "," : "", sky_letters[s->kind], s->num, s->elev == SKY_NO_ELEV ? -1 : s->elev, s->az == SKY_NO_AZ ? -1 : s->az, s->snr, s->used);
	}
	put(&o, "]}");
	if (o.n >= o.most) {
		free(o.b);
		return NULL;
	}
	return o.b;
}

void gps_start(void)
{
	memset(&G, 0, sizeof(G));
	still_reset();
	sky_init(&sky);
	G.present = hw_gps_present();
	G.began_ms = hw_ms();
}

// It talks, and doesn't say which satellites it hears: an L76K that somebody else's firmware has told to leave that out (it remembers it for
// as long as it has power). It is asked for, now and then: GGA, GSA, GSV and RMC once a second. What isn't an L76K doesn't know the word
#define ASK_MS 12000u
static void ask_for_them(void)
{
	static uint32_t asked;
	const uint32_t now = hw_ms();
	if (!G.last_ms || now - G.began_ms < ASK_MS || now - G.last_ms > 3000u || (sky.sats_ms && now - sky.sats_ms < ASK_MS) || (asked && now - asked < 5u * ASK_MS))
		return;
	asked = now;
	hw_gps_write("$PCAS03,1,0,1,1,1,0,0,0,0,0,,,0,0*02\r\n");
}

void gps_sky(sky_t *out)
{
	app_lock();
	sky_now(&sky, hw_ms(), out);
	app_unlock();
}

void gps_words(const sky_t *k, gps_words_t *w)
{
	hw_gps_sure_t sure;
	const uint32_t now = hw_ms();
	const bool talks = (G.last_ms && now - G.last_ms <= 5000u) || (k->sats_ms && now - k->sats_ms <= 5000u);
	memset(w, 0, sizeof(*w));
	w->heard = sky_count(k, -1, &w->used);
	w->why = w->good = "";
	if (G.fix) {
		const uint16_t h = k->hdop10 ? k->hdop10 : G.hdop10;
		w->word = k->mode == 3 ? "3D fix" : k->mode == 2 ? "2D fix" : "Fix";
		w->off_own = true;
		if (hw_gps_sure(&sure) && sure.acc_dm)
			w->off_dm = sure.acc_dm;
		else if (k->off_dm)
			w->off_dm = k->off_dm;
		else {
			w->off_dm = (uint16_t)(h * 4u > 9999u ? 9999u : h * 4u);	// (some 4 m for each of the dilution: still.c goes by the same)
			w->off_own = false;
		}
		w->good = !h ? "" : h <= 20u ? "good" : h <= 50u ? "fair" : "poor";
		if (!w->used)
			w->used = G.sats;		// (one that doesn't say which)
		return;
	}
	w->word = !G.present ? "No GPS" : talks || now - G.began_ms < 15000u ? "Looking" : "Not heard";
	w->why = !G.present ? "None was found when it started." :
		 !talks ? now - G.began_ms < 15000u ? "It has only just started." : "The GPS says nothing. Switch off and on again." :
		 !w->heard ? "It hears no satellites. It needs open sky above it." :
		 w->heard < 4 ? "It takes 4 satellites or more. Give it more of the sky." :
		 "It hears enough. Hold it still in the open: the first fix takes a minute or two.";
}

void gps_poll(void)
{
	char b[128];
	int n;
	while ((n = hw_gps_read(b, sizeof(b))) > 0) {
		for (int i = 0; i < n; i++) {
			char c = b[i];
			if (c == '$')
				len = 0;
			if (c == '\r' || c == '\n') {
				if (len > 6) {
					line[len] = 0;
					nmea_fix_t f;
					app_lock();
					sky_sentence(&sky, line, (size_t)len, hw_ms());
					app_unlock();
					if (nmea_parse(line, (size_t)len, &f)) {
						G.last_ms = hw_ms();
						G.present = true;
						if (f.kind == NMEA_RMC) {
							rmc = f;
							have_rmc = true;
							push_fix();	// RMC ends each second's group on most receivers
						} else if (f.kind == NMEA_GGA) {
							gga = f;
							have_gga = true;
						}
					}
				}
				len = 0;
			} else if (len < NMEA_LINE_MAX) {
				line[len++] = c;
			}
		}
	}
	if (G.fix && hw_ms() - G.last_ms > 5000)
		G.fix = false;
	ask_for_them();
	// Without one the navigation has to be told so: the last position counts for five seconds more, and isn't sent or
	// marked as where this is after that
	static uint32_t told;
	if (!G.fix && hw_ms() - told >= 1000u) {
		told = hw_ms();
		app_lock();
		navigate_fix(NULL, told);
		app_unlock();
	}
#if KD_SUPREME
	if (!G.last_ms)		// it is looked for after the start (hw_supreme.c)
		G.present = hw_gps_present();
#endif
}
