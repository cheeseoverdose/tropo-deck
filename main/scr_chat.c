// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo Chat on the T-Deck, at the top of Messages (chat.h, docs/chat.md): a few words that say what it is, who else is on this
// Wi-Fi with one, and the board, the newest first; its photos; and the page of the Wi-Fi that it needs (net.h)
#include "app.h"
#include "chatnet.h"
#include "chatting.h"
#include "inbox.h"
#include "letters.h"
#include "net.h"
#include "pics.h"
#include "picture.h"
#include "ui.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define SIDE 8
#define WIDE (LCD_W - 2 * SIDE)
#define VIEW (UI_END - UI_BAR)
#define THUMB_H 120			// a photo on the board is at most so high: at 1280 x 960 an eighth of it

static const char *files_root(void) { return hw_sd_ok() ? hw_sd_root() : hw_flash_root(); }
static bool photo_of(uint64_t id, char *path, size_t n) { return chat_photo_where(id, path, n); }

// ---- Writing one ------------------------------------------------------------------------------------------------------
static screen_t board;
static int scroll;			// how far down its page is, in dots
static char with[200];			// the photo that goes with it: its file. "": none
static char with_text[CHAT_TEXT + 1];	// ... and what is said with it, while it is being packed
static bool packing;

static void said(void)			// it is on this one's board. The others have it when there is a network
{
	scroll = 0;
	board.sel = 0;
	if (chat_on())
		ui_toast("Posted");
	else
		ui_toast("It goes out when you're on a Wi-Fi");
}

static void posted(const char *t, void *c)
{
	(void)c;
	if (with[0]) {
		if (!pics_pack(with)) {
			ui_toast("The last photo is being packed still");
			return;
		}
		snprintf(with_text, sizeof(with_text), "%s", t);
		with[0] = 0;
		packing = true;
		ui_toast("Packing the photo");
	} else if (t[0]) {
		if (chat_post(t, NULL, 0, 0, 0))
			said();
		else
			ui_toast("It couldn't be put on the board");
	}
}
static void write_one(const char *begun)
{
	ui_edit_hint(with[0] ? "A few words to go with the photo, or nothing" : "Everyone on this Wi-Fi with a Tropo device sees it");
	ui_edit_verb("Post");
	ui_edit_text(with[0] ? "With the photo" : "To everyone here", begun, 400, ED_TEXT, posted, NULL);
}

static void named(const char *t, void *c)
{
	chat_set_name(t);
	if (c)				// (it was asked for on the way to writing one)
		write_one("");
}
static void ask_name(bool then_write)
{
	char u[CHAT_NAME + 1], b[CHAT_NAME + 1];
	chat_name(u, sizeof(u));
	text_show(b, sizeof(b), u);
	ui_edit_hint(then_write ? "First your name: it goes with what you post" : "Your name: it goes with what you post");
	if (then_write)
		ui_edit_verb("Next");
	ui_edit_text("Your name", b, CHAT_NAME, ED_TEXT, named, then_write ? &board : NULL);
}
static void begin(void)			// the first time it asks whose name is to go with it
{
	static bool asked;
	char u[CHAT_NAME + 1];
	if (!chat_name(u, sizeof(u)) && !asked) {
		asked = true;
		ask_name(true);
	} else {
		write_one("");
	}
}

// ---- One of its own taken down -----------------------------------------------------------------------------------------
static screen_t one;			// (the page with a photo by itself)
static uint64_t to_go;
static void take_down(void *c)
{
	(void)c;
	ui_toast(chat_down(to_go) ? "Taken down" : "It isn't there any more");
	if (ui_top() == &one)
		ui_pop();
}
static void ask_down(uint64_t id)
{
	to_go = id;
	ui_confirm("Take this message down? It goes from every device.", "Take it down", take_down, NULL);
}

// ---- A photo by itself: one on the board, or one from the card before it is posted --------------------------------------
static struct { uint64_t id; bool own; char path[200]; } O;	// id 0: from the card

static void one_draw(screen_t *s)
{
	(void)s;
	int w = 0, h = 0, state = PIC_COMING;
	const uint16_t *px = pics_get(O.id ? O.id : 0xF11E00000000ull | inbox_crc32((const uint8_t *)O.path, (uint32_t)strlen(O.path)), O.path, LCD_W, UI_END, &w, &h, &state);
	g_fill(0, 0, LCD_W, UI_END, 0);
	if (px)
		g_blit((LCD_W - w) / 2, (UI_END - h) / 2, w, h, px, w);
	else
		g_text_c(&F8, LCD_W / 2, UI_END / 2 - 8, state == PIC_NONE ? "It can't be shown" : "Opening it", RGB(210, 216, 212));
}
static int one_acts(screen_t *s, ui_act_t *a)
{
	(void)s;
	a[0] = (ui_act_t){ K_OK, O.id ? (O.own ? "Keep or take down" : "Keep it") : "Post this one", NULL };
	return 1;
}

static void keep_it(void)		// put with the files that came, which the phone app has too
{
	char to[200], name[40];
	chat_post_t p;
	const char *r = files_root();
	uint32_t t = 0;
	for (int i = 0; chat_get(i, &p); i++)
		if (p.id == O.id)
			t = p.t;
	snprintf(name, sizeof(name), "chat-%08lx%04x.jpg", (unsigned long)t, (unsigned)(O.id & 0xFFFF));
	bool ok = false;
	if (r) {
		snprintf(to, sizeof(to), "%s/inbox", r);
		mkdir(to, 0775);
	}
	if (r && inbox_path(r, name, to, sizeof(to))) {
		FILE *in = fopen(O.path, "rb"), *out = in ? fopen(to, "wb") : NULL;
		uint8_t *b = out ? malloc(8192) : NULL;
		size_t n = 0;
		ok = b != NULL;
		while (ok && (n = fread(b, 1, 8192, in)) > 0)
			ok = fwrite(b, 1, n, out) == n;
		if (in)
			fclose(in);
		if (out)
			ok = fclose(out) == 0 && ok;
		if (out && !ok)
			remove(to);
		free(b);
	}
	ui_toast(ok ? "Kept in inbox/ on the %s" : "It couldn't be kept on the %s", hw_sd_ok() ? "card" : "radio");
}
static void one_do(int i, void *c)
{
	(void)c;
	if (i == 0)
		keep_it();
	else if (i == 1 && O.own)
		ask_down(O.id);
}
static bool one_key(screen_t *s, int k)
{
	(void)s;
	static const char *const ways[] = { "Keep it on the radio", "Take the message down" };
	if (k != K_OK)
		return false;
	if (O.id) {
		ui_pick("This photo", ways, O.own ? 2 : 1, 0, one_do, NULL);
	} else {
		snprintf(with, sizeof(with), "%s", O.path);
		ui_pop();		// (this page, and the list it was picked from)
		ui_pop();
		begin();
	}
	return true;
}
static void one_open(uint64_t id, bool own, const char *path)
{
	O.id = id;
	O.own = own;
	snprintf(O.path, sizeof(O.path), "%s", path);
	one = (screen_t){ .title = "Photo", .draw = one_draw, .key = one_key, .acts = one_acts, .full = true };
	ui_push(&one);
}

// ---- The photos on the card ---------------------------------------------------------------------------------------------
typedef struct { char name[INBOX_NAME + 8]; uint8_t in; uint32_t size; } jpg_t;
#define FILES 150
static EXT_BSS jpg_t files[FILES];
static int nfiles;
static list_t fl;
static const char *const folders[] = { "/inbox", "/photos", "" };

static int by_name(const void *a, const void *b)	// the newest first, where the name has the date
{
	const jpg_t *x = a, *y = b;
	return x->in != y->in ? x->in - y->in : -strcasecmp(x->name, y->name);
}
static void files_look(void)
{
	const char *r = files_root();
	nfiles = 0;
	for (int k = 0; r && k < (int)(sizeof(folders) / sizeof(folders[0])); k++) {
		char path[280];
		snprintf(path, sizeof(path), "%s%s", r, folders[k]);
		DIR *d = opendir(path);
		struct dirent *e;
		while (d && nfiles < FILES && (e = readdir(d)) != NULL) {
			const char *dot = strrchr(e->d_name, '.');
			struct stat st;
			if (e->d_name[0] == '.' || !dot || (strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg")) || strlen(e->d_name) >= sizeof(files[0].name))
				continue;
			snprintf(path, sizeof(path), "%s%s/%s", r, folders[k], e->d_name);
			if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 100)
				continue;
			snprintf(files[nfiles].name, sizeof(files[0].name), "%s", e->d_name);
			files[nfiles].in = (uint8_t)k;
			files[nfiles++].size = (uint32_t)st.st_size;
		}
		if (d)
			closedir(d);
	}
	qsort(files, (size_t)nfiles, sizeof(files[0]), by_name);
}
static int fl_count(void *c) { (void)c; return nfiles; }
static void fl_row(void *c, int i, row_t *r)
{
	(void)c;
	snprintf(r->label, sizeof(r->label), "%s", files[i].name);
	if (files[i].size < 1000000)
		snprintf(r->value, sizeof(r->value), "%lu KB", (unsigned long)(files[i].size / 1000 + 1));
	else
		snprintf(r->value, sizeof(r->value), "%lu.%lu MB", (unsigned long)(files[i].size / 1000000), (unsigned long)(files[i].size / 100000 % 10));
}
static void fl_act(void *c, int i)
{
	(void)c;
	char path[200];
	snprintf(path, sizeof(path), "%s%s/%s", files_root(), folders[files[i].in], files[i].name);
	one_open(0, false, path);
}
static void fl_header(void *c, int *y)
{
	(void)c;
	*y += 12 * g_wrap(&F6, SIDE, *y, WIDE, 3, nfiles ? "Those that came over the link, and any that you put on the card, in photos/ or beside its folders." :
			  "None here. JPEG photos that come over the link are, and any that you put on the card, in photos/ or beside its folders.", th.dim) + 6;
}
static const char *fl_verb(void *c, int i) { (void)c; (void)i; return "Look at it"; }
static void choose_open(void)
{
	files_look();
	list_init(&fl, "Which photo?", fl_count, fl_row, fl_act, NULL);
	fl.header = fl_header;
	fl.verb = fl_verb;
	list_open(&fl);
}

// ---- The board ----------------------------------------------------------------------------------------------------------
enum { R_WRITE, R_PHOTO, R_NAME, R_WIFI, R_POSTS };	// its rows: what can be done, then the messages
static EXT_BSS struct { int y, h; } at[R_POSTS + CHAT_KEEP];	// where each is, from the top of the page
static EXT_BSS uint64_t ids[CHAT_KEEP];		// which message each of those is
static int nposts;
static uint64_t picked;			// the message that is picked: it stays so when others come above it
static char here[240];			// what is said under the Wi-Fi's row

static void thumb_size(const chat_post_t *p, int *w, int *h) { pic_fit(p->w ? p->w : 4, p->h ? p->h : 3, 0, WIDE - 8, THUMB_H, false, w, h); }

static int post_h(const chat_post_t *p, const char *text)
{
	int w = 0, h = 0;
	if (p->bytes)
		thumb_size(p, &w, &h);
	return 5 + F6.h + 3 + (h ? h + 5 : 0) + (text[0] ? g_wrap_lines(&F8, WIDE - 8, text) * F8.h : 0) + 5;
}

static void lay(void)			// where everything is now
{
	static EXT_BSS char text[2 * CHAT_TEXT];	// (the screens' task's alone)
	static EXT_BSS chat_post_t p;
	const int was = board.sel >= R_POSTS && board.sel < R_POSTS + nposts && ids[board.sel - R_POSTS] == picked ? at[board.sel].y : -1;
	int y = 4 + g_wrap_lines(&F6, WIDE, chat_about) * F6.h + 6;
	for (int i = 0; i < R_POSTS; i++) {
		at[i].y = y;
		at[i].h = UI_ROW;
		y += UI_ROW;
	}
	if (!chat_on()) {
		snprintf(here, sizeof(here), "What you post now goes out once this is on one.");
	} else {
		char b[200];
		chat_here(b, sizeof(b));
		snprintf(here, sizeof(here), "%s%s", b[0] ? "Here now: " : "Nobody else is here now. What you post waits for them.", b);
	}
	y += 2 + g_wrap_lines(&F6, WIDE, here) * F6.h + 8;
	nposts = 0;
	for (int i = chat_count() - 1; i >= 0 && nposts < CHAT_KEEP; i--) {
		if (!chat_get(i, &p))
			continue;
		text_show(text, sizeof(text), p.text);
		ids[nposts] = p.id;
		at[R_POSTS + nposts].y = y;
		at[R_POSTS + nposts].h = post_h(&p, text);
		y += at[R_POSTS + nposts++].h + 4;
	}
	if (board.sel >= R_POSTS) {
		int k = 0;
		while (k < nposts && ids[k] != picked)
			k++;
		if (k < nposts && was >= 0)	// what has come above it, or gone, doesn't move it on the screen
			scroll += at[R_POSTS + k].y - was;
		board.sel = k < nposts ? R_POSTS + k : board.sel < R_POSTS + nposts ? board.sel : R_POSTS + nposts - 1;
		picked = board.sel >= R_POSTS ? ids[board.sel - R_POSTS] : 0;
	}
	const int most = y + (nposts ? 0 : 24) - VIEW;
	scroll = scroll > most ? most : scroll;
	scroll = scroll < 0 ? 0 : scroll;
}

static void go(int d)			// to the next one, or on through one that is higher than the screen
{
	lay();
	int y = at[board.sel].y, h = at[board.sel].h;
	if (d > 0 && y + h > scroll + VIEW) {
		const int left = y + h - scroll - VIEW + 4;
		scroll += left < 64 ? left : 64;
		return;
	}
	if (d < 0 && y < scroll) {
		scroll -= scroll - y + 4 < 64 ? scroll - y + 4 : 64;
		return;
	}
	const int to = board.sel + d;
	if (to < 0 || to >= R_POSTS + nposts)
		return;
	board.sel = to;
	picked = to >= R_POSTS ? ids[to - R_POSTS] : 0;
	y = at[to].y;
	h = at[to].h;
	if (to == 0)
		scroll = 0;		// (what it is, is above it)
	else if (y - 4 < scroll)
		scroll = h > VIEW ? y + h - VIEW + 4 : y - 4;
	else if (y + h + 4 > scroll + VIEW)
		scroll = h > VIEW ? y - 4 : y + h - VIEW + 4;
}

static void draw_row(int i, int y)
{
	static const char *const names[R_POSTS] = { "Write a message", "Post a photo", "Your name", "Wi-Fi" };
	char v[40] = "", u[CHAT_NAME + 1];
	const bool sel = board.sel == i;
	uint16_t vc = th.acc;
	if (i == R_PHOTO && packing)
		snprintf(v, sizeof(v), "packing it");
	if (i == R_NAME && !(chat_name(u, sizeof(u)) && text_show(v, sizeof(v), u)))
		snprintf(v, sizeof(v), "none yet");
	if (i == R_WIFI) {
		net_line(v, sizeof(v));
		vc = chat_on() ? th.acc : th.warn;
	}
	if (sel)
		g_fill(2, y, LCD_W - 4, UI_ROW - 1, th.sel);
	g_text(&F8, SIDE, y + 2, names[i], sel ? th.selfg : th.fg);
	g_text_r(&F8, LCD_W - SIDE, y + 2, v, sel ? th.selfg : vc);
}

static void draw_post(const chat_post_t *p, const char *text, int y, int h, bool sel)
{
	char who[2 * CHAT_NAME + 2], on[24], when[24];
	const bool own = p->flags & CHAT_MINE;
	const int x = SIDE + 4, right = LCD_W - SIDE - 4;
	g_fill(4, y, LCD_W - 8, h, own ? g_mix(th.acc, th.panel, 26) : th.panel);
	if (sel) {
		g_rect(4, y, LCD_W - 8, h, th.acc);
		g_rect(5, y + 1, LCD_W - 10, h - 2, th.acc);
	}
	y += 5;
	chat_by(who, sizeof(who), p);
	chat_when(when, sizeof(when), p);
	snprintf(on, sizeof(on), "%s", own ? "this T-Deck" : p->who[0] ? chat_kind(p->kind) : "");
	int room = right - g_text_r(&F6, right, y, when, th.dim) - 8 - x;
	if ((int)strlen(who) * F6.w > room)
		who[room / F6.w] = 0;
	const int nw = g_text(&F6, x, y, who, th.acc);
	if (on[0] && nw + 8 + g_textw(&F6, on) <= room)
		g_text(&F6, x + nw + 8, y, on, th.dim);
	y += F6.h + 3;
	if (p->bytes) {
		int w, ph, sw = 0, sh = 0, state = PIC_COMING;
		char path[200];
		thumb_size(p, &w, &ph);
		const bool is = chat_photo_here(p->id) && photo_of(p->id, path, sizeof(path));
		const uint16_t *px = is ? pics_get(p->id, path, w, ph, &sw, &sh, &state) : NULL;
		if (px) {
			g_blit(x + (w - sw) / 2, y + (ph - sh) / 2, sw, sh, px, sw);
		} else {
			g_fill(x, y, w, ph, g_mix(th.dim, th.panel, 60));
			g_text(&F6, x + 6, y + ph / 2 - 6, state == PIC_NONE ? "It can't be shown" : is ? "Opening it" : "A photo, on its way", th.fg);
		}
		y += ph + 5;
	}
	g_wrap(&F8, x, y, right - x, 0, text, th.fg);
}

static void bd_draw(screen_t *s)
{
	static EXT_BSS char text[2 * CHAT_TEXT];
	static EXT_BSS chat_post_t p;
	(void)s;
	lay();
	const int top = UI_BAR - scroll;
	g_wrap(&F6, SIDE, top + 4, WIDE, 0, chat_about, th.dim);
	for (int i = 0; i < R_POSTS; i++)
		if (top + at[i].y < UI_END && top + at[i].y + at[i].h > UI_BAR)
			draw_row(i, top + at[i].y);
	const int under = top + at[R_WIFI].y + UI_ROW;
	g_wrap(&F6, SIDE, under + 2, WIDE, 0, here, th.dim);
	for (int k = 0; k < nposts; k++) {
		const int y = top + at[R_POSTS + k].y, h = at[R_POSTS + k].h;
		if (y >= UI_END || y + h <= UI_BAR)
			continue;
		bool is = false;
		for (int i = chat_count() - 1 - k; !is && i >= 0 && i < CHAT_KEEP; i--)	// (it is there, unless it has just gone)
			is = chat_get(i, &p) && p.id == ids[k];
		if (!is)
			continue;
		text_show(text, sizeof(text), p.text);
		draw_post(&p, text, y, h, board.sel == R_POSTS + k);
	}
	if (!nposts)
		g_text(&F8, SIDE, under + 2 + g_wrap_lines(&F6, WIDE, here) * F6.h + 10, "Nothing on the board yet.", th.dim);
}

static void bd_act(void)
{
	chat_post_t p;
	char path[200];
	switch (board.sel) {
	case R_WRITE:
		with[0] = 0;
		begin();
		return;
	case R_PHOTO: choose_open(); return;
	case R_NAME: ask_name(false); return;
	case R_WIFI: scr_wifi_open(); return;
	default: break;
	}
	for (int i = 0; chat_get(i, &p); i++) {
		if (p.id != picked)
			continue;
		const bool own = p.flags & CHAT_MINE;
		if (p.bytes && chat_photo_here(p.id) && photo_of(p.id, path, sizeof(path))) {
			one_open(p.id, own, path);
		} else if (own) {
			ask_down(p.id);
		} else {
			with[0] = 0;	// (an answer: everybody sees that too)
			begin();
		}
		return;
	}
}

static bool bd_key(screen_t *s, int k)
{
	(void)s;
	if (k == K_DOWN || k == K_UP) {
		go(k == K_DOWN ? 1 : -1);
		return true;
	}
	if (k == K_OK) {
		lay();
		bd_act();
		return true;
	}
	if (k > ' ' && k < 0x7F) {	// typing begins one
		const char t[2] = { (char)k, 0 };
		with[0] = 0;
		write_one(t);
		return true;
	}
	return false;
}

static int bd_acts(screen_t *s, ui_act_t *a)
{
	static const char *const v[R_POSTS] = { "Write", "Choose one", "Change", "Open" };
	(void)s;
	const char *what = board.sel < R_POSTS ? v[board.sel] : "Answer";
	chat_post_t p;
	for (int i = 0; board.sel >= R_POSTS && chat_get(i, &p); i++)
		if (p.id == picked)
			what = p.bytes && chat_photo_here(p.id) ? "Look at it" : p.flags & CHAT_MINE ? "Take it down" : "Answer";
	a[0] = (ui_act_t){ K_OK, what, NULL };
	a[1] = (ui_act_t){ UI_UD, "Read on", "Read on, through the messages" };
	return 2;
}
static bool bd_touch(screen_t *s, int how, int x, int y)
{
	(void)x;
	if (how == UI_DRAG) {
		scroll -= y;
		lay();
		return true;
	}
	lay();
	for (int i = 0; i < R_POSTS + nposts; i++) {
		const int top = UI_BAR - scroll + at[i].y;
		if (y < top || y >= top + at[i].h)
			continue;
		if (i == board.sel && how == UI_TAP)
			return bd_key(s, K_OK);
		board.sel = i;
		picked = i >= R_POSTS ? ids[i - R_POSTS] : 0;
		return how == UI_TAP;
	}
	return false;
}

static void bd_enter(screen_t *s)
{
	(void)s;
	chat_look();
	chat_read();
}

void scr_chat_open(void)
{
	if (ui_top() == &board)
		return;
	scroll = 0;
	board = (screen_t){ .title = "Tropo Chat", .enter = bd_enter, .draw = bd_draw, .key = bd_key, .acts = bd_acts, .touch = bd_touch };
	ui_push(&board);
}

// ---- The Wi-Fi ----------------------------------------------------------------------------------------------------------
static list_t wf;
static EXT_BSS net_seen_t nets[NET_LIST];
static int nnets;
static uint32_t nets_of;		// the look that they are from
static char ssid[33];			// the one that is picked
static char title[34];			// ... in the screen's letters
enum { WF_ON, WF_NOW, WF_NETS };	// its rows; the last one looks again

static bool wf_is_on(void)
{
	net_view_t v;
	net_view(&v);
	return v.on;
}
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
static void wf_row(void *c, int i, row_t *r)
{
	(void)c;
	net_view_t v;
	net_view(&v);
	if (i == WF_ON) {
		snprintf(r->label, sizeof(r->label), "Wi-Fi");
		snprintf(r->value, sizeof(r->value), "%s", v.on ? "On" : "Off");
	} else if (i == WF_NOW) {
		if (v.why[0])
			snprintf(r->label, sizeof(r->label), "%s", v.why);
		else
			net_line(r->label, sizeof(r->label));
		r->flags = v.why[0] ? ROW_WARN : ROW_DIM;
	} else if (i == WF_NETS + nnets) {
		snprintf(r->label, sizeof(r->label), "Look again");
		snprintf(r->value, sizeof(r->value), "%s", v.looking ? "looking" : "");
	} else {
		const net_seen_t *n = &nets[i - WF_NETS];
		const char *how = !n->rssi ? "not near" : n->rssi >= -60 ? "strong" : n->rssi >= -72 ? "fair" : "weak";
		text_show(r->label, sizeof(r->label), n->ssid);
		if (v.state == NS_ON && !strcmp(v.ssid, n->ssid))
			snprintf(r->value, sizeof(r->value), "on it, %s", how);
		else if (n->auth == WA_OLD || n->auth == WA_COMPANY)
			snprintf(r->value, sizeof(r->value), "can't be used");
		else
			snprintf(r->value, sizeof(r->value), "%s%s", n->kept ? "kept, " : n->auth == WA_OPEN ? "open, " : "", how);
	}
}
static void pw_typed(const char *t, void *c)
{
	(void)c;
	if (!net_pw_ok(t))
		ui_toast("A Wi-Fi password has 8 to 63 letters");
	else
		net_join(ssid, t);
}
static void ask_pw(void)
{
	ui_edit_hint("The network's password, big and small letters as they are. It is kept on the T-Deck");
	ui_edit_verb("Join");
	ui_edit_text(title, "", 63, ED_TEXT, pw_typed, NULL);
}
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
		ui_toast("Forgotten");
	}
}
static void wf_act(void *c, int i)
{
	(void)c;
	static const char *const ways[] = { "Join it", "Another password", "Forget it" };
	if (i == WF_ON) {
		net_set(!wf_is_on());
	} else if (i == WF_NETS + nnets) {
		net_look();
	} else if (i >= WF_NETS && i < WF_NETS + nnets) {
		const net_seen_t *n = &nets[i - WF_NETS];
		snprintf(ssid, sizeof(ssid), "%s", n->ssid);
		text_show(title, sizeof(title), ssid);
		if (n->kept)
			ui_pick(title, ways, 3, 0, kept_do, NULL);
		else if (n->auth == WA_OLD)
			ui_toast("Its protection is from before 2006: easily broken");
		else if (n->auth == WA_COMPANY)
			ui_toast("It wants a user name for each: not done here");
		else if (n->auth == WA_OPEN || n->auth == WA_OPEN_SAFE)
			ui_confirm("It has no password: anybody can be on it, and read and write on the board. Join it?", "Join it", join_open, NULL);
		else
			ask_pw();
	}
}
static void wf_header(void *c, int *y)
{
	(void)c;
	*y += 12 * g_wrap(&F6, SIDE, *y, WIDE, 3, "For Tropo Chat, and for the time where the GPS has none. The phone app has a Wi-Fi of its own.", th.dim) + 4;
}
static void wf_enter(screen_t *s)
{
	(void)s;
	net_shown(true);
}
static const char *wf_verb(void *c, int i)
{
	(void)c;
	return i == WF_ON ? wf_is_on() ? UI_TURN_OFF : UI_TURN_ON : i == WF_NOW ? NULL : i == WF_NETS + nnets ? "Look" : nets[i - WF_NETS].kept ? UI_OPEN : "Join";
}
void scr_wifi_open(void)
{
	list_init(&wf, "Wi-Fi", wf_count, wf_row, wf_act, NULL);
	nnets = 0;
	nets_of = UINT32_MAX;
	wf.header = wf_header;
	wf.verb = wf_verb;
	wf.s.enter = wf_enter;
	list_open(&wf);
}

// ---- From the main loop ---------------------------------------------------------------------------------------------------
void scr_chat_poll(void)
{
	static bool page;
	static uint32_t held;
	chat_post_t p;
	net_poll();
	if (page && ui_top() != &wf.s)
		net_shown(false);
	page = ui_top() == &wf.s;
	if (packing) {
		uint8_t *jpg = NULL;
		uint32_t n = 0;
		uint16_t w = 0, h = 0;
		const int s = pics_packed(&jpg, &n, &w, &h);
		if (s != PACK_GOING)
			packing = false;
		if (s == PACK_DONE && chat_post(with_text, jpg, n, w, h))
			said();
		else if (s != PACK_GOING)
			ui_toast(s == PACK_DONE ? "There is no room for that photo" : "That photo can't be read");
		free(jpg);
	}
	if (ui_top() == &board || ui_top() == &one)
		held = hw_ms() | 1u;
	else if (held && hw_ms() - held > 60000u) {	// nobody has looked at one for a minute
		pics_let_go();
		held = 0;
	}
	static bool dark;
	if (dark && !ui_out() && ui_top() == &board)
		chat_read();			// what came to the board while the screen was out is seen now
	dark = ui_out();
	if (chatting_poll(ui_top() == &board && !dark, &p)) {
		ui_wake();
		char who[2 * CHAT_NAME + 2], text[40];
		chat_by(who, sizeof(who), &p);
		chat_brief(text, sizeof(text), &p);
		ui_toast("%s: %s", who, text);
		if (S.beep_msg)
			hw_beep(1200, 120);
	}
}
