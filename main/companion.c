// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The companion app's side of the radio: see companion.h. No Wi-Fi and no HTTP here, so all of it runs in the host
// tests (host/test_companion.c).
#include "companion.h"
#if KD_TDP4
#include "p4/photo.h"
#include "p4/sats.h"
#endif
#include "app.h"
#include "wspr_svc.h"
#include "cw.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	int id;				// 0: free
	int handle;			// the link's
	char to[TL_CALL_LEN];
	char name[INBOX_NAME + 1];
	uint32_t size;			// the file's content
	uint32_t total, done;		// the message's bytes, and those acknowledged
	uint8_t state;			// TL_ST_*
	uint8_t level;
	bool cancelled;
	uint32_t air_ms;
	uint32_t start_ms, end_ms;
} job_t;

static job_t jobs[COMP_JOBS];		// newest first
static int next_id = 1;

static bool going(const job_t *j) { return j->id && (j->state == TL_ST_QUEUED || j->state == TL_ST_SENDING); }

const char *companion_err(int e)
{
	switch (e) {
	case COMP_OK: return "";
	case COMP_E_NOCALL: return "Set this radio's callsign first";
#if KD_TDP4
	case COMP_E_RADIO: return radio_parked() ? "The radio is held off for the DM-32UV on its USB socket" : "The radio is off";
#else
	case COMP_E_RADIO: return "The radio is off";
#endif
	case COMP_E_CW: return "CW mode is on: the radio is off the link";
	case COMP_E_CALL: return "That isn't a callsign";
	case COMP_E_SELF: return "That is this radio's own callsign";
	case COMP_E_EMPTY: return "Nothing to send";
	case COMP_E_BIG: return "Too big: the link carries 255 KB at most";
	case COMP_E_AIR: return "Too big for that station: it wouldn't fit in " APP_AIR_MAX_TEXT " on the air";
	case COMP_E_BUSY: return "Three files are going already";
	case COMP_E_TEXT: return "A message is 67 characters at most";
	default: return "Out of memory";
	}
}

bool companion_call(const char *typed, char out[TL_CALL_LEN])
{
	char c[TL_CALL_LEN + 2];
	size_t n = 0;
	while (*typed == ' ')
		typed++;
	for (; *typed && n < sizeof(c) - 1; typed++)
		c[n++] = *typed >= 'a' && *typed <= 'z' ? (char)(*typed - 32) : *typed;
	if (*typed)
		return false;
	while (n && c[n - 1] == ' ')
		n--;
	c[n] = 0;
	// a base of 3 to 6 letters and digits, some of each; "-" and 0 to 15 after it, or nothing
	size_t b = 0;
	bool letter = false, digit = false;
	for (; c[b] && c[b] != '-'; b++) {
		if (c[b] >= 'A' && c[b] <= 'Z')
			letter = true;
		else if (c[b] >= '0' && c[b] <= '9')
			digit = true;
		else
			return false;
	}
	if (b < 3 || b > 6 || !letter || !digit)
		return false;
	unsigned ssid = 0;
	if (c[b] == '-') {
		const char *s = c + b + 1;
		if (!s[0] || strlen(s) > 2)
			return false;
		for (; *s; s++) {
			if (*s < '0' || *s > '9')
				return false;
			ssid = ssid * 10u + (unsigned)(*s - '0');
		}
		if (ssid > 15)
			return false;
	}
	uint8_t pk[5];
	if (!tl_call_pack(c, pk))
		return false;
	if (ssid)
		snprintf(out, TL_CALL_LEN, "%.*s-%u", (int)b, c, ssid);
	else
		snprintf(out, TL_CALL_LEN, "%.*s", (int)b, c);
	return true;
}

// to as the link addresses it, or why this radio can't send to it now
int companion_ready(const char *to, char call[TL_CALL_LEN])
{
	char me[TL_CALL_LEN];
	app_mycall(me);
	if (!me[0])
		return COMP_E_NOCALL;
	if (!app_radio_on() || !R.present)
		return COMP_E_RADIO;
	if (cw_on())
		return COMP_E_CW;
	if (!to)
		return COMP_OK;
	if (!companion_call(to, call))
		return COMP_E_CALL;
	if (tl_call_equal(call, me))
		return COMP_E_SELF;
	return COMP_OK;
}

static int active(void)
{
	int n = 0;
	for (int i = 0; i < COMP_JOBS; i++)
		n += going(&jobs[i]);
	return n;
}

int companion_going(void)
{
	app_lock();
	int n = active();
	app_unlock();
	return n;
}

int companion_file_check(const char *to, uint32_t len)
{
	char call[TL_CALL_LEN];
	int e = companion_ready(to, call);
	if (e)
		return e;
	if (len == 0)
		return COMP_E_EMPTY;
	if (len > COMP_FILE_MAX)
		return COMP_E_BIG;
	app_lock();
	if (tl_link_least_air_ms(&LINK, call, len + 6u) > COMP_AIR_MAX_MS)
		e = COMP_E_AIR;
	else if (active() >= COMP_ACTIVE || tl_link_queued(&LINK) + 2u > TL_MAX_OUT)
		e = COMP_E_BUSY;
	app_unlock();
	return e;
}

int companion_send_file(const char *to, const uint8_t *msg, uint32_t msg_len, int *id)
{
	char call[TL_CALL_LEN];
	int e = companion_ready(to, call);
	if (e)
		return e;
	if (msg_len < 7u || msg[0] != 1 || msg[1] == 0 || msg[1] > INBOX_NAME || msg_len < 6u + msg[1] + 1u)
		return COMP_E_EMPTY;
	if (msg_len > TL_MAX_MSG)
		return COMP_E_BIG;
	app_lock();
	if (tl_link_least_air_ms(&LINK, call, msg_len) > COMP_AIR_MAX_MS) {
		app_unlock();
		return COMP_E_AIR;
	}
	if (active() >= COMP_ACTIVE || tl_link_queued(&LINK) + 2u > TL_MAX_OUT) {
		app_unlock();
		return COMP_E_BUSY;
	}
	// the oldest send that is over makes room
	int slot = -1;
	for (int i = COMP_JOBS - 1; i >= 0 && slot < 0; i--)
		if (!jobs[i].id)
			slot = i;
	for (int i = COMP_JOBS - 1; i >= 0 && slot < 0; i--)
		if (!going(&jobs[i]))
			slot = i;
	if (slot < 0) {
		app_unlock();
		return COMP_E_BUSY;
	}
	// The link tells of the message being queued before it returns the handle: no send has that handle yet, so
	// companion_on_status lets it pass
	int h = radio_send(call, TL_PT_FILE, msg, msg_len, true);
	if (h < 0) {
		app_unlock();
		return COMP_E_MEM;
	}
	tl_link_set_air_max(&LINK, h, COMP_AIR_MAX_MS);
	memmove(&jobs[1], &jobs[0], sizeof(job_t) * (size_t)slot);
	job_t *j = &jobs[0];
	memset(j, 0, sizeof(*j));
	j->id = next_id++;
	j->handle = h;
	snprintf(j->to, sizeof(j->to), "%s", call);
	memcpy(j->name, msg + 2, msg[1]);
	j->name[msg[1]] = 0;
	j->size = msg_len - 6u - msg[1];
	j->total = msg_len;
	j->state = TL_ST_QUEUED;
	j->level = tl_link_level_for(&LINK, call);
	j->start_ms = hw_ms();
	*id = j->id;
	app_unlock();
	return COMP_OK;
}

// A phone's text made an APRS message's: ASCII, with the punctuation a phone puts in by itself turned into ASCII's
// and the three characters APRS keeps for its own use replaced. Returns the length, or -1 when it is over max
static int msg_text(const char *in, char *out, int max)
{
	int n = 0;
	const uint8_t *p = (const uint8_t *)in;
	while (*p) {
		uint32_t cp = *p++;
		if (cp >= 0xC0) {	// the first byte of a longer character
			int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : 1;
			cp &= more == 3 ? 0x07u : more == 2 ? 0x0Fu : 0x1Fu;
			while (more-- > 0 && (*p & 0xC0) == 0x80)
				cp = (cp << 6) | (*p++ & 0x3Fu);
		} else if (cp >= 0x80) {
			continue;	// a stray continuation byte
		}
		const char *s = NULL;
		char one[2] = { 0, 0 };
		switch (cp) {
		case 0x2018: case 0x2019: case 0x2032: s = "'"; break;
		case 0x201C: case 0x201D: case 0x2033: s = "\""; break;
		case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: s = "-"; break;
		case 0x2026: s = "..."; break;
		case 0x00A0: case '\n': case '\r': case '\t': s = " "; break;
		case '{': s = "("; break;
		case '|': s = "/"; break;
		case '~': s = "-"; break;
		default:
			one[0] = cp >= 0x20 && cp < 0x7F ? (char)cp : '?';
			s = one;
		}
		for (; *s; s++) {
			if (n >= max)
				return -1;
			out[n++] = *s;
		}
	}
	while (n && out[n - 1] == ' ')
		n--;
	int lead = 0;
	while (lead < n && out[lead] == ' ')
		lead++;
	memmove(out, out + lead, (size_t)(n - lead));
	n -= lead;
	out[n] = 0;
	return n;
}

int companion_send_msg(const char *to, const char *text)
{
	char call[TL_CALL_LEN] = MSG_EVERYONE, t[MSG_TEXT + 1];
	int e = companion_ready(msg_to_all(to) ? NULL : to, call);
	if (e)
		return e;
	int n = msg_text(text, t, MSG_TEXT);
	if (n < 0)
		return COMP_E_TEXT;
	if (n == 0)
		return COMP_E_EMPTY;
	return msg_send(call, t) ? COMP_OK : COMP_E_NOCALL;
}

bool companion_cancel(int id)
{
	bool ok = false;
	app_lock();
	for (int i = 0; i < COMP_JOBS; i++) {
		job_t *j = &jobs[i];
		if (j->id != id || !going(j))
			continue;
		j->cancelled = true;	// before the link tells of its end, which it may do inside tl_link_cancel
		ok = tl_link_cancel(&LINK, j->handle);
		if (!ok)
			j->cancelled = false;
		break;
	}
	app_unlock();
	return ok;
}

bool companion_progress(int id, uint8_t *state, uint32_t *done, uint32_t *total, bool *cancelled)
{
	bool found = false;
	app_lock();
	for (int i = 0; i < COMP_JOBS && !found && id > 0; i++) {
		const job_t *j = &jobs[i];
		if (j->id != id)
			continue;
		*state = j->state;
		*done = j->done;
		*total = j->total;
		*cancelled = j->cancelled;
		found = true;
	}
	app_unlock();
	return found;
}

void companion_on_status(int handle, int state, uint32_t done, uint32_t total, uint8_t level)
{
	(void)total;
	for (int i = 0; i < COMP_JOBS; i++) {
		job_t *j = &jobs[i];
		if (!going(j) || j->handle != handle)
			continue;
		j->state = (uint8_t)state;
		j->done = done;
		if (level < TL_L_COUNT && state != TL_ST_FAILED)
			j->level = level;
		uint32_t air = tl_link_air_ms(&LINK, handle);	// the link still has it while it tells of its end
		if (air > j->air_ms)
			j->air_ms = air;
		if (!going(j))
			j->end_ms = hw_ms();
		ui_dirty_from_task();
		return;
	}
}

// ---- What fits -----------------------------------------------------------------------------------------------------
static uint32_t most_msg(const char *call)
{
	uint32_t lo = 0, hi = TL_MAX_MSG;
	while (lo < hi) {
		uint32_t mid = lo + (hi - lo + 1u) / 2u;
		if (tl_link_least_air_ms(&LINK, call, mid) <= COMP_AIR_MAX_MS)
			lo = mid;
		else
			hi = mid - 1u;
	}
	return lo;
}

uint32_t companion_fits(const char *to)
{
	char call[TL_CALL_LEN];
	if (!companion_call(to, call))
		return 0;
	app_lock();
	uint32_t m = most_msg(call);
	app_unlock();
	// a file's content: the message less its head, reckoned with the longest name
	return m > INBOX_HEAD_MAX ? m - INBOX_HEAD_MAX : 0;
}

// ---- JSON ----------------------------------------------------------------------------------------------------------
typedef struct {
	char *b;
	size_t n, max;
	bool over;
} jb_t;

static void jb_put(jb_t *j, const char *s, size_t n)
{
	if (j->over || j->n + n + 1 > j->max) {
		j->over = true;
		return;
	}
	memcpy(j->b + j->n, s, n);
	j->n += n;
	j->b[j->n] = 0;
}

static void jb_raw(jb_t *j, const char *s) { jb_put(j, s, strlen(s)); }

static void jb_fmt(jb_t *j, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void jb_fmt(jb_t *j, const char *fmt, ...)
{
	char tmp[96];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n < 0 || n >= (int)sizeof(tmp))
		j->over = true;
	else
		jb_put(j, tmp, (size_t)n);
}

// A string, quoted: what JSON needs escaped is; a byte that isn't printable ASCII becomes '?', so the page always
// gets valid UTF-8 whatever a station sent
static void jb_str(jb_t *j, const char *s)
{
	jb_put(j, "\"", 1);
	for (; *s; s++) {
		uint8_t c = (uint8_t)*s;
		if (c == '"' || c == '\\') {
			char e[2] = { '\\', (char)c };
			jb_put(j, e, 2);
		} else {
			char o = c >= 0x20 && c < 0x7F ? (char)c : '?';
			jb_put(j, &o, 1);
		}
	}
	jb_put(j, "\"", 1);
}


static const char *state_word(const job_t *j)
{
	switch (j->state) {
	case TL_ST_QUEUED: return "waiting";
	case TL_ST_SENDING: return "sending";
	case TL_ST_DELIVERED: return "delivered";
	case TL_ST_NO_AIR: return "no_air";
	default: return j->cancelled ? "cancelled" : "failed";
	}
}

static const char *state_note(const job_t *j)
{
	switch (j->state) {
	case TL_ST_QUEUED: return "Waiting for the channel";
	case TL_ST_SENDING: return j->cancelled ? "Stopping after this burst" : "";
	case TL_ST_DELIVERED: return "Delivered: the other radio has all of it";
	case TL_ST_NO_AIR: return "Stopped: the rest wouldn't fit in " APP_AIR_MAX_TEXT " on the air";
	default: return j->cancelled ? "Stopped" : "No answer from that station";
	}
}

size_t companion_json(char *buf, size_t max)
{
	jb_t j = { buf, 0, max, false };
	char me[TL_CALL_LEN], s[48];
	if (max)
		buf[0] = 0;
	app_mycall(me);
	app_lock();
	uint32_t now = hw_ms();

	jb_raw(&j, "{\"app\":");
	jb_str(&j, APP_NAME);
	jb_raw(&j, ",\"version\":");
	jb_str(&j, APP_VERSION);
	jb_raw(&j, ",\"call\":");
	jb_str(&j, me);
	jb_raw(&j, KD_TBEAM1W ? ",\"settings\":true" : ",\"settings\":false");
	jb_raw(&j, cw_on() ? ",\"cw_on\":true" : ",\"cw_on\":false");	// in CW mode the radio is off the link	// the T-Beam has a settings page at "/"

	// the radio
	static const char *const rs[] = { "off", "listening", "receiving", "sending" };
	fmt_freq_mhz(s, sizeof(s), S.freq_hz);
	jb_fmt(&j, ",\"radio\":{\"on\":%s,\"ok\":%s,\"state\":\"%s\",\"mhz\":\"%s\",\"power\":%d,\"air_s\":%lu",
	       S.radio_on ? "true" : "false", R.present ? "true" : "false", rs[R.state <= RADIO_TX ? R.state : 0], s,
	       (int)S.power_dbm, (unsigned long)(R.air_ms / 1000u));
	jb_raw(&j, ",\"calling\":");
	jb_str(&j, calling_name(S.calling));
	jb_raw(&j, ",\"fm_hears\":");
	// (left out where no DM-32UV can be on the band at all: the page has nothing to say about them then)
	jb_raw(&j, !BAND_HAS_DM32 ? "null" : S.calling == TL_L_SHARED ? "true" : "false");
	jb_raw(&j, ",\"top\":");
	jb_str(&j, tl_levels[LINK.cfg.top < TL_L_COUNT ? LINK.cfg.top : 0].name);
	jb_raw(&j, ",\"err\":");
	jb_str(&j, R.err);
	jb_raw(&j, "}");

	jb_fmt(&j, ",\"limits\":{\"air_s\":%u,\"file\":%lu,\"text\":%d,\"going\":%d}", COMP_AIR_MAX_MS / 1000u,
	       (unsigned long)COMP_FILE_MAX, MSG_TEXT, COMP_ACTIVE);

	// the stations heard on the link, the last heard first; each with the most a file to it may hold now. Stations
	// that would be sent the same way share one reckoning
	jb_raw(&j, ",\"stations\":[");
	{
		struct { uint8_t level, top; bool asked; uint32_t most; } memo[6];
		int nmemo = 0;
		bool used[TL_MAX_PEERS] = { false };
		bool first = true;
		for (;;) {
			int pick = -1;
			for (int i = 0; i < TL_MAX_PEERS; i++) {
				const tl_peer_t *p = &LINK.peers[i];
				if (!p->used || p->heard_ms == 0 || used[i])
					continue;
				if (pick < 0 || (int32_t)(p->heard_ms - LINK.peers[pick].heard_ms) > 0)
					pick = i;
			}
			if (pick < 0)
				break;
			used[pick] = true;
			const tl_peer_t *p = &LINK.peers[pick];
			if (tl_call_equal(p->call, me) || tl_call_equal(p->call, TL_CALL_ALL))
				continue;
			uint8_t lv = tl_link_level_for(&LINK, p->call);
			uint32_t most = 0;
			int m;
			for (m = 0; m < nmemo; m++)
				if (memo[m].level == lv && memo[m].top == p->top && memo[m].asked == p->asked)
					break;
			if (m < nmemo) {
				most = memo[m].most;
			} else {
				most = most_msg(p->call);
				if (nmemo < 6) {
					memo[nmemo].level = lv;
					memo[nmemo].top = p->top;
					memo[nmemo].asked = p->asked;
					memo[nmemo++].most = most;
				}
			}
			bool pos = false;
			for (int i = 0; i < sta_count(); i++)
				if (tl_call_equal(sta_at(i)->call, p->call))
					pos = sta_at(i)->pos;
			jb_raw(&j, first ? "{\"call\":" : ",{\"call\":");
			first = false;
			jb_str(&j, p->call);
			jb_fmt(&j, ",\"ago\":%lu,\"rssi\":%d,\"fm\":%s,\"asked\":%s,\"pos\":%s,\"fits\":%lu,\"level\":",
			       (unsigned long)((now - p->heard_ms) / 1000u), (int)p->rssi, p->top == TL_L_SHARED ? "true" : "false",
			       p->asked ? "true" : "false", pos ? "true" : "false",
			       (unsigned long)(most > INBOX_HEAD_MAX ? most - INBOX_HEAD_MAX : 0));
			jb_str(&j, tl_levels[lv < TL_L_COUNT ? lv : 0].name);
			jb_raw(&j, "}");
		}
	}
	jb_raw(&j, "]");
	// ... and to one not heard yet
	{
		uint32_t most = most_msg("N0CALL");	// a callsign nobody has: reckoned as any station not heard
		jb_fmt(&j, ",\"fits_unknown\":%lu", (unsigned long)(most > INBOX_HEAD_MAX ? most - INBOX_HEAD_MAX : 0));
	}

	// the WSPR beacon
#if HAS_WSPR
	{
		char w[640];
		if (wspr_json(w, sizeof(w))) {
			jb_raw(&j, ",\"wspr\":");
			jb_raw(&j, w);
		}
	}
#endif

	// the sends
	jb_raw(&j, ",\"jobs\":[");
	for (int i = 0, n = 0; i < COMP_JOBS; i++) {
		job_t *q = &jobs[i];
		if (!q->id)
			continue;
		if (going(q)) {
			uint32_t air = tl_link_air_ms(&LINK, q->handle);
			if (air > q->air_ms)
				q->air_ms = air;
		}
		jb_fmt(&j, "%s{\"id\":%d,\"to\":", n++ ? "," : "", q->id);
		jb_str(&j, q->to);
		jb_raw(&j, ",\"name\":");
		jb_str(&j, q->name);
		// what the page shows of it: the file's own bytes, not the message's few more
		uint32_t head = q->total - q->size;
		jb_fmt(&j, ",\"size\":%lu,\"done\":%lu,\"going\":%s,\"air_s\":%lu.%lu,\"secs\":%lu,\"state\":\"%s\",\"level\":",
		       (unsigned long)q->size, (unsigned long)(q->done > head ? q->done - head : 0), going(q) ? "true" : "false",
		       (unsigned long)(q->air_ms / 1000u), (unsigned long)(q->air_ms % 1000u / 100u),
		       (unsigned long)(((going(q) ? now : q->end_ms) - q->start_ms) / 1000u), state_word(q));
		jb_str(&j, tl_levels[q->level < TL_L_COUNT ? q->level : 0].name);
		jb_raw(&j, ",\"note\":");
		jb_str(&j, state_note(q));
		jb_raw(&j, "}");
	}
	jb_raw(&j, "]");

	// the messages, the newest first
	jb_raw(&j, ",\"messages\":[");
	for (int i = 0; i < msg_count() && i < COMP_MSGS; i++) {
		const msg_t *m = msg_at(i);
		const char *st = (m->flags & MSG_IN) ? "in" : (m->flags & MSG_ACKED) ? "acked" : (m->flags & MSG_REJ) ? "rejected" :
				 (m->flags & MSG_FAILED) ? "failed" : "sent";
		s[0] = 0;
		if (m->time)
			app_fmt_time(m->time, s, sizeof(s));
		jb_fmt(&j, "%s{\"in\":%s,\"all\":%s,\"state\":\"%s\",\"tries\":%u,\"t\":\"%s\",\"peer\":", i ? "," : "",
		       (m->flags & MSG_IN) ? "true" : "false", (m->flags & MSG_ALL) ? "true" : "false", st, (unsigned)m->tries, s);
		jb_str(&j, m->peer);
		jb_raw(&j, ",\"text\":");
		jb_str(&j, m->text);
		jb_raw(&j, "}");
	}
	jb_raw(&j, "]");
	app_unlock();

#if KD_TDP4
	jb_fmt(&j, ",\"photos\":%d", photo_count());
	sats_state_t sats;
	sats_state(&sats);
	jb_fmt(&j, ",\"sats\":{\"sets\":%d,\"newest\":%lu}", sats.sets, (unsigned long)sats.newest);
#endif
	// the files that came: the card is read outside the lock
	bool card = hw_sd_ok();
	static inbox_ent_t ents[COMP_INBOX_MAX];
	int n = inbox_list(card ? hw_sd_root() : hw_flash_root(), ents, COMP_INBOX_MAX);
	jb_fmt(&j, ",\"where\":\"%s\",\"inbox\":[", card ? "card" : "radio");
	for (int i = 0; i < n; i++) {
		jb_raw(&j, i ? ",{\"name\":" : "{\"name\":");
		jb_str(&j, ents[i].name);
		jb_fmt(&j, ",\"size\":%lu}", (unsigned long)ents[i].size);
	}
	jb_raw(&j, "]}");
	if (j.over) {
		if (max)
			buf[0] = 0;
		return 0;
	}
	return j.n;
}

#if KD_TDP4
size_t companion_photos_json(char *buf, size_t max, int from)
{
	jb_t j = { buf, 0, max, false };
	photo_t p;
	if (max)
		buf[0] = 0;
	jb_fmt(&j, "{\"total\":%d,\"from\":%d,\"photos\":[", photo_count(), from);
	for (int i = 0; i < COMP_PHOTOS && photo_get(from + i, &p); i++) {
		jb_raw(&j, i ? ",{\"name\":" : "{\"name\":");
		jb_str(&j, p.id.name);
		// when: seconds since 2000 by the clock there. ok null: not looked into yet, so ask again. small: there is a
		// small copy, which doesn't turn itself upright
		jb_fmt(&j, ",\"in\":%s,\"when\":%lu,\"size\":%lu", p.id.came ? "true" : "false", (unsigned long)p.when,
		       (unsigned long)p.size);
		jb_fmt(&j, ",\"w\":%u,\"h\":%u,\"ok\":%s,\"small\":%s,\"turn\":%u,\"who\":", p.i.w, p.i.h,
		       !p.known ? "null" : p.ok ? "true" : "false", p.i.thumb_n ? "true" : "false", p.i.turn);
		jb_str(&j, p.i.who);
		if (p.i.pos)
			jb_fmt(&j, ",\"lat\":%.5f,\"lon\":%.5f", (double)p.i.lat / 1e7, (double)p.i.lon / 1e7);
		jb_raw(&j, "}");
	}
	jb_raw(&j, "]}");
	if (j.over) {
		if (max)
			buf[0] = 0;
		return 0;
	}
	return j.n;
}
#endif

// ---- A URL's query -------------------------------------------------------------------------------------------------
static int hexv(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

bool companion_urldecode(char *s)
{
	char *o = s;
	for (; *s; s++) {
		if (*s == '+') {
			*o++ = ' ';
		} else if (*s == '%') {
			int a = hexv(s[1]), b = a < 0 ? -1 : hexv(s[2]);
			if (b < 0 || (a == 0 && b == 0))
				return false;	// not two hex digits, or a zero byte
			*o++ = (char)(a * 16 + b);
			s += 2;
		} else {
			*o++ = *s;
		}
	}
	*o = 0;
	return true;
}

bool companion_query(const char *query, const char *key, char *out, size_t max)
{
	size_t kl = strlen(key);
	for (const char *p = query; p && *p;) {
		const char *end = strchr(p, '&');
		size_t n = end ? (size_t)(end - p) : strlen(p);
		if (n > kl && p[kl] == '=' && strncmp(p, key, kl) == 0) {
			size_t vl = n - kl - 1;
			if (vl >= max)
				return false;
			memcpy(out, p + kl + 1, vl);
			out[vl] = 0;
			return companion_urldecode(out);
		}
		p = end ? end + 1 : NULL;
	}
	return false;
}
