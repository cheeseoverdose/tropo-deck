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
// A file's name as the link carries it and a card keeps it: at most INBOX_NAME printable ASCII characters, none of a
// path's or that a FAT card won't take, nothing hidden; a long name keeps its ending (".jpg"). "file" for one with
// nothing usable in it. Returns its length
unsigned inbox_safe_name(const char *name, char out[INBOX_NAME + 1]);

// A file (TL_PT_FILE: version 1, the name's length, the name, the content's CRC-32 little endian, the content).
// To send one: inbox_file_begin writes the message's first bytes for name into msg (INBOX_HEAD_MAX at most) and
// returns their number; the content goes straight after them; inbox_file_end then fills in its CRC
#define INBOX_HEAD_MAX	(6u + INBOX_NAME)
uint32_t inbox_file_begin(const char *name, uint8_t *msg);
void inbox_file_end(uint8_t *msg, uint32_t content_len);
// A file message that came, taken apart: its name (made safe, as inbox_file keeps it), where its content is in data
// and how long. False: not a file message this version reads, or its content isn't what its CRC says
bool inbox_file_parse(const uint8_t *data, uint32_t len, char name[INBOX_NAME + 1], const uint8_t **body, uint32_t *size);

// What is in inbox/ under root: names in order, with their sizes. Returns how many (max at most)
typedef struct {
	char name[INBOX_NAME + 8];	// a number may stand before a name that was there already
	uint32_t size;
} inbox_ent_t;
int inbox_list(const char *root, inbox_ent_t *ents, int max);
// The path of name in inbox/ under root. False: not a name a file there can have
bool inbox_path(const char *root, const char *name, char *path, unsigned max);

// A file that came:
// root: the folder files are kept under, or NULL (nowhere); where: what the line calls it ("card", "radio").
// True when it is kept: path (of max bytes) then has where
bool inbox_file(const char *src, const uint8_t *data, uint32_t len, const char *root, const char *where,
		inbox_note_fn note, void *ctx, char *path, unsigned max);
// Bytes kept in inbox/ under root as name, which is one that inbox_safe_name has made; with one of that name there already, as
// "1-name". path (of max bytes): where. False: they couldn't be written
bool inbox_keep(const char *root, const char *name, const uint8_t *body, uint32_t size, char *path, unsigned max);
uint32_t inbox_crc32(const uint8_t *p, uint32_t n);

#endif
