// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The satellites as the P4 keeps them (main/p4/sats.c), with real files: the list it has built in, elements in every shape they
// are published in and in ones they aren't, from the card and in pieces, newer over older and never the other way, there again
// once it has been switched off and on; and passes worked out a piece at a time, the same as all at once
//
//   test_sats <a folder it can use>
#include "sats.h"
#include "app.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// ---- What it runs on ------------------------------------------------------------------------------------------------
static uint32_t t_ms = 1000, clock_s = 851628600u;	// 2026-12-26 19:30 UTC
static char card[200], flash[200];
static bool has_card = true;
static int locked;
uint32_t hw_ms(void) { return t_ms; }
uint32_t app_time(void) { return clock_s; }
void app_lock(void) { CHECK(!locked); locked++; }
void app_unlock(void) { locked--; }
bool hw_sd_ok(void) { return has_card; }
const char *hw_sd_root(void) { return card; }
const char *hw_flash_root(void) { return flash[0] ? flash : NULL; }
static int pokes;
static void poke(void) { pokes++; }
static void work(void) { for (int i = 0; i < 5000 && sats_work(); i++) t_ms += 20; }
static void off_and_on(void) { sats_forget_all_of_it(); sats_start(poke); work(); }

static void sh(const char *what, const char *path)
{
	char b[400];
	snprintf(b, sizeof(b), what, path);
	CHECK(!system(b));
}

static uint32_t rnd(uint32_t n) { return n ? (uint32_t)rand() % n : 0; }

// A set that can be: day is of 2026, incl and motion the orbit's
static void lines(char *a, char *b, uint32_t norad, double day, double incl, double motion)
{
	snprintf(a, 80, "1 %05uU 98067A   26%012.8f  .00001000  00000-0  10000-3 0  999", (unsigned)norad % 100000u, day);
	snprintf(b, 80, "2 %05u %8.4f %03u.0000 0005000  10.0000  20.0000 %11.8f12345", (unsigned)norad % 100000u, incl, (unsigned)norad % 360u, motion);
	for (int k = 0; k < 2; k++) {
		char *l = k ? b : a;
		int sum = 0;
		CHECK(strlen(l) == 68);
		for (int i = 0; i < 68; i++)
			sum += l[i] >= '0' && l[i] <= '9' ? l[i] - '0' : l[i] == '-';
		l[68] = (char)('0' + sum % 10);
		l[69] = 0;
	}
}

static int add(char *t, int n, const char *name, uint32_t norad, double day, const char *end)
{
	char a[80], b[80];
	lines(a, b, norad, day, 97.4, 15.2);
	if (name)
		n += sprintf(t + n, "%s%s", name, end);
	return n + sprintf(t + n, "%s%s%s%s", a, end, b, end);
}

static sats_fed_t feed(const char *t, size_t n, int piece)
{
	sats_fed_t r;
	sats_feed_t *f = sats_feed();
	for (size_t i = 0; i < n;) {
		size_t k = piece > 0 ? (size_t)piece : 1 + rnd(200);
		k = k < n - i ? k : n - i;
		sats_feed_add(f, t + i, k);
		i += k;
	}
	sats_feed_end(f, &r);
	return r;
}

static void put(const char *dir, const char *name, const char *t, size_t n, int age)
{
	char path[300];
	snprintf(path, sizeof(path), "%s/sat", dir);
	mkdir(path, 0777);
	snprintf(path, sizeof(path), "%s/sat/%s", dir, name);
	FILE *f = fopen(path, "wb");
	CHECK(f && fwrite(t, 1, n, f) == n);
	if (f)
		fclose(f);
	const struct utimbuf when = { 1798000000 - age, 1798000000 - age };
	utime(path, &when);
}

static uint32_t epoch_of(double day) { return (uint32_t)(1767225600.0 + (day - 1) * 86400.0); }	// 2026-01-01
static sat_t S1;
static uint32_t have(uint32_t norad)	// what time the elements are for that it has of it; 0: none
{
	const int i = sats_of(norad);
	return i >= 0 && sats_get(i, &S1) && S1.has ? S1.epoch : 0;
}

static void test_list(void)
{
	const int n = sats_known();
	int modes = 0, fm = 0;
	CHECK(n >= 60 && n < SATS_OTHER);
	for (int i = 0; i < n; i++) {
		sat_t a, b;
		sat_mode_t m[8];
		CHECK(sats_get(i, &a) && a.k && a.name[0] && !a.has);
		CHECK(sats_named(a.k->id) == i && (!a.norad || sats_of(a.norad) == i));
		for (int k = 0; k < i; k++)
			CHECK(sats_get(k, &b) && strcmp(a.name, b.name) && (!a.norad || a.norad != b.norad));
		const int c = sats_modes(i, m, 8);
		CHECK(c == a.k->n && c >= 1 && c < 8);
		for (int k = 0; k < c; k++) {
			CHECK(m[k].id && m[k].label && m[k].kind <= SK_OTHER && (!m[k].up_hi || m[k].up_hi > m[k].up) && m[k].tone < 2600);
			for (int j = 0; j < k; j++)
				CHECK(strcmp(m[k].id, m[j].id));
			fm += m[k].kind == SK_FM;
		}
		modes += c;
	}
	CHECK(modes >= 90 && fm >= 15 && sats_of(0) < 0 && sats_of(99998) < 0 && sats_named("Nobody") < 0 && strlen(sats_as_of()) == 10);
	CHECK(!sats_get(-1, &S1) && !sats_get(n, &S1) && !sats_get(SATS_OTHER + 77777, &S1) && sats_modes(-1, NULL, 0) == 0);
}

static void test_text(void)
{
	static char t[200000];
	char a[80], b[80];
	int n = 0;
	// as AMSAT's bulletin comes: a head, names, and a foot
	n += sprintf(t, "SB KEPS @ AMSAT $ORB26355.N\r\n2Line Orbital Elements 26355.AMSAT\r\n\r\nHR AMSAT ORBITAL ELEMENTS FOR AMATEUR SATELLITES IN NASA "
			"FORMAT\r\nFROM WA5QGD FORT WORTH,TX December 21, 2026\r\nBID: $ORB26355.N\r\n\r\nDECODE 2-LINE ELSETS WITH THE FOLLOWING KEY:\r\n"
			"1 AAAAAU 00  0  0 BBBBB.BBBBBBBB  .CCCCCCCC  00000-0  00000-0 0 DDDZ\r\n2 AAAAA EEE.EEEE FFF.FFFF GGGGGGG HHH.HHHH III.IIII "
			"JJ.JJJJJJJJKKKKKZ\r\nKEY: A-CATALOGNUM B-EPOCHTIME\r\n\r\n");
	n = add(t, n, "ISS", 25544, 355.5, "\r\n");
	n = add(t, n, "SO-50", 27607, 354.25, "\r\n");
	n = add(t, n, "A satellite nobody listed (NL-1)", 70001, 353.75, "\r\n");
	n += sprintf(t + n, "/EX\r\n");
	sats_fed_t r = feed(t, (size_t)n, 0);
	CHECK(r.sets == 3 && r.changed == 3 && r.refused == 1 && r.ahead == 0 && r.left == 0);
	CHECK(have(25544) == epoch_of(355.5) && have(27607) == epoch_of(354.25) && have(70001) == epoch_of(353.75));
	CHECK(!strcmp(S1.name, "A satellite nobody liste") && !S1.k);
	int others[10];
	CHECK(sats_others(others, 10) == 1 && others[0] == SATS_OTHER + 70001);
	sats_state_t s;
	sats_state(&s);
	CHECK(s.sets == 3 && s.newest == epoch_of(355.5));
	const uint32_t serial = s.serial;
	// again: nothing is news. In pieces of every size: the same
	for (int k = 1; k < 160; k++) {
		r = feed(t, (size_t)n, k);
		CHECK(r.sets == 3 && r.changed == 0 && r.refused == 1);
	}
	sats_state(&s);
	CHECK(s.serial == serial);
	// older ones don't take a newer one's place, newer ones do; without a name it keeps the one it had
	n = add(t, 0, "ISS (ZARYA)", 25544, 350.5, "\n");
	n = add(t, n, NULL, 70001, 354.5, "\n");
	n = add(t, n, "0 SO-50", 27607, 354.5, "\n");
	r = feed(t, (size_t)n, 0);
	CHECK(r.sets == 3 && r.changed == 2 && have(25544) == epoch_of(355.5) && have(27607) == epoch_of(354.5));
	CHECK(have(70001) == epoch_of(354.5) && !strcmp(S1.name, "A satellite nobody liste"));
	// one dated next week: the clock is wrong, or it is. With no clock nobody can say
	n = add(t, 0, "ISS", 25544, 365.9, "\n");
	r = feed(t, (size_t)n, 0);
	CHECK(r.sets == 0 && r.ahead == 1 && have(25544) == epoch_of(355.5));
	const uint32_t was = clock_s;
	clock_s = 0;
	n = add(t, 0, "ISS", 25544, 356.0, "\n");
	r = feed(t, (size_t)n, 0);
	CHECK(r.sets == 1 && r.changed == 1 && have(25544) == epoch_of(356.0));
	clock_s = was;
	// what isn't elements: nothing comes of it
	r = feed("", 0, 0);
	CHECK(r.sets == 0 && r.refused == 0);
	memset(t, 'x', sizeof(t));
	r = feed(t, sizeof(t), 0);
	CHECK(r.sets == 0);
	lines(a, b, 25544, 356.5, 51.6, 15.5);
	n = sprintf(t, "%s\n%s", b, a);			// the wrong way round
	n += sprintf(t + n, "\n%s\n\n%s\n", a, b);	// a line between them
	a[30] ^= 1;
	n += sprintf(t + n, "%s\n%s\n", a, b);		// a wrong sum
	a[30] ^= 1;
	n += sprintf(t + n, "%s \n%s  extra\n", a, b);	// more after it than belongs there: not one at all
	r = feed(t, (size_t)n, 0);
	CHECK(r.sets == 0 && r.refused == 1 && have(25544) == epoch_of(356.0));
	n = sprintf(t, "  ISS   (ZARYA)  \n%s  \t\r\n%s", a, b);	// blanks after it, no end of line at the last
	r = feed(t, (size_t)n, 0);
	CHECK(r.sets == 1 && r.changed == 1 && have(25544) == epoch_of(356.5));
	// any bytes at all
	for (int k = 0; k < 3000; k++) {
		n = add(t, 0, "ISS", 25544, 300.5, "\n");
		n = add(t, n, "Someone", 70001, 300.5, "\n");
		for (int i = 0; i < 1 + k % 6; i++)
			t[rnd((uint32_t)n)] = (char)rnd(256);
		r = feed(t, (size_t)n, 0);
		CHECK(r.sets <= 2 && r.changed <= 2);
	}
	CHECK(have(25544) == epoch_of(356.5));
}

static void test_kept(void)
{
	char path[300];
	work();
	const uint32_t iss = have(25544), so50 = have(27607), other = have(70001);
	char name[30];
	snprintf(name, sizeof(name), "%s", S1.name);
	snprintf(path, sizeof(path), "%s/sats.txt", flash);
	CHECK(iss && so50 && other && access(path, F_OK) == 0);
	off_and_on();
	CHECK(have(25544) == iss && have(27607) == so50 && have(70001) == other && !strcmp(name, S1.name));
	sats_state_t s;
	sats_state(&s);
	CHECK(s.state == SATS_READY && s.sets >= 3);
	// switched off as they were written down: the old file, and a piece of a new one
	char t[2000];
	int n = add(t, 0, "SO-50", 27607, 357.5, "\n");
	n = add(t, n, "AO-91", 43017, 357.5, "\n");
	snprintf(path, sizeof(path), "%s/sats.new", flash);
	FILE *f = fopen(path, "wb");
	CHECK(f && fwrite(t, 1, (size_t)n - 30, f) > 0);
	fclose(f);
	off_and_on();
	CHECK(have(27607) == epoch_of(357.5) && !have(43017) && have(25544) == iss);
	// it can't be written: said, and tried again
	char keep[200];
	snprintf(keep, sizeof(keep), "%s", flash);
	snprintf(flash, sizeof(flash), "%s", "/nowhere/at/all");
	n = add(t, 0, "AO-91", 43017, 357.5, "\n");
	(void)feed(t, (size_t)n, 0);
	work();
	sats_state(&s);
	CHECK(s.state == SATS_FAILED && have(43017));
	snprintf(flash, sizeof(flash), "%s", keep);
	t_ms += 61000;
	work();
	sats_state(&s);
	CHECK(s.state == SATS_READY);
	off_and_on();
	CHECK(have(43017) == epoch_of(357.5));
}

static void test_card(void)
{
	static char t[800000];
	sats_state_t s;
	// no card; one with nothing on it for this
	has_card = false;
	sats_look();
	sats_state(&s);
	CHECK(s.card == SATS_CARD_LOOKING);
	work();
	sats_state(&s);
	CHECK(s.card == SATS_CARD_NO_CARD);
	has_card = true;
	sats_look();
	work();
	sats_state(&s);
	CHECK(s.card == SATS_CARD_EMPTY);
	// two files, and some that aren't for this
	int n = add(t, 0, "AO-123", 61781, 358.5, "\r\n");
	n = add(t, n, "ISS", 25544, 358.5, "\r\n");
	put(card, "daily-bulletin.txt", t, (size_t)n, 500);
	n = add(t, 0, "RS-44", 44909, 358.25, "\n");
	put(card, "MORE.TLE", t, (size_t)n, 400);
	n = add(t, 0, "FO-29", 24278, 358.25, "\n");
	put(card, "notes.md", t, (size_t)n, 400);
	put(card, ".hidden.txt", t, (size_t)n, 400);
	sats_look();
	work();
	sats_state(&s);
	CHECK(s.card == SATS_CARD_READ && s.fed.sets == 3 && s.fed.changed == 3 && s.file[0] && have(61781) == epoch_of(358.5) && have(44909) && !have(24278));
	sats_look();
	work();
	sats_state(&s);
	CHECK(s.card == SATS_CARD_OLD && s.fed.sets == 3);
	n = add(t, 0, "ISS", 25544, 359.5, "\r\n");
	put(card, "daily-bulletin.txt", t, (size_t)n, 100);
	sats_look();
	work();
	sats_state(&s);
	CHECK(s.card == SATS_CARD_READ && s.fed.sets == 1 && have(25544) == epoch_of(359.5));
	// a file of every satellite there is: what there is room for, and all of the ones in the list, last though they come
	n = 0;
	for (int i = 0; i < 4000; i++)
		n = add(t, n, i % 3 ? "SOMETHING" : NULL, 72000 + (uint32_t)i, 359.75, "\r\n");
	for (int i = 0; i < sats_known(); i++)
		if (sats_get(i, &S1) && S1.norad)
			n = add(t, n, S1.name, S1.norad, 359.75, "\r\n");
	CHECK(n < (int)sizeof(t));
	put(card, "daily-bulletin.txt", t, (size_t)n, 50);
	sats_look();
	work();
	sats_state(&s);
	CHECK(s.sets <= SATS_SETS && s.sets >= 300 && s.fed.left > 3500);
	int all = 0, there = 0;
	for (int i = 0; i < sats_known(); i++)
		if (sats_get(i, &S1) && S1.norad) {
			all++;
			there += S1.has && S1.epoch == epoch_of(359.75);
		}
	CHECK(all > 40 && there == all);
	static int o[SATS_SETS];
	const int no = sats_others(o, SATS_SETS);
	CHECK(no + there == s.sets && no > 200);
	for (int i = 0; i < no; i++)
		CHECK(sats_get(o[i], &S1) && S1.has && !S1.k && (i == 0 || o[i] > o[i - 1]));
	const int had = s.sets;
	off_and_on();
	sats_state(&s);
	CHECK(s.sets == had && s.card == SATS_CARD_NONE);
}

static bool near(const sat_pass_t *a, const sat_pass_t *b)
{
	return fabs(a->aos - b->aos) < 2 && fabs(a->los - b->los) < 2 && fabsf(a->top - b->top) < 0.05f;
}

static void test_passes(void)
{
	static char t[100000];
	sats_forget_all_of_it();
	sh("rm -f '%s'/sats.*", flash);
	sats_start(poke);
	char a[80], b[80];
	int n = 0;
	static const struct { uint32_t norad; double incl, motion; } o[6] = { { 25544, 51.64, 15.5 }, { 27607, 64.55, 14.76 }, { 7530, 101.99, 12.536 },
		{ 43700, 0.02, 1.0027 }, { 40931, 6.0, 14.7 }, { 70001, 97.4, 15.2 } };
	for (int i = 0; i < 6; i++) {
		lines(a, b, o[i].norad, 359.5, o[i].incl, o[i].motion);
		n += sprintf(t + n, "%s\n%s\n", a, b);
	}
	CHECK(feed(t, (size_t)n, 0).sets == 6);
	work();
	sat_pass_t p, q, l[SATS_PASSES];
	bool all;
	const int iss = sats_of(25544), so50 = sats_of(27607), ao7 = sats_of(7530), qo100 = sats_of(43700), io86 = sats_of(40931), other = sats_of(70001);
	// what is needed first
	CHECK(sats_next(iss, &p) == SN_NOWHERE && sats_next(sats_of(44909), &p) == SN_NO_SET && sats_next(sats_named("SO-131"), &p) == SN_NO_SET);
	CHECK(sats_next(-1, &p) == SN_NO_SET && sats_next(SATS_OTHER + 5, &p) == SN_NO_SET);
	const uint32_t was = clock_s;
	clock_s = 0;
	CHECK(sats_next(iss, &p) == SN_NO_TIME && sats_passes(iss, l, SATS_PASSES, &all) == 0 && !all);
	clock_s = was;
	sats_from(-37.67, 175.15, 374, 10);
	sat_place_t at;
	CHECK(sats_place(&at));
	pokes = 0;
	CHECK(sats_next(iss, &p) == SN_WORKING && sats_waiting() == 1 && pokes == 1);
	CHECK(sats_next(so50, &p) == SN_WORKING && sats_next(ao7, &p) == SN_WORKING && sats_next(qo100, &p) == SN_WORKING &&
	      sats_next(io86, &p) == SN_WORKING && sats_next(other, &p) == SN_WORKING && sats_waiting() == 6);
	work();
	CHECK(sats_waiting() == 0);
	for (int i = 0; i < 6; i++) {
		sat_rec_t r;
		const int sat = sats_of(o[i].norad), how = sats_next(sat, &p);
		CHECK(sats_rec(sat, &r));
		if (sat == qo100) {
			CHECK(how == SN_HIGH);
		} else if (sat == io86) {	// (it never comes this far south)
			CHECK(how == SN_NONE);
		} else {
			CHECK(how == SN_PASS && p.top >= 10 && p.los > sats_now());
			CHECK(sat_pass(&r, &at, sats_now(), sats_now() + 86400, 10, &q) && near(&p, &q));
		}
	}
	// what nobody waits for any more isn't worked out
	sats_from(-41.0, 174.0, 0, 10);
	CHECK(sats_next(iss, &p) == SN_PASS && sats_waiting() == 1);	// (the one for where it was, meanwhile)
	t_ms += 10000;
	CHECK(sats_waiting() == 0);
	work();
	CHECK(sats_next(iss, &p) == SN_PASS && sats_waiting() == 1);
	work();
	sats_place(&at);
	{
		sat_rec_t r;
		CHECK(sats_rec(iss, &r) && sat_pass(&r, &at, sats_now(), sats_now() + 86400, 10, &q));
		CHECK(sats_next(iss, &p) == SN_PASS && near(&p, &q) && sats_waiting() == 0);
	}
	// a few meters aren't another place
	sats_from(-41.001, 174.001, 20, 10);
	CHECK(sats_next(iss, &p) == SN_PASS && sats_waiting() == 0);
	// once it is over it is the one after it
	const double los = p.los;
	clock_s = (uint32_t)(p.los - 946684800.0) - 30;
	CHECK(sats_next(iss, &p) == SN_PASS && p.los == los);
	clock_s += 60;
	CHECK(sats_next(iss, &p) == SN_WORKING);
	work();
	CHECK(sats_next(iss, &p) == SN_PASS && p.aos > los);
	// two days of one: as many as there are, in turn; and they move on with the time
	for (int k = 0; k < 3; k++) {
		const int sat = k == 0 ? iss : k == 1 ? ao7 : other;
		sat_rec_t r;
		CHECK(sats_passes(sat, l, SATS_PASSES, &all) == 0 && !all && sats_rec(sat, &r));
		for (int step = 0; step < 40; step++) {
			(void)sats_passes(sat, l, SATS_PASSES, &all);
			for (int i = 0; i < 40 && !all; i++) {
				sats_work();
				t_ms += 50;
				(void)sats_passes(sat, l, SATS_PASSES, &all);
			}
			const int c = sats_passes(sat, l, SATS_PASSES, &all);
			CHECK(all && c > 3);
			double from = sats_now();
			int i = 0;
			for (; i < c && sat_pass(&r, &at, from, sats_now() + 2 * 86400, 10, &q); from = q.los + 1, i++)
				CHECK(near(&l[i], &q));
			CHECK(i == c);
			clock_s += 1000 + rnd(9000);
		}
	}
	// a little further on, the ones for where it was stay until the new ones are all there; another satellite's never do
	{
		sat_pass_t old[SATS_PASSES], w[SATS_PASSES];
		int c = sats_passes(other, old, SATS_PASSES, &all);
		for (int i = 0; i < 60 && !all; i++) {
			sats_work();
			c = sats_passes(other, old, SATS_PASSES, &all);
		}
		CHECK(all && c > 3);
		sats_from(-41.05, 174.05, 0, 10);
		int turns = 0, fewest = 99;
		do {
			const int k = sats_passes(other, w, SATS_PASSES, &all);
			fewest = k < fewest ? k : fewest;
			CHECK(k == 0 || fabs(w[0].aos - old[0].aos) < 60);
			sats_work();
			t_ms += 50;
		} while (!all && ++turns < 50);
		CHECK(all && turns > 3 && fewest >= c - 1);
		CHECK(sats_passes(iss, w, SATS_PASSES, &all) == 0 && !all);
		sats_from(-41.0, 174.0, 0, 10);
		CHECK(sats_passes(iss, w, SATS_PASSES, &all) == 0 && !all);
	}
	// others put in between them while they are asked for
	clock_s = was;
	for (int k = 0; k < 60; k++) {
		n = add(t, 0, "X", 71000 + rnd(20000), 359.5, "\n");
		(void)feed(t, (size_t)n, 0);
		static int all_of[SATS_SETS];
		const int c = sats_others(all_of, SATS_SETS);
		for (int i = 0; i < 5; i++)
			(void)sats_next(all_of[rnd((uint32_t)c)], &p);
		for (int i = 0; i < 3; i++)
			sats_work();
		t_ms += 100;
		(void)sats_next(iss, &p);
	}
	int turns = 0;
	while (sats_work() && turns < 1000)
		turns++;
	CHECK(turns < 200 && sats_waiting() == 0);
	static int all_of[SATS_SETS];
	const int c = sats_others(all_of, SATS_SETS);
	for (int i = 0; i < c; i++)
		(void)sats_next(all_of[i], &p);
	work();
	sats_place(&at);
	for (int i = 0; i < c; i++) {
		sat_rec_t r;
		const int how = sats_next(all_of[i], &p);
		CHECK(sats_rec(all_of[i], &r) && r.norad == (uint32_t)all_of[i] - SATS_OTHER);
		CHECK(how == SN_PASS && sat_pass(&r, &at, sats_now(), sats_now() + 86400, 10, &q) && near(&p, &q));
	}
	sats_nowhere();
	CHECK(sats_next(iss, &p) == SN_NOWHERE && !sats_place(&at));
	work();
}

int main(int argc, char **argv)
{
	if (argc < 2 || strlen(argv[1]) > 150) {
		printf("usage: test_sats <a folder>\n");
		return 2;
	}
	srand(3);
	snprintf(card, sizeof(card), "%s/card", argv[1]);
	snprintf(flash, sizeof(flash), "%s/flash", argv[1]);
	sh("rm -rf '%s'", argv[1]);
	sh("mkdir -p '%s'", card);
	sh("mkdir -p '%s'", flash);
	CHECK(!sats_work());			// (nobody has started it)
	sats_start(poke);
	CHECK(pokes == 1);
	sats_state_t s;
	sats_state(&s);
	CHECK(s.state == SATS_READING);
	work();
	sats_state(&s);
	CHECK(s.state == SATS_READY && s.sets == 0 && s.newest == 0);
	test_list();
	test_text();
	test_kept();
	test_card();
	test_passes();
	printf("the satellites the P4 keeps: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
