// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Beam's settings page over the radio's own Wi-Fi (web.c has the Wi-Fi, the server and the companion app):
//   GET  /               the page (tbeam/settings.html, built into the firmware)
//   GET  /api/settings   every setting the page shows, as JSON
//   POST /api/settings   the ones that changed (JSON; the header X-Tropo: 1), through the same checks the buttons
//                        use (tb_set_*); the answer is every setting again, with what was refused
//   GET  /api/status     battery, GPS, the amplifier's temperature, the radio
#include "tb_web.h"
#include "tb_json.h"
#include "tb_settings.h"
#include "web.h"
#include "web_http.h"
#include "app.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "esp_http_server.h"
#include "esp_timer.h"
#include "cJSON.h"

_Static_assert(TB_WIFI_MIN == WEB_MIN, "the Wi-Fi screen's minutes are the server's");
_Static_assert(sizeof(TB_WEB_IP) == sizeof(WEB_IP), "one address");
extern const char page_start[] asm("_binary_settings_html_start");
extern const char page_end[] asm("_binary_settings_html_end");

bool tb_web_start(void)
{
	tb_wifi_pw_make((uint32_t)esp_timer_get_time());
	return web_start(T.wifi_pw);
}
void tb_web_stop(void) { web_stop(); }
bool tb_web_on(void) { return web_on(); }
const char *tb_web_ssid(void) { return web_ssid(); }
int tb_web_clients(void) { return web_clients(); }
uint32_t tb_web_left_s(void) { return web_left_s(); }

static esp_err_t send_json(httpd_req_t *r, cJSON *j)
{
	char *s = cJSON_PrintUnformatted(j);
	cJSON_Delete(j);
	esp_err_t e = web_send_json(r, s ? s : "{}");
	free(s);
	return e;
}

static esp_err_t h_page(httpd_req_t *r)
{
	web_hit();
	httpd_resp_set_type(r, "text/html; charset=utf-8");
	httpd_resp_set_hdr(r, "Cache-Control", "no-store");
	return httpd_resp_send(r, page_start, page_end - page_start - 1);	// EMBED_TXTFILES adds a 0 at the end
}

static esp_err_t h_get_settings(httpd_req_t *r)
{
	web_hit();
	return send_json(r, tb_json_settings());
}

static esp_err_t h_post_settings(httpd_req_t *r)
{
	web_hit();
	if (!web_from_page(r))
		return ESP_OK;
	if (r->content_len == 0 || r->content_len > 4096) {
		httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "No settings, or too much");
		return ESP_FAIL;
	}
	char *body = malloc(r->content_len + 1);
	if (!body)
		return httpd_resp_send_500(r);
	if (!web_body(r, body, r->content_len)) {
		free(body);
		return ESP_FAIL;
	}
	body[r->content_len] = 0;
	cJSON *j = cJSON_Parse(body);
	free(body);
	if (!j) {
		httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Not JSON");
		return ESP_FAIL;
	}
	cJSON *errs = cJSON_CreateArray();
	tb_json_apply(j, errs);
	cJSON_Delete(j);
	ui_dirty_from_task();
	cJSON *out = tb_json_settings();
	cJSON_AddItemToObject(out, "refused", errs);
	return send_json(r, out);
}

static esp_err_t h_status(httpd_req_t *r)
{
	web_hit();
	cJSON *j = tb_json_status();
	cJSON_AddNumberToObject(j, "left_s", web_left_s());
	return send_json(r, j);
}

void tb_web_pages(httpd_handle_t h)
{
	static const httpd_uri_t u[] = {
		{ .uri = "/", .method = HTTP_GET, .handler = h_page },
		{ .uri = "/api/settings", .method = HTTP_GET, .handler = h_get_settings },
		{ .uri = "/api/settings", .method = HTTP_POST, .handler = h_post_settings },
		{ .uri = "/api/status", .method = HTTP_GET, .handler = h_status },
	};
	for (unsigned i = 0; i < sizeof(u) / sizeof(u[0]); i++)
		httpd_register_uri_handler(h, &u[i]);
}
