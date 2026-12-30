// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "photo.h"
#include "webp.h"
#include "draw.h"
#include "jpgenc.h"
#include "../app.h"
#include "../companion.h"
#include "navigate/nav_nz.h"
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
static SemaphoreHandle_t mx;
#define LOCK() xSemaphoreTake(mx, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(mx)
#else
#define LOCK() ((void)0)
#define UNLOCK() ((void)0)
#endif

static uint32_t serial;
static void (*waker)(void);
uint32_t photo_serial(void) { return serial; }
static void wake(void)
{
	if (waker)
		waker();
}

// ---- Memory: a picture whole takes up to 3 MB in one piece ------------------------------------------------------------
static bool (*give)(void);
void photo_short(bool (*g)(void)) { give = g; }
#ifndef ESP_PLATFORM
size_t photo_try_room;			// for the tests: there is no larger piece than this (0: there is)
#endif
static void *piece(size_t n)
{
#ifndef ESP_PLATFORM
	void *p = photo_try_room && n > photo_try_room ? NULL : malloc(n);
	return p || !give || !give() || (photo_try_room && n > photo_try_room) ? p : malloc(n);
#else
	void *p = malloc(n);
	return p || !give || !give() ? p : malloc(n);
#endif
}

// ---- Files ---------------------------------------------------------------------------------------------------------
static const char *root(void) { return hw_sd_ok() ? hw_sd_root() : hw_flash_root(); }

bool photo_went_path(const char *name, char *p, size_t n)
{
	const char *r = hw_flash_root();
	const int k = r && name[0] && !strpbrk(name, "/\\") ? snprintf(p, n, "%s/sent/%s", r, name) : -1;
	return k > 0 && (size_t)k < n;
}

static bool path_of(const photo_id_t *id, char *p, size_t n)
{
	const char *r = root();
	if (id->came == PHOTO_WENT)
		return photo_went_path(id->name, p, n);
	if (id->came == PHOTO_CHAT) {
		const int k = r && id->name[0] ? snprintf(p, n, "%s/chat/%s", r, id->name) : -1;
		return k > 0 && (size_t)k < n;
	}
	if (id->came)
		return inbox_path(r, id->name, p, (unsigned)n);
	int k = r && id->name[0] ? snprintf(p, n, "%s/photos/%s", r, id->name) : -1;
	return k > 0 && (size_t)k < n;
}

typedef struct { FILE *f; uint32_t from, n; } part_t;	// some of a file
static size_t part_read(void *ctx, uint32_t at, uint8_t *b, size_t n)
{
	part_t *p = ctx;
	if (at >= p->n)
		return 0;
	if (n > p->n - at)
		n = p->n - at;
	if (fseek(p->f, (long)(p->from + at), SEEK_SET) != 0)
		return 0;
	return fread(b, 1, n, p->f);
}

static bool part_open(const photo_id_t *id, part_t *p)
{
	char path[200];
	long n;
	if (!path_of(id, path, sizeof(path)) || !(p->f = fopen(path, "rb")))
		return false;
	if (fseek(p->f, 0, SEEK_END) != 0 || (n = ftell(p->f)) < 0) {
		fclose(p->f);
		return false;
	}
	p->from = 0;
	p->n = (uint32_t)n;
	return true;
}

bool photo_same(const photo_id_t *a, const photo_id_t *b) { return a->came == b->came && strcmp(a->name, b->name) == 0; }

bool photo_is(const char *s)
{
	const char *d = strrchr(s, '.');
	return d && (!strcasecmp(d, ".jpg") || !strcasecmp(d, ".jpeg") || !strcasecmp(d, ".webp"));
}

// ---- Dates ---------------------------------------------------------------------------------------------------------
static uint32_t secs(int y, int mo, int d, int h, int mi, int s)	// since 2000, of a date in it
{
	static const uint16_t before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
	y -= 2000;
	int days = y * 365 + (y + 3) / 4 + before[mo - 1] + (mo > 2 && y % 4 == 0) + d - 1;	// (2000 to 2099)
	return (uint32_t)days * 86400u + (uint32_t)(h * 3600 + mi * 60 + s);
}

static bool date_ok(int y, int mo, int d, int h, int mi, int s)
{
	return y >= 2000 && y <= 2099 && mo >= 1 && mo <= 12 && d >= 1 && d <= 31 && h < 24 && mi < 60 && s <= 60;
}

static void date_of(uint32_t t, pic_info_t *i)
{
	int days = (int)(t / 86400u), s = (int)(t % 86400u), y = 2000, m = 1;
	while (y < 2099 && secs(y + 1, 1, 1, 0, 0, 0) / 86400u <= (uint32_t)days)
		y++;
	while (m < 12 && secs(y, m + 1, 1, 0, 0, 0) / 86400u <= (uint32_t)days)
		m++;
	i->year = (int16_t)y;
	i->mon = (uint8_t)m;
	i->day = (uint8_t)(days - (int)(secs(y, m, 1, 0, 0, 0) / 86400u) + 1);
	i->hour = (uint8_t)(s / 3600);
	i->min = (uint8_t)(s / 60 % 60);
	i->sec = (uint8_t)(s % 60);
}

// "20261223-174512" in a name, as this radio, and most phones and cameras, call a photo
static uint32_t date_in(const char *s)
{
	for (; *s; s++) {
		int v[14], k = 0;
		const char *p = s;
		for (; k < 14; p++) {
			if (*p >= '0' && *p <= '9')
				v[k++] = *p - '0';
			else if (k != 8 || p != s + 8 || !*p)
				break;
		}
		if (k < 14)
			continue;
		int y = v[0] * 1000 + v[1] * 100 + v[2] * 10 + v[3], mo = v[4] * 10 + v[5], d = v[6] * 10 + v[7];
		int h = v[8] * 10 + v[9], mi = v[10] * 10 + v[11], se = v[12] * 10 + v[13];
		if (date_ok(y, mo, d, h, mi, se))
			return secs(y, mo, d, h, mi, se);
	}
	return 0;
}

// ---- The list ------------------------------------------------------------------------------------------------------
static EXT_BSS photo_t list[PHOTOS_MAX];
static int nlist;
static bool scan_want, scanned, look_want;
static uint32_t gone;			// how many have been deleted: a listing begun before one was may still have it

int photo_count(void) { return nlist; }
bool photo_listing(void) { return scan_want || !scanned || look_want; }

bool photo_get(int i, photo_t *p)
{
	LOCK();
	bool ok = i >= 0 && i < nlist;
	if (ok)
		*p = list[i];
	UNLOCK();
	return ok;
}

static int find(const photo_id_t *id)	// locked
{
	for (int i = 0; i < nlist; i++)
		if (photo_same(&list[i].id, id))
			return i;
	return -1;
}
int photo_find(const photo_id_t *id)
{
	LOCK();
	int i = find(id);
	UNLOCK();
	return i;
}

void photo_look(void)
{
	scan_want = true;
	wake();
}

static int newer(const void *a, const void *b)
{
	const photo_t *p = a, *q = b;
	if (p->when != q->when)
		return p->when > q->when ? -1 : 1;
	int c = (int)strlen(q->id.name) - (int)strlen(p->id.name);	// in one second: -2 came after the one without
	if (!c)
		c = strcmp(q->id.name, p->id.name);
	return c ? c : (int)p->id.came - (int)q->id.came;
}

static int scan_dir(const char *dir, uint8_t came, photo_t *out, int n)
{
	char p[100];
	if (snprintf(p, sizeof(p), "%s/%s", root() ? root() : ".", dir) >= (int)sizeof(p))
		return n;
	DIR *d = opendir(p);
	if (!d)
		return n;
	struct dirent *e;
	while ((e = readdir(d))) {
		size_t len = strlen(e->d_name);
		if (e->d_name[0] == '.' || len >= sizeof(out->id.name) || !photo_is(e->d_name))
			continue;
		uint32_t when = date_in(e->d_name);
		int at = n;
		if (n == PHOTOS_MAX) {		// no room: in the place of the oldest, if that is older
			at = 0;
			for (int i = 1; i < n; i++)
				if (out[i].when < out[at].when)
					at = i;
			if (out[at].when >= when)
				continue;
		} else {
			n++;
		}
		memset(&out[at], 0, sizeof(out[at]));
		out[at].id.came = came;
		memcpy(out[at].id.name, e->d_name, len + 1);
		out[at].when = when;
	}
	closedir(d);
	return n;
}

static void thumbs_again(void);
static bool scan(void)
{
	if (!scan_want)
		return false;
	scan_want = false;
	photo_t *t = malloc(sizeof(photo_t) * PHOTOS_MAX);
	if (!t)
		return false;
	uint32_t was = gone;
	int n = scan_dir("photos", false, t, 0);
	n = scan_dir("inbox", true, t, n);
	LOCK();
	if (was != gone)
		scan_want = true;
	for (int i = 0; i < n; i++) {		// what is known of them already stays known. One that couldn't be read is looked into again:
		int k = find(&t[i].id);		// it may have been the card, that once
		if (k >= 0 && (list[k].ok || !list[k].known))
			t[i] = list[k];
	}
	qsort(t, (size_t)n, sizeof(*t), newer);
	memcpy(list, t, sizeof(*t) * (size_t)n);
	nlist = n;
	scanned = look_want = true;
	thumbs_again();
	serial++;
	UNLOCK();
	free(t);
	return true;
}

// What its file says of it
static void look_into(photo_t *p)
{
	part_t f;
	p->known = true;
	p->ok = false;
	if (!part_open(&p->id, &f))
		return;
	p->size = f.n;
	p->ok = pic_info(part_read, &f, &p->i) && p->i.plain && p->i.w <= PIC_SIDE_MAX && p->i.h <= PIC_SIDE_MAX;
	struct stat st;
	if (!p->when && p->i.year && date_ok(p->i.year, p->i.mon, p->i.day, p->i.hour, p->i.min, p->i.sec))
		p->when = secs(p->i.year, p->i.mon, p->i.day, p->i.hour, p->i.min, p->i.sec);
	else if (!p->when && fstat(fileno(f.f), &st) == 0 && st.st_mtime > 1767225600)	// a time since 2026: the clock was set
		p->when = (uint32_t)(st.st_mtime - 946684800) + (uint32_t)(nav_nz_utc_q((uint32_t)(st.st_mtime - 946684800)) * 900);
	fclose(f.f);
}

static bool look(void)			// into the newest one not looked into yet
{
	photo_t p;
	bool any = false;
	if (!look_want)
		return false;
	LOCK();
	for (int i = 0; i < nlist && !any; i++)
		if (!list[i].known) {
			p = list[i];
			any = true;
		}
	if (!any) {
		look_want = false;
		serial++;
	}
	UNLOCK();
	if (!any)
		return true;
	uint32_t was = p.when;
	look_into(&p);
	LOCK();
	int i = find(&p.id);
	if (i >= 0) {
		list[i] = p;
		if (p.when != was)
			qsort(list, (size_t)nlist, sizeof(list[0]), newer);
		serial++;
	}
	UNLOCK();
	return true;
}

#define NAME_CUT 38			// of a name that long, so much is in the line: it is enough to know it by
void photo_line(char *line, size_t n, const photo_id_t *id, const char *size)
{
	snprintf(line, n, "Photo %s%.*s, %s", id->came ? "inbox/" : "", NAME_CUT, id->name, size);
}

bool photo_of_line(const char *s, photo_id_t *id)
{
	char name[INBOX_NAME + 8];
	unsigned long size;
	if (strncmp(s, "Photo ", 6) == 0) {	// one of ours
		s += 6;
		bool came = strncmp(s, "inbox/", 6) == 0, there = false;
		s += came ? 6 : 0;
		const char *c = strstr(s, ", ");
		size_t n = c ? (size_t)(c - s) : 0;
		if (!n || n > NAME_CUT || c[2] < '0' || c[2] > '9')
			return false;
		LOCK();
		for (int i = 0; i < nlist && !there; i++)
			if (list[i].id.came == came && strncmp(list[i].id.name, s, n) == 0 && (n == NAME_CUT || !list[i].id.name[n])) {
				*id = list[i].id;
				there = true;
			}
		UNLOCK();
		if (there)
			return true;
		id->came = came;
		snprintf(id->name, sizeof(id->name), "%.*s", (int)n, s);
		return photo_is(id->name);
	}
	if (strncmp(s, "File ", 5) != 0)
		return false;
	s += 5;
	const char *c = strstr(s, ", ");
	size_t n = c ? (size_t)(c - s) : 0;
	if (!n || n >= sizeof(name) || sscanf(c, ", %lu B: inbox/", &size) != 1 || !strstr(c, " B: inbox/"))
		return false;
	memcpy(name, s, n);
	name[n] = 0;
	id->came = true;
	if (n < 28 && !photo_is(name))	// (28 is where the line cuts it: then it is known by its size as well)
		return false;
	bool ok = false;
	LOCK();
	for (int i = 0; i < 2 * nlist && !ok; i++) {	// one of that name; else one with a number before it
		const photo_t *p = &list[i % nlist];
		const char *b = p->id.name;
		if (!p->id.came || (p->known && p->size != size))
			continue;
		if (i >= nlist) {
			size_t k = 0;
			while (b[k] >= '0' && b[k] <= '9')
				k++;
			if (!k || k > 2 || b[k] != '-')
				continue;
			b += k + 1;
		}
		ok = strncmp(b, name, n) == 0 && (n == 28 || !b[n]);
		if (ok)
			*id = p->id;
	}
	UNLOCK();
	if (!ok && n < 28) {		// not listed yet, or deleted: which, its thumbnail will tell
		snprintf(id->name, sizeof(id->name), "%s", name);
		ok = true;
	}
	return ok;
}

FILE *photo_open(const photo_id_t *id, bool small, uint32_t *n)
{
	photo_t p;
	part_t f;
	if (!photo_get(photo_find(id), &p) || !part_open(id, &f))	// (only one of the list: a name can't lead anywhere else)
		return NULL;
	if (small && p.known && p.i.thumb_n && p.i.thumb_at + p.i.thumb_n <= f.n) {
		f.from = p.i.thumb_at;
		f.n = p.i.thumb_n;
	}
	if (fseek(f.f, (long)f.from, SEEK_SET) != 0) {
		fclose(f.f);
		return NULL;
	}
	*n = f.n;
	return f.f;
}

// ---- Taking one ----------------------------------------------------------------------------------------------------
static struct {
	int state;
	shot_t s;
	cam_frame_t f;
	photo_id_t id;
	char why[80];
	char who[PIC_WHO];
} shot;

bool photo_take(const shot_t *s)
{
	LOCK();
	bool ok = shot.state != SHOT_SAVING && hw_cam_hold(&shot.f);
	if (ok) {
		shot.state = SHOT_SAVING;
		shot.s = *s;
		char me[TL_CALL_LEN];
		app_mycall(me);
		snprintf(shot.who, sizeof(shot.who), "%s", me);
	}
	UNLOCK();
	if (ok)
		wake();
	return ok;
}

int photo_taken(photo_id_t *id, char *why, size_t n)
{
	LOCK();
	int s = shot.state;
	if (id)
		*id = shot.id;
	if (why && n)
		snprintf(why, n, "%s", s == SHOT_FAILED ? shot.why : "");
	UNLOCK();
	return s;
}

static void frame_row(const cam_frame_t *f, int y, uint8_t *o)
{
	const uint8_t *p = f->px + (size_t)(f->flip_y ? CAM_H - 1 - y : y) * CAM_W * 3 + (f->flip_x ? (CAM_W - 1) * 3 : 0);
	int step = f->flip_x ? -3 : 3, r = f->blue_first ? 2 : 0;
	for (int x = 0; x < CAM_W; x++, p += step, o += 3) {
		o[0] = p[r];
		o[1] = p[1];
		o[2] = p[2 - r];
	}
}
static void frame_rows(void *ctx, int y, int n, uint8_t *rgb)
{
	for (int i = 0; i < n; i++)
		frame_row(ctx, y + i, rgb + (size_t)i * CAM_W * 3);
}

typedef struct { const uint8_t *rgb; int w; } mem_pic_t;
static void mem_rows(void *ctx, int y, int n, uint8_t *rgb)
{
	const mem_pic_t *m = ctx;
	memcpy(rgb, m->rgb + (size_t)y * (size_t)m->w * 3, (size_t)n * (size_t)m->w * 3);
}

#define SMALL_W 256			// the small copy in a photo's file
#define SMALL_H 144
static bool small_copy(const cam_frame_t *f, uint8_t **out, size_t *n)
{
	uint8_t *rgb = malloc(SMALL_W * SMALL_H * 3), *row = malloc(CAM_W * 3);
	const pic_to_t to = { .w = SMALL_W, .h = SMALL_H, .rgb = rgb };
	pic_scale_t *s = rgb && row ? pic_scale_new(CAM_W, CAM_H, &to) : NULL;
	bool ok = s != NULL;
	for (int y = 0; ok && y < CAM_H; y++) {
		frame_row(f, y, row);
		pic_scale_row(s, row);
	}
	pic_scale_free(s);
	mem_pic_t m = { rgb, SMALL_W };
	ok = ok && jpg_encode_mem((jpg_enc_t){ .w = SMALL_W, .h = SMALL_H, .quality = 60, .tight = true, .rows = mem_rows,
					       .ctx = &m }, PIC_THUMB_MAX, out, n);
	free(rgb);
	free(row);
	return ok;
}

static bool exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0;
}

static bool write_file(const char *path, const uint8_t *d, size_t n)	// all of it, or none
{
	FILE *f = fopen(path, "wb");
	bool ok = f && fwrite(d, 1, n, f) == n;
	if (f)
		ok = fclose(f) == 0 && ok;
	if (f && !ok)
		remove(path);
	return ok;
}

static const char *save_shot(photo_t *p)	// NULL, or what went wrong
{
	const char *r = root();
	char dir[80], path[200];
	uint8_t *th_ = NULL, *mark = NULL, *jpg = NULL;
	size_t thn = 0, marked = 0, n = 0;
	memset(p, 0, sizeof(*p));
	p->i.ahead = INT16_MIN;
	p->i.w = CAM_W;
	p->i.h = CAM_H;
	p->i.plain = true;
	p->i.turn = shot.s.turn;
	p->i.pos = shot.s.pos;
	p->i.lat = shot.s.lat;
	p->i.lon = shot.s.lon;
	p->i.alt = shot.s.pos ? shot.s.alt : PIC_ALT_NONE;
	snprintf(p->i.who, sizeof(p->i.who), "%s", shot.who);
	if (shot.s.t) {
		int q = nav_nz_utc_q(shot.s.t);		// quarters of an hour
		p->when = shot.s.t + (uint32_t)(q * 900);
		p->i.ahead = (int16_t)(q * 15);
		date_of(p->when, &p->i);
	}
	int here = 0;
	if (!scanned) {
		scan_want = true;
		scan();
	}
	LOCK();
	for (int i = 0; i < nlist; i++)
		here += !list[i].id.came;
	UNLOCK();
	if (!r)
		return "There is nowhere to keep it";
	if (!hw_sd_ok() && here >= PHOTOS_FLASH)
		return "Without a card the radio keeps 30 photos: delete some, or put a card in";
	// packed first and written after, so the camera has its picture back soon
	bool small = small_copy(&shot.f, &th_, &thn);
	mark = malloc(PIC_MARK_MAX + thn);
	if (mark)
		marked = pic_mark(&p->i, false, small ? th_ : NULL, small ? thn : 0, mark, PIC_MARK_MAX + thn);
	bool ok = marked && jpg_encode_mem((jpg_enc_t){ .w = CAM_W, .h = CAM_H, .quality = hw_sd_ok() ? 88 : 80, .app1 = mark,
							.app1_n = marked, .rows = frame_rows, .ctx = &shot.f },
					   2u << 20, &jpg, &n);
	hw_cam_release();
	shot.f.px = NULL;
	free(th_);
	free(mark);
	if (!ok) {
		free(jpg);
		return "There wasn't the memory for it";
	}
	snprintf(dir, sizeof(dir), "%s/photos", r);
	mkdir(dir, 0775);
	for (int v = 1; v < 10000; v++) {
		char *nm = p->id.name;
		if (p->i.year && v == 1)
			snprintf(nm, sizeof(p->id.name), "%04d%02u%02u-%02u%02u%02u.jpg", p->i.year, p->i.mon, p->i.day, p->i.hour,
				 p->i.min, p->i.sec);
		else if (p->i.year)		// two in one second, or the hour the clocks go back
			snprintf(nm, sizeof(p->id.name), "%04d%02u%02u-%02u%02u%02u-%d.jpg", p->i.year, p->i.mon, p->i.day, p->i.hour,
				 p->i.min, p->i.sec, v);
		else
			snprintf(nm, sizeof(p->id.name), "photo-%04d.jpg", v);
		if (!path_of(&p->id, path, sizeof(path)) || !exists(path))
			break;
	}
	ok = write_file(path, jpg, n);
	if (ok) {			// where the turn and the small copy are, for later
		part_t f;
		p->size = (uint32_t)n;
		p->known = true;
		p->ok = true;
		if (part_open(&p->id, &f)) {
			pic_info(part_read, &f, &p->i);
			fclose(f.f);
		}
	}
	free(jpg);
	return ok ? NULL : hw_sd_ok() ? "It couldn't be written: the card may be full" : "The radio's own memory is full";
}

static bool save(void)
{
	if (shot.state != SHOT_SAVING)
		return false;
	photo_t p;
	const char *why = save_shot(&p);
	if (shot.f.px)
		hw_cam_release();
	LOCK();
	if (!why) {
		if (nlist == PHOTOS_MAX)
			nlist--;
		memmove(&list[1], &list[0], sizeof(list[0]) * (size_t)nlist);
		list[0] = p;
		nlist++;
		qsort(list, (size_t)nlist, sizeof(list[0]), newer);
		shot.id = p.id;
	} else {
		snprintf(shot.why, sizeof(shot.why), "%s", why);
	}
	shot.state = why ? SHOT_FAILED : SHOT_SAVED;
	serial++;
	UNLOCK();
	return true;
}

// ---- One that was heard --------------------------------------------------------------------------------------------
#define HEARD_WAIT 3
static struct { uint8_t *rgb; int w, h; char how[16]; uint32_t t; } waits[HEARD_WAIT];
static int nwaits, nheard, nlost;
static photo_id_t last_heard;

bool photo_heard(uint8_t *rgb, int w, int h, const char *how, uint32_t t)
{
	LOCK();
	const bool ok = rgb && nwaits < HEARD_WAIT;
	if (ok) {
		waits[nwaits].rgb = rgb;
		waits[nwaits].w = w;
		waits[nwaits].h = h;
		waits[nwaits].t = t;
		int n = 0;
		for (; *how && n < (int)sizeof(waits[0].how) - 1; how++)	// "Martin 1": martin1
			if (isalnum((unsigned char)*how))
				waits[nwaits].how[n++] = (char)tolower((unsigned char)*how);
		waits[nwaits++].how[n] = 0;
	}
	nlost += rgb && !ok;
	UNLOCK();
	if (ok)
		wake();
	else
		free(rgb);
	return ok;
}

int photo_heard_lost(void) { return nlost; }

int photo_heards(photo_id_t *id)
{
	LOCK();
	const int n = nheard;
	if (id)
		*id = last_heard;
	UNLOCK();
	return n;
}

static void forget_oldest(void)		// the radio itself keeps no more of these than it does of its own photos
{
	photo_id_t old;
	int n = 0;
	LOCK();
	for (int i = 0; i < nlist; i++)		// (the newest are first)
		if (list[i].id.came && strstr(list[i].id.name, "-sstv")) {
			old = list[i].id;
			n++;
		}
	UNLOCK();
	if (n >= PHOTOS_FLASH)
		photo_delete(&old);
}

static bool save_heard(void)
{
	LOCK();
	const bool any = nwaits > 0;
	uint8_t *rgb = waits[0].rgb;
	const int w = waits[0].w, h = waits[0].h;
	const uint32_t t = waits[0].t;
	char how[sizeof(waits[0].how)];
	memcpy(how, waits[0].how, sizeof(how));
	UNLOCK();
	if (!any)
		return false;
	const char *r = root();
	photo_t p;
	memset(&p, 0, sizeof(p));
	p.id.came = true;
	p.i = (pic_info_t){ .w = (uint16_t)w, .h = (uint16_t)h, .plain = true, .ahead = INT16_MIN, .alt = PIC_ALT_NONE };
	snprintf(p.i.who, sizeof(p.i.who), "SSTV");
	if (t) {
		const int q = nav_nz_utc_q(t);
		p.when = t + (uint32_t)(q * 900);
		p.i.ahead = (int16_t)(q * 15);
		date_of(p.when, &p.i);
	}
	uint8_t *mark = malloc(PIC_MARK_MAX), *jpg = NULL;
	size_t n = 0;
	const size_t marked = mark ? pic_mark(&p.i, false, NULL, 0, mark, PIC_MARK_MAX) : 0;
	const mem_pic_t m = { rgb, w };
	bool ok = r && jpg_encode_mem((jpg_enc_t){ .w = w, .h = h, .quality = 92, .tight = true, .app1 = marked ? mark : NULL,
						   .app1_n = marked, .rows = mem_rows, .ctx = (void *)&m }, 1u << 20, &jpg, &n);
	free(mark);
	if (ok) {
		char dir[80], path[200];
		if (!hw_sd_ok())
			forget_oldest();
		snprintf(dir, sizeof(dir), "%s/inbox", r);
		mkdir(dir, 0775);
		for (int v = 1; v < 10000; v++) {
			char *nm = p.id.name, more[8] = "";
			if (v > 1)
				snprintf(more, sizeof(more), "-%d", v);
			if (p.i.year)
				snprintf(nm, sizeof(p.id.name), "%04d%02u%02u-%02u%02u%02u-sstv-%s%s.jpg", p.i.year, p.i.mon, p.i.day, p.i.hour,
					 p.i.min, p.i.sec, how, more);
			else
				snprintf(nm, sizeof(p.id.name), "heard-sstv-%s-%04d.jpg", how, v);
			if (!path_of(&p.id, path, sizeof(path)) || !exists(path))
				break;
		}
		ok = path_of(&p.id, path, sizeof(path)) && write_file(path, jpg, n);
	}
	if (ok) {
		part_t f;
		p.size = (uint32_t)n;
		p.known = p.ok = true;
		if (part_open(&p.id, &f)) {
			pic_info(part_read, &f, &p.i);
			fclose(f.f);
		}
	}
	free(jpg);
	free(rgb);
	LOCK();
	memmove(&waits[0], &waits[1], sizeof(waits[0]) * (size_t)(--nwaits));
	if (ok) {
		if (nlist == PHOTOS_MAX)
			nlist--;
		memmove(&list[1], &list[0], sizeof(list[0]) * (size_t)nlist);
		list[0] = p;
		nlist++;
		qsort(list, (size_t)nlist, sizeof(list[0]), newer);
		last_heard = p.id;
		nheard++;
	} else {
		nlost++;
	}
	serial++;
	UNLOCK();
	return true;
}

// ---- Small ones ----------------------------------------------------------------------------------------------------
#define THUMBS 64
#define THUMB_BYTES (3u << 20)
#define FRESH_MS 1500u			// one not asked for since then isn't wanted any more
enum { T_FREE, T_WANT, T_BUSY, T_HERE, T_NONE };
typedef struct {
	uint8_t state;
	bool fill;
	photo_id_t id;
	int16_t bw, bh, w, h;		// the room for it; what it is
	uint16_t *px;
	uint32_t asked;
} thumb_t;
static EXT_BSS thumb_t thumbs[THUMBS];

static void thumb_drop(thumb_t *t)
{
	free(t->px);
	t->px = NULL;
	t->state = T_FREE;
}

int photo_thumb(const photo_id_t *id, int w, int h, bool fill, photo_got_t got, void *ctx)
{
	int r = PIC_COMING;
	bool ask = false;
	uint32_t now = hw_ms();
	LOCK();
	thumb_t *t = NULL, *old = NULL;
	for (int i = 0; i < THUMBS && !t; i++) {
		thumb_t *c = &thumbs[i];
		if (c->state != T_FREE && c->bw == w && c->bh == h && c->fill == fill && photo_same(&c->id, id))
			t = c;
		else if (c->state == T_FREE)
			old = c;
		else if (c->state != T_BUSY && (!old || (old->state != T_FREE && (int32_t)(c->asked - old->asked) < 0)))
			old = c;
	}
	if (!t && old) {
		t = old;
		thumb_drop(t);
		*t = (thumb_t){ .state = T_WANT, .fill = fill, .id = *id, .bw = (int16_t)w, .bh = (int16_t)h };
		ask = true;
	}
	if (t) {
		t->asked = now;
		if (t->state == T_HERE) {
			r = PIC_HERE;
			got(ctx, t->px, t->w, t->h);
		} else if (t->state == T_NONE) {
			r = PIC_NONE;
		}
	}
	UNLOCK();
	if (ask)
		wake();
	return r;
}

static void thumbs_forget(const photo_id_t *id)	// (locked) it has changed, or is gone
{
	for (int i = 0; i < THUMBS; i++)
		if (thumbs[i].state != T_FREE && thumbs[i].state != T_BUSY && photo_same(&thumbs[i].id, id))
			thumb_drop(&thumbs[i]);
}

static void thumbs_again(void)			// (locked) those that couldn't be made: another card, or a file that has come since
{
	for (int i = 0; i < THUMBS; i++)
		if (thumbs[i].state == T_NONE)
			thumb_drop(&thumbs[i]);
}

// The picture in f, drawn n times over. (What can't be for want of memory is tried once more, when somebody gave some back)
static bool drawn(part_t *f, const pic_to_t *to, int n) { return pic_draw(part_read, f, to, n) || (give && give() && pic_draw(part_read, f, to, n)); }

// The picture in f, or the small copy in it when that is enough, w x h of it (after its turn) into px or rgb
static bool draw_from(part_t *f, const pic_info_t *i, const pic_to_t *to, bool small_ok)
{
	int need = to->w > to->h ? to->w : to->h;
	if (small_ok && i->thumb_n) {
		part_t s = { f->f, f->from + i->thumb_at, i->thumb_n };
		pic_info_t ti;
		if (i->thumb_at + i->thumb_n <= f->n && pic_info(part_read, &s, &ti) && ti.plain &&
		    (need * 2 <= (ti.w > ti.h ? ti.w : ti.h) * 3 || f->n > 400000u) &&
		    abs((int)ti.w * i->h - (int)ti.h * i->w) * 20 < (int)ti.h * i->w &&	// the same shape: phones put bars on some
		    pic_draw(part_read, &s, to, 1))
			return true;
	}
	return drawn(f, to, 1);
}

static bool info_of(const photo_id_t *id, part_t *f, pic_info_t *i)
{
	photo_t p;
	bool known = false;
	LOCK();
	int k = find(id);
	if (k >= 0 && list[k].known && list[k].ok && list[k].size == f->n) {
		*i = list[k].i;
		known = true;
	}
	UNLOCK();
	if (known)
		return true;
	return pic_info(part_read, f, &p.i) && p.i.plain && (*i = p.i, true);
}

// w x h that covers bw x bh in the picture's own shape
static void cover(int sw, int sh, uint8_t turn, int bw, int bh, int *w, int *h)
{
	if (turn & 1) {
		int t = sw;
		sw = sh;
		sh = t;
	}
	*w = bw;
	*h = (int)(((int64_t)sh * bw + sw - 1) / sw);
	if (*h < bh) {
		*h = bh;
		*w = (int)(((int64_t)sw * bh + sh - 1) / sh);
	}
}

static uint16_t *thumb_make(const thumb_t *t, int *w, int *h)
{
	part_t f;
	pic_info_t i;
	uint16_t *px = NULL;
	if (!part_open(&t->id, &f))
		return NULL;
	if (info_of(&t->id, &f, &i)) {
		if (t->fill)
			cover(i.w, i.h, i.turn, t->bw, t->bh, w, h);
		else
			pic_fit(i.w, i.h, i.turn, t->bw, t->bh, true, w, h);
		if (*w <= PIC_SIDE_MAX && *h <= PIC_SIDE_MAX)
			px = piece((size_t)*w * (size_t)*h * sizeof(uint16_t));
		const pic_to_t to = { .w = *w, .h = *h, .turn = i.turn, .px = px, .stride = *w };
		if (px && !draw_from(&f, &i, &to, true)) {
			free(px);
			px = NULL;
		}
		if (px && t->fill && (*w != t->bw || *h != t->bh)) {	// its middle
			uint16_t *mid = malloc((size_t)t->bw * (size_t)t->bh * sizeof(uint16_t));
			for (int y = 0; mid && y < t->bh; y++)
				memcpy(mid + y * t->bw, px + ((*h - t->bh) / 2 + y) * *w + (*w - t->bw) / 2, (size_t)t->bw * sizeof(uint16_t));
			free(px);
			px = mid;
			*w = t->bw;
			*h = t->bh;
		}
	}
	fclose(f.f);
	return px;
}

static bool make_thumb(void)
{
	thumb_t *t = NULL, job;
	uint32_t now = hw_ms();
	LOCK();
	for (int i = 0; i < THUMBS; i++) {
		thumb_t *c = &thumbs[i];
		if (c->state != T_WANT)
			continue;
		if (now - c->asked > FRESH_MS && (int32_t)(now - c->asked) > 0)
			c->state = T_FREE;	// scrolled past
		else if (!t || newer(&(photo_t){ .id = c->id }, &(photo_t){ .id = t->id }) < 0)
			t = c;
	}
	if (t) {
		t->state = T_BUSY;
		job = *t;
	}
	UNLOCK();
	if (!t)
		return false;
	int w = 0, h = 0;
	uint16_t *px = thumb_make(&job, &w, &h);
	LOCK();
	t->px = px;
	t->w = (int16_t)w;
	t->h = (int16_t)h;
	t->state = px ? T_HERE : T_NONE;
	// those not looked at for longest make room
	for (;;) {
		size_t sum = 0;
		thumb_t *old = NULL;
		for (int i = 0; i < THUMBS; i++) {
			thumb_t *c = &thumbs[i];
			if (c->state != T_HERE)
				continue;
			sum += (size_t)c->w * (size_t)c->h * sizeof(uint16_t);
			if (c != t && (!old || (int32_t)(c->asked - old->asked) < 0))
				old = c;
		}
		if (sum <= THUMB_BYTES || !old)
			break;
		thumb_drop(old);
	}
	serial++;
	UNLOCK();
	return true;
}

// ---- One big -------------------------------------------------------------------------------------------------------
static struct {
	bool on;
	photo_id_t id;
	int bw, bh, w, h;
	uint8_t turn;
	int step;			// 0: nothing yet; 1: roughly; 2: that is it
	bool none;
	uint16_t *px;
	uint32_t gen;
} view;

void photo_view(const photo_id_t *id, int w, int h, uint8_t turn)
{
	LOCK();
	bool same = view.on && id && photo_same(&view.id, id) && view.bw == w && view.bh == h && view.turn == turn;
	if (!same) {
		free(view.px);
		view.px = NULL;
		view.on = id != NULL;
		view.step = 0;
		view.none = false;
		view.gen++;
		if (id) {
			view.id = *id;
			view.bw = w;
			view.bh = h;
			view.turn = turn;
		}
	}
	UNLOCK();
	if (!same && id)
		wake();
}

int photo_view_draw(photo_got_t got, void *ctx)
{
	LOCK();
	int r = view.px ? PIC_HERE : view.none ? PIC_NONE : PIC_COMING;
	if (view.px)
		got(ctx, view.px, view.w, view.h);
	UNLOCK();
	return r;
}

static bool make_view(void)
{
	LOCK();
	bool go = view.on && view.step < 2 && !view.none;
	photo_id_t id = view.id;
	int bw = view.bw, bh = view.bh, step = view.step, w = 0, h = 0;
	uint8_t turn = view.turn;
	uint32_t gen = view.gen;
	UNLOCK();
	if (!go)
		return false;
	part_t f;
	pic_info_t i;
	uint16_t *px = NULL;
	bool rough = false, open = part_open(&id, &f);
	if (open && info_of(&id, &f, &i)) {
		turn = (uint8_t)((turn + i.turn) & 3);
		pic_fit(i.w, i.h, turn, bw, bh, true, &w, &h);
		px = piece((size_t)w * (size_t)h * sizeof(uint16_t));
		const pic_to_t to = { .w = w, .h = h, .turn = turn, .px = px, .stride = w };
		bool ok = false;
		if (px && step == 0 && i.thumb_n && i.thumb_at + i.thumb_n <= f.n) {
			part_t s = { f.f, i.thumb_at, i.thumb_n };
			ok = rough = pic_draw(part_read, &s, &to, 1);
		}
		if (px && !ok)
			ok = drawn(&f, &to, 1);
		if (!ok) {
			free(px);
			px = NULL;
		}
	}
	if (open)
		fclose(f.f);
	LOCK();
	if (gen == view.gen) {
		if (px) {
			free(view.px);
			view.px = px;
			view.w = w;
			view.h = h;
			px = NULL;
		} else if (!view.px) {
			view.none = true;
		}
		view.step = rough ? 1 : 2;
		serial++;
	}
	UNLOCK();
	free(px);
	return true;
}

// ---- To send -------------------------------------------------------------------------------------------------------
static struct {
	bool on, place, bad;
	photo_id_t id;
	uint32_t gen;
	int n;
	struct { uint16_t w, h; uint8_t *jpg; size_t bytes; } p[PHOTO_PACKS];
	char name[INBOX_NAME + 1];
} pack;
static const struct { uint16_t w, h; uint8_t q; } sizes[PHOTO_PACKS] = { { 1280, 720, 66 }, { 800, 450, 60 }, { 512, 288, 56 },
									 { 320, 180, 52 } };

static void pack_clear(void)		// locked
{
	for (int i = 0; i < PHOTO_PACKS; i++)
		free(pack.p[i].jpg);
	memset(pack.p, 0, sizeof(pack.p));
	pack.n = 0;
	pack.bad = false;
	pack.gen++;
}

int photo_packs(const photo_id_t *id, bool place, photo_pack_t p[PHOTO_PACKS])
{
	bool ask = false;
	LOCK();
	if (!pack.on || pack.place != place || !photo_same(&pack.id, id)) {
		pack_clear();
		pack.on = ask = true;
		pack.place = place;
		pack.id = *id;
	}
	int n = pack.bad ? -1 : pack.n;
	for (int i = 0; i < n; i++)
		p[i] = (photo_pack_t){ pack.p[i].w, pack.p[i].h, (uint32_t)pack.p[i].bytes };
	UNLOCK();
	if (ask)
		wake();
	return n;
}

void photo_packs_done(void)
{
	LOCK();
	pack_clear();
	pack.on = false;
	UNLOCK();
}

static bool make_packs(void)
{
	LOCK();
	bool go = pack.on && !pack.n && !pack.bad, place = pack.place;
	photo_id_t id = pack.id;
	uint32_t gen = pack.gen;
	UNLOCK();
	if (!go)
		return false;
	part_t f;
	pic_info_t i = { 0 };
	pic_to_t to[PHOTO_PACKS];
	int n = 0, q[PHOTO_PACKS];
	bool open = part_open(&id, &f), ok = open && info_of(&id, &f, &i);
	for (int k = 0; ok && k < PHOTO_PACKS; k++) {
		bool tall = (i.turn & 1) != (i.h > i.w);
		pic_to_t *t = &to[n];
		*t = (pic_to_t){ .turn = i.turn };
		pic_fit(i.w, i.h, i.turn, tall ? sizes[k].h : sizes[k].w, tall ? sizes[k].w : sizes[k].h, false, &t->w, &t->h);
		if (n && t->w == to[n - 1].w && t->h == to[n - 1].h)
			continue;	// it was no bigger than that to begin with
		t->rgb = piece((size_t)t->w * (size_t)t->h * 3);
		if (!t->rgb)
			continue;
		q[n++] = sizes[k].q;
	}
	ok = ok && n && drawn(&f, to, n);
	char name[INBOX_NAME + 1];
	if (id.came || !S.call[0])
		snprintf(name, sizeof(name), "%s", id.name);
	else
		snprintf(name, sizeof(name), "%s_%s", S.call, id.name);
	if (i.webp)			// (it goes as a JPEG)
		snprintf(name, sizeof(name), "%.*s.jpg", (int)(strrchr(id.name, '.') - id.name) > INBOX_NAME - 4 ? INBOX_NAME - 4 :
			 (int)(strrchr(id.name, '.') - id.name), id.name);
	LOCK();
	bool mine = gen == pack.gen;
	if (mine) {
		pack.bad = !ok;
		for (int k = 0; ok && k < n; k++) {
			pack.p[k].w = (uint16_t)to[k].w;
			pack.p[k].h = (uint16_t)to[k].h;
		}
		pack.n = ok ? n : 0;
		memcpy(pack.name, name, sizeof(name));
		serial++;
	}
	UNLOCK();
	uint8_t mark[PIC_MARK_MAX];
	i.turn = 0;			// it is turned already
	size_t marked = ok && place && (i.year || i.pos || i.who[0]) ? pic_mark(&i, true, NULL, 0, mark, sizeof(mark)) : 0;
	for (int k = n - 1; k >= 0; k--) {	// the smallest is ready soonest
		uint8_t *jpg = NULL;
		size_t bytes = 0;
		mem_pic_t m = { to[k].rgb, to[k].w };
		for (int less = 0; ok && mine && !jpg && less < 3; less++)	// one with too much in it for a file: rougher
			jpg_encode_mem((jpg_enc_t){ .w = to[k].w, .h = to[k].h, .quality = q[k] - 12 * less, .tight = true,
						    .app1 = marked ? mark : NULL, .app1_n = marked, .rows = mem_rows, .ctx = &m },
				       COMP_FILE_MAX, &jpg, &bytes);
		// a photo that was packed smaller already, at this very size, goes as it is
		if (jpg && to[k].w == i.w && to[k].h == i.h && place && id.came && f.n < bytes && !i.webp) {
			uint8_t *own = malloc(f.n);
			if (own && part_read(&f, 0, own, f.n) == f.n) {
				free(jpg);
				jpg = own;
				bytes = f.n;
			} else {
				free(own);
			}
		}
		free(to[k].rgb);
		LOCK();
		mine = gen == pack.gen;
		if (mine && jpg) {
			pack.p[k].jpg = jpg;
			pack.p[k].bytes = bytes;
			jpg = NULL;
			serial++;
		}
		UNLOCK();
		free(jpg);
	}
	if (open)
		fclose(f.f);
	return true;
}

int photo_send(int k, const char *to, int *job)
{
	int e = COMP_E_EMPTY;
	LOCK();
	if (pack.on && k >= 0 && k < pack.n && pack.p[k].jpg) {
		size_t n = pack.p[k].bytes;
		uint8_t *msg = malloc(INBOX_HEAD_MAX + n);
		e = COMP_E_MEM;
		if (msg) {
			uint32_t head = inbox_file_begin(pack.name, msg);
			memcpy(msg + head, pack.p[k].jpg, n);
			inbox_file_end(msg, (uint32_t)n);
			e = companion_send_file(to, msg, head + (uint32_t)n, job);
			free(msg);
		}
	}
	UNLOCK();
	return e;
}

// ---- For data through a DM-32UV ------------------------------------------------------------------------------------
static uint8_t *scaled(const uint8_t *big, int bw, int bh, int w, int h)
{
	uint8_t *rgb = malloc((size_t)w * (size_t)h * 3);
	const pic_to_t to = { .w = w, .h = h, .rgb = rgb };
	pic_scale_t *s = rgb ? pic_scale_new(bw, bh, &to) : NULL;
	for (int y = 0; s && y < bh; y++)
		pic_scale_row(s, big + (size_t)y * (size_t)bw * 3);
	if (!s) {
		free(rgb);
		rgb = NULL;
	}
	pic_scale_free(s);
	return rgb;
}

static uint8_t *finer(uint8_t *best, const uint8_t *big, int w, int h, int quality, uint32_t most, const uint8_t *exif, size_t nexif, size_t *n)
{
	for (int q = quality + 18; q <= 90 && *n < most * 3 / 4; q += 16) {
		size_t k;
		uint8_t *got = webp_pack(big, w, h, q, true, exif, nexif, &k);
		if (!got || k > most) {
			free(got);
			break;
		}
		free(best);
		best = got;
		*n = k;
	}
	return best;
}

// The size that fits is found by trying: what a photo comes to goes about with how many dots it has, and how much with what is in it
#define FIT_LEAST 160			// no narrower than this while a coarser picture would do
static uint8_t *fit(const uint8_t *big, int bw, int bh, uint32_t most, const uint8_t *exif, size_t nexif, size_t *n, int *w, int *h)
{
	static const uint8_t quality[] = { 42, 32, 24, 14, 5 };
	const float full = (float)bw * (float)bh, least = bw < FIT_LEAST ? (float)bw : FIT_LEAST;
	const uint32_t room = most - (nexif ? (uint32_t)nexif + 28u : 0u);
	float wide = sqrtf((float)room * 13.0f / full) * (float)bw;	// (a photo of outdoors comes to some 0.6 bits a dot)
	for (size_t q = 0; q < sizeof(quality); q++) {
		uint8_t *best = NULL;
		for (int i = 0; i < 6; i++) {
			wide = wide > (float)bw ? (float)bw : wide < least ? least : wide;
			const int tw = (int)(wide + 0.5f), th = (int)((float)bh * (float)tw / (float)bw + 0.5f) > 0 ? (int)((float)bh * (float)tw / (float)bw + 0.5f) : 1;
			uint8_t *rgb = tw == bw ? NULL : scaled(big, bw, bh, tw, th);
			size_t k = 0;
			uint8_t *got = rgb || tw == bw ? webp_pack(rgb ? rgb : big, tw, th, quality[q], true, exif, nexif, &k) : NULL;
			free(rgb);
			if (!got)
				break;
			const float pic = (float)k - (float)(most - room);
			if (k <= most) {
				free(best);
				best = got;
				*n = k;
				*w = tw;
				*h = th;
				if (tw == bw)		// all of it, and room to spare: finer, then
					return finer(best, big, bw, bh, quality[q], most, exif, nexif, n);
				if (k > most - most / 8)	// near enough
					return best;
				wide = (float)tw * sqrtf((float)room * 0.95f / pic);
				if (wide < (float)tw * 1.05f)
					return best;
			} else {
				free(got);
				if (best || (float)tw <= least)
					break;
				const float less = (float)tw * sqrtf((float)room * 0.93f / pic);
				wide = less < (float)tw * 0.96f ? less : (float)tw * 0.96f;
			}
		}
		if (best)
			return best;
		wide = least;
	}
	return NULL;
}

uint8_t *photo_fit(const photo_id_t *id, uint32_t most, int widest, bool place, size_t *n, int *w, int *h, char *name, size_t max)
{
	part_t f;
	pic_info_t i = { 0 };
	uint8_t *out = NULL, *big = NULL, mark[PIC_MARK_MAX];
	const char *dot = strrchr(id->name, '.');
	if (!part_open(id, &f))
		return NULL;
	snprintf(name, max, "%.*s.webp", dot ? (int)(dot - id->name) : (int)strlen(id->name), id->name);
	if (info_of(id, &f, &i)) {
		if (i.webp && !i.turn && f.n <= most && i.w <= widest && i.h <= 2 * widest) {	// it is one already: each making takes something from it
			out = malloc(f.n);
			if (out && part_read(&f, 0, out, f.n) != f.n) {
				free(out);
				out = NULL;
			}
			*n = f.n;
			*w = i.w;
			*h = i.h;
			fclose(f.f);
			return out;
		}
		int bw, bh;
		pic_fit(i.w, i.h, i.turn, widest, 2 * widest, false, &bw, &bh);
		big = piece((size_t)bw * (size_t)bh * 3);
		const pic_to_t to = { .w = bw, .h = bh, .turn = i.turn, .rgb = big };
		if (big && drawn(&f, &to, 1)) {
			i.turn = 0;		// (it has been turned)
			size_t marked = place && (i.year || i.pos || i.who[0]) ? pic_mark(&i, true, NULL, 0, mark, sizeof(mark)) : 0;
			const size_t head = 10;	// what a JPEG has before it: the segment's kind and length, "Exif\0\0"
			if (marked <= head || marked > most / 4)
				marked = 0;
			out = fit(big, bw, bh, most, marked ? mark + head : NULL, marked ? marked - head : 0, n, w, h);
		}
	}
	free(big);
	fclose(f.f);
	return out;
}

// ---- For Tropo Chat --------------------------------------------------------------------------------------------------
uint8_t *photo_jpeg(const photo_id_t *id, uint32_t most, int side, size_t *n, int *w, int *h)
{
	static const uint8_t quality[] = { 82, 72, 60, 48, 36, 24 };
	part_t f;
	pic_info_t i = { 0 };
	uint8_t *out = NULL, *rgb = NULL;
	if (!part_open(id, &f))
		return NULL;
	if (info_of(id, &f, &i)) {
		pic_fit(i.w, i.h, i.turn, side, side, false, w, h);
		rgb = piece((size_t)*w * (size_t)*h * 3);
		const pic_to_t to = { .w = *w, .h = *h, .turn = i.turn, .rgb = rgb };
		mem_pic_t m = { rgb, *w };
		const bool ok = rgb && drawn(&f, &to, 1);
		for (size_t q = 0; ok && !out && q < sizeof(quality); q++)
			jpg_encode_mem((jpg_enc_t){ .w = *w, .h = *h, .quality = quality[q], .tight = true, .rows = mem_rows, .ctx = &m }, most, &out, n);
	}
	free(rgb);
	fclose(f.f);
	return out;
}

// ---- For SSTV ------------------------------------------------------------------------------------------------------
static struct {
	bool on, none;
	photo_id_t id;
	int w, h;
	char text[64];
	uint8_t *rgb;
	uint32_t gen;
} tv;

const uint8_t *photo_tv(const photo_id_t *id, int w, int h, const char *text)
{
	bool ask = false;
	LOCK();
	if (!id || !tv.on || !photo_same(&tv.id, id) || tv.w != w || tv.h != h || strncmp(tv.text, text, sizeof(tv.text) - 1)) {
		free(tv.rgb);
		tv.rgb = NULL;
		tv.gen++;
		tv.on = ask = id != NULL;
		tv.none = false;
		if (id) {
			tv.id = *id;
			tv.w = w;
			tv.h = h;
			snprintf(tv.text, sizeof(tv.text), "%s", text);
		}
	}
	const uint8_t *r = tv.rgb;
	UNLOCK();
	if (ask)
		wake();
	return r;
}

static bool make_tv(void)
{
	LOCK();
	bool go = tv.on && !tv.rgb && !tv.none;
	photo_id_t id = tv.id;
	int bw = tv.w, bh = tv.h, w = 0, h = 0;
	uint32_t gen = tv.gen;
	char text[sizeof(tv.text)];
	memcpy(text, tv.text, sizeof(text));
	UNLOCK();
	if (!go)
		return false;
	part_t f;
	pic_info_t i;
	uint8_t *big = NULL, *rgb = NULL;
	bool open = part_open(&id, &f);
	if (open && info_of(&id, &f, &i)) {
		cover(i.w, i.h, i.turn, bw, bh, &w, &h);
		if (w <= PIC_SIDE_MAX && h <= PIC_SIDE_MAX)
			big = piece((size_t)w * (size_t)h * 3);
		rgb = piece((size_t)bw * (size_t)bh * 3);
		const pic_to_t to = { .w = w, .h = h, .turn = i.turn, .rgb = big };
		if (big && rgb && drawn(&f, &to, 1)) {
			for (int y = 0; y < bh; y++)
				memcpy(rgb + (size_t)y * (size_t)bw * 3, big + ((size_t)((h - bh) / 2 + y) * (size_t)w + (size_t)((w - bw) / 2)) * 3,
				       (size_t)bw * 3);
			if (text[0]) {	// along the top, on a darker band
				const bool wide = bw > 400;
				for (size_t k = 0; k < (size_t)bw * (wide ? 48u : 28u) * 3; k++)
					rgb[k] = (uint8_t)(rgb[k] / 4);
				d_letters(rgb, bw, bh, wide ? &f44b : &f24, wide ? 10 : 6, wide ? -5 : -2, text, 255);
			}
		} else {
			free(rgb);
			rgb = NULL;
		}
	}
	free(big);
	if (open)
		fclose(f.f);
	LOCK();
	if (gen == tv.gen) {
		tv.rgb = rgb;
		tv.none = !rgb;
		rgb = NULL;
		serial++;
	}
	UNLOCK();
	free(rgb);
	return true;
}

// ---- Changing one --------------------------------------------------------------------------------------------------
static struct { bool on; photo_id_t id; } turning;

bool photo_turns(const photo_id_t *id)	// (a WebP is shown as it came)
{
	const char *d = strrchr(id->name, '.');
	return !d || strcasecmp(d, ".webp");
}
void photo_turn(const photo_id_t *id)
{
	if (!photo_turns(id))
		return;
	LOCK();
	if (!turning.on) {
		turning.id = *id;
		turning.on = true;
	}
	UNLOCK();
	wake();
}

static void changed(const photo_id_t *id)	// locked
{
	thumbs_forget(id);
	if (view.on && photo_same(&view.id, id)) {
		view.step = 0;
		view.none = false;
		view.gen++;
	}
	if (pack.on && photo_same(&pack.id, id)) {
		pack_clear();
		pack.on = false;
	}
	if (tv.on && photo_same(&tv.id, id))
		tv.on = false;
	serial++;
}

// One without a place for it in its file gets one: the file is written again with a new mark in front, all that the old
// one said in it
static bool remark(const photo_id_t *id, part_t *f, const pic_info_t *i)
{
	char path[200], tmp[210];
	uint32_t at = 2, old = 0;
	uint8_t *d = f->n < (4u << 20) ? malloc(f->n) : NULL, *o = malloc((size_t)f->n + PIC_MARK_MAX + PIC_THUMB_MAX);
	bool ok = d && o && part_read(f, 0, d, f->n) == f->n && path_of(id, path, sizeof(path));
	if (ok && !pic_mark_find(part_read, f, &at, &old)) {
		at = 2;
		old = 0;
	}
	if (ok) {
		bool small = i->thumb_n && i->thumb_at + i->thumb_n <= f->n;
		memcpy(o, d, 2);
		size_t n = pic_mark(i, false, small ? d + i->thumb_at : NULL, small ? i->thumb_n : 0, o + 2, PIC_MARK_MAX + PIC_THUMB_MAX);
		ok = n > 0;
		memcpy(o + 2 + n, d + 2, at - 2);	// what stood before the old one, and all after it
		memcpy(o + 2 + n + at - 2, d + at + old, f->n - at - old);
		snprintf(tmp, sizeof(tmp), "%s.new", path);
		ok = ok && write_file(tmp, o, 2 + n + (f->n - 2 - old));
		if (ok) {
			fclose(f->f);
			f->f = NULL;
			remove(path);		// (a FAT card renames onto nothing that is there)
			ok = rename(tmp, path) == 0;
		}
	}
	free(d);
	free(o);
	return ok;
}

static bool make_turn(void)
{
	if (!turning.on)
		return false;
	photo_id_t id = turning.id;
	char path[200];
	part_t f;
	pic_info_t i;
	bool ok = false;
	if (part_open(&id, &f)) {
		if (pic_info(part_read, &f, &i)) {
			i.turn = (uint8_t)((i.turn + 1) & 3);
			if (i.turn_at) {
				uint8_t b[2];
				pic_turn_bytes(i.turn, i.turn_big, b);
				fclose(f.f);
				f.f = path_of(&id, path, sizeof(path)) ? fopen(path, "r+b") : NULL;
				ok = f.f && fseek(f.f, (long)i.turn_at, SEEK_SET) == 0 && fwrite(b, 1, 2, f.f) == 2;
			} else {
				ok = remark(&id, &f, &i);
			}
		}
		if (f.f)
			ok = fclose(f.f) == 0 && ok;
	}
	photo_t p = { .id = id };
	LOCK();
	int k = find(&id);
	if (k >= 0)
		p = list[k];
	UNLOCK();
	if (ok && k >= 0)
		look_into(&p);
	LOCK();
	k = find(&id);
	if (k >= 0)
		list[k] = p;
	changed(&id);
	turning.on = false;
	UNLOCK();
	return true;
}

bool photo_delete(const photo_id_t *id)
{
	char path[200];
	photo_id_t me = *id;			// id may be in the list
	bool ok = path_of(&me, path, sizeof(path)) && remove(path) == 0;
	LOCK();
	int k = find(&me);
	if (k >= 0 && (ok || !exists(path))) {
		memmove(&list[k], &list[k + 1], sizeof(list[0]) * (size_t)(nlist - k - 1));
		nlist--;
	}
	gone++;
	changed(&me);
	UNLOCK();
	return ok;
}

// ---- The task ------------------------------------------------------------------------------------------------------
void photo_start(void (*w)(void))
{
#ifdef ESP_PLATFORM
	mx = xSemaphoreCreateMutex();
#endif
	waker = w;
}

void photo_trim(void)
{
	LOCK();
	for (int i = 0; i < THUMBS; i++)
		if (thumbs[i].state != T_BUSY)
			thumb_drop(&thumbs[i]);
	UNLOCK();
}

#define ALSO 16
static bool (*also[ALSO])(void);
void photo_also(bool (*work)(void))
{
	for (int i = 0; i < ALSO; i++)
		if (!also[i] || also[i] == work) {
			also[i] = work;
			break;
		}
}
static bool others(void)
{
	for (int i = 0; i < ALSO && also[i]; i++)
		if (also[i]())
			return true;
	return false;
}
void photo_poke(void) { wake(); }

bool photo_work(void)
{
	return save() || save_heard() || others() || make_turn() || make_view() || make_thumb() || make_tv() || make_packs() ||
	       scan() || look();
}
