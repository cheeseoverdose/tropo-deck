// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The LilyGO T-Display P4's own hardware, beyond what hw.h asks of every board: the touch panel, the side button, the
// antenna switch, the vibration motor, the motion sensor, the clock chip and the Wi-Fi and Bluetooth chip.
// hw_p4*.c have it for the board; host/p4_host.c stands in for it on a computer.
#ifndef P4_H
#define P4_H

#include "hw.h"
#include "sdcard.h"

// A time to keep where 0 means there is none
static inline uint32_t ms_mark(uint32_t ms) { return ms ? ms : 1u; }

// ---- Touch --------------------------------------------------------------------------------------------------------
#define HW_FINGERS 2
typedef struct {
	uint32_t ms;			// hw_ms() when it was read
	bool on[HW_FINGERS];		// this finger is on the glass. A finger keeps its place in the array until it lifts
	int16_t x[HW_FINGERS], y[HW_FINGERS];	// where it is, or was when it lifted: pixels
} hw_touch_t;
// The next reading in which something changed, in the order they came. False: none is waiting
bool hw_touch_next(hw_touch_t *t);
bool hw_touch_waiting(void);		// ... whether one is

// ---- The side button (BOOT on the case) ---------------------------------------------------------------------------
enum { HW_BTN_NONE, HW_BTN_PRESS, HW_BTN_LONG };
int hw_button(void);			// what was pressed since the last call: a press when it is let go, a long one when it is held
bool hw_button_down(void);		// it has gone down since the last call, whichever of the two it will be

// ---- LilyGO's keyboard board --------------------------------------------------------------------------------------
// It goes on the header and the two sockets at the P4's right side, so the P4 lies on its side over the keys, its top to
// your right. It can be put on and pulled off while the radio is on (kbd.h has what its keys are, hw_p4_kb.c its wires)
enum {	// a key: what it types, or K_UP .. K_RIGHT, K_ENTER, K_BKSP (hw.h), or one of these
	KB_TAB = 0x09, KB_ESC = 0x1B,
	KB_F1 = 0x200,			// .. F11
	KB_PGUP = 0x210, KB_PGDN, KB_HOME, KB_END,	// Fn and an arrow
	KB_APPS,			// the one with a window on it
	KB_REC,				// the one with a microphone on it
};
enum { KB_SHIFT = 1, KB_FN = 2, KB_CTRL = 4, KB_ALT = 8, KB_CAPS = 16 };
typedef struct {
	uint32_t ms;			// hw_ms() when it was read
	uint16_t key;
	uint8_t mods;			// KB_SHIFT ..: what was held with it (what it types has that in it already), and KB_CAPS
	bool down;			// it went down; false: it came up
	bool again;			// it is still down, and comes again
} hw_key_t;
bool hw_key_next(hw_key_t *k);		// the next thing a key did, in the order they came. False: none is waiting
bool hw_kb_there(void);			// the board is on
// (its light is hw_kb_light, hw.h: 0 off .. 255 as bright as LilyGO lets it be)
void hw_kb_lamps(bool sending, bool news);	// its small red light, and the yellow one. The green one is Caps Lock's
// For Morse, read by the radio's task: which of these are down now, whatever the screens make of them. It is looked at
// more often while that is wanted
enum { KB_BAR = 1, KB_DOT = 2, KB_DASH = 4 };	// the space bar, the left arrow, the right one
int hw_kb_contacts(void);
void hw_kb_quick(bool on);

// ---- The screen ---------------------------------------------------------------------------------------------------
uint16_t *hw_frame(void);		// before drawing a picture: the frame to draw it in, which is off the glass (hw_fb is it)
bool hw_frame_keeps(void);		// what was last drawn in each frame is still in it when its turn comes again
bool hw_screen_on(bool on);		// off: the panel sleeps and its light is out. The rest of the radio goes on. False: it
				// didn't come on, and is to be tried again
// p4_main.c's, called by hw_init as soon as there is a screen: a card that is slow to start, or the flash being laid
// out the first time, isn't waited for in the dark
void p4_first_light(void);

// ---- The camera ---------------------------------------------------------------------------------------------------
// On the TFT version it is behind the hole at the top of the glass and sees whoever holds the radio. It, and all that
// goes with it, has no power until a screen wants it (hw_p4_cam.c)
#define CAM_W 1280
#define CAM_H 720
#define CAM_VIEW_W 539			// the picture on the screen: it leaves out 24 of the photo's columns at each side
#define CAM_VIEW_H 315
// ... and a smaller one, all of the photo, for a screen that is held sideways. Whichever way that is the picture lies on the glass
// as it does upright: the camera turns with it
#define CAM_SIDE_W 480
#define CAM_SIDE_H 270
enum { CAM_OFF, CAM_STARTING, CAM_RUNNING, CAM_FAILED };
bool hw_cam_room(void);			// there is the memory for it
void hw_cam(bool on);			// returns at once: a task of its own starts it and stops it
int hw_cam_state(char *why, size_t n);	// CAM_*; why: what went wrong, in a line, once it has failed
uint32_t hw_cam_serial(void);		// moves with each picture that comes, some twelve a second; 0: none yet
// The newest into dst, stride pixels a row, as a mirror shows it; side: the smaller one. False: none, or none of that size yet
bool hw_cam_view(uint16_t *dst, int stride, bool side);
// The newest picture whole. It stays as it is until hw_cam_release, and the ones on the screen go on meanwhile
typedef struct {
	const uint8_t *px;		// CAM_W x CAM_H, three bytes a pixel
	bool blue_first;		// ... in the order blue, green, red
	bool flip_x, flip_y;		// taken from the right, and from the bottom, it is as others see you
} cam_frame_t;
bool hw_cam_hold(cam_frame_t *f);
void hw_cam_release(void);

// The same camera for the stars (starscr.c): all of its chip, just as it comes from it, ten bits a dot and each dot of one color. A photo of them is some looks of up to
// two seconds, laid on top of one another. hw_cam_state and hw_cam(false) are as above; there is no picture for the screen
#define SKY_W 1920
#define SKY_H 1080
#define SKY_FULL 1023			// the most that a dot can say in one look
#define SKY_LONGEST 65500		// lines of the chip: how a look's length is given
#define SKY_LINE_US 30.25f
void hw_sky(void);			// on, once hw_cam_room()
bool hw_sky_flips(void);		// its pictures lie the other way up, as is known once it runs: a half turn from how others see you
// Takes one: looks of so many lines each, amplified by gain (1, 2, 4, 8 or 16), into sum, which has SKY_W x SKY_H numbers and stays the caller's.
// What the camera was looking at when it was asked isn't in it. False: it isn't running, or is at one still
bool hw_sky_look(uint16_t *sum, int looks, int lines, int gain);
enum { SKY_NONE, SKY_WAITS, SKY_LOOKS, SKY_DONE };	// asked for, but not begun; at it; all of them are in sum
typedef struct {
	uint8_t state;			// SKY_*
	uint8_t looks;			// so many are in it
	uint32_t from, to;		// hw_ms() when the first one began and the last one ended, in the middle of the picture
	double mid;			// the middle of them all: so many ms after from
	uint32_t each_us, apart_us;	// how long each of them was; how far the pictures came apart
	uint8_t packed;			// how the chip's ten bits lie in memory (raw10.h): 0 is as they should
} hw_sky_t;
void hw_sky_state(hw_sky_t *k);
void hw_sky_stop(void);			// sum isn't written to any more

// ---- Saving power -------------------------------------------------------------------------------------------------
// Some of the ways to save go deep into the chip, and may not work on every board. Each is tried with a net under it: if
// the radio stops or starts afresh in the middle of one, that one isn't used again until it is allowed again. One that saves
// nothing has the same net, since it is done at every start: the USB port run by itself, to feel for the DM-32UV's cable
enum { SAVE_SCREEN, SAVE_SLOW, SAVE_WIFI, SAVE_PORT, SAVE_N };	// the screen's electronics off with its light; the processor slower
							// while the screen is off; the Wi-Fi chip off when it isn't wanted
bool hw_save_ok(int what);		// it hasn't failed here
void hw_save_again(int what);		// it may be tried again
enum { TRY_ON, TRY_FINE, TRY_OFF };	// one is being tried: it begins; what could go wrong with it hasn't; it is over, and well
void hw_save_try(int what, int how);
void hw_slow(bool on);			// with the screen off: the processor waits at a quarter of its speed, and works at all of it
void hw_gps_rest(bool on);		// the GPS sleeps. It keeps the time and the satellites, so it finds itself again in seconds
bool hw_gps_resting(void);
bool hw_sound_on(void);			// the speaker's amplifier and the sound chip have power now
void hw_sound_ready(void);		// they will be wanted in a moment: on, so that the first word isn't cut
enum { C6_OFF, C6_ON };
int hw_c6_state(void);

// ---- Morse --------------------------------------------------------------------------------------------------------
// The contacts on the expansion header, closed to ground: dot (or a hand key) on IO25, dash on IO32. The key itself,
// with the one on the screen and the keyer, is hw_cw_key (cwscr.c)
void hw_paddles(bool *dot, bool *dash);
void hw_tone_set(int hz, int vol);	// CW's tone in the speaker (hw_cw_tone): vol 0 off .. 10

// ---- Bits and pieces ----------------------------------------------------------------------------------------------
void hw_antenna(bool external);		// the SX1262 on the MMCX1 socket, or on the antenna inside the case
void hw_buzz(int ms);			// the vibration motor
int hw_battery_ma(void);		// into the battery (charging), or out of it (negative)
bool hw_clock_get(uint32_t *t);		// the clock chip: seconds since 2000-01-01 UTC. False: it hasn't been set
void hw_clock_set(uint32_t t);
// A better clock, when one is plugged into a socket beside the header: a DS3231 (ds3231.h; docs/t-display-p4.md, A better
// clock, says how). It keeps the time with the P4 off, to a second in some days, where the clock chip loses that in hours.
// It counts whole seconds, so what it says is taken as one of them begins
typedef struct {
	bool there;			// one answers
	bool has;			// ... and has kept the time since it was set: the rest says what
	bool lost;			// ... and hasn't: it hasn't been set, or has been without its battery. Neither: it is being read, for a second or so
	uint64_t unix_ms;		// what it said ...
	uint32_t at;			// ... at this hw_ms(), when one of its seconds began,
	uint16_t about_ms;		// ... give or take this much
	uint16_t sets;			// how often it has been set since the start: counted once that is done and it says what it was told
} hw_fine_t;
void hw_fine(hw_fine_t *f);
void hw_fine_set(uint64_t unix_ms, uint32_t at);	// sets it: unix_ms was the time at hw_ms() == at. Done within a second or two (sets)
// The microSD card (sdcard.h). A card put in or taken out is noticed within a few seconds by itself; hw_sd_retry
// looks at once, from nothing, and sd_info_t.looks moves when that is done. Neither waits for the card
void hw_sd_retry(void);
// space: what is free is wanted too (it is counted in a while, by the card's own task: free_known says when)
void hw_sd_info(sd_info_t *i, bool space);

// ---- The USB socket -----------------------------------------------------------------------------------------------
// The wide socket (USB-A) is a host port: what goes into it here is a USB serial cable, which is what the DM-32UV's
// programming cable is (hw_p4_usb.c). The socket has 5 V for it only while the board is fed 5 V through one of its
// USB-C sockets: on the battery connector's cell alone there is none, and a cable in it isn't seen
enum { USB_NONE, USB_OTHER, USB_SERIAL };	// nothing in it; something that isn't a serial cable; a serial cable, open
typedef struct {
	uint8_t state;			// USB_*
	uint16_t vid, pid;
	char chip[16];			// the cable's chip, in a word: CH340, CP210x, FTDI, PL2303, CDC
	bool up;			// the port runs: when it doesn't, nobody can say what is in it
	uint32_t plugs;			// counts whatever is put in
	char why[56];			// what was the matter with the last thing that couldn't be used, or ""
} hw_usb_t;
void hw_usb_start(void);		// the port is wanted: it and its tasks are started (nothing runs before the first time)
void hw_usb_stop(void);			// ... and no longer: its cable is let go and the port shut down, its electronics off
void hw_usb_info(hw_usb_t *u);
// What has come down the cable, up to max, waiting at most wait_ms for the first of it. 0: nothing; below 0: no cable
int hw_usb_read(uint8_t *b, int max, uint32_t wait_ms);
bool hw_usb_write(const uint8_t *b, int n);	// false: no cable, or it didn't go
void hw_usb_drop(void);			// what has come and wasn't read is thrown away

// ---- The motion sensor --------------------------------------------------------------------------------------------
// In the sensor's own axes, X towards the top of the screen: gravity's reaction in g (up is where it points), and the
// magnetic field in microtesla with nothing taken out of it (compass.h does that)
typedef struct {
	uint32_t ms;
	float a[3], m[3];
} hw_motion_t;
bool hw_motion_present(void);
// Asleep until something needs it. FEEL: gravity alone, twice a second, for a hundredth of what the GPS takes; WAY: the
// same eight times a second, for which way up the radio is held while its screen is on; STILL: gravity alone, 25 times a second, as
// steady as the sensor can say it, for which way is down to a thousandth of a degree or two (starscr.c)
enum { MOTION_OFF, MOTION_FEEL, MOTION_WAY, MOTION_ALL, MOTION_STILL };
void hw_motion_on(int how);
bool hw_motion(hw_motion_t *m);		// the latest reading. False: none yet

// ---- The Wi-Fi and Bluetooth chip (an ESP32-C6 running ESP-Hosted) ------------------------------------------------
// For the Wi-Fi: starts it if it isn't running, which takes a second or two, or some twenty when it doesn't answer, so
// none of these from the screens' task. False: it doesn't answer; why says so in a line
bool hw_c6_start(char *why, size_t n);
void hw_c6_stop(void);			// ... which has been stopped: back into reset, if the Bluetooth isn't on
bool hw_c6_bt(char *why, size_t n);	// for its Bluetooth, before NimBLE starts
void hw_c6_bt_off(void);		// ... once NimBLE's host has stopped
void hw_c6_rest(void);			// ... and once all of NimBLE has: back into reset, if the Wi-Fi isn't on
const char *hw_c6_version(void);	// its firmware's version, "" until it has answered

// ... on a network that is there already (hw_p4_wifi.c; wifi.h has what is made of it), once hw_c6_start has said yes. Never
// together with the hotspot (../web.h). None of these from the screens' task
enum { WA_OPEN, WA_OPEN_SAFE, WA_WPA2, WA_WPA3, WA_OLD, WA_COMPANY };	// how one is protected: not at all; no password, but private
							// (OWE); WPA2; WPA3; WEP or the first WPA; a user name for each
typedef struct {
	char ssid[33];
	int8_t rssi;
	uint8_t auth;			// WA_*
} wifi_net_t;
bool hw_sta_start(void);
void hw_sta_stop(void);
void hw_sta_look(void);			// begins to look for networks
int hw_sta_nets(wifi_net_t *n, int max);	// those it found. Below 0: it is looking still
void hw_sta_join(const char *ssid, const char *pw);	// begins to. pw "": it has none
void hw_sta_leave(void);
enum { WS_OFF, WS_JOINING, WS_ON, WS_WRONG, WS_GONE, WS_REFUSED, WS_NO_ADDRESS };	// WS_WRONG: the password; WS_GONE: it isn't heard
typedef struct {
	uint8_t state;			// WS_*
	int8_t rssi;
	char ip[16];
} hw_sta_t;
void hw_sta_state(hw_sta_t *s);
// The time, from the network. Waits for it, some seconds at most. took_ms: how long the answer took to come: half of that is
// reckoned to have been its way back, so it is right to within half of that
bool hw_net_time(uint64_t *unix_ms, uint32_t *took_ms);

// ---- What was found at start-up, for the Hardware page ------------------------------------------------------------
#define HW_REPORT_N 16
// Part i: its name, what is known of it, and whether it is all right. False: no such part
bool hw_report(int i, const char **name, char *text, size_t n, bool *ok);

#endif
