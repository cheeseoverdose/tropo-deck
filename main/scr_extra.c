// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Deck's screens beyond maps, messages and the radio's settings: the phone app's Wi-Fi, the WSPR beacon, CW, the
// Kestrel, voice memos.
#include "app.h"
#include "web.h"
#include "wspr_svc.h"
#include "cw.h"
#include "kestrel.h"
#include "companion.h"
#include "voice.h"
#include "net.h"
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Phone app: the radio's own Wi-Fi and the page on it (docs/companion.md) ---------------------------------------
// On only while this screen is open: closing it turns the Wi-Fi off, and so does WEB_MIN minutes with no request. The Wi-Fi that
// Tropo Chat is on (net.h) makes room for it meanwhile
// The password is eight digits made up the first time and kept under its own key, apart from the settings.
static list_t wifi;
static char wifi_pw[9];
static bool w_lent, w_tried;		// the chip was asked for; the page's Wi-Fi was started, whether it did or not
enum { W_NET, W_PW, W_PAGE, W_PHONES, W_LEFT, W_N };

static void wifi_pw_load(void)
{
	bool ok = hw_kv_get("wifipw", wifi_pw, sizeof(wifi_pw)) && strlen(wifi_pw) == 8;
	for (int i = 0; ok && i < 8; i++)
		ok = wifi_pw[i] >= '0' && wifi_pw[i] <= '9';
	if (ok)
		return;
	uint32_t r = hw_rand() ^ (hw_rand() << 11) ^ hw_ms();
	snprintf(wifi_pw, sizeof(wifi_pw), "%08lu", (unsigned long)(r % 100000000u));
	hw_kv_set("wifipw", wifi_pw, sizeof(wifi_pw));
}

static int wifi_count(void *c) { (void)c; return W_N; }
static void wifi_row(void *c, int i, row_t *r)
{
	(void)c;
	static const char *const names[W_N] = { "Wi-Fi network", "Password", "Page", "Joined", "Turns off in" };
	snprintf(r->label, sizeof(r->label), "%s", names[i]);
	r->flags = ROW_DIM;
	if (!web_on()) {
		if (i == W_NET) {
			snprintf(r->value, sizeof(r->value), "%s", w_tried ? "didn't start" : "starting");
			r->flags = w_tried ? ROW_WARN : ROW_DIM;
		}
		return;
	}
	uint32_t left = web_left_s();
	switch (i) {
	case W_NET: snprintf(r->value, sizeof(r->value), "%s", web_ssid()); break;
	case W_PW: snprintf(r->value, sizeof(r->value), "%s", wifi_pw); break;
	case W_PAGE: snprintf(r->value, sizeof(r->value), "http://" WEB_IP); break;
	case W_PHONES: snprintf(r->value, sizeof(r->value), "%s", web_clients() ? "a phone or computer" : "nothing yet"); break;
	default: snprintf(r->value, sizeof(r->value), "%lu:%02lu", (unsigned long)(left / 60), (unsigned long)(left % 60)); break;
	}
}
static void wifi_header(void *c, int *y)
{
	(void)c;
	g_text(&F6, 8, *y, "Join this Wi-Fi with a phone, tablet or computer.", th.fg);
	g_text(&F6, 8, *y + 13, "The page opens by itself: files and messages to", th.dim);
	g_text(&F6, 8, *y + 26, "stations on the link. Leaving turns the Wi-Fi off.", th.dim);
	*y += 42;
}
static void wifi_begin(void)
{
	if (w_tried || !net_let_go())
		return;
	w_tried = true;
	web_start(wifi_pw);
}
static void wifi_tick(screen_t *s)
{
	(void)s;
	ui_dirty();
	wifi_begin();
	if (web_on() && web_left_s() == 0) {
		web_stop();
		ui_pop();
		ui_toast("Wi-Fi off");
	}
}
void scr_phone_open(void)
{
	wifi_pw_load();
	list_init(&wifi, "Phone app", wifi_count, wifi_row, NULL, NULL);
	wifi.header = wifi_header;
	wifi.s.tick = wifi_tick;
	wifi.s.back = "Leave, Wi-Fi off";
	net_lend(true);
	w_lent = true;
	w_tried = false;
	wifi_begin();
	list_open(&wifi);
}


// ---- WSPR beacon (docs/wspr.md): sending only -----------------------------------------------------------------------
static list_t wsl;
static int ws_count(void *c) { (void)c; return WSPR_ROW_N; }
static void ws_row(void *c, int i, row_t *r)
{
	(void)c;
	wspr_row(i, r->label, sizeof(r->label), r->value, sizeof(r->value));
	if (i == WSPR_ROW_STATUS || i == WSPR_ROW_SENT)
		r->flags = ROW_DIM;
}
static void ws_act(void *c, int i)
{
	(void)c;
	switch (i) {
	case WSPR_ROW_BEACON: {
		int sel = 0;
		for (int k = 0; k < WSPR_EVERY_N; k++)
			if (wspr_every[k] == W.every_min)
				sel = k;
		ui_pick("WSPR beacon", wspr_every_names, WSPR_EVERY_N, sel, wspr_ui_pick, NULL);
		break;
	}
	case WSPR_ROW_ONCE:
		if (WS.state == WSPR_ST_SENDING || WS.state == WSPR_ST_READY) {
			wspr_stop();
			ui_toast("Stopped");
		} else {
			wspr_once();
			ui_toast("One goes at the next even minute");
		}
		break;
	case WSPR_ROW_AUDIO:
		ui_edit_num("Audio offset", W.audio_hz, WSPR_AUDIO_MIN, WSPR_AUDIO_MAX, 10, 0, "Hz", wspr_ui_num, "audio");
		break;
	case WSPR_ROW_POWER:
		ui_edit_num("WSPR power", W.power_dbm, hw_rf_min_dbm(), hw_rf_max_dbm(), 1, 0, "dBm", wspr_ui_num, "power");
		break;
	case WSPR_ROW_DRIFT:
		ui_edit_num("Drift correction", W.drift_hz, -200, 200, 1, 0, "Hz", wspr_ui_num, "drift");
		break;
	case WSPR_ROW_LOC:
		ui_edit_hint("Used without a GPS fix: RF72 or RF72mq. Empty for none");
		ui_edit_text("Locator", W.loc, 6, ED_TEXT, wspr_ui_text, "loc");
		break;
	default: break;
	}
}
static void ws_header(void *c, int *y)
{
	(void)c;
	char mhz[20];
	uint32_t hz = wspr_hz();
	snprintf(mhz, sizeof(mhz), "%lu.%06lu", (unsigned long)(hz / 1000000u), (unsigned long)(hz % 1000000u));
	g_printf(&F6, 8, *y, th.fg, "%s MHz (dial 432.300 USB). Sends only.", mhz);
	g_text(&F6, 8, *y + 13, WS.why[0] ? WS.why : WS.msg[0] ? WS.msg : "A receiver with WSJT-X hears it.", WS.why[0] ? th.warn : th.dim);
	*y += 29;
}
static void ws_tick(screen_t *s) { (void)s; ui_dirty(); }
static const char *ws_verb(void *c, int i)
{
	(void)c;
	return i == WSPR_ROW_STATUS || i == WSPR_ROW_SENT ? NULL : i != WSPR_ROW_ONCE ? "Change" :
	       WS.state == WSPR_ST_SENDING || WS.state == WSPR_ST_READY ? "Stop" : "Send";
}
void scr_wspr_open(void)
{
	list_init(&wsl, "WSPR beacon", ws_count, ws_row, ws_act, NULL);
	wsl.verb = ws_verb;
	wsl.header = ws_header;
	wsl.s.tick = ws_tick;
	list_open(&wsl);
}

// ---- CW (docs/cw.md) ------------------------------------------------------------------------------------------------
// CW mode is on while this screen is open. The trackball's press is the Morse key (the radio task reads its pin
// itself, so OK does nothing here); what is typed is keyed; Left and Right change the row's setting.
static list_t cwl;
static bool cw_by_screen;
enum { C_SPEED, C_FREQ, C_POWER, C_OVER, C_N };
static int cw_count(void *c) { (void)c; return C_N; }
static void cw_row(void *c, int i, row_t *r)
{
	(void)c;
	static const char *const names[C_N] = { "Speed", "Frequency", "Power", "Carrier counts at" };
	char f[16];
	snprintf(r->label, sizeof(r->label), "%s", names[i]);
	switch (i) {
	case C_SPEED: snprintf(r->value, sizeof(r->value), "< %u wpm >", (unsigned)CW.wpm); break;
	case C_FREQ:
		fmt_freq_mhz(f, sizeof(f), CW.hz);
		snprintf(r->value, sizeof(r->value), "< %s >", f);
		break;
	case C_POWER: snprintf(r->value, sizeof(r->value), "< %d dBm >", (int)CW.power_dbm); break;
	default: snprintf(r->value, sizeof(r->value), "< %u dB over noise >", (unsigned)CW.over_db); break;
	}
}
static void cw_adj(void *c, int i, int dir)
{
	(void)c;
	char v[16], why_not[48];
	static const char *const keys[C_N] = { "wpm", "mhz", "power", "over" };
	if (i == C_FREQ) {
		uint32_t hz = CW.hz + (uint32_t)(dir * 12500);
		snprintf(v, sizeof(v), "%lu.%06lu", (unsigned long)(hz / 1000000u), (unsigned long)(hz % 1000000u));
	} else {
		snprintf(v, sizeof(v), "%d", (i == C_SPEED ? CW.wpm : i == C_POWER ? CW.power_dbm : CW.over_db) + dir);
	}
	if (cw_set(keys[i], v, why_not, sizeof(why_not)))
		cw_save();
	else
		ui_toast("%s", why_not);
}
// The last chars characters of s
static const char *tail(const char *s, size_t chars) { size_t n = strlen(s); return n > chars ? s + n - chars : s; }
static void cw_header(void *c, int *y)
{
	(void)c;
	g_printf(&F6, 8, *y, cw_carrier() ? th.acc : th.dim, "%s", cw_carrier() ? "CARRIER" : "listening");
	if (cw_noise_dbm())
		g_printf(&F6, 110, *y, th.dim, "noise %d dBm%s", cw_noise_dbm(), cw_sending() ? "   keying" : "");
	g_text(&F6, 8, *y + 14, "Heard", th.dim);
	g_text(&F8, 50, *y + 12, tail(cw_heard(), 32), th.fg);
	g_text(&F6, 8, *y + 32, "Sent", th.dim);
	g_text(&F8, 50, *y + 30, tail(cw_keyed(), 32), th.acc);
	g_text(&F6, 8, *y + 50, cw_note()[0] ? cw_note() : "Type: it goes out in Morse. The ball is a key too.", cw_note()[0] ? th.warn : th.dim);
	*y += 66;
}
static bool cw_keyf(void *c, int i, int k)
{
	(void)c;
	(void)i;
	if (k == K_OK || (k == K_MENU && hw_cw_key()))
		return true;	// the Morse key: the radio task has it (held, it isn't for the menu)
	if (k >= 0x20 && k < 0x7F) {
		char t[2] = { (char)k, 0 };
		if (!cw_send_text(t) && k != ' ')
			ui_toast("Morse has no code for %c", k);
		return true;
	}
	return false;
}
static int cw_acts(void *c, int i, ui_act_t *a)
{
	(void)c;
	(void)i;
	a[0] = (ui_act_t){ K_OK, "Morse key", "" };
	return 1;
}
static void cw_tick(screen_t *s)
{
	(void)s;
	ui_dirty();
	if (!cw_on()) {	// it turned itself off: nobody keyed for ten minutes
		cw_by_screen = false;
		ui_pop();
		ui_toast("CW mode off");
	}
}
void scr_cw_open(void)
{
	if (!S.radio_on || !R.present) {
		ui_toast("The radio is off");
		return;
	}
	if (R.wspr_sym || companion_going()) {
		ui_toast(R.wspr_sym ? "A WSPR transmission is going" : "A file is still going");
		return;
	}
	list_init(&cwl, "CW", cw_count, cw_row, NULL, NULL);
	cwl.adj = cw_adj;
	cwl.header = cw_header;
	cwl.keyf = cw_keyf;
	cwl.acts = cw_acts;
	cwl.s.tick = cw_tick;
	cw_by_screen = true;
	cw_mode(true, hw_ms());
	list_open(&cwl);
}

// ---- Kestrel DROP over Bluetooth (docs/bluetooth.md) -----------------------------------------------------------------
static list_t kl, kfl;
static kes_found_t kfound[KES_FOUND];
static int nkfound;
static bool kfind_open;
enum { K_ON, K_DEV, K_STATUS, K_TEMP, K_RH, K_PRESS, K_DA, K_SENDWX, K_FORGET, K_N };

static int kf_count(void *c) { (void)c; return nkfound ? nkfound : 1; }
static void kf_row(void *c, int i, row_t *r)
{
	(void)c;
	if (!nkfound) {
		snprintf(r->label, sizeof(r->label), "Looking (close the LiNK app)");
		r->flags = ROW_DIM;
		return;
	}
	const kes_found_t *f = &kfound[i];
	snprintf(r->label, sizeof(r->label), "%.30s", f->name[0] ? f->name : "(no name)");
	snprintf(r->value, sizeof(r->value), "%s%d dBm", f->kestrel ? "Kestrel  " : "", (int)f->rssi);
	if (!f->kestrel)
		r->flags = ROW_DIM;
}
static void kf_act(void *c, int i)
{
	(void)c;
	if (i >= nkfound)
		return;
	kestrel_take(&kfound[i]);
	ui_pop();
	ui_toast("Taken: %.24s", kfound[i].name[0] ? kfound[i].name : "that one");
}
static void kf_tick(screen_t *s)
{
	(void)s;
	nkfound = kestrel_found(kfound, KES_FOUND);
	if (kfl.s.sel >= kf_count(NULL))
		kfl.s.sel = 0;
	ui_dirty();
}
static const char *kf_verb(void *c, int i) { (void)c; return i < nkfound ? "Take it" : NULL; }
static void kfind_open_list(void)
{
	nkfound = 0;
	list_init(&kfl, "Find a Kestrel", kf_count, kf_row, kf_act, NULL);
	kfl.verb = kf_verb;
	kfl.s.tick = kf_tick;
	kfind_open = true;
	kestrel_find(true);
	list_open(&kfl);
}

static int k_count(void *c) { (void)c; return K_N; }
static void k_row(void *c, int i, row_t *r)
{
	(void)c;
	static const char *const names[K_N] = { "Kestrel DROP", "Device", "", "Temperature", "Humidity", "Pressure here",
						"Density altitude", "Weather in my beacon", "Forget this Kestrel" };
	kes_dev_t d;
	kes_status_t st;
	bl_kestrel_t k;
	uint32_t ms = 0;
	kestrel_dev(&d);
	kestrel_status(&st);
	bool have = kestrel_reading(&k, &ms) && hw_ms() - ms < WEATHER_STALE_MS;
	snprintf(r->label, sizeof(r->label), "%s", names[i]);
	switch (i) {
	case K_ON: snprintf(r->value, sizeof(r->value), "%s", d.on ? "On" : "Off"); break;
	case K_DEV: snprintf(r->value, sizeof(r->value), "%.24s", d.known ? d.name : "find one"); break;
	case K_STATUS:
		snprintf(r->label, sizeof(r->label), "%s", st.text);
		if (st.state == KS_READY && st.rssi)
			snprintf(r->value, sizeof(r->value), "%d dBm", (int)st.rssi);
		r->flags = ROW_DIM;
		break;
	case K_TEMP:
		if (have && k.have[KD_TEMP])
			snprintf(r->value, sizeof(r->value), "%s%ld.%ld" DEG "C", k.v[KD_TEMP] < 0 ? "-" : "",
				 labs((long)k.v[KD_TEMP]) / 100, labs((long)k.v[KD_TEMP]) % 100 / 10);
		r->flags = ROW_DIM;
		break;
	case K_RH:
		if (have && k.have[KD_RH])
			snprintf(r->value, sizeof(r->value), "%ld %%", (long)(k.v[KD_RH] + 50) / 100);
		r->flags = ROW_DIM;
		break;
	case K_PRESS:
		if (have && k.have[KD_PRESS])
			snprintf(r->value, sizeof(r->value), "%ld.%ld hPa", (long)k.v[KD_PRESS] / 10, (long)k.v[KD_PRESS] % 10);
		r->flags = ROW_DIM;
		break;
	case K_DA:
		if (have && k.have[KD_DA])
			snprintf(r->value, sizeof(r->value), "%ld m", (long)(k.v[KD_DA] + (k.v[KD_DA] < 0 ? -5 : 5)) / 10);
		r->flags = ROW_DIM;
		break;
	case K_SENDWX: snprintf(r->value, sizeof(r->value), "%s", kestrel_send_wx() ? "On" : "Off"); break;
	default:
		if (!d.known)
			r->flags = ROW_DIM;
		break;
	}
}
static void k_forget(void *c) { (void)c; kestrel_forget(); ui_toast("Forgotten"); }
static void k_act(void *c, int i)
{
	(void)c;
	kes_dev_t d;
	kestrel_dev(&d);
	switch (i) {
	case K_ON:
		if (!d.on && !kestrel_available()) {	// (turning it off always works)
			ui_toast("Bluetooth didn't start");
			break;
		}
		kestrel_set_on(!d.on);
		break;
	case K_DEV: kfind_open_list(); break;
	case K_SENDWX: kestrel_set_send_wx(!kestrel_send_wx()); break;
	case K_FORGET:
		if (d.known)
			ui_confirm("Forget this Kestrel?", "Forget", k_forget, NULL);
		break;
	default: break;
	}
}
static void k_tick(screen_t *s) { (void)s; ui_dirty(); }
static const char *k_verb(void *c, int i)
{
	(void)c;
	kes_dev_t d;
	kestrel_dev(&d);
	switch (i) {
	case K_ON: return d.on ? UI_TURN_OFF : UI_TURN_ON;
	case K_DEV: return "Find one";
	case K_SENDWX: return kestrel_send_wx() ? UI_TURN_OFF : UI_TURN_ON;
	case K_FORGET: return d.known ? "Forget it" : NULL;
	default: return NULL;
	}
}
void scr_kestrel_open(void)
{
	list_init(&kl, "Kestrel", k_count, k_row, k_act, NULL);
	kl.verb = k_verb;
	kl.s.tick = k_tick;
	list_open(&kl);
}

// ---- Voice memos (docs/voice.md) --------------------------------------------------------------------------------------
// The trackball's press, held, is the talk key on this screen: its pin is read here (the keys it also makes, OK and
// the long press, are let go by). The space bar starts and ends a memo too. A memo that is playing goes on when the
// screen is left; a recording doesn't.
static list_t vl, vml, vtl;
static bool (*v_list_key)(screen_t *, int);
static int (*v_list_acts)(screen_t *, ui_act_t *);
static char v_to[TL_CALL_LEN];
static bool v_down, v_tried, v_hold, v_eat, v_rec, v_test;
static uint32_t v_down_ms, v_eat_ms;
static voice_memo_t v_memos[VOICE_KEEP + 2];
static int v_nmemos;
static uint32_t v_listed;
static EXT_BSS uint8_t v_file[VOICE_FILE_MAX];
#define V_HOLD_MS 350u	// a press held this long is talking; a shorter one is OK
enum { V_TO, V_MEMOS, V_LAST, V_AGAIN, V_AUTO, V_VOL, V_QUAL, V_TEST, V_N };

static void v_relist(void)
{
	v_listed = voice_changes();
	v_nmemos = voice_list(v_memos, VOICE_KEEP + 2);
}

// A level, 0 to 100, as a bar; the last tenth is where the microphone is too loud
static void v_bar(int x, int y, int w, int h, int level, bool clip)
{
	int on = (w - 2) * level / 100;
	g_rect(x, y, w, h, th.line);
	g_fill(x + 1, y + 1, on, h - 2, clip ? th.warn : level > 90 ? th.warn : th.ok);
}

static int v_count(void *c) { (void)c; return V_N; }
static void v_row(void *c, int i, row_t *r)
{
	(void)c;
	static const char *const names[V_N] = { "To", "Memos", "Play my last", "Send it again", "Play them as they come",
						 "Volume", "Quality", "Microphone test" };
	static const char *const qual[VOICE_Q_N] = { "Auto", "Best (3200)", "Good (1300)", "Small (700C)" };
	voice_status_t st;
	voice_status(&st);
	snprintf(r->label, sizeof(r->label), "%s", names[i]);
	switch (i) {
	case V_TO: snprintf(r->value, sizeof(r->value), "%s", v_to[0] ? v_to : "choose"); break;
	case V_MEMOS: {
		int fresh = voice_fresh();
		if (v_nmemos && fresh)
			snprintf(r->value, sizeof(r->value), "%d, %d new", v_nmemos, fresh);
		else if (v_nmemos)
			snprintf(r->value, sizeof(r->value), "%d", v_nmemos);
		else
			snprintf(r->value, sizeof(r->value), "none yet");
		break;
	}
	case V_LAST:
		if (st.have_last)
			snprintf(r->value, sizeof(r->value), "%u.%u s, %s", (unsigned)(st.last_ms / 1000u),
				 (unsigned)(st.last_ms % 1000u / 100u), voice_modes[st.last_mode].name);
		else
			snprintf(r->value, sizeof(r->value), "nothing yet");
		break;
	case V_AGAIN:
		if (st.have_last && v_to[0])
			snprintf(r->value, sizeof(r->value), "to %s", v_to);
		break;
	case V_AUTO: snprintf(r->value, sizeof(r->value), "%s", VOICE.autoplay ? "On" : "Off"); break;
	case V_VOL: snprintf(r->value, sizeof(r->value), "< %u >", (unsigned)VOICE.volume); break;
	case V_QUAL: snprintf(r->value, sizeof(r->value), "< %s >", qual[VOICE.quality < VOICE_Q_N ? VOICE.quality : 0]); break;
	default: break;
	}
	if ((i == V_LAST || i == V_AGAIN) && !st.have_last)
		r->flags = ROW_DIM;
}

// How the last memo's send stands, in a line; false when there is none to tell of
static bool v_send_line(const voice_status_t *st, char *b, size_t n, bool *bad)
{
	uint8_t state;
	uint32_t done, total;
	bool stopped;
	*bad = false;
	if (!st->send_id || !companion_progress(st->send_id, &state, &done, &total, &stopped))
		return false;
	switch (state) {
	case TL_ST_QUEUED: snprintf(b, n, "To %s: waiting for the channel", st->last_to); break;
	case TL_ST_SENDING: snprintf(b, n, "To %s: sending, %u%%", st->last_to, (unsigned)(total ? done * 100u / total : 0)); break;
	case TL_ST_DELIVERED: snprintf(b, n, "%s has it", st->last_to); break;
	case TL_ST_NO_AIR:
		snprintf(b, n, "Stopped: over " APP_AIR_MAX_TEXT " on the air");
		*bad = true;
		break;
	default:
		if (stopped)
			snprintf(b, n, "Stopped");
		else
			snprintf(b, n, "No answer from %s", st->last_to);
		*bad = !stopped;
		break;
	}
	return true;
}

static void v_header(void *c, int *y)
{
	(void)c;
	voice_status_t st;
	char line[64];
	bool bad = false;
	int y0 = *y;
	voice_status(&st);
	const char *hint = "Hold the ball down and talk. Let go to send it.";
	if (st.state == VS_REC) {
		g_fcircle(14, y0 + 8, 6, th.warn);
		g_printf(&F8, 26, y0, th.fg, "Recording for %s", v_to);
		snprintf(line, sizeof(line), "%u s of %u", (unsigned)(st.rec_ms / 1000u), (unsigned)(st.max_ms / 1000u));
		g_text_r(&F8, LCD_W - 8, y0, line, th.acc);
		v_bar(8, y0 + 20, LCD_W - 16, 10, st.level[0] > st.level[1] ? st.level[0] : st.level[1], st.clip);
		hint = v_hold ? "Let go to send it." : "Talk. It isn't sent until you say so.";
	} else if (st.state == VS_PACK) {
		g_printf(&F8, 8, y0, th.fg, "Packing it: %u%%", (unsigned)st.pct);
		v_bar(8, y0 + 20, LCD_W - 16, 10, st.pct, false);
		hint = "It goes by itself when that is done.";
	} else if (st.state == VS_PLAY) {
		g_printf(&F8, 8, y0, th.fg, "Playing %s", st.play_who[0] ? st.play_who : "a memo");
		snprintf(line, sizeof(line), "%u s of %u", (unsigned)(st.play_ms / 1000u), (unsigned)((st.play_total_ms + 500u) / 1000u));
		g_text_r(&F8, LCD_W - 8, y0, line, th.acc);
		v_bar(8, y0 + 20, LCD_W - 16, 10, st.play_total_ms ? (int)(st.play_ms * 100u / st.play_total_ms) : 0, false);
		hint = "";
	} else {
		if (v_send_line(&st, line, sizeof(line), &bad))
			g_text(&F8, 8, y0, line, bad ? th.warn : th.fg);
		else
			g_text(&F8, 8, y0, hw_mic_present() ? "Ready" : "No microphone found", hw_mic_present() ? th.fg : th.warn);
		if (st.note[0])
			g_text(&F6, 8, y0 + 20, st.note, st.warn ? th.warn : th.dim);
	}
	g_text(&F6, 8, y0 + 35, hint, th.dim);
	g_hline(6, y0 + 50, LCD_W - 12, th.line);
	*y += 54;
}

static void v_start(bool by_hold)
{
	char why[56];
	if (!v_to[0]) {
		ui_toast("Choose who it is for first");
		v_eat = by_hold;
		return;
	}
	if (!voice_rec_start(v_to, why, sizeof(why))) {
		ui_toast("%s", why);
		v_eat = by_hold;
		return;
	}
	v_rec = true;
	v_hold = by_hold;
}

static void v_to_typed(const char *t, void *c)
{
	(void)c;
	char call[TL_CALL_LEN];
	if (!t[0])
		return;
	if (!companion_call(t, call)) {
		ui_toast("That isn't a callsign");
		return;
	}
	snprintf(v_to, sizeof(v_to), "%s", call);
}
static char v_pick_names[10][TL_CALL_LEN + 8];
static const char *v_pick_items[11];
static void v_to_picked(int i, void *c)
{
	(void)c;
	if (i == 0) {
		ui_edit_hint("Their callsign, like ZL1ABC-7");
		ui_edit_text("To (callsign)", "", 9, ED_UPPER, v_to_typed, NULL);
	} else if (i > 0) {
		// the callsign is the name's first word
		char call[TL_CALL_LEN + 8];
		snprintf(call, sizeof(call), "%s", v_pick_names[i - 1]);
		call[strcspn(call, " ")] = 0;
		v_to_typed(call, NULL);
	}
}
static void v_send_again(void *c)
{
	(void)c;
	char why[56];
	if (!voice_send_last(v_to, why, sizeof(why)))
		ui_toast("%s", why);
}
static void vm_open(void);
static void vt_open(void);
static void v_act(void *c, int i)
{
	(void)c;
	voice_status_t st;
	voice_status(&st);
	switch (i) {
	case V_TO: {
		// the stations heard, the last heard first, after the way to type one
		int n = 0;
		v_pick_items[0] = "Type a callsign";
		for (int k = 0; k < sta_count() && n < 10; k++) {
			const station_t *s = sta_at(k);
			snprintf(v_pick_names[n], sizeof(v_pick_names[n]), "%s%s", s->call, s->top == TL_L_SHARED ? "" : " (fast)");
			v_pick_items[n + 1] = v_pick_names[n];
			n++;
		}
		ui_pick("Who is it for?", v_pick_items, n + 1, n ? 1 : 0, v_to_picked, NULL);
		break;
	}
	case V_MEMOS: vm_open(); break;
	case V_LAST:
		if (!st.have_last)
			ui_toast("Nothing recorded yet");
		else if (!voice_play_last())
			ui_toast("Something else is still going");
		break;
	case V_AGAIN:
		if (!st.have_last)
			ui_toast("Nothing recorded yet");
		else if (!v_to[0])
			ui_toast("Choose who it is for first");
		else
			v_send_again(NULL);
		break;
	case V_AUTO:
		VOICE.autoplay = !VOICE.autoplay;
		voice_save();
		break;
	case V_TEST: vt_open(); break;
	default: break;
	}
}
static void v_adj(void *c, int i, int dir)
{
	(void)c;
	if (i == V_AUTO) {
		VOICE.autoplay = !VOICE.autoplay;
	} else if (i == V_VOL) {
		int v = VOICE.volume + dir;
		VOICE.volume = (uint8_t)(v < 1 ? 1 : v > VOICE_VOL_MAX ? VOICE_VOL_MAX : v);
	} else if (i == V_QUAL) {
		VOICE.quality = (uint8_t)((VOICE.quality + VOICE_Q_N + dir) % VOICE_Q_N);
	} else {
		return;
	}
	voice_save();
}
static bool v_key(screen_t *s, int k)
{
	voice_status_t st;
	voice_status(&st);
	// the talk key's own press also comes as OK, or as the long press: neither is meant
	if ((k == K_OK || k == K_MENU) && (v_hold || v_eat || ms_ahead(hw_ms(), v_eat_ms)))
		return true;
	if (st.talking) {
		if (k == ' ' || k == K_OK)
			voice_rec_stop();
		else if (k == K_BKSP || k == K_BACK)
			voice_cancel();
		return true;	// nothing else while it records
	}
	if ((st.state == VS_PACK || st.state == VS_PLAY) && (k == K_BKSP || k == K_BACK)) {
		voice_cancel();
		return true;
	}
	if (k == ' ') {
		v_start(false);
		return true;
	}
	return v_list_key(s, k);
}
static void v_enter(screen_t *s)
{
	(void)s;
	v_relist();
}
static void v_tick(screen_t *s)
{
	(void)s;
	if (v_listed != voice_changes())
		v_relist();
	ui_dirty();
}
// From the main loop: the talk key
static void v_poll(void)
{
	uint32_t now = hw_ms();
	voice_status_t st;
	if (ui_top() != &vl.s) {
		if (v_rec) {	// the screen was left with a recording going: it isn't sent
			voice_status(&st);
			if (st.talking)
				voice_cancel();
			v_rec = false;
		}
		v_down = v_tried = v_hold = v_eat = false;
		return;
	}
	bool down = hw_cw_key();
	if (down && !v_down) {
		v_down = true;
		v_tried = false;
		v_down_ms = now;
	} else if (!down && v_down) {
		v_down = false;
		if (v_hold)
			voice_rec_stop();
		if (v_hold || v_eat)
			v_eat_ms = now + 300u;	// the OK this press may still bring
		v_hold = v_eat = false;
	}
	if (down && !v_tried && now - v_down_ms >= V_HOLD_MS) {
		v_tried = true;
		voice_status(&st);
		if (st.talking) {	// one started with the space bar is going: the press ends it
			voice_rec_stop();
			v_eat = true;
		} else {
			v_start(true);
		}
		ui_dirty();
	}
	if (v_rec) {
		voice_status(&st);
		if (!st.talking && st.state != VS_PACK)
			v_rec = false;
		ui_hold();
	}
}
static const char *v_verb(void *c, int i)
{
	(void)c;
	voice_status_t st;
	voice_status(&st);
	switch (i) {
	case V_TO: return "Choose";
	case V_MEMOS: case V_TEST: return UI_OPEN;
	case V_LAST: return st.have_last ? "Play" : NULL;
	case V_AGAIN: return st.have_last && v_to[0] ? "Send" : NULL;
	case V_AUTO: return VOICE.autoplay ? UI_TURN_OFF : UI_TURN_ON;
	default: return NULL;
	}
}
static int v_acts(screen_t *s, ui_act_t *a)
{
	int n = 0;
	voice_status_t st;
	voice_status(&st);
	if (st.state == VS_REC) {
		if (!v_hold)
			a[n++] = (ui_act_t){ ' ', "Send it", NULL };
		a[n++] = (ui_act_t){ K_BKSP, "Throw it away", NULL };
		return n;
	}
	if (st.state == VS_PACK || st.state == VS_PLAY) {
		a[n++] = (ui_act_t){ K_BKSP, st.state == VS_PLAY ? "Stop" : "Throw it away", NULL };
		return n;
	}
	n = v_list_acts(s, a);
	a[n++] = (ui_act_t){ ' ', "Talk", "Talk: Space again sends it" };
	return n;
}
static void v_open(void)
{
	list_init(&vl, "Voice", v_count, v_row, v_act, NULL);
	vl.verb = v_verb;
	v_list_acts = vl.s.acts;
	vl.s.acts = v_acts;
	vl.adj = v_adj;
	vl.header = v_header;
	vl.s.tick = v_tick;
	vl.s.enter = v_enter;
	v_list_key = vl.s.key;
	vl.s.key = v_key;
	list_open(&vl);
}
void scr_voice_open(void)
{
	if (!v_to[0])
		snprintf(v_to, sizeof(v_to), "%s", VOICE.to);
	v_open();
}
void scr_voice_to(const char *call)
{
	char c[TL_CALL_LEN];
	if (companion_call(call, c))
		snprintf(v_to, sizeof(v_to), "%s", c);
	v_open();
}

// The memos that came, the newest first
static void fmt_when(uint32_t t, char *b, size_t n)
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
static int vm_count(void *c) { (void)c; return v_nmemos; }
static void vm_row(void *c, int i, row_t *r)
{
	(void)c;
	const voice_memo_t *m = &v_memos[i];
	char when[16];
	fmt_when(m->time, when, sizeof(when));
	snprintf(r->label, sizeof(r->label), "%s  %s", m->from, when);
	snprintf(r->value, sizeof(r->value), "%s%u.%u s", m->fresh ? "new  " : "", (unsigned)(m->seconds10 / 10u),
		 (unsigned)(m->seconds10 % 10u));
}
static void vm_header(void *c, int *y)
{
	(void)c;
	voice_status_t st;
	voice_status(&st);
	if (st.state == VS_PLAY)
		g_printf(&F6, 8, *y, th.acc, "Playing %s: %u s of %u", st.play_who, (unsigned)(st.play_ms / 1000u),
			 (unsigned)((st.play_total_ms + 500u) / 1000u));
	else
		g_text(&F6, 8, *y, v_nmemos ? "The newest first" : "Memos sent to this radio are kept here.", th.dim);
	*y += 16;
}
static const char *vm_verb(void *c, int i) { (void)c; (void)i; return "Play"; }
static int vm_acts(void *c, int i, ui_act_t *a)
{
	(void)c;
	(void)i;
	int n = 0;
	voice_status_t st;
	voice_status(&st);
	if (v_nmemos) {
		a[n++] = (ui_act_t){ 'r', "Answer", "Answer it with one of yours" };
		a[n++] = (ui_act_t){ 'd', "Delete", "Delete it" };
		a[n++] = (ui_act_t){ 'a', NULL, "Delete them all" };
	}
	if (st.state == VS_PLAY)
		a[n++] = (ui_act_t){ K_BKSP, "Stop", NULL };
	return n;
}
static void vm_act(void *c, int i)
{
	(void)c;
	const voice_memo_t *m = &v_memos[i];
	uint32_t n = voice_load(m->name, v_file, sizeof(v_file));
	if (!n) {
		ui_toast("That memo can't be read");
		v_relist();
	} else if (!voice_play(v_file, n, m->from)) {
		ui_toast("Something else is still going");
	} else {
		voice_played(m->name);
	}
}
static void vm_delete_one(void *c)
{
	(void)c;
	if (vml.s.sel < v_nmemos)
		(void)voice_delete(v_memos[vml.s.sel].name);
	v_relist();
}
static void vm_delete_all(void *c)
{
	(void)c;
	ui_toast("%d deleted", voice_delete_all());
	v_relist();
}
static bool vm_keyf(void *c, int i, int k)
{
	(void)c;
	voice_status_t st;
	voice_status(&st);
	if (st.state == VS_PLAY && (k == K_BKSP || k == K_BACK)) {
		voice_cancel();
		return true;
	}
	if (v_nmemos && (k == 'd' || k == 'D')) {
		ui_confirm("Delete this memo?", "Delete", vm_delete_one, NULL);
		return true;
	}
	if (v_nmemos && (k == 'a' || k == 'A')) {
		ui_confirm("Delete every memo?", "Delete all", vm_delete_all, NULL);
		return true;
	}
	if (v_nmemos && i < v_nmemos && (k == 'r' || k == 'R')) {	// back to the Voice screen, with its sender as To
		snprintf(v_to, sizeof(v_to), "%s", v_memos[i].from);
		ui_pop();
		ui_toast("To %s: hold the ball down and talk", v_to);
		return true;
	}
	return false;
}
static void vm_tick(screen_t *s)
{
	(void)s;
	if (v_listed != voice_changes())
		v_relist();
	ui_dirty();
}
static void vm_open(void)
{
	v_relist();
	list_init(&vml, "Voice memos", vm_count, vm_row, vm_act, NULL);
	vml.header = vm_header;
	vml.keyf = vm_keyf;
	vml.verb = vm_verb;
	vml.acts = vm_acts;
	vml.s.tick = vm_tick;
	list_open(&vml);
}

// The microphone test: both inputs' levels while the screen is open, and the two settings they depend on
enum { VT_GAIN, VT_INPUT, VT_N };
static int vt_count(void *c) { (void)c; return VT_N; }
static void vt_row(void *c, int i, row_t *r)
{
	(void)c;
	static const char *const in[VOICE_IN_N] = { "Auto", "1", "2" };
	if (i == VT_GAIN) {
		int db = voice_gain_db10(VOICE.gain);
		snprintf(r->label, sizeof(r->label), "Gain");
		if (db % 10)
			snprintf(r->value, sizeof(r->value), "< %d.%d dB >", db / 10, db % 10);
		else
			snprintf(r->value, sizeof(r->value), "< %d dB >", db / 10);
	} else {
		snprintf(r->label, sizeof(r->label), "Input");
		snprintf(r->value, sizeof(r->value), "< %s >", in[VOICE.input < VOICE_IN_N ? VOICE.input : 0]);
	}
}
static void vt_adj(void *c, int i, int dir)
{
	(void)c;
	if (i == VT_GAIN) {
		int g = VOICE.gain + dir;
		VOICE.gain = (uint8_t)(g < 0 ? 0 : g > VOICE_GAIN_MAX ? VOICE_GAIN_MAX : g);
		voice_test(false);	// the test starts again with the new gain (scr_extra_poll)
		v_test = false;
	} else {
		VOICE.input = (uint8_t)((VOICE.input + VOICE_IN_N + dir) % VOICE_IN_N);
	}
	voice_save();
}
static void vt_header(void *c, int *y)
{
	(void)c;
	voice_status_t st;
	voice_status(&st);
	int y0 = *y;
	bool on = st.state == VS_TEST;
	for (int ch = 0; ch < 2; ch++) {
		g_printf(&F8, 8, y0 + ch * 22, th.fg, "Input %d", ch + 1);
		v_bar(84, y0 + 3 + ch * 22, LCD_W - 96, 12, on ? st.level[ch] : 0, false);
	}
	char clicks[56];
	snprintf(clicks, sizeof(clicks), "Clicks on its line, %u a second: taken out.", (unsigned)st.clicks);
	const char *note = !hw_mic_present() ? "No microphone found." : !on ? "Waiting for the microphone." :
			   st.dead ? "Its converter is on, and sends nothing." :
			   st.clip ? "Too loud at times: turn the gain down." :
			   st.clicks >= 2 ? clicks : "Talk: the microphone's input is the bar that moves.";
	g_text(&F6, 8, y0 + 48, note, !hw_mic_present() || (on && (st.dead || st.clip)) ? th.warn : th.dim);
	g_text(&F6, 8, y0 + 62, "Speech should reach the middle, not the end.", th.dim);
	g_hline(6, y0 + 78, LCD_W - 12, th.line);
	*y += 82;
}
static void vt_tick(screen_t *s)
{
	(void)s;
	ui_dirty();
}
static void vt_open(void)
{
	list_init(&vtl, "Microphone test", vt_count, vt_row, NULL, NULL);
	vtl.adj = vt_adj;
	vtl.header = vt_header;
	vtl.s.tick = vt_tick;
	list_open(&vtl);
}
static void vt_poll(void)
{
	bool top = ui_top() == &vtl.s;
	if (top && !v_test) {
		voice_status_t st;
		voice_status(&st);
		if (st.state == VS_IDLE && hw_mic_present()) {	// after a memo that was playing, or the gain was changed
			voice_test(true);
			v_test = true;
		}
	} else if (!top && v_test) {
		voice_test(false);
		v_test = false;
	}
}

// From the main loop: whatever closed a screen, what it turned on goes off with it (the Wi-Fi; CW mode; looking for
// Bluetooth devices; a recording; the microphone test); the WSPR beacon keeps its schedule
void scr_extra_poll(void)
{
	v_poll();
	vt_poll();
	voice_ui_poll();
	if (w_lent && ui_top() != &wifi.s) {
		web_stop();
		net_lend(false);
		w_lent = false;
	}
	if (cw_by_screen && !ui_is_open(&cwl.s)) {	// (not for the menu over it)
		cw_by_screen = false;
		cw_mode(false, hw_ms());
	}
	if (kfind_open && ui_top() != &kfl.s) {
		kfind_open = false;
		kestrel_find(false);
	}
	wspr_poll();
}
