// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "dmtrk.h"
#include "app.h"
#include "navigate/nav_geo.h"
#include "navigate/nav_nz.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define IN_MAX 2048			// points that wait to be written down
#define SPANS_MAX 64			// spans deleted here and not yet from the radio
#define AGAIN_MS 300000u		// it couldn't be written: tried again after this
#define REC 16				// bytes of a point in a day's file
#define GAP_S 600u			// so long without a point: a new piece
#define DAY_S 90000u			// seconds of the longest day there is (the clocks go back)
#define INDEX_MS 10000u			// while points keep coming the list of days is written down this often
#define INDEX_MARK (0x44490000u + (uint32_t)sizeof(trk_day_t))	// (another build's isn't read: it is worked out again)
#define PLACE_MARK 0x4C504B54u
#define SPANS_MARK 0x50534B54u

typedef struct { uint32_t id, from, to, days; } span_t;

static void (*poke)(void);
// ---- What the screens and the cable's task touch too: under the app's lock ----
static EXT_BSS trk_day_t days[TRK_DAYS_MAX];	// the oldest first
static int ndays;
static uint8_t state;
static uint32_t serial;
static EXT_BSS dm_pt_t in[IN_MAX];
static int nin;
static uint32_t in_seq;			// the place of the last of them
static uint16_t in_slot;
static bool in_new;			// some have come, or the place has moved, since that was last looked at
static bool taking;			// the cable's task may put some there
static uint32_t gone_id;		// a span that the radio has deleted
static struct { char uid[26], root[40]; uint32_t gen; bool is; bool here; } want;	// here: that radio is on the cable now
static struct { uint32_t day; bool asked, done; dm_pt_t *p; int n; } one;	// the day that is to be read, or has been
static EXT_BSS uint32_t del[TRK_DAYS_MAX];
static int ndel;
static struct { uint32_t day; uint8_t state; char name[40]; } gpx;
static EXT_BSS span_t spans[SPANS_MAX];
static int nspans;
static uint32_t failed_ms;
// ---- The files' task alone ----
static struct { char uid[26], root[40]; uint32_t gen; bool is, here; } at;
static char dir[80];
static uint32_t place_seq, index_ms, next_id = 1;
static uint16_t place_slot;
static bool index_due;
static EXT_BSS dm_pt_t work[IN_MAX];
static EXT_BSS uint8_t secs[DAY_S / 8 + 1];	// which seconds of the day that is being added to have a point
static uint32_t secs_day = TRK_ALL;
static EXT_BSS uint8_t block[REC * 256];

// ---- Days ---------------------------------------------------------------------------------------------------------
static uint32_t local(uint32_t utc) { return utc + (uint32_t)(nav_nz_utc_q(utc) * 900); }
uint32_t trk_day_of(uint32_t utc) { return local(utc) / 86400u; }

void trk_ymd(uint32_t day, int *y, int *m, int *d)
{
	static const uint8_t len[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	int left = (int)day, yy = 0, mm = 0;
	for (; left >= 365 + (yy % 4 == 0); yy++)
		left -= 365 + (yy % 4 == 0);
	while (left >= len[mm] + (mm == 1 && yy % 4 == 0))
		left -= len[mm] + (mm == 1 && yy % 4 == 0), mm++;
	*y = 2000 + yy;
	*m = mm + 1;
	*d = left + 1;
}

static bool day_from(const char *name, uint32_t *day)	// "20261220.trk"
{
	static const uint16_t before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
	int v[3] = { 0 };
	for (int i = 0; i < 8; i++) {
		if (name[i] < '0' || name[i] > '9')
			return false;
		int *w = &v[i < 4 ? 0 : i < 6 ? 1 : 2];
		*w = *w * 10 + name[i] - '0';
	}
	if (strcasecmp(name + 8, ".trk") || v[0] < 2000 || v[0] > 2099 || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 31)
		return false;
	const int y = v[0] - 2000;
	*day = (uint32_t)(y * 365 + (y + 3) / 4 + before[v[1] - 1] + (v[1] > 2 && y % 4 == 0) + v[2] - 1);
	int a, b, c;
	trk_ymd(*day, &a, &b, &c);
	return a == v[0] && b == v[1] && c == v[2];
}

static void day_path(uint32_t day, char *b, size_t n)
{
	int y, m, d;
	trk_ymd(day, &y, &m, &d);
	snprintf(b, n, "%s/%04d%02d%02d.trk", dir, y, m, d);
}

static void day_begin(trk_day_t *d, uint32_t day)
{
	memset(d, 0, sizeof(*d));
	d->day = day;
	d->low = d->high = INT16_MIN;
}

static float apart(int32_t la0, int32_t lo0, int32_t la1, int32_t lo1)	// meters: a flat earth is plenty from point to point
{
	const float k = 0.0111319491f;		// of a ten millionth of a degree
	const float mid = ((float)la0 / 2 + (float)la1 / 2) * 1.74532925e-9f;
	const float x = (float)(lo1 - lo0) * k * cosf(mid), y = (float)(la1 - la0) * k;
	return sqrtf(x * x + y * y);
}

static void day_add(trk_day_t *d, const dm_pt_t *p)
{
	const bool fresh = !d->n || p->seg || p->t - d->t1 > GAP_S;
	if (d->n && p->t < d->t1)
		d->mixed = true;
	if (fresh)
		d->segs++;
	else
		d->dist += apart(d->lat, d->lon, p->lat, p->lon);
	if (p->alt != INT16_MIN) {
		const float a = (float)p->alt;
		if (!d->level_ok || fresh) {
			d->level = a;
		} else if (a - d->level >= 10) {
			d->up += a - d->level;
			d->level = a;
		} else if (d->level - a >= 10) {
			d->down += d->level - a;
			d->level = a;
		}
		d->level_ok = true;
		d->low = d->low == INT16_MIN || p->alt < d->low ? p->alt : d->low;
		d->high = d->high == INT16_MIN || p->alt > d->high ? p->alt : d->high;
	}
	if (!d->n || p->t < d->t0)
		d->t0 = p->t;
	if (!d->n || p->t > d->t1)
		d->t1 = p->t;
	d->lat0 = !d->n || p->lat < d->lat0 ? p->lat : d->lat0;
	d->lat1 = !d->n || p->lat > d->lat1 ? p->lat : d->lat1;
	d->lon0 = !d->n || p->lon < d->lon0 ? p->lon : d->lon0;
	d->lon1 = !d->n || p->lon > d->lon1 ? p->lon : d->lon1;
	d->lat = p->lat;
	d->lon = p->lon;
	d->n++;
}

// ---- Files --------------------------------------------------------------------------------------------------------
static void put_point(uint8_t *b, const dm_pt_t *p)
{
	dl_p32(b, (uint32_t)p->lat);
	dl_p32(b + 4, (uint32_t)p->lon);
	dl_p32(b + 8, p->t);
	dl_p16(b + 12, (uint16_t)p->alt);
	b[14] = p->seg;
	uint8_t sum = 0x5A;
	for (int i = 0; i < 15; i++)
		sum = (uint8_t)(sum + b[i]);
	b[15] = sum;
}
static bool get_point(const uint8_t *b, dm_pt_t *p)
{
	uint8_t sum = 0x5A;
	for (int i = 0; i < 15; i++)
		sum = (uint8_t)(sum + b[i]);
	p->lat = (int32_t)dl_u32(b);
	p->lon = (int32_t)dl_u32(b + 4);
	p->t = dl_u32(b + 8);
	p->alt = (int16_t)dl_u16(b + 12);
	p->seg = b[14] & 1;
	return sum == b[15];
}

static int by_time(const void *a, const void *b)
{
	const uint32_t x = ((const dm_pt_t *)a)->t, y = ((const dm_pt_t *)b)->t;
	return x < y ? -1 : x > y;
}

// A day's file, all of it, in the order of its times. n -1: it can't be read
static dm_pt_t *day_load(uint32_t day, int *n)
{
	char path[120];
	struct stat st;
	day_path(day, path, sizeof(path));
	*n = -1;
	if (stat(path, &st) || st.st_size < REC || st.st_size > (off_t)(DAY_S * REC))
		return NULL;
	const int most = (int)(st.st_size / REC);
	dm_pt_t *p = malloc((size_t)most * sizeof(*p));
	FILE *f = p ? fopen(path, "rb") : NULL;
	if (!f) {
		free(p);
		return NULL;
	}
	int have = 0;
	bool sorted = true;
	for (int left = most; left > 0;) {
		const int k = left < 256 ? left : 256;
		if (fread(block, REC, (size_t)k, f) != (size_t)k)
			break;
		for (int i = 0; i < k; i++)
			if (get_point(block + REC * i, &p[have])) {
				sorted &= !have || p[have].t >= p[have - 1].t;
				have++;
			}
		left -= k;
	}
	fclose(f);
	if (!sorted)
		qsort(p, (size_t)have, sizeof(*p), by_time);
	if (!have) {
		free(p);
		return NULL;
	}
	*n = have;
	return p;
}

// What a day's file comes to, worked out from it. False: there is nothing in it
static bool day_work_out(uint32_t day, trk_day_t *d)
{
	int n;
	dm_pt_t *p = day_load(day, &n);
	day_begin(d, day);
	for (int i = 0; p && i < n; i++)
		day_add(d, &p[i]);
	free(p);
	d->mixed = false;
	return d->n > 0;
}

static uint32_t sum_of(const void *b, size_t n)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; i++)
		h = (h ^ ((const uint8_t *)b)[i]) * 16777619u;
	return h;
}

// Small files that are written whole: what they are, how many of what follows, a sum over that. The new one is written beside
// the old one, which goes once that is whole
static bool write_whole(const char *name, uint32_t mark, uint32_t count, const void *b, size_t n)
{
	char now[120], old[120];
	const uint32_t head[3] = { mark, count, sum_of(b, n) ^ count };
	snprintf(old, sizeof(old), "%s/%s", dir, name);
	snprintf(now, sizeof(now), "%s/new.tmp", dir);
	FILE *f = fopen(now, "wb");
	if (!f)
		return false;
	bool ok = fwrite(head, sizeof(head), 1, f) == 1 && (!n || fwrite(b, n, 1, f) == 1);
	ok = fclose(f) == 0 && ok;
	if (ok) {
		remove(old);
		ok = rename(now, old) == 0;
	}
	return ok;
}
static bool read_whole(const char *name, uint32_t mark, uint32_t *count, void *b, size_t each, uint32_t most)
{
	char path[120];
	uint32_t head[3];
	*count = 0;
	for (int k = 0; k < 2; k++) {		// (switched off between the two steps above: the new one is there, whole)
		snprintf(path, sizeof(path), "%s/%s", dir, k ? "new.tmp" : name);
		FILE *f = fopen(path, "rb");
		if (!f)
			continue;
		const bool ok = fread(head, sizeof(head), 1, f) == 1 && head[0] == mark && head[1] <= most &&
				(!head[1] || fread(b, each, head[1], f) == head[1]) && head[2] == (sum_of(b, each * head[1]) ^ head[1]);
		fclose(f);
		if (ok) {
			*count = head[1];
			return true;
		}
	}
	return false;
}

// ---- Which radio's, and where ---------------------------------------------------------------------------------------
static void lock(void) { app_lock(); }
static void unlock(void) { app_unlock(); }
static void moved(void)			// (locked)
{
	serial++;
}

static int by_day(const void *a, const void *b)
{
	const uint32_t x = ((const trk_day_t *)a)->day, y = ((const trk_day_t *)b)->day;
	return x < y ? -1 : x > y;
}

static void next_span(void)		// the oldest there is to delete, for the cable's task
{
	lock();
	const span_t s = nspans ? spans[0] : (span_t){ 0 };
	const bool here = at.here;
	unlock();
	if (here)
		dm32_trk_forget(s.id, at.uid, s.from, s.to);
}

static bool write_index(void)
{
	index_due = false;
	index_ms = hw_ms();
	return write_whole("days.bin", INDEX_MARK, (uint32_t)ndays, days, (size_t)ndays * sizeof(days[0]));
}

static void fail(void)			// it can't be written: nothing more is taken until something about it changes
{
	lock();
	state = TRKS_FAILED;
	failed_ms = hw_ms();
	taking = in_new = false;
	nin = 0;
	moved();
	unlock();
	dm32_trk_from(false, at.uid, DM_NO_PLACE, 0);
}

static void go_on(void)			// from the last point there is of it here
{
	lock();
	taking = at.here && state == TRKS_OPEN;
	const bool on = taking;
	nin = 0;
	in_new = false;
	unlock();
	if (on) {
		dm32_trk_from(true, at.uid, place_seq, place_slot);
		next_span();
	}
}

static void open_it(void)		// another radio, or other files: its days are read, and looked through
{
	uint32_t n = 0, place[2] = { DM_NO_PLACE, 0 };
	lock();
	at.is = want.is && want.uid[0] && want.root[0];
	at.here = want.here;
	at.gen = want.gen;
	memcpy(at.uid, want.uid, sizeof(at.uid));
	memcpy(at.root, want.root, sizeof(at.root));
	ndays = nspans = 0;
	taking = in_new = false;
	nin = 0;
	state = at.is ? TRKS_READING : TRKS_NONE;
	moved();
	unlock();
	dm32_trk_from(false, at.uid, DM_NO_PLACE, 0);
	secs_day = TRK_ALL;
	index_due = false;
	if (!at.is)
		return;
	snprintf(dir, sizeof(dir), "%s/dm32", at.root);
	mkdir(dir, 0775);
	snprintf(dir, sizeof(dir), "%s/dm32/%s", at.root, at.uid);
	mkdir(dir, 0775);
	static EXT_BSS trk_day_t was[TRK_DAYS_MAX];
	uint32_t nwas = 0, ns = 0;
	(void)read_whole("days.bin", INDEX_MARK, &nwas, was, sizeof(was[0]), TRK_DAYS_MAX);
	if (read_whole("place.bin", PLACE_MARK, &n, place, sizeof(place[0]), 2) && n == 2) {
		place_seq = place[0];
		place_slot = (uint16_t)place[1];
	} else {
		place_seq = DM_NO_PLACE;
		place_slot = 0;
	}
	static EXT_BSS span_t sp[SPANS_MAX];
	(void)read_whole("spans.bin", SPANS_MARK, &ns, sp, sizeof(sp[0]), SPANS_MAX);
	// What is said of each day is so if its file is as long as it was then. Only the last few can have grown since: how long the
	// others are isn't asked, which takes a card longer with each file there is in the folder
	const uint32_t last = nwas > 3 ? was[nwas - 4].day : 0;
	DIR *d = opendir(dir);
	int have = 0;
	static EXT_BSS trk_day_t now[TRK_DAYS_MAX];
	bool changed = d == NULL;
	for (struct dirent *e; d && (e = readdir(d)) && have < TRK_DAYS_MAX;) {
		uint32_t day;
		char path[120];
		struct stat st;
		if (!day_from(e->d_name, &day))
			continue;
		trk_day_t *t = NULL;
		for (uint32_t i = 0; i < nwas && !t; i++)
			if (was[i].day == day)
				t = &was[i];
		day_path(day, path, sizeof(path));
		if (t && day > last && (stat(path, &st) || (off_t)t->n * REC != st.st_size))
			t = NULL;
		if (t) {
			now[have++] = *t;
		} else if (day_work_out(day, &now[have])) {
			have++;
			changed = true;
		}
	}
	if (d)
		closedir(d);
	qsort(now, (size_t)have, sizeof(now[0]), by_day);
	changed |= (uint32_t)have != nwas;
	lock();
	memcpy(days, now, (size_t)have * sizeof(days[0]));
	ndays = have;
	memcpy(spans, sp, ns * sizeof(sp[0]));
	nspans = (int)ns;
	for (int i = 0; i < nspans; i++)
		spans[i].id = next_id++;
	state = TRKS_OPEN;
	moved();
	unlock();
	if (changed && !write_index()) {
		fail();
		return;
	}
	go_on();
}

// ---- Points that came ---------------------------------------------------------------------------------------------
static bool got(const dm_pt_t *p, int n, uint32_t seq, uint16_t slot)	// (on the cable's task)
{
	lock();
	const bool ok = taking && nin + n <= IN_MAX;
	if (ok) {
		memcpy(in + nin, p, (size_t)n * sizeof(*p));
		nin += n;
		in_seq = seq;
		in_slot = slot;
		in_new = true;
	}
	unlock();
	if (ok && poke)
		poke();
	return ok;
}
static void gone(uint32_t id)		// (on the cable's task)
{
	lock();
	gone_id = id;
	unlock();
	if (poke)
		poke();
}

static int place_of(uint32_t day)	// among the days; where it would go: -1 less that
{
	int a = 0, b = ndays;
	while (a < b) {
		const int m = (a + b) / 2;
		if (days[m].day < day)
			a = m + 1;
		else
			b = m;
	}
	return a < ndays && days[a].day == day ? a : -1 - a;
}

static uint32_t second_of(uint32_t utc, uint32_t day)	// seconds from the day's own midnight; the hour that comes twice, twice
{
	const uint32_t noon = day * 86400u + 43200u - (uint32_t)(nav_nz_utc_q(day * 86400u - 43200u) * 900);
	const uint32_t s = utc + 50400u - noon;	// (within 14 hours of noon, whatever the clocks did)
	return s % (DAY_S + 1);
}

// Points of one day, in its file. False: it can't be written
static bool append(uint32_t day, const dm_pt_t *p, int n)
{
	char path[120];
	struct stat st;
	day_path(day, path, sizeof(path));
	const bool old = stat(path, &st) == 0;
	int k = place_of(day);
	if (k < 0) {
		if (ndays >= TRK_DAYS_MAX) {	// (four years of days: the oldest makes way)
			char first[120];
			day_path(days[0].day, first, sizeof(first));
			remove(first);
			lock();
			memmove(&days[0], &days[1], sizeof(days[0]) * (size_t)(--ndays));
			unlock();
			k = place_of(day);
		}
		k = -1 - k;
		lock();
		memmove(&days[k + 1], &days[k], sizeof(days[0]) * (size_t)(ndays - k));
		day_begin(&days[k], day);
		ndays++;
		unlock();
		secs_day = TRK_ALL;
	}
	if (secs_day != day) {			// which of its seconds have a point: the same one can come twice, when the P4 was
		memset(secs, 0, sizeof(secs));	// switched off before it had noted how far it was
		int m = 0;
		dm_pt_t *q = old ? day_load(day, &m) : NULL;
		for (int i = 0; q && i < m; i++) {
			const uint32_t s = second_of(q[i].t, day);
			secs[s / 8] |= (uint8_t)(1u << s % 8);
		}
		free(q);
		secs_day = day;
	}
	FILE *f = fopen(path, old ? "r+b" : "wb");
	if (!f)
		return false;
	// (what is left of a point that was being written when the P4 was switched off is written over)
	const long end = old ? (long)(st.st_size / REC) * REC : 0;
	bool ok = fseek(f, end, SEEK_SET) == 0;
	trk_day_t d = days[k];
	int m = 0;
	for (int i = 0; i < n && ok; i++) {
		const uint32_t s = second_of(p[i].t, day);
		if (!(secs[s / 8] >> s % 8 & 1)) {
			secs[s / 8] |= (uint8_t)(1u << s % 8);
			put_point(block + REC * m++, &p[i]);
			day_add(&d, &p[i]);
		}
		if (m == 256 || (m && i == n - 1)) {
			ok = fwrite(block, REC, (size_t)m, f) == (size_t)m;
			m = 0;
		}
	}
	ok = (!m || fwrite(block, REC, (size_t)m, f) == (size_t)m) && ok;
	ok = fclose(f) == 0 && ok;
	if (!ok) {
		secs_day = TRK_ALL;
		return false;
	}
	if (d.mixed)				// not in order: worked out from all of it
		(void)day_work_out(day, &d);
	lock();
	days[k] = d;
	if (!d.n) {				// (none of them was one that can be read back)
		memmove(&days[k], &days[k + 1], sizeof(days[0]) * (size_t)(ndays - k - 1));
		ndays--;
	}
	moved();
	unlock();
	index_due = true;
	return true;
}

static bool take_in(void)
{
	lock();
	const int n = nin;
	const bool any = in_new;
	in_new = false;
	const uint32_t seq = in_seq;
	const uint16_t slot = in_slot;
	memcpy(work, in, (size_t)n * sizeof(in[0]));
	nin = 0;
	static EXT_BSS span_t sp[SPANS_MAX];
	const int ns = nspans;
	memcpy(sp, spans, sizeof(sp[0]) * (size_t)ns);
	unlock();
	if (!any)
		return false;
	// a day that was deleted here doesn't come back from the radio before it has gone from there; a point with no time has no day
	int k = 0;
	for (int i = 0; i < n; i++) {
		bool dead = !work[i].t;
		for (int s = 0; s < ns && !dead; s++)
			dead = work[i].t >= sp[s].from && work[i].t < sp[s].to;
		if (!dead)
			work[k++] = work[i];
	}
	for (int i = 0; i < k;) {
		const uint32_t day = trk_day_of(work[i].t);
		int j = i + 1;
		while (j < k && trk_day_of(work[j].t) == day)
			j++;
		if (!append(day, work + i, j - i)) {
			fail();
			return true;
		}
		i = j;
	}
	const uint32_t place[2] = { seq, slot };
	place_seq = seq;
	place_slot = slot;
	if (!write_whole("place.bin", PLACE_MARK, 2, place, sizeof(place)))
		fail();
	return true;
}

// ---- What the screens ask for ---------------------------------------------------------------------------------------
static bool delete_them(void)
{
	static EXT_BSS uint32_t d[TRK_DAYS_MAX];
	lock();
	const int n = ndel;
	memcpy(d, del, sizeof(d[0]) * (size_t)n);
	ndel = 0;
	unlock();
	if (!n)
		return false;
	// ones next to each other in the list go as one span of time, from the first point of it to just past the last
	span_t run = { 0 };
	bool ok = true;
	for (int i = 0; i <= ndays; i++) {
		bool dead = false;
		for (int k = 0; i < ndays && k < n && !dead; k++)
			dead = d[k] == days[i].day;
		if (dead && !run.days && nspans >= SPANS_MAX)
			dead = false;		// (trk_delete has said no to that many)
		if (dead) {
			char path[120];
			day_path(days[i].day, path, sizeof(path));
			remove(path);
			if (!run.days)
				run.from = days[i].t0;
			run.to = days[i].t1 + 1;
			run.days++;
			if (secs_day == days[i].day)
				secs_day = TRK_ALL;
			lock();
			memmove(&days[i], &days[i + 1], sizeof(days[0]) * (size_t)(ndays - i - 1));
			ndays--;
			unlock();
			i--;
		} else if (run.days) {
			lock();
			run.id = next_id++;
			spans[nspans++] = run;
			unlock();
			run = (span_t){ 0 };
		}
	}
	ok = write_whole("spans.bin", SPANS_MARK, (uint32_t)nspans, spans, sizeof(spans[0]) * (size_t)nspans) && write_index();
	lock();
	moved();
	unlock();
	if (!ok)
		fail();
	next_span();
	return true;
}

static bool span_gone(void)
{
	lock();
	const uint32_t id = gone_id;
	gone_id = 0;
	int k = 0;
	while (k < nspans && spans[k].id != id)
		k++;
	const bool any = id && k < nspans;
	if (any) {
		memmove(&spans[k], &spans[k + 1], sizeof(spans[0]) * (size_t)(nspans - k - 1));
		nspans--;
		moved();
	}
	unlock();
	if (!any)
		return false;
	if (!write_whole("spans.bin", SPANS_MARK, (uint32_t)nspans, spans, sizeof(spans[0]) * (size_t)nspans))
		fail();
	next_span();
	return true;
}

static bool read_one(void)
{
	lock();
	const bool asked = one.asked;
	const uint32_t day = one.day;
	one.asked = false;
	unlock();
	if (!asked)
		return false;
	int n;
	dm_pt_t *p = day_load(day, &n);
	lock();
	if (one.day == day && !one.asked) {
		free(one.p);
		one.p = p;
		one.n = n;
		one.done = true;
		p = NULL;
	}
	moved();
	unlock();
	free(p);
	return true;
}

static void deg(char *b, size_t n, int32_t v)
{
	const uint32_t a = v < 0 ? (uint32_t)-(int64_t)v : (uint32_t)v;
	snprintf(b, n, "%s%u.%07u", v < 0 ? "-" : "", (unsigned)(a / 10000000u), (unsigned)(a % 10000000u));
}

static void iso(char *b, size_t n, uint32_t t)
{
	int y, m, d;
	trk_ymd(t / 86400u, &y, &m, &d);
	snprintf(b, n, "%04d-%02d-%02dT%02u:%02u:%02uZ", y, m, d, (unsigned)(t % 86400u / 3600u), (unsigned)(t / 60u % 60u), (unsigned)(t % 60u));
}

static void xml(FILE *f, const char *s)
{
	for (; *s; s++)
		if (*s == '&')
			fputs("&amp;", f);
		else if (*s == '<')
			fputs("&lt;", f);
		else if (*s == '>')
			fputs("&gt;", f);
		else if ((unsigned char)*s >= 0x20 && (unsigned char)*s < 0x7F)
			fputc(*s, f);
}

static bool write_gpx(FILE *f, uint32_t which)
{
	char la[20], lo[20], t[24];
	int y, m, d;
	int32_t box[4] = { INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX };	// a day has the waypoints within a couple of kilometers of it
	fputs("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<gpx version=\"1.1\" creator=\"Tropo P4\" "
	      "xmlns=\"http://www.topografix.com/GPX/1/1\">\n<metadata><name>DM-32UV", f);
	if (which != TRK_ALL) {
		const int k = place_of(which);
		if (k < 0)
			return false;
		box[0] = days[k].lat0 - 200000, box[1] = days[k].lat1 + 200000;
		box[2] = days[k].lon0 - 250000, box[3] = days[k].lon1 + 250000;
		trk_ymd(which, &y, &m, &d);
		fprintf(f, " %04d-%02d-%02d", y, m, d);
	}
	fputs("</name></metadata>\n", f);
	dm_wpt_t *w = malloc(sizeof(*w) * DM_WPTS_MAX);
	const int nw = w ? dm32_wpts(w, DM_WPTS_MAX) : 0;
	for (int i = 0; i < nw; i++) {
		if (w[i].lat < box[0] || w[i].lat > box[1] || w[i].lon < box[2] || w[i].lon > box[3])
			continue;
		deg(la, sizeof(la), w[i].lat);
		deg(lo, sizeof(lo), w[i].lon);
		fprintf(f, "<wpt lat=\"%s\" lon=\"%s\">", la, lo);
		if (w[i].alt_m != INT16_MIN)
			fprintf(f, "<ele>%d</ele>", w[i].alt_m);
		if (w[i].time) {
			iso(t, sizeof(t), w[i].time);
			fprintf(f, "<time>%s</time>", t);
		}
		fputs("<name>", f);
		if (w[i].name[0])
			xml(f, w[i].name);
		else
			fprintf(f, "%03u", w[i].number);
		fputs("</name></wpt>\n", f);
	}
	free(w);
	for (int k = 0; k < ndays; k++) {
		if (which != TRK_ALL && days[k].day != which)
			continue;
		int n;
		dm_pt_t *p = day_load(days[k].day, &n);
		if (!p)
			continue;
		trk_ymd(days[k].day, &y, &m, &d);
		fprintf(f, "<trk><name>%04d-%02d-%02d</name><trkseg>\n", y, m, d);
		for (int i = 0; i < n; i++) {
			if (i && (p[i].seg || p[i].t - p[i - 1].t > GAP_S))
				fputs("</trkseg><trkseg>\n", f);
			deg(la, sizeof(la), p[i].lat);
			deg(lo, sizeof(lo), p[i].lon);
			iso(t, sizeof(t), p[i].t);
			fprintf(f, "<trkpt lat=\"%s\" lon=\"%s\">", la, lo);
			if (p[i].alt != INT16_MIN)
				fprintf(f, "<ele>%d</ele>", p[i].alt);
			fprintf(f, "<time>%s</time></trkpt>\n", t);
		}
		fputs("</trkseg></trk>\n", f);
		free(p);
		if (ferror(f))
			return false;
	}
	fputs("</gpx>\n", f);
	return !ferror(f);
}

static bool make_gpx(void)
{
	lock();
	const bool on = gpx.state == TRKG_WRITING;
	const uint32_t which = gpx.day;
	unlock();
	if (!on)
		return false;
	char name[40], path[100];
	int y, m, d;
	if (which == TRK_ALL) {
		snprintf(name, sizeof(name), "dm32-all.gpx");
	} else {
		trk_ymd(which, &y, &m, &d);
		snprintf(name, sizeof(name), "dm32-%04d-%02d-%02d.gpx", y, m, d);
	}
	snprintf(path, sizeof(path), "%s/inbox", at.root);
	mkdir(path, 0775);
	snprintf(path, sizeof(path), "%s/inbox/%s", at.root, name);
	FILE *f = at.is ? fopen(path, "wb") : NULL;
	if (f)
		setvbuf(f, NULL, _IOFBF, 8192);
	bool ok = f && write_gpx(f, which);
	if (f)
		ok = fclose(f) == 0 && ok;
	if (f && !ok)
		remove(path);
	lock();
	gpx.state = ok ? TRKG_WRITTEN : TRKG_FAILED;
	snprintf(gpx.name, sizeof(gpx.name), "%s", name);
	moved();
	unlock();
	return true;
}

// ---- The task -------------------------------------------------------------------------------------------------------
bool trk_work(void)
{
	lock();
	const bool other = want.is != at.is || (want.is && (strcmp(want.uid, at.uid) || strcmp(want.root, at.root) || want.gen != at.gen));
	at.here = want.here;
	const uint8_t s = state;
	unlock();
	if (other) {
		if (at.is && index_due && s == TRKS_OPEN && !strcmp(want.root, at.root) && want.gen == at.gen)
			write_index();
		open_it();
		return true;
	}
	if (!at.is)
		return false;
	if (s == TRKS_FAILED) {
		if (hw_ms() - failed_ms < AGAIN_MS)
			return false;
		open_it();
		return true;
	}
	dm_trk_t t;
	dm32_trk(&t);
	if (at.here && !t.on)			// this one is on the cable now, or has been found again since the last look
		go_on();
	if (take_in() || span_gone() || delete_them() || read_one() || make_gpx())
		return true;
	if (index_due && (hw_ms() - index_ms > INDEX_MS || !at.here)) {
		if (!write_index())
			fail();
		return true;
	}
	return false;
}

void trk_start(void (*p)(void), const char *uid)
{
	poke = p;
	snprintf(want.uid, sizeof(want.uid), "%s", uid);
	dm32_trk_to(got, gone);
}

void trk_which(const char *uid, const char *root, uint32_t gen)
{
	static uint32_t index_poke;
	bool wake = false;
	lock();
	const char *u = uid[0] ? uid : want.uid;
	const bool is = u[0] && root;
	if (is != want.is || strcmp(u, want.uid) || (root && strcmp(root, want.root)) || gen != want.gen || want.here != (uid[0] != 0)) {
		if (u != want.uid)
			snprintf(want.uid, sizeof(want.uid), "%s", u);
		snprintf(want.root, sizeof(want.root), "%s", root ? root : "");
		want.gen = gen;
		want.is = is;
		want.here = uid[0] != 0;
		wake = true;
	}
	if (hw_ms() - index_poke > INDEX_MS) {	// (what is done by the clock: the list written down, another try)
		index_poke = hw_ms();
		wake |= index_due || state == TRKS_FAILED;
	}
	unlock();
	if (wake && poke)
		poke();
}

// ---- For the screens ----------------------------------------------------------------------------------------------
int trk_state(void) { return state; }
uint32_t trk_serial(void) { return serial; }
int trk_days(void) { return ndays; }

bool trk_day(int i, trk_day_t *d)
{
	lock();
	const bool ok = i >= 0 && i < ndays;
	if (ok)
		*d = days[ndays - 1 - i];
	unlock();
	return ok;
}

int trk_find(uint32_t day)
{
	lock();
	const int k = place_of(day), n = ndays;
	unlock();
	return k < 0 ? -1 : n - 1 - k;
}

void trk_all(uint32_t *points, float *dist)
{
	*points = 0;
	*dist = 0;
	lock();
	for (int i = 0; i < ndays; i++) {
		*points += days[i].n;
		*dist += days[i].dist;
	}
	unlock();
}

void trk_read(uint32_t day)
{
	lock();
	free(one.p);
	one.p = NULL;
	one.day = day;
	one.asked = true;
	one.done = false;
	unlock();
	if (poke)
		poke();
}

dm_pt_t *trk_take(uint32_t day, int *n)
{
	dm_pt_t *p = NULL;
	*n = 0;
	lock();
	if (one.done && one.day == day) {
		p = one.p;
		*n = one.p ? one.n : -1;
		one.p = NULL;
		one.done = false;
	}
	unlock();
	return p;
}

bool trk_delete(const uint32_t *d, int n)
{
	int runs = 0;
	bool was = false;
	lock();
	for (int i = 0; i < ndays; i++) {
		bool dead = false;
		for (int k = 0; k < n && !dead; k++)
			dead = d[k] == days[i].day;
		runs += dead && !was;
		was = dead;
	}
	const bool ok = nspans + runs <= SPANS_MAX && ndel + n <= TRK_DAYS_MAX;
	for (int i = 0; i < n && ok; i++)
		del[ndel++] = d[i];
	unlock();
	if (ok && poke)
		poke();
	return ok;
}

int trk_undeleted(void)
{
	lock();
	int n = 0;
	for (int i = 0; i < nspans; i++)
		n += (int)spans[i].days;
	unlock();
	return n;
}

void trk_gpx(uint32_t day)
{
	lock();
	gpx.day = day;
	gpx.state = TRKG_WRITING;
	unlock();
	if (poke)
		poke();
}

int trk_gpx_state(char *name, size_t n)
{
	lock();
	const int s = gpx.state;
	if (name)
		snprintf(name, n, "%s", gpx.name);
	unlock();
	return s;
}

void trk_gpx_seen(void)
{
	lock();
	if (gpx.state != TRKG_WRITING)
		gpx.state = TRKG_NONE;
	unlock();
}

#ifndef ESP_PLATFORM
void trk_forget_all_of_it(void)
{
	free(one.p);
	memset(&one, 0, sizeof(one));
	memset(&gpx, 0, sizeof(gpx));
	memset(&want, 0, sizeof(want));
	memset(&at, 0, sizeof(at));
	ndays = nin = ndel = nspans = 0;
	state = TRKS_NONE;
	in_new = taking = index_due = false;
	gone_id = 0;
	secs_day = TRK_ALL;
}
#endif
