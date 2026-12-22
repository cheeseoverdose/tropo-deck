// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Deck's screens beyond maps, messages and the radio's settings: the phone app's Wi-Fi, the WSPR beacon, CW, the
// Kestrel.
#include "app.h"
#include "web.h"
#include "wspr_svc.h"
#include "cw.h"
#include "kestrel.h"
#include "companion.h"
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Phone app: the radio's own Wi-Fi and the page on it (docs/companion.md) ---------------------------------------
// On only while this screen is open: closing it turns the Wi-Fi off, and so does WEB_MIN minutes with no request.
// The password is eight digits made up the first time and kept under its own key, apart from the settings.
static list_t wifi;
static char wifi_pw[9];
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
			snprintf(r->value, sizeof(r->value), "didn't start");
			r->flags = ROW_WARN;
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
	g_text(&F6, 8, *y + 26, "stations on the link. Backspace: Wi-Fi off.", th.dim);
	*y += 42;
}
static void wifi_tick(screen_t *s)
{
	(void)s;
	ui_dirty();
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
	web_start(wifi_pw);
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
void scr_wspr_open(void)
{
	list_init(&wsl, "WSPR beacon", ws_count, ws_row, ws_act, NULL);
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
	g_text(&F6, 8, *y + 50, cw_note()[0] ? cw_note() : "Type to key it. The trackball's press is the key.", cw_note()[0] ? th.warn : th.dim);
	*y += 66;
}
static bool cw_keyf(void *c, int i, int k)
{
	(void)c;
	(void)i;
	if (k == K_OK)
		return true;	// the Morse key: the radio task has it
	if (k >= 0x20 && k < 0x7F) {
		char t[2] = { (char)k, 0 };
		if (!cw_send_text(t) && k != ' ')
			ui_toast("Morse has no code for %c", k);
		return true;
	}
	return false;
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
		snprintf(r->label, sizeof(r->label), "Looking... (the Kestrel LiNK app closed?)");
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
static void kfind_open_list(void)
{
	nkfound = 0;
	list_init(&kfl, "Find a Kestrel", kf_count, kf_row, kf_act, NULL);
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
void scr_kestrel_open(void)
{
	list_init(&kl, "Kestrel", k_count, k_row, k_act, NULL);
	kl.s.tick = k_tick;
	list_open(&kl);
}

// From the main loop: whatever closed a screen, what it turned on goes off with it (the Wi-Fi; CW mode; looking for
// Bluetooth devices); the WSPR beacon keeps its schedule
void scr_extra_poll(void)
{
	if (web_on() && ui_top() != &wifi.s)
		web_stop();
	if (cw_by_screen && ui_top() != &cwl.s) {
		cw_by_screen = false;
		cw_mode(false, hw_ms());
	}
	if (kfind_open && ui_top() != &kfl.s) {
		kfind_open = false;
		kestrel_find(false);
	}
	wspr_poll();
}
