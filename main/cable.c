// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Copyright (c) 2026 The Tramper Nav Basic Authors (NAV and PKT are their debug link's)
//
// The USB cable to a tablet or a computer: see cable.h and docs/cable.md. One task at a time calls cable_feed; what the link
// tells comes from the radio task, so everything the two share is under the app's lock.
#include "cable.h"
#include "companion.h"
#include "cw.h"
#include "renew.h"
#include "aprs/ax25.h"
#include "aprs/aprs_fmt.h"
#include "position/nmea.h"
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
// What waits here waits beside the chip: forty messages would fill the memory inside it, which the Wi-Fi and Bluetooth need
#define KEEP(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#else
#define KEEP(n) malloc(n)
#endif

enum {	// commands: those a DM-32UV has too, by its numbers; and this radio's own
	C_PING = 0x01, C_VERSION = 0x02, C_LOG = 0x06, C_VIEW = 0x09, C_CHIP = 0x0B, C_APRS = 0x11, C_NAV = 0x29, C_PKT = 0x2B,
	C_LINK = 0x2F, C_BOARD = 0x70, C_PROG = 0x71, C_ERROR = 0xFF
};
#define REPLY 0x80u
enum { ST_OK, ST_UNKNOWN, ST_BAD_ARG, ST_BUSY, ST_UNAVAILABLE, ST_BAD_CRC, ST_TOO_LONG, ST_REFUSED };

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v)
{
	put16(p, (uint16_t)v);
	put16(p + 2, (uint16_t)(v >> 16));
}
static size_t status(uint8_t *o, uint8_t st)
{
	o[0] = st;
	return 1;
}

// Text into a reply: never past its end
typedef struct {
	char *b;
	size_t n, max;
} txt_t;
static void txt(txt_t *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void txt(txt_t *t, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(t->b + t->n, t->max - t->n, fmt, ap);
	va_end(ap);
	if (n > 0)
		t->n = t->n + (size_t)n < t->max ? t->n + (size_t)n : t->max - 1u;
}

static int now_way;		// which way in is being answered

// ---- The log: whole lines, the oldest thrown away when it is full ------------------------------------------------------
// A line can come from any task, whatever locks that one holds, so it waits for nobody: one that comes just while the log is
// read, or while another is put there, is lost
#define LOG_MAX 4096u
static EXT_BSS char lg[LOG_MAX];
static size_t lg_n;
static uint32_t lg_lost;
static atomic_flag lg_busy = ATOMIC_FLAG_INIT;
static atomic_uint lg_missed;

void cable_log(const char *line)
{
	size_t n = strlen(line);
	if (atomic_flag_test_and_set(&lg_busy)) {
		atomic_fetch_add(&lg_missed, 1);
		return;
	}
	if (n < LOG_MAX) {
		while (lg_n + n > LOG_MAX) {
			size_t cut = 0;
			while (cut < lg_n && lg[cut] != '\n')
				cut++;
			cut += cut < lg_n;
			memmove(lg, lg + cut, lg_n - cut);
			lg_n -= cut;
			lg_lost++;
		}
		memcpy(lg + lg_n, line, n);
		lg_n += n;
	}
	atomic_flag_clear(&lg_busy);
}

static size_t c_log(uint8_t *o, size_t cap)
{
	if (atomic_flag_test_and_set(&lg_busy)) {	// (just while a line is put there: it is asked for again)
		memset(o, 0, 6);
		o[5] = 1;
		return 6;
	}
	size_t n = lg_n < cap - 6u ? lg_n : cap - 6u;
	while (n < lg_n && n && lg[n - 1] != '\n')
		n--;
	o[0] = ST_OK;
	put32(o + 1, lg_lost + atomic_exchange(&lg_missed, 0));
	memcpy(o + 6, lg, n);
	memmove(lg, lg + n, lg_n - n);
	lg_n -= n;
	lg_lost = 0;
	o[5] = lg_n != 0;
	atomic_flag_clear(&lg_busy);
	return n + 6u;
}

// ---- Who it is -------------------------------------------------------------------------------------------------------
static size_t c_version(uint8_t *o, size_t cap)
{
	txt_t t = { (char *)o + 1, 0, cap - 1u };
	o[0] = ST_OK;
	txt(&t, "proto=1\nview=6\ngit=%s\nboard=%s\nradio=%s\n", board_build(), board_name(), board_radio());
	renew_t p;
	renew_view(&p);
	// (a relay has no GPS and no room for a track, and nothing on its board can switch it off)
	txt(&t, "features=%sPACKET,LINK_MSG,BOARD,MSG_ALL%s%s\nuptime_ms=%lu\nreq_max=%u\nreply_max=%u\n", KD_RELAY ? "" : "NAV,NAV_FORGET,",
	    KD_RELAY ? "" : ",POWER_OFF,SKY", p.room ? ",PROGRAM" : "", (unsigned long)hw_ms(), CABLE_REQ_MAX, CABLE_REPLY_MAX);
	return 1u + t.n;
}

static size_t c_chip(uint8_t *o)
{
	memset(o, 0, 30);
	board_id(o + 7);
	o[29] = 2;	// the chip's family: an ESP32 (0 and 1 are the DM-32UV's kinds)
	return 30;
}

// ---- The radio's state as key=value lines: what the tablet's APRS page reads ---------------------------------------------
enum { V_CORE = 0, V_APRS = 13, V_APRS_SET = 14 };

static size_t c_view(const uint8_t *q, uint16_t n, uint8_t *o, size_t cap)
{
	if (n < 1)
		return status(o, ST_BAD_ARG);
	txt_t t = { (char *)o + 6, 0, cap - 6u };
	char me[TL_CALL_LEN];
	nav_view_t v;
	app_mycall(me);
	app_where(&v);
	o[0] = ST_OK;
	put32(o + 1, hw_ms());
	switch (q[0]) {
	case V_CORE:
		o[5] = V_APRS;
		txt(&t, "section=core\nview=6\nstate=%s\nrx_hz=%lu\ntx_hz=%lu\nrssi_dbm=%d\nnoise=%d\npower_dbm=%d\n",
		    !S.radio_on || !R.present ? "off" : R.state == RADIO_TX ? "tx" : "rx", (unsigned long)S.freq_hz,
		    (unsigned long)S.freq_hz, R.last_rssi, R.noise, S.power_dbm);
		break;
	case V_APRS:
		o[5] = V_APRS_SET;
		app_lock();
		// way=link: its APRS goes over the link, on the link's channel, not on 144.575
		txt(&t, "section=aprs\naprs.built=1\naprs.way=link\naprs.call=%s\naprs.block=%s\naprs.freq_hz=%lu\n", me,
		    !me[0] ? "no_call" : !S.radio_on || !R.present ? "radio_off" : !v.fix && !KD_RELAY ? "no_position" : "ok",
		    (unsigned long)S.freq_hz);
		txt(&t, "aprs.pos_valid=%u\naprs.last_ms=%lu\naprs.last_why=%s\naprs.last_info=%s\n", v.fix, (unsigned long)BCN.ms,
		    BCN.ms ? BCN.timer ? "time" : "manual" : "", BCN.info);
		txt(&t, "aprs.rf_sent=%lu\naprs.rf_failed=%lu\naprs.rf_busy=0\naprs.dmr_sent=0\naprs.rf_fail=\n",
		    (unsigned long)BCN.sent, (unsigned long)BCN.failed);
		app_unlock();
		break;
	case V_APRS_SET:
		o[5] = 0xFF;
		txt(&t, "section=aprs_set\nset.aprs_tx=%u\nset.aprs_ssid=%u\nset.aprs_symbol=/[\nset.aprs_path=\nset.aprs_wx=%u\n"
		    "set.aprs_interval_s=%u\nset.aprs_link_hz=%lu\n", S.beacon_min != 0, S.ssid, board_beacon_wx() ? 0u : 1u,
		    S.beacon_min * 60u, (unsigned long)S.freq_hz);
		break;
	default:
		return status(o, ST_BAD_ARG);
	}
	return 6u + t.n;
}

static size_t c_aprs(const uint8_t *q, uint16_t n, uint8_t *o)
{
	enum { OP_NOW = 1, OP_SET = 5 };
	enum { F_SSID = 3, F_WX = 27, F_LINK_HZ = 29 };
	if (n == 1 && q[0] == OP_NOW) {
		nav_view_t v;
		app_where(&v);
		if (!S.call[0] || !S.radio_on || !R.present || (!v.fix && !KD_RELAY))	// (a relay says that it is there without one)
			return status(o, ST_REFUSED);
		aprs_beacon_now();
		return status(o, ST_OK);
	}
	if (n != 6 || q[0] != OP_SET)
		return status(o, ST_BAD_ARG);
	uint32_t val = get32(q + 2);
	bool ok = false;
	switch (q[1]) {
	case F_SSID: ok = val <= 15 && board_set_ssid((int)val); break;
	case F_WX:	// 0 in the beacon's comment, 1 left out. (2, as a weather station, isn't here)
		ok = val <= 1;
		if (ok)
			board_set_beacon_wx(val == 0);
		break;
	case F_LINK_HZ: ok = board_set_freq(val); break;
	default: break;
	}
	return status(o, ok ? ST_OK : ST_BAD_ARG);
}

// ---- NAV: what the navigation keeps (from Tramper Nav Basic's core/debuglink/debuglink_nav.c) -------------------------------
#define INFO_LEN 79u
#define TRACK_HDR 9u
#define LIST_HDR 4u
#define PT_SIZE 15u
#define NO_PLACE 0xFFFFFFFFu
#define SLOT_END 0xFFFFu

static void put_at(uint8_t *p, const nav_track_at_t *at)
{
	put32(p, at->seq);
	put16(p + 4, at->idx);
}

static size_t nav_info(const nav_view_t *v, uint8_t *o)
{
	memset(o, 0, INFO_LEN);
	o[1] = 1;	// the version of these answers
	o[2] = (uint8_t)((v->ready ? 1u : 0u) | (v->fix ? 2u : 0u) | (v->log_on ? 4u : 0u) | (v->gps_lock ? 8u : 0u) | (v->moving ? 16u : 0u));
	put16(o + 3, v->wpt_count);
	o[5] = (uint8_t)v->course_count;
	put32(o + 6, v->points);
	put32(o + 10, v->capacity);
	nav_track_at_t a = { NO_PLACE, 0xFFFFu }, b = a;
	if (!navigate_track_ends(&a, &b)) {
		a.seq = b.seq = NO_PLACE;
		a.idx = b.idx = 0xFFFFu;
	}
	put_at(o + 14, &a);
	put_at(o + 20, &b);
	const nav_fix_t *f = &v->pos;
	bool had = f->time != 0 || f->lat != 0 || f->lon != 0;	// a fix since start-up, fresh or not
	put32(o + 26, (uint32_t)f->lat);
	put32(o + 30, (uint32_t)f->lon);
	put16(o + 34, (uint16_t)f->alt_m);
	put32(o + 36, f->time);
	put16(o + 40, f->speed_kmh);
	put16(o + 42, f->course);
	put16(o + 44, f->hdop10);
	o[46] = f->sats;
	o[47] = f->mode;
	put32(o + 48, had ? hw_ms() - v->fix_ms : NO_PLACE);
	o[52] = (uint8_t)(f->time != 0 ? nav_zone_q(v->set.utc_q, f->time) : v->set.utc_q);
	put32(o + 53, v->trip.odo_m);
	put32(o + 57, v->trip.moving_s);
	put32(o + 61, v->trip.stopped_s);
	put16(o + 65, v->trip.max_kmh);
	put16(o + 67, (uint16_t)v->trip.alt_max);
	put16(o + 69, (uint16_t)v->trip.alt_min);
	put32(o + 71, v->trip.ascent_m);
	put32(o + 75, v->trip.descent_m);
	return INFO_LEN;
}

typedef struct {
	uint8_t *o;
	size_t n, cap;
	uint16_t from, next;
	uint8_t count;
} list_t;

static bool add_point(const nav_point_t *p, const nav_track_at_t *at, void *ctx)
{
	(void)at;
	list_t *l = ctx;
	uint8_t *o = l->o + l->n;
	put32(o, (uint32_t)p->lat);
	put32(o + 4, (uint32_t)p->lon);
	put32(o + 8, p->time);
	put16(o + 12, (uint16_t)p->alt_m);
	o[14] = p->seg_start ? 1u : 0u;
	l->n += PT_SIZE;
	l->count++;
	return true;
}

static size_t nav_track(const uint8_t *q, uint16_t n, uint8_t *o, size_t cap)
{
	if (n != 8u)
		return status(o, ST_BAD_ARG);
	nav_track_at_t after = { get32(q + 1), get16(q + 5) }, end = { NO_PLACE, 0xFFFFu }, a, b;
	uint32_t room = (uint32_t)((cap - TRACK_HDR) / PT_SIZE), max;
	if (room > 255u)
		room = 255u;
	max = q[7] != 0 && q[7] < room ? q[7] : room;
	list_t l = { .o = o, .n = TRACK_HDR };
	bool from_oldest;
	(void)navigate_track_after(after.seq == NO_PLACE ? NULL : &after, max, &from_oldest, &end, add_point, &l);
	bool more = l.count != 0 && navigate_track_ends(&a, &b) && (end.seq < b.seq || (end.seq == b.seq && end.idx < b.idx));
	o[0] = ST_OK;
	o[1] = (uint8_t)((from_oldest ? 1u : 0u) | (more ? 2u : 0u));
	o[2] = l.count;
	put_at(o + 3, &end);
	return l.n;
}

static size_t nav_forget(const uint8_t *q, uint16_t n, uint8_t *o)
{
	if (n != 9u)
		return status(o, ST_BAD_ARG);
	uint32_t from = get32(q + 1), to = get32(q + 5);
	uint8_t waiting;
	uint16_t done;
	if (from != 0 || to != 0) {
		if (to <= from)
			return status(o, ST_BAD_ARG);
		if (!navigate_track_forget(from, to)) {
			navigate_track_forgets(&waiting, &done);
			return status(o, waiting >= NAV_FORGET_MAX ? ST_BUSY : ST_UNAVAILABLE);
		}
	}
	navigate_track_forgets(&waiting, &done);
	o[0] = ST_OK;
	o[1] = waiting;
	put16(o + 2, done);
	return 4;
}

static size_t name_len(const char *name)
{
	size_t n = 0;
	while (n < NAV_NAME_LEN && name[n] != 0)
		n++;
	return n;
}

static bool add_wpt(const nav_wpt_t *w, void *ctx)
{
	list_t *l = ctx;
	if (w->slot < l->from)
		return true;
	size_t n = name_len(w->name);
	if (l->n + 18u + n > l->cap || l->count == 255u) {
		l->next = w->slot;	// the next reply starts here
		return false;
	}
	uint8_t *o = l->o + l->n;
	put16(o, w->number);
	o[2] = w->symbol;
	put32(o + 3, (uint32_t)w->lat);
	put32(o + 7, (uint32_t)w->lon);
	put16(o + 11, (uint16_t)w->alt_m);
	put32(o + 13, w->time);
	o[17] = (uint8_t)n;
	memcpy(o + 18, w->name, n);
	l->n += 18u + n;
	l->count++;
	return true;
}

static nav_course_t course;	// (100 bytes of points: off the stack)
static bool add_course(const nav_course_brief_t *b, void *ctx)
{
	list_t *l = ctx;
	if (b->slot < l->from || !navigate_course_at(b->slot, &course))
		return true;
	size_t n = name_len(course.name), need = 4u + n + 2u * course.count;
	if (l->n + need > l->cap || l->count == 255u) {
		l->next = b->slot;
		return false;
	}
	uint8_t *o = l->o + l->n;
	put16(o, course.number);
	o[2] = (uint8_t)n;
	memcpy(o + 3, course.name, n);
	o[3 + n] = course.count;
	for (uint8_t i = 0; i < course.count; i++)
		put16(o + 4 + n + 2u * i, course.points[i]);
	l->n += need;
	l->count++;
	return true;
}

static size_t c_nav(const uint8_t *q, uint16_t n, uint8_t *o, size_t cap)
{
	enum { OP_INFO, OP_TRACK, OP_WPTS, OP_COURSES, OP_FORGET };
	static nav_view_t v;
	if (n < 1)
		return status(o, ST_BAD_ARG);
	navigate_view(&v);
	if (!v.ready && q[0] != OP_INFO)
		return status(o, ST_UNAVAILABLE);
	switch (q[0]) {
	case OP_INFO: return n == 1 ? nav_info(&v, o) : status(o, ST_BAD_ARG);
	case OP_TRACK: return nav_track(q, n, o, cap);
	case OP_WPTS:
	case OP_COURSES: {
		if (n != 3u)
			return status(o, ST_BAD_ARG);
		list_t l = { o, LIST_HDR, cap, get16(q + 1), SLOT_END, 0 };
		if (q[0] == OP_WPTS)
			(void)navigate_wpt_each(add_wpt, &l);
		else
			(void)navigate_course_each(add_course, &l);
		o[0] = ST_OK;
		put16(o + 1, l.next);
		o[3] = l.count;
		return l.n;
	}
	case OP_FORGET: return nav_forget(q, n, o);
	default: return status(o, ST_BAD_ARG);
	}
}

// ---- PKT: AX.25 frames, over the link instead of a 1200 baud modem; and the APRS messages list ----------------------------
#define FR_MAX 8192u
#define PKT_KEEP_MS 30000u	// packet mode ends by itself this long after the computer last asked for it
#define PKT_OUT 4		// frames of the computer's waiting to go at once: the link has other business too
static EXT_BSS uint8_t fr[FR_MAX];	// frames heard: a length (2 bytes), the frame
static size_t fr_n;
static uint32_t pkt_until, pkt_heard, pkt_sent, pkt_dropped, pkt_lost;
static bool pkt_asked;
static int pkt_h[PKT_OUT];		// the link's handles of those waiting (0: free)
static uint8_t stage[AX25_FRAME_MAX];

static bool pkt_on(void) { return pkt_asked && S.radio_on && R.present && !cw_on() && ms_ahead(hw_ms(), pkt_until); }

static void pkt_frame(const uint8_t *p, uint32_t n)	// (locked)
{
	pkt_heard++;
	if (!pkt_on() || n == 0 || n > AX25_FRAME_MAX)
		return;
	while (fr_n + n + 2u > FR_MAX) {	// the oldest makes room
		size_t k = 2u + get16(fr);
		memmove(fr, fr + k, fr_n - k);
		fr_n -= k;
		pkt_lost++;
	}
	put16(fr + fr_n, (uint16_t)n);
	memcpy(fr + fr_n + 2u, p, n);
	fr_n += n + 2u;
}

static int pkt_waiting(void)
{
	int n = 0;
	for (int i = 0; i < PKT_OUT; i++)
		n += pkt_h[i] != 0;
	return n;
}

// An entry of the messages list, as the computer knows it again: when it was stored, by the clock (which a restart
// doesn't change), else by this start's milliseconds. 0: from before the restart, and no telling when
static uint32_t msg_id(const msg_t *m) { return m->time ? m->time : m->ms; }
static bool msg_age(const msg_t *m, uint32_t *s)
{
	uint32_t t = app_time();
	if (m->ms)
		*s = (hw_ms() - m->ms) / 1000u;
	else if (m->time && t >= m->time)
		*s = t - m->time;
	else
		return false;
	return true;
}
static uint8_t msg_state(const msg_t *m)
{
	return m->flags & MSG_IN ? 0 : m->flags & MSG_ACKED ? 2 : m->flags & MSG_REJ ? 5 : m->flags & MSG_FAILED ? 4 : m->next_ms ? 1 : 3;
}

// Moves whenever the list, or anything about an entry of it, does
static uint32_t msg_serial(void)
{
	uint32_t h = 2166136261u;
	uint32_t age;
	for (int i = 0; i < msg_count() && i < 40; i++) {
		const msg_t *m = msg_at(i);
		if ((m->flags & MSG_NOTE) || !msg_id(m) || !msg_age(m, &age))
			continue;
		h = (h ^ msg_id(m)) * 16777619u;
		h = (h ^ (uint32_t)(msg_state(m) << 1 | (m->flags & MSG_READ ? 1u : 0u))) * 16777619u;
	}
	return h ? h : 1;
}

static size_t pkt_msgs(uint8_t *o, size_t cap)
{
	size_t n = 2;
	uint8_t count = 0;
	uint32_t age;
	app_lock();
	for (int i = 0; i < msg_count() && count < 40; i++) {
		const msg_t *m = msg_at(i);
		if ((m->flags & MSG_NOTE) || !msg_id(m) || !msg_age(m, &age))
			continue;	// a text or a file of the link's goes the link's way
		size_t c = strlen(m->peer), no = strlen(m->msgno), t = strlen(m->text);
		if (n + 13u + c + no + t > cap)
			break;
		o[n] = msg_state(m);
		o[n + 1] = (uint8_t)((m->flags & MSG_READ ? 1u : 0u) | (m->flags & MSG_ALL ? 2u : 0u));	// 2: to everyone
		put32(o + n + 2, msg_id(m));
		put32(o + n + 6, age);
		n += 10;
		const char *const f[3] = { m->peer, m->msgno, m->text };
		const size_t k[3] = { c, no, t };
		for (int j = 0; j < 3; j++) {
			o[n++] = (uint8_t)k[j];
			memcpy(o + n, f[j], k[j]);
			n += k[j];
		}
		count++;
	}
	app_unlock();
	o[0] = ST_OK;
	o[1] = count;
	return n;
}

// The entry the computer read as number at with id: its place in the list, or -1 when the list has moved
static int msg_find(uint8_t at, uint32_t id)
{
	uint32_t age;
	int k = 0;
	for (int i = 0; i < msg_count(); i++) {
		const msg_t *m = msg_at(i);
		if ((m->flags & MSG_NOTE) || !msg_id(m) || !msg_age(m, &age))
			continue;
		if (k++ == at)
			return msg_id(m) == id ? i : -1;
	}
	return -1;
}

static size_t c_pkt(const uint8_t *q, uint16_t n, uint8_t *o, size_t cap)
{
	enum { OP_POLL, OP_READ, OP_PUT, OP_SEND, OP_MSGS, OP_MSG_SEND, OP_MSG_READ, OP_MSG_DEL };
	enum { SEND_OK, SEND_OFF, SEND_NOT_AX25, SEND_NOT_OURS, SEND_NO_CALL, SEND_CHANNEL, SEND_FULL };
	if (n < 1)
		return status(o, ST_BAD_ARG);
	switch (q[0]) {
	case OP_POLL: {
		if (n != 2 || q[1] > 2)
			return status(o, ST_BAD_ARG);
		char me[TL_CALL_LEN];
		app_mycall(me);
		app_lock();
		if (q[1] < 2) {
			pkt_asked = q[1] == 1;
			pkt_until = hw_ms() + PKT_KEEP_MS;
			if (!pkt_asked)
				fr_n = 0;
		}
		bool up = S.radio_on && R.present, can = up && me[0] && !cw_on();
		int waiting = pkt_waiting();
		o[0] = ST_OK;
		o[1] = 1;
		o[2] = (uint8_t)((pkt_on() ? 1u : 0u) | (up ? 4u : 0u) | (waiting && R.state == RADIO_TX ? 16u : 0u) | (can ? 64u : 0u));
		put32(o + 3, S.freq_hz);
		put32(o + 7, can ? S.freq_hz : 0);
		put16(o + 11, (uint16_t)fr_n);
		o[13] = (uint8_t)waiting;
		o[14] = (uint8_t)(PKT_OUT - waiting);
		put32(o + 15, pkt_heard);
		put32(o + 19, pkt_sent);
		put32(o + 23, pkt_dropped);
		put32(o + 27, pkt_lost);
		put32(o + 31, msg_serial());
		app_unlock();
		size_t k = strlen(me);
		o[35] = (uint8_t)k;
		memcpy(o + 36, me, k);
		return 36u + k;
	}
	case OP_READ: {
		if (n != 1)
			return status(o, ST_BAD_ARG);
		size_t at = 0;
		uint8_t count = 0;
		app_lock();
		while (at < fr_n && count < 255) {
			size_t k = 2u + get16(fr + at);
			if (2u + at + k > cap)
				break;
			at += k;
			count++;
		}
		memcpy(o + 2, fr, at);
		memmove(fr, fr + at, fr_n - at);
		fr_n -= at;
		app_unlock();
		o[0] = ST_OK;
		o[1] = count;
		return 2u + at;
	}
	case OP_PUT: {
		size_t at = n >= 3 ? get16(q + 1) : 0;
		if (n < 3 || at + n - 3u > sizeof(stage))
			return status(o, ST_BAD_ARG);
		memcpy(stage + at, q + 3, n - 3u);
		return status(o, ST_OK);
	}
	case OP_SEND: {
		size_t k = n == 3 ? get16(q + 1) : 0;
		if (k == 0 || k > sizeof(stage))
			return status(o, ST_BAD_ARG);
		ax25_frame_t f;
		uint8_t why = SEND_OK;
		o[0] = ST_OK;
		app_lock();
		int slot = 0;
		while (slot < PKT_OUT && pkt_h[slot])
			slot++;
		if (!pkt_on())
			why = SEND_OFF;
		else if (!ax25_decode_addrs(stage, k, &f))
			why = SEND_NOT_AX25;
		else if (!S.call[0])
			why = SEND_NO_CALL;
		else if (strcmp(f.src.call, S.call) != 0)
			why = SEND_NOT_OURS;	// every frame carries this station's own callsign
		else if (slot == PKT_OUT || tl_link_queued(&LINK) + 2u > TL_MAX_OUT)
			why = SEND_FULL;
		else {
			int h = radio_send(TL_CALL_ALL, TL_PT_AX25, stage, (uint32_t)k, false);
			if (h > 0)
				pkt_h[slot] = h;
			else
				why = SEND_FULL;
		}
		app_unlock();
		o[1] = why;
		return 2;
	}
	case OP_MSGS: return n == 1 ? pkt_msgs(o, cap) : status(o, ST_BAD_ARG);
	case OP_MSG_SEND: {
		char line[TL_CALL_LEN + 1 + MSG_TEXT + 1];
		size_t k = n == 4 ? get16(q + 2) : 0;
		if (k < 3 || k >= sizeof(line))
			return status(o, ST_BAD_ARG);
		memcpy(line, stage, k);
		line[k] = 0;
		char *sp = strchr(line, ' ');
		if (!sp || sp == line || !sp[1] || strlen(line) != k)
			return status(o, ST_BAD_ARG);
		*sp++ = 0;
		// (its own acks and tries: the options, an ack asked for or our position added, are a DM-32UV's)
		return status(o, companion_send_msg(line, sp) == COMP_OK ? ST_OK : ST_REFUSED);
	}
	case OP_MSG_READ:
	case OP_MSG_DEL: {
		if (n != 6)
			return status(o, ST_BAD_ARG);
		app_lock();
		int i = msg_find(q[1], get32(q + 2));
		if (i >= 0 && q[0] == OP_MSG_READ)
			msg_mark_one(i);
		else if (i >= 0)
			msg_delete_one(i);
		app_unlock();
		ui_dirty_from_task();
		return status(o, i >= 0 ? ST_OK : ST_BAD_ARG);
	}
	default: return status(o, ST_BAD_ARG);
	}
}

// ---- LINK: messages and files, whole ------------------------------------------------------------------------------------
// What came over the link for this station waits for the computer, the oldest first, until it says it has it (or, past
// HELD_BYTES, the newest push it out: texts and files are in the radio's own list and flash all the same)
#define HELD_N 40
#define HELD_BYTES (1024u * 1024u)
typedef struct {
	uint32_t seq, ms, len;
	uint8_t ptype, level;
	int16_t rssi;
	char src[TL_CALL_LEN], dst[TL_CALL_LEN];
	uint8_t *data;
} held_t;
static EXT_BSS held_t held[HELD_N];
static int nheld;
static uint32_t held_bytes, held_seq, held_lost;

static void held_drop(int i)
{
	held_bytes -= held[i].len;
	free(held[i].data);
	nheld--;
	memmove(&held[i], &held[i + 1], sizeof(held_t) * (size_t)(nheld - i));
}

static void hold(const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len, uint8_t level, int rssi)
{
	if (len == 0 || len > HELD_BYTES)
		return;
	while (nheld && (nheld == HELD_N || held_bytes + len > HELD_BYTES)) {
		held_drop(0);
		held_lost++;
	}
	held_t *h = &held[nheld];
	memset(h, 0, sizeof(*h));
	h->data = KEEP(len);
	if (!h->data) {
		held_lost++;
		return;
	}
	memcpy(h->data, data, len);
	h->seq = ++held_seq;
	h->ms = hw_ms();
	h->len = len;
	h->ptype = ptype;
	h->level = level;
	h->rssi = (int16_t)rssi;
	snprintf(h->src, sizeof(h->src), "%s", src);
	snprintf(h->dst, sizeof(h->dst), "%s", dst);
	held_bytes += len;
	nheld++;
}

void cable_on_deliver(const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len, uint8_t level, int rssi)
{
	app_lock();
	if (ptype == TL_PT_AX25)
		pkt_frame(data, len);
	else if (cable_there() || (ptype != TL_PT_MAIL && board_keeps()))	// (mail is a conversation: not with one that isn't there)
		hold(src, dst, ptype, data, len, level, rssi);
	app_unlock();
}

int cable_held(void)
{
	app_lock();
	int n = nheld;
	app_unlock();
	return n;
}

// The computer's own messages on the link, the newest first
#define JOBS 8
typedef struct {
	uint32_t id;			// the computer's number for it
	int handle;			// the link's (0: free)
	uint8_t state, level;
	uint32_t done, total, air_ms;
} cjob_t;
static cjob_t cj[JOBS];
static uint8_t *msg_buf;		// the one being put together
static uint32_t msg_len, msg_got, msg_id_, msg_crc, msg_air;
static uint8_t msg_ptype;
static bool msg_rel;
static char msg_dst[TL_CALL_LEN];

static bool cj_going(const cjob_t *j) { return j->handle && (j->state == TL_ST_QUEUED || j->state == TL_ST_SENDING); }

void cable_on_status(int handle, int state, uint32_t done, uint32_t total, uint8_t level)
{
	(void)total;
	app_lock();
	for (int i = 0; i < JOBS; i++) {
		if (!cj_going(&cj[i]) || cj[i].handle != handle)
			continue;
		cj[i].state = (uint8_t)state;
		cj[i].done = done;
		if (level < TL_L_COUNT && state != TL_ST_FAILED)
			cj[i].level = level;
		uint32_t air = tl_link_air_ms(&LINK, handle);
		if (air > cj[i].air_ms)
			cj[i].air_ms = air;
	}
	for (int i = 0; i < PKT_OUT; i++)
		if (pkt_h[i] == handle && state != TL_ST_QUEUED && state != TL_ST_SENDING) {
			pkt_h[i] = 0;
			if (state == TL_ST_SENT)
				pkt_sent++;
			else
				pkt_dropped++;
		}
	app_unlock();
}

static void msg_drop(void)
{
	free(msg_buf);
	msg_buf = NULL;
	msg_len = 0;
}

// Why a message can't go: a code of the companion app's, and its sentence for the page
static size_t say(uint8_t *o, size_t cap, int e)
{
	txt_t t = { (char *)o + 2, 0, cap - 2u };
	o[0] = ST_OK;
	o[1] = (uint8_t)e;
	txt(&t, "%s", companion_err(e));
	return 2u + t.n;
}

static int msg_check(const char *to, bool rel, uint32_t len, char call[TL_CALL_LEN])
{
	bool all = strcmp(to, TL_CALL_ALL) == 0;
	int e = companion_ready(all ? NULL : to, call);
	if (e)
		return e;
	if (all) {
		if (rel)
			return COMP_E_CALL;
		snprintf(call, TL_CALL_LEN, "%s", TL_CALL_ALL);
	}
	if (len == 0)
		return COMP_E_EMPTY;
	if (len > TL_MAX_MSG)
		return COMP_E_BIG;
	app_lock();
	uint32_t least = rel ? tl_link_least_air_ms(&LINK, call, len) : tl_least_air_ms(S.calling, S.calling, len, 0);
	if (least > APP_AIR_MAX_MS)
		e = COMP_E_AIR;
	else if (tl_link_queued(&LINK) + 2u > TL_MAX_OUT)
		e = COMP_E_BUSY;
	app_unlock();
	return e;
}

static size_t link_poll(uint8_t *o)
{
	char me[TL_CALL_LEN];
	app_mycall(me);
	app_lock();
	bool on = S.radio_on && R.present && !cw_on();
	int going = 0, coming = 0;
	for (int i = 0; i < JOBS; i++)
		going += cj_going(&cj[i]);
	for (int i = 0; i < TL_MAX_IN; i++)
		coming += LINK.in[i].used && hw_ms() - LINK.in[i].last_ms < 30000u;
	memset(o, 0, 45);
	o[1] = 1;
	// always taking what is sent to it, and always on the link's channel, unless the radio is off or keying Morse
	o[2] = (uint8_t)((on ? 1u | 2u | 4u : 0u) | (going ? 8u : 0u) | (LINK.ack.due ? 16u : 0u));
	put32(o + 3, S.freq_hz);
	put32(o + 13, LINK.stat_rx);
	put32(o + 21, LINK.stat_bad_blk);
	put32(o + 25, LINK.stat_tx);
	put32(o + 37, held_lost);
	o[41] = LINK.cfg.top;
	o[42] = LINK.cfg.calling;
	size_t k = strlen(me), n = 45u + k;
	o[44] = (uint8_t)k;
	memcpy(o + 45, me, k);
	o[n++] = (uint8_t)nheld;	// messages waiting for the computer
	o[n++] = (uint8_t)going;	// its own, going
	o[n++] = (uint8_t)coming;	// ... and coming in
	app_unlock();
	return n;
}

static size_t c_link(const uint8_t *q, uint16_t n, uint8_t *o, size_t cap)
{
	enum { OP_POLL = 0, OP_BEGIN = 16, OP_DATA, OP_GO, OP_JOBS, OP_CANCEL, OP_NEXT, OP_TAKE, OP_COMING, OP_PEERS, OP_SEEN };
	if (n < 1)
		return status(o, ST_BAD_ARG);
	switch (q[0]) {
	case OP_POLL: return n == 2 && q[1] <= 2 ? link_poll(o) : status(o, ST_BAD_ARG);
	case OP_BEGIN: {	// id u32, type u8, flags u8 (1: acknowledged), air u32 (ms), length u32, CRC-32 u32, the station
		char to[TL_CALL_LEN + 2], call[TL_CALL_LEN] = "";
		if (n < 20 || n - 19u >= sizeof(to))
			return status(o, ST_BAD_ARG);
		memcpy(to, q + 19, n - 19u);
		to[n - 19u] = 0;
		msg_drop();
		uint32_t len = get32(q + 11);
		bool rel = q[6] & 1;
		int e = msg_check(to, rel, len, call);
		if (e)
			return say(o, cap, e);
		msg_buf = KEEP(len);
		if (!msg_buf)
			return say(o, cap, COMP_E_MEM);
		msg_id_ = get32(q + 1);
		msg_ptype = q[5];
		msg_rel = rel;
		msg_air = get32(q + 7);
		msg_len = len;
		msg_crc = get32(q + 15);
		msg_got = 0;
		snprintf(msg_dst, sizeof(msg_dst), "%s", call);
		return say(o, cap, COMP_OK);
	}
	case OP_DATA: {		// offset u32, bytes: in order, each piece where the last one ended (one sent again is fine)
		uint32_t at = n >= 6 ? get32(q + 1) : 0;
		if (n < 6 || !msg_buf || at > msg_got || at + (n - 5u) > msg_len)
			return status(o, ST_BAD_ARG);
		memcpy(msg_buf + at, q + 5, n - 5u);
		if (at + n - 5u > msg_got)
			msg_got = at + n - 5u;
		return status(o, ST_OK);
	}
	case OP_GO: {
		if (!msg_buf || msg_got != msg_len || inbox_crc32(msg_buf, msg_len) != msg_crc)
			return status(o, ST_BAD_ARG);
		char call[TL_CALL_LEN];
		int e = msg_check(msg_dst, msg_rel, msg_len, call);
		app_lock();
		int slot = JOBS - 1;
		while (slot >= 0 && cj_going(&cj[slot]))
			slot--;
		if (!e && slot < 0)
			e = COMP_E_BUSY;
		if (!e) {
			int h = radio_send(call, msg_ptype, msg_buf, msg_len, msg_rel);
			if (h < 0) {
				e = COMP_E_MEM;
			} else {
				tl_link_set_air_max(&LINK, h, msg_air && msg_air < APP_AIR_MAX_MS ? msg_air : APP_AIR_MAX_MS);
				memmove(&cj[1], &cj[0], sizeof(cjob_t) * (size_t)slot);
				cj[0] = (cjob_t){ .id = msg_id_, .handle = h, .state = TL_ST_QUEUED, .total = msg_len,
						  .level = msg_rel ? tl_link_level_for(&LINK, call) : S.calling };
			}
		}
		app_unlock();
		if (e != COMP_E_BUSY)
			msg_drop();
		return say(o, cap, e);
	}
	case OP_JOBS: {
		size_t k = 2;
		app_lock();
		for (int i = 0; i < JOBS; i++) {
			if (!cj[i].handle)
				continue;
			if (cj_going(&cj[i])) {
				uint32_t air = tl_link_air_ms(&LINK, cj[i].handle);
				if (air > cj[i].air_ms)
					cj[i].air_ms = air;
			}
			put32(o + k, cj[i].id);
			o[k + 4] = cj[i].state;
			o[k + 5] = cj[i].level;
			put32(o + k + 6, cj[i].done);
			put32(o + k + 10, cj[i].total);
			put32(o + k + 14, cj[i].air_ms);
			k += 18;
		}
		app_unlock();
		o[0] = ST_OK;
		o[1] = (uint8_t)((k - 2u) / 18u);
		return k;
	}
	case OP_CANCEL: {
		if (n != 5)
			return status(o, ST_BAD_ARG);
		bool ok = false;
		app_lock();
		for (int i = 0; i < JOBS && !ok; i++)
			if (cj_going(&cj[i]) && cj[i].id == get32(q + 1))
				ok = tl_link_cancel(&LINK, cj[i].handle);
		app_unlock();
		return status(o, ok ? ST_OK : ST_REFUSED);
	}
	case OP_NEXT: {		// taken u32: the computer has all up to this one. The oldest that waits after it
		if (n != 5)
			return status(o, ST_BAD_ARG);
		uint32_t taken = get32(q + 1);
		size_t k = 2;
		app_lock();
		while (nheld && taken && held[0].seq <= taken)
			held_drop(0);
		o[0] = ST_OK;
		o[1] = (uint8_t)nheld;
		if (nheld) {
			const held_t *h = &held[0];
			put32(o + 2, h->seq);
			o[6] = h->ptype;
			o[7] = h->level;
			put16(o + 8, (uint16_t)h->rssi);
			put32(o + 10, (hw_ms() - h->ms) / 1000u);
			put32(o + 14, h->len);
			memcpy(o + 18, h->src, TL_CALL_LEN);
			memcpy(o + 28, h->dst, TL_CALL_LEN);
			k = 38;
		}
		app_unlock();
		return k;
	}
	case OP_TAKE: {		// its number u32, offset u32: bytes from there, as many as fit
		if (n != 9)
			return status(o, ST_BAD_ARG);
		uint32_t at = get32(q + 5);
		size_t k = 0;
		bool ok = false;
		app_lock();
		if (nheld && held[0].seq == get32(q + 1) && at < held[0].len) {
			k = held[0].len - at < cap - 1u ? held[0].len - at : cap - 1u;
			memcpy(o + 1, held[0].data + at, k);
			ok = true;
		}
		app_unlock();
		o[0] = ok ? ST_OK : ST_BAD_ARG;
		return 1u + k;
	}
	case OP_COMING: {	// the messages being put together: how much of each is there
		size_t k = 2;
		app_lock();
		for (int i = 0; i < TL_MAX_IN; i++) {
			const tl_in_t *in = &LINK.in[i];
			if (!in->used || hw_ms() - in->last_ms > 30000u)
				continue;
			o[k] = in->ptype;
			put32(o + k + 1, tl_rset_total(&in->have));
			put32(o + k + 5, in->total);
			memcpy(o + k + 9, in->src, TL_CALL_LEN);
			k += 19;
		}
		app_unlock();
		o[0] = ST_OK;
		o[1] = (uint8_t)((k - 2u) / 19u);
		return k;
	}
	case OP_PEERS: {	// the stations heard on the link, with the biggest file each would take now
		size_t k = 6;
		put32(o + 2, companion_fits("N0CALL"));		// ... and one not heard yet
		app_lock();
		for (int i = 0; i < TL_MAX_PEERS; i++) {
			const tl_peer_t *p = &LINK.peers[i];
			if (!p->used || !p->heard_ms)
				continue;
			memcpy(o + k, p->call, TL_CALL_LEN);
			o[k + 10] = p->top;
			o[k + 11] = tl_link_leads_to(&LINK, p->call);
			put16(o + k + 12, (uint16_t)p->rssi);
			put32(o + k + 14, (hw_ms() - p->heard_ms) / 1000u);
			put32(o + k + 18, companion_fits(p->call));
			k += 22;
		}
		app_unlock();
		o[0] = ST_OK;
		o[1] = (uint8_t)((k - 6u) / 22u);
		return k;
	}
	case OP_SEEN:		// what came over the link has been looked at on the computer: read here too
		app_lock();
		for (int i = 0; i < msg_count(); i++)
			if (msg_at(i)->flags & MSG_NOTE)
				msg_mark_one(i);
		app_unlock();
		ui_dirty_from_task();
		return status(o, ST_OK);
	default: return status(o, ST_BAD_ARG);
	}
}

// ---- BOARD: this radio's own settings and state ------------------------------------------------------------------------
static size_t c_board(const uint8_t *q, uint16_t n, uint8_t *o, size_t cap)
{
	enum { OP_GET, OP_PUT, OP_HOST, OP_TIME, OP_OFF = 5 };		// (4 is the T-Display P4's: how fast its port goes)
	static char *each[CABLE_WAYS];
	char **js = &each[now_way];	// what is being read, from its first piece to its last
	if (n < 1)
		return status(o, ST_BAD_ARG);
	switch (q[0]) {
	case OP_GET: {		// which u8 (0 the settings, 1 the state, 2 the GPS and its satellites), offset u32: the whole length u32, bytes from there
		if (n != 6 || q[1] > 2)
			return status(o, ST_BAD_ARG);
		uint32_t at = get32(q + 2);
		if (at == 0) {
			free(*js);
			*js = q[1] == 2 ? gps_json() : q[1] ? board_status() : board_settings();
		}
		uint32_t len = *js ? (uint32_t)strlen(*js) : 0;
		if (!*js || at >= len)
			return status(o, *js ? ST_BAD_ARG : ST_UNAVAILABLE);
		size_t k = len - at < cap - 5u ? len - at : cap - 5u;
		o[0] = ST_OK;
		put32(o + 1, len);
		memcpy(o + 5, *js + at, k);
		if (at + k == len) {
			free(*js);
			*js = NULL;
		}
		return 5u + k;
	}
	case OP_PUT: {		// the settings to change, as JSON: what was refused, as JSON
		char *in = malloc(n);
		if (!in)
			return status(o, ST_UNAVAILABLE);
		memcpy(in, q + 1, n - 1u);
		in[n - 1u] = 0;
		char *back = board_settings_put(in);
		free(in);
		if (!back)
			return status(o, ST_BAD_ARG);
		size_t k = strlen(back);
		if (k > cap - 1u)
			k = cap - 1u;
		o[0] = ST_OK;
		memcpy(o + 1, back, k);
		free(back);
		ui_dirty_from_task();
		return 1u + k;
	}
	case OP_HOST:		// flags u8: 1, it runs on a battery of its own
		if (n != 2)
			return status(o, ST_BAD_ARG);
		if (now_way == CABLE_USB)	// (it is about the power on the cable)
			board_host(q[1] & 1);
		return status(o, ST_OK);
	case OP_TIME:		// Unix time u64, ms: taken while the GPS has none
		if (n != 9)
			return status(o, ST_BAD_ARG);
		return status(o, app_time_from_phone((uint64_t)get32(q + 1) | (uint64_t)get32(q + 5) << 32) ? ST_OK : ST_REFUSED);
#if !KD_RELAY
	case OP_OFF: {		// it is off a second later: how to switch it on again, as text
		if (n != 1)
			return status(o, ST_BAD_ARG);
		const char *how = board_off();
		size_t k = strlen(how);
		if (k > cap - 1u)
			k = cap - 1u;
		o[0] = ST_OK;
		memcpy(o + 1, how, k);
		return 1u + k;
	}
#endif
	default: return status(o, ST_BAD_ARG);
	}
}

// ---- PROGRAM: new firmware for this radio (renew.h) --------------------------------------------------------------------------
// Each is answered with how it stands. What can't be is refused, and after that status comes why, as text for a person
static size_t c_prog(const uint8_t *q, uint16_t n, uint8_t *o, size_t cap)
{
	enum { OP_STATE, OP_BEGIN, OP_DATA, OP_END, OP_DROP };
	const char *no = NULL;
	char board[24];
	renew_t v;
	if (n < 1 || (n != 1 && q[0] != OP_BEGIN && q[0] != OP_DATA))
		return status(o, ST_BAD_ARG);
	switch (q[0]) {
	case OP_STATE: break;
	case OP_BEGIN:		// which one it is, 8 bytes; its size u32; the CRC-32 of the table that it wants u32; the board's name
		if (n < 18 || n - 17u >= sizeof(board))
			return status(o, ST_BAD_ARG);
		memcpy(board, q + 17, n - 17u);
		board[n - 17u] = 0;
		no = renew_begin(q + 1, get32(q + 9), get32(q + 13), board);
		break;
	case OP_DATA:		// where u32, and the bytes
		if (n < 6)
			return status(o, ST_BAD_ARG);
		no = renew_data(get32(q + 1), q + 5, n - 5u);
		break;
	case OP_END: no = renew_end(); break;
	case OP_DROP: renew_drop(); break;
	default: return status(o, ST_BAD_ARG);
	}
	if (no) {
		size_t k = strlen(no);
		if (k > cap - 1u)
			k = cap - 1u;
		o[0] = ST_REFUSED;
		memcpy(o + 1, no, k);
		return 1u + k;
	}
	renew_view(&v);
	o[0] = ST_OK;
	put32(o + 1, v.room);
	put32(o + 5, v.layout);
	put32(o + 9, v.size);
	put32(o + 13, v.got);
	memcpy(o + 17, v.id, RENEW_ID);
	o[17 + RENEW_ID] = v.trial;
	return 18u + RENEW_ID;
}

// ---- Frames ---------------------------------------------------------------------------------------------------------
enum { S_1, S_2, S_HEAD, S_BODY, S_CRC };
typedef struct {
	cable_write_fn wr;
	uint8_t st, head[4], crc[2], k;
	uint16_t len, got;
	uint32_t ms, asked_ms;
	bool asked;
	uint8_t req[CABLE_REQ_MAX];
	char line[NMEA_LINE_MAX + 1];
	size_t line_n;
} way_t;
static EXT_BSS way_t way[CABLE_WAYS];
static uint8_t out[6 + CABLE_REPLY_MAX + 2];

static uint16_t crc16(uint16_t crc, const uint8_t *p, size_t n)
{
	while (n--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int b = 0; b < 8; b++)
			crc = crc & 0x8000u ? (uint16_t)(crc << 1 ^ 0x1021u) : (uint16_t)(crc << 1);
	}
	return crc;
}

static void answer(const way_t *w, uint8_t cmd, size_t n)
{
	out[0] = 0xA5;
	out[1] = 0x5A;
	out[2] = cmd;
	out[3] = w->head[1];
	put16(out + 4, (uint16_t)n);
	put16(out + 6 + n, crc16(0xFFFF, out + 2, n + 4u));
	if (w->wr)
		w->wr(out, n + 8u);
}

static void refuse(const way_t *w, uint8_t st)
{
	out[6] = st;
	out[7] = w->head[0];	// which request it was
	answer(w, C_ERROR, 2);
}

static size_t handle(uint8_t cmd, const uint8_t *q, uint16_t n, uint8_t *o, size_t cap)
{
	switch (cmd) {
	case C_PING:		// what came, back
		o[0] = ST_OK;
		if (n > cap - 1u)
			n = (uint16_t)(cap - 1u);
		memcpy(o + 1, q, n);
		return 1u + n;
	case C_VERSION: return c_version(o, cap);
	case C_LOG: return c_log(o, cap);
	case C_VIEW: return c_view(q, n, o, cap);
	case C_CHIP: return c_chip(o);
	case C_APRS: return c_aprs(q, n, o);
	case C_NAV: return c_nav(q, n, o, cap);
	case C_PKT: return c_pkt(q, n, o, cap);
	case C_LINK: return c_link(q, n, o, cap);
	case C_BOARD: return c_board(q, n, o, cap);
	case C_PROG: return c_prog(q, n, o, cap);
	default: return status(o, ST_UNKNOWN);
	}
}

// A character that isn't in a frame: of a line, if it began with $
static void loose(way_t *w, char c)
{
	if (c == '$')
		w->line_n = 0;
	if (c == '\r' || c == '\n') {
		w->line[w->line_n] = 0;
		if (w->line[0] == '$' && w->line_n > 6)
			(void)weather_nmea(w->line, w->line_n, hw_ms());
		w->line_n = 0;
		w->line[0] = 0;
	} else if (w->line_n < NMEA_LINE_MAX && (w->line_n || c == '$')) {
		w->line[w->line_n++] = c;
	}
}

void cable_feed(int from, const uint8_t *p, size_t n)
{
	way_t *w = &way[from];
	uint32_t now = hw_ms();
	now_way = from;
	if (w->st != S_1 && now - w->ms > 500u)
		w->st = S_1;	// the rest of it never came
	w->ms = now;
	for (size_t i = 0; i < n; i++) {
		uint8_t c = p[i];
		switch (w->st) {
		case S_1:
			if (c == 0xA5)
				w->st = S_2;
			else
				loose(w, (char)c);
			break;
		case S_2:
			w->st = c == 0x5A ? S_HEAD : c == 0xA5 ? S_2 : S_1;
			w->k = 0;
			break;
		case S_HEAD:
			w->head[w->k++] = c;
			if (w->k < 4)
				break;
			w->len = get16(w->head + 2);
			w->got = 0;
			w->k = 0;
			w->st = w->len ? S_BODY : S_CRC;
			if (w->len > CABLE_REQ_MAX) {
				refuse(w, ST_TOO_LONG);
				w->st = S_1;
			}
			break;
		case S_BODY: {	// as much of it as is here
			size_t k = w->len - w->got < (int)(n - i) ? (size_t)(w->len - w->got) : n - i;
			memcpy(w->req + w->got, p + i, k);
			w->got = (uint16_t)(w->got + k);
			i += k - 1u;
			if (w->got == w->len)
				w->st = S_CRC;
			break;
		}
		default:
			w->crc[w->k++] = c;
			if (w->k < 2)
				break;
			w->st = S_1;
			if (crc16(crc16(0xFFFF, w->head, 4), w->req, w->len) != get16(w->crc)) {
				refuse(w, ST_BAD_CRC);
				break;
			}
			w->asked = true;
			w->asked_ms = hw_ms();
			answer(w, (uint8_t)(w->head[0] | REPLY), handle(w->head[0], w->req, w->len, out + 6, CABLE_REPLY_MAX));
			break;
		}
	}
}

bool cable_spoke(int from) { return way[from].asked; }
bool cable_there_by(int from) { return way[from].asked && hw_ms() - way[from].asked_ms < CABLE_AWAY_MS; }
bool cable_there(void)
{
	for (int i = 0; i < CABLE_WAYS; i++)
		if (cable_there_by(i))
			return true;
	return false;
}

void cable_unplugged(int from)
{
	way_t *w = &way[from];
	w->asked = false;
	w->st = S_1;
	w->line_n = 0;
	if (!cable_there()) {	// (else the other one goes on with what it does)
		app_lock();
		pkt_asked = false;
		fr_n = 0;
		msg_drop();
		app_unlock();
	}
	if (from == CABLE_USB)
		board_host(false);
}

void cable_init(int from, cable_write_fn write)
{
	way[from].wr = write;
	cable_unplugged(from);
}
