// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// What the browser keeps for whoever uses it: its settings, the bookmarks, and the pages that were looked at. In the P4's own flash,
// never on the card. (What the sites keep, their cookies, is webtask.c's.)
#ifndef WEBKEEP_H
#define WEBKEEP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { WEB_LIGHT_AS_SCREEN, WEB_LIGHT, WEB_DARK_ALWAYS, WEB_LIGHT_N };
#define WEB_SIZES 6			// how big a page is: so many steps
#define WEB_SEARCHES 3
typedef struct {
	uint16_t version;
	uint8_t no_popups, no_ads, no_pictures;
	uint8_t light;			// WEB_LIGHT_AS_SCREEN ..
	uint8_t size;			// 0 .. WEB_SIZES - 1
	uint8_t search;			// who is asked for what isn't an address
	uint8_t no_past;		// the pages looked at aren't kept
	uint8_t stay;			// cookies are kept when the P4 is switched off
} web_cfg_t;
extern web_cfg_t WEB;
void webkeep_cfg_save(void);

enum { KEPT_MARKS, KEPT_PAST, KEPT_TABS, KEPT_N };	// bookmarks; the pages looked at, the newest first; and those that were up last
typedef struct {
	char *url, *title;		// UTF-8
	uint32_t when;			// seconds since 2000, 0: not known
} web_kept_t;
void webkeep_load(void);		// once: what was kept
int webkeep_n(int which);
const web_kept_t *webkeep_at(int which, int i);
int webkeep_find(int which, const char *url);	// below 0: it isn't there
void webkeep_add(int which, const char *url, const char *title);	// a bookmark goes last, a page that was looked at first
void webkeep_name(int which, int i, const char *title);
void webkeep_drop(int which, int i);
void webkeep_clear(int which);
void webkeep_poll(void);			// from the main loop

#endif
