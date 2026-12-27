// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Pictures out of a tone's frequency (tvrx.h). Places in it are counted at 12000 a second, three to each value that
// comes, with straight lines between them: a dot of the finest mode is 0.19 ms wide
#include "tvrx.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define FS	12			// places a millisecond
#define CAP	(8720u * TVRX_BLOCK)	// values kept: the longest mode's picture, and ten seconds more
#define F_SYNC	1200.0f
#define F_BLACK	1500.0f
#define F_WHITE	2300.0f
#define F_LEAD	1900.0f
#define LEAD	(150 * FS)		// this much of the leader is looked at before a header's first bit
#define BIT	(30 * FS)
#define M20	(20 * FS)
#define NEED	(300 * FS + BIT)	// from the first bit's edge to the end of the last, and a little
#define STEP	4800			// a header is looked for in this much at a time
#define LOST	15			// syncs missed in a row: the picture has gone
#define GAP	2000u			// more values missing than this: so has it
#define LINES	256			// the most a mode has, of its own (PD's are two rows each)
#define WORK	(LEAD + STEP + NEED + 64)

enum { Y0, Y1, RY, BY, RED, GREEN, BLUE, C36, PARTS };
typedef struct {
	float line_ms, sync_at, sync_ms, first_ms;	// a line, its sync and where in it, what is before the first line
	struct { uint8_t what; float at, ms; } scan[4];
} timing_t;
#define PD(s)		{ 22.08f + 4 * (s), 0, 20, 0, { { Y0, 22.08f, s }, { RY, 22.08f + (s), s }, { BY, 22.08f + 2 * (s), s }, \
			  { Y1, 22.08f + 3 * (s), s } } }
#define MARTIN(s)	{ 7.15f + 3 * (s), 0, 4.862f, 0, { { GREEN, 5.434f, s }, { BLUE, 6.006f + (s), s }, { RED, 6.578f + 2 * (s), s } } }
#define SCOTTIE(s)	{ 13.5f + 3 * (s), 3 + 2 * (s), 9, 9, { { GREEN, 1.5f, s }, { BLUE, 3 + (s), s }, { RED, 13.5f + 2 * (s), s } } }
static const timing_t timing[TV_MODES] = {
	{ 150, 0, 9, 0, { { Y0, 12, 88 }, { C36, 106, 44 } } },
	{ 300, 0, 9, 0, { { Y0, 12, 138 }, { RY, 156, 69 }, { BY, 231, 69 } } },
	MARTIN(146.432f), MARTIN(73.216f), SCOTTIE(138.24f), SCOTTIE(88.064f), SCOTTIE(345.6f),
	PD(91.52f), PD(170.24f), PD(121.6f), PD(183.04f),
};
const tv_mode_t tv_modes[TV_MODES] = {
	{ "Robot 36", 8, 320, 240, 36000 }, { "Robot 72", 12, 320, 240, 72000 },
	{ "Martin 1", 44, 320, 256, 114290 }, { "Martin 2", 40, 320, 256, 58060 },
	{ "Scottie 1", 60, 320, 256, 109633 }, { "Scottie 2", 56, 320, 256, 71098 }, { "Scottie DX", 76, 320, 256, 268886 },
	{ "PD 50", 93, 320, 256, 49684 }, { "PD 90", 99, 320, 256, 89989 }, { "PD 120", 95, 640, 496, 126103 },
	{ "PD 180", 96, 640, 496, 187052 },
};
static bool pairs(int m) { return m >= TV_PD50; }
static int lines_of(int m) { return pairs(m) ? tv_modes[m].h / 2 : tv_modes[m].h; }

struct tvrx {
	tvrx_got_t got;
	void *ctx;
	uint8_t *v;			// value k is at k % CAP
	uint32_t n;			// how many there have been
	uint32_t next;			// the number the next block's first should have
	bool any, sent, quit;
	uint32_t lost, pictures;
	uint8_t state;
	int64_t search;			// listening: a header may begin from here on
	// the picture: line k begins at t0 + (period + slope) k + shift
	int8_t mode;
	bool pic_sent, cut;
	float off;			// how far off tune it is
	double t0, period;
	float shift, slope;
	uint16_t done, again, missed, nsync;
	bool synced[LINES];
	float sync[LINES];		// where its sync was found, from where the plain timing has it
	uint8_t *rgb;
	uint8_t *y36, *c36;		// Robot 36 sends one color with each line, and takes the other from the line beside it
	uint8_t kind36[LINES];		// RY, BY; 0: not read yet
	float part[4][640];
	float w[WORK], c[WORK + 1];	// a stretch of the track, and its running sum
};

// ---- The track ----------------------------------------------------------------------------------------------------
static float value(const tvrx_t *r, int64_t k)
{
	const int64_t oldest = r->n > CAP ? r->n - CAP : 0;
	k = k < oldest ? oldest : k >= r->n ? (int64_t)r->n - 1 : k;
	return k < 0 ? F_LEAD : TVRX_HZ(r->v[k % CAP]);
}
static void load(tvrx_t *r, int64_t from, int n)	// n places of it into r->w
{
	if (n > WORK)
		n = WORK;
	int64_t k = from >= 0 ? from / 3 : -((2 - from) / 3);
	int part = (int)(from - 3 * k);
	float a = value(r, k - 1), b = value(r, k);
	for (int i = 0; i < n; i++) {
		r->w[i] = part == 2 ? b : a + (b - a) * (part ? 2.0f / 3.0f : 1.0f / 3.0f);
		if (++part == 3) {
			part = 0;
			a = b;
			b = value(r, ++k);
		}
	}
}
static int64_t length(const tvrx_t *r) { return 3 * (int64_t)r->n; }

// ---- Its header ---------------------------------------------------------------------------------------------------
static float mean20(const tvrx_t *r, int i) { return (r->c[i + M20] - r->c[i]) / M20 + F_LEAD; }

static bool leader(const tvrx_t *r, int64_t from, int n, float *off)	// 1900 Hz, or what is that with the tuning off
{
	uint16_t many[256] = { 0 };
	int all = 0, half = 0, near = 0, m = 0;
	for (int64_t k = from; k < from + n; k++)
		if (k >= 0 && k < r->n) {
			many[r->v[k % CAP]]++;
			all++;
		}
	if (!all)
		return false;
	for (; m < 255; m++)
		if ((half += many[m]) * 2 >= all)
			break;
	*off = TVRX_HZ(m) - F_LEAD;
	for (int i = m - 23; i <= m + 23; i++)		// (within 150 Hz of that)
		near += i >= 0 && i < 256 ? many[i] : 0;
	return fabsf(*off) <= 200 && near * 10 >= all * 6;
}

static bool begin(tvrx_t *r, int vis, float off, int64_t at)
{
	int m = 0;
	while (m < TV_MODES && tv_modes[m].vis != vis)
		m++;
	if (m == TV_MODES)
		return false;
	const size_t dots = (size_t)tv_modes[m].w * tv_modes[m].h;
	r->rgb = calloc(dots, 3);
	if (m == TV_R36) {
		r->y36 = calloc(dots, 1);
		r->c36 = malloc(dots);
	}
	if (!r->rgb || (m == TV_R36 && (!r->y36 || !r->c36))) {
		free(r->rgb);
		free(r->y36);
		free(r->c36);
		r->rgb = r->y36 = r->c36 = NULL;
		return false;
	}
	memset(r->kind36, 0, sizeof(r->kind36));
	memset(r->synced, 0, sizeof(r->synced));
	r->mode = (int8_t)m;
	r->off = off;
	r->period = (double)timing[m].line_ms * FS;
	r->t0 = (double)at + (double)timing[m].first_ms * FS;
	r->shift = r->slope = 0;
	r->done = r->again = r->missed = r->nsync = 0;
	r->pic_sent = r->sent;
	r->cut = false;
	r->pictures++;
	r->state = TVRX_PICTURE;
	return true;
}

static bool find_header(tvrx_t *r)	// in the next stretch of it. True: there is more to look through
{
	const int64_t end = length(r) - NEED;
	int64_t i = r->search < LEAD ? LEAD : r->search;
	r->search = i;
	if (end <= i)
		return false;
	const int64_t last = end - i > STEP ? i + STEP : end, base = i - LEAD;
	const int n = (int)(last - base) + NEED;
	load(r, base, n);
	r->c[0] = 0;
	for (int k = 0; k < n; k++)
		r->c[k + 1] = r->c[k] + (r->w[k] - F_LEAD);
	for (int q = LEAD; q < (int)(last - base); q++) {
		// the first bit, 1200 Hz (or that with the tuning off), after 150 ms of the leader
		float off;
		if (fabsf(mean20(r, q) - F_SYNC) >= 150 || fabsf(mean20(r, q - LEAD) - F_LEAD) >= 150)
			continue;
		if (!leader(r, (base + q - LEAD) / 3, (LEAD - 5 * FS) / 3, &off)) {
			q += FS - 1;
			continue;
		}
		// its edge: where the tone first falls below half way between the two
		int edge = q - 25 * FS;
		while (edge < q + 5 * FS && r->w[edge] >= F_LEAD + off - 350)
			edge++;
		if (edge == q + 5 * FS)
			edge = q;
		// then seven bits, the lowest first, an even parity and a last one like the first
		bool good = fabsf(mean20(r, edge + 5 * FS) - F_SYNC - off) < 80;
		int bits = 0, ones = 0;
		for (int b = 0; b < 9 && good; b++) {
			const float f = mean20(r, edge + BIT * (b + 1) + 5 * FS) - off;
			if (b == 8)
				good = fabsf(f - F_SYNC) < 80;
			else if (fabsf(f - 1100) < 80)
				bits |= 1 << b, ones++;
			else
				good = fabsf(f - 1300) < 80;
		}
		if (good && ones % 2 == 0 && begin(r, bits & 127, off, base + edge + BIT * 10))
			return true;
		q += 10 * FS - 1;
	}
	r->search = last;
	return last < end;
}

// ---- Its lines ----------------------------------------------------------------------------------------------------
static double line_at(const tvrx_t *r, int k)
{
	return r->t0 + r->period * k + (double)(r->shift + r->slope * (float)k);
}
static float stretch(const tvrx_t *r) { return 1.0f + r->slope / (float)r->period; }

static int up(const void *a, const void *b)
{
	const float x = *(const float *)a, y = *(const float *)b;
	return x < y ? -1 : x > y;
}
static float middle(float *a, int n)	// the median: they are sorted
{
	qsort(a, (size_t)n, sizeof(*a), up);
	return n & 1 ? a[n / 2] : (a[n / 2 - 1] + a[n / 2]) / 2;
}

// The lines' timing from the syncs that were found: where they are, until they span a few lines; then a straight line
// through them, found again without those that are far from it (a burst of noise)
static void fit(tvrx_t *r)
{
	float a[LINES];
	bool keep[LINES];
	int first = -1, last = 0, n = 0, m = lines_of(r->mode);
	for (int k = 0; k < m; k++) {
		keep[k] = r->synced[k];
		if (keep[k]) {
			first = first < 0 ? k : first;
			last = k;
			a[n++] = r->sync[k] - r->slope * (float)k;
		}
	}
	if (!n)
		return;
	if (last - first < 8) {
		r->shift = middle(a, n);
		return;
	}
	float shift = 0, slope = 0;
	for (int go = 0; go < 4; go++) {
		float sk = 0, ss = 0, kk = 0, ks = 0;
		n = 0;
		for (int k = first; k <= last; k++)
			if (keep[k]) {
				sk += (float)k;
				ss += r->sync[k];
				n++;
			}
		if (n < 3)
			return;
		sk /= (float)n;
		ss /= (float)n;
		for (int k = first; k <= last; k++)
			if (keep[k]) {
				kk += ((float)k - sk) * ((float)k - sk);
				ks += ((float)k - sk) * (r->sync[k] - ss);
			}
		slope = kk > 0 ? ks / kk : 0;
		shift = ss - slope * sk;
		n = 0;
		for (int k = first; k <= last; k++)
			if (keep[k])
				a[n++] = fabsf(r->sync[k] - shift - slope * (float)k);
		const float far = fmaxf(1.0f * FS, 3 * middle(a, n));
		for (int k = first; k <= last; k++)
			keep[k] = r->synced[k] && fabsf(r->sync[k] - shift - slope * (float)k) < far;
	}
	if (fabsf(slope) < 0.02f * (float)r->period) {	// (a clock 2 % off isn't slow, it is broken)
		r->shift = shift;
		r->slope = slope;
	}
}

// Line k's sync, near where the timing puts it. False: there is none
static bool find_sync(tvrx_t *r, int k)
{
	const timing_t *t = &timing[r->mode];
	const int n = (int)lroundf(t->sync_ms * FS * stretch(r)), m = 2 * FS, span = (r->nsync < 3 ? 20 : 4) * FS;
	const double expect = line_at(r, k) + (double)(t->sync_at * FS * stretch(r));
	const int64_t lo = (int64_t)floor(expect - span);
	const int len = 2 * span + n + 2 * m;
	if (lo < m || lo - m + len > length(r))
		return false;
	load(r, lo - m, len);
	// Is there one: most of a sync's length at its tone
	float most = 0, in = 0;
	for (int i = 0; i < len; i++) {
		const float f = r->w[i] - r->off;
		r->w[i] = f < 1100 ? 1100 : f > 1700 ? 1700 : f;
	}
	for (int i = m; i < len - m; i++) {
		float g = (1400 - r->w[i]) / 150, h = i - n >= m ? (1400 - r->w[i - n]) / 150 : 0;
		in += (g < 0 ? 0 : g > 1 ? 1 : g) - (h < 0 ? 0 : h > 1 ? 1 : h);
		most = in > most ? in : most;
	}
	if (most < 0.5f * (float)n)
		return false;
	// It is timed by its end, the step up from its tone to the one after: the first line's comes straight after the
	// header's last bit, the same tone, so that only its end marks it
	r->c[0] = 0;
	for (int i = 0; i < len; i++)
		r->c[i + 1] = r->c[i] + (r->w[i] - 1400);
	float best = 0, before = 0, after = 0, was = 0;
	int at = -1;
	for (int e = m + n / 2; e <= len - m; e++) {
		const float s = r->c[e + m] - 2 * r->c[e] + r->c[e - m];
		if (at >= 0 && e == at + 1)
			after = s;
		if (s > best) {
			best = s;
			before = was;
			after = 0;
			at = e;
		}
		was = s;
	}
	if (at < 0 || best < (float)(2 * m) * 120)	// (240 Hz at the least)
		return false;
	const float d = before - 2 * best + after;
	const float bit = at > m + n / 2 && at < len - m && d < 0 ? 0.5f * (before - after) / d : 0;
	const double found = (double)(lo - m) + at + (double)bit - n;
	r->nsync += !r->synced[k];
	r->synced[k] = true;
	r->sync[k] = (float)(found - (double)(t->sync_at * FS) - r->t0 - r->period * k);
	return true;
}

static float sum_to(const tvrx_t *r, float x, int n)	// of the stretch in r->w, up to a place between two
{
	x = x < 0 ? 0 : x > (float)n - 0.001f ? (float)n - 0.001f : x;
	const int i = (int)x;
	return r->c[i] + (x - (float)i) * r->w[i];
}
static void read_scan(tvrx_t *r, int k, float at_ms, float ms, float *out)	// each dot is the mean of the tone across it
{
	const int w = tv_modes[r->mode].w;
	const float far = stretch(r), dot = ms * FS / (float)w * far;
	const double from = line_at(r, k) + (double)(at_ms * FS * far);
	const int64_t base = (int64_t)floor(from) - 1;
	const int n = (int)(ms * FS * far) + 4;
	const float at = (float)(from - (double)base);
	load(r, base, n);
	r->c[0] = 0;
	for (int i = 0; i < n; i++) {
		r->w[i] -= F_LEAD;		// (small sums keep their last digits)
		r->c[i + 1] = r->c[i] + r->w[i];
	}
	float a = sum_to(r, at, n);
	for (int x = 0; x < w; x++) {
		const float b = sum_to(r, at + dot * (float)(x + 1), n);
		const float v = ((b - a) / dot + F_LEAD - r->off - F_BLACK) * (255.0f / (F_WHITE - F_BLACK));
		out[x] = v < 0 ? 0 : v > 255 ? 255 : v;
		a = b;
	}
	// a scan's last 0.4 ms are blurred into the tone after it, often a sync: those dots are as the one before them
	const int edge = (int)lroundf(0.4f * (float)w / ms);
	for (int x = edge > 0 && edge < w / 8 ? w - edge : w; x < w; x++)
		out[x] = out[w - edge - 1];
}

static uint8_t byte_of(float v) { return v <= 0 ? 0 : v >= 254.5f ? 255 : (uint8_t)(v + 0.5f); }
static void put_ycc(uint8_t *o, float y, float by, float ry)
{
	by -= 128;
	ry -= 128;
	o[0] = byte_of(y + 1.402f * ry);
	o[1] = byte_of(y - 0.344136f * by - 0.714136f * ry);
	o[2] = byte_of(y + 1.772f * by);
}

static void pair36(tvrx_t *r, int j)	// its own color, and the other one from a line beside it
{
	const int w = tv_modes[TV_R36].w, h = tv_modes[TV_R36].h;
	if (j < 0 || !r->kind36[j])
		return;
	int o = -1;
	if (j > 0 && r->kind36[j - 1] && r->kind36[j - 1] != r->kind36[j])
		o = j - 1;
	else if (j + 1 < h && r->kind36[j + 1] && r->kind36[j + 1] != r->kind36[j])
		o = j + 1;
	const uint8_t *y = r->y36 + j * w, *c = r->c36 + j * w, *d = o >= 0 ? r->c36 + o * w : NULL;
	for (int x = 0; x < w; x++) {
		const float a = c[x], b = d ? d[x] : 128;
		put_ycc(r->rgb + (j * w + x) * 3, y[x], r->kind36[j] == RY ? b : a, r->kind36[j] == RY ? a : b);
	}
}

static void read_line(tvrx_t *r, int k)
{
	const timing_t *t = &timing[r->mode];
	const int w = tv_modes[r->mode].w;
	if (!r->synced[k]) {
		if (find_sync(r, k)) {
			r->missed = 0;
			fit(r);
		} else {
			r->missed++;
		}
	}
	int at[PARTS];
	memset(at, -1, sizeof(at));
	for (int i = 0; i < 4 && t->scan[i].ms > 0; i++) {
		read_scan(r, k, t->scan[i].at, t->scan[i].ms, r->part[i]);
		at[t->scan[i].what] = i;
	}
	uint8_t *o = r->rgb + (size_t)k * (size_t)w * 3 * (pairs(r->mode) ? 2 : 1);
	if (r->mode == TV_R36) {
		// what is before the color says which it is: 1500 Hz for R-Y, 2300 for B-Y
		float sep = 0;
		load(r, (int64_t)(line_at(r, k) + (double)(101 * FS * stretch(r))), 3 * FS);
		for (int i = 0; i < 3 * FS; i++)
			sep += r->w[i];
		r->kind36[k] = sep / (3 * FS) - r->off < F_LEAD ? RY : BY;
		for (int x = 0; x < w; x++) {
			r->y36[k * w + x] = byte_of(r->part[0][x]);
			r->c36[k * w + x] = byte_of(r->part[1][x]);
		}
		pair36(r, k - 1);
		pair36(r, k);
	} else if (at[RED] >= 0) {
		for (int x = 0; x < w; x++, o += 3) {
			o[0] = byte_of(r->part[at[RED]][x]);
			o[1] = byte_of(r->part[at[GREEN]][x]);
			o[2] = byte_of(r->part[at[BLUE]][x]);
		}
	} else {
		for (int row = 0; row < (pairs(r->mode) ? 2 : 1); row++)
			for (int x = 0; x < w; x++, o += 3)
				put_ycc(o, r->part[at[row ? Y1 : Y0]][x], r->part[at[BY]][x], r->part[at[RY]][x]);
	}
}
static int64_t need(const tvrx_t *r, int k)	// how much of the track there has to be to read line k: its end, and a little
{
	return (int64_t)line_at(r, k + 1) + 3 * FS;	// (its sync, wherever it is looked for, is before that in every mode)
}

// ---- Its end: every line is read again, with the timing of all their syncs -----------------------------------------
static void ending(tvrx_t *r)
{
	if (r->missed >= LOST) {
		// the signal went: the picture ends with the last three lines in a row whose syncs were there (after that noise
		// can pass for one now and then)
		int k = r->done - 1;
		while (k > 1 && !(r->synced[k] && r->synced[k - 1] && r->synced[k - 2]))
			k--;
		r->done = (uint16_t)(k > 1 ? k + 1 : 0);
		r->cut = true;
	}
	fit(r);
	r->again = 0;
	r->state = TVRX_ENDING;
}

static void ended(tvrx_t *r)
{
	const int all = lines_of(r->mode), rows = r->done * (pairs(r->mode) ? 2 : 1), m = r->mode;
	const bool whole = r->done >= all;
	uint8_t *rgb = r->rgb;
	r->rgb = NULL;
	free(r->y36);
	free(r->c36);
	r->y36 = r->c36 = NULL;
	r->search = r->done && !r->quit ? (int64_t)line_at(r, r->done) : length(r);
	if (r->search > length(r))
		r->search = length(r);
	r->quit = false;
	r->state = TVRX_LISTENING;
	if (r->done >= all / 4 && r->got)
		r->got(r->ctx, rgb, tv_modes[m].w, whole ? tv_modes[m].h : rows, m, r->pic_sent, whole);
	else
		free(rgb);		// (too little of one to keep)
}

// ---- What is called -----------------------------------------------------------------------------------------------
tvrx_t *tvrx_new(tvrx_got_t got, void *ctx)
{
	tvrx_t *r = calloc(1, sizeof(*r));
	if (r)
		r->v = malloc(CAP);
	if (!r || !r->v) {
		free(r);
		return NULL;
	}
	r->got = got;
	r->ctx = ctx;
	return r;
}

void tvrx_free(tvrx_t *r)
{
	if (!r)
		return;
	free(r->rgb);
	free(r->y36);
	free(r->c36);
	free(r->v);
	free(r);
}

static void add(tvrx_t *r, const uint8_t *v, uint8_t same, uint32_t n)	// v NULL: n times the same
{
	for (uint32_t i = 0; i < n; i++, r->n++)
		r->v[r->n % CAP] = v ? v[i] : same;
}

void tvrx_block(tvrx_t *r, uint32_t seq, bool sent, const uint8_t *v)
{
	if (r->any && seq != r->next) {	// some were lost, or the radio turned from hearing to sending
		const uint32_t gap = seq - r->next;
		if (seq > r->next)
			r->lost += gap;
		if ((seq < r->next || gap > GAP) && r->state == TVRX_PICTURE)
			ending(r);
		if (seq > r->next)
			add(r, NULL, r->n ? r->v[(r->n - 1) % CAP] : 160, gap < 4000 ? gap : 4000);
	}
	r->any = true;
	r->next = seq + TVRX_BLOCK;
	r->sent = sent;
	add(r, v, 0, TVRX_BLOCK);
	if (r->state != TVRX_LISTENING && length(r) - (int64_t)r->t0 > 3 * (int64_t)(CAP - 8u * TVRX_BLOCK))
		tvrx_stop(r);		// (its beginning is about to be written over: it can't happen to a picture that is one)
}

bool tvrx_work(tvrx_t *r)
{
	const int lines = r->state == TVRX_LISTENING ? 0 : lines_of(r->mode);
	switch (r->state) {
	case TVRX_LISTENING:
		return find_header(r);
	case TVRX_PICTURE:
		for (int i = 0; i < 2 && r->done < lines && r->missed < LOST; i++) {
			if (length(r) < need(r, r->done))
				return false;
			read_line(r, r->done);
			r->done++;
		}
		if (r->done >= lines || r->missed >= LOST)
			ending(r);
		return true;
	default:
		for (int i = 0; i < 2 && r->again < r->done; i++, r->again++)
			if (need(r, r->again) <= length(r) + 30 * FS)
				read_line(r, r->again);
		if (r->again >= r->done)
			ended(r);
		return true;
	}
}

void tvrx_stop(tvrx_t *r)
{
	if (r->state == TVRX_PICTURE)
		ending(r);
	r->quit = r->state == TVRX_ENDING;
	r->search = length(r);
	r->any = false;
}

void tvrx_view(const tvrx_t *r, tvrx_view_t *v)
{
	*v = (tvrx_view_t){ .state = r->state, .mode = -1, .pictures = r->pictures, .lost = r->lost };
	if (r->state == TVRX_LISTENING)
		return;
	v->mode = r->mode;
	v->sent = r->pic_sent;
	v->line = r->done;
	v->lines = (uint16_t)lines_of(r->mode);
	v->w = tv_modes[r->mode].w;
	v->h = tv_modes[r->mode].h;
	v->rgb = r->rgb;
}
