// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: the amateur satellites, as Tropo Pi has them. Which there are, with what each has on the air; when they pass
// over where you are, across what part of the sky, and what Doppler does to their frequencies (sats.c works that out); the ten
// that the radio holds, given to it down the cable; and the radio told to follow one, by a finger or by itself as each rises
// (dm32_sat.c). Following one is the radio's own work: it corrects both frequencies as the satellite goes, and sends nothing
#include "dmapp.h"
#include "sats.h"
#include "photo.h"
#include "../wspr.h"
#include "navigate/nav_nz.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEN DM_SATS_MAX
#define OLD_S (14 * 86400.0)		// elements this old: said, as the passes may be minutes out,
#define TOO_OLD_S (30 * 86400.0)	// ... and the radio is given none that are older
#define RETRY_MS 60000u			// a satellite that the radio wouldn't follow is tried again after this
#define ORDER_MS 15000u

// ---- What is kept: the ten, frequencies of your own, how it is set -------------------------------------------------
#define CFG_VERSION 1
static struct {
	uint16_t version;
	uint8_t self;			// the radio goes to each as it rises, and back when it sets
	uint8_t low;			// passes that top out lower than this many degrees don't count
	uint8_t seg, nten, nown, spare;
	struct { char id[16], mode[8]; } ten[TEN];
	struct { char id[16]; uint32_t up, down; uint16_t tone, spare; } own[TEN];
} cfg;
static void cfg_save(void) { hw_kv_set("dmsat", &cfg, sizeof(cfg)); }

static void cfg_load(void)
{
	if (hw_kv_get("dmsat", &cfg, sizeof(cfg)) && cfg.version == CFG_VERSION && cfg.nten <= TEN && cfg.nown <= TEN && cfg.low <= 45)
		return;
	memset(&cfg, 0, sizeof(cfg));
	cfg.version = CFG_VERSION;
	cfg.low = 10;
	static const char *const first[] = { "ISS", "SO-50", "AO-91", "AO-123", "PO-101", "RS95S", "CAS-3H" };	// (Tropo Pi's: the FM repeaters)
	for (size_t i = 0; i < sizeof(first) / sizeof(first[0]); i++) {
		snprintf(cfg.ten[i].id, sizeof(cfg.ten[i].id), "%s", first[i]);
		snprintf(cfg.ten[i].mode, sizeof(cfg.ten[i].mode), "fm");
		cfg.nten++;
	}
}

static void id_of(int sat, char id[16])
{
	sat_t s;
	(void)sats_get(sat, &s);
	if (s.k)
		snprintf(id, 16, "%s", s.k->id);
	else
		snprintf(id, 16, "#%u", (unsigned)s.norad);
}

static int sat_of(const char *id) { return id[0] == '#' ? sats_of((uint32_t)strtoul(id + 1, NULL, 10)) : sats_named(id); }

static int ten_of(int sat)
{
	char id[16];
	id_of(sat, id);
	for (int i = 0; i < cfg.nten; i++)
		if (!strcmp(cfg.ten[i].id, id))
			return i;
	return -1;
}

static int own_of(int sat)
{
	char id[16];
	id_of(sat, id);
	for (int i = 0; i < cfg.nown; i++)
		if (!strcmp(cfg.own[i].id, id))
			return i;
	return -1;
}

#define MODES 9
static int modes_of(int sat, sat_mode_t *m)	// your own frequencies for it first
{
	const int o = own_of(sat);
	int n = 0;
	if (o >= 0)
		m[n++] = (sat_mode_t){ .kind = SK_FM, .id = "mine", .label = "Your own frequencies", .up = cfg.own[o].up, .down = cfg.own[o].down,
				       .tone = cfg.own[o].tone, .inv = -1 };
	return n + sats_modes(sat, m + n, MODES - n);
}

static bool two_way(const sat_mode_t *m) { return m->up && m->down; }

static int mode_used(int sat, const sat_mode_t *m, int n)	// the one it has in the ten, or else the likeliest. -1: none with a frequency
{
	const int t = ten_of(sat);
	for (int i = 0; t >= 0 && i < n; i++)
		if (!strcmp(m[i].id, cfg.ten[t].mode))
			return i;
	for (int i = 0; i < n; i++)
		if (two_way(&m[i]))
			return i;
	for (int i = 0; i < n; i++)
		if (m[i].down)
			return i;
	return -1;
}

// ---- Words --------------------------------------------------------------------------------------------------------
static void mhz(char *b, size_t n, double hz, bool fine)	// "145.850", "436.7951": fine, always the fourth figure
{
	const uint64_t h = (uint64_t)(hz / 100 + 0.5);
	if (fine || h % 10)
		snprintf(b, n, "%u.%04u", (unsigned)(h / 10000), (unsigned)(h % 10000));
	else
		snprintf(b, n, "%u.%03u", (unsigned)(h / 10000), (unsigned)(h % 10000 / 10));
}

static void span(char *b, size_t n, uint64_t lo, uint64_t hi)
{
	mhz(b, n, (double)lo, false);
	if (hi) {
		const size_t k = strlen(b);
		snprintf(b + k, n - k, " to ");
		mhz(b + k + 4, n - k - 4, (double)hi, false);
	}
}

static void freq_line(char *b, size_t n, const sat_mode_t *m)	// a mode in one line, for a row
{
	char u[32], d[32];
	span(u, sizeof(u), m->up, 0);
	span(d, sizeof(d), m->down, 0);
	if (m->up && m->up == m->down)
		snprintf(b, n, "%s both ways", u);
	else
		snprintf(b, n, "%s%s%s%s%s", m->down ? "Listen " : "", m->down ? d : "", m->up && m->down ? ", " : "", m->up ? "send " : "", m->up ? u : "");
}

static const char *compass(float az)
{
	static const char *const to[16] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
	return to[(int)(az / 22.5f + 0.5f) & 15];
}

static void in_text(char *b, size_t n, double s)	// "23 min", "1 h 40 min"
{
	const int m = (int)(s / 60 + 0.5);
	if (s < 50)
		snprintf(b, n, "a moment");
	else if (m < 90)
		snprintf(b, n, "%d min", m);
	else
		snprintf(b, n, "%d h %02d min", m / 60, m % 60);
}

static uint32_t there(double t)		// seconds since 2000 by the clock there
{
	const uint32_t u = (uint32_t)(t - 946684800.0);
	return u + (uint32_t)(nav_nz_utc_q(u) * 900);
}

static void clock_text(char *b, size_t n, double t, bool day)	// "18:42", and with its day when that isn't today
{
	static const char *const week[7] = { "Sat", "Sun", "Mon", "Tue", "Wed", "Thu", "Fri" };
	const uint32_t w = there(t + 30);
	uint32_t today;
	const bool other = day && local_now(&today) && w / 86400u != today / 86400u;
	snprintf(b, n, "%s%s%02u:%02u", other ? week[w / 86400u % 7] : "", other ? " " : "", (unsigned)(w % 86400u / 3600u), (unsigned)(w / 60u % 60u));
}

static void age_text(char *b, size_t n, double s)
{
	if (s < 36 * 3600.0)
		snprintf(b, n, "%d h old", s > 0 ? (int)(s / 3600) : 0);
	else
		snprintf(b, n, "%.1f days old", s / 86400);
}

static void name_of(uint32_t norad, char *b, size_t n)
{
	sat_t s;
	const int i = sats_of(norad);
	if (i >= 0 && sats_get(i, &s))
		snprintf(b, n, "%s", s.name);
	else
		snprintf(b, n, norad ? "#%u" : "a satellite", (unsigned)norad);
}

// ---- The radio's side ---------------------------------------------------------------------------------------------
static dm_sats_t Q;			// as it was at the last turn of the loop
static bool ready(void) { return dm_now()->state == DM_READY; }
static const dm_sat_t *held(uint32_t norad)
{
	for (int i = 0; i < Q.n && norad; i++)
		if (Q.sat[i].norad == norad)
			return &Q.sat[i];
	return NULL;
}

static bool in_bands(uint64_t hz) { return (hz >= 144000000u && hz <= 148000000u) || (hz >= 430000000u && hz <= 440000000u); }

// Can the radio be given this one, with this mode's frequencies? NULL: it can
static const char *why_not(const sat_t *s, const sat_mode_t *m)
{
	const double now = sats_now();
	if (!m || !two_way(m))
		return "It has no uplink and downlink to give the radio";
	if (m->kind != SK_FM && m->kind != SK_DIGI)
		return "It isn't FM: the radio follows them in FM";
	if (!in_bands(m->up) || !in_bands(m->down))
		return "A frequency outside the radio's 2 m and 70 cm";
	if (!s->norad)
		return "It has no catalog number yet";
	if (!s->has)
		return "There are no elements for it here";
	if (now && now - s->epoch > TOO_OLD_S)
		return "Its elements are over 30 days old";
	return NULL;
}

static const char *status_text(void)
{
	return Q.status == DMSAT_VISIBLE ? "In view: corrected for Doppler" : Q.status == DMSAT_BELOW ? "Below the horizon: it waits there" :
	       "The radio needs its GPS fix for it";
}

static void shift_text(char *b, size_t n, uint32_t is, uint32_t was)	// "436.8031 MHz (+8.1 kHz)"
{
	mhz(b, n, is, true);
	const size_t k = strlen(b);
	const int d = (int)is - (int)was;
	if (was && d)
		snprintf(b + k, n - k, " MHz (%s%d.%d kHz)", d < 0 ? T_MINUS : "+", abs(d) / 1000, abs(d) % 1000 / 100);
	else
		snprintf(b + k, n - k, " MHz");
}

// What the radio is following, with what Doppler has made of its frequencies; and how a start or a stop goes
static void following_card(int stop_id)
{
	char b[80], f[48], name[32];
	const bool on = ready() && Q.tracking, asking = ready() && Q.ask == DMSA_STARTING && !Q.tracking;
	if (!on && !asking)
		return;
	name_of(on ? Q.norad : Q.ask_norad, name, sizeof(name));
	const int x = UI_SIDE, y = ui_y(), h = on ? 262 : 92;
	d_round(x, y, UI_W, h, 20, on && Q.status == DMSAT_VISIBLE ? d_mix(th.card, th.ok, 5) : th.card);
	d_icon(IC_HANDHELD, 48, x + 20, y + 20, th_night ? th.fg : th.acc);
	snprintf(b, sizeof(b), on ? "Following %s" : "Asking it to follow %s", name);
	d_text_fit(&f34b, x + 88, y + 22, UI_W - 108, b, th.fg);
	if (on) {
		const dm_sat_t *s = held(Q.norad);
		const dm_radio_t *r = &dm_now()->radio;
		shift_text(f, sizeof(f), r->rx_hz, s ? s->rx_hz : 0);
		snprintf(b, sizeof(b), "Listen %s", f);
		ui_text(&f28, x + 22, y + 80, UI_W - 44, b, th.fg);
		shift_text(f, sizeof(f), r->tx_hz, s ? s->tx_hz : 0);
		snprintf(b, sizeof(b), "Send %s", f);
		ui_text(&f28, x + 22, y + 114, UI_W - 44, b, th.fg);
		d_text_fit(&f24, x + 22, y + 150, UI_W - 44, status_text(), Q.status == DMSAT_NOWHERE ? th.warn : th.dim);
		ui_button(stop_id, 0, x + 16, y + 188, UI_W - 32, 62, IC_STOP, Q.ask == DMSA_STOPPING ? "Stopping" : "Stop following", B_PLAIN,
			  Q.ask == DMSA_STOPPING);
	}
	ui_space(h + 12);
}

static void went_wrong(void)		// the last start or stop
{
	if (ready() && Q.ask == DMSA_FAILED && Q.why[0] && !Q.tracking)
		dm_notice(IC_WARN, "The radio isn't following it", Q.why, true);
}

// ---- Where it is for ----------------------------------------------------------------------------------------------
enum { AT_NOWHERE, AT_P4, AT_RADIO, AT_LAST };
static uint8_t at_from;
static int32_t at_lat, at_lon;
static void place_poll(void)
{
	nav_view_t v;
	const dm_nav_t *n = &dm_now()->nav;
	double alt = 0;
	if (here(&v)) {
		at_from = AT_P4;
		at_lat = v.pos.lat;
		at_lon = v.pos.lon;
		alt = v.pos.alt_m > -500 && v.pos.alt_m < 9000 ? v.pos.alt_m : 0;
	} else if (ready() && n->known && (n->flags & DMN_FIX)) {
		at_from = AT_RADIO;
		at_lat = n->lat;
		at_lon = n->lon;
		alt = n->alt_m != INT16_MIN ? n->alt_m : 0;
	} else if (P4.lat || P4.lon) {
		at_from = AT_LAST;
		at_lat = P4.lat;
		at_lon = P4.lon;
	} else {
		at_from = AT_NOWHERE;
		sats_nowhere();
		return;
	}
	sats_from(at_lat / 1e7, at_lon / 1e7, alt, cfg.low);
}

static void place_text(char *b, size_t n)
{
	char g[8];
	wspr_locator(at_lat, at_lon, g);
	snprintf(b, n, at_from == AT_NOWHERE ? "No GPS fix yet" : at_from == AT_LAST ? "For %s, the last place" : at_from == AT_RADIO ?
		 "For %s, by the DM-32's GPS" : "For %s, by the P4's GPS", g);
}

// ---- By itself ----------------------------------------------------------------------------------------------------
enum { AU_OFF, AU_NO_RADIO, AU_FIRMWARE, AU_NO_FIX, AU_NO_TIME, AU_NOTHING, AU_WATCHING, AU_FOLLOWING, AU_MANUAL, AU_BUSY, AU_STOPPED };
static struct {
	uint8_t state;
	uint8_t n;			// so many of the radio's are watched for
	uint32_t norad;			// the one that is said something of
	double los;
	uint32_t owned;			// the one it has the radio follow, or has taken over: it ends that when it sets
	uint32_t skip[TEN];		// passes that their owner stopped: left alone until they are over
	struct { uint32_t norad, ms; } again[TEN];	// ones the radio wouldn't follow
	uint32_t seen;			// how the last ask went, looked at
	uint32_t stop_ms;		// it was asked to stop one that had set
} au;

static float height_of(uint32_t norad)	// degrees over the horizon now, below 0 under it. NAN: nobody knows
{
	static sat_rec_t r;
	static uint32_t of, serial;
	static bool ok;
	sats_state_t st;
	sat_place_t p;
	sat_look_t l;
	sats_state(&st);
	if (of != norad || serial != st.serial) {
		of = norad;
		serial = st.serial;
		ok = sats_rec(sats_of(norad), &r);
	}
	return ok && sats_place(&p) && sats_now() && sat_look(&r, &p, sats_now(), &l) ? l.el : NAN;
}

static bool in_list(const uint32_t *l, uint32_t norad)
{
	for (int i = 0; i < TEN && norad; i++)
		if (l[i] == norad)
			return true;
	return false;
}

static void self_poll(void)
{
	const double t = sats_now();
	if (!cfg.self) {
		memset(&au, 0, sizeof(au));
		return;
	}
	if (!ready()) {
		au.state = AU_NO_RADIO;
		au.owned = 0;
		return;
	}
	if (Q.said && (!Q.built || !Q.can)) {
		au.state = AU_FIRMWARE;
		return;
	}
	if (!Q.known || Q.ask == DMSA_STARTING || Q.ask == DMSA_STOPPING || Q.load == DMSL_GOING)
		return;				// something is on its way: as it was, until that is over
	au.norad = 0;
	if (Q.ask_serial != au.seen) {
		au.seen = Q.ask_serial;
		if (Q.ask == DMSA_FAILED && Q.ask_self) {
			int k = 0;
			for (int i = 0; i < TEN; i++)
				if (au.again[i].norad == Q.ask_norad || (!au.again[i].norad && au.again[k].norad))
					k = i;
			au.again[k].norad = Q.ask_norad;
			au.again[k].ms = hw_ms() + RETRY_MS;
		}
	}
	if (!(dm_now()->nav.flags & DMN_FIX)) {
		au.state = AU_NO_FIX;
		return;
	}
	if (!t) {
		au.state = AU_NO_TIME;
		return;
	}
	uint32_t best = 0, stopped = 0;
	double best_los = 0;
	float best_top = -1;
	au.n = 0;
	for (int i = 0; i < Q.n; i++) {
		const uint32_t norad = Q.sat[i].norad;
		const int sat = sats_of(norad);
		sat_t s;
		sat_pass_t p;
		if (!Q.sat[i].rx_hz || sat < 0 || !sats_get(sat, &s) || !s.has || fabs(t - s.epoch) > TOO_OLD_S)
			continue;
		au.n++;
		const bool up = sats_next(sat, &p) == SN_PASS && p.aos <= t && p.los > t;
		if (!up) {
			for (int k = 0; k < TEN; k++)
				if (au.skip[k] == norad)
					au.skip[k] = 0;		// (its next pass is a new one)
			continue;
		}
		if (in_list(au.skip, norad)) {
			stopped = norad;
			continue;
		}
		bool wait = false;
		for (int k = 0; k < TEN; k++)
			wait |= au.again[k].norad == norad && (int32_t)(hw_ms() - au.again[k].ms) < 0;
		if (!wait && p.top > best_top) {
			best = norad;
			best_top = p.top;
			best_los = p.los;
		}
	}
	if (Q.tracking) {
		const uint32_t it = Q.norad;
		const float el = it ? height_of(it) : NAN;
		if (au.owned != it)		// (another one picked, by a finger or on the radio)
			au.owned = 0;
		if (!au.owned && el >= 0)
			au.owned = it;
		au.norad = it;
		au.state = au.owned ? AU_FOLLOWING : AU_MANUAL;
		sat_pass_t p;
		au.los = au.owned && sats_next(sats_of(it), &p) == SN_PASS && p.aos <= t ? p.los : 0;
		if (au.owned && el < -1 && hw_ms() - au.stop_ms > RETRY_MS / 2) {	// (it may not hear, as the radio may be sending)
			au.stop_ms = hw_ms();
			dm32_sat_stop(true);
		}
		return;
	}
	au.stop_ms = hw_ms() - RETRY_MS;
	if (au.owned) {				// stopped, and still up: not by this. That pass is left alone
		int k = 0;
		while (k < TEN - 1 && au.skip[k])
			k++;
		if (height_of(au.owned) >= 0)
			au.skip[k] = au.owned;
		au.owned = 0;
		return;
	}
	au.state = !au.n ? AU_NOTHING : stopped && !best ? AU_STOPPED : AU_WATCHING;
	au.norad = best ? best : stopped;
	if (!best)
		return;
	dm_tv_t tv;
	dm_say_t say;
	dm32_tv(&tv);
	dm32_say(&say);
	if (dmx_going(tv.tx) || dmx_going(say.tx)) {
		au.state = AU_BUSY;
		return;
	}
	au.los = best_los;
	dm32_sat_track(best, true);
}

static void self_text(char *b, size_t n)
{
	char name[32], w[16];
	name_of(au.norad, name, sizeof(name));
	switch (au.state) {
	case AU_NO_RADIO: snprintf(b, n, "Waits for the DM-32"); break;
	case AU_FIRMWARE: snprintf(b, n, "The radio needs an update"); break;
	case AU_NO_FIX: snprintf(b, n, "Waits for its GPS fix"); break;
	case AU_NO_TIME: snprintf(b, n, "Waits for the time"); break;
	case AU_NOTHING: snprintf(b, n, "Nothing in the radio yet"); break;
	case AU_FOLLOWING:
		clock_text(w, sizeof(w), au.los, false);
		snprintf(b, n, au.los ? "On %s until %s" : "On %s until it sets", name, w);
		break;
	case AU_MANUAL: snprintf(b, n, "%s picked by hand", name); break;
	case AU_BUSY: snprintf(b, n, "Waits: the radio is busy"); break;
	case AU_STOPPED: snprintf(b, n, "%s stopped: left alone", name); break;
	case AU_WATCHING: snprintf(b, n, "Watches for %d of them", au.n); break;
	default: snprintf(b, n, "Follows each as it rises"); break;
	}
}

// ---- Every satellite ----------------------------------------------------------------------------------------------
static scr_t list, one, ten, keps, mine;
static int sat = -1;			// the one whose page is up
enum { L_SEG = 1, L_SAT = 10, L_SELF, L_TEN, L_KEPS, L_STOP, L_HOW };
enum { SEG_FM, SEG_LINEAR, SEG_DIGI, SEG_PICS, SEG_ALL, SEGS };
static const char *const seg_name[SEGS] = { "FM", "Linear", "Packet", "Pictures", "All" };
static EXT_BSS struct { int sat; double at; } order[SATS_SETS + 100];
static int norder, nlisted;
static uint32_t order_ms;
static bool settling;			// some of them are being worked out: they are put in order once all are

static bool in_seg(int s)
{
	sat_mode_t m[MODES];
	const int n = modes_of(s, m);
	for (int i = 0; i < n; i++) {
		const int k = m[i].kind;
		if (cfg.seg == SEG_ALL || (cfg.seg == SEG_FM && k == SK_FM) || (cfg.seg == SEG_LINEAR && k == SK_LINEAR) ||
		    (cfg.seg == SEG_DIGI && k == SK_DIGI) || (cfg.seg == SEG_PICS && (k == SK_SSTV || k == SK_SSDV)))
			return true;
	}
	return false;
}

static int by_time(const void *a, const void *b)
{
	const double x = ((const typeof(order[0]) *)a)->at, y = ((const typeof(order[0]) *)b)->at;
	return x < y ? -1 : x > y ? 1 : ((const typeof(order[0]) *)a)->sat - ((const typeof(order[0]) *)b)->sat;
}

static void put_in_order(void)
{
	static EXT_BSS int o[SATS_SETS];
	norder = 0;
	for (int i = 0; i < sats_known(); i++)
		if (in_seg(i))
			order[norder++].sat = i;
	nlisted = norder;
	const int n = cfg.seg == SEG_ALL ? sats_others(o, SATS_SETS) : 0;
	for (int i = 0; i < n; i++)
		order[norder++].sat = o[i];
	for (int i = 0; i < norder; i++) {
		sat_pass_t p;
		const int how = sats_next(order[i].sat, &p);
		order[i].at = how == SN_PASS ? p.aos : how == SN_WORKING ? 9e12 : how == SN_NONE ? 9.1e12 : 9.2e12;
	}
	qsort(order, (size_t)nlisted, sizeof(order[0]), by_time);
	qsort(order + nlisted, (size_t)(norder - nlisted), sizeof(order[0]), by_time);
	order_ms = hw_ms();
	settling = sats_waiting() > 0;
}

static void pass_row(int s, bool other)
{
	char v[32] = "", sub[80], w[16];
	sat_t t;
	sat_pass_t p;
	(void)other;
	(void)sats_get(s, &t);
	const double now = sats_now();
	const int how = sats_next(s, &p);
	switch (how) {
	case SN_PASS:
		if (p.aos <= now) {
			in_text(w, sizeof(w), p.los - now);
			snprintf(v, sizeof(v), "Up now");
			snprintf(sub, sizeof(sub), "Top %.0f" DEG " in the %s, sets in %s", (double)p.top, compass(p.az1), w);
		} else {
			char c[16];
			in_text(w, sizeof(w), p.aos - now);
			clock_text(c, sizeof(c), p.aos, true);
			snprintf(v, sizeof(v), "in %s", w);
			snprintf(sub, sizeof(sub), "%s from %s, top %.0f" DEG " %s", c, compass(p.az0), (double)p.top, compass(p.az1));
		}
		break;
	case SN_WORKING: snprintf(sub, sizeof(sub), "Working its passes out"); break;
	case SN_NONE:
		if (cfg.low)
			snprintf(sub, sizeof(sub), "No pass of %d" DEG " or more in the next day", cfg.low);
		else
			snprintf(sub, sizeof(sub), "No pass in the next day");
		break;
	case SN_NO_SET: snprintf(sub, sizeof(sub), t.norad ? "No elements for it here" : "No elements published yet"); break;
	case SN_BAD_SET: snprintf(sub, sizeof(sub), "Its elements don't read"); break;
	case SN_HIGH: snprintf(sub, sizeof(sub), "A high orbit: not worked out here"); break;
	case SN_NOWHERE: snprintf(sub, sizeof(sub), "Waiting for a GPS fix"); break;
	default: snprintf(sub, sizeof(sub), "The time isn't known yet"); break;
	}
	const bool ours = ten_of(s) >= 0, now_on = ready() && Q.tracking && Q.norad == t.norad;
	ui_row(L_SAT, s, &(row_t){ .icon = ours ? IC_HANDHELD : IC_SATELLITE, .label = t.name, .value = v, .sub = sub, .flags = R_NEXT,
				   .color = now_on ? th.ok : ours ? 0 : th.dim });
}

static void segments(void)
{
	int w[SEGS], all = 0;
	for (int i = 0; i < SEGS; i++)
		all += w[i] = d_textw(&f24, seg_name[i]) + 28;
	const int y = ui_y(), gap = (UI_W - all) / (SEGS - 1);
	for (int i = 0, x = UI_SIDE; i < SEGS; x += w[i] + gap, i++) {
		const bool on = cfg.seg == i;
		d_round(x, y, w[i], 68, 34, on ? th.acc : ui_down(L_SEG + i, 0) ? th.press : th.card);
		d_text(&f24, x + 14, y + 20, seg_name[i], on ? th.accfg : th.fg);
		ui_zone(L_SEG + i, 0, x - gap / 2, y - 4, w[i] + gap, 76, 0);
	}
	ui_space(68 + 12);
}

static void sets_text(char *b, size_t n, bool *warn)	// how the elements are, in a few words
{
	sats_state_t st;
	const double now = sats_now();
	sats_state(&st);
	*warn = !st.sets || (now && now - st.newest > OLD_S);
	if (st.state == SATS_READING && !st.sets)
		snprintf(b, n, "Reading");
	else if (!st.sets)
		snprintf(b, n, "None yet");
	else if (now)
		age_text(b, n, now - st.newest);
	else
		snprintf(b, n, "%d", st.sets);
}

static void list_draw(scr_t *s)
{
	(void)s;
	char b[96], v[32];
	bool warn;
	sats_state_t st;
	sats_state(&st);
	following_card(L_STOP);
	went_wrong();
	ui_card();
	self_text(b, sizeof(b));
	ui_row(L_SELF, 0, &(row_t){ .icon = IC_REFRESH, .label = "Tune by itself", .sub = b, .flags = (uint16_t)(R_SWITCH | (cfg.self ? R_ON : 0)) });
	int in = 0;
	for (int i = 0; i < cfg.nten; i++) {
		sat_t t;
		in += sat_of(cfg.ten[i].id) >= 0 && sats_get(sat_of(cfg.ten[i].id), &t) && held(t.norad);
	}
	snprintf(v, sizeof(v), "%d chosen", cfg.nten);
	if (!ready())
		snprintf(b, sizeof(b), "Given to it once it is on its cable");
	else if (Q.load == DMSL_GOING)
		snprintf(b, sizeof(b), "Going to the radio: %d%%", Q.pct);
	else if (!Q.known)
		snprintf(b, sizeof(b), "%s", Q.built || !Q.said ? "Asking what it holds" : "Its Tropo needs an update");
	else
		snprintf(b, sizeof(b), in == cfg.nten && in ? "All in the radio" : in ? "%d of them in the radio" : "None of them in the radio yet", in);
	ui_row(L_TEN, 0, &(row_t){ .icon = IC_HANDHELD, .label = "The radio's ten", .value = v, .sub = b, .flags = R_NEXT });
	sets_text(v, sizeof(v), &warn);
	place_text(b, sizeof(b));
	ui_row(L_KEPS, 0, &(row_t){ .icon = IC_LOCATE, .label = "Elements", .value = v, .sub = b, .flags = (uint16_t)(R_NEXT | (warn ? R_WARN : 0)) });
	ui_card_end();
	if (!st.sets && st.state != SATS_READING) {
		dm_notice(IC_SATELLITE, "No elements of their orbits yet", "Without them nobody can say when they pass. AMSAT publishes them each day as a "
			  "small file: it comes in from the card, or from your phone.", true);
		static const char *const one_b[1] = { "How to put them in" };
		ui_buttons(L_HOW, one_b, NULL, 1, 0);
	}
	segments();
	const int w = sats_waiting();
	if (w > 2 && settling) {
		snprintf(b, sizeof(b), "Working out their passes: %d to go", w);
		ui_note(b);
	}
	ui_card();
	for (int i = 0; i < norder; i++) {
		if (i == nlisted) {
			ui_card_end();
			ui_head("Elements only");
			ui_card();
		}
		if (!ui_visible(ui_y(), 118))		// (as tall as it would be: only those on the screen are worded)
			ui_row(L_SAT, order[i].sat, &(row_t){ .icon = IC_SATELLITE, .label = "", .sub = ".", .flags = R_NEXT });
		else
			pass_row(order[i].sat, i >= nlisted);
	}
	ui_card_end();
	snprintf(b, sizeof(b), "Frequencies and tones: AMSAT's pages as they were on %s.", sats_as_of());
	ui_note(b);
	ui_note("Which of them are working changes from day to day: status.amsat.org says. Look there before you send.");
}

static void self_on(void *c)
{
	(void)c;
	cfg.self = 1;
	cfg_save();
	self_poll();
}

static void sat_open(int s);
static void list_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id >= L_SEG && id < L_SEG + SEGS) {
		cfg.seg = (uint8_t)(id - L_SEG);
		cfg_save();
		put_in_order();
		return;
	}
	switch (id) {
	case L_SAT: sat_open(arg); break;
	case L_SELF:
		if (cfg.self) {
			cfg.self = 0;
			cfg_save();
			self_poll();
		} else {
			ui_confirm("Tune by itself? When one of the satellites in the radio rises, the radio leaves the channel it is on and goes to "
				   "the satellite. When that sets it comes back. It needs the radio's GPS fix, and the USB port on: this app open, "
				   "or the port left on.", "Turn on", false, self_on, NULL);
		}
		break;
	case L_TEN: ui_push(&ten); break;
	case L_KEPS:
	case L_HOW: ui_push(&keps); break;
	case L_STOP: dm32_sat_stop(false); break;
	default: break;
	}
}

static void often(void)			// what these show moves with the time, with the radio, and as passes are worked out
{
	static uint32_t t, seen;
	sats_state_t st;
	sats_state(&st);
	if (st.serial != seen ? hw_ms() - t > 200u : hw_ms() - t > 1000u) {
		seen = st.serial;
		t = hw_ms();
		ui_dirty();
	}
}

static void list_tick(scr_t *s)
{
	(void)s;
	if ((settling && !sats_waiting()) || (hw_ms() - order_ms > (settling ? 4000u : ORDER_MS) && ui_idle_ms() > 3000u))
		put_in_order();
	often();
}
static void list_show(scr_t *s) { (void)s; dm32_watch(DMW_SATS); put_in_order(); }

// ---- One of them --------------------------------------------------------------------------------------------------
enum { O_TRACK = 1, O_STOP, O_TEN, O_PASS, O_MINE };
#define LOOKS 25
static struct {
	bool ok;			// there is a pass to draw
	sat_pass_t p;
	sat_look_t l[LOOKS];		// along it
	sat_look_t at[5];		// where it rises, half way up, at its top, half way down, and sets
	double t[5];
} arc;
static double pick;			// the pass that is shown rises about then; 0: the next one
static sat_rec_t rec;
static bool rec_ok, now_ok;
static sat_look_t now_at;
static uint32_t rec_serial;

static void arc_of(const sat_pass_t *p)
{
	sat_place_t at;
	if (arc.ok && fabs(arc.p.aos - p->aos) < 1 && fabs(arc.p.los - p->los) < 1)
		return;
	arc.p = *p;
	arc.ok = rec_ok && sats_place(&at);
	for (int i = 0; i < LOOKS && arc.ok; i++)
		arc.ok = sat_look(&rec, &at, p->aos + (p->los - p->aos) * i / (LOOKS - 1), &arc.l[i]);
	const double t[5] = { p->aos, (p->aos + p->tca) / 2, p->tca, (p->tca + p->los) / 2, p->los };
	for (int i = 0; i < 5 && arc.ok; i++) {
		arc.t[i] = t[i];
		arc.ok = sat_look(&rec, &at, t[i], &arc.at[i]);
	}
}

static void one_look(void)		// where it is this second, and which pass is shown
{
	sats_state_t st;
	sat_place_t at;
	sat_pass_t p[SATS_PASSES], next;
	bool all;
	sats_state(&st);
	if (st.serial != rec_serial) {
		rec_serial = st.serial;
		rec_ok = sats_rec(sat, &rec);
	}
	now_ok = rec_ok && !rec.deep && sats_now() && sats_place(&at) && sat_look(&rec, &at, sats_now(), &now_at);
	const int n = sats_passes(sat, p, SATS_PASSES, &all);
	bool found = false;
	for (int i = 0; i < n && pick && !found; i++)
		if (fabs(p[i].aos - pick) < 60) {
			arc_of(&p[i]);
			found = true;
		}
	if (!found) {
		pick = 0;
		if (n)
			arc_of(&p[0]);
		else if (sats_next(sat, &next) == SN_PASS)
			arc_of(&next);
		else
			arc.ok = false;
	}
}

static void on_sky(float az, float el, float cx, float cy, float r, float *x, float *y)
{
	const float a = az * 0.01745329f, d = r * (90 - (el > 0 ? el : 0)) / 90;
	*x = cx + d * sinf(a);
	*y = cy - d * cosf(a);
}

// The sky from below as a map has it: north up, east at the right, the horizon its rim and straight up its middle
static void sky(int x, int y, int size)
{
	const float r = (float)size / 2 - 26, cx = (float)x + (float)size / 2, cy = (float)y + (float)size / 2;
	const uint16_t c = d_mix(th.card, th.dim, 12), line = th_night ? th.fg : th.acc;
	for (int i = 0; i < 3; i++)
		d_ring(cx, cy, r * (float)(3 - i) / 3 + 1, i ? 1.5f : 2.5f, c);
	d_line(cx - r, cy, cx + r, cy, 1.5f, c);
	d_line(cx, cy - r, cx, cy + r, 1.5f, c);
	d_text_c(&f24, (int)cx, (int)(cy - r) - 28, "N", th.dim);
	d_text_c(&f24, (int)cx, (int)(cy + r) + 2, "S", th.dim);
	d_text_c(&f24, (int)(cx + r) + 14, (int)cy - 14, "E", th.dim);
	d_text_c(&f24, (int)(cx - r) - 14, (int)cy - 14, "W", th.dim);
	if (!arc.ok)
		return;
	float px = 0, py = 0, qx, qy;
	for (int i = 0; i < LOOKS; i++) {
		on_sky(arc.l[i].az, arc.l[i].el, cx, cy, r, &qx, &qy);
		if (i)
			d_line(px, py, qx, qy, 5, line);
		px = qx;
		py = qy;
	}
	on_sky(arc.at[0].az, 0, cx, cy, r, &qx, &qy);
	d_disc(qx, qy, 9, th.ok);
	on_sky(arc.at[4].az, 0, cx, cy, r, &qx, &qy);
	d_disc(qx, qy, 9, th.warn);
	if (now_ok && now_at.el >= 0) {
		on_sky(now_at.az, now_at.el, cx, cy, r, &qx, &qy);
		d_disc(qx, qy, 15, th.card);
		d_disc(qx, qy, 12, th_night ? th.fg : RGB(255, 190, 40));
	}
}

static void sky_card(void)
{
	char b[96], w[24], c[16];
	const double now = sats_now();
	const int x = UI_SIDE, y = ui_y(), size = UI_W - 216, h = 408, fx = x + size + 8, fw = UI_W - size - 18;
	d_round(x, y, UI_W, h, 20, th.card);
	sky(x + 2, y + 8, size);
	const sat_pass_t *p = &arc.p;
	for (int i = 0; i < 3; i++) {
		static const char *const what[3] = { "Rises", "At its top", "Sets" };
		clock_text(c, sizeof(c), i == 0 ? p->aos : i == 1 ? p->tca : p->los, false);
		if (i == 1)
			snprintf(b, sizeof(b), "%.0f" DEG " %s", (double)p->top, compass(p->az1));
		else
			snprintf(b, sizeof(b), "%s %s", c, compass(i ? p->az2 : p->az0));
		ui_fact(fx, y + 18 + i * 92, fw, what[i], b, th.fg);
	}
	in_text(w, sizeof(w), p->aos > now ? p->aos - now : p->los - now);
	clock_text(c, sizeof(c), p->aos, true);
	if (p->aos > now)
		snprintf(b, sizeof(b), "In %s, for %.0f min", w, (p->los - p->aos) / 60);
	else
		snprintf(b, sizeof(b), "Up now: sets in %s", w);
	d_text_fit(d_textw(&f34b, b) <= UI_W - 44 ? &f34b : &f28, x + 22, y + 298, UI_W - 44, b, p->aos > now ? th.fg : th_night ? th.fg : th.ok);
	const bool up = now_ok && now_at.el >= 0;
	if (!up)
		snprintf(b, sizeof(b), "%s, %.0f km away at its top", c, (double)p->range);
	else
		for (int i = 0; i < 2; i++) {		// (without the degrees round the compass where there isn't the room for them)
			char az[16] = "";
			if (!i)
				snprintf(az, sizeof(az), " (%.0f" DEG ")", (double)now_at.az);
			snprintf(b, sizeof(b), "%.0f" DEG " up in the %s%s, %.0f km away", (double)now_at.el, compass(now_at.az), az, (double)now_at.range);
			if (d_textw(&f24, b) <= UI_W - 44)
				break;
		}
	d_text_fit(&f24, x + 22, y + 342, UI_W - 44, b, th.dim);
	if (up)
		snprintf(b, sizeof(b), "%s, %s", now_at.rate < 0 ? "Coming nearer" : "Going away", now_at.lit ? "in sunlight" : "in the Earth's shadow");
	else
		snprintf(b, sizeof(b), p->lit ? "In sunlight at its top" : "In the Earth's shadow at its top");
	d_text_fit(&f24, x + 22, y + 372, UI_W - 44, b, th.dim);
	ui_space(h + 12);
}

static void no_pass(void)		// why there is none to draw
{
	sat_pass_t p;
	sat_t s;
	char b[96];
	(void)sats_get(sat, &s);
	switch (sats_next(sat, &p)) {
	case SN_NO_SET:
		dm_notice(IC_SATELLITE, s.norad ? "No elements for it here" : "Nobody has published elements for it", s.norad ?
			  "Without them its passes can't be worked out." : "Its passes can't be worked out until somebody does.", false);
		break;
	case SN_BAD_SET: dm_notice(IC_WARN, "Its elements don't read", NULL, true); break;
	case SN_HIGH: dm_notice(IC_SATELLITE, "It is in a high orbit", "Its passes aren't worked out here: that takes another way of doing it.", false); break;
	case SN_NOWHERE: dm_notice(IC_LOCATE, "Waiting for a GPS fix", "Its passes are for where you are.", false); break;
	case SN_NO_TIME: dm_notice(IC_CLOCK, "The time isn't known yet", "It comes with the GPS.", false); break;
	case SN_NONE:
		snprintf(b, sizeof(b), cfg.low ? "No pass of %d" DEG " or more in the next day" : "No pass in the next day", cfg.low);
		dm_notice(IC_SATELLITE, b, now_ok && now_at.el >= 0 ? "It is over the horizon now, and stays lower than that." : NULL, false);
		break;
	default: dm_notice(IC_CLOCK, "Working its passes out", NULL, false); break;
	}
}

static void track_part(const sat_t *s)	// the radio told to follow it, or why it can't be
{
	const dm_sat_t *h = held(s->norad);
	const bool listed = ten_of(sat) >= 0, mine_ = ready() && Q.tracking && Q.norad == s->norad && s->norad;
	if (mine_) {
		following_card(O_STOP);
		return;
	}
	if (!s->norad || (!h && !listed))
		return;
	const bool can = ready() && Q.built && Q.can && h && h->rx_hz, going = Q.ask == DMSA_STARTING || Q.ask == DMSA_STOPPING;
	const int y = ui_y();
	ui_cut(y);
	ui_button(O_TRACK, 0, UI_SIDE, y, UI_W, 88, IC_HANDHELD, going && Q.ask_norad == s->norad ? "Asking the radio" : "Tune the radio to it", B_MAIN,
		  !can || going);
	ui_space(88 + 12);
	const char *why = !ready() ? "With the DM-32UV on its cable it can be told to follow it." : !Q.said ? "Asking the radio what it can do." : !Q.built ?
			  "The radio's firmware doesn't follow satellites: update Tropo on it." : !Q.can ?
			  "The radio's firmware can't be told to from here yet: update Tropo on it." : !Q.known ? "Asking the radio what it holds." : !h ?
			  "It isn't in the radio yet: load the radio's ten." : !h->rx_hz ? "The radio has no frequencies for it: load the ten again." :
			  h->epoch + 86400u < s->epoch ? "Its elements in the radio are older than these: load the radio's ten to bring them up to date." :
			  "The radio sets both frequencies and the tone, and corrects them for Doppler as it goes. Back on the radio ends it too.";
	ui_note(why);
}

static void mode_card(const sat_t *s, const sat_mode_t *m, int i)
{
	char t[8][160], f[64], g[64];
	int n = 0;
	const int x = UI_SIDE, y = ui_y(), w = UI_W - 44;
	span(f, sizeof(f), m->up, m->up_hi);
	span(g, sizeof(g), m->down, m->down_hi);
	if (m->up && m->up == m->down && !m->up_hi) {
		snprintf(t[n++], sizeof(t[0]), "%s MHz, both ways", f);
	} else {
		if (m->down)
			snprintf(t[n++], sizeof(t[0]), "Listen on %s MHz", g);
		if (m->up)
			snprintf(t[n++], sizeof(t[0]), "Send on %s MHz", f);
	}
	const int big = n;			// (these are what is looked for: larger)
	t[n][0] = 0;
	if (m->kind == SK_FM && m->up)
		snprintf(t[n], sizeof(t[0]), m->tone ? "Tone %u.%u Hz" : "No tone", m->tone / 10, m->tone % 10);
	if (m->mode)
		snprintf(t[n] + strlen(t[n]), sizeof(t[0]) - strlen(t[n]), "%s%s", t[n][0] ? ". " : "", m->mode);
	if (m->inv >= 0 && m->up)
		snprintf(t[n] + strlen(t[n]), sizeof(t[0]) - strlen(t[n]), "%s%s", t[n][0] ? ". " : "", m->inv ? "It turns the band over: send LSB, "
			 "listen on USB" : "It doesn't turn the band over");
	n += t[n][0] != 0;
	if (m->via)
		snprintf(t[n++], sizeof(t[0]), "Via %s", m->via);
	if (m->arm)
		snprintf(t[n++], sizeof(t[0]), "Arm it first: 2 seconds of carrier with %u.%u Hz. On the radio, hold OK while it follows it.", m->arm / 10, m->arm % 10);
	if (m->note)
		snprintf(t[n++], sizeof(t[0]), "%s", m->note);
	const bool up = now_ok && now_at.el >= 0 && !m->up_hi && (m->up || m->down);
	if (up) {
		mhz(f, sizeof(f), m->down ? sat_doppler((double)m->down, now_at.rate, false) : 0, true);
		mhz(g, sizeof(g), m->up ? sat_doppler((double)m->up, now_at.rate, true) : 0, true);
		snprintf(t[n++], sizeof(t[0]), "This moment: %s%s%s%s%s", m->down ? "listen on " : "", m->down ? f : "", m->up && m->down ? ", " : "",
			 m->up ? "send on " : "", m->up ? g : "");
	}
	int h = 62, at[8];
	for (int k = 0; k < n; k++) {
		at[k] = h;
		h += d_wrap(k < big ? &f28 : &f24, 0, 0, w, t[k], 0, 0, false, false) + (k < big ? 2 : 6);
	}
	const int k_ten = ten_of(sat);
	const bool can = two_way(m), in = k_ten >= 0 && !strcmp(cfg.ten[k_ten].mode, m->id);
	const char *why = in ? why_not(s, m) : NULL;
	int why_y = h;
	if (why)
		h += d_wrap(&f24, 0, 0, w, why, 0, 0, false, false) + 6;
	const bool off = !in && why_not(s, m) && (m->kind != SK_FM && m->kind != SK_DIGI);	// (never the radio's: no button for it)
	const int button_y = h + 6;
	h += can && !off ? 84 : 14;
	ui_cut(y);
	if (ui_visible(y, h)) {
		ui_plate(y, h, th.card);
		d_text_fit(&f28, x + 22, y + 18, w, m->label, th_night ? th.fg : th.acc);
		for (int k = 0; k < n; k++)
			d_wrap(k < big ? &f28 : &f24, x + 22, y + at[k], w, t[k], k < big ? th.fg : up && k == n - 1 ? (th_night ? th.fg : th.ok) : th.dim,
			       0, false, true);
		if (why)
			d_wrap(&f24, x + 22, y + why_y, w, why, th.warn, 0, false, true);
		if (can && !off)
			ui_button(O_TEN, i, x + 16, y + button_y, UI_W - 32, 64, in ? IC_CLOSE : IC_ADD, in ? "Take off the radio's ten" : k_ten >= 0 ?
				  "Use this one on the radio" : "Add to the radio's ten", B_PLAIN, false);
	}
	ui_space(h + 12);
}

static void doppler_table(const sat_mode_t *m)
{
	static const char *const at[5] = { "rises", "", "top", "", "sets" };
	char b[48], c[16];
	const int x = UI_SIDE, y = ui_y(), row = 36, h = 56 + 5 * row + 10, c1 = x + UI_W - 22 - (m->up && m->down ? ui_wide() ? 126 : 146 : 0), c2 = x + UI_W - 22;
	ui_cut(y);
	if (ui_visible(y, h)) {
		ui_plate(y, h, th.card);
		if (m->down)
			d_text_r(&f24, m->up ? c1 : c2, y + 16, "Listen", th.dim);
		if (m->up)
			d_text_r(&f24, c2, y + 16, "Send", th.dim);
		for (int i = 0; i < 5; i++) {
			const int ry = y + 52 + i * row;
			clock_text(c, sizeof(c), arc.t[i], false);
			snprintf(b, sizeof(b), "%s %.0f" DEG " %s", c, (double)fmaxf(arc.at[i].el, 0), at[i]);
			d_text_fit(&f24, x + 22, ry, (m->up && m->down ? c1 - 110 : c2 - 110) - x - 30, b, th.fg);
			if (m->down) {
				mhz(b, sizeof(b), sat_doppler((double)m->down, arc.at[i].rate, false), true);
				d_text_r(&f24, m->up ? c1 : c2, ry, b, th.fg);
			}
			if (m->up) {
				mhz(b, sizeof(b), sat_doppler((double)m->up, arc.at[i].rate, true), true);
				d_text_r(&f24, c2, ry, b, th.fg);
			}
		}
	}
	ui_space(h + 12);
}

static void one_draw(scr_t *s_)
{
	(void)s_;
	char b[260], v[24];
	sat_t s;
	sat_mode_t m[MODES];
	sat_pass_t p[SATS_PASSES];
	bool all;
	if (!sats_get(sat, &s)) {
		ui_space(20);
		ui_para("Nothing is known of this one any more.");
		return;
	}
	const int nm = modes_of(sat, m), use = mode_used(sat, m, nm);
	const double now = sats_now();
	if (arc.ok)
		sky_card();
	else
		no_pass();
	track_part(&s);
	if (ready() && Q.ask == DMSA_FAILED && Q.ask_norad == s.norad && s.norad && Q.why[0])
		dm_notice(IC_WARN, "The radio isn't following it", Q.why, true);
	// what it is
	b[0] = 0;
	if (s.k && s.k->full)
		snprintf(b, sizeof(b), "%s. ", s.k->full);
	if (s.k && s.k->also)
		snprintf(b + strlen(b), sizeof(b) - strlen(b), "Also %s. ", s.k->also);
	if (s.norad)
		snprintf(b + strlen(b), sizeof(b) - strlen(b), "Catalog number %u. ", (unsigned)s.norad);
	if (s.k && s.k->note)
		snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s", s.k->note);
	if (b[0])
		ui_note(b);
	if (nm)
		ui_head("On the air");
	for (int i = 0; i < nm; i++)
		mode_card(&s, &m[i], i);
	if (!nm)
		ui_note("There are elements for it, and it isn't in the list: what it has on the air isn't known here.");
	if (arc.ok && use >= 0 && !m[use].up_hi && !m[use].down_hi) {
		snprintf(b, sizeof(b), "With Doppler, in MHz: %s", m[use].label);
		ui_head(b);
		doppler_table(&m[use]);
	}
	const int n = sats_passes(sat, p, SATS_PASSES, &all);
	if (n || (rec_ok && !rec.deep && !all && arc.ok)) {
		ui_head("Its passes in two days");
		ui_card();
		for (int i = 0; i < n; i++) {
			char c0[16], c1[16], w[24];
			clock_text(c0, sizeof(c0), p[i].aos, true);
			clock_text(c1, sizeof(c1), p[i].los, false);
			in_text(w, sizeof(w), p[i].aos > now ? p[i].aos - now : p[i].los - now);
			snprintf(b, sizeof(b), "%s to %s", c0, c1);
			snprintf(v, sizeof(v), "%.0f" DEG " %s", (double)p[i].top, compass(p[i].az1));
			char sub[96];
			snprintf(sub, sizeof(sub), "%s to %s, %s%s", compass(p[i].az0), compass(p[i].az2), p[i].aos > now ? "in " : "sets in ", w);
			const bool shown = arc.ok && fabs(arc.p.aos - p[i].aos) < 60;
			ui_row(O_PASS, i, &(row_t){ .label = b, .value = v, .sub = sub, .flags = (uint16_t)(shown ? R_CHECK : R_NEXT) });
		}
		if (!all)
			ui_row(0, 0, &(row_t){ .label = n ? "Looking for more" : "Working them out", .flags = R_STILL | R_OFF });
		ui_card_end();
	}
	if (s.has && now) {
		char a[24];
		age_text(a, sizeof(a), now - s.epoch);
		snprintf(b, sizeof(b), "Its elements are %s%s", a, now - s.epoch > OLD_S ? ": its passes may be minutes out." : ".");
		ui_note(b);
	}
	ui_space(6);
	const int o = own_of(sat);
	if (o >= 0) {
		sat_mode_t w = m[0];
		freq_line(b, sizeof(b), &w);
	} else {
		snprintf(b, sizeof(b), "For when they have changed");
	}
	ui_row(O_MINE, 0, &(row_t){ .icon = IC_EDIT, .label = "Your own frequencies", .value = o >= 0 ? "Set" : "", .sub = b, .flags = R_NEXT });
}

static void ten_take_off(int k)
{
	for (; k < cfg.nten - 1; k++)
		cfg.ten[k] = cfg.ten[k + 1];
	cfg.nten--;
	cfg_save();
}

static void one_tap(scr_t *s_, int id, int arg)
{
	(void)s_;
	sat_t s;
	sat_mode_t m[MODES];
	sat_pass_t p[SATS_PASSES];
	bool all;
	(void)sats_get(sat, &s);
	const int nm = modes_of(sat, m), k = ten_of(sat);
	switch (id) {
	case O_TRACK: dm32_sat_track(s.norad, false); break;
	case O_STOP: dm32_sat_stop(false); break;
	case O_MINE: ui_push(&mine); break;
	case O_PASS:
		if (arg < sats_passes(sat, p, SATS_PASSES, &all)) {
			pick = p[arg].aos;
			one_look();
			one.scroll = 0;
		}
		break;
	case O_TEN:
		if (arg >= nm)
			break;
		if (k >= 0 && !strcmp(cfg.ten[k].mode, m[arg].id)) {
			ten_take_off(k);
			ui_toast("%s is off the radio's ten%s", s.name, held(s.norad) ? ": load them for the radio to let go of it" : "");
			break;
		}
		if (k < 0 && cfg.nten >= TEN) {
			ui_toast("The radio holds ten at the most: take one off first");
			break;
		}
		const int at = k < 0 ? cfg.nten++ : k;
		id_of(sat, cfg.ten[at].id);
		snprintf(cfg.ten[at].mode, sizeof(cfg.ten[at].mode), "%s", m[arg].id);
		cfg_save();
		const char *why = why_not(&s, &m[arg]);
		ui_toast(why ? "Added. It can't go to the radio yet: see why there" : "Added: load the radio's ten for it to have it");
		break;
	default: break;
	}
}

static void one_tick(scr_t *s)
{
	static uint32_t t, seen;
	(void)s;
	sats_state_t st;
	sats_state(&st);
	if (st.serial != seen ? hw_ms() - t > 200u : hw_ms() - t > 1000u) {
		seen = st.serial;
		t = hw_ms();
		one_look();
		ui_dirty();
	}
}
static void one_show(scr_t *s) { (void)s; dm32_watch(DMW_SATS); one_look(); }

static void sat_open(int s)
{
	static char title[SATS_NAME + 1];
	sat_t t;
	if (!sats_get(s, &t))
		return;
	sat = s;
	pick = 0;
	arc.ok = false;
	rec_serial = 0;
	rec_ok = sats_rec(sat, &rec);
	snprintf(title, sizeof(title), "%s", t.name);
	one.title = title;
	one.scroll = 0;
	ui_push(&one);
}

// ---- The radio's ten ----------------------------------------------------------------------------------------------
enum { T_LOAD = 1, T_SAT, T_STOP };

static int loadable(dm_sat_rec_t *r)	// the ones that can go, as the radio takes them. How many
{
	int n = 0;
	for (int i = 0; i < cfg.nten; i++) {
		const int s = sat_of(cfg.ten[i].id);
		sat_t t;
		sat_mode_t m[MODES];
		if (s < 0 || !sats_get(s, &t))
			continue;
		const int nm = modes_of(s, m);
		int k = 0;
		while (k < nm && strcmp(m[k].id, cfg.ten[i].mode))
			k++;
		if (k == nm || why_not(&t, &m[k]))
			continue;
		if (r) {
			dm_sat_rec_t *o = &r[n];
			memset(o, 0, sizeof(*o));
			o->norad = t.norad;
			o->epoch = t.epoch;
			o->rx_hz = (uint32_t)m[k].down;
			o->tx_hz = (uint32_t)m[k].up;
			o->tone = m[k].tone;
			snprintf(o->name, sizeof(o->name), "%s", t.name);
			if (!sats_lines(s, o->l1, o->l2))
				continue;
		}
		n++;
	}
	return n;
}

static void load_now(void *c)
{
	(void)c;
	dm_sat_rec_t *r = malloc(sizeof(*r) * TEN);
	const int n = r ? loadable(r) : 0;
	if (!n || !dm32_sat_load(r, n))
		ui_toast("They can't be given to it now");
	free(r);
	dm32_sats(&Q);
}

static void ten_draw(scr_t *s_)
{
	(void)s_;
	char b[160], f[80];
	const double now = sats_now();
	const int can = loadable(NULL);
	if (!ready())
		dm_trouble(false);
	else if (Q.load == DMSL_GOING) {
		const int y = ui_y();
		d_round(UI_SIDE, y, UI_W, 112, 20, th.card);
		d_text_fit(&f28, UI_SIDE + 22, y + 18, UI_W - 44, "Going to the radio: leave the cable in", th.fg);
		ui_bar(UI_SIDE + 22, y + 72, UI_W - 44, 18, Q.pct, th.acc);
		ui_space(112 + 12);
	} else if (Q.load == DMSL_DONE) {
		dm_notice(IC_CHECK, "The radio has them", "Tools > Satellite on it lists their passes too.", false);
	} else if (Q.load == DMSL_FAILED) {
		dm_notice(IC_WARN, "They didn't go", Q.load_why, true);
	} else if (Q.said && !Q.built) {
		dm_notice(IC_WARN, "The radio's firmware doesn't follow satellites", "Update Tropo on the DM-32UV.", true);
	}
	ui_note("The DM-32UV holds up to ten, with their elements and frequencies. Those it can list the passes of, and follow.");
	ui_card();
	for (int i = 0; i < cfg.nten; i++) {
		const int s = sat_of(cfg.ten[i].id);
		sat_t t;
		sat_mode_t m[MODES];
		memset(&t, 0, sizeof(t));
		const bool is = s >= 0 && sats_get(s, &t);
		const int nm = is ? modes_of(s, m) : 0;
		int k = 0;
		while (k < nm && strcmp(m[k].id, cfg.ten[i].mode))
			k++;
		const char *why = !is ? "Nothing is known of it here" : k == nm ? "It has no such mode now" : why_not(&t, &m[k]);
		const dm_sat_t *h = held(t.norad);
		const bool same = h && k < nm && h->epoch + 2 > t.epoch && h->rx_hz == m[k].down && h->tx_hz == m[k].up && h->tone == m[k].tone;
		if (k < nm)
			freq_line(f, sizeof(f), &m[k]);
		ui_row(T_SAT, s, &(row_t){ .label = is ? t.name : cfg.ten[i].id, .value = why ? "Can't go" : !ready() || !Q.known ? "" : same ? "In it" : h ?
					   "Older in it" : "Not in it", .sub = why ? why : f, .flags = (uint16_t)(R_NEXT | (why ? R_WARN : 0)) });
	}
	if (!cfg.nten)
		ui_row(0, 0, &(row_t){ .label = "None chosen yet", .flags = R_STILL | R_OFF });
	ui_card_end();
	const int y = ui_y();
	ui_cut(y);
	snprintf(b, sizeof(b), "Load %d into the radio", can);
	ui_button(T_LOAD, 0, UI_SIDE, y, UI_W, 88, IC_SEND, can ? b : "Load into the radio", B_MAIN, !can || !ready() || !Q.built || Q.load == DMSL_GOING);
	ui_space(88 + 12);
	int extra = 0, len = 0;
	f[0] = 0;
	for (int i = 0; i < Q.n && ready(); i++) {
		const int k = sats_of(Q.sat[i].norad);
		if (k >= 0 && ten_of(k) >= 0)
			continue;
		char name[32];
		name_of(Q.sat[i].norad, name, sizeof(name));
		if (len < (int)sizeof(f) - 30)
			len += snprintf(f + len, sizeof(f) - (size_t)len, "%s%s", extra ? ", " : "", name);
		extra++;
	}
	if (extra) {
		snprintf(b, sizeof(b), "The radio also holds %s. Loading takes %s out.", f, extra == 1 ? "it" : "them");
		ui_note(b);
	}
	bool old = false;
	for (int i = 0; i < Q.n && now; i++)
		old |= now - Q.sat[i].epoch > OLD_S;
	if (old && ready())
		ui_note("What it holds is more than two weeks old: with newer elements here, load them again.");
	ui_note("To choose others, open one from the list and add it there.");
}

static void ten_tap(scr_t *s, int id, int arg)
{
	(void)s;
	char b[200];
	const int n = loadable(NULL), left = cfg.nten - n;
	if (id == T_SAT && arg >= 0) {
		sat_open(arg);
	} else if (id == T_LOAD && n) {
		if (Q.tracking) {
			ui_toast("The radio is following one: stop that first");
			return;
		}
		int k = snprintf(b, sizeof(b), "Load %d satellite%s into the radio?", n, n == 1 ? "" : "s");
		if (left)
			k += snprintf(b + k, sizeof(b) - (size_t)k, " %d can't go: the list says why.", left);
		snprintf(b + k, sizeof(b) - (size_t)k, " They take the place of the ones it holds. Leave it on, and the cable in.");
		ui_confirm(b, "Load", false, load_now, NULL);
	}
}
static void ten_show(scr_t *s) { (void)s; dm32_watch(DMW_SATS); }
static void ten_close(scr_t *s) { (void)s; dm32_sat_seen(); }
static void any_tick(scr_t *s) { (void)s; often(); }

// ---- Elements, and where the passes are for -----------------------------------------------------------------------
enum { K_CARD = 1, K_PHONE, K_LOW };
static const uint8_t lows[] = { 0, 5, 10, 15, 20, 30, 45 };

static void low_set(int i, void *c)
{
	(void)c;
	cfg.low = lows[i];
	cfg_save();
	place_poll();
}

static void keps_draw(scr_t *s_)
{
	(void)s_;
	char b[200], a[32], v[24];
	bool warn;
	sats_state_t st;
	sats_state(&st);
	sets_text(a, sizeof(a), &warn);
	const int y = ui_y();
	d_round(UI_SIDE, y, UI_W, 112, 20, th.card);
	if (st.sets)
		snprintf(b, sizeof(b), "Of %d satellites", st.sets);
	else
		snprintf(b, sizeof(b), "%s", st.state == SATS_READING ? "Reading" : "None yet");
	d_text_fit(&f34b, UI_SIDE + 22, y + 14, UI_W - 44, b, th.fg);
	if (st.sets)
		snprintf(b, sizeof(b), "The newest %s%s", sats_now() ? "are " : "", sats_now() ? a : "are from before the P4 knew the time");
	else
		snprintf(b, sizeof(b), "Put AMSAT's in: how is below");
	d_text_fit(&f24, UI_SIDE + 22, y + 66, UI_W - 44, b, warn ? th.warn : th.dim);
	ui_space(112 + 12);
	if (st.state == SATS_FAILED)
		dm_notice(IC_WARN, "They can't be kept", "The P4's own memory is full: they are lost when it is switched off.", true);
	ui_note("The elements of an orbit say where a satellite is for a week or two. AMSAT publishes new ones each day.");
	ui_head("From the card");
	ui_note("On a computer save www.amsat.org/tle/daily-bulletin.txt into a folder named sat on the card. A file from CelesTrak does as well. The P4 "
		"reads it when the card goes in.");
	ui_card();
	switch (st.card) {
	case SATS_CARD_LOOKING: snprintf(b, sizeof(b), "Looking at the card"); break;
	case SATS_CARD_NO_CARD: snprintf(b, sizeof(b), "No card in"); break;
	case SATS_CARD_EMPTY: snprintf(b, sizeof(b), "Nothing in sat/ on the card"); break;
	case SATS_CARD_OLD: snprintf(b, sizeof(b), "Nothing new on the card"); break;
	case SATS_CARD_READ:
		if (st.fed.sets)
			snprintf(b, sizeof(b), "%s: %d, %d new", st.file, st.fed.sets, st.fed.changed);
		else
			snprintf(b, sizeof(b), st.fed.ahead ? "%s is dated ahead: is the time right?" : "%s has none in it", st.file);
		break;
	default: snprintf(b, sizeof(b), "Not looked at yet"); break;
	}
	ui_row(K_CARD, 0, &(row_t){ .icon = IC_CARD, .label = "Look at the card again", .sub = b, .flags = st.card == SATS_CARD_LOOKING ? R_OFF : 0 });
	ui_card_end();
	ui_head("From your phone");
	ui_note("Save that page on the phone, or copy its text, while it has the internet. Then open the P4's page on it: under Satellites there it takes the "
		"file, or the text.");
	ui_card();
	ui_row(K_PHONE, 0, &(row_t){ .icon = IC_PHONE, .label = "Phone app", .flags = R_NEXT });
	ui_card_end();
	ui_head("Passes");
	ui_card();
	place_text(b, sizeof(b));
	ui_row(0, 0, &(row_t){ .icon = IC_LOCATE, .label = "For where you are", .sub = b, .flags = (uint16_t)(R_STILL | (at_from == AT_NOWHERE ? R_WARN : 0)) });
	snprintf(v, sizeof(v), cfg.low ? "%d" DEG : "Any", cfg.low);
	ui_row(K_LOW, 0, &(row_t){ .icon = IC_MOUNTAIN, .label = "Lowest pass that counts", .value = v, .flags = R_NEXT });
	ui_card_end();
}

static void keps_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == K_CARD) {
		sats_look();
	} else if (id == K_PHONE) {
		scr_phone_open();
	} else if (id == K_LOW) {
		static char t[sizeof(lows)][24];
		mitem_t it[sizeof(lows)];
		memset(it, 0, sizeof(it));
		for (size_t i = 0; i < sizeof(lows); i++) {
			snprintf(t[i], sizeof(t[i]), lows[i] ? "%d" DEG " at its top" : "Any that rises", lows[i]);
			it[i].label = t[i];
			it[i].flags = lows[i] == cfg.low ? MI_ON : 0;
		}
		ui_menu("The lowest pass that counts", "Lower ones aren't listed, and the radio isn't sent to them by itself.", it, (int)sizeof(lows), low_set, NULL);
	}
}
static void keps_show(scr_t *s) { (void)s; dm32_watch(DMW_SATS); sats_look(); }

// ---- Frequencies of your own --------------------------------------------------------------------------------------
enum { M_UP = 1, M_DOWN_, M_TONE, M_OFF };

static int own_now(sat_mode_t *w)	// the ones it has, or what the list says to begin with. Its place among them, -1: none yet
{
	sat_mode_t m[MODES];
	const int o = own_of(sat), n = modes_of(sat, m), use = mode_used(sat, m, n);
	*w = o >= 0 ? m[0] : use >= 0 ? m[use] : (sat_mode_t){ .up = 145850000, .down = 436795000 };
	if (!w->up || w->up > 500000000u)
		w->up = 145850000;
	if (!w->down || w->down > 500000000u)
		w->down = w->up;
	return o;
}

static void mine_draw(scr_t *s_)
{
	(void)s_;
	char b[48];
	sat_mode_t w;
	const int o = own_now(&w);
	ui_note(o >= 0 ? "These go before the list's: what the radio is given is these, when they are the ones in its ten." :
		"For when this satellite's frequencies or tone have changed since the list was made. As soon as you change one of these they are your own.");
	ui_card();
	mhz(b, sizeof(b) - 5, (double)w.up, false);
	snprintf(b + strlen(b), 5, " MHz");
	ui_row(M_UP, 0, &(row_t){ .icon = IC_UP, .label = "You send on", .value = b, .flags = R_NEXT });
	mhz(b, sizeof(b) - 5, (double)w.down, false);
	snprintf(b + strlen(b), 5, " MHz");
	ui_row(M_DOWN_, 0, &(row_t){ .icon = IC_DOWN, .label = "You listen on", .value = b, .flags = R_NEXT });
	if (w.tone)
		snprintf(b, sizeof(b), "%u.%u Hz", w.tone / 10, w.tone % 10);
	else
		snprintf(b, sizeof(b), "None");
	ui_row(M_TONE, 0, &(row_t){ .icon = IC_BELL, .label = "Tone you send", .value = b, .flags = R_NEXT });
	ui_card_end();
	if (o >= 0) {
		static const char *const off[1] = { "Back to the list's" };
		ui_buttons(M_OFF, off, NULL, 1, -1);
	}
}

static void own_set(int32_t v, void *c)
{
	const int what = (int)(intptr_t)c;
	sat_mode_t w;
	int o = own_now(&w);
	if (what == M_TONE && v && v < 600)
		v = 0;
	if (o < 0) {
		if (cfg.nown >= TEN) {		// (of the ten the first makes way: one that isn't in the radio's ten, if there is one)
			int k = 0;
			while (k < TEN - 1 && ten_of(sat_of(cfg.own[k].id)) >= 0)
				k++;
			for (; k < TEN - 1; k++)
				cfg.own[k] = cfg.own[k + 1];
			cfg.nown--;
		}
		o = cfg.nown++;
		memset(&cfg.own[o], 0, sizeof(cfg.own[o]));
		id_of(sat, cfg.own[o].id);
		cfg.own[o].up = (uint32_t)w.up;
		cfg.own[o].down = (uint32_t)w.down;
		cfg.own[o].tone = w.tone;
	}
	if (what == M_UP)
		cfg.own[o].up = (uint32_t)v * 100u;
	else if (what == M_DOWN_)
		cfg.own[o].down = (uint32_t)v * 100u;
	else
		cfg.own[o].tone = (uint16_t)v;
	const int k = ten_of(sat);
	if (k >= 0)				// (in the ten it is with these from now on)
		snprintf(cfg.ten[k].mode, sizeof(cfg.ten[k].mode), "mine");
	cfg_save();
}

static void mine_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	sat_mode_t w;
	const int o = own_now(&w);
	void *c = (void *)(intptr_t)id;
	if (id == M_UP || id == M_DOWN_) {
		ui_edit_num(id == M_UP ? "You send on" : "You listen on", (int32_t)((id == M_UP ? w.up : w.down) / 100u), 1000000, 5000000, 50, 4, "MHz", own_set, c);
	} else if (id == M_TONE) {
		ui_edit_num("Tone you send (0: none)", w.tone, 0, 2541, 1, 1, "Hz", own_set, c);
	} else if (id == M_OFF && o >= 0) {
		for (int i = o; i < cfg.nown - 1; i++)
			cfg.own[i] = cfg.own[i + 1];
		cfg.nown--;
		const int k = ten_of(sat);
		sat_mode_t m[MODES];
		const int n = modes_of(sat, m);
		int two = 0;
		while (two < n && !two_way(&m[two]))
			two++;
		if (k >= 0 && !strcmp(cfg.ten[k].mode, "mine")) {	// (in the ten: with the list's again, or out of it)
			if (two < n)
				snprintf(cfg.ten[k].mode, sizeof(cfg.ten[k].mode), "%s", m[two].id);
			else
				ten_take_off(k);
		}
		cfg_save();
	}
}
static void mine_show(scr_t *s) { (void)s; dm32_watch(DMW_NONE); }

// ---- For the rest of the app --------------------------------------------------------------------------------------
void dm_sats_row(int id)
{
	char b[80], name[32];
	sat_pass_t p, first = { 0 };
	int who = -1;
	const double now = sats_now();
	for (int i = 0; i < cfg.nten; i++) {
		const int s = sat_of(cfg.ten[i].id);
		if (s >= 0 && sats_next(s, &p) == SN_PASS && (who < 0 || p.aos < first.aos)) {
			first = p;
			who = s;
		}
	}
	sat_t t;
	if (ready() && Q.tracking) {
		name_of(Q.norad, name, sizeof(name));
		snprintf(b, sizeof(b), "The radio is following %s", name);
	} else if (who >= 0 && sats_get(who, &t)) {
		char w[24];
		in_text(w, sizeof(w), first.aos > now ? first.aos - now : first.los - now);
		snprintf(b, sizeof(b), first.aos > now ? "%s in %s" : "%s is up, for %s more", t.name, w);
	} else {
		snprintf(b, sizeof(b), "Passes, and the radio on one");
	}
	ui_row(id, 0, &(row_t){ .icon = IC_SATELLITE, .label = "Satellites", .sub = b, .flags = R_NEXT });
}

void dm_sats_open(void) { list.scroll = 0; ui_push(&list); }

static void banner_open(void)
{
	if (!dm32_app_up())
		ui_app(&app_dm32);
	if (dm32_app_up() && !ui_shown(&list))
		dm_sats_open();
}

void dm_sats_poll(void)
{
	static uint32_t t, gen, asked;
	static bool looked;
	static uint8_t load;
	dm32_sats(&Q);
	// how what was asked for went, said wherever one is meanwhile
	if (Q.ask_serial != asked && (Q.ask == DMSA_STARTED || Q.ask == DMSA_STOPPED || Q.ask == DMSA_FAILED)) {
		char name[32], b[64], w[16];
		asked = Q.ask_serial;
		name_of(Q.ask_norad, name, sizeof(name));
		if (Q.ask_self && Q.ask == DMSA_STARTED) {
			clock_text(w, sizeof(w), au.los, false);
			snprintf(b, sizeof(b), au.los ? "The DM-32 is on it until %s" : "The DM-32 is on it", w);
			char h[48];
			snprintf(h, sizeof(h), "%s is up", name);
			ui_banner(IC_SATELLITE, h, b, ui_shown(&list) ? NULL : banner_open);
		} else if (!Q.ask_self) {
			if (Q.ask == DMSA_STARTED)
				ui_toast("The radio is following %s", name);
			else if (Q.ask == DMSA_STOPPED)
				ui_toast("Stopped: the radio is back on its channel");
			else
				ui_toast("%s", Q.why);
		}
		ui_dirty();
	}
	if (Q.load != load) {
		load = Q.load;
		if (!ui_shown(&ten) && load == DMSL_DONE)
			ui_toast("The radio has its satellites");
		else if (!ui_shown(&ten) && load == DMSL_FAILED)
			ui_toast("The satellites didn't go to the radio");
		if (!ui_shown(&ten) && load != DMSL_GOING)
			dm32_sat_seen();
	}
	sd_info_t i;
	hw_sd_info(&i, false);
	if (!looked || i.gen != gen) {			// a card has gone in: a file of elements may be on it
		if (hw_sd_ok())
			sats_look();
		looked = true;
		gen = i.gen;
	}
	if (hw_ms() - t < 1000u)
		return;
	t = hw_ms();
	place_poll();
	self_poll();
}

void dm_sats_start(void)
{
	cfg_load();
	list = (scr_t){ .title = "Satellites", .draw = list_draw, .tap = list_tap, .tick = list_tick, .show = list_show };
	one = (scr_t){ .draw = one_draw, .tap = one_tap, .tick = one_tick, .show = one_show };
	ten = (scr_t){ .title = "The radio's ten", .draw = ten_draw, .tap = ten_tap, .tick = any_tick, .show = ten_show, .close = ten_close };
	keps = (scr_t){ .title = "Elements and place", .draw = keps_draw, .tap = keps_tap, .tick = any_tick, .show = keps_show };
	mine = (scr_t){ .title = "Your own frequencies", .draw = mine_draw, .tap = mine_tap, .tick = any_tick, .show = mine_show };
	photo_also(sats_work);
	sats_start(photo_poke);
}
