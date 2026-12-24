// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Display P4's microSD card, between the file system (FatFs) and the slot. The file system is told of the card's
// drive once, when the radio starts, and never told to forget it: this says whether a card is there. So a card can be
// put in or taken out at any time, and FatFs itself throws away what it knew of the one before: a file left open on it
// fails, and nothing meant for one card is ever written to another.
//
// What a card needs that the file system doesn't give it:
//   - a read or a write that fails is tried again, while the card still answers as the one that was started;
//   - when it still fails, the card is asked for its first sector. One that doesn't give that either is started again
//     from nothing, at the lower speed, after a longer wait each time. One that does is well: a read that failed was a
//     bad spot on it, and only what was asked for fails;
//   - a write that failed on a card that reads leaves FatFs holding what it couldn't write, for ever, so the card is
//     taken from it and given back. When that happens again the card is worn out, as cards end: it is kept for reading,
//     the file system is told it is protected, and the map on it goes on working;
//   - one where tries keep going wrong at the full speed is started again at the lower one, once, at a moment when
//     nobody is in the middle of a write;
//   - a card that has lost its supply for a moment, or was changed, is never carried on with: it is started and read
//     afresh, by sd_poll's task alone (starting one takes half a second, and room on a stack). One that is lost and
//     found over and over is left a while before it is used again;
//   - a card with a GUID partition table, as a Mac makes one, has its first FAT or exFAT partition handed to FatFs,
//     which only knows the older kind of table here;
//   - one that can't be used says why: NTFS, a Mac's or Linux's format, or none at all;
//   - what is free on a big card is counted without the file system being kept from everything else meanwhile.
// It is tried on a computer against cards made by other programs, with failures and cards pulled out
// (host/test_card.c). hw_p4_sd.c is the board's half: the slot's supply and pins, and the task.
#ifndef SDCARD_H
#define SDCARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// What it asks of the board. The first four are called with the lock held, one at a time
typedef struct {
	// Starts the card in the slot from nothing: its size in 512-byte sectors and its clock. hard: its supply is taken
	// away first, for long enough that it forgets everything; slow: at the lower speed. False: nothing answers. True
	// with no sectors: something in the slot answers, and can't be started
	bool (*start)(void *ctx, bool hard, bool slow, uint32_t *sectors, int *khz);
	bool (*read)(void *ctx, uint32_t sector, uint32_t n, void *to);
	bool (*write)(void *ctx, uint32_t sector, uint32_t n, const void *from);
	// Is it still the card that was started, and has it had its supply all along? One that hasn't doesn't answer to
	// the address it was given
	bool (*alive)(void *ctx);
	uint32_t (*ms)(void);
	void (*lock)(void *ctx);
	void (*unlock)(void *ctx);
	// A second, small lock, never held for longer than a copy: what sd_info hands out is behind it, so that a screen
	// asking how the card is never waits for the card
	void (*guard)(void *ctx, bool on);
	// A number for the task that is running: starting a card is left to the one that calls sd_poll
	uintptr_t (*task)(void);
	// A moment for whoever else wants the card, between two pieces of a long job (may be NULL)
	void (*rest)(void *ctx);
} sd_hw_t;

enum {
	SD_NONE,	// nothing in the slot answers
	SD_OK,		// a card is in use
	SD_FORMAT,	// a card that isn't FAT or exFAT: sd_info_t.seen says what it is
	SD_FAULT,	// a card that answers and can't be read, or kept failing: it is started again in a while
};
enum { SD_SEEN_UNKNOWN, SD_SEEN_FAT, SD_SEEN_BLANK, SD_SEEN_NTFS, SD_SEEN_LINUX, SD_SEEN_MAC };
enum { SD_FS_NONE, SD_FS_FAT12, SD_FS_FAT16, SD_FS_FAT32, SD_FS_EXFAT };	// (FatFs's own numbers)

typedef struct {
	uint8_t state, seen, fs;
	bool gpt;		// the partition comes from a GUID table
	bool free_known;	// (it is counted when sd_want_free asks: on a big FAT32 card that can take a while)
	bool ro;		// it is read, and can't be written any more
	uint64_t card, size, free;	// bytes: the whole card; the file system on it; what is free
	int khz;
	uint32_t gen;		// goes up each time a card is taken into use: what was open on the one before is no more
	uint32_t looks;		// goes up each time the slot has been looked into
	uint32_t put_right;	// reads and writes that went through on a second or third try
	uint32_t failed;	// ... and ones that didn't
	uint32_t restarts;	// times a card was started again because it couldn't be read, or to have it slower
} sd_info_t;

// Before the file system hears of the drive. fs is FatFs's own record of it (a FATFS), drv its name there ("1:")
void sd_begin(const sd_hw_t *hw, void *ctx, void *fs, const char *drv);
// From the card's task, every second or so: watches the card in use, looks into an empty slot every few seconds,
// starts again one that failed, and counts the free space when it is wanted. now: looks at once, the hard way
void sd_poll(bool now);
bool sd_ok(void);		// a card is in use (nothing is waited for: for a screen)
void sd_info(sd_info_t *i);	// (likewise)
void sd_want_free(void);

// FatFs's disk functions for the drive (diskio.h's results)
int sd_disk_status(void);
int sd_disk_init(void);
int sd_disk_read(uint8_t *to, uint32_t sector, unsigned n);
int sd_disk_write(const uint8_t *from, uint32_t sector, unsigned n);
int sd_disk_ioctl(uint8_t cmd, void *arg);

#endif
