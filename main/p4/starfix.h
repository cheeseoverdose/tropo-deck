// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Star fix: where the P4 is, by the stars alone. These are the sums, with nothing of the board in them: the stars in a picture
// found and named, and from several pictures, with which way was down in each and the time, a place on the Earth. No
// satellites, no network, and no idea beforehand of where that might be. starscr.c has the screens, host/test_star.c the
// tests. They are the same sums as in Tropo Tab's web/starfix.js, which has more of the reasons.
//
// The P4's own axes here: x to the right of the screen held upright, y to its top, z out of the glass.
#ifndef STARFIX_H
#define STARFIX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STAR_DOTS	120		// so many dots of a picture are looked at, the brightest
#define STAR_SHOTS	16		// so many pictures to a reading
#define STAR_MAPS	4
#define STAR_KM		6371.0

// ---- The time, and the sky at it -----------------------------------------------------------------------------------
typedef struct {
	double ms, T;			// unix time, ms; centuries from 2000
	double M[9], V[3];		// from the catalogue's axes to tonight's, and the Earth's own speed
	double gast, eps;		// how far the Earth has turned
} star_sky_t;
void star_sky(double unix_ms, star_sky_t *s);
double star_spin(double unix_ms);	// how far the Earth's turning is ahead of the clocks, s (UT1 - UTC)
double star_air(double zenith);		// how far the air lifts a star so far from overhead: radians, both

// ---- The stars it knows -------------------------------------------------------------------------------------------
int star_count(void);
float star_mag(int k);
const char *star_name(int k);		// "" for most
typedef struct star_finder star_finder_t;
star_finder_t *star_finder(const star_sky_t *s);	// made for tonight: good for half a day. NULL: no memory
void star_finder_free(star_finder_t *f);
const float *star_dirs(const star_finder_t *f);		// where they all are: three numbers each

// ---- The dots in a picture ----------------------------------------------------------------------------------------
typedef struct { float x, y, light; } star_dot_t;	// from the picture's first dot; and how much light
typedef struct {
	int n;				// how many dots were found
	int sky;			// how bright the sky is between them: thousandths of all that the chip can say
	int hot;			// lone bright dots that the chip has of itself, taken out
	float grain;			// how rough the sky is, in the picture's own measure
} star_seen_t;
// sum: some looks on top of one another as the chip gives them, one color to a dot, each up to full: worked on where it is, and
// lost by it. The brightest dots into d, how many. Below 0: no memory
int star_find(uint16_t *sum, int w, int h, int full, star_dot_t *d, int max, star_seen_t *seen);

// ---- Which stars they are -----------------------------------------------------------------------------------------
typedef struct { double f, k1, k2, cx, cy; } star_lens_t;	// how many dots long the lens is, how it bends, where its middle is
typedef struct {
	float x, y;			// where it is in the picture, from its middle
	float s[3];			// ... and in tonight's sky
	uint16_t k;			// the star
	uint8_t i;			// the dot
} star_pair_t;
enum { STAR_OK, STAR_FEW, STAR_NONE, STAR_TIME };
typedef struct {
	uint8_t how;			// STAR_*
	bool mirrored;			// it is seen as in a mirror
	int n;
	star_pair_t p[STAR_DOTS];
	double R[9];			// from the sky's axes to the camera's: right, down, ahead
	star_lens_t lens;
	float rms;			// how far they are from where they should be, dots
} star_named_t;
typedef struct {			// what is known of the camera beforehand
	double f, k1;			// how long the lens may be, in dots, and how it bends
	int spread;			// so many steps of 1.5% either way of that are tried; and from ten on, lenses that bend more as well
	int8_t mirrored;		// whether its pictures are as in a mirror: 1, 0, or below 0 when that isn't known
} star_guess_t;
// most_ms: it gives up after so long, by now(). stop: NULL, or it says when the answer isn't wanted any more
void star_identify(const star_dot_t *d, int n, int w, int h, const star_finder_t *f, const star_guess_t *g, uint32_t most_ms, uint32_t (*now)(void),
		   bool (*stop)(void), star_named_t *out);

// ---- How gravity leans --------------------------------------------------------------------------------------------
// A map of how far the upper end of a plumb line leans to the north and the east, as Tropo Tab's tools/plumb.py makes them (.lean): read
// from wherever it is, a few bytes at a time
typedef struct star_lean {
	bool (*read)(const struct star_lean *m, uint32_t at, void *to, uint32_t n);
	const void *ctx;
	int32_t rows, cols;
	double south, west, step, unit;	// degrees, and seconds of arc
} star_lean_t;
bool star_lean_open(star_lean_t *m);	// read and ctx are set: what it is
extern const char *const star_lean_of;	// whose the map in the firmware is
// New Zealand's, which is in the firmware: the North Island's as fine as LINZ has it, 1.8 km, and the rest every 5.5 km. How many maps those are, 2 (0: no
// memory). They take half a megabyte, and keep it: star_lean_home_done
int star_lean_home(star_lean_t m[2]);
void star_lean_home_done(void);
void star_lean_use(const star_lean_t *maps, int n);	// these from now on, the finest first (they are copied)
bool star_lean_at(double lat, double lon, double lean[2], bool *coarse);	// seconds of arc, north and east. False: it isn't known there

// ---- The place ----------------------------------------------------------------------------------------------------
typedef struct {
	star_named_t s;
	double felt[3];			// what the tilt chip read, lying still, in g along the P4's axes: on its back z is about 1
	double ms;			// the middle of it, unix time
	bool lifted;
} star_shot_t;
typedef struct {			// what is known of the tilt chip from before, and how surely
	double gain[4], sd[4];
} star_chip_t;
typedef struct {
	double lat, lon, own;		// own: how sure it is by itself, km (19 of 20)
	uint8_t photos;
	bool leaned, coarse;		// put right by how gravity leans there; by a coarser map of that than LINZ's own
	double by[2];			// ... that far to the north and the east, m
} star_reading_t;
typedef struct {
	star_reading_t r;
	double within;			// km, 19 times of 20: all that can be out
	double rough[2];		// the place before that was put right
	double off[3], gain[4], gain_sd[4];
	double off_deg, grain_deg;	// how far the chip was out; how much one photo differs from the others
	double turned;			// how far round the P4 was turned, degrees
	int by;				// which way the camera's picture lies in the P4's axes: quarter turns, 0 to 3
	bool by_sure;			// ... and that has shown: there were three or more, and one of them was lifted
	double f, k1;			// how long the lens is, dots, and how it bends
	double top[STAR_SHOTS];		// which way the P4's top pointed in each, degrees from true north
	double slope[STAR_SHOTS];	// how far it leaned in each, degrees
	double left[STAR_SHOTS];	// how far each is from what the others say, km
	int n;
} star_fix_t;
// by: as it was found before, or below 0: not known yet. That matters: the place is up to twice as far off as what the P4 lies on slopes, if it is
// wrong. At most STAR_SHOTS of them. False: too few stars, or no memory
bool star_solve(const star_shot_t *shots, int n, const star_chip_t *known, int by, star_fix_t *f);
void star_average(const star_reading_t *r, int n, star_reading_t *a, double *within);	// several readings at one spot, as one
double star_km(double lat, double lon, double lat2, double lon2);

// ---- A made-up night ----------------------------------------------------------------------------------------------
// What a picture would show at a place, the P4 turned round so far on something that slopes and lifted at one edge, and what its tilt
// chip would feel: for a practice, and the tests
typedef struct {
	double ms, lat, lon, round;	// degrees
	double slope[2], lift[2];
	double off[3], gain[4];
	int w, h;
	double f, k1, k2, seen;		// the lens; seen: the faintest star that shows
	double noise;			// of the chip, g
	uint32_t *seed;
} star_night_t;
int star_pretend(const star_night_t *n, const star_sky_t *s, const star_finder_t *f, star_dot_t *d, int max, double felt[3]);

#endif
