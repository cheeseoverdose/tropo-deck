// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo Chat (chat.h) on these radios: its start, and what is said about its board on a small screen. The T-Deck's pages are
// scr_chat.c, the T-Beams' tbeam/tb_chat.c. Everything here is in the screens' letters (letters.h)
#ifndef CHATTING_H
#define CHATTING_H

#include "chat.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern const char chat_about[];		// what it is and what it does, for the top of its page

void chatting_start(void);		// once, at the start: its board is there at once, the others when there is a network
// From the main loop. True: somebody else has just written this one, and shown says whether the board is being looked at
bool chatting_poll(bool shown, chat_post_t *news);

void chat_by(char *b, size_t n, const chat_post_t *p);		// "Kiri"; without a name what it was written on: "Tablet"
void chat_when(char *b, size_t n, const chat_post_t *p);	// "14:05", "Tue 14:05", "3 Dec"; "" where it isn't known
void chat_brief(char *b, size_t n, const chat_post_t *p);	// its words on one line, or "A photo"
void chat_here(char *b, size_t n);	// who else is on this Wi-Fi with one: "the Pi, the tablet Kiri". "" when nobody is
bool chat_photo_where(uint64_t id, char *path, size_t n);	// where a message's photo is, or goes (the T-Deck)

#endif
