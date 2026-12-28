// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "tb_chat.h"
#include "tb_settings.h"
#include "tb_ui.h"
#include "app.h"
#include "chatting.h"
#include "letters.h"
#include "net.h"
#include <stdio.h>
#include <string.h>

#define FROM_1970 946684800u

static void hint(const char *s) { o_text(&O5, 0, 56, s, C_ON); }

// ---- Writing one ------------------------------------------------------------------------------------------------------
static const char *ways[TB_REPLIES + 1];
static tlist_t board;

static void post(const char *t)
{
	if (!t[0])
		return;
	if (!chat_post(t, NULL, 0, 0, 0))
		tb_toast("Couldn't post that");
	else if (chat_on())
		tb_toast("Posted");
	else
		tb_toast("It goes out once on a Wi-Fi");
	board.s.sel = board.s.top = 0;
}
static void typed(const char *t, void *c) { (void)c; post(t); }
static void chosen(int i, void *c)
{
	(void)c;
	if (i < tb_reply_count())
		post(T.replies[i]);
	else
		tb_edit_text("To everyone", "", 70, TB_ED_TEXT, typed, NULL);
}
static void write_one(void)
{
	const int n = tb_reply_count();
	for (int i = 0; i < n; i++)
		ways[i] = T.replies[i];
	ways[n] = "Type a message...";
	tb_pick("To everyone here", ways, n + 1, 0, chosen, NULL);
}

// ---- One to read: the next and the one before come after its end ----------------------------------------------------------
#define LINES 4
static tscreen_t one;
static uint64_t one_id;
static int skip, lines;

static int place_of(uint64_t id, chat_post_t *p)	// 0 the oldest; -1: it isn't there any more
{
	for (int i = chat_count() - 1; i >= 0; i--)
		if (chat_get(i, p) && p->id == id)
			return i;
	return -1;
}
static void to_place(int i)
{
	static EXT_BSS chat_post_t p;
	if (i < 0 || i >= chat_count() || !chat_get(i, &p))
		return;
	one_id = p.id;
	skip = 0;
}

static void one_draw(tscreen_t *s)
{
	(void)s;
	static EXT_BSS chat_post_t p;
	static EXT_BSS char text[2 * CHAT_TEXT];
	char who[2 * CHAT_NAME + 2], when[16];
	if (place_of(one_id, &p) < 0) {
		o_text(&O5, 0, 24, "It was taken down.", C_ON);
		return;
	}
	const bool own = p.flags & CHAT_MINE;
	chat_by(who, sizeof(who), &p);
	chat_when(when, sizeof(when), &p);
	const int room = (OLED_W - o_text_r(&O5, OLED_W, TB_BODY_Y, when, C_ON) - 4) / O5.w;
	if (own && !p.who[0])
		snprintf(who, sizeof(who), "From here");
	if ((int)strlen(who) > room)
		who[room] = 0;
	o_text(&O5, 0, TB_BODY_Y, who, C_ON);
	o_hline(0, TB_BODY_Y + 9, OLED_W, C_ON);
	size_t n = 0;
	if (p.bytes)			// (a T-Deck or something larger can)
		n = (size_t)snprintf(text, sizeof(text), "(A photo: this screen can't show it.)%s", p.text[0] ? "\n" : "");
	text_show(text + n, sizeof(text) - n, p.text);
	lines = o_wrap(&O5, 0, TB_BODY_Y + 11, OLED_W - 3, skip, LINES, text, C_ON);
	if (lines > LINES) {
		const int h = 56 - TB_BODY_Y - 11, bh = h * LINES / lines;
		o_vline(OLED_W - 1, TB_BODY_Y + 11 + (h - bh) * skip / (lines - LINES), bh, C_ON);
	}
	hint(own ? "Hold " BTN_A ": take it down" : "Hold " BTN_A ": answer");
}

static void take_down(void *c)
{
	(void)c;
	tb_toast(chat_down(one_id) ? "Taken down" : "It isn't there any more");
	tb_pop();
}
static bool one_key(tscreen_t *s, int k)
{
	(void)s;
	static EXT_BSS chat_post_t p;
	const int i = place_of(one_id, &p);
	if (k == K_NEXT) {
		if (skip + LINES < lines)
			skip++;
		else
			to_place(i - 1);
	} else if (k == K_PREV) {
		if (skip)
			skip--;
		else if (i >= 0)
			to_place(i + 1);
	} else if (k == K_OK && i >= 0 && p.flags & CHAT_MINE) {
		tb_confirm("Take it down? It goes from every device.", "Take it down", take_down, NULL);
	} else if (k == K_OK && i >= 0) {
		write_one();
	} else {
		return false;
	}
	return true;
}
static void one_open(uint64_t id)
{
	one = (tscreen_t){ .title = "Tropo Chat", .draw = one_draw, .key = one_key };
	one_id = id;
	skip = lines = 0;
	tb_push(&one);
}

// ---- The Wi-Fi ----------------------------------------------------------------------------------------------------------
static tlist_t wf;
static EXT_BSS net_seen_t nets[NET_LIST];
static int nnets;
static uint32_t nets_of;		// the look that they are from
static char ssid[33], name[34];		// the one that is picked, and in the screen's letters
enum { WF_ON, WF_NOW, WF_NETS };	// its rows; the last one looks again

static int wf_count(void *c)
{
	(void)c;
	net_view_t v;
	net_view(&v);
	if (!v.on)
		return 1;
	if (v.serial != nets_of) {	// looked again: the row that is picked stays on what it was on
		const int k = wf.s.sel - WF_NETS;
		const bool last = k == nnets;
		char was[33] = "";
		if (k >= 0 && k < nnets)
			snprintf(was, sizeof(was), "%s", nets[k].ssid);
		nnets = net_list(nets, NET_LIST);
		nets_of = v.serial;
		for (int i = 0; was[0] && i < nnets; i++)
			if (!strcmp(nets[i].ssid, was))
				wf.s.sel = WF_NETS + i;
		if (last)
			wf.s.sel = WF_NETS + nnets;
	}
	return WF_NETS + nnets + 1;
}
static void wf_row(void *c, int i, trow_t *r)
{
	(void)c;
	net_view_t v;
	net_view(&v);
	if (i == WF_ON) {
		snprintf(r->label, sizeof(r->label), "Wi-Fi for Tropo Chat");
		snprintf(r->value, sizeof(r->value), "%s", v.on ? "On" : "Off");
	} else if (i == WF_NOW) {
		if (v.why[0])
			snprintf(r->label, sizeof(r->label), "%s", v.why);
		else
			net_line(r->label, sizeof(r->label));
		r->flags = TROW_DIM;
	} else if (i == WF_NETS + nnets) {
		snprintf(r->label, sizeof(r->label), "%s", v.looking ? "Looking..." : "Look again");
	} else {
		const net_seen_t *n = &nets[i - WF_NETS];
		text_show(r->label, sizeof(r->label), n->ssid);
		snprintf(r->value, sizeof(r->value), "%s", v.state == NS_ON && !strcmp(v.ssid, n->ssid) ? "on it" : n->auth == WA_OLD || n->auth == WA_COMPANY ? "no" :
			 n->kept ? "kept" : n->auth == WA_OPEN ? "open" : n->rssi >= -60 ? "strong" : n->rssi >= -72 ? "fair" : "weak");
	}
}
static void pw_typed(const char *t, void *c)
{
	(void)c;
	if (net_pw_ok(t))
		net_join(ssid, t);
	else
		tb_toast("A password has 8 to 63 letters");
}
static void ask_pw(void) { tb_edit_text(name, "", 63, TB_ED_PASS, pw_typed, NULL); }
static void join_open(void *c) { (void)c; net_join(ssid, ""); }
static void kept_do(int i, void *c)
{
	(void)c;
	if (i == 0) {
		net_join(ssid, NULL);
	} else if (i == 1) {
		ask_pw();
	} else {
		net_forget(ssid);
		tb_toast("Forgotten");
	}
}
static void wf_act(void *c, int i)
{
	(void)c;
	static const char *const what[] = { "Join it", "Another password", "Forget it" };
	net_view_t v;
	net_view(&v);
	if (i == WF_ON) {
		net_set(!v.on);
	} else if (i == WF_NOW && v.why[0]) {
		tb_info("Wi-Fi", v.why);
	} else if (i == WF_NETS + nnets) {
		net_look();
	} else if (i >= WF_NETS && i < WF_NETS + nnets) {
		const net_seen_t *n = &nets[i - WF_NETS];
		snprintf(ssid, sizeof(ssid), "%s", n->ssid);
		text_show(name, sizeof(name), ssid);
		if (n->kept)
			tb_pick(name, what, 3, 0, kept_do, NULL);
		else if (n->auth == WA_OLD || n->auth == WA_COMPANY)
			tb_toast(n->auth == WA_OLD ? "Its protection is too old" : "It wants a user name");
		else if (n->auth == WA_OPEN || n->auth == WA_OPEN_SAFE)
			tb_confirm("No password: anybody can be on it and read the board.", "Join it", join_open, NULL);
		else
			ask_pw();
	}
}
static void wf_enter(tscreen_t *s) { (void)s; net_shown(true); }
static void wf_tick(tscreen_t *s) { (void)s; tb_dirty(); }
static void wf_leave(tscreen_t *s) { (void)s; net_shown(false); }
static void wf_open(void)
{
	tlist_init(&wf, "Wi-Fi", wf_count, wf_row, wf_act, NULL);
	nnets = 0;
	nets_of = UINT32_MAX;
	wf.s.enter = wf_enter;
	wf.s.tick = wf_tick;
	wf.s.leave = wf_leave;
	tlist_open(&wf);
}

// ---- The board ----------------------------------------------------------------------------------------------------------
enum { B_WRITE, B_WIFI, B_POSTS };	// its rows: these, the messages, and these after them
enum { B_NAME, B_HERE, B_ABOUT, B_AFTER };

static int bd_count(void *c) { (void)c; return B_POSTS + chat_count() + B_AFTER; }
static void ago(char *b, size_t n, const chat_post_t *p)	// "now", "5m", "2h", "3d"
{
	const uint32_t t = app_time() ? app_time() + FROM_1970 : 0, s = t > p->t ? t - p->t : 0;
	if (!t || p->flags & CHAT_GUESS)
		b[0] = 0;
	else if (s < 60)
		snprintf(b, n, "now");
	else if (s < 3600)
		snprintf(b, n, "%lum", (unsigned long)(s / 60));
	else if (s < 86400)
		snprintf(b, n, "%luh", (unsigned long)(s / 3600));
	else
		snprintf(b, n, "%lud", (unsigned long)(s / 86400));
}
static void bd_row(void *c, int i, trow_t *r)
{
	(void)c;
	static EXT_BSS chat_post_t p;
	char b[200], u[CHAT_NAME + 1];
	const int k = chat_count();
	if (i == B_WRITE) {
		snprintf(r->label, sizeof(r->label), "Write a message");
	} else if (i == B_WIFI) {
		net_line(b, sizeof(b));
		snprintf(r->label, sizeof(r->label), "Wi-Fi: %s", b);
	} else if (i < B_POSTS + k) {
		if (!chat_get(k - 1 - (i - B_POSTS), &p))
			return;
		chat_by(b, sizeof(b), &p);
		char say[40];
		chat_brief(say, sizeof(say), &p);
		snprintf(r->label, sizeof(r->label), "%s%.12s: %s", p.flags & CHAT_MINE ? ">" : "", p.flags & CHAT_MINE && !p.who[0] ? "Me" : b, say);
		ago(r->value, sizeof(r->value), &p);
	} else if (i == B_POSTS + k + B_NAME) {
		snprintf(r->label, sizeof(r->label), "Your name");
		if (!(chat_name(u, sizeof(u)) && text_show(r->value, sizeof(r->value), u)))
			snprintf(r->value, sizeof(r->value), "none yet");
	} else if (i == B_POSTS + k + B_HERE) {
		chat_there_t t[12];
		snprintf(r->label, sizeof(r->label), "Others here now");
		snprintf(r->value, sizeof(r->value), "%d", chat_there(t, 12));
	} else {
		snprintf(r->label, sizeof(r->label), "What this is");
	}
}
static void named(const char *t, void *c) { (void)c; chat_set_name(t); }
static void bd_act(void *c, int i)
{
	(void)c;
	static EXT_BSS chat_post_t p;
	char u[CHAT_NAME + 1], b[200];
	const int k = chat_count();
	if (i == B_WRITE) {
		write_one();
	} else if (i == B_WIFI) {
		wf_open();
	} else if (i < B_POSTS + k) {
		if (chat_get(k - 1 - (i - B_POSTS), &p))
			one_open(p.id);
	} else if (i == B_POSTS + k + B_NAME) {
		chat_name(u, sizeof(u));
		text_show(b, sizeof(u), u);
		tb_edit_text("Your name", b, CHAT_NAME, TB_ED_TEXT, named, NULL);
	} else if (i == B_POSTS + k + B_HERE) {
		chat_here(b, sizeof(b));
		if (b[0] >= 'a')
			b[0] = (char)(b[0] - 32);
		tb_info("Here now", b[0] ? b : chat_on() ? "Nobody else is. What you post waits for them." : "This T-Beam isn't on a Wi-Fi.");
	} else {
		tb_info("Tropo Chat", chat_about);
	}
}
static void bd_header(void *c, int *y)	// what it is, while the top of it is looked at
{
	(void)c;
	if (board.s.sel > B_POSTS)
		return;
	o_wrap(&O5, 0, *y + 1, OLED_W, 0, 2, "Every Tropo on this Wi-Fi shares this board.", C_ON);
	*y += 21;
}
static void bd_enter(tscreen_t *s)
{
	(void)s;
	chat_look();
	chat_read();
}
static void bd_tick(tscreen_t *s)
{
	(void)s;
	static uint8_t n;
	if (!(++n & 3))
		tb_dirty();
}
void tb_chat_open(void)
{
	tlist_init(&board, "Tropo Chat", bd_count, bd_row, bd_act, NULL);
	board.header = bd_header;
	board.s.enter = bd_enter;
	board.s.tick = bd_tick;
	tlist_open(&board);
}

// ---- From the main loop ---------------------------------------------------------------------------------------------------
void tb_chat_poll(void)
{
	chat_post_t p;
	net_poll();
	if (!chatting_poll(tb_top() == &board.s || tb_top() == &one, &p))
		return;
	char who[2 * CHAT_NAME + 2], text[32];
	chat_by(who, sizeof(who), &p);
	chat_brief(text, sizeof(text), &p);
	tb_wake();
	tb_toast("%.18s: %s", who, text);
}
