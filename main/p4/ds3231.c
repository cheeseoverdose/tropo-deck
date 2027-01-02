// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DS3231 on a socket beside the header (ds3231.h): found, watched for the moment one of its seconds begins, and set
// at such a moment.
#include "ds3231.h"
#include <string.h>

// The chip, as its data sheet has it (Analog Devices', once Maxim's). The cheaper DS3231M has the same registers
#define DS		0x68
#define R_TIME		0x00		// seconds, minutes, hours, day of the week, day, month, year: two digits each, one in each half of a byte
#define R_CONTROL	0x0E
#define C_STANDS	0x80		// ... on its battery it doesn't count
#define R_STATUS	0x0F
#define S_STOOD		0x80		// it hasn't counted for a while since this was last taken back: what it says isn't the time
#define S_32K		0x08		// (one of its pins gives 32 kHz: left as it is)

#define LOOK_MS		2000u		// one is looked for this often,
#define SEEN_MS		10000u		// ... and asked this often whether it is still there
#define WATCH_MS	300000u		// its seconds are watched this often: the P4's own clock carries on from that, and is 6 ms out by then
#define GAP_MS		60u		// two looks further apart than this don't say when a second began,
#define LONG_MS		2500u		// ... and they are watched for this long at the most
#define AHEAD_MS	25u		// to set it, a second that begins within this is waited for on the spot,
#define LEAD_US		330		// ... and the writing begins this long before: the chip takes its seconds at the 27th beat of the wires' clock
#define UNIX_2000	946684800ull

enum { D_NONE, D_REST, D_WATCH, D_SET, D_CHECK };	// none is there; one is, and is left alone; its seconds are watched; it is being set; ... and looked at after

static bool get(const ds_t *d, uint8_t reg, uint8_t *v, int n) { return kb_wire_get(d->w, DS, reg, v, n); }
static bool put(const ds_t *d, uint8_t reg, const uint8_t *v, int n) { return kb_wire_put(d->w, DS, reg, v, n); }

// ---- Its seven bytes, and the seconds since 2000 --------------------------------------------------------------------
static int two(uint8_t b) { return (b >> 4) * 10 + (b & 15); }
static uint8_t as_two(int v) { return (uint8_t)(v / 10 << 4 | v % 10); }
static int days_to(int y, int m, int d)		// from 2000-01-01 to that day of the year 2000 + y (up to 2100, which isn't a leap year)
{
	static const uint16_t before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
	return y * 365 + (y + 3) / 4 + before[m - 1] + (m > 2 && y % 4 == 0) + d - 1;
}
// False: that isn't a time, or it is one before 2026: what the chip says when nobody has set it
static bool time_of(const uint8_t *b, uint32_t *t)
{
	for (int i = 0; i < 7; i++)
		if (i != 3 && (b[i] & 15) > 9)
			return false;
	const int s = two(b[0]), mi = two(b[1]), d = two(b[4] & 0x3F), mo = two(b[5] & 0x1F), y = two(b[6]);
	// (somebody else may have set it to count twelve hours twice a day)
	const int h = b[2] & 0x40 ? two(b[2] & 0x1F) % 12 + (b[2] & 0x20 ? 12 : 0) : two(b[2] & 0x3F);
	if (s > 59 || mi > 59 || h > 23 || d < 1 || d > 31 || mo < 1 || mo > 12 || y < 26 || y > 99)
		return false;
	*t = (uint32_t)days_to(y, mo, d) * 86400u + (uint32_t)(h * 3600 + mi * 60 + s);
	return true;
}
static void bytes_of(uint32_t t, uint8_t *b)
{
	const int days = (int)(t / 86400u), s = (int)(t % 86400u);
	int y = 0, m = 1;
	while (y < 99 && days_to(y + 1, 1, 1) <= days)
		y++;
	while (m < 12 && days_to(y, m + 1, 1) <= days)
		m++;
	b[0] = as_two(s % 60);
	b[1] = as_two(s / 60 % 60);
	b[2] = as_two(s / 3600);		// (24 hours in a day)
	b[3] = (uint8_t)((days + 6) % 7 + 1);	// 1: Sunday. Nothing here reads it
	b[4] = as_two(days - days_to(y, m, 1) + 1);
	b[5] = as_two(m);
	b[6] = as_two(y);
}

// ---- From one state to the next ---------------------------------------------------------------------------------------
static void rest(ds_t *d, uint32_t ms)
{
	d->st = D_REST;
	d->due_ms = ms + WATCH_MS;
	d->seen_ms = ms;
}
static void watch_from(ds_t *d, uint32_t ms, int st)
{
	d->st = (uint8_t)st;
	d->last = -1;
	d->moved = false;
	d->since_ms = ms;
}
static void missed(ds_t *d, uint32_t ms)	// it didn't answer. Three times in a row: it has been taken off
{
	if (++d->misses == 1)
		kb_wire_clear(d->w);
	if (d->misses < 3)
		return;
	const kb_wires_t *w = d->w;
	const uint16_t sets = d->said.sets;
	ds_start(d, w);
	d->said.sets = sets;
	d->due_ms = ms_mark(ms + LOOK_MS);
}

// One is looked for. It is told to count on its battery too, if somebody has told it not to; and whether it has kept the time is asked
static bool found(ds_t *d)
{
	uint8_t v[2], b[7];
	uint32_t t;
	if (!get(d, R_CONTROL, v, 2))
		return false;
	if (v[0] & C_STANDS) {
		v[0] &= (uint8_t)~C_STANDS;
		(void)put(d, R_CONTROL, v, 1);
	}
	d->kept = !(v[1] & S_STOOD) && get(d, R_TIME, b, 7) && time_of(b, &t);
	d->said.there = true;
	d->said.has = false;			// (what it says, and when, isn't known before one of its seconds has begun;
	d->said.lost = !d->kept;		// ... that it hasn't the time is known at once)
	d->misses = 0;
	return true;
}

// It didn't take what it was told, or its seconds can't be caught: twice more, then it is left as it is, and what it says isn't gone by
static void again(ds_t *d, uint32_t ms)
{
	if (++d->tries < 3) {
		d->st = D_SET;
		return;
	}
	d->want = false;
	d->said.has = false;
	d->said.lost = true;
	rest(d, ms);
}

// It has been set, and one of its seconds has begun since, between two looks gap apart, the second of them now: the second t, it says. That is to be
// so many whole seconds after the one it was told, to the moment
static void checked(ds_t *d, uint32_t ms, uint32_t gap, uint32_t t)
{
	const uint64_t says = (UNIX_2000 + t) * 1000ull;
	const int64_t by = (int64_t)(gap / 2 + 3);
	int64_t late = by + 1;
	if (d->kept && says >= d->told_ms)
		late = (int64_t)(uint32_t)(ms - gap / 2 - d->told_at) - (int64_t)(says - d->told_ms);
	if (late < -by || late > by) {
		again(d, ms);
		return;
	}
	d->said.unix_ms = says;
	d->said.at = d->told_at + (uint32_t)(says - d->told_ms);	// as it was set, which is to the millisecond: closer than two looks say it
	d->said.about_ms = 3;
	d->said.has = true;
	d->said.lost = false;
	d->said.sets++;
	d->want = false;
	rest(d, ms);
}

// Its seconds are looked at until they change: one of them began between that look and the one before
static void watch(ds_t *d, uint32_t ms)
{
	uint8_t s, v, b[7];
	uint32_t t = 0;
	if (!get(d, R_TIME, &s, 1)) {
		missed(d, ms);
		return;
	}
	d->misses = 0;
	const int was = d->last;
	const uint32_t gap = ms - d->last_ms;
	d->last = s;
	d->last_ms = ms;
	if (was < 0 || s == was || gap > GAP_MS) {
		d->moved = d->moved || (was >= 0 && s != was);
		if (ms - d->since_ms < LONG_MS)
			return;
		// for too long. They don't change: it doesn't count. Or they do, and this task hasn't had the time to look often enough
		if (d->st == D_CHECK) {
			again(d, ms);
			return;
		}
		if (!d->moved) {
			d->kept = d->said.has = false;
			d->said.lost = true;
		}
		rest(d, ms);
		if (!d->said.has && !d->said.lost)	// (still nothing is known of it: again in a moment, not in five minutes)
			d->due_ms = ms + LOOK_MS;
		return;
	}
	// all of what it says, which is taken as it is asked: still the second that has just begun. And whether it has stood still meanwhile
	if (!get(d, R_TIME, b, 7) || !get(d, R_STATUS, &v, 1)) {
		missed(d, ms);
		return;
	}
	if (b[0] != s) {			// (the next one already: this task was held up. Once more)
		d->last = -1;
		return;
	}
	d->kept = !(v & S_STOOD) && time_of(b, &t);
	if (d->st == D_CHECK) {
		checked(d, ms, gap, t);
		return;
	}
	if (d->kept) {
		d->said.unix_ms = (UNIX_2000 + t) * 1000ull;
		d->said.at = ms - gap / 2;
		d->said.about_ms = (uint16_t)(gap / 2 + 2);
	}
	d->said.has = d->kept;
	d->said.lost = !d->kept;
	rest(d, ms);
}

// It is set as a second begins: what is written into its seconds starts its count of that second
static void set(ds_t *d, uint32_t ms, bool calm)
{
	const uint64_t now = d->want_ms + (uint32_t)(ms - d->want_at);	// the time, as whoever asked has it
	const uint32_t to = 1000u - (uint32_t)(now % 1000u);		// the next second begins in so many ms,
	const uint64_t next = now / 1000u + 1;				// ... and is this one
	uint8_t b[7], v = 0;
	if (next < UNIX_2000 + (uint64_t)days_to(26, 1, 1) * 86400u || next >= UNIX_2000 + (uint64_t)days_to(100, 1, 1) * 86400u) {
		d->want = false;		// before 2026 or after 2099: not a time that it is given
		rest(d, ms);
		return;
	}
	if (!calm || to > AHEAD_MS)
		return;
	bytes_of((uint32_t)(next - UNIX_2000), b);
	// (ms is the millisecond that has begun: half of one is gone, on average)
	d->w->wait_us((int)to * 1000 - 500 - LEAD_US);
	bool ok = put(d, R_TIME, b, 7) && get(d, R_STATUS, &v, 1);
	v &= S_32K;				// it has the time now: that it had stood still is taken back
	ok = ok && put(d, R_STATUS, &v, 1);
	if (!ok) {
		missed(d, ms);
		return;
	}
	d->misses = 0;
	d->told_ms = next * 1000u;
	d->told_at = ms + to;
	watch_from(d, ms, D_CHECK);
}

// ---- For the task that has the wires ----------------------------------------------------------------------------------
void ds_start(ds_t *d, const kb_wires_t *w)
{
	memset(d, 0, sizeof(*d));
	d->w = w;
	d->last = -1;
}

bool ds_there(const kb_wires_t *w)
{
	uint8_t v;
	return kb_wire_get(w, DS, R_STATUS, &v, 1);
}

void ds_set(ds_t *d, uint64_t unix_ms, uint32_t at)
{
	if (!d->said.there)
		return;
	d->want = true;
	d->want_ms = unix_ms;
	d->want_at = at;
	d->tries = 0;
}

bool ds_poll(ds_t *d, uint32_t ms, bool calm)
{
	const hw_fine_t was = d->said;
	uint8_t v;
	switch (d->st) {
	case D_NONE:
		if (d->due_ms && ms_ahead(ms, d->due_ms))	// (0: it hasn't been looked for yet)
			break;
		d->due_ms = ms_mark(ms + LOOK_MS);
		if (found(d))
			watch_from(d, ms, D_WATCH);
		else		// (one that the P4 left in the middle of a byte, when it was started afresh, holds a wire down until it is through with it)
			kb_wire_clear(d->w);
		break;
	case D_REST:
		if (d->want) {
			d->st = D_SET;
		} else if (!ms_ahead(ms, d->due_ms)) {
			watch_from(d, ms, D_WATCH);
		} else if (ms - d->seen_ms >= SEEN_MS) {
			d->seen_ms = ms;
			if (!get(d, R_STATUS, &v, 1)) {
				d->seen_ms = ms - SEEN_MS + 100u;	// (and again in a moment)
				missed(d, ms);
			} else {
				d->misses = 0;
				if (v & S_STOOD) {	// it has been without its supply and its battery: what it said isn't the time any more
					d->kept = d->said.has = false;
					d->said.lost = true;
				}
			}
		}
		break;
	case D_WATCH:
	case D_CHECK:
		watch(d, ms);
		break;
	default:
		set(d, ms, calm);
		break;
	}
	const hw_fine_t *n = &d->said;
	return n->there != was.there || n->has != was.has || n->lost != was.lost || n->unix_ms != was.unix_ms || n->at != was.at || n->about_ms != was.about_ms ||
	       n->sets != was.sets;
}
