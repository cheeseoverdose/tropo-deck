// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Star fix: where the P4 is, by the stars. It lies on its back; its camera looks for some seconds, its tilt sensor says meanwhile which way is down, and
// it says when it wants to be turned, or lifted at one end. What comes of that is worked out in starfix.c. No position of the GPS's comes into it. It goes
// as it does in Tropo Tab (its web/tab-star.js), and has the same words.
//
// Everything here is for the screens' task, but star_work: that is what takes seconds (stars found and named, the place, the card), and it is
// done by the task that writes the photos. One job at a time.
#include "p4app.h"
#include "../inbox.h"
#include "jpgenc.h"
#include "json.h"
#include "navigate/nav_nz.h"
#include "picture.h"
#include "starfix.h"
#include "webnet.h"
#include "webtask.h"
#include "wifi.h"
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

#define UNIX_2000 946684800.0
#define RAD 0.017453292519943295

// ---- What each level takes -------------------------------------------------------------------------------------------
// turn: how far round from the photo before it; lift: which edge has something under it. good: sure enough within so many km (19 times of 20): 99 of 100
// made-up nights are, by that many photos
enum { FLAT, TOP, SIDE };
typedef struct { int16_t turn; uint8_t lift; } step_t;
enum { LOW, MEDIUM, HIGH, SUPER, LEVELS };
static const struct {
	const char *name, *says;
	uint8_t looks, n;
	float good;
	step_t s[12];
} level[LEVELS] = {
	{ "Low", "2 photos, 1 minute: 2 km", 4, 2, 3.5f, { { 0, FLAT }, { 180, FLAT } } },
	{ "Medium", "4 photos, 2 minutes: 1.2 km", 4, 4, 2.5f, { { 0, FLAT }, { 90, FLAT }, { 90, FLAT }, { 90, FLAT } } },
	{ "High", "6 photos, 3 minutes: 1 km", 5, 6, 2.2f,
	  { { 0, FLAT }, { 90, FLAT }, { 90, FLAT }, { 90, FLAT }, { 90, TOP }, { 90, SIDE } } },
	{ "Super high", "12 photos, 6 minutes: 0.5 km", 6, 12, 1.3f,
	  { { 0, FLAT }, { 90, FLAT }, { 90, FLAT }, { 90, FLAT }, { 90, TOP }, { 90, TOP }, { 90, SIDE }, { 90, SIDE }, { 90, FLAT }, { 90, FLAT }, { 90, FLAT }, { 90, FLAT } } },
};
#define EXTRA	4			// so many more photos are asked for at the most, for those that were no good or when it isn't sure enough
#define LINES	SKY_LONGEST		// a look's length: just under two seconds, as long as the chip has it. The sky turns a third of a dot in that
#define GAIN	8			// ... and how much it is amplified: a step is then finer than the chip's own noise
static const struct { double lat, lon; const char *name; } made_up = { -36.8333, 175.7, "Whitianga" };	// whose sky a practice has

// ---- What is kept ----------------------------------------------------------------------------------------------------
#define CFG_VERSION 1
static struct {
	uint8_t version, level, quiet;
	uint8_t way, way_sure;		// how the camera's picture lies in the P4, in quarter turns, and whether the stars have shown that
	uint8_t chip;			// the tilt sensor has been measured against the stars:
	uint8_t late_known;
	uint8_t mirrored;		// ... its left and right are changed round
	float f, k1;			// how long the lens is, in dots, and how it bends. 0: not known yet
	float gain[4], sd[4];
	uint32_t chip_t;		// ... when: seconds since 2000
	int32_t late_ms;		// how far behind the time is that the GPS sets: what it says takes a while to come
} cfg;
static void cfg_save(void)
{
	cfg.version = CFG_VERSION;
	hw_kv_set("starfix", &cfg, sizeof(cfg));
}
static void cfg_load(void)
{
	static bool done;
	if (done)
		return;
	done = true;
	if (!hw_kv_get("starfix", &cfg, sizeof(cfg)) || cfg.version != CFG_VERSION || cfg.level >= LEVELS)
		cfg = (typeof(cfg)){ .level = MEDIUM, .late_ms = 500 };
	bool ok = cfg.f >= 0 && cfg.f < 10000 && fabsf(cfg.k1) < 1 && cfg.way < 4 && cfg.mirrored < 2;
	for (int i = 0; i < 4; i++)
		ok = ok && fabsf(cfg.gain[i]) < 0.2f && cfg.sd[i] >= 0 && cfg.sd[i] < 1;
	if (!ok) {
		cfg.f = 0;
		cfg.way = cfg.way_sure = cfg.chip = 0;
	}
}

// ---- The time --------------------------------------------------------------------------------------------------------
// nobody has said it; the clock chip's, some seconds out; the P4's own clock, as its GPS or a phone set it; the clock on a socket's, as the internet's set it; one
// of the internet's clocks
enum { BY_NOBODY, BY_CHIP, BY_ITSELF, BY_FINE, BY_NET };
typedef struct { uint8_t by; double ms; uint32_t at; float within; } clk_t;	// ms: unix time at hw_ms() == at. within: right to so many ms, where that is reckoned (BY_FINE)

// The clock on a socket beside the header (p4.h, hw_fine): a DS3231, which keeps the time with the P4 off, and is a fifth of a second out after a day where the P4's
// own chips are a second or two. The internet's clock sets it, whenever that has answered and the clock hasn't been set for a day. Just before, how far out it has
// got in that time says how fast it runs, and that is taken off from then on
#define FC_VERSION	1
#define FC_DAY		86400.0
#define FC_LOOSE	5.0		// parts in a million that it may run fast or slow by, until it has been measured: what the worse kind of the chip is sold as,
#define FC_KNOWN	2.0		// ... and after: what warmth and cold still do to the better kind
#define FC_SLOW_MS	400u		// an answer of the internet's clock that took longer than this doesn't set it: it may be out by half of that
#define P4_PPM		20.0		// the P4's own count of milliseconds: a second or two a day
static struct {
	uint8_t version;
	uint8_t known;			// how fast it runs has been measured:
	int16_t ppm100;			// ... hundredths of a part in a million. Above 0: it gains
	uint16_t wob100;		// ... and how far that was from what was measured the time before
	uint16_t set_ms;		// how closely it was set: to so many ms
	uint32_t set;			// when it was set: seconds since 2000. 0: it hasn't been
	int32_t out_ms;			// how far ahead it was when it was last compared with the internet's clock,
	uint32_t out_after;		// ... so many seconds after it had been set. 0: it hasn't been compared
} fc;
static void fc_save(void)
{
	fc.version = FC_VERSION;
	hw_kv_set("starclock", &fc, sizeof(fc));
}
static void fc_load(void)
{
	static bool done;
	if (done)
		return;
	done = true;
	if (!hw_kv_get("starclock", &fc, sizeof(fc)) || fc.version != FC_VERSION)
		fc = (typeof(fc)){ 0 };
}
// What it says, with how fast it runs taken off: the time at hw_ms() == *at, and how far out that may be, ms. False: there is none, or the internet's clock hasn't set it
static bool fine_time(double *ms, uint32_t *at, double *within)
{
	hw_fine_t f;
	fc_load();
	hw_fine(&f);
	if (!f.there || !f.has || !fc.set)
		return false;
	const double since = (double)f.unix_ms / 1000 - UNIX_2000 - fc.set;	// seconds since it was set, by itself
	if (since < -5)				// (a time before that: it isn't the clock that was set)
		return false;
	*ms = (double)f.unix_ms - (fc.known ? since * fc.ppm100 / 1e5 : 0);
	*at = f.at;
	*within = fc.set_ms + f.about_ms + fmax(0, since) * (fc.known ? fmax(FC_KNOWN, fc.wob100 / 100.0) : FC_LOOSE) / 1000 + (double)(uint32_t)(hw_ms() - f.at) * P4_PPM / 1e6;
	return true;
}
static void fine_poll(void)			// from the main loop
{
	static uint32_t asked_ms, used_at, set_ms, set_took;
	static uint16_t sets;
	static bool used, setting;
	hw_fine_t f;
	uint64_t net;
	uint32_t at;
	hw_fine(&f);
	if (!f.there) {
		setting = false;
		return;
	}
	fc_load();
	const uint32_t now = hw_ms();
	if (f.sets != sets) {			// it has been set, and says what it was told: mostly a second or two after that was asked, later when it had to wait
		sets = f.sets;
		setting = false;
		if (f.has) {
			fc.set = (uint32_t)((double)f.unix_ms / 1000 - UNIX_2000);
			// (to half of what the internet's answer took, and what the P4's own count has drifted since that came)
			fc.set_ms = (uint16_t)fmin(60000, set_took / 2 + 10 + (double)(uint32_t)(now - set_ms) * P4_PPM / 1e6);
			fc_save();
			ui_dirty();
		}
	}
	if (setting) {
		if (now - set_ms <= 8000u)
			return;
		setting = false;		// it hasn't taken it so far: it may yet (above), and at the internet's next answer it is told again
	}
	if (!f.has && !f.lost)			// it is being read, as when the P4 has just been switched on: nothing is known of it for a moment
		return;
	if (f.lost && fc.set) {			// it has lost the time, so it was without its battery, or it is another one: nothing is known of it
		fc = (typeof(fc)){ 0 };
		fc_save();
		ui_dirty();
	}
	if (net_clock(&net, &at) && (!used || at != used_at) && now - at < 15000u) {	// the internet's clock has just answered
		const uint32_t took = net_clock_took();
		const double t = (double)net + (double)(uint32_t)(now - at);	// the time now, by it
		double since = 0;
		bool its = false;		// it is still the clock that was set, and goes as such a clock may
		used = true;
		used_at = at;
		if (took > FC_SLOW_MS)
			return;
		if (f.has && fc.set) {
			const double out = (double)f.unix_ms + (double)(uint32_t)(now - f.at) - t;
			since = t / 1000 - UNIX_2000 - fc.set;
			its = since > 0 && fabs(out) < 300 + since * 50 / 1000;
			if (its) {
				fc.out_ms = (int32_t)lround(out);
				fc.out_after = (uint32_t)since;
				if (since >= FC_DAY) {
					const double ppm = out / since * 1000;
					fc.wob100 = fc.known ? (uint16_t)fmin(60000, fabs(ppm * 100 - fc.ppm100)) : 0;
					fc.ppm100 = (int16_t)lround(ppm * 100);
					fc.known = 1;
				}
			} else {		// it isn't: nothing is known of it, and it isn't gone by until it has been set again
				fc = (typeof(fc)){ 0 };
			}
			fc_save();
			ui_dirty();
		}
		if (!its || since >= FC_DAY) {
			hw_fine_set(net, at);
			setting = true;
			set_ms = now;
			set_took = took;
		}
		return;
	}
	// it wants setting, and the internet is there to ask: every ten minutes, until that has answered
	if ((f.lost || !fc.set || (double)f.unix_ms / 1000 - UNIX_2000 - fc.set >= FC_DAY) && net_up() && (!asked_ms || now - asked_ms > 600000u)) {
		asked_ms = ms_mark(now);
		net_clock_ask();
	}
}

static clk_t the_time(void)
{
	uint64_t net;
	uint32_t at, t, ms, fat = 0;
	double fms = 0, fin = 0;
	const bool has = net_clock(&net, &at), own = app_time_ms(&t, &ms), fine = fine_time(&fms, &fat, &fin);
	// (a day after it was asked the internet's clock is a second or two behind or ahead, by the P4's crystal)
	if (has && (!own || hw_ms() - at < 43200000u)) {
		// ... and the clock on the socket isn't: it is gone by as soon as it is the closer of the two, which is some ten minutes after it was set
		if (fine && fin < net_clock_took() / 2 + 10 + (double)(uint32_t)(hw_ms() - at) * P4_PPM / 1e6)
			return (clk_t){ BY_FINE, fms, fat, (float)fin };
		return (clk_t){ BY_NET, (double)net, at, 0 };
	}
	if (fine && (!own || fin < 500))	// (the GPS's or a phone's is right to half a second)
		return (clk_t){ BY_FINE, fms, fat, (float)fin };
	at = hw_ms();
	if (own)
		return (clk_t){ BY_ITSELF, (UNIX_2000 + (double)t) * 1000 + (double)ms + (G.present && G.last_ms ? (double)cfg.late_ms : 0), at, 0 };
	return (clk_t){ app_time() ? BY_CHIP : BY_NOBODY, (UNIX_2000 + (double)app_time()) * 1000 + 500, at, 0 };
}
static double unix_of(const clk_t *c, uint32_t at, double after) { return c->ms + (double)(int32_t)(at - c->at) + after; }

static void late_check(void)			// with both there, how late the GPS's time is shows
{
	uint64_t net;
	uint32_t at, t, ms;
	if (!net_clock(&net, &at) || !G.fix || hw_ms() - at > 3600000u || !app_time_ms(&t, &ms))
		return;
	const double behind = (double)net + (double)(int32_t)(hw_ms() - at) - (UNIX_2000 + (double)t) * 1000 - (double)ms;
	if (behind > -200 && behind < 1800 && (!cfg.late_known || fabs(behind - cfg.late_ms) > 150)) {
		cfg.late_ms = (int32_t)behind;
		cfg.late_known = 1;
		cfg_save();
	}
}

// ---- One photo of a fix, and the fix ---------------------------------------------------------------------------------
typedef struct {
	star_shot_t s;			// its stars, what the tilt sensor said, and when
	star_dot_t all[STAR_DOTS];	// every dot that was found in it
	star_seen_t seen;
	hw_sky_t look;
	int n, nall;			// which one it was; how many dots
	int lines;
	uint8_t lift, gain;
	volatile bool done;		// its stars have been looked for
	float jump;			// how far the tilt sensor went from its average while the camera looked, mg
	uint32_t readings, took[2];	// ... how many of its readings; how long finding took, and naming
	double felt[3];			// (in a practice s.felt is made up)
} snap_t;
typedef struct { step_t s; bool stay, kept, flat; char why[80]; } todo_t;

enum { ST_NONE, ST_ROOM, ST_CAM, ST_CLOCK, ST_LIGHT, ST_SETTLE, ST_HOLD, ST_DARK, ST_LOOK, ST_FIRST, ST_LAST, ST_AGAIN, ST_PLACE, ST_KEEP, ST_FAILED };
static struct {
	uint8_t st, lv;
	bool practice, first, unsure, lifted, enough, dark, faulty, learned, kept;
	uint32_t since, nag_ms, day;	// since: this state; day: when it began, for its file's name (seconds since 2000)
	char said[2][160];		// what is on the page, large and small
	char wrong[200];		// what went wrong
	uint16_t *sum;
	star_finder_t *finder;
	FILE *map[2];
	star_lean_t lean[STAR_MAPS];
	todo_t todo[LEVELS * 8], now, was;
	int ntodo, extra;
	int tries, knocks;		// at the first photo, for want of stars; how often it was moved one time after another
	snap_t *p[STAR_SHOTS + 2], *lost[6], *at;	// those that count; some of those that don't; the one that is being taken
	int np, nlost, next;
	int looks, lines, gain;		// how the camera is set
	double round, f, k1;		// (a practice's: which way it lies); how long the lens is, 0: not known yet; and how it bends
	int mirrored;			// below 0: not known yet
	int way;
	bool under;			// the tilt sensor is face down in it
	int nflat;			// how it lay flat, each time: which way its slope went, in degrees
	double flat[STAR_SHOTS + 2][2];
	float still;			// the quietest it has been, mg
	int lit;			// tries at what a practice's camera sees by day
	star_fix_t fix;
	star_reading_t before[8], both;	// other readings at the same spot; and the average of all
	int nbefore;
	double within;
	clk_t clock;
} b;

// ---- For the files' task ----------------------------------------------------------------------------------------------
enum { J_NONE, J_READY, J_NAME, J_AGAIN, J_PLACE, J_KEEP, J_LIST, J_OPEN, J_DROP, J_LOOK };
static struct {
	volatile uint8_t what;
	volatile bool done, stop, ok;
	snap_t *p;			// J_NAME
	bool with_picture;		// ... which is kept as well
	double ms;			// J_READY: about now
	char name[40];			// J_OPEN, J_DROP: which
} job;
static bool job_go(int what)
{
	if (job.what != J_NONE)
		return false;
	job.done = job.stop = job.ok = false;
	job.what = (uint8_t)what;
	photo_poke();
	return true;
}
static bool job_over(int what)			// it was that, and it is done: another can be asked for
{
	if (job.what != what || !job.done)
		return false;
	job.what = J_NONE;
	return true;
}
static bool job_waits(void)			// one that a fix waits for: the others are only looked at
{
	return job.what >= J_READY && job.what <= J_KEEP;
}
static bool stopped(void)			// asked over and over by what takes long: a moment for whatever waits beneath it, now and then
{
#ifdef ESP_PLATFORM
	static uint32_t t;
	if (hw_ms() - t > 1000u) {
		vTaskDelay(1);
		t = hw_ms();
	}
#endif
	return job.stop;
}

#define NZ_MAP	"new-zealand.lean"
#define ALL_MAP	"world.lean"
static bool map_path(char *p, size_t n, const char *name, bool make)
{
	if (!hw_sd_ok())
		return false;
	if (make && snprintf(p, n, "%s/maps", hw_sd_root()) < (int)n)
		mkdir(p, 0775);
	return snprintf(p, n, "%s/maps/%s", hw_sd_root(), name) < (int)n;
}
static bool from_file(const star_lean_t *m, uint32_t at, void *to, uint32_t n)
{
	FILE *f = (FILE *)m->ctx;
	return f && fseek(f, (long)at, SEEK_SET) == 0 && fread(to, 1, n, f) == n;
}
static bool stars_dir(char *p, size_t n, bool make)	// beside the photos: on the card, or in the P4's own flash without one
{
	const char *root = hw_sd_ok() ? hw_sd_root() : hw_flash_root();
	const bool ok = root && snprintf(p, n, "%s/stars", root) < (int)n;
	if (ok && make)
		mkdir(p, 0775);
	return ok;
}

static void maps_close(void)
{
	star_lean_use(NULL, 0);
	for (int i = 0; i < 2; i++) {
		if (b.map[i])
			fclose(b.map[i]);
		b.map[i] = NULL;
	}
	star_lean_home_done();
}
static void maps_open(void)			// the finest first: LINZ's on the card, or what of it is in here; and the whole world's on the card
{
	char p[160];
	int n = 0;
	maps_close();
	for (int k = 0; k < 3; k++) {
		star_lean_t *m = &b.lean[n];
		if (k == 1) {
			n += n ? 0 : star_lean_home(m);
			continue;
		}
		FILE *f = map_path(p, sizeof(p), k ? ALL_MAP : NZ_MAP, false) ? fopen(p, "rb") : NULL;
		*m = (star_lean_t){ .read = from_file, .ctx = f };
		if (f && star_lean_open(m)) {
			b.map[k / 2] = f;
			n++;
		} else if (f) {
			fclose(f);
		}
	}
	star_lean_use(b.lean, n);
}

// ---- The stars in a photo
static bool near(const star_dot_t *p, const star_dot_t *q) { return fabsf(p->x - q->x) < 2.2f && fabsf(p->y - q->y) < 2.2f; }
// What stays at the same spot of the picture while the P4 is turned is a fault of the camera's chip, not a star
static bool is_fault(const snap_t *me, const star_dot_t *d)
{
	int all = 0, same = 0;
	for (int i = 0; i < b.np; i++) {
		const snap_t *p = b.p[i];
		if (p == me || !p->done)
			continue;
		all++;
		for (int k = 0; k < p->nall; k++)
			if (near(&p->all[k], d)) {
				same++;
				break;
			}
	}
	return all && 2 * same >= all && same > 0;
}

// Names them. without: those that are faults are left out. anew: what is known of the lens is forgotten. False: nothing was left out, so there is no more to
// try. What is there is found in a second or two, and in some seconds while the lens isn't known: within 5,000 tries on 449 of 450 made-up nights. A search
// that finds nothing would go on for hours
static bool name(snap_t *p, bool without, bool anew)
{
	star_dot_t d[STAR_DOTS];
	uint8_t from[STAR_DOTS];
	int n = 0;
	for (int i = 0; i < p->nall; i++)
		if (!without || !is_fault(p, &p->all[i])) {
			from[n] = (uint8_t)i;
			d[n++] = p->all[i];
		}
	if (without && !anew && n == p->nall)
		return false;
	const bool known = b.f > 0 && !anew;
	const star_guess_t g = known ? (star_guess_t){ b.f, b.k1, 1, (int8_t)b.mirrored } : (star_guess_t){ 1250, 0, 28, (int8_t)(anew ? -1 : b.mirrored) };
	star_identify(d, n, SKY_W, SKY_H, b.finder, &g, known ? 20000 : 45000, hw_ms, stopped, &p->s.s);
	if (p->s.s.how == STAR_OK) {
		b.f = p->s.s.lens.f;
		b.k1 = p->s.s.lens.k1;
		b.mirrored = p->s.s.mirrored;
		for (int i = 0; i < p->s.s.n; i++)
			p->s.s.p[i].i = from[p->s.s.p[i].i];
	}
	return true;
}

// A photo's place among the files: its fix's, and its number
static void stamp(char *t, size_t n, uint32_t at)
{
	const time_t when = (time_t)(UNIX_2000 + (double)at) + (time_t)nav_nz_utc_q(at) * 900;
	struct tm m;
	gmtime_r(&when, &m);
	snprintf(t, n, "%04d-%02d-%02d %02d%02d%02d", m.tm_year + 1900, m.tm_mon + 1, m.tm_mday, m.tm_hour, m.tm_min, m.tm_sec);
}

#define SMALL_W 960
#define SMALL_H 540
typedef struct { const uint16_t *sum; float level, by; FILE *to; } shrink_t;
static void small_rows(void *ctx, int y, int n, uint8_t *rgb)	// four dots, one of blue, two of green and one of red, are one of it: gray, and the faint made brighter
{
	const shrink_t *k = ctx;
	for (int j = y; j < y + n; j++) {
		const uint16_t *a = k->sum + 2 * j * SKY_W, *c = a + SKY_W;
		for (int x = 0; x < SMALL_W; x++, a += 2, c += 2, rgb += 3) {
			const float v = ((float)(a[0] + a[1] + c[0] + c[1]) * 0.25f - k->level) * k->by;
			rgb[0] = rgb[1] = rgb[2] = v <= 0 ? 16 : v >= 1 ? 255 : (uint8_t)(16 + 239 * sqrtf(v));
		}
	}
}
static bool to_file(void *ctx, const uint8_t *d, size_t n) { return fwrite(d, 1, n, ((const shrink_t *)ctx)->to) == n; }
static void keep_picture(const snap_t *p)	// before the stars are looked for: that is done in the picture itself
{
	char dir[120], path[200], t[32];
	if (!hw_sd_ok() || !stars_dir(dir, sizeof(dir), true))
		return;
	double sum = 0;
	int n = 0;
	for (size_t i = 0; i < SKY_W * SKY_H; i += 1009, n++)
		sum += b.sum[i];
	stamp(t, sizeof(t), b.day);
	snprintf(path, sizeof(path), "%s/%s-%d.jpg", dir, t, p->n);
	FILE *f = fopen(path, "wb");
	shrink_t k = { b.sum, (float)(sum / n), 1.0f / (0.12f * (float)(SKY_FULL * p->look.looks)), f };
	const bool ok = f && jpg_encode(&(jpg_enc_t){ .w = SMALL_W, .h = SMALL_H, .quality = 80, .rows = small_rows, .put = to_file, .ctx = &k });
	if (f && (fclose(f) != 0 || !ok))
		remove(path);
}

static uint32_t luck = 1;			// what a practice's chances come from
static void job_name(void)
{
	snap_t *p = job.p;
	const uint32_t t = hw_ms();
	if (b.practice) {			// (what the camera saw is a ceiling)
		star_night_t n = { .ms = p->s.ms, .lat = made_up.lat, .lon = made_up.lon, .round = b.round, .slope = { 0.5, -0.3 },
				   .lift = { p->lift == TOP ? 5 : 0, p->lift == SIDE ? 5 : 0 }, .off = { 0.014, -0.009, 0.006 },
				   .gain = { 0.011, -0.007, 0.004, 0.005 }, .w = SKY_W, .h = SKY_H, .f = 1290, .k1 = 0.015, .k2 = -0.004, .seen = 4.4, .noise = 6e-5, .seed = &luck };
		star_sky_t s;
		star_sky(n.ms, &s);
		p->nall = star_pretend(&n, &s, b.finder, p->all, STAR_DOTS, p->s.felt);
	} else {
		if (job.with_picture)
			keep_picture(p);
		p->nall = star_find(b.sum, SKY_W, SKY_H, SKY_FULL * p->look.looks, p->all, STAR_DOTS, &p->seen);
		p->nall = p->nall < 0 ? 0 : p->nall;
	}
	p->took[0] = hw_ms() - t;
	(void)name(p, false, false);
	if (p->s.s.how != STAR_OK && b.faulty)
		(void)name(p, true, false);
	p->took[1] = hw_ms() - t - p->took[0];
	p->done = true;
}

static bool job_place(void)
{
	star_shot_t *s = malloc((size_t)b.np * sizeof(*s));
	star_chip_t c;
	int n = 0;
	for (int i = 0; s && i < b.np; i++)
		if (b.p[i]->s.s.how == STAR_OK)
			s[n++] = b.p[i]->s;
	for (int i = 0; i < 4; i++) {
		c.gain[i] = cfg.gain[i];
		c.sd[i] = hypot(cfg.sd[i], 0.0008);	// (it may have changed a little since)
	}
	const bool ok = n && star_solve(s, n, cfg.chip && !b.practice ? &c : NULL, b.way, &b.fix);
	free(s);
	if (!ok)
		return false;
	star_reading_t all[9];
	for (int i = 0; i < b.nbefore; i++)
		all[i] = b.before[i];
	all[b.nbefore] = b.fix.r;
	if (b.nbefore) {
		star_average(all, b.nbefore + 1, &b.both, &b.within);
	} else {
		b.both = b.fix.r;
		b.within = b.fix.within;
	}
	return true;
}

// ---- A fix as it is kept: lines of JSON, the first with what came of it, and one for each photo with all that was measured. So it can be worked out again, and looked
// into when something was wrong
#define TEXT_MOST (128u << 10)
static struct { char *t; size_t n; bool practice, kept; char name[40]; } text;	// the one that is on the page

static void put_reading(jw_t *w, const star_reading_t *r)
{
	jw_put(w, "{\"lat\":%.7f,\"lon\":%.7f,\"own\":%.4f,\"photos\":%d,\"leaned\":%s,\"coarse\":%s,\"by\":[%.1f,%.1f]}", r->lat, r->lon, r->own, r->photos,
	       r->leaned ? "true" : "false", r->coarse ? "true" : "false", r->by[0], r->by[1]);
}
static void put_list(jw_t *w, const char *name_, const double *v, int n, int places)
{
	jw_put(w, ",\"%s\":[", name_);
	for (int i = 0; i < n; i++)
		jw_put(w, "%s%.*f", i ? "," : "", places, v[i]);
	jw_put(w, "]");
}
static void put_photo(jw_t *w, const snap_t *p, bool counts)
{
	static const char *const how[] = { "ok", "few", "none", "time" };
	const star_named_t *s = &p->s.s;
	jw_put(w, "\n{\"photo\":%d,\"counts\":%s,\"ms\":%.0f,\"lift\":%d,\"looks\":%d,\"each_ms\":%.1f,\"apart_ms\":%.1f,\"lines\":%d,\"gain\":%d,\"packed\":%d", p->n, counts ? "true" : "false", p->s.ms, p->lift, p->look.looks,
	       (double)p->look.each_us / 1000, (double)p->look.apart_us / 1000, p->lines, p->gain, p->look.packed);
	put_list(w, "felt", p->s.felt, 3, 7);
	if (b.practice)
		put_list(w, "real", p->felt, 3, 7);
	jw_put(w, ",\"jump_mg\":%.2f,\"readings\":%lu,\"sky\":%d,\"hot\":%d,\"grain\":%.3f,\"took\":[%lu,%lu],\"how\":\"%s\"", (double)p->jump, (unsigned long)p->readings, p->seen.sky, p->seen.hot,
	       (double)p->seen.grain, (unsigned long)p->took[0], (unsigned long)p->took[1], !p->done ? "stopped" : how[s->how & 3]);
	if (s->how == STAR_OK && p->done) {
		jw_put(w, ",\"mirrored\":%s,\"f\":%.2f,\"k\":[%.5f,%.5f],\"rms\":%.3f", s->mirrored ? "true" : "false", s->lens.f, s->lens.k1, s->lens.k2, (double)s->rms);
		put_list(w, "R", s->R, 9, 8);
	}
	jw_put(w, ",\"dots\":[");
	for (int i = 0; i < p->nall && p->done; i++)
		jw_put(w, "%s[%.2f,%.2f,%.0f]", i ? "," : "", (double)p->all[i].x, (double)p->all[i].y, (double)p->all[i].light);
	jw_put(w, "],\"stars\":[");
	for (int i = 0; s->how == STAR_OK && p->done && i < s->n; i++)
		jw_put(w, "%s[%d,%d]", i ? "," : "", s->p[i].i, s->p[i].k);
	jw_put(w, "]}");
}

static bool job_keep(void)			// into text, and into a file
{
	static const char *const clocks[] = { "nobody", "clock chip", "its own", "socket clock", "internet" };
	const star_fix_t *f = &b.fix;
	jw_t w = { .b = malloc(TEXT_MOST), .max = TEXT_MOST };
	char dir[120], path[200], t[32];
	if (!w.b)
		return false;
	const bool has = !b.wrong[0];
	jw_put(&w, "{\"star\":1,\"at\":%.0f,\"level\":%d,\"photos\":%d,\"ok\":%s", UNIX_2000 + b.day, b.lv, has ? b.both.photos : b.np, has ? "true" : "false");
	if (has) {
		jw_put(&w, ",\"lat\":%.7f,\"lon\":%.7f,\"within\":%.4f,\"leaned\":%s,\"coarse\":%s,\"by\":[%.1f,%.1f]", b.both.lat, b.both.lon, b.within, b.both.leaned ? "true" : "false",
		       b.both.coarse ? "true" : "false", b.both.by[0], b.both.by[1]);
		double slope = 0;
		for (int i = 0, k = 0; i < b.np; i++)
			if (b.p[i]->s.s.how == STAR_OK) {
				slope = b.p[i]->lift ? slope : fmax(slope, f->slope[k]);
				k++;
			}
		jw_put(&w, ",\"off_deg\":%.4f,\"grain_deg\":%.5f,\"turned\":%.1f,\"slope\":%.2f,\"way\":%d,\"way_sure\":%s,\"f\":%.2f", f->off_deg, f->grain_deg, f->turned, slope, f->by, f->by_sure ? "true" : "false", f->f);
		put_list(&w, "off", f->off, 3, 6);
		put_list(&w, "gain", f->gain, 4, 6);
		put_list(&w, "gain_sd", f->gain_sd, 4, 6);
		put_list(&w, "left_km", f->left, f->n, 3);
		jw_put(&w, ",\"readings\":[");
		for (int i = 0; i < b.nbefore; i++) {
			put_reading(&w, &b.before[i]);
			jw_put(&w, ",");
		}
		put_reading(&w, &f->r);
		jw_put(&w, "]");
	} else {
		jw_put(&w, ",\"said\":");
		jw_text(&w, b.wrong);
	}
	jw_put(&w, ",\"clock\":\"%s\",\"clock_age_s\":%lu,\"clock_within_ms\":%d,\"sensor\":\"%s\",\"firmware\":\"%s\",\"practice\":%s}", clocks[b.clock.by <= BY_NET ? b.clock.by : 0],
	       (unsigned long)((hw_ms() - b.clock.at) / 1000u), (int)lroundf(b.clock.within), b.under ? "face down" : "face up", APP_VERSION, b.practice ? "true" : "false");
	for (int i = 0; i < b.np; i++)
		put_photo(&w, b.p[i], true);
	for (int i = 0; i < b.nlost; i++)
		put_photo(&w, b.lost[i], false);
	jw_put(&w, "\n");
	if (w.full) {
		free(w.b);
		return false;
	}
	free(text.t);
	text.t = w.b;
	text.n = w.n;
	text.practice = b.practice;
	text.kept = false;
	stamp(t, sizeof(t), b.day);
	snprintf(text.name, sizeof(text.name), "%s.txt", t);
	if (!b.practice && stars_dir(dir, sizeof(dir), true)) {
		snprintf(path, sizeof(path), "%s/%s", dir, text.name);
		FILE *o = fopen(path, "wb");
		text.kept = o && fwrite(w.b, 1, w.n, o) == w.n;
		text.kept = o && fclose(o) == 0 && text.kept;
		if (o && !text.kept)
			remove(path);
	}
	return true;
}

static bool job_open(void)			// one from its file
{
	char dir[120], path[200];
	free(text.t);
	text = (typeof(text)){ .kept = true };
	if (!stars_dir(dir, sizeof(dir), false))
		return false;
	snprintf(path, sizeof(path), "%s/%s", dir, job.name);
	FILE *f = fopen(path, "rb");
	char *t = f ? malloc(TEXT_MOST + 1) : NULL;
	const size_t n = t ? fread(t, 1, TEXT_MOST, f) : 0;
	if (f)
		fclose(f);
	if (!n) {
		free(t);
		return false;
	}
	t[n] = 0;
	text.t = t;
	text.n = n;
	snprintf(text.name, sizeof(text.name), "%s", job.name);
	return true;
}

static void job_drop(void)			// ... and that away, with its photos
{
	char dir[120], path[200];
	if (!stars_dir(dir, sizeof(dir), false))
		return;
	snprintf(path, sizeof(path), "%s/%s", dir, job.name);
	(void)remove(path);
	for (int i = 1; i < 60; i++) {
		snprintf(path, sizeof(path), "%s/%.17s-%d.jpg", dir, job.name, i);
		(void)remove(path);
	}
}

// ---- All that there are, the newest first
#define LIST_MOST 60
typedef struct { char name[40]; double at, lat, lon, within; uint8_t level, photos; bool ok; } item_t;
static item_t list[LIST_MOST];
static volatile int nlist;
static volatile bool listed;
static bool nz_card, all_card;			// which maps of how gravity leans are on the card
static uint32_t looked_ms;

static double num(js_t o, const char *name_, double none)
{
	double x;
	return js_number(js_get(o, name_), &x) && isfinite(x) ? x : none;
}
static int newer(const void *p, const void *q) { return strcmp(((const item_t *)q)->name, ((const item_t *)p)->name); }
static void job_list(void)
{
	char path[200];
	int n = 0;
	item_t *l = calloc(LIST_MOST, sizeof(*l));
	DIR *d = l && stars_dir(path, sizeof(path), false) ? opendir(path) : NULL;
	const size_t base = strlen(path);
	for (struct dirent *e; d && (e = readdir(d));) {
		const size_t k = strlen(e->d_name);
		if (k < 21 || k >= sizeof(l[0].name) || strcmp(e->d_name + k - 4, ".txt"))
			continue;
		item_t it = { .ok = false };
		snprintf(it.name, sizeof(it.name), "%s", e->d_name);
		if (n < LIST_MOST) {
			l[n++] = it;
		} else {			// (the oldest makes room)
			int o = 0;
			for (int i = 1; i < n; i++)
				o = strcmp(l[i].name, l[o].name) < 0 ? i : o;
			if (strcmp(it.name, l[o].name) > 0)
				l[o] = it;
		}
	}
	if (d)
		closedir(d);
	if (l)
		qsort(l, (size_t)n, sizeof(l[0]), newer);
	char *head = malloc(4096);
	for (int i = 0; head && i < n; i++) {
		snprintf(path + base, sizeof(path) - base, "/%s", l[i].name);
		FILE *f = fopen(path, "rb");
		if (f && fgets(head, 4096, f)) {
			const js_t o = js_open(head, strlen(head));
			l[i].at = num(o, "at", 0);
			l[i].lat = num(o, "lat", 0);
			l[i].lon = num(o, "lon", 0);
			l[i].within = num(o, "within", 0);
			l[i].level = (uint8_t)num(o, "level", 0);
			l[i].photos = (uint8_t)num(o, "photos", 0);
			l[i].ok = js_true(js_get(o, "ok"));
		}
		if (f)
			fclose(f);
	}
	free(head);
	nlist = 0;
	if (l)
		memcpy(list, l, sizeof(list));
	free(l);
	nlist = n;
	listed = true;
	// which maps the card has: whole ones
	bool has[2] = { false, false };
	for (int k = 0; k < 2; k++) {
		FILE *f = map_path(path, sizeof(path), k ? ALL_MAP : NZ_MAP, false) ? fopen(path, "rb") : NULL;
		star_lean_t m = { .read = from_file, .ctx = f };
		has[k] = f && star_lean_open(&m);
		if (f)
			fclose(f);
	}
	nz_card = has[0];
	all_card = has[1];
}

// ---- One of its photos, for its page
static struct { volatile int photo; uint16_t *volatile px; bool tried; } pic;
#define PIC_W 500
#define PIC_H 281
static size_t pic_read(void *ctx, uint32_t at, uint8_t *d, size_t n) { return fseek(ctx, (long)at, SEEK_SET) == 0 ? fread(d, 1, n, ctx) : 0; }
static void job_look(void)
{
	char dir[120], path[200];
	const int k = pic.photo;
	if (!stars_dir(dir, sizeof(dir), false))
		return;
	snprintf(path, sizeof(path), "%s/%.17s-%d.jpg", dir, job.name, k);
	FILE *f = fopen(path, "rb");
	uint16_t *px = f ? calloc(PIC_W * PIC_H, sizeof(uint16_t)) : NULL;
	const pic_to_t to = { .w = PIC_W, .h = PIC_H, .px = px, .stride = PIC_W };
	if (px && pic_draw(pic_read, f, &to, 1) && pic.photo == k)
		pic.px = px;
	else
		free(px);
	if (f)
		fclose(f);
}

static void job_again(void)			// those that match no stars once more, without the faults of the chip that show by now
{
	snap_t *most = NULL;
	bool any = false;
	for (int i = 0; i < b.np && !job.stop; i++) {
		snap_t *p = b.p[i];
		if (p->s.s.how != STAR_OK && name(p, true, false) && p->s.s.how == STAR_OK)
			b.faulty = true;
		any = any || p->s.s.how == STAR_OK;
		most = !most || p->nall > most->nall ? p : most;
	}
	if (any || job.stop || !(cfg.f > 0) || !most || most->nall < 12)
		return;
	// None at all. What was known of the lens may be wrong: the one with the most, with that forgotten, and then the others by it
	if (name(most, true, true) && most->s.s.how == STAR_OK)
		for (int i = 0; i < b.np && !job.stop; i++)
			if (b.p[i] != most)
				(void)name(b.p[i], false, false);
}

static bool star_work(void)
{
	if (job.what == J_NONE || job.done)
		return false;
	switch (job.what) {
	case J_READY: {
		star_sky_t s;
		star_sky(job.ms, &s);
		star_finder_free(b.finder);
		b.finder = star_finder(&s);
		maps_open();
		job.ok = b.finder != NULL;
		break;
	}
	case J_NAME: job_name(); break;
	case J_AGAIN: job_again(); break;
	case J_PLACE: job.ok = job_place(); break;
	case J_KEEP: job.ok = job_keep(); break;
	case J_LIST: job_list(); break;
	case J_OPEN: job.ok = job_open(); break;
	case J_DROP: job_drop(); break;
	case J_LOOK: job_look(); break;
	default: break;
	}
	job.done = true;
	ui_dirty_from_task();
	return true;
}

// ---- Which way is down -------------------------------------------------------------------------------------------------
// The tilt sensor is read 25 times a second. The last half a second of it says whether the P4 lies still; and while the camera looks, the average of all of it is
// what counts. Here x is to the right of the screen, y to its top and z out of the glass, in g
static struct {
	uint32_t seen;			// the last reading's time
	float r[12][3];
	int n, at;
	bool look;			// the camera looks: they are added up
	double sum[3], part[3];		// all of them; and ten at a time
	uint32_t all, in;
	float parts[160][3];
	int nparts;
} felt;
static void feel(void)
{
	hw_motion_t m;
	if (!hw_motion(&m) || m.ms == felt.seen)
		return;
	felt.seen = m.ms;
	// (it lies on its back. If the sensor says that it lies on its face, that is how the sensor sits in it. Which way round, the stars show)
	b.under = m.a[2] < 0;
	const float v[3] = { b.under ? m.a[1] : -m.a[1], m.a[0], fabsf(m.a[2]) };
	memcpy(felt.r[felt.at], v, sizeof(v));
	felt.at = (felt.at + 1) % 12;
	felt.n += felt.n < 12;
	if (!felt.look)
		return;
	for (int i = 0; i < 3; i++) {
		felt.sum[i] += (double)v[i];
		felt.part[i] += (double)v[i];
	}
	felt.all++;
	if (++felt.in == 10) {
		for (int i = 0; i < 3 && felt.nparts < 160; i++)
			felt.parts[felt.nparts][i] = (float)(felt.part[i] / 10);
		felt.nparts += felt.nparts < 160;
		felt.in = 0;
		memset(felt.part, 0, sizeof(felt.part));
	}
}
static void feel_from_now(bool look)
{
	felt.look = look;
	felt.all = felt.in = 0;
	felt.nparts = 0;
	memset(felt.sum, 0, sizeof(felt.sum));
	memset(felt.part, 0, sizeof(felt.part));
	if (!look)
		felt.n = 0;
}
static bool lately(float v[3], float *jump)	// the average of the last half a second, and how far any of it is from that, mg. False: not yet
{
	if (felt.n < 12)
		return false;
	float most = 0;
	for (int i = 0; i < 3; i++) {
		v[i] = 0;
		for (int k = 0; k < 12; k++)
			v[i] += felt.r[k][i] / 12;
	}
	for (int k = 0; k < 12; k++) {
		float d = 0;
		for (int i = 0; i < 3; i++)
			d += (felt.r[k][i] - v[i]) * (felt.r[k][i] - v[i]);
		most = fmaxf(most, d);
	}
	*jump = 1000 * sqrtf(most);
	return true;
}

// ---- Sounds: few and plain, as nobody looks at the screen meanwhile -------------------------------------------------------
enum { S_TURN, S_HALF, S_LIFT, S_AGAIN, S_TAKEN, S_DONE };
static void sound(int which)
{
	if (cfg.quiet)
		return;
	switch (which) {
	case S_TURN: hw_beep(1040, 350); break;
	case S_HALF:
	case S_LIFT:
		for (int i = 0; i < (which == S_LIFT ? 3 : 2); i++) {
			if (i)
				hw_beep(0, 130);
			hw_beep(1040, 200);
		}
		break;
	case S_AGAIN: hw_beep(330, 700); break;
	case S_TAKEN: hw_beep(1560, 70); break;
	default:
		hw_beep(780, 180);
		hw_beep(1040, 180);
		hw_beep(1560, 500);
		break;
	}
}
static void ask_for(const todo_t *t) { sound(t->stay ? S_AGAIN : t->s.lift && !t->kept ? S_LIFT : t->s.turn == 180 ? S_HALF : S_TURN); }

// ---- One fix, from Start to the end ------------------------------------------------------------------------------------------
static scr_t run_, fix_, photo_, main_;
void star_poll(void);
static void say(const char *head, const char *more)
{
	snprintf(b.said[0], sizeof(b.said[0]), "%s", head);
	snprintf(b.said[1], sizeof(b.said[1]), "%s", more ? more : "");
	ui_dirty();
}
static void enter(int st)
{
	b.st = (uint8_t)st;
	b.since = hw_ms();
	ui_dirty();
}
static uint32_t in_it(void) { return hw_ms() - b.since; }
static void dark(bool on)			// nothing on the screen, and no light behind it: the camera is beside it
{
	if (b.dark == on)
		return;
	b.dark = on;
	ui_redraw();
	hw_backlight(on ? 0 : (uint8_t)(p4_backlight_level() > 4 ? 4 : p4_backlight_level()));
}
static void fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void fail(const char *fmt, ...)
{
	va_list a;
	va_start(a, fmt);
	vsnprintf(b.wrong, sizeof(b.wrong), fmt, a);
	va_end(a);
	job.stop = true;
	hw_sky_stop();
	hw_cam(false);
	dark(false);
	sound(S_AGAIN);
	say("No fix this time", b.wrong);
	enter(ST_FAILED);
}

static void todo_first(todo_t t)
{
	if (b.ntodo >= (int)(sizeof(b.todo) / sizeof(b.todo[0])))
		return;
	memmove(b.todo + 1, b.todo, (size_t)b.ntodo * sizeof(b.todo[0]));
	b.todo[0] = t;
	b.ntodo++;
}
static void todo_last(step_t s, const char *why)
{
	if (b.ntodo >= (int)(sizeof(b.todo) / sizeof(b.todo[0])))
		return;
	todo_t *t = &b.todo[b.ntodo++];
	*t = (todo_t){ .s = s };
	snprintf(t->why, sizeof(t->why), "%s", why ? why : "");
}
static int good(void)
{
	int n = 0;
	for (int i = 0; i < b.np; i++)
		n += b.p[i]->done && b.p[i]->s.s.how == STAR_OK;
	return n;
}
static void lose(snap_t *p)			// it doesn't count: kept aside for the record, a few of them
{
	for (int i = 0; i < b.np; i++)
		if (b.p[i] == p) {
			memmove(&b.p[i], &b.p[i + 1], (size_t)(b.np - i - 1) * sizeof(b.p[0]));
			b.np--;
			break;
		}
	if (b.nlost == (int)(sizeof(b.lost) / sizeof(b.lost[0]))) {
		free(b.lost[0]);
		memmove(b.lost, b.lost + 1, sizeof(b.lost) - sizeof(b.lost[0]));
		b.nlost--;
	}
	b.lost[b.nlost++] = p;
}

static void instruct(void)			// what to do now, in words
{
	const todo_t *t = &b.now;
	char more[160];
	const char *const end = t->s.lift == TOP ? "its top end" : "one long side";
	if (t->stay) {
		say("Leave it where it is", t->why[0] ? t->why : "That photo was no good. Taking it again.");
	} else if (b.first) {
		say("Lay the P4 on its back", "On something solid. Then let go and stand back. Don't lean over it, and don't touch the table.");
	} else if (t->s.lift && t->kept) {
		snprintf(more, sizeof(more), "Keep the book where it is, under %s of the P4. Then let go.", t->s.lift == TOP ? end : "that long side");
		say("Turn it a quarter turn", more);
	} else if (t->s.lift) {
		snprintf(more, sizeof(more), "%s%sTurn the P4 a quarter turn, with %s lifted about 1 cm. Then let go.", t->why, t->why[0] ? " " : "", end);
		say(t->s.lift == TOP ? "Put the book under its top end" : "Put the book under a long side", more);
	} else if (t->flat) {
		say("Take the book out", "Lay the P4 flat, turned a quarter turn. Then let go.");
	} else {
		snprintf(more, sizeof(more), "%s%sOn the spot. Then let go.", t->why, t->why[0] ? " " : "");
		say(t->s.turn == 180 ? "Turn it half-way round" : "Turn it a quarter turn", more);
	}
}

// Looks of so many lines each: so many of them as take as long as the level's do, for the tilt sensor's sake too
static void look_at_(int lines, int times)
{
	const int n = level[b.lv].looks * times * LINES / lines;
	b.lines = lines;
	b.looks = n > 60 ? 60 : n;
}
static struct { bool moved; int calm; uint32_t next, from; const char *told; } wait_;
static void next_step(void)
{
	if (b.enough || !b.ntodo) {
		say("Working it out", b.np && !b.p[b.np - 1]->done ? "Naming the last stars." : "");
		enter(ST_LAST);
		return;
	}
	b.now = b.todo[0];
	b.ntodo--;
	memmove(b.todo, b.todo + 1, (size_t)b.ntodo * sizeof(b.todo[0]));
	b.now.kept = b.now.s.lift && b.was.s.lift == b.now.s.lift && !b.now.stay;
	b.now.flat = !b.now.s.lift && !b.now.stay && b.was.s.lift;
	instruct();
	if (!b.first || b.now.stay)
		ask_for(&b.now);
	wait_ = (typeof(wait_)){ .moved = (b.first || b.now.stay), .from = hw_ms(), .next = hw_ms() };
	b.nag_ms = hw_ms();
	feel_from_now(false);
	enter(ST_SETTLE);
}

// How it lay while it lay flat: the middle of that, and how much the slope went round it, in degrees. False: it hasn't lain flat yet
static bool lay(double mid[2], double *slope)
{
	mid[0] = mid[1] = *slope = 0;
	for (int i = 0; i < b.nflat; i++)
		for (int k = 0; k < 2; k++)
			mid[k] += b.flat[i][k] / b.nflat;
	for (int i = 0; i < b.nflat; i++)
		*slope = fmax(*slope, hypot(b.flat[i][0] - mid[0], b.flat[i][1] - mid[1]));
	return b.nflat > 0;
}

// Until it has been moved, if it has to be, and lies still again
static bool settled(void)
{
	float v[3], jump;
	if ((int32_t)(hw_ms() - wait_.next) < 0)
		return false;
	wait_.next = hw_ms() + 330;
	if (!lately(v, &jump)) {
		if (hw_ms() - wait_.from > 8000u && !felt.n)
			fail("The tilt sensor says nothing.");
		return false;
	}
	b.still = jump < b.still ? fmaxf(0.4f, jump) : b.still;
	const uint32_t secs = (hw_ms() - wait_.from) / 1000u;
	const float quiet = fmaxf(3.6f, b.still * 3) * (secs > 48 ? 4 : secs > 12 ? (float)secs / 12 : 1);	// (after a while it isn't so particular)
	if (jump > fmaxf(9, b.still * 6)) {
		wait_.moved = true;
		wait_.calm = 0;
	} else {
		wait_.calm = jump < quiet ? wait_.calm + 1 : 0;
	}
	double mid[2], slope;
	const bool flat = lay(mid, &slope);
	const double apart = flat ? hypot((double)v[0] / RAD - mid[0], (double)v[1] / RAD - mid[1]) : 0;	// how far it leans from how it lay flat, degrees
	const double up = 1 + slope / 2, down = 2 + slope;
	const snap_t *last = b.np ? b.p[b.np - 1] : NULL;
	if (last && jump < quiet && !b.now.stay) {	// (or it was moved while this was still thinking)
		double d = 0;
		for (int i = 0; i < 3; i++)
			d += ((double)v[i] - last->felt[i]) * ((double)v[i] - last->felt[i]);
		wait_.moved = wait_.moved || sqrt(d) > (b.now.s.lift && !b.now.kept ? 0.012 : 0.002);
	}
	const bool calm = wait_.moved && wait_.calm > 3;
	const char *wrong = v[2] < 0.8f ? "Lay the P4 flat on its back" :
		b.now.s.lift && calm && flat && apart < up ? "It isn't lifted enough" : !b.now.s.lift && b.lifted && calm && flat && apart > down ? "Take the book out, and lay the P4 flat" : NULL;
	if (wrong) {
		if (wait_.told != wrong)
			say(wrong, b.now.s.lift && v[2] >= 0.8f ? "Put something thicker under it." : "");
		wait_.told = wrong;
		wait_.calm = wait_.calm > 3 ? 3 : wait_.calm;
	} else if (wait_.told) {
		wait_.told = NULL;
		instruct();
	}
	if (!wait_.moved && hw_ms() - b.nag_ms > 25000u) {
		b.nag_ms = hw_ms();
		ask_for(&b.now);
	}
	return wait_.moved && !wrong && wait_.calm >= 5;
}

static void begin_looking(void)			// the light is out, and what was in sum has been worked on
{
	snap_t *p = calloc(1, sizeof(*p));
	if (!p) {
		fail("There isn't the memory for it just now.");
		return;
	}
	free(b.at);
	b.at = p;
	p->n = ++b.next;
	p->lift = b.now.s.lift;
	p->lines = b.lines;
	p->gain = (uint8_t)b.gain;
	if (!hw_sky_look(b.sum, b.looks, b.lines, b.gain)) {
		b.next--;
		if (in_it() > 3000u)
			fail("The camera stopped.");
		return;
	}
	feel_from_now(true);
	felt.look = false;		// (from when it really does)
	enter(ST_LOOK);
}

static void after(snap_t *p)			// a photo is there, and goes on being worked on
{
	(void)p;
	b.was = b.now;
	if (b.now.stay)
		b.was.stay = false;
	next_step();
}

static void took(const hw_sky_t *k)		// all of its looks are there
{
	snap_t *p = b.at;
	b.at = NULL;
	felt.look = false;
	dark(false);
	sound(S_TAKEN);
	p->look = *k;
	p->readings = felt.all;
	if (felt.all < 10) {
		free(p);
		fail("The tilt sensor said nothing while the camera looked.");
		return;
	}
	// (this chip has never been asked for looks like these on a real P4: if it doesn't do it, that is said, and not that there are no stars)
	const float want = (float)b.lines * SKY_LINE_US / 1e6f, was = (float)k->each_us / 1e6f;
	if (b.lines > 10000 && was < 0.6f * want) {
		free(p);
		fail("The camera looked for only %.2f seconds at a time when it was asked for %.2f. It can't see stars like that.", (double)was, (double)want);
		return;
	}
	for (int i = 0; i < 3; i++)
		p->felt[i] = p->s.felt[i] = felt.sum[i] / felt.all;
	for (int j = 0; j < felt.nparts; j++) {
		double d = 0;
		for (int i = 0; i < 3; i++)
			d += ((double)felt.parts[j][i] - p->felt[i]) * ((double)felt.parts[j][i] - p->felt[i]);
		p->jump = fmaxf(p->jump, (float)(1000 * sqrt(d)));
	}
	const clk_t c = the_time();
	p->s.ms = unix_of(&c, k->from, k->mid);
	p->s.lifted = p->lift != FLAT;
	if (p->felt[2] < 0.5) {			// it was picked up
		p->jump = 999;
	}
	// (jump is of ten readings together, still of single ones: left alone it stays well under half of that. After some goes it isn't so particular)
	if (p->jump > fmaxf(2.5f, b.still * 2) * (1 + (float)b.knocks / 3)) {
		lose(p);
		if (++b.knocks > 12) {
			fail("The P4 doesn't lie still long enough. Put it on something solid.");
			return;
		}
		todo_t t = b.now;
		t.s.turn = 0;
		t.stay = true;
		snprintf(t.why, sizeof(t.why), "The P4 was moved. Taking that one again.");
		todo_first(t);
		next_step();
		return;
	}
	b.knocks = 0;
	if (p->lift == FLAT) {
		if (b.nflat < (int)(sizeof(b.flat) / sizeof(b.flat[0]))) {
			b.flat[b.nflat][0] = p->felt[0] / RAD;
			b.flat[b.nflat++][1] = p->felt[1] / RAD;
		}
	} else {
		b.lifted = true;
	}
	if (b.practice)
		b.round += b.now.s.turn + (double)(luck % 17) - 8;
	b.p[b.np++] = p;
	job.p = p;
	job.with_picture = true;
	if (!job_go(J_NAME)) {			// (it can't be: this waited for it)
		fail("The P4 is busy with something else.");
		return;
	}
	if (b.first || b.unsure) {
		say("Looking for stars", b.f > 0 || b.practice ? "This takes a few seconds." : "The first time this can take up to a minute: it has to find out how long its lens is.");
		enter(ST_FIRST);
		return;
	}
	after(p);
}

#define LAMPS "points of light were seen, but they match no stars. Lamps, trees or cloud may be in the way."
static void first_named(void)			// the first one says whether it goes at all
{
	snap_t *p = b.p[b.np - 1];
	if (b.first) {
		if (p->s.s.how != STAR_OK && p->nall < 12) {
			const bool bright = p->seen.sky > 550;
			const int n = p->nall;
			char few[32];
			if (n < 2)
				snprintf(few, sizeof(few), "%s was", n ? "Only one star" : "Not one star");
			else
				snprintf(few, sizeof(few), "Only %d stars were", n);
			lose(p);
			b.tries++;
			if (bright) {
				look_at_(b.lines / 3, 1);
			} else if (b.tries == 1) {
				look_at_(b.lines, 2);
				b.gain = 16;
			}
			if (b.tries >= (bright ? 5 : 3) || b.lines < 60) {
				if (bright || b.lines < LINES)	// (or it is no longer, as short as the looks are now, but then few stars show)
					fail("The sky is still too bright. Wait until it is darker, or keep away from lamps.");
				else if (n < 8)
					fail("%s seen. Is the sky clear above the P4, and the glass over its camera clean?", few);
				else
					fail("%d " LAMPS, n);
				return;
			}
			todo_t t = b.now;
			t.stay = true;
			if (bright)
				snprintf(t.why, sizeof(t.why), "The sky was too bright for it. Trying a shorter look.");
			else
				snprintf(t.why, sizeof(t.why), "%s seen. Looking again, for longer.", few);
			todo_first(t);
			next_step();
			return;
		}
		b.first = false;
		b.tries = 0;
		b.unsure = p->s.s.how != STAR_OK;
		after(p);
		return;
	}
	// What the first one saw matched nothing. Now that it was turned, faults of the chip can be told from stars
	if (!good() && job_go(J_AGAIN)) {
		enter(ST_AGAIN);
		return;
	}
	b.unsure = false;
	after(p);
}

static void sure_enough(void)			// the place is there. More of it?
{
	for (int i = b.np - 1; i >= 0; i--)
		if (b.p[i]->s.s.how != STAR_OK) {
			const uint8_t lift = b.p[i]->lift;
			lose(b.p[i]);
			if (b.extra < EXTRA && !b.enough) {
				b.extra++;
				todo_last((step_t){ 90, lift }, "One more, as one photo had too few stars.");
			}
		}
	// Until a photo with the book under it has shown how the camera's picture lies, the place can be hundreds of kilometres out
	const bool way = b.practice || cfg.way_sure || (job.ok && b.fix.by_sure);
	if (!b.ntodo && job.ok && !way) {
		if (b.enough || b.extra >= EXTRA || b.np >= STAR_SHOTS) {
			fail("The first fix also needs a photo with a thin book under one side, lifted by about 1 cm: that shows which way round the camera sits.");
			return;
		}
		b.extra++;
		todo_last((step_t){ 90, SIDE }, "One more with the book.");
	}
	if (!b.ntodo && job.ok && !b.enough && b.fix.within > (double)level[b.lv].good && b.extra < EXTRA && b.np < STAR_SHOTS) {
		b.extra++;
		todo_last((step_t){ 90, FLAT }, "One more, to be surer.");
	}
	if (b.ntodo && b.np < STAR_SHOTS) {
		next_step();
		return;
	}
	if (!job.ok) {
		fail("There were too few stars for a fix.");
		return;
	}
	hw_sky_stop();
	hw_cam(false);
	sound(S_DONE);
	if (!b.practice && !b.learned) {	// what the stars have shown of this P4: for the next time
		const star_fix_t *f = &b.fix;
		b.learned = true;
		cfg.f = (float)f->f;
		cfg.k1 = (float)f->k1;
		cfg.mirrored = b.mirrored > 0;
		if (f->by_sure) {
			cfg.way = (uint8_t)f->by;
			cfg.way_sure = 1;
		}
		if (f->gain_sd[0] < 0.004 && f->gain_sd[1] < 0.004 && f->gain_sd[3] < 0.004) {
			for (int i = 0; i < 4; i++) {
				cfg.gain[i] = (float)f->gain[i];
				cfg.sd[i] = (float)f->gain_sd[i];
			}
			cfg.chip = 1;
			cfg.chip_t = app_time();
		}
		cfg_save();
	}
	say("Working it out", "");
	enter(ST_KEEP);
}

static void work_on_place(void)			// all of them are named: the time each was taken at, as well as that is known by now, and the place
{
	b.clock = the_time();
	for (int i = 0; i < b.np && !b.practice; i++)
		b.p[i]->s.ms = unix_of(&b.clock, b.p[i]->look.from, b.p[i]->look.mid);
	if (job_go(J_PLACE))
		enter(ST_PLACE);
}

static int brightness(void)			// how bright what a practice's camera sees is, in thousandths
{
	uint64_t all = 0;
	uint32_t n = 0;
	for (size_t i = 0; i < SKY_W * SKY_H; i += 997, n++)
		all += b.sum[i];
	return (int)(all * 1000u / n / SKY_FULL);
}
static uint16_t *seen_by_day;			// that, small, for its page
#define DAY_W 480
#define DAY_H 270
static void day_picture(void)
{
	if (!seen_by_day)
		seen_by_day = malloc(DAY_W * DAY_H * sizeof(uint16_t));
	for (int y = 0; seen_by_day && y < DAY_H; y++)
		for (int x = 0; x < DAY_W; x++) {
			float c[3] = { 0, 0, 0 };	// red, green, blue: four dots each way
			for (int j = 0; j < 4; j++)
				for (int i = 0; i < 4; i++) {
					// (from its last dot: it lies the other way up)
					const int sx = b.way == 2 ? SKY_W - 1 - 4 * x - i : 4 * x + i, sy = b.way == 2 ? SKY_H - 1 - 4 * y - j : 4 * y + j;
					c[sy & 1 ? (sx & 1 ? 0 : 1) : sx & 1 ? 1 : 2] += (float)b.sum[sy * SKY_W + sx];
				}
			static const float by[3] = { 1.5f / 4, 1.0f / 8, 1.6f / 4 };	// (red and blue are weaker in the chip)
			int v[3];
			for (int k = 0; k < 3; k++) {
				const float q = (c[k] * by[k] / (float)SKY_FULL - 0.031f) * 1.25f;
				v[k] = q <= 0 ? 0 : q >= 1 ? 255 : (int)(255 * powf(q, 0.45f));
			}
			seen_by_day[y * DAY_W + x] = RGB(v[0], v[1], v[2]);
		}
}

static void run_tick(scr_t *s)
{
	(void)s;
	char why[100];
	hw_sky_t k;
	p4_still_want();
	feel();
	const int cam = hw_cam_state(why, sizeof(why));
	if (cam == CAM_FAILED && b.st > ST_ROOM && b.st < ST_LAST) {
		fail("%s.", why);
		return;
	}
	switch (b.st) {
	case ST_ROOM:
		if (!b.sum) {			// the map's tiles, the 3D sea floor and the browser give their memory back
			if (in_it() < 100u)
				break;
			if (!hw_cam_room() && !cam_make_room() && in_it() < 8000u)
				break;
			b.sum = malloc(SKY_W * SKY_H * sizeof(uint16_t));
			job.ms = the_time().ms + 60000;
			if (!b.sum)
				fail("There isn't the memory for it just now. Switch the P4 off and on, and try again.");
			break;
		}
		if (!b.finder && job.what == J_NONE)
			(void)job_go(J_READY);
		if (!job_over(J_READY))
			break;
		if (!job.ok || !hw_cam_room()) {
			fail("There isn't the memory for it just now. Switch the P4 off and on, and try again.");
			break;
		}
		hw_sky();
		enter(ST_CAM);
		break;
	case ST_CAM:
		if (cam == CAM_RUNNING) {
			b.way = b.practice ? 0 : cfg.way_sure ? cfg.way : hw_sky_flips() ? 2 : 0;
			uint64_t net;
			uint32_t at;
			if (b.practice) {
				say("Getting ready", "Trying the camera in this light.");
				b.way = hw_sky_flips() ? 2 : 0;	// (for the picture)
				enter(ST_LIGHT);
				b.lit = 0;
				b.lines = 330;
				(void)hw_sky_look(b.sum, 1, b.lines, 1);
			} else if (net_up() && (!net_clock(&net, &at) || hw_ms() - at > 3600000u)) {
				say("Getting ready", "Comparing the clock with the internet's.");
				net_clock_ask();
				enter(ST_CLOCK);
			} else {
				next_step();
			}
		} else if (in_it() > 12000u) {
			fail("The camera sends no picture.");
		}
		break;
	case ST_CLOCK: {
		uint64_t net;
		uint32_t at;
		if ((net_clock(&net, &at) && hw_ms() - at < 60000u) || in_it() > 6000u)
			next_step();
		break;
	}
	case ST_LIGHT:				// a practice: what the camera sees by day, to look at after
		hw_sky_state(&k);
		if (k.state != SKY_DONE) {
			if (in_it() > 9000u)
				fail("The camera sends no picture.");
			break;
		}
		{
			const int is = brightness(), lines = b.lines;
			if ((is < 260 || is > 620) && b.lit++ < 8) {
				const float by = is > 950 ? 0.12f : is < 45 ? 12 : 400.0f / (float)(is - 31);
				b.lines = (int)((float)b.lines * by);
				b.lines = b.lines < 1 ? 1 : b.lines > 12000 ? 12000 : b.lines;
				if (b.lines != lines) {
					(void)hw_sky_look(b.sum, 1, b.lines, 1);
					enter(ST_LIGHT);
					break;
				}
			}
			day_picture();
		}
		b.way = 0;
		look_at_(LINES, 1);
		next_step();
		break;
	case ST_SETTLE:
		if (b.enough) {
			next_step();
			break;
		}
		if (settled()) {
			say("Hold still", "The screen goes dark while the camera looks.");
			enter(ST_HOLD);
		}
		break;
	case ST_HOLD:
		if (in_it() < 900u)
			break;
		if (job.what == J_NAME && !job.done) {	// the last one's stars are still looked for, in the memory that this one needs
			if (in_it() > 2500u && strcmp(b.said[1], "Still naming the last photo's stars."))
				say("Hold still", "Still naming the last photo's stars.");
			break;
		}
		(void)job_over(J_NAME);
		dark(true);
		enter(ST_DARK);
		break;
	case ST_DARK:
		if (in_it() > 250u)
			begin_looking();
		break;
	case ST_LOOK:
		hw_sky_state(&k);
		if (k.state == SKY_LOOKS && !felt.look && !felt.all)
			feel_from_now(true);
		if (k.state == SKY_DONE) {
			took(&k);
		} else if (in_it() > 9000u + (uint32_t)(b.looks + 3) * (uint32_t)((float)b.lines * SKY_LINE_US / 1000) * 5u / 2u) {
			hw_sky_stop();
			fail("The camera sends no picture.");
		}
		break;
	case ST_FIRST:
		if (job_over(J_NAME))
			first_named();
		break;
	case ST_AGAIN:
		if (!job_over(J_AGAIN))
			break;
		if (b.unsure && b.ntodo) {
			if (!good() && b.np > 1) {
				fail("%d " LAMPS, b.p[b.np - 1]->nall);
				break;
			}
			b.unsure = false;
			after(b.p[b.np - 1]);
		} else {
			work_on_place();
		}
		break;
	case ST_LAST:				// all of them: are they good, and is that sure enough?
		(void)job_over(J_NAME);
		if (job.what != J_NONE)
			break;
		if (!b.np) {
			fail("There were too few stars for a fix.");
			break;
		}
		if (good() < b.np && b.np > 1 && !b.faulty && job_go(J_AGAIN)) {
			b.faulty = true;	// (once)
			b.unsure = false;
			enter(ST_AGAIN);
			break;
		}
		work_on_place();
		break;
	case ST_PLACE:
		if (job_over(J_PLACE))
			sure_enough();
		break;
	case ST_KEEP:
		if (job.what == J_NONE)
			(void)job_go(J_KEEP);
		if (!job_over(J_KEEP))
			break;
		if (!job.ok) {
			fail("There isn't the memory for it just now.");
			break;
		}
		looked_ms = 0;
		ui_pop();
		ui_push(&fix_);
		break;
	case ST_FAILED:				// what was measured is written down: that is when it is wanted
		if (b.practice || b.kept || !(b.np || b.nlost))
			break;
		if (job_over(J_KEEP)) {
			b.kept = job.ok;
			looked_ms = 0;
			if (!job.ok)
				b.practice = true;	// (not once more)
			break;
		}
		if (job.what != J_NONE && job.what != J_KEEP && job.done)
			job.what = J_NONE;
		if (job.what == J_NONE) {
			b.clock = the_time();
			(void)job_go(J_KEEP);
		}
		break;
	default: break;
	}
}

static void put_away(void)			// all that a fix had. Nothing uses it any more
{
	for (int i = 0; i < b.np; i++)
		free(b.p[i]);
	for (int i = 0; i < b.nlost; i++)
		free(b.lost[i]);
	free(b.at);
	free(b.sum);
	star_finder_free(b.finder);
	maps_close();
	memset(&b, 0, sizeof(b));
}
static bool leaving;				// it was left: put away once nothing works on it
static void run_close(scr_t *s)
{
	(void)s;
	hw_sky_stop();
	hw_cam(false);
	job.stop = true;
	leaving = true;
	b.dark = false;
	d_theme(S.night);
	hw_backlight(p4_backlight_level());
	star_poll();
}

static void run_start(bool practice, bool again)
{
	if (leaving || job_waits()) {
		ui_toast("In a moment: the last one is still being put away");
		return;
	}
	if (!hw_motion_present()) {
		ui_tell("Star fix", "This P4's tilt sensor doesn't answer, and there is no fix without it.");
		return;
	}
	const int lv = b.lv, nbefore = b.nbefore;
	star_reading_t before[8];
	memcpy(before, b.before, sizeof(before));
	memset(&b, 0, sizeof(b));
	b.practice = practice;
	b.first = true;
	b.lv = (uint8_t)(again ? lv : cfg.level);
	if (again) {				// one more at the same spot
		memcpy(b.before, before, sizeof(before));
		b.nbefore = nbefore;
	}
	b.day = app_time() ? app_time() : 1;
	look_at_(LINES, 1);
	b.gain = GAIN;
	b.f = practice ? 1290 : (double)cfg.f;
	b.k1 = practice ? 0 : (double)cfg.k1;
	b.mirrored = practice ? 0 : cfg.f > 0 ? cfg.mirrored : -1;
	b.still = 2;
	luck = hw_ms() | 1;
	b.round = (double)(hw_ms() % 360u);
	for (int i = 0; i < level[b.lv].n; i++)
		todo_last(level[b.lv].s[i], NULL);
	// Which way round the camera sits hasn't shown yet, and turning alone doesn't show it. Nor how true the tilt sensor is, and then what the P4 lies on had better
	// be level to a tenth of a degree. Two lifted ones show both for good
	if (!practice && b.lv < HIGH && (!cfg.way_sure || !cfg.chip)) {
		todo_last((step_t){ 90, TOP }, "Only the first time.");
		todo_last((step_t){ 90, SIDE }, "Only the first time.");
	}
	say("Getting ready", practice ? "This is a practice: the sky is made up." : "");
	d_theme(true);
	ui_push(&run_);
	hw_backlight((uint8_t)(p4_backlight_level() > 4 ? 4 : p4_backlight_level()));
	enter(ST_ROOM);
}

static void get_poll(void);
void star_poll(void)				// from the main loop
{
	get_poll();
	fine_poll();
	if (job.what != J_NONE && job.done && !job_waits()) {
		job.what = J_NONE;
		ui_dirty();
	}
	if (leaving && (job.what == J_NONE || job.done)) {
		job.what = J_NONE;
		leaving = false;
		put_away();
	}
}

// ---- What to do, in a picture: the P4 from above, and the arrow or the book -----------------------------------------------------
static void arc(float x, float y, float r, float to, uint16_t c)	// from straight up, clockwise, with a point at its end
{
	const int n = (int)(to / 6);
	float px = x, py = y - r;
	for (int i = 1; i <= n; i++) {
		const float a = to * (float)i / (float)n * (float)RAD, qx = x + r * sinf(a), qy = y - r * cosf(a), ex = (qx - px) * 0.12f, ey = (qy - py) * 0.12f;
		d_line(px - ex, py - ey, qx + ex, qy + ey, 7, c);	// (a little over each other)
		px = qx;
		py = qy;
	}
	const float a = to * (float)RAD, ux = cosf(a), uy = sinf(a), vx = sinf(a), vy = -cosf(a);	// along it, and outwards
	d_tri(px + 30 * ux, py + 30 * uy, px - 4 * ux + 20 * vx, py - 4 * uy + 20 * vy, px - 4 * ux - 20 * vx, py - 4 * uy - 20 * vy, c);
}
static void picture(int cx, int cy)
{
	const todo_t *t = &b.now;
	const int w = 132, h = 262;
	const uint16_t line = th.fg, book = d_mix(th.bg, th.fg, 12);
	if (t->s.lift && !t->stay) {
		if (t->s.lift == TOP)
			d_round(cx - 100, cy - h / 2 - 34, 200, 76, 6, book);
		else
			d_round(cx + w / 2 - 42, cy - 90, 76, 180, 6, book);
	}
	d_round(cx - w / 2, cy - h / 2, w, h, 20, th.bg);
	d_frame(cx - w / 2, cy - h / 2, w, h, 20, 5, line);
	d_frame(cx - w / 2 + 14, cy - h / 2 + 14, w - 28, h - 28, 10, 3, d_mix(th.bg, th.fg, 16));
	d_disc((float)cx, (float)(cy - h / 2 + 30), 8, line);	// its camera
	if (!b.first && !t->stay && t->s.turn)
		arc((float)cx, (float)cy, 178, t->s.turn == 180 ? 170 : 80, line);
}

enum { R_STOP = 1, R_ENOUGH, R_SHUT };
static void run_draw(scr_t *s)
{
	(void)s;
	int x, y, w, h;
	ui_body(&x, &y, &w, &h);
	d_fill(x, y, w, h, b.dark ? 0 : th.bg);
	if (b.dark)
		return;
	const bool wide = ui_wide(), going = b.st >= ST_SETTLE && b.st <= ST_LOOK;
	const int px = wide ? x + 250 : x + w / 2, py = wide ? y + h / 2 : y + 280, tx = wide ? x + 500 : x + UI_SIDE, tw = wide ? w - 540 : w - 2 * UI_SIDE, tc = tx + tw / 2;
	char t[80];
	const int all = b.np + b.ntodo + (b.st >= ST_SETTLE && b.st <= ST_LOOK);
	if (b.st >= ST_SETTLE && b.st <= ST_FIRST)
		snprintf(t, sizeof(t), "%sPhoto %d of %d", b.practice ? "Practice. " : "", b.np + (b.st <= ST_LOOK), all);
	else if (b.nbefore)
		snprintf(t, sizeof(t), "Star fix, reading %d", b.nbefore + 1);
	else
		snprintf(t, sizeof(t), "%s", b.practice ? "Practice" : "Star fix");
	d_text_c(&f28, wide ? tc : px, y + 20, t, th.dim);
	if (going && b.st < ST_HOLD)
		picture(px, py + (wide ? 0 : 20));
	int at = wide ? y + 84 : y + 560;
	at += d_wrap(&f44b, tx, at, tw, b.said[0], th.fg, 3, true, true) + 14;
	(void)d_wrap(&f28, tx, at, tw, b.said[1], th.dim, 6, true, true);
	// the photos so far: how many stars were named in each
	const int foot = y + h - 24 - 84, n = b.st == ST_FAILED ? 0 : all > b.np ? all : b.np, per = tw / 64;
	for (int i = 0; i < n; i++) {
		const int rows = (n + per - 1) / per, r = i / per, in = r == rows - 1 ? n - r * per : per;
		const int dx = tc - in * 64 / 2 + 32 + (i % per) * 64, dy = foot - 48 - (rows - 1 - r) * 64;
		const snap_t *p = i < b.np ? b.p[i] : NULL;
		if (p && p->done) {
			const bool ok = p->s.s.how == STAR_OK;
			d_disc((float)dx, (float)dy, 28, ok ? th.acc : th.card);
			snprintf(t, sizeof(t), "%d", ok ? p->s.s.n : p->nall);
			d_text_c(&f24, dx, dy - 15, ok ? t : "\xD7", ok ? th.accfg : th.warn);
		} else {
			d_ring((float)dx, (float)dy, 28, p ? 5 : 3, p ? th.fg : th.line);
		}
	}
	const bool two = going && good() >= 2 && (cfg.way_sure || b.practice);
	const int bw = two ? (tw - 12) / 2 : tw < 320 ? tw : 320, bx = two ? tx : tc - bw / 2;
	if (b.st == ST_FAILED) {
		ui_button(R_SHUT, 0, bx, foot, bw, 84, IC_NONE, "Close", B_MAIN, false);
	} else {
		ui_button(R_STOP, 0, bx, foot, bw, 84, IC_NONE, "Stop", B_PLAIN, false);
		if (two)
			ui_button(R_ENOUGH, 0, bx + bw + 12, foot, bw, 84, IC_NONE, "Finish now", B_PLAIN, false);
	}
}

static void run_leave(void)
{
	const bool kept = b.st == ST_FAILED && b.kept;
	ui_pop();
	if (kept)
		ui_push(&fix_);			// (its photos, and why there is none)
}
static void run_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id) {
	case R_SHUT:
	case R_STOP: run_leave(); break;
	case R_ENOUGH:
		b.enough = true;
		b.ntodo = 0;
		ui_dirty();
		break;
	default: break;
	}
}
static bool run_back(scr_t *s)
{
	(void)s;
	run_leave();
	return true;
}
static bool run_touch(scr_t *s, int finger, int ev, int x, int y, uint32_t ms)	// in the dark a finger brings the light back: whoever touches it has moved it anyway
{
	(void)s;
	(void)finger;
	(void)x;
	(void)y;
	(void)ms;
	if (b.dark && ev == TOUCH_DOWN)
		dark(false);
	return false;
}
static bool run_button(scr_t *s)
{
	(void)s;
	if (b.dark) {
		dark(false);
		return true;
	}
	return true;				// (the screen isn't to go off now)
}
static scr_t run_ = { .title = "Star fix", .draw = run_draw, .tap = run_tap, .tick = run_tick, .close = run_close, .back = run_back, .touch = run_touch, .button = run_button,
		      .flags = SCR_PLAIN | SCR_FULL | SCR_NOTABS | SCR_AWAKE | SCR_STAYS };

// ---- What came of it --------------------------------------------------------------------------------------------------------------
#define SHOWN 24
static struct {
	const char *of;			// text.t it was read from
	bool ok, practice, leaned, coarse;
	double at, lat, lon, within, by[2], off_deg, slope;
	int level, photos, nread, clock;
	double clock_within;		// ... which was right to so many ms, where it says so
	star_reading_t r[9];
	double apart;			// how far apart several readings are, km
	char said[200];
	int n;
	struct { int n, stars, dots, lift; bool counts, ok; js_t o; } p[SHOWN];
	int least, most;
} A;

static void fmt_dm(char *t, size_t n, double v, char pos, char neg)	// 36 50.0' S
{
	const double a = fabs(v) + 0.05 / 60;
	const int d = (int)a, m10 = (int)((a - d) * 600);
	snprintf(t, n, "%d" DEG " %02d.%d' %c", d, m10 / 10, m10 % 10, v < 0 ? neg : pos);
}
static void fmt_km(char *t, size_t n, double km)
{
	if (km < 0.95)
		snprintf(t, n, "%d m", (int)lround(km * 20) * 50);
	else if (km < 9.95)
		snprintf(t, n, "%.1f km", km);
	else
		snprintf(t, n, "%.0f km", km);
}
static void fmt_span(char *t, size_t n, double s)	// so long, in a word or two
{
	if (s < 90)
		snprintf(t, n, "a minute");
	else if (s < 5400)
		snprintf(t, n, "%d minutes", (int)lround(s / 60));
	else if (s < 129600)
		snprintf(t, n, "%d hours", (int)lround(s / 3600));
	else
		snprintf(t, n, "%d days", (int)lround(s / 86400));
}
static void fmt_out(char *t, size_t n, double ms)	// how far out a clock may be, and how far that moves a fix to the east or west: 370 m for each second, in New Zealand
{
	const double s = fmax(ms, 10) / 1000, m = s * 370;
	char d[16];
	if (m < 995)
		snprintf(d, sizeof(d), "%d m", (int)fmax(10, lround(m / 10) * 10));
	else
		snprintf(d, sizeof(d), "%.1f km", m / 1000);
	snprintf(t, n, s < 0.095 ? "%.2f s, which is %s" : s < 9.95 ? "%.1f s, which is %s" : "%.0f s, which is %s", s, d);
}
// What is known of the clock on the socket, for the page
static void fine_says(char *t, size_t n, const hw_fine_t *f)
{
	char a[24];
	fc_load();
	if (!f->has && !f->lost) {
		snprintf(t, n, "A DS3231. Its time is being read.");
		return;
	}
	if (f->lost || !fc.set) {
		snprintf(t, n, "A DS3231. %s %s", f->lost ? "It hasn't the time: it is new, or has been without its battery." : "The P4 hasn't set it yet.",
			 net_up() ? "The internet's clock is setting it." : "Join Wi-Fi once, and the internet's clock sets it.");
		return;
	}
	fmt_span(a, sizeof(a), fmax(0, (double)f->unix_ms / 1000 - UNIX_2000 - fc.set));
	size_t len = (size_t)snprintf(t, n, "A DS3231. The internet's clock set it %s ago.", a);
	if (fc.out_after && len < n) {
		fmt_span(a, sizeof(a), fc.out_after);
		len += (size_t)snprintf(t + len, n - len, " Last compared with it %s after being set: %.2f s %s.", a, abs(fc.out_ms) / 1000.0, fc.out_ms < 0 ? "behind" : "ahead");
	}
	if (fc.known && len < n)
		snprintf(t + len, n - len, " It %s %.1f s in ten days, and that is taken off.", fc.ppm100 < 0 ? "loses" : "gains", abs(fc.ppm100) * 0.00864);
}
static void fmt_at(char *t, int n, double at)
{
	const uint32_t s = (uint32_t)(at - UNIX_2000);
	fmt_when(t, n, s + (uint32_t)(nav_nz_utc_q(s) * 900));
}

static void read_fix(void)
{
	const char *line = text.t;
	memset(&A, 0, sizeof(A));
	A.of = text.t;
	A.practice = text.practice;
	A.least = 9999;
	for (size_t left = text.n; line && left;) {
		const char *end = memchr(line, '\n', left);
		const size_t n = end ? (size_t)(end - line) : left;
		const js_t o = n ? js_open(line, n) : (js_t){ 0 };
		js_t l, v;
		double x;
		if (js_number(js_get(o, "star"), &x)) {
			A.ok = js_true(js_get(o, "ok"));
			A.at = num(o, "at", 0);
			A.lat = num(o, "lat", 0);
			A.lon = num(o, "lon", 0);
			A.within = num(o, "within", 0);
			A.leaned = js_true(js_get(o, "leaned"));
			A.coarse = js_true(js_get(o, "coarse"));
			A.off_deg = num(o, "off_deg", 0);
			A.slope = num(o, "slope", 0);
			A.level = (int)num(o, "level", 0) & 3;
			A.photos = (int)num(o, "photos", 0);
			char c[16] = "";
			(void)js_text(js_get(o, "clock"), c, sizeof(c));
			A.clock = !strcmp(c, "internet") ? BY_NET : !strcmp(c, "socket clock") ? BY_FINE : !strcmp(c, "its own") ? BY_ITSELF : BY_CHIP;
			A.clock_within = num(o, "clock_within_ms", 0);
			(void)js_text(js_get(o, "said"), A.said, sizeof(A.said));
			l = js_list(js_get(o, "by"));
			for (int i = 0; i < 2 && js_next(&l, &v); i++)
				(void)js_number(v, &A.by[i]);
			l = js_list(js_get(o, "readings"));
			while (A.nread < 9 && js_next(&l, &v)) {
				star_reading_t *r = &A.r[A.nread++];
				*r = (star_reading_t){ .lat = num(v, "lat", 0), .lon = num(v, "lon", 0), .own = num(v, "own", 1), .photos = (uint8_t)num(v, "photos", 0),
						       .leaned = js_true(js_get(v, "leaned")), .coarse = js_true(js_get(v, "coarse")) };
				js_t e = js_list(js_get(v, "by")), q;
				for (int i = 0; i < 2 && js_next(&e, &q); i++)
					(void)js_number(q, &r->by[i]);
				for (int i = 0; i < A.nread - 1; i++)
					A.apart = fmax(A.apart, star_km(r->lat, r->lon, A.r[i].lat, A.r[i].lon));
			}
		} else if (js_number(js_get(o, "photo"), &x) && A.n < SHOWN) {
			char how[12] = "";
			(void)js_text(js_get(o, "how"), how, sizeof(how));
			int dots = 0, stars = 0;
			for (l = js_list(js_get(o, "dots")); js_next(&l, &v);)
				dots++;
			for (l = js_list(js_get(o, "stars")); js_next(&l, &v);)
				stars++;
			A.p[A.n].n = (int)x;
			A.p[A.n].dots = dots;
			A.p[A.n].stars = stars;
			A.p[A.n].lift = (int)num(o, "lift", 0);
			A.p[A.n].counts = js_true(js_get(o, "counts"));
			A.p[A.n].ok = !strcmp(how, "ok");
			A.p[A.n].o = o;
			if (A.p[A.n].ok && A.p[A.n].counts) {
				A.least = stars < A.least ? stars : A.least;
				A.most = stars > A.most ? stars : A.most;
			}
			A.n++;
		}
		if (!end)
			break;
		left -= n + 1;
		line = end + 1;
	}
}

enum { F_MAP = 1, F_MARK, F_MORE, F_PHOTO, F_DROP, F_TRY };
static void fix_draw(scr_t *s)
{
	(void)s;
	char t[400], k[40], q[40];
	const bool comes = job.what == J_OPEN && !job.done;
	if (!comes && A.of != text.t)
		read_fix();
	if (comes || !text.t) {
		ui_note(comes ? "One moment" : "That fix can't be read.");
		return;
	}
	if (A.ok) {
		int y = ui_y();
		const int h = 262;
		ui_plate(y, h, th.card);
		fmt_dm(t, sizeof(t), A.lat, 'N', 'S');
		d_text(&f44b, UI_SIDE + 22, y + 18, t, th.fg);
		fmt_dm(t, sizeof(t), A.lon, 'E', 'W');
		d_text(&f44b, UI_SIDE + 22, y + 74, t, th.fg);
		fmt_grid(t, sizeof(t), (int32_t)lround(A.lat * 1e7), (int32_t)lround(A.lon * 1e7));
		ui_text(&f28, UI_SIDE + 22, y + 138, UI_W - 44, t, th.dim);
		fmt_km(k, sizeof(k), A.within);
		snprintf(t, sizeof(t), "Within %s", k);
		d_text(&f34b, UI_SIDE + 22, y + 182, t, th.fg);
		d_text(&f24, UI_SIDE + 22, y + 222, "19 times out of 20", th.dim);
		ui_space(h + 14);
		if (!A.practice) {
			static const char *const two[2] = { "On the map", "Mark it" };
			static const uint8_t icon[2] = { IC_MAP, IC_PIN_ADD };
			ui_buttons(F_MAP, two, icon, 2, 0);
		}
	} else {
		ui_para(A.said[0] ? A.said : "It was stopped.");
	}
	if (A.practice) {
		fmt_km(k, sizeof(k), fmax(0.05, star_km(A.lat, A.lon, made_up.lat, made_up.lon)));
		snprintf(t, sizeof(t), "That was a practice. The made-up sky was the one over %s, and the answer came out %s from it.", made_up.name, k);
		ui_para(t);
		if (A.n) {
			const double each = num(A.p[0].o, "each_ms", 0), apart = num(A.p[0].o, "apart_ms", 0), reads = num(A.p[0].o, "readings", 0), looks = num(A.p[0].o, "looks", 1);
			snprintf(t, sizeof(t), "The camera took %.0f looks of %.2f s for each photo, %.2f s from one to the next, and the tilt sensor was read %.0f times a second meanwhile. Below is what the "
				 "camera saw in this light: it should be a plain picture, with no stripes.", looks, each / 1000, apart / 1000, reads / fmax(0.1, looks * apart / 1000));
			ui_note(t);
		}
		if (seen_by_day) {
			const int y = ui_y();
			d_image(UI_SIDE + (UI_W - DAY_W) / 2, y, DAY_W, DAY_H, seen_by_day, DAY_W);
			ui_space(DAY_H + 14);
		}
	} else if (A.ok) {
		if (A.nread > 1) {
			fmt_km(k, sizeof(k), fmax(0.05, A.apart));
			snprintf(t, sizeof(t), "The average of %d readings, %d photos in all. They came out %s apart.", A.nread, A.photos, k);
			ui_note(t);
		}
		fmt_km(k, sizeof(k), fmax(0.05, hypot(A.by[0], A.by[1]) / 1000));
		if (A.leaned)
			snprintf(t, sizeof(t), "Hills and deep sea pull \"down\" a little sideways there, which would have moved the fix by %s. That is taken off%s.", k, !A.coarse ? "" :
				 A.lat < -34 && A.lat > -48 && A.lon > 165.5 ? ", by a map with a point every 5.5 km. LINZ's own has one every 1.8 km: get it on the page before" :
				 ", by a map of the whole world, which is coarser than New Zealand's own");
		else
			snprintf(t, sizeof(t), "Hills and deep sea pull \"down\" a little sideways. How much wasn't known for there, so it isn't taken off. The map of the whole world has it: get it on the page before.");
		ui_note(t);
		if (A.most) {
			snprintf(t, sizeof(t), "%s%d to %d stars were named in each photo. The tilt sensor was %.2f" DEG " out, and the turning cancelled that.", A.nread > 1 ? "In the last one " : "", A.least, A.most, A.off_deg);
			ui_note(t);
		}
		if (A.slope > 0.8 && A.level < HIGH && !cfg.chip) {
			snprintf(t, sizeof(t), "What it lay on slopes by %.1f" DEG ". Something more level gives a better fix, and so does High.", A.slope);
			ui_note(t);
		}
		if (A.clock == BY_FINE) {
			fmt_out(k, sizeof(k), A.clock_within);
			snprintf(t, sizeof(t), "The time was the clock on the socket's, as the internet's had set it: right to about %s to the east or west.", k);
			ui_note(t);
		} else if (A.clock != BY_NET)
			ui_note(A.clock == BY_ITSELF ? "The time was the P4's own clock's, as its GPS or a phone had set it: right to about half a second, which is 190 m to the east or west." :
				"The time was the clock chip's, which may be seconds out. Each second is 370 m to the east or west.");
		nav_view_t v;
		if (here(&v) && app_time() && UNIX_2000 + app_time() - A.at < 1800) {	// only to compare with
			fmt_km(k, sizeof(k), fmax(0.05, star_km(A.lat, A.lon, v.pos.lat / 1e7, v.pos.lon / 1e7)));
			snprintf(t, sizeof(t), "The GPS puts you %s from there. It had no part in the fix.", k);
			ui_note(t);
		}
		if (app_time() && UNIX_2000 + app_time() - A.at < 10800 && A.nread < 8) {
			ui_space(8);
			static const char *const one[1] = { "Take another reading here" };
			static const uint8_t icon[1] = { IC_PLUS };
			ui_buttons(F_MORE, one, icon, 1, -1);
			ui_note(A.nread > 1 ? "Each one more sharpens it a little less than the one before." : "A second reading at this same spot, averaged with this one, brings it about a quarter closer.");
		}
	}
	if (A.n && !A.practice) {
		ui_head("Its photos");
		ui_card();
		for (int i = 0; i < A.n; i++) {
			snprintf(k, sizeof(k), "Photo %d", A.p[i].n);
			if (A.p[i].ok)
				snprintf(q, sizeof(q), "%d stars", A.p[i].stars);
			else
				snprintf(q, sizeof(q), "%d dots", A.p[i].dots);
			ui_row(F_PHOTO, i, &(row_t){ .icon = IC_STAR, .label = k, .sub = !A.p[i].counts ? "Not used" : A.p[i].ok ? NULL : "They match no stars", .value = q, .flags = R_NEXT });
		}
		ui_card_end();
		ui_space(8);
		if (text.kept) {
			snprintf(t, sizeof(t), "All that was measured is in the file stars/%s, %s.", text.name, hw_sd_ok() ? "on the card" : "in the P4's own memory");
			ui_note(t);
			ui_card();
			ui_row(F_DROP, 0, &(row_t){ .icon = IC_TRASH, .label = "Delete this fix" });
			ui_card_end();
		} else {
			ui_note("It couldn't be written down: there may be no room left. It is gone when this page is closed.");
		}
	}
}

static void drop_it(void *c)
{
	(void)c;
	if (job.what != J_NONE) {
		ui_toast("In a moment: it is busy");
		return;
	}
	snprintf(job.name, sizeof(job.name), "%s", text.name);
	(void)job_go(J_DROP);
	looked_ms = 0;
	ui_pop();
}
static void fix_tap(scr_t *s, int id, int arg)
{
	(void)s;
	const int32_t lat = (int32_t)lround(A.lat * 1e7), lon = (int32_t)lround(A.lon * 1e7);
	switch (id) {
	case F_MAP: scr_map_within(lat, lon, (float)(A.within * 1000), "Star fix"); break;
	case F_MARK: {
		app_lock();
		const uint16_t n = navigate_mark_at(lat, lon, "STARS");
		app_unlock();
		if (n)
			ui_toast("Waypoint %03u marked", n);
		else
			ui_toast("Couldn't mark it");
		break;
	}
	case F_MORE:
		b.lv = (uint8_t)A.level;
		b.nbefore = A.nread;
		memcpy(b.before, A.r, sizeof(b.before));
		ui_pop();
		run_start(false, true);
		break;
	case F_PHOTO:
		pic.photo = A.p[arg].n;
		pic.tried = false;
		free(pic.px);
		pic.px = NULL;
		ui_push(&photo_);
		break;
	case F_DROP: ui_confirm("Delete this fix and its photos?", "Delete", true, drop_it, NULL); break;
	default: break;
	}
}
static void fix_close(scr_t *s)
{
	(void)s;
	free(seen_by_day);
	seen_by_day = NULL;
}
static scr_t fix_ = { .title = "Star fix", .draw = fix_draw, .tap = fix_tap, .close = fix_close, .flags = SCR_NOTABS };

// One photo, with the names of its stars
static int shown_photo(void)
{
	for (int i = 0; i < A.n; i++)
		if (A.p[i].n == pic.photo)
			return i;
	return -1;
}
static void photo_draw(scr_t *s)
{
	(void)s;
	char t[200];
	const int i = shown_photo();
	if (i < 0)
		return;
	const int y = ui_y(), x = UI_SIDE + (UI_W - PIC_W) / 2;
	const float by = (float)PIC_W / SKY_W;
	if (pic.px) {
		d_image(x, y, PIC_W, PIC_H, pic.px, PIC_W);
		if (th_night)
			d_redden(x, y, PIC_W, PIC_H, RED_PHOTO);
	} else {
		d_fill(x, y, PIC_W, PIC_H, RGB(8, 10, 14));
	}
	static float at[STAR_DOTS][3];
	int n = 0;
	js_t l = js_list(js_get(A.p[i].o, "dots")), v, e, q;
	while (n < STAR_DOTS && js_next(&l, &v)) {
		double d[3] = { 0, 0, 0 };
		e = js_list(v);
		for (int k = 0; k < 3 && js_next(&e, &q); k++)
			(void)js_number(q, &d[k]);
		for (int k = 0; k < 3; k++)
			at[n][k] = (float)d[k];
		// (the picture is so small here that it hardly shows them)
		d_disc((float)x + at[n][0] * by, (float)y + at[n][1] * by, 1.0f + 0.7f * log10f(1 + at[n][2] / fmaxf(1, at[0][2]) * 1000), th_night ? th.fg : RGB(236, 240, 255));
		n++;
	}
	const uint16_t c = th_night ? th.fg : RGB(255, 196, 90);
	l = js_list(js_get(A.p[i].o, "stars"));
	while (js_next(&l, &v)) {
		double d[2] = { -1, -1 };
		e = js_list(v);
		for (int k = 0; k < 2 && js_next(&e, &q); k++)
			(void)js_number(q, &d[k]);
		if (d[0] < 0 || d[0] >= n || d[1] < 0 || d[1] >= star_count())
			continue;
		const float sx = (float)x + at[(int)d[0]][0] * by, sy = (float)y + at[(int)d[0]][1] * by;
		const char *who = star_name((int)d[1]);
		d_ring(sx, sy, 8, 1.6f, c);
		if (who[0]) {
			const int w = d_textw(&f24, who), tx = sx + 12 + (float)w > (float)(x + PIC_W) ? (int)sx - 12 - w : (int)sx + 12, ty = (int)sy - 16;
			d_glow(&f24, tx, ty, who, 0);
			d_text(&f24, tx, ty, who, c);
		}
	}
	ui_space(PIC_H + 14);
	const double each = num(A.p[i].o, "each_ms", 0), looks = num(A.p[i].o, "looks", 1);
	snprintf(t, sizeof(t), "%d dots of light were found, and %d of them are stars that it knows, each with a ring. %.0f looks of %.2f s are laid on top of one another here.", A.p[i].dots, A.p[i].stars, looks, each / 1000);
	ui_note(t);
	if (A.p[i].ok) {
		snprintf(t, sizeof(t), "The stars are within %.2f of a dot of where they should be, on average.", num(A.p[i].o, "rms", 0));
		ui_note(t);
	}
}
static void photo_tick(scr_t *s)
{
	(void)s;
	if (!pic.tried && job.what == J_NONE && text.kept) {
		snprintf(job.name, sizeof(job.name), "%s", text.name);
		pic.tried = job_go(J_LOOK);
	}
}
static void photo_close(scr_t *s)
{
	(void)s;
	pic.photo = 0;				// (one that is being read is for nobody now)
	free(pic.px);
	pic.px = NULL;
}
static scr_t photo_ = { .title = "Photo", .draw = photo_draw, .tick = photo_tick, .close = photo_close, .flags = SCR_NOTABS | SCR_WIDE };

// ---- The maps of how gravity leans, onto the card ---------------------------------------------------------------------------------
#define FROM "https://raw.githubusercontent.com/cheeseoverdose/tropo-tab/main/app/src/main/assets/"
static struct { uint8_t what, again; bool lent, asked; uint32_t since, have, all, moved_ms; char said[160]; } get;	// what: 0 nothing, 1 New Zealand's, 2 the world's
static void get_over(const char *say_)
{
	if (get.lent)
		webtask_lend(&get, false);
	memset(&get, 0, sizeof(get));
	snprintf(get.said, sizeof(get.said), "%s", say_);
	looked_ms = 0;
	ui_dirty();
}
static void get_start(void)
{
	if (get.what) {
		webnet_save_stop();
		get_over("Stopped.");
		return;
	}
	if (!hw_sd_ok()) {
		ui_toast("They go on the card, and there is none in the P4");
		return;
	}
	if (!net_up()) {
		ui_toast("The P4 isn't on the internet: pick a network in Settings > Wi-Fi");
		return;
	}
	memset(&get, 0, sizeof(get));
	get.what = nz_card ? 2 : 1;
	get.since = hw_ms();
	ui_dirty();
}
static void get_poll(void)
{
	char p[160];
	web_save_t s;
	if (!get.what)
		return;
	const char *name_ = get.what == 1 ? NZ_MAP : ALL_MAP;
	net_use();
	if (!get.asked) {
		if (!map_path(p, sizeof(p), name_, true)) {
			get_over("There is no card in the P4.");
			return;
		}
		if (get.lent || webtask_lend(&get, true)) {
			char url[200];
			get.lent = true;
			webnet_save_stop();
			snprintf(url, sizeof(url), FROM "%s", name_);
			get.asked = webnet_save(url, NULL, p, name_);
			get.have = get.all = 0;
			get.moved_ms = hw_ms();
		}
		if (!get.asked && hw_ms() - get.since > 15000u)
			get_over("The P4's web part is busy. Try again in a moment.");
		return;
	}
	webnet_saving(&s);
	if (s.state == SAVE_GOING && hw_ms() - get.moved_ms < 60000u) {
		if (s.have != get.have) {
			get.have = s.have;
			get.all = s.all;
			get.moved_ms = hw_ms();
			ui_dirty();
		}
		return;
	}
	const bool there = s.state == SAVE_DONE;
	snprintf(p, sizeof(p), "%.150s", s.state == SAVE_BROKE && s.why[0] ? s.why : "It didn't come.");
	webnet_save_stop();
	get.asked = false;
	get.since = hw_ms();
	if (there && get.what == 1) {
		get.what = 2;
		get.again = 0;
	} else if (there) {
		get_over("Both maps are on the card.");
		if (!ui_shown(&main_))
			ui_toast("The maps for Star fix are on the card");
	} else if (get.again++ >= 2) {
		get_over(p);
	}
}

// ---- Its page ------------------------------------------------------------------------------------------------------------------------
enum { M_LEVEL = 1, M_GO, M_TRY, M_CLOCK, M_MAPS, M_BEEPS, M_FIX };
static void told(int id, int icon, const char *label, const char *what, bool warn)	// a row with as many small lines as it takes. id 0: it only says something
{
	const int tw = UI_W - 80 - 20, h = 14 + f28.line + d_wrap(&f24, 0, 0, tw, what, 0, 0, false, false) + 18, y = ui_y();
	ui_cut(y);
	if (ui_visible(y, h)) {
		ui_plate(y, h, id && ui_down(id, 0) ? th.press : th.card);
		d_icon(icon, 48, UI_SIDE + 16, y + 18, warn ? th.warn : th_night ? th.fg : th.acc);
		ui_text(&f28, UI_SIDE + 80, y + 14, tw, label, warn ? th.warn : th.fg);
		(void)d_wrap(&f24, UI_SIDE + 80, y + 14 + f28.line, tw, what, th.dim, 0, false, true);
		if (id)
			ui_zone(id, 0, UI_SIDE, y, UI_W, h, 0);
	}
	ui_space(h + 10);
}
static void main_draw(scr_t *s)
{
	(void)s;
	char t[240], k[48], ago[24];
	ui_para("The P4 photographs the stars, names them, and works out where you are. No GPS, phone network or internet: it needs a clear, dark sky and the right time.");
	ui_head("Accuracy");
	ui_card();
	for (int i = 0; i < LEVELS; i++)
		ui_row(M_LEVEL, i, &(row_t){ .label = level[i].name, .sub = level[i].says, .flags = (uint16_t)(cfg.level == i ? R_CHECK | R_STRONG : 0) });
	ui_card_end();
	ui_space(6);
	if (cfg.level >= HIGH)
		ui_note("You need a thin book, or anything else about 1 cm thick.");
	else if (!cfg.way_sure || !cfg.chip)
		ui_note("The first fix takes two photos more, with a thin book under one end, then one side. They show how the camera and the tilt sensor sit in your P4.");
	static const char *const two[2] = { "Start", "Practice" };
	static const uint8_t icon[2] = { IC_STAR, IC_PLAY };
	ui_buttons(M_GO, two, icon, 2, 0);
	ui_note("A practice goes through all of it indoors, in the light: the P4's own camera and tilt sensor, with a made-up sky.");
	ui_head("Before you start");
	const clk_t c = the_time();
	if (c.by == BY_NET) {
		app_fmt_ago(c.at, ago, sizeof(ago));
		snprintf(t, sizeof(t), "Compared with the internet's %s.", ago);
	} else if (c.by == BY_FINE) {
		fmt_out(k, sizeof(k), c.within);
		snprintf(t, sizeof(t), "The clock on the socket's: right to about %s.%s", k, net_up() ? " Tap to compare it with the internet's." : "");
	} else if (c.by == BY_ITSELF) {
		snprintf(t, sizeof(t), "As the GPS or a phone set it: right to about half a second, which is 190 m. Tap to compare it with the internet's.");
	} else {
		snprintf(t, sizeof(t), "It may be seconds out, and each is 370 m. Join Wi-Fi once, or let the GPS set it.");
	}
	told(M_CLOCK, c.by >= BY_ITSELF ? IC_CLOCK : IC_WARN, "Clock", t, c.by < BY_ITSELF);
	hw_fine_t fine;
	hw_fine(&fine);
	if (fine.there) {			// (one that isn't plugged in isn't spoken of)
		fine_says(t, sizeof(t), &fine);
		const bool unset = fine.lost || !fc.set;
		told(0, unset ? IC_WARN : IC_CLOCK, "Clock on the socket", t, unset);
	}
	told(0, IC_CAMERA, "Camera", cfg.f > 0 ? "Its lens has been measured by the stars." : "Its lens isn't known yet. The first fix measures it by the stars.", false);
	if (!hw_motion_present()) {
		snprintf(t, sizeof(t), "It doesn't answer, and there is no fix without it.");
	} else if (cfg.chip) {
		fmt_at(k, sizeof(k), UNIX_2000 + cfg.chip_t);
		snprintf(t, sizeof(t), "Last measured by the stars: %s. Every fix uses that.", k);
	} else {
		snprintf(t, sizeof(t), "Not measured yet. The first fix does that, with a thin book.");
	}
	told(0, hw_motion_present() ? IC_COMPASS : IC_WARN, "Tilt sensor", t, !hw_motion_present());
	if (get.what) {
		const uint32_t all = get.all ? get.all : get.what == 1 ? 1465054u : 18675394u;
		snprintf(t, sizeof(t), "Fetching %s: %.1f of %.1f MB. Tap to stop.", get.what == 1 ? "New Zealand's" : "the world's", get.have / 1e6, all / 1e6);
	} else if (nz_card && all_card) {
		snprintf(t, sizeof(t), "LINZ's map of New Zealand and one of the whole world are on the card.");
	} else {
		snprintf(t, sizeof(t), "%s Tap to get all of LINZ's map and the whole world's: 20 MB, onto the card.", nz_card ? "LINZ's map of New Zealand is on the card." : "The North Island's is in the P4, every 1.8 km, and the South Island's every 5.5 km.");
	}
	told(nz_card && all_card && !get.what ? 0 : M_MAPS, nz_card && all_card ? IC_WORLD : IC_DOWNLOAD, "How gravity leans", t, false);
	ui_row(M_BEEPS, 0, &(row_t){ .icon = IC_VOLUME, .label = "Beeps", .sub = "They say when to turn it", .flags = (uint16_t)(R_SWITCH | (cfg.quiet ? 0 : R_ON)) });
	if (get.said[0]) {
		ui_space(6);
		ui_note(get.said);
	}
	ui_head("Your fixes");
	if (nlist) {
		ui_card();
		for (int i = 0; i < nlist; i++) {
			const item_t *l = &list[i];
			char in[16] = "";
			fmt_at(k, sizeof(k), l->at);
			if (l->ok) {
				const double la = fabs(l->lat) + 0.05 / 60, lo = fabs(l->lon) + 0.05 / 60;
				snprintf(t, sizeof(t), "%d" DEG "%04.1f'%c %d" DEG "%04.1f'%c  " T_DOT "  %s", (int)la, floor((la - (int)la) * 600) / 10, l->lat < 0 ? 'S' : 'N', (int)lo, floor((lo - (int)lo) * 600) / 10,
					 l->lon < 0 ? 'W' : 'E', level[l->level & 3].name);
				fmt_km(in, sizeof(in), l->within);
			}
			ui_row(M_FIX, i, &(row_t){ .icon = IC_STAR, .label = k, .sub = l->ok ? t : "No fix", .value = in[0] ? in : NULL, .flags = R_NEXT });
		}
		ui_card_end();
	} else {
		ui_note(listed ? "None yet." : "One moment");
	}
	ui_head("How to get a good fix");
	static const char *const how[] = {
		"1. Wait for a clear, dark sky, about an hour and a half after sunset. Keep away from lights and trees, and from a bright Moon if you can.",
		"2. Find something solid: a table, a deck, a wall or hard ground. Not a boat, and not a car.",
		"3. Let the P4 cool for 10 minutes where you will use it. Its tilt sensor drifts while it cools.",
		"4. Tap Start, lay it on its back and let go. The screen goes black while the camera looks. Until it beeps, don't touch it or the table, and don't lean over it.",
		"5. When it beeps, turn it a quarter turn on the spot and let go. It sees that it lies still, and takes the next photo by itself.",
		"6. For High and Super high it says when to put a thin book under one end or side. The stars then show how true the tilt sensor is.",
	};
	for (size_t i = 0; i < sizeof(how) / sizeof(how[0]); i++)
		ui_para(how[i]);
	ui_note("One beep: a quarter turn. Two: half-way round. Three: the book. A low one: leave it where it is, that photo is taken again.");
	ui_note("The turning matters most. A tilt sensor can be a degree out, which is 111 km. Turning the P4 shows how far out it is, and cancels it.");
	snprintf(t, sizeof(t), "Stars: the Yale Bright Star Catalogue. How gravity leans: %s, and beyond New Zealand EGM2008, of the US National Geospatial-Intelligence Agency.", star_lean_of);
	ui_note(t);
}

static void main_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case M_LEVEL:
		cfg.level = (uint8_t)arg;
		cfg_save();
		ui_dirty();
		break;
	case M_GO: run_start(false, false); break;
	case M_TRY: run_start(true, false); break;
	case M_CLOCK:
		if (net_up()) {
			net_clock_ask();
			ui_toast("Asking the internet's clock");
		} else {
			ui_toast("The P4 isn't on the internet: pick a network in Settings > Wi-Fi");
		}
		break;
	case M_MAPS: get_start(); break;
	case M_BEEPS:
		cfg.quiet = !cfg.quiet;
		cfg_save();
		if (!cfg.quiet)
			sound(S_TURN);
		ui_dirty();
		break;
	case M_FIX:
		if (arg < nlist) {
			if (job.what != J_NONE)
				break;
			free(text.t);
			text = (typeof(text)){ 0 };
			A.of = NULL;
			snprintf(job.name, sizeof(job.name), "%s", list[arg].name);
			(void)job_go(J_OPEN);
			ui_push(&fix_);
		}
		break;
	default: break;
	}
}
static void main_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if ((!looked_ms || hw_ms() - looked_ms > 60000u) && !leaving && job_go(J_LIST))
		looked_ms = ms_mark(hw_ms());
	late_check();
	if (hw_ms() - t > 1000u) {
		t = hw_ms();
		ui_dirty();
	}
}
static void main_show(scr_t *s)
{
	(void)s;
	looked_ms = 0;
}
static scr_t main_ = { .title = "Star fix", .draw = main_draw, .tap = main_tap, .tick = main_tick, .show = main_show };

#ifndef ESP_PLATFORM
// For the tests: what it asks for now, and how often it has asked. 0: nothing
int star_asks(int *turn_, int *lift, bool *stay, bool *flat)
{
	static uint32_t was;
	static int n;
	if (b.st != ST_SETTLE)
		return 0;
	if (wait_.from != was) {
		was = wait_.from;
		n++;
	}
	*turn_ = b.now.s.turn;
	*lift = b.now.s.lift;
	*stay = b.now.stay;
	*flat = b.now.flat;
	return n;
}
bool star_going(void) { return b.st != ST_NONE; }
int star_clock(double *now, double *within)	// which clock a fix would go by (BY_*), what that says now, and how far out it says it may be, ms
{
	const clk_t c = the_time();
	*now = unix_of(&c, hw_ms(), 0);
	*within = c.within;
	return c.by;
}
#endif
bool star_dark(void) { return b.dark; }

void scr_star_open(void)
{
	cfg_load();
	photo_also(star_work);
	get.said[0] = 0;
	if (!get.what)
		main_.scroll = 0;
	ui_push(&main_);
}
