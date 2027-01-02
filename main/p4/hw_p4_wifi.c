// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The ESP32-C6's Wi-Fi as a station: looking for the networks around, joining one, and the time from one of the internet's
// clocks. ESP-Hosted makes it look like this chip's own (hw_p4_c6.c starts it), so this is ESP-IDF's Wi-Fi as anywhere.
// The hotspot is ../web.c's; the two are never on together (wifi.c)
#include "hw_p4_priv.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "wifi";
static esp_netif_t *netif;
static bool begun;
static volatile uint8_t st;		// WS_*
static volatile bool asked;		// it is to be on a network: what it loses is news
static volatile bool scanning, found;
static char ip[16];
static uint8_t to[32], to_n;		// the network asked for

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	(void)arg;
	(void)base;
	if (!netif)
		return;			// (the hotspot's events are ../web.c's)
	if (id == WIFI_EVENT_SCAN_DONE) {
		found = true;
		scanning = false;
	} else if (id == WIFI_EVENT_STA_DISCONNECTED && asked) {
		const wifi_event_sta_disconnected_t *e = data;
		const int r = e->reason;
		// (the network left a moment ago says so in its own time, by when the next one is being joined: that is no answer
		// from the next one. On a network, though, it is news: some say the same when they are switched off)
		if ((r == WIFI_REASON_ASSOC_LEAVE && st == WS_JOINING) || (e->ssid_len && (e->ssid_len != to_n || memcmp(e->ssid, to, to_n))))
			return;
		ip[0] = 0;
		switch (r) {
		case WIFI_REASON_MIC_FAILURE:
		case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
		case WIFI_REASON_AUTH_FAIL:
		case WIFI_REASON_HANDSHAKE_TIMEOUT:
			st = WS_WRONG;
			break;
		case WIFI_REASON_NO_AP_FOUND:
		case WIFI_REASON_BEACON_TIMEOUT:
		case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
			st = WS_GONE;
			break;
		default:
			st = WS_REFUSED;
			break;
		}
		ESP_LOGI(TAG, "not on it: reason %d", r);
	}
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	(void)arg;
	(void)base;
	if (!netif || !asked)
		return;
	if (id == IP_EVENT_STA_GOT_IP) {
		const ip_event_got_ip_t *e = data;
		snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
		st = WS_ON;
	} else if (id == IP_EVENT_STA_LOST_IP && st == WS_ON) {	// (it comes two minutes late)
		ip[0] = 0;
		st = WS_NO_ADDRESS;
	}
}

bool hw_sta_start(void)
{
	if (netif)
		return true;
	if (!begun) {
		(void)esp_netif_init();
		(void)esp_event_loop_create_default();		// (there already, if something else came first)
		esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
		esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_ip, NULL);
		begun = true;
	}
	st = WS_OFF;
	asked = scanning = found = false;
	netif = esp_netif_create_default_wifi_sta();
	wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
	const bool init = netif && esp_wifi_init(&cfg) == ESP_OK;
	if (!init || esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK || esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK || esp_wifi_start() != ESP_OK) {
		ESP_LOGW(TAG, "didn't start");
		if (init)
			(void)esp_wifi_deinit();
		if (netif)
			esp_netif_destroy_default_wifi(netif);
		netif = NULL;
		return false;
	}
	(void)esp_wifi_set_country_code("NZ", true);	// channels 1 to 13, and what the network says where it says so
	(void)esp_wifi_set_ps(WIFI_PS_MIN_MODEM);	// it sleeps between the network's beacons
	(void)esp_netif_set_hostname(netif, "tropo-p4");
	return true;
}

void hw_sta_stop(void)
{
	if (!netif)
		return;
	asked = false;
	st = WS_OFF;
	(void)esp_wifi_disconnect();
	(void)esp_wifi_stop();
	(void)esp_wifi_deinit();
	esp_netif_destroy_default_wifi(netif);
	netif = NULL;
	scanning = found = false;
}

void hw_sta_look(void)
{
	const wifi_scan_config_t c = { .scan_type = WIFI_SCAN_TYPE_ACTIVE, .scan_time.active = { .min = 60, .max = 120 } };
	found = false;
	scanning = netif && esp_wifi_scan_start(&c, false) == ESP_OK;
}

static uint8_t auth_of(const wifi_ap_record_t *r)
{
	switch (r->authmode) {
	case WIFI_AUTH_OPEN: return WA_OPEN;
	case WIFI_AUTH_OWE: return WA_OPEN_SAFE;
	case WIFI_AUTH_WEP:
	case WIFI_AUTH_WPA_PSK: return WA_OLD;
	case WIFI_AUTH_WPA2_PSK:
	case WIFI_AUTH_WPA_WPA2_PSK: return WA_WPA2;
	case WIFI_AUTH_WPA3_PSK:
	case WIFI_AUTH_WPA2_WPA3_PSK: return WA_WPA3;
	default: return WA_COMPANY;
	}
}

int hw_sta_nets(wifi_net_t *n, int max)
{
	if (scanning)
		return -1;
	if (!found)
		return 0;
	uint16_t k = (uint16_t)max;
	wifi_ap_record_t *r = calloc((size_t)max, sizeof(*r));
	int c = 0;
	found = false;
	if (r && esp_wifi_scan_get_ap_records(&k, r) == ESP_OK)
		for (int i = 0; i < k; i++) {
			if (!r[i].ssid[0])		// it hides its name
				continue;
			snprintf(n[c].ssid, sizeof(n[c].ssid), "%s", (const char *)r[i].ssid);
			n[c].rssi = r[i].rssi;
			n[c++].auth = auth_of(&r[i]);
		}
	else
		(void)esp_wifi_clear_ap_list();
	free(r);
	return c;
}

void hw_sta_join(const char *ssid, const char *pw)
{
	wifi_config_t c = { 0 };
	if (!netif)
		return;
	asked = false;
	(void)esp_wifi_disconnect();
	// (both fields may be full, with no 0 after them)
	to_n = (uint8_t)strnlen(ssid, sizeof(to));
	memcpy(to, ssid, to_n);
	memcpy(c.sta.ssid, ssid, to_n);
	memcpy(c.sta.password, pw, strnlen(pw, sizeof(c.sta.password)));
	c.sta.threshold.authmode = pw[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;	// nothing older, whatever the network offers
	c.sta.pmf_cfg.capable = true;
	c.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
	c.sta.owe_enabled = !pw[0];
	c.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;	// of several with this name, the strongest
	c.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
	ip[0] = 0;
	st = WS_JOINING;
	asked = true;
	if (esp_wifi_set_config(WIFI_IF_STA, &c) != ESP_OK || esp_wifi_connect() != ESP_OK)
		st = WS_REFUSED;
	memset(&c, 0, sizeof(c));
}

void hw_sta_leave(void)
{
	asked = false;
	st = WS_OFF;
	ip[0] = 0;
	if (netif)
		(void)esp_wifi_disconnect();
}

void hw_sta_state(hw_sta_t *s)
{
	static uint32_t at;
	static int8_t rssi;
	memset(s, 0, sizeof(*s));
	s->state = st;
	if (s->state != WS_ON)
		return;
	if (hw_ms() - at > 2000u || !rssi) {	// (it is asked over the wires to the other chip: not each time)
		wifi_ap_record_t r;
		at = hw_ms();
		if (esp_wifi_sta_get_ap_info(&r) == ESP_OK)
			rssi = r.rssi;
	}
	s->rssi = rssi;
	snprintf(s->ip, sizeof(s->ip), "%s", ip);
}

// ---- The time ---------------------------------------------------------------------------------------------------------
// One question to one of the pool's clocks (SNTP, RFC 4330), and half of how long the answer took taken off
bool hw_net_time(uint64_t *unix_ms, uint32_t *took_ms)
{
	static const char *const who[3] = { "nz.pool.ntp.org", "pool.ntp.org", "time.google.com" };
	bool ok = false;
	for (int i = 0; i < 3 && !ok; i++) {
		const struct addrinfo want = { .ai_family = AF_INET, .ai_socktype = SOCK_DGRAM };
		struct addrinfo *a = NULL;
		if (getaddrinfo(who[i], "123", &want, &a) != 0 || !a)
			continue;
		const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		const struct timeval tv = { .tv_sec = 1, .tv_usec = 500000 };
		uint8_t q[48] = { 0x23 };		// version 4, a client
		const uint32_t mark = esp_random();
		memcpy(q + 40, &mark, 4);		// comes back in the answer: nobody else's is taken for it
		if (s >= 0 && setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0 && connect(s, a->ai_addr, a->ai_addrlen) == 0) {
			const uint32_t t0 = hw_ms();
			if (send(s, q, 48, 0) == 48 && recv(s, q, 48, 0) == 48 && (q[0] & 7) == 4 && q[1] && q[1] < 16 && !memcmp(q + 24, &mark, 4)) {
				const uint32_t took = hw_ms() - t0;
				const uint32_t sec = (uint32_t)q[40] << 24 | (uint32_t)q[41] << 16 | (uint32_t)q[42] << 8 | q[43];
				const uint32_t part = (uint32_t)q[44] << 24 | (uint32_t)q[45] << 16 | (uint32_t)q[46] << 8 | q[47];
				if (sec > 3944678400u || sec < 0x40000000u) {	// 2025 or later, on past where its count goes round in 2036
					const uint64_t since = sec - 2208988800ull + (sec < 0x40000000u ? 1ull << 32 : 0);
					*unix_ms = since * 1000u + ((uint64_t)part * 1000u >> 32) + took / 2u;
					*took_ms = took;
					ok = true;
				}
			}
		}
		if (s >= 0)
			close(s);
		freeaddrinfo(a);
	}
	return ok;
}
