// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The satellites out of a GPS's sentences (../main/sky.c): a u-blox's and an L76K's second, sentences lost on the way and made up ones
#include "sky.h"
#include "sky_sim.h"
#include <stdlib.h>

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("test_sky.c:%d: %s\n", __LINE__, #c); } } while (0)

static sky_t k;
static uint32_t ms = 1000;
static bool feed_ok;
static void feed(const char *body)
{
	char line[200];
	unsigned sum = 0;
	for (const char *p = body; *p; p++)
		sum ^= (uint8_t)*p;
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, sum);
	feed_ok = sky_sentence(&k, line, strlen(line), ms);
}
static const sky_sat_t *find(const sky_t *s, int kind, int num)
{
	for (int i = 0; i < s->n; i++)
		if (s->sat[i].kind == kind && s->sat[i].num == num)
			return &s->sat[i];
	return NULL;
}

int main(void)
{
	sky_t v;
	int used;
	// A u-blox M10's second: four systems and the corrections' satellite, among the GPS's sentences
	sky_init(&k);
	feed("GNRMC,010203.00,A,3911.0870,S,17534.8890,E,0.1,62.0,311226,,,A,V");
	CHECK(!feed_ok);
	sim_sky(feed, 0);
	sky_now(&k, ms, &v);
	CHECK(v.n == 29 && v.mode == 3 && v.pdop10 == 12 && v.hdop10 == 7 && v.vdop10 == 10);
	CHECK(sky_count(&v, -1, &used) == 26 && used == 19);
	CHECK(sky_count(&v, SKY_GPS, &used) == 9 && used == 7 && sky_count(&v, SKY_GLONASS, &used) == 4 && used == 3);
	CHECK(sky_count(&v, SKY_GALILEO, &used) == 6 && used == 4 && sky_count(&v, SKY_BEIDOU, &used) == 6 && used == 5);
	CHECK(sky_count(&v, SKY_SBAS, &used) == 1 && used == 0);
	const sky_sat_t *s = find(&v, SKY_GPS, 5);
	CHECK(s && s->elev == 35 && s->az == 120 && s->snr == 40 && s->used);
	s = find(&v, SKY_GLONASS, 8);			// (72)
	CHECK(s && s->elev == 66 && s->used);
	s = find(&v, SKY_SBAS, 122);			// (35: SouthPAN's)
	CHECK(s && s->az == 312 && !s->used);
	s = find(&v, SKY_GPS, 31);
	CHECK(s && !s->snr && !s->used);		// known to be up, and not heard
	for (int i = 1; i < v.n; i++)
		CHECK(v.sat[i - 1].kind < v.sat[i].kind || (v.sat[i - 1].kind == v.sat[i].kind && v.sat[i - 1].num < v.sat[i].num));
	// Where they are drawn: north up, the horizon on the rim
	int dx, dy;
	CHECK(sky_at(&(sky_sat_t){ .elev = 0, .az = 90 }, 50, &dx, &dy) && dx == 50 && dy == 0);
	CHECK(sky_at(&(sky_sat_t){ .elev = 45, .az = 180 }, 50, &dx, &dy) && dx == 0 && dy == 25);
	CHECK(!sky_at(&(sky_sat_t){ .elev = SKY_NO_ELEV, .az = 90 }, 50, &dx, &dy) && !sky_at(&(sky_sat_t){ .elev = 9, .az = SKY_NO_AZ }, 50, &dx, &dy));
	// The corrections, from GGA's quality; how far off it is, from GST
	feed("GNGGA,010203.00,3911.0870,S,17534.8890,E,2,12,0.7,1340.0,M,0.0,M,,0122");
	CHECK(!feed_ok && k.quality == 2);
	feed("GNGST,010203.00,12,,,,1.5,2.0,3.1");
	sky_now(&k, ms, &v);
	CHECK(feed_ok && v.off_dm == 25);
	// A sentence lost on the way: the satellites in it stay for two rounds; gone for good they go
	feed("GPGSV,1,1,02,02,62,048,44,05,35,120,41,1");
	sky_now(&k, ms, &v);
	CHECK(find(&v, SKY_GPS, 12) && find(&v, SKY_GPS, 5)->snr == 41);
	for (int i = 0; i < 2; i++)
		feed("GPGSV,1,1,02,02,62,048,44,05,35,120,41,1");
	sky_now(&k, ms, &v);
	CHECK(!find(&v, SKY_GPS, 12) && !find(&v, SKY_SBAS, 122) && find(&v, SKY_GPS, 2) && find(&v, SKY_GALILEO, 4));
	feed("GPGSV,1,1,02,02,62,048,20,05,35,120,21,8");	// the other signal's round is another matter
	sky_now(&k, ms, &v);
	CHECK(find(&v, SKY_GPS, 2)->snr == 44);
	// What isn't spoken of any more
	ms += SKY_OLD_MS + 1;
	feed("GPGSV,1,1,01,02,62,048,20,8");			// (and now it is the only one)
	sky_now(&k, ms, &v);
	CHECK(v.n == 2 && !find(&v, SKY_GALILEO, 4) && find(&v, SKY_GPS, 2)->snr == 20 && !v.mode && !v.hdop10 && !v.off_dm && !find(&v, SKY_GPS, 2)->used);
	// An L76K: a sentence for each of its systems, without the systems' numbers
	sky_init(&k);
	feed("GNGSA,A,3,02,05,12,,,,,,,,,,2.1,1.4,1.6,1");
	feed("GNGSA,A,3,06,09,,,,,,,,,,,2.1,1.4,1.6,4");
	feed("GPGSV,1,1,04,02,62,048,44,05,35,120,40,12,18,210,31,18,,,,0");
	feed("BDGSV,1,1,03,06,52,080,36,09,27,190,33,16,13,360,,0");
	sky_now(&k, ms, &v);
	CHECK(v.n == 7 && sky_count(&v, -1, &used) == 5 && used == 5 && v.hdop10 == 14);
	s = find(&v, SKY_GPS, 18);
	CHECK(s && s->elev == SKY_NO_ELEV && s->az == SKY_NO_AZ);
	s = find(&v, SKY_BEIDOU, 16);
	CHECK(s && s->az == 0);
	// Older ways to number them, in one sentence of all
	sky_init(&k);
	feed("GNGSV,1,1,04,70,40,100,30,193,20,200,25,301,30,150,35,201,10,10,10");
	sky_now(&k, ms, &v);
	CHECK(v.n == 4 && find(&v, SKY_GLONASS, 6) && find(&v, SKY_QZSS, 1) && find(&v, SKY_GALILEO, 1) && find(&v, SKY_BEIDOU, 1));
	feed("GNGSV,1,1,02,401,40,100,30,120,20,200,25");
	sky_now(&k, ms, &v);
	CHECK(find(&v, SKY_BEIDOU, 1) && find(&v, SKY_SBAS, 120));
	// With no fix
	feed("GNGSA,A,1,,,,,,,,,,,,,99.99,99.99,99.99,1");
	sky_now(&k, ms, &v);
	CHECK(v.mode == 1 && !v.pdop10 && !v.hdop10);
	// Wrong ones change nothing
	const sky_t was = k;
	CHECK(!sky_sentence(&k, "$GPGSV,1,1,01,02,62,048,44*00\r\n", 32, ms) && !memcmp(&was, &k, sizeof(k)));
	feed("GPGSV,2,3,01,02,62,048,44");
	feed("XXGSV,1,1,01,02,62,048,44");
	feed("GPGSV,1,1,01,0,62,048,44");
	feed("GPGSV,1,1,01,99,62,048,44");
	CHECK(k.n == was.n);
	// More than there is room for, and anything at all
	for (int p = 1; p <= 63; p += 4) {
		char b[90];
		snprintf(b, sizeof(b), "GBGSV,16,%d,63,%02d,10,010,20,%02d,10,010,20,%02d,10,010,20,%02d,10,010,20", p / 4 + 1, p, p + 1, p + 2, p + 3 > 63 ? 1 : p + 3);
		feed(b);
	}
	CHECK(k.n == SKY_MAX);
	srand(7);
	for (int i = 0; i < 300000; i++) {
		static const char *const heads[] = { "GPGSV", "GNGSV", "GNGSA", "GLGSV", "BDGSV", "GAGSV", "GPGSA", "GNGST", "GNGGA", "QZGSV" };
		char b[100];
		int o = snprintf(b, sizeof(b), "%s", heads[rand() % 10]);
		for (int f = rand() % 22; f > 0 && o < 74; f--) {
			static const char *const odd[] = { "", "A", "-1", "99999999999", "1.2.3", "3", "1" };
			o += rand() % 5 ? snprintf(b + o, sizeof(b) - (size_t)o, ",%d", rand() % (rand() % 3 ? 9 : 500)) : snprintf(b + o, sizeof(b) - (size_t)o, ",%s", odd[rand() % 7]);
		}
		ms += (uint32_t)(rand() % 3000);
		feed(b);
		sky_now(&k, ms, &v);
		bool fine = k.n <= SKY_MAX && v.n <= k.n && v.mode <= 3;
		for (int j = 0; j < v.n; j++)
			fine &= v.sat[j].kind < SKY_KINDS && (v.sat[j].elev <= 90 || v.sat[j].elev == SKY_NO_ELEV) && (v.sat[j].az < 360 || v.sat[j].az == SKY_NO_AZ) && v.sat[j].num;
		if (!fine) {
			CHECK(fine);
			break;
		}
	}
	printf("satellites: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
