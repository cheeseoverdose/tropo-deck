// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The WSPR beacon's schedule and settings: see wspr_svc.h.
//
// A transmission may start one second into any even minute of UTC. The beacon takes one slot in every N (N from the
// setting: every 4 minutes is one in two), which one by the callsign, so two radios with the same setting don't
// always send over each other. A second and a half before its slot it builds the message and hands it to the radio
// task with the time to start; the radio task does the rest. A slot is passed up, with the reason kept for the
// screen, when the time isn't known, there is no position, the callsign isn't one a WSPR message can carry, the
// link is in use (a WSPR transmission makes the radio deaf to it for 110 seconds), or the amplifier is too hot.
#include "wspr_svc.h"
#include "cw.h"
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WSPR_CFG_VERSION 1
#define LINK_QUIET_MS	15000u		// nothing heard on the link and nothing of ours queued for this long
#define PREPARE_MS	1500u		// the message is handed over this long before its slot

_Static_assert(WSPR_TX_MS < APP_AIR_MAX_MS, "a WSPR transmission is inside the owner's limit on the air");

wspr_cfg_t W;
wspr_state_t WS;
const uint8_t wspr_every[WSPR_EVERY_N] = { 0, 4, 10, 20, 60 };
static bool handed;		// a job is with the radio task
static uint32_t handed_ms;	// ... to start then
static uint32_t count_seen;

static void defaults(void)
{
	memset(&W, 0, sizeof(W));
	W.version = WSPR_CFG_VERSION;
	W.every_min = 0;
	W.audio_hz = WSPR_AUDIO_MID;
	// low power by default: less heat in the oscillator, so less drift, and WSPR needs little
	W.power_dbm = hw_rf_max_dbm() > 22 ? 20 : 10;	// 100 mW from a T-Beam 1W, 10 mW from a T-Deck
	if (W.power_dbm < hw_rf_min_dbm())
		W.power_dbm = hw_rf_min_dbm();
}

void wspr_start(void)
{
	wspr_cfg_t c;
	defaults();
	if (hw_kv_get("wspr", &c, sizeof(c)) && c.version == WSPR_CFG_VERSION) {
		c.loc[sizeof(c.loc) - 1] = 0;
		W = c;
	}
	memset(&WS, 0, sizeof(WS));
	count_seen = R.wspr_count;
}

void wspr_save(void) { hw_kv_set("wspr", &W, sizeof(W)); }
uint32_t wspr_hz(void) { return WSPR_DIAL_HZ + W.audio_hz; }
void wspr_once(void) { WS.once = true; }

void wspr_stop(void)
{
	WS.once = false;
	handed = false;
	radio_wspr_cancel();
}

static bool loc_ok(const char *s)
{
	size_t n = strlen(s);
	if (n != 4 && n != 6)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		bool ok = i < 2 ? (c >= 'A' && c <= 'R') : i < 4 ? (c >= '0' && c <= '9') : (c >= 'a' && c <= 'x');
		if (!ok)
			return false;
	}
	return true;
}

bool wspr_loc_now(char out[7], bool *gps)
{
	nav_view_t v;
	navigate_view(&v);
	if (v.fix) {
		wspr_locator(v.pos.lat, v.pos.lon, out);
		if (gps)
			*gps = true;
		return true;
	}
	if (gps)
		*gps = false;
	if (!W.loc[0])
		return false;
	snprintf(out, 7, "%s", W.loc);
	return true;
}

bool wspr_set(const char *key, const char *value, char *why, size_t n)
{
	char *end = NULL;
	long v = strtol(value, &end, 10);
	bool num = value[0] && end && *end == 0;
	if (n)
		why[0] = 0;
	if (strcmp(key, "every") == 0) {
		for (int i = 0; num && i < WSPR_EVERY_N; i++)
			if (wspr_every[i] == v) {
				W.every_min = (uint8_t)v;
				return true;
			}
		snprintf(why, n, "Every 4, 10, 20 or 60 minutes, or 0 for off");
	} else if (strcmp(key, "audio") == 0) {
		if (num && v >= WSPR_AUDIO_MIN && v <= WSPR_AUDIO_MAX) {
			W.audio_hz = (uint16_t)v;
			return true;
		}
		snprintf(why, n, "The audio offset is %u to %u Hz", WSPR_AUDIO_MIN, WSPR_AUDIO_MAX);
	} else if (strcmp(key, "power") == 0) {
		if (num && v >= hw_rf_min_dbm() && v <= hw_rf_max_dbm()) {
			W.power_dbm = (int8_t)v;
			return true;
		}
		snprintf(why, n, "This radio's power is %d to %d dBm", hw_rf_min_dbm(), hw_rf_max_dbm());
	} else if (strcmp(key, "drift") == 0) {
		if (num && v >= -200 && v <= 200) {
			W.drift_hz = (int16_t)v;
			return true;
		}
		snprintf(why, n, "The drift correction is -200 to 200 Hz");
	} else if (strcmp(key, "loc") == 0) {
		// as typed: the field and square in capitals, the subsquare small
		char l[7];
		size_t k = 0;
		for (const char *p = value; *p && k < 6; p++) {
			if (*p == ' ')
				continue;
			char c = *p;
			if (k < 2 && c >= 'a' && c <= 'z')
				c = (char)(c - 32);
			if (k >= 4 && c >= 'A' && c <= 'Z')
				c = (char)(c + 32);
			l[k++] = c;
		}
		l[k] = 0;
		if (k == 0 || loc_ok(l)) {
			snprintf(W.loc, sizeof(W.loc), "%s", l);
			return true;
		}
		snprintf(why, n, "A locator is like RF72 or RF72mq");
	} else {
		snprintf(why, n, "No such setting");
	}
	return false;
}

// The slots between transmissions, and which of them is this radio's
static uint32_t slots(void) { return W.every_min ? W.every_min / 2u : 1u; }
static uint32_t phase(void)
{
	uint32_t h = 0;
	for (const char *p = S.call; *p; p++)
		h = h * 31u + (uint8_t)*p;
	return h % slots();
}

static void why(const char *s) { snprintf(WS.why, sizeof(WS.why), "%s", s); }

// Everything a transmission needs is there: the message is built into job. False, with WS.why, when not
static bool prepare(wspr_job_t *job)
{
	char loc[7];
	if (!S.radio_on || !R.present) {
		why("The radio is off");
		return false;
	}
	if (cw_on()) {
		why("Passed up a slot: CW mode is on");
		return false;
	}
	if (!S.call[0]) {
		why("Set this radio's callsign first");
		return false;
	}
	if (!wspr_call_ok(S.call)) {
		why("This callsign can't go in a WSPR message");
		return false;
	}
	if (!wspr_loc_now(loc, NULL)) {
		why("No position: wait for the GPS or set a locator");
		return false;
	}
	if (!hw_rf_tx_ok()) {
		why("Too hot to send");
		return false;
	}
	app_lock();
	bool busy = tl_link_queued(&LINK) != 0 || LINK.rx.active || (R.last_rx_ms && hw_ms() - R.last_rx_ms < LINK_QUIET_MS);
	app_unlock();
	if (busy) {
		why("Passed up a slot: the link was in use");
		return false;
	}
	int dbm = wspr_dbm(app_bench() ? 0 : W.power_dbm);
	loc[4] = 0;
	if (!wspr_encode(S.call, loc, dbm, job->sym)) {
		why("This callsign can't go in a WSPR message");
		return false;
	}
	snprintf(WS.msg, sizeof(WS.msg), "%s %s %d", S.call, loc, dbm);
	job->hz = wspr_hz();
	job->power_dbm = W.power_dbm;
	job->drift_hz = W.drift_hz;
	return true;
}

void wspr_poll(void)
{
	// what the radio task has done since the last look
	if (R.wspr_count != count_seen) {
		WS.sent += R.wspr_count - count_seen;
		count_seen = R.wspr_count;
	}
	if (R.wspr_sym) {
		WS.state = WSPR_ST_SENDING;
		handed = false;
		return;
	}
	if (!BAND_HAS_WSPR) {		// (a T-Deck with the 868/915 MHz radio: the setting stays, for the day it is on 70 cm again)
		WS.state = WSPR_ST_OFF;
		WS.once = handed = false;
		WS.why[0] = 0;
		return;
	}
	if (handed && (int32_t)(hw_ms() - handed_ms) > 3000)
		handed = false;		// its time went by: the radio task passed it up (R.err says why)
	bool want_any = W.every_min != 0 || WS.once;
	uint32_t t, ms;
	if (!want_any) {
		WS.state = WSPR_ST_OFF;
		WS.why[0] = 0;
		return;
	}
	if (!app_time_ms(&t, &ms)) {
		WS.state = WSPR_ST_WAITING;
		WS.next_in_ms = 0;
		why("No time yet: needs the GPS, or the phone app opened once");
		return;
	}
	// the next slot, and the next one that is this radio's
	uint32_t wait = wspr_wait_ms(t, ms);
	uint32_t slot = (t + (wait + 999u) / 1000u) / WSPR_PERIOD_S;
	uint32_t ahead = 0;
	if (!WS.once)
		while ((slot + ahead) % slots() != phase())
			ahead++;
	WS.next_in_ms = wait + ahead * WSPR_PERIOD_S * 1000u;
	if (handed) {
		WS.state = WSPR_ST_READY;
		WS.next_in_ms = (uint32_t)(handed_ms - hw_ms()) < 5000u ? handed_ms - hw_ms() : 0;
		return;
	}
	WS.state = WSPR_ST_WAITING;
	if (ahead != 0 || wait > PREPARE_MS || wait < 300u)
		return;
	static wspr_job_t job;
	static uint32_t tried_slot;
	if (tried_slot == slot)
		return;		// this slot was looked at already, and passed up
	tried_slot = slot;
	if (!prepare(&job))
		return;
	job.start_ms = hw_ms() + wait;
	if (!radio_wspr(&job)) {
		why("Passed up a slot: the radio was busy");
		return;
	}
	handed = true;
	handed_ms = job.start_ms;
	WS.once = false;
	WS.why[0] = 0;
	WS.state = WSPR_ST_READY;
}

size_t wspr_json(char *buf, size_t max)
{
	char loc[7] = "", mhz[16];
	bool gps = false, has = wspr_loc_now(loc, &gps);
	static const char *const st[] = { "off", "waiting", "ready", "sending" };
	uint32_t hz = wspr_hz();
	snprintf(mhz, sizeof(mhz), "%lu.%06lu", (unsigned long)(hz / 1000000u), (unsigned long)(hz % 1000000u));
	// WS.msg and WS.why are this firmware's own words and a validated callsign and locator: nothing to escape
	int n = snprintf(buf, max,
			 "{\"every\":%u,\"audio\":%u,\"power\":%d,\"drift\":%d,\"loc_set\":\"%s\",\"loc\":\"%s\",\"loc_gps\":%s,"
			 "\"mhz\":\"%s\",\"dial_mhz\":\"%lu.%03lu\",\"state\":\"%s\",\"once\":%s,\"next_s\":%lu,\"symbol\":%u,"
			 "\"sent\":%lu,\"msg\":\"%s\",\"why\":\"%s\",\"pmin\":%d,\"pmax\":%d,\"dbm\":%d,\"call_ok\":%s}",
			 (unsigned)W.every_min, (unsigned)W.audio_hz, (int)W.power_dbm, (int)W.drift_hz, W.loc, has ? loc : "",
			 gps ? "true" : "false", mhz, (unsigned long)(WSPR_DIAL_HZ / 1000000u),
			 (unsigned long)(WSPR_DIAL_HZ % 1000000u / 1000u), st[WS.state <= WSPR_ST_SENDING ? WS.state : 0],
			 WS.once ? "true" : "false", (unsigned long)(WS.next_in_ms / 1000u), (unsigned)R.wspr_sym,
			 (unsigned long)WS.sent, WS.msg, WS.why, (int)hw_rf_min_dbm(), (int)hw_rf_max_dbm(),
			 wspr_dbm(W.power_dbm), wspr_call_ok(S.call) ? "true" : "false");
	return n > 0 && (size_t)n < max ? (size_t)n : 0;
}

// ---- The beacon's screen: what both boards' lists show --------------------------------------------------------------
const char *const wspr_every_names[WSPR_EVERY_N] = { "Off", "Every 4 min", "Every 10 min", "Every 20 min", "Every 60 min" };

void wspr_row(int i, char *label, size_t ln, char *value, size_t vn)
{
	static const char *const names[WSPR_ROW_N] = { "Beacon", "Send one", "Status", "Audio", "Power", "Drift fix", "Locator",
							"Sent" };
	char loc[7];
	bool gps;
	snprintf(label, ln, "%s", names[i]);
	value[0] = 0;
	switch (i) {
	case WSPR_ROW_BEACON:
		for (int k = 0; k < WSPR_EVERY_N; k++)
			if (wspr_every[k] == W.every_min)
				snprintf(value, vn, "%s", k ? wspr_every_names[k] + 6 : "off");	// "4 min"
		break;
	case WSPR_ROW_ONCE:
		if (WS.state == WSPR_ST_SENDING || WS.state == WSPR_ST_READY) {
			snprintf(label, ln, "Stop");
		} else if (WS.once) {
			snprintf(value, vn, "asked");
		}
		break;
	case WSPR_ROW_STATUS:
		if (WS.state == WSPR_ST_SENDING)
			snprintf(value, vn, "sending %u/%u", (unsigned)R.wspr_sym, (unsigned)WSPR_SYMBOLS);
		else if (WS.state == WSPR_ST_OFF)
			snprintf(value, vn, "off");
		else if (WS.next_in_ms == 0 && WS.why[0])
			snprintf(value, vn, "can't yet");
		else
			snprintf(value, vn, "in %lu:%02lu", (unsigned long)(WS.next_in_ms / 60000u),
				 (unsigned long)(WS.next_in_ms / 1000u % 60u));
		break;
	case WSPR_ROW_AUDIO: snprintf(value, vn, "%u Hz", (unsigned)W.audio_hz); break;
	case WSPR_ROW_POWER: snprintf(value, vn, "%d dBm", (int)W.power_dbm); break;
	case WSPR_ROW_DRIFT: snprintf(value, vn, "%+d Hz", (int)W.drift_hz); break;
	case WSPR_ROW_LOC:
		if (wspr_loc_now(loc, &gps))
			snprintf(value, vn, "%s%s", loc, gps ? " GPS" : "");
		else
			snprintf(value, vn, "none");
		break;
	default: snprintf(value, vn, "%lu", (unsigned long)WS.sent); break;
	}
}

void wspr_ui_pick(int sel, void *ctx)
{
	(void)ctx;
	if (sel >= 0 && sel < WSPR_EVERY_N) {
		W.every_min = wspr_every[sel];
		wspr_save();
	}
}

void wspr_ui_num(int32_t v, void *ctx)
{
	char val[16], why_not[48];
	snprintf(val, sizeof(val), "%ld", (long)v);
	if (wspr_set((const char *)ctx, val, why_not, sizeof(why_not)))
		wspr_save();
}

void wspr_ui_text(const char *s, void *ctx)
{
	char why_not[48];
	if (wspr_set((const char *)ctx, s, why_not, sizeof(why_not)))
		wspr_save();
}
