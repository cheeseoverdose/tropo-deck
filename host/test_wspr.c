// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// WSPR (main/wspr.c, main/wspr_svc.c): the message's symbols against sequences the reference encoder produces (the
// first is also the example in the WSPR guide), the callsigns and locators it takes, the tones on the SX1262's
// synthesizer, the slots, and the beacon's schedule with the app's services under it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "wspr_svc.h"

extern uint32_t sim_ms;
extern wspr_job_t sim_wspr_job;
extern int sim_wspr_jobs;
extern bool sim_wspr_refuse;
void ui_dirty_from_task(void) {}

static int checks, fails;
static void check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		fails++;
		printf("  FAIL %s\n", what);
	}
}

static bool same(const uint8_t *sym, const char *want)
{
	for (int i = 0; i < WSPR_SYMBOLS; i++)
		if (sym[i] != want[i] - '0')
			return false;
	return want[WSPR_SYMBOLS] == 0;
}

// The phone's clock set so that the time is t seconds and ms milliseconds since 2000 (no GPS fix here)
static void set_time(uint32_t t, uint32_t ms) { app_time_from_phone((946684800ull + t) * 1000ull + ms); }
static void run(uint32_t ms)
{
	for (uint32_t i = 0; i < ms; i += 100) {
		sim_ms += 100;
		wspr_poll();
	}
}

int main(void)
{
	uint8_t s[WSPR_SYMBOLS], s2[WSPR_SYMBOLS];
	char loc[7], why[64], j[700];

	// ---- The message --------------------------------------------------------------------------------------------
	check(wspr_encode("K1ABC", "FN42", 37, s) &&
	      same(s, "330020001020131222100323133220200032012322002232110233210221321222033030301210212032132003323032203020201023021112330231212221332000010320132222202332323320031222"),
	      "K1ABC FN42 37: the guide's example");
	check(wspr_encode("ZL1ABC", "RF72", 23, s) &&
	      same(s, "330020003002131220100301131222220230232300202030110233210223103222213212323012232032112201303210201002223001021332330011210021332200232302332220222310323302213020"),
	      "ZL1ABC RF72 23");
	check(wspr_encode("Q1TST", "AA00", 0, s) &&
	      same(s, "312020001020111022302123313022200210010302002030312231012001321022233232101230010210112221301210203022023201221130132231010001112200012300332220220110123302231022"),
	      "Q1TST AA00 0: a one-character prefix, the first locator, no power");
	check(wspr_encode("W1AW", "RR99", 60, s) &&
	      same(s, "332222001022313220302101331200020210012120220010312213012001101022013012101010010210130203321210201002001223223330130213210003112220212302312002200130101322033020"),
	      "W1AW RR99 60: a short callsign, the last locator, the most power");
	check(wspr_encode("zl1abc-7", "rf72mq", 23, s2) && wspr_encode("ZL1ABC", "RF72", 23, s) && memcmp(s, s2, sizeof(s)) == 0,
	      "an SSID and a locator's last two characters are left off; case doesn't matter");
	wspr_encode("ZL2BBB", "RE78", 10, s2);
	int syncsame = 1, differ = 0;
	for (int i = 0; i < WSPR_SYMBOLS; i++) {
		syncsame = syncsame && (s[i] & 1) == (s2[i] & 1) && s[i] < 4 && s2[i] < 4;
		differ += s[i] != s2[i];
	}
	check(syncsame && differ > 40, "every message carries the same synchronization bits; its data differ");
	const char *good[] = { "K1ABC", "ZL1ABC", "ZL1ABC-15", "W1AW", "9A1AA", "ZL1A", "K1JT", "3D2AG", "ZL0TDK" };
	const char *bad[] = { "", "ZL", "ZL1", "ZL1ABCD", "ABCDEF", "ZL1AB1", "ZLX1AB", "Z1", "ZL1-7", "K1 ABC", "ZL1A.B", "1234" };
	int ok = 1;
	for (unsigned i = 0; i < sizeof(good) / sizeof(good[0]); i++)
		ok = ok && wspr_call_ok(good[i]);
	check(ok, "the callsigns a WSPR message can carry");
	ok = 1;
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		ok = ok && !wspr_call_ok(bad[i]) && !wspr_encode(bad[i], "RF72", 10, s);
	check(ok, "... and those it can't");
	check(!wspr_encode("ZL1ABC", "RF7", 10, s) && !wspr_encode("ZL1ABC", "SF72", 10, s) && !wspr_encode("ZL1ABC", "RFA2", 10, s) &&
	      !wspr_encode("ZL1ABC", "RF72", 11, s) && !wspr_encode("ZL1ABC", "RF72", 61, s) && !wspr_encode("ZL1ABC", "RF72", -3, s),
	      "a locator that isn't one, a power WSPR has no number for");
	check(wspr_dbm(0) == 0 && wspr_dbm(1) == 0 && wspr_dbm(2) == 3 && wspr_dbm(5) == 7 && wspr_dbm(9) == 10 && wspr_dbm(10) == 10 &&
	      wspr_dbm(20) == 20 && wspr_dbm(22) == 23 && wspr_dbm(32) == 33 && wspr_dbm(-9) == 0 && wspr_dbm(75) == 60,
	      "a power as WSPR states it: the nearest of 0, 3, 7, 10 ...");

	// ---- Locators -----------------------------------------------------------------------------------------------
	wspr_locator(-377870000, 1752790000, loc);
	check(strcmp(loc, "RF72pf") == 0, "Hamilton is RF72pf");
	wspr_locator(515000000, -1250000, loc);
	check(strcmp(loc, "IO91wm") == 0, "London is IO91wm");
	wspr_locator(-900000000, -1800000000, loc);
	check(strcmp(loc, "AA00aa") == 0, "the grid's first corner");
	wspr_locator(900000000, 1800000000, loc);
	check(strcmp(loc, "RR99xx") == 0, "... and its last, kept inside");

	// ---- The tones on a synthesizer's steps ---------------------------------------------------------------------
	int st[4];
	uint32_t worst;
	wspr_tone_steps(953674u, st, &worst);
	printf("  SX1262 (0.954 Hz steps): tones at steps %d %d %d %d, the worst %lu mHz from true\n", st[0], st[1], st[2], st[3],
	       (unsigned long)(worst / 1000u));
	check(st[0] == 0 && st[1] == 2 && st[2] == 3 && st[3] == 5 && worst > 200000u && worst < 270000u,
	      "the SX1262's steps: 0, 2, 3 and 5, within 0.26 Hz of true");
	wspr_tone_steps(WSPR_TONE_UHZ, st, &worst);
	check(st[1] == 1 && st[2] == 2 && st[3] == 3 && worst == 0, "a synthesizer of exactly the spacing: 0 1 2 3");
	wspr_tone_steps(100000u, st, &worst);
	check(st[1] >= 14 && st[1] <= 15 && st[3] == 44 && worst < 50000u, "one with fine steps comes close");

	// ---- Slots --------------------------------------------------------------------------------------------------
	check(wspr_wait_ms(0, 0) == 1000 && wspr_wait_ms(1, 0) == 0 && wspr_wait_ms(1, 1) == 119999 && wspr_wait_ms(119, 500) == 1500 &&
	      wspr_wait_ms(121, 0) == 0 && wspr_wait_ms(60, 0) == 61000 && wspr_wait_ms(0, 999) == 1,
	      "a transmission may start one second into an even minute");
	check(WSPR_TX_MS == 110592u && WSPR_TX_MS < APP_AIR_MAX_MS, "it lasts 110.6 s: inside the owner's limit on the air");

	// ---- The beacon ---------------------------------------------------------------------------------------------
	settings_load();
	S.radio_on = true;
	snprintf(S.call, sizeof(S.call), "ZL1ABC");
	S.ssid = 7;
	radio_start();
	aprs_start();
	wspr_start();
	check(W.every_min == 0 && W.audio_hz == 1500 && W.drift_hz == 0 && W.power_dbm <= 20 && wspr_hz() == 432301500u,
	      "as it comes: off, 432.301500 MHz, low power");
	run(5000);
	check(WS.state == WSPR_ST_OFF && sim_wspr_jobs == 0, "off: nothing is sent");
	check(wspr_set("every", "4", why, sizeof(why)) && W.every_min == 4, "every 4 minutes: one slot in two");
	run(1000);
	check(WS.state == WSPR_ST_WAITING && strstr(WS.why, "No time yet") && sim_wspr_jobs == 0, "no time yet: it waits and says so");
	// 2026-12-22 03:00:10 UTC: seconds since 2000 = a multiple of 120, plus 10
	uint32_t base = 851223600u - 851223600u % 120u;
	set_time(base + 10, 0);
	run(125000);
	check(sim_wspr_jobs == 0 && strstr(WS.why, "No position"), "no GPS fix and no locator: slots are passed up, and why");
	check(wspr_set("loc", "rf72PF", why, sizeof(why)) && strcmp(W.loc, "RF72pf") == 0, "a locator set by hand, as typed");
	uint32_t t, ms;
	int before = sim_wspr_jobs;
	for (int i = 0; i < 3000 && sim_wspr_jobs == before; i++)
		run(100);
	app_time_ms(&t, &ms);
	check(sim_wspr_jobs == before + 1, "the beacon hands the radio a transmission");
	uint32_t until = sim_wspr_job.start_ms - sim_ms;
	check(until > 1000 && until <= 1500 && wspr_wait_ms(t, ms) == until, "... a second and a half before its slot, to start on it");
	uint32_t slot = (t + 2) / 120u;
	wspr_encode("ZL1ABC", "RF72", wspr_dbm(W.power_dbm), s);
	check(memcmp(sim_wspr_job.sym, s, sizeof(s)) == 0 && sim_wspr_job.hz == 432301500u && sim_wspr_job.power_dbm == W.power_dbm,
	      "... this radio's callsign, locator and power, on the WSPR frequency");
	snprintf(why, sizeof(why), "ZL1ABC RF72 %d", wspr_dbm(W.power_dbm));
	check(strcmp(WS.msg, why) == 0 && WS.state == WSPR_ST_READY && WS.why[0] == 0, "the screen has the message and that it is ready");
	// the radio task sends it
	run(until);
	R.wspr_sym = 1;
	run(500);
	check(WS.state == WSPR_ST_SENDING, "while the radio sends, the beacon says sending");
	run(WSPR_TX_MS);
	R.wspr_sym = 0;
	R.wspr_count++;
	run(1000);
	check(WS.sent == 1 && WS.state == WSPR_ST_WAITING, "then one is counted as sent, and it waits for its next slot");
	before = sim_wspr_jobs;
	for (int i = 0; i < 3000 && sim_wspr_jobs == before; i++)
		run(100);
	app_time_ms(&t, &ms);
	check(sim_wspr_jobs == before + 1 && (t + 2) / 120u == slot + 2, "the next goes two slots later: every 4 minutes");
	R.wspr_count++;
	run(3000);
	// one asked for: the very next slot, beacon or not
	wspr_set("every", "0", why, sizeof(why));
	run(1000);
	check(WS.state == WSPR_ST_OFF, "the beacon off again");
	wspr_once();
	before = sim_wspr_jobs;
	app_time_ms(&t, &ms);
	slot = (t + wspr_wait_ms(t, ms) / 1000u + 1) / 120u;
	for (int i = 0; i < 1500 && sim_wspr_jobs == before; i++)
		run(100);
	app_time_ms(&t, &ms);
	check(sim_wspr_jobs == before + 1 && (t + 2) / 120u == slot && !WS.once, "one asked for goes in the very next slot, once");
	run(130000);
	check(sim_wspr_jobs == before + 1, "... and no more after it");
	// slots passed up: the link in use, the radio busy, a callsign WSPR can't carry
	wspr_set("every", "4", why, sizeof(why));
	int h = radio_send("ZL2BBB-7", TL_PT_TEXT, (const uint8_t *)"x", 1, true);
	before = sim_wspr_jobs;
	run(250000);
	check(sim_wspr_jobs == before && strstr(WS.why, "link was in use"), "a message of ours waiting on the link: the slot is passed up");
	tl_link_cancel(&LINK, h);
	R.last_rx_ms = sim_ms;
	run(10000);
	R.last_rx_ms = sim_ms;
	sim_wspr_refuse = true;
	run(250000);
	check(sim_wspr_jobs == before, "the radio busy: passed up");
	sim_wspr_refuse = false;
	snprintf(S.call, sizeof(S.call), "ZL1ABCD");
	run(250000);
	check(sim_wspr_jobs == before && strstr(WS.why, "can't go in a WSPR message"), "a callsign WSPR can't carry: said, nothing sent");
	snprintf(S.call, sizeof(S.call), "ZL1ABC");
	S.radio_on = false;
	run(250000);
	check(sim_wspr_jobs == before && strstr(WS.why, "radio is off"), "the radio off: nothing sent");
	S.radio_on = true;
	for (int i = 0; i < 3000 && sim_wspr_jobs == before; i++)
		run(100);
	check(sim_wspr_jobs == before + 1, "and it carries on when all is well again");

	// ---- Settings -----------------------------------------------------------------------------------------------
	check(!wspr_set("every", "5", why, sizeof(why)) && why[0] && !wspr_set("audio", "1399", why, sizeof(why)) &&
	      !wspr_set("audio", "1601", why, sizeof(why)) && wspr_set("audio", "1420", why, sizeof(why)) && wspr_hz() == 432301420u,
	      "the audio offset stays in the 200 Hz receivers search");
	check(!wspr_set("power", "99", why, sizeof(why)) && !wspr_set("power", "abc", why, sizeof(why)) &&
	      wspr_set("drift", "-14", why, sizeof(why)) && W.drift_hz == -14 && !wspr_set("drift", "201", why, sizeof(why)),
	      "power within the board's range; a drift correction either way");
	check(!wspr_set("loc", "RF7", why, sizeof(why)) && !wspr_set("loc", "ZZ00", why, sizeof(why)) && wspr_set("loc", "", why, sizeof(why)) &&
	      W.loc[0] == 0 && !wspr_set("volume", "3", why, sizeof(why)), "a locator that isn't one; none; no such setting");
	wspr_set("loc", "RF72", why, sizeof(why));
	wspr_save();
	wspr_cfg_t kept = W;
	memset(&W, 0, sizeof(W));
	wspr_start();
	check(memcmp(&kept, &W, sizeof(W)) == 0, "the settings are kept");
	size_t n = wspr_json(j, sizeof(j));
	check(n > 100 && j[0] == '{' && j[n - 1] == '}' && strstr(j, "\"every\":4") && strstr(j, "\"mhz\":\"432.301420\"") &&
	      strstr(j, "\"dial_mhz\":\"432.300\"") && strstr(j, "\"drift\":-14") && strstr(j, "\"loc\":\"RF72\"") &&
	      strstr(j, "\"call_ok\":true"), "the page is told all of it");
	check(wspr_json(j, 50) == 0, "... or nothing, in a buffer too small");
	char label[40], value[24];
	int fits = 1;
	for (int i = 0; i < WSPR_ROW_N; i++) {
		wspr_row(i, label, sizeof(label), value, sizeof(value));
		fits = fits && strlen(label) + strlen(value) <= 24 && label[0];
	}
	check(fits, "every row of its screen fits the T-Beam's display");

	printf("wspr: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
