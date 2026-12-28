// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What sites have the browser remember (cookies.c)
#ifndef FRONT_COOKIES_H
#define FRONT_COOKIES_H

#include <stdbool.h>

// What a site says ("Set-Cookie:" without that word). host in small letters
void cookies_take(const char *line, bool https, const char *host, const char *path);
// What goes with what is asked of it, "a=1; b=2", to be freed; NULL: nothing. same: it is asked from a page of the same site, or typed in.
// safe: it only asks for something (GET)
char *cookies_give(bool https, const char *host, const char *path, bool same, bool safe);
void cookies_forget(const char *host);	// all that host would be given. NULL: every one there is
void cookies_start(void);		// those that the P4 has kept
void cookies_keep(bool now);		// hands over what is new, if there is; now: or else when it has been a while
void cookies_end(void);

#endif
