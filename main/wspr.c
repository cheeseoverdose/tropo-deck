// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// WSPR's message coding and timing: see wspr.h. The steps are the protocol's own:
//   1. the callsign as 28 bits, the locator and power as 22;
//   2. those 50 bits and 31 zeros through a rate 1/2 convolutional code of constraint length 32;
//   3. the 162 coded bits interleaved by bit-reversed address;
//   4. each paired with a bit of the 162-bit synchronization vector: symbol = sync + 2 x data.
#include "wspr.h"
#include <string.h>

// The synchronization vector (K1JT): a pseudo-random pattern with good autocorrelation, part of the protocol
static const uint8_t sync_vec[WSPR_SYMBOLS] = {
	1, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1, 0, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 1, 0,
	0, 0, 0, 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0, 0,
	1, 0, 1, 1, 0, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 0,
	0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 0, 1, 1, 0, 0, 0, 1, 1, 0, 0, 0
};

// A character's value in a callsign: 0-9, A-Z as 10-35, a space 36; -1 for anything else
static int cval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'A' && c <= 'Z')
		return c - 'A' + 10;
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 10;
	return c == ' ' ? 36 : -1;
}

// The callsign in the six places the message has: the digit in the third, spaces where there is nothing
static bool call6(const char *call, char out[6])
{
	size_t n = 0;
	while (call[n] && call[n] != '-' && call[n] != ' ')
		n++;
	if (n < 3 || n > 6)
		return false;
	memset(out, ' ', 6);
	// a one-character prefix ("K1JT") leaves the first place empty
	bool second_digit = call[1] >= '0' && call[1] <= '9', third_digit = call[2] >= '0' && call[2] <= '9';
	size_t at = (second_digit && !third_digit) ? 1 : 0;
	if (n + at > 6)
		return false;
	memcpy(out + at, call, n);
	if (cval(out[0]) < 0 || cval(out[1]) < 0 || cval(out[1]) > 35 || out[2] < '0' || out[2] > '9')
		return false;
	for (int i = 3; i < 6; i++) {
		int v = cval(out[i]);
		if (v < 10)	// a letter or a space after the digit, nothing else
			return false;
	}
	// spaces only at the end
	for (int i = 3; i < 5; i++)
		if (out[i] == ' ' && out[i + 1] != ' ')
			return false;
	return out[3] != ' ';	// at least one letter after the digit
}

bool wspr_call_ok(const char *call)
{
	char c[6];
	return call6(call, c);
}

int wspr_dbm(int dbm)
{
	if (dbm < 0)
		dbm = 0;
	if (dbm > 60)
		dbm = 60;
	static const int8_t near[10] = { 0, 0, 3, 3, 3, 7, 7, 7, 7, 10 };	// by the last digit: to 0, 3, 7 or the next 10
	return dbm - dbm % 10 + near[dbm % 10];
}

static int parity32(uint32_t v)
{
	v ^= v >> 16;
	v ^= v >> 8;
	v ^= v >> 4;
	return (0x6996u >> (v & 0xFu)) & 1;
}

bool wspr_encode(const char *call, const char *loc, int dbm, uint8_t sym[WSPR_SYMBOLS])
{
	char c[6];
	if (!call6(call, c) || dbm < 0 || dbm > 60 || wspr_dbm(dbm) != dbm || strlen(loc) < 4)
		return false;
	int l0 = cval(loc[0]) - 10, l1 = cval(loc[1]) - 10;
	if (l0 < 0 || l0 > 17 || l1 < 0 || l1 > 17 || loc[2] < '0' || loc[2] > '9' || loc[3] < '0' || loc[3] > '9')
		return false;
	// 1. the callsign: 37 x 36 x 10 x 27 x 27 x 27 combinations in 28 bits
	uint32_t n = (uint32_t)cval(c[0]);
	n = n * 36u + (uint32_t)cval(c[1]);
	n = n * 10u + (uint32_t)(c[2] - '0');
	n = n * 27u + (uint32_t)(cval(c[3]) - 10);
	n = n * 27u + (uint32_t)(cval(c[4]) - 10);
	n = n * 27u + (uint32_t)(cval(c[5]) - 10);
	// ... the locator in 15 bits and the power in 7
	uint32_t m = (uint32_t)(179 - 10 * l0 - (loc[2] - '0')) * 180u + (uint32_t)(10 * l1 + (loc[3] - '0'));
	m = m * 128u + (uint32_t)dbm + 64u;
	// 2. the 50 bits, most significant first, then 31 zeros, through the code: two bits out for each one in
	uint8_t coded[WSPR_SYMBOLS];
	uint32_t reg = 0;
	for (int i = 0; i < 81; i++) {
		uint32_t bit = i < 28 ? (n >> (27 - i)) & 1u : i < 50 ? (m >> (49 - i)) & 1u : 0u;
		reg = (reg << 1) | bit;
		coded[2 * i] = (uint8_t)parity32(reg & 0xF2D05351u);
		coded[2 * i + 1] = (uint8_t)parity32(reg & 0xE4613C47u);
	}
	// 3. interleaved: the bit at place p goes to the p-th address that is under 162 once its eight bits are reversed
	uint8_t data[WSPR_SYMBOLS];
	int p = 0;
	for (unsigned i = 0; i < 256 && p < WSPR_SYMBOLS; i++) {
		unsigned j = ((i & 1u) << 7) | ((i & 2u) << 5) | ((i & 4u) << 3) | ((i & 8u) << 1) | ((i & 16u) >> 1) |
			     ((i & 32u) >> 3) | ((i & 64u) >> 5) | ((i & 128u) >> 7);
		if (j < WSPR_SYMBOLS)
			data[j] = coded[p++];
	}
	// 4. with the synchronization vector
	for (int i = 0; i < WSPR_SYMBOLS; i++)
		sym[i] = (uint8_t)(sync_vec[i] + 2u * data[i]);
	return true;
}

void wspr_locator(int32_t lat, int32_t lon, char out[7])
{
	// in units of 1e-7 degrees from the south-west corner of the grid; a field is 20 x 10 degrees, a square 2 x 1,
	// a subsquare 5 x 2.5 minutes
	int64_t x = (int64_t)lon + 1800000000LL, y = (int64_t)lat + 900000000LL;
	if (x < 0)
		x = 0;
	if (x > 3599999999LL)
		x = 3599999999LL;
	if (y < 0)
		y = 0;
	if (y > 1799999999LL)
		y = 1799999999LL;
	out[0] = (char)('A' + x / 200000000LL);
	out[1] = (char)('A' + y / 100000000LL);
	out[2] = (char)('0' + x % 200000000LL / 20000000LL);
	out[3] = (char)('0' + y % 100000000LL / 10000000LL);
	out[4] = (char)('a' + x % 20000000LL * 12 / 10000000LL);	// 24 across 2 degrees
	out[5] = (char)('a' + y % 10000000LL * 24 / 10000000LL);	// 24 up 1 degree
	out[6] = 0;
}

void wspr_tone_steps(uint32_t step_uhz, int steps[4], uint32_t *worst_uhz)
{
	// Each tone k wants k x spacing. Any common offset is free (it only moves the whole signal), so try the offsets
	// that matter and keep the set whose worst tone, measured from the set's own centre, is nearest
	int64_t best = -1;
	for (int off = 0; off < 64; off++) {
		int64_t shift = (int64_t)step_uhz * off / 64;
		int s[4];
		int64_t err[4], lo = 0, hi = 0;
		for (int k = 0; k < 4; k++) {
			int64_t want = (int64_t)WSPR_TONE_UHZ * k + shift;
			s[k] = (int)((want + step_uhz / 2) / step_uhz);
			err[k] = (int64_t)s[k] * step_uhz - (int64_t)WSPR_TONE_UHZ * k;
			if (k == 0 || err[k] < lo)
				lo = err[k];
			if (k == 0 || err[k] > hi)
				hi = err[k];
		}
		int64_t worst = (hi - lo + 1) / 2;	// from the middle of the errors
		if (best < 0 || worst < best) {
			best = worst;
			for (int k = 0; k < 4; k++)
				steps[k] = s[k] - s[0];
		}
	}
	if (worst_uhz)
		*worst_uhz = (uint32_t)best;
}

uint32_t wspr_wait_ms(uint32_t t, uint32_t ms)
{
	// 2000-01-01 00:00:00 UTC began an even minute, so the count of seconds since then has the minutes' parity
	uint32_t into = (t % WSPR_PERIOD_S) * 1000u + ms % 1000u;
	return into <= WSPR_START_MS ? WSPR_START_MS - into : WSPR_PERIOD_S * 1000u + WSPR_START_MS - into;
}
