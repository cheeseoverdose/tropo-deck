// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV on its programming cable (main/dm32_link.c, main/dm32.c) against a radio made up here (fake_dm32.c):
// the frames and their check, answers that come late, garbled, in pieces or not at all, and then the service: finding
// the radio, what it says of itself, its waypoints by the hundred, the APRS messages to and fro, the beacon, the
// weather, and the cable pulled out or the radio switched off in the middle of each.
//
//   test_dm32 [navSim]   navSim: Tropo's own tests/host/navSim, the radio's real navigation behind its real debug
//                        link, on a pipe: the same client reads it, when its path is given
#include "dm32.h"
#include "fake_dm32.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>

static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// ---- The cable ----------------------------------------------------------------------------------------------------
static uint32_t t_ms = 1000;
static int cable = DMC_SERIAL, chunk = 4096, changes;
static uint32_t line_at, frame_at;	// when the last line and the last frame went down the cable
static uint32_t clock_s = 851774400u;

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
	CHECK(V.nav.time == 851773800u && V.nav.kmh == 4 && V.nav.course == 62 && V.nav.hdop10 == 9 && V.nav.age_ms == 400);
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
	for (int i = 0; i < 80; i++) {
		char t[40];
		snprintf(t, sizeof(t), "Flood %d", i);
		fake_msg_in("ZL6MNO", t);
		run(1200);
	}
	run(5000);
	n = dm32_msgs(M, DM_MSGS_MAX);
	CHECK(n == DM_MSGS_MAX && !strcmp(M[0].text, "Flood 79") && !strcmp(M[DM_MSGS_MAX - 1].text, "Flood 16"));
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

static void test_navsim(const char *path)
{
	int to[2], from[2];
	if (pipe(to) || pipe(from)) {
		bad++;
		return;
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
	close(sim_in);
	close(sim_out);
	kill(sim_pid, SIGTERM);
	waitpid(sim_pid, NULL, 0);
}

int main(int argc, char **argv)
{
	test_link();
	test_find();
	test_lists();
	test_msgs();
	test_aprs();
	test_bad_cable();
	if (argc > 1)
		test_navsim(argv[1]);
	else
		printf("dm32: Tropo's own navSim wasn't given: not run against it\n");
	printf("dm32: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
