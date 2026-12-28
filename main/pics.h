// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo Chat's photos on the T-Deck (scr_chat.c): made ready to be shown, each as large as it is wanted, and one from the card packed
// to go on the board. Each takes a second or more, so a task of its own does it, behind the screens; it is there only while
// there is something to do
#ifndef PICS_H
#define PICS_H

#include <stdbool.h>
#include <stdint.h>

enum { PIC_COMING, PIC_HERE, PIC_NONE };
// The photo in this file, as large as goes in room_w x room_h; key: a number of its own. Back come its pixels, *w x *h of them, good
// until the next call from the screens' task; or NULL: it is coming (ui_dirty_from_task says when it is here), or it can't be shown
const uint16_t *pics_get(uint64_t key, const char *path, int room_w, int room_h, int *w, int *h, int *state);
void pics_let_go(void);			// none of them is shown any more: their memory back

// A photo from the card as Tropo Chat takes it (chat.h): upright, a plain JPEG no bigger than that, and nothing in it of when and where
// it was taken, or by whom
bool pics_pack(const char *path);	// begins. False: the last one is being packed still
enum { PACK_NONE, PACK_GOING, PACK_DONE, PACK_FAILED };
int pics_packed(uint8_t **jpg, uint32_t *n, uint16_t *w, uint16_t *h);	// PACK_DONE and PACK_FAILED are said once; *jpg is the caller's to free

bool pics_step(void);			// (on a computer, where there is no task:) one thing of what is to be done. False: there is nothing

#endif
