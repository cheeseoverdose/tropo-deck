// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Text and files off the link (main/inbox.c): a text's lines for the messages list; a file checked, named safely and
// kept, a second of the same name beside the first, a broken one refused, nowhere to keep one said.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "inbox.h"

static int fails, checks;
static void check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		fails++;
		printf("  FAIL %s\n", what);
	}
}

static char lines[16][INBOX_LINE + 1];
static char from[16][12];
static int nlines;
static void note(void *ctx, const char *src, const char *line)
{
	(void)ctx;
	if (nlines < 16) {
		snprintf(from[nlines], sizeof(from[nlines]), "%s", src);
		snprintf(lines[nlines], sizeof(lines[nlines]), "%s", line);
		nlines++;
	}
}

// A file message as Tropo Pi makes it (tlink.pack_file)
static uint32_t pack(uint8_t *out, const char *name, const uint8_t *body, uint32_t size)
{
	uint32_t n = (uint32_t)strlen(name), crc = inbox_crc32(body, size);
	out[0] = 1;
	out[1] = (uint8_t)n;
	memcpy(out + 2, name, n);
	out[2 + n] = (uint8_t)crc;
	out[3 + n] = (uint8_t)(crc >> 8);
	out[4 + n] = (uint8_t)(crc >> 16);
	out[5 + n] = (uint8_t)(crc >> 24);
	memcpy(out + 6 + n, body, size);
	return 6 + n + size;
}

static int same_file(const char *path, const uint8_t *body, uint32_t size)
{
	static uint8_t got[70000];
	FILE *f = fopen(path, "rb");
	if (f == NULL)
		return 0;
	size_t n = fread(got, 1, sizeof(got), f);
	fclose(f);
	return n == size && memcmp(got, body, size) == 0;
}

int main(void)
{
	static uint8_t body[9000], msg[9100];
	char root[] = "/tmp/tropo-inbox-XXXXXX", path[200], want[260];
	check(mkdtemp(root) != NULL, "a folder to keep files in");
	for (unsigned i = 0; i < sizeof(body); i++)
		body[i] = (uint8_t)(i * 31u + 7u);

	// CRC-32 as everyone's (the check value of "123456789")
	check(inbox_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u, "CRC-32");

	// A text: one line; a long one in lines of 67, in order; what the screen can't draw
	nlines = 0;
	inbox_text("ZL1AAA-7", (const uint8_t *)"Tea is on at the hut", 20, note, NULL);
	check(nlines == 1 && strcmp(lines[0], "Tea is on at the hut") == 0 && strcmp(from[0], "ZL1AAA-7") == 0, "a text");
	nlines = 0;
	char longt[200];
	memset(longt, 'a', 150);
	longt[67] = 'B';
	inbox_text("ZL1AAA", (const uint8_t *)longt, 150, note, NULL);
	check(nlines == 3 && strlen(lines[0]) == 67 && lines[1][0] == 'B' && strlen(lines[2]) == 150 - 134, "a long text in lines");
	nlines = 0;
	inbox_text("ZL1AAA", (const uint8_t *)"caf\xc3\xa9\nat 5\t\x01", 12, note, NULL);
	check(nlines == 1 && strcmp(lines[0], "caf? at 5 ?") == 0, "a letter the screen lacks, a line end, a control byte");
	nlines = 0;
	static uint8_t huge[1000];
	memset(huge, 'x', sizeof(huge));
	inbox_text("ZL1AAA", huge, sizeof(huge), note, NULL);
	check(nlines == INBOX_LINES, "ten lines at most");
	nlines = 0;
	inbox_text("ZL1AAA", (const uint8_t *)"", 0, note, NULL);
	check(nlines == 0, "nothing for an empty text");

	// A file: kept under inbox/, its bytes as sent
	nlines = 0;
	uint32_t n = pack(msg, "ridge.webp", body, 5000);
	check(inbox_file("ZL1AAA-7", msg, n, root, "card", note, NULL, path, sizeof(path)), "a file kept");
	snprintf(want, sizeof(want), "%s/inbox/ridge.webp", root);
	check(strcmp(path, want) == 0 && same_file(path, body, 5000), "... in inbox/, whole");
	check(nlines == 1 && strcmp(lines[0], "File ridge.webp, 5000 B: inbox/ on the card") == 0, "... and said");
	// the same name again: beside the first, which stays
	n = pack(msg, "ridge.webp", body + 100, 300);
	check(inbox_file("ZL1AAA-7", msg, n, root, "card", note, NULL, path, sizeof(path)), "a second of that name kept");
	snprintf(want, sizeof(want), "%s/inbox/1-ridge.webp", root);
	check(strcmp(path, want) == 0 && same_file(path, body + 100, 300), "... under a number");
	snprintf(want, sizeof(want), "%s/inbox/ridge.webp", root);
	check(same_file(want, body, 5000), "... the first untouched");
	// a name with a path in it, a hidden one, one a card won't take: kept under a safe name inside inbox/
	n = pack(msg, "../../etc/pass wd?.txt", body, 10);
	check(inbox_file("ZL1AAA", msg, n, root, "radio", note, NULL, path, sizeof(path)), "a name with a path kept");
	snprintf(want, sizeof(want), "%s/inbox/etc_pass_wd_.txt", root);
	check(strcmp(path, want) == 0 && same_file(path, body, 10), "... inside inbox/ under a safe name");
	check(strstr(lines[nlines - 1], "on the radio") != NULL, "... where it says");
	n = pack(msg, "...", body, 10);
	check(inbox_file("ZL1AAA", msg, n, root, "card", note, NULL, path, sizeof(path)) && strstr(path, "/inbox/file") != NULL,
	      "a name of dots alone becomes file");
	// an empty file is a file
	n = pack(msg, "empty.txt", body, 0);
	check(inbox_file("ZL1AAA", msg, n, root, "card", note, NULL, path, sizeof(path)) && same_file(path, body, 0), "an empty file");

	// Broken: a byte wrong, cut short, another version, no name
	nlines = 0;
	n = pack(msg, "bad.bin", body, 2000);
	msg[n - 1] ^= 0x40;
	check(!inbox_file("ZL1AAA", msg, n, root, "card", note, NULL, path, sizeof(path)) && path[0] == 0, "a wrong byte: not kept");
	snprintf(want, sizeof(want), "%s/inbox/bad.bin", root);
	check(access(want, F_OK) != 0 && strcmp(lines[0], "File bad.bin didn't arrive whole") == 0, "... nothing written, and said");
	nlines = 0;
	msg[0] = 2;
	check(!inbox_file("ZL1AAA", msg, n, root, "card", note, NULL, path, sizeof(path)) &&
	      strcmp(lines[0], "A file came that this version can't read") == 0, "another version");
	msg[0] = 1;
	check(!inbox_file("ZL1AAA", msg, 5, root, "card", note, NULL, path, sizeof(path)), "cut short");
	msg[1] = 0;
	check(!inbox_file("ZL1AAA", msg, n, root, "card", note, NULL, path, sizeof(path)), "no name");
	msg[1] = 200;
	check(!inbox_file("ZL1AAA", msg, n, root, "card", note, NULL, path, sizeof(path)), "a name longer than the link's");

	// Nowhere to keep it: said, not lost silently
	nlines = 0;
	n = pack(msg, "map.gpx", body, 800);
	check(!inbox_file("ZL1AAA", msg, n, NULL, "card", note, NULL, path, sizeof(path)), "no card and no flash");
	check(nlines == 1 && strcmp(lines[0], "File map.gpx, 800 B: nowhere to keep it") == 0, "... said");
	check(!inbox_file("ZL1AAA", msg, n, "/nonexistent-folder-xyz", "card", note, NULL, path, sizeof(path)) && path[0] == 0,
	      "a folder that can't be written");
	// every line fits the messages list
	int fits = 1;
	char longest[INBOX_NAME + 1];
	memset(longest, 'n', INBOX_NAME);
	memcpy(longest + INBOX_NAME - 4, ".bin", 5);	// 60 bytes, the most the link's file message carries
	n = pack(msg, longest, body, 8192);
	(void)inbox_file("ZL1AAA", msg, n, root, "card", note, NULL, path, sizeof(path));
	for (int i = 0; i < nlines; i++)
		fits = fits && strlen(lines[i]) <= INBOX_LINE;
	check(fits && same_file(path, body, 8192), "the longest name: kept, its line within the list's width");

	// Sending: the message this side builds is one the other side keeps
	{
		static uint8_t out[INBOX_HEAD_MAX + 4000];
		char safe[INBOX_NAME + 1];
		uint32_t head = inbox_file_begin("C:\\photos\\Hut at dusk.jpg", out);
		check(head == 6 + 15 && out[0] == 1 && out[1] == 15 && memcmp(out + 2, "Hut_at_dusk.jpg", 15) == 0,
		      "a file to send: its name without the path, safe for a card");
		memcpy(out + head, body, 4000);
		inbox_file_end(out, 4000);
		nlines = 0;
		check(inbox_file("ZL2BBB-7", out, head + 4000, root, "card", note, NULL, path, sizeof(path)) &&
		      same_file(path, body, 4000) && strstr(path, "/inbox/Hut_at_dusk.jpg") != NULL,
		      "... and the other side keeps it whole under that name");
		// taken apart without keeping it (voice memos are kept elsewhere: main/voice.c)
		char pname[INBOX_NAME + 1];
		const uint8_t *pbody = NULL;
		uint32_t psize = 0;
		check(inbox_file_parse(out, head + 4000, pname, &pbody, &psize) && strcmp(pname, "Hut_at_dusk.jpg") == 0 &&
		      pbody == out + head && psize == 4000, "a file message taken apart: its name, its content, its size");
		check(!inbox_file_parse(out, 5, pname, &pbody, &psize) && !inbox_file_parse(out, head - 1, pname, &pbody, &psize),
		      "... not when it is cut short");
		out[0] = 2;
		check(!inbox_file_parse(out, head + 4000, pname, &pbody, &psize), "... nor another version's");
		out[0] = 1;
		out[head + 17] ^= 1;
		check(!inbox_file("ZL2BBB-7", out, head + 4000, root, "card", note, NULL, path, sizeof(path)),
		      "... or sees that it was damaged");
		check(!inbox_file_parse(out, head + 4000, pname, &pbody, &psize), "... and so does taking it apart");
		check(inbox_safe_name("../../etc/passwd", safe) == 6 && strcmp(safe, "passwd") == 0, "a path is left off");
		check(inbox_safe_name("..", safe) == 4 && strcmp(safe, "file") == 0, "a name of dots becomes \"file\"");
		check(inbox_safe_name("", safe) == 4 && strcmp(safe, "file") == 0, "so does no name");
		check(inbox_safe_name("caf\xC3\xA9 menu.txt", safe) == 14 && strcmp(safe, "caf___menu.txt") == 0,
		      "letters a card may not take become _");
		char longn[200];
		memset(longn, 'a', sizeof(longn));
		memcpy(longn + 150, ".jpeg", 6);
		check(inbox_safe_name(longn, safe) == INBOX_NAME && strcmp(safe + INBOX_NAME - 5, ".jpeg") == 0 && safe[0] == 'a',
		      "a long name is cut to the link's length and keeps its ending");
		memset(longn, 'b', 150);
		longn[150] = 0;
		check(inbox_safe_name(longn, safe) == INBOX_NAME, "a long name with no ending is cut");
		head = inbox_file_begin(longn, out);
		check(head == INBOX_HEAD_MAX, "the longest head");
	}

	// What is in inbox/, for the companion app
	{
		inbox_ent_t e[40];
		int k = inbox_list(root, e, 40);
		int ridge = -1, sorted = 1;
		for (int i = 0; i < k; i++) {
			if (strcmp(e[i].name, "ridge.webp") == 0)
				ridge = i;
			if (i && strcmp(e[i - 1].name, e[i].name) >= 0)
				sorted = 0;
		}
		check(k == 7 && sorted, "the files kept, in order");
		check(ridge >= 0 && e[ridge].size == 5000, "... with their sizes");
		check(inbox_list(root, e, 3) == 3, "no more than asked for");
		check(inbox_list("/nonexistent-folder-xyz", e, 40) == 0 && inbox_list(NULL, e, 40) == 0, "none where there is no inbox");
		check(inbox_path(root, "ridge.webp", path, sizeof(path)) && same_file(path, body, 5000), "a file's path by its name");
		check(!inbox_path(root, "../settings", path, sizeof(path)) && !inbox_path(root, "a/b", path, sizeof(path)) &&
		      !inbox_path(root, ".hidden", path, sizeof(path)) && !inbox_path(root, "", path, sizeof(path)) &&
		      !inbox_path(root, "a\\b", path, sizeof(path)) && !inbox_path(NULL, "x", path, sizeof(path)),
		      "nothing outside inbox/ can be named");
		check(!inbox_path(root, "ridge.webp", path, 10), "a path that doesn't fit");
		check(inbox_path(root, "My walk.gpx", path, sizeof(path)) && !inbox_path(root, " x", path, sizeof(path)) && !inbox_path(root, "x ", path, sizeof(path)),
		      "a space inside a name, as a computer's have");
	}

	snprintf(want, sizeof(want), "rm -rf %s", root);
	if (system(want) != 0)
		printf("  (couldn't remove %s)\n", root);
	printf("inbox: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
