// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "sats.h"
#include "app.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "satlist.inc"

#define KNOWN (int)(sizeof(sat_known) / sizeof(sat_known[0]))
#define OTHERS (SATS_SETS - KNOWN)	// so many of the sets can be of ones that aren't in the list: all of those have room
#define EPOCH_2000 946684800.0
#define AHEAD_S (3 * 86400u)		// elements dated further ahead than this: the clock is wrong, or they are
#define FILE_MAX (3u << 20)
#define FILES 8				// files in sat/ that are read
#define WANTED_MS 4000u			// asked for this long ago and not since: nobody waits for it any more
#define NONE_S 900			// no pass in a day: looked for again after this

typedef struct { uint32_t norad, epoch; char name[SATS_NAME + 1], l1[70], l2[70]; } set_t;

static void (*poke_)(void);
// ---- Under the app's lock ----
static EXT_BSS set_t sets[SATS_SETS];	// by their numbers
static int nsets;
static sats_state_t st;
static bool started, look_card, save_due;
static struct { bool is; double lat, lon, alt; int low; sat_place_t p; } from;
static uint32_t stamp = 1;		// moves with whatever makes the passes other ones
typedef struct { int sat; uint32_t stamp, asked_ms; double at; bool asked, done, any; uint8_t how; sat_pass_t p; } next_t;
#define NEXTS (KNOWN + SATS_SETS)
static EXT_BSS next_t nexts[NEXTS];	// the list's own first, then the others as their sets lie
static struct { int sat; uint32_t stamp, asked_ms; int n; bool asked, all; double to, again; sat_pass_t p[SATS_PASSES]; } days;
static struct { int sat, n; sat_pass_t p[SATS_PASSES]; } shown;	// all of them as they were last, while they are worked out again
// ---- The files' task alone ----
static bool loaded, failed;
static uint32_t again_ms;
static struct { char name[40]; uint32_t size, when; } had[FILES];

static void poke(void) { if (poke_) poke_(); }

double sats_now(void)
{
	const uint32_t t = app_time();
	return t ? t + EPOCH_2000 : 0;
}

// ---- The list, and the sets of elements ---------------------------------------------------------------------------
int sats_known(void) { return KNOWN; }
const char *sats_as_of(void) { return SAT_LIST_AS_OF; }

static int find(uint32_t norad)		// its set; below 0: there is none, and -1 - that is where it would be
{
	int a = 0, b = nsets;
	while (a < b) {
		const int m = (a + b) / 2;
		if (sets[m].norad < norad)
			a = m + 1;
		else
			b = m;
	}
	return a < nsets && sets[a].norad == norad ? a : -1 - a;
}

static int listed(uint32_t norad)
{
	for (int i = 0; i < KNOWN && norad; i++)
		if (sat_known[i].norad == norad)
			return i;
	return -1;
}

static uint32_t number(int sat) { return sat < 0 ? 0 : sat < KNOWN ? sat_known[sat].norad : sat > SATS_OTHER ? (uint32_t)sat - SATS_OTHER : 0; }

int sats_others(int *out, int max)
{
	int n = 0;
	app_lock();
	for (int i = 0; i < nsets && n < max; i++)
		if (listed(sets[i].norad) < 0)
			out[n++] = SATS_OTHER + (int)sets[i].norad;
	app_unlock();
	return n;
}

bool sats_get(int sat, sat_t *s)
{
	memset(s, 0, sizeof(*s));
	s->norad = number(sat);
	s->k = sat >= 0 && sat < KNOWN ? &sat_known[sat] : NULL;
	if (s->k)
		snprintf(s->name, sizeof(s->name), "%s", s->k->id);
	app_lock();
	const int i = s->norad ? find(s->norad) : -1;
	if (i >= 0) {
		s->has = true;
		s->epoch = sets[i].epoch;
		if (!s->k)
			snprintf(s->name, sizeof(s->name), "%s", sets[i].name);
	}
	app_unlock();
	if (!s->name[0])
		snprintf(s->name, sizeof(s->name), "#%u", (unsigned)s->norad);
	return s->k || i >= 0;
}

int sats_of(uint32_t norad)
{
	const int k = listed(norad);
	if (k >= 0 || !norad)
		return k;
	app_lock();
	const bool is = find(norad) >= 0;
	app_unlock();
	return is ? SATS_OTHER + (int)norad : -1;
}

int sats_named(const char *id)
{
	for (int i = 0; i < KNOWN; i++)
		if (!strcmp(sat_known[i].id, id))
			return i;
	return -1;
}

int sats_modes(int sat, sat_mode_t *m, int max)
{
	int n = 0;
	for (; sat >= 0 && sat < KNOWN && n < sat_known[sat].n && n < max; n++)
		m[n] = sat_modes[sat_known[sat].first + n];
	return n;
}

bool sats_lines(int sat, char l1[70], char l2[70])
{
	const uint32_t norad = number(sat);
	app_lock();
	const int i = norad ? find(norad) : -1;
	if (i >= 0) {
		memcpy(l1, sets[i].l1, 70);
		memcpy(l2, sets[i].l2, 70);
	}
	app_unlock();
	return i >= 0;
}

bool sats_rec(int sat, sat_rec_t *r)
{
	char a[70], b[70];
	return sats_lines(sat, a, b) && sat_read(a, b, r);
}

// ---- A text of them -----------------------------------------------------------------------------------------------
struct sats_feed {
	char was[72], one[72], line[72];	// the line before, a first line that waits for its second, and the one that is coming in
	int len, n, room;
	bool too_long, has_one, own;		// own: the ones kept here, read back: what they are dated isn't looked at
	uint32_t now;
	sats_fed_t r;
	set_t *s;
};

sats_feed_t *sats_feed(void)
{
	sats_feed_t *f = calloc(1, sizeof(*f));
	const double now = sats_now();
	if (f)
		f->now = (uint32_t)now;
	return f;
}

static void name_of(char *out, const char *line)	// "0 " is before it as some sites write them; a line of a bulletin's head isn't one
{
	size_t n = 0;
	bool gap = false;
	out[0] = 0;
	if (line[0] == '0' && line[1] == ' ')
		line += 2;
	if (strlen(line) > 40)
		return;
	for (; *line && n < SATS_NAME; line++) {
		if (*line <= ' ' || *line > '~') {
			gap = n > 0;
			continue;
		}
		if (gap && n < SATS_NAME - 1)
			out[n++] = ' ';
		gap = false;
		out[n++] = *line;
	}
	out[n] = 0;
	if (!strcmp(out, "-"))			// (one kept here that has none)
		out[0] = 0;
}

static void took_line(sats_feed_t *f)
{
	char *l = f->line;
	while (f->len && (l[f->len - 1] == ' ' || l[f->len - 1] == '\r' || l[f->len - 1] == '\t'))
		f->len--;
	l[f->len] = 0;
	f->len = 0;
	if (f->too_long) {			// (nothing of this kind)
		f->too_long = f->has_one = false;
		f->was[0] = 0;
		return;
	}
	if (l[0] == '1' && l[1] == ' ') {
		memcpy(f->one, l, sizeof(f->one));
		f->has_one = true;
		return;
	}
	if (l[0] == '2' && l[1] == ' ' && f->has_one) {
		sat_rec_t r;
		set_t s;
		memset(&s, 0, sizeof(s));
		f->has_one = false;
		if (f->n >= SATS_SETS && listed((uint32_t)strtoul(l + 2, NULL, 10)) < 0) {
			f->r.left++;		// (a file of every satellite there is: the ones in the list, wherever they are in it)
		} else if (!sat_read(f->one, l, &r) || r.norad > 99999) {
			f->r.refused++;
		} else if (!f->own && f->now && r.epoch > (double)f->now + AHEAD_S) {
			f->r.ahead++;
		} else {
			s.norad = r.norad;
			s.epoch = r.epoch > 0 ? (uint32_t)r.epoch : 0;
			name_of(s.name, f->was);
			memcpy(s.l1, f->one, 70);
			memcpy(s.l2, l, 70);
			if (f->n == f->room && f->room < 4 * SATS_SETS) {
				set_t *p = realloc(f->s, sizeof(*p) * (size_t)(f->room + 64));
				if (p) {
					f->s = p;
					f->room += 64;
				}
			}
			if (f->n < f->room)
				f->s[f->n++] = s;
			else
				f->r.left++;
		}
		f->was[0] = 0;
		return;
	}
	f->has_one = false;
	memcpy(f->was, l, sizeof(f->was));
}

void sats_feed_add(sats_feed_t *f, const char *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (b[i] == '\n') {
			took_line(f);
		} else if (f->len < (int)sizeof(f->line) - 1) {
			f->line[f->len++] = b[i];
		} else if (b[i] != ' ' && b[i] != '\r' && b[i] != '\t') {
			f->too_long = true;
		}
	}
}

void sats_feed_end(sats_feed_t *f, sats_fed_t *r)
{
	if (!f)
		return;
	if (f->len)
		took_line(f);
	int others = 0;
	app_lock();
	for (int i = 0; i < nsets; i++)
		others += listed(sets[i].norad) < 0;
	for (int k = 0; r && k < f->n; k++) {
		const set_t *s = &f->s[k];
		int i = find(s->norad);
		f->r.sets++;
		if (i >= 0) {
			set_t *o = &sets[i];
			if (s->epoch < o->epoch || (!strcmp(s->l1, o->l1) && !strcmp(s->l2, o->l2)))
				continue;
			char name[sizeof(o->name)];
			memcpy(name, o->name, sizeof(name));
			*o = *s;
			if (!s->name[0])
				memcpy(o->name, name, sizeof(name));
		} else {
			const bool other = listed(s->norad) < 0;
			if (other && others >= OTHERS) {
				f->r.left++;
				f->r.sets--;
				continue;
			}
			others += other;
			i = -1 - i;
			memmove(&sets[i + 1], &sets[i], sizeof(*sets) * (size_t)(nsets - i));
			sets[i] = *s;
			nsets++;
		}
		f->r.changed++;
	}
	if (f->r.changed) {
		st.serial++;
		stamp++;
		save_due |= !f->own;
	}
	st.sets = nsets;
	st.newest = 0;
	for (int i = 0; i < nsets; i++)
		st.newest = sets[i].epoch > st.newest ? sets[i].epoch : st.newest;
	const bool write = save_due;
	app_unlock();
	if (r)
		*r = f->r;
	free(f->s);
	free(f);
	if (write)
		poke();
}

void sats_state(sats_state_t *s)
{
	app_lock();
	*s = st;
	app_unlock();
}

void sats_look(void)
{
	app_lock();
	look_card = true;
	if (st.card != SATS_CARD_LOOKING)
		st.card = SATS_CARD_LOOKING;
	app_unlock();
	poke();
}

// ---- Files --------------------------------------------------------------------------------------------------------
static void stands(int state)
{
	app_lock();
	st.state = (uint8_t)state;
	app_unlock();
}

static bool read_file(const char *path, sats_fed_t *r, bool own)
{
	FILE *f = fopen(path, "rb");
	sats_feed_t *in = f ? sats_feed() : NULL;
	char *b = in ? malloc(4096) : NULL;
	size_t n = 0, all = 0;
	if (in)
		in->own = own;
	while (b && all < FILE_MAX && (n = fread(b, 1, 4096, f)) > 0) {
		sats_feed_add(in, b, n);
		all += n;
	}
	const bool ok = b && !ferror(f);
	free(b);
	if (f)
		fclose(f);
	sats_feed_end(in, ok ? r : NULL);
	return ok;
}

static bool names(char *fresh, char *old, size_t n)
{
	const char *r = hw_flash_root();
	if (!r)
		return false;
	snprintf(fresh, n, "%s/sats.new", r);
	snprintf(old, n, "%s/sats.txt", r);
	return true;
}

static void load(void)
{
	char fresh[64], old[64];
	sats_fed_t r;
	if (!names(fresh, old, sizeof(old)))
		return;
	stands(SATS_READING);
	// (it was switched off as they were written: the new file is whole only if it has its last line)
	(void)read_file(old, &r, true);
	(void)read_file(fresh, &r, true);
	stands(SATS_READY);
}

static bool save(void)
{
	char fresh[64], old[64];
	if (!names(fresh, old, sizeof(old)))
		return false;
	FILE *f = fopen(fresh, "wb");
	if (!f)
		return false;
	bool ok = true;
	for (int i = 0; ok; i++) {
		set_t s;
		app_lock();
		const bool is = i < nsets;
		if (is)
			s = sets[i];
		app_unlock();
		if (!is)
			break;
		ok = fprintf(f, "%s\n%s\n%s\n", s.name[0] ? s.name : "-", s.l1, s.l2) > 0;
	}
	ok = fclose(f) == 0 && ok;
	if (!ok) {
		remove(fresh);
		return false;
	}
	remove(old);
	return rename(fresh, old) == 0;
}

static bool ends(const char *name, const char *with)
{
	const size_t n = strlen(name), w = strlen(with);
	return n > w && !strcasecmp(name + n - w, with);
}

static void card(void)			// every file of them in sat/ that wasn't read before, or has changed since
{
	const char *root = hw_sd_ok() ? hw_sd_root() : NULL;
	char dir[80], path[160];
	int how = root ? SATS_CARD_EMPTY : SATS_CARD_NO_CARD;
	sats_fed_t sum, r;
	char last[40] = "";
	memset(&sum, 0, sizeof(sum));
	snprintf(dir, sizeof(dir), "%s/sat", root ? root : "");
	DIR *d = root ? opendir(dir) : NULL;
	const struct dirent *e;
	int seen = 0;
	while (d && (e = readdir(d)) && seen < FILES) {
		struct stat s;
		if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof(had[0].name) || !(ends(e->d_name, ".txt") || ends(e->d_name, ".tle") ||
		    ends(e->d_name, ".kep")))
			continue;
		snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		if (stat(path, &s) || !S_ISREG(s.st_mode))
			continue;
		seen++;
		int slot = 0;
		while (slot < FILES - 1 && had[slot].name[0] && strcmp(had[slot].name, e->d_name))
			slot++;
		if (!strcmp(had[slot].name, e->d_name) && had[slot].size == (uint32_t)s.st_size && had[slot].when == (uint32_t)s.st_mtime) {
			how = how == SATS_CARD_READ ? how : SATS_CARD_OLD;
			continue;
		}
		if (!read_file(path, &r, false))
			continue;
		snprintf(had[slot].name, sizeof(had[slot].name), "%s", e->d_name);
		had[slot].size = (uint32_t)s.st_size;
		had[slot].when = (uint32_t)s.st_mtime;
		snprintf(last, sizeof(last), "%s", e->d_name);
		how = SATS_CARD_READ;
		sum.sets += r.sets;
		sum.changed += r.changed;
		sum.refused += r.refused;
		sum.ahead += r.ahead;
		sum.left += r.left;
	}
	if (d)
		closedir(d);
	app_lock();
	st.card = (uint8_t)how;
	if (how == SATS_CARD_READ) {
		st.fed = sum;
		snprintf(st.file, sizeof(st.file), "%s", last);
	}
	st.state = SATS_READY;
	app_unlock();
}

// ---- Passes -------------------------------------------------------------------------------------------------------
void sats_from(double lat, double lon, double alt_m, int low)
{
	app_lock();
	if (!from.is || fabs(lat - from.lat) > 0.01 || fabs(lon - from.lon) > 0.01 || fabs(alt_m - from.alt) > 200 || low != from.low) {
		from.is = true;
		from.lat = lat;
		from.lon = lon;
		from.alt = alt_m;
		from.low = low;
		sat_place(&from.p, lat, lon, alt_m);
		stamp++;
	}
	app_unlock();
}

void sats_nowhere(void)
{
	app_lock();
	from.is = false;
	app_unlock();
}

bool sats_place(sat_place_t *p)
{
	app_lock();
	const bool is = from.is;
	*p = from.p;
	app_unlock();
	return is;
}

static next_t *slot_of(int sat)		// under the lock
{
	if (sat >= 0 && sat < KNOWN)
		return &nexts[sat];
	const int i = sat > SATS_OTHER ? find((uint32_t)sat - SATS_OTHER) : -1;
	return i >= 0 ? &nexts[KNOWN + i] : NULL;
}

static bool stale(const next_t *n, double t)	// under the lock: it isn't what it would be now
{
	return !n->done || n->stamp != stamp || (n->any ? t >= n->p.los : n->how == SN_NONE && fabs(t - n->at) > NONE_S);
}

int sats_next(int sat, sat_pass_t *p)
{
	const double t = sats_now();
	if (!t)
		return SN_NO_TIME;
	int how = SN_NO_SET;
	bool ask = false;
	app_lock();
	const uint32_t norad = number(sat);
	next_t *n = slot_of(sat);
	if (!norad || !n || find(norad) < 0) {
		how = SN_NO_SET;
	} else if (!from.is) {
		how = SN_NOWHERE;
	} else {
		if (n->sat != sat) {		// (the sets have moved: this was another one's)
			memset(n, 0, sizeof(*n));
			n->sat = sat;
		}
		if (stale(n, t)) {
			n->asked = ask = true;
			n->asked_ms = hw_ms();
		}
		// (worked out for a place a little way off, or from older elements, it is still about right until the new one is there)
		if (n->done && n->any && t < n->p.los) {
			how = SN_PASS;
			*p = n->p;
		} else {
			how = n->done && !stale(n, t) ? n->how : SN_WORKING;
		}
	}
	app_unlock();
	if (ask)
		poke();
	return how;
}

int sats_waiting(void)
{
	int k = 0;
	const uint32_t ms = hw_ms();
	app_lock();
	for (int i = 0; i < NEXTS; i++)
		k += nexts[i].asked && ms - nexts[i].asked_ms < WANTED_MS;
	app_unlock();
	return k;
}

static int ahead(sat_pass_t *p, int n, double t)	// the ones that aren't over yet
{
	int over = 0;
	while (over < n && p[over].los <= t)
		over++;
	if (over)
		memmove(p, p + over, sizeof(*p) * (size_t)(n - over));
	return n - over;
}

int sats_passes(int sat, sat_pass_t *p, int max, bool *all)
{
	const double t = sats_now();
	*all = false;
	if (!t)
		return 0;
	app_lock();
	const bool other = days.sat != sat || days.stamp != stamp;
	if (other) {
		if (days.sat != sat)
			shown.n = 0;
		days.sat = shown.sat = sat;
		days.stamp = stamp;
		days.n = 0;
	}
	const int was = days.n;
	days.n = ahead(days.p, days.n, t);
	shown.n = ahead(shown.p, shown.n, t);
	if (other || days.n < was || (days.all && t > days.again)) {	// (the end of the two days has moved on: is there one more?)
		days.all = false;
		days.to = t + 2 * SATS_DAY_S;
	}
	days.asked = !days.all;
	days.asked_ms = hw_ms();
	if (days.all) {
		shown.n = days.n;
		memcpy(shown.p, days.p, sizeof(shown.p));
	}
	const bool old = days.n < shown.n;	// (for where it was a moment ago they are still about right)
	int n = old ? shown.n : days.n;
	n = n < max ? n : max;
	memcpy(p, old ? shown.p : days.p, sizeof(*p) * (size_t)n);
	*all = days.all;
	const bool ask = days.asked;
	app_unlock();
	if (ask)
		poke();
	return n;
}

static bool one_pass(void)		// of one that somebody waits for. False: nobody does
{
	const double t = sats_now();
	const uint32_t ms = hw_ms();
	int sat = -1;
	uint32_t with = 0;
	sat_place_t at;
	int low = 0;
	if (!t)
		return false;
	app_lock();
	for (int i = 0; i < NEXTS && sat < 0; i++) {
		if (!nexts[i].asked)
			continue;
		if (ms - nexts[i].asked_ms >= WANTED_MS || !from.is || slot_of(nexts[i].sat) != &nexts[i])	// (that: the sets have moved)
			nexts[i].asked = false;
		else
			sat = nexts[i].sat;
	}
	with = stamp;
	at = from.p;
	low = from.low;
	app_unlock();
	if (sat < 0)
		return false;
	sat_rec_t r;
	sat_pass_t p;
	memset(&p, 0, sizeof(p));
	const bool ok = sats_rec(sat, &r), any = ok && !r.deep && sat_pass(&r, &at, t, t + SATS_DAY_S, (float)low, &p);
	app_lock();
	next_t *n = slot_of(sat);
	if (n && n->sat == sat) {
		n->asked = false;
		n->done = true;
		n->any = any;
		n->how = !ok ? SN_BAD_SET : r.deep ? SN_HIGH : any ? SN_PASS : SN_NONE;
		n->p = p;
		n->at = t;
		n->stamp = with;		// (if that has moved meanwhile it is asked for again)
	}
	st.serial++;
	app_unlock();
	return true;
}

static bool more_days(void)		// the next pass of the one whose two days somebody looks at
{
	const double t = sats_now();
	app_lock();
	const bool go = days.asked && !days.all && hw_ms() - days.asked_ms < WANTED_MS && from.is && t > 0;
	const int sat = days.sat, n = days.n, low = from.low;
	const uint32_t with = days.stamp;
	const double after = n ? days.p[n - 1].los + 1 : t;
	const double to = days.to;
	const sat_place_t at = from.p;
	if (!go)
		days.asked = false;
	app_unlock();
	if (!go)
		return false;
	sat_rec_t r;
	sat_pass_t p;
	const bool any = n < SATS_PASSES && sats_rec(sat, &r) && !r.deep && sat_pass(&r, &at, after, to, (float)low, &p);
	app_lock();
	if (days.sat == sat && days.stamp == with && days.n == n) {
		if (any)
			days.p[days.n++] = p;
		days.all = !any || days.n == SATS_PASSES;
		days.again = t + NONE_S;
	}
	st.serial++;
	app_unlock();
	return true;
}

// ---- Its life -----------------------------------------------------------------------------------------------------
bool sats_work(void)
{
	if (!started)
		return false;
	if (!loaded) {
		loaded = true;
		load();
		return true;
	}
	app_lock();
	const bool look = look_card, write = save_due || (failed && (int32_t)(hw_ms() - again_ms) >= 0);
	look_card = false;
	if (look)
		st.state = SATS_READING;
	else
		save_due = false;
	app_unlock();
	if (look) {
		card();
		return true;
	}
	if (write) {
		failed = !save();
		again_ms = hw_ms() + 60000u;
		stands(failed ? SATS_FAILED : SATS_READY);
		return true;
	}
	return more_days() || one_pass();
}

void sats_start(void (*p)(void))
{
	poke_ = p;
	if (started)
		return;
	started = true;
	days.sat = -1;
	app_lock();
	st.state = SATS_READING;
	app_unlock();
	poke();
}

#ifndef ESP_PLATFORM
void sats_forget_all_of_it(void)
{
	nsets = 0;
	memset(&st, 0, sizeof(st));
	memset(nexts, 0, sizeof(nexts));
	memset(&days, 0, sizeof(days));
	memset(&shown, 0, sizeof(shown));
	memset(&from, 0, sizeof(from));
	memset(had, 0, sizeof(had));
	started = look_card = save_due = loaded = failed = false;
}
#endif
