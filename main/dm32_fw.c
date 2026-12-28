// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo put on the DM-32UV down its programming cable while it is on, with no key to hold, the way RadioFoundry's own tools do it
// (their stub/stubtool.py, docs/spec/stub-entry.md). The Tropo that runs takes a small program into its memory (dm32_stub.h) and
// makes way for it. From there on the radio does what that one is told, for as long as it has power: it says what is in the radio's
// program memory, piece by piece of 4 KB, and writes those that aren't as they are to be; each is read back at once, and all of them
// once more at the end. Then it starts the radio again.
//
// Only the application's own place is ever written: not what starts the radio, below it, and not the codec, above it. Until the first
// piece is written the radio can be started again as it was, and that is what is done if anything is wrong. After that it is gone on
// with: a cable that is pulled out and put back, or a P4 that was switched off, finds the small program where it was
#include "dm32_own.h"
#include "dm32_stub.h"
#include "p4/cplug.h"			// cp_crc: CRC-32
#include "p4/hrcodec.h"
#include "hw.h"
#include <stdio.h>
#include <string.h>

enum { E_INFO, E_BEGIN, E_DATA, E_ENTER };	// Tropo's side of it: these four of DL_STUB
#define MAGIC		0x42533743u
#define PIECE_MOST	(DL_REQ_MAX - 5)

enum { OP_HELLO = 0x01, OP_PEEK, OP_POKE, OP_SPI = 0x05, OP_SUMS = 0x07, OP_CONFIG = 0x0D, OP_WRITE = 0x0E };	// the small program's
enum { ST_OK = 0x05, ST_BADSUM = 0x0A, ST_BADOP, ST_SLOW, ST_LONG = 0x0E, ST_LOCKED };
enum { T_NOTHING = -1 };		// no answer, or a damaged one
#define PROG		0x04000000u	// the program memory's own bus
#define SECTOR		4096u
#define APP_START	0xC000u		// what starts the radio is below,
#define APP_END		0xE8000u	// ... and its codec from there on
#define READ		1024u		// of it at once: the small program takes no more
#define SECTORS		((APP_END - APP_START) / SECTOR)
#define AT_ONCE		16
#define TIMER		0x14000018u	// counts down
#define RADIO_HZ	84000000u	// ... at this rate under Tropo on this radio
#define BOARD		1		// the DM-32UV's number there
#define QUIET_MOST	120000u		// it hasn't answered for this long: somebody has to look at it
#define BACK_MOST	45000u		// after its restart
#define KEYS_MOST	180000u		// for it to be switched on in its update mode,
#define EMPTY_MOST	900000u		// ... and when it has no program any more until then

enum { P_NONE, P_INFO, P_BEGIN, P_DATA, P_ENTER, P_HELLO, P_CLOCK, P_CONFIG, P_SURE, P_ID, P_FIRST, P_HEAD, P_CODEC, P_SUMS, P_WRITE, P_CHECK, P_RESET, P_BACK, P_UPDATE };
static dm_fw_t F;			// what the screens see: under the lock
static bool look;			// a radio that doesn't answer is asked whether it waits
static EXT_BSS dm_boot_t boot;		// its maker's loader (dm32_boot.c)
static EXT_BSS struct {
	volatile uint8_t phase;
	volatile bool stop;
	const uint8_t *img;
	uint32_t n;
	char git[12];
	bool update, gone;		// it goes in in its update mode; whoever ran on it until then has been told that it doesn't any more
	bool waited, wrote, undo, asked;	// it was found waiting; some of its memory has been written; it is only started again, as it was; ... because somebody asked
	char why[160];
	uint32_t load, off, long_;	// long_: of its codec
	int rereads;
	int chunk, tries, noes, enters, rounds, resets, sectors, at;
	uint32_t due_ms, since_ms, heard_ms;
	uint32_t t0, v0, hz;
	bool timed, echo;
	uint8_t todo[SECTORS], bad[SECTORS];
	uint8_t out[6 + 16 + SECTOR], in[6 + READ + 64];
} j;
static EXT_BSS uint8_t codec[HRC_MOST];	// the radio's, for whoever keeps it
static volatile uint32_t codec_n;		// so much of it is there, and right
static uint32_t codec_known;

static void show(int stage, int done, int of)
{
	dm_lock();
	const bool same = F.stage == stage && F.done == done && F.of == of;
	F.stage = (uint8_t)stage;
	F.done = (uint16_t)done;
	F.of = (uint16_t)of;
	dm_unlock();
	if (!same)
		dm_changed();
}
static void quiet(bool on)
{
	if (F.quiet == on)
		return;
	dm_lock();
	F.quiet = on;
	dm_unlock();
	dm_changed();
}
static void over(int stage, int left, const char *why)
{
	dm_lock();
	F.stage = (uint8_t)stage;
	F.left = (uint8_t)left;
	F.quiet = false;
	F.waits = left == DMFL_WAITS;
	snprintf(F.why, sizeof(F.why), "%s", why ? why : "");
	dm_unlock();
	j.phase = P_NONE;
	dm_changed();
}
// It has been started again, and hasn't been heard since
static void not_back(void)
{
	if (j.undo && !j.asked)
		over(DMFW_FAILED, DMFL_GONE, j.why);
	else
		over(j.undo ? DMFW_NONE : DMFW_DONE, DMFL_GONE, j.undo ? "The radio was started again and doesn't answer yet." : j.update ?
		     "It is all in the radio, and the radio was started, but it doesn't answer yet. If its screen stays dark, take its battery out and put it back in, and switch it on." :
		     "It is all in the radio, and checked. The radio was started again and doesn't answer yet. If its screen comes on as always, all is well.");
}
static void go_on(int phase)
{
	j.tries = j.noes = 0;
	j.at = 0;
	j.since_ms = dm_ms();
	j.phase = (uint8_t)phase;
}
// It doesn't go on. What becomes of the radio is by how far it was
static void fail(const char *why)
{
	char b[200];
	if (j.phase < P_HELLO) {
		over(DMFW_FAILED, DMFL_SAME, why);
	} else if (j.phase == P_RESET) {	// all that it was still to be told was to start again
		snprintf(b, sizeof(b), "%s%sSwitch the radio off and on again.", j.undo ? j.why : "It is all in the radio, and checked.", j.undo && !j.why[0] ? "" : " ");
		over(j.undo ? DMFW_FAILED : DMFW_DONE, j.undo ? DMFL_SAME : DMFL_GONE, b);
	} else if (j.wrote || j.waited) {
		over(DMFW_FAILED, DMFL_WAITS, why);
	} else {				// nothing of its memory has been touched: it is started again
		snprintf(j.why, sizeof(j.why), "%s", why);
		j.undo = true;
		if (dm_ms() - j.heard_ms > QUIET_MOST - 15000u)
			j.heard_ms = dm_ms() - (QUIET_MOST - 15000u);
		show(DMFW_RESTART, 0, 0);
		go_on(P_RESET);
	}
}

// ---- The small program's own frames: 02 op length(2) sum 03 and what goes with it, and the same back with how it went for op ----------------------
static void be(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}
static uint32_t of_be(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint8_t sum8(const uint8_t *p, int n)
{
	uint8_t s = 0;
	while (n-- > 0)
		s = (uint8_t)(s + *p++);
	return s;
}
static int frame(uint8_t op, int n)		// what goes with it is in its place already
{
	j.out[0] = 0x02;
	j.out[1] = op;
	j.out[2] = (uint8_t)(n >> 8);
	j.out[3] = (uint8_t)n;
	j.out[4] = sum8(j.out + 6, n);
	j.out[5] = 0x03;
	return 6 + n;
}
#define Q (j.out + 6)
// One request, and what came back: at r, *got of it. -> ST_*, or T_NOTHING
static int talk(uint8_t op, int nq, uint8_t *r, int max, int *got, uint32_t wait)
{
	const dl_port_t *p = dm_port();
	const int n = frame(op, nq);
	*got = 0;
	if (p->drop)
		p->drop(p->ctx);
	if (!p->write(p->ctx, j.out, n))
		return T_NOTHING;
	int have = 0, skip = 0;
	uint32_t last = p->ms();
	wait += (uint32_t)n / 11u;		// (it is on its way for that long)
	for (const uint32_t t0 = last;;) {
		const uint32_t now = p->ms();
		if (now - t0 >= wait || (have && now - last > 300u))
			return T_NOTHING;
		const int k = p->read(p->ctx, j.in + have, (int)sizeof(j.in) - have, have ? 20 : 50);
		if (k < 0)
			return T_NOTHING;
		if (!k)
			continue;
		last = p->ms();
		have += k;
		for (;;) {
			if (skip) {			// a cable that sends back what goes down it: this is ours
				const int s = have < skip ? have : skip;
				memmove(j.in, j.in + s, (size_t)(have - s));
				have -= s;
				skip -= s;
			}
			int i = 0;
			while (i < have && !(j.in[i] == 0x02 && (have - i < 6 || j.in[i + 5] == 0x03)))
				i++;
			if (i && i <= have)
				memmove(j.in, j.in + i, (size_t)(have - i));
			have -= i;
			if (have < 6)
				break;
			if (!skip && !memcmp(j.in, j.out, 6)) {
				j.echo = true;
				skip = n;
				continue;
			}
			const int len = j.in[2] << 8 | j.in[3];
			if (len > (int)sizeof(j.in) - 6)
				return T_NOTHING;
			if (have < 6 + len)
				break;
			if (sum8(j.in + 6, len) != j.in[4] || j.in[1] == ST_BADSUM)
				return T_NOTHING;
			*got = len < max ? len : max;
			if (r)
				memcpy(r, j.in + 6, (size_t)*got);
			return j.in[1];
		}
		if (have == (int)sizeof(j.in))
			return T_NOTHING;
	}
}
// True: its answer is there, and long enough. False: it goes once more at the next step, or it is over
static bool say(uint8_t op, int nq, uint8_t *r, int max, int *got, int least, uint32_t wait, const char *what)
{
	const int st = talk(op, nq, r, max, got, wait);
	if (st == ST_OK && *got >= least) {
		j.tries = j.noes = 0;
		j.heard_ms = dm_ms();
		quiet(false);
		return true;
	}
	if (st == T_NOTHING || st == ST_OK || ++j.noes < 6) {	// lost on the way, or damaged. (What it says and what it was asked have no check in their frames: a no is only one when it is said again and again)
		if (++j.tries >= 4)
			quiet(true);
		if (dm_ms() - j.heard_ms > QUIET_MOST)
			fail("The radio doesn't answer any more. Is it still on, and the cable in at both ends?");
		return false;
	}
	char why[160];
	snprintf(why, sizeof(why), "%s (%02X at %02X).", st == ST_LOCKED ? "The radio's memory is locked against writing" : st == ST_SLOW ? "The radio's memory doesn't finish" : what, st, op);
	fail(why);
	return false;
}
static bool hello(uint8_t *r, int *got, uint32_t wait) { return talk(OP_HELLO, 0, r, 64, got, wait) == ST_OK && *got >= 43 && !memcmp(r, "C7STUB", 6); }

// ---- For the screens --------------------------------------------------------------------------------------------------------------------------
void dm32_fw(dm_fw_t *f)
{
	dm_lock();
	*f = F;
	dm_unlock();
}
bool dm32_fw_going(void) { return j.phase != P_NONE; }
void dm32_fw_look(bool on) { look = on; }
void dm32_fw_stop(void) { j.stop = true; }
void dm32_fw_codec_known(uint32_t check) { codec_known = check; }
const uint8_t *dm32_fw_codec(uint32_t *n) { return (*n = codec_n) ? codec : NULL; }
void dm32_fw_codec_taken(void) { codec_n = 0; }
const char *dm32_fw_can(void)
{
	static char why[96];
	dm_view_t v;
	dm_fw_t f;
	dm32_view(&v);
	dm32_fw(&f);
	if (!dm32_wanted())
		return "The USB port is off";
	if (f.waits)
		return NULL;
	if (v.state != DM_READY)
		return "There is no DM-32 on the cable";
	if (strcmp(v.board, "DM-32UV") && strcmp(v.board, "DM-32") && strcmp(v.board, "dm32")) {
		snprintf(why, sizeof(why), "The radio on the cable is a %s, and this is for a DM-32UV", v.board);
		return why;
	}
	return NULL;
}
const char *dm32_fw_install(const uint8_t *img, uint32_t n, const char *git)
{
	const char *why = dm32_fw_can();
	if (why)
		return why;
	if (j.phase != P_NONE)
		return "It is being installed already";
	if (n < 0x10000u || n > APP_END - APP_START)
		return "That can't be Tropo for the DM-32UV: it hasn't the size of it";
	bool same = true;
	for (int i = 1; i < 64; i++)
		same &= img[i] == img[0];
	if (same || !dl_u32(img))
		return "That isn't a radio's firmware";
	dm_lock();
	const bool waits = F.waits;
	memset(&j, 0, sizeof(j));
	j.img = img;
	j.n = n;
	snprintf(j.git, sizeof(j.git), "%s", git ? git : "");
	j.waited = waits;
	j.sectors = (int)((n + SECTOR - 1) / SECTOR);
	memset(&F, 0, sizeof(F));
	F.stage = DMFW_ENTER;
	dm_unlock();
	j.heard_ms = dm_ms();
	go_on(waits ? P_HELLO : P_INFO);	// (from here on it is the cable's task's)
	dm_changed();
	return NULL;
}
const char *dm32_fw_update(const uint8_t *img, uint32_t n, const char *git)
{
	dm_view_t v;
	char name[40];
	dm32_view(&v);
	if (!dm32_wanted())
		return "The USB port is off";
	if (v.state < DM_LOOKING)
		return "There is no cable in the P4's USB socket";
	if (j.phase != P_NONE)
		return "It is being installed already";
	bool same = true;
	for (int i = 1; i < 64; i++)
		same &= img[i] == img[0];
	if (same || !dl_u32(img) || n > DM_FW_MOST)
		return "That isn't a radio's firmware";
	if (n < DM_FW_CODEC + 128u || dl_u32(img + DM_FW_CODEC) != 0x43524444u)
		return "It has no codec with it, and in its update mode the radio loses its own";
	snprintf(name, sizeof(name), "tropo-%.12s.bin", git && git[0] ? git : "dm32");
	dm_lock();
	memset(&j, 0, sizeof(j));
	j.update = true;
	snprintf(j.git, sizeof(j.git), "%s", git ? git : "");
	memset(&F, 0, sizeof(F));
	F.stage = DMFW_KEYS;
	dm_unlock();
	dm_boot_begin(&boot, img, n, name);
	j.phase = P_UPDATE;
	dm_changed();
	return NULL;
}
const char *dm32_fw_restart(void)
{
	if (!F.waits || j.phase != P_NONE)
		return "The radio isn't waiting";
	dm_lock();
	memset(&j, 0, sizeof(j));
	j.waited = j.undo = j.asked = true;
	memset(&F, 0, sizeof(F));
	F.stage = DMFW_RESTART;
	dm_unlock();
	j.heard_ms = dm_ms();
	go_on(P_HELLO);
	dm_changed();
	return NULL;
}

void dm_fw_new(void)
{
	memset(&j, 0, sizeof(j));
	memset(&F, 0, sizeof(F));
	look = false;
}

// ---- The cable's own task ----------------------------------------------------------------------------------------------------------------------
bool dm_fw_first(void) { return j.phase != P_NONE && j.phase != P_BACK; }
bool dm_fw_waits(void) { return F.waits && j.phase == P_NONE; }
void dm_fw_found(const char *git)		// the radio is there, and runs Tropo: this one
{
	const bool was = F.waits;
	dm_lock();
	F.waits = false;
	snprintf(F.git, sizeof(F.git), "%s", git);
	dm_unlock();
	if (was)
		dm_changed();
	if (j.phase != P_BACK)
		return;
	if (j.undo) {
		over(j.asked ? DMFW_NONE : DMFW_FAILED, DMFL_SAME, j.why);
	} else if (j.git[0] && strncmp(git, j.git, strlen(j.git))) {
		char why[120];
		snprintf(why, sizeof(why), "The radio has started again, with %s and not %s.", git[0] ? git : "a firmware that doesn't say which", j.git);
		over(DMFW_FAILED, DMFL_OTHER, why);
	} else {
		over(DMFW_DONE, DMFL_SAME, NULL);
	}
}
void dm_fw_lost(void)			// it has stopped answering as Tropo does, or the cable is out
{
	if (j.phase >= P_INFO && j.phase < P_ENTER)
		over(DMFW_FAILED, DMFL_SAME, "The radio went away. Nothing in it has changed.");
}
static bool waited_out(void)			// for the radio to be switched on in its update mode: not for ever, and not once it was stopped
{
	const bool long_ = dm_ms() - boot.since_ms > (boot.erased ? EMPTY_MOST : KEYS_MOST);
	if (!j.stop && !long_)
		return false;
	over(DMFW_FAILED, boot.erased ? DMFL_EMPTY : DMFL_SAME, boot.erased ?
	     (j.stop ? "Stopped. The radio has no whole program now: it doesn't start until one is put on it, in its update mode." :
	      "The radio doesn't answer in its update mode. It has no whole program now: it doesn't start until one is put on it.") :
	     j.stop ? "Stopped. Nothing in the radio has changed." : "The radio didn't answer in its update mode. Nothing in it has changed. Is the cable right in, and were both keys held while it was switched on?");
	return true;
}
void dm_fw_no_cable(void)		// at every step without one
{
	if (j.phase == P_NONE) {
		if (F.waits) {
			dm_lock();
			F.waits = false;	// (found again when it is back)
			dm_unlock();
			dm_changed();
		}
		return;
	}
	if (j.phase < P_ENTER)
		return;			// (dm_fw_lost is told)
	quiet(true);
	if (j.phase == P_UPDATE) {
		if (boot.state == DBT_WIPES || boot.state == DBT_WRITES)
			dm_boot_again(&boot);
		(void)waited_out();
		return;
	}
	if (j.phase == P_BACK && dm_ms() - j.since_ms > QUIET_MOST)
		not_back();
	else if (j.phase != P_BACK && dm_ms() - j.heard_ms > QUIET_MOST)
		over(DMFW_FAILED, j.wrote || j.waited ? DMFL_WAITS : DMFL_SAME, "The cable is out. The radio waits for as long as it is on: put it back in.");
}
static void update_step(uint32_t *wait)		// in its update mode
{
	if (!j.gone) {
		j.gone = true;
		dm_radio_gone();
	}
	*wait = 1;
	if (boot.state != DBT_WAITS)
		j.stop = false;			// (it goes on to the end from here)
	else if (waited_out())
		return;
	quiet(false);
	dm_boot_step(&boot);
	switch (boot.state) {
	case DBT_WAITS: show(DMFW_KEYS, boot.again, 0); break;
	case DBT_WIPES: show(DMFW_WIPE, 0, 0); break;
	case DBT_WRITES: show(DMFW_WRITE, (int)boot.at, (int)boot.of); break;
	case DBT_FAILED: over(DMFW_FAILED, DMFL_SAME, boot.why); break;
	default:				// it starts by itself
		show(DMFW_RESTART, 0, 0);
		j.since_ms = dm_ms();
		j.phase = P_BACK;
		dm_look_in(2500);
		*wait = 100;
		break;
	}
}
// Nobody answers as Tropo does: is it the small program that waits there? (Only asked while somebody wants to know: dm32_fw_look)
void dm_fw_nobody(void)
{
	static uint8_t r[64];
	int got;
	if (j.phase != P_NONE || !look)
		return;
	const bool waits = hello(r, &got, 400) || hello(r, &got, 400);
	if (waits == F.waits)
		return;
	dm_lock();
	F.waits = waits;
	dm_unlock();
	dm_changed();
}

static uint32_t sum_of(int i)			// what that piece of 4 KB is to be
{
	const uint32_t at = (uint32_t)i * SECTOR, k = j.n - at < SECTOR ? j.n - at : SECTOR;
	if (k == SECTOR)
		return cp_crc(j.img + at, SECTOR);
	uint8_t *const p = Q;			// (what is about to go out isn't there yet)
	memcpy(p, j.img + at, k);
	memset(p + k, 0xFF, SECTOR - k);
	return cp_crc(p, SECTOR);
}
static int left_to_do(void)
{
	int n = 0;
	for (int i = 0; i < j.sectors; i++)
		n += j.todo[i];
	return n;
}
// The checks of the next so many pieces, against what they are to be. True: that was all of them
static bool sums(uint8_t *r)
{
	const int n = j.sectors - j.at < AT_ONCE ? j.sectors - j.at : AT_ONCE;
	int got;
	be(Q, PROG);
	Q[4] = 1;
	Q[5] = 0;
	be(Q + 6, APP_START + (uint32_t)j.at * SECTOR);
	Q[10] = 0;
	Q[11] = (uint8_t)n;
	if (!say(OP_SUMS, 12, r, 5 * AT_ONCE, &got, 5 * n, 1000u + 150u * (uint32_t)n, "The radio's memory can't be looked at"))
		return false;
	for (int i = 0; i < n; i++)
		j.todo[j.at + i] = of_be(r + 5 * i) != sum_of(j.at + i);
	j.at += n;
	return j.at == j.sectors;
}

// Was that no answer, or one that says to ask again? (An answer of its own to what we asked is what is left)
static bool again(int st)
{
	if (st >= 0 && st != DL_BUSY && st != DL_BAD_CRC)
		return false;
	if (j.phase != P_NONE && ++j.tries > 60)
		fail("The radio doesn't say yes or no. Nothing in it has changed.");
	return true;
}
static void enter_step(uint32_t *wait)		// while Tropo runs on it
{
	uint8_t q[DL_REQ_MAX], r[32];
	int got = 0, st;
	switch (j.phase) {
	case P_INFO:
		q[0] = E_INFO;
		st = dm_ask(DL_STUB, q, 1, r, sizeof(r), &got);
		if (again(st))
			break;
		if (st != DL_OK || got < 14 || dl_u32(r) != MAGIC) {
			fail("The Tropo that is on the radio can't be changed this way, with the radio on. Once, it has to be put on in its update mode: the page has that under \"If the radio doesn't start\".");
			break;
		}
		j.load = dl_u32(r + 4);
		j.chunk = dl_u16(r + 12) < PIECE_MOST ? dl_u16(r + 12) : PIECE_MOST;
		// (it copies itself to where it runs: that mustn't be where it is being read from)
		if (dl_u32(r + 8) < DM_STUB_N || j.load & 3u || j.chunk < 8 || (j.load != DM_STUB_RUN && j.load < DM_STUB_RUN + DM_STUB_N && DM_STUB_RUN < j.load + DM_STUB_N)) {
			fail("The radio has no room for what is to write its memory.");
			break;
		}
		go_on(P_BEGIN);
		break;
	case P_BEGIN:
		q[0] = E_BEGIN;
		dl_p32(q + 1, MAGIC);
		dl_p32(q + 5, DM_STUB_N);
		dl_p32(q + 9, cp_crc(dm_stub, DM_STUB_N));
		dl_p32(q + 13, j.load);
		st = dm_ask(DL_STUB, q, 17, r, sizeof(r), &got);
		if (again(st))
			break;
		if (st != DL_OK) {
			fail("The radio doesn't take what is to write its memory.");
			break;
		}
		j.off = 0;
		go_on(P_DATA);
		break;
	case P_DATA:
		if (j.stop) {
			over(DMFW_FAILED, DMFL_SAME, "Stopped. Nothing in the radio has changed.");
			return;
		}
		{
			const int n = DM_STUB_N - j.off < (uint32_t)j.chunk ? (int)(DM_STUB_N - j.off) : j.chunk;
			q[0] = E_DATA;
			dl_p32(q + 1, j.off);
			memcpy(q + 5, dm_stub + j.off, (size_t)n);
			st = dm_ask(DL_STUB, q, 5 + n, r, sizeof(r), &got);
			if (again(st))
				break;
			if (st != DL_OK) {	// (it has been switched off and on meanwhile: from the beginning)
				if (++j.enters < 3)
					go_on(P_BEGIN);
				else
					fail("The radio doesn't take what is to write its memory.");
				break;
			}
			j.tries = 0;
			j.off += (uint32_t)n;
			show(DMFW_ENTER, (int)j.off, DM_STUB_N);
			if (j.off == DM_STUB_N)
				go_on(P_ENTER);
		}
		break;
	default:
		q[0] = E_ENTER;
		dl_p32(q + 1, MAGIC);
		st = dl_request(dm_link(), DL_STUB, q, 5, r, sizeof(r), &got, 1000);
		if (st == DL_BUSY) {			// it is transmitting: once it is done
			quiet(true);
			*wait = 500;
			if (dm_ms() - j.since_ms > QUIET_MOST)
				fail("The radio is on the air all the time. Nothing in it has changed.");
			return;
		}
		if (st == DL_BAD_ARG && ++j.enters < 3) {	// not all of it came through
			go_on(P_BEGIN);
			return;
		}
		if (st > 0) {
			fail("The radio doesn't make way for what is to write its memory.");
			return;
		}
		// (with no answer it may well have gone over to it: that is seen next)
		j.enters++;
		quiet(false);
		go_on(P_HELLO);
		dm_radio_gone();
		*wait = 300;
		return;
	}
	*wait = st == DL_BUSY ? 200 : 1;
}

static void codec_step(void)			// its beginning, which says how long it is; then all of it, a kilobyte at a time
{
	static EXT_BSS uint8_t b[READ];
	const uint32_t k = j.phase == P_HEAD ? 128u : j.long_ - j.off < READ ? j.long_ - j.off : READ, a = APP_END + j.off;
	uint32_t n;
	unsigned tag;
	int got;
	be(Q, PROG);
	Q[4] = 1;
	Q[5] = Q[6] = 0;
	Q[7] = 4;
	Q[8] = (uint8_t)(k >> 8);
	Q[9] = (uint8_t)k;
	Q[10] = 0x03;
	Q[11] = (uint8_t)(a >> 16);
	Q[12] = (uint8_t)(a >> 8);
	Q[13] = (uint8_t)a;
	if (!say(OP_SPI, 14, b, sizeof(b), &got, (int)k, 700, "The radio's codec can't be read"))
		return;
	if (j.phase == P_HEAD) {
		const uint32_t end = dl_u32(b + 20) + dl_u32(b + 24), rel = dl_u32(b + 68) + 4u * dl_u32(b + 72);	// (hrcodec.c)
		j.off = 0;
		j.long_ = end > rel ? end : rel;
		if (codec_n || dl_u32(b) != 0x43524444u || j.long_ < 256u || j.long_ > HRC_MOST || (codec_known && dl_u32(b + 64) == codec_known))
			go_on(P_SUMS);		// there is none, or it is known; or the last one hasn't been taken yet
		else
			go_on(P_CODEC);
		return;
	}
	memcpy(codec + j.off, b, k);
	j.off += k;
	show(DMFW_CODEC, (int)(j.off / 1024u), (int)(j.long_ / 1024u));
	if (j.off < j.long_)
		return;
	if (hrc_right(codec, j.long_, &n, &tag) && n == j.long_)
		codec_n = n;
	else if (++j.rereads < 3) {		// (what comes up the cable has no better check than a sum of one byte)
		j.off = 0;
		return;
	}
	show(DMFW_LOOK, 0, j.sectors);
	go_on(P_SUMS);
}
bool dm_fw_step(uint32_t *wait)
{
	static const struct { uint32_t at, v; } off[] = {	// what it has to be told before it starts the radio again (RadioFoundry's reset_chip)
		{ 0x18007EF4u, 0x54464F53u },			// it was asked for: the radio is not to take it for a fall
		{ 0x14010000u, 0x5ADA7200u }, { 0x14010010u, 0 }, { 0x14010000u, 0 },	// its watchdog off
		{ 0x1100005Cu, 0 }, { 0x11000030u, 4 },		// its memory at the pace that it starts with
	};
	static uint8_t r[128];
	int got = 0;
	*wait = 1;
	if (j.phase == P_NONE || j.phase == P_BACK)
		return false;
	if (j.phase == P_UPDATE) {
		update_step(wait);
		return true;
	}
	if (j.phase <= P_ENTER) {
		enter_step(wait);
		return true;
	}
	if (j.due_ms && !dm_due(j.due_ms)) {
		*wait = 20;
		return true;
	}
	j.due_ms = 0;
	if (j.stop && j.phase < P_WRITE && !j.waited) {	// (once it is being written it goes on to the end)
		j.stop = false;
		fail("Stopped. The radio was started again as it was.");
		return true;
	}
	switch (j.phase) {
	case P_HELLO:
		if (hello(r, &got, 500)) {
			quiet(false);
			j.heard_ms = dm_ms();
			if (j.echo) {
				fail("This cable sends back all that goes down it, and an installation can't go through one like that. Use another.");
				break;
			}
			if (r[6] < 7) {
				fail("Something else than what was sent answers in the radio.");
				break;
			}
			if (j.undo) {		// it is only to start again
				go_on(P_RESET);
				break;
			}
			show(DMFW_LOOK, 0, j.sectors);
			j.timed = false;
			go_on(r[17] == BOARD && !r[18] ? P_ID : P_CLOCK);
			break;
		}
		// it didn't go over to it after all (it went on the air just then)? Then it is still Tropo that answers
		if (++j.tries % 4 == 0 && !j.waited && j.enters < 3 && dm_ping()) {
			go_on(P_INFO);
			break;
		}
		if (j.tries >= 4)
			quiet(true);
		if (dm_ms() - j.since_ms > (j.waited ? QUIET_MOST : 30000u))
			over(DMFW_FAILED, j.waited ? DMFL_WAITS : DMFL_SAME, j.waited ? "The radio doesn't answer. Is it still on, and the cable in at both ends?" :
			     "The radio has made way and doesn't answer. Switch it off and on again: nothing in it has changed.");
		*wait = 250;
		break;
	case P_CLOCK:				// how fast its timer runs: what it is told next is worked out from that
		{
			be(Q, TIMER);
			Q[4] = 0;
			Q[5] = 4;
			const uint32_t t = dm_ms();
			if (!say(OP_PEEK, 6, r, sizeof(r), &got, 4, 500, "The radio's timer can't be read"))
				break;
			const uint32_t v = dl_u32(r);
			if (!j.timed) {
				j.timed = true;
				j.t0 = t;
				j.v0 = v;
				j.due_ms = dm_ms() + 1000u;
				break;
			}
			j.hz = (uint32_t)((uint64_t)(j.v0 - v) * 1000u / (t - j.t0 ? t - j.t0 : 1));
			if (j.hz > RADIO_HZ / 100u * 96u && j.hz < RADIO_HZ / 100u * 104u)
				j.hz = RADIO_HZ;	// (by a clock that counts milliseconds it is only known so well)
			else
				j.hz = (j.hz + 500000u) / 1000000u * 1000000u;
			if (j.hz < 2000000u || j.hz > 400000000u) {
				fail("The radio's timer runs at a pace that can't be right.");
				break;
			}
			go_on(P_CONFIG);
		}
		break;
	case P_CONFIG:
		{
			static const uint8_t board[8] = { 255, 255, 33, 32, BOARD, 0, 3, 0 };	// no latch and no key of its own; its LEDs; which radio; no NAND; this cable's port
			be(Q, j.hz);
			be(Q + 4, j.hz);
			memcpy(Q + 8, board, 8);
			if (say(OP_CONFIG, 16, r, sizeof(r), &got, 0, 500, "The radio isn't taken for a DM-32UV"))
				go_on(P_SURE);
		}
		break;
	case P_SURE:				// it writes nothing before it has been told, and so has to be sure of that too
		if (!say(OP_HELLO, 0, r, sizeof(r), &got, 43, 500, "It doesn't say which radio it is"))
			break;
		if (r[17] != BOARD || r[18])
			fail("The radio isn't taken for a DM-32UV.");
		else
			go_on(P_ID);
		break;
	case P_ID:				// is it there at all
	case P_FIRST:				// and what it starts with
		be(Q, PROG);
		Q[4] = 1;
		Q[5] = 0;
		Q[6] = 0;
		Q[8] = 0;
		if (j.phase == P_ID) {
			Q[7] = 1;
			Q[9] = 3;
			Q[10] = 0x9F;
			if (!say(OP_SPI, 11, r, sizeof(r), &got, 3, 500, "The radio's memory doesn't answer"))
				break;
			if ((r[0] == 0xFF && r[1] == 0xFF && r[2] == 0xFF) || (!r[0] && !r[1] && !r[2]))
				fail("The radio's memory doesn't answer.");
			else
				go_on(P_FIRST);
			break;
		}
		Q[7] = 4;
		Q[9] = 4;
		Q[10] = 0x03;
		Q[11] = (uint8_t)(APP_START >> 16);
		Q[12] = (uint8_t)(APP_START >> 8);
		Q[13] = (uint8_t)APP_START;
		if (!say(OP_SPI, 14, r, sizeof(r), &got, 4, 500, "The radio's memory can't be read"))
			break;
		{
			static const uint8_t stage[4] = { 0x2C, 0x11, 0x01, 0xC0 };	// a loader of RadioFoundry's own, that other radios have there
			if (!memcmp(r, stage, 4) && memcmp(j.img, stage, 4))
				fail("The radio is started by something that this would write over.");
			else {
				j.off = 0;
				go_on(P_HEAD);
			}
		}
		break;
	case P_HEAD:				// its codec isn't written over, and is read once all the same: a radio that is without a program one day needs it
	case P_CODEC:
		codec_step();
		break;
	case P_SUMS:
		if (sums(r)) {
			const int n = left_to_do();
			dm_lock();
			F.pieces = (uint16_t)j.sectors;
			F.same = (uint16_t)(j.sectors - n);
			dm_unlock();
			if (n) {
				go_on(P_WRITE);
				show(DMFW_WRITE, 0, n);
			} else {
				go_on(P_RESET);
				show(DMFW_RESTART, 0, 0);
			}
		} else if (j.phase == P_SUMS) {
			show(DMFW_LOOK, j.at, j.sectors);
		}
		break;
	case P_WRITE:
		{
			while (j.at < j.sectors && !j.todo[j.at])
				j.at++;
			if (j.at >= j.sectors) {
				go_on(P_CHECK);
				show(DMFW_CHECK, 0, j.sectors);
				break;
			}
			const int i = j.at;
			const uint32_t a = APP_START + (uint32_t)i * SECTOR, want = sum_of(i), k = j.n - (uint32_t)i * SECTOR;
			if (a < APP_START || a + SECTOR > APP_END || a % SECTOR) {	// (it can't be: and nothing outside of that is written, whatever happens)
				fail("That isn't the application's place.");
				break;
			}
			be(Q, PROG);
			Q[4] = 1;
			Q[5] = 0;
			be(Q + 6, a);
			memset(Q + 10, 0xFF, SECTOR);
			memcpy(Q + 10, j.img + (uint32_t)i * SECTOR, k < SECTOR ? k : SECTOR);
			bool blank = true;
			for (uint32_t b = 0; blank && b < SECTOR; b++)
				blank = Q[10 + b] == 0xFF;
			j.wrote = true;
			if (!say(OP_WRITE, blank ? 10 : 10 + (int)SECTOR, r, sizeof(r), &got, 4, 4000, "The radio's memory can't be written"))
				break;
			if (of_be(r) == want) {
				j.todo[i] = 0;
				show(DMFW_WRITE, F.of - left_to_do(), F.of);
			} else if (++j.bad[i] >= 3) {
				fail("A piece of the radio's memory doesn't keep what is written to it.");
			}
		}
		break;
	case P_CHECK:				// all of it once more, as it is there now
		if (sums(r)) {
			const int n = left_to_do();
			if (!n) {
				go_on(P_RESET);
				show(DMFW_RESTART, 0, 0);
			} else if (++j.rounds >= 3) {
				fail("The radio's memory doesn't keep what is written to it.");
			} else {
				go_on(P_WRITE);
				show(DMFW_WRITE, 0, n);
			}
		} else if (j.phase == P_CHECK) {
			show(DMFW_CHECK, j.at, j.sectors);
		}
		break;
	default:				// P_RESET
		if (j.at < (int)(sizeof(off) / sizeof(off[0]))) {
			be(Q, off[j.at].at);
			dl_p32(Q + 4, off[j.at].v);
			if (say(OP_POKE, 8, r, sizeof(r), &got, 0, 500, "The radio can't be started again"))
				j.at++;
			break;
		}
		be(Q, 0x11000000u);		// and off it goes, without another word
		dl_p32(Q + 4, 0);
		(void)dm_port()->write(dm_port()->ctx, j.out, frame(OP_POKE, 8));
		j.resets++;
		j.since_ms = dm_ms();
		j.phase = P_BACK;
		dm_look_in(2500);
		*wait = 100;
		break;
	}
	return true;
}
// It has been started again, and somebody looks for it (find): it hasn't been there this time
void dm_fw_not_back(void)
{
	static uint8_t r[64];
	int got;
	if (j.phase != P_BACK)
		return;
	if (!j.update && dm_ms() - j.since_ms > 6000u && j.resets < 10 && hello(r, &got, 400)) {	// that word was lost: once more
		j.tries = j.noes = 0;
		j.heard_ms = dm_ms();
		j.at = 0;
		j.phase = P_RESET;
		return;
	}
	if (dm_ms() - j.since_ms > BACK_MOST)
		not_back();
	else
		dm_look_in(2000);
}
