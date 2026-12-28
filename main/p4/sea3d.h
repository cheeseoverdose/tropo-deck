// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The sea floor in 3D on the T-Display P4: the ground (relief.h), and over it the shore, the names of bays, rocks and
// pinnacles, soundings, the reserve, and you on the water with the depth under you. One finger moves it, two pinch, turn
// and tilt it, a tap says how deep it is. It is drawn the way the radio is held, upright or sideways (ui_held).
#ifndef SEA3D_H
#define SEA3D_H

#include "relief.h"
#include "p4/ui.h"

extern scr_t scr_sea3d;

// What goes over the ground, one file on the card (scene.bin, made by pack.py). Places are metres from the scene's middle
typedef struct { char magic[4]; uint16_t version, names, lines, tides; uint32_t spots, points, corners; } s3_head_t;
typedef struct { float x, y; } s3_corner_t;				// the reserve's
typedef struct { float x, y, depth, stands; uint8_t kind, rank, known, spare; char name[32], second[28]; } s3_name_t;
typedef struct { uint32_t first, n; uint8_t kind, loop; uint16_t spare; } s3_line_t;	// 0 the shore, 2 the reserve's edge
typedef struct { uint32_t minute; int16_t cm; uint16_t high; } s3_tide_t;	// high and low water: minutes since 1970, over chart datum
typedef struct { float x, y; uint16_t dm, rank; } s3_spot_t;		// a sounding: decimetres deep; in the order of its rank
// (version 2: a map of more than Mayor Island's own 16 km) after the head: the ring the view is kept in (its middle, how far out: less than 0 for a square, that far each way), how
// far off it may be looked at from, and how many places there are to go to; those come last: where each is looked at, from how far, facing
// which way and tilted how, and its name. A name's spare is 1 when it shows from any distance (a town, a big island). After the places, the
// surveys: the box each ship's depths lie in, and what to say of them on a depth's card (which survey, and how good it is). A box whose
// text ends in a kind (its last byte: S3_GRID) speaks for that kind there instead: which coarse grid an estimate is from
typedef struct { float ring[3], far; uint32_t places, surveys; } s3_more_t;
typedef struct { float x, y, dist, yaw, tilt; char name[32]; } s3_place_t;
typedef struct { float x0, y0, x1, y1; char say[48]; } s3_survey_t;
bool sea3d_start(rl_t *r, const uint8_t *scene, size_t n);		// (scene stays where it is meanwhile)
void sea3d_end(void);					// ... and all the memory it took is given back; its page isn't drawn after this

// Where you've been, a day at a time. The rest of the radio keeps it, as it keeps a trip, and the map draws it: a line on the water as
// the tide has it now, and on the ground where you were ashore. The radio gives all of its points whenever the track isn't just one
// point longer than it was (at first, and when a day has gone), the oldest first, and after that each point as it keeps it. A point
// is metres from the scene's middle, as sea3d_spot makes it of a position; fresh: a new piece of line starts at it (the first of a
// day, or the first after a gap)
// A day of it, for the menu: what it is called ("Today", "Yesterday", or its date as the radio writes one), and what there is to say
// of it ("3.8 km \xB7 05:01 to 06:23"), in the screen's own letters
typedef struct { char name[24], says[48]; } s3_day_t;
void sea3d_track(const float *xy, const uint8_t *fresh, int n);		// (the map keeps a copy of its own; on the screens' task, as sea3d_me)
void sea3d_track_add(float x, float y, bool fresh);
void sea3d_spot(double lat, double lon, float *x, float *y);		// a position (WGS84) as the map counts places
void sea3d_from(float x, float y, double *lat, double *lon);		// ... and back
bool sea3d_covers(float x, float y);					// it can be looked at: the view is kept to a part of the map (s3_more_t)

// What the rest of the radio does for it
typedef struct {
	// how high the ground is at a place, from the surveys themselves, to the centimetre. False: nobody has measured there
	bool (*ground)(float x, float y, float *h, int *kind);
	uint32_t (*now)(void);				// seconds since 1970, or 0
	void (*no_fix)(void);				// the button that finds you, without a GPS fix
	// the two cores: start wakes the other one (rl_work, core 1) and comes back at once; finish does its own share (core 0) and
	// waits for the other. start NULL: there is one core
	void (*start)(rl_t *r, uint16_t *out, int stride);
	void (*finish)(rl_t *r, uint16_t *out, int stride);
	int (*took)(void);				// how long the last picture took, ms; NULL: by the clock
	bool (*waiting)(void);				// a finger has done something that hasn't been looked at yet, or NULL
	// The track's days for the menu, the newest first: as many as there is room for (most), and how many there are in all. And
	// one of those deleted (its place among them), or every day there is (-1): what is left is given again (sea3d_track).
	// NULL: no track is kept, and the menu has nothing about one
	int (*days)(s3_day_t *d, int most, int *all);
	void (*forget)(int day);
	void (*other)(void);				// another map instead of this one: a sheet to pick it from. NULL: there is none
	void (*changed)(void);				// what it shows is no longer what it was (sea3d_prefs), or NULL
	// How high the sea is at a place now, over chart datum, and which way it goes. NULL, or false: the map's own table says it (one
	// place's, for all of the map)
	bool (*sea)(float x, float y, float *h, bool *rising);
	// What else of the radio's is on the map, all of it on the screens' task: waypoints, stations, photos, and the way to where you are
	// going. over: they are drawn (sea3d_glass and the rest under it), and names keep clear of them; still: the picture is at rest.
	// tapped: one of them is under that dot of the screen, and its card is up from then on. card: how high the card of the one that is
	// picked is, or 0; draw_card draws it, or closes it. NULL: there is none of that
	void (*over)(bool still);
	bool (*tapped)(float x, float y);
	int (*card)(void);
	void (*draw_card)(bool close);
	int (*top)(bool draw, int *wide);		// what is at the top at the left: how far down the map it comes, and how wide it is
	int (*rows)(mitem_t *it);			// their switches, for the menu: how many. And one of those has been tapped
	void (*row)(int i);
	void (*place)(float x, float y, const char *name, bool go);	// that place is gone to, or a waypoint is made of it
} s3_radio_t;
extern s3_radio_t s3_radio;
void sea3d_me(bool on, double lat, double lon, float course, float knots, bool moving);	// a fix (WGS84), or none
// For what is drawn from over(), and for its cards. A place is metres from the scene's middle, and what is there stands on the water as
// it is now, or on the ground where that is higher
bool sea3d_glass(float x, float y, float *sx, float *sy, bool *behind);	// where on the screen that is; behind: there is ground in front of it. False: out of view
void sea3d_stalk(float x, float y, uint16_t c);		// from there straight down to the sea floor
void sea3d_leg(const float *from, const float *to, bool dashed, uint16_t c);	// a line on the water from one place to another; from NULL: from you; c 0: the colour of the way you're going
void sea3d_keep(int x0, int y0, int x1, int y1);	// no name goes there: dots of the screen
void sea3d_depth(float x, float y, char *b, size_t n);	// how deep it is there, in a line; "": nobody knows
void sea3d_near(float x, float y);			// it is looked at from closer
void sea3d_see(float x0, float y0, float x1, float y1);	// all of that is
void sea3d_pick(float x, float y, const char *name);	// its card is up, as if it had been tapped; name: what it is called, or NULL
bool sea3d_ring(const void *scene, size_t n, float ring[3]);	// the part of the map its view is kept to, from the first S3_FIRST bytes of its file
#define S3_FIRST (sizeof(s3_head_t) + sizeof(s3_more_t))
bool sea3d_within(const float ring[3], float x, float y);

void sea3d_came(void);					// a square has been read
bool sea3d_has_me(void);				// it has been given a fix (sea3d_me)
bool sea3d_follows(void);				// the map goes after you, or will when there is a fix
void sea3d_follow(bool on);				// ... it does from now on, or doesn't
uint32_t sea3d_prefs(void);				// what it shows and in which colours, to be kept and given back
void sea3d_prefer(uint32_t p);
bool sea3d_moving(void);
int sea3d_missing(void);				// how many of the squares the last picture wanted weren't here
void sea3d_wheel(float by, int x, int y);		// for a computer's mouse: nearer or farther by so much about a point of the screen as it is seen
void sea3d_orbit(int begin, float dx, float dy);	// ... turned and tilted
void sea3d_cam(const rl_cam_t *c);
void sea3d_hue(int k);
const rl_cam_t *sea3d_where(void);
extern int s3_ms_moving, s3_ms_still;			// how long the last picture of each kind took
extern int sea3d_labels;				// how many names and numbers are on it
bool sea3d_shows(const char *what);			// that name is one of them
extern int s3_laid, s3_trail;				// how many of the track's heights the last picture at rest had found again; about how many dots of it the last picture had

enum { S3_SHIP = 1, S3_LASER, S3_LAND, S3_CLOSED, S3_GUESS, S3_GRID, S3_ISLET, S3_LAKE, S3_ROUGH, S3_SWATH, S3_OCEAN, S3_LANE = 254 };	// (254: ship sonar with a depth every 20 m, the shipping lane's)
#define S3_ESTIMATE(k)	((k) == S3_GRID || (k) == S3_OCEAN)	// run in between old soundings, not a survey: told in whole metres
#endif
