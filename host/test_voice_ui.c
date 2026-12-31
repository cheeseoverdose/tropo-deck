// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Deck's Voice screens (main/scr_extra.c) with the keys a thumb makes: the trackball's press held as the talk
// key, the OK and the long press that press also sends, the space bar, Backspace, leaving the screen, the list of
// memos and the microphone test. The screens are the real ones, on the real toolkit; the microphone, the speaker,
// the keys and the clock stand in for the T-Deck's.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "app.h"
#include "companion.h"
#include "voice.h"
#include "ui/ui.h"

extern uint32_t sim_ms;
extern const char *sim_sd;
extern bool sim_cw_key;
extern const int16_t *sim_mic;
extern int sim_mic_pairs;
extern int sim_spk_n;
extern uint8_t sim_mic_gain;
bool sim_mic_on(void);
bool sim_spk_on(void);
void sim_key(int k);

static int checks, fails;
static void check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		fails++;
		printf("  FAIL %s\n", what);
	}
}

// Something like talking: a buzz that comes and goes four times a second, on the microphone's first input
static int16_t mic[2 * 16000 * 40];
static void babble(void)
{
	for (int i = 0; i < 16000 * 40; i++) {
		float t = (float)i / 16000.0f, env = sinf(3.14159f * 4.0f * t), v = 0;
		for (int h = 1; h < 12; h++)
			v += sinf(6.28318f * 130.0f * (float)h * t + (float)h) / (float)h;
		mic[2 * i] = (int16_t)(4000.0f * v * env * env);
	}
	sim_mic = mic;
	sim_mic_pairs = 16000 * 40;
}

// The UI's loop and the voice task for ms, in steps of 15 ms as the T-Deck's loop runs
static void run(uint32_t ms)
{
	uint32_t t0 = sim_ms;
	while (sim_ms - t0 < ms) {
		uint32_t before = sim_ms;
		ui_run_once();
		scr_extra_poll();
		voice_step();
		if (sim_ms - before < 15)	// the microphone and the speaker move the clock themselves when they are on
			sim_ms = before + 15;
	}
}
// ... until the voice task has nothing left to do
static void settle(void)
{
	for (int i = 0; i < 200000 && voice_busy(); i++)
		run(15);
	run(60);
}
static void key(int k)
{
	sim_key(k);
	run(30);
}
// Nobody is on the air to take what is sent here, and three sends at most may be waiting: each is given up once
// it has been looked at
// What a toast looks like on the screen just drawn: the box its border makes and the box its letters fill, found by
// their colors in the rows where a toast is, over the bar with the keys (nothing else may be there). False: no toast
typedef struct { int x0, y0, x1, y1; } box_t;
static bool toast_seen(box_t *edge, box_t *ink)
{
	const uint16_t *fb = hw_fb();
	*edge = *ink = (box_t){ LCD_W, LCD_H, -1, -1 };
	for (int y = UI_END - 70; y < UI_END; y++)
		for (int x = 0; x < LCD_W; x++) {
			uint16_t c = fb[y * LCD_W + x];
			box_t *b = c == th.acc ? edge : c == th.barfg ? ink : NULL;
			if (b == NULL)
				continue;
			b->x0 = x < b->x0 ? x : b->x0;
			b->x1 = x > b->x1 ? x : b->x1;
			b->y0 = y < b->y0 ? y : b->y0;
			b->y1 = y > b->y1 ? y : b->y1;
		}
	return edge->x1 > edge->x0 && ink->x1 > ink->x0;
}
// A toast of n letters, drawn: is every letter of it inside its box, with room to spare on every side?
static bool toast_whole(int n, int *lines)
{
	char text[80];
	box_t edge, ink;
	for (int i = 0; i < n; i++)
		text[i] = i % 7 == 6 ? ' ' : (char)('A' + i % 26);
	text[n - 1] = 'W';	// a wide letter last: one cut off at the edge would show
	text[n] = 0;
	ui_toast("%s", text);
	ui_dirty();
	ui_run_once();
	if (!toast_seen(&edge, &ink))
		return false;
	*lines = (ink.y1 - ink.y0 + 1 + 11) / 12 > 1 && edge.y1 - edge.y0 > 26 ? (edge.y1 - edge.y0 + 1 - 8) / 12 : 1;
	// each line holds as many letters as it can: the last letter of the text is on the last line, and with n letters
	// on one line the ink is n letters wide, less the gaps at the ends of the two outermost
	return ink.x0 >= edge.x0 + 6 && ink.x1 <= edge.x1 - 6 && ink.y0 >= edge.y0 + 3 && ink.y1 <= edge.y1 - 3 &&
	       (*lines > 1 || ink.x1 - ink.x0 + 1 >= (n - 1) * (n <= 37 ? 8 : 6));
}

static void drop_send(void)
{
	voice_status_t s;
	voice_status(&s);
	(void)companion_cancel(s.send_id);
}
static bool on(const char *title) { return ui_top() && ui_top()->title && strcmp(ui_top()->title, title) == 0; }
static voice_status_t st;
static const voice_status_t *now(void)
{
	voice_status(&st);
	return &st;
}
// The trackball pressed for ms and let go, with the keys the T-Deck's input task makes of that press: the long
// press's key at 600 ms, or OK when it is let go before
static void press(uint32_t ms)
{
	sim_cw_key = true;
	if (ms > 600) {
		run(600);
		sim_key(K_MENU);
		run(ms - 600);
	} else {
		run(ms);
	}
	sim_cw_key = false;
	if (ms <= 600)
		sim_key(K_OK);
	run(45);
}

int main(void)
{
	char root[] = "/tmp/tropo-voiceui-XXXXXX", cmd[64];
	static voice_memo_t list[VOICE_KEEP + 2];
	static int16_t pcm[8000 * 4];
	static uint8_t file[VOICE_FILE_MAX], msg[VOICE_FILE_MAX + 100];
	check(mkdtemp(root) != NULL, "a folder for the card");
	sim_sd = root;
	settings_load();
	S.radio_on = true;
	snprintf(S.call, sizeof(S.call), "ZL1ABC");
	S.ssid = 7;
	S.beep_msg = false;
	gfx_theme(false);
	radio_start();
	aprs_start();
	voice_start();
	ui_init();
	screens_start();
	ui_set_off(UI_OFF_N - 1);		// (the screen stays on, but for what tries it out)
	babble();

	// Home has it
	key('v');
	check(on("Voice"), "v on Home opens Voice");
	ui_home();
	scr_voice_to("zl2bbb-7");
	run(60);
	check(on("Voice") && !now()->talking, "Voice for a station, from the stations list");

	// A short press is OK, as on every screen: the first row is who it is for
	press(120);
	check(on("Who is it for?") && !now()->talking, "a short press is OK: it opens the row");
	key(K_BKSP);
	check(on("Voice"), "(back)");

	// The press held is the talk key
	sim_cw_key = true;
	run(300);
	check(!now()->talking && !sim_mic_on(), "a press of 0.3 s is not talking yet");
	run(120);
	check(now()->talking && sim_mic_on(), "held past a third of a second: recording");
	run(250);
	sim_key(K_MENU);	// the long press, as the T-Deck's input task sends it at 0.6 s
	run(2400);
	check(on("Voice") && now()->state == VS_REC && now()->rec_ms > 2300,
	      "the long press that comes with it is let go by: still recording");
	check(now()->level[0] > 30, "... and the level shows");
	sim_cw_key = false;
	run(45);
	check(!now()->talking, "let go: the talking is over");
	sim_key(K_OK);	// an OK right after it is that press's own
	run(30);
	check(on("Voice"), "... and an OK right behind it opens nothing");
	settle();
	check(now()->have_last && now()->last_ms > 2000 && now()->send_id > 0 && strcmp(now()->last_to, "ZL2BBB-7") == 0 &&
	      !now()->warn,
	      "the memo is packed and on its way to the station");
	drop_send();
	run(400);
	key(K_OK);
	check(on("Who is it for?"), "a moment later OK is OK again");
	key(K_BKSP);

	// Held just long enough to start, and let go: not a memo, and the OK that the press sends is not taken
	int sent = now()->send_id;
	press(480);
	settle();
	check(on("Voice") && now()->send_id == sent && now()->warn && strstr(now()->note, "Too short") != NULL,
	      "a press of half a second starts and ends a recording that is too short, and opens nothing");

	// The space bar: once to start, once more to send
	run(400);
	key(' ');
	run(100);
	check(now()->talking, "the space bar starts one");
	run(2500);
	int row = ui_top()->sel;
	key('x');
	key(K_DOWN);
	key(K_RIGHT);
	check(now()->talking && on("Voice") && ui_top()->sel == row, "other keys do nothing while it records");
	key(' ');
	check(!now()->talking, "the space bar again ends it");
	settle();
	check(now()->send_id != sent && !now()->warn, "... and it is sent");
	drop_send();
	sent = now()->send_id;
	key(' ');
	run(1500);
	key(K_OK);
	settle();
	check(now()->send_id != sent && !now()->warn && now()->last_ms < 2500, "OK ends one too");
	drop_send();
	sent = now()->send_id;
	// ... and a held press ends one that the space bar started
	key(' ');
	run(1500);
	check(now()->talking, "(one started with the space bar)");
	press(900);
	settle();
	check(on("Voice") && now()->send_id != sent && !now()->warn && now()->last_ms < 3000,
	      "the talk key held ends one the space bar started, and opens nothing");
	drop_send();
	sent = now()->send_id;

	// Backspace throws a recording away and the screen stays; then it leaves, as everywhere
	run(400);
	key(' ');
	run(1500);
	key(K_BKSP);
	settle();
	check(on("Voice") && now()->send_id == sent && strstr(now()->note, "Thrown away") != NULL && !sim_mic_on(),
	      "Backspace throws the recording away and stays on the screen");
	key(K_BKSP);
	check(!on("Voice"), "Backspace with nothing going leaves the screen");

	// While it records the screen doesn't go out, however long nothing else is pressed; and with the screen out the key is no talk key
	scr_voice_to("ZL2BBB-7");
	run(60);
	ui_set_off(0);				// (15 s)
	sim_cw_key = true;
	run(25000);
	check(now()->talking && !ui_out(), "a recording of 25 s, with the screen set to go out after 15");
	key(K_BKSP);
	sim_cw_key = false;
	settle();
	run(16000);
	check(ui_out() && on("Voice"), "15 s after it the screen goes out");
	sim_cw_key = true;
	run(1000);
	check(!now()->talking && now()->send_id == sent, "the ball held then starts no recording");
	sim_key(K_MENU);
	sim_cw_key = false;
	run(60);
	check(!ui_out() && on("Voice") && !now()->talking, "... and puts the screen on");
	ui_set_off(UI_OFF_N - 1);
	key(K_BKSP);

	// Leaving the screen with the key still down: nothing is sent
	scr_voice_to("ZL2BBB-7");
	run(60);
	sim_cw_key = true;
	run(1500);
	check(now()->talking, "(talking)");
	ui_home();
	run(60);
	sim_cw_key = false;
	settle();
	check(now()->send_id == sent && !sim_mic_on() && !now()->talking,
	      "leaving the screen while talking throws the recording away");

	// A press that can't start a recording (the radio is off) says why, and the OK it sends is not taken either
	scr_voice_to("ZL2BBB-7");
	run(60);
	S.radio_on = false;
	press(480);
	check(on("Voice") && !now()->talking && !sim_mic_on() && now()->send_id == sent,
	      "the radio off: the held press records nothing and opens nothing");
	press(900);
	check(on("Voice") && !now()->talking, "... however long it is held");
	S.radio_on = true;
	run(400);
	key(K_OK);
	check(on("Who is it for?"), "... and OK is OK again afterwards");
	key(K_BKSP);

	// Memos that came: the list, playing one, stopping it, answering it, deleting
	for (int i = 0; i < 8000 * 4; i++)
		pcm[i] = (int16_t)(mic[4 * i] / 2);
	VOICE.autoplay = false;
	for (int i = 0; i < 2; i++) {
		uint32_t len = voice_encode(VOICE_M_1300, pcm, 8000 * 4, file, sizeof(file));
		uint32_t h = inbox_file_begin("voice-00001.c2", msg);
		memcpy(msg + h, file, len);
		inbox_file_end(msg, len);
		aprs_on_deliver(i ? "ZL3CCC" : "ZL2BBB-7", "ZL1ABC-7", TL_PT_FILE, msg, h + len, TL_L_SHARED, -90);
	}
	run(600);
	check(voice_fresh() == 2, "two memos came and wait");
	ui_home();
	scr_voice_open();
	run(60);
	key(K_DOWN);
	key(K_OK);
	check(on("Voice memos"), "the memos");
	sim_spk_n = 0;
	key(K_OK);
	run(300);
	check(now()->state == VS_PLAY && strcmp(now()->play_who, "ZL3CCC") == 0 && sim_spk_on(), "OK plays the newest");
	check(voice_fresh() == 1, "... which is then no longer new");
	key(K_BKSP);
	run(400);
	check(on("Voice memos") && now()->state == VS_IDLE && !sim_spk_on() && sim_spk_n < 16000 * 3,
	      "Backspace stops it and stays in the list");
	key('r');
	check(on("Voice"), "R answers it: back on the Voice screen");
	key(' ');
	run(1500);
	key(' ');
	settle();
	check(strcmp(now()->last_to, "ZL3CCC") == 0 && !now()->warn,
	      "... and what is said next goes to the one who sent it");
	drop_send();
	run(400);
	key(K_OK);	// the Voice screen is where it was left: on its Memos row
	check(on("Voice memos"), "(the memos again)");
	key(K_DOWN);	// the older of the two
	key('d');
	check(!on("Voice memos"), "D asks first");
	key(K_BKSP);
	check(on("Voice memos") && voice_list(list, VOICE_KEEP + 2) == 2, "... and Backspace there deletes nothing");
	key('d');
	key(K_DOWN);
	key(K_OK);
	run(60);
	check(on("Voice memos") && voice_list(list, VOICE_KEEP + 2) == 1 && strcmp(list[0].from, "ZL3CCC") == 0,
	      "... and deletes the one it was on");
	key('a');
	key(K_DOWN);
	key(K_OK);
	run(60);
	check(voice_list(list, VOICE_KEEP + 2) == 0 && voice_fresh() == 0, "A deletes all, asked first");
	key(K_BKSP);
	check(on("Voice"), "(back)");

	// A memo playing on the Voice screen: Backspace stops it and stays; the talk key stops it and records
	key(K_DOWN);
	key(K_OK);
	run(200);
	check(now()->state == VS_PLAY, "Play my last plays it");
	key(K_BKSP);
	run(400);
	check(on("Voice") && now()->state == VS_IDLE, "Backspace stops it and stays");
	key(K_OK);
	run(200);
	check(now()->state == VS_PLAY, "(playing again)");
	sim_cw_key = true;
	run(1800);
	check(now()->state == VS_REC && !sim_spk_on(), "the talk key stops it and records");
	sim_cw_key = false;
	settle();
	drop_send();

	// The microphone test: on while its screen is open
	run(400);
	for (int i = 0; i < 5; i++)
		key(K_DOWN);
	key(K_OK);
	run(300);
	check(on("Microphone test") && now()->state == VS_TEST && sim_mic_on(),
	      "the microphone test turns the microphone on");
	check(now()->level[0] > 30 && now()->level[1] < 10, "... and shows the two inputs");
	// What the bottom of the screen says for a moment is never cut off at its edges, however long it is (the
	// bottom of this screen is empty, so a toast is all there is to see there)
	int lines = 0;
	check(toast_whole(13, &lines) && lines == 1, "a short toast: one line");
	check(toast_whole(37, &lines) && lines == 1, "one of 37 letters: still one line in the letters the lists use");
	check(toast_whole(38, &lines) && lines == 1, "one of 38: the small letters, and all of it is there");
	check(toast_whole(49, &lines) && lines == 1, "one of 49, the most the small letters take in a line");
	check(toast_whole(50, &lines) && lines == 2, "one of 50: two lines");
	check(toast_whole(63, &lines) && lines == 2, "the longest there is, 63 letters: two lines, all of it there");
	run(3000);	// the toast gone
	uint8_t gain = VOICE.gain;
	key(K_RIGHT);
	run(300);
	check(VOICE.gain == gain + 1 && now()->state == VS_TEST && sim_mic_on() && sim_mic_gain == gain + 1,
	      "Right turns the gain up, and the test goes on with the microphone set to it");
	key(K_LEFT);
	key(K_DOWN);
	key(K_RIGHT);
	check(VOICE.gain == gain && VOICE.input == VOICE_IN_1, "the input can be named");
	key(K_LEFT);
	key(K_BKSP);
	run(300);
	check(on("Voice") && now()->state == VS_IDLE && !sim_mic_on() && VOICE.input == VOICE_IN_AUTO,
	      "leaving the test turns the microphone off");

	// The settings on the screen
	uint8_t vol = VOICE.volume;
	key(K_UP);
	key(K_UP);
	key(K_LEFT);
	check(VOICE.volume == vol - 1, "Left on Volume turns it down");
	memset(&VOICE, 0, sizeof(VOICE));
	voice_start();
	check(VOICE.volume == vol - 1, "... and that is saved as it is set");
	key(K_RIGHT);
	key(K_DOWN);
	key(K_RIGHT);
	check(VOICE.volume == vol && VOICE.quality == VOICE_Q_3200, "Right on Quality goes to the next");
	key(K_LEFT);
	key(K_UP);
	key(K_UP);
	bool was = VOICE.autoplay;
	key(K_OK);
	check(VOICE.autoplay != was && VOICE.quality == VOICE_Q_AUTO, "OK on Play them as they come turns it over");
	memset(&VOICE, 0, sizeof(VOICE));
	voice_start();
	check(VOICE.autoplay != was && VOICE.volume == vol, "... and what is set on the screen is saved");

	printf("voice screens: %d checks, %d failed\n", checks, fails);
	snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	if (system(cmd) != 0)
		return 1;
	return fails ? 1 : 0;
}
