// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// See cardkind.h. The T-Deck's own file system takes FAT32 and exFAT, on the whole card or in the first partition of a table
#include "cardkind.h"
#include <string.h>

enum { NOTHING, FAT, NTFS, OTHER };

static int volume(const uint8_t *b)
{
	const bool ends = b[510] == 0x55 && b[511] == 0xAA;
	if (ends && (!memcmp(b + 3, "EXFAT   ", 8) || !memcmp(b + 82, "FAT32   ", 8) || !memcmp(b + 54, "FAT", 3)))
		return FAT;
	if (ends && !memcmp(b + 3, "NTFS    ", 8))
		return NTFS;
	for (int i = 0; i < 512; i++)
		if (b[i] != b[0] || (b[0] != 0 && b[0] != 0xFF))
			return OTHER;
	return NOTHING;
}

const char *card_kind(bool (*read)(void *ctx, uint32_t sector, uint8_t *b), void *ctx, uint32_t sectors)
{
	uint8_t b[512];
	if (!read(ctx, 0, b))
		return "it can't be read";
	int k = volume(b);
	if (k == OTHER && b[510] == 0x55 && b[511] == 0xAA) {	// a table of partitions: the first that there is
		for (int i = 0; i < 4; i++) {
			const uint8_t *e = b + 446 + 16 * i;
			const uint32_t at = (uint32_t)e[8] | (uint32_t)e[9] << 8 | (uint32_t)e[10] << 16 | (uint32_t)e[11] << 24;
			if (e[4] == 0xEE)
				return "make it FAT32 on a Windows PC";	// (a GUID table, as a Mac makes)
			if (e[4] == 0 || at == 0 || at >= sectors)
				continue;
			if (!read(ctx, at, b))
				return "it can't be read";
			k = volume(b);
			break;
		}
	}
	return k == FAT ? "damaged: check it on a PC" : k == NTFS ? "NTFS: make it FAT32 or exFAT" : k == NOTHING ? "not formatted yet" : "not FAT32 or exFAT";
}
