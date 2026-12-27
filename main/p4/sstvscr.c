// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A photo as slow scan TV from the T-Display P4 (sstv.h, radio.c, docs/t-display-p4.md): for a receiver on upper
// sideband with an SSTV program listening to it. Nothing on the link hears it, and an FM radio can't draw it
#include "p4app.h"
#include "sstv.h"
#include "../companion.h"
#include "../cw.h"
#include "../wspr_svc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// In the part of the band New Zealand's plan keeps for narrow modes, 432.100 to 432.300 MHz; clear of the SSB calling
// frequency (432.200) and of the beacons above it. The plan has no place of its own for pictures on 70 cm
#define TV_DIAL_HZ 432220000u
static struct { uint16_t version; uint8_t mode; int8_t dbm; uint32_t hz; } tc;

static void tc_load(void)
{
	static bool done;
	if (!done && !(hw_kv_get("sstv", &tc, sizeof(tc)) && tc.version == 1 && tc.mode < SSTV_MODES)) {
		tc.version = 1;
		tc.mode = SSTV_PD90;	// the longest pixels of the four, in a minute and a half
		tc.dbm = 14;
		tc.hz = TV_DIAL_HZ;
	}
	done = true;
}
static void tc_save(void) { hw_kv_set("sstv", &tc, sizeof(tc)); }

static scr_t tv;
static photo_id_t pic;
static char text[64];
static EXT_BSS uint8_t going[320 * 256 * 3];	// the picture on the air: the radio's task reads it as it sends
#define SHOW_W TV_SHOW_W
#define SHOW_H TV_SHOW_H
static uint16_t *shown;			// ... and how it will look, for this screen
static const void *shown_of;
enum { T_MODE = 1, T_FREQ, T_POWER, T_GO, T_STOP };

static bool busy(void) { return R.tv == TV_WAITING || R.tv == TV_SENDING; }

void tv_show(int x, int y, const uint8_t *rgb, int w, int h, const void *key)
{
	static const char fresh;
	int sh = h * SHOW_W / w;
	if (!shown)
		shown = malloc(SHOW_W * SHOW_H * sizeof(uint16_t));
	if (shown && (!key || shown_of != key)) {
		const pic_to_t to = { .w = SHOW_W, .h = sh, .px = shown, .stride = SHOW_W };
		pic_scale_t *s = pic_scale_new(w, h, &to);
		for (int r = 0; s && r < h; r++)
			pic_scale_row(s, rgb + r * w * 3);
		shown_of = !s ? NULL : key ? key : &fresh;
		pic_scale_free(s);
	}
	if (shown && shown_of)
		d_image(x, y, SHOW_W, sh, shown, SHOW_W);
	if (th_night)
		d_redden(x, y, SHOW_W, sh, RED_PHOTO);
}

void tv_show_done(void)
{
	free(shown);
	shown = NULL;
	shown_of = NULL;
}

static void tv_draw(scr_t *s)
{
	(void)s;
	const sstv_mode_t *m = &sstv_modes[tc.mode];
	char b[128], c[32];
	int y = ui_y(), x = UI_MID - SHOW_W / 2;
	d_round(UI_SIDE, y, UI_W, SHOW_H + 32, 20, RGB(14, 18, 20));
	const uint8_t *rgb = photo_tv(&pic, m->w, m->h, text);
	if (rgb)
		tv_show(x, y + 16 + (SHOW_H - m->h * SHOW_W / 320) / 2, rgb, 320, m->h, rgb);
	else
		d_icon(IC_TV, 64, UI_MID - 32, y + SHOW_H / 2 - 16, RGB(150, 160, 156));
	if (busy() && rgb)			// how far down it has got
		d_fill(x - 8, y + 16 + R.tv_line * SHOW_W / 320, SHOW_W + 16, 4, RGB(255, 80, 60));
	ui_space(SHOW_H + 32 + 14);
	bool off = busy();
	ui_card();
	snprintf(b, sizeof(b), "%u x %u, %lu min %02lu s on the air", m->w, m->h, (unsigned long)(m->ms / 60000u),
		 (unsigned long)(m->ms / 1000u % 60u));
	ui_row(T_MODE, 0, &(row_t){ .icon = IC_TV, .label = "Mode", .value = m->name, .sub = b, .flags =
				   (uint16_t)(R_NEXT | (off ? R_OFF : 0)) });
	snprintf(c, sizeof(c), "%lu.%04lu MHz", (unsigned long)(tc.hz / 1000000u), (unsigned long)(tc.hz % 1000000u / 100u));
	ui_row(T_FREQ, 0, &(row_t){ .icon = IC_WSPR, .label = "Dial, USB", .value = c, .flags =
				   (uint16_t)(R_NEXT | (off ? R_OFF : 0)) });
	snprintf(c, sizeof(c), "%d dBm", tc.dbm);
	ui_row(T_POWER, 0, &(row_t){ .icon = IC_ANTENNA, .label = "Power", .value = c, .flags =
				    (uint16_t)(R_NEXT | (off ? R_OFF : 0)) });
	ui_card_end();
	ui_note("For a receiver on upper sideband with an SSTV program listening to it: an IC-9700 and MMSSTV, or Robot36 on a "
		"phone beside its speaker. An FM radio can't draw it.");
	ui_note("While it goes, this radio hears nothing on the link. It listens on the frequency first, and doesn't send over "
		"anybody it hears there; listen yourself as well.");
}

static void tv_foot(scr_t *s, int y)
{
	(void)s;
	const sstv_mode_t *m = &sstv_modes[tc.mode];
	char b[64];
	if (busy()) {
		uint32_t left = m->ms - (uint32_t)((uint64_t)m->ms * R.tv_line / m->h);
		if (R.tv == TV_WAITING)
			snprintf(b, sizeof(b), "Waiting for the link to be quiet");
		else
			snprintf(b, sizeof(b), "Sending: %lu s to go", (unsigned long)(left / 1000u));
		ui_text(&f28, UI_SIDE, y + 16, UI_W - 170, b, th.fg);
		ui_bar(UI_SIDE, y + 68, UI_W - 170, 18, R.tv_line * 100 / m->h, th.acc);
		ui_button(T_STOP, 0, UI_SIDE + UI_W - 150, y + 14, 150, 84, IC_NONE, "Stop", B_WARN, false);
		return;
	}
	const char *said = R.tv == TV_SENT ? "Sent" : R.tv == TV_TAKEN ? "Not sent: somebody is on that frequency" :
		R.tv == TV_STOPPED ? "Stopped" : NULL;
	int w = said ? 210 : UI_W;
	if (said)
		d_wrap(&f28, UI_SIDE, y + 18, UI_W - w - 14, said, R.tv == TV_SENT ? th.fg : th.warn, 2, false, true);
	ui_button(T_GO, 0, UI_SIDE + UI_W - w, y + 14, w, 84, IC_SEND, said ? "Again" : "Send it", B_MAIN,
		  !photo_tv(&pic, m->w, m->h, text));
}

static void go(void)
{
	const sstv_mode_t *m = &sstv_modes[tc.mode];
	const uint8_t *rgb = photo_tv(&pic, m->w, m->h, text);
	char me[TL_CALL_LEN];
	app_mycall(me);
	if (!rgb)
		return;
	if (!me[0]) {
		ui_toast("Set your callsign first");
	} else if (!p4_radio_on() || !R.present) {
		ui_toast("%s", p4_radio_off());
	} else if (cw_on()) {
		ui_toast("CW mode is on");
	} else if (companion_going()) {
		ui_toast("A file is still going: let it finish first");
	} else if (WS.state == WSPR_ST_SENDING || WS.state == WSPR_ST_READY) {
		ui_toast("A WSPR transmission is about to go, or going");
	} else {
		sstv_job_t j = { .mode = tc.mode, .rgb = going, .dial_hz = tc.hz, .power_dbm = tc.dbm };
		if (busy())
			return;		// (what is being sent isn't to be written over)
		memcpy(going, rgb, (size_t)m->w * m->h * 3);
		snprintf(j.call, sizeof(j.call), "%s", me);
		if (!radio_sstv(&j))
			ui_toast("The radio is busy");
	}
}

static void mode_done(int i, void *c)
{
	(void)c;
	tc.mode = (uint8_t)i;
	tc_save();
	shown_of = NULL;
}
static void freq_done(int32_t v, void *c)
{
	(void)c;
	tc.hz = (uint32_t)v * 100u;
	tc_save();
}
static void power_done(int32_t v, void *c)
{
	(void)c;
	tc.dbm = (int8_t)v;
	tc_save();
}

static void tv_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id) {
	case T_MODE: {
		static char sub[SSTV_MODES][64];
		static const char *const says[SSTV_MODES] = { "used everywhere", "used everywhere", "the most detail",
							      "quick, and the roughest" };
		mitem_t it[SSTV_MODES];
		for (int i = 0; i < SSTV_MODES; i++) {
			snprintf(sub[i], sizeof(sub[i]), "%lu min %02lu s: %s", (unsigned long)(sstv_modes[i].ms / 60000u),
				 (unsigned long)(sstv_modes[i].ms / 1000u % 60u), says[i]);
			it[i] = (mitem_t){ IC_TV, sstv_modes[i].name, sub[i], i == tc.mode ? MI_ON : 0 };
		}
		ui_menu("Mode", "The receiver finds out by itself which it is.", it, SSTV_MODES, mode_done, NULL);
		break;
	}
	case T_FREQ:
		ui_edit_num("Dial frequency, USB", (int32_t)(tc.hz / 100u), 4300000, 4399960, 10, 4, "MHz", freq_done, NULL);
		break;
	case T_POWER:
		ui_edit_num("Power", tc.dbm, hw_rf_min_dbm(), hw_rf_max_dbm(), 1, 0, "dBm", power_done, NULL);
		break;
	case T_GO: go(); break;
	case T_STOP: radio_sstv_cancel(); break;
	default: break;
	}
}

static void tv_tick(scr_t *s)
{
	(void)s;
	static uint32_t t, seen;
	if (photo_serial() != seen || hw_ms() - t > (busy() ? 400u : 2000u)) {
		if (photo_serial() != seen)
			shown_of = NULL;
		seen = photo_serial();
		t = hw_ms();
		ui_dirty();
	}
}

static void tv_close(scr_t *s)
{
	(void)s;
	(void)photo_tv(NULL, 0, 0, "");
	tv_show_done();
}

void tv_text(char *b, size_t n, const photo_id_t *id, const char *me, int room)
{
	photo_t p;
	char when[24] = "";
	if (photo_get(photo_find(id), &p) && p.when) {	// "ZL1ABC-7  23 Dec 17:45": the date as it is, not "Today"
		static const char *const mon[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov",
						     "Dec" };
		if (p.i.year)
			snprintf(when, sizeof(when), "%u %s %02u:%02u", p.i.day, mon[(p.i.mon + 11u) % 12u], p.i.hour, p.i.min);
	}
	snprintf(b, n, "%s%s%s", me, me[0] && when[0] ? "  " : "", when);
	if (d_textw(&f24, b) > room)		// a long callsign: that matters most
		snprintf(b, n, "%s", me);
}

void scr_sstv_open(const photo_id_t *id)
{
	char me[TL_CALL_LEN];
	tc_load();
	pic = *id;
	app_mycall(me);
	tv_text(text, sizeof(text), id, me, 308);
	if (!busy())
		R.tv = TV_NONE;
	shown_of = NULL;
	tv = (scr_t){ .title = "Slow scan TV", .draw = tv_draw, .tap = tv_tap, .tick = tv_tick, .close = tv_close,
		      .foot_h = 112, .foot = tv_foot };
	ui_push(&tv);
}
