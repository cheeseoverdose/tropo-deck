// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "sdcard.h"
#include "ff.h"
#include "diskio.h"
#include <string.h>

#define TRIES 3			// a read or a write, before it is given up
#define SLOW_AT 6		// tries gone wrong inside CALM_MS at the full speed, before the card is started again slower
#define LOSSES 3		// a card lost and found again that often inside CALM_MS isn't being changed: it is failing
#define LOOK_MS 3000u		// how often an empty slot is looked into, and a card in use asked whether it is still there
#define WAIT_MAX_MS 60000u	// the longest wait before a card that keeps failing is started again
#define CALM_MS 60000u		// a card that has gone that long without failing is taken at its word again
#define FREE_MS 2000u		// the free space is counted no more often than that
#define PIECE 128u		// sectors of a card's table read at a time, when what is free is counted here

static struct {
	const sd_hw_t *hw;
	void *ctx;
	FATFS *fs;
	char drv[4];
	// The card as the file system's disk: changed with the lock held
	bool on;			// one is started, and may be read and written
	bool look;			// the task wants one started ...
	uintptr_t looker;		// ... and which task that is
	bool tried, answered, unread;	// one was started since; something answered; and couldn't be read
	bool hard, slow;		// how the next is started
	bool slow_due;			// it is to be started again slower, when nobody is in the middle of a write
	bool wp;			// it can't be written any more: the file system is told it is protected
	uint32_t base, sectors;		// what the file system is given of it: all, or a partition of a GUID table
	uint32_t card_sectors;
	int khz;
	bool gpt;
	uint8_t seen;
	uint8_t bad, lost;		// tries gone wrong lately; times it was lost lately
	uint32_t bad_since, lost_at;
	uint8_t table[512], vol[512];	// a sector of a partition table, and one of a volume, while a card is looked over
	// What the task has found
	uint8_t state, fs_type;
	bool free_known, want_free;
	uint16_t mount;			// FatFs's number for the mounting last looked at
	uint32_t fatbase, bitbase, clusters, csize;	// where its tables are, for counting what is free
	uint32_t vol_sectors, free_sectors;
	uint32_t gen, looks, put_right, failed, restarts;
	uintptr_t me;			// the task that calls sd_poll
	// When (hw->ms)
	uint32_t looked, watched, wait, trouble, counted, count_cost;
	bool looked_any, counted_any;
} S;

// What the screens are shown: a copy behind the small lock, made whenever any of it changes
static sd_info_t shown;
static bool shown_ok;

static bool is_on(void) { return __atomic_load_n(&S.on, __ATOMIC_RELAXED); }
static void set_on(bool v) { __atomic_store_n(&S.on, v, __ATOMIC_RELAXED); }

static void show(void)		// (locked)
{
	sd_info_t i = { .state = S.state, .seen = S.seen, .fs = S.fs_type, .gpt = S.gpt, .free_known = S.free_known,
			.card = (uint64_t)S.card_sectors * 512, .size = (uint64_t)S.vol_sectors * 512,
			.free = (uint64_t)S.free_sectors * 512, .khz = S.khz, .ro = S.wp, .gen = S.gen,
			.looks = S.looks,
			.put_right = S.put_right, .failed = S.failed, .restarts = S.restarts };
	S.hw->guard(S.ctx, true);
	shown = i;
	S.hw->guard(S.ctx, false);
	__atomic_store_n(&shown_ok, S.on && S.state == SD_OK, __ATOMIC_RELAXED);
}

// ---- What is on a card that has just started -------------------------------------------------------------------------
static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

static bool raw(uint64_t sector, uint8_t *b)	// a sector of the whole card
{
	if (sector >= S.card_sectors)
		return false;
	for (int go = 0; go < TRIES; go++)
		if (S.hw->read(S.ctx, (uint32_t)sector, 1, b))
			return true;
	S.unread = true;		// (not the same as nothing being there: start_card)
	return false;
}

static bool same(const uint8_t *b, size_t n)	// nothing written there: all zeros, or as flash is when it is erased
{
	if (b[0] != 0 && b[0] != 0xFF)
		return false;
	for (size_t i = 1; i < n; i++)
		if (b[i] != b[0])
			return false;
	return true;
}

// A volume's first sector: FAT or exFAT as FatFs itself tells them (check_fs in ff.c), so that what is picked here is
// what it will take
enum { K_NONE, K_FAT, K_NTFS };
static int kind(const uint8_t *b)
{
	bool signed_ = b[510] == 0x55 && b[511] == 0xAA;
	if (signed_ && !memcmp(b + 3, "EXFAT   ", 8))
		return K_FAT;
	if (signed_ && !memcmp(b + 3, "NTFS    ", 8))
		return K_NTFS;
	if (b[0] != 0xEB && b[0] != 0xE9 && b[0] != 0xE8)
		return K_NONE;
	if (signed_ && !memcmp(b + 82, "FAT32   ", 8))
		return K_FAT;
	uint32_t ss = b[11] | (uint32_t)b[12] << 8, spc = b[13];
	bool fat = (ss == 512 || ss == 1024 || ss == 2048 || ss == 4096) && spc != 0 && (spc & (spc - 1)) == 0 &&
		   (b[14] | b[15]) != 0 && (b[16] == 1 || b[16] == 2) && (b[17] | b[18]) != 0 &&
		   ((b[19] | (uint32_t)b[20] << 8) >= 128 || le32(b + 32) >= 0x10000) && (b[22] | b[23]) != 0;
	return fat ? K_FAT : K_NONE;
}

// The volume that begins at a sector: SD_SEEN_FAT, or what else it is, for the words on the screen
static uint8_t volume(uint64_t start)
{
	uint8_t *b = S.vol;
	if (!raw(start, b))
		return SD_SEEN_UNKNOWN;
	int k = kind(b);
	if (k == K_FAT)
		return SD_SEEN_FAT;
	if (k == K_NTFS)
		return SD_SEEN_NTFS;
	if (!memcmp(b + 32, "NXSB", 4))
		return SD_SEEN_MAC;		// APFS
	bool blank = same(b, 512);
	if (!raw(start + 2, b))
		return SD_SEEN_UNKNOWN;
	if (b[56] == 0x53 && b[57] == 0xEF)
		return SD_SEEN_LINUX;		// ext2, 3 or 4
	if ((b[0] == 'H' && (b[1] == '+' || b[1] == 'X')) || (b[0] == 'B' && b[1] == 'D'))
		return SD_SEEN_MAC;		// HFS+, or the HFS before it
	return blank && same(b, 512) ? SD_SEEN_BLANK : SD_SEEN_UNKNOWN;
}

// A GUID partition table: FatFs is built here without them (its 64-bit sector numbers, which ESP-IDF's drivers aren't
// written for), so the first partition that is FAT or exFAT is what it is given, as if it were the whole card. A Mac
// puts a small FAT partition of its own first, the EFI one: not that
static void gpt(void)
{
	static const uint8_t efi[16] = { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
					0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B };
	static const uint8_t lnx[16] = { 0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47,
					0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4 };
	static const uint8_t apple[8] = { 0xAA, 0x11, 0x00, 0x30, 0x65, 0x43, 0xEC, 0xAC };	// how all of Apple's end
	uint8_t *t = S.table;
	if (!raw(1, t) || memcmp(t, "EFI PART", 8) != 0)
		return;
	uint64_t at = le64(t + 72);
	uint32_t n = le32(t + 80), size = le32(t + 84);
	if (size < 128 || size > 512 || (size & (size - 1)) != 0 || at < 2)
		return;
	uint32_t per = 512 / size;
	if (n > 128)
		n = 128;
	uint8_t found = SD_SEEN_UNKNOWN;
	for (uint32_t i = 0; i < n; i++) {
		if (i % per == 0 && !raw(at + i / per, t))
			break;
		const uint8_t *e = t + (i % per) * size;
		uint64_t first = le64(e + 32), last = le64(e + 40);
		if (same(e, 16) || !memcmp(e, efi, 16) || first < 2 || last < first || last >= S.card_sectors)
			continue;
		uint8_t v = volume(first);
		if (v == SD_SEEN_FAT) {
			S.base = (uint32_t)first;
			S.sectors = (uint32_t)(last - first + 1);
			S.gpt = true;
			S.seen = v;
			return;
		}
		if (v == SD_SEEN_UNKNOWN || v == SD_SEEN_BLANK)
			v = !memcmp(e + 8, apple, 8) ? SD_SEEN_MAC : !memcmp(e, lnx, 16) ? SD_SEEN_LINUX : v;
		if (found == SD_SEEN_UNKNOWN || found == SD_SEEN_BLANK)
			found = v;
	}
	S.seen = found;
}

static void survey(void)
{
	S.base = 0;
	S.sectors = S.card_sectors;
	S.gpt = false;
	S.seen = SD_SEEN_UNKNOWN;
	uint8_t *t = S.table, parts[64];
	if (!raw(0, t))
		return;
	int k = kind(t);
	if (k != K_NONE) {			// no table: the card is one volume, which FatFs finds by itself
		S.seen = k == K_FAT ? SD_SEEN_FAT : SD_SEEN_NTFS;
		return;
	}
	memcpy(parts, t + 446, sizeof(parts));
	bool table = t[510] == 0x55 && t[511] == 0xAA, any = false;
	for (int i = 0; i < 4; i++) {
		if (parts[16 * i] & 0x7F)
			table = false;		// (what marks the partition a computer starts from: 0x80 or nothing)
		if (parts[16 * i + 4])
			any = true;
	}
	if (!table || !any) {
		S.seen = volume(0);		// one volume of some other kind, or nothing at all
		return;
	}
	for (int i = 0; i < 4; i++) {
		if (parts[16 * i + 4] == 0xEE) {
			gpt();
			return;
		}
	}
	// The older table: FatFs goes through it itself, and takes the first FAT or exFAT volume. This is only for what the
	// screen says when there is none
	uint8_t found = SD_SEEN_UNKNOWN;
	for (int i = 0; i < 4; i++) {
		const uint8_t *e = parts + 16 * i;
		uint32_t start = le32(e + 8);
		if (e[4] == 0 || start == 0 || start >= S.card_sectors)
			continue;
		uint8_t v = volume(start);
		if (v == SD_SEEN_FAT) {
			S.seen = v;
			return;
		}
		if (v == SD_SEEN_UNKNOWN || v == SD_SEEN_BLANK)
			v = e[4] == 0x83 ? SD_SEEN_LINUX : e[4] == 0xAF || e[4] == 0xAB || e[4] == 0xA8 ? SD_SEEN_MAC : v;
		if (found == SD_SEEN_UNKNOWN || found == SD_SEEN_BLANK)
			found = v;
	}
	S.seen = found;
}

// ---- The card under FatFs ------------------------------------------------------------------------------------------
static void start_card(void)	// (locked, in the task that looks)
{
	uint32_t n = 0;
	int khz = 0;
	bool hard = S.hard;
	S.hard = false;
	S.tried = true;
	S.answered = S.hw->start(S.ctx, hard, S.slow, &n, &khz);
	if (!S.answered)
		return;
	S.unread = n == 0;		// (there, and it can't be started: tried again later, like one that can't be read)
	if (S.unread)
		return;
	S.card_sectors = n;
	S.khz = khz;
	// Lost and found for the third time inside a minute, with the slot never seen empty between: that isn't cards
	// being changed, it is one that keeps dropping out. It is left a while before it is used, a longer while each time,
	// like one that can't be read (check)
	if (S.lost >= LOSSES) {
		S.lost = LOSSES - 1;
		S.unread = true;
		return;
	}
	survey();
	// One that answers and can't be read isn't handed to the file system as a card with nothing on it: it would be
	// called unformatted. It is started again later
	if (S.unread)
		return;
	S.watched = S.hw->ms();
	set_on(true);
}

// It answers, and nothing gets through: started again from nothing and slower, after a wait that doubles each time,
// so that a card with no life left in it isn't hammered at
static void failing(void)	// (locked)
{
	set_on(false);
	S.hard = S.slow = true;
	S.slow_due = false;
	S.state = SD_FAULT;
	S.restarts++;
	S.wait = !S.wait ? LOOK_MS : S.wait * 2 > WAIT_MAX_MS ? WAIT_MAX_MS : S.wait * 2;
	S.looked = S.trouble = S.hw->ms();
	S.looked_any = true;
	show();
}

// Taken out, or its supply dipped: whatever is in the slot from here on is another card to the file system. If it is
// the same one it has had a fright, and is started from nothing, at once. (How often it is lost is kept count of:
// start_card)
static void gone(void)		// (locked)
{
	uint32_t t = S.hw->ms();
	if (S.lost && (uint32_t)(t - S.lost_at) >= CALM_MS)
		S.lost = 0;
	if (!S.lost)
		S.lost_at = t;
	if (S.lost < 255)
		S.lost++;
	set_on(false);
	S.hard = true;
	S.state = SD_NONE;
	S.looked_any = false;	// ... at once
	show();
}

// One try at a read or a write that didn't get through. A few of them in a minute at the full speed and the card is
// started again at the lower one, which most that do this are happy with. Not here: it works, after a fashion, and
// somebody may be half way through a write (sd_disk_status)
static void wrong_try(void)	// (locked)
{
	uint32_t t = S.hw->ms();
	if (!S.bad || (uint32_t)(t - S.bad_since) >= CALM_MS) {
		S.bad = 0;
		S.bad_since = t;
	}
	if (S.bad < 255)
		S.bad++;
	if (!S.slow && S.bad >= SLOW_AT)
		__atomic_store_n(&S.slow_due, true, __ATOMIC_RELAXED);
}

static int rw(bool wr, void *buf, uint32_t sector, unsigned n)	// (locked)
{
	if (!S.on)
		return RES_NOTRDY;
	if (n == 0 || sector >= S.sectors || n > S.sectors - sector)
		return RES_PARERR;
	for (int go = 0; go < TRIES; go++) {
		// (a write that failed half way is written whole again: the same sectors with the same bytes)
		if (wr ? S.hw->write(S.ctx, S.base + sector, n, buf) : S.hw->read(S.ctx, S.base + sector, n, buf)) {
			if (go) {
				S.put_right++;
				show();
			}
			return RES_OK;
		}
		wrong_try();
		if (!S.hw->alive(S.ctx)) {
			gone();
			return RES_ERROR;
		}
	}
	S.failed++;
	S.trouble = S.hw->ms();
	// Is it the card, or this place on it? One that still reads its first sector is well enough
	if (!S.hw->read(S.ctx, S.base, 1, S.vol) && !S.hw->read(S.ctx, S.base, 1, S.vol)) {
		if (S.hw->alive(S.ctx))
			failing();
		else
			gone();
	} else if (!wr) {
		// A bad spot: what was asked for fails, and nothing else is disturbed. It is no reason to take every other file
		// away from whoever has it open
		show();
	} else {
		// It reads and can't be written. What FatFs meant to write it keeps, and tries to write before it does anything
		// else, for ever: so the card is taken from it and given back, which makes it start afresh. The first time the
		// card comes back at the lower speed, in case that was it. After that it is worn out, as cards end: it goes on
		// being read for years, and the file system is told it is protected, so that nothing more is written at it
		if (S.slow)
			S.wp = true;
		failing();
	}
	return RES_ERROR;
}

// FatFs asks this before it does anything, with its own lock taken: one task is in the file system at a time. So when
// it is the card's task asking, nobody else is half way through anything, and a card that is to be started again
// slower (wrong_try) is taken away here
int sd_disk_status(void)
{
	if (__atomic_load_n(&S.slow_due, __ATOMIC_RELAXED) && S.hw->task() == S.me) {
		S.hw->lock(S.ctx);
		if (S.on && S.slow_due && !S.slow)
			failing();
		S.slow_due = false;
		S.hw->unlock(S.ctx);
	}
	return !is_on() ? STA_NOINIT : __atomic_load_n(&S.wp, __ATOMIC_RELAXED) ? STA_PROTECT : 0;
}

// FatFs calls this when it finds the drive not started, from whichever task wanted a file. Only the task that looks
// starts a card: the others are told there is none, at once
int sd_disk_init(void)
{
	S.hw->lock(S.ctx);
	if (!S.on && S.look && S.hw->task() == S.looker) {
		S.look = false;
		start_card();
	}
	int st = !S.on ? STA_NOINIT : S.wp ? STA_PROTECT : 0;
	S.hw->unlock(S.ctx);
	return st;
}

int sd_disk_read(uint8_t *to, uint32_t sector, unsigned n)
{
	S.hw->lock(S.ctx);
	int r = rw(false, to, sector, n);
	S.hw->unlock(S.ctx);
	return r;
}

int sd_disk_write(const uint8_t *from, uint32_t sector, unsigned n)
{
	S.hw->lock(S.ctx);
	int r = rw(true, (void *)(uintptr_t)from, sector, n);
	S.hw->unlock(S.ctx);
	return r;
}

int sd_disk_ioctl(uint8_t cmd, void *arg)
{
	int r = RES_OK;
	S.hw->lock(S.ctx);
	if (!S.on)
		r = RES_NOTRDY;
	else if (cmd == GET_SECTOR_COUNT)
		*(LBA_t *)arg = S.sectors;
	else if (cmd == GET_SECTOR_SIZE)
		*(WORD *)arg = 512;
	else if (cmd != CTRL_SYNC && cmd != CTRL_TRIM)
		r = RES_PARERR;
	// (CTRL_SYNC: nothing is held back, a write is on the card when it returns. CTRL_TRIM: a deleted file's sectors
	// aren't erased; a card needn't be told, and some take long over it)
	S.hw->unlock(S.ctx);
	return r;
}

// ---- The task ------------------------------------------------------------------------------------------------------
void sd_begin(const sd_hw_t *hw, void *ctx, void *fs, const char *drv)
{
	memset(&S, 0, sizeof(S));
	S.hw = hw;
	S.ctx = ctx;
	S.fs = fs;
	S.hard = true;			// the first one: whatever it was doing before the radio started, it starts from nothing
	strncpy(S.drv, drv, sizeof(S.drv) - 1);
	memset(&shown, 0, sizeof(shown));
	shown_ok = false;
}

// Asks the file system for the card's first folder. With no card in use that makes FatFs start one (sd_disk_init) and
// read what is on it; what it answers is what the slot holds
static void check(void)
{
	FF_DIR d;
	FRESULT r = f_opendir(&d, S.drv);
	if (r == FR_OK)
		f_closedir(&d);
	S.hw->lock(S.ctx);
	if (r == FR_OK && S.on) {
		if (S.state != SD_OK || S.fs->id != S.mount) {
			S.mount = S.fs->id;
			S.fs_type = S.fs->fs_type;
			S.fatbase = S.fs->fatbase;
			S.bitbase = S.fs_type == FS_EXFAT ? S.fs->bitbase : 0;
			S.clusters = S.fs->n_fatent - 2;
			S.csize = S.fs->csize;
			S.vol_sectors = S.clusters * S.csize;
			S.free_known = S.counted_any = false;
			S.state = SD_OK;
			S.gen++;
		}
	} else if (r == FR_TIMEOUT) {
		;			// something has the file system for itself: asked again next time
	} else if (S.on && r == FR_NO_FILESYSTEM) {
		S.state = SD_FORMAT;
	} else if (S.on || (S.tried && S.answered && S.unread)) {
		failing();		// it started, and what is on it can't be read
	} else if (S.tried && !S.answered) {
		S.state = SD_NONE;	// nothing there: the next card is a new one, with nothing held against it
		S.wait = 0;
		S.slow = S.slow_due = S.wp = false;
		S.bad = S.lost = 0;
	}			// (else: it went, or failed, while it was read: gone and failing have seen to it)
	if (r != FR_TIMEOUT) {
		S.tried = false;
		S.looks++;
	}
	show();
	S.hw->unlock(S.ctx);
}

// What is free, counted here from the card's own table: a FAT32 card's, where each cluster has four bytes that are
// nothing while it is free, or an exFAT card's, where each has a bit. FatFs would do it a sector at a time with the
// file system kept to itself, which on a big FAT32 card is the best part of a minute; the map and everything else
// would wait for the card and then be told it failed. Here it is a piece at a time, with a rest after each for whoever
// else wants the card. (What is written meanwhile may or may not be counted: it is a figure for a screen)
static bool count_raw(uint32_t *out)
{
	bool ex = S.fs_type == FS_EXFAT;
	uint32_t first = ex ? S.bitbase : S.fatbase;
	uint32_t items = ex ? S.clusters : S.clusters + 2;	// bits, or entries: the first two entries aren't clusters
	uint32_t per = ex ? 512u * 8u : 512u / 4u;		// ... in a sector
	uint32_t sectors = items / per + (items % per != 0), free = 0, piece = PIECE;
	uint8_t *b = ff_memalloc(piece * 512u);
	if (!b) {				// (no room for that: a sector at a time)
		b = S.table;
		piece = 1;
	}
	bool ok = true;
	for (uint32_t s = 0; ok && s < sectors; s += piece) {
		uint32_t n = sectors - s < piece ? sectors - s : piece;
		S.hw->lock(S.ctx);
		ok = S.on && S.state == SD_OK && S.fs->id == S.mount && rw(false, b, first + s, n) == RES_OK;
		if (ok) {
			uint32_t at = s * per, end = at + n * per;
			if (end > items)
				end = items;
			if (ex) {
				uint32_t i = 0, bits = end - at;
				for (; i + 8 <= bits; i += 8)
					free += 8u - (uint32_t)__builtin_popcount(b[i >> 3]);
				for (; i < bits; i++)
					free += !(b[i >> 3] >> (i & 7) & 1);
			} else {
				for (uint32_t i = at < 2 ? 2 : at; i < end; i++)
					free += (le32(b + (i - at) * 4) & 0x0FFFFFFFu) == 0;
			}
		}
		S.hw->unlock(S.ctx);
		if (S.hw->rest)
			S.hw->rest(S.ctx);
	}
	if (b != S.table)
		ff_memfree(b);
	*out = free;
	return ok;
}

static void count(void)
{
	uint32_t t0 = S.hw->ms(), n = 0;
	bool ok;
	// FatFs has the number already when a FAT32 card came with it written down (and keeps it right from then on), and
	// the small cards' tables are no size
	if ((S.fs_type == FS_FAT32 || S.fs_type == FS_EXFAT) && S.fs->free_clst > S.fs->n_fatent - 2) {
		ok = count_raw(&n);
	} else {
		DWORD f = 0;
		FATFS *fs = NULL;
		ok = f_getfree(S.drv, &f, &fs) == FR_OK && fs == S.fs;
		n = f;
	}
	uint32_t t = S.hw->ms();
	S.hw->lock(S.ctx);
	if (ok && S.on && S.fs->id == S.mount && S.state == SD_OK) {
		S.free_sectors = n * S.csize;
		S.free_known = true;
	}
	__atomic_store_n(&S.want_free, false, __ATOMIC_RELAXED);
	S.counted = t;
	S.counted_any = true;
	S.count_cost = t - t0;
	show();
	S.hw->unlock(S.ctx);
}

void sd_poll(bool now)
{
	uint32_t t = S.hw->ms();
	S.hw->lock(S.ctx);
	S.me = S.hw->task();
	if (now) {			// (asked for by hand: whatever was held against the card is forgotten)
		S.hard = true;
		S.wait = 0;
		S.lost = 0;
		S.looked_any = false;
		if (S.wp) {		// (FatFs asks each time whether it may write: nothing of its own to undo)
			S.wp = false;
			show();
		}
	}
	// A card in use that isn't being read: is it still there? One taken out and put back between two reads would
	// otherwise be carried on with as if nothing had happened to it
	if (S.on && (uint32_t)(t - S.watched) >= LOOK_MS) {
		S.watched = t;
		if (!S.hw->alive(S.ctx))
			gone();
	}
	if (S.on && S.wait && (uint32_t)(t - S.trouble) >= CALM_MS)
		S.wait = 0;
	bool look = !S.on && (!S.looked_any || (uint32_t)(t - S.looked) >= (S.wait ? S.wait : LOOK_MS));
	if (look) {
		S.look = true;
		S.looker = S.hw->task();
		S.looked = t;
		S.looked_any = true;
	}
	// (a count that took long isn't done again for twenty times as long)
	uint32_t every = S.count_cost > FREE_MS / 20 ? S.count_cost * 20 : FREE_MS;
	bool want = __atomic_load_n(&S.want_free, __ATOMIC_RELAXED) && S.on && S.state == SD_OK &&
		    (!S.counted_any || (uint32_t)(t - S.counted) >= every);
	bool slower = S.on && S.slow_due;
	S.hw->unlock(S.ctx);
	if (slower) {			// (sd_disk_status does it, with the file system this task's alone)
		FF_DIR d;
		if (f_opendir(&d, S.drv) == FR_OK)
			f_closedir(&d);
	}
	if (look)
		check();
	if (want)
		count();
}

bool sd_ok(void) { return __atomic_load_n(&shown_ok, __ATOMIC_RELAXED); }

void sd_want_free(void) { __atomic_store_n(&S.want_free, true, __ATOMIC_RELAXED); }

void sd_info(sd_info_t *i)
{
	if (!S.hw) {			// (the drive was never made: nothing in the slot, as far as anyone can tell)
		memset(i, 0, sizeof(*i));
		return;
	}
	S.hw->guard(S.ctx, true);
	*i = shown;
	S.hw->guard(S.ctx, false);
}
