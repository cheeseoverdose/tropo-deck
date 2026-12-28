// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A FAT card renames onto nothing that is there already, where this computer's disk takes the old one's place. What is built with
// -Drename=fat_rename and this meets the card's way of it here too
#undef rename
#include <errno.h>
#include <string.h>
#include <unistd.h>
extern int rename(const char *from, const char *to);
int fat_rename(const char *from, const char *to);
int fat_rename(const char *from, const char *to)
{
	if (strcmp(from, to) && !access(to, F_OK)) {
		errno = EEXIST;
		return -1;
	}
	return rename(from, to);
}
