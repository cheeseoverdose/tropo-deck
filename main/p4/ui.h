// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Display P4's touch screens: a stack of them over five tabs, rows and buttons a finger can hit, sheets that
// come up from the bottom, and a keyboard (keys.c). A screen draws itself whole, top to bottom, each time something
// on it changes; what it draws with the calls below also says where a finger does what (zones), so what is seen and
// what is pressed can't come apart. Everything here runs on the screens' task.
#ifndef P4_UI_H
#define P4_UI_H

#include "draw.h"
#include "p4.h"

#define UI_STATUS	56		// the bar at the very top: the time, the GPS, the radio, the battery
#define UI_TITLE	ui_title_h	// a screen's own bar under it: 84
#define UI_TABS		112		// the five tabs at the bottom
#define UI_BODY_Y	(UI_STATUS + UI_TITLE)
#define UI_SIDE		20		// the edge kept clear at both sides
#define UI_W		ui_col_w	// how wide what is drawn is: 500
#define UI_MID		(UI_SIDE + UI_W / 2)
// Held sideways the screen is as wide as two of its columns and less than half as high, so two pieces of a page are up
// beside each other, as in a book (ui_pane). Each is drawn as if it were the only one, from UI_SIDE on; the bar over
// them is lower, and beside an app's tabs a column is a little narrower. face() in ui.c sets both
extern int ui_title_h, ui_col_w;
// The TFT's glass has a hole for a camera at the top, in the middle: some 40 pixels across at about 270, 44. Nothing
// that has to be read is drawn between these two in the bar at the very top
#define UI_HOLE_X0	236
#define UI_HOLE_X1	306
// Held sideways that hole is at one end of the screen, half way down it: this much there is kept clear of what is read or pressed
#define UI_HOLE_END	60
#define UI_RAIL		128		// ... and the tabs are down its other end, this wide: at the radio's foot, as when it is upright

enum { TAB_HOME, TAB_MAP, TAB_NAV, TAB_MSG, TAB_STA, TAB_N };

// A finger on what no zone took (the map, the keyboard): what it did
enum { TOUCH_DOWN, TOUCH_MOVE, TOUCH_UP };

enum {
	SCR_PLAIN = 1,			// it lays itself out: nothing scrolls
	SCR_FULL = 2,			// no title bar: the body starts under the status bar
	SCR_NOTABS = 4,			// no tabs under it
	SCR_AWAKE = 8,			// the screen doesn't go to sleep while it is up
	SCR_STAYS = 16,			// it doesn't turn while it is up, however the radio is held (the compass being calibrated)
	SCR_ARROWS = 32,		// the keyboard's arrows move what it shows: nothing on it is marked until they are asked to (ui_mark)
	SCR_WIDE = 64,			// held sideways it is one column across the screen, not two beside each other: for long lines
	SCR_LINGERS = 128,		// the screen stays on for UI_LINGER_MS over it, if its own time is shorter
};

typedef struct scr scr_t;
struct scr {
	const char *title;
	void (*ready)(scr_t *s);				// before draw: what can be done without a frame to draw in, as one may
								// have to be waited for until it is off the glass
	void (*draw)(scr_t *s);
	void (*tap)(scr_t *s, int id, int arg);
	void (*hold)(scr_t *s, int id, int arg);		// a Z_HOLD zone, held for half a second
	void (*press)(scr_t *s, int id, int arg, bool down);	// a Z_RAW zone: the finger went down, or came up
	void (*slide)(scr_t *s, int id, int v, bool done);	// a slider moved; done: let go
	bool (*touch)(scr_t *s, int finger, int ev, int x, int y, uint32_t ms);	// on TOUCH_DOWN false: not wanted
	void (*tick)(scr_t *s);					// every pass of the loop while it is on top
	void (*show)(scr_t *s);					// it comes on top: opened, or come back to
	void (*close)(scr_t *s);				// it is gone
	bool (*back)(scr_t *s);					// true: dealt with, it stays
	bool (*button)(scr_t *s);				// the side button, as it goes down. True: it had a use for it (else:
								// sleep, once it is let go)
	bool (*key)(scr_t *s, const hw_key_t *k);		// LilyGO's keyboard: a key went down or came up, with no sheet
								// over it. True: it had a use for it (else what they always do, below);
								// for one that is held and comes again it asks itself for what is to be drawn
	uint8_t act[2];			// icons at the right of its title (0: none), tapped as UI_ACT0 and UI_ACT1
	uint8_t flags;			// SCR_*
	int foot_h;			// a strip kept at the bottom, over the tabs, that doesn't scroll: this tall,
	void (*foot)(scr_t *s, int y);	// ... drawn by this
	int low;			// how much of its body's foot is a bar that it draws itself: short messages stand above that
	float scroll;			// how far down its body is, pixels (past its end: to its end)
	int content;			// ... of this much
};
#define UI_LINGER_MS 180000u
enum { UI_ACT0 = 9000, UI_ACT1 = 9001 };

void ui_start(scr_t *const roots[TAB_N]);
bool ui_loop(void);			// one pass: fingers, ticks, a picture when one is due. True: something is moving
void ui_tab(int tab);			// to a tab's own screen; everything over it closes
int ui_tab_now(void);

// ---- Apps ---------------------------------------------------------------------------------------------------------
// The tabs at the bottom are one app's. ui_start's five are the first app, Tropo complete, and the only one until
// ui_app puts another's in their place: the same screens can then be another app's tabs, or come up over them
typedef struct {
	const char *name;		// under its icon
	uint8_t icon;
	scr_t *root;
} ui_tabdef_t;
typedef struct {
	const char *name;
	const ui_tabdef_t *tabs;
	int n;				// 1 to TAB_N
	bool apps;			// a button at the left of its tabs that goes to the apps (ui_apps_hook)
	void (*badges)(int n[TAB_N]);	// how many new things each tab has, or NULL
	void (*opened)(void);		// it has come up, and ...
	void (*closed)(void);		// ... another is about to
} ui_app_t;
void ui_app(const ui_app_t *a);		// its tabs take over: every screen closes, and its first tab's comes up
const ui_app_t *ui_app_now(void);
const ui_app_t *ui_app_complete(void);	// ui_start's
// To a screen that is a tab of some apps: its tab in an app that has it, and over whatever is up in one that hasn't
void ui_go(scr_t *root);
// What the apps button does, and holding a finger on the bar at the very top, which every app has. NULL: nothing
void ui_apps_hook(void (*open)(void));
void ui_push(scr_t *s);
void ui_pop(void);
void ui_pop_to(scr_t *s);		// everything over s closes
int ui_depth(void);			// how many screens are up: 1 is a tab's own
scr_t *ui_top(void);
bool ui_shown(const scr_t *s);		// it is on top, with no sheet over it
void ui_dirty(void);			// draw it again
void ui_dirty_page(void);		// ... only the page itself, as one that moves does: the bars round it are left as they are
void ui_dirty_from_task(void);		// ... from any other task
void ui_redraw(void);			// now
void ui_wake(void);			// as a touch does: the screen comes on and stays on for its time
bool ui_asleep(void);
void ui_sleep_after(int seconds);	// 0: never
void ui_held(int way);			// how the radio is held now (held.h): the screens are drawn that way
bool ui_wide(void);			// ... sideways
void ui_body(int *x, int *y, int *w, int *h);	// what the screen on top has for itself, between the bars
int ui_low(void);			// ... and where that ends
uint32_t ui_idle_ms(void);		// since the last touch, or key

// ---- With LilyGO's keyboard board on ------------------------------------------------------------------------------
// Whatever a finger can press, keys can: the arrows mark one thing after another, and Enter (or the space bar) presses what
// is marked, as a finger would. Left and right move a slider. Esc goes back, Tab and Shift Tab are the next tab and the one
// before, F1 to F5 the tabs themselves, the key with the window the apps; Fn with an arrow turns a page, or goes to its ends
bool ui_marked(void);			// something is, and shows
void ui_mark(int id, int arg);		// that is, once the page has been drawn with it
void ui_unmark(void);

// ---- What a screen draws its body with ----------------------------------------------------------------------------
// Each thing goes under the one before; the body scrolls when it is longer than the room for it
int ui_y(void);				// where the next one goes
void ui_space(int h);			// ... moved down
bool ui_visible(int y, int h);		// any of it is on the screen: skip the work when not
// Sideways a page is drawn three times over: to see how long it is and where it may be cut in two, and then each piece.
// It may be cut wherever one thing ends and the next begins; in the middle of one, only where that has said so
void ui_cut(int y);
void ui_keep(void);			// ... and not here: what comes next stays under what is above it
int ui_piece(void);			// which piece is drawn: 0 the first, or all there is; 1 the second; -1 none, it is measured.
					// What a page keeps of what is on the screen, it starts afresh when this isn't 1
void ui_pane(int k);			// for one that lays itself out: what follows is in the left half (0), the right half (1), or
					// anywhere (-1), from UI_SIDE on and UI_W wide in each half. Upright it does nothing
void ui_head(const char *s);		// a section's name
void ui_note(const char *s);		// a paragraph of small print
void ui_para(const char *s);		// ... of the usual size

void ui_card(void);			// rows from here to ui_card_end are on one card
void ui_card_end(void);
enum {
	R_NEXT = 1,			// it opens something: a chevron
	R_SWITCH = 2, R_ON = 4,		// a switch, and whether it is on
	R_OFF = 8,			// can't be chosen now
	R_WARN = 16,			// in the warning color
	R_HOLD = 32,			// holding it does something
	R_STILL = 64,			// only says something: not pressed
	R_CHECK = 128,			// a tick at its right
	R_BADGE = 256,			// the value on a plate (3 new)
	R_STRONG = 512,			// the label in bold
};
typedef struct {
	uint8_t icon;			// 0 (the house) counts as none: IC_NONE needn't be said
	const char *label, *sub, *value;
	uint16_t flags;
	uint16_t color;			// of its icon; 0: the usual
} row_t;
void ui_row(int id, int arg, const row_t *r);
void ui_slider(int id, const char *label, const char *value, int v, int lo, int hi);
enum { B_PLAIN, B_MAIN, B_WARN, B_BAR };
void ui_button(int id, int arg, int x, int y, int w, int h, int icon, const char *label, int kind, bool off);
// a line of them: id0, id0 + 1 ..
void ui_buttons(int id0, const char *const *labels, const uint8_t *icons, int n, int main_one);
// a name, and under it its value big
void ui_fact(int x, int y, int w, const char *name, const char *value, uint16_t c);

// A place a finger can press
enum { Z_HOLD = 1, Z_RAW = 2, Z_SLIDE = 4, Z_REPEAT = 8, Z_DEAD = 16 };	// Z_DEAD: it only keeps what is under it from being pressed
void ui_zone(int id, int arg, int x, int y, int w, int h, int flags);
bool ui_down(int id, int arg);		// a finger is on it now
void ui_icon_button(int id, int x, int y, int size, int icon, bool lit);	// round, over the map
void ui_corners(int x, int y, int w, int h, int r, uint16_t behind);	// cut off what is there, with the color behind it
void ui_plate(int y, int h, uint16_t c);	// a card as wide as the column, for a page that draws what is on it itself. It can be cut
						// where ui_cut said so
// A line of text cut with ... when it is wider than w. Sideways, where a column is narrower, it is smaller first: f28, then f24
int ui_text(const font_t *f, int x, int y, int w, const char *s, uint16_t c);
void ui_bar(int x, int y, int w, int h, int pct, uint16_t c);	// how far something has got

// ---- Over everything ----------------------------------------------------------------------------------------------
void ui_toast(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void ui_banner(int icon, const char *title, const char *text, void (*tapped)(void));
typedef struct {
	uint8_t icon;
	const char *label, *sub;
	uint8_t flags;			// MI_*
} mitem_t;
enum { MI_ON = 1, MI_WARN = 2, MI_OFF = 4, MI_LINE = 8 };	// MI_LINE: a line over it, where other choices begin
#define MENU_MAX 24
// A sheet of choices. cb gets the one chosen, after the sheet has gone; nothing when it is put away
void ui_menu(const char *title, const char *note, const mitem_t *it, int n, void (*cb)(int sel, void *ctx), void *ctx);
void ui_confirm(const char *text, const char *yes, bool warn, void (*cb)(void *ctx), void *ctx);
void ui_tell(const char *title, const char *text);
bool ui_sheet_up(void);
void ui_sheet_close(void);
const char *ui_toast_text(void);	// what is being said over everything at the moment, or ""

// ---- The editors (keys.c) -----------------------------------------------------------------------------------------
// any text; a callsign; a waypoint's name (capitals, figures, a few marks); any text just as it is typed, a password or a web
// address: no capital by itself, and every mark there is; and a letter: with every mark too, and new lines. Going back out of a
// letter's keeps what was typed, as its last key does
enum { ED_TEXT, ED_CALL, ED_NAME, ED_PLAIN, ED_LETTER };
void ui_edit_text(const char *title, const char *hint, const char *init, int max, int mode, const char *done,
		  void (*cb)(const char *s, void *ctx), void *ctx);
// A key that begins a text (a letter, a figure, a mark that may be in one), as that text: for a page where typing opens an
// editor with it. NULL: another key
const char *ui_types(const hw_key_t *k);
// A whole number of 1 / 10^decimals: 432650 with 3 decimals is 432.650
void ui_edit_num(const char *title, int32_t v, int32_t lo, int32_t hi, int32_t step, int decimals, const char *unit,
		 void (*cb)(int32_t v, void *ctx), void *ctx);

// The keyboard by itself, along the foot of a page that has something of its own to be typed into. That page has it drawn, last, and
// gives it the fingers that come down on it. typed: a letter, 8 to erase one, '\n' for its last key, which says done
void ui_keys_up(const char *done, void (*typed)(int c));	// each time it comes up, or the page is come back to
int ui_keys_top(void);			// where it begins; D_H with LilyGO's keyboard on: there is none on the screen then
void ui_keys_draw(void);
bool ui_keys_touch(int finger, int ev, int x, int y, uint32_t ms);
void ui_keys_tick(void);

#ifndef ESP_PLATFORM
// For the tests: the middle of the zone on the screen now with this id (arg -1: any)
bool ui_find(int id, int arg, int *x, int *y);
int ui_zones(int i, int *id, int *arg, int box[4]);	// ... one after another: x, y, width, height. How many there are. One that does nothing is -1
bool ui_scroll_to(int y);		// what is on top (a sheet, or the page) moved so far down, or to its end: false then
int ui_scrolled(void);			// ... and how far it is
bool ui_find_key(int c, int *x, int *y);	// ... of a key of the keyboard, when that is up
bool ui_mark_at(int *id, int *arg, int box[4]);	// what is marked, and where
bool ui_mark_slides(void);		// it is a slider
void ui_try_key(int key, int mods);	// a key pressed and let go of at once, with nothing else going on meanwhile
#endif

// What the bars show (home.c)
void app_status_bar(void);
void app_tab_badges(int n[TAB_N]);

#endif
