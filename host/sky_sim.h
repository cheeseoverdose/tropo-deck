// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A pretend sky for the tests and the pictures: the satellites that a u-blox M10 tells of in a second (NMEA 4.11: GSA with the
// system's number, GSV with the signal's), as they could stand over New Zealand
#ifndef SKY_SIM_H
#define SKY_SIM_H
#include <stdio.h>
#include <string.h>

typedef struct { const char *talk; int sys, sig; struct { int prn, el, az, snr; bool used; } s[12]; int n; } sim_sys_t;
static const sim_sys_t sim_systems[] = {
	{ "GP", 1, 1, { { 2, 62, 48, 44, true }, { 5, 35, 120, 40, true }, { 7, 8, 210, 21, false }, { 12, 48, 331, 42, true }, { 15, 21, 90, 33, true }, { 18, 77, 200, 47, true },
			{ 23, 14, 285, 27, false }, { 25, 30, 170, 38, true }, { 29, 55, 260, 43, true }, { 31, 5, 20, 0, false }, { 35, 36, 312, 37, false } }, 11 },
	{ "GL", 2, 1, { { 65, 40, 15, 39, true }, { 72, 66, 140, 41, true }, { 73, 12, 190, 24, false }, { 80, 25, 250, 31, true }, { 88, 3, 330, 0, false } }, 5 },
	{ "GA", 3, 7, { { 4, 50, 75, 41, true }, { 9, 33, 155, 36, true }, { 11, 71, 300, 44, true }, { 19, 10, 225, 20, false }, { 27, 28, 345, 35, true }, { 36, 17, 110, 29, false } }, 6 },
	{ "GB", 4, 1, { { 6, 58, 325, 40, true }, { 16, 44, 350, 38, true }, { 21, 22, 60, 30, true }, { 26, 9, 130, 18, false }, { 39, 65, 10, 42, true }, { 45, 31, 205, 34, true },
			{ 60, 38, 305, 0, false } }, 7 },
};

static void sim_sky(void (*nmea)(const char *body), int least)	// those stronger than that are heard
{
	char b[120];
	for (unsigned k = 0; k < sizeof(sim_systems) / sizeof(sim_systems[0]); k++) {
		const sim_sys_t *y = &sim_systems[k];
		int o = snprintf(b, sizeof(b), "GNGSA,A,%d", least ? 1 : 3), in = 0;
		for (int i = 0; i < y->n; i++)
			if (y->s[i].used && !least && in < 12) {
				o += snprintf(b + o, sizeof(b) - (size_t)o, ",%02d", y->s[i].prn);
				in++;
			}
		while (in++ < 12)
			o += snprintf(b + o, sizeof(b) - (size_t)o, ",");
		snprintf(b + o, sizeof(b) - (size_t)o, least ? ",99.99,99.99,99.99,%d" : ",1.2,0.7,1.0,%d", y->sys);
		nmea(b);
	}
	for (unsigned k = 0; k < sizeof(sim_systems) / sizeof(sim_systems[0]); k++) {
		const sim_sys_t *y = &sim_systems[k];
		const int all = (y->n + 3) / 4;
		for (int m = 0; m < all; m++) {
			int o = snprintf(b, sizeof(b), "%sGSV,%d,%d,%02d", y->talk, all, m + 1, y->n);
			for (int i = m * 4; i < m * 4 + 4 && i < y->n; i++)
				if (y->s[i].snr > least)
					o += snprintf(b + o, sizeof(b) - (size_t)o, ",%02d,%02d,%03d,%02d", y->s[i].prn, y->s[i].el, y->s[i].az, y->s[i].snr);
				else
					o += snprintf(b + o, sizeof(b) - (size_t)o, ",%02d,%02d,%03d,", y->s[i].prn, y->s[i].el, y->s[i].az);
			snprintf(b + o, sizeof(b) - (size_t)o, ",%d", y->sig);
			nmea(b);
		}
	}
}
#endif
