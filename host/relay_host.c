// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The relay's Wi-Fi on a computer (../main/relay/rl_wifi.c is the real one): it is on as it is set, and nobody is on it but those a test says
#include "relay.h"
#include "net.h"
#include <stdio.h>

int sim_ap_on_it, sim_ap_again;		// how many are on it; how often it started again
bool sim_ap_broken;			// the chip doesn't start

bool relay_ap_up(void) { return P.ap && !sim_ap_broken; }
int relay_clients(void) { return relay_ap_up() ? sim_ap_on_it : 0; }
void relay_ap_again(void) { sim_ap_again++; }
bool relay_wifi_net(void) { return relay_ap_up() || net_up(); }
const char *relay_ssid(void)
{
	static char b[33];
	char me[TL_CALL_LEN];
	app_mycall(me);
	snprintf(b, sizeof(b), "Tropo-%s", me[0] ? me : RELAY_NAME);
	return b;
}
