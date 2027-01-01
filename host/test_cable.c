// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The USB cable to a tablet or a computer (main/cable.c, docs/cable.md): every request a tablet's programs make, the
// answers read as they read them, with the real link and services under it; and wrong bytes by the hundred thousand
#include "app.h"
#include "renew.h"
#include "cable.h"
#include "companion.h"
#include "cw.h"
#include "inbox.h"
#include "aprs/ax25.h"
#include "aprs/aprs_fmt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint32_t sim_ms;
extern char sim_put[], sim_said[];
extern int sim_host, sim_off, sim_erases, sim_restarts;
extern uint32_t sim_room, sim_layout;
extern uint8_t *sim_prog;
extern bool sim_prog_fails, sim_prog_whole, sim_trial;
extern const char *sim_settings, *sim_sd;
void sim_gps(const char *line);
bool tnb_glue_init(void);

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("cable: line %d: %s\n", __LINE__, #c); } } while (0)

// ---- The computer's end ---------------------------------------------------------------------------------------------
static uint8_t got[4096];
static size_t ngot;
static int frames;
static int way_out;		// which way the last answer went
static void came(const uint8_t *p, size_t n)
{
	way_out = CABLE_USB;
	frames++;
	if (ngot + n <= sizeof(got)) {
		memcpy(got + ngot, p, n);
		ngot += n;
	}
}
static void came_by_air(const uint8_t *p, size_t n)
{
	came(p, n);
	way_out = CABLE_BLE;
}

static uint16_t crc(const uint8_t *p, size_t n)
{
	uint16_t c = 0xFFFF;
	while (n--) {
		c ^= (uint16_t)(*p++ << 8);
		for (int b = 0; b < 8; b++)
			c = c & 0x8000 ? (uint16_t)(c << 1 ^ 0x1021) : (uint16_t)(c << 1);
	}
	return c;
}

static size_t frame(uint8_t *b, uint8_t cmd, uint8_t seq, const void *p, size_t n)
{
	b[0] = 0xA5;
	b[1] = 0x5A;
	b[2] = cmd;
	b[3] = seq;
	b[4] = (uint8_t)n;
	b[5] = (uint8_t)(n >> 8);
	if (n)
		memcpy(b + 6, p, n);
	uint16_t c = crc(b + 2, n + 4);
	b[6 + n] = (uint8_t)c;
	b[7 + n] = (uint8_t)(c >> 8);
	return n + 8;
}

// A request and its answer: its bytes after the status, *n of them. The status is returned (-1: no answer, or a broken one). It goes the way
// that by says, and its answer has to come back the same way
static uint8_t seq;
static const uint8_t *ans;
static int by = CABLE_USB;
static int ask(uint8_t cmd, const void *p, size_t n, size_t *len)
{
	static uint8_t b[1200];
	ngot = 0;
	frames = 0;
	size_t k = frame(b, cmd, ++seq, p, n);
	// in pieces, as USB hands them over
	for (size_t at = 0; at < k; at += 64)
		cable_feed(by, b + at, k - at < 64 ? k - at : 64);
	if (frames != 1 || way_out != by || ngot < 9 || got[0] != 0xA5 || got[1] != 0x5A || got[2] != (cmd | 0x80) || got[3] != seq)
		return -1;
	size_t m = (size_t)(got[4] | got[5] << 8);
	if (ngot != m + 8 || m > 1024 || crc(got + 2, m + 4) != (got[6 + m] | got[7 + m] << 8))
		return -1;
	ans = got + 7;
	*len = m - 1;
	return got[6];
}
#define ASK(cmd, len, ...) ask(cmd, (const uint8_t[]){ __VA_ARGS__ }, sizeof((const uint8_t[]){ __VA_ARGS__ }), len)
static uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void w32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}
static bool has(const char *text, const char *key, const char *val)	// a line key=val
{
	char want[160];
	snprintf(want, sizeof(want), "%s=%s\n", key, val);
	const char *at = strstr(text, want);
	return at && (at == text || at[-1] == '\n');
}

// ---- The world ------------------------------------------------------------------------------------------------------
static void nmea(const char *body)
{
	unsigned cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	char line[160];
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, cs);
	sim_gps(line);
}

static void fix(int t)
{
	char b[128];
	double lat = 37.7000 + t * 0.0002;
	snprintf(b, sizeof(b), "GNGGA,%02d%02d%02d.00,%02d%07.4f,S,17510.5000,E,2,11,0.8,85.0,M,0.0,M,,", 2 + t / 3600, t / 60 % 60, t % 60,
		 (int)lat, (lat - (int)lat) * 60);
	nmea(b);
	snprintf(b, sizeof(b), "GNRMC,%02d%02d%02d.00,A,%02d%07.4f,S,17510.5000,E,12.0,180.0,281226,,,D", 2 + t / 3600, t / 60 % 60, t % 60,
		 (int)lat, (lat - (int)lat) * 60);
	nmea(b);
	gps_poll();
	navigate_poll(hw_ms());
}

// Another station's APRS frame, as the link hands it on
static void aprs_from(const char *from, const char *info)
{
	ax25_frame_t f;
	memset(&f, 0, sizeof(f));
	ax25_addr_parse("APZTDK", 6, &f.dst);
	ax25_addr_parse(from, strlen(from), &f.src);
	f.control = 3;
	f.pid = 0xF0;
	f.info = (const uint8_t *)info;
	f.info_len = (uint16_t)strlen(info);
	uint8_t buf[300];
	size_t n = ax25_encode(&f, buf, sizeof(buf));
	aprs_on_deliver(from, TL_CALL_ALL, TL_PT_AX25, buf, (uint32_t)n, TL_L_LORA7, -90);
}

static void heard(const char *from, uint8_t top)	// a header of theirs: they are on the link
{
	tl_hdr_t h = { .kind = TL_K_UI, .level = S.calling, .top = top, .nblk = 1, .blen = 100, .burst = 3 };
	snprintf(h.src, sizeof(h.src), "%s", from);
	snprintf(h.dst, sizeof(h.dst), "%s", TL_CALL_ALL);
	uint8_t hb[TL_HDR_LEN];
	tl_hdr_encode(&h, hb);
	tl_rxplan_t plan;
	tl_link_rx_header(&LINK, hb, NULL, -80, hw_ms(), &plan);
	tl_link_rx_end(&LINK, hw_ms());
}

static uint8_t air_frame[2048];
static size_t air_n;
// The link sends what it has, and everybody hears it: no answer. True: something went
static bool send_one(void)
{
	tl_tx_t *tx;
	for (int i = 0; i < 400; i++, sim_ms += 50)
		if (tl_link_poll(&LINK, hw_ms(), &tx)) {
			air_n = 0;
			for (unsigned k = 0; k < tx->nblk; k++) {
				memcpy(air_frame + air_n, tx->blk[k], tx->blen);
				air_n += tx->blen;
			}
			sim_ms += 300;
			tl_link_tx_done(&LINK, hw_ms());
			return true;
		}
	return false;
}

// The whole track read as a tablet reads it, a piece at a time: how many points, and the first one's time
static uint32_t track(uint32_t *first)
{
	uint32_t at = 0xFFFFFFFFu, total = 0, last = 0;
	uint16_t idx = 0xFFFF;
	size_t n;
	for (int i = 0; i < 100; i++) {
		uint8_t q[8] = { 1 };
		w32(q + 1, at);
		q[5] = (uint8_t)idx;
		q[6] = (uint8_t)(idx >> 8);
		CHECK(ask(0x29, q, 8, &n) == 0 && n == 8u + 15u * ans[1]);
		for (unsigned p = 0; p < ans[1]; p++) {
			uint32_t t = u32(ans + 8 + 15 * p + 8);
			CHECK(t > last);
			last = t;
			if (total + p == 0)
				*first = t;
		}
		total += ans[1];
		at = u32(ans + 2);
		idx = u16(ans + 6);
		if (!(ans[0] & 2))
			break;
	}
	return total;
}

int main(void)
{
	size_t n;
	sim_ms = 5000;
	sim_sd = "/tmp";
	remove("/tmp/tdeck_msgs.bin");
	settings_load();
	tnb_glue_init();
	renew_init();
	navigate_init(hw_ms());
	weather_init();
	gps_start();
	aprs_start();
	cw_start();
	radio_start();
	app_wx_sources();
	cable_init(CABLE_USB, came);
	cable_init(CABLE_BLE, came_by_air);
	CHECK(S.freq_hz == 865000000u && S.calling == TL_L_LORA7 && S.power_dbm == 22 && freq_ok(S.freq_hz));

	// ---- who it is
	CHECK(!cable_there() && !cable_spoke(CABLE_USB));
	CHECK(ask(0x01, "tropo", 5, &n) == 0 && n == 5 && memcmp(ans, "tropo", 5) == 0);
	CHECK(cable_there() && cable_spoke(CABLE_USB));
	CHECK(ask(0x02, NULL, 0, &n) == 0);
	char v[1100];
	memcpy(v, ans, n);
	v[n] = 0;
	CHECK(has(v, "board", "T-BEAM-SUPREME") && has(v, "radio", "SX1262, 865 MHz") && has(v, "req_max", "1024"));
	CHECK(strstr(v, "features=NAV,NAV_FORGET,PACKET,LINK_MSG,BOARD,MSG_ALL,POWER_OFF,SKY,PROGRAM\n") != NULL);
	CHECK(ask(0x0B, NULL, 0, &n) == 0 && n == 29 && memcmp(ans + 6, "TBSUPR\1\2\3\4\5\6", 12) == 0);
	CHECK(ask(0x2A, "\0", 1, &n) == 1 && ask(0x26, "\0", 1, &n) == 1);	// SSTV, satellites: not here

	// ---- frames gone wrong
	uint8_t b[1300];
	size_t k = frame(b, 0x01, 9, "x", 1);
	b[6] ^= 1;
	ngot = 0;
	cable_feed(CABLE_USB, b, k);
	CHECK(ngot == 10 && got[2] == 0xFF && got[6] == 5 && got[7] == 0x01);		// its CRC
	b[4] = 0x01;
	b[5] = 0x04;
	ngot = 0;
	cable_feed(CABLE_USB, b, 6);
	CHECK(ngot == 10 && got[2] == 0xFF && got[6] == 6);				// 1025 bytes: too long
	k = frame(b, 0x01, 10, "abc", 3);
	ngot = 0;
	cable_feed(CABLE_USB, b, 5);		// half of one, and nothing more
	sim_ms += 600;
	cable_feed(CABLE_USB, b, k);		// a whole one after it
	CHECK(ngot == 12 && got[2] == 0x81 && memcmp(got + 7, "abc", 3) == 0);
	static uint8_t big[1024];
	memset(big, 0x5A, sizeof(big));
	CHECK(ask(0x01, big, sizeof(big), &n) == 0 && n == 1023);

	// ---- no callsign, no fix: nothing can go
	CHECK(ASK(0x11, &n, 1) == 7);
	CHECK(ASK(0x09, &n, 13) == 0);
	memcpy(v, ans + 5, n - 5);
	v[n - 5] = 0;
	CHECK(ans[4] == 14 && has(v, "aprs.built", "1") && has(v, "aprs.way", "link") && has(v, "aprs.block", "no_call") && has(v, "aprs.freq_hz", "865000000"));
	uint8_t bg[40] = { 16, 1, 0, 0, 0, TL_PT_TEXT, 1 };
	w32(bg + 11, 5);
	memcpy(bg + 19, "ZL2XYZ-7", 8);
	CHECK(ask(0x2F, bg, 27, &n) == 0 && ans[0] == COMP_E_NOCALL && n > 10);
	snprintf(S.call, sizeof(S.call), "ZL0TST");
	S.ssid = 7;
	radio_reconfigure();

	// ---- GPS: where it is, the track, the waypoints, and a day of the track deleted
	CHECK(ASK(0x29, &n, 0) == 0 && n == 78 && (ans[1] & 1) && !(ans[1] & 2) && u32(ans + 47) == 0xFFFFFFFFu);
	for (int t = 0; t < 400; t++) {
		sim_ms += 1000;
		fix(t);
	}
	CHECK(ASK(0x29, &n, 0) == 0 && (ans[1] & 2) && (int32_t)u32(ans + 25) < -377000000 && (int32_t)u32(ans + 29) > 1751700000);
	uint32_t points = u32(ans + 5);
	CHECK(points > 60 && u32(ans + 47) < 2000 && ans[45] == 11);
	uint32_t first_t = 0, total = track(&first_t);
	CHECK(total == points);
	navigate_mark_at(-377900000, 1751750000, "HUT");
	navigate_poll(hw_ms());
	navigate_mark_at(-377950000, 1751760000, "RIVER");
	navigate_poll(hw_ms());
	CHECK(ASK(0x29, &n, 2, 0, 0) == 0 && u16(ans) == 0xFFFF && ans[2] == 2 && memcmp(ans + 3 + 18, "HUT", 3) == 0);
	CHECK(ASK(0x29, &n, 3, 0, 0) == 0 && u16(ans) == 0xFFFF && ans[2] == 0);
	uint8_t fg[9] = { 4 };
	w32(fg + 1, first_t);
	w32(fg + 5, first_t + 100);
	CHECK(ask(0x29, fg, 9, &n) == 0 && ans[0] == 1);
	uint16_t done = u16(ans + 1);
	for (int i = 0; i < 200; i++) {
		sim_ms += 100;
		navigate_poll(hw_ms());
	}
	memset(fg + 1, 0, 8);
	CHECK(ask(0x29, fg, 9, &n) == 0 && ans[0] == 0 && u16(ans + 1) == done + 1);
	uint32_t t1 = 0, left = track(&t1);
	CHECK(left < total && left > 0 && t1 >= first_t + 100);
	CHECK(ASK(0x29, &n, 9) == 2 && ASK(0x29, &n, 1) == 2);

	// ---- the position beacon, asked for on the tablet: its settings, and that it went
	uint8_t st[6] = { 5, 3, 9, 0, 0, 0 };
	CHECK(ask(0x11, st, 6, &n) == 0 && S.ssid == 9);
	st[2] = 16;
	CHECK(ask(0x11, st, 6, &n) == 2 && S.ssid == 9);
	st[1] = 27;
	st[2] = 2;
	CHECK(ask(0x11, st, 6, &n) == 2);
	st[2] = 1;
	CHECK(ask(0x11, st, 6, &n) == 0 && !board_beacon_wx());
	st[2] = 0;
	CHECK(ask(0x11, st, 6, &n) == 0 && board_beacon_wx());
	st[1] = 29;
	w32(st + 2, 869500000u);
	CHECK(ask(0x11, st, 6, &n) == 2 && S.freq_hz == 865000000u);	// 2 mW is all that is allowed there
	w32(st + 2, 866000000u);
	CHECK(ask(0x11, st, 6, &n) == 0 && S.freq_hz == 866000000u);
	radio_reconfigure();
	fix(401);
	CHECK(ASK(0x11, &n, 1) == 0);
	CHECK(ASK(0x09, &n, 13) == 0);
	memcpy(v, ans + 5, n - 5);
	v[n - 5] = 0;
	CHECK(has(v, "aprs.call", "ZL0TST-9") && has(v, "aprs.block", "ok") && has(v, "aprs.rf_sent", "0") && has(v, "aprs.last_why", "manual"));
	CHECK(send_one());
	CHECK(ASK(0x09, &n, 13) == 0);
	memcpy(v, ans + 5, n - 5);
	v[n - 5] = 0;
	CHECK(has(v, "aprs.rf_sent", "1") && strstr(v, "aprs.last_info==") != NULL);
	CHECK(ASK(0x09, &n, 14) == 0 && ans[4] == 0xFF);
	memcpy(v, ans + 5, n - 5);
	v[n - 5] = 0;
	CHECK(has(v, "set.aprs_ssid", "9") && has(v, "set.aprs_wx", "0") && has(v, "set.aprs_tx", "0") && has(v, "set.aprs_link_hz", "866000000"));
	CHECK(ASK(0x09, &n, 40) == 2);

	// ---- the weather a Kestrel on the tablet sends, which goes in the next beacon
	char wx[120], body[100];
	snprintf(body, sizeof(body), "WIMDA,30.0594,I,1.0180,B,14.5,C,,,72.0,,9.5,C,,T,,M,,N,,M");
	unsigned cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	snprintf(wx, sizeof(wx), "$%s*%02X\r\n", body, cs);
	ngot = 0;
	cable_feed(CABLE_USB, (const uint8_t *)wx, strlen(wx));
	CHECK(ngot == 0);
	weather_t w;
	CHECK(weather_local(&w, hw_ms()) && w.temp_c10 == 145 && w.press_hpa10 == 10180 && w.rh10 == 720);
	fix(402);
	CHECK(ASK(0x11, &n, 1) == 0 && send_one());
	CHECK(strstr(BCN.info, "14.5C 72%") != NULL);

	// ---- packet: the frames heard only while it is asked for; ours only from our own callsign
	aprs_from("ZL2XYZ-7", "=3740.00S/17510.00E[early");
	CHECK(ASK(0x2B, &n, 0, 2) == 0 && !(ans[1] & 1) && (ans[1] & 64) && u32(ans + 2) == 866000000u && ans[34] == 8 && memcmp(ans + 35, "ZL0TST-9", 8) == 0);
	CHECK(ASK(0x2B, &n, 1) == 0 && ans[0] == 0);
	CHECK(ASK(0x2B, &n, 0, 1) == 0 && (ans[1] & 1));
	aprs_from("ZL2XYZ-7", "=3740.00S/17510.00E[one");
	aprs_from("ZL2XYZ-7", "=3740.00S/17510.00E[two");
	CHECK(ASK(0x2B, &n, 1) == 0 && ans[0] == 2);
	ax25_frame_t f;
	CHECK(ax25_decode(ans + 3, u16(ans + 1), &f) && strcmp(f.src.call, "ZL2XYZ") == 0 && memcmp(f.info + f.info_len - 3, "one", 3) == 0);
	CHECK(ASK(0x2B, &n, 1) == 0 && ans[0] == 0);
	memset(&f, 0, sizeof(f));
	ax25_addr_parse("CQ", 2, &f.dst);
	ax25_addr_parse("ZL0TST-3", 8, &f.src);
	f.control = 3;
	f.pid = 0xF0;
	f.info = (const uint8_t *)"Hello";
	f.info_len = 5;
	uint8_t put[340] = { 2, 0, 0 };
	k = ax25_encode(&f, put + 3, 330);
	CHECK(ask(0x2B, put, k + 3, &n) == 0);
	CHECK(ASK(0x2B, &n, 3, (uint8_t)k, 0) == 0 && ans[0] == 0);
	CHECK(ASK(0x2B, &n, 0, 1) == 0 && ans[12] == 1 && u32(ans + 18) == 0);
	CHECK(send_one());
	CHECK(ASK(0x2B, &n, 0, 1) == 0 && ans[12] == 0 && u32(ans + 18) == 1);
	ax25_addr_parse("ZL2TDK", 6, &f.src);
	k = ax25_encode(&f, put + 3, 330);
	CHECK(ask(0x2B, put, k + 3, &n) == 0 && ASK(0x2B, &n, 3, (uint8_t)k, 0) == 0 && ans[0] == 3);	// not ours
	put[3] = 1;
	CHECK(ask(0x2B, put, k + 3, &n) == 0 && ASK(0x2B, &n, 3, (uint8_t)k, 0) == 0 && ans[0] == 2);	// not a frame
	sim_ms += 31000;
	CHECK(ASK(0x2B, &n, 0, 2) == 0 && !(ans[1] & 1));		// not asked for again: over
	CHECK(ASK(0x2B, &n, 3, (uint8_t)k, 0) == 0 && ans[0] == 1);

	// ---- the APRS messages: one in, one out, marked read, deleted
	CHECK(ASK(0x2B, &n, 0, 2) == 0);
	uint32_t serial = u32(ans + 30);
	aprs_from("ZL2XYZ-7", ":ZL0TST-9 :Kettle's on{41");
	CHECK(ASK(0x2B, &n, 0, 2) == 0 && u32(ans + 30) != serial);
	CHECK(ASK(0x2B, &n, 4) == 0 && ans[0] == 1 && ans[1] == 0 && ans[2] == 0 && ans[11] == 8 && memcmp(ans + 12, "ZL2XYZ-7", 8) == 0);
	uint8_t mark[6] = { 6, 0 };
	memcpy(mark + 2, ans + 3, 4);
	mark[2] ^= 1;
	CHECK(ask(0x2B, mark, 6, &n) == 2);	// another entry's time: the list has moved
	mark[2] ^= 1;
	CHECK(msg_unread() == 1 && ask(0x2B, mark, 6, &n) == 0 && msg_unread() == 0);
	static const char out[] = "zl2xyz-7 On my way";
	put[0] = 2;
	put[1] = put[2] = 0;
	memcpy(put + 3, out, sizeof(out) - 1);
	CHECK(ask(0x2B, put, sizeof(out) + 2, &n) == 0 && ASK(0x2B, &n, 5, 1, (uint8_t)(sizeof(out) - 1), 0) == 0);
	CHECK(ASK(0x2B, &n, 4) == 0 && ans[0] == 2 && ans[1] == 1 && ans[2] == 1 && memcmp(ans + 12, "ZL2XYZ-7", 8) == 0);
	const uint8_t *no = ans + 20;
	char ack[40];
	snprintf(ack, sizeof(ack), ":ZL0TST-9 :ack%.*s", no[0], (const char *)no + 1);
	aprs_from("ZL2XYZ-7", ack);
	CHECK(ASK(0x2B, &n, 4) == 0 && ans[1] == 2);			// delivered
	mark[0] = 7;
	mark[1] = 1;
	CHECK(ask(0x2B, mark, 6, &n) == 0 && msg_count() == 1);
	// from before a restart: known again by its time, once the clock is
	aprs_poll();
	aprs_start();
	CHECK(msg_count() == 1 && msg_at(0)->ms == 0);
	CHECK(ASK(0x2B, &n, 4) == 0 && ans[0] == 1 && u32(ans + 3) == msg_at(0)->time && u32(ans + 7) < 100);
	// to everyone: one that came, and the list says so; and one of the tablet's, that has no number
	aprs_from("ZL2XYZ-7", ":ALL      :Low tide at four");
	CHECK(ASK(0x2B, &n, 4) == 0 && ans[0] == 2 && ans[1] == 0 && ans[2] == 2 && memcmp(ans + 12, "ZL2XYZ-7", 8) == 0 && ans[20] == 0);
	mark[0] = 6;
	mark[1] = 0;
	memcpy(mark + 2, ans + 3, 4);
	CHECK(ask(0x2B, mark, 6, &n) == 0 && ASK(0x2B, &n, 4) == 0 && ans[2] == 3 && msg_unread() == 0);
	static const char to_all[] = "ALL Going in at three";
	put[0] = 2;
	put[1] = put[2] = 0;
	memcpy(put + 3, to_all, sizeof(to_all) - 1);
	CHECK(ask(0x2B, put, sizeof(to_all) + 2, &n) == 0 && ASK(0x2B, &n, 5, 0, (uint8_t)(sizeof(to_all) - 1), 0) == 0);
	CHECK(ASK(0x2B, &n, 4) == 0 && ans[0] == 3 && ans[1] == 1 && ans[2] == 3 && ans[11] == 3 && memcmp(ans + 12, "ALL", 3) == 0 && ans[15] == 0 &&
	      memcmp(ans + 17, "Going in at three", 17) == 0);
	msg_delete_one(0);
	msg_delete_one(0);

	// ---- the link: always on, unless the radio is off
	while (send_one())
		sim_ms += 100;		// what was waiting (the message, the acks) gone
	CHECK(ASK(0x2F, &n, 0, 2) == 0 && ans[0] == 1 && (ans[1] & 7) == 7 && u32(ans + 2) == 866000000u && ans[43] == 8);
	CHECK(ans[44 + 8] == 0 && ans[45 + 8] == 0);
	S.radio_on = false;
	CHECK(ASK(0x2F, &n, 0, 2) == 0 && !(ans[1] & 7));
	CHECK(ask(0x2F, bg, 27, &n) == 0 && ans[0] == COMP_E_RADIO);
	S.radio_on = true;
	heard("ZL2XYZ-7", TL_L_FSK15K);
	CHECK(ASK(0x2F, &n, 24) == 0 && ans[0] >= 1 && n == 5u + 22u * ans[0] && u32(ans + 1) > 10000);
	CHECK(memcmp(ans + 5, "ZL2XYZ-7", 9) == 0 && ans[15] == TL_L_FSK15K && u32(ans + 5 + 18) > 50000);

	// ---- a file for a station, handed over whole; the link asks for an answer and gives up without one
	static uint8_t msg[60000];
	uint32_t head = inbox_file_begin("walk.gpx", msg), size = 20000;
	for (uint32_t i = 0; i < size; i++)
		msg[head + i] = (uint8_t)(i * 7 + (i >> 8));
	inbox_file_end(msg, size);
	uint32_t len = head + size;
	w32(bg + 1, 77);
	bg[5] = TL_PT_FILE;
	bg[6] = 1;
	w32(bg + 7, 0);
	w32(bg + 11, len);
	w32(bg + 15, inbox_crc32(msg, len));
	CHECK(ask(0x2F, bg, 27, &n) == 0 && ans[0] == COMP_OK);
	CHECK(ASK(0x2F, &n, 18) == 2);		// not all of it is there
	for (uint32_t a = 0; a < len; a += 1000) {
		uint8_t q[1024] = { 17 };
		uint32_t m = len - a < 1000 ? len - a : 1000;
		w32(q + 1, a);
		memcpy(q + 5, msg + a, m);
		CHECK(ask(0x2F, q, m + 5, &n) == 0);
		if (a == 3000)
			CHECK(ask(0x2F, q, m + 5, &n) == 0);	// one sent twice is no harm
	}
	CHECK(ASK(0x2F, &n, 18) == 0 && ans[0] == COMP_OK);
	CHECK(ASK(0x2F, &n, 19) == 0 && ans[0] == 1 && u32(ans + 1) == 77 && ans[5] == TL_ST_QUEUED && u32(ans + 11) == len);
	CHECK(send_one());
	CHECK(ASK(0x2F, &n, 19) == 0 && ans[5] == TL_ST_SENDING && u32(ans + 15) > 0);
	uint8_t cn[5] = { 20 };
	w32(cn + 1, 78);
	CHECK(ask(0x2F, cn, 5, &n) == 7);
	w32(cn + 1, 77);
	CHECK(ask(0x2F, cn, 5, &n) == 0);
	for (int i = 0; i < 100 && LINK.wait.active; i++)
		send_one();
	CHECK(ASK(0x2F, &n, 19) == 0 && ans[0] == 1 && ans[5] == TL_ST_FAILED);
	// ... refused before it is sent: too big for the station's level, our own callsign, a file for everyone
	heard("ZL1DMR-7", TL_L_SHARED);
	memcpy(bg + 19, "ZL1DMR-7", 8);
	CHECK(ask(0x2F, bg, 27, &n) == 0 && ans[0] == COMP_E_AIR && memcmp(ans + 1, "Too big", 7) == 0);
	memcpy(bg + 19, "ZL0TST-9", 8);
	CHECK(ask(0x2F, bg, 27, &n) == 0 && ans[0] == COMP_E_SELF);
	memcpy(bg + 19, "QST", 3);
	CHECK(ask(0x2F, bg, 22, &n) == 0 && ans[0] == COMP_E_CALL);
	memcpy(bg + 19, "rubbish!", 8);
	CHECK(ask(0x2F, bg, 27, &n) == 0 && ans[0] == COMP_E_CALL);
	// a text to everyone goes once, unanswered
	w32(bg + 1, 80);
	bg[5] = TL_PT_TEXT;
	bg[6] = 0;
	w32(bg + 11, 9);
	w32(bg + 15, inbox_crc32((const uint8_t *)"Hello all", 9));
	memcpy(bg + 19, "QST", 3);
	CHECK(ask(0x2F, bg, 22, &n) == 0 && ans[0] == COMP_OK);
	uint8_t dq[20] = { 17, 0, 0, 0, 0 };
	memcpy(dq + 5, "Hello alx", 9);
	CHECK(ask(0x2F, dq, 14, &n) == 0 && ASK(0x2F, &n, 18) == 2);	// not what its CRC says
	memcpy(dq + 5, "Hello all", 9);
	CHECK(ask(0x2F, bg, 22, &n) == 0 && ask(0x2F, dq, 14, &n) == 0 && ASK(0x2F, &n, 18) == 0 && ans[0] == COMP_OK);
	CHECK(send_one());
	CHECK(ASK(0x2F, &n, 19) == 0 && u32(ans + 1) == 80 && ans[5] == TL_ST_SENT);

	// ---- what came: it waits for the tablet, whole, in order, until the tablet has it
	aprs_on_deliver("ZL2XYZ-7", "ZL0TST-9", TL_PT_TEXT, (const uint8_t *)"Tea?", 4, TL_L_LORA7, -91);
	aprs_on_deliver("ZL2XYZ-7", "ZL0TST-9", TL_PT_FILE, msg, len, TL_L_FSK15K, -80);
	aprs_on_deliver("ZL2XYZ-7", "ZL0TST-9", TL_PT_MAIL, (const uint8_t *)"mail frame", 10, TL_L_LORA7, -80);
	CHECK(ASK(0x2F, &n, 0, 2) == 0 && ans[44 + 8] == 3);
	uint8_t nx[5] = { 21 };
	w32(nx + 1, 0);
	CHECK(ask(0x2F, nx, 5, &n) == 0 && ans[0] == 3 && ans[5] == TL_PT_TEXT && u32(ans + 13) == 4 && memcmp(ans + 17, "ZL2XYZ-7", 9) == 0 &&
	      memcmp(ans + 27, "ZL0TST-9", 9) == 0 && (int16_t)u16(ans + 7) == -91);
	uint32_t s1 = u32(ans + 1);
	uint8_t tk[9] = { 22 };
	w32(tk + 1, s1);
	CHECK(ask(0x2F, tk, 9, &n) == 0 && n == 4 && memcmp(ans, "Tea?", 4) == 0);
	CHECK(ask(0x2F, nx, 5, &n) == 0 && u32(ans + 1) == s1);		// asked again before it was taken: the same
	w32(nx + 1, s1);
	CHECK(ask(0x2F, nx, 5, &n) == 0 && ans[0] == 2 && ans[5] == TL_PT_FILE && u32(ans + 13) == len);
	uint32_t s2 = u32(ans + 1);
	static uint8_t back[60000];
	w32(tk + 1, s2);
	for (uint32_t a = 0; a < len; a += (uint32_t)n) {
		w32(tk + 5, a);
		CHECK(ask(0x2F, tk, 9, &n) == 0 && n > 0);
		if (!n)
			break;
		memcpy(back + a, ans, n);
	}
	CHECK(memcmp(back, msg, len) == 0);
	w32(tk + 5, len);
	CHECK(ask(0x2F, tk, 9, &n) == 2);
	w32(nx + 1, s2);
	CHECK(ask(0x2F, nx, 5, &n) == 0 && ans[0] == 1 && ans[5] == TL_PT_MAIL);
	w32(nx + 1, u32(ans + 1));
	CHECK(ask(0x2F, nx, 5, &n) == 0 && ans[0] == 0 && n == 1);
	// the radio's own list has the text and the file as well, as lines that aren't APRS messages; seen on the tablet: read
	CHECK(msg_unread() == 2 && (msg_at(0)->flags & MSG_NOTE));
	CHECK(ASK(0x2B, &n, 4) == 0 && ans[0] == 1);
	CHECK(ASK(0x2F, &n, 25) == 0 && msg_unread() == 0);
	// with nobody on the cable: texts and files wait, mail doesn't
	sim_ms += CABLE_AWAY_MS + 1;
	CHECK(!cable_there() && cable_spoke(CABLE_USB));
	aprs_on_deliver("ZL2XYZ-7", "ZL0TST-9", TL_PT_MAIL, (const uint8_t *)"late", 4, TL_L_LORA7, -80);
	for (int i = 0; i < 50; i++) {
		char t[20];
		snprintf(t, sizeof(t), "text %d", i);
		aprs_on_deliver("ZL2XYZ-7", "ZL0TST-9", TL_PT_TEXT, (const uint8_t *)t, (uint32_t)strlen(t), TL_L_LORA7, -80);
	}
	w32(nx + 1, 0);
	CHECK(ask(0x2F, nx, 5, &n) == 0 && ans[0] == 40);		// the oldest ten made room
	w32(tk + 1, u32(ans + 1));
	w32(tk + 5, 0);
	CHECK(ask(0x2F, tk, 9, &n) == 0 && n == 7 && memcmp(ans, "text 10", 7) == 0);
	w32(nx + 1, 0xFFFFFFFFu);
	CHECK(ask(0x2F, nx, 5, &n) == 0 && ans[0] == 0);

	// ---- the board's own settings, longer than one answer holds
	static char lots[3000];
	memset(lots, 'a', sizeof(lots) - 1);
	lots[0] = '{';
	sim_settings = lots;
	uint32_t all = 0;
	char *js = malloc(4000);
	uint8_t gt[6] = { 0, 0 };
	do {
		w32(gt + 2, all);
		CHECK(ask(0x70, gt, 6, &n) == 0 && u32(ans) == sizeof(lots) - 1 && n > 4);
		if (n <= 4)
			break;
		memcpy(js + all, ans + 4, n - 4);
		all += (uint32_t)n - 4;
	} while (all < sizeof(lots) - 1);
	CHECK(all == sizeof(lots) - 1 && memcmp(js, lots, all) == 0);
	free(js);
	CHECK(ASK(0x70, &n, 0, 1, 0, 0, 0, 0) == 0 && memcmp(ans + 4, "{\"battery_pct\":67}", 18) == 0);
	CHECK(ASK(0x70, &n, 0, 2, 0, 0, 0, 0) == 0 && memcmp(ans + 4, "{\"has\":true,\"fix\":", 18) == 0 && u32(ans) == (uint32_t)n - 4 && ans[n - 1] == '}');
	CHECK(ASK(0x70, &n, 0, 3, 0, 0, 0, 0) == 2);
	static const char chg[] = "\1{\"power_dbm\":14}";
	CHECK(ask(0x70, chg, sizeof(chg) - 1, &n) == 0 && memcmp(ans, "{\"refused\":[]}", 14) == 0 && strcmp(sim_put, chg + 1) == 0);
	CHECK(ask(0x70, "\1nonsense", 9, &n) == 2);
	CHECK(ASK(0x70, &n, 2, 1) == 0 && sim_host == 1);
	// switched off: how to switch it on again is the answer
	CHECK(ASK(0x70, &n, 5, 1) == 2 && !sim_off && ASK(0x70, &n, 4) == 2);
	CHECK(ASK(0x70, &n, 5) == 0 && sim_off == 1 && n == 32 && !memcmp(ans, "Press PWR to switch it on again.", 32));
	CHECK(ASK(0x70, &n, 2, 0) == 0 && sim_host == 0);
	CHECK(ASK(0x70, &n, 2, 1) == 0);
	uint8_t tm[9] = { 3 };
	uint64_t ms = 1798500000000ull;	// (28 December 2026)
	w32(tm + 1, (uint32_t)ms);
	w32(tm + 5, (uint32_t)(ms >> 32));
	G.fix = true;
	CHECK(ask(0x70, tm, 9, &n) == 7);	// the GPS has it
	G.fix = false;
	CHECK(ask(0x70, tm, 9, &n) == 0 && app_time() == 1798500000u - 946684800u);

	// ---- the log
	for (int i = 0; i < 300; i++) {
		char l[60];
		snprintf(l, sizeof(l), "I (%d) test: line %d\n", i, i);
		cable_log(l);
	}
	CHECK(ask(0x06, NULL, 0, &n) == 0 && u32(ans) > 50 && ans[4] == 1 && ans[n - 1] == '\n' && memcmp(ans + 5, "I (", 3) == 0);
	int more = 0;
	while (more < 20 && ask(0x06, NULL, 0, &n) == 0 && ans[4])
		more++;
	CHECK(more > 1 && more < 20 && ask(0x06, NULL, 0, &n) == 0 && n == 5);

	// ---- two ways in: each with its own requests, half done or whole, and the answers go back where they were asked
	{
		static const char *const long_ = "{\"board\":\"%01500d\"}";
		static char big[1600];
		snprintf(big, sizeof(big), long_, 7);
		const char *was = sim_settings;
		sim_settings = big;
		uint8_t half[64];
		size_t k = frame(half, 1, 77, "half of it", 10), at = 0;
		cable_feed(CABLE_USB, half, 9);			// begun by the cable...
		by = CABLE_BLE;
		CHECK(!cable_spoke(CABLE_BLE) && ask(0x01, "by air", 6, &n) == 0 && n == 6 && memcmp(ans, "by air", 6) == 0);
		CHECK(cable_spoke(CABLE_BLE) && cable_there());
		ngot = 0;
		frames = 0;
		cable_feed(CABLE_USB, half + 9, k - 9);		// ... and whole all the same
		CHECK(frames == 1 && way_out == CABLE_USB && got[3] == 77 && ngot == 19 && memcmp(got + 7, "half of it", 10) == 0);
		// the settings read by both at once, a piece each in turn
		size_t at2 = 0;
		for (int i = 0; i < 8 && (at < strlen(big) || at2 < strlen(big)); i++) {
			by = i % 2;
			size_t *a = by == CABLE_USB ? &at : &at2;
			if (*a >= strlen(big))
				continue;
			uint8_t q[6] = { 0, 0 };
			w32(q + 2, (uint32_t)*a);
			CHECK(ask(0x70, q, 6, &n) == 0 && u32(ans) == strlen(big) && memcmp(ans + 4, big + *a, n - 4) == 0);
			*a += n - 4;
		}
		CHECK(at == strlen(big) && at2 == strlen(big));
		sim_settings = was;
		// what a tablet runs on is about the cable's power
		by = CABLE_USB;
		CHECK(ASK(0x70, &n, 2, 0) == 0 && sim_host == 0);
		by = CABLE_BLE;
		CHECK(ASK(0x70, &n, 2, 1) == 0 && sim_host == 0);
		// one goes, and the other one goes on with what it had begun
		static const uint8_t begin[19 + 3] = { 16, 9, 0, 0, 0, 4, 0, 0, 0, 0, 0, 3, 0, 0, 0, 1, 2, 3, 4, 'Q', 'S', 'T' };
		by = CABLE_USB;
		CHECK(ask(0x2F, begin, sizeof(begin), &n) == 0 && ans[0] == 0);
		cable_unplugged(CABLE_BLE);
		CHECK(cable_there() && !cable_spoke(CABLE_BLE) && ASK(0x2F, &n, 17, 0, 0, 0, 0, 'a', 'b', 'c') == 0);
	}

	// ---- the plug out: nobody there, and what was half done forgotten
	cable_unplugged(CABLE_USB);
	CHECK(!cable_there() && !cable_spoke(CABLE_USB) && sim_host == 0);
	CHECK(ASK(0x2F, &n, 18) == 2);

	// ---- new firmware by the cable or Bluetooth (main/renew.h)
	{
		enum { SIZE = 200003, PIECE = 976 };
		static uint8_t prog[SIZE], q[5 + PIECE];
		srand(5);
		for (int i = 0; i < SIZE; i++)
			prog[i] = (uint8_t)rand();
		#define ROOM_IS(got_, size_) (n == 26 - 1 && u32(ans) == sim_room && u32(ans + 4) == sim_layout && u32(ans + 8) == (size_) && u32(ans + 12) == (got_))
		#define WHY(t) (n == sizeof(t) - 1 && !memcmp(ans, t, n))
		uint8_t b[17 + 30] = { 1, 1, 2, 3, 4, 5, 6, 7, 8 };
		#define BEGIN(size_, lay, board) (w32(b + 9, size_), w32(b + 13, lay), memcpy(b + 17, board, sizeof(board)), ask(0x71, b, 16 + sizeof(board), &n))
		by = CABLE_BLE;
		CHECK(ASK(0x71, &n, 0) == 0 && ROOM_IS(0, 0) && ans[24] == 0);
		// what it doesn't take: and says why
		CHECK(BEGIN(SIZE, sim_layout, "T-DECK") == 7 && WHY("That is firmware for another radio"));
		CHECK(BEGIN(SIZE, sim_layout + 1, "T-BEAM-SUPREME") == 7 && WHY("This firmware arranges the radio's memory in another way. Install it once by the cable"));
		CHECK(BEGIN(sim_room + 1, sim_layout, "T-BEAM-SUPREME") == 7 && WHY("This firmware is too large for the radio") && BEGIN(1000, sim_layout, "T-BEAM-SUPREME") == 7);
		CHECK(ASK(0x71, &n, 2, 0, 0, 0, 0, 1) == 7 && WHY("No firmware is on its way") && ASK(0x71, &n, 3) == 7 && WHY("Not all of the firmware has come"));
		CHECK(ASK(0x71, &n, 1, 1) == 2 && ASK(0x71, &n, 9) == 2 && ask(0x71, "", 0, &n) == 2 && ASK(0x71, &n, 0, 1) == 2);
		// it comes: a piece that got lost, one that comes twice, and a tablet that goes away in the middle and is back
		CHECK(BEGIN(SIZE, sim_layout, "T-BEAM-SUPREME") == 0 && ROOM_IS(0, SIZE) && !memcmp(ans + 16, b + 1, 8));
		uint32_t at = 0;
		int lost = 0;
		while (at < SIZE) {
			const uint32_t k = SIZE - at < PIECE ? SIZE - at : PIECE;
			q[0] = 2;
			w32(q + 1, at);
			memcpy(q + 5, prog + at, k);
			CHECK(ask(0x71, q, 5 + k, &n) == 0 && ROOM_IS(at + k, SIZE));
			if (at == 97 * PIECE) {		// (the answer to that one never came: it is sent again, and left)
				CHECK(ask(0x71, q, 5 + k, &n) == 0 && ROOM_IS(at + k, SIZE));
				w32(q + 1, at + 2 * k);
				CHECK(ask(0x71, q, 5 + k, &n) == 0 && ROOM_IS(at + k, SIZE));
				cable_unplugged(CABLE_BLE);
				CHECK(BEGIN(SIZE, sim_layout, "T-BEAM-SUPREME") == 0 && ROOM_IS(at + k, SIZE));
				lost++;
			}
			at += k;
			renew_poll();
		}
		CHECK(lost == 1 && !memcmp(sim_prog, prog, SIZE) && sim_prog[SIZE] == 0xFF && sim_erases == 4);	// (four blocks of 64 KB)
		CHECK(!strcmp(sim_said, "New firmware: 100 %") && !sim_restarts);
		q[0] = 2;
		w32(q + 1, SIZE);
		CHECK(ask(0x71, q, 6, &n) == 0 && ROOM_IS(SIZE, SIZE));		// (more than there is to come)
		// not whole: nothing has changed, and it may be sent once more. Another one in its place begins at the beginning
		sim_prog_whole = false;
		CHECK(ASK(0x71, &n, 3) == 7 && WHY("The firmware came damaged. Nothing was changed. Try again"));
		CHECK(ASK(0x71, &n, 0) == 0 && ROOM_IS(0, 0));
		sim_prog_whole = true;
		b[1] = 77;
		CHECK(BEGIN(5000, sim_layout, "T-BEAM-SUPREME") == 0 && ROOM_IS(0, 5000));
		w32(q + 1, 0);
		memcpy(q + 5, prog, PIECE);
		sim_prog_fails = true;
		CHECK(ask(0x71, q, 5 + PIECE, &n) == 7 && WHY("The radio's memory couldn't be written"));
		sim_prog_fails = false;
		for (at = 0; at < 5000; at += PIECE) {
			w32(q + 1, at);
			memcpy(q + 5, prog + 7 + at, PIECE);
			CHECK(ask(0x71, q, 5 + (5000 - at < PIECE ? 5000 - at : PIECE), &n) == 0);
		}
		CHECK(!memcmp(sim_prog, prog + 7, 5000));
		CHECK(ASK(0x71, &n, 4) == 0 && ROOM_IS(0, 0));		// dropped
		b[1] = 78;
		CHECK(BEGIN(5000, sim_layout, "T-BEAM-SUPREME") == 0);
		for (at = 0; at < 5000; at += PIECE) {
			w32(q + 1, at);
			memcpy(q + 5, prog + 9 + at, PIECE);
			CHECK(ask(0x71, q, 5 + (5000 - at < PIECE ? 5000 - at : PIECE), &n) == 0);
		}
		// the answer first, then the restart; asked again meanwhile it says the same
		CHECK(ASK(0x71, &n, 3) == 0 && ROOM_IS(5000, 5000) && ASK(0x71, &n, 3) == 0);
		CHECK(BEGIN(6000, sim_layout, "T-BEAM-SUPREME") == 7 && WHY("The radio is restarting") && ASK(0x71, &n, 4) == 0 && ROOM_IS(5000, 5000));
		sim_ms += 1000;
		renew_poll();
		CHECK(!sim_restarts && !strcmp(sim_said, "New firmware: restarting"));
		sim_ms += 600;
		renew_poll();
		CHECK(sim_restarts == 1 && !memcmp(sim_prog, prog + 9, 5000));
		by = CABLE_USB;
	}

	// ---- anything at all: requests of every kind with anything in them, and bytes that are no requests
	srand(11);
	static const uint8_t cmds[] = { 1, 2, 6, 9, 0x0B, 0x11, 0x29, 0x2B, 0x2F, 0x70, 0x71 };
	for (int i = 0; i < 150000; i++) {
		uint8_t q[1024];
		size_t m = rand() % 4 ? (size_t)(rand() % 40) : (size_t)(rand() % 1025);
		for (size_t j = 0; j < m; j++)
			q[j] = (uint8_t)(rand() % 3 ? rand() % 32 : rand());
		uint8_t c = cmds[(unsigned)rand() % sizeof(cmds)];
		if (c == 0x2F && m)
			q[0] = (uint8_t)(rand() % 2 ? 16 + rand() % 10 : 0);
		if (c == 0x2F && m > 15 && q[0] == 16)
			q[13] = q[14] = 0;	// (a length it has room for, more often)
		int r = ask(c, q, m, &n);
		if (r < 0) {
			CHECK(r >= 0);
			break;
		}
		if (i % 50 == 0) {
			uint8_t junk[200];
			for (size_t j = 0; j < sizeof(junk); j++)
				junk[j] = (uint8_t)(rand() % 5 == 0 ? 0xA5 : rand() % 7 == 0 ? 0x5A : rand());
			cable_feed(CABLE_USB, junk, sizeof(junk));
			sim_ms += 700;
		}
		if (i % 1000 == 0) {
			sim_ms += 1000;
			send_one();
			aprs_poll();
		}
	}
	CHECK(ask(0x01, "tropo", 5, &n) == 0 && n == 5);
	printf("cable: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
