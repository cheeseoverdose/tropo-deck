// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "squares.h"
#include "../hw.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define BIG(n) heap_caps_aligned_alloc(128, ((n) + 127) & ~(size_t)127, MALLOC_CAP_SPIRAM)
#else
#define BIG(n) aligned_alloc(128, ((n) + 127) & ~(size_t)127)
#endif

#define FILES 4				// of the map's files, how many are open at once
#define PIECE 512			// a square begins on one of these

static char dir[48];
static volatile bool there;
static char info[72];
static EXT_BSS sq_index_t head;
typedef struct { uint32_t key, where; } entry_t;
static entry_t *list;
static sq_codes_t *codes;
static uint8_t *buf;
static struct { int fd, part; uint32_t used; } file[FILES] = { { -1, 0, 0 }, { -1, 0, 0 }, { -1, 0, 0 }, { -1, 0, 0 } };
static uint32_t turn;
uint32_t sqs_bytes, sqs_bad;

static bool all_of(int fd, void *to, size_t n)
{
	uint8_t *p = to;
	while (n) {
		const ssize_t k = read(fd, p, n);
		if (k <= 0)
			return false;
		p += k;
		n -= (size_t)k;
	}
	return true;
}
static uint32_t key_of(int l, int i, int j) { return (uint32_t)l << 24 | (uint32_t)i << 12 | (uint32_t)j; }

static uint8_t first[SQS_FIRST];
bool sqs_look(const char *root)
{
	there = false;
	if (!root)
		return false;
	snprintf(dir, sizeof(dir), "%s/maps/sea3d", root);
	char p[80];
	struct stat s;
	snprintf(p, sizeof(p), "%s/squares.ix", dir);
	if (stat(p, &s) || s.st_size < (off_t)sizeof(head))
		return false;
	snprintf(p, sizeof(p), "%s/scene.bin", dir);
	if (stat(p, &s) || !s.st_size)
		return false;
	snprintf(p, sizeof(p), "%s/info.txt", dir);
	char line[sizeof(info)] = "";
	uint8_t begins[SQS_FIRST] = { 0 };
	FILE *f = fopen(p, "r");
	if (f) {
		if (fgets(line, sizeof(line), f))
			line[strcspn(line, "\r\n")] = 0;
		fclose(f);
	}
	memcpy(info, line, sizeof(info));
	snprintf(p, sizeof(p), "%s/scene.bin", dir);
	f = fopen(p, "rb");
	if (f) {
		if (fread(begins, 1, sizeof(begins), f) != sizeof(begins))
			memset(begins, 0, sizeof(begins));
		fclose(f);
	}
	memcpy(first, begins, sizeof(first));
	there = true;
	return true;
}
bool sqs_there(void) { return there; }
const char *sqs_info(void) { return there ? info : ""; }
const uint8_t *sqs_first(void) { return first; }

void sqs_close(void)
{
	for (int k = 0; k < FILES; k++) {
		if (file[k].fd >= 0)
			close(file[k].fd);
		file[k].fd = -1;
	}
	free(list);
	free(codes);
	free(buf);
	list = NULL;
	codes = NULL;
	buf = NULL;
}
bool sqs_open(void)
{
	sqs_close();
	char p[80];
	snprintf(p, sizeof(p), "%s/squares.ix", dir);
	const int fd = open(p, O_RDONLY);
	if (fd < 0)
		return false;
	bool ok = all_of(fd, &head, sizeof(head)) && !memcmp(head.magic, "TR3S", 4) && head.version == 1 && head.squares > 0 && head.squares < 1u << 20 && head.part > 0;
	if (ok) {
		list = BIG(head.squares * sizeof(*list));
		codes = BIG(sizeof(*codes));
		buf = BIG(SQ_MOST + SQ_SLACK);
		ok = list && codes && buf && all_of(fd, list, head.squares * sizeof(*list)) && sq_codes(codes, head.codes);
	}
	close(fd);
	for (uint32_t k = 1; ok && k < head.squares; k++)
		ok = list[k].key > list[k - 1].key;		// (it is looked through by halves)
	if (!ok)
		sqs_close();
	return ok;
}
void sqs_corner(float *x, float *y) { *x = head.x; *y = head.y; }
int sqs_count(void) { return list ? (int)head.squares : 0; }
void sqs_key(int k, int *l, int *i, int *j)
{
	*l = (int)(list[k].key >> 24);
	*i = (int)(list[k].key >> 12 & 4095);
	*j = (int)(list[k].key & 4095);
}
static const entry_t *entry(int l, int i, int j)
{
	if (!list || l < 0 || i < 0 || j < 0 || i > 4095 || j > 4095)
		return NULL;
	const uint32_t key = key_of(l, i, j);
	uint32_t a = 0, b = head.squares;
	while (a < b) {
		const uint32_t m = (a + b) / 2;
		if (list[m].key < key)
			a = m + 1;
		else
			b = m;
	}
	return a < head.squares && list[a].key == key ? &list[a] : NULL;
}
bool sqs_has(int l, int i, int j) { return entry(l, i, j) != NULL; }

static int part(int k)				// that file open, or -1
{
	int f = 0;
	turn++;
	for (int n = 0; n < FILES; n++) {
		if (file[n].fd >= 0 && file[n].part == k) {
			file[n].used = turn;
			return file[n].fd;
		}
		if (file[f].fd >= 0 && (file[n].fd < 0 || file[n].used < file[f].used))
			f = n;
	}
	if (file[f].fd >= 0)
		close(file[f].fd);
	char p[80];
	snprintf(p, sizeof(p), "%s/squares-%d.bin", dir, k + 1);
	file[f].fd = open(p, O_RDONLY);
	file[f].part = k;
	file[f].used = turn;
	return file[f].fd;
}
static void drop(int fd)			// one the card failed under: it is opened again the next time
{
	for (int n = 0; n < FILES; n++)
		if (file[n].fd == fd) {
			close(fd);
			file[n].fd = -1;
		}
}

int sqs_read(int l, int i, int j, rl_square_t *to, uint8_t *from)
{
	const entry_t *e = entry(l, i, j);
	if (!e)
		return 0;
	const uint32_t at = e->where & 0xFFFFFF;
	const size_t n = (size_t)(e->where >> 24) * PIECE;
	if (!n || n > SQ_MOST)
		return 0;
	for (int tries = 0; tries < 2; tries++) {	// (one that doesn't pass its check is read once more: it may have been the way here)
		const int fd = part((int)(at / head.part));
		if (fd < 0)
			return errno == ENOENT ? 0 : -1;	// (a file of the map that isn't there is no trouble of the card's)
		if (lseek(fd, (off_t)(at % head.part) * PIECE, SEEK_SET) < 0 || !all_of(fd, buf, n)) {
			drop(fd);
			return -1;
		}
		memset(buf + n, 0, SQ_SLACK);
		sqs_bytes += (uint32_t)n;
		if (sq_unpack(codes, buf, n, to, from))
			return 1;
		sqs_bad++;
	}
	return 0;
}

size_t sqs_scene(uint8_t **to)
{
	char p[80];
	struct stat s;
	*to = NULL;
	snprintf(p, sizeof(p), "%s/scene.bin", dir);
	if (stat(p, &s) || s.st_size < 64 || s.st_size > 16 << 20)
		return 0;
	const int fd = open(p, O_RDONLY);
	uint8_t *b = fd < 0 ? NULL : BIG((size_t)s.st_size);
	const bool ok = b && all_of(fd, b, (size_t)s.st_size);
	if (fd >= 0)
		close(fd);
	if (!ok) {
		free(b);
		return 0;
	}
	*to = b;
	return (size_t)s.st_size;
}
