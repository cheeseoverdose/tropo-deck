// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "fake_stub.h"
#include "fake_dm32.h"
#include "../main/p4/cplug.h"
#include "../main/p4/hrcodec.h"
#include "../main/p4/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

fake_stub_t FS;
#define MAGIC 0x42533743u
static struct {
	uint8_t ram[0x18000];
	uint32_t total, crc, entry, got;
	bool armed;
	uint32_t jump_ms, boot_ms;	// it goes over to it then; it has started then
	int board, flags;
	uint32_t mem[8];		// what was poked, in turn
	int nmem;
	uint8_t in[6 + 16 + 4096];
	int have;
	uint32_t last_ms, before, after;
	uint32_t rnd;
	bool made;
	bool hurt;			// something has been lost since it went over to the small program: this radio's clock runs on while the P4 waits for an answer,
					// and in the simulator the P4's doesn't, so how fast its timer is can't be measured then
} s;

static uint32_t rnd(uint32_t n) { s.rnd = s.rnd * 1103515245u + 12345u; return (s.rnd >> 8) % n; }
static uint32_t le(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t be(const uint8_t *p) { return p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24; }
static void put_le(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static void put_be(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (24 - 8 * i)); }

void fake_stub_image(uint8_t *img, uint32_t n, const char *git, uint32_t seed)
{
	for (uint32_t i = 0; i < n; i++) {
		seed = seed * 1103515245u + 12345u;
		img[i] = (uint8_t)(seed >> 16);
	}
	put_le(img, 0x0300C101u);
	memcpy(img + 0x40, "RadioFoundry\0DM-32UV\0", 21);
	memcpy(img + 0x100, "IMG!", 4);
	put_le(img + 0x104, n);
	put_le(img + 0x108, 0);
	snprintf((char *)img + 0x10C, 12, "%s", git);
	if (n > 0x30000)			// (some of it is empty, as in a real one)
		memset(img + 0x20000, 0xFF, 0x3000);
	put_le(img + 0x108, cp_crc(img, n));
}
// ---- Its maker's loader, in its update mode (RadioFoundry's docs/spec/hardware-dm32.md 13.2) ---------------------------------------------
static struct {
	int step;			// of the table there, 1 to 8; 9: a block comes
	uint8_t in[1100];
	int have;
	uint32_t wiped_ms, last_ms;	// it says then that its memory is wiped; when the last byte came
	uint32_t size, at, nr;		// what it is to be, by its header; where the next block goes, and which that is
} l;
static void made(void);
bool fake_loader_whole(void) { made(); return cp_crc(FS.flash, FS_APP) == s.before; }
void fake_loader_on(void)
{
	made();
	memset(&l, 0, sizeof(l));
	l.step = 1;
	FS.loader = true;
	FS.in = false;
	s.boot_ms = s.jump_ms = 0;
	FK.on = true;
}
static uint16_t xsum(const uint8_t *b, int n)	// CRC-16/XMODEM, bit by bit
{
	uint32_t c = 0;
	for (; n--; b++)
		for (int i = 7; i >= 0; i--) {
			const uint32_t out = (c >> 15 ^ *b >> i) & 1u;
			c = (c << 1 ^ (out ? 0x1021u : 0)) & 0xFFFFu;
		}
	return (uint16_t)c;
}
static void lsay(const char *b, int n)
{
	uint8_t o[16];
	memcpy(o, b, (size_t)n);
	if ((int)rnd(1000) < FS.lost)
		return;
	if ((int)rnd(1000) < FS.spoilt)
		o[rnd((uint32_t)n)] ^= (uint8_t)(1u << rnd(8));
	fake_say(o, n);
}
static void loader_hears(uint8_t c)
{
	static const struct { int n, na; const char *q, *a; } fixed[7] = {
		{ 0, 0, "", "" }, { 1, 1, "\x52", "\x06" }, { 5, 3, "\x4D\0\0\0\1", "\x4D\x01\x09" }, { 1, 9, "\x06", "BFUV32-V2" },
		{ 5, 1, "\x45\0\0\0\0", "\x06" }, { 1, 1, "\x31", "\x43" }, { 1, 1, "\x01", "\x43" },
	};
	if (l.wiped_ms)				// (it hears nothing while it does that)
		return;
	l.last_ms = FK.ms;
	if (l.have < (int)sizeof(l.in))
		l.in[l.have++] = c;
	if (l.step < 7) {
		const int n = fixed[l.step].n;
		if (memcmp(l.in, fixed[l.step].q, (size_t)(l.have < n ? l.have : n))) {	// it isn't that: it waits for it still
			l.have = 0;
			return;
		}
		if (l.have < n)
			return;
		l.have = 0;
		if (FS.hears)
			FS.hears(l.step, 0);
		for (int i = 0; l.step == 1 && i < FS.knocks; i++)
			lsay("\x06", 1);
		if (l.step == 3 && FS.who)
			lsay(FS.who, 9);
		else
			lsay(fixed[l.step].a, fixed[l.step].na);
		l.step++;
		return;
	}
	if (l.step == 7) {
		if (l.have < 132)
			return;
		l.have = 0;
		if (FS.hears)
			FS.hears(7, 0);
		if (l.in[0] || l.in[1] != 0xFF || xsum(l.in + 2, 128) != (l.in[130] << 8 | l.in[131]) || !memchr(l.in + 2, 0, 100)) {
			lsay("\x15", 1);
			return;
		}
		l.size = (uint32_t)atoi((char *)l.in + 2 + strlen((char *)l.in + 2) + 1);
		memset(FS.flash + FS_APP, 0xFF, FS_FLASH - FS_APP);
		FS.wiped++;
		l.wiped_ms = FK.ms + FS.wipe_ms;
		l.at = 0;
		l.nr = 1;
		return;
	}
	if (l.step == 8) {
		l.have = 0;
		if (c == 2) {
			if (FS.hears)
				FS.hears(8, l.nr);
			lsay("\x43", 1);
			l.step = 9;
		} else if (c == 4) {		// that was all: it starts what is there
			if (FS.hears)
				FS.hears(10, l.nr);
			lsay("\x06", 1);
			FS.loader = false;
			FK.on = false;
			FS.starts++;
			s.boot_ms = FK.ms + (uint32_t)FS.start_ms;
		}
		return;
	}
	if (l.have < 1028)
		return;
	l.have = 0;
	l.step = 8;
	if (FS.hears)
		FS.hears(9, l.nr);
	const bool twice = l.nr > 1 && l.in[0] == (uint8_t)(l.nr - 1);
	if (twice && FS.twice != 1 && (l.in[0] ^ l.in[1]) == 0xFF && xsum(l.in + 2, 1024) == (l.in[1026] << 8 | l.in[1027])) {
		if (FS.twice == 2 && FS_APP + l.at + 1024 <= FS_FLASH) {
			memcpy(FS.flash + FS_APP + l.at, l.in + 2, 1024);
			l.at += 1024;
		}
		lsay("\x06", 1);
		return;
	}
	if (l.in[0] != (uint8_t)l.nr || (l.in[0] ^ l.in[1]) != 0xFF || xsum(l.in + 2, 1024) != (l.in[1026] << 8 | l.in[1027]) || FS.shut || FS_APP + l.at + 1024 > FS_FLASH) {
		FS.naks++;
		lsay("\x15", 1);
		return;
	}
	memcpy(FS.flash + FS_APP + l.at, l.in + 2, 1024);
	l.at += 1024;
	l.nr++;
	FS.blocks++;
	lsay("\x06", 1);
}
static bool starts(char *git)			// whatever is in its memory
{
	static uint8_t c[FS_CODEC - FS_APP];
	const uint8_t *const a = FS.flash + FS_APP;
	const uint32_t n = le(a + 0x104);
	if (memcmp(a + 0x100, "IMG!", 4) || n < 0x200 || n > sizeof(c))
		return false;
	memcpy(c, a, n);
	put_le(c + 0x108, 0);
	memcpy(git, a + 0x10C, 9);
	return cp_crc(c, n) == le(a + 0x108);
}
static const hrc_file_t *maker_file(uint8_t *file, unsigned tag, uint32_t seed)
{
	const hrc_file_t *f = hrc_file(0);
	for (int i = 0; i < hrc_files(); i++)
		if (hrc_file(i)->tag == tag)
			f = hrc_file(i);
	for (uint32_t i = 0; i < f->size; i++) {
		seed = seed * 1103515245u + 12345u;
		file[i] = (uint8_t)(seed >> 16);
	}
	put_le(file + f->code_at - 0x0300C000u + 256, 0x152514D8u);
	put_le(file + f->code_at - 0x0300C000u + 260, 0x74C776CDu);
	memset(file, 0xFF, 256);
	memcpy(file, "BFUV32-V2", 9);
	memcpy(file + 253, "END", 3);
	return f;
}
static uint8_t its_file[HRC_FILE_MOST];
uint32_t fake_codec(uint8_t *out, unsigned tag, uint32_t seed)
{
	const hrc_file_t *const f = maker_file(its_file, tag, seed);
	return hrc_make(f, its_file, out);
}
const uint8_t *fake_maker_file(unsigned tag, uint32_t seed, uint32_t *n)
{
	static hrc_file_t also;
	sha256_t h;
	also = *maker_file(its_file, tag, seed);
	sha256_begin(&h);
	sha256_add(&h, its_file, also.size);
	sha256_end(&h, also.sum);
	hrc_also = &also;
	*n = also.size;
	return its_file;
}
const char *fake_stub_codec(void)
{
	static char t[16];
	uint32_t n;
	unsigned tag;
	made();
	if (!hrc_right(FS.flash + FS_CODEC, FS_FLASH - FS_CODEC, &n, &tag))
		return "absent";
	snprintf(t, sizeof(t), "dm32-%03u", tag);
	return t;
}
static void made(void)			// its memory, at the first look at it
{
	if (s.made)
		return;
	s.made = true;
	for (uint32_t i = 0; i < FS_FLASH; i++)
		FS.flash[i] = (uint8_t)rnd(256);
	fake_stub_image(FS.flash + FS_APP, 517000, FK.git, 5);
	fake_codec(FS.flash + FS_CODEC, 49, 6);
	s.before = cp_crc(FS.flash, FS_APP);
	s.after = cp_crc(FS.flash + FS_CODEC, FS_FLASH - FS_CODEC);
}
void fake_stub_reset(void)
{
	memset(&FS, 0, sizeof(FS));
	memset(&s, 0, sizeof(s));
	s.rnd = 77;
	FS.load = 0x17000;
	FS.room = 0x18000;
	FS.id = 0xC8;
	FS.start_ms = 3000;
	FS.wipe_ms = 12600;
}
bool fake_stub_whole(void) { made(); return cp_crc(FS.flash, FS_APP) == s.before && cp_crc(FS.flash + FS_CODEC, FS_FLASH - FS_CODEC) == s.after; }

int fake_stub_enter(const uint8_t *q, int n, uint8_t *r)
{
	made();
	r[0] = 2;				// a bad argument
	if (FS.none) {
		r[0] = 4;
		return 1;
	}
	switch (n ? q[0] : 255) {
	case 0:
		r[0] = 0;
		put_le(r + 1, MAGIC);
		put_le(r + 5, FS.load);
		put_le(r + 9, FS.room);
		r[13] = 59;
		r[14] = 0;
		r[15] = s.armed;
		put_le(r + 16, s.got);
		return 20;
	case 1:
		if (n != 17 || le(q + 1) != MAGIC || !le(q + 5) || le(q + 5) > FS.room || le(q + 13) < FS.load || le(q + 13) >= FS.load + le(q + 5))
			return 1;
		s.armed = true;
		s.total = le(q + 5);
		s.crc = le(q + 9);
		s.entry = le(q + 13);
		s.got = 0;
		memset(s.ram, 0, sizeof(s.ram));
		break;
	case 2:
		if (!s.armed || n < 6 || n > 64 || le(q + 1) + (uint32_t)(n - 5) > s.total)
			return 1;
		memcpy(s.ram + le(q + 1), q + 5, (size_t)n - 5);
		if (le(q + 1) + (uint32_t)(n - 5) > s.got)
			s.got = le(q + 1) + (uint32_t)(n - 5);
		break;
	case 3:
		if (FS.busy > 0) {
			FS.busy--;
			r[0] = 3;
			return 1;
		}
		if (n != 5 || le(q + 1) != MAGIC || !s.armed || s.got != s.total || cp_crc(s.ram, s.total) != s.crc)
			return 1;
		s.jump_ms = FK.ms + 100u;
		r[0] = 0;
		return 1;
	default: return 1;
	}
	r[0] = 0;
	put_le(r + 1, s.got);
	return 5;
}

void fake_stub_time(void)
{
	if (s.jump_ms && (int32_t)(FK.ms - s.jump_ms) >= 0) {
		s.jump_ms = 0;
		if (FS.drops) {
			FS.drops = false;
			return;
		}
		FS.in = true;
		FS.entered++;
		s.have = s.nmem = 0;
		s.hurt = false;
		s.board = s.flags = 0;
		s.armed = false;
	}
	if (s.boot_ms && (int32_t)(FK.ms - s.boot_ms) >= 0) {
		char git[12] = "";
		s.boot_ms = 0;
		FS.dead = !starts(git);
		FK.on = FK.tropo = !FS.dead && !FS.dark;
		if (!FS.dead)
			snprintf(FK.git, sizeof(FK.git), "%s", git);
	}
	if (FS.loader && l.wiped_ms && (int32_t)(FK.ms - l.wiped_ms) >= 0) {
		l.wiped_ms = 0;
		l.step = 8;
		lsay("\x06\x43", 2);
	}
	if (FS.loader && l.step == 9 && FK.ms - l.last_ms > 1000u) {	// a piece of which nothing more comes: it waits for the next again
		l.step = 8;
		l.have = 0;
		if (FS.nags)
			lsay("\x15", 1);
	}
	if (s.have && FK.ms - s.last_ms > 250u)	// half a frame, and then nothing
		s.have = 0;
}
static void answer(uint8_t st, const uint8_t *b, int n)
{
	static uint8_t f[6 + 1100];
	f[0] = 2;
	f[1] = st;
	f[2] = (uint8_t)(n >> 8);
	f[3] = (uint8_t)n;
	f[4] = 0;
	f[5] = 3;
	for (int i = 0; i < n; i++)
		f[4] = (uint8_t)(f[4] + (f[6 + i] = b[i]));
	if ((int)rnd(1000) < FS.lost) {
		s.hurt = true;
		return;
	}
	int k = 6 + n;
	if ((int)rnd(1000) < FS.spoilt) {
		s.hurt = true;
		if (rnd(3)) {
			f[rnd((uint32_t)k)] ^= (uint8_t)(1u << rnd(8));
		} else {			// one of its bytes doesn't come through
			const int at = (int)rnd((uint32_t)k);
			memmove(f + at, f + at + 1, (size_t)(k - at - 1));
			k--;
		}
	}
	fake_say(f, k);
}
static void request(uint8_t op, const uint8_t *q, int n)
{
	static uint8_t r[1100];
	if (FS.asked)
		FS.asked(op, op == 0x0E && n >= 10 ? be(q + 6) : op == 0x03 && n >= 4 ? be(q) : 0);
	if (!FS.in || !FK.on)
		return;
	const bool prog = n >= 6 && be(q) == 0x04000000u && q[4] == 1;
	switch (op) {
	case 0x01:
		memset(r, 0, 43);
		memcpy(r, "C7STUB\x07\x04\x08", 9);
		put_be(r + 9, FS.load);
		put_be(r + 13, 0x0808);
		r[17] = (uint8_t)s.board;
		r[18] = (uint8_t)s.flags;
		put_be(r + 19, 0x30000);
		answer(5, r, 43);
		return;
	case 0x02:
		if (n != 6)
			break;
		memset(r, 0, 8);
		if (be(q) == 0x14000018u)
			put_le(r, 0u - (uint32_t)((uint64_t)FK.ms * (84000u + 84u * (uint32_t)FS.hz_off)));
		answer(5, r, q[5] <= 8 ? q[5] : 8);
		return;
	case 0x03:
		if (n != 8)
			break;
		if (be(q) == 0x11000000u) {	// it starts again: rightly only when it has been told all of what comes before it
			static const uint32_t want[6] = { 0x18007EF4, 0x14010000, 0x14010010, 0x14010000, 0x1100005C, 0x11000030 };
			FS.hasty |= s.nmem < 6 || memcmp(s.mem + s.nmem - 6, want, sizeof(want)) != 0;
			FS.in = false;
			FS.starts++;
			FK.on = false;
			s.boot_ms = FK.ms + (uint32_t)FS.start_ms;
			return;
		}
		if (s.nmem && s.mem[s.nmem - 1] == be(q)) {
			;			// (once more, since its answer was lost)
		} else if (s.nmem < 8) {
			s.mem[s.nmem++] = be(q);
		} else {
			memmove(s.mem, s.mem + 1, 7 * sizeof(s.mem[0]));
			s.mem[7] = be(q);
		}
		answer(5, NULL, 0);
		return;
	case 0x05:
		if (!prog || n < 11)
			break;
		if (q[10] == 0x9F) {
			memcpy(r, "\xC8\x40\x14", 3);
			if (FS.id == 0xFF || FS.id == 1)
				memset(r, FS.id == 1 ? 0 : 0xFF, 3);
			answer(5, r, 3);
			return;
		}
		if (q[10] == 0x03 && n == 14) {
			const int k = q[8] << 8 | q[9];
			if (k > 1024)
				break;
			memcpy(r, FS.flash + ((uint32_t)q[11] << 16 | (uint32_t)q[12] << 8 | q[13]), (size_t)k);
			answer(5, r, k);
			return;
		}
		break;
	case 0x07:
		if (!prog || n != 12 || !q[11] || q[11] > 16 || q[10])
			break;
		FS.sums++;
		for (int i = 0; i < q[11]; i++) {
			const uint8_t *const p = FS.flash + be(q + 6) + 4096u * (uint32_t)i;
			put_be(r + 5 * i, cp_crc(p, 4096));
			r[5 * i + 4] = 0;
		}
		answer(5, r, 5 * q[11]);
		return;
	case 0x0D:
		if (n != 16)
			break;
		FS.wrong |= (!s.hurt && be(q) != 84000000u) || be(q + 4) != be(q) || q[8] != 255 || q[9] != 255 || q[10] != 33 || q[11] != 32 || q[14] != 3;
		s.board = q[12];
		s.flags = q[13];
		answer(5, NULL, 0);
		return;
	case 0x0E:
		{
			const uint32_t at = n >= 10 ? be(q + 6) : 0;
			if (!prog || (n != 10 && n != 10 + 4096))
				break;
			if (at < FS_APP || at + 4096 > FS_CODEC || at % 4096) {
				FS.wrong = true;
				break;
			}
			if (s.board != 1 || s.flags) {	// (the real one doesn't either)
				FS.hasty = true;
				break;
			}
			if (FS.no) {
				answer(FS.no, NULL, 0);
				return;
			}
			FS.writes++;
			if (n == 10)
				memset(FS.flash + at, 0xFF, 4096);
			else
				memcpy(FS.flash + at, q + 10, 4096);
			if (FS.bad_writes > 0) {
				FS.bad_writes--;
				FS.flash[at + 77] ^= 0x10;
			}
			put_be(r, cp_crc(FS.flash + at, 4096));
			answer(5, r, 4);
		}
		return;
	default: break;
	}
	answer(0x0B, NULL, 0);
}
bool fake_stub_feed(const uint8_t *b, int n)
{
	if (FS.echo)
		fake_say(b, n);
	if (FS.deaf) {
		s.hurt = true;
		return true;
	}
	fake_stub_time();
	if (FS.loader) {
		const int hurt = FK.on && (int)rnd(1000) < FS.spoilt ? (int)rnd((uint32_t)n) : -1;
		if (FK.on && (int)rnd(1000) >= FS.lost)
			for (int i = 0; i < n; i++)
				loader_hears(i == hurt ? b[i] ^ 0x10 : b[i]);
		return true;
	}
	if (!FS.in)
		return false;
	if (!FK.on)
		return true;
	s.last_ms = FK.ms;
	if ((int)rnd(1000) < FS.lost) {
		s.hurt = true;
		return true;
	}
	const int hurt = (int)rnd(1000) < FS.spoilt ? (int)rnd((uint32_t)n) : -1;
	s.hurt |= hurt >= 0;
	for (int i = 0; i < n; i++) {
		if (i == hurt && rnd(2))
			continue;
		if (!s.have && b[i] != 2)
			continue;
		s.in[s.have++] = i == hurt ? b[i] ^ 0x08 : b[i];
		while (s.have >= 6) {
			const int len = s.in[2] << 8 | s.in[3];
			if (s.in[5] != 3 || len > 16 + 4096) {
				int k = 1;
				while (k < s.have && s.in[k] != 2)
					k++;
				memmove(s.in, s.in + k, (size_t)(s.have - k));
				s.have -= k;
				continue;
			}
			if (s.have < 6 + len)
				break;
			uint8_t sum = 0;
			for (int k = 0; k < len; k++)
				sum = (uint8_t)(sum + s.in[6 + k]);
			s.have = 0;
			if (sum != s.in[4])
				answer(0x0A, NULL, 0);
			else
				request(s.in[1], s.in + 6, len);
			break;
		}
	}
	return true;
}
