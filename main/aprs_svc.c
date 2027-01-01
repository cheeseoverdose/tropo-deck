// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// APRS over the link, the way the DM-32UV's firmware does it on its T-Deck channel: AX.25 UI frames (no FCS: the
// link's CRC and Reed-Solomon cover them) carried as TL_PT_AX25 on the calling level. Messages with numbers, acks and
// three retries, or to everyone, with none of these; positions into the heard list and the heard map; weather reports into the
// Weather screen.
#include "app.h"
#include "aprs/ax25.h"
#include "aprs/aprs_fmt.h"
#include "inbox.h"
#include "companion.h"
#include "cw.h"
#if HAS_CABLE
#include "cable.h"
#endif
#if !KD_TBEAM1W
#include "voice.h"
#endif
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define TOCALL "APZTDK"		// APZ: experimental software
#define ALL_TIMES 3		// so often a message to everyone is sent
#define ALL_SAME_MS 600000u	// ... and one with the same words from the same station within so long is the same one
static EXT_BSS msg_t msgs[MSG_MAX];	// newest first
static int nmsg;
static station_t sta[STA_MAX];	// most recent first
static int nsta;
static uint16_t msgno_next = 1;
static uint32_t beacon_ms;
static bool dirty_msgs;
beacon_state_t BCN;

int msg_count(void) { return nmsg; }
const msg_t *msg_at(int i) { return i >= 0 && i < nmsg ? &msgs[i] : NULL; }
int sta_count(void) { return nsta; }
const station_t *sta_at(int i) { return i >= 0 && i < nsta ? &sta[i] : NULL; }

// Everyone: the three names that the APRS specification has every station read messages to
bool msg_to_all(const char *to)
{
	return tl_call_equal(to, MSG_EVERYONE) || tl_call_equal(to, TL_CALL_ALL) || tl_call_equal(to, "CQ");
}

bool msg_in_thread(const msg_t *m, const char *peer)
{
	return m->flags & MSG_ALL ? tl_call_equal(peer, MSG_EVERYONE) : tl_call_equal(m->peer, peer);
}

int msg_unread(void)
{
	int n = 0;
	for (int i = 0; i < nmsg; i++)
		n += (msgs[i].flags & MSG_IN) && !(msgs[i].flags & MSG_READ);
	return n;
}

void msg_mark_read(const char *peer)
{
	app_lock();
	for (int i = 0; i < nmsg; i++)
		if ((msgs[i].flags & MSG_IN) && msg_in_thread(&msgs[i], peer) && !(msgs[i].flags & MSG_READ)) {
			msgs[i].flags |= MSG_READ;
			dirty_msgs = true;
		}
	app_unlock();
}

// On the card, or in the radio's own flash without one: settled at the start. A card put in later (the T-Display P4
// can look for one again) may have messages of its own on it, and they aren't written over
static char msgs_path[64];

static void msgs_save(void)
{
	// what is written is a copy: writing takes a while, and one that comes meanwhile moves the whole list
	app_lock();
	int n = nmsg;
	uint16_t next = msgno_next;
	msg_t *m = malloc(sizeof(msg_t) * (size_t)(n ? n : 1));
	if (m)
		memcpy(m, msgs, sizeof(msg_t) * (size_t)n);
	else
		dirty_msgs = true;	// no memory for it now: the next time round
	app_unlock();
	FILE *f = m ? fopen(msgs_path, "wb") : NULL;
	if (f) {
		fwrite(&next, sizeof(next), 1, f);
		fwrite(&n, sizeof(n), 1, f);
		fwrite(m, sizeof(msg_t), (size_t)n, f);
		fclose(f);
	}
	free(m);
}

static void msgs_load(void)
{
	const char *root = hw_sd_ok() ? hw_sd_root() : hw_flash_root();
	snprintf(msgs_path, sizeof(msgs_path), "%s/tdeck_msgs.bin", root ? root : ".");
	FILE *f = fopen(msgs_path, "rb");
	if (!f)
		return;
	int n = 0;
	if (fread(&msgno_next, sizeof(msgno_next), 1, f) == 1 && fread(&n, sizeof(n), 1, f) == 1 && n >= 0 && n <= MSG_MAX)
		nmsg = (int)fread(msgs, sizeof(msg_t), (size_t)n, f);
	fclose(f);
	for (int i = 0; i < nmsg; i++) {
		msgs[i].ms = 0;
		// It was still on its way when the radio was turned off: nobody is going to answer it now, and the time of its
		// next try was that start's
		if (msgs[i].next_ms && !(msgs[i].flags & (MSG_IN | MSG_ACKED | MSG_FAILED)))
			msgs[i].flags |= MSG_FAILED;
		msgs[i].next_ms = 0;
#if KD_TDP4
		if (msg_job(&msgs[i]))
			msgs[i].flags |= MSG_FAILED;
#endif
	}
}

void msg_delete_all(void)
{
	app_lock();
	nmsg = 0;
	dirty_msgs = true;
	app_unlock();
}

void msg_mark_one(int i)
{
	if (i < 0 || i >= nmsg || (msgs[i].flags & MSG_READ))
		return;
	msgs[i].flags |= MSG_READ;
	dirty_msgs = true;
}

void msg_delete_one(int i)
{
	if (i < 0 || i >= nmsg)
		return;
	nmsg--;
	memmove(&msgs[i], &msgs[i + 1], sizeof(msg_t) * (size_t)(nmsg - i));
	dirty_msgs = true;
}

static msg_t *msg_new(void)
{
	if (nmsg < MSG_MAX)
		nmsg++;
	memmove(&msgs[1], &msgs[0], sizeof(msg_t) * (size_t)(nmsg - 1));
	memset(&msgs[0], 0, sizeof(msg_t));
	msgs[0].time = app_time();
	msgs[0].ms = hw_ms();
	dirty_msgs = true;
	return &msgs[0];
}

static int send_info(const char *info, size_t n)	// the link's handle, or -1
{
	char me[TL_CALL_LEN];
	app_mycall(me);
	if (!me[0])
		return -1;
	ax25_frame_t f;
	memset(&f, 0, sizeof(f));
	ax25_addr_parse(TOCALL, strlen(TOCALL), &f.dst);
	ax25_addr_parse(me, strlen(me), &f.src);
	f.control = 0x03;
	f.pid = 0xF0;
	f.info = (const uint8_t *)info;
	f.info_len = (uint16_t)n;
	uint8_t buf[300];
	size_t len = ax25_encode(&f, buf, sizeof(buf));
	return len ? radio_send(TL_CALL_ALL, TL_PT_AX25, buf, (uint32_t)len, false) : -1;
}

// Something can go out now. While it can't, with the radio off, held off or in CW mode, what there is to send waits here: in the
// link's queue it would all go at once when the radio is back, a position of an hour ago and every try of a text
static bool link_up(void) { return app_radio_on() && R.present && !cw_on(); }

static void tx_message(msg_t *m)
{
	char info[120];
	size_t n = aprs_build_message(m->peer, m->text, m->msgno[0] ? m->msgno : NULL, info, sizeof(info));
	if (n)
		send_info(info, n);
	m->tries++;
	m->flags |= MSG_SENT;
	if (!(m->flags & MSG_ALL)) {
		m->next_ms = hw_ms() + (30000u << (m->tries - 1));	// again after 30, 60, 120 s
	} else if (m->tries < ALL_TIMES) {
		m->next_ms = (hw_ms() + 20000u * m->tries) | 1u;	// again after 20 and 40 s: nobody says whether it came
	} else {
		m->next_ms = 0;		// that was all of it
		dirty_msgs = true;
	}
}

bool msg_send(const char *to, const char *text)
{
	if (!S.call[0] || !to[0] || !text[0])
		return false;
	app_lock();
	msg_t *m = msg_new();
	snprintf(m->peer, sizeof(m->peer), "%s", to);
	for (char *p = m->peer; *p; p++)
		if (*p >= 'a' && *p <= 'z')
			*p = (char)(*p - 32);
	snprintf(m->text, sizeof(m->text), "%s", text);
	m->flags = MSG_READ;
	if (msg_to_all(m->peer)) {
		snprintf(m->peer, sizeof(m->peer), "%s", MSG_EVERYONE);
		m->flags |= MSG_ALL;
	} else {
		snprintf(m->msgno, sizeof(m->msgno), "%u", msgno_next);
		msgno_next = (uint16_t)(msgno_next % 99999 + 1);
	}
	if (link_up())
		tx_message(m);
	else
		m->next_ms = hw_ms() | 1u;	// (aprs_poll sends it, once it can)
	app_unlock();
	return true;
}

#if KD_TDP4
// Its number is kept where a message's own would be, after a # so that no station's answer can be taken for one to it
void msg_note_out(const char *to, const char *line, int job)
{
	app_lock();
	msg_t *m = msg_new();
	snprintf(m->peer, sizeof(m->peer), "%s", to);
	snprintf(m->text, sizeof(m->text), "%s", line);
	snprintf(m->msgno, sizeof(m->msgno), "#%d", job % 10000);
	m->flags = MSG_READ | MSG_NOTE;
	app_unlock();
}

int msg_job(const msg_t *m) { return m->msgno[0] == '#' && !(m->flags & (MSG_IN | MSG_ACKED | MSG_FAILED)) ? atoi(m->msgno + 1) : 0; }

static void jobs_poll(void)		// (locked)
{
	for (int i = 0; i < nmsg && i < 40; i++) {
		uint8_t st;
		uint32_t done, total;
		bool stopped;
		int job = msg_job(&msgs[i]);
		if (!job)
			continue;
		bool there = companion_progress(job, &st, &done, &total, &stopped);
		if (there && (st == TL_ST_QUEUED || st == TL_ST_SENDING))
			continue;
		msgs[i].flags |= there && st == TL_ST_DELIVERED ? MSG_ACKED : MSG_FAILED;
		dirty_msgs = true;
	}
}
#endif

static void send_ack(const char *to, const char *msgno)
{
	char info[40];
	size_t n = aprs_build_ack(to, msgno, false, info, sizeof(info));
	if (n)
		send_info(info, n);
}

// ---- Stations -----------------------------------------------------------------------------------------------------
static station_t *sta_get(const char *call)
{
	for (int i = 0; i < nsta; i++)
		if (tl_call_equal(sta[i].call, call)) {
			station_t keep = sta[i];
			memmove(&sta[1], &sta[0], sizeof(station_t) * (size_t)i);
			sta[0] = keep;
			return &sta[0];
		}
	if (nsta < STA_MAX)
		nsta++;
	memmove(&sta[1], &sta[0], sizeof(station_t) * (size_t)(nsta - 1));
	memset(&sta[0], 0, sizeof(station_t));
	snprintf(sta[0].call, sizeof(sta[0].call), "%s", call);
	return &sta[0];
}

// ---- From the link ------------------------------------------------------------------------------------------------
// A message to everyone: into the list, but not a second time (each is sent more than once). Called with the app's lock held
static bool all_in(const char *from, const char *text, uint8_t flags)
{
	for (int i = 0; i < nmsg && i < 40; i++)
		if ((msgs[i].flags & (MSG_IN | MSG_ALL)) == (MSG_IN | MSG_ALL) && msgs[i].ms && hw_ms() - msgs[i].ms < ALL_SAME_MS &&
		    tl_call_equal(msgs[i].peer, from) && strcmp(msgs[i].text, text) == 0)
			return false;
	msg_t *m = msg_new();
	snprintf(m->peer, sizeof(m->peer), "%s", from);
	snprintf(m->text, sizeof(m->text), "%s", text);
	m->flags = MSG_IN | MSG_ALL | flags;
	return true;
}

// A line in the messages list from a station: a text that came over the link, or what became of a file (inbox.c)
_Static_assert(INBOX_LINE == MSG_TEXT, "a line of the inbox is a line of the messages list");
static void note_in(void *ctx, const char *src, const char *line)
{
	const char *dst = ctx;		// who it was to
	app_lock();
	if (dst && msg_to_all(dst)) {
		(void)all_in(src, line, MSG_NOTE);
		app_unlock();
		return;
	}
	msg_t *m = msg_new();
	snprintf(m->peer, sizeof(m->peer), "%s", src);
	snprintf(m->text, sizeof(m->text), "%s", line);
	m->flags = MSG_IN | MSG_NOTE;
	app_unlock();
}

// A text or a file from a computer behind another station's radio (Tropo Pi through a DM-32UV, another LilyGO radio's
// computer): the link has put it together and acknowledged its blocks. The text goes in the messages list; the file
// is checked and kept on the card, or in the radio's own flash without one, and a line says where. The card is
// written outside the app's lock
static void link_message(const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len)
{
	if (ptype == TL_PT_TEXT) {
		inbox_text(src, data, len, note_in, (void *)(uintptr_t)dst);
#if !KD_TBEAM1W
	} else if (voice_on_file(src, data, len, note_in, NULL)) {
		// a voice memo, on the radio with a speaker: voice.c has kept it, and plays it if that is set. The tone is
		// for one that waits with nothing else going: never over a recording, or over a memo that is playing
		if (S.beep_msg && !voice_busy())
			hw_beep(1200, 120);
		ui_dirty_from_task();
		return;
#endif
	} else {
		char path[160];
		bool card = hw_sd_ok();
		(void)inbox_file(src, data, len, card ? hw_sd_root() : hw_flash_root(), card ? "card" : "radio", note_in, NULL,
				 path, sizeof(path));
	}
	if (S.beep_msg)
		hw_beep(1200, 120);
	ui_dirty_from_task();
}

void aprs_on_deliver(const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len,
		     uint8_t level, int rssi)
{
	(void)level;
#if HAS_CABLE
	cable_on_deliver(src, dst, ptype, data, len, level, rssi);	// a tablet on the cable has it too
#endif
	if (ptype == TL_PT_TEXT || ptype == TL_PT_FILE) {
		link_message(src, dst, ptype, data, len);
		return;
	}
	app_lock();
	const tl_peer_t *peer = tl_link_peer(&LINK, src);
	if (ptype != TL_PT_AX25) {
		app_unlock();
		return;	// mail and objects: not here
	}
	ax25_frame_t f;
	aprs_parsed_t p;
	if (!ax25_decode(data, len, &f) || !aprs_parse(&f.dst, f.info, f.info_len, &p)) {
		app_unlock();
		return;
	}
	char from[TL_CALL_LEN];
	ax25_addr_format(&f.src, false, from);
	station_t *s = sta_get(from);
	s->ms = hw_ms();
	s->time = app_time();
	s->rssi = (int16_t)rssi;
	s->top = peer ? peer->top : TL_L_SHARED;
	char me[TL_CALL_LEN];
	app_mycall(me);

	if (p.has_pos) {
		s->pos = true;
		s->lat = p.pos.lat;
		s->lon = p.pos.lon;
		s->course = p.pos.course;
		s->speed_kmh = p.pos.speed_kn == APRS_SPEED_NONE ? 0 : (uint16_t)(p.pos.speed_kn * 1852u / 1000u);
		s->sym[0] = p.pos.sym_table;
		s->sym[1] = p.pos.sym_code;
		uint16_t crs = p.pos.course == APRS_COURSE_NONE ? NAV_COURSE_NONE : (uint16_t)(p.pos.course % 360);
		navigate_aprs_heard(from, p.pos.lat, p.pos.lon, crs, true, hw_ms());
	}
	if (p.type == APRS_T_POSITION || p.type == APRS_T_STATUS || p.type == APRS_T_MICE) {
		if (p.text && p.text_len) {
			size_t n = p.text_len < sizeof(s->comment) - 1 ? p.text_len : sizeof(s->comment) - 1;
			memcpy(s->comment, p.text, n);
			s->comment[n] = 0;
		}
	}
	if (p.type == APRS_T_WEATHER || p.type == APRS_T_POSITION) {
		aprs_wx_report_t w;
		if (aprs_parse_weather(&p, &w) && (w.temp_c10 != INT16_MIN || w.baro_hpa10)) {
			s->wx = true;
			s->temp_c10 = w.temp_c10;
			s->rh10 = w.rh10;
			s->baro_hpa10 = w.baro_hpa10;
			weather_report_t r;
			memset(&r, 0, sizeof(r));
			snprintf(r.call, sizeof(r.call), "%s", from);
			r.pos = p.has_pos || s->pos;
			r.lat = p.has_pos ? p.pos.lat : s->lat;
			r.lon = p.has_pos ? p.pos.lon : s->lon;
			r.alt_m = p.has_pos && p.pos.alt_m != APRS_ALT_NONE ? p.pos.alt_m : WEATHER_ALT_NONE;
			r.temp_c10 = w.temp_c10;
			r.rh10 = w.rh10;
			r.baro_hpa10 = w.baro_hpa10;
			r.wind_from = w.wind_from == APRS_COURSE_NONE ? WEATHER_U16_NONE : w.wind_from;
			r.wind_dms = w.wind_mph == APRS_SPEED_NONE ? WEATHER_U16_NONE : (uint16_t)(w.wind_mph * 4470u / 1000u);
			weather_aprs(&r, hw_ms());
		}
	}
	if (p.type == APRS_T_MESSAGE && !p.ack && !p.rej && (msg_to_all(p.addressee) || strncmp(p.addressee, "BLN", 3) == 0)) {
		char text[MSG_TEXT + 1];
		const size_t n = p.text_len < MSG_TEXT ? p.text_len : MSG_TEXT;
		memcpy(text, p.text, n);
		text[n] = 0;
		if (all_in(from, text, 0) && S.beep_msg)
			hw_beep(1200, 120);
	}
	if (p.type == APRS_T_MESSAGE && me[0] && tl_call_equal(p.addressee, me)) {
		if (p.ack || p.rej) {
			for (int i = 0; i < nmsg; i++) {
				msg_t *m = &msgs[i];
				if (!(m->flags & MSG_IN) && tl_call_equal(m->peer, from) && strcmp(m->msgno, p.msgno) == 0) {
					m->flags |= p.ack ? MSG_ACKED : (MSG_REJ | MSG_FAILED);
					m->next_ms = 0;
					dirty_msgs = true;
					break;
				}
			}
		} else {
			// a duplicate (our ack was lost): ack again, store once
			bool dup = false;
			for (int i = 0; i < nmsg && i < 30; i++)
				if ((msgs[i].flags & MSG_IN) && tl_call_equal(msgs[i].peer, from) && p.msgno[0] &&
				    strcmp(msgs[i].msgno, p.msgno) == 0)
					dup = true;
			if (!dup) {
				msg_t *m = msg_new();
				snprintf(m->peer, sizeof(m->peer), "%s", from);
				size_t n = p.text_len < MSG_TEXT ? p.text_len : MSG_TEXT;
				memcpy(m->text, p.text, n);
				m->text[n] = 0;
				snprintf(m->msgno, sizeof(m->msgno), "%s", p.msgno);
				m->flags = MSG_IN;
				if (S.beep_msg)
					hw_beep(1200, 120);
			}
			if (p.msgno[0])
				send_ack(from, p.msgno);
		}
	}
	app_unlock();
	ui_dirty_from_task();
}

// A message of ours on the link moved on. APRS frames go out once and aren't followed; the companion app's files are
void aprs_on_status(int handle, int state, uint32_t done, uint32_t total, uint8_t level)
{
	companion_on_status(handle, state, done, total, level);
	if (handle == BCN.handle && handle > 0 && state != TL_ST_QUEUED && state != TL_ST_SENDING) {
		if (state == TL_ST_SENT)
			BCN.sent++;
		else
			BCN.failed++;
		BCN.handle = 0;
	}
#if HAS_CABLE
	cable_on_status(handle, state, done, total, level);
#endif
}

// ---- Position beacons ---------------------------------------------------------------------------------------------
static void beacon(bool timer)
{
	nav_view_t v;
	app_lock();
	navigate_view(&v);
	app_unlock();
	if (!v.fix) {
		return;
	}
	aprs_report_t r;
	memset(&r, 0, sizeof(r));
	r.pos.lat = v.pos.lat;
	r.pos.lon = v.pos.lon;
	r.pos.course = v.pos.course == NAV_COURSE_NONE ? APRS_COURSE_NONE : (uint16_t)(v.pos.course ? v.pos.course : 360);
	r.pos.speed_kn = v.pos.speed_kmh == NAV_SPEED_NONE ? APRS_SPEED_NONE : (uint16_t)(v.pos.speed_kmh * 1000u / 1852u);
	r.pos.alt_m = v.pos.alt_m == NAV_ALT_NONE ? APRS_ALT_NONE : v.pos.alt_m;
	r.pos.sym_table = '/';
	r.pos.sym_code = '[';	// a person walking
	r.compressed = true;
	r.messaging = true;
	r.comment = S.beacon_text;
	// The Kestrel's weather before the comment, when that is wanted and a reading is fresh: "22.6C 59% 1016hPa", as
	// a DM-32UV with a Kestrel bridged to it sends it and every Tropo radio reads it
	char wx[APRS_COMMENT_MAX + 1];
	weather_t w;
	if (app_send_wx() && weather_local(&w, hw_ms())) {
		uint16_t baro = w.press_hpa10 && v.pos.alt_m != NAV_ALT_NONE ? weather_sea_level(w.press_hpa10, v.pos.alt_m) : 0;
		aprs_build_wx_text(w.temp_c10 == WEATHER_TEMP_NONE ? INT16_MIN : w.temp_c10,
				   w.rh10 == WEATHER_U16_NONE ? 0xFFFF : w.rh10, baro, S.beacon_text, wx, sizeof(wx));
		r.comment = wx;
	}
	char info[120];
	size_t n = aprs_build_position(&r, info, sizeof(info));
	if (n) {
		app_lock();
		int h = send_info(info, n);
		if (h > 0) {
			BCN.ms = hw_ms();
			BCN.handle = h;
			BCN.timer = timer;
			snprintf(BCN.info, sizeof(BCN.info), "%.*s", (int)n, info);
		} else {
			BCN.failed++;
		}
		app_unlock();
	}
	beacon_ms = hw_ms();
}

void aprs_beacon_now(void) { beacon(false); }

void aprs_start(void)
{
	nmsg = 0;
	nsta = 0;
	msgs_load();
	beacon_ms = hw_ms();
}

void aprs_poll(void)
{
	uint32_t now = hw_ms();
	const bool up = link_up();
	app_lock();
	for (int i = 0; up && i < nmsg && i < 40; i++) {
		msg_t *m = &msgs[i];
		if ((m->flags & (MSG_IN | MSG_ACKED | MSG_FAILED)) || !m->next_ms || (int32_t)(now - m->next_ms) < 0)
			continue;
		if (m->tries >= 4) {	// the first try and three more, as the DM-32UV
			m->flags |= MSG_FAILED;
			m->next_ms = 0;
			dirty_msgs = true;
		} else {
			tx_message(m);
		}
	}
#if KD_TDP4
	jobs_poll();
#endif
	bool save = dirty_msgs;
	dirty_msgs = false;
	app_unlock();
	if (save)
		msgs_save();
	if (S.beacon_min && up && now - beacon_ms > S.beacon_min * 60000u)
		beacon(true);
}
