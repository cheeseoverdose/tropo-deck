// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV on its programming cable, as Tropo Pi has it (its pi/radio_link.py): one owner for the cable, which
// finds the radio, keeps asking it how it is, and does what the screens ask, a request at a time. What it knows is
// kept for the screens to copy; what they want is queued for it. dm32_step is its whole life: a task of its own calls
// it on the radio, the tests call it themselves.
//
// In this first stage: the radio and its channel, its GPS and what its navigation holds, its APRS (the beacon and the
// text messages), and the weather sentences a Kestrel's readings go down the cable as.
#ifndef DM32_H
#define DM32_H

#include "dm32_link.h"

// ---- What is on the cable -----------------------------------------------------------------------------------------
enum {
	DM_OFF,				// nobody wants it: nothing is sent
	DM_NO_CABLE,			// nothing in the socket
	DM_NOT_SERIAL,			// something is, and it isn't a serial cable
	DM_LOOKING,			// a cable: asking for the first time
	DM_NO_ANSWER,			// a cable, and nothing answers on it: the radio off, or not a Tropo one
	DM_READY,
};

// The socket, as the board sees it
enum { DMC_NONE, DMC_OTHER, DMC_SERIAL };
typedef struct {
	dl_port_t port;
	int (*cable)(char *chip, size_t n);	// DMC_*; chip: the cable's chip, in a word
	uint32_t (*clock)(void);		// seconds since 2000-01-01 UTC, 0 while it isn't known
	void (*lock)(void);			// around what the screens and the cable's task both touch
	void (*unlock)(void);
	void (*changed)(void);			// something the screens show has changed (from the cable's task)
} dm_hw_t;

#define DM_NONE16 0x7FFF
// The radio's GPS and its navigation (the debug link's NAV INFO)
enum { DMN_READY = 1, DMN_FIX = 2, DMN_RECORDING = 4, DMN_LOCK = 8, DMN_MOVING = 16 };
typedef struct {
	bool known;			// it has answered
	bool built;			// its firmware has navigation
	uint8_t flags;			// DMN_*
	uint16_t wpts, courses;
	uint32_t points, capacity;	// of its track
	bool had_fix;			// a fix since it started, fresh or not
	int32_t lat, lon;		// 1e-7 degree
	int16_t alt_m;			// INT16_MIN: none
	uint32_t time;			// seconds since 2000-01-01 UTC, 0 unknown
	uint16_t kmh, course;		// 0xFFFF: unknown
	uint16_t hdop10;
	uint8_t sats;
	uint32_t age_ms;		// the fix's age when it was read
	int8_t zone_q;			// its clock from UTC in quarter hours; 0x7F: none
	uint32_t odo_m, moving_s, stopped_s, ascent_m, descent_m;
	uint16_t max_kmh;
	int16_t alt_max, alt_min;
	uint32_t read_ms;		// when it was read, by the port's clock
} dm_nav_t;

// The radio as it is now (GET_VIEW's core section, and the battery from its features)
typedef struct {
	bool known;
	char state[12];			// idle, rx, tx, tx_denied
	char mode[8];			// fm, dmr ..
	char zone[20], channel[20], power[12];
	uint16_t number;		// the channel's
	uint32_t rx_hz, tx_hz;
	int16_t rssi_dbm;
	bool vfo;
	int8_t bat_pct;			// -1: not known, or none
	uint16_t bat_mv;
} dm_radio_t;

// Its APRS (GET_VIEW's aprs and aprs_set)
enum { DMB_IDLE, DMB_SENDING, DMB_WAITING, DMB_SENT, DMB_FAILED, DMB_REFUSED, DMB_UNKNOWN };
typedef struct {
	bool known, built;
	char call[12];			// with its SSID; "" none
	char block[16];			// ok, no_call, no_freq, not_amateur, no_position, no_afsk, busy
	uint32_t freq_hz;
	bool freq_nz;			// ... is New Zealand's (144.575 or 432.575 MHz)
	bool pos_valid, auto_tx;
	int32_t next_s;			// to the next beacon by time; -1 none
	uint8_t ssid;
	char path[24], symbol[8];
	char last_info[80];		// the last beacon as it went
	uint8_t beacon;			// DMB_*: the one asked for from here
	char beacon_note[96];
} dm_aprs_t;

// What the packet side says (PKT POLL): the messages' own state
typedef struct {
	bool known, built;
	bool on, can_send, msg_pending, kiss;
	uint32_t rx_hz, tx_hz;
	char call[12];
} dm_pkt_t;

typedef struct {
	uint8_t state;			// DM_*
	char cable[16];			// the cable's chip
	char board[20], firmware[24], release[16];
	char uid[26];
	uint32_t found_ms;
	dm_radio_t radio;
	dm_nav_t nav;
	dm_aprs_t aprs;
	dm_pkt_t pkt;
	bool wx_on;			// weather sentences go to it
	uint32_t wx_sent, wx_ms;	// how many have, and when the last did
	uint32_t asked, answered, late, garbled, misses;
	char note[96];			// the last thing worth saying to whoever is looking (a send that was refused ..)
	uint32_t note_serial;		// moves with each
} dm_view_t;

void dm32_init(const dm_hw_t *hw);
void dm32_want(bool on);		// the DM-32's app is up, or has gone
bool dm32_wanted(void);
// One thing with the radio, if anything is due. Returns how long whoever calls it may wait before the next, ms
uint32_t dm32_step(void);
void dm32_view(dm_view_t *v);
bool dm32_has(const char *feature);	// the radio's firmware says it has it (VERSION's features)
// What a screen is showing, so that is asked for more often: a page's number, 0 none
enum { DMW_NONE, DMW_SUMMARY, DMW_GPS, DMW_APRS, DMW_MSGS };
void dm32_watch(int what);

// ---- Weather ------------------------------------------------------------------------------------------------------
void dm32_wx_on(bool on);
void dm32_weather(const char *sentence);	// the newest reading's sentence: it goes at the next chance

// ---- The radio's waypoints and courses ----------------------------------------------------------------------------
typedef struct {
	uint16_t number;
	uint8_t symbol;
	int32_t lat, lon;
	int16_t alt_m;			// INT16_MIN: none
	uint32_t time;
	char name[11];
} dm_wpt_t;
#define DM_WPTS_MAX 500
#define DM_COURSE_PTS 32
typedef struct {
	uint16_t number;
	char name[11];
	uint8_t n;			// how many waypoints it goes through (its first DM_COURSE_PTS are kept)
	uint16_t wpt[DM_COURSE_PTS];
} dm_course_t;
#define DM_COURSES_MAX 40
enum { DML_NEVER, DML_READING, DML_READ, DML_FAILED };
void dm32_lists_read(void);		// read them again
int dm32_lists_state(uint32_t *serial);	// DML_*; serial moves each time they have been read
int dm32_wpts(dm_wpt_t *out, int max);
int dm32_courses(dm_course_t *out, int max);

// ---- APRS ---------------------------------------------------------------------------------------------------------
void dm32_beacon(void);			// a position beacon now, as the radio's own Send position now
void dm32_aprs_nz(void);		// the radio's APRS frequency to New Zealand's
// The text messages: the radio's list (it keeps eight), and what was seen in it since the cable went in
enum {
	DMM_IN = 0, DMM_SENDING = 1, DMM_DELIVERED = 2, DMM_SENT = 3, DMM_FAILED = 4, DMM_REJECTED = 5,
	DMM_QUEUED = 100,		// ours, not yet given to the radio (it takes one at a time)
	DMM_NOT_TAKEN = 101,		// ... and the radio wouldn't take it
};
typedef struct {
	uint8_t state;			// DMM_*
	bool read;
	bool on_radio;			// it is in the radio's list now
	uint32_t when;			// seconds since 2000-01-01 UTC by this side's clock; 0 not known
	uint32_t radio_ms;		// the radio's own time for it
	char call[12];			// who sent it, or who ours is to
	char text[68];
	uint32_t id;			// this side's number for it
} dm_msg_t;
#define DM_MSGS_MAX 64
#define DM_MSG_TEXT_MAX 67
int dm32_msgs(dm_msg_t *out, int max);	// newest first
uint32_t dm32_msgs_serial(void);	// moves with every change
int dm32_unread(void);
// call: with or without an SSID. False: no room for another, or it can't be one (the call, the text)
bool dm32_msg_send(const char *call, const char *text, bool ack, bool position);
void dm32_msg_read(const char *call);	// everything from that station has been seen
void dm32_msg_delete(uint32_t id);
void dm32_msgs_forget(const char *call);	// the whole conversation

#endif
