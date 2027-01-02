// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The satellites that a GPS hears, for the GPS page: where each one is in the sky, how strong it is and whether the fix goes by it,
// and how well they stand. Out of its sentences GSV and GSA, and what GGA and GST say beside the place. After the DM-32UV's own
// (core/position/nmea_sky.c), with the corrections' satellites and the dilution added. Pure: the caller locks
#ifndef GPS_SKY_H
#define GPS_SKY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { SKY_GPS, SKY_GLONASS, SKY_GALILEO, SKY_BEIDOU, SKY_QZSS, SKY_SBAS, SKY_KINDS };	// (SBAS: the corrections' satellites, SouthPAN's here)
extern const char *const sky_names[SKY_KINDS];
extern const char sky_letters[SKY_KINDS + 1];	// "GRECJS", as receivers and surveyors write them: G07, E31

#define SKY_MAX		48
#define SKY_NO_ELEV	255u		// where it is isn't known yet
#define SKY_NO_AZ	0xFFFFu
#define SKY_OLD_MS	8000u		// a kind of satellite not spoken of for this long is heard no more
typedef struct {
	uint8_t kind, num;		// SKY_*, and its number as its own system has it (SBAS: 120 and on)
	uint8_t elev, snr;		// degrees over the horizon; dB-Hz, 0: it isn't heard, only known to be up there
	uint16_t az;			// degrees from north
	uint8_t missed;			// rounds since it was in one
	bool used;			// the fix goes by it
} sky_sat_t;

typedef struct {
	sky_sat_t sat[SKY_MAX];
	uint8_t n;
	uint8_t mode;			// 0: it doesn't say, 1 no fix, 2 without a height, 3 with one
	uint8_t quality;		// GGA's: 0 none, 1 a fix, 2 one with corrections
	uint16_t pdop10, hdop10, vdop10;	// 0: unknown
	uint16_t off_dm;		// how far off it may be, as GST has it, 0: it doesn't say
	uint32_t sats_ms, used_ms, off_ms;	// when it last said so (0: never)
	// its own
	uint64_t of_fix[SKY_KINDS];	// by number: what the fix goes by
	uint32_t kind_ms[SKY_KINDS];
	uint8_t sig[SKY_KINDS];
	bool gsa_run;
} sky_t;

void sky_init(sky_t *k);
// Any sentence of its, as it came ("$GPGSV,...*hh"). True: it was one of those that this is about
bool sky_sentence(sky_t *k, const char *s, size_t n, uint32_t ms);
// What is so now: what has not been spoken of lately left out, and they in order, by kind and number
void sky_now(const sky_t *k, uint32_t ms, sky_t *out);
int sky_count(const sky_t *k, int kind, int *used);	// how many of a kind are heard (-1: of all), and how many the fix goes by
// Where one goes on a round picture of the sky of radius r, north up: from its middle. False: where it is isn't known
bool sky_at(const sky_sat_t *s, int r, int *dx, int *dy);

#endif
