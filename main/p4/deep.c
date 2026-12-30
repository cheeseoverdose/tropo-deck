// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "deep.h"
#include "p4app.h"
#include "rows.h"
#include "sea3d.h"
#include "squares.h"
#include "tcache.h"
#include "tidecalc.h"
#include "navigate/navigate.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
static void *big(size_t n) { return heap_caps_aligned_alloc(128, (n + 127) & ~(size_t)127, MALLOC_CAP_SPIRAM); }
static size_t room(void) { return heap_caps_get_free_size(MALLOC_CAP_SPIRAM); }
#else
static void *big(size_t n) { return aligned_alloc(128, (n + 127) & ~(size_t)127); }
size_t sim_room = 24u << 20;
static size_t room(void) { return sim_room; }
#endif

#define KEEP	(3u << 20)		// of the PSRAM stays free for everything else
#define FEWEST	64			// squares it can do with
#define ASKED	6			// squares on their way at once: the reader always has the next one, and none that the map has long moved on from
#define PER_DOT	784.0f			// how far off a metre is a dot (sea3d.c: FOCAL)

static rl_t *r;
static uint8_t *scene;
static _Atomic int state = DEEP_OFF;
static const char *why = "";
static char root_[24];
static _Atomic uint32_t cards;		// counts the cards; what is open is of card opened
static uint32_t opened;
static uint32_t up_ms;			// when its page was last up
static bool closing;			// it is to be closed as soon as the reader has finished
static struct { bool is, follow; rl_cam_t cam; } kept;	// where it was looked at from when it was closed

// ---- The squares ----------------------------------------------------------------------------------------------------
// The screens' task asks and the reader answers, through two lists that each have one writer and one reader. A square with its
// survey (probe) is asked for the same way, for a depth's card: which survey a depth is from isn't kept with the squares in memory
typedef struct { rl_slot_t *s; int probe; } ask_t;
typedef struct { ask_t a; int ok; } came_t;
static ask_t asks[16];
static came_t cames[16];
static _Atomic unsigned ask_w, ask_r, came_w, came_r;
static struct { int l, i, j; uint32_t used; enum { P_NONE, P_ASKED, P_HERE, P_EMPTY } is; rl_square_t *q; uint8_t *from; } probe[2];
static uint32_t turn;
static uint32_t hold_ms;		// the card gave nothing: not asked again before then

static void wake_reader(void);

static bool ask(ask_t a)
{
	const unsigned w = atomic_load_explicit(&ask_w, memory_order_relaxed);
	if (w - atomic_load_explicit(&ask_r, memory_order_acquire) >= 16)
		return false;
	asks[w & 15] = a;
	atomic_store_explicit(&ask_w, w + 1, memory_order_release);
	wake_reader();
	return true;
}
static bool answer(void)		// the reader: one of them. False: none is waiting
{
	const unsigned k = atomic_load_explicit(&ask_r, memory_order_relaxed);
	if (k == atomic_load_explicit(&ask_w, memory_order_acquire))
		return false;
	const ask_t a = asks[k & 15];
	const int ok = a.s ? sqs_read(a.s->l, a.s->i, a.s->j, a.s->sq, NULL) : sqs_read(probe[a.probe].l, probe[a.probe].i, probe[a.probe].j, probe[a.probe].q, probe[a.probe].from);
	const unsigned w = atomic_load_explicit(&came_w, memory_order_relaxed);	// (no more can be on their way than there is room for)
	cames[w & 15] = (came_t){ a, ok };
	atomic_store_explicit(&came_w, w + 1, memory_order_release);
	atomic_store_explicit(&ask_r, k + 1, memory_order_release);
	return true;
}

// How high the ground is at a place and which survey says so, from the finest square there is of it on the card. A coarser one, or
// one without its survey, will do until that has been read: the page is drawn again then
static bool ground(float x, float y, float *h, int *kind)
{
	float cx, cy;
	bool best, any = rl_height_of(r, x, y, h, &best);
	sqs_corner(&cx, &cy);
	const float u = x - cx, v = y - cy;
	*kind = S3_SHIP;
	for (int l = 0; l <= RL_TOP; l++) {
		const float cell = (float)(1 << l), side = RL_SIDE * cell;
		const int i = (int)floorf(u / side), j = (int)floorf(v / side);
		if (!sqs_has(l, i, j))
			continue;
		int k = 0;
		while (k < 2 && !(probe[k].is != P_NONE && probe[k].l == l && probe[k].i == i && probe[k].j == j))
			k++;
		if (k == 2) {			// the one of the two that was used longest ago makes room for it
			k = probe[0].used <= probe[1].used ? 0 : 1;
			if (probe[k].is == P_ASKED)
				return any;
			if (!probe[k].q)
				probe[k].q = big(sizeof(rl_square_t));
			if (!probe[k].from)
				probe[k].from = big(RL_W * RL_W);
			if (!probe[k].q || !probe[k].from || (hold_ms && (int32_t)(hw_ms() - hold_ms) < 0))
				return any;
			probe[k].l = l;
			probe[k].i = i;
			probe[k].j = j;
			probe[k].is = P_ASKED;
			if (!ask((ask_t){ NULL, k })) {
				probe[k].is = P_NONE;
				return any;
			}
		}
		probe[k].used = ++turn;
		if (probe[k].is == P_ASKED)
			return any;
		if (probe[k].is == P_EMPTY)
			continue;
		const float a = (u - (float)i * side) / cell, b = ((float)(j + 1) * side - v) / cell;
		const int c = (int)a, d = (int)b, at = d * RL_W + c;
		const uint32_t *const p = probe[k].q->px + at;
		if (!(p[0] & RL_ANY) || !(p[1] & RL_ANY) || !(p[RL_W] & RL_ANY) || !(p[RL_W + 1] & RL_ANY))
			continue;		// (nobody has measured there with that: the next larger one)
		const float s = a - (float)c, t = b - (float)d;
		*h = (rl_metres((int32_t)(p[0] >> 16)) * (1 - s) + rl_metres((int32_t)(p[1] >> 16)) * s) * (1 - t) +
		     (rl_metres((int32_t)(p[RL_W] >> 16)) * (1 - s) + rl_metres((int32_t)(p[RL_W + 1] >> 16)) * s) * t;
		const int from = probe[k].from[at + (t >= 0.5f ? RL_W : 0) + (s >= 0.5f ? 1 : 0)];
		*kind = from == 12 ? S3_LANE : from;
		return true;
	}
	return any;
}

// ---- The second core -------------------------------------------------------------------------------------------------
#ifdef ESP_PLATFORM
static TaskHandle_t reader_h, ground_h;
static SemaphoreHandle_t ground_done;
static struct { rl_t *r; uint16_t *out; int stride; } share;
static void ground_task(void *arg)
{
	(void)arg;
	for (;;) {
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
		rl_work(share.r, 1, share.out, share.stride);
		xSemaphoreGive(ground_done);
	}
}
static void other_core(rl_t *a, uint16_t *out, int stride)
{
	share.r = a;
	share.out = out;
	share.stride = stride;
	xTaskNotifyGive(ground_h);
}
static void finish(rl_t *a, uint16_t *out, int stride)
{
	rl_work(a, 0, out, stride);
	if (ground_h)
		xSemaphoreTake(ground_done, portMAX_DELAY);
}
static void wake_reader(void)
{
	if (reader_h)
		xTaskNotifyGive(reader_h);
}
#else
#define other_core NULL
static void finish(rl_t *a, uint16_t *out, int stride) { rl_work(a, 0, out, stride); }
static void wake_reader(void) { }
#endif

// ---- Opening and closing: the reader's work ---------------------------------------------------------------------------
static uint32_t now(void)
{
	const uint32_t t = app_time();
	return t ? t + 946684800u : 0;	// (from 2000 to 1970)
}
static void no_fix(void)
{
	nav_view_t v;
	ui_toast(!here(&v) ? (G.present ? "Waiting for a GPS fix" : "No GPS found") : "You're off this map");
}
static bool finger(void) { return hw_touch_waiting(); }
// map.c: the sheet of the maps there are; and what else of the radio's is on this one, which draws it with the flat map's own (s3_radio_t)
void map_other(void);
void map_over3d(bool still);
bool map_tapped3d(float x, float y);
int map_card3d(void);
void map_draw_card3d(bool close);
int map_top3d(bool draw, int *wide);
int map_rows3d(mitem_t *it);
void map_row3d(int i);
void map_place3d(int32_t lat, int32_t lon, const char *name, bool go);
static void place(float x, float y, const char *name, bool go)
{
	double lat, lon;
	sea3d_from(x, y, &lat, &lon);
	map_place3d((int32_t)lround(lat * 1e7), (int32_t)lround(lon * 1e7), name, go);
}
static bool keep_prefs;
static void changed(void) { keep_prefs = true; }

// How high the sea is now, from the tides worked out for these (tidecalc.c), each by how near it is: they are all on the open coast. One up a
// harbour or a river has a tide of its own, later and higher or lower
static const char *const coast[] = { "Port Jackson", "Port Charles", "Coromandel Harbour - Whanganui Island", "Huruhi Harbour", "Tryphena - Great Barrier Island",
				     "Slipper Island", "Moturiki Island", "Moutohora Island - Whale Island" };
#define COAST	((int)(sizeof(coast) / sizeof(*coast)))
#define SPAN	(14 * 3600u)
static EXT_BSS struct { int place, n, at; float x, y; tide_turn_t turn[8]; } shore[COAST];
static bool sea(float x, float y, float *h, bool *rising)
{
	static bool found;
	const uint32_t t = app_time();
	if (!t)
		return false;
	for (int k = 0; k < COAST && !found; k++) {
		const tide_place_t *p = tide_place(shore[k].place = tide_find(coast[k]));
		if (p)
			sea3d_spot(p->lat / 1e7, p->lon / 1e7, &shore[k].x, &shore[k].y);
	}
	found = true;
	float sum = 0, all = 0, nearest = 1e30f;
	for (int k = 0; k < COAST; k++) {
		if (shore[k].place < 0)
			continue;
		int i = shore[k].at;			// (between which two of its turns it is now: it is mostly where it was)
		if (i + 1 >= shore[k].n || t < shore[k].turn[i].t || t >= shore[k].turn[i + 1].t) {
			for (int again = 0; again < 2; again++) {
				if (again)
					shore[k].n = tide_turns(shore[k].place, t - SPAN, t + SPAN, shore[k].turn, (int)(sizeof(shore[k].turn) / sizeof(shore[k].turn[0])));
				for (i = 0; i + 1 < shore[k].n && !(t >= shore[k].turn[i].t && t < shore[k].turn[i + 1].t); i++)
					;
				if (i + 1 < shore[k].n)
					break;
			}
			if (i + 1 >= shore[k].n)
				continue;
			shore[k].at = i;
		}
		const tide_turn_t *const a = &shore[k].turn[i];
		const float dx = (x - shore[k].x) / 1000, dy = (y - shore[k].y) / 1000, d = dx * dx + dy * dy + 1, w = 1 / (d * d);
		sum += w;
		all += w * tide_between(a, a + 1, t);
		if (d < nearest) {
			nearest = d;
			*rising = a[1].high;
		}
	}
	if (sum <= 0)
		return false;
	*h = all / sum;
	return true;
}

// A place in metres, for what is drawn again with every picture: sea3d_spot's sums are long ones for a processor that has no doubles. They
// are done once for five by five places all over the map, and what lies between those comes from the polynomial through them, right to a
// few centimetres (test_deep)
#define NODES	5
static struct { int32_t lat, lon; float high, wide, over[NODES], x[NODES][NODES], y[NODES][NODES]; } net;
static const float node[NODES] = { -0.95105652f, -0.58778525f, 0, 0.58778525f, 0.95105652f };
static void net_make(void)
{
	float ring[3] = { 0, 0, 100000 };
	double lat, lon;
	(void)sea3d_ring(scene, S3_FIRST, ring);
	sea3d_from(ring[0], ring[1], &lat, &lon);
	net.lat = (int32_t)lround(lat * 1e7);
	net.lon = (int32_t)lround(lon * 1e7);
	net.high = 1.15f * fabsf(ring[2]) / 110900 * 1e7f;	// half of it, each way
	net.wide = 1.15f * fabsf(ring[2]) / (float)(111300 * cos(lat * 0.017453292519943295)) * 1e7f;
	for (int i = 0; i < NODES; i++) {
		float k = 1;
		for (int j = 0; j < NODES; j++) {
			k *= j == i ? 1 : node[i] - node[j];
			sea3d_spot((net.lat + (double)(node[i] * net.high)) / 1e7, (net.lon + (double)(node[j] * net.wide)) / 1e7, &net.x[i][j], &net.y[i][j]);
		}
		net.over[i] = 1 / k;
	}
}
static void through(float u, float p[NODES])	// how much of each node there is at u
{
	for (int i = 0; i < NODES; i++) {
		float k = net.over[i];
		for (int j = 0; j < NODES; j++)
			k *= j == i ? 1 : u - node[j];
		p[i] = k;
	}
}
bool deep_spot(int32_t lat, int32_t lon, float *x, float *y)	// false: it is off the map
{
	const float u = (float)((int64_t)lat - net.lat) / net.high, v = (float)((int64_t)lon - net.lon) / net.wide;
	float a[NODES], b[NODES], X = 0, Y = 0;
	if (!(fabsf(u) <= 1 && fabsf(v) <= 1))
		return false;
	through(u, a);
	through(v, b);
	for (int i = 0; i < NODES; i++)
		for (int j = 0; j < NODES; j++) {
			X += a[i] * b[j] * net.x[i][j];
			Y += a[i] * b[j] * net.y[i][j];
		}
	*x = X;
	*y = Y;
	return true;
}
static void anywhere(const int32_t at[2], float p[2])	// ... or on it or off it: where somebody is going to
{
	static int32_t was[2];
	static float then[2];
	if (deep_spot(at[0], at[1], &p[0], &p[1]))
		return;
	if (was[0] != at[0] || was[1] != at[1]) {
		memcpy(was, at, sizeof(was));
		sea3d_spot(at[0] / 1e7, at[1] / 1e7, &then[0], &then[1]);
	}
	memcpy(p, then, sizeof(then));
}
bool deep_glass(int32_t lat, int32_t lon, float *x, float *y, bool *behind)
{
	float X, Y;
	return deep_spot(lat, lon, &X, &Y) && sea3d_glass(X, Y, x, y, behind);
}
void deep_stalk(int32_t lat, int32_t lon, uint16_t c)
{
	float x, y;
	if (deep_spot(lat, lon, &x, &y))
		sea3d_stalk(x, y, c);
}
void deep_leg(const int32_t from[2], const int32_t to[2], bool dashed, uint16_t c)
{
	float a[2], b[2];
	if (from)
		anywhere(from, a);
	anywhere(to, b);
	sea3d_leg(from ? a : NULL, b, dashed, c);
}
void deep_depth(int32_t lat, int32_t lon, char *b, size_t n)
{
	float x, y;
	*b = 0;
	if (deep_spot(lat, lon, &x, &y))
		sea3d_depth(x, y, b, n);
}
void deep_near(int32_t lat, int32_t lon)
{
	float x, y;
	if (deep_spot(lat, lon, &x, &y))
		sea3d_near(x, y);
}
void deep_see(const int32_t a[2], const int32_t b[2])
{
	float p[2], q[2];
	anywhere(a, p);
	anywhere(b, q);
	sea3d_see(p[0], p[1], q[0], q[1]);
}
void deep_spot_card(int32_t lat, int32_t lon, const char *name)
{
	float x, y;
	if (deep_spot(lat, lon, &x, &y))
		sea3d_pick(x, y, name);
}
void deep_follow(void)
{
	if (sea3d_has_me())
		sea3d_follow(true);
}
bool deep_covers(int32_t lat, int32_t lon)
{
	float ring[3], x, y;
	if (!deep_there() || !sea3d_ring(sqs_first(), SQS_FIRST, ring))
		return false;
	sea3d_spot(lat / 1e7, lon / 1e7, &x, &y);
	return sea3d_within(ring, x, y);
}

static void take_down(void)
{
	sea3d_end();
	if (r)
		rl_free(r);
	free(r);
	free(scene);
	r = NULL;
	scene = NULL;
	for (int k = 0; k < 2; k++) {
		free(probe[k].q);
		free(probe[k].from);
		memset(&probe[k], 0, sizeof(probe[k]));
	}
	sqs_close();
}
static const char *put_up(void)		// NULL: it is up; else what was the matter
{
	float x, y;
	tc_trim();			// the flat map's tiles make room: they are read again when it is looked at
	if (!sqs_open())
		return "Its list of squares (squares.ix) can't be read";
	const size_t n = sqs_scene(&scene);
	if (!n)
		return "Its file of names and lines (scene.bin) can't be read";
	r = big(sizeof(*r));
	if (!r)
		return "There isn't the memory for it now";
	memset(r, 0, sizeof(*r));		// (it is taken down again if the rest doesn't come: rl_free)
	rows_start();
	const size_t need = 6u << 20;		// (what the page and the drawing want beside the squares)
#ifdef ESP_PLATFORM
	for (int i = 0; i < 20 && room() < KEEP + need + FEWEST * sizeof(rl_square_t); i++)
		vTaskDelay(pdMS_TO_TICKS(100));	// what had it until now, the camera or the browser, may be about to give it back
#endif
	const size_t free_ = room();
	size_t many = free_ > KEEP + need ? (free_ - KEEP - need) / sizeof(rl_square_t) : 0;
	many = many > RL_SLOTS ? RL_SLOTS : many;
	if (many < FEWEST || !rl_init(r, (int)many, big, big))
		return "There isn't the memory for it now";
	static rl_share_t both;			// (in the chip's own memory, as whatever both cores count up at once should be: r isn't)
	r->share = &both;
	sqs_corner(&x, &y);
	rl_scene(r, x, y);
	for (int k = 0; k < sqs_count(); k++) {
		int l, i, j;
		sqs_key(k, &l, &i, &j);
		rl_has(r, l, i, j, true);
	}
	s3_radio = (s3_radio_t){ .ground = ground, .now = now, .no_fix = no_fix, .start = other_core, .finish = finish, .waiting = finger, .other = map_other, .changed = changed,
				.sea = sea, .over = map_over3d, .tapped = map_tapped3d, .card = map_card3d, .draw_card = map_draw_card3d, .top = map_top3d,
				.rows = map_rows3d, .row = map_row3d, .place = place };
#ifdef ESP_PLATFORM
	if (!ground_h)
		s3_radio.start = NULL;	// (then one core draws all of it)
#endif
	if (!sea3d_start(r, scene, n))
		return "Its file of names and lines (scene.bin) is of another kind";
	net_make();
	uint32_t p;
	if (hw_kv_get("sea3d", &p, sizeof(p)))
		sea3d_prefer(p);
	return NULL;
}
// One turn of the reader. False: there is nothing to do until it is woken
static bool step(void)
{
	const int s = atomic_load(&state);
	if (s == DEEP_OPENING) {
		opened = atomic_load(&cards);
		atomic_store(&ask_r, atomic_load(&ask_w));
		atomic_store(&came_r, atomic_load(&came_w));
		hold_ms = 0;
		why = put_up();
		if (why)
			take_down();
		atomic_store(&state, why ? DEEP_FAILED : DEEP_ON);
		return true;
	}
	return s == DEEP_ON && answer();
}
#ifdef ESP_PLATFORM
static void reader_task(void *arg)
{
	(void)arg;
	for (;;)
		if (!step())
			ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
}
static bool tasks(void)			// they are made when it is first looked at, and stay
{
	if (!ground_done)
		ground_done = xSemaphoreCreateBinary();
	if (!ground_h && ground_done && xTaskCreatePinnedToCore(ground_task, "ground", 4096, NULL, 2, &ground_h, 1) != pdPASS)
		ground_h = NULL;
	if (!reader_h && xTaskCreatePinnedToCoreWithCaps(reader_task, "squares", 6144, NULL, 3, &reader_h, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
		reader_h = NULL;
	return reader_h != NULL;
}
#else
static bool tasks(void) { return true; }
#endif

void deep_look(const char *root)
{
	snprintf(root_, sizeof(root_), "%s", root ? root : "");
	sqs_look(root);
	atomic_fetch_add(&cards, 1);
}
bool deep_there(void) { return sqs_there(); }
const char *deep_info(void) { return sqs_info(); }
int deep_state(void) { return atomic_load(&state); }
const char *deep_why(void) { return why ? why : ""; }

// Its memory is given back, unless the reader has something of it in its hands. False: not yet
static bool shut(void)
{
	if (atomic_load(&ask_r) != atomic_load(&ask_w))
		return false;
	kept.is = true;
	kept.cam = *sea3d_where();
	kept.follow = sea3d_follows();
	take_down();
	atomic_store(&state, DEEP_OFF);
	return true;
}
void deep_open(void)
{
	const int s = atomic_load(&state);
	closing = false;
	if (s == DEEP_ON && opened != atomic_load(&cards))	// another card, or the same one back in
		shut();
	if (atomic_load(&state) != DEEP_OFF && !(s == DEEP_FAILED && opened != atomic_load(&cards)))
		return;
	if (!deep_there()) {
		why = "It isn't on the card: it goes in maps/sea3d";
		atomic_store(&state, DEEP_FAILED);
		opened = atomic_load(&cards);
		return;
	}
	if (!tasks()) {
		why = "There isn't the memory for it now";
		atomic_store(&state, DEEP_FAILED);
		return;
	}
	atomic_store(&state, DEEP_OPENING);
	wake_reader();
}
void deep_close(void)
{
	if (atomic_load(&state) == DEEP_FAILED)
		atomic_store(&state, DEEP_OFF);
	closing = atomic_load(&state) == DEEP_OPENING || (atomic_load(&state) == DEEP_ON && !shut());
}
void deep_poll(void)
{
	if (closing || (atomic_load(&state) == DEEP_ON && hw_ms() - up_ms > (ui_app_now() == &app_maps ? 120000u : 3000u)))
		deep_close();
}

// ---- Where you are, and where you've been -------------------------------------------------------------------------------
// A point of the track in metres. The real sums are long ones for a processor that has no doubles, and there are thousands of points:
// so they are done for a place every kilometre, with which way north and east go there, and the points round it by those
static void quick(int32_t lat, int32_t lon, float *x, float *y)
{
	static int32_t la, lo;
	static float X, Y, nx, ny, ex, ey;
	if ((!la && !lo) || abs(lat - la) > 90000 || abs(lon - lo) > 110000) {
		float a, b;
		la = lat;
		lo = lon;
		sea3d_spot(la / 1e7, lo / 1e7, &X, &Y);
		sea3d_spot((la + 40000) / 1e7, lo / 1e7, &a, &b);
		nx = (a - X) / 40000;
		ny = (b - Y) / 40000;
		sea3d_spot(la / 1e7, (lo + 40000) / 1e7, &a, &b);
		ex = (a - X) / 40000;
		ey = (b - Y) / 40000;
	}
	const float n = (float)(lat - la), e = (float)(lon - lo);
	*x = X + n * nx + e * ex;
	*y = Y + n * ny + e * ey;
}

#define TRACK	4096			// points: the newest, as on the flat map
#define GUESTS	20000
static float *txy;
static uint8_t *tstart;
static int tn;
static bool track_ok;
static nav_track_at_t track_at;
static bool take(const nav_point_t *p, void *c)	// they come newest first
{
	(void)c;
	if (tn >= TRACK)
		return false;
	tn++;
	quick(p->lat, p->lon, &txy[2 * (TRACK - tn)], &txy[2 * (TRACK - tn) + 1]);
	tstart[TRACK - tn] = p->seg_start;
	return true;
}
static bool more(const nav_point_t *p, const nav_track_at_t *at, void *c)
{
	(void)c;
	(void)at;
	float x, y;
	quick(p->lat, p->lon, &x, &y);
	sea3d_track_add(x, y, p->seg_start);
	return true;
}
static void track(bool all)
{
	nav_track_at_t oldest;
	bool from_oldest = false;
	if (!all && track_ok) {
		const nav_track_at_t from = track_at;
		nav_track_at_t end = from;
		app_lock();
		navigate_track_after(&from, 64, &from_oldest, &end, more, NULL);
		app_unlock();
		if (!from_oldest) {
			track_at = end;
			return;
		}
	}
	int nd;				// a day of a DM-32UV's that is on the map, before this radio's own: what is added goes after that
	const dm_pt_t *d = map_day(&nd);
	nd = nd < GUESTS ? nd : GUESTS;
	float *xy = big((size_t)(nd + TRACK) * 2 * sizeof(*txy));
	uint8_t *start = big((size_t)(nd + TRACK));
	tn = 0;
	if (xy && start) {
		txy = xy + 2 * nd;
		tstart = start + nd;
		app_lock();
		navigate_track_each(TRACK, take, NULL);
		track_ok = navigate_track_ends(&oldest, &track_at);
		app_unlock();
		const int from = TRACK - tn;
		for (int i = 0; i < nd; i++) {
			quick(d[i].lat, d[i].lon, &xy[2 * (from + i)], &xy[2 * (from + i) + 1]);
			start[from + i] = d[i].seg || !i;
		}
		if (tn && nd)
			tstart[from] = 1;
		sea3d_track(xy + 2 * from, start + from, nd + tn);
	}
	free(xy);
	free(start);
}

// There is something of the map at that place: it can be looked at, and a square with cells of 32 m or finer has it (the larger ones go on
// over ground that has nothing in it)
static bool known(float x, float y)
{
	float cx, cy;
	sqs_corner(&cx, &cy);
	if (!sea3d_covers(x, y))
		return false;
	for (int l = 5; l >= 0; l--) {
		const float side = (float)(RL_SIDE << l);
		if (sqs_has(l, (int)floorf((x - cx) / side), (int)floorf((y - cy) / side)))
			return true;
	}
	return false;
}
static bool fresh_page;			// it knows of no fix yet
static void where(void)
{
	static uint32_t ms, serial;
	nav_view_t v;
	const bool fix = here(&v);
	if (v.fix_ms != ms || (!fix && sea3d_has_me()) || fresh_page) {	// a fix that hasn't been seen, or there is none any more
		ms = v.fix_ms;
		fresh_page = false;
		float x = 0, y = 0;
		if (fix)
			sea3d_spot(v.pos.lat / 1e7, v.pos.lon / 1e7, &x, &y);
		const bool on = fix && known(x, y);
		float deg = v.pos.course <= 359 ? (float)v.pos.course : 0;
		if (!v.moving)
			p4_heading(&deg);	// (standing still: the way the radio points, if its compass is set)
		sea3d_me(on, v.pos.lat / 1e7, v.pos.lon / 1e7, deg * 0.017453293f, v.pos.speed_kmh < 2000 ? (float)v.pos.speed_kmh / 1.852f : 0, v.moving);
	}
	if (v.serial != serial) {
		serial = v.serial;
		track(false);
	}
}

void deep_show(void)
{
	if (atomic_load(&state) == DEEP_ON)
		track(true);
}

void deep_tick(void)
{
	static int was = DEEP_OFF;
	static bool back;
	up_ms = hw_ms();
	deep_open();			// (it may have been closed for something that wanted its memory, or the card changed)
#ifndef ESP_PLATFORM
	for (int k = 0; k < 8 && step(); k++)
		;			// (on a computer there is no other task: a few squares each time round)
#endif
	const int s = atomic_load(&state);
	if (s != was) {
		was = s;
		fresh_page = true;
		back = kept.is;
		if (s == DEEP_ON)
			track(true);
		ui_dirty();
	}
	if (s != DEEP_ON)
		return;
	unsigned k = atomic_load_explicit(&came_r, memory_order_relaxed);
	while (k != atomic_load_explicit(&came_w, memory_order_acquire)) {
		const came_t c = cames[k & 15];
		atomic_store_explicit(&came_r, ++k, memory_order_release);
		if (c.a.s) {
			if (!c.ok)
				rl_has(r, c.a.s->l, c.a.s->i, c.a.s->j, false);
			rl_came(r, c.a.s, c.ok > 0);
		} else {
			probe[c.a.probe].is = c.ok > 0 ? P_HERE : c.ok ? P_NONE : P_EMPTY;
		}
		if (c.ok < 0)
			hold_ms = ms_mark(hw_ms() + 1000u);	// the card gave nothing: in a second
		else if (c.a.s)
			sea3d_came();
		else
			ui_dirty_page();
	}
	if (hold_ms && (int32_t)(hw_ms() - hold_ms) >= 0) {
		hold_ms = 0;
		ui_dirty_page();
	}
	while (!hold_ms && atomic_load(&ask_w) - k < ASKED) {
		rl_slot_t *const q = rl_wanted(r);
		if (!q)
			break;
		if (!ask((ask_t){ q, 0 })) {
			rl_came(r, q, false);
			break;
		}
	}
	where();
	if (back) {				// it is open again: at the place it was closed at
		back = false;
		sea3d_follow(kept.follow);
		if (!sea3d_has_me() || !sea3d_follows())
			sea3d_cam(&kept.cam);
	}
	if (keep_prefs) {
		const uint32_t p = sea3d_prefs();
		keep_prefs = false;
		hw_kv_set("sea3d", &p, sizeof(p));
	}
}

// ---- To the flat map's place, and back ------------------------------------------------------------------------------------
bool deep_go(int32_t lat, int32_t lon, float m_per_dot, bool follow)
{
	float x, y;
	if (atomic_load(&state) != DEEP_ON)
		return false;
	if (follow && sea3d_has_me()) {
		sea3d_follow(true);
		return true;
	}
	sea3d_spot(lat / 1e7, lon / 1e7, &x, &y);
	if (!known(x, y))
		return false;
	const rl_cam_t c = { x, y, -60, m_per_dot * PER_DOT, 0, 0.8f, 0, 0 };
	sea3d_follow(follow);
	sea3d_cam(&c);
	return true;
}
bool deep_at(int32_t *lat, int32_t *lon, float *m_per_dot, bool *follow)
{
	double la, lo;
	if (atomic_load(&state) != DEEP_ON)
		return false;
	const rl_cam_t *c = sea3d_where();
	sea3d_from(c->x, c->y, &la, &lo);
	*lat = (int32_t)lround(la * 1e7);
	*lon = (int32_t)lround(lo * 1e7);
	*m_per_dot = c->dist / PER_DOT;
	*follow = sea3d_follows();
	return true;
}
