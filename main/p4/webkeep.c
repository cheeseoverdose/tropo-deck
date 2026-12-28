// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "webkeep.h"
#include "p4app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

web_cfg_t WEB = { .version = 1, .no_popups = 1, .no_ads = 1, .size = 2 };
#define URL_MOST 1000			// letters of an address, and of a title, that are kept
#define TITLE_MOST 120
static const int most[KEPT_N] = { 100, 200, 12 };
static const char *const file[KEPT_N] = { "marks", "past", "tabs" };
static web_kept_t *kept[KEPT_N];
static int n[KEPT_N];
static bool loaded;

// What is to be written: the screens put it together, and the files' task writes it, which may take a while
static struct { char *text; size_t len; } todo[KEPT_N];
static uint32_t dirty_ms[KEPT_N];	// since when it has to be written, 0: it hasn't

static bool path_of(int which, char *p, size_t max, const char *ext)
{
	const char *const root = hw_flash_root();
	if (!root)
		return false;
	snprintf(p, max, "%s/web", root);
	(void)mkdir(p, 0777);
	snprintf(p, max, "%s/web/%s%s", root, file[which], ext);
	return true;
}

static bool write_work(void)		// the files' task
{
	for (int i = 0; i < KEPT_N; i++) {
		app_lock();
		char *const t = todo[i].text;
		const size_t len = todo[i].len;
		todo[i].text = NULL;
		app_unlock();
		if (!t)
			continue;
		char p[80], q[80];
		if (path_of(i, p, sizeof(p), "") && path_of(i, q, sizeof(q), ".new")) {
			FILE *const f = len ? fopen(q, "wb") : NULL;
			const bool ok = f && fwrite(t, 1, len, f) == len;
			if (f && fclose(f) == 0 && ok) {
				(void)unlink(p);
				(void)rename(q, p);
			} else {
				(void)unlink(len ? q : p);
			}
		}
		free(t);
		return true;
	}
	return false;
}

static void put_together(int which)
{
	size_t len = 0, at = 0;
	for (int i = 0; i < n[which]; i++)
		len += strlen(kept[which][i].url) + strlen(kept[which][i].title) + 16;
	char *const t = malloc(len + 1);
	if (!t)
		return;
	for (int i = 0; i < n[which]; i++)
		at += (size_t)sprintf(t + at, "%lu\t%s\t%s\n", (unsigned long)kept[which][i].when, kept[which][i].url, kept[which][i].title);
	app_lock();
	free(todo[which].text);
	todo[which].text = t;
	todo[which].len = at;
	app_unlock();
}
static void changed(int which) { dirty_ms[which] = dirty_ms[which] ? dirty_ms[which] : ms_mark(hw_ms()); }
void webkeep_poll(void)			// (not at each step: those that are looked at one after another go together)
{
	for (int i = 0; i < KEPT_N; i++)
		if (dirty_ms[i] && hw_ms() - dirty_ms[i] > (i == KEPT_MARKS ? 500u : 15000u)) {
			dirty_ms[i] = 0;
			put_together(i);
		}
}

static char *line_of(const char *s, size_t max)		// as it can be in a line: nothing that ends one or parts it
{
	size_t k = strlen(s);
	if (k > max) {
		k = max;
		while (k && ((unsigned char)s[k] & 0xC0) == 0x80)	// (not in the middle of a letter)
			k--;
	}
	char *const t = malloc(k + 1);
	if (!t)
		return NULL;
	for (size_t i = 0; i < k; i++)
		t[i] = (unsigned char)s[i] < ' ' ? ' ' : s[i];
	t[k] = 0;
	return t;
}

static bool put_in(int which, int at, const char *url, const char *title, uint32_t when)
{
	if (!url[0] || strlen(url) > URL_MOST)
		return false;
	web_kept_t e = { .url = line_of(url, URL_MOST), .title = line_of(title, TITLE_MOST), .when = when };
	web_kept_t *const k = e.url && e.title ? realloc(kept[which], (size_t)(n[which] + 1) * sizeof(*k)) : NULL;
	if (!k) {
		free(e.url);
		free(e.title);
		return false;
	}
	kept[which] = k;
	memmove(&k[at + 1], &k[at], (size_t)(n[which] - at) * sizeof(*k));
	k[at] = e;
	n[which]++;
	return true;
}
static void take_out(int which, int i)
{
	free(kept[which][i].url);
	free(kept[which][i].title);
	n[which]--;
	memmove(&kept[which][i], &kept[which][i + 1], (size_t)(n[which] - i) * sizeof(web_kept_t));
}

static void read_in(int which)
{
	char p[80];
	struct stat st;
	if (!path_of(which, p, sizeof(p), "") || stat(p, &st) != 0 || st.st_size <= 0 || st.st_size > 512 << 10)
		return;
	FILE *const f = fopen(p, "rb");
	char *const t = f ? malloc((size_t)st.st_size + 1) : NULL;
	if (t) {
		const size_t len = fread(t, 1, (size_t)st.st_size, f);
		t[len] = 0;
		for (char *l = t, *e; *l && n[which] < most[which]; l = e) {
			e = l + strcspn(l, "\n");
			if (*e)
				*e++ = 0;
			char *const u = strchr(l, '\t'), *const w = u ? strchr(u + 1, '\t') : NULL;
			if (!w)
				continue;
			*u = *w = 0;
			if (!strncmp(u + 1, "http://", 7) || !strncmp(u + 1, "https://", 8))
				(void)put_in(which, n[which], u + 1, w + 1, (uint32_t)strtoul(l, NULL, 10));
		}
		free(t);
	}
	if (f)
		fclose(f);
}

void webkeep_load(void)
{
	web_cfg_t c;
	uint8_t first = 1;
	if (loaded)
		return;
	loaded = true;
	if (hw_kv_get("web", &c, sizeof(c)) && c.version == 1 && c.light < WEB_LIGHT_N && c.size < WEB_SIZES && c.search < WEB_SEARCHES)
		WEB = c;
	for (int i = 0; i < KEPT_N; i++)
		read_in(i);
	if (!hw_kv_get("webfirst", &first, 1) || first) {	// some to begin with. They can be read without a script
		webkeep_add(KEPT_MARKS, "https://www.rnz.co.nz/news", "RNZ News");
		webkeep_add(KEPT_MARKS, "https://www.nzart.org.nz/", "NZART");
		webkeep_add(KEPT_MARKS, "https://en.wikipedia.org/", "Wikipedia");
		first = 0;
		hw_kv_set("webfirst", &first, 1);
	}
	photo_also(write_work);
}
void webkeep_cfg_save(void) { hw_kv_set("web", &WEB, sizeof(WEB)); }

int webkeep_n(int which) { return n[which]; }
const web_kept_t *webkeep_at(int which, int i) { return i >= 0 && i < n[which] ? &kept[which][i] : NULL; }
int webkeep_find(int which, const char *url)
{
	for (int i = 0; i < n[which]; i++)
		if (!strcmp(kept[which][i].url, url))
			return i;
	return -1;
}
void webkeep_add(int which, const char *url, const char *title)
{
	const int was = webkeep_find(which, url);
	if (was >= 0) {
		if (which == KEPT_MARKS)
			return;
		take_out(which, was);
	}
	if (which == KEPT_MARKS ? n[which] >= most[which] : false)
		return;
	(void)put_in(which, which == KEPT_PAST ? 0 : n[which], url, title, app_time());
	while (n[which] > most[which])
		take_out(which, n[which] - 1);
	changed(which);
}
void webkeep_name(int which, int i, const char *title)
{
	if (i < 0 || i >= n[which] || !strcmp(kept[which][i].title, title))
		return;
	char *const t = line_of(title, TITLE_MOST);
	if (!t)
		return;
	free(kept[which][i].title);
	kept[which][i].title = t;
	changed(which);
}
void webkeep_drop(int which, int i)
{
	if (i < 0 || i >= n[which])
		return;
	take_out(which, i);
	changed(which);
}
void webkeep_clear(int which)
{
	while (n[which])
		take_out(which, n[which] - 1);
	dirty_ms[which] = 0;
	put_together(which);		// (at once: there is nothing left of it a moment from now)
}
