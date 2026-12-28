// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "letters.h"
#include "hw.h"
#include <stdint.h>
#include <string.h>

// 0xC0 to 0xFF without their accents
static const char plain[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

// Others as near as plain letters come. A long vowel's line is left off
static const struct { uint32_t u, to; const char *s; } near[] = {
	{ 0x100, 0x100, "A" }, { 0x101, 0x101, "a" }, { 0x112, 0x112, "E" }, { 0x113, 0x113, "e" }, { 0x12A, 0x12A, "I" }, { 0x12B, 0x12B, "i" },
	{ 0x14C, 0x14C, "O" }, { 0x14D, 0x14D, "o" }, { 0x16A, 0x16A, "U" }, { 0x16B, 0x16B, "u" },
	{ 0x2002, 0x200A, " " }, { 0x202F, 0x202F, " " }, { 0x2010, 0x2015, "-" }, { 0x2018, 0x201B, "'" }, { 0x201C, 0x201F, "\"" },
	{ 0x2022, 0x2022, "*" }, { 0x2026, 0x2026, "..." }, { 0x20AC, 0x20AC, "EUR" }, { 0x2190, 0x2190, "<-" }, { 0x2192, 0x2192, "->" },
	{ 0x2212, 0x2212, "-" }, { 0x2639, 0x2639, ":(" }, { 0x263A, 0x263A, ":)" }, { 0x2705, 0x2705, "[ok]" }, { 0x2764, 0x2764, "<3" },
	// the faces and hands that people send the most
	{ 0x1F389, 0x1F389, "\\o/" }, { 0x1F440, 0x1F440, "o_o" }, { 0x1F44B, 0x1F44B, "[wave]" }, { 0x1F44C, 0x1F44C, "[ok]" }, { 0x1F44D, 0x1F44D, "[thumbs up]" },
	{ 0x1F44E, 0x1F44E, "[thumbs down]" }, { 0x1F44F, 0x1F44F, "[clap]" }, { 0x1F41F, 0x1F41F, "[fish]" }, { 0x1F525, 0x1F525, "[fire]" }, { 0x1F600, 0x1F601, ":D" }, { 0x1F602, 0x1F602, "[laughs]" }, { 0x1F603, 0x1F606, ":D" }, { 0x1F609, 0x1F609, ";)" },
	{ 0x1F60A, 0x1F60A, ":)" }, { 0x1F60D, 0x1F60D, "<3" }, { 0x1F60E, 0x1F60E, "8)" }, { 0x1F61B, 0x1F61D, ":P" }, { 0x1F622, 0x1F622, ":'(" },
	{ 0x1F62D, 0x1F62D, ":'(" }, { 0x1F62E, 0x1F62E, ":o" }, { 0x1F641, 0x1F641, ":(" }, { 0x1F642, 0x1F642, ":)" }, { 0x1F64F, 0x1F64F, "[thanks]" },
	{ 0x1F923, 0x1F923, "[laughs]" },
};

static const char *how(uint32_t u, char one[2])
{
	one[1] = 0;
	if (u == '\n' || (u >= 0x20 && u < 0x7F)) {
		one[0] = (char)u;
	} else if (u == '\t' || u == 0xA0) {
		one[0] = ' ';
	} else if (u < 0xA0 || u == 0xAD || (u >= 0x300 && u <= 0x36F) || (u >= 0x200B && u <= 0x200F) || u == 0x2060 || (u >= 0xFE00 && u <= 0xFE0F) ||
		   u == 0xFEFF || (u >= 0x1F3FB && u <= 0x1F3FF)) {
		return "";		// what only joins others, or colors one, isn't shown
	} else if (u <= 0xFF) {
#if KD_TBEAM1W
		one[0] = u == 0xB0 ? (char)u : u >= 0xC0 ? plain[u - 0xC0] : u == 0xB7 ? '.' : u == 0xB4 ? '\'' : u == 0xAB || u == 0xBB ? '"' : '?';
#else
		(void)plain;
		one[0] = (char)u;
#endif
	} else {
		for (size_t i = 0; i < sizeof(near) / sizeof(near[0]); i++)
			if (u >= near[i].u && u <= near[i].to)
				return near[i].s;
		one[0] = '?';
	}
	return one;
}

size_t text_show(char *out, size_t max, const char *utf8)
{
	const uint8_t *t = (const uint8_t *)utf8;
	size_t n = 0;
	if (!max)
		return 0;
	while (*t) {
		uint32_t u = *t++;
		int more = u < 0x80 ? 0 : u >= 0xF0 ? 3 : u >= 0xE0 ? 2 : u >= 0xC2 ? 1 : -1;
		if (more > 0)
			u &= 0x3Fu >> more;
		for (; more > 0 && (*t & 0xC0) == 0x80; more--)
			u = u << 6 | (*t++ & 0x3Fu);
		char one[2];
		const char *s = more ? "?" : how(u, one);	// (it isn't UTF-8)
		const size_t k = strlen(s);
		if (n + k >= max)
			break;
		memcpy(out + n, s, k);
		n += k;
	}
	out[n] = 0;
	return n;
}
