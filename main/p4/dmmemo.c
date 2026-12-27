// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: voice memos as packets (pkmemo.c has Tropo Pi's format for them). What is said while the button is held is
// packed with Codec2, open and never hidden, and goes out in packets through the radio, to a station or to anyone; one that is
// heard is put together, kept and played. Packet mode comes on for it by itself, and goes off again after. The newest 16, heard
// and sent, are kept in the P4's own flash, a file each
#include "dmapp.h"
#include "pkmemo.h"
#include "photo.h"
#include "../voice.h"
#include "navigate/nav_nz.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static scr_t page;
static struct { uint16_t version; uint8_t shorter, spare; char to[PK_CALL]; } cfg;	// how the last one went, and to whom
static EXT_BSS pm_t P;			// (under the lock, as what follows)

// ---- Kept ---------------------------------------------------------------------------------------------------------
#define MEMOS 16
typedef struct {
	bool used, ours, fresh, to_us, damaged, short_;
	char who[PK_CALL];		// who it is from, or who ours was for: "" anyone
	uint32_t utc, ms, missing_ms, n;
	uint32_t order;			// the higher, the later
	uint8_t *file;			// a Codec2 file: its head and n - VOICE_HEAD bytes
	bool dirty;			// its file in the flash isn't as it is here
} memo_t;
static EXT_BSS memo_t mm[MEMOS];
static uint32_t orders = 1, serial;
static struct { bool come; char who[PK_CALL]; } news;
static bool started;

static memo_t *slot(void)		// for another one: an empty one, or that of the oldest (one that has been played first)
{
	memo_t *m = NULL;
	for (int i = 0; i < MEMOS; i++) {
		if (!mm[i].used)
			return &mm[i];
		if (!m || (mm[i].fresh != m->fresh ? !mm[i].fresh : mm[i].order < m->order))
			m = &mm[i];
	}
	free(m->file);
	memset(m, 0, sizeof(*m));
	return m;
}

static memo_t *keep(const char *who, bool ours, int mode, const uint8_t *bits, uint32_t n)
{
	uint8_t *f = malloc(VOICE_HEAD + n);
	if (!f)
		return NULL;
	voice_c2_head(f, mode == PM_CLEAR ? VOICE_M_1300 : VOICE_M_700C);
	memcpy(f + VOICE_HEAD, bits, n);
	memo_t *m = slot();
	*m = (memo_t){ .used = true, .ours = ours, .short_ = mode == PM_SHORT, .utc = app_time(), .ms = pm_ms(mode, n), .n = VOICE_HEAD + n, .file = f,
		       .order = orders++, .dirty = true };
	snprintf(m->who, sizeof(m->who), "%s", who);
	serial++;
	return m;
}

#define MAGIC "TPM1"
#define FILE_HEAD 36
static uint32_t sum(const uint8_t *b, uint32_t n)
{
	uint32_t h = 2166136261u;
	while (n--)
		h = (h ^ *b++) * 16777619u;
	return h;
}
static void file_name(int i, char *b, size_t n) { snprintf(b, n, "dm32m%02d", i); }

static bool work(void)			// (the files' task: one of them at a time)
{
	int at = -1;
	uint8_t *b = NULL;
	uint32_t n = 0;
	app_lock();
	for (int i = 0; i < MEMOS && at < 0; i++)
		if (mm[i].dirty)
			at = i;
	if (at >= 0) {
		memo_t *m = &mm[at];
		m->dirty = false;
		n = m->used ? FILE_HEAD + m->n + 4 : 8;
		b = calloc(1, n);
		if (b) {
			memcpy(b, MAGIC, 4);
			if (m->used) {
				b[4] = (uint8_t)(1 | m->ours << 1 | m->fresh << 2 | m->to_us << 3 | m->damaged << 4 | m->short_ << 5);
				memcpy(b + 6, m->who, sizeof(m->who));
				memcpy(b + 16, &m->utc, 4);
				memcpy(b + 20, &m->ms, 4);
				memcpy(b + 24, &m->missing_ms, 4);
				memcpy(b + 28, &m->order, 4);
				memcpy(b + 32, &m->n, 4);
				memcpy(b + FILE_HEAD, m->file, m->n);
			}
			const uint32_t s = sum(b, n - 4);
			memcpy(b + n - 4, &s, 4);
		}
	}
	app_unlock();
	if (at < 0)
		return false;
	char name[16];
	file_name(at, name, sizeof(name));
	if (b)
		(void)dm_keep_write(name, b, (int)n);
	free(b);
	return true;
}

static bool read_one(int i, bool older)
{
	char name[16];
	int n = 0;
	file_name(i, name, sizeof(name));
	uint8_t *b = dm_keep_read(name, older, FILE_HEAD + VOICE_HEAD + PM_BYTES + 4, &n);
	uint32_t s = 0, len = 0;
	bool ok = b && n >= 8 && !memcmp(b, MAGIC, 4);
	if (ok)
		memcpy(&s, b + n - 4, 4);
	ok = ok && s == sum(b, (uint32_t)n - 4);
	if (ok && b[4] & 1) {
		ok = n > FILE_HEAD + 4 && !b[15];
		if (ok)
			memcpy(&len, b + 32, 4);
		int mode;
		uint32_t frames;
		ok = ok && len == (uint32_t)n - FILE_HEAD - 4 && voice_c2_check(b + FILE_HEAD, len, &mode, &frames);
		uint8_t *f = ok ? malloc(len) : NULL;
		if (f) {
			memo_t *m = &mm[i];
			memset(m, 0, sizeof(*m));
			m->used = true;
			m->ours = b[4] >> 1 & 1;
			m->fresh = b[4] >> 2 & 1;
			m->to_us = b[4] >> 3 & 1;
			m->damaged = b[4] >> 4 & 1;
			m->short_ = b[4] >> 5 & 1;
			memcpy(m->who, b + 6, sizeof(m->who));
			memcpy(&m->utc, b + 16, 4);
			memcpy(&m->ms, b + 20, 4);
			memcpy(&m->missing_ms, b + 24, 4);
			memcpy(&m->order, b + 28, 4);
			memcpy(f, b + FILE_HEAD, len);
			m->n = len;
			m->file = f;
			if (m->order >= orders)
				orders = m->order + 1;
		}
	}
	free(b);
	return ok;
}

// ---- The packet side: with the lock held ---------------------------------------------------------------------------
static bool io_send(void *c, const uint8_t *f, int n) { (void)c; return dm32_pkt_send(f, n, DMK_MEMO); }
static uint32_t io_ms(void *c) { (void)c; return hw_ms(); }
static void io_moved(void *c) { (void)c; serial++; }
static void io_heard(void *c, const pm_heard_t *h)
{
	(void)c;
	memo_t *m = keep(h->from, false, h->mode, h->bits, h->n);
	if (!m)
		return;
	m->fresh = true;
	m->to_us = h->to_us;
	m->damaged = h->damaged;
	m->missing_ms = h->missing_ms;
	news.come = true;
	snprintf(news.who, sizeof(news.who), "%s", h->from);
}
void dm_memo_frame(const pk_frame_t *f) { pm_receive(&P, f); }
void dm_memo_gone(const uint8_t *f, int n, const char *why)
{
	const bool was = pm_busy(&P);
	pm_gone(&P, f, n, why);
	if (why && was)
		dm32_pkt_drop(DMK_MEMO);
}
void dm_memo_tick(void) { pm_tick(&P); }
void dm_memo_call(const char *call) { pm_call(&P, call); }
bool dm_memo_busy(void) { return pm_busy(&P); }

int dm_memo_new(void)
{
	int n = 0;
	app_lock();
	for (int i = 0; i < MEMOS; i++)
		n += mm[i].used && mm[i].fresh;
	app_unlock();
	return n;
}

// ---- Said here ----------------------------------------------------------------------------------------------------
static bool down, rec;
static volatile bool packed;		// one has been, and is to go: for the screens' task
static uint8_t *saying;			// what was said, packed: from the voice task to the screens'
static uint32_t saying_n;
static int saying_mode;

static void spoken(const int16_t *pcm, uint32_t n)	// (on the voice task, which has the stack for the codec)
{
	const int mode = cfg.shorter ? PM_SHORT : PM_CLEAR;
	const uint32_t max = VOICE_HEAD + PM_BYTES;
	uint8_t *f = malloc(max);
	const uint32_t len = f ? voice_encode(mode == PM_SHORT ? VOICE_M_700C : VOICE_M_1300, pcm, n, f, max) : 0;
	app_lock();
	free(saying);
	saying = len ? f : NULL;
	saying_n = len;
	saying_mode = mode;
	packed = true;
	app_unlock();
	if (!len)
		free(f);
	ui_dirty_from_task();
}

static void send_it(int mode, const uint8_t *bits, uint32_t n)
{
	const dm_view_t *v = dm_now();
	const char *why = v->state != DM_READY ? "There is no DM-32 on the cable" : !v->pkt.built ? "The radio's firmware has no packet radio" :
			  !v->pkt.can_send ? "The radio's channel can't send packets" : NULL;
	app_lock();
	if (!why)
		why = pm_send(&P, cfg.to, "", mode, bits, n);
	app_unlock();
	if (why)
		ui_toast("%s", why);
	dm_pkt_want();
}

// ---- The page -----------------------------------------------------------------------------------------------------
enum { M_TO = 1, M_SOUND, M_ROW, M_TALK, M_STOP };
static uint32_t held_order;

static void when_text(char *b, int n, uint32_t utc)
{
	if (!utc)
		b[0] = 0;
	else
		fmt_when(b, n, utc + (uint32_t)(nav_nz_utc_q(utc) * 900));
}

static void draw(scr_t *s)
{
	(void)s;
	typedef struct { bool ours, fresh, damaged; char who[PK_CALL]; uint32_t utc, ms, missing_ms, order; } row_;
	static row_ r[MEMOS];
	static int n;
	char b[96], t[24], who[16];
	voice_status_t st;
	const dm_view_t *v = dm_now();
	voice_status(&st);
	if (dm_trouble(false)) {
		if (v->pkt.known && !v->pkt.built)
			dm_notice(IC_WARN, "This radio's firmware has no packet radio", "Update Tropo on the DM-32UV.", true);
		else if (v->pkt.known && !v->pkt.can_send)
			dm_notice(IC_WARN, "This channel can't send them", "That takes FM simplex in the amateur band, with transmit allowed.", true);
	}
	ui_card();
	ui_row(M_TO, 0, &(row_t){ .icon = IC_SEND, .label = "To", .value = cfg.to[0] ? cfg.to : "Anyone", .flags = R_NEXT });
	snprintf(b, sizeof(b), "10 s of it is about %d s on the air", pm_air_s(cfg.shorter ? PM_SHORT : PM_CLEAR, 10000));
	ui_row(M_SOUND, 0, &(row_t){ .icon = IC_MIC, .label = "Sound", .value = cfg.shorter ? "Short" : "Clear", .sub = b, .flags = R_NEXT });
	ui_card_end();
	app_lock();
	int of = 0;
	const int got = pm_coming(&P, who, sizeof(who), &of);
	if (ui_piece() != 1) {
		n = 0;
		for (int i = 0; i < MEMOS; i++) {
			if (!mm[i].used)
				continue;
			int at = n++;
			while (at && r[at - 1].order < mm[i].order) {
				r[at] = r[at - 1];
				at--;
			}
			r[at] = (row_){ .ours = mm[i].ours, .fresh = mm[i].fresh, .damaged = mm[i].damaged, .utc = mm[i].utc, .ms = mm[i].ms,
					.missing_ms = mm[i].missing_ms, .order = mm[i].order };
			memcpy(r[at].who, mm[i].who, sizeof(r[at].who));
		}
	}
	app_unlock();
	if (got >= 0) {
		ui_card();
		snprintf(b, sizeof(b), "%d of %d", got, of);
		ui_row(0, 0, &(row_t){ .icon = IC_DOWNLOAD, .label = who, .sub = "A memo is coming", .value = b, .flags = R_STILL });
		ui_card_end();
	}
	if (!n) {
		ui_note("Hold the button and talk: it goes out in packets once you let go, for another P4 or a Tropo Pi with packet on to put together and play. "
			"Say your callsign in it.");
		return;
	}
	ui_card();
	for (int i = 0; i < n; i++) {
		char name[32];
		when_text(t, sizeof(t), r[i].utc);
		const bool plays = st.state == VS_PLAY && held_order == r[i].order;
		snprintf(name, sizeof(name), "%s%s", r[i].ours ? "To " : "", r[i].who[0] ? r[i].who : r[i].ours ? "anyone" : "?");
		snprintf(b, sizeof(b), "%s%s%u.%u s", t, t[0] ? ", " : "", (unsigned)(r[i].ms / 1000u), (unsigned)(r[i].ms / 100u % 10u));
		if (r[i].missing_ms)
			snprintf(b + strlen(b), sizeof(b) - strlen(b), ", %u.%u missing", (unsigned)(r[i].missing_ms / 1000u), (unsigned)(r[i].missing_ms / 100u % 10u));
		else if (r[i].damaged)
			snprintf(b + strlen(b), sizeof(b) - strlen(b), ", damaged");
		ui_row(M_ROW, (int)r[i].order, &(row_t){ .icon = plays ? IC_STOP : r[i].ours ? IC_SEND : IC_PLAY, .label = name, .sub = b,
							 .value = r[i].fresh ? "New" : "", .flags = (uint16_t)(R_HOLD | (r[i].fresh ? R_BADGE | R_STRONG : 0)) });
	}
	ui_card_end();
	ui_note("Tap one to hear it. Hold it to send it again, or delete it. The newest 16 are kept.");
}

static void foot(scr_t *s, int y)
{
	(void)s;
	char b[96] = "";
	voice_status_t st;
	voice_status(&st);
	app_lock();
	const int state = P.state, sent = P.sent, total = P.total;
	char why[sizeof(P.why)];
	memcpy(why, P.why, sizeof(why));
	app_unlock();
	const bool rec_ = st.state == VS_REC, going = state == PMS_GOING || state == PMS_AGAIN || state == PMS_ANSWER;
	const int x = UI_SIDE, bw = rec_ || down ? UI_W : going ? 170 : 236, w = UI_W - bw - 14;
	if (rec_ || down) {
		snprintf(b, sizeof(b), "Talk: %u s of %u", (unsigned)(st.rec_ms / 1000u), (unsigned)(st.max_ms / 1000u));
		d_round(x, y + 14, UI_W, 84, 42, th.warn);
		const int l = st.level[0] > st.level[1] ? st.level[0] : st.level[1];
		d_text_c(&f34b, UI_MID, y + 24, b, th.accfg);
		ui_bar(x + 40, y + 76, UI_W - 80, 10, l, th.accfg);
		ui_zone(M_TALK, 0, x, y + 14, UI_W, 84, Z_RAW);
		return;
	}
	if (st.state == VS_PACK) {
		snprintf(b, sizeof(b), "Getting it ready");
	} else if (state == PMS_GOING || state == PMS_AGAIN) {
		snprintf(b, sizeof(b), state == PMS_AGAIN ? "Some of it again: %d of %d" : "Sending: %d of %d", sent, total);
	} else if (state == PMS_ANSWER) {
		snprintf(b, sizeof(b), "All sent. Listening, in case some is asked for again");
	} else if (state == PMS_DONE || state == PMS_DONE_AGAIN) {
		snprintf(b, sizeof(b), "%s", why[0] ? why : state == PMS_DONE ? "Sent" : "Sent, some of it again");
	} else if (state == PMS_FAILED) {
		snprintf(b, sizeof(b), "%s", why);
	} else if (st.state == VS_PLAY) {
		snprintf(b, sizeof(b), "Playing: %u s of %u", (unsigned)(st.play_ms / 1000u), (unsigned)((st.play_total_ms + 999u) / 1000u));
	} else {
		snprintf(b, sizeof(b), hw_mic_present() ? "Up to 30 seconds" : "No microphone found");
	}
	if (going && state != PMS_ANSWER && total) {
		ui_text(&f28, x, y + 18, w, b, th.fg);
		ui_bar(x, y + 66, w, 18, sent * 100 / total, th.acc);
	} else {
		d_wrap(&f24, x, y + (d_textw(&f24, b) > w ? 14 : 38), w, b, state == PMS_FAILED || (state == PMS_DONE && why[0]) ? th.warn : th.fg, 3, false, true);
	}
	if (going)
		ui_button(M_STOP, 0, x + UI_W - bw, y + 14, bw, 84, IC_NONE, state == PMS_ANSWER ? "Done" : "Stop", state == PMS_ANSWER ? B_PLAIN : B_WARN, false);
	else {
		const bool off = st.state == VS_PACK || !hw_mic_present();
		d_round(x + UI_W - bw, y + 14, bw, 84, 42, off ? th.line : th.acc);
		d_icon(IC_MIC, 32, x + UI_W - bw + 18, y + 40, off ? th.dim : th.accfg);
		d_text(&f28, x + UI_W - bw + 58, y + 40, "Hold to talk", off ? th.dim : th.accfg);
		ui_zone(M_TALK, 0, x + UI_W - bw, y + 14, bw, 84, Z_RAW);
	}
}

static void press(scr_t *s, int id, int arg, bool on)
{
	(void)s;
	(void)arg;
	char why[56];
	if (id != M_TALK)
		return;
	if (!on) {
		if (down && rec)
			voice_rec_stop();
		down = false;
		return;
	}
	app_lock();
	const bool busy = pm_busy(&P);
	app_unlock();
	if (busy) {
		ui_toast("The last one is still going");
	} else if (!voice_rec_raw(spoken, 30, why, sizeof(why))) {
		ui_toast("%s", why);
	} else {
		app_lock();
		pm_seen(&P);
		app_unlock();
		hw_buzz(25);
		rec = down = true;
	}
}
static bool key(scr_t *s, const hw_key_t *k)	// the key with the microphone is the one to hold
{
	if (k->key != KB_REC)
		return false;
	if (!k->again)
		press(s, M_TALK, 0, k->down);
	ui_dirty();
	return true;
}

static void to_done(const char *call) { snprintf(cfg.to, sizeof(cfg.to), "%.9s", call); hw_kv_set("dmmemo", &cfg, sizeof(cfg)); }
static void to_typed(const char *t, void *c)
{
	(void)c;
	ax25_addr_t a;
	char b[16];
	if (!t[0]) {
		to_done("");
	} else if (ax25_addr_parse(t, strlen(t), &a)) {
		ax25_addr_format(&a, false, b);
		to_done(b);
	} else {
		ui_toast("That isn't a callsign");
	}
}
static void to_menu(int i, void *c)
{
	(void)c;
	if (!i)
		to_done("");
	else
		ui_edit_text("A memo to", "Their callsign and number, like ZL1ABC-7", cfg.to, 9, ED_CALL, "OK", to_typed, NULL);
}
static void sound_menu(int i, void *c)
{
	(void)c;
	cfg.shorter = i == 1;
	hw_kv_set("dmmemo", &cfg, sizeof(cfg));
}

static memo_t *by_order(uint32_t o)	// (under the lock)
{
	for (int i = 0; i < MEMOS; i++)
		if (mm[i].used && mm[i].order == o)
			return &mm[i];
	return NULL;
}
static void play(uint32_t o)
{
	voice_status_t st;
	voice_status(&st);
	if (st.state == VS_PLAY) {
		voice_cancel();
		if (held_order == o)
			return;
	}
	char who[PK_CALL + 4];
	app_lock();
	memo_t *m = by_order(o);
	uint8_t *f = m ? malloc(m->n) : NULL;
	const uint32_t n = f ? m->n : 0;
	if (f) {
		memcpy(f, m->file, n);
		snprintf(who, sizeof(who), "%s", m->ours ? "your own" : m->who);
	}
	app_unlock();
	held_order = o;
	const bool ok = f && voice_play(f, n, who);
	free(f);
	if (!ok) {
		ui_toast("It can't be played now");
		return;
	}
	app_lock();
	m = by_order(o);
	if (m && m->fresh) {
		m->fresh = false;
		m->dirty = true;
		serial++;
	}
	app_unlock();
	photo_poke();
}
static void one_done(int i, void *c)
{
	(void)c;
	app_lock();
	memo_t *m = by_order(held_order);
	if (i == 1 && m) {
		free(m->file);
		memset(m, 0, sizeof(*m));
		m->dirty = true;
		serial++;
	}
	uint8_t *f = i == 0 && m ? malloc(m->n) : NULL;
	const uint32_t n = f ? m->n : 0;
	const int mode = m && m->short_ ? PM_SHORT : PM_CLEAR;
	if (f)
		memcpy(f, m->file, n);
	app_unlock();
	if (f)
		send_it(mode, f + VOICE_HEAD, n - VOICE_HEAD);
	free(f);
	photo_poke();
}
static void hold(scr_t *s, int id, int arg)
{
	(void)s;
	if (id != M_ROW)
		return;
	held_order = (uint32_t)arg;
	char t[40];
	snprintf(t, sizeof(t), "Send it to %s", cfg.to[0] ? cfg.to : "anyone");
	const mitem_t it[2] = { { IC_SEND, t, NULL, 0 }, { IC_TRASH, "Delete it", NULL, MI_WARN } };
	ui_menu("This memo", NULL, it, 2, one_done, NULL);
}
static void tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == M_ROW) {
		play((uint32_t)arg);
	} else if (id == M_TO) {
		const mitem_t it[2] = { { IC_STATIONS, "Anyone who hears it", NULL, cfg.to[0] ? 0 : MI_ON },
					{ IC_EDIT, "A station", "It asks for the pieces it missed", cfg.to[0] ? MI_ON : 0 } };
		ui_menu("To", NULL, it, 2, to_menu, NULL);
	} else if (id == M_SOUND) {
		const mitem_t it[2] = { { IC_MIC, "Clear", "Codec2 at 1300 bits a second", cfg.shorter ? 0 : MI_ON },
					{ IC_BOLT, "Short", "At 700: half the time on the air, and harder to follow", cfg.shorter ? MI_ON : 0 } };
		ui_menu("Sound", NULL, it, 2, sound_menu, NULL);
	} else if (id == M_STOP) {
		app_lock();
		pm_stop(&P);
		dm32_pkt_drop(DMK_MEMO);
		app_unlock();
		dm_pkt_want();
	}
}
static void tick(scr_t *s)
{
	(void)s;
	static uint32_t t, seen;
	voice_status_t st;
	voice_status(&st);
	if (serial != seen || hw_ms() - t > (st.state == VS_REC ? 100u : 500u)) {
		seen = serial;
		t = hw_ms();
		ui_dirty();
	}
}
static void show(scr_t *s) { (void)s; dm32_watch(DMW_PKT); }
static void close_(scr_t *s)
{
	(void)s;
	app_lock();
	pm_seen(&P);
	app_unlock();
}

void dm_memo_open(void)
{
	if (ui_top() == &page)
		return;
	page = (scr_t){ .title = "Voice memos", .draw = draw, .tap = tap, .hold = hold, .press = press, .tick = tick, .show = show, .close = close_, .key = key,
			.foot_h = 112, .foot = foot };
	ui_push(&page);
}
void dm_memo_row(int id)
{
	char b[24] = "";
	const int n = dm_memo_new();
	if (n)
		snprintf(b, sizeof(b), "%d new", n);
	ui_row(id, 0, &(row_t){ .icon = IC_VOLUME, .label = "Voice memos", .sub = "As packets, to a P4 or a Pi", .value = b,
				.flags = (uint16_t)(R_NEXT | (n ? R_BADGE | R_STRONG : 0)) });
}

// ---- Behind every screen ------------------------------------------------------------------------------------------
void dm_memo_start(void)
{
	static const pm_io_t io = { .send = io_send, .ms = io_ms, .heard = io_heard, .moved = io_moved };
	if (started)
		return;
	started = true;
	if (!hw_kv_get("dmmemo", &cfg, sizeof(cfg)) || cfg.version != 1 || cfg.to[sizeof(cfg.to) - 1]) {
		memset(&cfg, 0, sizeof(cfg));
		cfg.version = 1;
	}
	for (int i = 0; i < MEMOS; i++)
		if (!read_one(i, false))
			(void)read_one(i, true);
	pm_init(&P, &io, (uint16_t)hw_rand());
	photo_also(work);
}
static void to_page(void) { dm_show(dm_memo_open); }

void dm_memo_poll(void)
{
	if (!started)
		return;
	if (packed) {
		app_lock();
		uint8_t *f = saying;
		const uint32_t n = saying_n;
		const int mode = saying_mode;
		saying = NULL;
		packed = false;
		if (f)
			(void)keep(cfg.to, true, mode, f + VOICE_HEAD, n - VOICE_HEAD);
		app_unlock();
		if (f)
			send_it(mode, f + VOICE_HEAD, n - VOICE_HEAD);
		else
			ui_toast("It couldn't be packed");
		free(f);
	}
	app_lock();
	const bool come = news.come;
	char who[PK_CALL];
	memcpy(who, news.who, sizeof(who));
	news.come = false;
	bool any = false;
	for (int i = 0; i < MEMOS; i++)
		any |= mm[i].dirty;
	app_unlock();
	if (any)
		photo_poke();
	if (come) {
		if (!ui_shown(&page))
			ui_banner(IC_VOLUME, who, "A voice memo from the air", to_page);
		if (P4.buzz)
			hw_buzz(120);
		ui_dirty();
	}
	// its page was left with somebody talking: that isn't sent
	if (rec) {
		voice_status_t st;
		voice_status(&st);
		if (ui_top() != &page || ui_asleep()) {
			if (st.talking)
				voice_cancel();
			rec = down = false;
		} else if (!st.talking) {
			rec = false;
		}
	}
}
