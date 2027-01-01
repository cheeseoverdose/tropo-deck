// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The relay's own settings, and its link: see relay.h. Nothing here knows the chip, so it runs in the host tests too (host/relay_host.c)
#include "relay.h"
#include "tb_settings.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RELAY_VERSION 1
relay_cfg_t P;

void relay_load(void)
{
	relay_cfg_t p;
	memset(&P, 0, sizeof(P));
	P.version = RELAY_VERSION;
	P.passes = true;
	P.ap = true;
	if (hw_kv_get("relay", &p, sizeof(p)) && p.version == RELAY_VERSION)
		P = p;
	P.ap_pw[RELAY_AP_PW] = 0;
	if (strlen(P.ap_pw) < RELAY_AP_PW_MIN) {
		snprintf(P.ap_pw, sizeof(P.ap_pw), "%08lu", (unsigned long)(hw_rand() % 100000000u));
		relay_save();
	}
}

void relay_save(void)
{
	app_lock();
	const relay_cfg_t p = P;	// (a copy: the write takes a while)
	app_unlock();
	hw_kv_set("relay", &p, sizeof(p));
}

// ---- The link -------------------------------------------------------------------------------------------------------------------------
static EXT_BSS tl_relay_t RL;
static tl_relayed_t last;		// (under the app's lock, which the radio task holds where the link tells of one)
static volatile uint32_t lit;

static void told(void *ctx, const tl_relayed_t *r)
{
	(void)ctx;
	last = *r;
	lit = r->ms | 1u;
	ui_dirty_from_task();
}

void relay_link(void)
{
	app_lock();
	tl_link_set_relay(&LINK, P.passes ? &RL : NULL);
	RL.told = told;
	app_unlock();
}

void relay_set_passes(bool on)
{
	if (P.passes == on)
		return;
	P.passes = on;
	relay_link();
	relay_save();
	ui_dirty_from_task();
}

bool relay_light(void)
{
	const uint32_t t = lit;
	return t && hw_ms() - t < 80u;
}

void relay_view(relay_view_t *v)
{
	app_lock();
	*v = (relay_view_t){ .on = P.passes && S.radio_on && R.present, .last = last };
	if (P.passes) {
		v->all = RL.n_all;
		v->one = RL.n_one;
		v->back = RL.n_back;
		v->lost = RL.n_lost;
		v->clash = RL.clash_ms && hw_ms() - RL.clash_ms < 3600000u;
	}
	app_unlock();
}

int relay_heard(tl_peer_t *p, int max)
{
	int n = 0;
	app_lock();
	for (int i = 0; i < TL_MAX_PEERS; i++) {
		const tl_peer_t *q = &LINK.peers[i];
		if (!q->used || !q->direct_ms)
			continue;
		int k = n;
		while (k > 0 && (int32_t)(q->direct_ms - p[k - 1].direct_ms) > 0)
			k--;
		if (k >= max)
			continue;
		if (n < max)
			n++;
		memmove(&p[k + 1], &p[k], sizeof(*p) * (size_t)(n - 1 - k));
		p[k] = *q;
	}
	app_unlock();
	return n;
}

void relay_who(char *b, size_t n, const tl_relayed_t *r)
{
	snprintf(b, n, "%s > %s", r->src, tl_call_equal(r->dst, TL_CALL_ALL) ? "all" : r->dst);
}

// ---- Where it stands ------------------------------------------------------------------------------------------------------------------
void relay_place_text(char *b, size_t n)
{
	app_lock();
	const bool is = P.placed;
	const double lat = P.lat / 1e7, lon = P.lon / 1e7;
	app_unlock();
	snprintf(b, n, "%.5f, %.5f", lat, lon);
	if (!is)
		b[0] = 0;
}

// A number with or without its sign, or with the letter of its half of the world before or after it: "-37.787", "37.787 S", "S37.787"
static const char *number(const char *s, const char *minus, const char *plus, double most, int32_t *out)
{
	double sign = 0;
	while (isspace((unsigned char)*s))
		s++;
	for (int k = 0; k < 2; k++) {		// a letter before, and one after
		const char c = (char)toupper((unsigned char)*s);
		if (c && (strchr(minus, c) || strchr(plus, c))) {
			if (sign)
				return NULL;
			sign = strchr(minus, c) ? -1 : 1;
			for (s++; isspace((unsigned char)*s);)
				s++;
		}
		if (k)
			break;
		char *end;
		if (!isdigit((unsigned char)*s) && *s != '-' && *s != '+' && *s != '.')
			return NULL;
		const double v = strtod(s, &end);
		if (end == s || !isfinite(v) || fabs(v) > most || (sign && v < 0))
			return NULL;
		*out = (int32_t)lround(v * 1e7);
		for (s = end; isspace((unsigned char)*s) || (unsigned char)*s == 0xC2 || (unsigned char)*s == 0xB0;)	// (a degree sign)
			s++;
	}
	if (sign) {
		if (*out < 0)
			return NULL;
		*out = sign < 0 ? -*out : *out;
	}
	return s;
}

bool relay_set_place(const char *t)
{
	int32_t lat = 0, lon = 0;
	while (isspace((unsigned char)*t))
		t++;
	const bool is = *t != 0;
	if (is) {
		const char *s = number(t, "S", "N", 90, &lat);
		if (!s)
			return false;
		if (*s == ',')
			s++;
		s = number(s, "W", "E", 180, &lon);
		if (!s || *s)
			return false;
	}
	app_lock();
	P.placed = is;
	P.lat = lat;
	P.lon = lon;
	app_unlock();
	relay_save();
	ui_dirty_from_task();
	return true;
}

void relay_comment(char *b, size_t n)
{
	const int mv = hw_battery_mv();
	char v[12] = "";
	if (mv)
		snprintf(v, sizeof(v), "%s%d.%02dV", S.beacon_text[0] ? " " : "", mv / 1000, mv % 1000 / 10);
	app_lock();
	snprintf(b, n, "%s%s", S.beacon_text, v);
	app_unlock();
}

// ---- Its own Wi-Fi ----------------------------------------------------------------------------------------------------------------------
void relay_set_ap(bool on)
{
	if (P.ap == on)
		return;
	P.ap = on;			// (relay_wifi_poll sees it)
	relay_save();
	ui_dirty_from_task();
}

bool relay_set_ap_pw(const char *pw)
{
	const size_t n = strlen(pw);
	if (n < RELAY_AP_PW_MIN || n > RELAY_AP_PW)
		return false;
	for (size_t i = 0; i < n; i++)
		if (pw[i] < 0x20 || pw[i] > 0x7E)
			return false;
	if (!strcmp(pw, P.ap_pw))
		return true;
	app_lock();
	snprintf(P.ap_pw, sizeof(P.ap_pw), "%s", pw);
	app_unlock();
	relay_save();
	relay_ap_again();
	ui_dirty_from_task();
	return true;
}
