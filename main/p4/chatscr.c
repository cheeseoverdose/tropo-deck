// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo Chat's board (../chat.h), a page under Messages: a few words that say what it is, who is on this Wi-Fi with one, and what has
// been written on it, the newest first. Its photos are kept in chat/ on the card, or a few in the radio's own flash without one, until
// their messages go; one that is wanted for longer is put with the P4's other photos
#include "p4app.h"
#include "wifi.h"
#include "../chatnet.h"
#include "navigate/nav_nz.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define FROM_1970 946684800u		// to 2000, where app_time begins
#define FOOT 96
#define IN_FLASH 8			// so many photos are kept without a card
enum { C_WIFI = 1, C_NAME, C_WRITE, C_PHOTO, C_PIC, C_MINE };

static uint32_t unix_now(void)
{
	const uint32_t t = app_time();
	return t ? t + FROM_1970 : 0;
}

// ---- Where its photos are -------------------------------------------------------------------------------------------
static photo_id_t pic_of(uint64_t id)
{
	photo_id_t p = { .came = PHOTO_CHAT };
	snprintf(p.name, sizeof(p.name), "%016llx.jpg", (unsigned long long)id);
	return p;
}

static bool photo_at(uint64_t id, char *path, size_t n)
{
	static char made[16];			// (its folder is there,
	static uint32_t made_on;		// ... on this card)
	sd_info_t card;
	hw_sd_info(&card, false);
	const char *r = hw_sd_ok() ? hw_sd_root() : hw_flash_root();
	const int k = r ? snprintf(path, n, "%s/chat", r) : -1;
	if (k < 0 || (size_t)k >= n)
		return false;
	if (strcmp(made, r) || made_on != card.gen) {
		mkdir(path, 0775);
		made_on = card.gen;
		snprintf(made, sizeof(made), "%s", r);
	}
	const int m = snprintf(path, n, "%s/chat/%016llx.jpg", r, (unsigned long long)id);
	return m > 0 && (size_t)m < n;
}

static bool on_net(void)			// (its own task asks)
{
	net_view_t v;
	net_view(&v);
	return v.state == NS_ON && v.mode != NET_OFF;
}

// ---- One with a photo: that is packed first, by the photos' task ---------------------------------------------------------
static struct { volatile bool on, bad; photo_id_t id; char text[2 * CHAT_TEXT]; } job;
static bool pack_work(void)
{
	size_t n = 0;
	int w = 0, h = 0;
	if (!job.on)
		return false;
	uint8_t *jpg = photo_jpeg(&job.id, CHAT_PHOTO, CHAT_SIDE, &n, &w, &h);
	job.bad = !jpg || !chat_post(job.text, jpg, (uint32_t)n, (uint16_t)w, (uint16_t)h);
	free(jpg);
	job.on = false;
	ui_dirty_from_task();
	return true;
}

// ---- Writing one ------------------------------------------------------------------------------------------------------
static scr_t board;
static photo_id_t with;				// the photo that goes with it; name "": none
static void write_one(const char *begun);
static void posted(const char *s, void *c)
{
	(void)c;
	char u[2 * CHAT_TEXT];
	d_to_utf8(u, sizeof(u), s);
	board.scroll = 0;
	if (with.name[0]) {
		if (job.on) {			// (what was written with it isn't thrown away for that)
			static char again[401];
			snprintf(again, sizeof(again), "%s", s);
			ui_toast("The last photo is being packed still");
			write_one(again);
			return;
		}
		job.id = with;
		snprintf(job.text, sizeof(job.text), "%s", u);
		job.bad = false;
		job.on = true;
		photo_poke();
		with.name[0] = 0;
	} else if (u[0] && !chat_post(u, NULL, 0, 0, 0)) {
		ui_toast("It couldn't be put on the board");
	}
	ui_dirty();
}
static void write_one(const char *begun)
{
	ui_edit_text(with.name[0] ? "With the photo" : "To everyone here", with.name[0] ? "Something to go with it, or nothing" : NULL, begun, 400, ED_TEXT,
		     "Post", posted, NULL);
}

static void named(const char *s, void *c)
{
	char u[2 * CHAT_NAME + 2];
	d_to_utf8(u, sizeof(u), s);
	chat_set_name(u);
	if (c)					// (it was asked for on the way to writing one)
		write_one("");
	ui_dirty();
}
static void ask_name(bool then_write)
{
	char u[CHAT_NAME + 1], b[CHAT_NAME + 1];
	chat_name(u, sizeof(u));
	d_from_utf8(b, sizeof(b), (const uint8_t *)u, (int)strlen(u));
	ui_edit_text("Your name", "It goes with what you post", b, CHAT_NAME, ED_TEXT, then_write ? "Next" : "Save", named, then_write ? &board : NULL);
}
static void begin(void)				// the first time it asks whose name is to go with it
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

static void chosen(const photo_id_t *id)
{
	with = *id;
	ui_pop_to(&board);
	begin();
}
void chat_with(const photo_id_t *id)		// a photo from its own page
{
	with = *id;
	ui_go(&scr_msgs);
	scr_chat_open();
	begin();
}

// ---- One of its own taken down --------------------------------------------------------------------------------------------
static scr_t one;				// (the page with a photo by itself)
static uint64_t to_go;
static void take_down(void *c)
{
	(void)c;
	if (!chat_down(to_go))
		ui_toast("It isn't there any more");
	if (ui_top() == &one)
		ui_pop();
	ui_dirty();
}
static void ask_down(uint64_t id)
{
	to_go = id;
	ui_confirm("Take this message down? It goes from every device.", "Take it down", true, take_down, NULL);
}

// ---- A photo by itself ------------------------------------------------------------------------------------------------
static uint64_t one_id;
typedef struct { int x, y, w, h; } room_t;
static void put_photo(void *ctx, const uint16_t *px, int w, int h)
{
	const room_t *r = ctx;
	d_image(r->x + (r->w - w) / 2, r->y + (r->h - h) / 2, w, h, px, w);
	if (th_night)
		d_redden(r->x + (r->w - w) / 2, r->y + (r->h - h) / 2, w, h, RED_PHOTO);
}
static void one_draw(scr_t *s)
{
	(void)s;
	room_t r;
	const photo_id_t id = pic_of(one_id);
	ui_body(&r.x, &r.y, &r.w, &r.h);
	d_fill(r.x, r.y, r.w, r.h, 0);
	photo_view(&id, r.w, r.h, 0);
	if (photo_view_draw(put_photo, &r) == PIC_NONE)
		d_text_c(&f28, r.x + r.w / 2, r.y + r.h / 2, "It isn't here any more", RGB(210, 216, 212));
}
static void one_tick(scr_t *s)
{
	(void)s;
	static uint32_t seen;
	if (photo_serial() != seen) {
		seen = photo_serial();
		ui_dirty();
	}
}
static void one_close(scr_t *s)
{
	(void)s;
	photo_view(NULL, 0, 0, 0);
}
static void one_tap(scr_t *s, int id, int arg)	// put with the P4's own photos; or one of its own messages taken down
{
	(void)s;
	(void)arg;
	char from[200], to[200], name[INBOX_NAME + 1];
	chat_post_t p;
	if (id == UI_ACT1)
		ask_down(one_id);
	if (id != UI_ACT0)
		return;
	uint32_t t = 0;
	for (int i = 0; chat_get(i, &p); i++)
		if (p.id == one_id && !(p.flags & CHAT_GUESS) && p.t > FROM_1970)
			t = p.t - FROM_1970;
	const time_t l = (time_t)t + FROM_1970 + nav_nz_utc_q(t) * 900;
	struct tm d;
	gmtime_r(&l, &d);
	if (t)
		snprintf(name, sizeof(name), "chat-%04d%02d%02d-%02d%02d%02d.jpg", d.tm_year + 1900, d.tm_mon + 1, d.tm_mday, d.tm_hour, d.tm_min, d.tm_sec);
	else
		snprintf(name, sizeof(name), "chat-%08lx.jpg", (unsigned long)one_id);
	FILE *f = chat_photo_path(one_id, from, sizeof(from)) ? fopen(from, "rb") : NULL;
	uint8_t *b = f ? malloc(CHAT_PHOTO) : NULL;
	const size_t n = b ? fread(b, 1, CHAT_PHOTO, f) : 0;
	if (f)
		fclose(f);
	const bool ok = n && inbox_keep(hw_sd_ok() ? hw_sd_root() : hw_flash_root(), name, b, (uint32_t)n, to, sizeof(to));
	free(b);
	if (ok)
		photo_look();
	ui_toast(ok ? "It is with your photos now" : "It couldn't be kept");
}
static void open_photo(uint64_t id, bool own)
{
	one_id = id;
	one = (scr_t){ .title = "Photo", .draw = one_draw, .tick = one_tick, .close = one_close, .tap = one_tap, .flags = SCR_PLAIN | SCR_NOTABS,
		       .act = { IC_DOWNLOAD, own ? IC_TRASH : IC_NONE } };
	ui_push(&one);
}

// ---- The board ----------------------------------------------------------------------------------------------------------
static struct { uint64_t id; bool own; } shown[CHAT_KEEP];	// which message is where, as it was drawn last: more may have come since

static void letters(char *b, size_t n, const char *utf8) { d_from_utf8(b, n, (const uint8_t *)utf8, (int)strlen(utf8)); }

static void post_when(char *b, size_t n, const chat_post_t *p)
{
	const uint32_t t = p->t > FROM_1970 ? p->t - FROM_1970 : 0;
	b[0] = 0;
	if (t && !(p->flags & CHAT_GUESS))
		fmt_when(b, (int)n, t + (uint32_t)(nav_nz_utc_q(t) * 900));
	if (!strncmp(b, "Today ", 6))
		memmove(b, b + 6, strlen(b + 6) + 1);
}

static void one_post(const chat_post_t *p, int i)
{
	static char text[2 * CHAT_TEXT];		// (the screens' task's alone)
	char who[2 * CHAT_NAME + 2], on[24], when[32];
	const bool own = p->flags & CHAT_MINE;
	const int in = 20, w = UI_W - 2 * in, ph = !p->bytes ? 0 : p->h * w / (p->w ? p->w : 1) > 420 ? 420 : p->h * w / (p->w ? p->w : 1);
	letters(text, sizeof(text), p->text);
	letters(who, sizeof(who), p->who);
	snprintf(on, sizeof(on), "%s", own ? "this P4" : chat_kind(p->kind));
	post_when(when, sizeof(when), p);
	if (!who[0]) {				// nobody's name: what it was written on
		snprintf(who, sizeof(who), "%c%s", on[0] >= 'a' && on[0] <= 'z' ? on[0] - 32 : on[0], on + 1);
		on[0] = 0;
	}
	const int th_ = text[0] ? d_wrap(&f28, 0, 0, w, text, 0, 0, false, false) : 0;
	const int h = 14 + f24.line + (ph ? ph + 10 : 0) + (th_ ? th_ + 6 : 0) + 14, y = ui_y();
	ui_cut(y);
	if (ui_visible(y, h)) {
		shown[i].id = p->id;
		shown[i].own = own;
		d_round(UI_SIDE, y, UI_W, h, 20, own && ui_down(C_MINE, i) ? th.press : own ? d_mix(th.card, th.acc, 5) : th.card);
		if (own)
			ui_zone(C_MINE, i, UI_SIDE, y, UI_W, h, 0);
		int x = UI_SIDE + in, at = y + 14;
		const int right = x + w - d_textw(&f24, when);
		d_text(&f24, right, at, when, th.dim);
		const int nw = d_textw(&f24, who), room = right - x - 16;
		d_text_fit(&f24, x, at, nw < room ? nw + 2 : room, who, th_night ? th.fg : th.acc);
		if (on[0] && nw + 20 < room)
			d_text_fit(&f24, x + nw + 14, at, room - nw - 14, on, th.dim);
		at += f24.line + (ph || th_ ? 4 : 0);
		if (ph) {
			const photo_id_t id = pic_of(p->id);
			room_t r = { x, at, w, ph };
			const bool here = chat_photo_here(p->id);
			const int got = here ? photo_thumb(&id, w, ph, true, put_photo, &r) : PIC_COMING;
			if (got != PIC_HERE) {
				d_fill(x, at, w, ph, th.panel);
				d_icon(IC_PHOTO, 64, x + w / 2 - 32, at + ph / 2 - 48, th.dim);
				d_text_c(&f24, x + w / 2, at + ph / 2 + 22, got == PIC_NONE ? "It can't be shown" : here ? "" : "The photo is on its way", th.dim);
			}
			ui_corners(x, at, w, ph, 12, own ? d_mix(th.card, th.acc, 5) : th.card);
			if (here)
				ui_zone(C_PIC, i, x, at, w, ph, 0);
			at += ph + 6;
		}
		if (th_)
			d_wrap(&f28, x, at, w, text, th.fg, 0, false, true);
	}
	ui_space(h + 10);
}

static void who_is_here(char *b, size_t n)
{
	chat_there_t t[12];
	const int k = chat_there(t, 12);
	size_t at = 0;
	b[0] = 0;
	for (int i = 0; i < k && at < n; i++) {
		int more = 1;
		while (i + 1 < k && t[i + 1].kind == t[i].kind && !t[i].name[0] && !t[i + 1].name[0]) {
			more++;
			i++;
		}
		char name[2 * CHAT_NAME + 2];
		letters(name, sizeof(name), t[i].name);
		at += (size_t)snprintf(b + at, n - at, "%s%s%s%s%s", at ? ", " : "", t[i].kind == CHAT_PI || t[i].kind == CHAT_TABLET ? "the " : "a ",
				       chat_kind(t[i].kind), name[0] ? " " : "", name);
		if (more > 1 && at < n)
			at += (size_t)snprintf(b + at, n - at, " and %d more like it", more - 1);
	}
}

static void ch_draw(scr_t *s)
{
	(void)s;
	char b[240], u[CHAT_NAME + 1], name[2 * CHAT_NAME + 2];
	ui_note("A message board shared by every Tropo device on the same Wi-Fi: Pi, tablet, P4, T-Deck and T-Beam. What you post, photos too, shows on all "
		"of them with your name, and anyone with one can read it. It needs no radio and no internet.");
	ui_card();
	if (!chat_on()) {
		net_line(b, sizeof(b));
		ui_row(C_WIFI, 0, &(row_t){ .icon = IC_WIFI, .label = "Not on a Wi-Fi", .sub = !strcmp(b, "Off") ? "It is off. Tap to turn it on" : b, .flags = R_NEXT | R_WARN });
	} else {
		who_is_here(b, sizeof(b));
		ui_row(C_WIFI, 0, &(row_t){ .icon = IC_WIFI, .label = b[0] ? "Here now" : "Nobody else is here now", .sub = b[0] ? b : "What you post waits for them",
					    .flags = R_STILL });
	}
	letters(name, sizeof(name), chat_name(u, sizeof(u)) ? u : "");
	ui_row(C_NAME, 0, &(row_t){ .icon = IC_EDIT, .label = "Your name", .value = name[0] ? name : "None yet", .flags = R_NEXT });
	ui_card_end();
	ui_space(14);
	if (job.on)
		ui_note("Packing the photo. It goes on the board in a moment.");
	else if (job.bad)
		ui_note("That photo couldn't be put on the board.");
	const int n = chat_count();
	chat_post_t *p = malloc(sizeof(*p));
	for (int i = n - 1; p && i >= 0; i--)
		if (chat_get(i, p))
			one_post(p, i);
	free(p);
	if (!n)
		ui_para("Nothing on the board yet.");
	else if (!hw_sd_ok())
		ui_note("There is no microSD card, so only the newest photos are kept here.");
}

static void ch_foot(scr_t *s, int y)
{
	(void)s;
	const int x = UI_SIDE, w = UI_W - 82;
	d_round(x, y + 14, w, 68, 34, ui_down(C_WRITE, 0) ? th.press : th.card);
	d_frame(x, y + 14, w, 68, 34, 2, th.line);
	d_text(&f28, x + 28, y + 30, "Message to everyone", th.dim);
	ui_zone(C_WRITE, 0, x, y, w, FOOT, 0);
	const int bx = x + w + 12;
	d_disc((float)bx + 36, (float)y + 48, 34, ui_down(C_PHOTO, 0) ? th.press : th.card);
	d_icon(IC_CAMERA, 48, bx + 12, y + 24, th_night ? th.fg : th.acc);
	ui_zone(C_PHOTO, 0, bx - 4, y, 82, FOOT, 0);
}

static void ch_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case C_WIFI: scr_wifi_open(); break;
	case C_NAME: ask_name(false); break;
	case C_WRITE:
		with.name[0] = 0;
		begin();
		break;
	case C_PHOTO: scr_photos_pick("Which photo?", chosen); break;
	case C_PIC:
		open_photo(shown[arg].id, shown[arg].own);
		break;
	case C_MINE:
		ask_down(shown[arg].id);
		break;
	default: break;
	}
}

static bool ch_key(scr_t *s, const hw_key_t *k)	// typing begins one
{
	(void)s;
	const char *t = ui_types(k);
	if (t) {
		with.name[0] = 0;
		write_one(t);
	}
	return t != NULL;
}

static void ch_tick(scr_t *s)
{
	(void)s;
	static uint32_t t, seen, photos;
	if (chat_serial() != seen || photo_serial() != photos || hw_ms() - t > 5000u) {
		seen = chat_serial();
		photos = photo_serial();
		t = hw_ms();
		chat_read();
		ui_dirty();
	}
	net_use();				// (the Wi-Fi isn't put to rest while it is looked at)
}

static void ch_show(scr_t *s)
{
	(void)s;
	chat_look();
	chat_read();
}

static scr_t board = { .title = "Tropo Chat", .draw = ch_draw, .tap = ch_tap, .tick = ch_tick, .show = ch_show, .foot_h = FOOT, .foot = ch_foot, .key = ch_key };
void scr_chat_open(void)
{
	if (ui_top() == &board)
		return;
	job.bad = false;
	board.scroll = 0;
	ui_push(&board);
}

void chat_line(char *b, size_t n, int *unread)	// for its row in Messages: the newest on it, or what it is
{
	chat_post_t p;
	*unread = chat_unread();
	const int k = chat_count();
	if (k && chat_get(k - 1, &p)) {
		char who[2 * CHAT_NAME + 2], text[120];
		letters(who, sizeof(who), p.flags & CHAT_MINE ? "You" : p.who[0] ? p.who : chat_kind(p.kind));
		p.text[100] = 0;
		letters(text, sizeof(text), p.text);
		for (char *c = text; *c; c++)
			*c = *c == '\n' ? ' ' : *c;
		snprintf(b, n, "%s: %s", who, text[0] ? text : "A photo");
	} else {
		snprintf(b, n, "Everyone on this Wi-Fi, no radio");
	}
}

// ---- Behind every screen --------------------------------------------------------------------------------------------------
void chat_boot(void)
{
	chatnet_start(&(chat_cfg_t){ .dir = hw_flash_root(), .kind = CHAT_P4, .time = unix_now, .photo = photo_at }, on_net);
	photo_also(pack_work);
	chat_card(hw_sd_ok() ? CHAT_KEEP : IN_FLASH);
}

static void open_board(void)
{
	ui_go(&scr_msgs);
	scr_chat_open();
}

void chat_poll(void)
{
	static bool begun, card;
	static uint64_t seen;
	static uint32_t serial;
	if (!begun || card != hw_sd_ok()) {
		card = hw_sd_ok();
		if (begun)
			chat_card(card ? CHAT_KEEP : IN_FLASH);
	}
	if (chatnet_busy())
		net_use();
	if (begun && serial == chat_serial())
		return;
	serial = chat_serial();
	chat_post_t p;
	const bool is = chat_newest(&p);
	const bool news = begun && is && p.id != seen;	// what was there at the start isn't
	if (is)
		seen = p.id;
	begun = true;
	if (!news || ui_shown(&board))
		return;
	char who[2 * CHAT_NAME + 2], text[120];
	letters(who, sizeof(who), p.who[0] ? p.who : "Tropo Chat");
	p.text[100] = 0;
	letters(text, sizeof(text), p.text);
	if (P4.buzz)
		hw_buzz(120);
	ui_banner(p.bytes ? IC_PHOTO : IC_MESSAGE, who, text[0] ? text : "A photo", open_board);
}
