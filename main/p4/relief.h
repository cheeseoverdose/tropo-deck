// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The sea floor and the land in 3D on a processor without a graphics chip: the T-Display P4's two cores at 360 MHz.
//
// The ground is cut into squares of 128 x 128 cells, at eight sizes of cell (1 to 128 m). The light on every dot is
// worked out beforehand (bake.c), so a dot of the picture costs one look into memory. Three things keep it quick:
//   - The ground is drawn from the nearest to the farthest, and what is covered stays covered: nothing is drawn twice,
//     and no depths are compared.
//   - The picture is made in bands small enough for the chip's own fast memory; two cores take one each.
//   - The depth lines aren't pictures of lines: they are found from the heights once the band's dots are known, so they
//     are as sharp and as thin from every side, and only the dots that can be seen are worked on.
// While it moves it is drawn at half the size and enlarged (rl_enlarge); at rest, once at full size, smoothly. Held sideways
// it is drawn the way it will lie in the panel's memory, on its side, so turning costs nothing.
#ifndef RELIEF_H
#define RELIEF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RL_SIDE		128			// cells along a square
#define RL_W		(RL_SIDE + 2)		// ... and dots: the last two are the next square's first two
#define RL_TOP		12			// the largest cells, 4096 m: one square of them is the whole map
#define RL_SCENE	(RL_SIDE << RL_TOP)	// ... 524,288 m along (Mayor Island's own map was level 7: 16,384 m)
#define RL_FINE		5			// cells finer than this size, 32 m: in the map's south-west quarter alone, which has all the surveys in it
#define RL_HAVE		((((size_t)1 << (2 * RL_TOP)) - ((size_t)1 << (2 * (RL_TOP - RL_FINE))) + ((size_t)1 << (2 * (RL_TOP - RL_FINE + 1))) - 1) / 3)	// squares there can be, of every size: a bit for each

// A height is a number of 16 bits that counts closely where the depth lines need it and loosely where they don't: a centimetre a step from 273.6 m
// under chart datum to 3 m over it, 20 cm in the deep water under that, as far as 4000 m down, and 5 cm on the land over it, up to 833 m. (The two sorts
// of step in the sea meet where no depth line is: when they met at 300 m, that line came out ragged, half of it in either sort)
#define RL_JOIN		(-273.6f)		// metres: under it the deep water's steps
#define RL_DEEP		18632			// the number there. The closer steps are counted from it as if they began at 300 m down, so the first of them are never used:
#define RL_HOLE		2640			// ... this many. (A dot between one of either sort can come out as one: no line is drawn on it)
#define RL_ZERO		48632			// ... at chart datum
#define RL_LOW		(RL_ZERO - 10000)	// ... and 100 m down: under it there are fewer depth lines
#define RL_DRY		48932			// ... and at 3 m over it: from here on the land's steps
// ... as whole centimetres over 4000 m down, the same steps for all three: 1, 20 or 5 of them to one of the number's
static inline int32_t rl_cm(int32_t n) { return n < RL_DEEP ? 20 * n : n < RL_DRY ? n + 351368 : 5 * n + 155640; }
static inline float rl_metres(int32_t n) { return (float)rl_cm(n) * 0.01f - 4000; }
static inline int32_t rl_number(float m)
{
	const int32_t most = m < RL_JOIN ? RL_DEEP - 1 : 65535;
	const int32_t n = (int32_t)((m < RL_JOIN ? (m + 4000) * 5 : m < 3 ? (m + 300) * 100 + RL_DEEP : (m - 3) * 20 + RL_DRY) + 0.5f);
	return n < 1 ? 1 : n > most ? most : n;
}

// A dot: its height's number in the upper 16 bits, and what it looks like in the lower:
//   sea   0 LLLLL GGGGGG H KKK	its light, the glow on it, the reserve's red bars, its kind (RL_VOID: nothing known here)
//   land  1 RRRRR GGGGG BBBBB	its colour, light and all
enum { RL_VOID, RL_SEA, RL_GAP, RL_COARSE };	// RL_GAP: no lines here (a guess is drawn with broken ones); RL_COARSE: an estimate, with fewer and paler ones
#define RL_LAND		0x8000u
#define RL_BARS		0x0008u
#define RL_ANY		(RL_LAND | 7u)		// a dot with none of these is empty

// The colours it can be drawn in (relief.c has three: rl_dark, and rl_bright and rl_sharp for the sun): the eight tints of
// the depths, the one tone of its shading without them, the lines, the reserve's red, what is behind it all; and the light on the
// sea floor: how much lighter and darker what leans is (gain), between least and most of the tint, and the lines' own glow on it
typedef struct rl_hues { float tints[8][3], plain[3], ink[3], red[3], sky[3], gain, least, most, glow; } rl_hues_t;
extern const rl_hues_t rl_dark, rl_bright, rl_sharp;

typedef struct {				// a square, as it lies on the card
	uint16_t lo[64], hi[64];		// the lowest and highest number in each 16 x 16 cells; lo > hi: nothing there
	uint32_t px[RL_W * RL_W];		// row by row from the north-west corner
	uint32_t steps;				// what all its numbers count, and one: 1 the deep water's 20 cm, 2 the sea's 1, 3 the land's 5; 4 more than one of them; 0 not said
	uint32_t spare[27];			// (a whole number of the cache's lines)
} rl_square_t;

typedef struct { float x, y, z, dist, yaw, tilt, lift, side; } rl_cam_t;	// what it looks at (metres from the middle, the height
						// stretched), how far off, which way it faces, how far up from straight down; and
						// how far over the middle of the glass, and to its right, that is (1: at the edge)
enum { RL_UP, RL_LEFT, RL_RIGHT };		// how the radio is held: upright, or its top to your left, or to your right
// What is drawn: the depth lines, the reserve's bars, the sea floor's own colours, and the light and shade on it (RL_SHADE without
// RL_BED: its shape in one dark tone; RL_BED without RL_SHADE: its colours, flat; neither: black, the lines alone)
enum { RL_LINES = 1, RL_RESERVE = 2, RL_BED = 4, RL_SHADE = 8 };

#define RL_PATCHES	420			// pieces of ground in one picture, at most
#define RL_FOGS		16			// shades of farness: eight of the distance's haze, and eight more in which the ground fades away
#define RL_FADES	0.6f			// ... from so much of the way to where it stops
#define RL_TENS		((RL_DEEP + 49) / 50)	// how many tens of metres of deep water there are, 373
#define RL_GAPS		(RL_TENS + (65535 - RL_DEEP) / 100 + 2)
#define RL_ACROSS	540			// a picture is that many dots across in memory at most, for telling what is hidden
#define RL_FULL		(3 * ((RL_ACROSS + 7) / 8))	// three words (up to 96 rows of a band) to a block of eight dots
#define RL_N		8			// each of them 8 x 8 cells of a mesh
#define RL_V		((RL_N + 1) * (RL_N + 1))
typedef struct {
	const uint32_t *px;			// the square it is on
	float x, y, cell, down;			// its north-west corner from the eye, metres; its skirts' depth
	int16_t y0, y1, x0, x1;			// where it is on the screen, whole dots
	uint8_t c0, r0, step, near_side;	// its corner on the square; dots from one corner of the mesh to the next
	uint8_t l, skirts;			// the size of its square's cells; which of its near sides have a skirt: those whose neighbour is of another size
	uint16_t next;				// (the next one in the same place of the table they are found by)
	int32_t i, j;				// where it is among the pieces of its size, along the map and up it
	bool land;				// all of it is above the sea
	uint8_t steps;				// what its heights' numbers count, corners' neighbours and all: 0 the deep water's 20 cm, 1 the sea's 1, 2 the land's 5, 3 more than one of them
	int8_t fc, fr;				// where you stand, in its cells: the ones nearest to there are drawn first
	int16_t ry0[RL_N + 1], ry1[RL_N + 1];	// the highest and lowest on the screen of each row of its corners
	int16_t sx[RL_V], sy[RL_V];		// its corners on the screen, 1/16 dots
	uint16_t iz[RL_V];			// how near they are
	int16_t kx[2][RL_N + 1], ky[2][RL_N + 1];	// the feet of the skirts along its two near sides: they close the gap
	uint16_t kz[2][RL_N + 1];			// beside ground of another size
} rl_patch_t;

#define RL_SLOTS	192			// squares kept at once: 12.8 MB
enum { RL_FREE, RL_WANTED, RL_READING, RL_HERE };
typedef struct { uint8_t state; int8_t l; int16_t i, j; uint32_t used; float far; rl_square_t *sq; } rl_slot_t;

typedef struct {				// a picture's size and where it is seen from: enough to find a place on it
	int W, H;				// on the glass, as you see it; every place on the screen is told in these dots
	int w, h, way;				// in memory: fewer while it moves, and on its side when the radio is (RL_LEFT, RL_RIGHT)
	float by, nudge;			// dots of the glass to one of those; and how far on they are drawn (rl_enlarge)
	float stretch;				// heights are drawn this much taller
	float eye[3], right[3], up[3], fwd[3], f, cx, cy, izk;
	float end;				// how far off it stops, metres: from RL_FADES of that on it fades away into what is behind it all
	uint16_t *z;				// how near each dot is, w x h, 0: nothing there
} rl_view_t;

typedef struct { int todo, done, bands; } rl_share_t;	// (counted up by both cores at once)
typedef struct rl {
	// the picture
	rl_view_t v;
	int band;				// how many rows a band has
	bool fine;
	uint8_t show;
	float unit;				// dots to a line's unit
	uint32_t few;				// how much more room an estimate's lines need than a survey's, in quarters: more from far off
	rl_cam_t cam;
	float planes[6][4];			// what is in view
	float mr[3], mu[3], mf, mx, my;		// the picture's right, its up, its scale and its middle as it lies in memory
	int n;
	rl_patch_t *patch;
	uint32_t *g[2];				// each core's band: what is on each dot, and after it how near it is
	int last[2];				// the band each core did last: the one beside it starts with its last two rows
	uint32_t full[2][RL_FULL];		// ... and which rows of each block of eight dots in its band are all taken (relief.c: covered)
	rl_share_t *share, own;			// the work the two cores share: own, unless it is kept elsewhere
	float near_by;				// how far off the ground may be before its mesh gets coarser, metres: past what is looked at
	bool (*enough)(void);			// asked by core 0 before each piece of ground: true, and the picture is left unfinished (cut)
	bool cut;
	// the squares
	rl_slot_t slot[RL_SLOTS];
	uint16_t find[512];
	uint8_t have[RL_HAVE / 8 + 8];		// which there are on the card
	uint32_t frame;
	int missing;
	float ox, oy;
	float coarse;				// more than 1: larger cells, to stay under RL_PATCHES
	float plain;				// ground that is all above the sea is drawn with cells this much larger: the time goes to the sea floor
	// the colours, ready mixed
	struct { uint32_t base[32], glow[64]; } mix[RL_FOGS][8];	// farness, depth's tint: by the light on it, and the glow over that
	uint32_t *dye;				// ... and the two added up for every light and glow, 2048 for each of those
	struct { uint16_t from; uint8_t below, above; } gaps[4][RL_GAPS];	// the lines to either side of each metre: every 1, 5, 10 and 50 m; and in the deep water of each ten: every 10, 50, 100 and 500
	uint16_t ink[RL_FOGS], red[RL_FOGS], sky, fog_left[RL_FOGS];
	uint8_t fog_at[512];			// by how near a dot is: in steps of 16 up to 4096, and from there on of 256 (the second half)
	uint32_t how[3][1024], inv[2][256];	// which lines show where the ground falls this steeply: down to 100 m, under that, and in the deep water; and one over the fall
	uint8_t room[1024][4];			// ... and half the width a line of each kind may have there, 1/32 dots: less where they crowd
	int16_t wide[1024][4];			// ... so how far from its middle a line still inks a dot, 1/128 dots, in a picture of this size
	int32_t reach[4];			// (that, at a line's widest)
	float wide_unit;			// the unit those were made for
	float fog_izk, fog_end;
	uint8_t shown, coloured;
	uint8_t lk[32];
	const struct rl_hues *hues;		// the colours it is in
	uint16_t sky_add[RL_FOGS][3];		// what the pale distance adds to the land, by how far off
#ifdef RL_COUNT
	uint32_t work[RL_COUNT];		// for the preview: how much there was to do (it works out from this how long a P4 would take)
#endif
} rl_t;
#ifdef RL_COUNT
// (DOTS: every dot a row went over, taken already or not; SHADED and LANDS: the sea floor's and the land's dots in the finished picture;
// BEHIND: pieces passed over in a band, hidden; EMPTY: the dots of the rows over all of the ground)
enum { RL_CELLS, RL_ROWS, RL_DOTS, RL_LANDS, RL_SHADED, RL_LINED, RL_VISITS, RL_BEHIND, RL_EMPTY };
extern uint32_t *rl_work_;
#define RL_DID(what, n) (rl_work_[what] += (uint32_t)(n))
#else
#define RL_DID(what, n) ((void)0)
#endif

// Memory: big for what is large (PSRAM), fast for the two cores' bands (inside the chip, if there is room)
bool rl_init(rl_t *r, int slots, void *(*big)(size_t), void *(*fast)(size_t));
void rl_free(rl_t *r);				// ... with free(), all of it but r itself
void rl_scene(rl_t *r, float x, float y);	// its south-west corner, metres from its middle
void rl_colours(rl_t *r, const rl_hues_t *h);	// from the next picture on
void rl_has(rl_t *r, int l, int i, int j, bool has);	// whether there is such a square on the card
// The squares wanted: the next to read, or NULL; and when it has been (or can't be)
rl_slot_t *rl_wanted(rl_t *r);
void rl_came(rl_t *r, rl_slot_t *s, bool ok);

// A picture. What it is of, and what is in it: one core. W x H dots of the glass as you see it, held that way; f: how many dots a
// metre is, a metre off; unit: dots to a line's unit; by: 1 at rest, 2, 2.5 or 3 while it moves. Then both cores call rl_work,
// which comes back when there is nothing left for that one to do (0 alone does all of it, where there is only one); out is the
// picture's first dot in memory (r->v.w x r->v.h of them), z as many for how near they are
void rl_look(rl_t *r, const rl_cam_t *cam, int W, int H, int way, float f, float unit, float by, uint16_t *z);
void rl_begin(rl_t *r);
void rl_work(rl_t *r, int core, uint16_t *out, int stride);
void rl_stop(rl_t *r);				// ... no more of it: they come back after the piece of ground they are at (a millisecond or so)

// Over the picture. A place on the screen: x, y, and its nearness; false behind you
bool rl_project(const rl_view_t *v, float x, float y, float z, float *sx, float *sy, float *w);
float rl_fades(const rl_view_t *v, float off);			// how much of the ground that far off has faded away, 0 to 1
bool rl_seen(const rl_view_t *v, float sx, float sy, float w);		// nothing is in front of it
bool rl_hit(const rl_view_t *v, float sx, float sy, float p[3]);		// the ground under a dot of the screen
bool rl_height_of(rl_t *r, float x, float y, float *h, bool *best);	// how high the ground is there, from the finest square that is here; best: there is no finer one on the card
static inline bool rl_height(rl_t *r, float x, float y, float *h) { bool best; return rl_height_of(r, x, y, h, &best); }
// A line of n points on the ground (x, y, height), this wide; step: only every so manieth of them, and the last
void rl_line(const rl_view_t *v, uint16_t *out, int stride, const float *p, int n, int step, float width, uint16_t c, int a);
// Whether a ball can be seen in it at all: rl_edges first, once for a picture
typedef struct { float left[2], right[2], top[2], foot[2]; } rl_edges_t;
void rl_edges(const rl_view_t *v, rl_edges_t *e);
bool rl_inside(const rl_view_t *v, const rl_edges_t *e, float x, float y, float z, float radius, float *off);	// off: how far away it is
// A small picture to the glass's size, still lying as it does in memory; or some of the rows that makes (rl_large_rows of them), so
// that two cores can each make a part
void rl_enlarge(const rl_view_t *v, const uint16_t *in, uint16_t *out, int stride);
int rl_large_rows(const rl_view_t *v);
void rl_enlarge_rows(const rl_view_t *v, const uint16_t *in, uint16_t *out, int stride, int y0, int y1);

// ---- Before: the squares made from the surveys (bake.c) -----------------------------------------------------------
// The page's squares are 512 x 512 cells with 6 more all round, 525 dots a side: the height as surveyed and evened out
// (in steps of step metres from -zero, 65535 none), and its kind. This makes the 128 x 128 square at tc, tr (0 to 3,
// from the north-west) of it. x, y: its north-west corner, metres from the middle of the scene
#define BK_S 525
typedef struct { const uint16_t *raw, *even; const uint8_t *kind; float step, zero, cell, x, y; const float (*reserve)[2]; int nreserve; } bk_src_t;
bool bk_square(const bk_src_t *s, int tc, int tr, rl_square_t *out);	// false: there is nothing in it
void bk_even(const uint16_t *raw, uint16_t *even, int level, float step, float zero, float *work);	// work: 4 * 525 * 525
void bk_half(const uint16_t *raw, const uint16_t *even, const uint8_t *kind, uint16_t *raw2, uint16_t *even2, uint8_t *kind2);	// twice the cell, in the first quarter
#endif
