// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The computer's end of the USB cable (docs/cable.md), for the tests: a request put into ../main/cable.c in pieces, as USB hands
// them over, and its answer looked over
#ifndef CABLE_ASK_H
#define CABLE_ASK_H

#include "cable.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t got[4096];
static size_t ngot;
static int frames;
static void came(const uint8_t *p, size_t n)
{
	frames++;
	if (ngot + n <= sizeof(got)) {
		memcpy(got + ngot, p, n);
		ngot += n;
	}
}

static uint16_t crc(const uint8_t *p, size_t n)
{
	uint16_t c = 0xFFFF;
	while (n--) {
		c ^= (uint16_t)(*p++ << 8);
		for (int b = 0; b < 8; b++)
			c = c & 0x8000 ? (uint16_t)(c << 1 ^ 0x1021) : (uint16_t)(c << 1);
	}
	return c;
}

static size_t frame(uint8_t *b, uint8_t cmd, uint8_t seq, const void *p, size_t n)
{
	b[0] = 0xA5;
	b[1] = 0x5A;
	b[2] = cmd;
	b[3] = seq;
	b[4] = (uint8_t)n;
	b[5] = (uint8_t)(n >> 8);
	if (n)
		memcpy(b + 6, p, n);
	uint16_t c = crc(b + 2, n + 4);
	b[6 + n] = (uint8_t)c;
	b[7 + n] = (uint8_t)(c >> 8);
	return n + 8;
}

// A request and its answer: its bytes after the status, *n of them. The status is returned (-1: no answer, or a broken one)
static uint8_t seq;
static const uint8_t *ans;
static int by = CABLE_USB;		// which way it is asked
static __attribute__((unused)) int ask(uint8_t cmd, const void *p, size_t n, size_t *len)
{
	static uint8_t b[1200];
	ngot = 0;
	frames = 0;
	size_t k = frame(b, cmd, ++seq, p, n);
	// in pieces, as USB hands them over
	for (size_t at = 0; at < k; at += 64)
		cable_feed(by, b + at, k - at < 64 ? k - at : 64);
	if (frames != 1 || ngot < 9 || got[0] != 0xA5 || got[1] != 0x5A || got[2] != (cmd | 0x80) || got[3] != seq)
		return -1;
	size_t m = (size_t)(got[4] | got[5] << 8);
	if (ngot != m + 8 || m > 1024 || crc(got + 2, m + 4) != (got[6 + m] | got[7 + m] << 8))
		return -1;
	ans = got + 7;
	*len = m - 1;
	return got[6];
}
#define ASK(cmd, len, ...) ask(cmd, (const uint8_t[]){ __VA_ARGS__ }, sizeof((const uint8_t[]){ __VA_ARGS__ }), len)
static __attribute__((unused)) uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static __attribute__((unused)) uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static __attribute__((unused)) void w32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}
static __attribute__((unused)) bool has(const char *text, const char *key, const char *val)	// a line key=val
{
	char want[160];
	snprintf(want, sizeof(want), "%s=%s\n", key, val);
	const char *at = strstr(text, want);
	return at && (at == text || at[-1] == '\n');
}

#endif
