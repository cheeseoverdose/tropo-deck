// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// What the web browser's engine and the P4 say to each other. The engine is a program of its own (browser/README.md): it is
// built by itself, kept by itself in the P4's flash, and loaded into memory when the browser is opened. It and the P4's own
// program know nothing of each other but this file. All of it is called from one task, the browser's own.
#ifndef WEBAPI_H
#define WEBAPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WEB_API 2

// ---- What the P4 does for the engine ---------------------------------------------------------------------------------
// Something to be fetched by HTTP or HTTPS
enum { WEB_FOR_PAGE, WEB_FOR_PART };	// what it is for: the page itself, or something in one
typedef struct {
	const char *url;
	const char *head;		// the header's lines that go with it, "Name: value\r\n" each
	const char *site;		// the page it is for, or NULL when it is the page
	const uint8_t *body;		// what is posted; NULL: nothing is, it is a GET
	uint32_t body_n;
	const char *body_type;
	uint8_t what;			// WEB_FOR_*
} web_ask_t;
enum { WEB_WAIT, WEB_HEAD, WEB_BODY, WEB_END, WEB_FAILED };
enum { WEB_NO_NET = 1, WEB_NO_HOST, WEB_NO_ANSWER, WEB_BAD_CERT, WEB_BLOCKED, WEB_TOO_BIG, WEB_BROKEN };	// how it failed
typedef struct {
	int status;			// with WEB_HEAD: 200, 404 ..
	const char *head;		// ... and its header's lines, each ended by a 0, the last by two
	const uint8_t *b;		// with WEB_BODY: some of it, unpacked; the engine's until it asks again
	uint32_t n;
	int fault;			// with WEB_FAILED: WEB_NO_NET ..
	const char *why;		// ... and in words
} web_got_t;

// News of the page (say)
enum {
	WEB_SAY_BUSY = 1,		// a: it is being fetched or laid out (1), or that is over (0)
	WEB_SAY_TITLE,			// text
	WEB_SAY_URL,			// text
	WEB_SAY_SIZE,			// a, b: how wide and high the page is now, in the screen's pixels
	WEB_SAY_DRAW,			// what was drawn from a down to b isn't so any more
	WEB_SAY_GOTO,			// a, b: the place on the page to be shown
	WEB_SAY_STATUS,			// text: a link's address, how far it has got
	WEB_SAY_CARET,			// where what is typed goes. a: how far along (the lower 16 bits), and how tall it is (the upper); below 0: nowhere, no
					// keyboard. b: how far down its foot is. text: what kind of field it is:
					// "password", "textarea", or as the page has it, "email", "tel", "number" .., or ""
	WEB_SAY_FILE,			// text: something that isn't a page, to be kept: its address, its name and its kind, a line each (the last two
					// may be missing). a: how big it is, 0 not known, -1: it is another kind of address, "mailto:" ..
	WEB_SAY_LOG,			// text: for whoever is looking for a fault
	WEB_SAY_SCRIPT,			// text: what a script says in a box of its own
	WEB_SAY_FOUND,			// a, b: which of what was looked for is shown, from 1, and how many there are
	WEB_SAY_POPUPS,			// a: how many things that came up over the page aren't shown (WEB_NO_POPUPS)
	WEB_SAY_CUT,			// a: the page that is shown now was too long for the memory, and stops short (1), or is whole (0).
					// b: 1: it isn't the site's at all: it says why there is none
	WEB_SAY_CHOICES,		// text: a list to choose from, a line each, '*' before what is chosen now and ' ' before the rest. a: more than one can be
};

typedef struct {
	uint32_t version;		// WEB_API
	uint32_t (*ms)(void);
	int64_t (*utc)(void);		// seconds since 1970; 0: not known
	uint32_t (*random)(void);
	void (*say)(int what, int a, int b, const char *text);
	int (*ask)(const web_ask_t *a);	// begins to fetch it: its number, or 0 when it won't be, with why in the next line
	int (*got)(int id, web_got_t *g);	// WEB_WAIT ..: what has come of it since
	void (*drop)(int id);		// it isn't wanted any more, or has been read to its end
	// Small files of the browser's own. "cookies" may be kept for good; "session" is to be forgotten when the P4 is switched off
	int (*load)(const char *name, void *b, int max);	// how big it is, and as much of it as there is room for. Below 0: there is none
	bool (*keep)(const char *name, const void *b, int n);
	void (*stop)(const char *why) __attribute__((noreturn));	// it can't go on: it is closed, and its memory given back
} web_host_t;

// ---- What the engine does for the P4 ---------------------------------------------------------------------------------
enum { WEB_SCRIPTS = 1, WEB_NO_POPUPS = 2, WEB_NO_ADS = 4, WEB_NO_PICTURES = 8, WEB_DARK = 16, WEB_TRACKED = 32 };
typedef struct {
	int w, h;			// the part of the screen a page is seen in
	int scale;			// how many hundredths of a screen's pixel the web's pixel is: 150
	uint32_t flags;			// WEB_SCRIPTS ..
	void *mem;			// memory that is the engine's until it is closed,
	size_t mem_n;			// ... all it has
	const void *fonts;		// what it draws its letters from (browser/README.md)
	size_t fonts_n;
	const char *agent;		// what it calls itself to the sites
} web_setup_t;
enum { WEB_TAP, WEB_HOLD, WEB_DRAG };
typedef struct {
	char link[1024];		// where a link there goes, "" when there is none
	char picture[1024];		// ... the address of a picture there
	bool field;			// something is typed there
	uint8_t moves;			// what is there can be moved on by itself (push): 1 sideways, 2 up and down
} web_there_t;
typedef struct {
	uint32_t version;		// WEB_API
	bool (*start)(const web_setup_t *s);
	uint32_t (*turn)(void);		// a turn of its loop: how long it may be left alone after it, ms
	void (*change)(const web_setup_t *s);	// w, h, scale and flags as they are to be now
	void (*open)(const char *url, bool by_hand);	// by_hand: the user gave it; or else it was found on another site's page
	void (*move)(int by);		// back (-1), on (1), again (0), stop (2)
	int (*can)(void);		// which of those there is something for: 1 back, 2 on
	void (*seen)(int x, int y);	// what is at the top left of the screen
	bool (*draw)(int y, int h, uint16_t *px, int stride);	// so many rows of the page from y on, w wide, in the screen's colors. False: there is none yet
	void (*tap)(int x, int y);
	void (*there)(int x, int y, web_there_t *t);
	bool (*key)(uint32_t c);	// typed: a letter, or WEB_KEY_*
	void (*choose)(int which);	// from the last list there was (WEB_SAY_CHOICES), the first is 0
	bool (*push)(int x, int y, int dx, int dy);	// moves on by so much what is at that place, if it can be by itself. false: it is for the page to move
	void (*find)(const char *what, int way);	// ... on the page (WEB_SAY_FOUND). way: 0 from the top, 1 the next, -1 the one before. NULL: no more
	void (*cookies)(int what);	// 0: forget them all, 1: those of the site that is shown
	void (*memory)(uint32_t *held, uint32_t *most);	// how much of its memory is in use, and the most there has been, bytes
	void (*end)(void);
} web_engine_t;
enum { WEB_KEY_BACK = 8, WEB_KEY_ENTER = 10, WEB_KEY_TAB = 9, WEB_KEY_LEFT = 0x110001, WEB_KEY_RIGHT, WEB_KEY_UP, WEB_KEY_DOWN, WEB_KEY_HOME, WEB_KEY_END,
       WEB_KEY_CLEAR };

// The engine's one way in
const web_engine_t *web_engine(const web_host_t *h);

#endif
