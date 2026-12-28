// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's codeplug down its cable: Tropo's fast codeplug protocol (its docs/spec/cps-fast.md) from this side, a request at a
// step. A reading asks for the checks of all the blocks first, and then for those that aren't here. A write is taken block by block
// into a place of its own in the radio, each with its check, and goes in when it is told that this was all: until then nothing in the
// radio has changed, and with nothing said for ten seconds it forgets it. Then the checks are asked for again
#include "dm32_own.h"
#include "p4/cplug.h"
#include "hw.h"
#include <stdio.h>
#include <string.h>

enum { OP_INFO, OP_SUMS, OP_READ, OP_BEGIN, OP_BLOCK, OP_DATA, OP_END, OP_COMMIT, OP_STATUS, OP_ABORT };
enum { FMT_LZ4 = 1, FMT_BLANK = 2 };
enum { ST_IDLE, ST_OPEN, ST_BLOCK, ST_COMMITTING, ST_DONE, ST_FAILED };
enum { R_RANGE = 1, R_STORAGE, R_NO_STAGING, R_STAGE_FULL, R_STAGE_BUSY, R_STATE, R_CRC, R_STREAM, R_FLASH };
#define SUMS_MOST	16
#define DATA_MOST	(DL_REQ_MAX - 3)	// of a block's stream in a request
#define STREAM_MOST	CP_LZ_MOST
#define BUSY_MS		5000u			// the radio may say that it is busy for this long
#define PUT_IN_MS	90000u			// ... and take this long to put it in
#define TRIES		6

enum { P_NONE, P_INFO, P_SUMS, P_READ, P_BEGIN, P_BLOCK, P_DATA, P_END, P_COMMIT, P_FOLLOW, P_ABORT };
static dm_cps_t C;			// what the screens see: under the lock
static EXT_BSS struct {
	uint8_t what, phase;
	bool stop, known, staged, again;	// again: the checks are those after the write
	uint8_t *img;			// a reading's
	const uint8_t *want, *has;	// a write's
	uint64_t todo, look;		// blocks: to be read or written; to be read again, to see what they are
	uint32_t sum[CP_BLOCKS];
	uint64_t blank;
	int at;				// the block that is under way
	int tries, starts;		// of a request that isn't answered; of a block from its beginning
	int most;			// of blocks that the radio can take first
	uint32_t busy_ms, put_ms, next_ms, crc;
	bool busy;
	int n, off, format;		// a stream: how long, how far, FMT_*
	uint8_t stream[STREAM_MOST];
	uint8_t block[CP_BLOCK];
	char why[120];
} j;

static void show(void)			// how far it is
{
	dm_lock();
	C.done = (uint16_t)(C.of - __builtin_popcountll(j.todo));
	dm_unlock();
	dm_changed();
}
static void over(int state, const char *why)
{
	dm_lock();
	C.state = (uint8_t)state;
	snprintf(C.why, sizeof(C.why), "%s", why ? why : "");
	dm_unlock();
	j.phase = P_NONE;
	j.what = CPJ_NONE;
	dm_changed();
}
static void fail(const char *why)
{
	// (what the radio has taken of a write it is told to forget, before this is over)
	if (j.what == CPJ_WRITE && j.phase >= P_BLOCK && j.phase <= P_COMMIT) {
		snprintf(j.why, sizeof(j.why), "%s", why);
		j.phase = P_ABORT;
		return;
	}
	over(CPJ_FAILED, why);
}

bool dm32_cps_can(void) { return dm32_has("CPS_FAST"); }
static const char *begin(int what)
{
	const char *why = !dm32_wanted() ? "The USB port is off" : !dm32_cps_can() ? "The radio's firmware can't give its codeplug this way: update Tropo on it" : NULL;
	dm_lock();
	if (!why && C.what != CPJ_NONE && C.state <= CPJ_GOES)
		why = "The codeplug is being read or written already";
	if (!why) {
		memset(&C, 0, sizeof(C));
		C.what = (uint8_t)what;
	}
	dm_unlock();
	return why;
}
// (a job is given to the cable's task by its kind, last of all)
const char *dm32_cps_read(uint8_t *img, bool known)
{
	const char *why = begin(CPJ_READ);
	if (why)
		return why;
	dm_lock();
	j.stop = false;
	j.known = known;
	j.img = img;
	j.phase = P_NONE;
	j.what = CPJ_READ;
	dm_unlock();
	return NULL;
}
const char *dm32_cps_write(const uint8_t *want, const uint8_t *has)
{
	const char *why = begin(CPJ_WRITE);
	if (why)
		return why;
	dm_lock();
	j.stop = false;
	j.want = want;
	j.has = has;
	j.phase = P_NONE;
	j.what = CPJ_WRITE;
	dm_unlock();
	return NULL;
}
void dm32_cps_stop(void) { j.stop = true; }
void dm32_cps(dm_cps_t *c)
{
	dm_lock();
	*c = C;
	dm_unlock();
}

void dm_cps_found(void) {}
void dm_cps_lost(void)
{
	if (j.what == CPJ_NONE)
		return;
	const bool with_it = j.what == CPJ_WRITE && (j.phase == P_FOLLOW || j.again), told = j.what == CPJ_WRITE && j.phase == P_COMMIT;
	dm_lock();
	C.in = with_it || told;
	dm_unlock();
	over(CPJ_FAILED, with_it ? "The radio went away while it was putting it in: it finishes that by itself, when it is next switched on at the latest" :
	     told ? "The radio went away at the last moment: it has all of it, or none" : j.what == CPJ_WRITE ? "The radio went away: nothing in it has changed" : "The radio went away");
}
bool dm_cps_first(void) { return j.what == CPJ_WRITE && j.phase > P_SUMS; }

// One request. True: its answer is there, and right. False: there is none yet, or it is over
static bool say(int op, const uint8_t *q, int nq, uint8_t *r, int max, int *got, int least)
{
	uint8_t b[DL_REQ_MAX];
	int n = 0;
	b[0] = (uint8_t)op;
	if (nq)
		memcpy(b + 1, q, (size_t)nq);
	const int st = dm_ask(DL_CODEPLUG, b, 1 + nq, r, max, &n);
	if (st == DL_OK && n >= least) {
		*got = n;
		j.busy = false;
		return true;
	}
	if (st == DL_GONE)		// (dm_cps_lost has been called)
		return false;
	if (st == DL_BUSY) {
		if (!j.busy)
			j.busy_ms = dm_ms();
		j.busy = true;
		j.next_ms = dm_ms() + 25u;
		if (dm_ms() - j.busy_ms > BUSY_MS)
			fail("The radio is busy with something else: try again in a moment");
		return false;
	}
	j.busy = false;
	if (st == DL_NO_ANSWER || st == DL_UNREADABLE || st == DL_OK || st == DL_BAD_CRC || (st == DL_REFUSED && n && (r[0] == R_CRC || r[0] == R_STREAM || r[0] == R_STATE))) {
		// Lost on the way: it is asked again, which is safe with all of these. Where what was sent of a block isn't what came, or it isn't
		// known whether its end was heard, the block goes again from its beginning. Whether it is putting it in, the radio is asked
		const bool from_start = j.phase == P_END || (j.phase == P_DATA && st == DL_REFUSED);
		if (++j.tries > TRIES || (from_start && ++j.starts > TRIES)) {
			fail(j.what == CPJ_READ ? "The radio didn't answer: is the cable right in?" : "The radio couldn't read what was sent to it: is the cable right in?");
			return false;
		}
		if (j.phase == P_BEGIN && st == DL_REFUSED) {	// (it has begun already, for one whose answer was lost: that is let go of)
			static const uint8_t a[1] = { OP_ABORT };
			if (dm_ask(DL_CODEPLUG, a, 1, NULL, 0, NULL) == DL_GONE)
				return false;
		}
		j.next_ms = dm_ms() + 40u;
		if (from_start)
			j.phase = P_BLOCK;
		else if (j.phase == P_COMMIT)
			j.phase = P_FOLLOW;
		return false;
	}
	const int why = st == DL_REFUSED && n ? r[0] : 0;
	fail(why == R_STORAGE || why == R_FLASH ? "The radio's memory couldn't be written" : why == R_STAGE_BUSY ? "The radio is still putting an earlier write in: switch it off and on, and try again" :
	     why == R_RANGE ? "The radio keeps something else in that part of its codeplug: update Tropo on it" : st == DL_UNAVAILABLE || st == DL_UNKNOWN ?
	     "The radio's firmware can't give its codeplug this way: update Tropo on it" : "The radio refused it");
	return false;
}

static void next_block(void)		// the next of those that are to be read or written
{
	while (j.at < CP_BLOCKS && !(j.todo >> j.at & 1))
		j.at++;
	j.tries = j.starts = 0;
	j.off = j.n = 0;
}
static void with_sums(void)		// all of the checks are there
{
	const uint8_t *mine = j.what == CPJ_READ ? j.img : j.again ? j.want : j.has;
	uint64_t other = 0;
	for (int i = 0; i < CP_BLOCKS; i++) {
		if (j.what == CPJ_READ && j.blank >> i & 1) {
			memset(j.img + (uint32_t)i * CP_BLOCK, 0xFF, CP_BLOCK);
			continue;
		}
		if ((j.what == CPJ_READ && !j.known) || cp_crc(mine + (uint32_t)i * CP_BLOCK, CP_BLOCK) != j.sum[i])
			other |= 1ull << i;
	}
	if (j.what == CPJ_READ) {
		j.todo = other;
		dm_lock();
		C.of = (uint16_t)__builtin_popcountll(other);
		dm_unlock();
		j.at = 0;
		next_block();
		j.phase = P_READ;
		return;
	}
	if (!j.again) {			// what is to be written: and those have to be as they were read
		for (int i = 0; i < CP_BLOCKS; i++)
			if (memcmp(j.want + (uint32_t)i * CP_BLOCK, j.has + (uint32_t)i * CP_BLOCK, CP_BLOCK))
				j.todo |= 1ull << i;
		dm_lock();
		C.of = (uint16_t)__builtin_popcountll(j.todo);
		C.changed = (other & j.todo) != 0;
		dm_unlock();
		if (other & j.todo) {
			fail("The radio's codeplug has changed since it was read");
			return;
		}
		if (!j.todo) {
			over(CPJ_DONE, NULL);
			return;
		}
		j.phase = P_BEGIN;
		return;
	}
	// after the write: a block with another check is read, to see whether it is only what the radio changes by itself
	j.look &= other & ~(1ull << CP_SETTINGS);
	for (j.at = 0; j.at < CP_BLOCKS && !(j.look >> j.at & 1);)
		j.at++;
	j.tries = 0;
	j.off = j.n = 0;
	j.phase = P_READ;
}
static void sums(void)
{
	static uint8_t r[8 + 4 * SUMS_MOST];
	uint8_t q[5];
	int got, n = 1;
	const uint32_t a = cp_addr(j.at);
	while (n < SUMS_MOST && j.at + n < CP_BLOCKS && cp_addr(j.at + n) == a + (uint32_t)n * CP_BLOCK)
		n++;
	dl_p32(q, a);
	q[4] = (uint8_t)n;
	if (!say(OP_SUMS, q, 5, r, sizeof(r), &got, 7 + 4 * n))
		return;
	if (dl_u32(r) != a || r[4] != n) {
		j.tries++;
		return;
	}
	j.tries = 0;
	for (int i = 0; i < n; i++) {
		j.sum[j.at + i] = dl_u32(r + 7 + 4 * i);
		if (dl_u16(r + 5) >> i & 1)
			j.blank |= 1ull << (j.at + i);
	}
	j.at += n;
	if (j.at == CP_BLOCKS)
		with_sums();
}

static void read_block(void)
{
	static EXT_BSS uint8_t r[DL_REPLY_MAX];
	uint8_t q[6];
	int got;
	if (j.at == CP_BLOCKS) {
		over(CPJ_DONE, NULL);
		return;
	}
	const uint32_t a = cp_addr(j.at);
	dl_p32(q, a);
	dl_p16(q + 4, (uint16_t)j.off);
	if (!say(OP_READ, q, 6, r, sizeof(r), &got, 14))
		return;
	const int format = r[4], n = dl_u16(r + 5), k = got - 14;
	const uint32_t crc = dl_u32(r + 7);
	bool right = dl_u32(r) == a && dl_u16(r + 11) == j.off && n <= (int)STREAM_MOST && k <= n - j.off && (!j.off || (n == j.n && crc == j.crc)) && (format == FMT_BLANK || k > 0);
	if (right && format != FMT_BLANK) {
		memcpy(j.stream + j.off, r + 14, (size_t)k);
		j.n = n;
		j.crc = crc;
		j.off += k;
		if (j.off < n)
			return;
	}
	if (right && format == FMT_BLANK)
		memset(j.block, 0xFF, CP_BLOCK);
	else if (right)
		right = cp_lz_open(j.block, j.stream, n);
	if (!right || cp_crc(j.block, CP_BLOCK) != crc) {	// (or it changed while it was being read)
		j.off = 0;
		if (++j.tries > TRIES)
			fail("What the radio gave of its codeplug didn't come right: try again");
		return;
	}
	if (j.what == CPJ_READ) {
		memcpy(j.img + (uint32_t)j.at * CP_BLOCK, j.block, CP_BLOCK);
		j.todo &= ~(1ull << j.at);
		show();
		next_block();
		return;
	}
	const uint8_t *w = j.want + (uint32_t)j.at * CP_BLOCK;
	if (cp_block_differs(w, j.block, j.at)) {
		fail("The radio doesn't have it as it was written: read it again and look");
		return;
	}
	j.look &= ~(1ull << j.at);
	while (j.at < CP_BLOCKS && !(j.look >> j.at & 1))
		j.at++;
	j.off = j.n = 0;
	j.tries = 0;
}

static void write_step(void)
{
	static uint8_t r[64];
	uint8_t q[DL_REQ_MAX];
	int got;
	switch (j.phase) {
	case P_INFO:
		if (!say(OP_INFO, NULL, 0, r, sizeof(r), &got, 26))
			return;
		if (r[0] != 1 || dl_u16(r + 2) != CP_BLOCK || r[5] < DATA_MOST) {
			fail("The radio speaks a newer form of this: update the P4");
			return;
		}
		if (!(r[1] & 2)) {
			fail("The radio's memory can't be written");
			return;
		}
		j.most = r[1] & 1 ? dl_u16(r + 24) : 0;
		j.at = 0;
		j.phase = P_SUMS;
		return;
	case P_BEGIN:
		j.staged = __builtin_popcountll(j.todo) <= j.most;
		q[0] = j.staged;
		if (!say(OP_BEGIN, q, 1, r, sizeof(r), &got, 2))
			return;
		j.at = 0;
		j.look = j.todo;
		next_block();
		j.phase = P_BLOCK;
		return;
	case P_BLOCK: {
		const uint8_t *b = j.want + (uint32_t)j.at * CP_BLOCK;
		bool blank = true;
		for (uint32_t i = 0; blank && i < CP_BLOCK; i++)
			blank = b[i] == 0xFF;
		j.n = blank ? 0 : cp_lz_pack(j.stream, b);
		j.off = 0;
		dl_p32(q, cp_addr(j.at));
		q[4] = blank ? FMT_BLANK : FMT_LZ4;
		dl_p16(q + 5, (uint16_t)j.n);
		dl_p32(q + 7, cp_crc(b, CP_BLOCK));
		if (say(OP_BLOCK, q, 11, r, sizeof(r), &got, 0))
			j.phase = blank ? P_END : P_DATA;
		return;
	}
	case P_DATA: {
		const int k = j.n - j.off < DATA_MOST ? j.n - j.off : DATA_MOST;
		dl_p16(q, (uint16_t)j.off);
		memcpy(q + 2, j.stream + j.off, (size_t)k);
		if (!say(OP_DATA, q, 2 + k, r, sizeof(r), &got, 2))
			return;
		if (dl_u16(r) != j.off + k) {	// (it counts otherwise: from the beginning)
			if (++j.starts > TRIES)
				fail("The radio couldn't read what was sent to it: is the cable right in?");
			else
				j.phase = P_BLOCK;
			return;
		}
		j.tries = 0;
		j.off += k;
		if (j.off == j.n)
			j.phase = P_END;
		return;
	}
	case P_END:
		if (!say(OP_END, NULL, 0, r, sizeof(r), &got, 0))
			return;
		j.todo &= ~(1ull << j.at);
		show();
		next_block();
		j.phase = j.at < CP_BLOCKS ? P_BLOCK : P_COMMIT;
		j.put_ms = dm_ms();
		return;
	case P_COMMIT:
		if (!say(OP_COMMIT, NULL, 0, r, sizeof(r), &got, 0))
			return;
		j.phase = P_FOLLOW;
		return;
	case P_FOLLOW:
		if (!say(OP_STATUS, NULL, 0, r, sizeof(r), &got, 7))
			return;
		if (r[0] == ST_OPEN && j.starts++ < TRIES) {	// (it hasn't been told: that was lost)
			j.phase = P_COMMIT;
			return;
		}
		j.tries = 0;
		if (r[0] == ST_COMMITTING && dm_ms() - j.put_ms < PUT_IN_MS) {
			j.next_ms = dm_ms() + 50u;
			return;
		}
		if (r[0] != ST_DONE && r[0] != ST_IDLE) {
			dm_lock();
			C.in = true;
			dm_unlock();
			fail("The radio didn't finish putting it in: it does that when it is next switched on");
			return;
		}
		j.again = true;
		j.at = 0;
		j.blank = 0;
		j.phase = P_SUMS;
		return;
	default:
		return;
	}
}

bool dm_cps_step(uint32_t *wait)
{
	if (j.what == CPJ_NONE)
		return false;
	if (j.phase == P_NONE) {		// it begins
		j.again = j.busy = false;
		j.at = j.tries = j.off = j.n = 0;
		j.todo = j.look = j.blank = 0;
		j.next_ms = dm_ms();
		dm_view_t v;
		dm32_view(&v);
		dm_lock();
		C.state = CPJ_GOES;
		snprintf(C.uid, sizeof(C.uid), "%s", v.uid[0] ? v.uid : "radio");
		dm_unlock();
		j.phase = j.what == CPJ_WRITE ? P_INFO : P_SUMS;
		dm_changed();
	}
	if (!dm_due(j.next_ms)) {
		const uint32_t w = j.next_ms - dm_ms();
		*wait = w < *wait ? w : *wait;
		return false;
	}
	if (j.stop && j.phase < P_COMMIT && !j.again) {
		j.stop = false;
		fail("Stopped");
		return true;
	}
	if (j.phase == P_ABORT) {		// (whether it answers or not: it forgets by itself as well)
		static const uint8_t q[1] = { OP_ABORT };
		if (dm_ask(DL_CODEPLUG, q, 1, NULL, 0, NULL) != DL_GONE && j.what != CPJ_NONE)
			over(CPJ_FAILED, j.why);
	} else if (j.phase == P_SUMS) {
		sums();
	} else if (j.phase == P_READ) {
		read_block();
	} else {
		write_step();
	}
	*wait = 0;
	return true;
}
