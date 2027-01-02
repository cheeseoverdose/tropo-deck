// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 The Tropo Deck Authors
#include "sky.h"
#include "position/nmea.h"
#include <math.h>
#include <string.h>

const char *const sky_names[SKY_KINDS] = { "GPS", "GLONASS", "Galileo", "BeiDou", "QZSS", "SouthPAN" };
const char sky_letters[SKY_KINDS + 1] = "GRECJS";

#define FIELDS 24		// GSV: 4, four satellites of 4 each, and the signal's number
#define MIXED 0xFFu		// a GN talker: the satellites' numbers say what they are
#define MISSED_MOST 2		// rounds that one may be left out of (a sentence lost on the way) before it is gone

static uint8_t talker(const char *t)
{
	static const struct { char t[3]; uint8_t kind; } map[] = { { "GP", SKY_GPS }, { "GL", SKY_GLONASS }, { "GA", SKY_GALILEO },
		{ "GB", SKY_BEIDOU }, { "BD", SKY_BEIDOU }, { "GQ", SKY_QZSS }, { "QZ", SKY_QZSS }, { "GN", MIXED } };
	for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
		if (t[0] == map[i].t[0] && t[1] == map[i].t[1])
			return map[i].kind;
	return SKY_KINDS;
}

// A number in a sentence as what it is of and its number there: by the ranges that receivers use for all of them together (NMEA 4, and
// u-blox's wider ones), else as the talker's own
static bool which(uint8_t of, uint32_t n, uint8_t *kind, uint8_t *num)
{
	static const struct { uint16_t lo, hi; uint8_t kind, first; } range[] = { { 65, 96, SKY_GLONASS, 1 }, { 120, 158, SKY_SBAS, 120 },
		{ 193, 200, SKY_QZSS, 1 }, { 201, 263, SKY_BEIDOU, 1 }, { 301, 336, SKY_GALILEO, 1 }, { 401, 463, SKY_BEIDOU, 1 } };
	if (n > 64 || (n > 32 && (of == SKY_GPS || of == MIXED))) {
		if (n <= 64) {				// (33 to 64 are 120 to 151)
			*kind = SKY_SBAS;
			*num = (uint8_t)(n + 87u);
			return true;
		}
		for (size_t i = 0; i < sizeof(range) / sizeof(range[0]); i++)
			if (n >= range[i].lo && n <= range[i].hi) {
				*kind = range[i].kind;
				*num = (uint8_t)(n - range[i].lo + range[i].first);
				return true;
			}
		return false;
	}
	if (!n || n > 63)
		return false;
	*kind = of == MIXED ? SKY_GPS : of;
	*num = (uint8_t)n;
	return true;
}

static unsigned bit(uint8_t kind, uint8_t num) { return kind == SKY_SBAS ? (unsigned)(num - 120u) : num; }
static uint32_t num(const char *s, uint8_t n, uint32_t none)
{
	uint32_t v;
	return nmea_number(s, n, 0, &v) ? v : none;
}
static uint16_t tenths(const char *s, uint8_t n)
{
	uint32_t v;
	return nmea_number(s, n, 1, &v) && v < 500u ? (uint16_t)v : 0;	// (99.9 is its way to say that it has none)
}

static void gsv(sky_t *k, uint8_t of, const char **f, const uint8_t *fl, uint8_t nf, uint32_t ms)
{
	const uint32_t total = num(f[1], fl[1], 0), at = num(f[2], fl[2], 0);
	if (!at || at > total)
		return;
	if (of != MIXED && (nf - 4u) % 4u == 1u) {	// a round for each of its signals: those of the first one heard
		const uint8_t sig = (uint8_t)num(f[nf - 1], fl[nf - 1], 0);
		if (!k->sig[of] || ms - k->kind_ms[of] > SKY_OLD_MS)
			k->sig[of] = sig;
		else if (sig != k->sig[of])
			return;
	}
	k->sats_ms = ms ? ms : 1;
	if (at == 1)
		for (uint8_t i = 0; i < k->n; i++)
			if ((of == MIXED || k->sat[i].kind == of || (of == SKY_GPS && k->sat[i].kind == SKY_SBAS)) && k->sat[i].missed < 250)
				k->sat[i].missed++;
	if (of != MIXED)
		k->kind_ms[of] = ms;
	for (uint8_t g = 4; g + 4u <= nf; g += 4) {
		uint8_t kind, n, i = 0;
		if (!which(of, num(f[g], fl[g], 0), &kind, &n))
			continue;
		k->kind_ms[kind] = ms;
		while (i < k->n && (k->sat[i].kind != kind || k->sat[i].num != n))
			i++;
		if (i == SKY_MAX)
			continue;
		if (i == k->n)
			k->n++;
		const uint32_t el = num(f[g + 1], fl[g + 1], SKY_NO_ELEV), az = num(f[g + 2], fl[g + 2], SKY_NO_AZ), snr = num(f[g + 3], fl[g + 3], 0);
		k->sat[i] = (sky_sat_t){ .kind = kind, .num = n, .elev = (uint8_t)(el > 90u ? SKY_NO_ELEV : el), .snr = (uint8_t)(snr > 99u ? 99u : snr),
					 .az = (uint16_t)(az > 359u ? az == 360u ? 0 : SKY_NO_AZ : az) };
	}
	if (at == total) {
		uint8_t j = 0;
		for (uint8_t i = 0; i < k->n; i++)
			if (k->sat[i].missed <= MISSED_MOST)
				k->sat[j++] = k->sat[i];
		k->n = j;
	}
}

static void gsa(sky_t *k, uint8_t of, const char **f, const uint8_t *fl, uint8_t nf, uint32_t ms)
{
	if (nf < 18)
		return;
	const uint32_t mode = num(f[2], fl[2], 0);
	if (!k->gsa_run) {		// one for each kind follows another: the first of them begins it anew
		memset(k->of_fix, 0, sizeof(k->of_fix));
		k->mode = 0;
	}
	k->gsa_run = true;
	k->used_ms = ms ? ms : 1;
	if (mode >= 1 && mode <= 3 && mode > k->mode)
		k->mode = (uint8_t)mode;
	if (of == MIXED && nf > 18) {
		static const uint8_t ids[] = { SKY_GPS, SKY_GLONASS, SKY_GALILEO, SKY_BEIDOU, SKY_QZSS };
		const uint32_t id = num(f[18], fl[18], 0);
		if (id >= 1 && id <= sizeof(ids))
			of = ids[id - 1];
	}
	for (uint8_t i = 3; i <= 14; i++) {
		uint8_t kind, n;
		if (which(of, num(f[i], fl[i], 0), &kind, &n))
			k->of_fix[kind] |= (uint64_t)1 << bit(kind, n);
	}
	k->pdop10 = tenths(f[15], fl[15]);
	k->hdop10 = tenths(f[16], fl[16]);
	k->vdop10 = tenths(f[17], fl[17]);
}

void sky_init(sky_t *k) { memset(k, 0, sizeof(*k)); }

bool sky_sentence(sky_t *k, const char *s, size_t n, uint32_t ms)
{
	const char *f[FIELDS];
	uint8_t fl[FIELDS];
	const uint8_t nf = nmea_fields(s, n, f, fl, FIELDS);
	if (nf < 4 || fl[0] != 5)
		return false;
	const char *what = f[0] + 2;
	const bool is_gsa = !memcmp(what, "GSA", 3);
	if (!is_gsa)
		k->gsa_run = false;
	const uint8_t of = talker(f[0]);
	if (of == SKY_KINDS)
		return false;
	if (is_gsa) {
		gsa(k, of, f, fl, nf, ms);
	} else if (!memcmp(what, "GSV", 3)) {
		gsv(k, of, f, fl, nf, ms);
	} else if (!memcmp(what, "GGA", 3) && nf > 6) {
		k->quality = (uint8_t)num(f[6], fl[6], 0);
		return false;			// (its place is another's to read)
	} else if (!memcmp(what, "GST", 3) && nf > 7) {
		uint32_t la, lo;
		if (!nmea_number(f[6], fl[6], 1, &la) || !nmea_number(f[7], fl[7], 1, &lo))
			return true;
		const float d = sqrtf((float)la * (float)la + (float)lo * (float)lo);
		k->off_dm = (uint16_t)(d < 1 ? 1 : d > 60000 ? 60000 : d);
		k->off_ms = ms ? ms : 1;
	} else {
		return false;
	}
	return true;
}

void sky_now(const sky_t *k, uint32_t ms, sky_t *out)
{
	*out = *k;
	out->n = 0;
	const bool used = k->used_ms && ms - k->used_ms <= SKY_OLD_MS;
	for (uint8_t i = 0; i < k->n; i++) {
		sky_sat_t s = k->sat[i];
		if (ms - k->kind_ms[s.kind] > SKY_OLD_MS)
			continue;
		s.used = used && (k->of_fix[s.kind] >> bit(s.kind, s.num) & 1u);
		uint8_t j = out->n++;
		for (; j && (out->sat[j - 1].kind > s.kind || (out->sat[j - 1].kind == s.kind && out->sat[j - 1].num > s.num)); j--)
			out->sat[j] = out->sat[j - 1];
		out->sat[j] = s;
	}
	if (!used)
		out->mode = 0, out->pdop10 = out->hdop10 = out->vdop10 = 0;
	if (!k->off_ms || ms - k->off_ms > SKY_OLD_MS)
		out->off_dm = 0;
}

int sky_count(const sky_t *k, int kind, int *used)
{
	int n = 0, u = 0;
	for (uint8_t i = 0; i < k->n; i++)
		if (kind < 0 || k->sat[i].kind == kind) {
			n += k->sat[i].snr > 0;
			u += k->sat[i].used;
		}
	if (used)
		*used = u;
	return n;
}

bool sky_at(const sky_sat_t *s, int r, int *dx, int *dy)
{
	if (s->elev == SKY_NO_ELEV || s->az == SKY_NO_AZ)
		return false;
	const float d = (float)r * (90.0f - (float)s->elev) / 90.0f, a = (float)s->az * 0.01745329f;
	*dx = (int)lroundf(d * sinf(a));
	*dy = (int)lroundf(-d * cosf(a));
	return true;
}
