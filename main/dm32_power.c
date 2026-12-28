// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The power that mail goes at (dm32.h), as Tropo Pi has it (its pi/radio_power.py; Tropo's docs/spec/debuglink.md 3.7, 3.8 and 3.16).
// The radio sends each thing at one of its own levels, and which is its own business: packets and the 70 cm link's bursts go at its APRS
// power, DMR data at the power of the channel it is on. Where a level has been picked for mail, that one is put on the radio while
// mail has the radio, and what was there is put back when it no longer has: but only where the radio is still as it was left here, so
// whoever changes it on the radio meanwhile keeps that. What was there is written down before the radio is touched
#include "dm32_own.h"
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SEC_CORE = 0, SEC_APRS_SET = 14 };
enum { APRS_SET = 5, SET_POWER = 24, RADIO_POWER = 7 };
#define CHECK_MS	20000u		// mail's level is on the radio: is it still?
#define VIEW_MS		30000u		// nothing to do: what the radio is at, for the page
#define LINGER_MS	4000u		// mail has let the radio go: its own is put back after this. A gap isn't the end
#define START_MS	8000u		// a radio has just been found: nothing is put back before the others have asked it how it is
#define VERIFY_MS	100u		// a step of its power has been asked for: looked at after this,
#define VERIFY_TRIES	4		// ... so often
#define RETRY_MS	500u
#define BUSY_MS		50u
#define BUSY_MOST	20
#define TRIES		3
#define WAIT_MS		3000u		// mail's frames wait for its level no longer than this
static dm_power_io_t io;
static volatile int level = -1, way;	// mail's; and how it goes
static bool found;
static char uid[26];
static dm_power_hold_t hold;		// what is on the radio by our doing
static bool sure;			// ... and it is known to have it
static int verify;			// looks that are left at a step that was asked for
static bool gave;			// it wouldn't take this one: it keeps its own, and mail goes on
static int gave_how, gave_level;
static int count, seen_level = -1, seen_aprs = -1;	// the radio, as it was last read
static uint32_t seen_hz;
static int tries, busies;
static bool idle, waits;
static uint32_t idle_ms, wait_ms, quiet_until, next_try, next_check, next_view, verify_at;
static dm_power_t P;			// (under the lock)
static EXT_BSS uint8_t in[DL_REPLY_MAX + 1];

static void report(const char *note)	// what the page shows. note NULL: as it was
{
	int own = -1;
	const int here = hold.how == DMP_HERE ? hold.was : seen_level;
	if (way == DMP_HERE)
		own = here;
	else if (hold.how == DMP_APRS || seen_aprs >= 0) {
		const int a = hold.how == DMP_APRS ? hold.was : seen_aprs;
		own = !a ? here : (count && a > count ? count : a) - 1;	// (0: "as channel")
	}
	dm_power_t p;
	dm_lock();
	p = P;
	p.known = found && count > 0;
	p.count = (uint8_t)count;
	p.own = (int8_t)own;
	p.held = hold.how && sure;
	p.tx_hz = seen_hz;
	if (note)
		snprintf(p.note, sizeof(p.note), "%s", note);
	const bool moved = memcmp(&p, &P, sizeof(p)) != 0;
	P = p;
	dm_unlock();
	if (moved)
		dm_changed();
}

static void keep(const dm_power_hold_t *h)
{
	if (io.keep)
		io.keep(h);
}
static void give_up(int how, const char *why)
{
	gave = true;
	gave_how = how;
	gave_level = level;
	verify = 0;
	waits = false;
	tries = 0;
	next_view = dm_ms() + VIEW_MS;
	report(why);
}

static int want(void)			// how mail wants its level on the radio now; DMP_NONE: the radio's own is what there should be
{
	return level < 0 || !io.use ? DMP_NONE : io.use();
}
static bool settled(int how)
{
	return (gave && gave_how == how && gave_level == level) || (hold.how == how && hold.level == level && sure);
}

bool dm32_power_wait(void)
{
	const int how = found ? want() : DMP_NONE;
	if (how == DMP_NONE || settled(how)) {
		waits = false;
		return false;
	}
	if (!waits) {
		waits = true;
		wait_ms = dm_ms();
	} else if (dm_ms() - wait_ms > WAIT_MS) {
		give_up(how, "The radio didn't take mail's power in time: it sends at its own");
		return false;
	}
	return true;
}

// ---- The radio, read ----------------------------------------------------------------------------------------------
static int view(uint8_t section, const char **t)
{
	int got = 0;
	const int st = dm_ask(DL_GET_VIEW, &section, 1, in, DL_REPLY_MAX, &got);
	if (st != DL_OK)
		return st;
	in[got > 0 ? got : 0] = 0;
	*t = got >= 5 ? (const char *)in + 5 : "";
	return DL_OK;
}
static int value(const char *t, const char *name)
{
	char b[16];
	return dm_kv(t, name, b, sizeof(b)) && b[0] ? atoi(b) : -1;
}
static int core(char *where, size_t n)	// its level where it is, how many it has, what it sends on; and where: the place whose power that is
{
	const char *t;
	char a[8] = "", b[8] = "", c[8] = "", hz[16];
	const int st = view(SEC_CORE, &t);
	if (st != DL_OK)
		return st;
	count = value(t, "power_count");
	count = count < 0 ? 0 : count;
	seen_level = value(t, "power");
	seen_hz = dm_kv(t, "tx_hz", hz, sizeof(hz)) ? (uint32_t)strtoul(hz, NULL, 10) : 0;
	if (where && value(t, "vfo") == 1) {	// (its own power, whatever it is tuned to)
		dm_kv(t, "vfo_index", a, sizeof(a));
		snprintf(where, n, "vfo %s", a);
	} else if (where) {			// (the same channel, whatever moves its frequencies for now)
		dm_kv(t, "zone_index", a, sizeof(a));
		dm_kv(t, "zone_pos", b, sizeof(b));
		dm_kv(t, "channel_number", c, sizeof(c));
		snprintf(where, n, "ch %s %s %s", a, b, c);
	}
	return DL_OK;
}
static int aprs(void)
{
	const char *t;
	const int st = view(SEC_APRS_SET, &t);
	if (st == DL_OK)
		seen_aprs = value(t, "set.aprs_power");
	return st;
}
static int read_(int how, int *now, char *where, size_t n)	// what mail's level would be in the place of
{
	int st = DL_OK;
	where[0] = 0;
	if (how == DMP_APRS) {
		if (!count)
			st = core(NULL, 0);
		st = st == DL_OK ? aprs() : st;
		*now = seen_aprs;
		return st;
	}
	st = core(where, n);
	*now = seen_level;
	return st;
}
static int look(void)
{
	next_view = dm_ms() + VIEW_MS;
	const int st = core(NULL, 0);
	return st == DL_OK && way != DMP_HERE ? aprs() : st;
}

// ---- ... and changed ------------------------------------------------------------------------------------------------
static int put(int how, int v, int now)
{
	uint8_t q[6] = { RADIO_POWER, (uint8_t)(int8_t)(v - now) };
	if (how == DMP_HERE)			// (by so many steps, as its power key does it)
		return dm_ask(DL_RADIO, q, 2, NULL, 0, NULL);
	q[0] = APRS_SET;
	q[1] = SET_POWER;
	dl_p32(q + 2, (uint32_t)v);
	return dm_ask(DL_APRS, q, 6, NULL, 0, NULL);
}

static int apply(int how)
{
	dm_power_hold_t h = { .how = (uint8_t)how, .level = (uint8_t)level };
	int now = -1;
	int st = read_(how, &now, h.where, sizeof(h.where));
	if (st != DL_OK)
		return st;
	if (now < 0 || !count || now > (how == DMP_APRS ? count : count - 1)) {
		give_up(how, now < 0 && how == DMP_APRS ? "This radio's firmware can't have its power set from here: update Tropo on it" :
			     "The radio didn't say what power it is at");
		return DL_OK;
	}
	const int v = (h.level < count ? h.level : count - 1) + (how == DMP_APRS);
	const bool ours = hold.how == how && hold.set == now && !strcmp(hold.where, h.where);
	h.set = (uint8_t)v;
	h.was = ours ? hold.was : (uint8_t)now;
	memcpy(h.radio, uid, sizeof(h.radio));
	if (now != v) {
		keep(&h);			// before the radio is touched: a P4 that is switched off here still puts it back
		hold = h;
		sure = false;
		verify = 0;
		st = put(how, v, now);
		if (st != DL_OK)
			return st;
		if (how == DMP_HERE) {		// (it goes into a queue of the radio's: looked at in a moment)
			verify = VERIFY_TRIES;
			verify_at = dm_ms() + VERIFY_MS;
		} else {
			sure = true;
		}
	} else {				// it is there: the radio's own, or ours from before
		const bool own = h.was == v;
		if (own ? hold.how != DMP_NONE : memcmp(&h, &hold, sizeof(h)) != 0)
			keep(own ? &(dm_power_hold_t){ 0 } : &h);
		hold = h;
		sure = true;
		verify = 0;
	}
	tries = 0;
	next_check = dm_ms() + CHECK_MS;
	report("");
	return DL_OK;
}

static int look_again(int how)		// a step was asked for: is it there now
{
	char where[sizeof(hold.where)];
	int now = -1;
	const int st = read_(DMP_HERE, &now, where, sizeof(where));
	if (st != DL_OK)
		return st;
	if (now == hold.set && !strcmp(where, hold.where)) {
		verify = 0;
		sure = true;
		next_check = dm_ms() + CHECK_MS;
	} else if (--verify) {
		verify_at = dm_ms() + VERIFY_MS;
	} else {
		give_up(how, "The radio didn't change its power: it sends at its own");
	}
	return DL_OK;
}

static int restore(void)		// the radio's own back, where the radio is as it was left
{
	char where[sizeof(hold.where)];
	int now = -1;
	int st = read_(hold.how, &now, where, sizeof(where));
	verify = 0;
	if (st != DL_OK)
		return st;
	if (now == hold.set && !strcmp(where, hold.where) && hold.was != hold.set) {
		st = put(hold.how, hold.was, now);
		if (st != DL_OK)
			return st;
		if (hold.how == DMP_APRS)
			seen_aprs = hold.was;
		else
			seen_level = hold.was;
	}
	memset(&hold, 0, sizeof(hold));
	sure = false;
	keep(&hold);
	tries = 0;
	next_view = dm_ms() + VIEW_MS;
	return DL_OK;
}

static void trouble(int how, int st)	// the radio didn't do as it was asked
{
	const uint32_t now = dm_ms();
	if (st == DL_BUSY && busies < BUSY_MOST) {
		busies++;
		next_try = verify_at = now + BUSY_MS;
		return;
	}
	busies = 0;
	tries++;
	next_try = verify_at = now + RETRY_MS;
	const bool old = st == DL_UNKNOWN || st == DL_UNAVAILABLE || st == DL_BAD_ARG;
	if (!old && tries < TRIES)
		return;
	if (how != DMP_NONE && !settled(how)) {
		give_up(how, old ? "This radio's firmware can't have its power set from here: update Tropo on it" :
				   "The radio didn't take mail's power: it sends at its own");
	} else if (how == DMP_NONE && hold.how) {	// it can't be put back: said, and let be
		report(hold.how == DMP_APRS ? "The radio's own power couldn't be put back: look at Tools > APRS > Power on it" :
					      "The radio's own power couldn't be put back: look at it on the radio");
		memset(&hold, 0, sizeof(hold));
		sure = false;
		keep(&hold);
		tries = 0;
	} else {
		tries = 0;
		next_view = next_check = now + VIEW_MS;
	}
}

// ---- The cable's turn-taking ----------------------------------------------------------------------------------------
void dm_power_found(const char *number)
{
	found = true;
	snprintf(uid, sizeof(uid), "%s", number);
	verify = tries = busies = count = 0;
	seen_level = seen_aprs = -1;
	gave = idle = waits = sure = false;
	quiet_until = dm_ms() + START_MS;
	next_try = next_check = next_view = dm_ms();
	if (hold.how && strcmp(hold.radio, uid))	// (another radio's, which isn't here: what was written down of it stays)
		memset(&hold, 0, sizeof(hold));
	report("");
}
void dm_power_lost(void)
{
	found = false;
	waits = false;
	report("");
}

bool dm_power_step(uint32_t *wait)
{
	(void)wait;
	if (!found)
		return false;
	const int how = want();
	int st;
	if (how == DMP_NONE) {
		if (!idle) {
			idle = true;
			idle_ms = dm_ms();
		}
		gave = waits = false;
		if (hold.how) {			// ours is on the radio, and mail has let go of it
			if (!dm_due(next_try) || !dm_due(quiet_until) || dm_ms() - idle_ms < LINGER_MS)
				return false;
			st = restore();
		} else {
			if (dm_watched() != DMW_MAIL || !dm_due(next_view))
				return false;
			st = look();
		}
	} else {
		idle = false;
		quiet_until = dm_ms();		// (mail has the radio: whoever drives it has asked it how it is)
		if (gave && gave_how == how && gave_level == level) {
			if (dm_watched() != DMW_MAIL || !dm_due(next_view))
				return false;
			st = look();
		} else if (hold.how && hold.how != how) {	// (the other way's back first)
			if (!dm_due(next_try))
				return false;
			st = restore();
		} else if (verify) {
			if (!dm_due(verify_at))
				return false;
			st = look_again(how);
		} else {
			if (!dm_due(settled(how) ? next_check : next_try))
				return false;
			next_check = dm_ms() + CHECK_MS;
			st = apply(how);
		}
	}
	if (st == DL_OK)
		busies = 0;
	else if (st > 0)
		trouble(how, st);
	else
		next_try = next_check = verify_at = dm_ms() + RETRY_MS;	// (no answer: whether there is a radio is the cable's to say)
	report(NULL);
	return true;
}

// ---- For the screens ----------------------------------------------------------------------------------------------
void dm32_power_io(const dm_power_io_t *i, const dm_power_hold_t *held)
{
	io = *i;
	hold = *held;
}
void dm32_power_want(int l, int w)
{
	if (level != l || way != w)
		next_view = dm_ms();		// (the page's other way, or its first look)
	level = l;
	way = w;
}
void dm32_power(dm_power_t *p)
{
	dm_lock();
	*p = P;
	dm_unlock();
}
