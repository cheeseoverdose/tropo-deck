// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A DM-32UV running Tropo, as far as its programming cable goes, for the tests and the simulator: it takes the bytes
// a computer sends down the cable and answers as the radio's debug link does (Tropo's docs/spec/debuglink.md and its
// core/debuglink/*.c, which this follows field by field). What it holds is set from outside: where it is, its
// waypoints, the APRS messages in its list. It can also be made to go wrong the ways a cable does.
#ifndef FAKE_DM32_H
#define FAKE_DM32_H

#include <stdbool.h>
#include <stdint.h>

#define FK_WPTS 500
#define FK_COURSES 40
#define FK_MSGS 8
#define FK_PTS 56000

typedef struct {
	uint8_t state, read;
	uint32_t ms;
	char from[12], msgno[6], text[68];
} fk_msg_t;

typedef struct {
	// ---- what it is ----
	bool on;			// switched on: it answers
	bool tropo;			// ... the debug link (false: another firmware, which doesn't)
	bool has_nav, has_pkt, has_aprs;
	char board[20], git[16], release[12], features[200];
	uint32_t ms;			// its own clock
	// ---- the radio now ----
	char state[12], mode[8], zone[20], channel[20];
	int level, levels;		// its power there, and how many of them it has
	int aprs_power;			// ... and its APRS power: 0 as the channel, else one of them from 1. -1: a firmware that has none
	int step;			// asked for by RADIO, and not yet done
	uint32_t step_ms, power_sets;
	bool vfo;
	uint16_t number;
	uint32_t rx_hz, tx_hz;
	int rssi;
	bool battery;
	int bat_pct, bat_mv;
	// ---- its GPS and navigation ----
	bool nav_area, fix, had_fix, recording;
	int32_t lat, lon;
	int16_t alt;
	uint32_t time;			// seconds since 2000-01-01 UTC
	uint16_t kmh, course, hdop10;
	uint8_t sats;
	uint32_t fix_age_ms;
	uint32_t capacity, odo_m, moving_s, stopped_s, ascent_m, descent_m;
	uint16_t max_kmh;
	int16_t alt_max, alt_min;
	int nwpts, ncourses;
	struct { uint16_t number; uint8_t symbol; int32_t lat, lon; int16_t alt; uint32_t time; char name[11]; } wpt[FK_WPTS];
	struct { uint16_t number; char name[11]; uint8_t n; uint16_t wpt[60]; } crs[FK_COURSES];
	// its track: point i is in the slot i % 255 of the sector trk_seq + i / 255 (Tropo's docs/spec/navigate.md 2.2)
	struct { int32_t lat, lon; uint32_t t; int16_t alt; bool seg, dead; } pt[FK_PTS];
	int npt;
	uint32_t trk_seq;
	struct { uint32_t from, to; } forget[4];	// deletes asked for that it hasn't got to
	int nforget;
	uint16_t forgot;		// ... and how many it has done since it started
	uint32_t forget_at;		// the next is done then, by its clock
	bool forget_dead, forget_busy;	// its storage takes no writes; as many wait as may
	// ---- APRS ----
	char call[12];
	char block[16];
	uint32_t aprs_hz;
	bool pos_valid;
	int next_s, ssid, aprs_tx;
	uint32_t rf_sent, rf_failed, rf_busy, dmr_sent;
	char rf_fail[12], last_info[80], path[20], symbol[6];
	int beacons_asked;
	bool refuse_beacon;
	// ---- the messages ----
	fk_msg_t msg[FK_MSGS];		// newest first
	int nmsg;
	uint32_t msg_serial;
	bool msg_pending;
	bool refuse_msg;
	uint8_t last_opts;		// of the last MSG_SEND
	// ---- pictures (Tools > SSTV) ----
	bool has_tv, tv_open;		// that screen of it is open
	int tv_busy;			// so many BEGINs are told that it is busy
	bool tv_refuse;			// it may not send on its channel
	bool tv_wait;			// the channel isn't clear
	uint8_t tv_mode, tv_tx, tv_rx;	// as its sstv_mode_t, sstv_tx_state_t, sstv_rx_state_t have them
	char tv_call[12];
	uint8_t tv_got[360000];		// the picture that came down the cable, as it did
	uint32_t tv_total, tv_wr, tv_rd;
	uint16_t tv_line, tv_grey;	// where it is; scans that went out grey
	bool tv_host, tv_go;
	uint32_t tv_ms;			// when it began to go out
	const uint8_t *tv_air;		// what it hears: 4000 values a second,
	uint32_t tv_air_n, tv_air_ms;	// ... so many, from this moment on
	bool tv_air_sent;		// ... which is what it sends
	uint32_t tv_fwd_ms, tv_track_at, tv_track_ms, tv_lost;	// what it hears is forwarded since then, as far as this
	// ---- voice ----
	bool has_say;
	uint8_t say_can, say_deny;	// the channel's why (host_voice_why_t), 0: it would take one
	uint16_t say_out_s;		// its time-out
	uint8_t say_state, say_why;
	uint16_t say_number;
	uint8_t say_got[420000];
	uint32_t say_total, say_wr, say_rd, say_ms, say_silent;
	bool say_host, say_go, say_narrow;
	// ---- satellites (Tropo's core/satellite/store.c, and what its screens do when they are asked) ----
	bool has_sats, has_sat_track;
	int sat_version;
	struct { uint32_t norad, epoch, rx_hz, tx_hz; uint16_t tone; char name[49], l1[70], l2[70]; } sat[10];	// by their numbers
	int nsat;
	bool sat_on;			// it follows one: this one of them
	int sat_at;
	bool sat_deaf;			// it scans: a start is taken, and nothing comes of it
	bool sat_stuck;			// ... and a stop
	uint8_t sat_in[1910];		// what is being put in their place
	uint16_t sat_id, sat_len, sat_have, sat_count, sat_freqs;
	uint32_t sat_crc;
	bool sat_open;
	struct { uint32_t norad, rx_hz, tx_hz; uint16_t tone; } sat_freq[10];
	int sat_refuse;			// so many commits come to nothing: its flash
	int sat_ask;			// what its screens were asked and haven't got to: 0 nothing, 1 a stop, 2 and up a start of the ask - 2nd
	uint32_t sat_ask_ms, sat_was_rx, sat_was_tx;
	// ---- packet mode: a modem on the channel it is on ----
	bool pkt_on, pkt_kiss, pkt_deaf;	// kiss: its host port is KISS's, and packet mode can't be on; deaf: the channel isn't FM
	const char *pkt_no;		// the channel can't take ours: why (whatever it is), or NULL
	uint32_t pkt_ask_ms;
	int npkt_air;			// ours that wait for the air, two at most
	uint32_t pkt_heard, pkt_sent, pkt_dropped, pkt_lost;
	int pkt_ends;			// how many times it was told to stop
	void (*pkt_air)(const uint8_t *f, int n);	// each of ours as it goes out
	// ---- what came down the cable ----
	int requests, lines;
	char last_line[160];
	int seen[256];			// requests by command
	// ---- going wrong ----
	int drop;			// this many answers aren't sent
	int garble;			// ... are sent with a wrong check
	int busy;			// ... say busy
	int stale;			// ... are sent after an answer to an earlier request
	int noise;			// ... have junk before them
	int corrupt_request;		// ... requests are taken as having a bad check (an error frame answers)
} fake_dm32_t;
extern fake_dm32_t FK;

void fake_reset(void);			// a DM-32UV on Hakarimata with a fix, a callsign, two waypoints
void fake_feed(const uint8_t *b, int n);	// what the computer sends
int fake_take(uint8_t *b, int max);	// what the radio has answered since: up to max of it
void fake_drop(void);			// ... thrown away unread
int fake_waiting(void);
void fake_tv_ptt(void);			// PTT is pressed on it while it sends something of ours
void fake_sat(uint32_t norad, const char *name, const char *l1, const char *l2, uint32_t rx_hz, uint32_t tx_hz, int tone);	// one more in it
void fake_sat_back(void);		// Back is pressed on it: it stops following
// The radio's own doings
void fake_pkt_hear(const uint8_t *f, int n);	// a packet frame on its channel, without its check sum
void fake_pkt_time(void);		// packet mode's own time goes by (each request does it too)
void fake_msg_in(const char *from, const char *text);	// a message heard for us
void fake_msg_end(int state);		// ours that is being sent ends: 2 delivered, 4 not delivered, 5 refused
void fake_wpts(int n);			// that many waypoints, numbered from 1
void fake_courses(int n);
void fake_point(int32_t lat, int32_t lon, int alt, uint32_t t, bool seg);	// one more of its track
// A walk of n points from there, 15 m or so and 15 s from one to the next, up and down again
void fake_walk(uint32_t t, int32_t lat, int32_t lon, int n);
void fake_track_clear(void);
void fake_track_trim(int sectors);	// the oldest go

#endif
