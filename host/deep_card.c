// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A small made-up 3D sea floor on a card, for the tests (main/p4/squares.h): an island with a reef beside it, 8 km of sea round them in
// squares of 4 m cells and larger, and nothing beyond; its names, shore, soundings, tides and places. deep_card(folder) writes it
#define SQUARES_LIB
#include "../tools/sea3d/squares.c"
#include "p4/sea3d.h"
#include <sys/stat.h>

#define SOUTH_WEST_X	-155372.0	// (the real map's, so that the same places on the ground are on it)
#define SOUTH_WEST_Y	-105832.0
#define FAR_OUT		4100.0f

static float ground(float x, float y)		// metres over chart datum
{
	const float d = sqrtf(x * x + y * y), e = hypotf(x - 1500, y - 900);
	return 130 - d * 0.12f - 40 * d / (d + 900) + 6 * sinf(x * 0.006f) * cosf(y * 0.007f) + 45 * expf(-e * e / 90000);
}
static void one(int l, int i, int j)
{
	static rl_square_t q;
	static uint8_t from[N];
	const float cell = (float)(1 << l), x0 = (float)SOUTH_WEST_X + (float)i * cell * RL_SIDE, y0 = (float)SOUTH_WEST_Y + (float)(j + 1) * cell * RL_SIDE;
	bool any = false;
	memset(&q, 0, sizeof(q));
	int lo = 65535, hi = 0;
	for (int b = 0; b < 64; b++) {
		q.lo[b] = 65535;
		q.hi[b] = 0;
	}
	for (int y = 0; y < RL_W; y++)
		for (int x = 0; x < RL_W; x++) {
			const float X = x0 + (float)x * cell, Y = y0 - (float)y * cell, h = ground(X, Y);
			const bool out = fabsf(X) > FAR_OUT || fabsf(Y) > FAR_OUT;
			const int n = rl_number(out ? -300 : h), L = 18 + (int)(4 * sinf(X * 0.01f)), G = h > -60 ? 8 : 3;
			uint32_t look = out ? 0 : h > 2.1f ? RL_LAND | (uint32_t)(6 + (x & 1)) << 10 | (uint32_t)(10 + (y & 1)) << 5 | 4 : (uint32_t)L << 10 | (uint32_t)G << 4 | (X < -2000 ? RL_COARSE : RL_SEA);
			q.px[y * RL_W + x] = (uint32_t)n << 16 | look;
			from[y * RL_W + x] = out ? 0 : h > 2.1f ? S3_LAND : X < -2000 ? S3_GRID : S3_SHIP;
			any |= !out && x <= RL_SIDE && y <= RL_SIDE;
			lo = n < lo ? n : lo;
			hi = n > hi ? n : hi;
			for (int v = (y - 1) >> 4; v <= y >> 4 && !out; v++)
				for (int u = (x - 1) >> 4; u <= x >> 4; u++)
					if (u >= 0 && v >= 0 && u < 8 && v < 8 && x <= RL_SIDE && y <= RL_SIDE) {
						if (n < q.lo[v * 8 + u])
							q.lo[v * 8 + u] = (uint16_t)n;
						if (n > q.hi[v * 8 + u])
							q.hi[v * 8 + u] = (uint16_t)n;
					}
		}
	if (!any)
		return;
	q.steps = hi < RL_DEEP ? 1 : lo >= RL_DEEP && hi < RL_DRY ? 2 : lo >= RL_DRY ? 3 : 4;
	add(l, i, j, &q, from);
}
static void text(char *to, size_t n, const char *s) { memset(to, 0, n); memcpy(to, s, strlen(s) < n ? strlen(s) : n - 1); }

int deep_card(const char *root)			// -> how many squares, or 0
{
	char p[300];
	snprintf(p, sizeof(p), "%s", root);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/maps", root);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/maps/sea3d", root);
	mkdir(p, 0755);
	world.x = SOUTH_WEST_X;
	world.y = SOUTH_WEST_Y;
	count = bytes_all = bytes_from = 0;
	codes_in(codes);
	for (int l = 2; l <= RL_TOP; l++) {
		const double side = RL_SIDE * (double)(1 << l);
		for (int i = (int)((-FAR_OUT - SOUTH_WEST_X) / side); i <= (int)((FAR_OUT - SOUTH_WEST_X) / side); i++)
			for (int j = (int)((-FAR_OUT - SOUTH_WEST_Y) / side); j <= (int)((FAR_OUT - SOUTH_WEST_Y) / side); j++)
				one(l, i, j);
	}
	const size_t n = count;
	write_all(p);
	for (size_t k = 0; k < count; k++)
		free(all[k].p);
	free(all);
	all = NULL;
	room = count = 0;
	snprintf(p, sizeof(p), "%s/maps/sea3d/info.txt", root);
	FILE *i_ = fopen(p, "w");
	if (i_) {
		fprintf(i_, "Made-up island 2026-12-27\nand more\n");
		fclose(i_);
	}
	// what goes over it
	enum { NAMES = 7, SHORE = 48, SPOTS = 200, TIDES = 40 };
	static s3_name_t nm[NAMES];
	static struct { const char *n, *s; float x, y, d, st; char k; int r; } name_[NAMES] = {
		{ "Low Top", "", 0, 0, 60.9f, 20, 'p', 1 }, { "Deep Top", "", 0, 0, 61.1f, 20, 'p', 1 },
		{ "Test Island", "Motu", 0, 0, 0, 0, 'i', 0 }, { "Test Reef", "", 1500, 900, 12, 45, 'p', 0 }, { "Long Bay", "", -300, -650, 0, 0, 'w', 1 },
		{ "Old Kate wreck", "1902", 700, -1500, 0, 0, 't', 1 }, { "Test Reserve", "No fishing", -600, 1500, 0, 0, 'x', 0 } };
	for (int k = 0; k < 2; k++) {			// (those two: south-east of the island, where the ground is that deep)
		const float a = k ? -0.75f : -0.35f;
		float r = 600;
		while (ground(r * cosf(a), r * sinf(a)) > -name_[k].d)
			r += 0.5f;
		name_[k].x = r * cosf(a);
		name_[k].y = r * sinf(a);
	}
	for (int k = 0; k < NAMES; k++) {
		nm[k] = (s3_name_t){ .x = name_[k].x, .y = name_[k].y, .depth = name_[k].d, .stands = name_[k].st, .kind = (uint8_t)name_[k].k, .rank = (uint8_t)name_[k].r, .known = 1 };
		text(nm[k].name, sizeof(nm[k].name), name_[k].n);
		text(nm[k].second, sizeof(nm[k].second), name_[k].s);
	}
	static float pt[SHORE + 5][3];
	for (int k = 0; k < SHORE; k++) {		// where the ground is at high water, going round
		const float a = 6.2831853f * (float)k / SHORE;
		float r = 100;
		while (ground(r * cosf(a), r * sinf(a)) > 2.1f)
			r += 2;
		pt[k][0] = r * cosf(a);
		pt[k][1] = r * sinf(a);
		pt[k][2] = 2.4f;
	}
	static const float ring_[5][2] = { { -1100, 1100 }, { -100, 1100 }, { -100, 1900 }, { -1100, 1900 }, { -1100, 1100 } };
	for (int k = 0; k < 5; k++) {
		pt[SHORE + k][0] = ring_[k][0];
		pt[SHORE + k][1] = ring_[k][1];
		pt[SHORE + k][2] = ground(ring_[k][0], ring_[k][1]) + 0.6f;
	}
	const s3_line_t ln[2] = { { 0, SHORE, 0, 1, 0 }, { SHORE, 5, 2, 0, 0 } };
	static s3_spot_t sp[SPOTS];
	int ns = 0;
	for (int k = 0; k < 2000 && ns < SPOTS; k++) {
		const float x = (float)((k * 7919) % 7600 - 3800), y = (float)((k * 104729) % 7600 - 3800), h = ground(x, y);
		if (h < -3)
			sp[ns++] = (s3_spot_t){ x, y, (uint16_t)(-h * 10), (uint16_t)(1 + ns / 40) };
	}
	static s3_tide_t td[TIDES];
	for (int k = 0; k < TIDES; k++)			// from the 18th of December 2026
		td[k] = (s3_tide_t){ (uint32_t)(1797552000u / 60 + (uint32_t)k * 372), (int16_t)(k & 1 ? 25 : 190), (uint16_t)!(k & 1) };
	s3_place_t pl[2] = { { 0, 0, 7000, 0.3f, 0.85f, "" }, { 1500, 900, 1600, 1.2f, 1.0f, "" } };
	text(pl[0].name, sizeof(pl[0].name), "Test Island");
	text(pl[1].name, sizeof(pl[1].name), "Test Reef");
	s3_survey_t sv = { -2000, -4100, 4100, 4100, "" };
	text(sv.say, sizeof(sv.say) - 1, "Ship sonar, made up: good to 0.2 m");
	const s3_head_t h = { { 'T', 'R', '3', 'D' }, 2, NAMES, 2, TIDES, (uint32_t)ns, SHORE + 5, 4 };
	const s3_more_t m = { { 0, 0, -4000 }, 16000, 2, 1 };
	snprintf(p, sizeof(p), "%s/maps/sea3d/scene.bin", root);
	FILE *f = fopen(p, "wb");
	if (!f)
		return 0;
	fwrite(&h, sizeof(h), 1, f);
	fwrite(&m, sizeof(m), 1, f);
	fwrite(ring_, 8, 4, f);
	fwrite(nm, sizeof(nm), 1, f);
	fwrite(ln, sizeof(ln), 1, f);
	fwrite(pt, sizeof(pt), 1, f);
	fwrite(td, sizeof(td), 1, f);
	fwrite(sp, sizeof(*sp), (size_t)ns, f);
	fwrite(pl, sizeof(pl), 1, f);
	fwrite(&sv, sizeof(sv), 1, f);
	return fclose(f) ? 0 : (int)n;
}
float deep_card_ground(float x, float y) { return ground(x, y); }
