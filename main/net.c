// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "net.h"
#include "app.h"
#include "letters.h"
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

#define LOOK_MS		12000u		// a look at what is around has to end in this
#define JOIN_MS		25000u		// ... and joining one
#define SHOWN_MS	15000u		// how often it looks again: while its page is up,
#define SOON_MS		20000u		// the first few times,
#define LATER_MS	180000u		// and then
#define CLOCK_MS	21600000u	// the time is asked for again after six hours

typedef struct {
	char ssid[33], pw[65];
	uint32_t used;			// the higher, the later it was last on it
} kept_t;
static struct {
	uint16_t version;
	uint8_t on, spare;
	kept_t k[NET_KEEP];
} cfg;
static bool loaded;

// ---- What the screens and the task share, under app_lock ------------------------------------------------------------
static net_view_t V;
static EXT_BSS net_seen_t seen[24];
static int nseen;
static struct { char ssid[33], pw[65]; bool typed; } ask;	// a network to join
static volatile bool ask_join, ask_leave, ask_look;
static volatile bool lent, peeks;	// lent to the phone app; a look before that
static volatile bool retry;		// it was turned on again, after it had failed
static volatile bool shown;		// its page is up
static volatile bool save;		// cfg has changed: written by the loop
static volatile bool running;		// the chip is on

// ---- ... and the task's own -----------------------------------------------------------------------------------------
static bool failed;			// it couldn't be started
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
	}
	for (int i = 0; i < NET_KEEP; i++) {
		cfg.k[i].ssid[sizeof(cfg.k[i].ssid) - 1] = 0;
		cfg.k[i].pw[sizeof(cfg.k[i].pw) - 1] = 0;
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
	cfg.k[k].used = last + 1;
	bad[k] = false;
	save = true;
	V.serial++;			// (it is a kept one in the list now)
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
	static EXT_BSS wifi_net_t n[24];	// (the task's alone, and too much for its stack)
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

// The strongest of those it knows
static bool pick(void)
{
	bool found = false;
	app_lock();
	for (int i = 0; i < nseen && !found; i++) {
		const int k = kept_find(seen[i].ssid);
		if (k < 0 || bad[k])
			continue;
		snprintf(on.ssid, sizeof(on.ssid), "%s", cfg.k[k].ssid);
		snprintf(on.pw, sizeof(on.pw), "%s", cfg.k[k].pw);
		on.typed = false;
		found = true;
	}
	app_unlock();
	return found;
}

static uint32_t until_next(void) { return shown ? SHOWN_MS : looks < 6 ? SOON_MS : LATER_MS; }

static void nothing(uint32_t now, const char *why)
{
	next_look = now + until_next();
	state(NS_NONE, why);
}

static void not_joined(int how, uint32_t now)
{
	char b[64], name[26];
	text_show(name, sizeof(name), on.ssid);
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

// ---- With the chip on -------------------------------------------------------------------------------------------------
static void station(uint32_t now)
{
	hw_sta_t s;
	if (peeks) {
		peeks = !looked(now);
		return;
	}
	hw_sta_state(&s);
	if (ask_join) {
		app_lock();
		memcpy(&on, &ask, sizeof(on));
		memset(ask.pw, 0, sizeof(ask.pw));
		ask_join = false;
		app_unlock();
		tries = 0;
		if (V.looking)
			(void)looked(now + LOOK_MS);
		hw_sta_leave();
		join(now);
		return;
	}
	if (ask_leave) {		// the one it is on has been forgotten
		ask_leave = false;
		hw_sta_leave();
		nothing(now, "");
		return;
	}
	switch (V.state) {
	case NS_LOOKING:
		if (!looked(now))
			return;
		if (pick()) {
			tries = 0;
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
		if (V.looking)
			(void)looked(now);
		else if (ask_look)
			look(now);
		if (V.rssi != s.rssi || strcmp(V.ip, s.ip)) {
			app_lock();
			V.rssi = s.rssi;
			snprintf(V.ip, sizeof(V.ip), "%s", s.ip);
			app_unlock();
			if (shown)
				ui_dirty_from_task();
		}
		if ((int32_t)(now - clock_at) >= 0) {	// the time, for when the GPS can't see the sky
			uint64_t ms;
			clock_at = now + (hw_net_time(&ms) && (app_time_from_phone(ms), true) ? CLOCK_MS : 60000u);
		}
		return;
	default:
		if (V.looking) {
			if (!looked(now))
				return;
			if (pick()) {
				tries = 0;
				join(now);
			} else {
				next_look = now + until_next();
			}
		} else if (ask_look || (shown && next_look - now > SHOWN_MS) || (int32_t)(now - next_look) >= 0) {
			look(now);
		}
	}
}

// Makes what is what was asked for: called over and over by the task (on a computer, by the loop)
static void work(void)
{
	const uint32_t now = hw_ms();
	app_lock();			// (so that it isn't started here while it is being lent there)
	const bool w = (cfg.on && !lent) || peeks, stops = running && !w;
	if (retry) {
		retry = false;
		failed = false;
	}
	const bool starts = !running && w && !failed && V.state == NS_STARTING;
	if (starts)
		running = true;
	app_unlock();
	if (stops) {
		hw_sta_stop();
		app_lock();
		V.looking = false;
		app_unlock();
		state(NS_OFF, "");
		running = false;	// (the last of it: from here on the chip is the phone app's)
	} else if (starts) {
		if (!hw_sta_start()) {
			failed = true;
			peeks = false;
			state(NS_FAILED, "The Wi-Fi didn't start");
			running = false;
			return;
		}
		looks = tries = 0;
		memset(bad, 0, sizeof(bad));
		state(NS_LOOKING, "");
		look(now);
	} else if (running) {
		station(now);
	} else if (w && !failed) {
		state(NS_STARTING, "");	// (one turn to show it)
	} else if (!w && V.state != NS_OFF) {
		state(NS_OFF, "");
	}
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

static bool begin(void)			// the first time that it is turned on. False: there is no memory for it
{
	retry = true;
#ifdef ESP_PLATFORM
	static TaskHandle_t t;
	if (!t && xTaskCreatePinnedToCore(net_task, "net", 6144, NULL, 4, &t, 0) != pdPASS)
		t = NULL;
	return t != NULL;
#else
	return true;
#endif
}

// ---- For the screens -------------------------------------------------------------------------------------------------
void net_view(net_view_t *v)
{
	load();
	app_lock();
	*v = V;
	v->on = cfg.on;
	app_unlock();
}

bool net_up(void) { return cfg.on && !lent && V.state == NS_ON; }

void net_line(char *b, size_t n)
{
	net_view_t v;
	char name[22];
	net_view(&v);
	text_show(name, sizeof(name), v.ssid);
	switch (v.on ? v.state : NS_OFF) {
	case NS_OFF: snprintf(b, n, "%s", v.on ? "Lent to the phone app" : "Off"); break;
	case NS_STARTING: snprintf(b, n, "Starting"); break;
	case NS_LOOKING: snprintf(b, n, "Looking for one"); break;
	case NS_JOINING: snprintf(b, n, "To %s", name); break;
	case NS_ON: snprintf(b, n, "On %s", name); break;
	case NS_FAILED: snprintf(b, n, "It didn't start"); break;
	default: snprintf(b, n, "None it knows is near"); break;
	}
}

void net_set(bool y)
{
	load();
	if (cfg.on != y) {
		cfg.on = y;
		save = true;
	}
	if (y)
		(void)begin();
	ui_dirty_from_task();
}

void net_boot(void)
{
	load();
	if (cfg.on)
		(void)begin();
}

void net_shown(bool y) { shown = y; }
void net_look(void) { ask_look = true; }

bool net_pw_ok(const char *p)
{
	const size_t n = strlen(p);
	return n >= 8 && n <= 63;
}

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
	net_set(true);
}

void net_keep(const char *ssid, const char *p)
{
	load();
	app_lock();
	keep(ssid, p);
	app_unlock();
	ask_look = true;
	net_set(true);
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
	if (!strcmp(V.ssid, ssid))
		ask_leave = true;
	V.serial++;
	app_unlock();
	ui_dirty_from_task();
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

void net_lend(bool y)
{
	app_lock();
	lent = y;
	if (!y)
		retry = true;
	app_unlock();
}
bool net_let_go(void) { return !running && !peeks; }
void net_peek(void)
{
	load();
	if (!nseen && !running)
		peeks = begin();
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
	if (V.state != was) {
		was = V.state;
		ui_dirty_from_task();
	}
}
