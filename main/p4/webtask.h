// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The browser's own task. It runs the engine (webapi.h), a turn at a time, does what the screens tell it to, and paints the page in
// strips that they put on the glass (webtask_show): moving a page about never waits for it, however long the engine is at it. What the
// engine says is kept here for the screens. When it runs out of memory, falls or hangs, it is closed, and nothing else is.
#ifndef WEBTASK_H
#define WEBTASK_H

#include "webapi.h"

enum { WT_OFF, WT_OPENING, WT_UP, WT_FELL };
typedef struct {
	uint8_t state;			// WT_*
	uint32_t session;		// moves each time it has been brought in anew: it has no page then
	char why[100];			// WT_FELL: in a line
	bool busy;			// a page is coming in
	bool cut;			// it stops short, for want of memory
	int popups;			// so many aren't shown
	int found, of;			// what was looked for: which is shown, of how many
	int w, h;			// the page's size
	uint32_t pages;			// moves with each page that comes up,
	bool ours;			// it is the browser's own, and says why the site has none
	uint32_t goes;			// ... and when it is to be shown from somewhere else:
	int go_x, go_y;
	uint32_t carets;		// moves with the next three
	uint32_t picked;		// moves when a tap has put it there
	bool typing;			// what is typed goes somewhere: there, and what kind of field that is
	int caret_x, caret_y, caret_h;	// (caret_y: its foot)
	char kind[16];
	char title[128], url[1024], status[128];
	char going[1024];		// the page that is on its way, "" when none is, or it is up already
	uint32_t files;			// moves with something that isn't a page: its address, its name and its kind, a line each
	char file[1400];
	int file_n;			// how big it is; 0: not known, -1: it isn't by HTTP
	uint32_t lists;			// moves with a list to choose from (webtask_list)
	bool many;
	uint32_t looked;		// which webtask_look this is the answer to
	web_there_t there;
	uint32_t held, room;		// how much of its memory it has in use, and how much there is
} web_view_t;

typedef struct {
	int w, h;			// the part of the screen the page is in
	int scale;			// web_setup_t's
	uint32_t flags;			// WEB_NO_POPUPS ..
	int way;			// how the screen is held: D_UP ..
	bool night;			// in shades of red
} web_shape_t;

void webtask_start(const web_shape_t *s);	// the engine is brought in, if it isn't there
void webtask_end(void);			// ... and its memory is given back
bool webtask_lend(const void *to, bool on);	// what fetches (webnet.h), for something else than the browser: whether it has it. One at a time, and not while
				// the browser fetches a file. With the browser up it is its own, and stays there
bool webtask_lent(void);		// ... somebody has it: the file that comes isn't the browser's
void webtask_shape(const web_shape_t *s);
void webtask_rest(bool on);		// nobody is looking: a page that is coming in is let come, and that is all
uint32_t webtask_serial(void);		// moves when anything in the view has changed,
void webtask_view(web_view_t *v);
uint32_t webtask_painted(void);		// ... and when some of the page has been painted

void webtask_open(const char *url, bool by_hand);
void webtask_move(int by);		// 0 again, 2 stop
void webtask_tap(int x, int y);		// all places are the page's
uint32_t webtask_look(int x, int y);	// what is there? The answer comes in the view, with this number
void webtask_push(int x, int y, int dx, int dy);
void webtask_key(uint32_t c);
void webtask_choose(int which);
char *webtask_list(void);		// the list to choose from, a line each: to be freed
void webtask_find(const char *what, int way);
void webtask_cookies(int what);

void webtask_seen(int x, int y);	// this much of the page is over the left edge and the top of its part of the screen
// The page, from there on, onto the frame. True: all of it was painted and is as it is now
bool webtask_show(int x, int y, int w, int h, uint16_t paper);

uint32_t webtask_stuck(void);		// how long the engine has been at one thing, ms
void webtask_break(void);		// it is stopped there (called until it is)
bool webtask_give(void);		// from any task: closed, for its memory, unless it is being looked at. False: there was nothing to close
bool webtask_off(void);			// ... and that is done
char *webtask_head(const char *url);	// what went along when that page was asked for: a file is asked for in the same way. To be freed

void webtask_stay(bool on);		// what sites keep here (their cookies) is kept when the P4 is switched off too
void webtask_forget(void);		// all of it, and which sites are only to be had by HTTPS

#ifndef ESP_PLATFORM
void webtask_work(void);		// on a computer the loop is its task: a turn
#endif
#endif
