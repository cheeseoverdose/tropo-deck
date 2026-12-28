// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV on its programming cable, as Tropo Pi has it (its pi/radio_link.py): one owner for the cable, which
// finds the radio, keeps asking it how it is, and does what the screens ask, a request at a time. What it knows is
// kept for the screens to copy; what they want is queued for it. dm32_step is its whole life: a task of its own calls
// it on the radio, the tests call it themselves.
//
// The radio and its channel, its GPS and what its navigation holds, its APRS (the beacon and the text messages), the
// weather sentences a Kestrel's readings go down the cable as; pictures by slow scan TV both ways (dm32_tv.c),
// recordings sent on FM (dm32_say.c), its track copied (dm32_trk.c), its satellites (dm32_sat.c), packet radio with it
// as the modem (dm32_pkt.c), and messages and files as DMR data (dm32_dgram.c) and over the 70 cm link (dm32_70cm.c).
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
#define DM_NO_PLACE 0xFFFFFFFFu
// The radio's GPS and its navigation (the debug link's NAV INFO)
enum { DMN_READY = 1, DMN_FIX = 2, DMN_RECORDING = 4, DMN_LOCK = 8, DMN_MOVING = 16 };
typedef struct {
	bool known;			// it has answered
	bool built;			// its firmware has navigation
	uint8_t flags;			// DMN_*
	uint16_t wpts, courses;
	uint32_t points, capacity;	// of its track
	uint32_t old_seq, new_seq;	// its oldest point's place in its log and its newest's (DM_NO_PLACE: it has none)
	uint16_t old_slot, new_slot;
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
	bool on, can_send, msg_pending, kiss;	// packet mode; the channel takes our frames; one of our messages is under way; its
						// host port is KISS's, and packet mode can't be on
	bool hears, narrow, sending;		// it listens for packets on this channel; which is 12.5 kHz; ours are on the air now
	uint8_t queued;
	uint32_t rx_hz, tx_hz;
	uint32_t heard, sent, dropped, lost;	// frames since the radio was switched on: dropped are ours it couldn't send
	char call[12];
} dm_pkt_t;

typedef struct {
	uint8_t state;			// DM_*
	char cable[16];			// the cable's chip
	char board[20], firmware[24], release[16];
	char codec[16];			// what it has for DMR's voice, "dm32-049"; "": none that is right, or it doesn't say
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
enum { DMW_NONE, DMW_SUMMARY, DMW_GPS, DMW_APRS, DMW_MSGS, DMW_TV, DMW_SAY, DMW_SATS, DMW_PKT, DMW_DG, DMW_LK, DMW_MAIL };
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

// ---- Its track, copied (dm32_trk.c); p4/dmtrk.c keeps it -----------------------------------------------------------
typedef struct {
	int32_t lat, lon;		// 1e-7 degree
	uint32_t t;			// seconds since 2000-01-01 UTC
	int16_t alt;			// INT16_MIN: none
	uint8_t seg;			// nothing joins it to the point before
} dm_pt_t;
enum { DMF_NONE, DMF_ASKED, DMF_CANT, DMF_FAILED };	// days deleted here: none is left to delete from the radio, it is at
							// it, its firmware can't, it didn't (and is asked again in a while)
typedef struct {
	bool on;			// whoever keeps it has said from where
	bool copying;
	uint32_t left;			// ... and about so many are still to come
	uint32_t points;		// that have, since the radio was found
	uint8_t forget;			// DMF_*
} dm_trk_t;
void dm32_trk(dm_trk_t *t);
// got: points, oldest first, and the place of the last; done: a span has been deleted. Both from the cable's task. got
// false: there is no room for them yet, and they come again
void dm32_trk_to(bool (*got)(const dm_pt_t *p, int n, uint32_t seq, uint16_t slot), void (*done)(uint32_t id));
// Copy what comes after this place (seq DM_NO_PLACE: all there is). It is off again each time a radio is found, and nothing
// of it is asked of a radio with another number than this (uid; "radio" for one that doesn't say)
void dm32_trk_from(bool on, const char *uid, uint32_t seq, uint16_t slot);
// These seconds are to go from its track too, to not included. id 0: none
void dm32_trk_forget(uint32_t id, const char *uid, uint32_t from, uint32_t to);

// ---- APRS ---------------------------------------------------------------------------------------------------------
void dm32_beacon(void);			// a position beacon now, as the radio's own Send position now
void dm32_aprs_nz(void);		// the radio's APRS frequency to New Zealand's
// The text messages: the radio's list (it keeps eight, until it is switched off), and what has been seen in it from here
enum {
	DMM_IN = 0, DMM_SENDING = 1, DMM_DELIVERED = 2, DMM_SENT = 3, DMM_FAILED = 4, DMM_REJECTED = 5,
	DMM_QUEUED = 100,		// ours, not yet given to the radio (it takes one at a time)
	DMM_NOT_TAKEN = 101,		// ... and the radio wouldn't take it
	DMM_NOT_SENT = 102,		// ... or it was still waiting when this side was switched off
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
#define DM_MSGS_MAX 200
#define DM_MSG_TEXT_MAX 67
int dm32_msgs(dm_msg_t *out, int max);	// newest first
uint32_t dm32_msgs_serial(void);	// moves with every change
int dm32_unread(void);
// call: with or without an SSID. False: no room for another, or it can't be one (the call, the text)
bool dm32_msg_send(const char *call, const char *text, bool ack, bool position);
void dm32_msg_read(const char *call);	// everything from that station has been seen
void dm32_msg_delete(uint32_t id);
void dm32_msgs_forget(const char *call);	// the whole conversation
// For them to outlive this side being switched off: all of them, and what was deleted here, as bytes for a file ...
#define DM_KEEP_MAX 20480
int dm32_msgs_keep(uint8_t *out, int max);	// how many bytes; 0: more than max
// ... and back, after dm32_init and before the first step. What was still waiting for the radio isn't sent then: it is said
// not to have been. False: that isn't such a file, or not all of one, and nothing has changed
bool dm32_msgs_kept(const uint8_t *in, int n);

// ---- Something of ours on the air ---------------------------------------------------------------------------------
enum {
	DMX_NONE,
	DMX_STARTING,			// asked for: the radio hasn't been told yet
	DMX_LOADING,			// going to the radio, which starts once it has enough of it
	DMX_WAITING,			// ... for a clear channel
	DMX_SENDING,
	DMX_NAME,			// (voice) its callsign in Morse, after it
	DMX_SENT, DMX_STOPPED, DMX_FAILED,	// it is over: why, in words, beside it
};
static inline bool dmx_going(int x) { return x > DMX_NONE && x < DMX_SENT; }

// ---- Pictures: slow scan TV, with Tools > SSTV open on the radio (dm32_tv.c) --------------------------------------
enum { DMT_UNKNOWN, DMT_NONE, DMT_CLOSED, DMT_OPEN };
typedef struct {
	uint8_t state;			// DMT_*: its firmware has none; that screen of it is closed, or open
	uint8_t rx;			// what it says of its hearing: 0 no way to, 1 not on an FM channel, 2 starting, 3 listening, 4 a picture
	uint8_t level;			// ... how loud
	uint8_t radio_tx;		// ... and of its sending
	bool no_room;			// there isn't the memory to read pictures now
	// the picture that is coming
	bool coming, rx_sent;		// rx_sent: one that the radio itself sends
	int8_t rx_mode;			// TV_* (p4/tvrx.h)
	uint16_t rx_line, rx_lines;
	uint32_t rx_lost;
	uint32_t begun, pictures;	// how many have begun, and come to an end worth keeping, since the P4 was switched on
	int8_t last_mode;
	// ... and the one sent from here
	uint8_t tx;			// DMX_*
	int8_t tx_mode;
	uint16_t tx_line, tx_lines, tx_grey;	// grey: lines whose dots weren't there in time
	char tx_why[80];
} dm_tv_t;
void dm32_tv(dm_tv_t *t);
// A picture to send, of the mode's size (tv_modes), three bytes a dot, from malloc: it is freed here whatever comes of it.
// False: the radio's screen isn't open, or one is going
bool dm32_tv_send(uint8_t *rgb, int mode, const char *call);
void dm32_tv_cancel(void);
void dm32_tv_seen(void);		// how the last one ended has been read: it is forgotten
bool dm32_tv_live(uint8_t *rgb, int *w, int *h);	// the one that is coming, into 320 x 256 x 3 bytes. False: there is none
// Called from the cable's task with each picture that has come: rgb is the callee's to free
void dm32_tv_got(void (*cb)(uint8_t *rgb, int w, int h, int mode, bool sent, bool whole));

// ---- Voice: a recording that the radio sends on its FM channel, its callsign in Morse after it (dm32_say.c) --------
#define DM_SAY_RATE	6000u		// samples a second, two to a byte
#define DM_SAY_MAX_S	120u
typedef struct {
	bool known, built;		// the radio has said; its firmware can do it
	bool can;			// the channel it is on would take one now, or once it is clear
	bool busy;			// ... which it isn't now
	bool narrow;			// it is 12.5 kHz: half the deviation
	char why[80];			// why it wouldn't
	char call[12];
	uint32_t hz;
	uint16_t longest_s;		// what the radio and its channel's time-out allow, the callsign after it left out
	uint8_t tx;			// DMX_*
	uint16_t said_s, total_s;
	char tx_why[80];
} dm_say_t;
void dm32_say(dm_say_t *s);
// adpcm: 6 kHz IMA ADPCM, the first sample in the low half of each byte, from malloc: freed here whatever comes of it.
// False: one is going
bool dm32_say_send(uint8_t *adpcm, uint32_t n);
void dm32_say_cancel(void);
void dm32_say_seen(void);
// Speech at 8 kHz as the radio wants it: its rate, its band, a little compressed so that it carries, as loud as the channel
// lets it be. NULL: no memory. *bytes: how long that is
uint8_t *dm32_say_pack(const int16_t *pcm, uint32_t n, bool narrow, uint32_t *bytes);

// ---- Packet radio: the radio as a modem, on the FM channel it is on (dm32_pkt.c); p4/dmpkt.c has what is said by it --------
#define DM_PKT_FRAME	328		// a frame at the most, without its check sum
enum { DMK_TALK, DMK_MEMO, DMK_MAIL, DMK_APP };	// whose one of ours is
typedef struct {			// called from the cable's task, without the lock:
	void (*got)(const uint8_t *f, int n);		// one that the radio has heard
	void (*gone)(const uint8_t *f, int n, int whose, const char *why);	// it has taken one of ours, or (why) won't
	void (*over)(const char *why);			// what was waiting won't go: packet mode is off, or the radio has gone
	void (*tick)(void);				// at every step, with a radio on the cable
	void (*polled)(const dm_pkt_t *p);		// how packet mode stands, each time the radio has been asked
} dm_pkt_io_t;
void dm32_pkt_io(const dm_pkt_io_t *io);	// before the first step
void dm32_pkt_on(bool on);
bool dm32_pkt_wanted(void);
// With the lock held: one to send, in its turn. False: too many are waiting
bool dm32_pkt_send(const uint8_t *f, int n, int whose);
void dm32_pkt_drop(int whose);		// ... and those of one that are still waiting don't go
int dm32_pkt_waiting(void);

// ---- DMR data: the radio as a data modem on the DMR channel it is on (dm32_dgram.c); p4/dmrdata.c has what is said by it -----
enum { DMDG_OK, DMDG_NOT_DMR, DMDG_NOT_SIMPLEX, DMDG_NOT_AMATEUR, DMDG_TX_DENIED, DMDG_PRIVACY };	// why its channel takes none
typedef struct {
	bool known, built;		// the radio has said; its firmware has it
	bool on, can;			// data mode is on; its channel takes data
	uint8_t deny;			// DMDG_*
	uint8_t tries, block;		// how often it tries a datagram; the bytes of one a block of its carries
	uint8_t queued, ends;		// ours it still has; how ours ended that hasn't been read
	uint32_t own_id, rx_hz, tx_hz;
	uint32_t heard, lost, taken, delivered, failed, air_ms;	// since the radio was switched on
	int32_t budget_ms;		// what it may still send in a while
	char call[12];
} dm_dg_t;
void dm32_dg(dm_dg_t *d);
struct dg_out;
struct dg_ref;
typedef struct {			// called from the cable's task, without the lock:
	void (*radio)(const dm_dg_t *d);		// how it is, each time it has been asked
	bool (*busy)(void);				// there is something to send, or may be
	bool (*soon)(void);				// it is to be asked now, not when its turn comes
	bool (*next)(struct dg_out *o);			// what goes to it next (p4/dmrdata.h); then one of these two
	void (*handed)(const struct dg_ref *r, int n);
	void (*refused)(const struct dg_ref *r, const char *why);
	void (*ended)(const struct dg_ref *r, int how, int detail);	// ... and once it has, how that one ended
	void (*heard)(uint32_t src, uint16_t sport, uint16_t dport, const uint8_t *b, int n);
	void (*over)(const char *why);			// what was going won't: data mode is off, or the radio has gone
	void (*tick)(void);				// at every step, with a radio on the cable
} dm_dg_io_t;
void dm32_dg_io(const dm_dg_io_t *io);	// before the first step
void dm32_dg_on(bool on);
bool dm32_dg_wanted(void);
const char *dm32_dg_why(int deny);	// in words

// ---- The 70 cm link's data, through the radio on the link's channel (dm32_70cm.c); p4/linkdata.c has what is said by it --------
typedef struct {
	bool known, built;
	bool on, hears, on_channel;	// data mode is on; it listens to the link; the radio is on the link's channel
	bool queued;			// a burst of ours hasn't ended
	uint8_t last, serial, blocks, top;
	uint32_t hz;			// the link's channel, as the radio has it
	uint32_t headers, heard, bad, sent, taken, acks, lost;	// blocks heard, and those past repair; bursts sent, and bursts of others' for it ..
	char call[12];
} dm_lk_t;
void dm32_lk(dm_lk_t *d);
struct lk_burst;
struct lk_head;
struct lk_block;
typedef struct {
	void (*radio)(const dm_lk_t *d);
	bool (*busy)(void);				// something goes, or waits to
	bool (*coming)(void);
	bool (*next)(struct lk_burst *b);		// the burst for it now, the same until one of these two
	void (*taken)(void);
	void (*refused)(const char *why);
	void (*ended)(bool sent);
	void (*header)(const struct lk_head *h);
	void (*block)(const struct lk_block *b);
	void (*over)(const char *why);
	void (*tick)(void);
} dm_lk_io_t;
void dm32_lk_io(const dm_lk_io_t *io);
void dm32_lk_on(bool on);
bool dm32_lk_wanted(void);
void dm32_lk_hz(uint32_t hz);		// the link's channel, for the radio: at the next chance

// ---- The power that mail goes at (dm32_power.c): the radio's own, or one of its levels, put on it while mail has it and taken off after
#define DM_LEVELS	5		// the DM-32UV's: 0.5, 1, 2.5 and 5 W, and all it has: 8 W on 70 cm, 9 W on 2 m
enum { DMP_NONE, DMP_APRS, DMP_HERE };	// how mail has the radio: not at all; at its APRS power (packets, the 70 cm link); at that of the
						// channel it is on (DMR data)
typedef struct {			// what was put on the radio, and what was there. Kept by whoever has this side, over a restart as well
	uint8_t how, level, set, was;
	char radio[26], where[40];
} dm_power_hold_t;
typedef struct {			// what the page shows
	bool known, held;		// the radio has said; mail's is on it now
	uint8_t count;			// its levels
	int8_t own;			// the one that mail goes at by the radio's own setting; -1: not known
	uint32_t tx_hz;
	char note[120];			// why it keeps its own all the same, or ""
} dm_power_t;
typedef struct {			// called from the cable's task, without the lock:
	int (*use)(void);		// DMP_*, now
	void (*keep)(const dm_power_hold_t *h);	// to be written down at once; how DMP_NONE: nothing of ours is on the radio
} dm_power_io_t;
void dm32_power_io(const dm_power_io_t *io, const dm_power_hold_t *held);	// before the first step, with what was written down last
void dm32_power_want(int level, int way);	// mail's level, or -1: the radio's own; and how mail goes (DMP_*)
bool dm32_power_wait(void);		// one of mail's is about to go. True: its level isn't on the radio yet, and it waits a moment
void dm32_power(dm_power_t *p);

// ---- Its codeplug (dm32_cps.c), as the blocks of 4 KB that p4/cplug.h has --------------------------------------------------
// A block that is here already, by its check, isn't read again; and only those that differ are written. A DM-32UV takes all of a write
// first and puts it in at once: cut off in the middle, none of it is there. The buffers are the caller's, CP_SIZE each, and are the
// cable's until it is over
enum { CPJ_NONE, CPJ_READ, CPJ_WRITE };
enum { CPJ_WAITS, CPJ_GOES, CPJ_DONE, CPJ_FAILED };
typedef struct {
	uint8_t what, state;		// CPJ_*, and how it stands
	bool changed;			// ... it failed because the radio's isn't what was read before
	bool in;			// ... or all of it is with the radio: it is putting it in, or will when it is next switched on
	uint16_t done, of;		// blocks
	char uid[26];			// whose it is, as V.uid
	char why[120];
} dm_cps_t;
bool dm32_cps_can(void);		// the radio is there, and its firmware can do this
const char *dm32_cps_read(uint8_t *img, bool known);	// known: it has an earlier reading in it. NULL, or why not
const char *dm32_cps_write(const uint8_t *want, const uint8_t *has);	// has: as it was read just before
void dm32_cps_stop(void);		// a reading, or a write that isn't with the radio whole yet
void dm32_cps(dm_cps_t *c);

// ---- Its contour map (dm32_topo.c): the height grids it draws its contour lines from ------------------------------------------------
// The file of them (Tropo Pi's maps/north-island.topo), whole and in memory: the caller's, and the cable's until it is over. Loading all
// of it takes some 20 minutes; everything else with the radio goes on meanwhile
enum { DMTP_NONE, DMTP_LOOK, DMTP_LOAD, DMTP_REMOVE };	// LOOK: what of it does the radio have
enum { DMTPS_NONE, DMTPS_GOES, DMTPS_DONE, DMTPS_FAILED };
enum { DMTPM_UNKNOWN, DMTPM_NONE, DMTPM_PART, DMTPM_WHOLE, DMTPM_OTHER };
typedef struct {
	uint8_t what, state;		// DMTP_*, DMTPS_*
	uint8_t on_radio;		// DMTPM_*: OTHER is another map, or an older one
	bool database;			// it failed because the radio's DMR ID database needs the room: "anyway" writes over that
	bool db_known, db_fits;		// ... what is known of that: it fits beside the map
	bool checks;			// all of it is in, and is looked at once more
	uint16_t done, of;		// blocks of 4 KB, looked at or written
	uint16_t have, blocks;		// of the map: those that the radio has
	uint32_t db_count;		// callsigns in it, 0 there is none
	char why[170];
} dm_topo_t;
const char *dm32_topo_go(int what, const uint8_t *map, uint32_t n, bool anyway);	// NULL: it has begun
void dm32_topo_stop(void);
void dm32_topo(dm_topo_t *t);

// ---- Its firmware (dm32_fw.c): Tropo put on it while it is on, with no key to hold --------------------------------------------
// The radio is given a small program that reads and writes its memory; while that is there it is nothing else, and doesn't answer as
// a radio (its state is DM_NO_ANSWER). Once some of it has been written it has to be gone on with: it waits for that for as long as it is on
enum { DMFW_NONE, DMFW_ENTER, DMFW_LOOK, DMFW_WRITE, DMFW_CHECK, DMFW_RESTART, DMFW_DONE, DMFW_FAILED, DMFW_KEYS, DMFW_WIPE, DMFW_CODEC };	// KEYS and WIPE only in its update mode
enum { DMFL_SAME, DMFL_WAITS, DMFL_GONE, DMFL_OTHER, DMFL_EMPTY };	// how a radio was left: as it was; waiting to be gone on with; it hasn't been seen since; with another build; without one
typedef struct {
	uint8_t stage, left;		// DMFW_*; DMFL_*, once it is over
	bool waits;			// a radio is on the cable that waits in the middle of one
	bool quiet;			// it doesn't answer at the moment
	uint16_t done, of;		// of that stage: bytes, then pieces of 4 KB
	uint16_t pieces, same;		// of 4 KB: all of it; and those that didn't have to be written
	char why[200];			// DMFW_FAILED; DMFW_DONE: what is still to be done, or ""
	char git[24];			// what the radio said last that it runs
} dm_fw_t;
void dm32_fw(dm_fw_t *f);
bool dm32_fw_going(void);
const char *dm32_fw_can(void);		// NULL: there is a radio for it on the cable; or why not
// The image, as a release has it: n bytes from the application's beginning, without the codec. It is the caller's, and has to stay until
// it is over. git: what the radio is to say when it is back, "" anything. NULL: it has begun
const char *dm32_fw_install(const uint8_t *img, uint32_t n, const char *git);
const char *dm32_fw_restart(void);	// one that waits is started as it is
// ... and in its update mode, for a radio that doesn't start: with its codec behind it (hrcodec.h), as all of the program's place is wiped.
// It waits until the radio is switched on so (DMFW_KEYS; done: so many times it had to be begun with again)
const char *dm32_fw_update(const uint8_t *img, uint32_t n, const char *git);
#define DM_FW_CODEC	0xDC000u	// where that is in the image, from the application's beginning
#define DM_FW_MOST	0xF4000u	// ... and how long that is at the most, with it
void dm32_fw_stop(void);		// only until it is being written
// The radio's codec, as it was read out of it before anything was written (not in its update mode): *n bytes, right by their own check. It is
// there until it is taken. NULL: none, or it is the one that is known already, by that check (0: none is)
void dm32_fw_codec_known(uint32_t check);
const uint8_t *dm32_fw_codec(uint32_t *n);
void dm32_fw_codec_taken(void);
void dm32_fw_look(bool on);		// a radio that doesn't answer is asked whether it waits

// ---- Satellites: the ones it holds, and having it follow one (dm32_sat.c) ------------------------------------------
#define DM_SATS_MAX	10
#define DM_SAT_NAME	48		// letters of a name, at the most
typedef struct {
	uint32_t norad;			// its catalog number
	uint32_t epoch;			// what time its elements are for: seconds since 1970
	uint32_t rx_hz, tx_hz;		// 0: the radio has no frequencies for it
	uint16_t tone;			// tenths of a hertz; 0 none
} dm_sat_t;
enum { DMSAT_OFF, DMSAT_NOWHERE, DMSAT_BELOW, DMSAT_VISIBLE };	// the radio's own word: it can't place it (no fix), it isn't up, it is
enum { DMSA_NONE, DMSA_STARTING, DMSA_STARTED, DMSA_STOPPING, DMSA_STOPPED, DMSA_FAILED };
enum { DMSL_NONE, DMSL_GOING, DMSL_DONE, DMSL_FAILED };
typedef struct {
	bool said;			// the radio has said what its firmware can:
	bool built, can;		// ... it tracks satellites; and can be told to from here
	bool known;			// what it holds has been read
	uint8_t n, most;
	dm_sat_t sat[DM_SATS_MAX];	// in its own order
	uint32_t serial;		// moves when that is something else
	bool tracking;
	uint32_t norad;			// ... this one; 0: one that isn't in the list that was read
	uint8_t status;			// DMSAT_*
	uint8_t ask;			// DMSA_*: how the last start or stop went
	uint32_t ask_norad, ask_serial;
	bool ask_self;			// nobody tapped it: the P4 asked by itself
	char why[112];
	uint8_t load;			// DMSL_*: how giving it others goes, or went
	uint8_t pct;
	char load_why[112];
} dm_sats_t;
void dm32_sats(dm_sats_t *s);
void dm32_sat_track(uint32_t norad, bool self);
void dm32_sat_stop(bool self);
typedef struct {
	uint32_t norad, epoch, rx_hz, tx_hz;
	uint16_t tone;
	char name[DM_SAT_NAME + 1], l1[70], l2[70];
} dm_sat_rec_t;
// These and no others are what it holds from then on. False: it is at that already, or these can't be
bool dm32_sat_load(const dm_sat_rec_t *r, int n);
void dm32_sat_seen(void);		// how the last one ended has been read

#endif
