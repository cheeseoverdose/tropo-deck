// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// What the DM-32's app keeps while the P4 is switched off: the APRS messages seen in the radio's list and sent from here.
// They are in the P4's own flash, card or no card, so they are there whichever card is in. The file is written a second
// after they last changed, by the task that writes the photos (a flash block takes a while to erase, and the screens don't
// wait for that): first beside the old one, which goes once the new one is whole
#include "dmapp.h"
#include "photo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_NAME "dm32msgs"
#define SETTLE_MS 1000u
#define AGAIN_MS 60000u			// it couldn't be written: tried again after this
static bool started, moved;
static volatile bool due, failed;	// for the files' task; and what came of it
static volatile uint32_t again_ms;
static uint32_t wrote_sum;		// what is in the file now
static uint32_t seen, moved_ms;

static bool names(const char *name, char *is, char *was, size_t n)
{
	const char *r = hw_flash_root();
	if (!r)
		return false;
	snprintf(is, n, "%s/%s.new", r, name);
	snprintf(was, n, "%s/%s.bin", r, name);
	return true;
}

static uint32_t sum(const uint8_t *b, int n)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < n; i++)
		h = (h ^ b[i]) * 16777619u;
	return h;
}

bool dm_keep_write(const char *name, const uint8_t *b, int n)
{
	char now[64], old[64];
	if (!names(name, now, old, sizeof(now)))
		return false;
	FILE *f = fopen(now, "wb");
	if (!f)
		return false;
	bool ok = fwrite(b, 1, (size_t)n, f) == (size_t)n;
	ok = fclose(f) == 0 && ok;
	if (!ok) {
		remove(now);
		return false;
	}
	remove(old);			// (the P4 switched off between these two: the new one is whole, and read)
	return rename(now, old) == 0;
}

static bool work(void)
{
	if (!due)
		return false;
	due = false;
	uint8_t *b = malloc(DM_KEEP_MAX);
	const int n = b ? dm32_msgs_keep(b, DM_KEEP_MAX) : 0;
	const uint32_t s = n ? sum(b, n) : 0;
	if (n && s == wrote_sum) {
		failed = false;
	} else if (n && dm_keep_write(FILE_NAME, b, n)) {
		wrote_sum = s;
		failed = false;
	} else {
		failed = true;
		again_ms = hw_ms() + AGAIN_MS;
	}
	free(b);
	return true;
}

static uint8_t *whole(const char *path, int max, int *n)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b = f ? malloc((size_t)max + 1) : NULL;
	*n = b ? (int)fread(b, 1, (size_t)max + 1, f) : 0;
	if (f)
		fclose(f);
	if (*n < 1 || *n > max) {
		free(b);
		b = NULL;
	}
	return b;
}

uint8_t *dm_keep_read(const char *name, bool older, int max, int *n)
{
	char now[64], old[64];
	return names(name, now, old, sizeof(now)) ? whole(older ? old : now, max, n) : NULL;
}

static bool take(const char *path)
{
	int n = 0;
	uint8_t *b = whole(path, DM_KEEP_MAX, &n);
	const bool ok = b && dm32_msgs_kept(b, n);
	free(b);
	return ok;
}

void dm_keep_start(void)
{
	char now[64], old[64];
	if (started)
		return;
	started = true;
	if (names(FILE_NAME, now, old, sizeof(now)) && !take(now))
		take(old);
	seen = dm32_msgs_serial();
	photo_also(work);
}

void dm_keep_poll(void)
{
	if (!started)
		return;
	const uint32_t s = dm32_msgs_serial();
	if (s != seen) {
		seen = s;
		if (!moved)
			moved_ms = hw_ms();	// (counted from the first: a list that keeps moving is written down all the same)
		moved = true;
	}
	if ((moved && hw_ms() - moved_ms > SETTLE_MS) || (failed && (int32_t)(hw_ms() - again_ms) >= 0)) {
		moved = false;
		failed = false;
		due = true;
		photo_poke();
	}
}

bool dm_keep_failed(void) { return failed; }
