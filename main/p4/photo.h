// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The photos on a T-Display P4: those its camera has taken (photos/ on the card, or in the radio's own flash without
// one) and the JPEG and WebP files other stations have sent (inbox/). What takes long, the card, packing a picture and unpacking
// one, is done a step at a time by a task of its own (photo_work); a screen asks for what it wants each time it is
// drawn, draws what is there, and is drawn again when photo_serial has moved.
#ifndef PHOTO_H
#define PHOTO_H

#include "picture.h"
#include "p4.h"
#include "../inbox.h"
#include <stdio.h>

#define PHOTOS_MAX	1000		// the newest of them; older ones stay on the card
#define PHOTOS_FLASH	30		// without a card the radio keeps this many

enum { PHOTO_OURS, PHOTO_CAME, PHOTO_WENT, PHOTO_CHAT };	// in photos/; in inbox/, from another station; in sent/, as it went through a
						// DM-32UV; in chat/, on Tropo Chat's board (chatscr.c). The last two aren't in the list
typedef struct {
	uint8_t came;			// PHOTO_*
	char name[INBOX_NAME + 8];
} photo_id_t;
typedef struct {
	photo_id_t id;
	uint32_t when;			// by the clock where it was taken: seconds since 2000, 0 when nothing says
	bool known;			// its file has been looked into, so what follows is so
	bool ok;			// ... and it is a picture that can be shown
	uint32_t size;			// bytes
	pic_info_t i;
} photo_t;

void photo_start(void (*wake)(void));	// wake: called when there is something to do for
bool photo_work(void);			// ... this. False: there wasn't
void photo_also(bool (*work)(void));	// something else for the same task, that isn't in a hurry either: true when it did it
void photo_poke(void);			// ... and it has something to do now
void photo_short(bool (*give)(void));	// called by the same task when a picture can't be had for want of memory. True: some was given back
uint32_t photo_serial(void);
void photo_trim(void);			// gives back all the memory it can do without

// ---- The list, newest first ----------------------------------------------------------------------------------------
void photo_look(void);			// there may be others on the card than before
bool photo_listing(void);		// it is still being read
int photo_count(void);
bool photo_get(int i, photo_t *p);
int photo_find(const photo_id_t *id);	// its place, or -1
bool photo_is(const char *name);	// is a file of this name one, by its ending
bool photo_same(const photo_id_t *a, const photo_id_t *b);
// The photo a line in the messages list tells of: inbox_file's "File x.jpg, 123 B: ..." for one that came, photo_line's
// for one that was sent. False: it isn't one
bool photo_of_line(const char *line, photo_id_t *id);
void photo_line(char *line, size_t n, const photo_id_t *id, const char *size);

// Its file, for the phone app: opened where the picture begins, and its bytes from there. small: the small copy in it, if
// it has one, else all of it. NULL: it isn't there
FILE *photo_open(const photo_id_t *id, bool small, uint32_t *n);

// ---- Taking one ----------------------------------------------------------------------------------------------------
typedef struct {
	uint32_t t;			// app_time(), 0: not known
	bool pos;
	int32_t lat, lon;
	int16_t alt;			// PIC_ALT_NONE
	uint8_t turn;			// quarter turns clockwise that make it upright
} shot_t;
bool photo_take(const shot_t *s);	// the camera's newest picture. False: the last one isn't saved yet, or there is none
enum { SHOT_NONE, SHOT_SAVING, SHOT_SAVED, SHOT_FAILED };
int photo_taken(photo_id_t *id, char *why, size_t n);	// what became of the last one

// ---- One that was heard ------------------------------------------------------------------------------------------
// Slow scan TV that came through a DM-32UV: w x h of red, green and blue bytes from malloc, which are freed here. how: the
// mode, for its name; t: app_time(). It is packed and kept in inbox/, with what other stations send. False: too many wait
bool photo_heard(uint8_t *rgb, int w, int h, const char *how, uint32_t t);
int photo_heards(photo_id_t *id);	// how many have been kept since the start, and the last of them
int photo_heard_lost(void);		// ... and how many couldn't be: no room for them

// ---- Showing them --------------------------------------------------------------------------------------------------
enum { PIC_COMING, PIC_HERE, PIC_NONE };
typedef void (*photo_got_t)(void *ctx, const uint16_t *px, int w, int h);	// draws it, there and then
// A small one: it fits in w x h, or with fill is its middle, just that big
int photo_thumb(const photo_id_t *id, int w, int h, bool fill, photo_got_t got, void *ctx);
// One big, turned by so many quarters more than makes it upright: first roughly, then sharp. NULL: no more of it
void photo_view(const photo_id_t *id, int w, int h, uint8_t turn);
int photo_view_draw(photo_got_t got, void *ctx);

// ---- Sending one ---------------------------------------------------------------------------------------------------
// It is packed at each of up to four sizes, the biggest first. bytes 0: not yet. place: with when, where and by whom
#define PHOTO_PACKS 4
typedef struct { uint16_t w, h; uint32_t bytes; } photo_pack_t;
int photo_packs(const photo_id_t *id, bool place, photo_pack_t p[PHOTO_PACKS]);	// how many: 0 not known yet, -1 it can't be
void photo_packs_done(void);
int photo_send(int k, const char *to, int *job);	// as companion_send_file: COMP_OK and the send's number, or why not

// As a WebP of at most so many bytes, from malloc, as big (widest at the most) and as good as that lets it be: for data through a
// DM-32UV. It takes seconds: only the task that writes the photos may call it (from a photo_also). place: with when, where and by
// whom. name: what to call it. NULL: it can't be
uint8_t *photo_fit(const photo_id_t *id, uint32_t most, int widest, bool place, size_t *n, int *w, int *h, char *name, size_t max);
// As a JPEG of at most so many bytes, and side dots on its longer side, from malloc: upright, and with nothing in it of when, where and by
// whom. For Tropo Chat (../chat.h). It takes a second or two: as photo_fit, only for the task that writes the photos. NULL: it can't be
uint8_t *photo_jpeg(const photo_id_t *id, uint32_t most, int side, size_t *n, int *w, int *h);
// Where a picture that has been sent like that is kept, in the P4's own flash whatever card is in; false: nowhere
bool photo_went_path(const char *name, char *p, size_t n);

// Its middle, w x h of red, green and blue bytes, with a line of text on it: for SSTV. NULL: not ready. id NULL: done
const uint8_t *photo_tv(const photo_id_t *id, int w, int h, const char *text);

// ---- Changing them -------------------------------------------------------------------------------------------------
void photo_turn(const photo_id_t *id);	// a quarter clockwise, in its file: a JPEG's
bool photo_turns(const photo_id_t *id);
bool photo_delete(const photo_id_t *id);

#endif
