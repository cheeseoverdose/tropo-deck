// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// A DM-32UV running Tropo, as far as its programming cable goes (fake_dm32.h)
#include "fake_dm32.h"
#include "fake_data.h"
#include "fake_cps.h"
#include "fake_stub.h"
#include "dm32_link.h"
#include "p4/satcalc.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

fake_dm32_t FK;

static uint8_t in[512], out[8192];
static int nin, nout;
static uint8_t stage[330];		// PUT's pieces (AX25_FRAME_MAX)
static uint8_t last_seq;

void fake_drop(void) { nout = 0; }
int fake_waiting(void) { return nout; }

void fake_say(const uint8_t *b, int n)
{
	if (nout + n > (int)sizeof(out))
		return;
	memcpy(out + nout, b, (size_t)n);
	nout += n;
}
int fake_take(uint8_t *b, int max)
{
	fake_stub_time();
	int n = nout < max ? nout : max;
	memcpy(b, out, (size_t)n);
	memmove(out, out + n, (size_t)(nout - n));
	nout -= n;
	return n;
}

void fake_wpts(int n)
{
	FK.nwpts = n > FK_WPTS ? FK_WPTS : n;
	for (int i = 0; i < FK.nwpts; i++) {
		FK.wpt[i].number = (uint16_t)(i + 1);
		FK.wpt[i].symbol = (uint8_t)(i % 7 == 3 ? 1 : 0);
		FK.wpt[i].lat = -376690000 - i * 9000;
		FK.wpt[i].lon = 1751440000 + i * 12000;
		FK.wpt[i].alt = (int16_t)(i % 5 == 4 ? INT16_MIN : 20 + i);
		FK.wpt[i].time = 850000000u + (uint32_t)i * 600u;
		if (i == 0)
			snprintf(FK.wpt[i].name, sizeof(FK.wpt[i].name), "CARPARK");
		else if (i == 1)
			snprintf(FK.wpt[i].name, sizeof(FK.wpt[i].name), "SUMMIT");
		else if (i % 9 == 0)
			FK.wpt[i].name[0] = 0;		// one without a name
		else
			snprintf(FK.wpt[i].name, sizeof(FK.wpt[i].name), "WP%03dLONGX", i + 1);	// ten characters
	}
}

void fake_courses(int n)
{
	FK.ncourses = n > FK_COURSES ? FK_COURSES : n;
	for (int i = 0; i < FK.ncourses; i++) {
		FK.crs[i].number = (uint16_t)(i + 1);
		snprintf(FK.crs[i].name, sizeof(FK.crs[i].name), i ? "LOOP %d" : "RIDGE", i);
		FK.crs[i].n = (uint8_t)(i == 2 ? 50 : 2 + i % 6);
		for (int k = 0; k < FK.crs[i].n; k++)
			FK.crs[i].wpt[k] = (uint16_t)(1 + (i + k) % (FK.nwpts ? FK.nwpts : 1));
	}
}

void fake_point(int32_t lat, int32_t lon, int alt, uint32_t t, bool seg)
{
	if (FK.npt == FK_PTS)
		fake_track_trim(1);
	const int i = FK.npt++;
	FK.pt[i].lat = lat;
	FK.pt[i].lon = lon;
	FK.pt[i].alt = (int16_t)alt;
	FK.pt[i].t = t;
	FK.pt[i].seg = seg;
	FK.pt[i].dead = false;
}

void fake_walk(uint32_t t, int32_t lat, int32_t lon, int n)
{
	for (int i = 0; i < n; i++) {
		const int up = i < n / 2 ? i : n - 1 - i;
		const double a = 0.7 + 1.1 * sin(i * 0.021) + 0.5 * sin(i * 0.11);
		lat += (int32_t)(1350 * cos(a));
		lon += (int32_t)(1700 * sin(a));
		fake_point(lat, lon, 20 + (int)(up * 1.1 + 8 * sin(i * 0.3)), t + 15u * (uint32_t)i, i == 0);
	}
}

void fake_track_clear(void)
{
	FK.trk_seq += (uint32_t)(FK.npt / 255 + 1);
	FK.npt = 0;
}

void fake_track_trim(int sectors)
{
	const int n = sectors * 255 < FK.npt ? sectors * 255 : FK.npt;
	memmove(&FK.pt[0], &FK.pt[n], sizeof(FK.pt[0]) * (size_t)(FK.npt - n));
	FK.npt -= n;
	FK.trk_seq += (uint32_t)sectors;
}

static void forget_run(void)		// its housekeeping: one delete after another, some seconds each
{
	while (FK.nforget && !FK.forget_dead && (int32_t)(FK.ms - FK.forget_at) >= 0) {
		for (int i = 0; i < FK.npt; i++)
			if (FK.pt[i].t >= FK.forget[0].from && FK.pt[i].t < FK.forget[0].to)
				FK.pt[i].dead = true;
		memmove(&FK.forget[0], &FK.forget[1], sizeof(FK.forget[0]) * 3);
		FK.nforget--;
		FK.forgot++;
		FK.forget_at = FK.ms + 3000;
	}
}

static int track(const uint8_t *q, int len, uint8_t *p)	// debuglink_nav.c's, from core/navigate's navigate_track_after
{
	if (len != 8)
		return p[0] = DL_BAD_ARG, 1;
	const uint32_t seq = dl_u32(q + 1);
	const uint16_t slot = dl_u16(q + 5);
	const int most = q[7] ? q[7] : 255;
	int i = 0, n = 0, at = 9;
	bool oldest = true, more = false;
	uint32_t end_seq = seq;
	uint16_t end_slot = slot;
	if (seq != 0xFFFFFFFFu && seq >= FK.trk_seq && slot < 255) {
		const uint32_t k = (seq - FK.trk_seq) * 255u + slot;
		if (k < (uint32_t)FK.npt) {
			i = (int)k + 1;
			oldest = false;
		}
	}
	if (oldest)
		end_seq = 0xFFFFFFFFu, end_slot = 0xFFFF;
	bool hole = false;
	for (; i < FK.npt; i++) {
		if (FK.pt[i].dead) {
			hole = true;
		} else if (n == most || at + 15 > DL_REPLY_MAX) {
			more = true;
			break;
		} else {
			hole |= i > 0 && FK.pt[i - 1].dead;
			dl_p32(p + at, (uint32_t)FK.pt[i].lat);
			dl_p32(p + at + 4, (uint32_t)FK.pt[i].lon);
			dl_p32(p + at + 8, FK.pt[i].t);
			dl_p16(p + at + 12, (uint16_t)FK.pt[i].alt);
			p[at + 14] = FK.pt[i].seg || hole;
			hole = false;
			at += 15;
			n++;
		}
		end_seq = FK.trk_seq + (uint32_t)(i / 255);
		end_slot = (uint16_t)(i % 255);
	}
	p[0] = DL_OK;
	p[1] = (uint8_t)((oldest ? 1 : 0) | (more ? 2 : 0));
	p[2] = (uint8_t)n;
	dl_p32(p + 3, end_seq);
	dl_p16(p + 7, end_slot);
	return at;
}

static int forget(const uint8_t *q, int len, uint8_t *p)
{
	if (len != 9)
		return p[0] = DL_BAD_ARG, 1;
	const uint32_t a = dl_u32(q + 1), b = dl_u32(q + 5);
	if (!strstr(FK.features, "NAV_FORGET"))
		return p[0] = DL_BAD_ARG, 1;
	if (a || b) {
		if (b <= a)
			return p[0] = DL_BAD_ARG, 1;
		if (FK.forget_dead)
			return p[0] = DL_UNAVAILABLE, 1;
		if (FK.nforget == 4 || FK.forget_busy)
			return p[0] = DL_BUSY, 1;
		if (!FK.nforget)
			FK.forget_at = FK.ms + 3000;
		FK.forget[FK.nforget].from = a;
		FK.forget[FK.nforget++].to = b;
	}
	p[0] = DL_OK;
	p[1] = (uint8_t)FK.nforget;
	dl_p16(p + 2, FK.forgot);
	return 4;
}

void fake_reset(void)
{
	memset(&FK, 0, sizeof(FK));
	nin = nout = 0;
	FK.on = FK.tropo = FK.has_nav = FK.has_pkt = FK.has_aprs = FK.has_tv = FK.has_say = true;
	FK.tv_rx = 3;
	FK.say_out_s = 180;
	FK.has_sats = FK.has_sat_track = true;
	FK.sat_version = 7;
	FK.sat_id = 40;
	snprintf(FK.board, sizeof(FK.board), "DM-32UV");
	snprintf(FK.git, sizeof(FK.git), "bde55720");
	snprintf(FK.release, sizeof(FK.release), "v26.12");
	snprintf(FK.features, sizeof(FK.features), "FM,SUBTONE,DMR,APRS,PACKET,NAVIGATE,NAV_FORGET,SSTV,HOST_VOICE,CPS_FAST,"
		 "HOSTLINK,DEBUGLINK,SATELLITE_TLE,SATELLITE_HOST_TRACK,HOST_DGRAM,LINK_DATA");
	FK.ms = 754321;
	fake_data_reset();
	fake_cps_reset();
	fake_stub_reset();
	snprintf(FK.state, sizeof(FK.state), "idle");
	snprintf(FK.mode, sizeof(FK.mode), "fm");
	snprintf(FK.zone, sizeof(FK.zone), "Waikato");
	snprintf(FK.channel, sizeof(FK.channel), "Hamilton 690");
	FK.level = 3;
	FK.levels = 5;
	FK.number = 12;
	FK.rx_hz = 146900000;
	FK.tx_hz = 146300000;
	FK.rssi = -118;
	FK.battery = true;
	FK.bat_pct = 82;
	FK.bat_mv = 7900;
	FK.nav_area = FK.fix = FK.had_fix = FK.recording = true;
	FK.lat = -376712345;		// Hakarimata
	FK.lon = 1751456789;
	FK.alt = 374;
	FK.time = 851628600u;		// 2026-12-27 08:30 NZDT
	FK.kmh = 4;
	FK.course = 62;
	FK.hdop10 = 9;
	FK.sats = 11;
	FK.fix_age_ms = 400;
	FK.capacity = 6885;
	FK.trk_seq = 3;
	fake_walk(851544000u, -376790000, 1751330000, 700);	// 2026-12-26, 09:00 NZDT
	fake_walk(FK.time - 15u * 534u, FK.lat - 420000, FK.lon - 330000, 534);
	FK.odo_m = 5230;
	FK.moving_s = 4200;
	FK.stopped_s = 660;
	FK.max_kmh = 7;
	FK.alt_max = 374;
	FK.alt_min = 18;
	FK.ascent_m = 410;
	FK.descent_m = 55;
	fake_wpts(2);
	fake_courses(1);
	snprintf(FK.call, sizeof(FK.call), "ZL1TST-7");
	snprintf(FK.block, sizeof(FK.block), "ok");
	FK.aprs_hz = 144575000;
	FK.pos_valid = true;
	FK.next_s = 540;
	FK.ssid = 7;
	FK.aprs_tx = 1;
	snprintf(FK.rf_fail, sizeof(FK.rf_fail), "none");
	snprintf(FK.path, sizeof(FK.path), "WIDE1-1,WIDE2-1");
	snprintf(FK.symbol, sizeof(FK.symbol), "/[");
	FK.msg_serial = 5;
}

// ---- The messages list, newest first ------------------------------------------------------------------------------
static fk_msg_t *msg_push(void)
{
	if (FK.nmsg == FK_MSGS)
		FK.nmsg--;		// the oldest makes way
	memmove(&FK.msg[1], &FK.msg[0], sizeof(FK.msg[0]) * (size_t)FK.nmsg);
	FK.nmsg++;
	memset(&FK.msg[0], 0, sizeof(FK.msg[0]));
	FK.msg[0].ms = FK.ms;
	FK.msg_serial++;
	return &FK.msg[0];
}

void fake_msg_in(const char *from, const char *text)
{
	static int no = 40;
	fk_msg_t *m = msg_push();
	m->state = 0;
	snprintf(m->from, sizeof(m->from), "%s", from);
	snprintf(m->msgno, sizeof(m->msgno), "%d", ++no);
	snprintf(m->text, sizeof(m->text), "%s", text);
}

void fake_msg_end(int state)
{
	for (int i = 0; i < FK.nmsg; i++)
		if (FK.msg[i].state == 1) {
			FK.msg[i].state = (uint8_t)state;
			FK.msg_serial++;
		}
	FK.msg_pending = false;
}

// ---- Answers ------------------------------------------------------------------------------------------------------
static void send_frame(uint8_t cmd, uint8_t seq, const uint8_t *payload, int n)
{
	uint8_t f[DL_FRAME_MAX];
	if (FK.drop > 0) {
		FK.drop--;
		return;
	}
	if (FK.stale > 0) {		// an answer to the request before, come late
		FK.stale--;
		uint8_t old[1] = { 0 };
		int k = dl_frame(f, cmd, (uint8_t)(seq - 1), old, 1);
		memcpy(out + nout, f, (size_t)k);
		nout += k;
	}
	if (FK.noise > 0) {		// line noise, a start that isn't one among it
		FK.noise--;
		static const uint8_t junk[9] = { 0x00, 0xA5, 0x11, 0xFF, 0xA5, 0x5A, 0x99, 0xA5, 0x00 };
		memcpy(out + nout, junk, sizeof(junk));
		nout += (int)sizeof(junk);
	}
	int k = dl_frame(f, cmd, seq, payload, n);
	if (FK.garble > 0) {
		FK.garble--;
		f[k - 1] ^= 0x40;
	}
	if (nout + k > (int)sizeof(out))
		return;
	memcpy(out + nout, f, (size_t)k);
	nout += k;
}

static int text_add(uint8_t *p, int at, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
#include <stdarg.h>
static int text_add(uint8_t *p, int at, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf((char *)p + at, (size_t)(DL_REPLY_MAX - at), fmt, ap);
	va_end(ap);
	return at + (n < DL_REPLY_MAX - at ? n : DL_REPLY_MAX - at - 1);
}

// ---- Satellites ----------------------------------------------------------------------------------------------------
#define EPOCH_2000 946684800.0
static sat_look_t sat_sky;
static int sat_status(void)		// 0 off, 1 it can't place it, 2 below the horizon, 3 above it
{
	if (!FK.sat_on)
		return 0;
	sat_rec_t r;
	sat_place_t at;
	if (!FK.fix || !FK.time || !sat_read(FK.sat[FK.sat_at].l1, FK.sat[FK.sat_at].l2, &r))
		return 1;
	sat_place(&at, FK.lat / 1e7, FK.lon / 1e7, FK.alt);
	return !sat_look(&r, &at, FK.time + EPOCH_2000, &sat_sky) ? 1 : sat_sky.el >= 0 ? 3 : 2;
}

static void sat_end(void)
{
	if (FK.sat_on) {
		FK.rx_hz = FK.sat_was_rx;
		FK.tx_hz = FK.sat_was_tx;
	}
	FK.sat_on = false;
}
void fake_sat_back(void) { sat_end(); }

static void sat_run(void)		// its screens' next turn, and its frequencies as they are now
{
	if (FK.sat_ask && FK.ms - FK.sat_ask_ms >= 60) {
		const int a = FK.sat_ask;
		FK.sat_ask = 0;
		if (a == 1 && !FK.sat_stuck) {
			sat_end();
		} else if (a > 1 && !FK.sat_deaf && a - 2 < FK.nsat) {
			if (!FK.sat_on) {
				FK.sat_was_rx = FK.rx_hz;
				FK.sat_was_tx = FK.tx_hz;
			}
			FK.sat_on = true;
			FK.sat_at = a - 2;
		}
	}
	if (FK.sat_on) {
		const int st = sat_status();
		FK.rx_hz = FK.sat[FK.sat_at].rx_hz;
		FK.tx_hz = FK.sat[FK.sat_at].tx_hz;
		if (st == 3) {			// (in the steps its synthesizer has)
			FK.rx_hz = (uint32_t)(sat_doppler(FK.rx_hz, sat_sky.rate, false) / 10) * 10;
			FK.tx_hz = (uint32_t)(sat_doppler(FK.tx_hz, sat_sky.rate, true) / 10) * 10;
		}
	}
}

void fake_sat(uint32_t norad, const char *name, const char *l1, const char *l2, uint32_t rx_hz, uint32_t tx_hz, int tone)
{
	int i = FK.nsat++;
	while (i > 0 && FK.sat[i - 1].norad > norad) {
		FK.sat[i] = FK.sat[i - 1];
		i--;
	}
	memset(&FK.sat[i], 0, sizeof(FK.sat[i]));
	sat_rec_t r;
	FK.sat[i].norad = norad;
	FK.sat[i].epoch = sat_read(l1, l2, &r) ? (uint32_t)r.epoch : 0;
	FK.sat[i].rx_hz = rx_hz;
	FK.sat[i].tx_hz = tx_hz;
	FK.sat[i].tone = (uint16_t)tone;
	snprintf(FK.sat[i].name, sizeof(FK.sat[i].name), "%s", name);
	snprintf(FK.sat[i].l1, sizeof(FK.sat[i].l1), "%s", l1);
	snprintf(FK.sat[i].l2, sizeof(FK.sat[i].l2), "%s", l2);
}

static uint32_t crc_of(const uint8_t *b, int n)
{
	uint32_t c = 0xFFFFFFFFu;
	for (int i = 0; i < n; i++) {
		c ^= b[i];
		for (int k = 0; k < 8; k++)
			c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
	}
	return ~c;
}

static bool sat_commit(void)		// all that came, if all of it is right
{
	if (FK.sat_have != FK.sat_len || FK.sat_freqs != FK.sat_count || crc_of(FK.sat_in, FK.sat_len) != FK.sat_crc)
		return false;
	int at = 0;
	uint32_t before = 0;
	static uint8_t was[sizeof(FK.sat)];
	const int nwas = FK.nsat;
	memcpy(was, FK.sat, sizeof(was));
	FK.nsat = 0;
	for (int i = 0; i < FK.sat_count; i++) {
		char name[49] = "", l1[70] = "", l2[70] = "";
		const uint8_t *b = FK.sat_in + at;
		const int n = b[4];
		const uint32_t id = dl_u32(b);
		sat_rec_t r;
		bool ok = at + 5 + n + 138 <= FK.sat_len && n >= 1 && n <= 48 && id > before && id < 100000;
		if (ok) {
			memcpy(name, b + 5, (size_t)n);
			memcpy(l1, b + 5 + n, 69);
			memcpy(l2, b + 5 + n + 69, 69);
			ok = sat_read(l1, l2, &r) && r.norad == id;
		}
		int f = 0;
		while (f < FK.sat_count && FK.sat_freq[f].norad != id)
			f++;
		if (!ok || f == FK.sat_count) {
			memcpy(FK.sat, was, sizeof(was));
			FK.nsat = nwas;
			return false;
		}
		fake_sat(id, name, l1, l2, FK.sat_freq[f].rx_hz, FK.sat_freq[f].tx_hz, FK.sat_freq[f].tone);
		before = id;
		at += 5 + n + 138;
	}
	return at == FK.sat_len;
}

static int satellite(const uint8_t *q, int len, uint8_t *p)
{
	if (!FK.has_sats || !len) {
		p[0] = FK.has_sats ? DL_BAD_ARG : DL_UNAVAILABLE;
		return 1;
	}
	const bool ours = FK.sat_open && len >= 3 && dl_u16(q + 1) == FK.sat_id;
	int n = 1;
	switch (q[0]) {
	case 0:
		p[1] = (uint8_t)FK.sat_version;
		dl_p16(p + 2, 10);
		dl_p16(p + 4, (uint16_t)FK.nsat);
		return 6;
	case 1:
		if (len != 3)
			break;
		p[1] = 0;
		n = 2;
		for (int i = dl_u16(q + 1); i < FK.nsat; i++, p[1]++, n += 8) {
			dl_p32(p + n, FK.sat[i].norad);
			dl_p32(p + n + 4, FK.sat[i].epoch);
		}
		return n;
	case 9: {
		if (len != 9)
			break;
		const int count = dl_u16(q + 1), bytes = dl_u16(q + 3);
		if (!count || count > 10 || bytes < count * 144 || bytes > count * 191)
			break;
		FK.sat_open = true;
		FK.sat_id++;
		FK.sat_count = (uint16_t)count;
		FK.sat_len = (uint16_t)bytes;
		FK.sat_crc = dl_u32(q + 5);
		FK.sat_have = FK.sat_freqs = 0;
		dl_p16(p + 1, FK.sat_id);
		return 3;
	}
	case 3:
		if (len < 6)
			break;
		if (!ours) {
			p[0] = DL_REFUSED;
			return 1;
		}
		if (dl_u16(q + 3) != FK.sat_have || len - 5 > FK.sat_len - FK.sat_have)
			break;
		memcpy(FK.sat_in + FK.sat_have, q + 5, (size_t)(len - 5));
		FK.sat_have = (uint16_t)(FK.sat_have + len - 5);
		dl_p16(p + 1, FK.sat_have);
		return 3;
	case 10:
	case 12: {
		const bool one = q[0] == 10;
		if (len < (one ? 4 : 20))
			break;
		const int total = q[3], from = one ? 0 : q[4], c = one ? total : q[5], at = one ? 4 : 6;
		if (!ours || (one && FK.sat_freqs) || (!one && FK.sat_freqs == FK.sat_count)) {	// (all of them are there already)
			p[0] = DL_REFUSED;
			return 1;
		}
		if (total != FK.sat_count || !c || c > 4 || len != at + 14 * c || from != FK.sat_freqs || from + c > total)
			break;
		bool ok = true;
		for (int i = 0; i < c; i++) {
			const uint8_t *b = q + at + 14 * i;
			FK.sat_freq[from + i].norad = dl_u32(b);
			FK.sat_freq[from + i].rx_hz = dl_u32(b + 4);
			FK.sat_freq[from + i].tx_hz = dl_u32(b + 8);
			FK.sat_freq[from + i].tone = dl_u16(b + 12);
			for (int k = 0; k < 2; k++) {
				const uint32_t hz = k ? FK.sat_freq[from + i].tx_hz : FK.sat_freq[from + i].rx_hz;
				ok = ok && ((hz >= 136000000u && hz <= 174000000u) || (hz >= 400000000u && hz <= 480000000u));
			}
		}
		if (!ok)
			break;
		FK.sat_freqs = (uint16_t)(FK.sat_freqs + c);
		return 1;
	}
	case 4:
		if (len != 7)
			break;
		if (!ours || dl_u32(q + 3) != FK.sat_crc || FK.sat_refuse || !sat_commit()) {
			FK.sat_refuse -= FK.sat_refuse > 0;
			p[0] = DL_REFUSED;
		} else {
			FK.sat_open = false;
		}
		return 1;
	case 5:
		p[0] = ours ? DL_OK : DL_REFUSED;
		FK.sat_open = FK.sat_open && !ours;
		return 1;
	case 11:
		p[1] = (uint8_t)FK.nsat;
		n = 2;
		for (int i = 0; i < FK.nsat; i++) {
			if (!FK.sat[i].rx_hz) {
				p[1]--;
				continue;
			}
			dl_p32(p + n, FK.sat[i].norad);
			dl_p32(p + n + 4, FK.sat[i].rx_hz);
			dl_p32(p + n + 8, FK.sat[i].tx_hz);
			dl_p16(p + n + 12, FK.sat[i].tone);
			n += 14;
		}
		return n;
	case 0x40: {
		if (!FK.has_sat_track || len != 6 || q[1] > 1)
			break;
		int i = 0;
		while (q[1] && i < FK.nsat && FK.sat[i].norad != dl_u32(q + 2))
			i++;
		if (q[1] && i == FK.nsat)
			p[0] = DL_UNAVAILABLE;
		else if (q[1] && !FK.sat[i].rx_hz)
			p[0] = DL_REFUSED;
		if (p[0] == DL_OK) {
			FK.sat_ask = q[1] ? 2 + i : 1;
			FK.sat_ask_ms = FK.ms;
		}
		return 1;
	}
	default: break;
	}
	p[0] = DL_BAD_ARG;
	return 1;
}

static int view(uint8_t section, uint8_t *p)
{
	static const char *const names[] = { "core", "channel", "dmr", "dmr_call", "dmr_stats", "hotspot", "link", "features",
					     "dmr_data", "storage", "dmr_ext", "dmr_data_stats", "roam", "aprs", "aprs_set" };
	static const char *const watts[] = { "0.5 W", "1 W", "2.5 W", "5 W", "8 W" };
	if (section > 40)
		return -1;
	p[0] = DL_OK;
	dl_p32(p + 1, FK.ms);
	p[5] = (uint8_t)(section == 40 ? 0xFF : section + 1);
	int at = 6;
	at = text_add(p, at, "section=%s\n", section < 15 ? names[section] : "other");
	switch (section) {
	case 0:
		sat_run();
		at = text_add(p, at, "view=6\nstate=%s\ntx_deny=none\ndata_deny=none\npacket_deny=none\ncan_tx=1\n"
			      "txlim=off\ntxlim.n=0\ntxlim.refused=0\ntxlim.last_hz=0\nmode=%s\nam=0\nbcast=0\nbcast_fault=0\n"
			      "bcast_khz=0\nvfo=%d\nvfo_index=0\nzone_index=1\nzone_pos=3\nzone_size=16\nzone_count=4\n",
			      FK.state, FK.mode, FK.vfo);
		at = text_add(p, at, "zone_name=%s\nchannel_number=%u\nchannel_name=%s\nrx_hz=%u\ntx_hz=%u\npower=%d\n"
			      "power_name=%s\npower_count=%d\npower_names=0.5 W/1 W/2.5 W/5 W/8 W\nbands=136000000-174000000,400000000-"
			      "480000000\ntemporary=0\ntemp=0x00\nsplit=0\nsplit_ok=0\nsquelch=3\nmonitor=0\ntone_ok=1\n"
			      "rssi_dbm=%d\nnoise=12\nsql_close=0\ntx_elapsed_ms=0\ntot_s=180\n",
			      FK.zone, FK.number, FK.channel, (unsigned)FK.rx_hz, (unsigned)FK.tx_hz, FK.level, watts[FK.level % 5], FK.levels, FK.rssi);
		if (FK.has_sats)
			at = text_add(p, at, "satellite.tracking=%d\nsatellite.index=%d\nsatellite.status=%d\nsatellite.pass_valid=%d\n",
				      FK.sat_on, FK.sat_on ? FK.sat_at : 0, sat_status(), FK.sat_on);
		break;
	case 7:
		at = text_add(p, at, "scan.built=1\nscan=off\nvox_on=0\nvox.mic=0\nvox.level=0\nrx_save.hw=1\n");
		if (FK.battery)
			at = text_add(p, at, "battery=ok\nbattery_pct=%d\nbattery_mv=%d\npower_off=0\n", FK.bat_pct, FK.bat_mv);
		else
			at = text_add(p, at, "battery=none\nsupply_mv=13800\npower_off=0\n");
		at = text_add(p, at, "volume.soft=8\nvolume.src=knob\nvolume.max=16\n");
		break;
	case 13:
		if (!FK.has_aprs) {
			at = text_add(p, at, "aprs.built=0\n");
			break;
		}
		at = text_add(p, at, "aprs.built=1\naprs.afsk_built=1\naprs.dmr_built=1\naprs.rx_built=1\naprs.igate_built=0\n"
			      "aprs.call=%s\naprs.block=%s\naprs.freq_hz=%u\naprs.pos_src=gps\naprs.pos_valid=%d\n",
			      FK.call, FK.block, (unsigned)FK.aprs_hz, FK.pos_valid);
		if (FK.pos_valid)
			at = text_add(p, at, "aprs.lat=%.7f\naprs.lon=%.7f\naprs.pos_age_s=1\n", FK.lat / 1e7, FK.lon / 1e7);
		at = text_add(p, at, "aprs.next_s=%d\naprs.fix_wait=0\naprs.last_why=time\naprs.last_ms=%u\naprs.rf_active=0\n"
			      "aprs.last_info=%s\naprs.rf_sent=%u\naprs.rf_failed=%u\naprs.rf_fail=%s\naprs.rf_busy=%u\n"
			      "aprs.dmr_sent=%u\n", FK.next_s, (unsigned)(FK.ms - 60000u), FK.last_info, (unsigned)FK.rf_sent,
			      (unsigned)FK.rf_failed, FK.rf_fail, (unsigned)FK.rf_busy, (unsigned)FK.dmr_sent);
		break;
	case 14:
		at = text_add(p, at, "aprs.built=%d\naprs.tocall=APTRP1\nset.aprs_tx=%d\nset.aprs_region=3\nset.aprs_ssid=%d\n"
			      "set.aprs_symbol=%s\nset.aprs_path=%s\nset.aprs_interval_s=600\nset.aprs_wx=0\n",
			      FK.has_aprs, FK.aprs_tx, FK.ssid, FK.symbol, FK.path);
		if (FK.aprs_power >= 0)
			at = text_add(p, at, "set.aprs_power=%d\n", FK.aprs_power);
		break;
	default: break;
	}
	return at;
}

static int nav(const uint8_t *q, int len, uint8_t *p)
{
	if (!FK.has_nav || len < 1) {
		p[0] = (uint8_t)(FK.has_nav ? DL_BAD_ARG : DL_UNAVAILABLE);
		return 1;
	}
	if (!FK.nav_area && q[0] != 0) {
		p[0] = DL_UNAVAILABLE;
		return 1;
	}
	forget_run();
	p[0] = DL_OK;
	switch (q[0]) {
	case 1: return track(q, len, p);
	case 4: return forget(q, len, p);
	case 0: {			// INFO: debuglink_nav.c's info()
		if (len != 1)
			break;
		memset(p + 1, 0, 78);
		p[1] = 1;
		p[2] = (uint8_t)((FK.nav_area ? 1 : 0) | (FK.fix ? 2 : 0) | (FK.recording ? 4 : 0) | (FK.fix ? 8 : 0) |
				 (FK.kmh > 1 && FK.fix ? 16 : 0));
		dl_p16(p + 3, (uint16_t)FK.nwpts);
		p[5] = (uint8_t)FK.ncourses;
		dl_p32(p + 6, (uint32_t)FK.npt);
		dl_p32(p + 10, FK.capacity);
		dl_p32(p + 14, FK.npt ? FK.trk_seq : 0xFFFFFFFFu);
		dl_p16(p + 18, (uint16_t)(FK.npt ? 0 : 0xFFFF));
		dl_p32(p + 20, FK.npt ? FK.trk_seq + (uint32_t)((FK.npt - 1) / 255) : 0xFFFFFFFFu);
		dl_p16(p + 24, (uint16_t)(FK.npt ? (FK.npt - 1) % 255 : 0xFFFF));
		dl_p32(p + 26, (uint32_t)FK.lat);
		dl_p32(p + 30, (uint32_t)FK.lon);
		dl_p16(p + 34, (uint16_t)FK.alt);
		dl_p32(p + 36, FK.time);
		dl_p16(p + 40, FK.kmh);
		dl_p16(p + 42, FK.course);
		dl_p16(p + 44, FK.hdop10);
		p[46] = FK.sats;
		p[47] = 3;
		dl_p32(p + 48, FK.had_fix ? FK.fix_age_ms : 0xFFFFFFFFu);
		p[52] = 52;		// New Zealand's summer time: 13 hours in quarter hours
		dl_p32(p + 53, FK.odo_m);
		dl_p32(p + 57, FK.moving_s);
		dl_p32(p + 61, FK.stopped_s);
		dl_p16(p + 65, FK.max_kmh);
		dl_p16(p + 67, (uint16_t)FK.alt_max);
		dl_p16(p + 69, (uint16_t)FK.alt_min);
		dl_p32(p + 71, FK.ascent_m);
		dl_p32(p + 75, FK.descent_m);
		return 79;
	}
	case 2:				// WPTS and COURSES: list(), a reply's worth from a slot on. A waypoint's slot here
	case 3: {			// is twice its place plus 5, so that slots aren't places
		if (len != 3)
			break;
		int from = dl_u16(q + 1), at = 4, count = 0, next = 0xFFFF;
		int n = q[0] == 2 ? FK.nwpts : FK.ncourses;
		for (int i = 0; i < n; i++) {
			int slot = 2 * i + 5;
			if (slot < from)
				continue;
			if (q[0] == 2) {
				int l = (int)strlen(FK.wpt[i].name);
				if (at + 18 + l > DL_REPLY_MAX || count == 255) {
					next = slot;
					break;
				}
				dl_p16(p + at, FK.wpt[i].number);
				p[at + 2] = FK.wpt[i].symbol;
				dl_p32(p + at + 3, (uint32_t)FK.wpt[i].lat);
				dl_p32(p + at + 7, (uint32_t)FK.wpt[i].lon);
				dl_p16(p + at + 11, (uint16_t)FK.wpt[i].alt);
				dl_p32(p + at + 13, FK.wpt[i].time);
				p[at + 17] = (uint8_t)l;
				memcpy(p + at + 18, FK.wpt[i].name, (size_t)l);
				at += 18 + l;
			} else {
				int l = (int)strlen(FK.crs[i].name), need = 4 + l + 2 * FK.crs[i].n;
				if (at + need > DL_REPLY_MAX || count == 255) {
					next = slot;
					break;
				}
				dl_p16(p + at, FK.crs[i].number);
				p[at + 2] = (uint8_t)l;
				memcpy(p + at + 3, FK.crs[i].name, (size_t)l);
				p[at + 3 + l] = FK.crs[i].n;
				for (int k = 0; k < FK.crs[i].n; k++)
					dl_p16(p + at + 4 + l + 2 * k, FK.crs[i].wpt[k]);
				at += need;
			}
			count++;
		}
		dl_p16(p + 1, (uint16_t)next);
		p[3] = (uint8_t)count;
		return at;
	}
	default: break;
	}
	p[0] = DL_BAD_ARG;
	return 1;
}

// Packet mode, as core/aprs has it: a ring of 512 bytes for what is heard, two of ours at most waiting for the air, eight at
// once and then one every 2 s, and 30 s from the last POLL that asked for it
static uint8_t heard_ring[512];
static int heard_n;
static uint8_t air_f[2][328];
static int air_n[2], tokens = 8;
static uint32_t air_at, token_ms;
static void pkt_off(void)
{
	FK.pkt_on = false;
	heard_n = 0;
	FK.pkt_dropped += (uint32_t)FK.npkt_air;
	FK.npkt_air = 0;
}
void fake_pkt_time(void)
{
	if (FK.pkt_on && (FK.ms - FK.pkt_ask_ms > 30000u || FK.pkt_kiss))
		pkt_off();
	while (tokens < 8 && FK.ms - token_ms >= 2000u) {
		tokens++;
		token_ms += 2000u;
	}
	if (tokens == 8)
		token_ms = FK.ms;
	while (FK.npkt_air && (int32_t)(FK.ms - air_at) >= 0) {
		if (FK.pkt_no) {
			FK.pkt_dropped++;
		} else {
			FK.pkt_sent++;
			if (FK.pkt_air)
				FK.pkt_air(air_f[0], air_n[0]);
		}
		memcpy(air_f[0], air_f[1], sizeof(air_f[0]));
		air_n[0] = air_n[1];
		FK.npkt_air--;
		air_at = FK.ms + 250u + (uint32_t)air_n[0] * 20u / 3u;
	}
}
void fake_pkt_hear(const uint8_t *f, int n)
{
	fake_pkt_time();
	if (!FK.pkt_on || FK.pkt_deaf)
		return;
	if (heard_n + 2 + n > (int)sizeof(heard_ring)) {
		FK.pkt_lost++;
		return;
	}
	dl_p16(heard_ring + heard_n, (uint16_t)n);
	memcpy(heard_ring + heard_n + 2, f, (size_t)n);
	heard_n += 2 + n;
	FK.pkt_heard++;
}
static int pkt_send(int n)		// a frame that was put: what SEND says to it
{
	int at = 0, addrs = 0;
	if (!FK.pkt_on)
		return 1;
	do
		at += 7, addrs++;
	while (at < n && !(stage[at - 1] & 1) && addrs < 10);
	if (n > (int)sizeof(stage) || at >= n || addrs < 2 || !(stage[at - 1] & 1))
		return 2;
	if (!FK.call[0])
		return 4;
	for (int i = 0; i < 6; i++) {
		const size_t k = strcspn(FK.call, "-");
		if (stage[7 + i] != (uint8_t)((i < (int)k ? FK.call[i] : ' ') << 1))
			return 3;
	}
	if (FK.pkt_no || FK.pkt_deaf || FK.rx_hz != FK.tx_hz)
		return 5;
	if (FK.npkt_air == 2 || !tokens)
		return 6;
	tokens--;
	if (!FK.npkt_air)
		air_at = FK.ms + 250u + (uint32_t)n * 20u / 3u;
	memcpy(air_f[FK.npkt_air], stage, (size_t)n);
	air_n[FK.npkt_air++] = n;
	return 0;
}

static int pkt(const uint8_t *q, int len, uint8_t *p)
{
	fake_pkt_time();
	if (!FK.has_pkt || len < 1) {
		p[0] = (uint8_t)(FK.has_pkt ? DL_BAD_ARG : DL_UNAVAILABLE);
		return 1;
	}
	p[0] = DL_OK;
	switch (q[0]) {
	case 0: {			// POLL: debuglink_pkt.c's poll()
		if (len != 2 || q[1] > 2)
			break;
		int k = (int)strlen(FK.call);
		const bool can = FK.tx_hz == FK.rx_hz && !FK.pkt_no && !FK.pkt_deaf;
		if (q[1] == 0) {
			FK.pkt_ends++;
			pkt_off();
		} else if (q[1] == 1 && !FK.pkt_kiss) {
			FK.pkt_on = true;
			FK.pkt_ask_ms = FK.ms;
		}
		p[1] = 1;
		p[2] = (uint8_t)((FK.pkt_on ? 1 : 0) | (FK.pkt_kiss ? 2 : 0) | (FK.pkt_deaf ? 0 : 4) | (FK.npkt_air ? 16 : 0) |
				 (FK.msg_pending ? 32 : 0) | (can ? 64 : 0));
		dl_p32(p + 3, FK.rx_hz);
		dl_p32(p + 7, can ? FK.tx_hz : 0);
		dl_p16(p + 11, (uint16_t)heard_n);
		p[13] = (uint8_t)FK.npkt_air;
		p[14] = (uint8_t)tokens;
		dl_p32(p + 15, FK.pkt_heard);
		dl_p32(p + 19, FK.pkt_sent);
		dl_p32(p + 23, FK.pkt_dropped);
		dl_p32(p + 27, FK.pkt_lost);
		dl_p32(p + 31, FK.msg_serial);
		p[35] = (uint8_t)k;
		memcpy(p + 36, FK.call, (size_t)k);
		return 36 + k;
	}
	case 1: {			// READ
		if (len != 1)
			break;
		int at = 0;
		p[1] = 0;
		while (at < heard_n) {
			p[1]++;
			at += 2 + dl_u16(heard_ring + at);
		}
		memcpy(p + 2, heard_ring, (size_t)heard_n);
		heard_n = 0;
		return 2 + at;
	}
	case 2: {			// PUT
		if (len < 3)
			break;
		int at = dl_u16(q + 1), n = len - 3;
		if (at + n > (int)sizeof(stage))
			break;
		memcpy(stage + at, q + 3, (size_t)n);
		return 1;
	}
	case 3:				// SEND
		if (len != 3)
			break;
		p[1] = (uint8_t)pkt_send(dl_u16(q + 1));
		return 2;
	case 4: {			// MSGS
		if (len != 1)
			break;
		int at = 2;
		p[1] = (uint8_t)FK.nmsg;
		for (int i = 0; i < FK.nmsg; i++) {
			const fk_msg_t *m = &FK.msg[i];
			int c = (int)strlen(m->from), no = (int)strlen(m->msgno), t = (int)strlen(m->text);
			p[at] = m->state;
			p[at + 1] = m->read;
			dl_p32(p + at + 2, m->ms);
			dl_p32(p + at + 6, (FK.ms - m->ms) / 1000u);
			p[at + 10] = (uint8_t)c;
			memcpy(p + at + 11, m->from, (size_t)c);
			p[at + 11 + c] = (uint8_t)no;
			memcpy(p + at + 12 + c, m->msgno, (size_t)no);
			p[at + 12 + c + no] = (uint8_t)t;
			memcpy(p + at + 13 + c + no, m->text, (size_t)t);
			at += 13 + c + no + t;
		}
		return at;
	}
	case 5: {			// MSG_SEND: options, the length of the "CALL text" put
		int n = len == 4 ? dl_u16(q + 2) : 0;
		char line[9 + 1 + 67 + 1];
		if (n < 3 || n > (int)sizeof(line) - 1)
			break;
		memcpy(line, stage, (size_t)n);
		line[n] = 0;
		char *text = strchr(line, ' ');
		if (!text || text == line || !text[1] || (int)strlen(line) != n)
			break;
		*text++ = 0;
		if (FK.refuse_msg || FK.msg_pending || !FK.call[0]) {
			p[0] = DL_REFUSED;
			return 1;
		}
		FK.last_opts = q[1];
		fk_msg_t *m = msg_push();
		m->state = (uint8_t)(q[1] & 1 ? 1 : 3);	// being sent until its ack, or sent with none asked for
		m->read = 1;
		snprintf(m->from, sizeof(m->from), "%s", line);
		snprintf(m->text, sizeof(m->text), "%s", text);
		if (q[1] & 1) {
			static int no;
			snprintf(m->msgno, sizeof(m->msgno), "%d", ++no);
			FK.msg_pending = true;
		}
		return 1;
	}
	case 6:
	case 7: {			// MSG_READ, MSG_DEL: the entry and its time, as MSGS gave them
		if (len != 6 || q[1] >= FK.nmsg || FK.msg[q[1]].ms != dl_u32(q + 2))
			break;
		if (q[0] == 6) {
			FK.msg[q[1]].read = 1;
		} else {
			if (FK.msg[q[1]].state == 1)
				FK.msg_pending = false;
			memmove(&FK.msg[q[1]], &FK.msg[q[1] + 1], sizeof(FK.msg[0]) * (size_t)(FK.nmsg - q[1] - 1));
			FK.nmsg--;
		}
		FK.msg_serial++;
		return 1;
	}
	default: break;
	}
	p[0] = DL_BAD_ARG;
	return 1;
}

static int aprs(const uint8_t *q, int len, uint8_t *p)
{
	p[0] = (uint8_t)(FK.has_aprs ? DL_OK : DL_UNAVAILABLE);
	if (!FK.has_aprs || len < 1)
		return 1;
	if (q[0] == 1) {		// SEND_NOW
		FK.beacons_asked++;
		if (FK.refuse_beacon || !FK.call[0] || !FK.pos_valid)
			p[0] = DL_REFUSED;
	} else if (q[0] == 5 && len == 6) {	// SET: field, value
		uint32_t v = dl_u32(q + 2);
		if (q[1] == 1 && v == 3)
			FK.aprs_hz = 144575000;
		else if (q[1] == 3 && v <= 15)
			FK.ssid = (int)v;
		else if (q[1] == 24 && FK.aprs_power >= 0 && v <= (uint32_t)FK.levels) {
			FK.aprs_power = (int)v;
			FK.power_sets++;
		} else if (q[1] == 29 && v >= 430000000u && v <= 440000000u)
			fake_link_hz(v);
		else
			p[0] = DL_BAD_ARG;
	} else {
		p[0] = DL_BAD_ARG;
	}
	return 1;
}

static int radio(const uint8_t *q, int len, uint8_t *p)	// what its keys do. Its power: a step, round and round, done a moment later
{
	p[0] = DL_OK;
	if (len != 2 || q[0] != 7) {
		p[0] = DL_BAD_ARG;
	} else if (FK.step) {
		p[0] = DL_BUSY;
	} else {
		FK.step = (int8_t)q[1];
		FK.step_ms = FK.ms + 30;
		FK.power_sets++;
	}
	return 1;
}

// ---- Pictures, and voice: a stream that is taken ahead of what goes out, some of it at a time ----------------------
#define RING 2048u
typedef struct { uint8_t line, what; uint16_t n; } tscan_t;
static const struct { uint16_t lines, periods; uint8_t per, n; tscan_t s[4]; float ms; } tvm[11] = {
	{ 240, 240, 1, 2, { { 0, 0, 320 }, { 0, 6, 160 } }, 150 },
	{ 240, 240, 1, 3, { { 0, 0, 320 }, { 0, 4, 160 }, { 0, 5, 160 } }, 300 },
	{ 256, 256, 1, 3, { { 0, 2, 320 }, { 0, 3, 320 }, { 0, 1, 320 } }, 446.446f },
	{ 256, 256, 1, 3, { { 0, 2, 240 }, { 0, 3, 240 }, { 0, 1, 240 } }, 226.798f },
	{ 256, 256, 1, 3, { { 0, 2, 320 }, { 0, 3, 320 }, { 0, 1, 320 } }, 428.22f },
	{ 256, 256, 1, 3, { { 0, 2, 320 }, { 0, 3, 320 }, { 0, 1, 320 } }, 277.692f },
	{ 256, 256, 1, 3, { { 0, 2, 320 }, { 0, 3, 320 }, { 0, 1, 320 } }, 1050.3f },
	{ 256, 128, 2, 4, { { 0, 0, 320 }, { 0, 4, 160 }, { 0, 5, 160 }, { 1, 0, 320 } }, 388.16f },
	{ 256, 128, 2, 4, { { 0, 0, 320 }, { 0, 4, 160 }, { 0, 5, 160 }, { 1, 0, 320 } }, 703.04f },
	{ 496, 248, 2, 4, { { 0, 0, 480 }, { 0, 4, 240 }, { 0, 5, 240 }, { 1, 0, 480 } }, 508.48f },
	{ 496, 248, 2, 4, { { 0, 0, 640 }, { 0, 4, 320 }, { 0, 5, 320 }, { 1, 0, 640 } }, 754.24f },
};
static uint32_t period_of(int m)
{
	uint32_t n = 0;
	for (int i = 0; i < tvm[m].n; i++)
		n += tvm[m].s[i].n * 3u / 4u;
	return n;
}

static void tv_run(void)		// ... as far as it is now
{
	if (!FK.tv_host || !FK.tv_go)
		return;
	if (FK.tv_tx != 2) {
		if (FK.tv_wait)
			return;
		if (FK.tv_refuse) {
			FK.tv_tx = 5;
			FK.tv_host = false;
			return;
		}
		FK.tv_tx = 2;
		FK.tv_ms = FK.ms + 1000;	// (its header)
	}
	const uint32_t per = period_of(FK.tv_mode);
	while (FK.tv_line < tvm[FK.tv_mode].lines &&
	       (int32_t)(FK.ms - FK.tv_ms) > (int32_t)((float)(FK.tv_line / tvm[FK.tv_mode].per) * tvm[FK.tv_mode].ms)) {
		// a line begins: what of it isn't there goes out grey, and isn't waited for
		FK.tv_rd += per;
		if (FK.tv_wr < FK.tv_rd) {
			FK.tv_grey++;
			FK.tv_wr = FK.tv_rd;
		}
		FK.tv_line = (uint16_t)(FK.tv_line + tvm[FK.tv_mode].per);
	}
	if (FK.tv_line >= tvm[FK.tv_mode].lines && FK.tv_rd >= FK.tv_total) {
		FK.tv_tx = 3;
		FK.tv_host = false;
	}
}

static int piece(const uint8_t *q, int len, uint8_t *p, bool there, uint8_t *got, uint32_t room, uint32_t total, uint32_t *wr, uint32_t rd)
{
	if (len < 5)
		return p[0] = DL_BAD_ARG, 1;
	if (!there)
		return p[0] = DL_UNAVAILABLE, 1;
	const uint32_t at = dl_u32(q + 1);
	if (at <= *wr)
		for (int i = (int)(*wr - at); i < len - 5 && *wr < total && *wr < rd + RING && *wr < room; i++)
			got[(*wr)++] = q[5 + i];
	dl_p32(p + 1, *wr);
	dl_p32(p + 5, rd);
	return 9;
}

static int sstv(const uint8_t *q, int len, uint8_t *p)
{
	tv_run();
	if (!FK.has_tv)
		return p[0] = DL_UNAVAILABLE, 1;
	switch (len ? q[0] : 99) {
	case 0:
		memset(p + 1, 0, 34);
		p[1] = 1;
		p[2] = (uint8_t)((FK.tv_open ? 1 : 0) | (FK.tv_host ? 2 : 0));
		p[3] = FK.tv_rx;
		p[7] = 40;
		p[12] = FK.tv_tx;
		p[13] = FK.tv_mode;
		p[14] = 2;
		dl_p16(p + 15, FK.tv_line);
		dl_p16(p + 17, tvm[FK.tv_mode].lines);
		dl_p16(p + 19, FK.tv_grey);
		dl_p32(p + 21, FK.tv_wr);
		dl_p32(p + 25, FK.tv_rd);
		dl_p32(p + 29, FK.tv_total);
		dl_p16(p + 33, RING);
		return 35;
	case 1: {
		if (len < 3 || len < 3 + q[2] || q[2] > 10 || q[1] > 10)
			return p[0] = DL_BAD_ARG, 1;
		if (!FK.tv_open)
			return p[0] = DL_UNAVAILABLE, 1;
		if (FK.tv_busy > 0 || FK.tv_host)
			return FK.tv_busy--, p[0] = DL_BUSY, 1;
		const int m = q[1];
		memcpy(FK.tv_call, q + 3, q[2]);
		FK.tv_call[q[2]] = 0;
		FK.tv_mode = (uint8_t)m;
		FK.tv_host = true;
		FK.tv_go = false;
		FK.tv_tx = 0;
		FK.tv_wr = FK.tv_rd = 0;
		FK.tv_line = FK.tv_grey = 0;
		FK.tv_total = period_of(m) * tvm[m].periods;
		dl_p32(p + 1, FK.tv_total);
		dl_p16(p + 5, RING);
		dl_p16(p + 7, tvm[m].lines);
		dl_p16(p + 9, tvm[m].periods);
		p[11] = tvm[m].per;
		p[12] = tvm[m].n;
		p[13] = 0;
		for (int i = 0; i < tvm[m].n; i++) {
			p[14 + 4 * i] = tvm[m].s[i].line;
			p[15 + 4 * i] = tvm[m].s[i].what;
			dl_p16(p + 16 + 4 * i, tvm[m].s[i].n);
		}
		return 14 + 4 * tvm[m].n;
	}
	case 2: return piece(q, len, p, FK.tv_host, FK.tv_got, sizeof(FK.tv_got), FK.tv_total, &FK.tv_wr, FK.tv_rd);
	case 3:
		if (!FK.tv_host)
			return p[0] = DL_UNAVAILABLE, 1;
		FK.tv_go = true;
		if (FK.tv_tx < 2)
			FK.tv_tx = 1;
		return 1;
	case 4:
		if (FK.tv_host)
			FK.tv_tx = 4;
		FK.tv_host = false;
		return 1;
	case 5: {
		if (!FK.tv_open)
			return p[0] = DL_UNAVAILABLE, 1;
		// what has come since: it keeps seven blocks, and what there is no room for is lost. Without being asked for two
		// seconds it stops, and begins again from nothing
		if (!FK.tv_fwd_ms || FK.ms - FK.tv_track_ms > 2000u) {
			FK.tv_fwd_ms = FK.ms;
			FK.tv_track_at = 0;
		}
		FK.tv_track_ms = FK.ms;
		uint32_t ready = ((FK.ms - FK.tv_fwd_ms) * 4u - FK.tv_track_at) / 128u, lost = 0;
		if (ready > 7) {
			lost = (ready - 7) * 128u;
			ready = 7;
			FK.tv_track_at += lost;
			FK.tv_lost += lost;
		}
		p[1] = (uint8_t)ready;
		dl_p16(p + 2, (uint16_t)(lost / 128u));
		for (uint32_t i = 0; i < ready; i++, FK.tv_track_at += 128) {
			uint8_t *b = p + 4 + i * 136;
			dl_p32(b, FK.tv_track_at);
			dl_p32(b + 4, FK.tv_air_sent);
			for (uint32_t k = 0; k < 128; k++) {
				const uint32_t at = FK.tv_fwd_ms * 4u + FK.tv_track_at + k - FK.tv_air_ms * 4u;
				b[8 + k] = FK.tv_air && at < FK.tv_air_n ? FK.tv_air[at] : (uint8_t)(110 + (at * 2654435761u >> 24) % 90u);	// (noise)
			}
		}
		return 4 + (int)ready * 136;
	}
	default: return p[0] = DL_BAD_ARG, 1;
	}
}

static void say_run(void)
{
	if (!FK.say_host || !FK.say_go)
		return;
	if (FK.say_state < 2) {
		if (FK.tv_wait)
			return;
		FK.say_state = 2;
		FK.say_ms = FK.ms + 150;
	}
	while (FK.say_state == 2 && (int32_t)(FK.ms - FK.say_ms) >= 0) {	// 3 bytes a millisecond; a held sample where there are none
		FK.say_ms++;
		if (FK.say_rd + 3 <= FK.say_wr || (FK.say_wr == FK.say_total && FK.say_rd < FK.say_total)) {
			FK.say_rd = FK.say_rd + 3 < FK.say_total ? FK.say_rd + 3 : FK.say_total;
		} else if (FK.say_rd >= FK.say_total) {
			FK.say_state = 3;
			FK.say_ms += 3500;		// a pause, and its callsign in Morse
		} else if (++FK.say_silent > 2000) {
			FK.say_state = 5;
			FK.say_why = 3;
			FK.say_host = false;
			return;
		}
	}
	if (FK.say_state == 3 && (int32_t)(FK.ms - FK.say_ms) >= 0) {
		FK.say_state = 4;
		FK.say_host = false;
	}
}

static int voice(const uint8_t *q, int len, uint8_t *p)
{
	say_run();
	if (!FK.has_say)
		return p[0] = DL_UNAVAILABLE, 1;
	switch (len ? q[0] : 99) {
	case 0: {
		char call[12];
		snprintf(call, sizeof(call), "%s", FK.call);
		if (strchr(call, '-'))
			*strchr(call, '-') = 0;
		const int k = (int)strlen(call);
		memset(p + 1, 0, 42);
		p[1] = 1;
		p[2] = (uint8_t)((FK.say_host ? 1 : 0) | (FK.say_state == 2 || FK.say_state == 3 ? 2 : 0) | (FK.say_narrow ? 4 : 0));
		p[3] = FK.say_state;
		p[4] = FK.say_why;
		dl_p16(p + 6, FK.say_number);
		dl_p32(p + 8, FK.say_wr);
		dl_p32(p + 12, FK.say_rd);
		dl_p32(p + 16, FK.say_total);
		dl_p32(p + 20, FK.say_rd / 3u);
		dl_p32(p + 24, FK.say_silent);
		dl_p16(p + 28, RING);
		dl_p16(p + 30, 6000);
		dl_p16(p + 32, 140);
		p[34] = FK.say_can ? FK.say_can : FK.tv_wait ? 6 : 0;
		p[35] = FK.say_deny;
		dl_p32(p + 36, FK.tx_hz);
		dl_p16(p + 40, FK.say_out_s);
		p[42] = (uint8_t)k;
		memcpy(p + 43, call, (size_t)k);
		return 43 + k;
	}
	case 1: {
		if (len < 5 || !dl_u32(q + 1) || dl_u32(q + 1) > 140u * 3000u)
			return p[0] = DL_BAD_ARG, 1;
		if (FK.say_host)
			return p[0] = DL_BUSY, 1;
		const uint32_t n = dl_u32(q + 1), ms = n / 3u, air = 150 + ms + 500 + 3000;
		if (FK.say_can || !FK.call[0] || (FK.say_out_s && air > FK.say_out_s * 1000u)) {
			p[0] = DL_REFUSED;
			p[1] = FK.say_can ? FK.say_can : FK.call[0] ? 12 : 11;
			p[2] = FK.say_deny;
			return 3;
		}
		FK.say_number++;
		FK.say_state = 1;
		FK.say_why = 0;
		FK.say_total = n;
		FK.say_wr = FK.say_rd = FK.say_silent = 0;
		FK.say_host = true;
		FK.say_go = false;
		dl_p16(p + 1, RING);
		dl_p16(p + 3, 6000);
		dl_p32(p + 5, ms);
		dl_p32(p + 9, air);
		return 13;
	}
	case 2: return piece(q, len, p, FK.say_host, FK.say_got, sizeof(FK.say_got), FK.say_total, &FK.say_wr, FK.say_rd);
	case 3:
		if (!FK.say_host)
			return p[0] = DL_UNAVAILABLE, 1;
		FK.say_go = true;
		return 1;
	case 4:
		if (FK.say_host) {
			FK.say_state = 5;
			FK.say_why = 1;
		}
		FK.say_host = false;
		return 1;
	default: return p[0] = DL_BAD_ARG, 1;
	}
}

void fake_tv_ptt(void)
{
	if (FK.tv_host)
		FK.tv_tx = 4;
	FK.tv_host = false;
	if (FK.say_host) {
		FK.say_state = 5;
		FK.say_why = 2;
	}
	FK.say_host = false;
}

static void request(uint8_t cmd, uint8_t seq, const uint8_t *q, int len)
{
	static uint8_t p[DL_REPLY_MAX + 8];
	int n = 1;
	FK.requests++;
	FK.seen[cmd]++;
	last_seq = seq;
	if (FK.step && (int32_t)(FK.ms - FK.step_ms) >= 0) {	// (what RADIO asked for a moment ago)
		FK.level = ((FK.level + FK.step) % FK.levels + FK.levels) % FK.levels;
		FK.step = 0;
	}
	p[0] = DL_OK;
	if (FK.busy > 0 && cmd != DL_PING && cmd != DL_VERSION) {
		FK.busy--;
		p[0] = DL_BUSY;
		send_frame((uint8_t)(cmd | 0x80), seq, p, 1);
		return;
	}
	switch (cmd) {
	case DL_PING:
		memcpy(p + 1, q, (size_t)len);
		n = 1 + len;
		break;
	case DL_VERSION:
		n = 1 + snprintf((char *)p + 1, DL_REPLY_MAX - 1, "proto=1\nview=6\ngit=%s\ngit_time=1798000000\n%s%s%s"
				 "source=official\nrepo=cheeseoverdose/tropo\nboard=%s\nfeatures=%s\ncodec=%s\n"
				 "display=160x128x16\ninset=0,0,0,0\nuptime_ms=%u\nreq_max=64\nreply_max=1024\n"
				 "inject_max_ms=10000\nstart=en\npreset=tropo\noff=\n", FK.git, FK.release[0] ? "release=" : "",
				 FK.release, FK.release[0] ? "\n" : "", FK.board, FK.features, fake_stub_codec(), (unsigned)FK.ms);
		n = n > DL_REPLY_MAX ? DL_REPLY_MAX : n;
		break;
	case DL_INFO_CHIP:		// the HR_C7000's: the UID alone
		memset(p + 1, 0, 29);
		for (int i = 0; i < 12; i++)
			p[7 + i] = (uint8_t)(0x30 + i);
		memset(p + 23, 0xFF, 6);
		p[29] = 1;
		n = 30;
		break;
	case DL_GET_VIEW:
		n = len >= 1 ? view(q[0], p) : -1;
		if (n < 0) {
			p[0] = DL_BAD_ARG;
			n = 1;
		}
		break;
	case DL_NAV: n = nav(q, len, p); break;
	case DL_PKT: n = pkt(q, len, p); break;
	case DL_APRS: n = aprs(q, len, p); break;
	case DL_RADIO: n = radio(q, len, p); break;
	case DL_SSTV: n = sstv(q, len, p); break;
	case DL_VOICE: n = voice(q, len, p); break;
	case DL_SATELLITE: n = satellite(q, len, p); break;
	case DL_DGRAM: n = fake_dgram(q, len, p); break;
	case DL_LINK: n = fake_link(q, len, p); break;
	case DL_CODEPLUG: n = fake_cps(q, len, p); break;
	case DL_STUB: n = fake_stub_enter(q, len, p); break;
	default:
		p[0] = DL_UNKNOWN;
		break;
	}
	send_frame((uint8_t)(cmd | 0x80), seq, p, n);
}

// What comes down the cable: debug frames, and between them lines for the radio's other protocols (a weather
// sentence), as its host port takes them
void fake_feed(const uint8_t *b, int n)
{
	if (fake_stub_feed(b, n) || !FK.on)
		return;
	for (int i = 0; i < n; i++) {
		if (nin < (int)sizeof(in))
			in[nin++] = b[i];
		for (;;) {
			if (!nin)
				break;
			if (in[0] != 0xA5) {	// a line: up to its end
				int e = 0;
				while (e < nin && in[e] != '\n' && in[e] != 0xA5)
					e++;
				if (e == nin && nin < (int)sizeof(in))
					break;
				if (e < nin && in[e] == '\n') {
					int l = e < (int)sizeof(FK.last_line) - 1 ? e : (int)sizeof(FK.last_line) - 1;
					memcpy(FK.last_line, in, (size_t)l);
					FK.last_line[l] = 0;
					while (l && (FK.last_line[l - 1] == '\r'))
						FK.last_line[--l] = 0;
					FK.lines++;
					e++;
				}
				memmove(in, in + e, (size_t)(nin - e));
				nin -= e;
				continue;
			}
			if (nin < 2)
				break;
			if (in[1] != 0x5A) {	// only the 0xA5 is taken
				memmove(in, in + 1, (size_t)(--nin));
				continue;
			}
			if (!FK.tropo) {	// another firmware: these bytes mean nothing to it
				nin = 0;
				break;
			}
			if (nin < 6)
				break;
			int len = dl_u16(in + 4);
			if (len > DL_REQ_MAX) {	// too long: answered as soon as its length has come
				uint8_t e[2] = { DL_TOO_LONG, in[2] };
				send_frame(0xFF, in[3], e, 2);
				memmove(in, in + 6, (size_t)(nin - 6));
				nin -= 6;
				continue;
			}
			if (nin < 8 + len)
				break;
			bool good = dl_crc16(in + 2, (size_t)len + 4) == dl_u16(in + 6 + len);
			if (FK.corrupt_request > 0) {
				FK.corrupt_request--;
				good = false;
			}
			if (!good) {
				uint8_t e[2] = { DL_BAD_CRC, in[2] };
				send_frame(0xFF, in[3], e, 2);
			} else {
				uint8_t q[DL_REQ_MAX];
				memcpy(q, in + 6, (size_t)len);
				request(in[2], in[3], q, len);
			}
			memmove(in, in + 8 + len, (size_t)(nin - 8 - len));
			nin -= 8 + len;
		}
	}
}
