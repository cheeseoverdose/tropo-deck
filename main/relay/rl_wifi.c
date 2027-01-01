// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The relay's Wi-Fi. Its own network (WPA2, channel 6 until the other one says otherwise) stays on, and so does its page. Beside it the
// chip can be on a network that is there already: net.c looks for that and joins it, net_sta.c by way of relay_sta. On either, Tropo Chat has a
// copy of its board here, so what is written on the one network is on the other too, and waits for whoever comes later.
//
//   GET  /               the page (relay.html, built into the firmware)
//   GET  /api/settings   every setting the page shows, as JSON (../tbeam/tb_json.c)
//   POST /api/settings   the ones that changed, through the same checks as the cable's; the answer is all of them again, with what was refused
//   GET  /api/status     its battery, the radio, what it has passed on, and who it hears
//   POST /api/beacon     it says that it is there, now
//   POST /api/time?ms=   a phone's clock, as it has none of its own
//   anything else        the page: a phone that has just joined its Wi-Fi and asks for something of its own, to see whether there is internet,
//                        is shown it
// Each POST needs the header X-Tropo: 1, which another site's page in the same browser can't add
#include "relay.h"
#include "chat.h"
#include "chatnet.h"
#include "net.h"
#include "tb_json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"

static const char *TAG = "wifi";
extern const char page_start[] asm("_binary_relay_html_start");
extern const char page_end[] asm("_binary_relay_html_end");

#define AP_CHANNEL	6
#define AP_MOST		6		// so many can be on it
#define SOON_MS		1500u		// what was asked for over this Wi-Fi waits, until its answer is there

static SemaphoreHandle_t chip_turn;	// (net.c's task and the main loop both have a say)
static esp_netif_t *ap_if;
static bool chip_up, ap_up, sta_up;
static volatile int clients;
static volatile uint32_t again_at;	// it starts again then, with another name or password
static uint32_t tried;			// it didn't start: when that was
static char ssid[33];

bool relay_ap_up(void) { return ap_up; }
const char *relay_ssid(void) { return ssid; }
int relay_clients(void) { return ap_up ? clients : 0; }
bool relay_wifi_net(void) { return ap_up || net_up(); }
void relay_ap_again(void) { again_at = (hw_ms() + SOON_MS) | 1u; }

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	(void)arg;
	(void)base;
	(void)data;
	if (id == WIFI_EVENT_AP_STACONNECTED)
		clients++;
	else if (id == WIFI_EVENT_AP_STADISCONNECTED && clients > 0)
		clients--;
	else if (id == WIFI_EVENT_AP_START)
		clients = 0;
	else
		return;
	ui_dirty_from_task();
}

static void name_it(char *b, size_t n)
{
	char me[TL_CALL_LEN];
	app_mycall(me);
	snprintf(b, n, "Tropo-%s", me[0] ? me : RELAY_NAME);
}

static bool ap_config(void)
{
	wifi_config_t c;
	memset(&c, 0, sizeof(c));
	name_it(ssid, sizeof(ssid));
	c.ap.ssid_len = (uint8_t)strlen(ssid);
	memcpy(c.ap.ssid, ssid, c.ap.ssid_len);
	app_lock();
	memcpy(c.ap.password, P.ap_pw, strnlen(P.ap_pw, sizeof(c.ap.password)));
	app_unlock();
	c.ap.channel = AP_CHANNEL;
	c.ap.max_connection = AP_MOST;
	c.ap.authmode = WIFI_AUTH_WPA2_PSK;
	c.ap.pmf_cfg.capable = true;
	const bool ok = esp_wifi_set_config(WIFI_IF_AP, &c) == ESP_OK;
	memset(&c, 0, sizeof(c));
	return ok;
}

// The chip as it is wanted: its own network, somebody else's, both or neither
static bool chip(bool ap, bool sta)
{
	bool ok = true;
	const wifi_mode_t m = ap ? sta ? WIFI_MODE_APSTA : WIFI_MODE_AP : sta ? WIFI_MODE_STA : WIFI_MODE_NULL;
	if (m == WIFI_MODE_NULL) {
		if (chip_up) {
			(void)esp_wifi_stop();
			(void)esp_wifi_deinit();
		}
		chip_up = ap_up = sta_up = false;
		return true;
	}
	if (CONFIG_KD_EMULATOR)			// (it has no Wi-Fi: host/emulator.py)
		return false;
	if (!chip_up) {
		const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
		if (esp_wifi_init(&cfg) != ESP_OK)
			return false;
		(void)esp_wifi_set_storage(WIFI_STORAGE_RAM);
	}
	ok = esp_wifi_set_mode(m) == ESP_OK && (!ap || ap_up || ap_config());
	if (ok && !chip_up)
		ok = esp_wifi_start() == ESP_OK;
	if (!ok) {
		if (chip_up) {			// as it was
			(void)esp_wifi_set_mode(ap_up ? sta_up ? WIFI_MODE_APSTA : WIFI_MODE_AP : WIFI_MODE_STA);
		} else {
			(void)esp_wifi_deinit();
		}
		return false;
	}
	if (!chip_up)
		(void)esp_wifi_set_country_code("NZ", true);
	chip_up = true;
	ap_up = ap;
	sta_up = sta;
	return true;
}

bool relay_sta(bool on)
{
	xSemaphoreTake(chip_turn, portMAX_DELAY);
	const bool ok = chip(ap_up, on);
	xSemaphoreGive(chip_turn);
	return ok;
}

// ---- Every name is the relay, on its own network: so a phone that joins it is shown the page ----------------------------------------------
static void dns_task(void *arg)
{
	(void)arg;
	const struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = inet_addr(RELAY_IP) };
	int s = -1;
	for (;;) {
		static uint8_t q[512];
		struct sockaddr_in from;
		socklen_t fl = sizeof(from);
		if (s < 0) {
			s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
			if (s >= 0 && bind(s, (const struct sockaddr *)&a, sizeof(a)) != 0) {
				close(s);
				s = -1;
			}
			if (s < 0) {
				vTaskDelay(pdMS_TO_TICKS(3000));
				continue;
			}
		}
		const int n = recvfrom(s, q, sizeof(q) - 16, 0, (struct sockaddr *)&from, &fl);
		if (n < 0) {
			close(s);
			s = -1;
			vTaskDelay(pdMS_TO_TICKS(500));
			continue;
		}
		if (n < 12 || (q[2] & 0x80) || q[4] != 0 || q[5] != 1)
			continue;			// not one question
		int i = 12;
		while (i < n && q[i])
			i += q[i] + 1;
		if (i + 5 > n)
			continue;
		const int end = i + 5;			// past the name's end, QTYPE and QCLASS
		const bool addr = q[i + 1] == 0 && q[i + 2] == 1;
		q[2] = 0x84 | (q[2] & 0x01);		// a response, authoritative, the RD bit kept
		q[3] = 0;
		memset(q + 6, 0, 6);
		int len = end;
		if (addr) {				// an A record: this one; other types get none
			static const uint8_t ans[12] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4 };
			memcpy(q + end, ans, sizeof(ans));
			memcpy(q + end + sizeof(ans), &a.sin_addr.s_addr, 4);
			q[7] = 1;
			len += (int)sizeof(ans) + 4;
		}
		(void)sendto(s, q, (size_t)len, 0, (const struct sockaddr *)&from, fl);
	}
}

// ---- Its page -----------------------------------------------------------------------------------------------------------------------------
static esp_err_t send_text(httpd_req_t *r, char *s)	// JSON, which is freed
{
	httpd_resp_set_type(r, "application/json");
	httpd_resp_set_hdr(r, "Cache-Control", "no-store");
	const esp_err_t e = httpd_resp_sendstr(r, s ? s : "{}");
	free(s);
	return e;
}

static esp_err_t refuse(httpd_req_t *r, const char *status, const char *why)
{
	httpd_resp_set_status(r, status);
	httpd_resp_set_type(r, "text/plain");
	return httpd_resp_sendstr(r, why);
}

static bool from_page(httpd_req_t *r)
{
	char v[8] = "";
	if (httpd_req_get_hdr_value_str(r, "X-Tropo", v, sizeof(v)) == ESP_OK && !strcmp(v, "1"))
		return true;
	(void)refuse(r, "403 Forbidden", "From the relay's own page only");
	return false;
}

static esp_err_t h_page(httpd_req_t *r)
{
	httpd_resp_set_type(r, "text/html; charset=utf-8");
	httpd_resp_set_hdr(r, "Cache-Control", "no-store");
	return httpd_resp_send(r, page_start, page_end - page_start - 1);	// EMBED_TXTFILES adds a 0 at the end
}

static esp_err_t h_get(httpd_req_t *r) { return send_text(r, tb_json_settings_text()); }
static esp_err_t h_status(httpd_req_t *r) { return send_text(r, tb_json_status_text()); }

static esp_err_t h_put(httpd_req_t *r)
{
	if (!from_page(r))
		return ESP_OK;
	const size_t n = r->content_len;
	char *b = n && n <= 4096 ? malloc(n + 1) : NULL;
	if (!b)
		return refuse(r, "400 Bad Request", "No settings, or too much");
	for (size_t got = 0; got < n;) {
		const int k = httpd_req_recv(r, b + got, n - got);
		if (k <= 0) {
			free(b);
			return ESP_FAIL;
		}
		got += (size_t)k;
	}
	b[n] = 0;
	char *s = tb_json_put_all(b);
	free(b);
	if (!s)
		return refuse(r, "400 Bad Request", "Not JSON");
	ui_dirty_from_task();
	return send_text(r, s);
}

static esp_err_t h_beacon(httpd_req_t *r)
{
	if (!from_page(r))
		return ESP_OK;
	if (aprs_waits())
		return refuse(r, "409 Conflict", aprs_waits());
	aprs_beacon_now();
	return send_text(r, NULL);
}

static esp_err_t h_time(httpd_req_t *r)
{
	char q[48], v[24];
	if (!from_page(r))
		return ESP_OK;
	if (httpd_req_get_url_query_str(r, q, sizeof(q)) == ESP_OK && httpd_query_key_value(q, "ms", v, sizeof(v)) == ESP_OK && !app_time())
		(void)app_time_from_phone(strtoull(v, NULL, 10));	// (once: a network's clock, or the tablet's, is the better one)
	return send_text(r, NULL);
}

static esp_err_t h_other(httpd_req_t *r)
{
	// by its address on the network that the question came in on
	struct sockaddr_storage at;
	socklen_t n = sizeof(at);
	bool own = false;
	if (getsockname(httpd_req_to_sockfd(r), (struct sockaddr *)&at, &n) == 0) {
		const uint32_t ap = inet_addr(RELAY_IP);
		if (at.ss_family == AF_INET)
			own = ((const struct sockaddr_in *)&at)->sin_addr.s_addr == ap;
#if LWIP_IPV6
		else if (at.ss_family == AF_INET6)	// (the server's sockets take both: ::ffff:192.168.77.1)
			own = memcmp((const uint8_t *)&((const struct sockaddr_in6 *)&at)->sin6_addr + 12, &ap, 4) == 0;
#endif
	}
	httpd_resp_set_status(r, "302 Found");
	httpd_resp_set_hdr(r, "Location", own ? "http://" RELAY_IP "/" : "/");
	httpd_resp_set_hdr(r, "Cache-Control", "no-store");
	return httpd_resp_send(r, NULL, 0);
}

static void page_begin(void)
{
	httpd_handle_t h = NULL;
	httpd_config_t c = HTTPD_DEFAULT_CONFIG();
	c.uri_match_fn = httpd_uri_match_wildcard;
	c.stack_size = 8192;
	c.lru_purge_enable = true;
	if (httpd_start(&h, &c) != ESP_OK) {
		ESP_LOGW(TAG, "no page");
		return;
	}
	static const httpd_uri_t u[] = {
		{ .uri = "/", .method = HTTP_GET, .handler = h_page },
		{ .uri = "/api/settings", .method = HTTP_GET, .handler = h_get },
		{ .uri = "/api/settings", .method = HTTP_POST, .handler = h_put },
		{ .uri = "/api/status", .method = HTTP_GET, .handler = h_status },
		{ .uri = "/api/beacon", .method = HTTP_POST, .handler = h_beacon },
		{ .uri = "/api/time", .method = HTTP_POST, .handler = h_time },
		{ .uri = "/*", .method = HTTP_GET, .handler = h_other },	// the last: whatever nothing above took
	};
	for (unsigned i = 0; i < sizeof(u) / sizeof(u[0]); i++)
		(void)httpd_register_uri_handler(h, &u[i]);
}

// ---- Tropo Chat ------------------------------------------------------------------------------------------------------------------------------
#define FROM_1970 946684800u		// to 2000, where app_time begins
#define PHOTOS 5			// so many are kept, the newest: each may take 256 KB of the 2 MB that there are

static uint32_t unix_now(void)
{
	const uint32_t t = app_time();
	return t ? t + FROM_1970 : 0;
}

static bool photo_where(uint64_t id, char *path, size_t n)
{
	static bool made;
	const char *r = hw_flash_root();
	if (!r)
		return false;
	if (!made) {
		snprintf(path, n, "%s/chat", r);
		mkdir(path, 0775);
		made = true;
	}
	const int m = snprintf(path, n, "%s/chat/%016llx.jpg", r, (unsigned long long)id);
	return m > 0 && (size_t)m < n;
}

void relay_chat_start(void)
{
	const chat_cfg_t c = { .dir = hw_flash_root(), .kind = CHAT_OTHER, .time = unix_now, .photo = photo_where };
	chatnet_start(&c, relay_wifi_net);
	chat_card(PHOTOS);
}

// chatnet.c's way out (../CMakeLists.txt). What is for everybody goes to everybody on each of the two networks: with one address for all of
// them it would go out on one alone
ssize_t relay_sendto(int s, const void *d, size_t n, int flags, const struct sockaddr *to, socklen_t len);
ssize_t relay_sendto(int s, const void *d, size_t n, int flags, const struct sockaddr *to, socklen_t len)
{
	struct sockaddr_in a = *(const struct sockaddr_in *)to;
	if (a.sin_addr.s_addr != htonl(INADDR_BROADCAST))
		return lwip_sendto(s, d, n, flags, to, len);
	esp_netif_t *const on[2] = { ap_up ? ap_if : NULL, net_up() ? esp_netif_get_handle_from_ifkey("WIFI_STA_DEF") : NULL };
	ssize_t r = -1;
	for (int i = 0; i < 2; i++) {
		esp_netif_ip_info_t ip;
		if (!on[i] || esp_netif_get_ip_info(on[i], &ip) != ESP_OK || !ip.ip.addr)
			continue;
		a.sin_addr.s_addr = ip.ip.addr | ~ip.netmask.addr;
		const ssize_t k = lwip_sendto(s, d, n, flags, (const struct sockaddr *)&a, sizeof(a));
		r = k > r ? k : r;
	}
	return r;
}

// ---- On and off --------------------------------------------------------------------------------------------------------------------------------
void relay_wifi_start(void)
{
	chip_turn = xSemaphoreCreateMutex();
	name_it(ssid, sizeof(ssid));
	(void)esp_netif_init();
	(void)esp_event_loop_create_default();
	(void)esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
	ap_if = esp_netif_create_default_wifi_ap();
	esp_netif_ip_info_t ip = { .ip.addr = inet_addr(RELAY_IP), .gw.addr = inet_addr(RELAY_IP), .netmask.addr = inet_addr("255.255.255.0") };
	(void)esp_netif_dhcps_stop(ap_if);
	(void)esp_netif_set_ip_info(ap_if, &ip);
	(void)esp_netif_dhcps_start(ap_if);
	page_begin();
	if (xTaskCreatePinnedToCore(dns_task, "dns", 3072, NULL, 4, NULL, 0) != pdPASS)
		ESP_LOGW(TAG, "no names");
	relay_wifi_poll();
}

void relay_wifi_poll(void)
{
	static uint32_t off_at, named;
	const uint32_t now = hw_ms();
	bool want = P.ap;
	if (!want && ap_up) {			// (the page that asked for it is told first)
		if (!off_at)
			off_at = (now + SOON_MS) | 1u;
		want = ms_ahead(now, off_at);
	} else {
		off_at = 0;
	}
	const bool again = again_at && !ms_ahead(now, again_at);
	if (again)
		again_at = 0;
	if (want != ap_up && (!tried || now - tried > 10000u)) {
		xSemaphoreTake(chip_turn, portMAX_DELAY);
		const bool ok = chip(want, sta_up);
		xSemaphoreGive(chip_turn);
		tried = ok ? 0 : now | 1u;
		ESP_LOGI(TAG, "%s: %s", ssid, !ok ? "didn't start" : want ? "on" : "off");
		ui_dirty_from_task();
	} else if (again && ap_up) {
		xSemaphoreTake(chip_turn, portMAX_DELAY);
		(void)esp_wifi_deauth_sta(0);
		(void)ap_config();
		xSemaphoreGive(chip_turn);
		ui_dirty_from_task();
	}
	if (now - named > 2000u) {		// the others see it on Tropo Chat by its name, and its Wi-Fi has that too
		char me[TL_CALL_LEN], is[CHAT_NAME + 1], net[sizeof(ssid)];
		named = now;
		app_mycall(me);
		name_it(net, sizeof(net));
		if (!ap_up)
			memcpy(ssid, net, sizeof(ssid));
		else if (strcmp(net, ssid) && !again_at)
			relay_ap_again();
		(void)chat_name(is, sizeof(is));
		if (strcmp(is, me))
			chat_set_name(me);
	}
}
