// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "chatting.h"
#include "app.h"
#include "chatnet.h"
#include "letters.h"
#include "net.h"
#include "navigate/nav_nz.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define FROM_1970 946684800u		// to 2000, where app_time begins
#define IN_FLASH 8			// so many photos are kept without a card

const char chat_about[] = "A message board shared by every Tropo device on the same Wi-Fi: Pi, tablet, P4, T-Deck and T-Beam. What you post, photos too, "
			  "shows on all of them with your name, and anyone with one can read it. It needs no radio and no internet.";

static uint32_t unix_now(void)
{
	const uint32_t t = app_time();
	return t ? t + FROM_1970 : 0;
}

#if !KD_TBEAM1W
// On the card, or without one a few in the radio's own flash
bool chat_photo_where(uint64_t id, char *path, size_t n)
{
	static const char *made;		// (its folder is there)
	const char *r = hw_sd_ok() ? hw_sd_root() : hw_flash_root();
	const int k = r ? snprintf(path, n, "%s/chat", r) : -1;
	if (k < 0 || (size_t)k >= n)
		return false;
	if (made != r)
		mkdir(path, 0775);
	made = r;
	const int m = snprintf(path, n, "%s/chat/%016llx.jpg", r, (unsigned long long)id);
	return m > 0 && (size_t)m < n;
}
#endif

void chatting_start(void)
{
	chat_cfg_t c = { .dir = hw_flash_root(), .kind = KD_TBEAM1W ? CHAT_TBEAM : CHAT_TDECK, .time = unix_now };
#if !KD_TBEAM1W				// (a T-Beam's screen can't show a photo: it keeps none)
	c.photo = chat_photo_where;
#endif
	chatnet_start(&c, net_up);
#if !KD_TBEAM1W
	chat_card(hw_sd_ok() ? CHAT_KEEP : IN_FLASH);
#endif
}

bool chatting_poll(bool shown, chat_post_t *news)
{
	static bool begun;
	static uint64_t seen;
	static uint32_t serial;
	if (begun && serial == chat_serial())
		return false;
	serial = chat_serial();
	ui_dirty_from_task();
	const bool is = chat_newest(news), new = begun && is && news->id != seen;	// (what was there at the start isn't)
	if (is)
		seen = news->id;
	begun = true;
	if (shown)
		chat_read();
	return new && !shown;
}

void chat_by(char *b, size_t n, const chat_post_t *p)
{
	if (!text_show(b, n, p->who)) {
		snprintf(b, n, "%s", chat_kind(p->kind));
		if (b[0] >= 'a' && b[0] <= 'z')
			b[0] = (char)(b[0] - 32);
	}
	for (; *b; b++)
		*b = *b == '\n' ? ' ' : *b;
}

void chat_when(char *b, size_t n, const chat_post_t *p)
{
	static const char *const week[7] = { "Sat", "Sun", "Mon", "Tue", "Wed", "Thu", "Fri" };	// (2000 began on a Saturday)
	static const char *const month[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
	const uint32_t t = p->t > FROM_1970 ? p->t - FROM_1970 : 0, now = app_time();
	b[0] = 0;
	if (!t || p->flags & CHAT_GUESS)
		return;
	const int64_t l = (int64_t)t + nav_nz_utc_q(t) * 900, ln = (int64_t)now + nav_nz_utc_q(now) * 900;
	const int32_t day = (int32_t)(l / 86400), ago = (int32_t)(ln / 86400) - day;
	const int s = (int)(l % 86400);
	if (now && ago == 0) {
		snprintf(b, n, "%02d:%02d", s / 3600, s / 60 % 60);
	} else if (now && ago > 0 && ago < 7) {
		snprintf(b, n, "%s %02d:%02d", week[day % 7], s / 3600, s / 60 % 60);
	} else {				// days since 1 March 2000 into a date
		const int32_t d = day - 60, era = (d >= 0 ? d : d - 146096) / 146097, doe = d - era * 146097;
		const int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
		snprintf(b, n, "%ld %s", (long)(doy - (153 * mp + 2) / 5 + 1), month[mp < 10 ? mp + 2 : mp - 10]);
	}
}

void chat_brief(char *b, size_t n, const chat_post_t *p)
{
	char u[128];			// (whole letters of it: text_show takes what is cut in the middle for no letter)
	size_t k = strlen(p->text);
	if (k > sizeof(u) - 1)
		for (k = sizeof(u) - 1; k && (p->text[k] & 0xC0) == 0x80;)
			k--;
	memcpy(u, p->text, k);
	u[k] = 0;
	if (!text_show(b, n, u))
		snprintf(b, n, "%s", p->bytes ? "A photo" : "");
	for (; *b; b++)
		*b = *b == '\n' ? ' ' : *b;
}

void chat_here(char *b, size_t n)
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
		text_show(name, sizeof(name), t[i].name);
		at += (size_t)snprintf(b + at, n - at, "%s%s%s%s%s", at ? ", " : "", t[i].kind == CHAT_PI || t[i].kind == CHAT_TABLET ? "the " : "a ",
				       chat_kind(t[i].kind), name[0] ? " " : "", name);
		if (more > 1 && at < n)
			at += (size_t)snprintf(b + at, n - at, " and %d more like it", more - 1);
	}
}
