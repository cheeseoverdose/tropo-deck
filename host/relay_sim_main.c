// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The relay (../main/relay) on a computer: its settings, what it passes on between two radios that it hears, and its screen, by pressing its
// one button. What is wrong is said, and the program ends with 1. host/build/relay-shots/*.ppm are its pages (make -C host relay-shots makes
// PNGs of them)
#include "relay.h"
#include "net.h"
#include "oled.h"
#include "tb_settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SHOTS "build/relay-shots"
extern uint32_t sim_ms;
extern const char *sim_flash;
extern int sim_bat_mv, sim_ap_on_it, sim_ap_again;
extern bool sim_led, sim_ap_broken;
extern wifi_net_t sim_nets[8];
extern int sim_nnets;
extern char sim_net_pw[65];
void sim_key(int k);
bool tnb_glue_init(void);

static int checks, fails;
static void check(bool ok, const char *what)
{
	checks++;
	fails += !ok;
	printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

// ---- Two radios, each on its own, that only the relay hears ---------------------------------------------------------------------------------
static tl_link_t A, B;
static int got_a, got_b;
static char last_b[300];
static void deliver(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *d, uint32_t len, uint8_t level, int rssi)
{
	(void)src; (void)dst; (void)ptype; (void)level; (void)rssi;
	if (ctx == &A) {
		got_a++;
		return;
	}
	got_b++;
	memcpy(last_b, d, len < sizeof(last_b) ? len : sizeof(last_b) - 1);
	last_b[len < sizeof(last_b) ? len : sizeof(last_b) - 1] = 0;
}
static int ended;
static void status(void *ctx, int h, int state, uint32_t done, uint32_t total, uint8_t level)
{
	(void)ctx; (void)h; (void)done; (void)total; (void)level;
	if (state == TL_ST_DELIVERED || state == TL_ST_FAILED || state == TL_ST_SENT)
		ended = state;
}
static uint32_t rand_cb(void *c) { (void)c; return (uint32_t)rand(); }

// A burst of one of the three: the others who hear it have it, in its time
static void on_air(tl_link_t *from, const tl_tx_t *tx)
{
	tl_link_t *const to[2] = { from == &LINK ? &A : &LINK, from == &LINK ? &B : NULL };
	static uint8_t hdr[2][TL_HDR_LEN], blk[255];
	uint8_t nblk = tx->nblk, blen = tx->blen, level = tx->level;
	static uint8_t all[TL_MAX_BLK][255];
	for (unsigned i = 0; i < nblk; i++)
		memcpy(all[i], tx->blk[i], blen);
	bool takes[2] = { false, false };
	for (int k = 0; k < 2; k++)
		memcpy(hdr[k], tx->hdr, TL_HDR_LEN);
	sim_ms += tl_hdr_airtime_us(tx->calling) / 1000u;
	tl_rxplan_t plan;
	for (int k = 0; k < 2 && to[k]; k++)
		takes[k] = tl_link_rx_header(to[k], hdr[k], NULL, -97 + 3 * k, sim_ms, &plan);
	for (unsigned i = 0; i < nblk; i++) {
		sim_ms += tl_airtime_us(level, blen, 0) / 1000u;
		for (int k = 0; k < 2 && to[k]; k++)
			if (takes[k]) {
				memcpy(blk, all[i], blen);
				tl_link_rx_block(to[k], blk, NULL, -97 + 3 * k, sim_ms);
			}
	}
	for (int k = 0; k < 2 && to[k]; k++)
		if (takes[k])
			tl_link_rx_end(to[k], sim_ms);
	tl_link_tx_done(from, sim_ms);
}

static void run(uint32_t ms)
{
	for (const uint32_t until = sim_ms + ms; (int32_t)(sim_ms - until) < 0; sim_ms += 5) {
		tl_link_t *const l[3] = { &LINK, &A, &B };
		for (int i = 0; i < 3; i++) {
			tl_tx_t *tx;
			if (tl_link_poll(l[i], sim_ms, &tx))
				on_air(l[i], tx);
		}
		rl_screens_poll();
	}
}

static void radio(tl_link_t *l, const char *call)
{
	tl_cfg_t c = { .top = TL_L_FSK15K, .calling = TL_L_LORA7, .ctx = l, .deliver = deliver, .status = status, .rand32 = rand_cb };
	snprintf(c.mycall, sizeof(c.mycall), "%s", call);
	tl_link_init(l, &c);
}

// ---- Its screen --------------------------------------------------------------------------------------------------------------------------------
static int shots;
static void shot(const char *name)
{
	char p[160];
	sim_ms += 1100;
	if (shots)			// (the first is what it starts with)
		rl_screens_poll();
	snprintf(p, sizeof(p), SHOTS "/%02d_%s.ppm", ++shots, name);
	FILE *f = fopen(p, "wb");
	const int k = 4;
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", OLED_W * k, OLED_H * k);
	for (int y = 0; y < OLED_H * k; y++)
		for (int x = 0; x < OLED_W * k; x++) {
			const bool lit = hw_oled_fb()[(y / k) * OLED_W + x / k], gap = x % k == k - 1 || y % k == k - 1;
			static const unsigned char c[3][3] = { { 10, 12, 16 }, { 90, 110, 130 }, { 205, 232, 255 } };
			fwrite(c[!lit ? 0 : gap ? 1 : 2], 1, 3, f);
		}
	fclose(f);
}

static void key(int k)
{
	sim_key(k);
	sim_ms += 100;
	rl_screens_poll();
}

static void places(void)
{
	static const struct { const char *in, *out; } is[] = {
		{ "-37.78701, 175.27930", "-37.78701, 175.27930" }, { " -37.78701 175.2793 ", "-37.78701, 175.27930" },
		{ "37.78701 S, 175.27930 E", "-37.78701, 175.27930" }, { "S37.78701 E175.27930", "-37.78701, 175.27930" },
		{ "37.78701\xC2\xB0S 175.27930\xC2\xB0" "E", "-37.78701, 175.27930" }, { "51.5,-0.12", "51.50000, -0.12000" }, { "0,0", "0.00000, 0.00000" },
		{ "-90, 180", "-90.00000, 180.00000" }, { "", "" }, { "  ", "" },
	};
	static const char *const isnt[] = { "here", "-37.78701", "-91, 175", "-37, 181", "-37.7 S, 175.2", "-37.78701, 175.27930, 12", "37.7 E, 175.2 S", "nan, 5",
					    "-37.78701,", ",", "1e400, 2", "S S37, 175" };
	char b[40];
	for (unsigned i = 0; i < sizeof(is) / sizeof(is[0]); i++) {
		char s[120];
		const bool ok = relay_set_place(is[i].in);
		relay_place_text(b, sizeof(b));
		snprintf(s, sizeof(s), "\"%s\" is \"%s\"", is[i].in, b);
		check(ok && !strcmp(b, is[i].out), s);
	}
	relay_set_place("-37.78701, 175.27930");
	for (unsigned i = 0; i < sizeof(isnt) / sizeof(isnt[0]); i++) {
		char s[120];
		const bool ok = relay_set_place(isnt[i]);
		relay_place_text(b, sizeof(b));
		snprintf(s, sizeof(s), "\"%s\" isn't a place, and the one it had stays", isnt[i]);
		check(!ok && !strcmp(b, "-37.78701, 175.27930"), s);
	}
	relay_set_place("");
}

int main(void)
{
	static char dir[] = "/tmp/relay-sim-XXXXXX";
	if (!mkdtemp(dir))
		return 1;
	sim_flash = dir;
	mkdir("build", 0755);
	mkdir(SHOTS, 0755);
	srand(7);
	settings_load();
	tb_settings_load();
	relay_load();
	printf("As it comes\n");
	char me[TL_CALL_LEN], b[80];
	app_mycall(me);
	check(!strcmp(me, "RELAY1") && S.freq_hz == 865000000u && S.calling == TL_L_LORA7 && S.power_dbm == 22 && S.beacon_min == 10 && S.radio_on, "a name, 865 MHz, LoRa SF7, 22 dBm, a beacon every 10 minutes");
	check(P.passes && P.ap && !P.placed && strlen(P.ap_pw) == 8 && strspn(P.ap_pw, "0123456789") == 8, "it passes things on, and its Wi-Fi is on, with eight digits for a password");
	const relay_cfg_t first = P;
	relay_load();
	check(!memcmp(&first, &P, sizeof(P)), "and has the same password at the next start");
	check(freq_ok(864250000u) && freq_ok(867750000u) && !freq_ok(864200000u) && !freq_ok(868000000u) && !freq_ok(915500000u) && !freq_ok(925900000u) && !freq_ok(432650000u),
	      "only where nobody needs a licence");
	check(!relay_set_ap_pw("1234567") && !relay_set_ap_pw("") && relay_set_ap_pw("correct horse battery staple, and then some more of it to be sure") == false &&
	      relay_set_ap_pw("correct horse") && sim_ap_again == 1 && relay_set_ap_pw("correct horse") && sim_ap_again == 1, "a password of 8 to 63 letters, and the Wi-Fi starts again once for it");
	snprintf(P.ap_pw, sizeof(P.ap_pw), "40718223");
	printf("Where it stands\n");
	places();

	tnb_glue_init();
	navigate_init(hw_ms());
	weather_init();
	app_wx_sources();
	gps_start();
	aprs_start();
	radio_start();
	radio(&A, "ZL1ABC-7");
	radio(&B, "ZL2XYZ-7");
	rl_splash("Starting");
	shot("start");
	key(K_NEXT);
	while (shots < 2)		// (round to the first page)
		for (int i = 0; i < 3; i++) {
			key(K_NEXT);
			if (i == 2)
				shot("nothing_yet");
		}

	printf("It says that it is there\n");
	nav_view_t v;
	app_where(&v);
	check(!v.fix, "nobody has said where it stands");
	aprs_beacon_now();
	run(4000);
	check(got_a == 1 && got_b == 1 && strstr(last_b, ">Relay 3.91V") && BCN.sent == 1, "what it is and its battery, to both");
	check(tl_link_relay_near(&A, sim_ms) && !strcmp(A.relay_call, "RELAY1"), "and they know that it is a relay");
	relay_set_place("-37.78701, 175.27930");
	app_where(&v);
	check(v.fix && v.pos.lat == -377870100 && v.pos.lon == 1752793000, "then somebody says it");
	aprs_beacon_now();
	run(4000);
	check(got_b == 2 && strstr(last_b, "!/") && strstr(last_b, "#") && strstr(last_b, "Relay 3.91V"), "and it is on their maps, as a repeater");

	printf("It passes on\n");
	const int a0 = got_a, b0 = got_b;
	check(tl_link_send(&A, TL_CALL_ALL, TL_PT_AX25, (const uint8_t *)"to everybody", 12, false, sim_ms) > 0, "");
	sim_led = false;
	bool blinked = false;
	for (int i = 0; i < 800; i++) {
		run(5);
		blinked |= sim_led;
	}
	relay_view_t w;
	relay_view(&w);
	check(got_b == b0 + 1 && got_a == a0 && w.all == 1 && w.one == 0 && blinked, "what is for everybody, and its light says so");
	relay_who(b, sizeof(b), &w.last);
	check(!strcmp(b, "ZL1ABC-7 > all"), b);
	tl_link_send(&A, "ZL2XYZ-7", TL_PT_TEXT, (const uint8_t *)"for one of them", 15, true, sim_ms);
	ended = 0;
	run(8000);
	relay_view(&w);
	check(got_b == b0 + 2 && ended == TL_ST_DELIVERED && w.one == 1 && w.back == 1, "what is for one of them, and the answer to it");
	relay_who(b, sizeof(b), &w.last);
	check(!strcmp(b, "ZL2XYZ-7 > ZL1ABC-7"), b);
	tl_link_send(&B, "RELAY1", TL_PT_AX25, (const uint8_t *)"its own", 7, true, sim_ms);
	run(5000);
	relay_view(&w);
	check(w.one == 1 && w.back == 1, "but not what is for itself");
	tl_peer_t p[4];
	check(relay_heard(p, 4) == 2 && !strcmp(p[0].call, "ZL2XYZ-7") && !strcmp(p[1].call, "ZL1ABC-7") && p[0].rssi == -97, "it hears two, the last one first");
	check(relay_heard(p, 1) == 1 && !strcmp(p[0].call, "ZL2XYZ-7"), "... and the last one alone where there is room for one");

	shot("relay");
	key(K_OK);
	shot("beacon_sent");
	run(4000);
	key(K_NEXT);
	shot("it_hears");
	sim_ap_on_it = 2;
	key(K_NEXT);
	shot("its_wifi");
	snprintf(P.ap_pw, sizeof(P.ap_pw), "correct horse battery staple, all of it");
	shot("its_wifi_long");
	snprintf(P.ap_pw, sizeof(P.ap_pw), "40718223");
	key(K_OK);
	check(!P.ap && !relay_ap_up(), "its button turns its Wi-Fi off");
	shot("its_wifi_off");
	key(K_OK);
	check(P.ap, "and on");
	sim_ap_broken = true;
	shot("its_wifi_broken");
	sim_ap_broken = false;
	key(K_NEXT);
	shot("about");			// (your Wi-Fi isn't on: it has no page)
	key(K_OK);
	check(T.flip, "its button turns the screen over");
	key(K_OK);
	check(!T.flip, "and back");
	key(K_NEXT);

	printf("Your Wi-Fi as well\n");
	sim_nets[sim_nnets++] = (wifi_net_t){ "Hill Road", -61, WA_WPA2 };
	snprintf(sim_net_pw, sizeof(sim_net_pw), "over the hills");
	net_keep("Hill Road", "over the hills");
	for (int i = 0; i < 300; i++) {
		sim_ms += 50;
		net_poll();
	}
	check(net_up() && relay_wifi_net(), "it is on it");
	key(K_NEXT);
	key(K_NEXT);
	key(K_NEXT);
	shot("your_wifi");
	key(K_OK);
	for (int i = 0; i < 20; i++) {
		sim_ms += 50;
		net_poll();
	}
	check(!net_up() && relay_wifi_net(), "its button turns that off, and its own stays");

	printf("What is wrong with it\n");
	while (1) {			// (round to the first page again)
		static int n;
		key(K_NEXT);
		if (++n == 2)
			break;
	}
	relay_set_passes(false);
	relay_view(&w);
	check(!w.on && w.all == 0 && !LINK.relay, "told to pass on nothing");
	tl_link_send(&A, TL_CALL_ALL, TL_PT_AX25, (const uint8_t *)"to everybody", 12, false, sim_ms);
	const int b1 = got_b;
	run(5000);
	check(got_b == b1, "it doesn't");
	shot("not_relaying");
	relay_set_passes(true);
	tl_link_send(&A, TL_CALL_ALL, TL_PT_AX25, (const uint8_t *)"to everybody", 12, false, sim_ms);
	run(5000);
	check(got_b == b1 + 1, "and again it does");
	S.radio_on = false;
	shot("radio_off");
	S.radio_on = true;
	R.present = false;
	shot("no_chip");
	R.present = true;
	tl_link_set_call(&A, "RELAY1");
	tl_link_send(&A, TL_CALL_ALL, TL_PT_AX25, (const uint8_t *)"to everybody", 12, false, sim_ms);
	run(5000);
	relay_view(&w);
	check(w.clash, "another radio has its name: it knows");
	shot("name_in_use");
	sim_bat_mv = 0;
	shot("no_battery");

	printf("Its screen goes dark\n");
	T.screen_off = TB_OFF_1M;
	key(K_NEXT);
	sim_ms += 61000;
	rl_screens_poll();
	check(!hw_oled_is_on(), "after a minute");
	const bool was = P.ap;
	key(K_OK);
	check(hw_oled_is_on() && P.ap == was && !T.flip, "a button that is held then only puts it on");
	char cmd[64];
	snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
	if (system(cmd))
		return 1;
	printf("relay: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
