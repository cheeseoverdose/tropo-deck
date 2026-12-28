// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Tropo Chat's board (main/chat.c) by itself: text made fit to show, the hundred newest kept in their order, what is said between two
// boards until they are the same, what a wrong packet does (nothing), what is written down and read again, whose clock is right.
// And, with `node`, a device of its own on this computer's network, for test_chat.py: there it talks to Tropo Pi's own.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "chatnet.h"
#include "hw.h"
#include "inbox.h"

static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

static uint32_t ms = 5000, seed = 1;
static bool real;			// (the node's clock is the computer's)
uint32_t hw_ms(void)
{
	struct timespec t;
	if (!real)
		return ms;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
uint32_t hw_rand(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) | (seed * 69069u & 0xFFFF0000u); }
void hw_delay_ms(uint32_t n) { if (real) usleep(n * 1000); else ms += n; }

static uint32_t the_time;
static uint32_t clock_(void) { return the_time; }
static char dir[64];
static bool photo_at(uint64_t id, char *p, size_t n) { return snprintf(p, n, "%s/chat-%016llx.jpg", dir, (unsigned long long)id) > 0; }

// What it sends, the last forty
static struct { uint8_t d[CHAT_PACKET]; size_t n; uint32_t ip; uint16_t port; } sent[40];
static int nsent;
static void keep(const uint8_t *d, size_t n, uint32_t ip, uint16_t port)
{
	CHECK(n <= CHAT_PACKET);
	if (nsent == 40)
		return;
	memcpy(sent[nsent].d, d, n);
	sent[nsent].n = n;
	sent[nsent].ip = ip;
	sent[nsent++].port = port;
}
static int of(int what)			// how many of this kind went
{
	int c = 0;
	for (int i = 0; i < nsent; i++)
		c += sent[i].d[4] == what;
	return c;
}
static void run(uint32_t for_ms)
{
	for (uint32_t t0 = ms; ms - t0 < for_ms; ms += 10)
		(void)chat_step();
}
static void fresh_start(int kind)
{
	const chat_cfg_t c = { .dir = dir, .kind = (uint8_t)kind, .time = clock_, .send = keep, .photo = photo_at };
	chat_start(&c);
	chat_net(true);
	nsent = 0;
}

static uint8_t *put(uint8_t *o, uint64_t v, int n) { while (n--) { *o++ = (uint8_t)v; v >>= 8; } return o; }
static size_t post(uint8_t *b, uint64_t id, uint8_t flags, uint32_t t, const char *who, const char *text, uint32_t bytes, uint32_t crc)
{
	uint8_t *o = b;
	memcpy(o, "TCh1\4\1abcdef", 12);
	o = put(put(put(put(o + 12, id, 8), flags, 1), CHAT_PI, 1), t, 4);
	o = put(o, strlen(who), 1);
	memcpy(o, who, strlen(who));
	o = put(put(o + strlen(who), 0, 1), strlen(text), 2);
	memcpy(o, text, strlen(text));
	o = put(put(put(put(o + strlen(text), bytes, 4), bytes ? 640 : 0, 2), bytes ? 480 : 0, 2), crc, 4);
	return (size_t)(o - b);
}
static const uint32_t PI_ = 0x0101A8C0, TAB = 0x0201A8C0;

static void test_text(void)
{
	static const struct { const char *in, *out; size_t most; bool lines; } t[] = {
		{ "Hello", "Hello", 24, false }, { "  Hello \n ", "Hello", 24, false }, { "a\r\nb\rc\nd", "a b c d", 24, false }, { "a\r\nb\rc\nd", "a\nb\nc\nd", 24, true },
		{ "a\tb\x01\x7F\xC2\x85""c", "a bc", 24, false }, { "K\xC4\x81k\xC4\x81", "K\xC4\x81k\xC4\x81", 24, false }, { "K\xC4\x81k\xC4\x81", "K\xC4\x81k", 5, false },
		{ "abc def", "abc", 4, false }, { "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", "", 6, false }, { "ok \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", "ok", 9, false },
		{ "ok \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", "ok \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", 11, false }, { "bad\xFF\xC3", "bad??", 24, false },
		{ "\xED\xA0\x80x", "x", 24, false }, { "e\xCC\x81", "", 2, false }, { "\n\n", "", 24, true }, { "", "", 24, true }, { "\xEE\x80\x80y", "y", 24, true },
	};
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		char b[64];
		chat_clean(b, t[i].in, t[i].most, t[i].lines);
		CHECK(!strcmp(b, t[i].out));
		if (strcmp(b, t[i].out))
			printf("    %d: \"%s\", not \"%s\"\n", (int)i, b, t[i].out);
	}
}

static void test_board(void)
{
	uint8_t b[CHAT_PACKET];
	chat_post_t p;
	the_time = 1798800000u;
	fresh_start(CHAT_P4);
	CHECK(chat_count() == 0 && chat_unread() == 0 && !chat_newest(&p) && !chat_get(0, &p) && chat_digest() == 0);
	run(1000);
	CHECK(of(1) == 1 && sent[0].ip == 0 && sent[0].n == 12 + 15 && sent[0].d[5] == CHAT_P4 && sent[0].d[12] == 0 && sent[0].d[13] == 1);
	nsent = 0;
	// one that is written here goes three times, to everybody; under its name, once it has one
	CHECK(!chat_post("  \n ", NULL, 0, 0, 0));
	CHECK(!chat_name((char *)b, 25));
	chat_set_name("  Kiri\t");
	CHECK(chat_name((char *)b, 25) && !strcmp((char *)b, "Kiri"));
	const uint64_t mine = chat_post("At the ramp", NULL, 0, 0, 0);
	CHECK(mine && chat_count() == 1 && chat_unread() == 0);
	run(1300);
	CHECK(of(4) == 3 && sent[0].ip == 0);
	CHECK(chat_get(0, &p) && p.id == mine && p.t == the_time && p.flags == CHAT_MINE && !strcmp(p.who, "Kiri") && !strcmp(p.text, "At the ramp") && p.kind == CHAT_P4);
	// ... and they hear of it soon
	run(4000);
	CHECK(of(1) == 1);
	nsent = 0;
	// one that comes, twice; one of the same second stands by its number
	size_t n = post(b, 7, 0, the_time + 5, "Pip", "Bring ice", 0, 0);
	chat_heard(b, n, PI_, CHAT_PORT);
	chat_heard(b, n, PI_, CHAT_PORT);
	CHECK(chat_count() == 2 && chat_unread() == 1 && chat_newest(&p) && p.id == 7 && !(p.flags & CHAT_MINE) && !strcmp(p.who, "Pip"));
	chat_heard(b, post(b, 6, 0, the_time + 5, "", "First", 0, 0), PI_, CHAT_PORT);
	CHECK(chat_get(1, &p) && p.id == 6 && chat_get(2, &p) && p.id == 7 && chat_unread() == 2);
	chat_read();
	CHECK(chat_unread() == 0 && !chat_newest(&p));
	// written here after it: under it, though this clock is behind that one
	const uint64_t under = chat_post("On my way", NULL, 0, 0, 0);
	CHECK(chat_get(3, &p) && p.id == under && p.t == the_time + 6);
	// taken down there: gone here, and it doesn't come back
	chat_heard(b, post(b, 7, CHAT_GONE, the_time + 5, "", "", 0, 0), PI_, CHAT_PORT);
	CHECK(chat_count() == 3);
	chat_heard(b, n = post(b, 7, 0, the_time + 5, "Pip", "Bring ice", 0, 0), PI_, CHAT_PORT);
	CHECK(chat_count() == 3);
	// ... here only what was written here can be
	CHECK(!chat_down(6) && !chat_down(12345) && chat_down(mine) && !chat_down(mine) && chat_count() == 2);
	// from a clock that is days ahead: not taken
	chat_heard(b, post(b, 99, 0, the_time + 3 * 86400, "", "From the future", 0, 0), PI_, CHAT_PORT);
	CHECK(chat_count() == 2);
	CHECK(chat_there((chat_there_t[4]){ { 0 } }, 4) == 1);
	run(CHAT_HERE_MS + 1000);
	CHECK(chat_there((chat_there_t[4]){ { 0 } }, 4) == 0);
}

// Two boards by the packets alone: this one's, and one that is played here
static void test_sync(void)
{
	uint8_t b[CHAT_PACKET], *o;
	chat_post_t p;
	fresh_start(CHAT_P4);
	const int had = chat_count();
	CHECK(had == 2);			// (what the last test left is read again)
	run(1000);
	nsent = 0;
	// Somebody whose board is another is sent the list, not oftener than every two seconds
	memcpy(b, "TCh1\1\1abcdef", 12);
	o = put(put(put(put(put(b + 12, 1, 1), 1, 1), the_time, 4), 1234, 8), 3, 1);
	memcpy(o, "Pi3", 3);
	for (int i = 0; i < 3; i++)
		chat_heard(b, 12 + 15 + 3, PI_, 48767);
	run(400);
	CHECK(of(2) == 1 && sent[nsent - 1].ip == PI_ && sent[nsent - 1].port == 48767);
	chat_there_t t[4];
	CHECK(chat_there(t, 4) == 1 && t[0].kind == CHAT_PI && !t[0].same && !strcmp(t[0].name, "Pi3"));
	const uint8_t *list = sent[nsent - 1].d;
	const int k = list[12];
	CHECK(k == 4 && sent[nsent - 1].n == 13 + 9 * 4u);
	uint64_t up[4], first = 0;
	int down = 0;
	for (int i = 0; i < k; i++) {
		up[i] = 0;
		for (int j = 0; j < 8; j++)
			up[i] |= (uint64_t)list[13 + 9 * i + j] << 8 * j;
		down += list[13 + 9 * i + 8];
		if (!list[13 + 9 * i + 8] && !first)
			first = up[i];
	}
	CHECK(down == 2);
	// It answers with its own: it has one of these as up that is down here, one that isn't here, and not the rest
	nsent = 0;
	memcpy(b, "TCh1\2\1abcdef", 12);
	o = put(put(put(b + 12, 2, 1), 7, 8), 0, 1);
	put(put(o, 555, 8), 0, 1);
	chat_heard(b, 13 + 18, PI_, 48767);
	CHECK(of(3) == 1 && sent[0].n == 13 + 8 && sent[0].d[12] == 1 && sent[0].d[13] == (555 & 255));
	run(300);
	CHECK(of(4) == 4);			// the two that are up, the one taken down here, and number 7 as it is down
	nsent = 0;
	memcpy(b, "TCh1\3\1abcdef", 12);
	put(put(put(b + 12, 2, 1), first, 8), 4242, 8);
	chat_heard(b, 13 + 16, TAB, 5000);
	run(100);
	CHECK(of(4) == 1 && sent[0].ip == TAB && sent[0].port == 5000);
	// with that one here too, and its digest as this one's: they are the same
	chat_heard(b, post(b, 555, 0, the_time + 1, "Pip", "Older", 0, 0), PI_, 48767);
	CHECK(chat_count() == had + 1);
	memcpy(b, "TCh1\1\1abcdef", 12);
	put(put(put(put(put(b + 12, 5, 1), 1, 1), the_time, 4), chat_digest(), 8), 0, 1);
	nsent = 0;
	chat_heard(b, 12 + 15, PI_, 48767);
	CHECK(chat_there(t, 4) == 2 && t[0].same);
	ms += 3000;
	run(400);
	CHECK(of(2) == 0);
	// A hundred and fifty: the hundred newest stay, whatever order they come in
	for (int i = 0; i < 150; i++)
		chat_heard(b, post(b, 1000 + (uint64_t)((i * 77) % 150), 0, the_time + 100 + (uint32_t)((i * 77) % 150), "", "x", 0, 0), PI_, 48767);
	CHECK(chat_count() == CHAT_KEEP && chat_get(0, &p) && p.id == 1050 && chat_get(99, &p) && p.id == 1149);
	nsent = 0;
	b[12] = 0;
	memcpy(b, "TCh1\2\1abcdef", 12);
	chat_heard(b, 13, PI_, 48767);
	CHECK(of(3) == 0);
	for (int i = 0; i < 40; i++) {		// all of them, a hundredth of a second apart
		nsent = 0;
		run(100);
	}
}

static void test_wrong(void)
{
	uint8_t b[CHAT_PACKET], c[CHAT_PACKET];
	const size_t n = post(b, 77, 0, the_time, "Somebody", "A message that is cut off or changed", 0, 0);
	fresh_start(CHAT_P4);
	const uint64_t was = chat_digest();
	for (size_t k = 0; k < n - 12; k++) {	// (without its last twelve it is one from before there were photos)
		if (k == n - 12)
			continue;
		uint8_t *cut = malloc(k + 1);	// (with nothing after it, for a tool that looks for reading past its end)
		memcpy(cut, b, k);
		chat_heard(cut, k, PI_, 48767);
		free(cut);
	}
	CHECK(chat_digest() == was);
	for (int i = 0; i < 200000; i++) {
		const int kind = 1 + i % 5;
		size_t k = hw_rand() % sizeof(c);
		if (i & 1) {
			memcpy(c, b, n);
			k = n;
			for (int j = 0; j < 3; j++)
				c[12 + hw_rand() % (n - 12)] = (uint8_t)hw_rand();
		} else {
			for (size_t j = 0; j < k; j++)
				c[j] = (uint8_t)hw_rand();
			memcpy(c, "TCh1", 4);
			c[4] = (uint8_t)kind;
			memcpy(c + 6, "abcdef", 6);
		}
		uint8_t *own = malloc(k + 1);
		memcpy(own, c, k);
		chat_heard(own, k, 1 + hw_rand() % 60, 48767);
		free(own);
		if (i % 100 == 0) {
			ms += 50;
			nsent = 0;
			(void)chat_step();
		}
	}
	chat_post_t p;
	CHECK(chat_count() <= CHAT_KEEP);
	for (int i = 0; chat_get(i, &p); i++)
		CHECK(strlen(p.text) <= CHAT_TEXT && strlen(p.who) <= CHAT_NAME && (p.text[0] || p.bytes) && p.bytes <= CHAT_PHOTO);
}

static void test_kept(void)
{
	uint8_t b[CHAT_PACKET];
	char path[100];
	chat_post_t p;
	snprintf(path, sizeof(path), "%s/chat.bin", dir);
	remove(path);
	fresh_start(CHAT_TDECK);
	CHECK(chat_count() == 0);
	// No clock: under the last, as a guess; with somebody's clock, by that
	the_time = 0;
	CHECK(chat_post("Nobody knows what the time is", NULL, 0, 0, 0) && chat_get(0, &p) && p.flags == (CHAT_MINE | CHAT_GUESS) && p.t == 1);
	memcpy(b, "TCh1\1\1abcdef", 12);
	put(put(put(put(put(b + 12, 1, 1), 1, 1), 1798800000u, 4), 1234, 8), 0, 1);
	chat_heard(b, 12 + 15, PI_, 48767);
	ms += 7000;
	chat_set_name("K\xC4\x81");
	CHECK(chat_post("Now it is", NULL, 0, 0, 0) && chat_get(1, &p) && p.flags == CHAT_MINE && p.t == 1798800007u);
	// A photo: with its message, here and written down
	static uint8_t jpg[5000];
	for (size_t i = 0; i < sizeof(jpg); i++)
		jpg[i] = (uint8_t)(i * 7);
	jpg[0] = 0xFF;
	jpg[1] = 0xD8;
	const uint64_t id = chat_post("", jpg, sizeof(jpg), 800, 600);
	CHECK(id && chat_photo_here(id) && chat_photo_path(id, path, sizeof(path)) && access(path, R_OK) == 0);
	CHECK(chat_get(2, &p) && p.bytes == 5000 && p.w == 800 && p.h == 600 && p.crc == inbox_crc32(jpg, 5000));
	chat_read();
	run(1000);
	const uint64_t d = chat_digest();
	fresh_start(CHAT_TDECK);
	run(100);
	CHECK(chat_count() == 3 && chat_digest() == d && chat_unread() == 0 && chat_photo_here(id) && chat_get(2, &p) && p.flags == CHAT_MINE && p.crc == inbox_crc32(jpg, 5000));
	CHECK(chat_name((char *)b, 25) && !strcmp((char *)b, "K\xC4\x81"));
	// One that somebody else has: asked for, of who sent it first, and after a while again
	chat_heard(b, post(b, 900, 0, 1798800100u, "Pip", "", 5000, inbox_crc32(jpg, 5000)), TAB, 48767);
	chat_ask_t a;
	CHECK(chat_ask(&a) && a.id == 900 && a.bytes == 5000 && a.n == 1 && a.ip[0] == TAB && !chat_photo_here(900));
	CHECK(!chat_got(900, NULL, 0) && !chat_ask(&a));
	ms += 1100;
	chat_heard(b, 12, PI_, 48767);
	CHECK(chat_ask(&a) && a.id == 900);
	jpg[100] ^= 1;
	CHECK(!chat_got(900, jpg, 5000) && !chat_photo_here(900));	// (it isn't that one)
	jpg[100] ^= 1;
	CHECK(chat_got(900, jpg, 5000) && chat_photo_here(900) && !chat_ask(&a));
	// With room for one photo only the newest is kept, and an older one isn't asked for
	chat_card(1);
	jpg[7] ^= 9;
	const uint64_t two = chat_post("Another", jpg, sizeof(jpg), 800, 600);
	CHECK(two && chat_photo_here(two) && !chat_photo_here(900) && !chat_photo_here(id) && !chat_ask(&a));
	CHECK(chat_down(two) && !chat_photo_here(two));
	chat_card(CHAT_KEEP);
	run(50);				// (the files went, so they are asked for)
	CHECK(!chat_photo_here(id) && !chat_photo_here(900) && chat_ask(&a) && a.id == 900);
	jpg[7] ^= 9;
	CHECK(chat_got(900, jpg, 5000));
	CHECK(chat_ask(&a) && a.id == id && chat_got(id, jpg, 5000));
	// Taken down: its photo goes as well
	CHECK(chat_down(id) && !chat_photo_here(id) && access(path, R_OK) == 0);
	run(50);
	CHECK(access(path, R_OK) != 0);
	// A file that was cut off, or changed: an empty board, and the others have it all
	run(1000);
	snprintf(path, sizeof(path), "%s/chat.bin", dir);
	FILE *f = fopen(path, "r+b");
	fseek(f, 30, SEEK_SET);
	fputc(0x55, f);
	fclose(f);
	fresh_start(CHAT_TDECK);
	CHECK(chat_count() == 0);
	// ... or one that has only the name it was written under
	chat_post("Once more", NULL, 0, 0, 0);
	run(1000);
	char q[100];
	snprintf(q, sizeof(q), "%s/chat.new", dir);
	CHECK(rename(path, q) == 0);
	fresh_start(CHAT_TDECK);
	CHECK(chat_count() == 1);
	// Off the network nobody is here, and nothing goes out
	chat_net(false);
	CHECK(!chat_look() && !chat_on());
	nsent = 0;
	run(3000);
	CHECK(nsent == 0);
}

// ---- A device of its own on this computer: test_chat.py says what it is to do, a line at a time ---------------------------------
static bool up_ = true;
static bool net_up_(void) { return up_; }
static uint32_t wall(void) { return (uint32_t)time(NULL); }
static int node(int argc, char **argv)
{
	if (argc < 6)
		return 2;
	real = true;
	chatnet_at = argv[2];
	chatnet_all = argv[3];
	chatnet_port = (uint16_t)atoi(argv[4]);
	snprintf(dir, sizeof(dir), "%s", argv[5]);
	seed = (uint32_t)getpid() * 2654435761u ^ wall();
	const chat_cfg_t c = { .dir = dir, .kind = CHAT_P4, .time = argc > 6 ? NULL : wall, .photo = photo_at };
	chatnet_start(&c, net_up_);
	setvbuf(stdout, NULL, _IOLBF, 0);
	char line[2000];
	size_t n = 0;
	for (;;) {
		chatnet_step(20);
		fd_set r;
		struct timeval tv = { 0, 0 };
		FD_ZERO(&r);
		FD_SET(0, &r);
		if (select(1, &r, NULL, NULL, &tv) <= 0)
			continue;
		const ssize_t got = read(0, line + n, 1);
		if (got <= 0)
			return 0;
		if (line[n] != '\n') {
			n = n < sizeof(line) - 2 ? n + 1 : n;
			// (the rest of the line is there already)
			while (read(0, line + n, 1) == 1 && line[n] != '\n')
				n = n < sizeof(line) - 2 ? n + 1 : n;
		}
		line[n] = 0;
		n = 0;
		if (!strncmp(line, "name ", 5)) {
			chat_set_name(line + 5);
		} else if (!strncmp(line, "say ", 4)) {
			printf("%016llx\n", (unsigned long long)chat_post(line + 4, NULL, 0, 0, 0));
			continue;
		} else if (!strncmp(line, "photo ", 6)) {
			char path[200] = "", text[200] = "";
			int w = 0, h = 0;
			static uint8_t jpg[CHAT_PHOTO];
			sscanf(line + 6, "%d %d %199s %199[^\n]", &w, &h, path, text);
			FILE *f = fopen(path, "rb");
			const size_t k = f ? fread(jpg, 1, sizeof(jpg), f) : 0;
			if (f)
				fclose(f);
			printf("%016llx\n", (unsigned long long)chat_post(text, jpg, (uint32_t)k, (uint16_t)w, (uint16_t)h));
			continue;
		} else if (!strncmp(line, "down ", 5)) {
			printf("%d\n", chat_down(strtoull(line + 5, NULL, 16)));
			continue;
		} else if (!strcmp(line, "off") || !strcmp(line, "on")) {
			up_ = line[1] == 'n';
		} else if (!strcmp(line, "board")) {
			chat_post_t p;
			printf("%016llx %d\n", (unsigned long long)chat_digest(), chat_count());
			for (int i = 0; chat_get(i, &p); i++) {
				for (char *s = p.text; *s; s++)
					*s = *s == '\n' ? '\x1F' : *s;
				printf("%016llx\t%lu\t%d\t%d\t%s\t%s\t%lu\t%d\n", (unsigned long long)p.id, (unsigned long)p.t, p.flags, p.kind, p.who, p.text,
				       (unsigned long)p.bytes, p.bytes && chat_photo_here(p.id));
			}
			continue;
		} else if (!strcmp(line, "here")) {
			chat_there_t t[16];
			const int k = chat_there(t, 16);
			printf("%d", k);
			for (int i = 0; i < k; i++)
				printf("\t%s%s", chat_kind(t[i].kind), t[i].same ? "=" : "");
			printf("\n");
			continue;
		}
		printf("ok\n");
	}
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "node"))
		return node(argc, argv);
	snprintf(dir, sizeof(dir), "%s", argc > 1 ? argv[1] : "build/chat");
	mkdir(dir, 0775);
	char p[100];
	snprintf(p, sizeof(p), "%s/chat.bin", dir);
	remove(p);
	snprintf(p, sizeof(p), "%s/chat.new", dir);
	remove(p);
	test_text();
	test_board();
	test_sync();
	test_wrong();
	test_kept();
	printf("chat: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
