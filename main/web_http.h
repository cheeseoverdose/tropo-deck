// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// What web.c shares with a board's own pages (the T-Beam's settings page, tbeam/tb_web.c). ESP-IDF only.
#ifndef WEB_HTTP_H
#define WEB_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include "esp_http_server.h"

void web_hit(void);					// a request came: the Wi-Fi stays on WEB_MIN more minutes
esp_err_t web_send_json(httpd_req_t *r, const char *s);	// s as the answer, never cached
// An answer of {"ok":false,"error":"..."} with an HTTP status ("400 Bad Request"); msg has no quotes in it
esp_err_t web_refuse(httpd_req_t *r, const char *status, const char *msg);
// A request that changes something has to come from one of the radio's own pages: the header X-Tropo: 1, which
// another site's page in the phone's browser can't add. False: refused, and answered
bool web_from_page(httpd_req_t *r);
// The request's body, len bytes of it, into buf. False: the phone went away
bool web_body(httpd_req_t *r, char *buf, size_t len);

#if KD_TBEAM1W
// The T-Beam's settings page and its API (tbeam/tb_web.c); it has "/"
void tb_web_pages(httpd_handle_t h);
#endif

#endif
