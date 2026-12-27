// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's track, copied (Tropo's docs/spec/debuglink.md 3.31): a point's place in its log is always later than those
// of the points before it, so whoever keeps the copy (p4/dmtrk.c) only has to remember the last place it has, and asks for
// what came after. It is done when there is nothing else to do with the radio. And the other way: a day that was deleted
// from the copy is deleted from the radio's own track as well, a span of time at a time. The radio does that in its own time,
// so it is asked how its deletes stand until it has
#include "dm32_own.h"
#include <stdio.h>
#include <string.h>

enum { OP_TRACK = 1, OP_FORGET = 4 };
enum { F_FROM_OLDEST = 1, F_MORE = 2 };
#define POINT 15			// bytes
#define NO_ROOM_MS 150u			// whoever keeps them is still writing the last ones down
#define FORGET_MS 1000u
#define FORGET_TRIES 3			// asked so often and it hasn't: its storage takes no writes. It is left for a while
#define FORGET_BUSY 30
#define FORGET_AGAIN_MS 300000u

static dm_trk_t T;			// what the screens copy
static bool found;
static struct { bool on; char uid[26]; uint32_t seq; uint16_t slot; uint32_t gen; } from;	// (under the lock: the keeper sets it)
static struct { bool is; uint32_t seq; uint16_t slot; } end;	// the newest place, when everything up to it had been read
static bool (*got_some)(const dm_pt_t *p, int n, uint32_t seq, uint16_t slot);
static void (*forgot)(uint32_t id);
static uint32_t next_ms;
static struct { uint32_t id, from, to; char uid[26]; } span;	// (under the lock) to be deleted: the oldest there is. id 0: none
static struct { uint32_t id, tried_id, next; uint16_t ticket; int tries, busy; } fg;	// what the radio has been asked

static void says(uint8_t forget)
{
	dm_lock();
	const bool moved = T.forget != forget;
	T.forget = forget;
	dm_unlock();
	if (moved)
		dm_changed();
}

static void in_vain(void)
{
	fg.id = 0;
	fg.tries = fg.busy = 0;
	fg.next = dm_ms() + FORGET_AGAIN_MS;
	says(DMF_FAILED);
}

static bool forget_step(void)
{
	dm_lock();
	const uint32_t id = strcmp(span.uid, dm_own_uid()) ? 0 : span.id, a = span.from ? span.from : 1, b = span.to > a ? span.to : a + 1;
	dm_unlock();
	if (!id) {
		fg.id = 0;
		says(DMF_NONE);
		return false;
	}
	if (!dm32_has("NAV_FORGET")) {
		says(DMF_CANT);
		return false;
	}
	if (!dm_due(fg.next))
		return false;
	uint8_t q[9] = { OP_FORGET }, r[3];	// (both times 0: only how they stand)
	const bool asks = fg.id != id;
	if (asks) {
		if (fg.tried_id != id)
			fg.tries = fg.busy = 0;
		fg.tried_id = id;
		if (fg.tries >= FORGET_TRIES) {
			in_vain();
			return false;
		}
		dl_p32(q + 1, a);
		dl_p32(q + 5, b);
	}
	int got = 0;
	const int st = dm_ask(DL_NAV, q, sizeof(q), r, sizeof(r), &got);
	fg.next = dm_ms() + FORGET_MS;
	if (st < 0)
		return true;
	if (st != DL_OK || got < 3) {		// busy: as many wait on the radio as may. Anything else: it can't
		fg.busy = st == DL_BUSY ? fg.busy + 1 : FORGET_BUSY;
		if (fg.busy >= FORGET_BUSY)
			in_vain();
		return true;
	}
	const uint8_t waiting = r[0];
	const uint16_t done = dl_u16(r + 1);
	if (asks) {				// it is done once the radio's count of those done gets to this
		fg.id = id;
		fg.ticket = (uint16_t)(done + waiting);
		fg.tries++;
		fg.busy = 0;
		says(DMF_ASKED);
	} else if ((uint16_t)(done - fg.ticket) < 0x8000u) {
		dm_lock();
		if (span.id == id)
			span.id = 0;
		dm_unlock();
		fg.id = 0;
		fg.tries = 0;
		fg.next = dm_ms();
		says(DMF_NONE);
		if (forgot)
			forgot(id);
	} else if (!waiting) {			// it was started again meanwhile: asked again
		fg.id = 0;
	}
	return true;
}

static void copying(bool on, uint32_t left)
{
	dm_lock();
	const bool moved = T.copying != on || T.left != left;
	T.copying = on;
	T.left = left;
	dm_unlock();
	if (moved)
		dm_changed();
}

bool dm_trk_step(uint32_t *wait)
{
	static uint8_t r[DL_REPLY_MAX];
	static dm_pt_t p[(DL_REPLY_MAX - 8) / POINT + 1];
	const dm_nav_t *n = dm_own_nav();
	if (!found || !n->known || !n->built || !(n->flags & DMN_READY))
		return false;
	if (forget_step())
		return true;
	dm_lock();
	const bool on = from.on && !strcmp(from.uid, dm_own_uid());
	const uint32_t seq = from.seq, gen = from.gen;
	const uint16_t slot = from.slot;
	dm_unlock();
	if (!on || n->new_seq == DM_NO_PLACE || (seq == n->new_seq && slot == n->new_slot) ||
	    (end.is && end.seq == n->new_seq && end.slot == n->new_slot)) {
		copying(false, 0);
		return false;
	}
	if (!dm_due(next_ms)) {
		const uint32_t left = next_ms - dm_ms();
		*wait = left < *wait ? left : *wait;
		return false;
	}
	// (255 of them to a sector of its log: how many are left is only about right)
	const uint32_t oldest = n->old_seq * 255u + n->old_slot, newest = n->new_seq * 255u + n->new_slot + 1u;
	const uint32_t at = seq == DM_NO_PLACE || seq * 255u + slot + 1u < oldest || seq > n->new_seq ? oldest : seq * 255u + slot + 1u;
	copying(true, newest - at);
	uint8_t q[8] = { OP_TRACK };
	dl_p32(q + 1, seq);
	dl_p16(q + 5, slot);
	q[7] = 0;				// as many as there is room for
	int got = 0;
	const int st = dm_ask(DL_NAV, q, sizeof(q), r, sizeof(r), &got);
	if (st < 0)
		return true;
	if (st != DL_OK || got < 8) {		// (its storage isn't there after all, or it is busy with it)
		next_ms = dm_ms() + 2000u;
		return true;
	}
	int c = r[1];
	c = c < (got - 8) / POINT ? c : (got - 8) / POINT;
	for (int i = 0; i < c; i++) {
		const uint8_t *b = r + 8 + POINT * i;
		p[i].lat = (int32_t)dl_u32(b);
		p[i].lon = (int32_t)dl_u32(b + 4);
		p[i].t = dl_u32(b + 8);
		p[i].alt = (int16_t)dl_u16(b + 12);
		p[i].seg = b[14] & 1;
	}
	const uint32_t last = dl_u32(r + 2);
	const uint16_t last_slot = dl_u16(r + 6);
	dm_lock();
	const bool same = from.on && from.gen == gen;
	dm_unlock();
	if (!same)				// (the keeper has begun anew meanwhile: these aren't for where it is now)
		return true;
	if (got_some && !got_some(p, c, last, last_slot)) {
		next_ms = dm_ms() + NO_ROOM_MS;
		return true;
	}
	dm_lock();
	if (from.gen == gen) {
		from.seq = last;
		from.slot = last_slot;
	}
	T.points += (uint32_t)c;
	dm_unlock();
	end.is = !(r[0] & F_MORE) || (!c && last == seq && last_slot == slot);	// all there was when its log was last looked at
	end.seq = n->new_seq;
	end.slot = n->new_slot;
	if (end.is)
		copying(false, 0);
	return true;
}

void dm_trk_found(void)
{
	found = true;
	end.is = false;
	next_ms = dm_ms();
	memset(&fg, 0, sizeof(fg));
	fg.next = dm_ms();
	dm_lock();
	from.on = false;			// (the keeper says from where once it knows which radio this is)
	from.gen++;
	span.id = 0;
	memset(&T, 0, sizeof(T));
	dm_unlock();
}

void dm_trk_lost(void)
{
	if (!found)
		return;
	found = false;
	dm_lock();
	T.copying = false;
	T.left = 0;
	dm_unlock();
}

// ---- For whoever keeps the copy, and the screens --------------------------------------------------------------------
void dm32_trk(dm_trk_t *t)
{
	dm_lock();
	*t = T;
	t->on = found && from.on && !strcmp(from.uid, dm_own_uid());
	dm_unlock();
}

void dm32_trk_to(bool (*got)(const dm_pt_t *p, int n, uint32_t seq, uint16_t slot), void (*done)(uint32_t id))
{
	got_some = got;
	forgot = done;
}

void dm32_trk_from(bool on, const char *uid, uint32_t seq, uint16_t slot)
{
	dm_lock();
	from.on = on;
	snprintf(from.uid, sizeof(from.uid), "%s", uid);
	from.seq = seq;
	from.slot = slot;
	from.gen++;
	end.is = false;
	dm_unlock();
}

void dm32_trk_forget(uint32_t id, const char *uid, uint32_t a, uint32_t b)
{
	dm_lock();
	span.id = id;
	snprintf(span.uid, sizeof(span.uid), "%s", uid);
	span.from = a;
	span.to = b;
	dm_unlock();
}
