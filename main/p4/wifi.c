// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "wifi.h"
#include "p4app.h"
#include "../web.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#endif

#define LOOK_MS		12000u		// a look at what is around has to end in this
#define JOIN_MS		25000u		// ... and joining one
#define SHOWN_MS	15000u		// how often it looks again: while its page is up,
#define SOON_MS		20000u		// the first few times,
#define LATER_MS	120000u		// and then
#define REST_MS		300000u		// with the screen off and nothing using it, it goes off after this
#define CLOCK_MS	21600000u	// the time is asked for again after six hours,
#define CLOCK_NO_MS	60000u		// ... or, when nobody gave it, after a minute, then two, four and eight

typedef struct {
	char ssid[33], pw[65];
	uint8_t hides;			// it wasn't among those around when it was joined: it doesn't tell its name
	uint32_t used;			// the higher, the later it was last on it
} kept_t;
_Static_assert(offsetof(kept_t, used) == 100, "as it was kept before there was the byte in front of it");
static struct {
	uint16_t version;
	uint8_t mode;			// NET_OFF or NET_WIFI: a hotspot doesn't come back by itself
	uint8_t by_itself;
	kept_t k[NET_KEEP];
} cfg;
static bool loaded;
static char pw[9];			// the hotspot's

// ---- What the screens and the task share, under app_lock ------------------------------------------------------------
static net_view_t V;
static net_seen_t seen[24];
static int nseen;
static struct { char ssid[33], pw[65]; bool typed; } ask;	// a network to join
static volatile bool ask_join, ask_leave, ask_look;
static volatile uint8_t want;		// NET_*
static volatile bool retry;		// it was chosen again, after it had failed
static volatile bool shown;		// the page is up
static volatile uint32_t used_ms;	// when something last used it
static volatile bool save;		// cfg has changed: written by the loop

// ---- ... and the task's own -----------------------------------------------------------------------------------------
static uint8_t running;			// NET_*: what is going on the chip
static bool failed, away;		// it couldn't be started; told to leave, so not back by itself
static uint32_t t0, next_look, clock_at;
static uint8_t looks, tries;
static bool bad[NET_KEEP];		// its password wasn't taken: not tried again by itself
static struct { char ssid[33], pw[65]; bool typed; } on;	// the one it is on, or joins

static void load(void)
{
	if (loaded)
		return;
	loaded = true;
	if (!hw_kv_get("wifinets", &cfg, sizeof(cfg)) || cfg.version != 1) {
		memset(&cfg, 0, sizeof(cfg));
		cfg.version = 1;
		cfg.by_itself = 1;
	}
	for (int i = 0; i < NET_KEEP; i++) {
		cfg.k[i].ssid[sizeof(cfg.k[i].ssid) - 1] = 0;
		cfg.k[i].pw[sizeof(cfg.k[i].pw) - 1] = 0;
	}
	if (cfg.mode != NET_WIFI)
		cfg.mode = NET_OFF;
	bool ok = hw_kv_get("wifipw", pw, sizeof(pw)) && strlen(pw) == 8;
	for (int i = 0; ok && i < 8; i++)
		ok = pw[i] >= '0' && pw[i] <= '9';
	if (!ok) {			// eight figures, made up the first time and kept
		uint32_t r = hw_rand() ^ (hw_rand() << 11) ^ hw_ms();
		snprintf(pw, sizeof(pw), "%08lu", (unsigned long)(r % 100000000u));
		hw_kv_set("wifipw", pw, sizeof(pw));
	}
}

static int kept_find(const char *ssid)
{
	for (int i = 0; i < NET_KEEP; i++)
		if (cfg.k[i].ssid[0] && !strcmp(cfg.k[i].ssid, ssid))
			return i;
	return -1;
}

static void keep(const char *ssid, const char *p)	// (locked)
{
	int k = kept_find(ssid), old = 0;
	uint32_t last = 0;
	for (int i = 0; i < NET_KEEP; i++) {
		if (cfg.k[i].used > last)
			last = cfg.k[i].used;
		if (!cfg.k[old].ssid[0])
			continue;
		if (!cfg.k[i].ssid[0] || cfg.k[i].used < cfg.k[old].used)
			old = i;
	}
	if (k < 0)
		k = old;		// a free place, or the one it was on the longest ago
	snprintf(cfg.k[k].ssid, sizeof(cfg.k[k].ssid), "%s", ssid);
	snprintf(cfg.k[k].pw, sizeof(cfg.k[k].pw), "%s", p);
	cfg.k[k].hides = 1;
	for (int i = 0; i < nseen; i++)
		cfg.k[k].hides &= strcmp(seen[i].ssid, ssid) != 0;
	cfg.k[k].used = last + 1;
	bad[k] = false;
	save = true;
}

static void state(int s, const char *why)
{
	app_lock();
	V.state = (uint8_t)s;
	if (why)
		snprintf(V.why, sizeof(V.why), "%s", why);
	if (s != NS_ON) {
		V.ip[0] = 0;
		V.rssi = 0;
	}
	snprintf(V.ssid, sizeof(V.ssid), "%s", s == NS_JOINING || s == NS_ON ? on.ssid : "");
	app_unlock();
	ui_dirty_from_task();
}

// ---- A look at what is around ---------------------------------------------------------------------------------------
static void look(uint32_t now)
{
	hw_sta_look();
	t0 = now;
	looks = looks < 250 ? looks + 1 : looks;
	ask_look = false;
	app_lock();
	V.looking = true;
	app_unlock();
	ui_dirty_from_task();
}

// ... which has ended, or is going still. True: ended
static bool looked(uint32_t now)
{
	static wifi_net_t n[24];	// (the task's alone, and too much for its stack)
	const int k = hw_sta_nets(n, 24);
	if (k < 0 && now - t0 < LOOK_MS)
		return false;
	app_lock();
	V.looking = false;
	V.serial++;
	if (k >= 0) {
		nseen = 0;
		for (int i = 0; i < k; i++) {
			int j = 0;
			while (j < nseen && strcmp(seen[j].ssid, n[i].ssid))
				j++;
			if (j < nseen) {	// a house with two of them has one name
				if (n[i].rssi > seen[j].rssi)
					seen[j].rssi = n[i].rssi;
				if (n[i].auth > seen[j].auth && n[i].auth != WA_COMPANY)
					seen[j].auth = n[i].auth;
				continue;
			}
			snprintf(seen[nseen].ssid, sizeof(seen[nseen].ssid), "%s", n[i].ssid);
			seen[nseen].rssi = n[i].rssi;
			seen[nseen].auth = n[i].auth;
			nseen++;
		}
		for (int i = 1; i < nseen; i++)		// the strongest first
			for (int j = i; j > 0 && seen[j].rssi > seen[j - 1].rssi; j--) {
				const net_seen_t t = seen[j];
				seen[j] = seen[j - 1];
				seen[j - 1] = t;
			}
	}
	app_unlock();
	ui_dirty_from_task();
	return true;
}

static void join(uint32_t now)
{
	hw_sta_join(on.ssid, on.pw);
	t0 = now;
	state(NS_JOINING, on.typed ? "" : NULL);
}

// The strongest of those it knows; and when there is none, one that doesn't tell its name: whether that is here only joining it says,
// so they take turns, with one try each
static bool pick(void)
{
	static uint8_t turn;
	int k = -1;
	tries = 0;
	app_lock();
	for (int i = 0; i < nseen && k < 0; i++) {
		k = kept_find(seen[i].ssid);
		k = k >= 0 && bad[k] ? -1 : k;
	}
	for (int i = 0; i < NET_KEEP && k < 0; i++) {
		turn = (uint8_t)((turn + 1) % NET_KEEP);
		if (cfg.k[turn].ssid[0] && cfg.k[turn].hides && !bad[turn]) {
			k = turn;
			tries = 2;
		}
	}
	if (k >= 0) {
		snprintf(on.ssid, sizeof(on.ssid), "%s", cfg.k[k].ssid);
		snprintf(on.pw, sizeof(on.pw), "%s", cfg.k[k].pw);
		on.typed = false;
	}
	app_unlock();
	return k >= 0;
}

// ---- The time, from one of the internet's clocks: for when the GPS can't see the sky -----------------------------------
// On a network with nothing behind it, a phone's out of its coverage, most of a minute goes by before nobody has answered.
// So a task of its own waits for that: the one here has the network to look after, and what is asked of it on its page
enum { CK_IDLE, CK_ASKED, CK_GOT, CK_NONE };
static volatile uint8_t clock_is;
static uint8_t clock_tries;
static uint64_t clock_ms;		// what it said last, ...
static uint32_t clock_then;		// ... and hw_ms() then,
static uint32_t clock_took;		// ... and how long its answer took to come, ms
static volatile bool clock_has, clock_now;	// it has said something since the start; it is wanted now, whatever the GPS has
static void clock_get(void)
{
	uint64_t ms;
	uint32_t took = 0;
	const bool ok = hw_net_time(&ms, &took);
	if (ok) {
		app_lock();
		clock_ms = ms;
		clock_then = hw_ms();
		clock_took = took;
		clock_has = true;
		app_unlock();
		app_time_from_phone(ms);
	}
	clock_is = ok ? CK_GOT : CK_NONE;
}
#ifdef ESP_PLATFORM
static TaskHandle_t clock_h;
static void clock_task(void *arg)
{
	(void)arg;
	for (;;) {
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
		clock_get();
	}
}
#endif
static void clock_due(uint32_t now)
{
	if (clock_is == CK_GOT || clock_is == CK_NONE) {
		clock_at = now + (clock_is == CK_GOT ? CLOCK_MS : CLOCK_NO_MS << clock_tries);
		clock_tries = clock_is == CK_GOT ? 0 : clock_tries < 3 ? clock_tries + 1 : 3;
		clock_is = CK_IDLE;
	}
	if (clock_is == CK_ASKED || (!clock_now && ms_ahead(now, clock_at)))
		return;
	if (G.present && G.fix && !clock_now) {	// (it has it, and better)
		clock_at = now + CLOCK_NO_MS;
		return;
	}
	clock_now = false;
	clock_is = CK_ASKED;
#ifdef ESP_PLATFORM
	if (!clock_h && xTaskCreatePinnedToCoreWithCaps(clock_task, "clock", 6144, NULL, 3, &clock_h, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
		clock_h = NULL;
		clock_is = CK_NONE;
		return;
	}
	xTaskNotifyGive(clock_h);
#else
	clock_get();
#endif
}

static void nothing(uint32_t now, const char *why)
{
	next_look = now + (shown ? SHOWN_MS : looks < 6 ? SOON_MS : LATER_MS);
	state(NS_NONE, why);
}

static void not_joined(int how, uint32_t now)
{
	char b[72], name[34];
	d_from_utf8(name, 26, (const uint8_t *)on.ssid, (int)strlen(on.ssid));
	hw_sta_leave();
	if (how == WS_WRONG) {
		snprintf(b, sizeof(b), "%s didn't take that password", name);
		app_lock();
		const int k = kept_find(on.ssid);
		if (k >= 0)
			bad[k] = true;
		app_unlock();
	} else {
		snprintf(b, sizeof(b), "%s %s", name, how == WS_GONE ? "is out of reach" : how == WS_NO_ADDRESS ? "gave no address" : "didn't let it in");
	}
	nothing(now, b);
}

// ---- On a network that is there already ------------------------------------------------------------------------------
static void station(uint32_t now)
{
	hw_sta_t s;
	hw_sta_state(&s);
	if (ask_join) {
		app_lock();
		memcpy(&on, &ask, sizeof(on));
		memset(ask.pw, 0, sizeof(ask.pw));
		ask_join = false;
		app_unlock();
		away = false;
		tries = 0;
		if (V.looking)
			(void)looked(now + LOOK_MS);
		hw_sta_leave();
		join(now);
		return;
	}
	if (ask_leave) {
		ask_leave = false;
		away = true;
		hw_sta_leave();
		nothing(now, "");
		return;
	}
	switch (V.state) {
	case NS_LOOKING:
		if (!looked(now))
			return;
		if (cfg.by_itself && !away && pick()) {
			join(now);
		} else {
			nothing(now, NULL);
		}
		return;
	case NS_JOINING:
		if (s.state == WS_ON) {
			app_lock();
			keep(on.ssid, on.pw);
			V.why[0] = 0;
			app_unlock();
			looks = tries = 0;
			clock_at = now;
			clock_tries = 0;
			used_ms = now;
			state(NS_ON, "");
		} else if (s.state == WS_JOINING && now - t0 < JOIN_MS) {
			return;
		} else if (s.state != WS_WRONG && tries < 2) {
			tries++;	// (the first try often fails with nothing wrong)
			join(now);
		} else {
			not_joined(s.state == WS_JOINING ? WS_REFUSED : s.state, now);
		}
		return;
	case NS_ON:
		if (s.state != WS_ON) {		// lost: the same again, and then whatever there is
			tries = 0;
			join(now);
			return;
		}
		if (V.looking) {
			(void)looked(now);
		} else if (ask_look) {
			look(now);
		}
		if (V.rssi != s.rssi || strcmp(V.ip, s.ip)) {
			app_lock();
			V.rssi = s.rssi;
			snprintf(V.ip, sizeof(V.ip), "%s", s.ip);
			app_unlock();
			if (shown)
				ui_dirty_from_task();
		}
		clock_due(now);
		return;
	default:
		if (V.looking) {
			if (!looked(now))
				return;
			if (cfg.by_itself && !away && pick()) {
				join(now);
			} else {
				next_look = now + (shown ? SHOWN_MS : looks < 6 ? SOON_MS : LATER_MS);
			}
		} else if (ask_look || (shown && next_look - now > SHOWN_MS) || !ms_ahead(now, next_look)) {
			look(now);
		}
	}
}

// ---- Off, on a network, or a hotspot ---------------------------------------------------------------------------------
// Makes what is what was asked for: called over and over by the task (on a computer, by the loop)
static void work(void)
{
	const uint32_t now = hw_ms();
	const bool rests = want == NET_WIFI && ui_asleep() && now - used_ms > REST_MS && !shown;
	const int w = rests ? NET_OFF : want;
	if (retry) {
		retry = false;
		failed = false;
	}
	if (running != NET_OFF && running != w) {
		state(NS_STOPPING, NULL);
		if (running == NET_HOTSPOT)
			web_stop();
		else
			hw_sta_stop();
		hw_c6_stop();		// (not while the Kestrel's Bluetooth is in it)
		running = NET_OFF;
		app_lock();
		V.looking = false;
		app_unlock();
		state(NS_OFF, "");
		return;
	}
	if (running == NET_OFF && w != NET_OFF && !failed) {
		if (V.state != NS_STARTING) {	// (one turn to show it)
			state(NS_STARTING, "");
			return;
		}
		char why[64] = "";
		const bool ok = hw_c6_start(why, sizeof(why)) && (w == NET_HOTSPOT ? web_start(pw) : hw_sta_start());
		if (!ok) {
			hw_c6_stop();
			failed = true;
			state(NS_FAILED, why[0] ? why : "The Wi-Fi didn't start");
			return;
		}
		running = (uint8_t)w;
		if (w == NET_HOTSPOT) {
			snprintf(on.ssid, sizeof(on.ssid), "%s", web_ssid());
			state(NS_ON, "");
		} else {
			looks = tries = 0;
			away = false;
			used_ms = now;
			memset(bad, 0, sizeof(bad));
			state(NS_LOOKING, "");
			look(now);
		}
		return;
	}
	if (running == NET_OFF && w == NET_OFF && V.state != NS_OFF)
		state(NS_OFF, "");
	if (running == NET_WIFI)
		station(now);
}

#ifdef ESP_PLATFORM
static void net_task(void *arg)
{
	(void)arg;
	for (;;) {
		work();
		vTaskDelay(pdMS_TO_TICKS(100));
	}
}
#endif

// ---- For the screens -------------------------------------------------------------------------------------------------
void net_view(net_view_t *v)
{
	app_lock();
	*v = V;
	v->mode = want;
	app_unlock();
}

bool net_up(void) { return want == NET_WIFI && V.state == NS_ON; }
void net_clock_ask(void) { clock_now = net_up(); }
bool net_clock(uint64_t *unix_ms, uint32_t *at)
{
	app_lock();
	*unix_ms = clock_ms;
	*at = clock_then;
	app_unlock();
	return clock_has;
}
uint32_t net_clock_took(void)
{
	app_lock();
	const uint32_t took = clock_took;
	app_unlock();
	return took;
}
void net_use(void) { used_ms = hw_ms(); }
const char *net_hotspot_pw(void) { load(); return pw; }
bool net_by_itself(void) { load(); return cfg.by_itself; }

void net_set_by_itself(bool y)
{
	load();
	cfg.by_itself = y;
	save = true;
}

void net_mode(int mode)
{
	load();
#ifdef ESP_PLATFORM
	static TaskHandle_t t;
	if (mode != NET_OFF && !t && xTaskCreatePinnedToCore(net_task, "net", 8192, NULL, 4, &t, 0) != pdPASS)
		t = NULL;
#endif
	want = (uint8_t)mode;
	retry = true;
	used_ms = hw_ms();
	if (mode != NET_HOTSPOT && cfg.mode != mode) {
		cfg.mode = (uint8_t)mode;
		save = true;
	}
	ui_dirty();
}

void net_boot(void)
{
	load();
	if (cfg.mode == NET_WIFI && cfg.by_itself)
		net_mode(NET_WIFI);
}

void net_look(void) { ask_look = true; }
void net_leave(void) { ask_leave = true; }

void net_join(const char *ssid, const char *p)
{
	load();
	app_lock();
	const int k = kept_find(ssid);
	snprintf(ask.ssid, sizeof(ask.ssid), "%s", ssid);
	snprintf(ask.pw, sizeof(ask.pw), "%s", p ? p : k >= 0 ? cfg.k[k].pw : "");
	ask.typed = p != NULL;
	ask_leave = false;
	ask_join = true;
	app_unlock();
}

void net_forget(const char *ssid)
{
	load();
	app_lock();
	const int k = kept_find(ssid);
	if (k >= 0) {
		memset(&cfg.k[k], 0, sizeof(cfg.k[k]));
		save = true;
	}
	const bool now_on = !strcmp(V.ssid, ssid);
	V.serial++;
	app_unlock();
	if (now_on)
		net_leave();
}

int net_list(net_seen_t *n, int max)
{
	int c = 0;
	load();
	app_lock();
	for (int i = 0; i < nseen && c < max; i++) {
		n[c] = seen[i];
		n[c++].kept = kept_find(seen[i].ssid) >= 0;
	}
	for (int i = 0; i < NET_KEEP && c < max; i++) {
		int j = 0;
		while (j < nseen && strcmp(seen[j].ssid, cfg.k[i].ssid))
			j++;
		if (!cfg.k[i].ssid[0] || j < nseen)
			continue;
		memset(&n[c], 0, sizeof(n[c]));
		snprintf(n[c].ssid, sizeof(n[c].ssid), "%s", cfg.k[i].ssid);
		n[c].auth = cfg.k[i].pw[0] ? WA_WPA2 : WA_OPEN;
		n[c++].kept = true;
	}
	app_unlock();
	return c;
}

// The hotspot's time: ten minutes without being asked for anything, or three with the battery saver at work
uint32_t net_hotspot_left(void)
{
	const uint32_t less = saver_on() ? (WEB_MIN - 3) * 60u : 0, l = web_left_s();
	return l > less ? l - less : 0;
}
void net_hotspot(bool y) { net_mode(y ? NET_HOTSPOT : cfg.mode); }	// (back to what it was before)
void net_page_left(void)
{
	if (want == NET_HOTSPOT && V.state == NS_FAILED)
		net_hotspot(false);
}

void net_poll(void)
{
	static uint8_t was;
#ifndef ESP_PLATFORM
	if (loaded)
		work();
#endif
	if (save) {
		save = false;
		static typeof(cfg) b;	// (a copy: the write takes a while, and the task isn't held up for it)
		app_lock();
		b = cfg;
		app_unlock();
		hw_kv_set("wifinets", &b, sizeof(b));
	}
	if (want == NET_HOTSPOT && V.state == NS_ON && web_on() && net_hotspot_left() == 0) {
		net_hotspot(false);
		ui_toast(cfg.mode == NET_WIFI ? "Hotspot off: nothing used it for a while" : "Wi-Fi off: nothing used it for a while");
	}
	const uint8_t now = (uint8_t)(want << 4 | V.state);
	if (now != was) {
		was = now;
		ui_dirty();		// (the bar at the top shows it)
	}
}

// ---- The page --------------------------------------------------------------------------------------------------------
static scr_t wf;
enum { W_MODE = 1, W_NOW = 5, W_NET, W_OTHER, W_SELF, W_AGAIN, W_LOOK };
static net_seen_t list[24 + NET_KEEP];
static int nlist;
static char typing[33];			// the network whose password is being typed,
static char typed[65];			// ... and what was typed last, to put right when it wasn't taken

static int bars(int rssi) { return !rssi ? IC_WIFI1 : rssi >= -60 ? IC_WIFI : rssi >= -72 ? IC_WIFI2 : IC_WIFI1; }
static const char *strength(int rssi) { return rssi >= -60 ? "strong" : rssi >= -72 ? "fair" : "weak"; }

static const char *what_it_is(const net_seen_t *n)
{
	return n->kept ? n->rssi ? "Kept here" : "Kept here. Out of reach" : n->auth == WA_OPEN ? "No password: open to anyone" : n->auth == WA_OPEN_SAFE ?
	       "No password, but private" : n->auth == WA_OLD ? "Its protection is too old to be safe" : n->auth == WA_COMPANY ?
	       "Wants a user name: not on the P4" : "With a password";
}

static void do_join(const char *s, void *c)
{
	(void)c;
	if (strlen(s) < 8) {
		ui_toast("A Wi-Fi password has eight letters or more");
		return;
	}
	snprintf(typed, sizeof(typed), "%s", s);
	net_join(typing, s);
}

static void ask_password(const char *ssid)
{
	static char title[48];
	char name[34];
	if (strcmp(typing, ssid))
		typed[0] = 0;
	snprintf(typing, sizeof(typing), "%s", ssid);
	d_from_utf8(name, 26, (const uint8_t *)ssid, (int)strlen(ssid));
	snprintf(title, sizeof(title), "Password of %s", name);
	ui_edit_text(title, "As it is on the router", typed, 64, ED_PLAIN, "Join", do_join, NULL);
}

static void join_open(void *c) { (void)c; net_join(typing, ""); }

static void begin(const net_seen_t *n)	// to join one that isn't kept
{
	if (n->auth == WA_OLD || n->auth == WA_COMPANY) {
		ui_tell(n->auth == WA_OLD ? "Too old to be safe" : "Not on the P4", n->auth == WA_OLD ? "This network is protected the way they were before 2006 "
			"(WEP, or the first WPA), which anybody near can break in minutes. If it is yours, set its router to WPA2 or WPA3." :
			"This network wants a user name of its own for everybody on it, as a company's or a school's does. The P4 can't join one of those.");
		return;
	}
	if (n->auth == WA_OPEN) {
		snprintf(typing, sizeof(typing), "%s", n->ssid);
		ui_confirm("This network has no password. Anybody near can see which sites are looked at on it, and all of a page that isn't https.",
			   "Join it", false, join_open, NULL);
		return;
	}
	if (n->auth == WA_OPEN_SAFE) {
		net_join(n->ssid, "");
		return;
	}
	ask_password(n->ssid);
}

static char chosen[33];
static uint8_t chosen_auth;
static void do_kept(int i, void *c)
{
	(void)c;
	if (i == 0)
		net_join(chosen, NULL);
	else if (i == 1)
		ask_password(chosen);
	else
		net_forget(chosen);
}
static void do_now(int i, void *c)
{
	(void)c;
	if (i == 0)
		net_leave();
	else
		net_forget(chosen);
}

static void other_named(const char *s, void *c)
{
	(void)c;
	char n[33];
	snprintf(n, sizeof(n), "%.32s", s);
	if (n[0])
		ask_password(n);
}

static void station_draw(const net_view_t *v)
{
	char name[34], b[80];
	d_from_utf8(name, sizeof(name), (const uint8_t *)v->ssid, (int)strlen(v->ssid));
	ui_card();
	if (v->state == NS_ON) {
		snprintf(b, sizeof(b), "On it. The signal is %s", strength(v->rssi ? v->rssi : -60));
		ui_row(W_NOW, 0, &(row_t){ .icon = (uint8_t)bars(v->rssi ? v->rssi : -60), .label = name, .sub = b, .value = v->ip, .flags = R_NEXT | R_STRONG });
	} else {
		snprintf(b, sizeof(b), "Joining %s", name);
		ui_row(0, 0, &(row_t){ .icon = IC_WIFI, .color = th.dim, .label = v->state == NS_JOINING ? b : v->state == NS_NONE ? "Not on a network" :
				       v->state == NS_STARTING ? "Starting the Wi-Fi" : "Looking for networks", .sub = v->why[0] ? v->why : v->state == NS_NONE ?
				       net_by_itself() ? "None that it knows is near" : "Choose one" : NULL,
				       .flags = (uint16_t)(R_STILL | (v->why[0] ? R_WARN : 0)) });
	}
	ui_card_end();
	static uint32_t serial = 0xFFFFFFFFu;
	if (serial != v->serial || ui_piece() != 1) {
		serial = v->serial;
		nlist = net_list(list, (int)(sizeof(list) / sizeof(list[0])));
	}
	ui_head(v->looking ? "Networks. Looking" : "Networks");
	ui_card();
	int shown_n = 0;
	for (int i = 0; i < nlist; i++) {
		const net_seen_t *n = &list[i];
		if (v->state == NS_ON && !strcmp(n->ssid, v->ssid))
			continue;
		d_from_utf8(name, sizeof(name), (const uint8_t *)n->ssid, (int)strlen(n->ssid));
		const bool no = !n->kept && (n->auth == WA_OLD || n->auth == WA_COMPANY);
		ui_row(W_NET, i, &(row_t){ .icon = (uint8_t)bars(n->rssi), .label = name, .sub = what_it_is(n),
					   .color = no || !n->rssi ? th.dim : 0, .flags = R_NEXT });
		shown_n++;
	}
	if (!shown_n)
		ui_row(0, 0, &(row_t){ .label = v->looking || v->state < NS_ON ? "Looking" : "None found", .flags = R_STILL, .color = th.dim });
	ui_row(W_OTHER, 0, &(row_t){ .icon = IC_PLUS, .label = "One that hides its name", .flags = R_NEXT });
	ui_card_end();
	ui_space(14);
	ui_row(W_SELF, 0, &(row_t){ .icon = IC_REFRESH, .label = "Join by itself", .sub = "The networks kept here, whenever it finds one",
				    .flags = (uint16_t)(R_SWITCH | (net_by_itself() ? R_ON : 0)) });
	ui_note("For the web browser, and for the time when the GPS can't see the sky. The Wi-Fi chip is 2.4 GHz only: a network that is only on "
		"5 GHz isn't seen. With the screen off and nothing using it, it goes off after five minutes, and on again with the screen.");
}

static void wf_draw(scr_t *s)
{
	(void)s;
	static const char *const names[3] = { "Off", "Wi-Fi", "Hotspot" };
	net_view_t v;
	net_view(&v);
	ui_space(4);
	ui_buttons(W_MODE, names, NULL, 3, v.mode);
	if (v.state == NS_FAILED && v.mode != NET_OFF) {
		phone_failed(v.why, W_AGAIN);
	} else if (v.mode == NET_WIFI) {
		station_draw(&v);
	} else if (v.mode == NET_HOTSPOT) {
		phone_hotspot(&v);
	} else {
		ui_space(6);
		ui_note("Wi-Fi: the P4 joins a network that is there already, at home or your phone's, for the web browser.");
		ui_note("Hotspot: the P4 makes a network of its own, which your phone joins for the phone app: files, messages, CW and the WSPR beacon.");
		ui_note("One at a time. Off takes no power.");
	}
}

static void wf_tap(scr_t *s, int id, int arg)
{
	(void)s;
	net_view_t v;
	net_view(&v);
	switch (id) {
	case W_MODE:
	case W_MODE + 1:
	case W_MODE + 2:
		net_mode(id - W_MODE);
		break;
	case W_AGAIN: net_mode(v.mode); break;
	case W_NOW: {
		static char title[34], note[96];
		snprintf(chosen, sizeof(chosen), "%s", v.ssid);
		d_from_utf8(title, sizeof(title), (const uint8_t *)v.ssid, (int)strlen(v.ssid));
		snprintf(note, sizeof(note), "The P4's address on it is %s. It hears it at %d dBm.", v.ip, v.rssi);
		const mitem_t it[2] = { { IC_CLOSE, "Leave it", "And don't go back to it by itself for now", 0 },
					{ IC_TRASH, "Forget it", "Its password too", MI_WARN } };
		ui_menu(title, note, it, 2, do_now, NULL);
		break;
	}
	case W_NET: {
		if (arg < 0 || arg >= nlist)
			break;
		const net_seen_t *n = &list[arg];
		if (!n->kept) {
			begin(n);
			break;
		}
		static char title[34];
		snprintf(chosen, sizeof(chosen), "%s", n->ssid);
		chosen_auth = n->auth;
		d_from_utf8(title, sizeof(title), (const uint8_t *)n->ssid, (int)strlen(n->ssid));
		const mitem_t it[3] = { { IC_WIFI, "Join it", NULL, n->rssi ? 0 : MI_OFF }, { IC_LOCK, "Type its password again", NULL, n->auth == WA_OPEN ? MI_OFF : 0 },
					{ IC_TRASH, "Forget it", "Its password too", MI_WARN } };
		ui_menu(title, NULL, it, 3, do_kept, NULL);
		break;
	}
	case W_OTHER: ui_edit_text("The network's name", "Exactly as it is on the router", "", 32, ED_PLAIN, "Next", other_named, NULL); break;
	case W_SELF: net_set_by_itself(!net_by_itself()); break;
	default: break;
	}
	ui_dirty();
}

static void wf_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	shown = ui_shown(&wf) && !ui_asleep();
	if (hw_ms() - t > 1000u) {
		t = hw_ms();
		ui_dirty();
	}
}

static void wf_close(scr_t *s)
{
	(void)s;
	shown = false;
	net_page_left();
}

void scr_wifi_open(void)
{
	load();
	wf = (scr_t){ .title = "Wi-Fi", .draw = wf_draw, .tap = wf_tap, .tick = wf_tick, .close = wf_close };
	ui_push(&wf);
}

// The state of it in a line, for a row that opens the page
void net_line(char *b, size_t n)
{
	net_view_t v;
	char name[34];
	net_view(&v);
	d_from_utf8(name, sizeof(name), (const uint8_t *)v.ssid, (int)strlen(v.ssid));
	if (v.mode == NET_OFF)
		snprintf(b, n, "Off");
	else if (v.state == NS_FAILED)
		snprintf(b, n, "%s", v.why);
	else if (v.state == NS_ON)
		snprintf(b, n, v.mode == NET_WIFI ? "On %s" : "Hotspot %s", name);
	else if (v.state == NS_JOINING)
		snprintf(b, n, "Joining %s", name);
	else
		snprintf(b, n, v.state == NS_NONE ? "Not on a network" : v.mode == NET_WIFI ? "Looking for a network" : "Starting the hotspot");
}
