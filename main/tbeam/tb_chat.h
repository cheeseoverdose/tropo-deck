// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo Chat on the T-Beams (../chatting.h, docs/chat.md): the board, its newest first, one message at a time to read, and the set
// replies or a letter at a time to write one; and the Wi-Fi that it needs (../net.h). The settings page (settings.html) is the easy way to
// give that its password. A photo can't be shown on this screen: it says that there is one
#ifndef TB_CHAT_H
#define TB_CHAT_H

#include <stdbool.h>
#include <stddef.h>

void tb_chat_open(void);
void tb_chat_poll(void);	// from the main loop: the Wi-Fi's too. Something new wakes the screen

#endif
