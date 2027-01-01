// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The companion app's side of the radio (main/companion.c) with the real link under it: this radio and two others
// on a wire that loses nothing (a fast one and an FM radio's computer), files sent whole, stopped and refused, what
// the page is told as JSON.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "app.h"
#include "companion.h"

extern uint32_t sim_ms;
extern const char *sim_sd;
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

// ---- The other radios ----------------------------------------------------------------------------------------------
typedef struct {
	tl_link_t L;
	unsigned files;
	uint32_t last_len;
	uint8_t last[TL_MAX_MSG];
} peer_t;
static peer_t fast, fm;		// a LilyGO radio, and a radio on the shared level only
static tl_link_t *links[3];
static bool fm_on_air = true;

static void peer_deliver(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len,
			 uint8_t level, int rssi)
{
	peer_t *p = ctx;
	(void)src; (void)dst; (void)level; (void)rssi;
	if (ptype != TL_PT_FILE)
		return;
	p->files++;
	p->last_len = len;
	memcpy(p->last, data, len);
}
static uint32_t rnd(void *ctx) { (void)ctx; return (uint32_t)rand(); }

static void peer_init(peer_t *p, const char *call, uint8_t top)
{
	memset(p, 0, sizeof(*p));
	tl_cfg_t c = { .top = top, .calling = TL_L_SHARED, .ctx = p, .deliver = peer_deliver, .rand32 = rnd };
	snprintf(c.mycall, sizeof(c.mycall), "%s", call);
	tl_link_init(&p->L, &c);
	tl_link_set_noise(&p->L, -126);
}

// One turn of the wire: whoever has something to send sends it, and the others hear all of it
static void pump(void)
{
	for (int i = 0; i < 3; i++) {
		tl_tx_t *tx;
		if ((i == 2 && !fm_on_air) || !tl_link_poll(links[i], sim_ms, &tx))
			continue;
		uint32_t hdr_ms = tl_hdr_airtime_us(tx->calling) / 1000u + 1u;
		uint32_t air = hdr_ms + tx->nblk * (tl_airtime_us(tx->level, tx->blen, 0) / 1000u + 1u);
		for (int j = 0; j < 3; j++) {
			if (j == i || (j == 2 && !fm_on_air))
				continue;
			uint8_t h[TL_HDR_LEN], b[255];
			tl_rxplan_t plan;
			memcpy(h, tx->hdr, TL_HDR_LEN);
			if (!tl_link_rx_header(links[j], h, NULL, -90, sim_ms + hdr_ms, &plan))
				continue;
			for (unsigned k = 0; k < tx->nblk; k++) {
				memcpy(b, tx->blk[k], tx->blen);
				tl_link_rx_block(links[j], b, NULL, -90, sim_ms + air);
			}
			tl_link_rx_end(links[j], sim_ms + air);
		}
		sim_ms += air;
		tl_link_tx_done(links[i], sim_ms);
	}
	sim_ms += 5;
}

static void run_ms(uint32_t ms)
{
	uint32_t t0 = sim_ms;
	while (sim_ms - t0 < ms)
		pump();
}

// ---- A small JSON reader: is it well formed, and what is at a path ---------------------------------------------------
static const char *jp;
static bool jerr;
static void jws(void) { while (*jp == ' ' || *jp == '\n' || *jp == '\t') jp++; }
static void jvalue(void);
static void jstring(void)
{
	if (*jp != '"') { jerr = true; return; }
	for (jp++; *jp && *jp != '"'; jp++) {
		if ((unsigned char)*jp < 0x20 || (unsigned char)*jp >= 0x7F) { jerr = true; return; }
		if (*jp == '\\') {
			jp++;
			if (!strchr("\"\\/bfnrtu", *jp)) { jerr = true; return; }
		}
	}
	if (*jp != '"') { jerr = true; return; }
	jp++;
}
static void jvalue(void)
{
	jws();
	if (jerr)
		return;
	if (*jp == '{') {
		jp++; jws();
		if (*jp == '}') { jp++; return; }
		for (;;) {
			jws(); jstring(); jws();
			if (jerr || *jp != ':') { jerr = true; return; }
			jp++; jvalue(); jws();
			if (jerr) return;
			if (*jp == ',') { jp++; continue; }
			if (*jp == '}') { jp++; return; }
			jerr = true; return;
		}
	} else if (*jp == '[') {
		jp++; jws();
		if (*jp == ']') { jp++; return; }
		for (;;) {
			jvalue(); jws();
			if (jerr) return;
			if (*jp == ',') { jp++; continue; }
			if (*jp == ']') { jp++; return; }
			jerr = true; return;
		}
	} else if (*jp == '"') {
		jstring();
	} else if (!strncmp(jp, "true", 4)) { jp += 4;
	} else if (!strncmp(jp, "false", 5)) { jp += 5;
	} else if (!strncmp(jp, "null", 4)) { jp += 4;
	} else {
		const char *s = jp;
		if (*jp == '-') jp++;
		while ((*jp >= '0' && *jp <= '9') || *jp == '.') jp++;
		if (jp == s) jerr = true;
	}
}
static bool json_ok(const char *s)
{
	jp = s;
	jerr = false;
	jvalue();
	jws();
	return !jerr && *jp == 0;
}

static char J[COMP_JSON_MAX];
static const char *state(void)
{
	size_t n = companion_json(J, sizeof(J));
	check(n > 0 && n == strlen(J) && json_ok(J), "the page's state is well-formed JSON");
	return J;
}
// The first send in the state: does it say this?
static bool job_has(const char *what)
{
	const char *j = strstr(state(), "\"jobs\":[");
	const char *end = j ? strchr(j, ']') : NULL;
	const char *first = j ? strchr(j, '}') : NULL;
	const char *at = j ? strstr(j, what) : NULL;
	return at && first && end && at < first && first < end;
}

static uint8_t content[COMP_FILE_MAX + 16], msgbuf[TL_MAX_MSG + 64];
static int send(const char *to, const char *name, uint32_t len, int *id)
{
	for (uint32_t i = 0; i < len; i++)
		content[i] = (uint8_t)(rand() >> 4);
	uint32_t head = inbox_file_begin(name, msgbuf);
	memcpy(msgbuf + head, content, len);
	inbox_file_end(msgbuf, len);
	return companion_send_file(to, msgbuf, head + len, id);
}

static int nnotes;
static char lastnote[INBOX_LINE + 1];
static void note(void *ctx, const char *src, const char *line)
{
	(void)ctx; (void)src;
	nnotes++;
	snprintf(lastnote, sizeof(lastnote), "%s", line);
}

int main(int argc, char **argv)
{
	char root[] = "/tmp/tropo-comp-XXXXXX", path[300], call[TL_CALL_LEN], v[80];
	check(mkdtemp(root) != NULL, "a folder for the card");
	sim_sd = root;
	settings_load();
	S.radio_on = true;
	S.calling = TL_L_SHARED;
	S.top = TL_L_FSK15K;
	S.call[0] = 0;
	radio_start();
	aprs_start();
	peer_init(&fast, "ZL2BBB-7", TL_L_FSK15K);
	peer_init(&fm, "ZL9XYZ-7", TL_L_SHARED);
	links[0] = &LINK;
	links[1] = &fast.L;
	links[2] = &fm.L;
	int id = 0;

	// Callsigns as typed
	check(companion_call(" zl2bbb-7 ", call) && strcmp(call, "ZL2BBB-7") == 0, "a callsign as typed: trimmed, in capitals");
	check(companion_call("ZL2BBB-0", call) && strcmp(call, "ZL2BBB") == 0, "-0 is no SSID");
	check(companion_call("zl1aaa", call) && strcmp(call, "ZL1AAA") == 0, "one without an SSID");
	check(companion_call("ZL2BBB-15", call) && strcmp(call, "ZL2BBB-15") == 0, "SSID 15");
	const char *bad[] = { "", " ", "QST", "ZL", "ZL2BBB-16", "ZL2BBB-", "ZL2BBB-1A", "ZL1TOOLONG", "ZL 2BB", "123456",
			      "ABCDEF", "ZL2/BB", "ZL2BBB-7-1", "ZL2BBB-007" };
	int refused = 0;
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		refused += !companion_call(bad[i], call);
	check(refused == (int)(sizeof(bad) / sizeof(bad[0])), "what isn't a callsign is refused");

	// What may be sent
	check(companion_file_check("ZL2BBB-7", 1000) == COMP_E_NOCALL, "no callsign set: nothing is sent");
	check(send("ZL2BBB-7", "a.txt", 100, &id) == COMP_E_NOCALL && tl_link_queued(&LINK) == 0, "... and nothing queued");
	snprintf(S.call, sizeof(S.call), "ZL1ABC");
	S.ssid = 7;
	radio_reconfigure();
	S.radio_on = false;
	check(companion_file_check("ZL2BBB-7", 1000) == COMP_E_RADIO, "the radio off");
	S.radio_on = true;
	check(companion_file_check("nobody", 1000) == COMP_E_CALL, "not a callsign");
	check(companion_file_check("zl1abc-7", 1000) == COMP_E_SELF, "this radio's own callsign");
	check(companion_file_check("ZL1ABC-8", 1000) == COMP_OK, "... its other SSIDs are other stations");
	check(companion_file_check("ZL2BBB-7", 0) == COMP_E_EMPTY, "an empty file");
	check(companion_file_check("ZL2BBB-7", COMP_FILE_MAX + 1) == COMP_E_BIG, "more than the link carries");
	check(companion_file_check("ZL2BBB-7", 150000) == COMP_OK, "150 KB to a station not heard yet: it may be a fast one");
	check(companion_file_check("ZL2BBB-7", COMP_FILE_MAX) == COMP_E_AIR,
	      "the most the link carries: more than its time on the air even at this radio's fastest level, 15k");
	S.top = TL_L_FSK300K;
	radio_reconfigure();
	check(companion_file_check("ZL2BBB-7", COMP_FILE_MAX) == COMP_OK, "... but not with the wide levels turned on");
	S.top = TL_L_FSK15K;
	radio_reconfigure();
	check(strlen(companion_err(COMP_E_AIR)) > 10 && companion_err(COMP_OK)[0] == 0, "each refusal has a sentence");
	check(strstr(state(), "\"call\":\"ZL1ABC-7\"") && strstr(J, "\"stations\":[]") && strstr(J, "\"jobs\":[]"),
	      "the state before anything: this radio, no stations, no sends");
	check(strstr(J, "\"fm_hears\":true") && strstr(J, "\"mhz\":\"432.650\""), "... its channel and calling level");

	// A file to a fast radio: whole, and seen going
	check(send("zl2bbb-7", "C:\\pics\\Hut at dusk.jpg", 20000, &id) == COMP_OK && id == 1, "a 20 KB file is taken");
	check(job_has("\"state\":\"waiting\"") && job_has("\"name\":\"Hut_at_dusk.jpg\"") && job_has("\"to\":\"ZL2BBB-7\"") &&
	      job_has("\"size\":20000") && job_has("\"done\":0"), "it waits for the channel, under its safe name");
	bool seen_sending = false, seen_part = false;
	for (int i = 0; i < 4000 && fast.files == 0; i++) {
		pump();
		if (i % 5 == 0 && job_has("\"state\":\"sending\"")) {
			seen_sending = true;
			const char *d = strstr(J, "\"done\":");
			long done = d ? atol(d + 7) : 0;
			if (done > 0 && done < 20000)
				seen_part = true;
		}
	}
	check(seen_sending && seen_part, "the page sees it going, part of it acknowledged");
	check(fast.files == 1, "the other radio has it");
	run_ms(500);
	nnotes = 0;
	check(inbox_file("ZL1ABC-7", fast.last, fast.last_len, root, "card", note, NULL, path, sizeof(path)), "... a whole file");
	FILE *f = fopen(path, "rb");
	static uint8_t back[COMP_FILE_MAX];
	size_t got = f ? fread(back, 1, sizeof(back), f) : 0;
	if (f)
		fclose(f);
	check(got == 20000 && memcmp(back, content, 20000) == 0 && strstr(path, "/inbox/Hut_at_dusk.jpg"), "... byte for byte, by name");
	check(job_has("\"state\":\"delivered\"") && job_has("\"done\":20000") && job_has("\"going\":false"), "the send says delivered");
	check(job_has("\"level\":\"15k\""), "... at the level it reached");
	const char *a = strstr(J, "\"jobs\":[");
	a = a ? strstr(a, "\"air_s\":") : NULL;
	check(a && atof(a + 8) > 2.0 && atof(a + 8) < 60.0, "... with its time on the air");
	check(strstr(J, "\"call\":\"ZL2BBB-7\"") && strstr(J, "\"fm\":false") && strstr(J, "\"asked\":true"),
	      "the station is listed, a fast one");
	check(strstr(J, "{\"name\":\"Hut_at_dusk.jpg\",\"size\":20000}") && strstr(J, "\"where\":\"card\""),
	      "a file on this radio's card is listed for fetching");
	check(companion_fits("ZL2BBB-7") > 150000, "more than 150 KB fits to it now");
	check(!companion_cancel(id), "a send that is over can't be stopped");

	// Stopped part way
	check(send("ZL2BBB-7", "huge.bin", 230000, &id) == COMP_E_AIR, "230 KB is more than fits at 15k");
	check(send("ZL2BBB-7", "big.bin", 150000, &id) == COMP_OK && id == 2, "a 150 KB file is taken");
	for (int i = 0; i < 400 && !job_has("\"state\":\"sending\""); i++)
		pump();
	run_ms(3000);
	unsigned before = fast.files;
	check(companion_cancel(id), "stopped while it goes");
	run_ms(15000);
	check(job_has("\"state\":\"cancelled\"") && job_has("\"note\":\"Stopped\"") && job_has("\"going\":false"), "it says stopped");
	check(fast.files == before && tl_link_queued(&LINK) == 0, "nothing more goes, nothing arrives");
	check(!companion_cancel(id) && !companion_cancel(99), "it can't be stopped twice; nor one that never was");

	// An FM radio's computer: small files only
	check(companion_file_check("ZL9XYZ-7", 30000) == COMP_OK, "30 KB to a station not heard yet is not refused");
	check(send("ZL9XYZ-7", "track.gpx", 30000, &id) == COMP_OK, "... it is tried");
	run_ms(20000);
	check(job_has("\"state\":\"no_air\"") && job_has("wouldn't fit in 2 min 30 s"), "... and stopped once it answers as an FM radio");
	check(fm.files == 0, "nothing arrived there");
	const char *air = strstr(J, "\"jobs\":[");
	air = air ? strstr(air, "\"air_s\":") : NULL;
	check(air && atof(air + 8) > 0.5 && atof(air + 8) < 5.0, "... after one short burst");
	check(companion_file_check("ZL9XYZ-7", 30000) == COMP_E_AIR, "the same file is now refused before anything is sent");
	uint32_t fits = companion_fits("ZL9XYZ-7");
	check(fits > 9000 && fits < 17000, "some 14 KB fit to an FM radio");
	check(companion_file_check("ZL9XYZ-7", fits) == COMP_OK && companion_file_check("ZL9XYZ-7", fits + 70) == COMP_E_AIR,
	      "... and the check turns over there");
	snprintf(v, sizeof(v), "\"fits\":%lu", (unsigned long)fits);
	check(strstr(state(), "\"call\":\"ZL9XYZ-7\"") && strstr(J, "\"fm\":true") && strstr(J, v), "the page is told so");
	check(send("ZL9XYZ-7", "note.txt", 3000, &id) == COMP_OK, "a 3 KB file to it is taken");
	run_ms(120000);
	check(fm.files == 1 && fm.last_len == 6 + 8 + 3000 && memcmp(fm.last + 14, content, 3000) == 0, "... and arrives whole");
	check(job_has("\"state\":\"delivered\"") && job_has("\"level\":\"1k shared\""), "... on the shared level");

	// A station that doesn't answer
	fm_on_air = false;
	check(send("ZL9XYZ-7", "late.txt", 500, &id) == COMP_OK, "a file to a station that has gone");
	run_ms(60000);
	check(job_has("\"state\":\"failed\"") && job_has("No answer from that station"), "... ends with no answer");
	fm_on_air = true;

	// As many going as may; the oldest that is over makes room
	int ids[8], taken = 0, busy = 0;
	for (int i = 0; i < 5; i++) {
		char name[16];
		snprintf(name, sizeof(name), "f%d.bin", i);
		int e = send("ZL2BBB-7", name, 2000, &ids[i]);
		taken += e == COMP_OK;
		busy += e == COMP_E_BUSY;
	}
	check(taken == COMP_ACTIVE && busy == 2, "three at once, the rest told to wait");
	check(companion_file_check("ZL2BBB-7", 100) == COMP_E_BUSY, "... and the check says so");
	run_ms(30000);
	check(fast.files == before + 3, "all three arrive");
	for (int i = 0; i < 4; i++) {
		check(send("ZL2BBB-7", "more.bin", 500, &id) == COMP_OK, "another is taken");
		run_ms(8000);
	}
	int listed = 0;
	for (const char *p = strstr(state(), "\"jobs\":["); p && (p = strstr(p, "{\"id\":")) != NULL; p++)
		listed++;
	check(listed == COMP_JOBS && strstr(J, "\"jobs\":[{\"id\":12,") && !strstr(J, "\"name\":\"Hut_at_dusk.jpg\",\"size\":20000,\"done\""),
	      "six sends are remembered, the newest first; older ones drop off");

	// Messages, as a phone types them
	check(companion_send_msg("zl2bbb-7", "\xE2\x80\x9CTea\xE2\x80\x9D \xE2\x80\x93 it\xE2\x80\x99s on\xE2\x80\xA6 ") == COMP_OK,
	      "a message with a phone's quotes and dashes");
	check(msg_count() >= 1 && strcmp(msg_at(0)->text, "\"Tea\" - it's on...") == 0 && strcmp(msg_at(0)->peer, "ZL2BBB-7") == 0,
	      "... goes as plain ASCII");
	check(companion_send_msg("ZL2BBB-7", "a{b|c~d caf\xC3\xA9\nline") == COMP_OK && strcmp(msg_at(0)->text, "a(b/c-d caf? line") == 0,
	      "what APRS keeps for itself, a letter it lacks and a line end are replaced");
	memset(v, 'x', 68);
	v[68] = 0;
	check(companion_send_msg("ZL2BBB-7", v) == COMP_E_TEXT, "68 characters are one too many");
	v[67] = 0;
	check(companion_send_msg("ZL2BBB-7", v) == COMP_OK, "67 go");
	check(companion_send_msg("all", "Hut is full") == COMP_OK && strcmp(msg_at(0)->peer, "ALL") == 0 && (msg_at(0)->flags & MSG_ALL), "to everyone");
	check(companion_send_msg("ZL2BBB-7", "  \n ") == COMP_E_EMPTY && companion_send_msg("x", "hi") == COMP_E_CALL, "nothing, or to no one");
	check(strstr(state(), "\"text\":\"a(b/c-d caf? line\"") && strstr(J, "\"text\":\"\\\"Tea\\\" - it's on...\""),
	      "the page lists them, quotes escaped");
	// a station's text with bytes that aren't ASCII can't break the page
	{
		const char in[] = "caf\xE9 \x01\x7F \"q\" \\ end";
		uint8_t ax[] = "x";
		(void)ax;
		tl_link_send(&fast.L, "ZL1ABC-7", TL_PT_TEXT, (const uint8_t *)in, sizeof(in) - 1, true, sim_ms);
		run_ms(5000);
		check(strstr(state(), "\\\"q\\\" \\\\ end") != NULL, "a station's odd bytes arrive as valid JSON");
	}

	// A URL's query
	check(companion_query("to=zl2bbb-7&name=Hut%20at%20dusk%2B1.jpg", "name", v, sizeof(v)) && strcmp(v, "Hut at dusk+1.jpg") == 0,
	      "a file's name from the address");
	check(companion_query("to=zl2bbb-7&name=a+b", "to", v, sizeof(v)) && strcmp(v, "zl2bbb-7") == 0, "... and the station");
	check(companion_query("name=a+b", "name", v, sizeof(v)) && strcmp(v, "a b") == 0, "+ is a space");
	check(!companion_query("xto=1&tox=2", "to", v, sizeof(v)) && !companion_query("", "to", v, sizeof(v)), "a key that isn't there");
	check(!companion_query("to=%zz", "to", v, sizeof(v)) && !companion_query("to=%4", "to", v, sizeof(v)) &&
	      !companion_query("to=a%00b", "to", v, sizeof(v)), "malformed escapes are refused");
	check(!companion_query("to=abcdefgh", "to", v, 8) && companion_query("to=abcdefg", "to", v, 8), "a value that doesn't fit");
	check(companion_query("a=1&to=", "to", v, sizeof(v)) && v[0] == 0, "an empty value is an empty value");

	// The state never outgrows its buffer: every list full
	for (int i = 0; i < 45; i++) {
		char name[80];
		snprintf(name, sizeof(name), "%s/inbox/%02d-%s.bin", root, i, "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn");
		FILE *o = fopen(name, "wb");
		if (o)
			fclose(o);
	}
	for (int i = 0; i < 40; i++) {
		memset(v, '"', 67);
		v[67] = 0;
		msg_send("ZL2BBB-15", v);
	}
	for (int i = 0; i < 30; i++) {
		char c[TL_CALL_LEN];
		snprintf(c, sizeof(c), "ZL3T%c%c-15", 'A' + i / 26, 'A' + i % 26);
		peer_t *p = &fm;
		tl_link_set_call(&p->L, c);
		tl_link_send(&p->L, TL_CALL_ALL, TL_PT_AX25, (const uint8_t *)"x", 1, false, sim_ms);
		run_ms(2000);
	}
	size_t n = companion_json(J, sizeof(J));
	printf("  the fullest state: %zu bytes of %u\n", n, COMP_JSON_MAX);
	check(n > 8000 && n < COMP_JSON_MAX - 2000 && json_ok(J), "every list full: it fits, with room, and is well formed");
	if (argc > 1) {	// for the page's own test (host/test_page.js)
		FILE *o = fopen(argv[1], "w");
		if (o) {
			fwrite(J, 1, n, o);
			fclose(o);
		}
	}
	check(companion_json(J, 2000) == 0 && J[0] == 0, "a buffer too small gets nothing, not half of it");

	snprintf(path, sizeof(path), "rm -rf %s", root);
	if (system(path) != 0)
		printf("  (couldn't remove %s)\n", root);
	printf("companion: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
