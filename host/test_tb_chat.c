// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo Chat on the T-Beam, and the Wi-Fi it needs, on its two buttons (main/tbeam/tb_chat.c, main/net.c): the screens are the real ones,
// the Wi-Fi around and the other devices on it are played (net_host.c, chat_others.h). With a folder: pictures of the screens go there.
// With --shake seed steps: any presses and any packets, over and over
#include "app.h"
#include "aprs/ax25.h"
#include "chat_others.h"
#include "chatting.h"
#include "letters.h"
#include "net.h"
#include "tb_chat.h"
#include "tb_settings.h"
#include "tb_ui.h"
#include "tb_web.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern uint32_t sim_ms;
extern const char *sim_flash;
extern bool sim_net_lost;
extern int sim_nnets, sim_joins;
extern wifi_net_t sim_nets[8];
extern char sim_net_pw[65], sim_net_asked[65];
bool sim_sta_up(void);
void sim_key(int k);

static int checks, fails;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

static const char *shots;
static void shot(const char *name)
{
	char p[300];
	if (!shots)
		return;
	tb_dirty();
	tb_ui_run_once();
	snprintf(p, sizeof(p), "%s/%s.ppm", shots, name);
	FILE *f = fopen(p, "wb");
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", OLED_W * 3, OLED_H * 3);
	for (int y = 0; y < OLED_H * 3; y++)
		for (int x = 0; x < OLED_W * 3; x++) {
			const bool lit = hw_oled_fb()[y / 3 * OLED_W + x / 3];
			const unsigned char c[3] = { lit ? 205 : 10, lit ? 232 : 12, lit ? 255 : 16 };
			fwrite(c, 1, 3, f);
		}
	fclose(f);
}

static void run(uint32_t ms)
{
	for (uint32_t t0 = sim_ms; sim_ms - t0 < ms; sim_ms += 15) {
		tb_ui_run_once();
		tb_screens_poll();
		chat_net(net_up());
		(void)chat_step();
	}
}
static void key(int k)
{
	tb_wake();
	sim_key(k);
	run(30);
}
static void keys(int k, int n)
{
	while (n--)
		key(k);
}
static bool on(const char *title) { return tb_top()->title && !strcmp(tb_top()->title, title); }

// Text a letter at a time, as a person does it: along the strip to each, held to use it. pass: the strip that a password has
static void type(const char *t, bool pass)
{
	static const char text[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,?!-'/:()@#&+=", all[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,?!-'/:()@#&+=_*$%;\"<>[]{}\\|~^`";
	const char *strip = pass ? all : text;
	const int n = 3 + (int)strlen(strip);
	int at = 4;				// (it begins on the A, in capitals)
	bool lower = false;
	for (;; t++) {
		const bool small = *t >= 'a' && *t <= 'z';
		const bool letter = small || (*t >= 'A' && *t <= 'Z');
		int to[2], k = 0;
		if (*t && letter && small != lower) {
			to[k++] = 2;		// aA
			lower = small;
		}
		to[k++] = !*t ? 0 : 3 + (int)(strchr(strip, small ? *t - 32 : *t) - strip);
		for (int i = 0; i < k; i++) {
			const int fwd = (to[i] - at + n) % n;
			keys(fwd <= n / 2 ? K_NEXT : K_PREV, fwd <= n / 2 ? fwd : n - fwd);
			at = to[i];
			key(K_OK);
		}
		if (!*t)
			return;
	}
}

static void test_letters(void)
{
	char b[80];
	CHECK(text_show(b, sizeof(b), "Caf\xC3\xA9 K\xC4\x81k\xC4\x81 5\xC2\xB0 \xC2\xAB\xC3\x9F\xC2\xBB") && !strcmp(b, "Cafe Kaka 5\xB0 \"s\""));
}

static void test_wifi(void)
{
	net_view_t v;
	snprintf(sim_net_pw, sizeof(sim_net_pw), "Tea_4 two|~ `\\");
	sim_nets[0] = (wifi_net_t){ "Hill Road", -52, WA_WPA2 };
	sim_nets[1] = (wifi_net_t){ "Caf\xC3\xA9", -66, WA_OPEN };
	sim_nets[2] = (wifi_net_t){ "Office", -70, WA_COMPANY };
	sim_nnets = 3;
	// ---- the phone app before there is any: it looks at what is around first, for its settings page to offer
	net_seen_t n[NET_LIST];
	tb_home();
	key(K_OK);
	keys(K_NEXT, 6);
	key(K_OK);
	CHECK(on("Wi-Fi: phone app") && !tb_web_on() && net_list(n, NET_LIST) == 0);
	run(3000);
	CHECK(tb_web_on() && !sim_sta_up() && net_list(n, NET_LIST) == 3);
	key(K_BACK);
	run(300);
	net_view(&v);
	CHECK(!tb_web_on() && !sim_sta_up() && !v.on && v.state == NS_OFF);
	tb_home();
	key(K_OK);
	keys(K_NEXT, 4);
	key(K_OK);
	CHECK(on("Tropo Chat") && !chat_on());
	shot("0_chat_off");
	key(K_NEXT);
	key(K_OK);
	CHECK(on("Wi-Fi") && !sim_sta_up());
	shot("1_wifi_off");
	key(K_OK);
	run(4000);
	net_view(&v);
	CHECK(v.on && v.state == NS_NONE && sim_sta_up());
	shot("2_wifi_list");
	keys(K_NEXT, 2);
	key(K_OK);
	CHECK(on("Hill Road"));
	shot("3_wifi_password");
	type("nope", true);
	CHECK(on("Wi-Fi") && sim_joins == 0);
	run(3000);
	key(K_OK);
	type("Tea_4 two|~ `\\", true);
	run(4000);
	net_view(&v);
	CHECK(!strcmp(sim_net_asked, sim_net_pw) && net_up() && !strcmp(v.ssid, "Hill Road"));
	shot("4_wifi_on");
	key(K_NEXT);
	key(K_OK);
	CHECK(on("Sure?"));
	shot("5_wifi_open");
	key(K_BACK);
	key(K_NEXT);
	key(K_OK);
	CHECK(on("Wi-Fi") && sim_joins == 1);	// (the office's)
	run(3000);
	// ---- the phone app has the chip while its screen is up, and then it is back on the network
	tb_home();
	run(100);
	shot("6_home_wifi");
	key(K_OK);
	keys(K_NEXT, 6);
	key(K_OK);
	CHECK(on("Wi-Fi: phone app") && !tb_web_on());
	run(600);
	CHECK(tb_web_on() && !sim_sta_up() && !net_up());
	key(K_BACK);
	CHECK(!tb_web_on());
	run(6000);
	CHECK(net_up());
	tb_home();
}

// What another station sends, as the link hands it on
static void aprs_from(const char *from, const char *info)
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

static void test_everyone(void)		// a message by radio to everyone: a row that says so, and what comes to everyone says so too
{
	const settings_t was = S;
	snprintf(S.call, sizeof(S.call), "ZL0TST");
	S.ssid = 7;
	S.radio_on = R.present = true;
	msg_delete_all();
	tb_show_page(3);
	run(100);
	key(K_OK);
	CHECK(on("Messages"));
	key(K_NEXT);			// (from Tropo Chat)
	shot("p_messages_row");
	key(K_OK);
	CHECK(on("To everyone"));	// what to say: the set replies, or typed
	shot("q_to_everyone");
	keys(K_NEXT, tb_reply_count());
	key(K_OK);
	CHECK(on("Message"));
	type("Hut full", false);
	CHECK(msg_count() == 1 && !strcmp(msg_at(0)->peer, "ALL") && msg_at(0)->flags & MSG_ALL && !strcmp(msg_at(0)->text, "Hut full"));
	shot("r_sending");
	tb_home();
	run(3000);
	aprs_from("ZL2XYZ-9", ":ALL      :River is up, use the bridge");
	run(100);
	shot("s_came");
	tb_show_page(3);
	run(4000);
	shot("t_page");
	key(K_OK);
	CHECK(on("Messages") && msg_unread() == 0);
	shot("u_list");
	key(K_OK);
	CHECK(on("Message"));
	shot("v_message");
	key(K_OK);
	CHECK(on("Reply"));		// to them all, or to the one who sent it
	shot("w_reply");
	key(K_NEXT);
	key(K_OK);
	CHECK(on("To ZL2XYZ-9"));
	tb_home();
	msg_delete_all();
	S = was;
	tb_home();
	run(3000);
}

static void test_chat(void)
{
	chat_post_t p;
	chat_there_t t[8];
	tb_show_page(3);			// Messages
	run(100);
	shot("a_messages_page");
	key(K_OK);
	CHECK(on("Messages"));
	shot("b_messages");
	key(K_OK);
	CHECK(on("Tropo Chat") && chat_on() && chat_count() == 0);
	shot("c_chat_nobody");
	co_hello(CHAT_TABLET, "Kiri");
	co_hello(CHAT_PI, "");
	run(200);
	CHECK(chat_there(t, 8) == 2);
	// ---- the name, from the end of the list: one before the first row is the last one
	keys(K_PREV, 3);
	key(K_OK);
	CHECK(on("Your name"));
	shot("d_name");
	type("Ana", false);
	char u[CHAT_NAME + 1];
	CHECK(on("Tropo Chat") && chat_name(u, sizeof(u)) && !strcmp(u, "Ana"));
	key(K_NEXT);
	key(K_OK);
	CHECK(on("Here now"));
	shot("e_here_now");
	key(K_OK);
	key(K_NEXT);
	key(K_OK);
	CHECK(on("Tropo Chat"));		// (what it is, whole)
	shot("f_what_it_is");
	keys(K_NEXT, 20);
	shot("g_what_it_is_end");
	key(K_OK);
	// ---- one of the set replies, and one typed
	key(K_NEXT);
	key(K_OK);
	CHECK(on("To everyone here"));
	shot("h_write");
	keys(K_NEXT, 3);
	key(K_OK);
	CHECK(on("Tropo Chat") && chat_count() == 1 && chat_get(0, &p) && !strcmp(p.text, "On my way") && !strcmp(p.who, "Ana") && p.flags & CHAT_MINE && p.kind == CHAT_TBEAM);
	run(3000);
	key(K_OK);
	keys(K_PREV, 1);
	key(K_OK);
	CHECK(on("To everyone"));
	type("Tea is on.", false);
	CHECK(chat_count() == 2 && chat_get(1, &p) && !strcmp(p.text, "Tea is on."));
	run(3000);
	// ---- others write: on the board while it is looked at, a line over whatever else is up, and the screen is woken for it
	co_says(CHAT_TABLET, 0x1111, 0, "Kiri", "Two sugars, thanks");
	run(100);
	CHECK(chat_count() == 3 && !chat_unread());
	shot("i_board");
	tb_home();
	hw_oled_on(false);
	co_says(CHAT_PI, 0x2222, 0, "", "The Pi's own words, long enough to go over more lines than the screen has: a front is due at about six, so the boat stays on the trailer until the morning, and then we'll see.");
	run(100);
	CHECK(chat_unread() == 1 && hw_oled_is_on());
	shot("j_news");
	run(3000);
	shot("k_home_new");
	tb_show_page(3);
	run(100);
	shot("l_messages_page_new");
	key(K_OK);
	shot("m_messages_new");
	key(K_OK);
	run(100);
	CHECK(on("Tropo Chat") && !chat_unread());
	// ---- read one after another: on past the end of one is the next
	for (int i = 0; chat_get(i, &p); i++)
		if (p.id == 0x2222)
			keys(K_NEXT, 2 + chat_count() - 1 - i);
	key(K_OK);
	shot("n_one");
	keys(K_NEXT, 4);
	shot("o_one_end");
	keys(K_NEXT, 1);
	shot("p_next");
	key(K_OK);				// (answered: that is a message to everybody too)
	CHECK(on("To everyone here"));
	key(K_BACK);
	key(K_BACK);
	CHECK(on("Tropo Chat"));
	// ---- a photo: that there is one, and how to see it
	co_post(CHAT_TABLET, 0x3333, 0, 0, "Kiri", "Look at that", (const uint8_t *)"not one, but nobody looks", 25, 640, 480);
	run(100);
	for (int i = 0; chat_get(i, &p); i++)
		if (p.id == 0x3333) {
			tb_home();
			tb_chat_open();
			keys(K_NEXT, 2 + chat_count() - 1 - i);
		}
	shot("q_board_photo");
	key(K_OK);
	shot("r_photo");
	key(K_BACK);
	// ---- one's own taken down
	int at = -1;
	for (int i = 0; chat_get(i, &p); i++)
		if (!strcmp(p.text, "On my way"))
			at = chat_count() - 1 - i;
	tb_home();
	tb_chat_open();
	keys(K_NEXT, 2 + at);
	key(K_OK);
	key(K_OK);
	CHECK(on("Sure?"));
	shot("s_take_down");
	key(K_PREV);
	key(K_OK);
	const int k = chat_count();
	bool there = false;
	for (int i = 0; chat_get(i, &p); i++)
		there |= !strcmp(p.text, "On my way");
	CHECK(!there && k == 4 && on("Tropo Chat"));
	// ---- off the Wi-Fi it is there still, and what is written goes out later
	net_set(false);
	run(3000);
	CHECK(!chat_on() && chat_count() == k);
	tb_home();
	tb_chat_open();
	shot("t_off_again");
	key(K_OK);
	key(K_OK);
	CHECK(chat_count() == k + 1);
	shot("u_later");
	tb_home();
}

static uint32_t seed = 1;
static uint32_t rnd(uint32_t n)
{
	seed = seed * 1103515245u + 12345u;
	return (seed >> 8) % n;
}
static void shake(int steps)
{
	static const char *const said[] = { "", "Kettle is on", "K\xC4\x81k\xC4\x81 at the hut", "A line\nand another\n\nand the last of them, which goes on for some way",
					    "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx" };
	static const char *const by[] = { "", "Kiri", "A name of 24 bytes, whole", "\xF0\x9F\x91\x8D" };
	static const int k[] = { K_NEXT, K_NEXT, K_NEXT, K_PREV, K_PREV, K_OK, K_OK, K_BACK };
	snprintf(sim_net_pw, sizeof(sim_net_pw), "correct horse");
	for (int i = 0; i < steps; i++) {
		const int kind = (int)rnd(CHAT_KINDS);
		chat_post_t p;
		switch (rnd(14)) {
		case 0:
			if (!rnd(3))
				tb_chat_open();
			break;
		case 1: co_hello(kind, by[rnd(4)]); break;
		case 2: co_says(kind, 1 + rnd(150), rnd(100000), by[rnd(4)], said[rnd(6)]); break;
		case 3: co_post(kind, 1 + rnd(150), 0, rnd(5000), by[rnd(4)], said[rnd(6)], (const uint8_t *)"a photo", 7, 320, 240); break;
		case 4: co_post(kind, 1 + rnd(150), CHAT_GONE, 0, "", "", NULL, 0, 0, 0); break;
		case 5:
			sim_nnets = (int)rnd(7);
			for (int j = 0; j < sim_nnets; j++) {
				snprintf(sim_nets[j].ssid, sizeof(sim_nets[j].ssid), "%s %u", rnd(2) ? "Hut" : "W\xC4\x81hi", (unsigned)rnd(9));
				sim_nets[j].rssi = (int8_t)(-40 - (int)rnd(50));
				sim_nets[j].auth = (uint8_t)rnd(6);
			}
			sim_net_lost = !rnd(3);
			break;
		case 6:
			if (rnd(2) && chat_count() && chat_get((int)rnd((uint32_t)chat_count()), &p))
				(void)chat_down(p.id);
			break;
		case 7: run(rnd(5) ? rnd(2000) : rnd(70000)); break;
		default: key(k[rnd(sizeof(k) / sizeof(k[0]))]); break;
		}
		if (!rnd(60))
			tb_home();
		run(15);
	}
	printf("T-Beam's chat shaken: %d steps, %d failed\n", steps, fails);
}

int main(int argc, char **argv)
{
	static char root[60], cmd[100];
	snprintf(root, sizeof(root), "/tmp/tbeam-chat-%d", (int)getpid());
	mkdir(root, 0755);
	sim_flash = root;
	hw_init();
	settings_load();
	tb_settings_load();
	snprintf(S.call, sizeof(S.call), "ZL0TST");
	app_set_time(851811300u);		// 29 December 2026, 11:15 in New Zealand's summer
	chatting_start();
	net_boot();
	tb_screens_start();
	if (argc > 3 && !strcmp(argv[1], "--shake")) {
		seed = (uint32_t)atoi(argv[2]);
		shake(atoi(argv[3]));
	} else {
		shots = argc > 1 ? argv[1] : NULL;
		test_letters();
		test_wifi();
		test_chat();
		test_everyone();
		printf("T-Beam's chat and Wi-Fi: %d checks, %d failed\n", checks, fails);
	}
	snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	if (system(cmd) != 0)
		return 1;
	return fails ? 1 : 0;
}
