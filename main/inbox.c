// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "inbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

uint32_t inbox_crc32(const uint8_t *p, uint32_t n)
{
	uint32_t c = 0xFFFFFFFFu;
	for (uint32_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
	}
	return ~c;
}

void inbox_text(const char *src, const uint8_t *data, uint32_t len, inbox_note_fn note, void *ctx)
{
	char line[INBOX_LINE + 1];
	uint32_t at = 0;
	for (int lines = 0; at < len && lines < INBOX_LINES; lines++) {
		size_t n = 0;
		while (at < len && n < INBOX_LINE) {
			uint8_t c = data[at++];
			if (c >= 0x80 && c < 0xC0)
				continue;	// the rest of a character already shown as '?'
			line[n++] = c == '\n' || c == '\r' || c == '\t' ? ' ' : (c >= 0x20 && c < 0x7F) ? (char)c : '?';
		}
		line[n] = 0;
		if (n)
			note(ctx, src, line);
	}
}

static bool name_char(uint8_t c) { return c > 0x20 && c < 0x7F && !strchr("/\\:*?\"<>|", c); }

// n bytes of a name made safe; a name too long keeps its last ext characters (from its last '.')
static unsigned safe_name(const uint8_t *in, size_t n, char out[INBOX_NAME + 1])
{
	size_t ext = 0;
	if (n > INBOX_NAME) {
		for (size_t i = n; i > 0 && n - i < 12u; i--)
			if (in[i - 1] == '.') {
				ext = n - (i - 1);	// the '.' and what follows it
				break;
			}
	}
	size_t k = 0;
	for (size_t i = 0; i < n && k < INBOX_NAME - ext; i++)
		out[k++] = name_char(in[i]) ? (char)in[i] : '_';
	for (size_t i = n - ext; i < n; i++)
		out[k++] = name_char(in[i]) ? (char)in[i] : '_';
	out[k] = 0;
	while (out[0] == '.' || out[0] == '_')
		memmove(out, out + 1, strlen(out));	// no hidden names, no ".."
	if (!out[0])
		snprintf(out, INBOX_NAME + 1, "file");
	return (unsigned)strlen(out);
}

unsigned inbox_safe_name(const char *name, char out[INBOX_NAME + 1])
{
	// the last part of a path, if a browser or a program gave one
	const char *base = name;
	for (const char *p = name; *p; p++)
		if (*p == '/' || *p == '\\')
			base = p + 1;
	return safe_name((const uint8_t *)base, strlen(base), out);
}

uint32_t inbox_file_begin(const char *name, uint8_t *msg)
{
	char safe[INBOX_NAME + 1];
	unsigned n = inbox_safe_name(name, safe);
	msg[0] = 1;
	msg[1] = (uint8_t)n;
	memcpy(msg + 2, safe, n);
	memset(msg + 2 + n, 0, 4);
	return 6u + n;
}

void inbox_file_end(uint8_t *msg, uint32_t content_len)
{
	uint32_t n = msg[1], crc = inbox_crc32(msg + 6u + n, content_len);
	msg[2 + n] = (uint8_t)crc;
	msg[3 + n] = (uint8_t)(crc >> 8);
	msg[4 + n] = (uint8_t)(crc >> 16);
	msg[5 + n] = (uint8_t)(crc >> 24);
}

bool inbox_path(const char *root, const char *name, char *path, unsigned max)
{
	size_t n = name ? strlen(name) : 0;
	if (root == NULL || n == 0 || n >= sizeof(((inbox_ent_t *)0)->name) || name[0] == '.')
		return false;
	for (size_t i = 0; i < n; i++)		// (a space inside it is a name from somebody's computer)
		if (!name_char((uint8_t)name[i]) && (name[i] != ' ' || i == 0 || i + 1 == n))
			return false;
	int w = snprintf(path, max, "%s/inbox/%s", root, name);
	return w > 0 && (unsigned)w < max;
}

static int ent_cmp(const void *a, const void *b)
{
	return strcmp(((const inbox_ent_t *)a)->name, ((const inbox_ent_t *)b)->name);
}

int inbox_list(const char *root, inbox_ent_t *ents, int max)
{
	char path[200];
	if (root == NULL || max <= 0 || snprintf(path, sizeof(path), "%s/inbox", root) >= (int)sizeof(path))
		return 0;
	DIR *d = opendir(path);
	if (d == NULL)
		return 0;
	int n = 0;
	struct dirent *e;
	while (n < max && (e = readdir(d)) != NULL) {
		char full[280];
		struct stat st;
		if (!inbox_path(root, e->d_name, full, sizeof(full)) || stat(full, &st) != 0 || !S_ISREG(st.st_mode))
			continue;
		memcpy(ents[n].name, e->d_name, strlen(e->d_name) + 1);	// inbox_path took it: it fits
		ents[n].size = (uint32_t)st.st_size;
		n++;
	}
	closedir(d);
	qsort(ents, (size_t)n, sizeof(ents[0]), ent_cmp);
	return n;
}

// A file message taken apart. 0: whole, with its name, content and size; 1: not one this version reads; 2: its
// content isn't what its CRC says (the name is still given)
static int file_parse(const uint8_t *data, uint32_t len, char name[INBOX_NAME + 1], const uint8_t **body, uint32_t *size)
{
	if (len < 6u || data[0] != 1u || data[1] == 0 || data[1] > INBOX_NAME || len < 6u + data[1])
		return 1;
	uint32_t n = data[1];
	uint32_t crc = (uint32_t)data[2 + n] | (uint32_t)data[3 + n] << 8 | (uint32_t)data[4 + n] << 16 |
		       (uint32_t)data[5 + n] << 24;
	*body = data + 6u + n;
	*size = len - 6u - n;
	// The name as sent, less anything of a path or that a FAT card won't take
	safe_name(data + 2, n, name);
	return inbox_crc32(*body, *size) == crc ? 0 : 2;
}

bool inbox_file_parse(const uint8_t *data, uint32_t len, char name[INBOX_NAME + 1], const uint8_t **body, uint32_t *size)
{
	return file_parse(data, len, name, body, size) == 0;
}

bool inbox_keep(const char *root, const char *name, const uint8_t *body, uint32_t size, char *path, unsigned max)
{
	bool kept = false;
	if (root == NULL || max < 24u)
		return false;
	snprintf(path, max, "%s/inbox", root);
	mkdir(path, 0775);
	// one of that name already there keeps its place: this one gets a number before it
	for (int v = 0; v < 100; v++) {
		int w = v == 0 ? snprintf(path, max, "%s/inbox/%s", root, name) : snprintf(path, max, "%s/inbox/%d-%s", root, v, name);
		if (w < 0 || (unsigned)w >= max)
			break;
		FILE *f = fopen(path, "rb");
		if (f != NULL) {
			fclose(f);
			continue;
		}
		f = fopen(path, "wb");
		if (f == NULL)
			break;
		kept = fwrite(body, 1, size, f) == size;
		kept = fclose(f) == 0 && kept;
		if (!kept)
			remove(path);	// a full card: no half file left behind
		break;
	}
	return kept;
}

bool inbox_file(const char *src, const uint8_t *data, uint32_t len, const char *root, const char *where,
		inbox_note_fn note, void *ctx, char *path, unsigned max)
{
	char line[INBOX_LINE + 1], name[INBOX_NAME + 1];
	const uint8_t *body = NULL;
	uint32_t size = 0;
	if (max)
		path[0] = 0;
	int bad = file_parse(data, len, name, &body, &size);
	if (bad == 1) {
		note(ctx, src, "A file came that this version can't read");
		return false;
	}
	if (bad) {
		snprintf(line, sizeof(line), "File %.36s didn't arrive whole", name);
		note(ctx, src, line);
		return false;
	}
	const bool kept = inbox_keep(root, name, body, size, path, max);
	if (kept) {
		snprintf(line, sizeof(line), "File %.28s, %lu B: inbox/ on the %s", name, (unsigned long)size, where);
	} else {
		snprintf(line, sizeof(line), "File %.28s, %lu B: nowhere to keep it", name, (unsigned long)size);
		if (max)
			path[0] = 0;
	}
	note(ctx, src, line);
	return kept;
}
