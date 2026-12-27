// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's satellites (Tropo's docs/spec/satellite.md 6): which it holds, with what frequencies; others put in their
// place, their elements and frequencies in one transfer that it takes whole or not at all; and having it follow one. The radio
// does the work then: it sets the frequencies and the tone, corrects both for Doppler from its own GPS and clock, and puts its
// channel back when it is over. That it was asked isn't that it did: how it stands is in its own view, and is looked for there
#include "dm32_own.h"
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OP_INFO = 0, OP_LIST = 1, OP_DATA = 3, OP_COMMIT = 4, OP_ABORT = 5, OP_REPLACE = 9, OP_FREQS = 11, OP_FREQS_PUT = 12,
       OP_TRACK = 0x40 };
#define FOLLOW_MS 500u			// a start or a stop is looked for this often,
#define FOLLOW_FOR_MS 6000u		// ... this long: then the radio didn't do it
#define FREQ_BYTES 14
#define LOAD_TRIES 3			// a transfer that went wrong is begun again so often

static dm_sats_t S;			// what the screens copy
static bool found, looked;		// looked: what its firmware can has been seen
static uint8_t version;
static bool inv_due;
static int inv_for = -1;		// the place in its list that the list was read again for
static enum { A_NONE, A_START, A_STOP } ask;	// (under the lock) what the screens want
static uint32_t ask_norad;
static bool ask_self;
static struct { uint8_t what; uint32_t norad, until, next; bool self; } watch;	// a start or a stop on its way

static EXT_BSS uint8_t bytes[DM_SATS_MAX * (5 + DM_SAT_NAME + 2 * 69)];
static struct {
	enum { L_NONE, L_NEW, L_BEGIN, L_DATA, L_FREQS, L_COMMIT, L_CHECK } phase;	// (L_NEW: set by a screen, under the lock)
	uint16_t len, at, id;
	uint32_t crc, next;
	uint8_t n, nf;
	bool again;			// the last piece wasn't answered: the radio may have it
	int tries, busy;
	dm_sat_t sat[DM_SATS_MAX];	// what it is to hold
} ld;

static void says(int state, uint32_t norad, bool self, const char *why)
{
	dm_lock();
	S.ask = (uint8_t)state;
	S.ask_norad = norad;
	S.ask_self = self;
	S.ask_serial++;
	snprintf(S.why, sizeof(S.why), "%s", why);
	dm_unlock();
	dm_changed();
}

// ---- What it holds ------------------------------------------------------------------------------------------------
static bool inventory(void)
{
	static uint8_t r[4 + DM_SATS_MAX * FREQ_BYTES + 60];
	dm_sat_t s[DM_SATS_MAX];
	uint8_t q[3] = { OP_INFO };
	int got = 0, n = 0;
	inv_due = false;
	memset(s, 0, sizeof(s));
	int st = dm_ask(DL_SATELLITE, q, 1, r, sizeof(r), &got);
	if (st != DL_OK || got < 5) {
		inv_due = st < 0 || st == DL_BUSY;	// (asked again; any other answer is what there is to know)
		return false;
	}
	version = r[0];
	const int most = dl_u16(r + 1), count = dl_u16(r + 3);
	while (n < count && n < DM_SATS_MAX) {
		q[0] = OP_LIST;
		dl_p16(q + 1, (uint16_t)n);
		st = dm_ask(DL_SATELLITE, q, 3, r, sizeof(r), &got);
		if (st != DL_OK || got < 1) {
			inv_due = st < 0;
			return false;
		}
		const int c = r[0];
		if (!c || got < 1 + 8 * c)
			break;
		for (int i = 0; i < c && n < DM_SATS_MAX; i++, n++) {
			s[n].norad = dl_u32(r + 1 + 8 * i);
			s[n].epoch = dl_u32(r + 5 + 8 * i);
		}
	}
	if (n) {			// (none, or a build that can't say: satellites without frequencies)
		q[0] = OP_FREQS;
		st = dm_ask(DL_SATELLITE, q, 1, r, sizeof(r), &got);
		if (st < 0) {
			inv_due = true;
			return false;
		}
		for (int i = 0; st == DL_OK && got > 0 && i < r[0] && 1 + FREQ_BYTES * (i + 1) <= got; i++) {
			const uint8_t *f = r + 1 + FREQ_BYTES * i;
			for (int k = 0; k < n; k++)
				if (s[k].norad == dl_u32(f)) {
					s[k].rx_hz = dl_u32(f + 4);
					s[k].tx_hz = dl_u32(f + 8);
					s[k].tone = dl_u16(f + 12);
				}
		}
	}
	dm_lock();
	if (!S.known || S.n != n || memcmp(S.sat, s, sizeof(s)))
		S.serial++;
	S.known = true;
	S.n = (uint8_t)n;
	S.most = (uint8_t)(most < DM_SATS_MAX ? most : DM_SATS_MAX);
	memcpy(S.sat, s, sizeof(s));
	dm_unlock();
	dm_changed();
	return true;
}

// Its view has been read (dm32.c): what it follows, by its place in its list
void dm_sat_view(bool on, int index, int status)
{
	if (!found)
		return;
	dm_lock();
	const uint32_t norad = on && index >= 0 && index < S.n ? S.sat[index].norad : 0;
	const bool moved = S.tracking != on || S.norad != norad || S.status != status, known = S.known;
	S.tracking = on;
	S.norad = norad;
	S.status = (uint8_t)(on ? status : DMSAT_OFF);
	dm_unlock();
	if (on && !norad && known && inv_for != index) {	// one that wasn't there when its list was read: read again, once
		inv_due = true;
		inv_for = index;
	} else if (!on || norad) {
		inv_for = -1;
	}
	if (moved)
		dm_changed();
}

bool dm_sat_tracking(void) { return S.tracking || watch.what; }

// ---- A start, a stop ----------------------------------------------------------------------------------------------
static int track(bool on, uint32_t norad)
{
	uint8_t q[6] = { OP_TRACK, on };
	dl_p32(q + 2, norad);
	return dm_ask(DL_SATELLITE, q, sizeof(q), NULL, 0, NULL);
}

static const char *cant(void)
{
	return !S.built ? "The radio's firmware has no satellite tracking: update Tropo on it" : !S.can ?
	       "The radio's firmware can't be told to from here yet: update Tropo on it" : NULL;
}

static void start(uint32_t norad, bool self)
{
	const char *why = cant();
	if (self && !why) {			// (the radio as it is this moment: one that was just picked on it stands)
		dm_view_read();
		if (!found || S.tracking) {
			says(DMSA_NONE, norad, self, "");
			return;
		}
	}
	if (!why && (dm_tv_busy() || dm_say_busy()))
		why = dm_tv_busy() ? "A picture is going through the radio: wait for it, or stop it first" :
		      "Your voice is going through the radio: wait for it, or stop it first";
	if (!why && !inventory()) {		// (what it holds now, not when the cable went in)
		if (S.built)
			why = "The radio didn't say which satellites it holds";
	}
	const dm_sat_t *s = NULL;
	for (int i = 0; i < S.n && !why; i++)
		if (S.sat[i].norad == norad)
			s = &S.sat[i];
	if (!why && !s)
		why = "It isn't in the radio yet: load the radio's ten first";
	else if (!why && (!s->rx_hz || !s->tx_hz))
		why = "The radio has no frequencies for it: load the radio's ten again";
	const int st = why ? DL_OK : track(true, norad);
	if (st != DL_OK)
		why = st == DL_UNAVAILABLE ? "It isn't in the radio: load the radio's ten first" : st == DL_REFUSED ?
		      "The radio has no frequencies for it: load the radio's ten again" : st < 0 ? "The radio didn't answer" :
		      "The radio's firmware can't be told to from here yet: update Tropo on it";
	if (why) {
		says(DMSA_FAILED, norad, self, why);
		return;
	}
	watch.what = A_START;
	watch.norad = norad;
	watch.self = self;
	watch.until = dm_ms() + FOLLOW_FOR_MS;
	watch.next = dm_ms() + FOLLOW_MS;
	says(DMSA_STARTING, norad, self, "");
}

static void stop(uint32_t it, bool self)
{
	const char *why = cant();
	if (self && !why) {			// (likewise: its owner may have moved it on meanwhile)
		dm_view_read();
		if (!found || !S.tracking || S.norad != it) {
			says(DMSA_NONE, it, self, "");
			return;
		}
	}
	const uint32_t norad = S.norad;
	const int st = why ? DL_OK : track(false, 0);
	if (st != DL_OK)
		why = st < 0 ? "The radio didn't answer" : "The radio wouldn't stop: press Back on it";
	if (why) {
		says(DMSA_FAILED, norad, self, why);
		return;
	}
	watch.what = A_STOP;
	watch.norad = norad;
	watch.self = self;
	watch.until = dm_ms() + FOLLOW_FOR_MS;
	watch.next = dm_ms() + FOLLOW_MS;
	says(DMSA_STOPPING, norad, self, "");
}

static void follow(void)		// its view has just been read again
{
	watch.next = dm_ms() + FOLLOW_MS;
	const bool late = dm_due(watch.until), on = watch.what == A_START;
	if (on ? S.tracking && S.norad == watch.norad : !S.tracking) {
		watch.what = A_NONE;
		says(on ? DMSA_STARTED : DMSA_STOPPED, watch.norad, watch.self, "");
	} else if (late) {
		watch.what = A_NONE;
		says(DMSA_FAILED, watch.norad, watch.self, on ? "The radio didn't start following it. It can't while it scans or is a hotspot: "
		     "look at the radio" : "The radio is still following it: press Back on it");
	}
}

// ---- Others in their place ----------------------------------------------------------------------------------------
static uint32_t crc32(const uint8_t *b, int n)
{
	uint32_t c = 0xFFFFFFFFu;
	for (int i = 0; i < n; i++) {
		c ^= b[i];
		for (int k = 0; k < 8; k++)
			c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1u)));
	}
	return ~c;
}

static void loading(int state, int pct, const char *why)
{
	dm_lock();
	const bool moved = S.load != state || S.pct != pct;
	S.load = (uint8_t)state;
	S.pct = (uint8_t)pct;
	if (why)
		snprintf(S.load_why, sizeof(S.load_why), "%s", why);
	if (state != DMSL_GOING)
		ld.phase = L_NONE;
	dm_unlock();
	if (moved)
		dm_changed();
}

static void again(void)			// from the start, or it isn't to be
{
	uint8_t q[3] = { OP_ABORT };
	dl_p16(q + 1, ld.id);
	if (ld.id)
		(void)dm_ask(DL_SATELLITE, q, sizeof(q), NULL, 0, NULL);
	ld.id = 0;
	if (ld.phase == L_NONE)			// (the radio has gone meanwhile, and that has been said)
		return;
	if (++ld.tries >= LOAD_TRIES)
		loading(DMSL_FAILED, 0, "The radio wouldn't take them. It still has the ones it had");
	else
		ld.phase = L_BEGIN;
}

static bool load_step(uint32_t *wait)
{
	uint8_t q[DL_REQ_MAX], r[8];
	int got = 0, st;
	if (ld.phase == L_NONE)
		return false;
	if (!dm_due(ld.next)) {
		*wait = *wait < 20 ? *wait : 20;
		return false;
	}
	ld.next = dm_ms();
	switch (ld.phase) {
	case L_NEW:
		if (cant() && !S.built) {
			loading(DMSL_FAILED, 0, cant());
			return false;
		}
		if (dm_tv_busy() || dm_say_busy() || S.tracking) {
			loading(DMSL_FAILED, 0, S.tracking ? "The radio is following a satellite: stop that first" :
				"The radio is busy with a picture or your voice: wait for it first");
			return false;
		}
		if (!inventory()) {
			if (ld.phase != L_NONE && ++ld.busy > 5)
				loading(DMSL_FAILED, 0, "The radio didn't say what it holds");
			return true;
		}
		ld.busy = 0;
		if (version < (ld.n > 4 ? 6 : 5) || S.most < ld.n)
			loading(DMSL_FAILED, 0, "The radio's firmware takes satellites another way: update Tropo on it");
		else
			ld.phase = L_BEGIN;
		return true;
	case L_BEGIN:
		q[0] = OP_REPLACE;
		dl_p16(q + 1, ld.n);
		dl_p16(q + 3, ld.len);
		dl_p32(q + 5, ld.crc);
		st = dm_ask(DL_SATELLITE, q, 9, r, sizeof(r), &got);
		if (st < 0)			// (asked again: it begins afresh each time)
			return true;
		if (st != DL_OK || got < 2) {
			ld.next = dm_ms() + 300u;
			again();
			return true;
		}
		ld.id = dl_u16(r);
		ld.at = 0;
		ld.nf = 0;
		ld.again = false;
		ld.phase = L_DATA;
		return true;
	case L_DATA: {
		const int n = ld.len - ld.at < DM_PIECE ? ld.len - ld.at : DM_PIECE;
		q[0] = OP_DATA;
		dl_p16(q + 1, ld.id);
		dl_p16(q + 3, ld.at);
		memcpy(q + 5, bytes + ld.at, (size_t)n);
		st = dm_ask(DL_SATELLITE, q, 5 + n, r, sizeof(r), &got);
		if (st < 0) {
			ld.again = true;
			return true;
		}
		// (not answered, and refused when it is sent again: it had it. The sum over all of it says so in the end)
		if (!(st == DL_OK && got >= 2 && dl_u16(r) == ld.at + n) && !(st == DL_BAD_ARG && ld.again)) {
			again();
			return true;
		}
		ld.again = false;
		ld.at = (uint16_t)(ld.at + n);
		loading(DMSL_GOING, ld.at * 85 / ld.len, NULL);
		if (ld.at >= ld.len)
			ld.phase = L_FREQS;
		return true;
	}
	case L_FREQS: {
		const int n = ld.n - ld.nf < 4 ? ld.n - ld.nf : 4;
		const bool one = version < 6;		// (as an older one takes them: all at once, four at the most)
		int at = one ? 4 : 6;
		q[0] = one ? 10 : OP_FREQS_PUT;
		dl_p16(q + 1, ld.id);
		q[3] = ld.n;
		q[4] = ld.nf;
		q[5] = (uint8_t)n;
		for (int i = 0; i < n; i++, at += FREQ_BYTES) {
			const dm_sat_t *s = &ld.sat[ld.nf + i];
			dl_p32(q + at, s->norad);
			dl_p32(q + at + 4, s->rx_hz);
			dl_p32(q + at + 8, s->tx_hz);
			dl_p16(q + at + 12, s->tone);
		}
		st = dm_ask(DL_SATELLITE, q, at, r, sizeof(r), &got);
		if (st < 0) {
			ld.again = true;
			return true;
		}
		if (st != DL_OK && !((st == DL_BAD_ARG || st == DL_REFUSED) && ld.again)) {
			again();
			return true;
		}
		ld.again = false;
		ld.nf = (uint8_t)(ld.nf + n);
		loading(DMSL_GOING, 85 + ld.nf * 10 / ld.n, NULL);
		if (ld.nf >= ld.n)
			ld.phase = L_COMMIT;
		return true;
	}
	case L_COMMIT:
		q[0] = OP_COMMIT;
		dl_p16(q + 1, ld.id);
		dl_p32(q + 3, ld.crc);
		st = dm_ask(DL_SATELLITE, q, 7, r, sizeof(r), &got);
		if (st > 0) {
			again();
			return true;
		}
		if (ld.phase == L_NONE)
			return true;
		ld.phase = L_CHECK;		// (no answer: what it holds now says whether it did it)
		ld.next = dm_ms() + (st < 0 ? 500u : 0u);
		return true;
	case L_CHECK: {
		if (!inventory()) {
			if (ld.phase != L_NONE && ++ld.busy > 5)
				loading(DMSL_FAILED, 0, "The radio didn't say what it holds now");
			return true;
		}
		ld.busy = 0;
		int same = 0;
		for (int i = 0; i < ld.n; i++)
			for (int k = 0; k < S.n; k++) {
				const dm_sat_t *a = &ld.sat[i], *b = &S.sat[k];
				const uint32_t apart = a->epoch > b->epoch ? a->epoch - b->epoch : b->epoch - a->epoch;
				same += a->norad == b->norad && apart < 2 && a->rx_hz == b->rx_hz && a->tx_hz == b->tx_hz && a->tone == b->tone;
			}
		if (same == ld.n && S.n == ld.n) {
			loading(DMSL_DONE, 100, "");
		} else {
			ld.id = 0;
			again();
		}
		return true;
	}
	default:
		return false;
	}
}

// ---- Its life -----------------------------------------------------------------------------------------------------
bool dm_sat_step(uint32_t *wait)
{
	if (!found)
		return false;
	if (!looked) {
		looked = true;
		dm_lock();
		S.built = dm32_has("SATELLITE_TLE");
		S.can = S.built && dm32_has("SATELLITE_HOST_TRACK");
		S.said = true;
		dm_unlock();
		inv_due = S.built;
		dm_changed();
	}
	dm_lock();
	const int what = ask;
	const uint32_t norad = ask_norad;
	const bool self = ask_self;
	ask = A_NONE;
	dm_unlock();
	if (what) {
		if (ld.phase != L_NONE)
			says(DMSA_FAILED, norad, self, "The radio is being given its satellites: wait for that first");
		else if (what == A_START)
			start(norad, self);
		else
			stop(norad, self);
		return true;
	}
	if (load_step(wait))
		return true;
	if (watch.what) {
		if (dm_due(watch.next)) {
			dm_view_read();
			if (watch.what)
				follow();
			return true;
		}
		*wait = *wait < 50 ? *wait : 50;
	}
	if (inv_due) {
		(void)inventory();
		return true;
	}
	return false;
}

void dm_sat_found(void)
{
	found = true;
	looked = false;
	inv_due = false;
	inv_for = -1;
	watch.what = A_NONE;
}

void dm_sat_lost(void)
{
	if (!found)
		return;
	found = false;
	const bool going = watch.what != A_NONE, was = S.load == DMSL_GOING;
	const uint32_t norad = watch.norad;
	const bool self = watch.self;
	watch.what = A_NONE;
	if (was)
		loading(DMSL_FAILED, 0, "The radio stopped answering. It has the ones it had, or the new ones: never a part of them");
	dm_lock();
	ask = A_NONE;
	S.said = S.built = S.can = S.known = S.tracking = false;
	S.n = 0;
	S.norad = 0;
	S.status = DMSAT_OFF;
	S.serial++;
	memset(S.sat, 0, sizeof(S.sat));
	dm_unlock();
	if (going)
		says(DMSA_FAILED, norad, self, "The radio stopped answering");
}

// ---- For the screens ----------------------------------------------------------------------------------------------
void dm32_sats(dm_sats_t *s)
{
	dm_lock();
	*s = S;
	dm_unlock();
}

static void want(int what, uint32_t norad, bool self)
{
	dm_lock();
	ask = what == A_START ? A_START : A_STOP;
	ask_norad = norad;
	ask_self = self;
	S.ask = what == A_START ? DMSA_STARTING : DMSA_STOPPING;	// (at once: a second tap isn't a second ask)
	S.ask_norad = norad;
	S.ask_self = self;
	dm_unlock();
}

void dm32_sat_track(uint32_t norad, bool self) { want(A_START, norad, self); }
void dm32_sat_stop(bool self) { want(A_STOP, S.norad, self); }

bool dm32_sat_load(const dm_sat_rec_t *r, int n)
{
	if (n < 1 || n > DM_SATS_MAX)
		return false;
	for (int i = 0; i < n; i++)
		if (!r[i].norad || r[i].norad > 99999u || !r[i].name[0] || strlen(r[i].name) > DM_SAT_NAME || strlen(r[i].l1) != 69 ||
		    strlen(r[i].l2) != 69)
			return false;
	dm_lock();
	const bool idle = ld.phase == L_NONE && found;
	if (idle) {
		uint8_t *p = bytes;
		bool taken[DM_SATS_MAX] = { false };
		for (int k = 0; k < n; k++) {		// (the radio wants them in the order of their numbers)
			int i = -1;
			for (int j = 0; j < n; j++)
				if (!taken[j] && (i < 0 || r[j].norad < r[i].norad))
					i = j;
			taken[i] = true;
			const size_t len = strlen(r[i].name);
			dl_p32(p, r[i].norad);
			p[4] = (uint8_t)len;
			memcpy(p + 5, r[i].name, len);
			memcpy(p + 5 + len, r[i].l1, 69);
			memcpy(p + 5 + len + 69, r[i].l2, 69);
			p += 5 + len + 138;
			ld.sat[k] = (dm_sat_t){ .norad = r[i].norad, .epoch = r[i].epoch, .rx_hz = r[i].rx_hz, .tx_hz = r[i].tx_hz,
						.tone = r[i].tone };
		}
		ld.len = (uint16_t)(p - bytes);
		ld.crc = crc32(bytes, ld.len);
		ld.n = (uint8_t)n;
		ld.id = 0;
		ld.tries = ld.busy = 0;
		ld.next = dm_ms();
		ld.phase = L_NEW;
		S.load = DMSL_GOING;
		S.pct = 0;
		S.load_why[0] = 0;
	}
	dm_unlock();
	return idle;
}

void dm32_sat_seen(void)
{
	dm_lock();
	if (S.load != DMSL_GOING)
		S.load = DMSL_NONE;
	dm_unlock();
}
