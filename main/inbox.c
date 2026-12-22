// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "inbox.h"
#include <stdio.h>
#include <string.h>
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

bool inbox_file(const char *src, const uint8_t *data, uint32_t len, const char *root, const char *where,
		inbox_note_fn note, void *ctx, char *path, unsigned max)
{
	char line[INBOX_LINE + 1], name[INBOX_NAME + 1];
	if (max)
		path[0] = 0;
	if (len < 6u || data[0] != 1u || data[1] == 0 || data[1] > INBOX_NAME || len < 6u + data[1]) {
		note(ctx, src, "A file came that this version can't read");
		return false;
	}
	uint32_t n = data[1], size = len - 6u - n;
	const uint8_t *body = data + 6u + n;
	uint32_t crc = (uint32_t)data[2 + n] | (uint32_t)data[3 + n] << 8 | (uint32_t)data[4 + n] << 16 |
		       (uint32_t)data[5 + n] << 24;
	// The name as sent, less anything of a path or that a FAT card won't take
	size_t k = 0;
	for (uint32_t i = 0; i < n; i++) {
		uint8_t c = data[2 + i];
		name[k++] = (c > 0x20 && c < 0x7F && !strchr("/\\:*?\"<>|", c)) ? (char)c : '_';
	}
	name[k] = 0;
	while (name[0] == '.' || name[0] == '_')
		memmove(name, name + 1, strlen(name));	// no hidden names, no ".."
	if (!name[0])
		snprintf(name, sizeof(name), "file");
	if (inbox_crc32(body, size) != crc) {
		snprintf(line, sizeof(line), "File %.36s didn't arrive whole", name);
		note(ctx, src, line);
		return false;
	}
	bool kept = false;
	if (root != NULL && max >= 24u) {
		snprintf(path, max, "%s/inbox", root);
		mkdir(path, 0775);
		// one of that name already there keeps its place: this one gets a number before it
		for (int v = 0; v < 100; v++) {
			int w = v == 0 ? snprintf(path, max, "%s/inbox/%s", root, name) :
					 snprintf(path, max, "%s/inbox/%d-%s", root, v, name);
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
	}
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
