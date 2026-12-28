// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The radio's Wi-Fi on a computer: nothing on the air, so the Phone app screen can be drawn
#include "web.h"
#include "app.h"
#include <stdio.h>

static bool on;
static uint32_t since;
static char ssid[33];
extern uint32_t sim_ms;
int sim_web_clients;

bool web_start(const char *password)
{
	(void)password;
	snprintf(ssid, sizeof(ssid), "Tropo-%s", S.call[0] ? S.call : "0000");
	on = true;
	since = sim_ms;
	return true;
}
void web_stop(void) { on = false; }
bool web_on(void) { return on; }
const char *web_ssid(void) { return ssid; }
int web_clients(void) { return sim_web_clients; }
void web_hit(void) { since = sim_ms; }
uint32_t web_left_s(void)
{
	uint32_t idle = (sim_ms - since) / 1000u;
	return !on || idle >= WEB_MIN * 60u ? 0 : WEB_MIN * 60u - idle;
}
