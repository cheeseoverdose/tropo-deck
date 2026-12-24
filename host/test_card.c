// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Display P4's card handling (main/p4/sdcard.c) under the radio's own file system: ESP-IDF's FatFs, the copy of
// it the firmware is built with (tools/fatfs_exfat.cmake) and with the radio's settings (ff_host/sdkconfig.h), on
// pretend cards that are files of 32 GB to 2 TB with nothing in most of them. They are formatted by the programs a
// computer formats a card with (mkfs.exfat, mkfs.fat, sgdisk for the partition tables) and filled by other programs
// than this one (mtools for FAT32; for exFAT the computer's own, where the test may mount one). Then they are read
// here and compared, written here, checked with fsck and read back by those other programs. And what goes wrong with a
// real card is done to them: reads and writes that fail, a bad spot, a card worn out, a card pulled out at every stage
// of a write, another card put in its place, a card nothing here can read; and all of it at random, for a long time.
// What isn't here is the slot itself (main/p4/hw_p4_sd.c): that takes a T-Display P4 and a card.
//
//   test_card DIR [from [steps]]    DIR: where the cards are made (a few hundred MB of real room), emptied afterwards
//                                   from: only the long random run, with its chances started from there (soak)
#define _GNU_SOURCE
#include "ff.h"
#include "diskio.h"
#include "p4/sdcard.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#include "p4_pack.h"

// ---- The slot, and the card in it ----------------------------------------------------------------------------------
// A card is a file. One with a partition table is two: the whole card with its table, and the partition, kept by
// itself so that the programs which check and mount it needn't be told where on the card it starts
static struct {
	int fd, part_fd;		// -1: nothing in the slot
	uint32_t sectors, part_at, part_n;
	bool started;			// it has been started, and has had its supply ever since
	bool dud;			// it answers, and can't be started
	uint32_t now;			// the clock, ms
	uintptr_t who;			// the task that is running
	// what goes wrong
	int fail_reads, fail_writes;	// that many of the next fail, and the card still answers
	int64_t bad;			// a sector that never reads; -1: none
	int dies_in;			// it leaves the slot after that many more reads and writes; -1: never
	bool torn;			// ... and of the write it leaves in, only the first half gets there
	// what was done
	unsigned starts, hards, slows, reads, writes, wrote, rests;
	unsigned held;			// reads and writes done with the file system's lock taken
	unsigned wasted;		// ... and ones tried on a card that had gone
	int locks, guards;
	bool intrude;			// another task asks for a file whenever the card's task lets go of the card
	int intruded;
} C;
static int fat_locks;
static void intruder(void);

static void card_out(void)
{
	if (C.fd >= 0)
		close(C.fd);
	if (C.part_fd >= 0)
		close(C.part_fd);
	C.fd = C.part_fd = -1;
	C.started = false;
}

// part: the partition's own file, or NULL; at: where it starts on the card, in sectors
static void card_in(const char *img, const char *part, uint32_t at)
{
	struct stat st;
	card_out();
	C.fd = open(img, O_RDWR);
	CHECK(C.fd >= 0 && fstat(C.fd, &st) == 0);
	C.sectors = C.fd >= 0 ? (uint32_t)(st.st_size / 512) : 0;
	C.part_at = C.part_n = 0;
	if (part) {
		C.part_fd = open(part, O_RDWR);
		CHECK(C.part_fd >= 0 && fstat(C.part_fd, &st) == 0);
		C.part_at = at;
		C.part_n = (uint32_t)(st.st_size / 512);
	}
}

static bool card_io(bool wr, uint32_t sector, uint32_t n, void *buf)
{
	for (uint32_t i = 0; i < n; i++) {	// (a sector at a time: slow, simple, and right at a partition's edges)
		uint32_t s = sector + i;
		bool in = C.part_fd >= 0 && s >= C.part_at && s - C.part_at < C.part_n;
		int fd = in ? C.part_fd : C.fd;
		off_t at = (off_t)(in ? s - C.part_at : s) * 512;
		uint8_t *b = (uint8_t *)buf + (size_t)i * 512;
		if ((wr ? pwrite(fd, b, 512, at) : pread(fd, b, 512, at)) != 512)
			return false;
	}
	return true;
}

static bool hw_start(void *ctx, bool hard, bool slow, uint32_t *sectors, int *khz)
{
	(void)ctx;
	CHECK(C.locks == 1);		// (always with the lock, and never twice)
	CHECK(C.who == 1);		// only ever in the card's own task: it takes half a second, and room on a stack
	C.starts++;
	C.hards += hard;
	C.slows += slow;
	if (C.fd < 0)
		return false;
	if (C.dud) {
		*sectors = 0;
		return true;
	}
	C.started = true;
	*sectors = C.sectors;
	*khz = slow ? 20000 : 40000;
	return true;
}

static bool hw_rw(bool wr, uint32_t sector, uint32_t n, void *buf)
{
	CHECK(C.locks == 1);
	CHECK(n > 0 && sector < C.sectors && n <= C.sectors - sector);
	if (wr)
		C.writes++;
	else
		C.reads++;
	C.held += fat_locks != 0;
	if (C.fd < 0 || !C.started) {
		C.wasted++;
		return false;
	}
	if (C.dies_in >= 0 && C.dies_in-- == 0) {
		if (wr && C.torn && n > 1)
			card_io(true, sector, n / 2, buf);
		card_out();
		return false;
	}
	if (wr ? C.fail_writes > 0 : C.fail_reads > 0) {
		if (wr)
			C.fail_writes--;
		else
			C.fail_reads--;
		return false;
	}
	if (C.bad >= 0 && C.bad >= sector && C.bad - sector < n)
		return false;
	C.wrote += wr;
	return card_io(wr, sector, n, buf);
}

static bool hw_read(void *ctx, uint32_t sector, uint32_t n, void *to)
{
	(void)ctx;
	return hw_rw(false, sector, n, to);
}

static bool hw_write(void *ctx, uint32_t sector, uint32_t n, const void *from)
{
	(void)ctx;
	return hw_rw(true, sector, n, (void *)(uintptr_t)from);
}

static bool hw_alive(void *ctx)
{
	(void)ctx;
	CHECK(C.locks == 1);
	return C.fd >= 0 && C.started;
}

static uint32_t hw_now(void) { return C.now; }
static void hw_lock(void *ctx)
{
	(void)ctx;
	CHECK(C.locks == 0 && C.guards == 0);
	C.locks++;
}
static void hw_unlock(void *ctx)
{
	(void)ctx;
	CHECK(C.locks == 1);
	C.locks--;
	if (C.intrude && fat_locks == 0)
		intruder();
}
static void hw_guard(void *ctx, bool on)
{
	(void)ctx;
	CHECK(C.guards == (on ? 0 : 1));
	C.guards += on ? 1 : -1;
}
static uintptr_t hw_task(void) { return C.who; }
static void hw_rest(void *ctx)
{
	(void)ctx;
	CHECK(C.locks == 0);		// a rest with the card kept to oneself is no rest for anyone else
	C.rests++;
}

static const sd_hw_t HW = { .start = hw_start, .read = hw_read, .write = hw_write, .alive = hw_alive, .ms = hw_now,
			    .lock = hw_lock, .unlock = hw_unlock, .guard = hw_guard, .task = hw_task, .rest = hw_rest };

// ---- FatFs's own needs (in the radio: ESP-IDF's diskio.c and ffsystem.c) -------------------------------------------
PARTITION VolToPart[FF_VOLUMES] = { { 0, 0 }, { 1, 0 } };
void *ff_memalloc(unsigned n) { return malloc(n); }
void ff_memfree(void *p) { free(p); }
int ff_mutex_create(int vol)
{
	(void)vol;
	return 1;
}
void ff_mutex_delete(int vol) { (void)vol; }
int ff_mutex_take(int vol)
{
	(void)vol;
	CHECK(C.locks == 0);		// the file system's lock is taken before the card's, never under it
	fat_locks++;
	return 1;
}
void ff_mutex_give(int vol)
{
	(void)vol;
	fat_locks--;
}
DWORD get_fattime(void)		// 25 December 2026, noon
{
	return (DWORD)(2026 - 1980) << 25 | (DWORD)12 << 21 | (DWORD)25 << 16 | (DWORD)12 << 11;
}
DSTATUS ff_disk_initialize(BYTE pdrv) { return pdrv == 1 ? (DSTATUS)sd_disk_init() : STA_NOINIT; }
DSTATUS ff_disk_status(BYTE pdrv) { return pdrv == 1 ? (DSTATUS)sd_disk_status() : STA_NOINIT; }
DRESULT ff_disk_read(BYTE pdrv, BYTE *b, LBA_t sector, UINT n)
{
	return pdrv == 1 ? (DRESULT)sd_disk_read(b, sector, n) : RES_NOTRDY;
}
DRESULT ff_disk_write(BYTE pdrv, const BYTE *b, LBA_t sector, UINT n)
{
	return pdrv == 1 ? (DRESULT)sd_disk_write(b, sector, n) : RES_NOTRDY;
}
DRESULT ff_disk_ioctl(BYTE pdrv, BYTE cmd, void *arg)
{
	return pdrv == 1 ? (DRESULT)sd_disk_ioctl(cmd, arg) : RES_NOTRDY;
}

static FATFS fat;
#define DRV "1:"
#define ME 1u		// the task that looks after the card
#define OTHER 2u	// any other
static void wait_ms(uint32_t ms);

// Some other task getting into the file system first, at the one moment the card's task has said it wants a card
// started and hasn't yet gone in to start it
static void intruder(void)
{
	uintptr_t who = C.who;
	C.intrude = false;
	C.who = OTHER;
	FILINFO fi;
	FRESULT r = f_stat(DRV "/a.bin", &fi);
	CHECK(r == FR_NOT_READY || r == FR_OK || r == FR_NO_FILE || r == FR_NO_FILESYSTEM);
	C.intruded++;
	C.who = who;
	C.intrude = true;
}

// The radio just turned on, with what is in the slot now
static void begin(void)
{
	C.fail_reads = C.fail_writes = 0;
	C.dud = false;
	C.bad = -1;
	C.dies_in = -1;
	C.torn = false;
	C.starts = C.hards = C.slows = C.reads = C.writes = C.wrote = C.rests = C.held = C.wasted = 0;
	C.intrude = false;
	C.started = false;
	sd_begin(&HW, NULL, &fat, DRV);
	CHECK(f_mount(&fat, DRV, 0) == FR_OK);
	C.who = ME;
	sd_poll(true);
	C.who = OTHER;			// everything else here is the rest of the radio: some other task
}

static void wait_ms(uint32_t ms)	// that long goes by, the card's task looking in once a second as it does
{
	while (ms) {
		uint32_t step = ms > 1000 ? 1000 : ms;
		C.now += step;
		ms -= step;
		C.who = ME;
		sd_poll(false);
		C.who = OTHER;
	}
}

static void by_hand(void)		// the card's row in Settings, tapped
{
	C.who = ME;
	sd_poll(true);
	C.who = OTHER;
}

static sd_info_t info(void)
{
	sd_info_t i;
	sd_info(&i);
	return i;
}

// ---- A computer's programs -----------------------------------------------------------------------------------------
static char dir[256];			// where the cards are made

static int run(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int run(const char *fmt, ...)
{
	char cmd[2048];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(cmd, sizeof(cmd), fmt, ap);
	va_end(ap);
	int r = system(cmd);
	return r == -1 ? -1 : WEXITSTATUS(r);
}

static bool have(const char *tool) { return run("command -v %s > /dev/null 2>&1", tool) == 0; }

// The computer's own exFAT, to fill a card and to read one back: the kernel's, or exfat-fuse, on a loop device. It
// takes being root (or sudo without a password), so where that can't be had those checks are left out, and said so
static char sudo[16], loopdev[64];
static bool can_mount;

static bool pc_mount(const char *img)
{
	char cmd[1024], line[64] = "";
	snprintf(cmd, sizeof(cmd), "%slosetup -f --show %s", sudo, img);
	FILE *p = popen(cmd, "r");
	if (!p || !fgets(line, sizeof(line), p))
		line[0] = 0;
	if (p)
		pclose(p);
	line[strcspn(line, "\n")] = 0;
	snprintf(loopdev, sizeof(loopdev), "%s", line);
	if (strncmp(loopdev, "/dev/loop", 9) != 0)
		return false;
	if (run("%smount -t exfat -o uid=%u %s %s/mnt 2> /dev/null || %smount.exfat-fuse -o rw,uid=%u %s %s/mnt > /dev/null 2>&1",
		sudo, (unsigned)geteuid(), loopdev, dir, sudo, (unsigned)geteuid(), loopdev, dir) != 0) {
		run("%slosetup -d %s", sudo, loopdev);
		return false;
	}
	return true;
}

static void pc_umount(void)
{
	CHECK(run("sync; %sumount %s/mnt", sudo, dir) == 0);
	CHECK(run("%slosetup -d %s", sudo, loopdev) == 0);
}

static void mount_probe(void)
{
	char img[300];
	snprintf(sudo, sizeof(sudo), "%s", geteuid() == 0 ? "" : "sudo -n ");
	can_mount = (geteuid() == 0 || run("sudo -n true 2> /dev/null") == 0) && have("losetup");
	if (!can_mount)
		return;
	// ... and try it, once, on a small card: mounted (by root), and this user's own file goes in and comes out
	snprintf(img, sizeof(img), "%s/probe.img", dir);
	run("rm -f %s && truncate -s 64M %s && mkfs.exfat -q %s > /dev/null && mkdir -p %s/mnt", img, img, img, dir);
	can_mount = pc_mount(img);
	if (can_mount) {
		bool mine = run("echo hello > %s/mnt/probe.txt 2> /dev/null && grep -qx hello %s/mnt/probe.txt", dir, dir) == 0;
		pc_umount();
		can_mount = mine;
	}
	run("rm -f %s", img);
}

// ---- Files to put on a card ----------------------------------------------------------------------------------------
static uint32_t seed;
static uint32_t rnd(void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}

static void fill(uint8_t *b, size_t n, uint32_t s)	// what a file holds is its seed's own
{
	for (size_t i = 0; i < n; i++) {
		s = s * 1664525u + 1013904223u;
		b[i] = (uint8_t)(s >> 24);
	}
}

static void host_file(const char *path, size_t n, uint32_t s)
{
	uint8_t *b = malloc(n ? n : 1);
	fill(b, n, s);
	FILE *f = fopen(path, "wb");
	CHECK(f && fwrite(b, 1, n, f) == n);
	if (f)
		fclose(f);
	free(b);
}

// What somebody would have on a card: the map packs as the builder writes them, photos, the inbox, voice memos, and
// the odd things a computer leaves beside them: long names, spaces, capitals, a file of nothing, a folder of nothing,
// a folder of hundreds of files, one file bigger than any cluster
static void host_tree(const char *root)
{
	char p[512];
	run("rm -rf %s && mkdir -p %s/photos %s/inbox %s/voice %s/many %s/empty '%s/A Folder With Spaces/Deeper/And Deeper'",
	    root, root, root, root, root, root, root);
	pack_make(root, -36.83, 175.80);
	for (int i = 0; i < 12; i++) {
		snprintf(p, sizeof(p), "%s/photos/20261225-12%02d07.jpg", root, i);
		host_file(p, 150000 + (size_t)(rnd() % 400000), 100u + (uint32_t)i);
	}
	for (int i = 0; i < 300; i++) {
		snprintf(p, sizeof(p), "%s/many/note-%03d.txt", root, i);
		host_file(p, rnd() % 3000, 1000u + (uint32_t)i);
	}
	snprintf(p, sizeof(p), "%s/inbox/Trip plan, Mercury Islands (final).pdf", root);
	host_file(p, 77777, 1);
	snprintf(p, sizeof(p), "%s/inbox/UPPER.TXT", root);
	host_file(p, 513, 2);
	snprintf(p, sizeof(p), "%s/inbox/nothing-in-it.bin", root);
	host_file(p, 0, 3);
	snprintf(p, sizeof(p), "%s/voice/20261224-181500-ZL1ABC.c2", root);
	host_file(p, 48000, 4);
	snprintf(p, sizeof(p), "%s/A Folder With Spaces/Deeper/And Deeper/a-name-as-long-as-a-computer-lets-one-be-which-is-longer-than-"
		 "any-of-the-radio-s-own-and-has-two.dots.in-it.dat", root);
	host_file(p, 4097, 5);
	snprintf(p, sizeof(p), "%s/big-video.mp4", root);
	host_file(p, 9 * 1024 * 1024 + 123, 6);
}

// ---- A card's files against a folder's -----------------------------------------------------------------------------
static bool card_file_same(const char *on_card, const char *on_host)
{
	static uint8_t a[65536], b[65536];
	FIL f;
	FILE *h = fopen(on_host, "rb");
	if (!h || f_open(&f, on_card, FA_READ) != FR_OK) {
		if (h)
			fclose(h);
		return false;
	}
	bool same = true;
	for (;;) {
		UINT got = 0;
		size_t want = 1 + rnd() % sizeof(a);		// (in pieces of every size, as the radio's readers do)
		size_t n = fread(b, 1, want, h);
		if (f_read(&f, a, (UINT)want, &got) != FR_OK || got != n || memcmp(a, b, n) != 0) {
			same = false;
			break;
		}
		if (n < want)
			break;
	}
	fclose(h);
	return f_close(&f) == FR_OK && same;
}

// Every file and folder of the host's is on the card and the same, and the card has nothing more. Returns the files
static int tree_same(const char *on_card, const char *on_host)
{
	int files = 0, there = 0, here = 0;
	char a[600], b[1100];
	DIR *d = opendir(on_host);
	struct dirent *e;
	CHECK(d != NULL);
	while (d && (e = readdir(d)) != NULL) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		struct stat st;
		FILINFO fi;
		snprintf(a, sizeof(a), "%s/%s", on_card, e->d_name);
		snprintf(b, sizeof(b), "%s/%s", on_host, e->d_name);
		if (stat(b, &st) != 0)
			continue;
		here++;
		bool ok = f_stat(a, &fi) == FR_OK;
		if (ok && S_ISDIR(st.st_mode)) {
			ok = (fi.fattrib & AM_DIR) != 0;
			if (ok)
				files += tree_same(a, b);
		} else if (ok) {
			ok = !(fi.fattrib & AM_DIR) && fi.fsize == (FSIZE_t)st.st_size && card_file_same(a, b);
			files++;
		}
		if (!ok) {
			fails++;
			printf("FAIL: %s isn't on the card as it is in %s\n", a, on_host);
		}
		checks++;
	}
	if (d)
		closedir(d);
	FF_DIR fd;
	FILINFO fi;
	CHECK(f_opendir(&fd, on_card) == FR_OK);
	while (f_readdir(&fd, &fi) == FR_OK && fi.fname[0])
		if (strcmp(fi.fname, "System Volume Information") != 0)
			there++;
	f_closedir(&fd);
	if (there != here) {
		fails++;
		printf("FAIL: %s has %d things, %s has %d\n", on_card, there, on_host, here);
	}
	checks++;
	return files;
}

static bool card_write(const char *path, size_t n, uint32_t s, size_t piece)
{
	uint8_t *b = malloc(n ? n : 1);
	FIL f;
	fill(b, n, s);
	bool ok = f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK;
	for (size_t at = 0; ok && at < n;) {
		UINT put = 0, want = (UINT)(n - at < piece ? n - at : piece);
		ok = f_write(&f, b + at, want, &put) == FR_OK && put == want;
		at += put;
	}
	ok = f_close(&f) == FR_OK && ok;
	free(b);
	return ok;
}

// The radio's side of a card's life: a tree written here with the file system the radio has, the same tree made in a
// folder of the computer's for comparing with afterwards. Then some of it changed, the way the radio changes things
static bool folder(const char *path)	// (there already, where the computer filled the card)
{
	FRESULT r = f_mkdir(path);
	return r == FR_OK || r == FR_EXIST;
}

static void card_tree(const char *host_root)
{
	char a[300], b[600];
	run("rm -rf %s && mkdir -p %s/photos %s/inbox %s/voice %s/deep/er/still", host_root, host_root, host_root, host_root,
	    host_root);
	CHECK(folder(DRV "/photos") && folder(DRV "/inbox") && folder(DRV "/voice"));
	CHECK(f_mkdir(DRV "/deep") == FR_OK && f_mkdir(DRV "/deep/er") == FR_OK && f_mkdir(DRV "/deep/er/still") == FR_OK);
	for (int i = 0; i < 40; i++) {
		size_t n = i == 7 ? 0 : i == 8 ? 5 * 1024 * 1024 + 1 : 90000 + rnd() % 300000;
		snprintf(a, sizeof(a), DRV "/photos/20261225-13%02d00.jpg", i);
		snprintf(b, sizeof(b), "%s/photos/20261225-13%02d00.jpg", host_root, i);
		CHECK(card_write(a, n, 5000u + (uint32_t)i, 1 + rnd() % 70000));
		host_file(b, n, 5000u + (uint32_t)i);
	}
	for (int i = 0; i < 150; i++) {
		size_t n = rnd() % 5000;
		snprintf(a, sizeof(a), DRV "/inbox/%d-a message with a longer name than eight and three.txt", i);
		snprintf(b, sizeof(b), "%s/inbox/%d-a message with a longer name than eight and three.txt", host_root, i);
		CHECK(card_write(a, n, 6000u + (uint32_t)i, 512));
		host_file(b, n, 6000u + (uint32_t)i);
	}
	CHECK(card_write(DRV "/deep/er/still/here.bin", 33333, 7, 4096));
	snprintf(b, sizeof(b), "%s/deep/er/still/here.bin", host_root);
	host_file(b, 33333, 7);
	// A photo deleted, one turned (written again under another name, the old one removed, the new one renamed: photo.c),
	// a memo that grows, a message written over
	CHECK(f_unlink(DRV "/photos/20261225-130300.jpg") == FR_OK);
	run("rm %s/photos/20261225-130300.jpg", host_root);
	CHECK(card_write(DRV "/photos/turn.tmp", 222222, 8, 30000));
	CHECK(f_unlink(DRV "/photos/20261225-130400.jpg") == FR_OK);
	CHECK(f_rename(DRV "/photos/turn.tmp", DRV "/photos/20261225-130400.jpg") == FR_OK);
	snprintf(b, sizeof(b), "%s/photos/20261225-130400.jpg", host_root);
	host_file(b, 222222, 8);
	FIL f;
	UINT put = 0;
	uint8_t *m = malloc(200000);
	fill(m, 200000, 9);
	CHECK(f_open(&f, DRV "/voice/memo.c2", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK);
	CHECK(f_write(&f, m, 80000, &put) == FR_OK && put == 80000 && f_close(&f) == FR_OK);
	CHECK(f_open(&f, DRV "/voice/memo.c2", FA_WRITE | FA_OPEN_APPEND) == FR_OK);
	CHECK(f_write(&f, m + 80000, 120000, &put) == FR_OK && put == 120000 && f_close(&f) == FR_OK);
	snprintf(b, sizeof(b), "%s/voice/memo.c2", host_root);
	host_file(b, 200000, 9);
	free(m);
	CHECK(card_write(DRV "/inbox/3-a message with a longer name than eight and three.txt", 12, 10, 12));
	snprintf(b, sizeof(b), "%s/inbox/3-a message with a longer name than eight and three.txt", host_root);
	host_file(b, 12, 10);
}

// ---- The cards -----------------------------------------------------------------------------------------------------
typedef struct {
	const char *name, *size, *how;	// how: the command that formats it (%s: the file)
	int fs;
	bool exfat;
} kind_t;

static bool make(const char *img, const char *size, const char *how)
{
	char cmd[512];
	snprintf(cmd, sizeof(cmd), how, img);
	return run("rm -f %s && truncate -s %s %s && %s > /dev/null 2>&1", img, size, img, cmd) == 0;
}

// The older partition table, with one partition in it: sector 0, as fdisk writes one
static bool old_table(const char *img, uint32_t at, uint32_t n, uint8_t type)
{
	uint8_t s[512] = { 0 };
	uint8_t *e = s + 446;
	e[1] = e[5] = 0xFE;		// (where it is in cylinders, heads and sectors: "too far to say", as on any card)
	e[2] = e[3] = e[6] = e[7] = 0xFF;
	e[4] = type;
	for (int i = 0; i < 4; i++) {
		e[8 + i] = (uint8_t)(at >> (8 * i));
		e[12 + i] = (uint8_t)(n >> (8 * i));
	}
	s[510] = 0x55;
	s[511] = 0xAA;
	int fd = open(img, O_WRONLY);
	bool ok = fd >= 0 && pwrite(fd, s, 512, 0) == 512;
	if (fd >= 0)
		close(fd);
	return ok;
}

// Two cards' files hold the same. They are mostly nothing, which cmp would read all the way through, a minute for
// each 100 GB: only where either of them has something is looked at
static bool same_image(const char *pa, const char *pb)
{
	static uint8_t x[1 << 16], y[1 << 16];
	int fd[2] = { open(pa, O_RDONLY), open(pb, O_RDONLY) };
	struct stat sa, sb;
	bool same = fd[0] >= 0 && fd[1] >= 0 && fstat(fd[0], &sa) == 0 && fstat(fd[1], &sb) == 0 && sa.st_size == sb.st_size;
	for (int pass = 0; same && pass < 2; pass++) {
		off_t at = 0, end = sa.st_size;
		while (same && at < end) {
			off_t d = lseek(fd[pass], at, SEEK_DATA);
			if (d < 0)
				break;			// nothing more in this one
			off_t h = lseek(fd[pass], d, SEEK_HOLE);
			if (h < 0 || h > end)
				h = end;
			for (at = d; same && at < h;) {
				size_t n = (size_t)(h - at < (off_t)sizeof(x) ? h - at : (off_t)sizeof(x));
				same = pread(fd[0], x, n, at) == (ssize_t)n && pread(fd[1], y, n, at) == (ssize_t)n &&
				       memcmp(x, y, n) == 0;
				at += (off_t)n;
			}
		}
	}
	for (int i = 0; i < 2; i++)
		if (fd[i] >= 0)
			close(fd[i]);
	return same;
}

static uint64_t file_size(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 ? (uint64_t)st.st_size : 0;
}

static bool clean(const char *img, bool exfat)	// what a computer's own checker makes of it
{
	return run(exfat ? "fsck.exfat -n %s > %s/fsck.txt 2>&1" : "fsck.fat -n %s > %s/fsck.txt 2>&1", img, dir) == 0;
}

// What the other programs say is free on it, in bytes: mtools for FAT32, the mounted card for exFAT (0: not known)
static uint64_t others_free(const char *img, bool exfat)
{
	char cmd[700], line[200] = "";
	uint64_t n = 0;
	if (exfat) {
		if (!can_mount || !pc_mount(img))
			return 0;
		snprintf(cmd, sizeof(cmd), "df -B1 --output=avail %s/mnt | tail -1", dir);
	} else {
		snprintf(cmd, sizeof(cmd), "mdir -i %s :: | grep 'bytes free' | tr -dc '0-9'", img);
	}
	FILE *p = popen(cmd, "r");
	if (p && fgets(line, sizeof(line), p))
		n = strtoull(line, NULL, 10);
	if (p)
		pclose(p);
	if (exfat)
		pc_umount();
	return n;
}

// One card through its life: formatted and filled by a computer, read here; written here, checked and read by the
// computer; then the same again with what goes wrong
static void life(const kind_t *k, const char *table)
{
	char img[300], part[300], tree[300], mine[300], back[300];
	snprintf(img, sizeof(img), "%s/card.img", dir);
	snprintf(part, sizeof(part), "%s/part.img", dir);
	snprintf(tree, sizeof(tree), "%s/tree", dir);
	snprintf(mine, sizeof(mine), "%s/mine", dir);
	snprintf(back, sizeof(back), "%s/back", dir);
	const char *vol = table ? part : img;	// the file the volume itself is in
	uint32_t at = 0;
	printf("  %s%s%s\n", k->name, table ? ", " : "", table ? table : "");
	fflush(stdout);
	if (!table) {
		CHECK(make(img, k->size, k->how));
	} else {
		// A partition table with the volume a megabyte in, as a computer lays a card out; "mac": a GUID table with the
		// small EFI partition a Mac puts first, which is FAT too and isn't the one wanted
		bool mac = !strcmp(table, "a Mac's GUID table"), gpt = mac || !strcmp(table, "a GUID table");
		at = mac ? 411648 : 2048;
		CHECK(run("rm -f %s && truncate -s %s %s", img, k->size, img) == 0);
		uint64_t all = file_size(img) / 512, n = all - at - (gpt ? 2048 : 0);
		char psize[32];
		snprintf(psize, sizeof(psize), "%llu", (unsigned long long)n * 512);
		CHECK(make(part, psize, k->how));
		if (mac) {
			// (-a 1: where it is told to, and not at the next megabyte)
			CHECK(run("sgdisk -o -a 1 -n 1:40:409639 -t 1:ef00 -n 2:%u:%llu -t 2:0700 %s > /dev/null", at,
				  (unsigned long long)(at + n - 1), img) == 0);
			CHECK(run("sgdisk -i 1 %s | grep -q 'First sector: 40 '", img) == 0);
			// (the EFI partition itself: FAT32, with something in it)
			CHECK(run("mkfs.fat -F 32 --offset 40 -S 512 %s 204800 > /dev/null 2>&1 && "
				  "echo hello > %s/efi.txt && mcopy -i %s@@20480 %s/efi.txt ::EFI.TXT", img, dir, img, dir) == 0);
		} else if (gpt) {
			CHECK(run("sgdisk -o -n 1:%u:%llu -t 1:0700 %s > /dev/null", at, (unsigned long long)(at + n - 1), img) == 0);
		} else {
			CHECK(old_table(img, at, (uint32_t)n, k->exfat ? 0x07 : 0x0C));
		}
		CHECK(run("head -c 1048576 %s > %s/table.bin", img, dir) == 0);
	}
	seed = 12345;
	host_tree(tree);
	// The computer fills it
	bool filled = true;
	if (!k->exfat)
		CHECK(run("mcopy -s -Q -i %s %s/* :: > /dev/null", vol, tree) == 0);
	else if (can_mount && pc_mount(vol)) {
		CHECK(run("cp -r %s/. %s/mnt/", tree, dir) == 0);
		pc_umount();
	} else {
		filled = false;
	}
	CHECK(clean(vol, k->exfat));
	uint64_t free_said = others_free(vol, k->exfat);

	// The radio reads it
	card_in(img, table ? part : NULL, at);
	begin();
	sd_info_t i = info();
	CHECK(i.state == SD_OK && sd_ok() && i.fs == k->fs && i.gen == 1 && i.khz == 40000);
	CHECK(C.hards == 1 && C.starts == 1);
	CHECK(i.gpt == (table && strstr(table, "GUID") != NULL));
	CHECK(i.card == file_size(img) && i.size > file_size(vol) / 100 * 97 && i.size <= file_size(vol));
	CHECK(!i.free_known);
	sd_want_free();
	wait_ms(1000);
	i = info();
	CHECK(i.free_known && i.free <= i.size);
	if (free_said && i.free != free_said)
		printf("    free: %llu here, %llu there\n", (unsigned long long)i.free, (unsigned long long)free_said);
	if (free_said)
		CHECK(i.free == free_said);
	else
		printf("    (nothing else here says what is free on it: not compared)\n");
	if (filled)
		CHECK(tree_same(DRV, tree) > 300);
	else
		printf("    (the computer can't fill an exFAT card here: the radio does both)\n");

	// The radio writes, the computer checks and reads. (Where the computer filled it, on top of that)
	seed = 777;
	card_tree(mine);
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_OK && i.gen == 1 && i.put_right == 0 && i.failed == 0 && C.starts == 1);
	card_out();
	CHECK(clean(vol, k->exfat));
	if (!k->exfat) {
		run("rm -rf %s && mkdir %s", back, back);
		CHECK(run("mcopy -s -n -i %s ::photos ::inbox ::voice ::deep %s/ > /dev/null", vol, back) == 0);
		// (the computer's own photos, inbox and memos are in the same folders: only the radio's are compared)
		CHECK(run("cd %s && find . -type f | while read f; do cmp -s \"$f\" \"%s/$f\" || exit 1; done", mine, back) == 0);
		CHECK(run("cd %s && find . -type f | wc -l | grep -qx 191", mine) == 0);
	} else if (can_mount && pc_mount(vol)) {
		CHECK(run("cd %s && find . -type f | while read f; do cmp -s \"$f\" \"%s/mnt/$f\" || exit 1; done", mine, dir) == 0);
		CHECK(run("cd %s && find . -type d | while read f; do [ -d \"%s/mnt/$f\" ] || exit 1; done", mine, dir) == 0);
		if (filled)
			CHECK(run("cd %s && find . -type f | while read f; do [ -e \"%s/$f\" ] || cmp -s \"$f\" \"%s/mnt/$f\" || exit 1; "
				  "done", tree, mine, dir) == 0);
		pc_umount();
	}
	// ... and the radio again, with everything of both on it
	card_in(img, table ? part : NULL, at);
	begin();
	CHECK(info().state == SD_OK);
	char q[600];
	snprintf(q, sizeof(q), "%s/photos", mine);
	if (!filled)
		CHECK(tree_same(DRV "/photos", q) >= 39);
	snprintf(q, sizeof(q), "%s/deep", mine);
	CHECK(tree_same(DRV "/deep", q) == 1);
	if (table && strstr(table, "Mac")) {	// the Mac's own little partition wasn't touched
		CHECK(run("mcopy -n -i %s@@20480 ::EFI.TXT %s/efi-back.txt && cmp -s %s/efi.txt %s/efi-back.txt", img, dir, dir,
			  dir) == 0);
	}
	if (table) {		// ... nor the table, nor anything else before the partition
		CHECK(run("head -c 1048576 %s | cmp -s - %s/table.bin", img, dir) == 0);
		if (strstr(table, "GUID"))
			CHECK(run("sgdisk -v %s | grep -q 'No problems found'", img) == 0);
	}
	card_out();
}

// ---- What goes wrong -----------------------------------------------------------------------------------------------
static bool read_whole(const char *path, size_t n, uint32_t s)
{
	uint8_t *a = malloc(n + 1), *b = malloc(n + 1);
	FIL f;
	UINT got = 0;
	fill(b, n, s);
	bool ok = f_open(&f, path, FA_READ) == FR_OK;
	ok = ok && f_read(&f, a, (UINT)n + 1, &got) == FR_OK && got == n && memcmp(a, b, n) == 0;
	f_close(&f);
	free(a);
	free(b);
	return ok;
}

// Out of the slot long enough to be seen out, and one in: the radio takes that for a new card, at the full speed
static void put_in(const char *img, uint32_t *gen)
{
	card_out();
	wait_ms(3000);
	CHECK(info().state == SD_NONE && !sd_ok());
	card_in(img, NULL, 0);
	wait_ms(3000);
	sd_info_t i = info();
	CHECK(i.state == SD_OK && sd_ok() && i.gen == *gen + 1 && i.khz == 40000 && !i.ro);
	*gen = i.gen;
}

static void wrongs(const kind_t *k)
{
	char img[300], other[300], before[300];
	snprintf(img, sizeof(img), "%s/card.img", dir);
	snprintf(other, sizeof(other), "%s/other.img", dir);
	snprintf(before, sizeof(before), "%s/other-before.img", dir);
	printf("  what goes wrong, %s\n", k->name);
	fflush(stdout);
	CHECK(make(img, k->size, k->how) && make(other, k->size, k->how));
	uint8_t *buf = malloc(400000);
	FIL f, g;
	UINT got = 0, put = 0;
	sd_info_t i;
	unsigned starts, hards, wrote, restarts;
	uint32_t gen;

	// Something in the slot that answers and can't be started isn't an empty slot: it is said to be failing, and is
	// started again from nothing after three seconds, six, twelve. When it comes right it is used
	card_out();
	begin();
	card_in(img, NULL, 0);
	C.dud = true;
	by_hand();
	i = info();
	CHECK(i.state == SD_FAULT && !sd_ok() && i.gen == 0 && C.reads == 0);
	starts = C.starts;
	hards = C.hards;
	wait_ms(2000);
	CHECK(C.starts == starts);
	wait_ms(1000);
	CHECK(C.starts == starts + 1 && info().state == SD_FAULT);
	wait_ms(5000);
	CHECK(C.starts == starts + 1);
	wait_ms(1000);
	CHECK(C.starts == starts + 2 && info().state == SD_FAULT && C.hards == hards + 2);
	C.dud = false;
	wait_ms(11000);
	CHECK(C.starts == starts + 2 && info().state == SD_FAULT);
	wait_ms(1000);
	i = info();
	CHECK(i.state == SD_OK && sd_ok() && i.gen == 1 && i.khz == 20000 && C.starts == starts + 3);

	// No card when the radio starts. A file asked for by some other task doesn't start one (only the card's own task
	// does), and is told at once that there is none. One put in later is found by itself within a few seconds
	card_out();
	begin();
	i = info();
	CHECK(i.state == SD_NONE && !sd_ok() && i.gen == 0 && i.looks == 1 && C.reads == 0);
	starts = C.starts;
	CHECK(f_open(&f, DRV "/x", FA_READ) == FR_NOT_READY && C.starts == starts);
	wait_ms(10000);
	CHECK(C.starts == starts + 3 && C.hards == 1);		// looked for every three seconds, and gently
	card_in(img, NULL, 0);
	CHECK(f_open(&f, DRV "/x", FA_READ) == FR_NOT_READY && C.starts == starts + 3);
	C.intrude = true;		// ... not even when it gets into the file system first, at the very moment (intruder)
	wait_ms(3000);
	C.intrude = false;
	i = info();
	CHECK(C.intruded >= 3 && C.starts == starts + 4);
	CHECK(i.state == SD_OK && sd_ok() && i.gen == 1 && i.khz == 40000 && !i.ro);
	gen = 1;
	CHECK(card_write(DRV "/a.bin", 300000, 1, 4096) && card_write(DRV "/b.bin", 70000, 2, 4096));
	CHECK(f_mkdir(DRV "/d") == FR_OK && card_write(DRV "/d/c.bin", 5000, 3, 512));

	// A read that fails once, or twice, goes through; the card isn't started again, and nothing is thrown away
	starts = C.starts;
	C.fail_reads = 1;
	CHECK(read_whole(DRV "/a.bin", 300000, 1));
	C.fail_reads = 2;
	CHECK(read_whole(DRV "/b.bin", 70000, 2));
	i = info();
	CHECK(i.state == SD_OK && i.gen == gen && i.put_right == 2 && i.failed == 0 && C.starts == starts);
	// ... and a write likewise
	C.fail_writes = 2;
	CHECK(card_write(DRV "/w.bin", 100000, 4, 100000) && read_whole(DRV "/w.bin", 100000, 4));
	CHECK(info().put_right == 3 && info().gen == gen && C.fail_writes == 0);

	// That is five tries gone wrong in a minute. With the sixth, at the full speed, the card is to be started again at
	// the lower one. Not at once: a file that some task is in the middle of writing is finished and closed first
	CHECK(f_open(&g, DRV "/during.bin", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK);
	fill(buf, 200000, 30);
	CHECK(f_write(&g, buf, 100000, &put) == FR_OK && put == 100000);
	C.fail_reads = 1;
	CHECK(read_whole(DRV "/b.bin", 70000, 2) && C.fail_reads == 0);
	CHECK(info().put_right == 4 && sd_ok() && info().state == SD_OK && C.starts == starts);
	CHECK(f_write(&g, buf + 100000, 100000, &put) == FR_OK && put == 100000 && f_close(&g) == FR_OK);
	CHECK(sd_ok() && C.starts == starts);
	wait_ms(1000);			// the card's own task comes round
	i = info();
	CHECK(i.state == SD_FAULT && !sd_ok() && i.restarts == 1);
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_OK && i.khz == 20000 && i.gen == gen + 1 && C.slows == 1 && !i.ro);
	gen = i.gen;
	CHECK(read_whole(DRV "/during.bin", 200000, 30));
	// More of the same at the lower speed changes nothing: it is as slow as it goes
	for (int n = 0; n < 4; n++) {
		C.fail_reads = 2;
		CHECK(n & 1 ? read_whole(DRV "/a.bin", 300000, 1) : read_whole(DRV "/w.bin", 100000, 4));
	}
	C.fail_reads = 0;
	wait_ms(3000);
	CHECK(info().state == SD_OK && info().gen == gen && info().restarts == 1 && info().failed == 0);

	// Pulled out with nothing being read: noticed within three seconds; what was open on it fails. Put back, it is
	// found within three more and read afresh, at the full speed: it may be another card
	CHECK(f_open(&f, DRV "/a.bin", FA_READ) == FR_OK);
	card_out();
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_NONE && !sd_ok() && i.gen == gen);
	CHECK(f_read(&f, buf, 100, &got) == FR_INVALID_OBJECT);
	CHECK(f_stat(DRV "/b.bin", NULL) == FR_NOT_READY);
	card_in(img, NULL, 0);
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_OK && i.gen == gen + 1 && i.khz == 40000);
	gen = i.gen;
	CHECK(f_read(&f, buf, 100, &got) == FR_INVALID_OBJECT);	// the old file stays dead
	f_close(&f);
	CHECK(read_whole(DRV "/a.bin", 300000, 1));

	// A place on the card that never reads: that file can't be read there, and everything else can. The card stays
	CHECK(f_open(&f, DRV "/a.bin", FA_READ) == FR_OK);
	C.bad = (int64_t)fat.database + (int64_t)(f.obj.sclust - 2) * fat.csize + 3;
	starts = C.starts;
	CHECK(f_read(&f, buf, 300000, &got) == FR_DISK_ERR);
	f_close(&f);
	CHECK(read_whole(DRV "/b.bin", 70000, 2) && read_whole(DRV "/d/c.bin", 5000, 3));
	i = info();
	CHECK(i.state == SD_OK && i.gen == gen && i.failed == 1 && i.restarts == 1 && C.starts == starts);
	// Asked for again and again, as the map asks for a tile it didn't get: once the card is started again slower, in
	// case that was what it wanted. Then it is left alone, however often that place is asked for
	for (int n = 0; n < 7; n++) {
		if (f_open(&f, DRV "/a.bin", FA_READ) == FR_OK) {
			CHECK(f_read(&f, buf, 300000, &got) != FR_OK);
			f_close(&f);
		}
		wait_ms(1000);
	}
	i = info();
	CHECK(i.state == SD_OK && i.gen == gen + 1 && i.restarts == 2 && i.khz == 20000 && i.failed == 5);
	gen = i.gen;
	CHECK(read_whole(DRV "/b.bin", 70000, 2) && read_whole(DRV "/d/c.bin", 5000, 3));
	C.bad = -1;
	CHECK(read_whole(DRV "/a.bin", 300000, 1));

	// A write that doesn't get through, on a card that reads. The file system would hold on to what it couldn't write
	// and try it before anything else, for ever: so the card is taken from it and given back. The first time, at the
	// lower speed, in case that was it
	put_in(img, &gen);
	restarts = info().restarts;
	C.fail_writes = 3;
	CHECK(!card_write(DRV "/x.bin", 50000, 40, 50000));
	i = info();
	CHECK(i.state == SD_FAULT && !i.ro && i.restarts == restarts + 1);
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_OK && i.khz == 20000 && !i.ro && i.gen == gen + 1);
	gen = i.gen;
	CHECK(card_write(DRV "/x.bin", 50000, 40, 50000) && read_whole(DRV "/x.bin", 50000, 40));
	// When that was no help the card is worn out, the way cards end: it reads, and takes nothing more. It is kept for
	// reading, and nothing more is written at it
	C.fail_writes = 1000000;
	CHECK(!card_write(DRV "/y.bin", 50000, 41, 50000));
	i = info();
	CHECK(i.state == SD_FAULT && i.ro);
	wait_ms(6000);
	i = info();
	CHECK(i.state == SD_OK && i.ro && sd_ok() && i.gen == gen + 1);
	gen = i.gen;
	wrote = C.writes;
	CHECK(!card_write(DRV "/y.bin", 50000, 41, 50000));
	CHECK(f_open(&f, DRV "/y.bin", FA_WRITE | FA_CREATE_ALWAYS) == FR_WRITE_PROTECTED);
	CHECK(f_mkdir(DRV "/e") == FR_WRITE_PROTECTED && f_unlink(DRV "/a.bin") == FR_WRITE_PROTECTED);
	CHECK(f_rename(DRV "/a.bin", DRV "/z.bin") == FR_WRITE_PROTECTED);
	CHECK(C.writes == wrote);
	CHECK(read_whole(DRV "/a.bin", 300000, 1) && read_whole(DRV "/b.bin", 70000, 2) && read_whole(DRV "/d/c.bin", 5000, 3) &&
	      read_whole(DRV "/x.bin", 50000, 40));
	starts = C.starts;
	wait_ms(20000);
	CHECK(info().state == SD_OK && info().ro && info().gen == gen && C.starts == starts);
	// Asked by hand to try it again, it does, and finds the same
	by_hand();
	CHECK(!info().ro && info().state == SD_OK);
	CHECK(!card_write(DRV "/y.bin", 50000, 41, 50000));
	CHECK(info().state == SD_FAULT && info().ro);
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_OK && i.ro && i.gen == gen + 1);
	gen = i.gen;
	CHECK(read_whole(DRV "/a.bin", 300000, 1));
	// Another card in its place has none of that held against it
	C.fail_writes = 0;
	put_in(img, &gen);
	CHECK(card_write(DRV "/y.bin", 50000, 41, 50000) && read_whole(DRV "/y.bin", 50000, 41));

	// It answers, and nothing at all gets through: started again from nothing, slower, in three seconds. No better
	// then: the wait is twice as long, and twice that, so that a card with no life in it isn't hammered at
	CHECK(f_open(&f, DRV "/a.bin", FA_READ) == FR_OK);
	C.fail_reads = 1000000;
	hards = C.hards;
	restarts = info().restarts;
	CHECK(f_read(&f, buf, 300000, &got) == FR_DISK_ERR);
	i = info();
	CHECK(i.state == SD_FAULT && !sd_ok() && i.restarts == restarts + 1);
	CHECK(f_read(&f, buf, 100, &got) == FR_INVALID_OBJECT);	// the file open on it is no more
	f_close(&f);
	starts = C.starts;
	wait_ms(2000);
	CHECK(C.starts == starts && info().state == SD_FAULT);	// not yet
	wait_ms(1000);
	CHECK(C.starts == starts + 1 && info().state == SD_FAULT && info().restarts == restarts + 2);
	wait_ms(5000);
	CHECK(C.starts == starts + 1);
	wait_ms(1000);
	CHECK(C.starts == starts + 2 && info().state == SD_FAULT && info().restarts == restarts + 3);
	C.fail_reads = 0;			// it has come round
	wait_ms(11000);
	CHECK(C.starts == starts + 2 && info().state == SD_FAULT);
	wait_ms(1000);
	i = info();
	CHECK(i.state == SD_OK && C.starts == starts + 3 && i.gen == gen + 1 && i.khz == 20000 && C.hards == hards + 3);
	gen = i.gen;
	CHECK(read_whole(DRV "/a.bin", 300000, 1));
	// A minute without trouble, and it is forgiven: the next time it is three seconds again
	wait_ms(61000);
	C.fail_reads = 1000000;
	CHECK(!read_whole(DRV "/a.bin", 300000, 1));
	CHECK(info().state == SD_FAULT);
	C.fail_reads = 0;
	starts = C.starts;
	wait_ms(2000);
	CHECK(C.starts == starts);
	wait_ms(1000);
	i = info();
	CHECK(C.starts == starts + 1 && i.state == SD_OK && i.gen == gen + 1);
	gen = i.gen;
	wait_ms(61000);

	// Pulled out in the middle of a read: that read fails, at once, and so does everything until one is back
	CHECK(f_open(&f, DRV "/a.bin", FA_READ) == FR_OK);
	C.dies_in = 2;
	C.wasted = 0;
	CHECK(f_read(&f, buf, 300000, &got) == FR_DISK_ERR && !sd_ok() && info().state == SD_NONE);
	CHECK(C.wasted == 0);		// (nothing more was tried on it: on a real slot each try is a wait)
	f_close(&f);
	C.dies_in = -1;
	CHECK(f_stat(DRV "/b.bin", NULL) == FR_NOT_READY);
	card_in(img, NULL, 0);
	wait_ms(1000);
	i = info();
	CHECK(i.state == SD_OK && i.gen == gen + 1);
	gen = i.gen;

	// Its supply dips and it stays in the slot: it has forgotten the address it was given, so it is another card as
	// far as anyone can tell, and is started from nothing
	C.started = false;
	hards = C.hards;
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_OK && i.gen == gen + 1 && C.hards == hards + 1);
	gen = i.gen;
	// Lost and found for the third time inside a minute: that isn't cards being changed, it is one that fails. It is
	// left a while before it is used again
	C.started = false;
	restarts = info().restarts;
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_FAULT && i.restarts == restarts + 1 && i.gen == gen);
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_OK && i.gen == gen + 1);
	gen = i.gen;
	CHECK(read_whole(DRV "/a.bin", 300000, 1));
	wait_ms(61000);

	// Swapped for another card between two reads, with a file half written on the first. Nothing of the first card
	// reaches the second: not a byte of the second changes until something is written to it on purpose
	CHECK(f_open(&g, DRV "/half.bin", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK);
	fill(buf, 200000, 11);
	CHECK(f_write(&g, buf, 200000, &put) == FR_OK && put == 200000);	// (not closed: its end and its length aren't on the card)
	card_out();
	CHECK(run("cp --sparse=always %s %s", other, before) == 0);
	card_in(other, NULL, 0);
	wrote = C.wrote;
	CHECK(f_write(&g, buf, 1000, &put) != FR_OK);
	CHECK(f_sync(&g) != FR_OK);
	CHECK(f_close(&g) != FR_OK);
	wait_ms(1000);
	i = info();
	CHECK(i.state == SD_OK && i.gen == gen + 1);
	gen = i.gen;
	CHECK(f_stat(DRV "/a.bin", NULL) == FR_NO_FILE);		// the second card's own folder, with nothing in it
	CHECK(f_write(&g, buf, 1000, &put) == FR_INVALID_OBJECT && f_close(&g) == FR_INVALID_OBJECT);
	CHECK(C.wrote == wrote);
	card_out();
	CHECK(same_image(other, before));
	// ... and then it is written to, and is a good card with that on it
	card_in(other, NULL, 0);
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_OK && i.gen == gen + 1);
	gen = i.gen;
	CHECK(card_write(DRV "/second.bin", 123456, 12, 9999) && read_whole(DRV "/second.bin", 123456, 12));
	card_out();
	CHECK(clean(other, k->exfat));
	// The first card: what was closed before it was pulled is whole. (The file left open is the radio's loss)
	wait_ms(3000);
	card_in(img, NULL, 0);
	wait_ms(3000);
	i = info();
	CHECK(i.state == SD_OK && i.gen == gen + 1);
	gen = i.gen;
	CHECK(read_whole(DRV "/a.bin", 300000, 1) && read_whole(DRV "/b.bin", 70000, 2) && read_whole(DRV "/d/c.bin", 5000, 3) &&
	      read_whole(DRV "/w.bin", 100000, 4) && read_whole(DRV "/during.bin", 200000, 30) &&
	      read_whole(DRV "/x.bin", 50000, 40) && read_whole(DRV "/y.bin", 50000, 41));

	// Pulled out in the middle of a write, at every stage of it, with half of the last piece on the card: the same
	// holds, and the card goes on being written afterwards
	int cuts = 0;
	for (int at = 0;; at += 3) {
		char name[40];
		snprintf(name, sizeof(name), DRV "/cut-%d.bin", at);
		C.dies_in = at;
		C.torn = true;
		bool done = card_write(name, 400000, 13, 50000);
		bool died = C.fd < 0;
		C.dies_in = -1;
		C.torn = false;
		if (!died) {		// all of it was on the card before then: there is no later stage
			CHECK(done && read_whole(name, 400000, 13));
			break;
		}
		CHECK(!done && !sd_ok());
		wait_ms(3000);
		CHECK(info().state == SD_NONE);
		card_in(img, NULL, 0);
		wait_ms(3000);
		CHECK(info().state == SD_OK);
		CHECK(read_whole(DRV "/a.bin", 300000, 1) && read_whole(DRV "/d/c.bin", 5000, 3) &&
		      read_whole(DRV "/y.bin", 50000, 41));
		CHECK(card_write(DRV "/after.bin", 20000, 14 + (uint32_t)at, 20000) &&
		      read_whole(DRV "/after.bin", 20000, 14 + (uint32_t)at));
		cuts++;
	}
	CHECK(cuts >= 4);
	card_out();
	// What those cuts left, a computer's checker tidies away (clusters that belong to no file), and loses nothing by it
	run(k->exfat ? "fsck.exfat -y %s > /dev/null 2>&1" : "fsck.fat -a %s > /dev/null 2>&1", img);
	CHECK(clean(img, k->exfat));
	card_in(img, NULL, 0);
	begin();
	CHECK(info().state == SD_OK);
	CHECK(read_whole(DRV "/a.bin", 300000, 1) && read_whole(DRV "/b.bin", 70000, 2) && read_whole(DRV "/d/c.bin", 5000, 3) &&
	      read_whole(DRV "/w.bin", 100000, 4) && read_whole(DRV "/during.bin", 200000, 30) &&
	      read_whole(DRV "/x.bin", 50000, 40) && read_whole(DRV "/y.bin", 50000, 41));
	card_out();
	free(buf);
}

// Cards nothing here reads: each is said to be what it is, nothing is written to it, and a good card after it is taken
static void strangers(void)
{
	static const struct { const char *name, *how; int seen; } s[] = {
		{ "NTFS", "printf '\\353R\\220NTFS    ' | dd of=%s conv=notrunc status=none && "
			  "printf '\\125\\252' | dd of=%s bs=1 seek=510 conv=notrunc status=none", SD_SEEN_NTFS },
		{ "Linux's ext4", "mkfs.ext4 -q -F %s", SD_SEEN_LINUX },
		{ "never formatted", "true %s", SD_SEEN_BLANK },
		{ "a Mac's HFS+, GUID table", "sgdisk -o -a 1 -n 1:40:409639 -t 1:ef00 -n 2:411648:0 -t 2:af00 %s && "
					      "mkfs.fat -F 32 --offset 40 -S 512 %s 204800", SD_SEEN_MAC },
		{ "a Mac's APFS, GUID table", "sgdisk -o -n 1:2048:0 -t 1:af0a %s", SD_SEEN_MAC },
		{ "Linux, GUID table", "sgdisk -o -n 1:2048:0 -t 1:8300 %s", SD_SEEN_LINUX },
		{ "NTFS in a partition", "printf '\\353R\\220NTFS    ' | dd of=%s bs=512 seek=2048 conv=notrunc status=none && "
					 "printf '\\125\\252' | dd of=%s bs=1 seek=1049086 conv=notrunc status=none", -SD_SEEN_NTFS },
		{ "Linux in a partition", "true %s", -SD_SEEN_LINUX },
		{ "something else", "yes 'not a file system at all' | head -c 1048576 | dd of=%s conv=notrunc status=none",
		  SD_SEEN_UNKNOWN },
	};
	char img[300], good[300], cmd[1200];
	snprintf(img, sizeof(img), "%s/card.img", dir);
	snprintf(good, sizeof(good), "%s/other.img", dir);
	printf("  cards it can't read\n");
	fflush(stdout);
	CHECK(make(good, "64G", "mkfs.exfat -q %s"));
	for (unsigned n = 0; n < sizeof(s) / sizeof(s[0]); n++) {
		int seen = s[n].seen < 0 ? -s[n].seen : s[n].seen;
		snprintf(cmd, sizeof(cmd), s[n].how, img, img, img);
		CHECK(run("rm -f %s && truncate -s 128G %s && { %s; } > /dev/null 2>&1", img, img, cmd) == 0);
		if (s[n].seen < 0)	// (in a partition of the older table, of that system's own type)
			CHECK(old_table(img, 2048, 200000000, seen == SD_SEEN_NTFS ? 0x07 : 0x83));
		CHECK(run("cp --sparse=always %s %s/before.img", img, dir) == 0);
		card_in(img, NULL, 0);
		begin();
		sd_info_t i = info();
		if (i.state != SD_FORMAT || i.seen != seen)
			printf("    %s: state %d, seen %d\n", s[n].name, i.state, i.seen);
		CHECK(i.state == SD_FORMAT && i.seen == seen && !sd_ok() && i.gen == 0);
		FIL f;
		CHECK(f_open(&f, DRV "/x.txt", FA_WRITE | FA_CREATE_ALWAYS) == FR_NO_FILESYSTEM);
		CHECK(f_mkdir(DRV "/photos") == FR_NO_FILESYSTEM);
		wait_ms(10000);
		CHECK(info().state == SD_FORMAT && C.writes == 0 && C.starts == 1);	// left alone: not started over and over
		card_out();
		char before[300];
		snprintf(before, sizeof(before), "%s/before.img", dir);
		CHECK(same_image(img, before));
		wait_ms(3000);
		CHECK(info().state == SD_NONE);
		card_in(good, NULL, 0);
		wait_ms(3000);
		CHECK(info().state == SD_OK && info().fs == SD_FS_EXFAT && info().gen == 1);
		card_out();
	}
}

// The far end of the biggest card there is: a file put in its last clusters, past where a 32-bit count of bytes, and
// a signed one of sectors, give out
static void far_end(void)
{
	char img[300];
	snprintf(img, sizeof(img), "%s/card.img", dir);
	printf("  the far end of a 2 TB card\n");
	fflush(stdout);
	CHECK(make(img, "2047G", "mkfs.exfat -q %s"));
	card_in(img, NULL, 0);
	begin();
	sd_info_t i = info();
	CHECK(i.state == SD_OK && i.fs == SD_FS_EXFAT && i.card == 2047ull << 30 && i.size > 2040ull << 30);
	// One file takes all the room but the last 64 MB (its clusters are only marked as taken: nothing is written in them)
	FIL f;
	sd_want_free();
	wait_ms(1000);
	uint64_t room = info().free;
	CHECK(info().free_known && room > 2040ull << 30);
	CHECK(f_open(&f, DRV "/filler.bin", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK);
	CHECK(f_expand(&f, room - (64u << 20), 1) == FR_OK && f_close(&f) == FR_OK);
	CHECK(card_write(DRV "/last.bin", 3000000, 21, 65536) && read_whole(DRV "/last.bin", 3000000, 21));
	CHECK(f_open(&f, DRV "/last.bin", FA_READ) == FR_OK);
	uint64_t sector = (uint64_t)fat.database + (uint64_t)(f.obj.sclust - 2) * fat.csize;
	CHECK(sector > 0xFF000000ull && sector < 0x100000000ull);	// in the last hundredth of the card
	f_close(&f);
	uint8_t a[512], b[512];
	fill(b, 512, 21);
	CHECK(pread(C.fd, a, 512, (off_t)sector * 512) == 512 && memcmp(a, b, 512) == 0);	// ... and really there
	sd_want_free();
	wait_ms(3000);
	CHECK(info().free_known && info().free < (64u << 20) && info().free > (60u << 20));
	// Full: a write that doesn't fit fails, leaves no half file, and harms nothing
	CHECK(!card_write(DRV "/too-big.bin", 70u << 20, 22, 1u << 20));
	CHECK(f_unlink(DRV "/too-big.bin") == FR_OK || f_stat(DRV "/too-big.bin", NULL) == FR_NO_FILE);
	CHECK(read_whole(DRV "/last.bin", 3000000, 21));
	card_out();
	CHECK(clean(img, true));
	if (can_mount && pc_mount(img)) {
		CHECK(run("[ $(stat -c %%s %s/mnt/last.bin) = 3000000 ] && [ $(stat -c %%s %s/mnt/filler.bin) -gt 2000000000000 ]",
			  dir, dir) == 0);
		pc_umount();
	}
}

// A FAT32 card whose note of how much is free was lost (a camera does that to one). FatFs would count by reading the
// card's table a sector at a time, 16,000 of them here, with the file system kept to itself all the while. It is
// counted here instead: in pieces, with a rest after each, and nobody kept out
static void uncounted(void)
{
	char img[300];
	snprintf(img, sizeof(img), "%s/card.img", dir);
	printf("  a FAT32 card that doesn't know what is free on it\n");
	fflush(stdout);
	CHECK(make(img, "64G", "mkfs.fat -F 32 %s"));
	CHECK(run("head -c 3000000 /dev/urandom > %s/r.bin && mcopy -i %s %s/r.bin ::R.BIN", dir, img, dir) == 0);
	// (the count is four bytes at 488 in the second sector, and in its copy at sector 7: all ones is "not known")
	CHECK(run("for s in 1 7; do printf '\\377\\377\\377\\377' | dd of=%s bs=1 seek=$((s * 512 + 488)) conv=notrunc "
		  "status=none; done", img) == 0);
	uint64_t said = others_free(img, false);
	card_in(img, NULL, 0);
	begin();
	CHECK(info().state == SD_OK && info().fs == SD_FS_FAT32 && !info().free_known);
	unsigned reads = C.reads, rests = C.rests;
	C.held = 0;
	sd_want_free();
	wait_ms(1000);
	CHECK(info().free_known && info().free == said && said > 60ull << 30);
	CHECK(C.reads - reads >= 100 && C.reads - reads < 400 && C.rests - rests >= 100 && C.held == 0);
	// What the radio writes afterwards shows in it the next time it is asked
	CHECK(card_write(DRV "/ten.bin", 10 << 20, 50, 1 << 20));
	sd_want_free();
	wait_ms(3000);
	CHECK(info().free_known && info().free == said - (10 << 20));
	// The card pulled while it is counted: no figure, and no harm. Back in, it is counted
	card_out();
	card_in(img, NULL, 0);
	wait_ms(3000);
	CHECK(info().state == SD_OK && !info().free_known);
	C.dies_in = 40;
	sd_want_free();
	wait_ms(1000);
	CHECK(info().state == SD_NONE && !info().free_known);
	C.dies_in = -1;
	card_in(img, NULL, 0);
	wait_ms(1000);
	sd_want_free();
	wait_ms(3000);
	CHECK(info().state == SD_OK && info().free_known && info().free == said - (10 << 20));
	card_out();
	CHECK(clean(img, false));
	// One that does know (as a computer leaves it): FatFs has the figure, and gives it for nothing
	CHECK(make(img, "64G", "mkfs.fat -F 32 %s"));
	said = others_free(img, false);
	card_in(img, NULL, 0);
	begin();
	reads = C.reads;
	sd_want_free();
	wait_ms(1000);
	CHECK(info().free_known && info().free == said && C.reads - reads < 10);
	card_out();
}

// ---- A write cut short, at every stage of it, everywhere in a folder ------------------------------------------------
// What a file is in its folder is 32-byte entries, several to a file, and a file's entries can lie across two of the
// card's sectors, which are written one after the other. So forty files with long names, and for each in turn: more
// is written to it and it is closed, with the card pulled at every stage of that; then it is made anew, the same way.
// After every cut the file itself is what it was or what it was to be, never anything else and never gone when it was
// only being added to; every other file is whole; and a new file can still be made in the folder. (Without what
// tools/fatfs_exfat.cmake changes in FatFs, an exFAT card fails all three.)
#define CUT_N 40
#define CUT_OLD 5000u
#define CUT_MORE 3000u
static void cut_name(char *b, size_t n, int i)
{
	snprintf(b, n, DRV "/file number %02d with a long name.bin", i);
}

// The length of a file, and what is in it: -1 it can't be read; -2 there is none
static long whole_file(const char *path, uint8_t *to, size_t room)
{
	FIL f;
	UINT got = 0;
	FRESULT r = f_open(&f, path, FA_READ);
	if (r != FR_OK)
		return r == FR_NO_FILE ? -2 : -1;
	r = f_read(&f, to, (UINT)room, &got);
	bool all = r == FR_OK && f_size(&f) == got;
	return f_close(&f) == FR_OK && all ? (long)got : -1;
}

static void cut_after(const char *img, bool died, int but)
{
	char name[64];
	if (died) {			// the card back in, and the radio turned on
		card_in(img, NULL, 0);
		begin();
		CHECK(info().state == SD_OK);
	}
	for (int m = 0; m < CUT_N; m++) {
		cut_name(name, sizeof(name), m);
		if (m != but && !read_whole(name, CUT_OLD, 100u + (uint32_t)m)) {
			fails++;
			printf("FAIL: %s was lost or changed by a cut in another file\n", name);
		}
		checks++;
	}
	CHECK(card_write(DRV "/one more after the cut.bin", 700, 9, 700));
	CHECK(read_whole(DRV "/one more after the cut.bin", 700, 9));
	CHECK(f_unlink(DRV "/one more after the cut.bin") == FR_OK);
}

static void cuts(const kind_t *k)
{
	char img[300], name[64];
	uint8_t *want = malloc(CUT_OLD + CUT_MORE), *have = malloc(CUT_OLD + CUT_MORE + 1);
	int stages = 0, as_was = 0, added = 0, none = 0, empty = 0, made = 0;
	snprintf(img, sizeof(img), "%s/card.img", dir);
	printf("  a write cut short at every stage, %s\n", k->name);
	fflush(stdout);
	CHECK(make(img, k->size, k->how));
	card_in(img, NULL, 0);
	begin();
	CHECK(info().state == SD_OK);
	for (int n = 0; n < CUT_N; n++) {
		cut_name(name, sizeof(name), n);
		CHECK(card_write(name, CUT_OLD, 100u + (uint32_t)n, CUT_OLD));
	}
	for (int n = 0; n < CUT_N; n++) {
		cut_name(name, sizeof(name), n);
		fill(want, CUT_OLD, 100u + (uint32_t)n);
		fill(want + CUT_OLD, CUT_MORE, 500u + (uint32_t)n);
		// More written to it, and closed
		for (int at = 0;; at++, stages++) {
			FIL f;
			UINT put = 0;
			C.dies_in = at;
			C.torn = at & 1;
			bool done = f_open(&f, name, FA_WRITE | FA_OPEN_APPEND) == FR_OK;
			if (done) {
				done = f_write(&f, want + CUT_OLD, CUT_MORE, &put) == FR_OK && put == CUT_MORE;
				done = f_close(&f) == FR_OK && done;
			}
			bool died = C.fd < 0;
			C.dies_in = -1;
			C.torn = false;
			CHECK(died || done);
			cut_after(img, died, n);
			long size = whole_file(name, have, CUT_OLD + CUT_MORE + 1);
			bool ok = (size == (long)CUT_OLD || size == (long)(CUT_OLD + CUT_MORE)) && !memcmp(have, want, (size_t)size) &&
				  (died || size == (long)(CUT_OLD + CUT_MORE));
			if (!ok)
				printf("    %s, more written to it, cut at stage %d: %ld bytes\n", name, at, size);
			CHECK(ok);
			as_was += size == (long)CUT_OLD;
			added += size == (long)(CUT_OLD + CUT_MORE);
			// (as it was, for the next stage)
			CHECK(f_unlink(name) == FR_OK && card_write(name, CUT_OLD, 100u + (uint32_t)n, CUT_OLD));
			if (!died)
				break;
		}
		// Made anew
		for (int at = 0;; at++, stages++) {
			FRESULT r = f_unlink(name);
			CHECK(r == FR_OK || r == FR_NO_FILE);
			C.dies_in = at;
			C.torn = at & 1;
			bool done = card_write(name, CUT_OLD, 100u + (uint32_t)n, 1500);
			bool died = C.fd < 0;
			C.dies_in = -1;
			C.torn = false;
			CHECK(died || done);
			cut_after(img, died, n);
			long size = whole_file(name, have, CUT_OLD + CUT_MORE + 1);
			bool ok = died ? size == -2 || size == 0 || (size == (long)CUT_OLD && !memcmp(have, want, CUT_OLD)) :
					 size == (long)CUT_OLD && !memcmp(have, want, CUT_OLD);
			if (!ok)
				printf("    %s, made anew, cut at stage %d: %ld bytes\n", name, at, size);
			CHECK(ok);
			none += size == -2;
			empty += size == 0;
			made += size == (long)CUT_OLD;
			if (!died)
				break;
		}
	}
	printf("    %d cuts. More written: %d times as it was, %d with all of it. Made anew: %d times not there, %d empty, "
	       "%d whole\n", stages, as_was, added, none, empty, made);
	CHECK(stages > 500 && as_was > 100 && added >= CUT_N && none > 40 && made >= CUT_N);
	card_out();
	// What the cuts left behind, a computer's checker clears away. The forty files are none the worse for it
	run(k->exfat ? "fsck.exfat -y %s > /dev/null 2>&1" : "fsck.fat -a %s > /dev/null 2>&1", img);
	CHECK(clean(img, k->exfat));
	card_in(img, NULL, 0);
	begin();
	CHECK(info().state == SD_OK);
	for (int n = 0; n < CUT_N; n++) {
		cut_name(name, sizeof(name), n);
		CHECK(read_whole(name, CUT_OLD, 100u + (uint32_t)n));
	}
	card_out();
	free(want);
	free(have);
}

// ---- Everything at once, at random ---------------------------------------------------------------------------------
// Two cards, and a long run of what a slot sees: files written, read and deleted, a card pulled (in the middle of a
// write too, with half of it on the card), put back, swapped for the other, its supply dipping, reads and writes
// failing for a moment or for a while. Through all of it two things have to hold. What was written and closed on a
// card is there, whole, whenever that card is next read: by the radio, and at the end by a computer. And once the
// trouble stops, the card in the slot is in use again without anybody doing anything
#define NAMES 40
typedef struct {
	char img[300];
	bool exfat;
	int32_t size[NAMES];		// of each file that may be on it; -1: it isn't there; -2: nobody can say
	uint32_t fill[NAMES];
} deck_t;

// 1: written and closed; 0: the card was never touched; 2: nobody can say what is there now
static int try_write(const char *path, size_t n, uint32_t s, size_t piece)
{
	FIL f;
	FRESULT r = f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS);
	if (r == FR_NOT_READY || r == FR_WRITE_PROTECTED || r == FR_NO_FILESYSTEM)
		return 0;
	if (r != FR_OK)
		return 2;
	uint8_t *b = malloc(n ? n : 1);
	fill(b, n, s);
	bool ok = true;
	for (size_t at = 0; ok && at < n;) {
		UINT put = 0, want = (UINT)(n - at < piece ? n - at : piece);
		ok = f_write(&f, b + at, want, &put) == FR_OK && put == want;
		at += put;
	}
	ok = f_close(&f) == FR_OK && ok;
	free(b);
	return ok ? 1 : 2;
}

static void soak(uint32_t from, int steps)
{
	static deck_t deck[2];
	char name[40], exp[300];
	int in = -1, mounted = -1, settles = 0, longest = 0;
	uint32_t seen = 0;
	printf("  everything at once, from %u\n", (unsigned)from);
	fflush(stdout);
	for (int c = 0; c < 2; c++) {
		snprintf(deck[c].img, sizeof(deck[c].img), "%s/%s.img", dir, c ? "other" : "card");
		deck[c].exfat = c == 0;
		CHECK(make(deck[c].img, "64G", c ? "mkfs.fat -F 32 %s" : "mkfs.exfat -q %s"));
		for (int n = 0; n < NAMES; n++)
			deck[c].size[n] = -1;
	}
	seed = from;
	card_out();
	begin();
#define SEEN() do { if (info().gen != seen) { seen = info().gen; mounted = in; } } while (0)
	for (int step = 0; step <= steps; step++) {
		if (step % 60 == 59 || step == steps) {
			// The trouble stops. Whatever state it was left in, the card is in use inside 70 seconds
			C.fail_reads = C.fail_writes = 0;
			C.dies_in = -1;
			C.torn = false;
			if (in < 0) {
				in = (int)(rnd() & 1);
				card_in(deck[in].img, NULL, 0);
			}
			// (twice: the second time after it is asked by hand to forget that it took the card for worn out, which is also
			// when a card it means to start again slower is started again)
			int waited = 0;
			for (int pass = 0; pass < 2; pass++) {
				for (; waited < 70 && !(sd_ok() && C.started && mounted == in); waited++) {
					wait_ms(1000);
					SEEN();
				}
				if (!pass)
					by_hand();
				SEEN();
			}
			if (waited > longest)
				longest = waited;
			if (!(sd_ok() && C.started && mounted == in))
				printf("    step %d: state %d after %d s, card %d, mounted %d\n", step, info().state, waited, in, mounted);
			CHECK(sd_ok() && C.started && mounted == in);
			CHECK(!info().ro);
			deck_t *d = &deck[in];
			for (int n = 0; n < NAMES; n++) {
				snprintf(name, sizeof(name), DRV "/s%02d.bin", n);
				bool ok = d->size[n] == -2 || (d->size[n] == -1 ? f_stat(name, NULL) == FR_NO_FILE :
							      read_whole(name, (size_t)d->size[n], d->fill[n]));
				if (!ok)
					printf("    step %d: %s on card %d isn't what was written (%d bytes)\n", step, name, in, (int)d->size[n]);
				CHECK(ok);
			}
			settles++;
			continue;
		}
		unsigned what = rnd() % 100;
		int n = (int)(rnd() % NAMES);
		snprintf(name, sizeof(name), DRV "/s%02d.bin", n);
		// (what is done now can only reach a card that is in the slot, started, and the one the radio has in use)
		bool live = in >= 0 && mounted == in && C.started;
		deck_t *d = live ? &deck[in] : NULL;
		if (what < 30) {			// a file written, over an older one as often as not
			uint32_t size = rnd() % 4 ? rnd() % 60000 : rnd() % 600000, with = rnd();
			int r = try_write(name, size, with, 1 + rnd() % 70000);
			CHECK(live || r != 1);
			if (d && r) {
				d->size[n] = r == 1 ? (int32_t)size : -2;
				d->fill[n] = with;
			}
		} else if (what < 45) {			// ... read
			if (d && d->size[n] >= 0 && sd_ok() && !C.fail_reads && C.dies_in < 0) {
				CHECK(read_whole(name, (size_t)d->size[n], d->fill[n]));
			} else {
				FIL f;
				UINT got;
				static uint8_t some[50000];
				if (f_open(&f, name, FA_READ) == FR_OK) {
					(void)f_read(&f, some, sizeof(some), &got);
					f_close(&f);
				}
			}
		} else if (what < 52) {			// ... deleted
			FRESULT r = f_unlink(name);
			CHECK(live || r != FR_OK);
			if (d && r == FR_OK)
				d->size[n] = -1;
			else if (d && r != FR_NO_FILE && r != FR_NOT_READY && r != FR_WRITE_PROTECTED && d->size[n] != -1)
				d->size[n] = -2;
		} else if (what < 58) {			// the card pulled
			card_out();
			in = -1;
		} else if (what < 68) {			// one put in: the same again or the other, with no time between
			in = (int)(rnd() & 1);
			card_in(deck[in].img, NULL, 0);
			C.dies_in = -1;
		} else if (what < 72) {			// its supply dips
			C.started = false;
		} else if (what < 78) {			// reads that fail and then don't
			C.fail_reads = 1 + (int)(rnd() % 2);
		} else if (what < 81) {
			C.fail_writes = 1 + (int)(rnd() % 2);
		} else if (what < 83) {			// nothing reads, for a while
			C.fail_reads = 3 + (int)(rnd() % 40);
		} else if (what < 85) {			// nothing can be written, for a while
			C.fail_writes = 3 + (int)(rnd() % 10);
		} else if (what < 89) {			// it will be pulled in the middle of something
			C.dies_in = (int)(rnd() % 30);
			C.torn = rnd() & 1;
		} else {
			wait_ms(1000u * (1 + rnd() % 5));
		}
		if (C.fd < 0)
			in = -1;
		SEEN();
	}
#undef SEEN
	card_out();
	printf("    %d times the trouble stopped: the card was in use again inside %d s at the worst\n", settles, longest);
	// Both cards at the end: a computer's checker puts right what the cuts left, and loses nothing that was closed;
	// then the radio reads them, and the computer does
	snprintf(exp, sizeof(exp), "%s/tree", dir);
	for (int c = 0; c < 2; c++) {
		deck_t *d = &deck[c];
		int there = 0;
		run(d->exfat ? "fsck.exfat -y %s > /dev/null 2>&1" : "fsck.fat -a %s > /dev/null 2>&1", d->img);
		CHECK(clean(d->img, d->exfat));
		card_in(d->img, NULL, 0);
		begin();
		CHECK(info().state == SD_OK);
		run("rm -rf %s && mkdir -p %s", exp, exp);
		for (int n = 0; n < NAMES; n++) {
			char host[400];
			snprintf(name, sizeof(name), DRV "/s%02d.bin", n);
			snprintf(host, sizeof(host), "%s/s%02d.bin", exp, n);
			if (d->size[n] >= 0) {
				CHECK(read_whole(name, (size_t)d->size[n], d->fill[n]));
				host_file(host, (size_t)d->size[n], d->fill[n]);
				there++;
			} else if (d->size[n] == -1) {
				CHECK(f_stat(name, NULL) == FR_NO_FILE);
			}
		}
		card_out();
		if (!d->exfat) {
			CHECK(run("cd %s && for f in *.bin; do [ -e \"$f\" ] || continue; mcopy -n -i %s \"::$f\" %s/back.bin && "
				  "cmp -s \"$f\" %s/back.bin || exit 1; done", exp, d->img, dir, dir) == 0);
		} else if (can_mount && pc_mount(d->img)) {
			CHECK(run("cd %s && for f in *.bin; do [ -e \"$f\" ] || continue; cmp -s \"$f\" \"%s/mnt/$f\" || exit 1; done", exp,
				  dir) == 0);
			pc_umount();
		}
		printf("    card %d: %d files that were closed, all there\n", c + 1, there);
	}
	run("rm -f %s/back.bin", dir);
}

int main(int argc, char **argv)
{
	static const kind_t kinds[] = {
		{ "64 GB, exFAT", "64G", "mkfs.exfat -q %s", SD_FS_EXFAT, true },
		{ "128 GB, exFAT", "128G", "mkfs.exfat -q %s", SD_FS_EXFAT, true },
		{ "256 GB, exFAT", "256G", "mkfs.exfat -q %s", SD_FS_EXFAT, true },
		{ "512 GB, exFAT", "512G", "mkfs.exfat -q %s", SD_FS_EXFAT, true },
		{ "1 TB, exFAT", "1024G", "mkfs.exfat -q %s", SD_FS_EXFAT, true },
		{ "64 GB, FAT32", "64G", "mkfs.fat -F 32 %s", SD_FS_FAT32, false },
		{ "256 GB, FAT32 with 64 KB clusters", "256G", "mkfs.fat -F 32 -s 128 %s", SD_FS_FAT32, false },
		{ "32 GB, FAT32", "32G", "mkfs.fat -F 32 %s", SD_FS_FAT32, false },
	};
	if (argc < 2) {
		printf("test_card DIR [from [steps]]\n");
		return 2;
	}
	C.fd = C.part_fd = -1;
	if (!have("mkfs.exfat") || !have("fsck.exfat") || !have("mkfs.fat") || !have("fsck.fat") || !have("mcopy") ||
	    !have("sgdisk") || !have("mkfs.ext4")) {
		printf("card: not run (it needs exfatprogs, dosfstools, mtools, gdisk and e2fsprogs)\n");
		return 0;
	}
	// (its whole path: some of what is run here goes into another folder first)
	char *whole = run("mkdir -p '%s'", argv[1]) == 0 ? realpath(argv[1], NULL) : NULL;
	if (!whole || strlen(whole) >= sizeof(dir) || strchr(whole, ' ') || strchr(whole, '\'')) {
		printf("card: %s can't be used for the cards (no spaces in its path, please)\n", argv[1]);
		return 2;
	}
	strcpy(dir, whole);
	free(whole);
	mount_probe();
	printf("card: %s\n", can_mount ? "the computer's own exFAT fills cards and reads them back" :
	       "the computer's own exFAT can't be used here (not root, or none): fsck.exfat alone checks what the radio writes");
	if (argc > 2) {
		soak((uint32_t)strtoul(argv[2], NULL, 10), argc > 3 ? atoi(argv[3]) : 3000);
		goto done;
	}
	for (unsigned n = 0; n < sizeof(kinds) / sizeof(kinds[0]); n++)
		life(&kinds[n], NULL);
	life(&kinds[0], "the older partition table");
	life(&kinds[5], "the older partition table");
	life(&kinds[1], "a GUID table");
	life(&kinds[0], "a Mac's GUID table");
	life(&kinds[5], "a Mac's GUID table");
	wrongs(&kinds[1]);
	wrongs(&kinds[5]);
	strangers();
	far_end();
	uncounted();
	cuts(&kinds[0]);
	cuts(&kinds[5]);
	soak(1, 3000);
	soak(2, 3000);
done:
	CHECK(C.locks == 0 && C.guards == 0 && fat_locks == 0);
	card_out();
	run("rm -rf %s/card.img %s/part.img %s/other.img %s/other-before.img %s/before.img %s/tree %s/mine %s/back %s/mnt "
	    "%s/fsck.txt %s/efi.txt %s/efi-back.txt %s/r.bin %s/table.bin", dir, dir, dir, dir, dir, dir, dir, dir, dir, dir,
	    dir, dir, dir, dir);
	printf("card: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
