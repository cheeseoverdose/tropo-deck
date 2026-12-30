// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// CW (main/cw.c): Morse's table both ways, text keyed at the set speed and read back by the decoder, a carrier in
// noise found from signal-strength readings and turned into text at speeds the decoder has to follow, a hand key
// with an unsteady fist, the limit on one over, the events the page plays as a tone, the settings.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "cw.h"

settings_t S;			// (which band this radio is on: a frequency goes by that)

static int checks, fails;
static void check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		fails++;
		printf("  FAIL %s\n", what);
	}
}
static unsigned long long rng = 0x1234567887654321ull;
static double ur(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (double)(rng >> 11) / 9007199254740992.0; }

static uint32_t now = 5000;
// A key pattern for text at wpm, as milliseconds of mark (positive) and space (negative), each stretched by up to
// sloppy (0.2: 20 % either way). Returns how many
static int pattern(const char *text, unsigned wpm, double sloppy, int *out, int max)
{
	int n = 0, unit = (int)(1200 / wpm);
	for (const char *p = text; *p && n + 12 < max; p++) {
		if (*p == ' ') {
			out[n - 1] = -(int)(7 * unit * (1.0 + sloppy * (2 * ur() - 1)));
			continue;
		}
		const char *c = cw_code(*p);
		for (; *c; c++) {
			out[n++] = (int)((*c == '-' ? 3 : 1) * unit * (1.0 + sloppy * (2 * ur() - 1)));
			out[n++] = -(int)((c[1] ? 1 : 3) * unit * (1.0 + sloppy * (2 * ur() - 1)));
		}
	}
	if (n)
		out[n - 1] = -(int)(12 * unit);
	return n;
}

// Plays a pattern to the detector as signal-strength readings every 4 ms: sig dBm with the carrier, noise without
static void hear(const int *pat, int n, int sig, int noise)
{
	for (int i = 0; i < n; i++) {
		int len = abs(pat[i]);
		for (int t = 0; t < len; t += 4) {
			now += 4;
			int r = (pat[i] > 0 ? sig : noise) + (int)(4.0 * (ur() - 0.5) + 4.0 * (ur() - 0.5));
			(void)cw_tx_key(now, false);
			cw_rx_sample(now, r);
		}
	}
}
static void quiet(uint32_t ms, int noise)
{
	int p[1] = { -(int)ms };
	hear(p, 1, 0, noise);
}

int main(int argc, char **argv)
{
	static int pat[2000];
	char why[64];
	static char j[8192];
	static cw_event_t ev[CW_EVENTS];

	// Morse's table
	int ok = 1, count = 0;
	for (int c = 32; c < 127; c++) {
		const char *code = cw_code((char)c);
		if (!code)
			continue;
		count++;
		char up = c >= 'a' && c <= 'z' ? (char)(c - 32) : (char)c;
		ok = ok && cw_char(code) == up && strlen(code) <= 6;
	}
	check(ok && count == 48 + 26, "every character's code reads back as the character (small letters as capitals)");
	check(strcmp(cw_code('q'), "--.-") == 0 && cw_char("...---...") == 0 && cw_code('#') == NULL && cw_code(' ') == NULL,
	      "Q is --.-; what has no code has none");

	cw_start();
	check(CW.hz == 432400000u && CW.wpm == 15 && CW.over_db == 8, "as it comes: 432.400 MHz, 15 words a minute");
	check(!cw_tx_key(now, true) && !cw_on(), "outside CW mode the key does nothing");
	cw_mode(true, now);

	// Text keyed at the set speed
	cw_set("wpm", "20", why, sizeof(why));
	check(cw_send_text("cq cq de zl1abc k") && cw_sending(), "text is taken, in either case");
	uint32_t s0 = cw_seq(), t0 = now, on_ms = 0;
	while (cw_sending() && now - t0 < 60000) {
		now++;
		on_ms += cw_tx_key(now, false);
	}
	for (int i = 0; i < 2000; i++)
		cw_tx_key(++now, false);
	check(strcmp(cw_keyed(), "CQ CQ DE ZL1ABC K ") == 0, "... keyed, and read back from the keying as sent");
	int n = cw_events_since(s0, ev, CW_EVENTS);
	// C is -.-. : the first mark a dah of 180 ms, the first gap 60, the second mark a dit of 60
	check(n > 80 && ev[0].down && ev[0].ours && !ev[1].down && ev[1].ms - ev[0].ms == 180 && ev[2].ms - ev[1].ms == 60 &&
	      ev[3].ms - ev[2].ms == 60, "at 20 words a minute a dit is 60 ms and a dah 180");
	// PARIS-style count: the text has 12 + 13 ... just check the whole took what the units add up to, within a unit
	printf("  \"CQ CQ DE ZL1ABC K\" at 20 wpm: %lu ms keyed, %lu ms in all\n", (unsigned long)on_ms, (unsigned long)(ev[n - 1].ms - ev[0].ms));
	check(on_ms > 5000 && on_ms < 9000, "its carrier is on about half the time");
	check(!cw_send_text("50% off") && !cw_send_text("") && !cw_send_text("   "), "a character Morse lacks, or nothing: not taken");
	memset(j, 'E', 121);
	j[121] = 0;
	check(!cw_send_text(j) && !cw_sending(), "more than fits: not taken, none of it");
	check(cw_send_text("TEST") && cw_send_text("AGAIN") && cw_sending(), "more text joins what is waiting");
	for (int i = 0; i < 300; i++)
		cw_tx_key(++now, false);	// part way into TEST
	cw_stop_sending();
	check(!cw_sending() && !cw_tx_key(now + 10, false), "stopped: the carrier is off");
	check(cw_send_text("K") && cw_sending(), "text sent after a stop still goes");
	on_ms = 0;
	for (int i = 0; i < 1500; i++)
		on_ms += cw_tx_key(++now, false);
	check(on_ms == 60 * 7 && !cw_sending(), "... that text and nothing of what was stopped: K alone (-.- is 7 units of carrier)");
	now += 3000;
	cw_tx_key(now, false);

	// A carrier in noise, heard from signal-strength readings
	cw_mode(false, now);
	cw_mode(true, now);
	cw_set("wpm", "15", why, sizeof(why));
	quiet(3000, -124);
	check(cw_noise_dbm() <= -122 && cw_noise_dbm() >= -126 && !cw_carrier() && cw_heard()[0] == 0,
	      "noise alone: the floor is found and nothing is heard");
	n = pattern("TEST DE Q1TST", 15, 0.0, pat, 2000);
	s0 = cw_seq();
	hear(pat, n, -104, -124);
	check(strstr(cw_heard(), "TEST DE Q1TST") != NULL, "a carrier 20 dB over the noise, keyed at 15: read");
	check(cw_signal_dbm() <= -102 && cw_signal_dbm() >= -106, "... with its strength");
	n = cw_events_since(s0, ev, CW_EVENTS);
	check(n == 48 && ev[0].down && !ev[0].ours, "... and logged as key down and key up, heard: 24 marks");
	n = pattern("CQ DX", 28, 0.0, pat, 2000);
	hear(pat, n, -110, -124);
	n = pattern("CQ DX DE ZL2BBB", 28, 0.0, pat, 2000);
	hear(pat, n, -110, -124);
	check(strstr(cw_heard(), "CQ DX DE ZL2BBB") != NULL, "a faster sender (28): the decoder follows after a few characters");
	n = pattern("VVV", 8, 0.0, pat, 2000);
	hear(pat, n, -110, -124);
	n = pattern("SLOW 73", 8, 0.0, pat, 2000);
	hear(pat, n, -110, -124);
	check(strstr(cw_heard(), "SLOW 73") != NULL, "... and a slow one (8)");
	n = pattern("FIST OK", 14, 0.2, pat, 2000);
	hear(pat, n, -112, -124);
	n = pattern("FIST OK", 14, 0.2, pat, 2000);
	hear(pat, n, -112, -124);
	check(strstr(cw_heard(), "FIST OK") != NULL, "an unsteady fist, 20 % either way");
	printf("  heard: \"%s\"\n", cw_heard());
	// too weak to count: nothing made up
	cw_mode(false, now);
	cw_mode(true, now);
	quiet(2000, -124);
	n = pattern("WEAK", 15, 0.0, pat, 2000);
	hear(pat, n, -120, -124);
	check(cw_heard()[0] == 0, "a carrier 4 dB over the noise, under the 8 it takes: nothing heard, nothing made up");
	quiet(120000, -124);
	check(cw_heard()[0] == 0, "two minutes of noise: still nothing");
	cw_set("over", "4", why, sizeof(why));
	hear(pat, n, -116, -124);
	check(strstr(cw_heard(), "WEAK") != NULL, "set to 4 dB, a carrier 8 over is read");
	cw_set("over", "8", why, sizeof(why));

	// Something that comes on and stays is the new floor, not an endless mark
	cw_mode(false, now);
	cw_mode(true, now);
	quiet(2000, -124);
	{
		int steady[1] = { 12000 };
		hear(steady, 1, -100, -124);
	}
	check(!cw_carrier() && cw_noise_dbm() >= -102 && cw_noise_dbm() <= -98, "a carrier that stays ten seconds becomes the noise floor");
	n = pattern("ON TOP", 15, 0.0, pat, 2000);
	hear(pat, n, -85, -100);
	check(strstr(cw_heard(), "ON TOP") != NULL, "... and keying 15 dB over it is read");
	quiet(3000, -124);
	check(cw_noise_dbm() <= -120, "when it goes, the floor comes back down");

	// A hand key
	cw_mode(false, now);
	cw_mode(true, now);
	n = pattern("SOS DE ZL1ABC", 12, 0.2, pat, 2000);
	s0 = cw_seq();
	int late = 0, wrong = 0;
	for (int i = 0; i < n; i++)
		for (int t = 0; t < abs(pat[i]); t += 2) {
			now += 2;
			bool k = cw_tx_key(now, pat[i] > 0);
			if (k != (pat[i] > 0)) {
				late++;
				wrong += t >= 8;	// more than the contact's settling time after the edge
			}
		}
	check(wrong == 0 && late > 0 && late <= 4 * n, "the carrier follows the key, a few milliseconds behind while the contact settles");
	check(strstr(cw_keyed(), "SOS DE ZL1ABC") != NULL, "... and what was keyed by hand is read back");
	n = cw_events_since(s0, ev, CW_EVENTS);
	check(n > 50 && ev[0].ours && ev[0].down, "... and logged as this radio's own");

	// a contact that bounces: one mark on the air and in the log, not several
	now += 3000;
	cw_tx_key(now, false);
	s0 = cw_seq();
	{
		static const int bounce[] = { 1, -1, 1, -2, 1, -1, 120, -1, 1, -2, 1, -1, 1, -300 };	// ms closed (+) and open (-)
		for (unsigned i = 0; i < sizeof(bounce) / sizeof(bounce[0]); i++)
			for (int t = 0; t < abs(bounce[i]); t++)
				cw_tx_key(++now, bounce[i] > 0);
	}
	n = cw_events_since(s0, ev, CW_EVENTS);
	check(n == 2 && ev[0].down && !ev[1].down && ev[1].ms - ev[0].ms > 100 && ev[1].ms - ev[0].ms < 140,
	      "a bouncing contact keys the carrier once, for the length it was held");

	// One over: the owner's limit, then a rest
	now += 10000;
	cw_tx_key(now, false);
	uint32_t held = 0, start = now;
	while (now - start < APP_AIR_MAX_MS + 3000) {
		now += 5;
		if (cw_tx_key(now, true))
			held = now - start;
	}
	check(held >= APP_AIR_MAX_MS - 10 && held <= APP_AIR_MAX_MS + 10, "a key held down: the carrier drops at 2 min 30 s");
	check(strstr(cw_note(), "2 min 30 s") != NULL, "... and it says why");
	now += 1500;
	check(!cw_tx_key(now, true), "... and stays off for a rest, key down or not");
	now += 4000;
	check(cw_tx_key(now, true) && cw_note()[0] == 0, "then a new over may start");
	for (int i = 0; i < 5; i++)
		cw_tx_key(now += 5, false);	// the key let go, as the radio task sees it: every few milliseconds
	// an over made of words with gaps is one over: 2 s of silence ends it
	start = now += 5000;
	bool cut = false;
	while (now - start < APP_AIR_MAX_MS + 2000 && !cut) {
		bool was_on = false;
		for (int t = 0; t < 1000; t += 5) {
			bool k = cw_tx_key(now += 5, true);
			cut = cut || (was_on && !k) || (t >= 20 && !k);	// off with the key down, past its settling
			was_on = k;
		}
		for (int t = 0; t < 1000; t += 5)
			cw_tx_key(now += 5, false);
	}
	check(cut && now - start >= APP_AIR_MAX_MS - 1000, "keying with gaps under 2 s is one over, cut at the limit too");

	// Events for the page
	check(cw_events_since(cw_seq(), ev, CW_EVENTS) == 0 && cw_events_since(cw_seq() - 3, ev, CW_EVENTS) == 3 &&
	      ev[2].seq == cw_seq() && ev[0].seq == cw_seq() - 2, "the events after a number, in order");
	check(cw_events_since(0, ev, CW_EVENTS) == CW_EVENTS && ev[0].seq == cw_seq() - (CW_EVENTS - 1) && ev[CW_EVENTS - 1].seq == cw_seq(),
	      "the log keeps the newest 256");
	check(cw_events_since(0, ev, 10) == 10, "no more than asked for");
	check(cw_events_since(4294967295u, ev, CW_EVENTS) == 0 && cw_events_since(cw_seq() + 5, ev, CW_EVENTS) == 0,
	      "nothing for a number at or past the newest (the page's first look)");
	size_t len = cw_json(j, sizeof(j), cw_seq() - 4, now);
	check(len > 100 && j[0] == '{' && j[len - 1] == '}' && strstr(j, "\"on\":true") && strstr(j, "\"mhz\":\"432.400000\"") &&
	      strstr(j, "\"events\":[[") && strstr(j, "\"keyed\":\""), "the page is told the state and the events it hasn't had");
	int commas = 0;
	for (const char *p = strstr(j, "\"events\":["); *p; p++)
		commas += *p == '[';
	check(commas == 1 + 4, "... four of them");
	if (argc > 1) {	// for the page's own test (host/test_page.js)
		FILE *o = fopen(argv[1], "w");
		if (o) {
			fwrite(j, 1, len, o);
			fclose(o);
		}
	}
	// a page far behind gets 160 events and the number to ask from next
	len = cw_json(j, sizeof(j), 0, now);
	int given = 0;
	for (const char *q = strstr(j, "\"events\":[") + 10; *q; q++)
		given += *q == '[';
	char want_seq[40];
	snprintf(want_seq, sizeof(want_seq), "\"seq\":%lu,", (unsigned long)(cw_seq() - (CW_EVENTS - 1) + 159));
	check(len > 2000 && len < 8192 - 2500 && given == 160 && strstr(j, want_seq) != NULL,
	      "a page far behind gets 160 events at a time, with the number to ask from next");
	check(cw_json(j, 300, 0, now) == 0, "a buffer too small gets nothing");

	// Settings
	check(cw_set("mhz", "432.4125", why, sizeof(why)) && CW.hz == 432412500u && cw_set("mhz", "433", why, sizeof(why)) &&
	      CW.hz == 433000000u && cw_set("mhz", "432.400", why, sizeof(why)) && CW.hz == 432400000u, "a frequency as typed");
	check(!cw_set("mhz", "429.9", why, sizeof(why)) && !cw_set("mhz", "440.1", why, sizeof(why)) && !cw_set("mhz", "4x", why, sizeof(why)) &&
	      !cw_set("mhz", "", why, sizeof(why)) && why[0] && CW.hz == 432400000u, "... inside 430 to 440 MHz");
	check(!cw_set("wpm", "4", why, sizeof(why)) && !cw_set("wpm", "36", why, sizeof(why)) && cw_set("wpm", "25", why, sizeof(why)) &&
	      !cw_set("over", "3", why, sizeof(why)) && !cw_set("power", "99", why, sizeof(why)) && !cw_set("tone", "700", why, sizeof(why)),
	      "speed, threshold and power within their ranges");
	cw_save();
	cw_cfg_t kept = CW;
	memset(&CW, 0, sizeof(CW));
	cw_start();
	check(memcmp(&kept, &CW, sizeof(CW)) == 0, "the settings are kept");

	// Nobody using it: back to the link by itself
	cw_mode(true, now);
	quiet(CW_IDLE_OFF_MS - 5000, -124);
	check(cw_on(), "ten minutes with no keying, less five seconds: still on");
	quiet(6000, -124);
	check(!cw_on(), "... then CW mode turns itself off");

	printf("cw: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
