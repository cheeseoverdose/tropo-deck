// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV on its programming cable (main/dm32_link.c, main/dm32.c) against a radio made up here (fake_dm32.c):
// the frames and their check, answers that come late, garbled, in pieces or not at all, and then the service: finding
// the radio, what it says of itself, its waypoints by the hundred, the APRS messages to and fro, the beacon, the
// weather, pictures (slow scan TV) and voice both sent and, for pictures, heard; and the cable pulled out or the radio
// switched off in the middle of each.
//
//   test_dm32 [navSim [satSim]]   navSim: Tropo's own tests/host/navSim, the radio's real navigation behind its real debug
//                        link, on a pipe: the same client reads it, when its path is given. satSim: its real store of
//                        satellites behind its real command, the same way (sat_sim.c, which says how it is built)
#include "dm32.h"
#include "fake_dm32.h"
#include "tv_tone.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <poll.h>
#include <math.h>
#include <time.h>
#include <unistd.h>

static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// ---- The cable ----------------------------------------------------------------------------------------------------
static uint32_t t_ms = 1000;
static int cable = DMC_SERIAL, chunk = 4096, changes;
static uint32_t line_at, frame_at;	// when the last line and the last frame went down the cable
static uint32_t clock_s = 851628600u;

static void tick(uint32_t ms)
{
	t_ms += ms;
	FK.ms += ms;
}

static int p_read(void *c, uint8_t *b, int max, uint32_t wait)
{
	(void)c;
	if (cable != DMC_SERIAL)
		return -1;
	int n = fake_take(b, max < chunk ? max : chunk);
	if (!n)
		tick(wait ? wait : 1);
	static int part;
	part += n;			// 115200 baud
	tick((uint32_t)part / 11u);
	part %= 11;
	return n;
}

static bool p_write(void *c, const uint8_t *b, int n)
{
	(void)c;
	if (cable != DMC_SERIAL)
		return false;
	if (n && b[0] == 0xA5)
		frame_at = t_ms;
	else
		line_at = t_ms;
	tick(1 + (uint32_t)n / 11);	// 115200 baud: a byte in 87 us
	fake_feed(b, n);
	return true;
}

static void p_drop(void *c) { (void)c; fake_drop(); }
static uint32_t p_ms(void) { return t_ms; }
static void p_sleep(uint32_t ms) { tick(ms); }
static int p_cable(char *chip, size_t n) { snprintf(chip, n, "CH340"); return cable; }
static uint32_t p_clock(void) { return clock_s + (t_ms - 1000) / 1000; }
static void p_changed(void) { changes++; }

static const dl_port_t port = { .read = p_read, .write = p_write, .drop = p_drop, .ms = p_ms, .sleep = p_sleep };

static void run(uint32_t ms)
{
	for (uint32_t end = t_ms + ms; (int32_t)(end - t_ms) > 0;)
		tick(dm32_step());
}

static dm_view_t V;
static void look(void) { dm32_view(&V); }

static void fresh(void)			// a radio on the cable, found
{
	fake_reset();
	cable = DMC_SERIAL;
	chunk = 4096;
	dm_hw_t hw = { .port = port, .cable = p_cable, .clock = p_clock, .changed = p_changed };
	dm32_init(&hw);
	dm32_want(true);
	run(3000);
	look();
}

// ---- The frames ---------------------------------------------------------------------------------------------------
static void test_link(void)
{
	CHECK(dl_crc16((const uint8_t *)"123456789", 9) == 0x29B1);
	// a PING as Tropo Pi's radio_link.py frames it: A5 5A, cmd, seq, length, payload, check
	uint8_t f[80];
	int n = dl_frame(f, DL_PING, 1, (const uint8_t *)"tropo", 5);
	// (these bytes are what its frame() gives for the same requests)
	static const uint8_t want[13] = { 0xA5, 0x5A, 0x01, 0x01, 0x05, 0x00, 't', 'r', 'o', 'p', 'o', 0xF2, 0xD4 };
	CHECK(n == 13 && !memcmp(f, want, 13));
	static const uint8_t info[9] = { 0xA5, 0x5A, 0x29, 0x7F, 0x01, 0x00, 0x00, 0x6F, 0x10 };
	n = dl_frame(f, DL_NAV, 0x7F, (const uint8_t *)"", 1);
	CHECK(n == 9 && !memcmp(f, info, 9));
	n = dl_frame(f, DL_VERSION, 0x7F, NULL, 0);
	CHECK(n == 8 && dl_u16(f + 6) == dl_crc16(f + 2, 4));

	fake_reset();
	cable = DMC_SERIAL;
	dl_t d;
	dl_init(&d, &port);
	uint8_t r[DL_REPLY_MAX];
	int got = -1;
	CHECK(dl_request(&d, DL_PING, (const uint8_t *)"hello", 5, r, sizeof(r), &got, 1000) == DL_OK);
	CHECK(got == 5 && !memcmp(r, "hello", 5));
	CHECK(d.asked == 1 && d.answered == 1);
	// only as much as there is room for, and none when none is wanted
	memset(r, 0x55, sizeof(r));
	CHECK(dl_request(&d, DL_PING, (const uint8_t *)"hello", 5, r, 3, &got, 1000) == DL_OK && got == 3 && r[3] == 0x55);
	CHECK(dl_request(&d, DL_PING, (const uint8_t *)"hello", 5, NULL, 0, NULL, 1000) == DL_OK);
	CHECK(dl_request(&d, DL_PING, NULL, 0, r, sizeof(r), &got, 1000) == DL_OK && got == 0);
	// the radio's own no
	CHECK(dl_request(&d, 0x77, NULL, 0, r, sizeof(r), &got, 1000) == DL_UNKNOWN && got == 0);
	uint8_t q[4] = { 9 };
	CHECK(dl_request(&d, DL_NAV, q, 1, r, sizeof(r), &got, 1000) == DL_BAD_ARG);
	// the longest request there is, and one longer: that one never goes out
	uint8_t big[DL_REQ_MAX + 1];
	memset(big, 'x', sizeof(big));
	CHECK(dl_request(&d, DL_PING, big, DL_REQ_MAX, r, sizeof(r), &got, 1000) == DL_OK && got == DL_REQ_MAX);
	int asked = FK.requests;
	CHECK(dl_request(&d, DL_PING, big, DL_REQ_MAX + 1, r, sizeof(r), &got, 1000) == DL_TOO_LONG);
	CHECK(FK.requests == asked);
	// an answer to the request before comes first: passed over
	FK.stale = 1;
	CHECK(dl_request(&d, DL_PING, (const uint8_t *)"abc", 3, r, sizeof(r), &got, 1000) == DL_OK && got == 3);
	CHECK(d.late == 1);
	// junk on the line before it, a start that isn't one in it
	FK.noise = 1;
	CHECK(dl_request(&d, DL_PING, (const uint8_t *)"abc", 3, r, sizeof(r), &got, 1000) == DL_OK && !memcmp(r, "abc", 3));
	CHECK(d.garbled >= 1);
	// an answer whose check is wrong isn't one, and the wait ends when it should
	FK.garble = 1;
	uint32_t t0 = t_ms;
	CHECK(dl_request(&d, DL_PING, (const uint8_t *)"abc", 3, r, sizeof(r), &got, 1000) == DL_NO_ANSWER && got == 0);
	CHECK(t_ms - t0 >= 1000 && t_ms - t0 < 1100);
	FK.drop = 1;
	t0 = t_ms;
	CHECK(dl_request(&d, DL_PING, (const uint8_t *)"abc", 3, r, sizeof(r), &got, 300) == DL_NO_ANSWER);
	CHECK(t_ms - t0 >= 300 && t_ms - t0 < 400);
	// ... and the one after it is fine: the late answer to this one, had it come, wouldn't be taken for it
	CHECK(dl_request(&d, DL_PING, (const uint8_t *)"next", 4, r, sizeof(r), &got, 1000) == DL_OK && !memcmp(r, "next", 4));
	// the radio couldn't read ours
	FK.corrupt_request = 1;
	CHECK(dl_request(&d, DL_PING, (const uint8_t *)"abc", 3, r, sizeof(r), &got, 1000) == DL_BAD_CRC);
	// a byte at a time
	chunk = 1;
	q[0] = 0;
	CHECK(dl_request(&d, DL_GET_VIEW, q, 1, r, sizeof(r), &got, 1000) == DL_OK && got > 300);
	CHECK(!memcmp(r + 5, "section=core\n", 13));
	chunk = 7;
	CHECK(dl_request(&d, DL_VERSION, NULL, 0, r, sizeof(r), &got, 1000) == DL_OK && !memcmp(r, "proto=1\n", 8));
	chunk = 4096;
	// a full reply: 500 waypoints fill them
	fake_wpts(500);
	q[0] = 2;
	q[1] = q[2] = 0;
	CHECK(dl_request(&d, DL_NAV, q, 3, r, sizeof(r), &got, 1000) == DL_OK && got > 990 && got <= DL_REPLY_MAX - 1);
	// a line, then a frame: not before 60 ms are over
	CHECK(dl_line(&d, "$WIMDA,29.9213,I,1.0132,B,18.50,C,,C,61.00,,10.90,C,,T,,M,,N,,M*2D\r\n"));
	CHECK(dl_request(&d, DL_PING, NULL, 0, NULL, 0, NULL, 1000) == DL_OK);
	CHECK(frame_at - line_at >= 60);
	CHECK(FK.lines == 1 && !strncmp(FK.last_line, "$WIMDA,29.9213", 14) && FK.last_line[strlen(FK.last_line) - 1] == 'D');
	// the cable pulled out
	cable = DMC_NONE;
	CHECK(dl_request(&d, DL_PING, NULL, 0, NULL, 0, NULL, 1000) == DL_GONE);
	CHECK(!dl_line(&d, "x\r\n"));
	cable = DMC_SERIAL;
	// a radio that is off, and one with another firmware
	FK.on = false;
	CHECK(dl_request(&d, DL_PING, NULL, 0, NULL, 0, NULL, 500) == DL_NO_ANSWER);
	FK.on = true;
	FK.tropo = false;
	CHECK(dl_request(&d, DL_PING, NULL, 0, NULL, 0, NULL, 500) == DL_NO_ANSWER);
	CHECK(!strcmp(dl_status_text(DL_BUSY), "busy") && !strcmp(dl_status_text(DL_GONE), "no cable"));
}

// ---- Finding the radio --------------------------------------------------------------------------------------------
static void test_find(void)
{
	fake_reset();
	dm_hw_t hw = { .port = port, .cable = p_cable, .clock = p_clock, .changed = p_changed };
	dm32_init(&hw);
	// nobody wants it: nothing goes down the cable
	run(5000);
	look();
	CHECK(V.state == DM_OFF && FK.requests == 0);
	// nothing in the socket, then something that isn't a cable
	cable = DMC_NONE;
	dm32_want(true);
	run(2000);
	look();
	CHECK(V.state == DM_NO_CABLE && FK.requests == 0);
	cable = DMC_OTHER;
	run(1000);
	look();
	CHECK(V.state == DM_NOT_SERIAL && FK.requests == 0);
	// a cable with the radio off: asked every five seconds, no more
	cable = DMC_SERIAL;
	FK.on = false;
	uint32_t asked = 0;
	run(21000);
	look();
	asked = V.asked;
	CHECK(V.state == DM_NO_ANSWER && !strcmp(V.cable, "CH340"));
	CHECK(asked >= 3 && asked <= 5);
	// a radio with its maker's firmware
	FK.on = true;
	FK.tropo = false;
	run(11000);
	look();
	CHECK(V.state == DM_NO_ANSWER);
	// Tropo
	FK.tropo = true;
	run(6000);
	look();
	CHECK(V.state == DM_READY);
	CHECK(!strcmp(V.board, "DM-32UV") && !strcmp(V.firmware, "bde55720") && !strcmp(V.release, "v26.12"));
	CHECK(!strcmp(V.uid, "303132333435363738393a3b"));
	CHECK(dm32_has("HOST_VOICE") && dm32_has("FM") && dm32_has("DEBUGLINK") && !dm32_has("VOICE") && !dm32_has("P25"));
	CHECK(V.found_ms != 0);
	// what it says of itself
	run(12000);
	look();
	CHECK(V.radio.known && !strcmp(V.radio.state, "idle") && !strcmp(V.radio.mode, "fm"));
	CHECK(!strcmp(V.radio.zone, "Waikato") && !strcmp(V.radio.channel, "Hamilton 690") && !strcmp(V.radio.power, "5 W"));
	CHECK(V.radio.number == 12 && V.radio.rx_hz == 146900000u && V.radio.tx_hz == 146300000u && V.radio.rssi_dbm == -118);
	CHECK(V.radio.bat_pct == 82 && V.radio.bat_mv == 7900);
	CHECK(V.nav.known && V.nav.built && (V.nav.flags & DMN_FIX) && (V.nav.flags & DMN_READY) && (V.nav.flags & DMN_RECORDING));
	CHECK(V.nav.lat == -376712345 && V.nav.lon == 1751456789 && V.nav.alt_m == 374 && V.nav.sats == 11);
	CHECK(V.nav.time == 851628600u && V.nav.kmh == 4 && V.nav.course == 62 && V.nav.hdop10 == 9 && V.nav.age_ms == 400);
	CHECK(V.nav.wpts == 2 && V.nav.courses == 1 && V.nav.points == 1234 && V.nav.capacity == 6885 && V.nav.zone_q == 52);
	CHECK(V.nav.odo_m == 5230 && V.nav.moving_s == 4200 && V.nav.stopped_s == 660 && V.nav.max_kmh == 7);
	CHECK(V.nav.alt_max == 374 && V.nav.alt_min == 18 && V.nav.ascent_m == 410 && V.nav.descent_m == 55 && V.nav.had_fix);
	CHECK(V.pkt.known && V.pkt.built && !strcmp(V.pkt.call, "ZL1TST-7") && !V.pkt.msg_pending);
	CHECK(V.aprs.known && V.aprs.built && V.aprs.freq_hz == 144575000u && V.aprs.freq_nz && V.aprs.pos_valid);
	CHECK(!strcmp(V.aprs.call, "ZL1TST-7") && !strcmp(V.aprs.block, "ok") && V.aprs.ssid == 7 && V.aprs.auto_tx);
	CHECK(!strcmp(V.aprs.path, "WIDE1-1,WIDE2-1") && V.aprs.next_s == 540);
	CHECK(V.misses == 0 && V.garbled == 0);
	// a fix that is none, and heights below the sea
	FK.fix = FK.had_fix = false;
	FK.alt = INT16_MIN;
	FK.alt_min = -12;
	FK.kmh = FK.course = 0xFFFF;
	FK.lat = 412345678;
	FK.lon = -1223456789;
	dm32_watch(DMW_GPS);
	run(2500);
	look();
	CHECK(!(V.nav.flags & DMN_FIX) && !V.nav.had_fix && V.nav.alt_m == INT16_MIN && V.nav.alt_min == -12);
	CHECK(V.nav.kmh == 0xFFFF && V.nav.course == 0xFFFF && V.nav.lat == 412345678 && V.nav.lon == -1223456789);
	// asked every second while its page is up, every ten when it isn't
	int n0 = FK.seen[DL_NAV];
	run(10000);
	CHECK(FK.seen[DL_NAV] - n0 >= 8 && FK.seen[DL_NAV] - n0 <= 11);
	dm32_watch(DMW_NONE);
	n0 = FK.seen[DL_NAV];
	run(30000);
	CHECK(FK.seen[DL_NAV] - n0 >= 2 && FK.seen[DL_NAV] - n0 <= 4);
	// a radio whose firmware has no navigation, no packet, no APRS
	fake_reset();
	FK.has_nav = FK.has_pkt = FK.has_aprs = false;
	FK.battery = false;
	dm32_init(&hw);
	dm32_want(true);
	run(20000);
	look();
	CHECK(V.state == DM_READY && V.nav.known && !V.nav.built && V.pkt.known && !V.pkt.built && V.aprs.known && !V.aprs.built);
	CHECK(V.radio.bat_pct == -1);
	// the radio switched off: three unanswered and it has gone; on again and it is found again
	fresh();
	CHECK(V.state == DM_READY);
	FK.on = false;
	run(40000);
	look();
	CHECK(V.state == DM_NO_ANSWER && !V.radio.known && !V.nav.known && V.misses == 0);
	FK.on = true;
	run(6000);
	look();
	CHECK(V.state == DM_READY);
	// the cable pulled out, and put back
	cable = DMC_NONE;
	run(1000);
	look();
	CHECK(V.state == DM_NO_CABLE && V.cable[0] == 0);
	cable = DMC_SERIAL;
	run(3000);
	look();
	CHECK(V.state == DM_READY);
	// the app closed: quiet at once
	dm32_want(false);
	run(500);
	int quiet = FK.requests;
	run(30000);
	look();
	CHECK(V.state == DM_OFF && FK.requests == quiet);
}

// ---- Waypoints and courses ----------------------------------------------------------------------------------------
static dm_wpt_t W[DM_WPTS_MAX];
static dm_course_t C[DM_COURSES_MAX];
static void test_lists(void)
{
	fresh();
	uint32_t serial = 99;
	CHECK(dm32_lists_state(&serial) == DML_NEVER && serial == 0);
	dm32_lists_read();
	run(1000);
	CHECK(dm32_lists_state(&serial) == DML_READ && serial == 1);
	CHECK(dm32_wpts(W, DM_WPTS_MAX) == 2 && dm32_courses(C, DM_COURSES_MAX) == 1);
	CHECK(W[0].number == 1 && !strcmp(W[0].name, "CARPARK") && W[0].lat == -376690000 && W[0].lon == 1751440000);
	CHECK(W[1].number == 2 && !strcmp(W[1].name, "SUMMIT") && W[1].alt_m == 21 && W[1].time == 850000600u);
	CHECK(C[0].number == 1 && !strcmp(C[0].name, "RIDGE") && C[0].n == 2 && C[0].wpt[0] == 1 && C[0].wpt[1] == 2);
	// as many as the radio keeps: several replies of each
	fake_wpts(500);
	fake_courses(40);
	int n0 = FK.seen[DL_NAV];
	dm32_lists_read();
	run(100);
	CHECK(dm32_lists_state(NULL) == DML_READING);
	CHECK(dm32_wpts(W, DM_WPTS_MAX) == 2);		// the old ones until the new ones are all here
	run(8000);
	CHECK(dm32_lists_state(&serial) == DML_READ && serial == 2);
	CHECK(FK.seen[DL_NAV] - n0 > 12);
	int nw = dm32_wpts(W, DM_WPTS_MAX), nc = dm32_courses(C, DM_COURSES_MAX);
	CHECK(nw == 500 && nc == 40);
	bool same = true;
	for (int i = 0; i < nw; i++)
		same &= W[i].number == FK.wpt[i].number && W[i].lat == FK.wpt[i].lat && W[i].lon == FK.wpt[i].lon &&
			W[i].alt_m == FK.wpt[i].alt && W[i].time == FK.wpt[i].time && W[i].symbol == FK.wpt[i].symbol &&
			!strcmp(W[i].name, FK.wpt[i].name);
	CHECK(same);
	CHECK(strlen(W[2].name) == 10 && W[9].name[0] == 0 && W[4].alt_m == INT16_MIN);
	same = true;
	for (int i = 0; i < nc; i++) {
		same &= C[i].number == FK.crs[i].number && C[i].n == FK.crs[i].n && !strcmp(C[i].name, FK.crs[i].name);
		for (int k = 0; k < C[i].n && k < DM_COURSE_PTS; k++)
			same &= C[i].wpt[k] == FK.crs[i].wpt[k];
	}
	CHECK(same && C[2].n == 50);
	CHECK(dm32_wpts(W, 10) == 10);
	// busy in the middle, and an answer lost: it goes on
	FK.busy = 3;
	dm32_lists_read();
	run(300);
	FK.drop = 1;
	run(12000);
	CHECK(dm32_lists_state(&serial) == DML_READ && serial == 3 && dm32_wpts(W, DM_WPTS_MAX) == 500);
	// the radio switched off in the middle: it failed, and what was read before stays
	dm32_lists_read();
	run(200);
	FK.on = false;
	run(8000);
	CHECK(dm32_lists_state(&serial) == DML_FAILED && serial == 3 && dm32_wpts(W, DM_WPTS_MAX) == 500);
	FK.on = true;
	run(6000);
	dm32_lists_read();
	run(8000);
	CHECK(dm32_lists_state(&serial) == DML_READ && serial == 4);
	// none at all
	fake_wpts(0);
	fake_courses(0);
	dm32_lists_read();
	run(2000);
	CHECK(dm32_lists_state(NULL) == DML_READ && dm32_wpts(W, DM_WPTS_MAX) == 0 && dm32_courses(C, DM_COURSES_MAX) == 0);
	// a radio without navigation's storage
	FK.nav_area = false;
	dm32_lists_read();
	run(2000);
	CHECK(dm32_lists_state(NULL) == DML_FAILED);
}

// ---- The messages -------------------------------------------------------------------------------------------------
static dm_msg_t M[DM_MSGS_MAX];
static int find_msg(int n, const char *text)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(M[i].text, text))
			return i;
	return -1;
}

static void test_msgs(void)
{
	fresh();
	run(6000);
	CHECK(dm32_msgs(M, DM_MSGS_MAX) == 0 && dm32_unread() == 0);
	uint32_t s0 = dm32_msgs_serial();
	// one comes in
	fake_msg_in("ZL1ABC-9", "On the summit, back by 3");
	run(5000);
	int n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 1 && dm32_unread() == 1 && dm32_msgs_serial() != s0);
	CHECK(M[0].state == DMM_IN && !M[0].read && M[0].on_radio && !strcmp(M[0].call, "ZL1ABC-9"));
	CHECK(!strcmp(M[0].text, "On the summit, back by 3") && M[0].when != 0 && M[0].when <= p_clock());
	uint32_t when = M[0].when;
	// it is read here: the radio hears that too, and its time stays what it was
	dm32_msg_read("ZL1ABC-9");
	CHECK(dm32_unread() == 0);
	run(3000);
	CHECK(FK.msg[0].read == 1);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 1 && M[0].read && M[0].when == when);
	// ours: queued, handed over with its call and text, then delivered
	CHECK(dm32_msg_send("zl1abc-9", "Copy that. Kettle is on", true, false));
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 2 && M[0].state == DMM_QUEUED && !strcmp(M[0].call, "ZL1ABC-9") && !M[0].on_radio);
	run(3000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 2 && M[0].state == DMM_SENDING && M[0].on_radio);
	CHECK(FK.nmsg == 2 && !strcmp(FK.msg[0].from, "ZL1ABC-9") && !strcmp(FK.msg[0].text, "Copy that. Kettle is on"));
	CHECK(FK.last_opts == 1 && FK.msg_pending);
	// a second of ours waits for the first to end
	CHECK(dm32_msg_send("ZL1ABC-9", "Bring the map", false, true));
	run(4000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 3 && M[0].state == DMM_QUEUED && M[1].state == DMM_SENDING && FK.nmsg == 2);
	fake_msg_end(2);
	run(4000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 3 && M[1].state == DMM_DELIVERED && M[0].state == DMM_SENT && FK.nmsg == 3 && FK.last_opts == 2);
	CHECK(!strcmp(FK.msg[0].text, "Bring the map"));
	// the longest text goes in two pieces and arrives whole; what APRS keeps for itself is taken out
	char longest[80];
	memset(longest, 'm', 67);
	longest[67] = 0;
	longest[20] = '{';
	longest[40] = '|';
	longest[66] = 'z';
	int puts = FK.seen[DL_PKT];
	CHECK(dm32_msg_send("ZL2XYZ", longest, false, false));
	run(4000);
	CHECK(FK.seen[DL_PKT] - puts >= 3);
	longest[20] = longest[40] = ' ';
	CHECK(!strcmp(FK.msg[0].from, "ZL2XYZ") && !strcmp(FK.msg[0].text, longest));
	// longer is cut to the longest
	char over[100];
	memset(over, 'q', 99);
	over[99] = 0;
	CHECK(dm32_msg_send("ZL2XYZ", over, false, false));
	run(4000);
	CHECK(strlen(FK.msg[0].text) == 67);
	// what can't be a message
	CHECK(!dm32_msg_send("", "hello", true, false) && !dm32_msg_send("ZL", "hello", true, false));
	CHECK(!dm32_msg_send("ZL1ABC-16", "hello", true, false) && !dm32_msg_send("ZL1ABC-", "hello", true, false));
	CHECK(!dm32_msg_send("ZL1AB C7X8Y", "hello", true, false) && !dm32_msg_send("ZL1!BC", "hello", true, false));
	CHECK(!dm32_msg_send("ZL1ABC", "", true, false) && !dm32_msg_send("ZL1ABC", "   ", true, false));
	CHECK(!dm32_msg_send("ZL1ABC-1-2", "x", true, false) && !dm32_msg_send("TOOLONGCALL", "x", true, false));
	// -0 is the callsign alone
	CHECK(dm32_msg_send("zl3def-0", "plain", false, false));
	run(4000);
	CHECK(!strcmp(FK.msg[0].from, "ZL3DEF"));
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(M[0].state == DMM_SENT && !strcmp(M[0].call, "ZL3DEF") && M[0].on_radio);
	// not delivered, and refused by the station
	CHECK(dm32_msg_send("ZL1ABC-9", "Anyone there", true, false));
	run(3000);
	fake_msg_end(4);
	run(4000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(M[find_msg(n, "Anyone there")].state == DMM_FAILED);
	CHECK(dm32_msg_send("ZL1ABC-9", "And now", true, false));
	run(3000);
	fake_msg_end(5);
	run(4000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(M[find_msg(n, "And now")].state == DMM_REJECTED);
	// the radio won't take one: said, and it doesn't go again by itself
	FK.refuse_msg = true;
	uint32_t notes = (look(), V.note_serial);
	CHECK(dm32_msg_send("ZL1ABC-9", "No callsign set", true, false));
	run(4000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	look();
	CHECK(M[find_msg(n, "No callsign set")].state == DMM_NOT_TAKEN && V.note_serial == notes + 1 && strstr(V.note, "callsign"));
	int sends = FK.seen[DL_PKT];
	run(10000);
	CHECK(find_msg(dm32_msgs(M, DM_MSGS_MAX), "No callsign set") >= 0 && FK.seen[DL_PKT] - sends < 16);
	FK.refuse_msg = false;
	// the radio keeps eight; what it pushed out stays here
	int before = dm32_msgs(M, DM_MSGS_MAX);
	for (int i = 0; i < 12; i++) {
		char t[40];
		snprintf(t, sizeof(t), "Number %d", i);
		fake_msg_in(i % 2 ? "ZL1ABC-9" : "ZL4GHI", t);
		run(2500);
	}
	run(5000);			// (with no page up the list is looked at every four seconds)
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == before + 12 && FK.nmsg == 8 && dm32_unread() == 12);
	CHECK(!strcmp(M[0].text, "Number 11") && !strcmp(M[11].text, "Number 0"));
	int on = 0;
	for (int i = 0; i < n; i++)
		on += M[i].on_radio;
	CHECK(on == 8 && !M[11].on_radio && M[7].on_radio);
	// one station's are read: the radio marks the ones it still has
	dm32_msg_read("ZL4GHI");
	CHECK(dm32_unread() == 6);
	run(6000);
	int marked = 0;
	for (int i = 0; i < FK.nmsg; i++)
		marked += FK.msg[i].read && !strcmp(FK.msg[i].from, "ZL4GHI");
	CHECK(marked == 4);
	for (int i = 0; i < FK.nmsg; i++)
		CHECK(!strcmp(FK.msg[i].from, "ZL4GHI") || !FK.msg[i].read);
	// one deleted: gone here and from the radio, and it doesn't come back
	n = dm32_msgs(M, DM_MSGS_MAX);
	int k = find_msg(n, "Number 9");
	CHECK(k >= 0 && M[k].on_radio);
	dm32_msg_delete(M[k].id);
	CHECK(find_msg(dm32_msgs(M, DM_MSGS_MAX), "Number 9") < 0);
	run(6000);
	CHECK(FK.nmsg == 7);
	for (int i = 0; i < FK.nmsg; i++)
		CHECK(strcmp(FK.msg[i].text, "Number 9"));
	CHECK(find_msg(dm32_msgs(M, DM_MSGS_MAX), "Number 9") < 0);
	// deleted while the list moves under it (a new one comes first): the radio is told again until it has gone
	n = dm32_msgs(M, DM_MSGS_MAX);
	k = find_msg(n, "Number 7");
	dm32_msg_delete(M[k].id);
	fake_msg_in("ZL5JKL", "Just in");
	run(8000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(find_msg(n, "Number 7") < 0 && find_msg(n, "Just in") >= 0);
	for (int i = 0; i < FK.nmsg; i++)
		CHECK(strcmp(FK.msg[i].text, "Number 7"));
	// a whole conversation
	dm32_msgs_forget("ZL1ABC-9");
	n = dm32_msgs(M, DM_MSGS_MAX);
	for (int i = 0; i < n; i++)
		CHECK(strcmp(M[i].call, "ZL1ABC-9"));
	run(12000);
	for (int i = 0; i < FK.nmsg; i++)
		CHECK(strcmp(FK.msg[i].from, "ZL1ABC-9"));
	n = dm32_msgs(M, DM_MSGS_MAX);
	for (int i = 0; i < n; i++)
		CHECK(strcmp(M[i].call, "ZL1ABC-9"));
	// the cable out and in again: nothing twice, and what the radio has is known to be there again
	before = dm32_msgs(M, DM_MSGS_MAX);
	cable = DMC_NONE;
	run(1000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	on = 0;
	for (int i = 0; i < n; i++)
		on += M[i].on_radio;
	CHECK(n == before && on == 0);
	// ... one written meanwhile waits
	CHECK(dm32_msg_send("ZL4GHI", "Written with the cable out", false, false));
	run(5000);
	CHECK(M[0].state != DMM_SENDING && dm32_msgs(M, DM_MSGS_MAX) == before + 1 && M[0].state == DMM_QUEUED);
	cable = DMC_SERIAL;
	run(8000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	on = 0;
	for (int i = 0; i < n; i++)
		on += M[i].on_radio;
	CHECK(n == before + 1 && on == FK.nmsg && M[0].state == DMM_SENT);
	// more than this side keeps: the oldest go
	for (int i = 0; i < DM_MSGS_MAX + 16; i++) {
		char t[40];
		snprintf(t, sizeof(t), "Flood %d", i);
		fake_msg_in("ZL6MNO", t);
		run(1200);
	}
	run(5000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == DM_MSGS_MAX && !strcmp(M[0].text, "Flood 215") && !strcmp(M[DM_MSGS_MAX - 1].text, "Flood 16"));
	// eight of ours may wait, not nine
	FK.msg_pending = true;
	for (int i = 0; i < 8; i++)
		CHECK(dm32_msg_send("ZL6MNO", "waiting", false, false));
	CHECK(!dm32_msg_send("ZL6MNO", "one too many", false, false));
	// a firmware without packet: ours isn't taken, and says so
	fresh();
	FK.has_pkt = false;
	run(6000);
	CHECK(dm32_msg_send("ZL6MNO", "to a radio without", false, false));
	run(6000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	look();
	CHECK(n == 1 && M[0].state == DMM_NOT_TAKEN && strstr(V.note, "update"));
}

// ---- The beacon and the weather -----------------------------------------------------------------------------------
static void test_aprs(void)
{
	fresh();
	run(3000);
	dm32_beacon();
	run(500);
	look();
	CHECK(FK.beacons_asked == 1 && V.aprs.beacon == DMB_SENDING);
	FK.rf_sent++;
	snprintf(FK.last_info, sizeof(FK.last_info), "!3740.27S/17508.74E[Tropo");
	run(2500);
	look();
	CHECK(V.aprs.beacon == DMB_SENT && !strcmp(V.aprs.last_info, "!3740.27S/17508.74E[Tropo"));
	// a busy channel, then it goes
	dm32_beacon();
	run(500);
	FK.rf_busy++;
	run(2500);
	look();
	CHECK(V.aprs.beacon == DMB_WAITING && strstr(V.aprs.beacon_note, "busy"));
	FK.rf_sent++;
	run(2500);
	look();
	CHECK(V.aprs.beacon == DMB_SENT);
	// it fails, and why
	dm32_beacon();
	run(500);
	FK.rf_failed++;
	snprintf(FK.rf_fail, sizeof(FK.rf_fail), "no_key");
	run(2500);
	look();
	CHECK(V.aprs.beacon == DMB_FAILED && strstr(V.aprs.beacon_note, "didn't key"));
	// the radio never says: given up after three quarters of a minute
	dm32_beacon();
	run(40000);
	look();
	CHECK(V.aprs.beacon == DMB_SENDING);
	run(8000);
	look();
	CHECK(V.aprs.beacon == DMB_UNKNOWN);
	// another country's frequency: nothing is asked of the radio
	int asked = FK.beacons_asked;
	FK.aprs_hz = 144390000;
	dm32_beacon();
	run(2000);
	look();
	CHECK(FK.beacons_asked == asked && V.aprs.beacon == DMB_REFUSED && strstr(V.aprs.beacon_note, "144.390"));
	CHECK(!V.aprs.freq_nz);
	// ... put right from here
	dm32_aprs_nz();
	run(2000);
	look();
	CHECK(FK.aprs_hz == 144575000u && V.aprs.freq_nz && strstr(V.note, "144.575"));
	// 70 cm's counts as well
	FK.aprs_hz = 432575000;
	dm32_beacon();
	run(1000);
	CHECK(FK.beacons_asked == asked + 1);
	FK.rf_sent++;
	run(2500);
	// no callsign in the radio, no position: said in words
	snprintf(FK.block, sizeof(FK.block), "no_call");
	dm32_beacon();
	run(2000);
	look();
	CHECK(V.aprs.beacon == DMB_REFUSED && strstr(V.aprs.beacon_note, "callsign") && FK.beacons_asked == asked + 1);
	snprintf(FK.block, sizeof(FK.block), "no_position");
	dm32_beacon();
	run(2000);
	look();
	CHECK(V.aprs.beacon == DMB_REFUSED && strstr(V.aprs.beacon_note, "GPS"));
	// the radio says no all the same
	snprintf(FK.block, sizeof(FK.block), "ok");
	FK.refuse_beacon = true;
	dm32_beacon();
	run(2000);
	look();
	CHECK(V.aprs.beacon == DMB_REFUSED && FK.beacons_asked == asked + 2);
	// a firmware without APRS
	FK.has_aprs = false;
	dm32_beacon();
	run(2000);
	look();
	CHECK(V.aprs.beacon == DMB_REFUSED && strstr(V.aprs.beacon_note, "no APRS"));

	// the weather: only when it is on, the sentence as it was given, and no frame hard on its heels
	fresh();
	const char *mda = "$WIMDA,29.9213,I,1.0132,B,18.50,C,,C,61.00,,10.90,C,,T,,M,,N,,M*2D\r\n";
	dm32_weather(mda);
	run(3000);
	look();
	CHECK(FK.lines == 0 && V.wx_sent == 0 && !V.wx_on);
	dm32_wx_on(true);
	dm32_weather("$WIMDA,1*00\r\n");
	dm32_weather(mda);			// only the newest waits
	run(3000);
	look();
	CHECK(FK.lines == 1 && V.wx_sent == 1 && V.wx_on && V.wx_ms != 0);
	CHECK(!strncmp(FK.last_line, mda, strlen(mda) - 2) && strlen(FK.last_line) == strlen(mda) - 2);
	CHECK(frame_at - line_at >= 60);
	run(20000);
	CHECK(FK.lines == 1);
	look();
	CHECK(V.state == DM_READY && V.misses == 0);
	dm32_wx_on(false);
	dm32_weather(mda);
	run(3000);
	CHECK(FK.lines == 1);
	// with the cable out it doesn't pile up
	dm32_wx_on(true);
	cable = DMC_NONE;
	run(500);
	dm32_weather(mda);
	run(3000);
	cable = DMC_SERIAL;
	run(4000);
	look();
	CHECK(V.state == DM_READY && V.wx_on && FK.lines <= 2);
}

// ---- A bad cable --------------------------------------------------------------------------------------------------
static uint32_t rnd_state = 12345;
static uint32_t rnd(void)
{
	rnd_state = rnd_state * 1664525u + 1013904223u;
	return rnd_state >> 8;
}

// ---- Pictures -----------------------------------------------------------------------------------------------------
static dm_tv_t P;
static void see(void) { dm32_tv(&P); }
static uint8_t shot[640 * 496 * 3];		// what is sent
static double off_by(int m)		// how far what the radio took of it is from it: each scan's dots beside the picture's
{
	static const struct { uint8_t n; struct { uint8_t line; char what; uint16_t dots; } s[4]; uint8_t per; } lay[TV_MODES] = {
		{ 2, { { 0, 'Y', 320 }, { 0, 'c', 160 } }, 1 }, { 3, { { 0, 'Y', 320 }, { 0, 'r', 160 }, { 0, 'b', 160 } }, 1 },
		{ 3, { { 0, 'G', 320 }, { 0, 'B', 320 }, { 0, 'R', 320 } }, 1 }, { 3, { { 0, 'G', 240 }, { 0, 'B', 240 }, { 0, 'R', 240 } }, 1 },
		{ 3, { { 0, 'G', 320 }, { 0, 'B', 320 }, { 0, 'R', 320 } }, 1 }, { 3, { { 0, 'G', 320 }, { 0, 'B', 320 }, { 0, 'R', 320 } }, 1 },
		{ 3, { { 0, 'G', 320 }, { 0, 'B', 320 }, { 0, 'R', 320 } }, 1 },
		{ 4, { { 0, 'Y', 320 }, { 0, 'r', 160 }, { 0, 'b', 160 }, { 1, 'Y', 320 } }, 2 },
		{ 4, { { 0, 'Y', 320 }, { 0, 'r', 160 }, { 0, 'b', 160 }, { 1, 'Y', 320 } }, 2 },
		{ 4, { { 0, 'Y', 480 }, { 0, 'r', 240 }, { 0, 'b', 240 }, { 1, 'Y', 480 } }, 2 },
		{ 4, { { 0, 'Y', 640 }, { 0, 'r', 320 }, { 0, 'b', 320 }, { 1, 'Y', 640 } }, 2 },
	};
	const int w = tv_modes[m].w, h = tv_modes[m].h;
	const uint8_t *g = FK.tv_got;
	double all = 0;
	long n = 0;
	for (int p = 0; p * lay[m].per < h; p++)
		for (int s = 0; s < lay[m].n; s++)
			for (int i = 0; i < lay[m].s[s].dots; i++) {
				const int k = i % 4, v = k == 0 ? g[0] >> 2 : k == 1 ? (g[0] & 3) << 4 | g[1] >> 4 : k == 2 ? (g[1] & 15) << 2 | g[2] >> 6 : g[2] & 63;
				const int y = p * lay[m].per + lay[m].s[s].line, x = (i * 2 + 1) * w / (2 * lay[m].s[s].dots);
				const int what = lay[m].s[s].what == 'c' ? (y & 1 ? 'b' : 'r') : lay[m].s[s].what;
				all += fabs(v * 255.0 / 63 - part(shot, w, h, x, y, what));
				n++;
				g += k == 3 ? 3 : 0;
			}
	return g == FK.tv_got + FK.tv_total ? all / (double)n : 999;
}
static uint8_t *copy_of(const uint8_t *rgb, size_t n)
{
	uint8_t *c = malloc(n);
	memcpy(c, rgb, n);
	return c;
}
static bool send_shot(int m)
{
	return dm32_tv_send(copy_of(shot, (size_t)tv_modes[m].w * tv_modes[m].h * 3), m, "zl1tst-7");
}
static uint8_t *came;
static int came_w, came_h, came_mode, ncame;
static bool came_sent, came_whole;
static void has_come(uint8_t *rgb, int w, int h, int mode, bool sent, bool whole)
{
	free(came);
	came = rgb, came_w = w, came_h = h, came_mode = mode, came_sent = sent, came_whole = whole;
	ncame++;
}

static void test_tv(void)
{
	fresh();
	dm32_tv_got(has_come);
	run(2500);
	see();
	CHECK(P.state == DMT_CLOSED && !P.coming && P.tx == DMX_NONE);
	source(1, 320, 256, shot);
	CHECK(!send_shot(TV_M1));		// (and what it was given is freed)
	FK.tv_open = true;
	run(2500);
	see();
	CHECK(P.state == DMT_OPEN && P.rx == 3);
	int asked = FK.seen[DL_SSTV];
	run(5000);
	CHECK(FK.seen[DL_SSTV] - asked > 35 && FK.seen[DL_SSTV] - asked < 60);
	// every mode: all of it is there in time, and it is the picture
	for (int m = 0; m < TV_MODES; m++) {
		const tv_mode_t *t = &tv_modes[m];
		source(1, t->w, t->h, shot);
		const uint32_t t0 = t_ms;
		CHECK(send_shot(m) && !send_shot(m));
		int views = FK.seen[DL_GET_VIEW] + FK.seen[DL_NAV], states = 0;
		for (see(); dmx_going(P.tx) && t_ms - t0 < 400000; see()) {
			states |= 1 << P.tx;
			run(200);
		}
		CHECK(P.tx == DMX_SENT && !P.tx_why[0] && FK.tv_tx == 3 && FK.tv_grey == 0 && FK.tv_mode == m && !strcmp(FK.tv_call, "ZL1TST-7"));
		CHECK(states & 1 << DMX_STARTING && states & 1 << DMX_SENDING && t_ms - t0 > t->ms && t_ms - t0 < t->ms + 9000);
		CHECK(off_by(m) < 3.5);
		CHECK(P.tx_line >= t->h - 4 && P.tx_lines == t->h);
		CHECK(FK.seen[DL_GET_VIEW] + FK.seen[DL_NAV] - views > (int)(t->ms / 10000u));	// (and the radio was asked how it is meanwhile)
		dm32_tv_seen();
		see();
		CHECK(P.tx == DMX_NONE);
		run(3000);
	}
	// the radio is still busy with what it heard; then for good
	source(1, 320, 240, shot);
	FK.tv_busy = 4;
	CHECK(send_shot(TV_R36));
	run(3000);
	see();
	CHECK(P.tx == DMX_SENDING && FK.tv_tx == 2);
	dm32_tv_cancel();
	run(600);
	see();
	CHECK(P.tx == DMX_STOPPED && !strcmp(P.tx_why, "Stopped") && FK.tv_tx == 4);
	FK.tv_busy = 1000;
	CHECK(send_shot(TV_R36));
	run(9000);
	see();
	CHECK(P.tx == DMX_FAILED && strstr(P.tx_why, "busy"));
	// stopped before it has begun; and at once
	CHECK(send_shot(TV_R36));
	run(300);
	dm32_tv_cancel();
	run(300);
	see();
	CHECK(P.tx == DMX_STOPPED);
	CHECK(send_shot(TV_R36));
	dm32_tv_cancel();
	see();
	CHECK(P.tx == DMX_STOPPED);
	FK.tv_busy = 0;
	run(300);
	// a channel it may not send on; one that isn't clear; PTT; its screen closed meanwhile
	FK.tv_refuse = true;
	CHECK(send_shot(TV_R36));
	run(4000);
	see();
	CHECK(P.tx == DMX_FAILED && strstr(P.tx_why, "channel"));
	FK.tv_refuse = false;
	FK.tv_wait = true;
	CHECK(send_shot(TV_R36));
	run(6000);
	see();
	CHECK(P.tx == DMX_WAITING);
	FK.tv_wait = false;
	run(1000);
	see();
	CHECK(P.tx == DMX_SENDING);
	fake_tv_ptt();
	run(300);
	see();
	CHECK(P.tx == DMX_STOPPED && strstr(P.tx_why, "PTT"));
	FK.tv_open = false;
	CHECK(send_shot(TV_R36));
	run(500);
	see();
	CHECK(P.tx == DMX_FAILED && strstr(P.tx_why, "Tools > SSTV"));
	run(2500);
	see();
	CHECK(P.state == DMT_CLOSED && !send_shot(TV_R36));
	FK.tv_open = true;
	run(2500);
	// answers lost and garbled on the way: some of it may go out grey, the rest is where it should be
	source(1, 320, 256, shot);
	CHECK(send_shot(TV_S2));
	for (int i = 0; i < 12; i++) {
		run(4000);
		if (i % 3 == 0)
			FK.garble = 1;
		else if (i == 4)
			FK.drop = 1;
		else if (i == 7)
			FK.stale = 1;
	}
	run(40000);
	see();
	CHECK(P.tx == DMX_SENT && FK.tv_tx == 3 && FK.tv_grey < 16 && off_by(TV_S2) < 4);
	CHECK(!FK.tv_grey == !P.tx_why[0]);
	// the cable is pulled out in the middle; the radio is switched off
	for (int k = 0; k < 2; k++) {
		CHECK(send_shot(TV_S2));
		run(9000);
		see();
		CHECK(P.tx == DMX_SENDING);
		if (k)
			FK.on = false;
		else
			cable = DMC_NONE;
		run(5000);
		see();
		CHECK(P.tx == DMX_FAILED && strstr(P.tx_why, "answering") && P.state == DMT_UNKNOWN);
		CHECK(!send_shot(TV_S2));
		FK.on = true;
		FK.tv_host = false;
		cable = DMC_SERIAL;
		run(9000);
		see();
		CHECK(P.state == DMT_OPEN);
	}

	// heard: with all of the radio's other business going on, and a list of five hundred waypoints read
	fake_wpts(500);
	static const uint8_t hm[4] = { TV_M1, TV_R36, TV_PD120, TV_S2 };
	for (int k = 0; k < 4; k++) {
		const int m = hm[k], w = tv_modes[m].w, h = tv_modes[m].h;
		static uint8_t live[320 * 256 * 3];
		int lw = 0, lh = 0, saw = 0;
		source(1, w, h, shot);
		restart();
		quiet(800, false);
		picture(m, shot, h);
		quiet(900, false);
		const int before = ncame;
		see();
		const uint32_t begun = P.begun, done = P.pictures;
		CHECK(!dm32_tv_live(live, &lw, &lh));
		FK.tv_air = track;
		FK.tv_air_n = ntrack;
		FK.tv_air_ms = FK.ms;
		FK.tv_air_sent = k == 1;
		FK.tv_lost = 0;
		dm32_lists_read();
		dm32_watch(k & 1 ? DMW_TV : DMW_NONE);
		for (uint32_t t = 0; t < ntrack / 4 + 3000; t += 100) {
			run(100);
			see();
			if (P.coming && P.rx_line > h / 4 && !saw) {
				saw = 1;
				CHECK(P.rx_mode == m && P.rx_sent == (k == 1) && P.rx_lines == (m == TV_PD120 ? 248 : h) && P.begun == begun + 1);
				CHECK(dm32_tv_live(live, &lw, &lh) && lw == 320 && lh == (m == TV_PD120 ? 248 : h));
				double d = 0;
				for (int i = 0; i < 320 * 40 * 3; i++)
					d += m == TV_PD120 ? 0 : abs(live[i] - shot[i]);
				CHECK(d / (320 * 40 * 3) < 6);
			}
		}
		CHECK(saw && ncame == before + 1 && P.pictures == done + 1 && P.last_mode == m && !P.coming);
		CHECK(FK.tv_lost == 0);
		if (ncame == before + 1) {
			double d = 0;
			for (int i = 0; i < w * h * 3; i++)
				d += abs(came[i] - shot[i]);
			CHECK(came_w == w && came_h == h && came_mode == m && came_whole && came_sent == (k == 1) && d / (w * h * 3) < 4);
		}
		uint32_t ls;
		CHECK(dm32_lists_state(&ls) == DML_READ);
	}
	// its screen is closed in the middle of one, or the cable comes out: what there was is kept
	for (int k = 0; k < 2; k++) {
		const int before = ncame;
		source(1, 320, 256, shot);
		restart();
		picture(TV_PD50, shot, 256);
		FK.tv_air_ms = FK.ms;
		FK.tv_air = track;
		FK.tv_air_n = ntrack;
		run(30000);
		if (k)
			cable = DMC_NONE;
		else
			FK.tv_open = false;
		run(1500);
		CHECK(ncame == before + 1 && !came_whole && came_h > 120 && came_h < 170);
		cable = DMC_SERIAL;
		FK.tv_open = true;
		FK.tv_air = NULL;
		run(8000);
	}
	// nobody wants it any more in the middle of one; and it is wanted again
	FK.tv_air_ms = FK.ms;
	FK.tv_air = track;
	run(20000);
	dm32_want(false);
	run(1000);
	see();
	CHECK(P.state == DMT_UNKNOWN && !P.coming);
	FK.tv_air = NULL;
	dm32_want(true);
	run(6000);
	see();
	CHECK(P.state == DMT_OPEN);
	// a firmware without it isn't asked again
	FK.has_tv = false;
	run(5000);
	see();
	asked = FK.seen[DL_SSTV];
	run(20000);
	CHECK(P.state == DMT_NONE && FK.seen[DL_SSTV] == asked);
	dm32_want(false);
	run(1000);
	free(came);
	came = NULL;
	dm32_tv_got(NULL);
}

// ---- Voice --------------------------------------------------------------------------------------------------------
static dm_say_t Y;
static void hark(void) { dm32_say(&Y); }
static int16_t plain[200000];
static int unpack(const uint8_t *d, uint32_t n)	// as the radio does (its core/hostvoice/ima_adpcm.c)
{
	static const int16_t st[89] = { 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
		107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166,
		1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493,
		10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
	static const int8_t ix[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
	int p = 0, x = 0, o = 0;
	for (uint32_t i = 0; i < 2 * n && o < (int)(sizeof(plain) / 2); i++) {
		const int c = i & 1 ? d[i / 2] >> 4 : d[i / 2] & 15, s = st[x];
		int e = s >> 3;
		e += (c & 4 ? s : 0) + (c & 2 ? s >> 1 : 0) + (c & 1 ? s >> 2 : 0);
		p += c & 8 ? -e : e;
		p = p > 32767 ? 32767 : p < -32768 ? -32768 : p;
		x += ix[c & 7];
		x = x < 0 ? 0 : x > 88 ? 88 : x;
		plain[o++] = (int16_t)p;
	}
	return o;
}
static double loud(int n, double hz, double rate)	// how much of that tone is in the middle of what came out
{
	double re = 0, im = 0;
	const int a = n / 4, b = n * 3 / 4;
	for (int i = a; i < b; i++) {
		const double w = 0.5 - 0.5 * cos(6.2831853 * (i - a) / (b - a));
		re += w * plain[i] * cos(6.2831853 * hz * i / rate);
		im += w * plain[i] * sin(6.2831853 * hz * i / rate);
	}
	return hypot(re, im) / (b - a) * 4;
}

static void test_say(void)
{
	static int16_t pcm[8000 * 40];
	// packed: a tone comes out as it went in, as loud as it may be; what 6 kHz can't carry doesn't come out as something else
	for (int k = 0; k < 4; k++) {
		static const double hz[4] = { 400, 1000, 2400, 3500 };
		for (int i = 0; i < 16000; i++)
			pcm[i] = (int16_t)(6000 * sin(6.2831853 * hz[k] * i / 8000) + (k == 3 ? 6000 * sin(6.2831853 * 1000.0 * i / 8000) : 0));
		uint32_t n = 0;
		uint8_t *d = dm32_say_pack(pcm, 16000, k == 1, &n);
		CHECK(d && n == 6000);
		const int m = d ? unpack(d, n) : 0;
		int peak = 0;
		for (int i = 0; i < m; i++)
			peak = abs(plain[i]) > peak ? abs(plain[i]) : peak;
		CHECK(m == 12000 && peak > (k == 1 ? 18000 : 26000) && peak < (k == 1 ? 21500 : 32768));
		if (k < 3)
			CHECK(loud(m, hz[k], 6000) > (k == 1 ? 14000 : 20000));
		else
			CHECK(loud(m, 1000, 6000) > 50 * loud(m, 2500, 6000));
		free(d);
	}
	uint32_t n = 0;
	CHECK(!dm32_say_pack(pcm, 0, false, &n));
	memset(pcm, 0, sizeof(pcm));
	uint8_t *d = dm32_say_pack(pcm, 8000, false, &n);	// (silence stays that)
	CHECK(d && n == 3000 && unpack(d, n) == 6000 && abs(plain[3000]) < 8);
	free(d);

	fresh();
	hark();
	CHECK(!Y.known);			// (it is asked only while its page is up)
	dm32_watch(DMW_SAY);
	run(400);
	hark();
	CHECK(Y.known && Y.built && Y.can && !Y.busy && !Y.why[0] && !strcmp(Y.call, "ZL1TST") && Y.hz == 146300000 && Y.longest_s == 140);
	srand(3);
	for (int i = 0; i < (int)(sizeof(pcm) / 2); i++)
		pcm[i] = (int16_t)((rand() % 9000 - 4500) * (0.6 + 0.4 * sin(i * 0.0012)));
	d = dm32_say_pack(pcm, 8000 * 20, false, &n);
	CHECK(d && n == 60000);
	uint8_t *keep = copy_of(d, n);
	const uint32_t t0 = t_ms;
	CHECK(dm32_say_send(d, n) && !dm32_say_send(copy_of(keep, n), n));
	int states = 0;
	for (hark(); dmx_going(Y.tx) && t_ms - t0 < 60000; hark()) {
		states |= 1 << Y.tx;
		run(100);
	}
	CHECK(Y.tx == DMX_SENT && Y.total_s == 20 && Y.said_s == 20 && t_ms - t0 > 23000 && t_ms - t0 < 26500);
	CHECK(states & 1 << DMX_SENDING && states & 1 << DMX_NAME && FK.say_state == 4 && FK.say_silent == 0 && !memcmp(FK.say_got, keep, n));
	dm32_say_seen();
	hark();
	CHECK(Y.tx == DMX_NONE);
	// stopped from here, at each stage; by PTT; not wanted by the radio, and why
	for (int k = 0; k < 4; k++) {
		CHECK(dm32_say_send(copy_of(keep, n), n));
		run(k == 0 ? 0 : k == 1 ? 40 : 4000);
		if (k == 3)
			fake_tv_ptt();
		else
			dm32_say_cancel();
		run(900);
		hark();
		CHECK(Y.tx == DMX_STOPPED && (k == 3 ? strstr(Y.tx_why, "PTT") != NULL : !strcmp(Y.tx_why, "Stopped")));
		CHECK(!FK.say_host);
	}
	static const struct { int can, deny; const char *says; } no[4] = { { 7, 0, "FM" }, { 10, 0, "amateur" }, { 13, 14, "battery" },
									   { 8, 0, "scanning" } };
	for (int k = 0; k < 4; k++) {
		FK.say_can = (uint8_t)no[k].can;
		FK.say_deny = (uint8_t)no[k].deny;
		run(3500);
		hark();
		CHECK(!Y.can && strstr(Y.why, no[k].says));
		CHECK(dm32_say_send(copy_of(keep, n), n));
		run(500);
		hark();
		CHECK(Y.tx == DMX_FAILED && strstr(Y.tx_why, no[k].says));
	}
	FK.say_can = FK.say_deny = 0;
	FK.call[0] = 0;
	CHECK(dm32_say_send(copy_of(keep, n), n));
	run(500);
	hark();
	CHECK(Y.tx == DMX_FAILED && strstr(Y.tx_why, "callsign"));
	snprintf(FK.call, sizeof(FK.call), "ZL1TST-7");
	FK.say_out_s = 10;
	run(3500);
	hark();
	CHECK(Y.longest_s == 4);
	CHECK(dm32_say_send(copy_of(keep, n), n));
	run(500);
	hark();
	CHECK(Y.tx == DMX_FAILED && strstr(Y.tx_why, "time-out"));
	FK.say_out_s = 0;			// (none)
	// it waits for a clear channel
	FK.tv_wait = true;
	run(3500);
	hark();
	CHECK(Y.can && Y.busy && Y.longest_s == 140);
	CHECK(dm32_say_send(copy_of(keep, n), n));
	run(5000);
	hark();
	CHECK(Y.tx == DMX_WAITING);
	FK.tv_wait = false;
	run(1000);
	hark();
	CHECK(Y.tx == DMX_SENDING);
	// the cable comes out
	cable = DMC_NONE;
	run(1000);
	hark();
	CHECK(Y.tx == DMX_FAILED && !Y.known && !dm32_say_send(copy_of(keep, n), n));
	cable = DMC_SERIAL;
	FK.has_say = FK.say_host = false;
	run(9000);
	hark();
	CHECK(Y.known && !Y.built && !Y.can);
	CHECK(dm32_say_send(copy_of(keep, n), n));
	run(500);
	hark();
	CHECK(Y.tx == DMX_FAILED && strstr(Y.tx_why, "firmware"));
	dm32_watch(DMW_NONE);
	dm32_want(false);
	run(1000);
	free(keep);
}

static void test_bad_cable(void)
{
	fresh();
	fake_wpts(120);
	fake_courses(12);
	int sent = 0;
	for (int i = 0; i < 4000; i++) {
		switch (rnd() % 40) {
		case 0: FK.drop = 1 + (int)(rnd() % 2); break;
		case 1: FK.garble = 1; break;
		case 2: FK.noise = 1 + (int)(rnd() % 3); break;
		case 3: FK.stale = 1; break;
		case 4: FK.busy = 1 + (int)(rnd() % 3); break;
		case 5: FK.corrupt_request = 1; break;
		case 6: chunk = 1 + (int)(rnd() % 9); break;
		case 7: chunk = 4096; break;
		case 8: dm32_lists_read(); break;
		case 9: dm32_beacon(); break;
		case 10:
			if (sent < 40 && dm32_msg_send("ZL1ABC-9", "soak", rnd() % 2, false))
				sent++;
			break;
		case 11: fake_msg_end(2 + (int)(rnd() % 4)); break;
		case 12: fake_msg_in("ZL7PQR", "in the soak"); break;
		case 13: dm32_msg_read("ZL7PQR"); break;
		case 14: {
			int n = dm32_msgs(M, DM_MSGS_MAX);
			if (n)
				dm32_msg_delete(M[rnd() % (uint32_t)n].id);
			break;
		}
		case 15: dm32_watch((int)(rnd() % 5)); break;
		case 16: dm32_weather("$WIMDA,29.9213,I,1.0132,B,18.50,C,,C,61.00,,10.90,C,,T,,M,,N,,M*2D\r\n"); break;
		case 17: dm32_wx_on(rnd() % 2); break;
		case 18:
			if (rnd() % 6 == 0) {
				cable = DMC_NONE;
				run(300);
				cable = DMC_SERIAL;
			}
			break;
		case 19:
			if (rnd() % 6 == 0) {
				FK.on = false;
				run(4000);
				FK.on = true;
			}
			break;
		default: break;
		}
		run(40 + rnd() % 400);
	}
	// left alone it comes right: found, its lists read, nothing of ours still on its way
	chunk = 4096;
	FK.drop = FK.garble = FK.noise = FK.stale = FK.busy = FK.corrupt_request = 0;
	fake_msg_end(2);
	run(30000);
	fake_msg_end(2);
	dm32_lists_read();
	run(60000);
	look();
	CHECK(V.state == DM_READY);
	CHECK(dm32_lists_state(NULL) == DML_READ && dm32_wpts(W, DM_WPTS_MAX) == 120 && dm32_courses(C, DM_COURSES_MAX) == 12);
	int n = dm32_msgs(M, DM_MSGS_MAX), waiting = 0, on = 0;
	for (int i = 0; i < n; i++) {
		waiting += M[i].state == DMM_QUEUED || M[i].state == DMM_SENDING;
		on += M[i].on_radio;
	}
	CHECK(waiting == 0 && on <= FK.nmsg);
	// every one the radio lists is one this side has, once
	for (int i = 0; i < FK.nmsg; i++) {
		int have = 0;
		for (int k = 0; k < n; k++)
			have += M[k].on_radio && M[k].radio_ms == FK.msg[i].ms && !strcmp(M[k].text, FK.msg[i].text) &&
				!strcmp(M[k].call, FK.msg[i].from);
		CHECK(have == 1);
	}
}

// ---- Tropo's own navSim, when it is given -------------------------------------------------------------------------
static int sim_in = -1, sim_out = -1;
static pid_t sim_pid;
static uint32_t real_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
static int s_read(void *c, uint8_t *b, int max, uint32_t wait)
{
	(void)c;
	struct pollfd p = { .fd = sim_out, .events = POLLIN };
	if (poll(&p, 1, (int)wait) <= 0)
		return 0;
	ssize_t n = read(sim_out, b, (size_t)max);
	return n > 0 ? (int)n : -1;
}
static bool s_write(void *c, const uint8_t *b, int n) { (void)c; return write(sim_in, b, (size_t)n) == n; }
static void s_drop(void *c)
{
	uint8_t b[256];
	while (s_read(c, b, sizeof(b), 0) > 0)
		;
}
static void s_sleep(uint32_t ms) { usleep(ms * 1000); }
static int s_cable(char *chip, size_t n) { snprintf(chip, n, "pipe"); return DMC_SERIAL; }

static dm_pt_t copy[70000];		// its track, copied
static int ncopy;
static uint32_t copy_seq, gone_id;
static uint16_t copy_slot;
static bool copy_got(const dm_pt_t *p, int n, uint32_t seq, uint16_t slot)
{
	static int no;
	if (++no % 5 == 0)			// (now and then there is no room, and they come again)
		return false;
	for (int i = 0; i < n && ncopy < 70000; i++)
		copy[ncopy++] = p[i];
	copy_seq = seq;
	copy_slot = slot;
	return true;
}
static void copy_gone(uint32_t id) { gone_id = id; }
static void steps(uint32_t ms) { for (uint32_t t0 = real_ms(); real_ms() - t0 < ms;) usleep(dm32_step() * 1000); look(); }
static void copy_all(void)
{
	dm_trk_t t;
	ncopy = 0;
	dm32_trk_from(true, V.uid[0] ? V.uid : "radio", DM_NO_PLACE, 0);
	for (int i = 0; i < 100; i++) {
		steps(100);
		dm32_trk(&t);
		if (ncopy && !t.copying && copy_seq == V.nav.new_seq && copy_slot == V.nav.new_slot)
			break;
	}
}

static bool sim_start(const char *path)
{
	int to[2], from[2];
	if (pipe(to) || pipe(from)) {
		bad++;
		return false;
	}
	sim_pid = fork();
	if (sim_pid == 0) {
		dup2(to[0], 0);
		dup2(from[1], 1);
		close(to[1]);
		close(from[0]);
		execl(path, path, "1200", (char *)NULL);
		_exit(127);
	}
	close(to[0]);
	close(from[1]);
	sim_in = to[1];
	sim_out = from[0];
	dm_hw_t hw = { .port = { .read = s_read, .write = s_write, .drop = s_drop, .ms = real_ms, .sleep = s_sleep },
		       .cable = s_cable };
	dm32_init(&hw);
	dm32_want(true);
	return true;
}

static void sim_stop(void)
{
	close(sim_in);
	close(sim_out);
	waitpid(sim_pid, NULL, 0);
}

static void test_navsim(const char *path)
{
	if (!sim_start(path))
		return;
	dm32_watch(DMW_GPS);
	for (uint32_t t0 = real_ms(); real_ms() - t0 < 4000;) {
		usleep(dm32_step() * 1000);
		look();
		if (V.state == DM_READY && V.nav.known)
			break;
	}
	CHECK(V.state == DM_READY);
	printf("navSim: %s, firmware %s\n", V.board, V.firmware[0] ? V.firmware : "(none)");
	// its walk up Hakarimata: 1200 s from the Ngaruawahia end, 2026-12-05 21:00 UTC
	CHECK(V.nav.known && V.nav.built && (V.nav.flags & DMN_READY));
	CHECK(V.nav.points > 50 && V.nav.capacity >= V.nav.points && V.nav.wpts >= 2 && V.nav.courses >= 1);
	CHECK(V.nav.lat < -376000000 && V.nav.lat > -377500000 && V.nav.lon > 1750000000 && V.nav.lon < 1752500000);
	CHECK(V.nav.time > 850000000u && V.nav.time < 850100000u && V.nav.had_fix);
	CHECK(V.nav.odo_m > 500 && V.nav.odo_m < 20000 && V.nav.moving_s > 600 && V.nav.moving_s <= 1300);
	printf("navSim: %u points of %u, %u waypoints, %u courses, at %.5f %.5f, %d m, odometer %u m\n",
	       (unsigned)V.nav.points, (unsigned)V.nav.capacity, V.nav.wpts, V.nav.courses, V.nav.lat / 1e7, V.nav.lon / 1e7,
	       V.nav.alt_m, (unsigned)V.nav.odo_m);
	dm32_lists_read();
	for (uint32_t t0 = real_ms(); real_ms() - t0 < 4000 && dm32_lists_state(NULL) != DML_READ;)
		usleep(dm32_step() * 1000);
	CHECK(dm32_lists_state(NULL) == DML_READ);
	int nw = dm32_wpts(W, DM_WPTS_MAX), nc = dm32_courses(C, DM_COURSES_MAX);
	CHECK(nw == V.nav.wpts && nc == V.nav.courses);
	for (int i = 0; i < nw; i++) {
		printf("navSim: waypoint %u \"%s\" %.5f %.5f\n", W[i].number, W[i].name, W[i].lat / 1e7, W[i].lon / 1e7);
		CHECK(W[i].number >= 1 && W[i].lat < -376000000 && W[i].lat > -377500000 && W[i].lon > 1750000000);
	}
	for (int i = 0; i < nc; i++) {
		printf("navSim: course %u \"%s\" through %u waypoints\n", C[i].number, C[i].name, C[i].n);
		CHECK(C[i].n >= 2);
		for (int k = 0; k < C[i].n && k < DM_COURSE_PTS; k++) {
			bool known = false;
			for (int w = 0; w < nw; w++)
				known |= W[w].number == C[i].wpt[k];
			CHECK(known);
		}
	}
	// a weather sentence between its requests, as a bridge sends: it goes on answering
	dm32_wx_on(true);
	dm32_weather("$WIMDA,29.9213,I,1.0132,B,18.50,C,,C,61.00,,10.90,C,,T,,M,,N,,M*2D\r\n");
	uint32_t nav0 = V.nav.read_ms;
	for (uint32_t t0 = real_ms(); real_ms() - t0 < 2500;)
		usleep(dm32_step() * 1000);
	look();
	CHECK(V.wx_sent == 1 && V.state == DM_READY && V.nav.read_ms != nav0 && V.misses == 0 && V.garbled == 0);
	// its track, all of it, in order; a part of it deleted from it, which it does in its own housekeeping; and what is left
	dm32_trk_to(copy_got, copy_gone);
	copy_all();
	bool order = true;
	double way = 0;
	for (int i = 1; i < ncopy; i++) {
		order &= copy[i].t > copy[i - 1].t && copy[i].lat < -376000000 && copy[i].lon > 1750000000;
		if (!copy[i].seg)
			way += hypot((copy[i].lat - copy[i - 1].lat) * 0.01113195, (copy[i].lon - copy[i - 1].lon) * 0.01113195 * 0.7915);
	}
	printf("navSim: %d points of its track copied, %.0f m along them\n", ncopy, way);
	CHECK(ncopy > 50 && (uint32_t)ncopy == V.nav.points && order && copy[0].seg);
	CHECK(way > V.nav.odo_m * 0.7 && way < V.nav.odo_m * 1.2);
	const int all = ncopy, a = all / 4, b = all / 2;
	const uint32_t ta = copy[a].t, tb = copy[b].t;
	dm32_trk_forget(7, V.uid[0] ? V.uid : "radio", ta, tb);
	for (int i = 0; i < 150 && !gone_id; i++)
		steps(100);
	dm_trk_t t;
	dm32_trk(&t);
	CHECK(gone_id == 7 && t.forget == DMF_NONE);
	copy_all();
	bool any = false;
	for (int i = 0; i < ncopy; i++)
		any |= copy[i].t >= ta && copy[i].t < tb;
	CHECK(!any && ncopy >= all - (b - a) && copy[a].t >= tb && copy[a].seg);
	printf("navSim: %d of them deleted from it, %d left\n", b - a, ncopy);
	dm32_trk_to(NULL, NULL);
	kill(sim_pid, SIGTERM);
	sim_stop();
}

// The messages over a restart of this side: as a file's bytes, and back
static uint8_t kept[DM_KEEP_MAX + 100];
static int nkept;
static void off_and_on(void)
{
	nkept = dm32_msgs_keep(kept, DM_KEEP_MAX);
	dm_hw_t hw = { .port = port, .cable = p_cable, .clock = p_clock, .changed = p_changed };
	dm32_init(&hw);
	CHECK(dm32_msgs(M, DM_MSGS_MAX) == 0);
	CHECK(nkept > 0 && dm32_msgs_kept(kept, nkept));
	dm32_want(true);
}
static void kept_sum(int n)		// its check made right again
{
	uint32_t h = 2166136261u;
	for (int i = 12; i < n; i++)
		h = (h ^ kept[i]) * 16777619u;
	dl_p32(kept + 8, h);
	dl_p32(kept + 4, (uint32_t)n);
}
static void test_kept(void)
{
	fresh();
	off_and_on();			// none at all
	CHECK(nkept == 20 && dm32_msgs(M, DM_MSGS_MAX) == 0);
	run(3000);
	fake_msg_in("ZL1ABC-9", "On the summit, back by 3");
	run(5000);
	dm32_msg_read("ZL1ABC-9");
	fake_msg_in("ZL2TDK-7", "Where are you?");
	run(5000);
	CHECK(dm32_msg_send("ZL1ABC-9", "Copy that", true, false));
	run(3000);
	fake_msg_end(2);
	run(3000);
	CHECK(dm32_msg_send("ZL2TDK-7", "At the hut", true, false));
	run(3000);			// (with the radio, which waits for its answer)
	CHECK(dm32_msg_send("ZL3DEF-7", "Good evening", true, true));
	run(1000);
	fake_msg_in("ZL3DEF-7", "Not for keeping");
	run(5000);
	int n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 6);
	cable = DMC_NONE;		// one is deleted with the radio away: it doesn't know
	run(1000);
	dm32_msg_delete(M[find_msg(n, "Not for keeping")].id);
	const uint32_t when = M[find_msg(n, "Where are you?")].when;
	off_and_on();
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 5 && dm32_unread() == 1);
	CHECK(M[0].state == DMM_NOT_SENT && !strcmp(M[0].call, "ZL3DEF-7") && !strcmp(M[0].text, "Good evening"));
	CHECK(M[1].state == DMM_SENDING && !strcmp(M[1].text, "At the hut") && !M[1].on_radio);
	CHECK(M[2].state == DMM_DELIVERED && M[3].state == DMM_IN && !M[3].read && M[3].when == when && M[4].read);
	for (int i = 0; i < n; i++)
		for (int k = 0; k < i; k++)
			CHECK(M[i].id != M[k].id);
	// the radio, on all the while, lists them still: each is known again, and the one deleted goes from there too
	const int sent = FK.nmsg;
	cable = DMC_SERIAL;
	run(12000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 5 && find_msg(n, "Not for keeping") < 0 && FK.nmsg == sent - 1);
	CHECK(M[find_msg(n, "At the hut")].state == DMM_SENDING && M[find_msg(n, "At the hut")].on_radio);
	CHECK(M[find_msg(n, "Good evening")].state == DMM_NOT_SENT);
	fake_msg_end(2);
	run(4000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 5 && M[find_msg(n, "At the hut")].state == DMM_DELIVERED && dm32_unread() == 1);
	// both of them off, one of ours on its way: how it went can't be known, and nothing comes twice
	CHECK(dm32_msg_send("ZL2TDK-7", "On my way down", true, false));
	run(3000);
	off_and_on();
	FK.nmsg = 0;
	FK.ms = 5000;
	FK.msg_pending = false;
	run(15000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == 6 && M[0].state == DMM_SENT && !M[0].on_radio && dm32_unread() == 1);
	// what isn't a whole file of these isn't read, and leaves the list empty
	nkept = dm32_msgs_keep(kept, DM_KEEP_MAX);
	CHECK(dm32_msgs_keep(kept, nkept - 1) == 0);
	nkept = dm32_msgs_keep(kept, nkept);
	int wrong = 0;
	for (int k = 0; k < nkept; k++)
		wrong += dm32_msgs_kept(kept, k);
	for (int k = 0; k < nkept; k++) {
		kept[k] ^= (uint8_t)(1 << k % 8);
		wrong += (k < 16 || k > 19) && dm32_msgs_kept(kept, nkept);
		kept[k] ^= (uint8_t)(1 << k % 8);
	}
	CHECK(wrong == 0 && dm32_msgs_kept(kept, nkept));
	// ... nor one whose check is right and what is in it isn't: refused, or read as texts that end where they should
	srand(7);
	int took = 0;
	static uint8_t was[DM_KEEP_MAX];
	memcpy(was, kept, (size_t)nkept);
	for (int k = 0; k < 20000; k++) {
		int m = nkept;
		memcpy(kept, was, (size_t)nkept);
		for (int j = rand() % 4; j >= 0; j--)
			kept[12 + rand() % (nkept - 12)] = (uint8_t)rand();
		if (k % 3 == 0)
			m = 20 + rand() % (nkept - 20);
		kept_sum(m);
		if (dm32_msgs_kept(kept, m)) {
			took++;
			const int c = dm32_msgs(M, DM_MSGS_MAX);
			for (int i = 0; i < c; i++)
				if (memchr(M[i].call, 0, sizeof(M[i].call)) == NULL || memchr(M[i].text, 0, sizeof(M[i].text)) == NULL)
					wrong++;
		} else if (dm32_msgs(M, DM_MSGS_MAX)) {
			wrong++;
		}
	}
	CHECK(wrong == 0 && took > 1000);
	memcpy(kept, was, (size_t)nkept);
	CHECK(dm32_msgs_kept(kept, nkept));
	// as many as there is room for, each as long as they come: all of it fits in the file
	char text[80];
	run(3000);
	for (int i = 0; i < DM_MSGS_MAX + 30; i++) {
		snprintf(text, sizeof(text), "%03d", i);
		memset(text + 3, 'w', 64);
		text[67] = 0;
		fake_msg_in("ZL1ABC-15", text);
		run(1500);
		if (i % 4 == 0)
			run(3000);
	}
	run(6000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == DM_MSGS_MAX && !strncmp(M[0].text, "229", 3));
	cable = DMC_NONE;
	run(1000);
	for (int i = 0; i < 8; i++)
		dm32_msg_delete(M[i].id);
	off_and_on();
	CHECK(nkept > 15000 && dm32_msgs(M, DM_MSGS_MAX) == DM_MSGS_MAX - 8 && !strncmp(M[0].text, "221", 3));
	cable = DMC_SERIAL;
	run(15000);
	CHECK(dm32_msgs(M, DM_MSGS_MAX) == DM_MSGS_MAX - 8 && FK.nmsg == 0);
}

// ---- Its satellites -----------------------------------------------------------------------------------------------
static dm_sats_t Q;
static void sats(void) { look(); dm32_sats(&Q); }

// A set of elements that can be: an orbit like the space station's, with this catalog number
static void elements(dm_sat_rec_t *r, uint32_t norad, const char *name, uint32_t rx, uint32_t tx, int tone)
{
	memset(r, 0, sizeof(*r));
	r->norad = norad;
	r->rx_hz = rx;
	r->tx_hz = tx;
	r->tone = (uint16_t)tone;
	r->epoch = 1797854400u;			// 2026-12-21 12:00 UTC
	snprintf(r->name, sizeof(r->name), "%s", name);
	snprintf(r->l1, sizeof(r->l1), "1 %05uU 98067A   26355.50000000  .00001000  00000-0  10000-3 0  999", (unsigned)norad % 100000u);
	snprintf(r->l2, sizeof(r->l2), "2 %05u  51.6400 %03u.0000 0005000  10.0000  20.0000 15.5000000012345", (unsigned)norad % 100000u,
		 (unsigned)norad % 360u);
	for (int k = 0; k < 2; k++) {
		char *l = k ? r->l2 : r->l1;
		int sum = 0;
		for (int i = 0; i < 68; i++)
			sum += l[i] >= '0' && l[i] <= '9' ? l[i] - '0' : l[i] == '-';
		l[68] = (char)('0' + sum % 10);
		l[69] = 0;
	}
}

static void put_in(const dm_sat_rec_t *r) { fake_sat(r->norad, r->name, r->l1, r->l2, r->rx_hz, r->tx_hz, r->tone); }
static bool holds(const dm_sat_rec_t *r, int n)	// these and no others, as they were sent
{
	if (FK.nsat != n)
		return false;
	int same = 0;
	for (int i = 0; i < n; i++)
		for (int k = 0; k < n; k++)
			same += FK.sat[k].norad == r[i].norad && FK.sat[k].epoch == r[i].epoch && FK.sat[k].rx_hz == r[i].rx_hz &&
				FK.sat[k].tx_hz == r[i].tx_hz && FK.sat[k].tone == r[i].tone && !strcmp(FK.sat[k].name, r[i].name) &&
				!strcmp(FK.sat[k].l1, r[i].l1) && !strcmp(FK.sat[k].l2, r[i].l2);
	return same == n;
}

static void test_sats(void)
{
	static dm_sat_rec_t R[11];
	static const char *const names[11] = { "ISS", "SO-50", "AO-91", "AO-123", "PO-101", "RS95S", "CAS-3H", "TEVEL2-1", "SONATE-2",
					       "A name as long as the radio has any room for, 48", "one more" };
	static const uint32_t ids[11] = { 25544, 27607, 43017, 61781, 43678, 67291, 40908, 63217, 59112, 7, 99999 };
	for (int i = 0; i < 11; i++)
		elements(&R[i], ids[i], names[i], 437800000u - 25000u * (uint32_t)i, 145990000u - 5000u * (uint32_t)i, i % 3 ? 670 : 0);
	// a radio that has none, and one with three; one with elements alone
	fresh();
	sats();
	CHECK(Q.built && Q.can && Q.known && Q.n == 0 && Q.most == 10 && !Q.tracking);
	put_in(&R[0]);
	put_in(&R[1]);
	put_in(&R[2]);
	FK.sat[2].rx_hz = 0;
	cable = DMC_NONE;
	run(1000);
	sats();
	CHECK(!Q.known && !Q.built && Q.n == 0);
	cable = DMC_SERIAL;
	run(3000);
	sats();
	CHECK(Q.known && Q.n == 3 && Q.sat[0].norad == 25544 && Q.sat[0].rx_hz == 437800000u && Q.sat[0].tx_hz == 145990000u && Q.sat[0].tone == 0);
	CHECK(Q.sat[1].norad == 27607 && Q.sat[1].tone == 670 && Q.sat[1].epoch == R[1].epoch && Q.sat[2].rx_hz == 0);
	// it is told to follow one, and does; and to stop, and has its channel back
	const uint32_t rx = FK.rx_hz, tx = FK.tx_hz;
	dm32_sat_track(27607, false);
	sats();
	CHECK(Q.ask == DMSA_STARTING && Q.ask_norad == 27607);
	run(2000);
	sats();
	CHECK(Q.ask == DMSA_STARTED && Q.tracking && Q.norad == 27607 && Q.status >= DMSAT_BELOW && !Q.why[0]);
	CHECK(FK.sat_on && FK.sat[FK.sat_at].norad == 27607 && V.radio.rx_hz / 1000000u == 437 && V.radio.rx_hz != rx);
	int views = FK.seen[DL_GET_VIEW];
	run(10000);
	CHECK(FK.seen[DL_GET_VIEW] - views >= 5);	// its view is looked at more often while it does
	dm32_sat_track(25544, false);		// another in its place
	run(2000);
	sats();
	CHECK(Q.ask == DMSA_STARTED && Q.norad == 25544);
	dm32_sat_stop(false);
	run(2000);
	sats();
	CHECK(Q.ask == DMSA_STOPPED && !Q.tracking && Q.norad == 0 && FK.rx_hz == rx && FK.tx_hz == tx && !FK.sat_on);
	// one that is picked on the radio itself is seen too, and one that was put in since: its list is read again, once
	dm_sat_rec_t late;
	elements(&late, 70000, "NEW", 436500000, 145900000, 0);
	put_in(&late);
	FK.sat_on = true;
	FK.sat_at = 3;
	FK.sat_was_rx = rx;
	FK.sat_was_tx = tx;
	int lists = FK.seen[DL_SATELLITE];
	run(12000);
	sats();
	CHECK(Q.tracking && Q.norad == 70000 && Q.n == 4);
	run(12000);
	CHECK(FK.seen[DL_SATELLITE] - lists == 3);
	fake_sat_back();
	run(4000);
	sats();
	CHECK(!Q.tracking);
	// it says no, or takes it and nothing comes of it: why is said
	dm32_sat_track(43678, false);
	run(2000);
	sats();
	CHECK(Q.ask == DMSA_FAILED && strstr(Q.why, "isn't in the radio"));
	dm32_sat_track(43017, false);
	run(2000);
	sats();
	CHECK(Q.ask == DMSA_FAILED && strstr(Q.why, "no frequencies"));
	FK.sat_deaf = true;
	dm32_sat_track(25544, true);
	run(4000);
	sats();
	CHECK(Q.ask == DMSA_STARTING && Q.ask_self);
	run(4000);
	sats();
	CHECK(Q.ask == DMSA_FAILED && strstr(Q.why, "scans") && !Q.tracking);
	FK.sat_deaf = false;
	dm32_sat_track(25544, false);
	run(2000);
	FK.sat_stuck = true;
	dm32_sat_stop(false);
	run(8000);
	sats();
	CHECK(Q.ask == DMSA_FAILED && strstr(Q.why, "Back") && Q.tracking);
	FK.sat_stuck = false;
	// none of it while it follows one, and once it is stopped all of them: these and no others
	CHECK(dm32_sat_load(R, 10));
	run(1000);
	sats();
	CHECK(Q.load == DMSL_FAILED && strstr(Q.load_why, "following") && FK.nsat == 4);
	dm32_sat_stop(false);
	run(2000);
	CHECK(!dm32_sat_load(R, 0) && !dm32_sat_load(R, 11));
	CHECK(dm32_sat_load(R, 10) && !dm32_sat_load(R, 10));
	sats();
	CHECK(Q.load == DMSL_GOING);
	dm32_sat_track(25544, false);		// (nothing else of the kind meanwhile)
	run(60);
	sats();
	CHECK(Q.ask == DMSA_FAILED && strstr(Q.why, "being given"));
	uint32_t t0 = t_ms;
	while (Q.load == DMSL_GOING && t_ms - t0 < 20000) {
		run(20);
		sats();
	}
	CHECK(Q.load == DMSL_DONE && Q.pct == 100 && holds(R, 10) && Q.n == 10 && Q.sat[0].norad == 7 && Q.sat[9].norad == 67291);
	CHECK(t_ms - t0 < 4000);
	dm32_sat_seen();
	sats();
	CHECK(Q.load == DMSL_NONE);
	// one alone, and in a firmware that takes them the older way
	CHECK(dm32_sat_load(R + 3, 1));
	run(3000);
	sats();
	CHECK(Q.load == DMSL_DONE && holds(R + 3, 1));
	FK.sat_version = 5;
	CHECK(dm32_sat_load(R, 4));
	run(3000);
	sats();
	CHECK(Q.load == DMSL_DONE && holds(R, 4));
	CHECK(dm32_sat_load(R, 5));
	run(3000);
	sats();
	CHECK(Q.load == DMSL_FAILED && strstr(Q.load_why, "update Tropo") && holds(R, 4));
	FK.sat_version = 7;
	// answers lost and late, busy, garbled: it gets there all the same, or says that it didn't, and never a part of them
	srand(5);
	int done = 0, failed_ = 0;
	for (int k = 0; k < 400; k++) {
		const int n = 1 + rand() % 10, from = rand() % (11 - n), had = FK.nsat;
		static uint8_t before[sizeof(FK.sat)];
		memcpy(before, FK.sat, sizeof(before));
		CHECK(dm32_sat_load(R + from, n));
		sats();
		for (t0 = t_ms; Q.load == DMSL_GOING && t_ms - t0 < 60000;) {
			run(20 + (uint32_t)rand() % 60);
			if (rand() % 20 == 0)
				FK.drop = 1 + rand() % 2;
			if (rand() % 30 == 0)
				FK.garble = 1;
			if (rand() % 40 == 0)
				FK.stale = 1;
			if (rand() % 60 == 0)
				FK.busy = 1 + rand() % 3;
			if (rand() % 60 == 0)
				FK.corrupt_request = 1;
			if (rand() % 90 == 0)
				FK.sat_refuse = 1 + rand() % 3;
			sats();
		}
		FK.drop = FK.garble = FK.stale = FK.busy = FK.corrupt_request = FK.sat_refuse = 0;
		if (Q.load == DMSL_DONE) {
			CHECK(holds(R + from, n));
			done++;
		} else {
			CHECK(Q.load == DMSL_FAILED && Q.load_why[0]);
			CHECK(holds(R + from, n) || (FK.nsat == had && !memcmp(before, FK.sat, sizeof(before))));
			failed_++;
		}
		run(8000);
		sats();
		CHECK(V.state == DM_READY);
	}
	CHECK(done > 250 && failed_ > 0);
	// the cable out in the middle of it: what it has is what it had, and that is said
	CHECK(dm32_sat_load(R, 3));
	run(3000);
	CHECK(dm32_sat_load(R, 10));
	run(200);
	cable = DMC_NONE;
	run(500);
	sats();
	CHECK(Q.load == DMSL_FAILED && strstr(Q.load_why, "stopped answering") && holds(R, 3) && !dm32_sat_load(R, 10));
	cable = DMC_SERIAL;
	run(3000);
	CHECK(dm32_sat_load(R, 10));
	run(4000);
	sats();
	CHECK(Q.load == DMSL_DONE && holds(R, 10));
	// ... and of a start
	dm32_sat_track(25544, false);
	run(100);
	cable = DMC_NONE;
	run(1000);
	sats();
	CHECK(Q.ask == DMSA_FAILED && !Q.tracking);
	cable = DMC_SERIAL;
	run(13000);
	sats();
	CHECK(Q.tracking && Q.norad == 25544);		// (it did start: that is seen once it answers again)
	dm32_sat_stop(true);
	run(2000);
	// something else of ours on the air
	CHECK(dm32_say_send(calloc(1, 3000), 3000));
	run(500);
	dm32_sat_track(25544, false);
	run(100);
	CHECK(dm32_sat_load(R, 2));
	run(1000);
	sats();
	CHECK(Q.ask == DMSA_FAILED && strstr(Q.why, "voice") && Q.load == DMSL_FAILED && strstr(Q.load_why, "voice") && holds(R, 10));
	// firmware without satellites, and one that can't be told to
	fresh();
	FK.has_sats = false;
	snprintf(FK.features, sizeof(FK.features), "FM,APRS");
	cable = DMC_NONE;
	run(500);
	cable = DMC_SERIAL;
	lists = FK.seen[DL_SATELLITE];
	run(20000);
	sats();
	CHECK(!Q.built && !Q.can && !Q.known && FK.seen[DL_SATELLITE] == lists);
	dm32_sat_track(25544, false);
	run(300);
	CHECK(dm32_sat_load(R, 2));
	run(1000);
	sats();
	CHECK(Q.ask == DMSA_FAILED && strstr(Q.why, "no satellite tracking") && Q.load == DMSL_FAILED && Q.load_why[0]);
	fresh();
	put_in(&R[0]);
	FK.has_sat_track = false;
	snprintf(FK.features, sizeof(FK.features), "FM,APRS,SATELLITE_TLE");
	cable = DMC_NONE;
	run(500);
	cable = DMC_SERIAL;
	run(3000);
	dm32_sat_track(25544, false);
	run(500);
	sats();
	CHECK(Q.built && !Q.can && Q.known && Q.n == 1 && Q.ask == DMSA_FAILED && strstr(Q.why, "can't be told"));
	CHECK(dm32_sat_load(R, 2));
	run(3000);
	sats();
	CHECK(Q.load == DMSL_DONE && holds(R, 2));
}

// ---- Packet radio: the frames both ways -------------------------------------------------------------------------------
static uint8_t pk_f[40][DM_PKT_FRAME], pk_out[40][DM_PKT_FRAME];
static int pk_n[40], pk_got, pk_onair, pk_air_n[40], pk_took, pk_refused, pk_overs, pk_ticks;
static char pk_why[128], pk_over[64];
static void pk_hear(const uint8_t *f, int n)
{
	CHECK(pk_got < 40);
	memcpy(pk_f[pk_got], f, (size_t)n);
	pk_n[pk_got++] = n;
}
static void pk_gone(const uint8_t *f, int n, int whose, const char *why)
{
	(void)f;
	(void)n;
	CHECK(whose == DMK_TALK || whose == DMK_MEMO);
	if (why)
		pk_refused++, snprintf(pk_why, sizeof(pk_why), "%s", why);
	else
		pk_took++;
}
static void pk_all_over(const char *why) { pk_overs++; snprintf(pk_over, sizeof(pk_over), "%s", why); }
static void pk_tick_(void) { pk_ticks++; }
static void pk_air(const uint8_t *f, int n)
{
	if (pk_onair < 40) {
		memcpy(pk_out[pk_onair], f, (size_t)n);
		pk_air_n[pk_onair] = n;
	}
	pk_onair++;
}
static int pk_frame(uint8_t *b, const char *to, const char *from, int text)	// a UI frame with that much text
{
	int at = 0;
	for (int k = 0; k < 2; k++) {
		const char *c = k ? from : to;
		for (int i = 0; i < 6; i++)
			b[at++] = (uint8_t)((i < (int)strlen(c) ? c[i] : ' ') << 1);
		b[at++] = (uint8_t)(0x60 | (k ? 1 : 0x80));
	}
	b[at++] = 0x03;
	b[at++] = 0xF0;
	for (int i = 0; i < text; i++)
		b[at++] = (uint8_t)(i * 7 + text);
	return at;
}
static bool pk_put(const char *from, int text, int whose)
{
	uint8_t b[DM_PKT_FRAME + 8];
	return dm32_pkt_send(b, pk_frame(b, "CQ", from, text), whose);
}

static void test_packet(void)
{
	static const dm_pkt_io_t io = { .got = pk_hear, .gone = pk_gone, .over = pk_all_over, .tick = pk_tick_ };
	uint8_t b[DM_PKT_FRAME];
	dm32_pkt_io(&io);
	fresh();
	FK.pkt_air = pk_air;
	snprintf(FK.call, sizeof(FK.call), "ZL1TST-7");
	// it is off until it is wanted, and what is heard meanwhile isn't asked for
	run(5000);
	look();
	CHECK(V.pkt.known && V.pkt.built && !V.pkt.on && !V.pkt.can_send && !FK.pkt_on && pk_ticks > 20 && !dm32_pkt_wanted());
	FK.rx_hz = FK.tx_hz = 144650000;	// (it was on a repeater's channel, which can't take packets)
	run(5000);
	look();
	CHECK(V.pkt.can_send && V.pkt.tx_hz == 144650000);
	fake_pkt_hear(b, pk_frame(b, "APRS", "ZL2TDK", 30));
	run(3000);
	CHECK(pk_got == 0 && FK.pkt_ends == 0);
	dm32_pkt_on(true);
	run(300);			// (at once, not when its slow turn comes)
	look();
	CHECK(V.pkt.on && FK.pkt_on && V.pkt.hears && dm32_pkt_wanted());
	// it stays on for as long as it is wanted
	run(120000);
	CHECK(FK.pkt_on && pk_overs == 0);
	// heard: whole, in order, soon; and as many at once as the radio had room for
	for (int i = 0; i < 6; i++)
		fake_pkt_hear(b, pk_frame(b, "APRS", "ZL2TDK", 10 + i * 13));
	run(400);
	CHECK(pk_got == 6);
	for (int i = 0; i < 6; i++)
		CHECK(pk_n[i] == pk_frame(b, "APRS", "ZL2TDK", 10 + i * 13) && !memcmp(pk_f[i], b, (size_t)pk_n[i]));
	for (int i = 0; i < 3; i++)
		fake_pkt_hear(b, pk_frame(b, "APRS", "ZL2TDK", 230));
	run(400);
	look();
	CHECK(pk_got == 8 && FK.pkt_lost == 1);
	run(2500);
	look();
	CHECK(V.pkt.heard == 8 && V.pkt.lost == 1);
	// sent: each whole, in the order they were given, however slowly the radio lets them go
	for (int i = 0; i < 20; i++)
		CHECK(pk_put("ZL1TST", i == 3 ? 312 : i * 13, i & 1 ? DMK_MEMO : DMK_TALK));
	CHECK(dm32_pkt_waiting() == 20);
	run(1500);
	look();
	CHECK(pk_took >= 2 && pk_took <= 6 && FK.npkt_air && dm32_pkt_waiting() == 20 - pk_took);
	run(1500);
	look();
	CHECK(V.pkt.sending && V.pkt.queued >= 1);
	run(60000);
	CHECK(pk_took == 20 && pk_onair == 20 && pk_refused == 0 && dm32_pkt_waiting() == 0);
	for (int i = 0; i < 20; i++)
		CHECK(pk_air_n[i] == pk_frame(b, "CQ", "ZL1TST", i == 3 ? 312 : i * 13) && !memcmp(pk_out[i], b, (size_t)pk_air_n[i]));
	// one the radio won't have doesn't keep the rest from going; and it says why
	pk_put("ZL9XYZ", 5, DMK_TALK);
	pk_put("ZL1TST", 6, DMK_TALK);
	run(3000);
	CHECK(pk_refused == 1 && strstr(pk_why, "callsign") && pk_took == 21);
	FK.pkt_no = "receive only";
	pk_put("ZL1TST", 7, DMK_MEMO);
	run(3000);
	look();
	CHECK(pk_refused == 2 && strstr(pk_why, "this channel can't send") && !V.pkt.can_send && V.pkt.on);
	FK.pkt_no = NULL;
	// those of one are called off, and the others go
	run(20000);
	pk_onair = 0;
	for (int i = 0; i < 12; i++)
		pk_put("ZL1TST", 20 + i, i & 1 ? DMK_MEMO : DMK_TALK);
	dm32_pkt_drop(DMK_MEMO);
	CHECK(dm32_pkt_waiting() == 6);
	run(30000);
	CHECK(pk_onair == 6 && pk_out[5][16] == 30);
	// more than there is room for isn't taken
	int took = 0;
	while (pk_put("ZL1TST", 1, DMK_TALK))
		took++;
	CHECK(took == 96 && dm32_pkt_waiting() == 96);
	// turned off: the radio is told so at once, and what waited doesn't go
	pk_overs = 0;
	dm32_pkt_on(false);
	CHECK(pk_overs == 1 && !strcmp(pk_over, "packet was turned off") && dm32_pkt_waiting() == 0);
	run(300);
	look();
	CHECK(!FK.pkt_on && FK.pkt_ends == 1 && !V.pkt.on);
	run(60000);
	CHECK(FK.pkt_ends == 1 && pk_overs == 1);
	// one that another computer has on isn't ended from here
	FK.pkt_on = true;
	FK.pkt_ask_ms = FK.ms;
	run(12000);
	look();
	CHECK(V.pkt.on && FK.pkt_on && FK.pkt_ends == 1);
	FK.pkt_on = false;
	run(5000);
	// answers that don't come, or come wrong: nothing is lost, and nothing comes twice but what was asked for twice
	dm32_pkt_on(true);
	run(1000);
	pk_got = pk_took = pk_onair = pk_refused = 0;
	for (int i = 0; i < 12; i++) {
		pk_put("ZL1TST", 100 + i, DMK_TALK);
		if (i % 3 == 0)
			FK.drop = 1;
		else if (i % 3 == 1)
			FK.garble = 1;
		else
			FK.busy = 1;
		fake_pkt_hear(b, pk_frame(b, "APRS", "ZL2TDK", 60 + i));
		run(5000);
	}
	run(20000);
	CHECK(pk_took == 12 && pk_refused == 0 && pk_onair >= 12 && pk_onair <= 16);
	CHECK(pk_got >= 6);			// (what an answer that was lost had in it is gone: the radio has let go of it)
	// the KISS setting holds its port: it says so
	FK.pkt_kiss = true;
	run(3000);
	look();
	CHECK(V.pkt.kiss && !V.pkt.on && !strcmp(pk_over, "packet mode ended on the radio"));
	FK.pkt_kiss = false;
	run(3000);
	look();
	CHECK(V.pkt.on);
	// the radio is switched off
	pk_put("ZL1TST", 9, DMK_TALK);
	FK.on = false;
	pk_overs = 0;
	run(9000);
	look();
	CHECK(V.state != DM_READY && pk_overs == 1 && !strcmp(pk_over, "the radio stopped answering on the cable") && dm32_pkt_waiting() == 0);
	FK.on = true;
	FK.pkt_on = false;
	run(12000);
	look();
	CHECK(V.state == DM_READY && V.pkt.on && FK.pkt_on);	// (and back on by itself)
	// messages by APRS go as they always do beside it
	CHECK(dm32_msg_send("ZL2TDK-9", "Back by six", true, false));
	pk_onair = 0;
	for (int i = 0; i < 4; i++)
		pk_put("ZL1TST", 200, DMK_TALK);
	run(8000);
	look();
	CHECK(FK.nmsg && !strcmp(FK.msg[0].text, "Back by six") && pk_onair == 4 && pk_air_n[3] == 216);
	dm32_pkt_on(false);
	run(1000);
	static const dm_pkt_io_t none;
	dm32_pkt_io(&none);
}

// ... and the radio's real store of them behind its real command (sat_sim.c), when that is given
static void test_satsim(const char *path)
{
	static dm_sat_rec_t R[10];
	for (int i = 0; i < 10; i++)
		elements(&R[i], 90001u - 7u * (uint32_t)i, i ? "TEVEL2-4" : "Forty-eight letters are the most a name can have",
			 i & 1 ? 145960000u : 437800000u, i & 1 ? 435250000u : 145990000u, i % 3 ? 670 : 0);
	if (!sim_start(path))
		return;
	steps(1500);
	sats();
	CHECK(V.state == DM_READY && Q.built && Q.can && Q.known && Q.most == 10 && Q.n == 0);
	for (int k = 0; k < 4; k++) {
		static const int many[4] = { 10, 5, 4, 1 };
		const int n = many[k];
		CHECK(dm32_sat_load(R, n));
		sats();
		const uint32_t t0 = real_ms();
		while (Q.load == DMSL_GOING && real_ms() - t0 < 9000) {
			steps(10);
			sats();
		}
		printf("satSim: %d of them loaded in %u ms%s%s\n", n, (unsigned)(real_ms() - t0), Q.load_why[0] ? ": " : "", Q.load_why);
		CHECK(Q.load == DMSL_DONE && Q.n == n);
		int same = 0;
		for (int i = 0; i < n; i++)
			for (int j = 0; j < Q.n; j++)
				same += Q.sat[j].norad == R[i].norad && Q.sat[j].epoch == R[i].epoch && Q.sat[j].rx_hz == R[i].rx_hz &&
					Q.sat[j].tx_hz == R[i].tx_hz && Q.sat[j].tone == R[i].tone;
		CHECK(same == n);
	}
	// one that it can't have: a frequency outside its bands. It says no, and has what it had
	dm_sat_rec_t odd = R[1];
	odd.tx_hz = 29400000;
	CHECK(dm32_sat_load(&odd, 1));
	for (const uint32_t t0 = real_ms(); real_ms() - t0 < 4000;) {
		steps(50);
		sats();
		if (Q.load != DMSL_GOING)
			break;
	}
	CHECK(Q.load == DMSL_FAILED && Q.n == 1 && Q.sat[0].norad == R[0].norad);
	dm32_sat_track(R[0].norad, false);
	steps(1500);
	sats();
	CHECK(Q.ask == DMSA_STARTED && Q.tracking && Q.norad == R[0].norad);
	dm32_sat_stop(false);
	steps(1500);
	sats();
	CHECK(Q.ask == DMSA_STOPPED && !Q.tracking);
	dm32_sat_track(12345, false);
	steps(500);
	sats();
	CHECK(Q.ask == DMSA_FAILED && Q.why[0]);
	sim_stop();
}

int main(int argc, char **argv)
{
	test_link();
	test_find();
	test_lists();
	test_msgs();
	test_kept();
	test_aprs();
	test_tv();
	test_say();
	test_sats();
	test_packet();
	test_bad_cable();
	free(track);
	if (argc > 1)
		test_navsim(argv[1]);
	else
		printf("dm32: Tropo's own navSim wasn't given: not run against it\n");
	if (argc > 2)
		test_satsim(argv[2]);
	printf("dm32: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
