// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Pictures through the DM-32UV: slow scan TV, with Tools > SSTV open on it (Tropo's docs/spec/sstv.md 6). To send one,
// its lines go down the cable ahead of what goes out, and the radio keys and makes the tones. To hear one, the radio
// says what the tone's frequency is, 4000 times a second, and p4/tvrx.c reads the picture out of that
#include "dm32_own.h"
#include "p4/tvrx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OP_STATUS, OP_BEGIN, OP_CANCEL = 4, OP_TRACK };	// (and DATA and GO: dm_stream_step)
enum { F_OPEN = 1, F_OURS = 2 };
enum { TX_IDLE, TX_WAITING, TX_SENDING, TX_SENT, TX_STOPPED, TX_REFUSED };
enum { S_Y, S_R, S_G, S_B, S_RY, S_BY, S_C, S_KINDS };	// what a scan carries
#define STATUS_MS	2000u		// whether its SSTV screen is open is asked this often
#define TRACK_MS	110u		// the radio keeps 224 ms of what it hears
#define BEGIN_FOR_MS	6000u		// the radio takes a moment to have the memory for a picture
#define SCANS		8

static dm_tv_t T;			// what the screens copy
static bool found, none;		// there is a radio; its firmware has no SSTV
static uint32_t next_status, next_track;
static tvrx_t *rx;			// while the radio's screen is open
static bool no_room;			// ... there isn't the memory for that now
static void (*got_one)(uint8_t *rgb, int w, int h, int mode, bool sent, bool whole);
static struct { uint8_t *rgb; int w, h, mode; bool sent, whole; } ended;
static uint32_t begun_seen;		// of the pictures that rx has seen begin, how many are in T.begun

static struct {				// what a screen has asked for
	uint8_t *rgb;
	int mode;
	char call[11];
	bool cancel;
} want;
static struct {				// what is being sent: the cable's task's own
	uint8_t *rgb;
	int mode;
	char call[11];
	bool begun, stopping;
	uint32_t until, next;		// BEGIN: tried so long, and at this moment next. Then: how it stands is asked at
	dm_stream_t s;
	uint16_t lines;
	uint8_t per, n;			// picture lines and scans in a period
	struct { uint8_t line, what; uint16_t dots; } scan[SCANS];
	uint32_t period;		// bytes
	uint8_t made[480];		// the scan that is being given
	uint32_t made_at, made_n;
} tx;

// ---- What is heard ------------------------------------------------------------------------------------------------
static void heard(void *ctx, uint8_t *rgb, int w, int h, int mode, bool sent, bool whole)	// (from tvrx_work)
{
	(void)ctx;
	free(ended.rgb);
	ended.rgb = rgb;
	ended.w = w;
	ended.h = h;
	ended.mode = mode;
	ended.sent = sent;
	ended.whole = whole;
}

static void look(void)			// how the picture that is coming stands, for the screens (locked)
{
	tvrx_view_t v = { .mode = -1 };
	if (rx)
		tvrx_view(rx, &v);
	T.coming = v.state != TVRX_LISTENING;
	T.begun += v.pictures - begun_seen;
	begun_seen = v.pictures;
	T.rx_mode = v.mode;
	T.rx_sent = v.sent;
	T.rx_line = v.line;
	T.rx_lines = v.lines;
	T.rx_lost = v.lost;
}

// Some of what there is to do with what came. A picture's last pass takes a while: the radio is asked for more meanwhile
static void read_some(uint32_t for_ms)
{
	static uint32_t said;
	const uint32_t t0 = dm_ms();
	bool more = rx != NULL, any = false;
	const uint32_t before = T.begun;
	while (more && dm_ms() - t0 < for_ms) {
		dm_lock();		// (a screen may be copying it)
		more = tvrx_work(rx);
		const bool one = ended.rgb != NULL;
		if (one) {
			T.pictures++;
			T.last_mode = (int8_t)ended.mode;
		}
		look();
		dm_unlock();
		any |= one;
		if (one) {
			uint8_t *rgb = ended.rgb;
			ended.rgb = NULL;
			if (got_one)
				got_one(rgb, ended.w, ended.h, ended.mode, ended.sent, ended.whole);
			else
				free(rgb);
		}
	}
	// (one that comes is drawn anew twice a second, on its own page only)
	if (any || T.begun != before || (T.coming && dm_watched() == DMW_TV && dm_due(said + 500u))) {
		said = dm_ms();
		dm_changed();
	}
}

static void hearing_ends(void)		// the radio's screen has closed, or it has gone: what there is of a picture is kept
{
	if (!rx)
		return;
	dm_lock();
	tvrx_stop(rx);
	dm_unlock();
	read_some(1000);
	dm_lock();
	tvrx_t *r = rx;
	rx = NULL;
	begun_seen = 0;
	look();
	dm_unlock();
	tvrx_free(r);
	dm_changed();
}

static void track(void)
{
	static uint8_t r[DL_REPLY_MAX];
	const uint8_t op = OP_TRACK;
	int got = 0;
	next_track = dm_ms() + TRACK_MS;
	const int st = dm_ask(DL_SSTV, &op, 1, r, sizeof(r), &got);
	if (st == DL_UNAVAILABLE) {		// its screen has been closed
		hearing_ends();
		next_status = dm_ms();
		return;
	}
	if (st != DL_OK || got < 3 || !rx)
		return;
	dm_lock();
	for (int i = 0; i < r[0] && 3 + (i + 1) * (8 + TVRX_BLOCK) <= got; i++) {
		const uint8_t *b = r + 3 + i * (8 + TVRX_BLOCK);
		tvrx_block(rx, dl_u32(b), b[4] & 1, b + 8);
	}
	dm_unlock();
}

// ---- What is sent -------------------------------------------------------------------------------------------------
static void tx_over(int state, const char *why)
{
	dm_lock();
	free(tx.rgb);
	memset(&tx, 0, sizeof(tx));
	T.tx = (uint8_t)state;
	snprintf(T.tx_why, sizeof(T.tx_why), "%s", why ? why : "");
	dm_unlock();
	dm_changed();
	next_status = dm_ms();
}

// One scan as the radio takes it: each dot 0 to 63, four of them in three bytes. There are fewer dots than the picture is
// wide where the cable couldn't keep up or the mode has fewer: each is the mean of those it covers
static void make_scan(uint32_t period, int s)
{
	const tv_mode_t *m = &tv_modes[tx.mode];
	const int w = m->w, n = tx.scan[s].dots;
	int what = tx.scan[s].what, y = (int)period * tx.per + tx.scan[s].line, y2;
	if (what == S_C)		// Robot 36 has one of the two colors with each line
		what = y & 1 ? S_BY : S_RY;
	if (tx.lines != m->h)
		y = y * m->h / tx.lines;
	y2 = y;
	if ((what == S_RY || what == S_BY) && (tx.per == 2 || tx.scan[s].what == S_C)) {	// the color is for two lines: of both
		y &= ~1;
		y2 = y + 1;
	}
	const uint8_t *a = tx.rgb + (size_t)(y < m->h ? y : m->h - 1) * (size_t)w * 3;
	const uint8_t *b = tx.rgb + (size_t)(y2 < m->h ? y2 : m->h - 1) * (size_t)w * 3;
	uint32_t four = 0;
	uint8_t *o = tx.made;
	for (int i = 0; i < n; i++) {
		const int from = i * w * 16 / n, to = (i + 1) * w * 16 / n;
		int c[3] = { 0 }, all = 0;
		for (int x = from >> 4; x < w && x << 4 < to; x++) {
			const int lo = x << 4 > from ? x << 4 : from, hi = (x + 1) << 4 < to ? (x + 1) << 4 : to, part = hi - lo;
			for (int k = 0; k < 3; k++)
				c[k] += (a[3 * x + k] + b[3 * x + k]) * part;
			all += 2 * part;
		}
		const int r = c[0] / all, g = c[1] / all, bl = c[2] / all;
		int v = what == S_R ? r : what == S_G ? g : what == S_B ? bl : what == S_Y ? (77 * r + 150 * g + 29 * bl) >> 8 :
			what == S_RY ? 128 + ((128 * r - 107 * g - 21 * bl) >> 8) : 128 + ((128 * bl - 43 * r - 85 * g) >> 8);
		v = v < 0 ? 0 : v > 255 ? 255 : v;
		four = four << 6 | (uint32_t)((v * 63 + 127) / 255);
		if (i % 4 == 3) {
			*o++ = (uint8_t)(four >> 16);
			*o++ = (uint8_t)(four >> 8);
			*o++ = (uint8_t)four;
			four = 0;
		}
	}
}
static void give(uint32_t at, uint8_t *out, int n)	// so many bytes of the picture from there on
{
	for (int have = 0, k; have < n; have += k, at += (uint32_t)k) {
		if (at < tx.made_at || at >= tx.made_at + tx.made_n) {
			const uint32_t p = at / tx.period;
			uint32_t from = p * tx.period;
			int s = 0;
			while (s < tx.n - 1 && at >= from + tx.scan[s].dots * 3u / 4u)
				from += tx.scan[s++].dots * 3u / 4u;
			make_scan(p, s);
			tx.made_at = from;
			tx.made_n = tx.scan[s].dots * 3u / 4u;
		}
		k = (int)(tx.made_at + tx.made_n - at);
		k = k < n - have ? k : n - have;
		memcpy(out + have, tx.made + (at - tx.made_at), (size_t)k);
	}
}

static void begin(void)
{
	uint8_t q[3 + 10] = { OP_BEGIN, (uint8_t)tx.mode, (uint8_t)strlen(tx.call) }, r[13 + 4 * SCANS];
	memcpy(q + 3, tx.call, q[2]);
	int got = 0;
	tx.next = dm_ms() + 150u;
	const int st = dm_ask(DL_SSTV, q, 3 + q[2], r, sizeof(r), &got);
	if (st < 0 || (st == DL_BUSY && !dm_due(tx.until)))
		return;				// (a missed answer, or the radio still giving back the memory of what it heard)
	if (st != DL_OK) {
		tx_over(DMX_FAILED, st == DL_UNAVAILABLE ? "Open Tools > SSTV on the DM-32 first" : st == DL_BUSY ?
			"The radio is busy sending" : st == DL_BAD_ARG ? "The radio doesn't have this mode" : "The radio said no");
		return;
	}
	tx.s = (dm_stream_t){ .cmd = DL_SSTV, .total = dl_u32(r), .ring = dl_u16(r + 4) };
	tx.lines = dl_u16(r + 6);
	tx.per = r[10];
	tx.n = r[11];
	bool ok = got >= 13 && tx.n && tx.n <= SCANS && got >= 13 + 4 * tx.n && tx.s.ring >= DM_PIECE && tx.lines && tx.per;
	tx.period = 0;
	for (int i = 0; ok && i < tx.n; i++) {
		tx.scan[i].line = r[13 + 4 * i];
		tx.scan[i].what = r[14 + 4 * i];
		tx.scan[i].dots = dl_u16(r + 15 + 4 * i);
		ok = tx.scan[i].what < S_KINDS && tx.scan[i].dots && tx.scan[i].dots % 4 == 0 && tx.scan[i].dots <= 640;
		tx.period += tx.scan[i].dots * 3u / 4u;
	}
	if (!ok || tx.s.total != tx.period * dl_u16(r + 8)) {
		const uint8_t op = OP_CANCEL;
		dm_ask(DL_SSTV, &op, 1, NULL, 0, NULL);
		tx_over(DMX_FAILED, "The radio wants the picture in a way this app doesn't know");
		return;
	}
	tx.begun = true;
	tx.made_n = 0;
	tx.next = dm_ms() + 500u;
	dm_lock();
	T.tx = DMX_LOADING;
	T.tx_lines = tx.lines;
	dm_unlock();
	dm_changed();
}

static bool status(void)		// how its SSTV stands. False: no answer to that
{
	uint8_t r[34];
	const uint8_t op = OP_STATUS;
	int got = 0;
	const int st = dm_ask(DL_SSTV, &op, 1, r, sizeof(r), &got);
	if (st < 0)
		return false;
	if (st == DL_UNKNOWN || st == DL_UNAVAILABLE)
		none = true;
	if (st != DL_OK || got < 34) {
		dm_lock();
		T.state = DMT_NONE;
		dm_unlock();
		dm_changed();
		return false;
	}
	dm_lock();
	const dm_tv_t was = T;
	T.state = r[1] & F_OPEN ? DMT_OPEN : DMT_CLOSED;
	T.rx = r[2];
	T.level = r[6];
	T.radio_tx = r[11];
	if (tx.begun && r[1] & F_OURS) {
		T.tx = (uint8_t)(r[11] == TX_SENDING ? DMX_SENDING : tx.s.go ? DMX_WAITING : DMX_LOADING);
		T.tx_line = dl_u16(r + 14);
		T.tx_grey = dl_u16(r + 18);
	}
	const bool moved = memcmp(&was, &T, sizeof(T)) != 0;
	dm_unlock();
	if (moved)
		dm_changed();
	return true;
}

// The picture has gone from the radio: it was sent, or stopped, or refused
static void finish(void)
{
	if (!status())
		return;				// (asked again at the next step)
	dm_lock();
	const int how = T.radio_tx;
	const unsigned grey = T.tx_grey;
	dm_unlock();
	char b[80] = "";
	if (how == TX_SENT && grey)
		snprintf(b, sizeof(b), "%u lines went out grey: the cable was slow", grey);
	tx_over(how == TX_SENT ? DMX_SENT : how == TX_REFUSED ? DMX_FAILED : DMX_STOPPED, how == TX_SENT ? b : how == TX_REFUSED ?
		"The radio can't send on this channel: pick an FM channel it may send on" : tx.stopping ? "Stopped" :
		"The radio stopped it: PTT, its screen closed, or the channel stayed busy");
}

static bool send_step(uint32_t *wait)
{
	dm_lock();
	const bool cancel = want.cancel;
	want.cancel = false;
	dm_unlock();
	if (cancel && !tx.begun) {
		tx_over(DMX_STOPPED, "Stopped");
		return true;
	}
	if (cancel && !tx.stopping) {
		const uint8_t op = OP_CANCEL;
		dm_ask(DL_SSTV, &op, 1, NULL, 0, NULL);
		tx.stopping = true;
		return true;
	}
	if (!tx.begun) {
		if (!dm_due(tx.next)) {
			*wait = *wait < 50 ? *wait : 50;
			return false;
		}
		begin();
		return true;
	}
	if (dm_due(tx.next)) {
		tx.next = dm_ms() + 500u;
		status();
		return true;
	}
	switch (dm_stream_step(&tx.s, tx.stopping, give, wait)) {
	case DMS_NOT_DUE: return false;
	case DMS_GONE: finish(); return true;
	default: return true;
	}
}

// ---- Its steps ----------------------------------------------------------------------------------------------------
void dm_tv_found(void)
{
	found = true;
	none = no_room = false;
	next_status = dm_ms();
}

void dm_tv_lost(void)
{
	if (!found && !tx.rgb && !rx)
		return;
	found = false;
	hearing_ends();
	if (tx.rgb)
		tx_over(DMX_FAILED, "The radio stopped answering");
	dm_lock();
	free(want.rgb);			// (one that waited for it has nobody to go to)
	if (want.rgb) {
		T.tx = DMX_FAILED;
		snprintf(T.tx_why, sizeof(T.tx_why), "The radio stopped answering");
	}
	want.rgb = NULL;
	want.cancel = false;
	T.state = DMT_UNKNOWN;
	dm_unlock();
	dm_changed();
}

bool dm_tv_busy(void) { return rx || tx.rgb; }

bool dm_tv_step(uint32_t *wait)
{
	if (!found || none)
		return false;
	dm_lock();
	uint8_t *rgb = tx.rgb ? NULL : want.rgb;
	if (rgb) {
		want.rgb = NULL;
		want.cancel = false;
		memset(&tx, 0, sizeof(tx));
		tx.rgb = rgb;
		tx.mode = want.mode;
		memcpy(tx.call, want.call, sizeof(tx.call));
	}
	dm_unlock();
	if (rgb) {
		hearing_ends();			// the radio's memory for what it hears goes to the picture
		tx.until = dm_ms() + BEGIN_FOR_MS;
		tx.next = dm_ms();
	}
	if (tx.rgb)
		return send_step(wait);
	if (rx) {
		if (dm_due(next_track)) {
			track();
			read_some(15);
			*wait = 5;
			return true;
		}
		read_some(15);			// (what is left of it, a picture's last pass)
		const uint32_t left = next_track - dm_ms();
		*wait = left < *wait ? left : *wait;
	}
	if (!dm_due(next_status))
		return false;
	next_status = dm_ms() + STATUS_MS;
	status();
	dm_lock();
	const bool open = T.state == DMT_OPEN;
	dm_unlock();
	if (open && !rx) {
		tvrx_t *r = tvrx_new(heard, NULL);
		dm_lock();
		rx = r;
		begun_seen = 0;
		T.no_room = no_room = !r;
		dm_unlock();
		next_track = dm_ms();
	} else if (!open && rx) {
		hearing_ends();
	}
	return true;
}

// ---- For the screens ----------------------------------------------------------------------------------------------
void dm32_tv(dm_tv_t *t)
{
	dm_lock();
	*t = T;
	if (want.rgb)
		t->tx = DMX_STARTING;
	dm_unlock();
}

bool dm32_tv_send(uint8_t *rgb, int mode, const char *call)
{
	bool ok = false;
	dm_lock();
	if (rgb && mode >= 0 && mode < TV_MODES && T.state == DMT_OPEN && !want.rgb && !tx.rgb) {
		int n = 0;
		for (; *call && n < 10; call++) {	// what the callsign after a picture has letters for
			const char c = *call >= 'a' && *call <= 'z' ? (char)(*call - 32) : *call;
			if (c >= 0x20 && c < 0x60)
				want.call[n++] = c;
		}
		want.call[n] = 0;
		want.rgb = rgb;
		want.mode = mode;
		want.cancel = false;
		T.tx = DMX_STARTING;
		T.tx_mode = (int8_t)mode;
		T.tx_line = T.tx_grey = 0;
		T.tx_lines = tv_modes[mode].h;
		T.tx_why[0] = 0;
		ok = true;
	}
	dm_unlock();
	if (!ok)
		free(rgb);
	return ok;
}

void dm32_tv_cancel(void)
{
	dm_lock();
	if (want.rgb) {				// not begun: it goes no further
		free(want.rgb);
		want.rgb = NULL;
		T.tx = DMX_STOPPED;
		snprintf(T.tx_why, sizeof(T.tx_why), "Stopped");
	} else if (tx.rgb) {
		want.cancel = true;
	}
	dm_unlock();
}

void dm32_tv_seen(void)			// how the last one went has been read
{
	dm_lock();
	if (!want.rgb && !tx.rgb)
		T.tx = DMX_NONE;
	dm_unlock();
}

bool dm32_tv_live(uint8_t *rgb, int *w, int *h)
{
	tvrx_view_t v = { 0 };
	dm_lock();
	if (rx)
		tvrx_view(rx, &v);
	if (v.rgb) {
		const int by = v.w > 320 ? 2 : 1;
		*w = v.w / by;
		*h = v.h / by;
		for (int y = 0; y < *h; y++) {
			const uint8_t *s = v.rgb + (size_t)(y * by) * v.w * 3;
			if (by == 1)
				memcpy(rgb + (size_t)y * (size_t)*w * 3, s, (size_t)*w * 3);
			else
				for (int x = 0; x < *w; x++)
					memcpy(rgb + ((size_t)y * (size_t)*w + (size_t)x) * 3, s + x * 6, 3);
		}
	}
	dm_unlock();
	return v.rgb != NULL;
}

void dm32_tv_got(void (*cb)(uint8_t *rgb, int w, int h, int mode, bool sent, bool whole)) { got_one = cb; }
