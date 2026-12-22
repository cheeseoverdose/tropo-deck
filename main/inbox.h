// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Text and files that came over the link (docs/air-link.md 7): another station's computer sends them through its
// radio, as Tropo Pi does through a DM-32UV; the link has put the message together and acknowledged its blocks. A
// text becomes lines for the messages list; a file is checked and kept in inbox/ on the card, or in the radio's own
// flash without one, and a line says where.
#ifndef INBOX_H
#define INBOX_H

#include <stdbool.h>
#include <stdint.h>

#define INBOX_LINE	67	// a line's characters at most (the messages list's)
#define INBOX_LINES	10	// a text's lines at most: the rest is left off
#define INBOX_NAME	60	// a file's name, bytes at most (the link's file message)

// A line for the messages list, from src
typedef void (*inbox_note_fn)(void *ctx, const char *src, const char *line);

// A text (TL_PT_TEXT: UTF-8): its lines, in order. Characters the screens can't draw become '?'
void inbox_text(const char *src, const uint8_t *data, uint32_t len, inbox_note_fn note, void *ctx);
// A file (TL_PT_FILE: version 1, the name's length, the name, the content's CRC-32 little endian, the content).
// root: the folder files are kept under, or NULL (nowhere); where: what the line calls it ("card", "radio").
// True when it is kept: path (of max bytes) then has where
bool inbox_file(const char *src, const uint8_t *data, uint32_t len, const char *root, const char *where,
		inbox_note_fn note, void *ctx, char *path, unsigned max);
uint32_t inbox_crc32(const uint8_t *p, uint32_t n);

#endif
