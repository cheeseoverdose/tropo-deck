// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
// Settings, time and the small formatting helpers the screens share
#include "app.h"
#include "cw.h"
#include "wspr_svc.h"
#if !KD_TBEAM1W
#include "kestrel.h"
#endif
#if HAS_CABLE
#include "cable.h"
#endif
#if KD_RELAY
#include "relay.h"
#endif
#if !KD_TBEAM1W
#include "ui/gfx.h"
#else
#define DEG "\xB0"
#endif
#include "navigate/nav_geo.h"
#include "navigate/nav_nz.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

settings_t S;
#define SETTINGS_VERSION 3
#if !KD_TBEAM1W
deck_t D;
#define DECK_VERSION 1
#endif

static void settings_defaults(void)
{
	memset(&S, 0, sizeof(S));
	S.version = SETTINGS_VERSION;
	S.band = KD_SUPREME || KD_RELAY ? BAND_868 : BAND_433;
	S.freq_hz = FREQ_DEFAULT_HZ;	// 70 cm: the data channel from the data radio design
#if KD_TBEAM1W && !KD_SUPREME && !KD_RELAY
	S.power_dbm = 30;		// 1 W out of the amplifier (it goes to 32 dBm)
#else
	S.power_dbm = 22;
#endif
	S.calling = CALLING_DEFAULT;
	S.top = TL_L_FSK15K;
	S.radio_on = true;
	S.beacon_min = 0;
#if KD_RELAY				// it works as it comes: a name instead of a callsign, and it says that it is there
	snprintf(S.call, sizeof(S.call), "%s", RELAY_NAME);
	snprintf(S.beacon_text, sizeof(S.beacon_text), "Relay");
	S.beacon_min = RELAY_BEACON_MIN;
#elif KD_TBEAM1W
	snprintf(S.beacon_text, sizeof(S.beacon_text), "T-Beam");
#else
	snprintf(S.beacon_text, sizeof(S.beacon_text), "T-Deck");
#endif
	S.brightness = 12;
	S.kb_light = 0;
	S.aprs_wx = 1;
	S.beep_msg = true;
}

void settings_load(void)
{
	settings_defaults();
	settings_t s;
	if (hw_kv_get("settings", &s, sizeof(s)) && s.version == SETTINGS_VERSION)
		S = s;
	if (S.band > BAND_915)
		S.band = BAND_433;
	if (!freq_ok(S.freq_hz))
		S.freq_hz = S.band == BAND_433 ? FREQ_70CM_HZ : FREQ_900_HZ;
	if (calling_levels[calling_index(S.calling)] != S.calling)	// (once the band is known: each has its own)
		S.calling = CALLING_DEFAULT;
	if (!tl_top_ok(S.top))	// a top level is one of the fast ones
		S.top = TL_L_FSK15K;
	if (S.power_dbm < hw_rf_min_dbm())
		S.power_dbm = hw_rf_min_dbm();
	if (S.power_dbm > hw_rf_max_dbm())
		S.power_dbm = hw_rf_max_dbm();
#if !KD_TBEAM1W
	deck_t d;
	memset(&D, 0, sizeof(D));
	D.version = DECK_VERSION;
	if (hw_kv_get("deck", &d, sizeof(d)) && d.version == DECK_VERSION)
		D = d;
#endif
}

void settings_save(void) { hw_kv_set("settings", &S, sizeof(S)); }

void app_mycall(char out[TL_CALL_LEN])
{
	if (!S.call[0]) {
		out[0] = 0;
		return;
	}
	if (S.ssid)
		snprintf(out, TL_CALL_LEN, "%s-%u", S.call, S.ssid);
	else
		snprintf(out, TL_CALL_LEN, "%s", S.call);
}

uint8_t app_wx_mode(void)
{
	static const uint8_t m[3] = { WEATHER_APRS_OFF, WEATHER_APRS_ALL, WEATHER_APRS_MINE };
	return m[S.aprs_wx < 3 ? S.aprs_wx : 1];
}

bool app_bench(void) { return S.band != BAND_433 && S.freq_hz < 600000000u; }

#if !KD_TBEAM1W
// ---- Which T-Deck it is ---------------------------------------------------------------------------------------------
const char *const deck_names[DECK_N] = { "433 MHz (70 cm)", "868 or 915 MHz", "868/915, tried on 70 cm" };
int app_deck(void) { return S.band == BAND_433 ? DECK_433 : app_bench() ? DECK_BENCH : DECK_900; }

void app_set_deck(int which)
{
	if (which < 0 || which >= DECK_N)
		return;
	if (which != app_deck()) {
		wspr_stop();		// (one that was about to go would be on the wrong band)
		app_lock();
		S.band = which == DECK_433 ? BAND_433 : BAND_868;
		S.freq_hz = which == DECK_900 ? FREQ_900_HZ : FREQ_70CM_HZ;
		S.calling = CALLING_DEFAULT;
		app_unlock();
		cw_fit();
		settings_save();
		radio_reconfigure();
	}
	if (!D.asked) {
		D.asked = true;
		deck_save();
	}
}
void deck_save(void) { hw_kv_set("deck", &D, sizeof(D)); }
#endif

// ---- The link's channel and calling level -------------------------------------------------------------------------
const freq_spot_t freq_plan[2][FREQ_SPOTS] = {
	// New Zealand's band plan for 70 cm (NZART, the 2 m / 70 cm band plan): the frequencies it keeps for this kind of use
	{
		{ FREQ_70CM_HZ, "packet, data (default)", "default" },
		{ 432575000u, "APRS and simplex data", "APRS/data" },
		{ 432550000u, "narrow digital modes", "narrow modes" },
		{ 432450000u, "experimental (wide)", "experimental" },
		{ 432500000u, "300k level (FM calling)", "300k center" },
	},
	// 864 to 868 MHz has no plan. The 33 cm band has (NZART's): 925 to 926 MHz is for narrow modes, 926 to 927 for links
	{
		{ FREQ_900_HZ, "licence-free (default)", "default" },
		{ 866000000u, "licence-free, a second", "licence-free" },
		{ 867000000u, "licence-free, a third", "licence-free" },
		{ 925900000u, "33 cm ham band, narrow", "ham, narrow" },
		{ 926500000u, "33 cm ham band, wide", "ham, wide" },
	},
};

const freq_spot_t *freq_spot(uint32_t hz)
{
	for (int i = 0; i < FREQ_SPOTS; i++)
		if (freq_spots[i].hz == hz)
			return &freq_spots[i];
	return NULL;
}

// "432.650" for a frequency on the kilohertz, "432.5625" otherwise
void fmt_freq_mhz(char *b, int n, uint32_t hz)
{
	if (hz % 1000u == 0)
		snprintf(b, (size_t)n, "%lu.%03lu", (unsigned long)(hz / 1000000u), (unsigned long)(hz % 1000000u / 1000u));
	else
		snprintf(b, (size_t)n, "%lu.%04lu", (unsigned long)(hz / 1000000u), (unsigned long)(hz % 1000000u / 100u));
}

// What choosing a wide level as the fastest means, as a reminder; NULL for the others
const char *top_note(uint8_t level)
{
	if (level == TL_L_FSK38K)
		return "38k is about 60 kHz wide: use a clear frequency";
	if (level == TL_L_FSK100K)
		return "100k is about 150 kHz wide: use a clear frequency";
	if (level == TL_L_FSK300K)
		return "300k is about 450 kHz wide: check the band is clear";
	return NULL;
}

const uint8_t calling_all[CALLING_MAX] = { TL_L_SHARED, TL_L_LORA7, TL_L_LORA11, TL_L_LORA12, TL_L_LORA12N, TL_L_FSK100K };

int calling_index(uint8_t level)
{
	for (int i = 0; i < CALLING_N; i++)
		if (calling_levels[i] == level)
			return i;
	return 0;
}

const char *calling_name(uint8_t level)
{
	static const char *const with[CALLING_MAX] = {
		"Shared (works with DM-32UVs)", "LoRa SF7 (farther, no DM-32UV)", "Weak signal: LoRa SF11 (no DM-32UV)",
		"Weaker: LoRa SF12 (no DM-32UV)", "Weakest: SF12 narrow (no DM-32UV)",
		"Fast: 100k, close range (no DM-32UV)" };
	static const char *const without[CALLING_MAX] = { "LoRa SF7 (the usual one)", "Weak signal: LoRa SF11", "Weaker: LoRa SF12",
							  "Weakest: SF12 narrow", "Fast: 100k, close range" };
	return (BAND_HAS_DM32 ? with : without)[calling_index(level)];
}

const char *calling_short(uint8_t level)
{
	static const char *const n[CALLING_MAX] = { "Shared (DM-32UV)", "LoRa 7 (far)", "LoRa 11 (weak)", "LoRa 12 (weak)",
						    "LoRa 12 narrow", "100k (fast)" };
	const int i = calling_index(level);
	return BAND_HAS_DM32 ? n[i] : i ? n[i + 1] : "LoRa 7 (usual)";
}

// ---- Switched off -------------------------------------------------------------------------------------------------
static volatile uint32_t off_ms;
static volatile bool off_soon;
void app_off_soon(void)
{
	off_ms = hw_ms();
	off_soon = true;
}
void app_off_poll(void)
{
	if (off_soon && hw_ms() - off_ms > 1000u)
		app_off();
}
static void leave(void (*how)(void))
{
	off_soon = false;
	navigate_flush(hw_ms());
	app_lock();			// (and nobody is in the middle of writing something)
	how();
	app_unlock();
}
void app_off(void) { leave(hw_power_off); }
void app_restart(void) { leave(hw_restart); }

void app_where(nav_view_t *v)
{
	navigate_view(v);
#if KD_RELAY
	app_lock();
	if (P.placed) {
		v->fix = true;
		v->pos = (nav_fix_t){ .lat = P.lat, .lon = P.lon, .alt_m = NAV_ALT_NONE, .speed_kmh = NAV_SPEED_NONE, .course = NAV_COURSE_NONE };
	}
	app_unlock();
#endif
}

void app_navigate_init(void)
{
	nav_view_t v;
	navigate_init(hw_ms());
	navigate_view(&v);
	if (!v.set.aprs) {		// (Tropo keeps no stations' positions until it is told to: the maps here draw them)
		v.set.aprs = true;
		navigate_set_settings(&v.set);
	}
}

void app_wx_sources(void)
{
#if KD_SUPREME
	// A weather meter's readings come down the cable, from the tablet or computer it talks to
	weather_set_sources(true, app_wx_mode(), S.call);
#elif KD_TBEAM1W
	// No weather meter of its own: the APRS weather stations heard, the nearest (a Tropo Pi's Kestrel among them)
	weather_set_sources(false, app_wx_mode(), S.call);
#else
	// The T-Deck's own Kestrel DROP when it is on (kestrel.h), or the one of a tablet that is on its cable; and the APRS
	// weather stations heard
	kes_dev_t d;
	kestrel_dev(&d);
	weather_set_sources(d.on || cable_there(), app_wx_mode(), S.call);
#endif
}

bool app_send_wx(void)
{
#if KD_RELAY
	return false;
#elif KD_SUPREME
	return board_beacon_wx();
#elif KD_TBEAM1W
	return false;
#else
	return kestrel_send_wx();
#endif
}

// ---- Time ---------------------------------------------------------------------------------------------------------
static uint32_t t_base, ms_base;

void app_set_time(uint32_t t)
{
	t_base = t;
	ms_base = hw_ms();
}

uint32_t app_time(void) { return t_base ? t_base + (hw_ms() - ms_base) / 1000u : 0; }

bool app_time_ms(uint32_t *t, uint32_t *ms)
{
	if (!t_base)
		return false;
	uint32_t el = hw_ms() - ms_base;
	*t = t_base + el / 1000u;
	*ms = el % 1000u;
	return true;
}

// 2000-01-01 00:00:00 UTC in Unix time
#define UNIX_2000 946684800ull

bool app_time_from_phone(uint64_t unix_ms)
{
	// a GPS that has the time is the better clock, and sets it again every second anyway
	if ((G.present && G.fix) || unix_ms / 1000u <= UNIX_2000 + 800000000ull || unix_ms / 1000u > UNIX_2000 + 0xFFFFFFFFull)
		return false;
	t_base = (uint32_t)(unix_ms / 1000u - UNIX_2000);
	ms_base = hw_ms() - (uint32_t)(unix_ms % 1000u);
	return true;
}

void app_local(uint32_t t, int *h, int *m)
{
	int32_t q = nav_nz_utc_q(t);	// quarter hours
	int64_t lt = (int64_t)t + (int64_t)q * 900;
	uint32_t sod = (uint32_t)(lt % 86400);
	*h = (int)(sod / 3600);
	*m = (int)(sod / 60 % 60);
}

void app_fmt_time(uint32_t t, char *b, int n)
{
	if (!t) {
		snprintf(b, (size_t)n, "--:--");
		return;
	}
	int h, m;
	app_local(t, &h, &m);
	snprintf(b, (size_t)n, "%02d:%02d", h, m);
}

void app_fmt_ago(uint32_t ms, char *b, int n)
{
	uint32_t s = (hw_ms() - ms) / 1000u;
	if (s < 60)
		snprintf(b, (size_t)n, "%lus ago", (unsigned long)s);
	else if (s < 3600)
		snprintf(b, (size_t)n, "%lu min ago", (unsigned long)(s / 60));
	else if (s < 86400)
		snprintf(b, (size_t)n, "%luh ago", (unsigned long)(s / 3600));
	else
		snprintf(b, (size_t)n, "%lud ago", (unsigned long)(s / 86400));
}

// ---- Formatting ---------------------------------------------------------------------------------------------------
void fmt_dist(char *b, int n, uint32_t m)
{
	if (m < 1000)
		snprintf(b, (size_t)n, "%lu m", (unsigned long)m);
	else if (m < 100000)
		snprintf(b, (size_t)n, "%lu.%lu km", (unsigned long)(m / 1000), (unsigned long)(m % 1000 / 100));
	else
		snprintf(b, (size_t)n, "%lu km", (unsigned long)(m / 1000));
}

// How far it is as the crow flies, in meters, and which way one sets off. Nearby the navigation's own way of reckoning, which has the ground
// flat; further off than a few degrees over the globe
uint32_t app_way(int32_t lat0, int32_t lon0, int32_t lat, int32_t lon, uint16_t *deg)
{
	int64_t dx = (int64_t)lon - lon0;
	dx += dx > 1800000000 ? -3600000000LL : dx < -1800000000 ? 3600000000LL : 0;
	if (llabs((int64_t)lat - lat0) < 30000000 && llabs(dx) < 30000000 && llabs((int64_t)lon - lon0) < 30000000) {
		*deg = nav_bearing(lat0, lon0, lat, lon);
		return nav_distance_m(lat0, lon0, lat, lon);
	}
	const float r = (float)(M_PI / 180.0 / 1e7), a = (float)lat0 * r, b = (float)lat * r, d = (float)dx * r;
	const float u = sinf((b - a) / 2), w = sinf(d / 2), h = u * u + cosf(a) * cosf(b) * w * w;
	const float t = atan2f(sinf(d) * cosf(b), cosf(a) * sinf(b) - sinf(a) * cosf(b) * cosf(d)) * (float)(180.0 / M_PI);
	*deg = (uint16_t)lroundf(t < 0 ? t + 360.0f : t) % 360u;
	return (uint32_t)(2.0f * 6371000.0f * asinf(sqrtf(h < 1 ? h : 1)));
}

void fmt_bearing(char *b, int n, uint16_t deg)
{
	nav_view_t v;
	navigate_view(&v);
	if (v.set.magnetic) {
		int d = ((int)deg - v.set.variation + 360) % 360;
		snprintf(b, (size_t)n, "%03d" DEG "M", d);
	} else {
		snprintf(b, (size_t)n, "%03d" DEG, deg % 360);
	}
}

void fmt_latlon(char *b, int n, int32_t lat, int32_t lon)
{
	snprintf(b, (size_t)n, "%c%ld.%05ld %c%ld.%05ld", lat < 0 ? 'S' : 'N', labs(lat) / 10000000,
		 labs(lat) % 10000000 / 100, lon < 0 ? 'W' : 'E', labs(lon) / 10000000, labs(lon) % 10000000 / 100);
}
