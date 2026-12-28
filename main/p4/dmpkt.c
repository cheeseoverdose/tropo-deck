// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: packet radio, with the radio as the modem on the FM channel it is on (../dm32_pkt.c moves the frames, pkt.c
// is what is said by them). A terminal: to a BBS, a node or another station, and what is said to everyone on the channel. A
// mailbox that others connect to. The stations heard (dmheard.c), and every frame as it went by. All of it is off until it is
// turned on here, and off again when the P4 is switched on. The mailbox outlives that, in the P4's own flash
#include "dmapp.h"
#include "pkmemo.h"
#include "maillink.h"
#include "kiss.h"
#include "wifi.h"
#include "../web.h"
#include "dmtrk.h"
#include "photo.h"
#include "navigate/nav_nz.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static scr_t main_, term, mon, boxes, letter, setup;

// ---- Its settings -------------------------------------------------------------------------------------------------
#define RECENT 4
static struct {
	uint16_t version, beacon_min;
	uint8_t term_ssid, box_ssid, box_off;
	uint8_t kiss;			// apps on the Wi-Fi may have the radio as their modem (kiss.h)
	char to[PK_CALL], via[64], beacon[PK_TEXT + 1];
	char recent[RECENT][48];	// whom the terminal has been to: "ZL2BBS-1 via ZL2DIG", the last one first
} cfg;
#define CFG_VERSION 1
static void cfg_load(void)
{
	if (hw_kv_get("dmpkt", &cfg, sizeof(cfg)) && cfg.version == CFG_VERSION)
		return;
	memset(&cfg, 0, sizeof(cfg));
	cfg.version = CFG_VERSION;
	cfg.box_ssid = 1;
	snprintf(cfg.to, sizeof(cfg.to), "CQ");
}
static void cfg_save(void) { hw_kv_set("dmpkt", &cfg, sizeof(cfg)); }

// ---- Letters ------------------------------------------------------------------------------------------------------
void dm_from_air(char *out, size_t max, const uint8_t *t, int n) { d_from_utf8(out, max, t, n); }
// ... and what is typed here as it goes out: Latin-1, the long vowels without their bars
void dm_to_air(char *out, size_t max, const char *t)
{
	static const char plain[16] = { 'a', 'e', 'i', 'o', 'u', 'A', 'E', 'I', 'O', 'U', '-', '\'', '.', '^', 'v', '-' };
	size_t at = 0;
	for (; *t && at + 1 < max; t++) {
		const uint8_t c = (uint8_t)*t;
		out[at++] = c >= 0x80 && c < 0x90 ? plain[c - 0x80] : (char)c;
	}
	out[at] = 0;
}

// ---- Lines, for the terminal and the monitor ----------------------------------------------------------------------
#define COLS_UP		41		// letters across the screen held upright,
#define COLS_SIDE	80		// ... and sideways: what most BBSs write for
#define LINE		300
typedef struct {
	uint8_t kind;			// PKL_*
	bool open;			// its end hasn't come
	uint8_t rows[2];		// lines of the screen it takes, upright and sideways
	uint16_t n;
	uint32_t utc;
	char t[LINE];
} ln_t;
typedef struct { ln_t *l; int max, at, n; uint32_t serial; } lines_t;
#define TERM	400
#define MON	200
static EXT_BSS ln_t term_l[TERM], mon_l[MON];
static lines_t T = { .l = term_l, .max = TERM }, M = { .l = mon_l, .max = MON };	// (under the lock)

static int row_end(const char *t, int n, int from, int cols, int *next)	// where the line of the screen that begins there ends
{
	int e = n;
	*next = n;
	if (n - from > cols) {
		e = from + cols;
		for (int i = e; i > e - cols / 3; i--)	// (at the end of a word, unless that is a long way back)
			if (t[i] == ' ') {
				*next = i + 1;
				return i;
			}
		*next = e;
	}
	return e;
}
static void measure(ln_t *l)
{
	for (int k = 0; k < 2; k++) {
		int rows = 1, at = 0;
		for (;;) {
			(void)row_end(l->t, l->n, at, k ? COLS_SIDE : COLS_UP, &at);
			if (at >= l->n)
				break;
			rows++;
		}
		l->rows[k] = (uint8_t)rows;
	}
}
static ln_t *line_at(lines_t *g, int i) { return &g->l[(g->at + i) % g->max]; }	// 0: the oldest
static void add(lines_t *g, int kind, const char *t, int n, bool open)
{
	ln_t *l;
	if (g->n == g->max) {
		g->at = (g->at + 1) % g->max;
		g->n--;
	}
	l = line_at(g, g->n++);
	l->kind = (uint8_t)kind;
	l->open = open;
	l->utc = app_time();
	l->n = (uint16_t)(n < LINE ? n : LINE);
	memcpy(l->t, t, l->n);
	measure(l);
	g->serial++;
}

// ---- The engine: called from the cable's task with the lock held, or from the screens' ------------------------------
static EXT_BSS pk_t E;
static EXT_BSS pb_t box;
static bool started, want;
static struct { bool called, letter; char who[PK_CALL], from[PK_CALL]; } news;	// to be said over whatever is on the screen
static uint32_t box_seen;
static uint32_t refused_ms;
static char refused_why[96];

static bool io_send(void *c, const uint8_t *f, int n) { (void)c; return dm32_pkt_send(f, n, DMK_TALK); }
static uint32_t io_ms(void *c) { (void)c; return hw_ms(); }
static uint32_t io_rnd(void *c) { (void)c; return hw_rand(); }
static uint32_t io_utc(void *c) { (void)c; return app_time(); }
static uint32_t local(uint32_t utc) { return utc ? utc + (uint32_t)(nav_nz_utc_q(utc) * 900) : 0; }
static void io_when(void *c, char *b, size_t n, uint32_t utc)	// "28/12 17:45", by New Zealand's clock
{
	(void)c;
	int y, m, d;
	const uint32_t t = local(utc);
	if (!utc) {
		snprintf(b, n, "--/-- --:--");
		return;
	}
	trk_ymd(t / 86400u, &y, &m, &d);
	snprintf(b, n, "%02d/%02d %02u:%02u", d, m, (unsigned)(t % 86400u / 3600u), (unsigned)(t / 60u % 60u));
}

// The engine only runs with the lock held, so the text it is making stands outside the stack: the cable's task has 8 KB of it.
static EXT_BSS char on_air[1100], shown[1100];

static void io_line(void *c, int kind, const char *peer, const char *text, int n, bool more, bool open)
{
	(void)c;
	char *const t = shown;
	dm_from_air(t, sizeof(shown), (const uint8_t *)text, n);
	if (more) {			// on from one whose end hadn't come: there, if it is still near the end of what is shown
		for (int i = T.n - 1; i >= 0 && i > T.n - 6; i--) {
			ln_t *l = line_at(&T, i);
			if (!l->open)
				continue;
			const int k = (int)strlen(t);
			if (l->n + k > LINE)
				break;
			memcpy(l->t + l->n, t, (size_t)k);
			l->n = (uint16_t)(l->n + k);
			l->open = open;
			measure(l);
			T.serial++;
			return;
		}
	}
	for (int i = T.n - 1; i >= 0 && i > T.n - 6; i--)
		line_at(&T, i)->open = false;
	// what was typed here has a mark before it, and what is said to everyone the station whose it is. A longer one than a line
	// has room for goes on in the next
	bool first = true;
	for (const char *p = t; *p || first; first = false) {
		char one[LINE + 1];
		const int k = kind == PKL_UI ? snprintf(one, sizeof(one), first ? "%s: " : "  ", peer) : kind == PKL_UITX && first ?
			      snprintf(one, sizeof(one), "> to %s: ", peer) : kind == PKL_TX ? snprintf(one, sizeof(one), "> ") : 0;
		int len = (int)strcspn(p, "\n");
		len = len < LINE - k ? len : LINE - k;
		memcpy(one + k, p, (size_t)len);
		add(&T, kind, one, k + len, open);
		p += len;
		if (*p == '\n')
			p++;
	}
}

static void io_frame(void *c, bool ours, const pk_frame_t *f, const uint8_t *raw, int n)
{
	(void)c;
	(void)raw;
	(void)n;
	_Static_assert(sizeof(on_air) >= PK_FRAME_MAX + 200, "a whole frame in words");
	const uint32_t s = local(app_time()) % 86400u;
	if (pk_is_ui(f) && pm_is(f->info, f->len))	// (a voice memo's, or mail's: in words)
		(void)pm_text(f, on_air, sizeof(on_air));
	else if (pk_is_ui(f) && ml_is(f->info, f->len))
		(void)ml_words(f, on_air, sizeof(on_air));
	else
		pk_monitor(f, on_air, sizeof(on_air));
	const int k = snprintf(shown, sizeof(shown), "%02u:%02u:%02u ", (unsigned)(s / 3600u), (unsigned)(s / 60u % 60u), (unsigned)(s % 60u));
	dm_from_air(shown + k, sizeof(shown) - (size_t)k, (const uint8_t *)on_air, (int)strlen(on_air));
	add(&M, ours ? PKL_TX : PKL_RX, shown, (int)strlen(shown), false);
}
static void io_heard(void *c, const pk_frame_t *f) { (void)c; dm_heard_frame(f); }
static void io_ui(void *c, const pk_frame_t *f) { (void)c; dm_heard_aprs(f); }
static int io_what(void *c, const pk_frame_t *f)	// a voice memo's frames, and a field station's mail: not something to read
{
	(void)c;
	return f->len < 5 ? PKW_NONE : !memcmp(f->info, "VMEM", 4) ? PKW_MEMO : !memcmp(f->info, "MAIL", 4) ? PKW_MAIL : PKW_NONE;
}
static void io_taken(void *c, int what, const pk_frame_t *f)
{
	(void)c;
	if (what == PKW_MEMO)
		dm_memo_frame(f);
	else if (what == PKW_MAIL)
		dm_mail_frame(f);
}

static int box_new(void)		// messages for whoever has the P4 that haven't been read
{
	int n = 0;
	for (int i = 0; i < box.n; i++)
		n += !box.m[i].read && pk_mine(&E, box.m[i].to) && !pk_mine(&E, box.m[i].from);
	return n;
}

static void io_moved(void *c)
{
	(void)c;
	static uint8_t was;
	const pk_link_t *l = &E.link[0];
	if (l->state == PK_UP && was != PK_UP && was != PK_CALLING) {	// somebody has connected to us
		news.called = true;
		ax25_addr_format(&l->remote, false, news.who);
	}
	was = l->state;
	static uint32_t last;
	static bool known;
	if (known && box.last != last && box.n) {
		const pb_msg_t *m = &box.m[box.n - 1];
		if (m->id == box.last && pk_mine(&E, m->to) && !pk_mine(&E, m->from)) {
			news.letter = true;
			snprintf(news.from, sizeof(news.from), "%s", m->from);
		}
	}
	last = box.last;
	known = true;
}

static void heard(const uint8_t *f, int n)
{
	app_lock();
	pk_receive(&E, f, n);
	app_unlock();
	kiss_heard(f, n);
}
static bool from_app(const uint8_t *f, int n)	// one of an app's, from the task that has them. (The radio sends only what is from its own callsign)
{
	if (!dm32_app_ready())
		return false;
	app_lock();
	const bool ok = dm32_pkt_send(f, n, DMK_APP);
	app_unlock();
	return ok;
}
static void gone(const uint8_t *f, int n, int whose, const char *why)
{
	if (whose == DMK_APP && !why) {
		pk_frame_t g;
		app_lock();
		if (pk_decode(f, n, &g))
			io_frame(NULL, true, &g, f, n);
		app_unlock();
		return;
	}
	if (whose == DMK_MEMO || whose == DMK_MAIL) {
		pk_frame_t g;
		app_lock();
		if (!why && pk_decode(f, n, &g))
			io_frame(NULL, true, &g, f, n);
		if (whose == DMK_MEMO)
			dm_memo_gone(f, n, why);
		else
			dm_mail_gone(f, n, why);
		app_unlock();
		return;
	}
	if (!why)
		return;
	app_lock();			// (the same reason not more than once a minute: a link tries again and again)
	if (strcmp(why, refused_why) || hw_ms() - refused_ms > 60000u) {
		char t[140];
		snprintf(refused_why, sizeof(refused_why), "%s", why);
		refused_ms = hw_ms();
		add(&T, PKL_SYS, t, snprintf(t, sizeof(t), "*** Not sent%s: %s", whose == DMK_APP ? " for an app" : "", why), false);
	}
	app_unlock();
}
static void over(const char *why)
{
	app_lock();
	pk_drop(&E, why);
	dm_memo_gone(NULL, 0, why);
	dm_mail_over(ML_FM, why);
	app_unlock();
}
static void tick(void)
{
	app_lock();
	pk_tick(&E);
	dm_memo_tick();
	dm_mail_tick();
	app_unlock();
}

static void take_setup(void)		// the settings to the engine
{
	pk_setup_t s = { .term_ssid = cfg.term_ssid, .box_ssid = cfg.box_ssid, .box_on = !cfg.box_off, .beacon_min = cfg.beacon_min };
	if (!ax25_addr_parse(cfg.to, strlen(cfg.to), &s.to))
		(void)ax25_addr_parse("CQ", 2, &s.to);
	if (!pk_path(cfg.via, s.via, &s.nvia))
		s.nvia = 0;
	dm_to_air(s.beacon, sizeof(s.beacon), cfg.beacon);
	app_lock();
	pk_set(&E, &s);
	app_unlock();
}

static void power(bool on)
{
	want = on;
	app_lock();
	pk_power(&E, on);
	app_unlock();
	dm_pkt_want();
}
void dm_pkt_want(void)			// packet mode is on for its owner, for an app on the Wi-Fi, for a voice memo that is going, or for mail
{
	app_lock();
	const bool memo = dm_memo_busy(), mail = dm_mail_wants(ML_FM);
	app_unlock();
	dm32_pkt_on(want || memo || mail || kiss_count() > 0);
}

// ---- What is kept: the mailbox; and the terminal as a text file, when that is asked for ------------------------------
#define BOX_FILE "dm32box"
static volatile bool save_due, text_due;
static volatile uint8_t text_state;	// 1 written, 2 it couldn't be
static char text_name[40];
static volatile uint32_t box_kept;	// what is in the file: the box as it was then
static uint32_t save_at;
static bool save_wait;

static bool write_text(void)
{
	int y, m, d;
	const uint32_t now = local(app_time());
	char path[128];
	const char *root = hw_sd_ok() ? hw_sd_root() : hw_flash_root();
	if (!root)
		return false;
	trk_ymd(now / 86400u, &y, &m, &d);
	snprintf(text_name, sizeof(text_name), "packet-%04d-%02d-%02d-%02u%02u.txt", y, m, d, (unsigned)(now % 86400u / 3600u), (unsigned)(now / 60u % 60u));
	snprintf(path, sizeof(path), "%s/inbox", root);
	mkdir(path, 0775);
	snprintf(path, sizeof(path), "%s/inbox/%s", root, text_name);
	FILE *f = fopen(path, "wb");
	if (!f)
		return false;
	bool ok = true;
	for (int i = 0; ok; i++) {
		static EXT_BSS ln_t l;
		app_lock();
		const bool more = i < T.n;
		if (more)
			l = *line_at(&T, i);
		app_unlock();
		if (!more)
			break;
		char when[24], t[2 * LINE + 2];
		io_when(NULL, when, sizeof(when), l.utc);
		size_t k = 0;
		for (int c = 0; c < l.n; c++) {	// (UTF-8, as a phone or a computer reads it)
			const uint8_t b = (uint8_t)l.t[c];
			static const uint16_t bar[10] = { 0x101, 0x113, 0x12B, 0x14D, 0x16B, 0x100, 0x112, 0x12A, 0x14C, 0x16A };
			const uint16_t u = b >= 0x80 && b < 0x8A ? bar[b - 0x80] : b;
			if (u >= 0x80) {
				t[k++] = (char)(0xC0 | u >> 6);
				t[k++] = (char)(0x80 | (u & 0x3F));
			} else {
				t[k++] = (char)u;
			}
		}
		t[k] = 0;
		ok = fprintf(f, "%s  %s\r\n", when, t) > 0;
	}
	ok = fclose(f) == 0 && ok;
	if (!ok)
		remove(path);
	return ok;
}

static bool work(void)			// (the files' task)
{
	if (save_due) {
		save_due = false;
		uint8_t *b = malloc(PB_FILE);
		app_lock();
		const int n = b ? pb_pack(&box, b, PB_FILE) : 0;
		const uint32_t s = box.serial;
		app_unlock();
		if (n && dm_keep_write(BOX_FILE, b, n))
			box_kept = s;
		free(b);
		return true;
	}
	if (text_due) {
		text_due = false;
		text_state = write_text() ? 1 : 2;
		ui_dirty_from_task();
		return true;
	}
	return false;
}

void dm_pkt_start(void)
{
	static const pk_io_t io = { .send = io_send, .ms = io_ms, .rnd = io_rnd, .utc = io_utc, .when = io_when, .line = io_line, .frame = io_frame,
				    .heard = io_heard, .what = io_what, .taken = io_taken, .ui = io_ui, .moved = io_moved };
	static const dm_pkt_io_t frames = { .got = heard, .gone = gone, .over = over, .tick = tick, .polled = dm_mail_polled };
	if (started)
		return;
	started = true;
	cfg_load();
	for (int old = 0; old < 2; old++) {
		int n = 0;
		uint8_t *b = dm_keep_read(BOX_FILE, old, PB_FILE, &n);
		const bool ok = b && pb_unpack(&box, b, n);
		free(b);
		if (ok)
			break;
	}
	box_kept = box_seen = box.serial;
	pk_init(&E, &io, &box);
	io_moved(NULL);
	take_setup();
	dm32_pkt_io(&frames);
	photo_also(work);
}

static void term_open(void);
static void to_term(void) { dm_show(term_open); }
static void to_boxes(void) { dm_show(dm_boxes_open); }

void dm_pkt_poll(void)
{
	static char call[12];
	const dm_view_t *v = dm_now();
	if (!started)
		return;
	if (v->state == DM_READY && v->pkt.known && strcmp(call, v->pkt.call)) {
		snprintf(call, sizeof(call), "%s", v->pkt.call);
		app_lock();
		pk_call(&E, call);
		dm_memo_call(call);
		app_unlock();
	}
	net_view_t w;
	net_view(&w);
	kiss_want(cfg.kiss && dm32_app_linked() && w.mode != NET_OFF && w.state == NS_ON, from_app);
	static int apps;
	if (kiss_count()) {
		net_use();
		web_hit();
	}
	if (kiss_count() != apps) {
		apps = kiss_count();
		dm_pkt_want();
		ui_dirty();
	}
	if (dm32_pkt_wanted() != want)		// (on for a memo alone: off again once that is over)
		dm_pkt_want();
	if (box.serial != box_seen) {		// written down a moment after it changes, however much it keeps changing
		box_seen = box.serial;
		if (!save_wait || (int32_t)(save_at - hw_ms()) > 1500)
			save_at = hw_ms() + 1500u;
		save_wait = true;
		ui_dirty();
	}
	if (save_wait && (int32_t)(hw_ms() - save_at) >= 0) {
		save_wait = box_kept != box_seen;
		save_at = hw_ms() + 60000u;	// (looked at again then: it may not have been possible)
		if (save_wait) {
			save_due = true;
			photo_poke();
		}
	}
	if (text_state) {
		if (text_state == 1)
			ui_toast("%s is in inbox/%s", text_name, hw_sd_ok() ? " on the card" : "");
		else
			ui_toast("It couldn't be written");
		text_state = 0;
	}
	app_lock();
	const bool called = news.called, came = news.letter;
	char who[PK_CALL], from[PK_CALL];
	memcpy(who, news.who, sizeof(who));
	memcpy(from, news.from, sizeof(from));
	news.called = news.letter = false;
	app_unlock();
	if (called && !ui_shown(&term)) {
		ui_banner(IC_TERMINAL, who, "Has connected to your terminal", to_term);
		if (P4.buzz)
			hw_buzz(120);
	}
	if (came && !ui_shown(&boxes)) {
		ui_banner(IC_MAIL, from, "Has left you a message in the mailbox", to_boxes);
		if (P4.buzz)
			hw_buzz(120);
	}
}

int dm_pkt_new(void)
{
	app_lock();
	const int n = box_new();
	app_unlock();
	return n;
}

// ---- The page all of it is under ----------------------------------------------------------------------------------
enum { K_ON = 1, K_TERM, K_HEARD, K_MON, K_BOX, K_SETUP };

static const char *link_text(char *b, size_t n)	// "Connected to ZL2BBS-1"
{
	app_lock();
	const pk_link_t *l = &E.link[0];
	char who[16];
	ax25_addr_format(&l->remote, false, who);
	snprintf(b, n, "%s%s", l->state == PK_UP ? "Connected to " : l->state == PK_CALLING ? "Calling " : l->state == PK_ENDING ? "Ending with " : "", l->state ? who : "");
	app_unlock();
	return b;
}

static void state_card(void)
{
	const dm_view_t *v = dm_now();
	const dm_pkt_t *p = &v->pkt;
	char b[160], f[24];
	dm_mhz_text(f, sizeof(f), p->rx_hz);
	if (!p->known) {
		dm_notice(IC_CLOCK, "Asking the radio", NULL, false);
	} else if (!p->built) {
		dm_notice(IC_WARN, "This radio's firmware has no packet radio", "Update Tropo on the DM-32UV.", true);
	} else if (p->kiss) {
		dm_notice(IC_WARN, "KISS on USB is on in the radio", "Turn it off in its Tools > APRS: it holds the cable for another program.", true);
	} else if (!want && kiss_count()) {
		dm_notice(IC_WIFI, "On for an app", "The radio is a modem for it: it gets every packet that is heard, and the radio sends its own. The terminal and the mailbox here are off.", false);
	} else if (!want) {
		dm_notice(IC_STATIONS, "Packet is off", "On, the radio is a 1200 baud modem on the FM channel it is on: it hands over every packet it hears, "
			  "and sends yours. Its own APRS goes on as before.", false);
	} else if (!p->on) {
		dm_notice(IC_CLOCK, "Turning it on", NULL, false);
	} else if (!p->hears) {
		dm_notice(IC_WARN, "The radio isn't on an FM channel", "Packets are on FM: pick a channel for them on the radio.", true);
	} else {
		char t[64];
		snprintf(t, sizeof(t), "%s  " T_DOT "  %s", f, p->sending ? "sending" : p->can_send ? "ready" : "only hearing");
		if (!p->call[0])
			snprintf(b, sizeof(b), "The radio has no callsign, so nothing can be sent: set it in its Tools > APRS.");
		else if (!p->can_send)
			snprintf(b, sizeof(b), "This channel can't send packets: that takes FM simplex in the amateur band, with transmit allowed.");
		else
			snprintf(b, sizeof(b), "As %s%s. %u packets heard, %u sent.", p->call, p->narrow ? ", 12.5 kHz wide" : "", (unsigned)p->heard,
				 (unsigned)p->sent);
		dm_notice(p->can_send && p->call[0] ? IC_STATIONS : IC_WARN, t, b, !p->can_send || !p->call[0]);
	}
}

static void main_draw(scr_t *s)
{
	(void)s;
	char b[64];
	int placed;
	ui_card();
	ui_row(K_ON, 0, &(row_t){ .icon = IC_POWER, .label = "Packet radio", .flags = (uint16_t)(R_SWITCH | (want ? R_ON : 0)) });
	ui_card_end();
	if (dm_trouble(false))
		state_card();
	ui_card();
	ui_row(K_TERM, 0, &(row_t){ .icon = IC_TERMINAL, .label = "Terminal", .sub = "To a BBS, or to everyone",
				    .value = link_text(b, sizeof(b)), .flags = R_NEXT });
	const int n = dm_heard_count(&placed);
	if (n)
		snprintf(b, sizeof(b), "%d", n);
	ui_row(K_HEARD, 0, &(row_t){ .icon = IC_STATIONS, .label = "Stations heard", .sub = "Who is on the channel, and APRS", .value = n ? b : "",
				     .flags = R_NEXT });
	app_lock();
	const int fresh = box_new(), all = box.n;
	app_unlock();
	snprintf(b, sizeof(b), fresh ? "%d new" : all ? "%d" : "", fresh ? fresh : all);
	ui_row(K_BOX, 0, &(row_t){ .icon = IC_MAIL, .label = "Mailbox", .sub = cfg.box_off ? "Off: nobody can connect to it" :
				   "Others can leave you messages", .value = b, .flags = (uint16_t)(R_NEXT | (fresh ? R_BADGE | R_STRONG : 0)) });
	ui_row(K_MON, 0, &(row_t){ .icon = IC_LIST, .label = "Monitor", .sub = "Each packet as it went by", .flags = R_NEXT });
	ui_row(K_SETUP, 0, &(row_t){ .icon = IC_SETTINGS, .label = "Setup", .flags = R_NEXT });
	ui_card_end();
	ui_note("It is off again when the P4 is switched on, and while the USB port is off. In other apps it goes on if the port is left on.");
}

static void main_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id) {
	case K_ON: power(!want); break;
	case K_TERM: term_open(); break;
	case K_HEARD: dm_heard_open(); break;
	case K_MON: ui_push(&mon); break;
	case K_BOX: dm_boxes_open(); break;
	case K_SETUP: ui_push(&setup); break;
	default: break;
	}
}
static void watching(scr_t *s) { (void)s; dm32_watch(DMW_PKT); }
static void main_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 500u) {
		t = hw_ms();
		ui_dirty();
	}
}

void dm_pkt_row(int id)
{
	char b[48] = "";
	const int n = dm_pkt_new();
	if (n)
		snprintf(b, sizeof(b), "%d new", n);
	else if (want)
		snprintf(b, sizeof(b), "On");
	ui_row(id, 0, &(row_t){ .icon = IC_TERMINAL, .label = "Packet radio", .value = b, .flags = (uint16_t)(R_NEXT | (n ? R_BADGE | R_STRONG : 0)) });
}
void dm_pkt_open(void) { ui_push(&main_); }

// ---- Lines on a page ----------------------------------------------------------------------------------------------
#define SHOWN 48			// lines on the screen at once, at the most
static void lines_draw(lines_t *g, const char *none)
{
	static EXT_BSS ln_t on[SHOWN];	// copied: the cable's task isn't kept waiting while they are drawn
	static int at[SHOWN];
	const int k = ui_wide() ? 1 : 0, cols = k ? COLS_SIDE : COLS_UP, x = UI_SIDE + (UI_W - cols * 12) / 2;
	int n = 0, y = ui_y();
	app_lock();
	const int all = g->n;
	for (int i = 0; i < all; i++) {
		const ln_t *l = line_at(g, i);
		const int h = l->rows[k] * f19m.line;
		if (n < SHOWN && ui_visible(y, h)) {
			on[n] = *l;
			at[n++] = y;
		}
		y += h;
	}
	app_unlock();
	if (!all) {
		ui_note(none);
		return;
	}
	for (int i = 0; i < n; i++) {
		const ln_t *l = &on[i];
		const uint16_t c = l->kind == PKL_SYS ? th.dim : l->kind == PKL_TX || l->kind == PKL_UITX ? th_night ? th.fg : th.acc : th.fg;
		for (int from = 0, r = 0, next; r == 0 || from < l->n; from = next, r++) {
			char b[COLS_SIDE + 2];
			const int e = row_end(l->t, l->n, from, cols, &next);
			memcpy(b, l->t + from, (size_t)(e - from));
			b[e - from] = 0;
			if (ui_visible(at[i] + r * f19m.line, f19m.line))
				d_text(&f19m, x, at[i] + r * f19m.line, b, c);
		}
	}
	ui_space(y - ui_y());
}

// It stays at its end while more comes, unless it has been moved up to read something
static void lines_tick(scr_t *s, const lines_t *g, uint32_t *seen, bool *end)
{
	int x, y, w, h;
	ui_body(&x, &y, &w, &h);
	const int room = h - s->foot_h;
	if (s->content)
		*end = s->content <= room || s->scroll >= (float)(s->content - room - 30);
	if (g->serial != *seen) {
		*seen = g->serial;
		if (*end) {
			s->scroll = 1e6f;
			s->content = 0;
		}
		ui_dirty();
	}
	main_tick(s);
}

// ---- The terminal -------------------------------------------------------------------------------------------------
enum { TM_WRITE = 1, TM_SIDE };
#define FOOT 96
#define TERM_TEXT 240			// letters typed at once, at the most
static bool term_end;
static uint32_t term_seen;

static int term_state(void)
{
	app_lock();
	const int st = E.link[0].state;
	app_unlock();
	return st;
}

static void term_draw(scr_t *s)
{
	(void)s;
	lines_draw(&T, want ? "Connect to a BBS, a node or another station, or write something to everyone who is listening on the channel. What others say to "
		   "everyone shows here too." : "Packet is off: turn it on, on the page before this one.");
}

static void term_foot(scr_t *s, int y)
{
	(void)s;
	const int st = term_state(), x = UI_SIDE, bw = 178, w = UI_W - bw - 12;
	char b[64];
	link_text(b, sizeof(b));
	d_round(x, y + 14, w, 68, 34, ui_down(TM_WRITE, 0) ? th.press : th.card);
	d_frame(x, y + 14, w, 68, 34, 2, th.line);
	d_text_fit(&f28, x + 28, y + 30, w - 50, st == PK_UP ? "Write" : st ? b : "Write to everyone", th.dim);
	ui_zone(TM_WRITE, 0, x, y, w, FOOT, 0);
	ui_button(TM_SIDE, 0, x + w + 12, y + 14, bw, 68, st == PK_UP ? IC_REPLY : IC_NONE, st == PK_UP ? "Enter" : st ? "Stop" : "Connect", st == PK_OFF ? B_MAIN : B_PLAIN,
		  st == PK_ENDING);
}

static void typed(const char *t, void *c)
{
	(void)c;
	char b[TERM_TEXT + 1];
	dm_to_air(b, sizeof(b), t);
	app_lock();
	const char *why = !want ? "Packet is off: turn it on first" : pk_say(&E, b);
	app_unlock();
	if (why)
		ui_toast("%s", why);
	term.scroll = 1e6f;
	term.content = 0;
}
static void write_one(const char *begun)
{
	char b[64], title[48];
	const int st = term_state();
	if (st == PK_CALLING || st == PK_ENDING) {
		ui_toast(st == PK_CALLING ? "Wait until it is connected" : "It is ending");
		return;
	}
	snprintf(title, sizeof(title), "To %s", st == PK_UP ? link_text(b, sizeof(b)) + strlen("Connected to ") : "everyone listening");
	ui_edit_text(title, NULL, begun, TERM_TEXT, ED_TEXT, "Send", typed, NULL);
}

static void call_to(const char *t, void *c)	// "ZL2BBS-1", or "ZL2BBS-1 via ZL2DIG"
{
	(void)c;
	char call[24], line_[48], *p = line_;
	int n = 0;
	for (; *t && n < (int)sizeof(line_) - 1; t++)
		if (!(*t == ' ' && (!n || line_[n - 1] == ' ')))
			line_[n++] = (char)(*t >= 'a' && *t <= 'z' ? *t - 32 : *t);
	while (n && line_[n - 1] == ' ')
		n--;
	line_[n] = 0;
	if (!n)
		return;
	const size_t k = strcspn(p, " ,");
	snprintf(call, sizeof(call), "%.*s", (int)k, p);
	app_lock();
	const char *why = !want ? "Packet is off: turn it on first" : dm_now()->state != DM_READY ? "There is no DM-32 on the cable" :
			  dm_now()->pkt.known && !dm_now()->pkt.can_send ? "The radio's channel can't send packets" : pk_connect(&E, call, p + k);
	app_unlock();
	if (why) {
		ui_toast("%s", why);
		return;
	}
	// kept for the next time, the last one first
	char *v = strstr(line_, " VIA ");
	if (v)
		memcpy(v, " via ", 5);
	int at = 0;
	while (at < RECENT - 1 && strcmp(cfg.recent[at], line_))
		at++;
	memmove(cfg.recent[1], cfg.recent[0], sizeof(cfg.recent[0]) * (size_t)at);
	snprintf(cfg.recent[0], sizeof(cfg.recent[0]), "%s", line_);
	cfg_save();
	term.scroll = 1e6f;
	term.content = 0;
}
static void type_call(void)
{
	ui_edit_text("Connect to", "ZL2BBS-1; or out of reach, ZL2BBS-1 via ZL2DIG", "", 47, ED_NAME, "Connect", call_to, NULL);
}
static void recent_done(int i, void *c)
{
	(void)c;
	if (i < RECENT && cfg.recent[i][0])
		call_to(cfg.recent[i], NULL);
	else
		type_call();
}
static void connect_ask(void)
{
	mitem_t it[RECENT + 1];
	int n = 0;
	while (n < RECENT && cfg.recent[n][0]) {
		it[n] = (mitem_t){ IC_CLOCK, cfg.recent[n], NULL, 0 };
		n++;
	}
	if (!n) {
		type_call();
		return;
	}
	it[n++] = (mitem_t){ IC_EDIT, "Another", NULL, MI_LINE };
	ui_menu("Connect to", NULL, it, n, recent_done, NULL);
}

static void hang_up(void)
{
	app_lock();
	pk_disconnect(&E);
	app_unlock();
}
static void wipe(void *c)
{
	(void)c;
	app_lock();
	T.n = 0;
	T.serial++;
	app_unlock();
}
static void term_menu_done(int i, void *c)
{
	(void)c;
	if (i == 0) {
		if (term_state())
			hang_up();
		else
			connect_ask();
	} else if (i == 1) {
		text_due = true;
		photo_poke();
	} else {
		ui_confirm("Clear the terminal?", "Clear it", true, wipe, NULL);
	}
}

static void term_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	const int st = term_state();
	if (id == TM_WRITE) {
		write_one("");
	} else if (id == TM_SIDE) {
		if (st == PK_UP)
			typed("", NULL);
		else if (st)
			hang_up();
		else
			connect_ask();
	} else if (id == UI_ACT0) {
		const mitem_t it[3] = { { IC_PLUG, st ? "Disconnect" : "Connect", NULL, st ? MI_WARN : 0 }, { IC_DOWNLOAD, "Save it as a text file", "In inbox/", T.n ? 0 : MI_OFF },
					{ IC_TRASH, "Clear it", NULL, T.n ? 0 : MI_OFF } };
		ui_menu("Terminal", NULL, it, 3, term_menu_done, NULL);
	}
}
static bool term_key(scr_t *s, const hw_key_t *k)	// typing begins a line, and Enter alone is an empty one: more, on most BBSs
{
	(void)s;
	const char *t = ui_types(k);
	if (t && k->key != ' ') {
		write_one(t);
		return true;
	}
	if (k->key == K_ENTER && k->down && !k->again && !ui_marked() && term_state() == PK_UP) {
		typed("", NULL);
		return true;
	}
	return false;
}
static void term_tick(scr_t *s) { lines_tick(s, &T, &term_seen, &term_end); }
static void term_show(scr_t *s)
{
	s->scroll = 1e6f;
	s->content = 0;
	term_end = true;
	dm32_watch(DMW_PKT);
}
static void term_open(void)
{
	if (ui_top() != &term)
		ui_push(&term);
}
void dm_term_call(const char *call)	// from a station's page
{
	char c[PK_CALL];
	snprintf(c, sizeof(c), "%s", call);
	term_open();
	call_to(c, NULL);
}

// ---- The monitor --------------------------------------------------------------------------------------------------
static bool mon_end;
static uint32_t mon_seen;
static void mon_draw(scr_t *s) { (void)s; lines_draw(&M, want ? "Nothing yet. Each packet that is heard or sent shows here." : "Packet is off."); }
static void mon_tick(scr_t *s) { lines_tick(s, &M, &mon_seen, &mon_end); }
static void mon_show(scr_t *s)
{
	s->scroll = 1e6f;
	s->content = 0;
	mon_end = true;
	dm32_watch(DMW_PKT);
}

// ---- The mailbox --------------------------------------------------------------------------------------------------
enum { B_ROW = 1, B_SWITCH, B_REPLY, B_DELETE };
static uint32_t open_id;
static char to_[PK_CALL], subject[PB_SUBJECT + 1];

static void when_text(char *b, int n, uint32_t utc)
{
	if (!utc)
		b[0] = 0;
	else
		fmt_when(b, n, local(utc));
}

static void boxes_draw(scr_t *s)
{
	(void)s;
	typedef struct { uint32_t id, utc; char from[PK_CALL], to[PK_CALL], subject[PB_SUBJECT + 1]; bool ours, fresh; } head_t;
	static EXT_BSS head_t h[PB_MAX];
	static int n;
	if (ui_piece() != 1) {
		app_lock();
		n = box.n;
		for (int i = 0; i < n; i++) {
			const pb_msg_t *m = &box.m[n - 1 - i];
			h[i].id = m->id;
			h[i].utc = m->utc;
			memcpy(h[i].from, m->from, sizeof(h[i].from));
			memcpy(h[i].to, m->to, sizeof(h[i].to));
			memcpy(h[i].subject, m->subject, sizeof(h[i].subject));
			h[i].ours = pk_mine(&E, m->to) && !pk_mine(&E, m->from);
			h[i].fresh = h[i].ours && !m->read;
		}
		app_unlock();
	}
	char me[24] = "", note[200];
	const char *call = dm_now()->pkt.call;
	if (call[0])
		snprintf(me, sizeof(me), cfg.box_ssid ? "%.*s-%u" : "%.*s", (int)strcspn(call, "-"), call, cfg.box_ssid);
	ui_card();
	ui_row(B_SWITCH, 0, &(row_t){ .icon = IC_MAIL, .label = "Others can connect to it", .flags = (uint16_t)(R_SWITCH | (cfg.box_off ? 0 : R_ON)) });
	ui_card_end();
	if (cfg.box_off)
		snprintf(note, sizeof(note), "Off: a station that calls it is told so.");
	else
		snprintf(note, sizeof(note), "With packet on, any station can connect to %s, see what is for it, read it, and leave a message for you or for somebody else.",
			 me[0] ? me : "your callsign");
	ui_note(note);
	if (!n) {
		ui_space(10);
		ui_para("No messages.");
		return;
	}
	ui_card();
	for (int i = 0; i < n; i++) {
		char t[24], a[48];
		when_text(t, sizeof(t), h[i].utc);
		const char *brief = !strncmp(t, "Today ", 6) ? t + 6 : t;
		if (h[i].ours)
			snprintf(a, sizeof(a), "%s", h[i].from);
		else
			snprintf(a, sizeof(a), "%s to %s", h[i].from, h[i].to);
		ui_row(B_ROW, (int)h[i].id, &(row_t){ .icon = h[i].fresh ? IC_BELL : IC_MESSAGE, .label = a, .sub = h[i].subject[0] ? h[i].subject : "No subject",
						      .value = brief, .flags = (uint16_t)(R_NEXT | (h[i].fresh ? R_STRONG : 0)) });
	}
	ui_card_end();
}

static void body_done(const char *t, void *c)
{
	(void)c;
	char from[24];
	if (!t[0])
		return;
	app_lock();
	ax25_addr_t a = { .ssid = cfg.term_ssid };
	memcpy(a.call, E.me.call, sizeof(a.call));
	ax25_addr_format(&a, false, from);
	const uint32_t id = pb_add(&box, app_time(), E.known ? from : "P4", to_, subject, t, (int)strlen(t));
	if (id)
		pb_get(&box, id)->read = pk_mine(&E, to_);
	app_unlock();
	ui_toast(id ? "It waits in the mailbox for %s to connect" : "The mailbox is full: delete some first", to_);
}
static void subject_done(const char *t, void *c)
{
	(void)c;
	char title[32];
	snprintf(subject, sizeof(subject), "%s", t);
	snprintf(title, sizeof(title), "To %s", to_);
	ui_edit_text(title, "The message", "", 900, ED_TEXT, "Leave it", body_done, NULL);
}
static void to_done(const char *t, void *c)
{
	(void)c;
	ax25_addr_t a;
	char b[16];
	if (!t[0])
		return;
	if (!ax25_addr_parse(t, strlen(t), &a)) {
		ui_toast("That isn't a callsign");
		return;
	}
	ax25_addr_format(&a, false, b);
	snprintf(to_, sizeof(to_), "%.9s", b);
	ui_edit_text("Subject", NULL, subject, PB_SUBJECT, ED_TEXT, "Next", subject_done, NULL);
}

static void boxes_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == B_SWITCH) {
		cfg.box_off = !cfg.box_off;
		cfg_save();
		take_setup();
	} else if (id == B_ROW) {
		open_id = (uint32_t)arg;
		ui_push(&letter);
	} else if (id == UI_ACT0) {
		subject[0] = 0;
		ui_edit_text("Leave a message for", "Their callsign, like ZL1ABC", "", 9, ED_CALL, "Next", to_done, NULL);
	}
}
void dm_boxes_open(void)
{
	if (ui_top() != &boxes)
		ui_push(&boxes);
}

static void letter_draw(scr_t *s)
{
	(void)s;
	static EXT_BSS char body[PB_BODY + 1];
	pb_msg_t m;
	char b[64], t[24];
	app_lock();
	pb_msg_t *in = pb_get(&box, open_id);
	const bool there = in != NULL;
	if (there) {
		if (!in->read && pk_mine(&E, in->to)) {
			in->read = true;
			box.serial++;
		}
		m = *in;
		dm_from_air(body, sizeof(body), (const uint8_t *)in->body, in->n);
	}
	app_unlock();
	if (!there) {
		ui_para("It has been deleted.");
		return;
	}
	ui_card();
	ui_row(0, 0, &(row_t){ .icon = IC_STATIONS, .label = "From", .value = m.from, .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_SEND, .label = "To", .value = m.to, .flags = R_STILL });
	when_text(t, sizeof(t), m.utc);
	ui_row(0, 0, &(row_t){ .icon = IC_CLOCK, .label = "Left", .value = t[0] ? t : "Time not known", .flags = R_STILL });
	ui_card_end();
	dm_from_air(b, sizeof(b), (const uint8_t *)m.subject, (int)strlen(m.subject));
	if (b[0])
		ui_head(b);
	ui_para(body[0] ? body : "Nothing in it.");
	ui_space(6);
	static const char *const w[2] = { "Answer", "Delete" };
	static const uint8_t ic[2] = { IC_REPLY, IC_TRASH };
	ui_buttons(B_REPLY, w, ic, 2, 0);
}
static void letter_gone(void *c)
{
	(void)c;
	app_lock();
	pb_delete(&box, open_id);
	app_unlock();
	ui_pop();
}
static void letter_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == B_REPLY) {
		char to[PK_CALL] = "";
		app_lock();
		const pb_msg_t *m = pb_get(&box, open_id);
		if (m) {
			memcpy(to, pk_mine(&E, m->from) ? m->to : m->from, sizeof(to));
			snprintf(subject, sizeof(subject), "%s%.50s", !strncmp(m->subject, "Re: ", 4) ? "" : "Re: ", m->subject);
		}
		app_unlock();
		if (to[0])
			to_done(to, NULL);
	} else if (id == B_DELETE) {
		ui_confirm("Delete this message from the mailbox?", "Delete it", true, letter_gone, NULL);
	}
}

// ---- Setup --------------------------------------------------------------------------------------------------------
enum { U_TERM = 1, U_BOX, U_TO, U_VIA, U_BEACON, U_EVERY, U_KISS };
static const uint16_t EVERY[] = { 0, 10, 20, 30, 60 };

static void setup_draw(scr_t *s)
{
	(void)s;
	char a[24], b[24], c[24];
	const char *call = dm_now()->pkt.call[0] ? dm_now()->pkt.call : "ZL1ABC";
	const int k = (int)strcspn(call, "-");
	snprintf(a, sizeof(a), cfg.term_ssid ? "%.*s-%u" : "%.*s", k, call, cfg.term_ssid);
	snprintf(b, sizeof(b), cfg.box_ssid ? "%.*s-%u" : "%.*s", k, call, cfg.box_ssid);
	ui_head("As whom");
	ui_card();
	ui_row(U_TERM, 0, &(row_t){ .icon = IC_TERMINAL, .label = "The terminal", .value = a, .sub = "You connect as this", .flags = R_NEXT });
	ui_row(U_BOX, 0, &(row_t){ .icon = IC_MAIL, .label = "The mailbox", .value = b, .flags = R_NEXT });
	ui_card_end();
	ui_note("The callsign is the radio's own, from its Tools > APRS. The numbers after it tell its stations apart.");
	ui_head("To everyone listening");
	ui_card();
	ui_row(U_TO, 0, &(row_t){ .icon = IC_SEND, .label = "Goes to", .value = cfg.to, .flags = R_NEXT });
	ui_row(U_VIA, 0, &(row_t){ .icon = IC_ROUTE, .label = "Through digipeaters", .value = cfg.via[0] ? cfg.via : "None", .flags = R_NEXT });
	ui_card_end();
	ui_head("Identification beacon");
	ui_card();
	if (cfg.beacon_min)
		snprintf(c, sizeof(c), "Every %u min", cfg.beacon_min);
	ui_row(U_EVERY, 0, &(row_t){ .icon = IC_CLOCK, .label = "Sent", .value = cfg.beacon_min ? c : "Off", .flags = R_NEXT });
	ui_row(U_BEACON, 0, &(row_t){ .icon = IC_EDIT, .label = "What it says", .sub = cfg.beacon[0] ? cfg.beacon : "Nothing yet", .flags = R_NEXT });
	ui_card_end();
	ui_note("While packet is on. For a station that others are to find, like a mailbox: most have no need of one.");
	ui_head("Apps on the Wi-Fi");
	ui_card();
	ui_row(U_KISS, 0, &(row_t){ .icon = IC_WIFI, .label = "Let apps use the radio", .sub = "KISS over TCP", .flags = (uint16_t)(R_SWITCH | (cfg.kiss ? R_ON : 0)) });
	if (cfg.kiss) {
		net_view_t w;
		char at[40];
		net_view(&w);
		snprintf(at, sizeof(at), "%s, port %u", w.mode == NET_HOTSPOT || !w.ip[0] ? "192.168.4.1" : w.ip, kiss_port);	// (its hotspot is always at that one)
		snprintf(c, sizeof(c), "%d now", kiss_count());
		ui_row(0, 0, &(row_t){ .icon = IC_PHONE, .label = "They connect to", .sub = kiss_up() ? at : w.mode == NET_OFF ? "The P4's Wi-Fi is off" : "Its Wi-Fi isn't up yet",
				       .value = kiss_up() ? c : NULL, .flags = R_STILL });
	}
	ui_card_end();
	ui_note("For APRSdroid, PinPoint, YAAC, Xastir and others on a phone or a laptop, on the P4's hotspot or on the same Wi-Fi. Packet stays on while one is connected. "
		"The radio sends only what is from its own callsign. Anyone on that Wi-Fi can use it while this is on.");
}

static int which;
static void number_done(int i, void *c)
{
	(void)c;
	uint8_t *const p = which == U_TERM ? &cfg.term_ssid : &cfg.box_ssid;
	const uint8_t other = which == U_TERM ? cfg.box_ssid : cfg.term_ssid;
	if (i == other) {
		ui_toast(which == U_TERM ? "The mailbox has that number" : "The terminal has that number");
		return;
	}
	*p = (uint8_t)i;
	cfg_save();
	take_setup();
}
static void every_done(int i, void *c)
{
	(void)c;
	cfg.beacon_min = EVERY[i];
	cfg_save();
	take_setup();
	if (cfg.beacon_min && !cfg.beacon[0])
		ui_toast("It needs something to say too");
}
static void text_done(const char *t, void *c)
{
	(void)c;
	ax25_addr_t a, d[AX25_MAX_DIGIS];
	uint8_t n;
	char b[16];
	if (which == U_TO) {
		if (!t[0]) {
			snprintf(cfg.to, sizeof(cfg.to), "CQ");
		} else if (ax25_addr_parse(t, strlen(t), &a)) {
			ax25_addr_format(&a, false, b);
			snprintf(cfg.to, sizeof(cfg.to), "%.9s", b);
		} else {
			ui_toast("That isn't one a packet can go to");
			return;
		}
	} else if (which == U_VIA) {
		pk_frame_t f = { 0 };
		if (!pk_path(t, d, &n)) {
			ui_toast("Those aren't callsigns, or are more than eight");
			return;
		}
		memcpy(f.digi, d, sizeof(d[0]) * n);
		f.ndigi = n;
		pk_via(&f, cfg.via, sizeof(cfg.via));
	} else {
		snprintf(cfg.beacon, sizeof(cfg.beacon), "%s", t);
	}
	cfg_save();
	take_setup();
}
static void setup_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	which = id;
	if (id == U_KISS) {
		cfg.kiss = !cfg.kiss;
		cfg_save();
		ui_dirty();
	} else if (id == U_TERM || id == U_BOX) {
		static char name[16][24];
		mitem_t it[16];
		const char *call = dm_now()->pkt.call[0] ? dm_now()->pkt.call : "ZL1ABC";
		for (int i = 0; i < 16; i++) {
			snprintf(name[i], sizeof(name[i]), i ? "%.*s-%d" : "%.*s", (int)strcspn(call, "-"), call, i);
			it[i] = (mitem_t){ IC_STATIONS, name[i], i == 0 ? "Without a number" : i == 7 ? "A handheld, by custom" : i == 9 ? "A car, by custom" : NULL,
					   i == (id == U_TERM ? cfg.term_ssid : cfg.box_ssid) ? MI_ON : 0 };
		}
		ui_menu(id == U_TERM ? "The terminal's callsign" : "The mailbox's callsign", NULL, it, 16, number_done, NULL);
	} else if (id == U_EVERY) {
		static const char *const name[] = { "Off", "Every 10 minutes", "Every 20 minutes", "Every 30 minutes", "Every hour" };
		mitem_t it[5];
		for (int i = 0; i < 5; i++)
			it[i] = (mitem_t){ i ? IC_CLOCK : IC_CLOSE, name[i], NULL, cfg.beacon_min == EVERY[i] ? MI_ON : 0 };
		ui_menu("The beacon", NULL, it, 5, every_done, NULL);
	} else if (id == U_TO) {
		ui_edit_text("Goes to", "CQ, unless a net uses another", cfg.to, 9, ED_CALL, "OK", text_done, NULL);
	} else if (id == U_VIA) {
		char via[sizeof(cfg.via)];
		snprintf(via, sizeof(via), "%s", cfg.via);
		for (char *p = via; *p; p++)
			*p = *p == ',' ? ' ' : *p;
		ui_edit_text("Through digipeaters", "Callsigns with a space between them, the nearest first; nothing for none", via, 60, ED_NAME, "OK", text_done, NULL);
	} else if (id == U_BEACON) {
		ui_edit_text("What the beacon says", "Your callsign goes with it by itself", cfg.beacon, PK_TEXT, ED_TEXT, "OK", text_done, NULL);
	}
}

static scr_t main_ = { .title = "Packet radio", .draw = main_draw, .tap = main_tap, .tick = main_tick, .show = watching };
static scr_t term = { .title = "Terminal", .draw = term_draw, .tap = term_tap, .tick = term_tick, .show = term_show, .key = term_key, .act = { IC_MORE },
		      .flags = SCR_WIDE, .foot_h = FOOT, .foot = term_foot };
static scr_t mon = { .title = "Monitor", .draw = mon_draw, .tick = mon_tick, .show = mon_show, .flags = SCR_WIDE };
static scr_t boxes = { .title = "Mailbox", .draw = boxes_draw, .tap = boxes_tap, .tick = main_tick, .show = watching, .act = { IC_EDIT } };
static scr_t letter = { .title = "Message", .draw = letter_draw, .tap = letter_tap, .tick = main_tick, .show = watching };
static scr_t setup = { .title = "Packet setup", .draw = setup_draw, .tap = setup_tap, .tick = main_tick, .show = watching };
