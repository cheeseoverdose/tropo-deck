// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The radio's own Wi-Fi: an access point (WPA2, channel 6, two phones at most), a DNS answer of 192.168.4.1 for
// every name (so the phone's captive-portal check finds the page and opens it), and a small HTTP server.
//
// The companion app (companion.html, built into the firmware; docs/companion.md):
//   GET  /app                       the page ("/" too on the T-Deck; the T-Beam has its settings page there)
//   GET  /api/app                   the state as JSON (companion_json)
//   POST /api/app/file?to=&name=    a file to send: the body is its content
//   POST /api/app/msg?to=           an APRS message: the body is its text
//   POST /api/app/cancel?id=        stops a send
//   GET  /api/app/get?name=         a file that came, from inbox/
//   POST /api/app/delete?name=      removes one
//   POST /api/app/sats              elements of satellites' orbits (on a T-Display P4): the body is a file of them, or its text
//   POST /api/app/time?ms=          the phone's clock, for a radio whose GPS hasn't given the time
//   POST /api/wspr?every=&audio=&power=&drift=&loc=   the WSPR beacon's settings, any of them (docs/wspr.md)
//   POST /api/wspr/once             one WSPR transmission in the next slot;  POST /api/wspr/stop  stops it
//   GET  /api/cw?since=             CW's state and the key events after that number (docs/cw.md)
//   POST /api/cw/on?on=1|0          CW mode;  POST /api/cw/send  text to key (the body);  POST /api/cw/stop
//   POST /api/cw/set?wpm=&mhz=&power=&over=   CW's settings, any of them
//   anything else                   a redirect to the page
// Every POST needs the header X-Tropo: 1 (web_from_page). Every request keeps the Wi-Fi on for WEB_MIN more
// minutes. All of it stops when the radio's Wi-Fi screen closes (web_stop).
#include "web.h"
#include "web_http.h"
#include "companion.h"
#if KD_TDP4
#include "p4/photo.h"
#include "p4/sats.h"
#endif
#include "wspr_svc.h"
#include "cw.h"
#include "app.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "lwip/sockets.h"

static const char *TAG = "web";
extern const char app_start[] asm("_binary_companion_html_start");
extern const char app_end[] asm("_binary_companion_html_end");

static bool on, inited;
static httpd_handle_t httpd;
static esp_netif_t *netif;
static volatile bool dns_run, dns_alive;
static char ssid[33];
static volatile uint32_t last_ms;
static volatile int clients;

bool web_on(void) { return on; }
const char *web_ssid(void) { return ssid; }
int web_clients(void) { return clients; }
void web_hit(void) { last_ms = hw_ms(); }

uint32_t web_left_s(void)
{
	if (!on)
		return 0;
	uint32_t idle = (hw_ms() - last_ms) / 1000u, max = WEB_MIN * 60u;
	return idle >= max ? 0 : max - idle;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	(void)arg;
	(void)base;
	(void)data;
	if (id == WIFI_EVENT_AP_STACONNECTED)
		clients++;
	else if (id == WIFI_EVENT_AP_STADISCONNECTED && clients > 0)
		clients--;
	last_ms = hw_ms();
	ui_dirty_from_task();
}

// ---- DNS: every name is the radio ---------------------------------------------------------------------------------
static void dns_task(void *arg)
{
	(void)arg;
	int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY) };
	struct timeval tv = { .tv_sec = 0, .tv_usec = 500000 };
	if (s >= 0) {
		setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
			close(s);
			s = -1;
		}
	}
	uint8_t q[512];
	while (dns_run && s >= 0) {
		struct sockaddr_in from;
		socklen_t fl = sizeof(from);
		int n = recvfrom(s, q, sizeof(q) - 16, 0, (struct sockaddr *)&from, &fl);
		if (n < 12 || (q[2] & 0x80) || q[4] != 0 || q[5] != 1)
			continue;	// not one question
		int i = 12;
		while (i < n && q[i])
			i += q[i] + 1;
		if (i + 5 > n)
			continue;
		uint16_t qtype = (uint16_t)((q[i + 1] << 8) | q[i + 2]);
		int end = i + 5;	// past the name's end, QTYPE and QCLASS
		q[2] = 0x84 | (q[2] & 0x01);	// a response, authoritative, the RD bit kept
		q[3] = 0x00;
		q[6] = 0;
		q[7] = 0;
		q[8] = q[9] = q[10] = q[11] = 0;
		int len = end;
		if (qtype == 1) {	// an A record: 192.168.4.1; other types get none
			static const uint8_t ans[16] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 168, 4, 1 };
			memcpy(q + end, ans, sizeof(ans));
			q[7] = 1;
			len += (int)sizeof(ans);
		}
		sendto(s, q, (size_t)len, 0, (struct sockaddr *)&from, fl);
	}
	if (s >= 0)
		close(s);
	dns_alive = false;
	vTaskDelete(NULL);
}

// ---- What the pages share -----------------------------------------------------------------------------------------
esp_err_t web_send_json(httpd_req_t *r, const char *s)
{
	httpd_resp_set_type(r, "application/json");
	httpd_resp_set_hdr(r, "Cache-Control", "no-store");
	return httpd_resp_sendstr(r, s);
}

esp_err_t web_refuse(httpd_req_t *r, const char *status, const char *msg)
{
	char b[200];
	snprintf(b, sizeof(b), "{\"ok\":false,\"error\":\"%s\"}", msg);
	httpd_resp_set_status(r, status);
	return web_send_json(r, b);
}

bool web_from_page(httpd_req_t *r)
{
	char hv[8] = "";
	if (httpd_req_get_hdr_value_str(r, "X-Tropo", hv, sizeof(hv)) == ESP_OK && strcmp(hv, "1") == 0)
		return true;
	web_refuse(r, "403 Forbidden", "From the radio's own page only");
	return false;
}

bool web_body(httpd_req_t *r, char *buf, size_t len)
{
	size_t got = 0;
	int idle = 0;
	while (got < len) {
		int n = httpd_req_recv(r, buf + got, len - got);
		if (n == HTTPD_SOCK_ERR_TIMEOUT && ++idle < 6)
			continue;	// a slow phone: a few more waits
		if (n <= 0)
			return false;
		idle = 0;
		got += (size_t)n;
		web_hit();
	}
	return true;
}

// The value of key in the request's query, decoded. False: not there
static bool query(httpd_req_t *r, const char *key, char *out, size_t max)
{
	char q[420];
	return httpd_req_get_url_query_str(r, q, sizeof(q)) == ESP_OK && companion_query(q, key, out, max);
}

static const char *status_for(int e)
{
	switch (e) {
	case COMP_E_BIG:
	case COMP_E_AIR:
	case COMP_E_TEXT: return "413 Content Too Large";
	case COMP_E_BUSY:
	case COMP_E_RADIO:
	case COMP_E_CW:
	case COMP_E_NOCALL: return "409 Conflict";
	case COMP_E_MEM: return "500 Internal Server Error";
	default: return "400 Bad Request";
	}
}

// ---- The companion app --------------------------------------------------------------------------------------------
static esp_err_t h_app(httpd_req_t *r)
{
	web_hit();
	httpd_resp_set_type(r, "text/html; charset=utf-8");
	httpd_resp_set_hdr(r, "Cache-Control", "no-store");
	return httpd_resp_send(r, app_start, app_end - app_start - 1);	// EMBED_TXTFILES adds a 0 at the end
}

static esp_err_t h_state(httpd_req_t *r)
{
	web_hit();
	char *buf = malloc(COMP_JSON_MAX);
	if (!buf)
		return httpd_resp_send_500(r);
	size_t n = companion_json(buf, COMP_JSON_MAX);
	// the Wi-Fi's own part goes in front of the closing brace
	if (n > 1 && n + 48 < COMP_JSON_MAX)
		snprintf(buf + n - 1, COMP_JSON_MAX - n + 1, ",\"wifi_left_s\":%lu}", (unsigned long)web_left_s());
	esp_err_t e = n ? web_send_json(r, buf) : httpd_resp_send_500(r);
	free(buf);
	return e;
}

static esp_err_t h_file(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	char to[24], name[200];
	if (!query(r, "to", to, sizeof(to)) || !query(r, "name", name, sizeof(name)))
		return web_refuse(r, "400 Bad Request", "Which station, and what is the file called?");
	uint32_t len = (uint32_t)r->content_len;
	int e = r->content_len > COMP_FILE_MAX ? COMP_E_BIG : companion_file_check(to, len);
	if (e)
		return web_refuse(r, status_for(e), companion_err(e));
	uint8_t *msg = malloc(INBOX_HEAD_MAX + len);
	if (!msg)
		return web_refuse(r, status_for(COMP_E_MEM), companion_err(COMP_E_MEM));
	uint32_t head = inbox_file_begin(name, msg);
	if (!web_body(r, (char *)msg + head, len)) {
		free(msg);
		return ESP_FAIL;
	}
	inbox_file_end(msg, len);
	int id = 0;
	e = companion_send_file(to, msg, head + len, &id);
	free(msg);
	if (e)
		return web_refuse(r, status_for(e), companion_err(e));
	char b[40];
	snprintf(b, sizeof(b), "{\"ok\":true,\"id\":%d}", id);
	ui_dirty_from_task();
	return web_send_json(r, b);
}

static esp_err_t h_msg(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	char to[24], text[420];
	if (!query(r, "to", to, sizeof(to)))
		return web_refuse(r, "400 Bad Request", "Which station?");
	if (r->content_len == 0 || r->content_len >= sizeof(text))
		return web_refuse(r, status_for(r->content_len ? COMP_E_TEXT : COMP_E_EMPTY),
				  companion_err(r->content_len ? COMP_E_TEXT : COMP_E_EMPTY));
	if (!web_body(r, text, r->content_len))
		return ESP_FAIL;
	text[r->content_len] = 0;
	int e = companion_send_msg(to, text);
	if (e)
		return web_refuse(r, status_for(e), companion_err(e));
	ui_dirty_from_task();
	return web_send_json(r, "{\"ok\":true}");
}

static esp_err_t h_cancel(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	char id[12];
	if (!query(r, "id", id, sizeof(id)) || !companion_cancel(atoi(id)))
		return web_refuse(r, "404 Not Found", "That one isn't going any more");
	return web_send_json(r, "{\"ok\":true}");
}

// The path of a file in inbox/ by the request's name; false: answered with why not
static bool inbox_named(httpd_req_t *r, char *name, size_t nmax, char *path, unsigned pmax)
{
	const char *root = hw_sd_ok() ? hw_sd_root() : hw_flash_root();
	if (query(r, "name", name, nmax) && inbox_path(root, name, path, pmax))
		return true;
	web_refuse(r, "404 Not Found", "No such file");
	return false;
}

static esp_err_t h_get(httpd_req_t *r)
{
	web_hit();
	char name[INBOX_NAME + 8], path[200], cd[40 + INBOX_NAME + 8];
	if (!inbox_named(r, name, sizeof(name), path, sizeof(path)))
		return ESP_OK;
	FILE *f = fopen(path, "rb");
	char *buf = f ? malloc(4096) : NULL;
	if (!buf) {
		if (f)
			fclose(f);
		return web_refuse(r, "404 Not Found", "No such file");
	}
	// the name passed inbox_path: printable ASCII with no quote in it
	snprintf(cd, sizeof(cd), "attachment; filename=\"%s\"", name);
	httpd_resp_set_type(r, "application/octet-stream");
	httpd_resp_set_hdr(r, "Content-Disposition", cd);
	httpd_resp_set_hdr(r, "Cache-Control", "no-store");
	esp_err_t e = ESP_OK;
	size_t n;
	while (e == ESP_OK && (n = fread(buf, 1, 4096, f)) > 0) {
		e = httpd_resp_send_chunk(r, buf, (ssize_t)n);
		web_hit();
	}
	fclose(f);
	free(buf);
	if (e == ESP_OK)
		e = httpd_resp_send_chunk(r, NULL, 0);
	return e;
}

static esp_err_t h_delete(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	char name[INBOX_NAME + 8], path[200];
	if (!inbox_named(r, name, sizeof(name), path, sizeof(path)))
		return ESP_OK;
	if (remove(path) != 0)
		return web_refuse(r, "404 Not Found", "No such file");
	return web_send_json(r, "{\"ok\":true}");
}

#if KD_TDP4
// ---- The photos on the radio (p4/photo.h) ---------------------------------------------------------------------------
static bool photo_named(httpd_req_t *r, photo_id_t *id)
{
	char in[4] = "";
	memset(id, 0, sizeof(*id));
	(void)query(r, "in", in, sizeof(in));
	id->came = in[0] == '1';
	if (query(r, "name", id->name, sizeof(id->name)) && photo_find(id) >= 0)
		return true;
	web_refuse(r, "404 Not Found", "No such photo");
	return false;
}

static esp_err_t h_photos(httpd_req_t *r)
{
	web_hit();
	char from[8] = "0";
	size_t max = 9000;
	char *buf = malloc(max);
	(void)query(r, "from", from, sizeof(from));
	photo_look();			// (those that came since: they are in the next answer)
	esp_err_t e = buf && companion_photos_json(buf, max, atoi(from)) ? web_send_json(r, buf) : httpd_resp_send_500(r);
	free(buf);
	return e;
}

static esp_err_t h_photo(httpd_req_t *r)
{
	web_hit();
	photo_id_t id;
	char small[4] = "", save[4] = "", cd[40 + sizeof(id.name)];
	uint32_t left;
	if (!photo_named(r, &id))
		return ESP_OK;
	(void)query(r, "small", small, sizeof(small));
	(void)query(r, "save", save, sizeof(save));
	FILE *f = photo_open(&id, small[0] == '1', &left);
	char *buf = f ? malloc(4096) : NULL;
	if (!buf) {
		if (f)
			fclose(f);
		return web_refuse(r, "404 Not Found", "No such photo");
	}
	const char *dot = strrchr(id.name, '.');
	httpd_resp_set_type(r, dot && !strcasecmp(dot, ".webp") ? "image/webp" : "image/jpeg");
	// The page's address for it changes when the file does (its v), so the phone needn't fetch it twice
	httpd_resp_set_hdr(r, "Cache-Control", "private, max-age=604800");
	if (save[0] == '1') {
		snprintf(cd, sizeof(cd), "attachment; filename=\"%s\"", id.name);
		for (char *c = cd + 22; *c; c++)	// a name on a card can be anything
			if (*c < 0x20 || *c > 0x7E || (*c == '"' && c[1]))
				*c = '_';
		httpd_resp_set_hdr(r, "Content-Disposition", cd);
	}
	esp_err_t e = ESP_OK;
	size_t n;
	while (e == ESP_OK && left && (n = fread(buf, 1, left < 4096 ? left : 4096, f)) > 0) {
		e = httpd_resp_send_chunk(r, buf, (ssize_t)n);
		left -= (uint32_t)n;
		web_hit();
	}
	fclose(f);
	free(buf);
	return e == ESP_OK ? httpd_resp_send_chunk(r, NULL, 0) : e;
}

static esp_err_t h_photo_delete(httpd_req_t *r)
{
	web_hit();
	photo_id_t id;
	if (!web_from_page(r) || !photo_named(r, &id))
		return ESP_OK;
	if (!photo_delete(&id))
		return web_refuse(r, "404 Not Found", "It couldn't be deleted");
	ui_dirty_from_task();
	return web_send_json(r, "{\"ok\":true}");
}

// Elements of satellites' orbits: a file of them, or its text, as long as those come
#define SATS_TEXT_MAX (3u << 20)
static esp_err_t h_sats(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	if (!r->content_len || r->content_len > SATS_TEXT_MAX)
		return web_refuse(r, "400 Bad Request", r->content_len ? "That is more than the elements of every satellite there is" : "Nothing came");
	const size_t piece = 4096;
	char *b = malloc(piece);
	sats_feed_t *f = b ? sats_feed() : NULL;
	bool ok = f != NULL;
	if (!ok) {
		free(b);
		return web_refuse(r, status_for(COMP_E_MEM), companion_err(COMP_E_MEM));
	}
	for (size_t left = r->content_len; left && ok;) {
		const size_t n = left < piece ? left : piece;
		ok = web_body(r, b, n);
		if (ok)
			sats_feed_add(f, b, n);
		left -= n;
	}
	sats_fed_t got = { 0 };
	sats_feed_end(f, ok ? &got : NULL);
	free(b);
	if (!ok)
		return ESP_FAIL;
	if (!got.sets)
		return web_refuse(r, "400 Bad Request", got.ahead ? "These are dated after the radio's own date: is its time right?" : got.refused ?
				  "The elements in that don't add up: was all of it copied?" :
				  "There are no elements in that: they are two lines of 69 characters for each satellite");
	char t[80];
	snprintf(t, sizeof(t), "{\"ok\":true,\"sets\":%d,\"changed\":%d,\"left\":%d}", got.sets, got.changed, got.left);
	ui_dirty_from_task();
	return web_send_json(r, t);
}
#endif

static esp_err_t h_time(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	char ms[24];
	if (!query(r, "ms", ms, sizeof(ms)))
		return web_refuse(r, "400 Bad Request", "No time");
	bool used = app_time_from_phone(strtoull(ms, NULL, 10));
	return web_send_json(r, used ? "{\"ok\":true,\"used\":true}" : "{\"ok\":true,\"used\":false}");
}

// ---- CW ----------------------------------------------------------------------------------------------------------
static bool cw_by_page;		// CW mode was turned on from the page: it goes off with the Wi-Fi

static esp_err_t h_cw(httpd_req_t *r)
{
	web_hit();
	char since[16] = "0";
	(void)query(r, "since", since, sizeof(since));
	char *buf = malloc(8192);
	if (!buf)
		return httpd_resp_send_500(r);
	size_t n = cw_json(buf, 8192, (uint32_t)strtoul(since, NULL, 10), hw_ms());
	esp_err_t e = n ? web_send_json(r, buf) : httpd_resp_send_500(r);
	free(buf);
	return e;
}

static esp_err_t h_cw_on(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	char v[4] = "";
	if (!query(r, "on", v, sizeof(v)))
		return web_refuse(r, "400 Bad Request", "On or off?");
	bool want = v[0] == '1';
	if (want && (!S.radio_on || !R.present))
		return web_refuse(r, "409 Conflict", "The radio is off");
	if (want && R.wspr_sym)
		return web_refuse(r, "409 Conflict", "A WSPR transmission is going");
	if (want && companion_going())
		return web_refuse(r, "409 Conflict", "A file is still going: stop it first");
	if (!want)
		cw_by_page = false;
	else if (!cw_on())
		cw_by_page = true;	// asked for again while on (a second phone): whoever turned it on still owns it
	cw_mode(want, hw_ms());
	ui_dirty_from_task();
	return web_send_json(r, "{\"ok\":true}");
}

static esp_err_t h_cw_send(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	char text[CW_TEXT_MAX + 2];
	if (r->content_len == 0 || r->content_len > CW_TEXT_MAX)
		return web_refuse(r, "413 Content Too Large", "1 to 120 characters at a time");
	if (!web_body(r, text, r->content_len))
		return ESP_FAIL;
	text[r->content_len] = 0;
	if (!cw_on())
		return web_refuse(r, "409 Conflict", "Turn CW mode on first");
	if (!cw_send_text(text))
		return web_refuse(r, "400 Bad Request", "Morse has no code for something in that, or too much is waiting");
	return web_send_json(r, "{\"ok\":true}");
}

static esp_err_t h_cw_stop(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	cw_stop_sending();
	return web_send_json(r, "{\"ok\":true}");
}

static esp_err_t h_cw_set(httpd_req_t *r)
{
	static const char *const keys[] = { "wpm", "mhz", "power", "over" };
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	char v[16], why_not[64];
	cw_cfg_t before = CW;
	for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (!query(r, keys[i], v, sizeof(v)))
			continue;
		if (!cw_set(keys[i], v, why_not, sizeof(why_not))) {
			CW = before;
			return web_refuse(r, "400 Bad Request", why_not);
		}
	}
	cw_save();
	ui_dirty_from_task();
	return web_send_json(r, "{\"ok\":true}");
}

#if HAS_WSPR
// The WSPR beacon's settings: whichever are in the query. All are checked before any is kept
static esp_err_t h_wspr(httpd_req_t *r)
{
	static const char *const keys[] = { "every", "audio", "power", "drift", "loc" };
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	char v[16], why_not[64];
	wspr_cfg_t before = W;
	for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (!query(r, keys[i], v, sizeof(v)))
			continue;
		if (!wspr_set(keys[i], v, why_not, sizeof(why_not))) {
			W = before;
			return web_refuse(r, "400 Bad Request", why_not);
		}
	}
	wspr_save();
	ui_dirty_from_task();
	return web_send_json(r, "{\"ok\":true}");
}

static esp_err_t h_wspr_once(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	wspr_once();
	return web_send_json(r, "{\"ok\":true}");
}

static esp_err_t h_wspr_stop(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	wspr_stop();
	return web_send_json(r, "{\"ok\":true}");
}
#endif

static esp_err_t h_other(httpd_req_t *r)
{
	// a phone's captive-portal check, or any other address: to the page
	web_hit();
	httpd_resp_set_status(r, "302 Found");
	httpd_resp_set_hdr(r, "Location", "http://" WEB_IP "/");
	httpd_resp_set_hdr(r, "Cache-Control", "no-store");
	return httpd_resp_send(r, NULL, 0);
}

// ---- On and off ---------------------------------------------------------------------------------------------------
bool web_start(const char *password)
{
	if (on)
		return true;
	if (strlen(password) < 8)
		return false;
	if (!inited) {
		esp_netif_init();
		esp_event_loop_create_default();
		esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
		inited = true;
	}
	if (S.call[0]) {
		snprintf(ssid, sizeof(ssid), "Tropo-%s", S.call);
	} else {
		uint8_t mac[6] = { 0 };
#if KD_TDP4
		esp_read_mac(mac, ESP_MAC_BASE);	// its Wi-Fi is another chip's: this one has no address for it
#else
		esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
#endif
		snprintf(ssid, sizeof(ssid), "Tropo-%02X%02X", mac[4], mac[5]);
	}
	netif = esp_netif_create_default_wifi_ap();
	wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
	if (!netif || esp_wifi_init(&cfg) != ESP_OK) {
		ESP_LOGW(TAG, "Wi-Fi didn't start");
		if (netif)
			esp_netif_destroy_default_wifi(netif);
		netif = NULL;
		return false;
	}
	esp_wifi_set_storage(WIFI_STORAGE_RAM);
	wifi_config_t wc;
	memset(&wc, 0, sizeof(wc));
	snprintf((char *)wc.ap.ssid, sizeof(wc.ap.ssid), "%s", ssid);
	wc.ap.ssid_len = (uint8_t)strlen(ssid);
	snprintf((char *)wc.ap.password, sizeof(wc.ap.password), "%s", password);
	wc.ap.channel = 6;
	wc.ap.max_connection = 2;
	wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
	esp_wifi_set_mode(WIFI_MODE_AP);
	esp_wifi_set_config(WIFI_IF_AP, &wc);
	if (esp_wifi_start() != ESP_OK) {
		esp_wifi_deinit();
		esp_netif_destroy_default_wifi(netif);
		netif = NULL;
		return false;
	}
	httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
	hc.uri_match_fn = httpd_uri_match_wildcard;
	hc.max_uri_handlers = 24;
	hc.stack_size = 8192;
	hc.lru_purge_enable = true;
	hc.recv_wait_timeout = 10;	// a file coming up from a phone at the edge of the Wi-Fi
	if (httpd_start(&httpd, &hc) == ESP_OK) {
#if KD_TBEAM1W
		tb_web_pages(httpd);	// its settings page has "/"
#else
		static const httpd_uri_t root = { .uri = "/", .method = HTTP_GET, .handler = h_app };
		httpd_register_uri_handler(httpd, &root);
#endif
		static const httpd_uri_t u[] = {
			{ .uri = "/app", .method = HTTP_GET, .handler = h_app },
			{ .uri = "/api/app", .method = HTTP_GET, .handler = h_state },
			{ .uri = "/api/app/file", .method = HTTP_POST, .handler = h_file },
			{ .uri = "/api/app/msg", .method = HTTP_POST, .handler = h_msg },
			{ .uri = "/api/app/cancel", .method = HTTP_POST, .handler = h_cancel },
			{ .uri = "/api/app/get", .method = HTTP_GET, .handler = h_get },
			{ .uri = "/api/app/delete", .method = HTTP_POST, .handler = h_delete },
			{ .uri = "/api/app/time", .method = HTTP_POST, .handler = h_time },
			{ .uri = "/api/cw", .method = HTTP_GET, .handler = h_cw },
			{ .uri = "/api/cw/on", .method = HTTP_POST, .handler = h_cw_on },
			{ .uri = "/api/cw/send", .method = HTTP_POST, .handler = h_cw_send },
			{ .uri = "/api/cw/stop", .method = HTTP_POST, .handler = h_cw_stop },
			{ .uri = "/api/cw/set", .method = HTTP_POST, .handler = h_cw_set },
#if HAS_WSPR
			{ .uri = "/api/wspr", .method = HTTP_POST, .handler = h_wspr },
			{ .uri = "/api/wspr/once", .method = HTTP_POST, .handler = h_wspr_once },
			{ .uri = "/api/wspr/stop", .method = HTTP_POST, .handler = h_wspr_stop },
#endif
#if KD_TDP4
			{ .uri = "/api/app/photos", .method = HTTP_GET, .handler = h_photos },
			{ .uri = "/api/app/photo", .method = HTTP_GET, .handler = h_photo },
			{ .uri = "/api/app/photo/delete", .method = HTTP_POST, .handler = h_photo_delete },
			{ .uri = "/api/app/sats", .method = HTTP_POST, .handler = h_sats },
#endif
			{ .uri = "/*", .method = HTTP_GET, .handler = h_other },	// the last: whatever nothing above took
		};
		for (unsigned i = 0; i < sizeof(u) / sizeof(u[0]); i++)
			httpd_register_uri_handler(httpd, &u[i]);
	}
	dns_run = true;
	dns_alive = true;
	if (xTaskCreate(dns_task, "dns", 3072, NULL, 4, NULL) != pdPASS)
		dns_alive = false;
	clients = 0;
	last_ms = hw_ms();
	on = true;
	ESP_LOGI(TAG, "on: %s", ssid);
	return true;
}

void web_stop(void)
{
	if (!on)
		return;
	on = false;
	dns_run = false;
	for (int i = 0; i < 20 && dns_alive; i++)
		hw_delay_ms(50);	// its socket times out every half second
	if (httpd) {
		httpd_stop(httpd);
		httpd = NULL;
	}
	esp_wifi_stop();
	esp_wifi_deinit();
	if (netif) {
		esp_netif_destroy_default_wifi(netif);
		netif = NULL;
	}
	clients = 0;
	if (cw_by_page) {	// nobody can hear the page's CW any more: back to the link
		cw_by_page = false;
		cw_mode(false, hw_ms());
	}
	ESP_LOGI(TAG, "off");
}
