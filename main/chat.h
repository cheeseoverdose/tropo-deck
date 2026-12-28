// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo Chat (docs/chat.md): one board of short messages, with photos, that every Tropo device on the same Wi-Fi has a copy
// of: a Pi, a tablet, a T-Display P4, a T-Deck, a T-Beam. Nothing of it goes on the air. Tropo Pi's pi/chat.py is the same in
// Python, and says how it works and what the packets look like; host/test_chat.c holds the two against each other.
//
// This is the board and what is said about it, with no network in it (chatnet.c has that): packets are given to chat_heard,
// and chat_step hands out what is to go. Times are Unix time.
#ifndef CHAT_H
#define CHAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CHAT_PORT	48767
#define CHAT_KEEP	100		// the newest: that many on every device, or their digests would never agree
#define CHAT_NAME	24		// bytes of UTF-8 at most, of who wrote it
#define CHAT_TEXT	480		// ... and of what
#define CHAT_PHOTO	(256u * 1024u)	// a photo's bytes at most, a JPEG: a plain one, not progressive
#define CHAT_SIDE	1280		// ... and the dots on its longer side
#define CHAT_PACKET	1024		// room for any packet
#define CHAT_HERE_MS	65000u		// heard so lately: it is on this network now

enum { CHAT_OTHER, CHAT_PI, CHAT_TABLET, CHAT_P4, CHAT_TDECK, CHAT_TBEAM, CHAT_KINDS };
const char *chat_kind(int kind);	// "Pi", "tablet" ..
enum { CHAT_GONE = 1, CHAT_GUESS = 2, CHAT_MINE = 128 };	// a message was taken down; when it was written is a guess; it was written here

typedef struct {
	uint64_t id;
	uint32_t t;
	uint8_t flags, kind;		// CHAT_GONE ..; what it was written on
	uint16_t w, h;			// its photo's size, and how many bytes it has: 0: there is none
	uint32_t bytes, crc;
	char who[CHAT_NAME + 1], on[CHAT_NAME + 1], text[CHAT_TEXT + 1];
} chat_post_t;

typedef struct {
	const char *dir;		// where the board is kept, or NULL: nowhere
	uint8_t kind;			// what this device is
	uint32_t (*time)(void);		// what the time is, 0: not known
	void (*send)(const uint8_t *d, size_t n, uint32_t ip, uint16_t port);	// a packet to one of them, or with ip 0 to everybody
	// where a message's photo is kept: its path. False: nowhere now. NULL: this device doesn't keep them
	bool (*photo)(uint64_t id, char *path, size_t n);
} chat_cfg_t;
void chat_start(const chat_cfg_t *c);	// once, at the start

// ---- The network's side (chatnet.c) ---------------------------------------------------------------------------------
void chat_heard(const uint8_t *d, size_t n, uint32_t ip, uint16_t port);	// a packet that came (ip as it lies in one)
uint32_t chat_step(void);		// what is due goes out, and is written down; milliseconds until the next is
void chat_net(bool on);			// on a network, or off it: then nobody is here any more
bool chat_photo_path(uint64_t id, char *path, size_t n);	// of one that is here, for who asks for it
#define CHAT_ASK 8
typedef struct { uint64_t id; uint32_t bytes; uint32_t ip[CHAT_ASK]; int n; } chat_ask_t;
bool chat_ask(chat_ask_t *a);		// the newest photo that isn't here and is due to be asked for, and who may have it, the likeliest first
bool chat_got(uint64_t id, const uint8_t *d, uint32_t n);	// that photo. d NULL: nobody had it. False: it isn't that one, or can't be kept
void chat_card(int photos);		// another card is in, or none: there is room for so many of them (the newest), and which are here is
					// looked for again

// ---- The screens' side ----------------------------------------------------------------------------------------------
uint32_t chat_serial(void);		// moves with anything that a screen shows
int chat_count(void);			// those that are up
bool chat_get(int i, chat_post_t *p);	// 0 the oldest
bool chat_photo_here(uint64_t id);
int chat_unread(void);
bool chat_newest(chat_post_t *p);	// the newest that somebody else wrote and that wasn't seen here
void chat_read(void);			// all there is has been seen
bool chat_look(void);			// somebody opens the board: the others are asked now for what this one has missed. False: on no network
bool chat_name(char *b, size_t n);	// whose name goes with what is written here. False: none was given
void chat_set_name(const char *name);
// A message, for everybody, with a photo (a JPEG as above) or without. 0: there is nothing in it, or its photo can't be kept
uint64_t chat_post(const char *text, const uint8_t *jpg, uint32_t n, uint16_t w, uint16_t h);
bool chat_down(uint64_t id);		// one that was written here taken down again, everywhere
typedef struct { uint8_t kind; bool same; char name[CHAT_NAME + 1]; } chat_there_t;	// same: its board is as this one's
int chat_there(chat_there_t *t, int max);	// who is on this network now, by kind
bool chat_on(void);			// this one is on a network

// Text as it may be shown and sent: no control characters, nothing at its ends, at most so many bytes, whole characters. lines: new
// lines stay. out may be in
void chat_clean(char *out, const char *in, size_t most, bool lines);
uint64_t chat_digest(void);		// (for the tests)

#endif
