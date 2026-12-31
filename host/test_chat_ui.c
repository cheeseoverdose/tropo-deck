// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo Chat on the T-Deck, and the Wi-Fi it needs, with the keys a thumb makes (main/scr_chat.c, main/net.c, main/pics.c): the screens
// are the real ones on the real toolkit, the Wi-Fi around and the other devices on it are played (net_host.c, chat_others.h).
// With a folder: pictures of the pages go there. With --shake seed steps: any keys and any packets, over and over
#include "app.h"
#include "chat_others.h"
#include "chatting.h"
#include "jpgenc.h"
#include "letters.h"
#include "net.h"
#include "pics.h"
#include "picture.h"
#include "ui/ui.h"
#include "web.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern uint32_t sim_ms;
extern const char *sim_sd, *sim_flash;
extern bool sim_sd_out, sim_net_lost, sim_net_broken;
extern int sim_beeps, sim_nnets, sim_joins;
extern wifi_net_t sim_nets[8];
extern char sim_net_pw[65], sim_net_asked[65];
extern uint64_t sim_net_time;
bool sim_sta_up(void);
void sim_key(int k);

static int checks, fails;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

static const char *shots;
static void shot(const char *name)
{
	if (!shots)
		return;
	char p[300];
	ui_dirty();
	ui_run_once();
	snprintf(p, sizeof(p), "%s/%s.ppm", shots, name);
	FILE *f = fopen(p, "wb");
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", LCD_W, LCD_H);
	for (int i = 0; i < LCD_W * LCD_H; i++) {
		const uint16_t c = hw_fb()[i];
		const unsigned char rgb[3] = { (unsigned char)((c >> 11) << 3), (unsigned char)((c >> 5 & 63) << 2), (unsigned char)((c & 31) << 3) };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

// The T-Deck's loop, the photos' task and the network's, for so long
static void run(uint32_t ms)
{
	for (uint32_t t0 = sim_ms; sim_ms - t0 < ms; sim_ms += 15) {
		ui_run_once();
		scr_extra_poll();
		scr_chat_poll();
		(void)pics_step();
		chat_net(net_up());
		(void)chat_step();
	}
}
static void key(int k)
{
	sim_key(k);
	run(30);
}
static void keys(int k, int n)
{
	while (n--)
		key(k);
}
static void type(const char *t)
{
	for (; *t; t++)
		key(*t);
}
static bool on(const char *title) { return ui_top() && ui_top()->title && !strcmp(ui_top()->title, title); }
static void to_row(const char *label)		// in the list that is on top
{
	const list_t *l = (const list_t *)ui_top();
	for (int i = 0; i < l->count(l->ctx); i++) {
		row_t r;
		memset(&r, 0, sizeof(r));
		l->row(l->ctx, l->s.sel, &r);
		if (!strcmp(r.label, label))
			break;
		key(K_DOWN);
	}
}
static void open_row(const char *label)		// ... and pressed
{
	to_row(label);
	key(K_OK);
}

// ---- Photos made here -----------------------------------------------------------------------------------------------------
static int mw, mh;
static void rows(void *ctx, int y, int n, uint8_t *rgb)	// blue at the left to green at the right, and a red corner at the top left
{
	(void)ctx;
	for (int j = 0; j < n; j++)
		for (int x = 0; x < mw; x++, rgb += 3) {
			const bool red = x < mw / 4 && y + j < mh / 4;
			rgb[0] = red ? 230 : 20;
			rgb[1] = (uint8_t)(red ? 20 : 220 * x / mw);
			rgb[2] = (uint8_t)(red ? 20 : 220 - 220 * x / mw);
		}
}
static uint8_t *make(int w, int h, int quality, size_t *n)
{
	uint8_t *out = NULL;
	mw = w;
	mh = h;
	CHECK(jpg_encode_mem((jpg_enc_t){ .w = w, .h = h, .quality = quality, .rows = rows }, 8u << 20, &out, n));
	return out;
}
// ... with what a camera writes in front of it: which way up, and a note
static void put_file(const char *path, const uint8_t *jpg, size_t n, int way)
{
	static const uint8_t note[] = { 0xFF, 0xFE, 0, 12, 'A', ' ', 's', 'e', 'c', 'r', 'e', 't', '.', '.' };
	uint8_t e[] = { 0xFF, 0xE1, 0, 34, 'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1, 1, 0x12, 0, 3, 0, 0, 0, 1, 0, (uint8_t)way, 0, 0, 0, 0, 0, 0 };
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL);
	if (!f)
		return;
	fwrite(jpg, 1, 2, f);
	if (way) {
		fwrite(e, 1, sizeof(e), f);
		fwrite(note, 1, sizeof(note), f);
	}
	fwrite(jpg + 2, 1, n - 2, f);
	fclose(f);
}
static bool has(const uint8_t *b, size_t n, const char *what)
{
	for (size_t i = 0; i + strlen(what) <= n; i++)
		if (!memcmp(b + i, what, strlen(what)))
			return true;
	return false;
}
static int red_at(const uint16_t *px, int w, int h)	// which corner is red: 0 top left, 1 top right, 2 bottom right, 3 bottom left; -1 none
{
	const int at[4] = { h / 16 * w + w / 16, h / 16 * w + w - 1 - w / 16, (h - 1 - h / 16) * w + w - 1 - w / 16, (h - 1 - h / 16) * w + w / 16 };
	int r = -1;
	for (int i = 0; i < 4; i++)
		if ((px[at[i]] >> 11) > 20 && (px[at[i]] >> 5 & 63) < 20)
			r = i;
	return r;
}

static char root[200], inside[220];	// its card, and its own flash
static void test_letters(void)
{
	char b[80];
	CHECK(text_show(b, sizeof(b), "Kia ora") == 7 && !strcmp(b, "Kia ora"));
	CHECK(text_show(b, sizeof(b), "K\xC4\x81k\xC4\x81 at the hut \xE2\x80\x93 \xE2\x80\x9Cyes\xE2\x80\x9D\xE2\x80\xA6") && !strcmp(b, "Kaka at the hut - \"yes\"..."));
	CHECK(text_show(b, sizeof(b), "Caf\xC3\xA9 5\xC2\xB0") && !strcmp(b, "Caf\xE9 5\xB0"));
	CHECK(text_show(b, sizeof(b), "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD ok \xF0\x9F\x90\x99") && !strcmp(b, "[thumbs up] ok ?"));
	CHECK(text_show(b, sizeof(b), "a\xFF" "b\xC4") && !strcmp(b, "a?b?"));
	CHECK(text_show(b, 4, "\xF0\x9F\x91\x8D") == 0 && !b[0] && text_show(b, 4, "abcdef") == 3 && !strcmp(b, "abc"));
	CHECK(text_show(b, sizeof(b), "one\ntwo\tthree\x01") && !strcmp(b, "one\ntwo three"));
}

static void test_when(void)
{
	char b[24];
	chat_post_t p = { .t = 0 };
	const uint32_t was = app_time();
	app_set_time(851811300u);		// 29 December 2026, 11:15 in New Zealand's summer
	p.t = co_now();
	chat_when(b, sizeof(b), &p);
	CHECK(!strcmp(b, "11:15"));
	p.t -= 12 * 3600;
	chat_when(b, sizeof(b), &p);
	CHECK(!strcmp(b, "Mon 23:15"));
	p.t -= 9 * 86400;
	chat_when(b, sizeof(b), &p);
	CHECK(!strcmp(b, "19 Dec"));
	p.t = 951782400u + 43200u;		// 29 February 2000, noon by Greenwich
	chat_when(b, sizeof(b), &p);
	CHECK(!strcmp(b, "1 Mar"));
	p.t = 951782400u + 3600u;
	chat_when(b, sizeof(b), &p);
	CHECK(!strcmp(b, "29 Feb"));
	p.t = co_now() + 86400;			// its clock is ahead of this one's
	chat_when(b, sizeof(b), &p);
	CHECK(!strcmp(b, "30 Dec"));
	p.t = co_now();
	p.flags = CHAT_GUESS;
	chat_when(b, sizeof(b), &p);
	CHECK(!b[0]);
	app_set_time(was);
}

static void test_wifi(void)
{
	net_view_t v;
	net_seen_t n[NET_LIST];
	char b[40];
	snprintf(sim_net_pw, sizeof(sim_net_pw), "correct horse");
	sim_nets[0] = (wifi_net_t){ "Far Away", -81, WA_WPA2 };
	sim_nets[1] = (wifi_net_t){ "Hill Road", -52, WA_WPA2 };
	sim_nets[2] = (wifi_net_t){ "Caf\xC3\xA9 M\xC4\x81ori", -66, WA_OPEN };
	sim_nets[3] = (wifi_net_t){ "Office", -58, WA_COMPANY };
	sim_nets[4] = (wifi_net_t){ "Hill Road", -70, WA_WPA2 };
	sim_nnets = 5;
	// ---- it is off until somebody turns it on
	run(500);
	net_view(&v);
	CHECK(!v.on && v.state == NS_OFF && !sim_sta_up() && !net_up());
	ui_home();
	scr_settings_open();
	open_row("Wi-Fi");
	CHECK(on("Wi-Fi"));
	shot("w0_wifi_off");
	key(K_OK);
	run(400);
	net_view(&v);
	CHECK(v.on && v.state == NS_LOOKING && sim_sta_up());
	run(2500);
	CHECK(net_list(n, NET_LIST) == 4 && !strcmp(n[0].ssid, "Hill Road") && n[0].rssi == -52 && !strcmp(n[3].ssid, "Far Away"));
	net_line(b, sizeof(b));
	CHECK(!strcmp(b, "None it knows is near"));
	shot("w1_wifi_list");
	// ---- the wrong password, one that can't be one, and the right one
	open_row("Hill Road");
	CHECK(on("Hill Road"));
	type("short");
	shot("w2_wifi_password");
	key(K_OK);
	CHECK(on("Wi-Fi") && sim_joins == 0);
	key(K_OK);
	type("wrong horse");
	key(K_OK);
	run(400);
	CHECK(sim_joins == 1 && !strcmp(sim_net_asked, "wrong horse"));
	run(4000);
	net_view(&v);
	CHECK(v.state == NS_NONE && strstr(v.why, "didn't take that password") && sim_joins == 1);
	shot("w3_wifi_wrong");
	key(K_OK);
	type("correct horse");
	key(K_OK);
	run(4000);
	net_view(&v);
	CHECK(net_up() && v.state == NS_ON && !strcmp(v.ssid, "Hill Road") && !strcmp(v.ip, "192.168.1.57") && !v.why[0] && v.rssi == -52);
	shot("w4_wifi_on");
	// ---- it is kept, and gone back to by itself when it has been away, or after the T-Deck has been off
	CHECK(net_list(n, NET_LIST) == 4 && n[0].kept && !n[1].kept);
	sim_net_lost = true;
	run(1000);
	CHECK(!net_up());
	run(9000);
	sim_net_lost = false;
	run(45000);
	CHECK(net_up());
	net_set(false);
	run(400);
	CHECK(!sim_sta_up() && !net_up());
	const int j = sim_joins;
	net_set(true);
	run(6000);
	CHECK(net_up() && sim_joins == j + 1 && !strcmp(sim_net_asked, "correct horse"));
	// ---- the row that is picked stays on its network when the list is another
	to_row("Hill Road");			// (turned off, there was the first row alone)
	sim_nets[5] = (wifi_net_t){ "Louder", -40, WA_WPA2 };
	sim_nnets = 6;
	net_look();
	run(3000);
	CHECK(net_list(n, NET_LIST) == 5 && !strcmp(n[0].ssid, "Louder"));
	key(K_OK);
	CHECK(on("Hill Road"));			// what can be done with one that is kept
	shot("w5_wifi_kept");
	key(K_BKSP);
	sim_nnets = 5;
	net_look();
	run(3000);
	// ---- one with no password asks first; one that wants a user name says so
	const int before = sim_joins;
	keys(K_DOWN, 1);
	key(K_OK);
	CHECK(on("Wi-Fi") && sim_joins == before);	// (the office's)
	key(K_DOWN);
	key(K_OK);
	CHECK(on("Are you sure?"));
	shot("w6_wifi_open");
	key(K_DOWN);
	key(K_OK);
	run(3000);
	net_view(&v);
	CHECK(net_up() && !strcmp(v.ssid, "Caf\xC3\xA9 M\xC4\x81ori") && !sim_net_asked[0]);
	net_line(b, sizeof(b));
	CHECK(!strcmp(b, "On Caf\xE9 Maori"));
	// ---- forgotten: it is left, and not gone back to
	key(K_OK);
	keys(K_DOWN, 2);
	key(K_OK);
	run(500);
	CHECK(!net_up());
	run(30000);
	net_view(&v);
	CHECK(net_up() && !strcmp(v.ssid, "Hill Road"));
	// ---- the phone app has the chip while its page is up, and then it is back on the network
	ui_home();
	scr_phone_open();
	CHECK(!web_on());
	run(600);
	CHECK(web_on() && !sim_sta_up() && !net_up());
	net_line(b, sizeof(b));
	CHECK(!strcmp(b, "Lent to the phone app"));
	shot("w7_phone_app");
	key(K_BKSP);
	run(200);
	CHECK(!web_on());
	run(6000);
	CHECK(net_up());
	// ---- the time from the network, for a T-Deck whose GPS has none
	app_set_time(0);
	sim_net_time = 1798496100000ull;	// (28 December 2026)
	net_set(false);
	run(400);
	net_set(true);
	run(6000);
	CHECK(net_up() && co_now() >= 1798496100u && co_now() < 1798496200u);
	// ---- a chip that doesn't start says so, and is tried again when it is turned on again
	net_set(false);
	run(400);
	sim_net_broken = true;
	net_set(true);
	run(2000);
	net_view(&v);
	CHECK(v.state == NS_FAILED && v.why[0]);
	sim_net_broken = false;
	run(2000);
	CHECK(!sim_sta_up());
	net_set(true);
	run(6000);
	CHECK(net_up());
	ui_home();
}

static void test_pics(void)
{
	char path[300];
	size_t n = 0;
	int w = 0, h = 0, state = 0;
	uint8_t *jpg = make(640, 480, 85, &n), *out = NULL;
	uint32_t k = 0;
	uint16_t pw = 0, ph = 0;
	// ---- each way up, small and large
	static const int corner[9] = { 0, 0, -1, 2, -1, -1, 1, -1, 3 };	// where the red corner goes, by what the camera wrote
	for (int way = 1; way < 9; way++) {
		if (corner[way] < 0)
			continue;
		snprintf(path, sizeof(path), "%s/turned%d.jpg", root, way);
		put_file(path, jpg, n, way);
		CHECK(pics_get((uint64_t)way, path, 160, 120, &w, &h, &state) == NULL && state == PIC_COMING);
		while (pics_step())
			;
		const uint16_t *px = pics_get((uint64_t)way, path, 160, 120, &w, &h, &state);
		CHECK(px && state == PIC_HERE && w == (way > 4 ? 90 : 160) && h == 120 && red_at(px, w, h) == corner[way]);
	}
	pics_let_go();
	CHECK(pics_get(1, path, 160, 120, &w, &h, &state) == NULL && state == PIC_COMING);
	// ---- nothing that can be shown
	snprintf(path, sizeof(path), "%s/none.jpg", root);
	CHECK(!pics_get(99, path, 160, 120, &w, &h, &state));
	put_file(path, (const uint8_t *)"\xFF\xD8 not a picture at all, whatever it is called", 40, 0);
	CHECK(!pics_get(98, path, 160, 120, &w, &h, &state));
	while (pics_step())
		;
	CHECK(!pics_get(99, path, 160, 120, &w, &h, &state) && state == PIC_NONE && !pics_get(98, path, 160, 120, &w, &h, &state) && state == PIC_NONE);
	CHECK(pics_pack(path));
	while (pics_step())
		;
	CHECK(pics_packed(&out, &k, &pw, &ph) == PACK_FAILED && pics_packed(&out, &k, &pw, &ph) == PACK_NONE);
	// ---- one to go on the board that does as it is goes as it is, without what the camera wrote
	snprintf(path, sizeof(path), "%s/turned1.jpg", root);
	CHECK(pics_pack(path) && !pics_pack(path) && pics_packed(&out, &k, &pw, &ph) == PACK_GOING);
	while (pics_step())
		;
	CHECK(pics_packed(&out, &k, &pw, &ph) == PACK_DONE && k == n && pw == 640 && ph == 480 && !memcmp(out, jpg, n) && !has(out, k, "Exif") && !has(out, k, "secret"));
	free(out);
	// ... one on its side is turned, and one that is too large made smaller
	snprintf(path, sizeof(path), "%s/turned6.jpg", root);
	CHECK(pics_pack(path));
	while (pics_step())
		;
	CHECK(pics_packed(&out, &k, &pw, &ph) == PACK_DONE && pw == 480 && ph == 640 && k <= CHAT_PHOTO && !has(out, k, "Exif"));
	free(out);
	free(jpg);
	jpg = make(3000, 2000, 95, &n);
	snprintf(path, sizeof(path), "%s/large.jpg", root);
	put_file(path, jpg, n, 1);
	CHECK(pics_pack(path));
	while (pics_step())
		;
	CHECK(pics_packed(&out, &k, &pw, &ph) == PACK_DONE && pw == 1280 && ph == 853 && k <= CHAT_PHOTO && k > 5000);
	free(out);
	free(jpg);
	pics_let_go();
}

static uint32_t seed = 1;
static uint32_t rnd(uint32_t n)
{
	seed = seed * 1103515245u + 12345u;
	return (seed >> 8) % n;
}

// A photo comes from whoever is on the Wi-Fi: broken ones by the hundred, to be shown and to be packed
static void test_broken(void)
{
	char path[300];
	size_t n = 0;
	int w = 0, h = 0, state = 0, shown = 0, went = 0;
	uint8_t *jpg = make(200, 150, 70, &n), *b = malloc(n + 64), *out = NULL;
	uint32_t k = 0;
	uint16_t pw = 0, ph = 0;
	snprintf(path, sizeof(path), "%s/broken.jpg", root);
	for (int i = 0; i < 600; i++) {
		size_t m = n;
		memcpy(b, jpg, n);
		for (int j = 1 + (int)rnd(6); j > 0; j--)	// (more of them near its start, where its tables are)
			b[rnd(rnd(2) ? 700 : (uint32_t)n)] = (uint8_t)rnd(256);
		if (!rnd(4))
			m = 2 + rnd((uint32_t)n - 2);
		put_file(path, b, m, (int)rnd(10));
		(void)pics_get(1000u + (unsigned)i, path, 1 + (int)rnd(320), 1 + (int)rnd(240), &w, &h, &state);
		while (pics_step())
			;
		shown += pics_get(1000u + (unsigned)i, path, 320, 240, &w, &h, &state) != NULL;
		while (pics_step())
			;
		const uint16_t *px = pics_get(1000u + (unsigned)i, path, 320, 240, &w, &h, &state);
		CHECK(state != PIC_COMING && (!px || (w > 0 && w <= 320 && h > 0 && h <= 240)));
		CHECK(pics_pack(path));
		while (pics_step())
			;
		const int s = pics_packed(&out, &k, &pw, &ph);
		CHECK(s == PACK_DONE || s == PACK_FAILED);
		if (s == PACK_DONE) {
			CHECK(k && k <= CHAT_PHOTO && pw && ph && pw <= CHAT_SIDE && ph <= CHAT_SIDE);
			free(out);
			went++;
		}
	}
	CHECK(went > 100 && went < 600);
	(void)shown;
	remove(path);
	free(b);
	free(jpg);
	pics_let_go();
}

static void test_chat(void)
{
	chat_post_t p;
	chat_ask_t ask;
	chat_there_t t[8];
	char path[300];
	size_t n = 0;
	// ---- off the Wi-Fi: it is at the top of Messages all the same, and says so
	net_set(false);
	run(500);
	ui_home();
	scr_messages_open();
	shot("c0_messages");
	key(K_OK);
	CHECK(on("Tropo Chat") && !chat_on() && chat_count() == 0);
	shot("c1_chat_no_wifi");
	keys(K_DOWN, 3);
	key(K_OK);
	CHECK(on("Wi-Fi"));
	key(K_OK);
	run(6000);
	CHECK(net_up() && chat_on());
	key(K_BKSP);
	CHECK(on("Tropo Chat"));
	shot("c2_chat_nobody");
	// ---- who else is on it
	co_hello(CHAT_TABLET, "Kiri");
	co_hello(CHAT_PI, "");
	run(200);
	CHECK(chat_there(t, 8) == 2);
	// ---- the first message asks for a name to go with it
	keys(K_UP, 3);
	key(K_OK);
	CHECK(on("Your name"));
	shot("c3_chat_name");
	type("Ana");
	key(K_OK);
	CHECK(on("To everyone here") && chat_count() == 0);
	type("Kettle is on");
	shot("c4_chat_writing");
	key(K_OK);
	CHECK(on("Tropo Chat") && chat_count() == 1 && chat_get(0, &p) && !strcmp(p.text, "Kettle is on") && !strcmp(p.who, "Ana") && p.flags & CHAT_MINE && p.kind == CHAT_TDECK && !chat_unread());
	run(3000);
	// ---- one of somebody else's while it is looked at isn't new; elsewhere it is, with a beep
	int beeps = sim_beeps;
	co_says(CHAT_TABLET, 0x1111, 0, "Kiri", "Two sugars, thanks");
	run(100);
	CHECK(chat_count() == 2 && !chat_unread() && sim_beeps == beeps);
	ui_home();
	co_says(CHAT_PI, 0x2222, 0, "", "The Pi's own words, long enough to go over a line or two of the board: a front is due at about six, so the boat stays on the trailer.");
	run(100);
	CHECK(sim_beeps == beeps + 1 && chat_unread() == 1);
	shot("c5_home_new");
	S.beep_msg = false;
	co_says(CHAT_PI, 0x2223, 0, "", "\xF0\x9F\x91\x8D");
	run(100);
	CHECK(sim_beeps == beeps + 1 && chat_unread() == 2);
	S.beep_msg = true;
	run(3000);
	scr_messages_open();
	shot("c6_messages_new");
	key(K_OK);
	run(100);
	CHECK(on("Tropo Chat") && !chat_unread());
	shot("c7_chat");
	// ---- typing begins one; the picked message stays picked when others come above it
	static const char *const x = "X marks the spot. This one is long enough to go on over more lines than there is room for in the box that it is typed in, so that what is being typed has to stay in sight while the beginning goes off at the top, and still all of it is posted when Enter is pressed at the very end of it. Nine lines of it is what it takes, and a little more to be sure.";
	type("X");
	CHECK(on("To everyone here"));
	type(x + 1);
	shot("c8_chat_long");
	key(K_OK);
	CHECK(on("Tropo Chat") && chat_get(chat_count() - 1, &p) && !strcmp(p.text, x));
	run(3000);
	keys(K_DOWN, 8);
	shot("c9_chat_down");
	run(3000);
	static uint16_t before[LCD_W * LCD_H];
	memcpy(before, hw_fb(), sizeof(before));
	co_says(CHAT_TABLET, 0x3333, 0, "Kiri", "Above all of them");
	run(100);
	CHECK(!memcmp(before, hw_fb(), sizeof(before)));	// (and nothing on the screen moves for it)
	shot("cA_chat_one_more");
	// ---- a photo of theirs: a place for it, the photo once it is here; by itself, kept, nobody else's to take down
	uint8_t *jpg = make(1280, 960, 80, &n);
	CHECK(n > 5000 && n <= CHAT_PHOTO);
	co_post(CHAT_TABLET, 0x4444, 0, 0, "Kiri", "Look at that", jpg, n, 1280, 960);
	run(300);
	CHECK(chat_ask(&ask) && ask.id == 0x4444 && ask.ip[0] == co_ip(CHAT_TABLET) && !chat_photo_here(0x4444));
	ui_home();
	scr_chat_open();
	keys(K_DOWN, 4);
	shot("cB_photo_coming");
	CHECK(chat_got(0x4444, jpg, (uint32_t)n) && chat_photo_here(0x4444));
	run(300);
	shot("cC_photo");
	key(K_OK);
	run(100);
	CHECK(on("Photo"));
	shot("cD_photo_alone");
	key(K_OK);
	CHECK(on("This photo"));
	shot("cE_photo_ways");
	key(K_OK);
	snprintf(path, sizeof(path), "ls %s/inbox | grep -c '^chat-.*4444.jpg$' > %s/n", root, root);
	CHECK(system(path) == 0);
	run(3000);
	key(K_BKSP);
	CHECK(on("Tropo Chat"));
	// ---- one from the card: looked at before it is posted, packed, with a few words
	snprintf(path, sizeof(path), "%s/photos", root);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/photos/20261229-hut.jpg", root);
	put_file(path, jpg, n, 6);
	keys(K_UP, 4);
	key(K_DOWN);
	key(K_OK);
	CHECK(on("Which photo?"));
	shot("cF_which_photo");
	key(K_DOWN);
	key(K_OK);
	run(200);
	CHECK(on("Photo"));
	shot("cG_photo_chosen");
	key(K_OK);
	CHECK(on("With the photo"));
	type("From up here");
	const int c = chat_count();
	key(K_OK);
	run(500);
	CHECK(on("Tropo Chat") && chat_count() == c + 1 && chat_get(c, &p) && !strcmp(p.text, "From up here") && p.w == 960 && p.h == 1280 && p.bytes > 3000 && chat_photo_here(p.id) && p.flags & CHAT_MINE);
	const uint64_t mine = p.id;
	run(3000);
	keys(K_DOWN, 4);
	run(100);
	shot("cH_photo_posted");
	// ---- one's own is taken down, everywhere, with its photo; the others stay
	key(K_OK);
	key(K_OK);
	key(K_DOWN);
	key(K_OK);
	CHECK(on("Are you sure?"));
	shot("cI_take_down");
	key(K_DOWN);
	key(K_OK);
	CHECK(on("Tropo Chat") && chat_count() == c && !chat_photo_here(mine));
	run(3000);
	// ... and one with words only, from the board itself
	ui_home();
	scr_chat_open();
	int at = -1;
	for (int i = 0; i < chat_count(); i++)
		if (chat_get(i, &p) && !strcmp(p.text, "Kettle is on"))
			at = chat_count() - 1 - i;
	CHECK(at >= 0);
	for (int i = 0; i < 80 && !on("Are you sure?"); i++) {	// (down through the long ones, until it is the one)
		key(K_DOWN);
		if (i >= at + 3) {
			key(K_OK);
			if (on("To everyone here") || on("Photo"))
				key(K_BKSP);
			if (on("Are you sure?")) {
				key(K_DOWN);
				key(K_OK);
				break;
			}
		}
	}
	bool there = false;
	for (int i = 0; chat_get(i, &p); i++)
		there |= !strcmp(p.text, "Kettle is on");
	CHECK(!there && on("Tropo Chat"));
	// ---- their message taken down goes here too
	const int k = chat_count();
	co_post(CHAT_TABLET, 0x1111, CHAT_GONE, 0, "Kiri", "", NULL, 0, 0, 0);
	run(100);
	CHECK(chat_count() == k - 1);
	// ---- without a card a few are kept in the T-Deck's own flash
	sim_sd_out = true;
	chat_card(8);
	run(100);
	CHECK(!chat_photo_here(0x4444));
	sim_sd_out = false;
	chat_card(CHAT_KEEP);
	run(300);
	CHECK(chat_photo_here(0x4444));
	// ---- with the screen out a new one is new wherever it was left: that puts the screen on, and there it is seen
	CHECK(on("Tropo Chat") && !chat_unread());
	ui_set_off(2);
	run(61000);
	CHECK(ui_out());
	beeps = sim_beeps;
	co_post(CHAT_TABLET, 0x8888, 0, 0, "Kiri", "Anybody up?", NULL, 0, 0, 0);
	run(500);
	CHECK(!ui_out() && sim_beeps == beeps + 1 && !chat_unread() && chat_count() == k);
	ui_set_off(UI_OFF_N - 1);
	co_post(CHAT_TABLET, 0x8888, CHAT_GONE, 0, "Kiri", "", NULL, 0, 0, 0);
	run(500);
	// ---- the network goes, and what is on the board stays; what is written now goes out later
	net_set(false);
	run(500);
	CHECK(!chat_on() && chat_count() == k - 1 && chat_there(t, 8) == 0);
	ui_home();
	scr_chat_open();
	key(K_OK);
	type("Later");
	key(K_OK);
	CHECK(chat_count() == k);
	shot("cJ_off_again");
	run(3000);
	S.night = true;
	gfx_theme(true);
	shot("cK_night");
	S.night = false;
	gfx_theme(false);
	snprintf(path, sizeof(path), "%s/chat.bin", inside);
	CHECK(access(path, F_OK) == 0);
	free(jpg);
	ui_home();
}

// ---- Any keys, and anything from the others ---------------------------------------------------------------------------------
static void shake(int steps)
{
	static const char *const said[] = { "", "Kettle is on", "K\xC4\x81k\xC4\x81 at the hut", "A line\nand another\n\nand the last of them, which goes on for some way",
					    "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx" };
	static const char *const by[] = { "", "Kiri", "A name of 24 bytes, whole", "\xF0\x9F\x91\x8D" };
	static const int k[] = { K_UP, K_DOWN, K_DOWN, K_DOWN, K_OK, K_OK, K_BKSP, K_BKSP, K_LEFT, K_RIGHT, K_MENU, 'a', ' ', 'q', '1' };
	size_t n = 0;
	uint8_t *jpg = make(320, 240, 60, &n);
	char path[300];
	snprintf(path, sizeof(path), "%s/some.jpg", root);
	put_file(path, jpg, n, 6);
	snprintf(sim_net_pw, sizeof(sim_net_pw), "correct horse");
	for (int i = 0; i < steps; i++) {
		const int kind = (int)rnd(CHAT_KINDS);
		chat_ask_t a;
		chat_post_t p;
		switch (rnd(16)) {
		case 0: scr_chat_open(); break;
		case 1: scr_wifi_open(); break;
		case 2: co_hello(kind, by[rnd(4)]); break;
		case 3: co_says(kind, 1 + rnd(150), rnd(100000), by[rnd(4)], said[rnd(6)]); break;
		case 4: co_post(kind, 1 + rnd(150), 0, rnd(5000), by[rnd(4)], said[rnd(6)], jpg, n, 320, 240); break;
		case 5:
			if (chat_ask(&a))
				(void)chat_got(a.id, rnd(3) ? jpg : NULL, (uint32_t)n);
			break;
		case 6: co_post(kind, 1 + rnd(150), CHAT_GONE, 0, "", "", NULL, 0, 0, 0); break;
		case 7:
			sim_nnets = (int)rnd(7);
			for (int j = 0; j < sim_nnets; j++) {
				snprintf(sim_nets[j].ssid, sizeof(sim_nets[j].ssid), "%s %u", rnd(2) ? "Hut" : "W\xC4\x81hi", (unsigned)rnd(9));
				sim_nets[j].rssi = (int8_t)(-40 - (int)rnd(50));
				sim_nets[j].auth = (uint8_t)rnd(6);
			}
			sim_net_lost = !rnd(3);
			break;
		case 8:
			if (rnd(2) && chat_count() && chat_get((int)rnd((uint32_t)chat_count()), &p))
				(void)chat_down(p.id);
			else if (!rnd(8))
				scr_phone_open();
			break;
		case 9: run(rnd(5) ? rnd(2000) : rnd(70000)); break;
		default: key(k[rnd(sizeof(k) / sizeof(k[0]))]); break;
		}
		if (!rnd(40))
			ui_home();
		run(15);
	}
	free(jpg);
	printf("T-Deck's chat shaken: %d steps, %d failed\n", steps, fails);
}

int main(int argc, char **argv)
{
	char cmd[300];
	snprintf(root, sizeof(root), "/tmp/tdeck-chat-%d", (int)getpid());
	mkdir(root, 0755);
	snprintf(inside, sizeof(inside), "%s/flash", root);
	mkdir(inside, 0755);
	sim_sd = root;
	sim_flash = inside;
	hw_init();
	settings_load();
	snprintf(S.call, sizeof(S.call), "ZL0TST");
	gfx_theme(false);
	app_set_time(851900000u);
	chatting_start();
	net_boot();
	ui_init();
	screens_start();
	ui_set_off(UI_OFF_N - 1);		// (the screen stays on, but for what tries it out)
	if (argc > 3 && !strcmp(argv[1], "--shake")) {
		seed = (uint32_t)atoi(argv[2]);
		shake(atoi(argv[3]));
	} else {
		shots = argc > 1 ? argv[1] : NULL;
		test_letters();
		test_when();
		test_wifi();
		test_pics();
		test_broken();
		test_chat();
		printf("T-Deck's chat and Wi-Fi: %d checks, %d failed\n", checks, fails);
	}
	pics_let_go();
	snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	if (system(cmd) != 0)
		return 1;
	return fails ? 1 : 0;
}
