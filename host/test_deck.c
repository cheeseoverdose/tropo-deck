// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Which T-Deck it is, 433 MHz or 868/915, and what goes by it (main/app.h, app_set_deck): asked at the first start, kept, what an
// older firmware left; the channels, the calling levels, CW and WSPR of each; the T-Deck's screens with either. And a tablet or
// a Pi on its USB cable (main/scr_tablet.c, docs/cable.md): asked as Tropo Tab asks, through main/cable.c, with the T-Deck's own settings,
// and wrong ones by the thousand. The screens are the firmware's, keyed as a thumb keys them.
//
//   test_deck [folder for pictures]      test_deck --shake SEED STEPS: keys at random, on every page that it has
#include "app.h"
#include "cable_ask.h"
#include "cable_ble.h"
#include "chatting.h"
#include "cw.h"
#include "deck.h"
#include "inbox.h"
#include "json.h"
#include "kestrel.h"
#include "net.h"
#include "voice.h"
#include "wspr_svc.h"
#include "ui/ui.h"
#include "aprs/ax25.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint32_t sim_ms;
extern const char *sim_sd;
extern uint8_t sim_light, sim_kb_light;
extern bool sim_screen_off;
extern int sim_wspr_jobs;
extern int sim_gone;
extern ble_view_t sim_ble;
void sim_key(int k);
void sim_gps(const char *line);
bool tnb_glue_init(void);

static int checks, fails;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static const char *pics;
static void shot(const char *name)
{
	if (!pics)
		return;
	char p[200];
	ui_dirty();
	ui_run_once();
	snprintf(p, sizeof(p), "%s/%s.ppm", pics, name);
	FILE *f = fopen(p, "wb");
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", LCD_W, LCD_H);
	const uint16_t *fb = hw_fb();
	for (int i = 0; i < LCD_W * LCD_H; i++) {
		const uint16_t c = fb[i];
		const unsigned char rgb[3] = { (unsigned char)((c >> 11) << 3), (unsigned char)(((c >> 5) & 63) << 2), (unsigned char)((c & 31) << 3) };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

// ---- The radio goes on ------------------------------------------------------------------------------------------------
static void run(int ms)			// the main loop, for that long
{
	for (; ms > 0; ms -= 50) {
		sim_ms += 50;
		ui_run_once();
		scr_extra_poll();
		tablet_poll();
		app_off_poll();
		wspr_poll();
	}
}
static void key(int k)
{
	sim_key(k);
	run(50);
}
static void down(int n)
{
	while (n-- > 0)
		key(K_DOWN);
}
static bool on(const char *title) { return ui_top() && ui_top()->title && !strcmp(ui_top()->title, title); }

// A row of the list that is on top, as it is drawn
static row_t row_at(int i)
{
	const list_t *l = (const list_t *)ui_top();
	row_t r;
	memset(&r, 0, sizeof(r));
	if (i < l->count(l->ctx))
		l->row(l->ctx, i, &r);
	return r;
}
static int rows(void) { const list_t *l = (const list_t *)ui_top(); return l->count(l->ctx); }
static int row_of(const char *label)
{
	for (int i = 0; i < rows(); i++)
		if (!strcmp(row_at(i).label, label))
			return i;
	return -1;
}
static bool open_row(const char *label)		// moved to, and pressed
{
	const int at = row_of(label);
	if (at < 0)
		return false;
	for (int i = 0; ui_top()->sel != at && i < 40; i++)
		key(on("Tropo Deck") ? K_RIGHT : K_DOWN);	// (Home has its rows as tiles, four beside each other)
	key(K_OK);
	return true;
}

static void nmea(const char *body)
{
	unsigned cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	char line[128];
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, cs);
	sim_gps(line);
}
static void fix(int t)
{
	char b[120];
	snprintf(b, sizeof(b), "GNGGA,%02d%02d%02d.00,3740.2000,S,17509.0000,E,1,09,0.9,30.0,M,0.0,M,,", 1 + t / 3600, t / 60 % 60, t % 60);
	nmea(b);
	snprintf(b, sizeof(b), "GNRMC,%02d%02d%02d.00,A,3740.2000,S,17509.0000,E,0.1,62.0,311226,,,A", 1 + t / 3600, t / 60 % 60, t % 60);
	nmea(b);
	gps_poll();
	navigate_poll(hw_ms());
}

// ---- Switched on ------------------------------------------------------------------------------------------------------
static void start(void)
{
	settings_load();
	gfx_theme(S.night);
	weather_init();
	app_wx_sources();
	aprs_start();
	tl_link_free(&LINK);
	radio_start();
	radio_reconfigure();
	wspr_start();
	cw_start();
	kestrel_init();
	voice_start();
	ui_init();
	screens_start();
	if (!D.asked)
		scr_deck_ask();
	run(100);
}
// What an earlier firmware left: its settings, and nothing of which T-Deck it is
static void left(uint8_t band, uint32_t hz, uint8_t calling)
{
	const deck_t none = { 0 };
	settings_load();
	S.band = band;
	S.freq_hz = hz;
	S.calling = calling;
	settings_save();
	hw_kv_set("deck", &none, sizeof(none));
}

static void test_first_start(void)
{
	start();
	CHECK(!D.asked && on("Before you start") && rows() == 2 && ui_top()->sel == 0);
	CHECK(app_deck() == DECK_433 && S.freq_hz == 432650000u && S.calling == TL_L_SHARED && !S.call[0]);	// (as it always came)
	shot("d1_which");
	key(K_BKSP);				// not answered: Home, and it is asked again at the next start
	CHECK(on("Tropo Deck") && !D.asked);
	start();
	CHECK(on("Before you start"));
	key(K_DOWN);
	key(K_OK);
	CHECK(on("Tropo Deck") && D.asked && app_deck() == DECK_900 && !app_bench());
	CHECK(S.freq_hz == 865000000u && S.calling == TL_L_LORA7 && LINK.cfg.calling == TL_L_LORA7 && CW.hz == 865100000u && !BAND_HAS_DM32);
	shot("d2_home_900");
	start();				// ... and it stays so
	CHECK(on("Tropo Deck") && D.asked && app_deck() == DECK_900 && S.freq_hz == 865000000u && S.calling == TL_L_LORA7 && CW.hz == 865100000u);

	// an 868 T-Deck that was tried on 70 cm with the firmware before this: asked, with its own row picked already
	left(BAND_868, 432650000u, TL_L_SHARED);
	start();
	CHECK(on("Before you start") && ui_top()->sel == 1 && app_deck() == DECK_BENCH && app_bench() && BAND_HAS_DM32);
	key(K_OK);
	CHECK(on("Tropo Deck") && app_deck() == DECK_900 && S.freq_hz == 865000000u && S.calling == TL_L_LORA7);
	// one that was set to somewhere that it can't be any more
	left(BAND_915, 500000000u, TL_L_SHARED);
	start();
	CHECK(app_deck() == DECK_900 && S.freq_hz == 865000000u && S.calling == TL_L_LORA7);
	left(BAND_915, 869500000u, TL_L_LORA11);	// 2 mW is all that is allowed there
	start();
	CHECK(S.freq_hz == 865000000u && S.calling == TL_L_LORA11);
	left(7, 100000000u, 99);
	start();
	CHECK(app_deck() == DECK_433 && S.freq_hz == 432650000u && S.calling == TL_L_SHARED);
	// a 433 one, on a channel of its owner's: it says so, and nothing else changes
	left(BAND_433, 433500000u, TL_L_LORA7);
	start();
	CHECK(on("Before you start") && ui_top()->sel == 0);
	key(K_OK);
	CHECK(D.asked && app_deck() == DECK_433 && S.freq_hz == 433500000u && S.calling == TL_L_LORA7);
}

// Every row of Home opens its own page, whichever T-Deck it is
static void test_home(void)
{
	static const char *const row[] = { "Map", "APRS map", "Navigate", "Messages", "Voice", "Stations heard", "Weather", "Kestrel", "Phone app", "WSPR beacon",
					   "CW", "Radio", "Settings", "About" };
	static const char *const page[] = { NULL, NULL, "Navigate", "Messages", "Voice", "Stations heard", "Weather", "Kestrel", "Phone app", "WSPR beacon", "CW",
					    "Radio", "Settings", "About" };
	for (int which = DECK_433; which < DECK_N; which++) {
		app_set_deck(which);
		ui_home();
		const bool has = which != DECK_900;
		CHECK(rows() == (has ? 14 : 13) && (row_of("WSPR beacon") >= 0) == has && BAND_HAS_WSPR == has);
		for (int i = 0; i < 14; i++) {
			ui_home();
			if (!open_row(row[i])) {
				CHECK(i == 9 && !has);
				continue;
			}
			CHECK(page[i] ? on(page[i]) : ui_top() != NULL && !on("Tropo Deck"));
			ui_home();
			run(50);
			if (cw_on())
				cw_mode(false, hw_ms());
		}
	}
	// Fewer rows than there were, with the last one picked (a tablet on the cable said meanwhile which T-Deck it is): the last that there is
	for (int gone_back = 0; gone_back < 2; gone_back++) {
		app_set_deck(DECK_433);
		ui_home();
		ui_top()->sel = 13;
		app_set_deck(DECK_900);
		if (gone_back)
			ui_home();
		key(K_OK);
		CHECK(on("About"));
	}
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

// A station's menu is that station's, whoever else is heard while it is open, and the message that is typed from there goes to it; and a callsign
// typed is over the message that is typed next
static void test_stations(void)
{
	const settings_t was = S;
	snprintf(S.call, sizeof(S.call), "ZL0TST");
	S.ssid = 7;
	S.radio_on = R.present = true;
	heard("ZL1DMR-7", "=3911.40S/17535.70E[On the tops", -98, TL_L_SHARED);
	ui_home();
	CHECK(open_row("Stations heard") && rows() >= 1 && !strncmp(row_at(0).label, "ZL1DMR-7", 8));
	key(K_OK);
	CHECK(on("ZL1DMR-7"));
	heard("ZL2TDK-9", "=3912.90S/17533.10E[In the valley", -86, TL_L_FSK15K);
	heard("ZL2XYZ-9", "=3912.90S/17533.10E[In the valley", -86, TL_L_FSK15K);
	run(200);
	CHECK(on("ZL1DMR-7"));
	key(K_OK);			// Message
	CHECK(on("ZL1DMR-7"));
	const int had = msg_count();
	for (const char *p = "hello"; *p; p++)
		key(*p);
	key(K_OK);
	CHECK(msg_count() == had + 1 && !strcmp(msg_at(0)->peer, "ZL1DMR-7") && !strcmp(msg_at(0)->text, "hello"));
	ui_home();
	CHECK(open_row("Messages") && open_row("Send to a callsign") && on("To (callsign)"));
	for (const char *p = "zl2bbb-7"; *p; p++)
		key(*p);
	key(K_OK);
	run(500);
	CHECK(on("ZL2BBB-7"));
	key('x');
	key(K_OK);
	CHECK(msg_count() == had + 2 && !strcmp(msg_at(0)->peer, "ZL2BBB-7") && on("ZL2BBB-7"));
	msg_delete_all();
	// To everyone: a row of its own, that says so, and a conversation for what comes to everyone
	ui_home();
	CHECK(open_row("Messages") && row_of("Everyone") < 0);
	shot("c9_messages");
	CHECK(open_row("Send to everyone") && on("To everyone"));
	for (const char *p = "tea"; *p; p++)
		key(*p);
	shot("c9_to_everyone");
	key(K_OK);
	CHECK(on("To everyone") && msg_count() == 1 && !strcmp(msg_at(0)->peer, "ALL") && msg_at(0)->flags & MSG_ALL && !strcmp(msg_at(0)->text, "tea"));
	ui_home();
	run(200);
	heard("ZL1DMR-7", ":ALL      :Hut is full, bring a tent", -98, TL_L_SHARED);
	run(200);
	shot("c9_came");
	CHECK(open_row("Messages"));
	const int at = row_of("Everyone *");
	CHECK(at > 0 && row_of("ZL1DMR-7") < 0);
	shot("c9_messages_two");
	CHECK(open_row("Everyone *") && on("To everyone") && msg_unread() == 0);
	run(65000);
	shot("c9_everyone");
	key(K_OK);
	CHECK(on("To everyone"));			// (write to them all)
	msg_delete_all();
	S = was;
	ui_home();
}

static void test_radio_page(void)
{
	app_set_deck(DECK_900);
	ui_home();
	scr_radio_open();
	CHECK(!strcmp(row_at(row_of("Frequency")).value, "865.000 MHz (default)") && !strcmp(row_at(row_of("Radio inside")).value, "868 or 915 MHz"));
	shot("d3_radio_900");
	open_row("Frequency");
	CHECK(rows() == FREQ_SPOTS + 1 && !strncmp(row_at(0).label, "865.000 MHz: licence-free", 25) && !strncmp(row_at(4).label, "926.500 MHz", 11));
	shot("d4_channels_900");
	down(4);
	key(K_OK);
	CHECK(on("Radio") && S.freq_hz == 926500000u && !strcmp(row_at(row_of("Frequency")).value, "926.500 MHz (not 865.000)"));
	// typed, between the two stretches: it isn't taken. (869.5; the letters that carry the digits)
	open_row("Frequency");
	down(5);				// (from the fifth, which it is on, round to the last)
	while (ui_top()->sel != 5)
		key(K_DOWN);
	key(K_OK);
	for (const char *p = "869.5"; *p; p++)
		sim_key(*p);
	key(K_OK);
	CHECK(on("Radio") && S.freq_hz == 926500000u);
	shot("d5_not_there");
	open_row("Frequency");
	while (ui_top()->sel != 5)
		key(K_DOWN);
	key(K_OK);
	for (const char *p = "866.125"; *p; p++)
		sim_key(*p);
	key(K_OK);
	CHECK(S.freq_hz == 866125000u);
	open_row("Calling level");
	CHECK(rows() == 5 && !strcmp(row_at(0).label, "LoRa SF7 (the usual one)"));
	for (int i = 0; i < rows(); i++)
		CHECK(!strstr(row_at(i).label, "DM-32"));
	shot("d6_calling_900");
	key(K_BKSP);
	CHECK(!strcmp(row_at(row_of("Calling level")).value, "LoRa 7 (usual)"));

	// to 70 cm, to be tried only: at next to no power, and all that is said is 70 cm's
	open_row("Radio inside");
	CHECK(rows() == DECK_N && ui_top()->sel == DECK_900);
	shot("d7_pick");
	key(K_DOWN);
	key(K_OK);
	CHECK(app_deck() == DECK_BENCH && app_bench() && S.freq_hz == 432650000u && S.calling == TL_L_SHARED && CW.hz == 432400000u && freq_ok(433000000u) && !freq_ok(865000000u));
	CHECK(!strcmp(row_at(row_of("Power")).value, "-9 dBm (bench)"));
	shot("d8_bench");
	open_row("Calling level");
	CHECK(rows() == 6 && !strcmp(row_at(0).label, "Shared (works with DM-32UVs)"));
	key(K_BKSP);
	open_row("Radio inside");
	while (ui_top()->sel != DECK_433)
		key(K_DOWN);
	key(K_OK);
	CHECK(app_deck() == DECK_433 && !app_bench() && S.freq_hz == 432650000u && S.band == BAND_433);
	ui_home();
}

static void test_wspr(void)		// 432.3 MHz: a T-Deck for 868 and 915 never sends it, whatever is set
{
	const bool was = R.present;
	snprintf(S.call, sizeof(S.call), "ZL0TST");
	S.radio_on = true;
	W.every_min = 4;
	app_set_deck(DECK_900);
	fix(0);
	int sent = sim_wspr_jobs;
	for (int t = 1; t < 900; t++) {
		sim_ms += 500;
		fix(t / 2);
		wspr_poll();
	}
	CHECK(sim_wspr_jobs == sent && WS.state == WSPR_ST_OFF && W.every_min == 4);
	wspr_once();
	for (int t = 900; t < 1300; t++) {
		sim_ms += 500;
		fix(t / 2);
		wspr_poll();
	}
	CHECK(sim_wspr_jobs == sent && !WS.once);
	app_set_deck(DECK_433);
	for (int t = 1300; t < 3000 && sim_wspr_jobs == sent; t++) {
		sim_ms += 500;
		fix(t / 2);
		wspr_poll();
	}
	CHECK(sim_wspr_jobs == sent + 1);
	W.every_min = 0;
	wspr_stop();
	R.present = was;
}

// ---- A tablet on its USB cable -------------------------------------------------------------------------------------------
static char tab_json[12288];
static js_t tab_read(int which)		// its settings (0) or its state (1), whole
{
	const js_t none = { NULL, 0 };
	uint32_t at = 0, len = 0;
	do {
		uint8_t req[6] = { 0, (uint8_t)which };
		size_t n;
		w32(req + 2, at);
		if (ask(0x70, req, 6, &n) != 0 || n < 5 || u32(ans) >= sizeof(tab_json) || at + n - 4 >= sizeof(tab_json))
			return none;
		len = u32(ans);
		memcpy(tab_json + at, ans + 4, n - 4);
		at += (uint32_t)n - 4;
	} while (at < len);
	tab_json[at] = 0;
	return at == len ? js_open(tab_json, len) : none;
}
static char tab_why[1100];		// what it said of the last ones that it refused
static int tab_put(const char *json)	// how many of them it refuses. Below 0: it can't read that
{
	static uint8_t req[1100];
	size_t n;
	int c = 0;
	req[0] = 1;
	memcpy(req + 1, json, strlen(json));
	if (ask(0x70, req, strlen(json) + 1, &n) != 0)
		return -1;
	memcpy(tab_why, ans, n);
	tab_why[n] = 0;
	const js_t r = js_get(js_open(tab_why, n), "refused");
	js_t l = js_list(r), v;
	while (js_next(&l, &v))
		c++;
	return r.n ? c : -2;
}
static int js_int(js_t v, const char *name)
{
	int64_t x;
	return js_whole(js_get(v, name), INT32_MIN, INT32_MAX, &x) ? (int)x : -99999;
}
static double js_num(js_t v)
{
	double x = -99999;
	return js_number(v, &x) ? x : -99999;
}
static bool js_is(js_t v, const char *name, const char *t)
{
	char b[120];
	return js_text(js_get(v, name), b, sizeof(b)) && !strcmp(b, t);
}
static int js_count(js_t list)
{
	js_t l = js_list(list), v;
	int n = 0;
	while (js_next(&l, &v))
		n++;
	return n;
}
static js_t js_nth(js_t list, int i)
{
	js_t l = js_list(list), v = { NULL, 0 };
	while (i-- >= 0)
		if (!js_next(&l, &v))
			return (js_t){ NULL, 0 };
	return v;
}
static js_t own_row(js_t set, const char *id)	// one of the rows that say themselves what they are
{
	js_t g = js_list(js_get(set, "own")), group, l, row;
	while (js_next(&g, &group)) {
		l = js_list(js_get(group, "rows"));
		while (js_next(&l, &row))
			if (js_is(row, "id", id))
				return row;
	}
	return (js_t){ NULL, 0 };
}
static bool now_is(js_t state, const char *name, const char *t)	// a line of its state that is shown as it is
{
	js_t l = js_list(js_get(state, "own")), v;
	char a[60], b[120];
	while (js_next(&l, &v))
		if (js_text(js_nth(v, 0), a, sizeof(a)) && !strcmp(a, name))
			return js_text(js_nth(v, 1), b, sizeof(b)) && (!t || strstr(b, t));
	return false;
}

static void test_tablet(void)
{
	static char v[1024];
	size_t n;
	left(BAND_433, 432650000u, TL_L_SHARED);
	D.tablet = TABLET_NONE;
	start();
	snprintf(S.call, sizeof(S.call), "ZL0TST");
	S.ssid = 7;
	radio_reconfigure();
	CHECK(!D.asked && !cable_there() && !board_keeps() && on("Before you start"));
	cable_on_deliver("ZL2XYZ-9", "ZL0TST-7", TL_PT_FILE, (const uint8_t *)"x", 1, TL_L_FSK15K, -80);
	CHECK(cable_held() == 0);	// no tablet has been on it yet: nothing is kept for one

	// it is found: who it is
	cable_init(CABLE_USB, came);
	CHECK(ask(0x01, "tropo", 5, &n) == 0 && n == 5);
	CHECK(ask(0x02, NULL, 0, &n) == 0);
	memcpy(v, ans, n);
	v[n] = 0;
	CHECK(has(v, "board", "T-DECK") && has(v, "radio", "SX1262, 433 MHz") && strstr(v, "LINK_MSG") && strstr(v, "BOARD") && !strstr(v, "baud_max"));
	CHECK(ask(0x0B, NULL, 0, &n) == 0 && n == 29 && memcmp(ans + 6, "T-DECK\xA1\xB2\xC3\xD4\xE5\xF6", 12) == 0);
	CHECK(ASK(0x70, &n, 2, 1) == 0);
	run(100);
	CHECK(cable_there() && board_keeps() && D.tablet == TABLET_KEEP);
	shot("t1_connected_which");

	// not told yet which one it is: it says so, and the tablet can say it. The question on the T-Deck goes away then
	js_t j = tab_read(1);
	CHECK(j.n && now_is(j, "Which T-Deck", "Not chosen yet"));
	CHECK(js_true(js_get(js_nth(js_get(tab_read(0), "own"), 0), "first")));		// (what a page puts at its top)
	CHECK(tab_put("{\"deck\":1}") == 0 && D.asked && app_deck() == DECK_900 && S.freq_hz == 865000000u && S.calling == TL_L_LORA7);
	run(400);
	CHECK(on("Tropo Deck"));
	shot("t2_set_from_tablet");
	CHECK(!now_is(tab_read(1), "Which T-Deck", NULL));

	// its settings, as they are
	j = tab_read(0);
	CHECK(j.n && js_is(j, "board", "LilyGO T-Deck") && js_is(j, "radio", "SX1262, 865 MHz") && js_is(j, "app", "Tropo Deck") && js_is(j, "call", "ZL0TST") && js_int(j, "ssid") == 7);
	CHECK(js_is(j, "freq_mhz", "865.000") && js_int(j, "power_max") == 22 && js_int(j, "power_min") == -9 && js_int(j, "power_dbm") == S.power_dbm && !js_true(js_get(j, "dm32")));
	js_t r = js_get(j, "freq_ranges");
	CHECK(js_count(r) == 2 && js_num(js_nth(js_nth(r, 0), 0)) == 864.25 && js_num(js_nth(js_nth(r, 0), 1)) == 867.75 && js_num(js_nth(js_nth(r, 1), 0)) == 915.25 &&
	      js_num(js_nth(js_nth(r, 1), 1)) == 927.75);
	CHECK(js_count(js_get(j, "freq_spots")) == FREQ_SPOTS && js_is(js_nth(js_get(j, "freq_spots"), 0), "mhz", "865.000"));
	CHECK(js_count(js_get(j, "callings")) == 5 && js_int(js_nth(js_get(j, "callings"), 0), "id") == TL_L_LORA7 && js_count(js_get(j, "levels")) == TL_LADDER_FAST_LEN);
	CHECK(!js_get(j, "replies").n && !js_get(j, "usb_charge").n);	// (a T-Beam's)
	CHECK(!js_get(js_nth(js_get(j, "own"), 0), "first").n && js_int(own_row(j, "deck"), "value") == DECK_900 && js_count(js_get(own_row(j, "deck"), "options")) == DECK_N);
	CHECK(js_int(own_row(j, "brightness"), "value") == S.brightness && js_int(own_row(j, "volume"), "value") == VOICE.volume && js_true(js_get(own_row(j, "keep"), "value")));

	// ... and its state
	fix(0);
	j = tab_read(1);
	CHECK(j.n && js_int(j, "battery_pct") == hw_battery_pct() && js_is(j, "gps", G.fix ? "fix" : "looking") && js_is(j, "radio", "listening") && now_is(j, "Its map", "card"));

	// changed from there: at once, with what is on its screen
	CHECK(tab_put("{\"call\":\"zl2tdk\",\"ssid\":9,\"freq_mhz\":\"866.0125\",\"power_dbm\":14,\"beacon_text\":\"  On the {boat|~ \",\"beacon_min\":10}") == 0);
	CHECK(!strcmp(S.call, "ZL2TDK") && S.ssid == 9 && S.freq_hz == 866012500u && S.power_dbm == 14 && !strcmp(S.beacon_text, "On the boat") && S.beacon_min == 10);
	const bool wx = kestrel_send_wx();
	snprintf(v, sizeof(v), "{\"calling\":%d,\"top\":%d,\"trim_ppm\":-1.25,\"track_m\":25,\"beacon_wx\":%s}", TL_L_FSK100K, tl_ladder[TL_LADDER_FAST + 1], wx ? "false" : "true");
	CHECK(tab_put(v) == 0 && S.calling == TL_L_FSK100K && S.top == tl_ladder[TL_LADDER_FAST + 1] && S.trim_cppm == -125 && kestrel_send_wx() != wx);
	nav_view_t nv;
	navigate_poll(hw_ms());
	navigate_view(&nv);
	CHECK(nv.set.log_m == 25);
	CHECK(tab_put("{\"brightness\":5,\"night\":true,\"kb_light\":true,\"beep\":false,\"volume\":9}") == 0);
	CHECK(S.brightness == 5 && sim_light == 5 && S.night && S.kb_light == 127 && sim_kb_light == 127 && !S.beep_msg && VOICE.volume == 9);
	run(100);
	shot("t3_night");
	// when its screen goes out; and what is for the eye puts that on
	r = own_row(tab_read(0), "screen_off");
	CHECK(js_is(r, "name", "Screen off after") && js_is(r, "kind", "choice") && js_int(r, "value") == ui_off() && ui_off() == UI_OFF_N - 1 && js_count(js_get(r, "options")) == UI_OFF_N);
	CHECK(tab_put("{\"screen_off\":2}") == 0 && ui_off() == 2 && js_int(own_row(tab_read(0), "screen_off"), "value") == 2 && tab_put("{\"screen_off\":6}") == 1 && ui_off() == 2);
	run(61000);
	CHECK(ui_out() && sim_screen_off && tab_put("{\"beep\":true}") == 0 && ui_out() && tab_put("{\"beep\":false}") == 0);
	CHECK(tab_put("{\"brightness\":6}") == 0 && !ui_out() && sim_light == 6 && !sim_screen_off && tab_put("{\"brightness\":5}") == 0);
	run(61000);
	CHECK(ui_out() && tab_put("{\"screen_off\":5}") == 0 && !ui_out() && ui_off() == UI_OFF_N - 1);
	// what it can't be is refused, each with its reason, and the rest goes in; what isn't a setting is left out
	CHECK(tab_put("{\"call\":\"ZL\",\"ssid\":16,\"freq_mhz\":\"869.5\",\"power_dbm\":30,\"calling\":0,\"top\":250,\"beacon_min\":3,\"brightness\":0,\"deck\":3,\"volume\":4}") == 9);
	CHECK(strstr(tab_why, "864.25 to 867.75 or 915.25 to 927.75 MHz") && VOICE.volume == 4 && !strcmp(S.call, "ZL2TDK") && S.ssid == 9 && S.freq_hz == 866012500u);
	CHECK(S.power_dbm == 14 && S.brightness == 5 && S.calling == TL_L_FSK100K && app_deck() == DECK_900);
	CHECK(tab_put("{\"call\":\"ZL2TDKLONG\",\"freq_mhz\":true,\"contrast\":2,\"version\":\"9\"}") == 2);
	CHECK(tab_put("[1,2]") < 0 && tab_put("{\"ssid\":}") < 0 && tab_put("{}") == 0 && tab_put("{\"night\":false,\"kb_light\":false}") == 0 && !S.night && !S.kb_light);
	// to the other kind and back, with a frequency of that band in the same breath; and tried on 70 cm
	CHECK(tab_put("{\"freq_mhz\":\"433.9\",\"deck\":0}") == 0 && app_deck() == DECK_433 && S.freq_hz == 433900000u && S.calling == TL_L_SHARED);
	j = tab_read(0);
	CHECK(js_is(j, "radio", "SX1262, 433 MHz") && js_true(js_get(j, "dm32")) && js_count(js_get(j, "freq_ranges")) == 1 && js_count(js_get(j, "callings")) == 6);
	CHECK(tab_put("{\"deck\":2}") == 0 && app_bench() && S.freq_hz == 432650000u && now_is(tab_read(1), "On 70 cm", "-9 dBm"));
	CHECK(js_is(tab_read(0), "radio", "SX1262, 865 MHz"));
	CHECK(tab_put("{\"deck\":1,\"freq_mhz\":\"926.5\"}") == 0 && app_deck() == DECK_900 && S.freq_hz == 926500000u && S.calling == TL_L_LORA7);
	// the APRS page's three, which it changes another way
	CHECK(ASK(0x11, &n, 5, 3, 7, 0, 0, 0) == 0 && S.ssid == 7 && ASK(0x11, &n, 5, 3, 99, 0, 0, 0) != 0 && S.ssid == 7);
	uint8_t aprs[6] = { 5, 29 };
	w32(aprs + 2, 865000000u);
	CHECK(ask(0x11, aprs, 6, &n) == 0 && S.freq_hz == 865000000u);
	w32(aprs + 2, 432650000u);
	CHECK(ask(0x11, aprs, 6, &n) != 0 && S.freq_hz == 865000000u);
	CHECK(ASK(0x11, &n, 5, 27, 0, 0, 0, 0) == 0 && kestrel_send_wx() && ASK(0x11, &n, 5, 27, 1, 0, 0, 0) == 0 && !kestrel_send_wx());
	// kept: a start later it is all there
	const settings_t was = S;
	start();
	CHECK(!memcmp(&S, &was, sizeof(S)) && D.asked && D.tablet == TABLET_KEEP && VOICE.volume == 4);

	// the weather that the tablet's Kestrel gives it; not once the tablet has gone
	weather_t w;
	CHECK(ASK(0x70, &n, 2, 1) == 0);
	run(100);
	static const char line[] = "$WIMDA,30.0594,I,1.0180,B,14.5,C,,,72.0,,9.5,C,,T,,M,,N,,M*";
	unsigned cs = 0;
	for (const char *p = line + 1; *p != '*'; p++)
		cs ^= (unsigned char)*p;
	snprintf(v, sizeof(v), "%s%02X\r\n", line, cs);
	cable_feed(CABLE_USB, (const uint8_t *)v, strlen(v));
	CHECK(weather_local(&w, hw_ms()) && w.temp_c10 == 145 && w.press_hpa10 == 10180);
	ui_home();
	scr_settings_open();
	CHECK(!strcmp(row_at(row_of("Tablet or Pi")).value, "on USB"));
	shot("t4_settings");
	open_row("Tablet or Pi");
	CHECK(on("Tablet or Pi") && !strcmp(row_at(0).value, "a tablet is on it") && !strcmp(row_at(row_of("Keep what comes for it")).value, "On"));
	shot("t5_page");
	open_row("How it works");
	shot("t6_how");
	key(K_OK);

	// it goes: what comes from now on waits for it, unless that is turned off
	run((int)CABLE_AWAY_MS + 500);
	CHECK(!cable_there() && !weather_local(&w, hw_ms()));
	cable_on_deliver("ZL2XYZ-9", "ZL0TST-7", TL_PT_TEXT, (const uint8_t *)"Kettle on?", 10, TL_L_FSK15K, -80);
	cable_on_deliver("ZL2XYZ-9", "ZL0TST-7", TL_PT_FILE, (const uint8_t *)"x", 1, TL_L_FSK15K, -80);
	cable_on_deliver("ZL2BBS", "ZL0TST-7", TL_PT_MAIL, (const uint8_t *)"m", 1, TL_L_FSK15K, -80);	// (mail is a conversation with one that is there)
	run(300);
	CHECK(cable_held() == 2 && !strcmp(row_at(0).value, "nothing on it") && !strcmp(row_at(row_of("Waiting for it")).value, "2"));
	shot("t7_waiting");
	open_row("Keep what comes for it");
	CHECK(!board_keeps() && D.tablet == TABLET_DONT);
	cable_on_deliver("ZL2XYZ-9", "ZL0TST-7", TL_PT_TEXT, (const uint8_t *)"Hello?", 6, TL_L_FSK15K, -80);
	CHECK(cable_held() == 2);
	open_row("Keep what comes for it");
	CHECK(board_keeps());
	key(K_BKSP);
	CHECK(on("Settings") && !strcmp(row_at(row_of("Tablet or Pi")).value, "2 wait for it"));
	// back again: it gets them, the oldest first
	CHECK(ASK(0x2F, &n, 21, 0, 0, 0, 0) == 0 && ans[0] == 2 && ans[5] == TL_PT_TEXT && u32(ans + 13) == 10);
	const uint32_t seq1 = u32(ans + 1);
	uint8_t take[9] = { 22 };
	w32(take + 1, seq1);
	CHECK(ask(0x2F, take, 9, &n) == 0 && n == 10 && !memcmp(ans, "Kettle on?", 10));
	uint8_t next[5] = { 21 };
	w32(next + 1, seq1);
	CHECK(ask(0x2F, next, 5, &n) == 0 && ans[0] == 1 && ans[5] == TL_PT_FILE);
	w32(next + 1, seq1 + 1);
	CHECK(ask(0x2F, next, 5, &n) == 0 && ans[0] == 0 && cable_held() == 0);

	// switched off from there: the answer, which says how it is switched on again, is out before it goes
	CHECK(ASK(0x70, &n, 5, 1) != 0 && !sim_gone);
	static const char again[] = "Press the trackball to switch it on again.";
	CHECK(ASK(0x70, &n, 5) == 0 && n == sizeof(again) - 1 && !memcmp(ans, again, n));
	run(900);
	CHECK(!sim_gone);
	run(300);
	CHECK(sim_gone == 1);
	run(3000);
	CHECK(sim_gone == 1);
	ui_home();
}

// A tablet with no cable in (main/cable_ble.c, stood in for here by ble_host.c): its pages, its settings, and what is asked that way
static void test_bluetooth(void)
{
	size_t n;
	js_t j, bt;
	start();
	// off, until somebody turns it on
	run((int)CABLE_AWAY_MS + 500);
	CHECK(!cable_there() && !sim_ble.on);
	j = tab_read(0);
	bt = js_get(j, "bt");
	CHECK(bt.n && !js_true(js_get(bt, "on")) && !js_true(js_get(bt, "up")) && js_is(bt, "name", "Tropo T-Deck 1A2B") && !js_get(bt, "code").n && js_int(bt, "paired") == 0);
	CHECK(own_row(j, "bt_on").n && !js_true(js_get(own_row(j, "bt_on"), "value")));
	run((int)CABLE_AWAY_MS + 500);
	ui_home();
	scr_settings_open();
	CHECK(!strcmp(row_at(row_of("Tablet or Pi")).value, "not connected"));
	open_row("Tablet or Pi");
	CHECK(on("Tablet or Pi") && !strcmp(row_at(1).label, "Bluetooth") && !strcmp(row_at(1).value, "Off") && !row_at(row_of("Forget the tablets")).value[0]);
	shot("b1_page");
	open_row("Bluetooth");
	CHECK(sim_ble.on && !sim_ble.open && !strcmp(row_at(1).value, "On"));
	open_row("Bluetooth");
	CHECK(!sim_ble.on);
	// to pair one turns it on by itself; the code is on the page, and nobody can pair any more once that is closed (a menu over it closes nothing)
	run(3000);
	open_row("Pair a tablet");
	CHECK(on("Pair a tablet") && sim_ble.on && sim_ble.open);
	shot("b2_code");
	ui_set_off(2);				// (it stays on for as long as there is a code to be read)
	run(100000);
	CHECK(!ui_out() && sim_ble.open);
	sim_ble.open = false;
	run(61000);
	CHECK(ui_out());
	key(K_OK);
	CHECK(!ui_out() && on("Pair a tablet") && !sim_ble.open);
	key(K_OK);
	CHECK(sim_ble.open);
	ui_set_off(UI_OFF_N - 1);
	key(K_OK);
	CHECK(on("Pair a tablet") && sim_ble.open);
	key(K_MENU);
	run(300);
	CHECK(sim_ble.open);
	key(K_BKSP);
	sim_ble.open = false;			// two minutes later
	run(300);
	shot("b3_run_out");
	key(K_OK);
	CHECK(sim_ble.open);
	key(K_BKSP);
	run(100);
	CHECK(on("Tablet or Pi") && !sim_ble.open && sim_ble.on);
	// one is let in
	run(3000);
	open_row("Pair a tablet");
	sim_ble.there = true;
	sim_ble.open = false;
	sim_ble.paired = 1;
	run(300);
	shot("b4_paired");
	key(K_OK);
	CHECK(on("Tablet or Pi") && !strcmp(row_at(1).value, "connected") && !strcmp(row_at(row_of("Forget the tablets")).value, "1"));
	// ... and asks: by Bluetooth, by the cable, by both
	cable_init(CABLE_BLE, came);
	by = CABLE_BLE;
	CHECK(ask(0x01, "air", 3, &n) == 0 && n == 3 && ask(0x02, NULL, 0, &n) == 0);
	run(100);
	CHECK(cable_there() && cable_there_by(CABLE_BLE) && !cable_there_by(CABLE_USB));
	ui_home();
	shot("b5_home");
	scr_settings_open();
	CHECK(!strcmp(row_at(row_of("Tablet or Pi")).value, "by Bluetooth"));
	bt = js_get(tab_read(0), "bt");
	CHECK(js_true(js_get(bt, "on")) && js_true(js_get(bt, "up")) && js_true(js_get(bt, "there")) && js_int(bt, "paired") == 1);
	CHECK(tab_put("{\"brightness\":7}") == 0 && S.brightness == 7);
	by = CABLE_USB;
	CHECK(ask(0x01, "usb", 3, &n) == 0);
	run(100);
	CHECK(cable_there_by(CABLE_BLE) && cable_there_by(CABLE_USB) && !strcmp(row_at(row_of("Tablet or Pi")).value, "on USB"));
	// a tablet on the cable has it say its code there, and nobody types anything
	sim_ble.there = false;
	CHECK(tab_put("{\"bt_on\":false}") == 0 && !sim_ble.on && tab_put("{\"bt_pair\":true}") == 0 && sim_ble.on && sim_ble.open);
	CHECK(js_is(js_get(tab_read(0), "bt"), "code", "048213"));
	run(1000);
	CHECK(sim_ble.open);			// (the page was not open: that it isn't ends nothing)
	CHECK(tab_put("{\"bt_pair\":false}") == 0 && !sim_ble.open && sim_ble.on);
	CHECK(tab_put("{\"bt_on\":7,\"bt_pair\":\"yes\"}") == 0 && sim_ble.on && !sim_ble.open);
	// it was left off after two crashes: turning it on tries it again
	sim_ble.crashed = true;
	sim_ble.up = false;
	ui_home();
	scr_tablet_open();
	CHECK(!strcmp(row_at(1).value, "left off: crashed"));
	open_row("Pair a tablet");
	CHECK(!sim_ble.crashed && sim_ble.open);
	key(K_BKSP);
	// forgotten, when that is meant
	open_row("Forget the tablets");
	CHECK(on("Are you sure?") && sim_ble.paired == 1);
	key(K_DOWN);
	key(K_OK);
	CHECK(on("Tablet or Pi") && sim_ble.paired == 0);
	cable_ble_set(false);
	cable_unplugged(CABLE_BLE);
	cable_unplugged(CABLE_USB);
	run(100);
	ui_home();
}

// Anything at all for its settings: nothing is ever put where it can't be
static void test_any_settings(void)
{
	static char v[1024];
	static const char *const names[] = { "call", "ssid", "freq_mhz", "power_dbm", "radio_on", "calling", "top", "beacon_min", "beacon_text", "trim_ppm", "track_m",
					     "beacon_wx", "deck", "brightness", "screen_off", "night", "kb_light", "beep", "volume", "keep", "own", "x", "bt_on", "bt_pair" };
	int took = 0;
	srand(29);
	for (int i = 0; i < 6000; i++) {
		size_t o = 1;
		v[0] = '{';
		for (int q = 1 + rand() % 5; q > 0; q--) {
			o += (size_t)snprintf(v + o, sizeof(v) - o, "\"%s\":", names[(unsigned)rand() % (sizeof(names) / sizeof(names[0]))]);
			switch (rand() % 9) {
			case 0: o += (size_t)snprintf(v + o, sizeof(v) - o, rand() % 2 ? "true" : "false"); break;
			case 1: o += (size_t)snprintf(v + o, sizeof(v) - o, "\"%c%c%c%c\"", 'A' + rand() % 26, '0' + rand() % 10, rand() % 3 ? 'x' : '-', "7 .a"[rand() % 4]); break;
			case 2: o += (size_t)snprintf(v + o, sizeof(v) - o, "%d.%02d", rand() % 1000 - 100, rand() % 100); break;
			case 3: o += (size_t)snprintf(v + o, sizeof(v) - o, "%d", (int)((unsigned)rand() << 8 ^ (unsigned)rand())); break;
			case 4: o += (size_t)snprintf(v + o, sizeof(v) - o, "[%d,{\"id\":null}]", rand() % 9); break;
			case 5: o += (size_t)snprintf(v + o, sizeof(v) - o, "\"43%d.%03d\"", rand() % 12, rand() % 1000); break;
			case 6: o += (size_t)snprintf(v + o, sizeof(v) - o, "\"%d.%03d\"", 860 + rand() % 70, rand() % 1000); break;
			default: o += (size_t)snprintf(v + o, sizeof(v) - o, "%d", rand() % 40 - 3); break;
			}
			v[o++] = q > 1 ? ',' : '}';
		}
		if (rand() % 20 == 0)
			o -= 1 + (size_t)rand() % (o / 2);
		v[o] = 0;
		took += tab_put(v) >= 0;
		const size_t len = strlen(S.call);
		const bool in = S.band == BAND_433 ? S.freq_hz >= 430000000u && S.freq_hz <= 440000000u : app_bench() ? S.freq_hz >= 430000000u && S.freq_hz <= 440000000u :
				(S.freq_hz >= 864250000u && S.freq_hz <= 867750000u) || (S.freq_hz >= 915250000u && S.freq_hz <= 927750000u);
		const bool ok = len >= 3 && len <= 6 && S.ssid <= 15 && in && freq_ok(S.freq_hz) && S.power_dbm >= hw_rf_min_dbm() && S.power_dbm <= hw_rf_max_dbm() &&
			  calling_levels[calling_index(S.calling)] == S.calling && S.beacon_min <= 30 && strlen(S.beacon_text) < 36 && abs(S.trim_cppm) <= 2000 &&
			  S.brightness >= 1 && S.brightness <= 16 && VOICE.volume >= 1 && VOICE.volume <= VOICE_VOL_MAX && freq_ok(CW.hz) &&
			  (D.tablet == TABLET_KEEP || D.tablet == TABLET_DONT) && tab_read(0).n && tab_read(1).n;
		if (!ok || i == 5999)
			CHECK(ok && took > 4500);
		if (!ok) {
			printf("  after %s\n", v);
			break;
		}
	}
}

// Keys at random on every page, with a tablet asking and changing things meanwhile
static int shake(unsigned seed, int steps)
{
	static const int ks[] = { K_UP, K_DOWN, K_DOWN, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_OK, K_OK, K_BKSP, K_BKSP, K_MENU, ' ', 'a', 'e', '4', '8', '.', '-', 'z' };
	srand(seed);
	start();
	cable_init(CABLE_USB, came);
	for (int i = 0; i < steps; i++) {
		size_t n;
		char v[80];
		sim_key(ks[(unsigned)rand() % (sizeof(ks) / sizeof(ks[0]))]);
		run(50 + rand() % 400);
		voice_step();
		if (rand() % 4 == 0)
			fix(i % 20000);
		switch (rand() % 12) {
		case 0: (void)tab_read(rand() % 2); break;
		case 1:
			snprintf(v, sizeof(v), "{\"%s\":%d}", ((const char *const[]){ "deck", "brightness", "volume", "ssid" })[rand() % 4], rand() % 17);
			(void)tab_put(v);
			break;
		case 2: (void)ASK(0x2F, &n, 0, 2); break;
		case 3: cable_unplugged(CABLE_USB); break;
		case 4: heard:
			aprs_on_deliver("ZL2XYZ-9", "ZL0TST-7", TL_PT_TEXT, (const uint8_t *)"Kettle on?", 10, TL_L_FSK15K, -80);
			break;
		case 5: if (rand() % 20 == 0) goto heard; break;
		case 6:
			heard(((const char *const[]){ "ZL1DMR-7", "ZL2TDK-9", "ZL2XYZ-9", "ZL2BBB-7" })[rand() % 4],
			      ((const char *const[]){ "=3911.40S/17535.70E[On the tops", "@201930z3910.50S/17534.50E_090/005g010t059r000p000h65b10132", ":ZL0TST-7 :Tea on{12",
						      ">nothing to say" })[rand() % 4], -60 - rand() % 60, rand() % 2 ? TL_L_SHARED : TL_L_FSK15K);
			break;
		default: break;
		}
		if (rand() % 400 == 0)
			start();
		wspr_poll();		// (what the loop does next: until then it says what it did before)
		if (!freq_ok(S.freq_hz) || calling_levels[calling_index(S.calling)] != S.calling || (BAND_900 && sim_wspr_jobs != 0 && WS.state != WSPR_ST_OFF && WS.state != WSPR_ST_SENDING)) {
			printf("shake %u: wrong after %d keys: %lu Hz, T-Deck %d, calling level %d, WSPR %d with %d sent, on %s\n", seed, i, (unsigned long)S.freq_hz,
			       app_deck(), S.calling, WS.state, sim_wspr_jobs, ui_top() && ui_top()->title ? ui_top()->title : "a page with no title");
			return 1;
		}
	}
	printf("shake %u: %d keys, nothing wrong\n", seed, steps);
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	sim_ms = 5000;
	sim_sd = "/tmp/tdeck-test";
	(void)!system("rm -rf /tmp/tdeck-test && mkdir -p /tmp/tdeck-test");
	tnb_glue_init();
	app_navigate_init();
	gps_start();
	chatting_start();
	net_boot();
	if (argc > 3 && !strcmp(argv[1], "--shake"))
		return shake((unsigned)atoi(argv[2]), atoi(argv[3]));
	if (argc > 1)
		pics = argv[1];
	ui_set_off(UI_OFF_N - 1);		// (the screen stays on: test_ui.c has its going out)
	test_first_start();
	test_home();
	test_radio_page();
	test_wspr();
	test_tablet();
	test_bluetooth();
	test_any_settings();
	ui_set_off(UI_OFF_N - 1);
	key('q');
	test_stations();
	tl_link_free(&LINK);
	printf("deck: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
