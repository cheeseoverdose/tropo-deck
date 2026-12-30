// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// What the browser's engine asks for, fetched (webapi.h: ask, got, drop): HTTP and HTTPS by a few tasks of its own, and
// what a site may have the P4 do. HTTPS is tried first wherever a site may have it; a site that has once said that it is
// only to be had that way isn't had in any other; a page from outside gets nothing from the network the P4 is on itself.
#ifndef WEBNET_H
#define WEBNET_H

#include "webapi.h"
#include "webwire.h"

void webnet_start(const char *agent);	// what it calls itself to the sites
void webnet_stop(void);			// everything is dropped and hung up. Its tasks stay, with nothing to do
void webnet_leave(void);		// ... but for a file that is being saved: that goes on until webnet_stop
int webnet_ask(const web_ask_t *a);
int webnet_got(int id, web_got_t *g);
void webnet_drop(int id);

void webnet_by_hand(const char *url);	// the user gave this address: it may be in the P4's own network
void webnet_shown(const char *url);	// this page is up now
bool webnet_bad(const char *url, char *why, size_t n);	// that site's certificate was turned down, and why
void webnet_excuse(const char *url);	// ... and is taken all the same, that one, until webnet_stop
// How private what came from that address was
enum { SAFE_NOT, SAFE_YES, SAFE_EXCUSED };
typedef struct {
	uint8_t how;			// SAFE_*
	char owner[64], by[64];		// whose the certificate is, and who vouches for it
	int64_t until;
} web_safe_t;
void webnet_safe(const char *url, web_safe_t *s);

// The sites that are only to be had by HTTPS, as they are kept between times
int webnet_strict(void *b, int max);	// how many bytes they take
void webnet_strict_load(const void *b, int n);
void webnet_strict_forget(void);

// Something to be kept as a file
enum { SAVE_NONE, SAVE_GOING, SAVE_DONE, SAVE_BROKE };
typedef struct {
	uint8_t state;			// SAVE_*
	char name[80];
	uint32_t have, all;		// bytes; all 0: not known
	char why[96];
} web_save_t;
bool webnet_save(const char *url, const char *head, const char *path, const char *name);	// path: where it goes. False: one is going already
void webnet_saving(web_save_t *s);
void webnet_save_stop(void);		// ... and what there is of it is thrown away; or, once it is over, forgotten

int64_t webnet_utc(void);		// (webtask.c: seconds since 1970, 0: not known)

#endif
