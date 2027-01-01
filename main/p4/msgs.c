// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The Messages tab: who there are messages with, and the messages with one of them. And a banner when one comes
#include "p4app.h"
#include "../chat.h"
#include "../companion.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- The list -----------------------------------------------------------------------------------------------------
#define PEERS 60
static struct { char call[TL_CALL_LEN], text[MSG_TEXT + 1], from[TL_CALL_LEN]; uint32_t time, ms; int unread; bool out; } peers[PEERS];
static int npeers;

static void list_peers(void)
{
	npeers = 0;
	app_lock();
	for (int i = 0; i < msg_count(); i++) {		// the newest first
		const msg_t *m = msg_at(i);
		const char *who = m->flags & MSG_ALL ? MSG_EVERYONE : m->peer;	// (those to everyone are a conversation of their own)
		int k = 0;
		while (k < npeers && !tl_call_equal(peers[k].call, who))
			k++;
		if (k == npeers) {
			if (npeers >= PEERS)
				continue;
			npeers++;
			snprintf(peers[k].call, sizeof(peers[k].call), "%s", who);
			snprintf(peers[k].from, sizeof(peers[k].from), "%s", m->flags & MSG_ALL ? m->peer : "");
			snprintf(peers[k].text, sizeof(peers[k].text), "%s", m->text);
			peers[k].time = m->time;
			peers[k].ms = m->ms;
			peers[k].unread = 0;
			peers[k].out = !(m->flags & MSG_IN);
		}
		peers[k].unread += (m->flags & MSG_IN) && !(m->flags & MSG_READ);
	}
	app_unlock();
}

static void fmt_msg_time(char *b, int n, uint32_t t)	// "14:05", or how many days ago
{
	uint32_t now = app_time();
	b[0] = 0;
	if (!t)
		return;
	if (now > t && now - t >= 20u * 3600u)
		snprintf(b, (size_t)n, "%lud ago", (unsigned long)((now - t + 43200u) / 86400u));
	else
		app_fmt_time(t, b, n);
}

enum { ML_ROW = 1, ML_NEW, ML_CHAT, ML_ALL };

static void ml_draw(scr_t *s)
{
	(void)s;
	list_peers();
	char line[180], count[24];		// Tropo Chat's board first: it is there whether the radio is on or not
	int unread;
	chat_line(line, sizeof(line), &unread);
	snprintf(count, sizeof(count), "%d new", unread);
	ui_card();
	ui_row(ML_CHAT, 0, &(row_t){ .icon = IC_WIFI, .label = "Tropo Chat", .sub = line, .value = unread ? count : NULL,
				     .flags = (uint16_t)(unread ? R_BADGE | R_STRONG : R_NEXT) });
	ui_row(ML_ALL, 0, &(row_t){ .icon = IC_SEND, .label = "Send to everyone", .sub = "Every Tropo radio in range", .flags = R_NEXT });
	ui_card_end();
	ui_space(14);
	if (!npeers) {
		ui_space(30);
		ui_para("No messages yet. They go to any station on the channel: another Tropo radio, or a DM-32UV running Tropo.");
		static const char *const one[1] = { "Write one" };
		static const uint8_t ic[1] = { IC_EDIT };
		ui_buttons(ML_NEW, one, ic, 1, 0);
		return;
	}
	ui_card();
	for (int i = 0; i < npeers; i++) {
		char t[24], sub[MSG_TEXT + TL_CALL_LEN + 8];
		const bool all = msg_to_all(peers[i].call);
		if (peers[i].unread)
			snprintf(t, sizeof(t), "%d new", peers[i].unread);
		else
			fmt_msg_time(t, sizeof(t), peers[i].time);
		photo_id_t id;
		snprintf(sub, sizeof(sub), "%s%s%s", peers[i].out ? "You: " : all ? peers[i].from : "", !peers[i].out && all ? ": " : "",
			 photo_of_line(peers[i].text, &id) ? "A photo" : peers[i].text);
		ui_row(ML_ROW, i, &(row_t){ .icon = IC_MESSAGE, .label = all ? "Everyone" : peers[i].call, .sub = sub, .value = t,
					    .flags = (uint16_t)(peers[i].unread ? R_BADGE | R_STRONG : 0) });
	}
	ui_card_end();
}

static void ml_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == ML_ROW && arg < npeers)
		scr_thread_open(peers[arg].call);
	else if (id == ML_CHAT)
		scr_chat_open();
	else if (id == ML_ALL)
		scr_compose(MSG_EVERYONE);
	else if (id == ML_NEW || id == UI_ACT0)
		scr_choose_station("Who is it to?", NULL, scr_compose);
}

static void slow_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 1000u) {
		t = hw_ms();
		ui_dirty();
	}
}

scr_t scr_msgs = { .title = "Messages", .draw = ml_draw, .tap = ml_tap, .tick = slow_tick, .act = { IC_EDIT } };
void scr_messages_open(void) { ui_go(&scr_msgs); }

// ---- The messages with one station --------------------------------------------------------------------------------
static scr_t thread;
static char peer[TL_CALL_LEN];
static uint32_t newest_ms;
static int newest_n;
enum { TH_WRITE = 1, TH_VOICE, TH_QUICK, TH_BUBBLE, TH_PHOTO, TH_PIC };
#define FOOT 96

static bool to_all(void) { return msg_to_all(peer); }

static void sent(const char *t, void *c)
{
	(void)c;
	if (!t[0])
		return;
	if (!msg_send(peer, t))
		ui_toast("Set your callsign first, under Radio");
	else if (!p4_radio_on() || !R.present)
		ui_toast("%s. The message waits for it", p4_radio_off());
	thread.scroll = 1e6f;
	thread.content = 0;
}

static void write_one(const char *begun)
{
	char title[32];
	snprintf(title, sizeof(title), "To %s", to_all() ? "everyone" : peer);
	ui_edit_text(title, NULL, begun, MSG_TEXT, ED_TEXT, to_all() ? "To all" : "Send", sent, NULL);
}
static bool th_key(scr_t *s, const hw_key_t *k)	// typing begins an answer; the key with the microphone is for one that is said
{
	(void)s;
	const char *t = ui_types(k);
	if (t)
		write_one(t);
	else if (k->key == KB_REC && k->down && !to_all())	// (a memo is a file, and a file goes to one station)
		scr_voice_to(peer);
	return t || k->key == KB_REC;
}

// Those on the screen that didn't arrive, as they were drawn: the list moves when a message comes
#define AGAIN 16
static char undelivered[AGAIN][MSG_TEXT + 1];
static int nundelivered;

// The photos on the screen, as they were drawn
#define PICS 12
static photo_id_t shown[PICS];
static int nshown;
typedef struct { int x, y, w, h; } room_t;
static void put_photo(void *ctx, const uint16_t *px, int w, int h)
{
	room_t *r = ctx;
	d_image(r->x + (r->w - w) / 2, r->y + (r->h - h) / 2, w, h, px, w);
	if (th_night)
		d_redden(r->x + (r->w - w) / 2, r->y + (r->h - h) / 2, w, h, RED_PHOTO);
}

// How a message of ours stands
static void state_text(const msg_t *m, char *b, size_t n)
{
	if (m->flags & MSG_ALL) {		// three times on the air, and nobody answers
		snprintf(b, n, "%s", !m->next_ms ? "sent to everyone" : p4_radio_on() ? "sending" : "waits for the radio");
		return;
	}
	int job = msg_job(m), pct;
	bool going, bad;
	if (job && fmt_send(b, n, job, m->peer, &pct, &going, &bad)) {
		if (going)		// (whom it goes to is at the top of the page)
			snprintf(b, n, pct ? "going, %d%%" : "waiting to go", pct);
		return;
	}
	snprintf(b, n, "%s", m->flags & MSG_ACKED ? "delivered" : m->flags & (MSG_FAILED | MSG_REJ) ? "not delivered" :
		 m->flags & MSG_SENT ? "sent, no answer yet" : p4_radio_on() ? "sending" : "waits for the radio");
}

// One that tells of a photo is the photo. A tap opens it
static bool photo_bubble(const msg_t *m)
{
	photo_id_t id;
	if (!photo_of_line(m->text, &id))
		return false;
	bool in = m->flags & MSG_IN, bad = !in && (m->flags & (MSG_FAILED | MSG_REJ));
	int w = 336, h = 189, bw = w + 24, bh = h + f24.line + 30, x = in ? UI_SIDE : UI_SIDE + UI_W - bw, y = ui_y();
	if (ui_visible(y, bh)) {
		char t[24], st[80], how[56];
		bool can = nshown < PICS, down = can && ui_down(TH_PIC, nshown);
		uint16_t bg = down ? th.press : in ? th.card : bad ? d_mix(th.card, th.warn, 5) : th.acc;
		d_round(x, y, bw, bh, 22, bg);
		room_t r = { x + 12, y + 12, w, h };
		int got = photo_thumb(&id, w, h, true, put_photo, &r);
		if (got != PIC_HERE) {
			d_fill(r.x, r.y, w, h, th.panel);
			d_icon(IC_PHOTO, 64, r.x + w / 2 - 32, r.y + h / 2 - 48, th.dim);
			if (got == PIC_NONE)
				d_text_c(&f24, r.x + w / 2, r.y + h / 2 + 22, "Not on the card any more", th.dim);
		}
		ui_corners(r.x, r.y, w, h, 14, bg);
		fmt_msg_time(t, sizeof(t), m->time);
		how[0] = 0;
		if (!in)
			state_text(m, how, sizeof(how));
		snprintf(st, sizeof(st), "%s%s%s", t, in || !t[0] ? "" : "  " T_DOT "  ", how);
		d_text_fit(&f24, x + 20, y + 16 + h, bw - 36, in && !t[0] ? "Photo" : st, bad ? th.warn : in ? th.dim :
			   d_mix(th.acc, th.accfg, 25));
		if (can) {
			shown[nshown] = id;
			ui_zone(TH_PIC, nshown++, x, y, bw, bh, 0);
		}
	}
	ui_space(bh + 10);
	return true;
}

static void bubble(const msg_t *m)
{
	if (photo_bubble(m))
		return;
	bool in = m->flags & MSG_IN, bad = !in && (m->flags & (MSG_FAILED | MSG_REJ));
	int max = 380, tw = d_textw(&f28, m->text), w = tw < max ? tw : max;
	int th_ = d_wrap(&f28, 0, 0, w, m->text, 0, 0, false, false);
	char t[24], how[56] = "", st[90];
	fmt_msg_time(t, sizeof(t), m->time);
	if (!in)
		state_text(m, how, sizeof(how));
	else if (m->flags & MSG_ALL)
		snprintf(how, sizeof(how), "%s", m->peer);	// (who of them all it is from)
	snprintf(st, sizeof(st), "%s%s%s", t, !how[0] || !t[0] ? "" : "  " T_DOT "  ", how);
	int sw = d_textw(&f24, st), bw = (w > sw ? w : sw) + 40, h = th_ + f24.line + 26;
	int x = in ? UI_SIDE : UI_SIDE + UI_W - bw, y = ui_y();
	if (ui_visible(y, h)) {
		uint16_t bg = in ? th.card : bad ? d_mix(th.card, th.warn, 5) : th.acc, fg = in || bad ? th.fg : th.accfg;
		bool can = bad && nundelivered < AGAIN;
		if (can && ui_down(TH_BUBBLE, nundelivered))
			bg = th.press;
		d_round(x, y, bw, h, 22, bg);
		d_wrap(&f28, x + 20, y + 10, w, m->text, fg, 0, false, true);
		d_text(&f24, x + 20, y + 14 + th_, st, bad ? th.warn : in ? th.dim : d_mix(th.acc, th.accfg, 25));
		if (can) {
			snprintf(undelivered[nundelivered], sizeof(undelivered[0]), "%s", m->text);
			ui_zone(TH_BUBBLE, nundelivered++, x, y, bw, h, 0);
		}
	}
	ui_space(h + 10);
}

static void th_draw(scr_t *s)
{
	(void)s;
	static int16_t ours[MSG_MAX];
	int n = 0;
	if (ui_piece() != 1)
		nundelivered = nshown = 0;
	app_lock();
	for (int i = msg_count() - 1; i >= 0; i--)
		if (msg_in_thread(msg_at(i), peer))
			ours[n++] = (int16_t)i;
	app_unlock();
	for (int k = 0; k < n; k++) {	// a copy of each: the radio's task isn't kept waiting while they are drawn
		msg_t m;
		app_lock();
		bool there = ours[k] < msg_count() && msg_in_thread(msg_at(ours[k]), peer);
		if (there)
			m = *msg_at(ours[k]);
		app_unlock();
		if (there)
			bubble(&m);
	}
	if (!n) {
		ui_space(30);
		ui_para(to_all() ? "Every Tropo radio in range gets what you write here, and shows who it is from. None of them answers it, so it is sent three times." :
			"Nothing said yet.");
	}
}

static void th_foot(scr_t *s, int y)
{
	(void)s;
	const int others = to_all() ? 1 : 3;	// (a photo and a memo go to one station)
	int x = UI_SIDE, w = UI_W - others * 82;
	d_round(x, y + 14, w, 68, 34, ui_down(TH_WRITE, 0) ? th.press : th.card);
	d_frame(x, y + 14, w, 68, 34, 2, th.line);
	d_text(&f28, x + 28, y + 30, to_all() ? "Write to everyone" : "Write", th.dim);
	ui_zone(TH_WRITE, 0, x, y, w, FOOT, 0);
	static const uint8_t ic[3] = { IC_BOLT, IC_CAMERA, IC_MIC };
	static const int ids[3] = { TH_QUICK, TH_PHOTO, TH_VOICE };
	for (int i = 0; i < others; i++) {
		int bx = x + w + 12 + i * 82;
		d_disc((float)bx + 36, (float)y + 48, 34, ui_down(ids[i], 0) ? th.press : th.card);
		d_icon(ic[i], 48, bx + 12, y + 24, th_night ? th.fg : th.acc);
		ui_zone(ids[i], 0, bx - 4, y, 82, FOOT, 0);
	}
}

// Something to say with one tap: what gets said most out there
static const char *const quick[] = { "OK", "On my way", "I'm there", "Running late, all OK", "Where are you?",
				    "Call me when you can" };
#define QUICK ((int)(sizeof(quick) / sizeof(quick[0])))
static void quick_done(int i, void *c)
{
	(void)c;
	if (i > 0) {
		sent(quick[i - 1], NULL);
		return;
	}
	nav_view_t v;
	char g[48], t[MSG_TEXT + 1];
	if (!here(&v)) {
		ui_toast("Needs a GPS fix");
		return;
	}
	fmt_grid(g, sizeof(g), v.pos.lat, v.pos.lon);
	snprintf(t, sizeof(t), "I'm at %s", g);
	sent(t, NULL);
}

static char again[MSG_TEXT + 1];
static void send_again(void *c) { (void)c; sent(again, NULL); }

static void th_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case TH_WRITE: write_one(""); break;
	case TH_VOICE: scr_voice_to(peer); break;
	case TH_PHOTO: scr_photo_for(peer); break;
	case TH_PIC:
		if (arg < nshown)
			scr_photo_open(&shown[arg]);
		break;
	case UI_ACT0:
		if (!to_all())
			scr_station_open(peer);
		break;
	case TH_QUICK: {
		mitem_t it[QUICK + 1];
		it[0] = (mitem_t){ IC_LOCATE, "Where I am", "The grid reference, from the GPS", 0 };
		for (int i = 0; i < QUICK; i++)
			it[i + 1] = (mitem_t){ IC_SEND, quick[i], NULL, 0 };
		char b[40];
		snprintf(b, sizeof(b), "Send to %s", to_all() ? "everyone" : peer);
		ui_menu(b, NULL, it, QUICK + 1, quick_done, NULL);
		break;
	}
	case TH_BUBBLE: {
		if (arg >= nundelivered)
			break;
		snprintf(again, sizeof(again), "%s", undelivered[arg]);
		char ask[MSG_TEXT + 64];
		snprintf(ask, sizeof(ask), "%s\n\nNo answer came to this one. Send it again?", again);
		ui_confirm(ask, "Send", false, send_again, NULL);
		break;
	}
	default: break;
	}
}

static void th_tick(scr_t *s)
{
	uint32_t ms = 0;
	int n = 0;
	app_lock();
	for (int i = 0; i < msg_count(); i++)
		if (msg_in_thread(msg_at(i), peer)) {
			if (!n)
				ms = msg_at(i)->ms;
			n++;
		}
	app_unlock();
	static uint32_t photos;
	if (photo_serial() != photos) {			// a photo's small copy is here
		photos = photo_serial();
		ui_dirty();
	}
	if (n != newest_n || ms != newest_ms) {		// another one: down to it, and it is read
		photo_look();
		newest_n = n;
		newest_ms = ms;
		s->scroll = 1e6f;
		s->content = 0;
		msg_mark_read(peer);
		ui_dirty();
	}
	slow_tick(s);
}

static void th_show(scr_t *s)
{
	(void)s;
	newest_n = -1;
}

void scr_thread_open(const char *p)
{
	char call[TL_CALL_LEN];
	snprintf(call, sizeof(call), "%s", msg_to_all(p) ? MSG_EVERYONE : p);	// p may be this screen's own
	snprintf(peer, sizeof(peer), "%s", call);
	msg_mark_read(peer);
	thread = (scr_t){ .title = to_all() ? "To everyone" : peer, .draw = th_draw, .tap = th_tap, .tick = th_tick, .show = th_show, .foot_h = FOOT,
			  .foot = th_foot, .key = th_key, .act = { to_all() ? 0 : IC_INFO } };
	ui_push(&thread);
	ui_mark(TH_WRITE, 0);
	thread.scroll = 1e6f;
}

void scr_compose(const char *to)
{
	scr_thread_open(to);
	write_one("");
}

// ---- When one comes -----------------------------------------------------------------------------------------------
static char from[TL_CALL_LEN];
static bool from_all;			// it is to everyone
static void open_from(void) { scr_thread_open(from_all ? MSG_EVERYONE : from); }

void msgs_poll(void)
{
	static uint32_t seen;
	static bool begun;
	char text[MSG_TEXT + 1] = "";
	uint32_t ms = 0;
	bool fresh = false;
	app_lock();
	if (msg_count()) {
		const msg_t *m = msg_at(0);
		ms = m->ms;
		fresh = (m->flags & MSG_IN) && !(m->flags & MSG_READ);
		if (fresh && ms != seen) {
			snprintf(from, sizeof(from), "%s", m->peer);
			from_all = m->flags & MSG_ALL;
			snprintf(text, sizeof(text), "%s", m->text);
		}
	}
	app_unlock();
	bool news = begun && ms != seen;	// what was there at the start isn't
	begun = true;
	seen = ms;
	if (!news || !fresh)
		return;
	if (P4.buzz)
		hw_buzz(120);
	photo_id_t id;
	bool photo = photo_of_line(text, &id);
	if (photo)
		photo_look();
	if (!(ui_shown(&thread) && tl_call_equal(peer, from_all ? MSG_EVERYONE : from))) {
		char who[TL_CALL_LEN + 16];
		snprintf(who, sizeof(who), from_all ? "%s to everyone" : "%s", from);
		ui_banner(photo ? IC_PHOTO : IC_MESSAGE, who, photo ? "A photo" : text, open_from);
	}
}
