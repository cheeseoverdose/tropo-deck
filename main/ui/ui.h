// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Screens on a stack, the status bar, lists, editors and pickers. Keys come from hw_key(), and mean the same on every
// screen: the trackball moves, its press (or Enter) is OK, Backspace goes back, and $ (or the ball held) opens the menu of
// everything that can be done there. What the keys do now is along the bottom, always. A T-Deck with a touch screen takes
// fingers too: a tap on that bar is that key, one on a row picks it and the next is OK, and the map is dragged.
#ifndef UI_H
#define UI_H

#include <stdint.h>
#include <stdbool.h>
#include "gfx.h"
#include "hw.h"

#define UI_BAR 16		// the status bar's height
#define UI_FOOT 18		// ... and the bar's along the bottom, which says what the keys do
#define UI_END (LCD_H - UI_FOOT)	// where a screen's own part ends
#define UI_ROW 20		// a list row's height

typedef struct screen screen_t;

// What can be done on a screen now. The bar along the bottom has those with a label, from the left, as far as there is room; the
// menu ($) has them all, with their keys, and does the one that is picked. key is what the screen's key() is given for it
typedef struct {
	int key;
	const char *label;		// on the bar, in a word or two. NULL: only in the menu
	const char *more;		// in the menu, in full. NULL: as on the bar. "": only on the bar
} ui_act_t;
#define UI_ACTS 16
enum { UI_UD = 0x200, UI_LR };		// drawn as the ball rolled up and down, or left and right: said, and not a key
struct screen {
	const char *title;
	void (*enter)(screen_t *s);	// each time it comes to the top
	void (*draw)(screen_t *s);	// the body, below the status bar (or all of it with full)
	bool (*key)(screen_t *s, int k);	// true: handled. Unhandled K_BACK closes the screen
	void (*tick)(screen_t *s);	// four times a second while on top
	int (*acts)(screen_t *s, ui_act_t *a);	// what can be done: up to UI_ACTS of them; returns how many. Backspace needs none
	const char *back;		// what Backspace does, on the bar. NULL: "Back"; "": nothing
	void (*about)(screen_t *s, char *b, size_t n);	// a line or two over the menu: what it is about (optional)
	bool (*touch)(screen_t *s, int how, int x, int y);	// a finger on the screen's own part (UI_TAP, ...). True: handled
	void (*roll)(screen_t *s, int dx, int dy, uint32_t ms);	// the ball, each step of it and when (hw_roll_t): it gives no K_UP and so on there
	void *ctx;
	int sel, top;
	bool full;
};
// A finger: a tap at x, y; held there; or moved by x, y since the last time
enum { UI_TAP, UI_HOLD, UI_DRAG };

void ui_init(void);
void ui_push(screen_t *s);
void ui_pop(void);
screen_t *ui_top(void);
bool ui_is_open(const screen_t *s);	// it is on the stack: on top, or under what is
void ui_home(void);			// back to the bottom screen
void ui_dirty(void);
void ui_toast(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void ui_menu(void);			// the menu of what can be done on the screen that is on top
bool ui_fingers(void);			// there is a touch screen, and it isn't turned off (kept under a key of its own)
void ui_set_fingers(bool on);
// The screen goes out once nothing has been pressed for a while: which of these, kept as that is. What is pressed then puts it on
// again, and does nothing else
#define UI_OFF_N 6
extern const char *const ui_off_names[UI_OFF_N];
int ui_off(void);
void ui_set_off(int i);
bool ui_out(void);
void ui_wake(void);			// on, and for that long again: something has come that is to be seen
void ui_hold(void);			// as if a key had been pressed now, where it is on: a recording is going, a code is to be read
int ui_cap(int x, int y, int key, uint16_t cap, uint16_t ink);	// a key as the bar has it, 14 high: returns its width
int ui_cap_w(int key);
void ui_run_once(void);			// input, ticks and drawing: call often
bool ui_again(void);			// ... and at once: there is another picture to be drawn
// The status bar: drawn by the app (main/status.c)
void app_status_bar(const char *title);

// ---- Lists --------------------------------------------------------------------------------------------------------
enum { ROW_DIM = 1, ROW_HEAD = 2, ROW_WARN = 4, ROW_BIG = 8, ROW_SAYS = 16 };	// (ROW_SAYS: to be read; it can't be picked)
// What OK does on a row, for the bar at the bottom. These three are drawn on the row too: an arrow where another page opens,
// a switch where it is turned on or off (UI_TURN_OFF: it is on now)
extern const char UI_OPEN[], UI_TURN_ON[], UI_TURN_OFF[];
extern const char UI_MENU[];		// ... and what OK does on a screen where it opens the menu itself
typedef struct {
	char label[48];
	char value[40];
	uint8_t flags;
	int key;			// the key that does the same, drawn at the right (0: none)
} row_t;

typedef struct {
	screen_t s;
	int (*count)(void *ctx);
	void (*row)(void *ctx, int i, row_t *r);
	void (*act)(void *ctx, int i);			// OK
	void (*adj)(void *ctx, int i, int dir);		// Left / Right (optional)
	bool (*keyf)(void *ctx, int i, int k);		// other keys (optional)
	void (*header)(void *ctx, int *y);		// drawn above the rows (optional); moves *y down
	const char *(*verb)(void *ctx, int i);		// what OK does there: NULL for nothing (optional: "Choose" for all)
	int (*acts)(void *ctx, int i, ui_act_t *a);	// what else can be done there (optional)
	void *ctx;
	int y0;						// where its first row was drawn last
} list_t;

void list_init(list_t *l, const char *title, int (*count)(void *), void (*row)(void *, int, row_t *),
	       void (*act)(void *, int), void *ctx);
static inline void list_open(list_t *l) { l->s.sel = 0; l->s.top = 0; ui_push(&l->s); }

// ---- Editors and pickers (each a screen of its own) ---------------------------------------------------------------
enum { ED_TEXT, ED_UPPER, ED_NUMBER };
void ui_edit_text(const char *title, const char *init, int maxlen, int mode, void (*done)(const char *, void *), void *ctx);
void ui_edit_hint(const char *hint);	// the next ui_edit_text's line of help, in place of the usual one
void ui_edit_verb(const char *verb);	// ... and what Enter does with it, in a word: "Send" ("Keep" else)
// A number shown with dec decimals (value 1234, dec 1: "123.4"); Up/Down step it, typing replaces it
void ui_edit_num(const char *title, int32_t value, int32_t min, int32_t max, int32_t step, int dec, const char *unit,
		 void (*done)(int32_t, void *), void *ctx);
void ui_pick(const char *title, const char *const *items, int n, int sel, void (*done)(int, void *), void *ctx);
void ui_confirm(const char *question, const char *yes, void (*fn)(void *), void *ctx);
void ui_info(const char *title, const char *text);	// a page of text

// Digits typed on the T-Deck without the symbol key: the letters that carry them (w e r s d f z x c = 1 .. 9)
char ui_digit_of(int k);

#endif
