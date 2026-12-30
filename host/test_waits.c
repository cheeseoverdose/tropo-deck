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
