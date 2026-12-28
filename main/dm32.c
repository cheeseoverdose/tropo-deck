// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The DM-32UV on its programming cable (dm32.h): finding it, asking it how it is, and what the screens want of it
#include "dm32_own.h"
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REPLY_MS	1000u		// how long an answer is waited for (Tropo Pi's)
#define PING_MS		5000u		// a cable with no radio on it is tried again this often
#define MISSES		3		// requests in a row with no answer: the radio has gone

// How often each thing is asked, while a screen shows it and while none does
#define VIEW_MS		2000u
#define VIEW_SLOW_MS	10000u
#define BATTERY_MS	60000u
#define NAV_MS		1000u
#define NAV_SLOW_MS	10000u
#define PKT_MS		1000u
#define PKT_KEEP_MS	2000u		// (packet mode is on: it stays so for 30 s after each)
#define PKT_SLOW_MS	4000u
#define APRS_MS		15000u
#define APRS_SLOW_MS	60000u
#define FOLLOW_MS	1000u		// a beacon asked for is followed this often,
#define FOLLOW_FOR_MS	45000u		// ... this long: a busy channel is tried again within it

enum { NAV_INFO, NAV_TRACK, NAV_WPTS, NAV_COURSES };
enum { PKT_POLL, PKT_READ, PKT_PUT, PKT_SEND, PKT_MSGS, PKT_MSG_SEND, PKT_MSG_READ, PKT_MSG_DEL };
enum { PKF_ON = 1, PKF_KISS = 2, PKF_RX = 4, PKF_NARROW = 8, PKF_SENDING = 16, PKF_MSG_PENDING = 32, PKF_CAN_SEND = 64 };
enum { APRS_SEND_NOW = 1, APRS_SET = 5 };
enum { SEC_CORE = 0, SEC_FEATURES = 7, SEC_APRS = 13, SEC_APRS_SET = 14 };

static dm_hw_t hw;
static dl_t link;
static bool inited, want;
static int watch;
static dm_view_t V;			// what the screens copy: changed under the lock
static EXT_BSS char features[DL_REPLY_MAX];	// VERSION's, commas at both ends: ",FM,DMR,". (A DM-32UV's is some 450 letters now)
static int misses;
static uint32_t next_ping, next_view, next_bat, next_nav, next_pkt, next_aprs;

// the weather: only the newest sentence waits
static char wx_line[128];
static bool wx_wait;

// the radio's waypoints and courses
static EXT_BSS dm_wpt_t wpts[DM_WPTS_MAX];
static EXT_BSS dm_course_t courses[DM_COURSES_MAX];
static int nwpts, ncourses, lists_state = DML_NEVER;
static uint32_t lists_serial;
static bool lists_ask;
static struct {
	bool on, courses;
	uint16_t slot;
	int n;
} reading;				// a read of them going on: a request a step
static EXT_BSS dm_wpt_t wpts_new[DM_WPTS_MAX];
static EXT_BSS dm_course_t courses_new[DM_COURSES_MAX];
static int nwpts_new;

// the messages
static EXT_BSS dm_msg_t msgs[DM_MSGS_MAX];
static EXT_BSS struct {
	uint8_t opts;			// ours not yet given to the radio: 1 ask for an ack, 2 with our position
	int8_t slot;			// its place in the radio's list, -1 not there
	uint32_t given;			// ours: when the radio took it (0: it hasn't)
} mx[DM_MSGS_MAX];			// what goes with each, and isn't the screens' business
static int nmsgs;
static uint32_t msgs_serial, next_id = 1, radio_serial;
static bool radio_serial_known, msgs_due;
#define CHANGES 16
static struct {
	uint8_t slot;
	uint32_t ms;
	bool del;
} changes[CHANGES];			// what the screens did to messages in the radio's list, for the radio to hear
static int nchanges;
#define GONE 16
static struct {
	uint32_t ms;
	bool ours;
	char call[12], text[68];
} gone[GONE];				// deleted here, and maybe still in the radio's list: not to come back from it
static int ngone;
#define GIVEN_MS 20000u			// one of ours the radio took and never listed counts as sent after this

// the beacon
static bool beacon_ask, nz_ask;
static struct {
	bool on;
	uint32_t until, next;
	uint32_t rf_sent, rf_failed, rf_busy, dmr_sent;
} follow;

static void lock(void) { if (hw.lock) hw.lock(); }
static void unlock(void) { if (hw.unlock) hw.unlock(); }
static void changed(void) { if (hw.changed) hw.changed(); }
static uint32_t now_ms(void) { return hw.port.ms(); }
static bool due(uint32_t at) { return (int32_t)(now_ms() - at) >= 0; }
void dm_lock(void) { lock(); }
void dm_unlock(void) { unlock(); }
void dm_changed(void) { changed(); }
uint32_t dm_ms(void) { return now_ms(); }
bool dm_due(uint32_t at) { return due(at); }
int dm_watched(void) { return watch; }
void dm_pkt_soon(void) { next_pkt = now_ms(); }
const dl_port_t *dm_port(void) { return &link.port; }
dl_t *dm_link(void) { return &link; }
bool dm_ping(void) { return dl_request(&link, DL_PING, (const uint8_t *)"tropo", 5, NULL, 0, NULL, REPLY_MS) == DL_OK; }
void dm_look_in(uint32_t ms) { next_ping = now_ms() + ms; }

static void note(const char *text)
{
	lock();
	snprintf(V.note, sizeof(V.note), "%s", text);
	V.note_serial++;
	unlock();
	changed();
}

// ---- The cable and the radio on it --------------------------------------------------------------------------------
// The radio has gone, or the cable: what was known of it isn't any more. The messages seen stay, but none of them is
// in a radio's list now
static void lost(int state)
{
	lock();
	bool was = V.state != state;
	uint32_t ns = V.note_serial, wx_sent = V.wx_sent;
	bool wx_on = V.wx_on;
	char n[sizeof(V.note)];
	memcpy(n, V.note, sizeof(n));
	memset(&V, 0, sizeof(V));
	V.state = (uint8_t)state;
	V.note_serial = ns;
	V.wx_on = wx_on;
	V.wx_sent = wx_sent;
	memcpy(V.note, n, sizeof(n));
	V.radio.bat_pct = -1;
	for (int i = 0; i < nmsgs; i++) {
		msgs[i].on_radio = false;
		mx[i].slot = -1;
	}
	if (was)
		msgs_serial++;
	unlock();
	dm_tv_lost();
	dm_say_lost();
	dm_trk_lost();
	dm_sat_lost();
	dm_pkt_lost();
	dm_dg_lost();
	dm_lk_lost();
	dm_power_lost();
	dm_cps_lost();
	dm_topo_lost();
	dm_fw_lost();
	features[0] = 0;
	misses = 0;
	radio_serial_known = false;
	msgs_due = false;
	nchanges = 0;
	follow.on = false;
	beacon_ask = nz_ask = false;
	reading.on = false;
	if (lists_state == DML_READING)
		lists_state = DML_FAILED;
	if (was)
		changed();
}

// A request, with what the cable's troubles mean for the radio. The radio's own no (a status above 0) is the caller's
static int ask(uint8_t cmd, const uint8_t *req, int n, uint8_t *reply, int max, int *got)
{
	int st = dl_request(&link, cmd, req, n, reply, max, got, REPLY_MS);
	lock();
	V.asked = link.asked;
	V.answered = link.answered;
	V.late = link.late;
	V.garbled = link.garbled;
	unlock();
	if (st == DL_GONE) {
		lost(DM_NO_CABLE);
	} else if (st == DL_NO_ANSWER) {
		lock();
		V.misses++;
		unlock();
		if (++misses >= MISSES) {	// it stopped answering: switched off, or the cable pulled from it
			lost(DM_NO_ANSWER);
			next_ping = now_ms() + PING_MS;
		}
	} else {
		misses = 0;
	}
	return st;
}

void dm_radio_gone(void) { lost(DM_NO_ANSWER); }
const dm_nav_t *dm_own_nav(void) { return &V.nav; }
const char *dm_own_uid(void) { return V.uid[0] ? V.uid : "radio"; }
int dm_ask(uint8_t cmd, const uint8_t *req, int n, uint8_t *reply, int max, int *got) { return ask(cmd, req, n, reply, max, got); }

// ---- Something that goes to the radio a piece at a time (dm32_own.h) -----------------------------------------------
int dm_stream_step(dm_stream_t *s, bool hold, void (*give)(uint32_t at, uint8_t *out, int n), uint32_t *wait)
{
	const uint32_t held = s->wr - s->rd, room = s->ring > held ? s->ring - held : 0, left = s->total > s->wr ? s->total - s->wr : 0;
	int n = hold ? 0 : (int)(room < left ? room : left);
	n = n < DM_PIECE ? n : DM_PIECE;
	// with most of its room full there is time for the radio's other business; and how far it is needn't be asked all the time
	if ((n == 0 || (s->go && held > s->ring * 3u / 4u)) && !due(s->asked_ms + 25u)) {
		*wait = *wait < 10u ? *wait : 10u;
		return DMS_NOT_DUE;
	}
	uint8_t q[5 + DM_PIECE] = { 2 }, r[8];
	dl_p32(q + 1, s->wr);
	if (n > 0)
		give(s->wr, q + 5, n);
	int got = 0;
	const int st = ask(s->cmd, q, 5 + n, r, sizeof(r), &got);
	s->asked_ms = now_ms();
	*wait = 0;
	if (st == DL_UNAVAILABLE)
		return DMS_GONE;
	if (st != DL_OK || got < 8)
		return DMS_DID;			// (an answer missed: the same again. The radio says where to go on from)
	s->wr = dl_u32(r);
	s->rd = dl_u32(r + 4);
	if (!s->go && s->wr >= (s->total < s->ring ? s->total : s->ring)) {
		const uint8_t op = 3;
		s->go = ask(s->cmd, &op, 1, NULL, 0, NULL) == DL_OK;
	}
	return DMS_DID;
}

// The value of key in key=value lines. False: no such line
static bool kv(const char *text, const char *key, char *out, size_t n)
{
	size_t k = strlen(key);
	for (const char *p = text; p && *p;) {
		const char *e = strchr(p, '\n');
		size_t len = e ? (size_t)(e - p) : strlen(p);
		if (len > k && p[k] == '=' && !strncmp(p, key, k)) {
			size_t v = len - k - 1;
			while (v && (p[k + v] == '\r' || p[k + v] == ' '))
				v--;
			if (v >= n)
				v = n - 1;
			memcpy(out, p + k + 1, v);
			out[v] = 0;
			return true;
		}
		p = e ? e + 1 : NULL;
	}
	out[0] = 0;
	return false;
}

bool dm_kv(const char *text, const char *name, char *out, size_t n) { return kv(text, name, out, n); }

static uint32_t kv_u32(const char *text, const char *key)
{
	char b[24];
	return kv(text, key, b, sizeof(b)) ? (uint32_t)strtoul(b, NULL, 10) : 0;
}

static int32_t kv_i32(const char *text, const char *key, int32_t none)
{
	char b[24];
	return kv(text, key, b, sizeof(b)) && b[0] ? (int32_t)strtol(b, NULL, 10) : none;
}

// A section of the radio's state as text. NULL: it didn't come
static const char *view(int section)
{
	static uint8_t r[DL_REPLY_MAX + 1];
	uint8_t s = (uint8_t)section;
	int got = 0;
	if (ask(DL_GET_VIEW, &s, 1, r, DL_REPLY_MAX, &got) != DL_OK || got < 5)
		return NULL;
	r[got] = 0;
	return (const char *)r + 5;	// (after the radio's clock and the next section's number)
}

bool dm32_has(const char *feature)
{
	char f[40];
	snprintf(f, sizeof(f), ",%s,", feature);
	lock();
	bool has = strstr(features, f) != NULL;
	unlock();
	return has;
}

static void find(void)
{
	static uint8_t r[DL_REPLY_MAX + 1];
	int got = 0;
	if (dl_request(&link, DL_PING, (const uint8_t *)"tropo", 5, r, DL_REPLY_MAX, &got, REPLY_MS) != DL_OK) {
		// the cable is in: the radio is off, in another cable's place, or isn't running Tropo
		lock();
		bool was = V.state != DM_NO_ANSWER;
		V.state = DM_NO_ANSWER;
		V.asked = link.asked;
		unlock();
		next_ping = now_ms() + PING_MS;
		if (was)
			changed();
		return;
	}
	char board[20] = "radio", git[24] = "", release[16] = "", uid[26] = "";
	next_ping = now_ms() + PING_MS;	// (for when the rest of this doesn't come)
	if (ask(DL_VERSION, NULL, 0, r, DL_REPLY_MAX, &got) != DL_OK)
		return;
	r[got] = 0;
	const char *text = (const char *)r;
	kv(text, "board", board, sizeof(board));
	kv(text, "git", git, sizeof(git));
	kv(text, "release", release, sizeof(release));
	char codec[16] = "";
	kv(text, "codec", codec, sizeof(codec));
	if (!strcmp(codec, "absent") || !strcmp(codec, "none"))
		codec[0] = 0;
	static EXT_BSS char f[sizeof(features) - 2];
	kv(text, "features", f, sizeof(f));
	const int chip = ask(DL_INFO_CHIP, NULL, 0, r, DL_REPLY_MAX, &got);
	if (chip < 0 || chip == DL_BUSY) {	// (its number is what its track is kept under: not now isn't the same as having none)
		next_ping = now_ms() + 300u;
		return;
	}
	if (chip == DL_OK && got >= 18)
		for (int i = 0; i < 12; i++)
			snprintf(uid + 2 * i, 3, "%02x", r[6 + i]);
	if (misses || !want)
		return;
	dm_tv_found();			// (before anybody else can see that it is there)
	dm_say_found();
	dm_trk_found();
	dm_sat_found();
	dm_pkt_found();
	dm_dg_found();
	dm_lk_found();
	dm_power_found(uid[0] ? uid : "radio");
	dm_cps_found();
	dm_fw_found(git);
	lock();
	snprintf(features, sizeof(features), ",%s,", f);
	V.state = DM_READY;
	snprintf(V.board, sizeof(V.board), "%s", board[0] ? board : "radio");
	snprintf(V.firmware, sizeof(V.firmware), "%s", git);
	snprintf(V.codec, sizeof(V.codec), "%s", codec);
	snprintf(V.release, sizeof(V.release), "%s", release);
	snprintf(V.uid, sizeof(V.uid), "%s", uid);
	V.found_ms = now_ms() ? now_ms() : 1;
	unlock();
	next_view = next_bat = next_nav = next_pkt = next_aprs = now_ms();
	msgs_due = true;
	changed();
}

// ---- The radio as it is now ---------------------------------------------------------------------------------------
static void read_radio(void)
{
	const char *t = view(SEC_CORE);
	if (!t)
		return;
	dm_radio_t r;
	lock();
	r = V.radio;
	unlock();
	r.known = true;
	kv(t, "state", r.state, sizeof(r.state));
	kv(t, "mode", r.mode, sizeof(r.mode));
	kv(t, "zone_name", r.zone, sizeof(r.zone));
	kv(t, "channel_name", r.channel, sizeof(r.channel));
	kv(t, "power_name", r.power, sizeof(r.power));
	r.number = (uint16_t)kv_u32(t, "channel_number");
	r.rx_hz = kv_u32(t, "rx_hz");
	r.tx_hz = kv_u32(t, "tx_hz");
	r.rssi_dbm = (int16_t)kv_i32(t, "rssi_dbm", 0);
	r.vfo = kv_u32(t, "vfo") != 0;
	const bool sat = kv_u32(t, "satellite.tracking") != 0;
	const int at = (int)kv_i32(t, "satellite.index", -1), up = (int)kv_u32(t, "satellite.status");
	lock();
	bool moved = memcmp(&V.radio, &r, sizeof(r)) != 0;
	V.radio = r;
	unlock();
	if (moved)
		changed();
	dm_sat_view(sat, at, up);
}

void dm_view_read(void)
{
	next_view = now_ms() + VIEW_MS;
	read_radio();
}

static void read_battery(void)
{
	const char *t = view(SEC_FEATURES);
	if (!t)
		return;
	char b[16];
	bool has = kv(t, "battery", b, sizeof(b)) && strcmp(b, "none") != 0;
	lock();
	V.radio.bat_pct = (int8_t)(has ? (int)kv_u32(t, "battery_pct") : -1);
	V.radio.bat_mv = (uint16_t)kv_u32(t, "battery_mv");
	unlock();
	changed();
}

static void read_nav(void)
{
	uint8_t r[96], op = NAV_INFO;
	int got = 0, st = ask(DL_NAV, &op, 1, r, sizeof(r), &got);
	if (st < 0)
		return;
	dm_nav_t n;
	memset(&n, 0, sizeof(n));
	n.known = true;
	n.read_ms = now_ms();
	if (st == DL_OK && got >= 78) {
		n.built = true;
		n.flags = r[1];
		n.wpts = dl_u16(r + 2);
		n.courses = r[4];
		n.points = dl_u32(r + 5);
		n.capacity = dl_u32(r + 9);
		n.old_seq = dl_u32(r + 13);
		n.old_slot = dl_u16(r + 17);
		n.new_seq = dl_u32(r + 19);
		n.new_slot = dl_u16(r + 23);
		n.lat = (int32_t)dl_u32(r + 25);
		n.lon = (int32_t)dl_u32(r + 29);
		n.alt_m = (int16_t)dl_u16(r + 33);
		n.time = dl_u32(r + 35);
		n.kmh = dl_u16(r + 39);
		n.course = dl_u16(r + 41);
		n.hdop10 = dl_u16(r + 43);
		n.sats = r[45];
		n.age_ms = dl_u32(r + 47);
		n.had_fix = n.age_ms != 0xFFFFFFFFu;
		n.zone_q = (int8_t)r[51];
		n.odo_m = dl_u32(r + 52);
		n.moving_s = dl_u32(r + 56);
		n.stopped_s = dl_u32(r + 60);
		n.max_kmh = dl_u16(r + 64);
		n.alt_max = (int16_t)dl_u16(r + 66);
		n.alt_min = (int16_t)dl_u16(r + 68);
		n.ascent_m = dl_u32(r + 70);
		n.descent_m = dl_u32(r + 74);
	}
	lock();
	V.nav = n;
	unlock();
	changed();
}

// ---- Its waypoints and courses: a reply's worth a step, so that the rest goes on between them --------------------
static void lists_done(int state)
{
	lock();
	if (state == DML_READ) {
		memcpy(wpts, wpts_new, sizeof(wpts[0]) * (size_t)nwpts_new);
		nwpts = nwpts_new;
		memcpy(courses, courses_new, sizeof(courses[0]) * (size_t)reading.n);
		ncourses = reading.n;
		lists_serial++;
	}
	lists_state = state;
	unlock();
	reading.on = false;
	changed();
}

static void lists_step(void)
{
	static uint8_t r[DL_REPLY_MAX];
	uint8_t q[3] = { (uint8_t)(reading.courses ? NAV_COURSES : NAV_WPTS) };
	dl_p16(q + 1, reading.slot);
	int got = 0, st = ask(DL_NAV, q, 3, r, sizeof(r), &got);
	if (st != DL_OK || got < 3) {
		// the radio gone: lost() has ended it. Busy, or one answer missed: again at the next step
		if (reading.on && st != DL_BUSY && st != DL_NO_ANSWER)
			lists_done(DML_FAILED);
		return;
	}
	uint16_t next = dl_u16(r);
	int count = r[2], at = 3;
	for (int i = 0; i < count; i++) {
		if (!reading.courses) {
			if (at + 18 > got)
				break;
			int len = r[at + 17];
			if (at + 18 + len > got)
				break;
			if (reading.n < DM_WPTS_MAX) {
				dm_wpt_t *w = &wpts_new[reading.n++];
				memset(w, 0, sizeof(*w));
				w->number = dl_u16(r + at);
				w->symbol = r[at + 2];
				w->lat = (int32_t)dl_u32(r + at + 3);
				w->lon = (int32_t)dl_u32(r + at + 7);
				w->alt_m = (int16_t)dl_u16(r + at + 11);
				w->time = dl_u32(r + at + 13);
				memcpy(w->name, r + at + 18, (size_t)(len < 10 ? len : 10));
			}
			at += 18 + len;
		} else {
			if (at + 3 > got)
				break;
			int len = r[at + 2];
			if (at + 4 + len > got)
				break;
			int pts = r[at + 3 + len];
			if (at + 4 + len + 2 * pts > got)
				break;
			if (reading.n < DM_COURSES_MAX) {
				dm_course_t *c = &courses_new[reading.n++];
				memset(c, 0, sizeof(*c));
				c->number = dl_u16(r + at);
				memcpy(c->name, r + at + 3, (size_t)(len < 10 ? len : 10));
				c->n = (uint8_t)pts;
				for (int k = 0; k < pts && k < DM_COURSE_PTS; k++)
					c->wpt[k] = dl_u16(r + at + 4 + len + 2 * k);
			}
			at += 4 + len + 2 * pts;
		}
	}
	// a slot that doesn't move on would be asked for ever
	if (next != 0xFFFF && next > reading.slot) {
		reading.slot = next;
		return;
	}
	if (!reading.courses) {
		nwpts_new = reading.n;
		reading.courses = true;
		reading.slot = 0;
		reading.n = 0;
		return;
	}
	lists_done(DML_READ);
}

void dm32_lists_read(void)
{
	lock();
	lists_ask = true;
	unlock();
}

int dm32_lists_state(uint32_t *serial)
{
	lock();
	int s = lists_state;
	if (serial)
		*serial = lists_serial;
	unlock();
	return s;
}

int dm32_wpts(dm_wpt_t *out, int max)
{
	lock();
	int n = nwpts < max ? nwpts : max;
	memcpy(out, wpts, sizeof(wpts[0]) * (size_t)n);
	unlock();
	return n;
}

int dm32_courses(dm_course_t *out, int max)
{
	lock();
	int n = ncourses < max ? ncourses : max;
	memcpy(out, courses, sizeof(courses[0]) * (size_t)n);
	unlock();
	return n;
}

// ---- APRS: the beacon ---------------------------------------------------------------------------------------------
static bool freq_nz(uint32_t hz)	// New Zealand's APRS channels: 144.575 MHz, and 432.575 on 70 cm
{
	return (hz >= 144575000u - 2500u && hz <= 144575000u + 2500u) || (hz >= 432575000u - 2500u && hz <= 432575000u + 2500u);
}

static const char *block_text(const char *block)
{
	static const struct { const char *key, *text; } why[] = {
		{ "no_call", "The radio has no callsign: set it in its Tools > APRS" },
		{ "no_freq", "The radio has no APRS frequency: set it in its Tools > APRS" },
		{ "not_amateur", "The radio's APRS frequency isn't in an amateur band" },
		{ "no_position", "The radio has no position yet: wait for its GPS" },
		{ "no_afsk", "This radio can't send APRS tones" },
	};
	for (size_t i = 0; i < sizeof(why) / sizeof(why[0]); i++)
		if (!strcmp(block, why[i].key))
			return why[i].text;
	return NULL;
}

static struct { uint32_t rf_sent, rf_failed, rf_busy, dmr_sent; char fail[16]; } counts;
static bool read_aprs(void)
{
	const char *t = view(SEC_APRS);
	if (!t)
		return false;
	dm_aprs_t a;
	lock();
	a = V.aprs;
	unlock();
	char b[16];
	a.known = true;
	a.built = kv(t, "aprs.built", b, sizeof(b)) && !strcmp(b, "1");
	if (a.built) {
		kv(t, "aprs.call", a.call, sizeof(a.call));
		kv(t, "aprs.block", a.block, sizeof(a.block));
		a.freq_hz = kv_u32(t, "aprs.freq_hz");
		a.freq_nz = freq_nz(a.freq_hz);
		a.pos_valid = kv_u32(t, "aprs.pos_valid") != 0;
		a.next_s = kv_i32(t, "aprs.next_s", -1);
		kv(t, "aprs.last_info", a.last_info, sizeof(a.last_info));
		counts.rf_sent = kv_u32(t, "aprs.rf_sent");
		counts.rf_failed = kv_u32(t, "aprs.rf_failed");
		counts.rf_busy = kv_u32(t, "aprs.rf_busy");
		counts.dmr_sent = kv_u32(t, "aprs.dmr_sent");
		kv(t, "aprs.rf_fail", counts.fail, sizeof(counts.fail));
		t = view(SEC_APRS_SET);		// its settings are a section of their own: both didn't fit a reply
		if (t) {
			a.auto_tx = kv_u32(t, "set.aprs_tx") != 0;
			a.ssid = (uint8_t)kv_u32(t, "set.aprs_ssid");
			kv(t, "set.aprs_path", a.path, sizeof(a.path));
			kv(t, "set.aprs_symbol", a.symbol, sizeof(a.symbol));
		}
	}
	lock();
	uint8_t was = V.aprs.beacon;
	char n[sizeof(a.beacon_note)];
	memcpy(n, V.aprs.beacon_note, sizeof(n));
	V.aprs = a;
	V.aprs.beacon = was;		// (how the beacon stands is said by whoever follows it)
	memcpy(V.aprs.beacon_note, n, sizeof(n));
	unlock();
	changed();
	return true;
}

static void beacon_says(int state, const char *text)
{
	lock();
	V.aprs.beacon = (uint8_t)state;
	snprintf(V.aprs.beacon_note, sizeof(V.aprs.beacon_note), "%s", text);
	unlock();
	changed();
}

static void beacon_send(void)
{
	if (!read_aprs())		// the radio as it is now, not a while ago
		return;
	dm_aprs_t a;
	lock();
	a = V.aprs;
	unlock();
	char b[96];
	if (!a.built) {
		beacon_says(DMB_REFUSED, "The radio's firmware has no APRS");
		return;
	}
	if (!a.freq_nz) {
		snprintf(b, sizeof(b), "The radio's APRS frequency is %u.%03u MHz, not New Zealand's 144.575: nothing went",
			 (unsigned)(a.freq_hz / 1000000u), (unsigned)(a.freq_hz / 1000u % 1000u));
		beacon_says(DMB_REFUSED, b);
		return;
	}
	const char *why = block_text(a.block);
	if (why) {
		beacon_says(DMB_REFUSED, why);
		return;
	}
	follow.rf_sent = counts.rf_sent;
	follow.rf_failed = counts.rf_failed;
	follow.rf_busy = counts.rf_busy;
	follow.dmr_sent = counts.dmr_sent;
	uint8_t op = APRS_SEND_NOW;
	int st = ask(DL_APRS, &op, 1, NULL, 0, NULL);
	if (st < 0)
		return;
	if (st != DL_OK) {
		beacon_says(DMB_REFUSED, st == DL_REFUSED ? "The radio wouldn't send it now: no callsign, no position, or its "
			    "APRS can't send" : st == DL_UNKNOWN || st == DL_UNAVAILABLE ?
			    "The radio's firmware has no APRS over the cable: update Tropo on it" : "The radio said no");
		return;
	}
	follow.on = true;
	follow.until = now_ms() + FOLLOW_FOR_MS;
	follow.next = now_ms() + FOLLOW_MS;
	beacon_says(DMB_SENDING, "Asked the radio for a beacon");
}

// The beacon asked for: sent, failed, or waiting for a clear channel, by the radio's own counters
static void beacon_follow(void)
{
	follow.next = now_ms() + FOLLOW_MS;
	if (!read_aprs())
		return;
	char b[96];
	if (counts.rf_sent > follow.rf_sent || counts.dmr_sent > follow.dmr_sent) {
		follow.on = false;
		beacon_says(DMB_SENT, "The beacon went");
	} else if (counts.rf_failed > follow.rf_failed) {
		follow.on = false;
		static const struct { const char *key, *text; } fail[] = {
			{ "busy", "the channel stayed busy" }, { "aborted", "it was stopped (PTT, or the channel changed)" },
			{ "no_key", "the transmitter didn't key" }, { "no_afsk", "the tones wouldn't start" },
			{ "timeout", "the tones didn't finish" },
		};
		const char *why = "the radio didn't say why";
		for (size_t i = 0; i < sizeof(fail) / sizeof(fail[0]); i++)
			if (!strcmp(counts.fail, fail[i].key))
				why = fail[i].text;
		snprintf(b, sizeof(b), "It didn't go: %s. The radio tries again in 15 s", why);
		beacon_says(DMB_FAILED, b);
	} else if (due(follow.until)) {
		follow.on = false;
		beacon_says(DMB_UNKNOWN, "The radio hasn't said it went");
	} else if (counts.rf_busy > follow.rf_busy) {
		beacon_says(DMB_WAITING, "The channel is busy: the radio waits for it to clear");
	}
}

void dm32_beacon(void)
{
	lock();
	beacon_ask = true;
	unlock();
}

void dm32_aprs_nz(void)
{
	lock();
	nz_ask = true;
	unlock();
}

// ---- APRS: the messages -------------------------------------------------------------------------------------------
static void msg_drop(int i)		// under the lock
{
	memmove(&msgs[i], &msgs[i + 1], sizeof(msgs[0]) * (size_t)(nmsgs - i - 1));
	memmove(&mx[i], &mx[i + 1], sizeof(mx[0]) * (size_t)(nmsgs - i - 1));
	nmsgs--;
}

// Room for one more at the front (the newest): the oldest that isn't still waiting to go makes way
static dm_msg_t *msg_new(void)		// under the lock
{
	if (nmsgs >= DM_MSGS_MAX) {
		int i = nmsgs - 1;
		while (i > 0 && msgs[i].state == DMM_QUEUED)
			i--;
		msg_drop(i);
	}
	memmove(&msgs[1], &msgs[0], sizeof(msgs[0]) * (size_t)nmsgs);
	memmove(&mx[1], &mx[0], sizeof(mx[0]) * (size_t)nmsgs);
	nmsgs++;
	memset(&msgs[0], 0, sizeof(msgs[0]));
	memset(&mx[0], 0, sizeof(mx[0]));
	msgs[0].id = next_id++;
	mx[0].slot = -1;
	return &msgs[0];
}

static void change_add(int slot, uint32_t ms, bool del)	// under the lock
{
	if (slot < 0 || nchanges >= CHANGES)
		return;
	for (int i = 0; i < nchanges; i++)
		if (changes[i].slot == slot && changes[i].ms == ms && changes[i].del == del)
			return;
	changes[nchanges].slot = (uint8_t)slot;
	changes[nchanges].ms = ms;
	changes[nchanges].del = del;
	nchanges++;
}

// The radio's list as it is now, into what has been seen of it: the ones known get their state, the new ones come in
static void read_msgs(void)
{
	static uint8_t r[DL_REPLY_MAX];
	uint8_t op = PKT_MSGS;
	int got = 0;
	int st = ask(DL_PKT, &op, 1, r, sizeof(r), &got);
	if (st >= 0)			// (no answer: asked again. Any answer, a no as well: not until the list moves)
		msgs_due = false;
	if (st != DL_OK || got < 1)
		return;
	uint32_t clock = hw.clock ? hw.clock() : 0, now = now_ms();
	lock();
	for (int i = 0; i < nmsgs; i++) {
		msgs[i].on_radio = false;
		mx[i].slot = -1;
	}
	// oldest first, so that the new ones go in in the order they came
	int place[16], count = r[0], n = 0, at = 1;
	bool still[GONE] = { false };
	for (int i = 0; i < count && n < 16; i++) {
		if (at + 13 > got)
			break;
		int c = r[at + 10];
		if (at + 12 + c > got)
			break;
		int no = r[at + 11 + c];
		if (at + 13 + c + no > got)
			break;
		int t = r[at + 12 + c + no];
		if (at + 13 + c + no + t > got)
			break;
		place[n++] = at;
		at += 13 + c + no + t;
	}
	for (int k = n - 1; k >= 0; k--) {
		const uint8_t *e = r + place[k];
		int c = e[10], no = e[11 + c], t = e[12 + c + no];
		dm_msg_t m;
		memset(&m, 0, sizeof(m));
		m.state = e[0];
		m.read = e[1] != 0;
		m.radio_ms = dl_u32(e + 2);
		uint32_t age = dl_u32(e + 6);
		m.when = clock > age ? clock - age : 0;
		memcpy(m.call, e + 11, (size_t)(c < (int)sizeof(m.call) - 1 ? c : (int)sizeof(m.call) - 1));
		memcpy(m.text, e + 13 + c + no, (size_t)(t < (int)sizeof(m.text) - 1 ? t : (int)sizeof(m.text) - 1));
		bool ours = m.state != DMM_IN, dead = false;
		for (int g = 0; g < ngone && !dead; g++)
			if (gone[g].ms == m.radio_ms && gone[g].ours == ours && !strcmp(gone[g].call, m.call) &&
			    !strcmp(gone[g].text, m.text)) {
				dead = still[g] = true;		// deleted here, and the radio hasn't heard: told again
				change_add(k, m.radio_ms, true);
			}
		if (dead)
			continue;
		int have = -1;
		for (int i = 0; i < nmsgs && have < 0; i++)
			if (msgs[i].radio_ms == m.radio_ms && (msgs[i].state != DMM_IN) == ours && msgs[i].state < DMM_QUEUED &&
			    (msgs[i].radio_ms || !ours) && !strcmp(msgs[i].call, m.call) && !strcmp(msgs[i].text, m.text))
				have = i;
		// one of ours just handed over is the same one, not a second
		for (int i = nmsgs - 1; i >= 0 && have < 0 && ours; i--)
			if (msgs[i].state == DMM_SENDING && !msgs[i].radio_ms && !strcmp(msgs[i].call, m.call) &&
			    !strcmp(msgs[i].text, m.text))
				have = i;
		if (have >= 0) {
			msgs[have].state = m.state;
			msgs[have].radio_ms = m.radio_ms;
			if (!msgs[have].when)
				msgs[have].when = m.when;
			if (msgs[have].read && !m.read && !ours)	// seen here, and the radio hasn't heard
				change_add(k, m.radio_ms, false);
			msgs[have].read = msgs[have].read || m.read || ours;
		} else {
			dm_msg_t *w = msg_new();
			uint32_t id = w->id;
			*w = m;
			w->id = id;
			w->read = m.read || ours;
			have = 0;
		}
		msgs[have].on_radio = true;
		mx[have].slot = (int8_t)k;
	}
	// what the radio no longer lists needn't be kept from coming back
	int left = 0;
	for (int g = 0; g < ngone; g++)
		if (still[g])
			gone[left++] = gone[g];
	ngone = left;
	// one of ours the radio took and doesn't list: pushed out by newer ones, or never listed. How it ended isn't known
	for (int i = 0; i < nmsgs; i++)
		if (msgs[i].state == DMM_SENDING && !msgs[i].on_radio && (msgs[i].radio_ms || now - mx[i].given > GIVEN_MS))
			msgs[i].state = DMM_SENT;
	msgs_serial++;
	unlock();
	changed();
}

static void poll_pkt(void)
{
	uint8_t q[2] = { PKT_POLL, dm_pkt_ask() }, r[64];
	int got = 0, st = ask(DL_PKT, q, 2, r, sizeof(r), &got);
	if (st < 0)
		return;
	dm_pkt_t p;
	memset(&p, 0, sizeof(p));
	p.known = true;
	if (st == DL_OK && got >= 35) {
		p.built = true;
		p.on = (r[1] & PKF_ON) != 0;
		p.kiss = (r[1] & PKF_KISS) != 0;
		p.msg_pending = (r[1] & PKF_MSG_PENDING) != 0;
		p.can_send = (r[1] & PKF_CAN_SEND) != 0;
		p.hears = (r[1] & PKF_RX) != 0;
		p.narrow = (r[1] & PKF_NARROW) != 0;
		p.sending = (r[1] & PKF_SENDING) != 0;
		p.rx_hz = dl_u32(r + 2);
		p.tx_hz = dl_u32(r + 6);
		p.queued = r[12];
		p.heard = dl_u32(r + 14);
		p.sent = dl_u32(r + 18);
		p.dropped = dl_u32(r + 22);
		p.lost = dl_u32(r + 26);
		uint32_t serial = dl_u32(r + 30);
		int c = r[34];
		if (c > got - 35)
			c = got - 35;
		memcpy(p.call, r + 35, (size_t)(c < (int)sizeof(p.call) - 1 ? c : (int)sizeof(p.call) - 1));
		if (!radio_serial_known || serial != radio_serial) {	// the list has moved: read again
			radio_serial = serial;
			radio_serial_known = true;
			msgs_due = true;
		}
	}
	lock();
	bool moved = memcmp(&V.pkt, &p, sizeof(p)) != 0, sending = false;
	V.pkt = p;
	for (int i = 0; i < nmsgs; i++)
		sending |= msgs[i].state == DMM_SENDING && !msgs[i].on_radio;
	unlock();
	dm_pkt_polled(&p);
	if (sending)			// one of ours is with the radio and not yet seen in its list: looked for
		msgs_due = true;
	if (moved)
		changed();
}

// The oldest of ours still waiting goes to the radio, which takes one at a time. True: something was done
static uint32_t out_after;
static bool outbox_step(void)
{
	lock();
	int i = nmsgs - 1;
	while (i >= 0 && msgs[i].state != DMM_QUEUED)
		i--;
	dm_pkt_t p = V.pkt;
	char line[96] = "";
	uint32_t id = 0;
	uint8_t opts = 0;
	if (i >= 0) {
		snprintf(line, sizeof(line), "%s %s", msgs[i].call, msgs[i].text);
		id = msgs[i].id;
		opts = mx[i].opts;
	}
	unlock();
	if (i < 0 || !p.known || p.msg_pending || !due(out_after))
		return false;
	int st = p.built ? DL_OK : DL_UNAVAILABLE, len = (int)strlen(line);
	for (int at = 0; at < len && st == DL_OK; at += 61) {	// a request holds 64 bytes: the line goes in pieces
		uint8_t q[64] = { PKT_PUT };
		int n = len - at < 61 ? len - at : 61;
		dl_p16(q + 1, (uint16_t)at);
		memcpy(q + 3, line + at, (size_t)n);
		st = ask(DL_PKT, q, 3 + n, NULL, 0, NULL);
	}
	if (st == DL_OK) {
		uint8_t q[4] = { PKT_MSG_SEND, opts };
		dl_p16(q + 2, (uint16_t)len);
		st = ask(DL_PKT, q, 4, NULL, 0, NULL);
	}
	if (st < 0 || st == DL_BUSY) {	// the cable's trouble, or the radio's hands full: it waits, and the rest goes on
		out_after = now_ms() + 500u;
		return true;
	}
	lock();
	for (int k = 0; k < nmsgs; k++)
		if (msgs[k].id == id) {
			msgs[k].state = (uint8_t)(st == DL_OK ? DMM_SENDING : DMM_NOT_TAKEN);
			msgs[k].when = hw.clock ? hw.clock() : 0;
			mx[k].given = now_ms();
		}
	msgs_serial++;
	V.pkt.msg_pending = st == DL_OK;	// until the radio says otherwise: the next of ours waits for this one
	unlock();
	if (st != DL_OK)
		note(st == DL_REFUSED ? "The radio wouldn't take the message: it has no callsign or APRS frequency set" :
		     st == DL_UNAVAILABLE || st == DL_UNKNOWN ? "The radio's firmware has no messages over the cable: update "
		     "Tropo on it" : "The radio wouldn't take the message");
	next_pkt = now_ms();		// the list moves: read again at once
	msgs_due = st == DL_OK;
	changed();
	return true;
}

// What the screens did to messages the radio lists: marked read there too, or deleted from it
static bool changes_step(void)
{
	lock();
	bool any = nchanges > 0;
	uint8_t q[6] = { 0 }, slot = 0;
	bool del = false;
	if (any) {
		slot = changes[0].slot;
		del = changes[0].del;
		q[0] = (uint8_t)(del ? PKT_MSG_DEL : PKT_MSG_READ);
		q[1] = slot;
		dl_p32(q + 2, changes[0].ms);
		memmove(&changes[0], &changes[1], sizeof(changes[0]) * (size_t)(--nchanges));
	}
	unlock();
	if (!any)
		return false;
	int st = ask(DL_PKT, q, 6, NULL, 0, NULL);
	lock();
	if (st == DL_OK && del) {	// the ones after it in the radio's list have each moved up a place
		for (int i = 0; i < nchanges; i++)
			if (changes[i].slot > slot)
				changes[i].slot--;
	} else if (st != DL_OK) {	// the list moved since it was read (bad argument), or the radio is away: what is
		nchanges = 0;		// still wanted is found again in the list as it is then
	}
	unlock();
	if (st >= 0)
		msgs_due = true;
	return true;
}

static bool call_ok(const char *call, char out[12])
{
	int n = 0, dash = -1;
	for (const char *p = call; *p; p++) {
		char c = (char)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p);
		if (c == ' ')
			continue;
		if (n >= 9)
			return false;
		if (c == '-') {
			if (dash >= 0 || n < 3)
				return false;
			dash = n;
		} else if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
			return false;
		} else if (dash >= 0 && (c < '0' || c > '9')) {
			return false;
		}
		out[n++] = c;
	}
	out[n] = 0;
	int base = dash >= 0 ? dash : n;
	if (base < 3 || base > 6 || dash == n - 1)
		return false;
	if (dash >= 0) {
		int ssid = atoi(out + dash + 1);
		if (n - dash - 1 > 2 || ssid > 15)
			return false;
		if (ssid == 0)		// -0 is the callsign alone: as the radio lists it
			out[dash] = 0;
		else
			snprintf(out + dash, 4, "-%d", ssid);
	}
	return true;
}

bool dm32_msg_send(const char *call, const char *text, bool ack, bool position)
{
	char c[12], t[DM_MSG_TEXT_MAX + 1];
	if (!call_ok(call, c))
		return false;
	size_t n = 0;
	while (*text == ' ')
		text++;
	for (const char *p = text; *p && n < DM_MSG_TEXT_MAX; p++) {
		unsigned char ch = (unsigned char)*p;
		if (ch < 0x20 || ch > 0x7E || ch == '|' || ch == '~' || ch == '{')	// APRS keeps these for itself
			ch = ' ';
		t[n++] = (char)ch;
	}
	while (n && t[n - 1] == ' ')
		n--;
	t[n] = 0;
	if (!n)
		return false;
	lock();
	int waiting = 0;
	for (int i = 0; i < nmsgs; i++)
		waiting += msgs[i].state == DMM_QUEUED;
	bool ok = waiting < 8;
	if (ok) {
		dm_msg_t *m = msg_new();
		m->state = DMM_QUEUED;
		m->read = true;
		m->when = hw.clock ? hw.clock() : 0;
		snprintf(m->call, sizeof(m->call), "%s", c);
		snprintf(m->text, sizeof(m->text), "%s", t);
		mx[0].opts = (uint8_t)((ack ? 1 : 0) | (position ? 2 : 0));
		msgs_serial++;
	}
	unlock();
	return ok;
}

void dm32_msg_read(const char *call)
{
	lock();
	bool any = false;
	for (int i = 0; i < nmsgs; i++)
		if (msgs[i].state == DMM_IN && !msgs[i].read && !strcmp(msgs[i].call, call)) {
			msgs[i].read = true;
			change_add(mx[i].slot, msgs[i].radio_ms, false);
			any = true;
		}
	if (any)
		msgs_serial++;
	unlock();
}

// It goes from here, and from the radio's list if it is in it: remembered until the radio no longer lists it. With the radio
// away nobody knows whether it does: one that it has listed is remembered then too, until its list is read again
static void msg_kill(int i)		// under the lock
{
	if (msgs[i].on_radio || msgs[i].radio_ms || msgs[i].state == DMM_IN) {
		change_add(mx[i].slot, msgs[i].radio_ms, true);
		if (ngone >= GONE)
			memmove(&gone[0], &gone[1], sizeof(gone[0]) * (size_t)(--ngone));
		gone[ngone].ms = msgs[i].radio_ms;
		gone[ngone].ours = msgs[i].state != DMM_IN;
		snprintf(gone[ngone].call, sizeof(gone[ngone].call), "%s", msgs[i].call);
		snprintf(gone[ngone].text, sizeof(gone[ngone].text), "%s", msgs[i].text);
		ngone++;
	}
	msg_drop(i);
}

void dm32_msg_delete(uint32_t id)
{
	lock();
	for (int i = 0; i < nmsgs; i++)
		if (msgs[i].id == id) {
			msg_kill(i);
			msgs_serial++;
			break;
		}
	unlock();
}

void dm32_msgs_forget(const char *call)
{
	lock();
	// the radio's own from its last place first: deleting one moves the ones after it up
	for (int slot = 15; slot >= -1; slot--)
		for (int i = nmsgs - 1; i >= 0; i--)
			if (mx[i].slot == slot && !strcmp(msgs[i].call, call))
				msg_kill(i);
	msgs_serial++;
	unlock();
}

int dm32_msgs(dm_msg_t *out, int max)
{
	lock();
	int n = nmsgs < max ? nmsgs : max;
	memcpy(out, msgs, sizeof(msgs[0]) * (size_t)n);
	unlock();
	return n;
}

uint32_t dm32_msgs_serial(void)
{
	lock();
	uint32_t s = msgs_serial;
	unlock();
	return s;
}

int dm32_unread(void)
{
	lock();
	int n = 0;
	for (int i = 0; i < nmsgs; i++)
		n += msgs[i].state == DMM_IN && !msgs[i].read;
	unlock();
	return n;
}

// Kept in a file: a head (what it is, how long, a sum over what follows), the messages, then the ones deleted here. Each
// text has its length before it
#define KEEP_MARK 0x314D4B44u		// "DKM1"
#define KEEP_HEAD 20
static uint32_t keep_sum(const uint8_t *b, int n)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < n; i++)
		h = (h ^ b[i]) * 16777619u;
	return h;
}

static uint8_t *put_text(uint8_t *p, const char *t)
{
	const size_t n = strlen(t);
	*p++ = (uint8_t)n;
	memcpy(p, t, n);
	return p + n;
}

static const uint8_t *get_text(const uint8_t *p, const uint8_t *end, char *t, size_t room)	// NULL: that isn't one
{
	if (!p || p >= end || *p >= room || p + 1 + *p > end)
		return NULL;
	memcpy(t, p + 1, *p);
	t[*p] = 0;
	return strlen(t) == *p ? p + 1 + *p : NULL;
}

int dm32_msgs_keep(uint8_t *out, int max)
{
	uint8_t *p = out + KEEP_HEAD;
	lock();
	int need = KEEP_HEAD;
	for (int i = 0; i < nmsgs; i++)
		need += 12 + (int)strlen(msgs[i].call) + (int)strlen(msgs[i].text);
	for (int i = 0; i < ngone; i++)
		need += 7 + (int)strlen(gone[i].call) + (int)strlen(gone[i].text);
	const bool fits = need <= max;
	for (int i = 0; fits && i < nmsgs; i++) {
		const dm_msg_t *m = &msgs[i];
		*p++ = m->state;
		*p++ = (uint8_t)((m->read ? 1 : 0) | mx[i].opts << 1);
		dl_p32(p, m->when);
		dl_p32(p + 4, m->radio_ms);
		p = put_text(put_text(p + 8, m->call), m->text);
	}
	for (int i = 0; fits && i < ngone; i++) {
		dl_p32(p, gone[i].ms);
		p[4] = gone[i].ours;
		p = put_text(put_text(p + 5, gone[i].call), gone[i].text);
	}
	dl_p16(out + 12, (uint16_t)nmsgs);
	dl_p16(out + 14, (uint16_t)ngone);
	unlock();
	if (!fits)
		return 0;
	dl_p32(out, KEEP_MARK);
	dl_p32(out + 4, (uint32_t)(p - out));
	dl_p32(out + 16, 0);
	dl_p32(out + 8, keep_sum(out + 12, (int)(p - out) - 12));
	return (int)(p - out);
}

bool dm32_msgs_kept(const uint8_t *in, int n)
{
	if (n < KEEP_HEAD || dl_u32(in) != KEEP_MARK || dl_u32(in + 4) != (uint32_t)n || dl_u32(in + 8) != keep_sum(in + 12, n - 12))
		return false;
	const int nm = dl_u16(in + 12), ng = dl_u16(in + 14);
	const uint8_t *p = in + KEEP_HEAD, *end = in + n;
	bool ok = nm <= DM_MSGS_MAX && ng <= GONE;
	lock();
	nmsgs = ngone = 0;
	for (int i = 0; ok && i < nm; i++) {
		dm_msg_t m;
		memset(&m, 0, sizeof(m));
		ok = end - p > 10;
		if (!ok)
			break;
		m.state = p[0];
		m.read = p[1] & 1;
		memset(&mx[i], 0, sizeof(mx[i]));
		mx[i].opts = p[1] >> 1 & 3;
		mx[i].slot = -1;
		mx[i].given = now_ms();		// (one that was being sent is looked for in the radio's list first)
		m.when = dl_u32(p + 2);
		m.radio_ms = dl_u32(p + 6);
		p = get_text(get_text(p + 10, end, m.call, sizeof(m.call)), end, m.text, sizeof(m.text));
		ok = p != NULL && (m.state <= DMM_REJECTED || (m.state >= DMM_QUEUED && m.state <= DMM_NOT_SENT));
		if (m.state == DMM_QUEUED)
			m.state = DMM_NOT_SENT;
		m.id = next_id++;
		msgs[nmsgs++] = m;
	}
	for (int i = 0; ok && i < ng; i++) {
		ok = end - p > 5;
		if (!ok)
			break;
		gone[i].ms = dl_u32(p);
		gone[i].ours = p[4] != 0;
		p = get_text(get_text(p + 5, end, gone[i].call, sizeof(gone[i].call)), end, gone[i].text, sizeof(gone[i].text));
		ok = p != NULL;
		ngone++;
	}
	if (!ok)
		nmsgs = ngone = 0;
	msgs_serial++;
	unlock();
	return ok;
}

// ---- Weather ------------------------------------------------------------------------------------------------------
void dm32_wx_on(bool on)
{
	lock();
	V.wx_on = on;
	if (!on)
		wx_wait = false;
	unlock();
}

void dm32_weather(const char *sentence)
{
	lock();
	if (V.wx_on && strlen(sentence) < sizeof(wx_line)) {
		snprintf(wx_line, sizeof(wx_line), "%s", sentence);
		wx_wait = true;
	}
	unlock();
}

static void weather_step(void)
{
	char line[sizeof(wx_line)];
	lock();
	bool go = wx_wait;
	wx_wait = false;
	memcpy(line, wx_line, sizeof(line));
	unlock();
	if (!go)
		return;
	if (!dl_line(&link, line)) {
		lost(DM_NO_CABLE);
		return;
	}
	lock();
	V.wx_sent++;
	V.wx_ms = now_ms() ? now_ms() : 1;
	unlock();
	changed();
}

// ---- Its life -----------------------------------------------------------------------------------------------------
void dm32_init(const dm_hw_t *h)
{
	hw = *h;
	dl_init(&link, &hw.port);
	memset(&V, 0, sizeof(V));
	V.radio.bat_pct = -1;
	nmsgs = nchanges = nwpts = ncourses = ngone = 0;
	lists_state = DML_NEVER;
	msgs_serial = 0;
	radio_serial_known = msgs_due = false;
	wx_wait = beacon_ask = nz_ask = lists_ask = false;
	reading.on = follow.on = false;
	want = false;
	watch = DMW_NONE;
	dm_fw_new();
	inited = true;
}

void dm32_want(bool on)
{
	lock();
	want = on;
	unlock();
}

bool dm32_wanted(void) { return want; }
void dm32_watch(int what) { watch = what; }	// (the cable's task sees it change, and asks at once)

void dm32_view(dm_view_t *v)
{
	lock();
	*v = V;
	unlock();
}

uint32_t dm32_step(void)
{
	if (!inited)
		return 500;
	if (!want) {
		lock();
		bool was = V.state != DM_OFF;
		unlock();
		if (was)
			lost(DM_OFF);
		dm_fw_no_cable();
		return 200;
	}
	char chip[sizeof(V.cable)] = "";
	int c = hw.cable(chip, sizeof(chip));
	if (c != DMC_SERIAL) {
		lost(c == DMC_OTHER ? DM_NOT_SERIAL : DM_NO_CABLE);
		dm_fw_no_cable();
		return 300;
	}
	lock();
	int state = V.state;
	snprintf(V.cable, sizeof(V.cable), "%s", chip);
	if (state < DM_LOOKING) {
		V.state = state = DM_LOOKING;
		next_ping = now_ms();
	}
	unlock();
	uint32_t wait = 100;
	if (dm_fw_first() && dm_fw_step(&wait))
		return wait;
	if (state != DM_READY) {
		if (!due(next_ping))
			return 100;
		if (!dm_fw_waits())	// (one that waits to be gone on with isn't asked for what it can't answer)
			find();
		else
			next_ping = now_ms() + PING_MS;
		lock();
		state = V.state;
		unlock();
		if (state != DM_READY) {
			dm_fw_not_back();
			dm_fw_nobody();
		}
		return 100;
	}
	weather_step();
	// what goes out on the air, or is heard on it, doesn't wait: it has the first turn at each step
	if ((dm_cps_first() && dm_cps_step(&wait)) || dm_tv_step(&wait) || dm_say_step(&wait) || dm_sat_step(&wait) || dm_power_step(&wait) || dm_pkt_step(&wait) || dm_dg_step(&wait) || dm_lk_step(&wait))
		return wait < 5 ? wait : 5;
	const uint32_t soon = wait < 20 ? wait : 20;
	lock();
	bool b = beacon_ask, z = nz_ask, l = lists_ask && !reading.on;
	beacon_ask = nz_ask = false;
	if (l) {
		lists_ask = false;
		lists_state = DML_READING;
	}
	unlock();
	if (l) {
		reading.on = true;
		reading.courses = false;
		reading.slot = 0;
		reading.n = 0;
		nwpts_new = 0;
		changed();
	}
	static int watched;
	int w = watch;
	if (w != watched) {		// a page has come up: what it shows is asked for now, not when its slow turn comes
		watched = w;
		if (w == DMW_SUMMARY || w == DMW_SATS)
			next_view = now_ms();
		else if (w == DMW_GPS)
			next_nav = now_ms();
		else if (w == DMW_APRS)
			next_aprs = now_ms();
		else if (w == DMW_MSGS || w == DMW_PKT)
			next_pkt = now_ms();
	}
	bool watched_msgs = w == DMW_MSGS;
	if (z) {
		uint8_t q[6] = { APRS_SET, 1 };	// its region to New Zealand's (3): 144.575 MHz
		dl_p32(q + 2, 3);
		int st = ask(DL_APRS, q, 6, NULL, 0, NULL);
		if (st >= 0) {
			note(st == DL_OK ? "The radio's APRS frequency is New Zealand's 144.575 MHz now" :
			     "The radio wouldn't change its APRS frequency");
			next_aprs = now_ms();
		}
	} else if (b) {
		beacon_send();
	} else if (changes_step()) {
		;
	} else if (follow.on && due(follow.next)) {
		beacon_follow();
	} else if (due(next_pkt)) {
		lock();
		bool waiting = V.pkt.msg_pending;
		for (int i = 0; i < nmsgs; i++)
			waiting |= msgs[i].state == DMM_QUEUED || msgs[i].state == DMM_SENDING;
		unlock();
		next_pkt = now_ms() + (watched_msgs || w == DMW_PKT || waiting ? PKT_MS : dm_pkt_busy() ? PKT_KEEP_MS : PKT_SLOW_MS);
		poll_pkt();
	} else if (msgs_due) {
		read_msgs();
	} else if (outbox_step()) {
		;
	} else if (!dm_tv_busy() && !dm_say_busy() && dm_cps_step(&wait)) {
		return wait;
	} else if (reading.on) {
		lists_step();
	} else if (due(next_view)) {
		next_view = now_ms() + (w == DMW_SUMMARY || w == DMW_SATS || dm_sat_tracking() ? VIEW_MS : VIEW_SLOW_MS);
		read_radio();
	} else if (due(next_nav)) {
		next_nav = now_ms() + (w == DMW_GPS ? NAV_MS : NAV_SLOW_MS);
		read_nav();
	} else if (due(next_aprs)) {
		next_aprs = now_ms() + (w == DMW_APRS ? APRS_MS : APRS_SLOW_MS);
		read_aprs();
	} else if (due(next_bat)) {
		next_bat = now_ms() + BATTERY_MS;
		read_battery();
	} else if (dm_tv_busy() || dm_say_busy() || dm_topo_step(&wait) || !dm_trk_step(&wait)) {
		return wait;
	}
	return soon;
}
