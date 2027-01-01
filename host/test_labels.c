// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The names over the map out of their file (../main/labels.c): which, where, in what order; and files that are cut short or spoiled
#include "labels.h"
#include "names_sim.h"
#include <stdlib.h>
#include <unistd.h>

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("test_labels.c:%d: %s\n", __LINE__, #c); } } while (0)

static const sim_name_t is[] = {
	{ -37.787, 175.279, LB_TOWN, 7, "Hamilton" },
	{ -37.90, 175.47, LB_TOWN, 9, "Cambridge" },
	{ -37.55, 175.16, LB_TOWN, 9, "Huntly" },
	{ -37.67, 175.15, LB_TOWN, 9, "Ng\x80ruaw\x80hia" },
	{ -37.66, 175.19, LB_HILL, 12, "Hakarimata" },
	{ -37.665, 175.20, LB_WATER, 13, "A Stm" },
	{ -37.67, 175.21, LB_HUT, 11, "A Hut" },
};
static uint8_t b[64 * 1024];
static char dir[] = "/tmp/tropo-names-XXXXXX", path[64];

static char got[4000];
static double gx, gy;
static int most = 1000, seen, last;
static bool in_order;
static double bx0, by0, bx1, by1;
static bool each(const label_t *l, void *ctx)
{
	(void)ctx;
	char t[300];
	snprintf(t, sizeof(t), "%.*s;", l->len, l->text);
	strncat(got, t, sizeof(got) - strlen(got) - 1);
	in_order &= l->from >= last && l->x >= bx0 && l->x < bx1 && l->y >= by0 && l->y < by1 && l->kind < LB_KINDS;
	last = l->from;
	gx = l->x;
	gy = l->y;
	return ++seen < most;
}
static const char *ask(int zoom, double lat, double lon, int w, int h)
{
	double x, y;
	sim_world(lat, lon, &x, &y);
	const double n = ldexp(256, zoom);
	got[0] = 0;
	seen = last = 0;
	in_order = true;
	bx0 = x * n - w / 2;
	by0 = y * n - h / 2;
	bx1 = bx0 + w;
	by1 = by0 + h;
	labels_each(zoom, bx0, by0, bx1, by1, each, NULL);
	return got;
}

// The file that goes onto the card (../tools/names/names.tnm): all of it can be gone through, and some that one would look for
static void real(const char *from)
{
	char cmd[300];
	snprintf(cmd, sizeof(cmd), "cp '%s' '%s'", from, path);
	(void)!system(cmd);
	CHECK(labels_open(dir));
	static const struct { double lat, lon; int zoom; const char *is; } look[] = {
		{ -37.787, 175.279, 8, "Hamilton;" }, { -38.9885, 175.8096, 9, "T\x84rangi;" }, { -37.6686, 175.1467, 11, "Ng\x80ruaw\x80hia;" },
		{ -38.79, 175.90, 7, "Lake Taup\x83;" }, { -37.0, 175.85, 12, "Tairua;" }, { -36.99, 175.755, 13, "Kokonga Stm;" }, { -43.595, 170.142, 10, "Aoraki/Mt Cook;" },
	};
	for (unsigned i = 0; i < sizeof(look) / sizeof(look[0]); i++) {
		ask(look[i].zoom, look[i].lat, look[i].lon, 320, 190);
		checks++;
		if (!in_order || !strstr(got, look[i].is)) {
			failed++;
			printf("test_labels.c: no %s at %.3f, %.3f, zoom %d: %s\n", look[i].is, look[i].lat, look[i].lon, look[i].zoom, got);
		}
	}
	// Every square, at the closest zoom: as many as the file says there are
	FILE *f = fopen(from, "rb");
	uint8_t h[32];
	CHECK(f && fread(h, 1, 32, f) == 32);
	if (f)
		fclose(f);
	const int x0 = h[8] | h[9] << 8, y0 = h[10] | h[11] << 8, w = h[12] | h[13] << 8, n = h[14] | h[15] << 8;
	long all = 0;
	bool order = true;
	for (int cy = y0; cy < y0 + n; cy++)
		for (int cx = x0; cx < x0 + w; cx++) {
			seen = last = 0;
			in_order = true;
			got[0] = 0;
			bx0 = cx * 16384.0;
			by0 = cy * 16384.0;
			bx1 = bx0 + 16384;
			by1 = by0 + 16384;
			most = 1 << 30;
			labels_each(16, bx0, by0, bx1 - 0.001, by1 - 0.001, each, NULL);
			all += seen;
			order &= in_order;
		}
	const long said = h[16] | h[17] << 8 | h[18] << 16 | (long)h[19] << 24;
	CHECK(order && all >= said - 20 && all <= said && said > 100000);
	most = 1000;
}

int main(int argc, char **argv)
{
	CHECK(!labels_open("/nowhere") && !labels_there() && !*ask(13, -37.7, 175.2, 320, 200));
	if (!mkdtemp(dir))
		return 2;
	snprintf(path, sizeof(path), "%s/maps", dir);
	char cmd[120];
	snprintf(cmd, sizeof(cmd), "mkdir -p %s", path);
	(void)!system(cmd);
	snprintf(path, sizeof(path), "%s/maps/names.tnm", dir);
	double x, y;
	sim_world(-37.7, 175.2, &x, &y);
	const unsigned x0 = (unsigned)(x * 1024) - 1, y0 = (unsigned)(y * 1024) - 1;
	const size_t n = sim_names(b, sizeof(b), is, 7, x0, y0, 3, 3);
	sim_names_to(path, b, n);
	CHECK(labels_open(dir) && labels_there());

	// From far off only what is shown from there
	CHECK(!strcmp(ask(7, -37.7, 175.2, 320, 200), "Hamilton;") && in_order);
	CHECK(!strcmp(ask(6, -37.7, 175.2, 320, 200), ""));
	ask(9, -37.7, 175.2, 320, 200);
	CHECK(seen == 4 && in_order && !strncmp(got, "Hamilton;", 9) && strstr(got, "Ng\x80ruaw\x80hia;"));
	ask(10, -37.7, 175.2, 320, 300);
	CHECK(in_order && strstr(got, "Hamilton;") && strstr(got, "Huntly;") && !strstr(got, "Hakarimata"));
	// Nearer, out of the squares, in the same order, and where they are
	ask(12, -37.665, 175.19, 320, 200);
	CHECK(in_order && !strcmp(got, "Ng\x80ruaw\x80hia;A Hut;Hakarimata;"));
	ask(14, -37.665, 175.20, 120, 80);
	CHECK(in_order && !strcmp(got, "A Stm;"));
	sim_world(-37.665, 175.20, &x, &y);
	CHECK(fabs(gx - ldexp(x, 22)) < 0.3 && fabs(gy - ldexp(y, 22)) < 0.3);
	ask(7, -37.7, 175.2, 320, 200);
	sim_world(-37.787, 175.279, &x, &y);
	CHECK(fabs(gx - ldexp(x, 15)) < 0.01 && fabs(gy - ldexp(y, 15)) < 0.01);
	// Across the squares' edges nothing is twice, and a whole picture can be asked to stop
	for (int z = 11; z <= 16; z++)
		for (int i = 0; i < 7; i++) {
			ask(z, is[i].lat, is[i].lon, 60, 60);
			char t[40];
			snprintf(t, sizeof(t), "%s;", is[i].text);
			const char *p = strstr(got, t);
			CHECK(in_order && (is[i].from <= z) == (p != NULL) && (!p || !strstr(p + 1, t)));
		}
	most = 2;
	ask(12, -37.665, 175.19, 320, 200);
	CHECK(seen == 2);
	most = 1000;
	// Somewhere else: nothing, and no square that isn't there is read
	CHECK(!*ask(13, 51.5, 0, 320, 200) && !*ask(13, -84, -179.9, 320, 200) && !*ask(13, -44.6, 168.9, 320, 200));

	// Spoiled: whatever is in it, nothing outside of it is looked at (this runs with the sanitizers too), and nothing hangs
	srand(5);
	for (int k = 0; k < 400; k++) {
		static uint8_t c[sizeof(b)];
		memcpy(c, b, n);
		size_t len = n;
		if (k % 3 == 0)
			len = (size_t)(rand() % (int)(n + 1));
		for (int i = rand() % 12; i > 0; i--)
			c[k % 2 ? 7 + rand() % 90 : 7 + rand() % (int)(n - 7)] = (uint8_t)rand();
		sim_names_to(path, c, len);
		if (labels_open(dir))
			for (int z = 5; z <= 16; z++)
				ask(z, -37.67, 175.2, 320, 200);
	}
	sim_names_to(path, (const uint8_t *)"TNLB\2", 5);
	CHECK(!labels_open(dir) && !labels_there());
	if (argc > 1)
		real(argv[1]);
	unlink(path);
	snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
	(void)!system(cmd);
	printf("labels: %d checks, %s\n", checks, failed ? "FAILED" : "ok");
	return failed != 0;
}
