// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// CW on the T-Display P4 (docs/cw.md): on while its screen is up. The key is on the screen, or a real one on the
// expansion header: a hand key, or two paddles through the keyer. With LilyGO's keyboard board on it is the space bar, or
// the left and right arrows as paddles. What is heard and what is sent sounds in the speaker
#include "p4app.h"
#include "keyer.h"
#include "../cw.h"
#include "../companion.h"
#include "../voice.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static scr_t cws;
static bool by_screen;
static volatile bool t_key[2];		// fingers on the screen's key or paddles: dot (or the key), dash
static volatile bool kb_keys;		// the page itself is up, with nothing over it: LilyGO's keyboard keys, and doesn't type
static _Atomic uint8_t not_yet;		// contacts that were closed when CW began, or the keyboard's when the page came back: they
					// count once they have been open. 1, 2: the header's; 4: the keyboard's

// ---- The key, for the radio's task --------------------------------------------------------------------------------
static int kb_contacts(void)		// the keyboard's dot (or hand key) and dash: 1, 2
{
	const int c = kb_keys ? hw_kb_contacts() : 0;
	return P4.keyer == KEYER_STRAIGHT ? (c & KB_BAR ? 1 : 0) : (c & KB_DOT ? 1 : 0) | (c & KB_DASH ? 2 : 0);
}
bool hw_cw_key(void)
{
	static keyer_t k;
	bool dot, dash;
	hw_paddles(&dot, &dash);
	int kb = kb_contacts();
	const uint8_t wait = not_yet;
	if (wait) {
		const uint8_t open = (uint8_t)((dot ? 0 : 1) | (dash ? 0 : 2) | (kb ? 0 : 4));
		atomic_fetch_and(&not_yet, (uint8_t)~open);
		dot &= !(wait & 1);
		dash &= !(wait & 2);
		kb = wait & 4 ? 0 : kb;
	}
	dot |= t_key[0] || kb & 1;
	dash |= t_key[1] || kb & 2;
	if (P4.swap) {
		bool t = dot;
		dot = dash;
		dash = t;
	}
	if (P4.keyer == KEYER_STRAIGHT)
		return dot || dash;
	return keyer_step(&k, P4.keyer == KEYER_IAMBIC_B, dot, dash, hw_ms(), CW.wpm);
}

// ---- The screen ---------------------------------------------------------------------------------------------------
enum { C_WPM = 1, C_FREQ, C_KEYER, C_MORE, C_TYPE, C_STOP, C_KEY };

// The end of s that fits in lines of w
static const char *tail_fit(const font_t *f, const char *s, int w, int lines)
{
	size_t n = strlen(s), k = n;
	while (k > 0 && d_wrap(f, 0, 0, w, s + k - 1, 0, 0, false, false) <= lines * f->line)
		k--;
	if (k)				// from the start of a word
		while (k < n && s[k] != ' ')
			k++;
	return s + k;
}

static void box(int y, int h, const char *name, const char *text, const font_t *f, int lines, uint16_t c)
{
	d_round(UI_SIDE, y, UI_W, h, 20, th.card);
	d_text(&f24, UI_SIDE + 18, y + 8, name, th.dim);
	d_wrap(f, UI_SIDE + 18, y + 40, UI_W - 36, tail_fit(f, text, UI_W - 36, lines), c, lines, false, true);
}

static void cw_draw(scr_t *s)
{
	(void)s;
	char b[64], f[16];
	const bool side = ui_wide();	// what is heard and sent at the left then, and what is pressed at the right
	ui_pane(0);
	int y = UI_BODY_Y + (side ? 8 : 12);
	bool on = cw_carrier(), tx = R.state == RADIO_TX;
	d_round(UI_SIDE, y, UI_W, 64, 20, tx ? RGB(214, 40, 24) : on ? th.acc : th.card);
	uint16_t fg = tx || on ? th.accfg : th.fg;
	fmt_freq_mhz(f, sizeof(f), CW.hz);
	snprintf(b, sizeof(b), "%s %s", tx ? "Sending on" : on ? "Carrier on" : "Listening on", f);
	d_text(&f28, UI_SIDE + 18, y + 14, b, fg);
	if (on && cw_signal_dbm())
		snprintf(b, sizeof(b), "%d dBm", cw_signal_dbm());
	else if (cw_noise_dbm())
		snprintf(b, sizeof(b), "noise %d", cw_noise_dbm());
	else
		b[0] = 0;
	d_text_r(&f28, UI_SIDE + UI_W - 18, y + 14, b, tx || on ? fg : th.dim);
	y += 64 + 12;
	box(y, 196, "Heard", cw_heard(), &f34, 3, th.fg);
	y += 196 + 12;
	box(y, 124, cw_sending() ? "Sent (still going)" : "Sent", cw_keyed(), &f28, 2, th_night ? th.fg : th.acc);
	y += 124 + 12;
	if (side) {
		ui_pane(1);
		y = UI_BODY_Y + 8;
	}
	// what gets changed most, a tap away
	// (in a narrower column as much as each needs)
	int w = (UI_W - 3 * 10) / 4;
	const int mid = side ? 118 : w, end = side ? (UI_W - 3 * 10 - 2 * 118) / 2 : w;
	snprintf(b, sizeof(b), "%u wpm", (unsigned)CW.wpm);
	ui_button(C_WPM, 0, UI_SIDE, y, end, 68, IC_NONE, b, B_PLAIN, false);
	ui_button(C_FREQ, 0, UI_SIDE + (end + 10), y, mid, 68, IC_NONE, f, B_PLAIN, false);
	ui_button(C_KEYER, 0, UI_SIDE + end + 10 + mid + 10, y, mid, 68, IC_NONE,
		  P4.keyer == KEYER_STRAIGHT ? "Hand key" : P4.keyer == KEYER_IAMBIC_A ? "Iambic A" : "Iambic B", B_PLAIN, false);
	ui_button(C_MORE, 0, UI_SIDE + end + 10 + 2 * (mid + 10), y, end, 68, IC_NONE, "More", B_PLAIN, false);
	y += 68 + 12;
	if (cw_sending())
		ui_button(C_STOP, 0, UI_SIDE, y, UI_W, 76, IC_STOP, "Stop", B_WARN, false);
	else
		ui_button(C_TYPE, 0, UI_SIDE, y, UI_W, 76, IC_KEY, "Type something to send", B_MAIN, false);
	y += 76 + 8;
	d_text_c(&f24, UI_MID, y, cw_note()[0] ? cw_note() : hw_kb_there() ?
		 P4.keyer == KEYER_STRAIGHT ? "The key, or the space bar" : "The paddles, or the arrows left and right" : P4.keyer == KEYER_STRAIGHT ?
		 "The key, or one on IO25 of the header" :
		 side ? "The paddles, or real ones on IO25, IO32" : "The paddles, or real ones on IO25 and IO32",
		 cw_note()[0] ? th.warn : th.dim);
	y += 38;
	int h = ui_low() - y - 12;
	bool pads = P4.keyer != KEYER_STRAIGHT;
	for (int i = 0; i < (pads ? 2 : 1); i++) {
		int pw = pads ? (UI_W - 12) / 2 : UI_W, x = UI_SIDE + i * (pw + 12);
		bool down = t_key[i] || (kb_contacts() & (pads ? 1 << i : 1)) != 0;
		d_round(x, y, pw, h, 28, down ? th.acc : th.card);
		d_frame(x, y, pw, h, 28, 3, th_night ? th.fg : th.acc);
		uint16_t c = down ? th.accfg : th_night ? th.fg : th.acc;
		float cx = (float)x + (float)pw / 2, cy = (float)y + (float)h / 2;
		if (!pads) {
			d_text_c(&f44b, (int)cx, (int)cy - 30, "KEY", c);
		} else if ((i == 0) != (P4.swap != 0)) {
			d_disc(cx, cy, 15, c);
		} else {
			d_round((int)cx - 48, (int)cy - 14, 96, 28, 14, c);
		}
		ui_zone(C_KEY, i, x, y, pw, h, Z_RAW);
	}
}

static void cw_press(scr_t *s, int id, int arg, bool down)
{
	(void)s;
	if (id != C_KEY)
		return;
	t_key[arg & 1] = down;
	ui_dirty();
}

static void typed(const char *t, void *c);
static bool cw_key(scr_t *s, const hw_key_t *k)
{
	(void)s;
	// (what those do they do in the radio's task, which looks at them every few milliseconds)
	const bool ours = P4.keyer == KEYER_STRAIGHT ? k->key == ' ' : (k->key == K_LEFT || k->key == K_RIGHT) && !(k->mods & KB_SHIFT);
	const char *t = ours ? NULL : ui_types(k);
	if (t)			// anything else that is typed begins what is to be sent
		ui_edit_text("Send in Morse", NULL, t, 120, ED_TEXT, "Send", typed, NULL);
	return ours || t;
}

static void put(const char *key, const char *val)
{
	char why[48];
	if (cw_set(key, val, why, sizeof(why)))
		cw_save();
	else
		ui_toast("%s", why);
}
static void set_num(int32_t v, void *c)
{
	char b[16];
	snprintf(b, sizeof(b), "%ld", (long)v);
	put(c, b);
}
static void set_hz(int32_t v, void *c)		// in hundreds of hertz
{
	(void)c;
	char b[16];
	snprintf(b, sizeof(b), "%ld.%04ld", (long)(v / 10000), (long)(v % 10000));
	put("mhz", b);
}
static void typed(const char *t, void *c)
{
	(void)c;
	if (t[0] && !cw_send_text(t))
		ui_toast("Morse has no code for some of that");
}
static void pick_keyer(int i, void *c)
{
	(void)c;
	if (i < KEYER_N)
		P4.keyer = (uint8_t)i;
	else
		P4.swap = !P4.swap;
	t_key[0] = t_key[1] = false;
	p4_save();
}
static void set_tone(int32_t v, void *c)
{
	(void)c;
	P4.tone_hz = (uint16_t)v;
	p4_save();
	hw_tone_set(P4.tone_hz, P4.tone_vol);
}
static void set_tvol(int32_t v, void *c)
{
	(void)c;
	P4.tone_vol = (uint8_t)v;
	p4_save();
	hw_tone_set(P4.tone_hz, P4.tone_vol);
}
static void more(int i, void *c)
{
	(void)c;
	switch (i) {
	case 0: ui_edit_num("CW power", CW.power_dbm, hw_rf_min_dbm(), hw_rf_max_dbm(), 1, 0, "dBm", set_num, "power"); break;
	case 1: ui_edit_num("Carrier counts at", CW.over_db, 4, 20, 1, 0, "dB over the noise", set_num, "over"); break;
	case 2: ui_edit_num("Tone", P4.tone_hz, 300, 1200, 10, 0, "Hz", set_tone, NULL); break;
	default: ui_edit_num("Tone's loudness, 0 for off", P4.tone_vol, 0, 10, 1, 0, "", set_tvol, NULL); break;
	}
}

static void cw_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	mitem_t it[5];
	static char v[4][24];
	switch (id) {
	case C_WPM: ui_edit_num("Speed", CW.wpm, CW_WPM_MIN, CW_WPM_MAX, 1, 0, "words a minute", set_num, "wpm"); break;
	case C_FREQ: ui_edit_num("CW frequency", (int32_t)(CW.hz / 100u), 4300000, 4400000, 125, 4, "MHz", set_hz,
				 NULL); break;
	case C_KEYER:
		it[0] = (mitem_t){ IC_NONE, "Hand key", "One contact: down is on", P4.keyer == KEYER_STRAIGHT ? MI_ON : 0 };
		it[1] = (mitem_t){ IC_NONE, "Paddles, iambic A", NULL, P4.keyer == KEYER_IAMBIC_A ? MI_ON : 0 };
		it[2] = (mitem_t){ IC_NONE, "Paddles, iambic B", "One more after a squeeze", P4.keyer == KEYER_IAMBIC_B ? MI_ON : 0 };
		it[3] = (mitem_t){ IC_NONE, "Dots and dashes swapped", NULL, P4.swap ? MI_ON : 0 };
		ui_menu("The key", NULL, it, 4, pick_keyer, NULL);
		break;
	case C_MORE:
		snprintf(v[0], sizeof(v[0]), "%d dBm", CW.power_dbm);
		snprintf(v[1], sizeof(v[1]), "%u dB over the noise", CW.over_db);
		snprintf(v[2], sizeof(v[2]), "%u Hz", P4.tone_hz);
		snprintf(v[3], sizeof(v[3]), P4.tone_vol ? "%u of 10" : "off", P4.tone_vol);
		it[0] = (mitem_t){ IC_BOLT, "Power", v[0], 0 };
		it[1] = (mitem_t){ IC_WSPR, "Carrier counts at", v[1], 0 };
		it[2] = (mitem_t){ IC_CW, "Tone", v[2], 0 };
		it[3] = (mitem_t){ IC_VOLUME, "Tone's loudness", v[3], 0 };
		ui_menu("CW", NULL, it, 4, more, NULL);
		break;
	case C_TYPE: ui_edit_text("Send in Morse", NULL, "", 120, ED_TEXT, "Send", typed, NULL); break;
	case C_STOP: cw_stop_sending(); break;
	default: break;
	}
}

static void cw_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	static uint32_t seq;
	static int was;
	int now = cw_carrier() | (R.state == RADIO_TX) << 1 | cw_sending() << 2 | kb_contacts() << 3;
	if (cw_seq() != seq || now != was || hw_ms() - t > 500u) {
		seq = cw_seq();
		was = now;
		t = hw_ms();
		ui_dirty();
	}
	if (!cw_on()) {			// it turned itself off: nobody keyed for ten minutes
		by_screen = false;
		ui_pop();
		ui_toast("CW is off");
	}
}

void scr_cw_open(void)
{
	if (!p4_radio_on() || !R.present) {
		ui_toast("%s", R.present ? p4_radio_off() : "The radio chip wasn't found");
		return;
	}
	if (R.wspr_sym || companion_going()) {
		ui_toast(R.wspr_sym ? "A WSPR transmission is going" : "A file is still going");
		return;
	}
	if (voice_busy())
		voice_cancel();
	t_key[0] = t_key[1] = false;
	atomic_store(&not_yet, 7);
	hw_tone_set(P4.tone_hz, P4.tone_vol);
	cws = (scr_t){ .title = "CW", .draw = cw_draw, .tap = cw_tap, .press = cw_press, .tick = cw_tick, .key = cw_key,
		      .flags = SCR_PLAIN | SCR_AWAKE };
	by_screen = true;
	cw_mode(true, hw_ms());
	ui_push(&cws);
}

void cw_poll(void)
{
	// off when its screen is gone; its editors are over it and keep it
	bool up = false;
	scr_t *top = ui_top();
	if (top == &cws || (top->flags & SCR_NOTABS))
		up = true;
	if (!up || ui_asleep())
		t_key[0] = t_key[1] = false;
	// the keyboard keys only while nothing is over the page that it could be typing in, and never with a key that was down before
	const bool kb = ui_shown(&cws) && by_screen && !ui_asleep() && hw_kb_there();
	if (kb && !kb_keys)
		atomic_fetch_or(&not_yet, 4);
	if (kb != kb_keys)
		hw_kb_quick(kb);
	kb_keys = kb;
	if (by_screen && !up) {
		by_screen = false;
		cw_mode(false, hw_ms());
	}
}
