// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo Chat's way over the network (chat.h has the board): its packets, to everybody on it or to one, and its photos, which
// are fetched from whoever has them. A task of its own (chatnet_start) does nothing else; on a computer the tests call the step
#ifndef CHATNET_H
#define CHATNET_H

#include "chat.h"

// up: whether the radio is on a network now, asked over and over. busy: a photo is coming or going, so it isn't to be left now
void chatnet_start(const chat_cfg_t *c, bool (*up)(void));	// c->send is this one's own
bool chatnet_busy(void);
void chatnet_step(uint32_t most_ms);	// one round: what is due goes out, and what comes within that long is taken
#ifndef ESP_PLATFORM
extern const char *chatnet_at;		// for the tests: the address it is at, and the one that is everybody
extern const char *chatnet_all;
extern uint16_t chatnet_port;
#endif

#endif
