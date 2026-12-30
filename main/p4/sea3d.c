// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "sea3d.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI		3.14159265f
#define MOST		(LCD_W * (LCD_H - UI_STATUS - UI_TABS))	// dots of map there are at most: held upright
#define FOCAL		(LCD_W * 0.5f / 0.34432761f)	// a metre a metre off, dots: 38 degrees across the glass held upright, and as
						// large sideways, so that nothing grows or shrinks when it is turned
#define UNIT		1.6f			// dots to a line's unit
#define HIGH		2.1f			// high water, over chart datum: where the land starts
#define MEAN		1.1f			// the sea's mean level
#define SLOP		14
#define NEAREST		30.0f			// how close and how far off it can be looked at, metres
static float farthest = 16500.0f, bound[3] = { 0, 75, 4700 };	// (the map says: s3_more_t)

// What is written and drawn over the ground, in each of the colours the ground can be in (relief.c: rl_dark, rl_bright, rl_sharp): names,
// those of waters, the reserve's, soundings, what goes round a letter, the shore, the reserve's edge, where you've been, and the way to where you're going
typedef struct { const char *name; const rl_hues_t *ground; uint16_t ink, water, closed, sound, edge, shore, red, track, way; } hue_t;
static const hue_t hues[3] = {
	{ "Dark", &rl_dark, RGB(255, 255, 255), RGB(140, 203, 255), RGB(255, 106, 106), RGB(235, 240, 245), 0, RGB(230, 242, 250), RGB(255, 70, 70), RGB(255, 178, 41), RGB(255, 96, 230) },
	{ "Bright", &rl_bright, RGB(14, 34, 94), RGB(11, 74, 158), RGB(200, 16, 16), RGB(14, 34, 94), RGB(255, 255, 247), RGB(20, 46, 100), RGB(200, 16, 16), RGB(204, 26, 122), RGB(100, 0, 190) },
	{ "High contrast", &rl_sharp, 0, RGB(0, 42, 122), RGB(208, 0, 0), 0, RGB(255, 255, 255), 0, RGB(220, 0, 0), RGB(189, 0, 107), RGB(110, 0, 200) } };
static int hue;					// which of them
#define WHITE	(hues[hue].ink)
#define WATER	(hues[hue].water)
#define CLOSED	(hues[hue].closed)
#define SOUND	(hues[hue].sound)
#define EDGE	(hues[hue].edge)
// The Pi's page's colours, for what is over the picture: light buttons would outshine the dark water
static const theme_t dark = { .bg = RGB(16, 20, 24), .fg = RGB(230, 238, 233), .dim = RGB(164, 176, 184), .acc = RGB(102, 187, 106), .accfg = RGB(11, 26, 12),
	.bar = RGB(28, 44, 36), .barfg = RGB(240, 245, 240), .bardim = RGB(158, 176, 164), .warn = RGB(255, 183, 77), .ok = RGB(102, 187, 106),
	.line = RGB(58, 68, 78), .panel = RGB(26, 32, 38), .card = RGB(22, 28, 34), .press = RGB(48, 60, 70) };

s3_radio_t s3_radio;
int s3_ms_moving, s3_ms_still, sea3d_labels;
static rl_t *R;
static uint16_t *half[2], *canvas;		// the picture while it moves (one is shown, the other being drawn), and at rest
static uint16_t *half_z[2], *canvas_z;
static rl_view_t V;				// the picture on the glass: where it was seen from
static int way;					// how the radio is held, as this page is laid out now
static struct { int x, y, w, h, left, right; } M;	// the map on the screen. At its left and right: kept clear for the camera's hole
static bool drawn_ok, fresh;			// canvas is of now; squares have come since
static const s3_corner_t *corner;
static const s3_name_t *name;
static const s3_line_t *line;
static const float *point;
static const s3_tide_t *tide;
static const s3_spot_t *spot;
static const s3_place_t *site;
static const s3_survey_t *survey;		// whose depths lie where (the ships')
static int nsurvey;
static int ncorner, nname, nline, ntide, nspot, nsite, at_site, at_wreck = -1;	// (the wreck gone to last, among the names; -1: a place)
static float *base;				// the ground under each name (base_of)
static uint8_t *base_sure;			// 0: not found yet, 1: from a coarser square than there is, 2: from the finest
// The lines are gone through a piece at a time: only those in view, and from far off not every point
#define PIECE 24
typedef struct { float x, y, z, r, gap; } ball_t;	// round a piece's points: its middle and how far out it goes; and how far apart they are
typedef struct { const float *p; uint8_t n, kind; ball_t b; } piece_t;	// n points
static piece_t *pieces;
static float *joins;				// the two points of each line that closes a loop
static int npiece;
#define BUNCH 16
static ball_t *bunches;				// ... and round every sixteen of them that follow one another: a coast of thousands of pieces is mostly out of view
// BED: the sea floor's own colours; SHADE: the light and shade on it (alone: its shape in one dark tone between the lines)
// PACE: how many pictures a second it manages, in a corner
enum { SHOW_LINES = 1, SHOW_SPOTS = 2, SHOW_NAMES = 4, SHOW_RESERVE = 8, SHOW_BED = 16, SHOW_SHADE = 32, SHOW_TRACK = 64, SHOW_PACE = 128 };
static uint8_t show = 255;
// How much taller than it is the ground is drawn: a sea floor falls so gently that at its own height most of it looks flat. Twice,
// until something else is picked (sea3d_prefs keeps which of them). None is more than what the pieces of lines allow for (ball_of)
static const float stretches[5] = { 2, 1, 1.5f, 3, 5 };
static int taller;
#define TALL	(stretches[taller])

static void lay(void)
{
	way = d_way;
	M.x = way == D_RIGHT ? UI_RAIL : 0;
	M.y = UI_STATUS;
	M.w = D_W - (way == D_UP ? 0 : UI_RAIL);
	M.h = D_H - UI_STATUS - (way == D_UP ? UI_TABS : 0);
	M.left = way == D_LEFT ? UI_HOLE_END : 0;
	M.right = way == D_RIGHT ? UI_HOLE_END : 0;
}

static ball_t ball_of(const float *p, int n)
{
	float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f }, along = 0, r = 0;
	for (int i = 0; i < n; i++) {
		for (int k = 0; k < 3; k++) {
			lo[k] = fminf(lo[k], p[3 * i + k]);
			hi[k] = fmaxf(hi[k], p[3 * i + k]);
		}
		if (i)
			along += hypotf(p[3 * i] - p[3 * i - 3], p[3 * i + 1] - p[3 * i - 2]);
	}
	for (int k = 0; k < 3; k++) {			// (the heights as much taller as they can be drawn)
		const float d = (hi[k] - lo[k]) * (k == 2 ? 5 : 1) / 2;
		r += d * d;
	}
	return (ball_t){ (lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2, sqrtf(r) + 1, n > 1 ? fmaxf(along / (float)(n - 1), 0.1f) : 1 };
}
static void add_piece(const float *p, int n, int kind)
{
	pieces[npiece++] = (piece_t){ p, (uint8_t)n, (uint8_t)kind, ball_of(p, n) };
}
static bool cut_lines(void)
{
	int n = 0, loops = 0;
	for (int i = 0; i < nline; i++) {
		n += (int)line[i].n / (PIECE - 1) + 2;
		loops += line[i].loop;
	}
	pieces = malloc((size_t)(n + 1) * sizeof(*pieces));	// (a map may have no line at all, and of nothing the P4 gives nothing)
	float *join = joins = malloc((size_t)(loops + 1) * 6 * sizeof(float));
	if (!pieces || !join)
		return false;
	npiece = 0;
	for (int i = 0; i < nline; i++) {
		const s3_line_t *l = &line[i];
		const float *p = point + 3 * l->first;
		for (int k = 0; k + 1 < (int)l->n; k += PIECE - 1)
			add_piece(p + 3 * k, (int)l->n - k < PIECE ? (int)l->n - k : PIECE, l->kind);
		if (l->loop) {				// from its end back to its start
			memcpy(join, p + 3 * (l->n - 1), 3 * sizeof(float));
			memcpy(join + 3, p, 3 * sizeof(float));
			add_piece(join, 2, l->kind);
			join += 6;
		}
	}
	bunches = malloc((size_t)(npiece / BUNCH + 1) * sizeof(*bunches));
	if (!bunches)
		return false;
	for (int k = 0; k < npiece; k += BUNCH) {
		const int m = npiece - k < BUNCH ? npiece - k : BUNCH;
		ball_t b = { 0, 0, 0, 0, 1 };
		for (int i = k; i < k + m; i++) {
			b.x += pieces[i].b.x / (float)m;
			b.y += pieces[i].b.y / (float)m;
			b.z += pieces[i].b.z / (float)m;
		}
		for (int i = k; i < k + m; i++) {	// (as much taller as the heights can be drawn, as each piece's own is)
			const float dx = pieces[i].b.x - b.x, dy = pieces[i].b.y - b.y, dz = (pieces[i].b.z - b.z) * 5;
			b.r = fmaxf(b.r, sqrtf(dx * dx + dy * dy + dz * dz) + pieces[i].b.r);
		}
		bunches[k / BUNCH] = b;
	}
	return true;
}

// The soundings, in flocks of so many as they come, each with the piece of the map it lies in: they come tile by tile, so most of the
// flocks are small, and a view has to go through only the few that are near it
#define FLOCK 64
typedef struct { float x0, y0, x1, y1; } flock_t;
static flock_t *flocks;
static void gather(void)
{
	flocks = nspot ? malloc((size_t)((nspot + FLOCK - 1) / FLOCK) * sizeof(*flocks)) : NULL;
	if (!flocks)
		return;					// (all of them are gone through, then)
	for (int i = 0; i < nspot; i++) {
		flock_t *const f = &flocks[i / FLOCK];
		if (!(i % FLOCK))
			*f = (flock_t){ spot[i].x, spot[i].y, spot[i].x, spot[i].y };
		f->x0 = fminf(f->x0, spot[i].x);
		f->y0 = fminf(f->y0, spot[i].y);
		f->x1 = fmaxf(f->x1, spot[i].x);
		f->y1 = fmaxf(f->y1, spot[i].y);
	}
}

static rl_cam_t cam;
static void forgotten(void), stop_ahead(void);
bool sea3d_start(rl_t *r, const uint8_t *b, size_t n)
{
	const s3_head_t *h = (const void *)b;
	if (n < sizeof(*h) + sizeof(s3_more_t) || memcmp(h->magic, "TR3D", 4) || h->version != 2)
		return false;
	const s3_more_t *more = (const void *)(b + sizeof(*h));
	const uint8_t *p = b + sizeof(*h) + sizeof(*more);
	corner = (const void *)p;
	p += h->corners * sizeof(*corner);
	name = (const void *)p;
	p += h->names * sizeof(*name);
	line = (const void *)p;
	p += h->lines * sizeof(*line);
	point = (const void *)p;
	p += h->points * 12;
	tide = (const void *)p;
	p += h->tides * sizeof(*tide);
	spot = (const void *)p;
	p += h->spots * sizeof(*spot);
	site = (const void *)p;
	p += more->places * sizeof(*site);
	survey = (const void *)p;
	p += more->surveys * sizeof(*survey);
	if (p > b + n)
		return false;
	nsite = (int)more->places;
	nsurvey = (int)more->surveys;
	memcpy(bound, more->ring, sizeof(bound));
	farthest = more->far;
	ncorner = (int)h->corners;
	nname = h->names;
	nline = h->lines;
	ntide = h->tides;
	nspot = (int)h->spots;
	R = r;
	if (nsite)
		cam = (rl_cam_t){ site[0].x, site[0].y, -60 * TALL, site[0].dist, site[0].yaw, site[0].tilt, 0, 0 };
	if (!cut_lines())
		return false;
	gather();
	for (int i = 0; i < 2; i++) {
		half[i] = malloc(MOST / 4 * 2);
		half_z[i] = calloc(MOST / 4, 2);
	}
	canvas = malloc(MOST * 2);
	canvas_z = calloc(MOST, 2);
	base = calloc((size_t)nname + 1, sizeof(*base));
	base_sure = calloc((size_t)nname + 1, 1);
	lay();
	V = (rl_view_t){ .way = -1, .stretch = TALL };		// nothing yet
	return half[0] && half[1] && half_z[0] && half_z[1] && canvas && canvas_z && base && base_sure;
}

void sea3d_end(void)
{
	if (R)
		stop_ahead();
	void **const took[] = { (void **)&pieces, (void **)&joins, (void **)&bunches, (void **)&flocks, (void **)&half[0], (void **)&half[1], (void **)&half_z[0],
				(void **)&half_z[1], (void **)&canvas, (void **)&canvas_z, (void **)&base, (void **)&base_sure };
	for (size_t i = 0; i < sizeof(took) / sizeof(*took); i++) {
		free(*took[i]);
		*took[i] = NULL;
	}
	R = NULL;
	drawn_ok = false;
	npiece = nname = nspot = nline = ntide = nsite = nsurvey = ncorner = 0;
	forgotten();
}

// ---- The camera ---------------------------------------------------------------------------------------------------
static rl_cam_t cam = { 150, -350, -120, 13200, 0.42f, 0.80f, 0, 0 };
static struct { float eye[3], right[3], up[3], fwd[3], cx, cy; } A;		// cx, cy: where on the map what it looks at is

static void aim(void)
{
	const float sy = sinf(cam.yaw), cy = cosf(cam.yaw), st = sinf(cam.tilt), ct = cosf(cam.tilt);
	const float f[3] = { sy * st, cy * st, -ct }, r[3] = { cy, -sy, 0 }, u[3] = { sy * ct, cy * ct, st }, at[3] = { cam.x, cam.y, cam.z };
	for (int i = 0; i < 3; i++) {
		A.fwd[i] = f[i];
		A.right[i] = r[i];
		A.up[i] = u[i];
		A.eye[i] = at[i] - f[i] * cam.dist;
	}
	A.cx = (float)M.w * 0.5f * (1 + cam.side);
	A.cy = (float)M.h * 0.5f * (1 - cam.lift);
}
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float turn_to(float a) { return atan2f(sinf(a), cosf(a)); }

// Where a point of the screen meets a level: never behind you, and no farther off than a few times the distance of the view.
// Towards the horizon each step of a finger would be a longer and longer stride over the ground: from where that is two and
// a half times what it is in the middle of the view it gets no longer, so a map held by its far edge, or by the sky, goes at
// much the same pace as one held in the middle
static void level(float x, float y, float z, float p[2])
{
	float d[3], n = 0;
	aim();
	for (int i = 0; i < 3; i++) {
		d[i] = A.fwd[i] + A.right[i] * (x - A.cx) / FOCAL + A.up[i] * (A.cy - y) / FOCAL;
		n += d[i] * d[i];
	}
	n = sqrtf(n);
	const float near = cam.dist, least = 0.12f * near, high = fmaxf(A.eye[2] - z, least), mid = fmaxf(A.eye[2] - cam.z, least), far = 3 * near;
	const float most = fminf(2.4f, 1.2f * sqrtf(high / mid)) * near, turn = high * (1 / most - 1 / far), down = -d[2] / n;
	const float t = down > turn ? 1 / (down / high + 1 / far) : most + (turn - down) * most * most / high;
	// so far ahead; and to one side by no more than two and a half times the middle's stride either
	const float c = A.right[0], s = A.right[1], ahead = (d[1] * c - d[0] * s) / n * t, aside = (d[0] * c + d[1] * s) / n * fminf(t, 1.8f * near);
	p[0] = A.eye[0] - ahead * s + aside * c;
	p[1] = A.eye[1] + ahead * c + aside * s;
}
static bool hit(float x, float y, float p[3])	// the ground under it, as last drawn; its height stretched like the camera's
{
	if (V.way != way || !rl_hit(&V, x, y, p))
		return false;
	p[2] *= TALL;
	return true;
}
typedef struct { float x, y, z; } spot_t;
static spot_t anchor(float x, float y)		// the ground under a finger, to be kept under it
{
	float h[3], p[2];
	bool on = hit(x, y, h);
	aim();
	const float z = fminf(on ? h[2] : cam.z, A.eye[2] - 0.12f * cam.dist);
	level(x, y, z, p);
	return (spot_t){ p[0], p[1], z };
}
static void keep(void)				// the middle stays over the map: there is nothing beyond it
{
	const float dx = cam.x - bound[0], dy = cam.y - bound[1], r = sqrtf(dx * dx + dy * dy);
	if (bound[2] < 0) {			// (a square, that far each way)
		cam.x = bound[0] + clampf(dx, bound[2], -bound[2]);
		cam.y = bound[1] + clampf(dy, bound[2], -bound[2]);
	} else if (r > bound[2]) {
		cam.x = bound[0] + dx / r * bound[2];
		cam.y = bound[1] + dy / r * bound[2];
	}
}
static void place(const spot_t *a, float x, float y)	// that place comes under this point of the screen
{
	float p[2];
	level(x, y, a->z, p);
	cam.x += a->x - p[0];
	cam.y += a->y - p[1];
	keep();
}
static bool clear_of_it(void)			// whether the eye is clear of the ground under it
{
	float h;
	aim();
	return !rl_height(R, A.eye[0], A.eye[1], &h) || A.eye[2] > h * TALL + fmaxf(4, cam.dist * 0.03f);
}
static void limit(void)
{
	cam.dist = clampf(cam.dist, NEAREST, farthest);
	cam.tilt = clampf(cam.tilt, 0, 1.48f - 0.34f * clampf((cam.dist - 900) / 8000, 0, 1));	// from far off never so flat that only its edge shows
	cam.yaw = turn_to(cam.yaw);
	keep();
	float not = -1;
	for (int i = 0; i < 30 && !clear_of_it(); i++) {	// never inside the ground
		not = cam.tilt;
		if (cam.tilt > 0.1f)
			cam.tilt -= 0.05f;
		else
			cam.dist *= 1.1f;
	}
	if (not > cam.tilt) {			// lifted over it, and by no more than it takes: a step at a time would show
		float ok = cam.tilt;
		for (int i = 0; i < 6; i++) {
			cam.tilt = (ok + not) / 2;
			if (clear_of_it())
				ok = cam.tilt;
			else
				not = cam.tilt;
		}
		cam.tilt = ok;
		aim();
	}
}
static void grip(void)				// turn about the ground in the middle from here on: nothing moves
{
	float h[3], d = 0;
	aim();
	if (!hit(A.cx, A.cy, h))
		return;
	for (int i = 0; i < 3; i++)
		d += (h[i] - A.eye[i]) * (h[i] - A.eye[i]);
	d = sqrtf(d);
	if (d < 10 || d > 40000)
		return;
	cam.x = h[0];
	cam.y = h[1];
	cam.z = h[2];
	cam.dist = d;
}

// ---- What goes by itself --------------------------------------------------------------------------------------------
enum { RUN_NOT, RUN_FLY, RUN_ZOOM, RUN_GLIDE };
static struct { int how; uint32_t t0, ms; rl_cam_t a, b; float turn, by, x, y, vx, vy, far, from, way; spot_t at; } run;	// far: how far over the ground (0: straight there)
static uint32_t still_ms, last_ms;
static void touched(void) { still_ms = hw_ms(); ui_dirty_page(); }	// (it moves; the bars round it don't)

static void fly(const rl_cam_t *to, uint32_t ms)
{
	run.how = RUN_FLY;
	run.t0 = hw_ms();
	run.ms = ms;
	run.a = cam;
	run.b = *to;
	run.turn = turn_to(to->yaw - cam.yaw);
	run.far = 0;
	touched();
}
// To a view of somewhere else on the map: up and away from here, over, and down on it, so that nothing rushes by however
// close the view is at either end (van Wijk and Nuij's path). As fly, where it isn't far
static void travel(const rl_cam_t *to)
{
	const float dx = to->x - cam.x, dy = to->y - cam.y, d = sqrtf(dx * dx + dy * dy), w = cam.dist, W = to->dist;
	fly(to, 900);
	if (d < 0.7f * fminf(w, W))
		return;
	run.far = d;
	run.from = -asinhf((W * W - w * w + 4 * d * d) / (4 * w * d));
	run.way = -asinhf((W * W - w * w - 4 * d * d) / (4 * W * d)) - run.from;
	run.ms = (uint32_t)clampf(297 * run.way, 900, 2600);
}
static void zoom(float by, float x, float y)
{
	grip();
	run.how = RUN_ZOOM;
	run.t0 = hw_ms();
	run.ms = 260;
	run.a = cam;
	run.by = by;
	run.x = x;
	run.y = y;
	run.at = anchor(x, y);
	touched();
}
// The wrecks that have names on the map, to go to: what is said of each, and from where it is looked at. One that isn't here
// yet goes by what its name on the map says
typedef struct { const char *name, *says; float dist, yaw, tilt; } wreck_t;
static const wreck_t wreck[] = { { "Taioma wreck", "Off Motiti Island", 260, 0.6f, 0.95f }, { "Rena wreck", "Astrolabe Reef", 1300, 0.4f, 0.95f },
				 { "HMS Buffalo wreck", "Whitianga, 1840", 2800, 3.9f, 0.95f }, { "Manaia wreck", "Slipper Island, 1926", 1200, 0.4f, 0.95f } };
static const wreck_t *wreck_of(const s3_name_t *n)
{
	for (size_t i = 0; i < sizeof(wreck) / sizeof(*wreck); i++)
		if (!strcmp(n->name, wreck[i].name))
			return &wreck[i];
	return NULL;
}
static int wrecks(int *at, int most)		// which of the names they are, by the alphabet
{
	int n = 0;
	for (int i = 0; i < nname && n < most; i++) {
		const size_t l = strnlen(name[i].name, sizeof(name[i].name));
		if (l < 7 || l >= sizeof(name[i].name) || strcmp(name[i].name + l - 6, " wreck"))
			continue;
		int k = n++;
		for (; k > 0 && strcmp(name[at[k - 1]].name, name[i].name) > 0; k--)
			at[k] = at[k - 1];
		at[k] = i;
	}
	return n;
}
static void whole(void)
{
	// (all of the place that was gone to last: Mayor Island, with a map that names no places)
	const s3_place_t *q = nsite ? &site[at_site] : NULL;
	rl_cam_t c = { q ? q->x : 150, q ? q->y : -350, -60 * TALL, q ? q->dist : 13200, q ? q->yaw : 0.42f, q ? q->tilt : 0.80f, 0, 0 };
	if (at_wreck >= 0 && at_wreck < nname) {	// (or the wreck that was)
		const s3_name_t *n = &name[at_wreck];
		const wreck_t *k = wreck_of(n);
		float h;
		if (!rl_height(R, n->x, n->y, &h))
			h = -10;
		c = (rl_cam_t){ n->x, n->y, clampf(h, -60, 0) * TALL, k ? k->dist : 1200, k ? k->yaw : 0.4f, k ? k->tilt : 0.95f, 0, 0 };
	}
	travel(&c);
}

// ---- The tide, and where you are ------------------------------------------------------------------------------------
typedef struct { float h; bool known, rising; } water_t;
static water_t water(float x, float y)		// over chart datum, there: a cosine from one high or low to the next
{
	static int was;				// where in the list it was the last time: it is there again, or one on
	water_t of = { MEAN, true, false };
	if (s3_radio.sea && s3_radio.sea(x, y, &of.h, &of.rising))
		return of;
	const uint32_t t = s3_radio.now ? s3_radio.now() : 0;
	for (int n = 1; n < ntide && t; n++) {
		const int i = 1 + (was + n - 1) % (ntide - 1);
		const uint32_t a = tide[i - 1].minute * 60u, b = tide[i].minute * 60u;
		if (t < a || t >= b)
			continue;
		was = i - 1;
		const float ha = (float)tide[i - 1].cm / 100, hb = (float)tide[i].cm / 100;
		return (water_t){ ha + (hb - ha) * (1 - cosf(PI * (float)(t - a) / (float)(b - a))) / 2, true, tide[i].high };
	}
	return (water_t){ MEAN, false, false };
}

static struct {
	bool on, moving, ashore, floor;
	float x, y, z, h, course, knots;	// as you are drawn: on from the last fix (reckon)
	int kind;
	water_t w;
	float fx, fy, vx, vy, ox, oy;		// the last fix, how fast you go (metres a second), and how far off from it you were drawn when it came
	uint32_t ms;				// ... which was then
} me;
static bool follow, turn_too, mine;		// it stays on you; the map turns as you do; how close and how tilted is as a finger left it
static bool seek = true;			// there is no fix, and the map goes to you when there is one: until it is moved somewhere else
static float soft;

// Latitude and longitude to the survey's own grid, UTM zone 60 south (Krueger's series)
static void to_grid(double lat, double lon, float *x, float *y)
{
	const double a = 6378137, f = 1 / 298.257223563, n = f / (2 - f), n2 = n * n, n3 = n2 * n, e = sqrt(f * (2 - f)), rad = 0.017453292519943295;
	const double k = 0.9996 * a / (1 + n) * (1 + n2 / 4 + n2 * n2 / 64);
	const double al[3] = { n / 2 - 2 * n2 / 3 + 5 * n3 / 16, 13 * n2 / 48 - 3 * n3 / 5, 61 * n3 / 240 };
	const double s = sin(lat * rad), l = (lon - 177) * rad, t = sinh(atanh(s) - e * atanh(e * s)), xi = atan2(t, cos(l)), et = asinh(sin(l) / hypot(t, cos(l)));
	double X = et, Y = xi;
	for (int j = 0; j < 3; j++) {
		X += al[j] * cos(2 * (j + 1) * xi) * sinh(2 * (j + 1) * et);
		Y += al[j] * sin(2 * (j + 1) * xi) * cosh(2 * (j + 1) * et);
	}
	*x = (float)(500000 + k * X - 433900);
	*y = (float)(10000000 + k * Y - 5873000);
}

void sea3d_spot(double lat, double lon, float *x, float *y) { to_grid(lat, lon, x, y); }
void sea3d_from(float x, float y, double *lat, double *lon)	// (the same sums the other way round, by trying: each try is a thousand times nearer)
{
	double la = -37.3 + (double)y / 111000, lo = 176.255 + (double)x / 88600;
	for (int i = 0; i < 5; i++) {
		float a, b;
		to_grid(la, lo, &a, &b);
		la += (double)(y - b) / 110970;
		lo += (double)(x - a) / (111300 * cos(la * 0.017453292519943295));
	}
	*lat = la;
	*lon = lo;
}
bool sea3d_within(const float ring[3], float x, float y)
{
	const float dx = x - ring[0], dy = y - ring[1];
	return ring[2] < 0 ? fabsf(dx) <= -ring[2] && fabsf(dy) <= -ring[2] : dx * dx + dy * dy <= ring[2] * ring[2];
}
bool sea3d_covers(float x, float y) { return sea3d_within(bound, x, y); }
bool sea3d_ring(const void *scene, size_t n, float ring[3])
{
	const s3_head_t *h = scene;
	const s3_more_t *more = (const void *)((const uint8_t *)scene + sizeof(*h));
	if (n < S3_FIRST || memcmp(h->magic, "TR3D", 4) || h->version != 2)
		return false;
	memcpy(ring, more->ring, sizeof(more->ring));
	return true;
}

// At sea you are on the water as it is now, chart datum and the tide; ashore on the ground as the laser measured it. The GPS's own
// height isn't used: it is often out by more than a bay is deep
static void settle(void)
{
	me.w = water(me.x, me.y);
	me.floor = s3_radio.ground && s3_radio.ground(me.x, me.y, &me.h, &me.kind);
	me.ashore = me.floor && me.h > me.w.h;
	me.z = me.ashore ? me.h : me.w.h;
}
// Between two fixes you go on along your course as fast as you went, for a fix or two that don't come; and what a new one is off
// from that is made up over the second after it, not at once: the GPS says once a second where you are, and a map that went after
// that alone would start and stop with it
static void reckon(void)
{
	const float t = (float)(hw_ms() - me.ms) / 1000, on = t < 2.5f ? t : 2.5f, off = t < 1 ? 1 - t : 0;
	me.x = me.fx + me.vx * on + me.ox * off;
	me.y = me.fy + me.vy * on + me.oy * off;
}
static struct { bool on, known; float x, y, h; int kind; const s3_name_t *n; char name[32]; } pick;	// known: somebody has measured there
static bool card;				// the card about you is up
void sea3d_me(bool on, double lat, double lon, float course, float knots, bool moving)
{
	if (on != me.on) {
		card = on;
		if (!on) {
			seek = follow;
			follow = false;
		}
	}
	if (on && !me.on && seek) {
		pick.on = false;
		follow = turn_too = true;
		mine = false;
		soft = 0;
	}
	const bool first = !me.on;
	me.on = on;
	me.moving = moving;
	if (on) {
		const float v = moving ? knots * 0.514444f : 0;
		float x, y;
		to_grid(lat, lon, &x, &y);
		if (first || moving || hypotf(x - me.fx, y - me.fy) > 4) {	// (at rest a GPS still wanders by a few metres, and the map needn't)
			me.fx = x;
			me.fy = y;
		}
		me.vx = v * sinf(course);
		me.vy = v * cosf(course);
		me.ox = me.x - me.fx;
		me.oy = me.y - me.fy;
		if (first || me.ox * me.ox + me.oy * me.oy > 60 * 60)
			me.ox = me.oy = 0;		// (it isn't where you were at all)
		me.ms = hw_ms();
		if (first || moving)			// (nor is there a course to go by)
			me.course = course;
		me.knots = knots;
		reckon();
		settle();
	}
	ui_dirty();
}
static bool in_reserve(float x, float y)
{
	bool in = false;
	for (int i = 0, j = ncorner - 1; i < ncorner; j = i++)
		if ((corner[i].y > y) != (corner[j].y > y) && x < (corner[j].x - corner[i].x) * (y - corner[i].y) / (corner[j].y - corner[i].y) + corner[i].x)
			in = !in;
	return in;
}

// ---- Fingers ----------------------------------------------------------------------------------------------------------
enum { F_NONE, F_TAP, F_MOVE, F_SLIDE, F_PAIR, F_TILT, F_TURN, F_DONE };
static int mode;
static struct { bool on; float x, y, sx, sy; } fg[2];
static struct { float x, y, dist, d, r, tilt, yaw; bool free; spot_t at; } st;	// as it was when the fingers went down
static uint32_t down_ms, tap_ms, two_ms;
static float tap_x, tap_y;
static bool two_moved, second;
static struct { float x, y; uint32_t ms; } trail[6];
static int ntrail;

bool sea3d_moving(void)
{
	return mode == F_MOVE || mode == F_SLIDE || mode == F_TILT || mode == F_TURN || run.how || hw_ms() - still_ms < 90u;
}

static void start_move(float x, float y)
{
	st.x = x;
	st.y = y;
	st.at = anchor(x, y);
	st.dist = cam.dist;
	ntrail = 0;
}
static void start_pair(uint32_t ms)
{
	const float dx = fg[1].x - fg[0].x, dy = fg[1].y - fg[0].y;
	for (int i = 0; i < 2; i++) {
		fg[i].sx = fg[i].x;
		fg[i].sy = fg[i].y;
	}
	grip();
	mode = F_PAIR;
	st.d = fmaxf(28, sqrtf(dx * dx + dy * dy));
	st.r = atan2f(dy, dx);
	st.x = (fg[0].x + fg[1].x) / 2;
	st.y = (fg[0].y + fg[1].y) / 2;
	st.at = anchor(st.x, st.y);
	st.dist = cam.dist;
	st.yaw = cam.yaw;
	st.tilt = cam.tilt;
	st.free = false;
	two_ms = ms;
	two_moved = false;
}

static void tapped(float x, float y);
static void pair_move(void)
{
	const float ax = fg[0].x - fg[0].sx, ay = fg[0].y - fg[0].sy, bx = fg[1].x - fg[1].sx, by = fg[1].y - fg[1].sy;
	const float dx = fg[1].x - fg[0].x, dy = fg[1].y - fg[0].y, d = fmaxf(28, sqrtf(dx * dx + dy * dy)), r = atan2f(dy, dx);
	if (mode == F_PAIR) {
		const float la = sqrtf(ax * ax + ay * ay), lb = sqrtf(bx * bx + by * by), most = fmaxf(la, lb), least = fminf(la, lb);
		if (most < 10)
			return;
		two_moved = true;
		if (ay * by > 0 && least > 4 && fabsf(ay) > 1.3f * fabsf(ax) && fabsf(by) > 1.3f * fabsf(bx) && fabsf(d - st.d) < 0.6f * most) {
			mode = F_TILT;
		} else if (least > 4 || most > 20) {
			mode = F_TURN;
			st.d = d;
			st.r = r;
			st.x = (fg[0].x + fg[1].x) / 2;
			st.y = (fg[0].y + fg[1].y) / 2;
			st.at = anchor(st.x, st.y);
		} else {
			return;
		}
	}
	if (follow)
		mine = true;
	if (mode == F_TILT) {
		cam.tilt = st.tilt - (ay + by) / 2 * 0.0045f;
		limit();
		touched();
		return;
	}
	float turn = turn_to(r - st.r);
	if (!st.free && fabsf(turn) < 0.10f) {		// a small twist while pinching isn't meant
		turn = 0;
	} else if (!st.free) {
		st.free = true;
		st.r = r;
		turn = 0;
		turn_too = false;
	}
	cam.dist = clampf(st.dist * st.d / d, NEAREST, farthest);
	cam.yaw = st.yaw - turn;
	limit();
	if (!follow)
		place(&st.at, (fg[0].x + fg[1].x) / 2, (fg[0].y + fg[1].y) / 2);
	touched();
}

static bool facing(void);
static bool map_touch(scr_t *s, int f, int ev, int ix, int iy, uint32_t ms)
{
	(void)s;
	if (facing() && ev != TOUCH_DOWN)		// it has been turned under that finger
		return true;
	const float x = (float)(ix - M.x), y = (float)(iy - M.y);
	if (ev == TOUCH_DOWN) {
		if (ix < M.x || ix >= M.x + M.w || iy < M.y || iy >= M.y + M.h)
			return false;
		fg[f].on = true;
		fg[f].x = x;
		fg[f].y = y;
		run.how = RUN_NOT;
		if (fg[0].on && fg[1].on) {
			start_pair(ms);
		} else {
			second = ms - tap_ms < 320u && fabsf(x - tap_x) < 50 && fabsf(y - tap_y) < 50;
			mode = F_TAP;
			down_ms = ms;
			grip();
			start_move(x, y);
		}
		touched();
		return true;
	}
	fg[f].x = x;
	fg[f].y = y;
	if (ev == TOUCH_MOVE) {
		if (fg[0].on && fg[1].on) {
			if (mode >= F_PAIR && mode <= F_TURN)
				pair_move();
			return true;
		}
		if (mode == F_TAP && (fabsf(x - st.x) > SLOP || fabsf(y - st.y) > SLOP)) {
			mode = second ? F_SLIDE : F_MOVE;
			if (mode == F_MOVE) {
				start_move(x, y);
				follow = seek = false;
			}
		}
		if (mode == F_MOVE) {
			place(&st.at, x, y);
			memmove(trail + 1, trail, sizeof(trail) - sizeof(trail[0]));
			trail[0].x = x;
			trail[0].y = y;
			trail[0].ms = ms;
			ntrail = ntrail < 6 ? ntrail + 1 : 6;
			limit();
			touched();
		} else if (mode == F_SLIDE) {		// tapped, then down again and up or down: nearer or farther with one finger
			cam.dist = st.dist * expf((st.y - y) * 0.0065f);
			limit();
			place(&st.at, st.x, st.y);
			touched();
		}
		return true;
	}
	fg[f].on = false;
	if (mode >= F_PAIR && mode <= F_TURN) {
		const int o = !f;
		if (fg[o].on && !two_moved && ms - two_ms < 280u) {	// a tap with two fingers: out
			mode = F_DONE;
			zoom(2.1f, fg[o].x, fg[o].y);
		} else if (fg[o].on) {			// the one that is left carries on moving it
			grip();
			mode = F_MOVE;
			start_move(fg[o].x, fg[o].y);
		} else {
			mode = F_NONE;
		}
		touched();
		return true;
	}
	if (mode == F_MOVE) {
		int i = ntrail - 1;
		while (i > 0 && ms - trail[i].ms > 100)
			i--;
		if (i > 0 && trail[0].ms > trail[i].ms && ms - trail[0].ms < 60) {
			const float dt = (float)(trail[0].ms - trail[i].ms);
			run.vx = (trail[0].x - trail[i].x) / dt;
			run.vy = (trail[0].y - trail[i].y) / dt;
			const float v = sqrtf(run.vx * run.vx + run.vy * run.vy), k = v > 4 ? 4 / v : 1;
			run.vx *= k;
			run.vy *= k;
			if (v > 0.17f) {		// let go of while moving: it glides on
				run.how = RUN_GLIDE;
				run.x = x;
				run.y = y;
				run.at = st.at;
			}
		}
	} else if (mode == F_TAP) {
		if (second) {
			tap_ms = 0;
			pick.on = false;
			follow = seek = false;
			zoom(1 / 2.3f, x, y);
		} else {
			tap_ms = ms;
			tap_x = x;
			tap_y = y;
			tapped(x, y);
		}
	}
	mode = F_NONE;
	touched();
	return true;
}

void sea3d_wheel(float by, int x, int y)
{
	static uint32_t was;
	static spot_t at;
	static int wx, wy;
	const uint32_t now = hw_ms();
	facing();
	run.how = RUN_NOT;
	x -= M.x;
	y -= M.y;
	if (now - was > 400u || abs(x - wx) + abs(y - wy) > 12) {
		grip();
		at = anchor((float)x, (float)y);
		wx = x;
		wy = y;
	}
	was = now;
	if (follow)
		mine = true;
	cam.dist *= by;
	limit();
	if (!follow)
		place(&at, (float)wx, (float)wy);
	touched();
}
void sea3d_orbit(int begin, float dx, float dy)
{
	if (begin) {
		run.how = RUN_NOT;
		grip();
	}
	if (follow)
		mine = true;
	turn_too = false;
	cam.yaw += dx * 0.0045f;
	cam.tilt -= dy * 0.0045f;
	limit();
	touched();
}
void sea3d_hue(int k)				// its colours: 0 dark, 1 bright, 2 high contrast
{
	hue = k < 0 || k > 2 ? 0 : k;
	rl_colours(R, hues[hue].ground);
	drawn_ok = false;
	ui_dirty();
}
void sea3d_cam(const rl_cam_t *c)
{
	const float lift = cam.lift, side = cam.side;
	run.how = RUN_NOT;
	cam = *c;
	cam.lift = lift;
	cam.side = side;
	limit();
	drawn_ok = false;
	touched();
}
const rl_cam_t *sea3d_where(void) { return &cam; }

// ---- Names and numbers ----------------------------------------------------------------------------------------------
typedef struct { float a, b, c, d; } area_t;
#define TAKEN 280
static EXT_BSS area_t taken[TAKEN];
static int ntaken;
static bool room(float a, float b, float c, float d)
{
	for (int i = 0; i < ntaken; i++)
		if (a < taken[i].c && c > taken[i].a && b < taken[i].d && d > taken[i].b)
			return false;
	if (ntaken < TAKEN)
		taken[ntaken++] = (area_t){ a, b, c, d };
	return true;
}
static void keep_off(int a, int b, int c, int d)
{
	if (ntaken < TAKEN)
		taken[ntaken++] = (area_t){ (float)a, (float)b, (float)c, (float)d };
}
void sea3d_keep(int x0, int y0, int x1, int y1) { keep_off(x0 - M.x, y0 - M.y, x1 - M.x, y1 - M.y); }
// Text on the picture, black round its letters. The smallest letters have no long vowels, and the others lack some: those are a
// plain vowel with a line drawn over it. draw false: only how wide it is
static int said(const font_t *f, int x, int y, const char *s, uint16_t c, bool draw)
{
	const int x0 = x;
	while (*s) {
		char part[40];
		int n = 0;
		while (s[n] && n < 39 && ((uint8_t)s[n] < 0x80 || (uint8_t)s[n] > 0x89 || f->g[(uint8_t)s[n]].adv))
			n++;
		if (n) {
			memcpy(part, s, (size_t)n);
			part[n] = 0;
			if (draw) {
				d_glow(f, x, y, part, EDGE);
				d_text(f, x, y, part, c);
			}
			x += d_textw(f, part);
			s += n;
			continue;
		}
		part[0] = "aeiouAEIOU"[(uint8_t)*s++ - 0x80];
		part[1] = 0;
		const tglyph_t *g = &f->g[(uint8_t)part[0]];
		if (draw) {
			const int top = y + g->y - 5;
			d_glow(f, x, y, part, EDGE);
			d_fill(x + g->x - 1, top - 2, g->w + 2, 7, EDGE);
			d_text(f, x, y, part, c);
			d_fill(x + g->x + 1, top, g->w - 2, 3, c);
		}
		x += g->adv;
	}
	return x - x0;
}
static int wide_of(const font_t *f, const char *s) { return said(f, 0, 0, s, 0, false); }
static void lit(const font_t *f, int x, int y, const char *s, uint16_t c) { said(f, x, y, s, c, true); }
// The ground a name stands on, and looked for again with each picture at rest until it is from the finest square there is of it. (It was held to be sure as soon as no
// square was missing, whichever view that was of: a rock or a reef first come by from far off kept a coarse square's height, and its name was under the ground close in)
static float base_of(int i, bool moving)
{
	float v;
	bool best;
	if (base_sure[i] < (moving ? 1 : 2) && rl_height_of(R, name[i].x, name[i].y, &v, &best)) {
		base[i] = v;
		base_sure[i] = best ? 2 : 1;
	}
	if (name[i].kind == 'p')
		return -name[i].depth;
	return base[i];
}
static bool on_screen(float x, float y, float z, float *sx, float *sy, float *w) { return rl_project(&V, x, y, z, sx, sy, w); }	// on the map
static bool seen(float sx, float sy, float w) { return rl_seen(&V, sx, sy, w); }

static struct { float x, y; const s3_name_t *n; } shown[48];
static int nshown;
bool sea3d_shows(const char *what)
{
	for (int i = 0; i < nshown; i++)
		if (!strcmp(shown[i].n->name, what))
			return true;
	return false;
}
// Not all the numbers there are, or the ground isn't to be seen for them: a sounding of more than 50 m, and a pinnacle or a reef whose top is
// deeper than 60, only from right in, a metre or so to a dot (some 650 m across the glass held upright)
#define DEPTHS		510			// decimetres: 50.9 m is still written "50"
#define TOPS		61.0f			// ... and 60.9 m "60 m"
#define RIGHT_IN	1.2f
static void names(int bottom, bool moving)
{
	const bool all = cam.dist / FOCAL < RIGHT_IN;
	static const float near[4] = { 40000, 9000, 6500, 2600 };
	static struct { float x, y, w; int i; } c[128];
	const float far = V.end * 1.1f;			// (a name goes with the ground under it, where that is fading; none farther off than this can be in view before then)
	int n = 0;
	nshown = 0;
	for (int i = 0; i < nname && n < 128; i++) {
		const s3_name_t *q = &name[i];
		float x, y, w;
		if (fabsf(q->x - A.eye[0]) > far || fabsf(q->y - A.eye[1]) > far)
			continue;
		if (q->kind == 'x' ? !(show & SHOW_RESERVE) : !(show & SHOW_NAMES))
			continue;
		// (far off: not worth finding on the screen; and a town's name is for the view from far off, not for the horizon of a close one)
		if (q->spare ? cam.dist < 6000 : fabsf(q->x - A.eye[0]) > 60000)
			continue;
		// (nor is one farther along the ground than anything as near as that can be from the eye and still in view)
		if (!q->spare && fmaxf(fabsf(q->x - A.eye[0]), fabsf(q->y - A.eye[1])) > 1.5f * near[q->rank & 3])
			continue;
		if (!all && (q->kind == 'p' ? q->depth >= TOPS : (q->kind == 'r' || q->kind == 's') && base_of(i, moving) <= -TOPS))
			continue;
		if (!on_screen(q->x, q->y, base_of(i, moving), &x, &y, &w) || w > (q->spare ? 1e9f : near[q->rank & 3]) || rl_fades(&V, w) > 0.4f || x < 2 || y < 0 || x > (float)M.w - 3 || y > (float)bottom + 50)
			continue;
		const bool main = q->kind == 'i' && !q->rank;
		if ((main && w < 3800) || (moving && q->rank > 1))
			continue;
		int j = n++;				// the island, then the most important, those with a published name, the tallest, the nearest
		for (; j > 0; j--) {
			const s3_name_t *p = &name[c[j - 1].i];
			const float d = main ? 1 : p->kind == 'i' && !p->rank ? -1 : p->rank != q->rank ? (float)(p->rank - q->rank) : p->known != q->known ? (float)(q->known - p->known) :
				p->stands != q->stands ? q->stands - p->stands : c[j - 1].w - w;
			if (d <= 0)
				break;
			c[j] = c[j - 1];
		}
		c[j].x = x;
		c[j].y = y;
		c[j].w = w;
		c[j].i = i;
	}
	for (int m = 0; m < n && nshown < (moving ? 9 : 48); m++) {
		const s3_name_t *q = &name[c[m].i];
		const float x = c[m].x, y = c[m].y, up = q->kind == 'w' || q->kind == 'x' ? 0 : q->kind == 'i' && !q->rank ? 46 : 24;
		if (!(q->kind == 'i' && !q->rank) && !seen(x, y - 3, c[m].w))
			continue;
		if (q->kind == '+') {
			const int rx = M.x + (int)x, ry = M.y + (int)y;
			d_round(rx - 9, ry - 4, 18, 8, 3, EDGE);
			d_round(rx - 4, ry - 9, 8, 18, 3, EDGE);
			d_fill(rx - 7, ry - 1, 14, 3, WHITE);
			d_fill(rx - 1, ry - 7, 3, 14, WHITE);
			continue;
		}
		const font_t *f = q->kind == 'i' && !q->rank ? &f34b : q->rank <= 1 ? &f28 : &f24, *g = &f24;
		char two[32];
		if (q->kind == 'p')
			snprintf(two, sizeof(two), q->depth < 31 ? "%.1f m" : "%.0f m", q->depth < 31 ? (double)q->depth : (double)floorf(q->depth));
		else
			snprintf(two, sizeof(two), "%s", q->second);
		const int mark = q->kind == 'p' ? 24 : 0, wn = wide_of(f, q->name) + mark, ws = two[0] ? wide_of(g, two) : 0, wide = wn > ws ? wn : ws, tall = f->line + (two[0] ? g->line - 4 : 0);
		const float side[3] = { 0, -(float)wide * 0.55f - 8, (float)wide * 0.55f + 8 }, most = (float)(M.w - 6) - (float)wide / 2, least = 6 + (float)wide / 2;
		float mx = -1;
		for (int k = 0; k < (up > 0 ? 3 : 1) && mx < 0; k++) {	// straight over it, or to one side if something is in the way; all of it on the screen
			const float m0 = clampf(x + side[k], least, most), l = m0 - (float)wide / 2;
			if (fabsf(m0 - x - side[k]) < (up > 0 ? (float)wide * 0.5f : 40) && y - up - (float)tall > 2 && y - up < (float)bottom &&
			    room(l - 5, y - up - (float)tall, l + (float)wide + 5, y - up + 3))
				mx = m0;
		}
		if (mx < 0)
			continue;
		const uint16_t col = q->kind == 'w' || q->kind == 'l' ? WATER : q->kind == 'x' ? CLOSED : WHITE;
		const int top = M.y + (int)(y - up) - tall, mid = M.x + (int)mx;
		if (up > 0) {
			const float foot = (float)M.x + clampf(x, mx - (float)wide * 0.4f, mx + (float)wide * 0.4f), px = (float)M.x + x, py = (float)M.y + y;
			d_line(foot, (float)(top + tall), px, py, 4.5f, EDGE);
			d_line(foot, (float)(top + tall), px, py, 2, WHITE);
		}
		const int nx = mid - wn / 2;
		if (mark) {
			const float tx = (float)nx + 9, ty = (float)top + (float)f->line * 0.5f;
			d_tri(tx - 11, ty + 10, tx + 11, ty + 10, tx, ty - 11, EDGE);
			d_tri(tx - 8, ty + 8, tx + 8, ty + 8, tx, ty - 7, WHITE);
		}
		lit(f, nx + mark, top, q->name, col);
		if (two[0])
			lit(g, mid - ws / 2, top + f->line - 4, two, col);
		shown[nshown].x = mx;
		shown[nshown].y = y - up * 0.6f - (float)tall * 0.4f;
		shown[nshown++].n = q;
	}
	sea3d_labels = nshown;
	if (moving || !(show & SHOW_SPOTS))
		return;
	int left = 90;
	for (int i = 0; i < nspot && left; i++) {	// in the order of how much room each has: none closer than the first that doesn't fit
		const float size = (float)(1024 >> spot[i].rank), sx = spot[i].x, sy = spot[i].y, d = (float)spot[i].dm * 0.1f;
		float x, y, w;
		if (size * FOCAL / fmaxf(1, cam.dist * 0.35f) < 92)
			break;
		// (a map of two hundred thousand of them: those too far from the eye to be written at their size are passed by before any sums,
		// and a whole flock of them at once where all are. The first of a flock has the most room of it)
		const float reach = size * FOCAL / 92 * 1.3f, ex = sx - A.eye[0], ey = sy - A.eye[1];
		if (flocks && !(i % FLOCK)) {
			const flock_t *const f = &flocks[i / FLOCK];
			if (f->x0 - A.eye[0] > reach || f->x1 - A.eye[0] < -reach || f->y0 - A.eye[1] > reach || f->y1 - A.eye[1] < -reach) {
				i += FLOCK - 1;
				continue;
			}
		}
		if (ex > reach || ex < -reach || ey > reach || ey < -reach || (!all && spot[i].dm >= DEPTHS))
			continue;
		if (!on_screen(sx, sy, -d, &x, &y, &w) || size * FOCAL / w < 92 || rl_fades(&V, w) > 0.4f || x < 8 || x > (float)M.w - 8 || y < 14 || y > (float)bottom - 8)
			continue;
		char a[8], b[4] = "";
		snprintf(a, sizeof(a), "%d", spot[i].dm / 10);
		if (d < 31)
			snprintf(b, sizeof(b), "%d", spot[i].dm % 10);
		const int wa = d_textw(&f24, a), wb = b[0] ? d_textw(&f24, b) : 0;
		if (!room(x - (float)(wa + wb) / 2 - 6, y - 13, x + (float)(wa + wb) / 2 + 6, y + 14) || !seen(x, y - 2, w))
			continue;
		const int ax = M.x + (int)x - (wa + wb) / 2, ay = M.y + (int)y - f24.line / 2;
		lit(&f24, ax, ay, a, SOUND);
		if (b[0])				// tenths of a metre stand lower, as on a chart
			lit(&f24, ax + wa, ay + 7, b, SOUND);
		left--;
	}
	sea3d_labels += 90 - left;
}

// ---- You ----------------------------------------------------------------------------------------------------------------
static void mark(float x0, float y0, float x1, float y1, float w, uint16_t c)	// a line, its ends where they are on the map
{
	d_line((float)M.x + x0, (float)M.y + y0, (float)M.x + x1, (float)M.y + y1, w, c);
}
static void ring(float x, float y, float h, float dots, uint16_t c)	// on the ground, as large as that on the screen
{
	float sx, sy, w, px = 0, py = 0;
	if (!on_screen(x, y, h, &sx, &sy, &w))
		return;
	const float r = dots * w / FOCAL;
	for (int i = 0; i <= 20; i++) {
		const float a = (float)i * PI / 10;
		if (!on_screen(x + r * cosf(a), y + r * sinf(a), h, &sx, &sy, &w))
			return;
		if (i)
			mark(px, py, sx, sy, 2.6f, c);
		px = sx;
		py = sy;
	}
}
static void draw_me(void)
{
	float sx, sy, w;
	if (!on_screen(me.x, me.y, me.z, &sx, &sy, &w) || sx < -60 || sy < -60 || sx > (float)M.w + 60 || sy > (float)M.h + 60)
		return;
	const float px = w / FOCAL, s = fmaxf(4.5f, 25 * px), S = sinf(me.course), C = cosf(me.course), Z = V.stretch;
	if (!me.ashore && me.floor && seen(sx, sy, w)) {	// a line straight down to the sea floor, marked every 10 m
		float fx, fy, fw;
		ring(me.x, me.y, me.h, 20, WHITE);
		if (on_screen(me.x, me.y, me.h, &fx, &fy, &fw)) {
			mark(sx, sy, fx, fy, 3, WHITE);
			for (int d = 10; (float)d < me.z - me.h && d < 400; d += 10)
				if (on_screen(me.x, me.y, me.z - (float)d, &fx, &fy, &fw)) {
					const float half_ = d % 50 ? 7 : 13;
					mark(fx - half_, fy, fx + half_, fy, 2.4f, WHITE);
				}
		}
	}
	// an arrow as large as a boat close to, and never too small to see
	static const float shape[8][3] = { { 0, 1.70f, -0.03f }, { -1.18f, -1.31f, -0.03f }, { 0, -0.64f, -0.03f }, { 1.18f, -1.31f, -0.03f },
					   { 0, 1.25f, 0 }, { -0.82f, -0.9f, 0 }, { 0, -0.48f, 0 }, { 0.82f, -0.9f, 0 } };
	float q[9][2];
	for (int i = 0; i < 9; i++) {
		const float a = i < 8 ? shape[i][0] : 0, b = i < 8 ? shape[i][1] : -0.1f, c = i < 8 ? shape[i][2] : 0.42f;
		if (!on_screen(me.x + (a * C + b * S) * s, me.y + (-a * S + b * C) * s, me.z + (0.06f + c) * s / Z, &q[i][0], &q[i][1], &w))
			return;
		q[i][0] += (float)M.x;
		q[i][1] += (float)M.y;
	}
	static const uint8_t face[6][3] = { { 0, 1, 2 }, { 0, 2, 3 }, { 4, 5, 8 }, { 5, 6, 8 }, { 6, 7, 8 }, { 7, 4, 8 } };
	static const uint16_t tone[6] = { RGB(255, 255, 255), RGB(255, 255, 255), RGB(102, 184, 255), RGB(51, 115, 199), RGB(41, 97, 178), RGB(69, 148, 242) };
	for (int i = 0; i < 6; i++)	// (its white edge is dark on the pale colours for the sun)
		d_tri(q[face[i][0]][0], q[face[i][0]][1], q[face[i][1]][0], q[face[i][1]][1], q[face[i][2]][0], q[face[i][2]][1], i < 2 && hue ? RGB(8, 34, 100) : tone[i]);
}

// ---- What else of the radio's is on it: s3_radio.over -------------------------------------------------------------------
static float sea;				// the water that stands on: as it is now in the middle of the view
static float stands(float x, float y)
{
	float h;
	return R && rl_height(R, x, y, &h) && h > sea ? h : sea;
}
bool sea3d_glass(float x, float y, float *sx, float *sy, bool *behind)
{
	float w;
	const float dx = x - V.eye[0], dy = y - V.eye[1];
	if (dx * dx + dy * dy > V.end * V.end || !on_screen(x, y, stands(x, y), sx, sy, &w) || rl_fades(&V, w) > 0.6f || *sx < -170 || *sy < -60 ||
	    *sx > (float)M.w + 60 || *sy > (float)M.h + 100)
		return false;
	*behind = !seen(*sx, *sy - 2, w);
	*sx += (float)M.x;
	*sy += (float)M.y;
	return true;
}
void sea3d_stalk(float x, float y, uint16_t c)
{
	float h, ax, ay, bx, by, w;
	if (!R || !rl_height(R, x, y, &h) || h >= sea || !on_screen(x, y, sea, &ax, &ay, &w) || !on_screen(x, y, h, &bx, &by, &w) || hypotf(bx - ax, by - ay) < 16)
		return;
	mark(ax, ay, bx, by, 6, RGB(255, 255, 255));
	d_disc((float)M.x + bx, (float)M.y + by, 7, RGB(255, 255, 255));
	mark(ax, ay, bx, by, 3, c);
	d_disc((float)M.x + bx, (float)M.y + by, 4.5f, c);
}
// Its ends are cut off where they come too close to the eye, or farther off than the ground goes, and then where the picture ends; and of
// what is left only the pieces are drawn that no ground is in front of
void sea3d_leg(const float *from, const float *to, bool dashed, uint16_t c)
{
	const float you[2] = { me.x, me.y };
	if (!from && !me.on)
		return;
	float p[2][3], t0 = 0, t1 = 1;
	for (int i = 0; i < 2; i++) {
		const float *q = i ? to : from ? from : you, d[3] = { q[0] - V.eye[0], q[1] - V.eye[1], sea * V.stretch - V.eye[2] };
		p[i][0] = d[0] * V.right[0] + d[1] * V.right[1];
		p[i][1] = d[0] * V.up[0] + d[1] * V.up[1] + d[2] * V.up[2];
		p[i][2] = d[0] * V.fwd[0] + d[1] * V.fwd[1] + d[2] * V.fwd[2];
	}
	const float along = p[1][2] - p[0][2];
	for (int k = 0; k < 2; k++) {			// (k 0: no nearer than this, 1: no farther than that)
		const float at = k ? 0.95f * V.end : fmaxf(4, 0.03f * cam.dist), a = k ? at - p[0][2] : p[0][2] - at, b = k ? at - p[1][2] : p[1][2] - at;
		if (a < 0 && b < 0)
			return;
		if (a < 0)
			t0 = fmaxf(t0, (at - p[0][2]) / along);
		else if (b < 0)
			t1 = fminf(t1, (at - p[0][2]) / along);
	}
	if (t0 >= t1)
		return;
	float g[2][3];					// on the glass, and one over how far off
	for (int i = 0; i < 2; i++) {
		const float t = i ? t1 : t0, w = p[0][2] + along * t;
		g[i][0] = V.cx + V.f * (p[0][0] + (p[1][0] - p[0][0]) * t) / w;
		g[i][1] = V.cy - V.f * (p[0][1] + (p[1][1] - p[0][1]) * t) / w;
		g[i][2] = 1 / w;
	}
	const float dx = g[1][0] - g[0][0], dy = g[1][1] - g[0][1], len = hypotf(dx, dy);
	float s0 = 0, s1 = 1;
	if (len < 2)
		return;
	for (int k = 0; k < 4; k++) {			// (its left, right, top and foot)
		const float d = k < 2 ? dx : dy, at = k < 2 ? g[0][0] : g[0][1], end = k == 0 ? -20 : k == 1 ? (float)M.w + 20 : k == 2 ? -20 : (float)M.h + 20;
		const float over = (k & 1 ? end - at : at - end), by = k & 1 ? -d : d;	// (how far inside its start is, and what it gains on the way)
		if (over < 0 && over + by < 0)
			return;
		if (over < 0)
			s0 = fmaxf(s0, -over / by);
		else if (over + by < 0)
			s1 = fminf(s1, -over / by);
	}
	const float on = dashed ? 18 : 24, step = dashed ? 32 : 24;
	for (int pass = 0; pass < 2; pass++)
		for (float t = floorf(s0 * len / step) * step; t < s1 * len; t += step) {
			const float a = fmaxf(t, s0 * len) / len, b = fminf(t + on, s1 * len) / len, m = (a + b) / 2;
			if (b > a && seen(g[0][0] + dx * m, g[0][1] + dy * m - 1, 1 / (g[0][2] + (g[1][2] - g[0][2]) * m)))
				mark(g[0][0] + dx * a, g[0][1] + dy * a, g[0][0] + dx * b, g[0][1] + dy * b, pass ? 5 : 9, !pass ? EDGE : c ? c : hues[hue].way);
		}
}
void sea3d_depth(float x, float y, char *b, size_t n)
{
	float h;
	int kind;
	*b = 0;
	if (!s3_radio.ground || !s3_radio.ground(x, y, &h, &kind))
		return;
	if (h > HIGH)
		snprintf(b, n, "%.0f m above the sea", (double)(h - MEAN));
	else if (S3_ESTIMATE(kind))
		snprintf(b, n, h > 0 ? "Dries about %.0f m: an estimate" : "About %.0f m deep: an estimate", (double)fabsf(h));
	else
		snprintf(b, n, h > 0 ? "Dries %.1f m at low tide" : kind == S3_SWATH || kind == S3_LANE ? "%.0f m deep on the chart" : "%.1f m deep on the chart", (double)fabsf(h));
}
static void closer(float x, float y, float h)
{
	rl_cam_t to = cam;
	to.x = x;
	to.y = y;
	to.z = h * TALL;
	to.dist = clampf(cam.dist * 0.4f, 60, 900);
	to.tilt = fmaxf(cam.tilt, 1.02f);
	follow = seek = false;
	fly(&to, 1100);
}
void sea3d_near(float x, float y)
{
	float h;
	closer(x, y, R && rl_height(R, x, y, &h) ? h : 0);
}
void sea3d_see(float x0, float y0, float x1, float y1)
{
	const bool up = way == D_UP;			// (the card is at its foot, or sideways at its left: that much of it is left)
	const float across = fmaxf(fabsf(x1 - x0) / (float)(M.w - 180 - (up ? 0 : LCD_W)), fabsf(y1 - y0) / (float)(M.h - (up ? 420 : 130)));	// metres to a dot
	const rl_cam_t to = { (x0 + x1) / 2, (y0 + y1) / 2, -30 * TALL, clampf(across * FOCAL * 1.1f, 400, farthest), 0, 0.5f, cam.lift, cam.side };
	follow = seek = false;
	pick.on = false;
	sea3d_cam(&to);
}
void sea3d_pick(float x, float y, const char *what)
{
	pick.x = x;
	pick.y = y;
	pick.n = NULL;
	pick.h = 0;
	pick.kind = 0;
	pick.known = s3_radio.ground && s3_radio.ground(x, y, &pick.h, &pick.kind);
	pick.on = true;
	snprintf(pick.name, sizeof(pick.name), "%s", what ? what : "");
	ui_dirty();
}

// ---- The card at the bottom -------------------------------------------------------------------------------------------
enum { M_LAYERS = 1, M_IN, M_OUT, M_ME, M_NORTH, M_FLAT, M_CLOSE, M_NEAR, M_FOLLOW, M_PANEL, M_HERE, M_MARK };
static void fmt_m(char *b, size_t n, float v) { snprintf(b, n, "%.1f m", (double)v); }
static void fmt_tide(char *b, size_t n, const water_t *w)
{
	snprintf(b, n, "tide %s%.1f m%s", w->h < 0 ? T_MINUS : "", (double)fabsf(w->h), !w->known ? " (its mean)" : w->rising ? " and rising" : " and falling");
}
typedef struct { char title[40], big[24], what[44], line[3][80]; bool warn[3], closed; const char *press[3]; int id[3], buttons; } info_t;

// Where a depth came from, in words: a ship's by the survey whose box it lies in (the first there is), which says how good it is
static const char *whence(float x, float y, int kind, const char *const *from, int n)
{
	for (int i = 0; i < nsurvey; i++)	// (a box speaks for one kind: its text's last byte, or a ship's depths)
		if ((survey[i].say[47] ? survey[i].say[47] : S3_SHIP) == kind && x >= survey[i].x0 && y >= survey[i].y0 && x <= survey[i].x1 && y <= survey[i].y1)
			return survey[i].say;
	if (kind == S3_LANE)
		return "Ship sonar, 1999 to 2004: good to 1.7 m";
	return from[kind > 0 && kind < n ? kind : 0];
}
static bool about(info_t *t)
{
	static const char *const from[] = { "", "Ship sonar", "Laser from a plane, about 0.35 m", "Laser from a plane", "A small gap, closed from its edges",
					    "No survey here: a guess", "A coarse grid: an estimate, not a survey", "Never measured: a guess", "Lake", "Rough shape only, from a coarse model",
					    "Ships' sonar, a depth every 60 to 120 m", "The world's ocean grid: an estimate" };
	char b[48];
	int n = 0;
	memset(t, 0, sizeof(*t));
	if (pick.on) {
		const water_t w = water(pick.x, pick.y);
		if (!(pick.n && pick.n->kind == 'p') && s3_radio.ground && s3_radio.ground(pick.x, pick.y, &pick.h, &pick.kind))
			pick.known = true;			// (a finer square may have come)
		snprintf(t->title, sizeof(t->title), "%s", pick.n ? pick.n->name : pick.name);
		if (!pick.known) {
			snprintf(t->big, sizeof(t->big), "No depth");
			snprintf(t->line[n++], sizeof(t->line[0]), "Nobody has measured here in these surveys");
		} else if (pick.h > HIGH) {
			fmt_m(t->big, sizeof(t->big), pick.h - MEAN);
			snprintf(t->what, sizeof(t->what), pick.kind == S3_LAKE ? "the lake, over the sea" : "above the sea");
		} else if (S3_ESTIMATE(pick.kind)) {		// an estimate from a coarse grid: not told to the decimetre
			snprintf(t->big, sizeof(t->big), "About %.0f m", (double)fabsf(pick.h));
			snprintf(t->what, sizeof(t->what), pick.h > 0 ? "dries: an estimate" : pick.h > -1000 ? "deep: an estimate" : "deep");		// (the line under it says so too)
			fmt_tide(b, sizeof(b), &w);
			if (pick.h <= 0)
				snprintf(t->line[n++], sizeof(t->line[0]), "About %.0f m now, %s", (double)(w.h - pick.h), b);
		} else if (pick.h > 0) {
			fmt_m(t->big, sizeof(t->big), pick.h);
			snprintf(t->what, sizeof(t->what), "dries at low tide");
		} else {
			const bool whole = pick.kind == S3_SWATH || pick.kind == S3_LANE;	// (ships' sonar known every 100 m or so: whole metres)
			if (whole)
				snprintf(t->big, sizeof(t->big), "%.0f m", (double)-pick.h);
			else
				fmt_m(t->big, sizeof(t->big), -pick.h);
			snprintf(t->what, sizeof(t->what), "deep on the chart");
			fmt_tide(b, sizeof(b), &w);
			snprintf(t->line[n++], sizeof(t->line[0]), whole ? "%.0f m now, %s" : "%.1f m now, %s", (double)(w.h - pick.h), b);
		}
		if (pick.n && pick.n->stands > 0)
			snprintf(t->line[n++], sizeof(t->line[0]), "Stands %.0f m above the ground round it", (double)pick.n->stands);
		if (n < 3 && pick.known)
			snprintf(t->line[n++], sizeof(t->line[0]), "%s", pick.n && !pick.n->known ? "Called after the nearest place" : whence(pick.x, pick.y, pick.kind, from, (int)(sizeof(from) / sizeof(from[0]))));
		t->closed = pick.h < HIGH && in_reserve(pick.x, pick.y);
		t->press[t->buttons] = "Go closer";
		t->id[t->buttons++] = M_NEAR;
		if (s3_radio.place) {
			t->press[t->buttons] = "Go here";
			t->id[t->buttons++] = M_HERE;
			t->press[t->buttons] = "Mark it";
			t->id[t->buttons++] = M_MARK;
		}
		return true;
	}
	if (!card || !me.on)
		return false;
	if (me.ashore) {
		fmt_m(t->big, sizeof(t->big), me.z - MEAN);
		snprintf(t->what, sizeof(t->what), "above the sea: ashore");
	} else if (!me.floor) {
		snprintf(t->big, sizeof(t->big), "No depth");
		snprintf(t->line[n++], sizeof(t->line[0]), "Nobody has measured here in these surveys");
	} else {
		const bool rough = S3_ESTIMATE(me.kind);	// over an estimate from a coarse grid: whole metres, and said to be one
		const bool whole = me.kind == S3_SWATH || me.kind == S3_LANE;
		snprintf(t->big, sizeof(t->big), rough ? "About %.0f m" : whole ? "%.0f m" : "%.1f m", (double)(me.z - me.h));
		snprintf(t->what, sizeof(t->what), "of water under you");
		fmt_tide(b, sizeof(b), &me.w);
		if (me.h > 0)
			snprintf(t->line[n++], sizeof(t->line[0]), rough ? "Dries about %.0f m; %s" : "Dries %.1f m; %s", (double)me.h, b);
		else
			snprintf(t->line[n++], sizeof(t->line[0]), rough ? "Chart about %.0f m, %s" : whole ? "Chart %.0f m, %s" : "Chart %.1f m, %s", (double)-me.h, b);
		if (me.kind == S3_GUESS) {
			t->warn[n] = true;
			snprintf(t->line[n++], sizeof(t->line[0]), "No survey here: a guess");
		} else if (rough) {
			t->warn[n] = true;
			snprintf(t->line[n++], sizeof(t->line[0]), "An estimate, not a survey");
		}
		t->closed = in_reserve(me.x, me.y);
	}
	if (me.moving)
		snprintf(t->line[n++], sizeof(t->line[0]), "%.0f knots, heading %03d" DEG, (double)me.knots, (int)lroundf(me.course * 180 / PI + 360) % 360);
	if (!follow) {
		t->press[0] = "Follow me";
		t->id[t->buttons++] = M_FOLLOW;
	}
	return true;
}
static int tall_of(const info_t *t)
{
	int h = 84 + (t->title[0] ? 40 : 0) + (t->closed ? 32 : 0) + (t->buttons ? 80 : 8);
	for (int i = 0; i < 3; i++)
		h += t->line[i][0] ? 31 : 0;
	return h;
}
static void draw_card(const info_t *t, int x, int y, int w, int h)
{
	d_round(x, y, w, h, 24, th.card);
	d_frame(x, y, w, h, 24, 2, th.line);
	ui_zone(M_PANEL, 0, x, y, w, h, Z_DEAD);
	d_icon(IC_CLOSE, 48, x + w - 62, y + 12, th.dim);
	int cy = y + 14;
	if (t->title[0]) {
		d_text_fit(&f34b, x + 24, cy - 2, w - 110, t->title, th.fg);
		cy += 40;
	}
	const int n = d_text(&f44b, x + 24, cy, t->big, th.fg);
	d_text_fit(&f28, n + 14, cy + 15, x + w - 76 - n, t->what, th.dim);
	cy += 62;
	for (int i = 0; i < 3; i++)
		if (t->line[i][0]) {
			d_text_fit(&f24, x + 24, cy, w - 48, t->line[i], t->warn[i] ? th.warn : th.dim);
			cy += 31;
		}
	if (t->closed) {
		d_text(&f28, x + 24, cy - 2, "Marine reserve: no fishing", RGB(255, 106, 106));
		cy += 32;
	}
	const int bw = (w - 32 - 12 * (t->buttons - 1)) / (t->buttons ? t->buttons : 1);
	for (int i = 0; i < t->buttons; i++)
		ui_button(t->id[i], 0, x + 16 + i * (bw + 12), cy + 6, bw, 62, IC_NONE, t->press[i], i ? B_PLAIN : B_MAIN, false);
	ui_zone(M_CLOSE, 0, x + w - 84, y, 84, 76, 0);
}

// How many pictures a second it manages while it moves, and how long a sharp one takes: told by the clock, a few times a second
static void draw_pace(int x, int y, bool moving)
{
	static char b[24];
	static uint32_t said;
	static float ms;
	static int seen;
	if (moving && s3_ms_moving > 0 && s3_ms_moving < 400)
		ms = ms > 0 && seen ? ms + ((float)s3_ms_moving - ms) * 0.15f : (float)s3_ms_moving;
	if (moving != (seen > 0) || hw_ms() - said > 400u) {
		said = hw_ms();
		if (moving && ms > 0)
			snprintf(b, sizeof(b), "%.0f a second", (double)(1000 / ms));
		else if (!moving && s3_ms_still > 0)
			snprintf(b, sizeof(b), "sharp in %.2f s", (double)s3_ms_still / 1000);
	}
	seen = moving;
	lit(&f24, M.x + x, M.y + y, b, hue ? RGB(58, 76, 104) : RGB(170, 185, 194));
}

// What is a dot of the ground's, and what this is not for: both along a line of the map, y down it
static void draw_scale(int x, int y, int right, int low)
{
	static const int steps[] = { 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000 };
	const float mpp = cam.dist / FOCAL;
	int m = 1;
	for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
		if ((float)steps[i] / mpp < 150)
			m = steps[i];
	const int w = (int)((float)m / mpp);
	char b[16];
	snprintf(b, sizeof(b), m >= 1000 ? "%d km" : "%d m", m >= 1000 ? m / 1000 : m);
	x += M.x;
	y += M.y;
	lit(&f24, x + (w > 60 ? w / 2 - d_textw(&f24, b) / 2 : 0), y - 38, b, SOUND);
	d_fill(x - 2, y - 7, w + 4, 6, EDGE);
	d_fill(x, y - 5, w, 3, SOUND);
	lit(&f24, M.x + right - d_textw(&f24, "Not for navigation"), M.y + low - 34, "Not for navigation", hue ? RGB(58, 76, 104) : RGB(170, 185, 194));
}

// A round button over the map. Its edge is worked out once: these are drawn again for every picture. Sideways it is drawn down
// its columns, which are rows in the frame
#define KNOB 82
static void knob(int id, int x, int y, int icon, bool on)
{
	static uint8_t in[KNOB / 2], edge[KNOB / 2];
	if (!edge[0])
		for (int j = 0; j < KNOB / 2; j++) {
			const float dy = KNOB / 2 - (float)j - 0.5f, gap = KNOB / 2 - sqrtf(KNOB / 2 * KNOB / 2 - dy * dy);
			in[j] = (uint8_t)ceilf(gap);
			edge[j] = (uint8_t)(1 + (ceilf(gap) - gap) * 31);
		}
	const uint16_t c = on ? th.acc : ui_down(id, 0) ? th.press : th.card;
	x += M.x;
	y += M.y;
	for (int j = 0; j < KNOB; j++) {
		const int k = j < KNOB / 2 ? j : KNOB - 1 - j, n = KNOB - 2 * in[k];
		if (way == D_UP) {
			d_fill(x + in[k], y + j, n, 1, c);
			d_tint(x + in[k] - 1, y + j, 1, 1, c, edge[k]);
			d_tint(x + KNOB - in[k], y + j, 1, 1, c, edge[k]);
		} else {
			d_fill(x + j, y + in[k], 1, n, c);
			d_tint(x + j, y + in[k] - 1, 1, 1, c, edge[k]);
			d_tint(x + j, y + KNOB - in[k], 1, 1, c, edge[k]);
		}
	}
	if (icon != IC_NONE)
		d_icon(icon, 48, x + (KNOB - 48) / 2, y + (KNOB - 48) / 2, on ? th.accfg : th.fg);
	ui_zone(id, 0, x - 6, y - 6, KNOB + 12, KNOB + 12, 0);
}

// ---- The screen ---------------------------------------------------------------------------------------------------------
// How small it is drawn while it moves: a third of the size, for that is what keeps it smooth, and less small only while the pictures come
// so quickly that finer ones would too. (It is whole again a tenth of a second after it stops)
static const float small[3] = { 2, 2.5f, 3 };
static int size = 2;
static void fit(int ms)
{
	static int slow, quick;
	slow = ms > 36 ? slow + 1 : 0;		// under 28 a second
	quick = ms < 21 ? quick + 1 : 0;	// the next size up takes a third longer: that is still over 35 a second
	if (slow > 2 && size < 2) {
		size++;
		slow = quick = 0;
	} else if (quick > 7 && size > 0) {
		size--;
		slow = quick = 0;
	}
}

// The cores draw one picture ahead while it moves: names and buttons go over one while the other core is at the next already
static struct { bool on; int k; } job;
// What the next picture shows. Only between pictures: the other core reads it all through the one it is at
static void shows(void)
{
	R->v.stretch = TALL;
	R->show = (uint8_t)((show & SHOW_LINES ? RL_LINES : 0) | (show & SHOW_RESERVE ? RL_RESERVE : 0) | (show & SHOW_BED ? RL_BED : 0) | (show & SHOW_SHADE ? RL_SHADE : 0));
}
static void job_start(void)
{
	job.k ^= 1;
	job.on = true;
	R->enough = NULL;
	shows();
	rl_look(R, &cam, M.w, M.h, way, FOCAL, UNIT, small[size], half_z[job.k]);
	rl_begin(R);
	if (s3_radio.start)
		s3_radio.start(R, half[job.k], R->v.w);
}
static void job_finish(void)
{
	s3_radio.finish(R, half[job.k], R->v.w);
	job.on = false;
}

static void stop_ahead(void)			// the picture ahead isn't wanted any more
{
	if (!job.on)
		return;
	rl_stop(R);
	job_finish();
}

// How high the card is: that of something else of the radio's (theirs), or the map's own, which is in t then. 0: there is none
static int card_tall(info_t *t, bool *theirs)
{
	const int h = s3_radio.card ? s3_radio.card() : 0;
	*theirs = h > 0;
	return h > 0 ? h : about(t) ? tall_of(t) : 0;
}
// Where the middle of the view belongs: over the card, or sideways between the card and the buttons
static void middle(float *lift, float *side)
{
	info_t t;
	bool theirs;
	const int h = card_tall(&t, &theirs);
	const bool up = h > 0;
	*lift = up && way == D_UP ? fminf(0.55f, (float)(h + 22) / (float)M.h) : 0;
	*side = up && way != D_UP ? (float)(M.left + LCD_W - 12 + M.w - M.right - 104) / (float)M.w - 1 : 0;
}
// The radio has been turned since this page was last laid out: it is laid out again, and looks at the same place from as far off
static bool facing(void)
{
	if (way == d_way)
		return false;
	stop_ahead();				// the picture ahead is of how it was held before
	lay();
	if (run.how == RUN_ZOOM || run.how == RUN_GLIDE)
		run.how = RUN_NOT;
	mode = F_NONE;
	fg[0].on = fg[1].on = false;
	tap_ms = 0;
	middle(&cam.lift, &cam.side);
	drawn_ok = false;
	touched();
	return true;
}

// ---- Where you've been ----------------------------------------------------------------------------------------------
// The track the rest of the radio keeps (sea3d.h), cut into pieces as the shore is so that only what is in view is gone through, and
// drawn over the shore. A point's height is found here: just over the water as the tide has it now, or ashore just over the ground,
// from the finest square of it there is in memory. So they are found again when a picture at rest has had squares come since
#define AFLOAT		0.12f			// over the water, metres
#define AFOOT		0.7f			// ... and over the ground
#define TRACK_WIDE	2.2f			// in a line's units
#define TRACK_FULL	30			// how much of it covers what is under it, of 32
#define TRACK_MOST	32768			// points: of more than that, the newest
typedef struct { uint32_t first; uint8_t n; ball_t b; } trail_t;	// a piece: its points (the last is the next one's first)
static struct {
	float *p;				// x, y and height of each point
	uint8_t *fresh;				// a new piece of line starts at it
	trail_t *piece;
	int n, room, pieces, piece_room;
	float sea;				// the water it lies on
	bool stale;				// squares have come since its heights were found
	uint32_t laid;				// ... which was then
} trk;
int s3_laid, s3_trail;				// how many heights the last picture at rest had found again for it; about how many dots of it the last picture had
static bool live;				// the picture is one of those drawn while it moves

static float track_height(float x, float y)
{
	float h;
	return R && rl_height(R, x, y, &h) && h > trk.sea ? h + AFOOT : trk.sea + AFLOAT;
}
static bool track_room(int n)			// for so many points. False: there isn't the memory
{
	if (n <= trk.room)
		return true;
	int room = trk.room ? trk.room : 512;
	while (room < n)
		room *= 2;
	float *p = realloc(trk.p, (size_t)room * 3 * sizeof(*p));
	if (p)
		trk.p = p;
	uint8_t *f = realloc(trk.fresh, (size_t)room);
	if (f)
		trk.fresh = f;
	if (!p || !f)
		return false;
	trk.room = room;
	return true;
}
static bool trail_room(void)			// for one more piece
{
	if (trk.pieces < trk.piece_room)
		return true;
	const int room = trk.piece_room ? trk.piece_room * 2 : 64;
	trail_t *q = realloc(trk.piece, (size_t)room * sizeof(*q));
	if (!q)
		return false;
	trk.piece = q;
	trk.piece_room = room;
	return true;
}
// Point i joins the line: the last piece is one longer, or it is full and the next starts at the point before; a new piece of line
// starts with the point itself. (There is room for a piece)
static void track_join(int i)
{
	trail_t *q = trk.pieces ? &trk.piece[trk.pieces - 1] : NULL;
	if (trk.fresh[i] || !q) {
		q = &trk.piece[trk.pieces++];
		*q = (trail_t){ .first = (uint32_t)i, .n = 1 };
	} else if (q->n < PIECE) {
		q->n++;
	} else {
		q = &trk.piece[trk.pieces++];
		*q = (trail_t){ .first = (uint32_t)i - 1, .n = 2 };
	}
	q->b = ball_of(trk.p + 3 * q->first, q->n);
}
static bool track_put(float x, float y, bool fresh)	// one more point at its end, for which there is room
{
	if (!trail_room())
		return false;
	float *p = trk.p + 3 * trk.n;
	p[0] = x;
	p[1] = y;
	p[2] = track_height(x, y);
	trk.fresh[trk.n] = fresh || !trk.n;
	track_join(trk.n++);
	return true;
}
static void track_cut(void)			// its pieces again, from its points: no more of them than there were
{
	trk.pieces = 0;
	for (int i = 0; i < trk.n && trail_room(); i++)
		track_join(i);
}
static void track_lay(void)			// its heights again, on the water as it is now and on the ground as it is known now
{
	trk.sea = water(cam.x, cam.y).h;
	for (int i = 0; i < trk.n; i++)
		trk.p[3 * i + 2] = track_height(trk.p[3 * i], trk.p[3 * i + 1]);
	for (int k = 0; k < trk.pieces; k++)
		trk.piece[k].b = ball_of(trk.p + 3 * trk.piece[k].first, trk.piece[k].n);
	s3_laid = trk.n;
	trk.laid = hw_ms();
}
void sea3d_track(const float *xy, const uint8_t *fresh, int n)
{
	if (n > TRACK_MOST) {
		xy += 2 * (n - TRACK_MOST);
		fresh += n - TRACK_MOST;
		n = TRACK_MOST;
	}
	trk.n = trk.pieces = 0;
	trk.sea = water(cam.x, cam.y).h;
	trk.stale = R && R->missing;		// (found now from the squares there are: again when the ones still wanted have come)
	if (n > 0 && track_room(n))
		for (int i = 0; i < n && track_put(xy[2 * i], xy[2 * i + 1], fresh[i]); i++)
			;
	drawn_ok = false;
	ui_dirty();
}
void sea3d_track_add(float x, float y, bool fresh)
{
	if (trk.n >= TRACK_MOST) {		// full: the oldest quarter of it goes
		const int cut = TRACK_MOST / 4;
		trk.n -= cut;
		memmove(trk.p, trk.p + 3 * cut, (size_t)trk.n * 3 * sizeof(*trk.p));
		memmove(trk.fresh, trk.fresh + cut, (size_t)trk.n);
		trk.fresh[0] = 1;
		track_cut();
		drawn_ok = false;
	}
	ui_dirty();
	if (!track_room(trk.n + 1) || !track_put(x, y, fresh))
		return;
	// a picture at rest isn't drawn again for it: the new piece of line goes into the one there is
	if (!trk.fresh[trk.n - 1] && drawn_ok && !live && (show & SHOW_TRACK))
		rl_line(&V, canvas, V.w, trk.p + 3 * (trk.n - 2), 2, 1, TRACK_WIDE * UNIT / V.by, hues[hue].track, TRACK_FULL);
}

static void over(uint16_t *out, int stride)		// the lines on the ground, into the picture itself
{
	const uint16_t colour[3] = { hues[hue].shore, 0, hues[hue].red };
	static const float width[3] = { 1.7f, 0, 2.0f };
	const float u = UNIT / V.by, dot = 0.6f * V.by / V.f;		// a metre off, that many metres are less than a dot
	const bool reserve = show & SHOW_RESERVE;
	rl_edges_t e;
	float off;
	rl_edges(&V, &e);
	for (int k = 0; k < npiece; k++) {
		const ball_t *const all = &bunches[k / BUNCH];
		if (!(k % BUNCH) && (!rl_inside(&V, &e, all->x, all->y, all->z, all->r, &off) || off - all->r > V.end)) {
			k += BUNCH - 1;			// (none of the sixteen)
			continue;
		}
		const piece_t *const q = &pieces[k];
		if ((q->kind == 2 && !reserve) || !rl_inside(&V, &e, q->b.x, q->b.y, q->b.z, q->b.r, &off))
			continue;
		const int left = (int)(28 * (1 - rl_fades(&V, off)) + 0.5f);		// (they fade away with the ground)
		if (!left)
			continue;
		const int step = (int)((off - q->b.r) * dot / q->b.gap);
		rl_line(&V, out, stride, q->p, q->n, step < 1 ? 1 : step, width[q->kind] * u, colour[q->kind], left);
	}
	s3_trail = 0;
	if (!(show & SHOW_TRACK))
		return;
	float dots = 0;
	for (int k = 0; k < trk.pieces; k++) {		// (a line this wide needs a point only every dot or so)
		const trail_t *q = &trk.piece[k];
		if (q->n < 2 || !rl_inside(&V, &e, q->b.x, q->b.y, q->b.z, q->b.r, &off))
			continue;
		const int left = (int)(TRACK_FULL * (1 - rl_fades(&V, off)) + 0.5f);
		if (!left)
			continue;
		const int step = (int)((off - q->b.r) * dot * 2 / q->b.gap);
		rl_line(&V, out, stride, trk.p + 3 * q->first, q->n, step < 1 ? 1 : step, TRACK_WIDE * u, hues[hue].track, left);
		// what it took is how long it is in the picture, and that wide: as if it lay across the view, and no more of it than fits
		dots += fminf(q->b.gap * (float)(q->n - 1) * V.f / (V.by * fmaxf(off, 1)), (float)(V.w + V.h)) * (TRACK_WIDE * u + 2);
	}
	s3_trail = (int)dots;
}

// The ground, before there is a frame to put it in
static int newest;				// which of the two for those is the newest
static void map_ready(scr_t *s)
{
	(void)s;
	static uint32_t last;				// when the last moving picture was, or 0
	const uint32_t t0 = hw_ms();
	facing();
	live = sea3d_moving();
	if (live) {
		if (!job.on)
			job_start();
		job_finish();
		newest = job.k;
		s3_laid = 0;
		V = R->v;
		if (last) {
			s3_ms_moving = s3_radio.took ? s3_radio.took() : (int)(t0 - last);
			fit(s3_ms_moving);
		}
		last = t0;
		drawn_ok = false;
		if (s3_radio.start)			// the other core is at the next one while this one finishes this
			job_start();
		over(half[newest], V.w);
		return;
	}
	last = 0;
	stop_ahead();
	if (drawn_ok && !fresh)
		return;
	fresh = false;
	R->enough = s3_radio.waiting;
	shows();
	rl_look(R, &cam, M.w, M.h, way, FOCAL, UNIT, 1, canvas_z);
	rl_begin(R);
	if (s3_radio.start)
		s3_radio.start(R, canvas, R->v.w);
	s3_radio.finish(R, canvas, R->v.w);
	drawn_ok = !R->cut;
	s3_laid = 0;
	if (drawn_ok) {
		V = R->v;
		// (while squares are still coming, not for every picture that has a few more of them: once every square is here, and
		// meanwhile no more than every second and a half)
		if (trk.n && (show & SHOW_TRACK) && (fabsf(water(cam.x, cam.y).h - trk.sea) > 0.03f || (trk.stale && (!R->missing || hw_ms() - trk.laid > 1500u)))) {
			track_lay();
			trk.stale = R->missing != 0;
		}
	}
	s3_ms_still = s3_radio.took ? s3_radio.took() : (int)(hw_ms() - t0);
	if (drawn_ok)
		over(canvas, V.w);
}

static void map_draw(scr_t *s)
{
	(void)s;
	const theme_t was = th;
	if (!th_night)
		th = dark;
	int along, down;				// the map as it lies in the frame
	uint16_t *fb = d_lies(M.x, M.y, M.w, M.h, &along, &down);
	const bool moving = live;
	if (!live && drawn_ok)
		for (int y = 0; y < down; y++)
			memcpy(fb + y * LCD_W, canvas + y * along, (size_t)along * 2);
	else if (V.way == way && V.by > 1)		// (at rest, but a finger came down meanwhile: the last one from before, and on with it)
		rl_enlarge(&V, half[newest], fb, LCD_W);
	else
		d_fill(M.x, M.y, M.w, M.h, R->sky);
	// The card is along the foot of the map, and what is on the map keeps above it; sideways it has the corner at the left
	info_t t;
	bool theirs;
	const int h = card_tall(&t, &theirs);
	const bool up = h > 0, side = way != D_UP;
	const int cx = M.left + 12, cy = M.h - 14 - h, cw = LCD_W - 24, bottom = side || !up ? M.h : cy - 8;
	const int bx = M.w - M.right - 96, by = bottom - 14, foot = up ? cy - 8 : M.h, right = bx - 24;
	ntaken = 0;
	if (side) {
		keep_off(bx - 200, 0, M.w, 104);
		keep_off(bx - 8, by - 3 * 96, M.w, bottom);
		keep_off(M.left + 8, foot - (show & SHOW_PACE ? 78 : 46), M.left + 190, foot);
		keep_off(right - 215, M.h - 40, bx, M.h);
		if (up)
			keep_off(cx, cy, cx + cw, M.h);
		const int hole = way == D_LEFT ? 44 : M.w - 44;		// the camera's
		keep_off(hole - 26, 188, hole + 26, 240);
	} else {
		keep_off(bx - 8, 0, M.w, 14 + 3 * 96);
		keep_off(bx - 8, by - 3 * 96, M.w, bottom);
		keep_off(0, bottom - 46, bx - 8, bottom);
		if (show & SHOW_PACE)
			keep_off(0, foot - 78, 190, foot - 46);
	}
	int top_wide = 0;
	const int top = s3_radio.top ? s3_radio.top(false, &top_wide) : 0;
	if (top)
		keep_off(M.left, 0, M.left + 12 + top_wide + 8, top + 8);
	sea = water(cam.x, cam.y).h;
	if (s3_radio.over)
		s3_radio.over(!moving);
	if (me.on) {
		float x, y, w;
		if (on_screen(me.x, me.y, me.z, &x, &y, &w))
			room(x - 32, y - 32, x + 32, y + 32);
	}
	names(bottom, moving);
	if (pick.on)
		ring(pick.x, pick.y, pick.h, 14, WHITE);
	if (me.on)
		draw_me();
	draw_scale(M.left + 18, foot, right, bottom);
	if (show & SHOW_PACE)
		draw_pace(M.left + 18, foot - 72, moving);
	if (th_night)
		d_redden(M.x, M.y, M.w, M.h, false);
	if (theirs)
		s3_radio.draw_card(false);
	else if (up)
		draw_card(&t, M.x + cx, M.y + cy, cw, h);
	if (top)
		s3_radio.top(true, &top_wide);
	const int nx = side ? bx - 96 : bx, ny = side ? 14 : 14 + 96, fx = side ? bx - 192 : bx, fy = side ? 14 : 14 + 192;
	knob(M_LAYERS, bx, 14, IC_LAYERS, false);
	knob(M_NORTH, nx, ny, IC_NONE, false);
	{						// a needle: red to the north
		const float px = (float)(M.x + nx + 41), py = (float)(M.y + ny + 41), S = -sinf(cam.yaw), C = cosf(cam.yaw);
		d_tri(px + S * 29, py - C * 29, px + C * 11, py + S * 11, px - C * 11, py - S * 11, th_night ? th.warn : RGB(255, 90, 90));
		d_tri(px - S * 29, py + C * 29, px + C * 11, py + S * 11, px - C * 11, py - S * 11, th_night ? th.dim : RGB(223, 231, 235));
	}
	knob(M_FLAT, fx, fy, IC_NONE, false);
	d_text_c(&f34b, M.x + fx + 41, M.y + fy + 41 - f34b.line / 2, cam.tilt < 0.12f ? "3D" : "2D", th.fg);
	knob(M_ME, bx, by - 82, IC_LOCATE, me.on && follow);
	knob(M_OUT, bx, by - 82 * 2 - 14, IC_MINUS, false);
	knob(M_IN, bx, by - 82 * 3 - 28, IC_PLUS, false);
	th = was;
}

static void tapped(float x, float y)
{
	const s3_name_t *near = NULL;
	float best = 42 * 42, h[3];
	if (s3_radio.tapped && s3_radio.tapped(x + (float)M.x, y + (float)M.y)) {
		pick.on = false;
		return;
	}
	for (int i = 0; i < nshown; i++) {
		const float d = (shown[i].x - x) * (shown[i].x - x) * 0.3f + (shown[i].y - y) * (shown[i].y - y);
		if (d < best && shown[i].n->kind != 'x') {
			best = d;
			near = shown[i].n;
		}
	}
	if (near) {
		h[0] = near->x;
		h[1] = near->y;
	} else if (!hit(x, y, h)) {
		pick.on = false;
		return;
	}
	pick.x = h[0];
	pick.y = h[1];
	pick.n = near;
	pick.name[0] = 0;
	pick.on = pick.known = s3_radio.ground && s3_radio.ground(h[0], h[1], &pick.h, &pick.kind);
	if (pick.on && near && near->kind == 'p')
		pick.h = -near->depth;
	if (!pick.on)
		ui_toast("Nobody has measured there");
}

static void changed(void)			// what it shows
{
	if (s3_radio.changed)
		s3_radio.changed();
	ui_dirty();
}

// Your track's own sheet: whether it is on the map, and its days, the newest first. A day tapped is deleted, once that is meant
#define DAYS	(MENU_MAX - 2)
static EXT_BSS s3_day_t tday[DAYS];
static int tdays, alldays;			// how many of them are listed, and how many there are
static void track_gone(void *c)
{
	const int i = (int)(intptr_t)c;
	s3_radio.forget(i);
	if (i < 0 && alldays != 1)
		ui_toast("Deleted %d days", alldays);
	else
		ui_toast("Deleted 1 day");
}
static void track_done(int i, void *c)
{
	static char ask[128];
	(void)c;
	if (i == 0) {
		show ^= SHOW_TRACK;
		trk.stale = true;
		drawn_ok = false;
		ui_dirty();
		return;
	}
	if (i > tdays) {
		snprintf(ask, sizeof(ask), "Delete all %d days of your track? This can't be undone.", alldays);
		ui_confirm(ask, "Delete", true, track_gone, (void *)(intptr_t)-1);
		return;
	}
	const char *n = tday[i - 1].name;
	if (!strcmp(n, "Today") || !strcmp(n, "Yesterday"))
		snprintf(ask, sizeof(ask), "Delete %s's track? This can't be undone.", n[0] == 'T' ? "today" : "yesterday");
	else
		snprintf(ask, sizeof(ask), "Delete the track of %s? This can't be undone.", n);
	ui_confirm(ask, "Delete", true, track_gone, (void *)(intptr_t)(i - 1));
}
static void track_menu(void)
{
	static char note[112];
	mitem_t it[MENU_MAX];
	int n = 0;
	alldays = 0;
	tdays = s3_radio.days(tday, DAYS, &alldays);
	tdays = tdays < 0 ? 0 : tdays > DAYS ? DAYS : tdays;
	alldays = alldays < tdays ? tdays : alldays;
	for (int k = 0; k < tdays; k++)
		tday[k].name[sizeof(tday[k].name) - 1] = tday[k].says[sizeof(tday[k].says) - 1] = 0;
	it[n++] = (mitem_t){ IC_ROUTE, "Show it on the map", NULL, show & SHOW_TRACK ? MI_ON : 0 };
	for (int k = 0; k < tdays; k++)
		it[n++] = (mitem_t){ IC_TRASH, tday[k].name, tday[k].says, 0 };
	if (alldays > 1)
		it[n++] = (mitem_t){ IC_TRASH, "Delete all days", NULL, MI_WARN };
	if (!alldays)
		snprintf(note, sizeof(note), "No track yet. Where you go is drawn on the water, and kept a day at a time.");
	else if (alldays > tdays)
		snprintf(note, sizeof(note), "Where you've been: the newest %d of %d days. Tap a day to delete its track.", tdays, alldays);
	else
		snprintf(note, sizeof(note), "Where you've been, a day at a time. Tap a day to delete its track.");
	ui_menu("My track", way != D_UP && alldays ? NULL : note, it, n, track_done, NULL);	// (sideways the days need the height: each has its bin)
}
static void went(int i, void *c)			// to one of the map's places, all of it in view
{
	(void)c;
	if (i >= 0 && i < nsite)
		at_site = i;
	at_wreck = -1;
	follow = seek = false;
	whole();
}
static void sunk(int i, void *c)			// to one of its wrecks
{
	int at[MENU_MAX];
	(void)c;
	if (i < 0 || i >= wrecks(at, MENU_MAX))
		return;
	at_wreck = at[i];
	follow = seek = false;
	whole();
}
// How the ground is drawn: a sheet of its own, under the menu
static const uint8_t layer[6] = { SHOW_BED, SHOW_SHADE, SHOW_LINES, SHOW_SPOTS, SHOW_NAMES, SHOW_RESERVE };	// its rows, from the top
enum { H_HUE = 6, H_TALL, H_PACE, H_ALL };	// ... and what the ones after those are
static void tall_done(int i, void *c)
{
	const float was = TALL;
	(void)c;
	static const uint8_t which[5] = { 1, 2, 0, 3, 4 };	// (the sheet has them by their size)
	taller = which[i];
	cam.z *= TALL / was;
	run.how = RUN_NOT;
	limit();
	drawn_ok = false;
	changed();
}
static void tall_menu(void)
{
	const mitem_t it[] = { { IC_MOUNTAIN, "As it is", "Most of the sea floor looks flat", taller == 1 ? MI_ON : 0 }, { IC_MOUNTAIN, "1.5 times", NULL, taller == 2 ? MI_ON : 0 },
			       { IC_MOUNTAIN, "2 times", NULL, taller == 0 ? MI_ON : 0 }, { IC_MOUNTAIN, "3 times", NULL, taller == 3 ? MI_ON : 0 }, { IC_MOUNTAIN, "5 times", NULL, taller == 4 ? MI_ON : 0 } };
	ui_menu("Depth stretch", "How much taller than it is the ground is drawn. The depths it says stay as they are.", it, 5, tall_done, NULL);
}
static void how_done(int i, void *c)
{
	(void)c;
	if (i == H_TALL) {
		tall_menu();
		return;
	}
	if (i == H_HUE) {			// the next of the colours
		hue = (hue + 1) % 3;
		rl_colours(R, hues[hue].ground);
	} else {
		show ^= i == H_PACE ? SHOW_PACE : layer[i];
	}
	drawn_ok = false;
	changed();
}
static void how_menu(void)
{
	static char colours[32], tall[32];
	snprintf(colours, sizeof(colours), "Colours: %s", hues[hue].name);
	snprintf(tall, sizeof(tall), taller == 1 ? "Depth stretch: none" : "Depth stretch: %g times", (double)TALL);
	// (sideways the sheet has two columns and no height to spare: the lines' own note is left off there)
	const mitem_t it[H_ALL] = { { IC_LAYERS, "Seabed colours", NULL, show & SHOW_BED ? MI_ON : 0 }, { IC_SUN, "Seabed shading", NULL, show & SHOW_SHADE ? MI_ON : 0 },
				    { IC_MOUNTAIN, "Depth lines", way == D_UP ? "Every 10 m; fewer past 100 m" : NULL, show & SHOW_LINES ? MI_ON : 0 },
				    { IC_WAVES, "Spot depths", NULL, show & SHOW_SPOTS ? MI_ON : 0 }, { IC_PIN, "Names", NULL, show & SHOW_NAMES ? MI_ON : 0 },
				    { IC_WARN, "No-fishing area", NULL, show & SHOW_RESERVE ? MI_ON : 0 }, { IC_SUN, colours, NULL, MI_LINE }, { IC_MOUNTAIN, tall, NULL, 0 },
				    { IC_CLOCK, "How fast it draws", NULL, show & SHOW_PACE ? MI_ON : 0 } };
	ui_menu(way != D_UP ? NULL : "How it is drawn", NULL, it, H_ALL, how_done, NULL);
}

// What there is to go to, what else is on it, and how it is drawn
enum { L_OTHER, L_GO, L_WRECKS, L_TRACK, L_HOW, L_THEIRS };	// what a row does; from the last one on it is one of the radio's own switches
static uint8_t row[MENU_MAX];			// which each row is, as the sheet has them
static void menu_done(int i, void *c)
{
	(void)c;
	i = row[i];
	if (i == L_OTHER) {
		s3_radio.other();
	} else if (i == L_GO) {			// where to: the places the map names, or the whole of the one there is
		static EXT_BSS mitem_t to[MENU_MAX];
		const int n = nsite < MENU_MAX ? nsite : MENU_MAX;
		for (int k = 0; k < n; k++)
			to[k] = (mitem_t){ IC_MAP, site[k].name, NULL, k == at_site && at_wreck < 0 ? MI_ON : 0 };
		if (nsite > 1)
			ui_menu("Go to", NULL, to, n, went, NULL);
		else
			went(0, NULL);
	} else if (i == L_WRECKS) {
		static EXT_BSS mitem_t to[MENU_MAX];
		static EXT_BSS char what[MENU_MAX][sizeof(name[0].name)];
		int at[MENU_MAX];
		const int n = wrecks(at, MENU_MAX);
		for (int k = 0; k < n; k++) {
			const wreck_t *w = wreck_of(&name[at[k]]);
			snprintf(what[k], sizeof(what[k]), "%.*s", (int)strlen(name[at[k]].name) - 6, name[at[k]].name);
			to[k] = (mitem_t){ IC_FLAG, what[k], w ? w->says : name[at[k]].second[0] ? name[at[k]].second : NULL, at[k] == at_wreck ? MI_ON : 0 };
		}
		ui_menu("Wrecks", NULL, to, n, sunk, NULL);
	} else if (i == L_HOW) {
		how_menu();
	} else if (i >= L_THEIRS) {
		s3_radio.row(i - L_THEIRS);
	} else if (s3_radio.days) {
		track_menu();
	} else {
		show ^= SHOW_TRACK;
		trk.stale = true;
		drawn_ok = false;
		changed();
	}
}
static void menu(void)
{
	mitem_t it[MENU_MAX];
	int n = 0, at[1];
	if (s3_radio.other) {
		row[n] = L_OTHER;
		it[n++] = (mitem_t){ IC_MAP, "Another map", way == D_UP ? "Topo, photos, or the flat sea floor" : NULL, 0 };
	}
	row[n] = L_GO;
	it[n] = (mitem_t){ IC_GOTO, nsite > 1 ? "Go to" : "Show the whole place", NULL, n ? MI_LINE : 0 };
	n++;
	if (wrecks(at, 1)) {			// (only where there are any)
		row[n] = L_WRECKS;
		it[n++] = (mitem_t){ IC_FLAG, "Wrecks", NULL, 0 };
	}
	const int first = n, theirs = s3_radio.rows ? s3_radio.rows(it + n) : 0;
	for (int k = 0; k < theirs; k++)
		row[n++] = (uint8_t)(L_THEIRS + k);
	row[n] = L_TRACK;
	it[n++] = (mitem_t){ IC_ROUTE, "My track", NULL, !s3_radio.days && (show & SHOW_TRACK) ? MI_ON : 0 };
	it[first].flags |= MI_LINE;
	row[n] = L_HOW;
	it[n++] = (mitem_t){ IC_LAYERS, "How it is drawn", way == D_UP ? "Colours, depth lines, names, stretch" : NULL, MI_LINE };
	ui_menu("What the map shows", NULL, it, n, menu_done, NULL);
}
static void put_away(void)			// whichever card is up
{
	pick.on = false;
	if (s3_radio.draw_card)
		s3_radio.draw_card(true);
}
static void map_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	rl_cam_t to = cam;
	aim();
	switch (id) {
	case M_LAYERS: menu(); break;
	case M_IN: zoom(0.55f, A.cx, A.cy); break;
	case M_OUT: zoom(1.8f, A.cx, A.cy); break;
	case M_NORTH:
		turn_too = false;
		grip();
		to = cam;
		to.yaw = 0;
		fly(&to, 600);
		break;
	case M_FLAT:
		grip();
		to = cam;
		to.tilt = cam.tilt < 0.12f ? 1.0f : 0;
		mine = true;
		fly(&to, 800);
		break;
	case M_ME:
		if (me.on && follow) {		// a second tap lets the map go: you stay on it, and it stops going after you (the knob goes dark)
			follow = false;
			touched();
			break;
		}
		put_away();
		if (!me.on) {
			seek = true;
			if (s3_radio.no_fix)
				s3_radio.no_fix();
			break;
		}
		card = true;
		follow = turn_too = true;
		mine = false;
		soft = 0;
		touched();
		break;
	case M_FOLLOW:
		follow = turn_too = true;
		mine = false;
		soft = 0;
		touched();
		break;
	case M_CLOSE:
		if (pick.on)
			pick.on = false;
		else
			card = false;
		touched();
		break;
	case M_NEAR: closer(pick.x, pick.y, pick.known ? pick.h : 0); break;
	case M_HERE:
	case M_MARK:
		if (!pick.on || !s3_radio.place)
			break;
		s3_radio.place(pick.x, pick.y, pick.n ? pick.n->name : pick.name, id == M_HERE);
		pick.on = false;
		if (id == M_HERE && me.on)
			sea3d_follow(true);
		touched();
		break;
	default: break;
	}
}

// You go on, and the map after you, gently. At a boat's speed the picture creeps by a few dots a second, and that is shown better by
// a whole one every dot or two, sharp and with its soundings on it, than by forty small ones a second: so it is drawn as it is at
// rest, unless it goes too fast for that (close in, or while it turns with you)
#define CREEP	1.6f				// dots of the glass from one of those to the next
static void go_along(float dt)
{
	static float gone, pace;			// how far the picture has gone since the last one, dots; and how fast it goes, dots a second
	static bool quick;
	const float x = me.x, y = me.y, dot = fmaxf(cam.dist, 1) / FOCAL;	// (metres)
	reckon();
	if (me.moving && me.floor)
		settle();
	const float went = hypotf(me.x - x, me.y - y) / dot;
	if (!follow || run.how || mode != F_NONE) {	// the map stays where it is, and only you go on over it
		quick = false;
		pace = 0;
		gone += went;
		if (gone > CREEP) {
			gone = 0;
			ui_dirty_page();
		}
		return;
	}
	const rl_cam_t was = cam;
	soft = fminf(1, soft + dt * 0.7f);
	const float q = fminf(1, dt * 1.6f * soft), z = me.z * TALL;
	cam.x += (me.x - cam.x) * fminf(1, q * 3);
	cam.y += (me.y - cam.y) * fminf(1, q * 3);
	cam.z += (z - cam.z) * fminf(1, q * 2);
	if (turn_too)
		cam.yaw += turn_to(me.course - cam.yaw) * q;
	if (!mine) {
		cam.dist *= powf(780 / cam.dist, q);
		cam.tilt += (1.13f - cam.tilt) * q;
	}
	limit();
	// how far that moves it on the glass: its middle, and what turning, tilting and coming closer do half way to its edge
	const float half_ = (float)(M.w < M.h ? M.w : M.h) / 2;
	const float by = hypotf(cam.x - was.x, cam.y - was.y) / dot + fabsf(cam.z - was.z) / dot +
			 (fabsf(turn_to(cam.yaw - was.yaw)) + fabsf(cam.tilt - was.tilt) + fabsf(cam.dist / was.dist - 1)) * half_;
	pace += (by / fmaxf(dt, 0.001f) - pace) * (by > 6 ? 1 : fminf(1, dt * 4));	// (a stride that shows, as when a turn begins: at once)
	quick = pace > (quick ? 18 : 30);
	gone += by;
	if (quick) {
		gone = 0;
		touched();
	} else if (gone > CREEP) {
		gone = 0;
		drawn_ok = false;
		ui_dirty_page();
	}
}

// ---- With LilyGO's keyboard on ----
// For as long as they are down the arrows move it, or with Shift turn and tilt it, and I and O (or + and -) bring it nearer and
// farther. C, or the space bar, is the button that finds you, L the layers, N north up, V from above and back; Enter says how
// deep it is in the middle, or what is there, and marks what can be done with it; G goes there and M marks a waypoint
enum { K_L = 1, K_R = 2, K_U = 4, K_D = 8, K_IN = 16, K_OUT = 32, K_TURN = 64 };
static uint8_t down_keys;
static bool map_key(scr_t *s, const hw_key_t *k)
{
	const int c = k->key;
	const int bit = c == K_LEFT ? K_L : c == K_RIGHT ? K_R : c == K_UP ? K_U : c == K_DOWN ? K_D : c == 'i' || c == 'I' || c == '+' || c == '=' ? K_IN :
			c == 'o' || c == 'O' || c == '-' ? K_OUT : 0;
	if (bit) {
		if (k->down && bit <= K_D && ui_marked() && !(k->mods & KB_SHIFT))
			return false;			// (from one of the card's buttons to the next)
		if (!k->down) {
			down_keys &= (uint8_t)~bit;
		} else {
			down_keys |= (uint8_t)bit;
			if (bit <= K_D)
				down_keys = (uint8_t)(k->mods & KB_SHIFT ? down_keys | K_TURN : down_keys & ~K_TURN);
		}
		return true;
	}
	if (!k->down || (ui_marked() && (c == K_ENTER || c == ' ')))
		return false;
	switch (c) {
	case ' ':
	case 'c': case 'C': map_tap(s, M_ME, 0); return true;
	case 'l': case 'L': map_tap(s, M_LAYERS, 0); return true;
	case 'n': case 'N': map_tap(s, M_NORTH, 0); return true;
	case 'v': case 'V': map_tap(s, M_FLAT, 0); return true;
	case K_ENTER:
	case 'g': case 'G':
	case 'm': case 'M':
		if (k->again)
			return true;
		if (!pick.on) {
			aim();
			tapped(A.cx, A.cy);
		}
		touched();
		if (pick.on && c == K_ENTER)
			ui_mark(M_NEAR, 0);
		else if (pick.on)
			map_tap(s, c == 'g' || c == 'G' ? M_HERE : M_MARK, 0);
		return true;
	case KB_ESC:
		if (!pick.on)
			return false;
		ui_unmark();
		pick.on = false;
		touched();
		return true;
	default: return false;
	}
}
static void by_keys(float dt)
{
	static float pace;			// it starts gently
	if (!down_keys) {
		pace = 0;
		return;
	}
	const bool first = pace <= 0;
	pace = fminf(1, pace + dt * 3.5f);
	const float go = (0.3f + 0.7f * pace) * dt;
	const float x = (float)(!!(down_keys & K_R) - !!(down_keys & K_L)) * go, y = (float)(!!(down_keys & K_D) - !!(down_keys & K_U)) * go;
	const int in = !!(down_keys & K_OUT) - !!(down_keys & K_IN);
	if ((x != 0 || y != 0) && down_keys & K_TURN) {
		sea3d_orbit(first, x * 300, y * 220);
	} else if (x != 0 || y != 0) {	// what is in the middle goes the other way, as if a finger had it
		run.how = RUN_NOT;
		grip();
		aim();
		const spot_t at = anchor(A.cx, A.cy);
		follow = seek = false;
		place(&at, A.cx - x * 760, A.cy - y * 760);
		limit();
		touched();
	}
	if (in) {
		aim();
		sea3d_wheel(expf((float)in * go * 1.7f), M.x + (int)A.cx, M.y + (int)A.cy);
	}
}

static void map_tick(scr_t *s)
{
	(void)s;
	static bool was;
	const uint32_t now = hw_ms();
	facing();
	float dt = (float)(now - last_ms) / 1000;
	const float whole_dt = dt < 0.6f ? dt : 0.6f;	// (as long as a picture at rest takes, and more)
	last_ms = now;
	if (dt > 0.1f)
		dt = 0.1f;
	if (run.how == RUN_FLY || run.how == RUN_ZOOM) {
		float k = (float)(now - run.t0) / (float)run.ms;
		k = k > 1 ? 1 : k;
		const bool end = k >= 1;
		k = k < 0.5f ? 4 * k * k * k : 1 - (2 - 2 * k) * (2 - 2 * k) * (2 - 2 * k) / 2;
		if (run.how == RUN_FLY) {
			float over = k, dist = run.a.dist * powf(run.b.dist / run.a.dist, k);
			if (run.far > 0 && !end) {
				const float s = run.from + run.way * k;
				over = run.a.dist / (2 * run.far) * (coshf(run.from) * tanhf(s) - sinhf(run.from));
				dist = run.a.dist * coshf(run.from) / coshf(s);
			}
			cam.x = run.a.x + (run.b.x - run.a.x) * over;
			cam.y = run.a.y + (run.b.y - run.a.y) * over;
			cam.z = run.a.z + (run.b.z - run.a.z) * k;
			cam.tilt = run.a.tilt + (run.b.tilt - run.a.tilt) * k;
			cam.dist = dist;
			cam.yaw = run.a.yaw + run.turn * k;
			limit();
		} else {
			cam.dist = run.a.dist * powf(run.by, k);
			limit();
			if (!follow)
				place(&run.at, run.x, run.y);
		}
		if (end)
			run.how = RUN_NOT;
		touched();
	} else if (run.how == RUN_GLIDE) {
		run.x += run.vx * dt * 1000;
		run.y += run.vy * dt * 1000;
		const float q = expf(-dt * 4.2f);
		run.vx *= q;
		run.vy *= q;
		place(&run.at, run.x, run.y);
		limit();
		if (run.vx * run.vx + run.vy * run.vy < 0.001f)
			run.how = RUN_NOT;
		touched();
	}
	by_keys(dt);
	if (me.on)
		go_along(whole_dt);
	float lift, side;
	middle(&lift, &side);
	if (fabsf(lift - cam.lift) > 0.002f || fabsf(side - cam.side) > 0.002f) {
		cam.lift += (lift - cam.lift) * fminf(1, dt * 11);
		cam.side += (side - cam.side) * fminf(1, dt * 11);
		touched();
	} else {
		cam.lift = lift;
		cam.side = side;
	}
	const bool m = sea3d_moving();
	if (was && !m)
		ui_dirty();				// at rest: once more, smoothly
	was = m;
}

void sea3d_came(void)
{
	fresh = true;
	trk.stale = true;
	ui_dirty_page();
}

static void map_show(scr_t *s)
{
	(void)s;
	last_ms = hw_ms();
	drawn_ok = false;
	down_keys = 0;
}

// Nothing of a map that is gone is held on to: the track is given again with the next one, and what was picked was a name of it
static void forgotten(void)
{
	pick.on = false;
	pick.n = NULL;
	at_wreck = -1;
	at_site = 0;
	nshown = 0;
	run.how = RUN_NOT;
	mode = F_NONE;
	fg[0].on = fg[1].on = false;
	job.on = false;
	me.on = follow = card = false;
	seek = true;
	free(trk.p);
	free(trk.fresh);
	free(trk.piece);
	memset(&trk, 0, sizeof(trk));
}

int sea3d_missing(void) { return R ? R->missing : 0; }
bool sea3d_has_me(void) { return me.on; }
bool sea3d_follows(void) { return me.on ? follow : seek; }
void sea3d_follow(bool on)
{
	seek = on;
	if (!me.on || !on) {
		follow = false;
		return;
	}
	pick.on = false;
	card = follow = turn_too = true;
	mine = false;
	soft = 0;
	touched();
}
uint32_t sea3d_prefs(void) { return (uint32_t)show | (uint32_t)hue << 8 | (uint32_t)taller << 16 | 1u << 31; }
void sea3d_prefer(uint32_t p)
{
	if (!(p >> 31))
		return;
	show = (uint8_t)p;
	hue = (p >> 8 & 255) > 2 ? 0 : (int)(p >> 8 & 255);
	const float was = TALL;
	taller = (p >> 16 & 7) > 4 ? 0 : (int)(p >> 16 & 7);
	cam.z *= TALL / was;
	if (R)
		rl_colours(R, hues[hue].ground);
	drawn_ok = false;
}

scr_t scr_sea3d = { .title = "Sea floor in 3D", .ready = map_ready, .draw = map_draw, .tap = map_tap, .touch = map_touch, .tick = map_tick, .show = map_show, .key = map_key,
		    .flags = SCR_PLAIN | SCR_FULL | SCR_ARROWS };
