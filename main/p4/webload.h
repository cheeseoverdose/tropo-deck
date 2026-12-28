// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The browser's engine, brought from its own part of the flash into memory and made ready to run there; and what is done when it does
// what can't be done, or doesn't come back: it is one program among the P4's tasks, and only it is to stop then
#ifndef WEBLOAD_H
#define WEBLOAD_H

#include "webapi.h"

typedef struct {
	const web_engine_t *(*way_in)(const web_host_t *h);
	const void *fonts;
	size_t fonts_n;
} web_loaded_t;
bool webload(web_loaded_t *l, char *why, size_t n);
void webunload(void);

// From the task that is to run it: from now on this is where it goes on if the engine does something that can't be done. NULL: no more
void webload_net(void (*fell)(void));
// From another task: it is taken out of whatever it is at, to go on there. False: it isn't in the engine's own code at the moment (once
// more in a while)
bool webload_break(void);

#endif
