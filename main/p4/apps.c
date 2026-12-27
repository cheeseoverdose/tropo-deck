// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Voice memos (docs/voice.md), the WSPR beacon (docs/wspr.md) and the Kestrel (docs/bluetooth.md) on the T-Display P4
#include "p4app.h"
#include "../companion.h"
#include "../kestrel.h"
#include "../voice.h"
#include "../wspr_svc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void quick_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 250u) {
		t = hw_ms();
		ui_dirty();
	}
}

// ---- Voice: hold the button and talk ------------------------------------------------------------------------------
static scr_t vs, vmemos, vset, vtest;
static char v_to[TL_CALL_LEN];
static bool v_rec, v_test, v_down;
static voice_memo_t memos[VOICE_KEEP + 2];
static int nmemos;
static uint32_t listed;
static EXT_BSS uint8_t v_file[VOICE_FILE_MAX];
enum { V_TO = 1, V_TALK, V_MEMOS, V_LAST, V_MORE, V_STOP };

static void relist(void)
{
	listed = voice_changes();
	nmemos = voice_list(memos, VOICE_KEEP + 2);
}

static void v_draw(scr_t *s)
{
	(void)s;
	voice_status_t st;
	voice_status(&st);
	char b[64], c[48];
	bool bad = false;
	ui_pane(0);
	int y = UI_BODY_Y + 14, x = UI_SIDE;
	// who it goes to
	d_round(x, y, UI_W, 96, 20, ui_down(V_TO, 0) ? th.press : th.card);
	d_text(&f24, x + 22, y + 10, "To", th.dim);
	d_text_fit(&f34b, x + 22, y + 38, UI_W - 180, v_to[0] ? v_to : "Choose a station", v_to[0] ? th.fg : th.warn);
	d_text_r(&f28, x + UI_W - 24, y + 30, "Change", th_night ? th.fg : th.acc);
	ui_zone(V_TO, 0, x, y, UI_W, 96, 0);
	y += 96 + 14;
	// what is going on
	d_round(x, y, UI_W, 176, 20, th.card);
	int bx = x + 22, bw = UI_W - 44;
	if (st.state == VS_REC) {
		d_disc((float)bx + 12, (float)y + 38, 12, th.warn);
		d_text(&f34b, bx + 40, y + 16, "Recording", th.fg);
		snprintf(b, sizeof(b), "%u s of %u", (unsigned)(st.rec_ms / 1000u), (unsigned)(st.max_ms / 1000u));
		d_text_r(&f28, bx + bw, y + 20, b, th.dim);
		int l = st.level[0] > st.level[1] ? st.level[0] : st.level[1];
		ui_bar(bx, y + 78, bw, 26, l, st.clip || l > 90 ? th.warn : th.ok);
		d_text(&f24, bx, y + 122, st.clip ? "Too loud: hold it a little farther away" : "Let go to send it", st.clip ?
		       th.warn : th.dim);
	} else if (st.state == VS_PACK) {
		snprintf(b, sizeof(b), "Packing it: %u%%", (unsigned)st.pct);
		d_text(&f34b, bx, y + 16, b, th.fg);
		ui_bar(bx, y + 78, bw, 26, st.pct, th.acc);
	} else if (st.state == VS_PLAY) {
		snprintf(b, sizeof(b), "Playing %s", st.play_who[0] ? st.play_who : "a memo");
		d_text_fit(&f34b, bx, y + 16, bw - 130, b, th.fg);
		snprintf(b, sizeof(b), "%u s of %u", (unsigned)(st.play_ms / 1000u), (unsigned)((st.play_total_ms + 500u) / 1000u));
		d_text_r(&f28, bx + bw, y + 20, b, th.dim);
		ui_bar(bx, y + 78, bw, 26, st.play_total_ms ? (int)(st.play_ms * 100u / st.play_total_ms) : 0, th.acc);
	} else {
		bool going, have = fmt_send(b, sizeof(b), st.send_id, st.last_to, &(int){ 0 }, &going, &bad);
		if (!have)
			snprintf(b, sizeof(b), "%s", hw_mic_present() ? "Ready" : "No microphone found");
		d_text_fit(&f34b, bx, y + 16, bw, b, bad || !hw_mic_present() ? th.warn : th.fg);
		if (st.note[0])
			d_wrap(&f24, bx, y + 66, bw, st.note, st.warn ? th.warn : th.dim, 3, false, true);
		else
			d_wrap(&f24, bx, y + 66, bw, "A memo goes over the link like a file: up to 30 seconds, and it says when it has "
			       "arrived.", th.dim, 3, false, true);
	}
	y += 176;
	// the talk key: under that, or held sideways to the right of it all
	int bot = ui_low() - 116;
	ui_pane(1);
	float r = 146, cx = (float)UI_MID, cy = ui_wide() ? (float)(UI_BODY_Y + ui_low()) / 2 : (float)(y + bot) / 2;
	bool talking = st.state == VS_REC || v_down, stop = st.state == VS_PACK || st.state == VS_PLAY;
	d_disc(cx, cy, r, talking ? th.warn : th.acc);
	d_ring(cx, cy, r + 14, 5, talking ? d_mix(th.bg, th.warn, 14) : d_mix(th.bg, th.acc, 12));
	d_icon(stop ? IC_STOP : IC_MIC, 64, UI_MID - 32, (int)cy - 66, th.accfg);
	d_text_c(&f34b, UI_MID, (int)cy + 8, stop ? "Stop" : talking ? "Talk" : "Hold to talk", th.accfg);
	ui_zone(stop ? V_STOP : V_TALK, 0, (int)(cx - r), (int)(cy - r), (int)(2 * r), (int)(2 * r), stop ? 0 : Z_RAW);
	ui_pane(0);
	// at the foot
	int w = (UI_W - 2 * 12) / 3, fresh = voice_fresh();
	if (fresh)
		snprintf(c, sizeof(c), "%d new", fresh);
	else
		snprintf(c, sizeof(c), "Memos");
	ui_button(V_MEMOS, 0, x, bot + 12, w, 84, IC_NONE, c, fresh ? B_MAIN : B_PLAIN, false);
	ui_button(V_LAST, 0, x + w + 12, bot + 12, w, 84, IC_NONE, "Play mine", B_PLAIN, !st.have_last);
	ui_button(V_MORE, 0, x + 2 * (w + 12), bot + 12, w, 84, IC_NONE, "More", B_PLAIN, false);
}

static void v_to_chosen(const char *call) { snprintf(v_to, sizeof(v_to), "%s", call); }

static void v_press(scr_t *s, int id, int arg, bool down)
{
	(void)s;
	(void)arg;
	char why[56];
	if (id != V_TALK)
		return;
	if (!down) {
		if (v_down && v_rec)
			voice_rec_stop();
		v_down = false;
		return;
	}
	if (!v_to[0]) {
		ui_toast("Choose who it is for first");
		return;
	}
	if (!voice_rec_start(v_to, why, sizeof(why))) {
		ui_toast("%s", why);
		return;
	}
	hw_buzz(25);
	v_rec = v_down = true;
}

static void v_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id) {
	case V_TO: scr_choose_station("Who is it for?", v_to, v_to_chosen); break;
	case V_STOP: voice_cancel(); break;
	case V_MEMOS: ui_push(&vmemos); break;
	case V_LAST:
		if (!voice_play_last())
			ui_toast("Something else is still going");
		break;
	case V_MORE: ui_push(&vset); break;
	default: break;
	}
}

// The key with the microphone, or the space bar, is the one to hold and talk
static bool v_key(scr_t *s, const hw_key_t *k)
{
	voice_status_t st;
	if (k->key != KB_REC && k->key != ' ')
		return false;
	voice_status(&st);
	if (!k->again && k->down && (st.state == VS_PACK || st.state == VS_PLAY))
		voice_cancel();
	else if (!k->again)
		v_press(s, V_TALK, 0, k->down);
	ui_dirty();
	return true;
}

static void v_tick(scr_t *s)
{
	static uint32_t t;
	voice_status_t st;
	voice_status(&st);
	s->flags = SCR_PLAIN | (st.state != VS_IDLE ? SCR_AWAKE : 0);
	if (hw_ms() - t > (st.state == VS_IDLE ? 400u : 90u)) {
		t = hw_ms();
		if (!ui_asleep())
			hw_sound_ready();
		ui_dirty();
	}
	if (listed != voice_changes())
		relist();
}

static void v_show(scr_t *s) { (void)s; relist(); }

// The memos that came
enum { VM_ROW = 1, VM_ALL };
static void fmt_ago(uint32_t t, char *b, size_t n)
{
	uint32_t now = app_time();
	b[0] = 0;
	if (!t)
		return;
	if (now > t && now - t >= 20u * 3600u)
		snprintf(b, n, "%lud ago", (unsigned long)((now - t + 43200u) / 86400u));
	else
		app_fmt_time(t, b, (int)n);
}

static void vm_draw(scr_t *s)
{
	(void)s;
	if (!nmemos) {
		ui_space(30);
		ui_para("No memos yet. What is said to this radio is kept here.");
		return;
	}
	ui_card();
	for (int i = 0; i < nmemos; i++) {
		const voice_memo_t *m = &memos[i];
		char w[24], b[64], v[24];
		fmt_ago(m->time, w, sizeof(w));
		snprintf(b, sizeof(b), "%s%s%s", w, w[0] ? "  " T_DOT "  " : "", voice_modes[m->mode < VOICE_M_N ? m->mode : 0].name);
		snprintf(v, sizeof(v), "%u.%u s", (unsigned)(m->seconds10 / 10u), (unsigned)(m->seconds10 % 10u));
		ui_row(VM_ROW, i, &(row_t){ .icon = IC_PLAY, .label = m->from, .sub = m->fresh ? "New" : b, .value = v,
					    .flags = (uint16_t)(R_HOLD | (m->fresh ? R_STRONG : 0)) });
	}
	ui_card_end();
	ui_note("Tap one to hear it. Hold it for more.");
}

static void vm_play(int i)
{
	uint32_t n = voice_load(memos[i].name, v_file, sizeof(v_file));
	if (!n) {
		ui_toast("That memo can't be read");
		relist();
	} else if (!voice_play(v_file, n, memos[i].from)) {
		ui_toast("Something else is still going");
	} else {
		voice_played(memos[i].name);
	}
}

static int vm_sel;
static void vm_do(int i, void *c)
{
	(void)c;
	if (vm_sel >= nmemos)
		return;
	if (i == 0) {
		vm_play(vm_sel);
	} else if (i == 1) {
		scr_voice_to(memos[vm_sel].from);
	} else {
		(void)voice_delete(memos[vm_sel].name);
		relist();
	}
}
static void vm_delete_all(void *c) { (void)c; ui_toast("%d deleted", voice_delete_all()); relist(); }

static void vm_tap(scr_t *s, int id, int arg)
{
	(void)s;
	voice_status_t st;
	voice_status(&st);
	if (id == VM_ROW) {
		if (st.state == VS_PLAY)
			voice_cancel();
		else if (arg < nmemos)
			vm_play(arg);
	} else if (id == UI_ACT0 && nmemos) {
		ui_confirm("Delete every memo?", "Delete all", true, vm_delete_all, NULL);
	}
}

static void vm_hold(scr_t *s, int id, int arg)
{
	(void)s;
	static const mitem_t it[3] = { { IC_PLAY, "Play it", NULL, 0 }, { IC_REPLY, "Answer", NULL, 0 },
				      { IC_TRASH, "Delete it", NULL, MI_WARN } };
	if (id != VM_ROW || arg >= nmemos)
		return;
	vm_sel = arg;
	ui_menu(memos[arg].from, NULL, it, 3, vm_do, NULL);
}

static void vm_tick(scr_t *s)
{
	if (listed != voice_changes())
		relist();
	quick_tick(s);
}

// Its settings
enum { VS_AUTO = 1, VS_AGAIN, VS_QUAL, VS_VOL, VS_GAIN, VS_TESTS };
static const char *const qual[VOICE_Q_N] = { "By itself", "Best (3200)", "Good (1300)", "Small (700C)" };

static void vset_draw(scr_t *s)
{
	(void)s;
	voice_status_t st;
	voice_status(&st);
	char b[48], c[32];
	ui_card();
	ui_row(VS_AUTO, 0, &(row_t){ .icon = IC_PLAY, .label = "Play them as they come",
				    .flags = (uint16_t)(R_SWITCH | (VOICE.autoplay ? R_ON : 0)) });
	ui_row(VS_QUAL, 0, &(row_t){ .icon = IC_WSPR, .label = "Quality",
				    .value = qual[VOICE.quality < VOICE_Q_N ? VOICE.quality : 0], .flags = R_NEXT });
	snprintf(b, sizeof(b), "to %s", v_to);
	ui_row(VS_AGAIN, 0, &(row_t){ .icon = IC_REFRESH, .label = "Send my last one again", .sub = st.have_last && v_to[0] ?
				     b : NULL,
				      .flags = (uint16_t)(st.have_last && v_to[0] ? 0 : R_OFF) });
	ui_card_end();
	ui_space(14);
	ui_card();
	snprintf(c, sizeof(c), "%u", VOICE.volume);
	ui_slider(VS_VOL, "Volume", c, VOICE.volume, 1, VOICE_VOL_MAX);
	int db = voice_gain_db10(VOICE.gain);
	snprintf(b, sizeof(b), "%d.%d dB", db / 10, db % 10);
	ui_slider(VS_GAIN, "Microphone gain", b, VOICE.gain, 0, VOICE_GAIN_MAX);
	ui_row(VS_TESTS, 0, &(row_t){ .icon = IC_MIC, .label = "Microphone test", .flags = R_NEXT });
	ui_card_end();
}

static void vset_qual(int i, void *c) { (void)c; VOICE.quality = (uint8_t)i; voice_save(); }

static void vset_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	char why[56];
	switch (id) {
	case VS_AUTO:
		VOICE.autoplay = !VOICE.autoplay;
		voice_save();
		break;
	case VS_QUAL: {
		static const char *const sub[VOICE_Q_N] = { "What the link can carry in good time", "400 bytes a second",
							   "163 bytes a second", "88 bytes a second" };
		mitem_t it[VOICE_Q_N];
		for (int i = 0; i < VOICE_Q_N; i++)
			it[i] = (mitem_t){ IC_NONE, qual[i], sub[i], VOICE.quality == i ? MI_ON : 0 };
		ui_menu("Quality", NULL, it, VOICE_Q_N, vset_qual, NULL);
		break;
	}
	case VS_AGAIN:
		if (!voice_send_last(v_to, why, sizeof(why)))
			ui_toast("%s", why);
		else
			ui_pop();
		break;
	case VS_TESTS: ui_push(&vtest); break;
	default: break;
	}
}

static void vset_slide(scr_t *s, int id, int v, bool done)
{
	(void)s;
	if (id == VS_VOL)
		VOICE.volume = (uint8_t)v;
	else if (id == VS_GAIN)
		VOICE.gain = (uint8_t)v;
	if (done)
		voice_save();
}

// The microphone test: its level while the screen is up
static void vt_draw(scr_t *s)
{
	(void)s;
	voice_status_t st;
	voice_status(&st);
	bool on = st.state == VS_TEST;
	int y = ui_y(), l = on ? (st.level[0] > st.level[1] ? st.level[0] : st.level[1]) : 0;
	d_round(UI_SIDE, y, UI_W, 150, 20, th.card);
	d_text(&f28, UI_SIDE + 22, y + 16, "Level", th.fg);
	ui_bar(UI_SIDE + 22, y + 66, UI_W - 44, 34, l, st.clip || l > 90 ? th.warn : th.ok);
	d_text(&f24, UI_SIDE + 22, y + 110, "Speech should reach the middle of it", th.dim);
	ui_space(150 + 10);
	char b[80];
	snprintf(b, sizeof(b), "Clicks on its line, %u a second: taken out.", (unsigned)st.clicks);
	ui_para(!hw_mic_present() ? "No microphone found." : !on ? "Waiting for the microphone." : st.dead ?
		"Its converter is on, and sends nothing." :
		st.clip ? "Too loud at times: turn the gain down." : st.clicks >= 2 ? b : "Talk: the bar follows your voice.");
	int db = voice_gain_db10(VOICE.gain);
	snprintf(b, sizeof(b), "%d.%d dB", db / 10, db % 10);
	ui_slider(VS_GAIN, "Microphone gain", b, VOICE.gain, 0, VOICE_GAIN_MAX);
}

static void vt_slide(scr_t *s, int id, int v, bool done)
{
	vset_slide(s, id, v, done);
	if (done && v_test) {		// the test starts again with the new gain
		voice_test(false);
		v_test = false;
	}
}

static void vt_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 90u) {
		t = hw_ms();
		ui_dirty();
	}
}

static void voice_screens(void)
{
	vs = (scr_t){ .title = "Voice", .draw = v_draw, .tap = v_tap, .press = v_press, .tick = v_tick, .show = v_show, .key = v_key,
		     .flags = SCR_PLAIN };
	vmemos = (scr_t){ .title = "Memos", .draw = vm_draw, .tap = vm_tap, .hold = vm_hold, .tick = vm_tick, .show = v_show,
			 .act = { IC_TRASH } };
	vset = (scr_t){ .title = "Voice settings", .draw = vset_draw, .tap = vset_tap, .slide = vset_slide,
		       .tick = quick_tick };
	vtest = (scr_t){ .title = "Microphone test", .draw = vt_draw, .slide = vt_slide, .tick = vt_tick, .flags = SCR_AWAKE };
}

void scr_voice_open(void)
{
	if (!v_to[0])
		snprintf(v_to, sizeof(v_to), "%s", VOICE.to);
	voice_screens();
	ui_push(&vs);
}

void scr_voice_to(const char *call)
{
	char c[TL_CALL_LEN];
	if (companion_call(call, c))
		snprintf(v_to, sizeof(v_to), "%s", c);
	scr_voice_open();
}

void voice_poll(void)
{
	voice_status_t st;
	voice_status(&st);
	scr_t *top = ui_top();
	if (v_rec) {
		if (top != &vs || ui_asleep()) {	// the screen was left with a recording going: it isn't sent
			if (st.talking)
				voice_cancel();
			v_rec = v_down = false;
		} else if (!st.talking && st.state != VS_PACK) {
			v_rec = false;
		}
	}
	bool test = top == &vtest && !ui_asleep();
	if (test && !v_test) {
		if (st.state == VS_IDLE && hw_mic_present()) {
			voice_test(true);
			v_test = true;
		}
	} else if (!test && v_test) {
		voice_test(false);
		v_test = false;
	}
	static int fresh;
	int f = voice_fresh();
	if (f > fresh) {			// one came
		if (listed != voice_changes())
			relist();
		if (P4.buzz)
			hw_buzz(120);
		if (top != &vs && top != &vmemos)
			ui_banner(IC_MIC, "A voice memo", nmemos ? memos[0].from : "", scr_voice_open);
	}
	fresh = f;
}

// ---- The WSPR beacon ----------------------------------------------------------------------------------------------
static scr_t ws;
static void ws_draw(scr_t *s)
{
	(void)s;
	char lab[24], val[40], b[64];
	uint32_t hz = wspr_hz();
	const char *say = WS.why[0] ? WS.why : WS.msg[0] ? WS.msg : "WSPR receivers in range write it down";
	int y = ui_y(), h = 102 + d_wrap(&f24, 0, 0, UI_W - 44, say, 0, 2, false, false);
	d_round(UI_SIDE, y, UI_W, h, 20, WS.state == WSPR_ST_SENDING ? RGB(214, 40, 24) : th.card);
	uint16_t fg = WS.state == WSPR_ST_SENDING ? th.accfg : th.fg;
	wspr_row(WSPR_ROW_STATUS, lab, sizeof(lab), val, sizeof(val));
	snprintf(b, sizeof(b), "%s%s", WS.state == WSPR_ST_WAITING || WS.state == WSPR_ST_READY ? "Next one " : "", val);
	b[0] = (char)(b[0] >= 'a' && b[0] <= 'z' ? b[0] - 32 : b[0]);
	d_text_fit(&f44b, UI_SIDE + 22, y + 10, UI_W - 44, b, fg);
	d_wrap(&f24, UI_SIDE + 22, y + 82, UI_W - 44, say, WS.state == WSPR_ST_SENDING ? fg : WS.why[0] ? th.warn : th.dim, 2,
	       false, true);
	ui_space(h + 14);
	bool going = WS.state == WSPR_ST_SENDING || WS.state == WSPR_ST_READY || WS.once;
	const char *one[1] = { going ? "Stop" : "Send one now" };
	uint8_t ic[1] = { going ? IC_STOP : IC_SEND };
	ui_buttons(WSPR_ROW_ONCE + 1, one, ic, 1, going ? -1 : 0);
	ui_card();
	static const uint8_t icons[WSPR_ROW_N] = { IC_CLOCK, 0, 0, IC_CW, IC_BOLT, IC_WSPR, IC_LOCATE, IC_CHECK };
	static const char *const name[WSPR_ROW_N] = { "Beacon goes", NULL, NULL, "Audio offset", "Power",
						     "Drift correction", "Locator", "Sent so far" };
	for (int i = 0; i < WSPR_ROW_N; i++) {
		if (!name[i])
			continue;
		wspr_row(i, lab, sizeof(lab), val, sizeof(val));
		if (i == WSPR_ROW_BEACON && W.every_min)
			snprintf(val, sizeof(val), "every %u min", W.every_min);
		ui_row(i + 1, 0, &(row_t){ .icon = icons[i], .label = name[i], .value = val, .flags = i == WSPR_ROW_SENT ? R_STILL :
					  R_NEXT });
	}
	ui_card_end();
	snprintf(b, sizeof(b), "On %lu.%06lu MHz: 432.300 USB on a receiver's dial. ", (unsigned long)(hz / 1000000u),
		 (unsigned long)(hz % 1000000u));
	ui_note(b);
	ui_note("One takes 110.6 seconds, from an even minute. The link hears nothing while it goes.");
}

static void ws_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id - 1) {
	case WSPR_ROW_BEACON: {
		mitem_t it[WSPR_EVERY_N];
		for (int k = 0; k < WSPR_EVERY_N; k++)
			it[k] = (mitem_t){ IC_NONE, wspr_every_names[k], NULL, wspr_every[k] == W.every_min ? MI_ON : 0 };
		ui_menu("The beacon goes", NULL, it, WSPR_EVERY_N, wspr_ui_pick, NULL);
		break;
	}
	case WSPR_ROW_ONCE:
		if (WS.state == WSPR_ST_SENDING || WS.state == WSPR_ST_READY || WS.once) {
			wspr_stop();
			ui_toast("Stopped");
		} else {
			wspr_once();
			ui_toast("It goes at the next even minute");
		}
		break;
	case WSPR_ROW_AUDIO: ui_edit_num("Audio offset", W.audio_hz, WSPR_AUDIO_MIN, WSPR_AUDIO_MAX, 10, 0, "Hz",
					 wspr_ui_num, "audio"); break;
	case WSPR_ROW_POWER: ui_edit_num("WSPR power", W.power_dbm, hw_rf_min_dbm(), hw_rf_max_dbm(), 1, 0, "dBm",
					 wspr_ui_num, "power"); break;
	case WSPR_ROW_DRIFT: ui_edit_num("Drift correction", W.drift_hz, -200, 200, 1, 0, "Hz from start to end",
					 wspr_ui_num, "drift"); break;
	case WSPR_ROW_LOC:
		ui_edit_text("Locator", "Used without a GPS fix: RF72 or RF72mq. Empty for none", W.loc, 6, ED_NAME, "Save",
			     wspr_ui_text, "loc");
		break;
	default: break;
	}
}

void scr_wspr_open(void)
{
	ws = (scr_t){ .title = "WSPR beacon", .draw = ws_draw, .tap = ws_tap, .tick = quick_tick };
	ui_push(&ws);
}

// ---- The Kestrel --------------------------------------------------------------------------------------------------
static scr_t kes, kfind;
static kes_found_t found[KES_FOUND];
static int nfound;
static bool finding;
enum { K_ON = 1, K_FIND, K_WX, K_FORGET, KF_ROW };

static void k_draw(scr_t *s)
{
	(void)s;
	kes_dev_t d;
	kes_status_t st;
	bl_kestrel_t k;
	uint32_t ms = 0;
	char b[48];
	kestrel_dev(&d);
	kestrel_status(&st);
	bool have = kestrel_reading(&k, &ms) && hw_ms() - ms < WEATHER_STALE_MS;
	if (st.state == KS_READY && st.rssi)
		snprintf(b, sizeof(b), "%d dBm", (int)st.rssi);
	else
		b[0] = 0;
	ui_card();
	ui_row(K_ON, 0, &(row_t){ .icon = IC_KESTREL, .label = "Kestrel DROP", .sub = st.failed ? "No Bluetooth" : st.text,
				 .flags = (uint16_t)(R_SWITCH | (d.on ? R_ON : 0) | (st.failed ? R_WARN : 0)) });
	ui_row(K_FIND, 0, &(row_t){ .icon = IC_SEARCH, .label = d.known ? d.name : "Find one",
				   .sub = d.known ? "Tap to choose another" : NULL, .value = b, .flags = R_NEXT });
	ui_card_end();
	if (st.failed) {
		char w[120];
		snprintf(w, sizeof(w), "%s. To try again, turn the Kestrel off and on here.", st.text);
		ui_note(w);
	}
	if (have) {
		char val[4][24];
		static const char *const nm[4] = { "Temperature", "Humidity", "Pressure here", "Density altitude" };
		for (int i = 0; i < 4; i++)
			snprintf(val[i], sizeof(val[i]), "-");
		if (k.have[KD_TEMP])
			snprintf(val[0], sizeof(val[0]), "%s%ld.%ld" DEG "C", k.v[KD_TEMP] < 0 ? T_MINUS : "",
				 labs((long)k.v[KD_TEMP]) / 100, labs((long)k.v[KD_TEMP]) % 100 / 10);
		if (k.have[KD_RH])
			snprintf(val[1], sizeof(val[1]), "%ld%%", (long)(k.v[KD_RH] + 50) / 100);
		if (k.have[KD_PRESS])
			snprintf(val[2], sizeof(val[2]), "%ld.%ld hPa", (long)k.v[KD_PRESS] / 10, (long)k.v[KD_PRESS] % 10);
		if (k.have[KD_DA])
			snprintf(val[3], sizeof(val[3]), "%ld m", (long)(k.v[KD_DA] + (k.v[KD_DA] < 0 ? -5 : 5)) / 10);
		ui_space(14);
		int y = ui_y(), w = UI_W / 2;
		d_round(UI_SIDE, y, UI_W, 2 * 98 + 18, 20, th.card);
		for (int i = 0; i < 4; i++)
			ui_fact(UI_SIDE + 20 + (i % 2) * w, y + 14 + i / 2 * 98, w - (i % 2 ? 26 : 8), nm[i], val[i], th.fg);
		ui_space(2 * 98 + 18);
	}
	ui_space(14);
	ui_card();
	ui_row(K_WX, 0, &(row_t){ .icon = IC_SEND, .label = "In my beacon", .sub = "Weather with my position",
				  .flags = (uint16_t)(R_SWITCH | (kestrel_send_wx() ? R_ON : 0)) });
	ui_row(K_FORGET, 0, &(row_t){ .icon = IC_TRASH, .label = "Forget this Kestrel", .flags = d.known ? 0 : R_OFF,
				     .color = th.warn });
	ui_card_end();
	ui_note("A Kestrel talks to one device at a time: close the LiNK app on the phone first.");
}

static void k_forget(void *c) { (void)c; kestrel_forget(); ui_toast("Forgotten"); }

static void k_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	kes_dev_t d;
	kestrel_dev(&d);
	switch (id) {
	case K_ON:
		if (!d.on && !kestrel_available()) {
			ui_toast("Bluetooth didn't start");
			break;
		}
		kestrel_set_on(!d.on);
		break;
	case K_FIND:
		nfound = 0;
		finding = true;
		kestrel_find(true);
		ui_push(&kfind);
		break;
	case K_WX: kestrel_set_send_wx(!kestrel_send_wx()); break;
	case K_FORGET: ui_confirm("Forget this Kestrel?", "Forget", true, k_forget, NULL); break;
	default: break;
	}
}

static void kf_draw(scr_t *s)
{
	(void)s;
	if (!nfound) {
		kes_status_t st;
		kestrel_status(&st);
		ui_space(30);
		if (st.failed)
			ui_para(st.text);
		else
			ui_para("Looking. Turn the Kestrel on and hold it near, and close the LiNK app on the phone.");
		return;
	}
	ui_card();
	for (int i = 0; i < nfound; i++) {
		char v[24];
		snprintf(v, sizeof(v), "%d dBm", (int)found[i].rssi);
		ui_row(KF_ROW, i, &(row_t){ .icon = found[i].kestrel ? IC_KESTREL : IC_CHIP, .label = found[i].name[0] ?
					   found[i].name : "No name", .value = v,
					    .color = found[i].kestrel ? 0 : th.dim, .flags = found[i].kestrel ? R_STRONG : 0 });
	}
	ui_card_end();
}

static void kf_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id != KF_ROW || arg >= nfound)
		return;
	kestrel_take(&found[arg]);
	ui_pop();
	ui_toast("Taken: %.24s", found[arg].name[0] ? found[arg].name : "that one");
}

static void kf_tick(scr_t *s)
{
	static uint32_t t;
	if (hw_ms() - t > 700u && !ui_down(KF_ROW, 0)) {	// the list moves: not from under a finger
		bool down = false;
		for (int i = 0; i < nfound; i++)
			down |= ui_down(KF_ROW, i);
		if (!down) {
			t = hw_ms();
			nfound = kestrel_found(found, KES_FOUND);
			ui_dirty();
		}
	}
	quick_tick(s);
}

void scr_kestrel_open(void)
{
	kes = (scr_t){ .title = "Kestrel", .draw = k_draw, .tap = k_tap, .tick = quick_tick };
	kfind = (scr_t){ .title = "Find a Kestrel", .draw = kf_draw, .tap = kf_tap, .tick = kf_tick };
	ui_push(&kes);
}

void kestrel_poll(void)
{
	if (finding && ui_top() != &kfind) {
		finding = false;
		kestrel_find(false);
	}
}
