// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's contour map down its cable: the height grids that Tropo draws its contour lines from (its docs/spec/navigate.md 9.5), as
// its tools/topo_write.py loads them. They go behind the codeplug, by the same protocol (docs/spec/cps-fast.md), but straight in: there
// are 1600 blocks of 4 KB of them. The block with the file's header goes first with the header left out, and last with it, so that a radio
// has the whole map or none; one that was cut short is gone on with, as only the blocks that the radio hasn't are sent. They take the
// place of the second part of its DMR ID database: one that needs that is only written over when it was said that it may be
#include "dm32_own.h"
#include "p4/cplug.h"
#include "hw.h"
#include <stdio.h>
#include <string.h>

enum { OP_INFO, OP_SUMS, OP_READ, OP_BEGIN, OP_BLOCK, OP_DATA, OP_END, OP_COMMIT, OP_STATUS, OP_ABORT };
enum { FMT_LZ4 = 1, FMT_BLANK = 2 };
enum { R_STATE = 6, R_CRC, R_STREAM };
#define BLOCK		4096u
#define HEADER		64u
#define DATA_MOST	(DL_REQ_MAX - 3)
#define SUMS_MOST	16
#define TRIES		8
#define PLACE		0x90000u	// the map's, in the radio's flash image,
#define DB_AT		0x30000u	// ... and the DMR ID database's: its first part,
#define DB_FIRST	0x40000u	// ... which has so much room
#define BLOCKS		2048

enum { P_NONE, P_INFO, P_DB, P_SUMS, P_HEAD, P_BEGIN, P_BLOCK, P_DATA, P_END, P_COMMIT, P_CHECK, P_ABORT };
static dm_topo_t T;			// what the screens see: under the lock
static EXT_BSS struct {
	volatile uint8_t what;		// DMTP_*: given to the cable's task last of all
	uint8_t phase, now;		// now: which block is under way: N_*
	volatile bool stop;
	bool anyway, busy, some;	// some: of what the radio has of the map not everything is empty
	const uint8_t *map;
	uint32_t n, start;
	int blocks, at, tries, starts, left;
	uint32_t next_ms, busy_ms, crc;
	uint8_t bad[BLOCKS / 8];
	int len, off, format;
	uint8_t stream[CP_LZ_MOST], block[BLOCK];
	char why[160];
} j;
enum { N_FIRST, N_REST, N_LAST };	// the header's without its header; the others; the header's as it is

static bool is_bad(int i) { return j.bad[i / 8] >> (i % 8) & 1; }
static void set_bad(int i, bool y) { j.bad[i / 8] = (uint8_t)(y ? j.bad[i / 8] | 1u << (i % 8) : j.bad[i / 8] & ~(1u << (i % 8))); }
static void piece(int i, uint8_t out[BLOCK])	// the map's so manieth block
{
	const uint32_t at = (uint32_t)i * BLOCK, k = j.n - at < BLOCK ? j.n - at : BLOCK;
	memcpy(out, j.map + at, k);
	memset(out + k, 0xFF, BLOCK - k);
}
static void show(int done, int of)
{
	dm_lock();
	T.done = (uint16_t)done;
	T.of = (uint16_t)of;
	dm_unlock();
	dm_changed();
}
static void over(int state, const char *why)
{
	dm_lock();
	T.state = (uint8_t)state;
	snprintf(T.why, sizeof(T.why), "%s", why ? why : "");
	dm_unlock();
	j.phase = P_NONE;
	j.what = DMTP_NONE;
	dm_changed();
}
static void fail(const char *why)
{
	if (j.phase >= P_BLOCK && j.phase <= P_COMMIT) {	// (what it was told of a block it is to forget first)
		snprintf(j.why, sizeof(j.why), "%s", why);
		j.phase = P_ABORT;
		j.tries = 0;
		return;
	}
	over(DMTPS_FAILED, why);
}
static void go(int phase)
{
	j.phase = (uint8_t)phase;
	j.tries = 0;
	j.off = j.len = 0;
}

const char *dm32_topo_go(int what, const uint8_t *map, uint32_t n, bool anyway)
{
	const char *why = !dm32_wanted() ? "The USB port is off" : !dm32_cps_can() ? "The radio's firmware can't take it this way: put a newer Tropo on it" : NULL;
	if (!why && what != DMTP_REMOVE && (n < HEADER || n > BLOCKS * BLOCK))
		why = "That can't be a contour map";
	dm_lock();
	if (!why && j.what)
		why = "Something is being done with the radio's contour map already";
	if (!why) {
		memset(&T, 0, sizeof(T));
		T.what = (uint8_t)what;
		T.state = DMTPS_GOES;
		memset(&j, 0, sizeof(j));
		j.map = map;
		j.n = n;
		j.blocks = (int)((n + BLOCK - 1) / BLOCK);
		j.anyway = anyway;
		j.phase = P_INFO;
		j.next_ms = dm_ms();
		j.what = (uint8_t)what;
	}
	dm_unlock();
	return why;
}
void dm32_topo_stop(void) { j.stop = true; }
void dm32_topo(dm_topo_t *t)
{
	dm_lock();
	*t = T;
	dm_unlock();
}
void dm_topo_lost(void)
{
	if (j.what)
		over(DMTPS_FAILED, j.what == DMTP_LOAD && j.phase >= P_BLOCK ? "The radio went away. What it has got so far stays in it: loaded again, it goes on from there." : "The radio went away.");
}

// One request. True: its answer is there. False: there is none yet, or it is over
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
		j.tries = 0;
		j.busy = false;
		return true;
	}
	if (st == DL_GONE || !j.what)		// (dm_topo_lost has been called)
		return false;
	if (st == DL_BUSY) {
		if (!j.busy)
			j.busy_ms = dm_ms();
		j.busy = true;
		j.next_ms = dm_ms() + 25u;
		if (dm_ms() - j.busy_ms > 8000u)
			fail("The radio is busy with something else: try again in a moment.");
		return false;
	}
	j.busy = false;
	const int why = st == DL_REFUSED && n ? r[0] : 0;
	if (st < 0 || st == DL_OK || st == DL_BAD_CRC || why == R_STATE || why == R_CRC || why == R_STREAM) {
		// lost on the way: a block that isn't known to have come right goes again from its beginning, and a session that has run
		// out is begun again
		j.next_ms = dm_ms() + 40u;
		if (++j.tries > TRIES || (why && ++j.starts > TRIES)) {
			fail("The radio didn't answer rightly. Is the cable right in? What it has got so far stays in it.");
			return false;
		}
		if (j.phase == P_BEGIN && why == R_STATE) {	// (one is open still)
			static const uint8_t a[1] = { OP_ABORT };
			(void)dm_ask(DL_CODEPLUG, a, 1, NULL, 0, NULL);
		} else if (why == R_STATE) {
			j.phase = P_BEGIN;
		} else if (j.phase == P_END || (j.phase == P_DATA && why)) {
			j.phase = P_BLOCK;
		}
		return false;
	}
	fail(why == 1 ? "The radio has no room for a contour map: put a newer Tropo on it." : why == 2 || why == 9 ? "The radio's memory couldn't be written." :
	     st == DL_UNAVAILABLE || st == DL_UNKNOWN ? "The radio's firmware can't take it this way: put a newer Tropo on it." : "The radio refused it.");
	return false;
}
// The radio's block at that address, into j.block. True: it is there
static bool read_block(uint32_t a)
{
	static EXT_BSS uint8_t r[DL_REPLY_MAX];
	uint8_t q[6];
	int got;
	dl_p32(q, a);
	dl_p16(q + 4, (uint16_t)j.off);
	if (!say(OP_READ, q, 6, r, sizeof(r), &got, 14))
		return false;
	const int format = r[4], n = dl_u16(r + 5), k = got - 14;
	const uint32_t crc = dl_u32(r + 7);
	bool right = dl_u32(r) == a && dl_u16(r + 11) == j.off && n <= (int)sizeof(j.stream) && k <= n - j.off && (!j.off || (n == j.len && crc == j.crc)) && (format == FMT_BLANK || k > 0);
	if (right && format != FMT_BLANK) {
		memcpy(j.stream + j.off, r + 14, (size_t)k);
		j.len = n;
		j.crc = crc;
		j.off += k;
		if (j.off < n)
			return false;
		right = cp_lz_open(j.block, j.stream, n);
	} else if (right) {
		memset(j.block, 0xFF, BLOCK);
	}
	j.off = 0;
	if (right && cp_crc(j.block, BLOCK) == crc)
		return true;
	if (++j.starts > TRIES)
		fail("What the radio has can't be read: try again.");
	return false;
}

static void info_step(void)
{
	static uint8_t r[64];
	int got;
	if (!say(OP_INFO, NULL, 0, r, sizeof(r), &got, 26))
		return;
	if (r[0] != 1 || dl_u16(r + 2) != BLOCK || r[5] < DATA_MOST) {
		fail("The radio speaks a newer form of this: update the P4.");
		return;
	}
	if (j.what != DMTP_LOOK && !(r[1] & 2)) {
		fail("The radio's memory can't be written now.");
		return;
	}
	const uint32_t flash = dl_u32(r + 12), end = dl_u32(r + 16);
	j.start = flash + PLACE;
	if (end <= j.start || j.n > end - j.start) {
		fail("The radio has no room for this map.");
		return;
	}
	go(j.what == DMTP_REMOVE ? P_HEAD : P_DB);
}
static void db_step(void)		// its DMR ID database: is there one, and does it need the map's room?
{
	if (!read_block(j.start - PLACE + DB_AT))
		return;
	const uint8_t *h = j.block;
	uint32_t count = 0;
	bool fits = true;
	if (h[0] == 'I' && h[1] == 'd' && h[2] == 'N' && h[3] > 0x4A) {
		count = dl_u32(h + 8);
		fits = count <= (DB_FIRST - 12u) / (uint32_t)(h[3] - 0x4A);
	} else if (h[0] == 'I' && h[1] == 'd' && h[2] == 'C' && !h[3] && h[4] == 1) {
		count = dl_u32(h + 8);
		fits = dl_u32(h + 12) <= DB_FIRST;
	}
	dm_lock();
	T.db_known = true;
	T.db_count = count;
	T.db_fits = fits;
	dm_unlock();
	j.at = 0;
	go(P_SUMS);
}
static void begin(void)			// some of it is to be written
{
	j.now = N_FIRST;
	j.at = 0;
	j.left = 0;
	for (int i = 1; i < j.blocks; i++)
		j.left += is_bad(i);
	show(0, j.left + 1);
	go(P_BEGIN);
}
static void looked(void)		// all of the radio's checks are there
{
	int bad = 0;
	for (int i = 0; i < j.blocks; i++)
		bad += is_bad(i);
	dm_lock();
	T.blocks = (uint16_t)j.blocks;
	T.have = (uint16_t)(j.blocks - bad);
	T.on_radio = !bad ? DMTPM_WHOLE : j.some ? DMTPM_PART : DMTPM_NONE;
	const bool needs = T.db_count && !T.db_fits;
	dm_unlock();
	if (j.phase == P_CHECK) {
		char b[120];
		snprintf(b, sizeof(b), "%d of its blocks aren't right on the radio: load it again.", bad);
		over(bad ? DMTPS_FAILED : DMTPS_DONE, bad ? b : NULL);
	} else if (!bad) {
		over(DMTPS_DONE, NULL);
	} else if (j.what == DMTP_LOAD && needs && !j.anyway) {
		dm_lock();
		T.database = true;
		dm_unlock();
		fail("The radio's DMR callsigns (its DMR ID database) need the room that the map takes: loading the map wipes them.");
	} else if (j.what == DMTP_LOAD) {
		begin();
	} else {
		go(P_HEAD);			// (is what it has there another map?)
	}
}
static void sums_step(void)
{
	static uint8_t r[8 + 4 * SUMS_MOST];
	uint8_t q[5];
	int got;
	const int n = j.blocks - j.at < SUMS_MOST ? j.blocks - j.at : SUMS_MOST;
	const uint32_t a = j.start + (uint32_t)j.at * BLOCK;
	dl_p32(q, a);
	q[4] = (uint8_t)n;
	if (!say(OP_SUMS, q, 5, r, sizeof(r), &got, 7 + 4 * n))
		return;
	if (dl_u32(r) != a || r[4] != n)
		return;
	for (int i = 0; i < n; i++) {
		piece(j.at + i, j.block);
		const bool same = cp_crc(j.block, BLOCK) == dl_u32(r + 7 + 4 * i);
		set_bad(j.at + i, !same);
		j.some |= same && !(dl_u16(r + 5) >> i & 1);
	}
	j.at += n;
	show(j.at, j.blocks);
	if (j.at == j.blocks)
		looked();
}
static void head_step(void)		// what is where the map's header goes
{
	if (!read_block(j.start))
		return;
	const bool one = !memcmp(j.block, "TNTP", 4);
	if (j.what == DMTP_REMOVE) {
		if (!one) {
			dm_lock();
			T.on_radio = DMTPM_NONE;
			dm_unlock();
			over(DMTPS_DONE, NULL);
			return;
		}
		j.now = N_FIRST;
		go(P_BEGIN);
		return;
	}
	if (one) {
		dm_lock();
		T.on_radio = DMTPM_OTHER;
		dm_unlock();
	}
	over(DMTPS_DONE, NULL);
}
static void next(void)			// that block is in: which one now
{
	if (j.what == DMTP_REMOVE) {
		go(P_COMMIT);
		return;
	}
	if (j.now == N_LAST) {
		show(T.of, T.of);
		go(P_COMMIT);
		return;
	}
	if (j.now == N_REST) {
		set_bad(j.at, false);
		dm_lock();
		T.have++;
		T.on_radio = DMTPM_PART;
		dm_unlock();
		show(T.done + 1, T.of);
	}
	j.now = N_REST;
	j.at = j.at < 1 ? 1 : j.at;
	while (j.at < j.blocks && !is_bad(j.at))
		j.at++;
	if (j.at == j.blocks)
		j.now = N_LAST;
	j.starts = 0;
	go(P_BLOCK);
}
static void write_step(void)
{
	static uint8_t r[64];
	uint8_t q[DL_REQ_MAX];
	int got;
	switch (j.phase) {
	case P_BEGIN:
		q[0] = 0;			// straight in
		if (say(OP_BEGIN, q, 1, r, sizeof(r), &got, 0))
			go(P_BLOCK);		// (the one that was under way, if it is begun again)
		return;
	case P_BLOCK: {
		const int i = j.now == N_REST ? j.at : 0;
		if (j.what == DMTP_REMOVE) {
			memset(j.block, 0xFF, BLOCK);
		} else {
			piece(i, j.block);
			if (j.now == N_FIRST)
				memset(j.block, 0xFF, HEADER);
		}
		bool blank = true;
		for (uint32_t b = 0; blank && b < BLOCK; b++)
			blank = j.block[b] == 0xFF;
		j.len = blank ? 0 : cp_lz_pack(j.stream, j.block);
		j.off = 0;
		dl_p32(q, j.start + (uint32_t)i * BLOCK);
		q[4] = blank ? FMT_BLANK : FMT_LZ4;
		dl_p16(q + 5, (uint16_t)j.len);
		dl_p32(q + 7, cp_crc(j.block, BLOCK));
		if (say(OP_BLOCK, q, 11, r, sizeof(r), &got, 0))
			j.phase = blank ? P_END : P_DATA;
		return;
	}
	case P_DATA: {
		const int k = j.len - j.off < DATA_MOST ? j.len - j.off : DATA_MOST;
		dl_p16(q, (uint16_t)j.off);
		memcpy(q + 2, j.stream + j.off, (size_t)k);
		if (!say(OP_DATA, q, 2 + k, r, sizeof(r), &got, 2))
			return;
		if (dl_u16(r) != j.off + k) {
			if (++j.starts > TRIES)
				fail("The radio didn't answer rightly. Is the cable right in? What it has got so far stays in it.");
			else
				j.phase = P_BLOCK;
			return;
		}
		j.off += k;
		if (j.off == j.len)
			j.phase = P_END;
		return;
	}
	case P_END:
		if (say(OP_END, NULL, 0, r, sizeof(r), &got, 0))
			next();
		return;
	case P_COMMIT:
		if (!say(OP_COMMIT, NULL, 0, r, sizeof(r), &got, 0))
			return;
		if (j.what == DMTP_REMOVE) {
			dm_lock();
			T.on_radio = DMTPM_NONE;
			dm_unlock();
			over(DMTPS_DONE, NULL);
			return;
		}
		j.at = 0;
		dm_lock();
		T.checks = true;
		dm_unlock();
		show(0, j.blocks);
		go(P_CHECK);
		return;
	default: return;
	}
}
bool dm_topo_step(uint32_t *wait)
{
	if (!j.what)
		return false;
	if (!dm_due(j.next_ms)) {
		const uint32_t w = j.next_ms - dm_ms();
		*wait = w < *wait ? w : *wait;
		return false;
	}
	if (j.stop && j.phase != P_ABORT && j.phase != P_COMMIT && j.phase != P_CHECK && j.now != N_LAST) {
		j.stop = false;
		fail(j.what == DMTP_LOAD && j.phase >= P_BLOCK ? "Stopped. What the radio has got so far stays in it: loaded again, it goes on from there." : "Stopped.");
	}
	switch (j.phase) {
	case P_NONE: return false;		// (it was over with that)
	case P_INFO: info_step(); break;
	case P_DB: db_step(); break;
	case P_SUMS:
	case P_CHECK: sums_step(); break;
	case P_HEAD: head_step(); break;
	case P_ABORT: {
		static const uint8_t q[1] = { OP_ABORT };
		if (dm_ask(DL_CODEPLUG, q, 1, NULL, 0, NULL) != DL_GONE && j.what)
			over(DMTPS_FAILED, j.why);
		break;
	}
	default: write_step(); break;
	}
	*wait = 0;
	return true;
}
