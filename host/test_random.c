// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Bytes from outside that are wrong. Everything on a T-Deck that takes bytes it didn't make itself is given
// thousands of them here: the codec's frames and memos as files, messages off the link, APRS frames, the link's own
// headers and blocks, the GPS's sentences, the Kestrel's Bluetooth advertisements, map tiles and the sea floor's names
// off the card. Random, cut short, a bit wrong, nearly right. None of it may crash, hang, write outside its own memory
// or leave a file where none belongs, and after each lot the real thing must still work.
//
// The numbers come from one generator with a fixed start, so a run is the same every time (give another number of
// rounds as the first argument for a longer one). GitHub's workflow runs this, and every other test here, a second
// time under the compiler's checks for misused memory and undefined behavior (make -C host san).
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>
#include "app.h"
#include "companion.h"
#include "inbox.h"
#include "kestrel_parse.h"
#include "names.h"
#include "tiles.h"
#include "voice.h"
#include "aprs/ax25.h"
#include "aprs/aprs_fmt.h"
#include "navigate/navigate.h"
#include "codec2/codec2.h"
#include "quad_jpeg.h"

extern uint32_t sim_ms;
extern const char *sim_sd;
extern int sim_spk_n;
void sim_gps(const char *line);
bool tnb_glue_init(void);
void ui_dirty_from_task(void) {}

// A check whose line starts with a bracket is the test's own footing and is only shown when it fails
static int checks, fails;
static void check(int ok, const char *what)
{
	checks++;
	if (!ok)
		fails++;
	if (!ok || what[0] != '(')
		printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void)
{
	rs ^= rs << 13;
	rs ^= rs >> 7;
	rs ^= rs << 17;
	return (uint32_t)(rs >> 16);
}
static void fill(uint8_t *p, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++)
		p[i] = (uint8_t)rnd();
}
static uint32_t rnd32(void *c) { (void)c; return rnd(); }

// A screen for the sea floor's names: where a place is on it, and how big a name is
static void name_at(int32_t lat, int32_t lon, int *x, int *y)
{
	*x = 160 + (int)(((int64_t)lon - 1758700000) / 4000);
	*y = 120 - (int)(((int64_t)lat + 366400000) / 4000);
}
static int name_size(const name_t *n, bool small, int *h)
{
	*h = small ? 12 : 16;
	return (int)strlen(n->text) * (small ? 6 : 8);
}

// The voice task, until it has nothing left to do
static void voice_runs(void)
{
	for (int k = 0; k < 200000 && (voice_step() || voice_busy()); k++)
		;
}

// Something to pack: a buzz that comes and goes, at 8 kHz
static void buzz(int16_t *out, int n)
{
	for (int i = 0; i < n; i++) {
		float t = (float)i / 8000.0f, env = sinf(3.14159f * 3.0f * t), v = 0;
		for (int h = 1; h < 10; h++)
			v += sinf(6.28318f * 140.0f * (float)h * t + (float)h) / (float)h;
		out[i] = (int16_t)(5000.0f * v * env * env);
	}
}

static float rms(const int16_t *p, int n)
{
	double s = 0;
	for (int i = 0; i < n; i++)
		s += (double)p[i] * p[i];
	return n ? (float)sqrt(s / n) : 0;
}

// How many things a folder holds; names: the first few, for the message when it is wrong
static int entries(const char *folder, char *names, size_t max)
{
	int n = 0;
	DIR *d = opendir(folder);
	struct dirent *e;
	if (names && max)
		names[0] = 0;
	while (d != NULL && (e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		n++;
		if (names && strlen(names) + strlen(e->d_name) + 2 < max) {
			strcat(names, e->d_name);
			strcat(names, " ");
		}
	}
	if (d != NULL)
		closedir(d);
	return n;
}

// ---- The link between two radios, for the message that still has to get through ------------------------------------
static tl_link_t A, B;
static char got_text[64];
static int got_n;
static void got(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len, uint8_t level,
		int rssi)
{
	(void)ctx; (void)src; (void)dst; (void)level; (void)rssi;
	if (ptype == TL_PT_TEXT && len < sizeof(got_text)) {
		memcpy(got_text, data, len);
		got_text[len] = 0;
		got_n++;
	}
}
static void wire(tl_link_t *a, tl_link_t *b)
{
	tl_link_t *l[2] = { a, b };
	for (int i = 0; i < 2; i++) {
		tl_tx_t *tx;
		if (!tl_link_poll(l[i], sim_ms, &tx))
			continue;
		uint32_t hdr_ms = tl_hdr_airtime_us(tx->calling) / 1000u + 1u;
		uint32_t air = hdr_ms + tx->nblk * (tl_airtime_us(tx->level, tx->blen, 0) / 1000u + 1u);
		uint8_t h[TL_HDR_LEN], blk[255];
		tl_rxplan_t plan;
		memcpy(h, tx->hdr, TL_HDR_LEN);
		if (tl_link_rx_header(l[1 - i], h, NULL, -90, sim_ms + hdr_ms, &plan)) {
			for (unsigned k = 0; k < tx->nblk; k++) {
				memcpy(blk, tx->blk[k], tx->blen);
				tl_link_rx_block(l[1 - i], blk, NULL, -90, sim_ms + air);
			}
			tl_link_rx_end(l[1 - i], sim_ms + air);
		}
		sim_ms += air;
		tl_link_tx_done(l[i], sim_ms);
	}
	sim_ms += 5;
}

// ---- A map pack with one tile in it ------------------------------------------------------------------------------------
#define TX 64512u
#define TY 40960u
static void put32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)(v >> 24);
}
// len_says: the length the pack's index gives the tile (n when it tells the truth)
static void write_block(const char *dir, unsigned fmt, const unsigned char *tile, size_t n, uint32_t len_says)
{
	char p[300];
	snprintf(p, sizeof(p), "%s/15", dir);
	mkdir(dir, 0755);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/15/%u_%u.tdp", dir, TX / 64, TY / 64);
	size_t base = 32 + 4096 * 8;
	unsigned char *f = calloc(1, base + n);
	memcpy(f, "TDPK", 4);
	f[4] = 1;
	f[6] = 15;
	f[7] = (unsigned char)fmt;
	put32(f + 8, TX / 64);
	put32(f + 12, TY / 64);
	put32(f + 32, (uint32_t)base);
	put32(f + 36, len_says);
	memcpy(f + base, tile, n);
	FILE *o = fopen(p, "wb");
	if (o != NULL) {
		fwrite(f, 1, base + n, o);
		fclose(o);
	}
	free(f);
	snprintf(p, sizeof(p), "%s/info.txt", dir);
	o = fopen(p, "w");
	if (o != NULL) {
		fprintf(o, "Test\nmore\n");
		fclose(o);
	}
}

static void nmea(const char *body)
{
	unsigned cs = 0;
	char line[160];
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, cs);
	sim_gps(line);
}

int main(int argc, char **argv)
{
	int rounds = argc > 1 ? atoi(argv[1]) : 1500;
	char top[] = "/tmp/tropo-random-XXXXXX", root[64], cmd[200], names[200], what[300];
	static uint8_t buf[70000], msg[70200], file[VOICE_FILE_MAX];
	static int16_t pcm[8000 * 70], said[8000 * 4], back[8000 * 4 + 640];
	if (rounds < 100)
		rounds = 100;
	check(mkdtemp(top) != NULL, "(a folder to work in)");
	snprintf(root, sizeof(root), "%s/card", top);
	mkdir(root, 0755);
	sim_sd = root;
	settings_load();
	S.radio_on = true;
	snprintf(S.call, sizeof(S.call), "ZL1ABC");
	S.ssid = 7;
	S.beep_msg = false;
	radio_start();
	aprs_start();
	voice_start();
	(void)tnb_glue_init();
	app_set_time(851295905u);
	buzz(said, 8000 * 4);

	// ---- The codec: any bits at all, in every mode ------------------------------------------------------------------
	// A memo is a file the link carried whole, so what the codec is given is what somebody packed; but that
	// somebody may be anybody. A decoder that has unpacked rubbish has to unpack speech again within the memo
	static const int c2modes[VOICE_M_N] = { CODEC2_MODE_3200, CODEC2_MODE_1300, CODEC2_MODE_700C };
	for (int m = 0; m < VOICE_M_N; m++) {
		const voice_mode_t *vm = &voice_modes[m];
		struct CODEC2 *c = codec2_create(c2modes[m]);
		short out[320];
		check(c != NULL && codec2_bytes_per_frame(c) == vm->bytes && codec2_samples_per_frame(c) == vm->samples,
		      "(a decoder for the mode)");
		if (c == NULL)
			continue;
		for (int i = 0; i < rounds * 3; i++) {
			uint8_t fr[8];
			if (i % 7 == 0)
				memset(fr, i % 2 ? 0xFF : 0, sizeof(fr));
			else
				fill(fr, sizeof(fr));
			codec2_decode(c, out, fr);
		}
		uint32_t len = voice_encode(m, said, 8000 * 4, file, sizeof(file));
		uint32_t frames = (len - VOICE_HEAD) / vm->bytes, n = 0;
		for (uint32_t f = 0; f < frames; f++, n += vm->samples)
			codec2_decode(c, back + n, file + VOICE_HEAD + f * vm->bytes);
		codec2_destroy(c);
		uint32_t fresh_n = voice_decode(file, len, pcm, 8000 * 5);
		float after = rms(back + 8000, (int)n - 8000), fresh = rms(pcm + 8000, (int)fresh_n - 8000);
		snprintf(what, sizeof(what), "%s: a decoder given %d random frames then unpacks speech as a new one does (%.0f, %.0f)",
			 vm->name, rounds * 3, (double)after, (double)fresh);
		check(len > VOICE_HEAD && fresh_n == n && fresh > 300.0f && after > fresh / 2.0f && after < fresh * 2.0f, what);
	}

	// ---- Memos as files: random bytes behind every kind of header ------------------------------------------------------
	int taken = 0, refused = 0, played = 0, wrong = 0;
	for (int i = 0; i < rounds; i++) {
		uint32_t len = rnd() % (i % 50 == 0 ? 30000u : 2000u);
		fill(buf, len);
		if (i % 3) {
			buf[0] = 0xC0;
			buf[1] = 0xDE;
			buf[2] = 0xC2;
		}
		if (i % 3 == 2)
			buf[5] = (uint8_t)(i % 4 == 0 ? 0 : i % 4 == 1 ? 4 : i % 4 == 2 ? 8 : rnd());
		if (i % 6 == 5 && len > VOICE_HEAD)
			len = VOICE_HEAD + (len - VOICE_HEAD) / 56u * 56u;	// whole frames in every mode
		int mode = -1;
		uint32_t frames = 0;
		if (voice_c2_check(buf, len, &mode, &frames)) {
			taken++;
			uint32_t n = voice_decode(buf, len, pcm, 8000 * 70);
			wrong += mode < 0 || mode >= VOICE_M_N || n != frames * voice_modes[mode < 0 ? 0 : mode % VOICE_M_N].samples;
			if (taken % 8 == 1) {
				sim_spk_n = 0;
				if (voice_play(buf, len, "ZL2BBB-7")) {
					voice_runs();
					// all of it came out of the speaker (twice the codec's samples, at the speaker's rate)
					played += !voice_busy() && sim_spk_n == (int)n * 2;
					wrong += voice_busy() || sim_spk_n != (int)n * 2;
				}
			}
		} else {
			refused++;
			wrong += voice_play(buf, len, "ZL2BBB-7") || voice_decode(buf, len, pcm, 8000 * 70) != 0;
		}
	}
	snprintf(what, sizeof(what), "memos as files: %d taken (%d played), %d refused, and none of either handled as the other",
		 taken, played, refused);
	check(taken > rounds / 20 && refused > rounds / 4 && played > 0 && wrong == 0 && !voice_busy(), what);

	// ---- Messages off the link: files and texts ------------------------------------------------------------------------
	static const char *const ends[] = { ".c2", ".C2", ".txt", "", "..c2", "/../x.c2", ".c2 ", "\\x.c2", "/../../x.txt", "/x" };
	static voice_memo_t list[64];
	int most_memos = 0, most_msgs = 0;
	VOICE.autoplay = true;
	for (int i = 0; i < rounds; i++) {
		uint32_t len = rnd() % 1500u;
		char name[96];
		int nl = snprintf(name, sizeof(name), "%.*s%s", (int)(rnd() % 50u),
				  "voice-0000000000000000000000000000000000000000000000000000000", ends[rnd() % 10u]);
		if (i % 5 == 0)
			for (int k = 0; k < nl; k++)
				if (rnd() % 6u == 0)
					name[k] = (char)(1 + rnd() % 255u);
		fill(buf, len);
		if (i % 2) {
			buf[0] = 0xC0;
			buf[1] = 0xDE;
			buf[2] = 0xC2;
			buf[5] = (uint8_t)(rnd() % 3u * 4u);
		}
		if (i % 4 == 1 && len > VOICE_HEAD)
			len = VOICE_HEAD + (len - VOICE_HEAD) / 56u * 56u;
		uint32_t h = inbox_file_begin(name, msg);
		memcpy(msg + h, buf, len);
		inbox_file_end(msg, len);
		uint32_t total = h + len;
		switch (rnd() % 6u) {
		case 0:
			msg[rnd() % total] ^= (uint8_t)(1u << (rnd() % 8u));	// a bit wrong
			break;
		case 1:
			total = rnd() % (total + 1u);				// cut short
			break;
		case 2:
			msg[1] = (uint8_t)rnd();				// the name's length wrong
			break;
		default:
			break;
		}
		aprs_on_deliver("ZL2BBB-7", "ZL1ABC-7", i % 9 == 0 ? TL_PT_TEXT : TL_PT_FILE, msg, total, TL_L_SHARED, -90);
		fill(msg, 300);		// and wholly random
		aprs_on_deliver("ZL2BBB-7", "ZL1ABC-7", rnd() % 2u ? TL_PT_TEXT : TL_PT_FILE, msg, rnd() % 300u, TL_L_SHARED, -90);
		if (i % 16 == 0) {
			voice_runs();
			int memos = voice_list(list, 64);
			most_memos = memos > most_memos ? memos : most_memos;
			most_msgs = msg_count() > most_msgs ? msg_count() : most_msgs;
		}
		if (i % 800 == 799) {
			(void)voice_delete_all();
			snprintf(cmd, sizeof(cmd), "rm -rf %s/inbox", root);
			check(system(cmd) == 0, "(the inbox emptied)");
		}
	}
	voice_runs();
	snprintf(what, sizeof(what), "messages off the link: never more than %d memos and %d notes kept (%d and %d)", VOICE_KEEP,
		 MSG_MAX, most_memos, most_msgs);
	check(most_memos > VOICE_KEEP / 2 && most_memos <= VOICE_KEEP && most_msgs > MSG_MAX / 2 && most_msgs <= MSG_MAX, what);
	int in_top = entries(top, names, sizeof(names));
	snprintf(what, sizeof(what), "no file's name took it out of the card (beside it: %s)", names);
	check(in_top == 1, what);
	int in_card = entries(root, names, sizeof(names));
	snprintf(what, sizeof(what), "... or out of its folder on the card (there: %s)", names);
	check(in_card <= 2 && strstr(names, "x.") == NULL, what);
	// the real thing still works: a memo and a few words
	(void)voice_delete_all();
	uint32_t mlen = voice_encode(VOICE_M_1300, said, 8000 * 4, file, sizeof(file));
	uint32_t mh = inbox_file_begin("voice-00042.c2", msg);
	memcpy(msg + mh, file, mlen);
	inbox_file_end(msg, mlen);
	sim_spk_n = 0;
	aprs_on_deliver("ZL3CCC-9", "ZL1ABC-7", TL_PT_FILE, msg, mh + mlen, TL_L_SHARED, -90);
	voice_runs();
	check(voice_list(list, 64) == 1 && strcmp(list[0].from, "ZL3CCC-9") == 0 && list[0].seconds10 == 40 &&
	      sim_spk_n == 16000 * 4, "after all that a memo still comes, is kept and is played");
	msg_delete_all();
	aprs_on_deliver("ZL3CCC-9", "ZL1ABC-7", TL_PT_TEXT, (const uint8_t *)"still here", 10, TL_L_SHARED, -90);
	check(msg_count() == 1 && strcmp(msg_at(0)->text, "still here") == 0 && strcmp(msg_at(0)->peer, "ZL3CCC-9") == 0,
	      "... and so do a few words");

	// ---- APRS: random frames, and real ones with random insides ------------------------------------------------------
	int parsed = 0, most_sta = 0;
	for (int i = 0; i < rounds * 4; i++) {
		uint32_t len = rnd() % 330u;
		fill(buf, len);
		if (i % 2) {
			static const char starts[] = "!=/@;):>T_`'$}{";
			ax25_frame_t f;
			uint8_t info[300];
			uint32_t il = 1 + rnd() % 250u;
			char from[12];
			memset(&f, 0, sizeof(f));
			snprintf(from, sizeof(from), "ZL%uQ%c%c-%u", (unsigned)(rnd() % 10u), (char)('A' + rnd() % 26u),
				 (char)('A' + rnd() % 26u), (unsigned)(rnd() % 16u));
			(void)ax25_addr_parse("APTRP1", 6, &f.dst);
			(void)ax25_addr_parse(from, strlen(from), &f.src);
			f.control = 0x03;
			f.pid = 0xF0;
			for (uint32_t k = 0; k < il; k++)
				info[k] = (uint8_t)(i % 3 ? 32u + rnd() % 95u : rnd());
			info[0] = (uint8_t)starts[rnd() % 15u];
			if (i % 5 == 0 && il > 12)
				memcpy(info + 1, "ZL1ABC-7 :", 10);
			if (i % 7 == 0 && il > 20)
				memcpy(info + 1, "3909.11S/17534.89E>", 19);
			f.info = info;
			f.info_len = il;
			len = (uint32_t)ax25_encode(&f, buf, sizeof(buf));
		}
		ax25_frame_t g;
		aprs_parsed_t p;
		if (ax25_decode(buf, len, &g) && aprs_parse(&g.dst, g.info, g.info_len, &p))
			parsed++;
		aprs_on_deliver("ZL2BBB-7", "ZL1ABC-7", TL_PT_AX25, buf, len, TL_L_SHARED, -90);
		most_sta = sta_count() > most_sta ? sta_count() : most_sta;
	}
	snprintf(what, sizeof(what), "APRS: %d frames, %d of them read, never more than %d stations listed (%d)", rounds * 4, parsed,
		 STA_MAX, most_sta);
	check(parsed > rounds / 2 && most_sta > 1 && most_sta <= STA_MAX && msg_count() <= MSG_MAX, what);
	{
		ax25_frame_t f;
		static const char pos[] = "!3909.11S/17534.89E>still here";
		memset(&f, 0, sizeof(f));
		(void)ax25_addr_parse("APTRP1", 6, &f.dst);
		(void)ax25_addr_parse("ZL3CCC-9", 8, &f.src);
		f.control = 0x03;
		f.pid = 0xF0;
		f.info = (const uint8_t *)pos;
		f.info_len = sizeof(pos) - 1;
		uint32_t len = (uint32_t)ax25_encode(&f, buf, sizeof(buf));
		aprs_on_deliver("ZL3CCC-9", "ZL1ABC-7", TL_PT_AX25, buf, len, TL_L_SHARED, -90);
		const station_t *s = sta_count() ? sta_at(0) : NULL;
		check(s != NULL && strcmp(s->call, "ZL3CCC-9") == 0 && s->pos && abs(s->lat - -391518333) < 2000 &&
		      abs(s->lon - 1755815000) < 2000, "after all that a station's position is still heard, and is where it said");
	}

	// ---- The link: random headers and blocks, and real headers with bits wrong -----------------------------------------
	{
		tl_cfg_t ca = { .top = TL_L_FSK15K, .calling = TL_L_SHARED, .deliver = got, .rand32 = rnd32 };
		tl_cfg_t cb = { .top = TL_L_FSK15K, .calling = TL_L_SHARED, .rand32 = rnd32 };
		snprintf(ca.mycall, sizeof(ca.mycall), "ZL1ABC-7");
		snprintf(cb.mycall, sizeof(cb.mycall), "ZL2BBB-7");
		tl_link_init(&A, &ca);
		tl_link_init(&B, &cb);
		tl_link_set_noise(&A, -126);
		tl_link_set_noise(&B, -126);
		int heard = 0;
		for (int i = 0; i < rounds * 4; i++) {
			uint8_t h[TL_HDR_LEN], blk[255];
			tl_rxplan_t plan;
			fill(h, sizeof(h));
			if (i % 2) {
				tl_hdr_t hd = { .kind = (uint8_t)(rnd() % 8u), .level = (uint8_t)(rnd() % 12u), .top = (uint8_t)(rnd() % 12u),
						.nblk = (uint8_t)rnd(), .blen = (uint8_t)rnd(), .burst = (uint8_t)rnd() };
				snprintf(hd.src, sizeof(hd.src), "ZL2BBB-7");
				snprintf(hd.dst, sizeof(hd.dst), "%s", rnd() % 2u ? "ZL1ABC-7" : TL_CALL_ALL);
				tl_hdr_encode(&hd, h);
				if (i % 6 == 1)
					h[rnd() % TL_HDR_LEN] ^= (uint8_t)(1u << (rnd() % 8u));
			}
			sim_ms += 50;
			if (tl_link_rx_header(&A, h, NULL, -90, sim_ms, &plan)) {
				heard++;
				unsigned nb = 1 + rnd() % 6u;
				for (unsigned k = 0; k < nb; k++) {
					fill(blk, sizeof(blk));
					tl_link_rx_block(&A, blk, rnd() % 3u ? NULL : blk, -90, sim_ms);
				}
				tl_link_rx_end(&A, sim_ms);
			}
			tl_tx_t *tx;
			if (tl_link_poll(&A, sim_ms, &tx))
				tl_link_tx_done(&A, sim_ms);
		}
		check(heard > rounds / 20 && got_n == 0, "the link: headers by the thousand, and nothing made of them is handed on as a message");
		sim_ms += 600000;	// whatever it was made to wait for is over
		check(tl_link_send(&B, "ZL1ABC-7", TL_PT_TEXT, (const uint8_t *)"still here", 10, true, sim_ms) >= 0,
		      "(a message for it)");
		for (int k = 0; k < 4000 && got_n == 0; k++)
			wire(&B, &A);
		check(got_n == 1 && strcmp(got_text, "still here") == 0, "after all that a real message still gets through");
		tl_link_free(&A);
		tl_link_free(&B);
	}

	// ---- The GPS: random sentences, and real ones damaged ----------------------------------------------------------------
	static const char *const real[] = {
		"$GNRMC,092751.000,A,3909.1114,S,17534.8936,E,0.31,356.6,221226,,,A*7B\r\n",
		"$GNGGA,092751.000,3909.1114,S,17534.8936,E,1,09,0.9,1341.0,M,22.3,M,,*4A\r\n",
		"$GPGSV,3,1,11,02,45,123,40,05,60,201,38,12,10,300,20,25,30,050,35*7F\r\n",
		"$GNGSA,A,3,02,05,12,25,,,,,,,,,1.8,0.9,1.5*2B\r\n",
	};
	for (int i = 0; i < rounds * 4; i++) {
		char line[200];
		if (i % 3 == 0) {
			int n = (int)(rnd() % 150u);
			for (int k = 0; k < n; k++)
				line[k] = (char)(1 + rnd() % 255u);
			line[n] = 0;
		} else {
			snprintf(line, sizeof(line), "%s", real[rnd() % 4u]);
			int n = (int)strlen(line);
			for (int k = 0; k < 3; k++)
				line[rnd() % (unsigned)n] = (char)(i % 2 ? ',' : 1 + rnd() % 255u);
			if (i % 7 == 0)
				line[rnd() % (unsigned)n] = 0;
		}
		sim_gps(line);
		if (i % 4 == 0)
			sim_gps("\r\n");
		gps_poll();
		sim_ms += 20;
	}
	sim_gps("\r\n");
	gps_poll();
	sim_ms += 30000;	// whatever position the damaged ones gave is stale by now
	navigate_poll(sim_ms);
	nmea("GNGGA,101500.00,3724.5000,S,17540.2500,E,1,09,0.9,35.0,M,0.0,M,,");
	nmea("GNRMC,101500.00,A,3724.5000,S,17540.2500,E,0.0,0.0,231226,,,A");
	gps_poll();
	navigate_poll(sim_ms);
	nav_view_t v;
	navigate_view(&v);
	snprintf(what, sizeof(what), "the GPS: after %d sentences a real one still gives the position it says (%d, %d)", rounds * 4,
		 (int)v.pos.lat, (int)v.pos.lon);
	check(G.fix && v.fix && abs(v.pos.lat - -374083333) < 200 && abs(v.pos.lon - 1756708333) < 200, what);

	// ---- The Kestrel's Bluetooth advertisements ---------------------------------------------------------------------------
	int kestrels = 0;
	for (int i = 0; i < rounds * 4; i++) {
		uint8_t d[64];
		size_t n = rnd() % 64u;
		int32_t out;
		bl_adv_t a;
		memset(&a, 0, sizeof(a));
		fill(d, sizeof(d));
		bl_adv_parse(d, n, &a);
		kestrels += bl_is_kestrel(&a);
		(void)bl_kestrel_value(d, n % 6u, (int)(rnd() % 12u) - 2, &out);
	}
	snprintf(what, sizeof(what), "Bluetooth: of %d random advertisements %d are taken for a Kestrel", rounds * 4, kestrels);
	check(kestrels == 0, what);

	// ---- Map tiles off the card ---------------------------------------------------------------------------------------
	{
		static unsigned char tile[70000];
		char dir[300];
		bool empty;
		int drawn = 0;
		for (int i = 0; i < rounds / 3; i++) {
			unsigned fmt = (unsigned)(i % 2);
			uint32_t n, says;
			if (fmt == 0) {
				// a map tile: a count of colors, the colors, then what should be a packed picture
				n = 1 + rnd() % 3000u;
				fill(tile, n);
				if (i % 4 == 0)
					tile[0] = (unsigned char)(rnd() % 5u);
			} else {
				// a photo: the real one with bytes wrong, or cut short
				n = (uint32_t)sizeof(quad_jpeg);
				memcpy(tile, quad_jpeg, n);
				unsigned hits = 1 + rnd() % 6u;
				for (unsigned k = 0; k < hits; k++)
					tile[rnd() % n] = (unsigned char)rnd();
				if (i % 6 == 1)
					n = 1 + rnd() % n;
			}
			says = i % 5 == 0 ? rnd() % 4000u : n;	// and an index that says another length than is there
			snprintf(dir, sizeof(dir), "%s/maps/%s", root, fmt ? "aerial" : "topo");
			snprintf(cmd, sizeof(cmd), "mkdir -p %s/maps", root);
			if (i == 0)
				check(system(cmd) == 0, "(a folder for the maps)");
			write_block(dir, fmt, tile, n, says);
			if (tiles_open(root) && tiles_use(fmt ? TILES_AERIAL : TILES_TOPO))
				drawn += tiles_get(15, TX, TY, &empty) != NULL;
		}
		// Whole ones, in colors at random, but every third the bush's, which is also what dries at low water: read as the
		// sea floor's tiles and as the topo maps' without the topo, which look at how the colors lie
		static unsigned char pic[256 * 256], cell[256 * 256];
		int whole = 0, not_whole = 0;
		for (int i = 0; i < rounds / 20; i++) {
			unsigned colors = 1 + rnd() % 256u, grain = rnd() % 6u;
			tile[0] = (unsigned char)colors;	// (256 is 0)
			for (unsigned k = 0; k < colors; k++) {
				unsigned c = k % 3 == 1 ? 0xE758u : rnd();
				tile[1 + 2 * k] = (unsigned char)c;
				tile[2 + 2 * k] = (unsigned char)(c >> 8);
			}
			fill(cell, sizeof(cell));
			for (unsigned k = 0; k < sizeof(pic); k++) {	// (and every fifth has numbers past its colors)
				unsigned c = cell[(k / 256 >> grain) * 256 + (k % 256 >> grain)];
				pic[k] = (unsigned char)(i % 5 ? c % colors : c);
			}
			uLongf len = sizeof(tile) - 1 - 2 * colors;
			if (compress2(tile + 1 + 2 * colors, &len, pic, sizeof(pic), 1) != Z_OK)
				continue;	// (noise in 256 colors doesn't pack)
			for (int sea = 0; sea < 2; sea++) {
				snprintf(dir, sizeof(dir), "%s/maps/%s", root, sea ? "sea" : "topo");
				write_block(dir, 0, tile, (uint32_t)(1 + 2 * colors + len), (uint32_t)(1 + 2 * colors + len));
				const uint16_t *got = tiles_open(root) ? tiles_get_from(sea ? TILES_SEA : TILES_BARE, 15, TX, TY,
											&empty) : NULL;
				whole += got != NULL;
				not_whole += got == NULL;
			}
		}
		snprintf(what, sizeof(what), "map tiles: %d whole ones in random colors all draw, the sea floor's and bare ones",
			 whole);
		check(whole > 0 && !not_whole, what);
		snprintf(dir, sizeof(dir), "%s/maps/aerial", root);
		write_block(dir, 1, quad_jpeg, sizeof(quad_jpeg), (uint32_t)sizeof(quad_jpeg));
		const uint16_t *px = tiles_open(root) && tiles_use(TILES_AERIAL) ? tiles_get(15, TX, TY, &empty) : NULL;
		snprintf(what, sizeof(what), "map tiles: %d damaged ones (%d still drew something), and then a whole photo draws right",
			 rounds / 3, drawn);
		check(px != NULL && (px[64 * 256 + 64] >> 11) > 20 && (px[64 * 256 + 192] >> 11) < 10, what);
	}

	// ---- The sea floor's names off the card ----------------------------------------------------------------------------
	{
		static const char real_names[] = "# names 1\n"
			"-36.6400\t175.8700\tx\t0\t11\t22\tTe Whanganui-o-Hei /|Cathedral Cove Marine|Reserve: no fishing\n"
			"-36.6420\t175.8710\tp\t0\t12\t22\tNever Fail Rock\n"
			"-36.6440\t175.8650\tW\t1\t13\t13\tT\xC5\xAB" "hua Bay\n"
			"-36.6380\t175.8750\ta\t2\t14\t22\tRed Head\n"
			"-36.6410\t175.8720\ta<-36.6412,175.8690\t2\t10\t22\tShoe Island|(Motuhoa)\n";
		static const char telling[] = "\t\n|-.,019pwax<>^vo";	// what means something in it
		static uint8_t text[sizeof(real_names) + 400];
		char path[300];
		static nput_t put[NAMES_SHOWN];
		int kept = 0, placed = 0, off = 0;
		snprintf(cmd, sizeof(cmd), "mkdir -p %s/maps/sea", root);
		check(system(cmd) == 0, "(a folder for the names)");
		snprintf(path, sizeof(path), "%s/maps/sea/names.txt", root);
		for (int i = 0; i <= rounds; i++) {
			uint32_t n = (uint32_t)sizeof(real_names) - 1;
			memcpy(text, real_names, n);
			if (i < rounds && i % 3 == 0) {		// a right first line, and then anything
				n = 10 + rnd() % 400u;
				fill(text + 10, n - 10);
			} else if (i < rounds) {		// the real one with bytes wrong, or cut short
				for (unsigned k = 0; k < 1 + (unsigned)i % 9u; k++)
					text[10 + rnd() % (n - 10)] =
						i % 2 ? (uint8_t)telling[rnd() % (sizeof(telling) - 1)] : (uint8_t)rnd();
				if (i % 5 == 0)
					n = rnd() % n;
			}
			FILE *f = fopen(path, "wb");
			fwrite(text, 1, n, f);
			fclose(f);
			kept += names_open(root);
			nview_t view = { .zoom = 10 + i % 8, .fine = i & 1, .view = { 0, 20, 320, 240 }, .at = name_at,
					 .size = name_size, .gap = 6 };
			int m = names_place(&view, put);
			for (int k = 0; k < m; k++)
				if (put[k].w) {
					placed++;
					off += put[k].tx < 0 || put[k].ty < 20 || put[k].tx + put[k].w > 320 ||
					       put[k].ty + put[k].h > 240;
				}
		}
		snprintf(what, sizeof(what), "the sea floor's names: %d damaged lists (%d names kept, %d put on a map, %d off its "
			 "edge), and then the real one reads", rounds, kept, placed, off);
		check(names_n() == 5 && strcmp(names_at(2)->text, "T\x84hua Bay") == 0 && off == 0 && placed > 0, what);
	}

	snprintf(cmd, sizeof(cmd), "rm -rf %s", top);
	check(system(cmd) == 0, "(the folder cleared away)");
	printf("random: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
