// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// p4_sim_main.c's walk goes to each screen; this presses what it leaves out there, so that each button and each row of the P4's
// screens has been used once and has done what it says. Which they were was found by counting the lines that run in all the tests.
#ifndef P4_REST_H
#define P4_REST_H

static void rows(int row) { press(O_SHEET, row); run(200); }		// a menu's row
static void last_row(void)
{
	int x, y, last = 0;
	while (ui_find(O_SHEET, last + 1, &x, &y))
		last++;
	rows(last);
}
static void sure(void)
{
	CHECK(ui_sheet_up());
	press(O_YES, -1);
	run(200);
}
static void write_in(const char *was, const char *t)		// an editor's field, with that in it: this in its place
{
	for (size_t i = 0; i < strlen(was); i++)
		type("\b");
	type(t);
	press_key_done();
	run(200);
}
static void number_in(const char *t)				// the page for a number
{
	for (; *t; t++)
		*t == '.' ? press(2, -1) : *t == '-' ? press(3, -1) : press(1, *t - '0');
	press(7, -1);
	run(200);
}
static bool said(const char *t) { return strstr(ui_toast_text(), t) != NULL; }

#define TH_WRITE_ 1				// (dmscr.c's)

// ---- Tropo complete: the radio's, the GPS's and the P4's own ----------------------------------------------------------------------------
static void rest_radio(void)
{
	int x, y;
	bool gps;
	char loc[8];
	home();
	// CW: its tone, how loud, its power, what counts as a carrier, and its frequency
	const uint16_t tone = P4.tone_hz;
	const uint8_t vol = P4.tone_vol;
	const uint32_t hz = CW.hz;
	const int8_t dbm = CW.power_dbm;
	press(7, T_CW);
	run(300);
	press(4, -1);
	rows(2);
	number_in("650");
	press(4, -1);
	rows(3);
	number_in("4");
	CHECK(P4.tone_hz == 650 && P4.tone_vol == 4);
	press(4, -1);
	rows(0);
	number_in("10");
	press(4, -1);
	rows(1);
	number_in("12");
	CHECK(CW.power_dbm == 10 && CW.over_db == 12);
	press(2, -1);
	run(200);
	number_in("432.25");
	CHECK(CW.hz == 432250000u && cw_on());
	press(4, -1);
	rows(1);
	number_in("30");			// more than there is: said, and it stays to be put right
	CHECK(said("It goes from 4 to 20") && CW.over_db == 12);
	P4.tone_hz = tone;
	P4.tone_vol = vol;
	CW.hz = hz;
	CW.power_dbm = dbm;
	cw_save();
	home();
	run(200);
	CHECK(!cw_on());
	// WSPR: how often, one by hand and not after all, and the locator without a GPS
	press(7, T_WSPR);
	run(200);
	press(1 + WSPR_ROW_BEACON, -1);
	rows(1);
	CHECK(W.every_min == wspr_every[1]);
	press(1 + WSPR_ROW_BEACON, -1);
	rows(0);
	CHECK(W.every_min == 0);
	press(1 + WSPR_ROW_ONCE, -1);
	run(200);
	CHECK(WS.once && said("next even minute"));
	press(1 + WSPR_ROW_ONCE, -1);
	run(200);
	CHECK(!WS.once && said("Stopped"));
	reach(1 + WSPR_ROW_LOC, -1);
	run(200);
	write_in(W.loc, "RF72MQ");
	CHECK(!strcasecmp(W.loc, "RF72mq") && wspr_loc_now(loc, &gps));
	reach(1 + WSPR_ROW_LOC, -1);
	run(200);
	write_in("RF72MQ", "ZZ99");		// there is no such square
	CHECK(!strcasecmp(W.loc, "RF72mq"));
	reach(1 + WSPR_ROW_LOC, -1);
	run(200);
	write_in("RF72MQ", "");
	CHECK(!W.loc[0]);
	home();
	// voice: a memo answered, one deleted, all of them; the settings, and the microphone's test with its gain
	press(7, T_VOICE);
	run(200);
	press(3, -1);
	run(300);
	voice_memo_t mm[8];
	const int memos = voice_list(mm, 8);
	CHECK(memos >= 2 && ui_find(1, 0, &x, &y));
	hold(x, y, 650);
	run(200);
	rows(1);
	CHECK(!strcmp(ui_top()->title, "Voice"));
	press(3, -1);
	run(300);
	CHECK(ui_find(1, 0, &x, &y));
	hold(x, y, 650);
	run(200);
	rows(2);
	CHECK(voice_list(mm, 8) == memos - 1);
	press(UI_ACT0, -1);
	run(200);
	sure();
	CHECK(voice_list(mm, 8) == 0 && said("deleted"));
	press(O_BACK, -1);
	run(200);
	const voice_cfg_t was = VOICE;
	run(3000);				// (sideways what was said lies over the next button)
	reach(5, -1);
	run(200);
	reach(3, -1);
	run(200);
	rows(2);
	CHECK(VOICE.quality == 2);
	CHECK(reach_to(4, -1, &x, &y));
	drag(x - 200, y, x + 200, y, 200);
	CHECK(VOICE.volume == VOICE_VOL_MAX);
	reach(6, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Microphone test") && reach_to(5, -1, &x, &y));
	drag(x + 200, y, x - 220, y, 200);
	CHECK(VOICE.gain == 0);
	for (int i = 0; i < 20; i++) {		// (the test goes on with it)
		voice_step();
		run(12);
	}
	voice_status_t st;
	voice_status(&st);
	CHECK(st.state == VS_TEST);
	VOICE = was;
	voice_save();
	home();
	for (int i = 0; i < 10; i++)
		voice_step();
	// slow scan TV: its frequency and power
	press(7, T_PHOTOS);
	run(400);
	press(1, 0);
	run(400);
	press(2, -1);
	run(400);
	CHECK(!strcmp(ui_top()->title, "Slow scan TV"));
	press(2, -1);
	run(200);
	number_in("432.225");
	press(3, -1);
	run(200);
	number_in("10");
	run(1500);
	const int jobs = sim_tv_jobs;
	press(4, -1);
	run(300);
	CHECK(sim_tv_jobs == jobs + 1 && sim_tv_job.dial_hz == 432225000u && sim_tv_job.power_dbm == 10);
	home();
}

static void rest_kestrel(void)
{
	kes_dev_t d;
	home();
	press(7, T_KES);
	run(200);
	CHECK(!strcmp(ui_top()->title, "Kestrel"));
	press(2, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Find a Kestrel"));
	const uint8_t at[6] = { 0xC0, 1, 2, 3, 4, 5 };
	bl_adv_t adv = { .nsvc = 0 };
	snprintf(adv.name, sizeof(adv.name), "D3 - 1234567");
	kesc_heard(at, 1, -60, &adv);
	run(1500);
	shot("97_kestrel_found");
	press(5, 0);
	run(300);
	kestrel_dev(&d);
	CHECK(!strcmp(ui_top()->title, "Kestrel") && d.known && strstr(d.name, "1234567") && said("Taken: D3"));
	reach(4, -1);
	run(200);
	sure();
	kestrel_dev(&d);
	CHECK(!d.known && said("Forgotten"));
	kestrel_set_on(false);
	home();
}

static void rest_stations(void)
{
	home();
	// a message to somebody who isn't in the list
	press(O_TAB, TAB_MSG);
	run(200);
	press(UI_ACT0, -1);
	run(200);
	last_row();
	type("ZL9XYZ-3");
	press_key_done();
	run(300);
	CHECK(strstr(ui_top()->title, "ZL9XYZ-3"));
	home();
	press(O_TAB, TAB_MSG);
	run(200);
	press(UI_ACT0, -1);
	run(200);
	last_row();
	type("123");
	press_key_done();
	run(300);
	CHECK(said("isn't a callsign"));
	home();
	// whose weather is taken from APRS
	press(7, T_WX);
	run(200);
	for (int i = 0; i < 3; i++) {
		static const uint8_t is[3] = { 1, 2, 0 };
		press(2, -1);
		rows(i);
		CHECK(S.aprs_wx == is[i]);
	}
	press(2, -1);
	rows(0);
	home();
}

extern char sim_net_hides[33];			// (p4_host.c)
static void rest_settings(void)
{
	const uint8_t beacon = S.beacon_min, turns = P4.turns;
	const uint16_t mah = P4.bat_mah;
	char text[sizeof(S.beacon_text)];
	memcpy(text, S.beacon_text, sizeof(text));
	home();
	press(7, T_RADIO);
	run(200);
	reach(9, -1);
	rows(2);
	CHECK(S.beacon_min == 5);
	reach(9, -1);
	rows(0);
	CHECK(S.beacon_min == 0);
	reach(10, -1);
	run(200);
	write_in(S.beacon_text, "At the hut");
	CHECK(!strcmp(S.beacon_text, "At the hut"));
	S.beacon_min = beacon;
	memcpy(S.beacon_text, text, sizeof(text));
	home();
	press(7, T_SET);
	run(200);
	reach(13, -1);
	rows(0);
	CHECK(P4.turns == 0);
	reach(13, -1);
	rows(2);
	CHECK(P4.turns == 2);
	P4.turns = turns;
	CHECK(msg_count() > 0);
	reach(10, -1);
	run(200);
	sure();
	CHECK(msg_count() == 0 && said("Messages deleted"));
	home();
	press(7, T_BAT);
	run(200);
	reach(4, -1);
	run(200);
	number_in("3000");
	CHECK(P4.bat_mah == 3000);
	P4.bat_mah = mah;
	settings_save();
	p4_save();
	home();
	// a network that hides its name
	net_view_t v;
	net_view(&v);
	const int mode = v.mode, around = sim_nnets;
	char was_pw[65];
	memcpy(was_pw, sim_net_pw, sizeof(was_pw));
	snprintf(sim_net_hides, sizeof(sim_net_hides), "cellar");
	snprintf(sim_net_pw, sizeof(sim_net_pw), "under stairs");
	scr_wifi_open();
	run(200);
	press(2, -1);
	run(3000);
	const int joins = sim_joins;
	reach(7, -1);
	run(200);
	type("cellar");
	press_key_done();
	run(300);
	type("12345");
	press_key_done();
	run(200);
	CHECK(said("eight letters") && sim_joins == joins);
	run(3000);				// (what is said there is over that row)
	reach(7, -1);
	run(200);
	type("cellar");
	press_key_done();
	run(300);
	type("under stairs");
	press_key_done();
	run(1500);
	run(3000);
	net_view(&v);
	CHECK(sim_joins > joins && !strcmp(v.ssid, "cellar") && net_up());
	// not by itself, when it isn't to
	reach(8, -1);
	run(200);
	CHECK(!net_by_itself());
	net_mode(NET_OFF);
	run(2000);
	const int before = sim_joins;
	net_mode(NET_WIFI);
	run(20000);
	CHECK(sim_joins == before && !net_up());
	reach(8, -1);
	for (int i = 0; i < 60 && !net_up(); i++)
		run(1000);
	net_view(&v);
	CHECK(net_by_itself() && sim_joins > before && net_up() && !strcmp(v.ssid, "cellar"));
	// one that is among those around comes first
	net_mode(NET_OFF);
	run(2000);
	memcpy(sim_net_pw, was_pw, sizeof(was_pw));
	net_mode(NET_WIFI);
	run(8000);
	net_view(&v);
	CHECK(net_up() == (around > 0) && (!around || strcmp(v.ssid, "cellar")));
	net_forget("cellar");
	sim_net_hides[0] = 0;
	net_mode(mode);
	run(1500);
	home();
}

int map_dots(int *legs);			// (map.c)
static void rest_nav(void)
{
	nav_view_t v;
	int x, y, legs = 0;
	home();
	for (int i = 0; i < 12; i++) {		// (a fix, and a track)
		fix(-39.2000 - i * 0.0004, 175.5600, 180, 1385, 14);
		run(1000);
	}
	// a station on its way: where it has been is on the map as well as where it is
	ui_tab(TAB_MAP);
	run(400);
	const int dots = map_dots(&legs);
	for (int i = 0; i < 4; i++) {
		char t[80];
		snprintf(t, sizeof(t), "!3912.%02dS/17533.%02dE>Going up", 33 - i * 3, 52 + i * 4);
		heard("ZL2TDK-9", t, -90, TL_L_SHARED);
		navigate_poll(hw_ms());
		run(1200);
	}
	CHECK(map_dots(&legs) == dots + 4 && !legs);
	shot("38_map_been");
	// ... and so is the course that is followed
	press(O_TAB, TAB_NAV);
	run(200);
	reach(4, -1);
	run(200);
	press(2, 0);
	rows(0);
	navigate_poll(hw_ms());
	run(200);
	ui_tab(TAB_MAP);
	run(400);
	(void)map_dots(&legs);
	CHECK(legs == 3);
	shot("38_map_course");
	press(O_TAB, TAB_NAV);
	run(200);
	ui_scroll_to(0);
	press(2, -1);
	navigate_poll(hw_ms());
	run(200);
	navigate_view(&v);
	CHECK(v.target.kind == NAV_TARGET_NONE);
	reach(5, -1);				// a waypoint here
	navigate_poll(hw_ms());
	run(300);
	navigate_view(&v);
	const int n = v.wpt_count;
	CHECK(said("marked"));
	reach(3, -1);
	run(300);
	press(UI_ACT0, -1);			// looked for by a part of its name
	run(200);
	type("ZZZZ");
	press_key_done();
	run(300);
	CHECK(!ui_find(1, 0, &x, &y));
	press(2, -1);
	run(300);
	CHECK(ui_find(1, 0, &x, &y));
	press(1, 0);
	run(300);
	reach(4, -1);
	run(200);
	sure();
	navigate_poll(hw_ms());
	run(300);
	navigate_view(&v);
	CHECK(v.wpt_count == n - 1 && !strcmp(ui_top()->title, "Waypoints"));
	press(O_BACK, -1);
	run(200);
	reach(13, -1);				// the variation, as the map's margin has it
	rows(1);
	number_in("-7");
	navigate_poll(hw_ms());
	navigate_view(&v);
	CHECK(v.set.variation == -7);		// (the sign before the figure; and after it)
	reach(13, -1);
	rows(1);
	number_in("5-");
	navigate_poll(hw_ms());
	navigate_view(&v);
	CHECK(v.set.variation == -5);
	reach(13, -1);
	rows(0);
	navigate_poll(hw_ms());
	navigate_view(&v);
	CHECK(v.set.variation > 15 && v.set.variation < 27);
	reach(11, -1);
	run(200);
	number_in("50");
	navigate_poll(hw_ms());
	navigate_view(&v);
	CHECK(v.set.log_m == 50);
	nav_point_t p;
	CHECK(navigate_track_oldest(&p));
	reach(10, -1);
	run(200);
	sure();
	navigate_poll(hw_ms());
	run(100);
	CHECK((!navigate_track_oldest(&p) || p.time + 3u > app_time()) && said("Track cleared"));	// (where you are now may be on it again)
	home();
}

// ---- The DM-32's app, with all that the walk left in it (test_again: nothing after this looks for that) -----------------------------------
static void more_page(int id, int arg, const char *title)
{
	while (ui_depth() > 1 && ui_top() != &scr_map) {
		press(O_BACK, -1);
		run(200);
	}
	press(O_TAB, 4);
	run(200);
	reach(id, arg);
	run(600);
	CHECK(!strcmp(ui_top()->title, title));
}
static void rest_codeplug(void)
{
	int x, y;
	cp_chan_t c;
	cp_contact_t p;
	cp_list_t l;
	static cp_zone_t z;
	cb_t b;
	more_page(11, -1, "Codeplug");
	for (int i = 0; i < 100 && !cps_now()->live; i++)
		run(100);
	run(500);
	CHECK(cps_now()->live && !cps_now()->d.all && cps_now()->r.channels == 9);
	const int zones_n = cps_now()->r.zones, people_n = cps_now()->r.contacts, lists_n = cps_now()->r.lists;
	// the radio's DMR ID
	press(1, -1);
	run(200);
	press(2, -1);
	run(200);
	number_in("5300777");
	CHECK(cps_now()->r.id == 5300777u && cps_now()->d.radio);
	press(O_BACK, -1);
	run(200);
	// a channel that sends on another frequency, and one that goes
	press(2, -1);
	run(200);
	press(1, 1);
	run(200);
	press(3, -1);
	rows(5);
	number_in("147.1");
	CHECK(cp_chan(cps_img(), 1, &c) && c.tx == 147100000 && c.rx != c.tx);
	press(O_BACK, -1);
	run(200);
	reach(1, 2);
	run(200);
	reach(19, -1);
	run(200);
	sure();
	CHECK(!strcmp(ui_top()->title, "Channels") && cps_now()->r.channels == 8 && !cp_chan(cps_img(), 2, &c));
	press(O_BACK, -1);
	run(200);
	// a zone's name, and one that goes
	press(3, -1);
	run(200);
	press(1, 0);
	run(200);
	press(1, -1);
	run(200);
	type(" 2");
	press_key_done();
	run(200);
	CHECK(cp_zone(cps_img(), 0, &z) && strlen(z.name) > 2 && !strcmp(z.name + strlen(z.name) - 2, " 2"));
	reach(5, -1);
	run(200);
	sure();
	CHECK(!strcmp(ui_top()->title, "Zones") && cps_now()->r.zones == zones_n - 1);
	press(O_BACK, -1);
	run(200);
	// what a contact is, on which slot; and one that goes
	press(4, -1);
	run(200);
	press(1, 1);
	run(200);
	press(2, -1);
	rows(CPC_PRIVATE);
	press(4, -1);
	rows(2);
	CHECK(cp_contact(cps_img(), 1, &p) && p.type == CPC_PRIVATE && p.ts == 2);
	reach(5, -1);
	run(200);
	sure();
	CHECK(!strcmp(ui_top()->title, "Contacts") && cps_now()->r.contacts == people_n - 1);
	press(O_BACK, -1);
	run(200);
	// an RX group's name; and it goes
	press(5, -1);
	run(200);
	press(1, 1);
	run(200);
	press(1, -1);
	run(200);
	type("s");
	press_key_done();
	run(200);
	CHECK(cp_list(cps_img(), 1, &l) && l.name[strlen(l.name) - 1] == 's');
	reach(4, -1);
	run(200);
	sure();
	CHECK(!strcmp(ui_top()->title, "RX groups") && cps_now()->r.lists == lists_n - 1);
	press(O_BACK, -1);
	run(200);
	// none of that was wanted
	press(8, -1);
	run(200);
	sure();
	CHECK(!cps_now()->d.all && cps_now()->r.channels == 9);
	// a backup that goes
	const int kept = cb_count();
	ui_scroll_to(9999);
	run(200);
	press(6, -1);
	run(300);
	CHECK(cb_at(kept - 1, &b));
	reach(1, (int)b.id);
	run(300);
	reach(4, -1);
	run(200);
	sure();
	run(500);
	CHECK(cb_count() == kept - 1 && !strcmp(ui_top()->title, "Backups") && !ui_find(1, (int)b.id, &x, &y));
}

static void rest_packet(void)
{
	int x, y, n;
	const uint32_t rx = FK.rx_hz, tx = FK.tx_hz;
	FK.rx_hz = FK.tx_hz = 144650000;
	more_page(7, -1, "Packet radio");
	press(1, 0);
	run(3500);
	CHECK(FK.pkt_on);
	// a weather station's page, and one that is heard by itself: written to, and called
	press(3, -1);
	run(300);
	on_channel("ZL0WXR", "APRS", "ZL2DIG-3*", "!3912.40S/17533.10E_220/004g010t065h55b10132");
	run(1500);
	reach(1, 0);
	run(300);
	shot("q6_again_weather_station");
	press(O_BACK, -1);
	run(300);
	on_channel("ZL2BBS-1", "CQ", "", "Evening all");
	run(2500);
	reach(1, 0);
	run(300);
	press(1, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "ZL2BBS-1") && ui_find(TH_WRITE_, -1, &x, &y));
	press(O_BACK, -1);
	run(300);
	const uint32_t sent = FK.pkt_sent;
	press(2, -1);
	run(4000);
	CHECK(!strcmp(ui_top()->title, "Terminal") && FK.pkt_sent > sent);
	press(2, -1);				// stopped; and called again, as it was the last
	run(9000);
	press(2, -1);
	run(300);
	CHECK(ui_sheet_up());
	shot("q6_again_called_before");
	const uint32_t again = FK.pkt_sent;
	rows(0);
	run(4000);
	CHECK(FK.pkt_sent > again);
	press(2, -1);
	run(9000);
	// what the terminal has is cleared
	press(UI_ACT0, -1);
	rows(2);
	sure();
	press(UI_ACT0, -1);
	run(200);
	CHECK(ui_find(O_SHEET, 0, &x, &y) && !ui_find(O_SHEET, 2, &x, &y));	// (there is nothing to clear now)
	ui_sheet_close();
	run(300);
	press(O_BACK, -1);
	run(300);
	if (strcmp(ui_top()->title, "Stations heard")) {	// (the station's own page is between them)
		press(O_BACK, -1);
		run(300);
	}
	CHECK(!strcmp(ui_top()->title, "Stations heard") && dm_heard_count(&n) >= 2);
	reach(2, -1);
	run(200);
	sure();
	CHECK(dm_heard_count(&n) == 0);
	press(O_BACK, -1);
	run(300);
	// a beacon every ten minutes, and what it says
	reach(6, -1);
	run(300);
	reach(6, -1);
	rows(1);
	CHECK(said("something to say"));
	run(3000);
	reach(5, -1);
	run(200);
	write_in("", "Hut mailbox");
	const uint32_t quiet = FK.pkt_sent;
	run(620000);
	CHECK(FK.pkt_sent > quiet);
	reach(6, -1);
	rows(0);
	press(O_BACK, -1);
	run(300);
	// a message in the mailbox goes
	press(5, -1);
	run(300);
	n = 0;
	for (int i = 0; i < 40; i++)
		n += ui_find(1, i, &x, &y);
	int which = 0;
	while (which < 40 && !ui_find(1, which, &x, &y))
		which++;
	press(1, which);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Message"));
	reach(4, -1);
	run(200);
	sure();
	CHECK(!strcmp(ui_top()->title, "Mailbox") && !ui_find(1, which, &x, &y) && n > 0);
	press(O_BACK, -1);
	run(300);
	ui_scroll_to(0);
	press(1, 0);
	run(1000);
	CHECK(!FK.pkt_on);
	// a memo's sound
	more_page(8, -1, "Voice memos");
	press(2, -1);
	run(200);
	shot("q6_again_memo_sound");
	rows(1);
	uint8_t kept[64] = { 0 };
	CHECK(hw_kv_get("dmmemo", kept, sizeof(kept)) || !ui_sheet_up());
	press(2, -1);
	rows(0);
	FK.rx_hz = rx;
	FK.tx_hz = tx;
}

static void rest_data(void)
{
	int x, y;
	dm_lk_t lk;
	// ---- the 70 cm link: to whom, and on which channel ----
	more_page(9, 1, "70 cm link");
	press(1, 0);
	run(3000);
	CHECK(FD.lk_on);
	reach(3, -1);
	run(200);
	last_row();
	type("ZL9XYZ-3");
	press_key_done();
	run(300);
	shot("q7_again_link_to");
	reach(3, -1);
	run(200);
	last_row();
	type("12");
	press_key_done();
	run(200);
	CHECK(said("isn't a callsign"));
	run(3000);
	reach(6, -1);
	rows(3);
	type("433.1");
	press_key_done();
	run(2500);
	dm32_lk(&lk);
	CHECK(lk.hz == 433100000u);
	reach(6, -1);
	rows(3);
	type("450");
	press_key_done();
	run(200);
	CHECK(said("430 to 440"));
	run(3000);
	reach(6, -1);
	rows(0);
	run(2500);
	dm32_lk(&lk);
	CHECK(lk.hz == 432650000u);
	for (int way = 1; way >= 0; way--) {
		if (!way)
			more_page(9, 0, "DMR data");
		// one of what went or came is deleted, and then all of it
		press(2, -1);
		run(1200);
		int id = -1, had = 0;
		for (int i = 1; i < 400; i++)
			if (ui_find(4, i, &x, &y)) {
				id = i;
				had++;
			}
		CHECK(had >= 1);
		press(4, id);
		run(200);
		last_row();
		sure();
		run(500);
		CHECK(!ui_find(4, id, &x, &y));
		press(UI_ACT0, -1);
		rows(1);
		if (ui_sheet_up())
			sure();
		run(500);
		CHECK(!ui_find(4, -1, &x, &y));
		shot(way ? "q7_again_link_cleared" : "q7_again_dmr_cleared");
		press(O_BACK, -1);
		run(300);
		if (way) {
			ui_scroll_to(0);
			press(1, 0);
			run(1000);
			CHECK(!FD.lk_on);
		}
	}
}

static void rest_mail(void)
{
	int unread = 0;
	mail_t m;
	photo_t ph;
	// the one that is being written is thrown away
	more_page(10, -1, "Mail");
	reach(5, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Write"));
	reach(9, -1);
	run(200);
	sure();
	CHECK(!mail_draft()->there && !strcmp(ui_top()->title, "Mail"));
	// one begun from a photo's page: in it, with the way to send it as; to somebody from the book, twice, and typed; and not as asked
	photo_look();
	run(1000);
	CHECK(photo_count() > 0);
	int k = 0;
	while (k < photo_count() - 1 && !(photo_get(k, &ph) && ph.ok && ph.i.w))
		k++;
	CHECK(photo_get(k, &ph) && ph.ok);
	dm_mail_with(&ph.id);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Write") && ui_sheet_up());
	rows(0);
	for (int i = 0; i < 200 && mail_draft_busy(); i++)
		run(100);
	run(300);
	CHECK(mail_draft()->natt == 1);
	reach(1, -1);
	run(200);
	CHECK(ui_sheet_up());
	shot("q8_again_mail_book");
	rows(0);
	CHECK(strchr(mail_draft()->to, '@'));
	const size_t one = strlen(mail_draft()->to);
	reach(1, -1);
	rows(1);
	CHECK(strlen(mail_draft()->to) > one && strchr(mail_draft()->to, ','));
	reach(1, -1);
	run(200);
	last_row();
	CHECK(!strcmp(ui_top()->title, "To"));
	press(O_BACK, -1);
	run(200);
	const bool approve = mail_draft()->approve;
	reach(7, -1);
	run(200);
	CHECK(mail_draft()->approve != approve);
	reach(4, 0);				// the photo is taken out again
	run(200);
	rows(1);
	CHECK(mail_draft()->natt == 0);
	reach(9, -1);
	run(200);
	sure();
	CHECK(!mail_draft()->there);
	// one that came is deleted
	const int in = mail_count(MB_IN, &unread);
	CHECK(mail_at(MB_IN, in - 1, &m));
	reach(3, (int)m.id);
	run(900);
	reach(5, -1);
	run(200);
	sure();
	CHECK(mail_count(MB_IN, &unread) == in - 1 && !strcmp(ui_top()->title, "Mail"));
	// the channel of the mail
	press(UI_ACT0, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Mail setup"));
	const uint32_t hz = mail_cfg()->hz;
	reach(4, -1);
	run(200);
	for (int i = 0; i < 10; i++)
		type("\b");
	type("145.1");
	press_key_done();
	run(200);
	CHECK(mail_cfg()->hz == 145100000u);
	reach(4, -1);
	run(200);
	for (int i = 0; i < 10; i++)
		type("\b");
	type("88");
	press_key_done();
	run(200);
	CHECK(said("2 m or a 70 cm") && mail_cfg()->hz == 145100000u);
	mail_cfg_t c = *mail_cfg();
	c.hz = hz;
	CHECK(!mail_cfg_set(&c));
	run(3000);
}

static void rest_dm32(void)
{
	fake_wpts(12);
	fake_courses(6);
	rest_codeplug();
	rest_packet();
	rest_data();
	rest_mail();
	// one of its courses: a point of it is one of the waypoints
	int x, y;
	while (ui_depth() > 1) {
		press(O_BACK, -1);
		run(200);
	}
	press(O_TAB, 3);
	run(1200);
	reach(4, -1);
	run(2500);
	CHECK(!strcmp(ui_top()->title, "Its courses"));
	press(1, 0);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Its courses") == 0 && ui_find(1, 0, &x, &y));
	press(1, 0);
	run(300);
	CHECK(ui_sheet_up());
	shot("q9_again_course_point");
	ui_sheet_close();
	run(300);
	while (ui_depth() > 1) {
		press(O_BACK, -1);
		run(200);
	}
	// what is said through it is stopped on the way
	more_page(5, -1, "Voice on FM");
	dm_say_t w;
	snprintf(FK.mode, sizeof(FK.mode), "fm");
	run(2500);
	say_into(1, 4200, "q9_again_say");
	for (int i = 0; i < 40; i++) {
		dm32_say(&w);
		if (dmx_going(w.tx))
			break;
		run(100);
	}
	CHECK(dmx_going(w.tx));
	press(2, -1);
	run(1500);
	dm32_say(&w);
	CHECK(w.tx == DMX_STOPPED);
	press(O_BACK, -1);
	run(300);
}

// ---- The DM-32's part of the P4 is there while something is in its socket (the other scenes have it always) -------------------------------
extern bool sim_usb_deaf;			// (p4_host.c)
extern int sim_try[SAVE_N];
static bool app_there(int app) { int x, y; return ui_find(1, app, &x, &y); }
static bool mail_way(void)			// a photo can go in an email: that is one more line under Send
{
	photo_t p;
	int x, y, n = 0;
	CHECK(photo_count() > 0 && photo_get(0, &p));
	const scr_t *const was = ui_top();
	scr_photo_open(&p.id);
	run(300);
	reach(1, -1);
	run(300);
	const bool sheet = ui_sheet_up();
	while (sheet && ui_find(O_SHEET, n, &x, &y))
		n++;
	if (sheet)
		ui_sheet_close();
	run(100);
	while (ui_top() != was) {
		press(O_BACK, -1);
		run(200);
	}
	return n > (chat_on() ? 2 : 1);
}
static void test_dm32_hides(void)
{
	const mail_cfg_t mail_was = *mail_cfg();
	mail_cfg_t field = mail_was;
	field.role = MLR_FIELD;
	ui_app(ui_app_complete());
	sim_usb = USB_NONE;
	run(500);
	CHECK(!sim_usb_on && !dm32_app_linked());
	P4.dm32_always = 0;
	// the start screen feels for something in the socket. Nothing is: there is nothing of the DM-32
	apps_open();
	run(300);
	CHECK(sim_usb_on && sim_try[SAVE_PORT] == 1);
	run(5500);				// (it was in when it was last looked at, in the scene before this)
	CHECK(!dm32_app_up() && !app_there(PK_DM32) && app_there(PK_RADIO) && app_there(PK_MAPS) && app_there(PK_ALL));
	CHECK(!dm32_app_cable() && !dm32_shows() && !radio_parked() && !sim_try[SAVE_PORT]);
	shot("o2_apps_no_dm32");
	run(8000);
	CHECK(sim_usb_on && !app_there(PK_DM32));
	// its cable goes in: there it is, with what it says; and what it protects is protected
	sim_usb = USB_SERIAL;
	run(3000);
	CHECK(app_there(PK_DM32) && dm32_app_cable() && dm32_app_ready() && radio_parked());
	shot("o3_apps_dm32_in");
	sim_usb = USB_NONE;			// (a loose plug: that isn't out)
	run(2000);
	CHECK(app_there(PK_DM32));
	sim_usb = USB_SERIAL;
	run(3000);
	CHECK(app_there(PK_DM32) && dm32_app_ready());
	// out while its app is up: that stays up, and is gone from the start screen
	const int starts = sim_usb_starts;
	press(1, PK_DM32);
	run(500);
	CHECK(ui_app_now() == &app_dm32 && dm32_app_up() && sim_usb_starts == starts);
	sim_usb = USB_NONE;
	run(6000);
	CHECK(ui_app_now() == &app_dm32);
	press(O_APPS, 0);
	run(200);
	CHECK(ui_app_now() == &app_picker && sim_usb_on && !app_there(PK_DM32));
	// something else in the socket: the app says what is the matter with it
	sim_usb = USB_OTHER;
	run(1500);
	CHECK(app_there(PK_DM32));
	shot("o4_apps_not_its_cable");
	// in another app the port is off, and the P4's radio its own again. That is said when the DM-32's app was up before
	sim_usb = USB_SERIAL;
	run(3000);
	press(1, PK_RADIO);
	run(200);
	CHECK(!sim_usb_on && !dm32_app_linked() && !radio_parked() && said("the P4's radio is on again") && !dm32_app_cable());
	run(3000);
	apps_open();				// (it was in when that was last looked at: it is there at once)
	run(30);
	CHECK(app_there(PK_DM32));
	run(3000);
	CHECK(app_there(PK_DM32) && radio_parked());
	press(1, PK_RADIO);
	run(200);
	CHECK(!sim_usb_on && !radio_parked() && !said("the P4's radio is on again"));
	sim_usb = USB_NONE;
	apps_open();
	run(1000);
	CHECK(app_there(PK_DM32));
	run(5000);
	CHECK(!app_there(PK_DM32));
	// the screen goes off: so does the port, but not with a cable in it, whose radio may send at any time
	sim_button = HW_BTN_PRESS;
	run(500);
	CHECK(ui_asleep() && !sim_usb_on);
	sim_button = HW_BTN_PRESS;
	run(500);
	CHECK(!ui_asleep() && sim_usb_on);
	sim_usb = USB_SERIAL;
	run(3000);
	sim_button = HW_BTN_PRESS;
	run(5000);
	CHECK(ui_asleep() && sim_usb_on && radio_parked());
	sim_button = HW_BTN_PRESS;
	run(500);
	CHECK(!ui_asleep() && app_there(PK_DM32));
	// a photo's way in an email, which goes by the DM-32: with its cable alone
	CHECK(!mail_cfg_set(&field) && mail_cfg()->role == MLR_FIELD);
	press(1, PK_MAPS);
	run(300);
	CHECK(mail_way());
	apps_open();
	run(300);
	sim_usb = USB_NONE;
	run(6000);
	press(1, PK_MAPS);
	run(300);
	CHECK(!mail_way());
	(void)mail_cfg_set(&mail_was);
	// the port doesn't come up: nobody can say what is in it, so the app is there
	sim_usb_deaf = true;
	apps_open();
	run(3000);
	CHECK(sim_usb_on && !app_there(PK_DM32));
	run(9000);
	CHECK(app_there(PK_DM32));
	press(1, PK_MAPS);
	run(300);
	sim_usb_deaf = false;
	run(4000);
	apps_open();
	run(8000);
	CHECK(!app_there(PK_DM32) && !sim_try[SAVE_PORT]);
	// it stopped the P4 before: it isn't run by itself any more, and the app is there. The Battery page has it, to be tried again
	press(1, PK_MAPS);
	run(300);
	sim_save_bad[SAVE_PORT] = true;
	apps_open();
	run(3000);
	CHECK(!sim_usb_on && app_there(PK_DM32));
	scr_battery_open();
	run(300);
	reach(5, SAVE_PORT);
	run(200);
	shot("o5_battery_port");
	sure();
	CHECK(!sim_save_bad[SAVE_PORT]);
	apps_open();
	run(3000);
	CHECK(sim_usb_on && !app_there(PK_DM32));
	// always, when that is wanted: as it was before, with the port off
	scr_settings_open();
	run(300);
	reach(18, -1);
	run(200);
	CHECK(P4.dm32_always);
	shot("o6_settings_dm32");
	apps_open();
	run(3000);
	CHECK(!sim_usb_on && app_there(PK_DM32) && sim_try[SAVE_PORT] == 0);
	ui_app(ui_app_complete());
	run(200);
}

// ---- The browser's settings, with the pages of the walk open (test_web) -----------------------------------------------------------------
static void rest_web(void)
{
	const uint8_t light = WEB.light, who = WEB.search;
	const bool stay = WEB.stay;
	web_menu(WM_SET);
	for (int i = 0; i < WEB_LIGHT_N; i++) {
		reach(4, -1);
		run(200);
		rows(i);
		CHECK(WEB.light == i);
	}
	WEB.light = light;
	reach(6, -1);
	run(200);
	rows(1);
	CHECK(WEB.search == 1);
	press(O_BACK, -1);
	run(400);
	web_go("huts near taupo");		// (words, no address: they are looked for there)
	CHECK(strstr(sim_web_last, "mojeek.com/search?q=huts"));
	WEB.search = who;
	webkeep_cfg_save();
	// what a site keeps here stays when it is wanted to, and goes when it isn't any more
	if (stay) {
		web_menu(WM_SET);
		reach(8, -1);
		run(200);
		press(O_BACK, -1);
		run(400);
	}
	CHECK(!WEB.stay && access("/tmp/web/cookies", F_OK) != 0);
	web_menu(WM_SET);
	reach(8, -1);
	run(200);
	CHECK(WEB.stay);
	press(O_BACK, -1);
	run(400);
	web_go("form.test");
	run(62000);
	CHECK(access("/tmp/web/cookies", F_OK) == 0);
	web_menu(WM_SET);
	reach(8, -1);
	run(200);
	CHECK(!WEB.stay && access("/tmp/web/cookies", F_OK) != 0);
	press(O_BACK, -1);
	run(400);
	// the history alone
	const int marks = webkeep_n(KEPT_MARKS);
	CHECK(webkeep_n(KEPT_PAST) > 0);
	web_bars();
	press(WB_MARKS, -1);
	run(300);
	reach(3, -1);
	run(200);
	sure();
	CHECK(webkeep_n(KEPT_PAST) == 0 && webkeep_n(KEPT_MARKS) == marks);
	press(O_BACK, -1);
	run(400);
	web_go("paper.test");
}

// ---- The sea floor in 3D: to its places and its wrecks (test_deep) ----------------------------------------------------------------------
static void rest_deep(void)
{
	const rl_cam_t from = *sea3d_where();
	press(1, -1);
	run(200);
	rows(1);				// Go to
	CHECK(ui_sheet_up());
	shot("cf_deep_places");
	rows(1);
	CHECK(deep_rests(9000) && !sea3d_follows());
	const rl_cam_t reef = *sea3d_where();
	press(1, -1);
	run(200);
	rows(1);
	rows(0);
	CHECK(deep_rests(9000));
	const rl_cam_t island = *sea3d_where();
	CHECK(hypotf(reef.x - island.x, reef.y - island.y) > 300);
	press(1, -1);
	run(200);
	rows(2);				// a wreck
	CHECK(ui_sheet_up());
	shot("cg_deep_wrecks");
	rows(0);
	CHECK(deep_rests(9000) && hypotf(sea3d_where()->x - 700, sea3d_where()->y + 1500) < 5);
	shot("ch_deep_wreck");
	// your track, off it and on it again
	for (int i = 0; i < 2; i++) {
		const int trail = s3_trail;
		press(1, -1);
		run(200);
		rows(6);
		CHECK(deep_rests(9000) && (i ? s3_trail >= trail : s3_trail <= trail));
	}
	// nearer and farther by its buttons; and to where you are, without a fix: it says that there is none
	sea3d_cam(&from);
	CHECK(deep_rests(9000));
	press(2, -1);				// (from here on the distance is that to the ground in the middle)
	CHECK(deep_rests(9000));
	const float dist = sea3d_where()->dist;
	press(2, -1);
	CHECK(deep_rests(9000) && fabsf(sea3d_where()->dist / dist - 0.55f) < 0.1f);
	const float near = sea3d_where()->dist;
	press(3, -1);
	CHECK(deep_rests(9000) && fabsf(sea3d_where()->dist / near - 1.8f) < 0.3f);
	const bool there_ = sky.there;
	sky.there = false;
	run(12000);
	press(4, -1);
	run(100);
	CHECK(said("Waiting for a GPS fix"));
	sky.there = there_;
	run(2500);
	sea3d_cam(&from);
	CHECK(deep_rests(9000));
}

// ---- The rest of the radio's page and of the battery's, the pointer, the trip, a place picked and let go of ---------------------------------
extern bool sim_cam_room;			// (p4_host.c)
static void rest_more(void)
{
	const int8_t dbm = S.power_dbm;
	const uint8_t calling = S.calling, top = S.top, saver = P4.saver;
	const uint16_t sleep_ = P4.sleep_s;
	nav_view_t v;
	int x, y;
	home();
	press(7, T_RADIO);
	run(200);
	reach(5, -1);
	rows(1);
	CHECK(S.power_dbm == 17);
	reach(5, -1);
	last_row();
	number_in("11");
	CHECK(S.power_dbm == 11);
	for (int i = 0; i < CALLING_N; i++) {
		reach(7, -1);
		run(200);
		rows(i);
		CHECK(S.calling == calling_levels[i]);
		run(3000);
	}
	for (int i = 0; i < 2; i++) {
		reach(8, -1);
		run(200);
		rows(i);
		CHECK(S.top == tl_ladder[TL_LADDER_FAST + i]);
		run(3000);
	}
	reach(13, -1);				// who has asked for which level
	run(200);
	CHECK(ui_sheet_up());
	shot("cl_radio_levels");
	press(O_NO, -1);
	S.power_dbm = dbm;
	S.calling = calling;
	S.top = top;
	settings_save();
	home();
	press(7, T_SET);
	run(200);
	reach(3, -1);
	run(200);
	rows(3);
	CHECK(P4.sleep_s == 300);
	P4.sleep_s = sleep_;
	home();
	press(7, T_BAT);
	run(200);
	reach(1, -1);
	run(200);
	rows(1);
	run(200);
	CHECK(P4.saver == SAVER_ALWAYS && saver_on());
	reach(1, -1);
	run(200);
	rows(2);
	run(200);
	CHECK(P4.saver == SAVER_NEVER && !saver_on());
	P4.saver = saver;
	p4_save();
	ui_sleep_after(p4_sleep_s());
	home();
	// the pointer: to the map, and stopped; with nowhere to go it leads to the waypoints
	fix(-39.2000, 175.5600, t_now(), 1385, 3);
	navigate_goto_point(-392100000, 1755700000, "HUT");
	scr_pointer_open();
	run(300);
	press(UI_ACT0, -1);
	run(300);
	CHECK(ui_top() == &scr_map);
	scr_pointer_open();
	run(300);
	press(UI_ACT1, -1);
	run(200);
	navigate_view(&v);
	CHECK(v.target.kind == NAV_TARGET_NONE && said("Stopped"));
	run(3000);
	scr_pointer_open();
	run(300);
	press(1, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Waypoints"));
	// and without a fix those are by name
	sky.there = false;
	run(12000);
	navigate_view(&v);
	CHECK(!v.fix);
	home();
	scr_waypoints_open();
	run(600);
	shot("cm_waypoints_by_name");
	CHECK(v.wpt_count > 1 && ui_find(1, 1, &x, &y));
	fix(-39.2000, 175.5600, t_now(), 1385, 3);
	home();
	// the trip, from nothing again
	scr_trip_open();
	run(300);
	reach(1, -1);
	run(200);
	sure();
	navigate_poll(hw_ms());
	navigate_view(&v);
	CHECK(v.trip.odo_m < 20);
	home();
	// back, by the keyboard, with a place picked on the map: lets go of that first
	sim_kb_on(true);
	run(300);
	ui_tab(TAB_MAP);
	run(500);
	hold_at(330, 420, 600);
	CHECK(ui_find(10, -1, &x, &y));
	shot("cn_map_picked");
	hit(KB_ESC);
	run(100);
	CHECK(ui_top() == &scr_map && !ui_find(10, -1, &x, &y));
	sim_kb_on(false);
	run(300);
	home();
	// at night the photos stay as they are, and the topo map that stands in where there are none is turned dark: no bright paper
	const uint8_t night = S.night;
	char layer[40];
	snprintf(layer, sizeof(layer), "%s", map_layer_name());
	S.night = 1;
	d_theme(true);
	ui_tab(TAB_MAP);
	run(400);
	for (int i = 0; i < 6 && strcmp(map_layer_name(), "Aerial photos"); i++)
		(void)map_toggle_layer();
	CHECK(!strcmp(map_layer_name(), "Aerial photos"));
	for (int i = 0; i < 22; i++) {
		press(i < 8 ? 2 : 3, -1);
		run(700);
		if (i % 5 == 0) {
			char nm[32];
			snprintf(nm, sizeof(nm), "co_night_photos_%d", i);
			shot(nm);
		}
	}
	S.night = night;
	d_theme(night);
	for (int i = 0; i < 6 && strcmp(map_layer_name(), layer); i++)
		(void)map_toggle_layer();
	CHECK(!strcmp(map_layer_name(), layer));
	home();
	// the camera, when something else has the memory it wants: that makes room, and it starts
	sim_cam_room = false;
	press(7, T_CAM);
	run(3000);
	CHECK(hw_cam_state(NULL, 0) == CAM_RUNNING);
	sim_cam_room = true;
	home();
	run(500);
}

// ---- What there is to send while the radio is off, held off or in CW mode waits for it -------------------------------------------------
extern int sim_wspr_jobs;			// (radio_host.c)
static void link_empty(void)
{
	for (unsigned i = 0; i < TL_MAX_OUT; i++)
		if (LINK.out[i].used)
			tl_link_cancel(&LINK, LINK.out[i].handle);
	CHECK(tl_link_queued(&LINK) == 0);
}
static void rest_waits(void)
{
	const uint8_t every = S.beacon_min;
	for (int how = 0; how < 3; how++) {
		home();
		fix(sky.lat, sky.lon, t_now(), sky.alt, sky.knots);
		run(3500);
		link_empty();
		CHECK(S.call[0] && G.fix && !cw_on() && p4_radio_on());
		if (how == 0)
			S.radio_on = false;
		else if (how == 1)
			radio_park(true);
		else
			cw_mode(true, hw_ms());
		S.beacon_min = 2;
		if (how < 2) {
			scr_thread_open("ZL1ABC-9");
			run(300);
			press(TH_WRITE_, -1);
			run(200);
			type("Back by dark");
			press_key_done();
			run(200);
			CHECK(said(how ? "held off for the DM-32. The message waits for it" : "The radio is off. The message waits for it"));
			shot(how ? "ck_msg_waits_held" : "ck_msg_waits");
			home();
			press(6, -1);		// (Send position)
			run(100);
			CHECK(said(how ? "The radio is held off" : "The radio is off"));
		} else {
			CHECK(msg_send("ZL1ABC-9", "Back by dark"));
		}
		CHECK(msg_at(0)->tries == 0 && !(msg_at(0)->flags & (MSG_SENT | MSG_FAILED)));
		const int was = aired;
		run(11 * 60000);
		CHECK(tl_link_queued(&LINK) == 0 && msg_at(0)->tries == 0 && !(msg_at(0)->flags & MSG_FAILED));
		// and then it goes, once, and where you are now, once
		if (how == 0)
			S.radio_on = true;
		else if (how == 1)
			radio_park(false);
		else
			cw_mode(false, hw_ms());
		CHECK(aired == was);
		run(12000);
		CHECK(aired == was + 2 && msg_at(0)->tries == 1 && msg_at(0)->flags & MSG_SENT);
		run(29000);
		CHECK(aired == was + 3 && msg_at(0)->tries == 2);
		S.beacon_min = 0;
		link_empty();
		msg_delete_one(0);
	}
	S.beacon_min = every;
	// and a WSPR transmission says why it isn't one
	const uint8_t wspr = W.every_min;
	W.every_min = 4;
	radio_park(true);
	const int jobs = sim_wspr_jobs;
	run(9 * 60000);
	CHECK(sim_wspr_jobs == jobs && !strcmp(WS.why, "The radio is off"));
	radio_park(false);
	W.every_min = wspr;
	run(1000);
}

static void test_rest(void)			// (after the scenes that make what is taken away here)
{
	ui_app(ui_app_complete());
	run(100);
	rest_radio();
	rest_kestrel();
	rest_stations();
	rest_nav();
	rest_settings();
	rest_waits();
	rest_more();
}
#endif
