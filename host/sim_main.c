// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
// Draws the T-Deck's screens on a computer, with a walk from a fake GPS, a few stations and messages heard, and the
// test map pack: host/build/shots/*.ppm (make -C host shots turns them into PNGs)
#include "app.h"
#include "wspr_svc.h"
#include "cw.h"
#include "kestrel.h"
#include "voice.h"
#include "inbox.h"
#include "ui/ui.h"
#include "tiles.h"
#include "aprs/ax25.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>

extern uint32_t sim_ms;
extern bool sim_cw_key;
extern const int16_t *sim_mic;
extern int sim_mic_pairs, sim_mic_dead;
void sim_key(int k);
void sim_gps(const char *line);
bool tnb_glue_init(void);

static void nmea(const char *body)
{
	unsigned cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	char line[128];
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, cs);
	sim_gps(line);
}

static void fix(double lat, double lon, int t, double alt)
{
	char b[120], la[16], lo[16];
	double alat = lat < 0 ? -lat : lat, alon = lon;
	snprintf(la, sizeof(la), "%02d%07.4f", (int)alat, (alat - (int)alat) * 60);
	snprintf(lo, sizeof(lo), "%03d%07.4f", (int)alon, (alon - (int)alon) * 60);
	int hh = 21 + t / 3600, mm = (30 + t / 60) % 60, ss = t % 60;
	snprintf(b, sizeof(b), "GNGGA,%02d%02d%02d.00,%s,S,%s,E,1,09,0.9,%.1f,M,0.0,M,,", hh, mm, ss, la, lo, alt);
	nmea(b);
	snprintf(b, sizeof(b), "GNRMC,%02d%02d%02d.00,A,%s,S,%s,E,2.1,62.0,201226,,,A", hh, mm, ss, la, lo);
	nmea(b);
	gps_poll();
	navigate_poll(hw_ms());
}

static void heard(const char *from, const char *info, int rssi, uint8_t top)
{
	// the header first, as the radio would hand it over (so the link learns the station's top level)
	tl_hdr_t h = { .kind = TL_K_UI, .level = TL_L_SHARED, .top = top, .nblk = 1, .blen = 100, .burst = 3 };
	snprintf(h.src, sizeof(h.src), "%s", from);
	snprintf(h.dst, sizeof(h.dst), "%s", TL_CALL_ALL);
	uint8_t hb[TL_HDR_LEN];
	tl_hdr_encode(&h, hb);
	tl_rxplan_t plan;
	tl_link_rx_header(&LINK, hb, NULL, rssi, hw_ms(), &plan);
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
	aprs_on_deliver(from, TL_CALL_ALL, TL_PT_AX25, buf, (uint32_t)n, TL_L_SHARED, rssi);
	tl_link_rx_end(&LINK, hw_ms());
}

static void shot(const char *name)
{
	ui_dirty();
	ui_run_once();
	char p[128];
	snprintf(p, sizeof(p), "build/shots/%s.ppm", name);
	FILE *f = fopen(p, "wb");
	fprintf(f, "P6\n%d %d\n255\n", LCD_W, LCD_H);
	const uint16_t *fb = hw_fb();
	for (int i = 0; i < LCD_W * LCD_H; i++) {
		uint16_t c = fb[i];
		unsigned char rgb[3] = { (unsigned char)((c >> 11) << 3), (unsigned char)(((c >> 5) & 63) << 2), (unsigned char)((c & 31) << 3) };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
	printf("shot %s\n", name);
}

static void keys(const int *k, int n)
{
	for (int i = 0; i < n; i++)
		sim_key(k[i]);
	ui_run_once();
}

// Down n rows, then OK when asked
static void down(int n, bool ok)
{
	for (int i = 0; i < n; i++)
		keys((int[]){ K_DOWN }, 1);
	if (ok)
		keys((int[]){ K_ENTER }, 1);
}

// Something like talking for the voice screens: a buzz that comes and goes four times a second. step: every how
// many samples of out one is written (2 for one input of the microphone's pairs)
static void babble(int16_t *out, int n, int rate, int step)
{
	for (int i = 0; i < n; i++) {
		float t = (float)i / (float)rate, env = sinf(3.14159f * 4.0f * t), v = 0;
		for (int h = 1; h < 12; h++)
			v += sinf(6.28318f * 130.0f * (float)h * t + (float)h) / (float)h;
		out[i * step] = (int16_t)(4000.0f * v * env * env);
	}
}

// Voice: memos that came, the screen ready, talking (the trackball's press held), a memo on its way, the list, one
// playing, the microphone test
static void voice_shots(void)
{
	static int16_t pcm[8000 * 8], mic[2 * 16000 * 8];
	static uint8_t file[VOICE_FILE_MAX], msg[VOICE_FILE_MAX + 100];
	static const struct { const char *from; int s; int mode; } came[3] = {
		{ "ZL2TDK", 6, VOICE_M_3200 }, { "ZL1DMR-7", 4, VOICE_M_1300 }, { "ZL2TDK", 8, VOICE_M_1300 } };
	voice_start();
	(void)voice_delete_all();	// what an earlier run left on the test card
	VOICE.autoplay = false;
	babble(pcm, 8000 * 8, 8000, 1);
	for (int i = 0; i < 3; i++) {
		uint32_t len = voice_encode(came[i].mode, pcm, 8000u * (uint32_t)came[i].s, file, sizeof(file));
		uint32_t h = inbox_file_begin("voice-00003.c2", msg);
		memcpy(msg + h, file, len);
		inbox_file_end(msg, len);
		aprs_on_deliver(came[i].from, "ZL0TST-7", TL_PT_FILE, msg, h + len, TL_L_SHARED, -90);
		sim_ms += 400000;
		app_set_time(app_time() + 400);
	}
	VOICE.autoplay = true;
	babble(mic, 16000 * 8, 16000, 2);
	sim_mic = mic;
	sim_mic_pairs = 16000 * 8;
	ui_home();
	shot("44_home_voice");
	scr_voice_to("ZL2TDK");
	scr_extra_poll();
	shot("45_voice");
	sim_cw_key = true;	// the press goes down, and stays down
	scr_extra_poll();
	sim_ms += 400;
	scr_extra_poll();
	while (sim_ms % 100000 < 99000 && voice_step()) {
		voice_status_t st;
		voice_status(&st);
		if (st.rec_ms >= 3300)
			break;
	}
	keys((int[]){ K_MENU }, 1);	// what the long press also sends: the screen lets it go by
	shot("46_voice_talking");
	sim_cw_key = false;
	scr_extra_poll();
	voice_step();
	voice_step();
	shot("47_voice_packing");
	while (voice_step())
		;
	sim_ms += 1000;	// an OK that comes right after the talk key is let go is that press's own, and isn't taken
	scr_extra_poll();
	shot("48_voice_sent");
	keys((int[]){ K_DOWN, K_OK }, 2);
	shot("49a_voice_memos");
	keys((int[]){ K_DOWN, K_OK }, 2);
	for (int i = 0; i < 60; i++)
		voice_step();
	sim_ms += 300;
	keys((int[]){ K_NONE }, 1);
	shot("49b_voice_playing");
	ui_pop();
	shot("49c_voice_playing_main");
	while (voice_step())
		;
	keys((int[]){ K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_OK }, 7);
	scr_extra_poll();
	for (int i = 0; i < 30; i++)
		voice_step();
	shot("49d_voice_mic_test");
	// what real boards are reported to do: clicks on the microphone's line, and a converter that sends nothing
	for (int i = 500; i < 16000 * 8; i += 311 + i % 97)
		mic[2 * i] = mic[2 * i + 1] = (int16_t)(i % 2 ? 14000 : -9000);
	keys((int[]){ K_RIGHT, K_LEFT }, 2);	// the gain changed and changed back: the test starts again
	voice_step();
	scr_extra_poll();
	for (int i = 0; i < 120; i++)
		voice_step();
	shot("49f_voice_mic_clicks");
	sim_mic_dead = -1;
	keys((int[]){ K_RIGHT, K_LEFT }, 2);
	voice_step();
	scr_extra_poll();
	for (int i = 0; i < 60; i++)
		voice_step();
	shot("49g_voice_mic_dead");
	sim_mic_dead = 0;
	// what the bottom of the screen says for a moment: a short line, one too long for the big letters, one for two
	ui_toast("Position sent");
	shot("49h_toast");
	ui_toast("No DM-32UV hears this; about 150 kHz wide");
	shot("49i_toast_small");
	ui_toast("To ZL2TDK-15: hold the trackball down and talk, or press space");
	shot("49j_toast_two_lines");
	sim_ms += 5000;	// the toast gone
	ui_home();
	scr_extra_poll();
	while (voice_step())
		;
	scr_stations_open();
	keys((int[]){ K_OK }, 1);
	shot("49e_station_actions");
	ui_home();
}

// The rest of the screens, lists and dialogs, for looking over (nothing is asserted on them)
static void more_shots(void)
{
	ui_home();
	down(12, false);
	shot("50_home_bottom");
	ui_home();
	scr_about_open();
	shot("51_about");
	keys((int[]){ K_DOWN, K_DOWN, K_DOWN, K_DOWN }, 4);
	shot("51b_about_more");
	keys((int[]){ K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN }, 8);
	shot("51c_about_end");
	ui_home();
	scr_settings_open();
	shot("52_settings");
	ui_home();
	scr_radio_open();
	down(16, false);
	shot("53_radio_bottom");
	ui_home();
	scr_radio_open();
	down(1, true);
	shot("54_edit_call");
	ui_home();
	scr_radio_open();
	down(4, true);
	shot("55_edit_power");
	ui_home();
	scr_radio_open();
	down(5, true);
	shot("56_pick_calling");
	ui_home();
	scr_radio_open();
	down(6, true);
	shot("57_pick_fastest");
	ui_home();
	scr_radio_open();
	down(7, true);
	shot("58_pick_beacon");
	ui_home();
	scr_radio_open();
	down(3, true);
	down(5, true);
	shot("59_tune_freq");
	ui_home();
	scr_stations_open();
	down(0, true);
	shot("60_station");
	ui_home();
	scr_map_show_station("ZL2TDK");
	shot("61_map_station");
	ui_home();
	scr_waypoints_open();
	down(0, true);
	shot("62_waypoint");
	ui_home();
	scr_nav_menu();
	down(13, false);
	shot("63_nav_bottom");
	ui_home();
	scr_stations_open();
	down(0, true);
	down(4, true);
	shot("60b_station_details");
	ui_home();
	scr_radio_open();
	down(16, true);
	shot("53b_stations_levels");
	ui_home();
	scr_nav_menu();
	down(4, true);
	shot("64_courses");
	ui_home();
	scr_nav_menu();
	down(3, true);
	shot("65_mark");
	sim_ms += 5000;	// the toast gone
	ui_home();
	scr_settings_open();
	down(9, true);
	shot("66_confirm_delete");
	ui_home();
	scr_wspr_open();
	down(0, true);
	shot("67_wspr_pick");
	ui_home();
	scr_wspr_open();
	down(6, true);
	shot("68_wspr_locator");
	ui_home();
	scr_kestrel_open();
	down(1, true);
	shot("69_kestrel_find");
	ui_home();
	scr_kestrel_open();
	down(8, true);
	shot("70_kestrel_forget");
	ui_home();
	scr_messages_open();
	down(0, true);
	shot("71_new_message");
	ui_home();
}

int main(void)
{
	mkdir("build", 0755);
	mkdir("build/shots", 0755);
	remove("/tmp/tdeck_msgs.bin");
	hw_init();
	settings_load();
	snprintf(S.call, sizeof(S.call), "ZL0TST");
	S.ssid = 7;
	gfx_theme(false);
	tnb_glue_init();
	navigate_init(hw_ms());
	weather_init();
	app_wx_sources();
	tiles_open(hw_sd_root());
	gps_start();
	aprs_start();
	wspr_start();
	cw_start();
	kestrel_init();
	radio_start();
	ui_init();
	screens_start();

	// a walk: about 15 m a second north-east, after a minute of standing still for the lock
	double lat = -39.2000, lon = 175.5600;
	for (int t = 0; t < 240; t++) {
		sim_ms += 1000;
		if (t > 60) {
			lat += 0.000085;
			lon += 0.00012;
		}
		fix(lat, lon, t, 1150 + t * 0.8);
		if (t == 70)
			navigate_mark_at(-392003000, 1755598000, "CAR");
	}
	navigate_poll(hw_ms());
	uint16_t n1 = navigate_mark_at(-391870000, 1755905000, "HUT");
	navigate_poll(hw_ms());
	uint16_t n2 = navigate_mark_at(-391795000, 1756010000, "SADDLE");
	navigate_poll(hw_ms());
	printf("HUT %u SADDLE %u\n", n1, n2);
	heard("ZL1DMR-7", "=3911.40S/17535.70E[DM-32UV on the tops", -98, TL_L_SHARED);
	sim_ms += 4000;
	heard("ZL1DMR-7", ":ZL0TST-7 :At the hut, all good. Tea on{12", -97, TL_L_SHARED);
	sim_ms += 9000;
	heard("ZL2TDK", "=3912.90S/17533.10E[T-Deck in the valley", -86, TL_L_FSK15K);
	sim_ms += 20000;
	heard("ZL1WX-13", "@201930z3910.50S/17534.50E_090/005g010t059r000p000h65b10132", -104, TL_L_SHARED);
	msg_send("ZL1DMR-7", "Great, see you in 20 min");
	{
		weather_t w;
		nav_view_t v;
		navigate_view(&v);
		weather_here_t here = { .pos = true, .lat = v.pos.lat, .lon = v.pos.lon, .alt_m = 1300 };
		printf("weather: %d, stations with wx: %d\n", weather_get(&w, hw_ms(), &here), sta_at(0)->wx);
	}
	sim_ms += 2000;
	ui_run_once();

	shot("01_home");
	scr_map_open(false);
	shot("02_map_z14");
	keys((int[]){ 'i' }, 1);
	shot("03_map_z15");
	keys((int[]){ K_RIGHT, K_RIGHT, K_UP, K_UP, K_UP }, 5);
	shot("04_map_crosshair");
	keys((int[]){ 'c', 'o', 'o', 'o' }, 4);
	shot("05_map_z11");
	ui_home();
	scr_map_open(true);
	keys((int[]){ 'c', 'o' }, 2);
	shot("06_heard_map");
	ui_home();
	nav_wpt_t w;
	(void)w;
	navigate_goto_wpt(3);
	navigate_poll(hw_ms());
	scr_pointer_open();
	sim_ms += 1000;
	fix(lat, lon, 241, 1340);
	shot("07_pointer");
	ui_home();
	scr_nav_menu();
	shot("08_nav_menu");
	ui_home();
	scr_messages_open();
	shot("09_messages");
	keys((int[]){ K_DOWN, K_OK }, 2);
	shot("10_thread");
	keys((int[]){ K_OK, 'O', 'n', ' ', 'm', 'y', ' ', 'w', 'a', 'y' }, 10);
	shot("11_compose");
	ui_home();
	scr_stations_open();
	shot("12_stations");
	ui_home();
	scr_radio_open();
	shot("16_radio");
	ui_home();
	scr_weather_open();
	shot("17_weather");
	ui_home();
	scr_waypoints_open();
	shot("18_waypoints");
	ui_home();
	// the trip computer is on the navigation menu
	scr_nav_menu();
	keys((int[]){ K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_OK }, 9);
	shot("19_trip");
	ui_home();
	scr_radio_open();
	keys((int[]){ K_DOWN, K_DOWN, K_DOWN, K_OK }, 4);
	shot("20_edit_freq");
	ui_home();
	S.night = true;
	gfx_theme(true);
	scr_weather_open();
	shot("21_night");
	S.night = false;
	gfx_theme(false);
	// The aerial photos: A on the map switches; Settings shows every pack
	ui_home();
	scr_map_open(false);
	keys((int[]){ 'a', 'c', 'i', 'i', 'i' }, 5);
	shot("30_map_aerial");
	// A again: the sea floor (tools/mappack/sea.py's made-up coast, which the walk follows). Out over the water at
	// zoom 15; a zoom closer, which is closer than the topo maps go; the reef off the island, and closer still;
	// further out; and the shore from where the walk ended
	keys((int[]){ 'a', 'c', 'i' }, 3);
	sim_ms += 5000;		// the toast that said which map has gone
	for (int i = 0; i < 19; i++)
		keys((int[]){ K_DOWN }, 1);
	keys((int[]){ K_LEFT, K_LEFT, K_LEFT }, 3);
	shot("32_sea_z15");
	keys((int[]){ 'i' }, 1);
	shot("33_sea_z16");
	keys((int[]){ K_LEFT, K_LEFT, K_LEFT, K_LEFT, K_LEFT, K_LEFT, K_LEFT, K_DOWN, K_DOWN, K_DOWN, K_DOWN }, 11);
	shot("34_sea_z16_reef");
	keys((int[]){ 'i' }, 1);
	shot("35_sea_z17");
	keys((int[]){ 'o', 'o', 'o' }, 3);
	shot("36_sea_z14");
	keys((int[]){ 'o' }, 1);
	shot("37_sea_z13");
	keys((int[]){ 'c', 'i', 'i' }, 3);
	shot("38_sea_here");
	// A once more: the same map in its dark colours (colours.txt), here and out over the reef
	keys((int[]){ 'a' }, 1);
	sim_ms += 5000;
	keys((int[]){ K_NONE }, 1);
	shot("39_sea_dark");
	keys((int[]){ 'o', 'o', 'o' }, 3);	// and from further out: past the pack's edge the screen is filled as dark
	shot("39b_sea_dark_far");
	keys((int[]){ 'i', 'i', 'i' }, 3);
	// and again: back to the topo map, for what comes after
	keys((int[]){ 'a' }, 1);
	sim_ms += 5000;
	ui_home();
	scr_settings_open();
	keys((int[]){ K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN, K_DOWN }, 10);
	shot("31_settings_maps");
	// the phone app's Wi-Fi screen
	ui_home();
	scr_phone_open();
	sim_ms += 61000;
	keys((int[]){ K_NONE }, 1);
	shot("40_phone_app");
	ui_home();
	scr_wspr_open();
	keys((int[]){ K_NONE }, 1);
	shot("41_wspr");
	ui_home();
	scr_cw_open();
	keys((int[]){ 'c', 'q', ' ', K_RIGHT }, 4);
	for (int i = 0; i < 400; i++)
		cw_tx_key(sim_ms += 5, false);
	shot("42_cw");
	ui_home();
	{	// a Kestrel taken and read, as the Bluetooth stack would tell it
		const uint8_t ad[6] = { 0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6 };
		bl_adv_t adv;
		bl_kestrel_t k;
		memset(&adv, 0, sizeof(adv));
		snprintf(adv.name, sizeof(adv.name), "D3 - 2418765");
		kestrel_set_on(true);
		kesc_heard(ad, 1, -63, &adv);
		memset(&k, 0, sizeof(k));
		k.have[KD_TEMP] = k.have[KD_RH] = k.have[KD_PRESS] = k.have[KD_DA] = true;
		k.v[KD_TEMP] = 1534;
		k.v[KD_RH] = 6240;
		k.v[KD_PRESS] = 9876;
		k.v[KD_DA] = 4120;
		kesc_state(KS_READY, "Reading it every 15 s");
		kesc_reading(&k);
	}
	scr_kestrel_open();
	keys((int[]){ K_NONE }, 1);
	shot("43_kestrel");
	// the link queue: the message and its retries went to the link as UI frames on the calling level
	printf("queued on the link: %u\n", tl_link_queued(&LINK));
	voice_shots();
	more_shots();
	return 0;
}
