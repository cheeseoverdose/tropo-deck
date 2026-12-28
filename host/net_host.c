// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The Wi-Fi around, on a computer: these networks, all with the same password but for the open ones, and the time that
// they give (main/net.h has what is made of them)
#include "net.h"
#include <stdio.h>
#include <string.h>

extern uint32_t sim_ms;
wifi_net_t sim_nets[8];
int sim_nnets, sim_joins;
char sim_net_pw[65], sim_net_asked[65];
bool sim_net_lost;			// the one it is on has gone
bool sim_net_broken;			// the chip doesn't start
uint64_t sim_net_time;
static struct { char ssid[33]; uint8_t st, comes; uint32_t at, look; bool up, looking; } sta;

bool hw_sta_start(void)
{
	sta.up = !sim_net_broken;
	sta.st = WS_OFF;
	sta.looking = false;
	return sta.up;
}
void hw_sta_stop(void)
{
	sta.up = sta.looking = false;
	sta.st = WS_OFF;
}
bool sim_sta_up(void) { return sta.up; }

void hw_sta_look(void)
{
	sta.looking = sta.up;
	sta.look = sim_ms;
}
int hw_sta_nets(wifi_net_t *n, int max)
{
	if (sta.looking && sim_ms - sta.look < 2000)
		return -1;
	sta.looking = false;
	for (int i = 0; i < sim_nnets && i < max; i++)
		n[i] = sim_nets[i];
	return sim_nnets < max ? sim_nnets : max;
}

void hw_sta_join(const char *ssid, const char *pw)
{
	snprintf(sta.ssid, sizeof(sta.ssid), "%s", ssid);
	snprintf(sim_net_asked, sizeof(sim_net_asked), "%s", pw);
	sim_joins++;
	sta.st = WS_JOINING;
	sta.at = sim_ms;
	sta.comes = WS_GONE;
	for (int i = 0; i < sim_nnets; i++)
		if (!strcmp(sim_nets[i].ssid, ssid))
			sta.comes = sim_nets[i].auth == WA_OPEN || !strcmp(pw, sim_net_pw) ? WS_ON : WS_WRONG;
}
void hw_sta_leave(void) { sta.st = WS_OFF; }

void hw_sta_state(hw_sta_t *s)
{
	memset(s, 0, sizeof(*s));
	if (sta.st == WS_JOINING && sim_ms - sta.at > 1500)
		sta.st = sta.comes;
	if (sta.st == WS_ON && sim_net_lost)
		sta.st = WS_GONE;
	s->state = sta.st;
	if (s->state == WS_ON) {
		snprintf(s->ip, sizeof(s->ip), "192.168.1.57");
		for (int i = 0; i < sim_nnets; i++)	// (of two with one name, the stronger)
			if (!strcmp(sim_nets[i].ssid, sta.ssid) && (!s->rssi || sim_nets[i].rssi > s->rssi))
				s->rssi = sim_nets[i].rssi;
	}
}

bool hw_net_time(uint64_t *unix_ms)
{
	*unix_ms = sim_net_time;
	return sim_net_time != 0;
}
