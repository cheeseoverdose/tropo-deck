// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// What waits while the radio can't send (main/aprs_svc.c): messages and position beacons, with it turned off and in CW
// mode; a message that was still on its way when it was switched off; where the stations heard have been; and all of it
// on a clock that has gone on for weeks (hw_ms turns over after 49.7 days).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "app.h"
#include "cw.h"
#include "aprs/ax25.h"

extern uint32_t sim_ms;
extern const char *sim_sd;
void sim_gps(const char *line);
bool tnb_glue_init(void);
void ui_dirty_from_task(void) {}

static int checks, fails;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static int seconds;
static void nmea(const char *body)
{
	unsigned cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	char line[128];
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, cs);
	sim_gps(line);
}
static void second(void)		// the radio goes on for one, with a fix
{
	char b[120];
	const int t = seconds++, hh = (1 + t / 3600) % 24, mm = t / 60 % 60, ss = t % 60;
	sim_ms += 1000;
	snprintf(b, sizeof(b), "GNGGA,%02d%02d%02d.00,3740.2000,S,17509.0000,E,1,09,0.9,30.0,M,0.0,M,,", hh, mm, ss);
	nmea(b);
	snprintf(b, sizeof(b), "GNRMC,%02d%02d%02d.00,A,3740.2000,S,17509.0000,E,0.1,62.0,301226,,,A", hh, mm, ss);
	nmea(b);
	gps_poll();
	navigate_poll(hw_ms());
	aprs_poll();
}
static void run(int s)
{
	while (s-- > 0)
		second();
}

static void heard(const char *from, const char *info)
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
	const size_t n = ax25_encode(&f, buf, sizeof(buf));
	aprs_on_deliver(from, TL_CALL_ALL, TL_PT_AX25, buf, (uint32_t)n, TL_L_SHARED, -90);
}

static int places;
static bool place(const nav_aprs_pt_t *p, void *ctx) { (void)p; (void)ctx; places++; return true; }

static bool goes(void)			// the link hands the radio something to send
{
	tl_tx_t *tx;
	for (int i = 0; i < 300; i++, sim_ms += 100)
		if (tl_link_poll(&LINK, sim_ms, &tx))
			return true;
	return false;
}

static void link_anew(void)		// with nothing in its queue
{
	tl_link_free(&LINK);
	radio_start();
}

static void waits(bool cw)		// the radio off, or in CW mode, for twenty minutes
{
	link_anew();
	msg_delete_all();
	if (cw)
		cw_mode(true, hw_ms());
	else
		S.radio_on = false;
	CHECK(aprs_waits() && !strcmp(aprs_waits(), cw ? "In CW mode" : "The radio is off"));
	CHECK(msg_send("ZL1TST-5", "Home by six"));
	run(1200);
	CHECK(tl_link_queued(&LINK) == 0);
	CHECK(msg_count() == 1 && msg_at(0)->tries == 0 && !(msg_at(0)->flags & (MSG_SENT | MSG_FAILED)) && msg_at(0)->next_ms);
	if (cw)
		cw_mode(false, hw_ms());
	else
		S.radio_on = true;
	CHECK(!aprs_waits());
	run(1);				// the message goes, once, and one position, of now
	CHECK(tl_link_queued(&LINK) == 2 && msg_at(0)->tries == 1);
	CHECK(goes());
	link_anew();
	run(60);
	CHECK(msg_at(0)->tries >= 2 && tl_link_queued(&LINK) >= 1);	// nobody answers: its next try, at its own time
}

static bool is_all(int i, const char *peer, const char *text)
{
	const msg_t *m = msg_at(i);
	return m && (m->flags & (MSG_IN | MSG_ALL)) == (MSG_IN | MSG_ALL) && !strcmp(m->peer, peer) && !strcmp(m->text, text);
}

static void everyone(void)		// a message to everyone: ours three times and nobody answers it; theirs once in the list
{
	link_anew();
	msg_delete_all();
	S.beacon_min = 0;
	CHECK(msg_to_all("all") && msg_to_all("QST") && msg_to_all("CQ") && !msg_to_all("ZL1ALL") && !msg_to_all(""));
	CHECK(msg_send("qst", "Tea at four"));
	const msg_t *m = msg_at(0);
	CHECK(msg_count() == 1 && !strcmp(m->peer, "ALL") && m->flags & MSG_ALL && !m->msgno[0] && m->tries == 1 && m->next_ms);
	run(19);
	CHECK(m->tries == 1);
	run(2);
	CHECK(m->tries == 2);
	run(38);
	CHECK(m->tries == 2 && m->next_ms);
	run(3);
	CHECK(m->tries == 3 && !m->next_ms && !(m->flags & (MSG_ACKED | MSG_FAILED)));
	run(600);
	CHECK(m->tries == 3 && tl_link_queued(&LINK) == 3);
	// with a number between two others: those go on with theirs
	const bool gone = msg_send("ZL1TST-5", "one") && msg_send("CQ", "all of you") && msg_send("ZL1TST-5", "two");
	CHECK(gone && msg_count() == 4 && atoi(msg_at(0)->msgno) == atoi(msg_at(2)->msgno) + 1 && !msg_at(1)->msgno[0]);
	// it was still to go when the radio was switched off: it isn't sent any more, as any other
	link_anew();
	msg_delete_all();
	// what comes: from the same station the same words are the same message, for ten minutes
	heard("ZL2XYZ-9", ":ALL      :The gate is open");
	CHECK(msg_count() == 1 && is_all(0, "ZL2XYZ-9", "The gate is open") && msg_unread() == 1);
	run(20);
	heard("ZL2XYZ-9", ":ALL      :The gate is open");
	run(40);
	heard("ZL2XYZ-9", ":ALL      :The gate is open{7");	// (somebody's radio numbers it: that isn't answered)
	CHECK(msg_count() == 1 && tl_link_queued(&LINK) == 0);
	heard("ZL3BOB-7", ":ALL      :The gate is open");
	heard("ZL2XYZ-9", ":QST      :And shut again");
	heard("ZL2XYZ-9", ":CQ       :Anyone at the hut?");
	heard("ZL2XYZ-9", ":BLN1     :Net at eight tonight");
	CHECK(msg_count() == 5 && is_all(3, "ZL3BOB-7", "The gate is open") && is_all(2, "ZL2XYZ-9", "And shut again") && is_all(1, "ZL2XYZ-9", "Anyone at the hut?") &&
	      is_all(0, "ZL2XYZ-9", "Net at eight tonight"));
	heard("ZL2XYZ-9", ":ZL3BOB-7 :Not for us");
	heard("ZL2XYZ-9", ":ALL      :ack5");
	CHECK(msg_count() == 5);
	run(700);
	heard("ZL2XYZ-9", ":ALL      :The gate is open");
	CHECK(msg_count() == 6);
	// a text over the link to everyone, from a computer behind a radio
	aprs_on_deliver("ZL2XYZ-7", TL_CALL_ALL, TL_PT_TEXT, (const uint8_t *)"Hello all", 9, TL_L_SHARED, -90);
	aprs_on_deliver("ZL2XYZ-7", "ZL0TST-7", TL_PT_TEXT, (const uint8_t *)"Hello you", 9, TL_L_SHARED, -90);
	CHECK(msg_count() == 8 && is_all(1, "ZL2XYZ-7", "Hello all") && msg_at(1)->flags & MSG_NOTE && !(msg_at(0)->flags & MSG_ALL));
	// they are a conversation of their own
	heard("ZL2XYZ-9", ":ZL0TST-7 :Only for you{3");
	CHECK(msg_count() == 9 && msg_in_thread(msg_at(0), "ZL2XYZ-9") && !msg_in_thread(msg_at(0), MSG_EVERYONE) && msg_in_thread(msg_at(2), MSG_EVERYONE) &&
	      !msg_in_thread(msg_at(2), "ZL2XYZ-7") && msg_unread() == 9);
	msg_mark_read("ZL2XYZ-9");
	CHECK(msg_unread() == 8);
	msg_mark_read(MSG_EVERYONE);
	CHECK(msg_unread() == 1 && !(msg_at(1)->flags & MSG_READ));
	// all of it is there again after a restart
	run(1);
	aprs_start();
	CHECK(msg_count() == 9 && is_all(2, "ZL2XYZ-7", "Hello all"));
	msg_delete_all();
}

int main(void)
{
	tnb_glue_init();		// (once, as in a radio)
	static const uint32_t starts[] = { 1000, 0x7F900000u, 0xC0000000u, 0xFFFF0000u };	// a new radio; 24.7, 37.3 and 49.7 days of it
	for (unsigned k = 0; k < sizeof(starts) / sizeof(starts[0]); k++) {
		char root[] = "/tmp/tropo-waits-XXXXXX";
		CHECK(mkdtemp(root) != NULL);
		sim_sd = root;
		sim_ms = starts[k];
		seconds = 0;
		settings_load();
		snprintf(S.call, sizeof(S.call), "ZL0TST");
		S.ssid = 7;
		S.radio_on = true;
		S.beacon_min = 2;
		app_navigate_init();
		gps_start();
		aprs_start();
		cw_start();
		link_anew();
		run(90);
		nav_view_t v;
		navigate_view(&v);
		CHECK(v.fix);
		everyone();
		S.beacon_min = 2;
		waits(false);
		waits(true);
		// one that was still on its way when the radio was switched off: not delivered, and not tried again
		link_anew();
		CHECK(!(msg_at(0)->flags & MSG_FAILED));
		aprs_start();
		CHECK(msg_count() == 1 && msg_at(0)->flags & MSG_FAILED && !msg_at(0)->next_ms);
		S.beacon_min = 0;
		run(600);
		CHECK(tl_link_queued(&LINK) == 0);
		// where a station has been, for the map
		places = 0;
		heard("ZL1TST-5", "=3740.40S/17509.20E[");
		run(300);
		heard("ZL1TST-5", "=3740.90S/17509.90E[");
		run(300);
		heard("ZL1TST-5", "=3741.50S/17510.60E[");
		run(2);
		navigate_aprs_each(hw_ms(), NAV_APRS_SHOW_S, place, NULL);
		CHECK(places >= 2);
	}
	printf("what waits for the radio: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
