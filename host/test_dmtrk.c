// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's track as the P4 keeps it by the day (main/p4/dmtrk.c), with real files, on the cable of a made-up radio
// (fake_dm32.c): all of it copied and then only what is new, each day what it should be, the P4 switched off at any moment, the
// card changed or full, days deleted here and from the radio, and GPX files of them. Then walks, deletes and restarts at
// random against a plain list of what should be there
//
//   test_dmtrk <a folder it can use>
#include "dmtrk.h"
#include "fake_dm32.h"
#include "navigate/nav_nz.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// ---- What it runs on ------------------------------------------------------------------------------------------------
static uint32_t t_ms = 1000;
static int cable = DMC_SERIAL;
uint32_t hw_ms(void) { return t_ms; }
void app_lock(void) {}
void app_unlock(void) {}
static bool poked;
static void poke(void) { poked = true; }
static void tick(uint32_t ms) { t_ms += ms; FK.ms += ms; }
static int p_read(void *c, uint8_t *b, int max, uint32_t wait)
{
	(void)c;
	if (cable != DMC_SERIAL)
		return -1;
	const int n = fake_take(b, max);
	tick(n ? (uint32_t)n / 11u + 1 : wait ? wait : 1);
	return n;
}
static bool p_write(void *c, const uint8_t *b, int n) { (void)c; tick(1 + (uint32_t)n / 11); fake_feed(b, n); return cable == DMC_SERIAL; }
static void p_drop(void *c) { (void)c; fake_drop(); }
static void p_sleep(uint32_t ms) { tick(ms); }
static int p_cable(char *chip, size_t n) { snprintf(chip, n, "CH340"); return cable; }
static const dl_port_t port = { .read = p_read, .write = p_write, .drop = p_drop, .ms = hw_ms, .sleep = p_sleep };

static char root[200], other[200];
static const char *files;		// where they go now
static uint32_t gen = 1;
static int lazy;			// the files' task only gets a turn every so many steps
static dm_view_t V;
static void run(uint32_t ms)
{
	static int turn;
	for (const uint32_t end = t_ms + ms; (int32_t)(end - t_ms) > 0;) {
		tick(dm32_step());
		dm32_view(&V);
		trk_which(V.state == DM_READY ? (V.uid[0] ? V.uid : "radio") : "", files, gen);
		if (++turn > lazy) {
			turn = 0;
			for (int i = 0; i < 50 && trk_work(); i++)
				;
		}
	}
}

static void on(void)			// the P4 is switched on
{
	const dm_hw_t hw = { .port = port, .cable = p_cable };
	dm32_init(&hw);
	trk_forget_all_of_it();
	trk_start(poke, "");
	dm32_want(true);
}

static void clear(const char *path)
{
	char b[300];
	snprintf(b, sizeof(b), "rm -rf '%s'; mkdir -p '%s'", path, path);
	CHECK(!system(b));
}

static uint32_t rnd(uint32_t n) { return n ? (uint32_t)rand() % n : 0; }

// ---- What should be there -----------------------------------------------------------------------------------------
typedef struct { int32_t lat, lon; uint32_t t; int16_t alt; bool seg; } pt_t;
static pt_t *model;			// every point that should be here
static int nmodel, room;
static void should(const pt_t *p)
{
	if (nmodel == room)
		model = realloc(model, sizeof(*model) * (size_t)(room = room ? 2 * room : 4096));
	model[nmodel++] = *p;
}
static int by_t(const void *a, const void *b) { return ((const pt_t *)a)->t < ((const pt_t *)b)->t ? -1 : 1; }

static void should_be_the_radios(void)
{
	nmodel = 0;
	for (int i = 0; i < FK.npt; i++)
		if (!FK.pt[i].dead)
			should(&(pt_t){ FK.pt[i].lat, FK.pt[i].lon, FK.pt[i].t, FK.pt[i].alt, FK.pt[i].seg });
}

// All there is here is what should be, day by day; what is said of each day is so
static bool same(bool segs)
{
	qsort(model, (size_t)nmodel, sizeof(*model), by_t);
	int d = 0, wrong = 0;
	for (int i = 0; i < nmodel;) {
		const uint32_t day = trk_day_of(model[i].t);
		int j = i;
		while (j < nmodel && trk_day_of(model[j].t) == day)
			j++;
		trk_day_t t;
		const int k = trk_find(day);
		if (k < 0 || !trk_day(k, &t) || t.day != day || t.n != (uint32_t)(j - i) || t.t0 != model[i].t || t.t1 != model[j - 1].t) {
			if (++wrong < 4)
				printf("  day %u: %d points here, %d should be\n", day, k < 0 ? 0 : (int)t.n, j - i);
			d += k >= 0;
			i = j;
			continue;
		}
		d++;
		int n = 0;
		trk_read(day);
		for (int g = 0; g < 20 && !n; g++) {
			trk_work();
			dm_pt_t *p = trk_take(day, &n);
			if (!p)
				continue;
			wrong += n != j - i;
			double dist = 0;
			int32_t la0 = INT32_MAX, la1 = INT32_MIN, lo0 = INT32_MAX, lo1 = INT32_MIN;
			for (int x = 0; x < n && x < j - i; x++) {
				const pt_t *m = &model[i + x];
				if (p[x].lat != m->lat || p[x].lon != m->lon || p[x].t != m->t || p[x].alt != m->alt || (segs && p[x].seg != m->seg))
					wrong++;
				if (x && !p[x].seg && p[x].t - p[x - 1].t <= 600)
					dist += hypot((p[x].lat - p[x - 1].lat) * 0.0111319491, (p[x].lon - p[x - 1].lon) * 0.0111319491 *
						      cos(p[x].lat * 1e-7 * M_PI / 180));
				la0 = p[x].lat < la0 ? p[x].lat : la0, la1 = p[x].lat > la1 ? p[x].lat : la1;
				lo0 = p[x].lon < lo0 ? p[x].lon : lo0, lo1 = p[x].lon > lo1 ? p[x].lon : lo1;
			}
			if (segs && fabs(dist - t.dist) > 1 + dist * 0.003)
				printf("  day %u: %.1f m, %.1f said\n", day, dist, t.dist), wrong++;
			wrong += la0 != t.lat0 || la1 != t.lat1 || lo0 != t.lon0 || lo1 != t.lon1;
			free(p);
		}
		wrong += n < 1;
		i = j;
	}
	if (d != trk_days())
		printf("  %d days here, %d should be\n", trk_days(), d), wrong++;
	return !wrong;
}

static int files_in(const char *folder, const char *ending)
{
	int n = 0;
	DIR *d = opendir(folder);
	for (struct dirent *e; d && (e = readdir(d));)
		n += strlen(e->d_name) > strlen(ending) && !strcmp(e->d_name + strlen(e->d_name) - strlen(ending), ending);
	if (d)
		closedir(d);
	return n;
}

static void test_copy(void)
{
	dm_trk_t T;
	char path[300];
	clear(root);
	clear(other);
	files = root;
	fake_reset();
	on();
	CHECK(trk_state() == TRKS_NONE && trk_days() == 0);
	run(9000);
	dm32_trk(&T);
	CHECK(trk_state() == TRKS_OPEN && T.on && !T.copying && T.points == 1234 && T.left == 0);
	should_be_the_radios();
	CHECK(trk_days() == 2 && same(true));
	trk_day_t d;
	CHECK(trk_day(0, &d) && d.n == 534 && d.segs == 1 && d.up > 200 && d.down > 200 && d.low >= 5 && d.high < 400);
	int y, m, dd;
	trk_ymd(d.day, &y, &m, &dd);
	CHECK(y == 2026 && m == 12 && dd == 27 && trk_day(1, &d) && !trk_day(2, &d) && !trk_day(-1, &d));
	snprintf(path, sizeof(path), "%s/dm32/303132333435363738393a3b", root);
	CHECK(files_in(path, ".trk") == 2);
	// nothing new: not one more is asked for. One more: it alone comes
	const int asked = FK.seen[DL_NAV];
	run(30000);
	CHECK(FK.seen[DL_NAV] - asked <= 5);
	fake_point(FK.lat, FK.lon, 374, FK.time + 20, false);
	run(12000);
	dm32_trk(&T);
	CHECK(T.points == 1235);
	should_be_the_radios();
	CHECK(same(true));
	// switched off and on: only what is new
	fake_walk(FK.time + 3600, FK.lat, FK.lon, 40);
	on();
	run(9000);
	dm32_trk(&T);
	CHECK(T.points == 40 && trk_state() == TRKS_OPEN);
	should_be_the_radios();
	CHECK(same(true));
	// the radio away: what there is of it is there all the same, from the start too
	cable = DMC_NONE;
	run(2000);
	CHECK(trk_state() == TRKS_OPEN && trk_days() == 2);
	on();
	trk_which("303132333435363738393a3b", files, gen);
	run(1000);
	CHECK(trk_days() == 2 && same(true));
	cable = DMC_SERIAL;
	// its track cleared: the days stay here, and what it logs from then on is added
	const int had = nmodel;
	fake_track_clear();
	run(12000);
	CHECK(same(true) && nmodel == had);
	fake_walk(FK.time + 90000, FK.lat, FK.lon, 300);
	for (int i = 0; i < 300; i++)
		should(&(pt_t){ FK.pt[i].lat, FK.pt[i].lon, FK.pt[i].t, FK.pt[i].alt, FK.pt[i].seg });
	run(15000);
	CHECK(trk_days() == 3 && same(true));
	// the oldest of it gone before it was read: from what there is
	fake_walk(FK.time + 180000, FK.lat, FK.lon, 900);
	fake_track_trim(3);
	for (int i = 0; i < FK.npt; i++)
		if (FK.pt[i].t >= FK.time + 180000)
			should(&(pt_t){ FK.pt[i].lat, FK.pt[i].lon, FK.pt[i].t, FK.pt[i].alt, FK.pt[i].seg });
	run(20000);
	CHECK(same(true));

	// another card: nothing is there, so all the radio has is copied to it. The first one back: as it was, and what is new
	files = other;
	gen++;
	run(20000);
	const int keep = nmodel;
	pt_t *was = malloc(sizeof(*was) * (size_t)keep);
	memcpy(was, model, sizeof(*was) * (size_t)keep);
	should_be_the_radios();
	CHECK(trk_state() == TRKS_OPEN && same(true));
	files = root;
	gen++;
	run(3000);
	memcpy(model, was, sizeof(*was) * (size_t)keep);
	nmodel = keep;
	free(was);
	CHECK(same(true));
	files = NULL;				// no card, and nowhere else
	gen++;
	run(3000);
	CHECK(trk_state() == TRKS_NONE && trk_days() == 0);
	files = root;
	run(3000);
	CHECK(trk_state() == TRKS_OPEN && same(true));
	// another radio has days of its own
	snprintf(path, sizeof(path), "%s/dm32/aabb", root);
	cable = DMC_NONE;
	run(500);
	trk_which("aabb", files, gen);
	for (int i = 0; i < 9 && trk_work(); i++)
		;
	CHECK(trk_days() == 0 && trk_state() == TRKS_OPEN && !access(path, F_OK));
	cable = DMC_SERIAL;
	run(9000);
	CHECK(same(true));
}

static void test_deletes(void)
{
	dm_trk_t T;
	trk_day_t d;
	clear(root);
	files = root;
	fake_reset();
	fake_track_clear();
	for (int k = 0; k < 9; k++)		// nine days one after another, two walks on each
		for (int w = 0; w < 2; w++)
			fake_walk(850000000u + (uint32_t)(k * 86400 + w * 14400), -376700000 + k * 9000, 1751400000 + w * 40000, 80);
	on();
	run(15000);
	should_be_the_radios();
	CHECK(trk_days() == 9 && same(true));
	CHECK(trk_day(3, &d) && d.segs == 2 && d.n == 160);
	// one of them: gone here at once, and from the radio when it has got to it
	uint32_t pick[9];
	pick[0] = d.day;
	CHECK(trk_delete(pick, 1));
	trk_work();
	CHECK(trk_days() == 8 && trk_find(pick[0]) < 0 && trk_undeleted() == 1);
	run(2500);
	dm32_trk(&T);
	CHECK(T.forget == DMF_ASKED && FK.nforget == 1);
	run(6000);
	dm32_trk(&T);
	should_be_the_radios();
	CHECK(T.forget == DMF_NONE && trk_undeleted() == 0 && FK.forgot == 1 && nmodel == 8 * 160 && same(true));
	// several, two of them next to each other in the list: two spans, one after the other
	trk_day(0, &d), pick[0] = d.day;
	trk_day(4, &d), pick[1] = d.day;
	trk_day(5, &d), pick[2] = d.day;
	CHECK(trk_delete(pick, 3));
	run(600);
	CHECK(trk_days() == 5 && trk_undeleted() == 3);
	run(20000);
	should_be_the_radios();
	CHECK(trk_undeleted() == 0 && FK.forgot == 3 && nmodel == 5 * 160 && same(true));
	// with the radio away: it waits, over the P4 being switched off as well, and the day doesn't come back with a copy from the start
	cable = DMC_NONE;
	run(1500);
	trk_day(2, &d);
	pick[0] = d.day;
	CHECK(trk_delete(pick, 1));
	run(600);
	CHECK(trk_undeleted() == 1);
	char b[400];
	snprintf(b, sizeof(b), "rm '%s'/dm32/*/place.bin", root);
	on();
	CHECK(!system(b));
	cable = DMC_SERIAL;
	int back = 0;
	for (int i = 0; i < 60; i++) {
		run(200);
		back += trk_find(pick[0]) >= 0;
	}
	should_be_the_radios();
	CHECK(!back && trk_undeleted() == 0 && nmodel == 4 * 160 && same(true));
	// a radio that is started again before it got to it is asked again; one that can't is asked three times, and left
	trk_day(1, &d);
	pick[0] = d.day;
	FK.forget_dead = false;
	CHECK(trk_delete(pick, 1));
	run(1500);
	CHECK(FK.nforget == 1);
	FK.nforget = 0;
	FK.forgot = 0;
	run(12000);
	should_be_the_radios();
	CHECK(trk_undeleted() == 0 && nmodel == 3 * 160 && same(true));
	trk_day(1, &d);
	pick[0] = d.day;
	FK.forget_dead = true;
	CHECK(trk_delete(pick, 1));
	run(8000);
	dm32_trk(&T);
	CHECK(T.forget == DMF_FAILED && trk_undeleted() == 1 && trk_days() == 2);
	int asked = FK.seen[DL_NAV];
	run(30000);
	CHECK(FK.seen[DL_NAV] - asked <= 5);
	FK.forget_dead = false;
	run(301000);
	dm32_trk(&T);
	CHECK(T.forget == DMF_NONE && trk_undeleted() == 0);
	// ... one that is busy too long, and then isn't
	trk_day(1, &d);
	pick[0] = d.day;
	FK.forget_busy = true;
	CHECK(trk_delete(pick, 1));
	run(40000);
	dm32_trk(&T);
	CHECK(T.forget == DMF_FAILED);
	FK.forget_busy = false;
	run(302000);
	CHECK(trk_undeleted() == 0);
	// a firmware that can't: it waits, and nothing is asked
	char *f = strstr(FK.features, "NAV_FORGET,");
	memmove(f, f + 11, strlen(f + 11) + 1);
	cable = DMC_NONE;
	run(1000);
	cable = DMC_SERIAL;
	fake_walk(860000000u, FK.lat, FK.lon, 30);
	run(9000);
	CHECK(trk_days() == 2 && trk_day(0, &d));
	pick[0] = d.day;
	CHECK(trk_delete(pick, 1));
	run(5000);
	dm32_trk(&T);
	CHECK(T.forget == DMF_CANT && trk_undeleted() == 1 && FK.nforget == 0 && trk_days() == 1);
	// what it logs on that day afterwards is a new one
	fake_walk(860000000u + 30u * 15u + 60u, FK.lat, FK.lon, 25);
	run(15000);
	CHECK(trk_days() == 2 && trk_day(0, &d) && d.day == pick[0] && d.n == 25);
	// more at once than may wait: none of it is done
	static uint32_t many[TRK_DAYS_MAX];
	fake_track_clear();
	for (int k = 0; k < 140; k++)
		fake_walk(862000000u + (uint32_t)k * 86400u, FK.lat, FK.lon, 20);
	run(30000);
	const int all = trk_days();
	int n = 0;
	for (int k = 0; k < all; k += 2)
		trk_day(k, &d), many[n++] = d.day;
	CHECK(all == 142 && n == 71 && !trk_delete(many, n));
	run(1000);
	CHECK(trk_days() == all);
	for (n = 0; n < all; n++)
		trk_day(n, &d), many[n] = d.day;
	CHECK(trk_delete(many, all));		// (all of them are one span)
	run(1000);
	CHECK(trk_days() == 0);
}

// ---- GPX ------------------------------------------------------------------------------------------------------------
static int count(const char *text, const char *what)
{
	int n = 0;
	for (const char *p = text; (p = strstr(p, what)); p++)
		n++;
	return n;
}
static char *slurp(const char *path)
{
	FILE *f = fopen(path, "rb");
	char *b = calloc(1, 8 << 20);
	if (f) {
		b[fread(b, 1, (8 << 20) - 1, f)] = 0;
		fclose(f);
	}
	return b;
}
static void test_gpx(void)
{
	char name[40], path[300];
	clear(root);
	files = root;
	fake_reset();
	fake_wpts(20);
	snprintf(FK.wpt[1].name, sizeof(FK.wpt[1].name), "A&B<C>");
	fake_walk(FK.time + 4000, FK.lat, FK.lon, 12);
	on();
	run(9000);
	dm32_lists_read();
	run(3000);
	trk_day_t d;
	CHECK(trk_day(0, &d) && trk_gpx_state(name, sizeof(name)) == TRKG_NONE);
	trk_gpx(d.day);
	CHECK(trk_gpx_state(NULL, 0) == TRKG_WRITING);
	run(500);
	CHECK(trk_gpx_state(name, sizeof(name)) == TRKG_WRITTEN && !strcmp(name, "dm32-2026-12-27.gpx"));
	trk_gpx_seen();
	CHECK(trk_gpx_state(NULL, 0) == TRKG_NONE);
	snprintf(path, sizeof(path), "%s/inbox/%s", root, name);
	char *b = slurp(path);
	CHECK(count(b, "<trkpt ") == 534 + 12 && count(b, "<trkseg>") == 2 && count(b, "</trkseg>") == 2 && count(b, "<trk>") == 1);
	CHECK(count(b, "<wpt ") > 2 && count(b, "<wpt ") <= 20 && strstr(b, "<name>A&amp;B&lt;C&gt;</name>") && strstr(b, "</gpx>"));
	CHECK(strstr(b, "<time>2026-12-26T19:") && !strstr(b, "nan") && strstr(b, "lat=\"-37.6"));
	free(b);
	trk_gpx(TRK_ALL);
	run(500);
	CHECK(trk_gpx_state(name, sizeof(name)) == TRKG_WRITTEN && !strcmp(name, "dm32-all.gpx"));
	snprintf(path, sizeof(path), "%s/inbox/%s", root, name);
	b = slurp(path);
	CHECK(count(b, "<trkpt ") == 1234 + 12 && count(b, "<trk>") == 2 && count(b, "<wpt ") == 20);
	free(b);
	trk_gpx(12);				// a day there is nothing of
	run(500);
	CHECK(trk_gpx_state(NULL, 0) == TRKG_FAILED);
	snprintf(path, sizeof(path), "%s/inbox", root);
	CHECK(files_in(path, ".gpx") == 2);
}

// ---- Files that are damaged, a card that can't be written ---------------------------------------------------------------
static void test_damage(void)
{
	char cmd[600], folder[300];
	clear(root);
	files = root;
	fake_reset();
	on();
	run(9000);
	should_be_the_radios();
	snprintf(folder, sizeof(folder), "%s/dm32/303132333435363738393a3b", root);
	static const char *const harm[] = { "rm %s/days.bin", "echo xx > %s/days.bin", "truncate -s 100 %s/days.bin", "echo > %s/place.bin",
		"rm %s/place.bin %s/days.bin", "printf abcdefg >> %s/20261227.trk", "truncate -s +5 %s/20261226.trk", "touch %s/20250101.trk",
		"echo hi > %s/20251301.trk; echo hi > %s/notes.txt; mkdir -p %s/x.trk", "mv %s/days.bin %s/new.tmp", "echo > %s/spans.bin" };
	for (unsigned i = 0; i < sizeof(harm) / sizeof(harm[0]); i++) {
		snprintf(cmd, sizeof(cmd), harm[i], folder, folder, folder);
		on();
		CHECK(!system(cmd));
		run(14000);
		if (!same(true))
			printf("  after: %s\n", cmd), bad++;
		checks++;
		fake_point(FK.pt[FK.npt - 1].lat + 900, FK.pt[FK.npt - 1].lon, 100, FK.pt[FK.npt - 1].t + 15, false);
		run(12000);
		should_be_the_radios();
		CHECK(same(true) && trk_state() == TRKS_OPEN);
	}
	// two of its points in each other's place: they come in the order of their times all the same
	{
		uint8_t two[2][16];
		snprintf(cmd, sizeof(cmd), "%s/20261227.trk", folder);
		on();
		FILE *f = fopen(cmd, "r+b");
		CHECK(f && !fseek(f, 160, SEEK_SET) && fread(two[0], 1, 16, f) == 16 && !fseek(f, 320, SEEK_SET) && fread(two[1], 1, 16, f) == 16);
		CHECK(!fseek(f, 160, SEEK_SET) && fwrite(two[1], 1, 16, f) == 16 && !fseek(f, 320, SEEK_SET) && fwrite(two[0], 1, 16, f) == 16 && !fclose(f));
		snprintf(cmd, sizeof(cmd), "rm %s/days.bin", folder);
		CHECK(!system(cmd));
		run(14000);
		CHECK(same(true));
	}
	// a point in the middle of the file with a byte of it wrong: the rest is read
	snprintf(cmd, sizeof(cmd), "printf Z | dd of=%s/20261227.trk bs=1 seek=323 conv=notrunc 2>/dev/null; rm %s/days.bin", folder, folder);
	on();
	CHECK(!system(cmd));
	run(12000);
	trk_day_t d;
	CHECK(trk_day(0, &d) && d.n == (uint32_t)(FK.npt - 700 - 1));
	// nowhere to write (as root everything can be: a file is where the folder should be): said, and tried again
	clear(root);
	snprintf(cmd, sizeof(cmd), "echo > %s/dm32", root);
	CHECK(!system(cmd));
	gen++;
	run(5000);
	CHECK(trk_state() == TRKS_FAILED);
	snprintf(cmd, sizeof(cmd), "rm %s/dm32", root);
	CHECK(!system(cmd));
	run(320000);
	should_be_the_radios();
	CHECK(trk_state() == TRKS_OPEN && same(true));
}

// ---- At random --------------------------------------------------------------------------------------------------------
static bool settle(void)		// until all there is on the radio has been read and written down
{
	const int was = lazy;
	lazy = 0;
	int ok = 0;
	for (int i = 0; i < 300 && ok < 3; i++) {
		run(1000);
		dm_trk_t T;
		dm32_trk(&T);
		const bool all = V.state == DM_READY && trk_state() == TRKS_OPEN && T.on && !T.copying && V.nav.points == (uint32_t)FK.npt &&
		     (!FK.npt || (V.nav.new_seq == FK.trk_seq + (uint32_t)((FK.npt - 1) / 255) && V.nav.new_slot == (FK.npt - 1) % 255));
		ok = all ? ok + 1 : 0;		// (and so for a while: it may just have heard of more)
	}
	lazy = was;
	if (ok < 3 && getenv("SAY")) {
		dm_trk_t T;
		dm32_trk(&T);
		printf("  not settled: state %d trk %d on %d copying %d left %u points %u nav %u of %d, new %u %u, should %u %u; forget %d wait %d\n", V.state, trk_state(), T.on, T.copying, T.left, T.points, V.nav.points, FK.npt, V.nav.new_seq, V.nav.new_slot, FK.trk_seq + (uint32_t)((FK.npt - 1) / 255), (FK.npt - 1) % 255, T.forget, trk_undeleted());
	}
	return ok == 3;
}

static void test_random(int seed)
{
	srand((unsigned)seed);
	clear(root);
	files = root;
	fake_reset();
	fake_track_clear();
	nmodel = 0;
	uint32_t t = 840000000u + rnd(80000000);	// (over changes of the clocks too)
	on();
	int32_t lat = -376000000, lon = 1751000000;
	for (int step = 0; step < 60; step++) {
		const uint32_t what = rnd(9);
		if (getenv("STEPS")) {
			run(0);
			printf("  step %d: %u; days %d, model %d, radio %d, waiting %d, state %d\n", step, what, trk_days(), nmodel, FK.npt, trk_undeleted(), trk_state());
			for (int k = 0; k < trk_days(); k++) {
				trk_day_t d;
				trk_day(k, &d);
				printf("     day %u n %u %u..%u\n", d.day, d.n, d.t0, d.t1);
			}
		}
		switch (what) {
		case 0: case 1: case 2: {	// a walk
			const int n = 1 + (int)rnd(rnd(3) ? 120 : 900);
			t += rnd(3) ? 60 + rnd(9000) : 60 + rnd(200000);
			if (FK.npt + n > 6000)
				break;
			for (int i = 0; i < n; i++) {
				t += 2 + rnd(30);
				lat += (int32_t)rnd(4000) - 2000;
				lon += (int32_t)rnd(4000) - 2000;
				const pt_t p = { lat, lon, t, rnd(9) ? (int16_t)rnd(1500) : INT16_MIN, i == 0 || rnd(80) == 0 };
				fake_point(p.lat, p.lon, p.alt, p.t, p.seg);
				should(&p);
			}
			break;
		}
		case 3: run(rnd(20000)); break;
		case 4:				// the P4 is switched off, just like that, and on
			on();
			break;
		case 5: cable = DMC_NONE; run(rnd(9000)); cable = DMC_SERIAL; break;
		case 6:
			lazy = (int)rnd(40);
			FK.drop = (int)rnd(3);
			FK.garble = (int)rnd(2);
			FK.busy = (int)rnd(3);
			break;
		case 7: {			// a day or some, picked
			run(rnd(4000));
			trk_day_t d;
			uint32_t pick[6];
			int n = 0;
			for (int i = 0; i < 6 && trk_days(); i++)
				if (trk_day((int)rnd((uint32_t)trk_days()), &d) && rnd(2))
					pick[n++] = d.day;
			CHECK(settle());	// (all of what it has first: what isn't here yet isn't deleted with the day)
			if (!n || !trk_delete(pick, n))
				break;
			for (int i = 0; i < 20 && trk_work(); i++)
				;
			int k = 0;
			for (int i = 0; i < nmodel; i++) {
				bool dead = false;
				for (int j = 0; j < n; j++)
					dead |= trk_day_of(model[i].t) == pick[j];
				if (!dead)
					model[k++] = model[i];
			}
			nmodel = k;
			run(rnd(3000));
			break;
		}
		default:			// room is made on the radio, once it has all been read
			CHECK(settle());
			if (rnd(2))
				fake_track_clear();
			else
				fake_track_trim(1 + (int)rnd(3));
			break;
		}
	}
	lazy = 0;
	FK.drop = FK.garble = FK.busy = 0;
	CHECK(settle());
	run(60000);
	const bool ok = same(false);
	CHECK(ok && trk_undeleted() == 0);
	if (!ok)
		printf("  seed %d\n", seed);
	// and it is the same read from the files again
	on();
	run(8000);
	CHECK(same(false));
	int live = 0;				// the days deleted here have gone from the radio, and no other has
	for (int i = 0; i < FK.npt; i++)
		live += !FK.pt[i].dead && trk_find(trk_day_of(FK.pt[i].t)) < 0;
	CHECK(!live);
}

int main(int argc, char **argv)
{
	snprintf(root, sizeof(root), "%s/card", argc > 1 ? argv[1] : "/tmp/dmtrk-test");
	snprintf(other, sizeof(other), "%s/other", argc > 1 ? argv[1] : "/tmp/dmtrk-test");
	test_copy();
	test_deletes();
	test_gpx();
	test_damage();
	if (getenv("ONE"))
		test_random(atoi(getenv("ONE")));
	else
		for (int i = 1; i <= 25; i++)
			test_random(i);
	printf("the DM-32UV's track by the day: %d checks, %d failed\n", checks, bad);
	free(model);
	return bad != 0;
}
